# Djinn Lang

## Philosophy

Djinn is a compiled language that uses LLVM IR as its backend with a C runtime. Strongly inspired by C, C++ and C#,
the main focus is a language with great Developer Experience, simplicity, and high performance.

The compiler generates async code by default (LLVM coroutines; an `async` function that can never suspend is compiled
as a plain function, see `--no-async-elision`).

## Language at a glance

Full references: the documentation site (`docs/content/docs`, a submodule), `GRAMMAR.md` (EBNF syntax, keep it in sync
with parser changes), `djinnc/USAGE.md` (options), `djinnc/LIBRARY.md`, `examples/`. Design proposals (not
implemented): `djinnc/GUARANTEES.md`, `djinnc/WEB_API.md` (the `std::web` API framework).

- **Types**: `i8`–`i64`, `u8`–`u64`, `f32`/`f64`, `nint`, `bool`, `str` (trivial view), `string` (owned
  heap text), `arr<T>` and `slice<T>` (views of stack or heap memory, converting to each other), pointers (`T*`, `ptr<T>`), `T?` nullable with `??`, `object`, `auto`. Integer overflow
  modes via literal suffix or type: `w`rapped / `t`rapped / `c`hecked / `s`aturating. Without a suffix the file's
  default applies: wrap, or checked under `overflow: "checked"` / `--overflow=checked` (`ast/node/overflow_default.djinn`,
  `Node.runtime_mode()`). The std, the libraries and djinnc itself are written for `checked` and set it in `djinn.proj`. The
  warnings `E6012` (wraps where `throws(Overflow)` is listed), `E6013` (`--warn-overflow`: can panic) and `E6014`
  (nothing throws a listed `Overflow`; the type checker sets `FunctionInfo.raises_overflow`, so a new way to throw must
  set it) are in `semantic/checker/overflow_warnings.djinn`; their editor quick fixes in `semantic/checker/overflow_fixes.djinn`. A diagnostic about a node underlines what
  `NodeSpan` (`ast/node/node_span.djinn`) says it covers, and quick fixes are built by the compiler from the AST and
  sent in the JSON (`DiagnosticFixes`): `djinn-lsp` applies them and never reads the code again to work them out.
- **Declarations**: structs (methods, properties, static methods, brace init, compile-time field defaults `i32 jobs = 4;`, `Duration t = Duration.from_seconds(30);`
  that initializers and attribute uses fill in, `E3099`), `enum`/`union` as tagged unions with
  payloads, interfaces + `impl`, generics with `where` constraints (monomorphized), namespaces/`import`, type aliases,
  `extern "C"` blocks for FFI.
- **Closures**: `fn(A, B) -> R` types and `(a, b) => expr` lambdas (captures copied or moved, read-only inside; a `fn`
  value moves and frees its environment; a task returned where a `fn` returning nothing is expected is spawned). See `semantic/checker/type_checker_closures.djinn` and
  `codegen/code_generator_closures.djinn`.
- **Expressions**: `$"interpolation {x:6}"`, `is` pattern matching (`obj is i32 v`), range-for (`for (i32 i in 0..10)`),
  `switch`, `auto { x, y } = expr;` destructuring, `likely`/`unlikely`/`sizeof`/`typeof`/`prefetch` intrinsics.
- **Errors are values**: `result<T, E>`, `optional<T>` and error propagation; there are no real exceptions. Runtime panics
  are `R<code>` errors from `djinnc/src/support/source/runtime_errors.djinn`.
- **Mutability**: immutable by default, `mut` opts in. Pointer ops need `unsafe`.
- **Platform code**: `[Platform(windows, web, desktop, mobile, native, ...)]` drops a declaration on other targets, and
  `name.<platform>.djinn` files replace `name.djinn` (`driver/project.djinn`, `Target.platform_rank`).
- **Attributes**: `[Name(args)]` (named arguments `name = x` or `name: x`), mapped to LLVM function/parameter attributes (`ForceInline`, `Hot`, `Cold`, `Pure`,
  `Restrict`, `Align`, `Unroll`, `Vectorize`, `Export`, ...). Unknown name is an error. `attribute X(targets);` declares new ones.
  `[Suppress]` (`WarningScopes`), `[Assume]` and the version of `[Obsolete]` are taken apart in `parser_promises.djinn`; the
  warnings at uses are in `usage_warnings.djinn`; what an `assume` proves to callers is in `semantic/flow/path_facts.djinn`.
  `[TailCall(mode)]` and `[AsyncElision(mode)]` are answered in `semantic/async/optimization_requests.djinn`.
