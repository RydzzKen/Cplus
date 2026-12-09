# Source loaded by tests/coroutine_harness.c. The scheduler remains internal;
# each socket task shares the run token and checkpoints after a statement.
import "net"
let trace = []
fn worker(fd) {
  push(trace, len(net.poll([fd], [], 0)["read"]))
  return net.read(fd, 1)
}

fn child(n) {
  let result = {"value": n}
  return result
}

fn parent(n) {
  let h = spawn(child, n)
  let result = await(h)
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

fn failing_worker(n) {
  let temporary = {"items": [n, n + 1]}
  return missing_coroutine_value
}

fn detached_worker() {
  return {"payload": "released by scheduler shutdown"}
}
