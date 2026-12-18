/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The viewer window: path and password entries, an Open button, a
 * status line and a page canvas. main.c owns opening documents on a
 * worker thread and hands finished images to taos_viewer_set_image. */
#ifndef TAOS_VIEWER_H
#define TAOS_VIEWER_H

#include <atom/atom.h>

#include "document.h"

struct taos_viewer {
	atom_widget *path_entry;
	atom_widget *password_entry;
	atom_widget *status;
	atom_widget *canvas;
	struct taos_image image; /* owned; replaced by set_image */
};

/* Build the viewer inside win. initial_path may be NULL. on_open is
 * called (with data) when Open is activated (button or Enter). */
void taos_viewer_build(struct taos_viewer *v, atom_widget *win,
	const char *initial_path, atom_cb on_open, void *data);
void taos_viewer_free(struct taos_viewer *v);

/* Take ownership of img's pixels (the struct is consumed). */
void taos_viewer_set_image(struct taos_viewer *v, struct taos_image *img);
void taos_viewer_set_status(struct taos_viewer *v, const char *text);
void taos_viewer_set_path(struct taos_viewer *v, const char *text);
const char *taos_viewer_path(const struct taos_viewer *v);
const char *taos_viewer_password(const struct taos_viewer *v);

#endif
