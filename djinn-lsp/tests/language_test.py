"""'language:' and 'language-features:' of djinn.proj reach the compiler check, which gets a file list and not the
project."""
import os
import shutil
import sys
import tempfile
import threading

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
runtime = os.path.abspath(os.path.join(here, "..", "..", "runtime"))
compiler = os.environ.get("DJINNC", "djinnc")

SOURCE = """i32 main() {
    return missing;
}
"""

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:900]))
    if not condition:
        failures.append(name)


def checked_with(settings, wanted):
    """Whether the compiler check of a project with these lines says 'wanted', in a diagnostic or in the server's log."""
    folder = tempfile.mkdtemp(prefix="djinn-language-")
    try:
        os.makedirs(os.path.join(folder, "src"))
        with open(os.path.join(folder, "djinn.proj"), "w", encoding="utf-8") as manifest:
            manifest.write('project: "app"\nversion: "0.1.0"\n\ncompiler:\n' + settings + "  libs: []\n")
        path = os.path.join(folder, "src", "main.djinn")
        with open(path, "w", encoding="utf-8") as source:
            source.write(SOURCE)
        client = Client(exe)
        options = {"runtimeDir": runtime, "compilerPath": compiler}
        client.request("initialize", {"processId": None, "rootUri": uri_of(folder), "capabilities": {}, "initializationOptions": options})
        uri = uri_of(path)
        client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
        seen = []

        def says_it(message):
            params = message.get("params") or {}
            if message.get("method") == "window/logMessage":
                seen.append(params["message"])
                return wanted in params["message"]
            if message.get("method") == "textDocument/publishDiagnostics":
                reported = [d["message"] for d in params["diagnostics"] if d.get("source") == "djinnc"]
                seen.extend(reported)
                return any(wanted in text for text in reported)
            return False

        # reading blocks, so a timer ends a server that never says it
        timer = threading.Timer(30, client.proc.kill)
        timer.start()
        try:
            while not says_it(client.read_message()):
                pass
            return True, seen
        except EOFError:
            return False, seen
        finally:
            timer.cancel()
            client.close()
    finally:
        shutil.rmtree(folder, ignore_errors=True)


check("a 0.8 project is checked", *checked_with('  language: "0.8"\n  language-features: [namespace-externs]\n', "missing"))
check("the declared language is passed to the compiler", *checked_with('  language: "99.0"\n', "asks for language 99.0"))
check("the features are passed to the compiler", *checked_with('  language-features: ["teleport"]\n', "unknown language feature 'teleport'"))

print(len(failures), "failure(s)")
sys.exit(1 if failures else 0)
