"""The compiler's overflow warnings have quick fixes (E6012 and E6013 write a suffix, E6014 removes 'Overflow' from a
'throws'), and every fixed file still checks."""
import os
import shutil
import subprocess
import sys
import tempfile

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
runtime = os.path.abspath(os.path.join(here, "..", "..", "runtime"))
compiler = os.environ.get("DJINNC", "djinnc")

THROWING = """i32 add(i32 a, i32 b, i32 c) throws(Overflow) {
    mut i32 total = a + b * c;
    total += a - 1;
    total++;
    ++total;
    total = total - 7;
    return -total;
}
"""

PANICKING = """extern "C" {
    i32 atoi(i8* text);
}

i32 mix(i32 a, i32 b, i64 wide, u32 mask) {
    mut i32 total = a * b + a;
    total *= b + 1;
    total--;
    for (mut i32 i = a; i < b; i++) {
        --total;
    }
    i16 narrow = (i16)wide;
    u32 shifted = mask + 0x10;
    return -(total + (i32)narrow);
}

i32 main() {
    i32 n = atoi("3");
    return mix(n, n, (i64)n * 100000, (u32)n);
}
"""

UNTHROWN = """i32 alone(i32 a) throws(Overflow) {
    return a;
}

i32 first(i32 a) throws(Overflow, DivisionByZero) {
    return 10 / a;
}

i32 last(i32 a) throws(DivisionByZero, Overflow) {
    return 10 / a;
}

i32 below(i32 a)
    throws(Overflow) {
    return a + 1w;
}
"""

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:900]))
    if not condition:
        failures.append(name)


def apply(text, uri, action):
    edit = action["edit"]["changes"][uri][0]
    rows = text.split("\n")

    def off(pos):
        return sum(len(r) + 1 for r in rows[:pos["line"]]) + pos["character"]
    return text[:off(edit["range"]["start"])] + edit["newText"] + text[off(edit["range"]["end"]):]


def compile_check(path, flags):
    run = subprocess.run([compiler, path, "--check", "--runtime-dir", runtime] + flags, capture_output=True, text=True)
    return run.returncode, run.stdout + run.stderr


def run(label, source, settings, flags, code):
    root = tempfile.mkdtemp(prefix="djinn-overflow-")
    try:
        os.mkdir(os.path.join(root, "src"))
        with open(os.path.join(root, "djinn.proj"), "w", newline="\n") as manifest:
            manifest.write('project: "overflow"\ncompiler:\n%s  libs: []\n' % settings)
        path = os.path.join(root, "src", "main.djinn")
        with open(path, "w", newline="\n") as file:
            file.write(source)
        options = {"runtimeDir": runtime}
        if os.environ.get("DJINNC"):
            options["compilerPath"] = os.environ["DJINNC"]
        client = Client(exe)
        client.request("initialize", {"processId": None, "rootUri": uri_of(root), "capabilities": {}, "initializationOptions": options})
        client.notify("initialized", {})
        uri = uri_of(path)
        client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": source}})
        published = client.wait_for("textDocument/publishDiagnostics",
                                    lambda p: any(d.get("code") == code for d in p["diagnostics"]), timeout=60)
        uri = published["uri"]
        found = [d for d in published["diagnostics"] if d.get("code") == code]
        check(label + ": the project's settings reach the check", found, published["diagnostics"])
        applied = 0
        for d in found:
            actions = client.request("textDocument/codeAction", {"textDocument": {"uri": uri}, "range": d["range"], "context": {"diagnostics": [d]}})
            # a signature line also offers its documentation comment
            actions = [a for a in actions if not a["title"].startswith("Add documentation")]
            line = d["range"]["start"]["line"]
            where = "%s line %d column %d" % (label, line + 1, d["range"]["start"]["character"] + 1)
            check(where + " offers a fix", actions, d)
            for action in actions:
                fixed = apply(source, uri, action)
                target = os.path.join(root, "fixed.djinn")
                with open(target, "w", newline="\n") as file:
                    file.write(fixed)
                status, output = compile_check(target, flags)
                warnings = output.count("[%s]" % code)
                applied += 1
                check("%s: %s compiles with fewer warnings" % (where, action["title"]),
                      status == 0 and warnings < len(found), fixed.split("\n")[line] + "\n" + output)
        client.close()
        return found, applied
    finally:
        shutil.rmtree(root, ignore_errors=True)


found, applied = run("wrap", THROWING, "", [], "E6012")
check("every wrapping operation of a throwing function is reported", len(found) == 8, [d["range"]["start"] for d in found])
found, applied = run("checked", PANICKING, '  overflow: "checked"\n  warn-overflow: true\n',
                     ["--overflow=checked", "--warn-overflow"], "E6013")
check("arithmetic and narrowing casts that can panic are reported", len(found) >= 7, [d["range"]["start"] for d in found])
found, applied = run("unthrown", UNTHROWN, "", [], "E6014")
check("every 'throws(Overflow)' nothing throws is reported and has one fix", len(found) == 4 and applied == 4, [d["range"]["start"] for d in found])
print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
