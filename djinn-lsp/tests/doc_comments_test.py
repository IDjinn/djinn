"""'///' comments with the XML tags of C#: hover, completion, signature help, diagnostics, navigation and rename."""
import os
import subprocess
import sys
import tempfile

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
root = os.path.join(here, "fixture")
runtime = os.path.join(here, "..", "..", "runtime")

SOURCE = """namespace demo;

/// <summary>A shape with an area.</summary>
interface Measured {
    /// <summary>The area, in <c>List<i32></c> units.</summary>
    /// <returns>Never negative.</returns>
    i32 area();
}

/// <summary>
/// A square. See <see cref="Measured"/>.
/// </summary>
/// <remarks>Immutable.</remarks>
struct Square {
    i32 side;

    /// The side, written as plain text.
    i32 raw() {
        return this.side;
    }

    /// <summary>
    /// This property always returns a value &lt; 100.
    /// </summary>
    /// <value>Twice the side.</value>
    i32 doubled => this.side * 2;
}

impl Measured for Square {
    i32 area() {
        return this.side * this.side;
    }
}

/// <summary>Scales a square by <paramref name="factor"/>.</summary>
/// <typeparam name="T">The unit of measure.</typeparam>
/// <param name="shape">The square, see <see cref="Square.raw"/>.</param>
/// <param name="factor">How many times.</param>
/// <returns>The new area.</returns>
/// <seealso cref="Square"/>
i32 scale<T>(Square shape, i32 factor) {
    return shape.side * factor;
}

i32 undocumented(i32 first, i32 second) {
    return first + second;
}

/**
 * <summary>Halves a value.</summary>
 * <param name="value">What to halve.</param>
 */
i32 half(i32 value) {
    return value / 2;
}

i32 trailing = 1; /// not a comment of what follows
i32 follower() {
    return 0;
}

i32 main() {
    Square square = Square { side = 2 };
    i32 a = square.area();
    return scale(square, a) + square.doubled + square.raw();
}
"""

BROKEN = """namespace demo;

/// <summary>Broken < comment</sumary>
/// <param name="lft">Left.</param>
/// <returs>Sum.</returs>
/// <see cref="Nowhere.at_all"/>
/// <see cref="Pair.missing"/>
i32 add(i32 left, i32 right) {
    return left + right;
}

/// <summary>Half described.</summary>
/// <param name="x">X.</param>
void half(i32 x, i32 y) {
}

struct Pair {
    i32 left;
}

"""

WRITING = """namespace demo;

///
i32 mix<T>(i32 low, i32 high) {
    return low;
}

/// <summary>
/// <
/// </su
/// <see cref="Ho"/>
/// <param name=""/>
/// <see$
/// </summary>
i32 other(i32 alpha) {
    return alpha;
}

struct Holder {
    i32 count;
}

// a comment <
i32 main() {
    return 1 / 2;
}
""".replace("$\n", " \n")

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:900]))
    if not condition:
        failures.append(name)


client = Client(exe)
initialized = client.request("initialize", {"processId": None, "rootUri": uri_of(root), "capabilities": {}, "initializationOptions": {"runtimeDir": os.path.abspath(runtime), "checkOnChange": False}})
client.notify("initialized", {})
capabilities = initialized["capabilities"]
check("completion triggers inside documentation tags", {"<", "/", '"'} <= set(capabilities["completionProvider"]["triggerCharacters"]), capabilities)
check("completion items can be resolved", capabilities["completionProvider"].get("resolveProvider") is True, capabilities)


def open_document(name, text):
    uri = uri_of(os.path.join(root, "src", name))
    client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": text}})
    return uri


def position(text, needle, offset=0, occurrence=1):
    at = -1
    for _ in range(occurrence):
        at = text.index(needle, at + 1)
    at += offset
    before = text[:at]
    return {"line": before.count("\n"), "character": at - (before.rfind("\n") + 1)}


def offset_of(text, pos):
    lines = text.split("\n")
    return sum(len(line) + 1 for line in lines[:pos["line"]]) + pos["character"]


def apply(text, edits):
    for edit in sorted(edits, key=lambda e: offset_of(text, e["range"]["start"]), reverse=True):
        start = offset_of(text, edit["range"]["start"])
        end = offset_of(text, edit["range"]["end"])
        text = text[:start] + edit["newText"] + text[end:]
    return text


