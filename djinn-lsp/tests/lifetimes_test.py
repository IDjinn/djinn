"""Lifetimes ('a) do not hide the declarations, parameters and locals around them, and a char stays a char."""
import os
import sys

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
root = os.path.join(here, "fixture")
runtime = os.path.join(here, "..", "..", "runtime")

SOURCE = """namespace demo;

struct Token<'a> {
    str<'a> text;
}

i32*'a nearer<'a, 'b : 'a>(i32*'a first, i32*'b second) {
    return first;
}

str<'a> pick<'a>(str<'a> words, str key) {
    str<'a> chosen = words;
    char c = 'a';
    return chosen;
}

i32 main() {
    i32 x = 3;
    return *nearer(&x, &x);
}
"""

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:600]))
    if not condition:
        failures.append(name)


def hover(line, column):
    answer = client.request("textDocument/hover", {"textDocument": {"uri": uri}, "position": {"line": line, "character": column}})
    return str(answer)


client = Client(exe)
client.request("initialize", {"processId": None, "rootUri": uri_of(root), "capabilities": {}, "initializationOptions": {"runtimeDir": os.path.abspath(runtime), "checkOnChange": False}})
uri = uri_of(os.path.join(root, "src", "lifetime_probe.djinn"))
client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
symbols = client.request("textDocument/documentSymbol", {"textDocument": {"uri": uri}})
names = [s["name"] for s in symbols]
check("every declaration is a symbol", {"Token", "nearer", "pick", "main"} <= set(names), names)
members = [c["name"] for s in symbols if s["name"] == "Token" for c in s.get("children", [])]
check("a field with a lifetime is a member", members == ["text"], members)
check("a parameter keeps its type", "str<'a> words" in hover(11, 21), hover(11, 21))
check("a local keeps its type", "chosen" in hover(13, 12), hover(13, 12))
check("a parameter after a pointer lifetime", "first" in hover(7, 12), hover(7, 12))
client.close()
print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
