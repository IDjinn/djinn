# cli-tool

A command line program written with `std::cli`: the commands are structs, the program is a union of them, and
`main(std::cli::commands<T>)` receives the command line already parsed and checked.

```powershell
djinnc examples/cli-tool
examples/cli-tool/build/tool --help
examples/cli-tool/build/tool build out -O full -j 8 -vv --release -- -lm
examples/cli-tool/build/tool count src/main.djinn
```

| Field or attribute | What it does |
|---|---|
| `optional<i32> target` with `env: "TOOL_TARGET"` | an option that may be absent, read from the environment when not given |
| `optional<OptimizationLevel>` | an enum value: `-O full`, `--optimization=basic`; a typo gets a suggestion |
| `str outputPath` with `index: 0, prompt: true` | a required positional argument, asked for on a terminal when missing |
| `str cacheDir = "build/"` | an option with a default (`--cache-dir`), shown by `--help` |
| `count: true` | `-v`, `-vv`, `-vvv` |
| `[Range(min: 1, max: 64)]` | the accepted range of `--jobs` |
| `[Exclusive(group: "mode")]` | `--release` and `--debug` cannot be used together |
| `rest: true` on an `array<str>` | the remaining values and everything after `--` |
| `input source` with `stdin: true` | a file path, `-`, or the standard input when it is piped |

Things to try:

- `tool biuld`: `unknown command 'biuld'; did you mean 'build'?` and exit code 2.
- `tool build out -j 99`: out of range.
- `tool build out --release --debug`: a deprecation warning and a conflict.
- `NO_COLOR=1 tool --help`, or `tool --help | more`: the same help without colors.
