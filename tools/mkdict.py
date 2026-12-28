#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Packs the Open English WordNet (CC BY 4.0, https://en-word.net) for Vectra Dictionary: small, and readable in pieces.

usage: mkdict.py WORDNET.zip OUT          the archive with the JSON files of a release (…-json.zip)
       mkdict.py --words WORDNET.zip N    prints N everyday words for passphrases (user/apps/words.h)

The file, numbers little endian, "v" is a number of 7 bits per byte, "s" a text that ends with 0:
  head     "VXDICT1\\0", u32 words, senses, meanings, word blocks, meaning blocks, place of the two tables
  tables   for every word block:    u32 place, u32 packed size, s first word (folded)
           for every meaning block: u32 place, u32 packed size, u32 number of its first meaning
  blocks   deflate; words:    128 times: s word, s spoken forms ("GB bæŋk, US …"), s other forms ("mice, …"), v senses, and for each:
                              u8 kind (n v a s r), v meaning, s relations of the word ("a:good" opposite, "d:…" made from it,
                              "p:…" belongs to, "s:…" similar)
                    meanings: u8 kind, u8 field, s words, s text, s examples (lines), s more ("b:…" broader, "n:…" narrower,
                              "p:…" parts, "w:…" whole, "e:…" leads to, "c:…" causes, "l:…" like, "t:…" topic, "m:…" member of),
                              each a list with tabs
