## Grammar (EBNF)

Reference for the syntax accepted by `djinnc`. Semantics are described in the documentation site (`docs/content/docs`).
Keywords come from `djinnc/src/lexer/token_kind.djinn`; the parser is `djinnc/src/parser/`. Keep this file in sync when a
syntax change lands.

### Lexical

```ebnf
keyword              = "void" | "return" | "auto" | "extern" | "struct" | "namespace" | "import" | "mut" | "if" | "else"
                     | "for" | "while" | "do" | "switch" | "case" | "default" | "break" | "continue" | "interface"
                     | "public" | "private" | "static" | "this" | "enum" | "new" | "impl" | "where" | "async"
                     | "await" | "yield" | "spawn" | "in" | "true" | "false" | "operator" | "const" | "constexpr"
                     | "consteval" | "macro" | "is" | "null" | "throw" | "throws" | "try" | "require" | "ensure" | "unsafe" ;
(* contextual, not reserved: "var" (same as "auto"), "union", "attribute", "opaque", "transparent", "get", "set", "typeof", "sizeof", "delete", ... *)

punctuation          = "(" ")" "{" "}" "[" "]" ";" "," ":" "::" "." ".." "..=" "..." "#" "$" "@" "?" "?." "??" "??=" "!." "=>" "->" ;
operators            = "+" "-" "*" "/" "%" "++" "--" "==" "!=" "<" "<=" ">" ">=" "!" "&&" "||" "&" "|" "^" "~" "<<" ">>"
                     | "=" "+=" "-=" "*=" "/=" "%=" "&=" "|=" "^=" "<<=" ">>=" ;

INTEGER_LITERAL      = DIGIT_SEQ [ EXPONENT ] [ overflow_suffix ] ;     (* 42, 420_000, 800'000'000, 1e9, 123w, 123t, 123c, 123s *)
FLOAT_LITERAL        = DIGIT_SEQ "." DIGIT_SEQ [ EXPONENT ] ;           (* 3.14, 2.5e-3 *)
STRING_LITERAL       = '"' { any_char | string_escape } '"' | '"""' { any_char } '"""' ;
(* A "..." literal, interpolated or not, cannot have a line break between its quotes (E1005): write \n, or use """. *)
string_escape        = "\\" ( "n" | "t" | "r" | "0" | "\\" | '"' | "'" | "{" | "}" | "u" HEX4 | "U" HEX8 ) ;   (* same escapes as char literals; any other escape is an error; block strings are raw *)
CHAR_LITERAL         = "'" ( any_char | escape | "\u" HEX4 | "\U" HEX8 ) "'" ;   (* one Unicode scalar value, type char *)
INTERP_STRING        = { "$" } ( '"' | '"""' ) { text | brace_group } ( '"' | '"""' ) ;
brace_group          = "{" expression [ ":" format ] "}" ;
format               = [ "-" ] [ "0" ] [ width ] [ "." precision ] ;    (* {n:6} {n:-6} {n:06} {x:.2} {s:.3}; width <= 4096, precision <= 99 *)
IDENTIFIER           = LETTER { LETTER | DIGIT | "_" } ;
LIFETIME             = "'" IDENTIFIER ;                               (* 'a, 'static, '_ ; 'a' with a closing quote is a char *)
DIGIT_SEQ            = DIGIT { DIGIT | "_" | "'" } ;
EXPONENT             = ( "e" | "E" ) [ "+" | "-" ] DIGITS ;
```

`$"{x}"` interpolates; with `n` dollar signs, `n` braces delimit an interpolation and fewer braces are literal
(`$$"{x} is {{x}}"`); `{{` and `}}` are literal braces in the single-dollar form. A plain `"..."` never interpolates.

### Program Structure

```ebnf
program              = { top_level } ;
top_level            = import | extern_block | namespace | type_alias | enum | union | interface | struct | impl | function
                     | constexpr_decl | macro_decl | static_var | inspect_decl | attribute_decl ;

import               = "import" qualified_name ";" ;
qualified_name       = IDENTIFIER { "::" IDENTIFIER } ;
namespace            = "namespace" qualified_name ( ";" | "{" { top_level } "}" ) ;
type_alias           = "struct" IDENTIFIER ":" [ alias_kind ] type ( ";" | struct_body ) ;   (* struct size : u32; *)
alias_kind           = "opaque" | "transparent" ;   (* contextual: only between ':' and a type *)
```

`struct Name : base;` (or `: transparent base`) is another name for `base`. `struct Name : opaque base;` is a type of its
own with the representation of `base` (an integer, float, `bool` or non-nullable pointer, `E3097`): it converts to and
from the base only with a cast (`E3095`) and has only `==` and `!=` (`E3096`). With either word written, a body holds methods
and constants and is the same as `impl Name { ... }`: an opaque type owns them, a transparent alias adds them to its base. `opaque` or
`transparent` on a struct with interfaces or type parameters is `E3098`.

`import` makes a namespace visible inside the namespace declared in the same file (namespaces are flat: `std::types`
is one namespace). In a library, `import` goes after `namespace`.

### Static Variables and Constants

```ebnf
static_var           = [ "unsafe" ] "static" [ "mut" ] type IDENTIFIER "=" expression ";" ;
const_decl           = "const" type IDENTIFIER "=" expression ";" ;     (* also inside structs and functions; same as constexpr *)
```

Immutable by default; `mut` requires the `unsafe` prefix. `mut const` is an error.

### Extern Block

`constexpr`, `const` (the same) or `consteval` on an extern function say that the compiler can run it at compile time,
for now the `f64` functions of the C math library, `strlen` and `strcmp` (`extern "C" constexpr f64 sqrt(f64 x);`); a `consteval` one can only
be called there. They replace the `[Foldable]` attribute, which is obsolete (`W6033`).

```ebnf
extern_block         = [ "public" | "internal" ] "extern" [ STRING_LITERAL ] ( "{" { extern_function } "}" | extern_function ) ;
extern_function      = [ attributes ] [ "constexpr" | "const" | "consteval" ] type IDENTIFIER "(" [ param_list ] [ "," "..." ] ")" ";" ;
extern_binding       = "extern" ( "C" | "JS" ) "{" { [ attributes ] extern_struct } "}" ;
extern_struct        = "struct" IDENTIFIER [ generic_params ] "{" { [ attributes ] extern_method } "}" ;
extern_method        = [ "public" ] [ "static" ] type IDENTIFIER [ generic_params ] "(" [ param_list ] ")" ";" ;
```

`extern "C"` and `extern "JS"` can also declare structs, the interop bindings of a platform. The struct has no fields, constructors, properties or bodies: a value of it is an opaque handle, and it cannot be instantiated (`E3068`). The methods are provided by the platform: in `extern "JS"` each one needs a `[Js("template")]` (`$this`, `$0`..`$9`, `$*`) and exists only with `--target web`; in `extern "C"` each one needs `[Symbol("c_name")]` and links against that C symbol. Calling a binding on the wrong target is `E3069`; a method without its `[Js]` or `[Symbol]` is `E3070`. `abstract` is not needed (nor allowed) inside the block. Any other string (`extern "mod"`) is still a WebAssembly module and declares functions only.

A call to an `extern "C"` function follows the C calling convention of the target: structs are passed and returned as a C compiler would do it, and integers narrower than 32 bits (and `bool`) are extended as the target requires. `[Abi(...)]` on the declaration selects another convention (`Stdcall`, `Fastcall`, `SysV`, `Win64`). Structs are lowered this way on x86-64 (Windows and System V), AArch64 and WebAssembly, not on i386, 32-bit ARM or RISC-V, and not for the fixed parameters of a variadic function. A Djinn function that C calls (`[Abi]`, `[Export]`) takes scalars and pointers, not structs by value.

With `--strict-externs`, an extern is visible only in the file that declares it (without it, every extern is visible everywhere; externs of the core library are always visible). `public extern` makes it visible to every file that sees its namespace (core, `std` and shared libc declarations use it). `internal extern` makes it visible to every file of the same namespace only.

### Attributes

```ebnf
attributes           = { "[" attribute { "," attribute } "]" } ;
attribute            = IDENTIFIER [ "(" [ attr_arg { "," attr_arg } ] ")" ] ;
suppress             = "[" "Suppress" "(" WARNING_CODE { "," WARNING_CODE } [ "," "reason" ":" STRING_LITERAL ] ")" "]" ;   (* E6016 *)
assume_attribute     = "[" "Assume" "(" expression ")" "]" ;
optimization         = "[" ( "TailCall" | "AsyncElision" ) [ "(" ( "default" | "on" | "off" | "warn" ) ")" ] "]" ;   (* "on" when left out *)
attr_arg             = [ IDENTIFIER ( "=" | ":" ) ] ( INTEGER_LITERAL | FLOAT_LITERAL | STRING_LITERAL | "true" | "false" | qualified_name ) ;
attribute_decl       = "attribute" IDENTIFIER "(" targets ")" ( ";" | "{" { field } "}" ) ;
```

