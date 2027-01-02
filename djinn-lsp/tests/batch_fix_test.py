""""Fix all" also covers the conversion to 'switch' (E6026) and the renames of the naming rule, across files."""
import os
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

A = """namespace probe;

i32 Helper_One(i32 value) {
    if (value == 1) {
        return 1;
    } else if (value == 2) {
        return 2;
    } else if (value == 3) {
        return 3;
    } else if (value == 4) {
        return 4;
    }
    return 0;
}

i32 other(i32 value) {
    if (value == 7) {
        return 1;
    } else if (value == 8) {
        return 2;
    } else if (value == 9) {
        return 3;
    } else if (value == 10) {
        return 4;
    }
    return 0;
}
"""

MAIN = """namespace probe;

i32 Helper_Two() {
    return 2;
}

i32 main() {
    return Helper_One(1) + Helper_One(8) + other(9) + Helper_Two();
}
"""

FILES = {"src/a.djinn": A, "src/main.djinn": MAIN}
failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:1500]))
    if not condition:
        failures.append(name)


with tempfile.TemporaryDirectory() as folder:
    for name, text in dict(FILES, **{"djinn.proj": PROJECT}).items():
        path = os.path.join(folder, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", newline="\n") as handle:
            handle.write(text)
    client = Client(exe)
    client.request("initialize", {"processId": None, "rootUri": uri_of(folder), "capabilities": {}, "initializationOptions": {"runtimeDir": runtime, "compilerPath": compiler}})
    client.notify("initialized", {})
    uri = uri_of(os.path.join(folder, "src", "a.djinn"))
    client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": A}})
    found = client.wait_for("textDocument/publishDiagnostics", lambda p: p["uri"].lower() == uri.lower() and {"E6026", "naming"} <= {d.get("code") for d in p["diagnostics"]})

    def actions_of(code):
        diagnostic = [d for d in found["diagnostics"] if d.get("code") == code][0]
        return {a["title"]: a for a in client.request("textDocument/codeAction", {"textDocument": {"uri": uri}, "range": diagnostic["range"], "context": {"diagnostics": [diagnostic]}})}

    def run(action):
        command = action["command"]
        client.request("workspace/executeCommand", {"command": command["command"], "arguments": command["arguments"]})
        return client.wait_for("workspace/applyEdit")["edit"]["changes"]

    def names(changes):
        return sorted(u.rsplit("/", 1)[1] for u in changes)

    switches = actions_of("E6026")
    check("switch offers the scopes", "Fix all E6026 in the project" in switches and "Fix all E6026 in this file" in switches, list(switches))
    if "Fix all E6026 in this file" in switches:
        changes = run(switches["Fix all E6026 in this file"])
        edits = [e for found_edits in changes.values() for e in found_edits]
        check("both chains become a switch", len(edits) == 2 and all("switch" in e["newText"] for e in edits), changes)
    renames = actions_of("naming")
    check("naming offers the project", "Fix all naming in the project" in renames, list(renames))
    if "Fix all naming in the project" in renames:
        changes = run(renames["Fix all naming in the project"])
        texts = [e["newText"] for found_edits in changes.values() for e in found_edits]
        check("declarations and uses in both files", names(changes) == ["a.djinn", "main.djinn"] and texts.count("HelperOne") == 3 and texts.count("HelperTwo") == 2, changes)
    client.close()

print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
