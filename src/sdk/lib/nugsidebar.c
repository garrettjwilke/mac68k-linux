/*
 * nugsidebar.c: shared collapsible, resizable sidebar widget for NugDesk apps.
 */
#include <string.h>
#include "nugapp.h"
#include "nugsidebar.h"

enum {
	SBH_NONE = 0,
	SBH_UP,
	SBH_DN,
	SBH_PUP,
	SBH_PDN,
	SBH_THUMB,
};

void nug_sb_init(struct nug_sidebar *sb, int width, int min_w, int max_w, int row_h)
{
	memset(sb, 0, sizeof(*sb));
	sb->open = 0;
	sb->side = NUG_SB_LEFT;
	sb->width = width;
	sb->min_w = min_w > NUG_SB_BAR_W + 24 ? min_w : NUG_SB_BAR_W + 24;
	sb->max_w = max_w >= sb->min_w ? max_w : sb->min_w;
	sb->min_content_w = 120;
	sb->row_h = row_h > 8 ? row_h : 14;
	sb->pad_y = 4;
	sb->active = -1;
	sb->resize_line_x = -1;
}

static int sb_max_w(const struct nug_sidebar *sb, int win_w)
{
	int mw = win_w - sb->min_content_w;

	if (mw > sb->max_w)
		mw = sb->max_w;
	if (mw < sb->min_w)
		mw = sb->min_w;
	return mw;
}

int nug_sb_width(const struct nug_sidebar *sb, int win_w)
{
	int w, mw;

	if (!sb || !sb->open)
		return 0;
	w = sb->width;
	if (w < sb->min_w)
		w = sb->min_w;
	mw = sb_max_w(sb, win_w);
	if (w > mw)
		w = mw;
	if (w >= win_w - 32)
		return 0;
	return w;
}

void nug_sb_layout(const struct nug_sidebar *sb, int win_w, struct nug_sb_rects *r)
{
	int sw = nug_sb_width(sb, win_w);

	if (sw <= 0) {
		r->sb_x0 = r->sb_x1 = 0;
		r->list_x0 = r->list_x1 = 0;
		r->bar_x0 = r->bar_x1 = 0;
		r->content_x0 = 0;
		r->content_x1 = win_w;
		return;
	}
	if (sb->side == NUG_SB_RIGHT) {
		r->content_x0 = 0;
		r->content_x1 = win_w - sw;
		r->sb_x0 = r->content_x1;
		r->sb_x1 = win_w;
		r->bar_x0 = r->sb_x0;
		r->bar_x1 = r->sb_x0 + NUG_SB_BAR_W;
		r->list_x0 = r->bar_x1;
		r->list_x1 = r->sb_x1;
	} else {
		r->sb_x0 = 0;
		r->sb_x1 = sw;
		r->bar_x0 = sw - NUG_SB_BAR_W;
		r->bar_x1 = sw;
		r->list_x0 = 0;
		r->list_x1 = r->bar_x0;
		r->content_x0 = sw;
		r->content_x1 = win_w;
	}
}

int nug_sb_rows(const struct nug_sidebar *sb, int y0, int y1)
{
	int h = (y1 - y0) - 2 * sb->pad_y;

	if (h < sb->row_h)
		return 1;
	return h / sb->row_h;
}

void nug_sb_clamp_top(struct nug_sidebar *sb, int y0, int y1)
{
	int rows = nug_sb_rows(sb, y0, y1);
	int max_top = sb->count > rows ? sb->count - rows : 0;

	if (sb->top < 0)
		sb->top = 0;
	if (sb->top > max_top)
		sb->top = max_top;
}

static int sb_thumb_y(int y0, int y1, int total, int rows, int top)
{
	int max_top = total > rows ? total - rows : 0;
	int track = (y1 - y0) - 2 * NUG_SB_BAR_W;

	if (max_top < 1 || track < NUG_SB_BAR_W)
		return -1;
	return y0 + NUG_SB_BAR_W + (int)((long)(track - NUG_SB_BAR_W) * top / max_top);
}

static int sb_bar_hit(int y, int y0, int y1, int total, int rows, int top)
{
	int ty;

	if (y < y0 + NUG_SB_BAR_W)
		return SBH_UP;
	if (y >= y1 - NUG_SB_BAR_W)
		return SBH_DN;
	ty = sb_thumb_y(y0, y1, total, rows, top);
	if (ty < 0)
		return SBH_NONE;
	if (y < ty)
		return SBH_PUP;
	if (y >= ty + NUG_SB_BAR_W)
		return SBH_PDN;
	return SBH_THUMB;
}

