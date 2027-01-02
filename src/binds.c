/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared libtam-tui action table for tam-taos. Follows the Tamlinux
 * keybinding standard (tam-idol 1.18.0). */
#include "binds.h"

#include <stdlib.h>
#include <string.h>

#include <atom/keys.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const tam_tui_action_t builtin[] = {
	{ "guidance",     "Guide",                        { "Ctrl+G", "g" },     TAM_TUI_HINT },
	{ "quit",         "Quit",                         { "Ctrl+Q", "q" },     TAM_TUI_HINT },
	{ "execute",      "Commands",                     { "Ctrl+E" },          TAM_TUI_HINT },
	{ "find",         "Find text",                    { "Ctrl+F", "/" },     TAM_TUI_HINT | TAM_TUI_MENU },
	{ "find-next",    "Next match",                   { "n" },               TAM_TUI_MENU },
	{ "find-prev",    "Previous match",               { "N" },               TAM_TUI_MENU },
	{ "goto",         "Go to page or label",          { "j" },               TAM_TUI_HINT | TAM_TUI_MENU },
	{ "link-back",    "Back from link jump",          { "Backspace" },       TAM_TUI_MENU },
	{ "copy",         "Copy selection",               { "Ctrl+C" },          TAM_TUI_HINT | TAM_TUI_MENU },
	{ "select-all",   "Select all text on page",      { "Ctrl+A" },          TAM_TUI_MENU },
	{ "cancel-mode",  "Clear selection or search",    { "Escape" },          0 },
	{ "next-page",    "Next page",                    { "PageDown", "Space" }, TAM_TUI_MENU },
	{ "prev-page",    "Previous page",                { "PageUp", "b" },     TAM_TUI_MENU },
	{ "first-page",   "First page",                   { "Home" },            TAM_TUI_MENU },
	{ "last-page",    "Last page",                    { "End" },             TAM_TUI_MENU },
	{ "scroll-up",    "Scroll up",                    { "Up" },              0 },
	{ "scroll-down",  "Scroll down",                  { "Down" },            0 },
	{ "scroll-left",  "Scroll left or previous page", { "Left" },            0 },
	{ "scroll-right", "Scroll right or next page",    { "Right" },           0 },
	{ "zoom-in",      "Zoom in",                      { "+", "=" },          TAM_TUI_MENU },
	{ "zoom-out",     "Zoom out",                     { "-" },               TAM_TUI_MENU },
	{ "fit-page",     "Fit page",                     { "0" },               TAM_TUI_MENU },
	{ "fit-width",    "Fit width",                    { NULL },              TAM_TUI_MENU },
	{ "rotate",       "Rotate 90 degrees clockwise",  { "R", "r" },          TAM_TUI_MENU },
	{ "open",         "Focus PDF path entry",         { "Ctrl+O" },          TAM_TUI_MENU },
	{ "reload-keys",  "Reload keys",                  { NULL },              TAM_TUI_MENU },
};

tam_tui_actions_t *taos_binds_new(bool user, char *err, size_t cap)
{
	if (err != NULL && cap > 0)
		err[0] = '\0';
	tam_tui_actions_t *a = tam_tui_actions_new("tam-taos");
	if (a == NULL) {
		if (err != NULL && cap > 0)
			snprintf(err, cap, "out of memory");
		return NULL;
	}
	if (tam_tui_actions_add(a, TAOS_TUI_VIEW, builtin, COUNT(builtin)) < 0 ||
		tam_tui_actions_key_layer(a, false, NULL, NULL) < 0) {
		if (err != NULL && cap > 0)
			snprintf(err, cap, "out of memory");
		tam_tui_actions_free(a);
		return NULL;
	}
	const char *prefix = getenv("TAM_TAOS_PREFIX");
	if (tam_tui_actions_load(a, user, prefix, err, cap) < 0) {
		char key[64];
		if (!tam_tui_actions_key(a, TAOS_TUI_VIEW, "quit", key,
				sizeof key)) {
			tam_tui_actions_free(a);
			return NULL;
		}
	}
	return a;
}

static int write_binds(void *ctx, const char *buf, size_t len)
{
	FILE *out = ctx;
	return fwrite(buf, 1, len, out) == len ? 0 : -1;
}

int taos_binds_print(FILE *out)
{
	tam_tui_actions_t *a = taos_binds_new(true, NULL, 0);
	if (a == NULL)
		return -1;
	int rc = tam_tui_actions_binds(a, write_binds, out);
	tam_tui_actions_free(a);
	return rc;
}

