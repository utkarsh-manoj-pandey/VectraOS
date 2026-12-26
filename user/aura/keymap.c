// SPDX-License-Identifier: GPL-3.0-or-later
// Keyboard layouts. Each layout lists the characters of the 48 typing keys, plain and with Shift, in this order:
// ` 1..= | q..] | a..' | \ | the key next to the left Shift of European keyboards | z../
// "alt" holds pairs for AltGr: the key as it is on a US keyboard, then the character. "dead" keys wait for a letter to
// put an accent on.
#include "proto.h"

static const u8 KEYS[48] = { 41, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27,
    30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 43, 86, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53 };
#define US0 "`1234567890-=qwertyuiop[]asdfghjkl;'\\<zxcvbnm,./"
#define US1 "~!@#$%^&*()_+QWERTYUIOP{}ASDFGHJKL:\"|>ZXCVBNM<>?"

static const struct layout {
    const char *id, *name, *plain, *shift, *alt, *dead;
} LAYOUTS[] = {
    { "us", "English (US)", US0, US1, "", "" },
    { "uk", "English (UK)", "`1234567890-=qwertyuiop[]asdfghjkl;'#\\zxcvbnm,./",
        "¬!\"£$%^&*()_+QWERTYUIOP{}ASDFGHJKL:@~|ZXCVBNM<>?", "4€eéuúiíoóaá`¦", "" },
    { "in", "English (India)", US0, US1, "4₹5€", "" },
    { "intl", "English (US, accents)", US0, US1, "aáeéiíoóuúnñcçsßaáqäwåp öyülø5€zæ1¡/¿", "`~^'\"" },
    { "de", "German", "^1234567890ß´qwertzuiopü+asdfghjklöä#<yxcvbnm,.-",
        "°!\"§$%&/()=?`QWERTZUIOPÜ*ASDFGHJKLÖÄ'>YXCVBNM;:_", "2²3³7{8[9]0}-\\q@e€]~<|mµ", "^´`" },
    { "fr", "French", "²&é\"'(-è_çà)=azertyuiop^$qsdfghjklmù*<wxcvbn,;:!",
        "²1234567890°+AZERTYUIOP¨£QSDFGHJKLM%µ>WXCVBN?./§", "2~3#4{5[6|7`8\\9^0@-]=}e€]¤", "^¨" },
    { "es", "Spanish", "º1234567890'¡qwertyuiop`+asdfghjklñ´ç<zxcvbnm,.-",
        "ª!\"·$%&/()=?¿QWERTYUIOP^*ASDFGHJKLÑ¨Ç>ZXCVBNM;:_", "`\\1|2@3#4~5€6¬e€[[]]'{\\}", "`^´¨" },
    { "latam", "Spanish (Latin America)", "|1234567890'¿qwertyuiop´+asdfghjklñ{}<zxcvbnm,.-",
        "°!\"#$%&/()=?¡QWERTYUIOP¨*ASDFGHJKLÑ[]>ZXCVBNM;:_", "q@-\\]~'^\\`", "´¨" },
    { "it", "Italian", "\\1234567890'ìqwertyuiopè+asdfghjklòàù<zxcvbnm,.-",
        "|!\"£$%&/()=?^QWERTYUIOPé*ASDFGHJKLç°§>ZXCVBNM;:_", "e€[[]];@'#7{0}9`8~", "" },
    { "pt", "Portuguese", "\\1234567890'«qwertyuiop+´asdfghjklçº~<zxcvbnm,.-",
        "|!\"#$%&/()=?»QWERTYUIOP*`ASDFGHJKLÇª^>ZXCVBNM;:_", "2@3£4§5€7{8[9]0}e€[¨", "´`~^¨" },
    { "br", "Portuguese (Brazil)", "'1234567890-=qwertyuiop´[asdfghjklç~]\\zxcvbnm,.;",
        "\"!@#$%¨&*()_+QWERTYUIOP`{ASDFGHJKLÇ^}|ZXCVBNM<>:", "1¹2²3³4£5¢6¬=§q/w?e°[´]ª\\º", "´`~^¨" },
    { "be", "Belgian", "²&é\"'(§è!çà)-azertyuiop^$qsdfghjklmùµ<wxcvbn,;:=",
        "³1234567890°_AZERTYUIOP¨*QSDFGHJKLM%£>WXCVBN?./+", "1|2@3#4{5[6^9{0}e€[[]]'´\\`<\\/~", "^¨" },
    { "ch", "German (Switzerland)", "§1234567890'^qwertzuiopü¨asdfghjklöä$<yxcvbnm,.-",
        "°+\"*ç%&/()=?`QWERTZUIOPè!ASDFGHJKLéà£>YXCVBNM;:_", "1¦2@3#7|8¢-´=~e€[[]]'{\\}<\\", "^`¨" },
    { "nl", "Dutch (US with euro)", US0, US1, "5€eéuúiíoóaá", "" },
    { "se", "Swedish and Finnish", "§1234567890+´qwertyuiopå¨asdfghjklöä'<zxcvbnm,.-",
        "½!\"#¤%&/()=?`QWERTYUIOPÅ^ASDFGHJKLÖÄ*>ZXCVBNM;:_", "2@3£4$5€7{8[9]0}-\\e€]~<|mµ", "´`¨^" },
    { "no", "Norwegian", "|1234567890+\\qwertyuiopå¨asdfghjkløæ'<zxcvbnm,.-",
        "§!\"#¤%&/()=?`QWERTYUIOPÅ^ASDFGHJKLØÆ*>ZXCVBNM;:_", "2@3£4$5€7{8[9]0}=´e€]~mµ", "`¨^" },
    { "dk", "Danish", "½1234567890+´qwertyuiopå¨asdfghjklæø'<zxcvbnm,.-",
        "§!\"#¤%&/()=?`QWERTYUIOPÅ^ASDFGHJKLÆØ*>ZXCVBNM;:_", "2@3£4$5€7{8[9]0}=|e€]~<\\mµ", "´`¨^" },
    { "pl", "Polish", US0, US1, "aącćeęlłnńoósśxźzżu€", "" },
    { "cz", "Czech", ";+ěščřžýáíé=´qwertzuiopú)asdfghjklů§¨\\yxcvbnm,.-",
        "°1234567890%ˇQWERTZUIOP/(ASDFGHJKL\"!'|YXCVBNM?:_", "1~2@3#4$5%6^7&8*9{0}q\\w|e€[[]]", "´¨ˇ" },
    { "hu", "Hungarian", "0123456789öüóqwertzuiopőúasdfghjkléáűíyxcvbnm,.-",
        "§'\"+!%/=()ÖÜÓQWERTZUIOPŐÚASDFGHJKLÉÁŰÍYXCVBNM?:_", "q\\w|e€f[g]x#c&v@b{n}7`1~3^", "" },
    { "ro", "Romanian", "„1234567890-=qwertyuiopăîasdfghjklșțâ\\zxcvbnm,./",
        "”!@#$%^&*()_+QWERTYUIOPĂÎASDFGHJKLȘȚÂ|ZXCVBNM;:?", "e€[[]];;''\\\\,<.>", "" },
    { "tr", "Turkish", "\"1234567890*-qwertyuıopğüasdfghjklşi,<zxcvbnmöç.",
        "é!'^+%&/()=?_QWERTYUIOPĞÜASDFGHJKLŞİ;>ZXCVBNMÖÇ:", "2£3#4$5½7{8[9]0}-\\q@e€]~<|", "" },
    { "ru", "Russian", "ё1234567890-=йцукенгшщзхъфывапролджэ\\/ячсмитьбю.",
        "Ё!\"№;%:?*()_+ЙЦУКЕНГШЩЗХЪФЫВАПРОЛДЖЭ/|ЯЧСМИТЬБЮ,", "8₽", "" },
    { "ua", "Ukrainian", "'1234567890-=йцукенгшщзхїфівапролджє\\/ячсмитьбю.",
        "₴!\"№;%:?*()_+ЙЦУКЕНГШЩЗХЇФІВАПРОЛДЖЄ/|ЯЧСМИТЬБЮ,", "uґ", "" },
    { "gr", "Greek", "`1234567890-=;ςερτυθιοπ[]ασδφγηξκλ΄'\\<ζχψωβνμ,./",
        "~!@#$%^&*()_+:΅ΕΡΤΥΘΙΟΠ{}ΑΣΔΦΓΗΞΚΛ¨\"|>ΖΧΨΩΒΝΜ<>?", "e€", "΄¨" },
    { "dvorak", "Dvorak", "`1234567890[]',.pyfgcrl/=aoeuidhtns-\\<;qjkxbmwvz",
        "~!@#$%^&*(){}\"<>PYFGCRL?+AOEUIDHTNS_|>:QJKXBMWVZ", "", "" },
    { "colemak", "Colemak", "`1234567890-=qwfpgjluy;[]arstdhneio'\\<zxcvbkm,./",
        "~!@#$%^&*()_+QWFPGJLUY:{}ARSTDHNEIO\"|>ZXCVBKM<>?", "", "" },
};

