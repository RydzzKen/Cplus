#!/usr/bin/env python3
"""CPTorch worker: executes tensor/model operations for the C+ facade.

The worker uses only the Python standard library until a backend operation is
requested. PyTorch is imported lazily, after the TCP port has been announced,
so a slow import never breaks the startup handshake. Without PyTorch the worker
still answers ping/version/doctor and reports BackendUnavailable for tensor and
model operations.

Protocol framing:
    [4-byte big-endian header length][UTF-8 JSON header][optional payload]
"""
from __future__ import annotations

import json
import math
import platform
import socket
import struct
import sys

HOST = "127.0.0.1"
API_VERSION = "0.1.0"
HEADER_MAX = 1024 * 1024
PAYLOAD_MAX = 64 * 1024 * 1024
READ_CHUNK = 65536

DTYPE_INFO = {
    "float32": ("f", 4),
    "float64": ("d", 8),
    "int64": ("q", 8),
    "bool": ("?", 1),
}

_torch_module = None
_torch_error = None


class ProtoError(Exception):
    def __init__(self, etype, message):
        super().__init__(message)
        self.etype = etype
        self.message = message


def _clean_message(exc):
    text = f"{type(exc).__name__}: {exc}"
    if len(text) > 300:
        text = text[:297] + "..."
    return text


def _load_torch():
    global _torch_module, _torch_error
    if _torch_module is not None:
        return _torch_module
    if _torch_error is None:
        try:
            import torch as imported
            _torch_module = imported
        except Exception as exc:
            _torch_error = ("PyTorch is not installed in the worker Python "
                            f"environment ({_clean_message(exc)})")
    if _torch_module is None:
        raise ProtoError("BackendUnavailable", _torch_error)
    return _torch_module


def _torch_dtype(name):
    if name not in DTYPE_INFO:
        raise ProtoError("UnsupportedDtype", f"unsupported dtype: {name}")
    torch = _load_torch()
    mapping = {
        "float32": torch.float32,
        "float64": torch.float64,
        "int64": torch.int64,
        "bool": torch.bool,
    }
    return mapping[name]


def _dtype_name(torch, dtype):
    mapping = {
        torch.float32: "float32",
        torch.float64: "float64",
        torch.int64: "int64",
        torch.bool: "bool",
    }
    for key, value in mapping.items():
        if dtype == value:
            return key
    raise ProtoError("UnsupportedDtype", f"unsupported tensor dtype: {dtype}")


def _shape_list(shape, allow_infer=False):
    if not isinstance(shape, list):
        raise ProtoError("InvalidArgument", "shape must be a list")
    out = []
    neg_one = 0
    for dim in shape:
        if not isinstance(dim, int) or isinstance(dim, bool):
            raise ProtoError("InvalidArgument",
                             "shape entries must be integers")
        if dim == -1 and allow_infer:
            neg_one += 1
            if neg_one > 1:
                raise ProtoError("InvalidArgument",
                                 "only one -1 dimension is allowed")
        elif dim < 0:
            raise ProtoError("InvalidArgument",
                             "shape entries must be non-negative integers")
        out.append(dim)
    return out


def _shape_count(shape):
    count = 1
    for dim in _shape_list(shape):
        count *= dim
    return count


def _device_of(torch, name):
    if name is None:
        name = "cpu"
    if not isinstance(name, str) or not name:
        raise ProtoError("InvalidArgument",
                         "device must be a non-empty string")
    if name == "cpu":
        return torch.device("cpu")
    if name == "cuda" or name.startswith("cuda:"):
        if not torch.cuda.is_available():
            raise ProtoError("BackendUnavailable",
                             "CUDA is not available in this worker")
    try:
        return torch.device(name)
    except Exception as exc:
        raise ProtoError("InvalidArgument",
                         f"invalid device '{name}': {_clean_message(exc)}")


def _device_name(device):
    text = str(device)
    return "cpu" if text == "cpu" else text


def recv_exact(conn, n):
    buf = bytearray()
    while len(buf) < n:
        chunk = conn.recv(min(n - len(buf), READ_CHUNK))
        if not chunk:
            raise EOFError("connection closed")
        buf.extend(chunk)
    return bytes(buf)


