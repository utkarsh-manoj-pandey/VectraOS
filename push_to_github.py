#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Creates the VectraOS GitHub repository (first run) and commits/pushes every update cleanly.

    python3 push_to_github.py                    first run: init git, create GitHub repo, commit, push
    python3 push_to_github.py -m "What changed"  later: scan, commit, push, verify only you are a contributor
    python3 push_to_github.py -F msg.txt         commit using a multi-line message file
    python3 push_to_github.py --status           read-only check of tools, git state, remote sync, contributors
    python3 push_to_github.py --dry-run          preview every step without changing anything
    python3 push_to_github.py --release v1.1     also publish the ISO and SHA-256 checksum as a GitHub release
    python3 push_to_github.py --sync-meta        re-apply description, topics, and repo settings on GitHub
    python3 push_to_github.py --install-hook     install a local git commit-msg hook to strip Co-Authored-By lines

What it does, in order:
  1. checks git, gh (GitHub CLI), authentication, and token scopes (helps you sign in if needed)
  2. verifies your git author/committer identity (defaults to your GitHub noreply email; blocks AI emails)
  3. checks repository state (ongoing merge/rebase, detached HEAD)
  4. scans every file to be uploaded for secrets, symlinks, and oversized files (> 20 MB)
  5. initializes git on first run, shows changed files, strips Co-Authored-By trailers, and commits
  6. creates the GitHub repository if missing (public by default, or --private) and applies description,
     topics, and repository settings; verifies existing origin repos still exist on GitHub
  7. checks unpushed commits for stray Co-Authored-By trailers or blocked identities, checks remote ahead/behind,
     and pushes safely (never force-pushes or overwrites remote history)
  8. verifies GitHub's contributor list shows only your account
  9. with --release: verifies the ISO is up to date, computes SHA-256, and publishes the release and checksum

Nothing is ever deleted or force-pushed on GitHub.
"""

import argparse
import hashlib
import json
import os
import pathlib
import re
import shlex
import shutil
import stat
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent
DEFAULT_REPO = "VectraOS"
DEFAULT_BRANCH = "main"
ABOUT = (
    "An operating system from scratch: own kernel, file system, desktop, browser, "
    "office apps, code editor and installer. Runs in 512 MB."
)
TOPICS = [
    "c",
    "desktop-environment",
    "file-system",
    "from-scratch",
    "hobby-os",
    "kernel",
    "limine",
    "operating-system",
    "osdev",
    "x86-64",
]
REPO_SETTINGS = {
    "has_issues": True,
    "has_projects": True,
    "has_wiki": True,
    "has_discussions": False,
    "allow_merge_commit": True,
    "allow_rebase_merge": True,
    "allow_squash_merge": True,
    "allow_auto_merge": False,
    "delete_branch_on_merge": False,
}

BIG_FILE_BYTES = 20 << 20  # 20 MB: no source file should be this large
MAX_RELEASE_ASSET_BYTES = 2 << 30  # GitHub release asset limit (2 GiB)
ISO_INPUT_PATHS = ("kernel/", "user/", "boot/", "assets/", "Makefile", "tools/mkiso.py", "tools/langs.lock")

SECRETS = [
    ("a private key", re.compile(rb"-----BEGIN (?:RSA |EC |DSA |OPENSSH |PGP )?PRIVATE KEY-----")),
    ("a GitHub token", re.compile(rb"\b(?:gh[pousr]_[A-Za-z0-9]{36,}|github_pat_[A-Za-z0-9_]{20,})\b")),
    ("an AWS access key", re.compile(rb"\bAKIA[0-9A-Z]{16}\b")),
    ("an Anthropic API key", re.compile(rb"\bsk-ant-[A-Za-z0-9_-]{20,}\b")),
    ("an OpenAI/API key", re.compile(rb"\bsk-[A-Za-z0-9_-]{32,}\b")),
    ("a GitLab token", re.compile(rb"\bglpat-[A-Za-z0-9_-]{20,}\b")),
    ("a Slack token", re.compile(rb"\bxox[baprs]-[A-Za-z0-9-]{10,}\b")),
    ("a Google API key", re.compile(rb"\bAIza[0-9A-Za-z_-]{35}\b")),
    ("a Stripe live key", re.compile(rb"\b(?:sk|rk)_live_[0-9A-Za-z]{20,}\b")),
]
SECRET_NAMES = re.compile(
    r"(^|/)(\.env(\..*)?|\.envrc|id_(rsa|ed25519|ecdsa|dsa)|"
    r".*\.(pem|p12|pfx|key|kdbx)|credentials(\.json)?|"
    r"secrets?\.(json|ya?ml|toml)|\.netrc|\.git-credentials)$",
    re.IGNORECASE,
)

COAUTHOR_RX = re.compile(r"^[ \t]*co-authored-by[ \t]*:.*$", re.IGNORECASE | re.MULTILINE)
BLOCKED_IDENTITY_RX = re.compile(r"\b(?:claude|anthropic)\b", re.IGNORECASE)
HOOK_MARKER = "# vectraos-strip-coauthors"
HOOK_SCRIPT = f"""#!/usr/bin/env python3
{HOOK_MARKER}
import pathlib, re, sys

