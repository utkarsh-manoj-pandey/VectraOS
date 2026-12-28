// SPDX-License-Identifier: GPL-3.0-or-later
// What Vectra OS Assistant knows and can do (ask.c). An answer is text with a mark at the beginning of a line:
//   text   "- " list   "# " heading   "`" a command   "=icon\tleft\tright\t0.4" a fact, with a bar when there is a
//   number
//   ">label\taction" a button   "?question" something to ask next   "!" a warning   "@path" a file
// Actions: run:COMMAND  open:PATH-OR-ADDRESS  type:TERMINAL COMMAND  copy:TEXT  ask:QUESTION  undo:  session:N  trash:
#pragma once
#include "apps.h"

char *ask_answer(const char *question);    // malloc'ed; does at once what can be taken back
const char *ask_do(const char *action);    // runs one; what to say about it, or NULL
bool ask_first_action(char *o, int size);  // of the last answer, for "yes"
