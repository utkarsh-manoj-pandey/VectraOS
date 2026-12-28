# SPDX-License-Identifier: GPL-3.0-or-later
"""Vectra Wellbeing: what is written down comes back, tasks repeat, reminders reach the desktop, games count."""

import datetime as D, struct

CONF = ".config/aura/wellbeing"
NUDGES = ".config/aura/nudges"
DAY0 = D.date(1970, 1, 1)
NOW = D.datetime.now(D.timezone.utc).date()
TODAY = (NOW - DAY0).days


def lines(*want, no=()):
    """every wanted line is there; a * at the end stands for anything"""

    def f(b):
        t = b.decode().split("\n")
        for w in want:
            if not any(x == w or (w[-1] == "*" and x.startswith(w[:-1])) for x in t):
                return f"{w!r} is missing in\n" + "\n".join(t)
        for w in no:
            if any(w in x for x in t):
                return f"{w!r} should not be in\n" + "\n".join(t)

    return f


def count(word, lo, hi):
    def f(b):
        n = sum(x.startswith(word) for x in b.decode().split("\n"))
        return None if lo <= n <= hi else f"{n} lines with {word!r}, not {lo} to {hi}"

    return f


def next_date(month, day):
    d = D.date(NOW.year, month, day)
    return ((d if d >= NOW else D.date(NOW.year + 1, month, day)) - DAY0).days


def next_weekday(k):  # 0 Monday; never today
    return TODAY + (k - NOW.weekday() - 1) % 7 + 1


