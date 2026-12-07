"""'struct Name : opaque base;' and 'struct Name : transparent base { ... }' are declarations of their own."""
import os
import sys

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
root = os.path.join(here, "fixture")
runtime = os.path.join(here, "..", "..", "runtime")

SOURCE = """namespace demo;

struct Handle : opaque void*;

struct Duration : transparent i64 {
    public static Duration from_millis(i64 value) => value * 1000;

    public i64 as_millis() => this / 1000;
}

i32 main() {
    Duration d = Duration.from_millis(3);
    return (i32)d.as_millis();
}
"""

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:600]))
    if not condition:
        failures.append(name)


client = Client(exe)
client.request("initialize", {"processId": None, "rootUri": uri_of(root), "capabilities": {}, "initializationOptions": {"runtimeDir": os.path.abspath(runtime), "checkOnChange": False}})
uri = uri_of(os.path.join(root, "src", "opaque_probe.djinn"))
client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
symbols = client.request("textDocument/documentSymbol", {"textDocument": {"uri": uri}})
names = [s["name"] for s in symbols]
check("the aliases and what follows are separate symbols", {"Handle", "Duration", "main"} <= set(names), names)
handle = [s for s in symbols if s["name"] == "Handle"]
check("the opaque alias ends on its own line", handle and handle[0]["range"]["end"]["line"] == 2, handle)
duration = [s for s in symbols if s["name"] == "Duration"]
members = [c["name"] for s in duration for c in s.get("children", [])]
check("the body of an alias lists its methods", {"from_millis", "as_millis"} <= set(members), members)
client.close()
print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
