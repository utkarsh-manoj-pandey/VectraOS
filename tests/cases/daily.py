# SPDX-License-Identifier: GPL-3.0-or-later
"""Calendar, Clock and the games."""

import datetime as D, random, re

ICS = "BEGIN:VCALENDAR\r\nVERSION:2.0\r\n%sEND:VCALENDAR\r\n"
OWN = ".config/aura/calendar.ics"


def rules(seed, n=150):
    """random events that repeat, and all days on which dateutil says they take place"""
    from dateutil import rrule

    rnd, ev, want, d0 = random.Random(seed), [], [], D.date(2026, 1, 1)
    names = ["MO", "TU", "WE", "TH", "FR", "SA", "SU"]
    for i in range(n):
        s = d0 + D.timedelta(rnd.randrange(-700, 300))
        kind = rnd.choice(["DAILY", "WEEKLY", "MONTHLY", "YEARLY", "NTH"])
        r = f"FREQ={'MONTHLY' if kind == 'NTH' else kind};INTERVAL={rnd.choice([1, 1, 2, 3, 5])}"
        if kind == "WEEKLY" and rnd.random() < 0.6:
            r += ";BYDAY=" + ",".join(names[k] for k in sorted({s.weekday(), *rnd.sample(range(7), 2)}))
        if kind == "NTH":
            nth = (s.day - 1) // 7 + 1
            last = (s + D.timedelta(7)).month != s.month
            r += f";BYDAY={-1 if last else nth}{names[s.weekday()]}"
        if rnd.random() < 0.3:
            r += f";COUNT={rnd.randrange(1, 40)}"
        elif rnd.random() < 0.3:
            r += f";UNTIL={(s + D.timedelta(rnd.randrange(900))):%Y%m%d}T235900"
        t = D.datetime.combine(s, D.time(9, 0))
        days = [
            x.date() for x in rrule.rrulestr(r, dtstart=t).between(D.datetime(2025, 12, 31), D.datetime(2027, 6, 1))
        ]
        skip = rnd.sample(days, 1) if len(days) > 3 and rnd.random() < 0.3 else []
        ev.append(
            f"BEGIN:VEVENT\r\nUID:{i}\r\nSUMMARY:event {i}\r\nDTSTART:{s:%Y%m%d}T090000\r\nDTEND:{s:%Y%m%d}T100000\r\nRRULE:{r}\r\n"
            + "".join(f"EXDATE:{x:%Y%m%d}T090000\r\n" for x in skip)
            + "END:VEVENT\r\n"
        )
        want += [(str(x), i) for x in days if x not in skip and d0 <= x < d0 + D.timedelta(400)]
    return ICS % "".join(ev), set(want)


for seed in range(3):
    text_, want_ = rules(seed)

    def check(home, out, want=want_):
        got = {(m[1], int(m[2])) for m in re.finditer(r"^(\S+) \w+  09:00-10:00  event (\d+)$", out, re.M)}
        miss, more = sorted(want - got), sorted(got - want)
        return f"{len(want)} dates; missing {miss[:5]}, too many {more[:5]}" if miss or more else None

    case(
        f"calendar: repeating events, set {seed}",
        "calendar",
        ["--agenda", "400", "~/a.ics"],
        "",
        {"a.ics": text_},
        check=check,
        env={"AURA_TODAY": str((D.date(2026, 1, 1) - D.date(1970, 1, 1)).days)},
    )

NOW = D.date.today()
ONE = "BEGIN:VEVENT\r\nUID:one\r\nSUMMARY:%s\r\nDTSTART:%s\r\n%sEND:VEVENT\r\n"


def event(b):
    """the lines of a calendar file, unfolded"""
    return b.decode().replace("\r\n ", "").split("\r\n")


def lines(*want, no=(), count=None):
    def f(b):
        l = event(b)
        for w in want:
            if w not in l:
                return f"{w!r} is missing in\n" + "\n".join(l)
        for w in no:
            if any(w in x for x in l):
                return f"{w!r} should not be there\n" + "\n".join(l)
        if count is not None and l.count("BEGIN:VEVENT") != count:
            return f"{l.count('BEGIN:VEVENT')} events"

    return f


def cal(name, script, files=None, want=None, args=(), **k):
    case(
        "calendar: " + name,
        "calendar",
        list(args),
        "wait 0.1\n" + script + "\nwait 0.1",
        files or {},
        want or {},
        size="940x640",
        **k,
    )