- **Macros**: token templates expanded and re-parsed (`parser/parser_macros.djinn`), multi-rule, pattern matched
  (`expression`/`identifier`/`literal`/`type`/`block`/`statement`/`tokens` fragments, variadic `expression... xs` with
  `$for`, `local` for single evaluation), hygienic template locals, `name!(...)`/`name![...]`/`name!{...}`, namespaced
  (visible from their namespace and importers), collected before parsing so order does not matter.

### Ownership and borrow checker

Implemented in `djinnc/src/semantic/` (`symbols/ownership.djinn`, `symbols/borrow.djinn`, `checker/type_checker_ownership.djinn`).

- Every type is **Trivial** (copied: numbers, `bool`, pointers, `str`, `arr<T>`, payload-less enums, structs of trivial
  fields) or a **Value** (moved: structs implementing `Disposable`, structs with a field that needs disposal, tagged enums,
  `string`).
- Move semantics: a local moves when returned, assigned to a field/index, used in a struct initializer or passed by value;
  using a moved variable is an error, assigning re-initializes it. A move inside a loop of a variable declared outside
  it is `E5001` when its path can reach the next iteration (`checker/type_checker_loop_moves.djinn`): it is allowed
  before a `return`, `throw`, `break` of that loop or an assignment to the variable. `fn` values are moved like any
  Value, so a recursive function cannot pass its `fn` parameter on from a loop. A Value parameter is owned (and disposed) by the callee.
  Extern functions, operators and property accessors borrow their parameters.
- Unions never dispose their payload. A local moves when used as a variant payload. Moving a name bound by `is` or a
  `switch` arm also moves the matched local (`E5001` on reuse); from a field, element or pointer it is `E5008`.
- `Disposable` (`void disposable()`) runs at end of scope in reverse order, before `return`/`throw`/propagation, on
  `break`/`continue` and on reassignment, also through a pointer (`cell.held = x`, `*p = x`) unless the code is `unsafe`,
  which may be filling in raw memory (the flag of the `ASSIGN` node); drop flags exist only for variables that are moved or uninitialized. Temporaries,
  values moved into containers and coroutines cancelled while suspended are not disposed. `Cloneable<T>` is the explicit copy.
- **Borrow checker**: `T* p = &x;` (safe pointer to a local) borrows `x` until `p` leaves scope. While live, assigning,
  `x++` or moving `x` is an error, and a second `&x` is an error when `x` is `mut` (exclusive); borrows of immutable `x`
  are shared. Diagnostic `BORROW_CONFLICT`. Limits: only a declaration initialized directly with `&x` is tracked (not
  borrows passed to calls or stored in fields), reads are not checked, and the borrow lasts the whole scope.
- **Lifetimes** (feature `lifetimes`, language 0.15; see "Lifetimes" in `GRAMMAR.md`): `BorrowFlow`
  (`semantic/borrow/`) runs over the typed AST of the whole program after the type checker and follows which locals and
  parameters each variable may point at (`BorrowSet`, a set of `BorrowOrigin`), joining branches and repeating loops.
  `E5006` a borrow outlives its value, `E5011`/`E5012`/`E5013` about the signatures (`LifetimeDeclarations`); sources
  without the feature get only warning `E6024`. A function without lifetimes that is `unsafe` or older than the feature
  is summarized from its body (`FunctionInfo.lent_parameters`), and a library records the ones that lend nothing
  (`Effects.LENDS_NOTHING`). Lifetimes live in `TypeRef.lifetimes` and `GenericParams.lifetimes`, apart from the type
  arguments: `Node.generics()` is null for a declaration that has only lifetimes, `Node.declared_params()` is not.
  A move or an assignment of an owning local turns the borrows of it into `INVALIDATED` origins (`E5003` at the next use;
  `SymbolTable.moved_values` says which identifiers move). `BorrowTypes.keeps_handle` makes a `Disposable` with a field
  of a type with lifetimes (`array<T>`, `map`) hold a borrow.
  A type that needs disposal says nothing about its `T*` fields (`BorrowTypes.may_hold`): what a value of it borrows is
  what was stored (`FunctionInfo.stored_parameters`, `Effects.STORES_NOTHING` in a library). `borrow_flow_disposal.djinn`
  checks, at every exit of a scope, that `disposable()` reads nothing of a local that ended before.
