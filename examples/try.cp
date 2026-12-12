# Contoh try / catch
fn bagi(a, b) {
  return a / b
}

try {
  print(bagi(10, 2))
  print(bagi(1, 0))        # error: tidak jalan sampai sini
  print("tidak tercetak")
} catch e {
  print("tertangkap: ${e}")
}

# try boleh di dalam fungsi dan loop; return/break/continue tetap bekerja
fn aman(a, b) {
  try {
    return bagi(a, b)
  } catch e {
    return nil
  }
}
print(aman(8, 2))
print(aman(8, 0))

for i in range(3) {
  try {
    print(10 / (i - 1))
  } catch e {
    print("i = ${i}: ${e}")
  }
}

# finally selalu jalan: saat sukses, saat error tertangkap, dan saat cleanup
try {
  print("mulai")
} finally {
  print("selesai")
}

try {
  print(1 / 0)
} catch e {
  print("tetap tertangkap")
} finally {
  print("cleanup")
}
