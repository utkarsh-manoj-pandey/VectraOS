# SPDX-License-Identifier: GPL-3.0-or-later
# Notes.
N = "Documents/Notes/"


def only_note(text):
    def check(home, out):
        f = sorted((home / N).glob("*"))
        t = [p.read_text() for p in f]
        return None if t == text else f"{[p.name for p in f]}: {t!r}"

    return check


case(
    "notes: a new note saves itself",
    "notes",
    [],
    "key ctrl+n\ntype Plan\nkey enter\ntype - one\nkey enter\ntype two\nwait 1.4",
    check=only_note(["Plan\n- one\n- two"]),
)
case("notes: an empty note is not kept", "notes", [], "key ctrl+n\nwait 0.1", check=lambda h, o: None)
case(
    "notes: another note is saved when the selection changes",
    "notes",
    [],
    "key ctrl+end\ntype !\nclick 100 175\nwait 0.1",
    {N + "a.txt": "first", N + "b.txt": "second"},
    check=lambda h, o: (
        None
        if sorted(p.read_text() for p in (h / N).glob("*")) in (["first", "second!"], ["first!", "second"])
        else str([p.read_text() for p in (h / N).glob("*")])
    ),
)
case(
    "notes: to the trash",
    "notes",
    [],
    "click 688 21\nwait 0.1\nclick 530 317\nwait 0.2",
    {N + "a.txt": "old"},
    {N + "a.txt": None, ".local/share/Trash/files/a.txt": "old"},
    size="820x560",
)
case(
    "notes: search",
    "notes",
    [],
    "click 100 64\ntype bread\nclick 100 115\nwait 0.1\ntype !\nwait 1.3",
    {N + "a.txt": "milk", N + "b.txt": "bread"},
    {N + "b.txt": "bread!"},
)
