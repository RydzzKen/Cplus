# multiprocessing: Process + Queue + Pipe + Pool + sync + with + Manager +
# shared_memory/Value/Array + start method fork/spawn/forkserver
#
#   import "multiprocessing"
#   fn kerja(nama) { ... }
#   let p = multiprocessing.Process(target=kerja, args=["a"], name="pekerja")
#   # atau posisional: multiprocessing.Process(kerja, ["a"], "pekerja")
#   p.daemon = true                        # sebelum start; setelah start error
#   p.start()
#   p.join()
#   print(p.pid, p.exitcode, p.error())
#
#   let q = multiprocessing.Queue(4)      # maxsize opsional; 0 = tanpa batas
#   # nilai marshal: nil/bool/number/float/string/array/dict saja;
#   # bytes/tuple/set/range belum didukung
#   q.put({"n": 1}, 1000)                 # Full bila penuh + timeout
#   let v = q.get(1000)                   # Empty bila timeout; EOF bila ditutup
#   q.empty(); q.qsize(); q.close()
#
#   let pair = multiprocessing.pipe()     # tidak ada tuple unpacking
#   let a = pair[0]
#   let b = pair[1]
#   a.send(v); b.recv(); b.poll(ms); a.close()
#
#   let pool = multiprocessing.Pool(4)    # fork n worker per map/starmap/apply
#   pool.map(fn(x) { return x * 2 }, [1, 2, 3])
#   pool.starmap(fn(a, b) { return a + b }, [[1, 2], [3, 4]])
#   pool.apply(fn(a, b) { return a + b }, [10, 5])
#   pool.close(); pool.join()
#   with multiprocessing.Pool(4) as p { p.map(...) }   # __exit__ menutup pool
#
#   let lock = multiprocessing.Lock()
#   lock.acquire(); lock.locked(); lock.release(); lock.close()
#   let ev = multiprocessing.Event()
#   ev.set(); ev.clear(); ev.wait(1000); ev.is_set(); ev.close()
#   let sem = multiprocessing.Semaphore(2)   # default 1
#   sem.acquire(); sem.release(); sem.close()
#   let bar = multiprocessing.Barrier(3)
#   bar.wait(); bar.close()
#
# Sync lintas proses memakai sem_open + mmap (bukan threading intra-proses),
# sehingga handle yang dibuat sebelum fork dapat dipakai parent dan child.
# Nama semaphore unik per objek dan di-unlink saat close/shutdown.
#   multiprocessing.start_method()            # "fork"
#   multiprocessing.get_context(["fork"])     # objek konteks dengan API sama
#
# Pola deadlock: bila child menulis payload besar ke queue (melebihi buffer
# pipe) sementara parent memanggil p.join() lebih dulu, child menunggu pipe
# dikuras sedangkan parent menunggu child selesai. Solusinya: baca queue
# (q.get) sambil child berjalan, baru p.join() setelahnya. Jangan p.join()
# sebelum menguras queue.
#
# Pool mem-fork worker per pemanggilan map/starmap/apply,
# setelah target diketahui. Karena itu target boleh closure/anonim. Tidak ada
# worker persisten maupun apply_async; overhead fork dibayar per pemanggilan.
#
# Primitif fork/lifecycle/queue/pipe ada di modul bawaan
# `multiprocessing_native`. Objek Process/Queue/Connection menyimpan field
# dinamis di dictionary `self` sehingga closure yang menangkap `self`
# membentuk siklus refcount; close() memutus siklus itu. Pool sengaja memakai
# state dict terpisah supaya tidak membentuk siklus.

import "multiprocessing_native"

fn cpu_count() {
  return multiprocessing_native.cpu_count()
}