case(
    "wellbeing: a glass of water, a mood and a task on the first page",
    "wellbeing",
    [],
    "click @250 ml; click @250 ml; click @Good; click @Another task; type Buy apples !; key enter; wait 0.3",
    want={CONF: lines(f"day {TODAY} 500 4 0 0 0 0", f"task 1 1 0 0 0 Buy apples")},
)
case(
    "wellbeing: words about time in a task are understood",
    "wellbeing",
    ["tasks"],
    "click 600 128; type Pay the rent every month 1 jan !; key enter; type Send the form tomorrow !!; key enter; type Call Mum every sunday; key enter; "
    "type Read 3 books; key enter; type 12 marchers; key enter; wait 0.3",
    want={
        CONF: lines(
            f"task 1 1 {next_date(1, 1)} 3 0 Pay the rent",
            f"task 2 3 {TODAY + 1} 0 0 Send the form",
            f"task 3 0 {next_weekday(6)} 2 0 Call Mum",
            "task 4 0 0 0 0 Read 3 books",
            "task 5 0 0 0 0 12 marchers",
        )
    },
)
case(
    "wellbeing: a repeated task comes back when it is ticked",
    "wellbeing",
    ["tasks"],
    "click @to do#1; wait 0.2; click @to do#1; wait 0.3",
    files={
        CONF: f"task 1 0 {TODAY - 40} 1 0 Water the plants\ntask 2 1 {(D.date(2024, 1, 31) - DAY0).days} 3 0 Check the meter\n"
    },
    want={
        CONF: lines(
            f"task 1 0 {TODAY - 40} 0 {TODAY} Water the plants",
            f"task 2 1 {(D.date(2024, 1, 31) - DAY0).days} 0 {TODAY} Check the meter",
            f"task 4 0 {TODAY + 1} 1 0 Water the plants",
            "task 3 1 *",
        )
    },
)
case(
    "wellbeing: a task keeps its day when its name is changed",
    "wellbeing",
    ["tasks"],
    "click @More; click @Change; key ctrl+a; type Visit Lena; click @Save; wait 0.3",
    files={CONF: f"task 7 2 {TODAY + 3} 0 0 Visit Lina\n"},
    want={CONF: lines(f"task 7 2 {TODAY + 3} 0 0 Visit Lena")},
)
case(
    "wellbeing: the page of the journal is a text file",
    "wellbeing",
    ["journal"],
    "type It rained.; key enter; type We stayed in.; click @Great; wait 1.6",
    want={f"Documents/Journal/{NOW}.md": "It rained.\nWe stayed in.", CONF: lines(f"day {TODAY} 0 5 0 0 0 0")},
)
case(
    "wellbeing: the journal is searched, an old page opens",
    "wellbeing",
    ["journal"],
    "click @Search the journal; type robin; wait 0.3; click @A robin; wait 0.2; key ctrl+end; type  Again.; wait 1.6",
    files={
        f"Documents/Journal/{NOW - D.timedelta(3)}.md": "Nothing much.\n",
        f"Documents/Journal/{NOW - D.timedelta(9)}.md": "Cold.\nA robin came.",
    },
    want={f"Documents/Journal/{NOW - D.timedelta(9)}.md": "Cold.\nA robin came. Again."},
)
case(
    "wellbeing: habits begin with a suggestion and are marked",
    "wellbeing",
    ["habits"],
    "click @Read ten pages; wait 0.2; click @Today; wait 0.2; click @Read ten pages; wait 0.3",
    want={CONF: lines("habit 0 127 0 book Read ten pages", f"day {TODAY} 0 0 0 0 0 1")},
)
case(
    "wellbeing: a removed habit leaves no marks for the next one",
    "wellbeing",
    ["habits"],
    "click @Old one; click @Remove; click @New habit; type New one; click @Save; wait 0.3",
    files={CONF: f"habit 0 127 1 star Old one\nhabit 1 127 2 sun Other\nday {TODAY} 0 0 0 0 0 3\n"},
    want={CONF: lines("habit 1 127 2 sun Other", "habit 0 127 1 star New one", f"day {TODAY} 0 0 0 0 0 2")},
)
case(
    "wellbeing: the day is planned by dragging",
    "wellbeing",
    ["planner"],
    "click @chevron-right; wait 0.2; drag 500 233 500 285; type Swim; key enter; wait 0.3",
    want={CONF: lines(f"plan 1 {TODAY + 1} *")},
)
case(
    "wellbeing: a plan of meals and what to buy for it",
    "wellbeing",
    ["meals"],
    "click @Fill the gaps; click @For the ideas of this week; click @Add; type Coffee; key enter; wait 0.3",
    want={CONF: count("meal ", 28, 28)},
)
case(
    "wellbeing: the shopping list has everything only once",
    "wellbeing",
    ["meals"],
    "click @For the ideas of this week; click @Add; type RICE; key enter; type Tea; key enter; wait 0.3",
    files={
        CONF: "".join(
            f"meal {TODAY - NOW.weekday() + i} {k} {n}\n"
            for i, k, n in [(0, 1, "Curd rice"), (1, 1, "Rajma with rice"), (2, 2, "My own soup")]
        )
    },
    want={
        CONF: lines(
            "buy 0 rice",
            "buy 0 curd",
            "buy 0 mustard seeds",
            "buy 0 kidney beans",
            "buy 0 tomatoes",
            "buy 0 Tea",
            no=["RICE"],
        )
    },
)
case(
    "wellbeing: the reminder is handed to the desktop, those of others stay",
    "wellbeing",
    ["water"],
    "click 948 292; wait 0.3",
    files={NUDGES: "60 0 1439 127 0\tHello\tWorld\tbell\tclock\n"},
    want={
        NUDGES: lines(
            "60 0 1439 127 0\tHello\tWorld\tbell\tclock",
            "90 540 1260 127 0\tTime for some water\tNothing yet today. A glass is a good start.\tdroplet\twellbeing water",
        )
    },
)
case(
    "wellbeing: no more reminders today when the goal is reached",
    "wellbeing",
    ["water"],
    "click @500 ml; wait 0.3",
    files={CONF: f"water 1500 90 540 1260 1\nday {TODAY} 1100 0 0 0 0 0\n"},
    want={
        NUDGES: lines(
            f"90 540 1260 127 {(TODAY + 1) * 86400}\tTime for some water\t1600 of 1500 ml so far today.\tdroplet\twellbeing water"
        )
    },
)
case(
    "wellbeing: a quote of one's own, and favourites",
    "wellbeing",
    ["quotes"],
    "click @Your own; type Small steps | count.; key tab; type Aunt May; click @Add; wait 0.2; click @A favourite#1; wait 0.3",
    want={CONF: lines("quote Small steps   count.|Aunt May", "fav 1000")},
)