cal(
    "a new event",
    "key n\nwait 0.1\ntype Concert; and more, \\\nkey tab\nkey tab\nkey tab\nkey ctrl+a\ntype 19:30\nkey tab\nkey ctrl+a\ntype 2230\nkey tab\ntype Old Town Hall\nkey enter".replace(
        "; ", " "
    ),
    want={
        OWN: lines(
            "SUMMARY:Concert and more\\, \\\\",
            f"DTSTART:{NOW:%Y%m%d}T193000",
            f"DTEND:{NOW:%Y%m%d}T223000",
            "LOCATION:Old Town Hall",
            "TRIGGER:-PT15M",
            count=1,
        )
    },
)
cal(
    "over midnight",
    "key n\nwait 0.1\ntype Night\nkey tab\nkey tab\nkey tab\nkey ctrl+a\ntype 22:00\nkey tab\nkey ctrl+a\ntype 6:15\nkey enter",
    want={OWN: lines(f"DTSTART:{NOW:%Y%m%d}T220000", f"DTEND:{NOW + D.timedelta(1):%Y%m%d}T061500")},
)
cal(
    "a wrong time is not accepted",
    "key n\nwait 0.1\ntype Night\nkey tab\nkey tab\nkey tab\nkey ctrl+a\ntype 25:00\nkey enter",
    want={OWN: None},
)
cal(
    "whole days",
    "key n\nwait 0.1\ntype Trip\nkey tab\nkey space\nkey tab\nkey ctrl+a\ntype 3\nkey enter",
    want={
        OWN: lines(f"DTSTART;VALUE=DATE:{NOW:%Y%m%d}", f"DTEND;VALUE=DATE:{NOW + D.timedelta(3):%Y%m%d}", no=["RRULE"])
    },
)
cal(
    "add a file, then the same file again",
    "",
    {
        OWN: ICS % (ONE % ("Old", f"{NOW:%Y%m%d}T100000", "")),
        "x.ics": ICS
        % (
            ONE % ("New name", f"{NOW:%Y%m%d}T110000", "")
            + (ONE % ("Second", f"{NOW:%Y%m%d}", "")).replace("UID:one", "UID:two")
        ),
    },
    {OWN: lines("SUMMARY:New name", "SUMMARY:Second", no=["Old"], count=2)},
    args=["~/x.ics"],
)
cal(
    "times from other places",
    "",
    {"x.ics": ICS % (ONE % ("Tokyo", "", "")).replace("DTSTART:", "DTSTART;TZID=Asia/Tokyo:20260710T090000\r\nX:")},
    {OWN: lines("DTSTART:20260710T000000")},
    args=["~/x.ics"],
)
cal(
    "a long title with umlauts stays whole",
    "",
    {"x.ics": ICS % (ONE % ("Ä" * 120, "20260710T090000", ""))},
    {
        OWN: lambda b: (
            None if "SUMMARY:" + "Ä" * 120 in event(b) and max(len(x) for x in b.split(b"\r\n")) <= 75 else b.decode()
        )
    },
    args=["~/x.ics"],
)
cal(
    "only one of a series goes away",
    "click 670 23\nwait 0.1\nclick 400 107\nwait 0.2\nclick 195 530\nwait 0.2\nclick 345 358\nwait 0.1",
    {OWN: ICS % (ONE % ("Swim", f"{NOW:%Y%m%d}T100000", "RRULE:FREQ=DAILY\r\n"))},
    {OWN: lines(f"EXDATE:{NOW:%Y%m%d}T100000", "RRULE:FREQ=DAILY", count=1)},
)
cal(
    "reminders for the desktop",
    "",
    {
        OWN: ICS
        % (
            ONE
            % (
                "Swim",
                f"{NOW + D.timedelta(2):%Y%m%d}T100000",
                "BEGIN:VALARM\r\nTRIGGER:-PT15M\r\nEND:VALARM\r\nLOCATION:Pool\r\n",
            )
        )
    },
    {
        ".config/aura/reminders": lambda b: (
            None
            if b.decode()
            == f"{int(D.datetime(*(NOW + D.timedelta(2)).timetuple()[:3], 9, 45, tzinfo=D.timezone.utc).timestamp())}\tSwim\t10:00, Pool\n"
            else b.decode()
        )
    },
)
cal(
    "a damaged file",
    "",
    {
        "x.ics": b"BEGIN:VCALENDAR\nBEGIN:VEVENT\nDTSTART:2026\nRRULE:FREQ=WEEKLY;BYDAY=XX;COUNT=-4\nEND:VEVENT\nBEGIN:VEVENT\nDTSTART:99999999\nEXDATE:,,\nEND"
    },
    args=["~/x.ics"],
)

