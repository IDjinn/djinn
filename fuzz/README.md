# Fuzzing

libFuzzer targets for djinnc, the std and the runtime, built with `djinnc --sanitize=fuzzer,address` (LLVM's
SanitizerCoverage and AddressSanitizer; the checked arithmetic of the std turns every overflow into a crash too). They
run around the clock on a shared machine, each in its own container, and every new crash becomes a GitHub issue with
its reproducer.

## Targets

`targets.json` lists them with their libFuzzer options (`max_len`, `timeout`, `rss_limit_mb`, dictionary) and the share
of machine time they get (`weight`).

| Target | What it feeds | Checks besides crashes |
| --- | --- | --- |
| `http_request` | A client's bytes framed the way `HttpServer.serve` frames them: head end, `HttpServerRequest.parse`, `Content-Length` and chunked bodies, pipelining, limits | the same requests come out of one read and of fragmented reads; every parsed view stays inside the head |
| `http_upload` | A real `HttpServer` on 127.0.0.1 whose handler decodes uploaded images, parses JSON and forms; the input is sent in fragments | every answer is HTTP/1.1 with only the header lines the server writes (no response splitting) |
| `http_chunked` | `HttpChunked.decode` | never reads or reports past its input; the limit only cuts, never changes, a body |
| `url` | `Url` encode/decode, `QueryString` | UTF-8 round-trips; decoded text re-encodes to itself |
| `uri` | `Uri.parse` and `Uri.parse_http` on any bytes, `HttpRequest` with a url and header lines cut from the input | accepted text has no control, space or non-ASCII byte; every part is inside the text; port in range; http has a host and no user info; a valid request has no CR, LF or NUL in its headers |
| `path_decode` | `Url.decode_path`, `Path.parse`, `PathBuf.join` | an accepted path is relative, without `..`, empty components, NUL, backslash or colon, and `Path.parse` accepts it again; a join stays inside |
| `json` | `JsonDocument` (yyjson), `JsonReader`, `JsonWriter` | what the writer writes from the reader's events reads back the same |
| `xml`, `toml`, `csv` | the std readers | views inside the input, errors stay errors |
| `text_codecs` | `Utf8`, number parsing, `Hex`, `Base64` | validation agrees with itself; sanitized text is valid; codecs round-trip |
| `memory` | A script over the heap (`allocator.heap`, `__djinn_alloc_zeroed`), an `arena` (alignments, `mark`/`reset_to`/`reset`), a `pool`, `resize` through each allocator, `shared`/`owner`, and stack arrays (`i8[n]`, `Cell[n]`) in call chains and loop bodies | every live block keeps the pattern written into it (no overlap, no reuse while held); resize keeps the common bytes; stack arrays start zeroed; `shared` counts clones and disposes its payload once; pool and arena counters add up |
| `collections` | A script over one container per input: `array` (heap, arena and pool allocators), `map<i64, i64>`, `map<str, i64>`, `set`, `queue`, `ring_buffer`, `linked_list`, `stack`, `bag`, `priority_queue`, `bitset`, `slice` and `Sorting` | every operation agrees with a plain reference; equal arrays are `==` and hash alike; a map's hash does not depend on insertion order; no heap block is left once the container is out of scope |
| `strings` | `str`/`string` search, compare, hash, slice, substring, `+`, case, trim, pad and repeat; `split`/`join`/`replace`/`lines`/`splitWhitespace`; `string_builder`; `ByteSearch` (SSE2/AVX2 blocks); `interner`; `Numbers` in every radix; `$"..."` widths, zero padding and precision | each agrees with a naive version (byte loops, a naive replace), round-trips, or with the other operations |
| `djinnc_parser` | The djinnc lexer, macro collection and expansion, parser (recovering) and unit-of-work lowering | (crashes, sanitizer reports, overflow panics, `exit`) |
| `image_url` | `djinn_image_request_placeholder` with any `data:` URL, through the loader's workers (C) | every request ends once, decoded or refused, and the pixels are read to their end |
| `html` | The `libs/ui` HTML writer over a tree with any tags, attribute names and values, texts and island props | tags balance; no event handler or `srcdoc`; no URL attribute runs script; no text or value opens a tag |
| `image_decode` | The runtime's PNG, JPEG and WebP decoding, scaling, cropping and placeholders (C) | every returned pixel buffer is read to its end |
| `fs_path` | The capability file system (`fs_safe.c`): any path relative to a directory handle (C) | nothing outside the root opens, through `..`, absolute paths or symbolic links |

