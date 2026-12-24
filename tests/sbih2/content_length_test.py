#!/usr/bin/env python3
"""
Test of the answer of the SBI HTTP/2 server to a request whose Content-Length header field has an incorrect value (case 1279e15560da).

It starts an NF (the NRF, which needs no database) on a free loopback port and talks to it with a hand-made HTTP/2 client, because the point
under test is what the server does before the NF sees the request: the HTTP/2 library resets the connection when the declared length differs
from the received length, so the NF cannot answer.

Usage: content_length_test.py <path of open5gs-nrfd>
"""
#
# The row of Table 5.2.7.1-1 for 411 Length Required marks the support mandatory (M) for PATCH, POST and PUT. INCORRECT_LENGTH is the
# application error that goes with the status code 411 Length Required.
#
# TS 29.500 V19.7.1 clause 5.2.7.1: “Table 5.2.7.1-1 specifies HTTP status codes per HTTP method which shall be supported on SBI.”
# TS 29.500 V19.7.1 clause 5.2.7.2: “The request is rejected due to incorrect value of a Content-length header field.”
#
# A request with a body past the maximum the server takes is answered 413 Content Too Large with the application error of that status
# code in the table (cases 06fc8968b79c and ec1645ba2297).
#
# TS 29.500 V19.7.1 clause 5.2.7.2: “The request is rejected because the JSON payload size exceeds the allowed maximum size (see clause 6.2 of TS 29.501 [5]).”
#
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time

PREFACE = b"PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n"
checks = 0
failures = 0


def check(cond, what):
    global checks, failures
    checks += 1
    if not cond:
        failures += 1
        print("FAIL: " + what)


def frame(ftype, flags, sid, payload=b""):
    return struct.pack(">I", len(payload))[1:] + bytes([ftype, flags]) + struct.pack(">I", sid) + payload


def literal(name, value):
    """Literal header field without indexing, new name, no Huffman coding"""
    n, v = name.encode(), value.encode()
    return bytes([0x00, len(n)]) + n + bytes([len(v)]) + v


def huffman_digits(data):
    """Decodes a Huffman coded string of decimal digits (RFC 7541 Appendix B), enough for a status code"""
    bits = "".join(format(b, "08b") for b in data)
    out = ""
    while bits:
        if len(bits) >= 5 and int(bits[:5], 2) < 3:
            out += str(int(bits[:5], 2))
            bits = bits[5:]
        elif len(bits) >= 6 and 0x19 <= int(bits[:6], 2) <= 0x1f:
            out += str(int(bits[:6], 2) - 0x19 + 3)
            bits = bits[6:]
        else:
            break
    return int(out)


STATIC_STATUS = {8: 200, 9: 204, 10: 206, 11: 304, 12: 400, 13: 404, 14: 500}


def decode_status(block):
    """The :status of a response: it is the first field of the header block of the library under test"""
    first = block[0]
    if first & 0x80:
        return STATIC_STATUS.get(first & 0x7f)
    if (first & 0xc0) == 0x40 and (first & 0x3f) == 8:
        pos = 1
    elif (first & 0xf0) == 0x00 and (first & 0x0f) == 8:
        pos = 1
    else:
        return None
    huff, length = bool(block[pos] & 0x80), block[pos] & 0x7f
    value = block[pos + 1:pos + 1 + length]
    return huffman_digits(value) if huff else int(value)


