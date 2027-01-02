"""Inlay hints: the type of 'auto', the names of the parameters of a call and the 'return this;' of a method."""
import json
import os
import sys
import tempfile

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
repository = os.path.abspath(os.path.join(here, "..", ".."))
exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe"))
compiler = sys.argv[2] if len(sys.argv) > 2 else os.environ.get("DJINNC", "djinnc")
# a folder of its own: the hints come from a type check, which an error in a neighbour file would stop
root = tempfile.mkdtemp(prefix="djinn-inlay-")

SOURCE = """namespace demo;

struct Counter {
    mut i32 total;
    public mut this add(i32 amount) {
        this.total = this.total + amount;
    }
}

i32 area(i32 width, i32 height) {
    return width * height;
}

i32 main() {
    mut Counter counter = {};
    counter.add(5);
    auto size = area(3, 4);
    auto width = 2;
    return area(width, height: size);
}
"""

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:900]))
    if not condition:
        failures.append(name)


path = os.path.join(root, "inlay_probe.djinn")
with open(path, "w", newline="\n") as handle:
    handle.write(SOURCE)
try:
    client = Client(exe)
    options = {"runtimeDir": os.path.join(repository, "runtime"), "compilerPath": os.path.abspath(compiler)}
    capabilities = client.request("initialize", {"processId": None, "rootUri": uri_of(root), "capabilities": {}, "initializationOptions": options})
    check("the server offers inlay hints", capabilities["capabilities"].get("inlayHintProvider") is True, capabilities)
    client.notify("initialized", {})
    uri = uri_of(path)
    client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
    # the server's request has no params, which wait_for needs
    while client.read_message().get("method") != "workspace/inlayHint/refresh":
        pass
    everything = {"start": {"line": 0, "character": 0}, "end": {"line": 100, "character": 0}}
    hints = client.request("textDocument/inlayHint", {"textDocument": {"uri": uri}, "range": everything})
    lines = SOURCE.split("\n")
    shown = sorted((h["position"]["line"], lines[h["position"]["line"]][:h["position"]["character"]].strip(), h["label"]) for h in hints)
    expected = sorted([
        (5, "this.total = this.total + amount;", "return this;"),
        (15, "counter.add(", "amount:"),
        (16, "auto size", ": i32"),
        (16, "auto size = area(", "width:"),
        (16, "auto size = area(3,", "height:"),
        (17, "auto width", ": i32"),
    ])
    check("types, parameter names and 'return this;'", shown == expected, shown)
    symbols = client.request("textDocument/documentSymbol", {"textDocument": {"uri": uri}})
    check("a method that returns 'this' is a symbol", '"add"' in json.dumps(symbols), symbols)
    chained = {"textDocument": {"uri": uri}, "position": {"line": 15, "character": 13}}
    hover = client.request("textDocument/hover", chained)
    check("hover shows the method with 'this'", "this add" in json.dumps(hover), hover)
    client.close()
finally:
    os.remove(path)
print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
