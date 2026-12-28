# Changelog

## [2.1.1] - 2026-12-28

### Added

- Module manifest v4 stores optional `requires_cplus` and `dependencies` metadata from the registry; older v1/v2/v3 manifests remain readable. `cplus update` also refreshes these metadata fields when a module's version/commit has not changed.
- `cplus show` now displays `Requires-Cplus` and `Dependencies` from the local manifest (offline), alongside the existing module metadata.

### Changed

- `cplus install` now auto-installs missing registry dependencies recursively (dependency-first) and validates their version constraints before installing; dependency cycles are reported and rejected. Already-installed dependencies with a mismatched version are not auto-upgraded and instead fail with a suggestion to run `cplus update DEP`. Use `cplus install --no-deps MODULE` to disable automatic dependency installation. Missing dependencies are still rejected by `cplus update`.

## [2.1.0] - 2026-12-25

### Added

- Top-level `export` declarations for C+ modules: `export fn`, `export async fn`, `export let`, and `export class`. Modules that declare at least one export expose only exported names through `mod.name` and `from "mod" use name`; non-exported names remain private while modules without any `export` keep the legacy all-public behavior. Export metadata is preserved in `.cpc` bytecode.
- Classes and object-oriented programming: `class Nama [extends Parent] { ... }` top-level declarations with explicit `self`, single inheritance, `super.member`, bound/unbound methods, synchronous `__init__` constructor, dynamic instance fields, contextual keywords `class`/`extends`/`super`/`static`, and prototype hooks `__getattr__`, `__setattr__`, `raw_setattr`, `__len__`, `__getindex__`/`__setindex__`, plus `with` support via `__enter__`/`__exit__`. Methods may be `async` and work through direct calls, bound/unbound access, `super`, `spawn`, and `await`.
- Static members and class attributes: `static fn` and `static async fn` declare class methods callable from the class or instance without an implicit `self`; `static nama = expr` declares shared class attributes; `Kelas.nama = nilai` adds or updates a class attribute on that class without mutating its parent.
- Field declarations and default attributes: `nama = expr` in a class body declares a default instance field, deep-cloned per instance so mutable defaults (arrays, dictionaries, tuples, sets) are never shared accidentally; inherited defaults apply from parent to child with child declarations taking precedence. Declaring an instance method or shared class attribute with the same name removes it from the inherited default field set.
- Properties and attribute hooks: `property(getter [, setter])` creates a descriptor stored on the class; `obj.nama` calls the getter with `self`, and `obj.nama = nilai` calls the setter with `(self, nilai)` or raises a clear error for read-only properties. `__setattr__` receives the assignment before property setters, while `raw_setattr(obj, nama, nilai)` writes an instance field directly.
- `isinstance(nilai, Kelas)` checks instances including subclasses, `classof(x)` returns the class of an instance or the class itself for a class value (otherwise `nil`), and `type()` reports `"property"` for descriptors.
- Protocol and operator hooks: `__str__` (used by `print`, `str`, interpolation, string concatenation, and nested collection printing), `__eq__`/`__ne__`/`__hash__`, arithmetic `__add__`/`__sub__`/`__mul__`/`__truediv__`/`__mod__` with reverse `__r...__` variants, comparisons `__lt__`/`__le__`/`__gt__`/`__ge__`, `__iter__` for `for`/iteration helpers, and truthiness from `__len__`. Structural equality and membership for tuples and sets invoke instance hooks on nested elements. Instances are hashable only when they define `__hash__` returning a number; class, bound method, and property values remain unhashable.
- Class, instance, bound method, and property values are first-class runtime values with `type()`/print identity semantics and are rejected by JSON, CSV, and multiprocessing marshalling with clear type-name errors. Bound methods are accepted as `threading` targets/timers and `argparse` help formatters.
- `.cpc` bytecode format version 4 adds class construction (including static members, class attributes, and field defaults) and `super.member` opcodes; class/instance/bound method/property values remain non-serializable runtime-only values.
- `process.spawn(argv)` starts persistent external programs without a shell, with binary stdin/stdout/stderr pipelines: `read`, `read_err`, `write(handle, data)`, `wait`, `kill`, `close`, `pid`, and `last_error` with timeout/non-blocking support. Handles are owned per PID, are discarded safely after `fork`, and live children are terminated, reaped, and cleaned up at exit without zombies.
- `from "modul" use ...` now supports multiple symbols in one statement, including per-symbol aliases (for example `from "modul" use a, b as bb`).
- Registry metadata can declare optional `requires_cplus` and `dependencies` version constraints; `cplus install` and `cplus update` reject modules when the interpreter version or an installed registry dependency does not satisfy them.
- External `cptorch` registry package provides functional, handle-based tensor/model operations through a loopback worker started with the generic `process`/`net` primitives; core builds still require no Python/PyTorch dependencies and tests use stdlib mock/fault workers.
- External `beautifulsoup` registry package: lightweight HTML parser with DOM-style queries (`parse`, `find`, `find_all`, `select`, `select_one`), simple CSS selectors (tag, class, id, attribute, descendant, comma groups), node text/HTML/attribute access, and node `append`/`remove`.
- External `qrcode` registry package: QR Code generator (byte mode, versions 1–6) supporting `create`, `info`, `to_ascii`, `to_svg`, `save` to SVG/PNG, error-correction/border/size options, and object round-trip `decode`.
- External `validator` registry package: declarative schema validation for dictionaries/arrays with `object`/`list` schemas, `string`/`number`/`integer`/`bool`/`array`/`enum`/`any` rules, `required`/`default`/`min`/`max`/`len`/`pattern`/`item` options, and `{ok, errors, value}` results with path-aware errors.
- External `template` registry package: Mustache-subset template engine for text/HTML with HTML-escaped `{{name}}`, raw `{{{name}}}`/`{{& name}}`, sections/inverted sections, array loops, dot paths, current-item lookup, comments, `escape`/`raw` helpers, and `compile`/`render_compiled` caching.
- External `redis` registry package: basic RESP client over the registry `socket` package with `connect`, `ping`, `get`/`set`/`del`/`incr`/`expire`/`exists`/`ttl`, raw `command`, per-client `last_error`, timeout option, and `last_error` reporting for connection failures; requires C+ `>=2.1.0` and `socket >=0.2.0` (dependency not auto-installed).

