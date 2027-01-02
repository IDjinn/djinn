# Using djinnc (self-hosted compiler)

`djinnc` is the Djinn compiler written in Djinn. A seed `djinnc` (release `stage0-final`) builds it; the result is
*stage1*. Stage1 can build `djinnc/` again (*stage2*), and stage2 builds it once more (*stage3*). The bootstrap is
correct when the IR of stage2 and stage3 is identical (fixpoint).

```
seed          --compiles-->  djinnc/  =>  stage1
stage1        --compiles-->  djinnc/  =>  stage2
stage2        --compiles-->  djinnc/  =>  stage3     stage2.ll == stage3.ll
```

## Requirements

- A seed `djinnc` (the `stage0-final` release, or any later `djinnc`) to build the compiler; `tools/bootstrap.sh --seed <djinnc>` does the whole chain.
- LLVM 21 with the C API shared library (`LLVM-C.dll` / `libLLVM-C.so`). `native-libs` in
  [djinn.proj](djinn.proj) points to the local install; adjust `-L...` to your machine.
- `clang` on `PATH` (or `DJINN_CLANG`), used to link. Windows: the clang that ships with Visual Studio is enough.
- `LLVM-C.dll` (or the `.so`) must be on `PATH` / `LD_LIBRARY_PATH` when running a djinnc executable.
- For `--lld` on Windows: `lld-link` and the MSVC/SDK library paths (run from a Visual Studio developer shell so `LIB`
  is set).
- Bash (Git Bash on Windows) for the test and bootstrap scripts.

## 1. Build stage1

From the repository root:

```bash
djinn -r djinnc
```

`-r` makes the directory scan recursive. The executable is written to `djinnc/build/djinnc` (`.exe` on Windows),
as set by `output` in `djinn.proj`. Running it with no arguments prints the usage and exits with 2; that is expected.

## 2. Compile a program

```bash
djinnc hello.djinn -o hello --runtime-dir runtime
./hello
```

A directory containing a `djinn.proj` is also accepted; djinnc reads the sources, the output path and `native-libs`
from it:

```bash
djinnc djinnc -o build/stage2/djinnc --runtime-dir runtime
```

Several `.djinn` files can be passed at once; they share types and namespaces and are processed in sorted order, so
the output is deterministic.

The runtime (the `.c` files in `runtime/`) is compiled together with the program unless you pass a prebuilt library.
`--runtime-dir` is the directory that holds those two files (normally the repository `runtime/` directory).

## Output type and target

What a project builds and the machine it builds for are two keys of the `output:` section of `djinn.proj`:

```
compiler:
  output:
    type: "static-library"   # what comes out (default: executable)
    target: "wasm"           # the machine: native (default), web, wasm or a triple
    file: "shapes"
    directory: "build"
```

| `type:` | Produces |
|---|---|
| `executable` (`exe`) | A program with a `main`: native, a WebAssembly module (`target: "wasm"`) or JavaScript (`target: "web"`). |
| `library` (`djlib`) | A `.djlib` that other Djinn projects import, see [LIBRARY.md](LIBRARY.md). |
| `static-library` | A `.lib` / `.a` for foreign programs: the code of the project and of its `.djlib` libraries. Whoever links it adds the Djinn runtime library. |
| `shared-library` | A `.dll` (with its import library), `.so` or `.dylib`, runtime included. Native and Android only. |
| `object` | One `.obj` / `.o`, not linked. The code of `.djlib` libraries is not in it (compile the std from source, or use `static-library`). |

- `--type=<type>` and `--target <machine>` on the command line win. `--library` is `--type=library`, and
  `library-mode: true` is still read as `type: "library"` when there is no `type:`.
- A `file:` without an extension gets the one of its type, except a native executable.
- `djinnc test` ignores both keys: tests are programs of the machine that runs them.
- `targets:` is something else: the list of platforms the project supports.

