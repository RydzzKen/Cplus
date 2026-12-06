# while true + break/continue
let i = 0
while true {
  i = i + 1
  if i == 3 { continue }
  if i > 5 { break }
  print("i = ${i}")
}
print("keluar di i = ${i}")