fn Process(target, args = [], name = nil, method = nil) {
  let self = {
    "_mp": "process",
    "name": name,
    "pid": nil,
    "exitcode": nil,
    "daemon": false
  }
  let h = nil
  if method == nil {
    h = multiprocessing_native.process_new(target, args)
  } else {
    h = multiprocessing_native.process_new(target, args, method)
  }
  if name != nil and type(name) == "string" {
    multiprocessing_native.process_set_name(h, name)
  }

  self["start"] = fn() {
    multiprocessing_native.process_start(h)
    self["pid"] = multiprocessing_native.process_pid(h)
    return self
  }

  self["join"] = fn(timeout = -1) {
    # Jangan join() dulu sebelum menguras queue anak; payload besar bisa
    # membuat child menunggu pipe sementara parent menunggu child selesai.
    let ok = multiprocessing_native.process_join(h, timeout)
    self["exitcode"] = multiprocessing_native.process_exitcode(h)
    return ok
  }

  self["is_alive"] = fn() {
    return multiprocessing_native.process_is_alive(h)
  }

  self["terminate"] = fn() {
    multiprocessing_native.process_terminate(h)
    return nil
  }

  self["kill"] = fn() {
    multiprocessing_native.process_kill(h)
    return nil
  }

  self["set_daemon"] = fn(value) {
    multiprocessing_native.process_set_daemon(h, value)
    self["daemon"] = value
    return self
  }

  self["error"] = fn() {
    return multiprocessing_native.process_error(h)
  }

  self["close"] = fn() {
    multiprocessing_native.process_close(h)
    # Putus siklus self -> closure -> scope -> self setelah handle dilepas.
    self["start"] = nil
    self["join"] = nil
    self["is_alive"] = nil
    self["terminate"] = nil
    self["kill"] = nil
    self["set_daemon"] = nil
    self["error"] = nil
    self["close"] = nil
    self["__setattr__"] = nil
    return nil
  }

  # p.daemon = true memanggil setter native (hanya sebelum start).
  self["__setattr__"] = fn(key, value) {
    if key == "daemon" {
      multiprocessing_native.process_set_daemon(h, value)
    }
    self[key] = value
    return nil
  }

  return self
}

fn Queue(maxsize = 0) {
  let self = {
    "_mp": "queue",
    "maxsize": maxsize
  }
  let h = multiprocessing_native.queue_new(maxsize)

  self["put"] = fn(nilai, timeout = -1) {
    multiprocessing_native.queue_put(h, nilai, timeout)
    return nil
  }

  self["get"] = fn(timeout = -1) {
    return multiprocessing_native.queue_get(h, timeout)
  }

  self["empty"] = fn() {
    return multiprocessing_native.queue_empty(h)
  }

  self["qsize"] = fn() {
    return multiprocessing_native.queue_qsize(h)
  }

  self["close"] = fn() {
    multiprocessing_native.queue_close(h)
    # Putus siklus self -> closure -> scope -> self setelah writer ditutup.
    self["put"] = nil
    self["get"] = nil
    self["empty"] = nil
    self["qsize"] = nil
    self["close"] = nil
    return nil
  }

  return self
}

fn Connection(handle) {
  let self = {
    "_mp": "connection",
    "closed": false
  }
  let h = handle

  self["send"] = fn(nilai, timeout = -1) {
    multiprocessing_native.conn_send(h, nilai, timeout)
    return nil
  }

  self["recv"] = fn(timeout = -1) {
    return multiprocessing_native.conn_recv(h, timeout)
  }

  self["poll"] = fn(timeout = -1) {
    return multiprocessing_native.conn_poll(h, timeout)
  }

  self["close"] = fn() {
    multiprocessing_native.conn_close(h)
    self["closed"] = true
    self["send"] = nil
    self["recv"] = nil
    self["poll"] = nil
    self["close"] = nil
    return nil
  }

  return self
}

fn pipe() {
  let pair = multiprocessing_native.pipe_new()
  return [Connection(pair[0]), Connection(pair[1])]
}

# Primitif sync lintas proses. Objek tidak menangkap dirinya
# sendiri, jadi tidak membentuk siklus refcount seperti Process/Queue.
fn Lock() {
  let h = multiprocessing_native.mlock_new()
  return {
    "_mp": "lock",
    "acquire": fn(timeout = -1) {
      return multiprocessing_native.mlock_acquire(h, timeout)
    },
    "release": fn() {
      multiprocessing_native.mlock_release(h)
      return nil
    },
    "locked": fn() {
      return multiprocessing_native.mlock_locked(h)
    },
    "close": fn() {
      multiprocessing_native.mlock_close(h)
      return nil
    }
  }
}

