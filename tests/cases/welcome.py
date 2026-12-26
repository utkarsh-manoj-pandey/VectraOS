# SPDX-License-Identifier: GPL-3.0-or-later
"""Welcome: choosing a look, starting apps, and whether it comes back at the next login."""


def settings(**want):
    def check(home, out):
        p = home / ".config/aura/settings.conf"
        have = dict(l.split("=", 1) for l in p.read_text().splitlines() if "=" in l) if p.exists() else {}
        for k, v in want.items():
            if have.get(k) != v:
                return f"{k} is {have.get(k)!r} instead of {v!r}"

    return check


NEXT = "key right\nwait 0.1\n"
case(
    "welcome: shown once",
    "welcome",
    [],
    NEXT * 3 + "click 688 510\nwait 0.3",
    size="760x540",
    check=settings(welcome="0"),
)
case(
    "welcome: shown again when wanted",
    "welcome",
    [],
    NEXT * 3 + "click 260 418\nwait 0.1\nkey esc\nwait 0.3",
    size="760x540",
    check=settings(welcome=None),
)
case(
    "welcome: choose a look",
    "welcome",
    [],
    NEXT + "click 386 204\nwait 0.3\nkey esc\nwait 0.3",
    size="760x540",
    check=settings(theme="Daylight", dark="0", welcome="0"),
)
case(
    "welcome: start an app",
    "welcome",
    [],
    "key enter\nwait 0.1\n" + NEXT * 2 + "click 160 256",
    size="760x540",
    said=["launch: editor"],
)
