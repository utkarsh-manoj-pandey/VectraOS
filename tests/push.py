#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests push_to_github.py without GitHub: "gh" is replaced by a small stand-in, and the server is a folder on this computer."""

import json, os, pathlib, pty, shutil, subprocess, sys, tempfile

R = pathlib.Path(__file__).resolve().parent.parent
GH = r"""#!/usr/bin/env python3
import json, os, pathlib, shutil, subprocess, sys
T = pathlib.Path(os.environ["FAKE_GH"]); a = sys.argv[1:]
with open(T / "gh.log", "a") as f: f.write(json.dumps(a) + "\n")
repo = lambda full: T / "server" / (full + ".git")
if a[:1] == ["--version"]: print("gh version 0 (stand-in)")
elif a[:2] == ["auth", "status"]: sys.exit(0 if (T / "signed-in").exists() else 1)
elif a[:2] == ["auth", "git-credential"]: pass
elif a == ["api", "user"]: print(json.dumps({"login": "somebody", "id": 7, "name": "Some Body"}))
elif a[:1] == ["api"] and "user/repos" in a:
    d = json.load(sys.stdin); full = "somebody/" + d["name"]
    subprocess.run(["git", "init", "-q", "--bare", "-b", "main", repo(full)], check=True)
    (T / "created.log").open("a").write(json.dumps([full, d["private"], d["description"]]) + "\n")
    print(json.dumps({"full_name": full, "html_url": "https://github.com/" + full}))
elif a[:1] == ["api"]: print("[]")
elif a[:2] == ["repo", "view"]:
    r = repo(a[2])
    if not r.exists(): sys.exit(f"GraphQL: Could not resolve to a Repository with the name '{a[2]}'.")
    print(json.dumps({"nameWithOwner": a[2], "isEmpty": not subprocess.run(["git", "--git-dir", r, "branch"], capture_output=True, text=True).stdout.strip(), "visibility": "PUBLIC"}))
elif a[:2] == ["release", "view"]: sys.exit(0 if (T / "releases" / a[2]).exists() else 1)
elif a[:2] == ["release", "create"]:
    d = T / "releases" / a[2]; d.mkdir(parents=True); (d / "notes").write_text(sys.stdin.read())
    for f in a[3:5]: shutil.copyfile(f, d / os.path.basename(f))
"""
passed = failed = 0


def ok(what, good, more=""):
    global passed, failed
    if good:
        passed += 1
    else:
        failed += 1
        print(f"FAILED {what}\n{more}")


