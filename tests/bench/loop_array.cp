let arr = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15]
let total = 0
let k = 0
while k < 4000 {
  for x in arr {
    total = total + x
  }
  k = k + 1
}
print(total)
