#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Puts the texts of Vectra System Guide (assets/guide/*.txt) into one file, and adds what the command line tools say about themselves.

usage: mkguide.py BOX OUT       BOX is a build of the tools that runs here

Lines of the texts, and of the result:
  # NAME        a group of entries
  @NAME [KIND]  an entry; KIND is empty for programs of box, otherwise shell, code, apps, topic, …
  = TEXT        what it is, in a few words        (taken from the tool when it is missing)
  : USAGE       how it is called                  (the same)
  -x TEXT       an option        * WORD TEXT     something else that can be given
  $ COMMAND :: TEXT    an example, which the test runs; "$!" for examples that must not run there
  > TASK :: COMMAND    how something is done; also ">!"
  ~ NAMES       have a look at these too
  anything else is a paragraph
In the result a tab stands between the two halves of a line, instead of " :: " or the space after an option."""

import pathlib, re, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def halves(x):
    """* -exec COMMAND {} \\; runs a command ...: the first word, and whatever follows it without small letters, belongs to the left side"""
    if x[:2] in ("$ ", "$!", "> ", ">!"):
        return x.replace(" :: ", "\t", 1)
    if x.startswith("-") and " " in x:
        return x.replace(" ", "\t", 1)
    if not x.startswith("* "):
        return x
    m = re.match(r"""\* ("[^"]+"|'[^']+'|\S+)(?: (?![^ ]*[,;:.] )(?:[^a-z\s]+|-[a-z]+|\S*\|\S*))* """, x)
    return x[: m.end() - 1] + "\t" + x[m.end() :] if m else x


def main():
    box, out = sys.argv[1:]
    own = {}
    names = subprocess.run([box, "--list"], capture_output=True, text=True, check=True).stdout.split()
    for n in names:
        t = subprocess.run([box, n, "--help"], capture_output=True, text=True, stdin=subprocess.DEVNULL).stdout
        m = re.match(r"(.*)\n\nusage: (.*)\n$", t)
        own[n] = m.groups() if m else ("", "")
    res, seen, refs = [], set(), []
    for f in sorted((ROOT / "assets/guide").glob("*.txt")):
        for entry in re.split(r"\n(?=[@#])", f.read_text().rstrip("\n")):
            head, *body = entry.split("\n")
            if head.startswith("#"):
                res.append(entry)
                continue
            m = re.fullmatch(r"@(.+?)(?: (shell|code|apps|topic|system|users|disks))?", head)
            name, kind = m[1], m[2]
            if name in seen:
                sys.exit(f"{f.name}: {name} is there twice")
            seen.add(name)
            if not any(x.startswith("= ") for x in body):
                if name not in own or not own[name][0]:
                    sys.exit(f"{f.name}: {name} needs a line with '= '")
                body = [f"= {own[name][0]}", f": {own[name][1]}"] + body
            for x in body:
                if x.startswith("~ "):
                    refs += [(name, y) for y in x[2:].split()]
            res.append("\n".join([f"@{name}" + (f" {kind}" if kind else "")] + [halves(x) for x in body]))
    bad = [f"{a} points to {b}" for a, b in refs if b not in seen]
    if bad:
        sys.exit("guide: " + ", ".join(bad))
    out = pathlib.Path(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(res) + "\n")
    print(f"guide: {len(seen)} entries, {out.stat().st_size} bytes")


main()
