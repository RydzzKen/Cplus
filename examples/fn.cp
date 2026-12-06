# fn, return, rekursi, closure
fn tambah(a, b) {
  return a + b
}
print("2 + 3 = ${tambah(2, 3)}")

fn fib(n) {
  if n < 2 { return n }
  return fib(n - 1) + fib(n - 2)
}
print("fib(15) = ${fib(15)}")

# closure: fungsi mengingat variabel di tempat dia dibuat
fn buat_counter() {
  let n = 0
  return fn() {
    n = n + 1
    return n
  }
}
let c = buat_counter()
c()
c()
print("counter = ${c()}")

# return dari dalam while
fn cari_pertama_kelipatan(k, batas) {
  let i = 1
  while i <= batas {
    if i * k > 50 { return i * k }
    i = i + 1
  }
  return -1
}
print("kelipatan 7 pertama di atas 50: ${cari_pertama_kelipatan(7, 100)}")