- **`mut` methods** (feature `mutable-this`, on from language 0.16; needs `lifetimes`): `public mut void push(T value)`
  changes `this`. `borrow_flow_mutation.djinn` asks for `mut` on the variable, the `T*` parameter or the method that is
  changed (`E5014`) and turns the borrows of the memory the value owns (`BorrowOrigin.owned`, field path in `BorrowPath`)
  into `CHANGED` origins (`E5003` at the next use). The checks follow the feature of the file of the *caller*; the parser
  always reads `mut`. The std declares it: a method that may move or free memory is `mut`, one that only hands out more
  (`arena.alloc`, `pool.acquire`) is not, or each allocation would end the one before. `djinnc/`, `runtime/core` and
  `std/sys/spectre_progress.djinn` cannot write `mut` methods until the seed is 0.15.10 or later.
  `djinnc` itself is checked with the feature on and writes `'a` where it needs it; `tools/seed_source.sh` drops the feature for the seed (an older checker), and the seed must be 0.15 or later to read `'a`.
- **Exclusive pointers** (feature `exclusive-pointers`, on from language 0.16; needs `mutable-this`):
  `borrow_flow_exclusive.djinn` asks for `mut T*` at a write through a local pointer (`E5014`) and turns the other pointers
  to the same place into `ALIASED` origins (`E5003` at the next use). A `LocalVariable` knows what it was made from
  (`flow_source`, `flow_parents`); the pointers a write came through stay. `unsafe` is exempt.
- **`owned-new`** (on from language 0.16): `check_new` types `new T()` as `owner<T>` and `gen_new` fills its fields, so both
  depend on the field order of `std/memory/owner.djinn`.
- **Blocks on the stack** (`codegen/stack_promotion.djinn`, optimized, unsanitized, not the JIT): after the LLVM
  pipeline, a `__djinn_alloc` of a constant size (512 bytes, 2048 per function) outside a loop whose address only reaches
  loads, stores through it, `getelementptr`, `phi`, `select`, comparisons, memory intrinsics, calls and its own free becomes
  an `alloca`; `__djinn_malloc_aligned` too, up to 64. A call qualifies when LLVM inferred `captures(none)` and `nofree` for
  the callee, so a runtime function without `[NoFree]` in a callee keeps the block on the heap: `__djinn_panic` has it, the
  calls of `--stack-frames` do not. `tests/djinnc/llvm_opt.sh` tests it, because conformance binaries have stack frames.
  LLVM's `attributor` heap-to-stack is not used: it also takes blocks allocated in loops.
- **Results built in place** (`codegen/code_generator_in_place.djinn`, optimized programs only): a function that returns
  more than 32 bytes gets a second form `name.into` that takes the destination. A declaration, a `return` and an
  assignment to a local nothing borrows (`LocalVariable.is_lent`, set by `BorrowFlow`) call it directly, and a local
  every `return` gives back lives in the destination from its declaration.
