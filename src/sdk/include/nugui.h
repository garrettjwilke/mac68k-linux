/*
 * nugui.h: shared classic Macintosh UI widgets for NugDesk SDK apps.
 *
 * Uses NUG_SYSTEM (Mac ROM Chicago 12 via direct ASM when NUG_DIRECT is active)
 * and classic Mac geometry: rounded buttons (rrect), slim 1px vertical carets
 * in proportional text boxes, checkboxes, chamfered radio buttons, and
 * shadowed popup menus.
 */
#ifndef NUGUI_H
#define NUGUI_H

#include "nugfield.h"

/* Classic Mac rounded rectangle outline (2px chamfered corners). */
void nug_rrect(int win, int x, int y, int w, int h);

/* Classic Mac rounded push button.
 * def: double outer default ring; down: inverted; enabled: 0 dims the button. */
void nug_btn(int win, int x, int y, int w, int h,
	     const char *label, int def, int down, int enabled);

/* Classic Mac 12x12 checkbox & radio button at (x, y). */
void nug_checkbox(int win, int x, int y, int checked);
void nug_radio(int win, int x, int y, int checked);

/* Classic Mac shadowed popup menu box with Chicago 12 label & triangle. */
void nug_popup(int win, int x, int y, int w, int h, const char *label);

/* Classic Mac framed text input box using NUG_SYSTEM (Chicago 12) with
 * horizontal scrolling, inverted selection, and a slim 1px vertical caret.
 * mask_char: 0 for normal text, or '*' for password fields. */
void nug_tbox_draw(int win, struct nf *f, int x, int y, int w, int h,
		   int focus, char mask_char);

/* Character index in f at pixel offset dx from the text's left edge (x + 4). */
int  nug_tbox_index(const struct nf *f, int dx, char mask_char);

#endif
