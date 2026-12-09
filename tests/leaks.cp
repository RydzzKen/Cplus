# tests/leaks.cp — beban ownership untuk `make leaks` (batch B3).
# Fokus pada jalur yang dulu bocor: member access berantai di dalam loop,
# closure yang menangkap scope loop, dan churn array/dict/string.
# Keluarannya harus deterministik; lihat tests/lsan.supp untuk AST.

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
