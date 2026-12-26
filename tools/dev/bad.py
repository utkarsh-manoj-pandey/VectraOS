#!/usr/bin/env python3
# Small programs with one mistake each: bad.py FILE  (snippets separated by lines "---"); shows the messages of the real compiler and of ours.
import os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor as Pool

root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
f = sys.argv[1]
ext = f.rsplit(".", 1)[1]
same = 0
lang = {"java": "java", "rs": "rust"}.get(ext, "cpp")
full = root + "/tools/dev/full.sh"
only = [int(x) for x in sys.argv[2:]]
work = f"{root}/build/dev/bad/{lang}"
os.makedirs(work, exist_ok=True)
snips = [s.strip("\n") for s in open(f).read().split("\n---\n")]
name = {"java": "Main.java", "rust": "main.rs", "cpp": "main.cpp"}[lang]
for i, s in enumerate(snips):
    if lang == "java":
        if "class Main" not in s and "void main" not in s:
            s = (
                "import java.util.*;\npublic class Main {\n    public static void main(String[] args) {\n"
                + "\n".join("        " + l for l in s.split("\n"))
                + "\n    }\n}"
            )
    elif lang == "rust":
        s = s if "fn main" in s else "fn main() {\n" + "\n".join("    " + l for l in s.split("\n")) + "\n}"
    else:
        s = (
            s
            if "main(" in s
            else "#include <bits/stdc++.h>\nusing namespace std;\nint main() {\n"
            + "\n".join("    " + l for l in s.split("\n"))
            + "\n}"
        )
    os.makedirs(f"{work}/s{i}", exist_ok=True)
    open(f"{work}/s{i}/{name}", "w").write(s + "\n")
batch = """import java.io.*; import java.nio.file.*; import javax.tools.*;
public class Batch { public static void main(String[] a) throws Exception { JavaCompiler c = ToolProvider.getSystemJavaCompiler();
    for (int i = 0; i < Integer.parseInt(a[0]); i++) { ByteArrayOutputStream o = new ByteArrayOutputStream(); String d = "/work/s" + i; int r = c.run(null, o, o, "-Xlint:none", "-d", d, d + "/Main.java"); Files.writeString(Path.of(d, "real.txt"), o.toString().replace(d + "/", "") + "exit " + r + "\\n"); } } }"""


def real(i):
    r = subprocess.run(
        [full, f"{work}/s{i}", "rustc", "--edition", "2024", "-A", "warnings", "--emit=metadata", "main.rs"]
        if lang == "rust"
        else ["g++", "-std=c++23", "-fsyntax-only", "main.cpp"],
        cwd=f"{work}/s{i}",
        capture_output=True,
        text=True,
    )
    open(f"{work}/s{i}/real.txt", "w").write(r.stderr + f"exit {r.returncode}\n")


if not only:
    if lang == "java":
        open(work + "/Batch.java", "w").write(batch)
        subprocess.run([full, work, "java", "Batch.java", str(len(snips))], timeout=100)
    else:
        with Pool(4) as p:
            list(p.map(real, range(len(snips))))


def mine(i):
    try:
        r = subprocess.run(
            [root + "/build/host/micro", lang, name],
            cwd=f"{work}/s{i}",
            capture_output=True,
            text=True,
            env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0:detect_stack_use_after_return=0"),
            stdin=subprocess.DEVNULL,
            timeout=4,
        )
    except subprocess.TimeoutExpired:
        return ["(runs without end)"]
    return (
        (["out: " + l for l in r.stdout.strip().split("\n")[:2]] if r.stdout.strip() else [])
        + [
            l
            for l in r.stderr.strip().split("\n")
            if l and "handle_no_return" not in l and "False positive" not in l and "address-sanitizer" not in l
        ]
        + [f"exit {r.returncode}"]
    )


with Pool(4) as p:
    got = list(p.map(mine, range(len(snips))))
for i, m in enumerate(got):
    if only and i not in only:
        continue
    want = open(f"{work}/s{i}/real.txt").read().strip().split("\n")
    if [l.rstrip() for l in want] == [l.rstrip() for l in m]:
        same += 1
        continue
    print(f"=== {i}: " + snips[i].split("\n")[0][:150])
    print("  real:  " + "\n         ".join(x[:170] for x in want[:9]))
    print("  micro: " + "\n         ".join(x[:170] for x in m[:9]))
print(f"{same} of {len(snips)} the same")