**Foreign code** (`static-library`, `shared-library`, `object`) has no entry point and reaches only the functions marked
`[Export]`, with the C ABI. The C name is the argument of `[Export("name")]`, or else the Djinn symbol with `_` in place
of what C does not allow (`shapes::Circle.area` is `shapes_Circle_area`). The runtime is not started for the host: a
library that uses `async`, threads or the reflection registry is not supported this way yet beyond calling
`__djinn_runtime_init(0)` first (the reflection registry stays empty).

## Language version

A change that would break existing code applies only to sources that declare the language version that introduced it.
Declare it in the `compiler:` section of `djinn.proj`:

```
compiler:
  language: "0.8"
  language-features: ['namespace-externs']   # optional: single features, on an older version too
```

- `language:` is `major.minor`, optionally with a patch. A source that declares nothing, or an older version, is in
  **0.7**. A version newer than the compiler is an error.
- `language-features:` turns features on by name without moving the version. Unknown names are errors.
- `--lang=0.8` and `--lang-feature=a,b` say the same on the command line and win over the project. Loose files need them,
  because they have no `djinn.proj`.
- From 0.8 on, djinnc warns about keys of `djinn.proj` it does not know (what is nested under `android:` is not checked).
  Older versions skip them in silence.
- The setting belongs to the sources, not to the build: the core library is in the compiler's version, a std or web
  bindings compiled from source are in the version of their own `djinn.proj`, and a `.djlib` keeps the one it was built
  in (`--inspect-lib` shows it). A project can raise its version before its dependencies do.

| Feature | On from | What changes |
|---|---|---|
| `namespace-externs` | 0.8 | Reserved for the visibility of `extern` declarations without `public`; it changes nothing yet. |
| `lifetimes` | 0.15 | A borrow that outlives what it points at is error `E5006` (a warning, `E6024`, without the feature), and a safe function whose result may borrow from several parameters says which with a lifetime (`E5011`). See "Lifetimes" in `GRAMMAR.md`. |
| `mutable-this` | 0.16 | What changes a value needs `mut` on the variable, the `T*` parameter or the method (`E5014`), and a `mut` method ends the borrows of the memory the value owns (`E5003`). Needs `lifetimes`. See "Mut methods" in `GRAMMAR.md`. |
| `delete-statement` | 0.16 | `delete p;` disposes and frees what `new` gave. Without it `delete` is a plain name, also of a type. See `delete_stmt` in `GRAMMAR.md`. |
| `exclusive-pointers` | 0.16 | Writing through a local pointer needs `mut T*` (`E5014`) and ends the other pointers to the same value (`E5003`). Needs `mutable-this`. See "Exclusive pointers" in `GRAMMAR.md`. |
| `owned-new` | 0.16 | `new T()` gives an `owner<T>` of the std instead of a `T*`. See `new_expression` in `GRAMMAR.md`. |

## Options

What the optimization levels, `--cpu`, the float settings and the link step do, and what can surprise you, is
explained in the docs page "Optimization & Build Flags" (`docs/content/docs/advanced/compiler-flags.mdx`). Hardening is `--harden=off|basic|standard|strict` (default `standard`); `-O`, `--overflow`, `--cpu`, `--features`, `--no-range-opt`, `--ieee754`, `--fp-env` and `--harden` can also be set in the `compiler:` section of `djinn.proj` (`optimization:`, `overflow:`, `warn-overflow:`, `cpu:`, `features:`, `range-opt:`, `ieee754:`, `fp-env:`, `harden:`); the command line wins. `--gc-sections` drops unused code at link time (`gc-sections:`), and `--sanitize=address,undefined,thread,fuzzer` (`sanitize:`) instruments the program (clang link only). `fuzzer` (Linux) adds LLVM's SanitizerCoverage as `-fsanitize=fuzzer` does (inline 8-bit counters, PC table, comparison operands, stack depth) and links libFuzzer without its `main`: the program's `main` calls `LLVMFuzzerRunDriver` with the process arguments and a function `i32 (ptr<u8> data, u64 size)`; combine it with `address` (and build the runtime with `DJINN_SANITIZE=address,fuzzer-no-link`). The fuzzers of this repository are in `fuzz/` (see `fuzz/README.md`). The module constructors of the sanitizers and of the coverage go in `.init_array` on ELF targets. On Windows `address` uses the dynamic AddressSanitizer of the LLVM install (its DLL is copied next to the program; build the runtime with `DJINN_SANITIZE=address tools/build_runtime.sh` to see errors inside it) and `thread` is not available (LLVM ships no ThreadSanitizer for Windows). `--sanitize` and the Control Flow Guard / ShadowCallStack flags apply only to ahead-of-time output: `--sanitize` with `--run` is an error (djinnc has no sanitizer runtime), and so is `--run` of a library built with `--sanitize=address` or `thread`. Such a library still lends its procedural macros, from a second object built without instrumentation. On Windows the JIT redirects the Control Flow Guard pointers of a `--harden=strict` library to pass-through functions: the code runs, unchecked. The code `--run` and `--tiered` compile gets the same stack protector and branch markers (endbr64, BTI/PAC) as ahead-of-time code; `--no-jit-harden` (`jit-harden: false` in `djinn.proj`) turns that off. Procedural macros run the object code of their library: stack protector and branch markers as that library was built, without Control Flow Guard checks. The stack protector is on at `standard` and `strict` on Linux and Windows (on Windows the JIT defines `__security_cookie` and `__security_check_cookie` itself); it is not emitted on Android (bionic needs TLS module flags).

