#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Puts VectraOS on your GitHub account, step by step, and explains each step before it happens.

    python3 push_to_github.py                    first time: creates the repository and uploads the source code
    python3 push_to_github.py -m "What changed"  later: uploads your changes
    python3 push_to_github.py --release v1.0     also publishes the finished ISO as a release for download
    python3 push_to_github.py --dry-run          shows what would happen, changes nothing

What it does, in this order:
  1. checks that git and the GitHub program "gh" are there and that you are signed in (it helps with the sign-in)
  2. looks at what would be uploaded: finished builds, downloaded sources and big files stay on this computer, and it
     stops when a file looks like a password or a key
  3. makes the folder a git repository, if it is none, and saves the current state as a commit
  4. creates the repository on GitHub, if it does not exist yet (public, you can choose --private)
  5. uploads the commit
  6. with --release: uploads the ISO and its checksum. GitHub takes files up to 2 GB in a release, so the ISO fits

Nothing is ever deleted or overwritten on GitHub: if somebody else changed the repository in the meantime, the upload is
refused and the script says what to do.
"""

import argparse, hashlib, json, os, pathlib, re, shutil, subprocess, sys, time

ROOT = pathlib.Path(__file__).resolve().parent
ABOUT = "An operating system from scratch: own kernel, file system, desktop, browser, office apps, code editor and installer. Runs in 512 MB."
TOPICS = [
    "operating-system",
    "kernel",
    "osdev",
    "x86-64",
    "desktop-environment",
    "file-system",
    "from-scratch",
    "c",
    "hobby-os",
    "limine",
]
BIG = 20 << 20  # no source file is that large
SECRETS = [
    ("a private key", re.compile(rb"-----BEGIN (?:RSA |EC |DSA |OPENSSH |PGP )?PRIVATE KEY")),
    ("a GitHub token", re.compile(rb"\b(?:gh[pousr]_[A-Za-z0-9]{36}|github_pat_[A-Za-z0-9_]{60,})")),
    ("an Amazon key", re.compile(rb"\bAKIA[0-9A-Z]{16}\b")),
    ("an API key", re.compile(rb"\bsk-[A-Za-z0-9_-]{32,}")),
]
SECRET_NAMES = re.compile(
    r"(^|/)(\.env(\..*)?|id_(rsa|ed25519|ecdsa|dsa)|.*\.(pem|p12|pfx|key|kdbx)|credentials(\.json)?|\.netrc|\.git-credentials)$"
)
COLOUR = sys.stdout.isatty() and "NO_COLOR" not in os.environ


def paint(code, text):
    return f"\033[{code}m{text}\033[0m" if COLOUR else text


def step(text):
    print("\n" + paint("1;36", "==> " + text))


def fine(text):
    print(paint("32", "  ok  ") + text)


def note(text):
    print("      " + text)


def stop(text):
    sys.exit("\n" + paint("1;31", "Stopped: ") + text)


def run(*cmd, check=True, show=False, text_in=None):
    """Runs a program in the project folder. With show, its output goes to the screen, for uploads with a progress line."""
    r = subprocess.run(
        [str(c) for c in cmd],
        cwd=ROOT,
        text=True,
        input=text_in,
        stdout=None if show else subprocess.PIPE,
        stderr=None if show else subprocess.PIPE,
    )
    if check and r.returncode:
        stop(f"“{' '.join(map(str, cmd[:4]))} …” failed." + ("" if show else "\n" + (r.stderr or r.stdout).strip()))
    return r


def ask(question, default="", hint=None):
    """A question with a proposal; without a terminal the proposal is taken."""
    if not sys.stdin.isatty():
        return default
    try:
        return (
            input(
                paint("1", f"  ?   {question}" + (f" [{default}]" if default and hint is None else hint or "") + ": ")
            ).strip()
            or default
        )
    except (EOFError, KeyboardInterrupt):
        stop("nothing was uploaded.")


def yes(question, default=True):
    return ask(question, "y" if default else "n", " [Y/n]" if default else " [y/N]").lower().startswith("y")


def check_tools():
    step("Checking the tools")
    for name, hint in (
        ("git", "Install it with your package manager, for example: sudo pacman -S git"),
        (
            "gh",
            "This is GitHub's own program. Install it, for example: sudo pacman -S github-cli   (other systems: https://cli.github.com)",
        ),
    ):
        if not shutil.which(name):
            stop(f"“{name}” is not installed. {hint}")
        fine(run(name, "--version").stdout.splitlines()[0])
    if run("gh", "auth", "status", "--hostname", "github.com", check=False).returncode:
        note("You are not signed in to GitHub. A browser opens now; follow the steps there.")
        if not sys.stdin.isatty():
            stop("sign in first: gh auth login")
        subprocess.run(
            ["gh", "auth", "login", "--hostname", "github.com", "--git-protocol", "https", "--web"], cwd=ROOT
        )
        if run("gh", "auth", "status", "--hostname", "github.com", check=False).returncode:
            stop("the sign-in did not work. Try: gh auth login")
    me = json.loads(run("gh", "api", "user").stdout)
    fine(f"signed in as {me['login']}")
    return me


def identity(me, dry):
    """Every commit carries a name and an address, and both become public. GitHub offers an address that reveals nothing."""
    name = run("git", "config", "user.name", check=False).stdout.strip()
    mail = run("git", "config", "user.email", check=False).stdout.strip()
    if name and mail:
        fine(f"commits are signed with {name} <{mail}>")
        return []
    private = f"{me['id']}+{me['login']}@users.noreply.github.com"
    note("Each commit carries a name and an e-mail address that everybody can see.")
    note(f"The proposed address belongs to your account but does not reveal your real one.")
    name = name or ask("Your name for the commits", me.get("name") or me["login"])
    mail = mail or ask("Address for the commits", private)
    if not dry and (ROOT / ".git").exists():
        run("git", "config", "user.name", name)
        run("git", "config", "user.email", mail)  # only for this folder
    return [name, mail]


def candidates():
    """The files that git would take: everything that .gitignore does not exclude."""
    if (ROOT / ".git").exists():
        out = run("git", "ls-files", "-z", "--cached", "--others", "--exclude-standard").stdout
    else:
        out = (
            run(
                "git",
                "-c",
                "core.bare=false",
                "--work-tree=.",
                "ls-files",
                "-z",
                "--others",
                "--exclude-standard",
                check=False,
            ).stdout
            or listing()
        )
    return sorted({f for f in out.split("\0") if f and (ROOT / f).is_file()})


def listing():
    """The same list before there is a repository, from a throw-away index."""
    import tempfile

    with tempfile.TemporaryDirectory() as t:
        subprocess.run(["git", "init", "-q", t], check=True, capture_output=True)
        return subprocess.run(
            ["git", f"--git-dir={t}/.git", f"--work-tree={ROOT}", "ls-files", "-z", "--others", "--exclude-standard"],
            cwd=ROOT,
            check=True,
            capture_output=True,
            text=True,
        ).stdout


def check_files():
    step("Looking at what will be uploaded")
    files = candidates()
    if not files:
        stop("no files found.")
    bad, total = [], 0
    for f in files:
        p = ROOT / f
        size = p.stat().st_size
        total += size
        if size > BIG:
            bad.append(f"{f}: {size >> 20} MB is too large for source code. Add it to .gitignore")
        elif SECRET_NAMES.search(f):
            bad.append(f"{f}: files with this name usually hold passwords or keys. Add it to .gitignore")
        else:
            data = p.read_bytes()
            bad += [f"{f}: contains what looks like {what}" for what, rx in SECRETS if rx.search(data)]
    if bad:
        stop("these files should not become public:\n  - " + "\n  - ".join(bad))
    kinds = {}
    for f in files:
        kinds[f.split("/")[0] if "/" in f else "(this folder)"] = (
            kinds.get(f.split("/")[0] if "/" in f else "(this folder)", 0) + 1
        )
    fine(
        f"{len(files)} files, {total / 1e6:.1f} MB: "
        + ", ".join(f"{k} {v}" for k, v in sorted(kinds.items(), key=lambda x: -x[1]))
    )
    fine("no passwords, keys or oversized files among them")
    for need in ("README.md", "LICENSE"):
        if need not in files:
            note(f"{need} is missing. The repository would look unfinished without it.")


def commit(message, me_info, who, dry):
    step("Saving the current state with git")
    if not (ROOT / ".git").exists():
        if dry:
            note("would make this folder a git repository")
            note("would save all files as the first commit")
            return
        run("git", "init", "-q", "-b", "main")
        fine("this folder is a git repository now")
    if who and not dry:
        run("git", "config", "user.name", who[0])
        run("git", "config", "user.email", who[1])
    changed = [l for l in run("git", "status", "--porcelain").stdout.splitlines() if l]
    first = run("git", "rev-parse", "--verify", "-q", "HEAD", check=False).returncode != 0
    if not changed and not first:
        fine("nothing changed since the last commit")
        return
    message = message or ask(
        "In a few words, what changed",
        "First public version of VectraOS" if first else time.strftime("Changes of %-d %B %Y"),
    )
    if dry:
        note(f"would save {len(changed)} changed files as “{message}”")
        return
    run("git", "add", "--all")
    run("git", "commit", "-q", "-m", message)
    fine(f"{len(changed)} files saved: {run('git', 'log', '-1', '--format=%h %s').stdout.strip()}")


def repository(name, private, dry):
    """Creates the repository on GitHub, or uses the one that this folder already belongs to."""
    step("The repository on GitHub")
    url = (
        run("git", "config", "--get", "remote.origin.url", check=False).stdout.strip()
        if (ROOT / ".git").exists()
        else ""
    )
    if url:
        m = re.fullmatch(
            r"(?:https://(?:[^/@]+@)?github\.com/|(?:ssh://)?git@github\.com[:/])([\w.-]+/[\w.-]+?)(?:\.git)?/?", url
        )
        if not m:
            stop(f"this folder belongs to {url}, which is not on GitHub.")
        fine(f"this folder belongs to https://github.com/{m[1]}")
        return m[1]
    full = name if "/" in name else f"{json.loads(run('gh', 'api', 'user').stdout)['login']}/{name}"
    there = run("gh", "repo", "view", full, "--json", "isEmpty,visibility", check=False)
    if there.returncode == 0:
        if not json.loads(there.stdout)["isEmpty"]:
            stop(
                f"{full} already exists on GitHub and is not empty, but this folder does not belong to it.\n  Choose another name: --repo NAME\n  or connect it yourself: git remote add origin https://github.com/{full}.git && git pull --rebase origin main"
            )
        fine(f"{full} exists and is empty")
    elif dry:
        note(f"would create {full} ({'private' if private else 'public'}) with a description and {len(TOPICS)} topics")
        return full
    else:
        if not yes(
            f"Create https://github.com/{full} ({'only you can see it' if private else 'everybody can see it'})?"
        ):
            stop("nothing was uploaded.")
        run("gh", "repo", "create", full, "--private" if private else "--public", "--description", ABOUT)
        fine(f"created https://github.com/{full}")
        run("gh", "repo", "edit", full, *(x for t in TOPICS for x in ("--add-topic", t)), check=False)
    if not dry:
        run("git", "remote", "add", "origin", f"https://github.com/{full}.git")
    return full


def push(full, dry):
    step("Uploading")
    branch = run("git", "branch", "--show-current").stdout.strip() if (ROOT / ".git").exists() else "main"
    if dry:
        note(f"would upload the branch {branch or 'main'} to https://github.com/{full}")
        return
    # gh lends its sign-in to git for this one command, so that nothing has to be configured
    r = run(
        "git",
        "-c",
        "credential.helper=",
        "-c",
        "credential.helper=!gh auth git-credential",
        "push",
        "--set-upstream",
        "origin",
        branch,
        check=False,
        show=True,
    )
    if r.returncode:
        stop(
            "GitHub did not take the upload. If the lines above say “fetch first” or “non-fast-forward”, there are changes on GitHub that are\n"
            f"  missing here. Fetch them with: git pull --rebase origin {branch}\n  and run this script again. Nothing was overwritten."
        )
    fine(f"https://github.com/{full}")


def release(full, tag, iso, notes, dry):
    step(f"Publishing the release {tag}")
    if not iso.exists():
        stop(f"{iso} does not exist. Build it first: make iso")
    size = iso.stat().st_size
    if size >= 2 << 30:
        stop(f"{iso.name} has {size / 2**30:.2f} GB; GitHub takes files below 2 GB.")
    newer = [
        f
        for f in candidates()
        if f.startswith(("kernel/", "user/", "boot/")) and (ROOT / f).stat().st_mtime > iso.stat().st_mtime
    ]
    if newer and not yes(f"{len(newer)} source files are newer than {iso.name}. Publish the old build anyway?", False):
        stop(
            f"{len(newer)} source files are newer than {iso.name}, for example {newer[0]}. Build it again with: make iso"
        )
    note(f"computing the checksum of {iso.name} ({size / 2**20:.0f} MB) …")
    h = hashlib.sha256()
    with open(iso, "rb") as f:
        while b := f.read(1 << 20):
            h.update(b)
    name = f"vectraos-{tag.lstrip('v')}-x86_64.iso"
    text = (
        (ROOT / notes).read_text()
        if notes
        else f"""**{name}** ({size / 2**20:.0f} MB) starts on every PC with a 64-bit Intel or AMD processor and 512 MB of memory. It runs from a USB stick without changing the computer; the installer is on the desktop.