static const struct {
    const char *accent, *pairs, *alone;
} ACCENTS[] = {
    { "´'΄", "aáeéiíoóuúyýcćnńsśzźAÁEÉIÍOÓUÚYÝCĆNŃSŚZŹαάεέηήιίοόυύωώΑΆΕΈΗΉΙΊΟΌΥΎΩΏ", "'" },
    { "`", "aàeèiìoòuùAÀEÈIÌOÒUÙ", "`" },
    { "^", "aâeêiîoôuûAÂEÊIÎOÔUÛ", "^" },
    { "¨\"", "aäeëiïoöuüyÿAÄEËIÏOÖUÜιϊυϋ", "\"" },
    { "~", "aãnñoõAÃNÑOÕ", "~" },
    { "ˇ", "cčdďeěnňrřsštťzžCČDĎEĚNŇRŘSŠTŤZŽ", "ˇ" },
};
int keymap_count(void) { return LEN(LAYOUTS); }
const char *keymap_id(int i) { return LAYOUTS[i].id; }
const char *keymap_name(int i) { return LAYOUTS[i].name; }

const char *keymap_title(const char *id) {
    for (int i = 0; i < LEN(LAYOUTS); i++)
        if (!strcmp(LAYOUTS[i].id, id)) return LAYOUTS[i].name;
    return id;
}

