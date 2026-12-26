// SPDX-License-Identifier: GPL-3.0-or-later
// The environment of somebody who has logged in. What people install for themselves with pip, npm, cargo, go or gem
// goes to ~/.local and can be started by name. These folders come last in PATH, so that nothing in them can take the
// place of a program of the system.
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline void user_env(const char *home) {
    static const char *const E[][2] = {
        { "PATH", "/bin:/usr/bin:/usr/lib/jvm/default/bin:%s/.local/bin:%s/.local/share/gem/bin" },
        { "npm_config_prefix", "%s/.local" }, { "GOPATH", "%s/.local/share/go" }, { "GOBIN", "%s/.local/bin" },
        { "CARGO_INSTALL_ROOT", "%s/.local" }, { "GEM_HOME", "%s/.local/share/gem" }
    };
    char b[1200];
    if (strlen(home) > 400) return;
    for (unsigned i = 0; i < sizeof(E) / sizeof(*E); i++) {
        snprintf(b, sizeof(b), E[i][1], home, home);
        setenv(E[i][0], b, 1);
    }
}