- **Pointers across a suspend** (`POINTER_ACROSS_SUSPEND`, E5010): a local or parameter of type `T*`/`ptr<T>` declared before an `await` cannot be used after it (a resume may happen on another thread; atomic pointer access is not implemented, issue #54). Assigning it again re-arms it. Exempt: `void*` handles, `this`, and uses inside `unsafe`. Not tracked: `.sync`, loops that carry the pointer into the next iteration, `str`/`arr`/`slice` views.
- Ownership types live in `std/memory`: `owner<T>` (single owner; `home` says which arena or pool the memory goes back to,
  null for the heap), `shared<T>` (atomic refcount), plus `arena`, `pool` and `allocator`, whose `create<T>(value)` gives an
  `owner<T>`. `Alignment` is a `u64` that holds only powers of two. `owner` and `allocator.create` allocate above 16 bytes of
  alignment with `__djinn_malloc_aligned`, which only `__djinn_free_aligned` frees: change both sides together.
  `delete p` (feature `delete-statement`, `Intrinsic::DELETE`) makes the same choice as `new` (`allocate_aligned`,
  `free_aligned`). `BorrowFlow` reads the bodies of a library's generics for what they lend, so `std.djlib` and the std from
  source get the same errors.

### Compile-time evaluation

`constexpr` / `consteval` functions and variables run in a tree-walking evaluator over the type-checked AST
(`semantic/const_eval/`), writing results back into the AST as literals. Compile-time `if` keeps only the taken branch;
`[Foldable]` extern math functions can be called on the host. Range analysis (`semantic/range/`, `djinnc/RANGE.md`) proves
bounds and overflow facts for the optimizer and the checked arithmetic modes.

### Lowerings

`semantic/lowering/` rewrites the typed tree just before code generation, after every analysis (`LoweringPass.all()`, one
`Lowering.on(name, kind, apply)` each, turned off by `--no-lowering=<name>`). `single-contains` rewrites a one-element `contains` into `==`; `contains` marks a call of an [Intrinsic]
`contains` over constants (`arr<T>.contains` in the std) for a lookup without the array; `text-switch` marks a `switch` on
text with constant labels. `E.values()` of a payload-less enum is checked into the array literal of its variants.

### Reflection

`typeof(T)` gives a `TypeInfo*` (kind, flags). Types marked `[Reflect]` (or all, with `--reflect-all`; `--reflect-none`
disables; `--reflect-annotated` is the default) get a `TypeInfoExt` with fields (offset, `mut`, attributes), methods
(function pointers, parameters, flags), attributes, implemented interfaces, and `EnumInfo`/`VariantInfo`/`HeaderInfo` for
enums and unions. Use the `Reflection` struct (`Reflection.ext/field/method/implements/enumeration/variant`). Nothing is
generated for types that are not boxed, `typeof`'d or reflected, so it is zero-cost when unused. `typeof(function)` returns a
`MethodInfo*`; `Type#fields`, `#methods`, `#properties`, `#attributes`, `#constructors`, `#interfaces` and `$inspect` are
compile-time queries. The test runner finds `[Test]` methods through reflection. `TypeInfo`/`FieldInfo`/`MethodInfo`/... are
declared in the core and overridden by `std`; keep both layouts in sync.

`ReflectionTables` (`semantic/reflection/`) builds these tables once, as cells of the evaluator. The evaluator reads them
(`const_eval_reflection.djinn`), code generation emits them (`reflection_row`), so a query gives the same answer in
`constexpr` and at run time; a new field of a reflection struct is a new cell there. The checker folds what reads the
type of a name written in the program (`type_checker_reflection.djinn`), so such a type needs no `[Reflect]` and only the
tables that are used are emitted. `typeof(T) is Struct s` is a call to `__djinn_members_as`/`__djinn_variants_as`.
Type sizes and offsets come from `TypeLayout`, which `check_layout` compares with LLVM.

### JIT and tiering

`djinnc prog.djinn --run --runtime-lib <lib>` executes `main` in process through ORC LLJIT (`driver/jit.djinn`); dead code
unreachable from `main` is dropped first. `--tiered` adds a three-tier JIT (`driver/tiering.djinn`, `runtime/tier.c`): tier 0
unoptimized with hit counters, tier 1 `-O1` with branch counters for hot functions, tier 2 `-O2` with `!prof branch_weights`.
Coroutines, variadics, struct-by-value functions and `main` stay in tier 0; no on-stack replacement; incompatible with `-g`.
Related tests: `tests/djinnc/tiering.sh`, `jit_panic.sh`.

### Libraries (`.djlib`)

`--library` builds a single file with object code plus the Djinn interface source, so macros, attributes, generics,
constexpr and reflection survive separate compilation; generics dedup across modules (`LinkOnceODR` + COMDAT). `djinn.proj`
(`library-mode`, `libs`, `sources`, `reflection-mode`, `native-libs`, `entry`, `test-libs`, `test-excludes`) describes projects. Inspect with
`djinnc --inspect-lib`.

### Async

`async`/`await`, `spawn`, `yield` on LLVM coroutines, scheduled by the C runtime (`runtime/scheduler.c`, thread pool, event
loop, `io_socket.c`). A function is async when its written signature returns `task<T>` and its body awaits (or it is
`main`), or when it says `async`, which also requires `task<T>` (`E3075`); callers get the task and `return` takes `T`.
The error type of the task comes from `throws(E)` (`E3077`). Without `await` or `async`, a `task<T>` function only passes
a task on. `await` in a function that does not return a task is `E3076`, in a `sync` function `E3061`. The postfix `.sync`
blocks on a task (warning `E6005` in async code). Coroutine wrappers: `codegen/coro_wrappers.djinn`,
`codegen/code_generator_coroutines.djinn`.

## Code Guidelines

- Generated code should be as simple as possible to be easily extensible later.
- Do NOT write line-by-line comments, unless explaining complex expressions (e.g. math) or something that only
  meaningful variable names could explain. Do NOT document code sections with comments.
- Run the tests related to every edit as soon as you make it, so a regression shows up in minutes. Prefer the
  narrowest run that covers the change: `--filter <suite or test name>` for the conformance runner, and
  `tests/djinnc/unit.sh` for `djinnc` unit tests, the dependency graph and the `djinn.proj` scripts.
- Before opening a pull request, run everything CI runs, in this order, and fix every failure first:
  1. the stages: build `djinnc` from stage0, then with itself, and confirm the fixpoint (`tests/djinnc/fixpoint.sh`:
     stage2 IR must equal stage3 IR);
  2. the complete conformance suite, including crash tests (`tests/conformance/ctest.sh <djinnc> --crash --jobs 8`);
  3. the unit tests (`tests/djinnc/unit.sh <djinnc> <runtime lib>`).
  On Windows run them from a Visual Studio developer prompt with `DJINN_USE_LLD=1`. A green filtered run is not
  enough: a change that passes its own tests can still break the compiler's own source (it compiles itself) or
  another suite, and CI runs the full set on Linux and Windows.
- A new feature or rule needs tests for it: new cases in `tests/conformance/src/suites/`, a script under
  `tests/djinnc/` when it involves `djinn.proj` or command-line options, and updates to every existing test whose
  expectation the change moves.
- A new language feature must be checked against the library system (`djinnc/LIBRARY.md`): decide whether a `.djlib`
  interface, object or loader needs to change for it (macros, operators, attributes, reflection, generics, interfaces,
  impls, enums, numbers, structs), and add a case to `tests/conformance/src/suites/library.djinn` when it crosses the
  library boundary. `std` is consumed as `std.djlib`, so a feature that only works from source breaks `--std`.
- A change to syntax or semantics (a keyword, modifier, declaration form, macro, attribute, diagnostic code or embedded
  language) must be checked against the language server (`djinn-lsp/`: `analysis/lexer.djinn` keywords, `analysis/scanner.djinn`
  declarations and modifiers, `features/completion.djinn`, `ext/` embedded languages, `tools/vscode-djinn` grammar). When
  it is affected, update it in the same change and add a case to `djinn-lsp/tests/` (`python tests/<name>_test.py <lsp exe>`).
- A new language feature or a change to existing behavior must also update the documentation: the `docs` submodule (`docs/content/docs/`) gets the new or changed page in its own commit, and the pull request commits the updated submodule pointer. Do not leave the pointer stale.
- When a change to the compiler (`djinnc/`) is something the next build, test or example needs (a new feature or fix that
  `libs/`, `std/`, an example or the language server uses), publish a new release of `djinnc` with a bumped version in the
  same change, and build with that release. Building new library sources with an older installed `djinnc` fails with
  confusing errors (stale-toolchain errors such as an unknown struct or a manifest entry it cannot read).
- The compiler is `djinnc/`, written in Djinn. The C++ compiler (stage0) was removed; it stays available in the
  `stage0-final` tag. Every semantic or codegen error has its own diagnostic code (`DiagnosticErrors`).

## Build and test

Requirements: LLVM 21 with the C API (`LLVM-C.dll`/`libLLVM-C.so` on `PATH`), `clang`, Git Bash. A seed `djinnc`
(tag `stage0-final`, or any later `djinnc`) is always needed.

`runtime/core/float_pow10.djinn` (the powers of ten of the float formatter) is generated by `python tools/float_pow10.py`;
`--check` verifies it.

`djinnc/src/codegen/target/cpu_table.djinn` (the features of each x86 and AArch64 `--cpu` name) is generated: after moving to
another LLVM, run `CLANG=<clang of that LLVM> bash tools/cpu_features.sh`. CI runs it with `--check`.

```bash
bash tools/build_runtime.sh --out build/runtime                       # runtime lib (djinn_runtime.lib / libdjinn_runtime.a)
djinnc djinnc -o build/stage2/djinnc --runtime-dir runtime            # build the compiler (a dir with djinn.proj is accepted)
bash tools/bootstrap.sh --seed <djinnc> --runtime-dir runtime [--runtime-lib <lib> --lld]   # seed->stage1->2->3, fixpoint, samples, bench
bash tests/djinnc/fixpoint.sh <stage1 djinnc> <runtime dir> [runtime lib]
```

Conformance suite (`ctest.sh` builds a seeded `djinnc`, then the runner, then runs it):

```bash
bash tests/conformance/ctest.sh <seed djinnc> --filter <suite or test name>
bash tests/conformance/ctest.sh <seed djinnc> --crash --jobs 8        # full run, as CI does
bash tests/conformance/ctest.sh <seed djinnc> --require Link --crash --library
```

With a runner already built (`tests/conformance/build.sh <djinnc> <runtime lib> <out>`):
`<runner> --compiler <abs djinnc> --runtime-lib <lib> --filter SamplesTests`.

Unit tests: `bash tests/djinnc/unit.sh <djinnc> <runtime lib>` (runs the `djinnc` and `libs/testing` projects plus the
scripts in `tests/djinnc/`). `djinnc test <dir>` builds and runs a project's `*_test.djinn` (`-- --filter ...` goes to the
test program, `--watch` reruns on change).

