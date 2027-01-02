"""Reflection in the editor: 'typeof(T)', 'T#fields', 'is Struct s' and the inferred type of 'var'."""
import json
import os
import sys
import tempfile

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
repository = os.path.abspath(os.path.join(here, "..", ".."))
exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe"))
compiler = sys.argv[2] if len(sys.argv) > 2 else os.environ.get("DJINNC", "djinnc")
root = tempfile.mkdtemp(prefix="djinn-reflection-")

SOURCE = """namespace demo;

struct Point { i32 x; i32 y; i32 sum() { return this.x + this.y; } }
enum Color { RED, BLUE }

i32 main() {
    mut i32 total = 0;
    var info = typeof(Point);
    for (var field in Point#fields) {
        total = total + field.type.size;
    }
    for (var variant in Reflection.enumeration(typeof(Color)).variants) {
        total = total + (i32)variant.value;
    }
    if (typeof(Point) is Struct s) {
        total = total + s.alignment;
    }
    return total + info.size;
}
"""

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:700]))
    if not condition:
        failures.append(name)


def spot(text, needle, inside=0):
    at = text.index(needle) + inside
    line = text.count("\n", 0, at)
    return {"line": line, "character": at - (text.rfind("\n", 0, at) + 1)}


path = os.path.join(root, "reflection_probe.djinn")
with open(path, "w", newline="\n") as handle:
    handle.write(SOURCE)
client = Client(exe)
try:
    options = {"runtimeDir": os.path.join(repository, "runtime"), "compilerPath": os.path.abspath(compiler)}
    capabilities = client.request("initialize", {"processId": None, "rootUri": uri_of(root), "capabilities": {}, "initializationOptions": options})
    check("'#' opens the completion", "#" in capabilities["capabilities"]["completionProvider"]["triggerCharacters"], capabilities)
    client.notify("initialized", {})
    uri = uri_of(path)
    document = {"uri": uri}
    client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})

    def hover(needle, inside=0):
        return json.dumps(client.request("textDocument/hover", {"textDocument": document, "position": spot(SOURCE, needle, inside)}))

    def definition(needle, inside=0):
        found = client.request("textDocument/definition", {"textDocument": document, "position": spot(SOURCE, needle, inside)})
        return [os.path.basename(item["uri"]) for item in found]

    def completion(text, needle):
        global version
        version += 1
        client.notify("textDocument/didChange", {"textDocument": {"uri": uri, "version": version}, "contentChanges": [{"text": text}]})
        found = client.request("textDocument/completion", {"textDocument": document, "position": spot(text, needle, len(needle))})
        return [item["label"] for item in found["items"]]

    version = 1
    # before the check of the compiler answers, and with what it said
    for moment in ("from the code", "from the compiler"):
        check("var of typeof, " + moment, "TypeInfo" in hover("info = "), hover("info = "))
        check("var of a query, " + moment, "FieldInfo" in hover("field in"), hover("field in"))
        check("var of a table, " + moment, "VariantInfo" in hover("variant in"), hover("variant in"))
        if moment == "from the code":
            while client.read_message().get("method") != "workspace/inlayHint/refresh":
                pass
    hints = client.request("textDocument/inlayHint", {"textDocument": document, "range": {"start": {"line": 0, "character": 0}, "end": {"line": 100, "character": 0}}})
    labels = sorted(h["label"] for h in hints if h.get("kind") == 1)
    check("the types of 'var' are shown", labels == [": FieldInfo", ": TypeInfo*", ": VariantInfo"], labels)

    check("hover on typeof", "typeof" in hover("typeof(Point);") and "TypeInfo" in hover("typeof(Point);"), hover("typeof(Point);"))
    check("hover on a query", "FieldList" in hover("#fields", 1), hover("#fields", 1))
    check("hover on a field of the information", "TypeInfo* type" in hover("type.size"), hover("type.size"))
    check("hover on the kind of a pattern", "TypeInfoExt" in hover("Struct s"), hover("Struct s"))
    check("hover on the variable of a pattern", "TypeInfoExt" in hover("s.alignment"), hover("s.alignment"))
    check("definition of a query", definition("#fields", 1) == ["member_lists.djinn"], definition("#fields", 1))
    check("definition of a member of typeof", "type_info.djinn" in " ".join(definition("size;\n}")), definition("size;\n}"))
    check("definition of a member of a pattern", definition("alignment") == ["type_info.djinn"], definition("alignment"))

    queries = completion(SOURCE.replace("Point#fields", "Point#"), "Point#")
    check("completion after '#'", queries == ["fields", "methods", "properties", "attributes", "constructors", "interfaces"], queries)
    members = completion(SOURCE.replace("typeof(Point);", "typeof(Point).;"), "typeof(Point).")
    check("completion after typeof", "isStruct" in members and "size" in members and "RED" not in members, members)
    fields = completion(SOURCE.replace("field.type.size", "field."), "field.")
    check("completion of the variable of a loop", "offset" in fields and "type" in fields and "RED" not in fields, fields)
    kinds = completion(SOURCE.replace("is Struct s", "is "), "typeof(Point) is ")
    check("completion after 'is'", kinds == ["Struct", "Enum", "Union", "Interface"], kinds)
    described = completion(SOURCE.replace("s.alignment", "s."), "total + s.")
    check("completion of the variable of a pattern", "fields" in described and "typeArguments" in described, described)
    client.close()
finally:
    os.remove(path)
print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
