# Contoh modul http (butuh internet dan C+ yang dibangun dengan libcurl)
import "http"

let res = http.get("https://api.github.com")
print(res.status_code)    # 200
print(res.ok)             # true kalau status 200-299
print(res.text)           # isi respons sebagai string

let hasil = http.post("https://example.com/api", "nama=budi&umur=20")
print(hasil.status_code)

# gagal terhubung (DNS, timeout, ...) menimbulkan error; tangkap dengan try/catch
try {
  let x = http.get("https://tidak-ada.invalid")
  print(x.text)
} catch e {
  print("request gagal: ${e}")
}
