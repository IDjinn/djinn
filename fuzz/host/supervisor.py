#!/usr/bin/env python3
"""Runs the djinn fuzzers around the clock on a shared machine, one container per target.

- CPU: the fuzzers together get up to `cpu_high` of the machine while nothing else is busy, and drop to `cpu_low` as
  soon as other work takes more than `other_busy` of it (or the hypervisor steals time: a burstable instance out of
  credits). Containers also run with the smallest CPU weight, so other work wins even before the next tick.
- Memory: a container never takes more than its limit, is the first the kernel kills, and fuzzers are stopped while
  the machine has less than `min_available_mb` available.
- Rotation: the targets take turns (by weight) in the slots the CPU budget and the memory allow.
- Crashes: every new input in a target's crashes/ is reproduced in a fresh container, minimized, given a signature
  from its stack, and reported once as a GitHub issue (with the reproducer) when a token is configured.
- Updates: the image is pulled every `update_hours`; a new one replaces the containers (corpora are kept) and open
  issues whose reproducer no longer fails get a comment.

Only the Python standard library and the docker CLI are used. State lives in <data>/state.json.
"""
import base64
import hashlib
import json
import os
import re
import signal
import subprocess
import sys
import time
import urllib.error
import urllib.request

CONFIG_PATH = os.environ.get("DJINN_FUZZ_CONFIG", "/etc/djinn-fuzz/config.json")
DEFAULTS = {
    "image": "ghcr.io/idjinn/djinn-fuzz:latest",
    "public_image": "ghcr.io/idjinn/djinn-fuzz:latest",
    "data_dir": "/var/lib/djinn-fuzz",
    "repo": "IDjinn/djinn",
    "token_file": "/etc/djinn-fuzz/github-token",
    "labels": ["fuzz", "bug"],
    "cpu_high": 0.80,
    "cpu_low": 0.10,
    "other_busy": 0.10,
    "steal_busy": 0.10,
    "quiet_seconds": 60,
    "steal_hold_minutes": 15,
    "steal_hold_max_minutes": 240,
    "steal_reset_minutes": 60,
    "tick_seconds": 5,
    "max_parallel": 2,
    "memory_mb": 320,
    "rss_cap_mb": 320,
    "min_available_mb": 200,
    "rotate_minutes": 30,
    "update_hours": 6,
    "issues_per_day": 6,
    "reproduce_seconds": 120,
    "targets": None,
}
PREFIX = "djinn-fuzz-"
running = True


def log(message):
    print(time.strftime("%Y-%m-%d %H:%M:%S"), message, flush=True)


def load_config():
    config = dict(DEFAULTS)
    if os.path.exists(CONFIG_PATH):
        with open(CONFIG_PATH) as file:
            config.update(json.load(file))
    return config


def docker(*args, check=True, timeout=600, capture=True):
    result = subprocess.run(["docker", *args], capture_output=capture, text=True, timeout=timeout)
    if check and result.returncode != 0:
        raise RuntimeError(f"docker {' '.join(args[:3])}: {result.stderr.strip()}")
    return result


class State:
    def __init__(self, path):
        self.path = path
        self.data = {"seen": {}, "signatures": {}, "issued": [], "image": None, "revision": None,
                     "run_seconds": {}, "last_update": 0}
        if os.path.exists(path):
            with open(path) as file:
                self.data.update(json.load(file))

    def save(self):
        temporary = self.path + ".tmp"
        with open(temporary, "w") as file:
            json.dump(self.data, file, indent=1)
        os.replace(temporary, self.path)


