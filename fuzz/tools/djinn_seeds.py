"""The Djinn programs inside the conformance suites (the \"\"\"...\"\"\" sources of Verify.source) and the examples,
one file each, as the starting corpus of the djinnc fuzzers: python3 djinn_seeds.py <repo> <out dir> [max bytes]."""
import hashlib
import os
import re
import sys

root, out = sys.argv[1], sys.argv[2]
limit = int(sys.argv[3]) if len(sys.argv) > 3 else 8192
os.makedirs(out, exist_ok=True)
sources = []
suites = os.path.join(root, "tests", "conformance", "src", "suites")
for name in sorted(os.listdir(suites)):
    if name.endswith(".djinn"):
        text = open(os.path.join(suites, name), encoding="utf-8").read()
        sources += re.findall(r'"""\n?(.*?)"""', text, re.S)
for folder, _, files in os.walk(os.path.join(root, "examples")):
    for name in files:
        if name.endswith(".djinn"):
            sources.append(open(os.path.join(folder, name), encoding="utf-8").read())
written = 0
for source in sources:
    data = source.encode("utf-8")
    if 0 < len(data) <= limit:
        with open(os.path.join(out, hashlib.sha1(data).hexdigest()), "wb") as file:
            file.write(data)
        written += 1
print(f"{written} seeds")
