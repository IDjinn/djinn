"""The compiler's hint E6037 (a list of numbered constants) has a quick fix that declares the enum, and the fixed file
still checks and runs."""
import os
import subprocess
import sys
import tempfile

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
runtime = os.path.abspath(os.path.join(here, "..", "..", "runtime"))
compiler = os.environ.get("DJINNC", "djinnc")

SOURCE = """struct Feature {
    // the first one
    const i32 FIRST = 0;
    const i32 SECOND = 1;
    // the last one
    const i32 THIRD = 2;
    const i32 COUNT = 3;

    public static str name(i32 feature) {
        switch (feature) {
            case Feature.FIRST: return "first";
            case Feature.SECOND: return "second";
            case Feature.THIRD: return "third!";
        }
        return "";
    }

    public static i32 weight(i32 feature) {
        if (feature == Feature.SECOND) {
            return 20;
        }
        return 1;
    }
}

struct Plain {
    const i32 A = 0;
    const i32 B = 1;
    const i32 C = 2;
}

i32 main() {
    return (i32)Feature.name(Feature.THIRD).length + Feature.weight(Feature.SECOND) + Plain.C;
}
"""

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:1500]))
    if not condition:
        failures.append(name)


def apply(text, action, uri):
    edit = action["edit"]["changes"][uri][0]
    rows = text.split(chr(10))

    def off(pos):
        return sum(len(r) + 1 for r in rows[:pos["line"]]) + pos["character"]
    return text[:off(edit["range"]["start"])] + edit["newText"] + text[off(edit["range"]["end"]):]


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
    found = client.wait_for("textDocument/publishDiagnostics", lambda p: p["uri"].lower() == uri.lower() and any(d.get("code") == "E6037" for d in p["diagnostics"]))
    hints = sorted((d for d in found["diagnostics"] if d.get("code") == "E6037"), key=lambda d: d["range"]["start"]["line"])
    check("both lists are reported", [d["range"]["start"]["line"] for d in hints] == [0, 25], hints)

    text = SOURCE
    # from the last one up, so the ranges of the others stay
    for diagnostic in reversed(hints):
        actions = client.request("textDocument/codeAction", {"textDocument": {"uri": uri}, "range": diagnostic["range"], "context": {"diagnostics": [diagnostic]}})
        mine = [a for a in actions if a["title"].endswith("into an enum")]
        check("line %d has the fix" % diagnostic["range"]["start"]["line"], mine, actions)
        if mine:
            text = apply(text, mine[0], uri)
    check("the constants are variants", "enum Feature {\n    // the first one\n    FIRST,\n    SECOND,\n    // the last one\n    THIRD,\n}" in text and "COUNT" not in text, text)
    check("the methods are in an impl", "impl Feature {" in text and "str name(Feature feature)" in text and "i32 weight(Feature feature)" in text and "case Feature::THIRD:" in text, text)
    check("no empty impl", "enum Plain {\n    A,\n    B,\n    C,\n}\n" in text and "impl Plain" not in text, text)
    check("the fixed program does the same", exit_code(SOURCE, folder, "before") == exit_code(text.replace("+ Plain.C", "+ (i32)Plain.C"), folder, "after"), text)
    client.close()

print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
