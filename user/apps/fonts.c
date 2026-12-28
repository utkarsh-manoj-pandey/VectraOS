// SPDX-License-Identifier: GPL-3.0-or-later
// The fonts that documents name, and which of our faces stands for them.
#include "rich.h"

int rd_family(const char *n) {
    static const char *const SERIF[] = { "serif", "times", "georgia", "cambria", "garamond", "palatino", "roman",
        "book", "century", "minion", "didot", "baskerville", "constantia" },
                             *const MONO[] = { "mono", "courier", "consol", "menlo", "code", "terminal", "typewriter" };
    for (int i = 0; i < LEN(MONO); i++)
        if (strcasestr(n, MONO[i])) return 2;
    if (strcasestr(n, "sans")) return 0;
    for (int i = 0; i < LEN(SERIF); i++)
        if (strcasestr(n, SERIF[i])) return 1;
    return 0;
}

// Which of our faces stands for a font, and the room of its lines above and below the base line in parts of its size:
// as much as other programs give it, whatever our face has. The first entry that is a part of the name counts.
static const struct {
    const char *name;
    u8 face, bold;
    float up, down;
} FNT[] = { { "Inter", F_REG, 0, .969f, .241f }, { "JetBrains", F_MONO, 0, 1.02f, .3f },
    { "Arial Black", F_ARIAL, 1, 1.101f, .31f }, { "Arial", F_ARIAL, 0, .938f, .212f },
    { "Helvet", F_ARIAL, 0, .938f, .212f }, { "Liberation Sans", F_ARIAL, 0, .938f, .212f },
    { "Calibri", F_CALIBRI, 0, .952f, .269f }, { "Carlito", F_CALIBRI, 0, .952f, .269f },
    { "Candara", F_CALIBRI, 0, .952f, .269f }, { "Corbel", F_CALIBRI, 0, .952f, .269f },
    { "Cambria", F_CAMBRIA, 0, .95f, .222f }, { "Caladea", F_CAMBRIA, 0, .95f, .222f },
    { "Times", F_TIMES, 0, .934f, .216f }, { "Liberation Serif", F_TIMES, 0, .934f, .216f },
    { "Courier", F_COURIER, 0, .833f, .3f }, { "Liberation Mono", F_COURIER, 0, .833f, .3f },
    { "Georgia", F_GEORGIA, 0, .917f, .219f }, { "Gelasio", F_GEORGIA, 0, .917f, .219f },
    { "Constantia", F_GEORGIA, 0, .952f, .269f }, { "Palatino", F_GEORGIA, 0, 1.066f, .283f },
    { "Book Antiqua", F_GEORGIA, 0, .923f, .282f }, { "Bookman", F_GEORGIA, 0, .928f, .246f },
    { "Century Gothic", F_VERDANA, 0, 1.006f, .22f }, { "Century", F_GEORGIA, 0, .978f, .222f },
    { "Garamond", F_TIMES, 0, .862f, .263f }, { "Comic", F_COMIC, 0, 1.102f, .292f },
    { "Verdana", F_VERDANA, 0, 1.005f, .21f }, { "Tahoma", F_ARIAL, 0, 1.001f, .207f },
    { "Segoe UI", F_ARIAL, 0, 1.079f, .251f }, { "Trebuchet", F_ARIAL, 0, .939f, .222f },
    { "Impact", F_ARIAL, 1, 1.009f, .211f }, { "Franklin", F_ARIAL, 0, .916f, .217f },
    { "Gill Sans", F_CALIBRI, 0, .918f, .231f }, { "Consol", F_MONO, 0, .914f, .258f },
    { "Lucida Console", F_MONO, 0, .789f, .211f }, { "Lucida", F_VERDANA, 0, .967f, .211f },
    { "Aptos", F_ARIAL, 0, .98f, .3f }, { "DejaVu Sans Mono", F_MONO, 0, .928f, .236f },
    { "DejaVu Serif", F_GEORGIA, 0, .928f, .236f }, { "DejaVu", F_VERDANA, 0, .928f, .236f },
    { "Open Sans", F_REG, 0, 1.069f, .293f }, { "Noto Serif", F_GEORGIA, 0, 1.069f, .293f },
    { "Noto Sans Mono", F_MONO, 0, 1.069f, .293f }, { "Noto", F_REG, 0, 1.069f, .293f },
    { "Roboto Mono", F_MONO, 0, 1.048f, .271f }, { "Roboto", F_ARIAL, 0, .928f, .244f },
    { "Lato", F_ARIAL, 0, .987f, .213f }, { "Montserrat", F_REG, 0, .968f, .251f },
    { "Poppins", F_REG, 0, 1.15f, .35f }, { "Source Code", F_MONO, 0, .984f, .273f },
    { "Source S", F_CALIBRI, 0, .984f, .273f }, { "Ubuntu Mono", F_MONO, 0, .83f, .17f },
    { "Ubuntu", F_ARIAL, 0, .96f, .189f }, { "Merriweather", F_GEORGIA, 0, .984f, .273f },
    { "Playfair", F_GEORGIA, 0, 1.082f, .251f }, { "Nunito", F_ARIAL, 0, 1.011f, .353f },
    { "", F_ARIAL, 0, .938f, .212f }, { "", F_TIMES, 0, .934f, .216f }, { "", F_MONO, 0, .833f, .3f } };

int fnt_of(const char *name) {
    for (int i = 0; i < LEN(FNT) - 3; i++)
        if (strcasestr(name, FNT[i].name)) return i;
    return LEN(FNT) - 3 + rd_family(name);
}

int fnt_face(int k, int fl) {
    static const u8 OWN[2][4] = { { F_REG, F_BOLD, F_ITALIC, F_BOLDITALIC },
        { F_MONO, F_MONOBOLD, F_MONO, F_MONOBOLD } };
    int f = FNT[k].face, s = (fl & 3) | FNT[k].bold;
    return f == F_REG ? OWN[0][s] : f == F_MONO ? OWN[1][s] : f + s;
}

void fnt_rise(int k, float size, float *up, float *down) { *up = FNT[k].up * size, *down = FNT[k].down * size; }

float pb_natural(const char *name, int kind) {
    int k = fnt_of(name);
    if (k >= LEN(FNT) - 3 && !rd_family(name)) k = LEN(FNT) - 3 + CLAMP(kind, 0, 2);
    return FNT[k].up + FNT[k].down;
}
