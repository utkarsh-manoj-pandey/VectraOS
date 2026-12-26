# SPDX-License-Identifier: GPL-3.0-or-later
# Veil, the browser. The test build leads every name to servers of our own (VX_SERVERS), so nothing here touches the network.
import base64, gzip, http.server, json, socket, socketserver, ssl, struct, subprocess, tempfile, threading, urllib.parse, zlib

LOG = {}  # host -> requests
PAGES = {}  # (host, path) -> answer: text, bytes, (status, headers, body) or a function of the request


class Req:
    def __init__(self, h, tls):
        self.method, self.path, self.tls = h.command, h.path, tls
        self.host = (h.headers.get("Host") or "").split(":")[0]
        self.head = {k.lower(): v for k, v in h.headers.items()}
        n = int(h.headers.get("Content-Length") or 0)
        self.body = h.rfile.read(n).decode(errors="replace") if n else ""

    def __repr__(self):
        return f"{self.method} {'https' if self.tls else 'http'}://{self.host}{self.path} {self.body}"


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def answer(self):
        r = Req(self, self.server.tls)
        LOG.setdefault(r.host, []).append(r)
        a = PAGES.get((r.host, r.path), PAGES.get((r.host, r.path.split("?")[0]), PAGES.get((r.host, "*"))))
        if callable(a):
            a = a(r)
        if a is None:
            a = (404, {}, "nothing here")
        if not isinstance(a, tuple):
            a = (200, {}, a)
        status, head, body = a
        if isinstance(body, str):
            body = body.encode()
        self.send_response_only(status)
        head = dict(head)
        head.setdefault("Content-Type", "text/html; charset=utf-8")
        cookies = head.pop("Set-Cookie", [])
        for c in [cookies] if isinstance(cookies, str) else cookies:
            self.send_header("Set-Cookie", c)
        if "Transfer-Encoding" not in head:
            head.setdefault("Content-Length", str(len(body)))
        for k, v in head.items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    do_GET = do_POST = do_HEAD = answer

    def log_message(self, *a):
        pass


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    tls = False

    def handle_error(self, request, client):
        pass


