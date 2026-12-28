# C+ Cheat Sheet

Ringkasan sintaks dan fitur C+ v2.1.1. Untuk penjelasan lebih panjang dan contoh proyek, lihat
[README utama](../README.md) dan folder [`examples/`](../examples/).

## Daftar isi

- [Jalankan C+](#jalankan-c)
- [Sintaks dasar](#sintaks-dasar)
- [Tipe nilai](#tipe-nilai)
- [String](#string)
- [Bytes, tuple, set, dan range](#bytes-tuple-set-dan-range)
- [Array dan dictionary](#array-dan-dictionary)
- [Operator](#operator)
- [Kondisi dan perulangan](#kondisi-dan-perulangan)
- [Fungsi dan closure](#fungsi-dan-closure)
- [Class dan OOP](#class-dan-oop)
- [Error: try, catch, dan finally](#error-try-catch-dan-finally)
- [Fungsi bawaan](#fungsi-bawaan)
- [Modul](#modul)
- [Library standar](#library-standar)
- [File `.env`](#file-env)
- [Menjalankan perintah shell](#menjalankan-perintah-shell)
- [Modul process](#modul-process)
- [Web server dengan net dan harbor](#web-server-dengan-net-dan-harbor)
- [HTTP dan JSON](#http-dan-json)
- [Modul regex](#modul-regex)
- [Modul uuid](#modul-uuid)
- [Modul binary](#modul-binary)
- [Modul csv](#modul-csv)
- [Modul argparse](#modul-argparse)
- [Modul compression](#modul-compression)
- [Modul logging](#modul-logging)
- [Modul crypto](#modul-crypto)
- [Modul secret](#modul-secret)
- [Modul inquirer (paket external)](#modul-inquirer-paket-external)
- [Modul cptorch (paket external)](#modul-cptorch-paket-external)
- [Modul beautifulsoup (paket external)](#modul-beautifulsoup-paket-external)
- [Modul qrcode (paket external)](#modul-qrcode-paket-external)
- [Modul validator (paket external)](#modul-validator-paket-external)
- [Modul template (paket external)](#modul-template-paket-external)
- [Modul redis (paket external)](#modul-redis-paket-external)
- [Waktu dan tanggal](#waktu-dan-tanggal)
- [Multiprocessing](#multiprocessing)
- [Threading](#threading)
- [Supervisor](#supervisor)
- [Argumen skrip](#argumen-skrip)
- [Batasan penting](#batasan-penting)

## Jalankan C+

```sh
make                             # build dari source
./cplus                          # REPL interaktif
./cplus program.cp               # jalankan file
./cplus program.cp budi 20       # jalankan file dengan argumen
./cplus -e 'print(1 + 2)'        # jalankan kode langsung
./cplus --check program.cp       # cek sintaks saja, tanpa menjalankan kode
cat program.cp | ./cplus --check-stdin program.cp
./cplus --help
./cplus --version
```

Opsi interpreter: `-e`/`--eval CODE`, `-h`/`--help`, dan `-v`/`--version`. Opsi harus ditulis
sebelum nama file.
`--check FILE` dan `--check-stdin NAME` hanya mem-parse sintaks; keduanya tidak menjalankan kode.
Pemeriksaan ini belum mendeteksi error runtime atau memastikan modul yang di-import tersedia.

Installer source tersedia di root repo:

```sh
sh install.sh                    # pasang ke $HOME/.local (Linux)
sh install.sh --prefix /lokasi   # pilih prefix sendiri
sh install.sh --tag v1.2      # pasang tag rilis tertentu
```

Di Termux, siapkan compiler dan alat build (mis. `pkg install clang make tar curl`); installer
memakai `$PREFIX`. Untuk pembaruan runtime setelah terpasang:

```sh
cplus upgrade --check   # 0 = terbaru, 1 = ada update, 2 = gagal cek
cplus upgrade           # binary release (Linux x86_64/aarch64)
cplus upgrade --yes     # lewati konfirmasi (otomatis saat bukan terminal)
cplus upgrade --source  # paksa build dari source
cplus upgrade --quiet   # hanya baris hasil akhir
cplus upgrade --no-color  # matikan warna ANSI
```

`cplus upgrade` memperbarui interpreter; `cplus update` hanya memperbarui modul registry.
Jika sudah terbaru, tidak ada yang dipasang (`--force` memasang ulang). Jalur binary release
tidak menjalankan `make`; `--source`/fallback mengunduh arsip source lalu membangunnya dengan
`make` dan memasang binary/library secara atomik. Progres ditampilkan per langkah, dengan
durasi build dan path log; build yang gagal menampilkan ringkasan error. Warna mengikuti
terminal (bisa dipaksa dengan `--color=always|never` atau `--no-color`), dan `--quiet` hanya
mencetak baris hasil akhir.
Dari source checkout, pemasangan manual juga bisa dilakukan dengan
`make install PREFIX="$HOME/.local"`.

## Sintaks dasar

```cplus
# Komentar dimulai dengan #
let nama = "Dunia"
let jumlah = 3

jumlah = jumlah + 1               # variabel harus dibuat dengan let lebih dulu
jumlah += 1                       # sama dengan jumlah = jumlah + 1
print("Halo, ${nama}!")
```

- Nama variabel membedakan huruf besar/kecil; huruf, angka, dan `_` dapat dipakai (karakter pertama
  bukan angka).
- `__FILE__` berisi path absolut file sumber yang sedang dieksekusi. Di dalam modul nilainya path
  modul tersebut; di REPL `<repl>`, dan dengan `-e` `<command line>`.
- Operator assignment majemuk `+=`, `-=`, `*=`, `/=`, `%=` berfungsi untuk variabel, indeks array,
  dan member/key dictionary (mis. `PORT += 1`, `a[i] *= 2`, `d.k -= 1`); operator dasarnya sama
  persis dengan operator biner biasa, termasuk overflow integer dan bagi-nol.
- Baris baru atau `;` memisahkan pernyataan. Blok kode ditulis dengan `{ ... }`.
- Gunakan koma untuk memisahkan argumen fungsi atau elemen koleksi.

## Tipe nilai

| Tipe | Contoh |
|---|---|
| Integer 64-bit | `0`, `42`, `-7` |
| Float 64-bit | `3.14`, `1.5e2` |
| String | `"halo"`, `'halo'` |
| Bytes | `b"halo\x00"`, `bytes([65, 0])` |
| Boolean | `true`, `false` |
| Nilai kosong | `nil` |
| Array | `[1, "dua", true]` |
| Dictionary | `{"nama": "Ayu", "aktif": true}` |
| Tuple | `(1, "dua")`, `(1,)`, `()` |
| Set | `set([1, 2, 2, 3])` |
| Range | `range(1, 10, 2)` |
| Fungsi | `fn(x) { return x * 2 }` |
| Task | `let t = async fn() { return 42 }()` |
| Class / instance | `class A { ... }`, `A(...)`; `type(A)` = `"class"`, `type(A())` = `"A"` |
| Property | `property(getter [, setter])`; `type(A.prop)` = `"property"` |

Kondisi memakai truthiness: `false`, `nil`, angka nol, string/bytes kosong, dan
array/dictionary/tuple/set/range kosong dianggap salah; instance dengan hook `__len__` memakai
hasil hook itu; nilai lainnya dianggap benar. `and` dan
`or` melakukan short-circuit dan mengembalikan salah satu operand, sehingga bisa dipakai untuk
nilai default:

```cplus
let nama_tampil = nama or "Anonim"
```

## String

String memakai tanda kutip ganda atau tunggal; keduanya setara dan mendukung interpolasi `${...}`.
Pilih jenis kutip yang membuat isi string tidak perlu di-escape:

```cplus
let nama = "Ayu"
let skor = 95
print("Halo ${nama}, skor: ${skor + 1}")
print('Halo ${nama}, skor: ${skor + 1}')   # hasilnya sama
print("Harga: $$5")               # $$ menghasilkan $
print('dia "hebat"')              # kutip ganda tanpa escape
print("it's fine")                # kutip tunggal tanpa escape
print("\u00e9")                   # é (unicode 4 digit)
print("\x1b[31mmerah\x1b[0m")    # hex byte: ESC untuk warna ANSI
print("\033[92mgreen\033[0m")     # oktal byte: ESC untuk warna ANSI

let paragraf = "baris satu
baris dua"                        # string boleh multi-baris
```

Escape yang didukung: `\"`, `\'`, `\\`, `\n`, `\t`, `\r`, `\$`, `\xNN` (satu byte hex), `\ooo`
(1–3 digit oktal, maksimum `\377`), dan `\uXXXX` (satu karakter Unicode, ditulis UTF-8; pasangan
surrogate seperti `\uD83D\uDE00` juga jalan).
Escape lain dibiarkan apa adanya, termasuk `\x`/`\u` yang tidak diikuti digit hex cukup.
Literal string biasa menolak NUL (`\0`, `\x00`, `\000`, dan `\u0000`); gunakan literal `bytes`
(`b"..."`) atau nilai `bytes` runtime untuk data biner.
String multi-baris menyimpan baris baru apa adanya; indentasi tidak dibuang.

Di dalam `${...}`, string bersarang boleh memakai kutip yang sama dengan kutip luar, mis.
`"${len("abc")}"`, dan boleh berisi `}`. Literal dict di dalam ekspresi `${...}` belum didukung;
hitung dulu dan simpan hasilnya ke variabel.

Operator `+` menyambung string jika salah satu operand adalah string:

```cplus
print("PORT=" + 3000)
```

## Bytes, tuple, set, dan range

```cplus
let data = b"Halo\x00\xff"         # literal bytes, boleh berisi byte NUL
print(type(data), len(data), data[0], data[-1])  # bytes 6 72 255

let gabung = data + b"!"           # gabung bytes
let ulang = b"ab" * 3              # b"ababab"
let nol = bytes(4)                 # 4 byte NUL
let dari_array = bytes([65, 0, 66, 255])

let t = (1, "dua", b"tiga")        # tuple
let satu = (1,)                    # tuple satu elemen
let kosong_t = ()                  # tuple kosong
let t2 = tuple([1, 2])             # tuple dari iterable

let s = set([1, 2, 2, 3])          # set; duplikat diabaikan
s.add(4)
s.remove(2)
s.discard(99)
print(3 in s, 9 not in s, s.contains(4), len(s))

let r = range(1, 10, 2)            # range: 1, 3, 5, 7, 9
print(r[0], r[-1], len(r), 5 in r)
```

- Literal `bytes` memakai awalan `b` sebelum kutip (`b"..."` atau `b'...'`). Tidak ada
  interpolasi `${...}` di dalamnya; escape string didukung dan byte NUL (`\0`, `\000`, `\x00`,
  `\u0000`) diperbolehkan. Literal string biasa tetap menolak NUL.
- `bytes` immutable: indeks dan iterasi menghasilkan angka byte `0..255`, `len(b)` adalah jumlah
  byte, indeks negatif didukung, dan `b` boleh digabung (`+`) atau diulang (`*`) dengan angka.
  `bytes(...)` menerima string/bytes (menyalin byte mentah), angka panjang (membuat sekian byte NUL),
  atau array/tuple/set/range berisi angka `0..255`.
- `tuple` immutable: literal `()`, `(nilai,)`, `(a, b, ...)` dan konstruktor `tuple(iterable)`.
  Indeks, indeks negatif, dan iterasi didukung; `+` menggabungkan tuple dan `*` mengulangnya.
- `set` mutable dan memakai semantik referensi seperti array/dictionary. Buat dengan `set()` atau
  `set(iterable)` (tidak ada literal `{...}` untuk set). Elemen harus hashable: `nil`, boolean,
  angka, float, string, bytes, range, tuple yang seluruh elemennya hashable, atau instance class
  yang memiliki hook `__hash__`. Metode/global:
  `s.add(v)` / `add(s, v)`, `s.remove(v)` / `remove(s, v)` (error kalau absen),
  `s.discard(v)` / `discard(s, v)`, dan `s.contains(v)` / `contains(s, v)`.
- `range(stop)`, `range(start, stop)`, dan `range(start, stop, step)` menghasilkan nilai `range`
  kelas satu, bukan hanya sintaks `for`. `step` tidak boleh nol; `stop` eksklusif. Nilai range
  immutable, mendukung `len`, indeks (termasuk negatif), iterasi, dan membership `in`.
- `==`/`!=` untuk `bytes`/`tuple` membandingkan isi secara struktural; `set` membandingkan
  keanggotaan tanpa memperhatikan urutan; `range` membandingkan `start`, `stop`, dan `step`.
  `array`/`dictionary` tetap membandingkan identitas referensi. `bytes` dan `string` adalah tipe
  berbeda sehingga `b"abc" == "abc"` bernilai `false`; konversi eksplisit dengan `bytes("abc")`
  atau `str(b"abc")`.
- `in`/`not in` bekerja untuk array, tuple, set, dictionary (key string/bytes), string/bytes
  (substring dengan tipe yang sama), bytes (angka byte atau substring bytes), dan range (angka).
  `for ... in` juga menerima bytes (menghasilkan angka byte), tuple/set (nilai), dan range (angka).

## Array dan dictionary

```cplus
let angka = [10, 20, 30]
print(angka[0])                   # indeks dimulai dari 0
angka[1] = 25

let user = {"nama": "Ayu", "aktif": true}
print(user["nama"])
print(user.nama)                  # akses key sederhana
user["umur"] = 16                 # boleh menambah key
user.aktif = false
```

- Key dictionary berupa string atau bytes; keduanya tipe berbeda (`"a"` bukan `b"a"`). Pakai
  `dict["key"]` atau `dict[b"key"]` untuk semua nama key; notasi titik hanya cocok untuk key yang
  merupakan identifier string.
- Key dictionary yang tidak ada dan indeks array/tuple/bytes/range di luar batas menghasilkan `nil`.
- Assignment array hanya bisa mengganti indeks yang sudah ada; bytes/tuple/range immutable.
- `len(...)` menerima string, bytes, array, dictionary, tuple, set, dan range.
- Array/dictionary/set yang disimpan ke variabel lain menunjuk koleksi yang sama; perubahan elemen
  terlihat melalui referensi lain tersebut.

## Operator

Prioritas dari tinggi ke rendah:

| Operator | Arti |
|---|---|
| `f(...)`, `a[i]`, `a.nama`, `-x` | pemanggilan, indeks, member, negasi |
| `*`, `/`, `%` | kali (termasuk mengulang bytes/tuple), bagi, sisa bagi |
| `+`, `-` | tambah/gabung string, bytes, tuple; kurang |
| `<`, `>`, `<=`, `>=`, `==`, `!=`, `in`, `not in` | perbandingan dan membership |
| `not` | negasi boolean |
| `and` | AND short-circuit |
| `or` | OR short-circuit |

- Operasi angka menerima integer dan float. Jika salah satu operand aritmetika adalah float, hasilnya
  float.
- Pembagian dua integer menghasilkan integer dan dibulatkan ke arah nol: `7 / 2` menghasilkan `3`;
  gunakan `7 / 2.0` untuk hasil float.
- `%` hanya menerima integer. Pembagian atau modulo dengan nol menghasilkan error.
- `+` menyambung string jika salah satu operand string, menyambung `bytes` dengan `bytes`, dan
  menggabungkan `tuple` dengan `tuple`; `*` mengulang `bytes`/`tuple` dengan angka.
- `==` dan `!=` dapat membandingkan nilai dari semua tipe. `bytes`, `tuple`, `set`, dan `range`
  dibandingkan berdasarkan isi/nilai; `array`/`dictionary` berdasarkan referensi. Tidak ada operator
  pangkat; gunakan `math.pow(a, b)`.
- `in`/`not in` memeriksa keanggotaan pada array, tuple, set, dictionary (key), string/bytes
  (substring), bytes (angka byte atau substring bytes), dan range (angka). Tipe anggota yang tidak
  cocok menghasilkan `false`, misalnya `1 in "abc"` atau `"a" in b"abc"`.

## Kondisi dan perulangan

```cplus
if skor >= 90 {
  print("A")
} else if skor >= 80 {
  print("B")
} else {
  print("Perlu latihan")
}

let i = 0
while i < 3 {
  print(i)
  i = i + 1
}

for n in range(5) {              # 0, 1, 2, 3, 4
  print(n)
}
for n in range(2, 6) {           # 2, 3, 4, 5
  print(n)
}
for n in range(10, 0, -3) {       # 10, 7, 4, 1
  print(n)
}

let lagu = ["intro", "reff", "outro"]
for bagian in lagu {
  print(bagian)
}
for kunci in harga {              # key dictionary (urutan insertion)
  print(kunci, harga[kunci])
}
for huruf in "halo" {             # string 1-byte per iterasi
  print(huruf)
}
for nomor in b"AB" { print(nomor) }  # 65, 66 (angka byte)
for nilai in (1, "dua") { print(nilai) }
for nilai in set([1, 2]) { print(nilai) }
let r = range(1, 10, 2)            # nilai range bisa disimpan
print(len(r), r[0], r[-1], 5 in r) # 5 1 9 true
```

`range(stop)`, `range(start, stop)`, dan `range(start, stop, step)` menghasilkan nilai range kelas
satu yang bisa disimpan atau langsung dipakai di `for`; `stop` tidak ikut dan `step` tidak boleh
nol. Gunakan `break` untuk keluar dari loop dan `continue` untuk lanjut ke iterasi berikutnya.
`for nama in array` mengiterasi setiap nilai array; `for nama in dictionary` mengiterasi key dalam
urutan insertion (snapshot yang diambil sebelum loop mulai); `for nama in string` mengiterasi satu
byte per langkah sebagai string 1 karakter; `for nama in bytes` menghasilkan angka byte `0..255`;
`for nama in tuple`/`set` menghasilkan nilai elemen; `for nama in range` menghasilkan angka.

## Fungsi dan closure

```cplus
fn tambah(a, b) {
  return a + b
}

fn buat_pengali(faktor) {
  return fn(nilai) {
    return nilai * faktor
  }
}

fn sapa(nama, awalan = "Halo") {
  return awalan + ", " + nama
}

let kali3 = buat_pengali(3)
print(tambah(2, 4))               # 6
print(kali3(5))                   # 15
print(sapa("Ayu"), sapa("Budi", "Hai"))
```

- Fungsi dibuat dengan `fn nama(parameter, ...) { ... }`; fungsi anonim juga dapat ditulis sebagai
  `fn(parameter, ...) { ... }`.
- `async fn` (termasuk fungsi anonim `async fn(...) { ... }`) menjadwalkan coroutine saat dipanggil
  dan mengembalikan `task`. Gunakan operator prefix `await task` untuk mengambil hasilnya; task dapat
  di-`await` berulang. Error task yang tidak ditangkap dilempar saat `await` dan bisa ditangani dengan
  `try/catch`. `spawn(fn, arg, ...)` menjadwalkan fungsi biasa. `await` atas nilai non-task langsung
  mengembalikan nilai tersebut.
- Parameter terakhir dan seterusnya boleh punya nilai default, misalnya `fn f(a, b = 2)`.
  Ekspresi default dihitung saat fungsi dipanggil dan dapat memakai parameter sebelumnya.
- Jumlah argumen harus berada di antara jumlah parameter wajib dan jumlah seluruh parameter.
- `return` tanpa nilai menghasilkan `nil`.
- Fungsi bawaan global dapat dipakai sebagai nilai: `let f = len`, diteruskan ke fungsi lain,
  disimpan di array/dictionary, dan dibandingkan (`type(len)` → `"function"`,
  `len == len` → `true`). Nama yang didefinisikan user mengalahkan builtin. Fungsi modul native
  (mis. `json.parse`) tetap hanya bisa dipanggil langsung.
- Closure mengingat variabel dari scope tempat fungsi dibuat.

## Class dan OOP

```cplus
class Hewan {
  fn __init__(self, nama, suara = "...") {
    self.nama = nama
    self.suara = suara
  }
  fn bicara(self) { return self.nama + ":" + self.suara }
  async fn tunggu(self) { return self.nama }
}

class Kucing extends Hewan {
  fn __init__(self, nama) { super.__init__(nama, "meong") }
  fn bicara(self) { return super.bicara() + "!" }
}

let k = Kucing("Mimi")
print(k.bicara())             # Mimi:meong!
let f = k.bicara              # bound method: self otomatis
let u = Kucing.bicara         # unbound method: self eksplisit
print(f(), u(k))              # Mimi:meong! Mimi:meong!
print(type(k), type(Kucing))  # Kucing class
print(k, Kucing, k.bicara)    # <instance Kucing> <class Kucing> <bound method Kucing.bicara>
print(await k.tunggu())       # Mimi
```

```cplus
class Suhu {
  _c = 0
  skala = "C"
  static jumlah = 0
  static fn buat(c) { Suhu.jumlah = Suhu.jumlah + 1; return Suhu(c) }
  c = property(fn(self) { return self._c }, fn(self, v) { self._c = v })
  f = property(fn(self) { return self._c * 2 })
  fn __init__(self, c = 0) { self._c = c }
  fn __str__(self) { return str(self.c) + self.skala }
  fn __add__(self, lain) { return Suhu(self.c + lain.c) }
  fn __eq__(self, lain) { return isinstance(lain, Suhu) and self.c == lain.c }
  fn __hash__(self) { return self.c }
  fn __len__(self) { return self.c }
  fn __iter__(self) { return [self._c, self._c * 2] }
}

let a = Suhu.buat(3)
let b = Suhu(3)
a.c = 4
print(a, a.f, Suhu.jumlah)       # 4C 8 1
print(a == Suhu(4), a + b)       # true 7C
print(len(a), a in [Suhu(4)])    # 4 true
```

- `class Nama [extends Parent] { ... }` hanya di level top-level; parent boleh nama class atau
  member modul (mis. `extends lib.Dasar`). Body boleh berisi `fn`, `async fn`, `static fn`,
  `static async fn`, field default `nama = expr`, dan class attribute `static nama = expr`.
  Nama member harus unik; `static` tetap contextual sehingga `static = expr` adalah field bernama
  `static`; `static __init__` ditolak.
- `self` wajib menjadi parameter pertama setiap method non-static. Method bisa punya default/kwargs
  dan `async`; `__init__` sinkron, dipanggil otomatis oleh `Nama(...)`, dan harus mengembalikan
  `nil`. Method static tidak menerima `self` implisit dan dapat dipanggil lewat class atau instance.
- Field default dievaluasi saat deklarasi class lalu di-deep-clone untuk tiap instance sehingga
  nilai mutable tidak berbagi referensi antar-instance. Inheritance diterapkan dari parent ke child
  dengan deklarasi child menang; method atau class attribute child menghapus field default warisan
  dengan nama sama. `Kelas.nama = nilai` mengubah/menambah class attribute pada class itu tanpa
  memutasi parent.
- Membaca `obj.x` mencari field instance → class attribute/property → method class/parent →
  `__getattr__` → error. Menulis `obj.x = nilai` memanggil `__setattr__` bila ada; tanpa hook itu
  property setter pada rantai parent dipanggil lebih dulu, lalu field ditulis. Property tanpa setter
  error. `raw_setattr(obj, "x", v)` menulis field langsung tanpa `__setattr__` atau setter property.
- `property(getter [, setter])` menyimpan descriptor class dengan getter `(self)` dan opsional
  setter `(self, nilai)` yang keduanya harus callable. Descriptor bukan field default;
  `type(Kelas.prop)` adalah `"property"`.
- Akses method lewat instance menghasilkan bound method; lewat class menghasilkan unbound method.
  `super.member` mencari mulai parent defining class dan menangani method (tetap mengikat `self`),
  method static, class attribute, dan property getter.
- Hook instance: `__init__`, `__getattr__`, `__setattr__`, `__len__`, `__getindex__`,
  `__setindex__`, `__enter__`, `__exit__`. `with` memanggil `__exit__(self, err)` dengan `nil` atau
  pesan error (sama seperti dictionary).
- Hook teks/operator: `__str__` (wajib string; dipakai `print`, `str`, interpolasi, penggabungan
  string, dan cetak koleksi bertingkat), `__eq__`/`__ne__`/`__hash__` (hash wajib angka), operator
  `+`, `-`, `*`, `/`, `%` dan `<`, `<=`, `>`, `>=` lewat `__add__`, `__sub__`, `__mul__`,
  `__truediv__`, `__mod__`, `__lt__`, `__le__`, `__gt__`, `__ge__` beserta reverse `__r...__`.
  `__iter__` dipakai `for`/iterasi; `__len__` juga menentukan truthiness instance (wajib angka).
  Kesamaan struktural/membership tuple dan set memanggil hook elemen instance.
- Profil objek: `type(instance)` = nama class, `type(class)` = `"class"`, `type(bound method)` =
  `"function"`, `type(property)` = `"property"`. `isinstance(x, Kelas)` memeriksa instance termasuk
  subclass dan argumen kedua wajib class; `classof(x)` mengembalikan class instance atau class itu
  sendiri, `nil` untuk nilai lain. Instance/class/bound method/property memakai `==` identitas
  (kecuali instance dengan `__eq__`), dan instance hanya hashable bila punya `__hash__`.
- Instance/class/bound method/property tidak bisa di-JSON, CSV, atau di-marshal multiprocessing.
  Privasi member hanya konvensi `_nama`; batas API modul tetap lewat `export` (`export class`
  didukung).

## Error: try, catch, dan finally

```cplus
try {
  print(10 / 0)
} catch e {
  print("Terjadi error: ${e}")
} finally {
  print("selesai")
}
```

`e` berisi pesan error sebagai string. `try/catch` menangani error saat program berjalan; parse error
karena sintaks salah tidak dapat ditangkap. Error di dalam blok `catch` juga tidak ditangkap oleh
`try` yang sama.

`try` harus diikuti `catch`, `finally`, atau keduanya:

```cplus
try {
  print("coba")
} finally {
  print("selalu jalan")
}
```

- `finally` selalu dijalankan: saat sukses, saat error tertangkap, saat error tidak tertangkap,
  dan saat `return`/`break`/`continue` keluar dari blok `try` atau `catch`.
- Error di dalam `finally` menggantikan error/alur sebelumnya.
- `return`, `break`, atau `continue` yang lolos keluar dari `finally` adalah error.
- `exit([code])` menghentikan program dengan kode status 0–255 (default `0`). Blok `finally`
  tetap dijalankan, tetapi `exit` **tidak** dapat ditangkap `catch`.
- `error(pesan)` melempar error runtime dengan pesan `pesan` (harus string). Error ini dapat
  ditangkap `try/catch` dan dipakai untuk menandai kegagalan child supervisor.
- `Ctrl+C` (SIGINT) melempar error `"KeyboardInterrupt"` yang dapat ditangkap `try/catch`:

  ```cplus
  try {
    while true { }
  } catch err {
    if err == "KeyboardInterrupt" { print("berhenti") }
  }
  ```

  Bila tidak ditangkap, program berhenti dengan status `130`. Interupsi hanya diperiksa di
  titik kooperatif (akhir statement, kepala loop, `park`/`sleep`); panggilan native yang
  panjang (mis. `http.get`) baru berhenti setelah selesai.

## Fungsi bawaan

| Fungsi | Kegunaan |
|---|---|
| `print(a, b, ...)` | Cetak nilai dipisah spasi, lalu baris baru; bytes ditulis sebagai byte mentah |
| `input()` / `input(prompt)` | Baca satu baris string; `nil` jika input berakhir |
| `int(x)` | Ubah ke integer; `nil` jika tidak bisa |
| `float(x)` | Ubah angka/string desimal ke float; `nil` jika tidak bisa |
| `str(x)` | Ubah nilai ke string; untuk bytes menyalin byte mentah apa adanya |
| `type(x)` | Nama tipe: `number`, `float`, `string`, `bytes`, `boolean`, `nil`, `array`, `dictionary`, `tuple`, `set`, `range`, `function`, `task`, `class`, `property`, nama class untuk instance, atau `module` |
| `property(getter [, setter])` | Buat descriptor properti dari getter `(self)` dan opsional setter `(self, nilai)` |
| `isinstance(x, Kelas)` | `true` bila `x` instance `Kelas` atau subclass-nya; argumen kedua wajib class |
| `classof(x)` | Class dari instance atau class itu sendiri; `nil` untuk nilai lain |
| `spawn(fn, ...)` | Jadwalkan fungsi biasa atau bound method sebagai coroutine; hasilnya `task` |
| `raw_setattr(obj, nama, nilai)` | Tulis field instance tanpa memanggil `__setattr__` atau setter property; error bila bukan instance |
| `len(x)` | Panjang string/bytes, jumlah elemen array/tuple/set, jumlah key dictionary, jumlah angka range, atau hasil hook `__len__` instance |
| `substr(s, mulai, jumlah)` | Ambil potongan string atau bytes; indeks mulai dari 0 |
| `push(array, nilai)` | Tambah `nilai` di akhir array |
| `keys(dictionary)` | Array berisi nama-nama key (string atau bytes) |
| `chr(n)` | Satu byte `n` (0..255) sebagai string; `chr(0)` adalah byte NUL |
| `ord(s)` | Nilai byte pertama `s` (0..255); `nil` jika kosong/bukan string/bytes |
| `bytes([nilai])` | Buat bytes dari string/bytes, angka panjang, atau iterable angka `0..255` |
| `tuple([iterable])` | Buat tuple dari iterable |
| `set([iterable])` | Buat set unik dari elemen hashable |
| `range(...)` | Nilai range: `range(stop)`, `range(start, stop)`, atau `range(start, stop, step)` |
| `add(set, v)` / `remove(set, v)` / `discard(set, v)` / `contains(koleksi, v)` | Mutasi set dan cek membership (`in`) |
| `argc()` | Jumlah argumen skrip |
| `arg(i)` | Argumen ke-`i` sebagai string; indeks mulai dari 0, `nil` jika tidak ada |
| `exit([code])` | Akhiri program dengan kode status 0–255 (default `0`); `finally` tetap jalan, `catch` tidak menangkapnya |
| `error(pesan)` | Lempar error runtime yang dapat ditangkap `try/catch` |

## Modul

```cplus
import "math"                    # library standar
import "geometri"                # modules/geometri.cp di samping skrip utama
import "./helper.cp"             # path relatif ke file yang melakukan import

print(math.sqrt(25))
```

Satu file `.cp` adalah satu modul. Deklarasi `let` dan `fn` di tingkat atas dapat diakses melalui
nama modul.

Gunakan `export` pada deklarasi top-level untuk menandai antarmuka publik modul:

```cplus
# modules/geometri.cp
let pi = 3.14159

fn normalisasi(x) { return x }

export fn luas_lingkaran(r) {
  return pi * r * r
}

export let versi = 1
export async fn ambil_versi() { return versi }
export class Lingkaran {
  fn __init__(self, r) { self.r = r }
  fn luas(self) { return luas_lingkaran(self.r) }
}
```

Jika modul memiliki minimal satu deklarasi `export`, modul menjadi *strict*: hanya nama yang
diekspor yang dapat diakses lewat `geometri.luas_lingkaran` maupun `from "geometri" use ...`;
akses ke nama lain menghasilkan error. Modul lama tanpa `export` tetap terbuka seperti
sebelumnya. `export` hanya boleh di level top-level dan bersifat contextual keyword, sehingga nama
variabel biasa `export` tetap sah. Modul native tidak terpengaruh aturan ini.

Paket multi-file (opsional) memakai folder dengan entry `__init__.cp`:

```text
modules/
  textkit/
    __init__.cp
    case.cp
    slug.cp
```

```cplus
import "textkit"                 # modules/textkit/__init__.cp
import "textkit.case"            # modules/textkit/case.cp (submodul)

from "textkit.case" use title_case
from "textkit.slug" use slugify as s
from "./helper.cp" use hitung
from "textkit.case" use title_case, snake_case as snake
```

`from "spec" use Nama [as Alias] [, Nama2 [as Alias2] ...]` hanya mengikat simbol yang diminta. Jika simbol tidak ada, error-nya
jelas, mis. `module "textkit.case" has no symbol "title_case"`. `from`, `use`, dan `as` adalah keyword
kontekstual (nama variabel biasa tetap bisa dipakai).

Modul dimuat satu kali walaupun di-import berkali-kali. Import submodul tidak otomatis mengeksekusi
`__init__.cp` parent. Import absolut, segmen path `..`, dan import melingkar ditolak.

Library standar dicari di `$CPLUS_HOME/lib`, `lib/` di samping binary, lalu
`<PREFIX>/share/cplus/lib`. Modul proyek dicari di folder `modules/` di samping skrip utama; modul
pengguna dari registry dipasang di `~/.local/share/cplus/modules/`.

Modul registry dipasang berdasarkan nama:

```sh
cplus install float_utils
cplus install modul1 modul2 modul3
cplus install --no-deps redis    # jangan auto-install dependency
```

Satu perintah dapat menerima beberapa nama modul. `cplus install` otomatis memasang dependency
registry yang belum ada secara rekursif (dependency lebih dulu), memvalidasi constraint versinya,
dan menolak siklus dependency; dependency terpasang yang versinya tidak cocok tidak di-upgrade
otomatis (gagal dengan saran `cplus update`). `cplus show MODUL` menampilkan metadata lokal
termasuk `Requires-Cplus` dan `Dependencies` bila tersedia. Setelah dipasang, pakai seperti modul
lain: `import "float_utils"` atau `from "pkg.sub" use Nama`.

Paket dengan `"app": true` di registry juga mendapat launcher di `~/.local/bin/<nama>`:

```sh
cplus install bytemark
bytemark foto.png --read-meta
```

Launcher memakai `#!/usr/bin/env cplus` dan `import "bytemark"`. `cplus update` me-refresh launcher;
`cplus uninstall` hanya menghapus launcher yang ditandai `# cplus-app-launcher: <nama>`. File asing
dengan nama sama tidak ditimpa. Tambahkan `~/.local/bin` ke `PATH` agar command bisa dipanggil
langsung. Di Termux launcher dipasang di `$PREFIX/bin` (sudah ada di `PATH`); `CPLUS_BIN_DIR` bisa
menimpa lokasi ini.

## Library standar

### `math`

```cplus
import "math"
print(math.abs(-4), math.max(2, 7), math.min(2, 7))
print(math.pow(2, 5), math.factorial(5))
```

Fungsi: `abs(x)`, `max(a,b)`, `min(a,b)`, `pow(base,exp)`, `factorial(n)`, `gcd(a,b)`,
`lcm(a,b)`, `sign(x)`, `clamp(x,lo,hi)`, `is_even(n)`, `is_odd(n)`, `sqrt(n)`, `is_prime(n)`,
dan `fib(n)`. `sqrt` menghasilkan akar bulat yang dibulatkan ke bawah (`nil` untuk input negatif).

### `text`

Fungsi: `repeat(s,n)`, `reverse(s)`, `is_palindrome(s)`, `pad_left(s,width,ch)`,
`starts_with(s,prefix)`, `ends_with(s,suffix)`, `index_of(s,sub)`, `contains(s,sub)`,
`count(s,sub)`, `trim(s)`, `split(s,sep)`, `replace(s,dari,ke)`, dan `chars(s)`. `index_of`
menghasilkan `-1` jika tidak ditemukan; `count` menghitung kemunculan yang tidak tumpang tindih.
`trim` membuang spasi di kedua ujung; `split` memecah pada setiap `sep` (pemisah kosong adalah
error); `replace` mengganti semua kemunculan `dari` (pencarian kosong adalah error). `chars`
memecah string menjadi array karakter UTF-8; urutan byte yang tidak valid dikembalikan satu per satu.

### `pathlib`

Path POSIX berbasis objek. Path bersifat immutable: operasi pengubah mengembalikan objek baru.

```cplus
import "pathlib"

let p = pathlib.Path("docs/panduan.txt")
print(p.name, p.stem, p.suffix)          # panduan.txt panduan .txt
print(p.parent.str(), p.parts[1])         # docs panduan.txt
print(p.with_suffix(".md").str())         # docs/panduan.md
print(p.exists())
```

- Pembuatan: `Path(nilai)`, `PurePath`, `PurePosixPath`, `PosixPath`, `cwd()`, dan `home()`.
  Nilai boleh string atau objek Path. C+ tidak memisahkan kelas pure dan konkret, jadi semua
  konstruktor menghasilkan objek Path yang sama.
- Atribut: `name`, `stem`, `suffix`, `suffixes`, `parts`, `anchor`, `root`, `drive`, dan `parent`.
- Manipulasi: `str()`, `as_posix()`, `is_absolute()`, `joinpath(...)`, `with_name()`,
  `with_suffix()`, `with_stem()`, `relative_to()`, `is_relative_to()`, `resolve()`, `absolute()`,
  `expanduser()`, dan `as_uri()`.
- Filesystem: `exists()`, `is_file()`, `is_dir()`, `is_symlink()`, `stat()`, `read_text()`,
  `write_text()`, `read_bytes()`, `write_bytes()`, `iterdir()`, `glob()`, `rglob()`, `match()`,
  `mkdir(parents, exist_ok)`, `rmdir()`, `unlink(missing_ok)`, `rename()`, `replace()`, dan
  `touch(exist_ok)`.
- `read_text()` mengembalikan isi file sebagai string; `read_bytes()` mengembalikan `bytes`.
  `write_text(data)` mewajibkan string, sedangkan `write_bytes(data)` menerima `bytes` atau string.
- `glob`/`rglob` mendukung `*`, `?`, `[...]`, dan `**`. Penelusuran `**` tidak menuruni symlink
  direktori agar tidak berputar. Hasil `iterdir`, `glob`, dan `rglob` diurutkan.
- `resolve()` menyelesaikan symlink melalui filesystem; bila path belum ada dan `strict` bernilai
  `false`, path diselesaikan secara leksikal. `as_uri()` memerlukan path absolut.
- `mkdir(parents, exist_ok)` dan `unlink(missing_ok)` memakai argumen boolean opsional. Operasi
  yang tidak valid (misalnya `with_suffix("gz")` atau `relative_to()` yang bukan subpath)
  menghasilkan error.
- Segmen `..` dipertahankan pada operasi path biasa dan baru diselesaikan oleh `resolve()`.

### `itertools`

Operasi urutan, kombinatorika, dan iterator. Operasi berhingga mengembalikan array; operasi tak
hingga mengembalikan objek iterator dengan method `next()`, `take(n)`, `to_array(limit)`, dan
`done()`.

```cplus
import "itertools"

print(itertools.chain([1, 2], [3, 4]))
print(itertools.combinations([1, 2, 3], 2))
let c = itertools.count(10, 5)
print(c.next(), c.take(3))
```

- Urutan: `chain(a, b, c, d)`, `chain_from_iterable(arrays)`, `compress(data, selectors)`,
  `dropwhile(pred, items)`, `takewhile(pred, items)`, `filterfalse(pred, items)`,
  `islice(items, start, stop, step)`, `pairwise(items)`, `enumerate(items, start)`,
  `batched(items, size)`, `starmap(fn, rows)`, `accumulate(items, fn, initial)`, dan
  `groupby(items, keyfn)`.
- Penggabungan: `zip(a, b, c, d)` dan `zip_longest(a, b, c, d, fill)`.
- Kombinatorika: `product(arrays, repeat)`, `permutations(items, r)`, `combinations(items, r)`, dan
  `combinations_with_replacement(items, r)`.
- Tak hingga: `count(start, step)`, `cycle(items)`, dan `repeat(value)`.
  `repeat(value, times)` mengembalikan array berhingga.
- `next()` mengembalikan nilai berikutnya atau `nil` saat habis; gunakan `done()` untuk membedakan
  nilai `nil` yang sah. `take(n)` dan `to_array(limit)` memajukan iterator dan mengembalikan array
  berisi paling banyak `n`/`limit` nilai.
- `groupby` mengelompokkan kemunculan yang berurutan. `starmap` mendukung baris berisi 0 sampai 4
  nilai. `product` menerima array dari array; `repeat` pada `product` mengulang daftar input.
- Argumen yang tidak valid (bukan array, jumlah negatif, langkah nol, atau `r` negatif) menghasilkan
  error.

## File `.env`

Contoh isi file `.env`:

```dotenv
PORT=3000
API_KEY="rahasia"
```

```cplus
import "env"
let config = env.load(".env")
let port = int(config.PORT)
let api_key = config["API_KEY"]
```

`env.load(path)` membaca file `.env` (bukan environment shell) dan mengembalikan dictionary;
`env.try_load(path)` mengembalikan `nil` jika file tidak dapat dibuka. Nilai selalu dibaca sebagai
string—misalnya `PORT=3000` menjadi `"3000"`—jadi konversikan secara eksplisit dengan `int(...)`
bila dibutuhkan sebagai angka.

Baris kosong dan komentar `#` dilewati. Format `export KEY=value`, spasi di sekitar `=`, dan nilai
berpetik tunggal/ganda didukung. Escape di dalam nilai berpetik tidak diurai. Jangan commit file
`.env` yang berisi rahasia ke repository publik.

## Menjalankan perintah shell

```cplus
import "shell"

let r = shell.run("printf 'halo\\n'")
print(r.out)                 # halo
print(r.status, r.ok)        # 0 true

let gagal = shell.run("ls /tidak/ada")
if not gagal.ok {
  print(gagal.status)        # 2
  print(gagal.err)           # pesan dari perintah
}

let status = shell.exec("echo output langsung")
print(status)                 # exit code (0)

print(shell.which("git"))    # path absolut, atau nil
```

- `shell.run(cmd, timeout_ms = 0)` menjalankan `cmd` lewat `/bin/sh -c`, jadi pipe (`|`), redirect (`>`), `&&`, dan
  ekspansi variabel shell bisa dipakai. Bila `timeout_ms > 0`, perintah dibunuh setelah
  batas waktu itu habis dan `shell.run` melempar error `operation timed out` (bisa ditangkap
  `try/catch`); `0` berarti tanpa batas waktu.
- `shell.exec(cmd)` menjalankan perintah yang sama tetapi meneruskan stdout/stderr langsung ke proses C+;
  hasilnya hanya exit code.
- Hasilnya dictionary: `out` (stdout), `err` (stderr), `status` (exit code; `128 + N` kalau dihentikan
  sinyal `N`), dan `ok` (`true` kalau status 0).
- Exit code selain 0 **bukan** error; periksa hasil `shell.exec` atau `status`/`ok` dari `shell.run`.
  `shell.run` bisa melempar error jika proses gagal dibuat atau output melebihi 16 MB per stream;
  `shell.exec` bisa melempar error jika proses gagal dibuat atau ditunggu.
- `shell.which(name)` mencari `name` di `PATH` dan mengembalikan path absolut, atau `nil` kalau tidak ada.
- Perintah mewarisi environment dan stdin proses C+; stdout/stderr ditangkap ke hasil, tidak dicetak.
- **Hati-hati**: perintah berjalan dengan hak akses pengguna. Jangan masukkan input tak tepercaya ke
  `shell.run` tanpa escape; lebih aman panggil perintah tetap dengan argumen yang sudah divalidasi.

## Modul process

```cplus
import "process"

process.write("Halo")            # tanpa newline
process.write(", dunia\n")
process.write_err("pesan error\n")
process.flush()

let p = process.spawn(["/bin/sh", "-c", "read x; printf 'got:%s' \"$x\""])
process.write(p, "halo\n")
let out = process.read(p, 64, 2000)
print(str(out), process.wait(p, 2000))
process.close(p)
```

Output mentah: `write(data)` menulis string/bytes ke stdout tanpa newline lalu flush, `write_err(data)`
sama untuk stderr, dan `flush()` mem-flush keduanya. `data` boleh string atau bytes dan boleh berisi
byte NUL. Gunakan ini untuk animasi ketik per karakter; untuk output biasa tetap pakai `print`.

Proses eksternal persisten (tanpa shell):

- `spawn(argv)` menjalankan program dengan argv array dan pipe stdin/stdout/stderr; mengembalikan
  handle atau `nil` (cek `last_error()`). `argv` tidak pernah lewat shell; environment diwarisi.
- `read(handle [, max [, timeout_ms]])` / `read_err(...)` membaca bytes atau `nil`; `max` default
  65536 (maks 1 MiB). `timeout_ms` default `-1` (tanpa batas), `0` langsung kembali.
- `write(handle, data)` adalah overload: menulis string/bytes ke stdin proses dan mengembalikan
  jumlah byte atau `nil`. `write(data)` tetap menulis ke stdout C+.
- `wait(handle [, timeout_ms])` mengembalikan kode keluar atau `nil`; `kill(handle [, signal])`
  mengirim sinyal (default SIGTERM) ke process group dan PID; `close(handle)` menghentikan,
  menunggu sebentar, SIGKILL bila perlu, lalu reap; `pid(handle)` mengembalikan PID.
- Operasi gagal mengembalikan `nil`/`false` dengan `last_error()`: `none`, `timeout`, `would_block`,
  `closed`, `not_running`, atau pesan OS. Argumen salah tipe tetap menjadi error C+ yang dapat
  ditangkap `try/catch`.
- Handle dimiliki PID pembuatnya; `fork` membuang tabel handle di child tanpa menghentikan proses
  parent. Cleanup exit interpreter menghentikan dan me-reap semua proses yang tersisa. Untuk
  perintah shell sekali jalan gunakan modul `shell`.

## Web server dengan net dan harbor

`net` adalah primitif socket bawaan. `harbor` adalah framework HTTP external (satu file
`harbor.cp`) yang dibangun di atasnya.

```cplus
import "net"

let server = net.listen(8080)         # 127.0.0.1; net.listen(8080, "0.0.0.0") untuk semua interface
let client = net.accept(server)       # blocking, satu koneksi
let data = net.read(client, 4096)     # bytes, atau nil saat koneksi ditutup
net.write(client, "HTTP/1.1 200 OK\r\n\r\nHalo")
net.close(client)
net.close(server)
```

- `net.listen(port [, host])` membuat socket server. Host default `127.0.0.1`; `"*"` atau
  `"0.0.0.0"` membuka semua interface. Port `0` memilih port bebas; baca dengan `net.port(fd)`.
- `net.connect(host, port)`, `net.accept(server)`, `net.read(fd [, max])`, `net.write(fd, data)`,
  `net.timeout(fd, ms)`, dan `net.close(fd)` melengkapi API. Socket berupa nomor fd (number).
  `net.read`, `net.recvfrom`, dan pembacaan TLS mengembalikan `bytes`; `net.write`, `net.sendto`,
  dan penulisan TLS menerima string maupun bytes, termasuk byte NUL.
- `net.select(read_fds, write_fds, timeout_ms)` menunggu fd siap dan mengembalikan dictionary
  `{"read": [...], "write": [...], "error": [...]}`. Gunakan ini untuk event loop banyak koneksi
  tanpa thread; `timeout_ms` `0` = langsung kembali, `nil` tidak berlaku. Selama menunggu, run
  token dilepas sehingga coroutine lain tetap bisa berjalan.
- `net.poll(read_fds, write_fds, timeout_ms)` sama seperti `select` tetapi memakai `poll(2)`, jadi
  tidak dibatasi `FD_SETSIZE`; `timeout_ms` `-1` menunggu terus. Run token juga dilepas selama
  menunggu.
- `net.set_nonblock(fd [, on])` / `net.is_nonblock(fd)` mengatur mode non-blocking. Saat tidak ada
  data, `net.accept`/`net.read` mengembalikan `nil` dan `net.last_error()` menjadi `"would_block"`;
  `net.write` mengembalikan jumlah byte yang sudah terkirim. Nilai `net.last_error()` lain:
  `"none"`, `"timeout"`, `"closed"`, `"error"`, `"resolve_error"`, `"connection_refused"`,
  `"tls_error"`, `"tls_verify"`.
- Primitif tingkat fd untuk facade external `socket` (`cplus install socket`): `net.socket(family, type [, protocol])`
  (`AF_INET`=2, `SOCK_STREAM`=1, `SOCK_DGRAM`=2, `SOCK_RAW`=3), `net.bind(fd, host, port)`,
  `net.listen_fd(fd [, backlog])`,
  `net.connect_fd(fd, host, port [, timeout_ms])`, `net.accept_addr(fd)` → `[fd, [host, port]]`,
  `net.sendto(fd, data, host, port)`, `net.recvfrom(fd [, max])` → `[data, [host, port]]`,
  `net.getsockname(fd)` / `net.getpeername(fd)` → `[host, port]`, dan `net.shutdown(fd, how)`.
  Kegagalan primitif ini mengembalikan `nil` (bukan abort), termasuk timeout/refused pada `connect_fd`;
  `timeout_ms` `-1` = blocking. `SOCK_RAW` mengikuti izin OS (`CAP_NET_RAW`/root); tanpa izin
  `net.socket` mengembalikan `nil` dengan `last_error` `"error"`.
- TLS tersedia bila C+ dibangun dengan `libssl` (`net.tls_available()`). `net.connect_tls(host, port [, options])`
  membuka koneksi + handshake client; `net.tls_wrap(fd [, options])` membungkus fd yang sudah ada
  (client, atau `{"server": true}` untuk server) dan mengembalikan fd yang sama;
  `net.tls_accept(server [, options])` melakukan `accept` + handshake server dan menghasilkan
  `[fd, [host, port]]`. `net.tls_peer_cert(fd)` mengembalikan `subject`, `issuer`, `serial`, waktu,
  `fingerprint_sha256`, `dns_names`, `ip_addresses`, dan `pem`; `net.tls_info(fd)` mengembalikan
  `protocol`, `cipher`, `cipher_bits`, `alpn`, `server_name`, `verified`, dan `session_reused`.
  Opsi: `server`, `verify`, `server_name`, `ca_file`, `ca_path`, `cert_file`, `key_file`,
  `min_version`, `max_version`, `ciphers`, `ciphersuites`, `alpn`, `timeout` (ms; `-1` = tanpa batas).
  Client memverifikasi sertifikat dan hostname secara default; mode server wajib `cert_file` +
  `key_file`. Setelah dibungkus, `net.read`/`net.write`/`net.close` otomatis memakai TLS; handshake
  melepas run token dan kegagalan mengembalikan `nil` (`tls_error`/`tls_verify`) dengan detail dari
  `net.tls_last_error()`. String/bytes menyimpan panjang eksplisit, jadi byte `\x00` aman dikirim
  lewat `net.write` dan dibaca lewat `net.read` (hasil baca berupa `bytes`).

Untuk routing, query, JSON, dan header, pakai `harbor`:

```cplus
import "harbor"

let app = harbor.new()
app.get("/", fn(req) { return "Hello from C+" })
app.get("/hello/:name", fn(req) { return "Hello, " + req.params.name })
app.get("/api", fn(req) { return harbor.json({"q": req.query["q"]}) })
app.static("/public", "public")   # file hanya disajikan dari folder ini
app.listen(8080)                  # lokal saja
```

Handler menerima dictionary `req` berisi `method`, `path`, `target`, `query`, `headers`, `body`,
dan `params`. String yang dikembalikan menjadi `200 text/plain`; dictionary
`{"status", "headers", "body"}` memberi kontrol penuh. Helper: `harbor.text`, `harbor.html`,
`harbor.json`, `harbor.status`, `harbor.redirect`, `harbor.not_found`. Error di handler ditangkap
dan menjadi `500`.

`app.static("/public", "public")` menyajikan file GET bertingkat (contoh:
`public/css/site.css` pada `/public/css/site.css`); `/public` memakai `index.html`.
Path dan symlink yang keluar dari folder mount ditolak. Jangan simpan rahasia di folder publik.
`app.listen(port[, host])` dan `app.bind(port[, host])` memakai `127.0.0.1` secara default.
Untuk listen di LAN, gunakan `app.listen(8080, "0.0.0.0")`. Itu menerima koneksi lewat semua interface;
klien LAN harus memakai IP LAN server.

Pasang lewat registry (`cplus install harbor`), lalu lihat
[`cplus-registry/packages/harbor`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/harbor).

### SQLite (paket external)

```cplus
import "sqlite"

let db = sqlite.open("app.db")
db.exec("CREATE TABLE IF NOT EXISTS users (id INTEGER PRIMARY KEY, name TEXT)")
db.exec("INSERT INTO users (name) VALUES (?)", ["Ayu"])
let users = db.query("SELECT id, name FROM users WHERE name = ?", ["Ayu"])
db.close()
```

`db.query(sql[, params])` menghasilkan array dictionary; `db.exec(sql[, params])` menghasilkan
dictionary `changes` dan `last_id`. Parameter diikat ke placeholder `?`; nilai `bytes` diikat sebagai
BLOB dan kolom `BLOB` dikembalikan sebagai `bytes`, sedangkan kolom `TEXT` boleh berisi byte NUL dan
dikembalikan sebagai string. Dukungan transaksi tersedia melalui `db.begin()`, `db.commit()`, dan
`db.rollback()`. Paket memerlukan runtime `libsqlite3` dan
driver `sqlite_native` dari interpreter. Source-nya ada di
[`cplus-registry/packages/sqlite`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/sqlite).
Pasang dengan `cplus install sqlite`.

## HTTP dan JSON

### `http`

```cplus
import "http"

let res = http.get("https://example.com")
print(res.status_code, res.ok)
print(res.text)

# custom header + opsi per-request
let api = http.get("https://example.com/api", {
  "headers": {"Authorization": "Bearer token", "Accept": "application/json"},
  "timeout": 5,
  "follow_redirects": false
})
```

- `http.get(url[, options])`, `http.post(url, data[, options])`, dan
  `http.post_json(url, body[, options])` menghasilkan objek respons dengan `.status_code`,
  `.text` (string), `.body` (bytes mentah), `.ok`, `.headers`, `.headers_all`, dan `.cookies`.
- `http.request(method, url[, options])` mengirim method apa pun (`GET`, `POST`, `PUT`, ...);
  body diambil dari `options.body` (`"json": true` menambah `Content-Type: application/json`).
- `options` adalah dictionary opsional: `headers`, `timeout` (detik, default 30),
  `connect_timeout`, `max_redirects` (default 10; `0` = jangan ikuti), `follow_redirects`,
  `proxy` (mis. `"http://127.0.0.1:8080"`), dan `user_agent`.
- `options.headers` memetakan nama header ke string/bytes, atau array string/bytes untuk header
  berulang. Nama header dipertahankan apa adanya; nilai yang mengandung CR/LF ditolak.
- Data body (argumen `post` atau `options.body`) boleh string atau bytes; byte NUL dipertahankan di
  `.body`.
- `res.headers` adalah dictionary dengan nama key huruf kecil, misalnya
  `res.headers["content-type"]`. Jika ada header duplikat, nilai terakhir dipakai.
- `res.headers_all["set-cookie"]` berisi array semua nilai (termasuk duplikat), dan
  `res.cookies` berisi array nilai `Set-Cookie` — berguna untuk audit flag cookie.
- `http.status()` memberi status request terakhir; `http.error()` memberi pesan error terakhir.
- Status HTTP seperti 404 bukan error koneksi; cek `res.ok` atau `res.status_code`.
- Hanya URL `http://` dan `https://` didukung. Ukuran respons maksimal 16 MB.
- Build perlu libcurl untuk mengaktifkan request HTTP. Tanpa libcurl, C+ tetap dapat dibangun tetapi
  fungsi HTTP tidak tersedia.
- Error koneksi dapat ditangani dengan `try/catch`.

### `json`

```cplus
import "json"

let teks = "{\"user\":{\"name\":\"Ayu\"},\"items\":[10,20]}"
print(json.get(teks, "user.name"))       # Ayu
print(json.get(teks, "items.1"))         # 20

let nama_json = json.quote("Ayu berkata \"halo\"")
let data = {"nama": "Ayu", "aktif": true}
json.write("data.json", data)
let dibaca = json.read("data.json")
let dari_teks = json.parse("{\"nilai\": [1, 2]}")
print(json.stringify(data))               # {"nama":"Ayu","aktif":true}
```

- `json.get(teks, path)` mengambil nilai dengan path bertitik; segmen angka mengakses array. Path
  kosong menunjuk seluruh dokumen. Key objek yang berisi titik tidak dapat diakses lewat path.
- `json.parse(teks)` mengurai seluruh JSON menjadi nilai C+; `json.read(path)` membaca file lalu
  mengurainya. Keduanya error jika JSON tidak valid.
- String, integer 64-bit, float, boolean, dan `null` menjadi tipe C+ yang sesuai (`null` menjadi
  `nil`). Untuk `json.get`, objek/array tetap berupa teks JSON mentah; `parse`/`read` mengembalikan
  dictionary/array. Angka bulat di luar rentang 64-bit menjadi string.
- Path tidak ada atau JSON tidak valid menghasilkan `nil`.
- `json.parse`, `json.get`, dan `json.quote` menerima string maupun bytes; `json.read`/`json.write`
  memakai path string. `json.quote(teks)` mengubah teks menjadi literal string JSON yang aman.
- `json.stringify(nilai)` mengubah nilai C+ (string, bytes, number, float, boolean, `nil`, array,
  dictionary) menjadi teks JSON. Nilai `bytes` dan kunci dictionary `bytes` ditulis sebagai string
  JSON dengan byte NUL dan karakter kontrol di-escape; hasil parsing tetap berupa string C+.
- `json.write(path, nilai)` menulis nilai C+ yang dapat diserialisasi ke file dan menghasilkan `true`
  bila berhasil.

### `fs`

```cplus
import "fs"

fs.write("data.txt", "halo")
fs.append("data.txt", " dunia")
print(fs.read("data.txt"))
print(fs.exists("data.txt"), fs.is_file("data.txt"), fs.is_dir("."))
```

- `fs.read`, `fs.write`, dan `fs.append` mengelola file (maksimum 64 MiB untuk baca) dan
  mempertahankan byte NUL. `fs.read` selalu mengembalikan `bytes`; `fs.write`/`fs.append` menerima
  string atau bytes. Operasi gagal menghasilkan error.
- `fs.mkdir(path)` membuat satu direktori. `fs.list(path)` menghasilkan array nama isi direktori.
- `fs.rename(from, to)` memindahkan/mengganti nama path; `fs.remove(path)` menghapus file atau
  direktori kosong (tidak rekursif).
- `fs.size(path)` dan `fs.mtime(path)` memberi ukuran (byte) dan waktu modifikasi file biasa.
  `fs.read_range(path, offset, length)` membaca potongan file sebagai `bytes`; `length` dipotong di
  akhir file.
- `fs.realpath(path)` mengembalikan path absolut setelah symlink diselesaikan, atau `nil` bila
  path tidak dapat diselesaikan. `fs.is_symlink(path)` memeriksa symlink tanpa mengikuti target.
- `fs.stat(path)` mengembalikan dictionary `{mode, size, mtime, is_file, is_dir, is_symlink}`.
  Operasi stat mengikuti symlink untuk `size`/`mtime`, sedangkan `is_symlink` menandai path itu
  sendiri.
- `fs.truncate(path, size)` memotong atau memperpanjang file ke `size` byte; `fs.chmod(path, mode)`
  mengubah permission (`0..07777`). `fs.write_atomic(path, data)` menulis string/bytes ke file sementara di
  direktori yang sama lalu me-`rename`-nya, sehingga file lama tetap utuh bila penulisan gagal.
  Mode file lama dipertahankan, symlink ditulis ke targetnya, dan hard link ke inode lama tidak
  ikut berubah.
- Path boleh string atau bytes (relatif dihitung dari direktori kerja) dan tidak boleh berisi NUL.
  Validasi path yang berasal dari request sebelum menggunakannya; modul `fs` tidak membatasi akses
  ke folder tertentu.

## Modul regex

```cplus
import "regex"

let m = regex.search("a(b+)c", "xxabbbczz")
print(m.text, m.index, m.length)     # abbbc 2 5
print(m.groups[0], m.groups[1])      # abbbc bbb

print(regex.match("^[0-9]+$", "123") != nil)   # true
print(regex.find_all("[0-9]+", "a12b345"))     # array match
print(regex.replace("a+", "caaab", "X"))       # cXb
print(regex.replace("([a-z]+)-([0-9]+)", "abc-42", "$2:$1"))  # 42:abc
print(regex.split("[0-9]+", "a12b345c"))       # [a, b, c]
```

Fungsi: `match(pola, teks [, flag])` (hanya di awal teks), `search(pola, teks [, flag])`,
`find_all(pola, teks [, flag])`, `replace(pola, teks, ganti [, flag])`, dan
`split(pola, teks [, flag])`. `match`/`search` mengembalikan match dictionary atau `nil`; match
dictionary berisi `text`, `index`, `length`, dan `groups` (`groups[0]` = seluruh match).

`flag` berupa string: `"i"` case-insensitive, `"m"` multiline, atau `"im"`. Pada `replace`,
`$0`–`$9` diganti isi grup dan `$$` menjadi tanda dolar. Modul ini memakai POSIX ERE, jadi tidak ada
lazy quantifier, lookaround, named group, atau `\d` (gunakan `[0-9]`/`[[:digit:]]`). Pola/teks tidak
boleh mengandung byte NUL; pola dan teks boleh string maupun bytes, dan eksekusi tidak punya batas
waktu.

## Modul crypto

```cplus
import "crypto"

let token = crypto.random_hex(16)
let encoded = crypto.base64_encode("user:pass")
print(crypto.base64_decode(encoded))
print(crypto.hex_encode("hi"))                 # 6869
print(crypto.hex_encode(crypto.xor("abc", "k")))  # 0a0908
print(crypto.url_encode("a b+c"))              # a%20b%2Bc
print(crypto.timing_safe_equal(token, token))  # true
print(crypto.hmac_sha256("key", "message"))    # HMAC-SHA256, hex
let salt = crypto.random_bytes(16)              # simpan salt bersama hasilnya
let derived = crypto.pbkdf2("password", salt, 600000, 32)
let stored = crypto.password_hash("password")   # simpan string ini saja
print(crypto.password_verify("password", stored))  # true
print(crypto.sha256("abc"))                    # ba7816bf...

let binary = crypto.base64_decode("AAECAw==")
print(len(binary))                             # 4, termasuk byte NUL
```

- Fungsi yang memproses data biner menerima string maupun bytes. `base64_encode/decode`,
  `base64url_encode/decode`, dan `hex_encode/decode` mengubah byte; fungsi decode mengembalikan
  `bytes`, atau `nil` untuk input invalid.
- `xor(data, key)` melakukan XOR byte dengan `key` yang diulang. Hasil berupa `bytes`, boleh berisi
  NUL, dan panjangnya sama dengan `data`; `key` kosong menghasilkan error.
- `url_encode/decode` memakai percent-encoding; decode mengembalikan `bytes` dan juga mengubah `+`
  menjadi spasi.
- `random_bytes(n)` menghasilkan `bytes` 0–1 MiB dari `/dev/urandom`; `random_hex(n)` menghasilkan
  `2n` karakter string. `random_int(min, max)` memakai batas inklusif. `random_repr(n)` menghasilkan
  repr ala Python (`b'6\xab@.'`) yang selalu ASCII; `repr(s)` melakukan hal yang sama untuk byte
  string apa pun.- `hmac_sha256(key, data)` menghasilkan HMAC-SHA256 dalam hex. `pbkdf2(password, salt, iterations, len)`
  menghasilkan PBKDF2-HMAC-SHA256 (`len`: 1–1 MiB byte) dalam hex; keduanya memerlukan OpenSSL.
  PBKDF2 berjalan sinkron dan dapat menahan evaluator selama perhitungan.
- `password_hash(password [, options])` menghasilkan string PHC yang sudah memuat algoritma, parameter,
  salt acak, dan hash. Default-nya PBKDF2-HMAC-SHA256 dengan 600.000 iterasi, salt 16 byte, dan hash
  32 byte. `password_verify(password, hash)` mendeteksi algoritma dari string, menurunkan ulang, lalu
  membandingkan secara constant-time. Hash rusak atau parameter di luar batas menghasilkan `false`.
- Opsi `password_hash`: `algorithm` (`"pbkdf2"`, `"scrypt"`, atau `"argon2id"`), `len` (1–1024),
  `salt_len` (8–64). Untuk PBKDF2: `iterations` (1–10.000.000). Untuk scrypt: `n` (pangkat dua,
  2–1.048.576), `r` (1–32), `p` (1–16). Untuk Argon2id: `memory` dalam KiB (8–1.048.576),
  `iterations` (1–64), `parallelism` (1–16). Argon2id membutuhkan OpenSSL 3.2+; scrypt membutuhkan
  build OpenSSL dengan dukungan scrypt.
- `aes_gcm_encrypt(key, nonce, plaintext [, aad])` melakukan enkripsi terautentikasi AES-256-GCM:
  `key` 32 byte dan `nonce` 12 byte dalam hex (nonce harus unik per kunci), hasil berupa dictionary
  `{ciphertext, tag}` dalam hex (tag 16 byte). Plaintext dan AAD boleh string atau bytes.
  `aes_gcm_decrypt(key, nonce, ciphertext, tag [, aad])` mengembalikan plaintext sebagai `bytes`,
  atau `nil` bila autentikasi gagal.
- `ed25519_keygen()` membuat pasangan kunci Ed25519 baru sebagai `{private, public}` dalam hex;
  `ed25519_public_key(private)` menurunkan kunci publik dari seed privat; `ed25519_sign(private, data)`
  menghasilkan tanda tangan hex 64 byte; `ed25519_verify(public, data, signature)` mengembalikan
  `true`/`false`. Semuanya memerlukan OpenSSL; simpan kunci privat dengan izin file 0600.
- `is_md5`, `is_sha1`, dan `is_sha256` hanya memeriksa bentuk hex, bukan menghitung atau memvalidasi
  hash.
- `md5`, `sha1`, `sha256`, dan `sha512` menghitung digest byte dan mengembalikan hex huruf kecil.
  Hash memakai OpenSSL EVP jika `libcrypto` tersedia saat build; tanpanya, pemanggilan fungsi hash
  memberi error, sementara fitur crypto lainnya tetap tersedia.
- MD5 dan SHA-1 lemah untuk keamanan modern. Hash biasa bukan password hash; gunakan
  `password_hash`/`password_verify` untuk menyimpan dan memeriksa password.
- Contoh empat algoritma hash tersedia di `examples/crypto-hash.cp`; contoh password hashing serta
  HMAC/PBKDF2 ada di `examples/crypto-kdf.cp` (keduanya memerlukan build dengan OpenSSL).

## Modul uuid

```cplus
import "uuid"

let id = uuid.v4()                 # acak
let id7 = uuid.v7()                # timestamp Unix milidetik
print(uuid.is_valid(id))           # true
print(uuid.version(id7))           # 7
print(uuid.zero())                 # 00000000-0000-0000-0000-000000000000

let info = uuid.parse(id)
print(info.version, info.variant, info.canonical == id)

let raw = uuid.to_bytes(id)        # 16 byte bytes (boleh berisi NUL)
print(uuid.from_bytes(raw) == id)  # true
```

- `v4()` membuat UUID versi 4 dari byte acak `/dev/urandom`; `v7()` menyisipkan timestamp Unix
  milidetik (48 bit) lalu mengisi sisanya dengan byte acak. `zero()` mengembalikan UUID nol.
- `is_valid(s)` dan `parse(s)` menerima bentuk kanonik 8-4-4-4-12 maupun 32 karakter hex, huruf besar
  atau kecil, serta awalan `urn:uuid:` dan kurung kurawal opsional. Teks tidak valid menghasilkan
  `false`/`nil`; tipe atau jumlah argumen yang salah tetap error.
- `parse(s)` mengembalikan dictionary `canonical`, `hex`, `bytes` (16 byte `bytes`), `version`
  (0–15), `variant` (`"ncs"`, `"rfc4122"`, `"microsoft"`, `"future"`), dan `is_nil`.
- `to_bytes(s)` mengembalikan 16 byte `bytes`, `from_bytes(s)` kebalikannya (menerima string atau
  bytes yang wajib tepat 16 byte).
  Modul ini tidak menyimpan state, jadi aman dipakai dari beberapa coroutine.

## Modul binary

```cplus
import "binary"
import "crypto"

let header = binary.pack(">IH", 12345, 4660)
print(binary.unpack(">IH", header))       # [12345, 4660]
print(binary.unpack_one(">I", header))    # 12345
print(binary.size(">IH"))                 # 6
print(binary.unpack("<h", crypto.hex_decode("feff")))  # [-2]
```

- Kode: `b/B`, `h/H`, `i/I`, `q/Q` (int/uint 8–64 bit), `f`/`d` (float32/64),
  `c` (1 byte), `s` (bytes dengan panjang, mis. `4s`), dan `x` (padding).
- Awalan `<` little-endian, `>` big-endian, `=` native, `!` network; default big-endian.
  Angka sebelum kode berarti pengulangan (`>2I`).
- `unpack` tidak mewajibkan data habis dan menerima `offset`; `unpack_one` mewajibkan
  format menghasilkan tepat satu nilai.
- Format, data, dan nilai `c`/`s` menerima string maupun bytes. `pack` dan nilai `c`/`s` dari
  `unpack` selalu berupa `bytes`.
- Nilai integer di luar rentang, format tidak dikenal, dan data terlalu pendek menjadi error.

## Modul csv

```cplus
import "csv"

let text = "id,name\n1,\"Ayu, S.\"\n2,Budi\n"
let rows = csv.parse(text)
let objects = csv.parse_objects(text)
print(objects[1]["name"])                 # Budi
print(csv.stringify([["a", "b c"]]))      # a,b c
```

- `parse`/`parse_objects`/`stringify`/`read`/`read_objects`/`write`. `parse`/`parse_objects`
  menerima string atau bytes; field hasil parse tetap string. Saat `stringify`, field `bytes`
  ditulis mentah.
- Opsi: `delimiter`, `quote`, `newline` (`"\n"`/`"\r\n"`), `quote_all`, `columns`,
  dan `header` (boolean atau array nama kolom).
- Mendukung field berkuot berisi delimiter/newline, escape `""`, BOM UTF-8, dan baris
  dictionary (header dari `columns` atau kunci dictionary pertama).
- Kutip tidak ditutup dan opsi bertipe salah menjadi error.

## Modul argparse

```cplus
import "argparse"

let p = argparse.create("Demo")
argparse.add(p, "--nama", {"short": "-n", "required": true, "help": "nama"})
argparse.add(p, "--umur", {"type": "int"})
argparse.add(p, "--verbose", {"type": "bool"})
let r = argparse.parse(p)
print(r["values"]["--nama"], r["values"]["--umur"], r["values"]["--verbose"], r["args"])
```

- `create([desc])`, `add(p, name[, opts])`, `find_spec(p, name)`, `usage(p)`,
  `set_help(p, fn)`, `convert_value(flag, spec, raw)`, dan `parse(p)`.
- Opsi `add`: `type` (`string` default, `int`, `float`, `bool`), `short` (mis. `-n`),
  `default`, `required` (boolean), `help`.
- `set_help(p, fn)` mengganti tampilan `usage(p)` dan `-h`/`--help`: `fn(p)` mengembalikan
  string (dicetak apa adanya), `nil` memakai template bawaan, dan `set_help(p, nil)` mereset.
- `parse` mengembalikan `{"values": {...}, "args": [...]}`. Mendukung `--flag nilai`,
  `--flag=nilai`, `bool` tanpa nilai, `--` untuk mengakhiri opsi, dan `-h`/`--help`
  (cetak usage lalu exit 0).
- Flag tak dikenal, tipe salah, nilai hilang, dan flag wajib yang kosong menjadi error
  yang dapat ditangkap `try/catch` (di luar `try` keluar dengan kode 1).

## Modul compression

Driver bawaan `compression_native` (butuh zlib); paket registry `compression`
membungkusnya dengan nama yang lebih ramah.

```cplus
import "compression_native"

let gz = compression_native.gzip_compress("hello hello")
let out = compression_native.gzip_decompress(gz)
print(out == bytes("hello hello"))             # true
print(str(out))                                # hello hello
print(compression_native.crc32("abc"))          # 891568578
```

- Pasangan `gzip_*`, `zlib_*`, dan `deflate_*` (raw deflate), plus `crc32`/`adler32`. Fungsi
  kompresi/dekompresi menerima string maupun bytes dan mengembalikan `bytes`.
- `level` -1..9. Data tidak valid mengembalikan `nil` dan mengisi `last_error()`.
- Input maksimum 64 MiB; hasil dekompresi maksimum 256 MiB.

## Modul logging

```cplus
import "logging"

let log = logging.get_logger("app")
log.info("server started", {"port": 8080})
log.set_level("warning")
log.error("gagal", {"status": 500})
```

- Level: `DEBUG`, `INFO`, `WARNING`, `ERROR`, `CRITICAL` (angka 10–50).
- `get_logger([name[, opts]])`, `basic_config([level])`, `level(name)`, `LEVELS`.
- Metode logger: `debug/info/warning/error/critical/log`, `set_level`, `get_level`,
  `is_enabled`, `add_file`, dan `add_handler`.
- Handler bawaan menulis ke stderr; file handler append per baris. Handler fungsi
  menerima event `{time, level, level_name, logger, message, fields}`.
- Filtering dilakukan sebelum handler, sehingga level rendah tidak memanggil handler.

## Modul secret

```cplus
import "secret"
let password = secret.read("Password: ")
let pin = secret.mask("PIN: ")            # tampilkan "*" per karakter
let kode = secret.mask("Kode: ", "#")     # karakter mask custom
```

`secret.read([prompt])` membaca satu baris dari controlling terminal tanpa echo. Prompt default-nya
`Password: `. Fungsi ini butuh terminal interaktif dan memulihkan echo terminal setelah selesai atau
saat mendapat sinyal interupsi.

`secret.mask([prompt[, mask]])` membaca dengan menampilkan karakter mask (default `*`) sambil
menyembunyikan karakter aslinya. Backspace, Ctrl+U (hapus baris), input UTF-8 (satu mask per
codepoint), dan Ctrl+C didukung. `mask` harus satu karakter ASCII printable. Seperti `read`, fungsi ini
butuh terminal interaktif dan memulihkan terminal saat selesai, error, atau menerima sinyal.
Lihat `examples/secret.cp`; contoh HMAC/PBKDF2 ada di `examples/crypto-kdf.cp` (memerlukan OpenSSL).

## Modul inquirer (paket external)

Paket registry `inquirer` menyediakan prompt CLI interaktif ala InquirerPy memakai driver bawaan
`inquirer_native`. Pasang dengan `cplus install inquirer`; source-nya ada di
[`cplus-registry/packages/inquirer`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/inquirer).

```cplus
import "inquirer"

let nama = inquirer.text("Nama?", {
  "default": "Anonim",
  "validate": fn(v) {
    if len(v) < 2 { return "Minimal 2 karakter" }
    return true
  }
})
let lanjut = inquirer.confirm("Lanjut?", {"default": true})
let pilih = inquirer.select("Pilih:", {
  "choices": ["C+", "Python", "C"],
  "default": "C+"
})
let fitur = inquirer.checkbox("Modul:", {
  "choices": ["harbor", "sqlite", "logging"]
})
let pin = inquirer.secret("PIN:", {"mask": "*"})
```

- `text(prompt [, opts])` membaca satu baris; opsi `default` dan `validate` (kembalikan `true` atau
  pesan error string). `confirm(prompt [, opts])` mengembalikan boolean dengan `[Y/n]`/`[y/N]`.
- `select(prompt, opts)` dan `checkbox(prompt, opts)` memerlukan `choices` array string. Navigasi
  panah atas/bawah, Home/End, `k`/`j`, Spasi untuk checkbox, `a` untuk pilih semua, Enter untuk
  selesai. `default` select berupa nilai string atau indeks; `default` checkbox berupa array string.
- `secret(prompt [, opts])` memakai `secret.read` atau `secret.mask` bila `mask` diberikan.
- Di terminal, prompt otomatis memakai warna ANSI dan simbol InquirerPy: `?`, `❯` untuk opsi aktif,
  `◉`/`◯` untuk radio checkbox. Opsi `"color": false` mematikan warna; output non-TTY otomatis polos.
- Warna dapat diatur per prompt dengan `"style": {...}`: token `questionmark`, `question`, `answer`,
  `pointer`, `highlighted`, `selected`, `unchecked`, `default`, `error`. Nilai gaya berupa nama warna
  (`yellow`, `bright_cyan`), kode 256 (`208`), hex (`#ff8800`), latar `bg:...`, dan modifier (`bold`,
  `dim`, `underline`, ...), mis. `"highlighted": "bold yellow bg:#112233"`. Kursor disembunyikan
  selama memilih di `select`/`checkbox` dan dipulihkan setelah selesai/error/`Ctrl+C`.
- Driver `inquirer_native.read_key()` mengembalikan nama tombol (`up`, `down`, `left`, `right`,
  `home`, `end`, `enter`, `space`, `tab`, `backspace`, `escape`, `ctrl_c`, ...) atau satu karakter,
  dan membutuhkan terminal interaktif `/dev/tty`. `inquirer_native.is_tty()` melaporkan apakah
  stdout terhubung ke terminal. Mode raw dipulihkan setelah tombol, error, atau sinyal; `Ctrl+C`
  menjadi error `KeyboardInterrupt` yang dapat ditangkap.

## Modul cptorch (paket external)

Paket registry `cptorch` menyediakan operasi tensor dan inference functional/handle-based. Facade C+
menjalankan worker backend di proses terpisah lewat TCP `127.0.0.1` memakai primitif `process` dan
`net`; build interpreter tidak membutuhkan dependensi tambahan. Pasang dengan `cplus install cptorch`
(perlu C+ `>=2.1.0`). Worker memerlukan Python 3; tanpa backend tensor, `doctor()` melaporkan
`available: false` dengan pesan jelas dan operasi tensor/model menghasilkan error
`BackendUnavailable`.

```cplus
import "cptorch"

let x = cptorch.tensor([[1.0, 2.0], [3.0, 4.0]], {"dtype": "float32"})
let w = cptorch.tensor([[0.5], [0.5]])
let y = cptorch.matmul(x, w)
print(cptorch.shape(y), cptorch.tolist(y))
cptorch.close(x); cptorch.close(w); cptorch.close(y)
let info = cptorch.doctor()
print(info["available"], info["message"])
cptorch.shutdown()
```

- `tensor(data [, opts])` / `zeros(shape [, opts])` / `ones(shape [, opts])` membuat handle
  dictionary opaque (`handle`, `dtype`, `shape`, `device`, `kind`); dtype `float32`, `float64`,
  `int64`, `bool`; device default `cpu`.
- `add`, `sub`, `mul`, `matmul`, `relu`, `softmax(t [, dim])`, `reshape(t, shape)` mengembalikan
  handle baru; `tolist`, `shape`, `dtype`, `device` membaca metadata; `close(handle)` memilih
  operasi close sesuai `kind` (`tensor`/`model`).
- `load_model(path [, opts])` menerima format aman `torchscript` atau `onnx` (via `onnxruntime`);
  `forward(model, input)` mengembalikan handle tensor. Format pickle/weights-only ditolak.
- `start([opts])` / `shutdown()` mengatur lifecycle worker; opsi `worker`, `python`,
  `handshake_timeout_ms`, `request_timeout_ms`, `shutdown_timeout_ms`. Timeout, crash, EOF, atau
  respons protokol invalid menutup koneksi, menghentikan dan me-reap worker, lalu melempar error C+
  yang dapat ditangkap `try/catch`.
- Error worker memakai prefix `cptorch:` dengan tipe `InvalidArgument`, `ShapeMismatch`,
  `UnknownHandle`, `UnsupportedDtype`, `UnsupportedOp`, `ModelNotFound`, `UnsafeModelFormat`,
  `BackendUnavailable`, `InternalError`. `doctor([opts])` tidak melempar error saat start gagal.

## Modul beautifulsoup (paket external)

Paket registry `beautifulsoup` menyediakan parser HTML ringan dengan query DOM dan selector
CSS sederhana. Pasang dengan `cplus install beautifulsoup`; source-nya ada di
[`cplus-registry/packages/beautifulsoup`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/beautifulsoup).

```cplus
import "beautifulsoup"

let soup = beautifulsoup.parse("<html><body><h1>Halo</h1><p class='desc'>Teks</p><a href='/x'>Tautan</a></body></html>")
let judul = soup.find("h1")
print(judul.text)
print(soup.find("p", {"class": "desc"}).text)
for link in soup.select("a[href]") {
  print(link.text, link.attr("href"))
}
```

- `parse(html)` mengembalikan objek soup/root.
- Pencarian: `find(name [, attrs])` → node pertama atau `nil`, `find_all(name [, attrs])` → array
  node, `select(selector)` → array node, `select_one(selector)` → node atau `nil`.
- Selector mendukung tag, `.class`, `#id`, `[attr]`, `[attr=value]`, descendant (spasi), dan
  gabungan dengan koma.
- Node: `text`/`get_text()`, `attr(name)`, `get_html()`, `parent()`, `children()`,
  `append(child)`, `remove([child])`.

## Modul qrcode (paket external)

Paket registry `qrcode` adalah generator QR Code (byte mode, versi 1–6) dengan output
ASCII, SVG, dan PNG. Pasang dengan `cplus install qrcode`; source-nya ada di
[`cplus-registry/packages/qrcode`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/qrcode).

```cplus
import "qrcode"

let qr = qrcode.create("https://example.com", {
  "error_correction": "H",
  "border": 4,
  "size": 512
})
print(qrcode.info(qr))
print(qrcode.to_ascii(qr))
let svg = qrcode.to_svg(qr, {"scale": 6})
qrcode.save(qr, "kode.svg")
qrcode.save(qr, "kode.png", {"format": "png"})
print(qrcode.decode(qr))
```

- `create(data [, opts])` membuat objek QR; opsi `error_correction` `"L"`/`"M"`/`"Q"`/`"H"`
  (default `"M"`), `border` (default `4`), `size` untuk target ukuran output.
- `save(qr, path [, opts])` menulis `.svg`/`.png` (format ditebak dari ekstensi atau opsi
  `format`); `to_svg(qr [, opts])` dan `to_ascii(qr)` untuk render; `info(qr)` mengembalikan teks
  informasi versi/ukuran/EC/mask.
- Opsi render: `scale`, `border`, `dark`, `light`.
- `decode(source)` hanya membaca balik objek QR buatan modul ini; decode dari file gambar belum
  didukung.

## Modul validator (paket external)

Paket registry `validator` memvalidasi nilai `dictionary`/`array` dengan schema deklaratif dan
error ber-path. Pasang dengan `cplus install validator`; source-nya ada di
[`cplus-registry/packages/validator`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/validator).

```cplus
import "validator"

let schema = validator.object({
  "name": validator.string({"required": true, "min": 1, "max": 50}),
  "age": validator.integer({"min": 0}),
  "role": validator.enum(["admin", "user"], {"default": "user"}),
  "tags": validator.array({"item": validator.string({"min": 1})})
})
let r = validator.check(schema, {"name": "Budi", "age": 20, "tags": ["cplus", "cli"]})
if r["ok"] {
  print(r["value"])
} else {
  print(r["errors"])
}
```

- Rule: `string`, `number`, `integer`, `bool`, `array`, `enum(values [, opts])`, `any`;
  komposit `object(fields [, opts])` dan `list(rule [, opts])`.
- Opsi umum: `required`, `default`; string/array: `min`, `max`, `len`, string juga `pattern`
  (regex); number/integer: `min`, `max`; array: `item` untuk rule elemen.
- `check(schema, value [, path])` mengembalikan `{"ok", "errors", "value"}`; `value` berisi hasil
  ternormalisasi termasuk `default`. Tiap error berisi `path`, `rule`, `message`, dan `got`.

## Modul template (paket external)

Paket registry `template` adalah engine template subset Mustache untuk teks dan HTML. Pasang
dengan `cplus install template`; source-nya ada di
[`cplus-registry/packages/template`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/template).

```cplus
import "template"

let tpl = "Halo {{name}} {{#admin}}(admin){{/admin}}"
print(template.render(tpl, {"name": "Budi", "admin": true}))

let page = "<h1>{{title}}</h1><ul>{{#items}}<li>{{.}}</li>{{/items}}</ul>"
print(template.render(page, {"title": "Buah", "items": ["Apel", "Jeruk"]}))
print(template.render("{{{html}}}", {"html": "<b>tebal</b>"}))

let c = template.compile("Hi {{user.name}}")
print(template.render_compiled(c, {"user": {"name": "Ana"}}))
```

- Interpolasi `{{name}}` di-escape HTML; raw pakai `{{{name}}}`/`{{& name}}`.
- Section `{{#show}}...{{/show}}`, inverted `{{^items}}kosong{{/items}}`, loop array, dot path
  `{{user.name}}`, item aktif `{{.}}`, dan komentar `{{! ...}}`.
- Helper `template.escape(value)` dan `template.raw(value)`; `compile` +
  `render_compiled(c [, context])` untuk render berulang.
- `nil`, `false`, dan array kosong dianggap falsey untuk section.

## Modul redis (paket external)

Paket registry `redis` adalah client Redis protokol RESP dasar di atas modul registry `socket`.
Pasang dengan `cplus install redis`; dependency registry `socket` (`>=0.2.0`) dipasang otomatis
bila belum ada (atau `--no-deps` untuk manual). Paket memerlukan C+ `>=2.1.0` dan
`socket >=0.2.0`. Source-nya ada di
[`cplus-registry/packages/redis`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/redis).

```cplus
import "redis"

let r = redis.connect("127.0.0.1", 6379, {"timeout": 5})
if r == nil {
  print("gagal konek:", redis.last_error())
  exit(1)
}
print(r.ping())
r.set("nama", "cplus")
print(r.get("nama"))
r.incr("counter")
r.expire("nama", 60)
print(r.ttl("nama"), r.exists("nama"))
print(r.command(["SET", "k", "v", "EX", "30"]))
r.close()
```

- `connect(host [, port [, opts]])` membuka koneksi TCP (default port `6379`; `opts.timeout` dalam
  detik); kegagalan mengembalikan `nil` dan `redis.last_error()`.
- Method client: `ping([message])`, `get`, `set`, `del`, `incr`, `expire(key, seconds)`,
  `exists`, `ttl`, `command(args)` (array argumen string/angka), dan `close()`.
- Error RESP atau error koneksi membuat method mengembalikan `nil`; pesan terakhir dibaca lewat
  `client.last_error()`.

## Waktu dan tanggal

```cplus
import "time"
import "datetime"

let mulai = time.clock()
time.sleep(1)
print("milidetik berlalu: ${time.clock() - mulai}")

let ts = datetime.make(2026, 12, 6, 14, 30, 0)
print(datetime.format(ts, "%d/%m/%Y %H:%M"))
```

- `time.now()` menghasilkan timestamp detik sejak 1970-01-01 UTC; `time.clock()` menghasilkan
  milidetik sejak program mulai.
- `time.sleep(detik)` dan `time.sleep_ms(ms)` menunggu durasi non-negatif; integer maupun float
  diterima (float dibulatkan ke milidetik terdekat), mis. `time.sleep(0.5)` untuk setengah detik.
- `datetime.now()`, `date([ts])`, dan `time([ts])` menghasilkan teks tanggal/waktu lokal.
- `year`, `month`, `day`, `hour`, `minute`, `second`, `weekday`, dan `yearday` menerima timestamp
  opsional; tanpa argumen memakai waktu sekarang. `weekday`: Senin = 1, Minggu = 7.
- `datetime.format(ts, fmt)` memakai format `strftime`; `datetime.format_utc(ts, fmt)` sama tetapi
  dalam UTC (berguna untuk header HTTP).
- `datetime.make(y,m,d)` atau `datetime.make(y,m,d,h,mi,s)` membuat timestamp; `nil` jika tanggal
  tidak valid. `datetime.parse("YYYY-MM-DD[ HH:MM:SS]")` mengurai tanggal; format atau tanggal salah
  menghasilkan `nil`.
- Timestamp adalah integer 64-bit (detik sejak epoch), jadi tidak ada batas 2038.

## Multiprocessing

Panduan lengkap, tabel paritas, caveat fork, dan batasan ada di
[multiprocessing.md](multiprocessing.md). Ringkasan cepat:

```cplus
import "multiprocessing"

fn kali_dua(qin, qout) { qout.put(qin.get(1000) * 2) }
let qin = multiprocessing.Queue()
let qout = multiprocessing.Queue()
let p = multiprocessing.Process(kali_dua, [qin, qout], "pekerja")
p.start()
qin.put(21)
print(qout.get(2000), p.name)       # 42 pekerja
print(p.join(5000), p.exitcode)     # true 0
p.close(); qin.close(); qout.close()

with multiprocessing.Manager() as m {
  let ns = m.Namespace(); ns.x = 1
  let d = m.dict(); d["k"] = 2
  let l = m.list(); push(l, 3)
  let q = m.Queue(); q.put(4); print(q.get(1000))
}

let arr = multiprocessing.Array("i", 10); arr[0] = 42
let v = multiprocessing.Value("d", 0.0); v.value = 1.5
let lk = arr.get_lock(); lk.acquire(); lk.release(); lk.close()
arr.close(); v.close()
```

- `Process(target, args [, name [, method]])`: `start`, `join`, `is_alive`, `terminate`, `kill`,
  `close`, `pid`, `exitcode`, `error()`, `daemon`, `name`. Target boleh closure pada `fork`.
- `Queue([maxsize])`: `put(v [, timeout_ms])`, `get([timeout_ms])`, `empty()`, `qsize()`, `close()`.
  Nilai harus JSON-marshallable; `bytes`, `tuple`, `set`, `range`, serta
  class/instance/bound method/property ditolak dengan error jelas. `pipe()` menghasilkan `[a, b]`
  dengan `send`/`recv`/`poll`/`close`.
- `Pool(n)`: `map`, `starmap`, `apply`, `close`, `join`, `terminate`, `with`. Worker di-fork per
  pemanggilan map/starmap/apply, jadi target boleh closure dan tidak ada worker persisten.
- Sync lintas proses: `Lock()`, `Event()`, `Semaphore(n)`, `Barrier(n)`; semua timeout dalam milidetik.
- `Manager()`: `Namespace()`, `dict()`, `list()`, `Queue()`, `close()`, dan `with`; server proses
  fork + RPC JSON. Proxy mendukung `d["k"]`, `ns.x = v`, `len(d)`, `keys(d)`, `push(l, v)`, `q.get(ms)`.
- `Array(code, n)` / `Value(code, init)`: type code `b B h H i I q Q f d`; akses `arr[i]`,
  `v[0]`/`v.value`, lock lewat `get_lock()`, dan `close()`.
- `shared_memory([size])`: blok byte `MAP_SHARED`; `size`, `read(offset, len)`, `write(offset, data)`,
  `close()`, dan `with`.
- Start method: `set_start_method("fork"|"spawn"|"forkserver" [, force])`, `start_method()`,
  `get_context([nama])`. `spawn`/`forkserver` memuat ulang file skrip: bungkus top-level code
  dengan `if __name__ == "__main__"` dan pakai target fungsi top-level dengan argumen JSON-marshallable.
  `forkserver` saat ini memakai jalur worker spawn dengan fd bersih, bukan server persisten.
  Marshal multiprocessing (Queue/Pipe/Pool/Manager) belum mendukung `bytes`, `tuple`, `set`, atau
  `range`; bungkus data biner sebagai string hex/base64 atau gunakan `shared_memory`. Class,
  instance, bound method, dan property juga tidak dapat di-marshal.
- `fork` hanya sah saat runtime tenang (tidak ada coroutine non-main aktif, job worker pool tertunda,
  atau supervisor aktif); pelanggaran adalah error keras. Bahasa C+ sudah memiliki `class` untuk
  OOP, tetapi subclassing `Process`/`Pool` (`class X(Process)`) belum tersedia. Builtin
  `spawn(fn, ...)` adalah scheduler coroutine, bukan start method.

## Threading

Panduan lengkap (model eksekusi, pola producer–consumer, dan jebakan) ada di
[threading.md](threading.md). Ringkasan cepat:

```cplus
import "threading"

print(threading.cpu_count())   # jumlah CPU logis
print(threading.thread_id())   # id thread OS coroutine aktif

async fn kerja() { return 42 }
let t = kerja()
threading.yield()              # beri coroutine lain kesempatan jalan
threading.sleep(50)            # tidur 50 ms tanpa menahan run token
print(await t)
```

- Modelnya GIL-style: implementasi menjalankan satu thread pada satu waktu dengan preemption
  di checkpoint evaluator setelah interval `threading.switch_interval(ms)` habis (default 5 ms;
  `0` = saklar di tiap checkpoint). Jadi modul ini **bukan** paralelisme multicore. Setiap
  coroutine/thread memakai pthread sendiri, sehingga `thread_id()` bisa berbeda antar-coroutine.
- `threading.cpu_count()` mengembalikan jumlah CPU logis (minimal `1`).
- `threading.thread_id()` mengembalikan id thread OS tempat coroutine aktif berjalan (number).
- `threading.yield()` memberi kesempatan coroutine lain yang siap untuk berjalan.
- `threading.sleep(ms)` tidur selama `ms` milidetik (integer atau float) sambil melepas run token, sehingga coroutine
  lain dapat berjalan selama menunggu. `time.sleep` justru menahan run token.
- `threading.switch_interval()` membaca interval saklar (ms); `threading.switch_interval(ms)`
  menyetel dan mengembalikan nilai lama.

Thread (gaya fungsi, bukan method titik):

```cplus
async fn kerja(n) { return n * 2 }
let t = threading.thread_new(kerja, [21], "pekerja", false)  # fn, args array, nama, daemon
threading.thread_start(t)                 # start dua kali = error keras
threading.thread_join(t, 1000)            # bool; error thread tidak dilempar dari join
threading.thread_cancel(t, 2000)          # minta berhenti kooperatif lalu tunggu; bool
threading.thread_error(t)                 # pesan error thread, atau nil
threading.thread_is_alive(t)
threading.thread_name(t)                  # default "Thread-<n>"
threading.thread_ident(t)                 # id coroutine (nil sebelum start)
threading.thread_native_id(t)             # id thread OS (nil sebelum start)
threading.thread_daemon(t)
threading.thread_set_daemon(t, true)      # hanya sebelum start
threading.current_thread()                # handle thread yang sedang berjalan
threading.main_thread()
threading.active_count()                  # thread hidup, termasuk main
threading.thread_enumerate()              # array handle thread hidup
```

- Saat program berakhir: thread non-daemon ditunggu selesai; thread daemon dibatalkan dan
  tidak ditunggu. Join pada thread yang belum pernah start atau sudah selesai langsung `true`.
  Join thread sendiri adalah error keras.
- `threading.thread_cancel(t [, timeout_ms])` meminta thread berhenti di checkpoint/park
  berikutnya lalu menunggu sampai selesai. Thread yang dibatalkan tetap `thread_error(t) == nil`;
  membatalkan main thread atau diri sendiri adalah error keras.
- Semua operasi tunggu menerima `timeout_ms` opsional (`-1` atau tanpa argumen = tanpa batas)
  dan mengembalikan `false` bila tenggat habis, kecuali `barrier_wait` yang error keras.

Primitif sinkronisasi (handle integer):

```cplus
let e = threading.event_new()
threading.event_set(e); threading.event_clear(e); threading.event_is_set(e)
threading.event_wait(e, 100)              # bool

let l = threading.lock_new()
threading.lock_acquire(l, 100)            # bool, antrean FIFO
threading.lock_release(l)                 # error bila tak dipegang pemanggil
threading.lock_locked(l)
let r = threading.rlock_new()             # pasangan rlock_acquire/release/locked, boleh masuk ulang

let s = threading.semaphore_new(2)        # bounded_semaphore_new(n): release berlebih = error
threading.semaphore_acquire(s, 100)       # bool
threading.semaphore_release(s)

let c = threading.condition_new(l)        # lock wajib eksplisit
threading.condition_wait(c, 100)          # melepas lock l, menunggu, ambil ulang sebelum kembali
threading.condition_notify(c)             # wajib pegang l; kembalikan bool ada waiter
threading.condition_notify_all(c)         # wajib pegang l; kembalikan jumlah waiter

let b = threading.barrier_new(3)
threading.barrier_wait(b, 100)            # indeks kedatangan 0..parties-1
threading.barrier_parties(b); threading.barrier_n_waiting(b)
threading.barrier_broken(b); threading.barrier_abort(b); threading.barrier_reset(b)
```

Timer dan storage per-thread:

```cplus
let tm = threading.timer_new(50, fn() { return 1 })   # timer_new(ms, fn [, args array])
threading.timer_start(tm)
threading.timer_cancel(tm)                # true bila timer belum menembak

let loc = threading.local_new()
threading.local_set(loc, "kunci", 42)
threading.local_get(loc, "kunci")         # per coroutine pemanggil; nil bila belum diset
```

Pemakaian salah (start dua kali, release lock tak dipegang, bounded semaphore release
berlebih, notify tanpa pegang lock, join diri sendiri, cancel main/diri sendiri) adalah error keras berbahasa Inggris.

## Supervisor

Panduan lengkap ada di [supervisor.md](supervisor.md). Driver bawaan `supervisor_native`
menjalankan child sebagai coroutine dan me-restart-nya gaya OTP. Paket external
`supervisor` menyediakan API method-style:

```cplus
import "supervisor"

fn worker() {
  while true { threading.sleep(100) }
}

let sup = supervisor.start([
  supervisor.child("worker", worker, {"restart": "permanent"})
], {"strategy": "one_for_one", "max_restarts": 3, "max_seconds": 5})

print(sup.status())
print(sup.which_children())
sup.stop(2000)
```

- Child spec: `id` dan `start` wajib; `args`, `restart` (`permanent`/`transient`/`temporary`),
  `shutdown` (ms atau `"brutal_kill"`), dan `type` (`worker`/`supervisor`) opsional.
- Strategi: `one_for_one` (default), `one_for_all`, dan `rest_for_one`.
- Bila restart melewati `max_restarts` dalam `max_seconds`, supervisor gagal dan
  `wait()`/`run()` melempar error yang dapat ditangkap `try/catch`.
- API native: `supervisor_native.start/run/stop/wait/status/reason/which_children/count_children/restart_child/terminate_child`.
- Pembatalan bersifat kooperatif; `exit()` di child tetap mengakhiri seluruh proses.

## Argumen skrip

```cplus
if argc() == 0 {
  print("Pakai: cplus program.cp NAMA")
} else {
  let nama = arg(0)
  print("Halo, ${nama}!")
  let umur = int(arg(1))
}
```

Argumen pertama skrip adalah `arg(0)`. Semua argumen selalu berupa string; konversikan dengan
`int(...)` jika perlu angka. Opsi interpreter (`-h`, `-v`, `-e`) hanya dibaca sebelum nama file;
setelah nama file, argumen diteruskan ke skrip. Untuk parsing flag dan validasi tipe, pakai modul
bawaan `argparse` (lihat [Modul argparse](#modul-argparse)).

## CLI / VM

```bash
cplus main.cp                       # default VM
cplus --ast main.cp                 # fallback AST
cplus compile main.cp -o main.cpc   # compile bytecode
cplus execute main.cpc arg1         # jalankan .cpc
cplus --no-cache --vm main.cp       # tanpa cache
cplus --cache-dir /tmp/cpcache --vm main.cp
```

Catatan: `.cpc` tervalidasi versi/build/arsitektur; cache stale/corrupt/read-only fallback ke compile normal. `--check` tidak menulis cache.

## Batasan penting

- Integer 64-bit; literal di luar rentang ditolak saat parse (maksimum `9223372036854775807`;
  `9223372036854775808` hanya sah sebagai magnitudo `-9223372036854775808`). Overflow
  aritmetika dilaporkan sebagai error runtime `integer overflow` (bisa ditangkap
  `try/catch`), bukan wrap/crash. Float memakai presisi `double`.
- Fungsi modul native seperti `json.parse` belum dapat dipakai sebagai nilai fungsi.
- Modul `regex` memakai POSIX ERE: tanpa lazy quantifier, lookaround, named group, atau `\d`;
  pola/teks (string atau bytes) tidak boleh mengandung byte NUL dan tidak ada batas waktu eksekusi.
- Literal string menolak byte NUL; gunakan literal `bytes` (`b"..."`) atau nilai `bytes` runtime.
- OOP: class hanya top-level, single inheritance, tanpa metaclass, abstract/interface, atau cycle
  collector. Class attribute/method (`static`), field default per-instance, `property`,
  `isinstance`/`classof`, dan hook operator/protokol sudah tersedia; member privat hanya konvensi
  `_nama`. Instance hanya hashable jika memiliki `__hash__`; class/bound method/property unhashable
  serta instance/class/bound method/property tidak dapat di-JSON, CSV, atau di-marshal
  multiprocessing. `class X(Process)` belum didukung.
- Tidak ada operator pangkat; gunakan `math.pow`.
- C+ saat ini baru diuji dan dirilis untuk Linux (x86_64/aarch64); belum ada build Windows native.