def png(w, h):
    return lambda b: (
        None if b[:4] == b"\x89PNG" and struct.unpack(">II", b[16:24]) == (w, h) else "that is not the picture"
    )


case(
    "wellbeing: a quote is saved as a picture",
    "wellbeing",
    ["quotes"],
    "click @Next; click @Save as a picture; wait 0.5",
    want={"Pictures/Quote.png": png(1920, 1080)},
)
case(
    "wellbeing: all pairs found, the best result is kept",
    "wellbeing",
    ["games"],
    "click @Pairs; wait 0.2; "
    + "".join(
        f"click @{p}#1; wait 0.15; click @{p}#2; wait 0.2; "
        for p in ("sun", "moon", "star-fill", "heart", "leaf", "bird")
    )
    + "wait 1.2",
    files={CONF: "best 0 9\n"},
    want={CONF: lines("best 0 6")},
)
case(
    "wellbeing: every game can be played badly",
    "wellbeing",
    ["games"],
    "".join(
        f"click @{g}; wait 0.3; " + s + "key esc; wait 0.1; "
        for g, s in [
            ("Follow me", "wait 1.6; click 500 300; click 700 300; click 500 450; wait 0.2; click 700 450; wait 0.2; "),
            ("Long numbers", "wait 2.7; type 1; key enter; wait 0.2; click @Once more; wait 0.2; "),
            (
                "Bright tiles",
                "wait 2.2; "
                + "click 612 330; click 520 330; click 700 330; click 520 250; click 612 250; click 700 250; ",
            ),
            (
                "Word list",
                "click @Go on; wait 0.2; click 400 250; click 550 250; click 700 300; click @That is all; wait 0.2; ",
            ),
            ("Odd one out", "click @1#1; wait 0.1; click 500 300; click 700 300; click 500 420; click 700 420; "),
            ("Reaction", "key space; wait 0.2; key space; wait 0.2; key space; wait 4.1; key space; wait 0.1; "),
            ("Sums", "type 5; key enter; type 12; key enter; wait 0.2; "),
        ]
    ),
    limit=90,
)
case(
    "wellbeing: breathing begins and ends",
    "wellbeing",
    ["breathe"],
    "click @4 – 7 – 8; click @5 min; click @Start; wait 4; key esc; wait 0.3",
    want={CONF: lines("breath 2 5")},
)
case(
    "wellbeing: a damaged file does no harm",
    "wellbeing",
    ["trends"],
    "click @Quarter; click @Habits; wait 0.2; click @Today; wait 0.2; click @Tasks; wait 0.3; click @Meals; wait 0.2; click @Today; click @250 ml; wait 0.3",
    files={
        CONF: "day\nday 1\nday 99999999 -5 77 -1 900 -3 -1\nhabit 77 1 1 x y\nhabit 3 300 99 sun Odd\ntask 1 99 -3 9 -1 A\nplan 1 2 3\nplan 5 "
        + f"{TODAY} 1430 5 88 1 Late\nmeal 9 77 Z\nbest 99 5\nbest -1 5\nfav 1 2 zz\nquote\nquote |\nwater 1 2 3 4 5\n\x01\x02\xff\n"
    },
    want={
        CONF: lines(
            "habit 3 44 3 sun Odd",
            f"day {TODAY} 250 0 0 0 0 0",
            f"plan 5 {TODAY} 1425 1440 0 1 Late",
            no=["habit 77", "day 99999999 -5"],
        )
    },
)