# ---- the clock ----------------------------------------------------------------------------------------------------------------------------------------------
AL = ".config/aura/alarms"
clock = lambda name, args, script, files=None, want=None, **k: case(
    "clock: " + name,
    "clock",
    args,
    "wait 0.1\n" + script + "\nwait 0.1",
    files or {},
    want or {},
    size=k.pop("size", "720x580"),
    **k,
)
like = lambda r: lambda b: None if re.fullmatch(r.encode(), b) else b.decode()
clock(
    "switch an alarm off",
    ["alarms"],
    "click 660 132",
    {AL: "a 07 30 62 1 Get up\na 18 45 0 1 Call home\n"},
    {AL: "a 07 30 62 0 Get up\na 18 45 0 1 Call home\n"},
)
clock("a new alarm", ["alarms"], "key ctrl+n\nwait 0.1\ntype Tea\nkey enter", None, {AL: like(r"a \d\d 00 0 1 Tea\n")})
clock(
    "an alarm with everything",
    ["alarms"],
    "click @New alarm\nwait 0.1\ntype Swim\nclick @Mo\nclick @Fr\nclick @Like the desktop\nwait 0.1\nclick @Birds\nwait 0.1\n"
    "click @after 5 minutes\nwait 0.1\nclick @after 15 minutes\nwait 0.1\nclick @Begins quietly and grows louder\nclick @Save",
    None,
    {AL: like(r"a \d\d 00 34 1 Swim\t6 15 1 0\n")},
)
clock(
    "the next one is like the last one",
    ["alarms"],
    "key ctrl+n\nwait 0.1\nkey enter",
    {AL: "a 07 30 62 1 Get up\t3 10 1 0\n"},
    {AL: like(r"a 07 30 62 1 Get up\t3 10 1 0\na \d\d 00 0 1 \t3 10 1 0\n")},
)
clock(
    "change an alarm, then delete it",
    ["alarms"],
    "click @Get up\nwait 0.1\nkey ctrl+a\ntype Later\nclick @Save\nwait 0.1\nlist list\nclick @Later\nwait 0.1\nclick @Delete",
    {AL: "a 18 45 0 1 Call home\na 07 30 62 1 Get up\n"},
    {AL: "a 18 45 0 1 Call home\n", "list": lambda b: None if b"\tLater" in b and b"Get up" not in b else b.decode()},
)
clock(
    "in the order of the day",
    ["alarms"],
    "list list",
    {AL: "a 18 45 0 1 Evening\na 07 30 62 1 Morning\ns 4000000000 Again\n"},
    {"list": lambda b: None if b.index(b"Again") < b.index(b"Morning") < b.index(b"Evening") else b.decode()},
)
clock(
    "skip the next one",
    ["alarms"],
    "right @Get up\nwait 0.1\nclick @Skip the next one",
    {AL: "a 07 30 127 1 Get up\n"},
    {AL: like(r"a 07 30 127 1 Get up\t0 5 0 \d{10}\n")},
)
clock(
    "duplicate an alarm",
    ["alarms"],
    "right @Get up\nwait 0.1\nclick @Duplicate",
    {AL: "a 07 30 127 1 Get up\n"},
    {AL: "a 07 30 127 1 Get up\na 07 30 127 1 Get up\n"},
)
clock("a timer", ["timer"], "key enter", None, {AL: like(r"t \d{10} 300 \n")})
clock("a timer for tea", ["timer"], "click @Tea\nclick @Start", None, {AL: like(r"t \d{10} 240 Tea\n")})
clock("a timer in a break", ["timer"], "key enter\nwait 0.2\nkey space", None, {AL: like(r"p (300|299) 300 \n")})
clock(
    "one more timer",
    ["timer"],
    "click @New timer\nwait 0.1\ntype Bread\nclick @30 min\nclick @Start\nwait 0.1\nclick @+1",
    {AL: "p 100 300 Eggs\n"},
    {AL: like(r"p 160 300 Eggs\nt \d{10} 1800 Bread\n")},
)
clock("a timer from the beginning", ["timer"], "click @Again", {AL: "p 100 300 Eggs\n"}, {AL: "p 300 300 Eggs\n"})
clock("a timer is not needed any more", ["timer"], "click @Stop", {AL: "p 100 300 Eggs\n"}, {AL: ""})
clock(
    "the stopwatch goes on without a window",
    ["stopwatch"],
    "key space\nwait 0.3\nkey l\nwait 0.1\nkey l",
    None,
    {".config/aura/stopwatch": like(r"1 \d{10}\.\d{3} 0\.000 0\.[3-9]\d\d 0\.[4-9]\d\d\n?")},
)
clock(
    "the stopwatch stops and is cleared",
    ["stopwatch"],
    "list list\nkey space\nwait 0.1\nkey r",
    {".config/aura/stopwatch": "1 1700000000.000 5.000 7.5 9"},
    {".config/aura/stopwatch": None, "list": lambda b: None if b"Lap 2" in b and b"00:01.50" in b else b.decode()},
)
clock(
    "laps for a spreadsheet",
    ["stopwatch"],
    "click @Copy\nwait 0.1\nclip clip",
    {".config/aura/stopwatch": "0 0 70 7.5 9 70"},
    {"clip": "Lap\tTime\tTogether\n1\t00:07.50\t00:07.50\n2\t00:01.50\t00:09.00\n3\t01:01.00\t01:10.00\n"},
)
clock(
    "an alarm that rings once is off afterwards",
    ["--ring", "1798100000"],
    "key space",
    {AL: "a 08 13 0 1 Now\na 08 13 127 1 Every day\nt 1798099999 60 Eggs\nt 1798109999 60 Later\n"},
    {AL: "a 08 13 0 0 Now\na 08 13 127 1 Every day\nt 1798109999 60 Later\n"},
    size="380x260",
)
clock(
    "again in ten minutes",
    ["--ring", "1798100000"],
    "click @In 10 minutes",
    {AL: "a 08 13 127 1 Get up\t0 10 0 0\n"},
    {AL: like(r"a 08 13 127 1 Get up\t0 10 0 0\ns \d{10} Get up\t0 10 0 0\n")},
    size="380x260",
)
clock(
    "one more minute",
    ["--ring", "1798100000"],
    "key l",
    {AL: "t 1798099999 300 Eggs\n"},
    {AL: like(r"t \d{10} 60 Eggs\n")},
    size="380x260",
)
clock(
    "the same timer again",
    ["--ring", "1798100000"],
    "click @Again",
    {AL: "t 1798099999 300 Eggs\n"},
    {AL: like(r"t \d{10} 300 Eggs\n")},
    size="380x260",
)
clock(
    "a skipped alarm does not ring",
    ["--ring", "1798100000"],
    "",
    {AL: "a 08 13 127 1 Get up\t0 5 0 1798100001\n"},
    {AL: "a 08 13 127 1 Get up\t0 5 0 1798100001\n"},
)
clock(
    "add a city",
    ["world"],
    "click @Add a city\nwait 0.1\ntype Oslo\nwait 0.1\nkey enter",
    None,
    {".config/aura/clocks": "London\nNew York\nTokyo\nOslo\n"},
)
clock(
    "what time is it there in six hours",
    ["world"],
    "click 305 241\nwait 0.1\nlist list\nclick @Now\nwait 0.1\nlist list2",
    None,
    {
        "list": lambda b: None if re.search(rb"before \d+ h", b) else b.decode(),
        "list2": lambda b: None if b"Compare" in b else b.decode(),
    },
)
clock(
    "the night clock",
    ["world"],
    "key f11\nwait 0.1\nlist list\nkey esc\nwait 0.1\nlist list2",
    None,
    {
        "list": lambda b: None if b"mouse wheel" in b and b"Stopwatch" not in b else b.decode(),
        "list2": lambda b: None if b"Stopwatch" in b else b.decode(),
    },
)
for args, said, line in [
    (["--timer", "1m30s", "Tea", "is", "ready"], "The timer rings in 1:30", r"t \d{10} 90 Tea is ready\n"),
    (["--timer", "1:30:00"], "The timer rings in 1:30:00", r"t \d{10} 5400 \n"),
    (["--timer", "90"], "in 1:30", r"t \d{10} 90 \n"),
    (["--alarm", "7:30", "mon-fri", "Get up"], "The alarm rings ", r"a 07 30 62 1 Get up\n"),
    (["--alarm", "7pm", "sat,sun"], "at 19:00", r"a 19 00 65 1 \n"),
    (["--alarm", "12am", "Midnight"], "at 00:00", r"a 00 00 0 1 Midnight\n"),
    (["--alarm", "fri-mon"], None, None),
    (["--alarm", "25:00"], None, None),
    (["--alarm", "13pm"], None, None),
    (["--timer", "soon"], None, None),
    (["--timer", "0"], None, None),
]:
    if line:
        clock("command " + " ".join(args), args, "", None, {AL: like(line)}, said=[said])
    else:
        clock("no " + " ".join(args), args, "", None, {AL: None}, ends=1, said=['clock: "'])