static void sb_draw_bar(int win, int x0, int y0, int y1, int total, int rows, int top)
{
	int x1 = x0 + NUG_SB_BAR_W;
	int max_top = total > rows ? total - rows : 0;
	int track = (y1 - y0) - 2 * NUG_SB_BAR_W;
	int i, ty;

	nug_fill(win, x0, y0, x1, y1, NUG_WHITE);
	nug_fill(win, x0, y0, x0 + 1, y1, NUG_BLACK);
	nug_fill(win, x1 - 1, y0, x1, y1, NUG_BLACK);
	nug_fill(win, x0, y0 + NUG_SB_BAR_W - 1, x1, y0 + NUG_SB_BAR_W, NUG_BLACK);
	nug_fill(win, x0, y1 - NUG_SB_BAR_W, x1, y1 - NUG_SB_BAR_W + 1, NUG_BLACK);
	for (i = 0; i < 5; i++) {
		nug_fill(win, x0 + 8 - i, y0 + 4 + i, x0 + 9 + i, y0 + 5 + i, NUG_BLACK);
		nug_fill(win, x0 + 8 - i, y1 - 5 - i, x0 + 9 + i, y1 - 4 - i, NUG_BLACK);
	}
	if (max_top < 1 || track < NUG_SB_BAR_W) {
		nug_fill(win, x0 + 1, y0 + NUG_SB_BAR_W, x1 - 1, y1 - NUG_SB_BAR_W, NUG_WHITE);
		return;
	}
	nug_fill(win, x0 + 1, y0 + NUG_SB_BAR_W, x1 - 1, y1 - NUG_SB_BAR_W, NUG_GRAY);
	ty = sb_thumb_y(y0, y1, total, rows, top);
	nug_fill(win, x0 + 1, ty, x1 - 1, ty + NUG_SB_BAR_W, NUG_WHITE);
	nug_frame(win, x0, ty, x1, ty + NUG_SB_BAR_W);
}

static void sb_draw_resize_line(int win, int x, int y0, int y1)
{
	static const unsigned short dither[16] = {
		0x8000, 0x4000, 0x8000, 0x4000,
		0x8000, 0x4000, 0x8000, 0x4000,
		0x8000, 0x4000, 0x8000, 0x4000,
		0x8000, 0x4000, 0x8000, 0x4000,
	};
	int y = y0;

	if (win < 0 || x < 0)
		return;
	while (y < y1) {
		int h = y1 - y;

		if (h > 16)
			h = 16;
		nug_bits(win, x, y, 2, h, dither, NUG_XOR);
		y += h;
	}
}

void nug_sb_draw_toggle(int win, const struct nug_sidebar *sb, int x, int y, int w, int h)
{
	char glyph;
	int gx, gy;

	if (sb->side == NUG_SB_RIGHT)
		glyph = sb->open ? '>' : '<';
	else
		glyph = sb->open ? '<' : '>';
	nug_fill(win, x, y, x + w, y + h, NUG_WHITE);
	nug_frame(win, x, y, x + w, y + h);
	gx = x + (w - nug_text_w(NUG_SYSTEM, &glyph, 1)) / 2;
	gy = y + (h - nug_font_h(NUG_SYSTEM)) / 2;
	nug_text(win, gx, gy, NUG_SYSTEM, NUG_TEXT_BLACK, &glyph, 1);
}

void nug_sb_draw_grip(int win, const struct nug_sidebar *sb, int win_w, int y0, int y1)
{
	struct nug_sb_rects r;
	int my, i;

	if (win < 0 || !sb->open)
		return;
	nug_sb_layout(sb, win_w, &r);
	if (r.bar_x1 <= r.bar_x0)
		return;
	my = y0 + (y1 - y0) / 2;
	nug_fill(win, r.bar_x0, y0, r.bar_x1, y1, NUG_WHITE);
	nug_fill(win, r.bar_x0, y0, r.bar_x0 + 1, y1, NUG_BLACK);
	nug_fill(win, r.bar_x1 - 1, y0, r.bar_x1, y1, NUG_BLACK);
	nug_fill(win, r.bar_x0 + 4, my, r.bar_x1 - 4, my + 1, NUG_BLACK);
	for (i = 0; i < 3; i++) {
		nug_fill(win, r.bar_x0 + 3 + i, my - i,
			 r.bar_x0 + 4 + i, my + i + 1, NUG_BLACK);
		nug_fill(win, r.bar_x1 - 4 - i, my - i,
			 r.bar_x1 - 3 - i, my + i + 1, NUG_BLACK);
	}
}

