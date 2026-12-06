# text: library string (ditulis dalam C+, memakai substr() bawaan)

fn repeat(s, n) {
  let hasil = ""
  let i = 0
  while i < n {
    hasil = hasil + s
    i = i + 1
  }
  return hasil
}

fn reverse(s) {
  let hasil = ""
  let i = len(s) - 1
  while i >= 0 {
    hasil = hasil + substr(s, i, 1)
    i = i - 1
  }
  return hasil
}

fn is_palindrome(s) {
  return s == reverse(s)
}

fn pad_left(s, width, ch) {
  let hasil = s
  while len(hasil) < width {
    hasil = ch + hasil
  }
  return hasil
}

fn starts_with(s, prefix) {
  return substr(s, 0, len(prefix)) == prefix
}

fn ends_with(s, suffix) {
  return len(s) >= len(suffix) and substr(s, len(s) - len(suffix), len(suffix)) == suffix
}

# posisi pertama `sub` di dalam `s` (mulai dari 0), atau -1 kalau tidak ada
fn index_of(s, sub) {
  let i = 0
  while i + len(sub) <= len(s) {
    if substr(s, i, len(sub)) == sub { return i }
    i = i + 1
  }
  return -1
}

fn contains(s, sub) {
  return index_of(s, sub) != -1
}

# berapa kali `sub` muncul (tidak tumpang tindih)
fn count(s, sub) {
  if len(sub) == 0 { return 0 }
  let n = 0
  let i = 0
  while i + len(sub) <= len(s) {
    if substr(s, i, len(sub)) == sub {
      n = n + 1
      i = i + len(sub)
    } else {
      i = i + 1
    }
  }
  return n
}
