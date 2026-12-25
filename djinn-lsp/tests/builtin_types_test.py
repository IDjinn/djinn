"""The numbers, the intrinsics and the traits of the language: definition, hover, members and completion."""
import os
import sys

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
root = os.path.join(here, "fixture")
repository = os.path.abspath(os.path.join(here, "..", ".."))

SOURCE = """namespace demo;
import std::types;
import std::types::constraints;

interface Named {
    /// <summary>The name to show.</summary>
    i32 label() => 7;
}

struct First : Named;
struct Second { i32 id; }
impl Named for First, Second;

i32 main() {
    i32 count = 5;
    u8w small = 1;
    f64 ratio = 1.5;
    i32 limit = i32.MAX_VALUE;
    i32 kept = count.clamp(0, 10);
    f64 rounded = ratio.round();
    u64 bits = float_bits(ratio);
    usize width = sizeof(i64);
    bool whole = type_trait(i32, integer);
    bool record = type_trait(Second, struct);
    bool same = same_type(i32, u8);
    Second second = { .id = 1 };
    str text = "a";
    string owned = text.trim() + "b";
    i32 at = owned.indexOf("b");
    return second.label() + count.
}
"""


def main():
    client = Client(exe)
    client.request("initialize", {"rootUri": uri_of(root), "capabilities": {},
                                  "initializationOptions": {"runtimeDir": os.path.join(repository, "runtime"),
                                                            "stdDir": os.path.join(repository, "std"),
                                                            "checkOnChange": False}})
    client.notify("initialized", {})
    uri = uri_of(os.path.join(root, "builtin.djinn"))
    client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
    failures = []

    def at(line_text, word, shift=0):
        for number, line in enumerate(SOURCE.split("\n")):
            if line_text in line:
                return {"textDocument": {"uri": uri}, "position": {"line": number, "character": line.index(line_text) + line_text.index(word) + shift}}
        raise AssertionError(line_text)

    def check(line_text, word, path, declaration, documented):
        where = at(line_text, word, 1)
        found = client.request("textDocument/definition", where)
        if not found:
            failures.append(f"{word} in '{line_text}': no definition")
        else:
            target = found[0]["uri"]
            if not target.endswith(path):
                failures.append(f"{word} in '{line_text}': {target}, not {path}")
            elif path != "builtin.djinn":
                with open(os.path.join(repository, path), encoding="utf-8") as file:
                    line = file.read().split("\n")[found[0]["range"]["start"]["line"]]
                if declaration not in line:
                    failures.append(f"{word} in '{line_text}': went to '{line}'")
        hover = client.request("textDocument/hover", where)
        text = hover["contents"]["value"] if hover else ""
        if documented not in text:
            failures.append(f"{word} in '{line_text}': hover {text!r}")

    check("i32 count = 5", "i32", "std/types/integers.djinn", "struct i32", "signed 32-bit integer")
    check("u8w small", "u8w", "std/types/integers.djinn", "struct u8", "unsigned 8-bit integer")
    check("f64 ratio", "f64", "std/types/floats.djinn", "struct f64", "15 digits")
    check("i32.MAX_VALUE", "MAX_VALUE", "std/types/numbers.djinn", "MAX_VALUE", "largest possible value")
    check("count.clamp", "clamp", "std/types/numbers.djinn", "clamp", "Limits the number")
    check("ratio.round", "round", "std/types/numbers.djinn", "round", "nearest whole number")
    check("float_bits(ratio)", "float_bits", "runtime/declarations/intrinsics.djinn", "float_bits", "bits of a floating-point")
    check("sizeof(i64)", "sizeof", "runtime/declarations/intrinsics.djinn", "sizeof", "size of a type")
    check("type_trait(i32", "type_trait", "runtime/declarations/intrinsics.djinn", "type_trait", "Asks something")
    check("(i32, integer)", "integer", "runtime/declarations/traits.djinn", "integer", "is an integer")
    check("(Second, struct)", "struct", "runtime/declarations/traits.djinn", "struct", "is a struct")
    check("same_type(i32", "same_type", "runtime/declarations/intrinsics.djinn", "same_type", "two types are the same")
    check("second.label", "label", "builtin.djinn", "label", "The name to show")
    check("text.trim", "trim", "std/types/text_methods.djinn", "trim", "both ends")
    check("owned.indexOf", "indexOf", "std/types/text_methods.djinn", "indexOf", "first occurrence")

    where = at("+ count.", "count.", len("count."))
    names = {item["label"] for item in client.request("textDocument/completion", where)["items"]}
    for name in ("clamp", "isEven", "countOnes", "abs"):
        if name not in names:
            failures.append(f"completion after 'count.': no {name}")

    client.close()
    if failures:
        print("\n".join(failures))
        sys.exit(1)
    print("builtin types: ok")


main()