class CpuMeter:
    """Busy CPUs of the whole machine, of the fuzz containers and stolen by the hypervisor, between two reads."""

    def __init__(self):
        self.last = None

    @staticmethod
    def machine():
        with open("/proc/stat") as file:
            fields = [int(x) for x in file.readline().split()[1:]]
        user, nice, system, idle, iowait, irq, softirq, steal = (fields + [0] * 8)[:8]
        busy = user + nice + system + irq + softirq
        total = busy + idle + iowait + steal
        tick = os.sysconf("SC_CLK_TCK")
        return busy / tick, total / tick, steal / tick

    @staticmethod
    def container_seconds(container_ids):
        used = 0.0
        for container in container_ids:
            for path in (f"/sys/fs/cgroup/system.slice/docker-{container}.scope/cpu.stat",
                         f"/sys/fs/cgroup/docker/{container}/cpu.stat"):
                if os.path.exists(path):
                    with open(path) as file:
                        for line in file:
                            if line.startswith("usage_usec"):
                                used += int(line.split()[1]) / 1e6
                    break
        return used

    def read(self, container_ids):
        now = time.monotonic()
        busy, total, steal = self.machine()
        fuzz = self.container_seconds(container_ids)
        sample = (now, busy, total, steal, fuzz, frozenset(container_ids))
        previous, self.last = self.last, sample
        if previous is None or previous[5] != sample[5]:
            return None
        elapsed = now - previous[0]
        if elapsed <= 0:
            return None
        machine_busy = (busy - previous[1]) / elapsed
        fuzz_busy = max(0.0, (fuzz - previous[4]) / elapsed)
        stolen = (steal - previous[3]) / max(1e-9, total - previous[2])
        return {"other": max(0.0, machine_busy - fuzz_busy), "fuzz": fuzz_busy, "steal": stolen}


def memory_available_mb():
    with open("/proc/meminfo") as file:
        for line in file:
            if line.startswith("MemAvailable:"):
                return int(line.split()[1]) // 1024
    return 0


