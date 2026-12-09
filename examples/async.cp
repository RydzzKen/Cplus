# Coroutine: async fn menghasilkan task; await mengambil hasilnya.
async fn kali_dua(n) {
  return n * 2
}

let pertama = kali_dua(21)
let kedua = spawn(fn(n) {
  return n + 1
}, 41)

print(type(pertama))              # task
print(await pertama, await kedua) # 42 42
print(await pertama)              # task dapat di-await berulang

# Fungsi async anonim juga didukung.
let kali_tiga = async fn(n) {
  return n * 3
}
print(await kali_tiga(14))        # 42
