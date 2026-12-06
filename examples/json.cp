# Contoh modul json. Tanda kutip di dalam string ditulis \" (lihat README, "Escape string").
# Dengan http, JSON dari API bisa dipakai langsung:
#   let res = http.get("https://example.com/api")
#   print(json.get(res.text, "message"))
import "json"

let teks = "{\"message\": \"Hello, World!\", \"status\": 200, \"user\": {\"name\": \"Budi\"}, \"items\": [{\"title\": \"satu\"}, {\"title\": \"dua\"}], \"admin\": false}"

print(json.get(teks, "message"))           # string
print(json.get(teks, "status"))            # angka
print(json.get(teks, "admin"))             # boolean
print(json.get(teks, "user.name"))         # objek bersarang
print(json.get(teks, "items.0.title"))     # elemen array
print(json.get(teks, "items.5.title"))     # path tidak ada -> nil

# path bisa disusun dengan interpolasi
for i in range(2) {
  print("item ${i}:", json.get(teks, "items.${i}.title"))
}

# objek/array dikembalikan sebagai teks JSON, jadi bisa dipanggil lagi
let user = json.get(teks, "user")
print(user)
print(json.get(user, "name"))

# json.quote: teks bebas -> literal string JSON yang aman
print(json.quote("dia bilang \"halo\"\nbaris dua"))
