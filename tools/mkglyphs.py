#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Made user/apps/glyphs.h once: names of letters in fonts and what they mean (Adobe Glyph List), the encodings of PDF files, and
the widths of the 14 fonts that every PDF reader has to know.

usage: mkglyphs.py GLYPHLIST ZAPFDINGBATS GHOSTSCRIPT_INIT FONTS > user/apps/glyphs.h
       (github.com/adobe-type-tools/agl-aglfn; Resource/Init of Ghostscript; a folder with the Nimbus fonts of URW)"""

import pathlib, re, struct, sys

agl, zapf, init, fonts = map(pathlib.Path, sys.argv[1:])
uni = {}
for f in (agl, zapf):
    for l in f.read_text().splitlines():
        if l and l[0] != "#":
            n, u = l.split(";")
            if len(n) > 1 or n.isalpha():
                uni[n] = int(u.split()[0], 16)
up, low = "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz"
num = "zero one two three four five six seven eight nine".split()
CFF = (
    [".notdef"]
    + "space exclam quotedbl numbersign dollar percent ampersand quoteright parenleft parenright asterisk plus comma hyphen period slash".split()
    + num
    + "colon semicolon less equal greater question at".split()
    + list(up)
    + "bracketleft backslash bracketright asciicircum underscore quoteleft".split()
    + list(low)
    + """braceleft bar braceright asciitilde exclamdown cent sterling fraction yen florin section currency quotesingle quotedblleft
guillemotleft guilsinglleft guilsinglright fi fl endash dagger daggerdbl periodcentered paragraph bullet quotesinglbase quotedblbase
quotedblright guillemotright ellipsis perthousand questiondown grave acute circumflex tilde macron breve dotaccent dieresis ring cedilla
hungarumlaut ogonek caron emdash AE ordfeminine Lslash Oslash OE ordmasculine ae dotlessi lslash oslash oe germandbls onesuperior logicalnot
mu trademark Eth onehalf plusminus Thorn onequarter divide brokenbar degree thorn threequarters twosuperior registered minus eth multiply
threesuperior copyright Aacute Acircumflex Adieresis Agrave Aring Atilde Ccedilla Eacute Ecircumflex Edieresis Egrave Iacute Icircumflex
Idieresis Igrave Ntilde Oacute Ocircumflex Odieresis Ograve Otilde Scaron Uacute Ucircumflex Udieresis Ugrave Yacute Ydieresis Zcaron aacute
acircumflex adieresis agrave aring atilde ccedilla eacute ecircumflex edieresis egrave iacute icircumflex idieresis igrave ntilde oacute
ocircumflex odieresis ograve otilde scaron uacute ucircumflex udieresis ugrave yacute ydieresis zcaron exclamsmall Hungarumlautsmall
dollaroldstyle dollarsuperior ampersandsmall Acutesmall parenleftsuperior parenrightsuperior twodotenleader onedotenleader""".split()
    + [n + "oldstyle" for n in num]
    + """commasuperior threequartersemdash periodsuperior questionsmall asuperior bsuperior centsuperior dsuperior esuperior isuperior lsuperior
msuperior nsuperior osuperior rsuperior ssuperior tsuperior ff ffi ffl parenleftinferior parenrightinferior Circumflexsmall hyphensuperior
Gravesmall""".split()
    + [c + "small" for c in up]
    + """colonmonetary onefitted rupiah Tildesmall exclamdownsmall centoldstyle Lslashsmall Scaronsmall Zcaronsmall Dieresissmall Brevesmall
Caronsmall Dotaccentsmall Macronsmall figuredash hypheninferior Ogoneksmall Ringsmall Cedillasmall questiondownsmall oneeighth threeeighths
fiveeighths seveneighths onethird twothirds zerosuperior foursuperior fivesuperior sixsuperior sevensuperior eightsuperior
ninesuperior""".split()
    + [n + "inferior" for n in num]
    + """centinferior dollarinferior periodinferior commainferior Agravesmall Aacutesmall Acircumflexsmall Atildesmall Adieresissmall Aringsmall