clock(
    "the list in the terminal",
    ["--list"],
    "",
    {AL: "a 07 30 62 1 Get up\np 100 300 Eggs\na 18 45 0 0 Call\n"},
    said=[
        "1  alarm  07:30    Monday to Friday   Get up",
        "2  timer  1:40     paused             Eggs",
        "3  alarm  18:45    off                Call",
    ],
)
clock(
    "remove from the terminal",
    ["--remove", "1"],
    "",
    {AL: "a 07 30 62 1 Get up\np 100 300 Eggs\n"},
    {AL: "p 100 300 Eggs\n"},
)
clock(
    "remove all timers",
    ["--remove", "timers"],
    "",
    {AL: "t 1 300 Eggs\na 07 30 62 1 Get up\np 100 300 Eggs\n"},
    {AL: "a 07 30 62 1 Get up\n"},
)

# ---- games ----------------------------------------------------------------------------------------------------------------------------------------------------
G = ".config/aura/games"


def rows(b):
    v = dict(l.rsplit(" ", 1) for l in b.decode().splitlines())
    r = [[int(v[f"2048-row{y}"]) >> 5 * x & 31 for x in range(4)] for y in range(4)]
    return r, int(v["2048-score"]), int(v["2048"])


def sums(b):
    r, score, best = rows(b)
    made = sum((k - 1) * 2**k for l in r for k in l if k)  # what the tiles are worth, if every new one was a 2
    return (
        None
        if score == best and score > 0 and made - score >= 0 and (made - score) % 4 == 0 and made - score < 60
        else f"{r} score {score}, best {best}, tiles {made}"
    )


