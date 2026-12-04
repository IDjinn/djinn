# Djinn

[![Build](https://github.com/IDjinn/djinn/actions/workflows/ci.yml/badge.svg)](https://github.com/IDjinn/djinn/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/IDjinn/djinn)](https://github.com/IDjinn/djinn/releases/latest)

A compiled, statically typed systems language with a C-like syntax. It compiles through LLVM, has no garbage collector,
and its compiler is written in Djinn.

**[Documentation](https://djinn-docs.vercel.app)** · [Quick tour](https://djinn-docs.vercel.app/docs/tour) ·
[Examples](examples) · [Changelog](CHANGELOG.md)

## A taste

```djinn
import std::sys;

union Shape {
    Circle(f64),
    Rect(f64, f64)
}

f64 area(Shape shape) {
    return switch shape {
        Circle r -> 3.14159 * r * r,
        Rect w h -> w * h
    };
}

struct NegativeSize;

f64 square_area(f64 side) throws(NegativeSize) {
    if (side < 0.0) {
        throw NegativeSize();
    }
    return area(Shape::Rect(side, side));
}

task<i32> delayed_answer() {
    await Task.delay(10);
    return 42;
}

task<i32> main() {
    f64 total = try square_area(3.0) ?: 0.0;
    mut i32 sum = 0;
    for (i32 i in 0..10) {
        sum += i;
    }
    i32 answer = await delayed_answer();
    Console.printf($"area={total} sum={sum} answer={answer}\n");   // area=9 sum=45 answer=42
    return 0;
}
```

## Why Djinn

- **Native code**: LLVM backend with `-O0`..`-O3`/`-Os`/`-Oz`, plus a JIT (`--run`) with tiered recompilation.
- **Memory safety without a GC**: immutable by default, moves, `Disposable` cleanup, a borrow checker, bounds-checked
  strings and arrays; raw pointers need `unsafe`.
- **Async built in**: a function that returns `task<T>` is a coroutine, driven by the runtime's event loop.
- **Errors are values**: `throws`, `try`, `result<T, E>` and contracts (`require` / `ensure`); no unwinding.
- **Compile-time programming**: `constexpr`, `consteval`, hygienic macros and opt-in reflection.
- **Batteries**: a standard library, `.djlib` libraries, a test runner, a language server, a VS Code extension, a UI
  framework ([libs/ui](libs/ui/README.md)) and a JavaScript web target.

## Install

Releases are built for linux-x86_64 and windows-x86_64, and include `djinnc`, `djinn-lsp`, the runtime and the std.

```bash
curl -fsSL https://github.com/IDjinn/djinn/releases/latest/download/install.sh | sh    # Linux, macOS
```

```powershell
irm https://github.com/IDjinn/djinn/releases/latest/download/install.ps1 | iex         # Windows
```

Linking needs `clang` on `PATH`. Save the program above as `hello.djinn`, then:

```bash
djinnc hello.djinn -o hello --std            # debug build
djinnc hello.djinn -o hello --std --release  # optimized
djinnc hello.djinn --run --std               # run in process
```

Installer options, the Windows setup wizard, updating and uninstalling:
[Installation](https://djinn-docs.vercel.app/docs/installation).

## Build from source

You need LLVM 21 (with the C API library on `PATH`), `clang`, Bash and an existing `djinnc` as the seed.

```bash
bash tools/bootstrap.sh --seed <path to djinnc> --runtime-dir runtime   # three stages and a fixpoint check
bash tools/build_runtime.sh --out build/runtime                         # prebuilt runtime library
djinnc test libs/testing                                                # run a project's tests
```

## Reference

| Document | Contents |
|---|---|
| [djinnc/USAGE.md](djinnc/USAGE.md) | Compiler options, `djinn.proj`, testing, bootstrap |
| [djinnc/LIBRARY.md](djinnc/LIBRARY.md) | Libraries and the `.djlib` format |
| [GRAMMAR.md](GRAMMAR.md) | Syntax (EBNF) |
| [djinn-lsp](djinn-lsp/README.md), [VS Code extension](tools/vscode-djinn/README.md) | Editor support |
| [AGENTS.md](AGENTS.md) | Guidelines for contributors and agents |

## Repository

```
djinnc/      compiler            std/         standard library
runtime/     C runtime           libs/        testing, UI and platform libraries
djinn-lsp/   language server     tools/       bootstrap, builders, VS Code extension
tests/       conformance suite   docs/        documentation site (submodule)
examples/    sample programs
```
