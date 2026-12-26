// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#define RX_GROUPS 32
enum { RX_ICASE = 1, RX_DOTALL = 2, RX_MULTI = 4, RX_LITERAL = 8 };
struct rx *rx_new(const char *s, int n, int flags);
const char *rx_error(struct rx *r, int *at);  // NULL: the pattern is good; at: where the mistake is
int rx_groups(struct rx *r);
int rx_named(struct rx *r, struct sym *s);
// cap: pairs of offsets, first the whole match
bool rx_at(struct rx *r, const char *s, int len, int from, bool whole, int *cap);
bool rx_find(struct rx *r, const char *s, int len, int from, int *cap);
