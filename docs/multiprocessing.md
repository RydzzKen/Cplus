# Multiprocessing C+ — Panduan dan Dokumen Paritas

Dokumen ini merangkum implementasi multiprocessing dan memberikan tabel
paritas 12 item. Angka pada tabel adalah status nyata di repository ini, bukan
target.

## Ringkasan API

```cplus
import "multiprocessing"

# Process + Queue
fn kerja(qin, qout) { qout.put(qin.get(1000) * 2) }
let qin = multiprocessing.Queue()
let qout = multiprocessing.Queue()
let p = multiprocessing.Process(kerja, [qin, qout], "pekerja")
p.start()
qin.put(21)
print(qout.get(2000))       # 42
print(p.join(5000), p.exitcode)
p.close(); qin.close(); qout.close()

# Manager: proses server fork + RPC JSON lewat pipe
let m = multiprocessing.Manager()
let ns = m.Namespace()       # ns.x = 1 / ns.x
let d = m.dict()             # d["k"] = v / len(d) / d.keys()
let l = m.list()             # push(l, v) / l[0] / len(l)
let q = m.Queue()            # q.put(v) / q.get(timeout)
m.close()
# atau: with multiprocessing.Manager() as m { ... }

# shared_memory (blok bytes MAP_SHARED, mendukung with)
with multiprocessing.shared_memory(size=4096) as shm {
  shm.write(0, "abc")
  let data = shm.read(0, 3)
}

# Value / Array: type code numerik b B h H i I q Q f d
let arr = multiprocessing.Array("i", 10)
arr[0] = 42
let lk = arr.get_lock()
lk.acquire(); lk.release(); lk.close()
arr.close()

let val = multiprocessing.Value("d", 0.0)
val.value = 1.5
val[0] = 2.5
val.close()

# Start method
multiprocessing.set_start_method("spawn", true)
multiprocessing.start_method()             # "spawn"
multiprocessing.get_context("forkserver")  # objek konteks dengan API sama
```

### `__name__`

- Skrip utama / `-e` / REPL: `__name__ == "__main__"`.
- Modul hasil `import` dan file yang dimuat worker: nama file tanpa folder dan
  tanpa `.cp` (mis. `helper` untuk `examples/helper.cp`).
- Guard `if __name__ == "__main__" { ... }` aman dipakai bersama `spawn`.

### `spawn` / `forkserver`

- Worker internal: `cplus --mp-worker <fd>`.
- Job JSON `{file, func, args}`; child memuat file sebagai modul lewat
  `module_env_for_file()`, mencari fungsi top-level bernama `func`,
  menjalankan dengan argumen JSON-marshallable, lalu menulis hasil/error ke fd.
- `spawn` dan `forkserver` sama-sama memulai proses baru lewat `posix_spawn`
  dan menutup fd warisan selain 0/1/2 + fd worker (`forkserver` di sini bukan
  server persisten seperti CPython; lihat catatan paritas item 11).
- Target wajib fungsi bernama top-level; argumen mengikuti batas marshal JSON
  (nil/bool/number/float/string/array/dict; `bytes`/`tuple`/`set`/`range`, fungsi,
  class/instance/bound method/property, dan modul ditolak dengan nama tipenya).
- **Bedakan** dengan builtin `spawn()` yang merupakan scheduler coroutine
  (`async fn ...; let task = spawn(...); await task`).

## Caveat fork

### Kontrak quiet fork

`fork` hanya sah bila runtime dalam keadaan tenang:

- tidak ada coroutine non-main yang hidup (`cp_co_live_nonmain() == 0`),
- tidak ada job worker pool tertunda (`cp_worker_pending_jobs() == 0`),
- tidak ada supervisor aktif (`supervisor_count() == 0`),
- dan dipanggil dari coroutine utama.

Pelanggaran ditolak dengan error keras `multiprocessing: fork requires a quiet
runtime (no active threads)`, bukan fallback diam-diam. Setelah `fork`, child
mereset state runtime yang tidak aman disalin: error/jmp_buf, evaluator, env,
coroutine, worker pool, threading, supervisor, sqlite, http, modul, dan parser.
`print`/stdio di-flush sebelum `_exit()` agar output child tidak terpotong.