path = pathlib.Path(sys.argv[1])
text = path.read_text(encoding="utf-8", errors="replace")
rx = re.compile(r"^[ \\t]*co-authored-by[ \\t]*:.*$", re.IGNORECASE | re.MULTILINE)
removed = rx.findall(text)
if removed:
    cleaned = rx.sub("", text)
    cleaned = re.sub(r"\\n{{3,}}", "\\n\\n", cleaned).strip() + "\\n"
    path.write_text(cleaned, encoding="utf-8")
    print(f"commit-msg hook: stripped {{len(removed)}} Co-Authored-By line(s)", file=sys.stderr)
"""

GITHUB_URL_RX = re.compile(
    r"(?:https://(?:[^/@]+@)?github\.com/|(?:ssh://)?git@github\.com[:/])([\w.-]+/[\w.-]+?)(?:\.git)?/?"
)
TAG_RX = re.compile(r"v?\d+(\.\d+){0,2}([-.]\w+)*")

COLOUR = sys.stdout.isatty() and "NO_COLOR" not in os.environ


def paint(code, text):
    return f"\033[{code}m{text}\033[0m" if COLOUR else text


def step(text):
    print("\n" + paint("1;36", "==> " + text))


def fine(text):
    print(paint("32", "  ok  ") + text)


def warn(text):
    print(paint("33", " warn ") + text)


def note(text):
    print("      " + text)


def stop(text):
    sys.exit("\n" + paint("1;31", "Stopped: ") + text)


def run(*cmd, check=True, show=False, text_in=None, cwd=ROOT):
    """Run a command inside the repository directory with UTF-8 decoding."""
    r = subprocess.run(
        [str(c) for c in cmd],
        cwd=cwd,
        text=True,
        encoding="utf-8",
        errors="replace",
        input=text_in,
        stdout=None if show else subprocess.PIPE,
        stderr=None if show else subprocess.PIPE,
    )
    if check and r.returncode:
        detail = "" if show else "\n" + ((r.stderr or "") + ("\n" + r.stdout if r.stderr and r.stdout else r.stdout or "")).strip()
        stop(f"“{' '.join(map(str, cmd[:4]))} …” failed.{detail}")
    return r


def git_gh(*args, check=True, show=False):
    """Run git using gh's credential helper for GitHub HTTPS operations."""
    gh_bin = shutil.which("gh") or "gh"
    helper = f"!{shlex.quote(gh_bin)} auth git-credential"
    return run(
        "git",
        "-c",
        "credential.helper=",
        "-c",
        f"credential.helper={helper}",
        *args,
        check=check,
        show=show,
    )


def ask(question, default="", hint=None):
    """Prompt the user with a default; non-interactive sessions accept the default."""
    if not sys.stdin.isatty():
        return default
    suffix = f" [{default}]" if default and hint is None else (hint or "")
    try:
        return input(paint("1", f"  ?   {question}{suffix}: ")).strip() or default
    except (EOFError, KeyboardInterrupt):
        stop("cancelled; nothing was uploaded.")


def yes(question, default=True, auto_yes=False):
    if auto_yes:
        return True
    hint = " [Y/n]" if default else " [y/N]"
    return ask(question, "y" if default else "n", hint).lower().startswith("y")


def has_git():
    return (ROOT / ".git").exists()


def git_dir():
    out = run("git", "rev-parse", "--git-dir").stdout.strip()
    p = pathlib.Path(out)
    return p if p.is_absolute() else ROOT / p


def current_branch(fallback=DEFAULT_BRANCH):
    if not has_git():
        return fallback
    return run("git", "branch", "--show-current", check=False).stdout.strip()


def has_commits():
    return has_git() and run("git", "rev-parse", "--verify", "-q", "HEAD", check=False).returncode == 0


def check_tools():
    step("Checking tools and GitHub sign-in")
    for name, hint in (
        ("git", "Install it with your package manager, e.g.: sudo pacman -S git"),
        ("gh", "Install GitHub CLI, e.g.: sudo pacman -S github-cli (https://cli.github.com)"),
    ):
        if not shutil.which(name):
            stop(f"“{name}” is not installed. {hint}")
        fine(run(name, "--version").stdout.splitlines()[0])

    status = run("gh", "auth", "status", "--hostname", "github.com", check=False)
    if status.returncode:
        note("You are not signed in to GitHub. Opening browser sign-in now.")
        if not sys.stdin.isatty():
            stop("sign in first with: gh auth login")
        subprocess.run(
            ["gh", "auth", "login", "--hostname", "github.com", "--git-protocol", "https", "--web"],
            cwd=ROOT,
        )
        status = run("gh", "auth", "status", "--hostname", "github.com", check=False)
        if status.returncode:
            stop("GitHub sign-in failed. Run: gh auth login")

    me = json.loads(run("gh", "api", "user").stdout)
    fine(f"signed in as {me['login']} (id {me['id']})")
    scopes_line = next(
        (line for line in (status.stdout + "\n" + status.stderr).splitlines() if "Token scopes:" in line),
        "",
    )
    if scopes_line:
        note(scopes_line.strip())
        if not re.search(r"'(?:public_)?repo'", scopes_line):
            warn("your gh token may be missing the 'repo' scope. Run: gh auth refresh -s repo")
    return me


