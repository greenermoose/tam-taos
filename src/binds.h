/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared libtam-tui action table and evdev-to-tam_key translation for
 * tam-taos. Supports built-in defaults, user key files, live reload,
 * Commands menu, Guide, and --binds output. */
#ifndef TAOS_BINDS_H
#define TAOS_BINDS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <tam_tui.h>

#define TAOS_TUI_VIEW "view"

tam_tui_actions_t *taos_binds_new(bool user, char *err, size_t cap);
int taos_binds_print(FILE *out);
bool taos_key_from_atom(uint32_t key, unsigned mods, uint32_t cp,
	tam_key_event_t *out);

#endif
