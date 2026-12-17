import "multiprocessing"

# Process + Queue: child mengalikan nilai yang dikirim parent.
fn dua_kali(qin, qout) { qout.put(qin.get(1000) * 2) }
let qin = multiprocessing.Queue()
let qout = multiprocessing.Queue()
let p = multiprocessing.Process(dua_kali, [qin, qout], "pengali")
p.start()
qin.put(21)
print("Process+Queue:", qout.get(2000), p.name)
let selesai = p.join(5000)
print("join:", selesai, p.exitcode)
p.close()
qin.close()
qout.close()

# Manager: Namespace dan dict dibagi lewat proses server.
with multiprocessing.Manager() as m {
  let ns = m.Namespace()
  ns.x = 7
  let d = m.dict()
  d["k"] = "nilai"
  print("Manager:", ns.x, d["k"], len(d))
}

# shared_memory: blok byte MAP_SHARED, ditutup oleh with.
with multiprocessing.shared_memory(16) as shm {
  shm.write(0, "halo")
  print("shared_memory:", shm.size, shm.read(0, 4))
}

# Array + lock: dua proses menaikkan elemen yang sama.
let a = multiprocessing.Array("i", 4)
fn naikkan(arr) {
  let lk = arr.get_lock()
  let i = 0
  while i < 50 {
    lk.acquire()
    arr[0] = arr[0] + 1
    lk.release()
    i = i + 1
  }
  lk.close()
}
let p1 = multiprocessing.Process(naikkan, [a])
let p2 = multiprocessing.Process(naikkan, [a])
p1.start()
p2.start()
p1.join(5000)
p2.join(5000)
print("Array:", a[0])
p1.close()
p2.close()
a.close()

# Value: akses lewat i[0] atau .value.
let v = multiprocessing.Value("d", 1.5)
v.value = 2.5
print("Value:", v.value)
v.close()
