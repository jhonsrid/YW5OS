#!/usr/bin/env python3
"""
tcptest.py - Host-side TCP/IP test server for yw5os.

Run on the host:  ./tools/tcptest.py
Guest runs:       tcptest

Provides:
  Port 7770 - HTTP test server with endpoints:
    GET /              -> "OK\n"
    GET /size/N        -> N bytes of 'A'
    GET /status/CODE   -> empty response with that HTTP status
    GET /headers       -> echoes request headers back as body
  Port 7771 - TCP echo server (raw, no HTTP)
"""

import http.server
import socketserver
import threading
import socket
import sys

HTTP_PORT = 7770
ECHO_PORT = 7771

class TestHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        print(f"  http: {fmt % args}")

    def do_GET(self):
        path = self.path

        if path == '/':
            self._respond(200, b'OK\n')
        elif path.startswith('/size/'):
            try:
                n = int(path[6:])
            except ValueError:
                self._respond(400, b'bad size\n')
                return
            self._respond(200, b'A' * n)
        elif path.startswith('/status/'):
            try:
                code = int(path[8:])
            except ValueError:
                self._respond(400, b'bad code\n')
                return
            self._respond(code, b'')
        elif path == '/headers':
            body = ''
            for k, v in self.headers.items():
                body += f'{k}: {v}\n'
            self._respond(200, body.encode())
        else:
            self._respond(404, b'not found\n')

    def _respond(self, code, body):
        self.send_response(code)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Connection', 'close')
        self.end_headers()
        self.wfile.write(body)


def echo_server():
    """Simple TCP echo: reads until client closes, echoes everything back."""
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(('0.0.0.0', ECHO_PORT))
    srv.listen(4)
    print(f"  echo: listening on port {ECHO_PORT}")
    while True:
        conn, addr = srv.accept()
        print(f"  echo: connection from {addr}")
        try:
            while True:
                data = conn.recv(4096)
                if not data:
                    break
                conn.sendall(data)
        except Exception:
            pass
        conn.close()


def main():
    print(f"tcptest server: http://0.0.0.0:{HTTP_PORT}, echo://0.0.0.0:{ECHO_PORT}")
    print("  Waiting for guest tests...\n")

    # Start echo server in background thread
    t = threading.Thread(target=echo_server, daemon=True)
    t.start()

    # Run HTTP server in foreground
    with socketserver.TCPServer(('0.0.0.0', HTTP_PORT), TestHandler) as httpd:
        httpd.serve_forever()


if __name__ == '__main__':
    main()
