// SPDX-License-Identifier: GPL-3.0-or-later
// Days are counted from 1 January 1970, times are minutes of the local day.
#pragma once
#include "apps.h"

extern const char *const WD[], *const MN[];  // "Sunday" …, "January" …
int to_day(int y, int m, int d);             // m and d from 1
void from_day(int z, int *y, int *m, int *d);
int wday(int d);  // 0 = Sunday
int mdays(int y, int m);
int now_day(int *min);  // today, and the minute of the day
time_t moment(int day, int min);
const char *hm(int m);       // "14:05" or "2:05 PM", static buffer
const char *day_str(int d);  // "Sunday, 27 December 2026"