Valid on functions, parameters, fields, structs, enums, unions, interfaces and, for loop hints (`[Unroll]`, `[Unroll(n)]`,
`[NoUnroll]`, `[Vectorize]`, `[NoVectorize]`), the statement before a loop. `[Reflect]` drives reflection. An unknown
attribute name is an error. A named argument is written `name = value` or `name: value`; the fields of an
`attribute` declaration can have defaults (`i32 index = -1;`), used when a use leaves them out.
`[Obsolete("message", version: "0.16")]` and `[Experimental]` warn at each use of what they mark (`E6033`, `E6034`), and
`[MustUse]` at a call whose result is dropped (`E6035`). `[Suppress(...)]` goes before a declaration, a statement or an
expression and hides those warnings and hints there; before an expression that starts a larger one it covers all of it, and
before an operand only that operand. It takes no code of an error (`E8005`). `[Generated]` is reserved for the compiler
(`E8007`).
`[Assume(condition)]` goes on a parameter, a local variable or a function, where `result` is the returned value: the
condition is known from there on, as after `assume(condition)`. A debug build checks it (`R10013`), in a release build a
false one is undefined behavior, and an argument that is known to break it is an error (`E7020`).
`[TailCall(mode)]` asks for the recursion of a function to run in constant stack, and `[AsyncElision(mode)]` for an `async`
function to be compiled as a plain one. `on` makes it an error with the reason when that is not possible (`E8008`), `warn`
a warning (`E6036`), `off` forbids it and `default` is the same as no attribute. A guaranteed tail call is a whole
`return f(...)` (or `return await f(...)`) between functions with the same signature of numbers, `bool` and `char`, with
nothing left to clean up. `--no-async-elision` wins over `[AsyncElision]`. The web target has no guaranteed tail calls.
`[ReflectTypeArguments]` on a generic struct reflects the type arguments of each of its instances, and every type they
reach through fields, variant payloads and type arguments (`std::cli::commands<T>` reads `T` this way).
On a parameter of a function or a lambda, `[Reflect]` reflects the type of what each call passes, the same way. An
`object` argument tells its type only when it is an object literal or a local declared with a value of that type.

`[Platform(p, ...)]` keeps a declaration (a top-level declaration or a struct member) only when the target is one of the
platforms `windows`, `linux`, `macos`, `android`, `ios`, `web`, or a group: `desktop` (windows, linux, macos), `mobile`
(android, ios), `native` (everything but web); otherwise it is dropped while parsing. In a project, a file
`name.<platform>.djinn` (same words) replaces `name.djinn` on that platform: the exact platform wins over its group, the
group over `native`, and variants for other platforms are left out. `Platform.Android`, `.Ios`, `.Web`, `.Desktop` and
`.Mobile` join `Platform.Windows`, `.Linux` and `.MacOs` as compile-time constants.

### Enum and Union (tagged unions / ADT)

```ebnf
enum                 = "enum" IDENTIFIER [ enum_header ] "{" enum_variant { "," enum_variant } [ "," ] "}" ;
enum_header          = "(" type IDENTIFIER { "," type IDENTIFIER } ")" ;
enum_variant         = IDENTIFIER [ "=" expression | "(" expression { "," expression } ")" ] ;

union                = "union" IDENTIFIER [ generic_params ] [ where_clause ] "{" union_variant { "," union_variant } "}" ;
union_variant        = IDENTIFIER [ "(" [ type { "," type } ] ")" ] ;
```

`enum` variants carry no payload (an optional header gives each variant constant fields); `union` variants carry payloads.
Build a variant with `Type::Variant(args)`; the type arguments of a generic union can be inferred.

### Interface

```ebnf
interface            = [ attributes ] "interface" IDENTIFIER [ generic_params ] [ ":" type { "," type } ] "{" { interface_member } "}" ;
interface_member     = field_decl | const_decl | method_signature | operator_signature ;
method_signature     = [ modifiers ] type IDENTIFIER [ generic_params ] "(" [ param_list ] ")" ( ";" | "=>" expression ";" | block ) ;
operator_signature   = type "operator" operator_symbol "(" [ param_list ] ")" ";" ;
```

An interface can extend others (`interface IFloat<TSelf> : INumber<TSelf>`): a type that implements it implements them too.
Extending something that is not an interface, or the interface itself, is `E3007`. A method with a body is a default: a type
that does not write it gets it, compiled for that type. A constant (`const i32 SIDES = 4;`) works the same way, and its value
is computed for each type, so `const i32 DOUBLE = TSelf.SIDES * 2;` sees the `SIDES` of the type that implements it.

A type parameter with no argument stands for the type that implements the interface, by convention `TSelf`: `impl INumber for
Money;` is `impl INumber<Money> for Money;`. In a default method `(TSelf)this` is the value itself, for a number, an alias
and a struct alike; for an opaque type it stays opaque.

### Struct and Impl

```ebnf
struct               = [ attributes ] [ "constexpr" | "abstract" ] "struct" [ "mut" ] IDENTIFIER [ generic_params ] [ primary_ctor ] [ where_clause ] [ struct_base ] ( ";" | struct_body ) ;
refinement           = [ attributes ] "struct" IDENTIFIER ":" [ alias_kind ] type "where" expression ";" ;   (* see Refinement types *)
primary_ctor         = "(" [ param_list ] ")" ;   (* record form: each parameter becomes a field plus a constructor that assigns it *)
struct_base          = ":" [ "interface" ] type { "," type } ;
struct_body          = "{" { member } "}" ;
member               = field_decl | property | method | constructor | operator_decl | const_decl | invariant_clause ;

field_decl           = [ attributes ] [ modifiers ] [ "mut" ] type IDENTIFIER [ "=" expression ] ";" ;
property             = [ modifiers ] [ "constexpr" ] type IDENTIFIER ( "{" { getter | setter } "}" | "=>" expression ";" ) ;
getter               = "get" ( ";" | "=>" expression ";" | block ) ;
setter               = "set" ( ";" | "=>" expression ";" | block ) ;
method               = [ attributes ] [ modifiers ] [ "abstract" ] [ "async" | "sync" ] ( type | "this" ) IDENTIFIER [ generic_params ] "(" [ param_list ] ")"
                       [ where_clause ] [ throws_clause ] { contract_clause } ( ";" | "=>" expression ";" | block ) ;
constructor          = IDENTIFIER "(" [ param_list ] ")" block ;
operator_decl        = [ modifiers ] type "operator" operator_symbol "(" [ param_list ] ")" ( "=>" expression ";" | block ) ;
operator_symbol      = "+" | "-" | "*" | "/" | "%" | "==" | "<" | "~" | "!" | "&&" | "||" | "get[]" | "set[]" ;
modifiers            = { "public" | "private" | "static" | "unsafe" | "mut" } ;   (* "mut": methods only, see "Mut methods" *)

(* "this" as the return type: the method gives its receiver back, to chain calls. Every "return" is "return this;" and
   the body ends with one that is not written. Not for static or async methods, free functions, interfaces or an impl
   of several types (E2017). *)

impl                 = "impl" [ type { "," type } "for" ] type { "," type } ( ";" | "{" { member } "}" ) ;
number_decl          = "struct" number_type [ ":" type { "," type } ] ( ";" | "{" { member } "}" ) ;   (* struct i32 : IIntegral; *)
```

A field default (`str output = "build/";`) is a compile-time constant (`E3099` otherwise) of the field's type: any
expression the evaluator folds, including calls to `constexpr` functions, `constexpr` globals and `const` members, and struct
values (`Duration timeout = Duration.from_seconds(30);`, `Point origin = { .x = 0, .y = 0 };`). An optional field takes a
value, `null` or `optional<T>::Empty()` (`i32? retries = 3;`, `str? name = null;`). Struct initializers and array
literals (`i32[3] steps = [1, 2, 4];`) are accepted when every value in them is constant, text included; an `arr<T>`
literal (`arr<str> names = ["a", "b"];`) is built anew for each value that takes the default. The error
names the subexpression that is not constant. A struct
initializer that leaves the field out gets the default instead of zero, and so does an attribute use. Reflection marks
such a field with flag `2` and `TypeInfoExt.defaults` points to an instance holding every default. A field of a generic
struct cannot have one yet (`E3099`).

An initializer may name its type (`Size { .width = 3 }`); inside another initializer the fields may also be positional
(`{ .size = Size { 3, 4 } }`).

#### Object literals

Where an `object` is expected, `{ .name = value, ... }` with no type builds a struct declared by its shape (the one the
type `{ i32 name }` names), always reflected, and boxes it. Each field takes the type of its value; a nested `{ ... }`
is boxed again as an `object`, and an array of such literals is an `arr<object>`. `{ .type = t, .data = p }` with no literal
value still writes the two fields of `object` itself.

The values may come from `const` members, `constexpr` globals and `consteval` calls, but the literal itself is boxed
while the program runs: a `const` or `constexpr` object literal is an error.

