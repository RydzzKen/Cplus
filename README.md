<div align="center">

<img src="./assets/cplus-banner.svg" alt="C+ Runtime" width="100%">

<p>Bahasa pemrograman ringan yang dapat diperluas, diinterpretasi, dan dibangun dari nol dalam C.</p>

<p>
  <a href="https://github.com/RydzzKen/cplus/actions/workflows/ci.yml">
    <img src="https://github.com/RydzzKen/cplus/actions/workflows/ci.yml/badge.svg" alt="CI">
  </a>
  <img src="https://img.shields.io/badge/Language-C11-blue.svg" alt="Language C11">
  <img src="https://img.shields.io/badge/Version-2.1.1-orange.svg" alt="Version 2.1.1">
  <img src="https://img.shields.io/badge/Platform-Linux-lightgrey.svg" alt="Platform Linux">
  <img src="https://img.shields.io/badge/License-MIT-green.svg" alt="MIT License">
</p>

<p>
  <a href="#memulai">Mulai</a> |
  <a href="#tur-sintaks">Sintaks</a> |
  <a href="#library-standar">Library</a> |
  <a href="docs/cheatsheet.md">Cheat sheet</a> |
  <a href="#contoh">Contoh</a> |
  <a href="https://github.com/RydzzKen/cplus-registry">Registry</a>
</p>

</div>

---

**C+** adalah bahasa pemrograman kecil yang diinterpretasi, ditulis dalam C dari nol:
lexer, parser, dan evaluator berbasis AST. Runtime dasarnya memakai C11/POSIX; dukungan
HTTP dan hash OpenSSL tersedia sebagai dependensi build opsional.

```
fn fib(n) {
  if n < 2 { return n }
  return fib(n - 1) + fib(n - 2)
}

for i in range(10) {
  print("fib(${i}) = ${fib(i)}")
}
```

## Fitur

- Variabel (`let`), fungsi, rekursi, dan **closure**
- `if` / `else if` / `else`, `while`, `for ... in` untuk array, dictionary (key), string, bytes,
  tuple, set, dan range, `break`, `continue`
- String kutip ganda/tunggal (boleh multi-baris) dengan interpolasi: `"Halo, ${nama}!"`
- Array/list, dictionary, dan angka desimal (`float`)
- Tipe `bytes` (literal `b"..."`), `tuple`, `set`, dan `range` sebagai nilai kelas satu, plus
  operator `in` / `not in`
- Operator `+ - * / %`, perbandingan, `and` / `or` / `not` (dengan short-circuit), dan assignment
  majemuk `+=` `-=` `*=` `/=` `%=`
- **Sistem modul**: `import "math"`, modul proyek, dan path relatif
- **Export modul**: `export fn`, `export async fn`, `export let`, dan `export class` membatasi
  simbol publik modul; modul tanpa `export` tetap kompatibel dengan semua deklarasi top-level terbuka
- **Class / OOP**: `class` dengan `self` eksplisit, single inheritance `extends`, `super`,
  bound/unbound method, `__init__`, field default per-instance, class attribute dan
  `static fn`/`static async fn`, descriptor `property(getter [, setter])`, hook protokol
  (`__getattr__`, `__setattr__`, `raw_setattr`, `__len__`, `__getindex__`/`__setindex__`,
  `__enter__`/`__exit__`), hook operator/protokol (`__str__`, `__eq__`/`__ne__`, `__hash__`,
  operator aritmetika dan perbandingan beserta reverse-nya, `__iter__`, truthiness dari `__len__`),
  `isinstance`/`classof`, serta method async
- `__FILE__` berisi path absolut file yang sedang dieksekusi; nilainya mengikuti modul tempat kode ditulis
- Library standar yang ditulis dalam C+ sendiri (`math`, `text`, `logging`, `pathlib`, `itertools`)
- Modul `pathlib` untuk path POSIX berbasis objek: atribut `name`/`stem`/`suffix`/`parts`/`parent`,
  operasi `joinpath`/`with_suffix`/`relative_to`, serta `glob`, `rglob`, `resolve`, dan operasi
  filesystem `read_text`/`write_text` (string) / `read_bytes`/`write_bytes` (biner) / `mkdir`/`unlink`
- Modul `itertools` untuk operasi urutan dan kombinatorika: `chain`, `compress`, `islice`,
  `pairwise`, `batched`, `accumulate`, `groupby`, `zip`, `product`, `permutations`,
  `combinations`, serta iterator tak hingga `count`, `cycle`, dan `repeat`
- Modul `regex` (POSIX ERE): `match`, `search`, `find_all`, `replace`, dan `split`
- Modul `uuid` (RFC 4122/9562): `v4`, `v7`, `is_valid`, `parse`, `to_bytes`, `from_bytes`, `version`, dan `variant`
- Modul `binary` ala Python `struct`: `pack`, `unpack`, `unpack_one`, `size`, dengan endianness dan pengulangan
- Modul `csv` (RFC 4180): `parse`, `parse_objects`, `stringify`, `read`, `read_objects`, dan `write`
- Modul `argparse` (bawaan): `create`, `add`, `find_spec`, `usage`, `set_help`, `convert_value`, dan `parse` untuk flag panjang/pendek, tipe `string`/`int`/`float`/`bool`, nilai default, flag wajib, `--flag=nilai`, `--`, serta `-h`/`--help`
- Modul `logging` terstruktur: level DEBUG–CRITICAL, instance logger, handler console/file/fungsi, dan field dictionary
- Modul `compression_native` (butuh zlib): gzip, zlib, raw deflate, `crc32`, dan `adler32`
- Modul `process` untuk output mentah tanpa newline (`write`, `write_err`, `flush`) dan pipeline proses eksternal tanpa shell (`spawn`, `read`, `read_err`, `write` stdin, `wait`, `kill`, `close`, `pid`, `last_error`)
- Builtin `float()` dan `ord()`, plus `text.chars()` untuk memecah string UTF-8 per karakter
- `try` / `catch` / `finally` untuk menangani error dan membersihkan resource, plus
  `exit([code])` untuk berhenti dengan kode status, `error(pesan)` untuk error yang dapat ditangkap,
  dan `Ctrl+C` (`KeyboardInterrupt`) yang juga dapat ditangkap
- **Coroutine** dengan `async fn`, operator `await`, dan `spawn(fn, ...)`
- Modul `threading` lengkap: thread sebagai objek, lock/event/condition/barrier/semaphore, timer, thread-local, `thread_cancel`, dan `switch_interval`
- Modul `multiprocessing` untuk paralelisme multicore: `Process`, `Queue`, `Pipe`, `Pool`, sync lintas proses (`Lock`/`Event`/`Semaphore`/`Barrier`), `with`, `Manager` (`Namespace`/`dict`/`list`/`Queue`), `shared_memory`, `Value`, `Array`, serta start method `fork`/`spawn`/`forkserver`
- **Supervisor gaya OTP**: driver native `supervisor_native` dan paket external `supervisor` dengan strategi `one_for_one`, `one_for_all`, dan `rest_for_one`
- **Bytecode VM** (default) dengan cache `.cpc` otomatis, fallback AST (`--ast`), dan CLI `compile`/`execute`
- **Prompt CLI interaktif**: driver native `inquirer_native` (`read_key`, `is_tty`) dan paket external `inquirer` (`text`, `confirm`, `select`, `checkbox`, `secret`) dengan UI berwarna ala InquirerPy (`?`, `❯`, radio `◉`/`◯`) dan `KeyboardInterrupt` yang dapat ditangkap
- Worker pool terbatas untuk operasi blocking `fs`, `shell`, dan `http`;
  evaluator tetap satu-runnable-at-a-time
- **Argumen baris perintah** untuk skrip (`argc()`, `arg(i)`), REPL, dan `-e` untuk kode satu baris
- Pesan error dengan nama file, nomor baris, dan cuplikan kode
- **Pembaruan runtime** lewat `cplus upgrade` (binary release untuk Linux x86_64/aarch64,
  fallback build dari source), terpisah dari `cplus update` untuk modul registry
- Installer source satu langkah lewat `install.sh`

Lihat [cheat sheet C+](docs/cheatsheet.md) untuk ringkasan sintaks, fungsi bawaan, modul, dan CLI.
Panduan modul `threading` ada di [docs/threading.md](docs/threading.md), multiprocessing di
[docs/multiprocessing.md](docs/multiprocessing.md), dan supervisor native di
[docs/supervisor.md](docs/supervisor.md).
Extension VS Code di [`editors/vscode/`](editors/vscode/README.md) menyediakan syntax highlighting,
diagnostik sintaks, dan autocomplete.

## Memulai

Butuh `gcc` (atau compiler yang mendukung C11) dan `make`. `libcurl` dan OpenSSL
opsional; tanpanya interpreter tetap bisa dibangun, tetapi fitur HTTP atau hash
yang bergantung padanya tidak tersedia. OpenSSL `libcrypto` dipakai untuk hash,
sedangkan `libssl` untuk TLS di modul `net`.

```sh
git clone https://github.com/RydzzKen/Cplus.git
cd Cplus
make
./cplus examples/hello.cp        # Hello, World!
```

Cara lain menjalankan:

```sh
./cplus                          # REPL interaktif
./cplus skrip.cp budi 20         # skrip dengan argumen
./cplus -e 'print(1 + 2)'        # kode langsung
./cplus --check skrip.cp         # cek sintaks tanpa menjalankan skrip
./cplus --help
```

### Memasang dan memperbarui

Untuk instalasi awal tanpa `git clone`, unduh script installer lalu jalankan:

```sh
curl -fsSLo "$HOME/cplus-install.sh" https://raw.githubusercontent.com/RydzzKen/Cplus/master/install.sh
sh "$HOME/cplus-install.sh"
```

Script memasang ke `$HOME/.local` di Linux biasa, atau `$PREFIX` di Termux, tanpa `sudo`.
Untuk memilih lokasi lain, tambahkan `--prefix /path/tujuan`. Tambahkan `--branch REF` atau
`--tag v1.2` untuk memilih sumber selain `master`. Di Termux, siapkan compiler dan alat build
terlebih dahulu, misalnya `pkg install clang make tar curl`.

Setelah terpasang, perbarui interpreter dengan:

```sh
cplus upgrade --check   # lihat versi terbaru tanpa mengubah apa pun
cplus upgrade           # unduh binary release dan pasang
cplus upgrade --source  # paksa build dari source (butuh compiler)
```

Jalur binary release tidak menjalankan `make`: C+ mengunduh arsip rilis, memverifikasi
checksum, lalu memasang binary dan library secara atomik. `--source` (atau fallback otomatis
untuk Termux/musl) mengunduh arsip source, membangunnya dengan `make`, lalu memasang binary
dan library secara atomik.

```text
[1/4] Checking for prebuilt binary... not available for this platform
[2/4] Downloading source (branch: master)... done (1.2 MB)
[3/4] Building with gcc... done in 3.4s (log: /tmp/cplus-build.log)
[4/4] Installing binary and library... done

OK C+ upgraded: 1.1 -> 1.2
  Binary  : /home/user/.local/bin/cplus
  Library : /home/user/.local/share/cplus/lib
  Build   : source (log: /tmp/cplus-build.log)
```

Warna ANSI aktif otomatis di terminal. Gunakan `--color=always|never` atau `--no-color`
untuk memaksa, dan `--quiet` untuk hanya menampilkan baris hasil akhir. Saat build gagal,
ringkasan error beserta path log lengkap ikut ditampilkan. Di Termux, log build memakai
`$TMPDIR` atau `$PREFIX/tmp`; jika keduanya tidak bisa ditulis, C+ memakai
`$HOME/.cache/cplus/cplus-build.log`.

`cplus upgrade` menampilkan konfirmasi sebelum memasang bila dijalankan di terminal.
Gunakan `-y`/`--yes` untuk melewatinya; saat bukan terminal (skrip/CI) konfirmasi dilewati
otomatis. Jika versi sudah terbaru, tidak ada yang dipasang dan perintah selesai dengan
status `0`; gunakan `--force` untuk memasang ulang.

Memasang versi yang lebih lama dari yang terpasang adalah **downgrade**: perintah berhenti
dengan petunjuk `--force`/`--downgrade` bila keduanya tidak diberikan (termasuk untuk
`--source --version TAG`). Dengan `--downgrade` (atau `--force`), prompt dan peringatan
menyebutkan downgrade secara eksplisit beserta hilangnya fitur versi baru, dan baris hasil
akhir memakai kata yang sesuai: `upgraded`, `downgraded`, atau `reinstalled`. Tag yang tidak
ditemukan dilaporkan dengan nama tag dan daftar tag yang tersedia, bukan error HTTP mentah.

Bila prefix tujuan tidak bisa ditulis — misalnya instalasi di `/usr/local` milik root di
desktop — `cplus upgrade` berhenti di awal, sebelum mengunduh apa pun. Di terminal, proses
direstart sekali dengan `sudo` memakai path absolut binary-nya (bukan bergantung pada `PATH`
milik sudo); di luar itu, pesan error menampilkan perintah `sudo <binary> upgrade ...` lengkap
beserta opsi aslinya, atau pilihan `--prefix "$HOME/.local"` yang bisa ditulis tanpa root.

`cplus upgrade` memasang binary release bila tersedia untuk platform tersebut
(Linux x86_64/aarch64, glibc), lalu otomatis memakai build dari source untuk platform lain
seperti Termux. Binary glibc membutuhkan `libcurl` dan `libssl` yang kompatibel; kalau tidak
tersedia, gunakan `cplus upgrade --source`. `--check` mengembalikan `0` bila sudah terbaru, `1`
bila ada pembaruan, dan `2` bila gagal memeriksa. `cplus update` **hanya** memperbarui modul
registry; gunakan `cplus upgrade` untuk interpreter.

Jika setelah upgrade perintah `cplus` masih menjalankan versi lama, berarti ada binary lain
yang lebih dulu di `PATH`. Jalankan `hash -r`, lalu pastikan direktori `bin` dari lokasi
instalasi berada di depan `PATH`.

Sebaiknya tinjau `install.sh` sebelum menjalankannya. File sementara memakai `TMPDIR` jika bisa ditulis,
dan jika tidak, memakai `$HOME/.cache/cplus/tmp`.

Instalasi manual dari checkout source juga tetap tersedia:

```sh
sudo make install                # ke /usr/local/bin dan /usr/local/share/cplus
make install PREFIX=$HOME/.local # tanpa root
sudo make uninstall
```

`make install` memasang binary `cplus` dan library standar secara atomik. `PREFIX` ikut dikompilasi
ke binary, dan library juga dicari secara relatif (`<bin>/../share/cplus/lib`), jadi
`import "math"` tetap ketemu meskipun binary dipindahkan ke prefix lain. Variabel `DESTDIR`
didukung untuk keperluan pengemasan.

Library standar dicari berurutan di:

1. `$CPLUS_HOME/lib` (untuk mengganti secara manual)
2. `lib/` di samping binary (supaya `make` lalu jalan di folder yang sama tetap bisa)
3. `<folder binary>/../share/cplus/lib` (layout `bin/` + `share/`, termasuk hasil upgrade)
4. `<PREFIX>/share/cplus/lib`

Modul proyek dicari di `modules/` di samping skrip utama, lalu modul pengguna di
`~/.local/share/cplus/modules` (hasil `cplus install`).

## Tur sintaks

### Dasar

```
# komentar sampai akhir baris
let nama = "dunia"
let umur = 20
nama = "C+"                     # assign ulang (harus sudah di-let)
umur += 1                       # sama dengan umur = umur + 1

print("Halo, ${nama}!")         # interpolasi ekspresi: ${umur + 1}
print("harga: $$5, kurung: {ok}")   # $$ = tanda dolar, { } biasa tetap apa adanya

let paragraf = "baris satu
baris dua"                       # string boleh multi-baris

print("satu"); print("dua")      # ';' juga pemisah statement
```

**`__FILE__`.** Variabel bawaan ini berisi path absolut file sumber yang sedang dieksekusi. Nilainya
mengikuti file tempat kode ditulis: kode di dalam modul melihat path modul itu, bukan file yang
mengimpornya.

```
let app = __FILE__
print(app)                       # /path/ke/skrip.cp
```

Di REPL nilainya `<repl>`, dengan `cplus -e` nilainya `<command line>`, dan saat file dijalankan
lewat path relatif nilainya tetap path absolut hasil resolusi.

**Escape string.** Di dalam `"..."` atau `'...'` backslash menulis karakter khusus:

