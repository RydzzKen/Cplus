# Panduan `supervisor_native`

`supervisor_native` adalah driver bawaan (ditulis dalam C) untuk menjalankan child sebagai
coroutine dan me-restart-nya otomatis dengan strategi gaya OTP: `one_for_one`, `one_for_all`, dan
`rest_for_one`. Paket external **`supervisor`** di registry membungkus driver ini dengan API
method-style; panduan ini menjelaskan keduanya.

```cplus
import "supervisor"

let counter = {"n": 0}

fn worker() {
  counter["n"] = counter["n"] + 1
  while true {
    threading.sleep(100)
  }
}

let sup = supervisor.start([
  supervisor.child("worker", worker, {"restart": "permanent"})
])

# ... nanti
sup.stop()
```

`cplus install supervisor` memasang wrapper-nya. Driver `supervisor_native` sudah ada di
interpreter, jadi tidak perlu langkah instalasi tambahan.

## Model

- Setiap child adalah coroutine C+ biasa: punya stack, variabel lokal, dan `threading.local`
  sendiri.
- Supervisor berjalan sebagai coroutine monitor yang memarkir dirinya dan dibangunkan oleh
  *finish hook* setiap kali child selesai, ditambah polling `tick_ms`.
- Child dan monitor ditandai daemon supaya supervisor yang menganggur tidak menahan akhir
  program. Saat proses berakhir, mereka dibatalkan seperti thread daemon lain.
- Global modul **dibagi** dengan program utama. Restart hanya menjalankan ulang fungsi `start`;
  global tidak di-reset.
- Tidak ada IPC, link, monitor, atau mailbox. Supervisor hanya mengamati selesai/gagal dan
  menjalankan kebijakan restart.

## API native

```cplus
import "supervisor_native"

let h = supervisor_native.start(specs[, opts])  # handle (number)
supervisor_native.run(specs[, opts])            # blocking; raise bila gagal
supervisor_native.stop(h[, timeout_ms])         # bool
supervisor_native.wait(h)                       # blocking; raise bila gagal
supervisor_native.status(h)                     # "running" | "stopped" | "failed"
supervisor_native.reason(h)                     # string atau nil
supervisor_native.which_children(h)             # array dictionary
supervisor_native.count_children(h)             # dictionary
supervisor_native.restart_child(h, id)          # bool
supervisor_native.terminate_child(h, id)        # bool
```

`stop` menunggu maksimal `timeout_ms` (default `-1` = tanpa batas). `start` langsung
mengembalikan handle; `run` memblokir coroutine pemanggil sampai supervisor berhenti dan
melempar error bila supervisor gagal.

`which_children()` menghasilkan satu dictionary per spec:

```cplus
[{"id": "worker", "type": "worker", "pid": 12, "alive": true,
  "restarts": 0, "error": nil}]
```

`pid` adalah id coroutine runtime dan bernilai `nil` saat child tidak berjalan. `error` berisi
baris pertama error terakhir child, atau `nil`.

`count_children()` menghasilkan
`{"specs": n, "active": n, "workers": n, "supervisors": n}`.

## Child spec

| Key | Keterangan |
|---|---|
| `id` | string atau number unik; wajib |
| `start` | fungsi biasa (bukan `async fn`); wajib |
| `args` | array argumen opsional; disalin dalam setiap start |
| `restart` | `"permanent"` (default), `"transient"`, atau `"temporary"` |
| `shutdown` | milidetik tunggu saat stop (default `5000`) atau `"brutal_kill"` |
| `type` | `"worker"` (default) atau `"supervisor"` |

Arti `restart`:

- `permanent` — selalu di-restart, baik keluar normal maupun error.
- `transient` — hanya di-restart bila child gagal (error tak tertangkap).
- `temporary` — tidak pernah di-restart.

Fungsi `start` dipanggil ulang dari awal pada setiap restart. Nilai `args` di-clone dalam, jadi
setiap start mendapat salinan sendiri; perubahan pada argumen tidak bocor ke start berikutnya.

## Opsi

| Key | Default | Keterangan |
|---|---|---|
| `strategy` | `"one_for_one"` | strategi restart |
| `max_restarts` | `3` | jumlah restart maksimum dalam jendela waktu |
| `max_seconds` | `5` | panjang jendela (number, boleh pecahan) |
| `tick_ms` | `50` | interval polling monitor |