def recv_msg(conn):
    header_len = struct.unpack(">I", recv_exact(conn, 4))[0]
    if header_len == 0 or header_len > HEADER_MAX:
        raise ProtoError("InvalidArgument", "header length out of range")
    raw = recv_exact(conn, header_len)
    try:
        header = json.loads(raw.decode("utf-8"))
    except Exception as exc:
        raise ProtoError("InvalidArgument",
                         f"header is not valid UTF-8 JSON: {_clean_message(exc)}")
    if not isinstance(header, dict):
        raise ProtoError("InvalidArgument", "header must be an object")
    payload_len = header.get("payload_len", 0)
    if payload_len is None:
        payload_len = 0
    if (not isinstance(payload_len, int) or isinstance(payload_len, bool)
            or payload_len < 0 or payload_len > PAYLOAD_MAX):
        raise ProtoError("InvalidArgument", "payload_len out of range")
    req_id = header.get("id")
    if (not isinstance(req_id, int) or isinstance(req_id, bool)
            or req_id <= 0):
        raise ProtoError("InvalidArgument",
                         "request id must be a positive integer")
    if not isinstance(header.get("op"), str) or not header.get("op"):
        raise ProtoError("InvalidArgument", "op must be a non-empty string")
    payload = recv_exact(conn, payload_len) if payload_len else b""
    return header, payload


def send_msg(conn, header, payload=b""):
    body_obj = dict(header)
    body_obj["payload_len"] = len(payload)
    body = json.dumps(body_obj, separators=(",", ":")).encode("utf-8")
    conn.sendall(struct.pack(">I", len(body)) + body + payload)