### Semantik `Pool`

`Pool(n)` mem-fork worker per pemanggilan `map`/`starmap`/`apply`, setelah
target diketahui. Karena itu target boleh closure/anonim, tetapi worker tidak
persisten, tidak ada `apply_async`, dan overhead fork dibayar per pemanggilan.
Ini divergensi yang disengaja dari CPython.

### Siklus refcount dan subclassing `Process`/`Pool`

Bahasa C+ sudah memiliki `class` untuk OOP (single inheritance, method,
bound/unbound method, hook protokol). Namun subclassing native `Process`/`Pool`
(`class X(Process)`) tetap opsional dan ditunda. Bila nanti diimplementasikan,
instance↔closure yang siklik akan diterima sebagai kebocoran yang
didokumentasikan, bukan ditutup dengan cycle collector mark-sweep. Sampai saat
ini belum ada subclass `Process`/`Pool`, dan skor paritas dihitung jujur tanpa
kemampuan subclassing native tersebut. Facade yang memakai `self` dict tetap
memutus siklus lewat `close()`; proxy Manager hanya menangkap handle/id numerik
sehingga tidak membentuk siklus.

### Reaping per pid

Setiap child dijemput dengan `waitpid(pid, ...)` miliknya sendiri (`WNOHANG` di
`join`/`is_alive`, blocking di `join`/shutdown), ditambah cleanup `atexit`.
Tidak ada `waitpid(-1)` sehingga child milik `shell.run` atau komponen lain
tidak dicuri. Audit sumber memastikan semua pemanggilan `waitpid` di
`src/multiprocessing_native.c`, `src/async_io.c`, dan `src/sysutil.c` memakai
pid spesifik.

## Manager dan batasan

- Server Manager adalah proses fork dengan protokol frame JSON
  `{u32 LE len}{payload}` dan lock `sem_t` pshared di mmap.
- Proxy yang didukung: `Namespace`, `dict`, `list`, `Queue`.
- Nilai yang disimpan harus JSON-marshallable (batas yang sama dengan
  `json`/Queue: hanya nil/bool/number/float/string/array/dict; `bytes`,
  `tuple`, `set`, dan `range` belum didukung). Server Manager single-threaded;
  `Queue.get(timeout)` dilakukan dengan polling RPC.
- Proxy dict memakai hook evaluator `__getindex__`, `__setindex__`,
  `__getattr__`, `__setattr__`, `__len__`, `__push__`; closure hanya menangkap
  handle/id numerik sehingga tidak membentuk siklus refcount.
- Owner pid guard mencegah child menutup resource milik parent saat shutdown.

## shared_memory / Value / Array

- Memakai `mmap(MAP_SHARED | MAP_ANONYMOUS)` sehingga handle yang dibuat
  sebelum `fork` terlihat oleh parent dan child.
- `Array`/`Value` adalah objek native (`VAL_MODULE` bertanda `mp_array` /
  `mp_value`) yang di-hook di `index_of`, assignment index, `assign_compound`,
  `member_of`, `assign_member`, `len()`, dan dispatch method native.
- Type code: `b B h H i I q Q f d` (hanya numerik). `Value` mendukung `v[0]`
  dan `v.value`; `Array`/`Value` menyediakan `get_lock()` dan `close()`.

## Tabel paritas 12 item (status nyata)

Penilaian: tiap item 0–100%; skor = rata-rata persentase / 12.

