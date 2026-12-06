# math: library standar C+ (ditulis dalam C+ sendiri)

fn abs(x) {
  if x < 0 { return -x }
  return x
}

fn max(a, b) {
  if a > b { return a }
  return b
}

fn min(a, b) {
  if a < b { return a }
  return b
}

fn pow(base, exp) {
  let hasil = 1
  let i = 0
  while i < exp {
    hasil = hasil * base
    i = i + 1
  }
  return hasil
}

fn factorial(n) {
  if n <= 1 { return 1 }
  return n * factorial(n - 1)
}

fn gcd(a, b) {
  while b != 0 {
    let sisa = a - (a / b) * b
    a = b
    b = sisa
  }
  return a
}

fn sign(x) {
  if x > 0 { return 1 }
  if x < 0 { return -1 }
  return 0
}

fn clamp(x, lo, hi) {
  if x < lo { return lo }
  if x > hi { return hi }
  return x
}

fn is_even(n) {
  return n % 2 == 0
}

fn is_odd(n) {
  return n % 2 != 0
}

fn lcm(a, b) {
  if a == 0 or b == 0 { return 0 }
  return abs(a / gcd(a, b) * b)
}

# akar kuadrat bulat (dibulatkan ke bawah)
fn sqrt(n) {
  if n < 0 { return nil }
  let r = 0
  while (r + 1) * (r + 1) <= n {
    r = r + 1
  }
  return r
}

fn is_prime(n) {
  if n < 2 { return false }
  let i = 2
  while i * i <= n {
    if n % i == 0 { return false }
    i = i + 1
  }
  return true
}

fn fib(n) {
  let a = 0
  let b = 1
  let i = 0
  while i < n {
    let t = a + b
    a = b
    b = t
    i = i + 1
  }
  return a
}