def check_identity(me, dry):
    """Ensure commits carry your own GitHub identity and never an AI/blocked identity."""
    step("Checking commit identity")
    name = run("git", "config", "user.name", check=False).stdout.strip()
    mail = run("git", "config", "user.email", check=False).stdout.strip()

    if name and mail:
        if BLOCKED_IDENTITY_RX.search(name) or BLOCKED_IDENTITY_RX.search(mail):
            stop(
                f"git identity is set to {name} <{mail}>, which looks like an AI account.\n"
                f"  Fix it with:\n"
                f"    git config user.name \"{me.get('name') or me['login']}\"\n"
                f"    git config user.email \"{me['id']}+{me['login']}@users.noreply.github.com\""
            )
        fine(f"commits will be authored by {name} <{mail}>")
        noreply_expected = f"{me['id']}+{me['login']}@users.noreply.github.com"
        if mail.endswith("@users.noreply.github.com") and mail.lower() != noreply_expected.lower():
            warn(f"your noreply email differs from {noreply_expected}")
        return (name, mail)

    noreply = f"{me['id']}+{me['login']}@users.noreply.github.com"
    note("Every commit permanently stores a public name and e-mail address.")
    note("The default noreply address links commits to your GitHub account without exposing your personal e-mail.")
    name = name or ask("Your name for commits", me.get("name") or me["login"])
    mail = mail or ask("E-mail address for commits", noreply)
    if BLOCKED_IDENTITY_RX.search(name) or BLOCKED_IDENTITY_RX.search(mail):
        stop(f"refusing to use blocked identity: {name} <{mail}>")
    if not dry and has_git():
        run("git", "config", "user.name", name)
        run("git", "config", "user.email", mail)
    fine(f"using {name} <{mail}>")
    return (name, mail)


def check_repo_state(branch_override=None, allow_issues=False):
    """Detect detached HEAD or interrupted merge/rebase/cherry-pick states."""
    if not has_git():
        return branch_override or DEFAULT_BRANCH

    gdir = git_dir()
    in_progress = [
        label
        for marker, label in (
            ("MERGE_HEAD", "merge"),
            ("REBASE_HEAD", "rebase"),
            ("rebase-merge", "rebase"),
            ("rebase-apply", "rebase"),
            ("CHERRY_PICK_HEAD", "cherry-pick"),
            ("REVERT_HEAD", "revert"),
        )
        if (gdir / marker).exists()
    ]
    if in_progress:
        msg = f"a git {', '.join(sorted(set(in_progress)))} is currently in progress. Finish or abort it first."
        if allow_issues:
            warn(msg)
        else:
            stop(msg)

    branch = current_branch(fallback="")
    if not branch:
        msg = "HEAD is detached (not on a branch). Switch to a branch first, e.g.: git switch main"
        if allow_issues:
            warn(msg)
            return branch_override or ""
        stop(msg)

    if branch_override and branch_override != branch:
        msg = f"current branch is '{branch}', not '--branch {branch_override}'. Switch branches first."
        if allow_issues:
            warn(msg)
        else:
            stop(msg)
    return branch


def candidates():
    """Return sorted relative paths of files that git would track (respecting .gitignore)."""
    if has_git():
        out = run("git", "ls-files", "-z", "--cached", "--others", "--exclude-standard").stdout
    else:
        out = listing_without_git()
    result = []
    for rel in sorted({f for f in out.split("\0") if f}):
        p = ROOT / rel
        if p.exists() or p.is_symlink():
            result.append(rel)
    return result


