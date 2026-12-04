# Djinn Language (VS Code)

Language support, build, debug and profiling for Djinn.

- **Language server**: diagnostics from `djinnc --check`, hover, go to definition, references, rename, completion, signature help, outline and semantic highlighting.
- **Build**: `Djinn: Build`, `Djinn: Build and Run`, `Djinn: Check Project`, and a `djinn` task type with the `$djinnc` problem matcher.
- **Debug**: `Djinn: Debug` builds with debug info at `-O0` and starts the native debugger (`cppvsdbg` on Windows, `cppdbg` elsewhere, from the C/C++ extension `ms-vscode.cpptools`). Breakpoints work in `.djinn` files.
- **Profile with perf**: CPU, allocations and touched memory, shown as inline hints in the editor, a tree view and an assembly view.

## Setup

The extension looks for the tools in this order: the setting, a copy bundled in the extension (`bin/`, `toolchain/`), what the language server reports, and a Djinn checkout found from the workspace or from the extension folder.

Working from a checkout:

1. Build the language server: `djinn-lsp/build.sh <djinnc> [runtime dir]`.
2. `npm install` in this folder, then run the extension from VS Code (F5, which compiles it first), or package it with `npx @vscode/vsce package` (it compiles first too) and install the `.vsix`. The source is TypeScript under `src/` (compiled to `out/`): `npm run watch` recompiles on save and `npm run typecheck` only checks types.
3. For project builds, make `std.djlib` and the runtime library available (`tools/build_std.sh`, `tools/build_runtime.sh`) and point `djinn.libDir` and `djinn.runtimeLib` at them. Without `std.djlib` the standard library is compiled from source.

Settings: `djinn.server.path`, `djinn.compilerPath`, `djinn.runtimeDir`, `djinn.stdDir`, `djinn.runtimeLib`, `djinn.libDir`, `djinn.llvmBinDir`, `djinn.build.*`, `djinn.debug.optimization`, `djinn.perf.*`.

## Project output

