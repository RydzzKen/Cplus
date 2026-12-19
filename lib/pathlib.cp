# pathlib: manipulasi path POSIX berbasis objek.
#
#   import "pathlib"
#   let p = pathlib.Path("docs/guide.txt")
#   print(p.name, p.stem, p.suffix, p.parent.str())
#   print(p.exists(), p.read_text())
#
# Path bersifat immutable: setiap operasi yang mengubah path mengembalikan
# objek Path baru. Operasi filesystem memakai modul bawaan `fs`; `read_text`/
# `write_text` memakai string, sedangkan `read_bytes`/`write_bytes` memakai bytes.

import "fs"
import "shell"

let _home_cache = nil
let _dot_cache = nil
let _root_cache = nil

# ---------- komponen path ----------

fn _has_slash(text) {
  let i = 0
  while i < len(text) {
    if substr(text, i, 1) == "/" { return true }
    i = i + 1
  }
  return false
}

# Pisahkan path menjadi komponen; buang segmen kosong dan ".".
fn _components(text) {
  let out = []
  let start = 0
  if len(text) > 0 and substr(text, 0, 1) == "/" { start = 1 }
  let i = start
  while i <= len(text) {
    if i == len(text) or substr(text, i, 1) == "/" {
      if i > start {
        let seg = substr(text, start, i - start)
        if seg != "." { push(out, seg) }
      }
      start = i + 1
    }
    i = i + 1
  }
  return out
}

# Normalisasi leksikal: gabungkan garis miring ganda dan buang ".".
# Segmen ".." sengaja dipertahankan, sama seperti path tanpa resolusi.
fn _normalize(text) {
  if type(text) != "string" { error("pathlib: path must be a string") }
  if len(text) == 0 { return "." }
  let absolute = substr(text, 0, 1) == "/"
  let parts = _components(text)
  let out = ""
  let i = 0
  while i < len(parts) {
    if i > 0 { out = out + "/" }
    out = out + parts[i]
    i = i + 1
  }
  if absolute {
    if out == "" { return "/" }
    return "/" + out
  }
  if out == "" { return "." }
  return out
}

fn _full_parts(text) {
  let parts = _components(text)
  if len(text) > 0 and substr(text, 0, 1) == "/" {
    let out = ["/"]
    let i = 0
    while i < len(parts) {
      push(out, parts[i])
      i = i + 1
    }
    return out
  }
  return parts
}

fn _parts_to_path(parts) {
  if len(parts) == 0 { return "." }
  let out = ""
  let i = 0
  while i < len(parts) {
    if i > 0 { out = out + "/" }
    out = out + parts[i]
    i = i + 1
  }
  return out
}

fn _name_of(text) {
  if text == "/" or text == "." { return "" }
  let i = len(text) - 1
  while i >= 0 {
    if substr(text, i, 1) == "/" { break }
    i = i - 1
  }
  return substr(text, i + 1, len(text) - i - 1)
}

fn _parent_of(text) {
  if text == "/" or text == "." { return text }
  let i = len(text) - 1
  while i >= 0 {
    if substr(text, i, 1) == "/" { break }
    i = i - 1
  }
  if i < 0 { return "." }
  if i == 0 { return "/" }
  return substr(text, 0, i)
}

fn _suffixes_of(name) {
  if len(name) == 0 { return [] }
  let pieces = []
  let start = 0
  let i = 0
  while i <= len(name) {
    if i == len(name) or substr(name, i, 1) == "." {
      push(pieces, substr(name, start, i - start))
      start = i + 1
    }
    i = i + 1
  }
  let k = 0
  while k < len(pieces) and pieces[k] == "" { k = k + 1 }
  let out = []
  k = k + 1
  while k < len(pieces) {
    push(out, "." + pieces[k])
    k = k + 1
  }
  return out
}

fn _suffix_of(name) {
  let suffixes = _suffixes_of(name)
  if len(suffixes) == 0 { return "" }
  return suffixes[len(suffixes) - 1]
}

fn _stem_of(name) {
  let suffix = _suffix_of(name)
  if suffix == "" { return name }
  return substr(name, 0, len(name) - len(suffix))
}

fn _join2(base, part) {
  if part == "" { return base }
  if substr(part, 0, 1) == "/" { return _normalize(part) }
  if base == "." or base == "" { return _normalize(part) }
  return _normalize(base + "/" + part)
}

fn _coerce(value) {
  if type(value) == "string" { return value }
  if type(value) == "dictionary" and value["_pathlib"] == true {
    return value["path"]
  }
  error("pathlib: expected a path string")
  return "."
}

