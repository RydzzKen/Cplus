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