def at(uri, text, needle, offset=0, occurrence=1):
    return {"textDocument": {"uri": uri}, "position": position(text, needle, offset, occurrence)}


def hover(uri, text, needle, offset=0, occurrence=1):
    result = client.request("textDocument/hover", at(uri, text, needle, offset, occurrence))
    return result["contents"]["value"] if result else ""


uri = open_document("doc_probe.djinn", SOURCE)

shown = hover(uri, SOURCE, "scale(square", 1)
check("hover shows the summary", "Scales a square by `factor`." in shown, shown)
check("hover lists type parameters", "**Type parameters**" in shown and "- `T` — The unit of measure." in shown, shown)
check("hover lists parameters", "**Parameters**" in shown and "- `factor` — How many times." in shown, shown)
check("hover shows the result", "**Returns** — The new area." in shown, shown)
check("hover links a cref", "[`Square.raw`](" in shown and "#L" in shown, shown)
check("hover shows see also", "**See also**" in shown and "[`Square`](" in shown, shown)
check("hover has no raw tags", "<summary>" not in shown and "<param" not in shown, shown)

shown = hover(uri, SOURCE, "Square square", 1)
check("hover of a type shows remarks", "**Remarks**" in shown and "Immutable." in shown and "[`Measured`](" in shown, shown)

shown = hover(uri, SOURCE, "square.area()", 8)
check("an implementation inherits the interface documentation", "The area, in `List<i32>` units." in shown and "Never negative." in shown, shown)

shown = hover(uri, SOURCE, "square.doubled", 8)
check("hover of a property shows its value", "(property)" in shown and "returns a value \\< 100." in shown and "**Value** — Twice the side." in shown, shown)

shown = hover(uri, SOURCE, "square.raw();", 8)
check("a plain /// comment is shown as before", "The side, written as plain text." in shown, shown)

shown = hover(uri, SOURCE, "i32 half(", 4)
check("a /** */ block documents too", "Halves a value." in shown and "- `value` — What to halve." in shown and "*" not in shown.split("**Parameters**")[0].split("```")[-1], shown)

shown = hover(uri, SOURCE, "follower()", 1)
check("a trailing comment does not document the next declaration", "not a comment of what follows" not in shown, shown)

shown = hover(uri, SOURCE, "i32 factor)", 5)
check("hover of a parameter shows its <param>", "How many times." in shown, shown)

shown = hover(uri, SOURCE, 'cref="Square.raw"', 14)
check("hover on a cref shows the declaration", "raw" in shown and "plain text" in shown, shown)

shown = hover(uri, SOURCE, "<remarks>", 3)
check("hover on a tag explains it", shown.startswith("`<remarks>`"), shown)

symbols = client.request("textDocument/documentSymbol", {"textDocument": {"uri": uri}})
square = [s for s in symbols if s["name"] == "Square"]
members = {c["name"]: c["kind"] for s in square for c in s.get("children", [])}
check("a property is a symbol of its type", members.get("doubled") == 7, members)

folds = client.request("textDocument/foldingRange", {"textDocument": {"uri": uri}})
first = position(SOURCE, "/// <summary>\n/// A square")["line"]
check("consecutive /// lines fold as a comment", any(f.get("kind") == "comment" and f["startLine"] == first and f["endLine"] == first + 3 for f in folds), folds)

result = client.request("textDocument/definition", at(uri, SOURCE, 'cref="Square.raw"', 14))
target = result[0] if isinstance(result, list) and result else result
check("definition from a cref", target and target["range"]["start"]["line"] == position(SOURCE, "i32 raw()")["line"], result)

result = client.request("textDocument/definition", at(uri, SOURCE, 'paramref name="factor"', 17))
target = result[0] if isinstance(result, list) and result else result
check("definition from a paramref", target and target["range"]["start"]["line"] == position(SOURCE, "i32 scale<T>")["line"], result)

references = client.request("textDocument/references", dict(at(uri, SOURCE, "i32 factor)", 5), context={"includeDeclaration": True}))
lines = sorted(r["range"]["start"]["line"] for r in references)
expected = sorted(position(SOURCE, needle)["line"] for needle in ['paramref name="factor"', 'param name="factor"', "i32 factor)", "shape.side * factor"])
check("references include the documentation", lines == expected, references)