def certificates(d):
    """a throw-away authority, a certificate for the names of the tests, one nobody has signed, and one for another name"""

    def ossl(*a):
        subprocess.run(["openssl", *a], cwd=d, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    ec = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes", "-days", "3"]
    ossl(
        "req",
        "-x509",
        *ec,
        "-keyout",
        "ca.key",
        "-out",
        "ca.pem",
        "-subj",
        "/CN=Test authority",
        "-addext",
        "basicConstraints=critical,CA:true",
        "-addext",
        "keyUsage=critical,keyCertSign",
    )
    for name, alt in (
        (
            "good",
            "DNS:*.test,DNS:*.example,DNS:*.other.test,DNS:*.google-analytics.com,DNS:*.duckduckgo.com,DNS:*.doubleclick.net",
        ),
        ("wrong", "DNS:elsewhere.example"),
    ):
        ossl("req", *ec, "-keyout", name + ".key", "-out", name + ".csr", "-subj", "/CN=" + name)
        (d / (name + ".ext")).write_text("subjectAltName=" + alt)
        ossl(
            "x509",
            "-req",
            "-in",
            name + ".csr",
            "-CA",
            "ca.pem",
            "-CAkey",
            "ca.key",
            "-CAcreateserial",
            "-days",
            "3",
            "-extfile",
            name + ".ext",
            "-out",
            name + ".pem",
        )
    ossl(
        "req",
        "-x509",
        *ec,
        "-keyout",
        "own.key",
        "-out",
        "own.pem",
        "-subj",
        "/CN=own.test",
        "-addext",
        "subjectAltName=DNS:own.test",
    )


import pathlib

KEEP = tempfile.TemporaryDirectory(prefix="vx-veil-")
CERTS = pathlib.Path(KEEP.name)
certificates(CERTS)


def context(name):
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    c.maximum_version = ssl.TLSVersion.TLSv1_2
    c.load_cert_chain(CERTS / (name + ".pem"), CERTS / (name + ".key"))
    return c


CTX = {n: context(n) for n in ("good", "own", "wrong")}


def by_name(sock, name, ctx):
    if name and name.startswith("plain"):
        return ssl.ALERT_DESCRIPTION_HANDSHAKE_FAILURE  # a site without encryption
    if name in ("own.test", "wrong.test"):
        sock.context = CTX[name.split(".")[0]]


CTX["good"].sni_callback = by_name
plain, secure = Server(("127.0.0.1", 0), Handler), Server(("127.0.0.1", 0), Handler)


class TlsMixin:
    pass


def get_request():
    s, a = socket.socket.accept(secure.socket)
    s.settimeout(20)
    return s, a


def finish(request, client):  # the handshake happens in the thread of the connection
    try:
        s = CTX["good"].wrap_socket(request, server_side=True)
    except (ssl.SSLError, OSError):
        return
    Handler(s, client, secure)
    try:
        s.close()
    except OSError:
        pass


secure.tls, secure.get_request, secure.finish_request = True, get_request, finish
for s in plain, secure:
    threading.Thread(target=s.serve_forever, daemon=True).start()
ENV = {"VX_SERVERS": f"{plain.server_port},{secure.server_port}", "SSL_CERT_FILE": str(CERTS / "ca.pem")}
COPY = "\nkey ctrl+a\nkey ctrl+c\nclip ~/text"
LINK = "<style>body{margin:0}a.x,button.x,input.x{position:absolute;left:20px;width:300px;height:30px;box-sizing:border-box;margin:0}</style>"  # controls at known places: the page starts 84 below the top of the window


def web(name, args, script, pages, want=None, text=None, check=None, reqs=None, copy=True, **k):
    """text: words the page has to show in the end ("-word": must not); reqs: the requests of a host, as 'METHOD path body' (a list for each host)"""
    for (host, path), a in pages.items():
        assert (host, path) not in PAGES, (host, path)
        PAGES[host, path] = a
    hosts = {h for h, _ in pages}

    def all_checks(home, out):
        if copy and text is not None:
            t = (home / "text").read_text() if (home / "text").exists() else ""
            for w in text:
                if (w[1:] in t) if w[0] == "-" and len(w) > 1 else (w not in t):
                    return f"the page {'should not say' if w[0] == '-' else 'does not say'} {w!r}:\n{t[:1500]}\nrequests: {[r for h in hosts for r in LOG.get(h, [])]}\n{out[-600:]}"
        for h, l in (reqs or {}).items():
            got = [
                f"{r.method} {r.path}{' ' + r.body if r.body else ''}"
                for r in LOG.get(h, [])
                if not r.path.startswith("/favicon")
            ]
            if got != l:
                return f"requests to {h}: {got} instead of {l}\n{out[-600:]}"
        for h in hosts:
            for r in LOG.get(h, []):
                if "vectra" in str(r.head).lower() or "veil" in str(r.head).lower():
                    return f"the name of the system is in a request: {r.head}"
        return check(home, {h: LOG.get(h, []) for h in LOG}) if check else None

    case(
        "veil: " + name,
        "browser",
        args if isinstance(args, list) else [args],
        script + (COPY if copy else ""),
        want=want,
        check=all_checks,
        env=ENV,
        **k,
    )


# ---- addresses, encryption ------------------------------------------------------------------------------------------------------------------------
web(
    "a page over TLS",
    "https://a1.test/",
    "wait 0.8",
    {
        (
            "a1.test",
            "/",
        ): "<title>One</title><h1>Hello</h1><p>first   words<br>second line<ul><li>point</ul><script>document.write('no')</script><noscript>without scripts</noscript>"
    },
    text=["Hello", "first words\nsecond line", "point", "without scripts", "-document"],
    reqs={"a1.test": ["GET /"]},
)
web(
    "an address without https goes to TLS",
    "a2.test/x",
    "wait 0.8",
    {("a2.test", "/x"): lambda r: f"secure {r.tls}"},
    text=["secure True"],
)
web(
    "http becomes https",
    "http://a3.test/",
    "wait 0.8",
    {("a3.test", "/"): lambda r: f"secure {r.tls}"},
    text=["secure True"],
)
web(
    "asks before a site without encryption",
    "http://plain1.test/",
    "wait 1",
    {("plain1.test", "/"): "secret page"},
    text=["No encryption", "plain1.test", "Open it anyway", "-secret"],
    reqs={"plain1.test": []},
)
web(
    "opens it when the user wants it",
    "http://plain2.test/",
    "wait 1\nclick 398 400\nwait 0.8",
    {("plain2.test", "/"): "secret page"},
    text=["secret page"],
    reqs={"plain2.test": ["GET /"]},
)
web(
    "a certificate nobody has signed",
    "https://own.test/",
    "wait 0.8",
    {("own.test", "/"): "secret"},
    text=["This may be somebody else", "own.test", "-secret"],
    check=lambda h, log: None if not [q for q in log.get("own.test", []) if q.path == "/"] else "asked",
)
web(
    "a certificate the user accepts",
    "https://own.test/ok",
    "wait 0.8\nclick 398 376\nwait 0.8",
    {("own.test", "/ok"): "secret page"},
    text=["secret page"],
    check=lambda h, log: None,
)
web(
    "a certificate for another site",
    "https://wrong.test/",
    "wait 0.8",
    {("wrong.test", "/"): "secret"},
    text=["This may be somebody else", "-secret"],
    reqs={"wrong.test": []},
)
web(
    "headers",
    "https://h1.test/",
    "wait 0.8",
    {("h1.test", "/"): "x"},
    copy=False,
    check=lambda h, log: (
        None
        if {k: v for k, v in log["h1.test"][0].head.items()}
        == {
            "host": "h1.test",
            "user-agent": "Mozilla/5.0 (X11; Linux x86_64)",
            "accept": "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
            "accept-language": "en-US,en;q=0.5",
            "accept-encoding": "gzip",
            "sec-gpc": "1",
            "connection": "keep-alive",
        }
        else str(log["h1.test"][0].head)
    ),
)

# ---- links, history ---------------------------------------------------------------------------------------------------------------------------------
TWO = {
    "/": LINK + "<title>First</title><a class=x style=top:20px href=/two>go</a><p style=padding-top:80px>page one",
    "/two": "<title>Second</title>page two",
}
web(
    "a link",
    "https://l1.test/",
    "wait 0.8\nclick 60 118\nwait 0.6",
    {("l1.test", p): t for p, t in TWO.items()},
    text=["page two"],
    reqs={"l1.test": ["GET /", "GET /two"]},
    check=lambda h, log: (
        None
        if [r.head.get("referer") for r in log["l1.test"] if "favicon" not in r.path] == [None, "https://l1.test/"]
        else str([(r, r.head) for r in log["l1.test"]])
    ),
)
web(
    "back does not load again",
    "https://l2.test/",
    "wait 0.8\nclick 60 118\nwait 0.6\nkey alt+left\nwait 0.3",
    {("l2.test", p): t for p, t in TWO.items()},
    text=["page one"],
    reqs={"l2.test": ["GET /", "GET /two"]},
)
web(
    "forward",
    "https://l3.test/",
    "wait 0.8\nclick 60 118\nwait 0.6\nkey alt+left\nwait 0.2\nkey alt+right\nwait 0.3",
    {("l3.test", p): t for p, t in TWO.items()},
    text=["page two"],
)
web(
    "reload",
    "https://l4.test/",
    "wait 0.8\nkey f5\nwait 0.6",
    {("l4.test", "/"): lambda r: f"visit {sum(q.path == '/' for q in LOG['l4.test'])}"},
    text=["visit 2"],
)
web(
    "no referer for another site, marks are removed",
    "https://l5.test/",
    "wait 0.8\nclick 60 118\nwait 0.6",
    {
        ("l5.test", "/"): LINK
        + "<a class=x style=top:20px href='https://two.example/p?id=5&utm_source=x&fbclid=abc&b=1#here'>go</a>",
        ("two.example", "/p"): lambda r: f"[{r.path}] from {r.head.get('referer')}",
    },
    text=["[/p?id=5&b=1] from None"],
)
web(
    "counting links lead to their goal",
    "https://l6.test/",
    "wait 0.8\nclick 60 118\nwait 0.6",
    {
        ("l6.test", "/"): LINK
        + "<a class=x style=top:20px href='https://www.google.com/url?q=https%3A%2F%2Fthree.example%2Fgoal&sa=t'>go</a>",
        ("three.example", "/goal"): "the goal",
        ("www.google.com", "*"): "counted",
    },
    text=["the goal"],
    reqs={"www.google.com": []},
)
web(
    "redirections",
    "https://r1.test/",
    "wait 1",
    {
        ("r1.test", "/"): (302, {"Location": "/a?x=1"}, ""),
        ("r1.test", "/a"): (301, {"Location": "https://r2.example/b"}, ""),
        ("r2.example", "/b"): (307, {"Location": "c"}, ""),
        ("r2.example", "/c"): "the end",
    },
    text=["the end"],
    reqs={"r1.test": ["GET /", "GET /a?x=1"], "r2.example": ["GET /b", "GET /c"]},
)
web(
    "a circle of redirections",
    "https://r3.test/",
    "wait 1.6",
    {("r3.test", "*"): (302, {"Location": "/again"}, "")},
    text=["The page cannot be opened", "in a circle"],
)
web(
    "meta refresh",
    "https://r4.test/",
    "wait 1.2",
    {("r4.test", "/"): "<meta http-equiv=refresh content='0; url=/next'>wait", ("r4.test", "/next"): "arrived"},
    text=["arrived"],
)
web(
    "an anchor",
    "https://r5.test/#deep",
    "wait 0.8\nclick 100 300\nwait 0.6",
    {
        (
            "r5.test",
            "/",
        ): "<style>body{margin:0}</style><div style=height:3000px>top</div><a id=deep href=/deep style=display:block;height:700px>x</a>",
        ("r5.test", "/deep"): "found it",
    },
    text=["found it"],
)
web("errors of a server", "https://e1.test/none", "wait 0.8", {("e1.test", "/"): "x"}, text=["nothing here"])
web(
    "an empty error",
    "https://e2.test/none",
    "wait 0.8",
    {("e2.test", "/none"): (404, {}, "")},
    text=["The page cannot be opened", "404"],
)

# ---- forms ---------------------------------------------------------------------------------------------------------------------------------------------
FORM = (
    LINK
    + """<form action=/send %s><input type=hidden name=h value="a&b"><input class=x style=top:20px name=t value=old><input class=x style=top:60px;width:20px;height:20px type=checkbox name=c value=yes>
<input class=x style=top:90px;width:20px;height:20px type=radio name=r value=1 checked><input class=x style=top:90px;left:60px;width:20px;height:20px type=radio name=r value=2><textarea style="position:absolute;top:130px;left:20px;width:300px;height:60px" name=a></textarea>
<select name=s><option value=0>none<option selected value="x y">ex</select><input name=off disabled value=1><input type=password name=p value="ü"><button class=x style=top:220px name=go value=now>Send</button></form>"""
)
KEYS = "wait 0.8\nclick 100 119\nkey ctrl+a\ntype n w\nclick 30 154\nclick 70 184\nclick 100 240\ntype l1\nkey enter\ntype l2\n"
web(
    "a form with GET",
    "https://f1.test/",
    KEYS + "click 100 318\nwait 0.6",
    {
        ("f1.test", "/"): FORM % "",
        ("f1.test", "/send"): lambda r: urllib.parse.unquote_plus(r.path).replace("\r\n", "~"),
    },
    text=["/send?h=a&b&t=n w&c=yes&r=2&a=l1~l2&s=x y&p=ü&go=now"],
)
web(
    "a form with POST",
    "https://f2.test/",
    KEYS + "click 100 318\nwait 0.6",
    {
        ("f2.test", "/"): FORM % "method=post",
        ("f2.test", "/send"): lambda r: (
            f"{r.method} {r.path} {json.dumps(urllib.parse.parse_qsl(r.body, True))} {r.head['content-type']} {r.head.get('origin')}"
        ),
    },
    text=[
        'POST /send [["h", "a&b"], ["t", "n w"], ["c", "yes"], ["r", "2"], ["a", "l1\\r\\nl2"], ["s", "x y"], ["p", "\\u00fc"], ["go", "now"]] application/x-www-form-urlencoded https://f2.test'
    ],
)
web(
    "a form in parts",
    "https://f8.test/",
    "wait 0.8\nclick 100 118\nwait 0.6",
    {
        ("f8.test", "/"): LINK
        + "<form action=/send method=post enctype=multipart/form-data><input type=hidden name='a\"b' value='x &amp; y'><textarea name=t style=display:none>one\ntwo</textarea><input type=checkbox checked name=c style=display:none><button class=x style=top:20px name=go value=now>go</button></form>",
        ("f8.test", "/send"): lambda r: (
            f"[{r.head['content-type'].split(';')[0]}] "
            + json.dumps(
                [p.split("\r\n\r\n") for p in r.body.split("--" + r.head["content-type"].split("boundary=")[1])]
            )
        ),
    },
    text=[
        '[multipart/form-data] ["", ["\\r\\nContent-Disposition: form-data; name=\\"a%22b\\"", "x & y\\r\\n"]'.replace(
            "] [", "] [["
        ).replace('[[""', '[[""]'),
        '"one\\r\\ntwo\\r\\n"',
        '"on\\r\\n"',
        '"now\\r\\n"',
        '["--\\r\\n"]]',
    ],
)
web(
    "fields are checked first",
    "https://f9.test/",
    "wait 0.8\nclick 100 118\nwait 0.2\ntype me\nclick 100 118\nwait 0.2\ntype @x.test\nclick 100 118\nwait 0.6",
    {
        ("f9.test", "/"): LINK
        + "<form action=/find><button class=x style=top:20px>go</button><input class=x style=top:60px type=email name=q required></form>",
        ("f9.test", "/find"): lambda r: r.path,
    },
    text=["/find?q=me%40x.test"],
    reqs={"f9.test": ["GET /", "GET /find?q=me%40x.test"]},
)
web(
    "enter sends a form",
    "https://f3.test/",
    "wait 0.8\nclick 100 119\ntype cats\nkey enter\nwait 0.6",
    {
        ("f3.test", "/"): LINK + "<form action=/find><input class=x style=top:20px name=q></form>",
        ("f3.test", "/find"): lambda r: r.path,
    },
    text=["/find?q=cats"],
)
web(
    "a missing field",
    "https://f4.test/",
    "wait 0.8\nclick 100 158\nwait 0.4",
    {
        ("f4.test", "/"): LINK
        + "<form action=/find><input class=x style=top:20px name=q required><button class=x style=top:60px>go</button></form>"
    },
    text=[],
    reqs={"f4.test": ["GET /"]},
)
web(
    "a label ticks its box",
    "https://f5.test/",
    "wait 0.8\nclick 60 118\nclick 100 158\nwait 0.6",
    {
        ("f5.test", "/"): LINK
        + "<form action=/find><label style='position:absolute;top:20px;left:20px;width:200px;height:30px'>yes <input type=checkbox name=c></label><button class=x style=top:60px>go</button></form>",
        ("f5.test", "/find"): lambda r: r.path,
    },
    text=["/find?c=on"],
)
web(
    "a list to choose from",
    "https://f6.test/",
    "wait 0.8\nclick 100 118\nwait 0.2\nkey down\nkey down\nkey enter\nwait 0.2\nclick 100 158\nwait 0.6",
    {
        ("f6.test", "/"): LINK
        + "<form action=/find><select style='position:absolute;top:20px;left:20px;width:200px;height:30px' name=s><option>one<option>two<option>three</select><button class=x style=top:60px>go</button></form>",
        ("f6.test", "/find"): lambda r: r.path,
    },
    text=["/find?s=three"],
)
web(
    "POST with a redirection",
    "https://f7.test/",
    "wait 0.8\nclick 100 118\nwait 0.8",
    {
        ("f7.test", "/"): LINK
        + "<form action=/p method=post><button class=x style=top:20px name=a value=1>go</button></form>",
        ("f7.test", "/p"): (303, {"Location": "/done"}, ""),
        ("f7.test", "/done"): lambda r: r.method + " done",
    },
    text=["GET done"],
    reqs={"f7.test": ["GET /", "POST /p a=1", "GET /done"]},
)

# ---- cookies -------------------------------------------------------------------------------------------------------------------------------------------
crumbs = lambda r: f"<a class=x style=top:20px href=/2>n</a>{LINK}<p style=padding-top:80px>[{r.head.get('cookie')}]"
web(
    "cookies come back",
    "https://c1.test/",
    "wait 0.8\nclick 60 118\nwait 0.6",
    {
        ("c1.test", "/"): (
            200,
            {
                "Set-Cookie": [
                    "a=1; Path=/; Secure; HttpOnly; SameSite=Lax",
                    "b=2; Max-Age=100",
                    "gone=1; Max-Age=0",
                    "old=1; Expires=Wed, 01 Jan 2020 00:00:00 GMT",
                    "deep=1; Path=/other",
                    "alien=1; Domain=c9.test",
                ]
            },
            LINK + "<a class=x style=top:20px href=/2>n</a>",
        ),
        ("c1.test", "/2"): crumbs,
    },
    text=["[a=1; b=2]"],
)
web(
    "cookies of other sites are not kept",
    "https://c2.test/",
    "wait 0.9\nclick 60 118\nwait 0.6",
    {
        ("c2.test", "/"): LINK
        + "<a class=x style=top:20px href=/2>n</a><img width=30 height=30 src=https://pics.example/p.svg><link rel=stylesheet href=https://pics.example/s.css>",
        ("c2.test", "/2"): LINK + "<img width=30 height=30 src=https://pics.example/q.svg>second",
        ("pics.example", "/p.svg"): (
            200,
            {"Set-Cookie": "spy=1; SameSite=None; Secure", "Content-Type": "image/svg+xml"},
            "<svg xmlns='http://www.w3.org/2000/svg' width='9' height='9'/>",
        ),
        ("pics.example", "/q.svg"): (
            200,
            {"Content-Type": "image/svg+xml"},
            "<svg xmlns='http://www.w3.org/2000/svg' width='9' height='9'/>",
        ),
        ("pics.example", "/s.css"): (200, {"Content-Type": "text/css", "Set-Cookie": "spy2=1"}, "b{}"),
    },
    text=["second"],
    check=lambda h, log: (
        None
        if len(log["pics.example"]) == 3
        and not any("cookie" in r.head or "referer" in r.head for r in log["pics.example"])
        else str([(r, r.head) for r in log["pics.example"]])
    ),
)
web(
    "nothing stays on the disk",
    "https://c3.test/",
    "wait 0.8",
    {("c3.test", "/"): (200, {"Set-Cookie": "id=77; Max-Age=99999"}, "remember me")},
    text=["remember me"],
    check=lambda h, log: (
        None
        if sorted(str(p.relative_to(h)) for p in h.rglob("*") if p.is_file())
        in ([".config/aura/settings.conf", "out.png", "text"], [".config/aura/settings.conf", "text"])
        else str(sorted(str(p.relative_to(h)) for p in h.rglob("*") if p.is_file()))
    ),
)

# ---- trackers ---------------------------------------------------------------------------------------------------------------------------------------------
SPY = """<p>the news</p><img src=https://www.google-analytics.com/collect?x=1 width=40 height=40><link rel=stylesheet href=https://stats.g.doubleclick.net/a.css><img src=/one.png width=1 height=1><img src=/none.png style=display:none><iframe src=https://t2.test/frame></iframe><div class=ad-slot>Buy now</div>"""
web(
    "trackers are never asked",
    "https://t1.test/",
    "wait 1",
    {
        ("t1.test", "/"): SPY,
        ("t2.test", "/frame"): "x",
        ("www.google-analytics.com", "*"): "x",
        ("stats.g.doubleclick.net", "*"): "x",
    },
    text=["the news", "-Buy now"],
    reqs={"t1.test": ["GET /"], "t2.test": [], "www.google-analytics.com": [], "stats.g.doubleclick.net": []},
)
web(
    "blocking can be switched off",
    "https://t3.test/",
    "wait 1",
    {
        (
            "t3.test",
            "/",
        ): "<p>the news</p><img src=https://ssl.google-analytics.com/c.gif width=40 height=40><div class=ad-slot>Buy now</div>",
        ("ssl.google-analytics.com", "*"): "x",
    },
    conf="anim=0\nui_sounds=0\ntracker_block=0\n",
    text=["the news", "Buy now"],
    reqs={"ssl.google-analytics.com": ["GET /c.gif"]},
)
web(
    "a page from the web cannot reach the own network",
    "https://n1.test/",
    "wait 1\nclick 60 118\nwait 0.5",
    {
        ("n1.test", "/"): LINK
        + "<img src=http://router.lan/admin?reboot=1 width=50 height=50><link rel=stylesheet href=http://192.168.1.1/x.css><form action=http://nas.local/wipe method=post><button class=x style=top:20px>go</button></form>",
        ("router.lan", "*"): "x",
        ("192.168.1.1", "*"): "x",
        ("nas.local", "*"): "x",
    },
    copy=False,
    reqs={"router.lan": [], "192.168.1.1": [], "nas.local": []},
)
web(
    "a page from the web cannot open files",
    "https://n2.test/",
    "wait 0.8\nclick 60 118\nwait 0.4",
    {("n2.test", "/"): LINK + "<a class=x style=top:20px href=file:///etc/passwd>go</a><p style=padding-top:80px>stay"},
    text=["stay", "-root:"],
)
web(
    "nor run the commands of Veil",
    "https://n3.test/",
    "wait 0.8\nclick 60 118\nwait 0.4",
    {("n3.test", "/"): LINK + "<a class=x style=top:20px href='veil:forget'>go</a><p style=padding-top:80px>stay"},
    text=["stay"],
)

# ---- downloads ----------------------------------------------------------------------------------------------------------------------------------------------
BLOB = bytes(range(256)) * 300
web(
    "a download",
    "https://d1.test/",
    "wait 0.8\nclick 60 118\nwait 0.9\nkey esc\nwait 0.1",
    {
        ("d1.test", "/"): LINK + "<a class=x style=top:20px href=/f>go</a><p style=padding-top:80px>stay",
        ("d1.test", "/f"): (
            200,
            {"Content-Type": "application/octet-stream", "Content-Disposition": 'attachment; filename="data.bin"'},
            BLOB,
        ),
    },
    want={"Downloads/data.bin": BLOB, "Downloads/data.bin.part": None},
    text=["stay"],
)
web(
    "a download with a wicked name",
    "https://d2.test/get",
    "wait 1",
    {
        ("d2.test", "/get"): (
            200,
            {"Content-Type": "application/zip", "Content-Disposition": 'attachment; filename="../../.profile"'},
            BLOB,
        )
    },
    want={".profile": None, "Downloads/_._.._.profile": BLOB},
    copy=False,
)
web(
    "a download keeps files of the same name",
    ["https://d3.test/a/x.zip", "https://d3.test/b/x.zip"],
    "wait 1.2",
    {
        ("d3.test", "/a/x.zip"): (200, {"Content-Type": "application/zip"}, b"one"),
        ("d3.test", "/b/x.zip"): (200, {"Content-Type": "application/zip"}, b"two"),
    },
    copy=False,
    check=lambda h, log: (
        None
        if sorted(p.read_bytes() for p in (h / "Downloads").iterdir()) == [b"one", b"two"]
        else str([(p.name, p.read_bytes()) for p in (h / "Downloads").iterdir()])
    ),
)
web(
    "saving a page",
    "https://d4.test/",
    "wait 0.8\nkey ctrl+s\nwait 0.2",
    {("d4.test", "/"): "<title>My / page</title>text"},
    want={"Downloads/My - page.html": "<title>My / page</title>text"},
    copy=False,
)


# ---- what servers send --------------------------------------------------------------------------------------------------------------------------------------------
def chunks(b, n=1000):
    return b"".join(b"%x\r\n%s\r\n" % (len(b[i : i + n]), b[i : i + n]) for i in range(0, len(b), n)) + b"0\r\n\r\n"


LONG = "<p>" + "many words " * 3000 + "<p>the last"
web(
    "gzip",
    "https://s1.test/",
    "wait 0.8",
    {("s1.test", "/"): (200, {"Content-Encoding": "gzip"}, gzip.compress(LONG.encode()))},
    text=["the last"],
)
web(
    "deflate",
    "https://s2.test/",
    "wait 0.8",
    {("s2.test", "/"): (200, {"Content-Encoding": "deflate"}, zlib.compress(LONG.encode()))},
    text=["the last"],
)
web(
    "in pieces",
    "https://s3.test/",
    "wait 0.8",
    {("s3.test", "/"): (200, {"Transfer-Encoding": "chunked"}, chunks(LONG.encode()))},
    text=["the last"],
)
web(
    "in compressed pieces",
    "https://s4.test/",
    "wait 0.8",
    {
        ("s4.test", "/"): (
            200,
            {"Transfer-Encoding": "chunked", "Content-Encoding": "gzip"},
            chunks(gzip.compress(LONG.encode()), 77),
        )
    },
    text=["the last"],
)
web(
    "latin 1",
    "https://s5.test/",
    "wait 0.8",
    {
        ("s5.test", "/"): (
            200,
            {"Content-Type": "text/html; charset=iso-8859-1"},
            "Grüße für 5 €".replace("€", "\x80").encode("latin1"),
        )
    },
    text=["Grüße für 5 €"],
)
web(
    "a charset in the page",
    "https://s6.test/",
    "wait 0.8",
    {("s6.test", "/"): (200, {"Content-Type": "text/html"}, "<meta charset=windows-1251>Привет".encode("cp1251"))},
    text=["Привет"],
)
web(
    "UTF-16",
    "https://s7.test/",
    "wait 0.8",
    {("s7.test", "/"): (200, {"Content-Type": "text/html"}, "\ufeffsixteen ω".encode("utf-16-le"))},
    text=["sixteen ω"],
)
web(
    "plain text",
    "https://s8.test/a.txt",
    "wait 0.8",
    {("s8.test", "/a.txt"): (200, {"Content-Type": "text/plain"}, "<b>not bold</b>\n  kept   spaces")},
    text=["<b>not bold</b>\n  kept   spaces"],
)
web(
    "json",
    "https://s9.test/x",
    "wait 0.8",
    {("s9.test", "/x"): (200, {"Content-Type": "application/json"}, '{"a": [1, 2]}')},
    text=['{"a": [1, 2]}'],
)
web(
    "bombs do not fill the memory",
    "https://s10.test/",
    "wait 1.5",
    {("s10.test", "/"): (200, {"Content-Encoding": "gzip"}, gzip.compress(b"\0" * (300 << 20), 1))},
    text=["The page cannot be opened", "too large"],
)
web(
    "a broken stream",
    "https://s11.test/",
    "wait 0.8",
    {("s11.test", "/"): (200, {"Content-Encoding": "gzip"}, gzip.compress(LONG.encode())[:-900] + b"garbage")},
    copy=False,
)

# ---- the window -------------------------------------------------------------------------------------------------------------------------------------------------------
ARTICLE = (
    "<title>A tale</title><nav>Home About Contact</nav><div class=sidebar>Buy this</div><article><h1>A tale</h1>"
    + "".join(
        f"<p>Paragraph {i} of the tale, with enough words in it to count as the text that a person would like to read in peace.</p>"
        for i in range(12)
    )
    + "</article><footer>Imprint</footer>"
)
web(
    "the reader",
    "https://w1.test/",
    "wait 0.8\nkey ctrl+alt+r\nwait 0.4",
    {("w1.test", "/"): ARTICLE},
    text=["Paragraph 11", "minute", "-Contact", "-Buy this", "-Imprint"],
)
web(
    "find",
    "https://w2.test/",
    "wait 0.8\nkey ctrl+f\ntype paragraph 7\nwait 0.2\nkey esc\nkey ctrl+c\nclip ~/text",
    {("w2.test", "/"): ARTICLE},
    copy=False,
    want={"text": lambda b: None if b.lower() == b"paragraph 7" else repr(b)},
)
web(
    "the source",
    "https://w3.test/",
    "wait 0.8\nkey ctrl+u\nwait 0.3",
    {("w3.test", "/"): "<p>one\n<!-- a remark -->"},
    text=["<!-- a remark -->"],
)
web(
    "tabs",
    ["https://w4.test/1", "https://w4.test/2", "https://w4.test/3"],
    "wait 1\nkey ctrl+tab\nwait 0.1\nkey ctrl+w\nwait 0.2",
    {("w4.test", "/1"): "tab one", ("w4.test", "/2"): "tab two", ("w4.test", "/3"): "tab three"},
    check=lambda h, log: (
        None if (h / "text").read_text().strip() in ("tab one", "tab three") else (h / "text").read_text()
    ),
)
web(
    "a closed tab comes back",
    ["https://w5.test/1", "https://w5.test/2"],
    "wait 1\nkey ctrl+w\nwait 0.1\nkey ctrl+shift+t\nwait 0.8",
    {("w5.test", "/1"): "tab one", ("w5.test", "/2"): "tab two"},
    text=["tab one"],
)
web(
    "the address field searches",
    "about:blank",
    "wait 0.2\nkey ctrl+l\ntype blue whales\nkey enter\nwait 0.9",
    {("html.duckduckgo.com", "*"): lambda r: f"[{r.path}] [{r.body}]"},
    text=["blue"],
)
web(
    "a bookmark",
    "https://w6.test/",
    "wait 0.8\nkey ctrl+d\nwait 0.2",
    {("w6.test", "/"): "<title>Six\tteen</title>x"},
    copy=False,
    want={".config/aura/veil/bookmarks": lambda b: None if b"https://w6.test/\tSix teen\n" in b else repr(b)},
)
web(
    "a style sheet of another server",
    "https://w7.test/",
    "wait 1",
    {
        ("w7.test", "/"): "<link rel=stylesheet href=//cdn.example/s.css><p class=a>shown<p class=b>hidden",
        ("cdn.example", "/s.css"): (200, {"Content-Type": "text/css"}, "@import url(more.css);.a{color:red}"),
        ("cdn.example", "/more.css"): (200, {"Content-Type": "text/css"}, ".b{display:none}"),
    },
    text=["shown", "-hidden"],
    reqs={"cdn.example": ["GET /s.css", "GET /more.css"]},
)
web(
    "back at the same place of a page",
    "https://p1.test/",
    "wait 0.8\nmove 300 300\nkey end\nwait 0.4\nclick 100 600\nwait 0.6\nkey alt+left\nwait 0.4\nclick 100 600\nwait 0.6",
    {
        (
            "p1.test",
            "/",
        ): "<style>body{margin:0}</style><div style=height:3000px>top</div><a href=/two style=display:block;height:200px>x</a>",
        ("p1.test", "/two"): "page two",
    },
    text=["page two"],
)
web(
    "the wheel inside of a box",
    "https://p2.test/",
    "wait 0.8\nmove 100 150\nscroll 40\nwait 0.4\nclick 100 250\nwait 0.6",
    {
        (
            "p2.test",
            "/",
        ): "<style>body{margin:0}</style><div style=height:200px;overflow:auto><div style=height:2000px>top</div><a href=/in style=display:block;height:200px>x</a></div><a href=/out style=display:block;height:3000px>y</a>",
        ("p2.test", "/in"): "inside",
        ("p2.test", "/out"): "outside",
    },
    text=["inside"],
)
web(
    "larger",
    "https://p3.test/",
    "wait 0.8\nkey ctrl+=\nkey ctrl+=\nkey ctrl+=\nkey ctrl+=\nkey ctrl+=\nwait 0.3\nclick 70 184\nwait 0.6",
    {
        ("p3.test", "/"): LINK
        + "<a class=x style=top:20px;height:20px href=/small>a</a><a class=x style=top:40px;height:20px href=/large>b</a>",
        ("p3.test", "/small"): "small",
        ("p3.test", "/large"): "large",
    },
    text=["large"],
)
web(
    "forget everything",
    "https://p4.test/",
    "wait 0.8\nkey ctrl+shift+delete\nwait 0.3\nkey enter\nwait 0.3\nkey ctrl+h\nwait 0.3\nkey ctrl+a\nkey ctrl+c\nclip ~/seen\nkey ctrl+l\ntype p4.test/2\nkey enter\nwait 0.8",
    {
        ("p4.test", "/"): (200, {"Set-Cookie": "who=me; Secure"}, "<title>The first page</title>x"),
        ("p4.test", "/2"): lambda r: f"[{r.head.get('cookie')}]",
    },
    text=["[None]"],
    want={"seen": lambda b: "the history is still there" if b"first page" in b else None},
)
case(
    "veil: a dropped file",
    "browser",
    ["about:blank"],
    "wait 0.2\ndrop ~/it.html\nwait 0.4" + COPY,
    {"it.html": "<p>dropped"},
    {"text": lambda b: None if b.strip() == b"dropped" else repr(b)},
    env=ENV,
)
web(
    "a dropped address",
    "about:blank",
    "wait 0.2\ndrop https://p5.test/\nwait 0.8",
    {("p5.test", "/"): "it is here"},
    text=["it is here"],
)
case(
    "veil: a local file",
    "browser",
    ["~/a b#.html"],
    "wait 0.4" + COPY,
    {"a b#.html": "<p>local", "x.css": ""},
    {"text": lambda b: None if b.strip() == b"local" else repr(b)},
    env=ENV,
)
case(
    "veil: markdown",
    "browser",
    ["~/r.md"],
    "wait 0.4" + COPY,
    {"r.md": "# Title\n\nSome *words* and `code`\n\n- a\n- b\n\n| x | y |\n|---|---|\n| 1 | 2 |\n"},
    {
        "text": lambda b: (
            None
            if all(w in b.decode() for w in ("Title", "Some words and code", "a", "1"))
            and b"*" not in b
            and b"|" not in b
            else repr(b)
        )
    },
    env=ENV,
)