class Connection:
    def __init__(self, port):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=5)
        self.sock.sendall(PREFACE + frame(4, 0, 0))
        self.buf = b""
        self.status = {}
        self.body = {}
        self.ended = set()
        self.reset = {}
        self.goaway = None
        self.closed = False
        self.window = {0: 65535}
        self.initial = 65535

    def request(self, sid, method, path, headers=(), body=(), pseudo=None):
        """Sends a request: \\p body is a sequence of DATA frame payloads, the last one ends the stream"""
        block = b""
        for name, value in (pseudo if pseudo is not None else [
                (":method", method), (":scheme", "http"), (":path", path), (":authority", "127.0.0.1")]):
            block += literal(name, value)
        for name, value in headers:
            block += literal(name, value)
        self.sock.sendall(frame(1, 0x4 | (0 if body else 0x1), sid, block))
        for i, chunk in enumerate(body):
            self.sock.sendall(frame(0, 0x1 if i == len(body) - 1 else 0, sid, chunk))

    def wait(self, streams, timeout=5):
        """Reads until each stream of \\p streams has ended, was reset, or the connection is gone"""
        deadline = time.time() + timeout
        while time.time() < deadline and not self.closed:
            if all(s in self.ended or s in self.reset for s in streams) or self.goaway is not None:
                break
            try:
                chunk = self.sock.recv(65536)
            except socket.timeout:
                break
            except OSError:
                self.closed = True
                break
            if not chunk:
                self.closed = True
                break
            self.buf += chunk
            self.parse()

    def parse(self):
        while len(self.buf) >= 9:
            length = int.from_bytes(self.buf[0:3], "big")
            ftype, flags = self.buf[3], self.buf[4]
            sid = int.from_bytes(self.buf[5:9], "big") & 0x7fffffff
            if len(self.buf) < 9 + length:
                return
            payload, self.buf = self.buf[9:9 + length], self.buf[9 + length:]
            if ftype == 4 and not flags & 1:
                for i in range(0, len(payload) - 5, 6):
                    if int.from_bytes(payload[i:i + 2], "big") == 4:
                        self.initial = int.from_bytes(payload[i + 2:i + 6], "big")
                self.sock.sendall(frame(4, 1, 0))
            elif ftype == 8:
                key = sid if sid else 0
                self.window[key] = self.window.get(key, self.initial if sid else 65535) + int.from_bytes(payload[:4], "big")
            elif ftype == 1:
                self.status[sid] = decode_status(payload)
            elif ftype == 0:
                self.body[sid] = self.body.get(sid, b"") + payload
            elif ftype == 3:
                self.reset[sid] = int.from_bytes(payload[:4], "big")
            elif ftype == 7:
                self.goaway = int.from_bytes(payload[4:8], "big")
            if sid and flags & 1 and ftype in (0, 1):
                self.ended.add(sid)

    def read_some(self):
        """Reads what the server has sent, waiting for it up to the timeout of the socket"""
        try:
            chunk = self.sock.recv(65536)
        except socket.timeout:
            self.closed = True
            return
        except OSError:
            self.closed = True
            return
        if not chunk:
            self.closed = True
            return
        self.buf += chunk
        self.parse()

    def send_body(self, sid, total):
        """Sends \\p total bytes of DATA on the stream within the flow control windows of the server, until the stream is answered or reset"""
        chunk = b"x" * 16384
        sent = 0
        self.window.setdefault(sid, self.initial)
        while sent < total and sid not in self.ended and sid not in self.reset and not self.closed and self.goaway is None:
            if self.window[0] < len(chunk) or self.window.get(sid, 0) < len(chunk):
                self.read_some()
                continue
            try:
                self.sock.sendall(frame(0, 0, sid, chunk))
            except OSError:
                self.closed = True
                break
            self.window[0] -= len(chunk)
            self.window[sid] -= len(chunk)
            sent += len(chunk)
            if sent % (64 * len(chunk)) == 0:
                self.sock.setblocking(False)
                try:
                    self.buf += self.sock.recv(65536)
                    self.parse()
                except (BlockingIOError, OSError):
                    pass
                self.sock.settimeout(5)
        return sent

    def problem(self, sid):
        try:
            return json.loads(self.body.get(sid, b""))
        except ValueError:
            return {}

    def close(self):
        self.sock.close()


def exchange(port, method, path, headers=(), body=(), pseudo=None):
    conn = Connection(port)
    conn.request(1, method, path, headers, body, pseudo)
    conn.wait([1])
    conn.close()
    return conn


def is_length_error(conn, sid=1):
    problem = conn.problem(sid)
    return conn.status.get(sid) == 411 and problem.get("status") == 411 and problem.get("cause") == "INCORRECT_LENGTH"