def main():
    with tempfile.TemporaryDirectory() as t:
        t = pathlib.Path(t)
        w = t / "work"
        (t / "bin").mkdir()
        (t / "server").mkdir()
        (t / "signed-in").touch()
        (t / "bin/gh").write_text(GH)
        (t / "bin/gh").chmod(0o755)
        (t / "gitconfig").write_text(f'[url "file://{t}/server/"]\n insteadOf = https://github.com/\n')
        (w / "kernel").mkdir(parents=True)
        (w / "build").mkdir()
        (w / "third_party/lua").mkdir(parents=True)
        for f in ("push_to_github.py", "LICENSE", ".gitignore"):
            shutil.copyfile(R / f, w / f)
        (w / "README.md").write_text("# x\n")
        (w / "kernel/a.c").write_text("int a;\n")
        (w / "build/vectra.iso").write_bytes(b"iso" * 5000)
        (w / "third_party/lua/l.c").write_text("x")
        (w / "third_party/README.md").write_text("x")
        env = {
            **{k: v for k, v in os.environ.items() if not k.startswith("GIT_")},
            "PATH": f"{t}/bin:{os.environ['PATH']}",
            "FAKE_GH": str(t),
            "GIT_CONFIG_GLOBAL": str(t / "gitconfig"),
            "GIT_CONFIG_SYSTEM": "/dev/null",
            "HOME": str(t),
            "GIT_CEILING_DIRECTORIES": str(t),  # or git finds the project itself when the folder is inside it
        }

        def push(*a):
            r = subprocess.run(
                [sys.executable, w / "push_to_github.py", *a],
                env=env,
                stdin=subprocess.DEVNULL,
                capture_output=True,
                text=True,
            )
            return r.returncode, r.stdout + r.stderr

        def talk(answers, *a):
            """The same in a terminal: each answer is typed when a question appears."""
            m, s = pty.openpty()
            p = subprocess.Popen(
                [sys.executable, w / "push_to_github.py", *a], env=dict(env, NO_COLOR="1"), stdin=s, stdout=s, stderr=s
            )
            os.close(s)
            out = b""
            seen = 0
            while True:
                try:
                    b = os.read(m, 4096)
                except OSError:
                    break
                out += b
                if out.count(b"  ?   ") > seen and out.rstrip(b" ").endswith(b":"):
                    seen += 1
                    os.write(m, answers.pop(0).encode() + b"\n") if answers else p.kill()
            os.close(m)
            return p.wait(), out.decode()

        git = lambda *a: subprocess.run(["git", *a], cwd=w, env=env, capture_output=True, text=True).stdout.strip()
        server = lambda *a: subprocess.run(
            ["git", "--git-dir", t / "server/somebody/VectraOS.git", *a], env=env, capture_output=True, text=True
        ).stdout.strip()

        created = lambda: [json.loads(l) for l in (t / "created.log").read_text().splitlines()]
        c, o = push("--dry-run", "--release", "v1.0")
        ok(
            "dry run",
            c == 0
            and "Nothing was changed" in o
            and not (w / ".git").exists()
            and not (t / "server/somebody").exists()
            and not (w / "dist").exists(),
            o,
        )
        (t / "signed-in").unlink()
        c, o = push()
        ok("not signed in", c and "gh auth login" in o and not (w / ".git").exists(), o)
        (t / "signed-in").touch()
        # the key is in two parts, or this very file would be refused
        for name, data, says in (
            ("id_ed25519", b"x", "passwords or keys"),
            ("kernel/k.c", b"-----BEGIN OPENSSH " + b"PRIVATE KEY-----", "a private key"),
            ("tools.txt", b"ghp_" + b"a1B2" * 9, "a GitHub token"),
            ("film.bin", bytes(21 << 20), "exceeds the"),
        ):
            (w / name).write_bytes(data)
            c, o = push()
            ok(f"refuses {name}", c and says in o and name in o and not (w / ".git").exists(), o)
            (w / name).unlink()
        c, o = push("-m", "First")
        ok("first upload", c == 0 and server("log", "--format=%s") == "First", o)
        ok(
            "only source files",
            server("ls-tree", "-r", "--name-only", "main").split()
            == [".gitignore", "LICENSE", "README.md", "kernel/a.c", "push_to_github.py", "third_party/README.md"],
            server("ls-tree", "-r", "--name-only", "main"),
        )
        ok(
            "the private address of GitHub",
            server("log", "--format=%an %ae") == "Some Body 7+somebody@users.noreply.github.com",
            server("log", "--format=%an %ae"),
        )
        ok(
            "public, described",
            [["somebody/VectraOS", False]] == [l[:2] for l in created()]
            and "operating system" in created()[0][2].lower(),
        )
        c, o = push()
        ok("nothing new", c == 0 and "nothing new to commit" in o and server("rev-list", "--count", "main") == "1", o)
        (w / "kernel/a.c").write_text("int b;\n")
        (w / "kernel/new file.c").write_text("int c;\n")
        c, o = push("-m", "Second")
        ok(
            "changes",
            c == 0
            and server("log", "--format=%s") == "Second\nFirst"
            and server("show", "main:kernel/a.c") == "int b;",
            o,
        )
        c, o = push("--release", "v1.0")
        ok(
            "an ISO older than the sources",
            c and "rebuild first" in o and not (t / "releases").exists(),
            o,
        )
        os.utime(w / "build/vectra.iso")
        c, o = push("--release", "v1.0")
        d = t / "releases/v1.0"
        ok(
            "release",
            c == 0 and sorted(os.listdir(d)) == ["notes", "vectraos-1.0-x86_64.iso", "vectraos-1.0-x86_64.iso.sha256"],
            o,
        )
        ok(
            "checksum",
            subprocess.run(["sha256sum", "-c", "vectraos-1.0-x86_64.iso.sha256"], cwd=d, capture_output=True).returncode
            == 0
            and "somebody/VectraOS" in (d / "notes").read_text(),
        )
        c, o = push("--release", "v1.0")
        ok("release twice", c and "already exists" in o, o)
        c, o = push("--release", "one")
        ok("bad number", c and "must look like" in o, o)
        # somebody else changed the repository
        o2 = t / "other"
        subprocess.run(["git", "clone", "-q", t / "server/somebody/VectraOS.git", o2], env=env, check=True)
        (o2 / "x").write_text("x")
        for a in (
            ["add", "x"],
            ["-c", "user.name=o", "-c", "user.email=o@o", "commit", "-qm", "Other"],
            ["push", "-q"],
        ):
            subprocess.run(["git", *a], cwd=o2, env=env, check=True, capture_output=True)
        (w / "README.md").write_text("# y\n")
        c, o = push("-m", "Third")
        ok(
            "changes on the server",
            c and "git pull --rebase" in o and server("log", "-1", "--format=%s", "main") == "Other",
            o,
        )
        subprocess.run(
            ["git", "pull", "-q", "--rebase", "origin", "main"], cwd=w, env=env, check=True, capture_output=True
        )
        c, o = push()
        ok("after fetching them", c == 0 and server("log", "-2", "--format=%s", "main") == "Third\nOther", o)
        # a repository with this name that belongs to something else
        shutil.rmtree(w / ".git")
        c, o = push()
        ok("foreign repository", c and "not empty" in o and server("log", "-1", "--format=%s", "main") == "Third", o)
        # questions in a terminal: no to the repository, then own answers
        shutil.rmtree(w / ".git")
        c, o = talk(["Me", "", "Hello world", "y", "n"], "--repo", "Second")
        ok(
            "no means no",
            c and "repository was not created" in o and not (t / "server/somebody/Second.git").exists(),
            o,
        )
        c, o = talk(["y"], "--repo", "Second", "--private")
        ok(
            "answers",
            c == 0
            and (t / "server/somebody/Second.git").exists()
            and git("log", "-1", "--format=%an %ae %s") == "Me 7+somebody@users.noreply.github.com Hello world",
            o,
        )
        ok("private", created()[-1][:2] == ["somebody/Second", True])
        (w / "README.md").write_text("# z\n")
        c, o = talk(["", ""])
        ok("a proposed message", c == 0 and git("log", "-1", "--format=%s").startswith("Update ("), o)
        # the real project, complete: nothing in it may look like a secret, and nothing may be left out
        shutil.rmtree(w)
        w.mkdir()
        leave = ("build", ".toolchain", "dist", ".git", "__pycache__")
        for f in R.iterdir():
            if f.is_file():
                shutil.copyfile(f, w / f.name)
            elif f.name not in leave:
                others = lambda d, names: [n for n in names if n == "__pycache__" or (pathlib.Path(d) / n).is_dir()]
                shutil.copytree(
                    f, w / f.name, ignore=others if f.name == "third_party" else shutil.ignore_patterns("__pycache__")
                )
        c, o = push("--repo", "Whole")
        there = subprocess.run(
            ["git", "--git-dir", t / "server/somebody/Whole.git", "ls-tree", "-r", "-z", "--name-only", "main"],
            env=env,
            capture_output=True,
            text=True,
        ).stdout.split("\0")[:-1]
        mine = [str(f.relative_to(w)) for f in w.rglob("*") if f.is_file() and ".git" not in f.relative_to(w).parts]
        ok(
            "the whole project",
            c == 0 and sorted(there) == sorted(mine) and len(there) > 300,
            o + str(set(mine) ^ set(there)),
        )
        print(f"the project: {len(there)} files, {sum((w / f).stat().st_size for f in there) / 2**20:.1f} MB")
    print(f"push: {passed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


main()