### Changed

- `CPC_FORMAT_VERSION` bumped from 2 to 4 and cache header hash from `|cpc2` to `|cpc4`; older `.cpc` files and stale caches are rejected/rebuilt.

### Fixed

- Source inputs containing NUL bytes are now rejected before parsing with `source string cannot contain null bytes`, regardless of file extension. This also prevents `cplus compile` from silently producing broken output when given an already-compiled `.cpc` file.

## [2.0.0] - 2026-12-24

Generation 2: the bytecode VM backend is now the default, with `.cpc` and bytecode caching.

### Added

- Bytecode VM backend for running `.cp` scripts (default), with the AST interpreter available as a fallback via `--ast`.
- `.cpc` bytecode format (compile/execute), direct `.cpc` file detection, and shebang-prefix support when running `.cpc` files.
- `cplus compile <file.cp> -o <file.cpc>` now writes a shebang pointing to the active `cplus` executable and makes the output executable.
- Automatic bytecode cache in `.cpcache/bytecode/` for VM runs and imported modules; validated against format/build version and source metadata, with safe fallback when stale, corrupt, or read-only.
- CLI options `--vm`, `--ast`, `--no-cache`, `--cache-dir`, and environment variables `CPLUS_NO_CACHE` and `CPLUS_CACHE_DIR`.

### Changed

- `cplus <file.cp>` now uses the VM backend by default; use `--ast` to run through the AST interpreter. The REPL continues to use the AST path.
- `make test` now also runs AST↔VM parity checks.
- VM optimizations: numeric binary-operation fast paths and hot-opcode inlining; the VM is now faster than the AST interpreter in benchmarks.

### Notes

- The C+ release version (`2.0.0`) is independent of the `.cpc` format version (`CPC_FORMAT_VERSION`); `.cpc` files are validated against format, build hash, and architecture/endianness (little-endian 64-bit).
- `.cpc` is not a standalone package; compiled files require a compatible `cplus` binary.

## [1.8.5] - 2026-12-20

### Added

- `cplus show MODUL...` displays installed module details offline (`Name`, `Version`,
  `Status`, `Location`, `Type`, `Entry`, `Source`, `Commit`, `Checksum`, `Local changes`,
  `Author`, `Author-email`, `License`, `Description`). `install`/`update` now store optional
  registry metadata (`description`, `author`, `author_email`, `license`) in a v2 module
  manifest; v1 manifests remain readable.
- Multi-file C+ module packages: `import "name"` resolves `name.cp` or `name/__init__.cp`,
  dotted submodules like `import "textkit.case"` resolve to `textkit/case.cp` or
  `textkit/case/__init__.cp`, and direct submodule imports do not implicitly execute the parent
  package `__init__.cp`.
- Selective imports: `from "spec" use Symbol [as Alias]` binds only the requested symbol
  (including relative file specs). `from`, `use`, and `as` are contextual keywords.
- Module installer supports optional multi-file registry packages (`files` list), installs them
  as `<name>/` directories, stores per-file checksums in manifest v3 (v1/v2 remain readable),
  and handles safe atomic update/uninstall for package directories.
- `argparse.set_help(p, fn)` customizes help output for both `argparse.usage(p)` and
  `-h`/`--help`; `fn(p)` returns the text to print, `nil` keeps the default template, and
  `set_help(p, nil)` resets it.

## [1.8.3] - 2026-12-19

### Added

- Built-in `argparse` module (written in C, no dependencies): `create`, `add`,
  `find_spec`, `usage`, `convert_value`, and `parse` for script arguments with long/short
  flags, `string`/`int`/`float`/`bool` types, defaults, required flags, `--flag=value`,
  `--` terminator, and `-h`/`--help` usage output. Parse errors are catchable C+ errors.