| Tulisan | Hasil |
|---|---|
| `\"` | tanda kutip `"` |
| `\'` | tanda kutip `'` |
| `\\` | backslash `\` |
| `\n`, `\t`, `\r` | baris baru, tab, carriage return |
| `\xNN` | satu byte hex `NN` (mis. `\x41` = `A`, `\x1b` = ESC) |
| `\ooo` | satu byte oktal (1–3 digit, mis. `\033` = ESC; maksimum `\377`) |
| `\uXXXX` | satu karakter Unicode dari 4 digit hex, dikodekan UTF-8 (mis. `\u00e9` = `é`) |
| `\$` | tanda dolar `$` (tidak memulai interpolasi; `$$` juga bisa) |

Kutip ganda dan tunggal setara: sama-sama mendukung escape dan interpolasi `${...}`. Pilih yang
membuat isi string tidak perlu di-escape, misalnya `"it's"` atau `'dia "hebat"'`. String boleh
melewati banyak baris; baris baru ikut menjadi isi string dan indentasinya tidak dibuang.

Escape lain dibiarkan apa adanya, jadi `"C:\dir"` tetap `C:\dir`. Hal yang sama berlaku untuk `\x`/`\u`
yang tidak diikuti digit hex yang cukup (`"\xZZ"` tetap `\xZZ`). Literal string biasa menolak NUL
(`\0`, `\x00`, `\000`, dan `\u0000`); gunakan literal `bytes` (`b"..."`) atau nilai `bytes` runtime
untuk data biner. String dan bytes menyimpan panjang eksplisit, jadi nilai runtime dari modul seperti
`fs` dan `crypto` boleh berisi byte NUL. Pasangan surrogate (`\uD83D\uDE00` = 😀) didukung.
Hati-hati dengan backslash di akhir string:
`"C:\"` tidak tertutup (kutipnya ikut ter-escape), tulis `"C:\\"`. Sebelum ada escape, `\n` di dalam string tampil
apa adanya sebagai dua karakter; sekarang berarti baris baru.

```
print("dia bilang \"halo\"\nbaris dua")
```

Tipe nilai: **angka** (integer 64-bit), **float** (64-bit), **string**, **bytes**, **boolean**
(`true`/`false`), **`nil`**, **array**, **dictionary**, **tuple**, **set**, **range**, dan **fungsi**.
Tipe nilai juga mencakup `task` untuk hasil pemanggilan async, `class`, instance class, dan
`property`. Nilai yang dianggap salah di kondisi:
`false`, `nil`, angka nol, `""`, `b""`, serta array/dictionary/tuple/set/range yang kosong. Sisanya benar.

### Bytes, tuple, set, dan range

```
let data = b"Halo\x00\xff"       # literal bytes, boleh berisi byte NUL
print(type(data), len(data), data[0], data[-1])  # bytes 6 72 255

let b2 = data + b"!"             # gabung bytes
let b3 = b"ab" * 3               # ulang bytes
let buf = bytes(4)               # 4 byte NUL
let dari_array = bytes([65, 0, 66, 255])

let t = (1, "dua", b"tiga")      # tuple
let satu = (1,)                  # tuple satu elemen
let kosong_t = ()                # tuple kosong
let t2 = tuple([1, 2])           # dari iterable

let s = set([1, 2, 2, 3])        # set; duplikat diabaikan
s.add(4)
s.discard(99)
print(2 in s, 9 not in s, len(s))

let r = range(1, 10, 2)          # nilai range: 1, 3, 5, 7, 9
print(r[0], r[-1], len(r), 5 in r)
```

- Literal `bytes` memakai awalan `b` sebelum kutip (`b"..."` atau `b'...'`). Tidak ada
  interpolasi `${...}` di dalamnya; semua escape string didukung dan byte NUL (`\0`, `\000`,
  `\x00`, `\u0000`) diperbolehkan. Literal string biasa tetap menolak NUL.
- `bytes` immutable: indeks/iterasinya menghasilkan angka byte `0..255`, `len(b)` adalah jumlah byte,
  indeks negatif didukung, dan `b` boleh digabung (`+`) atau diulang (`*`) dengan angka.
  `bytes(...)` menerima string/bytes (interpretasi ulang byte mentah), angka panjang (membuat
  sekian byte NUL), atau array/tuple/set/range berisi angka `0..255`.
- `tuple` immutable: literal `()`, `(nilai,)`, `(a, b, ...)` dan konstruktor `tuple(iterable)`.
  Indeks/iterasi dan indeks negatif didukung; `+` menggabungkan tuple dan `*` mengulangnya.
- `set` mutable dan memakai semantik referensi seperti array/dictionary. Buat dengan `set()` atau
  `set(iterable)` (tidak ada literal `{...}` untuk set). Elemen harus hashable: `nil`, boolean,
  angka, float, string, bytes, range, tuple yang seluruh elemennya hashable, atau instance class
  yang memiliki hook `__hash__`. Metode/global:
  `s.add(v)` / `add(s, v)`, `s.remove(v)` / `remove(s, v)` (error kalau absen),
  `s.discard(v)` / `discard(s, v)`, dan `s.contains(v)` / `contains(s, v)`.
- `range(stop)`, `range(start, stop)`, dan `range(start, stop, step)` sekarang mengembalikan nilai
  `range` kelas satu, bukan hanya sintaks `for`. `step` tidak boleh nol; `stop` eksklusif. Nilai range
  immutable, mendukung `len`, indeks (termasuk negatif), iterasi, dan membership `in`.
- `==`/`!=` untuk `bytes`/`tuple` membandingkan isi secara struktural; `set` membandingkan
  keanggotaan tanpa memperhatikan urutan; `range` membandingkan `start`, `stop`, dan `step`.
  `array`/`dictionary` tetap membandingkan identitas referensi. `bytes` dan `string` adalah tipe
  berbeda sehingga `b"abc" == "abc"` bernilai `false`; konversi eksplisit dengan `bytes("abc")`
  atau `str(b"abc")`.
- `in`/`not in` bekerja untuk array, tuple, set, dictionary (key), string/bytes (substring),
  bytes (angka byte atau substring bytes), dan range (angka). `for ... in` juga menerima bytes
  (menghasilkan angka byte), tuple/set (nilai), dan range (angka).

### Array, dictionary, dan float

```
let angka = [10, 2.5, 30]
print(angka[1])                 # 2.5
angka[0] = 12

let user = {"nama": "Budi", "aktif": true}
print(user["nama"], user.aktif) # Budi true
user["umur"] = 20

print(1.5 + 2, 7 / 2.0)        # 3.5 3.5
```

Indeks array dimulai dari 0. `len(...)` menerima string, bytes, array, dictionary, tuple, set, dan
range. Nilai di luar indeks array menghasilkan `nil`; assignment array harus menunjuk indeks yang
sudah ada. Array, dictionary, dan set disalin sebagai referensi sehingga assignment elemen terlihat
lewat variabel lain yang menunjuk koleksi yang sama. Kunci dictionary harus string atau bytes;
keduanya tipe berbeda (`"a"` bukan `b"a"`).

### Operator

Dari prioritas tertinggi ke terendah:

| Operator | Keterangan |
|---|---|
| `-x` | negasi |
| `*` `/` `%` | kali, bagi bulat (dibulatkan ke arah nol), sisa bagi |
| `+` `-` | tambah, kurang. `+` menyambung string kalau salah satu sisi string |
| `<` `>` `<=` `>=` `==` `!=`, `in`, `not in` | perbandingan dan membership. `==` bisa untuk semua tipe (`1 == "1"` itu `false`) |
| `not` | |
| `and` | short-circuit, hasilnya salah satu operand |
| `or` | short-circuit, hasilnya salah satu operand |

Karena `and` / `or` mengembalikan operand, `nama or "anonim"` bisa dipakai sebagai nilai default.

Assignment majemuk `+=`, `-=`, `*=`, `/=`, `%=` bisa dipakai untuk variabel, indeks array, dan
member/key dictionary (mis. `PORT += 1`, `a[i] *= 2`, `d.k -= 1`). Operator dasarnya sama persis
dengan operator biner biasa — termasuk overflow integer, error bagi-nol, dan `+=` pada string yang
menyambung teks. Target dibaca dan ditulis satu kali.

### Percabangan dan perulangan

```
if x > 10 {
  print("besar")
} else if x > 5 {
  print("sedang")
} else {
  print("kecil")
}

while kondisi { ... }

for i in range(5) { ... }            # 0 sampai 4
for i in range(1, 11) { ... }        # 1 sampai 10
for i in range(10, 0, -3) { ... }    # 10, 7, 4, 1

let lagu = ["intro", "reff", "outro"]
for bagian in lagu { print(bagian) }

let harga = {"apel": 3000, "jeruk": 2500}
for buah in harga { print(buah, harga[buah]) }   # key dictionary, urutan insertion

for huruf in "halo" { print(huruf) }             # satu byte per iterasi

while true {
  if selesai { break }
  if lewati { continue }
}
```

`range(...)` adalah nilai kelas satu dan juga bisa dipakai di dalam `for`. `for nama in array`
mengiterasi isi array dari awal hingga akhir; variabel loop dibuat baru di setiap iterasi. Untuk
dictionary, variabel loop berisi key dalam urutan insertion (sama seperti `keys(d)`); daftar key
disalin sebelum loop mulai, jadi menambah entri baru di badan loop tidak akan dikunjungi. Untuk
string, variabel loop berisi string 1-byte per iterasi (konsisten dengan `len`/`substr` yang
berbasis byte). Untuk bytes, variabel loop berisi angka byte `0..255`; tuple dan set menghasilkan
nilai elemen; range menghasilkan angka dalam rentangnya.

### Fungsi dan closure

```
fn tambah(a, b) {
  return a + b
}

fn buat_counter() {
  let n = 0
  return fn() {            # fungsi anonim, mengingat `n`
    n = n + 1
    return n
  }
}

let c = buat_counter()
c()
print(c())                  # 2
```

Parameter terakhir dan seterusnya boleh memiliki nilai default, misalnya
`fn sapa(nama, awalan = "Halo") { ... }`. Nilai default dihitung saat fungsi
dipanggil; ekspresinya boleh memakai parameter sebelumnya.

Fungsi bawaan global (`print`, `len`, `int`, `str`, `type`, `input`, `argc`, `arg`, `substr`,
`push`, `keys`, `chr`, `spawn`, `exit`, `bytes`, `tuple`, `set`, `range`, `add`, `remove`,
`discard`, `contains`, `property`, `isinstance`, `classof`) juga bisa dipakai sebagai nilai:

```
let f = len
print(f("abc"))                       # 3

fn apply(g, x) { return g(x) }
print(apply(int, "42"))               # 42
```

`type(len)` adalah `"function"` dan `len == len` adalah `true`. Mendefinisikan nama sendiri
(mis. `let len = fn(x) { ... }`) tetap mengalahkan builtin dengan nama yang sama. Fungsi dari
modul native (mis. `json.parse`) tetap hanya bisa dipanggil langsung, belum bisa disimpan
sebagai nilai; `spawn` tidak bisa men-spawn fungsi bawaan.

### Async / await

```
async fn ambil_nilai(n) {
  return n * 2
}

let task = ambil_nilai(21)  # pemanggilan menjadwalkan fungsi dan menghasilkan task
print(await task)           # 42

let juga_task = spawn(fn(n) { return n + 1 }, 41)
print(await juga_task)      # 42
```

`async fn` boleh bernama atau anonim (`async fn(n) { ... }`). Memanggilnya
langsung menjadwalkan coroutine dan mengembalikan nilai bertipe `task`;
`await` menunggu task lalu menghasilkan nilainya. Task dapat di-`await` lebih
dari sekali. Jika fungsi async gagal dan error tidak ditangkap di dalamnya,
error dilemparkan saat task di-`await`, sehingga dapat ditangani oleh
`try/catch` pemanggil. `spawn(fn, arg, ...)` juga tersedia untuk menjadwalkan
fungsi biasa. `await` atas nilai non-task mengembalikan nilai itu langsung;
ini berguna untuk nilai dari API yang tetap sinkron. API `fs`, `shell`, dan `http` tetap mengembalikan
hasil secara sinkron agar kode lama kompatibel; operasi blocking-nya dikerjakan
worker sehingga coroutine lain dapat berjalan saat pemanggil menunggu.
Contoh yang bisa langsung dijalankan: [`examples/async.cp`](examples/async.cp).

### try / catch / finally

```
try {
  let res = http.get("https://example.com")
  print(res.status_code)
  print(10 / 0)
} catch e {
  print("gagal: ${e}")     # e = pesan error (string), mis. "Error line 4: division by zero"
} finally {
  print("selesai")         # selalu jalan
}
```

Error saat program jalan (bagi nol, variabel tidak ada, argumen salah, `http` gagal, modul tidak ketemu,
rekursi terlalu dalam) menghentikan blok `try` dan menjalankan blok `catch`. `return`, `break`, dan `continue`
di dalam `try` bekerja seperti biasa, `try` boleh bersarang, dan variabel `catch` hanya hidup di blok `catch`.
Error di dalam blok `catch` tidak ditangkap oleh `try` yang sama. Parse error pada skrip utama (salah tulis kode)
tidak bisa ditangkap. `try`, `catch`, dan `finally` adalah kata kunci, jadi tidak bisa jadi nama variabel.
`catch` wajib diikuti nama variabel; namanya bebas (mis. `catch err { ... }` maupun `catch e { ... }`),
karena yang penting adalah variabel itu yang menerima pesan error di blok `catch`.

`try` harus diikuti `catch`, `finally`, atau keduanya. `finally` boleh dipakai tanpa `catch`:

```
try {
  print("coba")
} finally {
  print("selalu jalan")
}
```

`finally` selalu dijalankan, termasuk saat blok `try` sukses, error tertangkap, error tidak tertangkap,
dan saat `return`/`break`/`continue` keluar dari blok `try` atau `catch`. Error di dalam `finally`
menggantikan error/alur sebelumnya. `return`, `break`, atau `continue` yang lolos keluar dari `finally`
adalah error.

`exit([code])` menghentikan program dengan kode status 0–255 (default `0`). Blok `finally` yang aktif
tetap dijalankan, tetapi `exit` tidak dapat ditangkap `catch`. Karena proses berhenti segera, thread
non-daemon tidak ditunggu; hentikan thread secara eksplisit bila perlu cleanup.

`Ctrl+C` (SIGINT) melempar error `"KeyboardInterrupt"` yang dapat ditangkap `try/catch`:

```
try {
  while true { }
} catch err {
  if err == "KeyboardInterrupt" { print("berhenti") }
}
```

Bila tidak ditangkap, program berhenti dengan status `130` (tetap menjalankan blok `finally` yang aktif).
Interupsi hanya diperiksa di titik kooperatif (akhir statement, kepala loop, `park`/`sleep`), jadi
panggilan native yang panjang (mis. `http.get`) baru berhenti setelah selesai — sama seperti batasan
`thread_cancel`.

Untuk error yang tidak ditangkap `try/catch`, interpreter menampilkan nama file, nomor baris, dan cuplikan
baris sumber. Pesan parse error juga menyebut apa yang ditemukan (mis. `found end of file`) dan, untuk
blok yang belum ditutup, baris pembuka bloknya. Di REPL lokasinya ditandai `<repl>`; kode yang dijalankan
dengan `-e` ditandai `<command line>`. Error yang ditangkap tetap tersedia sebagai pesan singkat di
variabel `catch`.

### Class dan OOP

```
class Hewan {
  fn __init__(self, nama, suara = "...") {
    self.nama = nama
    self.suara = suara
  }
  fn bicara(self) { return self.nama + ":" + self.suara }
}

class Kucing extends Hewan {
  fn __init__(self, nama) { super.__init__(nama, "meong") }
  fn bicara(self) { return super.bicara() + "!" }
  async fn tunggu(self) { return self.nama }
}

let k = Kucing("Mimi")
print(k.bicara())            # Mimi:meong!
let f = k.bicara             # bound method: self otomatis
print(f())                   # Mimi:meong!
let u = Kucing.bicara        # unbound method: self diberikan eksplisit
print(u(k))                  # Mimi:meong!
print(type(k), type(Kucing)) # Kucing class
print(k, Kucing, k.bicara)   # <instance Kucing> <class Kucing> <bound method Kucing.bicara>
print(await k.tunggu())      # Mimi
```

