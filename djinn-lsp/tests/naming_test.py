"""The `naming` hint: PascalCase, UPPER_CASE constants, and camelCase for private fields, parameters and locals."""
import os
import subprocess
import sys
import tempfile

here = os.path.dirname(os.path.abspath(__file__))
exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "build", "djinn-lsp.exe")

SOURCE = """struct my_box {
    i32 ItemCount;
    private i32 Secret;

    i32 get_count(i32 MAX_SIZE) {
        i32 total = this.ItemCount;
        return total + MAX_SIZE;
    }

    const i32 MinValue = 1;
    const i32 MAX_VALUE = 2;
}
"""

with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, "naming.djinn")
    with open(path, "w", newline="\n") as out:
        out.write(SOURCE)
    listed = subprocess.run([os.path.abspath(exe), "diagnostics", path], capture_output=True, text=True).stdout

found = [line.split(" naming ", 1)[1] for line in listed.splitlines() if " naming " in line]
expected = [
    "Type 'my_box' should be PascalCase: 'MyBox'",
    "Field 'Secret' should be camelCase: 'secret'",
    "Method 'get_count' should be PascalCase: 'GetCount'",
    "Parameter 'MAX_SIZE' should be camelCase: 'maxSize'",
    "Constant 'MinValue' should be UPPER_CASE: 'MIN_VALUE'",
]
if sorted(found) != sorted(expected):
    print("FAIL", listed)
    sys.exit(1)
print("ok   names are checked against the C# conventions")
