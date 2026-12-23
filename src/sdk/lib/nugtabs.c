/*
 * nugtabs.c: shared classic-Mac tab bar widget for NugDesk apps.
 */
#include <string.h>
#include "nugapp.h"
#include "nugtabs.h"

void nug_tabs_init(struct nug_tabbar *tb, int y, int start_x)
{
	memset(tb, 0, sizeof(*tb));
	tb->y = y;
	tb->h = NUG_TAB_H_DEF;
	tb->start_x = start_x >= 0 ? start_x : 4;
	tb->min_w = NUG_TAB_MIN_W_DEF;
	tb->max_w = NUG_TAB_MAX_W_DEF;
	tb->close_w = NUG_TAB_CLOSE_W_DEF;
	tb->plus_w = NUG_TAB_PLUS_W_DEF;
	tb->allow_close = 1;
	tb->allow_plus = 1;
}

int nug_tabs_width(const struct nug_tabbar *tb, int win_w, int count)
{
	int avail, w;

	if (!tb)
		return NUG_TAB_MIN_W_DEF;
	avail = win_w - tb->start_x - tb->plus_w - 8;
	w = avail / (count > 0 ? count : 1);
	if (w > tb->max_w)
		w = tb->max_w;
	if (w < tb->min_w)
		w = tb->min_w;
	return w;
}

void nug_tabs_draw(int win, const struct nug_tabbar *tb, int win_w, int count,
		   int active0, int active1, nug_tab_label_fn label_fn, void *ctx)
{
	int i, tw, x, y0, y, h, bot, plus_x;

	if (win < 0 || !tb || count <= 0)
		return;
	y0 = tb->y;
	bot = y0 + tb->h;
	y = y0 + 2;
	h = tb->h - 4;
	tw = nug_tabs_width(tb, win_w, count);

	nug_fill(win, 0, y0, win_w, bot, NUG_WHITE);
	nug_fill(win, 0, bot - 1, win_w, bot, NUG_BLACK);

	for (i = 0; i < count; i++) {
		int active = (i == active0 || i == active1);
		const char *lab = label_fn ? label_fn(i, ctx) : "";
		int n, max_px, cx;

		if (!lab)
			lab = "";
		x = tb->start_x + i * tw;
		if (x >= win_w - tb->plus_w - 4)
			break;
		if (active)
			nug_fill(win, x, y, x + tw - 2, bot, NUG_WHITE);
		else
			nug_fill(win, x, y, x + tw - 2, y + h, NUG_GRAY);
		nug_frame(win, x, y, x + tw - 2, bot);

		max_px = tw - (tb->allow_close ? (8 + tb->close_w) : 8);
		if (max_px < 6)
			max_px = 6;
		n = nug_text_fit(NUG_SYSTEM, lab, (int)strlen(lab), max_px);
		if (n < 1 && lab[0])
			n = 1;
		if (n > 0)
			nug_text(win, x + 4, y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, lab, n);
		if (tb->allow_close) {
			cx = x + tw - 2 - tb->close_w + 3;
			nug_text(win, cx, y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, "x", 1);
		}
	}

	plus_x = tb->start_x + count * tw;
	if (plus_x + tb->plus_w - 2 <= win_w) {
		nug_fill(win, plus_x, y, plus_x + tb->plus_w - 2, bot,
			 tb->allow_plus ? NUG_WHITE : NUG_GRAY);
		nug_frame(win, plus_x, y, plus_x + tb->plus_w - 2, bot);
		nug_text(win, plus_x + 4, y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, "+", 1);
	}
}

int nug_tabs_hit(const struct nug_tabbar *tb, int win_w, int count,
		 int x, int y, int *tab_out)
{
	int tw, i, x0, plus_x;

	if (tab_out)
		*tab_out = -1;
	if (!tb || count <= 0 || y < tb->y || y >= tb->y + tb->h)
		return NUG_TAB_NONE;
	tw = nug_tabs_width(tb, win_w, count);
	for (i = 0; i < count; i++) {
		x0 = tb->start_x + i * tw;
		if (x0 >= win_w - tb->plus_w - 4)
			break;
		if (x < x0 || x >= x0 + tw - 2)
			continue;
		if (tab_out)
			*tab_out = i;
		if (tb->allow_close && x >= x0 + tw - 2 - tb->close_w)
			return NUG_TAB_CLOSE;
		return NUG_TAB_SELECT;
	}
	plus_x = tb->start_x + count * tw;
	if (tb->allow_plus && x >= plus_x && x < plus_x + tb->plus_w)
		return NUG_TAB_PLUS;
	return NUG_TAB_NONE;
}