```djinn
object json = { .user = { .name = "Ada", .tags = ["a"] }, .size = Size { 3, 4 } };
```

With the language feature `dynamic-access` (off unless named, in `language-features:` or `--lang-feature`), the value
is read back while the program runs:

- `(T)obj` and `(T)obj.a.b` check the type and panic (`R10015`) on a missing property or another type; `(str)` reads a
  `str` or a `string`. A type that has an owner (`string`, a `Disposable`) cannot be taken out.
- `try obj.a.b` (an `object`) and `try (T)obj.a.b` throw `InvalidAccessError` instead, so `?:` and `throws` apply.
- `obj#fields` lists the fields of the value, empty when it is not a reflected struct.

The fields of `object` itself (`type`, `data`) win over the value's, except under `try`.

`impl T { ... }` adds methods to a struct, enum or primitive; `impl Iface for T { ... }` also declares conformance, checked
at compile time. With nothing to add, `impl Iface for T;` needs no body. `struct i32 : IIntegral;` names a number of the
language (`i8` to `u128`, `f16` to `f128`, `nint`, without an overflow suffix) and is the same as `impl IIntegral for i32;`. A big struct is typically split across files with `impl` blocks. Inside instance methods a bare field or
property name means `this.name`. `operator` members are static.

### Function

```ebnf
function             = [ attributes ] [ "abstract" ] [ "unsafe" ] [ "async" | "sync" ] [ "constexpr" | "consteval" ] type IDENTIFIER [ generic_params ]
                       "(" [ param_list ] ")" [ where_clause ] [ throws_clause ] { contract_clause } ( block | "=>" expression ";" | ";" ) ;

A function with `;` instead of a body must be `abstract` (or a method of an `abstract` / `extern` struct): the platform provides it, through `[Js("template")]` on the web or `[Symbol("name")]` natively (`E3070` without either, `E3069` for a call on a target that has no provider).
param_list           = parameter { "," parameter } ;
parameter            = [ attributes ] type [ "..." ] IDENTIFIER [ "=" expression ] | "..." IDENTIFIER | "..." ;
```

`T... name` (last) collects extra arguments into `arr<T>`; `...name` alone means `object... name` (std); a bare `...` in an
extern is a C variadic. Calls accept named arguments after positional ones (`clamp(50, high: 10, low: 0)`). Functions,
methods, constructors and operators can be overloaded by parameter types.

`= expression` gives a parameter a default value for the calls that leave it out (`E2016`: only the last parameters, and
not in generic functions, constructors, operators, interface methods, variadics or `main`). The compiler makes one overload
per number of arguments a call may leave out, so a default is read in the scope of the declaration, may use the
parameters before it (`i64 length = strlen(message)`) and is computed at each call that needs it. It may call any
function, as in C++: what runs is the overload, so the declared function keeps its own effects and attributes such as
`[Pure]`. In a compile-time context the call can only be evaluated when the default is `constexpr`.

### Error handling (throw / throws / try)

```ebnf
throws_clause        = "throws" [ "(" type { "," type } ")" ] ;
throw_statement      = "throw" expression ";" ;
try_expression       = "try" expression [ "?:" expression ] ;   (* a call to a throwing function, or a std::types "result" *)
```

(* Errors are values, not exceptions: a throwing function returns a `{ tag, payload }` record by value.

- `throws(T...)` lists what a function may raise; bare `throws` converts every error to the core `Error`.
- `throw value;` sets the error state and returns.
- `try expr ?: fallback` yields the fallback on failure; a bare `try expr` propagates (inside a `throws` caller).
- The operand of `try` may also be a `result<T, E>` value of `std::types`: `Ok` yields the value, `Error` takes the
  fallback or is thrown (`E` must then be an error type the caller declares). Anything else is an error.
- `switch call() { Result v -> ..., ErrorType e -> ..., Error e -> ... }` matches the outcome of a throwing call.
- Runtime panics (bounds, null, overflow in `t` mode, ...) are `R<code>` errors from `runtime_errors.djinn`, reported with
  a source snippet and shadow-stack in debug builds and with message and `file:line` in release builds. *)

### Contracts (require / ensure / invariant)

```ebnf
contract_clause      = ( "require" | "ensure" ) "(" expression ")" ;
invariant_clause     = "invariant" "(" expression ")" ";" ;      (* contextual word, inside a struct body *)
old_expression       = "old" "(" expression ")" ;                 (* contextual, only inside ensure *)
```

`require` runs at function entry, `ensure` before every return: `result` is the returned value and `old(x)` the value `x`
had at entry (a trivially copyable value, `E7001`). An `invariant` is checked when every method and constructor that is
neither static nor private returns, and only the methods of its struct may write its fields or build it with an
initializer (`E7002`). A clause may only call functions without effects (`E7009`).

The contracts mode decides what a failed clause does: `check` (default) traps with `R10013`, `observe` reports and goes
on, `ignore` evaluates nothing (and never becomes an assumption). It is set with `--contracts=<mode>` or `contracts:` in
`djinn.proj`; a library keeps the mode it was built with, also for the bodies a consumer compiles from its interface.

```djinn
i32 clamp(i32 value, i32 lo, i32 hi)
    require(lo <= hi)
    ensure(result >= lo && result <= hi)
{
    return value < lo ? lo : (value > hi ? hi : value);
}
```

### Refinement types

```djinn
import std::types;

struct Positive : u32 where value > 0;

Positive checked(u32 raw) throws(ContractViolation) {
    return try (Positive)raw;
}

i32 main() {
    Positive one = 1;                           // a constant, checked while compiling
    Positive other = try (Positive)0u ?: one;   // result<Positive, ContractViolation>
    Positive trusted = (Positive!)other;        // the value; traps with R10013 if the predicate fails
    return (i32)(one + other + trusted);
}
```

`struct Name : base where predicate;` declares a type of its own with the representation of `base`, an integer or a float
(not `bool`, `char`, an enum, `bf16` or another refinement, `E3086`). The predicate is a `bool` expression over `value`,
of type `base`; it is compiled as a function of that file. The declaration has no body and no type parameters: a struct
with members states its conditions with `invariant`.

With `opaque` before the base (`struct Positive : opaque u32 where value > 0;`) it does not: it is read back with
`(u32)p` and has only `==` and `!=`. Otherwise a refinement converts to its base (and to what the base widens to)
implicitly, and its operators yield the base:
`Positive + Positive` is a `u32`. Methods of the base are available on it. The other direction needs a construction:

| Form | `check` (default) | `observe` | `ignore` |
|---|---|---|---|
| `(Name)x`, a `result<Name, ContractViolation>` | `Error` when it fails | reports, `Ok` | `Ok`, nothing evaluated |
| `(Name!)x`, a `Name` | traps with `R10013` | reports, goes on | nothing evaluated |
| a constant: `Name n = 5;`, `(Name!)5` | error `E3087` | warning `W6011` | warning `W6011` |

- The mode is that of the file that declares the type, so a library keeps the mode it was built with. The predicate is
  never turned into an optimizer assumption, and under `observe` or `ignore` nothing guarantees it holds.
- Only a constant converts without a cast; any other value is `E3088`. The operand of a construction must widen to the
  base (`E3091`): narrow it explicitly first. `!` is only valid on a cast to a refinement (`E3090`).
- `(Name)x` needs `std::types` visible where the type is declared (`E3089`). The web target has no `result` yet, so there
  only `(Name!)x` and constants are available.
- A refined value is not changed in place: `++`, `--` and atomic arithmetic are `E3093`, and a compound assignment is
  `E3088` because its operation yields the base. Assign a checked value.
- Storage that starts at zero (a local or field without a value, `{}`, `new Name()`) is `E3092` when the predicate
  rejects zero.
- A foreign function cannot return a refinement or write one through a pointer (`E3094`). Reading memory as or from a
  refinement through a pointer cast needs `unsafe`. Arrays do not convert into or from arrays, slices or pointers of a
  refinement: convert element by element. Raw memory typed by a generic parameter is not checked inside the instance.
- A union that holds a refinement is built from one of its payloads or variants, and no union converts implicitly into
  anything that holds one (`E3054`).
- A constant template parameter and a SIMD lane cannot be a refinement. As a type argument, `Positive` is an instance of
  its own, and `T a + b` returned as `T` is `E3088`.

### Effects and regions (atomic / cooperative)

```ebnf
atomic_stmt          = "atomic" [ "(" [ expression { "," expression } ] ")" ] block [ "after_commit" block ] ;
cooperative_stmt     = "cooperative" block ;
```

