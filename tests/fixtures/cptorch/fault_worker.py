#!/usr/bin/env python3
"""Fault-injection CPTorch worker used to test timeouts and crash cleanup.

Behavior is selected with CPTORCH_TEST_MODE. When CPTORCH_TEST_PIDFILE is set,
the worker writes its PID there before doing anything else.
"""
from __future__ import annotations

import json
import os
import socket
import struct
import sys
import time

MODE = os.environ.get("CPTORCH_TEST_MODE", "hang_request")
PIDFILE = os.environ.get("CPTORCH_TEST_PIDFILE")


def _write_pid():
    if not PIDFILE:
        return
    try:
        with open(PIDFILE, "w", encoding="utf-8") as f:
            f.write(str(os.getpid()))
    except OSError:
        pass


def _recv_exact(conn, n):
    buf = bytearray()
    while len(buf) < n:
        chunk = conn.recv(n - len(buf))
        if not chunk:
            raise EOFError("connection closed")
        buf.extend(chunk)
    return bytes(buf)


def _recv_msg(conn):
    hlen = struct.unpack(">I", _recv_exact(conn, 4))[0]
    header = json.loads(_recv_exact(conn, hlen).decode("utf-8"))
    plen = header.get("payload_len", 0) or 0
    if plen:
        _recv_exact(conn, plen)
    return header


def _send_msg(conn, header, payload=b""):
    body_obj = dict(header)
    body_obj["payload_len"] = len(payload)
    body = json.dumps(body_obj, separators=(",", ":")).encode("utf-8")
    conn.sendall(struct.pack(">I", len(body)) + body + payload)


def main():
    _write_pid()
    if MODE == "crash_start":
        print("fatal: synthetic startup failure", file=sys.stderr, flush=True)
        return 7
    if MODE == "hang_start":
        time.sleep(30)
        return 0

    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind(("127.0.0.1", 0))
    server.listen(1)
    print(f"CPTORCH_MOCK_READY port={server.getsockname()[1]}", flush=True)
    try:
        conn, _ = server.accept()
        with conn:
            req = _recv_msg(conn)
            _send_msg(conn, {"id": req.get("id"), "ok": True, "result": "pong"})
            if MODE == "crash_after_ping":
                return 9
            req = _recv_msg(conn)
            op = req.get("op")
            if MODE == "hang_request" or (MODE == "hang_shutdown" and op == "shutdown"):
                time.sleep(30)
            elif MODE == "crash_request":
                return 9
            elif MODE == "wrong_id":
                _send_msg(conn, {"id": 999999, "ok": True, "result": "pong"})
                time.sleep(2)
            elif MODE == "bad_json":
                conn.sendall(struct.pack(">I", 4) + b"{bad")
                time.sleep(2)
            elif MODE == "unsupported_op":
                _send_msg(conn, {
                    "id": req.get("id"),
                    "ok": False,
                    "error": {"type": "UnsupportedOp", "message": "synthetic"},
                })
                time.sleep(2)
            # close_request: return without replying so the peer sees EOF.
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
