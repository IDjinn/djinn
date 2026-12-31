"""The compiler's hints E6028, E6029 and E6031 have a quick fix in the editor, and the fixed file still runs the same."""
import os
import subprocess
import sys
import tempfile

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
runtime = os.path.abspath(os.path.join(here, "..", "..", "runtime"))
compiler = os.environ.get("DJINNC", "djinnc")

SOURCE = """i32 made(i32 x) {
    mut i32 value = x + 1;
    return value;
}

unsafe bool empty(i32** slots) {
    return slots == (i32**)0;
}

i32 lines() {
    str text = "a
b";
    return (i32)text.length;
}

unsafe i32 main() {
    return made(1) + lines() + (empty((i32**)0) ? 10 : 0);
}
"""

CODES = ["E6028", "E6029", "E6031"]

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:1500]))
    if not condition:
        failures.append(name)


def apply(text, action, uri):
    rows = text.split(chr(10))

    def off(pos):
        return sum(len(r) + 1 for r in rows[:pos["line"]]) + pos["character"]

    for edit in action["edit"]["changes"][uri]:
        text = text[:off(edit["range"]["start"])] + edit["newText"] + text[off(edit["range"]["end"]):]
    return text


def exit_code(text, folder, name):
    path = os.path.join(folder, name + ".djinn")
    program = os.path.join(folder, name + ".exe")
    with open(path, "w", newline="\n") as handle:
        handle.write(text)
    subprocess.run([compiler, path, "-o", program, "--runtime-dir", runtime], check=True, capture_output=True)
    return subprocess.run([program]).returncode


with tempfile.TemporaryDirectory() as folder:
    client = Client(exe)
    client.request("initialize", {"processId": None, "rootUri": uri_of(folder), "capabilities": {}, "initializationOptions": {"runtimeDir": runtime, "compilerPath": compiler}})
    client.notify("initialized", {})
    path = os.path.join(folder, "probe.djinn")
    with open(path, "w", newline="\n") as handle:
        handle.write(SOURCE)
    uri = uri_of(path)
    client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
    found = client.wait_for("textDocument/publishDiagnostics", lambda p: p["uri"].lower() == uri.lower() and set(CODES) <= {d.get("code") for d in p["diagnostics"]})

    text = SOURCE
    hints = sorted((d for d in found["diagnostics"] if d.get("code") in CODES), key=lambda d: d["range"]["start"]["line"])
    # from the last one up, so the ranges of the others stay
    for diagnostic in reversed(hints):
        actions = client.request("textDocument/codeAction", {"textDocument": {"uri": uri}, "range": diagnostic["range"], "context": {"diagnostics": [diagnostic]}})
        check("%s on line %d has a fix" % (diagnostic["code"], diagnostic["range"]["start"]["line"]), actions, diagnostic)
        if actions:
            text = apply(text, actions[0], uri)
    check("the value is returned directly", "return x + 1;" in text and "value" not in text, text)
    check("null is written", "slots == null;" in text, text)
    check("the line break is escaped", '"a\\nb"' in text, text)
    check("the fixed program does the same", exit_code(SOURCE, folder, "before") == exit_code(text, folder, "after"), text)
    client.close()

print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
