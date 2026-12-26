# SPDX-License-Identifier: GPL-3.0-or-later
"""Settings: every page opens and shows its title. What the controls do is checked by tests/settings.py."""

import re

SOURCE = (ROOT / "user/apps/settings.c").read_text()
FUNCTIONS = dict(re.findall(r'^static void (p_\w+)\(void\) \{\n(?:    .*\n){0,14}?    title\("([^"]+)"', SOURCE, re.M))


def shows(what):
    def check(home, out):
        seen = [x.split("\t", 5)[5] for x in (home / "page").read_text().splitlines() if "\twritten\t" in x]
        return None if what in seen else f"“{what}” is not on the page: {seen[-20:]}"

    return check


for page, fn in re.findall(r'^    \{ "(\w+)", "[^"]+", "[\w-]+", (p_\w+),', SOURCE, re.M):
    case(
        f"settings: {page}",
        "settings",
        [page],
        "wait 0.1\nlist page",
        size="960x660",
        check=shows(FUNCTIONS.get(fn, "VectraOS")),
        env=dict(VSYS_LOG="vsys.log", VX_NET="1", VX_SOUND="1", VX_PLAIN="1"),
    )
