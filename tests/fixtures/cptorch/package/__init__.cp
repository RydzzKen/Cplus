# cptorch - facade C+ untuk tensor dan model melalui worker eksternal.
#
# API publik bersifat functional dan handle-based. Worker berjalan di proses
# terpisah dan berkomunikasi lewat TCP loopback dengan framing:
#   [4 byte uint32 big-endian][header JSON][payload biner opsional]
#
# Contoh:
#   import "cptorch"
#   let x = cptorch.tensor([[1.0, 2.0]], {"dtype": "float32"})
#   let w = cptorch.tensor([[0.5], [0.5]])
#   print(cptorch.shape(cptorch.matmul(x, w)))
#   cptorch.shutdown()

import "net"
import "json"
import "binary"
import "process"
import "time"
import "fs"
import "pathlib"

let _API_VERSION = "0.1.0"
let _HEADER_MAX = 1048576
let _PAYLOAD_MAX = 67108864
let _READ_CHUNK = 65536

let _proc = nil
let _sock = nil
let _req_id = 0
let _started = false
let _handshake_timeout = 5000
let _request_timeout = 30000
let _shutdown_timeout = 2000
let _io_error = ""

fn version() {
  return _API_VERSION
}

fn _starts_with(s, prefix) {
  if len(s) < len(prefix) { return false }
  return substr(s, 0, len(prefix)) == prefix
}

fn _prefix(message) {
  if _starts_with(message, "cptorch:") { return message }
  return "cptorch: " + message
}

fn _fail(message) {
  error(_prefix(message))
}

fn _strip_error_location(text) {
  let s = str(text)
  if _starts_with(s, "Error line ") {
    let i = 0
    let n = len(s)
    while i + 1 < n {
      if substr(s, i, 2) == ": " {
        return substr(s, i + 2, n - i - 2)
      }
      i = i + 1
    }
  }
  return s
}

fn _catch_text(e) {
  return _strip_error_location(str(e))
}

fn _opt_int(opts, name, default_value) {
  if opts == nil { return default_value }
  if type(opts) != "dictionary" {
    _fail("InvalidArgument: options must be a dictionary")
  }
  if not (name in opts) { return default_value }
  let v = opts[name]
  if v == nil { return default_value }
  if type(v) != "number" or v <= 0 {
    _fail("InvalidArgument: option '" + name + "' must be a positive integer")
  }
  return v
}

fn _default_worker_path() {
  return pathlib.Path(__FILE__).parent.joinpath("worker.py").str()
}

# ------------------------------------------------------------------ worker

fn _cleanup_worker() {
  let fd = _sock
  _sock = nil
  if fd != nil { net.close(fd) }
  let p = _proc
  _proc = nil
  if p != nil { process.close(p) }
  _started = false
}

fn _worker_lost(message) {
  _cleanup_worker()
  _fail(message)
}

fn _worker_start_failure(message, proc) {
  if proc != nil { process.close(proc) }
  _sock = nil
  _proc = nil
  _started = false
  _fail(message)
}

fn _parse_ready_line(line) {
  let marker = ""
  if _starts_with(line, "CPTORCH_READY port=") {
    marker = "CPTORCH_READY port="
  } else if _starts_with(line, "CPTORCH_MOCK_READY port=") {
    marker = "CPTORCH_MOCK_READY port="
  } else {
    return nil
  }
  let rest = substr(line, len(marker), len(line) - len(marker))
  if len(rest) == 0 { return nil }
  let i = 0
  while i < len(rest) {
    let o = ord(substr(rest, i, 1))
    if o == nil or o < 48 or o > 57 { return nil }
    i = i + 1
  }
  let port = int(rest)
  if type(port) != "number" or port < 1 or port > 65535 { return nil }
  return port
}

