"""The hint E6032 has a quick fix, and "Fix all" applies the fixes of a code to the file, the folder or the project."""
import os
import subprocess
import sys
import tempfile

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
runtime = os.path.abspath(os.path.join(here, "..", "..", "runtime"))
compiler = os.environ.get("DJINNC", "djinnc")

PROJECT = """project: "probe"
version: "0.1.0"
compiler:
  libs: []
  entry: "main.djinn"
"""

FILL = """namespace probe;

struct P_NAME { i32 a; i32 b; i32 c; }

i32 sum_NAME(P_NAME* p) { return p.a + p.b + p.c; }

i32 empty_NAME() {
    mut P_NAME v = {};
    v.a = 1;
    v.b = 2;
    v.c = 3;
    return v.a + v.b + v.c;
}

i32 bare_NAME() {
    mut P_NAME w;
    w.a = 4;
    w.b = 5;
    w.c = 6;
    return w.a + w.b + w.c;
}

unsafe i32 zeroed_NAME() {
    P_NAME* p = (P_NAME*)__djinn_alloc_zeroed((u64)sizeof(P_NAME));
    p.a = 7;
    p.b = 8;
    p.c = 9;
    return sum_NAME(p);
}
"""

MAIN = """namespace probe;

i32 main() {
    unsafe {
        return empty_a() + bare_a() + zeroed_a() + empty_b() + zeroed_b() + empty_c() + zeroed_c();
    }
}
"""

FILES = {"src/app/a.djinn": FILL.replace("NAME", "a"), "src/app/b.djinn": FILL.replace("NAME", "b"),
         "src/lib/c.djinn": FILL.replace("NAME", "c"), "src/main.djinn": MAIN}

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:1500]))
    if not condition:
        failures.append(name)


def apply(text, edits):
    rows = text.split(chr(10))

    def off(pos):
        return sum(len(r) + 1 for r in rows[:pos["line"]]) + pos["character"]
    for edit in sorted(edits, key=lambda e: off(e["range"]["start"]), reverse=True):
        text = text[:off(edit["range"]["start"])] + edit["newText"] + text[off(edit["range"]["end"]):]
    return text


def write(folder, files):
    for name, text in dict(files, **{"djinn.proj": PROJECT}).items():
        path = os.path.join(folder, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", newline="\n") as handle:
            handle.write(text)


def exit_code(folder, files):
    write(folder, files)
    program = os.path.join(folder, "probe.exe")
    sources = [os.path.join(folder, name) for name in files]
    subprocess.run([compiler, *sources, "-o", program, "--runtime-dir", runtime], check=True, capture_output=True)
    return subprocess.run([program]).returncode


def request_fix_all(client, action):
    command = action["command"]
    client.request("workspace/executeCommand", {"command": command["command"], "arguments": command["arguments"]})
    return client.wait_for("workspace/applyEdit")["edit"]["changes"]


with tempfile.TemporaryDirectory() as folder:
    write(folder, FILES)
    client = Client(exe)
    client.request("initialize", {"processId": None, "rootUri": uri_of(folder), "capabilities": {}, "initializationOptions": {"runtimeDir": runtime, "compilerPath": compiler}})
    client.notify("initialized", {})
    path = os.path.join(folder, "src", "app", "a.djinn")
    uri = uri_of(path)
    client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": FILES["src/app/a.djinn"]}})
    found = client.wait_for("textDocument/publishDiagnostics", lambda p: p["uri"].lower() == uri.lower() and any(d.get("code") == "E6032" for d in p["diagnostics"]))
    hints = [d for d in found["diagnostics"] if d.get("code") == "E6032"]
    check("the three forms are reported", len(hints) == 3, found)

    actions = client.request("textDocument/codeAction", {"textDocument": {"uri": uri}, "range": hints[0]["range"], "context": {"diagnostics": [hints[0]]}})
    titles = [a["title"] for a in actions]
    check("one hint has its fix", "Set the fields with an initializer" in titles, titles)
    scopes = ["Fix all E6032 in " + s for s in ["this file", "this folder", "the project"]]
    check("and the three scopes", all(s in titles for s in scopes), titles)

    def names(changes):
        return sorted(u.rsplit("/", 1)[1] for u in changes)

    by_title = {a["title"]: a for a in actions}
    if all(s in by_title for s in scopes):
        check("the file scope changes one file", names(request_fix_all(client, by_title[scopes[0]])) == ["a.djinn"])
        check("the folder scope changes its two files", names(request_fix_all(client, by_title[scopes[1]])) == ["a.djinn", "b.djinn"])
        changes = request_fix_all(client, by_title[scopes[2]])
        check("the project scope changes the three", names(changes) == ["a.djinn", "b.djinn", "c.djinn"], changes)
        fixed = dict(FILES)
        for changed, edits in changes.items():
            name = [n for n in FILES if changed.endswith("/" + n)][0]
            check(name + " gets three edits", len(edits) == 3, edits)
            fixed[name] = apply(FILES[name], edits)
        check("the zeroed memory takes a whole value", "*p = {" in fixed["src/lib/c.djinn"], fixed["src/lib/c.djinn"])
        check("the fixed program does the same", exit_code(folder, FILES) == exit_code(folder, fixed), fixed)
    client.close()

print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