To add a conformance test, add a `[Test]` method to any struct in `tests/conformance/src/suites/`; it is found through
reflection, no registration. Source is inline (`Verify.source(src).runs(Expected.exit(3))`); error cases use
`.diagnostics(Expected.error(DiagnosticErrors.X).at(line, col))` and fail on any missing or extra diagnostic.

## Diagnostics for agents

`djinn-lsp diagnostics <file>` lists the problems of a file, one short line each (`#3 13:14 error E1000 ... [fix]`), and
`djinn-lsp explain <file> <#>` gives the details and the edit for one. Prefer them over reading a large `djinnc --check`
output: list first, explain only the problem you are about to fix (see `djinn-lsp/README.md`).

## Compiler architecture

- `djinnc/src/`: `Lexer -> Parser (AST) -> semantic (analyzer, symbols, types, checker, const_eval, range, async) ->
  CodeGenerator (LLVM-C) -> object via LLVMTargetMachineEmitToFile -> clang/lld + runtime`. Everything is in
  `namespace djinnc;`, one type per file. Big types (`Parser`, `CodeGenerator`, `TypeChecker`, `SemanticAnalyzer`) are
  split by topic with `impl` blocks: the struct lives in e.g. `codegen/code_generator.djinn` and each method group in its
  own `code_generator_*.djinn` (impl files must be named after the struct file so they sort after it).
