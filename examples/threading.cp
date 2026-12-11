import "threading"

print("cpu >= 1: ${threading.cpu_count() >= 1}")

let main_id = threading.thread_id()
async fn worker_id() { return threading.thread_id() }
let t = worker_id()
print("thread berbeda: ${main_id != await t}")

let done = false
async fn tandai() { done = true }
let job = tandai()
threading.yield()
print("yield menjalankan coroutine lain: ${done}")
await job

threading.sleep(1)
print("sleep selesai: true")

# Thread + Lock: dua thread menaikkan counter bersama di bawah lock yang sama.
# thread_new hanya menyiapkan handle; badan fungsi jalan di thread_start.
let lock = threading.lock_new()
let counter = {"n": 0}
async fn increaser() {
  for i in range(1000) {
    threading.lock_acquire(lock)
    counter["n"] = counter["n"] + 1
    threading.lock_release(lock)
  }
}
let ta = threading.thread_new(increaser, [], "penaik-a")
let tb = threading.thread_new(increaser, [], "penaik-b")
threading.thread_start(ta)
threading.thread_start(tb)
threading.thread_join(ta)
threading.thread_join(tb)
let total = counter["n"]
print("counter dengan lock: ${total}")

# Event: wait yang park dibangunkan oleh set dari thread lain.
let event = threading.event_new()
async fn penunggu() { return threading.event_wait(event) }
let tw = threading.thread_new(penunggu)
threading.thread_start(tw)
threading.yield()
threading.event_set(event)
print("event membangunkan: ${threading.thread_join(tw)}")

# Condition: konsumen menunggu sampai produsen mengisi kotak dan notify.
let clock = threading.lock_new()
let cond = threading.condition_new(clock)
let box = {"v": 0}
async fn konsumen() {
  threading.lock_acquire(clock)
  while box["v"] == 0 { threading.condition_wait(cond) }
  threading.lock_release(clock)
}
let tc = threading.thread_new(konsumen)
threading.thread_start(tc)
threading.yield()
threading.lock_acquire(clock)
box["v"] = 42
threading.condition_notify(cond)
threading.lock_release(clock)
threading.thread_join(tc)
let got = box["v"]
print("condition mengirim: ${got}")

# Barrier: tiga pihak bertemu; indeks kedatangan mereka berjumlah 0+1+2.
let barrier = threading.barrier_new(3)
let arrived = []
async fn pihak() { push(arrived, threading.barrier_wait(barrier)) }
let b1 = threading.thread_new(pihak)
let b2 = threading.thread_new(pihak)
threading.thread_start(b1)
threading.thread_start(b2)
push(arrived, threading.barrier_wait(barrier))
threading.thread_join(b1)
threading.thread_join(b2)
let idx_sum = 0
for idx in arrived { idx_sum = idx_sum + idx }
print("barrier semua lolos: ${idx_sum}")