class Runtime:
    def __init__(self):
        self.next_id = 1
        self.tensors = {}
        self.models = {}

    def _alloc(self, obj):
        hid = self.next_id
        self.next_id += 1
        obj["handle"] = hid
        return hid

    def _info(self, obj):
        if obj["kind"] == "tensor":
            return {
                "handle": obj["handle"],
                "dtype": obj["dtype"],
                "shape": list(obj["tensor"].shape),
                "device": _device_name(obj["tensor"].device),
            }
        return {
            "handle": obj["handle"],
            "dtype": "model",
            "shape": [],
            "device": obj.get("device", "cpu"),
            "kind": "model",
            "format": obj.get("format", ""),
        }

    def _store_tensor(self, tensor):
        torch = _load_torch()
        dtype = _dtype_name(torch, tensor.dtype)
        obj = {
            "kind": "tensor",
            "tensor": tensor.detach() if hasattr(tensor, "detach") else tensor,
            "dtype": dtype,
        }
        self._alloc(obj)
        self.tensors[obj["handle"]] = obj
        return self._info(obj)

    def _get_tensor(self, req, key="handle"):
        hid = req.get(key)
        if not isinstance(hid, int) or isinstance(hid, bool):
            raise ProtoError("InvalidArgument",
                             f"{key} must be an integer handle")
        obj = self.tensors.get(hid)
        if obj is None:
            raise ProtoError("UnknownHandle", f"unknown tensor handle: {hid}")
        return obj

    def _get_model(self, req, key="model"):
        hid = req.get(key)
        if not isinstance(hid, int) or isinstance(hid, bool):
            raise ProtoError("InvalidArgument",
                             f"{key} must be an integer handle")
        obj = self.models.get(hid)
        if obj is None:
            raise ProtoError("UnknownHandle", f"unknown model handle: {hid}")
        return obj

    def _decode_payload(self, dtype, shape, payload):
        if dtype not in DTYPE_INFO:
            raise ProtoError("UnsupportedDtype", f"unsupported dtype: {dtype}")
        count = _shape_count(shape)
        fmt, size = DTYPE_INFO[dtype]
        expected = count * size
        if len(payload) != expected:
            raise ProtoError(
                "InvalidArgument",
                f"payload size mismatch: got {len(payload)}, expected {expected}",
            )
        torch = _load_torch()
        dt = _torch_dtype(dtype)
        device = torch.device("cpu")
        if count == 0:
            return torch.empty(shape, dtype=dt, device=device)
        values = list(struct.unpack("<" + fmt * count, payload))
        try:
            return torch.tensor(values, dtype=dt, device=device).reshape(shape)
        except Exception as exc:
            raise ProtoError("InvalidArgument",
                             f"cannot build tensor: {_clean_message(exc)}")

    def _move_device(self, tensor, req):
        torch = _load_torch()
        device = _device_of(torch, req.get("device", "cpu"))
        try:
            return tensor.to(device)
        except Exception as exc:
            raise ProtoError("BackendUnavailable",
                             f"cannot use device: {_clean_message(exc)}")

    def handle(self, op, req, payload):
        if op == "ping":
            return {"ok": True, "result": "pong"}, b""
        if op == "version":
            return {"ok": True, "result": API_VERSION}, b""
        if op == "doctor":
            return {"ok": True, "result": self._doctor()}, b""

        if op == "tensor_create":
            dtype = req.get("dtype", "float32")
            if not isinstance(dtype, str):
                raise ProtoError("InvalidArgument", "dtype must be a string")
            if dtype not in DTYPE_INFO:
                raise ProtoError("UnsupportedDtype",
                                 f"unsupported dtype: {dtype}")
            shape = _shape_list(req.get("shape"))
            tensor = self._decode_payload(dtype, shape, payload)
            tensor = self._move_device(tensor, req)
            return {"ok": True, "result": self._store_tensor(tensor)}, b""

        if op in ("zeros", "ones"):
            dtype = req.get("dtype", "float32")
            if not isinstance(dtype, str):
                raise ProtoError("InvalidArgument", "dtype must be a string")
            if dtype not in DTYPE_INFO:
                raise ProtoError("UnsupportedDtype",
                                 f"unsupported dtype: {dtype}")
            shape = _shape_list(req.get("shape"))
            torch = _load_torch()
            dt = _torch_dtype(dtype)
            device = _device_of(torch, req.get("device", "cpu"))
            try:
                fn = torch.zeros if op == "zeros" else torch.ones
                tensor = fn(shape, dtype=dt, device=device)
            except ProtoError:
                raise
            except Exception as exc:
                raise ProtoError("BackendUnavailable",
                                 f"cannot allocate tensor: {_clean_message(exc)}")
            return {"ok": True, "result": self._store_tensor(tensor)}, b""

        if op == "tensor_info":
            return {"ok": True, "result": self._info(self._get_tensor(req))}, b""

        if op == "tensor_to_list":
            obj = self._get_tensor(req)
            try:
                data = obj["tensor"].detach().cpu().tolist()
            except Exception as exc:
                raise ProtoError("InternalError",
                                 f"cannot convert tensor: {_clean_message(exc)}")
            return {"ok": True, "result": {"data": data}}, b""

        if op == "tensor_close":
            obj = self._get_tensor(req)
            del self.tensors[obj["handle"]]
            return {"ok": True, "result": True}, b""

        if op in ("add", "sub", "mul"):
            a = self._get_tensor(req, "a")
            b = self._get_tensor(req, "b")
            ta, tb = a["tensor"], b["tensor"]
            if list(ta.shape) != list(tb.shape):
                raise ProtoError("ShapeMismatch", "shape mismatch")
            if a["dtype"] != b["dtype"]:
                raise ProtoError("InvalidArgument", "dtype mismatch")
            try:
                if op == "add":
                    out = ta + tb
                elif op == "sub":
                    out = ta - tb
                else:
                    out = ta * tb
            except Exception as exc:
                raise ProtoError("UnsupportedDtype",
                                 f"{op} failed for {a['dtype']}: {_clean_message(exc)}")
            return {"ok": True, "result": self._store_tensor(out)}, b""

        if op == "matmul":
            a = self._get_tensor(req, "a")
            b = self._get_tensor(req, "b")
            ta, tb = a["tensor"], b["tensor"]
            if len(ta.shape) != 2 or len(tb.shape) != 2:
                raise ProtoError("InvalidArgument",
                                 "matmul expects 2D tensors")
            if a["dtype"] != b["dtype"]:
                raise ProtoError("InvalidArgument", "dtype mismatch")
            if ta.shape[1] != tb.shape[0]:
                raise ProtoError("ShapeMismatch",
                                 "matmul inner dimensions differ")
            try:
                out = ta.matmul(tb)
            except Exception as exc:
                raise ProtoError("UnsupportedDtype",
                                 f"matmul failed for {a['dtype']}: {_clean_message(exc)}")
            return {"ok": True, "result": self._store_tensor(out)}, b""

        if op == "relu":
            obj = self._get_tensor(req)
            if not obj["dtype"].startswith("float"):
                raise ProtoError("UnsupportedDtype",
                                 "relu requires a float tensor")
            torch = _load_torch()
            try:
                out = torch.relu(obj["tensor"])
            except Exception as exc:
                raise ProtoError("BackendUnavailable",
                                 f"relu failed: {_clean_message(exc)}")
            return {"ok": True, "result": self._store_tensor(out)}, b""

        if op == "softmax":
            obj = self._get_tensor(req)
            if not obj["dtype"].startswith("float"):
                raise ProtoError("UnsupportedDtype",
                                 "softmax requires a float tensor")
            dim = req.get("dim", -1)
            if not isinstance(dim, int) or isinstance(dim, bool):
                raise ProtoError("InvalidArgument",
                                 "softmax dim must be an integer")
            ndim = len(obj["tensor"].shape)
            if ndim == 0 or dim < -ndim or dim >= ndim:
                raise ProtoError("InvalidArgument",
                                 "softmax dim out of range")
            torch = _load_torch()
            try:
                out = torch.softmax(obj["tensor"], dim=dim)
            except Exception as exc:
                raise ProtoError("BackendUnavailable",
                                 f"softmax failed: {_clean_message(exc)}")
            return {"ok": True, "result": self._store_tensor(out)}, b""

        if op == "reshape":
            obj = self._get_tensor(req)
            shape = _shape_list(req.get("shape"), allow_infer=True)
            try:
                out = obj["tensor"].reshape(shape)
            except Exception as exc:
                raise ProtoError("ShapeMismatch",
                                 f"cannot reshape tensor: {_clean_message(exc)}")
            return {"ok": True, "result": self._store_tensor(out)}, b""

        if op == "model_load":
            return {"ok": True, "result": self._model_load(req)}, b""

        if op == "forward":
            return {"ok": True, "result": self._forward(req)}, b""

        if op == "model_close":
            hid = req.get("handle")
            if not isinstance(hid, int) or isinstance(hid, bool):
                raise ProtoError("InvalidArgument",
                                 "handle must be an integer")
            if hid not in self.models:
                raise ProtoError("UnknownHandle",
                                 f"unknown model handle: {hid}")
            del self.models[hid]
            return {"ok": True, "result": True}, b""

        if op == "shutdown":
            return {"ok": True, "result": "bye"}, b""

        raise ProtoError("UnsupportedOp", f"unknown op: {op}")

    def _doctor(self):
        info = {
            "backend": "unavailable",
            "python": platform.python_version(),
            "torch": None,
            "cuda": False,
            "available": False,
        }
        try:
            torch = _load_torch()
        except ProtoError as exc:
            info["message"] = exc.message
            return info
        info["backend"] = "torch"
        info["torch"] = getattr(torch, "__version__", "unknown")
        try:
            info["cuda"] = bool(torch.cuda.is_available())
        except Exception:
            info["cuda"] = False
        info["available"] = True
        info["message"] = "PyTorch backend is ready"
        return info

    def _model_load(self, req):
        import os

        path = req.get("path")
        if not isinstance(path, str) or not path:
            raise ProtoError("InvalidArgument",
                             "path must be a non-empty string")
        if not os.path.isfile(path):
            raise ProtoError("ModelNotFound", f"model not found: {path}")
        fmt = req.get("format")
        if fmt is None or fmt == "":
            base = os.path.basename(path)
            ext = base.rsplit(".", 1)[-1].lower() if "." in base else ""
            if ext in ("torchscript", "ts"):
                fmt = "torchscript"
            elif ext == "onnx":
                fmt = "onnx"
            else:
                fmt = ext
        if not isinstance(fmt, str):
            raise ProtoError("InvalidArgument", "format must be a string")
        fmt = fmt.lower()
        device_name = req.get("device", "cpu")
        torch = _load_torch()
        if fmt == "torchscript":
            device = _device_of(torch, device_name)
            try:
                model = torch.jit.load(path, map_location=device)
                model.eval()
            except Exception as exc:
                raise ProtoError("InvalidArgument",
                                 f"cannot load TorchScript model: {_clean_message(exc)}")
            obj = {
                "kind": "model",
                "format": "torchscript",
                "backend": "torchscript",
                "model": model,
                "device": _device_name(device),
            }
        elif fmt == "onnx":
            try:
                import onnxruntime
            except Exception as exc:
                raise ProtoError(
                    "BackendUnavailable",
                    "onnxruntime is not installed in the worker Python "
                    f"environment ({_clean_message(exc)})")
            try:
                session = onnxruntime.InferenceSession(path,
                                                       providers=["CPUExecutionProvider"])
                input_name = session.get_inputs()[0].name
            except Exception as exc:
                raise ProtoError("InvalidArgument",
                                 f"cannot load ONNX model: {_clean_message(exc)}")
            obj = {
                "kind": "model",
                "format": "onnx",
                "backend": "onnx",
                "model": session,
                "input_name": input_name,
                "device": "cpu",
            }
        elif fmt == "safetensors":
            raise ProtoError(
                "UnsafeModelFormat",
                "safetensors files store weights only and cannot execute "
                "a model without a model definition")
        else:
            raise ProtoError("UnsafeModelFormat",
                             f"format '{fmt}' is not allowed")
        self._alloc(obj)
        self.models[obj["handle"]] = obj
        return self._info(obj)

    def _forward(self, req):
        model_obj = self._get_model(req)
        input_obj = self._get_tensor(req, "input")
        torch = _load_torch()
        tensor = input_obj["tensor"]
        backend = model_obj.get("backend")
        try:
            if backend == "torchscript":
                out = model_obj["model"](tensor)
            elif backend == "onnx":
                import numpy  # noqa: F401  (needed by onnxruntime)
                arr = tensor.detach().cpu().numpy()
                outputs = model_obj["model"].run(
                    None, {model_obj["input_name"]: arr})
                if not outputs:
                    raise ValueError("model returned no outputs")
                out = torch.as_tensor(outputs[0])
            else:
                raise ValueError("invalid model backend")
        except ProtoError:
            raise
        except Exception as exc:
            raise ProtoError("InternalError",
                             f"forward failed: {_clean_message(exc)}")
        if not isinstance(out, torch.Tensor):
            raise ProtoError("InvalidArgument",
                             "model output is not a tensor")
        return self._store_tensor(out)

    def _cleanup(self):
        self.tensors.clear()
        self.models.clear()



