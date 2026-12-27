#!/usr/bin/env python3
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
"""mirror3d.py DOCROOT CTLFILE ADDR PORT [CERT KEY] -- lab mirror of the update engine run. Serves DOCROOT read-only over plain http on ONE address
(ADDR, the host end of the lab bridge; never 0.0.0.0, never a public or tailnet address) and writes one log line per request to DOCROOT/../mirror.log.
With CERT and KEY (PEM files of the lab CA's leaf, made in the lab and deleted with it) the same port speaks TLS instead of plain http. Two mirrors are two
processes with their own port and their own CTLFILE.
Counters (blobs, requests) start again at 0 whenever the CTLFILE is written (the lab writes it at the start of every boot of a row).
Behaviour is switched at run time by CTLFILE (json, read on every request), keys all optional:
  channel         name of a channels variant: /updates/v1/channels/test.json(.sig) is served from DOCROOT/channels-<name>/test.json(.sig)
  delay_ms        wait before the answer of every blob request
  trickle         blob bodies go out in pieces of this many bytes, 50 ms apart (a window for a power cut inside a download)
  corrupt         list of blob names (hash) whose first body byte is flipped on the way out
  away_after      after this many blob requests have been answered, every later request is dropped without an answer (the mirror went away)
  half_blob       the blob request with this number (1 based, counted from the start of the run) gets half of its body and a closed connection
  status          every request is answered with this http status and no body (a mirror that is up but failing)
  badsig_after    after this many requests (all kinds, counted from the start of the run) every answer for a .sig file carries a changed signature
  badsig_only     with badsig_after: only for these file names (e.g. ["release.json.sig"]); default all .sig files
  rootdir         name of a root chain variant: /updates/v1/root/N.root.json(.sig) is served from DOCROOT/../root-<name>/N.root.json(.sig); without it there is none (404)
"""
import http.server, json, os, sys, time
ROOT = os.path.abspath(sys.argv[1]); CTL = sys.argv[2]; ADDR = sys.argv[3]; PORT = int(sys.argv[4])
LOG = os.path.join(os.path.dirname(ROOT), "mirror.log")
state = {"blobs": 0, "reqs": 0, "stamp": None}
def ctl():
    try:
        st = os.stat(CTL); stamp = (st.st_mtime_ns, st.st_size)
        if stamp != state["stamp"]: state["stamp"] = stamp; state["blobs"] = 0; state["reqs"] = 0
        return json.load(open(CTL))
    except Exception: return {}
def flip_sig(data):
    k = data.find(b'"sig"')
    if k < 0: return data[:-1] + bytes([data[-1] ^ 1]) if data else data
    q = data.find(b'"', data.find(b':', k) + 1) + 1
    b = bytearray(data); b[q] = ord("B") if b[q] == ord("A") else ord("A"); return bytes(b)
class H(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(s, *a): pass
    def note(s, code, size, what=""):
        with open(LOG, "a") as f: f.write("%s %s:%d %s %d %d %s\n" % (time.strftime("%H:%M:%SZ", time.gmtime()), s.client_address[0], PORT, s.path, code, size, what))
    def do_GET(s):
        c = ctl(); p = s.path.split("?")[0]
        isblob = "/blobs/sha256/" in p
        state["reqs"] += 1
        if c.get("status"):
            s.send_response(int(c["status"])); s.send_header("Content-Length", "0"); s.end_headers(); s.note(int(c["status"]), 0, "failing mirror"); return
        if c.get("away_after") is not None and state["blobs"] >= c["away_after"]:
            s.note(0, 0, "dropped (mirror away)"); s.close_connection = True; s.connection.close(); return
        local = p
        ch = c.get("channel")
        if ch and p.startswith("/updates/v1/channels/"): local = "/channels-%s/%s" % (ch, p.split("/")[-1])
        if p.startswith("/updates/v1/root/"):
            local = "/../root-%s/%s" % (c["rootdir"], p.split("/")[-1]) if c.get("rootdir") else "/none"
        full = os.path.normpath(os.path.join(ROOT, local.lstrip("/")))
        inroot = full.startswith(ROOT + os.sep) or (p.startswith("/updates/v1/root/") and os.path.dirname(os.path.dirname(full)) == os.path.dirname(ROOT))
        if not inroot or not os.path.isfile(full):
            s.send_response(404); s.send_header("Content-Length", "0"); s.end_headers(); s.note(404, 0); return
        data = open(full, "rb").read()
        if isblob:
            state["blobs"] += 1
            if c.get("delay_ms"): time.sleep(c["delay_ms"] / 1000.0)
            if os.path.basename(full) in c.get("corrupt", []): data = bytes([data[0] ^ 0xff]) + data[1:]
        what0 = ""
        if p.endswith(".sig") and not isblob:
            late = c.get("badsig_after") is not None and state["reqs"] > c["badsig_after"] and os.path.basename(p) in c.get("badsig_only", [os.path.basename(p)])
            if late: data = flip_sig(data); what0 = "SIGNATURE CHANGED"
        s.send_response(200); s.send_header("Content-Length", str(len(data))); s.send_header("Content-Type", "application/octet-stream"); s.end_headers()
        what = what0
        try:
            if isblob and c.get("half_blob") == state["blobs"]:
                s.wfile.write(data[:len(data) // 2]); s.wfile.flush(); what = "half body, closed"; s.close_connection = True; s.connection.close()
            elif isblob and c.get("trickle"):
                n = int(c["trickle"])
                for i in range(0, len(data), n): s.wfile.write(data[i:i + n]); s.wfile.flush(); time.sleep(0.05)
                what = "trickled"
            else: s.wfile.write(data)
        except Exception as e: what += " error %s" % e
        s.note(200, len(data), what)
import ipaddress
try:
    _ok = ipaddress.ip_address(ADDR) in ipaddress.ip_network("10.77.0.0/24")
except ValueError:
    _ok = False
if not _ok:
    sys.exit("mirror3d: refused to bind %r: only an address of the lab bridge (10.77.0.0/24) is allowed" % ADDR)
srv = http.server.ThreadingHTTPServer((ADDR, PORT), H)
if len(sys.argv) >= 7:
    import ssl
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(sys.argv[5], sys.argv[6]); srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
srv.serve_forever()
