# SPDX-License-Identifier: GPL-3.0-or-later
"""Vectra Ambience: mixes are kept as they were made, and the sounds are neither silent nor torn."""

import io, math, struct, wave

CONF = ".config/aura/ambience"
KEEP = {"AURA_KEEP": "1", "AURA_SEED": "3"}


def has(*want, no=()):
    def f(b):
        t = b.decode()
        for w in want:
            if w not in t:
                return f"{w!r} is missing in\n{t}"
        for w in no:
            if w in t:
                return f"{w!r} should not be in\n{t}"

    return f


def tone(secs=5):
    f = io.BytesIO()
    with wave.open(f, "wb") as w:
        w.setparams((2, 2, 48000, 0, "NONE", ""))
        w.writeframes(b"".join(struct.pack("<hh", *[int(9000 * math.sin(i * 0.05))] * 2) for i in range(48000 * secs)))
    return f.getvalue()


def sound(lo, hi, secs):
    def f(b):
        with wave.open(io.BytesIO(b)) as w:
            if (w.getnchannels(), w.getframerate(), w.getnframes()) != (2, 48000, 48000 * secs):
                return f"{w.getparams()}"
            a = struct.unpack(f"<{w.getnframes() * 2}h", w.readframes(w.getnframes()))
        db = 20 * math.log10(math.sqrt(sum(x * x for x in a) / len(a)) / 32768 + 1e-9)
        top = max(map(abs, a))
        return None if lo < db < hi and top < 32700 else f"{db:.1f} dB, peak {top}"

    return f


case(
    "ambience: a scene is remembered",
    "ambience",
    ["By the sea"],
    "click @Thunderstorm; wait 0.4",
    want={CONF: has("now Thunderstorm|s|storm trees|rain 52 85", "volume 70")},
    env=KEEP,
)
case(
    "ambience: a mix of single sounds",
    "ambience",
    [],
    "click @Sounds; click @Rain; click @Thunder; click @Wind; click @Take it out#2; wait 0.4",
    want={CONF: has("now My mix||", "rain 50 45 30 0 15;wind 50", no=["thunder"])},
    env=KEEP,
)
case(
    "ambience: saving under a name",
    "ambience",
    ["Night train"],
    "key ctrl+s; key ctrl+a; type Train home; key enter; wait 0.4",
    want={CONF: has("mix Train home||night room ride trees|train 66 60 25 0 10;rain 32", "now Train home|")},
    env=KEEP,
)
case(
    "ambience: renaming and removing",
    "ambience",
    [],
    "click @Mine; right 120 390; click @Another name …; key ctrl+a; type Second; key enter; wait 0.3; right 380 390; click @Remove; wait 0.2; click @Remove; wait 0.4",
    {CONF: "volume 50\nmix One||day|rain 40 50 50 0 20\nmix Two||night|wind 40 50 50 0 20\n"},
    {CONF: has("mix Second||day|rain 40 50 50 0 20", "volume 50", no=["Two", "wind"])},
    env=KEEP,
)
case(
    "ambience: a sound of one's own",
    "ambience",
    [],
    "click @Sounds; move 300 450; scroll 60; wait 0.2; click @my sea; wait 0.5",
    {CONF: "file ~/my sea.wav\n", "my sea.wav": tone()},
    {CONF: has("|@", "%20sea.wav 50 0 0 0 15", "file ")},
    env=KEEP,
)
case(
    "ambience: broken settings do no harm",
    "ambience",
    [],
    "click @Rainy night; wait 0.3",
    {
        CONF: "volume 999\nnow x\nmix |||\nmix a|b|c|rain;nothing 1 2 3 4 5;rain 1 2\nfile \nnow q|||rain 900 -5 nan 999 -999;@%zz%4 1 1 1 1 1\n"
    },
    {CONF: has("now Rainy night|", "volume 100")},
    env=KEEP,
)
for name, lo, hi in (("Rainy night", -28, -18), ("Library", -44, -30), ("Monsoon", -23, -14), ("fire", -40, -18)):
    case(
        f"ambience: the sound of {name}",
        "ambience",
        ["--render", "~/a.wav", "8", name],
        "",
        want={"a.wav": sound(lo, hi, 8)},
        env=KEEP,
    )
