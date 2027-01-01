"""The compiler's hint E6026 (one value compared with several constants) has a quick fix that writes the switch, and the
fixed file still checks and runs the same."""
import os
import subprocess
import sys
import tempfile

from lsp_client import Client, uri_of

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")
runtime = os.path.abspath(os.path.join(here, "..", "..", "runtime"))
compiler = os.environ.get("DJINNC", "djinnc")

SOURCE = """enum Color { RED, GREEN, BLUE, BLACK }

i32 chain(i32 x) {
    if (x == 1) {
        return 10;
    } else if (x == 2 || x == 3) {
        mut i32 twice = x * 2;
        return twice;
    } else if (x == 4) {
        return 40;
    } else {
        return 0;
    }
}

i32 either(Color c) {
    if ((c == Color::RED) || c == Color::GREEN) { return 1; }
    if (c == Color::BLUE) { return 1; }
    if (c == Color::BLACK) { return 2; }
    return 0;
}

i32 words(str w) {
    if (w == "a") { return 1; }
    if (w == "b") { return 2; }
    if (w == "c") return 3;
    if (w.length == 0) { return 4; }
    return 0;
}

// what only an 'if' can say stays out of the 'switch'
i32 guarded(i32 x, bool ready, i32 other) {
    if (x == 1) return 1;
    if (x == 2) return 2;
    if (x == 3) return 3;
    if (x == 4 && ready) return 4;
    if (x == other) return 5;
    return 0;
}

i32 stopped(i32 x, bool quit) {
    mut i32 n = 0;
    while (n < 3) {
        n = n + 1;
        if (x == 1) continue;
        if (x == 2) continue;
        if (x == 3) continue;
        if (x == 4) { if (quit) break; continue; }
    }
    return n;
}

i32 explained(i32 x) {
    if (x == 1) {
        return 1;
    }
    if (x == 2 || x == 3
        || x == 4) {
        return 2;
    }
    // no version has it
    if (x == 5) {
        return 3;
    }
    return 0;
}

i32 otherwise(i32 x) {
    if (x == 1) {
        return 1;
    // the rest of the small ones
    } else if (x == 2) {
        return 2;
    } else if (x == 3) {
        return 3;
    }
    // anything else
    else {
        return 0;
    }
}

i32 main() {
    if (explained(5) != 3 || otherwise(2) != 2) return 2;
    if (guarded(4, true, 0) != 4 || stopped(4, true) != 1) return 1;
    return chain(1) + chain(3) * 2 + either(Color::BLUE) * 100 + words("c") * 1000;
}
"""

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else "  " + str(detail)[:1500]))
    if not condition:
        failures.append(name)


def apply(text, action, uri):
    edit = action["edit"]["changes"][uri][0]
    rows = text.split(chr(10))

    def off(pos):
        return sum(len(r) + 1 for r in rows[:pos["line"]]) + pos["character"]
    return text[:off(edit["range"]["start"])] + edit["newText"] + text[off(edit["range"]["end"]):]


def exit_code(text, folder, name):
    path = os.path.join(folder, name + ".djinn")
    program = os.path.join(folder, name + ".exe")
    with open(path, "w", newline="\n") as handle:
        handle.write(text)
    subprocess.run([compiler, path, "-o", program, "--runtime-dir", runtime], check=True, capture_output=True)
    return subprocess.run([program]).returncode


with tempfile.TemporaryDirectory() as folder:
    client = Client(exe)
    client.request("initialize", {"processId": None, "rootUri": uri_of(folder), "capabilities": {}, "initializationOptions": {"runtimeDir": runtime, "compilerPath": compiler}})
    client.notify("initialized", {})
    path = os.path.join(folder, "probe.djinn")
    with open(path, "w", newline="\n") as handle:
        handle.write(SOURCE)
    uri = uri_of(path)
    client.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "djinn", "version": 1, "text": SOURCE}})
    found = client.wait_for("textDocument/publishDiagnostics", lambda p: p["uri"].lower() == uri.lower() and any(d.get("code") == "E6026" for d in p["diagnostics"]))
    hints = sorted((d for d in found["diagnostics"] if d.get("code") == "E6026"), key=lambda d: d["range"]["start"]["line"])
    check("the forms are reported on their first 'if'", [d["range"]["start"]["line"] for d in hints] == [3, 16, 23, 32, 44, 53, 68], hints)

    text = SOURCE
    # from the last one up, so the ranges of the others stay
    for diagnostic in reversed(hints):
        actions = client.request("textDocument/codeAction", {"textDocument": {"uri": uri}, "range": diagnostic["range"], "context": {"diagnostics": [diagnostic]}})
        mine = [a for a in actions if a["title"] == "Convert to switch"]
        check("line %d has the fix" % diagnostic["range"]["start"]["line"], mine, actions)
        if mine:
            text = apply(text, mine[0], uri)
    check("each value is a case", all(label in text for label in ["case 2: case 3:", "case Color::RED: case Color::GREEN:", "case Color::BLUE: return 1;", 'case "c": return 3;', "default: return 0;"]), text)
    check("the other 'if' stays", "if (w.length == 0)" in text, text)
    check("a condition that is not a comparison stays", "if (x == 4 && ready) return 4;" in text and "if (x == other) return 5;" in text and "case 4 && ready" not in text, text)
    check("a 'break' of the loop stays", "if (x == 4) { if (quit) break; continue; }" in text, text)
    check("a comment goes above its case", "// no version has it\n        case 5:" in text and "// the rest of the small ones\n        case 2:" in text and "// anything else\n        default:" in text, text)
    check("the fixed program does the same", exit_code(SOURCE, folder, "before") == exit_code(text, folder, "after"), text)
    client.close()

print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
