# Changelog

## [Unreleased]

## [0.4] - 2026-12-09

---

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
- Fondasi coroutine: thread-per-coroutine dengan stack sendiri, run token
  eksklusif, dan scheduler checkpoint pada batas statement; kini diekspos lewat
  sintaks `async`/`await` dan builtin `spawn`.
- `make tsan` kini menjalankan harness scheduler 1.000 coroutine, termasuk
  round-robin, nested await, isolasi error, dan pengembalian Value.
- Modul bawaan `crypto`: encoding/decoding Base64, Base64URL, hex, URL,
  data acak bytes/hex/integer yang aman, perbandingan timing-safe, dan cek bentuk hash.
- `crypto.md5`, `crypto.sha1`, `crypto.sha256`, dan `crypto.sha512` memakai OpenSSL EVP
  jika `libcrypto` tersedia saat build; build tanpa OpenSSL tetap didukung.
- String runtime menyimpan panjang byte eksplisit, sehingga nilai biner (termasuk
  byte NUL) dari `crypto`, `fs`, `http`, `net.write`, dan JSON dapat diproses.
  Escape NUL tetap tidak diizinkan di source string literal.
- Target `make asan`, `make ubsan`, dan `make tsan` plus job CI sanitizer, sebagai
  jaring pengaman sebelum refactor konkurensi.
- `tests/stress.cp`: beban alokasi deterministik (collection, closure, dict,
  string biner) yang ikut dijalankan di suite biasa dan di build sanitizer.
- `crypto.hmac_sha256` dan `crypto.pbkdf2` (PBKDF2-HMAC-SHA256) saat build dengan OpenSSL.
- Modul bawaan `secret` dengan `secret.read([prompt])` untuk membaca input terminal tanpa echo.
- `cplus update [MODULE...]` untuk memperbarui modul registry terpasang, dengan konfirmasi, manifest,
  perlindungan perubahan lokal, serta `--yes` dan `--force`.

### Improved

- State runtime yang berubah selama evaluasi (tumpukan `try`/pesan error,
  kedalaman panggilan dan nilai `return`, sumber node parser, folder import
  aktif, error `http`/`shell`) terisolasi per coroutine. Evaluator tetap hanya
  menjalankan satu coroutine pada satu waktu, tanpa evaluator mutex.
- Build memakai `-std=c11`, dan literal angka di luar int 32-bit sekarang
  menghasilkan error yang jelas; `-2147483648` tetap didukung.
- `Env` sekarang memakai reference count; closure/modul menambah referensi dan
  `let` ulang tidak lagi mempertahankan scope lama. `value_clone_deep()`
  dipakai untuk menyalin hasil di batas konteks worker.
- Dua kebocoran nyata di evaluator diperbaiki: `objek.member` dan pemanggilan
  `objek.method()` tidak lagi menahan satu referensi ke objek sementara, dan
  siklus env↔closure (`let f = fn() {...}` di dalam scope) diputus saat scope
  selesai; env akar juga dibebaskan di akhir program.
- HTTP header names and values are checked for CR/LF injection.
- Regression tests cover custom headers, multi-value headers, cookies, redirect options,
  and `http.request`.
- Tes regresi mencakup metadata file, pembacaan parsial, format UTC, dan `net.select`.
- Tes regresi crypto mencakup batas random, string biner, vektor hash standar (termasuk sejuta byte),
  serta build dengan dan tanpa OpenSSL.

----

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
