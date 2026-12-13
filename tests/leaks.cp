# tests/leaks.cp — beban ownership untuk `make leaks` (batch B3).
# Fokus pada jalur yang dulu bocor: member access berantai di dalam loop,
# closure yang menangkap scope loop, dan churn array/dict/string.
# Keluarannya harus deterministik; lihat tests/lsan.supp untuk AST.
import "supervisor_native"
import "threading"

fn build(n) {
  let out = []
  let j = 0
  while j < n {
    push(out, {"i": j, "s": "v" + str(j), "pair": [j, j * 2]})
    j = j + 1
  }
  return out
}

fn make_counter() {
  let n = 0
  return fn() {
    n = n + 1
    return n
  }
}

let total = 0
let round = 0
while round < 500 {
  let data = build(20)
  let c = make_counter()

  let i = 0
  while i < 10 {
    total = total + c()
    i = i + 1
  }

  # Member access pada hasil index: `data[j]["pair"][1]` dulu menahan satu
  # referensi dict per evaluasi sehingga collection tidak pernah dibebaskan.
  let j = 0
  while j < 20 {
    total = total + data[j]["i"] + data[j]["pair"][1]
    j = j + 1
  }

  round = round + 1
}

print("leaks", total)

# Churn supervisor: setiap restart membuat coroutine baru. Tanpa cp_co_forget,
# struct CpCo lama tetap tertaut sampai proses selesai.
let flaky = {"n": 0}
fn worker() {
  flaky["n"] = flaky["n"] + 1
  if flaky["n"] < 60 { error("restart") }
  threading.sleep(10)
}
let sup = supervisor_native.start([
  {"id": "flaky", "start": worker}
], {"max_restarts": 1000, "max_seconds": 10, "tick_ms": 1})
threading.sleep(400)
supervisor_native.stop(sup, 2000)

# Child selesai normal dan temporary tidak boleh direstart atau bocor.
let quick = {"n": 0}
fn once() { quick["n"] = quick["n"] + 1 }
let sup2 = supervisor_native.start([
  {"id": "once", "start": once, "restart": "temporary"}
], {"tick_ms": 1})
threading.sleep(100)
supervisor_native.stop(sup2, 2000)
print("supervisor", flaky["n"] >= 60, quick["n"])
