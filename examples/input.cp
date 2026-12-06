# input pengguna
let nama = input("Nama kamu: ")
print("Halo, ${nama}!")

let umur = int(input("Umur: "))
if umur == nil {
  print("itu bukan angka")
} else {
  print("tahun depan kamu ${umur + 1} tahun")
}
