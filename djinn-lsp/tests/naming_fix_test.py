"""The `naming` hint has a quick fix that renames to the convention in every file that uses the name, and the fixed
project still checks."""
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
  library-mode: false
  entry: "main.djinn"
"""
FEATURE = """enum Feature(i32 code) {
    DYNAMIC_ACCESS(1),
    MUTABLE_THIS(2)
}

impl Feature {
    public static i32 pick(Feature feature) {
        switch (feature) {
            case DYNAMIC_ACCESS: return 1;
            case Feature::MUTABLE_THIS: return 2;
        }
    }
}
"""
MAIN = """i32 main() {
    Feature chosen = Feature.DYNAMIC_ACCESS;
    return Feature.pick(chosen) + Feature.pick(Feature::MUTABLE_THIS);
}
"""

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


with tempfile.TemporaryDirectory() as folder:
    texts = {"djinn.proj": PROJECT, "feature.djinn": FEATURE, "main.djinn": MAIN}
    for name, text in texts.items():
        with open(os.path.join(folder, name), "w", newline="\n") as handle:
            handle.write(text)
    uri = uri_of(os.path.join(folder, "feature.djinn"))
    client = Client(exe)
    client.request("initialize", {"processId": None, "rootUri": uri_of(folder), "capabilities": {}, "initializationOptions": {"runtimeDir": runtime, "compilerPath": compiler}})
    client.notify("initialized", {})
    client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": FEATURE}})
    version = 1
    for old, new in [("DYNAMIC_ACCESS", "DynamicAccess"), ("MUTABLE_THIS", "MutableThis")]:
        found = client.wait_for("textDocument/publishDiagnostics", lambda p: p["uri"].lower() == uri.lower() and any(d.get("code") == "naming" and old in d["message"] for d in p["diagnostics"]))
        diagnostic = [d for d in found["diagnostics"] if d.get("code") == "naming" and old in d["message"]][0]
        actions = client.request("textDocument/codeAction", {"textDocument": {"uri": uri}, "range": diagnostic["range"], "context": {"diagnostics": [diagnostic]}})
        mine = [a for a in actions if a["title"] == "Rename to '%s'" % new]
        check("the rename of %s is offered" % old, mine, actions)
        if not mine:
            continue
        for changed, edits in mine[0]["edit"]["changes"].items():
            name = changed.replace("%3A", ":").rsplit("/", 1)[1]
            texts[name] = apply(texts[name], edits)
            with open(os.path.join(folder, name), "w", newline="\n") as handle:
                handle.write(texts[name])
        version += 1
        client.notify("textDocument/didChange", {"textDocument": {"uri": uri, "version": version}, "contentChanges": [{"text": texts["feature.djinn"]}]})
    client.close()
    check("every use is renamed in both files", not any(old in texts[n] for old in ["DYNAMIC_ACCESS", "MUTABLE_THIS"] for n in texts), texts)
    checked = subprocess.run([compiler, folder, "--check", "--runtime-dir", runtime], capture_output=True, text=True)
    check("the fixed project checks", checked.returncode == 0, checked.stdout + checked.stderr)

print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
