# SPDX-License-Identifier: GPL-3.0-or-later
"""Languages: what is shown, the first programs of the light languages, and what the app asks the system service to do."""

FULL = "python3 3.14.11\ngcc 15.2.0\nnodejs 26.0.0\nlua5.5 5.5.1\nbash 5.3.9\n"
STICK = "none\n0\nSanDisk Ultra\n700145664"


def languages(name, args, script, want, answer=STICK, env=None, said=None, files=None):
    def check(home, out):
        p = home / "vsys.log"
        got = [x for x in p.read_text().splitlines() if x != "packs"] if p.exists() else []
        return None if got == want else f"asked for {got}\n{out[-600:]}"

    case(
        "languages: " + name,
        "languages",
        args,
        "wait 0.3\n" + script + "\nwait 0.4",
        {"list": FULL, **(files or {})},
        size="880x620",
        check=check,
        said=said,
        env=dict(AURA_LANGS="list", VSYS_LOG="vsys.log", VSYS_ANSWER=answer, **(env or {})),
    )


languages("install the pack", [], "click 803 177", ["packs-install"])
languages(
    "install, and it ends well",
    [],
    "click 803 177\nwait 0.8",
    ["packs-install", "remount-packs"],
    env=dict(AURA_JOB="job"),
    files={"job": "P 0.1 Copying the programming languages\nP 1.000 Finished\nDONE The languages are installed\n"},
)
languages(
    "install, and the disk is full",
    [],
    "click 803 177\nwait 0.8",
    ["packs-install"],
    env=dict(AURA_JOB="job"),
    files={"job": "ERROR There is not enough space on the disk, 734 MB are needed\n"},
)
languages("no button without a medium", [], "click 803 177", [], answer="none\n0\n\n0")
languages(
    "remove the pack after a question",
    [],
    "move 600 400\nscroll 50\nwait 0.5\nclick 795 563\nwait 0.3\nkey enter",
    ["packs-remove"],
    answer="disk\n700145664",
)
languages(
    "do not remove it",
    [],
    "move 600 400\nscroll 50\nwait 0.5\nclick 795 563\nwait 0.3\nkey esc",
    [],
    answer="disk\n700145664",
)
languages("a prompt", ["python"], "click 478 197", [], said=["launch: terminal -e 'python3'"])
languages("a light prompt", ["python"], "click 796 197", [], said=["launch: terminal -e 'micropython'"])
languages("write a program", ["rust"], "click 790 262", [], said=["launch: editor --new=rust"])
languages(
    "the arrow keys go through the list",
    [],
    "key down\nkey down\nkey down\nclick 790 262",
    [],
    said=["launch: editor --new=cpp"],
)