### Changed

- External `inquirer` package: per-prompt `style` option to customize ANSI colors/modifiers
  for `questionmark`, `question`, `answer`, `pointer`, `highlighted`, `selected`,
  `unchecked`, `default`, and `error` (named colors, 256-color, hex, foreground/background,
  or `"color": false`); cursor is hidden while `select`/`checkbox` waits for keys and
  restored on finish, error, or `Ctrl+C`.

## [1.8.2] - 2026-12-19

### Added

- Built-in `inquirer_native.read_key()` driver for reading one terminal keystroke in raw mode
  (arrows, Home/End, Enter, Space, Tab, Backspace, Ctrl+C/D/U, UTF-8), restoring terminal settings
  after each key, error, Ctrl+C, or terminating signal; `inquirer_native.is_tty()` reports whether
  stdout is a terminal. External registry package `inquirer` (`text`, `confirm`, `select`,
  `checkbox`, `secret`) builds InquirerPy-style interactive prompts on top of it, with automatic
  ANSI colors, `❯` active pointer, `◉`/`◯` checkbox radio indicators, and `"color": false` opt-out.
- First-class `bytes`, `tuple`, `set`, and `range` values: `b"..."`/`b'...'` bytes
  literals with NUL escapes, tuple literals `()`, `(x,)`, `(a, b)` and `tuple(...)`,
  mutable reference-semantics sets with `set(...)`, and `range(...)` as an
  indexable, iterable value (`range(stop|start,stop|start,stop,step)`).
- `in` / `not in` membership and generalized `for ... in` iteration over arrays,
  dictionaries, strings, bytes, tuples, sets, and ranges; bytes dictionary keys
  are tracked separately from string keys (`"a"` and `b"a"` are distinct).
- Built-ins `bytes`, `tuple`, `set`, `range`, `add`, `remove`, `discard`, and
  `contains`, plus set methods `.add`, `.remove`, `.discard`, and `.contains`.
- SQLite parameters bind `bytes` as BLOB and SQL BLOB results return `bytes`;
  TEXT columns may contain NUL bytes and are returned as strings.
- HTTP response objects expose raw `.body` as `bytes` in addition to `.text`;
  request bodies and header values accept strings or bytes.
- Filesystem, networking, crypto, compression, binary, CSV, and process APIs
  accept strings or bytes for binary data where applicable.

### Changed

- Binary-returning APIs now return `bytes` instead of strings: `fs.read`/
  `fs.read_range`, `pathlib.Path.read_bytes`, `net` reads (`read`, `recvfrom`,
  and TLS reads), `crypto.base64_decode`, `base64url_decode`, `hex_decode`,
  `url_decode`, `xor`, `random_bytes`, and `aes_gcm_decrypt`,
  `compression_native` compression/decompression outputs, `binary.pack` and
  `binary.unpack` `c`/`s` results, and `uuid.to_bytes`/`uuid.parse(...).bytes`.
  Use `str(...)`
  for string conversion; `bytes` and `string` are distinct and never compare
  equal.
- JSON accepts bytes for `parse`/`get`/`quote` inputs; `json.stringify` encodes
  bytes values and bytes dictionary keys as JSON strings (with NUL and control
  characters escaped). Parsed JSON remains strings.
- Equality is structural for `bytes`/`tuple`, order-independent for `set`, and
  value-based (`start`, `stop`, `step`) for `range`; array/dictionary equality
  remains reference identity.
- Multiprocessing marshal (`Queue`/`Pipe`/`Pool`/`Manager`) rejects `bytes`,
  `tuple`, `set`, and `range` with a type-name error; wrap binary data as
  hex/base64 strings or use `shared_memory`.
- `type()` reports `bytes`, `tuple`, `set`, and `range`; empty values of these
  types (and empty strings/bytes) are falsey in conditions.

### Fixed

- SQLite TEXT values containing NUL bytes are preserved instead of being
  truncated.

## [1.8.0] - 2026-12-17

### Added

- Multiprocessing module (`lib/multiprocessing.cp` +
  `src/multiprocessing_native.c`): `Process` lifecycle with fork/spawn/forkserver,
  `Queue`/`Pipe` with JSON marshalling, `Pool` (`map`/`starmap`/`apply`),
  cross-process `Lock`/`Event`/`Semaphore`/`Barrier`, `current_process`,
  `active_children`, `cpu_count`, and contextual `with` support.
- `multiprocessing.Manager()` process server with RPC JSON pipe protocol and
  `Namespace`/`dict`/`list`/`Queue` proxy facades, plus `with` cleanup.
- `shared_memory` (`mmap(MAP_SHARED)` byte blocks with `read`/`write`/`with`),
  `Value`, and `Array` with numeric type codes `b B h H i I q Q f d`, index and
  member hooks, `get_lock()`, and `close()`.
- Start method selection: `set_start_method()`, `start_method()`,
  `get_context()`, and worker entrypoint `cplus --mp-worker <fd>`. Spawn uses
  the `__name__ == "__main__"` guard and top-level function targets.