fn _wait_started_port(proc, timeout_ms) {
  let deadline = time.clock() + timeout_ms
  let buf = ""
  while true {
    let rem = deadline - time.clock()
    if rem <= 0 {
      _worker_start_failure("worker did not announce a ready port within " + str(timeout_ms) + " ms", proc)
    }
    let chunk = process.read(proc, 4096, rem)
    if chunk == nil {
      let err = process.last_error()
      if err == "closed" {
        let detail = ""
        let errbytes = process.read_err(proc, 4096, 0)
        if errbytes != nil and len(errbytes) > 0 {
          detail = ": " + str(errbytes)
        }
        let code = process.wait(proc, 0)
        let status = ""
        if code != nil { status = " (exit " + str(code) + ")" }
        _worker_start_failure("worker exited before ready" + status + detail, proc)
      }
      if err == "timeout" {
        _worker_start_failure("worker did not announce a ready port within " + str(timeout_ms) + " ms", proc)
      }
      _worker_start_failure("failed reading worker startup output: " + err, proc)
    }
    buf = buf + str(chunk)
    let scanning = true
    while scanning {
      let nl = -1
      let idx = 0
      while idx < len(buf) {
        if substr(buf, idx, 1) == "\n" { nl = idx; break }
        idx = idx + 1
      }
      if nl < 0 {
        scanning = false
      } else {
        let line = substr(buf, 0, nl)
        buf = substr(buf, nl + 1, len(buf) - nl - 1)
        if len(line) > 0 and substr(line, len(line) - 1, 1) == "\r" {
          line = substr(line, 0, len(line) - 1)
        }
        let port = _parse_ready_line(line)
        if port != nil { return port }
      }
    }
  }
}

fn start(opts = nil) {
  if _started { return true }
  if opts != nil and type(opts) != "dictionary" {
    _fail("InvalidArgument: start() options must be a dictionary")
  }
  _handshake_timeout = _opt_int(opts, "handshake_timeout_ms", 5000)
  _request_timeout = _opt_int(opts, "request_timeout_ms", 30000)
  _shutdown_timeout = _opt_int(opts, "shutdown_timeout_ms", 2000)

  let worker_path = nil
  if opts != nil and "worker" in opts and opts["worker"] != nil {
    worker_path = opts["worker"]
    if type(worker_path) != "string" or len(worker_path) == 0 {
      _fail("InvalidArgument: option 'worker' must be a path string")
    }
  } else {
    worker_path = _default_worker_path()
  }
  if not fs.is_file(worker_path) {
    _fail("worker script not found: " + str(worker_path))
  }

  let pythons = ["python3", "python"]
  if opts != nil and "python" in opts and opts["python"] != nil {
    let py = opts["python"]
    if type(py) != "string" or len(py) == 0 {
      _fail("InvalidArgument: option 'python' must be a non-empty string")
    }
    pythons = [py]
  }

  let proc = nil
  let spawn_error = ""
  let i = 0
  while i < len(pythons) and proc == nil {
    let py = pythons[i]
    proc = process.spawn([py, "-u", worker_path])
    if proc == nil {
      spawn_error = py + ": " + process.last_error()
    }
    i = i + 1
  }
  if proc == nil {
    _fail("failed to start worker (Python unavailable): " + spawn_error)
  }

  let port = _wait_started_port(proc, _handshake_timeout)

  let fd = net.socket(2, 1)
  if fd == nil {
    _worker_start_failure("cannot create socket: " + net.last_error(), proc)
  }
  let connected = net.connect_fd(fd, "127.0.0.1", port, _handshake_timeout)
  if connected != true {
    let err = net.last_error()
    net.close(fd)
    _worker_start_failure("cannot connect to worker on 127.0.0.1:" + str(port) + ": " + str(err), proc)
  }
  net.set_nonblock(fd, 1)

  _proc = proc
  _sock = fd
  _req_id = 0
  _started = true
  _io_error = ""

  let failure = ""
  try {
    let pong = _req("ping", nil, b"", _handshake_timeout)
    if pong != "pong" {
      failure = "worker handshake failed: unexpected ping response"
    }
  } catch e {
    failure = _catch_text(e)
  }
  if failure != "" {
    if _started { _cleanup_worker() }
    _fail(failure)
  }
  return true
}

fn _ensure() {
  if not _started { start() }
  return true
}

fn shutdown() {
  if not _started {
    _cleanup_worker()
    return true
  }
  let failure = ""
  try {
    let reply = _req("shutdown", nil, b"", _shutdown_timeout)
    if reply != "bye" {
      failure = "worker did not acknowledge shutdown"
    }
  } catch e {
    failure = _catch_text(e)
  }

  let fd = _sock
  _sock = nil
  if fd != nil { net.close(fd) }
  let proc = _proc
  _proc = nil
  if proc != nil {
    let code = process.wait(proc, _shutdown_timeout)
    if code == nil {
      process.kill(proc, 9)
      process.wait(proc, 1000)
    }
    process.close(proc)
  }
  _started = false
  if failure != "" { _fail(failure) }
  return true
}