def serve(port):
    runtime = Runtime()
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind((HOST, port))
    server.listen(1)
    actual = server.getsockname()[1]
    # Announce before any optional backend import so the handshake is fast.
    print(f"CPTORCH_READY port={actual}", flush=True)
    try:
        conn, _ = server.accept()
        with conn:
            while True:
                try:
                    req, payload = recv_msg(conn)
                except EOFError:
                    break
                except ProtoError as exc:
                    try:
                        send_msg(conn, {
                            "id": None,
                            "ok": False,
                            "error": {"type": exc.etype,
                                      "message": exc.message},
                        })
                    except OSError:
                        pass
                    break
                except Exception as exc:
                    try:
                        send_msg(conn, {
                            "id": None,
                            "ok": False,
                            "error": {"type": "InternalError",
                                      "message": _clean_message(exc)},
                        })
                    except OSError:
                        pass
                    break
                op = req.get("op")
                req_id = req.get("id")
                try:
                    resp, out_payload = runtime.handle(op, req, payload)
                except ProtoError as exc:
                    resp = {
                        "id": req_id,
                        "ok": False,
                        "error": {"type": exc.etype,
                                  "message": exc.message},
                    }
                    out_payload = b""
                except Exception as exc:
                    resp = {
                        "id": req_id,
                        "ok": False,
                        "error": {"type": "InternalError",
                                  "message": _clean_message(exc)},
                    }
                    out_payload = b""
                else:
                    resp["id"] = req_id
                try:
                    send_msg(conn, resp, out_payload)
                except OSError:
                    break
                if op == "shutdown" and resp.get("ok"):
                    break
    finally:
        runtime._cleanup()
        server.close()
    return 0


def main():
    try:
        port = int(sys.argv[1]) if len(sys.argv) > 1 else 0
        return serve(port)
    except KeyboardInterrupt:
        return 0
    except OSError as exc:
        print(f"cptorch worker: {exc}", file=sys.stderr, flush=True)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
