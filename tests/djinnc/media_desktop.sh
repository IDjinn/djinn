#!/usr/bin/env bash
# The portable Media on a desktop: examples/desktop-media lists the pictures of the folders in DJINN_MEDIA_DIRS (here a few PNGs, a
# video file and a sub-folder) through the Windows backend, and draws their thumbnails. One frame goes to a file and the pixels of
# the tiles are checked. Windows only (the backend is in the win32 host); needs node.
set -eu
compiler="${1:?usage: media_desktop.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: media_desktop.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/media_desktop"
libs="$out/libs"
rm -rf "$out"
mkdir -p "$out/pics/trip" "$libs"
cd "$root"

fail() { echo "FAIL media_desktop: $1"; exit 1; }

case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) ;;
    *) echo "SKIP media_desktop (the backend is the Windows host)"; exit 0 ;;
esac
if ! command -v node > /dev/null 2>&1; then
    echo "SKIP media_desktop (needs node)"
    exit 0
fi

flags=(--lib-dir "$libs" --std-dir "$root/std" --runtime-dir "$runtime" --runtime-lib "$runtime_lib")
[ -f "$libs/std.djlib" ] || bash "$root/tools/build_std.sh" "$compiler" "$libs/std.djlib" --runtime-dir "$runtime" --runtime-lib "$runtime_lib"
for lib in ui_macros ui spirv vulkan win32; do
    "$compiler" "libs/$lib" -o "$libs/$lib.djlib" "${flags[@]}" > "$out/$lib.log" 2>&1 || { cat "$out/$lib.log"; fail "$lib must build"; }
done
cp libs/vulkan/native/vulkan-1.* "$libs/"

# three pictures (newest first: the order of the files' times is the order they are made in), a video and a folder
node -e '
const fs = require("fs"), zlib = require("zlib");
function crc(buf) { let c, table = []; for (let n = 0; n < 256; n++) { c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; table[n] = c >>> 0; } let v = 0xffffffff; for (const b of buf) v = table[(v ^ b) & 255] ^ (v >>> 8); return (v ^ 0xffffffff) >>> 0; }
function chunk(type, data) { const t = Buffer.from(type), len = Buffer.alloc(4), sum = Buffer.alloc(4); len.writeUInt32BE(data.length); sum.writeUInt32BE(crc(Buffer.concat([t, data]))); return Buffer.concat([len, t, data, sum]); }
function png(path, r, g, b) {
  const w = 64, h = 48, row = Buffer.concat([Buffer.from([0]), Buffer.from(Array(w).fill([r, g, b]).flat())]);
  const head = Buffer.alloc(13); head.writeUInt32BE(w, 0); head.writeUInt32BE(h, 4); head[8] = 8; head[9] = 2;
  fs.writeFileSync(path, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk("IHDR", head), chunk("IDAT", zlib.deflateSync(Buffer.concat(Array(h).fill(row)))), chunk("IEND", Buffer.alloc(0))]));
}
const dir = process.argv[1];
png(dir + "/red.png", 220, 40, 40); png(dir + "/trip/blue.png", 40, 70, 220); png(dir + "/green.png", 40, 180, 60);
fs.writeFileSync(dir + "/clip.mp4", Buffer.alloc(16));
const now = Date.now() / 1000;
fs.utimesSync(dir + "/red.png", now - 300, now - 300); fs.utimesSync(dir + "/trip/blue.png", now - 200, now - 200); fs.utimesSync(dir + "/green.png", now - 100, now - 100);
' "$out/pics" || fail "the pictures must be made"

"$compiler" examples/desktop-media -o "$out/desktop-media.exe" "${flags[@]}" > "$out/build.log" 2>&1 || { cat "$out/build.log"; fail "the desktop media example must build"; }
export PATH="$libs:$PATH"
DJINN_MEDIA_DIRS="$(cygpath -w "$out/pics")" DJINN_UI_SHOT="$out/shot.ppm" "$out/desktop-media.exe" || fail "the example must draw a frame"

# the first tile is the newest picture (green), the second the one before it (blue): tiles are 96 px, the first at x=20, y=184
node -e '
const fs = require("fs");
const d = fs.readFileSync(process.argv[1]);
const m = /^P6\s+(\d+)\s+(\d+)\s+255\s/.exec(d.subarray(0, 40).toString("latin1"));
const w = +m[1], px = d.subarray(m[0].length);
const at = (x, y) => [...px.subarray((y * w + x) * 3, (y * w + x) * 3 + 3)];
const near = (a, b) => a.every((v, i) => Math.abs(v - b[i]) < 12);
const fail = (t) => { console.error("FAIL media_desktop: " + t + " " + JSON.stringify([at(60, 230), at(60, 330)])); process.exit(1); };
if (!near(at(60, 230), [40, 180, 60])) fail("the newest picture is the first tile (green)");
if (!near(at(60, 330), [40, 70, 220])) fail("the picture of the sub-folder is the second tile (blue)");
' "$out/shot.ppm" || exit 1
echo "ok desktop media listed and drew the pictures"
echo "PASS media_desktop"