# --------------------------------------------------------------- transport

fn _wait_fd(fd, want_read, deadline) {
  while true {
    let rem = deadline - time.clock()
    if rem <= 0 {
      _io_error = "timeout"
      return false
    }
    let r = nil
    if want_read {
      r = net.poll([fd], [], rem)
    } else {
      r = net.poll([], [fd], rem)
    }
    if want_read {
      if len(r["read"]) > 0 { return true }
    } else {
      if len(r["write"]) > 0 { return true }
    }
    if len(r["error"]) > 0 {
      _io_error = "closed"
      return false
    }
    let le = net.last_error()
    if le == "timeout" {
      _io_error = "timeout"
      return false
    }
    if le != "none" and le != "would_block" {
      _io_error = le
      return false
    }
  }
}

fn _write_all(fd, data, deadline) {
  let total = len(data)
  let off = 0
  while off < total {
    let rem = deadline - time.clock()
    if rem <= 0 {
      _io_error = "timeout"
      return false
    }
    let chunk = substr(data, off, total - off)
    let sent = net.write(fd, chunk)
    if sent == nil {
      let le = net.last_error()
      if le == "would_block" {
        if not _wait_fd(fd, false, deadline) { return false }
        continue
      }
      if le == "closed" { _io_error = "closed" } else { _io_error = le }
      return false
    }
    if sent <= 0 {
      _io_error = "closed"
      return false
    }
    off = off + sent
  }
  return true
}

fn _read_exact(fd, count, deadline) {
  if count == 0 { return b"" }
  let out = b""
  while len(out) < count {
    if not _wait_fd(fd, true, deadline) { return nil }
    let want = count - len(out)
    if want > _READ_CHUNK { want = _READ_CHUNK }
    let chunk = net.read(fd, want)
    if chunk == nil {
      let le = net.last_error()
      if le == "would_block" { continue }
      if le == "closed" { _io_error = "closed" } else { _io_error = le }
      return nil
    }
    if len(chunk) == 0 {
      _io_error = "closed"
      return nil
    }
    out = out + chunk
  }
  return out
}

fn _transport_message(op, timeout_ms) {
  if _io_error == "timeout" {
    return "worker timed out during '" + op + "' after " + str(timeout_ms) + " ms"
  }
  if _io_error == "closed" {
    return "worker closed the connection during '" + op + "'"
  }
  if _io_error == "" {
    return "worker transport error during '" + op + "'"
  }
  return "worker transport error during '" + op + "': " + _io_error
}

fn _req(op, fields, payload, timeout_ms = nil) {
  if _sock == nil {
    _fail("worker is not running")
  }
  let limit = timeout_ms
  if limit == nil { limit = _request_timeout }
  let id = _req_id + 1
  _req_id = id
  if payload == nil { payload = b"" }

  let header = {}
  if fields != nil {
    let ks = keys(fields)
    let i = 0
    while i < len(ks) {
      header[ks[i]] = fields[ks[i]]
      i = i + 1
    }
  }
  header["id"] = id
  header["op"] = op
  header["payload_len"] = len(payload)

  let body = json.stringify(header)
  if len(body) > _HEADER_MAX {
    _worker_lost("protocol error: request header too large")
  }
  let frame = binary.pack(">I", len(body)) + bytes(body) + payload
  let deadline = time.clock() + limit

  if not _write_all(_sock, frame, deadline) {
    _worker_lost(_transport_message(op, limit))
  }
  let lenbuf = _read_exact(_sock, 4, deadline)
  if lenbuf == nil {
    _worker_lost(_transport_message(op, limit))
  }
  let hlen = binary.unpack_one(">I", lenbuf)
  if hlen > _HEADER_MAX {
    _worker_lost("protocol error: response header too large")
  }
  let hbody = _read_exact(_sock, hlen, deadline)
  if hbody == nil {
    _worker_lost(_transport_message(op, limit))
  }
  let rh = nil
  let parsed = true
  try {
    rh = json.parse(hbody)
  } catch e {
    parsed = false
  }
  if not parsed or type(rh) != "dictionary" {
    _worker_lost("protocol error: invalid response header")
  }
  let plen = rh["payload_len"]
  if plen == nil { plen = 0 }
  if type(plen) != "number" or plen < 0 or plen > _PAYLOAD_MAX {
    _worker_lost("protocol error: invalid payload_len")
  }
  if plen > 0 {
    let rp = _read_exact(_sock, plen, deadline)
    if rp == nil {
      _worker_lost(_transport_message(op, limit))
    }
  }
  if rh["id"] != id {
    _worker_lost("protocol error: response id mismatch")
  }
  if rh["ok"] != true {
    let etype = "InternalError"
    let emessage = ""
    let er = rh["error"]
    if type(er) == "dictionary" {
      if er["type"] != nil { etype = str(er["type"]) }
      if er["message"] != nil { emessage = str(er["message"]) }
    }
    if emessage != "" {
      error("cptorch: " + etype + ": " + emessage)
    }
    error("cptorch: " + etype)
  }
  return rh["result"]
}