```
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

- Deklarasi `class Nama [extends Parent] { ... }` hanya boleh di level top-level modul/skrip.
  Saat ini mendukung **single inheritance**; parent boleh nama class atau member modul
  (`extends lib.Dasar`). Body class boleh berisi `fn`, `async fn`, `static fn`,
  `static async fn`, field default `nama = expr`, dan class attribute `static nama = expr`.
  Nama member harus unik di dalam satu class; `static` tetap contextual sehingga `static = expr`
  adalah field bernama `static`. `static __init__` ditolak.
- Setiap method non-static wajib punya `self` sebagai parameter pertama. Method bisa punya
  argumen default/kwargs dan boleh `async`; `__init__` selalu sinkron dan otomatis dipanggil saat
  `Nama(...)`, serta harus mengembalikan `nil`. Method static tidak menerima `self` implisit dan
  dapat dipanggil lewat class maupun instance.
- Field default `nama = expr` dievaluasi saat deklarasi class lalu di-deep-clone untuk setiap
  instance, sehingga nilai mutable (array, dictionary, tuple, set) tidak berbagi referensi antar
  instance. Inheritance diterapkan dari parent ke child dengan deklarasi child menang; jika child
  mengganti field warisan dengan method atau class attribute, field instance itu tidak dibuat.
  `static nama = expr` adalah class attribute bersama. `Kelas.nama = nilai` mengubah atau
  menambah class attribute pada class tersebut (termasuk mengubah default field menjadi class
  attribute) tanpa memutasi parent; assignment lewat subclass tidak mengubah parent.
- Saat `obj.x` dibaca, lookup mencari field instance, lalu member class sepanjang rantai parent
  (class attribute/property getter lalu method), lalu `__getattr__`; jika tetap tidak ada, error
  runtime menyebut nama class. Lookup pada class mencari member class sepanjang rantai parent:
  class attribute (termasuk descriptor property), method static sebagai fungsi mentah, dan method
  instance sebagai unbound method. Assignment `obj.x = nilai` memanggil `__setattr__` bila ada;
  tanpa hook itu, property setter pada rantai parent dipanggil lebih dulu, lalu field ditulis.
  Property tanpa setter menghasilkan error. `raw_setattr(obj, "x", nilai)` menulis field instance
  langsung tanpa memanggil `__setattr__` atau setter property.
- Descriptor `property(getter [, setter])` dibuat di body class dengan getter `(self)` dan
  opsional setter `(self, nilai)`; keduanya harus callable. Descriptor disimpan sebagai class
  attribute (bukan field default), `type(Kelas.prop)` adalah `"property"`, dan property tanpa
  setter bersifat read-only.
- Method yang diakses lewat instance menjadi bound method yang otomatis memasukkan `self`;
  lewat class menjadi unbound method yang wajib diberi `self`. `super.member` mencari mulai dari
  parent class tempat method didefinisikan dan menangani method (tetap mengikat `self`), method
  static, class attribute, dan property getter; `super` hanya valid sebagai `super.member`
  langsung di dalam method (termasuk di interpolasi string).
- Hook protokol instance: `__init__`, `__getattr__`, `__setattr__`, `__len__`, `__getindex__`,
  `__setindex__`, `__enter__`, dan `__exit__`. Protokol `with` memanggil `__exit__(self, err)`
  dengan satu argumen berisi `nil` atau pesan error, sama seperti dictionary.
- Hook teks dan operator: `__str__` wajib mengembalikan string dan dipakai oleh `print`, `str`,
  interpolasi `${...}`, penggabungan string, serta pencetakan koleksi bertingkat. `__eq__` dan
  `__ne__` mengembalikan nilai yang dikonversi ke truthiness; `__hash__` wajib mengembalikan angka
  dan membuat instance dapat menjadi elemen set. Kesamaan struktural dan membership
  tuple/set juga memanggil hook tersebut pada elemen instance. Operator `+`, `-`, `*`, `/`, `%`
  dan perbandingan `<`, `<=`, `>`, `>=` memakai hook `__add__`, `__sub__`, `__mul__`,
  `__truediv__`, `__mod__`, `__lt__`, `__le__`, `__gt__`, `__ge__`, dengan fallback reverse
  `__radd__`, `__rsub__`, `__rmul__`, `__rtruediv__`, `__rmod__`, `__rlt__`, `__rle__`, `__rgt__`,
  `__rge__` saat operand kiri bukan instance yang cocok. `__iter__` harus mengembalikan nilai
  iterable dan dipakai oleh `for`/iterasi; jika ada, `__len__` menentukan truthiness instance dan
  wajib mengembalikan angka.
- `isinstance(nilai, Kelas)` memeriksa instance termasuk subclass (argumen kedua wajib class);
  `classof(x)` mengembalikan class dari instance atau class itu sendiri, dan `nil` untuk nilai
  lain. `type(instance)` mengembalikan nama class, `type(class)` adalah `"class"`, `type(bound)`
  adalah `"function"`, dan `type(property)` adalah `"property"`.
- Instance/class/bound method/property tidak dapat di-JSON, CSV, atau di-marshal multiprocessing
  dan ditolak dengan error yang menyebut tipenya. Privasi member hanya konvensi `_nama`; batas API
  modul tetap ditegakkan oleh `export` (termasuk `export class`).

### Modul

Satu file `.cp` adalah satu modul. Deklarasi `let` dan `fn` di tingkat atas dapat diakses melalui
nama modul. Tambahkan `export` pada deklarasi top-level untuk menandai antarmuka publik modul:

```cplus
# modules/geometri.cp
let pi = 3.14159

fn bantu(x) { return x }

export fn luas_persegi(s) { return s * s }
export fn luas_lingkaran(r) { return pi * r * r }
export let versi = 1
export async fn ambil_versi() { return versi }
export class Persegi {
  fn __init__(self, sisi) { self.sisi = sisi }
  fn luas(self) { return luas_persegi(self.sisi) }
}
```

Jika modul memiliki minimal satu deklarasi `export`, modul menjadi *strict*: hanya nama yang
diekspor yang bisa diakses lewat `geometri.luas_persegi` maupun `from "geometri" use ...`;
nama lain seperti `pi` dan `bantu` tetap privat. Modul lama tanpa `export` tetap terbuka seperti
sebelumnya. `export` hanya boleh di level top-level dan bersifat contextual keyword, sehingga nama
variabel biasa `export` tetap sah.

```cplus
# main.cp
import "math"               # library standar
import "geometri"           # modules/geometri.cp di samping skrip utama
import "./helper.cp"        # path relatif terhadap file yang meng-import

print(geometri.luas_persegi(5))
```

Untuk modul yang lebih besar, gunakan paket (folder) dengan entry `__init__.cp`:

```
modules/
  textkit/
    __init__.cp
    case.cp
    slug.cp
```

```cplus
import "textkit"                 # modules/textkit/__init__.cp
import "textkit.case"            # modules/textkit/case.cp (submodul, tanpa auto-load parent)

from "textkit.case" use title_case   # ambil satu simbol saja
from "textkit.slug" use slugify as s
from "./helper.cp" use hitung         # path relatif juga didukung
from "textkit.case" use title_case, snake_case as snake
```

`import "name"` tetap kompatibel dengan modul satu file (`name.cp`). Pencarian modul juga mencakup library standar, folder `modules/` di samping skrip utama, dan `~/.local/share/cplus/modules/`.

Dimuat sekali walau di-import berkali-kali. Path absolut, segmen `..`, dan import melingkar ditolak. `from "spec" use Nama [as Alias] [, ...]` bisa mengambil beberapa simbol sekaligus. Jika simbol yang diminta tidak ada, C+ memberi error jelas seperti `module "textkit.case" has no symbol "title_case"`.

### Modul eksternal

Pasang modul berdasarkan nama dari [registry C+](https://github.com/RydzzKen/cplus-registry):

```sh
cplus install nama_modul
cplus install modul1 modul2 modul3
cplus update harbor
cplus update
cplus update --yes --force
cplus list
cplus show harbor
cplus list --available
cplus search kata
```

Installer mengambil alamat Git dan commit yang dipatok dari registry, lalu memasang modul ke
`~/.local/share/cplus/modules/`. Modul satu file dipasang sebagai `<nama>.cp`; paket multi-file
(opsional) dipasang sebagai folder `<nama>/` dengan entry `__init__.cp` dan file pendamping yang
terdaftar di manifest/registry. Setelah terpasang, gunakan `import "nama_modul"` atau
`from "nama_modul.submodul" use Simbol` seperti modul lain.
Perintah ini menerima satu atau lebih nama; setiap modul dicoba dipasang dan perintah mengembalikan
error jika ada yang gagal.

Registry dapat menandai sebuah paket sebagai aplikasi dengan `"app": true`. Paket seperti ini
tetap dipasang sebagai modul, tetapi `cplus install` juga membuat launcher executable di
`~/.local/bin/<nama>`:

```json
"bytemark": {
  "git": "https://github.com/RydzzKen/bytemark.git",
  "version": "1.1.0",
  "commit": "<commit>",
  "entry": "bytemark.cp",
  "app": true
}
```

Registry juga dapat menyediakan field metadata opsional `description`, `author`,
`author_email`, dan `license`. Nilainya disimpan ke manifest lokal saat `cplus install`
atau `cplus update`, lalu ditampilkan oleh `cplus show`.

```sh
cplus install bytemark
bytemark foto.png --read-meta
```

Launcher berisi `#!/usr/bin/env cplus` dan `import "bytemark"`, jadi argumen diteruskan langsung ke
script. `cplus update` me-refresh launcher, dan `cplus uninstall` menghapusnya hanya jika file itu
masih launcher buatan C+ (ditandai `# cplus-app-launcher: <nama>`). File dengan nama sama yang bukan
buatan C+ tidak pernah ditimpa. Pastikan `~/.local/bin` ada di `PATH`; installer memberi peringatan
bila belum. Di Termux launcher otomatis dipasang di `$PREFIX/bin`, yang sudah ada di `PATH`.
Direktori launcher bisa ditimpa lewat `CPLUS_BIN_DIR`.
Git harus tersedia di sistem. Paket registry bisa berupa satu file `.cp` (format lama, tetap didukung)
atau paket multi-file dengan `__init__.cp` dan field `files` di registry. Paket multi-file hanya
menyalin file yang terdaftar di `files` (path relatif aman, tanpa symlink/traversal). Registry saat ini
menyediakan `float_utils`, dengan fungsi pembulatan, clamp, interpolasi, dan perbandingan float dengan
toleransi.
Registry juga dapat mencantumkan field opsional `requires_cplus` (constraint versi interpreter,
mis. `">=2.0.0"`) dan `dependencies` (objek nama modul registry ke constraint versinya, mis.
`{"socket": ">=0.2.0"}`). Comparator yang didukung: `>=`, `>`, `<=`, `<`, dan `=`; beberapa
comparator dipisah spasi atau koma serta digabung dengan AND, dan batas atas opsional (contoh
`">=0.2.0, <1.0.0"`). Saat `install`/`update`, C+ menolak modul dengan pesan jelas bila versi
interpreter atau dependency terpasang tidak memenuhi syarat. `cplus install` otomatis memasang
dependency registry yang belum ada secara rekursif (dependency lebih dulu) dan memvalidasi
constraint versinya; siklus dependency ditolak. Dependency yang sudah terpasang tetapi versinya
tidak cocok tidak di-upgrade otomatis, melainkan gagal dengan saran menjalankan
`cplus update NAMA`. Gunakan `cplus install --no-deps MODUL` bila dependency harus dipasang manual
(dependency yang belum ada lalu ditolak). Karena registry menyimpan satu versi terbaru per modul,
constraint dengan batas atas hanya dicek terhadap versi tersebut.
Saat memasang, C+ memakai `TMPDIR` jika tersedia; jika tidak bisa dipakai, file sementara dibuat di
`$HOME/.cache/cplus/tmp` agar tidak bergantung pada akses ke `/tmp`.

`cplus update MODUL...` memperbarui modul yang disebutkan; tanpa nama modul, C+ memperbarui semua modul
registry yang tercatat di manifest instalasi. Versi lama dan baru ditampilkan lalu C+ meminta konfirmasi;
`-y`/`--yes` melewati konfirmasi. `cplus install` membuat manifest untuk pemasangan berikutnya.
Jika file modul berubah sejak instalasi, update melewatinya dengan pesan
`Skipped MODUL (local modifications detected; use --force to overwrite)`. Untuk paket multi-file,
perubahan dideteksi dari checksum setiap file yang terdaftar di manifest. Gunakan `--force` untuk
menimpa perubahan lokal. Instalasi lama tanpa metadata juga dilewati dengan instruksi memakai `--force`.

`cplus uninstall MODUL...` menghapus modul terpasang: file/direktori modul dan entri manifest-nya
dihapus secara aman (bila manifest gagal disimpan, modul dikembalikan). Modul lama/lokal tanpa
entri manifest filenya saja yang dihapus, sedangkan entri manifest yang filenya sudah tidak
ada dibersihkan dari manifest. Seperti `cplus update`, perintah menampilkan daftar modul dan
meminta konfirmasi di terminal; `-y`/`--yes` melewati konfirmasi (wajib bila bukan terminal).

`cplus list` menampilkan modul yang sudah terpasang di `~/.local/share/cplus/modules/`, lengkap
dengan versi dari manifest bila tersedia. `cplus list --available` menampilkan semua modul yang
ada di registry dan menandai modul yang sudah terpasang dengan `(installed)`.
`cplus search KATA` mencari modul registry berdasarkan nama atau deskripsi (substring, tidak
peka huruf besar/kecil); pencarian deskripsi berlaku bila registry menyediakan field deskripsi.
Jika nama modul salah ketik pada `cplus install`/`cplus update`, C+ menyarankan nama terdekat
(mis. `Did you mean 'harbor'? ('harbor' is already installed.)`), atau menampilkan daftar modul
yang dikenal bila tidak ada nama yang cukup dekat. Modul yang tercatat di manifest tetapi
filenya sudah tidak ada di disk dilaporkan sebagai manifest basi (bukan saran typo) dengan
instruksi memulihkannya lewat `cplus install MODUL`; status "terpasang" selalu mengikuti
file di disk, sama seperti `cplus list`.

`cplus show MODUL...` menampilkan detail modul terpasang **tanpa jaringan**: versi,
status (termasuk manifest basi atau file lokal yang tidak tercatat di manifest), lokasi
file/direktori paket, tipe modul/app beserta launcher, entry, sumber Git, commit, checksum, status
perubahan lokal, serta metadata `Requires-Cplus`, `Dependencies`, `Author`, `Author-email`,
`License`, dan `Description` bila tersedia. Metadata registry disimpan ke manifest lokal saat
`install`/`update` (manifest v4 untuk `requires_cplus`/`dependencies`), jadi `cplus show` tetap
cepat dan offline; manifest v1/v2/v3 lama tetap terbaca dan menampilkan petunjuk menjalankan
`cplus update MODUL` untuk mengisi metadata.

```sh
cplus install float_utils
```

```cplus
import "float_utils"
print(float_utils.round_to(19.995, 2))
print(float_utils.is_close(0.1 + 0.2, 0.3, 0.000001))
```

Contoh modul external yang lebih besar adalah **`harbor`** — framework web server kecil di atas modul
bawaan `net`. Source-nya tinggal di repositori registry
[`cplus-registry/packages/harbor`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/harbor)
dan dipasang dengan:

```sh
cplus install harbor
```

Setelah terpasang, modul tersedia untuk semua proyek (`~/.local/share/cplus/modules/harbor.cp`).

```cplus
import "harbor"

let app = harbor.new()
app.get("/", fn(req) { return "Hello from C+" })
app.get("/hello/:name", fn(req) { return "Hello, " + req.params.name })
app.static("/public", "public")   # static files stay inside ./public
app.listen(8080)                  # lokal saja
```

Untuk listen di LAN, ganti baris terakhir dengan `app.listen(8080, "0.0.0.0")`. Host default
`127.0.0.1` hanya menerima koneksi lokal. `"0.0.0.0"` menerima di semua interface;
perangkat lain harus membuka IP LAN komputer server, bukan alamat `0.0.0.0`. Lihat dokumentasi Harbor
untuk detail static file dan keamanan.

Paket external **`sqlite`** menyediakan database SQLite lewat driver `sqlite_native` di interpreter.
Source paket ada di
[`cplus-registry/packages/sqlite`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/sqlite).
Pasang dengan `cplus install sqlite`. Paket memerlukan runtime `libsqlite3`:

```cplus
import "sqlite"

let db = sqlite.open("app.db")
db.exec("CREATE TABLE IF NOT EXISTS notes (id INTEGER PRIMARY KEY, body TEXT)")
db.exec("INSERT INTO notes (body) VALUES (?)", ["halo"])
let notes = db.query("SELECT id, body FROM notes WHERE id = ?", [1])
db.close()
```

Gunakan parameter `?` untuk nilai dari pengguna, bukan menyambungkannya ke teks SQL. Nilai `bytes`
diikat sebagai BLOB dan kolom SQL `BLOB` dikembalikan sebagai `bytes`; `TEXT` boleh berisi byte NUL
dan dikembalikan sebagai string.

Paket external **`inquirer`** menyediakan prompt CLI interaktif ala InquirerPy di atas driver
`inquirer_native` di interpreter. Source paket ada di
[`cplus-registry/packages/inquirer`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/inquirer).
Pasang dengan `cplus install inquirer`:

```cplus
import "inquirer"

let nama = inquirer.text("Siapa nama kamu?", {
  "default": "Anonim",
  "validate": fn(val) {
    if len(val) < 2 { return "Minimal 2 karakter" }
    return true
  }
})
let lanjut = inquirer.confirm("Lanjut?", {"default": true})
let bahasa = inquirer.select("Pilih bahasa:", {
  "choices": ["C+", "Python", "C"],
  "default": "C+"
})
let fitur = inquirer.checkbox("Pilih modul:", {
  "choices": ["harbor", "sqlite", "logging"]
})
```