def listing_without_git():
    """Enumerate files respecting .gitignore before a .git directory exists."""
    with tempfile.TemporaryDirectory() as tmp:
        init = subprocess.run(["git", "init", "-q", tmp], capture_output=True, text=True, encoding="utf-8", errors="replace")
        if init.returncode:
            stop("could not create a temporary git index to inspect files:\n" + init.stderr.strip())
        res = subprocess.run(
            ["git", f"--git-dir={tmp}/.git", f"--work-tree={ROOT}", "ls-files", "-z", "--others", "--exclude-standard"],
            cwd=ROOT,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        if res.returncode:
            stop("could not list files with git:\n" + res.stderr.strip())
        return res.stdout


def check_files():
    step("Scanning files before upload")
    files = candidates()
    if not files:
        stop("no files found to upload.")

    bad = []
    symlinks = []
    total = 0
    for rel in files:
        p = ROOT / rel
        if p.is_symlink():
            symlinks.append(f"{rel} -> {os.readlink(p)}")
            continue
        if not p.is_file():
            continue
        size = p.stat().st_size
        total += size
        if size > BIG_FILE_BYTES:
            bad.append(f"{rel}: {size >> 20} MB exceeds the {BIG_FILE_BYTES >> 20} MB limit. Add it to .gitignore")
        elif SECRET_NAMES.search(rel):
            bad.append(f"{rel}: filename commonly holds passwords or keys. Add it to .gitignore")
        else:
            data = p.read_bytes()
            for label, rx in SECRETS:
                if rx.search(data):
                    bad.append(f"{rel}: contains what looks like {label}")

    if bad:
        stop("these files must not be pushed publicly:\n  - " + "\n  - ".join(bad))

    counts = {}
    for rel in files:
        top = rel.split("/")[0] if "/" in rel else "(root)"
        counts[top] = counts.get(top, 0) + 1
    fine(
        f"{len(files)} files, {total / 1e6:.1f} MB: "
        + ", ".join(f"{k} {v}" for k, v in sorted(counts.items(), key=lambda item: -item[1]))
    )
    fine("no secrets, keys, or oversized files detected")
    if symlinks:
        warn(f"{len(symlinks)} symlink(s) present (skipped content scan): " + ", ".join(symlinks[:5]))
    for required in ("README.md", "LICENSE"):
        if required not in files:
            warn(f"{required} is missing from the repository")


def clean_message(message, allow_coauthor=False):
    """Strip Co-Authored-By trailers unless explicitly allowed."""
    if allow_coauthor:
        return message.strip()
    removed = COAUTHOR_RX.findall(message)
    if not removed:
        return message.strip()
    cleaned = COAUTHOR_RX.sub("", message)
    cleaned = re.sub(r"\n{3,}", "\n\n", cleaned).strip()
    warn(f"stripped {len(removed)} Co-Authored-By trailer(s): " + "; ".join(line.strip() for line in removed))
    if not cleaned:
        stop("commit message is empty after stripping Co-Authored-By line(s).")
    return cleaned


def show_changes(lines, limit=30):
    labels = {"??": "new", "A": "add", "M": "mod", "D": "del", "R": "ren", "C": "cpy", "T": "typ"}
    for line in lines[:limit]:
        code = line[:2].strip()
        path = line[3:]
        tag = labels.get(code, labels.get(code[:1], code or "chg"))
        print(f"      [{tag:3}] {path}")
    if len(lines) > limit:
        note(f"… and {len(lines) - limit} more file(s)")


def commit_changes(message, message_file, who, branch, dry, allow_coauthor, auto_yes):
    step("Saving changes to git")
    if not has_git():
        if dry:
            note(f"would initialize a new git repository on branch '{branch}'")
            msg = load_message(message, message_file, first=True, allow_coauthor=allow_coauthor, dry=True)
            note(f"would commit all files as “{msg.splitlines()[0]}”")
            return
        run("git", "init", "-q", "-b", branch)
        fine(f"initialized git repository on branch '{branch}'")

    if who and not dry:
        run("git", "config", "user.name", who[0])
        run("git", "config", "user.email", who[1])

    changed = [line for line in run("git", "status", "--porcelain", "-uall").stdout.splitlines() if line]
    first = not has_commits()
    if not changed and not first:
        fine("working tree is clean; nothing new to commit")
        return

    if changed:
        show_changes(changed)
        if not first:
            diff_stat = run("git", "diff", "--stat", check=False).stdout.strip()
            staged_stat = run("git", "diff", "--cached", "--stat", check=False).stdout.strip()
            for block in (staged_stat, diff_stat):
                if block:
                    summary = block.splitlines()[-1].strip()
                    note(f"summary: {summary}")
    else:
        note("no files changed, creating initial commit")

    msg = load_message(message, message_file, first=first, allow_coauthor=allow_coauthor, dry=dry)
    if dry:
        note(f"would stage and commit {len(changed)} file(s) as “{msg.splitlines()[0]}”")
        return

    if not message and not message_file and not auto_yes and sys.stdin.isatty():
        if not yes(f"Commit {len(changed)} file(s) with message “{msg.splitlines()[0]}”?"):
            stop("cancelled before committing.")

    run("git", "add", "--all")
    run("git", "commit", "-q", "-F", "-", text_in=msg + "\n")
    latest = run("git", "log", "-1", "--format=%h %s").stdout.strip()
    fine(f"committed {len(changed)} file(s): {latest}")


def load_message(message, message_file, first, allow_coauthor, dry):
    if message and message_file:
        stop("use either -m/--message or -F/--message-file, not both.")
    if message_file:
        p = pathlib.Path(message_file)
        if not p.is_file():
            stop(f"message file not found: {p}")
        raw = p.read_text(encoding="utf-8")
    elif message is not None:
        raw = message
    else:
        default = "First public version of VectraOS" if first else time.strftime("Update (%-d %B %Y)")
        raw = default if dry else ask("Commit message", default)
    if not raw.strip():
        stop("commit message cannot be empty.")
    return clean_message(raw, allow_coauthor=allow_coauthor)


def parse_github_remote(url):
    m = GITHUB_URL_RX.fullmatch(url.strip())
    return m[1] if m else None


def apply_repo_metadata(full, dry):
    """Apply description, topics, and repository settings on GitHub."""
    if dry:
        note(f"would set description, {len(TOPICS)} topics, and repository feature flags on {full}")
        return

    payload = {"description": ABOUT, **REPO_SETTINGS}
    res = run("gh", "api", "-X", "PATCH", f"repos/{full}", "--input", "-", text_in=json.dumps(payload), check=False)
    if res.returncode:
        warn(f"could not update repository settings:\n{(res.stderr or res.stdout).strip()}")
    else:
        fine("updated description and repository settings")

    topics_res = run(
        "gh",
        "api",
        "-X",
        "PUT",
        f"repos/{full}/topics",
        "--input",
        "-",
        text_in=json.dumps({"names": TOPICS}),
        check=False,
    )
    if topics_res.returncode:
        warn(f"could not update topics:\n{(topics_res.stderr or topics_res.stdout).strip()}")
    else:
        fine(f"synced {len(TOPICS)} topics")


def query_github_repo(full):
    res = run(
        "gh",
        "repo",
        "view",
        full,
        "--json",
        "nameWithOwner,isEmpty,visibility,defaultBranchRef,url",
        check=False,
    )
    if res.returncode == 0:
        return json.loads(res.stdout)
    err = (res.stderr or res.stdout).strip()
    if "Could not resolve to a Repository" in err or "not found" in err.lower() or "HTTP 404" in err:
        return None
    stop(f"could not check https://github.com/{full}:\n{err}")


def ensure_repository(repo_arg, me, private, sync_meta, dry, auto_yes):
    """Ensure the GitHub repository exists, creating it on first run (or if previously deleted)."""
    step("Checking GitHub repository")
    origin_url = run("git", "config", "--get", "remote.origin.url", check=False).stdout.strip() if has_git() else ""
    if origin_url:
        full = parse_github_remote(origin_url)
        if not full:
            stop(f"remote 'origin' points to {origin_url}, which is not a GitHub repository.")
        info = query_github_repo(full)
        if info:
            fine(f"connected to https://github.com/{info['nameWithOwner']} ({info['visibility'].lower()})")
            if sync_meta:
                apply_repo_metadata(info["nameWithOwner"], dry)
            return info["nameWithOwner"], True
        warn(f"remote 'origin' points to https://github.com/{full}, which does not exist on GitHub yet.")
    else:
        full = repo_arg if "/" in repo_arg else f"{me['login']}/{repo_arg}"
        info = query_github_repo(full)
        if info:
            if not info["isEmpty"]:
                stop(
                    f"{info['nameWithOwner']} already exists on GitHub and is not empty, "
                    f"but this folder has no 'origin' remote.\n"
                    f"  Choose another name with --repo NAME, or connect it manually:\n"
                    f"    git remote add origin https://github.com/{info['nameWithOwner']}.git\n"
                    f"    git pull --rebase origin {DEFAULT_BRANCH}"
                )
            fine(f"found empty repository https://github.com/{info['nameWithOwner']}")
            if not dry and has_git():
                run("git", "remote", "add", "origin", f"https://github.com/{info['nameWithOwner']}.git")
            if sync_meta:
                apply_repo_metadata(info["nameWithOwner"], dry)
            return info["nameWithOwner"], True

    visibility_word = "private" if private else "public"
    if dry:
        note(f"would create https://github.com/{full} ({visibility_word}) with description, {len(TOPICS)} topics, and settings")
        return full, False

    if not yes(f"Create https://github.com/{full} ({visibility_word})?", default=True, auto_yes=auto_yes):
        stop("cancelled; repository was not created.")

    if "/" in full:
        owner, repo_name = full.split("/", 1)
    else:
        owner, repo_name = me["login"], full

    if owner.lower() == me["login"].lower():
        create_endpoint = "user/repos"
    else:
        create_endpoint = f"orgs/{owner}/repos"

    create_payload = {
        "name": repo_name,
        "description": ABOUT,
        "private": bool(private),
        "auto_init": False,
        **REPO_SETTINGS,
    }
    res = run("gh", "api", "-X", "POST", create_endpoint, "--input", "-", text_in=json.dumps(create_payload), check=False)
    if res.returncode:
        stop(f"could not create https://github.com/{full}:\n{(res.stderr or res.stdout).strip()}")
    created = json.loads(res.stdout)
    full = created["full_name"]
    fine(f"created {created['html_url']} ({visibility_word})")

    apply_repo_metadata(full, dry=False)
    if not origin_url and has_git():
        run("git", "remote", "add", "origin", f"https://github.com/{full}.git")
        fine(f"configured remote origin -> https://github.com/{full}.git")
    return full, False


def check_unpushed_commits(remote_exists, branch, allow_coauthor):
    """Block pushes containing Co-Authored-By trailers or blocked identities."""
    if not has_commits():
        return
    if remote_exists and run("git", "rev-parse", "--verify", "-q", f"refs/remotes/origin/{branch}", check=False).returncode == 0:
        rev_range = f"origin/{branch}..HEAD"
    else:
        rev_range = "HEAD"

    log = run(
        "git",
        "log",
        rev_range,
        "--format=%H%x1f%an <%ae>%x1f%cn <%ce>%x1f%B%x1e",
        check=False,
    ).stdout
    if not log.strip():
        return

    problems = []
    for record in log.split("\x1e"):
        record = record.strip("\n")
        if not record:
            continue
        parts = record.split("\x1f", 3)
        if len(parts) < 4:
            continue
        sha, author, committer, body = parts
        short = sha[:7]
        if BLOCKED_IDENTITY_RX.search(author):
            problems.append(f"{short}: blocked author identity ({author})")
        if BLOCKED_IDENTITY_RX.search(committer):
            problems.append(f"{short}: blocked committer identity ({committer})")
        if not allow_coauthor:
            trailers = COAUTHOR_RX.findall(body)
            if trailers:
                problems.append(f"{short}: contains trailer(s): " + "; ".join(t.strip() for t in trailers))

    if problems:
        stop(
            "refusing to push commit(s) that would add another contributor:\n  - "
            + "\n  - ".join(problems)
            + "\n  Remove them first (for the latest commit: git commit --amend; for older ones: git rebase -i)."
            + "\n  (Or pass --allow-coauthor if you genuinely want to keep them.)"
        )
    fine("unpushed commit history is clean (no Co-Authored-By trailers or blocked identities)")


def remote_sync_counts(branch, allow_fetch=True):
    """Return (behind, ahead, remote_branch_exists), fetching only when allow_fetch is True."""
    ls = git_gh("ls-remote", "--heads", "origin", branch, check=False)
    if ls.returncode or not ls.stdout.strip():
        return 0, 0, False
    remote_sha = ls.stdout.split()[0]
    if allow_fetch:
        git_gh("fetch", "-q", "origin", branch, check=False)
        target = f"origin/{branch}"
    else:
        head_res = run("git", "rev-parse", "--verify", "-q", "HEAD", check=False)
        if head_res.returncode == 0 and head_res.stdout.strip() == remote_sha:
            return 0, 0, True
        if run("git", "cat-file", "-e", f"{remote_sha}^{{commit}}", check=False).returncode != 0:
            return -1, -1, True
        target = remote_sha
    counts = run("git", "rev-list", "--left-right", "--count", f"{target}...HEAD", check=False)
    if counts.returncode:
        return 0, 0, True
    behind, ahead = map(int, counts.stdout.split())
    return behind, ahead, True


def push_branch(full, branch, remote_exists, dry, allow_coauthor, just_created=False):
    step(f"Pushing branch '{branch}'")
    if dry:
        note(f"would push '{branch}' to https://github.com/{full}")
        return

    if remote_exists:
        behind, ahead, branch_on_remote = remote_sync_counts(branch)
        if branch_on_remote:
            if behind > 0:
                stop(
                    f"origin/{branch} has {behind} commit(s) not present locally (local is ahead by {ahead}).\n"
                    f"  Integrate remote changes first: git pull --rebase origin {branch}\n"
                    f"  Nothing was overwritten."
                )
            check_unpushed_commits(remote_exists=True, branch=branch, allow_coauthor=allow_coauthor)
            if ahead == 0:
                fine(f"already up to date with origin/{branch}")
                return
            note(f"uploading {ahead} commit(s) to origin/{branch} …")
        else:
            check_unpushed_commits(remote_exists=False, branch=branch, allow_coauthor=allow_coauthor)
            note(f"publishing new branch '{branch}' …")
    else:
        check_unpushed_commits(remote_exists=False, branch=branch, allow_coauthor=allow_coauthor)
        note(f"publishing initial branch '{branch}' …")

    r = git_gh("push", "--set-upstream", "origin", branch, check=False, show=True)
    if r.returncode:
        stop(
            f"push to origin/{branch} failed.\n"
            f"  If GitHub rejected a non-fast-forward update, run: git pull --rebase origin {branch}\n"
            f"  Nothing was overwritten on GitHub."
        )

    if just_created:
        run("gh", "api", "-X", "PATCH", f"repos/{full}", "-f", f"default_branch={branch}", check=False)
    fine(f"pushed to https://github.com/{full}/tree/{branch}")


def verify_contributors(full, expected_login):
    step("Verifying GitHub contributors")
    res = run("gh", "api", f"repos/{full}/contributors?anon=1", check=False)
    if res.returncode:
        warn("could not query GitHub contributors API right now.")
        return
    try:
        data = json.loads(res.stdout) if res.stdout.strip() else []
    except json.JSONDecodeError:
        warn("could not parse GitHub contributors API response.")
        return
    if not data:
        note("GitHub has not finished indexing contributors yet (normal right after a first push).")
        return

    logins = [entry.get("login") or entry.get("name") or "unknown" for entry in data]
    extras = [name for name in logins if name.lower() != expected_login.lower()]
    if extras:
        warn("unexpected contributor(s) reported by GitHub: " + ", ".join(logins))
    else:
        fine(f"only {expected_login} is listed as a contributor ({data[0].get('contributions', 1)} contribution(s))")


def default_release_notes(full, tag, asset_name, size_bytes):
    size_mb = size_bytes / (1024 * 1024)
    return f"""The release of VectraOS {tag.lstrip('v')}: a desktop operating system written from scratch, with its own kernel, file system, desktop, browser, office apps, code editor and installer.

**{asset_name}** ({size_mb:.0f} MB) is for PCs with a 64-bit Intel or AMD processor and at least 512 MB of memory. It runs from a USB stick without changing the computer; the installer is on the desktop.

## Try it in a window

```sh
qemu-system-x86_64 -accel kvm -cpu host -m 512 -smp 2 -cdrom {asset_name} \\
    -device qemu-xhci -device usb-tablet -nic user,model=virtio-net-pci
```

## Write it to a USB stick

This erases the stick. Replace `sdX` with the name that `lsblk` shows for it.

```sh
sudo dd if={asset_name} of=/dev/sdX bs=4M status=progress conv=fsync
```

On Windows, use balenaEtcher or Rufus (DD mode). Secure Boot has to be off.

Check the download first: `sha256sum -c {asset_name}.sha256`

## Before you install it

VectraOS is a hobby project. It has been started on very few real computers; almost all tests ran in virtual machines (QEMU). It has no Wi-Fi, Bluetooth, 3D graphics or sleep. Please read [what works and what does not](https://github.com/{full}#what-works-and-what-does-not), and do not install it on the only computer you have.

## Licences and sources

VectraOS is licensed under the GPL, version 3 or later; its source is the code of this release. The ISO also contains unchanged packages of Alpine Linux with the full programming languages, some of them under the GPL or LGPL. Their exact versions are in [tools/langs.lock](https://github.com/{full}/blob/{tag}/tools/langs.lock). Their recipes and patches are at <https://gitlab.alpinelinux.org/alpine/aports>, the original archives at <https://distfiles.alpinelinux.org/distfiles/edge/>. All parts made by others are listed in [docs/THIRD-PARTY.md](https://github.com/{full}/blob/{tag}/docs/THIRD-PARTY.md).
"""


def publish_release(full, branch, tag, iso_path, notes_path, prerelease, draft, dry, auto_yes):
    step(f"Publishing release {tag}")
    if not iso_path.is_file():
        stop(f"{iso_path} does not exist. Build it first with: make iso")

    size = iso_path.stat().st_size
    if size >= MAX_RELEASE_ASSET_BYTES:
        stop(f"{iso_path.name} is {size / 2**30:.2f} GB; GitHub release assets must be under 2 GiB.")

    iso_mtime = iso_path.stat().st_mtime
    newer = []
    for rel in candidates():
        if not any(rel == prefix or rel.startswith(prefix) for prefix in ISO_INPUT_PATHS):
            continue
        p = ROOT / rel
        if p.is_file() and not p.is_symlink() and p.stat().st_mtime > iso_mtime:
            newer.append(rel)
    if newer:
        msg = f"{len(newer)} ISO input file(s) are newer than {iso_path.name} (e.g. {newer[0]})."
        if dry:
            warn(msg)
        elif not yes(f"{msg} Publish this ISO anyway?", default=False, auto_yes=False):
            stop("rebuild first with: make iso")

    if has_git():
        local_tag = run("git", "rev-parse", "--verify", "-q", f"refs/tags/{tag}", check=False)
        if local_tag.returncode == 0:
            head_sha = run("git", "rev-parse", "HEAD").stdout.strip()
            if local_tag.stdout.strip() != head_sha:
                stop(
                    f"local tag '{tag}' already exists and points to {local_tag.stdout.strip()[:7]}, "
                    f"not HEAD ({head_sha[:7]}). Choose a new release tag."
                )

    note(f"computing SHA-256 of {iso_path.name} ({size / 2**20:.0f} MB) …")
    digest = hashlib.sha256()
    with open(iso_path, "rb") as fh:
        while chunk := fh.read(1 << 20):
            digest.update(chunk)
    sha_hex = digest.hexdigest()

    asset_name = f"vectraos-{tag.lstrip('v')}-x86_64.iso"
    if notes_path:
        np = pathlib.Path(notes_path)
        if not np.is_file():
            stop(f"release notes file not found: {np}")
        notes_text = np.read_text(encoding="utf-8")
    else:
        notes_text = default_release_notes(full, tag, asset_name, size)

    if dry:
        note(f"would publish {asset_name} (SHA-256 {sha_hex}) on {full} targeting '{branch}'")
        if prerelease:
            note("would mark release as prerelease")
        if draft:
            note("would save release as draft")
        note("release notes preview:\n\n" + notes_text)
        return

    if run("gh", "release", "view", tag, "--repo", full, check=False).returncode == 0:
        stop(f"release '{tag}' already exists on GitHub. Choose the next version or delete it first.")

    if not yes(f"Publish release {tag} with {asset_name} ({size / 2**20:.0f} MB)?", default=True, auto_yes=auto_yes):
        stop("release cancelled; commit push was already completed.")

    dist_dir = ROOT / "dist"
    dist_dir.mkdir(exist_ok=True)
    asset_path = dist_dir / asset_name
    if not asset_path.exists() or not asset_path.samefile(iso_path):
        tmp_asset = dist_dir / (asset_name + ".new")
        try:
            os.link(iso_path, tmp_asset)
        except OSError:
            shutil.copyfile(iso_path, tmp_asset)
        os.replace(tmp_asset, asset_path)
    sha_path = dist_dir / f"{asset_name}.sha256"
    sha_path.write_text(f"{sha_hex}  {asset_name}\n", encoding="utf-8")

    cmd = [
        "gh",
        "release",
        "create",
        tag,
        asset_path,
        sha_path,
        "--repo",
        full,
        "--target",
        branch,
        "--title",
        f"VectraOS {tag.lstrip('v')}",
        "--notes-file",
        "-",
    ]
    if prerelease:
        cmd.append("--prerelease")
    if draft:
        cmd.append("--draft")
    if not prerelease and not draft:
        cmd.append("--latest")

    note("uploading release assets (this may take a couple of minutes for a ~700 MB ISO) …")
    run(*cmd, show=True, text_in=notes_text)
    if has_git():
        git_gh("fetch", "-q", "origin", f"refs/tags/{tag}:refs/tags/{tag}", check=False)
    fine(f"published https://github.com/{full}/releases/tag/{tag}")


def install_hook():
    step("Installing local git commit-msg hook")
    if not has_git():
        stop("this folder is not a git repository yet. Run python3 push_to_github.py first.")
    hooks_dir = git_dir() / "hooks"
    hooks_dir.mkdir(parents=True, exist_ok=True)
    hook_path = hooks_dir / "commit-msg"
    if hook_path.exists():
        existing = hook_path.read_text(encoding="utf-8", errors="replace")
        if HOOK_MARKER not in existing:
            stop(f"{hook_path} already exists and was not created by this script. Not overwriting it.")
    hook_path.write_text(HOOK_SCRIPT, encoding="utf-8")
    hook_path.chmod(hook_path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    fine(f"installed {hook_path} (automatically strips Co-Authored-By lines on manual git commits)")


def show_status(me, repo_arg, branch_override):
    check_identity(me, dry=True)
    branch = check_repo_state(branch_override, allow_issues=True)
    check_files()

    step("Local git status")
    if not has_git():
        note("not initialized as a git repository yet (first run will create it)")
    else:
        changed = [line for line in run("git", "status", "--porcelain", "-uall").stdout.splitlines() if line]
        if changed:
            note(f"{len(changed)} uncommitted change(s):")
            show_changes(changed)
        else:
            fine("working tree is clean")
        if has_commits():
            fine("HEAD: " + run("git", "log", "-1", "--format=%h %s (%an <%ae>)").stdout.strip())

    step("GitHub status")
    origin_url = run("git", "config", "--get", "remote.origin.url", check=False).stdout.strip() if has_git() else ""
    full = parse_github_remote(origin_url) if origin_url else (repo_arg if "/" in repo_arg else f"{me['login']}/{repo_arg}")
    info = query_github_repo(full) if full else None
    if not info:
        warn(f"repository https://github.com/{full} does not exist on GitHub yet")
        return

    fine(f"https://github.com/{info['nameWithOwner']} ({info['visibility'].lower()}, empty={info['isEmpty']})")
    if origin_url and branch:
        behind, ahead, exists = remote_sync_counts(branch, allow_fetch=False)
        if exists:
            if behind < 0 or ahead < 0:
                note(f"branch '{branch}' exists on GitHub with commits not fetched locally (run: git fetch origin {branch})")
            else:
                fine(f"branch '{branch}': {ahead} ahead, {behind} behind origin/{branch}")
            check_unpushed_commits(remote_exists=True, branch=branch, allow_coauthor=False)
        else:
            note(f"branch '{branch}' is not on GitHub yet")
    latest_rel = run("gh", "release", "view", "--repo", info["nameWithOwner"], "--json", "tagName,name,isDraft", check=False)
    if latest_rel.returncode == 0:
        rel = json.loads(latest_rel.stdout)
        fine(f"latest release: {rel['name']} ({rel['tagName']}, draft={rel['isDraft']})")
    else:
        note("no published releases yet")
    verify_contributors(info["nameWithOwner"], me["login"])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-m", "--message", help="commit message (one line)")
    ap.add_argument("-F", "--message-file", help="read a multi-line commit message from a file")
    ap.add_argument("--repo", default=DEFAULT_REPO, help=f"GitHub repository name or owner/name (default: {DEFAULT_REPO})")
    ap.add_argument("--private", action="store_true", help="create the repository as private on first run")
    ap.add_argument("--branch", help=f"require/use this branch name (default: current branch or {DEFAULT_BRANCH})")
    ap.add_argument("--dry-run", action="store_true", help="show what would happen without changing anything")
    ap.add_argument("--status", action="store_true", help="show read-only status and exit")
    ap.add_argument("--no-push", action="store_true", help="commit locally only; skip pushing to GitHub")
    ap.add_argument("--sync-meta", action="store_true", help="update description, topics, and repo settings on GitHub")
    ap.add_argument("--release", metavar="TAG", help="publish the ISO and SHA-256 checksum as a release, e.g. v1.1")
    ap.add_argument("--iso", type=pathlib.Path, default=ROOT / "build/vectra.iso", help="ISO file to release")
    ap.add_argument("--notes", help="Markdown file with custom release notes")
    ap.add_argument("--prerelease", action="store_true", help="mark the release as a prerelease")
    ap.add_argument("--draft", action="store_true", help="save the release as a draft")
    ap.add_argument("--allow-coauthor", action="store_true", help="keep Co-Authored-By trailers instead of stripping them")
    ap.add_argument("--install-hook", action="store_true", help="install a local commit-msg hook to strip Co-Authored-By lines")
    ap.add_argument("-y", "--yes", action="store_true", help="accept confirmation prompts automatically")
    args = ap.parse_args()

    sys.stdout.reconfigure(line_buffering=True)
    if args.release and not TAG_RX.fullmatch(args.release):
        ap.error("release tag must look like v1.0, v1.2.3, or v1.0-rc1")
    if args.prerelease and args.draft:
        ap.error("choose either --prerelease or --draft, not both")

    if args.install_hook:
        install_hook()
        return

    me = check_tools()
    if args.status:
        show_status(me, args.repo, args.branch)
        return

    who = check_identity(me, args.dry_run)
    branch = check_repo_state(args.branch)
    check_files()
    commit_changes(args.message, args.message_file, who, branch, args.dry_run, args.allow_coauthor, args.yes)

    if args.no_push:
        if args.release:
            stop("--no-push cannot be combined with --release.")
        print("\n" + paint("1;32", "Done (local commit only)."))
        return

    full, remote_exists = ensure_repository(args.repo, me, args.private, args.sync_meta, args.dry_run, args.yes)
    push_branch(full, branch, remote_exists, args.dry_run, args.allow_coauthor, just_created=not remote_exists)

    if not args.dry_run:
        verify_contributors(full, me["login"])

    if args.release:
        publish_release(
            full,
            branch,
            args.release,
            args.iso.resolve(),
            args.notes,
            args.prerelease,
            args.draft,
            args.dry_run,
            args.yes,
        )

    label = "Nothing was changed (--dry-run)." if args.dry_run else "Done."
    print("\n" + paint("1;32", label) + f" https://github.com/{full}")


if __name__ == "__main__":
    main()
