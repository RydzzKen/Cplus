# Panduan Modul `threading`

Modul bawaan `threading` memberi C+ thread sebagai objek, primitif sinkronisasi, timer, dan
storage per-coroutine. Panduan ini fokus pada cara memakainya dengan aman; ringkasan sintaks
tetap ada di [cheatsheet](cheatsheet.md), dan gambaran seluruh bahasa ada di
[README](../README.md).

## Model eksekusi

C+ memakai model **GIL-style**: evaluator hanya menjalankan satu thread pada satu waktu. Setiap
coroutine/thread tetap memiliki pthread sendiri, sehingga `threading.thread_id()` bisa berbeda,
tetapi tidak ada evaluasi paralel multicore.

- Run token berpindah di *checkpoint* evaluator setelah interval `threading.switch_interval(ms)`
  habis. Default 5 ms; `0` berarti berpindah di setiap checkpoint.
- `threading.yield()` memberi coroutine lain yang siap kesempatan berjalan.
- `threading.sleep(ms)` tidur sambil **melepas** run token, jadi coroutine lain tetap jalan.
  `time.sleep()` justru menahan run token.
- Operasi blocking di `fs`, `shell`, `http`, dan `net` melepas run token selama menunggu.

Konsekuensinya, `threading` cocok untuk koordinasi dan pekerjaan I/O-bound, bukan untuk
mempercepat loop CPU murni.

## Memulai

```cplus
import "threading"

print(threading.cpu_count())    # jumlah CPU logis
print(threading.thread_id())    # id thread OS coroutine aktif

async fn kerja(n) { return n * 2 }
let t = kerja(21)

threading.yield()               # beri coroutine lain kesempatan
threading.sleep(50)             # tidur 50 ms tanpa menahan run token
print(await t)                  # 42
```

| Fungsi | Keterangan |
|---|---|
| `threading.cpu_count()` | jumlah CPU logis, minimal `1` |
| `threading.thread_id()` | id thread OS tempat coroutine aktif berjalan |
| `threading.yield()` | beri kesempatan coroutine lain yang siap |
| `threading.sleep(ms)` | tidur `ms` milidetik (integer atau float) sambil melepas run token |
| `threading.switch_interval([ms])` | baca interval saklar; dengan argumen, set dan kembalikan nilai lama |

## Thread sebagai objek

Thread dibuat sebagai handle lalu dijalankan eksplisit. Gaya API-nya fungsi, bukan method:
`threading.thread_start(t)`, bukan `t.start()`.

```cplus
async fn kerja(n) { return n * 2 }

let t = threading.thread_new(kerja, [21], "pekerja")
print(threading.thread_name(t))       # pekerja
threading.thread_start(t)
print(threading.thread_join(t, 1000)) # true kalau selesai dalam 1 detik
print(threading.thread_error(t))      # nil kalau tidak ada error
```

| Fungsi | Keterangan |
|---|---|
| `thread_new(fn [, args [, name [, daemon]]])` | handle thread baru; `args` array yang disalin saat dibuat |
| `thread_start(t)` | mulai thread; start dua kali adalah error |
| `thread_join(t [, timeout_ms])` | tunggu selesai, kembalikan `bool` |
| `thread_is_alive(t)` | apakah thread masih hidup |
| `thread_name(t)` | nama thread, default `Thread-<n>` |
| `thread_ident(t)` | id coroutine (`nil` sebelum start) |
| `thread_native_id(t)` | id thread OS (`nil` sebelum start) |
| `thread_error(t)` | pesan error tak tertangkap di thread, atau `nil` |
| `thread_cancel(t [, timeout_ms])` | minta thread berhenti, lalu tunggu selesai; `bool` |
| `thread_daemon(t)` / `thread_set_daemon(t, bool)` | baca/set daemon (set hanya sebelum start) |
| `current_thread()` / `main_thread()` | handle thread aktif / thread utama |
| `active_count()` / `thread_enumerate()` | jumlah dan array handle thread hidup |

`thread_join` **tidak** melempar error thread; hasilnya `bool`. Pesan error dibaca lewat
`thread_error(t)`.

`thread_cancel(t [, timeout_ms])` meminta thread berhenti secara **kooperatif**: flag cancel
diperiksa di checkpoint evaluator, `yield`, park, dan akhir operasi blocking. Thread yang sedang
tidur atau menunggu akan keluar pada kesempatan berikutnya; panggilan C yang panjang (misalnya
HTTP) baru bisa dihentikan setelah panggilan itu kembali. Bila tenggat habis, fungsi
mengembalikan `false` dan thread tetap ditandai untuk berhenti. Thread yang dibatalkan bukan
thread gagal, jadi `thread_error(t)` tetap `nil`. Membatalkan main thread atau thread sendiri
adalah error keras.

```cplus
fn pekerja() {
  while true { threading.sleep(10) }
}

let t = threading.thread_new(pekerja)
threading.thread_start(t)
threading.sleep(30)
print(threading.thread_cancel(t, 2000))   # true
```

### Daemon dan akhir program

- Saat program selesai normal, thread non-daemon ditunggu sampai selesai.
- Thread daemon dibatalkan pada checkpoint/park berikutnya dan tidak ditunggu.
- `exit([code])` mengakhiri proses **segera**: blok `finally` yang aktif tetap dijalankan,
  tetapi thread non-daemon **tidak** ditunggu. Hentikan thread secara eksplisit bila perlu
  cleanup.

## Primitif sinkronisasi

Semua operasi tunggu menerima `timeout_ms` opsional; tanpa argumen atau `-1` berarti tanpa batas,
dan hasilnya `false` bila tenggat habis (kecuali disebut lain).

### Event