fn Event() {
  let h = multiprocessing_native.mevent_new()
  return {
    "_mp": "event",
    "set": fn() {
      multiprocessing_native.mevent_set(h)
      return nil
    },
    "clear": fn() {
      multiprocessing_native.mevent_clear(h)
      return nil
    },
    "wait": fn(timeout = -1) {
      return multiprocessing_native.mevent_wait(h, timeout)
    },
    "is_set": fn() {
      return multiprocessing_native.mevent_is_set(h)
    },
    "close": fn() {
      multiprocessing_native.mevent_close(h)
      return nil
    }
  }
}

fn Semaphore(n = 1) {
  let h = multiprocessing_native.msem_new(n)
  return {
    "_mp": "semaphore",
    "acquire": fn(timeout = -1) {
      return multiprocessing_native.msem_acquire(h, timeout)
    },
    "release": fn() {
      multiprocessing_native.msem_release(h)
      return nil
    },
    "close": fn() {
      multiprocessing_native.msem_close(h)
      return nil
    }
  }
}

fn Barrier(parties) {
  let h = multiprocessing_native.mbarrier_new(parties)
  return {
    "_mp": "barrier",
    "parties": parties,
    "wait": fn(timeout = -1) {
      return multiprocessing_native.mbarrier_wait(h, timeout)
    },
    "close": fn() {
      multiprocessing_native.mbarrier_close(h)
      return nil
    }
  }
}

fn current_process() {
  let pid = multiprocessing_native.current_process_id()
  let self = {
    "_mp": "process",
    "name": "MainProcess",
    "pid": pid,
    "exitcode": nil,
    "daemon": false
  }
  self["is_alive"] = fn() {
    return true
  }
  self["join"] = fn(timeout = -1) {
    return false
  }
  self["terminate"] = fn() {
    error("multiprocessing: cannot terminate the current process")
  }
  self["kill"] = fn() {
    error("multiprocessing: cannot kill the current process")
  }
  self["error"] = fn() {
    return nil
  }
  self["close"] = fn() {
    # Putus siklus self -> closure -> scope -> self.
    self["is_alive"] = nil
    self["join"] = nil
    self["terminate"] = nil
    self["kill"] = nil
    self["error"] = nil
    self["close"] = nil
    return nil
  }
  return self
}

# Tampilan Process untuk handle yang sudah dibuat. Closure hanya menangkap
# handle (bukan objek tampilan) supaya active_children() tidak membuat siklus.
fn _child_view(h) {
  let name = multiprocessing_native.process_name(h)
  let view = {
    "_mp": "process",
    "name": name,
    "pid": multiprocessing_native.process_pid(h),
    "exitcode": nil,
    "daemon": false
  }
  view["is_alive"] = fn() {
    return multiprocessing_native.process_is_alive(h)
  }
  view["join"] = fn(timeout = -1) {
    return multiprocessing_native.process_join(h, timeout)
  }
  view["terminate"] = fn() {
    multiprocessing_native.process_terminate(h)
    return nil
  }
  view["kill"] = fn() {
    multiprocessing_native.process_kill(h)
    return nil
  }
  view["error"] = fn() {
    return multiprocessing_native.process_error(h)
  }
  view["close"] = fn() {
    multiprocessing_native.process_close(h)
    # Putus siklus view -> closure -> scope -> view.
    view["is_alive"] = nil
    view["join"] = nil
    view["terminate"] = nil
    view["kill"] = nil
    view["error"] = nil
    view["close"] = nil
    return nil
  }
  return view
}

fn active_children() {
  let handles = multiprocessing_native.active_children()
  let out = []
  let i = 0
  while i < len(handles) {
    push(out, _child_view(handles[i]))
    i = i + 1
  }
  return out
}