case(
    "games: 2048 counts right",
    "g2048",
    [],
    "\n".join(["key left", "key down", "key right", "key down"] * 14),
    want={G: sums},
    size="440x570",
    env={"AURA_SEED": "3"},
)
case(
    "games: 2048 moves and joins",
    "g2048",
    [],
    "key right\nwait 0.1",
    {
        G: f"2048-score 0\n2048-row0 {1 | 1 << 5 | 2 << 10}\n2048-row1 {1 | 1 << 5 | 1 << 10 | 1 << 15}\n2048-row2 {3 << 15}\n2048-row3 0\n"
    },
    {
        G: lambda b: (
            None
            if rows(b)[0][0][2:] == [2, 2]
            and rows(b)[0][1][2:] == [2, 2]
            and rows(b)[0][2][3] == 3
            and rows(b)[1] == 12
            else str(rows(b))
        )
    },
    size="440x570",
)
MINES = {(4, 0), (7, 0), (0, 1), (3, 1), (6, 1), (2, 2), (1, 4), (6, 4), (7, 4), (0, 6)}
case(
    "games: Mines can be won",
    "mines",
    [],
    "click 270 309\n"
    + "\n".join(
        f"click {46 + x * 56} {85 + y * 56}"
        for y in range(9)
        for x in range(9)
        if (x, y) not in MINES and (x, y) != (4, 4)
    ),
    want={G: lambda b: None if b.decode().startswith("mines-easy ") else b.decode()},
    size="540x600",
    env={"AURA_SEED": "3"},
)
case(
    "games: Snake runs into the wall",
    "snake",
    [],
    "key up\nwait 2\nkey enter\nwait 0.2",
    size="780x590",
    env={"AURA_SEED": "3"},
)