Effects (`writes`, `io`, `suspends`, `unknown`) are inferred for every function. `[Pure]` functions must have none
(`E7003`), `[Effects(...)]` declares them on an extern and is an audited ceiling on a function with a body (`E7004`).
An `atomic` region saves its operands (places: variables, fields, dereferences) and restores them when an error leaves
it; a value operand that owns memory is undone by move. The region cannot suspend (`E7005`), nothing may fail after its
first external effect (`E7006`), parts of a value operand that own memory cannot be replaced (`E7007`), and every write
must land in an operand or a local of the region (`E7008`). `after_commit` runs when the region completes without an
error and cannot leave it (`E7011`). `cooperative` only forbids suspension. `--obligations[=json]` lists every guarantee
with its provenance and the inferred effects.

### Attribute promises

An attribute is a promise to the optimizer, and a false one is undefined behavior. The compiler warns (`W8006`; an error,
`E8006`, with `--verify-attrs`) when it can show that one is false:

| Attribute | Reported when |
|---|---|
| `[Const]` | the function reads memory it was given (also a field through `this`) or a mutable global |
| `[NoRecurse]` | a cycle of direct calls leads back to the function |
| `[NoFree]` | it frees (or reallocates) memory that existed before the call |
| `[NoReturn]` | a `return`, a `throw` or the end of the body is reached on a path that cannot fail to continue |
| `[ReadOnly]` parameter | the memory behind it is written |
| `[WriteOnly]` parameter | the memory behind it is read |
| `[NonNull]` parameter | `null` is passed for it, or the function tests it against `null` (`==`, `!=`, `??`) |
| `[NonNull]` function | it returns `null` |
| `[Restrict]` parameter | the same pointer is passed for it and another pointer parameter of a callee that may write |

The writes, `io` and suspensions of `[Pure]` and `[Const]` stay errors without any flag (`E7003`). The check reports only
what it can show: an operation written in the function, or one that every call of a callee performs. No warning is not a
proof that the promise holds (aliases kept in locals, function values, interface calls and code of libraries are not
followed).

### Lint warnings and hints

Code that compiles and is probably not what was meant. They report on the program's own files (not the core library,
dependencies or code a macro produced) and never change what is generated. A hint is about how the code is written; its
JSON `severity` is `hint`. Each code links to the CodeQL C# query it follows; the rules here are adapted to Djinn.