- `shell.run(cmd [, timeout_ms])`: optional per-command deadline. When
  `timeout_ms > 0` the command is killed after that many milliseconds and
  `shell.run` raises a catchable `operation timed out` error; `0` keeps the
  previous unlimited behavior. Useful for brute-force/network tooling that
  must not hang on a single slow child process.

### Notes

- `class` syntax and `Process`/`Pool` subclassing (optional) are not
  implemented yet. Multiprocessing parity is documented honestly in
  `docs/multiprocessing.md` (≈11.0/12 without class).
- `forkserver` currently uses the clean-fd spawn worker path rather than a
  persistent preloaded server process.

## [1.7.2] - 2026-12-15

### Added

- `crypto.aes_gcm_encrypt(key, nonce, plaintext [, aad])`: AES-256-GCM
  authenticated encryption with a 32-byte key and 12-byte nonce (both hex)
  and optional associated data. Returns `{ciphertext, tag}` as hex with a
  16-byte tag.
- `crypto.aes_gcm_decrypt(key, nonce, ciphertext, tag [, aad])`: decrypts
  and authenticates; returns `nil` when authentication fails (wrong key,
  nonce, AAD, or tag, or tampered ciphertext).
- `crypto.ed25519_keygen()`, `crypto.ed25519_public_key(private)`,
  `crypto.ed25519_sign(private, data)`, and
  `crypto.ed25519_verify(public, data, signature)`: Ed25519 key-pair
  generation (32-byte private seed and public key as hex), public-key
  derivation, signing, and verification. Malformed keys or signatures
  verify as `false`. These need OpenSSL at build time, like the other hash
  and KDF functions.

## [1.7.1] - 2026-12-15

### Fixed

- App package launchers on Termux now install to `$PREFIX/bin` instead of
  `~/.local/bin`, which is not part of Termux's default `PATH`. Detection uses
  `TERMUX_VERSION` or a `PREFIX` under `com.termux`, matching `cplus upgrade`.
  `CPLUS_BIN_DIR` still overrides the launcher directory.

## [1.7.0] - 2026-12-15

### Added

- App packages in the module registry. An entry with `"app": true` is installed
  as a module and also gets an executable launcher in `~/.local/bin/<name>`.
  The launcher runs the module through `#!/usr/bin/env cplus`, forwards all
  arguments, is refreshed by `cplus update`, and is removed by
  `cplus uninstall` only when it still carries the C+ launcher marker.
  Existing launchers or files not created by C+ are never overwritten.
- `CPLUS_BIN_DIR` to override the launcher directory (default `~/.local/bin`).
- `cplus list`, `cplus list --available`, and `cplus search` mark app packages.

## [1.6.1] - 2026-12-15

### Added

- `crypto.xor(data, key)` for repeating-key XOR over byte strings. The result is
  NUL-safe and has the same length as `data`; an empty key is rejected.
- `fs.truncate(path, size)` to resize a file without reading its contents.
- `fs.chmod(path, mode)` to change file permissions (`0..07777`).
- `fs.write_atomic(path, text)` writes through a temporary file in the same
  directory, preserves the existing mode, follows symlinks, and replaces the
  target with an atomic `rename`.

### Fixed

- `chr(0)` now returns a single NUL byte instead of failing with a range error.
  This also removes random failures when byte-oriented code round-trips binary
  data through `chr`/`ord`.

## [1.6.0] - 2026-12-15

### Added

- TLS/SSL support in the built-in `net` module when compiled with OpenSSL
  `libssl`: `connect_tls`, `tls_wrap`, `tls_accept`, `tls_peer_cert`,
  `tls_info`, `tls_available`, and `tls_last_error`. Supports certificate and
  hostname verification, custom CAs, client certificates, SNI, ALPN, TLS
  version/cipher options, handshake timeouts, and coroutine-friendly waits.
- `SOCK_RAW` support in `net.socket(family, type [, protocol])` for raw IPv4
  sockets (for example ICMP), subject to OS `CAP_NET_RAW` permissions.
- `fs.realpath`, `fs.is_symlink`, and `fs.stat` for resolving absolute paths and
  inspecting file metadata (mode, size, mtime, file/directory/symlink kind).
- `pathlib` standard library with immutable path objects: component attributes,
  `joinpath`, `with_suffix`/`with_name`/`with_stem`, `relative_to`, `resolve`,
  `glob`/`rglob`/`match`, and filesystem helpers for reading, writing, creating,
  renaming, and removing paths.
- `itertools` standard library for sequence operations, combinatorics, and
  infinite iterators: `chain`, `compress`, `islice`, `pairwise`, `batched`,
  `accumulate`, `groupby`, `zip`/`zip_longest`, `product`, `permutations`,
  `combinations`, `combinations_with_replacement`, `count`, `cycle`, and
  `repeat`.

## [1.5.6] - 2026-12-14

### Added