# Panggil fungsi dengan argumen dari array. Bahasa belum punya spread/apply,
# jadi aritas didaftar eksplisit (batas praktis sama dengan API starmap).
fn _call_args(func, args) {
  let n = len(args)
  if n == 0 { return func() }
  if n == 1 { return func(args[0]) }
  if n == 2 { return func(args[0], args[1]) }
  if n == 3 { return func(args[0], args[1], args[2]) }
  if n == 4 { return func(args[0], args[1], args[2], args[3]) }
  if n == 5 { return func(args[0], args[1], args[2], args[3], args[4]) }
  if n == 6 { return func(args[0], args[1], args[2], args[3], args[4], args[5]) }
  if n == 7 {
    return func(args[0], args[1], args[2], args[3], args[4], args[5], args[6])
  }
  if n == 8 {
    return func(args[0], args[1], args[2], args[3], args[4], args[5], args[6], args[7])
  }
  error("multiprocessing: starmap/apply supports at most 8 arguments")
}

# Pesan error yang jelas saat pipe hasil worker putus: utamakan error child
# (bila ada), lalu bedakan worker yang sudah keluar dari koneksi rusak.
fn _pool_recv_error(proc, cause) {
  let perr = proc.error()
  if perr != nil { return perr }
  if proc.is_alive() == false {
    return "multiprocessing.Pool worker exited without a result: " + cause
  }
  return "multiprocessing.Pool worker connection failed: " + cause
}

# Tunggu satu worker: poll pipe sambil memeriksa apakah child masih hidup.
# Ini mencegah parent menggantung bila child keluar tanpa mengirim frame.
fn _pool_wait_result(proc, conn) {
  let out = {"done": false, "msg": nil, "error": ""}
  while not out["done"] {
    let ready = false
    try {
      ready = multiprocessing_native.conn_poll(conn, 50)
    } catch e {
      out["done"] = true
      out["error"] = _pool_recv_error(proc, e)
    }
    if not out["done"] {
      if ready {
        try {
          out["msg"] = multiprocessing_native.conn_recv(conn, 1000)
          out["done"] = true
        } catch e {
          out["done"] = true
          out["error"] = _pool_recv_error(proc, e)
        }
      } else {
        if proc.is_alive() == false {
          let ready2 = false
          try {
            ready2 = multiprocessing_native.conn_poll(conn, 0)
          } catch e {
            out["done"] = true
            out["error"] = _pool_recv_error(proc, e)
          }
          if not out["done"] {
            if ready2 {
              try {
                out["msg"] = multiprocessing_native.conn_recv(conn, 1000)
                out["done"] = true
              } catch e {
                out["done"] = true
                out["error"] = _pool_recv_error(proc, e)
              }
            } else {
              out["done"] = true
              let perr = proc.error()
              if perr != nil {
                out["error"] = perr
              } else {
                out["error"] = "multiprocessing.Pool worker exited without a result"
              }
            }
          }
        }
      }
    }
  }
  return out
}

