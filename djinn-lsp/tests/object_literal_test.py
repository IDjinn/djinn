"""The fields of an object literal: hover on '.name' and on reads of it, and completion after the '.'."""
import os
import sys

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
root = os.path.join(here, "fixture")
runtime = os.path.join(here, "..", "..", "runtime")

SOURCE = """namespace demo;

struct Point { public i32 x; }

void main() {
    object json = {
        .first = {
            .second = {
                .third = "Hello, World!",
                .count = 3
            }
        }
    };
    object copy = json.first.second.third;
    auto step = json.first.second.
    Point p = { .x = 1 };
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
uri = uri_of(os.path.join(root, "src", "object_literal_probe.djinn"))
client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
lines = SOURCE.split("\n")


def position(line, text, offset=1):
    return {"line": line, "character": lines[line].index(text) + offset}


def hover(line, text):
    answer = client.request("textDocument/hover", {"textDocument": {"uri": uri}, "position": position(line, text)})
    return answer["contents"]["value"] if answer else ""


check("hover on a field of a nested literal", "(field) str third" in hover(8, "third"), hover(8, "third"))
check("hover on a number field", "(field) i32 count" in hover(9, "count"), hover(9, "count"))
check("hover on a nested object field", "(field) object second" in hover(7, "second"), hover(7, "second"))
check("hover on a read of a literal field", "(field) str third" in hover(13, "third"), hover(13, "third"))
check("hover on a field of a typed literal", "(field) " in hover(15, ".x") or "x" in hover(15, "x ="), hover(15, "x ="))

definition = client.request("textDocument/definition", {"textDocument": {"uri": uri}, "position": position(13, "third")})
check("a read goes to the field in the literal", len(definition) == 1 and definition[0]["range"]["start"]["line"] == 8, definition)

answer = client.request("textDocument/completion", {"textDocument": {"uri": uri}, "position": position(14, "second.", 7)})
labels = [item["label"] for item in answer["items"]]
check("completion lists the fields of the literal", labels == ["third", "count"], labels[:10])

client.close()
print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
