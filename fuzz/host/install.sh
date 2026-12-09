#!/usr/bin/env bash
# Installs the fuzz supervisor on a Linux host with Docker (run as root from a checkout, or with the three files next
# to it): sudo bash fuzz/host/install.sh [image]
# The GitHub token that files the issues is not part of this: put a fine-grained token (Issues: read and write, on
# this repository only) in /etc/djinn-fuzz/github-token, mode 600. Without it crashes are kept and reported later.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
image="${1:-}"
install -d -m 755 /opt/djinn-fuzz /etc/djinn-fuzz /var/lib/djinn-fuzz
install -m 755 "$here/supervisor.py" /opt/djinn-fuzz/supervisor.py
install -m 644 "$here/djinn-fuzz.service" /etc/systemd/system/djinn-fuzz.service
if [ ! -f /etc/djinn-fuzz/config.json ]; then
    install -m 644 "$here/config.example.json" /etc/djinn-fuzz/config.json
fi
if [ -n "$image" ]; then
    python3 - "$image" <<'PY'
import json, sys
path = "/etc/djinn-fuzz/config.json"
config = json.load(open(path))
config["image"] = sys.argv[1]
config["pull"] = "/" in sys.argv[1].split(":")[0]
json.dump(config, open(path, "w"), indent=2)
PY
fi
[ -f /etc/djinn-fuzz/github-token ] && chmod 600 /etc/djinn-fuzz/github-token
systemctl daemon-reload
systemctl enable djinn-fuzz.service
systemctl restart djinn-fuzz.service
systemctl --no-pager status djinn-fuzz.service | head -5
