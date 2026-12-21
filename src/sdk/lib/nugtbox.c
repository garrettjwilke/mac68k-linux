/*
 * nugtbox.c: a text box drawn in the system font -- the desktop's (its
 * dialogs', a name being typed) and NugEdit's as an app (nugedit-shim.h):
 * its text from a struct nf (nugfield.h), scrolled to its caret, the
 * selection inverted; a click's place in it; the keys into it. On the
 * includer's text_n, text_w, fill, font_h, now_ms and shift_state.
 */

/* f's text at x, y (w across): scrolled so the caret's in sight, the
 * selection inverted or the caret a line (focus 0: neither, from its start) */
static void tbox_draw(struct nf *f, int x, int y, int w, int focus)
{
	int x0, x1, n, top = 0, sel = nf_sel(f, &x0, &x1);

	if (focus) {
		if (f->c < f->top)
			f->top = f->c;
		while (f->top < f->c && text_w(f->s + f->top, f->c - f->top) > w - 2)
			f->top++;
		while (f->top > 0 && text_w(f->s + f->top - 1, f->len - f->top + 1) <= w - 2)
			f->top--;
		top = f->top;
	}
	for (n = 0; top + n < f->len && text_w(f->s + top, n + 1) <= w; n++)
		;
	text_n(x, y, f->s + top, n, BLACK);
	if (!focus)
		return;
	if (sel) {
		x0 = x0 < top ? top : x0;
		x1 = x1 > top + n ? top + n : x1;
		if (x0 < x1)
			fill(x + text_w(f->s + top, x0 - top), y, x + text_w(f->s + top, x1 - top), y + font_h,
			     INVERT);
	} else {
		int cx = x + text_w(f->s + top, f->c - top);

		fill(cx, y, cx + 1, y + font_h, BLACK);
	}
}

/* the text's index at dx across a box drawn by tbox_draw (focused) */
static int tbox_index(const struct nf *f, int dx)
{
	int i, a = 0, b;

	for (i = f->top; i < f->len; i++, a = b) {
		b = text_w(f->s + f->top, i + 1 - f->top);
		if (dx < (a + b) / 2)
			return i;
	}
	return f->len;
}

/* a press at x, y: its clicks (2 a double click, 3 a triple) */
static int tbox_clicks(int x, int y)
{
	static long long t;
	static int lx, ly, n;
	long long now = now_ms();

	n = now - t < 500 && abs(x - lx) < 5 && abs(y - ly) < 5 && n < 3 ? n + 1 : 1;
	t = now, lx = x, ly = y;
	return n;
}

/* a press in a box (its text's left x0): the caret there, a word, all of it --
 * or a Shift-click's selection on; a drag after (tbox_drag) */
static int shift_state(void);	/* (Shift: 1) */
static void tbox_down(struct nf *f, int x0, int mx, int my)
{
	int i = tbox_index(f, mx - x0), n = tbox_clicks(mx, my);

	if (shift_state() & 1)
		nf_shift(f, i);
	else
		nf_down(f, i, n);
}

/* typed into f: each key (nf_key's: typing, Delete, the arrows, Command-A
 * C V X) -- but bad, a character not taken; what changed */
static int tbox_keys(struct nf *f, const char *s, int n, const char *bad)
{
	int i, used, r = 0;

	for (i = 0; i < n; i += used ? used : 1) {
		if ((u8)s[i] >= ' ' && bad && strchr(bad, s[i]))
			used = 1;
		else
			r |= nf_key(f, s + i, n - i, &used);
	}
	return r;
}
