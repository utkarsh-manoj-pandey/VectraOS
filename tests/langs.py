#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The full languages inside VectraOS: a real program in each one (threads, files, network, standard library), and the tools that add
packages. pip and npm get their packages from this script, nothing is asked from the internet.

usage: tests/langs.py [system] [scripts] [web] [go] [rust]            needs build/langs.img; every group runs in its own machine"""

import base64, hashlib, http.server, io, json, os, pathlib, re, subprocess, sys, tarfile, tempfile, threading, zipfile
from concurrent.futures import ThreadPoolExecutor

R = pathlib.Path(__file__).resolve().parent.parent
HEAD = r"""
mkdir -p ~/w; cd ~/w
ok() { name=$1; shift; if "$@" > /tmp/o 2>&1; then echo "ok $name"; else echo "BAD $name: $(tail -c 700 /tmp/o)"; fi; }
is() { name=$1; want=$2; shift 2; got=$("$@" 2>/tmp/e); [ "$got" = "$want" ] && echo "ok $name" || echo "BAD $name: '$(echo "$got" | head -c 500)' instead of '$want' $(tail -c 500 /tmp/e)"; }
"""
GROUPS = {}
GROUPS["system"] = r"""
cat > a.c <<'E'
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static long sum;
static void *add(void *a) { for (int i = 0; i < 100000; i++) { pthread_mutex_lock(&m); sum += (long)a; pthread_mutex_unlock(&m); } return NULL; }
int main(void) {
    pthread_t t[4];
    for (long i = 0; i < 4; i++) pthread_create(&t[i], NULL, add, (void *)(i + 1));
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    int s[2]; char b[20] = ""; socketpair(AF_UNIX, SOCK_STREAM, 0, s);
    if (!fork()) { write(s[1], "child", 5); _exit(3); }
    int st; wait(&st); read(s[0], b, 19);
    FILE *f = tmpfile(); fprintf(f, "%.6f", sqrt(2)); rewind(f); double d; fscanf(f, "%lf", &d);
    printf("%ld %s %d %.3f C%ld\n", sum, b, WEXITSTATUS(st), d, __STDC_VERSION__);
}
E
ok "gcc" gcc -O2 -Wall -o a a.c -lm -pthread
is "a C program" "1000000 child 3 1.414 C202311" ./a
ok "gcc, static" gcc -static -O2 -o as a.c -lm
is "a static C program" "1000000 child 3 1.414 C202311" ./as
cat > b.cpp <<'E'
#include <algorithm>
#include <filesystem>
#include <format>
#include <future>
#include <map>
#include <print>
#include <ranges>
#include <regex>
#include <string>
#include <vector>
struct Shape { virtual ~Shape() = default; virtual double area() const = 0; };
struct Square : Shape { double a; explicit Square(double a) : a(a) {} double area() const override { return a * a; } };
int main() {
    auto f = std::async(std::launch::async, [] { std::unique_ptr<Shape> s = std::make_unique<Square>(3); return s->area(); });
    std::map<std::string, int> n;
    std::string t = "the cat and the dog and the bird";
    std::regex w("[a-z]+");
    for (std::sregex_iterator i(t.begin(), t.end(), w), e; i != e; ++i) n[i->str()]++;
    std::string e;
    try { std::vector<int>(3).at(7); } catch (const std::out_of_range &) { e = "caught"; }
    auto v = std::views::iota(1, 11) | std::views::filter([](int x) { return x % 2; }) | std::views::transform([](int x) { return x * x; });
    std::println("{} {} {} {} {}", f.get(), n["the"], e, std::ranges::fold_left(v, 0, std::plus{}), std::filesystem::exists("b.cpp"));
}
E
ok "g++" g++ -std=c++23 -O2 -o b b.cpp
is "a C++ program" "9 3 caught 165 true" ./b
printf 'int two(void) { return 2; }\n' > two.c; printf '#include <stdio.h>\nint two(void);\nint main(void) { printf("%%d\\n", two() * 21); }\n' > main.c
printf 'app: main.o two.o\n\tcc -o $@ $^\n%%.o: %%.c\n\tcc -c -o $@ $<\nclean:\n\trm -f app *.o\n' > Makefile
ok "make" make -s -j4 app; is "a program of two files" "42" ./app
is "make has nothing left to do" "make: 'app' is up to date." make app
ok "git init" git init -q -b main repo; cd repo
git config user.name Ada; git config user.email ada@example.org; echo one > f; git add f; ok "git commit" git commit -qm first
git checkout -qb side; echo two >> f; git commit -qam second; git checkout -q main; echo zero > g; git add g; git commit -qm third
ok "git merge" git merge -q -m joined side; is "git log" "4" sh -c "git log --oneline | wc -l"; is "the merged file" "one two" sh -c "cat f | tr '\n' ' ' | sed 's/ $//'"
ok "git clone" git clone -q . ../copy; cd ..; ok "git fsck" git -C copy fsck --strict
diff -u two.c main.c > d.patch; cp two.c three.c; ok "patch" patch -s three.c d.patch; ok "the patched file" cmp three.c main.c
is "sqlite" "3|60" sqlite3 t.db "create table t(a int); insert into t values (10), (20), (30); select count(*), sum(a) from t;"
printf 'declare -A m=([a]=1 [b]=2); for k in "${!m[@]}"; do ((s += m[$k])); done; [[ "x12" =~ ([0-9]+) ]] && echo "$s ${BASH_REMATCH[1]} ${BASH_VERSINFO[0]}"\n' > x.sh
is "bash" "3 12 5" bash x.sh
"""
GROUPS["scripts"] = r"""
cat > a.pl <<'E'
use strict; use warnings; use JSON::PP; use POSIX qw(floor); use List::Util qw(sum first); use Time::Local;
my %h = map { $_ => length } qw(apple fig banana); my $j = JSON::PP->new->canonical->encode(\%h);
(my $t = "Hello World") =~ s/(\w+) (\w+)/$2 $1/; my $pid = fork // die; if (!$pid) { exit 7 } waitpid $pid, 0;
print "$j $t ", sum(1 .. 10), " ", floor(-1.5), " ", $? >> 8, " ", first { $_ > 3 } (1 .. 9); print "\n";
E
is "Perl" '{"apple":5,"banana":6,"fig":3} World Hello 55 -2 7 4' perl a.pl
cat > a.rb <<'E'
require 'json'; require 'set'; require 'digest'; require 'socket'
Point = Struct.new(:x, :y) do def dist = Math.sqrt(x**2 + y**2) end
s = TCPServer.new('127.0.0.1', 0); t = Thread.new { c = s.accept; c.puts c.gets.upcase; c.close }
c = TCPSocket.new('127.0.0.1', s.addr[1]); c.puts 'over tcp'; r = c.gets.chomp; t.join
puts [JSON.generate({ a: [1, nil] }), Point.new(3, 4).dist, Set[1, 2, 2].size, Digest::SHA256.hexdigest('x')[0, 8], r, (1..5).each_slice(2).to_a.inspect].join(' ')
E
is "Ruby" '{"a":[1,null]} 5.0 2 2d711642 OVER TCP [[1, 2], [3, 4], [5]]' ruby a.rb
mkdir -p gem/lib gem/bin; echo 'module Hallo; def self.word = "from a gem"; end' > gem/lib/hallo.rb; printf '#!/usr/bin/env ruby\nrequire "hallo"\nputs Hallo.word\n' > gem/bin/hallo
cat > gem/hallo.gemspec <<'E'
Gem::Specification.new { |s| s.name = 'hallo'; s.version = '1.0'; s.summary = 'x'; s.authors = ['Ada']; s.license = 'MIT'; s.files = ['lib/hallo.rb']; s.executables = ['hallo'] }
E
ok "gem build" sh -c "chmod +x gem/bin/hallo && cd gem && gem build -q hallo.gemspec"; ok "gem install" gem install -q --local --no-document gem/hallo-1.0.gem; is "a program from a gem" "from a gem" hallo
is "a key pair made by PHP" "ok" php -r '$k = openssl_pkey_new(); openssl_sign("x", $s, $k); echo openssl_verify("x", $s, openssl_pkey_get_details($k)["key"]) === 1 ? "ok" : openssl_error_string();'
cat > a.php <<'E'
<?php
interface HasArea { public function area(): float; }
final class Circle implements HasArea { public function __construct(private readonly float $r) {} public function area(): float { return M_PI * $this->r ** 2; } }
enum Suit: string { case Hearts = 'H'; case Spades = 'S'; }
$k = openssl_random_pseudo_bytes(32); $iv = str_repeat("\0", 16); $c = openssl_encrypt('secret', 'aes-256-cbc', $k, 0, $iv);
echo json_encode(['a' => round((new Circle(1))->area(), 2), 'b' => Suit::from('S')->name, 'c' => mb_strtoupper('größe'), 'd' => openssl_decrypt($c, 'aes-256-cbc', $k, 0, $iv), 'e' => function_exists('curl_init')], JSON_UNESCAPED_UNICODE), "\n";
E
is "PHP" '{"a":3.14,"b":"Spades","c":"GRÖSSE","d":"secret","e":true}' php a.php
printf 'local t = {}; for w in ("one two three"):gmatch("%%a+") do t[#t + 1] = w end; table.sort(t); local co = coroutine.wrap(function() for i = 1, 3 do coroutine.yield(i * i) end end); print(table.concat(t, ","), co() + co() + co(), 7 // 2, math.type(1))\n' > a.lua
is "Lua" "one,three,two	14	3	integer" lua a.lua
cat > a.py <<'E'
import asyncio, ctypes, dataclasses, decimal, hashlib, json, multiprocessing, pathlib, sqlite3, ssl, subprocess, sys, tempfile, threading, zlib
@dataclasses.dataclass
class P: x: int; y: int = 2
async def srv():
    async def h(r, w): w.write((await r.readline()).upper()); await w.drain(); w.close()
    s = await asyncio.start_server(h, '127.0.0.1', 0); r, w = await asyncio.open_connection(*s.sockets[0].getsockname()); w.write(b'async\n'); return (await r.readline()).decode().strip()