class Supervisor:
    def __init__(self, config):
        self.config = config
        self.data_dir = config["data_dir"]
        os.makedirs(self.data_dir, exist_ok=True)
        self.state = State(os.path.join(self.data_dir, "state.json"))
        self.meter = CpuMeter()
        self.cpus = os.cpu_count() or 1
        self.mode = "low"
        self.quiet_since = None
        self.active = {}
        self.cycle = []
        self.cursor = 0
        self.last_rotation = time.monotonic()
        self.targets = {}
        self.applied_cpus = {}
        self.memory_hold_until = 0.0
        self.high_since = None
        self.steal_hold_until = 0.0
        self.steal_hold = 0.0

    # --- image and containers -------------------------------------------------------------------------------------

    def image_targets(self):
        output = docker("run", "--rm", "--network", "none", "--entrypoint", "cat", self.config["image"], "/fuzz/targets.json").stdout
        targets = {t["name"]: t for t in json.loads(output)["targets"]}
        wanted = self.config.get("targets")
        if wanted:
            targets = {name: t for name, t in targets.items() if name in wanted}
        return targets

    def image_id(self):
        return docker("image", "inspect", "-f", "{{.Id}}", self.config["image"]).stdout.strip()

    def image_revision(self):
        return docker("image", "inspect", "-f", '{{index .Config.Labels "org.opencontainers.image.revision"}}',
                      self.config["image"]).stdout.strip() or "unknown"

    def container_name(self, target):
        return PREFIX + target.replace("_", "-")

    def create_containers(self):
        self.targets = self.image_targets()
        existing = set(docker("ps", "-a", "--format", "{{.Names}}").stdout.split())
        for target, options in self.targets.items():
            name = self.container_name(target)
            if name in existing:
                continue
            folder = os.path.join(self.data_dir, target)
            os.makedirs(os.path.join(folder, "corpus"), exist_ok=True)
            os.makedirs(os.path.join(folder, "crashes"), exist_ok=True)
            rss = min(int(options.get("rss_limit_mb", 256)), self.config["rss_cap_mb"])
            memory = rss + 96
            docker("create", "--name", name, "--init", "--network", "none", "--read-only",
                   "--tmpfs", "/tmp:rw,size=96m", "--cap-drop", "ALL", "--security-opt", "no-new-privileges",
                   "--pids-limit", "256", "--cpu-shares", "2", "--cpus", f"{self.cpus * self.config['cpu_low']:.2f}",
                   "--memory", f"{memory}m", "--memory-swap", f"{memory}m", "--oom-score-adj", "1000",
                   "--label", "djinn-fuzz=1", "-v", f"{folder}:/data", self.config["image"], target,
                   f"-rss_limit_mb={rss}", f"-malloc_limit_mb={rss}")
            log(f"created {name}")
        self.cycle = []
        weights = {t: max(1, int(o.get("weight", 1))) for t, o in self.targets.items()}
        for round_number in range(max(weights.values(), default=1)):
            for target in sorted(weights):
                if weights[target] > round_number:
                    self.cycle.append(target)
        self.cursor %= max(1, len(self.cycle))

    def remove_containers(self):
        names = docker("ps", "-a", "--filter", "label=djinn-fuzz=1", "--format", "{{.Names}}").stdout.split()
        for name in names:
            docker("rm", "-f", name, check=False)
        self.active = {}
        self.applied_cpus = {}

    def container_id(self, target):
        return docker("inspect", "-f", "{{.Id}}", self.container_name(target)).stdout.strip()

    def start(self, target):
        docker("start", self.container_name(target))
        self.active[target] = {"since": time.monotonic(), "id": self.container_id(target)}
        log(f"started {target}")

    def stop(self, target):
        docker("stop", "-t", "15", self.container_name(target), check=False)
        info = self.active.pop(target, None)
        self.applied_cpus.pop(target, None)
        if info:
            seconds = self.state.data["run_seconds"]
            seconds[target] = seconds.get(target, 0) + int(time.monotonic() - info["since"])
        log(f"stopped {target}")

    def next_targets(self, count):
        chosen = []
        for step in range(len(self.cycle)):
            target = self.cycle[(self.cursor + step) % len(self.cycle)]
            if target not in chosen:
                chosen.append(target)
            if len(chosen) == count:
                break
        return chosen

    # --- scheduling -----------------------------------------------------------------------------------------------

    def decide(self, sample):
        config = self.config
        now = time.monotonic()
        if sample is not None:
            stolen = sample["steal"] > config["steal_busy"]
            busy = sample["other"] > self.cpus * config["other_busy"] or stolen
            if busy:
                if self.mode != "low":
                    reason = f"low: other work {sample['other']:.2f} CPU, steal {sample['steal']:.0%}"
                    if stolen:
                        reason += self.hold_for_steal(now)
                    log(reason)
                self.mode = "low"
                self.high_since = None
                self.quiet_since = None
            elif self.quiet_since is None:
                self.quiet_since = now
            elif self.mode == "low" and now - self.quiet_since >= config["quiet_seconds"] and now >= self.steal_hold_until:
                log(f"high: other work {sample['other']:.2f} CPU for {config['quiet_seconds']} s")
                self.mode = "high"
                self.high_since = now
        budget = self.cpus * (config["cpu_high"] if self.mode == "high" else config["cpu_low"])
        slots = max(1, min(config["max_parallel"], int(budget + 0.999))) if self.mode == "high" else 1
        available = memory_available_mb()
        running = len(self.active)
        if available < config["min_available_mb"] / 2:
            if running:
                log(f"memory: {available} MB available, stopping the fuzzers for 5 minutes")
            self.memory_hold_until = now + 300
            slots = 0
        elif now < self.memory_hold_until:
            slots = 0
        elif available < config["min_available_mb"]:
            slots = min(slots, max(1, running - 1))
        elif slots > running and available < config["min_available_mb"] + config["memory_mb"]:
            slots = max(1, running)
        return budget, slots

    def hold_for_steal(self, now):
        """Steal time is the hypervisor taking the CPU back: on a burstable instance the CPU credits ran out, and running
        high again as soon as it stops only spends what has just been earned. Stay low for a hold that doubles each time
        (up to steal_hold_max_minutes) and starts over once a high stretch lasted steal_reset_minutes."""
        config = self.config
        lasted = now - self.high_since if self.high_since is not None else 0.0
        if self.steal_hold == 0.0 or lasted >= config["steal_reset_minutes"] * 60:
            self.steal_hold = config["steal_hold_minutes"] * 60
        else:
            self.steal_hold = min(self.steal_hold * 2, config["steal_hold_max_minutes"] * 60)
        self.steal_hold_until = now + self.steal_hold
        return f" (CPU credits): low for {self.steal_hold / 60:.0f} min"

    def schedule(self, budget, slots):
        rotate = time.monotonic() - self.last_rotation >= self.config["rotate_minutes"] * 60
        if rotate and self.cycle:
            self.cursor = (self.cursor + max(1, len(self.active))) % len(self.cycle)
            self.last_rotation = time.monotonic()
        wanted = self.next_targets(slots) if slots > 0 else []
        for target in list(self.active):
            if target not in wanted:
                self.stop(target)
        for target in wanted:
            if target not in self.active:
                self.start(target)
        if self.active:
            share = max(0.05, budget / len(self.active))
            for target in self.active:
                if abs(self.applied_cpus.get(target, -1) - share) > 0.02:
                    docker("update", "--cpus", f"{share:.2f}", self.container_name(target), check=False)
                    self.applied_cpus[target] = share

    # --- crashes --------------------------------------------------------------------------------------------------

    def new_crashes(self):
        found = []
        for target in self.targets:
            folder = os.path.join(self.data_dir, target, "crashes")
            if not os.path.isdir(folder):
                continue
            files = sorted((f for f in os.listdir(folder)
                            if re.match(r"(crash|timeout|oom|leak)-[0-9a-f]+$", f)),
                           key=lambda f: os.path.getmtime(os.path.join(folder, f)))
            for name in files:
                key = f"{target}/{name}"
                if key not in self.state.data["seen"]:
                    found.append((target, os.path.join(folder, name), key))
        return found

    def drop(self, path):
        for suffix in ("", ".out", ".code", ".min"):
            if os.path.exists(path + suffix):
                os.remove(path + suffix)

    def run_case(self, target, path, *extra):
        folder = os.path.dirname(path)
        command = ["run", "--rm", "--network", "none", "--cpus", "0.5", "--cpu-shares", "2",
                   "--memory", f"{self.config['rss_cap_mb'] + 96}m", "--oom-score-adj", "1000",
                   "-v", f"{folder}:/case", self.config["image"], target, *extra]
        try:
            result = docker(*command, check=False, timeout=self.config["reproduce_seconds"] + 60)
            return result.returncode, result.stdout + result.stderr
        except subprocess.TimeoutExpired:
            return -1, "the reproduction did not finish"

    @staticmethod
    def describe(output):
        """Kind, summary line and the frames that identify the bug in a sanitizer, panic or libFuzzer report."""
        kind = "crash"
        summary = ""
        patterns = [
            (r"djinn-fuzz: invariant broken: (.*)", "invariant"),
            (r"error: (R\d+: [^(\n]*)", "panic"),
            (r"assertion failed: (.*)", "assertion"),
            (r"ERROR: AddressSanitizer: ([\w-]+)", "asan"),
            (r"runtime error: (.*)", "ubsan"),
            (r"ERROR: libFuzzer: (timeout|out-of-memory|fuzz target exited|deadly signal)", "libfuzzer"),
        ]
        for pattern, name in patterns:
            match = re.search(pattern, output)
            if match:
                kind, summary = name, match.group(1).strip()
                break
        location = re.search(r"--> (\S+:\d+)", output)
        frames = []
        skip = re.compile(r"fuzzer::|__sanitizer|__asan|__interceptor|djinn_abort|__djinn_panic|libc\.so|"
                          r"abort|raise|pthread_kill|_start|__libc|FuzzCheck\.fail|Fuzz\.run|fuzz_on_trap|"
                          r"Debug\.assert|LLVMFuzzer|main \(|in main |\?\?")
        for match in re.finditer(r"#\d+ 0x[0-9a-f]+ in (\S+)(?: (\S+))?", output):
            function, place = match.group(1), match.group(2) or ""
            if place.startswith("("):
                place = ""
            if function in ("main", "malloc", "calloc", "realloc", "free", "aligned_alloc", "posix_memalign") or                     function.startswith("operator") or skip.search(function) or skip.search(place):
                continue
            frames.append((function, re.sub(r":\d+$", "", place)))
            if len(frames) == 4:
                break
        if location:
            frames.insert(0, ("", re.sub(r"^.*?/(std|djinnc|runtime|libs|fuzz)/", r"\1/", location.group(1))))
        return kind, summary, frames

    def signature(self, target, kind, summary, frames):
        stable = re.sub(r"0x[0-9a-f]+|\d+ bytes|\(byte \d+\)", "", summary)
        text = target + "|" + kind + "|" + stable + "|" + "|".join(f for f, _ in frames[:3]) + "|" + \
            "|".join(re.sub(r":\d+", "", p) for f, p in frames[:1])
        return hashlib.sha1(text.encode()).hexdigest()[:12]

    def triage_target(self, target, cases):
        """Replays every new input of one target in a single container, then reports what is new."""
        folder = os.path.join(self.data_dir, target, "crashes")
        try:
            docker("run", "--rm", "--network", "none", "--cpus", "0.5", "--cpu-shares", "2",
                   "--memory", f"{self.config['rss_cap_mb'] + 96}m", "--oom-score-adj", "1000",
                   "-v", f"{folder}:/case", self.config["image"], target, "--triage", "/case",
                   check=False, timeout=max(600, 60 * len(cases)))
        except subprocess.TimeoutExpired:
            log(f"{target}: triage did not finish")
        for path, key in cases:
            if not os.path.exists(path + ".code"):
                continue
            self.state.data["seen"][key] = time.time()
            with open(path + ".code") as file:
                code = int(file.read().strip() or "0")
            with open(path + ".out", errors="replace") as file:
                output = file.read()
            self.triage(target, path, key, code, output)

    def triage(self, target, path, key, code, output):
        if code == 0:
            log(f"{key}: does not fail alone, not reported")
            self.drop(path)
            return
        kind, summary, frames = self.describe(output)
        signature = self.signature(target, kind, summary, frames)
        known = self.state.data["signatures"].get(signature)
        if known:
            known["count"] = known.get("count", 1) + 1
            self.drop(path)
            return
        minimized = path
        if not os.path.basename(path).startswith(("timeout-", "oom-")):
            small = path + ".min"
            self.run_case(target, path, "--minimize", "/case/" + os.path.basename(path), "/case/" + os.path.basename(small))
            if os.path.exists(small) and os.path.getsize(small) <= os.path.getsize(path):
                code_small, output_small = self.run_case(target, small, "--reproduce", "/case/" + os.path.basename(small))
                if code_small != 0 and self.signature(target, *self.describe(output_small)) == signature:
                    minimized, output = small, output_small
        self.state.data["signatures"][signature] = {"target": target, "kind": kind, "summary": summary,
                                                    "file": minimized, "first": time.time(), "count": 1,
                                                    "issue": None, "revision": self.state.data.get("revision")}
        log(f"{key}: new {signature} ({kind}: {summary})")
        self.report(signature, target, kind, summary, frames, minimized, output)

    # --- GitHub ---------------------------------------------------------------------------------------------------

    def token(self):
        path = self.config["token_file"]
        if os.path.exists(path):
            with open(path) as file:
                return file.read().strip() or None
        return None

    def github(self, method, path, body=None):
        request = urllib.request.Request("https://api.github.com" + path, method=method,
                                         data=json.dumps(body).encode() if body is not None else None)
        request.add_header("Authorization", "Bearer " + self.token())
        request.add_header("Accept", "application/vnd.github+json")
        request.add_header("User-Agent", "djinn-fuzz-supervisor")
        with urllib.request.urlopen(request, timeout=30) as response:
            return json.loads(response.read() or b"null")

    def issue_exists(self, signature):
        query = urllib.request.quote(f'repo:{self.config["repo"]} is:issue "fuzz-signature: {signature}"')
        try:
            return self.github("GET", f"/search/issues?q={query}").get("total_count", 0) > 0
        except urllib.error.URLError as error:
            log(f"issue search failed: {error}")
            return False

    def report(self, signature, target, kind, summary, frames, path, output):
        entry = self.state.data["signatures"][signature]
        if not self.token():
            log(f"{signature}: no GitHub token in {self.config['token_file']}; kept for later")
            entry["issue"] = "pending"
            return
        day = time.time() - 86400
        issued = [t for t in self.state.data["issued"] if t > day]
        if len(issued) >= self.config["issues_per_day"]:
            log(f"{signature}: {len(issued)} issues in the last day; kept for later")
            entry["issue"] = "pending"
            return
        if self.issue_exists(signature):
            entry["issue"] = "exists"
            return
        title, body = self.compose_issue(signature, target, kind, summary, frames, path, output)
        try:
            issue = self.github("POST", f"/repos/{self.config['repo']}/issues",
                                {"title": title, "body": body, "labels": self.config["labels"]})
            entry["issue"] = issue.get("number")
            self.state.data["issued"] = issued + [time.time()]
            log(f"{signature}: issue #{entry['issue']}")
        except urllib.error.URLError as error:
            log(f"{signature}: creating the issue failed: {error}")
            entry["issue"] = "pending"

    def compose_issue(self, signature, target, kind, summary, frames, path, output):
        """Title and Markdown body of the issue for one finding."""
        with open(path, "rb") as file:
            data = file.read()
        area = self.targets.get(target, {}).get("area", target)
        revision = self.state.data.get("revision") or "unknown"
        where = frames[0][1] if frames and frames[0][1] else (frames[0][0] if frames else "")
        title = f"fuzz({target}): {kind} — {summary or 'crash'}"[:200]
        if where:
            title = f"{title[:150]} at {where}"[:220]
        trace = "\n".join(line for line in output.splitlines()
                          if not line.startswith(("INFO:", "MS:", "NOTE:", "SUMMARY: libFuzzer")))[-6000:]
        if len(data) <= 4096:
            reproducer = "```\n" + base64.b64encode(data).decode() + "\n```\n\n" + \
                f"```\necho '{base64.b64encode(data).decode()}' | base64 -d > case\n```"
        else:
            reproducer = f"{len(data)} bytes, too large to paste: kept on the fuzz machine as `{path}`."
        body = f"""Found by the libFuzzer target **`{target}`** ({area}) on the fuzz machine, at revision `{revision}`.

**{kind}**: {summary or "see the report"}

### Reproduce

The input ({len(data)} bytes, base64):

{reproducer}

```
docker run --rm -v $PWD:/case {self.config.get("public_image") or self.config["image"]} {target} --reproduce /case/case
```

or, from a checkout: `bash fuzz/build.sh <seed djinnc> build/fuzz {target}`, then `build/fuzz/bin/{target} case`.

### Report

```
{trace}
```

<sub>fuzz-signature: {signature} · reported by fuzz/host/supervisor.py; a crash with the same signature is not reported again.</sub>
"""
        return title, body

    def export_pending(self):
        """The issues still waiting for a token, for filing them by hand (`supervisor.py export`)."""
        issues = []
        self.targets = self.image_targets()
        for signature, entry in list(self.state.data["signatures"].items()):
            if entry.get("issue") != "pending" or not os.path.exists(entry["file"]):
                continue
            code, output = self.run_case(entry["target"], entry["file"], "--reproduce", "/case/" + os.path.basename(entry["file"]))
            if code == 0:
                entry["issue"] = "fixed before reporting"
                continue
            kind, summary, frames = self.describe(output)
            current = self.signature(entry["target"], kind, summary, frames)
            if current != signature:
                # describe() changed since triage: key the finding by the signature later crashes will get.
                self.state.data["signatures"][current] = self.state.data["signatures"].pop(signature)
                signature = current
            title, body = self.compose_issue(signature, entry["target"], kind, summary, frames, entry["file"], output)
            issues.append({"signature": signature, "title": title, "body": body, "labels": self.config["labels"]})
        self.state.save()
        return issues

    def retry_pending(self):
        if not self.token():
            return
        for signature, entry in self.state.data["signatures"].items():
            if entry.get("issue") == "pending" and os.path.exists(entry["file"]):
                code, output = self.run_case(entry["target"], entry["file"], "--reproduce", "/case/" + os.path.basename(entry["file"]))
                if code == 0:
                    entry["issue"] = "fixed before reporting"
                    continue
                kind, summary, frames = self.describe(output)
                self.report(signature, entry["target"], kind, summary, frames, entry["file"], output)
                return

    def recheck_issues(self, revision):
        if not self.token():
            return
        for signature, entry in self.state.data["signatures"].items():
            number = entry.get("issue")
            if not isinstance(number, int) or entry.get("fixed_at") or not os.path.exists(entry["file"]):
                continue
            code, _ = self.run_case(entry["target"], entry["file"], "--reproduce", "/case/" + os.path.basename(entry["file"]))
            if code == 0:
                entry["fixed_at"] = revision
                try:
                    self.github("POST", f"/repos/{self.config['repo']}/issues/{number}/comments",
                                {"body": f"The reproducer no longer fails at revision `{revision}` (fuzz-signature {signature})."})
                    log(f"{signature}: #{number} no longer reproduces at {revision}")
                except urllib.error.URLError as error:
                    log(f"comment on #{number} failed: {error}")

    # --- main loop ------------------------------------------------------------------------------------------------

    def update_image(self, force=False):
        hours = self.config["update_hours"]
        if not force and time.time() - self.state.data.get("last_update", 0) < hours * 3600:
            return
        self.state.data["last_update"] = time.time()
        if self.config.get("pull", True):
            pulled = docker("pull", "-q", self.config["image"], check=False, timeout=1800)
            if pulled.returncode != 0:
                log(f"pull failed: {pulled.stderr.strip()}")
        image = self.image_id()
        if image != self.state.data.get("image") or not self.targets:
            changed = self.state.data.get("image") is not None and image != self.state.data.get("image")
            for target in list(self.active):
                self.stop(target)
            if changed or force:
                self.remove_containers()
            self.state.data["image"] = image
            self.state.data["revision"] = self.image_revision()
            self.create_containers()
            log(f"image {image[:19]} revision {self.state.data['revision']}: {len(self.targets)} targets")
            if changed:
                self.recheck_issues(self.state.data["revision"])
        self.state.save()

    def run(self):
        self.update_image(force=not self.targets)
        last_crash_scan = 0
        while running:
            sample = self.meter.read([info["id"] for info in self.active.values()])
            budget, slots = self.decide(sample)
            self.schedule(budget, slots)
            if time.monotonic() - last_crash_scan > 60:
                last_crash_scan = time.monotonic()
                pending = {}
                for target, path, key in self.new_crashes():
                    pending.setdefault(target, []).append((path, key))
                for target, cases in pending.items():
                    self.triage_target(target, cases)
                self.retry_pending()
                self.state.save()
            self.update_image()
            time.sleep(self.config["tick_seconds"])
        for target in list(self.active):
            self.stop(target)
        self.state.save()


