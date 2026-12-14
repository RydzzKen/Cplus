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

# spasi ASCII: space, tab, newline, carriage return, vertical tab, form feed
fn _is_space(ch) {
  return ch == " " or ch == "\t" or ch == "\n" or ch == "\r" or ch == chr(11) or ch == chr(12)
}

# buang spasi di awal dan akhir
fn trim(s) {
  let awal = 0
  let akhir = len(s)
  while awal < akhir and _is_space(substr(s, awal, 1)) {
    awal = awal + 1
  }
  while akhir > awal and _is_space(substr(s, akhir - 1, 1)) {
    akhir = akhir - 1
  }
  return substr(s, awal, akhir - awal)
}

# pecah `s` pada setiap kemunculan `sep` (pemisah tidak boleh kosong)
fn split(s, sep) {
  if len(sep) == 0 { error("text.split() requires a non-empty separator") }
  let hasil = []
  let mulai = 0
  let i = 0
  let panjang = len(sep)
  while i + panjang <= len(s) {
    if substr(s, i, panjang) == sep {
      push(hasil, substr(s, mulai, i - mulai))
      i = i + panjang
      mulai = i
    } else {
      i = i + 1
    }
  }
  push(hasil, substr(s, mulai, len(s) - mulai))
  return hasil
}

# ganti semua kemunculan `dari` dengan `ke` (dari tidak boleh kosong)
fn replace(s, dari, ke) {
  if len(dari) == 0 { error("text.replace() requires a non-empty search string") }
  let hasil = ""
  let mulai = 0
  let i = 0
  let panjang = len(dari)
  while i + panjang <= len(s) {
    if substr(s, i, panjang) == dari {
      hasil = hasil + substr(s, mulai, i - mulai) + ke
      i = i + panjang
      mulai = i
    } else {
      i = i + 1
    }
  }
  return hasil + substr(s, mulai, len(s) - mulai)
}

# true kalau `ch` satu byte lanjutan UTF-8 (0x80..0xBF)
fn _utf8_cont(ch) {
  let b = ord(ch)
  return b >= 128 and b <= 191
}

# lebar karakter UTF-8 yang valid di posisi `i`, atau 1 untuk byte tidak valid
fn _utf8_width(s, i) {
  let n = len(s)
  let b = ord(substr(s, i, 1))
  if b >= 194 and b <= 223 {
    if i + 1 < n and _utf8_cont(substr(s, i + 1, 1)) { return 2 }
  } else if b >= 224 and b <= 239 {
    if i + 2 < n {
      let b2 = ord(substr(s, i + 1, 1))
      let ok2 = b2 >= 128 and b2 <= 191
      if b == 224 { ok2 = b2 >= 160 and b2 <= 191 }
      else if b == 237 { ok2 = b2 >= 128 and b2 <= 159 }
      if ok2 and _utf8_cont(substr(s, i + 2, 1)) { return 3 }
    }
  } else if b >= 240 and b <= 244 {
    if i + 3 < n {
      let b2 = ord(substr(s, i + 1, 1))
      let ok2 = b2 >= 128 and b2 <= 191
      if b == 240 { ok2 = b2 >= 144 and b2 <= 191 }
      else if b == 244 { ok2 = b2 >= 128 and b2 <= 143 }
      if ok2 and _utf8_cont(substr(s, i + 2, 1)) and _utf8_cont(substr(s, i + 3, 1)) {
        return 4
      }
    }
  }
  return 1
}

# pecah string menjadi array karakter UTF-8. String tetap disimpan sebagai
# byte; hanya urutan UTF-8 yang valid yang digabung. Byte/urutan tidak valid
# dikembalikan satu per satu agar tidak ada data yang hilang.
fn chars(s) {
  let hasil = []
  let i = 0
  let n = len(s)
  while i < n {
    let lebar = _utf8_width(s, i)
    push(hasil, substr(s, i, lebar))
    i = i + lebar
  }
  return hasil
}
