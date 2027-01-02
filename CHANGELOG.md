# Changelog

## [Unreleased]

### Added

- `Reflection.KIND_SIGNED`, `KIND_FLOAT`, `KIND_POINTER`, `KIND_STRUCT`, `KIND_UNSIGNED`, `KIND_STR` and `KIND_STRING`, next
  to the kinds of a `TypeInfo` that already had a name.
- `sizeof` and `alignof` of a struct or a union are constants: `constexpr i32 BYTES = (i32)sizeof(Point);`.
- Reflection runs at compile time: `typeof(T)`, `T#fields` and the other queries, and the methods of `Reflection`, work in
  `constexpr` and `consteval` code, and `constexpr Type t = typeof(Point);` is valid. What only exists at run time (a
  function pointer, the value of an attribute, the defaults) can be passed on but not read.
- A type written in the program needs no `[Reflect]`: `Reflection.enumeration(typeof(Color)).variants` is a constant, and
  only the tables that are used go into the program. `[Reflect]` is still needed when the type is only known at run time,
  such as the one of an `object`.
- `for (var variant in info.variants)` goes through any table of a `TypeInfoExt`, `EnumInfo`, `MethodInfo` or another
  reflection struct, and through `T#fields` and the other lists, with no `unsafe`; `info.variants.length` is its length.
- The compiler answers what it knows even with `--reflect-none`, which only drops what the running program would look up.
- `typeof(T).isStruct`, `isEnum`, `isUnion`, `isInterface`, `isPointer`, `isInteger`, `isFloat`, `isText` and `isVoid`.
- `typeof(T) is Struct`, `Enum`, `Union` or `Interface` is a constant expression, and `typeof(T) is Struct s` also gives the
  members: `if (typeof(T) is Struct s) { for (var field in s.fields) ... }`. It works in `if constexpr` and, for a type
  that is only known at run time, when the type is marked `[Reflect]`.
- The tables of a type say more: `type` in `FieldInfo`, `ParamInfo`, `PropertyInfo` and `HeaderInfo`, `returnType` in
  `MethodInfo`, `payloadTypes` in `VariantInfo`, and `namespaceName`, `typeArguments` and `alignment` in `TypeInfoExt`.
  `Reflection.size_of(field)` is the size of a field.
- djinn-lsp knows reflection: hover, completion and go to definition for `typeof(T)`, `T#fields` and the other queries, and
  `typeof(T) is Struct s`. `var` and `auto` show the type they infer on hover, and as an inlay hint in `for (var x in list)`
  too.
- A property can be `constexpr`: `constexpr bool isEmpty => this.length == 0;` can be read in constant expressions.
- `Reflection.ext`, `enumeration`, `field`, `method`, `implements`, `variant`, `variant_named`, `variant_index` and `header`
  can be called from safe code.

## [0.15.13] - 2027-01-01

### Added

- `task` without type arguments is `task<void>`.
- `this` as a return type: `public this append_char(char c) { ... }` gives the receiver back, to chain calls. Every
  `return` is `return this;` and the last one is not written (`E2017` otherwise).
- The editor shows, in faded text, the type of an `auto` variable, the names of the parameters of a call and the
  `return this;` of a method (`djinnc --check --inlay-hints`, `textDocument/inlayHint` in the language server).
- Hint `E6038`: a mask of a bitwise operator written in decimal, with a fix to hexadecimal or binary. Hint `E6039`:
  the limit of a number type written as a number, with a fix to `i64.MAX_VALUE` and the like.
- VS Code: escapes (`\n`, `\t`, ...) in strings and characters are purple.
- Hint `E6037`: a struct of integer constants numbered `0, 1, 2...` is better an `enum`. The quick fix declares it,
  moves the methods into an `impl` and gives the enum type to the parameters they compare with the constants; other
  uses of the constants as integers then need a cast.
- An undeclared type or function that another namespace declares (`string_builder` without `import std::text;`) says
  which one, with a quick fix that adds the `import`.
