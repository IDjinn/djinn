"""Hover and completion of the words of `[Platform(...)]`."""
import os
import sys

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
root = os.path.join(here, "fixture")
runtime = os.path.join(here, "..", "..", "runtime")

SOURCE = """namespace demo;

[Platform(native)]
struct Handle {
    i32 value;
}
"""

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:600]))
    if not condition:
        failures.append(name)


client = Client(exe)
client.request("initialize", {"processId": None, "rootUri": uri_of(root), "capabilities": {}, "initializationOptions": {"runtimeDir": os.path.abspath(runtime), "checkOnChange": False}})
client.notify("initialized", {})
uri = uri_of(os.path.join(root, "src", "platform_words_probe.djinn"))
client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
character = SOURCE.split("\n")[2].index("native")

answer = client.request("textDocument/hover", {"textDocument": {"uri": uri}, "position": {"line": 2, "character": character + 1}})
value = answer["contents"]["value"] if answer else ""
check("hover says what native is", "Every target but the web" in value, value)

answer = client.request("textDocument/completion", {"textDocument": {"uri": uri}, "position": {"line": 2, "character": character}})
labels = {item["label"] for item in answer["items"]}
check("completion offers the platform words only", {"native", "desktop", "web"} <= labels and "struct" not in labels, labels)
client.close()
print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
