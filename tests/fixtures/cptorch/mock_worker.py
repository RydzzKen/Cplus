#!/usr/bin/env python3
"""Mock CPTorch worker for tests.

Stdlib only (no torch). Speaks the CPTorch framing protocol over TCP loopback.
"""
from __future__ import annotations

import json
import math
import socket
import struct
import sys

HOST = "127.0.0.1"
HEADER_MAX = 1024 * 1024
PAYLOAD_MAX = 64 * 1024 * 1024
DTYPE_FMT = {
    "float32": ("f", 4),
    "float64": ("d", 8),
    "int64": ("q", 8),
    "bool": ("?", 1),
}


class ProtoError(Exception):
    def __init__(self, etype: str, message: str):
        super().__init__(message)
        self.etype = etype
        self.message = message


def recv_exact(conn: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = conn.recv(n - len(buf))
        if not chunk:
            raise EOFError("connection closed")
        buf.extend(chunk)
    return bytes(buf)


def recv_msg(conn: socket.socket) -> tuple[dict, bytes]:
    header_len = struct.unpack(">I", recv_exact(conn, 4))[0]
    if header_len > HEADER_MAX:
        raise ProtoError("InvalidArgument", "header too large")
    header = json.loads(recv_exact(conn, header_len).decode("utf-8"))
    if not isinstance(header, dict):
        raise ProtoError("InvalidArgument", "header must be an object")
    payload_len = int(header.get("payload_len", 0) or 0)
    if payload_len < 0 or payload_len > PAYLOAD_MAX:
        raise ProtoError("InvalidArgument", "payload_len out of range")
    payload = recv_exact(conn, payload_len) if payload_len else b""
    return header, payload


def send_msg(conn: socket.socket, header: dict, payload: bytes = b"") -> None:
    header = dict(header)
    header["payload_len"] = len(payload)
    body = json.dumps(header, separators=(",", ":")).encode("utf-8")
    conn.sendall(struct.pack(">I", len(body)) + body + payload)


def shape_count(shape) -> int:
    if not isinstance(shape, list):
        raise ProtoError("InvalidArgument", "shape must be a list")
    count = 1
    for d in shape:
        if not isinstance(d, int) or isinstance(d, bool) or d < 0:
            raise ProtoError("InvalidArgument", "shape entries must be non-negative integers")
        count *= d
    return count


class MockRuntime:
    def __init__(self) -> None:
        self.next_id = 1
        self.tensors: dict[int, dict] = {}
        self.models: dict[int, dict] = {}

    def _alloc(self, obj: dict) -> int:
        hid = self.next_id
        self.next_id += 1
        obj["handle"] = hid
        return hid

    def _store(self, kind: str, dtype: str, shape: list, values: list) -> dict:
        obj = {"kind": kind, "dtype": dtype, "shape": list(shape), "values": values}
        self._alloc(obj)
        if kind == "tensor":
            self.tensors[obj["handle"]] = obj
        return obj

    @staticmethod
    def _info(obj: dict) -> dict:
        res = {"handle": obj["handle"], "dtype": obj["dtype"],
               "shape": obj["shape"], "device": "cpu"}
        if obj.get("kind") == "model":
            res["kind"] = "model"
            res["format"] = obj.get("format", "mock")
        return res

    def _tensor(self, req: dict, key: str) -> dict:
        hid = req.get(key)
        if not isinstance(hid, int) or isinstance(hid, bool):
            raise ProtoError("InvalidArgument", f"{key} must be an integer handle")
        obj = self.tensors.get(hid)
        if obj is None:
            raise ProtoError("UnknownHandle", f"unknown tensor handle: {hid}")
        return obj

    def _model(self, req: dict) -> dict:
        hid = req.get("model")
        if not isinstance(hid, int) or isinstance(hid, bool):
            raise ProtoError("InvalidArgument", "model must be an integer handle")
        obj = self.models.get(hid)
        if obj is None:
            raise ProtoError("UnknownHandle", f"unknown model handle: {hid}")
        return obj

    @staticmethod
    def _check_dtype(dtype) -> str:
        if dtype not in DTYPE_FMT:
            raise ProtoError("UnsupportedDtype", f"unsupported dtype: {dtype}")
        return dtype

    @staticmethod
    def _decode(dtype: str, shape: list, payload: bytes) -> list:
        count = shape_count(shape)
        fmt, size = DTYPE_FMT[dtype]
        if len(payload) != count * size:
            raise ProtoError(
                "InvalidArgument",
                f"payload size mismatch: got {len(payload)}, expected {count * size}",
            )
        if count == 0:
            return []
        return list(struct.unpack("<" + fmt * count, payload))

    @staticmethod
    def _nest(flat: list, shape: list):
        if not shape:
            return flat[0]
        if len(shape) == 1:
            return flat[: shape[0]]
        size = 1
        for d in shape[1:]:
            size *= d
        return [MockRuntime._nest(flat[i * size : (i + 1) * size], shape[1:])
                for i in range(shape[0])]

    def handle(self, op: str, req: dict, payload: bytes) -> tuple[dict, bytes]:
        if op == "ping":
            return {"ok": True, "result": "pong"}, b""
        if op == "version":
            return {"ok": True, "result": "0.1.0"}, b""
        if op == "doctor":
            return {"ok": True, "result": {
                "backend": "mock",
                "python": sys.version.split()[0],
                "torch": None,
                "cuda": False,
            }}, b""

        if op == "tensor_create":
            dtype = self._check_dtype(req.get("dtype", "float32"))
            shape = req.get("shape")
            values = self._decode(dtype, shape, payload)
            obj = self._store("tensor", dtype, shape, values)
            return {"ok": True, "result": self._info(obj)}, b""

        if op in ("zeros", "ones"):
            dtype = self._check_dtype(req.get("dtype", "float32"))
            shape = req.get("shape")
            count = shape_count(shape)
            fill = 0 if op == "zeros" else 1
            if dtype == "float32":
                fill = float(fill)
            elif dtype == "bool":
                fill = bool(fill)
            obj = self._store("tensor", dtype, shape, [fill] * count)
            return {"ok": True, "result": self._info(obj)}, b""

        if op == "tensor_info":
            return {"ok": True, "result": self._info(self._tensor(req, "handle"))}, b""

        if op == "tensor_to_list":
            t = self._tensor(req, "handle")
            return {"ok": True, "result": {"data": self._nest(t["values"], t["shape"])}}, b""

        if op == "tensor_close":
            t = self._tensor(req, "handle")
            del self.tensors[t["handle"]]
            return {"ok": True, "result": True}, b""

        if op in ("add", "sub", "mul"):
            a = self._tensor(req, "a")
            b = self._tensor(req, "b")
            if a["shape"] != b["shape"]:
                raise ProtoError("ShapeMismatch", "shape mismatch")
            if a["dtype"] != b["dtype"]:
                raise ProtoError("InvalidArgument", "dtype mismatch")
            if op == "add":
                values = [x + y for x, y in zip(a["values"], b["values"])]
            elif op == "sub":
                values = [x - y for x, y in zip(a["values"], b["values"])]
            else:
                values = [x * y for x, y in zip(a["values"], b["values"])]
            obj = self._store("tensor", a["dtype"], a["shape"], values)
            return {"ok": True, "result": self._info(obj)}, b""

        if op == "matmul":
            a = self._tensor(req, "a")
            b = self._tensor(req, "b")
            if len(a["shape"]) != 2 or len(b["shape"]) != 2:
                raise ProtoError("InvalidArgument", "matmul expects 2D tensors")
            m, k = a["shape"]
            k2, n = b["shape"]
            if k != k2:
                raise ProtoError("ShapeMismatch", "matmul inner dimensions differ")
            av, bv = a["values"], b["values"]
            out = []
            for i in range(m):
                for j in range(n):
                    total = 0.0
                    for p in range(k):
                        total += av[i * k + p] * bv[p * n + j]
                    out.append(total)
            obj = self._store("tensor", a["dtype"], [m, n], out)
            return {"ok": True, "result": self._info(obj)}, b""

        if op == "relu":
            t = self._tensor(req, "handle")
            if not t["dtype"].startswith("float"):
                raise ProtoError("UnsupportedDtype", "relu requires float tensor")
            values = [x if x > 0 else 0.0 for x in t["values"]]
            obj = self._store("tensor", t["dtype"], t["shape"], values)
            return {"ok": True, "result": self._info(obj)}, b""

        if op == "softmax":
            t = self._tensor(req, "handle")
            if not t["dtype"].startswith("float"):
                raise ProtoError("UnsupportedDtype", "softmax requires float tensor")
            if len(t["shape"]) != 1:
                raise ProtoError("InvalidArgument", "mock softmax supports 1D only")
            dim = req.get("dim", -1)
            if dim not in (-1, 0):
                raise ProtoError("InvalidArgument", "mock softmax dim must be 0 or -1")
            mx = max(t["values"]) if t["values"] else 0.0
            exps = [math.exp(x - mx) for x in t["values"]]
            s = sum(exps) or 1.0
            values = [x / s for x in exps]
            obj = self._store("tensor", t["dtype"], t["shape"], values)
            return {"ok": True, "result": self._info(obj)}, b""

        if op == "reshape":
            t = self._tensor(req, "handle")
            shape = req.get("shape")
            if not isinstance(shape, list):
                raise ProtoError("InvalidArgument", "shape must be a list")
            count = len(t["values"])
            neg = [i for i, d in enumerate(shape) if d == -1]
            if len(neg) > 1:
                raise ProtoError("InvalidArgument", "only one -1 dimension allowed")
            if neg:
                known = 1
                for i, d in enumerate(shape):
                    if i == neg[0]:
                        continue
                    if not isinstance(d, int) or isinstance(d, bool) or d < 0:
                        raise ProtoError("InvalidArgument", "shape entries must be non-negative integers")
                    known *= d
                if known == 0 or count % known != 0:
                    raise ProtoError("ShapeMismatch", "cannot infer reshape dimension")
                shape = list(shape)
                shape[neg[0]] = count // known
            elif shape_count(shape) != count:
                raise ProtoError("ShapeMismatch", "reshape element count differs")
            obj = self._store("tensor", t["dtype"], shape, list(t["values"]))
            return {"ok": True, "result": self._info(obj)}, b""

        if op == "model_load":
            path = req.get("path")
            if not isinstance(path, str) or not path:
                raise ProtoError("InvalidArgument", "path must be a non-empty string")
            fmt = req.get("format") or path.rsplit(".", 1)[-1].lower()
            if fmt not in ("mock", "onnx", "safetensors", "torchscript"):
                raise ProtoError("UnsafeModelFormat", f"format '{fmt}' is not allowed")
            if "notfound" in path:
                raise ProtoError("ModelNotFound", f"model not found: {path}")
            obj = {"kind": "model", "dtype": "model", "shape": [], "format": fmt}
            self._alloc(obj)
            self.models[obj["handle"]] = obj
            return {"ok": True, "result": self._info(obj)}, b""

        if op == "forward":
            model = self._model(req)
            inp = self._tensor(req, "input")
            # Mock model: identity, returning a copy handle.
            obj = self._store("tensor", inp["dtype"], inp["shape"], list(inp["values"]))
            obj["model_format"] = model["format"]
            return {"ok": True, "result": self._info(obj)}, b""

        if op == "model_close":
            hid = req.get("handle")
            if not isinstance(hid, int) or isinstance(hid, bool):
                raise ProtoError("InvalidArgument", "handle must be an integer")
            if hid not in self.models:
                raise ProtoError("UnknownHandle", f"unknown model handle: {hid}")
            del self.models[hid]
            return {"ok": True, "result": True}, b""

        if op == "shutdown":
            return {"ok": True, "result": "bye"}, b""

        raise ProtoError("UnsupportedOp", f"unknown op: {op}")

    def _cleanup(self) -> None:
        self.tensors.clear()
        self.models.clear()


def serve(port: int) -> int:
    rt = MockRuntime()
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((HOST, port))
    srv.listen(1)
    actual = srv.getsockname()[1]
    print(f"CPTORCH_MOCK_READY port={actual}", flush=True)
    try:
        conn, _ = srv.accept()
        with conn:
            while True:
                try:
                    req, payload = recv_msg(conn)
                except EOFError:
                    break
                except ProtoError as e:
                    body = {"id": None, "ok": False,
                            "error": {"type": e.etype, "message": e.message}}
                    send_msg(conn, body)
                    break
                except Exception as e:
                    body = {"id": None, "ok": False,
                            "error": {"type": "ProtocolError", "message": str(e)}}
                    send_msg(conn, body)
                    break
                op = req.get("op")
                try:
                    resp, out_payload = rt.handle(op, req, payload)
                except ProtoError as e:
                    resp = {"ok": False,
                            "error": {"type": e.etype, "message": e.message}}
                    out_payload = b""
                except Exception as e:  # protocol boundary
                    resp = {"ok": False,
                            "error": {"type": "InternalError",
                                      "message": f"{type(e).__name__}: {e}"}}
                    out_payload = b""
                resp["id"] = req.get("id")
                send_msg(conn, resp, out_payload)
                if op == "shutdown" and resp.get("ok"):
                    break
    finally:
        rt._cleanup()
        srv.close()
    return 0


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 0
    raise SystemExit(serve(port))
