# else if
fn nilai(n) {
  if n >= 90 {
    return "A"
  } else if n >= 80 {
    return "B"
  } else if n >= 70 {
    return "C"
  } else {
    return "D"
  }
}
print("95 -> ${nilai(95)}")
print("85 -> ${nilai(85)}")
print("72 -> ${nilai(72)}")
print("10 -> ${nilai(10)}")

let x = 5
if x > 10 {
  print("besar")
} else if x > 5 {
  print("sedang")
}
print("selesai")