fn _str_less(a, b) {
  let n = len(a)
  if len(b) < n { n = len(b) }
  let i = 0
  while i < n {
    let ca = ord(substr(a, i, 1))
    let cb = ord(substr(b, i, 1))
    if ca < cb { return true }
    if ca > cb { return false }
    i = i + 1
  }
  return len(a) < len(b)
}

fn _merge_strings(left, right) {
  let out = []
  let i = 0
  let j = 0
  while i < len(left) and j < len(right) {
    if _str_less(right[j], left[i]) {
      push(out, right[j])
      j = j + 1
    } else {
      push(out, left[i])
      i = i + 1
    }
  }
  while i < len(left) {
    push(out, left[i])
    i = i + 1
  }
  while j < len(right) {
    push(out, right[j])
    j = j + 1
  }
  return out
}

fn _sort_strings(items) {
  if len(items) <= 1 { return items }
  let mid = len(items) / 2
  let left = []
  let right = []
  let i = 0
  while i < mid {
    push(left, items[i])
    i = i + 1
  }
  while i < len(items) {
    push(right, items[i])
    i = i + 1
  }
  return _merge_strings(_sort_strings(left), _sort_strings(right))
}

# ---------- pencocokan pola ----------

fn _class_match(content, ch) {
  let i = 0
  let negate = false
  if len(content) > 0 and (substr(content, 0, 1) == "!" or substr(content, 0, 1) == "^") {
    negate = true
    i = 1
  }
  let matched = false
  let code = ord(ch)
  while i < len(content) {
    if i + 2 < len(content) and substr(content, i + 1, 1) == "-" {
      let lo = ord(substr(content, i, 1))
      let hi = ord(substr(content, i + 2, 1))
      if code >= lo and code <= hi { matched = true }
      i = i + 3
    } else {
      if substr(content, i, 1) == ch { matched = true }
      i = i + 1
    }
  }
  if negate { return not matched }
  return matched
}

fn _glob_match_at(pattern, pi, name, ni) {
  while pi < len(pattern) {
    let ch = substr(pattern, pi, 1)
    if ch == "*" {
      while pi < len(pattern) and substr(pattern, pi, 1) == "*" { pi = pi + 1 }
      if pi == len(pattern) { return true }
      let k = ni
      while k <= len(name) {
        if _glob_match_at(pattern, pi, name, k) { return true }
        k = k + 1
      }
      return false
    }
    if ch == "?" {
      if ni >= len(name) { return false }
      pi = pi + 1
      ni = ni + 1
    } else if ch == "[" {
      let end = -1
      let j = pi + 1
      if j < len(pattern) and (substr(pattern, j, 1) == "!" or substr(pattern, j, 1) == "^") {
        j = j + 1
      }
      if j < len(pattern) and substr(pattern, j, 1) == "]" { j = j + 1 }
      while j < len(pattern) {
        if substr(pattern, j, 1) == "]" {
          end = j
          break
        }
        j = j + 1
      }
      if end < 0 {
        if ni >= len(name) or substr(name, ni, 1) != "[" { return false }
        pi = pi + 1
        ni = ni + 1
      } else {
        if ni >= len(name) { return false }
        let content = substr(pattern, pi + 1, end - pi - 1)
        if not _class_match(content, substr(name, ni, 1)) { return false }
        pi = end + 1
        ni = ni + 1
      }
    } else {
      if ni >= len(name) or substr(name, ni, 1) != ch { return false }
      pi = pi + 1
      ni = ni + 1
    }
  }
  return ni == len(name)
}

fn _glob_match(pattern, name) {
  return _glob_match_at(pattern, 0, name, 0)
}

fn _pattern_parts(pattern) {
  return _full_parts(pattern)
}

fn _match_from(patterns, pi, parts, si) {
  while pi < len(patterns) {
    if patterns[pi] == "**" {
      let k = si
      while k <= len(parts) {
        if _match_from(patterns, pi + 1, parts, k) { return true }
        k = k + 1
      }
      return false
    }
    if si >= len(parts) { return false }
    if not _glob_match(patterns[pi], parts[si]) { return false }
    pi = pi + 1
    si = si + 1
  }
  return si == len(parts)
}

fn _is_real_dir(text) {
  if not fs.is_dir(text) { return false }
  return not fs.is_symlink(text)
}

fn _walk_children(base, out) {
  if not _is_real_dir(base) { return }
  let names = fs.list(base)
  let i = 0
  while i < len(names) {
    let child = _join2(base, names[i])
    push(out, child)
    if _is_real_dir(child) { _walk_children(child, out) }
    i = i + 1
  }
}