AEsmall Ccedillasmall Egravesmall Eacutesmall Ecircumflexsmall Edieresissmall Igravesmall Iacutesmall Icircumflexsmall Idieresissmall
Ethsmall Ntildesmall Ogravesmall Oacutesmall Ocircumflexsmall Otildesmall Odieresissmall OEsmall Oslashsmall Ugravesmall Uacutesmall
Ucircumflexsmall Udieresissmall Yacutesmall Thornsmall Ydieresissmall 001.000 001.001 001.002 001.003 Black Bold Book Light Medium
Regular Roman Semibold""".split()
)
assert len(CFF) == 391, len(CFF)
assert (
    CFF[150] == "onesuperior"
    and CFF[229] == "exclamsmall"
    and CFF[266] == "ff"
    and CFF[300] == "colonmonetary"
    and CFF[347] == "Agravesmall"
)
std = [0] * 256
for a, b, s in (
    (32, 126, 1),
    (161, 175, 96),
    (177, 180, 111),
    (182, 189, 115),
    (191, 191, 123),
    (193, 200, 124),
    (202, 203, 132),
    (205, 208, 134),
    (225, 225, 138),
    (227, 227, 139),
    (232, 235, 140),
    (241, 241, 144),
    (245, 245, 145),
    (248, 251, 146),
):
    for c in range(a, b + 1):
        std[c] = CFF[s + c - a]
name = {uni[n]: n for n in reversed(CFF) if n in uni}
name.update(
    {
        0x20AC: "Euro",
        0x2260: "notequal",
        0x221E: "infinity",
        0x2264: "lessequal",
        0x2265: "greaterequal",
        0x2202: "partialdiff",
        0x2211: "summation",
        0x220F: "product",
        0x3C0: "pi",
        0x222B: "integral",
        0x3A9: "Omega",
        0x2126: "Omega",
        0x221A: "radical",
        0x2248: "approxequal",
        0x2206: "Delta",
        0x25CA: "lozenge",
        0xB5: "mu",
        0xAD: "hyphen",
        0xA0: "space",
        0x2DC: "tilde",
        0x2C6: "circumflex",
        0xAF: "macron",
        0x2C9: "macron",
        0x2219: "periodcentered",
        0xB7: "periodcentered",
    }
)


def codec(c, fill=0):
    e = [0] * 256
    for i in range(32, 256):
        try:
            u = bytes([i]).decode(c)
        except UnicodeDecodeError:
            u = ""
        e[i] = name.get(ord(u), fill) if u and i != 127 else fill
    return e


win, mac = codec("cp1252", "bullet"), codec("mac_roman")
mac[0xDB] = "currency"


def ps(f):
    t = re.sub(r"%.*", "", (init / f).read_text()).split("Encoding", 1)[1]
    t = t.replace("StandardEncoding 0 32 getinterval aload pop", " /.notdef" * 32)
    return [0 if x == ".notdef" else x for x in re.findall(r"/(\S+)", t)][:256]


sym, ding = ps("gs_sym_e.ps"), ps("gs_dbt_e.ps")
assert sym[97] == "alpha" and ding[0x34] == "a20", (sym[95:99], ding[0x30:0x36])
for l in (sym, ding, std, win, mac, CFF):
    for n in l:
        if n and n not in uni:
            uni[n] = 0
all_ = sorted(uni, key=lambda s: s.encode())
at = {n: i for i, n in enumerate(all_)}


def index(b, p):  # of a CFF table: where the things are, and what follows
    n = struct.unpack(">H", b[p : p + 2])[0]
    if not n:
        return [], p + 2
    z = b[p + 2]
    o = [int.from_bytes(b[p + 3 + z * i : p + 3 + z * (i + 1)], "big") for i in range(n + 1)]
    d = p + 2 + z * (n + 1)
    return [(d + x, d + y) for x, y in zip(o, o[1:])], d + o[-1]


def otf(f):  # name -> width in thousandths
    b = (fonts / f).read_bytes()
    t = {
        b[12 + 16 * i : 16 + 16 * i]: struct.unpack(">II", b[20 + 16 * i : 28 + 16 * i])
        for i in range(struct.unpack(">H", b[4:6])[0])
    }
    em = struct.unpack(">H", b[t[b"head"][0] + 18 :][:2])[0]
    nh = struct.unpack(">H", b[t[b"hhea"][0] + 34 :][:2])[0]
    adv = lambda g: struct.unpack(">H", b[t[b"hmtx"][0] + 4 * min(g, nh - 1) :][:2])[0] * 1000 // em
    c = b[t[b"CFF "][0] :][: t[b"CFF "][1]]
    _, p = index(c, c[2])
    top, p = index(c, p)
    strs, p = index(c, p)
    op, st, i = {}, [], top[0][0]
    while i < top[0][1]:
        v = c[i]
        i += 1
        if v < 22:
            if v == 12:
                v = 1200 + c[i]
                i += 1
            op[v], st = st, []
        elif v == 28:
            st.append(struct.unpack(">h", c[i : i + 2])[0])
            i += 2
        elif v == 29:
            st.append(struct.unpack(">i", c[i : i + 4])[0])
            i += 4
        elif v == 30:
            while c[i] & 15 != 15 and c[i] >> 4 != 15:
                i += 1
            i += 1
            st.append(0)
        elif v < 247:
            st.append(v - 139)
        else:
            st.append((v - 247) * 256 + c[i] + 108 if v < 251 else -(v - 251) * 256 - c[i] - 108)
            i += 1
    n = len(index(c, op[17][0])[0])
    sid, p = [0], op[15][0]
    kind = c[p]
    p += 1
    while len(sid) < n:
        a = struct.unpack(">H", c[p : p + 2])[0]
        p += 2
        left = 0
        if kind:
            left = c[p] if kind == 1 else struct.unpack(">H", c[p : p + 2])[0]
            p += kind
        sid += range(a, a + left + 1)
    word = lambda s: CFF[s] if s < 391 else c[strs[s - 391][0] : strs[s - 391][1]].decode()
    return {word(s): adv(g) for g, s in enumerate(sid[:n])}


TEXT = "NimbusSans-Regular NimbusSans-Bold NimbusRoman-Regular NimbusRoman-Bold NimbusRoman-Italic NimbusRoman-BoldItalic".split()
have = sorted({at[n] for l in (std, win, mac, CFF[:229]) for n in l if n and uni[n]})
wide = [otf(f + ".otf") for f in TEXT]
assert [wide[0][c] for c in "space exclam quotedbl A W i eacute".split()] == [278, 278, 355, 667, 944, 222, 556]
symw, dingw = otf("StandardSymbolsPS.otf"), otf("D050000L.otf")


def table(t, n, v, per=30):
    v = list(v)
    out = [f"static const {t} {n}[] = {{"]
    out += ["    " + ", ".join(map(str, v[i : i + per])) + "," for i in range(0, len(v), per)]
    return "\n".join(out) + "\n};\n"


print("""// SPDX-License-Identifier: GPL-3.0-or-later AND BSD-3-Clause
// Made by tools/mkglyphs.py. The names and what they mean come from the Adobe Glyph List:
// Copyright 2002-2019 Adobe (http://www.adobe.com/). Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the conditions of the BSD 3-Clause license are met; see docs/THIRD-PARTY.md.
// clang-format off
#pragma once""")
print("static const char GN[] =  // the names in the order of their bytes, each with a zero behind it")
blob, off = "", []
line = '    "'
for n in all_:
    off.append(len(blob))
    blob += n + "\0"
    if len(line) > 150:
        print(line + '"')
        line = '    "'
    # a digit behind \\0 would become a part of it
    line += ('""' if n[:1].isdigit() and line[-1] == "0" else "") + n + "\\0"
print(line + '";')
line = None
assert len(blob) < 65536
print(f"enum {{ NGLYPHS = {len(all_)} }};")
print(table("u16", "GO", off))
print(table("u16", "GU", (uni[n] for n in all_)))
print(
    "// numbers of names, plus one; 0: nothing\nstatic const u16 ENC[5][256] = {  // Standard, WinAnsi, MacRoman, Symbol, ZapfDingbats"
)
for e in (std, win, mac, sym, ding):
    print("    {" + ", ".join(str(at[n] + 1 if n else 0) for n in (e + [0] * 256)[:256]) + "},")
print("};")
print(table("u16", "CFFSTR", (at[n] + 1 for n in CFF)))
print("// widths in thousandths: Helvetica, its bold one, Times, bold, italic, bold italic, for these names")
print(table("u16", "WG", have))
print(f"static const u16 WV[6][{len(have)}] = {{")
for w in wide:
    print("    {" + ", ".join(str(w.get(all_[g], 0)) for g in have) + "},")
print("};")
print(table("u16", "SYMW", (symw.get(n, 0) if n else 0 for n in (sym + [0] * 256)[:256])))
print(table("u16", "DINGW", (dingw.get(n, 0) if n else 0 for n in (ding + [0] * 256)[:256])))
