let s = "abcdefghijklmnopqrstuvwxyz0123456789"
let total = 0
let k = 0
while k < 5000 {
  for ch in s {
    total = total + 1
  }
  k = k + 1
}
print(total)
