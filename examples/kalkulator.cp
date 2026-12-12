# Kalkulator C+ (interaktif)
# Angka berupa integer 64-bit, jadi pembagian membulatkan ke bawah.
# Ketik "h" saat diminta angka untuk memakai hasil terakhir.
#
# Mode interaktif : ./cplus kalkulator.cp
# Mode baris perintah (langsung hitung lalu keluar):
#   ./cplus kalkulator.cp 12 + 30
#   ./cplus kalkulator.cp 6 x 7        (pakai x, atau '*' dengan tanda kutip)
#   ./cplus kalkulator.cp 2 ^ 10
#   ./cplus kalkulator.cp sqrt 50
#   ./cplus kalkulator.cp --help
import "math"

let terakhir = nil
let jumlah_hitung = 0

# minta satu angka sampai valid; nil kalau input habis (Ctrl+D)
fn baca_angka(prompt) {
  while true {
    let teks = input(prompt)
    if teks == nil { return nil }
    if teks == "h" and terakhir != nil { return terakhir }
    let n = int(teks)
    if n != nil { return n }
    print("  Bukan angka, coba lagi.")
  }
}

# simpan dan tampilkan hasil
fn tampilkan(deskripsi, hasil) {
  terakhir = hasil
  jumlah_hitung = jumlah_hitung + 1
  print("  ${deskripsi} = ${hasil}")
}

# pangkat dengan pengecekan overflow 64-bit; nil kalau kebesaran
fn pangkat_aman(basis, eksp) {
  let hasil = 1
  let batas = 9223372036854775807
  for i in range(eksp) {
    if basis != 0 and math.abs(hasil) > batas / math.abs(basis) { return nil }
    hasil = hasil * basis
  }
  return hasil
}

fn menu() {
  print("")
  print("=== Kalkulator C+ ===")
  print(" 1. Tambah       6. Pangkat")
  print(" 2. Kurang       7. Akar kuadrat")
  print(" 3. Kali         8. Faktorial")
  print(" 4. Bagi         9. FPB dan KPK")
  print(" 5. Modulo      10. Tabel perkalian")
  print(" 0. Keluar")
}

fn operasi_dua(pilihan) {
  let a = baca_angka("  Angka pertama: ")
  if a == nil { return }
  let b = baca_angka("  Angka kedua  : ")
  if b == nil { return }

  if pilihan == "1" {
    tampilkan("${a} + ${b}", a + b)
  } else if pilihan == "2" {
    tampilkan("${a} - ${b}", a - b)
  } else if pilihan == "3" {
    tampilkan("${a} * ${b}", a * b)
  } else if pilihan == "4" {
    if b == 0 { print("  Error: tidak bisa dibagi nol.") } else {
      tampilkan("${a} / ${b}", a / b)
    }
  } else if pilihan == "5" {
    if b == 0 { print("  Error: modulo nol.") } else {
      tampilkan("${a} % ${b}", a % b)
    }
  } else if pilihan == "6" {
    if b < 0 { print("  Error: pangkat harus >= 0.") } else {
      let p = pangkat_aman(a, b)
      if p == nil { print("  Error: hasil terlalu besar (maks 64-bit).") } else {
        tampilkan("${a} ^ ${b}", p)
      }
    }
  } else if pilihan == "9" {
    tampilkan("FPB(${a}, ${b})", math.gcd(a, b))
    print("  KPK(${a}, ${b}) = ${math.lcm(a, b)}")
  }
}

fn operasi_satu(pilihan) {
  let a = baca_angka("  Angka: ")
  if a == nil { return }

  if pilihan == "7" {
    if a < 0 { print("  Error: akar bilangan negatif.") } else {
      tampilkan("akar(${a}) dibulatkan ke bawah", math.sqrt(a))
    }
  } else if pilihan == "8" {
    if a < 0 or a > 20 { print("  Error: faktorial hanya untuk 0 sampai 20 (batas 64-bit).") } else {
      tampilkan("${a}!", math.factorial(a))
    }
  } else if pilihan == "10" {
    for i in range(1, 11) {
      print("  ${a} x ${i} = ${a * i}")
    }
  }
}

fn bantuan() {
  print("Usage:")
  print("  kalkulator.cp                 mode interaktif")
  print("  kalkulator.cp A OP B          OP: + - x * / % ^ gcd lcm")
  print("  kalkulator.cp sqrt N          akar kuadrat (dibulatkan ke bawah)")
  print("  kalkulator.cp fact N          faktorial (0 sampai 20)")
  print("catatan: di shell, tulis * sebagai '*' (pakai kutip) atau pakai x")
}

fn mode_cli() {
  if argc() == 1 and (arg(0) == "-h" or arg(0) == "--help") {
    bantuan()
    return
  }

  # satu angka: sqrt N / fact N
  if argc() == 2 {
    let op = arg(0)
    let n = int(arg(1))
    if n == nil { print("Error: '${arg(1)}' bukan angka.") return }
    if op == "sqrt" {
      if n < 0 { print("Error: akar bilangan negatif.") return }
      print("akar(${n}) = ${math.sqrt(n)}")
    } else if op == "fact" {
      if n < 0 or n > 20 { print("Error: faktorial hanya untuk 0 sampai 20.") return }
      print("${n}! = ${math.factorial(n)}")
    } else {
      print("Error: operasi '${op}' tidak dikenal.")
      bantuan()
    }
    return
  }

  # dua angka: A OP B
  if argc() != 3 {
    bantuan()
    return
  }
  let a = int(arg(0))
  let op = arg(1)
  let b = int(arg(2))
  if a == nil or b == nil {
    print("Error: argumen pertama dan ketiga harus angka.")
    return
  }

  if op == "+" {
    print("${a} + ${b} = ${a + b}")
  } else if op == "-" {
    print("${a} - ${b} = ${a - b}")
  } else if op == "x" or op == "*" {
    print("${a} * ${b} = ${a * b}")
  } else if op == "/" {
    if b == 0 { print("Error: tidak bisa dibagi nol.") return }
    print("${a} / ${b} = ${a / b}")
  } else if op == "%" {
    if b == 0 { print("Error: modulo nol.") return }
    print("${a} % ${b} = ${a % b}")
  } else if op == "^" {
    if b < 0 { print("Error: pangkat harus >= 0.") return }
    let p = pangkat_aman(a, b)
    if p == nil { print("Error: hasil terlalu besar (maks 64-bit).") return }
    print("${a} ^ ${b} = ${p}")
  } else if op == "gcd" {
    print("FPB(${a}, ${b}) = ${math.gcd(a, b)}")
  } else if op == "lcm" {
    print("KPK(${a}, ${b}) = ${math.lcm(a, b)}")
  } else {
    print("Error: operasi '${op}' tidak dikenal.")
    bantuan()
  }
}

fn interaktif() {
  let jalan = true
  while jalan {
    menu()
    if terakhir != nil { print("(hasil terakhir: ${terakhir}, ketik h untuk memakainya)") }
    let pilihan = input("Pilih: ")

    if pilihan == nil or pilihan == "0" {
      jalan = false
    } else if pilihan == "7" or pilihan == "8" or pilihan == "10" {
      operasi_satu(pilihan)
    } else if pilihan == "1" or pilihan == "2" or pilihan == "3" or pilihan == "4" or pilihan == "5" or pilihan == "6" or pilihan == "9" {
      operasi_dua(pilihan)
    } else {
      print("Pilihan tidak dikenal.")
    }
  }
  print("")
  print("Selesai. Total perhitungan: ${jumlah_hitung}")
}

if argc() > 0 {
  mode_cli()
} else {
  interaktif()
}
