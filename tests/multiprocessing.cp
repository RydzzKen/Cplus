# Skrip kebocoran untuk `make leaks` (Fase 2: Process + Queue).
# Semua handle native Process/Queue dan siklus refcount facade ditutup
# eksplisit di akhir supaya LeakSanitizer memeriksa parent tanpa sisa.
import "multiprocessing"
import "multiprocessing_native"
import "text"

let q = multiprocessing.Queue()
if q.empty() == false { error("queue awal harus kosong") }
q.put({"a": 1, "b": [true, nil, "x"]})
let v = q.get(1000)
if v["a"] != 1 or v["b"][2] != "x" { error("roundtrip queue salah") }
if q.qsize() != 0 { error("qsize harus nol setelah get") }
q.close()

let qe = multiprocessing.Queue()
let empty_caught = false
try { qe.get(1) } catch e { empty_caught = text.contains(e, "Empty") }
if not empty_caught { error("Empty tidak tertangkap") }
qe.close()

let qf = multiprocessing.Queue(1)
qf.put("a")
let full_caught = false
try { qf.put("b", 1) } catch e { full_caught = text.contains(e, "Full") }
if not full_caught { error("Full tidak tertangkap") }
if qf.get(1000) != "a" { error("isi queue penuh salah") }
qf.close()

let qm = multiprocessing.Queue()
let marshal_caught = false
try { qm.put(fn() {}) } catch e { marshal_caught = text.contains(e, "cannot marshal") }
if not marshal_caught { error("nilai tak termarshal tidak ditolak") }
qm.close()

let h = multiprocessing_native.queue_new()
multiprocessing_native.queue_put(h, "akhir", 1000)
if multiprocessing_native.queue_get(h, 1000) != "akhir" { error("native queue salah") }
multiprocessing_native.queue_close(h)
let eof_caught = false
try { multiprocessing_native.queue_get(h, 100) } catch e { eof_caught = text.contains(e, "EOF") }
if not eof_caught { error("EOF tidak tertangkap") }

fn echo(qin, qout) {
  let i = 0
  while i < 100 {
    let n = qin.get()
    qout.put(n + 1)
    i = i + 1
  }
  qin.close()
  qout.close()
}

let qin = multiprocessing.Queue()
let qout = multiprocessing.Queue()
let p = multiprocessing.Process(echo, [qin, qout])
p.start()
let ok = true
let i = 0
while i < 100 {
  qin.put(i)
  if qout.get(5000) != i + 1 { ok = false }
  i = i + 1
}
if p.join(5000) == false or p.exitcode != 0 { ok = false }
if multiprocessing.cpu_count() < 1 { ok = false }
if not ok { error("proses queue gagal") }
p.close()
qin.close()
qout.close()

# Fase 3a: Pipe + Pool + current_process/active_children harus bersih.
let pair = multiprocessing.pipe()
let ca = pair[0]
let cb = pair[1]
ca.send({"x": 7})
if cb.poll(1000) == false or cb.recv(1000)["x"] != 7 { error("pipe roundtrip salah") }
cb.send([1, 2])
if ca.recv(1000)[1] != 2 { error("pipe arah balik salah") }
ca.close()
cb.close()

let pool = multiprocessing.Pool(2)
let mapped = pool.map(fn(x) { return x * 3 }, [1, 2, 3, 4])
if mapped[0] != 3 or mapped[3] != 12 { error("pool map salah") }
let starred = pool.starmap(fn(a, b) { return a + b }, [[1, 2], [3, 4]])
if starred[1] != 7 { error("pool starmap salah") }
if pool.apply(fn(a, b) { return a - b }, [9, 4]) != 5 { error("pool apply salah") }
pool.close()
pool.join()

let cur = multiprocessing.current_process()
if cur.pid < 1 { error("current_process pid salah") }
if len(multiprocessing.active_children()) != 0 { error("active_children harus kosong") }
cur.close()

# Fase 3b: sync lintas proses + start_method/get_context harus bersih.
let lock = multiprocessing.Lock()
if lock.acquire(1000) == false or lock.locked() == false { error("lock acquire salah") }
lock.release()
if lock.locked() != false { error("lock release salah") }
lock.close()

