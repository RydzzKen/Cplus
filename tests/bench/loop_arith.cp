let i = 0
let sum = 0
while i < 400000 {
  sum = sum + (i % 7)
  i = i + 1
}
print(sum)
