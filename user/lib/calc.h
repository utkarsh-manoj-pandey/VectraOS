// SPDX-License-Identifier: GPL-3.0-or-later
// Expression evaluator, used by the calc command, the Calculator app and the launcher.
#pragma once

struct calc {
    double ans, mem;
    int degrees, base;
    const char *error;
    double (*var)(void *arg, const char *name, int len, int *known);
    void *arg;
};

double calc_eval(struct calc *c, const char *text);  // sets c->error (NULL when fine)
char *calc_format(double v, char *out, int n);       // up to 12 significant digits, exponent when needed