Both kinds of words are sorted by their folded spelling: small letters, without accents."""

import collections, json, struct, sys, unicodedata, zipfile, zlib

KINDS = {"n": 0, "v": 1, "a": 2, "s": 3, "r": 4}
WORDS, ROOM = 128, 24000
MORE = {
    "hypernym": "b", "instance_hypernym": "b", "mero_part": "p", "mero_substance": "p", "mero_member": "p", "entails": "e", "causes": "c",
    "similar": "l", "also": "l", "domain_topic": "t", "attribute": "l",
}  # fmt: skip
BACK = {"b": "n", "p": "w"}
LIMIT = {"n": 60, "w": 12, "p": 40}


def fold(s):
    s = "".join(c for c in unicodedata.normalize("NFKD", s) if not unicodedata.combining(c))
    return s.lower().replace("ß", "ss").replace("æ", "ae").replace("ø", "o").replace("’", "'")


def v(n):
    o = b""
    while n > 127:
        o += bytes([n & 127 | 128])
        n >>= 7
    return o + bytes([n])


def s(t):
    return t.replace("\0", "").encode() + b"\0"


def pack(b):
    z = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
    return z.compress(b) + z.flush()


def load(path):
    entries, syn = {}, {}
    with zipfile.ZipFile(path) as z:
        for n in sorted(z.namelist()):
            if not n.endswith(".json") or "frames" in n:
                continue
            d = json.loads(z.read(n))
            if "/entries-" in n:
                entries.update(d)
            else:
                field = n.rsplit("/", 1)[1][:-5]
                for k, x in d.items():
                    x["field"] = field
                    syn[k] = x
    return entries, syn


def text(d):
    return d if isinstance(d, str) else d.get("text", "")


def build(src, out):
    entries, syn = load(src)
    order = sorted(syn, key=lambda k: (syn[k]["field"], k))
    number = {k: i for i, k in enumerate(order)}
    fields = sorted({x["field"] for x in syn.values()})
    more = collections.defaultdict(lambda: collections.defaultdict(list))
    for k in order:
        for rel, c in MORE.items():
            for t in syn[k].get(rel, []):
                if t in syn:
                    more[k][c].append(syn[t]["members"][0])
                    if c in BACK:
                        more[t][BACK[c]].append(syn[k]["members"][0])
    owner = {e["id"]: w for w, ps in entries.items() for p in ps.values() for e in p["sense"]}

    blocks, first = [], []
    room = bytearray()
    for i, k in enumerate(order):
        x = syn[k]
        if not room:
            first.append(i)
        kind = KINDS[k[-1]]
        rel = "\n".join(
            c + ":" + "\t".join(dict.fromkeys(t))[:4000].rsplit("\t", 1)[0]
            if len("\t".join(t)) > 4000
            else c + ":" + "\t".join(list(dict.fromkeys(t))[: LIMIT.get(c, 30)])
            for c, t in more[k].items()
        )
        ex = "\n".join(
            text(e).strip().strip('"') + (f"\t{e['source']}" if isinstance(e, dict) and e.get("source") else "")
            for e in x.get("example", [])
        )
        room += (
            bytes([kind, fields.index(x["field"])])
            + s("\t".join(x["members"]))
            + s("; ".join(text(d) for d in x["definition"]))
            + s(ex)
            + s(rel)
        )
        if len(room) > ROOM:
            blocks.append(bytes(room))
            room = bytearray()
    if room:
        blocks.append(bytes(room))

    words, names, senses = [], [], 0
    room = bytearray()
    for i, w in enumerate(sorted(entries, key=lambda w: (fold(w), w))):
        if i % WORDS == 0:
            if room:
                words.append(bytes(room))
            room = bytearray()
            names.append(fold(w))
        said, forms, all_ = [], [], []
        for p, e in entries[w].items():
            for q in e.get("pronunciation", []):
                t = (q.get("variety", "") + " " + q["value"]).strip() if isinstance(q, dict) else q
                if t not in said:
                    said.append(t)
            forms += [f for f in e.get("form", []) if f not in forms]
            for x in e["sense"]:
                if x["synset"] not in number:
                    continue
                rel = []
                for name, c in (
                    ("antonym", "a"),
                    ("derivation", "d"),
                    ("pertainym", "p"),
                    ("similar", "s"),
                    ("participle", "p"),
                ):
                    t = [y for y in dict.fromkeys(owner.get(r, "") for r in x.get(name, [])) if y and y != w]
                    if t:
                        rel.append(c + ":" + "\t".join(t[:12]))
                all_.append(bytes([KINDS[x["synset"][-1]]]) + v(number[x["synset"]]) + s("\n".join(rel)))
        senses += len(all_)
        room += s(w) + s(", ".join(said)) + s(", ".join(forms)) + v(len(all_)) + b"".join(all_)
    words.append(bytes(room))

    head = 8 + 4 * 6
    packed_w, packed_m = [pack(b) for b in words], [pack(b) for b in blocks]
    size_t = sum(8 + len(s(n)) for n in names) + 12 * len(blocks)
    at, table, body = head + size_t, bytearray(), bytearray()
    for n, b in zip(names, packed_w):
        table += struct.pack("<II", at + len(body), len(b)) + s(n)
        body += b
    for i, b in zip(first, packed_m):
        table += struct.pack("<III", at + len(body), len(b), i)
        body += b
    with open(out, "wb") as f:
        f.write(
            b"VXDICT1\0"
            + struct.pack("<6I", len(entries), senses, len(order), len(words), len(blocks), size_t)
            + table
            + body
        )
    big = max(max(map(len, words)), max(map(len, blocks)))
    print(
        f"dictionary: {len(entries)} words, {senses} senses, {len(order)} meanings, {at + len(body)} bytes, largest block {big}, fields {' '.join(fields)}"
    )


def everyday(src, n):
    """Short words with many meanings are the ones that everybody knows."""
    entries, syn = load(src)
    # nothing that reads badly in a list of words somebody has to look at
    bad = set(
        """ass anal anus arse bang bastard bitch blood bloody bomb bone boob breast bugger bum butt chink cock coke corpse crack crap cripple cum
        damn dead death devil dick die dirt drug drunk dumb dung dyke erect fag fart fat fuck gay gun hell heroin hooker hump jap jerk kill knob
        knocker lay lust mount murder nail naked negro nigger nude organ orgy penis piss poison poof poop pot prick pussy queer rape screw semen
        sex sexy shag shit slave slut snatch spank spastic sperm strip suck suicide tart tit tramp urine virgin vomit wank war weed whore wound
        abuse attack drown fanny grave gypsy hang hash idiot joint junk kraut maim moron opium pee perv pimp pus racial randy skank smack
        stab stiff stool stoned torture tranny turd trash waste crap balls crush blow satan slay stroke stub finger""".split()
    )
    score = {}
    for w, ps in entries.items():
        if 4 <= len(w) <= 7 and w.isascii() and w.isalpha() and w.islower() and w not in bad:
            score[w] = (
                sum(len(p["sense"]) for p in ps.values())
                + sum(len(e.get("derivation", [])) > 0 for p in ps.values() for e in p["sense"]) * 0.5
            )
    best = sorted(score, key=lambda w: (-score[w], w))
    pick, seen = [], set()
    for w in best:
        if w[:4] in seen:  # four letters tell which word it is
            continue
        seen.add(w[:4])
        pick.append(w)
        if len(pick) == n:
            break
    return sorted(pick)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--words"]:
        w = everyday(sys.argv[2], int(sys.argv[3]))
        print(
            "// Everyday words for passphrases, chosen from the Open English WordNet (CC BY 4.0) by tools/mkdict.py --words"
        )
        print(f"#define NWORDS {len(w)}\nstatic const char WORDS[] =")
        line = ""
        for x in w:
            if len(line) + len(x) > 116:
                print(f'    "{line}"')
                line = ""
            line += x + " "
        print(f'    "{line}";')
    elif len(sys.argv) == 3:
        build(sys.argv[1], sys.argv[2])
    else:
        sys.exit(__doc__)
