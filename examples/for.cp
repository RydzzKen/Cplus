# for loop dengan range
for i in range(5) {
  print("i = ${i}")
}

# range(start, stop): stop tidak ikut
let total = 0
for n in range(1, 11) {
  total = total + n
}
print("jumlah 1..10 = ${total}")

# range(start, stop, step), step boleh negatif
for k in range(10, 0, -3) {
  print("turun: ${k}")
}

# break dan continue
for i in range(20) {
  if i % 2 == 0 { continue }
  if i > 9 { break }
  print("ganjil: ${i}")
}

# return dari dalam for, dan for bersarang
fn cari_pasangan(target) {
  for a in range(1, 10) {
    for b in range(a, 10) {
      if a * b == target { return a * 100 + b }
    }
  }
  return -1
}
print("pasangan 42: ${cari_pasangan(42)}")

# tiap iterasi punya scope sendiri, jadi closure aman
fn buat(n) {
  return fn() { return n * 10 }
}
let hasil = 0
for i in range(3) {
  let f = buat(i)
  hasil = hasil + f()
}
print("hasil closure: ${hasil}")
