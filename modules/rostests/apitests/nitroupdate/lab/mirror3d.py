#!/usr/bin/env python3
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
"""mirror3d.py DOCROOT CTLFILE ADDR PORT -- lab mirror of the update engine run. Serves DOCROOT read-only over plain http on ONE address
(ADDR, the host end of the lab bridge; never 0.0.0.0, never a public or tailnet address) and writes one log line per request to DOCROOT/../mirror.log.
Behaviour is switched at run time by CTLFILE (json, read on every request), keys all optional:
  channel         name of a channels variant: /updates/v1/channels/test.json(.sig) is served from DOCROOT/channels-<name>/test.json(.sig)
  delay_ms        wait before the answer of every blob request
  trickle         blob bodies go out in pieces of this many bytes, 50 ms apart (a window for a power cut inside a download)
  corrupt         list of blob names (hash) whose first body byte is flipped on the way out
  away_after      after this many blob requests have been answered, every later request is dropped without an answer (the mirror went away)
  half_blob       the blob request with this number (1 based, counted from the start of the run) gets half of its body and a closed connection
"""
import http.server, json, os, sys, time
ROOT = os.path.abspath(sys.argv[1]); CTL = sys.argv[2]; ADDR = sys.argv[3]; PORT = int(sys.argv[4])
LOG = os.path.join(os.path.dirname(ROOT), "mirror.log")
state = {"blobs": 0}
def ctl():
    try: return json.load(open(CTL))
    except Exception: return {}
class H(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(s, *a): pass
    def note(s, code, size, what=""):
        with open(LOG, "a") as f: f.write("%s %s %s %d %d %s\n" % (time.strftime("%H:%M:%SZ", time.gmtime()), s.client_address[0], s.path, code, size, what))
    def do_GET(s):
        c = ctl(); p = s.path.split("?")[0]
        isblob = "/blobs/sha256/" in p
        if c.get("away_after") is not None and state["blobs"] >= c["away_after"]:
            s.note(0, 0, "dropped (mirror away)"); s.close_connection = True; s.connection.close(); return
        local = p
        ch = c.get("channel")
        if ch and p.startswith("/updates/v1/channels/"): local = "/channels-%s/%s" % (ch, p.split("/")[-1])
        full = os.path.normpath(os.path.join(ROOT, local.lstrip("/")))
        if not full.startswith(ROOT + os.sep) or not os.path.isfile(full):
            s.send_response(404); s.send_header("Content-Length", "0"); s.end_headers(); s.note(404, 0); return
        data = open(full, "rb").read()
        if isblob:
            state["blobs"] += 1
            if c.get("delay_ms"): time.sleep(c["delay_ms"] / 1000.0)
            if os.path.basename(full) in c.get("corrupt", []): data = bytes([data[0] ^ 0xff]) + data[1:]
        s.send_response(200); s.send_header("Content-Length", str(len(data))); s.send_header("Content-Type", "application/octet-stream"); s.end_headers()
        what = ""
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
http.server.ThreadingHTTPServer((ADDR, PORT), H).serve_forever()
