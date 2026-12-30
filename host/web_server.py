# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
# For test_webnet.c: a web site on this computer that does what sites do, well and badly, by HTTP and by HTTPS.
#   web_server.py <folder>     makes its certificates there, says on which two ports it is, and goes on until its input ends
import os, socket, ssl, subprocess, sys, threading, time, urllib.parse, zlib

D = sys.argv[1]
os.makedirs(D, exist_ok=True)

def sh(*a, **k):
    subprocess.run(a, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=D, **k)

def conf(name, ca, cn, alt, extra=""):
    open(f"{D}/{name}.cnf", "w").write(f"""[ca]
default_ca = c
[c]
dir = .
database = index-{ca}.txt
new_certs_dir = .
serial = serial-{ca}
default_md = sha256
policy = p
email_in_dn = no
unique_subject = no
x509_extensions = e
[p]
commonName = supplied
organizationName = optional
[e]
{extra or ("subjectAltName = " + alt + chr(10) + "basicConstraints = CA:FALSE")}
""")

def key(name): sh("openssl", "ecparam", "-genkey", "-name", "prime256v1", "-noout", "-out", f"{name}.key")

def signed(name, ca, cn, alt, start="20250101000000Z", end="20400101000000Z", extra="", org="Site of the test"):
    for f, v in ((f"index-{ca}.txt", ""), (f"serial-{ca}", "1000\n")):
        if not os.path.exists(f"{D}/{f}"): open(f"{D}/{f}", "w").write(v)
    key(name); conf(name, ca, cn, alt, extra)
    sh("openssl", "req", "-new", "-key", f"{name}.key", "-subj", f"/O={org}/CN={cn}", "-out", f"{name}.csr")
    sh("openssl", "ca", "-batch", "-notext", "-config", f"{name}.cnf", "-cert", f"{ca}.crt", "-keyfile", f"{ca}.key", "-in", f"{name}.csr", "-out", f"{name}.crt",
       "-startdate", start, "-enddate", end)

def own(name, cn, org):
    key(name)
    sh("openssl", "req", "-new", "-x509", "-key", f"{name}.key", "-subj", f"/O={org}/CN={cn}", "-days", "5000", "-addext", "basicConstraints=critical,CA:TRUE", "-out", f"{name}.crt")

own("root", "Test Root", "Trust of the test")
own("other", "Other Root", "Nobody known")
signed("mid", "root", "Test Middle", "", extra="basicConstraints = critical,CA:TRUE", org="Middle of the test")
signed("good", "mid", "good.test", "DNS:good.test, DNS:*.good.test, DNS:strict.test, DNS:plainback.test, DNS:near.test, DNS:mover.test")
signed("old", "mid", "old.test", "DNS:old.test", "20240101000000Z", "20250601000000Z")
signed("early", "mid", "early.test", "DNS:early.test", "20380101000000Z", "20400101000000Z")
signed("stray", "other", "stray.test", "DNS:stray.test")
own("self", "router", "Router")
def cat(out, *names): open(f"{D}/{out}", "w").write("".join(open(f"{D}/{n}.crt").read() for n in names))
cat("good.pem", "good", "mid"); cat("old.pem", "old", "mid"); cat("early.pem", "early", "mid"); cat("stray.pem", "stray", "other"); cat("self.pem", "self")
cat("more.pem", "good", "mid", "root", "old")          # (more than is needed, one of them run out)
cat("less.pem", "good")                                # (one left out: it can't be followed to its root)

def ctx(pem, k):
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    c.load_cert_chain(f"{D}/{pem}", f"{D}/{k}.key")
    c.set_alpn_protocols(["http/1.1"])
    return c
C = {"good.test": ctx("good.pem", "good"), "old.test": ctx("old.pem", "old"), "early.test": ctx("early.pem", "early"), "stray.test": ctx("stray.pem", "stray"),
     "self.test": ctx("self.pem", "self"), "more.good.test": ctx("more.pem", "good"), "less.good.test": ctx("less.pem", "good")}
