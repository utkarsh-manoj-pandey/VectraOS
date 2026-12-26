# SPDX-License-Identifier: GPL-3.0-or-later
"""Help: moving between the pages, searching, links to apps, and whether every link in every page leads somewhere."""

import re

HELP = ROOT / "assets/help"
PAGES = {re.sub(r"^[0-9]+-", "", p.name): p.read_text() for p in HELP.glob("*.md")}


def links(home, out):
    sources = ("user/aura/theme.c", "user/aura/icons.c", "user/apps/settings.c")
    theme, icons, sets = (re.sub(r'\{\s+"', '{ "', re.sub(r'",\s+"', '", "', (ROOT / x).read_text())) for x in sources)
    for name, text in PAGES.items():
        head = [x.strip() for x in re.match(r"<!-- (.*?) -->", text)[1].split("|")]
        if len(head) != 4 or f'{{ "{head[1]}", "' not in icons:
            return f"{name}: the first line is not right: {head}"
        for target in re.findall(r"\]\(([^)]*)\)", text):
            if target.startswith("run:"):
                app, *rest = target[4:].replace("%20", " ").split()
                if f'{{ "{app}", "' not in theme or (app == "settings" and rest and f'{{ "{rest[0]}", "' not in sets):
                    return f"{name}: there is no {target}"
            elif target not in PAGES:
                return f"{name}: there is no page {target}"
    return None


case("help: every link leads somewhere", "help", [], "wait 0.2", check=links)
case("help: open an app", "help", ["files"], "click 310 126", size="960x640", said=["launch: files"])
case(
    "help: a page of the settings",
    "help",
    ["start"],
    "click 602 393",
    size="960x640",
    said=["launch: settings wallpaper"],
)
case(
    "help: search, Enter, and back again",
    "help",
    [],
    "type passphrase\nwait 0.3\nkey enter\nwait 0.3\nkey alt+left\nwait 0.2\nclick 602 393",
    size="960x640",
    said=["launch: settings wallpaper"],
)
case(
    "help: a link to another page",
    "help",
    ["start"],
    "click 533 522\nwait 0.3\nclick 409 288",
    size="960x640",
    said=["launch: installer"],
)