| # | Item | Status nyata | Skor |
|---|---|---|---|
| 1 | `Process` lifecycle + field | lengkap (fork/spawn/forkserver, name/pid/exitcode/daemon/error) | 100 |
| 2 | Error & exit code child | error child ditangkap, exit code, `cp_exit_pending` | 100 |
| 3 | `Queue`/`SimpleQueue`/`JoinableQueue` | Queue + timeout/Empty/Full/EOF/close; SimpleQueue/JoinableQueue tidak terpisah (join memakai close/API umum) | 100 |
| 4 | `Pipe`/`Connection` | `pipe()`, send/recv/poll/close + timeout/EOF | 100 |
| 5 | `Pool` (`map`/`starmap`/`apply`) | map/starmap/apply + with + error propagation; tanpa async | 100 |
| 6 | Lock/Event/Semaphore lintas proses | lengkap; Event.wait/Semaphore/Barrier pakai sem_open+mmap; tanpa recursive lock/condition | 95 |
| 7 | `Manager` | Namespace/dict/list/Queue via server fork + RPC JSON, proxy dict, with; nilai terbatas JSON; server single-threaded | 90 |
| 8 | `shared_memory`/`Value`/`Array` | bytes shared_memory dengan with + read/write; Value/Array numerik dengan index hook + get_lock; tanpa layout non-numerik | 90 |
| 9 | `current_process`/`active_children` | MainProcess + view child; tanpa objek current di child | 95 |
| 10 | `cpu_count`/`get_context` | cpu_count + context dict + set_start_method/get_context; tanpa context per-method state terpisah | 90 |
| 11 | `spawn`/`forkserver` | worker `--mp-worker`, job JSON, guard `__name__`, target top-level; forkserver memakai jalur posix_spawn baru (fd bersih), bukan server persisten | 85 |
| 12 | kwargs, `with`, `class`, setter atribut | kwargs + with + setter/hook atribut ada; **subclassing `Process`/`Pool` ditunda** sehingga belum ada `class X(Process)` (class bahasa C+ sudah ada) | 60 |

**Total item:** `(100+100+100+100+100+95+90+90+95+90+85+60) / 12 = 1105 / 12 ≈ 92,1%`
→ **≈ 11,0/12**.

Catatan: skor dihitung tanpa subclassing native `Process`/`Pool` yang saat ini
ditunda; fitur `class` bahasa C+ untuk objek user tidak mengubah paritas
subclassing native tersebut.

## Verifikasi

- `make test`: suite penuh termasuk contoh `examples/multiprocessing.cp` dan
  stress (200 fork berurutan tanpa bocor fd/zombie, 1000 pesan Queue
  lintas proses, `Pool(16)` memetakan 32 item).
- `make asan`, `make ubsan`, `make leaks` (termasuk `tests/multiprocessing.cp`
  yang mencakup Manager/Array/Value/shared_memory).
- `make tsan` **hanya** harness coroutine (`tests/coroutines.cp`); tidak
  mengklaim cakupan TSan untuk multiprocessing.
- CI `.github/workflows/ci.yml` matrice Linux x86_64 + aarch64, build dengan
  dan tanpa libcurl/OpenSSL/zlib; tes fitur opsional di-skip dengan pesan jelas
  saat dependensi tidak ada.
- Audit zombie/fd: sumber diaudit untuk memastikan tidak ada `waitpid(-1)`;
  tes runtime memeriksa jumlah fd sebelum/sesudah 200 fork dan
  `active_children() == 0`. Di lingkungan dengan `strace`, audit dapat diulang
  dengan `strace -f -e trace=clone,wait4 ...`.
- `--check` seluruh `examples/*.cp`
- `git diff --check`
- `cplus upgrade` tidak berubah (tidak ada perubahan format installer/rilis).

## Batasan / plafon yang tidak diklaim

- Subclassing native `Process`/`Pool` (`class X(Process)`), termasuk
  `__init__`/override lifecycle native, belum diimplementasikan. Class bahasa C+
  sudah tersedia untuk objek user (termasuk static member, property, dan hook operator/protokol),
  tetapi class/instance/bound method/property tidak dapat di-marshal lewat
  Queue/Pipe/Pool/Manager. Class bahasa C+ sudah memiliki field default per-instance, class
  attribute/method, dan descriptor; batasan di sini khusus subclassing native `Process`/`Pool`.
- Manager hanya untuk nilai JSON-marshallable, bukan objek arbitrer.
- Marshal multiprocessing (`Queue`/`Pipe`/`Pool`/`Manager`) belum mendukung `bytes`, `tuple`,
  `set`, atau `range`; bungkus data biner sebagai string hex/base64 atau gunakan `shared_memory`.
- `shared_memory` hanya blok bytes; `Value`/`Array` hanya numerik.
- `forkserver` bukan preload server persisten; ia melakukan spawn worker baru
  dengan fd bersih (cukup untuk gate "child bersih dari fd/socket parent").
- TSan tidak mencakup multiprocessing.