```cplus
let e = threading.event_new()
threading.event_set(e)
print(threading.event_is_set(e))     # true
print(threading.event_wait(e, 100))  # true, langsung karena sudah di-set
threading.event_clear(e)
```

`event_new()`, `event_set(e)`, `event_clear(e)`, `event_is_set(e)`, `event_wait(e [, ms])`.

### Lock dan RLock

```cplus
let l = threading.lock_new()
threading.lock_acquire(l)            # antrean FIFO
threading.lock_release(l)            # error bila bukan pemegang
print(threading.lock_locked(l))      # false

let r = threading.rlock_new()        # boleh masuk ulang oleh pemilik yang sama
threading.rlock_acquire(r)
threading.rlock_acquire(r)
threading.rlock_release(r)
threading.rlock_release(r)
```

`lock_new`, `lock_acquire(l [, ms])`, `lock_release(l)`, `lock_locked(l)`, dan pasangan `rlock_*`.

### Semaphore

```cplus
let s = threading.semaphore_new(2)
print(threading.semaphore_acquire(s, 0))  # true
threading.semaphore_release(s)

let b = threading.bounded_semaphore_new(1)
threading.semaphore_release(b)            # error: melebihi nilai awal
```

`semaphore_new(n)`, `bounded_semaphore_new(n)`, `semaphore_acquire(s [, ms])`,
`semaphore_release(s)`.

### Condition

`Condition` selalu terikat ke lock eksplisit. `condition_wait` melepas lock, menunggu, lalu
mengambilnya kembali sebelum kembali.

```cplus
let l = threading.lock_new()
let c = threading.condition_new(l)

threading.lock_acquire(l)
threading.condition_wait(c, 100)     # false bila timeout, lock tetap dipegang
threading.condition_notify(c)        # wajib memegang l
threading.condition_notify_all(c)    # wajib memegang l
threading.lock_release(l)
```

`condition_new(lock)`, `condition_wait(c [, ms])`, `condition_notify(c)`,
`condition_notify_all(c)`.

### Barrier

```cplus
let b = threading.barrier_new(3)
let idx = threading.barrier_wait(b)  # 0..parties-1
```

`barrier_new(parties)`, `barrier_wait(b [, ms])`, `barrier_parties(b)`,
`barrier_n_waiting(b)`, `barrier_broken(b)`, `barrier_abort(b)`, `barrier_reset(b)`.
Berbeda dengan primitif lain, timeout pada `barrier_wait` adalah **error keras** (barrier
menjadi broken).

### Timer

```cplus
let tm = threading.timer_new(50, fn() { print("jalan") })
threading.timer_start(tm)
threading.timer_cancel(tm)           # true bila belum menembak
```

`timer_new(ms, fn [, args])`, `timer_start(t)`, `timer_cancel(t)`.

### Thread-local

```cplus
let loc = threading.local_new()
threading.local_set(loc, "kunci", 42)
print(threading.local_get(loc, "kunci"))   # per coroutine pemanggil
```

`local_new()`, `local_set(l, key, value)`, `local_get(l, key)` (`nil` bila belum diset).
Storage dibersihkan saat coroutine selesai.

## Pola: producer–consumer

Contoh lengkap dengan lock dan condition. Antrean memakai array dan indeks `head`, karena array
C+ belum punya operasi hapus di depan.

```cplus
import "threading"

let queue = []
let head = 0
let stopped = false
let lock = threading.lock_new()
let ready = threading.condition_new(lock)

fn produce(n) {
  threading.lock_acquire(lock)
  push(queue, n)
  threading.condition_notify(ready)
  threading.lock_release(lock)
}

fn consume() {
  threading.lock_acquire(lock)
  while head >= len(queue) and not stopped {
    threading.condition_wait(ready)
  }
  if head >= len(queue) {
    threading.lock_release(lock)
    return nil
  }
  let value = queue[head]
  head = head + 1
  threading.lock_release(lock)
  return value
}

async fn producer() {
  for i in range(5) { produce(i) }
  threading.lock_acquire(lock)
  stopped = true
  threading.condition_notify_all(ready)
  threading.lock_release(lock)
}

async fn consumer() {
  let out = []
  while true {
    let v = consume()
    if v == nil { break }
    push(out, v)
  }
  return out
}

let p = producer()
let c = consumer()
await p
print(await c)                      # [0, 1, 2, 3, 4]
```

Aturan penting: selalu cek kondisi di dalam `while`, bukan `if`, karena penunggu bisa bangun
tanpa datanya benar-benar siap.

## Kesalahan umum

Pemakaian salah berikut adalah **error keras**, bukan nilai balik:

- `thread_start` pada thread yang sudah dimulai.
- `lock_release` pada lock yang tidak dipegang pemanggil, atau `rlock_release` oleh non-pemilik.
- `semaphore_release` berlebihan pada bounded semaphore.
- `condition_notify` tanpa memegang lock yang terikat.
- `thread_join` pada thread sendiri.
- `thread_cancel` pada main thread atau thread pemanggil sendiri.
- `timeout_ms` negatif selain `-1`.
- `threading.sleep` dengan nilai negatif.

Selalu lepaskan lock di jalur sukses maupun error. Karena `try`/`finally` tersedia, cleanup
bisa ditaruh di `finally`:

```cplus
threading.lock_acquire(lock)
try {
  # kerja yang mungkin gagal
} finally {
  threading.lock_release(lock)
}
```

## Lihat juga

- [`examples/async.cp`](../examples/async.cp) — `async fn`, `await`, `spawn`.
- [Panduan `supervisor_native`](supervisor.md) — restart otomatis gaya OTP di atas coroutine.
- [`tests/run.sh`](../tests/run.sh) — banyak contoh kecil untuk setiap primitif.
- [Cheat sheet](cheatsheet.md#threading) — ringkasan API.