- The `naming` hint of the language server has a quick fix: it renames to the suggested name in every file that uses it.
- `std::sys` `TaskGroup`: starts tasks that run at the same time, waits for all (`wait_all`, with a time limit too), limits how
  many run (`limit`, `slot`), cancels them (`cancel`, `Task.cancelled()`) and reports failures (#292).
- `HttpServer.stop(Duration grace)`, `open_connections()` and the option `max_connections` (1024). `run()` now returns only
  when the open connections ended.
- Inline assembly, as in GCC and Clang: `asm volatile("cpuid" : "=a"(leaf) : "0"(0) : "ebx", "ecx", "edx");` in `unsafe` code,
  with named operands, `"m"` operands and clobbers.
- Language feature `exclusive-pointers`, on from language 0.16 (#397): writing through a local pointer needs `mut T*`
  (`E5014`), and the write ends the other pointers to the same value (`E5003`). Pointers to different fields are apart, and
  `unsafe` code answers for its own.
- Language feature `owned-new`, on from language 0.16 (#397): `new T()` gives an `owner<T>`, which disposes and frees the
  value, instead of a `T*` that nothing frees. `owner<T>.into_raw(value)` gives the pointer up, for `delete` or C code.

### Fixed

- The quick fix of `E6026` (turn the `if`s into a `switch`) is offered when there are comments between the `if`s: they
  go above their `case`.
- **Breaking:** indexing an `arr<T>` past its end, or with a negative index, panics with `R10010` instead of reading or
  writing other memory; `array<T>` and `slice<T>` report `R10010` too, where they stopped in the debugger (#382). Indexing
  a pointer is still unchecked and needs `unsafe`.
- A local pointer given to a function that frees it (`__djinn_free`, `free`) cannot be used afterwards (`E5001`) (#397).
- **Breaking:** an `object` compares and hashes a struct or a union with the type's own `operator ==` and `hash()`, and a
  text literal in it is a `str` and not a pointer. `"text".hash()` hashes the whole text. `TypeInfo` has two fields more,
  so a `.djlib` of an older compiler has to be built again (#370).
- A call to a `constexpr` function of an opaque type, such as `Duration.from_millis(20)`, is accepted as the argument of an
  overloaded function.
- On Windows `--run` prints in the order of the calls: `printf` and `puts` wrote to different buffers (#376).

### Changed

- **Breaking:** a line break inside the quotes of a `"..."` or `$"..."` literal is an error (`E1005`) instead of the
  hint `E6031`. The quick fixes write `\n`, keeping the text, or join the lines. `"""` literals are unchanged. Sources
  of libraries already built are not checked.
- `SecureMemory` is written in Djinn with `compiler_barrier` and `value_barrier`; the runtime has no `secure.c` any more (#291).

### Performance

- More blocks move from the heap to the stack in optimized programs: those passed to functions that neither keep nor free
  them, those of either branch of an `if`, and those aligned up to 64 bytes (#398).

## [0.15.12] - 2027-01-01

### Added

- Default arguments: `void log(str text, i32 level = 1)`. A default can use the parameters before it and call
  functions (`i64 length = strlen(message)`), and is computed at each call that leaves the argument out. Not yet in generic functions, constructors,
  operators or interface methods.
- `constexpr`, `const` and `consteval` on `extern "C"` functions, for functions the compiler can run at compile time.
- `Arch.*` for the other architectures LLVM builds for (`Mips`, `Mips64`, `PowerPc`, `PowerPc64`, `SystemZ`, `Sparc`,
  `Sparc64`, `LoongArch64`, `Avr`, `Msp430`, `Wasm64`, `AnyArm`), `Platform.FreeBsd`, `OpenBsd`, `NetBsd`, `TvOs`,
  `WatchOs`, `VisionOs`, `Wasi`, `Apple` and `Unix`, `Runtime.PointerBits` and `Runtime.CacheLineSize`.
  With the std, `PointerSize` and `CacheLineSize` are `Bytes` and `PointerBits` is `Bits` (`.count()` gives the number). The std
  declares `Endian`, `ABI`, `Threads`, `CPU` and the other members the compiler already had, so editors know them.
- `Build.ArtifactCache` and `artifact-cache:` in `djinn.proj`. `Build.StaticCache` and `static-cache:` still work.
- `[Location]` fills `str expression` with the call as it was written.
- `[Issue("id", "description", "url")]` in `std::util`. The VS Code extension shows it on hover and, with
  `djinn.issues.showState`, the state of a GitHub issue or pull request.
- The language server explains the words of `[Platform(...)]` on hover and completes them.
- `arena.create(value)`, `pool.create(value)` and `allocator.create(value)` move a value into their memory and return its
  `owner<T>`, which gives the memory back to where it came from. It cannot outlive the arena or pool (`E5006`), nor be
  used or disposed after that was moved or, with `mutable-this`, reset (`E5003`).
- `delete p;`, the pair of `new`: it disposes the value and frees it with the function that matches the alignment of its
  type. It needs `unsafe`, and a local pointer cannot be used after it (`E5001`). It is the language feature
  `delete-statement`, on from language 0.16 (#400).
- `Alignment` in `std::memory`, a number that is a power of two: a wrong constant is an error (`E3087`) and another number
  needs `(Alignment!)n`.
- `pool(size, count, alignment)` gives blocks with an alignment, and `arena.alloc(size, alignment)` takes any, not only up
  to 16. `create` of an arena, a pool and an `allocator` takes types with an alignment above 16.
- `alignof` of a number, `bool` or `char` type can be used in a compile-time constant.
- `__djinn_thread_destroy` in the runtime waits for a thread and frees its handle, which nothing could free.

### Changed

- `[Foldable]` is obsolete (`W6033`): write `constexpr` before the extern function.
- **Breaking:** the alignment of `arena.alloc` and `arena.alloc_zeroed` is an `Alignment`: one that is not a constant needs
  `(Alignment!)n`. `arena.MAX_ALIGNMENT` is gone.
- A value moved on a path that left (`if (done) { consume(x); return; }`) can be used on the others, and a value moved
  before a loop that may not run is still moved after it, also when the loop gives it a new one.
- The text fields of the std attributes (`Location.fileName`, `Deprecated.message`, `Llvm.attr`, `Target.features`,
  `Simd.operation`) are `str`.
- The `naming` hint asks for UPPER_CASE constants.
- **Breaking:** building an `owner<T>` or a `shared<T>` field by field needs `unsafe` (`E3052`): `{ .pointer = a.pointer }`
  made a second owner that freed the same memory (#397).
- **Breaking:** a value replaced through a pointer in safe code (`cell.held = x` with a `Cell* cell`, `*p = x`) is disposed
  first; it leaked. In `unsafe` code nothing is disposed, as before: write there what fills in raw memory.
- `owner<T>` takes two pointers instead of one.

### Fixed

- `owner<T>` and `shared<T>` of a struct with an alignment above 16 were not aligned to it (#400).
- On the web, an aligned allocation was not zeroed nor always aligned, and a size that does not fit in an address gave a
  small block; now the program ends (#400).
- The runtime used `malloc` and `free` next to `__djinn_alloc` and `__djinn_free`, which made the live bytes of the allocation
  statistics wrong, and read null when memory ran out in the scheduler (#400).
- `Location.fileName` was always empty.
- `[UnsafeFields]` had no effect on a generic struct.
- What a generic of a library lends is read from its body. With `std.djlib` the borrow checker accepted pointers into a
  `shared<T>` that the std compiled from source rejects, so `--sanitize` changed which programs compile.
- Disposing an `owner<T>` or a `shared<T>` that is still zero read a null pointer.
- `alignof` ignored the `[Align(n)]` of a struct.
- The `djinnc_parser` fuzz target reset the compiler state after each input but not the list of `[Suppress]` warning scopes,
  so the next input read freed memory and the fuzzer reported false SEGVs.
- A `uow` whose `writes(...)` place has no variable at its root (`writes(9)`) crashed the compiler with a null pointer panic;
  the access check now reports its error.

## [0.15.11] - 2026-12-31

### Changed

- What ends the program says so to the compiler and to LLVM (`[NoReturn]`, `noreturn cold`): `panic`, an uncaught error,
  `exit` and `abort` of `std::libc`, the runtime functions behind them and `Expect.fail`. A null check that ends in one
  of them narrows the pointer after it.

### Fixed

- The language server crashed when a file was opened before `initialized` and its check came due.

## [0.15.10] - 2026-12-31

### Added

- Default arguments of generic parameters: `struct Box<T = i32>`, `i32 sum<config opt = (config)false>(...)`. A default can
  name the parameters before it, and `sum<(config)false>(1, 2)` takes a cast constant without more parentheses.
- `[Obsolete("message", version: "0.16")]` and `[Experimental("message")]`: a warning at each use (`E6033`, `E6034`). The
  version is a `std::util::Version`.
- `[MustUse("reason")]` on a function or a struct: a warning when the result is dropped (`E6035`).
- `[Suppress(E6034)]` before a declaration, a statement or an expression hides those warnings there.
- `[Assume(condition)]` on a parameter, a result or a local variable: checked in debug, known to the compiler and to LLVM.
- `nameof(x)`: the name of a variable, member, function or type as a `str` constant.
- `[AllowFallthrough]` before a `switch`: its arms run on into the next one until a `break`.
- `[Generated]` is reserved for the compiler (`E8007`).
- `[TailCall(mode)]` and `[AsyncElision(mode)]` control these optimizations for one function, with the modes `on` (an error
  with the reason when it is not possible, `E8008`), `warn` (a warning, `E6036`), `off` and `default`. `[TailCall]` also
  works on functions that are not `async`.
- A quick fix for hint E6032, which moves the field assignments into an initializer.
- Language server: "Fix all" applies the quick fixes of one code to the file, the folder or the project.
- `mut` methods: `public mut void push(T value)` says that a method changes `this`. With the language feature
  `mutable-this` (on from 0.16, by name before), changing a variable, a `T*` parameter or `this` needs `mut` (E5014), and
  a view or a pointer into an `array`, a `map` or an `arena` cannot be used after the container grew or was reset (E5003).
- The std declares its `mut` methods, and `mut` on the pointers it writes through.
- `MemorySource`, the interface that `arena` and `pool` share.
- Optimized builds put small blocks of `__djinn_alloc` that do not leave their function on the stack.

### Changed

- Using a view of a local that was moved or assigned since is an error (E5003).
- `array<T>` and `map` cannot outlive the arena or pool their `allocator` takes memory from (E5006).
- A `Disposable` struct that keeps a pointer to a local cannot be returned, and a value cannot be disposed after what its
  `disposable()` reads, as a holder declared before its pool (E5006).
- Attributes that say nothing about the async form, such as `[NoInline]` and `[Cold]`, no longer keep an `async` function a
  coroutine.
- `assume(condition)` tells djinnc itself, not only LLVM: after `assume(x != null)` the pointer is not null. The same goes
  for a function that assumes its parameter (`Debug.assert(x != null, "...")`, `Assert.is_true`), also from a library, for
  `likely(...)` and `unlikely(...)`, and after a branch that ends in a `[NoReturn]` call.

## [0.15.9] - 2026-12-31

### Added

- Object literals: where an `object` is expected, `{ .user = { .name = "Ada" } }` builds a reflected struct from its
  shape.
- The language server shows the fields of an object literal: hover on `.name` and on reads of it, and completion after the `.`.
- An `object` passed to the `...` of a C function is an error (C read it as whatever the format said).
- A chain through a member that does not exist is one error, under that member, not one per step under the last.
- Language feature `dynamic-access` (off by default): `(T)obj.a.b`, `try obj.a.b` with `InvalidAccessError`, and
  `obj#fields` on an `object`.
- `[Reflect]` on a parameter of a function or a lambda reflects the type of what is passed to it.
- Inside an initializer, a value may name its type with positional fields: `{ .size = Size { 3, 4 } }`.
- VS Code extension: `main` and `mainsync` snippets for the entry point, asynchronous by default.

### Fixed

- `E6027` no longer reports a cast inside an `if constexpr` branch that is discarded, as in the float branches of
  `vector<T, N>`.
- The `.sync` of a task is highlighted as `await` is, instead of as a property.
- The language server shows the compiler's hints, with their quick fixes, on an open file of a library that is in the
  workspace, such as the `std` folder of this repository.

## [0.15.8] - 2026-12-30

### Added

- std: `isNear(other)` on floating-point numbers, with a relative tolerance for each type, and
  `isNearRelative(other, relative, absolute)`.
- Language server: Format Document for `.djinn` code, using the compiler's parser to find the statements.
- Language server: the hint `redundant-braces`, with a quick fix, on an `if` whose block only leaves.
- Language server: `value.switch` completes into every variant of an enum or a union.
- Hints E6028 to E6032: write `null` for a zero cast to a pointer, return a value without a variable, build an array
  with a literal, write `\n` instead of a line break inside a string, and set the fields of a new struct with an
  initializer.
- Language server: the hint `naming`, for the C# conventions (PascalCase; camelCase for private fields, parameters and
  locals).

### Changed

- **Breaking:** std: `toCString()` returns a literal that ends in NUL without copying it. Free the result only when it is
  not the text's own data.
- **Breaking:** std: `ThreadId` is an opaque `i64` with `==`.
- std: `Utf8.is_valid_text` no longer needs `unsafe` from the caller.
- std: the library is documented with `///` XML comments.
- std: `object.hash()` and the hash of a `string` are written more simply.

### Fixed

- std: `object.isTriviallyComparable` named a `TypeInfoKind` that does not exist and stopped std from building.

## [0.15.7] - 2026-12-29

### Added

- `default(T?)` is an optional that holds the default of `T`, and `default(T*?)` is null.
- Hint E6027: a cast of a variable or field to the type it already has.
- std: constants in `char` for the invisible and control characters of Unicode: spaces, line breaks, zero-width
  characters and text direction marks.

### Changed

- `default` of an enum or union is an error (E3100), also when a generic is instantiated with one: the zero value does not
  have to be a variant. Write the variant wanted. A union shaped like an optional counts as one.
- std: the hash of a `str` or `string` is now 28 bits, the width cached in literals, so a literal and a text built at run
  time with the same bytes hash alike. A hash computed at compile time matches it.
- std: a `string` keeps the hash it calculates, in its `meta`; `StringMeta.hash_of` calculates it.
- std: `==` on `object` compares values: a `str` and a `string` by their text, numbers, pointers and enums of the same
  type by their bytes. Other values are equal only when they are the same value.
- std: `==` on `str` and `string` compares the lengths before the cached hashes.

### Fixed

- std: `object.hash()` mixed only the type, so every value of a type had the same hash. It now follows the value, as
  `==` does, and an `object` with null data no longer crashes.
- An enum variant with the largest `i64` value made the parser panic (R10008) while counting the next value; a variant after it
  without a value is now a syntax error. Found by
  the `djinnc_parser` fuzzer.

## [0.15.6] - 2026-12-25

### Added

- An interface can extend others (`interface IFloat<TSelf> : INumber<TSelf>`), give a method a body that the types without
  it get, and have constants computed for each type. `(TSelf)this` is the value itself in those methods.
- `impl Iface for A, B;` and `impl T;` need no body, and `struct i32 : IIntegral;` declares the interfaces of a number.
- std: `INumber`, `IIntegral`, `IFloat` and `ISigned` give every number `min`, `max`, `clamp`, `abs`, `sign`, `isBetween`,
  `isZero` and more; the integers `isEven`, `isOdd`, `isPowerOfTwo`, `countOnes`, `leadingZeros`, `trailingZeros`,
  `rotateLeft`, `rotateRight` and the constants `ZERO`, `ONE`, `BITS`, `MIN_VALUE`, `MAX_VALUE`; the floats `sqrt`, `lerp`,
  `isInteger` and `isNear`.
- std: the opaque types `Bits` and `Bytes`, converted with `toBytes()` and `toBits()`, and `TypeInfoKind`.
- djinn-lsp: go to definition, hover and completion for the numbers (`i32`), the intrinsics (`float_bits`, `sizeof`), the
  names of `type_trait`, and the members that a type gets from an interface.
- `E3095` (opaque type converted without a cast) comes with a quick fix that writes the cast to the wanted type, and
  replaces a cast that names the wrong one (`(ByteS)this` becomes `(i64)this`).
- std: `ByteSize` has the constants `Zero`, `KiB`, `MiB`, `GiB` (1024) and `KIB`, `MIB`, `GIB` (1000), and `*` and `/`
  by an `i64`.
- std: `Console.writeLine` and `Console.writeLineSync`, `write` and `writeSync` with a newline at the end.
- std: `ThreadLocal<T>` and `AsyncLocal<T>`, one value per thread and one per task. A task keeps its own from one
  suspension to the next and passes it to the tasks it starts and to its background work.
- std: `CpuAffinity` pins a thread to a CPU or a NUMA node. Pinned from `main` it keeps every task on that CPU or node,
  and background work stays on the same node; `use_for_task` chooses another place for the background work of a task. The
  environment variable `DJINN_AFFINITY` (`cpu:N`, `node:N`) pins the event loop without a change in the program.
- A global can be initialized with a `constexpr` constructor or function, a struct or an array.

### Changed

- **Breaking:** std: `string.EMPTY()` and `str.EMPTY` are now `string.Empty` and `str.Empty`, and `isSpace` is `isWhitespace`.
- **Breaking:** std: `i32.BITS` and the others are of type `Bits`; `i32.BITS.count()` is the number.
- **Breaking:** std: `i8*` is no longer `Hashable` and `Equatable`: every pointer had the same hash and the text was not
  compared. Use `str.fromC(pointer)` as the key.
- std: the text searches of `str` and `string` share one vectorized implementation.
- std: `Spectre.bufSize` is now `Spectre.bufferSize`; the markup tags and `:name:` emojis are the enums `SpectreTag`
  and `SpectreEmojiCode`. The output is unchanged.
- The value of a constant of a struct or an `impl` is checked against the declared type, as a global's is: an opaque
  constant written as its base (`const Size ONE = (i64)1;`) is now error `E3095`.
- A cast from a number or a pointer to a struct (`(Point)(i64)0`) is error `E3073`; it compiled before.
- std: `Spectre.writeText`, `writeNumber`, `writeParam` and `writeRgb` take a `SpectreBuffer`, which knows its size, and
  `Spectre.readKey` returns `Spectre.KEY_CLOSED` when the input ended.
- std: `Console.printf` writes its text as it is; `%` was read as a C format.

### Fixed

- A method can be called on the constant of a number (`i32.MAX_VALUE.isOdd()`); it was error `E3002`.
- A constant of a generic struct (`Box<i64>.SIZE`) could not be used; the compiler had no type for it.
- `default(T)` of a number, a `bool` or a `char` can be evaluated at compile time.
- std: `toCString` of a text of 4 GiB allocated an empty block.
- libs/win32: the library builds again; it used the earlier `Spectre.writeNumber`.
- A constant in the body or `impl` of an opaque type (or of a primitive) inside a namespace can name a type of that
  namespace without qualifying it; it was error `E3001`, unknown type.
- std: `Console.write` formats its text when it is called. The task read the arguments after the caller had moved on,
  which crashed an optimized build and picked up later changes to a string.
- runtime: `await Console.write`, `Console.print` and `Console.readLine` wait for the I/O to finish. They returned at once,
  so a `main` that ended right after could print nothing.
- The variadic arguments of an async function live as long as its task. They were on the caller's stack, so a task read
  garbage or crashed after a suspension or a `spawn` (IDjinn/djinn#358). The same for a local reached through a pointer
  in a struct passed to an `await`.
- A global struct or array crashed the compiler, and a method that changed a field of an immutable one crashed the program.
- std: Spectre no longer writes past its buffers with long texts, wide bars, deep trees or large tables, no longer divides
  by zero, and its prompts end when the input is closed.
- std: `Console` formats a null pointer, a pointer, a 128-bit number and a malformed placeholder without reading invalid
  memory, `readLine` always ends its buffer, and a write the system accepted in part is completed.
- runtime: concurrent file and console writes run in the order they were started; they ran in reverse.

## [0.15.5] - 2026-12-21

### Changed

- Hint `E6026` is reported only from three branches comparing the value (`if` / `else if`, or `if`s in a row). One `if`
  with `||`, or two `if`s, are left as they are.
- std: `f32.isExactly` and `f64.isExactly`, the exact comparison where `==` on floats would be reported.
- djinnc and std: no report of `djinnc --check` left.

### Fixed

- djinn-lsp: "Convert to switch" (`E6026`) no longer writes an invalid `case` for a condition such as `x == A && ready`
  or `x == other`, and no longer moves a loop's `break` into the `switch`; those `if`s are left as they are.
- `E6015` and `E6016` no longer report a comparison of a value of a type parameter: an instance with `T = i32` warned on
  the NaN test `x != x` in `std/simd/vector.djinn`. A `[Volatile]` field compared with itself is not reported either.
- The release ships `std.djlib` (`lib/`, and `lib/debug/` for debug builds) and `djinnc` links it, so a program no longer
  compiles the std every time it is built.
- Warnings in std files are no longer shown when the std is compiled with a program.
- The `uri` and `path_decode` fuzzers exited at startup on an invalid escape in `fuzz/dicts/uri.dict`; CI now starts every
  target with its dictionary.
- djinnc no longer segfaults on a pointer type written before `(`, `.` or `::`, such as `Box<i32>*.x`; it reports a
  syntax error (`djinnc_parser` fuzzer, #350).

## [0.15.4] - 2026-12-18

### Added

- std: `PathBuf` (owned), `FilePath` and `DirPath` (borrowed) with `==`; `Directory` overloads that take them; `Directory.open_unchecked` (`unsafe`) for paths the parser rejects.
- std: `Uri` (`std::net`), a validated URI with getters (`scheme`, `host`, `port`, `path`, ...), and `Url.decode_path`, which refuses `..` and absolute paths after decoding.
- fuzz targets `uri` and `path_decode`.

### Changed

- `arr<T>.ptr()` returns `ptr<T>` instead of `ptr<i8>`.
- `HttpRequest` refuses bad URLs, verbs and header lines with CR/LF; `HttpClient` returns `BadRequest` without connecting.

## [0.15.3] - 2026-12-17

### Added

- Hint `E6026`: one value compared with three or more constants in `if`s, where a `switch` says it once. `djinn-lsp` has a quick fix that writes the `switch`.
- `str` works without the std: `==`, `switch`, indexing with a bounds check, `slice`, `startsWith` and `endsWith`.

### Changed

- Errors and warnings underline the element they are about: the name of a declaration, the written type for an unknown
  type, the member for an unknown field or function, and the whole expression otherwise, instead of a type, an operator
  or a single character.
- The overflow quick fixes are built by the compiler from the AST and sent with `--diagnostics-format=json` as `fixes`
  (replacing `fix_type`); the language server applies them instead of parsing the code again. Both must be updated together.
- djinnc is built with `non-null-pointers` and uses `?:` in its source; building it needs a seed of 0.15.2 or newer.
- With `non-null-pointers`, a raw pointer converted to a `T*` without a cast (argument, local, field, element, result) is tested too and stops the program (`R10014`) when it is null, as the cast does.

### Fixed

- djinnc no longer panics (R10009) on attributes before an empty statement,
such as `[];` (`djinnc_parser` fuzzer, #340).
- A `str` or a `string` passed to the `...` of an `extern` function goes as its data pointer. It went as a struct, and its length took the place of the next argument.
- On the web target, a std `impl` of a core type replaces the core one instead of clashing with it.
- With `non-null-pointers`, a compiler built from this source crashed when `TERM` was unset: a null reached a `T*` parameter of `SpectreProgress.animated`, which now takes `i8*?`.
- With the std, `(T*?)p` on a raw pointer no longer produces invalid IR.
- The `image_decode` fuzzer no longer reports a timeout on a valid lossless WebP of 11M pixels in 93 bytes: pictures over 2M pixels are probed but not decoded there (#337).

## [0.15.2] - 2026-12-16

### Added

- A member of a `T*?` that no null check covers is an error (`p.v`, `p.get()`), in the core library and in the std. Check it first, or use `?.`, `!` or `??`. After the check the member is read with no second test.
- `x ?: y` (together) is `x ?? y`, and the right side may be `return`, `break`, `continue` or `throw` when the whole is the value of a declaration or the right side of an assignment: `N* n = p ?: return false;`.
- Hint `E6025`: `?.` on a pointer that a null check already decided is not null.
- Feature `non-null-pointers` (on from language 0.16, or by name): `(T*)0` is an error, even in `unsafe`, because a `T*` is never null. A raw `ptr`, `ptr<T>`, `void*` or integer cast to a `T*` is tested and stops the program (`R10014`) when it is null; `(T*?)x` keeps the null. With the feature, a `T*` parameter or result is also `nonnull` and `dereferenceable` in the LLVM IR.

### Fixed

- An enum whose payloads are all copy types (the std's `T*?`, `optional<i32>`) is copied, not moved: using it again is no longer `E5001`.
- A `T*?` of the std that a null check decided, passed to a `ptr` or pointer parameter, no longer produces invalid IR.

## [0.15.1] - 2026-12-15

### Added

- A `T*?` local or parameter that a null check decided is a `T*` there (`if (p != null) take(p);`, `if (p == null) return;`, `p != null && take(p)`, loops, `?:`), `p!` (null-forgiving, stops on null and narrows `p`), `p?[i]` and `p?.flag` on a `bool` member (false when `p` is null). In the std's `T*?` the conversion to `T*` no longer produces invalid IR.

### Changed

- `djinnc` is checked by its own borrow checker (`language-features: ['lifetimes']`); `tools/seed_source.sh` drops the feature from the copy the seed builds, so the seed only has to read the `'a` syntax.

### Fixed

- `E5012` on a function that returns what a `S*'a` parameter points at when `S` holds pointers itself (`Node*'a f<'a>(Node*'a n) { return n; }`).

## [0.15.0] - 2026-12-14

### Added

- Lifetimes, with Rust's syntax: `str<'a> pick<'a>(str<'a> text, str key)`, `i32*'a`, `struct Token<'a>`, `'static`, `'_` and
  `where 'a : 'b` (#327). From language 0.15 (`language: "0.15"`, or the feature `lifetimes`) the compiler follows borrows
  through variables, casts, fields, elements, structs, containers, lambdas and calls: one that outlives its value is
  `E5006`, a result that may borrow from several parameters needs a lifetime (`E5011`), and `E5012`/`E5013` report
  signatures that do not hold. Sources in an older language compile as before, with warning `E6024` where a borrow
  dangles. See "Lifetimes" in `GRAMMAR.md`.
- `arr<T>` and `slice<T>` convert to each other, and an inline array `T[N]` converts to both, as a view of the same memory.
- Return value optimization: in an optimized build a result of more than 32 bytes is built directly in the variable that
  receives it, without copies.
- Lint warnings, on the program's own files: a comparison of an expression with itself (`E6015`), `==`/`!=` on floats
  (`E6016`), a local hiding a member (`E6017`), a pointer that is always `null` where it is dereferenced (`E6018`),
  `i <= xs.length` guarding `xs[i]` (`E6019`), `&`/`|` on booleans that should short-circuit (`E6020`) and integer
  `/` or `*` cast to a float (`E6021`). See "Lint warnings and hints" in `GRAMMAR.md`.
- A `hint` severity, shown by `djinn-lsp`, for two of them: a condition with more than three groups of `&&`/`||`
  (`E6022`) and a `string` concatenated in a loop (`E6023`).
- `fuzz/`: targets `html` (the `libs/ui` HTML writer over hostile tags, attributes, texts and island props) and
  `image_url` (the placeholder sent as a `data:` URL, through the image loader).

### Fixed

- `fuzz/`: the `html` target read 31 characters of a URL where the writer reads 32, so `data:image/png` followed by 17
  spaces and a `,` was reported as a non-raster `data:` URL (#331). It now reads 63; the writer was right.

## [0.14.0] - 2026-12-14

### Fixed

- `djinnc`: moving a value inside a loop, where the next iteration would move it again, is now error `E5001`. It was
  accepted, so a value was disposed twice; passing a `fn` parameter on from a `for` in a recursive function crashed in
  `__djinn_closure_drop` when the closure had captures. A move followed by `return`, `throw`, `break` or an assignment
  to the variable is still accepted. Code that moved the same value in every iteration no longer compiles.
- `libs/ui`: the URL filter accepted any `data:` URL that started like a raster image type, so `data:image/png+xml`,
  which a browser reads as XML, reached `href` and `src`. The type now has to end at `;` or `,` (`html` fuzzer).
- `libs/ui`: parsing a stylesheet leaked the tokens of every selector and each repeated `@layer` name.
- `runtime/image`: a PNG ending in a chunk header in its last 8 to 11 bytes passed the check on declared lengths, so
  94 bytes could make `stb_image` allocate 1 GB (`http_upload` fuzzer, #314).
- `runtime/image`: a 136 byte JPEG claiming 80 million pixels took seconds to decode, as libjpeg fills the missing
  blocks with grey. A JPEG over 4 million pixels with less than a bit per 8 x 8 block, or with more than 100 scans, is
  refused (`image_decode` fuzzer, #316, #317, #318).
- `fuzz/targets/djinnc_parser`: the harness did not put back the globals `[Platform]` and the float settings create
  lazily, so an input after one that dropped a declaration read freed arena memory. A false positive: `djinnc` itself
  compiles once per process. `Target` now frees the triple LLVM returns, which LeakSanitizer reported there.

## [0.13.1] - 2026-12-09

0.13.0 was not published (its release build failed building the icon libraries on Linux): this release also carries its
changes, listed in their own section of the changelog, breaking ones included.

### Added

- `fuzz/`: targets `memory` (heap, arena, pool, `shared`/`owner` and stack arrays), `collections` (every
  `std::collections` container and `Sorting` against a reference, with a leak check) and `strings` (`str`/`string`,
  `std::text` searching, splitting, building and interning, `ByteSearch`, number formatting and interpolation).

### Fixed

- Casting an inline array or a struct to a pointer or a number (`(ptr<u8>)buffer` for a `u8[31]` local) produced invalid
  LLVM IR or a program that crashed; it is an error now (`E3073`). Take the address with `&buffer[0]` or `&value`.
- The release workflow's icon libraries step had a literal backslash-n instead of a line continuation.
- The compiler crashed on a field default holding a struct with a `str` or `string` field (`Version v = { ... };`);
  such values are constants now, as are array literals of inline arrays and `arr<T>` (`i32[3] steps = [1, 2, 4];`). A default can also build
  a struct declared later without losing that struct's own defaults.
- `allocator.resize` over an arena copied the old size into the new block when shrinking, writing past its end; it
  copies only the bytes both sizes cover (found by the `memory` fuzz target).

### Changed

- **Breaking:** `JsonDocument.parse` throws `JsonParseError` instead of returning a document whose `ok()` is false;
  call it with `try` or `switch` on the result. `JsonDocument.literal` builds one from text already known to be valid.
- `fuzz/host`: after steal time (a burstable machine out of CPU credits) the supervisor holds the low CPU budget for 15
  minutes, doubling up to 4 hours while it repeats, instead of going back to high after a minute.

## [0.13.0] - 2026-12-09

### Added

- `--sanitize=fuzzer` (Linux): LLVM's SanitizerCoverage for libFuzzer (inline 8-bit counters, PC table, comparison
  operands, stack depth) and libFuzzer linked without its `main`, so a Djinn `main` drives it through
  `LLVMFuzzerRunDriver`. Combines with `address`.
- `fuzz/`: libFuzzer targets for the djinnc lexer, macros and parser, the std's HTTP server (framing, fragmented reads,
  chunked bodies, an end-to-end server with image, JSON and form uploads), URL, JSON, XML, TOML, CSV, UTF-8, number and
  codec functions, and the runtime's image decoders and capability file system; a Docker image
  (`.github/workflows/fuzz.yml`) and a supervisor (`fuzz/host/`) that runs them around the clock on a shared machine
  within a CPU budget and files a GitHub issue for each new crash.
- `std::text::Unicode`: code point classes (emoji, emoji presentation, modifiers, regional indicators, variation
  selectors, combining marks), `decode`, extended grapheme clusters (`cluster_length`, `cluster_count`: flags, skin
  tones, keycaps and ZWJ sequences are one cluster), `emoji_count`, `is_emoji_cluster`, `emoji_name` (the file name
  emoji sets use) and `display_width` (terminal columns).
- `std::color`: `Color` over packed `0xRRGGBBAA` (RGB, HSL, HSV, OKLab and OKLCH in and out, gamut-fitting `oklch_fit`,
  `mix`, `over`, `lighten`, `darken`, `saturate`, `rotate_hue`, `invert`, `grayscale`, WCAG `luminance` and `contrast`,
  `on_color`, `ensure_contrast`, hex in and out), `NamedColors` (all CSS Color 4 names), `Palette` (tones and shades from
  a seed), `Harmony`, `Gradient` and `ColorScheme.from_seed` (Material 3 style color roles, light and dark).
- `std::graphics`: `PathData` (SVG path data to polylines, arcs included), anti-aliased `VectorRaster` fills and strokes
  into a `Bitmap`, `IconPack` (the compact icon format of `tools/icons/svg_pack.py`) and `TrueTypeFont` (cmap 4 and 12,
  simple and composite glyphs, metrics).
- Icon libraries `icons_lucide`, `icons_tabler`, `icons_material`, `icons_phosphor`, `icons_bootstrap`,
  `icons_heroicons` and `icons_twemoji` (colored emoji); sources, versions and licenses are in `THIRD_PARTY.md`,
  regenerated by `tools/icons/build_icon_sets.py`.
- UI: `Icons.register(name, pack)` and `<img src="icon:set/name" width=".." height="..">` (tinted with the element's
  `color`, cached in the atlas), the `Icon` and `EmojiText` kit components, and `FontFaces` (ship TrueType fonts and draw
  all text with them, with weight matching and per-character fallback). Native renderers only; the web target keeps the
  browser's own fonts and emoji.
- `djinnc new --target=server` (a minimal `std::net::HttpServer`) and `--target=api` (login with HMAC signed tokens, protected routes, JSON bodies and replies, in-memory notes). Both read `--port`, `--address` (and for `api` `--secret`, `--admin-password`, `--token-minutes`, also from `PORT`, `API_SECRET`, `API_ADMIN_PASSWORD`) with `std::cli`.

- Generic operators: `operator +<T>(Span left, T right) -> Span where T : INumber`, instantiated for the operand types of
  each use after the operators written for exactly those types. `default(T)` is the zero value of a type parameter and
  `T { .field = value }` builds one field by field. Optional fields take defaults: a value, `null` or
  `optional<T>::Empty()` (`i32? retries = 3;`).
- Field defaults are any compile-time expression: calls to `constexpr` functions, `constexpr` globals, `const` members
  and struct values (`Duration timeout = Duration.from_seconds(30);`); the `E3099` error names the subexpression that is
  not constant.
- `T(args)` builds a type parameter by value, a generic struct infers its type arguments from its constructor (`Box(h)`
  is `Box<Hello>`), and `where T : new(i32, str)` requires a constructor with those parameter types (`E3005` otherwise).
- `compiler_barrier(pointer)` and `value_barrier(x)` intrinsics (unsafe; no-ops on the web target), for wiping secrets
  and branch-free selects (issue #291).
- Testing: `[Data]` replaces `[Row]` for theory data: typed `DataCell` arguments (int, f64, str per parameter) or an
  array as the fifth argument, kinds checked against the parameter types (an invalid one is a compile error), one
  report entry per row with its values in the name. Attributes accept struct and array constants.
- Installers: an `icons` component (Inno Setup, `install.ps1`, `install.sh`) and the icon libraries in the Linux release.

### Changed

- `djinn-scaffold` (`djinnc new|init|doctor`) reads its command line with `std::cli`: `--help` per command, typo suggestions, and exit code 2 for unknown options.

### Fixed

- `--sanitize=address` and `thread` on Linux: the module constructors LLVM adds (which register the instrumented
  globals) were emitted in `.ctors`, which lld and glibc do not run; they now go in `.init_array`.

Found by the libFuzzer targets in `fuzz/`:

- `HttpServer` crashed on a chunked request body whose chunk size had 16 hex digits: the size overflowed (checked
  arithmetic panics) before the digit limit was checked; such a size is now a malformed body (400) (#297).
- `toml_reader` panicked on a line that is only `[` or `[[`; such a line names no table and is skipped (#298).
- djinnc panicked on a type name such as `i99999999999` while reading its width; a width above LLVM's 2^23 bits is not a
  primitive type, so the name is reported as an unknown type (#299).
- Image decoding: a PNG whose chunk declares more bytes than the file holds is refused before decoding. stb_image grew
  its buffer to the declared length first, so a 66-byte upload made it allocate 512 MB (#300).

## [0.12.0] - 2026-12-09

### Added

- `std::net::HttpServer<H>`: an HTTP/1.1 server over `Socket`. A handler implements `HttpHandler`
  (`task<HttpServerResponse> handle(HttpServerRequest request)`); each connection runs on its own task. Persistent
  connections, pipelining, `Content-Length` and chunked request bodies, `Expect: 100-continue`, `Date`, `HEAD`.
  `HttpServerOptions` defaults to `127.0.0.1` with limits on: head size and header count (`431`), body size (`413`),
  request, idle and send timeouts (`Duration`), requests per connection; sizes are `ByteSize`. A request split over
  many packets is put together before parsing, and the head is checked before any of the body is read (no request
  smuggling: two `Transfer-Encoding`s, `Transfer-Encoding` with `Content-Length`, folded lines, whitespace before a
  colon, bare LF and NUL are `400`; other codings `501`; other versions `505`). Rejections send only the status line;
  the reason and byte offset go to the `std.net.http` logger at `warn` and come back from `HttpServerRequest.parse` as
  `HttpRequestError`. `HttpServerResponse.set_header` refuses CR/LF (header injection) and the headers the server
  writes; `write_to` answers an HTTP/1.0 client that keeps the connection with `Connection: keep-alive`.
- `std::net::HttpStatus` (the RFC 9110 status codes, the value is the code) and `HttpStatuses.reason`/`is_success`/...
- `std::net::Url`: `encode_uri_component`, `encode_uri`, `decode_uri_component`, `decode_uri` and
  `decode_form_component`, matching JavaScript's functions; `QueryString` reads a query's parameters without copying
  and never reads outside the text for an index out of range.
- `Socket.open()` and `Socket.try_accept()` (no assert), `send_all`, `local_port` (after binding port 0) and `shutdown`.
- `std::sys::Instant`, an opaque type over the monotonic clock (`now`, `elapsed`, `since`, `plus`, `is_before`,
  `is_after`), and `Clock.unix_millis`; `Duration` gets `<`, `<=`, `>`, `>=`, `+` and `-`. Runtime:
  `__djinn_monotonic_us`.
- `std::sys::ByteSize` (`from_bytes`, `from_kib`, `from_mib`, `from_gib`, `as_bytes`, comparisons), so sizes are
  declared like durations.
- `clamp(low, high)` on every integer and float type, next to `min` and `max`.
- `Hash.hmac_sha256`/`hmac_sha256_hex` (RFC 2104, checked against RFC 4231). SHA-256 and HMAC wipe their state, padded
  key and intermediate hashes before releasing them.
- `std::security::SecureMemory`: `wipe` (zeroing the optimizer may not remove) and
  `constant_time_equals(expected, received)` (time depends only on the received length, even when the lengths differ),
  in the C runtime behind a compiler barrier and never inlined (`runtime/secure.c`: `SecureZeroMemory`/
  `explicit_bzero`). Issue #291 tracks a barrier intrinsic to write such code in Djinn.
- `std::util::JsonWriter` (RFC 8259 escaping, compact or indented, non-finite floats as `null`), `JsonReader` (a pull
  reader: checked strings, numbers and nesting depth, error line and column), `JsonDocument`/`JsonValue` (an owning
  tree with chainable lookups) and `Json.key_at`/`Json.value_at`. Runtime: `__djinn_json_get_n`,
  `__djinn_json_key_length_at`.
- `libs/std_macros`, the std's procedural macros, shipped in `lib/` of the install: `json!{ ... }` checks a JSON literal
  while compiling (no trailing commas, duplicate keys or non-JSON numbers) and expands to a `JsonDocument`.
- `std::format::xml_writer` and `xml_reader` (XML 1.0 pull reader: entities, CDATA, error line and column). Document
  type declarations are skipped and never read, so no external entity or entity expansion. CDATA is sanitized and
  split at `]]>`.
- `std::text::ByteSearch`: `find_byte` and `find_any`, SIMD scans (SSE2/AVX2/NEON, picked at run time) with a scalar
  path on every other target; the JSON, XML, URL and HTTP code use them.
- `IFormatInto` and `string_builder.append_into<T>`: a value writes itself into a builder without a string of its own.
- `djinnc/WEB_API.md`: the design of the planned `std::web` API framework (controllers, typed responses, static
  reflection, static DI, and the ways to register services).

### Fixed

- `Socket.connect`, `send`, `recv` and `accept` no longer wait forever when the runtime call fails at once.
- An unknown escape in a char literal (`'\b'`, `'\f'`) is error E1004, as it already was in strings; it used to be read
  as the letter after the backslash.

## [0.11.0] - 2026-12-09

### Added

- `std::cli`: typed command lines. Commands are structs, a program with subcommands is a union of them (unions nest
  into groups), and `i32 main(std::cli::commands<T> commands)` receives the parsed value (any other parameter list on
  `main` is `E2015`). Fields are options named in kebab case; `[Argument(...)]` sets the name, short name,
  description, position (`index`), environment variable (`env`), standard input (`stdin` on an `input` field),
  counting flags (`count`, `-vvv`), the remaining values (`rest`), aliases, `hidden`, `deprecated` and `prompt`
  (asks on a terminal). `optional<T>`, `array<T>`, enums, integers with their range, floats, `bool` (`--no-x`), `str`
  and `string` are read; `[Range(min, max)]` and `[Exclusive(group)]` check values. `--help`, `help <command>` and
  `--version` are automatic; errors say what was expected and suggest a close name ("did you mean 'build'?") and end
  with code 2. Output uses Spectre's colors on a terminal and plain text otherwise (`NO_COLOR`, `CLICOLOR_FORCE`,
  `--color=always|never|auto`). `commands<T>.parse([...])` parses a given list. Example: `examples/cli-tool`.
- `std::sys::Terminal`: `is_tty`, `color_enabled` and `interactive`.
- Struct field defaults: `str output = "build/";`. The value is a compile-time constant (`E3099`); an initializer or
  an attribute use that leaves the field out gets it. Reflection marks the field (flag `2`) and
  `TypeInfoExt.defaults` points to an instance with every default.
- Attribute arguments can be named with `:` as well as `=` (`[Command(name: "build")]`).
- `[ReflectTypeArguments]` on a generic struct reflects the type arguments of its instances and every type they reach.
- A static member of a namespaced generic type: `std::cli::commands<T>.from_process()`.

## [0.10.0] - 2026-12-07

### Added

- Opaque types: `struct Handle : opaque void*;` is a type of its own with the representation of its base. It converts
  to and from the base only with a cast (`E3095`), has only `==` and `!=` (`E3096`), and its base is an integer, float,
  `bool` or non-nullable pointer (`E3097`). `transparent` says explicitly that an alias is its base (the default).
  Both words are contextual and also go before the base of a refinement (`struct P : opaque u32 where value > 0;`
  converts to `u32` only with a cast). On a struct with interfaces or type parameters they are `E3098`.
- A type alias written with `opaque` or `transparent` can have a body of methods and constants (`struct Duration : transparent i64 { ... }`), and `impl`
  accepts an alias: an opaque type owns its members, a transparent alias adds them to its base.
- Type traits: `is_opaque`, `is_refined`, `is_void`, `is_void_pointer`, `is_raw_pointer`, `is_nullable`, `is_scalar`,
  `is_union`, `is_function` and `is_disposable` in `std::types`, over the new `type_trait` names.

### Fixed

- A repeated arm of a `switch` is an error: a variant matched twice no longer counts as covering another one, and
  a repeated `case` number or enum value no longer ends in an LLVM verification failure. Repeated text labels and
  repeated `Result`/`_`, `Error` or error type arms, which compiled and never ran, are rejected too.
- Writing to a constant is `E3042` and says so: `Limits.MAXIMUM = 2` no longer reports that a constant "cannot be
  used as a variable", `MAXIMUM = 2` inside the struct no longer crashes the compiler, and assigning an element of a
  constant array, which compiled and changed nothing, is rejected. Taking the address of a constant is `E3015`.
- Indexing a constant array by its bare name inside the struct no longer crashes the compiler.
- `std::sys`: an empty `{}` placeholder in `Console.writeSync`, `Console.write` and `Console.format` takes the next
  argument; before, every `{}` printed the first one (`"{} {}", 1, 2` printed `1 1`). `{n}` still takes argument `n`.

### Changed
- **Breaking:** a field, property or method of a type parameter without a `where` bound is an error (`E3074`) where the generic declares it, instantiated or not; before, it was accepted until an instance was checked. Declare the member in an interface and bound the parameter by it.
- A type argument that does not satisfy a `where` bound is `E3005` (it was `E3050`), with a message naming the argument, the bound and the generic, and the bodies of that instance are no longer checked, so the failure is not repeated from inside the generic.
- `libs/ui`: `Components.mount<T>` requires `where T : Renderable` and `StaticPages.html<T>` requires `where T : StaticRenderable`.

## [0.9.0] - 2026-12-04

### Added
- `djinn.proj` says what a project builds under `output:`: `type:` is `executable`, `library`, `static-library`, `shared-library` or `object` (`--type` on the command line), and `target:` the machine (`wasm`, `web` or a triple). The static, shared and object outputs are for foreign programs and expose their `[Export]` functions under C names. `library-mode: true` still builds a library; `djinnc new` writes `type:`.
- VS Code: a `.djlib` opens as the report of `djinnc --inspect-lib`; **Djinn: Set Project Output...** and **Djinn: Build As...** choose the output type and machine, and tasks take `outputType` and `machine`.
- `[Dereferenceable(n)]` and `[DereferenceableOrNull(n)]` on pointer parameters and on the result of a function, `[NoUndef]` on parameters and results, and `[NoFree]` on pointer parameters. They are promises to the optimizer: a false one is undefined behaviour, and one the type cannot carry is dropped with a warning (`E8000`).
- `--cpu` names of AArch64 give their features (`sve`, `sve2`, `dotprod`, `i8mm`, ...) to `[Target]` checks and `std::simd`, as x86 names already did; before, only `neon` counted (#236).
- Tests: a `std::simd` matrix over lane types and shapes against the Djinn bodies at `-O0`, `-O2`, x86-64-v2/v3 and WebAssembly (`tests/djinnc/simd_matrix.sh`), and assembly checks per target (`tests/djinnc/simd_asm.sh`).
- The compiler checks attribute promises and warns (`W8006`) when it can show one is false: `[Const]` reading memory, `[NoRecurse]` in a call cycle, `[NoFree]` freeing, `[NoReturn]` returning, writes through `[ReadOnly]`, reads through `[WriteOnly]`, `null` for or tested against `[NonNull]`, and one pointer passed twice with `[Restrict]`. `--verify-attrs` makes them errors (`E8006`). `[Pure]` violations stay `E7003` (#42).
- `constexpr` evaluates `i128` and `u128`: arithmetic in every overflow mode, shifts up to 127 bits, bitwise operators, comparisons and conversions, with the same results as at run time. `%` on floats is evaluated too.

### Changed
- **Breaking:** pointer arithmetic (`p + i`, `p - i`, `++`, `--`, `+=`, `-=`) needs `unsafe` on every pointer, not only on raw ones (`E3052`). Safe code could read outside an object with `*(p + 1000)`.
- **Breaking:** making a `T*` or `T*?` out of `void*`, a raw pointer or a pointer to another element type needs `unsafe`, by a cast or implicitly (`E3052`). Casts between integers of the same width, conversions to `void*` or to a raw pointer, and arguments of `extern` functions are unaffected.
- **Breaking:** turning a byte pointer into text needs `unsafe` (`E3052`): the implicit conversion to `str` or `string`, a cast `(str)p`, and `$"{p}"`. The text is read up to a NUL byte the pointer may not have.
- **Breaking:** `arr<T>.data` and `arr<T>.ptr()` are raw pointers (`ptr<T>`, `ptr<i8>` in the std). Reading through them, or making a `T*` of them, needs `unsafe`; an empty or zeroed array has nothing behind it. `str.data` and `string.data` are raw pointers too.
- **Breaking:** a `T*` no longer starts as null in safe code (`E3052`): a variable without a value, a zeroed or partial initializer and a constructor that leaves a `T*` field out need `unsafe`. Give a value, or declare it `T*?`.
- **Breaking:** building `str`, `string`, `arr`, `slice` and the other std collections field by field, changing one of their fields or taking its address needs `unsafe` outside their own methods (`E3052`): their methods trust the pointer and the length. `[UnsafeFields]` asks the same for a struct of your own.

### Fixed
- A folded negative `i128` constant reached the program as a positive number, and an `i128` could not be initialized with a literal above the `i64` range.
- An integer literal larger than 64 bits wrapped without a word; it is now error `E1003`.
- `++` and `--` in a `constexpr` function ignored the overflow mode, and saturating `MIN / -1` was a compile error although it gives `MAX_VALUE` at run time.
- `-0.0` and `0.0` are one key in a `map`: their hashes differed.
- Runtime: an aligned allocation whose size wraps around is refused, a process output above 2 GB stops with a report instead of overflowing its capacity, and file reads and writes of 4 GB or more no longer truncate their count on Windows.
- The empty array literal `[]` no longer stops the program with "Size need be greater than zero".
- `(str)bytes` and `(string)bytes` measure the text, as the implicit conversion does; before, the length was 0 and disposing the `string` freed a pointer it did not own.
- At `-O0` on x86, a value holding three or more `bf16` (a `vector<bf16, 3>`) returned by a function and passed straight into a call could arrive with other lanes, a bug of the fast instruction selector of LLVM 21. Programs that use `bf16` are built without it (#236).
- `--target wasm -O2` failed to link `(f32)Math.sqrt((f64)x)`, so also the square root of `f32` lanes (undefined symbol `sqrtf`).
- A program with very many generic instances no longer stops as early with `ast node capacity exceeded`: the compiler reserves room for about two million more syntax nodes.
- On Windows, the procedural macros and `--run` of a library built with `--harden=strict` failed with `jit: Symbols not found: [ __guard_dispatch_icall_fptr ]` or crashed; the JIT now gives such code Control Flow Guard functions that pass every call (#197).
- `--sanitize` with `--run` was silently ignored; it is now an error, and so is `--run` of a library built with `--sanitize=address` or `thread`. Such libraries must be built again to be recognized; their procedural macros run, from an object without instrumentation (#197).
- Linux arm64 and Android arm64: `--harden=standard` and `strict` marked the object as using BTI and PAC but emitted neither in the program's functions (#195).
- Cross-compiling from Windows to Linux or Android left out the position independent code and the branch markers of the target (#195).
- Linux: `--lld` now links a position independent executable at `--harden=basic` and above, links `-shared` objects, and has arm64 defaults; `-shared` with the runtime compiled from source links (#195).
- Runtime: ThreadSanitizer reported a data race in the runtime itself when a program ended (#195).
- Linux arm64: linking with `--lld`, and `--run`, failed with undefined `__aarch64_*` and `__clear_cache`; the runtime no longer needs libgcc for them (#195).

## [0.8.2] - 2026-12-04

### Added
- UI: `<img zoomable>` works like a photo viewer: pinch, double tap, drag with inertia and sideways swipes (`swipeleft`, `swiperight`); an enlarged picture at rest is decoded again so it stays sharp. Touch gestures on Android only. The Android host and the `ui` and `android` libraries must come from the same release.
- Libraries record the libraries they were built on, and a program loads them transitively: naming the library it uses is enough. A missing dependency, one whose interface changed since, one written by another compiler version and a dependency cycle are reported. Existing libraries have no record and load as before; `--inspect-lib` prints `depends:` lines.

### Changed
- UI: sharp photo grids. The picture atlas is sized for the screen on Android (`Images.fit_screen`, `Images.set_screens`), `object-fit: cover` keeps only what the box shows, pictures are sampled bilinearly and decoding uses half of the processors.
- `f64` and `f32` become text with the Schubfach algorithm, written in Djinn, instead of a search with `snprintf` and `strtod`. The text is the same as before; in a release build on Windows formatting a value that is not a small integer takes about 100 times less time.
- `tools/build_std.sh` builds the std through `std/djinn.proj` instead of repeating its sources and options, so the two cannot differ. `std.djlib` now gets the project's `reflection-mode: all`, which the script did not pass.

### Fixed
- Vulkan: `vkGetPhysicalDeviceProperties` is declared and part of the import library.
- Libraries honor `[ForceInline]` across the boundary: the bitcode section keeps such a function whatever its size, so an optimized consumer inlines it. Building a library warns when the body cannot cross (a coroutine, or a reference to a symbol internal to the library). Libraries must be built again to benefit.
- On Windows, `--run` printed some floats halfway between two shortest forms differently from the built program (`(f32)1765629.25` as `1765629.3` instead of `1765629.2`).
- A `--cpu` name the target cannot use (unknown, or without support for the target) is reported as an error instead of stopping djinnc with `LLVM ERROR` (#47).
- `tools/build_std.sh` no longer fails when the ignored cache directory `std/.djinn/` exists.
- Procedural macros can use `==` and `switch` on `str`, string interpolation and other code of the core and the std. A library with a `proc macro` now also stores a self-contained object for the compiler to run; before, the macro failed with `jit: Symbols not found`. Such libraries must be built again.

## [0.8.1] - 2026-12-03

### Added
- UI: async everywhere. Event handlers, timers, hotkeys and other callbacks may call async functions; the Windows and Android hosts run the tasks between frames, so the window keeps handling input while they wait.
- UI: `resource<T>`, a value fetched by an async function, with `loading()` and `reload()`; it is fetched again when a signal it reads changes, and late results are dropped.
- `std::net::HttpClient` with `get(url)` and `send(HttpRequest)`: HTTP and HTTPS on every target (WinHTTP, Android `HttpURLConnection`, libcurl on Linux and macOS, `fetch` on the web). Failures come back in the `HttpResponse`.
- UI: `<Suspense>` (a skeleton by default) and `<ErrorBoundary>` (an alert with a retry button by default) for components that wait for data, `Pending.show` for a single resource, `resource<T>.checked` for fetches that can fail, and `Fetch.text`.
- UI: `Background.run` and `Background.compute<T>` run CPU work on worker threads; `Async.run`, `Async.settle`.
- `--target web` compiles `async`, `await` and `spawn` to promises, and `Task.delay` works there. A page running WebAssembly runs the tasks an event started.
- Runtime: a non-blocking loop turn for hosts with a loop of their own, a worker pool and a parallel loop.

### Changed
- A lambda passed where a `fn` returning nothing is expected now spawns the `task` its expression returns. Before, the task was dropped and never ran.
- UI: the software rasterizer draws with several threads (about 4x faster on a 9-thread machine in a release build).
- UI: the development server (`--serve`) handles each connection on its own task.

### Fixed
- UI: reading or writing a signal after its component was removed (a task that finished late) no longer crashes or reaches the signal that reused its slot.
- Debug builds: every thread has a stack trace and variable history of its own, so code running on worker threads no longer corrupts the main one and its failures show their own trace.

## [0.8.0] - 2026-12-03

### Added
- UI: images. `<img>` and `background-image` show PNG, JPEG and WebP pictures, decoded off the UI thread, with `object-fit`. Pictures larger than the atlas are shown reduced, and `placeholder="data:image/...;base64,..."` shows a tiny picture while the real one is missing, loading or broken (native renderers).
- UI: `<video>` with `Video.play/pause/seek` and its events. Android plays it with `MediaPlayer`, the web uses the DOM element; Windows draws only the poster.
- UI: a portable `Media` API (permissions, paged listing, thumbnails, picker, delete, share) with backends for Android (MediaStore), Windows (`WinMedia`) and the web (file input and share). djinnc gains `--permission` and `permissions:` in `djinn.proj`.
- UI: key-value `Storage` and persisted signals (`persisted<T>`), saved to a file on Windows and Android and to `localStorage` on the web. `Theme.set` and `Theme.toggle` remember the choice.
- UI: `VirtualRows` (a virtual list of rows with different heights, native only), `LayoutWatch`, `Layout.viewport_height()`, `Dom.unlisten` and `Dom.listen_mounted`.
- A language version: `language: "0.8"` in `djinn.proj` or `--lang=0.8`, and single features with `language-features:` or `--lang-feature=`. A change that would break existing code applies only to the sources that ask for it; declaring nothing means 0.7. The first feature, `namespace-externs`, changes nothing yet.
- A project in language 0.8 is warned about keys of `djinn.proj` djinnc does not know.
- A `.djlib` records the language it was built in (`--inspect-lib` shows it) and keeps it in every consumer.
- `djinn-lsp` checks a file in the language of its project.
- Build variants: `djinnc --debug` (the default) and `--release`. A release build is `-O2` without debug information, PDB or stack frames; `--stack-frames` and `-g` bring them back.
- `--overflow=wrap|checked` and `overflow:` in `djinn.proj`: what integer arithmetic without a suffix does on overflow.
- Warning `E6012`: arithmetic without a suffix that wraps in a function whose `throws` lists `Overflow`, which therefore never sees it.
- `--warn-overflow` and `warn-overflow: true` in `djinn.proj`: warning `E6013` for checked arithmetic and narrowing casts without a suffix that can panic.
- Neither warning reports an operation the range analysis proves safe. The analysis runs for them at every optimization level, so debug and release builds report the same lines.
- `djinn-lsp` offers quick fixes for both warnings, which write the suffix (`c`, `w`, `s` or `t`), and checks a file with the `overflow:` and `warn-overflow:` of its project.
- Warning `E6014`: a `throws` that lists `Overflow` on a function where nothing throws it (no `c` or checked arithmetic, no `throw`, no call that passes it on). `djinn-lsp` offers to remove it from the clause.
- The last line of a build shows its variant and overflow setting: `done 'app' (debug, overflow: wrap)`.
- A progress bar while building and linking on a terminal, with one line per stage elsewhere (`--progress=auto|plain|off`). `std::sys::SpectreProgress` draws it.
- `--inspect-lib` shows the overflow setting a library was built with.
- `test-excludes:` in `djinn.proj`: files of `sources:` a test build leaves out because its `test-libs:` already contain them.

### Changed
- The externs of `std`, the standard libraries and the core library are `public extern`: with `--strict-externs` they are now visible to your files. Without the flag nothing changes.
- A `.djlib` records the version of the compiler that wrote it, so the version policy (same major.minor) is now enforced. Breaking: libraries built by 0.7.22 or earlier all recorded 0.1.0 and are refused; build them again.
- Breaking: integer arithmetic without a suffix now **wraps** on overflow (`+ - * ++ --`, unary `-`, narrowing casts). A project that relies on the checks sets `overflow: "checked"`. The core library and the std stay checked, and libraries built before keep their checks.
- Breaking: without a variant flag a build is a debug build, so it now has debug information and stack frames; use `--release` for what you ship. `Build.Debug` follows the variant instead of `-g`.
- On Windows the linker writes a PDB only when the build has debug information. A panic in a release build still reports the failing file and line, but its native stack trace has no function names; `--stack-frames` brings the Djinn one back.
- The compiler's messages no longer start with `djinnc:`.
- VS Code extension: Build and Run make release builds, debug sessions debug builds; `djinn.build.debugInfo` is off by default.

### Fixed
- UI: on Android, `Timers.every` and `Timers.after` did not run on an idle screen until it was touched, and a CSS transition or animation started by a timer stayed on its first frame.
- UI: a click was lost when press and release hit different elements, as on a button that shrinks under the finger.
- UI: `Dialog` added a `keydown` listener to the document on every render and never removed it.
- UI: layout bugs in grid, styles and fonts, and a duplicate `android_main`.
- VS Code extension: a large CPU profile (over about 536 MB of `perf script` output) did not open and showed no error.
- `--gc-sections` did nothing for console programs linked with `--lld` on Windows.
- The wasm host could not hydrate the indented page a debug build of the server writes.

## [0.7.22] - 2026-11-30

0.7.21 was not published (its release build failed packaging the VS Code extension): this release also carries its changes, listed in their own section of the changelog, breaking ones included.

### Fixed
- The VS Code extension could not be packaged because of a relative link in its README.

## [0.7.21] - 2026-11-30

### Added
- Documentation comments in the language server: `///` and `/** */` comments with the XML tags of C# are shown in hover, completion and signature help, with completion of tags, names and `cref` targets, definition, references and rename through them, inherited interface documentation and quick fixes for broken ones. The VS Code extension highlights them, writes the comment skeleton after `///` and closes tags. The compiler treats them as ordinary comments.

### Changed
- `djinnc --check` reports every syntax error (up to 25 per file) instead of stopping at the first one, so the editor shows them together; type checking is skipped when there are any. Builds still stop at the first error.
- Struct methods tell LLVM that `this` points to a whole object (`nonnull noundef dereferenceable align`), which lets it move field reads out of loops and conditions. Breaking for `unsafe` code that calls a method through a null or too short pointer: it is undefined behavior, even when the method reads no field.
- An unknown `[Abi(...)]` name on an `extern` declaration is an error (`E3067`), as it already was on a definition.

### Fixed
- The compiler crashed on a macro, generic parameter or macro parameter that is not a name, and on a stray `[` after an earlier syntax error.
- `extern "C"` functions that take or return a struct by value did not follow the C calling convention (crash or wrong values on most struct sizes). They are now lowered as a C compiler does it on x86-64 (Windows and System V), AArch64 and WebAssembly. Narrow integers and `bool` are extended as the target requires.
- `[Abi(Stdcall)]`, `[Abi(Fastcall)]`, `[Abi(SysV)]` and `[Abi(Win64)]` did not set the calling convention.
- VS Code extension: profiling a library project with perf (the std, for example) reported "the Linux build failed (djinnc exit code 0)". It now says that a library has no entry point to profile, without building it.

## [0.7.20] - 2026-11-28

0.7.19 was not published (its release build failed on the language server): this release also carries its changes and those of 0.7.17 and 0.7.18, listed in their own sections of the changelog, breaking ones included.

### Added
- Refinement types (#21): `struct Positive : u32 where value > 0;` declares a type with the representation of an integer or float base and a predicate over `value`. `(Positive)x` returns a `result<Positive, ContractViolation>` (new core error type), `(Positive!)x` the value, trapping with R10013; both follow the contracts mode of the declaring file. A constant converts implicitly and is checked while compiling (`E3087`, `W6011` under `observe`/`ignore`); a refinement converts to its base and its operators yield the base. The compiler refuses zeroed storage a predicate rejects (`E3092`), in-place mutation (`E3093`), foreign functions that would produce one (`E3094`) and array, pointer or union conversions that would forge one. The web target has the `!` form and constants only. See `GRAMMAR.md`, "Refinement types".
- `try` also takes a `result<T, E>` value: `try r ?: fallback`, or `try r` inside a function that declares `throws`.
- Type arguments are inferred from inline arrays (`T[N]`, the element and the length) and from `T?` parameters.

### Changed
- Breaking: values the compiler accepted and then read as something else are errors. A union with payloads (`optional<T>`, `result<T, E>`) or an inline array converts implicitly only to its own type (`E3054`), and array literal elements must convert to the element type. A number literal whose array type is inferred widens to the widest element of its kind (`[1, big]` is an `arr<i64>`); other signedness mixes need a cast.
- Breaking: `impl` of a generic type names distinct parameters, not types (`impl Box<i32>` applied to every instance, `E3006`); a type parameter is declared once (`E3003`); extra explicit type arguments are `E3004`; an unknown interface in a `where` bound is `E3007` even if the generic is never used.
- Breaking: an overflow suffix on a type argument is part of the instance. `Box<i32s>`, `Box<i32w>` and `Box<i32>` are different types (also `arr<u32w>`, `optional<i32s>`, `task<i32s>` and every other generic type), so assigning one to another is an error (`E3054`).

### Fixed
- `i64? x = 5;` and `optional<f64> y = 2.5;` produced an empty value; the literal now takes the payload type.
- An `extern` block after an `import` made the imported types unknown.
- The compiler crashed on a `void` field or union payload, including one from a type argument (`Box<void>`), on a `void` array, and on a struct that holds itself by value; they are `E3048` and `E4003`.
- `null` no longer decides a type argument of a generic call.
- A generic struct ignored the overflow mode of its argument: `Acc<i32s>` trapped (R10008) instead of saturating. Its fields, methods and impls now follow it, as generic functions do, and the mode is inferred through `Box<T>` and `T?` parameters.

## [0.7.19] - 2026-11-28

0.7.17 and 0.7.18 were not published: this release also carries their changes, listed in their own sections of the changelog, breaking ones included.

### Added
- Template parameters that take constants, as non-type template parameters in C++: `struct Array<T, N>` takes a type or a constant for `N`, `struct Ring<T, u8 CAPACITY>` only a `u8` constant. An argument is a literal, a `constexpr` global, a struct constant or enum variant, or a parenthesized constant expression (`Matrix<(N * 2)>`, `i32[(cells(N))]` with a `constexpr` function). In a call to a generic function a plain constant name goes after a type argument (`count<i32, LANES>()`) or in parentheses (`shade<(LANES)>()`). Inside the instance the name folds to its constant; it is inferred from the arguments of generic functions. New errors: `E3078` (not a constant, or it does not fit the parameter), `E3079` (a constant used as a type), `E3080` (a type given to a constant parameter), `E3082` (a constant parameter that is not an integer, bool, char or enum).
- Inline arrays `T[N]`: N elements held in the value (fields, locals, parameters), copied with it, built with `{}` or an array literal of exactly N values. Indexing is bounds checked at compile time for a constant index (`E3057`) and at run time otherwise (R10010); an element of an immutable holder cannot be changed (`E3042`); a size that is not a positive constant, a literal of another length and elements that own memory are `E3081`. They are copied as a whole, so one type holds at most 4096 values in inline arrays (`E3081`): keep larger buffers in an `arr<T>` or a `List`. Works on the web target too.
- Templates that instantiate themselves without end stop at 256 levels with `E3084`.
- An `arr<T>` converts to `slice<T>`; one made from the `arr` a method returns keeps borrowing the receiver (`E5003`, `E5006`).
- `Name<args>.member(...)` calls a static member of a generic instance (`vector<u64, 4>.splat(1)`).
- `type_trait(T, integer)` and `same_type(A, B)`: bool constants for `if constexpr` in generic code (`E3083` for an unknown trait), wrapped in `std::types` as `is_integer<T>()`, `is_float<T>()`, `is_same<A, B>()` and the like.
- `std::simd`: `vector<T, N>` (1 to 64 lanes of an integer or float type, `E3085` for another shape, wrapping integer arithmetic, comparisons into `mask<N>`, `select`, shuffles, reductions, saturating and widening operations, `load`/`store` on slices with bounds checks and `unsafe` unaligned pointer forms), `mask<N>` (`any`, `all`, `count`, `bits`), `Vectors` (`concatenate`, `low_half`, `high_half`, `multiply_add_adjacent`, `sum_absolute_differences`) and `Cpu` (the SIMD extensions of the running CPU: `Cpu.has_avx2()`, read with cpuid). On native targets each `[Simd]` operation is generated as LLVM vector code (SSE/AVX, NEON, SIMD128, or scalar code on a CPU without SIMD); the Djinn body is its reference: it runs where there is no vector form (16-bit float lanes) and gives the same result. Outside `std::simd` the attribute does nothing. The JavaScript `--target web` has no `std::simd`; `--target wasm` does. `shuffle_bytes` uses `pshufb` (SSSE3/AVX2/AVX-512BW), `tbl` on AArch64 and `swizzle` on WebAssembly when the target has them.
- `[Target("avx2")]` compiles a function for more CPU features than the program's target; calling it from code without them needs `unsafe` (`E3052`), after checking `Cpu`. Features of another architecture are ignored.

### Changed
- `str.hash()` and `string.hash()` of a constant fold at compile time (`constexpr u64 KEY = NAME.hash();`), and text literals carry the low 28 bits of their hash in `StringMeta` (above the 4 flag bits), so comparing two literals with different hashes returns without reading the bytes. `literal.meta.bits` is no longer just `1`: read the flags with `bits & 15` (`StringMeta.FLAGS_MASK` in std).
- The hash of texts over 64 bytes runs on two `vector<u64, 4>`: AVX2 when the CPU has it, SSE2 otherwise on x86-64, scalar elsewhere; the value is unchanged.
- The x86 features of a `--cpu` name come from a table generated from LLVM (`tools/cpu_features.sh`), which knows every name LLVM 21 does: calling a `[Target]` function no longer needs `unsafe` on a CPU that has the features but was missing from the old list (`emeraldrapids`, `lunarlake`, `sierraforest`, ...). A name outside the table gets the SSE2 baseline.

### Fixed
- A struct passed, assigned or returned where a different struct is expected is `E3054`. It was accepted, and the program read the bytes as the other struct. Two instances of one generic are different structs: `signal<u32> version = state(0);` makes a `signal<i32>`, so write `state((u32)0)`.
- The compiler crashed at `-O1` and above on a loop inside the branch an `if constexpr` discards.
- `--target wasm` links programs that use `fma`, `f16` or `bf16` (they failed with `undefined symbol: fma`, `__truncsfhf2`, ...).
- Converting an `f64` to `f16` or `bf16` rounds once. It went through `f32`, so a value just off the point halfway between two results could round to the wrong one.

## [0.7.18] - 2026-11-27

### Added
- The body of a generic struct, `impl` block, function or method is checked where it is declared, instantiated or not, in programs and in libraries (a `--library` build with such an error writes no `.djlib`). A member missing from a type that does not depend on the parameters is `E3017` or `E3027`; on a parameter with `where` bounds, a member that neither the bounds nor any type implementing all of them has is the new `E3074`. A parameter without bounds is still checked only in each instance. A program that compiled with a broken body that nothing instantiated is now rejected.
- Typed platform APIs in `std::sys`; failures are `result<T, OsError>`. `ProcessEnvironment` (`EnvironmentVariable` with `value`, `set`, `set_if_absent`, `remove`; `EnvironmentSnapshot`), `Arguments` and `ProcessArguments`, `ProcessId`, `OsHandle` and `Pipe`, `Module` and `ModuleSymbol`, `MemoryRegion` (bounds and protection checked), `Thread`, `SystemInfo` and `Duration`. Handles, modules, memory regions, commands and child processes are released by their owner; a value left inside its `result` or `optional` is not, so move it into a local or pass it by value.
- `Process` also reports its ids, executable path, current directory, elevation, memory and CPU time, and sets its priority.

### Fixed
- `(bool)p` compares a pointer, nullable ones included, with `null`. It kept the low bit of the address, so a non-null pointer to an even address was `false`; with `std`, and on the web, a nullable pointer gave a meaningless value.
- A cast from a pointer to a floating-point type is error `E3073` instead of storing the bits of the address in the float. Cast to `u64` first to convert the address.
- The fallback of `??` is converted to the value type of the left side: a narrower number (`i64?` with an `i32` fallback, `f64?` with `2`), a literal ending a chain (`a ?? b ?? 6` with two `i64?`), a `string?` with a literal and an `i8*?` with a `str` no longer fail with `LLVM module verification failed`, with `??=` too.
- A `str` or `string` passed to an `i8*` constructor parameter (and a byte pointer passed to a `str` or `string` one) is converted as in a function call, instead of failing with `LLVM module verification failed`.
- A `str` or `string` given as an `i8*` union variant payload, and a byte pointer given as a `str` or `string` payload, is converted as in a call instead of being stored as it was, which read the wrong bytes.

### Changed
- Breaking: an async function now writes `task<T>` as its return type (`task<void>` for no value). A function that returns `task<T>` and uses `await`, or is `main`, is async, so the `async` keyword is optional; with the keyword the `task<T>` is still required (`E3075`). `return` takes a `T`, and the error type of the task comes from `throws(E)` (`E3077`). The return type of a function is no longer rewritten because it awaits: `await` in a function that does not return a task is `E3076` (use `.sync` there), including `main`, constructors, properties and operators. A `task<T>` function with neither `await` nor `async` only passes a task on. Change `async i32 f()` to `task<i32> f()`; libraries must be rebuilt.
- The unused `task<T>` struct of `std::sys`, whose methods were never implemented, was removed: it hid the core `task`. `Task.pause` and `Task.delay` return `task<void>`.
- Breaking: the untyped `Process` API is gone. `Process.argc` / `argv` are `Arguments.all()` or `Process.arguments()`; `Process.env` is `ProcessEnvironment.value`; `Process.start` and the functions taking a `void*` process are `ProcessCommand` and `ChildProcess`; `Process.run` takes a `str` and returns `result<ProcessStatus, OsError>`. `getenv` and `system` stay as raw externs in `std::libc`.
- The fallback of `??` and the argument of `Enum.parseValue` are type checked. A value without an implicit conversion is error `E3054`: a pointer, a float or a narrowing number as the fallback of an `i32?`, a pointer of another type as the fallback of a pointer, and a pointer, float, string, struct, unsigned integer or `bool` given to `parseValue`, which takes an `i64` (cast an unsigned value with `(i64)`). Before, the type checker accepted these; they then failed with `LLVM module verification failed` or compiled.
- Constructor arguments (`new Box(x)`, `Box(x)`, generic and overloaded constructors) are checked like function call arguments: a narrowing or otherwise lossy conversion is error `E3054`, which names the parameter and the struct (add an explicit cast), so is a number or a pointer of another type used as a pointer, passing `null` or a nullable pointer as `T*` is `E3053`, and a struct where a number or pointer is expected (or the reverse) is `E3024`, as in a call. Before, the type checker accepted these.
- A union variant payload is checked like a call argument, in generic unions, `optional::Value` and `result::Ok` too: a narrowing or lossy conversion, a number given as a pointer and a pointer of another type are `E3054` (`Shape::Circle(half())` with an `i32` payload and an `f64 half()` compiled), `null` or a nullable pointer given as `T*` is `E3053`, and a struct given as a number or pointer, or the reverse, is `E3024`. A union inferred from its arguments takes the type of the first one, so `Pair::Both(1, wide)` with an `i64 wide` is now an error: name the type (`Pair<i64>::Both(1, wide)`) or cast.
- A pointer (including `null` and a string literal) given as a number, `bool` or enum argument is error `E3054`, in function, method and constructor calls, variadic packs, union variant payloads, `try ... ?:` fallbacks and the arms of a `switch` over a throwing call. `take(&x)` with an `i32` parameter compiled and passed the address, and with an `f64` parameter failed with `LLVM module verification failed`. Cast to an integer type (`(i64)p`) or compare with `null`; a variable, field, assignment or `return` already rejected it with `E3053`.
- `djinnc` prints the source line under each diagnostic, with the reported span underlined (`^~~~`). The JSON format is unchanged.
- `E3054` says what could not be converted: the parameter, the function, the argument number and both types, and it underlines the whole expression, closing parenthesis included.
- The error for operands of different types names both types and points at the start of the expression instead of the operator.
- `djinn-lsp` also checks a project with a web entry (`*.web.djinn` or `index.html`) with `--target web`, so an error that only the web build reports appears in the editor, marked `(web build)`.

## [0.7.17] - 2026-11-27

### Fixed
- An installed `djinnc` can build a `ui` project with `--target web`: releases now carry the web bindings (`libs/ui/js` and the sources it shares). Without them every use of a `ui` type was `E3001: unknown type`; when a web build fails with an unknown type, the compiler now names the libraries that have no bindings and where it looked.
- `--target web` declares `Math` in `std::math`, as the native std does, so `import std::math;` finds it (it was in `std::sys`), and `Math.min`, `Math.max` and `Math.abs` take any number type instead of only `f64`.
- A local put into a union variant (`return optional::Value(value);`, `result::Ok(value)`) or wrapped into an `optional<T>` parameter is moved: it is no longer disposed while the union still holds it.
- `--run` loads the libraries the program declares (`-l`, `-L`, library files by path, and the system dependencies recorded in a `.djlib`), so a project that uses `win32` no longer fails with `Symbols not found: [ DispatchMessageA, ... ]`.
- `--run` on Windows no longer crashes when the app's code writes a global that lives in a `.djlib` (opening a `win32` window segfaulted).
- On Windows, `--run` and procedural macros no longer crash when the compiled code of a `.djlib` reads or writes a global that lives in another one (or takes its address): a library object now reaches such a global through a pointer it carries (`__imp_<name>`). Rebuild the libraries affected.
- A build, `--emit-ir` or `--emit-asm` whose output is in a folder that does not exist creates it instead of failing with `cannot write '....obj'`.
- A library that uses a generic function or struct declared in another library or in std (`Cell.put<i32>`, `array<u16>`) no longer fails to link with `undefined symbol`: the library object now defines the instances its code uses, and keeps its own copy of the constants of its dependencies. An optimized library also keeps the instances that an optimized app inlines calls to. Rebuild the libraries affected.
- An optimized program that links a library no longer fails with `undefined symbol: djinn_float_text` (or `Reflection.terminated`): the core functions that library objects call, std built with `-O2` included, are no longer internalized away.

### Changed
- A union never disposes its payload, and moving a payload that needs disposal out of one now moves what was matched: reusing that local after passing, storing or returning the bound name is error `E5001`, and moving it out of a field, element or pointer is `E5008`. Code that disposed the same payload twice this way no longer compiles. A local used as a variant payload cannot be used afterwards (`E5001`).
- An unqualified type or interface name declared by more than one imported namespace is error `E3072`, which names the candidates, instead of silently taking the one imported first. Qualify it (`a::Item`, `a::Item.id()`, `a::Color.Red`, `a::Shape::Dot()`). A type or alias of the current namespace still shadows imports, an alias now beating an imported struct of the same name; an imported type beats a std type the program did not import; and the target of an alias resolves in the namespace that declares the alias, not where it is used. The `testing` types `TextBuffer` and `NodeState` are now `TestTextBuffer` and `TestNodeState`, so a namespace that imports `ui` and `testing` can keep naming the `ui` ones; code that used the old `testing` names must rename them. `testing` and `std::text` both declare `Text`: a namespace that imports both must qualify it (`testing::Text`).
- A JIT error no longer dumps every symbol it touched: at most 10 missing symbols are named and the `Failed to materialize symbols` list becomes one line. The new `-v` / `--verbose` option prints the messages whole.

## [0.7.16] - 2026-11-24

### Fixed
- Warnings from a library's interface source (`E6007` and the like) are no longer printed when a project compiles against the library.
- A procedural macro that receives or returns an interpolated string (`$"clicked {n}
"` inside `html!{ ... }`) no longer fails with "the procedural macro produced '
', which is not a single token": the pieces of the string keep their own token classes (`INTERP_BEGIN`, `INTERP_MIDDLE`, `INTERP_END`, `INTERP_FORMAT`, 10 to 13) in `std::meta`.
- The `main` that `[Application]` generates called `App.run`, which a user struct named `App` shadowed; it now calls `ui::App.run`.

### Changed
- A `main` written in the file replaces the one `[Application]` generates, with warning `E6010`, instead of failing with `E3003`. Mark the hand-written one `[Platform(windows)]` to keep a single source for the native and web builds. Libraries that use `std::meta` or `[Application]` must be rebuilt.

## [0.7.15] - 2026-11-24

### Changed
- `djinnc new` and `djinnc init` show a dim placeholder name they fill on Tab, and need the name and `--target` when there is no terminal or with `--no-input`. Web and windows projects get the default theme as `style.css`. Libraries named in `libs:` also resolve from an installed `djinnc` (`lib` and `optional/*/lib`), so `ui` and `ui_macros` no longer need the source tree; a missing library is reported as such.
- The compiler folds constant text on its own. A literal, a constant interpolation or an immutable local initialised with one, passed to `Reflection.terminated` / `terminated_view` or converted to `i8*`, becomes the static data pointer with no call. A constructor called with constant text (`Error("message")`) is inlined and folded even at O0 (`sroa`, `instcombine`, `simplifycfg` run on modules that have such a call); no attribute is needed. `StringMeta.is_static` is `[ForceInline]`.

## [0.7.14] - 2026-11-24

### Changed
- `str` now carries the same `StringMeta` tag as `string` in the padding it already had (still 16 bytes): a literal, constexpr text or a static `string` viewed as `str` stays tagged STATIC, and `Reflection.terminated` / `terminated_view` keep the pointer when the tag is STATIC and the byte after the text is NUL. `throw Error("message")` therefore allocates nothing at run time; a `str` built any other way (`str.view`, a slice) is still copied. Layout change: every `.djlib` must be rebuilt.

## [0.7.13] - 2026-11-24

### Added
- `E7020`: a call whose constant arguments make a callee's `require` clause provably false (`half(3)` against `require(x % 2 == 0)`) is a compile error instead of a run-time panic. Only parameters that receive compile-time constants are evaluated; anything else is left to run time. The clause is not removed or weakened: it still runs in the callee for callers the compiler cannot see (unsafe, extern, other libraries).

### Fixed
- `E7008` no longer rejects `throw MyError("message")` inside an `atomic` region: a string literal argument is static read-only data, and a constructor only initializes the value it builds, so neither can write memory a rollback must restore.

## [0.7.12] - 2026-11-24

### Added
- `writes(a, b.field)` on a function lists the memory it may change besides its own locals; the body and every callee are audited (`E7013`, and `E7014` for a write the compiler cannot trace). Getters and setters count as calls. The clause and a marker for library functions that write globals travel in the `.djlib`.
- `requires uow` on a function: it can only be called inside an `atomic` or `cooperative` region or from a function marked the same way (`E7015`).
- `uow Name { ... }` declarations (participants, `require`, `ensure`, `writes`, `access`, `ordering`, `isolation`) and `uow(Name) strategy cooperative` on a method, which runs its body as an atomic region over the uow's writes with the uow's contracts (`E7016`, `E7017`, `E7018`). `access` and `ordering` are verified without generating code: a written participant must be `exclusive`, and two declarations may not order keys in conflict (`E7019`). See `examples/bank_uow.djinn`.
- The language server colors `uow`, `writes`, `requires uow`, `strategy`, `access`, `ordering` and `isolation` as keywords where they act as one, with hover and completion.
- `djinnc new [name] [--target=web|windows|executable|library]` creates a project (`djinn.proj`, a starter source, `index.html` for web); without `--target` it asks with a spectre selection. `djinnc init` writes a `djinn.proj` for the current folder step by step, and `djinnc doctor [dir] [--target=...]` checks the toolchain, `djinn.proj` and the libraries the target needs. They run in `djinn-scaffold` (`tools/scaffold`, installed next to `djinnc`).
- The language server understands record structs (`struct Name(T a, U b);`): the parameters are listed as fields of the struct.
- The VS Code extension runs a lone file without a `djinn.proj` when it has `main()` and imports only `std`; otherwise it says that a project is needed.

## [0.7.11] - 2026-11-23

### Added
- Contracts: `require` and `ensure` clauses on functions, with `old(...)` in `ensure` to read a value as it was on entry. Each library has a contract mode, `check`, `observe` or `ignore`, recorded in its `.djlib` manifest; the library's code, and the generics a consumer recompiles, follow it, and a consumer in `check` is told when an imported library only observes or ignores. `ignore` never becomes an assumption for the optimizer.
- `invariant(...)` on a struct, checked when its methods return. A write to the struct from outside its own methods is `E7002`.
- Effects inference: every function is classified as `writes`, `io`, `suspends` or `unknown`, and the table travels in the library manifest. `[Pure]` (`E7003`) and `[Effects]` (`E7004`) are verified against it, and a contract clause with an effect is `E7009`.
- `--obligations` and `--obligations=json` list the tracked guarantees and the inferred effects.
- Atomic regions: `atomic(ops) { } after_commit { }` undoes by move, cannot suspend (`E7005`), follows the pivot rule (`E7006`) and checks the write set (`E7008`); `cooperative { }` marks a region that may suspend. See `examples/bank_transfer.djinn`.
- `[NativeError]` on an `extern` function turns its failure protocol into a Djinn error; it works across libraries.
- The language server, the web target and the VS Code grammar understand contracts, invariants and atomic regions. The language server offers hover documentation and completion for `require`, `ensure`, `invariant`, `old`, `atomic`, `cooperative` and `after_commit`, keeps the outline of a struct with an invariant, and colors the contextual words (`invariant`, `atomic`, `cooperative`, `after_commit`, `old`) as keywords only where they act as one.

### Fixed
- String literals with the same contents share one private global instead of one `.str` per use (the `djinnc` binary carried about 450 repeated strings, 330 KB, among them every function and file name used by stack traces).

## [0.7.10] - 2026-11-22

### Added
- Stacked `switch` labels: a `case` or `default` label with no statements shares the body of the arm after it, `case 1: case 2: case 3: return 10;`. A label with a body still does not fall through. Native, `--target web` (plain JavaScript fallthrough) and `constexpr` evaluation agree. The `comparison-chain` hint's "Convert to switch" fix produces this form.
- `switch` accepts a `str` or `string` value: `switch (name) { case "red": ... default: ... }`. Labels have the value's type and are compared in order with `operator ==`; a `constexpr` switch on text compares the contents. Other value types still report `E3046`.
- `Files.read_all_many` and `Files.write_bytes_many` (compiler support) transfer a list of files at once through `__djinn_files_batch` with libc. `Files.read_all_many_uring` and `Files.write_bytes_many_uring` ask for one private io_uring on Linux instead (large batches, high latency storage; chunked reads, short transfers resubmitted); other platforms and kernels without it use libc. `djinnc` loads its inputs and the core library with the libc form.

- `djinn.proj` accepts the optimization options in its `compiler:` section, so scripts and real runs build the same way: `optimization: "O2"` (O0, O1, O2, O3, Os, Oz), `cpu: "skylake"`, `features: "+avx2"`, `range-opt: false` and `harden: "standard"`. The command line wins over the project (`-O`, `--cpu`, `--features`, `--no-range-opt`, `--harden=<level>`). An unknown level or `harden` value is an error.
- Hardening is on by default: ahead-of-time code on ELF targets gets `sspstrong` stack protectors, and the link adds `-z relro -z now -z noexecstack` (Linux, Android, `--lld`); the runtime built by `tools/build_runtime.sh` (or compiled by `djinnc` from source) uses `-fstack-protector-strong -fstack-clash-protection -D_FORTIFY_SOURCE=3`. The level is configurable (`--harden=off|basic|standard|strict`, `harden:` in `djinn.proj`, `DJINN_HARDEN` for the build script); `on` is `standard`, `strict` adds a canary in every function and zero-initialized locals in the C runtime. See "Hardening" in the compiler-flags docs page for the rest.

- Full hardening: `-pie` and CET (`-fcf-protection=full`) or BTI/PAC (`-mbranch-protection=standard`) on Linux and Android; `strict` adds Control Flow Guard on Windows and ShadowCallStack on Android arm64. Written against `clang`'s flags; verified on Windows x64 only.
- `--sanitize=address|undefined|thread` and `sanitize:` in `djinn.proj`: the Djinn code goes through the `asan`/`tsan` passes and the link and runtime sources use `-fsanitize`. `DJINN_SANITIZE` does the same in `tools/build_runtime.sh`. Not on Windows (`address`, `thread`), WebAssembly, Android or `--lld`.
- `--gc-sections` / `gc-sections: true` removes unused code and data at link time; the runtime is built with function and data sections. WebAssembly links with `-O2`, the web runtime builds with real warnings instead of `-w`, and `DJINN_WASM_OPT` runs `wasm-opt -O2` when it is installed.
- A library records its IEEE 754 revision in its manifest. Importing a library built with `ieee754 none` into a conforming project warns that a NaN or an infinity passed to it is undefined behavior; two different conforming revisions only log an information line, and a `none` project using a conforming library is silent. `std/djinn.proj` pins `ieee754: "2019"` (`tools/build_std.sh` passes the same values).

### Changed
- The runtime's coroutine frame cache is not compiled in under AddressSanitizer or with `-DDJINN_NO_FRAME_CACHE`: every frame goes straight to `malloc`/`free` with its exact size, so a use after free, a double free, a resume of a destroyed coroutine and a small overflow are reported by the sanitizer (`runtime/scheduler.c`). Normal builds are unchanged.

- `tools/build_runtime.sh` compiles the runtime with `-ffunction-sections -fdata-sections` (every runtime object), and our own C code (not `yyjson`) with `-fno-strict-aliasing -fwrapv`: no strict-aliasing assumptions over memory Djinn code wrote with other types, and signed overflow wraps instead of being undefined. `djinnc` links as before.

### Documentation
- New docs page "Optimization & Build Flags" (`docs/content/docs/advanced/compiler-flags.mdx`): what `-O0`…`-Oz` run, what range analysis and async elision remove, the float and `--cpu native` caveats, the flags the link step passes on each target, how the runtime library is built, and a table of things that can surprise.

### Fixed
- `async void main` that suspends (an `await` on a real task such as `Task.delay`) failed to link with `undefined symbol: __djinn_coro_destroy`: the entry point declared the function before the coroutine wrappers were defined, so LLVM renamed the definition. The wrappers now reuse the existing declaration (`AsyncVoidMainWithSuspension`).

## [0.7.0-preview.2] - 2026-11-21

### Added
- Enum variants without a payload are written without parentheses: `enum FileKind { RegularFile, Directory }`, `return FileKind::Directory;`.
- `Enum::parseValue(i64)` returns the variant that has that value, or `Unknown` (the enum must declare it, `E3034`); also on `--target web`. `std::filesystem::FsError` carries its codes and `fs_error_from_code` is `FsError::parseValue(code)`.
- Warning `E6008`: `return x == A || x == B || ...` (5+ alternatives over the same `str`/`string`/integer/enum value and constants, or `f_ignore_case(x, "a") || ...`) can be a `switch`. `djinn-lsp` reports it as the `comparison-chain` hint with a "Convert to switch" fix (the ignore-case form switches on `x.toLower()`; `comparison_chain_test.py`).
- `struct mut Name { ... }` makes every field mutable. A struct whose fields are all declared `mut` reports warning `E6007` and suggests `struct mut`. `djinn-lsp` reads `struct mut Name` (`struct_mut_test.py`).
- A `constexpr` struct or array with `str`/`string` literals, nested arrays and structs is emitted as constant static data in the binary. A text field that is not a literal is an error.
- `==` and `!=` compare `str` on the web target too (`runtime/js/std` declares the operator, compiled to `===`).
- Arrays in `html!` (`libs/ui_macros`): a component property can be written as an array literal, `<Select options=["Small", "Medium"] index={size}/>` (or `options={sizes}` with `str[] sizes = [...]`). The array is built once when the component is mounted, so a list of choices is no longer one `"A|B|C"` text split on every read. `Select`, `Menu`, `Navigator`, `Drawer`, `TabBar`, `Stack`, `Stepper`, `RadioGroup`, `Breadcrumb` and `Outlet` (`groups`) take `str[]`; `Choices.count` and `Choices.nth` have `str[]` overloads (the `str` forms stay for `"A|B"` helpers). A native element's attribute cannot be an array. `djinn-lsp` highlights the array as Djinn code (`embedded_test.py`).
- LLVM memory attributes for allocation functions, bound by attributes instead of names: `[AllocFn("family")]`, `[ReallocFn("family")]`, `[FreeFn("family")]` and `[AllocZeroed]` on a function, `[AllocSize]`, `[AllocPtr]` and `[AllocAlign]` on its parameters. They emit `allockind`, `allocsize`, `allocptr`, `allocalign`, `memory(...)`, `noalias`, `nounwind` and `alloc-family`, so LLVM can pair allocations with frees. `std/sys/libc.djinn` and `runtime/core/libc.djinn` carry them; the attributes also apply to a redeclaration of a function declared earlier. IR tests in `AllocatorIrTests`.
- `css!{ ... }` (`libs/ui_macros`): a stylesheet written as CSS, checked while compiling (blocks, `property: value`, known property names; custom properties and vendor prefixes always pass) and expanded to the `str` of its text, so it works anywhere a string did (`Styles.add(css!{...})`, a function returning the sheet, a file written at build time). `Styles.once(css)` adds a sheet a single time, for a component that installs its own from `render()`. `djinn-lsp` highlights it as CSS (selectors, at-rules, properties, values, colors, custom properties) and reports `css-unknown-property`, `css-expected-declaration`, `css-missing-value` and `css-rule-without-selector`; `libs/ui_macros/djinn.editor` binds `css`. `abstract` is a keyword for `djinn-lsp` and the VS Code grammar, and `extern "JS"`/`extern "C"` structs are symbols there. `djinn-lsp/tests/embedded_test.py`, `extern_test.py`.
- A free `abstract` function needs no body: `[Js("template")] abstract T f(...);` (web) and `[Symbol("name")] abstract T f(...);` (native), with the same `E3069` / `E3070` rules as an `abstract` method, so a binding no longer needs a dummy body that returns a made-up value.
- Interop bindings in `extern`: `extern "JS" { struct Input { [Js("$key.code")] public static i32 key(); } }` and `extern "C" { struct S { [Symbol("name")] ... } }` declare opaque, body-less structs provided by the platform (`E3068` instantiating one, `E3069` calling it on a target without a provider, `E3070` missing `[Js]`/`[Symbol]`, `E2014` bodies/fields/constructors inside). `abstract` (struct or method modifier) marks other body-less declarations (`[intrinsic]`, `[no_mangle]`); a body-less method outside `abstract` and `extern` is `E2011`. `libs/ui/js/kit.djinn` uses `extern "JS"`.
- JavaScript islands are the web default (phase 5): `[Application]` without `render:` is `render: server`, and a server or static app whose public directory has an `app.js` loads it for its islands (no flag needed). `examples/ui-web` is rewritten for it: pages from the server, a `Counter` island that starts at the 5 in its `data-props`, a todo list that starts when the browser is idle and a theme button that starts on interaction; no `.wasm` is built or shipped (`tests/djinnc/ui_web.sh` checks it and runs the site's pages on the fake DOM). `kit` components such as `Field` are not available to the JavaScript program yet (`<input bind:value>` is).
- Runtime cache: `static-cache: <seconds>` in the `compiler:` section of `djinn.proj` (constant `Build.StaticCache`, a year when absent) and `--cache <seconds>` on the native server (which wins) set how long a browser keeps the runtime; `0` is no-store, and a debug build (`-g`) never lets it be kept.
- Load strategies (phase 4): `[Client(load: visible | load | idle | interaction)]` says when the page's JavaScript takes an island over. `visible` (the default, not written in the HTML) waits until the island is near the viewport (`IntersectionObserver`, `load` where the browser has none), `load` is at once, `idle` is `requestIdleCallback`, `interaction` is the first pointer, touch, focus or key event on the island. The server writes `data-load` for the other three. `tests/web/js/load.mjs`.
- The native server loads the JavaScript islands: `--program <file>` (a file of `--public`, the program built with `--target web`) makes a page that holds islands write `<link rel="modulepreload">` for the runtime the program imports and a `<script type="module">`, in place of the WebAssembly host's tag. A program of at most 2048 bytes is written into the page (one request fewer); a page without islands gets no `<script>`. The runtime (`djinn.<hash>.js`, named after its content) is sent with `Cache-Control: immutable`. `Html.set_client_js`.
- Islands-only JavaScript (phase 3): the program of an `[Application(render: server|static)]` web build is its islands. Each `[Client]` gets a `[Island("Name")]` mount function that is a root of the program, registered in `$islands`; `$mountIslands` adopts each `<dj-island>` on its own. The page's code and `[Server]` code are not generated, and a page without islands is left as the server wrote it. The runtime is tree-shaken: only the chunks the program reaches are written (a counter page went from about 49.5K of JavaScript to about 16.5K). The runtime file name still hashes its content, so it now differs per program. An island is built from zero values plus its `data-props`, so a missing or wrong-typed prop warns and re-renders that island.
- Debug builds (`-g`) send indented HTML, one block per line; release builds send it minified (no whitespace between elements, minified stylesheet). Inline elements and `pre`/`textarea`/`script`/`style` are never reflowed, and adoption ignores the line breaks between blocks.
- Adoption in the JavaScript host (phase 2): a page the server rendered is no longer rendered again. `Node.element` and `Node.text` are `$el` and `$txt` in `ui.js`; while the app mounts they return the server's nodes in document order and the code that builds the tree links them, so no element is created and listeners and signals go onto the server's nodes. A `[Server]` / `[Static]` part keeps its `<dj-server>` HTML and its code is not in the generated JavaScript. A mismatch warns and renders the island again from its props (only that island), or the page when it is outside the islands. `tests/web/js/adopt.mjs`.
- The web target writes two files: the program (`app.js`, an ES module) and the runtime it imports (`djinn.<hash>.js`, named after its content): system code apart from user code, so the interface can be cached and a new program build does not invalidate it. The program takes from the runtime only the names it uses. `tests/web/js/exec.mjs` runs both under Node.js.
- Island props (phase 1 of the JavaScript islands model): a `[Client]` island's fields are its props. The server writes them in `<dj-island data-component="X" data-props="{...}">` as JSON (escaped for the attribute) and the JavaScript build reads them back, so the island starts from the server's values and not from its declaration; a value that is missing or of another type warns and keeps the declaration's. A prop is a `bool`, `i32`, `u32`, `str` or a `slice` of those; any other field type is a compile error at the field. `ui::IslandProps`, `View.island_props`, `tests/web/js/props.mjs`. The WebAssembly add-on still builds an island from its declaration.
- Libraries declare the language of their macros for the editor (#150): a `djinn.editor` file (`macro html = html`, `language sql { keywords: ... }`) makes `djinn-lsp` highlight and lint the body of `html! { ... }` as markup (tags, components, attributes, `{expr}` back in Djinn, tags inside `{if ...}` groups) or as a rule language. New semantic token types `tag`, `operator` and `string`; lint rules have ids (diagnostic `code`) and `lint-disable:` turns them off; `libs/ui_macros/djinn.editor` binds `html`. `djinn-lsp/tests/embedded_test.py`.
- `str`/`string` methods in `std::text`: `trimPrefix`, `trimSuffix`, `padLeft`, `padRight` (by UTF-8 length, with a `char` fill), `lines` (LF and CRLF) and `splitWhitespace`. Conformance test `text_search_trim_and_compare`.

### Changed
- `--target web` pages load the program with `<script type="module" src="app.js">` (it imports its runtime) instead of a classic `<script defer>`.

## [0.7.0-preview.1] - 2026-11-17

Preview of the UI work: the JavaScript web target and the same `libs/ui` source rendered natively and on the web. A preview release is marked as such on GitHub.

### Added
- The web target compiles to JavaScript: `--target web` writes one `.js` file instead of an object. The emitter (`djinnc/src/codegen/js`) walks the type-checked tree and writes only what `main` reaches: plain JS functions, struct values as object literals, JS strings, arrays and closures, checked / wrapped / saturating integer arithmetic as natively. `[Js("template")]` makes every call of a function the template (`$this`, `$0`, `$*`), which is how the bindings reach the browser with no wrapper: `std` is `runtime/js/std` and `libs/ui/js` is `ui` on the web (`ui.js`: push-pull signals, memos, effects, direct DOM building, keyed lists, two-way binding, router, theme). `examples/web-app` and `tests/djinnc/web.sh` (the same programs natively and under Node.js, the app on a fake DOM).
- `examples/showcase`: one front end built as a native Windows app and as a web page; `tests/djinnc/showcase.sh` checks that every route builds the same tree on both. The kit components that only build markup are shared with the web as they are (`libs/ui/js/shared.txt`).
- The WebAssembly target, now `--target wasm` (`wasm32-unknown-unknown`), an add-on next to the JavaScript web target: it builds a freestanding WebAssembly module, linked by `wasm-ld` with the web runtime (`runtime/web`: allocator, the libc Djinn declares, printf, math, JSON, logger and an event loop that never blocks) and loaded by `djinn.js` in a browser or in Node.js. `extern "mod" { ... }` imports from a WebAssembly module and `[Export("name")]` exports a function. `tests/djinnc/wasm.sh` runs programs natively and under Node.js and compares their output.
- Procedural macros while cross-compiling: they run on the host, `<lib-dir>/<triple>/` holds the target's libraries, and a library built for the host only lends its macros.
- `libs/ui` on the web: the real DOM, updated in batches from the retained tree, with delegated events, bound fields, router and address bar, timers and animations on frames. Client rendering, hydration of the server's HTML (no node created) and `[Client]` islands of server pages. `[Server]` / `[Static]` parts render inside `<dj-server>`.
- `App.run` natively: `--out <dir>` writes a static site following the internal links, `--serve <port>` is a development server. `examples/ui-web` builds as both the server and the client; `tests/djinnc/ui_web.sh` checks it all under Node.js.

### Changed
- `--target web` means JavaScript; WebAssembly is `--target wasm`. `Target.is_web()` is the web platform (both), `is_js()` and `is_wasm()` the two targets.
- `libs/ui`: the theme stylesheet moved to `ThemeSheet` (`style/theme_sheet.djinn`), shared by the native build and the web bindings; `Theme.css()` still returns it. `Dialog`, `Transition` and `Field` moved to `kit/kit_dom.djinn`, `Popup` to `kit/popup.djinn`, `Link` to `router/link.djinn` and `Key` / `Mod` to `input/keys.djinn`, so the files the web shares hold only markup.
- `libs/vulkan` delay-loads `vulkan-1.dll`: a program that uses the UI starts on a machine without the Vulkan loader and draws with the software rasterizer (Vulkan stays the default; `DJINN_UI_CPU=1` still opts out). A `-Wl,<flag>` entry in a `djinn.proj` reaches the linker with and without `--lld`.

### Fixed
- The native UI renderer draws what the browser draws for the showcase: list items get their marker (`display: list-item`, `list-style-type` disc / circle / square / decimal, `ol start`), a blank at the start of a text run is a space again (`{i} squared is {x}` drew `0squared is  0`), every font weight reaches the font provider (the Windows host picks Segoe UI Light / Regular / Semibold / Bold / Black as Chrome does, 500 and 600 were drawn regular or bold), `ch` is the advance of "0" in the font, and scroll bars take the room of a browser's (`scrollbar-width`, `scrollbar-color`, the page bar).
- The socket operations of the runtime (`accept`, `connect`, `send`, `recv`) did not mark their coroutine waiting, so the event loop resumed it before the I/O finished: an accept failed at once.
- A UI node removed while a fade ran on it got the fade's last attribute after its id was reused.
- `nint.MAX_VALUE`, `MIN_VALUE` and `BITS` follow the target instead of assuming 64 bits.
- `VulkanRenderer.create` freed nothing when it failed halfway, and `release` left the pipeline, layouts, pools, sampler, atlas, buffers and sync objects behind: both now destroy every object that was created.

## [0.6.2] - 2026-11-16

### Changed
- `djinnc <dir>` also accepts the path of a `djinn.proj`, normalizes `\` and `/` in the project path, and, with no `src` folder, compiles the `.djinn` files next to the manifest (the `std` library).

## [0.6.1] - 2026-11-16

### Added
- `(i16s)x`: a saturating integer cast clamps to the range of the target (the `w` suffix already truncated), at run time and in constant evaluation.
- `--windowed` (and `windowed: true` in `djinn.proj`): links a Windows GUI program with no console window. `-l<name>` and `-L<dir>` on the command line, with the same mapping as the manifest.
- `std::libc`: `atoi`, `atoll`, `strtoll`, `strtoull`. `Math` has `f32` versions of the error and gamma functions.
- `[Abi(C)]` marks a function as callable from C (`Stdcall`, `Fastcall`, `SysV` and `Win64` select other conventions): its signature is checked (E3067) and `&function` can be given to the system as a callback.
- `Point[n]` allocates `n` structs on the stack (like `i8[n]`) and gives a `Point*`.
- A library records the system libraries its manifest names (`'-luser32'`) in the `.djlib`; a program that imports it links them once and is told when an import library cannot be found (it looks next to the library, in `../native`, in the `-L` directories and in `LIB`). `ui`, `win32` and `vulkan` declare theirs, so `--link-arg` is no longer needed.

### Changed
- Pointer arithmetic (`p + n`, `p - n`, `p++`) steps by the size of the element, as in C. A `ptr` (void pointer) still steps by bytes.
- `__djinn_free(null)` is accepted and does nothing.

### Fixed
- `Task.delay` could finish a few milliseconds early on Windows (the timer clock ticked every 15 ms): it now uses the performance counter and never fires before its deadline.
- Linking without `--lld` on Windows failed with `undefined symbol: printf`: the clang link now adds `legacy_stdio_definitions`.

## [0.6.0] - 2026-11-15

### Added
- Closures: `fn(A, B) -> R` types, `(a, b) => expr` and `(i32 a) => { ... }` lambdas with captures (copied or moved, read-only inside), calls through locals, fields and expressions, function names as `fn` values, and `.djlib` support. New errors E3064 (assigning a captured variable), E3065 (moving a captured value) and E3066 (untyped lambda parameter without an expected type).
- Macros: `name!{...}` and `name![...]` delimiters, statement and declaration macros, `block`, `statement`, `tokens` and variadic (`expression... xs` with `$for`) fragments, bound `type` parameters, hygienic template locals, generic arguments with commas, trailing commas, `ns::name!(...)` calls, and warning W6006 when a function shares the name of a visible `name(...)` macro.

- Procedural macros: `proc macro name => handler;` and `proc attribute Name => handler;` with the `std::meta` token API (`Token`, `TokenStream`); a program that imports the library runs them while it is parsed.
- `libs/ui` and `libs/ui_macros`: the UI library (reactive core with signals, memos and effects, retained tree, `html!` markup with components, `if`/`for` regions and keyed lists, render modes declared with `[Application(render: ...)]`, `[Server]`, `[Client]` and `[Static]`, an HTML writer that escapes and sanitizes every value, and a test host that logs tree operations), with `examples/ui-showcase` and `tests/djinnc/ui.sh`.
- UI CSS engine (`libs/ui/src/style`): tokenizer, nesting, `@layer`, `@media`, `@property`, selectors with `:is()`/`:where()`/`:not()` and states, cascade with layers and `!important`, custom properties, `calc()`, `oklch()`/`color-mix()` colors; and a default light/dark theme (`Theme.set`, `--ui-*` variables) applied out of the box. `App.run` writes a full themed page.
- UI layout engine (`libs/ui/src/layout`): block and inline flow, flexbox (grow, shrink, wrap, gaps, alignment, auto margins, automatic minimum), grid (`fr`, `minmax()`, `repeat(auto-fit, ...)`, spans, auto-placement, track sizing), absolute, fixed and relative positioning. `Layout.compute(root, width, height)` caches per box and input, so a change lays out again only the boxes around it.
- UI screen scale: `Styles.set_device_scale` multiplies px, pt and the root font size (media queries stay in CSS pixels); the win32 host reads the system DPI (`DJINN_UI_SCALE=150` forces a percentage) and sizes the window and Vulkan surface by it.
- ui: `Animation.fade_out` and the `Transition` kit component: content fades out and then disappears when its signal turns false, and fades in when it turns true (immediately with reduced motion).
- ui: `transform` (scale, translate) animated with an interruptible spring: `transition: transform <time>`, drawn without relayout; buttons scale on press, the switch thumb slides, dialogs and popups pop in from 96%.
- ui: smooth (eased) scrolling for the wheel, keys and focus in the native host; pages wider than the window scroll sideways; the extra mouse buttons navigate back and forward; Escape closes a `Dialog`; `Timers.every` for looping animations, with a Motion page in the native example.
- ui: fixed a memory leak in the style engine: every declaration applied by a restyle kept its token array (and the text a `var()` produced), about 90 KB per frame of an animated page.
- ui: CSS `transition` for background-color, border-color, color and opacity (interruptible, no relayout) and motion by default: the theme eases hover, press and selection colors over `--ui-motion`, and dialogs and popups fade in and out (`data-open`), tab panels fade in; all skipped with reduced motion.
- ui: `Field` takes an optional `value={signal<str>}` and binds it both ways (typing sets the signal, setting it rewrites the field).
- UI fixes: a click reaches elements inside `{for}` regions (navigator links did nothing), positioned elements with a positive `z-index` (drop-downs, menus, tooltips) are drawn above the page and hit first, and `ClipboardBackend` is the one interface every platform clipboard implements (`Clipboard.use<T>`; win32 implements it). `DJINN_UI_H` sets the headless shot height.
- UI paint, text and native host: display list and software rasterizer (`libs/ui/src/paint`), glyph atlas with GDI fonts (`libs/ui/src/text`), `libs/win32` (window, message pump, mouse and key events to DOM events), `libs/vulkan` (Vulkan renderer, the default; the software rasterizer only when no Vulkan device exists or `DJINN_UI_CPU=1`) and `libs/spirv` (`spirv!{...}` compile-time SPIR-V assembler macro used for the shaders). `examples/ui-native` is the client-mode showcase and `examples/ui-bench` the speed, memory and CPU benchmark.
- Installers: optional components (UI libraries, Vulkan renderer) in the Windows wizard, `install.ps1` (`-Ui`, `-Vulkan`) and `install.sh` (`--ui`, `--vulkan`); the picks are kept in `.components` so updates repeat them.
- UI styles: `@supports` evaluated for real, `light-dark()` and system colors following `color-scheme`, logical properties, viewport units (`dvh`, `vi`, `vmin`, ...), `outline`, `overflow-wrap`, grid, inset, `order` and `aspect-ratio` properties, the media features `pointer`, `prefers-contrast` and `forced-colors`, and the host environment setters (`Styles.set_text_scale`, `set_coarse_pointer`, `set_more_contrast`, `set_forced_colors`). A change in the tree now restyles only the node, its subtree and its siblings.
- UI default theme rewritten after the Chrome team's modern web guidance: tokens joined with `light-dark()` (with a fallback), cascade layers with `:where()` selectors, rem sizes with the root font size left to the user, fluid headings and gutters, touch-sized targets, outline focus rings, more-contrast and forced-colors support, and the responsive layout classes `.page`, `.stack`, `.cluster`, `.tiles` and `.split`.
- `std::text::Utf8`: strict UTF-8 validation (`sequence_length`, `is_valid`, `first_invalid`, `sanitize`) with an ASCII fast path.

### Fixed
- A function from a `.djlib` owned its `Value` parameters but callers treated it as borrowing them (like an `extern` function) and disposed them again after the call: closures and strings passed to library functions were freed twice.
- Instances of the closure templates (`__closureN<...>`) used by a library were left out of its object, so a program that did not use the same `fn` types failed to link.
- A `[Platform]` declaration that was left out dropped every declaration a macro expansion had queued before it, so a procedural attribute that emitted one item per platform lost them all.
- A lambda passed to an overloaded call is checked once per candidate; only the instance the code creates is emitted now (the others referenced locals of other functions), and lambdas are no longer listed as methods by reflection.
- A string literal passed to a generic parameter infers `str` instead of `i8*`.
- `str.isValidUtf8()` accepted overlong forms, UTF-16 surrogates and bytes past U+10FFFF.
- A library built against the source std (`--std --std-dir`) no longer defines the std globals again, which made linking it with a program fail with duplicate symbols.
- Declarations produced by a macro belong to the file of the call (imports, library interface, dependency stripping), not to the file of the macro template.

- Platform-specific code: `[Platform(windows, web, desktop, ...)]` on declarations and struct members, and `name.<platform>.djinn` files that replace `name.djinn` for the target; `Platform.Android`, `Platform.Ios`, `Platform.Web`, `Platform.Desktop` and `Platform.Mobile` constants.

### Changed
- Macros are token templates expanded and re-parsed (they were AST substitutions): every macro is collected before parsing, so a macro can be used before it is declared or from another file. Macros belong to their namespace and are visible only from it and from files that import it, so a user `log` macro no longer rewrites `log(...)` calls inside `std`. Parse errors inside an expansion are reported at the call.
- An installed `djinnc` now finds `runtime/`, `std/` and the prebuilt runtime library (`lib/`) next to its own `bin/` directory, so `--runtime-dir`, `--std-dir` and `--runtime-lib` are no longer needed. Explicit flags, `DJINN_STD_DIR` and a `runtime/core` in the current directory still take precedence.

## [0.5.2] - 2026-11-14

### Fixed

- `djinnc --version` printed a hardcoded `0.1`; it now prints the release version, which the release workflow stamps from the tag (the VS Code extension version too).

## [0.5.1] - 2026-11-14

### Added
- Installers (`installer/install.sh`, `installer/install.ps1`) with optional VS Code extension, cron or scheduled-task auto update, and versioned installs; releases now ship `djinn-lsp` and `djinn-lang.vsix`.
- Windows setup wizard (`installer/windows/djinn.iss`, Inno Setup) with extension, auto update and PATH checkboxes and an uninstaller entry.
- VS Code extension: uses the installed toolchain, offers to install it, `Djinn: Install Toolchain` and `Djinn: Update Toolchain`.

- `djinnc --help` prints grouped sections with examples (`-h` and `help` too); `djinnc interactive` asks what to do (build, check, run, test, IR) and runs the matching command; a bad command line prints a short usage.

### Changed
- Language server: `name!()` macros and same-named functions no longer share references, and files matched by the workspace `.gitignore` (such as `.claude/worktrees`) are not indexed.
- Highlighting: generic arguments and `TKey`-style type parameters are typed, `name!()` macros are coloured, `this.field` is distinct from parameters, `operator` is a keyword.

## [0.5.0] - 2026-11-14

### Compiler

- Compile-time evaluation (`constexpr`/`consteval`) has a compile-time heap (`__djinn_alloc`, `realloc`, `free`, `memcpy`, `memset` marked by `[ConstAlloc]`, `[ConstRealloc]`, `[ConstFree]`, `[ConstMemCopy]`, `[ConstMemSet]`), pointers with bounds checks, structs with fields, constexpr constructors, methods, `disposable()` at scope exit and user-defined struct operators.
- `constexpr struct Name { }` makes every method, constructor and operator of the struct constexpr; the std collections use it, so `array<T>` and `map<K,V>` evaluate at compile time and match run time (issue #111).
- Evaluation limits with their own E3051 reasons (4 MiB heap, 4096 blocks, 16 MiB of struct cells, 1,000,000 steps, 2 s) and a call trace on failures. 128-bit integers are rejected explicitly.
- Struct constants keep constexpr constructor and operator bodies in `.djlib` interfaces.

- Runtime configuration: `--async-threads=N`, `[Runtime(threads = N)]` on `main` and `async-threads: N` in `djinn.proj` (in that order of precedence, default 0 = logical cores; the pool workers themselves start only when coroutines are scheduled onto them, see ASYNC_MODEL.md); at run time `DJINN_THREADS` and `threads=N` in `runtime.properties` override the compiled value.
- `sync` function modifier: `await` is rejected inside it (E3061). Postfix `task.sync` is a blocking wait, with warning E6005 inside async functions.
- A `sync main` in a program with no async function left after elision starts no runtime (no `__djinn_runtime_init`/shutdown).
- `private` is now enforced (E3062): a private function or method is callable within its own namespace, or from methods of the same type; from another namespace it is an error. `public` stays the default.
- Error E3063: a `public` function that blocks on a task or holds an async call without awaiting must declare `async` or `sync`.
- A `sync main` starts no runtime unless async work is reachable from it (spawn, `.sync`, a remaining coroutine); unreachable async functions no longer keep it.
- The runtime no longer starts idle worker threads (nothing schedules onto the pool yet); the thread setting is still resolved, `0` means the logical core count and is the new default.
- Runtime: `Task.delay` uses a timer and the event loop sleeps when nothing is runnable (no more busy yield loop).
- A function that uses `await` is async without writing `async` (not `sync` ones, where it stays E3061, and not `main`, which keeps its signature). Its callers now get a `task<T>` and must `await` it; the body stays in the `.djlib` interface so consumers see the task signature.

### Standard library

- New `bitfield<T>`: up to 1024 flags, no heap, constexpr compatible, with comparison operators, `hash`, set algebra and `next_set` iteration.

## [0.4.0] - 2026-11-13

### Standard library

- `map`: one allocation for keys, values and states, power-of-two mask instead of `%`, mixed `Hashable` hash, tombstones counted in the load factor, `hash()` independent of insertion order, `keys()`, `values()`, `clear()`. Sequential lookups no longer degrade to a quadratic scan.
- `array`: `pop`, `insert`, `remove_at`, `swap_remove`, `clear`, `index_of`, `contains`, `reverse`, `first`, `last`, `get[]`; `reserve` never shrinks; no `malloc(0)`; OOM-checked allocation; wrapping loop counters; `hash()` no longer overflows.
- New collections: `slice`, `Sorting` (`sort`, `binary_search`, `is_sorted`), `set`, `bag`, `stack`, `queue` (deque), `priority_queue` (4-ary heap), `ring_buffer`, `bitset`, `linked_list`.
- Memory: `arena`, `pool` and `allocator` (heap, arena or pool); `array` and `map` accept an allocator.
- Text: `string_builder`, `Text`, `Numbers`, `Chars` and `str`/`string` methods (`split`, `replace`, `repeat`, `toUpper`, `toLower`, `count`, `parseI64`, `parseU64`, `parseHex`, `parseF64`, UTF-8 helpers).
- Encoding and formats: `byte_buffer`, `Hex`, `Base64`, `Hash` (FNV-1a, xxHash64, SHA-256), streaming `csv_reader`/`csv_writer` and `toml_reader`.

### Tooling

- Conformance: `std_library.djinn` and new `std.djinn` cases for the collections, text, encoding and hashing modules.

## [0.3.0] - 2026-11-12

### Compiler

- Async: recursive cycles of async functions that never suspend and only tail-call each other (`return await g(...)`) compile to `musttail` calls and run in constant stack.
- Tiered JIT forward stubs use `musttail` for register-sized signatures and fall back to a plain tail hint otherwise, avoiding a backend abort on `sret` returns.
- Functions proven to terminate (no loop, recursion, suspension or hidden call) are marked `mustprogress`; `willreturn` is never implied.

### Tooling

- Conformance runner and tests: async tail-recursion, IR and `tests/djinnc/async_elision.sh` / `tiering.sh` coverage.

## [0.2.0] - 2026-11-12

### Language

- `char` type with Unicode literals, `\uXXXX`/`\UXXXXXXXX` escapes, UTF-8 interpolation and `str` overloads.
- Nullable values and pointers: `null`, `== null`, `??`, `??=`, `!.`, `?.` and implicit wrapping.
- Destructuring (`auto { a, b } = expr`), `for (a..b)` without a loop variable, `const` locals, `$"""` blocks, error switch arms catching several types.
- Ownership: `Trivial`/`Value`, `Disposable`, `Cloneable`, `owner<T>`, `shared<T>`, owned `string`, borrowed views; arguments move into the callee.
- Compile-time text: constexpr `str`/`string`, folded interpolation and formatters, stack text builder.
- Intrinsics: `alignof`, `sizeof(expr)`, `typeof(variable)`, `expect`, ABI, endianness, CPU features and platforms; function addresses and `System.hook`.
- `nint` overflow-mode suffixes, static methods on primitive types, qualified types, `Align` on functions.
- Async functions that never suspend compile as plain functions (warning E6004, `--no-async-elision`).

### Compiler

- Range analysis drops proven-safe overflow, division, shift and bounds checks; `--verify-ranges`.
- Faster `--run` startup, tiered JIT and LLVM/driver optimizations; fewer heap allocations in async, allocation and formatting.
- `--std` links a prebuilt `std.djlib`; array literals that do not escape live on the stack.
- Standardized runtime errors and bound-checked `str`/`string` indexers.
- The legacy C++ compiler (stage0) and its LSP were removed.

### Standard library

- `std::filesystem`: capability-based, async by default (`_sync` variants), native IOCP and io_uring.
- `std::math`: type-safe `Math`, constexpr libm folding, bit-based NaN/infinity.
- String and array QoL, `atomic<T>`.

### Tooling

- `djinn-lsp` suggestions, library discovery and `--std` checking of test files.
- CI takes the seed from the `v0.2.0-seed.1` release.

## [0.1.1] - 2026-11-08

- Windows x86_64 package (`djinn-<tag>-windows-x86_64.zip` with `LLVM-C.dll`) in the release workflow.
- Windows job in CI: bootstrap, fixpoint, samples and the full conformance suite.

## [0.1.0] - 2026-11-08

First release of the self-hosted `djinnc` compiler, built from the `stage0-final` seed. Linux x86_64 only.

### Compiler

- Seed-based bootstrap: seed, stage1, stage2, stage3 with a fixpoint check; the C++ compiler is no longer part of the build.
- Every semantic and codegen error has its own diagnostic code, with token length and arguments; `--diagnostics-format=json`, `--check` and typed attribute payloads.
- Diagnostics are reported once, report where they end (`Expected.at_range`) and resolve attribute constants in their namespace.
- `T*` is non-null and `T*?` is the nullable pointer; sources that hold `null` are declared nullable.
- Implicit conversions between values of the wrong kind are rejected, and undefined arithmetic is reported.
- Integer constants are masked to their width, and namespaces are shared across files.
- `djinn.proj` can list libraries and extra sources; overload names survive in declarations read from a library.
- `--run` (JIT) works with the prebuilt runtime on Windows and on Linux.
- `uwtable` is emitted so crashes can unwind.

### Runtime and standard library

- Runtime split into modules, with child processes (`Process.start`, `Process.wait_async`), `Task.delay` and `Json` (vendored yyjson 0.13.0 behind a small C wrapper).
- Every runtime panic ends with a stack trace; the crash handler prints the faulting address, module and access type.
- Signed division overflow and signed remainder by -1 are reported instead of trapping.
- 128-bit division and float conversion helpers in the runtime.

### Native test system

- Three projects: `libs/testing`, `djinnc/testing` and `tests/conformance`.
- `[Test]` methods are discovered through reflection with inline sources; `djinnc test` runs them, async tests included.
- Test data graph with typed bindings, `From`, validation, component workers and blocked results.
- Fluent test plan (`typeof(Struct.method)`), workflows, shared nodes, `--workflow`, `--graph dot/json`.
- `[Mutates]`, `Artifact`, `Skip`, `Resource`, `Teardown`, `Case`, junit output, seed, bench, per-node timeout, `--tag`, `--fail-fast` and `test --watch`.
- `TestPolicy` for per-test retry and timeout.
- The C++ tests are frozen; new tests are written in Djinn under `tests/conformance`.

### Tooling

- GitHub Actions CI on Ubuntu 24.04 with LLVM 21: bootstrap, conformance, link/crash/library conformance and the djinnc unit tests.
- Release workflow: pushing a `v*` tag bootstraps the compiler and publishes a `linux-x86_64` tarball with its SHA256.
- VS Code extension with Djinn syntax highlighting.

### Fixed on Linux

- The JIT could not load the runtime (`__ehdr_start` unresolved).
- Native stack traces were empty with `--lld` because `ld.lld` was called without `--eh-frame-hdr`.
- `Process.run` returned the raw `system()` wait status, so a child's exit code was lost.
- The conformance runner compares exit codes modulo 256 outside Windows.

[0.1.0]: https://github.com/IDjinn/djinn-lang-v3/releases/tag/v0.1.0

[0.1.1]: https://github.com/IDjinn/djinn-lang-v3/releases/tag/v0.1.1
