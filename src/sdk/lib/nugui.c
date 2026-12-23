/*
 * nugui.c: shared classic Macintosh UI widgets for NugDesk SDK apps.
 */
#include <string.h>
#include "nugapp.h"
#include "nugui.h"

void nug_rrect(int win, int x, int y, int w, int h)
{
	if (win < 0 || w < 4 || h < 4)
		return;
	nug_fill(win, x + 2, y, x + w - 2, y + 1, NUG_BLACK);
	nug_fill(win, x + 2, y + h - 1, x + w - 2, y + h, NUG_BLACK);
	nug_fill(win, x, y + 2, x + 1, y + h - 2, NUG_BLACK);
	nug_fill(win, x + w - 1, y + 2, x + w, y + h - 2, NUG_BLACK);
	nug_fill(win, x + 1, y + 1, x + 2, y + 2, NUG_BLACK);
	nug_fill(win, x + w - 2, y + 1, x + w - 1, y + 2, NUG_BLACK);
	nug_fill(win, x + 1, y + h - 2, x + 2, y + h - 1, NUG_BLACK);
	nug_fill(win, x + w - 2, y + h - 2, x + w - 1, y + h - 1, NUG_BLACK);
}

void nug_btn(int win, int x, int y, int w, int h,
	     const char *label, int def, int down, int enabled)
{
	int fh, n, tw, max_px;

	if (win < 0 || w < 6 || h < 6)
		return;
	fh = nug_font_h(NUG_SYSTEM);
	nug_fill(win, x + 1, y + 1, x + w - 1, y + h - 1,
		 (down && enabled) ? NUG_BLACK : NUG_WHITE);
	nug_rrect(win, x, y, w, h);
	if (def) {
		nug_rrect(win, x - 3, y - 3, w + 6, h + 6);
		nug_rrect(win, x - 4, y - 4, w + 8, h + 8);
	}
	if (label && label[0]) {
		max_px = w - 8;
		if (max_px < 4)
			max_px = 4;
		n = nug_text_fit(NUG_SYSTEM, label, (int)strlen(label), max_px);
		if (n < 1)
			n = 1;
		tw = nug_text_w(NUG_SYSTEM, label, n);
		nug_text(win, x + (w - tw) / 2, y + (h - fh) / 2, NUG_SYSTEM,
			 (down && enabled) ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, label, n);
	}
	if (!enabled)
		nug_fill(win, x + 1, y + 1, x + w - 1, y + h - 1, NUG_DIM);
}

void nug_checkbox(int win, int x, int y, int checked)
{
	int k;

	if (win < 0)
		return;
	nug_fill(win, x, y, x + 12, y + 12, NUG_WHITE);
	nug_frame(win, x, y, x + 12, y + 12);
	if (checked) {
		for (k = 0; k < 9; k++) {
			nug_fill(win, x + 1 + k, y + 1 + k, x + 2 + k, y + 2 + k, NUG_BLACK);
			nug_fill(win, x + 9 - k, y + 1 + k, x + 10 - k, y + 2 + k, NUG_BLACK);
		}
	}
}

void nug_radio(int win, int x, int y, int checked)
{
	if (win < 0)
		return;
	nug_fill(win, x, y, x + 12, y + 12, NUG_WHITE);
	/* Classic Mac 12x12 chamfered circle outline */
	nug_fill(win, x + 3, y, x + 9, y + 1, NUG_BLACK);
	nug_fill(win, x + 3, y + 11, x + 9, y + 12, NUG_BLACK);
	nug_fill(win, x, y + 3, x + 1, y + 9, NUG_BLACK);
	nug_fill(win, x + 11, y + 3, x + 12, y + 9, NUG_BLACK);
	nug_fill(win, x + 2, y + 1, x + 3, y + 2, NUG_BLACK);
	nug_fill(win, x + 9, y + 1, x + 10, y + 2, NUG_BLACK);
	nug_fill(win, x + 1, y + 2, x + 2, y + 3, NUG_BLACK);
	nug_fill(win, x + 10, y + 2, x + 11, y + 3, NUG_BLACK);
	nug_fill(win, x + 1, y + 9, x + 2, y + 10, NUG_BLACK);
	nug_fill(win, x + 10, y + 9, x + 11, y + 10, NUG_BLACK);
	nug_fill(win, x + 2, y + 10, x + 3, y + 11, NUG_BLACK);
	nug_fill(win, x + 9, y + 10, x + 10, y + 11, NUG_BLACK);
	if (checked) {
		nug_fill(win, x + 4, y + 3, x + 8, y + 9, NUG_BLACK);
		nug_fill(win, x + 3, y + 4, x + 9, y + 8, NUG_BLACK);
	}
}

