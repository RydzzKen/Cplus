# Changelog

## [0.3] - 2026-12-07

### Added

- Built-in `shell` module for running commands and locating executables.
- `shell.exec(cmd)` to run commands with stdout/stderr sent directly to the caller.
- Built-in `net` module with IPv4 TCP socket operations.
- `json.stringify(value)` for serializing C+ values to JSON.
- `push(array, value)`, `keys(dictionary)`, and `chr(byte)` built-ins.
- External `harbor` HTTP server framework, including confined static directory mounts.
- Single-quoted strings and `\xNN` / `\uXXXX` escape sequences.
- Array iteration with `for item in array`, alongside `range(...)` loops.
- Octal byte escapes (`\ooo`) in string literals.
- Install multiple registry modules with `cplus install MODULE [MODULE...]`.

### Improved

- Lexer, parser, and runtime diagnostics are more informative.
- REPL support for quoted and multiline strings.
- Cyan color for the main REPL prompt.
- Documentation, examples, syntax highlighting, and regression tests.

## [0.2]

- Initial documented C+ release.