t12 = ctx("good.pem", "good"); t12.maximum_version = ssl.TLSVersion.TLSv1_2; C["twelve.good.test"] = t12
rsa = ctx("good.pem", "good"); rsa.minimum_version = ssl.TLSVersion.TLSv1_3; C["thirteen.good.test"] = rsa
def sni(s, name, c): s.context = C.get(name, C["good.test"])
C["good.test"].sni_callback = sni

calls = [0, 0]          # how often each was called

def pattern(n, at=0): return bytes((at + i) * 7 & 255 for i in range(n))

def serve(s, https):
    calls[https] += 1
    who = calls[https]
    try:
        if https:
            s.settimeout(10); s = C["good.test"].wrap_socket(s, server_side=True)
        s.settimeout(30)
        buf = b""; asked = 0
        while True:
            while b"\r\n\r\n" not in buf:
                b = s.recv(65536)
                if not b: return
                buf += b
            head, buf = buf.split(b"\r\n\r\n", 1)
            lines = head.decode("latin-1").split("\r\n"); method, url, _ = lines[0].split(" ")
            H = {l.split(":", 1)[0].lower(): l.split(":", 1)[1].strip() for l in lines[1:]}
            n = int(H.get("content-length", 0))
            while len(buf) < n: buf += s.recv(65536)
            body, buf = buf[:n], buf[n:]
            asked += 1
            path, _, q = url.partition("?"); Q = dict(urllib.parse.parse_qsl(q))
            def say(b, code=200, more="", keep=True):
                s.sendall(f"HTTP/1.1 {code} X\r\nContent-Length: {len(b)}\r\n{more}{'' if keep else 'Connection: close' + chr(13) + chr(10)}\r\n".encode() + b)
            if path == "/hello": say(f"Hello {who} {asked}".encode())
            elif path == "/echo": say(head + b"\r\n\r\n" + body)
            elif path == "/calls": say(f"{calls[0]} {calls[1]}".encode())
            elif path == "/big": say(pattern(int(Q["n"])))
            elif path == "/gz":
                z = zlib.compressobj(9, zlib.DEFLATED, 31); b = pattern(int(Q["n"])); b = z.compress(b) + z.flush()
                s.sendall(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Encoding: gzip\r\n\r\n")
                for i in range(0, len(b), 1000): c = b[i:i + 1000]; s.sendall(b"%x\r\n" % len(c) + c + b"\r\n")
                s.sendall(b"0\r\n\r\n")
            elif path == "/slow":
                s.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\n")
                for i in range(10): time.sleep(0.05); s.sendall(pattern(100, i * 100))
            elif path == "/end": s.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + pattern(5000)); return
            elif path == "/cut": s.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 9000\r\n\r\n" + pattern(5000)); return
            elif path == "/drop": return
            elif path == "/once": say(b"once"); return          # (it doesn't say that it will hang up)
            elif path == "/hang": time.sleep(20); return
            elif path == "/stuck": s.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 90000\r\n\r\n" + pattern(5000)); time.sleep(20); return
            elif path == "/junk": s.sendall(b"220 mail.test ESMTP\r\n"); return
            elif path == "/to": say(b"moved" * int(Q.get("n", 1)), 302, f"Location: {Q['u']}\r\n")
            elif path == "/strict": say(b"ok", 200, "Strict-Transport-Security: max-age=1000; includeSubDomains\r\n")
            elif path == "/loose": say(b"ok", 200, "Strict-Transport-Security: max-age=0\r\n")
            elif path == "/no": say(b"no", 404)
            else: say(b"what?", 404)
    except (OSError, ValueError, ssl.SSLError):
        pass
    finally:
        try: s.close()
        except OSError: pass

def listen(https):
    l = socket.socket(); l.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); l.bind(("127.0.0.1", 0)); l.listen(64)
    def loop():
        while True:
            s, _ = l.accept(); threading.Thread(target=serve, args=(s, https), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start()
    return l.getsockname()[1]
dead = socket.socket(); dead.bind(("127.0.0.1", 0))     # (nobody listens there)
print(listen(0), listen(1), dead.getsockname()[1], flush=True)
sys.stdin.read()