void nug_popup(int win, int x, int y, int w, int h, const char *label)
{
	int fh, max_px, n, k, tx, ty;

	if (win < 0 || w < 18 || h < 10)
		return;
	fh = nug_font_h(NUG_SYSTEM);
	nug_fill(win, x, y, x + w, y + h, NUG_WHITE);
	nug_frame(win, x, y, x + w, y + h);
	/* Classic Mac drop shadow */
	nug_fill(win, x + 2, y + h, x + w + 1, y + h + 1, NUG_BLACK);
	nug_fill(win, x + w, y + 2, x + w + 1, y + h + 1, NUG_BLACK);
	if (label && label[0]) {
		max_px = w - 20;
		if (max_px < 4)
			max_px = 4;
		n = nug_text_fit(NUG_SYSTEM, label, (int)strlen(label), max_px);
		if (n > 0)
			nug_text(win, x + 5, y + (h - fh) / 2, NUG_SYSTEM, NUG_TEXT_BLACK, label, n);
	}
	/* Downward dropdown triangle */
	tx = x + w - 9;
	ty = y + (h - 5) / 2;
	for (k = 0; k < 5; k++)
		nug_fill(win, tx - (4 - k), ty + k, tx + (5 - k), ty + k + 1, NUG_BLACK);
}

static int tbox_str_w(const char *s, int n, char mask_char)
{
	if (n <= 0)
		return 0;
	if (mask_char)
		return n * nug_text_w(NUG_SYSTEM, &mask_char, 1);
	return nug_text_w(NUG_SYSTEM, s, n);
}

void nug_tbox_draw(int win, struct nf *f, int x, int y, int w, int h,
		   int focus, char mask_char)
{
	int fh, tx, ty, inner_w, x0, x1, sel, top, n;
	char mbuf[200];
	const char *src;

	if (win < 0 || !f || w < 8 || h < 8)
		return;
	fh = nug_font_h(NUG_SYSTEM);
	tx = x + 4;
	ty = y + (h - fh) / 2;
	inner_w = w - 8;
	if (inner_w < 4)
		inner_w = 4;

	nug_fill(win, x, y, x + w, y + h, NUG_WHITE);
	nug_frame(win, x, y, x + w, y + h);

	sel = nf_sel(f, &x0, &x1);
	top = f->top;
	if (focus) {
		if (f->c < top)
			top = f->c;
		while (top < f->c && tbox_str_w(f->s + top, f->c - top, mask_char) > inner_w - 2)
			top++;
		while (top > 0 && tbox_str_w(f->s + top - 1, f->len - top + 1, mask_char) <= inner_w - 2)
			top--;
		f->top = top;
	} else {
		top = 0;
		f->top = 0;
	}

	if (mask_char) {
		int rem = f->len - top;
		int mw = nug_text_w(NUG_SYSTEM, &mask_char, 1);

		if (mw < 1)
			mw = 6;
		n = inner_w / mw;
		if (n > rem)
			n = rem;
		if (n > (int)sizeof(mbuf))
			n = (int)sizeof(mbuf);
		if (n > 0)
			memset(mbuf, mask_char, (size_t)n);
		src = mbuf;
	} else {
		n = nug_text_fit(NUG_SYSTEM, f->s + top, f->len - top, inner_w);
		src = f->s + top;
	}

	if (n > 0)
		nug_text(win, tx, ty, NUG_SYSTEM, NUG_TEXT_BLACK, src, n);

	if (!focus)
		return;
	if (sel) {
		int sx0, sx1;

		if (x0 < top)
			x0 = top;
		if (x1 > top + n)
			x1 = top + n;
		if (x0 < x1) {
			sx0 = tx + tbox_str_w(f->s + top, x0 - top, mask_char);
			sx1 = tx + tbox_str_w(f->s + top, x1 - top, mask_char);
			if (sx1 > x + w - 2)
				sx1 = x + w - 2;
			nug_fill(win, sx0, ty, sx1, ty + fh, NUG_INVERT);
		}
	} else {
		int cx = tx + tbox_str_w(f->s + top, f->c - top, mask_char);

		if (cx > x + w - 3)
			cx = x + w - 3;
		nug_fill(win, cx, ty, cx + 1, ty + fh, NUG_BLACK);
	}
}

int nug_tbox_index(const struct nf *f, int dx, char mask_char)
{
	int i, a = 0, b;

	if (!f || dx <= 0)
		return f ? f->top : 0;
	for (i = f->top; i < f->len; i++, a = b) {
		b = tbox_str_w(f->s + f->top, i + 1 - f->top, mask_char);
		if (dx < (a + b) / 2)
			return i;
	}
	return f->len;
}
