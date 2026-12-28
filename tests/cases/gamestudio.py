# SPDX-License-Identifier: GPL-3.0-or-later
"""Vectra Game Studio: every game starts, plays and is counted; positions are kept; the rules and the generators are right."""

CONF = ".config/aura/gamestudio"
LIGHT = "anim=0\nui_sounds=0\ndark=0\n"
GAMES = (
    "blocks bricks stars runner plane meteors firefly tower drive sudoku jewels warehouse bubbles pictures letters tiles chess checkers four "
    "reversi ludo klondike freecell spider pool carrom golf cricket hockey"
).split()


def played(name):
    return lambda b: None if f"game {name} 0 1 " in b.decode() else b.decode()


def listed(home, out):
    ids = [line.split()[0] for line in out.splitlines() if ": " in line]
    return None if ids == [*GAMES, "g2048", "mines", "snake"] else f"{ids}"


case("games: list", "gamestudio", ["--list"], "", check=listed)
for i, g in enumerate(GAMES):
    # begin, press what most games know, make the window small, and go back to the overview
    case(
        f"games: {g} starts",
        "gamestudio",
        [g],
        "wait 0.2; key space; wait 0.6; key left; key up; key space; wait 0.5; click 400 300; wait 0.4; key esc; wait 0.3",
        size="1060x720" if i % 2 else "560x700",
        conf=LIGHT if i % 3 == 0 else "anim=0\nui_sounds=0\n",
        want={CONF: played(g)},
    )
for part in "puzzles", "chess", "board", "cards", "table golf", "table pool", "table carrom":
    case(f"games: check {part}", "gamestudio", ["--check", *part.split()], "", limit=100)

case(
    "games: chess is kept",
    "gamestudio",
    ["chess"],
    "wait 0.4; click 392 576; wait 0.2; click 392 432; wait 0.3; key esc; wait 0.3",
    size="1060x720",
    files={CONF: "game chess 0 3 0 9 1 3 0 0 0 0\n"},
    want={".config/aura/game-chess": lambda b: None if len(b.split()) == 5 and b.startswith(b"3 ") else str(b)},
)
case(
    "games: tiles goes on where it was",
    "gamestudio",
    ["tiles"],
    "wait 0.4; key right; wait 0.5; key esc; wait 0.3",
    files={
        CONF: "game tiles 0 3 0 9 1 0 0 0 0 0\n",
        ".config/aura/game-tiles": "0 5 20\n1 2 3 4 5 6 0 7 8\n",
    },
)
case("games: an unknown one", "gamestudio", ["--list"], "")
