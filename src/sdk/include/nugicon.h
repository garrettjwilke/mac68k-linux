/*
 * nugicon.h: shared 1-bit PNG icon rendering API for NugDesk apps.
 *
 * Any app can use:
 *   1. Shared SDK UI icons: #include "nug_ui_icons.h" (from src/sdk/icons/*.png)
 *   2. Per-app PNG icons: drop *.png into src/apps/<app>/icons/ and
 *      #include "app_icons.h" (auto-generated during build by nugicons.py).
 */
#ifndef NUGICON_H
#define NUGICON_H

struct nug_icon {
	short w, h;
	const unsigned short *bits;	/* row-major 1bpp, (w + 15) / 16 words per row */
};

/* Draw icon at (x, y). inverted: 0 black ink (NUG_OR), 1 white ink (NUG_CLEAR). */
void nug_icon_draw(int win, int x, int y, const struct nug_icon *ic, int inverted);

/* Draw a classic Mac framed icon button centered inside (x, y, w, h).
 * down: 1 when pressed (inverted); enabled: 0 dims the button with NUG_DIM. */
void nug_icon_btn(int win, int x, int y, int w, int h,
		  const struct nug_icon *ic, int down, int enabled);

#endif