def too_large(conn, sid=1):
    problem = conn.problem(sid)
    return conn.status.get(sid) == 413 and problem.get("status") == 413 and problem.get("cause") == "MAX_JSON_SIZE_EXCEEDED"


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def run(port):
    path = "/nnrf-nfm/v1/subscriptions"
    json_type = [("content-type", "application/json")]
    body = b'{"nfType":"AMF"}'
    size = str(len(body))

    conn = exchange(port, "GET", "/nnrf-nfm/v1/nf-instances")
    check(conn.status.get(1) == 200, "a GET without Content-Length is answered 200, got %r" % conn.status.get(1))

    conn = exchange(port, "POST", path, [("content-length", size)] + json_type, [body])
    check(conn.status.get(1) not in (None, 411), "a POST of the declared length reaches the NF, got %r" % conn.status.get(1))

    conn = exchange(port, "POST", path, [("content-length", "6")] + json_type, [body[:3], body[3:6]])
    check(conn.status.get(1) not in (None, 411), "the length of a body in two DATA frames is their sum, got %r" % conn.status.get(1))

    conn = exchange(port, "POST", path, [("content-length", "3")] + json_type, [body])
    check(is_length_error(conn), "a body longer than the declared length is answered 411 INCORRECT_LENGTH, got %r %r"
          % (conn.status.get(1), conn.problem(1)))

    conn = exchange(port, "POST", path, [("content-length", "99")] + json_type, [body])
    check(is_length_error(conn), "a body shorter than the declared length is answered 411 INCORRECT_LENGTH, got %r %r"
          % (conn.status.get(1), conn.problem(1)))

    conn = exchange(port, "POST", path, [("content-length", "10")] + json_type, [body[:6], body[6:12]])
    check(is_length_error(conn), "the sum of two DATA frames longer than the declared length is answered 411, got %r"
          % conn.status.get(1))

    conn = exchange(port, "POST", path, [("content-length", "5")] + json_type)
    check(is_length_error(conn), "a declared length without any body is answered 411, got %r" % conn.status.get(1))

    conn = exchange(port, "POST", path, [("content-length", "abc")] + json_type, [body])
    check(is_length_error(conn), "a Content-Length that is not a number is answered 411, got %r" % conn.status.get(1))

    conn = exchange(port, "POST", path, [("content-length", size), ("content-length", "3")] + json_type, [body])
    check(is_length_error(conn), "two different Content-Length header fields are answered 411, got %r" % conn.status.get(1))

    conn = exchange(port, "POST", path, [("content-length", size), ("content-length", size)] + json_type, [body])
    check(conn.status.get(1) not in (None, 411), "two equal Content-Length header fields are accepted, got %r" % conn.status.get(1))

    # the answer is on the stream: the connection stays up and the next request on it is served
    conn = Connection(port)
    conn.request(1, "POST", path, [("content-length", "3")] + json_type, [body])
    conn.request(3, "GET", "/nnrf-nfm/v1/nf-instances")
    conn.wait([1, 3])
    check(is_length_error(conn, 1) and conn.status.get(3) == 200 and conn.goaway is None,
          "after a 411 the connection serves the next request, got %r %r goaway %r"
          % (conn.status.get(1), conn.status.get(3), conn.goaway))
    conn.close()

    # what the HTTP/2 library used to refuse before the NF saw it must still not reach the NF as a request without method or path
    conn = exchange(port, "GET", "", pseudo=[(":method", "GET"), (":scheme", "http"), (":authority", "127.0.0.1")])
    check(conn.status.get(1) == 400, "a request without :path is answered 400, got %r" % conn.status.get(1))

    conn = exchange(port, "GET", "", pseudo=[(":scheme", "http"), (":path", "/nnrf-nfm/v1/nf-instances"), (":authority", "127.0.0.1")])
    check(conn.status.get(1) == 400, "a request without :method is answered 400, got %r" % conn.status.get(1))

    conn = exchange(port, "GET", "", pseudo=[(":method", "GET"), (":method", "POST"), (":scheme", "http"),
                                              (":path", "/nnrf-nfm/v1/nf-instances"), (":authority", "127.0.0.1")])
    check(conn.status.get(1) == 400, "a request with two :method is answered 400, got %r" % conn.status.get(1))

    conn = exchange(port, "GET", "", pseudo=[(":method", "GET"), (":scheme", "http"), (":path", "/nnrf-nfm/v1/nf-instances"),
                                              (":path", "/other"), (":authority", "127.0.0.1")])
    check(conn.status.get(1) == 400, "a request with two :path is answered 400, got %r" % conn.status.get(1))

    # a header field without a name, and a name in capitals, which the HTTP/2 library used to refuse
    conn = exchange(port, "GET", "/nnrf-nfm/v1/nf-instances", [("", "x")])
    check(conn.status.get(1) in (None, 200, 400), "a header field without a name does not stop the NF, got %r" % conn.status.get(1))

    conn = exchange(port, "POST", path, [("Content-Length", "3")] + json_type, [body])
    check(is_length_error(conn), "a Content-Length written in capitals is checked as well, got %r" % conn.status.get(1))

    conn = exchange(port, "GET", "/nnrf-nfm/v1/nf-instances")
    check(conn.status.get(1) == 200, "the NF is still serving after the malformed requests, got %r" % conn.status.get(1))

    # a body past the maximum of the server (256 MiB) is answered 413 with the application error of that status code
    conn = Connection(port)
    block = b"".join(literal(n, v) for n, v in [(":method", "POST"), (":scheme", "http"), (":path", path), (":authority", "127.0.0.1")]
                     + json_type)
    conn.sock.sendall(frame(1, 0x4, 1, block))
    conn.send_body(1, 256 * 1024 * 1024 + 64 * 16384)
    conn.wait([1], timeout=10)
    check(too_large(conn), "a body past the maximum is answered 413 MAX_JSON_SIZE_EXCEEDED, got %r %r reset %r"
          % (conn.status.get(1), conn.problem(1), conn.reset.get(1)))
    conn.close()


def main():
    nrfd = sys.argv[1]
    port = free_port()
    with tempfile.TemporaryDirectory() as tmp:
        conf = os.path.join(tmp, "nrf.yaml")
        with open(conf, "w") as f:
            f.write("logger:\n  file:\n    path: %s/nrf.log\nnrf:\n  serving:\n    - plmn_id:\n        mcc: 999\n        mnc: 70\n"
                    "  sbi:\n    server:\n      - address: 127.0.0.1\n        port: %d\n" % (tmp, port))
        proc = subprocess.Popen([nrfd, "-c", conf], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            for _ in range(100):
                try:
                    socket.create_connection(("127.0.0.1", port), timeout=1).close()
                    break
                except OSError:
                    time.sleep(0.1)
            else:
                print("FAIL: the NRF does not listen on port %d" % port)
                return 1
            run(port)
            check(proc.poll() is None, "the NRF is still running at the end")
        finally:
            proc.terminate()
            proc.wait(10)
    print("%d checks, %d failed" % (checks, failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
