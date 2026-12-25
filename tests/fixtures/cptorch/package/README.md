# cptorch

Paket external C+ untuk tensor dan inference dengan arsitektur hybrid:

- **Facade C+** (`__init__.cp`) menyediakan API functional dan handle opaque.
- **Worker Python** (`worker.py`) menjalankan operasi backend di proses terpisah
  lewat TCP loopback dan framing biner.
- **Core C+** hanya memakai primitif generik (modul `process`, `net`, `json`,
  `binary`, `time`); build interpreter tidak membutuhkan Python atau PyTorch.

Versi paket: `0.1.0`. Membutuhkan C+ `>=2.1.0` (primitif proses persisten).

## Instalasi

```sh
cplus install cptorch
```

Paket dipasang sebagai folder `~/.local/share/cplus/modules/cptorch/` berisi
`__init__.cp`, `worker.py`, dan `README.md`. Worker dijalankan secara lazy pada operasi
pertama memakai `python3` (fallback `python`) dan `worker.py` di folder paket.

Kebutuhan runtime:

- Python 3 untuk worker.
- PyTorch untuk operasi tensor/model nyata.
- Tanpa PyTorch, `version()`/`doctor()` tetap berjalan; `doctor()`
  melaporkan `available: false` dengan pesan jelas, dan operasi tensor/model
  menghasilkan error `BackendUnavailable`.

Tidak ada dependensi build tambahan untuk interpreter `cplus`.

## Contoh

```cplus
import "cptorch"

let x = cptorch.tensor([[1.0, 2.0], [3.0, 4.0]], {"dtype": "float32"})
let w = cptorch.tensor([[0.5], [0.5]])
let y = cptorch.matmul(x, w)

print(cptorch.shape(y))
print(cptorch.tolist(y))
cptorch.close(x)
cptorch.close(w)
cptorch.close(y)

let info = cptorch.doctor()
print(info["available"], info["message"])
cptorch.shutdown()
```

## API

Semua fungsi publik berada di modul `cptorch` dan bekerja sama di jalur AST
(`--ast`) maupun VM.

| Fungsi | Keterangan |
|---|---|
| `version()` | versi API paket (`"0.1.0"`) |
| `start([opts])` | mulai worker secara eksplisit; mengembalikan `true` |
| `shutdown()` | kirim `shutdown`, tunggu worker keluar, bersihkan proses |
| `doctor([opts])` | status backend: `backend`, `python`, `torch`, `cuda`, `available`, `message`, `error` |
| `tensor(data[, opts])` | buat tensor dari array/scalar; `opts`: `dtype`, `device` |
| `zeros(shape[, opts])` / `ones(shape[, opts])` | buat tensor berisi nol/satu |
| `shape(t)` / `dtype(t)` / `device(t)` | metadata tensor atau handle model |
| `tolist(t)` | konversi tensor ke nested array/scalar C+ |
| `add(a, b)` / `sub(a, b)` / `mul(a, b)` | operasi elementwise dengan shape dan dtype sama |
| `matmul(a, b)` | perkalian matriks 2D |
| `relu(t)` | aktivasi ReLU untuk tensor float |
| `softmax(t[, dim])` | softmax numerik stabil; `dim` boleh angka atau `{"dim": N}` |
| `reshape(t, shape)` | ubah bentuk; satu dimensi boleh `-1` |
| `load_model(path[, opts])` | muat model aman (`torchscript` atau `onnx` via `onnxruntime`) |
| `forward(model, input)` | jalankan model, hasil berupa handle tensor |
| `close(handle)` | lepaskan handle tensor (`tensor_close`) atau model (`model_close`) |

Dtype MVP: `float32`, `float64`, `int64`, `bool`. Device default `cpu`.
Handle adalah dictionary opaque berisi `handle`, `dtype`, `shape`, `device`,
dan `kind` (`"tensor"` atau `"model"`).

Operasi stateful mengembalikan handle baru; operasi tidak mengubah tensor input
secara in-place. `close` mengikuti field `kind` pada handle.

## Opsi start/doctor

`start(opts)` dan `doctor(opts)` menerima dictionary opsional:

| Opsi | Default | Keterangan |
|---|---|---|
| `worker` | `worker.py` di folder paket | path script worker (berguna untuk mock/fault test) |
| `python` | `python3` lalu `python` | executable Python yang dipakai |
| `handshake_timeout_ms` | `5000` | batas menunggu port siap, connect, dan `ping` |
| `request_timeout_ms` | `30000` | batas total satu request |
| `shutdown_timeout_ms` | `2000` | batas menunggu worker menjawab `shutdown` dan keluar |

Semua timeout harus bilangan positif (ms). `doctor(opts)` saat start gagal
tidak melempar error; hasilnya berisi `backend: "unavailable"`,
`available: false`, dan `error` yang menjelaskan penyebabnya.

## Lifecycle dan error

- Worker dijalankan sekali per proses C+ dan dihentikan oleh `shutdown()` atau
  cleanup exit proses.
- Timeout, EOF, respons protocol invalid, atau worker crash menutup koneksi,
  menghentikan dan me-reap worker, lalu melempar error C+ yang dapat ditangkap
  `try`/`catch`.
- Error worker diteruskan sebagai error C+ dengan prefix `cptorch:` dan tipe:
  `InvalidArgument`, `ShapeMismatch`, `UnknownHandle`, `UnsupportedDtype`,
  `UnsupportedOp`, `ModelNotFound`, `UnsafeModelFormat`, `BackendUnavailable`,
  `InternalError`.
- Argumen invalid divalidasi di facade sebelum dikirim ke worker.
- Worker tidak mengirim stack trace Python; pesan error dibatasi dan tidak
  memuat rahasia.

## Protokol singkat

Transport TCP `127.0.0.1` ephemeral. Worker mengumumkan port di stdout sebelum
mengimpor backend:

```text
CPTORCH_READY port=<port>
```

Setiap pesan memakai framing:

```text
[4 byte uint32 big-endian: panjang header JSON]
[header JSON UTF-8]
[payload biner opsional]
```

Header request berisi `id` positif, `op`, `payload_len`, dan field operasi.
Response sukses berisi `id`, `ok: true`, `result`, `payload_len`; response
gagal berisi `id`, `ok: false`, dan `error: {"type", "message"}`. Payload
tensor dikirim row-major little-endian, bukan JSON/base64. Panjang header
maksimum 1 MiB.

Mock worker untuk pengujian tanpa PyTorch memakai penanda
`CPTORCH_MOCK_READY port=<port>`; facade menerima kedua penanda.

## Keamanan model

`load_model` tidak memakai `torch.load` pickle sebagai jalur default. Format
yang diterima adalah TorchScript (`.torchscript`, `.ts`, atau `format:
"torchscript"`) dan ONNX (`.onnx` bila `onnxruntime` tersedia). Format lain,
termasuk file pickle/weights-only, ditolak dengan `UnsafeModelFormat` atau
`BackendUnavailable` yang jelas.

## Pengujian

Pengujian core memakai worker mock/fault berbasis Python standard library:
tanpa GPU, tanpa PyTorch, dan tanpa akses internet. Skenario yang dicakup
meliputi tensor dasar di AST dan VM, propagasi error, startup gagal, timeout
request, worker crash, serta pembersihan proses tanpa zombie. Worker asli tanpa
PyTorch diuji untuk `doctor()` yang melaporkan backend tidak tersedia.