| Code | Reports | Not reported |
|---|---|---|
| [`E6015`](https://codeql.github.com/codeql-query-help/csharp/cs-comparison-of-identical-expressions/) | `==`, `!=`, `<`, ... between an expression and itself | `x != x` on a float (the NaN test); calls and properties; a `[Volatile]` variable or field; a value of a type parameter |
| [`E6016`](https://codeql.github.com/codeql-query-help/csharp/cs-equality-on-floats/) | `==` or `!=` on floating point values | against `null`; a value of a type parameter |
| [`E6017`](https://codeql.github.com/codeql-query-help/csharp/cs-local-shadows-member/) | a local or parameter named like a field, constant or property of the method's struct | a method that also writes `this.name`; constructor parameters |
| [`E6018`](https://codeql.github.com/codeql-query-help/csharp/cs-dereferenced-value-is-always-null/) | a local pointer dereferenced where it is `null` on every path (`p == null && p!.x > 0`) | a pointer that may have been assigned, or whose address is taken |
| [`E6019`](https://codeql.github.com/codeql-query-help/csharp/cs-index-out-of-bounds/) | `i <= xs.length` (or `.count`) guarding `xs[i]` | when `i` is also compared another way, or changed before the access |
| [`E6020`](https://codeql.github.com/codeql-query-help/csharp/cs-non-short-circuit/) | `&` or <code>&#124;</code> between booleans whose right side reads a member or element, or calls | `a &= f()`; a right side that takes an address |
| [`E6021`](https://codeql.github.com/codeql-query-help/csharp/cs-loss-of-precision/) | an integer `/` or `*` cast to a float: `(f64)(a / b)` | constants with an exact result; `*` with an overflow suffix |
| [`E6022`](https://codeql.github.com/codeql-query-help/csharp/cs-complex-condition/) (hint) | a condition with more than three groups of `&&` and <code>&#124;&#124;</code> (a run of one counts once) | |
| [`E6023`](https://codeql.github.com/codeql-query-help/csharp/cs-string-concatenation-in-loop/) (hint) | a `string` that is appended to itself in a loop | a string declared inside that loop |
| `E6025` (hint) | `?.` on a pointer that a null check already decided is not null | the same pointer after a check that does not cover it |
| `E6026` (hint) | one integer, enum, `str` or `string` compared with constants in three or more branches: of an `if` / `else if` chain, or `if`s in a row that `return`, `continue` or `throw`; a branch may join comparisons with <code>&#124;&#124;</code>. `djinn-lsp` rewrites it as a `switch` | one or two branches; a chain with another kind of condition; a body with a `break` that the `switch` would take; a value that is not the same when read again |
| `E6028` (hint) | zero cast to a pointer, `(ptr)0`, where `null` is typed by the other side | an `auto` declaration, a call argument |
| `E6029` (hint) | a variable declared only to be returned by the next statement | a return that converts the value |
| `E6030` (hint) | three or more elements of an array or pointer written one by one right after it is declared | a value that reads the array; indexes that are not `0, 1, 2, ...` |
| `E6032` (hint) | three or more fields of a new or zeroed struct assigned one by one | from the first value that reads the variable on |
| `E6033` | a use of something `[Obsolete]` | a use inside what is marked |
| `E6034` | a use of something `[Experimental]` | a use inside what is marked |
| `E6035` | a call statement that drops the result of a `[MustUse]` function, or a `[MustUse]` struct | |
| `E6036` | an optimization asked for with `[TailCall(warn)]` or `[AsyncElision(warn)]` that is not possible, with the reason | |
| `E6038` (hint) | an integer of 256 or more written in decimal as an operand of `&`, `\|`, `^` or `~`: hexadecimal or binary shows its bits | other bases |
| `E6039` (hint) | the largest value of `i32`, `u32`, `i64` or `u64`, or the smallest of `i32`, written in decimal, where the type has the constant | other bases |
| `E6037` (hint) | three or more integer constants of a struct numbered `0, 1, 2...` in order, a last `COUNT` allowed. `djinn-lsp` declares the `enum`, moves the methods into an `impl` and gives the enum type to the parameters they compare with the constants | fewer than three; flags or other values; a struct with fields or generic parameters |

### Native errors (`[NativeError]`)

`[NativeError(detect = <condition on result>, capture = errno | last_error | return_code)]` on an `extern "C"` function
that declares `throws(E)` makes a failed call throw `E { .code = <captured> }` (`E7012` for a malformed attribute).

### Constexpr / Consteval

```ebnf
constexpr_decl       = ( "constexpr" | "consteval" ) ( type IDENTIFIER "=" expression ";" | function_rest ) ;
```

`constexpr`: evaluated at compile time when possible, runtime otherwise. `consteval`: must be evaluated at compile time.
The evaluator is a tree-walking interpreter over the type-checked AST (`semantic/const_eval/`); results are written back into
the AST as literals. A compile-time `if` keeps only the taken branch.

### Macros

```ebnf
macro_decl           = "macro" IDENTIFIER [ "!" ] "{" { macro_rule } "}" ;
macro_rule           = [ "local" ] "(" [ macro_param { "," macro_param } ] ")" "=>" ( "{" token_stream "}" | "void" ) ;
macro_param          = [ "local" ] ( fragment_type [ "..." ] IDENTIFIER | IDENTIFIER ) ;
fragment_type        = "expression" | "identifier" | "literal" | "type" | "block" | "statement" | "tokens" ;
macro_call           = [ qualified_name "::" ] IDENTIFIER ( "!" ( "(" tokens ")" | "[" tokens "]" | "{" tokens "}" ) | "(" tokens ")" ) ;
repetition           = "$for" "(" IDENTIFIER "in" IDENTIFIER [ "," TOKEN ] ")" "{" token_stream "}" ;   (* inside a body *)
```

(* Called as `name!(args)`, `name![args]` or `name!{args}`, or `name(args)` when declared without `!` (a macro declared
`macro name!` is separate from `macro name` and only called with the `!`). Expanded at parse time by token substitution
and re-parse: every macro of every file is collected before parsing, so declaration order does not matter. The call
site decides the shape: in an expression the body must be one expression; as a statement (followed by `;`, or any
`name!{...}`) it may be several statements, which join the enclosing block; at declaration level it produces
declarations. Arguments are matched fragment by fragment (an `expression` is parsed, so `f<A, B>(x)` is one argument);
a trailing comma is accepted. A variadic `expression... xs` takes the remaining comma-separated arguments and is
expanded with `$for(x in xs) { ... }` or `$for(x in xs, sep) { ... }`. An `expression` argument of several tokens is
parenthesized. Bare identifiers in a rule are literal token matchers. Hygiene: locals the template declares (`T name =`,
`T name;`, `T name in`) get fresh names. `local` evaluates the argument once through a temporary (`local` before `(`
applies to all expression parameters). Several rules per macro: the first whose fragments parse wins; ambiguous rules are
rejected; warning W6001 when a non-local expression parameter is used more than once. `=> void` expands to `0` (nothing
as a statement). Macros belong to their namespace: a call sees the macros of its namespace and of imported namespaces,
or names one with `ns::name!(...)`. A function with the name of a visible `name(...)` macro warns (W6006). A parse
error inside an expansion is reported at the call; expansion nests at most 64 levels.

```djinn
macro square { (local expression v) => { v * v } }
macro calc {
    (double, local expression v) => { v + v }
    (expression v) => { v }
}
i32 x = square(foo());   // foo() evaluated once
i32 c = calc(double, 5);
```
*)

#### Procedural macros

```ebnf
proc_macro_decl      = "proc" "macro" IDENTIFIER "=>" IDENTIFIER ";" ;       (* handler: TokenStream f(TokenStream input) *)
proc_attribute_decl  = "proc" "attribute" IDENTIFIER "=>" IDENTIFIER ";" ;   (* handler: TokenStream f(TokenStream args, TokenStream item) *)
```

A procedural macro is ordinary Djinn code in a library (built with `--std`, importing `std::meta`) that receives the
call's tokens and returns new ones. It is called like a declarative macro (`name!(...)`, `name![...]`, `name!{...}`); a
`proc attribute Name` is written `[Name]` or `[Name(args)]` before a declaration and replaces it with what it returns.
The program that imports the library runs the handler while parsing (the library object is loaded in a JIT inside the
compiler; the program itself does not use the JIT), so it needs `--runtime-lib` and the host target. Tokens carry the
span of the input token they came from (`Token.at(span)`); `Token.error(span, message)` reports an error there.

### Reflection and member queries

```ebnf
typeof_expr          = "typeof" "(" ( type | function_name | interface_name | expression ) ")" ;
member_query         = type_name "#" ( "fields" | "methods" | "properties" | "attributes" | "constructors" | "interfaces" ) ;
inspect_decl         = "$" "inspect" qualified_name "{" { "generate" "{" { member } "}" } "}" ;
```

`typeof(type)` gives `TypeInfo*`, `typeof(function)` gives `MethodInfo*`, `typeof(Interface)` a `TypeInfo*` that is also a
`TypeInfoExt`. `Type#fields` and friends are compile-time lists (`obj#fields` on an `object` under `dynamic-access` is
read at run time); `$inspect` appends generated members to its target.

For a type written in the program (or a type parameter of an instance) all of them, and the methods of `Reflection`, are
constant expressions, with or without `[Reflect]` and under `--reflect-none` too. What only exists at run time (a
`funcPtr`, the `payload` of an attribute, `defaults`) can be passed on but not read at compile time (`E3051`). `[Reflect]`
is for a type that is only known at run time. A `for` goes through any table of a reflection struct, whose `.length` is
the count field next to it.

`info is Struct`, `Enum`, `Union` or `Interface`, with `info` a `TypeInfo*`, is a `bool`; the four names are special only
there, and any other is `E3036`. `info is Struct s` also declares `s`: a `TypeInfoExt*`, or an `EnumInfo*` for `Enum` and
`Union`. It is false when the members are not described, which only happens at run time.

### Generics

```ebnf
generic_params       = "<" ( lifetime_param | generic_param ) { "," ( lifetime_param | generic_param ) } ">" ;   (* lifetimes first *)
lifetime_param       = LIFETIME [ ":" LIFETIME ] ;                     (* "'a : 'b": 'a lives at least as long as 'b *)
generic_param        = [ type ] IDENTIFIER [ "=" generic_arg ] ;       (* "i32 N": a constant parameter; "T = i32": a default *)
generic_args         = "<" ( LIFETIME | generic_arg ) { "," ( LIFETIME | generic_arg ) } ">" ;
generic_arg          = type | constant_arg ;
constant_arg         = INTEGER_LITERAL | "-" INTEGER_LITERAL | CHAR_LITERAL | "true" | "false" | "(" expression ")"
                     | "(" type ")" constant_arg ;                     (* "(config)false" *)
where_clause         = "where" constraint { ";" "where" constraint } ;
constraint           = IDENTIFIER ":" bound { "," bound } | LIFETIME ":" LIFETIME ;
bound                = type | "new" "(" [ type { "," type } ] ")" ;
```

Generic structs, unions, interfaces, functions and methods are monomorphized on demand; type arguments are inferred from
the arguments or the expected type when omitted: from `T`, `T*`, `Box<T>`, `T?` (given a `T` or a `T?`) and `T[N]`
(the element and the length). `null` infers nothing. A parameter name appears once (`E3003`), and a call gives at most
one explicit argument per parameter (`E3004`). `impl Box<T> { ... }` names its own parameters: distinct names, not types
(`E3006`; there is no impl for one set of arguments). A `where` bound names an interface (`E3007`). A member cannot be
`void` (`E3048`) or hold its own type by value (`E4003`), in a generic instance too.

A parameter with a default can be left out: `Box` is `Box<i32>` for `struct Box<T = i32>`. A call infers it first and
uses the default for what the arguments do not say. A default can name the parameters before it (`<T, U = T>`), and a
parameter after it needs a default too, unless a call infers it. A parameter of an interface has no default (`E3082`).

A type parameter is built by value with `T(args)` (the constructor of the type argument, found when the generic is
instantiated; `new T(args)` still gives `T*`), and a generic struct infers its type arguments from its constructor:
`Box(h)` is `Box<Hello>` (`E3030` when the arguments do not fix every parameter; `Box<Hello>(h)` stays valid).
`where T : new(i32, str)` says the type argument has a constructor with those parameter types (`new()`: a default one);
a type argument without it is `E3005` at the use site. A parameter with `new(...)` constraints can only be built, by
`T(...)` or `new T(...)`, with an argument count one of them lists, also inside the generic body (`E3005`).
`T { .field = value }` builds a type parameter field by field, and `default(T)` is its zero value (any type, not only
a struct; a safe `T*` is refused outside `unsafe`).

An operator can be generic: `operator +<T>(Span left, T right) -> Span where T : INumber`. It is instantiated for the
operand types of each use, after the operators written for exactly those types.

The body of a generic is also checked where it is declared, instantiated or not. A member missing from a type that does
not depend on the parameters is an error there (`E3017`, `E3027`). On a parameter with `where` bounds, a member that
neither the bounds nor any type implementing all of them has is `E3074`. A type implements a bound when it declares the
interface or has a member of every name the interface requires. A parameter without bounds has no members: any field,
property or method of it is `E3074`. A type argument that does not satisfy a bound is `E3005` where it is chosen (the call
or the type written), and the bodies of that instance are not checked.

A parameter is a template parameter as in C++: an untyped one (`struct S<T, N>`) takes a type or a constant, a typed one
(`struct S<T, i32 N>`) only a constant of that type (integer, bool, char or enum; `E3080` for a type, `E3078` when the value
does not fit). A constant argument is a literal, a parenthesized constant expression (`S<i32, (N * 2)>`,
`S<i32, (cells(N))>` with a `constexpr` function), a `constexpr` global or a struct constant / enum variant
(`S<Color::Red>`). In a call to a generic function `a < b` may be a comparison, so a plain constant name goes after a
type argument (`count<i32, LANES>()`) or in parentheses (`shade<(LANES)>()`). Inside the instance the parameter is that
constant: it folds like a literal, sizes inline arrays and can be passed on (`S<T, (N + 1)>`); using it as a type is
`E3079`. Integer constants of untyped parameters are compared by value, so `S<4>` is one instance however the 4 was
written. `Name<args>.member(...)` calls a static member of an instance.

`type_trait(T, integer)` and `same_type(A, B)` are bool constants answered while checking (traits: integer, signed,
unsigned, float, number, bool, char, void, pointer, void_pointer, raw_pointer, nullable, scalar, struct, enum, union,
array, function, copyable, disposable, opaque, refined; `E3083` for another name); `std::types` wraps them as
`is_integer<T>()`, `is_opaque<T>()`, `is_same<A, B>()` and so on. With `if constexpr` only the taken branch is checked, so
generic code can have one branch per kind of type. A template that instantiates itself without end stops at 256
levels (`E3084`).

### Lifetimes

A `T*`, a `str`, an `arr<T>` and a `slice<T>` borrow: they point at memory something else owns. With the `lifetimes`
feature (on from language 0.15) the compiler follows each borrow through variables, fields, casts, branches, loops and
calls, and refuses one that outlives what it points at (`E5006`). Older sources get warning `E6024` for the same cases.
Nothing is moved to the heap to make a borrow valid, and `ptr<T>` and `void*` are not followed.

```djinn
str<'a> longest<'a>(str<'a> x, str<'a> y) { return x.length > y.length ? x : y; }   // borrows from both
str<'a> pick<'a>(str<'a> text, str key) { return text; }                            // never from 'key'
i32*'a first<'a>(i32*'a p, i32* q) { return p; }

struct Token<'a> { str<'a> text; }
struct Lexer<'a> { str<'a> source; }
Token<'s> next<'s>(Lexer<'s>* lexer) { return { .text = lexer.source }; }           // from the text, not the lexer
```

The syntax is Rust's, with the lifetime after the `*` (`&'a T` is `T*'a`). A view takes one lifetime, a struct the ones it
declares, always before its types (`slice<'a, T>`). They are erased: they change no layout, overload or symbol.

- **Left out**, the lifetime of a result is the one of `this` in an instance method, or of the only parameter that
  borrows; with none it is `'static`. With several, a safe function must say which (`E5011`) and an `unsafe` one is
  read: the compiler looks at what its body returns. `'_` writes a lifetime that is left out.
- A struct with a `T*` or a `str` field needs no lifetime: everything in it is followed as one borrow. Naming them tells
  the parts apart.
- `E5012`: the body returns a borrow of another lifetime than the signature says. `where 'a : 'b` (or `<'a : 'b, 'b>`)
  lets an `'a` go where a `'b` is expected. `E5013`: a lifetime that is not declared, or the wrong number of them.
- A local that owns memory and is moved or assigned ends the borrows of it: using one of them afterwards is `E5003`.
- A `Disposable` struct that keeps a field of a type with lifetimes (`array<T>` and its `allocator<'a>`) borrows what
  that field borrows, so it cannot outlive the arena or pool its memory comes from. A function that returns one is read
  to know which argument it borrows.
- A `Disposable` struct with a `T*` or a view field and no lifetime borrows what an initializer, a constructor or an
  assignment put there: it cannot be returned while it points at a local (`E5006`). A constructor that only reads its
  argument lends nothing.
- Locals are disposed in reverse order, so a holder whose `disposable()` may read a borrow is declared after what it
  borrows from (`E5006`): the pool first, then the value that releases into it.
- A value stored in a container (`list.push(s)`) is borrowed by the container, and a pointer or a view field of a
  `Disposable` struct lasts as long as the struct (`list.as_slice()`).

### Mut methods

`public mut void push(T value)` is a method that changes `this`, as `&mut self` in Rust. `mut` always parses; the rules
below come with the feature `mutable-this` (on from language 0.16, `language-features: ['mutable-this']` before) in a file
that also has `lifetimes`. The file that calls decides, not the one that declares the method.

```djinn
unsafe i32 main() {
    mut array<i32> list = array<i32>();
    list.push(1);
    slice<i32> view = list.as_slice();
    list.push(2);        // may move the elements
    return view[0u];     // E5003
}
```

- `E5014`: a `mut` method is called on, a field is assigned in, or a `mut T*` parameter is given a variable that is not
  `mut`, a parameter that is not `mut T*`, or `this` in a method that is not `mut`. Constructors and `disposable()` may
  change `this`. A static method cannot be `mut`.
- In `unsafe` code a method may assign its own fields, and a function what a pointer points at, without `mut`; calling a
  `mut` method needs it there too.
- A change ends the borrows of the memory the value owns: `list.as_slice()`, `region.alloc(…)`, a container that takes its
  memory from the arena. Using one afterwards is `E5003`. Changing `this.a` leaves the borrows of `this.b`.
- An allocation is not a change: `arena.alloc` and `pool.acquire` are not `mut`. `arena.reset()` and `reset_to(mark)` are,
  and `reset_to` ends every pointer from the arena, also those older than the mark.
- An `interface` method may be `mut`. An implementation cannot be `mut` when the interface method is not.
- In `unsafe` code the same rules hold. A pointer that is known to live longer is taken out of them with a cast through
  `void*`: `(i8*)(void*)text.data`.

### Exclusive pointers

The feature `exclusive-pointers` (on from language 0.16, `language-features: ['exclusive-pointers']` before; needs
`lifetimes` and `mutable-this`) applies to a local `T*` what `&mut T` and `&T` do in Rust:

```djinn
i32 main() {
    mut owner<Point> point = owner<Point>({ .x = 1, .y = 2 });
    mut Point* first = point.get();
    Point* second = point.get();
    first.x = 5;
    return second.x;     // E5003: 'first' changed what 'second' points at
}
```

- `E5014`: a write through a pointer that is not `mut T*`, a `mut` method called on it, or the pointer given to a `mut T*`
  parameter.
- A write ends the other pointers to the same value, and those made from the one that writes. The one it was made from can be
  used again, and then ends it. Pointers that only read can share, and pointers to different fields are apart.
- A call cannot get a `mut T*` and another pointer to the same value.
- `unsafe` code is exempt. A pointer that was read from a field or an element, or that a function returned without lending
  an argument, is not followed, and neither is a write to the variable itself (`value.x = 5`).

### Types

```ebnf
(* "task" without type arguments is "task<void>". *)
type                 = [ "mut" ] base_type { "*" [ LIFETIME ] | "?" | "[" [ array_size ] "]" } ;
array_size           = constant_arg | qualified_name ;    (* T[N]: an inline array; T[] is arr<T> *)
base_type            = primitive_type | anonymous_struct | qualified_name [ generic_args ] | "void" | "auto" | "var" | "ptr" [ "<" type ">" ] | fn_type ;
anonymous_struct     = "{" type IDENTIFIER { "," type IDENTIFIER } [ "," ] "}" ;  (* a struct declared in place; equal field lists are the same type *)
fn_type              = "fn" "(" [ type { "," type } ] ")" [ "->" type ] ;    (* "fn" is a type only before "(" *)

primitive_type       = integer_type | float_type | brain_float_type | native_type | "bool" | "char" | "str" | "string" | "isize" | "usize" ;
integer_type         = ( "i" | "u" ) DIGITS { integer_suffix } ;    (* i8..i128, u8..u128, i32w, u32n, i32nt, ... *)
float_type           = "f" DIGITS ;                                  (* f16, f32, f64 *)
brain_float_type     = "bf16" ;                                       (* x86, ARM, AArch64 and RISC-V only; E3071 elsewhere *)
native_type          = "nint" [ overflow_suffix ] ;
integer_suffix       = "n" | overflow_suffix ;
overflow_suffix      = "w" | "t" | "c" | "s" ;
```

- `T*` is a safe pointer, `ptr` / `ptr<T>` are raw pointers. Dereferencing a raw pointer, indexing any pointer, pointer
  arithmetic on any pointer (`p + i`, `p - i`, `++`, `--`, `+=`, `-=`) and int-to-pointer casts need `unsafe` (`E3052`);
  comparing pointers does not. So does making a `T*` or `T*?`, which safe code may read, out of `void*`, a raw pointer or
  a pointer to another element type (integers of the same width excepted), by a cast or implicitly; the arguments of
  `extern` functions are exempt from the implicit rule. Turning a byte pointer into text (implicitly, by a cast or in an
  interpolation) needs `unsafe` too, and the `data` of `arr<T>`, `str` and `string` is a raw pointer. A `T*` does not start as null in safe code, and
  the fields of `str`, `string`, `arr`, the std collections, `owner<T>`, `shared<T>` and an `[UnsafeFields]` struct are changed or filled in only by
  their own methods or in `unsafe`. `T?` is `optional<T>` (`T*?` uses the pointer niche), `T[]` is `arr<T>`, `i8[n]` is a stack array (any primitive or struct type: `Point[n]` gives a `Point*`).
- `[Dereferenceable(n)]` / `[DereferenceableOrNull(n)]` (the first `n` bytes behind a `T*` or `ptr` can be read; the
  second also admits null), `[NoUndef]` and `[NoFree]` go on parameters, and on a function for its result (`NoFree` on a
  function keeps its own meaning). Nothing checks them and nothing infers them from `T*`: a false promise is undefined
  behaviour, even when safe code makes the call. `n` is a literal; add `[Align(a)]` so that loads can be moved.
- A method of a struct must be called on a whole, aligned object: the optimizer assumes `this` is never null and all of it
  can be read, so calling a method through a null or too short pointer made in `unsafe` code is undefined behavior, even
  when the method reads no field. `async` methods carry no such assumption.
- `arr<T>` and `slice<T>` (`std::collections`) are views: a pointer and a length over memory of the stack or of the heap,
  which they never free. Each converts to the other, and a `T[N]` that stays in memory (a variable, a field, an element)
  converts to both without a copy; one returned by a call has to be kept in a variable first (`E3054`). An array literal
  lives on the stack when its variable does not leave the function, and on the heap otherwise.
- `T[N]` in a declaration (field, local, parameter, template argument) is an inline array: N elements held in the value
  itself, copied with it, sized by a positive constant (`E3081` otherwise). Indexing is bounds checked: at compile time
  for a constant index (`E3057`), at run time otherwise (R10010); writing an element needs a `mut` holder. It is built
  with `{}` (zeros) or an array literal of exactly N elements, `.length` is not needed (N is known), and its elements must
  be trivially copyable (`E3081` for `string[4]`). It is copied as a whole, so one type holds at most 4096 values in
  inline arrays (`E3081`); larger buffers belong in `arr<T>` or `array<T>`. Neither an inline array nor a struct casts to a
  pointer or a number (`E3073`): take the address of an element (`&a[0]`) or of the value (`&s`).
- Overflow suffix: `w` wrapped, `t` trapped (panic), `c` checked (throws `Overflow`), `s` saturating. Without one
  the project decides (`overflow:` in `djinn.proj`, `--overflow=wrap|checked`): by default it **wraps**; with `checked` it is
  checked, throwing `Overflow` where the function lists it in `throws` and panicking otherwise. The setting covers `+`,
  `-`, `*`, unary `-`, `++`, `--` and narrowing integer casts of the files it applies to: the core library and the std
  are always checked, and a library keeps the setting it was built with, its generics included. Whatever the setting,
  a constant that overflows is a compile error, and division by zero, the minimum divided by `-1`, out of range shifts,
  float to integer and integer to `bool` casts stay checked. On the web target 64-bit arithmetic without a suffix is
  checked either way (it cannot wrap).
  The compiler warns (`E6012`) about arithmetic that wraps in a function whose `throws` lists `Overflow`, and with
  `--warn-overflow` (`E6013`) about checked arithmetic and casts that can panic, unless the range analysis proves them safe.
  It also warns (`E6014`) about a `throws` that lists `Overflow` where nothing in the function throws it.
  On a cast the suffix picks the conversion: `(i16w)x` truncates like C, `(i16s)x` clamps to the range of `i16`, and a plain
  `(i16)x` follows the setting: it truncates, or panics when the value does not fit (R10005).
  `n` marks a non-zero type (`i32n` cannot hold 0), combinable in either order (`i32nw`).
  A suffixed type argument is part of a generic instance: `Box<i32s>` and `Box<i32>` are different types (`E3054`
  between them), and the members of `Box<i32s>` saturate. The mode is that of declarations written as the parameter
  itself (`T value`); an element read through `[]` or `*` takes none.
- `fn(A, B) -> R` is a closure type (no `->` means `void`, at most 8 parameters): a `{ code, environment }` value that
  moves, never copies, and frees its environment when disposed. A function name converts to it without allocating.
- A union with payloads (`optional<T>`, `result<T, E>`) and an inline array convert implicitly only to their own type
  (`E3054`); `T?` also takes a `T`, and a literal there is typed as `T`.
- `isize` / `usize` are always 32 bits; `nint` has the target pointer width. `char` is a 32-bit Unicode scalar value.
  `str` is a trivial view `{ data, length }`, `string` an owned heap text.

### Statements

```ebnf
block                = "{" { statement } "}" ;
statement            = [ attributes ] ( return_stmt | if_stmt | for_stmt | while_stmt | do_while_stmt | switch_stmt | break_stmt
                     | continue_stmt | throw_statement | yield_stmt | spawn_stmt | unsafe_block | atomic_stmt | cooperative_stmt | block | local_decl | destructure
                     | delete_stmt | asm_stmt | expression_stmt ) ;

return_stmt          = "return" [ expression ] ";" ;
break_stmt           = "break" ";" ;
continue_stmt        = "continue" ";" ;
yield_stmt           = "yield" [ expression ] ";" ;                   (* bare yield suspends a coroutine; in a switch-arm block it yields the arm value *)
spawn_stmt           = "spawn" expression ";" ;
unsafe_block         = "unsafe" block ;
local_decl           = [ "mut" ] [ "const" ] type IDENTIFIER [ "=" expression ] ";" ;
destructure          = "auto" "{" IDENTIFIER { "," IDENTIFIER } "}" "=" expression ";" ;

if_stmt              = "if" "(" expression ")" block [ "else" ( if_stmt | block ) ] ;
for_stmt             = "for" "(" ( for_classic | for_each | for_range ) ")" block ;
for_classic          = [ statement_expr ] ";" [ expression ] ";" [ expression ] ;
for_each             = type IDENTIFIER "in" expression ;                (* over an arr<T> / slice / collection *)
for_range            = [ type IDENTIFIER "in" ] range_expr ;
range_expr           = ( "[" | "(" ) expression ".." expression ( "]" | ")" ) | expression ( ".." | "..=" ) expression ;
while_stmt           = "while" "(" expression ")" block ;
do_while_stmt        = "do" block "while" "(" expression ")" ";" ;

switch_stmt          = "switch" "(" expression ")" "{" { switch_case } "}" ;
switch_case          = ( "case" expression | "default" ) ":" { statement } ;
expression_stmt      = expression ";" ;
delete_stmt          = "delete" expression ";" ;                      (* contextual: before a name, "this" or "*" *)
asm_stmt             = "asm" [ "volatile" ] "(" STRING { STRING } [ ":" [ asm_operands ] [ ":" [ asm_operands ] [ ":" [ STRING { "," STRING } ] ] ] ] ")" ";" ;
asm_operands         = asm_operand { "," asm_operand } ;              (* first list: outputs, second: inputs, third: clobbers *)
asm_operand          = [ "[" IDENTIFIER "]" ] STRING "(" expression ")" ;
```

`delete p;` is the pair of `new`: it disposes the value (`disposable()`, its fields) and frees the memory with the function
that matches the alignment of the type (`[Align(64)]` structs have another one). It is a feature, `delete-statement`: on
from language 0.16, `language-features: ['delete-statement']` before. Without it `delete x;` declares `x` of a type called
`delete`. `delete(x)` is always a call, and a function or method may be called `delete`.

- The operand is a pointer to a struct (`E3041`); null is ignored. It must come from `new`: memory of `__djinn_alloc`, an
  arena or a pool goes back where it came from.
- It needs `unsafe` (`E3052`): other copies of the pointer are not followed.
- A local pointer cannot be used on the paths after it (`E5001`) until it is assigned again.
- `--target web` has neither `new` nor `delete` (`E4008`); `--target wasm` has both.

With the feature `owned-new` (on from language 0.16, `language-features: ['owned-new']` before) `new T()` is an
`owner<T>` of `std::memory`, which disposes and frees the value at the end of its scope; `.get()` lends the pointer. It
needs the std. `owner<T>.into_raw(value)` gives the pointer up, and `delete` then frees it. Without the feature `new` is a
`T*` that nothing frees.

A local pointer given to an `extern` function with `[FreeFn]` or `[ConstFree]` (`__djinn_free`) cannot be used on the paths
after the call either (`E5001`), in any language version. Copies of it are not followed.

`asm("template" : outputs : inputs : clobbers);` is the extended `asm` of GCC and Clang, in `unsafe` code (`E3052`) and with
the syntax of the assembler of the target (AT&T on x86). `asm` is a word only before `("` and `volatile (`.

- `%0`, `%[name]` and `%b0` are operands, `%%` a percent sign; `{att|intel}` picks the first on x86.
- An output is a place (a `mut` variable, a field, an element) with a constraint that starts with `=` or `+`. Operands are
  integers of 8 to 64 bits, floats and pointers; `"m"` takes any type. `"0"` puts an input where output 0 goes, with its type.
- Without outputs, or with `volatile`, the optimizer keeps it. Tell it about memory with the clobber `"memory"`.
- A wrong instruction is reported by the assembler, without the line of the program. `asm goto`, `asm` outside functions and
  the web target are not supported.

Range bounds: the start is inclusive unless the bracket is `(`; the end is inclusive with `..=` or `]`, exclusive with `..`
or `)`. `for (0..5) { }` repeats without a variable. The `switch` statement has no fallthrough, except that a `case`/`default` label with no statements shares the body of the arm after it (`case 1: case 2: body`); `break` leaves it. `[AllowFallthrough]` before the `switch` makes every arm run on into the next one until a `break`. Its value is an integer, a payload-less enum, a `str` or a `string`; text labels have the same type as the value and are tested in order with `operator ==`.

### Expressions

Lowest to highest precedence:

```ebnf
expression           = assignment ;
assignment           = conditional [ assign_op assignment ] ;
conditional          = coalesce [ "?" assignment ":" assignment ] ;
assign_op            = "=" | "+=" | "-=" | "*=" | "/=" | "%=" | "&=" | "|=" | "^=" | "<<=" | ">>=" | "??=" ;
coalesce             = or_expr [ "??" coalesce ] ;
or_expr              = and_expr { "||" and_expr } ;
and_expr             = bit_or { "&&" bit_or } ;
bit_or               = bit_xor { "|" bit_xor } ;
bit_xor              = bit_and { "^" bit_and } ;
bit_and              = equality { "&" equality } ;
equality             = comparison { ( "==" | "!=" ) comparison } [ "is" is_target ] ;
is_target            = type [ IDENTIFIER ] | qualified_name "::" IDENTIFIER { IDENTIFIER } ;
comparison           = shift { ( "<" | "<=" | ">" | ">=" ) shift } ;
shift                = term { ( "<<" | ">>" ) term } ;
term                 = factor { ( "+" | "-" ) factor } ;
factor               = unary { ( "*" | "/" | "%" ) unary } ;
unary                = ( "!" | "-" | "~" | "*" | "&" | "++" | "--" ) unary | cast | await_expr | try_expression | postfix ;
cast                 = "(" type [ "!" ] ")" unary ;                  (* "!": the checked value of a refinement type *)
await_expr           = "await" unary ;
blocking_wait        = postfix "." "sync" ;   (* not followed by "(" or "<"; same node as await_expr, blocking *)
postfix              = primary { "." IDENTIFIER [ generic_args ] | "?." IDENTIFIER | "!." IDENTIFIER | "?[" expression "]" | "!" | "[" expression "]"   (* primary may be Name<args> before "." *)
                     | "(" [ arg_list ] ")" | "++" | "--" | value_switch } ;

primary              = INTEGER_LITERAL | FLOAT_LITERAL | STRING_LITERAL | INTERP_STRING | CHAR_LITERAL | "true" | "false" | "null"
                     | IDENTIFIER | "this" | "(" expression ")" | array_literal | brace_initializer | new_expression
                     | type_expression | switch_expression | intrinsic_call | local_decl_expr | lambda ;

array_literal        = "[" [ expression { "," expression } ] "]" ;   (* every element converts to the element type;
                                                                         without one from context, numbers take the
                                                                         widest of the same kind and signedness, and
                                                                         unrelated types make an "arr<object>" *)
brace_initializer    = [ type ] "{" [ init_element { "," init_element } ] "}" ;
init_element         = [ "." IDENTIFIER "=" ] expression ;
new_expression       = "new" type [ "(" [ arg_list ] ")" | brace_initializer ] ;
type_expression      = IDENTIFIER [ generic_args ] "::" IDENTIFIER [ "(" [ arg_list ] ")" ] ;
nameof_expr          = "nameof" "(" ( expression | type ) ")" ;   (* the last name written, a str constant; nothing is evaluated *)
intrinsic_call       = ( "sizeof" | "alignof" | "typeof" | "likely" | "unlikely" | "expect" | "prefetch" | "bounds_check" | "compiler_barrier" | "value_barrier" ) "(" arg_list ")"
                     | "type_trait" "(" type "," IDENTIFIER ")" | "same_type" "(" type "," type ")" ;
arg_list             = argument { "," argument } ;
(* compiler_barrier(pointer): unsafe only; no instruction, but the optimizer must assume memory changed (an empty inline
   asm with a memory clobber), so wiping a secret before a free is not removed. value_barrier(x): x (an integer of 8 to 64
   bits or a pointer) as a value the optimizer cannot see through, for branch-free selects. Both are no-ops on the web
   target. *)
lambda               = "(" [ lambda_param { "," lambda_param } ] ")" "=>" ( expression | block ) ;
lambda_param         = [ "mut" ] [ type ] IDENTIFIER ;
argument             = [ IDENTIFIER ":" ] expression ;
```

- `p?.m` yields a nullable pointer (null when `p` is null) when `m` is a pointer, and a `bool` that is false when `p` is
  null (`if (p?.ready)`); any other member has no value to stand for null (`E3041`). `p?[i]` is the same for an index
  (written together: `c ? [1] : x` is a conditional). `p!.m` and `p!` unwrap and stop the program when `p` is null (error
  on a value that is not nullable); `a ?? b` falls back when `a` is null; `a ??= b` assigns when null. `p!` is written
  before `)`, `]`, `}`, `;`, `,`, `:`, `?`, `??`, `==`, `!=`, `&&`, `||`, `[` or `?.`.
- A local or parameter `T*?` whose address is never taken is a `T*` where a null check decided it: in the branch of
  `if (p != null)` / `p == null`, after an `if` whose other branch always leaves (`return`, `throw`, `break`,
  `continue`), in the right side of `&&` / `||` and in the arms of `?:`, in the body of a loop that tests it, after
  `p!`, after `p?.m` is true, and after it is assigned a `T*`. An assignment to it, or to it anywhere in a loop or
  `switch`, makes it unknown again. A field or an element is never followed: copy it into a local.
- `a ?: b` (written together) is `a ?? b`. The right side of either may be `return`, `break`, `continue` or `throw` when
  the whole is the value of a declaration or the right side of an assignment: `N* n = p ?: return false;`. It is the
  same as `auto t = p; if (t == null) { return false; } N* n = t!;`, so `n` is a `T*`. Anywhere else it is `E3041`.
- A member of a `T*?` that no null check covers (`p.m`, `p.f()`) is `E3053`: check it, or write `p?.m`, `p!.m` or `p ?? q`.
  With the feature `non-null-pointers` (language 0.16) `(T*)0` is `E3053` too, even in `unsafe`: a `T*` is never null, and
  `(T*)raw` from a `ptr`, `ptr<T>`, `void*` or integer tests it (`R10014` when null); `(T*?)raw` keeps the null.
- `&function` is the address of a plain, non-generic function as `ptr`. `[Abi(C)]` on a function (also `Stdcall`,
  `Fastcall`, `SysV`, `Win64`) makes it safe to hand that pointer to C code (a window procedure, a `qsort` comparator):
  the function keeps the named calling convention and stays in the binary, and its signature may only use integers,
  floats, `bool`, `char`, pointers and `void` (E3067); not async, generic, throwing, variadic or an instance method.
- `(a, b) => a + b` and `(i32 v) => { ... }` are lambdas. Untyped parameters take their types from the expected `fn`
  type; the return type comes from it or from the body. Locals used inside are captured: copied when trivial, moved when
  they are values (the variable is then moved), and read-only inside the lambda (E3064). A captured value cannot be moved
  out of the lambda (E3065), and an untyped parameter with no expected type is E3066. `await` inside a lambda is not
  supported yet. A value of a `fn` type is called like a function: `f(x)`, `this.on_click(id)`.
- `expr is T` / `expr is T name` tests a boxed `object` and optionally binds the unboxed value; `expr is Enum::Variant a b`
  tests a union value and binds the payload.
- A function is async when its return type is written `task<T>` and its body awaits (or it is `main`), or when it says `async`. An async function must return `task<T>` (`task<void>` for no value, `E3075`); inside it `return` takes a `T`, and the error type of the task comes from `throws(E)` (`E3077`). A `task<T>` function with no `await` and no `async` returns a task it got from elsewhere. A generic function counts as awaiting only when its written return type is `task`.
- `await task` is allowed only in async functions: it suspends the caller. Elsewhere it is `E3076`, and inside a `sync` function `E3061` (constructors, properties and operators cannot await).
- `sync` is a contextual modifier (a method may still be called `sync`). `task.sync` blocks the calling thread until the task completes (C# `GetAwaiter().GetResult()`) and warns (E6005) inside async functions. `spawn task;` schedules a task.
- A `public` function that blocks on or holds async work must declare `sync` or return `task<T>` (`E3063`).

#### Switch expression

```ebnf
switch_expression    = "switch" expression "{" { switch_arm [ "," ] } "}" ;
switch_arm           = ( IDENTIFIER | "_" ) [ IDENTIFIER { IDENTIFIER } ] "->" arm_body ;
arm_body             = expression | block ;
```

(* Matches union variants (an optional binding per payload field; `_` catches the rest; every variant must be covered
or `_` present; all arms yield the same type) and the outcome of throwing calls (`Result v` / `_ v` for success, `Error e`
or an error type name for failures, tried in source order, otherwise the error propagates). An arm block produces its value
with `yield expr;`; `return` is not allowed in an arm block. *)

#### Value switch (C# style) and conditional expression

```ebnf
value_switch         = "switch" "{" { value_arm [ "," ] } "}" ;
value_arm            = ( pattern | "_" ) [ "when" expression ] "=>" expression ;
pattern              = pattern_test { "or" pattern_test } ;
pattern_test         = [ "<" | "<=" | ">" | ">=" ] shift ;
```

(* `subject switch { 1 => a, 2 or 3 => b, > 100 => c, _ when cond => d, _ => e }` compares the subject (evaluated once)
with each pattern in source order (`==` unless a relation is written; integers, enums, `str`, `string` through `operator ==`)
and yields the first matching arm. A `_` arm without `when` is required. The arms are an ordinary chain of conditional
expressions: they yield the same type. `condition ? a : b` evaluates one branch; the branches have the same type (numbers
widen, a nullable pointer accepts a safe pointer, `null` and number literals take the other branch's type). *)

`f16` is an IEEE half and `bf16` a brain float (8 exponent bits, 7 mantissa bits). Both widen to `f32`/`f64` implicitly and convert to each other only with a cast. `bf16` exists only on x86, ARM, AArch64 and RISC-V targets; elsewhere (web, wasm, other architectures) it is `E3071`.

An anonymous struct type, `{ i32 result, f64 something } doMath(i32 a, i64 b) { return { .result = 1, .something = 0.5 }; }`, is turned by the parser into a struct named after its fields (`__anon_<hash>`): the same field types, names and order are the same type, and `auto { result, something } = doMath(1, 2);` destructures it. Its fields are immutable and it has no methods.