highlights = client.request("textDocument/documentHighlight", at(uri, SOURCE, "i32 factor)", 5))
check("highlight includes the documentation", len(highlights) == 4, highlights)

renamed = client.request("textDocument/rename", dict(at(uri, SOURCE, 'param name="factor"', 14), newName="times"))
text = apply(SOURCE, renamed["changes"][uri]) if renamed else ""
check("rename from the documentation changes code and comment", text.count("times") >= 4 and 'name="factor"' not in text and "side * times" in text, renamed)

renamed = client.request("textDocument/rename", dict(at(uri, SOURCE, "struct Square", 8), newName="Block"))
text = apply(SOURCE, renamed["changes"][uri]) if renamed else ""
check("rename of a type changes its crefs", 'cref="Block.raw"' in text and '<seealso cref="Block"/>' in text and "struct Block" in text, text)

call = position(SOURCE, "square, a)", 8)
signature = client.request("textDocument/signatureHelp", {"textDocument": {"uri": uri}, "position": call})
first_signature = signature["signatures"][0] if signature else {}
documentation = str(first_signature.get("documentation", ""))
parameters = str(first_signature.get("parameters", ""))
check("signature help shows the summary only", "Scales a square" in documentation and "**Returns**" not in documentation, signature)
check("signature help documents each parameter", "How many times." in parameters and "The square, see" in parameters, signature)

items = client.request("textDocument/completion", at(uri, SOURCE, "square.raw();", 7))
items = items["items"] if isinstance(items, dict) else items
area = [i for i in items if i["label"] == "area"]
check("completion items carry resolve data", area and "data" in area[0], items[:5])
resolved = client.request("completionItem/resolve", area[0]) if area else {}
check("resolving an item adds its documentation", "units." in str(resolved.get("documentation", "")), resolved)

diagnostics = client.wait_for("textDocument/publishDiagnostics", lambda p: p["uri"].lower() == uri.lower())["diagnostics"]
doc_codes = [d for d in diagnostics if str(d.get("code", "")).startswith("doc-")]
check("well formed comments have no findings", not doc_codes, doc_codes)

broken = open_document("doc_broken.djinn", BROKEN)
diagnostics = client.wait_for("textDocument/publishDiagnostics", lambda p: p["uri"].lower() == broken.lower() and len(p["diagnostics"]) > 0)["diagnostics"]
found = [d for d in diagnostics if str(d.get("code", "")).startswith("doc-")]
by_code = {}
for d in found:
    by_code.setdefault(d["code"], []).append(d)


def on(code, needle):
    line = position(BROKEN, needle)["line"]
    return [d for d in by_code.get(code, []) if d["range"]["start"]["line"] == line]


def fixes(diagnostic):
    actions = client.request("textDocument/codeAction", {"textDocument": {"uri": broken}, "range": diagnostic["range"], "context": {"diagnostics": [diagnostic]}})
    return [a for a in actions if a["kind"] == "quickfix"]


def fixed(diagnostic, title):
    for action in fixes(diagnostic):
        if title in action["title"]:
            return apply(BROKEN, action["edit"]["changes"][broken])
    return ""


check("a stray '<' is reported", on("doc-xml", "Broken <"), found)
check("a wrong parameter name is reported", on("doc-param", 'name="lft"'), found)
check("an unknown tag is reported", on("doc-unknown-tag", "<returs>"), found)
check("an unresolved member is a warning", on("doc-cref", "Pair.missing") and on("doc-cref", "Pair.missing")[0]["severity"] == 2, found)
check("a missing parameter is reported", on("doc-missing-param", "void half"), found)

stray = [d for d in on("doc-xml", "Broken <") if fixes(d)]
check("xml findings offer a fix", stray, on("doc-xml", "Broken <"))
if on("doc-param", 'name="lft"'):
    text = fixed(on("doc-param", 'name="lft"')[0], "Rename to 'left'")
    check("the parameter name can be corrected", 'name="left">Left.' in text, text)
if on("doc-unknown-tag", "<returs>"):
    text = fixed(on("doc-unknown-tag", "<returs>")[0], "Rename to <returns>")
    check("both names of a misspelled tag are corrected", "<returns>Sum.</returns>" in text, text)
