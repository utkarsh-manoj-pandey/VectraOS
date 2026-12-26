# SPDX-License-Identifier: GPL-3.0-or-later
"""Shared by settings.py and panel.py: a picture as a list of what is written and what can be clicked (the command "list" of
AURA_SCRIPT). An entry is [x, y, w, h, kind, name] with kinds like button, toggle, slider, list, card, row; texts have the kind "written"."""

import difflib, os, pathlib, sys

R = pathlib.Path(__file__).resolve().parent.parent
BIN = pathlib.Path(os.environ.get("BIN", R / "build/host")).resolve()


def title(items, k):
    """what stands next to a control"""
    x, y, w, h, kind, name = k[:6]
    x, y, w, h = map(float, (x, y, w, h))
    if kind in ("card", "area", "row"):  # below the picture, or nothing
        inside = [
            i[5]
            for i in items
            if i[4] == "written" and x <= float(i[0]) < x + w and y <= float(i[1]) < y + h and i[5].strip()
        ]
        if kind != "card":
            return " / ".join([name] * (name not in ("", "0", "1")) + inside[:2])
        return inside[-2 if name.endswith(" ") and len(inside) > 1 else -1] if inside else name
    line = [i for i in items if i[4] == "written" and abs(float(i[1]) + 14 - y - h / 2) < 24 and 226 < float(i[0]) < x]
    left = min(line, key=lambda i: (float(i[0]), float(i[1])))[5].strip() if line else ""
    return " / ".join(x for x in (left, name.split("|")[0] if kind == "list" else name) if x)


def use(k):
    """the script that uses a control"""
    x, y, w, h = map(float, k[:4])
    at = f"click {x + w / 2:.0f} {y + h / 2:.0f}"
    if k[4] == "slider":
        v, lo, hi = map(float, k[5].split())
        return f"click {x + w * (0.3 if (v - lo) / (hi - lo) > 0.6 else 0.8):.0f} {y + h / 2:.0f}"
    if k[4] == "list":
        sel, items = k[5].split(" ", 1)
        return at + "\nkey " + ("up" if int(sel) == items.count("|") and int(sel) else "down") + "\nkey enter"
    if k[4] == "text":
        return at + "\nkey ctrl+a\ntype 17"
    if k[4] == "widget":
        return f"drag {x + w / 2:.0f} {y + h / 2:.0f} {x + w / 2 - 90:.0f} {y + h / 2 + 30:.0f}"
    if k[4] in ("double", "icon"):
        return at.replace("click", "double")
    return at


def report(name, got, states):
    """compares with tests/NAME.txt; ends the program"""
    file, state = R / f"tests/{name}.txt", lambda x: x.split(" | ")[0]
    old = file.read_text().splitlines() if file.exists() else []
    if "--write" in sys.argv:
        new = {k: [x for x in got if state(x) == k] for k in states}
        both = dict.fromkeys(
            map(state, old if len(sys.argv) > 2 else [])
        )  # the others stay, and everything keeps its place
        both.update(dict.fromkeys(new))
        old = [y for k in both for y in new.get(k, [x for x in old if state(x) == k])]
        file.write_text("\n".join(old) + "\n")
    place = {k: i for i, k in enumerate(dict.fromkeys(map(state, got)))}
    old = sorted([x for x in old if state(x) in states], key=lambda x: place.get(state(x), -1))
    diff = [x for x in difflib.unified_diff(old, got, "expected", "now", lineterm="", n=0) if not x.startswith("@@")]
    nothing = [x for x in got if x.endswith("NOTHING") and " → " not in x]
    last = f"{name}: {len(got)} controls used, {len(nothing)} without effect, {len(diff)} lines different"
    print("\n".join(diff + nothing + [last]))
    sys.exit(bool(diff or nothing))