fn _glob_walk(base, segments, index, out) {
  if index >= len(segments) {
    push(out, base)
    return
  }
  let segment = segments[index]
  if segment == "**" {
    if index == len(segments) - 1 {
      push(out, base)
      _walk_children(base, out)
    } else {
      _glob_walk(base, segments, index + 1, out)
      if _is_real_dir(base) {
        let names = fs.list(base)
        let i = 0
        while i < len(names) {
          let child = _join2(base, names[i])
          if _is_real_dir(child) { _glob_walk(child, segments, index, out) }
          i = i + 1
        }
      }
    }
    return
  }
  if not _is_real_dir(base) { return }
  let names = fs.list(base)
  let i = 0
  while i < len(names) {
    if _glob_match(segment, names[i]) {
      _glob_walk(_join2(base, names[i]), segments, index + 1, out)
    }
    i = i + 1
  }
}

# ---------- resolve leksikal ----------

fn _resolve_lexical(text) {
  let base = text
  if substr(base, 0, 1) != "/" {
    let cwd = fs.realpath(".")
    if cwd == nil { error("pathlib: cannot determine current directory") }
    if base == "." {
      return _normalize(cwd)
    }
    base = cwd + "/" + base
  }
  let parts = _components(base)
  let stack = []
  let i = 0
  while i < len(parts) {
    if parts[i] == ".." {
      if len(stack) > 0 {
        let next = []
        let k = 0
        while k < len(stack) - 1 {
          push(next, stack[k])
          k = k + 1
        }
        stack = next
      }
    } else {
      push(stack, parts[i])
    }
    i = i + 1
  }
  let out = "/"
  i = 0
  while i < len(stack) {
    if i > 0 { out = out + "/" }
    out = out + stack[i]
    i = i + 1
  }
  return out
}

fn _home_string() {
  if _home_cache != nil { return _home_cache }
  let result = shell.run("printf '%s' \"$HOME\"")
  if result == nil { return nil }
  if result["status"] != 0 { return nil }
  let home = result["out"]
  if home == "" { return nil }
  _home_cache = home
  return home
}

# ---------- objek Path ----------

