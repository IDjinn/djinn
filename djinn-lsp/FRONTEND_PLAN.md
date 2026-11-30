# Plan: djinn-lsp on the compiler front end

Today `djinn-lsp` reads Djinn with its own lexer and scanner (`src/analysis/`), and takes real errors from a
`djinnc --check` child process. The two disagree whenever the language changes, and every new construct is written
twice. This plan moves the server to the compiler's lexer and parser, one independent step at a time.

## Decision

Compile `djinnc/src/{lexer,parser,ast,support}` into the server, through the `sources:` list of
`djinn-lsp/djinn.proj` (which already takes eleven files of `support/` this way). Type checking stays in the
`djinnc --check` child process: the checker depends on code generation and LLVM.

The alternative, a `djinnc` mode that prints a symbol index for the server to read, keeps the server safe from a
parser crash and independent of the compiler's internals. It costs a second format to maintain, serialization on every
change, and positions that lag behind the unsaved buffer. Linking is preferred, with one condition: a crash in the
front end takes the server down, so broken-input testing must be part of the test suite before any feature depends on
it (phase 2).

## What was measured

The four folders, plus `semantic/types/overflow_mode.djinn`, compile and link on their own with the installed compiler
when three structs are replaced by stubs. Nothing else of the compiler is pulled in.

| Outside dependency | Used for | In the server |
| --- | --- | --- |
| `Target` (`codegen/target/`, uses LLVM) | pointer width, `[Platform]` words | small struct with the host values |
| `Library` (`driver/library.djinn`) | recording function bodies of a library | no-op |
| `ProcMacros` (`driver/proc_macros.djinn`) | running procedural macros | not run; the call must leave an opaque node |
| `OverflowMode` (`semantic/types/`) | literal suffixes | self-contained, move to `ast/` |

Lexing, collecting type names and macros, and parsing, on one machine:

| Input | Files | Tokens | `-O0` | `-O2` |
| --- | --- | --- | --- | --- |
| this server, `std` and the core | 141 | 203k | 65 ms | 19 ms |
| `djinnc` and the core | 234 | 404k | 130 ms | 37 ms |

`djinn-lsp/build.sh` builds without optimization, so it should pass `-O2` once the front end is inside. At these
numbers a whole re-parse per debounced change is affordable and no incremental parser is planned.

Type names that both sides define in `namespace djinnc`: `Ast`, `Diagnostics`, `Lexer`. The server's three are renamed.

## What stands in the way

1. **One file cannot be parsed alone.** The parser needs the type names of every file of the project to read
   `Name value` (`Parser.collect_type_names`), and the macros of every file. A file parsed on its own reports false
   syntax errors.
2. **Process-wide state.** 33 `unsafe static mut` variables: the AST arrays (`ast/node/ast.djinn`, 16), the token
   list, the source list, macros, attributes, `uow` and invariant lists, primitive types, atoms, the memory arena, the
   diagnostics settings and the log. A second parse in the same process sees the first one's data.
3. **The process is allowed to die.** `Node.create` calls `exit(1)` past the capacity set by `Ast.init`.
4. **Diagnostics go to stderr** through the logger. The server needs them as values.
5. **Comments are dropped** (`Lexer.skip_trivia`). Hover, folding, highlighting and documentation comments need them.
6. **Nodes have no end.** `Node` keeps one token index; outline, folding, selection and "which symbol is at this
   position" need the range.

## Phases

Costs are estimates of changed lines, counted before the work, except for phase 1.

### Phase 1: syntax error recovery (done)

Under `--check` only, a syntax error skips the broken statement, member or declaration and parsing goes on, in every
file (`parser/parser_recovery.djinn`, about 170 lines). A build still stops at the first error. The editor gets this
today, through the child process, with no change in the server.

Known limits: lexer errors and errors in macro declarations still stop at once; a broken enum is skipped whole; a file
reports at most 25 errors; after a syntax error nothing is type-checked.

Checked with `tests/djinnc/recovery.sh` and with randomly broken copies of the repository sources. Those found four
parser crashes that the released compiler has too; they are fixed, and 3,000 broken copies then ran without a crash or
a hang. With one broken token in a file that parses, 96% to 98% of the files report exactly one error.

### Phase 2: a front end that can run twice (about 400 to 600 lines in `djinnc`)

- A `FrontendContext` that owns the global state of item 2, with `activate()` swapping it in. This keeps the parser's
  code unchanged; passing a context through 6,400 lines of parser is not worth it while the server is single threaded.
  The server already does this for memory (`Unit.set_text` swaps `process_arena`).
- `Node.create` grows or marks the parse as failed instead of exiting.
- A diagnostics sink: a list the caller reads, with the printing kept as the default.
- The three seams of the table above become explicit (`OverflowMode` moves, the other two are resolved by which files
  the project compiles).
- Tests: parse the same sources twice in one process and compare; run the broken-input generator against the library
  entry point and add it to `tests/djinnc/`.

Needs fixpoint and the full conformance suite. No release is needed: the server compiles these sources itself, and
they compile with the current release.

### Phase 3: comments and ranges (about 200 to 300 lines in `djinnc`)

- With a flag, the lexer records comments as a side list of offsets and kind. Off in a normal build.
- With a flag, a side array `end token` per node, filled where the parser finishes declarations, members, statements
  and expressions. Deriving ends from children does not work: closing braces and parentheses belong to no child.
  4 bytes per node, nothing in a normal build.
- Nodes made by macro expansion point at synthetic tokens; `TokenList.located` and `site_of` give the written position
  and the server must use them everywhere.

### Phase 4: replace the scanner (the large one, about 1,000 to 1,500 lines in `djinn-lsp`)

Features read `Sym` lists and the token arrays of `Unit`; that is the seam.

1. Rename the server's `Ast`, `Diagnostics` and `Lexer`; add the front end to `sources:`.
2. A per-workspace cache of type names and macros, rebuilt when a file's declarations change.
3. A second builder of `Sym` from the compiler tree. Run both over every `.djinn` file of the repository and compare
   names, kinds and ranges until the differences are all explained.
4. Switch one feature group at a time: outline and folding; then navigation, hover and completion; then the
   documentation features (`src/docs/doc_decl.djinn` and `doc_block.djinn` are the only parts of them that read the
   scanner's structure).
5. Delete `analysis/scanner.djinn` (about 840 lines) when no feature reads it. The server's lexer can stay for
   highlighting, or go with phase 3.

Keep the scanner as the fallback for a file the compiler parser cannot make sense of (lexer or macro errors) until
phase 1's limits are gone.

## Open questions

- **Procedural macros.** The server will not execute them. Code that only exists after expansion is invisible to it,
  as today.
- **Libraries.** The compiler reads `.djlib` interfaces through `driver/library.djinn`, which is outside the front
  end. The server indexes library sources today and can keep doing so.
- **Platform files and `[Platform]`.** The server must choose a target per project (host by default) and pick the
  same files `djinnc` would.
- **Long-running memory.** Atoms are never freed. Expected to be small, but not measured over a long session.