- Built-in `uuid` module with `v4`, `v7`, `zero`, `is_valid`, `parse`, `to_bytes`,
  `from_bytes`, `version`, and `variant` for generating and inspecting RFC
  4122/9562 UUIDs.
- Built-in `binary` module with Python-`struct`-style `pack`, `unpack`,
  `unpack_one`, and `size`; supports endianness prefixes, repeat counts, integers,
  floats, raw strings, bytes, and padding.
- Built-in `csv` module with RFC 4180 parsing and generation: `parse`,
  `parse_objects`, `stringify`, `read`, `read_objects`, and `write`, with options
  for delimiter, quote, newline, quoted fields, headers, and column order.
- Built-in `compression_native` driver (zlib) providing gzip, zlib, and raw
  deflate compression/decompression plus `crc32`/`adler32` and `last_error()`.
  A `compression` wrapper package is provided in the registry.
- `logging` standard library written in C+: level filtering, logger instances,
  structured fields, console/file/custom handlers, and `basic_config`.

## [1.5.4] - 2026-12-14

### Added

- `text.chars(s)` splits a string into UTF-8 characters (invalid byte sequences are
  returned one byte at a time) and `ord(s)` returns the first byte value.
- `float(x)` builtin converts numbers and decimal strings (including exponents) to float;
  invalid values return `nil`.
- Built-in `process` module with `process.write`, `process.write_err`, and `process.flush`
  for raw stdout/stderr output without an added newline.
- `text.trim(s)`, `text.split(s, sep)`, and `text.replace(s, from, to)` helpers in the
  standard `text` library.
- Built-in `regex` module (POSIX ERE) with `match`, `search`, `find_all`, `replace`, and
  `split`; match results expose `text`, `index`, `length`, and `groups`.
- `__FILE__` resolves to the absolute path of the source file currently executing, per
  module (script, imported module, `<repl>`, or `<command line>` for `-e`).
- `time.sleep`, `time.sleep_ms`, and `threading.sleep` now accept float durations
  (e.g. `time.sleep(0.5)`), rounded to the nearest millisecond; negative values
  (including negative floats and NaN) are still rejected.

## [1.5.2] - 2026-12-14

### Added

- Compound assignment operators `+=`, `-=`, `*=`, `/=`, `%=` for variables,
  array indices, and dictionary keys/members (e.g. `PORT += 1`). They reuse the
  plain binary operators, including checked integer overflow, division/modulo
  by zero errors, and string concatenation with `+=`.
- `Ctrl+C` (SIGINT) now raises a catchable `"KeyboardInterrupt"` error at
  cooperative checkpoints (statement boundaries, loop heads, park/sleep).
  Uncaught, the process exits with status 130. Long native calls still run to
  completion first, like cooperative thread cancellation.

## [1.5.0] - 2026-12-14

### Added

- `crypto.repr(s)` returns a Python-style representation of a byte string
  (`b'6\xab@.'`), escaping non-printable bytes as `\xHH` so the result is always
  ASCII; `crypto.random_repr(n)` does the same for `n` fresh random bytes from
  `/dev/urandom` (0–1 MiB), matching the output shape of Python's `os.urandom`.
- Built-in `error(msg)` raises a catchable runtime error with a string message.
- `threading.thread_cancel(t [, timeout_ms])` cooperatively stops a thread at
  its next checkpoint/park and waits for it to finish; cancelled threads are not
  reported as failed.
- New native `supervisor_native` driver for OTP-style supervision with
  `one_for_one`, `one_for_all`, and `rest_for_one` strategies, restart-intensity
  limits that raise a catchable error, nested supervisors, and cooperative
  shutdown. The public method-style `supervisor` wrapper lives in cplus-registry.

## [1.4.1] - 2026-12-13

### Fixed

- Error source snippets now place the `^` marker under the exact token that
  caused the error (tokens and AST nodes carry a 1-based byte column), instead
  of always pointing at the first character of the line.

## [1.4.0] - 2026-12-13

### Added

- `cplus uninstall [--yes] MODULE [MODULE...]` removes installed modules: it deletes
  the module file and its install-manifest entry (atomically, with rollback of the
  file if the manifest cannot be saved), cleans up stale manifest entries whose files
  are already missing, and removes legacy/local module files that have no manifest
  entry. Like `cplus update`, it lists the modules and asks for confirmation on a
  terminal; `-y`/`--yes` skips the prompt (required when not a terminal).
- `for ... in` now also iterates dictionaries (yielding keys in insertion order, snapshotted
  before the loop starts) and strings (one byte per iteration as a 1-character string),
  closing the second README limitation.
- Global builtin functions (`print`, `len`, `int`, ...) can now be used as values: stored in
  variables/arrays/dictionaries, passed to and returned from functions, and compared
  (`type(len)` is `"function"`, `len == len` is true). User-defined names still shadow builtins.
  Native module functions (e.g. `json.parse`) remain call-only, and `spawn` cannot spawn a
  builtin function.

### Changed