- A closed list of alternatives is an `enum`, never numbers (`SymbolKind`, `Intrinsic`, `ConstState`, `OutputKind`); bit
  masks, limits and indexes used in arithmetic stay `const`. What `Node.op()` holds depends on the kind of the node: read
  and write it through the accessors of `ast/node/node_forms.djinn` (`if_form`, `error_arm`, `is_union`, ...). An `enum`
  still converts to an integer without an error, so type the variable that holds it. Bytes are compared with character
  literals (`(char)text[i] == ':'`).
- `driver/` holds options, project (`djinn.proj`), library (`.djlib`), linker, JIT, tiering, watch mode.
- `runtime/`: C runtime (scheduler, threads, coroutines, io, sockets, filesystem, diagnostics, int128). `--runtime-lib`
  links the prebuilt one instead of compiling the sources each time.
- `libs/testing`: the Djinn test framework (`[Test]`, producers, `--bench`, `--junit`, workflows). `libs/ui` + `libs/ui_macros`: the UI library (signals, `html!`, `css!`, render modes, HTML writer, CSS engine, default responsive theme, flex/grid layout; see `libs/ui/README.md`, tested by `tests/djinnc/ui.sh` with `examples/ui-showcase`; on WebAssembly by `tests/djinnc/ui_web.sh` with `examples/ui-web`). `--target web` compiles a program to JavaScript (`codegen/js`: the typed tree walked from `main`, `[Js("template")]` calls, bindings in `runtime/js` and `libs/<name>/js`; `tests/djinnc/web.sh` with `examples/web-app`; `tests/djinnc/showcase.sh` builds `examples/showcase` as a Windows app and a web page and requires the same tree on every route). `--target wasm` is the WebAssembly add-on with the freestanding runtime in `runtime/web` and the host `runtime/web/djinn.js` (`tests/djinnc/wasm.sh`, see `djinnc/USAGE.md`). `djinn-lsp/`: language
  server. `tools/`: bootstrap, runtime/std builders, Compiler Explorer, VS Code extension.