static u32 plain[128], shifted[128], altgr[128], pending;
static const struct layout *cur = &LAYOUTS[0];
static bool dead_alt;

static bool among(const char *list, u32 cp) {
    u32 c;
    for (int n; (n = utf8_get(list, &c)); list += n)
        if (c == cp) return true;
    return false;
}

void keymap_set(const char *id) {
    cur = &LAYOUTS[0];
    for (int i = 0; i < LEN(LAYOUTS); i++)
        if (!strcmp(LAYOUTS[i].id, id)) cur = &LAYOUTS[i];
    memset(plain, 0, sizeof(plain));
    memset(shifted, 0, sizeof(shifted));
    memset(altgr, 0, sizeof(altgr));
    pending = 0;
    const char *a = cur->plain, *b = cur->shift;
    u32 k, v;
    for (int i = 0; i < 48; i++) {
        a += utf8_get(a, &plain[KEYS[i]]);
        b += utf8_get(b, &shifted[KEYS[i]]);
    }
    for (const char *p = cur->alt; *p;) {
        p += utf8_get(p, &k);
        if (!*p) break;
        p += utf8_get(p, &v);
        for (int i = 0; i < 48; i++)
            if ((u32)(u8)US0[i] == k) altgr[KEYS[i]] = v;
    }
    // the extra key of Brazilian keyboards
    if (cur == &LAYOUTS[10]) {
        plain[89] = '/';
        shifted[89] = '?';
    }
    dead_alt = !strcmp(cur->id, "fr");
}

static u32 upper(u32 c) {
    return c < 128 ? (u32)toupper(c)
        : (c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) ||
            (c >= 0x430 && c <= 0x44F)
        ? c - 32
        : c >= 0x450 && c <= 0x45F                                                         ? c - 80
        : (c >= 0x100 && c < 0x180 && c != 0x131 && (c < 0x139 || c > 0x148) && c < 0x179) ? c & ~1u
        : ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E))                       ? (c - 1) | 1
                                                                                           : c;
}

static bool letter(u32 c) { return upper(c) != c; }

// The text a key produces (0 to 2 characters). mods: M_SHIFT, M_CAPS, M_NUM and 64 for AltGr.
int keymap_text(int code, int mods, u32 out[2]) {
    static const char pad[] = "789-456+1230.";
    if (code < 0 || code > 127) return 0;
    if (code == 57) {
        out[0] = ' ';
        if (pending) {
            for (int i = 0; i < LEN(ACCENTS); i++)
                if (among(ACCENTS[i].accent, pending)) utf8_get(ACCENTS[i].alone, &out[0]);
            pending = 0;
        }
        return 1;
    }
    if (code >= 71 && code <= 83) {
        if (code == 74 || code == 78 || mods & M_NUM) {
            out[0] = pad[code - 71];
            return 1;
        }
        return 0;
    }
    if (code == 55 || code == 98) {
        out[0] = code == 55 ? '*' : '/';
        return 1;
    }
    u32 c = mods & 64 ? altgr[code] : mods & M_SHIFT ? shifted[code] : plain[code];
    if (!c) return 0;
    if (mods & 64 && mods & (M_SHIFT | M_CAPS)) c = upper(c);
    else if (mods & M_CAPS && letter(plain[code])) c = mods & M_SHIFT ? plain[code] : upper(plain[code]);
    bool dead = among(cur->dead, c) && (!(mods & 64) || dead_alt);
    if (pending) {
        u32 p = pending, a, b;
        pending = 0;
        for (int i = 0; i < LEN(ACCENTS); i++)
            if (among(ACCENTS[i].accent, p))
                for (const char *q = ACCENTS[i].pairs; *q;) {
                    q += utf8_get(q, &a);
                    q += utf8_get(q, &b);
                    if (a == c) {
                        out[0] = b;
                        return 1;
                    }
                }
        out[0] = p;
        if (dead && c == p) return 1;
        out[1] = c;
        return 2;
    }
    if (dead) {
        pending = c;
        return 0;
    }
    out[0] = c;
    return 1;
}

u32 keymap_shortcut(int code, int mods) {  // the character of a key combination: always a Latin letter
    if (code < 0 || code > 127) return 0;
    u32 c = mods & M_SHIFT ? shifted[code] : plain[code];
    if (code == 57) return ' ';
    if (!c || c > 126) {
        c = 0;
        const char *us = mods & M_SHIFT ? US1 : US0;
        for (int i = 0; i < 48; i++)
            if (KEYS[i] == code) c = us[i];
    }
    return c;
}

int keymap_nav(int code) {  // keypad without Num Lock
    static const u8 t[13] = { 102, 103, 104, 0, 105, 0, 106, 0, 107, 108, 109, 110, 111 };
    return code >= 71 && code <= 83 ? t[code - 71] : 0;
}
