# fitur baru: %, and / or / not, substr(), modul text, math tambahan
# catatan: string di dalam ${...} boleh memakai kutip yang sama dengan kutip luar, mis. "${f("x")}"; literal dict di dalam ekspresi simpan dulu ke variabel
import "math"
import "text"

print("17 % 5 = ${17 % 5}")

let umur = 20
if umur >= 17 and umur < 60 {
  print("dewasa")
}
if not (umur > 30) or umur == 20 {
  print("not / or jalan")
}
let nama = nil
let anonim = "anonim"
print("default: ${nama or anonim}")

let kalimat = "halo dunia"
print("substr: ${substr(kalimat, 5, 5)}")

let kata = "katak"
print("reverse: ${text.reverse(kata)}")
print("palindrome katak: ${text.is_palindrome(kata)}")

let sama = "="
print("garis: ${text.repeat(sama, 10)}")

let tujuh = "7"
let nol = "0"
print("pad: ${text.pad_left(tujuh, 3, nol)}")

let teks = "belajar bahasa"
let cari = "bahasa"
print("contains: ${text.contains(teks, cari)}, index_of: ${text.index_of(teks, cari)}")

let pisang = "banana"
let a = "a"
print("count a di banana: ${text.count(pisang, a)}")

print("sqrt(50) = ${math.sqrt(50)}, lcm(4, 6) = ${math.lcm(4, 6)}, fib(10) = ${math.fib(10)}")
print("clamp(15, 0, 10) = ${math.clamp(15, 0, 10)}, sign(-9) = ${math.sign(-9)}")

let i = 2
let primes = ""
while i <= 30 {
  if math.is_prime(i) { primes = primes + i + " " }
  i = i + 1
}
print("prima <= 30: ${primes}")