def sq(x): return x * x
if __name__ == '__main__':
    with multiprocessing.Pool(2) as p: m = sum(p.map(sq, range(10)))
    db = sqlite3.connect(':memory:'); db.execute('create table t(a)'); db.executemany('insert into t values (?)', [(i,) for i in range(5)])
    match P(1): 
        case P(x=1, y=y): z = y
    print(m, db.execute('select sum(a) from t').fetchone()[0], z, asyncio.run(srv()), decimal.Decimal('0.1') * 3, len(ssl.create_default_context().get_ca_certs()) > 50, subprocess.run(['echo', 'sub'], capture_output=True, text=True).stdout.strip(), ctypes.sizeof(ctypes.c_long), zlib.crc32(b'x'))
E
is "Python" "285 10 2 ASYNC 0.3 True sub 8 2363233923" python3 a.py
is "curses knows the terminal" "256" python3 -c "import curses; curses.setupterm('xterm-256color'); print(curses.tigetnum('colors'))"
is "shutil.copy2" "33261 1000" python3 -c "import os, shutil; open('s', 'w').close(); os.chmod('s', 0o755); os.utime('s', (1000, 1000)); shutil.copy2('s', 'd'); s = os.stat('d'); print(s.st_mode, int(s.st_mtime))"
ok "pip install" pip install -q --disable-pip-version-check --index-url $WEB/simple --trusted-host 10.0.2.2 hallo-vectra; is "a program from pip" "hello from a wheel, 1.0" hallo-vectra
ok "python -m venv" python3 -m venv v; is "nothing from outside in the venv" "no" sh -c "v/bin/python -c 'import hallo_vectra' 2>/dev/null && echo yes || echo no"
ok "pip in the venv" v/bin/pip install -q --disable-pip-version-check --index-url $WEB/simple --trusted-host 10.0.2.2 hallo-vectra; is "a program in the venv" "hello from a wheel, 1.0" v/bin/hallo-vectra
"""
GROUPS["web"] = r"""
cat > a.mjs <<'E'
import http from 'node:http'; import { Worker, isMainThread, parentPort } from 'node:worker_threads'; import { createHash } from 'node:crypto'; import { writeFile, readFile } from 'node:fs/promises'; import { fileURLToPath } from 'node:url';
if (!isMainThread) { let s = 0; for (let i = 0; i < 1e6; i++) s += i; parentPort.postMessage(s); }
else {
  const n = await new Promise((r) => new Worker(fileURLToPath(import.meta.url)).on('message', r));
  const srv = http.createServer((q, a) => a.end(JSON.stringify({ path: q.url }))); await new Promise((r) => srv.listen(0, '127.0.0.1', r));
  const j = await (await fetch(`http://127.0.0.1:${srv.address().port}/x?y=1`)).json(); srv.close();
  await writeFile('n.txt', 'größe'); console.log(n, j.path, createHash('sha256').update('x').digest('hex').slice(0, 8), (await readFile('n.txt', 'utf8')).length, [3, 1, 2].toSorted().join(''), 2n ** 70n);
}
E
is "Node.js" "499999500000 /x?y=1 2d711642 5 123 1180591620717411303424n" node a.mjs
cat > b.ts <<'E'
type Shape = { kind: 'square'; a: number } | { kind: 'circle'; r: number };
const area = (s: Shape): number => { switch (s.kind) { case 'square': return s.a ** 2; case 'circle': return Math.round(Math.PI * s.r ** 2); } };
class Stack<T> { #v: T[] = []; push(x: T): this { this.#v.push(x); return this; } get size(): number { return this.#v.length; } }
console.log(area({ kind: 'square', a: 4 }), area({ kind: 'circle', r: 2 }), new Stack<string>().push('a').push('b').size);
E
ok "tsc" tsc --strict --target es2022 b.ts; is "TypeScript" "16 13 2" node b.js
printf 'const x: number = "text";\n' > c.ts; is "tsc finds a wrong type" "TS2322" sh -c "tsc --noEmit c.ts | grep -o TS2322"
ok "npm install -g" npm install -g --silent --no-fund --no-audit --registry $WEB/npm hallo-vectra; is "a program from npm" "hello from npm" hallo-vectra
mkdir -p p; cd p; ok "npm init" npm init -y --silent; ok "npm install" npm install --silent --no-fund --no-audit --registry $WEB/npm hallo-vectra; is "npx" "hello from npm" npx hallo-vectra; is "require" "42" node -p "require('hallo-vectra').answer"; cd ..
cat > Main.java <<'E'
import com.sun.net.httpserver.HttpServer; import java.net.*; import java.net.http.*; import java.nio.file.*; import java.util.*; import java.util.concurrent.*; import java.util.stream.*;
public class Main {
    sealed interface Shape permits Square, Circle {} record Square(double a) implements Shape {} record Circle(double r) implements Shape {}
    static double area(Shape s) { return switch (s) { case Square q -> q.a() * q.a(); case Circle c -> Math.PI * c.r() * c.r(); }; }
    public static void main(String[] args) throws Exception {
        long n; try (var ex = Executors.newVirtualThreadPerTaskExecutor()) { var f = IntStream.range(0, 1000).mapToObj(i -> ex.submit(() -> { Thread.sleep(5); return i; })).toList(); long s = 0; for (var x : f) s += x.get(); n = s; }
        var srv = HttpServer.create(new InetSocketAddress("127.0.0.1", 0), 0); srv.createContext("/", e -> { var b = "java web".getBytes(); e.sendResponseHeaders(200, b.length); e.getResponseBody().write(b); e.close(); }); srv.start();
        var r = HttpClient.newHttpClient().send(HttpRequest.newBuilder(URI.create("http://127.0.0.1:" + srv.getAddress().getPort())).build(), HttpResponse.BodyHandlers.ofString()); srv.stop(0);
        Files.writeString(Path.of("j.txt"), "one\ntwo\n"); var words = Stream.of("b", "a", "b").collect(Collectors.groupingBy(x -> x, TreeMap::new, Collectors.counting()));
        System.out.printf("%d %s %.2f %s %d %s%n", n, r.body(), area(new Circle(1)) + area(new Square(2)), words, Files.readAllLines(Path.of("j.txt")).size(), String.format("%,d", 1234567));
    }
}
E
ok "javac" javac Main.java; is "Java" "499500 java web 7.14 {a=1, b=2} 2 1,234,567" java Main
cat > T.java <<'E'
void main() throws Exception {
    var f = javax.net.ssl.TrustManagerFactory.getInstance(javax.net.ssl.TrustManagerFactory.getDefaultAlgorithm()); f.init((java.security.KeyStore) null);
    IO.println(((javax.net.ssl.X509TrustManager) f.getTrustManagers()[0]).getAcceptedIssuers().length > 50);
}
E
is "Java knows the certificate authorities" "true" java T.java
printf 'void main() { IO.println("compact " + java.time.LocalDate.of(2024, 2, 29).plusYears(1)); }\n' > S.java; is "a Java file without a class" "compact 2025-02-28" java S.java
printf 'Main-Class: Main\n' > m.txt; ok "jar" jar cfm m.jar m.txt Main*.class; is "a program in a jar" "499500 java web 7.14 {a=1, b=2} 2 1,234,567" java -jar m.jar
"""
GROUPS["go"] = r"""
mkdir -p g; cd g; ok "go mod init" go mod init example.org/hallo
cat > main.go <<'E'
package main

import ("encoding/json"; "errors"; "fmt"; "io"; "net/http"; "net/http/httptest"; "os"; "sort"; "strings"; "sync")

type Shape interface{ Area() float64 }
type Square struct{ A float64 `json:"a"` }

func (s Square) Area() float64 { return s.A * s.A }

func Map[T, U any](v []T, f func(T) U) []U { r := make([]U, 0, len(v)); for _, x := range v { r = append(r, f(x)) }; return r }

func Sum(n int) int { ch := make(chan int); var wg sync.WaitGroup; for i := range n { wg.Go(func() { ch <- i }) }; go func() { wg.Wait(); close(ch) }(); s := 0; for x := range ch { s += x }; return s }

func main() {
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { json.NewEncoder(w).Encode(Square{3}) }))
	defer srv.Close()
	r, err := http.Get(srv.URL); if err != nil { panic(err) }
	b, _ := io.ReadAll(r.Body)
	_, err = os.Open("/nope")
	w := strings.Fields("the quick brown fox"); sort.Strings(w)
	fmt.Println(Sum(1000), strings.TrimSpace(string(b)), Square{4}.Area(), errors.Is(err, os.ErrNotExist), Map([]int{1, 2}, func(x int) string { return fmt.Sprint(x * 2) }), w)
}
E
printf 'package main\n\nimport "testing"\n\nfunc TestSum(t *testing.T) { if Sum(10) != 45 { t.Fatal("wrong") } }\nfunc BenchmarkSum(b *testing.B) { for b.Loop() { Sum(10) } }\n' > main_test.go
is "Go" '499500 {"a":3} 16 true [2 4] [brown fox quick the]' go run .
ok "go vet" go vet .; ok "go test" go test .; ok "go install" go install .; is "a program from go install" '499500 {"a":3} 16 true [2 4] [brown fox quick the]' hallo
"""
GROUPS["rust"] = r"""
cat > a.rs <<'E'
use std::{collections::BTreeMap, io::{Read, Write}, net::{TcpListener, TcpStream}, sync::{mpsc, Arc, Mutex}, thread};
trait Shape { fn area(&self) -> f64; }
struct Square(f64);
impl Shape for Square { fn area(&self) -> f64 { self.0 * self.0 } }
fn main() -> Result<(), Box<dyn std::error::Error>> {
    let n = Arc::new(Mutex::new(0u64));
    let t: Vec<_> = (0..8).map(|i| { let n = Arc::clone(&n); thread::spawn(move || for _ in 0..10_000 { *n.lock().unwrap() += i; }) }).collect();
    for x in t { x.join().unwrap(); }
    let l = TcpListener::bind("127.0.0.1:0")?; let a = l.local_addr()?;
    let s = thread::spawn(move || { let (mut c, _) = l.accept().unwrap(); c.write_all(b"rust tcp").unwrap(); });
    let mut b = String::new(); TcpStream::connect(a)?.read_to_string(&mut b)?; s.join().unwrap();
    let mut w = BTreeMap::new(); for x in "a b a".split(' ') { *w.entry(x).or_insert(0) += 1; }
    let (tx, rx) = mpsc::channel(); thread::scope(|s| for i in 0..4 { let tx = tx.clone(); s.spawn(move || tx.send(i * i).unwrap()); }); drop(tx);
    let v: Vec<Box<dyn Shape>> = vec![Box::new(Square(3.0))];
    println!("{} {b} {w:?} {} {:.1} {:?}", n.lock().unwrap(), rx.iter().sum::<i32>(), v[0].area(), "x7".trim_start_matches('x').parse::<i32>());
    Ok(())
}
E
ok "rustc" rustc -O a.rs; is "Rust" '280000 rust tcp {"a": 2, "b": 1} 14 9.0 Ok(7)' ./a
ok "cargo new" cargo new -q --vcs none hallo; cd hallo; printf 'pub fn two() -> i32 { 2 }\n#[cfg(test)]\nmod t { #[test] fn it_is_two() { assert_eq!(super::two(), 2); } }\n' > src/lib.rs; printf 'fn main() { println!("cargo {}", hallo::two()); }\n' > src/main.rs
is "cargo run" "cargo 2" cargo run -q; ok "cargo test" cargo test -q; ok "cargo install" cargo install -q --path .; is "a program from cargo install" "cargo 2" hallo
"""


def wheel():
    b = io.BytesIO()
    files = {
        "hallo_vectra.py": 'def main():\n    print("hello from a wheel, 1.0")\n',
        "hallo_vectra-1.0.dist-info/METADATA": "Metadata-Version: 2.1\nName: hallo-vectra\nVersion: 1.0\n",
        "hallo_vectra-1.0.dist-info/WHEEL": "Wheel-Version: 1.0\nGenerator: test\nRoot-Is-Purelib: true\nTag: py3-none-any\n",
        "hallo_vectra-1.0.dist-info/entry_points.txt": "[console_scripts]\nhallo-vectra = hallo_vectra:main\n",
    }
    record = "hallo_vectra-1.0.dist-info/RECORD"
    files[record] = "".join(f"{n},,\n" for n in [*files, record])
    with zipfile.ZipFile(b, "w", zipfile.ZIP_DEFLATED) as z:
        for n, t in files.items():
            z.writestr(n, t)
    return b.getvalue()


def package():
    b = io.BytesIO()
    files = {
        "package.json": json.dumps(
            {"name": "hallo-vectra", "version": "1.0.0", "main": "index.js", "bin": {"hallo-vectra": "cli.js"}}
        ),
        "index.js": "exports.answer = 42\n",
        "cli.js": "#!/usr/bin/env node\nconsole.log('hello from npm')\n",
    }
    with tarfile.open(fileobj=b, mode="w:gz") as t:
        for n, s in files.items():
            i = tarfile.TarInfo("package/" + n)
            i.size, i.mode = len(s.encode()), 0o755
            t.addfile(i, io.BytesIO(s.encode()))
    return b.getvalue()


WHEEL, NPM = wheel(), package()


class Packages(http.server.BaseHTTPRequestHandler):
    def do_GET(s):
        host = "http://" + s.headers["Host"]
        kind = "application/octet-stream"
        if s.path == "/simple/hallo-vectra/":
            name = "hallo_vectra-1.0-py3-none-any.whl"
            b, kind = (
                f'<a href="{host}/{name}#sha256={hashlib.sha256(WHEEL).hexdigest()}">{name}</a>'.encode(),
                "text/html",
            )
        elif s.path.endswith(".whl"):
            b = WHEEL
        elif s.path.endswith(".tgz"):
            b = NPM
        elif s.path == "/npm/hallo-vectra":
            sum_ = "sha512-" + base64.b64encode(hashlib.sha512(NPM).digest()).decode()
            v = {"name": "hallo-vectra", "version": "1.0.0", "main": "index.js", "bin": {"hallo-vectra": "cli.js"}}
            v["dist"] = {"tarball": host + "/npm/hallo-vectra/-/hallo-vectra-1.0.0.tgz", "integrity": sum_}
            b = json.dumps(
                {"name": "hallo-vectra", "dist-tags": {"latest": "1.0.0"}, "versions": {"1.0.0": v}}
            ).encode()
            kind = "application/json"
        else:
            s.send_error(404)
            return
        s.send_response(200)
        s.send_header("Content-Type", kind)
        s.send_header("Content-Length", str(len(b)))
        s.end_headers()
        s.wfile.write(b)

    def log_message(s, *a):
        pass


def one(name):
    web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Packages)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    with tempfile.NamedTemporaryFile("w", suffix=".sh") as f:
        f.write(f"WEB=http://10.0.2.2:{web.server_address[1]}\n" + HEAD + GROUPS[name] + "\necho end\n")
        f.flush()
        cmd = [
            sys.executable,
            R / "tools/guest.py",
            "--langs",
            "--cmdline",
            os.environ.get("CMDLINE", ""),
            "--mem",
            os.environ.get("MEM", "3072"),
            "--time",
            "170",
        ]
        r = subprocess.run(
            [*cmd, "--vm", "--net virtio-net-pci", f.name], capture_output=True, text=True, errors="replace"
        )
    web.shutdown()
    return name, r.stdout.splitlines(), r.stderr


todo = [n for n in GROUPS if n in sys.argv[1:] or not sys.argv[1:]]
good = bad = 0
with ThreadPoolExecutor(int(os.environ.get("JOBS", "2"))) as ex:
    for name, said, err in ex.map(one, todo):
        done = said[-1:] == ["end"]
        rows = [x for x in said if re.match(r"(ok|BAD) ", x)]
        g, b = sum(x.startswith("ok ") for x in rows), sum(x.startswith("BAD ") for x in rows)
        good, bad = good + g, bad + b + (not done)
        print(
            f"{name}: {g} passed, {b} failed"
            + ("" if done else "; it did not reach the end: " + " | ".join(said[-3:]) + err[-300:])
        )
        keep = os.environ.get("V")
        print("".join(f"   {x}\n" for x in said if x != "end" and (keep or not x.startswith("ok "))), end="")
print(f"languages: {good} passed, {bad} failed")
sys.exit(bad > 0)
