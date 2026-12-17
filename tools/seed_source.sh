#!/usr/bin/env bash
set -eu
dest="${1:?usage: seed_source.sh <dest>}"
root="$(cd "$(dirname "$0")/.." && pwd)"
rm -rf "$dest"
mkdir -p "$dest"
tar -C "$root/djinnc" --exclude='*_test.djinn' --exclude=build -cf - djinn.proj src no_std | tar -C "$dest" -xf -
# 'sources:' of the manifest that live outside djinnc come along, under shared/
mkdir -p "$dest/shared"
cp "$root/std/sys/spectre_progress.djinn" "$dest/shared/"
sed -i 's|\.\./std/sys/|shared/|' "$dest/djinn.proj"
# the seed only has to read the source: its borrow checker is older, the verification starts with stage1
sed -i '/^ *language-features:/d' "$dest/djinn.proj"