- `docs/`: git submodule (Fumadocs site).
- CI (`.github/workflows/ci.yml`) runs bootstrap, conformance and unit tests on Linux and Windows with `DJINN_USE_LLD=1`.

## Standard Library

Files in `std/` (namespaces `std::<folder>`; consumed as `std.djlib`, built by `tools/build_std.sh`; roadmap in
`djinnc/STD_ROADMAP.md`). `import` makes a namespace visible; `struct size : u32;` is a type alias; the std's
`str`/`string`/`arr`/`object`/`TypeInfo` replace the core's when `--std` is used.

- `types/` — `types.djinn` (size, bool, `optional<T>`, `result<T,E>`, `object`), `str.djinn`, `string.djinn` (immutable
  string with a static flag), `text_methods.djinn` (methods and operators of both), `characters.djinn`, `arr.djinn` (`arr<T>`),
  `numbers.djinn` (`INumber`, `ISigned`, `IIntegral`, `IFloat`), `integers.djinn` and `floats.djinn` (`struct i32 : IIntegral;`),
  `sizes.djinn` (opaque `Bits` and `Bytes`), `reflection.djinn` (`TypeInfo`, `TypeInfoKind`), `traits.djinn`;
  `types/text_hash.djinn` — word-at-a-time string hash
- `runtime/declarations/` — the intrinsics and traits of the compiler as documented declarations. Only the language server
  reads them; a new intrinsic or trait gets its entry there
- `types/constraints.djinn` — interfaces (Hashable, Comparable, Equatable, Addition, Serializable, Disposable, Cloneable)
- `collections/` — `array<T>` (push, get, set, reserve, destroy), `map<Key, Value>` hash map, `range` (start, end, step,
  bounds; length(), contains(), is_empty()), `slice`, `sorting` (`Sorting.sort`/`binary_search` on `slice<T>`), `set`,
  `bag`, `stack`, `queue` (deque), `priority_queue` (4-ary min-heap), `ring_buffer`, `bitset`, `linked_list`; `array` and
  `map` take an optional `allocator`
- `memory/` — `arena` (bump allocator with `mark`/`reset_to`/`reset`, blocks from `__djinn_alloc`), `pool`, `allocator`
  (heap, arena or pool handle), `MemorySource` (what `arena` and `pool` share), `owner<T>`, `shared<T>` (atomic refcount)
- `text/` — `string_builder`, `Text` (join, number to text, utf-8), `Utf8` (strict RFC 3629 validation and sanitizing: no overlong forms, surrogates or bytes past U+10FFFF), `Numbers`, `Chars`, `str`/`string` methods (`split`,
  `replace`, `repeat`, `toUpper`, `parseI64`, `utf8At`, ...), `interner`/`symbol` (scoped or `interner.shared`),
  `ByteSearch` (SIMD `find_byte`/`find_any` with a scalar fallback), `IFormatInto`/`append_into`
