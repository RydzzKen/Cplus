# while loop + variabel di dalam string
let i = 1
let total = 0
let nama = "C+"

while i <= 5 {
  total = total + i
  print("i = ${i}, total = ${total}")
  i = i + 1
}

print("${nama} selesai, total akhir: ${total}")
print("ekspresi juga bisa: ${total * 2 + 1}, kurung biasa: {ok}, dolar: $$5")
