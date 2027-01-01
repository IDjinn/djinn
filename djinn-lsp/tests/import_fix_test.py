"""A name of the std that is not imported: the error says which namespace declares it and a quick fix adds the
import, after which the file checks."""
import os
import subprocess
import sys
import tempfile

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
runtime = os.path.abspath(os.path.join(here, "..", "..", "runtime"))
compiler = os.environ.get("DJINNC", "djinnc")

SOURCE = """import std::sys;

i32 main() {
    mut string_builder sb = string_builder();
    unsafe {
        sb.append("abc");
    }
    return (i32)sb.length;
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


def errors(text, folder, name):
    path = os.path.join(folder, name + ".djinn")
    with open(path, "w", newline="\n") as handle:
        handle.write(text)
    found = subprocess.run([compiler, path, "--check", "--std", "--runtime-dir", runtime], capture_output=True, text=True)
    return [line for line in (found.stdout + found.stderr).splitlines() if "error[" in line] or found.returncode


with tempfile.TemporaryDirectory() as folder:
    client = Client(exe)
    client.request("initialize", {"processId": None, "rootUri": uri_of(folder), "capabilities": {}, "initializationOptions": {"runtimeDir": runtime, "compilerPath": compiler}})
    client.notify("initialized", {})
    path = os.path.join(folder, "probe.djinn")
    with open(path, "w", newline="\n") as handle:
        handle.write(SOURCE)
    uri = uri_of(path)
    client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
    found = client.wait_for("textDocument/publishDiagnostics", lambda p: p["uri"].lower() == uri.lower() and any(d.get("code") == "E3001" for d in p["diagnostics"]))
    diagnostic = [d for d in found["diagnostics"] if d.get("code") == "E3001"][0]
    check("the namespace is named", "import std::text;" in diagnostic["message"], diagnostic)
    actions = client.request("textDocument/codeAction", {"textDocument": {"uri": uri}, "range": diagnostic["range"], "context": {"diagnostics": [diagnostic]}})
    mine = [a for a in actions if a["title"] == "Add 'import std::text;'"]
    check("the fix is offered", mine, actions)
    text = apply(SOURCE, mine[0], uri) if mine else SOURCE
    check("the import follows the others", text.startswith("import std::sys;\nimport std::text;\n"), text)
    check("the fixed file checks", errors(text, folder, "after") == 0, errors(text, folder, "after"))
    client.close()

print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
