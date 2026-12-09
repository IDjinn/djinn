# Examples

Each folder is a project (`djinn.proj`): build it with `djinnc examples/<name>`. The UI examples use the libraries
under [`libs/`](../libs), which have to be built first (the READMEs below show how).

| Example | What it shows | Platform |
|---|---|---|
| [bank-uow](bank-uow/README.md) | Invariants, contracts, units of work and atomic regions | any |
| [cli-tool](cli-tool/README.md) | A typed command line with `std::cli`: commands, options, enums, env, stdin | any |
| [ui-showcase](ui-showcase) | UI components rendered to HTML, with tests | any |
| [ui-native](ui-native) | Native window with forms, routing and theming | Windows |
| [showcase](showcase/README.md) | One front end as a native window and as a web page | Windows, web |
| [showcase-android](showcase-android) | The pages of `showcase` in an Android activity | Android |
| [ui-web](ui-web/README.md) | Server rendered pages with `[Client]` islands in JavaScript | native + web |
| [web-app](web-app/README.md) | The UI library compiled to JavaScript | web |
| [ui-bench](ui-bench/README.md) | Speed, memory and CPU of the UI pipeline | Windows |
| [android-hello](android-hello) | Smallest Android app | Android |
| [android-media](android-media), [desktop-media](desktop-media) | A picture gallery with the portable `Media` API | Android, Windows |
| [android-viewer](android-viewer) | Image viewer with zoom and swipes | Android |

Single files and notes:

| File | What it shows |
|---|---|
| [bank_transfer.djinn](bank_transfer.djinn) | `atomic` regions, `after_commit`, `throws` (`djinnc examples/bank_transfer.djinn --run`) |
| [bank_uow.djinn](bank_uow.djinn) | The same transfer as a `uow` declaration |
| [switch_expression_test.djinn](switch_expression_test.djinn) | `switch` as an expression over `optional<T>` (needs `--std`) |
| [contracts.md](contracts.md) | `require`, `ensure`, `invariant`, `atomic` |
| [error_handling.md](error_handling.md) | Errors as values: `throws`, `try`, `switch` |

`--run` needs the prebuilt runtime; with a build from source add `--runtime-lib <lib>`.
