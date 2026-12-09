# tests/stress.cp — beban alokasi untuk build sanitizer (batch B1).
# Dijalankan oleh tests/run.sh; keluarannya harus deterministik.
# Fokus: refcount collection, dict, closure yang menangkap scope, string
# biner dengan NUL (lewat crypto, karena literal string menolak NUL), dan
# pemanggilan fungsi berulang.
import "crypto"

fn build(n) {
  let out = []
  let j = 0
  while j < n {
    push(out, {"i": j, "s": "v" + str(j), "pair": [j, j * 2]})
    j = j + 1
  }
  return out
}

fn counter() {
  let n = 0
  return fn() {
    n = n + 1
    return n
  }
}

fn fib(n) {
  if n < 2 { return n }
  return fib(n - 1) + fib(n - 2)
}

let checksum = 0
let round = 0
while round < 300 {
  let data = build(50)
  let c = counter()
  let k = 0
  while k < 10 {
    checksum = checksum + c()
    k = k + 1
  }
  let text = ""
  let m = 0
  while m < 50 {
    text = text + data[m].s
    checksum = checksum + len(data[m].pair)
    m = m + 1
  }
  let bin = crypto.hex_decode("000102") + text
  if len(bin) != len(text) + 3 {
    print("binary length broken")
  }
  round = round + 1
}

print("ok", checksum, fib(15))
