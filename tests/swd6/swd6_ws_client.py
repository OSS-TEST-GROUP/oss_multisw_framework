#!/usr/bin/env python3
"""Minimal RFC 6455 WebSocket client using Python stdlib only.

Supports ws:// and wss:// (optional TLS no-verify) for SWD.6 black-box testing
against rosbridge (:9090) and VISSv3 WebSocket endpoints without external packages.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import socket
import ssl
import struct
import sys
import time
from typing import Optional
from urllib.parse import urlparse


class WebSocketError(RuntimeError):
    """Raised on WebSocket handshake or protocol errors."""


class SimpleWebSocket:
    """Synchronous RFC 6455 client."""

    def __init__(self, url: str, timeout: float = 5.0, insecure_tls: bool = True) -> None:
        self.url = url
        self.timeout = timeout
        self.sock: Optional[socket.socket] = None
        self._buf = bytearray()
        parsed = urlparse(url)
        scheme = parsed.scheme.lower()
        if scheme not in ("ws", "wss"):
            raise WebSocketError(f"Unsupported scheme: {parsed.scheme}")
        host = parsed.hostname or "127.0.0.1"
        port = parsed.port or (443 if scheme == "wss" else 80)
        path = parsed.path or "/"
        if parsed.query:
            path += f"?{parsed.query}"

        raw = socket.create_connection((host, port), timeout=timeout)
        raw.settimeout(timeout)
        if scheme == "wss":
            ctx = ssl.create_default_context()
            if insecure_tls:
                ctx.check_hostname = False
                ctx.verify_mode = ssl.CERT_NONE
            self.sock = ctx.wrap_socket(raw, server_hostname=host)
        else:
            self.sock = raw

        key = base64.b64encode(os.urandom(16)).decode("ascii")
        host_hdr = f"{host}:{port}" if parsed.port else host
        req = (
            f"GET {path} HTTP/1.1\r\n"
            f"Host: {host_hdr}\r\n"
            f"Upgrade: websocket\r\n"
            f"Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            f"Sec-WebSocket-Version: 13\r\n\r\n"
        )
        self.sock.sendall(req.encode("ascii"))

        resp = bytearray()
        while b"\r\n\r\n" not in resp:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise WebSocketError("Connection closed during WebSocket handshake")
            resp.extend(chunk)
            if len(resp) > 65536:
                raise WebSocketError("Handshake response headers too large")

        idx = resp.index(b"\r\n\r\n") + 4
        hdr_bytes = bytes(resp[:idx])
        self._buf.extend(resp[idx:])

        status_line = hdr_bytes.split(b"\r\n", 1)[0].decode("latin-1")
        if " 101 " not in status_line:
            raise WebSocketError(f"Handshake rejected: {status_line}")

        expected_accept = base64.b64encode(
            hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode("ascii")).digest()
        ).decode("ascii")
        hdr_lower = hdr_bytes.decode("latin-1")
        if expected_accept not in hdr_lower:
            raise WebSocketError("Missing/invalid Sec-WebSocket-Accept header")

    def _read_exact(self, n: int) -> bytes:
        assert self.sock is not None
        while len(self._buf) < n:
            chunk = self.sock.recv(max(4096, n - len(self._buf)))
            if not chunk:
                raise WebSocketError("WebSocket connection closed unexpectedly")
            self._buf.extend(chunk)
        out = bytes(self._buf[:n])
        del self._buf[:n]
        return out

    def _send_frame(self, opcode: int, payload: bytes) -> None:
        assert self.sock is not None
        mask = os.urandom(4)
        length = len(payload)
        header = bytearray([0x80 | (opcode & 0x0F)])
        if length < 126:
            header.append(0x80 | length)
        elif length < 65536:
            header.append(0x80 | 126)
            header.extend(struct.pack("!H", length))
        else:
            header.append(0x80 | 127)
            header.extend(struct.pack("!Q", length))
        header.extend(mask)
        masked = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
        self.sock.sendall(bytes(header) + masked)

    def send_text(self, text: str) -> None:
        self._send_frame(0x1, text.encode("utf-8"))

    def recv_text(self, timeout: Optional[float] = None) -> str:
        assert self.sock is not None
        old_to = self.sock.gettimeout()
        if timeout is not None:
            self.sock.settimeout(timeout)
        try:
            fragments: list[bytes] = []
            while True:
                b1, b2 = self._read_exact(2)
                fin = (b1 & 0x80) != 0
                opcode = b1 & 0x0F
                masked = (b2 & 0x80) != 0
                length = b2 & 0x7F
                if length == 126:
                    length = struct.unpack("!H", self._read_exact(2))[0]
                elif length == 127:
                    length = struct.unpack("!Q", self._read_exact(8))[0]
                mask_key = self._read_exact(4) if masked else None
                data = self._read_exact(length)
                if mask_key is not None:
                    data = bytes(b ^ mask_key[i % 4] for i, b in enumerate(data))
                if opcode == 0x8:  # close
                    raise WebSocketError("WebSocket closed by remote peer")
                if opcode == 0x9:  # ping
                    self._send_frame(0xA, data)
                    continue
                if opcode == 0xA:  # pong
                    continue
                if opcode in (0x1, 0x2, 0x0):
                    fragments.append(data)
                    if fin:
                        return b"".join(fragments).decode("utf-8", errors="replace")
                else:
                    raise WebSocketError(f"Unsupported opcode: {opcode}")
        finally:
            if timeout is not None and self.sock is not None:
                self.sock.settimeout(old_to)

    def close(self) -> None:
        if self.sock is not None:
            try:
                self._send_frame(0x8, b"")
            except OSError:
                pass
            try:
                self.sock.close()
            except OSError:
                pass
            self.sock = None

    def __enter__(self) -> "SimpleWebSocket":
        return self

    def __exit__(self, *_exc) -> None:
        self.close()


def wait_for_ws_open(url: str, deadline_sec: float = 15.0) -> SimpleWebSocket:
    """Poll WebSocket URL until handshake succeeds or deadline expires."""
    end = time.monotonic() + deadline_sec
    last_err: Optional[Exception] = None
    while time.monotonic() < end:
        try:
            return SimpleWebSocket(url, timeout=2.0)
        except Exception as exc:  # noqa: BLE001
            last_err = exc
            time.sleep(0.3)
    raise WebSocketError(f"Timed out connecting to {url}: {last_err}")


def _recv_until(ws: SimpleWebSocket, duration: float, max_msgs: int = 0) -> list[str]:
    out: list[str] = []
    end = time.monotonic() + max(0.1, duration)
    while time.monotonic() < end:
        rem = max(0.05, end - time.monotonic())
        try:
            txt = ws.recv_text(timeout=min(0.5, rem))
        except (TimeoutError, socket.timeout, OSError):
            continue
        except WebSocketError as exc:
            print(f"[swd6_ws_client] {exc}", file=sys.stderr)
            break
        out.append(txt)
        print(txt, flush=True)
        if max_msgs > 0 and len(out) >= max_msgs:
            break
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description="SWD.6 minimal WebSocket/rosbridge CLI helper")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_send = sub.add_parser("send", help="Send a JSON text frame (rosbridge or VISSv3 WSS) and print replies")
    p_send.add_argument("--url", required=True, help="WebSocket URL (e.g. ws://127.0.0.1:9090 or wss://127.0.0.1:7444)")
    p_send.add_argument("--payload", required=True, help="JSON payload string")
    p_send.add_argument("--recv-sec", type=float, default=2.0, help="Seconds to collect replies (default: 2.0)")
    p_send.add_argument("--count", type=int, default=1, help="Stop early after receiving N frames (0=wait full recv-sec)")
    p_send.add_argument("--wait-open", type=float, default=5.0, help="Max handshake retry wait in seconds")

    p_sub = sub.add_parser("sub", help="Subscribe to a rosbridge topic and optionally publish a command")
    p_sub.add_argument("--url", default="ws://127.0.0.1:9090", help="rosbridge WS URL")
    p_sub.add_argument("--topic", action="append", required=True, help="Topic to subscribe (repeatable)")
    p_sub.add_argument("--type", dest="types", action="append", default=[], help="Message type matching --topic order")
    p_sub.add_argument("--duration", type=float, default=5.0, help="Total listen duration in seconds")
    p_sub.add_argument("--pub-topic", default=None, help="Optional topic to publish after --pub-delay")
    p_sub.add_argument("--pub-type", default="", help="Optional publish message type")
    p_sub.add_argument("--pub-msg", default="{}", help="JSON message body for --pub-topic")
    p_sub.add_argument("--pub-delay", type=float, default=0.8, help="Delay before publish in seconds")
    p_sub.add_argument("--wait-open", type=float, default=10.0, help="Max handshake retry wait in seconds")

    args = ap.parse_args()
    with wait_for_ws_open(args.url, deadline_sec=args.wait_open) as ws:
        if args.cmd == "send":
            ws.send_text(args.payload)
            _recv_until(ws, duration=args.recv_sec, max_msgs=args.count)
            return 0

        for idx, top in enumerate(args.topic):
            sub_msg: dict[str, object] = {"op": "subscribe", "id": f"cli_sub_{idx}", "topic": top}
            if idx < len(args.types) and args.types[idx]:
                sub_msg["type"] = args.types[idx]
            ws.send_text(json.dumps(sub_msg))

        if args.pub_topic:
            _recv_until(ws, duration=args.pub_delay)
            pub_frame: dict[str, object] = {
                "op": "publish",
                "topic": args.pub_topic,
                "msg": json.loads(args.pub_msg),
            }
            if args.pub_type:
                pub_frame["type"] = args.pub_type
            ws.send_text(json.dumps(pub_frame))
            rem = max(0.2, args.duration - args.pub_delay)
            _recv_until(ws, duration=rem)
        else:
            _recv_until(ws, duration=args.duration)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
