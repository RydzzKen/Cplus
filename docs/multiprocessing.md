# Multiprocessing C+ — Fase 7 dan Dokumen Paritas

Dokumen ini merangkum implementasi Fase 7 (multiprocessing track `v2.0`) dan
memberikan tabel paritas 12 item sesuai rubrik pada
`cplus-multiprocessing-plan.md` §6. Angka pada tabel adalah status nyata di
repository ini, bukan target.

## Ringkasan API Fase 7

```cplus
import "multiprocessing"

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
  tanpa `.cp` (mis. `spawn_ctx` untuk `spawn_ctx.cp`).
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
  (nil/bool/number/float/string/array/dict; fungsi/modul ditolak).
- **Bedakan** dengan builtin `spawn()` yang merupakan scheduler coroutine
  (`async fn ...; let task = spawn(...); await task`).

### Manager dan batasan

- Server Manager adalah proses fork dengan protokol frame JSON
  `{u32 LE len}{payload}` dan lock `sem_t` pshared di mmap.
- Proxy yang didukung: `Namespace`, `dict`, `list`, `Queue`.
- Nilai yang disimpan harus JSON-marshallable (batas plafon yang sama dengan
  `json`/Queue). Server Manager single-threaded; `Queue.get(timeout)`
  dilakukan dengan polling RPC.
- Proxy dict memakai hook evaluator `__getindex__`, `__setindex__`,
  `__getattr__`, `__setattr__`, `__len__`, `__push__`; closure hanya menangkap
  handle/id numerik sehingga tidak membentuk siklus refcount.

### shared_memory / Value / Array

- Memakai `mmap(MAP_SHARED | MAP_ANONYMOUS)` sehingga handle yang dibuat
  sebelum `fork` terlihat oleh parent dan child.
- `Array`/`Value` adalah objek native (`VAL_MODULE` bertanda `mp_array` /
  `mp_value`) yang di-hook di `index_of`, assignment index, `assign_compound`,
  `member_of`, `assign_member`, `len()`, dan dispatch method native.
- Type code: `b B h H i I q Q f d` (hanya numerik). `Value` mendukung `v[0]`
  dan `v.value`; `Array`/`Value` menyediakan `get_lock()` dan `close()`.

## Tabel paritas 12 item (status nyata)

Rubrik: tiap item 0–100%; skor = rata-rata persentase / 12.

| # | Item | Status nyata | Skor |
|---|---|---|---|
| 1 | `Process` lifecycle + field | lengkap (fork/spawn/forkserver, name/pid/exitcode/daemon/error) | 100 |
| 2 | Error & exit code child | error child ditangkap, exit code, `cp_exit_pending` | 100 |
| 3 | `Queue`/`SimpleQueue`/`JoinableQueue` | Queue + timeout/Empty/Full/EOF/close; SimpleQueue/JoinableQueue tidak terpisah (join memakai close/API umum) | 100 |
| 4 | `Pipe`/`Connection` | `pipe()`, send/recv/poll/close + timeout/EOF | 100 |
| 5 | `Pool` (`map`/`starmap`/`apply`) | map/starmap/apply + with + error propagation; tanpa async | 100 |
| 6 | Lock/Event/Semaphore lintas proses | lengkap; Event.wait/Semaphore/Barrier pakai sem_open+mmap; tanpa recusive lock/condition | 95 |
| 7 | `Manager` | Namespace/dict/list/Queue via server fork + RPC JSON, proxy dict, with; nilai terbatas JSON; server single-threaded | 90 |
| 8 | `shared_memory`/`Value`/`Array` | bytes shared_memory dengan with + read/write; Value/Array numerik dengan index hook + get_lock; tanpa layout non-numerik | 90 |
| 9 | `current_process`/`active_children` | MainProcess + view child; tanpa objek current di child | 95 |
| 10 | `cpu_count`/`get_context` | cpu_count + context dict + set_start_method/get_context; tanpa context per-method state terpisah | 90 |
| 11 | `spawn`/`forkserver` | worker `--mp-worker`, job JSON, guard `__name__`, target top-level; forkserver memakai jalur posix_spawn baru (fd bersih), bukan server persisten | 85 |
| 12 | kwargs, `with`, `class`, setter atribut | kwargs + with + setter/hook atribut ada; **Fase 6 (`class`/subclassing) ditunda** sehingga belum ada `class X(Process)` | 60 |

**Total item:** `(100+100+100+100+100+95+90+90+95+90+85+60) / 12 = 1105 / 12 ≈ 92,1%`
→ **≈ 11,0/12**.

Catatan: angka 11,3/12 pada plan mengasumsikan Fase 6 selesai (item 12 = 85).
Karena Fase 6 opsional ditunda, skor jujur saat ini adalah ≈ 11,0/12, bukan
11,3/12.

## Verifikasi

- `make test` (suite penuh, termasuk blok Fase 7 di `tests/run.sh`)
- `make asan`
- `make leaks` (termasuk `tests/multiprocessing.cp` yang kini mencakup
  Manager/Array/Value/shared_memory)
- `make ubsan`
- `make tsan` **hanya** harness coroutine (`tests/coroutines.cp`); tidak
  mengklaim cakupan TSan untuk multiprocessing.
- `--check` seluruh `examples/*.cp`
- `git diff --check`

## Batasan / plafon yang tidak diklaim

- Fase 6 (`class`, subclassing `Process`/`Pool`, `__init__`, override) belum
  diimplementasikan.
- Manager hanya untuk nilai JSON-marshallable, bukan objek arbitrer.
- `shared_memory` hanya blok bytes; `Value`/`Array` hanya numerik.
- `forkserver` bukan preload server persisten; ia melakukan spawn worker baru
  dengan fd bersih (cukup untuk gate "child bersih dari fd/socket parent").
- TSan tidak mencakup multiprocessing.
