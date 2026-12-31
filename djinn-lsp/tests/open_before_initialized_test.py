"""A file opened before 'initialized', which looks for the compiler, is checked and does not end the server."""
import os
import sys
import time

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe"))
root = os.path.join(here, "fixture")
runtime = os.path.join(here, "..", "..", "runtime")

SOURCE = """i32 main() {
    return missing;
}
"""

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:600]))
    if not condition:
        failures.append(name)


client = Client(exe)
client.request("initialize", {"processId": None, "rootUri": None, "capabilities": {}, "initializationOptions": {"runtimeDir": os.path.abspath(runtime)}})
uri = uri_of(os.path.join(root, "open_before_probe.djinn"))
client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
# longer than the delay of a check after an open
time.sleep(1)
try:
    symbols = client.request("textDocument/documentSymbol", {"textDocument": {"uri": uri}})
except (EOFError, OSError) as error:
    check("the server is alive after the delay of the check", False, error)
    sys.exit(1)
check("the server is alive after the delay of the check", [s["name"] for s in symbols] == ["main"], symbols)
# the file is not on disk: a changed one is given to the compiler from memory
client.notify("textDocument/didChange", {"textDocument": {"uri": uri, "version": 2}, "contentChanges": [{"text": SOURCE + "\n"}]})
published = client.wait_for("textDocument/publishDiagnostics", lambda p: any(d.get("code") == "E3002" for d in p["diagnostics"]), timeout=60)
check("the file is checked without 'initialized'", published["diagnostics"], published)
client.close()
print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