`djinn.proj` says what a project builds and for which machine, under `output:` (`djinnc/USAGE.md`, "Output type and
target"):

```
compiler:
  output:
    type: "static-library"   # executable, library (.djlib), static-library, shared-library, object
    target: "wasm"           # optional: native (default), wasm, web or a triple
```

- **Djinn: Set Project Output...** picks both and writes them into `djinn.proj`.
- **Djinn: Build As...** builds once as something else, leaving `djinn.proj` alone. A task does the same with
  `"outputType"` and `"machine"`.
- Run, Debug and Profile need an executable for this machine.
- A `.djlib` opens as a read-only report of what is in it (`djinnc --inspect-lib`); it refreshes when the library is
  rebuilt. Also **Djinn: Inspect Library (.djlib)**.

Types other than executable and library need a djinnc that has `--type`.

## Documentation comments

`///` comments with the XML tags of C# (`<summary>`, `<param>`, `<returns>`, …) show in hover, completion and signature help, and are checked as you type (see the [language server](https://github.com/IDjinn/djinn/blob/master/djinn-lsp/README.md#documentation-comments)). In the editor:

- Typing `///` above a declaration writes the whole comment, with a tab stop per tag (`djinn.documentation.autoGenerate`). The code action **Add documentation comment** does the same for a declaration that has none.
- Enter continues a `///` or `/** */` comment.
- Typing the `>` of a tag adds the closing tag (`djinn.documentation.autoClosingTags`).
- Tags, attributes and entities are highlighted inside the comment; completion offers tags after `<`, attributes, and declarations in `cref="…"`.

## Profile with perf

`Djinn: Profile (CPU, memory, pages, levels)` is the single entry point. `Djinn: Detect perf setup` finds where perf runs (the host on Linux, each WSL distribution on Windows), including the real binary under `/usr/lib/linux-tools/` when the Ubuntu wrapper fails on a WSL kernel, and checks CPU sampling, page faults, uprobes and `python3` (needed for allocations). It can pin the choice in `djinn.perf.runner`, `djinn.perf.distro` and `djinn.perf.path`; with `auto` (default) the first working one is used, and when none works the error says why and offers the install command.

`perf` runs on Linux: natively on a Linux host, or through WSL on Windows. The program is compiled for Linux with debug info, recorded, and the result is imported (nothing is injected into the binary). Needs `perf`, `objdump`/`addr2line` (binutils) and, for allocation profiling, `python3` on the Linux side.

Because the profiled build is made on Linux, the extension needs a Linux `djinnc` and `libdjinn_runtime.a`: set `djinn.perf.compiler` and `djinn.perf.runtimeLib` (build them on Linux, see `tools/bootstrap.sh` and `tools/build_runtime.sh`), or bundle them in `toolchain/linux/`.

Commands:

- `Djinn: Profile with perf` samples the CPU. Hot lines get a heat background and a hint with the percentage, the samples and the operation behind the cost (integer division, memory load, overflow check, calls, …).
- `Djinn: Profile memory allocations` places probes on the allocator (`__djinn_alloc`, `__djinn_alloc_zeroed`, `__djinn_realloc`, `__djinn_free`), pairs allocations with frees and reports per call site: allocated bytes, live at exit (leaks), live at peak, or allocation count (`Djinn: Choose memory metric`). Probes add a few microseconds per allocation.
- `Djinn: Profile touched memory pages` records page faults (resident growth, not allocator sizes).
- `Djinn: Profile and compare optimization levels` records the program at several levels (for example O1 and O3) and opens a table with each function's samples per level. `Djinn: Compare saved profiles` does the same for profiles already recorded.
- `Djinn: Stop profiling` ends a recording (status bar button or the Djinn Profile view). `Djinn: Import perf profile`, `Djinn: Toggle profile hints` and `Djinn: Clear profile` manage results.

The **Djinn Profile** view (Explorer) is a namespace tree ordered by cost; functions expand to their hot lines. The filter button hides everything outside the project (std, runtime, libc, kernel). `Djinn: Show assembly (profile)` opens the disassembly beside the source, each instruction with its share of samples and the source line next to the first instruction that came from it; it follows the file and cursor.

Results are written to `.djinn/perf/` of the profiled project. Each sample is attributed to the nearest frame in your project, or in the standard library when the stack has none. Djinn coroutine frames can stop the unwinder early, so callers are not always known.

### `launch.json`

Every option can be set in a launch configuration (F5 / Run and Debug), so nothing depends on one machine. Use `"mode": "profile"` with the `djinn` debug type:

```json
{
  "type": "djinn",
  "request": "launch",
  "name": "Djinn: Profile allocations",
  "mode": "profile",
  "target": "${workspaceFolder}",
  "args": ["--example"],
  "env": { "KEY": "value" },
  "cwd": "${workspaceFolder}",
  "profile": {
    "kind": "allocations",
    "metric": "live",
    "optimization": "O3",
    "duration": 30,
    "frequency": 499,
    "callGraph": "fp",
    "runner": { "type": "wsl", "distro": "<wsl distro name>", "user": "root", "perf": "perf" }
  }
}
```

- `kind`: `cpu`, `allocations` or `pages`. `metric` (allocations): `alloc`, `live`, `peak`, `count`.
- `levels`: `["O1", "O3"]` records each level in turn and opens the comparison table (instead of `optimization`).
- `duration`: seconds per run; `0` records until the program exits or you stop it.
- `runner.type`: `wsl` (default on Windows) or `native` (default on Linux; `"sudo": true` runs it through sudo). `distro`, `user`, `perf` (path of the perf executable) and `workDir` (where the profiled build is made, default `$HOME/.djinn-perf`) adapt it to the machine.
- `args` is a list (each item is quoted), `env` sets variables for the program. Omitted values fall back to the `djinn.perf.*` settings.
- The target is never taken from inside the extension's own folders; set `target` when the workspace has no `djinn.proj`.

The snippets "Djinn: Profile CPU", "Profile allocations", "Compare optimization levels" and "Profile on a Linux host" create these configurations.

## Debug and release builds

Build and Run make release builds (`--release`, `djinn.build.optimization`, default `O2`) without stack frames; turn on `djinn.build.debugInfo` to give them debug information too. A debug session builds the debug variant (`--debug`: debug information and the stack frames behind panic reports). Profiling builds a release build with debug information, so no stack frame code is in what it measures.

Debug builds use `-O0` (`djinn.debug.optimization`) and, when available, a `std.djlib` built with debug info in a `debug/` folder next to the normal one, so locals and struct members are visible and breakpoints work in the standard library too.

## Run and debug on Android

Djinn UI apps (`libs/android`, see `examples/android-hello`) run on Android devices and emulators from the same F5.
Needs the Android SDK and NDK (Android Studio installs both), a JDK (`keytool`, the APK is signed with a debug key), Git Bash
on Windows, and a Djinn checkout or a toolchain with the Android tools. **Djinn: Android Doctor** lists what is missing.

- **Djinn: Select Android Device** picks an attached device or starts a virtual device (AVD) and remembers it
  (`djinn.android.device`). Without a choice the only attached device is used.
- **Djinn: Run on Android** / launch configuration `Djinn: Run on Android` builds the app for the device's ABI
  (`build/android/<abi>/`), installs the APK, starts it and streams its log into the *Djinn Android* output.
  **Djinn: Stop Android App** ends it.
- **Djinn: Debug on Android** / `Djinn: Debug on Android` builds a debuggable APK with debug info, starts `lldb-server` from the
  NDK inside the app and attaches the LLDB debugger, so breakpoints are set in `.djinn` files. Needs the **CodeLLDB** extension
  (`vadimcn.vscode-lldb`).
- **Djinn: Android Screenshot** saves the device screen to `build/android/screenshots/` and opens it.
- `djinn-android` tasks (`build`, `run`, `debug`) chain the same steps from `tasks.json`.

The application id, label and minimum API come from an `android:` section of `djinn.proj` (all optional):

```yaml
android:
  package: "dev.example.app"
  label: "My app"
  min-api: 26
```

Launch configuration properties: `platform: "android"`, `mode` (`run`, `debug`, `build`), `device` (an adb serial or `"ask"`),
`abi` (`arm64-v8a` or `x86_64`) and `package`. Settings: `djinn.android.sdk`, `.ndk`, `.device`, `.abi`, `.bash`, `.toolsDir`.

`node scripts/android_smoke.js <app dir> [--build]` exercises the device, install, start, log and screenshot steps against a
real device or emulator without starting VS Code.

