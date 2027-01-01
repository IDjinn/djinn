# djinn-lsp

Language server for `djinnc`, written in Djinn. Provides diagnostics (lexical lint plus `djinnc --check`), hover, definition, references, rename, completion, signature help, symbols, folding and semantic tokens.

Build (needs `clang` and `llvm-ar`, and a `djinnc` recent enough to compile `std`; JSON comes from `std::util::Json`, backed by the runtime's yyjson):

```bash
./build.sh <djinnc> [runtime dir]
```

Tests (need the same compiler in `DJINNC`):

```bash
DJINNC=<djinnc> python tests/smoke.py
```

Full documentation: `docs/content/docs/tooling/language-server.mdx`. The VS Code client lives in `tools/vscode-djinn`.

## Diagnostics

The compiler diagnostics come from `djinnc --check`. A project that has a web entry (a `*.web.djinn` file or an `index.html` next to `djinn.proj`, and `library-mode: false`) is checked twice, for the host and with `--target web`: an error that only the web build reports is shown with the suffix `(web build)`, and one that both report is shown once.

`src/ast/ast.djinn` builds a light syntax tree per file (declarations, bodies as nested blocks, locals, and lexical errors as nodes) from the tokens and the Scanner, once per edit. Rules in `src/diagnostics/rules/` walk it through a `DiagContext` and report findings; the `lint-disable` handling, the severity and the LSP output are not the rule's concern.

To add a diagnostic: create `src/diagnostics/rules/<name>.djinn` (copy `unclosed_bracket.djinn`: a struct with `static unsafe void check(DiagContext* context)`) and add its call to `Diagnostics.run` in `src/diagnostics/registry.djinn`.

A rule can offer a quick fix with its finding: `report` returns the finding, and `item.fix(title, from, to, text)` replaces the bytes `[from, to)` with `text` (an insertion has `from == to`). The editor shows it as a quickfix; see `unmatched_bracket.djinn` and `unterminated_literal.djinn`.

A code action on a finding with a fix also offers "Fix all <code> in this file", "in this folder" and "in the project" (`features/fix_all.djinn`). Folder and project cover the files the server has checked; fixes that overlap are left for another run, and the files it changes are left unsaved in the editor.

## Documentation comments

`///` (or `/** */`) comments above a declaration document it. Written with the [XML tags of C#](https://learn.microsoft.com/dotnet/csharp/language-reference/xmldoc/recommended-tags) they are rendered in sections; any other text is shown as it is.

```djinn
/// <summary>Scales a square by <paramref name="factor"/>.</summary>
/// <param name="shape">The square, see <see cref="Square.area"/>.</param>
/// <param name="factor">How many times.</param>
/// <returns>The new area, always &lt; 100.</returns>
i32 scale(Square shape, i32 factor) { ... }
```

- Tags: `summary`, `remarks`, `returns`, `value`, `param`, `typeparam`, `paramref`, `typeparamref`, `exception` (shown as **Errors**), `see`, `seealso`, `example`, `c`, `code`, `para`, `list` (`bullet`, `number`, `table`) with `listheader`/`item`/`term`/`description`, `b`, `i`, `br`, `a`, `inheritdoc`.
- `cref` takes `Name`, `Type.member`, `namespace::Name` and `List{T}` (or `List<T>`). Inside `<c>` and `<code>` the text is verbatim; elsewhere write `&lt;` for `<`.
- A member that implements an interface and has no comment, or has `<inheritdoc/>`, shows the documentation of the interface member.
- Editing: hover, completion (tags, attributes, `name`, `cref`, the whole comment on an empty `///` line), parameter documentation in signature help, definition/references/rename through `name` and `cref`, folding, and the code action **Add documentation comment**. The request `djinn/docTemplate` (`{textDocument, position}` just after a `///`) returns `{range, snippet}`, or null.
- Missing imports: an undeclared name that another namespace declares (`string_builder` without `import std::text;`) says which, with a quick fix that adds the `import`. The hint `E6037` (numbered constants) has a quick fix that declares the `enum`.
- Overflow warnings: `E6012` and `E6013` of the compiler have quick fixes that write the overflow suffix on a literal, on a cast or in a cast around the operand; the fix of `E6014` removes `Overflow` from the `throws` clause, and callers that `try` the function then need changing (the compiler builds them and the server applies them: `features/compiler_fix.djinn`).
- Findings: `doc-xml`, `doc-unknown-tag`, `doc-param`, `doc-typeparam`, `doc-missing-param` (only when some parameters are described) and `doc-cref`, most with a quick fix; `lint-disable:` in `djinn.editor` turns them off.
- `naming`: PascalCase for types, functions, methods, properties, public fields, constants and variants; camelCase for private fields, parameters and locals. A hint; `lint-disable: naming` turns it off.

The code lives in `src/docs/`. The compiler treats these comments as ordinary ones: it neither checks them nor writes a documentation file.

## The language itself

Go to definition, hover and completion also work on what no program declares: the numbers (`i32` goes to `struct i32 : IIntegral;` in `std/types`), and the intrinsics (`sizeof`, `float_bits`) and names of `type_trait`, whose documented declarations are in `runtime/declarations`. A type also shows the members it gets from its interfaces.

## For agents

The same diagnostics from the command line, with the least text (`DJINNC` or `djinn.compilerPath` finds the compiler; the project is found from the file):

```bash
djinn-lsp diagnostics src/big.djinn [--limit N]   # one line per problem, with a [fix] marker when there is a quick fix
djinn-lsp explain src/big.djinn 3                 # the line with carets, note, help, the suggestion and the edit to apply
```

`diagnostics` prints `#3 13:14 error E1000 Unterminated string literal [fix]`; `explain` is only paid for the problem about to be fixed. The numbers follow the file order and are stable while the file does not change. Exit code: 0 clean, 1 problems, 2 bad arguments or an unreadable file.

The plan to build the server on the compiler front end is in [FRONTEND_PLAN.md](FRONTEND_PLAN.md).
