# multiprocessing: Process (Fase 1)
#
#   import "multiprocessing"
#   fn kerja(nama) { ... }
#   let p = multiprocessing.Process(kerja, ["a"], "pekerja")
#   p.start()
#   p.join()
#   print(p.pid, p.exitcode, p.error())
#
# Primitif fork/lifecycle ada di modul bawaan `multiprocessing_native`.
# Objek Process menyimpan field dinamis di dictionary `self` dan memperbarui
# pid/exitcode dari method start()/join().

import "multiprocessing_native"

fn Process(target, args = [], name = nil) {
  let self = {
    "_mp": "process",
    "name": name,
    "pid": nil,
    "exitcode": nil,
    "daemon": false
  }
  let h = multiprocessing_native.process_new(target, args)

  self["start"] = fn() {
    multiprocessing_native.process_start(h)
    self["pid"] = multiprocessing_native.process_pid(h)
    return self
  }

  self["join"] = fn(timeout = -1) {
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
    return nil
  }

  return self
}