fn _call(op, fields, payload, timeout_ms = nil) {
  _ensure()
  return _req(op, fields, payload, timeout_ms)
}

# ----------------------------------------------------------------- tensor

fn _handle_id(t) {
  if type(t) != "dictionary" {
    _fail("InvalidArgument: expected a tensor or model handle")
  }
  if not ("handle" in t) or type(t["handle"]) != "number" {
    _fail("InvalidArgument: expected a tensor or model handle")
  }
  return t["handle"]
}

fn _wrap_tensor(result) {
  if type(result) != "dictionary" {
    _fail("protocol error: worker returned an invalid tensor handle")
  }
  if not ("handle" in result) or type(result["handle"]) != "number" {
    _fail("protocol error: worker returned an invalid tensor handle")
  }
  let out = {}
  let ks = keys(result)
  let i = 0
  while i < len(ks) {
    out[ks[i]] = result[ks[i]]
    i = i + 1
  }
  out["kind"] = "tensor"
  return out
}

fn _wrap_model(result) {
  if type(result) != "dictionary" {
    _fail("protocol error: worker returned an invalid model handle")
  }
  if not ("handle" in result) or type(result["handle"]) != "number" {
    _fail("protocol error: worker returned an invalid model handle")
  }
  let out = {}
  let ks = keys(result)
  let i = 0
  while i < len(ks) {
    out[ks[i]] = result[ks[i]]
    i = i + 1
  }
  out["kind"] = "model"
  return out
}

fn _tensor_opts(opts) {
  let dtype = "float32"
  let device = "cpu"
  if opts != nil {
    if type(opts) != "dictionary" {
      _fail("InvalidArgument: options must be a dictionary")
    }
    if "dtype" in opts and opts["dtype"] != nil {
      dtype = opts["dtype"]
      if type(dtype) != "string" or len(dtype) == 0 {
        _fail("InvalidArgument: option 'dtype' must be a non-empty string")
      }
    }
    if "device" in opts and opts["device"] != nil {
      device = opts["device"]
      if type(device) != "string" or len(device) == 0 {
        _fail("InvalidArgument: option 'device' must be a non-empty string")
      }
    }
  }
  return {"dtype": dtype, "device": device}
}

fn _shape_of(data) {
  if type(data) != "array" { return [] }
  let n = len(data)
  if n == 0 { return [0] }
  let child = _shape_of(data[0])
  let i = 1
  while i < n {
    let other = _shape_of(data[i])
    if len(other) != len(child) {
      _fail("InvalidArgument: ragged tensor data")
    }
    let j = 0
    while j < len(child) {
      if other[j] != child[j] {
        _fail("InvalidArgument: ragged tensor data")
      }
      j = j + 1
    }
    i = i + 1
  }
  let out = [n]
  let j = 0
  while j < len(child) {
    push(out, child[j])
    j = j + 1
  }
  return out
}

fn _flatten_into(data, out) {
  if type(data) == "array" {
    let i = 0
    while i < len(data) {
      _flatten_into(data[i], out)
      i = i + 1
    }
    return
  }
  push(out, data)
}