- `text/unicode.djinn` — `Unicode`: emoji and code point classes, grapheme clusters, `display_width`
- `color/` — `Color` (packed 0xRRGGBBAA; HSL/HSV/OKLab/OKLCH, mix, WCAG contrast, hex, `NamedColors`), `Palette`, `Harmony`, `Gradient`, `ColorScheme`
- `graphics/` — `PathData` (SVG path to polylines), `VectorRaster`, `Bitmap`, `IconPack` (icon data in `libs/icons_*`, generated by `tools/icons/build_icon_sets.py`, credits in `THIRD_PARTY.md`), `TrueTypeFont`
- `encoding/` — `byte_buffer`, `Hex`, `Base64`; `hashing/` — `Hash` (FNV-1a, xxHash64, SHA-256, HMAC-SHA256);
  `security/` — `SecureMemory` (`wipe`, `constant_time_equals`, kept as written by `compiler_barrier` and `value_barrier`)
- `format/` — `csv_reader`/`csv_writer`, `toml_reader` (streaming), `xml_writer`/`xml_reader` (pull reader, no DTDs)
- `filesystem/` — validated `Path`/`PathBuf`/`FilePath`/`DirPath`, `Directory` capability, `File`, `FsError`; `std::filesystem::native` is the unsafe
  layer (see `std/filesystem/README.md`)
- `sys/` — `console`, `io`, `debug` (assertions), `libc` (FFI: malloc, free, printf, memcpy, ...), `atomic`, `intrinsics`,
  `math`/`math_native` (`Math.sqrt`, ... foldable at compile time), `process`, `system` (panic hooks), `task`, `logger`,
  `spectre` (terminal UI: tables, trees, spinners), `terminal` (`Terminal.is_tty`, `color_enabled` with NO_COLOR /
  CLICOLOR_FORCE / TERM=dumb), and the typed platform APIs over `runtime/os.c` (`environment`,
  `arguments`, `handle`, `module`, `memory_region`, `thread`, `system_info`, `duration`, `os_error`), `instant`
  (opaque `Instant` monotonic clock, `Clock.unix_millis`), `byte_size` (`ByteSize`), `locals` (`ThreadLocal<T>`,
  `AsyncLocal<T>`, over `runtime/locals.c`), `task_group` (`TaskGroup`: tasks at the same time, limits, cancellation;
  a scope of `runtime/locals.c` that the scheduler and the sockets check), `affinity` (`CpuAffinity`: CPU and NUMA placement, over `runtime/affinity.c`)
- `cli/` — typed command lines: `commands<T>` parses into a struct (one command) or a union of commands (groups nest),
  driven by reflection; attributes `Program`, `Command`, `Argument` (index, env, stdin, count, rest, prompt, aliases,
  deprecated), `Range`, `Exclusive`; field defaults are option defaults; `--help`/`--version` and errors with "did you
  mean" suggestions, colored like Spectre when `Terminal.color_enabled`. `i32 main(std::cli::commands<T> c)` is
  desugared by the parser (`parser_cli_main.djinn`) into a `main` that calls `commands<T>.from_process()`
- `meta/tokens.djinn` — `Token`, `TokenStream`, `TokenClass` for procedural macros (`proc macro` / `proc attribute`)
- `net/socket.djinn` — async sockets; `net/http.djinn` — `HttpClient` over `runtime/io_http.c` (the web targets use
  `fetch`: `runtime/js/std/net.djinn`, `runtime/web/djinn.js`); `net/http_server.djinn` — HTTP/1.1 `HttpServer<H>`
  with an `HttpHandler` (keep-alive, chunked bodies, limits, timeouts through a watchdog task that shuts the socket
  down; rejections logged to `std.net.http`); `net/http_status.djinn`, `net/url.djinn` (`Url` like JS's encodeURI* plus `Url.decode_path`, `QueryString`), `net/uri.djinn` (`Uri` validated, `Uri.parse_http` refuses userinfo, bad hosts and ports; `HttpRequest` refuses bad urls, verbs and header injection with `HttpFailure::BadRequest`); `util/` — `json` (raw handles), `JsonDocument`/`JsonValue`, `JsonReader` (pull), `JsonWriter`,
  `version`. `libs/std_macros` holds the std's proc macros (`json!`), shipped in `lib/` (proc macros cannot live in
  std.djlib)
- `builtin/coro.djinn` — coroutine utilities