void nug_sb_draw(int win, struct nug_sidebar *sb, int win_w, int y0, int y1,
		 nug_sb_label_fn label_fn, void *ctx)
{
	struct nug_sb_rects r;
	int bg, tc, tc_inv, rows, row, y, max_w;

	if (win < 0 || !sb->open)
		return;
	nug_sb_layout(sb, win_w, &r);
	if (r.list_x1 <= r.list_x0)
		return;

	bg = sb->dark ? NUG_BLACK : NUG_WHITE;
	tc = sb->dark ? NUG_TEXT_WHITE : NUG_TEXT_BLACK;
	tc_inv = sb->dark ? NUG_TEXT_BLACK : NUG_TEXT_WHITE;

	nug_sb_clamp_top(sb, y0, y1);
	rows = nug_sb_rows(sb, y0, y1);
	max_w = (r.list_x1 - r.list_x0) - 8;
	if (max_w < 12)
		max_w = 12;

	nug_fill(win, r.list_x0, y0, r.list_x1, y1, bg);
	if (sb->count == 0) {
		const char *msg = sb->empty_msg ? sb->empty_msg : "(empty)";
		int mn = nug_text_fit(NUG_SYSTEM, msg, (int)strlen(msg), max_w);

		if (mn < 1 && msg[0])
			mn = 1;
		nug_text(win, r.list_x0 + 4, y0 + sb->pad_y + 2, NUG_SYSTEM, tc, msg, mn);
	} else {
		for (row = 0; row < rows && sb->top + row < sb->count; row++) {
			int idx = sb->top + row;
			const char *s = label_fn ? label_fn(idx, ctx) : "";
			int n;

			if (!s)
				s = "";
			n = nug_text_fit(NUG_SYSTEM, s, (int)strlen(s), max_w);
			if (n < 1 && s[0])
				n = 1;
			y = y0 + sb->pad_y + row * sb->row_h;
			if (idx == sb->active) {
				nug_fill(win, r.list_x0 + 2, y,
					 r.list_x1 - 2, y + sb->row_h - 1,
					 sb->dark ? NUG_WHITE : NUG_BLACK);
				nug_text(win, r.list_x0 + 4, y + 1,
					 NUG_SYSTEM, tc_inv, s, n);
			} else {
				nug_text(win, r.list_x0 + 4, y + 1,
					 NUG_SYSTEM, tc, s, n);
			}
		}
	}
	sb_draw_bar(win, r.bar_x0, y0, y1, sb->count > 0 ? sb->count : 1, rows, sb->top);
}

int nug_sb_hit_item(const struct nug_sidebar *sb, int win_w, int y0, int y1, int x, int y)
{
	struct nug_sb_rects r;
	int idx;

	if (!sb->open || sb->count <= 0)
		return -1;
	nug_sb_layout(sb, win_w, &r);
	if (x < r.list_x0 || x >= r.list_x1 || y < y0 + sb->pad_y || y >= y1)
		return -1;
	idx = sb->top + (y - y0 - sb->pad_y) / sb->row_h;
	if (idx < 0 || idx >= sb->count)
		return -1;
	return idx;
}

