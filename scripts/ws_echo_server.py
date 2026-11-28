#!/usr/bin/env python3
"""Minimal zero-dependency RFC 6455 WebSocket echo server for ZenRTOS hardware testing."""

import base64
import hashlib
import socket
import struct
import sys

GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def recv_exact(conn: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = conn.recv(n - len(buf))
        if not chunk:
            raise EOFError("peer closed")
        buf.extend(chunk)
    return bytes(buf)


def send_ws_frame(conn: socket.socket, opcode: int, payload: bytes) -> None:
    hdr = bytearray([0x80 | (opcode & 0x0F)])
    n = len(payload)
    if n < 126:
        hdr.append(n)
    else:
        hdr.append(126)
        hdr.extend(struct.pack("!H", n))
    conn.sendall(bytes(hdr) + payload)


def handle_client(conn: socket.socket, addr) -> None:
    print(f"[ws-server] Client connected from {addr[0]}:{addr[1]}", flush=True)
    try:
        req = b""
        while b"\r\n\r\n" not in req and len(req) < 4096:
            chunk = conn.recv(1024)
            if not chunk:
                return
            req += chunk

        sec_key = None
        for line in req.decode("latin1").split("\r\n"):
            if line.lower().startswith("sec-websocket-key:"):
                sec_key = line.split(":", 1)[1].strip()
                break
        if not sec_key:
            conn.sendall(b"HTTP/1.1 400 Bad Request\r\n\r\n")
            return

        accept = base64.b64encode(hashlib.sha1((sec_key + GUID).encode()).digest()).decode()
        resp = (
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Accept: {accept}\r\n\r\n"
        )
        conn.sendall(resp.encode())
        print("[ws-server] HTTP 101 Switching Protocols sent.", flush=True)

        while True:
            b0, b1 = recv_exact(conn, 2)
            opcode = b0 & 0x0F
            masked = (b1 & 0x80) != 0
            plen = b1 & 0x7F
            if plen == 126:
                (plen,) = struct.unpack("!H", recv_exact(conn, 2))
            elif plen == 127:
                (plen,) = struct.unpack("!Q", recv_exact(conn, 8))
            mask = recv_exact(conn, 4) if masked else b""
            data = bytearray(recv_exact(conn, plen))
            if masked:
                for i in range(plen):
                    data[i] ^= mask[i & 3]
            payload = bytes(data)

            if opcode == 0x8:  # Close
                print("[ws-server] Received Close frame.", flush=True)
                send_ws_frame(conn, 0x8, payload[:2])
                break
            elif opcode == 0x9:  # Ping -> Pong
                print(f"[ws-server] Received Ping ({len(payload)} B) -> sending Pong", flush=True)
                send_ws_frame(conn, 0xA, payload)
            elif opcode == 0xA:  # Pong
                print(f"[ws-server] Received Pong ({len(payload)} B)", flush=True)
            elif opcode in (0x1, 0x2):  # Text / Binary -> echo back
                text = payload.decode("utf-8", errors="replace")
                print(f"[ws-server] Echoing opcode={opcode} ({len(payload)} B): {text}", flush=True)
                send_ws_frame(conn, opcode, payload)
    except EOFError:
        print("[ws-server] Client disconnected.", flush=True)
    finally:
        conn.close()


def main() -> None:
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", port))
    srv.listen(4)
    print(f"[ws-server] Listening on ws://0.0.0.0:{port}/ (Ctrl-C to stop)", flush=True)
    try:
        while True:
            conn, addr = srv.accept()
            handle_client(conn, addr)
    except KeyboardInterrupt:
        pass
    finally:
        srv.close()


if __name__ == "__main__":
    main()