# mode: 0 = map(item), 1 = starmap(row), 2 = apply(args)
fn _pool_run(state, func, items, mode) {
  if state["closed"] {
    error("multiprocessing.Pool is closed")
  }
  if type(func) != "function" {
    error("multiprocessing.Pool requires a function target, got " + type(func))
  }
  if type(items) != "array" {
    error("multiprocessing.Pool requires an array, got " + type(items))
  }
  let count = len(items)
  if count == 0 { return [] }

  let n = state["processes"]
  if n > count { n = count }
  let results = []
  let i = 0
  while i < count {
    push(results, nil)
    i = i + 1
  }

  fn slice_worker(conn_h, start, stop) {
    let out = []
    let ok = true
    let message = ""
    let idx = start
    try {
      while idx < stop {
        let item = items[idx]
        if mode == 1 and type(item) != "array" {
          error("multiprocessing.Pool.starmap() rows must be arrays, got " + type(item))
        }
        if mode == 2 and type(item) != "array" {
          error("multiprocessing.Pool.apply() args must be an array, got " + type(item))
        }
        if mode == 0 {
          push(out, func(item))
        } else {
          push(out, _call_args(func, item))
        }
        idx = idx + 1
      }
    } catch e {
      ok = false
      message = e
    }
    multiprocessing_native.conn_send(conn_h, {
      "ok": ok,
      "results": out,
      "error": message
    })
    multiprocessing_native.conn_close(conn_h)
  }

  let procs = []
  let conns = []
  let starts = []
  let w = 0
  while w < n {
    let start = (w * count) / n
    let stop = ((w + 1) * count) / n
    let pair = multiprocessing_native.pipe_new()
    let parent_h = pair[0]
    let child_h = pair[1]
    let proc = Process(slice_worker, [child_h, start, stop])
    proc.start()
    multiprocessing_native.conn_close(child_h)
    push(procs, proc)
    push(conns, parent_h)
    push(starts, start)
    w = w + 1
  }

  let failed = ""
  let wi = 0
  while wi < len(procs) {
    let waitres = _pool_wait_result(procs[wi], conns[wi])
    if waitres["error"] != "" {
      if failed == "" { failed = waitres["error"] }
    } else {
      let msg = waitres["msg"]
      if msg != nil and msg["ok"] == true {
        let arr = msg["results"]
        let base = starts[wi]
        let j = 0
        while j < len(arr) {
          results[base + j] = arr[j]
          j = j + 1
        }
      } else {
        if failed == "" {
          if msg != nil and msg["error"] != nil {
            failed = msg["error"]
          } else {
            failed = "multiprocessing.Pool worker failed"
          }
        }
      }
    }
    wi = wi + 1
  }

  wi = 0
  while wi < len(procs) {
    if procs[wi].join(5000) == false {
      procs[wi].terminate()
    }
    procs[wi].close()
    multiprocessing_native.conn_close(conns[wi])
    wi = wi + 1
  }

  if failed != "" { error(failed) }
  return results
}

# Facade Pool dibuat tanpa variabel self di closure supaya tidak membentuk
# siklus env -> closure -> dict. __enter__ mengembalikan facade baru
# yang berbagi state (tetap tanpa siklus), __exit__ menutup pool.
fn _pool_object(processes, state) {
  return {
    "_mp": "pool",
    "processes": processes,
    "map": fn(func, items) {
      return _pool_run(state, func, items, 0)
    },
    "starmap": fn(func, rows) {
      return _pool_run(state, func, rows, 1)
    },
    "apply": fn(func, args = []) {
      if type(args) != "array" {
        error("multiprocessing.Pool.apply() requires args to be an array")
      }
      return _pool_run(state, func, [args], 2)[0]
    },
    "close": fn() {
      state["closed"] = true
      return nil
    },
    "join": fn() {
      return nil
    },
    "terminate": fn() {
      state["closed"] = true
      return nil
    },
    "__enter__": fn() {
      return _pool_object(processes, state)
    },
    "__exit__": fn(err) {
      state["closed"] = true
      return nil
    }
  }
}

fn Pool(processes = cpu_count()) {
  if type(processes) != "number" or processes < 1 {
    error("multiprocessing.Pool() requires a positive number of processes")
  }
  let state = {
    "processes": processes,
    "closed": false
  }
  return _pool_object(processes, state)
}

fn start_method(name = nil) {
  if name == nil {
    return multiprocessing_native.start_method()
  }
  return multiprocessing_native.start_method(name)
}