int nug_sb_down(struct nug_sidebar *sb, int win, int win_w, int y0, int y1,
		int bot_y0, int bot_y1, int x, int y, int *item_out)
{
	struct nug_sb_rects r;

	if (item_out)
		*item_out = -1;
	if (!sb->open)
		return NUG_SB_NONE;
	nug_sb_layout(sb, win_w, &r);

	/* Bottom strip '<->' resize grip */
	if (y >= bot_y0 && y < bot_y1 && x >= r.bar_x0 && x < r.bar_x1) {
		sb->resize_drag = 1;
		sb->resize_w = nug_sb_width(sb, win_w);
		sb->resize_grab = x - (sb->side == NUG_SB_RIGHT ? r.sb_x0 : r.sb_x1);
		sb->resize_line_x = (sb->side == NUG_SB_RIGHT) ?
			(win_w - sb->resize_w) : sb->resize_w;
		sb_draw_resize_line(win, sb->resize_line_x, y0, bot_y1);
		nug_show();
		return NUG_SB_HANDLED;
	}

	if (y < y0 || y >= y1 || x < r.sb_x0 || x >= r.sb_x1)
		return NUG_SB_NONE;

	/* Inner scrollbar */
	if (x >= r.bar_x0 && x < r.bar_x1) {
		int rows = nug_sb_rows(sb, y0, y1);
		int max_top = sb->count > rows ? sb->count - rows : 0;
		int hit = sb_bar_hit(y, y0, y1, sb->count > 0 ? sb->count : 1, rows, sb->top);

		if (hit == SBH_UP && sb->top > 0) {
			sb->top--;
			return NUG_SB_SCROLL;
		}
		if (hit == SBH_DN && sb->top < max_top) {
			sb->top++;
			return NUG_SB_SCROLL;
		}
		if (hit == SBH_PUP) {
			sb->top -= rows > 1 ? rows - 1 : 1;
			nug_sb_clamp_top(sb, y0, y1);
			return NUG_SB_SCROLL;
		}
		if (hit == SBH_PDN) {
			sb->top += rows > 1 ? rows - 1 : 1;
			nug_sb_clamp_top(sb, y0, y1);
			return NUG_SB_SCROLL;
		}
		if (hit == SBH_THUMB) {
			int ty = sb_thumb_y(y0, y1, sb->count > 0 ? sb->count : 1, rows, sb->top);

			sb->sb_drag = 1;
			sb->sb_grab = (ty >= 0) ? (y - ty) : (NUG_SB_BAR_W / 2);
		}
		return NUG_SB_HANDLED;
	}

	/* Item list click */
	{
		int idx = nug_sb_hit_item(sb, win_w, y0, y1, x, y);

		if (idx >= 0) {
			if (item_out)
				*item_out = idx;
			return NUG_SB_SELECT;
		}
	}
	return NUG_SB_HANDLED;
}

int nug_sb_drag(struct nug_sidebar *sb, int win, int win_w, int y0, int y1, int x, int y)
{
	if (sb->resize_drag) {
		int nw, mw, nx;

		if (sb->side == NUG_SB_RIGHT)
			nw = win_w - (x - sb->resize_grab);
		else
			nw = x - sb->resize_grab;
		mw = sb_max_w(sb, win_w);
		if (nw < sb->min_w)
			nw = sb->min_w;
		if (nw > mw)
			nw = mw;
		nx = (sb->side == NUG_SB_RIGHT) ? (win_w - nw) : nw;
		if (nx != sb->resize_line_x) {
			sb_draw_resize_line(win, sb->resize_line_x, y0, y1);
			sb->resize_line_x = nx;
			sb->resize_w = nw;
			sb_draw_resize_line(win, sb->resize_line_x, y0, y1);
			nug_show();
		}
		return NUG_SB_HANDLED;
	}
	if (sb->sb_drag) {
		int rows = nug_sb_rows(sb, y0, y1);
		int max_top = sb->count > rows ? sb->count - rows : 0;
		int track = (y1 - y0) - 3 * NUG_SB_BAR_W;
		int nt;

		if (max_top < 1 || track < 1)
			return NUG_SB_HANDLED;
		nt = (int)((long)(y - sb->sb_grab - (y0 + NUG_SB_BAR_W)) * max_top / track);
		if (nt < 0)
			nt = 0;
		if (nt > max_top)
			nt = max_top;
		if (nt != sb->top) {
			sb->top = nt;
			return NUG_SB_SCROLL;
		}
		return NUG_SB_HANDLED;
	}
	return NUG_SB_NONE;
}

int nug_sb_up(struct nug_sidebar *sb, int win, int win_w, int y0, int y1)
{
	int res = NUG_SB_NONE;

	(void)win_w;
	if (sb->resize_drag) {
		if (sb->resize_line_x >= 0)
			sb_draw_resize_line(win, sb->resize_line_x, y0, y1);
		sb->resize_drag = 0;
		sb->resize_line_x = -1;
		if (sb->resize_w != sb->width) {
			sb->width = sb->resize_w;
			res = NUG_SB_RESIZED;
		} else {
			nug_show();
			res = NUG_SB_HANDLED;
		}
	}
	if (sb->sb_drag) {
		sb->sb_drag = 0;
		if (res == NUG_SB_NONE)
			res = NUG_SB_HANDLED;
	}
	return res;
}
