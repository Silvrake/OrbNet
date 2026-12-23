"""Isolated macOS IPC, subscription and real mixed-port checks. No system proxy changes."""
import http.client
import json
import os
from pathlib import Path
import socket
from subprocess import PIPE, Popen
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

app = Path(sys.argv[1]).resolve()
exe = app / "Contents/MacOS/orbnetd"
profile = b"""proxies: []
proxy-groups:
  - name: TEST
    type: select
    proxies: [REJECT, DIRECT]
rules:
  - MATCH,TEST
"""


class LocalSite(BaseHTTPRequestHandler):
    def do_GET(self):
        body = profile if self.path == "/profile" else b"orbnet-proxy-ok"
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Profile-Update-Interval", "2")
        self.end_headers()
        self.wfile.write(body)


def api(path, data=None, expected=200, console=True):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=8)
    headers = {"Content-Type": "application/json"}
    if console:
        headers["X-OrbNet-Console"] = "1"
    c.request("GET" if data is None else "POST", "/api/clash/" + path,
              None if data is None else json.dumps(data), headers)
    response = c.getresponse()
    body = json.loads(response.read())
    c.close()
    assert response.status == expected, (path, response.status, body.get("last_error"), body.get("error"))
    return body


def proxy_request():
    c = http.client.HTTPConnection("127.0.0.1", mixed, timeout=5)
    c.request("GET", url + "/probe")
    r = c.getresponse()
    assert r.status == 200 and r.read() == b"orbnet-proxy-ok"
    c.close()


def socks_request():
    with socket.create_connection(("127.0.0.1", mixed), timeout=5) as s:
        s.sendall(b"\x05\x01\x00")
        stream = s.makefile("rb")
        assert stream.read(2) == b"\x05\x00"
        s.sendall(b"\x05\x01\x00\x01" + socket.inet_aton("127.0.0.1") +
                  site.server_port.to_bytes(2, "big"))
        reply = stream.read(4)
        assert reply[:2] == b"\x05\x00"
        stream.read({1: 4, 4: 16}[reply[3]] + 2)
        s.sendall(b"GET /probe HTTP/1.0\r\nHost: localhost\r\n\r\n")
        assert stream.read().endswith(b"orbnet-proxy-ok")
        stream.close()


with tempfile.TemporaryDirectory() as home, ThreadingHTTPServer(("127.0.0.1", 0), LocalSite) as site:
    threading.Thread(target=site.serve_forever, daemon=True).start()
    url = "http://127.0.0.1:" + str(site.server_port)
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        mixed = sock.getsockname()[1]
    command = [exe, "--no-tun", "--web-root", app / "Contents/Resources", "--web-port", "0"]
    with Popen(command, env=dict(os.environ, HOME=home), stdin=PIPE, stdout=PIPE, text=True) as p:
        try:
            line = p.stdout.readline()
            assert line.startswith("ORB_CONSOLE "), line
            port = int(line.split()[1])
            api("status", expected=400, console=False)
            initial = api("status")
            assert initial["available"] and not initial["running"] and not initial["system_proxy"]
            api("settings", {"tun_enable": True}, expected=400)
            imported = api("profiles/import", {"kind":"file", "content":profile.decode(), "activate":True})
            assert imported["ok"]
            remote = api("profiles/import", {"kind":"url", "url":url + "/profile", "activate":True})
            assert remote["ok"] and len(remote["profiles"]) == 3
            assert api("profiles/refresh", {"id":remote["active_profile_id"]})["ok"]
            runtime = api("profile")["runtime_yaml"]
            assert "allow-lan: false" in runtime and "PROCESS-NAME,orbnetd,DIRECT" in runtime
            assert "IP-CIDR,100.96.0.0/16,DIRECT" in runtime
            started = api("settings", {"enabled":True, "mixed_port":mixed})
            assert started["running"] and not started["system_proxy"] and started["pid"] > 0
            mixed = started["mixed_port"]
            assert api("select", {"group":"TEST", "name":"DIRECT"})["ok"]
            assert api("proxies")["proxies"]["TEST"]["now"] == "DIRECT"
            proxy_request()
            socks_request()
            assert "connections" in api("connections")
            assert api("settings", {"mode":"direct"})["ok"]
            proxy_request()
            assert not api("settings", {"enabled":False})["running"]
            assert api("settings", {"enabled":True})["running"]
            mixed = api("status")["mixed_port"]
            proxy_request()
        finally:
            p.stdin.close()
            p.wait(timeout=10)
    assert p.returncode == 0
    with socket.socket() as sock:
        assert sock.connect_ex(("127.0.0.1", mixed)) != 0
    site.shutdown()
print("PASS isolated IPC, imports, refresh, mesh bypass, selection, HTTP/SOCKS5, reload, restart and cleanup")
