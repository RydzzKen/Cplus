import "json"

let i = 0
let total = 0
while i < 20000 {
  let s = json.quote("hello")
  total = total + len(s)
  i = i + 1
}
print(total)
