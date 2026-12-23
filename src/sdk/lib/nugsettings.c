/*
 * nugsettings.c: shared sidebar-organized Settings window API for NugDesk apps.
 */
#include <string.h>
#include "nugapp.h"
#include "nugsettings.h"

#define NUG_ST_KIND_PAGE	(-32000)

void nug_st_init(struct nug_settings *st, int win, int w, int h,
		 const char *const *page_names, int npages)
{
	memset(st, 0, sizeof(*st));
	st->win = win;
	st->w = w > 0 ? w : NUG_ST_W;
	st->h = h > 0 ? h : NUG_ST_H;
	st->side_w = NUG_ST_SIDE_W;
	st->cx = st->side_w + 14;
	st->cw = st->w - st->cx - 12;
	st->btn_y = st->h - 34;
	st->ok_x = st->w - 14 - NUG_ST_BTN_W;
	st->cancel_x = st->ok_x - 12 - NUG_ST_BTN_W;
	st->font_h = nug_font_h(NUG_SYSTEM);
	st->page = 0;
	st->npages = npages > 0 ? npages : 0;
	st->page_names = page_names;
}

int nug_st_row_h(const struct nug_settings *st)
{
	return st->font_h + 2;
}

void nug_st_hit_add(struct nug_settings *st, int x0, int y0, int x1, int y1,
		    int kind, int val)
{
	if (!st || st->nhits >= NUG_ST_MAX_HITS)
		return;
	st->hits[st->nhits].x0 = (short)x0;
	st->hits[st->nhits].y0 = (short)y0;
	st->hits[st->nhits].x1 = (short)x1;
	st->hits[st->nhits].y1 = (short)y1;
	st->hits[st->nhits].kind = (short)kind;
	st->hits[st->nhits].val = (short)val;
	st->nhits++;
}

static void st_txt(int win, int x, int y, const char *s, int col)
{
	int n;

	if (!s || !s[0])
		return;
	n = (int)strlen(s);
	nug_text(win, x, y, NUG_SYSTEM, col, s, n);
}

void nug_st_begin(struct nug_settings *st)
{
	int i;
	const char *name;

	if (!st || st->win < 0)
		return;
	if (st->page < 0 || st->page >= st->npages)
		st->page = 0;
	st->nhits = 0;
	nug_fill(st->win, 0, 0, st->w, st->h, NUG_WHITE);

	/* Left category sidebar */
	for (i = 0; i < st->npages; i++) {
		int y = NUG_ST_ITEM_Y0 + i * NUG_ST_ITEM_H;
		const char *lab = (st->page_names && st->page_names[i]) ? st->page_names[i] : "";

		if (i == st->page) {
			nug_fill(st->win, 4, y, st->side_w - 4, y + NUG_ST_ITEM_H - 2, NUG_BLACK);
			st_txt(st->win, 12, y + 3, lab, NUG_TEXT_WHITE);
		} else {
			st_txt(st->win, 12, y + 3, lab, NUG_TEXT_BLACK);
		}
		nug_st_hit_add(st, 0, y, st->side_w, y + NUG_ST_ITEM_H, NUG_ST_KIND_PAGE, i);
	}
	nug_fill(st->win, st->side_w, 0, st->side_w + 1, st->h, NUG_BLACK);

	/* Page title (bold) + rule */
	name = (st->page_names && st->page < st->npages && st->page_names[st->page])
		? st->page_names[st->page] : "";
	st_txt(st->win, st->cx, 8, name, NUG_TEXT_BLACK);
	st_txt(st->win, st->cx + 1, 8, name, NUG_TEXT_BLACK);
	nug_fill(st->win, st->cx, 24, st->w - 12, 25, NUG_BLACK);
}

static void st_draw_bottom_btn(struct nug_settings *st, int which)
{
	int x = which ? st->ok_x : st->cancel_x;
	int y = st->btn_y;
	const char *lab = which ? "OK" : "Cancel";

	nug_btn(st->win, x, y, NUG_ST_BTN_W, NUG_ST_BTN_H, lab, which, 0, 1);
}

void nug_st_end(struct nug_settings *st)
{
	if (!st || st->win < 0)
		return;
	st_draw_bottom_btn(st, 0);
	st_draw_bottom_btn(st, 1);
	nug_show();
}

