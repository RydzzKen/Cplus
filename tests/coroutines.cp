# Source loaded by tests/coroutine_harness.c; socket tasks share the run token
# and checkpoint after each statement.
import "net"
import "fs"
import "shell"
import "http"
let trace = []
fn worker(fd) {
  push(trace, len(net.poll([fd], [], 0)["read"]))
  return net.read(fd, 1)
}

async fn child(n) {
  let result = {"value": n}
  return result
}

async fn parent(n) {
  let h = child(n)
  let result = await h
  return result["value"] + 1
}

fn recurse(n) {
  if n < 1 { return 0 }
  return recurse(n - 1) + 1
}

fn import_worker(n) {
  import "./coroutine_module"
  return coroutine_module.twice(n)
}

async fn failing_worker(n) {
  let temporary = {"items": [n, n + 1]}
  return missing_coroutine_value
}

async fn async_error_catcher() {
  try {
    await failing_worker(9)
    return "not caught"
  } catch e {
    return e
  }
}

fn detached_worker() {
  return {"payload": "released by scheduler shutdown"}
}

fn pool_fs_worker(path) {
  return await fs.read(path)
}

fn pool_shell_worker() {
  return shell.run("sleep 0.60; printf pool-out; printf pool-err >&2")
}

fn pool_quick_worker() {
  return 77
}

fn pool_http_worker(url) {
  return await http.get(url)
}

# Uji park/wake scheduler lewat kait khusus harness; urutan dikendalikan gate
# dan yield, bukan waktu. Satu yield tambahan setelah gate penuh memberi
# worker yang baru menaikkan gate kesempatan mencapai panggilan park.
import "threading"

let park_ok = 1
let park_trace = []

async fn park_fifo_worker(q, gate, tag) {
  gate["started"] = gate["started"] + 1
  let woken = threading._test_park(q)
  push(park_trace, tag)
  return woken
}

async fn park_timeout_worker(qw, qm, gate, trace) {
  gate["started"] = true
  let woken = threading._test_park(qw, 40)
  push(trace, woken)
  threading._test_wake_one(qm)
  return woken
}

async fn park_long_worker(q, gate, trace) {
  gate["started"] = true
  let woken = threading._test_park(q, 5000)
  push(trace, woken)
  return woken
}

let q_fifo = threading._test_park_new()
let gate_fifo = {"started": 0}
let fifo_tasks = [park_fifo_worker(q_fifo, gate_fifo, 1),
                  park_fifo_worker(q_fifo, gate_fifo, 2),
                  park_fifo_worker(q_fifo, gate_fifo, 3)]
while gate_fifo["started"] < 3 { threading.yield() }
threading.yield()
if not threading._test_wake_one(q_fifo) { park_ok = 0 }
threading.yield()
if not threading._test_wake_one(q_fifo) { park_ok = 0 }
threading.yield()
if not threading._test_wake_one(q_fifo) { park_ok = 0 }
while len(park_trace) < 3 { threading.yield() }
for t in fifo_tasks { await t }
if len(park_trace) != 3 or park_trace[0] != 1 or park_trace[1] != 2 or park_trace[2] != 3 { park_ok = 0 }
threading._test_park_free(q_fifo)

park_trace = []
let q_all = threading._test_park_new()
let gate_all = {"started": 0}
let all_tasks = [park_fifo_worker(q_all, gate_all, 1),
                 park_fifo_worker(q_all, gate_all, 2),
                 park_fifo_worker(q_all, gate_all, 3)]
while gate_all["started"] < 3 { threading.yield() }
threading.yield()
if threading._test_wake_all(q_all) != 3 { park_ok = 0 }
while len(park_trace) < 3 { threading.yield() }
for t in all_tasks { await t }
if len(park_trace) != 3 or park_trace[0] != 1 or park_trace[1] != 2 or park_trace[2] != 3 { park_ok = 0 }
threading._test_park_free(q_all)

let q_timeout_w = threading._test_park_new()
let q_timeout_m = threading._test_park_new()
let gate_timeout = {"started": false}
let timeout_trace = []
let timeout_task = park_timeout_worker(q_timeout_w, q_timeout_m, gate_timeout, timeout_trace)
while not gate_timeout["started"] { threading.yield() }
let main_woken = threading._test_park(q_timeout_m)
await timeout_task
if main_woken != true or len(timeout_trace) != 1 or timeout_trace[0] != false { park_ok = 0 }
threading._test_park_free(q_timeout_w)
threading._test_park_free(q_timeout_m)

let q_long = threading._test_park_new()
let gate_long = {"started": false}
let long_trace = []
let long_task = park_long_worker(q_long, gate_long, long_trace)
while not gate_long["started"] { threading.yield() }
threading.yield()
if not threading._test_wake_one(q_long) { park_ok = 0 }
while len(long_trace) < 1 { threading.yield() }
await long_task
if long_trace[0] != true { park_ok = 0 }
threading._test_park_free(q_long)

let q_zero = threading._test_park_new()
if threading._test_park(q_zero, 0) != false { park_ok = 0 }
threading._test_park_free(q_zero)