| Option | Effect |
|---|---|
| `-o <path>` | Output file (default `a.out`; for another `--type`, `a` with its extension). |
| `--type=<type>` | What to build: `executable`, `library`, `static-library`, `shared-library` or `object`, see [Output type and target](#output-type-and-target). |
| `--runtime-dir <dir>` | Directory with the runtime `.c` sources (default `runtime`; an installed djinnc uses `<install>/runtime` unless the current directory has its own `runtime/core`). The std directory and the prebuilt runtime library (`<install>/std`, `<install>/lib`) are found the same way. |
| `--runtime-lib <lib>` | Link a prebuilt runtime instead of recompiling it (built by `tools/build_runtime.sh`). |
| `--link-arg <arg>` | Extra linker argument; repeatable. |
| `--debug` / `--release` | Build variant (default `--debug`; the last one wins). Debug: `-O0`, debug information (on Windows also the PDB) and the stack frames behind panic reports and `Error.stackTrace`; `Build.Debug` is true. Release: `-O2`, no debug information, no PDB, no stack frames; `Build.Release` is true. |
| `--stack-frames` | With `--release`: keep the stack frames (a debug build always has them). |
| `--lang=<major.minor>` | Language version of the sources (`language:` in `djinn.proj`; 0.7 when not declared), see [Language version](#language-version). |
| `--lang-feature=<name,...>` | Language features turned on by name (`language-features:`). |
| `-g` | With `--release`: debug information, on Windows also the PDB (a debug build always has it). |
| `-O0`, `-O1`, `-O2`, `-O3`, `-Os`, `-Oz` | Optimization level: runs `default<ON>` through `LLVMRunPasses` and sets the backend codegen level. It wins over `optimization:` in `djinn.proj`, which wins over the level of the build variant. |
| `--warn-overflow` | Warning `E6013` for arithmetic and narrowing casts without a suffix that can panic on overflow (`warn-overflow: true` in `djinn.proj`). Warning `E6012` needs no flag: arithmetic that wraps in a function whose `throws` lists `Overflow`. Neither reports what the range analysis proves safe, at any optimization level. Warning `E6014` needs no flag either: a `throws` that lists `Overflow` on a function where nothing throws it. |
| `--verify-attrs` | A provably false attribute promise (`[Const]`, `[NoRecurse]`, `[NoFree]`, `[NoReturn]`, `[ReadOnly]`, `[WriteOnly]`, `[NonNull]`, `[Restrict]`) is error `E8006`; without the flag it is warning `W8006`. See "Attribute promises" in `GRAMMAR.md`. |
| `--overflow=wrap\|checked` | What integer arithmetic without a suffix does on overflow (default `wrap`; `overflow:` in `djinn.proj`). `checked` checks it: `Overflow` is thrown where the function lists it in `throws`, otherwise the program panics. The core library and a std compiled from source are always checked, and a `.djlib` keeps the setting it was built with (`--inspect-lib` shows it). |
| `--progress=auto\|plain\|off` | How a build reports where it is. `auto` (default) draws a progress bar when stderr is a terminal that follows ANSI sequences, and prints one line per stage otherwise (a file, a pipe, `TERM=dumb`, `--verbose`, `--stats`, JSON diagnostics); `plain` always prints the lines; `off` prints only warnings and errors. |
| `--lld` | Call the linker directly: `lld-link` on Windows, `ld.lld` on POSIX. Needs `--runtime-lib`. On Linux it links a position independent executable at `--harden=basic` and above, and a shared object with `--link-arg -shared`. |
| `--cpu <name\|native>` / `--features <+a,-b>` | Target CPU and feature list for code generation (default `generic`); `native` uses the host CPU and its features. On x86 and AArch64 the features of a CPU name count for `[Target]` and the SIMD builtins. A CPU name the target cannot use is an error. |
| `--lib-dir <dir>` | Where `libs:` in `djinn.proj` finds each `<name>.djlib` (default `build/libs`). |
| `--inspect-lib <file>` | Print a `.djlib` header, sections, integrity and interface. |
| `--sections-only` | With `--inspect-lib`: only the header and the section sizes, no interface dump. |
| `--no-compress` | With `--library`: store the interface and bitcode sections raw instead of as LZ4 blocks. |
| `--std` / `--std-dir <dir>` | Compile the `std/` library too (also `libs: ['std']` in `djinn.proj`, or `DJINN_STD_DIR`); see [STD_ROADMAP.md](STD_ROADMAP.md). |
| `--target <triple>` | Target triple (default: the host). x86 and x86_64 build objects and executables; `--target web` compiles the program to JavaScript, see [The web target](#the-web-target); `--target wasm` (`wasm32-unknown-unknown`) builds a WebAssembly module, see [WebAssembly](#webassembly); other triples only support `--emit-ir`. While cross-compiling, procedural macros still run on the host, a library is looked up in `<lib-dir>/<triple>/` first, and a library built for the host only lends its macros (see LIBRARY.md). |
| `--tiered`, `--tier-threshold=<n>`, `--tier-settle=<ms>` | With `--run`: tiered JIT with three tiers. Tier 0 is unoptimized code that only counts how many times each function is entered and each loop iterates. A function that reaches `n` hits (default 1000) is promoted once no new function has started running for `ms` milliseconds (default 100, at most about one second of waiting): a background thread recompiles just the hot functions at `-O1` with a counter on every conditional branch (tier 1). When a tier-1 function has seen `4n` branch events it is recompiled again at `-O2` (or the `-O` level given) with `!prof branch_weights` from those counters (tier 2). Every function forwards to its newest version, and the program runs the whole time. There is no on-stack replacement, so a loop already running in an older tier stays there until its function is called again; coroutines, variadic functions, functions taking structs by value and `main` always stay in tier 0. Needs the runtime library built by `tools/build_runtime.sh` (it ships `tier.o`) and does not support `-g`: a tiered debug build has stack frames but no debug information. The JIT uses the large code model in this mode. |
| `--run` | Run `main` in process through ORC LLJIT (`driver/jit.djinn`) instead of writing an object and linking. Needs `--runtime-lib` and the host target; the exit code of `main` is the exit code of djinnc. The JIT backend uses the code generation level of `-O` (none by default, so startup stays fast), and without a resident `.djlib` everything the program cannot reach from `main` is dropped before compiling. The libraries a link would use (`-l` and `-L` of the command line, of `djinn.proj` and of the imported `.djlib` files, plus library files named by path) are loaded too: shared libraries into the process (the `-L` directories first, then the system search path), static ones read from the `-L` directories. One that cannot be loaded is reported only if `main` is then missing a symbol. On Windows, with a resident `.djlib`, the app is compiled with the large code model so it can reach the library's globals; a library that reads or writes a global of another library still crashes under `--run` (a linked program works). |
| `-v`, `--verbose` | Print JIT errors (`--run`, `--tiered`, procedural macros) whole. By default only the first 10 missing symbols are named, the follow-up `Failed to materialize symbols` list is replaced by one line, and any other message is cut at 600 characters. |
| `--check` | Parse and type-check, produce nothing. Syntax errors do not stop at the first one: the parser skips the broken statement or declaration and goes on (at most 25 per file, every file), then the run ends without type-checking. Errors of the lexer and of macro declarations still stop at once, and a broken enum is skipped whole. Every other mode stops at the first syntax error. |
| `--no-link` | Stop after generating code; writes `<output>.ll`. |
| `--emit-ir` / `--keep-ir` | Write `<output>.ll` (IR). `--keep-ir` also links. |
| `--emit-asm` | Write the assembly to `-o` and stop. |
| `--show-async` | In the view modes, also show the compiler-generated async infrastructure (the entry `main` that starts the runtime and event loop, and the `__djinn_coro_*` wrappers). Hidden by default. |
| `--async-threads=<n>` | Worker threads the compiled program starts with (default 0: the logical core count). At run time `DJINN_THREADS` and `threads=<n>` in `runtime.properties` override it. `[Runtime(threads = n)]` on `main` and `async-threads: n` in the `compiler:` section of `djinn.proj` set the compiled value too; precedence: this flag, then the attribute, then `djinn.proj`, then 0 (auto). See `djinnc/ASYNC_MODEL.md`. |
| `--strict-externs` | An `extern` is visible only in the file that declares it. `internal extern` shares it with the files of the same namespace and `public extern` with every file. Off by default. |
| `--no-lowering=<names>` | Turn lowerings off, comma separated or `all`. `single-contains`: `[a].contains(x)` over a number, char or enum is `a == x`. `contains`: `[...].contains(x)` over constants (and over a `constexpr` array) becomes a lookup with no array: a switch for numbers, chars and enums, a switch on length and byte before `memcmp` for text. `text-switch`: a `switch` on text with constant labels decides the same way instead of calling `operator ==` label by label. |
| `--no-async-elision` | Keep every `async` function a coroutine. By default an async function that can never suspend is compiled as a plain function and reported with warning `E6004` (see "Async / Await" in the documentation). |
| `--emit-ast` | Print the AST (with `<line:col>`) to stdout and stop. |
| `--version` | Print the compiler version. |
| `--inlay-hints` | With `--check --diagnostics-format=json`, also print one `"severity":"inlay"` object per line for each hint an editor shows inline: the type of an `auto` variable, the names of the parameters of a call and the `return this;` of a method that returns `this`. |
| `--diagnostics-format=text\|json` | `text` (default) prints `file:line:column: error[E0000]: message`, then the source line with the reported span underlined (`^~~~`). `json` prints one object per line, with `end_column`, without the source line, and, for a warning that has quick fixes, `fixes` (`title`, `preferred`, `edits` with `line`, `column`, `end_line`, `end_column`, the replaced text `old` and the new `text`). |

`--emit-ir`, `--emit-asm` and `--emit-ast` are view modes: they show only the files given as inputs. The runtime (`runtime/core/`) and the std loaded by `--std` are dependencies, so their functions are not emitted (only declarations when referenced) and their declarations are not dumped; pass a std file as an input to see it. `--keep-ir`, `--no-link` and linked builds keep everything.
| `--emit-tokens` / `--emit-ast` | Dump the token list or the AST and exit. |
| `--stats` | Print files, tokens, AST nodes and arena usage, plus a `PerformanceMonitor` lap per phase (lex, parse, codegen, write-ir, object, link) and the total, in ms. |
| `new [name] [--target=web\|windows\|executable\|library] [--dir <path>]` | Creates `<name>/` with a `djinn.proj`, a starter source (`src/main.djinn`, or `src/lib.djinn` for a library), `index.html` for web and a `.gitignore`. Without `--target` it asks with a selection (later: templates). Refuses to touch an existing `djinn.proj`. |
| `init [dir] [--target=...] [--name <n>] [--yes]` | Writes a `djinn.proj` for a folder that has none: project name, target, then a summary to confirm. `--name` and `--yes` skip the questions. |
| `doctor [dir] [--target=...]` | Checks that `djinnc` and `clang` are reachable and that `djinn.proj` has what the target needs (`ui` and `index.html` for web, `win32` and a Windows host for windows, a library `type:` for a library). Exit code 1 when something is wrong. A missing `djinn.proj` is only a warning: a single file with a `main()` that uses just `std` needs none. |
| `test <dir> [options] [-- args]` | Build the project in `<dir>` with its `*_test.djinn` files (and `test-libs:` from `djinn.proj`), reflection on, then run the result. `--watch` reruns the build and the tests whenever a project file changes (`--watch-runs <n>` stops after n runs). Everything after `--` goes to the test program (`--filter`, `--tag`, `--workflow`, `--graph`, `--graph-file`, `--junit`, `--seed`, `--bench`, `--bench-out`, `--bench-ref`, `--bench-tolerance`, `--fail-fast`, `--jobs`, `--report`, `--list`). Without a `main` in the test files, the driver generates one that runs the tests; `entry:` in `djinn.proj` names the normal `main` file to leave out. The exit code is the test program's. |
| Platform files | In a project (and the std and core), `name.<platform>.djinn` replaces `name.djinn` for the target: `windows`, `linux`, `macos`, `android`, `ios`, `web`, then the groups `desktop` / `mobile`, then `native`. Variants for other platforms are left out (`--target` picks the platform). |
| `--tests` | Include `*_test.djinn` in a project build without running anything. Normal builds skip those files. |

Objects are emitted directly through LLVM-C (`LLVMTargetMachineEmitToFile`); the x86 target is always initialized and WebAssembly when it is the target, so the LLVM-C library djinnc links needs both (the official LLVM 21 release has every target).

### The web target

`djinnc app.djinn --target web -o public/app` (or a project directory) compiles the program to JavaScript in two
files: `public/app.js`, the program, loaded by `<script type="module" src="app.js"></script>`, and
`public/djinn.<hash>.js`, the runtime, which the program imports. There is no WebAssembly: after the type checker, the
JavaScript emitter (`codegen/js`) walks the typed tree and writes only what `main` reaches into the program. The
runtime is system code (`runtime/js/djinn.js` and the `.js` files of the libraries the program uses): the same for every
program built with the same libraries, and it is named after its content, so a page can cache it for good and a new
build of the program does not invalidate it. The program takes from it only the names it uses.

- A function is a plain JS function (`Point.sum` becomes `app$Point$sum(self)`), a struct value an object literal with
  every field in declaration order (one shape per struct), a `fn` value a JS closure, `str` and `string` JS strings,
  `arr` and `slice` JS arrays, an enum its tag. A struct with a `mut` field is copied when it is stored, as Djinn copies
  struct values; one of immutable fields is shared, since nobody can tell.
- Integers are JS numbers. Checked arithmetic stops on overflow like the native build, `w` wraps (`| 0`,
  `>>> 0`) and `s` saturates; without a suffix the overflow setting applies. 64-bit integers are exact up to 2^53 and
  cannot wrap, so 64-bit arithmetic without a suffix stays checked and stops beyond that.
- Libraries become bindings: `std` is `runtime/js/std` and a library `name` with a `libs/<name>/js` folder (`ui`) is
  replaced by the Djinn sources and `.js` files there (`shared.txt` lists sources of the library itself that need
  nothing native, compiled as they are). A library without one still runs its procedural macros on the host
  (`ui_macros`). The folders are looked up in `<runtime>/../libs`, in a checkout and in an install (releases carry them,
  staged by `tools/package_web_libs.sh`); a web build that fails with an unknown type names the libraries it found no bindings for.
- `[Js("template")]` on a function or method makes every call the template, with `$this` for the receiver, `$0`, `$1`,
  ... for the arguments and `$*` for all of them; the function itself is never emitted. That is how a binding reaches
  the browser with no wrapper in between: `[Js("$read($this)")] public T get()` makes `count.get()` the call
  `$read(count)`.
- Islands: an `[Island("Name")]` function is a root of the program besides `main`, and the program registers each one
  under its name (`$islands`), so a program built from a `[Application(render: server)]` app is its `[Client]` islands
  and nothing the page itself does. The runtime keeps only the declarations the program reaches. A native server with
  `--program app.js` (or an `app.js` in `--public`) writes the `<script>` for them and a `modulepreload` of the runtime,
  sends the runtime with `Cache-Control: immutable` (`artifact-cache: <seconds>` in the `compiler:` section of `djinn.proj`, available to code as `Build.ArtifactCache`, a year by default; `--cache <seconds>` on the server wins; never in a debug build) and writes a program of
  at most 2048 bytes into the page. See `libs/ui/README.md`.
- `async` functions are JavaScript `async` functions, a `task` is a promise and `spawn` starts it; `Task.delay` and
  `Task.pause` work. `.sync` cannot block a page and is an error unless the function never suspends.
- Not supported yet (a `WEB_NOT_SUPPORTED` diagnostic says so): pointers and `unsafe` memory, `throws`, enum
  payloads, variadic packing outside `[Js]` bindings.
- The platform is `web`, so `name.web.djinn` files and `[Platform(web)]` apply, and `Platform.Web` is true.

### WebAssembly

`djinnc app.djinn --target wasm -o public/app.wasm` (or a project directory) builds a freestanding WebAssembly module
(wasm32, no WASI) and copies `djinn.js`, the host that loads it, next to it. `wasm-ld` links it with the web runtime,
`runtime/web/web_runtime.c`, which `clang --target=wasm32-unknown-unknown` compiles on each link unless
`DJINN_WEB_RUNTIME_LIB` names a prebuilt one. Run it in a page with
`<script type="module" src="djinn.js" data-wasm="app.wasm"></script>`, or under Node.js with `node tests/web/run.mjs
app.wasm`.

- The runtime has the allocator, the libc functions Djinn declares (with 64-bit sizes, as on the desktop), `printf`,
  math (from JavaScript's `Math`), JSON, the logger and a single-threaded event loop that never blocks: `Task.delay`
  sets a browser timer, and an async `main` returns at once and reports its exit code when it finishes. Files,
  processes, sockets and threads fail as error values. `std::net::HttpClient` uses the page's `fetch`, here and on
  `--target web`.
- A synchronous wait (`.sync`) works only while nothing waits for a timer; otherwise it fails with a runtime error.
  Make the caller async.
- `extern "JS" { struct ... }` and `extern "C" { struct ... }` declare interop structs (see GRAMMAR.md); `"JS"` and `"C"` are languages, any other string is a module.
- `extern "mod" { ... }` imports its functions from the WebAssembly module `mod` (`extern "C"` and plain `extern` stay
  C functions); `[Export("name")]` exports a function under that name. Both mean nothing on other targets.
- `libs/ui` builds for the web too: the page is the real DOM (see libs/ui/README.md).

### Environment variables

| Variable | Effect |
|---|---|
| `DJINN_CLANG` | clang executable used to link (default `clang`). |
| `DJINN_LLD_LINK` | `lld-link` executable (Windows `--lld`). |
| `DJINN_LD_LLD` | `ld.lld` executable (POSIX `--lld`). |
| `DJINN_CRT_DIR` | Directory with `crt1.o`, `Scrt1.o`, `crti.o`, `crtn.o` (POSIX `--lld`, default `/usr/lib/x86_64-linux-gnu`, `/usr/lib/aarch64-linux-gnu` for an arm64 target). |
| `DJINN_DYNAMIC_LINKER` | Dynamic loader (POSIX `--lld`, default `/lib64/ld-linux-x86-64.so.2`, `/lib/ld-linux-aarch64.so.1` for an arm64 target). |
| `DJINN_USE_LLD` | Test scripts only: when set, they add `--lld` if a runtime library is given. |
| `DJINN_WASM_LD` | `wasm-ld` executable (`--target wasm`, default `wasm-ld`). |
| `DJINN_WEB_RUNTIME_LIB` | A prebuilt web runtime (`libdjinn_runtime.a` for wasm32) instead of compiling `runtime/web` on each link. |

### Linking with a prebuilt runtime and lld

`--runtime-lib` needs a release (non-ASan) build of the runtime. Build it with the script:

```bash
bash tools/build_runtime.sh --out build/runtime
djinnc program.djinn -o program --runtime-lib build/runtime/djinn_runtime.lib --lld
```

On Windows, with `--lld`, the `-L<dir>` and `-l<name>` entries of `native-libs` are translated to `/libpath:<dir>` and
`<name>.lib`. The POSIX `ld.lld` path has not been exercised yet.

## Testing

### Unit tests

```bash
djinnc test djinnc
djinnc test libs/testing
```

A `[Test]` that takes a parameter receives the value returned by the `[Test]` of that type; `[From("name")]` picks one when there are several. Tests linked this way run in one worker, a failure blocks the ones below it, and `--list` rejects missing producers, ambiguity and cycles (see `tests/graph`).

The unit tests live next to the code in `*_test.djinn` (arena, atoms, `U32Map`). `tests/djinnc/unit.sh <djinnc> <runtime lib>` runs both projects.

### Samples and error cases

The conformance runner holds these tests, with the source inline in `tests/conformance/src/suites/samples.djinn` and
`errors.djinn`. Build it and run it from the repository root:

```bash
DJINN_USE_LLD=1 bash tests/conformance/build.sh <djinnc> <runtime lib> build/runner
build/runner --compiler <absolute djinnc> --runtime-lib <runtime lib> --filter SamplesTests
```

To add a test, add a `[Test]` method to any struct in `tests/conformance/src/suites`. The runner finds it through
reflection, so there is nothing to register:

```djinn
[Test]
void returns_three() {
    str source = """
i32 main() {
    return 3;
}
""";
    Verify.source(source).runs(Expected.exit(3));
}
```

An error case uses `Verify.source(source).diagnostics(Expected.error(DiagnosticErrors.USE_AFTER_MOVE).at(3, 9))`. Any
diagnostic that is missing or extra fails the test.

### Fixpoint

[tests/djinnc/fixpoint.sh](../tests/djinnc/fixpoint.sh) builds stage2 with the given stage1, then stage3 with stage2,
and compares `stage2.ll` with `stage3.ll`.

```bash
tests/djinnc/fixpoint.sh <stage1 djinnc> <runtime dir> [runtime lib]
```

### Full bootstrap and benchmark

[tools/bootstrap.sh](../tools/bootstrap.sh) (PowerShell wrapper: [tools/bootstrap.ps1](../tools/bootstrap.ps1)) does the
whole chain:

1. The seed builds stage1.
2. stage1 builds stage2, stage2 builds stage3.
3. The IR of stage2 and stage3 is compared (fixpoint).
4. Every sample is compiled and run with stage1, stage2 and stage3; exit code and stdout must match the expectation
   and each other.
5. Stage2 compiles `djinnc/` three times; the best time, tokens, AST nodes and arena bytes go to `bench.json` and are
   compared with [tools/bench.reference.json](../tools/bench.reference.json). A regression above 10% in time or arena
   bytes fails the run.

```bash
tools/bootstrap.sh --seed <path to djinnc> --runtime-dir <runtime dir> [--runtime-lib <lib> --lld] [--out <dir>]
tools/bootstrap.sh ... --update-ref        # rewrite the benchmark reference on the reference machine
```


## Troubleshooting

- **`LLVM-C.dll` not found** when running djinnc: add the LLVM `bin` directory to `PATH`.
- **Undefined `__asan_*` symbols** when linking a prebuilt runtime: the library was built with ASan; use a release build.
- **`undefined symbol: LLVM...` with `--lld` on Windows**: the `-L`/`-l` of `native-libs` were not translated, which
  happens with a stage1 built before that change; rebuild stage1.
- **Error messages cite only the first file**: known limitation of the codegen diagnostics.