void nug_st_heading(struct nug_settings *st, int lx, int ly, const char *label)
{
	if (!st || st->win < 0)
		return;
	st_txt(st->win, st->cx + lx, ly, label, NUG_TEXT_BLACK);
}

void nug_st_rule(struct nug_settings *st, int lx, int ly, int w)
{
	if (!st || st->win < 0)
		return;
	if (w <= 0)
		w = st->cw - lx;
	nug_fill(st->win, st->cx + lx, ly, st->cx + lx + w, ly + 1, NUG_BLACK);
}

void nug_st_text(struct nug_settings *st, int lx, int ly, const char *text)
{
	if (!st || st->win < 0)
		return;
	st_txt(st->win, st->cx + lx, ly, text, NUG_TEXT_BLACK);
}

void nug_st_checkbox(struct nug_settings *st, int lx, int ly, int on,
		     const char *label, int kind, int val)
{
	int x, tw;

	if (!st || st->win < 0)
		return;
	x = st->cx + lx;
	tw = label ? nug_text_w(NUG_SYSTEM, label, (int)strlen(label)) : 0;
	nug_checkbox(st->win, x, ly + 1, on);
	st_txt(st->win, x + 20, ly + 1, label, NUG_TEXT_BLACK);
	nug_st_hit_add(st, x - 4, ly, x + 20 + tw + 4, ly + nug_st_row_h(st), kind, val);
}

void nug_st_radio(struct nug_settings *st, int lx, int ly, int on,
		  const char *label, int kind, int val)
{
	int x, tw;

	if (!st || st->win < 0)
		return;
	x = st->cx + lx;
	tw = label ? nug_text_w(NUG_SYSTEM, label, (int)strlen(label)) : 0;
	nug_radio(st->win, x, ly + 1, on);
	st_txt(st->win, x + 20, ly + 1, label, NUG_TEXT_BLACK);
	nug_st_hit_add(st, x - 4, ly, x + 20 + tw + 4, ly + nug_st_row_h(st), kind, val);
}

void nug_st_button(struct nug_settings *st, int lx, int ly, int w, int h,
		   const char *label, int kind, int val)
{
	int x;

	if (!st || st->win < 0)
		return;
	if (w <= 0)
		w = NUG_ST_ACT_W;
	if (h <= 0)
		h = NUG_ST_ACT_H;
	x = st->cx + lx;
	nug_btn(st->win, x, ly, w, h, label, 0, 0, 1);
	nug_st_hit_add(st, x, ly, x + w, ly + h, kind, val);
}

int nug_st_click(struct nug_settings *st, int x, int y, int *kind_out, int *val_out)
{
	int i;

	if (kind_out)
		*kind_out = 0;
	if (val_out)
		*val_out = 0;
	if (!st)
		return NUG_ST_NONE;

	/* Cancel / OK buttons */
	if (y >= st->btn_y && y < st->btn_y + NUG_ST_BTN_H) {
		if (x >= st->cancel_x && x < st->cancel_x + NUG_ST_BTN_W)
			return NUG_ST_CANCEL;
		if (x >= st->ok_x && x < st->ok_x + NUG_ST_BTN_W)
			return NUG_ST_OK;
	}

	/* Recorded hits (sidebar categories + page controls) */
	for (i = 0; i < st->nhits; i++) {
		struct nug_st_hit *h = &st->hits[i];

		if (x < h->x0 || x >= h->x1 || y < h->y0 || y >= h->y1)
			continue;
		if (h->kind == NUG_ST_KIND_PAGE) {
			if (st->page != h->val) {
				st->page = h->val;
				return NUG_ST_PAGE;
			}
			return NUG_ST_NONE;
		}
		if (kind_out)
			*kind_out = h->kind;
		if (val_out)
			*val_out = h->val;
		return NUG_ST_HIT;
	}
	return NUG_ST_NONE;
}

int nug_st_key(struct nug_settings *st, const char *key, int n)
{
	(void)st;
	if (!key || n != 1)
		return NUG_ST_NONE;
	if (key[0] == 0x1b)
		return NUG_ST_CANCEL;
	if (key[0] == '\r' || key[0] == '\n')
		return NUG_ST_OK;
	return NUG_ST_NONE;
}