Write it to a stick with `sudo dd if={name} of=/dev/sdX bs=4M status=progress conv=fsync` (this erases the stick), or with balenaEtcher or Rufus (DD mode). Secure Boot has to be off.

Check the download: `sha256sum -c {name}.sha256`

VectraOS is a hobby project. Please read [what works and what does not](https://github.com/{full}#what-works-and-what-does-not) before you install it, and do not install it on the only computer you have.
"""
    )
    if dry:
        note(f"would upload {name} with SHA-256 {h.hexdigest()}")
        note("would use this text:\n\n" + text)
        return
    if run("gh", "release", "view", tag, "--repo", full, check=False).returncode == 0:
        stop(f"the release {tag} exists already. Choose the next number, or remove it on the website first.")
    work = ROOT / "dist"
    work.mkdir(exist_ok=True)
    out = work / name
    if not out.exists() or not out.samefile(iso):
        new = work / (name + ".new")
        try:
            os.link(iso, new)
        except OSError:
            shutil.copyfile(iso, new)
        os.replace(new, out)
    (work / (name + ".sha256")).write_text(f"{h.hexdigest()}  {name}\n")
    note("uploading, this can take a while …")
    run(
        "gh",
        "release",
        "create",
        tag,
        out,
        work / (name + ".sha256"),
        "--repo",
        full,
        "--title",
        f"VectraOS {tag.lstrip('v')}",
        "--notes-file",
        "-",
        show=True,
        text_in=text,
    )
    fine(f"https://github.com/{full}/releases/tag/{tag}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-m", "--message", help="what changed, in one line")
    ap.add_argument("--repo", default="VectraOS", help="name of the repository (VectraOS)")
    ap.add_argument("--private", action="store_true", help="only you can see the repository")
    ap.add_argument("--dry-run", action="store_true", help="show everything, change nothing")
    ap.add_argument("--release", metavar="TAG", help="publish the ISO too, for example v1.0")
    ap.add_argument("--iso", type=pathlib.Path, default=ROOT / "build/vectra.iso")
    ap.add_argument("--notes", help="a Markdown file with the text of the release")
    a = ap.parse_args()
    sys.stdout.reconfigure(line_buffering=True)
    if a.release and not re.fullmatch(r"v?\d+(\.\d+){0,2}([-.]\w+)*", a.release):
        ap.error("a release needs a number such as v1.0")
    me = check_tools()
    who = identity(me, a.dry_run)
    check_files()
    commit(a.message, me, who, a.dry_run)
    full = repository(a.repo, a.private, a.dry_run)
    push(full, a.dry_run)
    if a.release:
        release(full, a.release, a.iso.resolve(), a.notes, a.dry_run)
    print(
        "\n"
        + paint("1;32", "Nothing was changed (--dry-run)." if a.dry_run else "Done.")
        + f" https://github.com/{full}"
    )


if __name__ == "__main__":
    main()