fn _pack_payload(flat, dtype) {
  if len(flat) == 0 { return b"" }
  if dtype != "float32" and dtype != "float64" and dtype != "int64" and dtype != "bool" {
    # Biarkan worker melaporkan UnsupportedDtype.
    return b""
  }
  let out = b""
  let i = 0
  while i < len(flat) {
    let x = flat[i]
    if dtype == "float32" or dtype == "float64" {
      if type(x) == "boolean" {
        if x { x = 1 } else { x = 0 }
      }
      if type(x) != "number" and type(x) != "float" {
        _fail("InvalidArgument: tensor data must contain only numbers for " + str(dtype))
      }
      if dtype == "float32" {
        out = out + binary.pack("<f", x)
      } else {
        out = out + binary.pack("<d", x)
      }
    } else if dtype == "int64" {
      if type(x) == "boolean" {
        if x { x = 1 } else { x = 0 }
      }
      if type(x) != "number" {
        _fail("InvalidArgument: tensor data must contain only integers for int64")
      }
      out = out + binary.pack("<q", x)
    } else {
      if type(x) == "boolean" {
        if x {
          out = out + binary.pack("<B", 1)
        } else {
          out = out + binary.pack("<B", 0)
        }
      } else if type(x) == "number" and (x == 0 or x == 1) {
        out = out + binary.pack("<B", x)
      } else {
        _fail("InvalidArgument: bool tensor data must be boolean or 0/1")
      }
    }
    i = i + 1
  }
  return out
}

fn tensor(data, opts = nil) {
  let o = _tensor_opts(opts)
  let dtype = o["dtype"]
  let device = o["device"]
  let shape = _shape_of(data)
  let flat = []
  _flatten_into(data, flat)
  let payload = _pack_payload(flat, dtype)
  let result = _call("tensor_create", {"dtype": dtype, "shape": shape, "device": device}, payload)
  return _wrap_tensor(result)
}

fn zeros(shape, opts = nil) {
  if type(shape) != "array" {
    _fail("InvalidArgument: shape must be an array")
  }
  let o = _tensor_opts(opts)
  let result = _call("zeros", {"dtype": o["dtype"], "shape": shape, "device": o["device"]}, b"")
  return _wrap_tensor(result)
}

fn ones(shape, opts = nil) {
  if type(shape) != "array" {
    _fail("InvalidArgument: shape must be an array")
  }
  let o = _tensor_opts(opts)
  let result = _call("ones", {"dtype": o["dtype"], "shape": shape, "device": o["device"]}, b"")
  return _wrap_tensor(result)
}

fn _tensor_info(t) {
  return _call("tensor_info", {"handle": _handle_id(t)}, b"")
}

fn _is_model_handle(t) {
  return type(t) == "dictionary" and "kind" in t and t["kind"] == "model"
}

fn shape(t) {
  if _is_model_handle(t) and "shape" in t { return t["shape"] }
  return _tensor_info(t)["shape"]
}

fn dtype(t) {
  if _is_model_handle(t) and "dtype" in t { return t["dtype"] }
  return _tensor_info(t)["dtype"]
}

fn device(t) {
  if _is_model_handle(t) and "device" in t { return t["device"] }
  return _tensor_info(t)["device"]
}

fn tolist(t) {
  let result = _call("tensor_to_list", {"handle": _handle_id(t)}, b"")
  if type(result) != "dictionary" or not ("data" in result) {
    _fail("protocol error: worker returned an invalid tensor_to_list result")
  }
  return result["data"]
}

fn _binary_op(op, a, b) {
  let result = _call(op, {"a": _handle_id(a), "b": _handle_id(b)}, b"")
  return _wrap_tensor(result)
}

fn add(a, b) { return _binary_op("add", a, b) }
fn sub(a, b) { return _binary_op("sub", a, b) }
fn mul(a, b) { return _binary_op("mul", a, b) }
fn matmul(a, b) { return _binary_op("matmul", a, b) }

fn relu(t) {
  let result = _call("relu", {"handle": _handle_id(t)}, b"")
  return _wrap_tensor(result)
}