A Djinn target is a project in `targets/<name>/` whose `main` calls `Fuzz.run(&one)` (`common/fuzz_driver.djinn`, over
`LLVMFuzzerRunDriver`); a broken invariant calls `FuzzCheck.fail("...")`. A C target defines `LLVMFuzzerTestOneInput`.
`djinnc_parser` is the compiler's sources without `main.djinn` plus a harness that saves the compiler's arena and
globals after a warm-up compile and puts them back after every input, so inputs do not see each other.

Seeds are in `seeds/<target>/` (the djinnc seeds are the programs of the conformance suites, extracted at build time by
`tools/djinn_seeds.py`), dictionaries in `dicts/`.

## Building and running locally (Linux, LLVM 21 with compiler-rt)

```bash
bash fuzz/build.sh <seed djinnc> build/fuzz            # every target; or name some after the out dir
FUZZ_REUSE=1 bash fuzz/build.sh <seed djinnc> build/fuzz json   # keep the runtime, djinnc and std of the last build
build/fuzz/bin/json -dict=build/fuzz/dicts/json.dict corpus/ build/fuzz/seeds/json
build/fuzz/bin/json crash-1234                         # replay one input
```

`build.sh` compiles djinnc from this checkout with the seed, builds the runtime (`DJINN_SANITIZE=address,fuzzer-no-link`)
and the std (`--sanitize=fuzzer,address`) instrumented, then the targets. With Docker:

```bash
docker build -f fuzz/Dockerfile -t djinn-fuzz .
docker run --rm -v $PWD/fuzz-data/json:/data djinn-fuzz json            # fuzz; corpus and crashes in /data
docker run --rm -v $PWD:/case djinn-fuzz json --reproduce /case/crash-1234
```

## The fuzz machine

`.github/workflows/fuzz.yml` builds the image on every push to master that touches the compiler, the std, the runtime
or the fuzzers (and weekly) and pushes `ghcr.io/idjinn/djinn-fuzz:latest`. On the machine, `fuzz/host/supervisor.py`
runs as the systemd service `djinn-fuzz` (`sudo bash fuzz/host/install.sh`, configuration in
`/etc/djinn-fuzz/config.json`, see `host/config.example.json`):

- One container per target (`djinn-fuzz-<target>`): no network, read-only root, no capabilities, a memory limit, the
  lowest CPU weight and the highest OOM score, corpus and crashes in `/var/lib/djinn-fuzz/<target>`. libFuzzer runs in
  fork mode, so a crash, timeout or out-of-memory input is saved and fuzzing goes on.
- CPU: up to `cpu_high` (80%) of the machine while other work uses less than `other_busy` (10%) of it, `cpu_low` (10%)
  as soon as it uses more or the hypervisor steals time (a burstable instance out of credits); back to high after
  `quiet_seconds` of quiet. A drop caused by steal time holds low for `steal_hold_minutes` (15), doubled on each new
  drop up to `steal_hold_max_minutes` (240) and back to 15 once a high stretch lasted `steal_reset_minutes` (60), so
  the credits build up again instead of being spent as soon as they come back. The budget is split between the running containers with `docker update --cpus`.
- Memory: a second fuzzer starts only when the machine keeps `min_available_mb` available; below that they are stopped.
- The targets take turns by weight every `rotate_minutes`; the image is pulled every `update_hours`.
- A new input in `crashes/` is replayed in a fresh container; one that fails alone is minimized, given a signature
  (kind, message and top frames) and reported once as an issue labelled `fuzz` with the reproducer, at most
  `issues_per_day`. The token is a fine-grained GitHub token with Issues read and write on this repository, in
  `/etc/djinn-fuzz/github-token` (mode 600); without it findings wait. When a new image no longer fails on a reported
  reproducer, the issue gets a comment.

`sudo python3 /opt/djinn-fuzz/supervisor.py status` shows the hours per target, corpus sizes and findings;
`journalctl -u djinn-fuzz` the decisions.

To file the waiting findings by hand instead (for example with `gh`), stop the service, run
`sudo python3 /opt/djinn-fuzz/supervisor.py export > pending.json` (title, body and labels of each, the reproducer
replayed first), create the issues, record each one with `sudo python3 /opt/djinn-fuzz/supervisor.py link <signature>
<number>` and start the service again. Issue bodies name `public_image` for `docker run`, since `image` may be a local
build nobody else can pull.