`select` dan `checkbox` memakai panah atas/bawah, Spasi, dan Enter; `secret` membungkus
`secret.read`/`secret.mask`. Di terminal, prompt otomatis berwarna: `?` hijau, opsi aktif `❯` cyan,
checkbox memakai radio `◉` (terpilih, hijau) dan `◯` (kosong); matikan dengan `"color": false`.
Warna tiap bagian dapat diatur lewat `"style": {"pointer": "yellow", "highlighted": "bold yellow"}`
(token: `questionmark`, `question`, `answer`, `pointer`, `highlighted`, `selected`, `unchecked`,
`default`, `error`). Kursor disembunyikan sementara selama menu `select`/`checkbox` agar tidak
berkedip di bawah daftar. Mode raw terminal dipulihkan setelah tombol, error, atau `Ctrl+C`, dan
`Ctrl+C` menghasilkan error `KeyboardInterrupt` yang dapat ditangkap `try/catch`.

Paket external **`cptorch`** menyediakan operasi tensor dan inference functional/handle-based
(`tensor`, `zeros`, `ones`, `add`/`sub`/`mul`, `matmul`, `relu`, `softmax`, `reshape`,
`load_model`/`forward`, `doctor`). Facade C+ menjalankan worker backend di proses terpisah lewat
loopback memakai primitif generik `process` dan `net`; build interpreter tidak membutuhkan
dependensi tambahan. Pasang dengan `cplus install cptorch` (perlu C+ `>=2.1.0`). Worker memakai
Python 3 dan backend opsional; tanpa backend tensor, `doctor()` melaporkan `available: false`
dengan pesan jelas dan operasi tensor/model menghasilkan error `BackendUnavailable`. Source paket ada
di [`cplus-registry/packages/cptorch`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/cptorch).

```cplus
import "cptorch"

let x = cptorch.tensor([[1.0, 2.0], [3.0, 4.0]], {"dtype": "float32"})
let w = cptorch.tensor([[0.5], [0.5]])
let y = cptorch.matmul(x, w)
print(cptorch.shape(y), cptorch.tolist(y))
cptorch.close(x)
cptorch.close(w)
cptorch.close(y)
cptorch.shutdown()
```

Paket external **`beautifulsoup`** adalah parser HTML ringan dengan API query DOM.
Source paket ada di
[`cplus-registry/packages/beautifulsoup`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/beautifulsoup).
Pasang dengan `cplus install beautifulsoup`:

```cplus
import "beautifulsoup"

let soup = beautifulsoup.parse("<html><body><h1>Halo</h1><a href='/x'>Tautan</a></body></html>")
let judul = soup.find("h1")
print(judul.text)
for link in soup.select("a[href]") {
  print(link.text, link.attr("href"))
}
```

`beautifulsoup.parse(html)` mengembalikan objek soup/root. Pencarian tersedia lewat
`find(name [, attrs])`, `find_all(name [, attrs])`, `select(css_selector)`, dan
`select_one(css_selector)`. Selector CSS mendukung tag, `.class`, `#id`, `[attr]`,
`[attr=value]`, descendant (spasi), dan daftar dipisah koma. Node punya `text`/`get_text()`,
`attr(name)`, `get_html()`, `parent()`, `children()`, `append(child)`, dan `remove([child])`.

Paket external **`qrcode`** adalah generator QR Code (byte mode, versi 1–6) dengan output
ASCII, SVG, dan PNG. Source paket ada di
[`cplus-registry/packages/qrcode`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/qrcode).
Pasang dengan `cplus install qrcode`:

```cplus
import "qrcode"

let qr = qrcode.create("https://example.com", {"error_correction": "H", "border": 4})
print(qrcode.info(qr))
print(qrcode.to_ascii(qr))
let svg = qrcode.to_svg(qr, {"scale": 6})
qrcode.save(qr, "kode.svg", {"format": "svg"})
qrcode.save(qr, "kode.png", {"format": "png"})
```

Opsi `create` mencakup `error_correction` (`"L"`/`"M"`/`"Q"`/`"H"`, default `"M"`), `border`
(default `4`), dan `size` untuk target ukuran output. `save(qr, path [, opts])` memilih format
dari ekstensi `.svg`/`.png` atau opsi `format`; opsi render mencakup `scale`, `border`, `dark`,
dan `light`. `qrcode.decode(source)` hanya membaca balik objek QR buatan modul ini, bukan file
gambar.

Paket external **`validator`** menyediakan validasi schema `dictionary`/`array` dengan rule
deklaratif dan error ber-path. Source paket ada di
[`cplus-registry/packages/validator`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/validator).
Pasang dengan `cplus install validator`:

```cplus
import "validator"

let schema = validator.object({
  "name": validator.string({"required": true, "min": 1, "max": 50}),
  "age": validator.integer({"min": 0}),
  "role": validator.enum(["admin", "user"], {"default": "user"}),
  "tags": validator.array({"item": validator.string({"min": 1})})
})
let hasil = validator.check(schema, {"name": "Budi", "age": 20, "tags": ["cplus"]})
if hasil["ok"] {
  print(hasil["value"])
} else {
  print(hasil["errors"])
}
```

Rule yang tersedia: `string`, `number`, `integer`, `bool`, `array`, `enum(values)`, dan `any`,
ditambah schema komposit `object({...})` dan `list(rule [, opts])`. Opsi umum: `required`,
`default`, `min`, `max`, `len`, `pattern` (regex), dan `item` untuk elemen array. Hasil
`validator.check` berupa dictionary `{"ok", "errors", "value"}`; setiap error berisi `path`,
`rule`, `message`, dan `got`.

Paket external **`template`** adalah template engine subset Mustache untuk teks dan HTML.
Source paket ada di
[`cplus-registry/packages/template`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/template).
Pasang dengan `cplus install template`:

```cplus
import "template"

let page = "<h1>{{title}}</h1><ul>{{#items}}<li>{{.}}</li>{{/items}}</ul>"
print(template.render(page, {"title": "Buah", "items": ["Apel", "Jeruk"]}))

let c = template.compile("Halo {{user.name}}")
print(template.render_compiled(c, {"user": {"name": "Budi"}}))
```

Sintaks yang didukung: interpolasi `{{name}}` (HTML-escaped), raw `{{{name}}}`/`{{& name}}`,
section `{{#show}}...{{/show}}`, inverted section `{{^items}}kosong{{/items}}`, loop array,
dot path `{{user.name}}`, item aktif `{{.}}`, dan komentar `{{! ...}}`. Helper `template.escape`
dan `template.raw` tersedia; `template.compile` + `template.render_compiled` menghindari parse
ulang saat render berulang. Nilai `nil`/`false`/array kosong dianggap falsey untuk section.

Paket external **`redis`** adalah client Redis RESP dasar di atas modul registry `socket`.
Source paket ada di
[`cplus-registry/packages/redis`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/redis).
Pasang dengan `cplus install redis`; dependency registry `socket` (`>=0.2.0`) dipasang otomatis
bila belum ada (atau gunakan `--no-deps` untuk memasang manual). Paket memerlukan C+ `>=2.1.0` dan
`socket >=0.2.0`:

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
print(r.del("nama"))
r.close()
```

Method client: `ping([message])`, `get(key)`, `set(key, value)`, `del(key)`, `incr(key)`,
`expire(key, seconds)`, `exists(key)`, `ttl(key)`, `command(args)`, dan `close()`. Opsi `connect`
mendukung `timeout` dalam detik. Error RESP (mis. `-ERR ...`) membuat method mengembalikan `nil`
dengan pesan di `client.last_error()`; kegagalan koneksi mengembalikan `nil` dan pesan socket ada
di `redis.last_error()`. `command()` menerima array argumen string/angka (diencode sebagai RESP),
dan memerlukan server Redis yang dapat diakses lewat jaringan.

### Argumen baris perintah

```
# salam.cp
if argc() < 1 {
  print("Pemakaian: cplus salam.cp NAMA")
} else {
  print("Halo, ${arg(0)}!")
}
```

```sh
./cplus salam.cp budi            # Halo, budi!
```

`arg(i)` selalu string (atau `nil` kalau tidak ada); pakai `int(...)` untuk angka. Opsi interpreter
(`-h`, `-v`, `-e`) hanya dibaca **sebelum** nama file, jadi `./cplus skrip.cp -v` mengirim `-v` ke skrip.
Untuk flag bernama dan validasi tipe, gunakan modul bawaan `argparse` di bawah.

## Fungsi bawaan

| Fungsi | Keterangan |
|---|---|
| `print(...)` | cetak argumen dipisah spasi, lalu baris baru; nilai bytes ditulis sebagai byte mentah |
| `input(prompt)` | baca satu baris; `nil` kalau input habis (Ctrl+D) |
| `int(x)` | ubah ke angka; `nil` kalau tidak bisa |
| `float(x)` | ubah angka/string desimal ke float; `nil` kalau tidak bisa |
| `str(x)` | ubah ke string; untuk `bytes` menyalin byte mentah apa adanya |
| `type(x)` | nama tipe nilai: `string`, `bytes`, `number`, `float`, `array`, `dictionary`, `tuple`, `set`, `range`, `function`, `task`, `class`, `property`, nama class untuk instance, dan lainnya |
| `len(x)` | panjang string/bytes, jumlah elemen array/tuple/set, jumlah key dictionary, jumlah angka range, atau hasil hook `__len__` pada instance |
| `substr(s, mulai, jumlah)` | potongan string atau bytes, indeks mulai dari 0 |
| `push(array, nilai)` | tambah `nilai` di akhir array |
| `keys(dictionary)` | array berisi nama-nama key (string atau bytes) |
| `chr(n)` | satu byte `n` (0..255) sebagai string; `chr(0)` menghasilkan byte NUL |
| `ord(s)` | nilai byte pertama `s` (0..255); `nil` kalau kosong/bukan string/bytes |
| `bytes([nilai])` | buat bytes dari string/bytes, angka panjang, atau iterable angka `0..255` |
| `tuple([iterable])` | buat tuple dari iterable |
| `set([iterable])` | buat set unik dari elemen hashable |
| `range(...)` | nilai range: `range(stop)`, `range(start, stop)`, atau `range(start, stop, step)` |
| `add(set, v)` / `remove(set, v)` / `discard(set, v)` / `contains(container, v)` | mutasi set dan cek keanggotaan (`contains` menerima koleksi yang didukung `in`) |
| `property(getter [, setter])` | buat descriptor properti dari callable getter `(self)` dan opsional setter `(self, nilai)` |
| `isinstance(x, Kelas)` | `true` bila `x` instance `Kelas` atau subclass-nya; argumen kedua wajib class |
| `classof(x)` | class dari instance atau class itu sendiri; `nil` untuk nilai lain |
| `spawn(fn, ...)` | jadwalkan fungsi biasa atau bound method sebagai coroutine; hasilnya `task` |
| `raw_setattr(obj, nama, nilai)` | tulis field instance tanpa memanggil `__setattr__` atau setter property; error bila `obj` bukan instance |
| `argc()` | jumlah argumen skrip |
| `arg(i)` | argumen ke-`i` (string) atau `nil` |
| `exit([code])` | akhiri program dengan kode status 0–255 (default `0`); `finally` tetap jalan |

## Library standar

**`math`**: `abs`, `max`, `min`, `pow`, `factorial`, `gcd`, `lcm`, `sign`, `clamp`, `is_even`, `is_odd`,
`sqrt` (bulat, dibulatkan ke bawah), `is_prime`, `fib`

**`text`**: `repeat`, `reverse`, `is_palindrome`, `pad_left`, `starts_with`, `ends_with`, `index_of`,
`contains`, `count`, `trim`, `split`, `replace`, `chars`

`trim` membuang spasi di kedua ujung string; `split(s, sep)` memecah string pada setiap `sep`;
`replace(s, dari, ke)` mengganti semua kemunculan `dari`. Pemisah/pencarian kosong dianggap error.
`chars(s)` memecah string menjadi array karakter UTF-8; byte yang bukan urutan UTF-8 valid
dikembalikan satu per satu.

Keduanya ditulis dalam C+ sendiri; lihat folder [`lib/`](lib).

**`http`** (bawaan, ditulis dalam C; butuh libcurl saat build):

```
import "http"

let res = http.get("https://api.github.com")
print(res.status_code)     # 200
print(res.ok)              # true kalau 200-299
print(res.text)            # isi respons sebagai string
print(res.body)            # isi respons mentah sebagai bytes

let hasil = http.post("https://example.com/api", "nama=budi&umur=20")
print(hasil.status_code)
```

| Fungsi | Keterangan |
|---|---|
| `http.get(url[, options])` | mengembalikan objek respons; `options` opsional |
| `http.post(url, data[, options])` | kirim `data` sebagai `application/x-www-form-urlencoded`; hasil seperti `get` |
| `http.post_json(url, body[, options])` | kirim `body` (teks JSON) dengan header `Content-Type: application/json`; hasil seperti `get` |
| `http.request(method, url[, options])` | kirim method apa pun; body dari `options.body` |
| `http.status()` | kode status request terakhir (`0` kalau gagal) |
| `http.error()` | pesan error request terakhir (string kosong kalau sukses) |

`options` adalah dictionary opsional dengan kunci: `headers` (nama → string/bytes atau array
string/bytes untuk header berulang), `timeout`, `connect_timeout`, `max_redirects`,
`follow_redirects`, `proxy`, `user_agent`, serta `body`/`json` untuk `http.request`. Data body dan
nilai header boleh string atau bytes; byte NUL dipertahankan di `.body`.

```cplus
let res = http.get("https://example.com/api", {
  "headers": {"Authorization": "Bearer token", "Accept": "application/json"},
  "timeout": 5,
  "proxy": "http://127.0.0.1:8080"
})
```

Objek respons punya `status_code` (angka), `text` (string), `body` (bytes mentah), `ok`
(`true` kalau 200-299), `headers` (dictionary dengan nama header huruf kecil), `headers_all`
(dictionary nama → array semua nilai, termasuk duplikat), dan `cookies` (array nilai `Set-Cookie`):

```cplus
print(res.headers["content-type"])
print(res.headers_all["set-cookie"])
print(res.cookies)
```

Jika server mengirim nama header yang sama beberapa kali, `res.headers` memakai nilai terakhir,
sedangkan `res.headers_all` menyimpan semuanya. `print(res)` dan `"${res}"` menampilkan `res.text`.

Pemanggilan HTTP tetap mengembalikan respons secara sinkron; I/O dijalankan di
worker pool agar coroutine lain bisa berjalan selama request berlangsung.
Status 404/500 dan sejenisnya **bukan** error: objeknya tetap dikembalikan, cek
`res.ok` atau `res.status_code`.
Yang menimbulkan error adalah gagal terhubung (DNS, timeout, koneksi ditolak, URL bukan http/https);
tangkap dengan `try/catch`, kalau tidak skrip berhenti dengan pesan error.

Hanya `http://` dan `https://`; redirect diikuti (default maks 10, atur lewat `max_redirects`/`follow_redirects`),
timeout default 30 detik, respons maks 16 MB.
Build butuh paket libcurl (`apt install libcurl4-openssl-dev`, `brew install curl`); tanpa itu C+ tetap
terbangun, tapi `http.get`/`http.post` menampilkan error.

**`json`** (bawaan, ditulis dalam C; tanpa dependensi). Membaca JSON lewat *path* dan menulis nilai C+:

```
import "http"
import "json"

let res = http.get("https://example.com/api")
let pesan = json.get(res.text, "message")
print(pesan)                                  # Hello, World!
print(json.get(res.text, "status"))           # 200
print(json.get(res.text, "user.name"))        # objek bersarang
print(json.get(res.text, "items.0.title"))    # elemen array

let data = {"nama": "Budi", "nilai": [9.5, 10.0]}
json.write("data.json", data)
let saved = json.read("data.json")
print(json.stringify(data))    # {"nama":"Budi","nilai":[9.5,10]}
```

