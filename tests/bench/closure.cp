fn make_counter(start) {
  let n = start
  return fn() {
    n = n + 1
    return n
  }
}

let c = make_counter(0)
let i = 0
let last = 0
while i < 150000 {
  last = c()
  i = i + 1
}
print(last)