if on("doc-missing-param", "void half"):
    text = fixed(on("doc-missing-param", "void half")[0], 'Add <param name="y">')
    check("a missing <param> can be added", '/// <param name="x">X.</param>\n/// <param name="y"></param>\nvoid half' in text, text)

actions = client.request("textDocument/codeAction", {"textDocument": {"uri": uri}, "range": {"start": position(SOURCE, "i32 undocumented", 4), "end": position(SOURCE, "i32 undocumented", 4)}, "context": {"diagnostics": []}})
add = [a for a in actions if a["title"] == "Add documentation comment to 'undocumented'"]
check("an undocumented declaration offers a comment", add and add[0]["kind"] == "refactor.rewrite", actions)
text = apply(SOURCE, add[0]["edit"]["changes"][uri]) if add else ""
check("the comment has a tag for each parameter", '/// <summary>\n/// \n/// </summary>\n/// <param name="first"></param>\n/// <param name="second"></param>\n/// <returns></returns>\ni32 undocumented' in text, text)

actions = client.request("textDocument/codeAction", {"textDocument": {"uri": uri}, "range": {"start": position(SOURCE, "i32 scale<T>", 4), "end": position(SOURCE, "i32 scale<T>", 4)}, "context": {"diagnostics": []}})
check("a documented declaration offers none", not [a for a in actions if a["title"].startswith("Add documentation")], actions)

writing = open_document("doc_writing.djinn", WRITING)


def complete(needle, offset, trigger=None, occurrence=1):
    params = at(writing, WRITING, needle, offset, occurrence)
    if trigger:
        params["context"] = {"triggerKind": 2, "triggerCharacter": trigger}
    result = client.request("textDocument/completion", params)
    return result["items"] if isinstance(result, dict) else (result or [])


def labels(items):
    return [i["label"] for i in sorted(items, key=lambda i: i.get("sortText", i["label"]))]


items = complete("///\ni32 mix", 3, "/")
template = [i for i in items if i["label"] == "/// documentation comment"]
check("an empty /// line offers the whole comment", template, labels(items))
snippet = template[0]["textEdit"]["newText"] if template else ""
check("the template follows the declaration", snippet == '/// <summary>\n/// $1\n/// </summary>\n/// <typeparam name="T">$2</typeparam>\n/// <param name="low">$3</param>\n/// <param name="high">$4</param>\n/// <returns>$5</returns>', snippet)

result = client.request("djinn/docTemplate", at(writing, WRITING, "///\ni32 mix", 3))
check("djinn/docTemplate returns the same snippet", result and result["snippet"] == snippet and result["range"]["start"]["character"] == 0, result)
result = client.request("djinn/docTemplate", at(writing, WRITING, "/// <summary>", 3))
check("djinn/docTemplate ignores an existing comment", result is None, result)

items = complete("/// <\n", 5, "<")
names = labels(items)
check("after '<' the missing tags come first", names[:1] == ['param name="alpha"'] and "returns" in names and "see cref" in names, names)

items = complete("/// </su\n", 8)
check("'</' completes the open element", labels(items) == ["</summary>"], labels(items))

items = complete('cref="Ho"', 8)
check("cref completes declarations", "Holder" in labels(items), labels(items))

items = complete('name=""', 6, '"')
check("name completes the parameters", labels(items) == ["alpha"], labels(items))

items = complete("/// <see \n", 9)
check("attributes of a tag are completed", labels(items) == ["cref", "href", "langword"], labels(items))

check("'<' outside documentation completes nothing", not complete("a comment <", 11, "<"), "")
check("'/' in code completes nothing", not complete("1 / 2", 3, "/"), "")

client.close()

# a file the compiler accepts keeps the findings of the documentation rules
with tempfile.TemporaryDirectory() as folder:
    clean = os.path.join(folder, "clean.djinn")
    with open(clean, "w", encoding="utf-8", newline="\n") as handle:
        handle.write('namespace probe;\n\n/// <summary>Twice.</summary>\n/// <param name="valu">Value.</param>\ni32 twice(i32 value) {\n    return value * 2;\n}\n\ni32 main() {\n    return twice(1);\n}\n')
    run = subprocess.run([exe, "diagnostics", clean], capture_output=True, text=True, timeout=120)
    check("the command line reports doc findings in a file that compiles", "doc-param" in run.stdout, run.stdout + run.stderr)

print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
