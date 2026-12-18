# std::filesystem

Capability-based filesystem API. Every fallible call returns `result<T, FsError>`; `FsError` catalogues the POSIX and
Windows failures (`error.djinn`). Operations that return nothing use `result<bool, FsError>` with `Ok(true)`.

| Type | Role |
|---|---|
| `Path` | Validated path text (borrowed `str`). `Path.parse` rejects empty and `..` components, NUL/control characters, `\ : < > " \| ? *`, Windows device names (`CON`, `COM1`...) and components ending in `.` or space. |
| `PathBuf` | Owned `Path`: the text is copied (NUL-terminated) and freed with the value. `join`, `as_file()`, `as_dir()`, `==`, and `unsafe c_str()` for C. |
| `FilePath`, `DirPath` | Validated views that say what the path names; `Directory` has overloads for them (`open_file(FilePath, ...)`, `create_dir(DirPath)`, ...), so a directory path cannot be passed where a file is meant. `==` compares them. |
| `Directory` | Capability. All relative operations resolve from its handle; the only way to get the first one is `Directory.open_root`, the single entry of ambient authority. Closed on scope exit. |
| `File` | An already-open regular file (FIFOs, devices and directories are refused). Reads, writes, `seek`, `truncate`, `sync` and `metadata` use the handle, never a path. Closed on scope exit. |
| `OpenOptions` | `read`, `read_write`, `create`, `create_new`, `append`, `following_symlinks()`, `with_mode()`. |
| `Metadata`, `FileKind`, `DirEntries`, `DirEntry` | Results of `metadata`, `entries`. |

## Guarantees

- **No path traversal.** `..` cannot be parsed, relative operations reject absolute paths (`AbsolutePath`), and the
  runtime re-validates every path it receives.
- **No TOCTOU.** There is no `exists()`; use `open_*` and handle `NotFound`. Paths are walked one component at a time
  with `openat`/`NtCreateFile` relative to the parent handle, never as a whole string.
- **Links are refused by default.** A symlink (or Windows junction) at any component fails with `SymlinkRefused`.
  The `*_following` variants and `OpenOptions.following_symlinks()` opt in; then the walk may leave the directory,
  because the link target decides where it ends up.
- **Atomic replace.** `Directory.write_atomic` writes a temporary file beside the target, syncs it and renames it over
  the target. `rename(..., replace: false)` fails with `AlreadyExists` instead of overwriting.
- **`create_new`** is `O_EXCL` / `FILE_CREATE`: it never opens an existing file.

## Leaving the checks

`unsafe Directory.open_unchecked(text, follow_links)` (and `_sync`) opens a directory from text that `Path.parse` would
refuse (`..`, anything the parser rejects). Nothing is validated and the text goes to the operating system as it is,
so it is for text the program wrote itself, never for input. Paths resolved from the returned `Directory` are checked
again as usual.

A path that comes from a URL goes through `Url.decode_path` (`std::net`): it decodes once and then validates, so
`%2e%2e`, `%2f..%2f` and `%00` are refused as what they decode to.

## Async by default

Every operation that touches the disk is `async`. `read` and `write` go to the kernel's asynchronous I/O (IOCP on
Windows, io_uring on Linux), and a completion thread puts the waiting coroutine back on the ready queue when the
transfer finishes. The other operations (open, stat, mkdir, rename, remove, listing, sync) have no asynchronous form in
the OS, so they run on a small worker pool (`__djinn_fs_submit`, 4 threads, started on first use) that wakes the
coroutine the same way. Kernels without io_uring, and macOS, run reads and writes on the pool too. The scheduler never
blocks on the filesystem.

```djinn
result<File, FsError> file = await dir.open_file(path, OpenOptions.read());
```

The blocking versions keep the same name with a `_sync` suffix (`open_file_sync`, `read_to_string_sync`,
`sync_sync`...) and run on the calling thread; use them outside coroutines. `Path`, `OpenOptions`, `Metadata` and
`DirEntries.next` do no I/O and are plain functions.

A request keeps raw pointers (`Path` text, read/write buffers) until it finishes: keep them alive across the `await`.

## Low level

`std::filesystem::native` holds the `extern "C"` bindings to `runtime/fs_safe.c` and `Native`, thin `unsafe` wrappers over
raw `i64` handles. Nothing there validates paths or owns handles. (The namespace is not called `unsafe` because
`unsafe` is a keyword.)

## Limits

- `Path` borrows its text; keep the `str` alive. `PathBuf` is the owned type.
- Directory listings are read in full by `entries()`.
- Only `read` and `write` are natively asynchronous; the rest share a worker pool of fixed size.
- `Directory.open_root` follows links in the leading part of an absolute path (`/tmp` on macOS); only the final
  component is checked.
- The POSIX half of `runtime/fs_safe.c` (`openat`, `fstatat`, `renameat`...) was written and tested on Windows only; its first
  real run is the Linux CI job.