static uint32_t evdev_char(uint32_t key, bool shift)
{
	switch (key) {
	case ATOM_KEY_A: return shift ? 'A' : 'a';
	case ATOM_KEY_B: return shift ? 'B' : 'b';
	case ATOM_KEY_C: return shift ? 'C' : 'c';
	case ATOM_KEY_D: return shift ? 'D' : 'd';
	case ATOM_KEY_E: return shift ? 'E' : 'e';
	case ATOM_KEY_F: return shift ? 'F' : 'f';
	case ATOM_KEY_G: return shift ? 'G' : 'g';
	case ATOM_KEY_H: return shift ? 'H' : 'h';
	case ATOM_KEY_I: return shift ? 'I' : 'i';
	case ATOM_KEY_J: return shift ? 'J' : 'j';
	case ATOM_KEY_K: return shift ? 'K' : 'k';
	case ATOM_KEY_L: return shift ? 'L' : 'l';
	case ATOM_KEY_M: return shift ? 'M' : 'm';
	case ATOM_KEY_N: return shift ? 'N' : 'n';
	case ATOM_KEY_O: return shift ? 'O' : 'o';
	case ATOM_KEY_P: return shift ? 'P' : 'p';
	case ATOM_KEY_Q: return shift ? 'Q' : 'q';
	case ATOM_KEY_R: return shift ? 'R' : 'r';
	case ATOM_KEY_S: return shift ? 'S' : 's';
	case ATOM_KEY_T: return shift ? 'T' : 't';
	case ATOM_KEY_U: return shift ? 'U' : 'u';
	case ATOM_KEY_V: return shift ? 'V' : 'v';
	case ATOM_KEY_W: return shift ? 'W' : 'w';
	case ATOM_KEY_X: return shift ? 'X' : 'x';
	case ATOM_KEY_Y: return shift ? 'Y' : 'y';
	case ATOM_KEY_Z: return shift ? 'Z' : 'z';
	case ATOM_KEY_0: return shift ? ')' : '0';
	case ATOM_KEY_1: return shift ? '!' : '1';
	case ATOM_KEY_2: return shift ? '@' : '2';
	case ATOM_KEY_3: return shift ? '#' : '3';
	case ATOM_KEY_4: return shift ? '$' : '4';
	case ATOM_KEY_5: return shift ? '%' : '5';
	case ATOM_KEY_6: return shift ? '^' : '6';
	case ATOM_KEY_7: return shift ? '&' : '7';
	case ATOM_KEY_8: return shift ? '*' : '8';
	case ATOM_KEY_9: return shift ? '(' : '9';
	case ATOM_KEY_MINUS: return shift ? '_' : '-';
	case ATOM_KEY_KPMINUS: return '-';
	case ATOM_KEY_EQUAL: return shift ? '+' : '=';
	case ATOM_KEY_KPPLUS: return '+';
	case ATOM_KEY_SLASH: return shift ? '?' : '/';
	case ATOM_KEY_KPSLASH: return '/';
	case ATOM_KEY_SPACE: return ' ';
	default: return 0;
	}
}

bool taos_key_from_atom(uint32_t key, unsigned mods, uint32_t cp,
	tam_key_event_t *out)
{
	if (out == NULL)
		return false;
	memset(out, 0, sizeof(*out));
	if (mods & ATOM_MOD_META)
		return false;
	unsigned tmods = 0;
	if (mods & ATOM_MOD_CTRL)
		tmods |= TAM_MOD_CTRL;
	if (mods & ATOM_MOD_ALT)
		tmods |= TAM_MOD_ALT;
	if (mods & ATOM_MOD_SHIFT)
		tmods |= TAM_MOD_SHIFT;

	switch (key) {
	case ATOM_KEY_ESC:
		out->type = TAM_KEY_ESC;
		out->mods = tmods;
		return true;
	case ATOM_KEY_BACKSPACE:
		out->type = TAM_KEY_BACKSPACE;
		out->mods = tmods;
		return true;
	case ATOM_KEY_TAB:
		out->type = TAM_KEY_TAB;
		out->mods = tmods;
		return true;
	case ATOM_KEY_ENTER:
	case ATOM_KEY_KPENTER:
		out->type = TAM_KEY_ENTER;
		out->mods = tmods;
		return true;
	case ATOM_KEY_UP:
		out->type = TAM_KEY_UP;
		out->mods = tmods;
		return true;
	case ATOM_KEY_DOWN:
		out->type = TAM_KEY_DOWN;
		out->mods = tmods;
		return true;
	case ATOM_KEY_LEFT:
		out->type = TAM_KEY_LEFT;
		out->mods = tmods;
		return true;
	case ATOM_KEY_RIGHT:
		out->type = TAM_KEY_RIGHT;
		out->mods = tmods;
		return true;
	case ATOM_KEY_HOME:
		out->type = TAM_KEY_HOME;
		out->mods = tmods;
		return true;
	case ATOM_KEY_END:
		out->type = TAM_KEY_END;
		out->mods = tmods;
		return true;
	case ATOM_KEY_PAGEUP:
		out->type = TAM_KEY_PAGE_UP;
		out->mods = tmods;
		return true;
	case ATOM_KEY_PAGEDOWN:
		out->type = TAM_KEY_PAGE_DOWN;
		out->mods = tmods;
		return true;
	case ATOM_KEY_DELETE:
		out->type = TAM_KEY_DELETE;
		out->mods = tmods;
		return true;
	case ATOM_KEY_INSERT:
		out->type = TAM_KEY_INSERT;
		out->mods = tmods;
		return true;
	default:
		break;
	}

	bool ctrl = (mods & ATOM_MOD_CTRL) != 0;
	bool shift = (mods & ATOM_MOD_SHIFT) != 0;
	uint32_t ch = 0;
	if (!ctrl && cp >= 32)
		ch = cp;
	else
		ch = evdev_char(key, ctrl ? false : shift);
	if (ch == 0)
		return false;
	out->type = TAM_KEY_CHAR;
	out->codepoint = ch;
	out->mods = tmods & ~TAM_MOD_SHIFT;
	return true;
}
