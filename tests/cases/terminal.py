# SPDX-License-Identifier: GPL-3.0-or-later
"""The terminal: windows end with their programs."""


def lasts(low, high):
    """The app has to end by itself, or to stay until the script is over. The script leaves a mark at its end."""
    return lambda h, o: (
        None if (h / "end").exists() == high else "ended too early" if high else "the window stayed open"
    )


# the script would write the file "end" into the shell; a window that is closed cannot do that
case(
    "terminal: closes with its shell while a program still runs in the background",
    "terminal",
    [],
    "wait 0.4\ntype sleep 5 & exit\nkey enter\nwait 1.5\ntype touch end\nkey enter\nwait 0.3",
    check=lasts(0, False),
    limit=20,
)
case(
    "terminal: stays open for the next command",
    "terminal",
    [],
    "wait 0.4\ntype sleep 1 &\nkey enter\nwait 1.5\ntype touch end\nkey enter\nwait 0.4",
    check=lasts(1, True),
    limit=20,
)
case(
    "terminal: a program that gave up its line ends by itself",
    "terminal",
    ["-e", "exec <&- >&- 2>&-; sleep 0.4; echo $? > code; exit 3"],
    "wait 1.2\nkey enter\nwait 5\ntype x",
    want={"code": "0\n"},
    limit=20,
)