fn softmax(t, arg = -1) {
  let dim = -1
  if arg != nil {
    if type(arg) == "dictionary" {
      if "dim" in arg and arg["dim"] != nil {
        dim = arg["dim"]
      }
    } else if type(arg) == "number" {
      dim = arg
    } else {
      _fail("InvalidArgument: softmax dim must be an integer or options dictionary")
    }
  }
  if type(dim) != "number" {
    _fail("InvalidArgument: softmax dim must be an integer")
  }
  let result = _call("softmax", {"handle": _handle_id(t), "dim": dim}, b"")
  return _wrap_tensor(result)
}

fn reshape(t, new_shape) {
  if type(new_shape) != "array" {
    _fail("InvalidArgument: shape must be an array")
  }
  let result = _call("reshape", {"handle": _handle_id(t), "shape": new_shape}, b"")
  return _wrap_tensor(result)
}

fn load_model(path, opts = nil) {
  if type(path) != "string" or len(path) == 0 {
    _fail("InvalidArgument: model path must be a non-empty string")
  }
  let fields = {"path": path}
  if opts != nil {
    if type(opts) != "dictionary" {
      _fail("InvalidArgument: options must be a dictionary")
    }
    if "format" in opts and opts["format"] != nil {
      let format = opts["format"]
      if type(format) != "string" or len(format) == 0 {
        _fail("InvalidArgument: option 'format' must be a non-empty string")
      }
      fields["format"] = format
    }
    if "device" in opts and opts["device"] != nil {
      let device = opts["device"]
      if type(device) != "string" or len(device) == 0 {
        _fail("InvalidArgument: option 'device' must be a non-empty string")
      }
      fields["device"] = device
    }
  }
  let result = _call("model_load", fields, b"")
  return _wrap_model(result)
}

fn forward(model, input) {
  let result = _call("forward", {
    "model": _handle_id(model),
    "input": _handle_id(input)
  }, b"")
  return _wrap_tensor(result)
}

fn close(t) {
  if type(t) != "dictionary" or not ("handle" in t) or type(t["handle"]) != "number" {
    _fail("InvalidArgument: expected a tensor or model handle")
  }
  let kind = "tensor"
  if "kind" in t and t["kind"] != nil {
    kind = str(t["kind"])
  }
  if kind != "tensor" and kind != "model" {
    _fail("InvalidArgument: unknown handle kind '" + kind + "'")
  }
  let id = _handle_id(t)
  if kind == "model" {
    _call("model_close", {"handle": id}, b"")
  } else {
    _call("tensor_close", {"handle": id}, b"")
  }
  return true
}

# --------------------------------------------------------------- diagnostics

fn _unavailable_doctor(message) {
  return {
    "backend": "unavailable",
    "available": false,
    "python": nil,
    "torch": nil,
    "cuda": false,
    "error": message,
    "message": message
  }
}

fn doctor(opts = nil) {
  if not _started {
    let failure = ""
    try {
      start(opts)
    } catch e {
      failure = _catch_text(e)
    }
    if failure != "" {
      return _unavailable_doctor(failure)
    }
  }
  let failure = ""
  let result = nil
  try {
    result = _req("doctor", nil, b"")
  } catch e {
    failure = _catch_text(e)
  }
  if failure != "" {
    return _unavailable_doctor(failure)
  }
  if type(result) != "dictionary" {
    return _unavailable_doctor("protocol error: invalid doctor response")
  }
  let out = {}
  let ks = keys(result)
  let i = 0
  while i < len(ks) {
    out[ks[i]] = result[ks[i]]
    i = i + 1
  }
  if not ("backend" in out) or out["backend"] == nil { out["backend"] = "unknown" }
  if not ("python" in out) { out["python"] = nil }
  if not ("torch" in out) { out["torch"] = nil }
  if not ("cuda" in out) { out["cuda"] = false }
  if not ("available" in out) or out["available"] == nil {
    out["available"] = (out["backend"] == "mock") or (out["torch"] != nil)
  }
  if not ("message" in out) or out["message"] == nil {
    if out["available"] {
      out["message"] = "backend ready"
    } else if out["torch"] == nil {
      out["message"] = "PyTorch backend is not available in the worker Python environment"
    } else {
      out["message"] = "backend reported unavailable"
    }
  }
  if not out["available"] and (not ("error" in out) or out["error"] == nil) {
    out["error"] = out["message"]
  }
  return out
}