- Integers are now signed 64-bit (`-9223372036854775808`..`9223372036854775807`) instead
  of 32-bit, everywhere: literals, arithmetic, `int()` conversion, JSON parsing
  (integers outside the 64-bit range still become strings), SQLite values/binding,
  `crypto.random_int` (uniform over the full int64 range), `fs.read_range`, `fs.size`,
  and timestamps (`time.now`, `datetime.make`/`parse` no longer stop at the 2038 limit).
  Integer-to-integer comparisons are exact; mixed int/float comparisons go through
  `double` as before, so integer values above 2^53 are only guaranteed exact when
  compared with other integers.

### Fixed

- Integer overflow is now checked everywhere instead of wrapping silently: `+`, `-`, `*`,
  unary negation of INT64_MIN, and `INT64_MIN / -1` / `INT64_MIN % -1` now raise a catchable
  `integer overflow` runtime error (the division cases previously crashed with SIGFPE).
  A bare `9223372036854775808` literal is rejected at parse time; only
  `-9223372036854775808` is accepted.
- `cplus upgrade` (#11): installing an older release is now a downgrade, not a silent
  "upgrade". Without `--force` or the new `--downgrade` flag it stops with a hint
  (including for `--source --version TAG`); with either flag the prompt/warning says
  DOWNGRADE and that features from newer versions will be removed, and the final line
  reads `upgraded`, `downgraded`, or `reinstalled` according to the version direction.
  A nonexistent `--version` tag now reports the tag name and lists available tags
  instead of a raw HTTP 404.
- `cplus update` (#10): a module still listed in the install manifest whose files were
  deleted is reported as a stale manifest entry ("listed as installed but its files are
  missing… Run 'cplus install MODUL' to restore it") instead of being misclassified as a
  typo with contradictory "Did you mean …? ('…' is already installed.)" suggestions.
  Installed status in suggestions now follows the module files on disk, matching
  `cplus list`.

## [1.2] - 2026-12-12

### Added

- String literals inside `${...}` may now use the same quote as the outer
  string (e.g. `"${text.reverse("katak")}"` or `"${"katak"}"`) and may contain
  `}`; the lexer scans such strings interpolation-aware instead of cutting the
  outer token at the inner quote.
- `cplus list` lists installed modules (with manifest versions when available);
  `cplus list --available` lists all registry modules and marks installed ones.
- `cplus search TERM` searches registry modules by name or description
  (case-insensitive substring; description is used when the registry provides it).
- `cplus install` and `cplus update` now suggest close matches for mistyped
  module names ("Did you mean ...?", including an already-installed note), and
  list known modules when no close match exists.

### Fixed

- String interpolation (#7): a nested string literal inside `${...}` no longer
  needs a different quote than the outer string, so the misleading
  "unclosed '${'" error for cases like `"${text.reverse("katak")}"` is gone.
  Dict literals inside an interpolation expression still report
  `expression inside ${...} cannot contain '}'` with a hint, and a genuinely
  unclosed `${` keeps the original error.
- `cplus upgrade` on desktop Linux (e.g. a `/usr/local` install owned by root)
  now checks prefix writability before downloading anything, and fails
  immediately with an absolute-path `sudo <binary> upgrade ...` hint (the bare
  `sudo cplus` suggestion broke when sudo's PATH differed). In a terminal it
  restarts itself once via `sudo` using the absolute binary path.

## [1.1] - 2026-12-12

### Added

- `cplus upgrade` now reports four progress steps with build/install durations and a log path,
  summarizes compiler errors when a source build fails, and prints a compact success summary
  (`✓ C+ upgraded: 1.0 → 1.1`). Output falls back to ASCII when colors are disabled.
- `cplus upgrade --quiet` prints only the final result line. `--color=auto|always|never` and
  `--no-color` control ANSI output; colors also honor `NO_COLOR` and `TERM=dumb`.
- `cplus upgrade --check` prints `✓ C+ is up to date (VERSION)` or
  `! Update available: OLD → NEW` and keeps exit codes 0/1/2.

### Changed

- Source upgrades download the source archive, build it with `make`, and install the binary and
  libraries atomically instead of delegating to `install.sh`, so progress, timing, and build
  errors can be reported per step.
- Build logs use `$TMPDIR`, `$PREFIX/tmp` on Termux, or `$HOME/.cache/cplus` instead of assuming
  that `/tmp` is writable.

## [1.0] - 2026-12-12

### Added

- `try` / `catch` / `finally`: `finally` always runs on success, caught or uncaught errors, and
  `return`/`break`/`continue`. Errors inside `finally` replace the previous flow, and control-flow
  statements that escape `finally` are rejected. `try` may use `catch`, `finally`, or both.
- Built-in `exit([code])` stops the program with status 0–255 (default 0). It runs pending
  `finally` blocks but cannot be caught by `try/catch`; non-daemon threads are not drained.
- `docs/threading.md`: in-depth `threading` guide with a producer–consumer example and common
  pitfalls.
- `cplus upgrade`: self-update for the interpreter, separate from `cplus update` (registry
  modules). It verifies SHA-256 checksums, installs atomically with rollback, supports
  `--check`, `--version TAG`, `--prefix`, and falls back to a source build when no release asset
  matches the platform.
- `cplus upgrade` asks for confirmation on a terminal (`-y`/`--yes` skips it, and non-terminal
  runs proceed automatically). An up-to-date install is left untouched unless `--force` is used.
- `VERSION` as the single version source; the Makefile passes it to the binary.
- GitHub Releases workflow building `linux-x86_64` and `linux-aarch64` assets plus `SHA256SUMS`
  and `VERSION`.

### Changed

- Error messages flush pending stdout first, so preceding output and diagnostics stay in order.
- `make install` replaces the binary and standard-library files atomically and warns when another
  `cplus` shadows the installed one in `PATH`.
- Standard-library lookup also checks `<binary>/../share/cplus/lib`, so release binaries work in
  any install prefix.
- `install.sh` supports `--branch`, `--tag`, verifies the installed binary, warns about a shadowed
  `PATH` entry, and reports missing libcurl/OpenSSL development files.

## [0.9] - 2026-12-11

### Added

- Threading built on the internal park/wake wait queues with monotonic timeouts: every
  blocking primitive releases the run token FIFO-style while waiting.
- `threading` thread objects: `thread_new(fn [, args [, name [, daemon]]])`,
  `thread_start`, `thread_join(t [, timeout_ms])` returning a bool (thread errors are
  stored and read via `thread_error`, never thrown by join), `thread_is_alive`,
  `thread_name`, `thread_error`, `thread_ident`, `thread_native_id`, `thread_daemon`,
  `thread_set_daemon` (before start only), `current_thread`, `main_thread`,
  `active_count`, and `thread_enumerate`.
- Synchronization primitives: `event_*`, `lock_*`/`rlock_*` (FIFO with handoff),
  `semaphore_*`/`bounded_semaphore_new`, `condition_*` bound to an explicit lock, and
  `barrier_*`. All waits accept an optional `timeout_ms` (`-1` or omitted means no
  limit) and return `false` on timeout; misuse such as releasing an unheld lock,
  starting a thread twice, or over-releasing a bounded semaphore is a hard error.
- `timer_new(ms, fn [, args])` with `timer_start`/`timer_cancel`, and per-coroutine
  `local_new`/`local_set`/`local_get` storage cleaned up when the coroutine finishes.
- GIL-style preemption: `threading.switch_interval([ms])` (default 5 ms, `0` switches
  at every checkpoint) limits how long a thread keeps the run token between
  checkpoints. JSON parsing/encoding loops now checkpoint periodically so large
  documents do not starve other threads.
- Exit semantics: non-daemon threads are drained at program exit; daemon threads are
  cancelled at their next checkpoint/park and their work is not awaited.

### Changed

- Checkpoint scheduling is interval-gated by default (5 ms slices instead of switching
  at every statement when another thread is ready). Explicit `yield`, `await`, and
  blocking operations still switch immediately.

## [0.8] - 2026-12-11

### Added

- Built-in `threading` module: `threading.cpu_count()`, `threading.thread_id()`,
  `threading.yield()`, and cooperative `threading.sleep(ms)` that releases the run
  token so other coroutines can run while waiting.
- `.gitattributes` marks `*.h` as C so GitHub linguist no longer counts project
  headers as C++.

### Changed

- `net.select` and `net.poll` release the run token while waiting, so other
  coroutines keep running during the wait. This makes coroutine-based servers
  (for example the external `harbor` module) able to serve other connections
  while a request waits for I/O.

## [0.7] - 2026-12-10

### Added

- `crypto.hmac_sha256` and `crypto.pbkdf2` (PBKDF2-HMAC-SHA256) when built with OpenSSL.
- `crypto.password_hash` and `crypto.password_verify` with PHC-encoded parameter, salt, and hash
  strings. PBKDF2-SHA256 is the default; scrypt and Argon2id are available when OpenSSL provides
  them. Verification compares in constant time and rejects malformed or oversized parameters.
- Built-in `secret` module with `secret.read([prompt])` for reading terminal input without echo.
- `secret.mask([prompt[, mask]])` for masked terminal input with backspace, Ctrl+U, UTF-8, and
  signal-aware terminal restoration.
- fd-level `net` primitives for the external `socket` module: `net.socket(family, type)`,
  `net.bind(fd, host, port)`, `net.listen_fd(fd [, backlog])`,
  `net.connect_fd(fd, host, port [, timeout_ms])`, `net.accept_addr(fd)`,
  `net.sendto(fd, data, host, port)`, `net.recvfrom(fd [, max])`,
  `net.getsockname(fd)`, `net.getpeername(fd)`, and `net.shutdown(fd, how)`.
  Operational failures return `nil` with `net.last_error()` (`"timeout"`,
  `"connection_refused"`, `"resolve_error"`, `"would_block"`, `"closed"`, `"error"`)
  instead of aborting, unlike `net.connect`/`net.listen`.
- `cplus update [MODULE...]` to update installed registry modules, with confirmation, manifest
  tracking, local modification protection, and `--yes` / `--force` flags.

## [0.4] - 2026-12-09

### Added

- Public coroutine syntax: `async fn`, prefix `await`, the `task` value type,
  and `spawn(fn, ...)` for scheduling ordinary functions.
- Async task errors are rethrown when awaited and can be handled with
  `try/catch`; task results may be awaited repeatedly.
- A bounded worker pool for blocking `fs.*`, `shell.run`/`exec`/`which`, and
  HTTP operations. Workers exchange bytes only and never access `Value`/`Env`.
- Per-operation worker timeout, cancellation, queued deadlines, and pool
  shutdown/re-initialization.
- `http` custom headers via an optional `options` dictionary on `get`, `post`, and `post_json`.
- `http.request(method, url [, options])` for arbitrary HTTP methods.
- Per-request `timeout`, `connect_timeout`, `max_redirects`, `follow_redirects`, `proxy`, and
  `user_agent` options.
- `res.headers_all` (all values per header, including duplicates) and `res.cookies`
  (all `Set-Cookie` values) on HTTP responses.
- `fs.size(path)` and `fs.mtime(path)` for file metadata.
- `fs.read_range(path, offset, length)` for partial file reads.
- `datetime.format_utc(ts, fmt)` for formatting timestamps in UTC.
- `net.select(read_fds, write_fds, timeout_ms)` for event-loop servers that serve
  multiple sockets without threads.
- `net.poll(read_fds, write_fds, timeout_ms)` (uses `poll(2)`, no `FD_SETSIZE`
  limit), `net.set_nonblock(fd [, on])`, `net.is_nonblock(fd)`, and
  `net.last_error()` for non-blocking event loops. `net.accept`/`net.read`
  return `nil` with `would_block` instead of aborting on a non-blocking fd.
- `make leaks` plus `tests/leaks.cp`/`tests/lsan.supp`: LeakSanitizer checks
  that Env, Value, string, and collection allocations return to zero; only the
  program/module AST and its retained source buffers may live for the process.
- Coroutine foundation: thread-per-coroutine with its own stack, exclusive run
  token, and scheduler checkpoint at statement boundaries; now exposed through
  `async`/`await` syntax and the `spawn` builtin.
- `make tsan` now runs a 1,000-coroutine scheduler harness, including
  round-robin, nested await, error isolation, and Value returns.
- Built-in `crypto` module: Base64, Base64URL, hex, and URL encoding/decoding,
  secure random bytes/hex/integer generation, timing-safe comparison, and hash
  format checks.
- `crypto.md5`, `crypto.sha1`, `crypto.sha256`, and `crypto.sha512` use OpenSSL
  EVP when `libcrypto` is available at build time; builds without OpenSSL are
  still supported.
- Runtime strings store an explicit byte length, so binary values (including
  NUL bytes) from `crypto`, `fs`, `http`, `net.write`, and JSON can be
  processed. NUL escapes remain disallowed in source string literals.
- `make asan`, `make ubsan`, and `make tsan` targets plus sanitizer CI jobs,
  as a safety net before the concurrency refactor.
- `tests/stress.cp`: deterministic allocation load (collections, closures,
  dicts, binary strings) run in both the regular suite and sanitizer builds.

### Improved

- Runtime state that changes during evaluation (`try` stack/error message,
  call depth and `return` value, parser node source, active import folder,
  `http`/`shell` errors) is isolated per coroutine. The evaluator still runs
  only one coroutine at a time, without an evaluator mutex.
- Builds use `-std=c11`, and numeric literals outside 32-bit int now produce a
  clear error; `-2147483648` is still supported.
- `Env` now uses reference counts; closures/modules add references and
  re-binding with `let` no longer keeps the old scope alive.
  `value_clone_deep()` is used to copy results across worker context
  boundaries.
- Two real leaks in the evaluator were fixed: `objek.member` and
  `objek.method()` calls no longer hold an extra reference to the temporary
  object, and the env↔closure cycle (`let f = fn() {...}` inside a scope) is
  broken when the scope ends; the root env is also freed at program end.
- HTTP header names and values are checked for CR/LF injection.
- Regression tests cover custom headers, multi-value headers, cookies, redirect options,
  and `http.request`.
- Regression tests cover file metadata, partial reads, UTC formatting, and `net.select`.
- Crypto regression tests cover random bounds, binary strings, standard hash
  vectors (including one million bytes), and builds with and without OpenSSL.

---

## [0.3] - 2026-12-07

### Added

- Built-in `shell` module for running commands and locating executables.
- `shell.exec(cmd)` to run commands with stdout/stderr sent directly to the caller.
- Built-in `net` module with IPv4 TCP socket operations.
- Built-in `fs` module for text files and directories.
- Full `json.parse(text)` and `json.read(path)` support.
- Optional function parameters with default values.
- Native SQLite driver for the external `sqlite` registry module.
- Harbor accepts an optional bind host in `app.listen` and `app.bind` for LAN access.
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

---

## [0.2]

- Initial documented C+ release.
