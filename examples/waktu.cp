# Contoh modul time dan datetime
import "time"
import "datetime"

print("sekarang : ${datetime.now()}")
print("tanggal  : ${datetime.date()}")
print("jam      : ${datetime.time()}")

let t = datetime.make(2026, 12, 6, 14, 30, 5)
let tgl = datetime.format(t, "%d/%m/%Y")
print("format   : ${tgl}")
let hari = datetime.weekday(t)       # 1 = Senin ... 7 = Minggu
print("hari ke-${hari} dalam pekan")

# selisih dua tanggal, dalam hari
let a = datetime.parse("2026-12-06")
let b = datetime.parse("2027-01-01")
print("tinggal ${(b - a) / 86400} hari")

# ukur waktu
let mulai = time.clock()
time.sleep_ms(200)
print("lama: ${time.clock() - mulai} ms")
