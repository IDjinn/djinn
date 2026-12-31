"""A 'mut' method is a member with its own name, and does not hide the ones around it."""
import os
import sys

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
root = os.path.join(here, "fixture")
runtime = os.path.join(here, "..", "..", "runtime")

SOURCE = """namespace demo;

interface Step {
    mut void next();
}

struct Counter {
    i32 value;

    public i32 get() { return this.value; }
    public mut void add(i32 step) { this.value = this.value + step; }
    public unsafe mut array<i32> items() { return array<i32>(); }
}

void twice(mut Counter* counter) {
    counter.add(1);
}
"""

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:600]))
    if not condition:
        failures.append(name)


def flatten(symbols):
    for symbol in symbols:
        yield symbol
        yield from flatten(symbol.get("children", []))


client = Client(exe)
client.request("initialize", {"processId": None, "rootUri": uri_of(root), "capabilities": {}, "initializationOptions": {"runtimeDir": os.path.abspath(runtime), "checkOnChange": False}})
uri = uri_of(os.path.join(root, "src", "mut_method_probe.djinn"))
client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
symbols = client.request("textDocument/documentSymbol", {"textDocument": {"uri": uri}})
members = {s["name"]: [c["name"] for c in s.get("children", [])] for s in symbols}
check("mut methods are members", members.get("Counter") == ["value", "get", "add", "items"], members)
check("an interface method can be mut", members.get("Step") == ["next"], members)
check("the function after them is a symbol", "twice" in members, members)
hover = str(client.request("textDocument/hover", {"textDocument": {"uri": uri}, "position": {"line": 15, "character": 13}}))
check("a call finds the mut method", "add" in hover and "i32 step" in hover, hover)
client.close()
print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