| Fungsi | Keterangan |
|---|---|
| `json.get(teks, path)` | nilai di `path` dalam teks JSON string/bytes |
| `json.parse(teks)` | seluruh dokumen sebagai dictionary/array/nilai C+ |
| `json.read(path)` | baca file dan parse seluruh dokumen JSON |
| `json.quote(teks)` | `teks` sebagai literal string JSON lengkap dengan tanda kutip (`"` `\` dan karakter kontrol di-escape) |
| `json.stringify(nilai)` | nilai C+ (string, bytes, number, float, boolean, nil, array, dictionary) sebagai teks JSON |
| `json.write(path, nilai)` | serialisasi nilai C+ ke file JSON; mengembalikan `true` jika berhasil |

Path memakai titik sebagai pemisah; angka dipakai sebagai indeks kalau yang dilewati adalah array.
Path kosong (`""`) menunjuk ke seluruh dokumen. Modul ini jalan untuk teks JSON apa pun, tidak harus dari `http`.
`json.parse`, `json.get`, dan `json.quote` menerima string maupun bytes; `json.read`/`json.write`
memakai path string. Saat serialisasi, nilai `bytes` dan kunci dictionary `bytes` ditulis sebagai
string JSON, dengan byte NUL dan karakter kontrol di-escape. Hasil parsing tetap berupa string C+.

| Isi JSON | Hasil |
|---|---|
| string | string (escape seperti `\n` dan `\u00e9` sudah diurai) |
| angka bulat 64-bit | angka |
| `true` / `false` | boolean |
| `null` | `nil` |
| objek atau array lewat `json.get` | teks JSON mentah, jadi bisa dipanggil `json.get` lagi |
| objek atau array lewat `json.parse` / `json.read` | dictionary atau array C+ yang bisa diedit |
| angka desimal (`3.14`, `1e5`) | float |
| angka bulat di luar 64-bit | string berisi teks aslinya |
| path tidak ada, atau `teks` bukan JSON valid | `nil` |

Path bisa disusun dengan interpolasi, mis. `json.get(teks, "items.${i}.title")` di dalam `for`.
`json.parse` dan `json.read` menimbulkan error jika JSON tidak valid; file JSON dibatasi 64 MiB.

`json.quote` dipakai untuk menyusun body JSON dari teks bebas, supaya tanda kutip dan baris baru di dalamnya tidak
merusak JSON. Simpan hasilnya ke variabel dulu:

```
let teks = json.quote(user)
let body = "{\"contents\": [{\"parts\": [{\"text\": ${teks}}]}]}"
let res = http.post_json(url, body)
```

Yang menimbulkan error hanya pemakaian yang salah (jumlah argumen salah, atau tipe argumen tidak
didukung). Kunci yang mengandung titik tidak bisa dijangkau lewat path. Kedalaman objek/array
dibatasi 256 tingkat.

**`regex`** (bawaan, ditulis dalam C; tanpa dependensi). Mencocokkan teks dengan POSIX Extended
Regular Expression. Pola tidak valid adalah error yang bisa ditangkap `try/catch`.

```
import "regex"

let m = regex.search("a(b+)c", "xxabbbczz")
print(m.text, m.index)          # abbbc 2
print(m.groups[0], m.groups[1]) # abbbc bbb

print(regex.match("^[0-9]+$", "123") != nil)   # true (cocok di awal)
print(regex.match("^[0-9]+$", "12a") != nil)   # false
print(regex.replace("a+", "caaab", "X"))       # cXb
print(regex.replace("([a-z]+)-([0-9]+)", "abc-42", "$2:$1"))  # 42:abc
print(regex.split("[0-9]+", "a12b345c"))       # [a, b, c]
```

| Fungsi | Keterangan |
|---|---|
| `regex.match(pola, teks [, flag])` | cocok hanya di awal `teks`; match dictionary atau `nil` |
| `regex.search(pola, teks [, flag])` | match pertama di mana pun; match dictionary atau `nil` |
| `regex.find_all(pola, teks [, flag])` | array match dictionary untuk semua kemunculan |
| `regex.replace(pola, teks, ganti [, flag])` | ganti semua match; hasil string |
| `regex.split(pola, teks [, flag])` | array potongan teks di sekitar match |

Match dictionary berisi `text` (substring yang cocok), `index` (offset byte awal), `length`
(panjang byte), dan `groups` (array; `groups[0]` seluruh match, `groups[i]` grup ke-`i`, atau `nil`
kalau grup tidak ikut cocok).

`flag` berupa string: `"i"` untuk case-insensitive, `"m"` untuk mode multiline (`REG_NEWLINE`:
`.` tidak cocok newline dan `^`/`$` cocok di batas baris), atau `"im"` untuk keduanya. Tanpa `"m"`,
perilaku POSIX ERE biasa: `.` juga cocok newline dan `^`/`$` hanya menunjuk awal/akhir seluruh teks.

Pada `regex.replace`, `$0` sampai `$9` diganti isi grup (`$0` = seluruh match), `$$` menjadi tanda
dolar literal, dan grup yang tidak cocok menjadi string kosong. Pemisah kosong pada `regex.split`
diabaikan.

POSIX ERE tidak punya lazy quantifier, lookaround, named group, atau shorthand seperti `\d`; gunakan
`[0-9]` atau `[[:digit:]]`. Pencocokan bekerja per byte dan `"i"` mengikuti locale proses. Pola dan
teks (string atau bytes) tidak boleh mengandung byte NUL, dan eksekusi regex tidak punya batas waktu
(hindari pola patologis pada input yang tidak tepercaya).

**`env`** (bawaan, ditulis dalam C; tanpa dependensi). `env.load(path)` membaca file `.env` dan
mengembalikan dictionary dengan nilai-nilai sebagai string. Jika file boleh tidak ada, gunakan
`env.try_load(path)`, yang mengembalikan `nil` saat file tidak bisa dibuka:

```
import "env"
let config = env.load(".env")
let API_KEY = config["API_KEY"]
print(API_KEY)

# Untuk konfigurasi opsional:
let optional_config = env.try_load(".env.local") or {}
```

Baris kosong dan komentar `#` dilewati; `export KEY=...`, spasi di sekitar `=`, dan nilai berpetik
tunggal/ganda didukung. Nilai dalam tanda kutip tidak diurai sebagai escape; nilai `.env` tidak otomatis
dikonversi menjadi angka atau boolean. Jangan masukkan `.env` berisi rahasia ke repositori publik.
`env.load()` menimbulkan error jika file tidak dapat dibuka; `env.try_load()` mengembalikan `nil`.

**`fs`** (bawaan, ditulis dalam C; operasi file dan direktori):

```cplus
import "fs"

fs.write("notes.txt", "halo")
fs.append("notes.txt", "\ndunia")
print(fs.read("notes.txt"))
print(fs.exists("notes.txt"), fs.is_file("notes.txt"))
print(fs.list("."))
```

| Fungsi | Keterangan |
|---|---|
| `fs.read(path)` | baca isi file sebagai bytes (maksimum 64 MiB), termasuk byte NUL |
| `fs.write(path, data)` | buat/timpa file dari string atau bytes |
| `fs.append(path, data)` | tambahkan string atau bytes ke file |
| `fs.exists(path)` | apakah path ada |
| `fs.is_file(path)` / `fs.is_dir(path)` | cek jenis path |
| `fs.mkdir(path)` | buat satu direktori; `true` jika sudah ada sebagai direktori |
| `fs.list(path)` | array nama isi direktori; urutannya tidak dijamin |
| `fs.rename(from, to)` | ganti nama atau pindahkan file/path |
| `fs.remove(path)` | hapus file atau direktori kosong; tidak rekursif |
| `fs.size(path)` | ukuran file biasa dalam byte |
| `fs.mtime(path)` | waktu modifikasi (timestamp detik) |
| `fs.read_range(path, offset, length)` | baca sebagian file sebagai bytes; `length` dipotong di akhir file |
| `fs.realpath(path)` | path absolut tanpa symlink; `nil` jika path tidak dapat diselesaikan |
| `fs.is_symlink(path)` | apakah path itu symlink (tidak mengikuti target) |
| `fs.stat(path)` | dictionary `{mode, size, mtime, is_file, is_dir, is_symlink}` |
| `fs.truncate(path, size)` | potong atau perpanjang file menjadi `size` byte |
| `fs.chmod(path, mode)` | ubah permission file/direktori (`0..07777`) |
| `fs.write_atomic(path, data)` | tulis string/bytes lewat file sementara di direktori yang sama, lalu `rename` |

Path relatif dihitung dari direktori kerja proses dan tidak boleh berisi byte NUL; path boleh
string atau bytes. `fs.read`/`fs.read_range` selalu mengembalikan `bytes`, sedangkan
`fs.write`/`fs.append`/`fs.write_atomic` menerima string maupun bytes. Byte NUL dan data non-teks
tetap dipertahankan. Gunakan `str(fs.read(...))` bila perlu string, atau bandingkan dengan
`bytes("teks")`. `fs.truncate` dipakai untuk memotong trailer atau file besar tanpa membaca
seluruh isinya. `fs.write_atomic` menjamin isi file lama tetap utuh bila penulisan gagal,
mempertahankan mode file lama, menulis ke target symlink, dan membuat file baru mengikuti umask.
`rename` mengganti inode, jadi hard link ke file lama tidak ikut berubah.
Fungsi tulis/baca yang gagal menghasilkan error. Modul ini tidak membatasi akses berdasarkan folder,
jadi jangan teruskan path dari request pengguna tanpa validasi.

**`crypto`** (bawaan, ditulis dalam C; encoding, data acak, dan hash):

```cplus
import "crypto"

let token = crypto.random_hex(16)              # 32 karakter hex
let auth = crypto.base64_encode("user:pass")
print(crypto.base64_decode(auth))               # user:pass
print(crypto.hex_encode("hi"))                  # 6869
print(crypto.hex_encode(crypto.xor("abc", "k")))# 0a0908
print(crypto.url_encode("a b"))                 # a%20b
print(crypto.timing_safe_equal(token, token))   # true
print(crypto.hmac_sha256("key", "message"))     # HMAC-SHA256, hex
let salt = crypto.random_bytes(16)               # simpan salt bersama hasilnya
let derived = crypto.pbkdf2("password", salt, 600000, 32)
let stored = crypto.password_hash("password")    # simpan string ini saja
print(crypto.password_verify("password", stored))  # true
print(crypto.sha256("abc"))                     # ba7816bf...
```

| Fungsi | Keterangan |
|---|---|
| `crypto.base64_encode(s)` / `base64_decode(s)` | base64 standar; decode mengembalikan bytes atau `nil` kalau invalid |
| `crypto.base64url_encode(s)` / `base64url_decode(s)` | base64 URL-safe tanpa padding (untuk JWT); decode mengembalikan bytes |
| `crypto.hex_encode(s)` / `hex_decode(s)` | konversi byte ↔ hex; decode mengembalikan bytes atau `nil` kalau invalid |
| `crypto.xor(data, key)` | XOR byte `data` dengan `key` yang diulang; hasil bytes, aman untuk byte NUL, key tidak boleh kosong |
| `crypto.url_encode(s)` / `url_decode(s)` | percent-encoding; decode mengembalikan bytes dan mengubah `+` menjadi spasi |
| `crypto.random_bytes(n)` | `n` byte acak sebagai bytes dari `/dev/urandom` (0–1 MiB, boleh berisi NUL) |
| `crypto.random_hex(n)` | `2n` karakter hex acak |
| `crypto.random_int(min, max)` | integer acak inklusif antara `min` dan `max` |
| `crypto.random_repr(n)` | `n` byte acak dalam bentuk repr ala Python, mis. `b'6\xab@.'` |
| `crypto.repr(s)` | repr ala Python dari byte string, mis. `b'6\x00ab\xff'` (selalu ASCII) |
| `crypto.timing_safe_equal(a, b)` | perbandingan constant-time |
| `crypto.hmac_sha256(key, data)` | HMAC-SHA256, hasil hex |
| `crypto.pbkdf2(password, salt, iterations, len)` | PBKDF2-HMAC-SHA256, `len` byte hasil (1–1 MiB), hasil hex |
| `crypto.password_hash(password [, options])` | hash password berformat PHC (default PBKDF2-SHA256, salt acak) |
| `crypto.password_verify(password, hash)` | verifikasi constant-time; hash rusak menghasilkan `false` |
| `crypto.is_md5(s)` / `is_sha1(s)` / `is_sha256(s)` | cek bentuk hash hex (panjang dan karakter) |
| `crypto.md5(s)` / `crypto.sha1(s)` / `crypto.sha256(s)` / `crypto.sha512(s)` | hash bytes, hasil hex huruf kecil |
| `crypto.aes_gcm_encrypt(key, nonce, plaintext [, aad])` | AES-256-GCM, key 32 byte & nonce 12 byte (keduanya hex); hasil `{ciphertext, tag}` hex, tag 16 byte |
| `crypto.aes_gcm_decrypt(key, nonce, ciphertext, tag [, aad])` | dekripsi AES-256-GCM; `nil` bila autentikasi gagal (key/nonce/tag salah atau data diubah) |
| `crypto.ed25519_keygen()` | pasangan kunci Ed25519 baru; hasil `{private, public}` hex (seed privat 32 byte) |
| `crypto.ed25519_public_key(private)` | turunkan kunci publik dari seed privat (hex), hasil hex |
| `crypto.ed25519_sign(private, data)` | tanda tangan Ed25519 atas data, hasil hex 64 byte |
| `crypto.ed25519_verify(public, data, signature)` | verifikasi tanda tangan Ed25519; `true`/`false` (input rusak menghasilkan `false`) |

Fungsi yang mengambil data biner menerima string maupun bytes. `base64_decode`, `base64url_decode`,
`hex_decode`, `url_decode`, `xor`, `random_bytes`, dan `aes_gcm_decrypt` mengembalikan `bytes`;
hasil tekstual seperti encode base64/hex/url, checksum, hash, dan repr tetap string. `len`, `substr`,
`==`, penggabungan, `fs`, `net.write`, dan `json.stringify` memakai panjang eksplisit sehingga byte
NUL tidak terpotong. Hash menggunakan
OpenSSL EVP; HMAC, PBKDF2, password hashing, AES-GCM, dan Ed25519 juga memerlukan `libcrypto`
saat build. Tanpa OpenSSL,
fungsi-fungsi tersebut menampilkan error jelas sementara fungsi `crypto` lainnya tetap bekerja.
PBKDF2 dan password hashing berjalan sinkron dan dapat menahan evaluator selama perhitungan
berlangsung.

`password_hash(password [, options])` menghasilkan string PHC yang memuat algoritma, parameter, salt
acak, dan hash. Secara default fungsi ini memakai PBKDF2-HMAC-SHA256 dengan 600.000 iterasi, salt 16
byte, dan hash 32 byte. Opsi `algorithm` dapat diisi `"pbkdf2"`, `"scrypt"`, atau `"argon2id"`;
parameter lain mencakup `len`, `salt_len`, `iterations`, `n`/`r`/`p` (scrypt), serta
`memory`/`iterations`/`parallelism` (Argon2id). Argon2id membutuhkan OpenSSL 3.2+ dan scrypt
memerlukan build OpenSSL dengan dukungan scrypt. `password_verify(password, hash)` mendeteksi
algoritma dari string dan membandingkan hasil secara constant-time; hash rusak atau parameter di luar
batas menghasilkan `false`.

MD5 dan SHA-1 sudah lemah untuk keamanan modern; gunakan hanya untuk kompatibilitas atau cek format
lama. Hash biasa bukan password hash—jangan simpan password sebagai `md5`/`sha*` langsung. Untuk
password, gunakan `password_hash`/`password_verify`.
Contoh pemanggilan keempat fungsi hash ada di `examples/crypto-hash.cp` dan memerlukan OpenSSL.
Contoh password hashing serta PBKDF2/HMAC ada di `examples/crypto-kdf.cp`; input tanpa echo
dicontohkan di `examples/secret.cp`.

**`uuid`** (bawaan, ditulis dalam C; tanpa dependensi). Membuat dan memeriksa UUID RFC 4122/9562:

```cplus
import "uuid"

let id = uuid.v4()                 # acak
let id7 = uuid.v7()                # timestamp Unix milidetik
print(uuid.is_valid(id))           # true
print(uuid.version(id7))           # 7
print(uuid.zero())                 # 00000000-0000-0000-0000-000000000000

let info = uuid.parse(id)
print(info.version, info.variant, info.canonical == id)

let raw = uuid.to_bytes(id)        # 16 byte biner (boleh berisi NUL)
print(uuid.from_bytes(raw) == id)  # true
```

| Fungsi | Keterangan |
|---|---|
| `uuid.v4()` | UUID versi 4 dari byte acak `/dev/urandom` |
| `uuid.v7()` | UUID versi 7 dengan timestamp Unix milidetik |
| `uuid.zero()` | UUID nol (semua bit nol) |
| `uuid.is_valid(s)` | `true` kalau teks dapat diparse menjadi 128 bit |
| `uuid.parse(s)` | dictionary atau `nil` |
| `uuid.to_bytes(s)` | 16 byte `bytes` atau `nil` |
| `uuid.from_bytes(s)` | string kanonik atau `nil`; menerima string/bytes tepat 16 byte |
| `uuid.version(s)` | angka 0..15 atau `nil` |
| `uuid.variant(s)` | `"ncs"`, `"rfc4122"`, `"microsoft"`, `"future"`, atau `nil` |

Fungsi yang menerima teks UUID menerima bentuk kanonik 8-4-4-4-12 maupun 32 karakter hex,
huruf besar atau kecil, serta awalan `urn:uuid:` dan tanda kurung kurawal opsional. Teks yang
tidak valid menghasilkan `nil` (kecuali `uuid.is_valid` yang menghasilkan `false`); argumen
dengan tipe atau jumlah yang salah tetap menjadi error.

`uuid.parse(s)` mengembalikan `canonical`, `hex`, `bytes` (16 byte `bytes`), `version`, `variant`,
dan `is_nil`. UUID versi 7 memakai `CLOCK_REALTIME`; dua pemanggilan dalam milidetik yang sama
tetap unik karena bagian acak, tetapi tidak dijamin urut secara leksikografis. Modul ini tidak
menyimpan state sehingga aman dipakai dari beberapa coroutine.

**`binary`** (bawaan, ditulis dalam C; tanpa dependensi). Pack/unpack biner ala Python `struct`:

```cplus
import "binary"
import "crypto"

let header = binary.pack(">IH", 12345, 4660)      # big-endian, 6 byte
print(binary.unpack(">IH", header))               # [12345, 4660]
print(binary.unpack_one(">I", header))            # 12345
print(binary.size(">IH"))                         # 6
print(binary.unpack("<h", crypto.hex_decode("feff")))  # [-2]
print(binary.unpack_one("4s", "abcd"))            # abcd
```

| Kode | Arti |
|---|---|
| `b` / `B` | int8 / uint8 |
| `h` / `H` | int16 / uint16 |
| `i` / `I` | int32 / uint32 |
| `q` / `Q` | int64 / uint64 |
| `f` / `d` | float32 / float64 |
| `c` | bytes 1 byte |
| `s` | bytes mentah dengan panjang wajib, mis. `4s` |
| `x` | padding 1 byte (tidak memakai nilai) |

| Fungsi | Keterangan |
|---|---|
| `binary.pack(fmt, ...nilai)` | susun bytes biner dari nilai |
| `binary.unpack(fmt, data[, offset])` | array nilai mulai dari `offset`; `s`/`c` menghasilkan bytes |
| `binary.unpack_one(fmt, data[, offset])` | satu nilai; format wajib menghasilkan tepat satu |
| `binary.size(fmt)` | jumlah byte yang dideskripsikan format |

Awalan urutan byte: `<` little-endian, `>` big-endian, `=` native, `!` network
(big-endian). Tanpa awalan dipakai big-endian agar hasil sama di semua mesin. Angka
sebelum kode berarti pengulangan (`>2I`, `16B`). Nilai integer harus muat di rentang
kodenya; nilai di luar rentang, format tidak dikenal, dan data terlalu pendek
menjadi error yang dapat ditangkap `try/catch`. `unpack` tidak mewajibkan data
habis, jadi sisa byte boleh dipakai untuk record berikutnya. Format dan data
boleh string atau bytes; `pack` dan nilai `s`/`c` selalu berupa bytes.

**`csv`** (bawaan, ditulis dalam C; tanpa dependensi). Membaca dan menulis CSV
mengikuti RFC 4180:

```cplus
import "csv"

let text = "id,name\n1,\"Ayu, S.\"\n2,Budi\n"
let rows = csv.parse(text)
print(rows[1][1])                         # Ayu, S.

let objects = csv.parse_objects(text)
print(objects[1]["name"])                 # Budi

print(csv.stringify([["a", "b c"], ["x\"y", "z"]]))
# a,b c
# "x""y",z
```

| Fungsi | Keterangan |
|---|---|
| `csv.parse(text[, opts])` | array baris, tiap baris array field string; input string/bytes |
| `csv.parse_objects(text[, opts])` | array dictionary; baris pertama menjadi header; input string/bytes |
| `csv.stringify(rows[, opts])` | string CSV dari array baris atau array dictionary; field bytes ditulis mentah |
| `csv.read(path[, opts])` | seperti `parse`, tetapi membaca file |
| `csv.read_objects(path[, opts])` | seperti `parse_objects`, tetapi membaca file |
| `csv.write(path, rows[, opts])` | tulis hasil `stringify` ke file; `true` |

Opsi: `delimiter` (satu byte, default `,`), `quote` (satu byte, default `"`),
`newline` (`"\n"` atau `"\r\n"` saat menulis), `quote_all`, `columns` (array nama
kolom), dan `header` (boolean atau array nama kolom). Parser mendukung field
berkuot yang berisi delimiter, newline, dan kutip ter-escape (`""`); BOM UTF-8 di
awal dilewati. Kutip tidak ditutup menjadi error. Saat menulis, field dikutip
hanya bila perlu; `nil` menjadi field kosong, sedangkan number/float/bool diubah
ke teks. Untuk baris dictionary, header ditulis kecuali `header` bernilai `false`.

**`argparse`** (bawaan, ditulis dalam C; tanpa dependensi). Parser argumen CLI
bergaya `argparse` Python untuk argumen skrip (`argc()`/`arg(i)`):

```cplus
import "argparse"

let p = argparse.create("Demo aplikasi")
argparse.add(p, "--nama", {
  "short": "-n",
  "required": true,
  "help": "nama pengguna"
})
argparse.add(p, "--umur", {"type": "int", "help": "umur"})
argparse.add(p, "--verbose", {"type": "bool", "help": "mode detail"})

let r = argparse.parse(p)
print(r["values"]["--nama"], r["values"]["--umur"], r["values"]["--verbose"])
print(r["args"])                      # argumen posisional
```

| Fungsi | Keterangan |
|---|---|
| `argparse.create([desc])` | buat parser `{desc, specs, flags}`; `desc` teks bantuan |
| `argparse.add(p, name[, opts])` | daftarkan flag; opsi `type`, `short`, `default`, `required`, `help` |
| `argparse.find_spec(p, name)` | spec flag berdasarkan nama panjang atau pendek; `nil` kalau tidak ada |
| `argparse.usage(p)` | cetak deskripsi dan daftar opsi ke stdout; mengembalikan `nil` |
| `argparse.set_help(p, fn)` | pasang formatter bantuan; `fn(p)` mengembalikan string, `nil` = template bawaan, `set_help(p, nil)` mereset |
| `argparse.convert_value(flag, spec, raw)` | konversi string `raw` sesuai `spec.type` |
| `argparse.parse(p)` | kembalikan `{"values": {...}, "args": [...]}` dari argumen skrip |

Opsi `type`: `string` (default), `int`, `float`, atau `bool`. `short` ditulis
dengan awalan tanda hubung (mis. `"-n"`) dan dipetakan ke spec yang sama. Nilai
default diisi sebelum argumen diproses; flag `bool` bernilai `false` kecuali
diberikan atau default-nya truthy. Flag wajib yang tidak diberikan dan tidak
punya nilai default menghasilkan error.

Tampilan bantuan bisa diganti lewat `argparse.set_help(p, fn)`. Formatter
dipanggil dengan parser dan mengembalikan string yang dicetak oleh `usage(p)`
maupun `-h`/`--help`; string dicetak apa adanya (newline ditambahkan bila belum
ada), sedangkan `nil` memakai template bawaan:

```cplus
argparse.set_help(p, fn(parser) {
  let text = "Pemakaian: app [opsi]\n"
  for s in parser["specs"] {
    text = text + "  " + s["name"] + "\t" + s["help"] + "\n"
  }
  return text
})
```

Format argumen: `--flag nilai`, `--flag=nilai`, `--flag` untuk `bool`, `--`
untuk mengakhiri opsi (sisanya menjadi posisional), serta `-h`/`--help` untuk
mencetak usage lalu keluar dengan kode 0. Flag tak dikenal, nilai `int`/`float`
tidak valid, flag `bool` dengan `=nilai`, dan nilai yang hilang menjadi error
yang dapat ditangkap `try/catch` (di luar `try`, proses keluar dengan kode 1).
Contoh lengkap ada di [`examples/argparse.cp`](examples/argparse.cp).

**`compression_native`** (bawaan, ditulis dalam C; butuh zlib saat build). Driver
gzip/zlib/deflate:

```cplus
import "compression_native"

let gz = compression_native.gzip_compress("hello hello hello")
let out = compression_native.gzip_decompress(gz)
print(out == bytes("hello hello hello"))        # true
print(str(out))                                 # hello hello hello
print(compression_native.crc32("abc"))          # 891568578
print(compression_native.gzip_decompress("rusak"))  # nil
print(compression_native.last_error())          # gzip: invalid or truncated data (-3)
```

| Fungsi | Keterangan |
|---|---|
| `gzip_compress(data[, level])` / `gzip_decompress(data)` | format gzip |
| `zlib_compress(data[, level])` / `zlib_decompress(data)` | format zlib |
| `deflate_compress(data[, level])` / `deflate_decompress(data)` | raw deflate |
| `crc32(data)` / `adler32(data)` | checksum 32-bit sebagai angka |
| `last_error()` | alasan kegagalan terakhir (`""` kalau sukses) |

`level` adalah `-1` (default zlib) sampai `9`. Semua fungsi kompresi/dekompresi menerima string
maupun bytes dan mengembalikan `bytes`. Kompresi/dekompresi yang gagal mengembalikan `nil` dan
mengisi `last_error()`; salah tipe atau level di luar batas tetap menjadi error. Input dibatasi
64 MiB dan hasil dekompresi 256 MiB.
Tanpa zlib saat build, fungsi kompresi memberi error jelas. Modul pengguna
**`compression`** (Hybrid) ada di C+ Registry dan membungkus driver ini; pasang
dengan `cplus install compression`.

**`logging`** (ditulis dalam C+ di `lib/logging.cp`; tanpa dependensi native).
Logging terstruktur dengan level, instance logger, dan handler:

```cplus
import "logging"

let log = logging.get_logger("app")
log.info("server started", {"port": 8080})
log.set_level("warning")
log.debug("tidak tampil")
log.error("request gagal", {"status": 500})

# handler sendiri (mis. untuk test atau mengirim ke tempat lain)
let seen = []
log.add_handler(fn(event) { push(seen, event["message"]) })
```

| Fungsi | Keterangan |
|---|---|
| `logging.get_logger([name[, opts]])` | logger baru; `opts`: `console`, `level` |
| `logging.basic_config([level])` | atur level default logger baru, kembalikan root logger |
| `logging.level(name)` | ubah nama level menjadi angka (10–50) |
| `logging.LEVELS` | dictionary nama → angka |
| `log.debug/info/warning/error/critical(msg[, fields])` | tulis log; `fields` dictionary opsional |
| `log.log(level, msg[, fields])` | tulis pada level tertentu |
| `log.set_level(level)` / `get_level()` | atur/baca level logger |
| `log.is_enabled(level)` | apakah level akan ditulis |
| `log.add_file(path)` | tambah handler file (append) |
| `log.add_handler(fn)` | tambah handler fungsi; menerima dictionary event |

Handler bawaan menulis ke stderr dengan format
`YYYY-MM-DD HH:MM:SS [LEVEL] nama: pesan key=value`. Event berisi `time`, `level`,
`level_name`, `logger`, `message`, dan `fields`. Level bernama diterima dalam huruf
besar/kecil; angka harus 10–50. Filtering dilakukan sebelum handler dipanggil,
jadi level rendah tidak membebani handler. File handler membuka dan menutup file
per baris sehingga aman dipakai dari beberapa coroutine tanpa state bersama.

**`secret`** (bawaan, input terminal tersembunyi):

```cplus
import "secret"
let password = secret.read("Password: ")
let pin = secret.mask("PIN: ")
```

`secret.read([prompt])` membaca satu baris dari controlling terminal tanpa menampilkan karakter yang
diketik. Tanpa prompt, teks `Password: ` digunakan. Fungsi ini memerlukan terminal interaktif; ia
gagal dengan error jika `/dev/tty` tidak tersedia, dan memulihkan echo terminal setelah selesai atau
ketika proses menerima sinyal interupsi.

`secret.mask([prompt[, mask]])` melakukan hal yang sama tetapi menampilkan karakter mask (default
`*`) saat mengetik. Backspace, Ctrl+U, input UTF-8, dan Ctrl+C didukung. Karakter mask harus satu
ASCII printable, misalnya `secret.mask("Kode: ", "#")`.

**`shell`** (bawaan, ditulis dalam C; POSIX). Jalankan perintah dengan output langsung atau ditangkap:

```
import "shell"

let r = shell.run("ls -1 | head -3")
print(r.out)               # stdout
print(r.status, r.ok)      # 0 true

if not r.ok {
  print(r.err)             # stderr
}

# batas waktu: perintah dibunuh dan error dilempar bila lewat 1 detik
try {
  print(shell.run("sleep 5", 1000).out)
} catch e {
  print("timeout: ${e}")
}

let status = shell.exec("echo langsung ke terminal")
print(status)               # exit code (0)

print(shell.which("git"))  # /usr/bin/git, atau nil
```

| Fungsi | Keterangan |
|---|---|
| `shell.run(cmd [, timeout_ms])` | jalankan `cmd` lewat `/bin/sh -c`; hasil `{status, out, err, ok}`; `timeout_ms > 0` membunuh perintah yang terlalu lama |
| `shell.exec(cmd)` | jalankan `cmd` dengan stdout/stderr langsung; mengembalikan exit code |
| `shell.which(name)` | path absolut `name` di `PATH`, atau `nil` kalau tidak ditemukan |

`status` adalah exit code (`128 + N` kalau dihentikan sinyal `N`). Exit code selain 0 **bukan** error:
`shell.run` tetap mengembalikan hasil, jadi cek `status` atau `ok`. Error yang bisa ditangkap `try/catch`
hanya terjadi kalau proses gagal dijalankan, output `run` melebihi 16 MB per stream (stdout/stderr),
atau `timeout_ms` habis (perintah dibunuh dan `shell.run` melempar `operation timed out`).
`shell.exec` juga mengembalikan exit code selain 0 tanpa menganggapnya sebagai error; error yang bisa
ditangkap hanya terjadi jika proses gagal dibuat atau ditunggu. Perintah mewarisi environment dan stdin
proses C+; `run` menangkap stdout/stderr, sedangkan `exec` meneruskannya langsung.

**Hati-hati**: perintah berjalan dengan hak akses pengguna. Jangan menyusun `cmd` dari input tak
tepercaya tanpa escape; lebih aman memanggil perintah tetap dengan argumen yang sudah divalidasi.

**`process`** (bawaan, ditulis dalam C; POSIX). Menulis output mentah tanpa newline serta mengelola
proses eksternal persisten (spawn tanpa shell, stdin/stdout/stderr berupa pipeline biner):

```
import "process"

process.write("Halo")        # langsung tampil, tanpa newline
process.write(", dunia\n")
process.write_err("pesan ke stderr\n")
process.flush()

let p = process.spawn(["/bin/sh", "-c", "read baris; printf 'terima:%s' \"$baris\""])
if p == nil {
  print("gagal spawn:", process.last_error())
} else {
  process.write(p, "halo\n")           # overload: tulis ke stdin proses
  let out = process.read(p, 64, 2000)  # bytes, atau nil (lihat last_error)
  print(str(out), process.wait(p, 2000))
  process.close(p)
}
```

| Fungsi | Keterangan |
|---|---|
| `process.write(data)` | tulis string/bytes ke stdout tanpa newline, lalu flush |
| `process.write(handle, data)` | tulis string/bytes ke stdin proses; hasil jumlah byte atau `nil` |
| `process.write_err(data)` | tulis string/bytes ke stderr tanpa newline, lalu flush |
| `process.flush()` | flush stdout dan stderr |
| `process.spawn(argv)` | jalankan program tanpa shell; handle proses atau `nil` |
| `process.read(handle [, max [, timeout_ms]])` | baca stdout (bytes) atau `nil`; `max` default 65536, maksimum 1 MiB |
| `process.read_err(handle [, max [, timeout_ms]])` | sama untuk stderr |
| `process.wait(handle [, timeout_ms])` | kode keluar, atau `nil` saat timeout |
| `process.kill(handle [, signal])` | kirim sinyal ke process group dan PID; `true`/`false` |
| `process.close(handle)` | hentikan (bila masih hidup), tunggu sebentar, SIGKILL bila perlu, lalu reap |
| `process.pid(handle)` | PID proses, atau `nil` bila sudah ditutup |
| `process.last_error()` | status operasi terakhir: `none`, `timeout`, `would_block`, `closed`, `not_running`, atau pesan OS |

`data` boleh string atau bytes dan boleh berisi byte NUL. Berbeda dengan `print`, tidak ada pemisah spasi
atau newline yang ditambahkan. Untuk input pengguna tetap gunakan `input`/`secret`.
`timeout_ms` default `-1` (tanpa batas); `0` langsung kembali (`would_block` untuk read/write/wait,
`timeout` untuk poll dengan batas waktu). `spawn` memakai `posix_spawnp` dengan pipe `CLOEXEC`, process
group sendiri, dan mewarisi environment; argv tidak pernah dieksekusi lewat shell. Kegagalan I/O
mengembalikan `nil`/`false` plus `last_error()` (dapat diperiksa tanpa `try`), sedangkan argumen
bertipe salah atau tidak valid tetap melempar error C+ yang dapat ditangkap `try`/`catch`. Handle
proses dimiliki PID pembuatnya; setelah `fork`, child membuang tabel handle warisan tanpa menghentikan
proses milik parent. Semua proses yang masih hidup dihentikan dan di-reap saat `process.close`,
`process_shutdown`, atau cleanup exit interpreter, sehingga tidak meninggalkan proses zombie. Untuk
perintah shell sekali jalan dengan penangkapan stdout/stderr, gunakan modul `shell`.

**`net`** (bawaan, ditulis dalam C; POSIX, IPv4). Primitif socket untuk membangun server/client sendiri:

```
import "net"

let server = net.listen(8080)          # 127.0.0.1; net.listen(8080, "0.0.0.0") untuk semua interface
print(net.port(server))                # port yang benar-benar dipakai (berguna untuk port 0)

let client = net.accept(server)        # blocking: satu koneksi
let data = net.read(client, 4096)      # bytes, atau nil saat koneksi ditutup
net.write(client, "HTTP/1.1 200 OK\r\n\r\nHalo")
net.close(client)
net.close(server)
```

| Fungsi | Keterangan |
|---|---|
| `net.listen(port [, host])` | buat socket server; host default `127.0.0.1`, `"*"`/`"0.0.0.0"` untuk semua interface |
| `net.connect(host, port)` | buka koneksi client |
| `net.accept(server)` | terima satu koneksi (blocking, atau `nil` + `would_block` pada fd non-blocking) |
| `net.port(fd)` | port yang sedang dipakai |
| `net.read(fd [, max])` | baca sampai `max` byte (default 4096) sebagai bytes; `nil` saat EOF/would-block/error |
| `net.write(fd, data)` | tulis string/bytes; jumlah byte, atau `nil` kalau gagal |
| `net.timeout(fd, ms)` | batas baca/tulis dalam milidetik; `0` = tanpa batas |
| `net.close(fd)` | tutup socket |
| `net.select(read_fds, write_fds, timeout_ms)` | tunggu fd siap; hasil `{"read": [...], "write": [...], "error": [...]}` |
| `net.poll(read_fds, write_fds, timeout_ms)` | seperti `select`, memakai `poll(2)`: tanpa batas `FD_SETSIZE`, `timeout_ms` `-1` = tunggu terus |
| `net.set_nonblock(fd [, on])` | set/lepas mode non-blocking; `on` default `1`, kembalikan status baru |
| `net.is_nonblock(fd)` | `true` kalau fd sedang non-blocking |
| `net.socket(family, type [, protocol])` | buat socket mentah: `AF_INET`=2, `SOCK_STREAM`=1, `SOCK_DGRAM`=2, `SOCK_RAW`=3; `protocol` 0–255 (mis. `1` = ICMP) |
| `net.last_error()` | status operasi terakhir: `"none"`, `"would_block"`, `"timeout"`, `"closed"`, `"error"`, `"resolve_error"`, `"connection_refused"`, `"tls_error"`, atau `"tls_verify"` |
| `net.tls_available()` | `true` kalau interpreter dibangun dengan OpenSSL `libssl` |
| `net.connect_tls(host, port [, options])` | buka koneksi TCP lalu handshake TLS sebagai client; hasil fd atau `nil` |
| `net.tls_wrap(fd [, options])` | bungkus fd yang sudah terhubung dengan TLS (client, atau server dengan `{"server": true}`); mengembalikan fd yang sama |
| `net.tls_accept(server_fd [, options])` | `accept` + handshake TLS sisi server; hasil `[fd, [host, port]]` atau `nil` |
| `net.tls_peer_cert(fd)` | dictionary sertifikat peer (`subject`, `issuer`, `serial`, waktu, fingerprint SHA-256, `dns_names`, `ip_addresses`, `pem`), atau `nil` |
| `net.tls_info(fd)` | dictionary sesi TLS: `protocol`, `cipher`, `cipher_bits`, `alpn`, `server_name`, `verified`, `session_reused` |
| `net.tls_last_error()` | detail error TLS terakhir dari OpenSSL (string, untuk diagnosa) |

Socket diwakili nomor file descriptor (number). `net.read`, `net.recvfrom`, dan pembacaan TLS
mengembalikan bytes; `net.write`, `net.sendto`, dan penulisan TLS menerima string maupun bytes,
termasuk byte NUL. `net.accept`/`net.read` bisa dibuat non-blocking:
operasi yang tidak bisa langsung selesai mengembalikan `nil` dan menyetel `net.last_error()` menjadi
`"would_block"`, sehingga event loop bisa memakai `net.poll` sebelum mencoba lagi. `net.write` pada
fd non-blocking mengembalikan jumlah byte yang sudah terkirim (bisa kurang dari panjang data) dan
menyetel `would_block`; panggil lagi dengan sisanya. `net.select` dan `net.poll` melepas run token
selama menunggu, jadi coroutine lain (misalnya worker server) tetap bisa berjalan. Status ini
thread-local, sama seperti state evaluasi lain.

**TLS.** Kalau C+ dibangun dengan `libssl`, `net.tls_available()` bernilai `true` dan koneksi bisa
dienkripsi tanpa modul tambahan:

```cplus
import "net"

let fd = net.connect_tls("example.com", 443, {
  "server_name": "example.com",   # SNI + verifikasi hostname
  "verify": true,                 # default true untuk client
  "min_version": "tls1.2",
  "alpn": ["http/1.1"]
})
if fd == nil {
  print(net.last_error())         # "tls_verify" untuk sertifikat/hostname salah
  print(net.tls_last_error())
} else {
  net.write(fd, "GET / HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\n\r\n")
  print(net.read(fd, 4096))
  let info = net.tls_info(fd)
  print(info["protocol"], info["cipher"], info["alpn"])
  let cert = net.tls_peer_cert(fd)
  print(cert["subject"], cert["fingerprint_sha256"])
  net.close(fd)                   # ikut menutup sesi TLS
}
```

Opsi TLS yang didukung: `server`, `verify`, `server_name`, `ca_file`, `ca_path`, `cert_file`,
`key_file`, `min_version`, `max_version`, `ciphers`, `ciphersuites`, `alpn`, dan `timeout` (ms;
`-1` = tanpa batas). Client memakai CA sistem bila `ca_file`/`ca_path` tidak diberikan. Mode server
wajib menyertakan `cert_file` dan `key_file`; `tls_accept(server, {...})` melakukan `accept` sekaligus
handshake. Setelah `tls_wrap` berhasil, `net.read`/`net.write`/`net.close` pada fd tersebut otomatis
memakai TLS. Handshake melepas run token selama menunggu sehingga coroutine lain tetap berjalan;
kegagalan handshake mengembalikan `nil` tanpa menutup fd (kecuali `connect_tls`/`tls_accept` yang
menutup koneksi yang baru dibuat).

**Raw socket.** `net.socket(2, 3, protocol)` membuat `SOCK_RAW` untuk kebutuhan diagnostik jaringan
(misalnya ICMP). Pembuatan tetap mengikuti izin OS: tanpa `CAP_NET_RAW`/root, fungsi mengembalikan
`nil` dengan `net.last_error()` `"error"`. Alamat tetap IPv4; DNS juga IPv4.

Untuk web server siap pakai (routing, query, JSON, header), pasang modul external `harbor` dari
registry (`cplus install harbor`); dokumentasinya ada di
[`cplus-registry/packages/harbor`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/harbor).

**`multiprocessing`** (ditulis dalam C+ di `lib/multiprocessing.cp` + driver native `multiprocessing_native`). Proses OS terpisah untuk paralelisme multicore. Panduan lengkap, tabel paritas, dan caveat ada di
[docs/multiprocessing.md](docs/multiprocessing.md).

```cplus
import "multiprocessing"

fn kali_dua(qin, qout) { qout.put(qin.get(1000) * 2) }
let qin = multiprocessing.Queue()
let qout = multiprocessing.Queue()
let p = multiprocessing.Process(kali_dua, [qin, qout])
p.start()
qin.put(21)
print(qout.get(2000))          # 42
p.join()
p.close(); qin.close(); qout.close()

with multiprocessing.Manager() as m {
  let d = m.dict()
  d["k"] = 1
  let ns = m.Namespace()
  ns.x = 2
  print(d["k"], ns.x)
}

let arr = multiprocessing.Array("i", 10)
arr[0] = 42
let v = multiprocessing.Value("d", 0.0)
v.value = 1.5
with multiprocessing.shared_memory(size=4096) as shm {
  shm.write(0, "abc")
  print(shm.read(0, 3))
}
arr.close(); v.close()
```

| API | Keterangan |
|---|---|
| `Process(target, args [, name [, method]])` | child proses; `start`, `join`, `is_alive`, `terminate`, `kill`, `close`, `pid`, `exitcode`, `error()`, `daemon`, `name` |
| `Queue([maxsize])` | antrean JSON-marshallable lintas proses: `put(v [, timeout_ms])`, `get([timeout_ms])`, `empty`, `qsize`, `close` |
| `pipe()` | pasangan koneksi `[a, b]` dengan `send`/`recv`/`poll`/`close` |
| `Pool(n)` | fork worker per `map`/`starmap`/`apply`; target boleh closure; `close`, `join`, `terminate`, `with` |
| `Lock`, `Event`, `Semaphore`, `Barrier` | primitif sinkronisasi lintas proses berbasis `sem_open` + `mmap`; timeout dalam milidetik |
| `Manager()` | proses server + RPC JSON; `Namespace`, `dict`, `list`, `Queue`; nilai harus JSON-marshallable |
| `Array(code, n)`, `Value(code, init)` | memori bersama numerik (`b B h H i I q Q f d`); `arr[i]`, `v[0]`/`v.value`, `get_lock()`, `close()` |
| `shared_memory([size])` | blok byte `MAP_SHARED`; `size`, `read(offset, len)`, `write(offset, data)`, `close()`, `with` |
| `set_start_method(nama [, force])`, `start_method()`, `get_context([nama])` | start method `fork`/`spawn`/`forkserver`; `spawn` butuh guard `__name__ == "__main__"` dan target fungsi top-level |
| `current_process()`, `active_children()`, `cpu_count()` | informasi proses dan jumlah CPU |

Catatan penting: `fork` hanya sah saat runtime tenang (tidak ada coroutine non-main aktif, job worker pool tertunda, atau supervisor aktif). `spawn`/`forkserver` memuat ulang file skrip sehingga top-level code wajib di dalam guard `if __name__ == "__main__"`. Builtin `spawn(fn, ...)` adalah scheduler coroutine dan berbeda dari start method `"spawn"`. Subclassing `Process`/`Pool` (`class X(Process)`) belum tersedia meskipun bahasa C+ sudah memiliki `class` untuk OOP.

**`threading`** (bawaan, ditulis dalam C). Thread sebagai objek, primitif sinkronisasi, timer, dan storage per-thread untuk model coroutine C+. Panduan mendalam ada di [`docs/threading.md`](docs/threading.md).

```cplus
import "threading"

print(threading.cpu_count())    # jumlah CPU logis
print(threading.thread_id())    # id thread OS coroutine aktif

async fn tugas() { return 42 }
let t = tugas()
threading.yield()               # beri coroutine lain kesempatan jalan
threading.sleep(100)            # tidur 100 ms tanpa menahan run token
print(await t)
```

| Fungsi | Keterangan |
|---|---|
| `threading.cpu_count()` | jumlah CPU logis yang tersedia (minimal `1`) |
| `threading.thread_id()` | id thread OS tempat coroutine aktif berjalan |
| `threading.yield()` | beri kesempatan coroutine lain yang siap berjalan |
| `threading.sleep(ms)` | tidur `ms` milidetik sambil melepas run token |
| `threading.switch_interval([ms])` | baca interval saklar antar-thread (ms); dengan argumen, set dan kembalikan nilai lama. Default 5 ms, `0` = saklar di setiap checkpoint |

Thread dibuat sebagai handle, lalu dijalankan eksplisit — gaya fungsi, bukan method titik:

```cplus
async fn kerja(n) { return n * 2 }
let t = threading.thread_new(kerja, [21], "pekerja")   # fn, args (array), nama opsional
threading.thread_start(t)                              # start dua kali = error
print(threading.thread_join(t, 1000))                  # bool: selesai dalam timeout?
print(threading.thread_is_alive(t), threading.thread_name(t), threading.thread_error(t))
```

| Fungsi thread | Keterangan |
|---|---|
| `threading.thread_new(fn [, args [, name [, daemon]]])` | handle thread baru; args berupa array dan disalin saat dibuat |
| `threading.thread_start(t)` / `threading.thread_join(t [, timeout_ms])` | mulai thread / tunggu selesai, kembalikan bool |
| `threading.thread_is_alive(t)`, `threading.thread_name(t)`, `threading.thread_ident(t)`, `threading.thread_native_id(t)` | status, nama (`Thread-<n>` default), id coroutine, id thread OS |
| `threading.thread_error(t)` | pesan error tak tertangkap di thread itu, atau `nil` |
| `threading.thread_cancel(t [, timeout_ms])` | minta thread berhenti secara kooperatif lalu tunggu selesai, kembalikan bool; thread yang dibatalkan bukan error |
| `threading.thread_daemon(t)` / `threading.thread_set_daemon(t, bool)` | baca/set daemon (set hanya sebelum start) |
| `threading.current_thread()`, `threading.main_thread()`, `threading.active_count()`, `threading.thread_enumerate()` | handle thread aktif/main (termasuk main), jumlah & daftar thread hidup |

Primitif sinkronisasi (semua operasi tunggu menerima `timeout_ms` opsional; `-1`/tanpa argumen
= tanpa batas, dan mengembalikan `false` bila tenggat habis kecuali disebut lain):

| Primitif | Fungsi |
|---|---|
| Event | `event_new()`, `event_set(e)`, `event_clear(e)`, `event_is_set(e)`, `event_wait(e [, ms])` |
| Lock / RLock | `lock_new()`, `rlock_new()`, `lock_acquire(l [, ms])`, `lock_release(l)`, `lock_locked(l)` (dan pasangan `rlock_*`) |
| Semaphore | `semaphore_new(n)`, `bounded_semaphore_new(n)`, `semaphore_acquire(s [, ms])`, `semaphore_release(s)` |
| Condition | `condition_new(lock)`, `condition_wait(c [, ms])`, `condition_notify(c)`, `condition_notify_all(c)` |
| Barrier | `barrier_new(parties)`, `barrier_wait(b [, ms])` → indeks kedatangan, `barrier_abort(b)`, `barrier_reset(b)`, `barrier_broken(b)`, `barrier_parties(b)`, `barrier_n_waiting(b)` |
| Timer | `timer_new(ms, fn [, args])`, `timer_start(t)`, `timer_cancel(t)` |
| Local | `local_new()`, `local_set(l, key, value)`, `local_get(l, key)` (`nil` bila belum diset) |

Model eksekusinya GIL-style: implementasi saat ini menjalankan **satu thread pada satu waktu**
(preemption terjadi di checkpoint evaluator setelah interval
`switch_interval` habis), jadi API ini **bukan** paralelisme
multicore. Setiap coroutine/thread tetap memakai pthread sendiri (karena itu `thread_id()` bisa
berbeda), tetapi `Value`/`Env` tidak perlu mutex. `threading.sleep(ms)` melepas giliran sehingga
coroutine lain dapat berjalan selama menunggu; `time.sleep` tidak melakukan itu.
`threading.yield()` hanya berpindah kalau ada coroutine lain yang siap.

Perbedaan yang disengaja dari API `threading` bahasa lain:

- **Gaya fungsi**: `threading.thread_start(t)`, bukan method terikat `t.start()`. Semua modul
  bawaan C+ memakai gaya yang sama.
- **`thread_join` tidak melempar error thread**: ia mengembalikan bool selesai; pesan errornya
  dibaca lewat `threading.thread_error(t)`. (Berbeda dengan `await` task, yang tetap melempar.)
- **`thread_cancel` bersifat kooperatif**: thread berhenti di checkpoint/park berikutnya dan
  `thread_error(t)` tetap `nil`; panggilan C yang panjang baru berhenti setelah kembali.
- **Daemon**: saat program berakhir, thread non-daemon ditunggu sampai selesai; thread daemon
  dibatalkan dan tidak ditunggu pekerjaannya.
- Timeout selalu dalam **milidetik** (integer), mengikuti `threading.sleep(ms)`.
- `Condition` selalu terikat lock eksplisit lewat `condition_new(lock)`; `condition_wait`
  melepas lock itu, menunggu, lalu mengakuisisi ulang sebelum kembali.
- Pemakaian salah (start dua kali, release lock yang tidak dipegang, release semaphore
  berlebih pada bounded, join thread sendiri) adalah error keras, bukan nilai balik.

**Supervisor gaya OTP**. Driver bawaan `supervisor_native` menjalankan child sebagai coroutine,
memantau selesainya lewat finish hook, lalu menerapkan strategi `one_for_one`, `one_for_all`, atau
`rest_for_one`. Paket external **`supervisor`** membungkus driver tersebut dengan API method-style;
pasang dengan `cplus install supervisor`. Panduan lengkap ada di
[docs/supervisor.md](docs/supervisor.md) dan
[cplus-registry/packages/supervisor](https://github.com/RydzzKen/cplus-registry/tree/master/packages/supervisor).

```cplus
import "supervisor"
import "threading"

fn worker() {
  while true { threading.sleep(100) }
}

let sup = supervisor.start([
  supervisor.child("worker", worker, {"restart": "permanent"})
], {"strategy": "rest_for_one", "max_restarts": 3, "max_seconds": 5})

print(sup.status(), sup.which_children()[0]["alive"])
sup.stop(2000)
```

Child spec memakai key `id`, `start`, `args`, `restart` (`permanent`/`transient`/`temporary`),
`shutdown` (ms atau `"brutal_kill"`), dan `type` (`worker`/`supervisor`). Bila restart melewati
`max_restarts` dalam `max_seconds`, `wait()`/`run()` melempar error yang dapat ditangkap
`try/catch`. Penghentian bersifat kooperatif; restart tidak me-reset global modul yang dibagi.

**`time`** dan **`datetime`** (bawaan, ditulis dalam C). Waktu dinyatakan sebagai *timestamp*: detik sejak
1970-01-01 UTC (integer 64-bit). `datetime` memakai zona waktu
lokal mesin (ubah dengan variabel lingkungan `TZ`).

```
import "time"
import "datetime"

let t = datetime.make(2026, 12, 6, 14, 30, 5)
print(datetime.format(t, "%d/%m/%Y"))    # 06/12/2026
print(datetime.now())                     # 2026-12-06 14:30:05
time.sleep(1)
```

| Fungsi | Keterangan |
|---|---|
| `time.now()` | timestamp saat ini |
| `time.clock()` | milidetik sejak program mulai (untuk mengukur durasi) |
| `time.sleep(detik)`, `time.sleep_ms(ms)` | tidur |
| `datetime.now()` | `"2026-12-06 14:30:05"` |
| `datetime.date([ts])`, `datetime.time([ts])` | `"2026-12-06"` / `"14:30:05"` |
| `datetime.year/month/day/hour/minute/second([ts])` | bagian waktu sebagai angka |
| `datetime.weekday([ts])` | 1 = Senin ... 7 = Minggu |
| `datetime.yearday([ts])` | hari ke-1 sampai 366 dalam tahun |
| `datetime.format(ts, fmt)` | format `strftime`, mis. `"%d/%m/%Y %H:%M"` |
| `datetime.format_utc(ts, fmt)` | sama seperti `format`, tetapi dalam UTC |
| `datetime.make(y, m, d [, h, mi, s])` | timestamp; `nil` kalau tidak valid (30 Februari, bulan 13, ...) |
| `datetime.parse("YYYY-MM-DD[ HH:MM:SS]")` | timestamp; `nil` kalau salah format atau tidak valid |

`[ts]` boleh dihilangkan, artinya sekarang. Selisih waktu cukup dikurangkan: `(b - a) / 86400` = selisih hari.

## Contoh

| File | Isi |
|---|---|
| [`examples/hello.cp`](examples/hello.cp) | Hello, World |
| [`examples/fn.cp`](examples/fn.cp) | fungsi, rekursi, closure |
| [`examples/for.cp`](examples/for.cp) | `for` dengan `range`, `break`, `continue` |
| [`examples/while.cp`](examples/while.cp), [`while_true.cp`](examples/while_true.cp) | perulangan |
| [`examples/else_if.cp`](examples/else_if.cp) | percabangan |
| [`examples/modul.cp`](examples/modul.cp) | `import` |
| [`examples/input.cp`](examples/input.cp) | input pengguna |
| [`examples/upgrade.cp`](examples/upgrade.cp) | `%`, `and`/`or`/`not`, `substr`, modul `text` |
| [`examples/try.cp`](examples/try.cp) | `try` / `catch` |
| [`examples/http.cp`](examples/http.cp) | modul `http` (butuh internet) |
| [`examples/waktu.cp`](examples/waktu.cp) | modul `time` dan `datetime` |
| [`examples/json.cp`](examples/json.cp) | modul `json`: `json.get` dengan path dan `json.quote` |
| [`examples/text.cp`](examples/text.cp) | modul `text`: `trim`, `split`, dan `replace` |
| [`examples/regex.cp`](examples/regex.cp) | modul `regex`: `match`, `search`, `find_all`, `replace`, dan `split` |
| [`examples/uuid.cp`](examples/uuid.cp) | modul `uuid`: `v4`, `v7`, validasi, parsing, dan format |
| [`examples/binary.cp`](examples/binary.cp) | modul `binary`: `pack`, `unpack`, endianness, dan padding |
| [`examples/csv.cp`](examples/csv.cp) | modul `csv`: parsing, objek header, quoting, dan stringify |
| [`examples/argparse.cp`](examples/argparse.cp) | modul `argparse`: flag, tipe, default, dan argumen posisional |
| [`examples/compression.cp`](examples/compression.cp) | modul `compression_native`: gzip, zlib, deflate, dan checksum |
| [`examples/logging.cp`](examples/logging.cp) | modul `logging`: level, handler, dan field terstruktur |
| [`examples/pathlib.cp`](examples/pathlib.cp) | modul `pathlib`: atribut path, `glob`/`rglob`, dan operasi filesystem |
| [`examples/itertools.cp`](examples/itertools.cp) | modul `itertools`: urutan, kombinatorika, dan iterator tak hingga |
| [`examples/process.cp`](examples/process.cp) | modul `process`, `float()`, `ord()`, dan `text.chars()` |
| [`examples/multiprocessing.cp`](examples/multiprocessing.cp) | modul `multiprocessing`: `Process`+`Queue`, `Manager`, `shared_memory`, `Array`, dan `Value` |
| [`examples/data.cp`](examples/data.cp) | array, dictionary, float, modul `env`, dan `json.write` |
| [`examples/shell.cp`](examples/shell.cp) | modul `shell`: jalankan perintah dan baca `out`/`err`/`status` |
| [`cplus-registry: packages/harbor`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/harbor) | web server: routing, parameter, JSON, dan header (modul external `harbor`) |
| [`examples/gemini.cp`](examples/gemini.cp) | chatbot Gemini API (`http.post_json` + `json`; butuh internet, libcurl, API key) |
| [`examples/kalkulator.cp`](examples/kalkulator.cp) | kalkulator interaktif sekaligus mode baris perintah |

## REPL

`./cplus` tanpa argumen membuka REPL. Blok `{ ... }` atau string multi-baris yang belum ditutup
dilanjutkan di baris berikutnya, ekspresi polos langsung menampilkan hasilnya, dan error tidak menutup
sesi. Di REPL, ketik `exit`/`quit` atau Ctrl+D untuk keluar. Di skrip, panggil `exit([code])`.

## Pengembangan

```sh
make          # build
make test     # jalankan tests/run.sh (membandingkan output examples/ dengan tests/expected/)
make clean
```

Struktur kode:

```
VERSION        satu sumber nomor versi
install.sh     installer/update satu langkah dari source
src/
  token.[ch]    kosakata bahasa
  lexer.[ch]    teks -> token
  parser.[ch]   token -> AST (recursive descent)
  ast.h         jenis node
  eval.[ch]     evaluator AST + fungsi bawaan
  http.[ch]     modul bawaan `http` (libcurl)
  datetime.[ch] modul bawaan `time` dan `datetime`
  json.[ch]     modul bawaan `json` (parse, baca, dan tulis JSON)
  regexp.[ch]   modul bawaan `regex` (POSIX ERE)
  process.[ch]  modul bawaan `process` (output mentah dan spawn/pipeline proses eksternal)
  fs.[ch]       modul bawaan `fs` (file biner dan direktori)
  sqlite.[ch]   driver native internal untuk paket external `sqlite`
  supervisor.[ch] driver native internal untuk paket external `supervisor`
  dotenv.[ch]   modul bawaan `env` untuk membaca file `.env`
  shell.[ch]    modul bawaan `shell` (jalankan perintah lewat `/bin/sh`)
  net.[ch]      modul bawaan `net` (socket listen/accept/connect/read/write)
  package.[ch]  perintah CLI `cplus install`, `cplus update`, `cplus list`, `cplus show`, dan `cplus search`
  upgrade.[ch]  perintah CLI `cplus upgrade` (binary release / source)
  download.[ch] unduhan HTTP dengan libcurl atau curl/wget
  sha256.[ch]   verifikasi checksum unduhan
  version.[ch]  perbandingan versi
  sysutil.[ch]  helper proses dan filesystem
  env.[ch]      nilai dan scope
  module.[ch]   pencarian dan pemuatan modul
  error.[ch]    penghentian error (keluar di mode file, kembali ke prompt di REPL)
  main.c        CLI dan REPL
lib/            library standar (ditulis dalam C+)
docs/           cheat sheet dan panduan (termasuk threading dan supervisor)
examples/       contoh program
tests/          tes regresi (http_server.py = server lokal untuk tes modul http)
```

## Bytecode VM dan `.cpc`

`cplus` menjalankan script `.cp` dengan backend bytecode VM secara default. Gunakan `--ast` untuk fallback ke interpreter AST.

```bash
cplus main.cp                  # default VM
cplus --ast main.cp            # fallback AST
cplus --vm main.cp             # eksplisit VM
cplus compile main.cp -o main.cpc
cplus execute main.cpc arg1
./main.cpc                     # jika prefiks shebang menunjuk ke cplus
```

Saat mode VM, `.cp` bisa memakai cache bytecode internal di `.cpcache/bytecode/` (root proyek/entry script). Cache divalidasi dengan versi format/build + metadata file sumber; cache stale/corrupt/read-only akan fallback ke compile normal.

Kontrol cache:

```bash
cplus --no-cache --vm main.cp
cplus --cache-dir /tmp/cplus-cache --vm main.cp
CPLUS_NO_CACHE=1 cplus --vm main.cp
CPLUS_CACHE_DIR=/tmp/cplus-cache cplus --vm main.cp
```

Catatan: `.cpc` adalah format bytecode versi/arsitektur tertentu (bukan paket standalone). `--check` tidak menulis cache. REPL tetap memakai jalur AST.

## Batasan saat ini

- Integer 64-bit (`-9223372036854775808` sampai `9223372036854775807`). Literal di luar
  rentang ditolak saat parse (`9223372036854775808` hanya sah sebagai magnitudo
  `-9223372036854775808`). Overflow aritmetika (`+`, `-`, `*`, negasi, serta
  `INT64_MIN / -1` dan `INT64_MIN % -1`) dilaporkan sebagai error runtime `integer overflow`
  yang bisa ditangkap `try/catch` — tidak wrap dan tidak crash. Perbandingan dua integer
  eksak; perbandingan campuran integer/float lewat `double`, jadi angka bulat di atas 2^53
  hanya terjamin presisinya bila sesama integer. Float memakai presisi `double`.
- Ekspresi yang berisi literal dict di dalam `${...}` belum didukung; hitung dulu dan simpan ke
  variabel. String di dalam `${...}` boleh memakai kutip apa saja — termasuk sama dengan kutip
  luar, mis. `"${f("x")}"` — dan boleh berisi `}`. Escape NUL (`\0`, `\x00`, `\u0000`) tetap
  tidak didukung di literal string; gunakan literal `bytes` (`b"..."`) atau nilai `bytes` runtime
  untuk data biner.
- Fungsi modul native C (mis. `json.parse`, `http.get`) belum bisa dipakai sebagai nilai;
  yang bisa hanya fungsi bawaan global (`print`, `len`, ...) dan fungsi dari modul C+
  seperti `math.sqrt`.
- Multiprocessing marshal (Queue/Pipe/Pool/Manager) belum mendukung `bytes`, `tuple`, `set`, atau
  `range`; bungkus data biner sebagai string hex/base64 atau gunakan `shared_memory`.
- Modul `regex` memakai POSIX ERE: belum ada lazy quantifier, lookaround, named group, atau
  shorthand seperti `\d`. Pola/teks string atau bytes tidak boleh mengandung byte NUL dan eksekusi
  tidak punya batas waktu.
- Evaluator di dalam satu proses tetap menjalankan satu thread pada satu waktu (model GIL-style
  dengan preemption `switch_interval`); modul `threading` tidak menyediakan evaluasi paralel
  multicore. Untuk paralelisme multicore gunakan `multiprocessing`, yang menjalankan proses OS
  terpisah sehingga objek yang dibagi harus `JSON`-marshallable (atau memakai `shared_memory`,
  `Value`, `Array`, dan `Manager`).
- OOP: class hanya di level top-level, single inheritance, tanpa metaclass atau
  abstract/interface dan tanpa cycle collector. Class attribute/method (`static`), field default
  per-instance, `property`, `isinstance`/`classof`, dan hook operator/protokol sudah tersedia;
  member privat hanya konvensi `_nama`. Instance hanya hashable jika memiliki `__hash__`;
  class/bound method/property unhashable serta instance/class/bound method/property tidak dapat
  di-JSON, CSV, atau di-marshal multiprocessing.
- Multiprocessing: `fork` hanya sah pada runtime tenang (tanpa coroutine non-main aktif, job
  worker pool tertunda, atau supervisor aktif). `spawn`/`forkserver` memuat ulang file skrip
  (wajib guard `__name__ == "__main__"`), hanya menerima target fungsi top-level, dan argumen
  mengikuti batas marshal JSON. Marshal multiprocessing (Queue/Pipe/Pool/Manager) hanya mendukung
  `nil`, boolean, angka, float, string, array, dan dictionary; `bytes`, `tuple`, `set`, `range`,
  serta class/instance/bound method/property ditolak dengan error jelas. `Manager` memakai nilai
  JSON-marshallable dan server single-threaded; `shared_memory` hanya blok byte; `Value`/`Array`
  hanya numerik. `forkserver` saat ini memakai jalur worker spawn dengan fd bersih, bukan server
  persisten. Bahasa C+ sudah memiliki `class` untuk OOP, tetapi subclassing `Process`/`Pool`
  (`class X(Process)`) belum diimplementasikan.
- Dependency paket registry belum dipasang otomatis (harus sudah terpasang); paket multi-file
  didukung lewat entry `__init__.cp` dan daftar `files`.
- Supervisor bersifat kooperatif: tidak ada kill preemptif, link, mailbox, atau reset global saat restart.
- Baru diuji dan dirilis untuk Linux (x86_64/aarch64); belum ada build Windows native.

## Rencana

- [x] Modul `time` / `datetime`
- [x] Modul `http` untuk mengirim request
- [x] Modul `json` (`json.get` dengan path)
- [x] Float, array/list, dan dictionary
- [x] Instal modul eksternal dari registry (`cplus install`)
- [x] Discovery modul dari CLI (`cplus list`, `cplus list --available`, `cplus search`, `cplus show`) dan saran nama terdekat saat salah ketik pada `cplus install`/`cplus update`
- [x] Modul `shell` untuk menjalankan perintah
- [x] Pesan error parser yang lebih ramah (token dijelaskan, karakter tak dikenal dan string tak tertutup dilaporkan)
- [x] Modul `net` (socket) dan modul external `harbor` untuk web server
- [x] Modul `crypto` (encoding, random, utilitas, hashing, dan verifikasi)
- [x] Modul `threading` (thread sebagai objek, lock/event/condition/barrier/semaphore, timer, local, `thread_cancel`, dan `switch_interval`)
- [x] Supervisor gaya OTP (`supervisor_native` + paket external `supervisor`)
- [x] Modul `regex` (POSIX ERE) dan helper `text.trim`/`split`/`replace`
- [x] Modul `process` untuk output mentah, builtin `float()`/`ord()`, dan `text.chars()`
- [x] `__FILE__` berisi path absolut file yang sedang dieksekusi
- [x] Multiprocessing lintas proses: `Process`/`Queue`/`Pipe`/`Pool`/sync/`with`, `Manager` (`Namespace`/`dict`/`list`/`Queue`), `shared_memory`/`Value`/`Array`, `set_start_method`/`get_context`, dan start method `fork`/`spawn`/`forkserver` ([docs](docs/multiprocessing.md))
- [x] Class/OOP: `class`, `extends`, `super`, bound method, `__init__`, field default per-instance, `static`, `property`, hook protokol/operator, `isinstance`/`classof`, `export class`, dan `.cpc` versi 4
- [ ] Opsional: subclassing `Process`/`Pool` (class bahasa sudah tersedia)