fn _make(text, with_parent = true) {
  let path = _normalize(text)
  let name = _name_of(path)
  let parent = nil
  let anchor = ""
  let root = ""
  if substr(path, 0, 1) == "/" {
    anchor = "/"
    root = "/"
  }
  if with_parent {
    let parent_path = _parent_of(path)
    if parent_path == path {
      parent = _shared_path(path)
    } else {
      parent = _make(parent_path, true)
    }
  }

  # Semua method berupa closure anonim di dalam literal ini. Dict tidak
  # disimpan sebagai variabel lokal supaya scope pemanggilan tidak membentuk
  # siklus dengan closure-nya sendiri.
  return {
    "_pathlib": true,
    "path": path,
    "name": name,
    "stem": _stem_of(name),
    "suffix": _suffix_of(name),
    "suffixes": _suffixes_of(name),
    "parts": _full_parts(path),
    "drive": "",
    "anchor": anchor,
    "root": root,
    "parent": parent,
    "str": fn() {
      return path
    },
    "as_posix": fn() {
      return path
    },
    "is_absolute": fn() {
      return substr(path, 0, 1) == "/"
    },
    "joinpath": fn(a = nil, b = nil, c = nil, d = nil) {
      let out = path
      if type(a) == "array" {
        let i = 0
        while i < len(a) {
          out = _join2(out, _coerce(a[i]))
          i = i + 1
        }
      } else {
        if a != nil { out = _join2(out, _coerce(a)) }
        if b != nil { out = _join2(out, _coerce(b)) }
        if c != nil { out = _join2(out, _coerce(c)) }
        if d != nil { out = _join2(out, _coerce(d)) }
      }
      return _make(out)
    },
    "with_name": fn(new_name) {
      if type(new_name) != "string" { error("pathlib: name must be a string") }
      if new_name == "" or new_name == "." or _has_slash(new_name) {
        error("pathlib: invalid name: " + new_name)
      }
      if name == "" { error("pathlib: path has no name") }
      return _make(_join2(_parent_of(path), new_name))
    },
    "with_suffix": fn(suffix) {
      if type(suffix) != "string" { error("pathlib: suffix must be a string") }
      if suffix != "" and (substr(suffix, 0, 1) != "." or _has_slash(suffix)) {
        error("pathlib: invalid suffix: " + suffix)
      }
      if name == "" { error("pathlib: path has no name") }
      return _make(_join2(_parent_of(path), _stem_of(name) + suffix))
    },
    "with_stem": fn(stem) {
      if type(stem) != "string" { error("pathlib: stem must be a string") }
      if _has_slash(stem) { error("pathlib: invalid stem: " + stem) }
      if name == "" { error("pathlib: path has no name") }
      return _make(_join2(_parent_of(path), stem + _suffix_of(name)))
    },
    "relative_to": fn(other) {
      let other_path = _coerce(other)
      let mine = _full_parts(path)
      let theirs = _full_parts(_normalize(other_path))
      if substr(path, 0, 1) == "/" and substr(_normalize(other_path), 0, 1) != "/" {
        error("pathlib: " + path + " is not relative to " + _normalize(other_path))
      }
      if len(theirs) > len(mine) {
        error("pathlib: " + path + " is not relative to " + _normalize(other_path))
      }
      let i = 0
      while i < len(theirs) {
        if mine[i] != theirs[i] {
          error("pathlib: " + path + " is not relative to " + _normalize(other_path))
        }
        i = i + 1
      }
      let rest = []
      while i < len(mine) {
        push(rest, mine[i])
        i = i + 1
      }
      return _make(_parts_to_path(rest))
    },
    "is_relative_to": fn(other) {
      let other_path = _normalize(_coerce(other))
      if substr(path, 0, 1) == "/" and substr(other_path, 0, 1) != "/" { return false }
      let mine = _full_parts(path)
      let theirs = _full_parts(other_path)
      if len(theirs) > len(mine) { return false }
      let i = 0
      while i < len(theirs) {
        if mine[i] != theirs[i] { return false }
        i = i + 1
      }
      return true
    },
    "exists": fn() {
      return fs.exists(path)
    },
    "is_file": fn() {
      return fs.is_file(path)
    },
    "is_dir": fn() {
      return fs.is_dir(path)
    },
    "is_symlink": fn() {
      return fs.is_symlink(path)
    },
    "stat": fn() {
      return fs.stat(path)
    },
    "read_text": fn() {
      return str(fs.read(path))
    },
    "write_text": fn(data) {
      if type(data) != "string" { error("pathlib: text must be a string") }
      fs.write(path, data)
      return len(data)
    },
    "read_bytes": fn() {
      return fs.read(path)
    },
    "write_bytes": fn(data) {
      if type(data) != "bytes" and type(data) != "string" {
        error("pathlib: data must be bytes or a string")
      }
      fs.write(path, data)
      return len(data)
    },
    "iterdir": fn() {
      if not fs.is_dir(path) { error("pathlib: not a directory: " + path) }
      let names = _sort_strings(fs.list(path))
      let out = []
      let i = 0
      while i < len(names) {
        push(out, _make(_join2(path, names[i])))
        i = i + 1
      }
      return out
    },
    "glob": fn(pattern) {
      return _glob_path(path, pattern)
    },
    "rglob": fn(pattern) {
      return _rglob_path(path, pattern)
    },
    "match": fn(pattern) {
      if type(pattern) != "string" { error("pathlib: pattern must be a string") }
      if len(pattern) == 0 { error("pathlib: empty pattern") }
      let patterns = _pattern_parts(pattern)
      let parts = _full_parts(path)
      if len(patterns) > 0 and patterns[0] == "/" {
        if len(parts) == 0 or parts[0] != "/" { return false }
        return _match_from(patterns, 0, parts, 0)
      }
      let start = 0
      while start <= len(parts) {
        if _match_from(patterns, 0, parts, start) { return true }
        start = start + 1
      }
      return false
    },
    "mkdir": fn(parents = false, exist_ok = false) {
      if fs.exists(path) {
        if fs.is_dir(path) {
          if exist_ok { return true }
          error("pathlib: directory already exists: " + path)
        }
        error("pathlib: path exists and is not a directory: " + path)
      }
      if parents {
        return _mkdirs(path)
      }
      return fs.mkdir(path)
    },
    "rmdir": fn() {
      if fs.is_symlink(path) or not fs.is_dir(path) {
        error("pathlib: not a directory: " + path)
      }
      return fs.remove(path)
    },
    "unlink": fn(missing_ok = false) {
      let present = fs.exists(path) or fs.is_symlink(path)
      if not present {
        if missing_ok { return true }
        error("pathlib: file does not exist: " + path)
      }
      if fs.is_dir(path) and not fs.is_symlink(path) {
        error("pathlib: is a directory: " + path)
      }
      return fs.remove(path)
    },
    "rename": fn(target) {
      return _rename_path(path, target)
    },
    "replace": fn(target) {
      return _rename_path(path, target)
    },
    "touch": fn(exist_ok = true) {
      if fs.exists(path) or fs.is_symlink(path) {
        if exist_ok { return true }
        error("pathlib: file exists: " + path)
      }
      fs.write(path, "")
      return true
    },
    "resolve": fn(strict = false) {
      let real = fs.realpath(path)
      if real != nil { return _make(real) }
      if strict { error("pathlib: path does not exist: " + path) }
      return _make(_resolve_lexical(path))
    },
    "absolute": fn() {
      if substr(path, 0, 1) == "/" { return _make(path) }
      let cwd = fs.realpath(".")
      if cwd == nil { error("pathlib: cannot determine current directory") }
      if path == "." { return _make(cwd) }
      return _make(cwd + "/" + path)
    },
    "expanduser": fn() {
      let home = _home_string()
      if home == nil { return _make(path) }
      if path == "~" { return _make(home) }
      if substr(path, 0, 2) == "~/" {
        return _make(home + "/" + substr(path, 2, len(path) - 2))
      }
      return _make(path)
    },
    "as_uri": fn() {
      if substr(path, 0, 1) != "/" {
        error("pathlib: relative path has no URI: " + path)
      }
      return "file://" + _percent_encode(path)
    }
  }
}