let ev = multiprocessing.Event()
if ev.is_set() != false { error("event awal harus false") }
ev.set()
if ev.wait(1000) != true or ev.is_set() != true { error("event set salah") }
ev.clear()
if ev.is_set() != false { error("event clear salah") }
ev.close()

let sem = multiprocessing.Semaphore(2)
if sem.acquire(0) == false or sem.acquire(0) == false { error("sem acquire salah") }
if sem.acquire(0) != false { error("sem harus habis") }
sem.release()
sem.release()
sem.close()

let bar = multiprocessing.Barrier(1)
if bar.wait(1000) != 0 { error("barrier parties 1 salah") }
bar.close()

let sm = multiprocessing.start_method()
let ctx = multiprocessing.get_context("fork")
if sm != "fork" or ctx["method"] != "fork" { error("start method salah") }
let cl = ctx.Lock()
if cl.acquire(0) == false { error("context lock salah") }
cl.release()
cl.close()

if multiprocessing_native.get_context() != "fork" { error("native get_context salah") }

# Fase 4: kwargs + member assignment harus bersih (termasuk hook __setattr__).
fn _mp_kw_worker(q, nilai) { q.put(nilai + 1) }
let qkw = multiprocessing.Queue()
let pkw = multiprocessing.Process(target=_mp_kw_worker, args=[qkw, 41], name="kw")
pkw.daemon = false
if pkw.daemon != false { error("daemon assignment salah") }
pkw.start()
if qkw.get(2000) != 42 { error("kwargs process salah") }
if pkw.join(2000) == false or pkw.exitcode != 0 { error("join kwargs salah") }
pkw.close()
qkw.close()

let ns_kw = {"x": 1}
ns_kw.x = 2
ns_kw.y = 3
if ns_kw.x != 2 or ns_kw.y != 3 { error("member assignment dict salah") }

# Fase 5: statement with + Pool context protocol harus bersih.
let _mp_with_log = []
fn _mp_with_cm(name) {
  return {
    "__enter__": fn() { push(_mp_with_log, name); return name },
    "__exit__": fn(err) {
      if err == nil { push(_mp_with_log, "exit " + name) }
      else { push(_mp_with_log, "err " + name) }
      return nil
    }
  }
}
with _mp_with_cm("a") as _a, _mp_with_cm("b") as _b {
  if _a != "a" or _b != "b" { error("with alias salah") }
}
if len(_mp_with_log) != 4 or _mp_with_log[2] != "exit b" { error("with normal salah") }
let _mp_with_pool = multiprocessing.Pool(2)
let _mp_with_caught = false
try {
  with _mp_with_pool as _p5 {
    if _p5.map(fn(x) { return x + 1 }, [1, 2])[1] != 3 { error("with pool map salah") }
    error("with body boom")
  }
} catch e { _mp_with_caught = text.contains(e, "with body boom") }
if not _mp_with_caught { error("with tidak meneruskan error") }
let _mp_with_closed = false
try { _mp_with_pool.map(fn(x) { return x }, [1]) } catch e { _mp_with_closed = text.contains(e, "closed") }
if not _mp_with_closed { error("with tidak menutup pool") }
_mp_with_pool.close()
_mp_with_pool.join()

# Fase 7: Manager proxy, Array/Value, shared_memory harus bersih (LSAN).
with multiprocessing.Manager() as m7 {
  let d7 = m7.dict()
  d7["a"] = 1
  if d7["a"] != 1 { error("manager dict salah") }
  let ns7 = m7.Namespace()
  ns7.x = 2
  if ns7.x != 2 { error("manager namespace salah") }
  let l7 = m7.list()
  push(l7, 3)
  push(l7, 4)
  if len(l7) != 2 or l7[1] != 4 { error("manager list salah") }
  let q7 = m7.Queue()
  q7.put("ok")
  if q7.get(1000) != "ok" { error("manager queue salah") }
}
with multiprocessing.shared_memory(64) as shm7 {
  shm7.write(0, "abc")
  if shm7.size != 64 or shm7.read(0, 3) != "abc" { error("shm salah") }
}
let a7 = multiprocessing.Array("i", 3)
a7[0] = 9
if a7[0] != 9 or len(a7) != 3 { error("array salah") }
a7.close()
let v7 = multiprocessing.Value("d", 1.5)
v7.value = 2.5
if v7[0] != 2.5 { error("value salah") }
v7.close()