def status(config):
    state = State(os.path.join(config["data_dir"], "state.json"))
    print(f"image revision: {state.data.get('revision')}")
    for target, seconds in sorted(state.data.get("run_seconds", {}).items()):
        corpus = os.path.join(config["data_dir"], target, "corpus")
        count = len(os.listdir(corpus)) if os.path.isdir(corpus) else 0
        print(f"  {target:16} {seconds / 3600:7.1f} h  corpus {count}")
    for signature, entry in state.data.get("signatures", {}).items():
        print(f"  {signature} {entry['target']:14} {entry['kind']:10} x{entry.get('count', 1):<4} issue={entry.get('issue')}  {entry['summary'][:70]}")


def main():
    config = load_config()
    command = sys.argv[1] if len(sys.argv) > 1 else "run"
    if command == "status":
        status(config)
        return
    if command == "export":
        # Prints the pending issues as JSON; stop the service first, it owns state.json.
        json.dump(Supervisor(config).export_pending(), sys.stdout, ensure_ascii=False, indent=1)
        return
    if command == "link":
        # supervisor.py link <signature> <issue number>: records an issue filed by hand.
        state = State(os.path.join(config["data_dir"], "state.json"))
        state.data["signatures"][sys.argv[2]]["issue"] = int(sys.argv[3])
        state.save()
        return

    def finish(number, frame):
        global running
        running = False

    signal.signal(signal.SIGTERM, finish)
    signal.signal(signal.SIGINT, finish)
    Supervisor(config).run()


if __name__ == "__main__":
    main()