# Objek konteks: API sama dengan modul multiprocessing untuk start method
# fork/spawn/forkserver. Process konteks meneruskan method terpilih ke native.
# Dikembalikan sebagai dict literal tanpa variabel lokal pemegang dict supaya
# closure tidak membentuk siklus env -> closure -> dict.
fn _context_object(method) {
  return {
    "_mp": "context",
    "method": method,
    "Process": fn(target, args = [], name = nil) {
      return Process(target, args, name, method)
    },
    "Queue": fn(maxsize = 0) {
      return Queue(maxsize)
    },
    "pipe": fn() {
      return pipe()
    },
    "Pipe": fn() {
      return pipe()
    },
    "Pool": fn(processes = cpu_count()) {
      return Pool(processes)
    },
    "Lock": fn() {
      return Lock()
    },
    "Event": fn() {
      return Event()
    },
    "Semaphore": fn(n = 1) {
      return Semaphore(n)
    },
    "Barrier": fn(parties) {
      return Barrier(parties)
    },
    "cpu_count": fn() {
      return cpu_count()
    },
    "current_process": fn() {
      return current_process()
    },
    "active_children": fn() {
      return active_children()
    },
    "start_method": fn(name = nil) {
      if name == nil {
        return method
      }
      return start_method(name)
    },
    "get_context": fn(name = nil) {
      return get_context(name)
    },
    "manager_new": fn() {
      return manager_new()
    },
    "manager_create": fn(handle, kind) {
      return manager_create(handle, kind)
    },
    "manager_get": fn(handle, id, key) {
      return manager_get(handle, id, key)
    },
    "manager_set": fn(handle, id, key, value) {
      return manager_set(handle, id, key, value)
    },
    "manager_has": fn(handle, id, key) {
      return manager_has(handle, id, key)
    },
    "manager_len": fn(handle, id) {
      return manager_len(handle, id)
    },
    "manager_keys": fn(handle, id) {
      return manager_keys(handle, id)
    },
    "manager_push": fn(handle, id, value) {
      return manager_push(handle, id, value)
    },
    "manager_close": fn(handle) {
      return manager_close(handle)
    },
    "Array": fn(type_code, count = 0) {
      return Array(type_code, count)
    },
    "Value": fn(type_code, initial = nil) {
      return Value(type_code, initial)
    },
    "shared_memory": fn(type_code, size = 0) {
      return shared_memory(type_code, size)
    },
    "set_start_method": fn(method, force = false) {
      return set_start_method(method, force)
    },
    "Manager": fn() {
      return Manager()
    }
  }
}

fn get_context(method = nil) {
  let chosen = nil
  if method == nil {
    chosen = multiprocessing_native.get_context()
  } else {
    chosen = multiprocessing_native.get_context(method)
  }
  return _context_object(chosen)
}

fn set_start_method(method, force = false) {
  return multiprocessing_native.set_start_method(method, force)
}

# Manager facade functions (native handle level; Manager() wraps them)
fn manager_new() {
  return multiprocessing_native.manager_new()
}

fn manager_create(handle, kind) {
  if type(kind) != "string" {
    error("manager_create requires kind to be 'dict', 'namespace', 'list', or 'queue'")
  }
  if kind != "dict" and kind != "namespace" and kind != "list" and kind != "queue" {
    error("manager_create requires kind to be 'dict', 'namespace', 'list', or 'queue'")
  }
  return multiprocessing_native.manager_create(handle, kind)
}

fn manager_get(handle, id, key) {
  return multiprocessing_native.manager_get(handle, id, key)
}

fn manager_set(handle, id, key, value) {
  return multiprocessing_native.manager_set(handle, id, key, value)
}

fn manager_del(handle, id, key) {
  return multiprocessing_native.manager_del(handle, id, key)
}

fn manager_has(handle, id, key) {
  return multiprocessing_native.manager_has(handle, id, key)
}

fn manager_len(handle, id) {
  return multiprocessing_native.manager_len(handle, id)
}

fn manager_keys(handle, id) {
  return multiprocessing_native.manager_keys(handle, id)
}

fn manager_push(handle, id, value) {
  return multiprocessing_native.manager_push(handle, id, value)
}

fn manager_qget(handle, id, timeout = -1) {
  return multiprocessing_native.manager_qget(handle, id, timeout)
}

fn manager_close(handle) {
  return multiprocessing_native.manager_close(handle)
}

