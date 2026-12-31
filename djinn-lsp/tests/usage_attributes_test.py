"""nameof, defaults of generic parameters, and declarations after [Suppress] and [Assume]."""
import os
import sys

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
root = os.path.join(here, "fixture")
runtime = os.path.join(here, "..", "..", "runtime")

SOURCE = """namespace demo;

struct Point { public i32 x; }
struct Box<T = i32> { public T value; }
struct config : bool;

i32 sum<config opt = (config)false>(i32 left, i32 right) {
    return left + right;
}

[Assume(result != null)]
Point*? same([Assume(given != null)] Point*? given) {
    return given;
}

i32 main() {
    [Suppress(E6034)] Point kept = { .x = 1 };
    [Assume(known != null)] Point*? known = &kept;
    str name = nameof(kept);
    Box box = { .value = 2 };
    return known.x + sum(kept.x, 2) + box.value;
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
uri = uri_of(os.path.join(root, "src", "usage_attributes_probe.djinn"))
client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
lines = SOURCE.split("\n")


def hover(start, text):
    line = next(i for i, content in enumerate(lines) if start in content)
    where = {"line": line, "character": lines[line].index(text) + 1}
    answer = client.request("textDocument/hover", {"textDocument": {"uri": uri}, "position": where})
    return answer["contents"]["value"] if answer else ""


for start, text, wanted in [
    ("return known", "known", "Point*? known"),
    ("return known", "kept", "Point kept"),
    ("return known", "sum", "i32 sum"),
    ("return known", "box", "Box box"),
    ("return known", "value", "T value"),
    ("return left", "left", "i32 left"),
    ("return given", "given", "Point*? given"),
    ("str name", "nameof", "nameof"),
    ("str name", "kept", "Point kept"),
]:
    check("hover on '" + text + "' in '" + start + "'", wanted in hover(start, text), hover(start, text))

client.request("shutdown", None)
sys.exit(1 if failures else 0)
