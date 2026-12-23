/*
 * nugicon.c: shared 1-bit PNG icon drawing helpers for NugDesk apps.
 */
#include "nugapp.h"
#include "nugicon.h"

void nug_icon_draw(int win, int x, int y, const struct nug_icon *ic, int inverted)
{
	if (!ic || !ic->bits || ic->w <= 0 || ic->h <= 0)
		return;
	nug_bits(win, x, y, ic->w, ic->h, ic->bits, inverted ? NUG_CLEAR : NUG_OR);
}

void nug_icon_btn(int win, int x, int y, int w, int h,
		  const struct nug_icon *ic, int down, int enabled)
{
	int inv = (down && enabled);

	nug_fill(win, x, y, x + w, y + h, inv ? NUG_BLACK : NUG_WHITE);
	nug_frame(win, x, y, x + w, y + h);
	if (ic && ic->bits && ic->w > 0 && ic->h > 0) {
		int ix = x + (w - ic->w) / 2;
		int iy = y + (h - ic->h) / 2;

		nug_icon_draw(win, ix, iy, ic, inv);
	}
	if (!enabled && w > 4 && h > 4)
		nug_fill(win, x + 2, y + 2, x + w - 2, y + h - 2, NUG_DIM);
}