# Proxy dict untuk Manager.Namespace / Manager.dict. Closure hanya menangkap
# (handle, id) numerik, bukan dirinya sendiri, sehingga bebas siklus refcount.
fn _manager_dict_proxy(handle, id) {
  return {
    "_mp": "manager_dict",
    "__getindex__": fn(key) {
      return manager_get(handle, id, key)
    },
    "__setindex__": fn(key, value) {
      manager_set(handle, id, key, value)
      return nil
    },
    "__getattr__": fn(name) {
      return manager_get(handle, id, name)
    },
    "__setattr__": fn(name, value) {
      manager_set(handle, id, name, value)
      return nil
    },
    "__len__": fn() {
      return manager_len(handle, id)
    },
    "keys": fn() {
      return manager_keys(handle, id)
    },
    "has": fn(key) {
      return manager_has(handle, id, key)
    },
    "get": fn(key, default = nil) {
      if manager_has(handle, id, key) == false {
        return default
      }
      return manager_get(handle, id, key)
    },
    "set": fn(key, value) {
      manager_set(handle, id, key, value)
      return nil
    },
    "delete": fn(key) {
      manager_del(handle, id, key)
      return nil
    },
    "close": fn() {
      return nil
    },
    "__enter__": fn() {
      return _manager_dict_proxy(handle, id)
    },
    "__exit__": fn(err) {
      return nil
    }
  }
}

fn _manager_list_proxy(handle, id) {
  return {
    "_mp": "manager_list",
    "__getindex__": fn(index) {
      return manager_get(handle, id, index)
    },
    "__setindex__": fn(index, value) {
      manager_set(handle, id, index, value)
      return nil
    },
    "__push__": fn(value) {
      manager_push(handle, id, value)
      return nil
    },
    "__len__": fn() {
      return manager_len(handle, id)
    },
    "len": fn() {
      return manager_len(handle, id)
    },
    "close": fn() {
      return nil
    },
    "__enter__": fn() {
      return _manager_list_proxy(handle, id)
    },
    "__exit__": fn(err) {
      return nil
    }
  }
}

fn _manager_queue_proxy(handle, id) {
  return {
    "_mp": "manager_queue",
    "put": fn(value, timeout = -1) {
      manager_push(handle, id, value)
      return nil
    },
    "get": fn(timeout = -1) {
      return manager_qget(handle, id, timeout)
    },
    "empty": fn() {
      return manager_len(handle, id) == 0
    },
    "qsize": fn() {
      return manager_len(handle, id)
    },
    "close": fn() {
      return nil
    }
  }
}

fn _manager_object(handle) {
  return {
    "_mp": "manager",
    "Namespace": fn() {
      let id = manager_create(handle, "namespace")
      return _manager_dict_proxy(handle, id)
    },
    "dict": fn() {
      let id = manager_create(handle, "dict")
      return _manager_dict_proxy(handle, id)
    },
    "list": fn() {
      let id = manager_create(handle, "list")
      return _manager_list_proxy(handle, id)
    },
    "Queue": fn(maxsize = 0) {
      let id = manager_create(handle, "queue")
      return _manager_queue_proxy(handle, id)
    },
    "close": fn() {
      manager_close(handle)
      return nil
    },
    "__enter__": fn() {
      return _manager_object(handle)
    },
    "__exit__": fn(err) {
      manager_close(handle)
      return nil
    }
  }
}

fn Manager() {
  return _manager_object(manager_new())
}

# Array facade
fn Array(type_code, count = 0) {
  return multiprocessing_native.array_new(type_code, count)
}

fn Value(type_code, initial = nil) {
  return multiprocessing_native.value_new(type_code, initial)
}

# Shared memory facade (blok bytes MAP_SHARED; mendukung `with`).
fn _shared_memory_object(handle) {
  return {
    "_mp": "shared_memory",
    "size": multiprocessing_native.shm_size(handle),
    "read": fn(offset, length) {
      return multiprocessing_native.shm_read(handle, offset, length)
    },
    "write": fn(offset, data) {
      return multiprocessing_native.shm_write(handle, offset, data)
    },
    "close": fn() {
      multiprocessing_native.shm_close(handle)
      return nil
    },
    "unlink": fn() {
      multiprocessing_native.shm_close(handle)
      return nil
    },
    "__enter__": fn() {
      return _shared_memory_object(handle)
    },
    "__exit__": fn(err) {
      multiprocessing_native.shm_close(handle)
      return nil
    }
  }
}

fn shared_memory(size = 4096) {
  let h = multiprocessing_native.shm_new(size)
  return _shared_memory_object(h)
}