fn _glob_path(base, pattern) {
  if type(pattern) != "string" { error("pathlib: pattern must be a string") }
  if len(pattern) == 0 { error("pathlib: empty glob pattern") }
  let rest = pattern
  if substr(rest, 0, 1) == "/" {
    base = "/"
    rest = substr(rest, 1, len(rest) - 1)
  }
  let segments = _components(rest)
  if len(segments) == 0 { error("pathlib: empty glob pattern") }
  let found = []
  _glob_walk(base, segments, 0, found)
  found = _sort_strings(found)
  let out = []
  let i = 0
  while i < len(found) {
    push(out, _make(found[i]))
    i = i + 1
  }
  return out
}

fn _rglob_path(base, pattern) {
  if type(pattern) != "string" { error("pathlib: pattern must be a string") }
  if len(pattern) == 0 { error("pathlib: empty glob pattern") }
  if substr(pattern, 0, 1) == "/" {
    error("pathlib: rglob pattern must be relative")
  }
  return _glob_path(base, "**/" + pattern)
}

fn _rename_path(path, target) {
  let to = _normalize(_coerce(target))
  fs.rename(path, to)
  return _make(to)
}

# Objek bersama untuk path "." dan "/" agar rantai parent berhenti.
fn _dot_path() {
  if _dot_cache == nil {
    let obj = _make(".", false)
    obj["parent"] = obj
    _dot_cache = obj
  }
  return _dot_cache
}

fn _root_path() {
  if _root_cache == nil {
    let obj = _make("/", false)
    obj["parent"] = obj
    _root_cache = obj
  }
  return _root_cache
}

fn _shared_path(path) {
  if path == "/" { return _root_path() }
  return _dot_path()
}

fn _mkdirs(path) {
  if path == "/" or path == "." or path == "" { return true }
  if fs.exists(path) {
    if fs.is_dir(path) { return true }
    error("pathlib: path exists and is not a directory: " + path)
  }
  let parent = _parent_of(path)
  if parent != path { _mkdirs(parent) }
  if fs.exists(path) {
    if fs.is_dir(path) { return true }
    error("pathlib: path exists and is not a directory: " + path)
  }
  return fs.mkdir(path)
}

fn _hex_byte(value) {
  let digits = "0123456789ABCDEF"
  let hi = value / 16
  let lo = value % 16
  return substr(digits, hi, 1) + substr(digits, lo, 1)
}

fn _percent_encode(text) {
  let out = ""
  let i = 0
  while i < len(text) {
    let ch = substr(text, i, 1)
    let b = ord(ch)
    if (b >= 65 and b <= 90) or (b >= 97 and b <= 122) or (b >= 48 and b <= 57) or ch == "-" or ch == "." or ch == "_" or ch == "~" or ch == "/" {
      out = out + ch
    } else {
      out = out + "%" + _hex_byte(b)
    }
    i = i + 1
  }
  return out
}

# ---------- API modul ----------

fn Path(value = ".") {
  return _make(_coerce(value))
}

fn PurePath(value = ".") {
  return _make(_coerce(value))
}

fn PurePosixPath(value = ".") {
  return _make(_coerce(value))
}

fn PosixPath(value = ".") {
  return _make(_coerce(value))
}

fn cwd() {
  let current = fs.realpath(".")
  if current == nil { error("pathlib: cannot determine current directory") }
  return _make(current)
}

fn home() {
  let value = _home_string()
  if value == nil { error("pathlib: cannot determine home directory") }
  return _make(value)
}