`one_for_one` me-restart hanya child yang gagal. `one_for_all` menghentikan lalu memulai ulang
semua child. `rest_for_one` me-restart child yang gagal beserta semua child yang dideklarasikan
sesudahnya; child sebelumnya dibiarkan.

Bila jumlah restart melebihi `max_restarts` di dalam `max_seconds`:

1. supervisor menghentikan seluruh child,
2. `status` menjadi `"failed"` dan `reason` menyimpan penyebabnya,
3. `wait`/`run` melempar error yang bisa ditangkap `try/catch`.

```cplus
let sup = supervisor.start(specs, {
  "strategy": "rest_for_one",
  "max_restarts": 5,
  "max_seconds": 10
})

try {
  sup.wait()
} catch e {
  print("supervisor gagal:", sup.reason())
}
```

Kegagalan juga bisa diperiksa tanpa melempar error lewat `status()`/`reason()`.

## API wrapper `supervisor`

Wrapper mengembalikan dictionary berisi fungsi yang menutup handle native:

| Fungsi | Keterangan |
|---|---|
| `supervisor.start(specs[, opts])` | handle supervisor |
| `supervisor.run(specs[, opts])` | blocking; raise bila gagal |
| `supervisor.child(id, start[, opts])` | membuat child spec |
| `sup.stop([timeout_ms])` | `bool` |
| `sup.wait()` | blocking; raise bila gagal |
| `sup.status()`, `sup.reason()` | status dan alasan gagal |
| `sup.which_children()`, `sup.count_children()` | state child |
| `sup.restart_child(id)`, `sup.terminate_child(id)` | kontrol manual |

`supervisor.child` menyalin dictionary `opts`, lalu menambahkan `id` dan `start`, sehingga
dictionary pemanggil tidak berubah:

```cplus
let spec = supervisor.child("db", buka_db, {
  "restart": "transient",
  "shutdown": 2000
})
```

## Penghentian dan pembatalan

`stop`, `terminate_child`, dan `exit` program memakai pembatalan **kooperatif**:

- Child keluar di checkpoint evaluator, `yield`, park, atau akhir operasi blocking berikutnya.
- Child yang sedang menjalankan panggilan C panjang (misalnya HTTP) baru berhenti setelah
  panggilan itu kembali.
- Bila child melewati batas `shutdown`, ia dijadikan daemon dan supervisor lanjut tanpa
  menunggunya.
- `"brutal_kill"` langsung menandai child sebagai daemon tanpa menunggu.

`exit(n)` di dalam child mengakhiri **seluruh proses**, sama seperti pada thread biasa. Untuk
kegagalan yang harus ditangani supervisor, gunakan `error(pesan)`; error itu tertangkap oleh
kebijakan restart dan tidak mencetak stack trace ke stderr.

```cplus
fn worker() {
  if tidak_siap() {
    error("resource belum siap")   # memicu restart sesuai policy
  }
}
```

## Supervisor bersarang

Child bertipe `"supervisor"` biasanya menjalankan supervisor lain lalu menunggu:

```cplus
fn group() {
  let inner = supervisor.start([
    supervisor.child("leaf", leaf)
  ])
  inner.wait()
}

let outer = supervisor.start([
  supervisor.child("group", group, {"type": "supervisor"})
])
```

Karena `inner.wait()` memblokir coroutine `group`, kegagalan supervisor dalam akan merambat
sebagai kegagalan child di supervisor luar, yang lalu menerapkan strateginya sendiri.

## Batasan

- Pembatalan tidak preemptif; tidak ada kill paksa, link, monitor, atau mailbox.
- Restart tidak mengembalikan efek samping atau global modul.
- Panggilan native yang memblokir menunda pembatalan sampai kembali.
- State supervisor hanya hidup di proses; tidak ada persistensi.
- Paket external saat ini hanya menyalin satu file `.cp`, jadi wrapper harus mandiri.

## Lihat juga

- [Cheat sheet](cheatsheet.md#supervisor) — ringkasan API.
- [Panduan `threading`](threading.md) — model coroutine, run token, dan pembatalan.
- [`cplus-registry/packages/supervisor`](https://github.com/RydzzKen/cplus-registry/tree/master/packages/supervisor)
  — wrapper, tes, dan README paket.
