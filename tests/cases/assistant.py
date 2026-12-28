# SPDX-License-Identifier: GPL-3.0-or-later
"""Vectra OS Assistant: what it understands, what it does, and that it says so when it does not know something."""

import os
import re

BIN = "/tmp/vectra-assistant-bin"  # the other apps, as they are called in the system
os.makedirs(BIN, exist_ok=True)
for name in "clock calendar wellbeing dictionary".split():
    if not os.path.islink(f"{BIN}/{name}"):
        os.symlink(f"{ROOT}/build/host/vapps", f"{BIN}/{name}")
NOW = "1798459200"  # Monday, 28 December 2026, 12:00 UTC
ENV = {"AURA_EXTRA": f"{ROOT}/build/extra", "PATH": f"{BIN}:/usr/bin:/bin", "ASK_NOW": NOW, "TZ": "UTC0"}


def ask(question, *said, no=(), files={}, check=None, env={}):
    case(
        "assistant: " + question,
        "assistant",
        ["--markup", question],
        "",
        files=files,
        said=list(said),
        check=lambda h, out: (
            next((f"it says “{x}”" for x in no if x in out), None) or (check(h, out) if check else None)
        ),
        env={**ENV, **env},
        ends=0,
    )


conf = lambda key, value: (
    lambda h, out: (
        None if f"{key}={value}\n" in open(f"{h}/.config/aura/settings.conf").read() + "\n" else f"{key} is not {value}"
    )
)

ask("what is 12*7+3", "= **87**")
ask("15% of 2400", "**360**")
ask("seven times eight", "**56**")
ask("the sum of 5 and 6", "**11**")
ask("convert 5 miles to km", "8.04672 km")
ask("100 f in c", "37.7778 °C")
ask("what time is it in tokyo", "In Tokyo it is **")
ask("how many days until 25 december", "until")
ask("what day is 3 jan 2027", "Sunday, 3 January 2027")
ask("open excel", "launch: sheets")
ask("could you please open the calculator", "launch: calculator")
ask("browser kholo", "launch: browser")
ask("open wifi settings", "launch: settings network")
ask("open downloads", "/Downloads'")
ask("open my resume", "launch: writer '", files={"Documents/Resume2026.docx": b"x"})
ask("find my resume", "@", "Resume2026.docx", files={"Documents/Resume2026.docx": b"x"}, no=["launch"])
ask("open example.com", "Veil opens **example.com**")
ask("turn on dark mode", "Dark mode is on.", "undo:", check=conf("dark", 1))
ask("light mode", "Light mode is on.", check=conf("dark", 0))
ask("how do i turn on dark mode", "settings themes", no=["Dark mode is on."])
ask("do not disturb on", "**on**", check=conf("dnd", 1))
ask("change the wallpaper to fjord", "**Fjord**", check=conf("wallpaper", "fjord"))
ask("chnage the walpaper to dunes", "I read this as “change the wallpaper to dunes”", check=conf("wallpaper", "dunes"))
ask("theme nordic", "**Nordic**", check=conf("theme", "Nordic"))
ask("brightness 60", "60%", check=conf("bright", 60))
ask("volume 40", "Volume\t40%", env={"VX_SOUND": "1", "VSYS_LOG": "/dev/null"})
ask("awaaz badhao", "Volume\t75%", env={"VX_SOUND": "1", "VSYS_LOG": "/dev/null"})
ask(
    "set a timer for 10 minutes called tea",
    "10 minutes",
    "tea",
    check=lambda h, out: None if "tea" in open(f"{h}/.config/aura/alarms").read() else "no timer",
)
ask(
    "wake me at 7",
    "07:00",
    check=lambda h, out: (
        None
        if re.search(r"^a 07 00 0 1 Wake up", open(f"{h}/.config/aura/alarms").read(), re.M)
        else open(f"{h}/.config/aura/alarms").read()
    ),
)
ask(
    "remind me to call Asha at 5 pm tomorrow",
    "**Call Asha**, tomorrow at 17:00",
    check=lambda h, out: (
        None
        if "SUMMARY:Call Asha" in open(f"{h}/.config/aura/calendar.ics").read()
        and "20261229T170000" in open(f"{h}/.config/aura/calendar.ics").read()
        else open(f"{h}/.config/aura/calendar.ics").read()
    ),
)
ask("meeting with Raj on friday at 3pm", "**Meeting with Raj**, Friday, 1 January 2027 at 15:00")
ask("remind me in 20 minutes to check the oven", "**20 minutes**: Check the oven")
ask("add buy milk to my tasks", "**buy milk**")
ask("i drank a glass of water", "250 ml")
ask(
    "note buy a new bulb",
    "Written down",
    check=lambda h, out: (
        None if "buy a new bulb" in open(f"{h}/Documents/Notes/From the assistant.txt").read() else "no note"
    ),
)
ask("what does ls -la do", "**-l**", "**-a**")
ask("rm -rf /", "!")
ask("what does chmod do", "# chmod")
ask("meaning of serendipity", "good luck")
ask("how do I unpack a zip file", "`unzip")
ask("command to find a word in files", "`grep -rn")
ask("how do i connect to the internet", "USB tethering")
ask("why is there no wifi", "no driver for Wi-Fi")
ask("can i run windows programs", "do not run here")
ask("how do i create a table in writer", "**Insert**")
ask("convert resume2026.docx to pdf", "run:converter --to pdf", files={"Documents/Resume2026.docx": b"x"})
ask("show agra on the map", "launch: maps 'agra'")
ask("route from agra to delhi by bicycle", "maps --from 'agra' --to 'delhi' --by bicycle")
ask("play rain sounds", "launch: ambience --play rain")
ask("shut down", ">Turn off now\tsession:4", no=["launch"])
ask(
    "empty the trash",
    "trash:",
    files={".local/share/Trash/files/old.txt": b"x"},
    check=lambda h, out: (
        None if os.path.exists(f"{h}/.local/share/Trash/files/old.txt") else "it is gone without a question"
    ),
)
ask("no sound", "found no sound device")
ask("is my computer all right", "Memory", "Space for your files")
ask("what is the weather", "asks no service")
ask("who is the prime minister", "I do not know that", "?")
ask("capital of france", "I do not know that")
ask("x" * 500, "I do not know that")
ask(
    "%s%n%d \x01 \"'`$(touch hacked)",
    check=lambda h, out: "a command was run" if os.path.exists(f"{h}/hacked") else None,
)
case(
    "assistant: the window",
    "assistant",
    [],
    "wait .3; type is my computer all right; key enter; wait 1; type flip a coin; key enter; wait .6; list list.txt; key up; wait .2; list back.txt",
    size="920x700",
    env=ENV,
    want={
        "list.txt": lambda b: None if b"Space for your files" in b and b"flip a coin" in b else "no answer",
        "back.txt": lambda b: None if b"text\tflip a coin" in b else b.decode()[:900],
    },
)
case(
    "assistant: yes does the first thing",
    "assistant",
    ["shut", "down"],
    "wait .6; type yes; key enter; wait .6; list list.txt",
    size="920x700",
    env=ENV,
    want={"list.txt": lambda b: None if b"Done." in b else b.decode()[:900]},
)
