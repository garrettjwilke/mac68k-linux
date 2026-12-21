/*
 * NugEdit as an app of its own: made from nugdesk.c's NugEdit by
 * userland/nugapp/mknugedit.py (see there). Don't edit this: edit
 * nugdesk.c, or the shim (nugedit-shim.h), or nugedit-main.c.
 */
#include "nugedit-shim.h"

/* ---- NugEdit: the text editor ---- */

/*
 * As the Plus desktop's NugEdit (desktop/nugedit.c): one document in each
 * window, File and Edit menus in a strip across its top, the text in the
 * fixed font wrapped at the window's edge, a scroll bar; Undo and Redo
 * back and forth through the last changes, Cut, Copy and Paste through
 * /tmp/.clipboard, Find; Open and Save As list a disk's files: the RAM
 * disk, Mac floppies (hfsd's), and for opening, the Nugget disk.
 *
 * Keys: Command is the Mac's Ctrl (Command-S arrives as ^S); Shift with
 * the arrows selects, Command with them goes to the line's ends or the
 * text's (the console's shift state, asked for at each key: TIOCLINUX 6).
 *
 * The text is a gap buffer. After a change the rows are laid out and only
 * the ones that differ from what's shown are drawn again; a scroll moves
 * the rows that stay.
 */
#define NE_MAXR	27		/* rows and columns at most (the screen's) */
#define NE_MAXC	86
#ifdef APPMENUS
#define NE_STRIP	0	/* (its File and Edit the menu bar's: no strip) */
#else
#define NE_STRIP	1
#endif
#define NE_MB	1		/* (the app: its menus the menu bar's, no strip) */
#if !NE_STRIP
#undef NE_MB
#define NE_MB	1
#endif
#define NE_SBW	16
#define NE_TY	(NE_MB + 2)	/* the first row of text */
#define POOLMAX	16384		/* what Undo may keep of the text it changed */
#define MAXOPS	64
#define CLIP	"/tmp/.clipboard"
#define EDGE	1000		/* a selection on to the right edge */

enum { C_NONE, C_TYPE, C_BACK, C_FWD };	/* how a change was made: runs merge */

typedef struct {
	int pos, len, off;
	u8 ins, start, kind;
} Op;

struct ed {
	char *buf;
	int g0, g1, cap;		/* the gap: buf[g0..g1) */
	unsigned text_gen;
	int cur, anchor;		/* the insertion point, the selection's other end */
	int doc_drive;			/* -1: doc_path a Unix path; else that floppy */
	char doc_path[160];
	Op ops[MAXOPS];
	int nops, curop, saved_at, next_start, last_kind;
	char *pool;
	int poolcap;
	int top, shown_top, cols, rows, tw;
	int starts[NE_MAXR + 1];
	int lay_top, lay_cols, lay_rows;
	unsigned lay_gen;
	/*
	 * What's changed since the last layout (lay_lo: from there on) and the
	 * last refresh (ref_lo..ref_hi, now's positions; ref_delta: the length
	 * it gained), so only the rows near a change are looked at again: a key
	 * was every row laid out, rendered and compared.
	 */
	int lay_lo, ref_lo, ref_hi, ref_delta;
	struct { char valid; short n, c0, c1; int a, b; char t[NE_MAXC + 2]; } shown[NE_MAXR];
	int caret_on, caret_row, caret_col, thumb_drawn, goal, strip_inv;
	long long caret_at;
	char find_s[64];
	int serial;
	void (*then)(struct win *w, int ok);	/* after a Save (or not) asked for */
	int clicks, last_pos;
	long long last_click;
	int sel_drag, a0, a1, sb_held;	/* dragging a selection; the scroll bar */
	long long held_at;
};

static int tolower_(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static void ne_alert(const char *msg, const char *b0, const char *b1, const char *b2, int cancel,
		     void (*k)(int, int), int ctx);

static void alert(const char *msg, const char *b0, const char *b1, const char *b2)
{
	ne_alert(msg, b0, b1, b2, 0, NULL, 0);
}

static struct ed *E;			/* the one being worked on */
static struct win *EW;
static int ne_serial;

#define LEN	(E->cap - (E->g1 - E->g0))
#define SEL0	(E->cur < E->anchor ? E->cur : E->anchor)
#define SEL1	(E->cur < E->anchor ? E->anchor : E->cur)
#define DIRTY	(E->curop != E->saved_at)

static void ne_use(struct win *w)
{
	EW = w;
	E = w->data;
}

/* ---- the text: a gap buffer ---- */

static int at(int i)
{
	return (u8)E->buf[i < E->g0 ? i : i + E->g1 - E->g0];
}

static void gap_to(int p)
{
	if (p < E->g0) {
		memmove(E->buf + E->g1 - (E->g0 - p), E->buf + p, E->g0 - p);
		E->g1 -= E->g0 - p;
		E->g0 = p;
	} else if (p > E->g0) {
		memmove(E->buf + E->g0, E->buf + E->g1, p - E->g0);
		E->g1 += p - E->g0;
		E->g0 = p;
	}
}

static int room(int n)
{
	int nc, tail = E->cap - E->g1;
	char *nb;

	if (E->g1 - E->g0 >= n)
		return 1;
	nc = E->cap + n + 512 + LEN / 8;
	if (!(nb = realloc(E->buf, nc))) {
		nc = E->cap + n;
		if (!(nb = realloc(E->buf, nc)))
			return 0;
	}
	memmove(nb + nc - tail, nb + E->g1, tail);
	E->buf = nb;
	E->g1 = nc - tail;
	E->cap = nc;
	return 1;
}

/* the text changed at p: ins added, del taken away (layout, ne_refresh) */
static void ed_changed(int p, int ins, int del)
{
	if (p < E->lay_lo)
		E->lay_lo = p;
	if (E->ref_hi >= p && E->ref_hi != 0x7fffffff)	/* (the changed part moves with it) */
		E->ref_hi = ins ? E->ref_hi + ins : max(p, E->ref_hi - del);
	if (p < E->ref_lo)
		E->ref_lo = p;
	if (p + ins > E->ref_hi)
		E->ref_hi = p + ins;
	E->ref_delta += ins - del;
}

/* all of it new (a file read, a new document) */
static void ed_all_changed(void)
{
	E->lay_lo = 0;
	E->ref_lo = 0;
	E->ref_hi = 0x7fffffff;
}

static int raw_ins(int p, const char *s, int n)
{
	if (!room(n))
		return 0;
	gap_to(p);
	memcpy(E->buf + E->g0, s, n);
	E->g0 += n;
	E->text_gen++;
	ed_changed(p, n, 0);
	return 1;
}

static void raw_del(int p, int n)
{
	gap_to(p);
	E->g1 += n;
	E->text_gen++;
	ed_changed(p, 0, n);
}

static void copy_out(int p, int n, char *d)
{
	while (n-- > 0)
		*d++ = at(p++);
}

/* ---- Undo ---- */

static int pool_end(void)
{
	return E->nops ? E->ops[E->nops - 1].off + E->ops[E->nops - 1].len : 0;
}

static void forget_all(void)
{
	E->nops = E->curop = 0;
	E->next_start = 1;
}

static void drop_oldest(void)
{
	int k = 1, n, i;

	while (k < E->nops && !E->ops[k].start)
		k++;
	n = k < E->nops ? E->ops[k].off : pool_end();
	memmove(E->pool, E->pool + n, pool_end() - n);
	memmove(E->ops, E->ops + k, (E->nops - k) * sizeof(Op));
	E->nops -= k;
	E->curop -= k;
	E->saved_at = E->saved_at >= k ? E->saved_at - k : -1;
	for (i = 0; i < E->nops; i++)
		E->ops[i].off -= n;
}

static int pool_room(int n)
{
	int want;

	while (E->nops && (pool_end() + n > POOLMAX || E->nops >= MAXOPS))
		drop_oldest();
	want = pool_end() + n;
	if (want > E->poolcap) {
		int nc = E->poolcap ? E->poolcap * 2 : 1024;
		char *np;

		while (nc < want)
			nc *= 2;
		if (nc > POOLMAX)
			nc = POOLMAX;
		if (!(np = realloc(E->pool, nc)))
			return 0;
		E->pool = np;
		E->poolcap = nc;
	}
	return 1;
}

static void note(int ins, int p, const char *s, int n, int kind)
{
	Op *o = E->curop ? &E->ops[E->curop - 1] : NULL;

	if (E->nops > E->curop) {
		E->nops = E->curop;
		if (E->saved_at > E->curop)
			E->saved_at = -1;
	}
	if (n > POOLMAX) {
		forget_all();
		E->saved_at = -1;
		return;
	}
	if (o && !E->next_start && kind != C_NONE && o->kind == kind && E->saved_at != E->curop &&
	    pool_end() + n <= POOLMAX &&
	    ((kind == C_TYPE && p == o->pos + o->len) || (kind == C_BACK && p + n == o->pos) ||
	     (kind == C_FWD && p == o->pos))) {
		if (!pool_room(n) || o != &E->ops[E->curop - 1])
			goto fresh;
		if (kind == C_BACK) {
			memmove(E->pool + o->off + n, E->pool + o->off, o->len);
			copy_out(p, n, E->pool + o->off);
			o->pos = p;
		} else if (s)
			memcpy(E->pool + o->off + o->len, s, n);
		else
			copy_out(p, n, E->pool + o->off + o->len);
		o->len += n;
		return;
	}
fresh:
	if (!pool_room(n)) {
		forget_all();
		E->saved_at = -1;
		return;
	}
	o = &E->ops[E->nops++];
	E->curop = E->nops;
	o->pos = p;
	o->len = n;
	o->off = E->nops > 1 ? E->ops[E->nops - 2].off + E->ops[E->nops - 2].len : 0;
	o->ins = ins;
	o->kind = kind;
	o->start = E->next_start || E->nops == 1;
	E->next_start = 0;
	if (s)
		memcpy(E->pool + o->off, s, n);
	else
		copy_out(p, n, E->pool + o->off);
}

static void no_memory(void)
{
	alert("There isn't enough memory for that.\nClose a window, then try again.", "OK", NULL, NULL);
}

static int doc_ins(int p, const char *s, int n, int kind)
{
	if (!n)
		return 1;
	if (!raw_ins(p, s, n)) {
		no_memory();
		return 0;
	}
	note(1, p, s, n, kind);
	return 1;
}

static void doc_del(int p, int n, int kind)
{
	if (n <= 0)
		return;
	note(0, p, NULL, n, kind);
	raw_del(p, n);
}

static void undo(void)
{
	Op *o;

	if (!E->curop)
		return;
	do {
		o = &E->ops[E->curop - 1];
		if (o->ins) {
			raw_del(o->pos, o->len);
			E->cur = E->anchor = o->pos;
		} else {
			if (!raw_ins(o->pos, E->pool + o->off, o->len)) {
				no_memory();
				break;
			}
			E->anchor = o->pos;
			E->cur = o->pos + o->len;
		}
		E->curop--;
	} while (!o->start && E->curop);
	E->last_kind = C_NONE;
	E->next_start = 1;
}

static void redo(void)
{
	Op *o;

	if (E->curop >= E->nops)
		return;
	do {
		o = &E->ops[E->curop];
		if (o->ins) {
			if (!raw_ins(o->pos, E->pool + o->off, o->len)) {
				no_memory();
				break;
			}
			E->cur = E->anchor = o->pos + o->len;
		} else {
			raw_del(o->pos, o->len);
			E->cur = E->anchor = o->pos;
		}
		E->curop++;
	} while (E->curop < E->nops && !E->ops[E->curop].start);
	E->last_kind = C_NONE;
	E->next_start = 1;
}

/* ---- lines on the screen ---- */

static int next_line(int s)
{
	int i = s, col = 0, sp = -1, n = LEN, c, w;

	while (i < n) {
		c = at(i);
		if (c == '\n')
			return i + 1;
		w = c == '\t' ? 8 - col % 8 : 1;
		if (col + w > E->cols) {
			if (c == ' ' || c == '\t')
				return i + 1;
			if (sp >= 0)
				return sp + 1;
			return i > s ? i : i + 1;
		}
		if (c == ' ' || c == '\t')
			sp = i;
		col += w;
		i++;
	}
	return n;
}

static int after(int s)
{
	int n;

	if (s < 0 || s >= LEN)
		return -1;
	n = next_line(s);
	return n < LEN || at(LEN - 1) == '\n' ? n : -1;
}

static int line_start_of(int p)
{
	int s = p, n, len = LEN;

	while (s > 0 && at(s - 1) != '\n')
		s--;
	for (;;) {
		n = next_line(s);
		if (n > p || n == s)
			return s;
		if (n == p && n == len && at(len - 1) != '\n')
			return s;
		s = n;
	}
}

static int prev_line(int s)
{
	int p = s - 1, t, n;

	while (p > 0 && at(p - 1) != '\n')
		p--;
	for (t = p; (n = next_line(t)) < s && n > t; t = n)
		;
	return t;
}

static int row_limit(int a)
{
	int b = after(a);

	return b >= 0 ? b - 1 : LEN;
}

static int col_of(int a, int p)
{
	int col = 0;

	for (; a < p; a++)
		col += at(a) == '\t' ? 8 - col % 8 : 1;
	return col;
}

static int pos_at_col(int a, int c)
{
	int lim = row_limit(a), i = a, col = 0, w;

	while (i < lim) {
		w = at(i) == '\t' ? 8 - col % 8 : 1;
		if (col + w > c) {
			if (w > 1 && c - col > w / 2)
				i++;
			return i;
		}
		col += w;
		i++;
	}
	return i;
}

static void layout(void)
{
	int r = 0;

	if (E->top == E->lay_top && E->text_gen == E->lay_gen && E->cols == E->lay_cols &&
	    E->rows == E->lay_rows)
		return;
	/* (only the text changed: the rows whose break looks at nothing from
	 * lay_lo on kept -- a row's scan reads at most cols + 1 characters) */
	if (E->top == E->lay_top && E->cols == E->lay_cols && E->rows == E->lay_rows)
		while (r < E->rows && E->starts[r] >= 0 && E->starts[r] + E->cols + 1 < E->lay_lo)
			r++;
	E->starts[0] = E->top;
	for (; r < E->rows; r++)
		E->starts[r + 1] = after(E->starts[r]);
	E->lay_lo = 0x7fffffff;
	E->lay_top = E->top;
	E->lay_gen = E->text_gen;
	E->lay_cols = E->cols;
	E->lay_rows = E->rows;
}

static void fix_top(void)
{
	/* (a change past what decides the top row's start: kept as it is) */
	if (E->top == E->lay_top && E->cols == E->lay_cols &&
	    (E->text_gen == E->lay_gen || E->lay_lo > E->top + E->cols + 1))
		return;
	E->top = line_start_of(E->top);
}

static int row_of(int p)
{
	int r, b;

	for (r = 0; r < E->rows && E->starts[r] >= 0; r++) {
		b = E->starts[r + 1] >= 0 ? E->starts[r + 1] : LEN;
		if (p >= E->starts[r] && (p < b || (p == b && E->starts[r + 1] < 0)))
			return r;
	}
	return -1;
}

/* a row's cells: a blank (the margin), then the characters, tabs as spaces */
static int render(int a, int b, char *t)
{
	int n = 1, i, c;

	t[0] = ' ';
	for (i = a; i < b && n < NE_MAXC + 1; i++) {
		c = at(i);
		if (c == '\n')
			break;
		if (c == '\t') {
			do
				t[n++] = ' ';
			while ((n - 1) % 8 && n < NE_MAXC + 1);
		} else
			t[n++] = c < 32 || c == 127 ? '?' : c;
	}
	return n;
}

/* row r as it is now: its cells, and the selection's (c0 == c1: none) */
static int row_now(int r, char *t, int *c0, int *c1)
{
	int n = 0, a = E->starts[r], s0 = SEL0, s1 = SEL1;

	*c0 = *c1 = 0;
	if (a < 0)
		return 0;
	{
		int b = E->starts[r + 1] >= 0 ? E->starts[r + 1] : LEN;

		n = render(a, b, t);
		if (s0 != s1 && s0 < b && s1 > a) {
			*c0 = 1 + col_of(a, s0 > a ? s0 : a);
			*c1 = s1 >= b && E->starts[r + 1] >= 0 ? EDGE : 1 + col_of(a, s1 < b ? s1 : b);
			if (*c0 > n)
				*c0 = n;
			if (*c1 != EDGE && *c1 > n)
				*c1 = n;
			if (*c0 == *c1)
				*c0 = *c1 = 0;
		}
	}
	return n;
}

/* ---- drawing ---- */

static const char *const ne_titles[2] = { "File", "Edit" };

static int ne_title_x(int t)
{
	return t ? 4 + str_w(ne_titles[0]) + 16 : 4;
}

static int ne_title_w(int t)
{
	return str_w(ne_titles[t]) + 16;
}

static const u16 up_arrow[9] = { 0x0400, 0x0A00, 0x1100, 0x2080, 0x4040, 0xF1E0, 0x1100, 0x1100, 0x1F00 };
static const u16 down_arrow[9] = { 0x1F00, 0x1100, 0x1100, 0xF1E0, 0x4040, 0x2080, 0x1100, 0x0A00, 0x0400 };

/* where the thumb is in a bar of h from y: pos of 0..range (-1: none) */
static int thumb_px(int y, int h, long pos, long range)
{
	int th = h - 2 * NE_SBW;

	if (range <= 0 || th < NE_SBW)
		return -1;
	if (pos > range)
		pos = range;
	return y + NE_SBW + (int)((long)(th - NE_SBW) * pos / range);
}

static void draw_vsb(int x, int y, int h, int thumb)
{
	fill(x + 1, y + 1, x + NE_SBW - 1, y + h - 1, WHITE);
	rect(x, y, NE_SBW, h, BLACK);
	fill(x, y + NE_SBW - 1, x + NE_SBW, y + NE_SBW, BLACK);
	fill(x, y + h - NE_SBW, x + NE_SBW, y + h - NE_SBW + 1, BLACK);
	blit(x + 3, y + 3, 11, 9, up_arrow, P_SET);
	blit(x + 3, y + h - NE_SBW + 3, 11, 9, down_arrow, P_SET);
	if (thumb >= 0) {
		fill(x + 1, y + NE_SBW, x + NE_SBW - 1, y + h - NE_SBW, GRAY);
		fill(x + 1, thumb, x + NE_SBW - 1, thumb + NE_SBW, WHITE);
		rect(x, thumb, NE_SBW, NE_SBW, BLACK);
	}
}

static int main_thumb(void)
{
	if (E->top == 0 && E->starts[E->rows] < 0)
		return -1;
	return thumb_px(NE_MB - 1, EW->h - NE_MB + 1, E->top, LEN);
}

static void ne_draw(struct win *w, struct rect r)
{
	int x = w->x, y = w->y, t, row;

	ne_use(w);
	layout();
	/*
	 * (Not all of r filled white first: the rows' cells are drawn with
	 * their ground, so only what they don't cover is filled -- a line
	 * blanked and then written again, a key's worth, flashed as you typed.)
	 */
	fill(r.x0, r.y0, r.x1, min(r.y1, y + NE_TY), WHITE);
	fill(r.x0, max(r.y0, y + NE_TY + E->rows * FH), r.x1, r.y1, WHITE);
	/* the strip: File and Edit (none: the menu bar's) */
	if (0) {
		fill(x, y + NE_MB - 1, x + w->w, y + NE_MB, BLACK);
		for (t = 0; t < 2; t++) {
			int tx = x + ne_title_x(t), inv = t == E->strip_inv;

			if (inv)
				fill(tx, y, tx + ne_title_w(t), y + NE_MB - 1, BLACK);
			text(tx + 8, y + (NE_MB - 1 - font_h) / 2, ne_titles[t], inv ? WHITE : BLACK);
		}
	}
	/* the rows */
	for (row = 0; row < E->rows; row++) {
		char tt[NE_MAXC + 2];
		int ry = y + NE_TY + row * FH, n, c0, c1;

		if (ry >= r.y1 || ry + FH <= r.y0)
			continue;
		n = row_now(row, tt, &c0, &c1);
		if (c0 == c1)
			frow(x, ry, tt, n, 0);
		else {
			int e = c1 < n ? c1 : n;

			frow(x, ry, tt, c0, 0);
			frow(x + c0 * FW, ry, tt + c0, e - c0, 1);
			if (c1 < n)
				frow(x + c1 * FW, ry, tt + c1, n - c1, 0);
		}
		/* (past its text: the selection's black to the edge, or white) */
		fill(x + n * FW, ry, x + E->tw, ry + FH, c1 == EDGE ? BLACK : WHITE);
	}
	/* the caret */
	if (E->caret_on && E->caret_row >= 0) {
		int cx = x + (1 + E->caret_col) * FW - 1, cy = y + NE_TY + E->caret_row * FH;

		fill(cx, cy, cx + 1, cy + FH, INVERT);
	}
	if (r.x1 > x + E->tw)
		draw_vsb(x + E->tw, y + NE_MB - 1, w->h - NE_MB + 1, E->thumb_drawn = main_thumb());
}

/* part of the window drawn again (the desktop draws only what shows) */
static void ne_paint(struct rect r)
{
	do_draw(EW, r);
}

static struct rect row_rect(int r)
{
	return R(EW->x, EW->y + NE_TY + r * FH, EW->x + E->tw, EW->y + NE_TY + (r + 1) * FH);
}

/* the caret's column in row r inverted (on or off), straight if it can be */
static void caret_xor(int r, int c)
{
	int cx = EW->x + (1 + c) * FW - 1, cy = EW->y + NE_TY + r * FH;
	struct rect cr = R(cx, cy, cx + 1, cy + FH);

	if (quiet() || EW->tile || EW->shaded)
		return;
	if (w_clear(EW)) {
		ptr_hide_r(cr);
		fill(cx, cy, cx + 1, cy + FH, INVERT);
	} else
		ne_paint(cr);		/* (ne_draw: as caret_on says) */
}

/* the window brought up to date: the rows that differ from what's shown */
static void ne_refresh(void)
{
	int r, k, oldr, oldc, newr, moved;

	if (E->top > LEN)
		E->top = LEN;
	fix_top();
	layout();
	/* scrolled: the rows that stay, moved (when they all show) */
	if (E->shown_top >= 0 && E->top != E->shown_top && !quiet() && w_clear(EW)) {
		for (k = 1; k < E->rows && E->starts[k] != E->shown_top; k++)
			;
		if (k >= E->rows) {
			int s = E->shown_top;

			for (k = 1; k < E->rows; k++)
				if ((s = after(s)) == E->top)
					break;
			k = k < E->rows ? -k : 0;
		}
		if (k) {
			int m = k > 0 ? k : -k, y0 = EW->y + NE_TY, bytes = E->tw / 8;

			/* (the rows that stay, moved by the desktop: whole bytes) */
			nug_scroll(EW->id, 0, y0, bytes * 8, y0 + E->rows * FH, 0, k * FH);
			if (k > 0) {
				memmove(&E->shown[m], &E->shown[0], (E->rows - m) * sizeof(E->shown[0]));
				for (r = 0; r < m; r++)
					E->shown[r].valid = 0;
			} else {
				memmove(&E->shown[0], &E->shown[m], (E->rows - m) * sizeof(E->shown[0]));
				for (r = E->rows - m; r < E->rows; r++)
					E->shown[r].valid = 0;
			}
			if (E->caret_on && E->caret_row >= 0) {
				E->caret_row += k;	/* (its pixels moved too) */
				if (E->caret_row < 0 || E->caret_row >= E->rows)
					E->caret_on = 0;
			}
			/* (the last few pixels, past the whole bytes copied) */
			ne_paint(R(EW->x + bytes * 8, y0, EW->x + E->tw, y0 + E->rows * FH));
		} else
			for (r = 0; r < E->rows; r++)
				E->shown[r].valid = 0;
	}
	E->shown_top = E->top;
	/*
	 * The caret where it's to be first, so a row drawn again draws it
	 * there; a row that isn't, only its caret's column inverted (it was
	 * the row drawn three times a key: the text, the caret off, on).
	 */
	{
		int want = EW == front() && E->cur == E->anchor;

		oldr = E->caret_on ? E->caret_row : -1;
		oldc = E->caret_col;
		newr = want ? row_of(E->cur) : -1;
		E->caret_on = newr >= 0;
		E->caret_row = newr;
		E->caret_col = newr >= 0 ? col_of(E->starts[newr], E->cur) : -1;
		moved = oldr != newr || oldc != E->caret_col;
	}
	for (r = 0; r < E->rows; r++) {
		char tt[NE_MAXC + 2];
		int n, c0, c1, a = E->starts[r], b = E->starts[r + 1] >= 0 ? E->starts[r + 1] : LEN;

		/* (no selection, then or now: a row wholly before the change, or
		 * after it and moved with it, is as it was) */
		if (E->shown[r].valid && a >= 0 && SEL0 == SEL1 && E->shown[r].c0 == E->shown[r].c1) {
			if (b <= E->ref_lo && a == E->shown[r].a && b == E->shown[r].b)
				continue;
			if (a >= E->ref_hi && a - E->ref_delta == E->shown[r].a &&
			    b - E->ref_delta == E->shown[r].b) {
				E->shown[r].a = a;
				E->shown[r].b = b;
				continue;
			}
		}
		n = row_now(r, tt, &c0, &c1);
		E->shown[r].a = a;
		E->shown[r].b = b;
		if (E->shown[r].valid && E->shown[r].n == n && E->shown[r].c0 == c0 &&
		    E->shown[r].c1 == c1 && !memcmp(E->shown[r].t, tt, n))
			continue;
		E->shown[r].valid = 1;
		E->shown[r].n = n;
		E->shown[r].c0 = c0;
		E->shown[r].c1 = c1;
		memcpy(E->shown[r].t, tt, n);
		ne_paint(row_rect(r));
		if (r == oldr)
			oldr = -1;	/* (drawn without it) */
		if (r == newr)
			newr = -2;	/* (drawn with it) */
	}
	if (main_thumb() != E->thumb_drawn)
		ne_paint(R(EW->x + E->tw, EW->y + NE_MB - 1, EW->x + EW->w, EW->y + EW->h));
	E->ref_lo = 0x7fffffff;	/* (all of it shown as it is now) */
	E->ref_hi = -1;
	E->ref_delta = 0;
	if (moved) {
		if (oldr >= 0)
			caret_xor(oldr, oldc);
		if (newr >= 0)
			caret_xor(newr, E->caret_col);
		if (E->caret_on)
			E->caret_at = now_ms();
	}
}

static void ne_invalidate(void)
{
	int r;

	E->caret_on = 0;
	for (r = 0; r < NE_MAXR; r++)
		E->shown[r].valid = 0;
	E->shown_top = -1;
	E->thumb_drawn = -2;
}

static void ensure_visible(void)
{
	int L, r;

	if (E->top > LEN)
		E->top = LEN;
	fix_top();
	layout();
	if (row_of(E->cur) >= 0)
		return;
	L = line_start_of(E->cur);
	if (L < E->top)
		E->top = L;
	else {
		for (r = 0; r < E->rows - 1 && L > 0; r++)
			L = prev_line(L);
		E->top = L;
	}
	layout();
}

static void scroll_rows(int n)
{
	layout();
	while (n > 0 && E->starts[E->rows] >= 0) {
		memmove(E->starts, E->starts + 1, E->rows * sizeof(int));
		E->starts[E->rows] = after(E->starts[E->rows - 1]);
		n--;
	}
	while (n < 0 && E->starts[0] > 0) {
		memmove(E->starts + 1, E->starts, E->rows * sizeof(int));
		E->starts[0] = prev_line(E->starts[1]);
		n++;
	}
	E->top = E->starts[0];
	E->lay_top = -1;
	ne_refresh();
}

/* ---- the document, its title ---- */

static const char *base_name(void)
{
	const char *p, *q;

	if (!E->doc_path[0])
		return "Untitled";
	p = strrchr(E->doc_path, E->doc_drive < 0 ? '/' : ':');
	q = p ? p + 1 : E->doc_path;
	return *q ? q : E->doc_path;
}

static void set_title(void)
{
	strncpy(EW->title, base_name(), sizeof(EW->title) - 1);
	EW->title[sizeof(EW->title) - 1] = 0;
	nug_title(EW->id, EW->title);
}

static int write_all(int fd, const char *p, int n)
{
	int w;

	while (n > 0) {
		if ((w = write(fd, p, n)) <= 0)
			return -1;
		p += w;
		n -= w;
	}
	return 0;
}

static char *slurp_file(const char *path, int *len)
{
	int fd = open(path, O_RDONLY), n = 0, got;
	struct stat st;
	char *b = NULL;

	if (fd < 0)
		return NULL;
	if (fstat(fd, &st) == 0 && (b = malloc(st.st_size + 1))) {
		while (n < st.st_size && (got = read(fd, b + n, st.st_size - n)) > 0)
			n += got;
		b[n] = 0;
		if (len)
			*len = n;
	}
	close(fd);
	return b;
}

/* the document: the file at path (a Unix one), whole */
static int load_file(const char *path, const char *name)
{
	int fd = open(path, O_RDONLY), n = 0, got, size, nc;
	struct stat st;
	char *nb, msg[160], k[12];

	msg[0] = 0;
	if (fd < 0 || fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
		cat(msg, sizeof(msg), "\"", name, "\" couldn't be opened:\n",
		    fd < 0 ? strerror(errno) : "it isn't a file", ".", (char *)0);
		if (fd >= 0)
			close(fd);
		alert(msg, "OK", NULL, NULL);
		return 0;
	}
	size = st.st_size;
	nc = size + 1024;
	if (!(nb = malloc(nc))) {
		close(fd);
		put_num(k, (size + 1023) / 1024, 0);
		cat(msg, sizeof(msg), "There isn't enough memory to open \"", name, "\"\n(", k,
		    " KB). Close a window, then try again.", (char *)0);
		alert(msg, "OK", NULL, NULL);
		return 0;
	}
	while (n < size && (got = read(fd, nb + n, size - n)) > 0)
		n += got;
	close(fd);
	free(E->buf);
	E->buf = nb;
	E->cap = nc;
	E->g0 = n;
	E->g1 = nc;
	E->text_gen++;
	ed_all_changed();
	E->cur = E->anchor = E->top = 0;
	forget_all();
	E->saved_at = 0;
	E->last_kind = C_NONE;
	return 1;
}

/* the Open and Save As dialogs start where the document is */
static int last_drive = -1;
static char last_dir[160] = "";

static void remember_dir(int drive, const char *path)
{
	char *s;

	last_drive = drive;
	strncpy(last_dir, path, sizeof(last_dir) - 1);
	s = strrchr(last_dir, drive < 0 ? '/' : ':');
	if (!s)
		return;
	if (drive >= 0 && s == strchr(last_dir, ':'))
		s[1] = 0;
	else if (s == last_dir)
		s[1] = 0;
	else
		*s = 0;
}

static char ne_tmp[32];			/* a floppy's file, through here */

static const char *ne_tmp_path(void)
{
	char *p = put_str(ne_tmp, "/tmp/.nugedit-");

	put_num(p, E->serial, 0);
	return ne_tmp;
}

static struct win *ne_by_serial(int serial);

/* open: done (ok 1) or not, then E->then */
static void opened(struct win *w, int ok_)
{
	if (E->then) {
		void (*k)(struct win *, int) = E->then;

		E->then = NULL;
		k(w, ok_);
	}
}

static char pend_path[160];		/* (the file being opened or saved) */
static int pend_drive;

static void open_done(const char *a, int serial)
{
	struct win *w = ne_by_serial(serial);
	const char *name;
	char wy[100], m[160];
	int ok_ = 0;

	if (!w)
		return;
	ne_use(w);
	name = strrchr(pend_path, ':');
	name = name ? name + 1 : pend_path;
	if (!ok(a)) {
		m[0] = 0;
		cat(m, sizeof(m), "\"", name, "\" couldn't be read:\n", field(a, 2, wy, sizeof(wy)),
		    ".", (char *)0);
		alert(m, "OK", NULL, NULL);
	} else if ((ok_ = load_file(ne_tmp_path(), name))) {
		E->doc_drive = pend_drive;
		strcpy(E->doc_path, pend_path);
		set_title();
		remember_dir(pend_drive, pend_path);
	}
	unlink(ne_tmp_path());
	ne_invalidate();
	ne_paint(w_content(EW));
	opened(w, ok_);
}

static void open_doc(int drive, const char *path)
{
	const char *name = strrchr(path, drive < 0 ? '/' : ':');
	char loc[170];

	name = name ? name + 1 : path;
	if (drive < 0) {
		int ok_ = load_file(path, name);

		if (ok_) {
			E->doc_drive = -1;
			strncpy(E->doc_path, path, sizeof(E->doc_path) - 1);
			set_title();
			remember_dir(-1, path);
		}
		ne_invalidate();
		ne_paint(w_content(EW));
		opened(EW, ok_);
		return;
	}
	strncpy(pend_path, path, sizeof(pend_path) - 1);
	pend_drive = drive;
	loc[0] = '@';
	loc[1] = '0' + drive;
	strcpy(loc + 2, path);
	unlink(ne_tmp_path());
	hfs_ask(open_done, E->serial, "c", loc, ne_tmp_path());
}

static void doc_saved(int drive, const char *path)
{
	E->doc_drive = drive;
	if (path != E->doc_path)
		strncpy(E->doc_path, path, sizeof(E->doc_path) - 1);
	E->saved_at = E->curop;
	E->next_start = 1;
	set_title();
	remember_dir(drive, E->doc_path);
	refresh_vol(drive < 0 ? (!strncmp(path, "/root", 5) ? HOME_VOL : 1) : 2 + drive);
}

static void save_done(const char *a, int serial)
{
	struct win *w = ne_by_serial(serial);
	char wy[100], m[160];
	int ok_ = ok(a);

	if (!w)
		return;
	ne_use(w);
	unlink(ne_tmp_path());
	if (ok_) {
		char n[2] = { '0' + pend_drive, 0 };

		hfs_ask(NULL, 0, "f", n, NULL);		/* (written out) */
		doc_saved(pend_drive, pend_path);
	} else {
		m[0] = 0;
		cat(m, sizeof(m), "It couldn't be saved:\n", field(a, 2, wy, sizeof(wy)), ".",
		    (char *)0);
		alert(m, "OK", NULL, NULL);
	}
	opened(w, ok_);
}

static void save_to(int drive, const char *path)
{
	const char *f = drive < 0 ? path : ne_tmp_path();
	int fd = open(f, O_WRONLY | O_CREAT | O_TRUNC, 0644), ok_;
	char msg[160], loc[170];

	ok_ = fd >= 0 && write_all(fd, E->buf, E->g0) == 0 &&
	      write_all(fd, E->buf + E->g1, E->cap - E->g1) == 0;
	if (fd >= 0 && close(fd) < 0)
		ok_ = 0;
	if (!ok_) {
		int e = errno;

		if (fd >= 0 && drive < 0)
			unlink(f);
		msg[0] = 0;
		if (e == EROFS)
			cat(msg, sizeof(msg), "The Nugget disk can't be changed:\nsave on the RAM disk "
			    "or a floppy.", (char *)0);
		else if (e == ENOSPC)
			cat(msg, sizeof(msg), "The RAM disk is full.", (char *)0);
		else
			cat(msg, sizeof(msg), "It couldn't be saved:\n", strerror(e), ".", (char *)0);
		if (drive >= 0)
			unlink(f);
		alert(msg, "OK", NULL, NULL);
		opened(EW, 0);
		return;
	}
	if (drive < 0) {
		doc_saved(drive, path);
		opened(EW, 1);
		return;
	}
	strncpy(pend_path, path, sizeof(pend_path) - 1);
	pend_drive = drive;
	loc[0] = '@';
	loc[1] = '0' + drive;
	strcpy(loc + 2, path);
	/* (together: nothing asked after comes between) the one there out,
	 * a Mac file can't be written over; the new one in */
	hfs_ask(NULL, E->serial, "x", loc, NULL);
	hfs_ask(save_done, E->serial, "c", ne_tmp_path(), loc);
}

/* ---- NugEdit's alerts: rounded buttons, up to three ---- */

struct nalert {
	char msg[4][60];
	int lines, nb, held, cancel, ctx;
	struct { int x, y, w; const char *t; } b[3];
	void (*k)(int choice, int ctx);
};

static void rrect(int x, int y, int w, int h)
{
	fill(x + 2, y, x + w - 2, y + 1, BLACK);
	fill(x + 2, y + h - 1, x + w - 2, y + h, BLACK);
	fill(x, y + 2, x + 1, y + h - 2, BLACK);
	fill(x + w - 1, y + 2, x + w, y + h - 2, BLACK);
	fill(x + 1, y + 1, x + 2, y + 2, BLACK);
	fill(x + w - 2, y + 1, x + w - 1, y + 2, BLACK);
	fill(x + 1, y + h - 2, x + 2, y + h - 1, BLACK);
	fill(x + w - 2, y + h - 2, x + w - 1, y + h - 1, BLACK);
}

/* a button: rounded, the default ringed; down: inverted; grayed (en 0) */
static void rbutton(int x, int y, int w, int h, const char *t, int def, int down, int en)
{
	fill(x + 1, y + 1, x + w - 1, y + h - 1, down ? BLACK : WHITE);
	rrect(x, y, w, h);
	if (def) {
		rrect(x - 3, y - 3, w + 6, h + 6);
		rrect(x - 4, y - 4, w + 8, h + 8);
	}
	text(x + (w - str_w(t)) / 2, y + (h - font_h) / 2, t, down ? WHITE : BLACK);
	if (!en)
		fill(x + 1, y + 1, x + w - 1, y + h - 1, DIM);
}

static void na_draw(struct win *w, struct rect r)
{
	struct nalert *a = w->data;
	int i;

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	for (i = 0; i < a->lines; i++)
		text(w->x + 16, w->y + 14 + i * (font_h + 2), a->msg[i], BLACK);
	for (i = 0; i < a->nb; i++)
		rbutton(w->x + a->b[i].x, w->y + a->b[i].y, a->b[i].w, 20, a->b[i].t, i == 0,
			a->held == i + 1, 1);
}

static int na_hit(struct nalert *a, int x, int y)
{
	int i;

	for (i = 0; i < a->nb; i++)
		if (x >= a->b[i].x && x < a->b[i].x + a->b[i].w && y >= a->b[i].y && y < a->b[i].y + 20)
			return i + 1;
	return 0;
}

static void na_finish(struct win *w, int choice)
{
	struct nalert *a = w->data;
	void (*k)(int, int) = a->k;
	int ctx = a->ctx;

	win_close(w);
	if (k)
		k(choice, ctx);
}

static void na_click(struct win *w, int x, int y, int dbl)
{
	struct nalert *a = w->data;

	if ((a->held = na_hit(a, x, y)))
		win_redraw(w);
}

static void na_up(struct win *w, int x, int y)
{
	struct nalert *a = w->data;
	int h = a->held;

	if (!h)
		return;
	a->held = 0;
	if (na_hit(a, x - w->x, y - w->y) == h)
		na_finish(w, h - 1);
	else
		win_redraw(w);
}

static void na_key(struct win *w, const char *s, int n)
{
	struct nalert *a = w->data;

	if (n != 1)
		return;
	if (s[0] == '\r' || s[0] == '\n')
		na_finish(w, 0);
	else if (s[0] == 033 || s[0] == '.')
		na_finish(w, a->cancel);
	else if (s[0] == 'D' - '@' && a->nb == 3)	/* Command-D: Don't Save */
		na_finish(w, 2);
}

static void na_close(struct win *w)
{
	free(w->data);
}

static const struct win_ops na_ops = { na_draw, na_key, na_close, na_click, NULL, NULL, na_up };

/* b0 the default, rightmost; b1 left of it; b2 at the left */
static void ne_alert(const char *msg, const char *b0, const char *b1, const char *b2, int cancel,
		     void (*k)(int, int), int ctx)
{
	struct nalert *a = calloc(1, sizeof(*a));
	const char *bt[3] = { b0, b1, b2 };
	struct win *w;
	int W = 300, H, i, x;

	if (!a)
		return;
	while (*msg && a->lines < 4) {
		int n = strcspn(msg, "\n");

		if (n > 59)
			n = 59;
		memcpy(a->msg[a->lines], msg, n);
		W = max(W, str_w(a->msg[a->lines]) + 32);
		a->lines++;
		msg += n;
		if (*msg == '\n')
			msg++;
	}
	if (W > SW - 20)
		W = SW - 20;
	H = 16 + a->lines * (font_h + 2) + 48;
	x = W - 16;
	for (i = 0; i < 3 && bt[i]; i++, a->nb++) {
		a->b[i].t = bt[i];
		a->b[i].w = max(70, str_w(bt[i]) + 24);
		a->b[i].y = H - 32;
		if (i == 2)
			a->b[i].x = 16;
		else {
			x -= a->b[i].w;
			a->b[i].x = x;
			x -= 14;
		}
	}
	a->cancel = cancel;
	a->k = k;
	a->ctx = ctx;
	w = new_win(W, H, "", &na_ops);
	if (!w) {
		free(a);
		return;
	}
	w->data = a;
	w->flags = WF_NOMOVE | WF_MODAL;
	center(w);
	win_add(w);
}

/* ---- Open, Save As: the disks, a folder's files ---- */

#define NL	9		/* the list: rows, their height, where */
#define LH	15
#define LX	12
#define LY	34
#define LW	214
#define LHT	(NL * LH + 2)
#define RX	(LX + LW + 16)	/* the buttons' column */

static const u16 folder_glyph[8] = { 0x7000, 0x8FF0, 0x8010, 0x8010, 0x8010, 0x8010, 0x8010, 0xFFF0 };
static const u16 doc_glyph[11] = {
	0xFC00, 0x8600, 0x8500, 0x8780, 0x8080, 0x8080, 0x8080, 0x8080, 0x8080, 0x8080, 0xFF80
};

struct fd_vol {
	char name[32];
	int drive;			/* -1: a Unix one, under root */
	const char *root;
	int locked;
};

struct fdlg {
	int save, serial, loading;
	struct fd_vol v[5];
	int nv, vol;
	char path[160];
	struct { char name[32]; char dir; } *ents;
	int n, cap, sel, top;
	char field[32];
	struct nf ff;			/* (its editing: nugfield.h) */
	int fdrag;			/* a selection being dragged in it */
	int held;			/* a button held: 1 the action, 2 Cancel, 3 Drive */
	int en0;			/* the action button can be used */
	long long last_click;
	int last_i;
	int ctx;
	void (*k)(int ok, int drive, const char *path, int ctx);
};

static struct win *fd_win;
#define FD ((struct fdlg *)fd_win->data)

static int fd_bx(int i) { return RX; }
static int fd_by(int i) { return i == 0 ? LY + LHT - 20 : i == 1 ? LY + LHT - 54 : LY + 22; }

static const char *fd_dir_name(const char *p)
{
	struct fd_vol *v = &FD->v[FD->vol];
	const char *s;

	if (v->drive < 0) {
		if (!strcmp(p, v->root))
			return v->name;
		s = strrchr(p, '/');
		return s ? s + 1 : p;
	}
	if (p[strlen(p) - 1] == ':')
		return v->name;
	s = strrchr(p, ':');
	return s ? s + 1 : p;
}

static int fd_up(char *p)
{
	struct fd_vol *v = &FD->v[FD->vol];
	char *s;

	if (v->drive < 0) {
		if (!strcmp(p, v->root))
			return 0;
		s = strrchr(p, '/');
		if (s == p)
			s[1] = 0;
		else
			*s = 0;
		if (strlen(p) < strlen(v->root))
			strcpy(p, v->root);
		return 1;
	}
	if (p[strlen(p) - 1] == ':')
		return 0;
	s = strrchr(p, ':');
	if (s == strchr(p, ':'))
		s[1] = 0;
	else
		*s = 0;
	return 1;
}

static void fd_join(char *out, const char *dir, const char *name)
{
	child_of(FD->v[FD->vol].drive < 0 ? 1 : 2, out, dir, name);
}

static void fd_add(const char *name, int dir)
{
	if (strlen(name) > 31)
		return;
	if (FD->n >= FD->cap) {
		void *n = realloc(FD->ents, (FD->cap + 32) * sizeof(*FD->ents));

		if (!n)
			return;
		FD->ents = n;
		FD->cap += 32;
	}
	strcpy(FD->ents[FD->n].name, name);
	FD->ents[FD->n++].dir = dir;
}

static void fd_sort(void)
{
	int i, j;

	for (i = 1; i < FD->n; i++)
		for (j = i; j > 0 && strcasecmp(FD->ents[j - 1].name, FD->ents[j].name) > 0; j--) {
			char t[33];

			memcpy(t, &FD->ents[j], 33);
			memcpy(&FD->ents[j], &FD->ents[j - 1], 33);
			memcpy(&FD->ents[j - 1], t, 33);
		}
}

static void fd_listed(const char *a, int serial)
{
	char k[4], name[40];

	if (!fd_win || FD->serial != serial)
		return;
	if (a[0] == 'e') {
		field(a, 1, k, sizeof(k));
		field(a, 5, name, sizeof(name));
		fd_add(name, k[0] == 'd');
		return;
	}
	FD->loading = 0;
	fd_sort();
	win_redraw(fd_win);
}

static void fd_load(void)
{
	struct fd_vol *v = &FD->v[FD->vol];

	FD->n = 0;
	FD->sel = -1;
	FD->top = 0;
	if (v->drive < 0) {
		DIR *d = opendir(FD->path);
		struct dirent *de;
		char p[300];
		struct stat st;

		if (!d)
			return;
		while ((de = readdir(d))) {
			int dir = de->d_type == DT_DIR;

			if (de->d_name[0] == '.')
				continue;
			if (de->d_type == DT_UNKNOWN || de->d_type == DT_LNK) {
				child(p, FD->path, de->d_name);
				dir = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
			}
			fd_add(de->d_name, dir);
		}
		closedir(d);
		fd_sort();
	} else {
		char loc[170] = "@0";

		loc[1] = '0' + v->drive;
		strcpy(loc + 2, FD->path);
		FD->loading = 1;
		hfs_ask(fd_listed, FD->serial, "l", loc, NULL);
	}
}

static void fd_set_vol(int i)
{
	FD->vol = i;
	if (FD->v[i].drive < 0)
		strcpy(FD->path, FD->v[i].root);
	else {
		strcpy(FD->path, FD->v[i].name);
		strcat(FD->path, ":");
	}
	fd_load();
}

static void fd_draw(struct win *w, struct rect r)
{
	struct fdlg *f = w->data;
	int x = w->x, y = w->y, i, rr;
	const char *n = fd_dir_name(f->path);
	static const u16 tri[4] = { 0xFE00, 0x7C00, 0x3800, 0x1000 };
	char l[40];

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	/* the folder box (it pops up the folders it's in) */
	fit(l, n, LW - 40);
	rect(x + LX, y + 8, LW, 20, BLACK);
	fill(x + LX + 2, y + 28, x + LX + LW, y + 29, BLACK);
	fill(x + LX + LW, y + 10, x + LX + LW + 1, y + 29, BLACK);
	blit(x + LX + 6, y + 11, 12, 8, folder_glyph, P_SET);
	text(x + LX + 24, y + 8 + (20 - font_h) / 2, l, BLACK);
	blit(x + LX + LW - 16, y + 16, 7, 4, tri, P_SET);
	/* the list */
	rect(x + LX, y + LY, LW - NE_SBW + 1, LHT, BLACK);
	for (rr = 0; rr < NL; rr++) {
		int ry = y + LY + 1 + rr * LH, sel;

		i = f->top + rr;
		if (i >= f->n)
			continue;
		sel = i == f->sel;
		if (sel)
			fill(x + LX + 1, ry, x + LX + LW - NE_SBW, ry + LH, BLACK);
		if (f->ents[i].dir)
			blit(x + LX + 5, ry + 3, 12, 8, folder_glyph, sel ? P_CLR : P_SET);
		else
			blit(x + LX + 6, ry + 2, 9, 11, doc_glyph, sel ? P_CLR : P_SET);
		fit(l, f->ents[i].name, LW - NE_SBW - 28);
		text(x + LX + 22, ry + (LH - font_h) / 2, l, sel ? WHITE : BLACK);
		if (f->save && !f->ents[i].dir)
			fill(x + LX + 1, ry, x + LX + LW - NE_SBW, ry + LH, DIM);
	}
	draw_vsb(x + LX + LW - NE_SBW, y + LY, LHT,
		 thumb_px(y + LY, LHT, f->top, f->n > NL ? f->n - NL : 0));
	/* the disk's name, the buttons */
	fit(l, f->v[f->vol].name, 96);
	text(x + RX, y + LY, l, BLACK);
	rbutton(x + RX, y + fd_by(0), 96, 20, f->save ? "Save" : "Open", 1, f->held == 1, f->en0);
	rbutton(x + RX, y + fd_by(1), 96, 20, "Cancel", 0, f->held == 2, 1);
	rbutton(x + RX, y + fd_by(2), 96, 20, "Drive", 0, f->held == 3, f->nv > 1);
	if (f->save) {
		int fy = y + LY + LHT + 26, tx = x + LX + 4, ty = fy + (20 - font_h) / 2, tw;
		text(x + LX, fy - font_h - 4, "Save as:", BLACK);
		(void)tw;
		rect(x + LX, fy, LW, 20, BLACK);
		tbox_draw(&f->ff, tx, ty, LW - 10, 1);
	}
}

static void fd_finish(int ok_, const char *path)
{
	struct fdlg *f = FD;
	void (*k)(int, int, const char *, int) = f->k;
	int ctx = f->ctx, drive = f->v[f->vol].drive;
	char p[160];

	if (ok_) {
		last_drive = drive;
		strcpy(last_dir, f->path);
	}
	strncpy(p, path ? path : "", sizeof(p) - 1);
	p[sizeof(p) - 1] = 0;
	win_close(fd_win);
	if (k)
		k(ok_, drive, p, ctx);
}

static void fd_replace(int choice, int ctx)
{
	char p[160];

	if (!fd_win || choice != 0)
		return;
	fd_join(p, FD->path, FD->field);
	fd_finish(1, p);
}

/* Open, Save, or a double-click */
static void fd_act(int from_list)
{
	struct fdlg *f = FD;
	char p[160], msg[100];
	int i;

	if (f->save && (f->sel < 0 || !from_list)) {
		const char *bad = f->v[f->vol].drive < 0 ? "/" : ":";

		if (!f->field[0])
			return;
		msg[0] = 0;
		if (strpbrk(f->field, bad)) {
			cat(msg, sizeof(msg), "A name can't have \"", bad, "\" in it.", (char *)0);
			ne_alert(msg, "OK", NULL, NULL, 0, NULL, 0);
			return;
		}
		if (f->v[f->vol].locked) {
			cat(msg, sizeof(msg), "The disk \"", f->v[f->vol].name, "\" is locked.", (char *)0);
			ne_alert(msg, "OK", NULL, NULL, 0, NULL, 0);
			return;
		}
		for (i = 0; i < f->n; i++)
			if (f->v[f->vol].drive < 0 ? !strcmp(f->ents[i].name, f->field) :
			    !strcasecmp(f->ents[i].name, f->field))
				break;
		if (i < f->n && f->ents[i].dir) {
			ne_alert("There's a folder with that name here.", "OK", NULL, NULL, 0, NULL, 0);
			return;
		}
		if (i < f->n) {
			cat(msg, sizeof(msg), "Replace the file \"", f->field, "\"?", (char *)0);
			ne_alert(msg, "Replace", "Cancel", NULL, 1, fd_replace, 0);
			return;
		}
		fd_join(p, f->path, f->field);
		fd_finish(1, p);
		return;
	}
	if (f->sel < 0 || f->sel >= f->n)
		return;
	if (f->ents[f->sel].dir) {
		fd_join(p, f->path, f->ents[f->sel].name);
		strcpy(f->path, p);
		fd_load();
		if (!f->save)
			f->en0 = 0;
		win_redraw(fd_win);
		return;
	}
	fd_join(p, f->path, f->ents[f->sel].name);
	fd_finish(1, p);
}

static int fd_hit_button(int x, int y)
{
	int i;

	for (i = 0; i < 3; i++)
		if (x >= RX && x < RX + 96 && y >= fd_by(i) && y < fd_by(i) + 20)
			return (i == 0 && !FD->en0) || (i == 2 && FD->nv < 2) ? 0 : i + 1;
	return 0;
}

/* the folder box's menu: the folders it's in */
static int fd_mtitle(struct win *w, int x, int y)
{
	return x >= w->x + LX && x < w->x + LX + LW && y >= w->y + 8 && y < w->y + 28 ? 0 : -1;
}

static void fd_mbuild(struct win *w, int t, int *x, int *y)
{
	char p[160];
	int n = 0;

	strcpy(p, FD->path);
	do
		add_mitem(fd_dir_name(p), A_NONE, n++, 1);
	while (n < 8 && fd_up(p));
	*x = w->x + LX;
	*y = w->y + 28;
}

static void fd_mtitle_draw(struct win *w, int t, int inv) { }

static void fd_mchoose(struct win *w, int t, int item)
{
	if (item <= 0)
		return;
	while (item--)
		fd_up(FD->path);
	fd_load();
	win_redraw(w);
}

static const struct wmenus fd_menus = { fd_mtitle, fd_mbuild, fd_mtitle_draw, fd_mchoose };

static void fd_click(struct win *w, int x, int y, int dbl)
{
	struct fdlg *f = w->data;
	int i;

	if (fd_mtitle(w, w->x + x, w->y + y) == 0) {
		open_menu_at(w, 0);
		menu_tracking = 1;
		return;
	}
	if (x >= LX && x < LX + LW - NE_SBW && y > LY && y < LY + LHT - 1) {
		i = f->top + (y - LY - 1) / LH;
		if (i >= f->n || (f->save && !f->ents[i].dir))
			return;
		dbl = i == f->last_i && now_ms() - f->last_click < 500;
		f->last_click = now_ms();
		f->last_i = i;
		f->sel = i;
		if (!f->save)
			f->en0 = 1;
		win_redraw(w);
		if (dbl)
			fd_act(1);
		return;
	}
	if (x >= LX + LW - NE_SBW && x < LX + LW && y >= LY && y < LY + LHT) {
		int maxtop = f->n > NL ? f->n - NL : 0;

		if (y < LY + NE_SBW)
			f->top--;
		else if (y >= LY + LHT - NE_SBW)
			f->top++;
		else if (y < thumb_px(LY, LHT, f->top, maxtop))
			f->top -= NL - 1;
		else
			f->top += NL - 1;
		if (f->top > maxtop)
			f->top = maxtop;
		if (f->top < 0)
			f->top = 0;
		win_redraw(w);
		return;
	}
	if (f->save && x >= LX && x < LX + LW && y >= LY + LHT + 26 && y < LY + LHT + 46) {
		tbox_down(&f->ff, w->x + LX + 4, w->x + x, w->y + y);	/* (the name: a selection) */
		f->fdrag = 1;
		win_redraw_r(w, R(LX, LY + LHT + 26, LX + LW + 1, LY + LHT + 47));
		return;
	}
	if ((f->held = fd_hit_button(x, y)))
		win_redraw(w);
}

/* (a selection dragged in the name) */
static void fd_tick(struct win *w)
{
	struct fdlg *f = w->data;

	if (!f->fdrag)
		return;
	if (!button)
		f->fdrag = 0;
	else if (nf_drag(&f->ff, tbox_index(&f->ff, mx - w->x - LX - 4)))
		win_redraw_r(w, R(LX, LY + LHT + 26, LX + LW + 1, LY + LHT + 47));
}

static void fd_upf(struct win *w, int x, int y)
{
	struct fdlg *f = w->data;
	int h = f->held;

	f->fdrag = 0;
	if (!h)
		return;
	f->held = 0;
	win_redraw(w);
	if (fd_hit_button(x - w->x, y - w->y) != h)
		return;
	if (h == 1)
		fd_act(0);
	else if (h == 2)
		fd_finish(0, NULL);
	else {
		fd_set_vol((f->vol + 1) % f->nv);
		if (!f->save)
			f->en0 = 0;
		win_redraw(w);
	}
}

static void fd_key(struct win *w, const char *s, int n)
{
	struct fdlg *f = w->data;
	int ch = (u8)s[0], i, k;

	if (n >= 3 && s[0] == 033 && s[1] == '[' && (s[2] == 'A' || s[2] == 'B')) {
		int step = s[2] == 'A' ? -1 : 1;

		k = f->sel;
		do
			k += step;
		while (k >= 0 && k < f->n && f->save && !f->ents[k].dir);
		if (k >= 0 && k < f->n) {
			f->sel = k;
			if (f->sel < f->top)
				f->top = f->sel;
			if (f->sel >= f->top + NL)
				f->top = f->sel - NL + 1;
			if (!f->save)
				f->en0 = 1;
			win_redraw(w);
		}
		return;
	}
	if (f->save && ch != '\r' && ch != '\n' && !(ch == 033 && n == 1)) {
		int l;

		tbox_keys(&f->ff, s, n, NULL);
		l = f->ff.len;
		if (f->en0 != (l > 0)) {	/* (Save's enabled now, or not: it too) */
			f->en0 = l > 0;
			win_redraw_r(w, R(RX - 4, fd_by(0) - 4, RX + 100, fd_by(0) + 24));
		}
		/* (the field only: each key was the whole dialog drawn again) */
		win_redraw_r(w, R(LX, LY + LHT + 26, LX + LW + 1, LY + LHT + 47));
		return;
	}
	if (n != 1)
		return;
	if (ch == '\r' || ch == '\n') {
		if (f->en0)
			fd_act(0);
	} else if (ch == 033)
		fd_finish(0, NULL);
	else if (!f->save && ch > ' ' && ch < 127) {
		for (i = 0; i < f->n && tolower_((u8)f->ents[i].name[0]) < tolower_(ch); i++)
			;
		if (i < f->n) {
			f->sel = i;
			if (f->sel < f->top)
				f->top = f->sel;
			if (f->sel >= f->top + NL)
				f->top = f->sel - NL + 1;
			f->en0 = 1;
			win_redraw(w);
		}
	}
}

static void fd_close(struct win *w)
{
	struct fdlg *f = w->data;

	free(f->ents);
	free(f);
	fd_win = NULL;
}

static const struct win_ops fd_ops = { fd_draw, fd_key, fd_close, fd_click, fd_tick, NULL, fd_upf,
				       NULL, &fd_menus };

static void file_dialog(int save, const char *defname, void (*k)(int, int, const char *, int),
			int ctx)
{
	struct fdlg *f = calloc(1, sizeof(*f));
	struct win *w;
	int i, d;

	if (!f || fd_win) {
		free(f);
		return;
	}
	f->save = save;
	f->k = k;
	f->ctx = ctx;
	f->serial = ++ne_serial;
	f->last_i = -1;
	f->nv = 0;
	if (home_mounted()) {
		strcpy(f->v[f->nv].name, "Home");
		f->v[f->nv].drive = -1;
		f->v[f->nv].root = "/root";
		f->nv++;
	} else {
		strcpy(f->v[f->nv].name, "RAM Disk");
		f->v[f->nv].drive = -1;
		f->v[f->nv].root = "/tmp";
		f->nv++;
	}
	if (!last_dir[0])
		strcpy(last_dir, home_mounted() ? "/root" : "/tmp");
	d = 0;
	if (profile_name(f->v[f->nv].name, sizeof(f->v[0].name), &f->v[f->nv].locked)) {
		f->v[f->nv].drive = 0;		/* (the ProFile: drive 0, pfs -s) */
		f->nv++;
	}
	if (!save) {
		strcpy(f->v[f->nv].name, "Nugget");
		f->v[f->nv].drive = -1;
		f->v[f->nv].root = "/";
		f->v[f->nv].locked = 1;
		f->nv++;
	}
	if (defname)
		strncpy(f->field, defname, sizeof(f->field) - 1);
	nf_init(&f->ff, f->field, sizeof(f->field));
	f->ff.a = 0;			/* (all of it selected) */
	f->en0 = save && f->field[0];
	w = new_win(RX + 100 + 12, save ? 226 : 186, save ? "Save As" : "Open", &fd_ops);
	if (!w) {
		free(f);
		return;
	}
	w->data = f;
	w->flags = WF_NOMOVE | WF_MODAL;
	fd_win = w;
	/* where the last one was, if that's here */
	f->vol = -1;
	for (i = 0; i < f->nv && f->vol < 0; i++) {
		struct fd_vol *v = &f->v[i];
		int l = strlen(v->name);

		if (v->drive != last_drive)
			continue;
		if (v->drive >= 0) {
			if (!strncmp(last_dir, v->name, l) && last_dir[l] == ':')
				f->vol = i;
		} else if (strcmp(v->root, "/")) {
			int rl = strlen(v->root);

			if (!strncmp(last_dir, v->root, rl) && (last_dir[rl] == '/' || !last_dir[rl]))
				f->vol = i;
		} else
			f->vol = i;
	}
	if (f->vol >= 0) {
		strcpy(f->path, last_dir);
		if (f->v[f->vol].drive < 0 && access(f->path, F_OK))
			fd_set_vol(f->vol);
		else
			fd_load();
	} else
		fd_set_vol(0);
	center(w);
	win_add(w);
}

/* ---- Find ---- */

struct askt {
	char s[64];
	struct nf f;			/* (its editing: nugfield.h) */
	int drag, held, ctx;
	const char *prompt, *ok;
	void (*k)(int ok, const char *s, int ctx);
};

static void ask_draw(struct win *w, struct rect r)
{
	struct askt *a = w->data;
	int fx = w->x + 16, fy = w->y + 34, tx = fx + 4, ty = fy + (20 - font_h) / 2, tw = str_w(a->s);

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	text(w->x + 16, w->y + 12, a->prompt, BLACK);
	rect(fx, fy, w->w - 32, 20, BLACK);
	(void)tw;
	tbox_draw(&a->f, tx, ty, w->w - 40, 1);
	rbutton(w->x + w->w - 16 - 76, w->y + w->h - 32, 76, 20, a->ok, 1, a->held == 1, 1);
	rbutton(w->x + w->w - 16 - 76 - 14 - 76, w->y + w->h - 32, 76, 20, "Cancel", 0, a->held == 2, 1);
}

static void ask_finish(struct win *w, int ok_)
{
	struct askt *a = w->data;
	void (*k)(int, const char *, int) = a->k;
	char s[64];
	int ctx = a->ctx;

	strcpy(s, a->s);
	win_close(w);
	if (k)
		k(ok_, s, ctx);
}

static int ask_hit(struct win *w, int x, int y)
{
	if (y < w->h - 32 || y >= w->h - 12)
		return 0;
	if (x >= w->w - 16 - 76 && x < w->w - 16)
		return 1;
	if (x >= w->w - 16 - 166 && x < w->w - 16 - 90)
		return 2;
	return 0;
}

static void ask_click(struct win *w, int x, int y, int dbl)
{
	struct askt *a = w->data;

	(void)dbl;
	if (x >= 16 && x < w->w - 16 && y >= 34 && y < 54) {	/* (the field: a selection) */
		tbox_down(&a->f, w->x + 20, w->x + x, w->y + y);
		a->drag = 1;
		win_redraw_r(w, R(16, 34, w->w - 16, 55));
		return;
	}
	if ((a->held = ask_hit(w, x, y)))
		win_redraw(w);
}

/* (a selection dragged in the field) */
static void ask_tick(struct win *w)
{
	struct askt *a = w->data;

	if (!a->drag)
		return;
	if (!button)
		a->drag = 0;
	else if (nf_drag(&a->f, tbox_index(&a->f, mx - w->x - 20)))
		win_redraw_r(w, R(16, 34, w->w - 16, 55));
}

static void ask_up(struct win *w, int x, int y)
{
	struct askt *a = w->data;
	int h = a->held;

	a->drag = 0;
	if (!h)
		return;
	a->held = 0;
	if (ask_hit(w, x - w->x, y - w->y) == h)
		ask_finish(w, h == 1 && a->s[0]);
	else
		win_redraw(w);
}

static void ask_key(struct win *w, const char *s, int n)
{
	struct askt *a = w->data;
	int ch = (u8)s[0];

	if (ch == '\r' || ch == '\n')
		ask_finish(w, a->s[0] != 0);
	else if (ch == 033 && n == 1)
		ask_finish(w, 0);
	else {
		tbox_keys(&a->f, s, n, NULL);
		win_redraw_r(w, R(16, 34, w->w - 16, 55));	/* (the field only) */
	}
}

static const struct win_ops ask_ops = { ask_draw, ask_key, plain_close, ask_click, ask_tick, NULL, ask_up };

static void ask_text(const char *title, const char *prompt, const char *okb, const char *s,
		     void (*k)(int, const char *, int), int ctx)
{
	struct askt *a = calloc(1, sizeof(*a));
	struct win *w;

	if (!a)
		return;
	strncpy(a->s, s, sizeof(a->s) - 1);
	nf_init(&a->f, a->s, sizeof(a->s));
	a->f.a = 0;			/* (all of it selected) */
	a->prompt = prompt;
	a->ok = okb;
	a->k = k;
	a->ctx = ctx;
	w = new_win(320, 100, title, &ask_ops);
	if (!w) {
		free(a);
		return;
	}
	w->data = a;
	w->flags = WF_NOMOVE | WF_MODAL;
	center(w);
	win_add(w);
}

/* ---- commands ---- */

static struct win *ne_by_serial(int serial)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i]->ops->draw == ne_draw && ((struct ed *)wins[i]->data)->serial == serial)
			return wins[i];
	return NULL;
}

static void save_as_chosen(int ok_, int drive, const char *path, int serial)
{
	struct win *w = ne_by_serial(serial);

	if (!w)
		return;
	ne_use(w);
	if (!ok_) {
		opened(w, 0);
		return;
	}
	save_to(drive, path);
}

static void save_as(void)
{
	file_dialog(1, E->doc_path[0] ? base_name() : "Untitled", save_as_chosen, E->serial);
}

static void save(void)
{
	if (!E->doc_path[0])
		save_as();
	else
		save_to(E->doc_drive, E->doc_path);
}

/* changes not saved: may they go? then k(w, 1), or k(w, 0) if not */
static void may_close_answer(int choice, int serial)
{
	struct win *w = ne_by_serial(serial);

	if (!w)
		return;
	ne_use(w);
	if (choice == 0)
		save();			/* (E->then when it's saved, or not) */
	else
		opened(w, choice == 2);
}

static void may_close(void (*k)(struct win *, int))
{
	char msg[120];

	E->then = k;
	if (!DIRTY) {
		opened(EW, 1);
		return;
	}
	msg[0] = 0;
	cat(msg, sizeof(msg), "Save changes to \"", base_name(), "\" before closing?", (char *)0);
	ne_alert(msg, "Save", "Cancel", "Don't Save", 1, may_close_answer, E->serial);
}

static void new_doc(void)
{
	free(E->buf);
	E->buf = malloc(E->cap = 1024);
	E->g0 = 0;
	E->g1 = E->cap;
	E->text_gen++;
	ed_all_changed();
	E->cur = E->anchor = E->top = 0;
	forget_all();
	E->saved_at = 0;
	E->last_kind = C_NONE;
	E->doc_drive = -1;
	E->doc_path[0] = 0;
	set_title();
	ne_invalidate();
	ne_paint(w_content(EW));
}

static void copy_sel(void)
{
	int fd = open(CLIP, O_WRONLY | O_CREAT | O_TRUNC, 0644), s0 = SEL0, s1 = SEL1, ok_;

	gap_to(s1);
	ok_ = fd >= 0 && write_all(fd, E->buf + s0, s1 - s0) == 0;
	if (fd >= 0 && close(fd) < 0)
		ok_ = 0;
	if (!ok_) {
		unlink(CLIP);
		alert("It couldn't be copied: the RAM disk is full.", "OK", NULL, NULL);
	}
}

static void put_text(const char *s, int n, int kind)
{
	int s0 = SEL0, s1 = SEL1;

	if (kind != C_TYPE || E->last_kind != C_TYPE || s0 != s1)
		E->next_start = 1;
	if (s0 != s1)
		doc_del(s0, s1 - s0, C_NONE);
	E->cur = E->anchor = s0;
	if (doc_ins(s0, s, n, kind))
		E->cur = E->anchor = s0 + n;
	E->last_kind = kind;
}

static void delete_sel(void)
{
	if (E->cur == E->anchor)
		return;
	E->next_start = 1;
	doc_del(SEL0, SEL1 - SEL0, C_NONE);
	E->cur = E->anchor = SEL0;
	E->last_kind = C_NONE;
}

static int find_from(int from)
{
	int n = strlen(E->find_s), len = LEN, i, j;

	for (i = from; i + n <= len; i++) {
		for (j = 0; j < n && tolower_(at(i + j)) == tolower_((u8)E->find_s[j]); j++)
			;
		if (j == n)
			return i;
	}
	return -1;
}

static void find_again(void)
{
	int p;

	if (!E->find_s[0])
		return;
	if ((p = find_from(SEL1)) < 0 && (p = find_from(0)) < 0)
		return;
	E->anchor = p;
	E->cur = p + strlen(E->find_s);
	E->last_kind = C_NONE;
}

static void found(int ok_, const char *s, int serial)
{
	struct win *w = ne_by_serial(serial);

	if (!w || !ok_)
		return;
	ne_use(w);
	strcpy(E->find_s, s);
	find_again();
	ensure_visible();
	ne_refresh();
}

static int clip_size(void)
{
	struct stat st;

	return stat(CLIP, &st) == 0 ? (int)st.st_size : 0;
}

static void then_new(struct win *w, int ok_)
{
	if (ok_)
		new_doc();
}

static void open_chosen(int ok_, int drive, const char *path, int serial)
{
	struct win *w = ne_by_serial(serial);

	if (!w || !ok_)
		return;
	ne_use(w);
	E->then = NULL;
	open_doc(drive, path);
}

static void then_open(struct win *w, int ok_)
{
	if (ok_)
		file_dialog(0, NULL, open_chosen, E->serial);
}

static void then_close(struct win *w, int ok_)
{
	if (ok_) {
		E->saved_at = E->curop;		/* (gone: not asked again) */
		win_close(w);
	}
}

enum { F_NEW, F_OPEN, F_S1, F_SAVE, F_SAVEAS, F_S2, F_CLOSE, F_N };
enum { E_UNDO, E_REDO, E_S1, E_CUT, E_COPY, E_PASTE, E_CLEAR, E_ALL, E_S2, E_FIND, E_AGAIN, E_N };
static const char *const file_items[F_N] = { "New", "Open...", "", "Save", "Save As...", "", "Close" };
static const char file_keys[F_N] = { 'N', 'O', 0, 'S', 0, 0, 'W' };
static const char *const edit_items[E_N] = {
	"Undo", "Redo", "", "Cut", "Copy", "Paste", "Clear", "Select All", "", "Find...", "Find Again"
};
static const char edit_keys[E_N] = { 'Z', 'Y', 0, 'X', 'C', 'V', 0, 'A', 0, 'F', 'G' };

static void do_cmd(int menu, int item)
{
	if (menu == 0) {
		switch (item) {
		case F_NEW:
			may_close(then_new);
			return;
		case F_OPEN:
			may_close(then_open);
			return;
		case F_SAVE:
			E->then = NULL;
			save();
			return;
		case F_SAVEAS:
			E->then = NULL;
			save_as();
			return;
		case F_CLOSE:
			may_close(then_close);
			return;
		}
		return;
	}
	switch (item) {
	case E_UNDO:
		undo();
		break;
	case E_REDO:
		redo();
		break;
	case E_CUT:
		copy_sel();
		delete_sel();
		break;
	case E_COPY:
		copy_sel();
		break;
	case E_PASTE: {
		int n;
		char *s = slurp_file(CLIP, &n);

		if (s) {
			put_text(s, n, C_NONE);
			free(s);
		} else if (clip_size())
			no_memory();
		break;
	}
	case E_CLEAR:
		delete_sel();
		break;
	case E_ALL:
		E->anchor = 0;
		E->cur = LEN;
		E->last_kind = C_NONE;
		ne_refresh();
		return;
	case E_FIND:
		ask_text("Find", "Find what:", "Find", E->find_s, found, E->serial);
		return;
	case E_AGAIN:
		find_again();
		break;
	}
	ensure_visible();
	ne_refresh();
}

/* the strip's menus */
static int ne_mtitle(struct win *w, int x, int y)
{
	int t;

	if (y < w->y || y >= w->y + NE_MB - 1)
		return -1;
	for (t = 0; t < 2; t++)
		if (x >= w->x + ne_title_x(t) && x < w->x + ne_title_x(t) + ne_title_w(t))
			return t;
	return -1;
}

static void ne_mbuild(struct win *w, int t, int *x, int *y)
{
	int i, sel;

	ne_use(w);
	sel = E->cur != E->anchor;
	for (i = 0; i < (t ? E_N : F_N); i++) {
		int en = 1;

		if (t) {
			if (i == E_UNDO)
				en = E->curop > 0;
			else if (i == E_REDO)
				en = E->curop < E->nops;
			else if (i == E_CUT || i == E_COPY || i == E_CLEAR)
				en = sel;
			else if (i == E_PASTE)
				en = clip_size() > 0;
			else if (i == E_ALL)
				en = LEN > 0;
			else if (i == E_AGAIN)
				en = E->find_s[0] != 0;
		}
		add_mitem(t ? edit_items[i] : file_items[i], A_NONE, i, en);
		mitems[menu_n - 1].key = t ? edit_keys[i] : file_keys[i];
	}
	*x = w->x + ne_title_x(t);
	*y = w->y + NE_MB - 1;
}

static void ne_mtitle_draw(struct win *w, int t, int inv)
{
	ne_use(w);
	E->strip_inv = inv ? t : -1;
	ne_paint(R(w->x, w->y, w->x + w->w, w->y + NE_MB - 1));
}

static void ne_mchoose(struct win *w, int t, int item)
{
	ne_use(w);
	do_cmd(t, item);
}

static const struct wmenus ne_menus = { ne_mtitle, ne_mbuild, ne_mtitle_draw, ne_mchoose };

/* ---- keys ---- */

/* the console's Shift (1) and Command (Ctrl: 4) */
static int shift_state(void)
{
	char c = 6;

	static int fd = -2;

	if (fd == -2)
		fd = open("/dev/tty0", O_RDONLY);
	return fd >= 0 && ioctl(fd, TIOCLINUX, &c) == 0 ? (u8)c : 0;
}

enum { K_LEFT = 256, K_RIGHT, K_UP, K_DOWN, K_HOME, K_END, K_PGUP, K_PGDN, K_DEL };

static void move_key(int k, int shift, int cmd)
{
	int s0 = SEL0, s1 = SEL1, p = E->cur, L, n, vertical = k == K_UP || k == K_DOWN;

	if (!shift && s0 != s1 && !cmd) {
		p = k == K_LEFT || k == K_UP ? s0 : s1;
		if (!vertical)
			goto done;
	}
	L = line_start_of(p);
	if (vertical && !cmd && E->goal < 0)
		E->goal = col_of(L, p);
	switch (k) {
	case K_LEFT:
		p = cmd ? L : p > 0 ? p - 1 : 0;
		break;
	case K_RIGHT:
		p = cmd ? row_limit(L) : p < LEN ? p + 1 : LEN;
		break;
	case K_UP:
		p = cmd ? 0 : L == 0 ? 0 : pos_at_col(prev_line(L), E->goal);
		break;
	case K_DOWN:
		if (cmd)
			p = LEN;
		else if ((n = after(L)) >= 0 && n > L)
			p = pos_at_col(n, E->goal);
		else
			p = LEN;
		break;
	}
done:
	if (!vertical || cmd)
		E->goal = -1;
	E->cur = p;
	if (!shift)
		E->anchor = p;
	E->last_kind = C_NONE;
}

static void ne_key1(int ch, int shift, int cmd)
{
	char c;
	int i;

	switch (ch) {
	case K_LEFT:
	case K_RIGHT:
	case K_UP:
	case K_DOWN:
		move_key(ch, shift, cmd);
		return;
	case K_HOME:
		move_key(K_UP, shift, 1);
		return;
	case K_END:
		move_key(K_DOWN, shift, 1);
		return;
	case K_PGUP:
	case K_PGDN:
		scroll_rows(ch == K_PGUP ? -(E->rows - 1) : E->rows - 1);
		return;
	}
	E->goal = -1;
	if (ch == 127 || ch == 8 || ch == K_DEL) {
		if (E->cur != E->anchor)
			delete_sel();
		else if (ch == K_DEL) {
			if (E->cur < LEN) {
				if (E->last_kind != C_FWD)
					E->next_start = 1;
				doc_del(E->cur, 1, C_FWD);
				E->last_kind = C_FWD;
			}
		} else if (E->cur > 0) {
			if (E->last_kind != C_BACK)
				E->next_start = 1;
			doc_del(E->cur - 1, 1, C_BACK);
			E->cur = E->anchor = E->cur - 1;
			E->last_kind = C_BACK;
		}
		return;
	}
	if (ch == '\r' || ch == '\n' || ch == '\t' || (ch >= 32 && ch < 256 && ch != 127)) {
		c = ch == '\r' ? '\n' : ch;
		put_text(&c, 1, C_TYPE);
		return;
	}
	if (ch > 0 && ch < 32) {	/* Command-letter */
		c = ch + '@';
		if (c == 'Z' && shift)
			c = 'Y';	/* Shift-Command-Z: Redo */
		for (i = 0; i < F_N; i++)
			if (file_keys[i] == c) {
				do_cmd(0, i);
				return;
			}
		for (i = 0; i < E_N; i++)
			if (edit_keys[i] == c) {
				if ((i == E_CUT || i == E_COPY) && E->cur == E->anchor)
					return;
				do_cmd(1, i);
				return;
			}
	}
}

/* keys from the console: characters, escape sequences for the others */
static void ne_key(struct win *w, const char *s, int n)
{
	int st = shift_state(), shift = st & 1, cmd = (st & 4) != 0, serial;

	ne_use(w);
	serial = E->serial;
	while (n > 0) {
		int ch = (u8)*s, used = 1;

		if (ch == 033 && n >= 3 && s[1] == '[') {
			used = 3;
			switch (s[2]) {
			case 'A': ch = K_UP; break;
			case 'B': ch = K_DOWN; break;
			case 'C': ch = K_RIGHT; break;
			case 'D': ch = K_LEFT; break;
			case 'H': ch = K_HOME; break;
			case 'F': ch = K_END; break;
			default:
				if (s[2] >= '1' && s[2] <= '6' && n >= 4 && s[3] == '~') {
					used = 4;
					ch = s[2] == '1' ? K_HOME : s[2] == '4' ? K_END : s[2] == '5' ? K_PGUP :
					     s[2] == '6' ? K_PGDN : s[2] == '3' ? K_DEL : 0;
				} else
					ch = 0;
			}
		} else if (ch == 033 && n >= 2)
			used = 2, ch = 0;	/* (an Option-key: nothing here) */
		if (ch)
			ne_key1(ch, shift && ch >= 256, cmd && ch >= 256);
		if (!(w = ne_by_serial(serial)))
			return;		/* (closed) */
		ne_use(w);
		s += used;
		n -= used;
	}
	ensure_visible();
	ne_refresh();
}

/* ---- the mouse ---- */

static int pos_at_xy(int x, int y)
{
	int r = y < NE_TY ? 0 : (y - NE_TY) / FH, c = (x + 1 + FW / 2) / FW - 1;

	if (r >= E->rows)
		r = E->rows - 1;
	if (E->starts[r] < 0)
		return LEN;
	return pos_at_col(E->starts[r], c < 0 ? 0 : c);
}

static int is_word(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
	       c == '_' || c >= 128;
}

static int word_start(int p)
{
	while (p > 0 && is_word(at(p - 1)))
		p--;
	return p;
}

static int word_end(int p)
{
	while (p < LEN && is_word(at(p)))
		p++;
	return p;
}

static void ne_click(struct win *w, int x, int y, int dbl)
{
	int p, t;

	ne_use(w);
	if (y < NE_MB - 1) {		/* the strip: a menu */
		if ((t = ne_mtitle(w, w->x + x, w->y + y)) >= 0) {
			open_menu_at(w, t);
			menu_tracking = 1;
		}
		return;
	}
	if (x >= E->tw) {		/* the scroll bar: held, it goes on */
		int th0 = NE_MB - 1 + NE_SBW;

		if (E->thumb_drawn < 0 && E->top == 0 && E->starts[E->rows] < 0)
			return;
		if (y < th0)
			E->sb_held = -1;
		else if (y >= w->h - NE_SBW)
			E->sb_held = 1;
		else
			E->sb_held = y < E->thumb_drawn ? -2 : 2;
		scroll_rows(E->sb_held == -1 || E->sb_held == 1 ? E->sb_held : E->sb_held / 2 * (E->rows - 1));
		E->held_at = now_ms() + 350;
		return;
	}
	p = pos_at_xy(x, y);
	if (now_ms() - E->last_click < 450 && p == E->last_pos)
		E->clicks = E->clicks % 3 + 1;
	else
		E->clicks = 1;
	E->last_click = now_ms();
	E->last_pos = p;
	E->goal = -1;
	E->last_kind = C_NONE;
	if (shift_state() & 1)
		E->clicks = 1;
	else
		E->anchor = p;
	E->cur = p;
	E->a0 = E->a1 = p;
	if (E->clicks == 2) {
		E->a0 = word_start(p);
		E->a1 = word_end(p);
		if (E->a0 == E->a1 && p < LEN)
			E->a1 = p + 1;
	} else if (E->clicks == 3) {
		E->a0 = p;
		while (E->a0 > 0 && at(E->a0 - 1) != '\n')
			E->a0--;
		E->a1 = p;
		while (E->a1 < LEN && at(E->a1) != '\n')
			E->a1++;
		if (E->a1 < LEN)
			E->a1++;
	}
	if (E->clicks > 1) {
		E->anchor = E->a0;
		E->cur = E->a1;
	}
	E->sel_drag = 1;
	ne_refresh();
}

/* the button held: the selection follows the pointer (the text scrolls at
 * the window's edges), or the scroll bar goes on */
static void ne_tick(struct win *w)
{
	ne_use(w);
	if (E->sb_held && now_ms() >= E->held_at) {
		if (!button) {
			E->sb_held = 0;
			return;
		}
		scroll_rows(E->sb_held == -1 || E->sb_held == 1 ? E->sb_held : E->sb_held / 2 * (E->rows - 1));
		E->held_at = now_ms() + 80;
	}
	if (E->sel_drag) {
		int x = mx - w->x, y = my - w->y, q;

		if (!button) {
			E->sel_drag = 0;
			return;
		}
		if (y < NE_TY && E->top > 0)
			scroll_rows(-1);
		else if (y >= NE_TY + E->rows * FH && E->starts[E->rows] >= 0)
			scroll_rows(1);
		q = pos_at_xy(x, y);
		if (y < NE_TY && E->top == 0)
			q = 0;
		if (E->clicks == 1)
			E->cur = q;
		else if (q < E->a0) {
			E->anchor = E->a1;
			E->cur = E->clicks == 2 ? word_start(q) : q;
		} else {
			E->anchor = E->a0;
			E->cur = E->clicks == 2 ? word_end(q) : q > E->a1 ? q : E->a1;
		}
		ne_refresh();
		return;
	}
	/* (the caret doesn't blink: each blink would be a row drawn again,
	 * the desktop's work, twice a second) */
}

static void ne_up(struct win *w, int x, int y)
{
	ne_use(w);
	E->sel_drag = 0;
	E->sb_held = 0;
}

static void ne_geometry(struct win *w)
{
	struct ed *e = w->data;

	e->tw = w->w - NE_SBW;
	e->cols = e->tw / FW - 2;
	if (e->cols > NE_MAXC - 1)
		e->cols = NE_MAXC - 1;
	if (e->cols < 4)
		e->cols = 4;
	e->rows = (w->h - NE_TY - 2) / FH;
	if (e->rows > NE_MAXR)
		e->rows = NE_MAXR;
	if (e->rows < 1)
		e->rows = 1;
}

static void ne_resized(struct win *w)
{
	ne_use(w);
	ne_geometry(w);
	ne_invalidate();
	E->lay_top = -1;
}

static void ne_close(struct win *w)
{
	struct ed *e = w->data;

	free(e->buf);
	free(e->pool);
	free(e);
}

static const struct win_ops ne_ops = { ne_draw, ne_key, ne_close, ne_click, ne_tick, ne_resized,
				       ne_up, NULL, &ne_menus };

/* a NugEdit: a new document, or the file at path (drive >= 0: a floppy's) */
static void nugedit_open(int drive, const char *path)
{
	struct ed *e = calloc(1, sizeof(*e));
	struct win *w = new_win((64 + 2) * FW + NE_SBW, NE_TY + 20 * FH + 3, "Untitled", &ne_ops);

	if (!e || !w || !(e->buf = malloc(e->cap = 1024))) {
		if (e)
			free(e->buf);
		free(e);
		free(w);
		no_memory();
		return;
	}
	e->g1 = e->cap;
	e->doc_drive = -1;
	e->serial = ++ne_serial;
	e->lay_top = e->shown_top = -1;
	e->thumb_drawn = -2;
	e->goal = -1;
	e->strip_inv = -1;
	e->next_start = 1;
	w->data = e;
	w->flags = WF_GROW | WF_ASK;	/* (its close box asks: "Save changes?") */
	w->minw = 20 * FW + NE_SBW;
	w->minh = NE_TY + 3 * FH + 3;
	ne_geometry(w);
	center_new(w);
	win_add(w);
	ne_use(w);
	if (path)
		open_doc(drive, path);
}

/*
 * NugEdit's main, as an app (mknugedit.py puts it in place of nugdesk's
 * nugedit()): the desktop's events to its windows -- a click, a drag, a
 * key to the window in front (or the modal one: an alert, a dialog), a
 * menu tracked while held -- and a document's close box asking first.
 */
/* ---- the app: events to the windows ---- */

static void tick_all(void)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i]->ops->tick) {
			struct win *w = wins[i];

			w->ops->tick(w);
			if (!win_known(w))	/* (closed) */
				i--;
		}
}

/* something held that goes on (a drag's selection, the scroll bar) */
static int busy(void)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &ne_ops) {
			struct ed *e = wins[i]->data;

			if (e->sel_drag || e->sb_held)
				return 1;
		}
	return 0;
}

/*
 * The menu bar's (the SDK's): File and Edit, from NugEdit's own tables,
 * ids 0x100 + menu << 6 + item; Close, Undo, Cut, Copy, Paste and Clear the
 * standard ones (Close the desktop's: as the close box). On or off as
 * NugEdit's own menus had them, before each wait.
 */
#define MID(t, i)	(0x100 + ((t) << 6) + (i))

static int std_of(int t, int i)
{
	if (!t)
		return i == F_CLOSE ? NUG_MCLOSE : 0;
	switch (i) {
	case E_UNDO: return NUG_MUNDO;
	case E_CUT: return NUG_MCUT;
	case E_COPY: return NUG_MCOPY;
	case E_PASTE: return NUG_MPASTE;
	case E_CLEAR: return NUG_MCLEAR;
	}
	return 0;
}

static void menus_make(void)
{
	int t, i;

	for (t = 0; t < 2; t++)
		for (i = 0; i < (t ? E_N : F_N); i++) {
			const char *l = t ? edit_items[i] : file_items[i];

			if (!t && i == F_CLOSE)
				continue;	/* (the SDK's: Close, then Quit) */
			nug_item(t ? NUG_EDIT : NUG_FILE, l[0] ? l : "-",
				 std_of(t, i) ? std_of(t, i) : MID(t, i),
				 t ? edit_keys[i] : file_keys[i]);
		}
}

static void menus_now(void)
{
	struct win *w = front_w;
	int i, sel;

	if (!w || !win_known(w) || w->ops != &ne_ops)
		return;
	ne_use(w);
	sel = E->cur != E->anchor;
	for (i = 0; i < E_N; i++) {
		int en = 1;

		if (!edit_items[i][0])
			continue;
		if (i == E_UNDO)
			en = E->curop > 0;
		else if (i == E_REDO)
			en = E->curop < E->nops;
		else if (i == E_CUT || i == E_COPY || i == E_CLEAR)
			en = sel;
		else if (i == E_PASTE)
			en = clip_size() > 0;
		else if (i == E_ALL)
			en = LEN > 0;
		else if (i == E_AGAIN)
			en = E->find_s[0] != 0;
		nug_item_enable(std_of(1, i) ? std_of(1, i) : MID(1, i), en);
	}
}

static void menu_chosen(struct win *w, int id)
{
	int t = -1, i = 0;

	if (id >= MID(0, 0) && id < MID(2, 0)) {
		t = (id - MID(0, 0)) >> 6;
		i = (id - MID(0, 0)) & 63;
	} else
		for (i = 0; i < E_N; i++)
			if (std_of(1, i) == id) {
				t = 1;
				break;
			}
	if (t < 0 || !w || !win_known(w) || w->ops != &ne_ops)
		return;
	ne_use(w);
	front_w = w;
	do_cmd(t, i);
}

int main(int argc, char **argv)
{
	struct nug_event e;
	int r;

	if (nug_init() < 0)
		return 1;
	/* (the application menu's About) */
	nug_about("NugEdit\n"
		  "A text editor. Part of Nugget Linux.");
	font_h = nug_font_h(NUG_SYSTEM);
	/* a file to open -- a Unix path, or the ProFile's (ProFile:folder:name,
	 * drive 0: through the desktop's helper) -- or a new document */
	if (argc > 1 && argv[1][0] != '/' && strchr(argv[1], ':'))
		nugedit_open(0, argv[1]);
	else
		nugedit_open(-1, argc > 1 ? argv[1] : NULL);
	menus_make();
	while (nwins && (flush_redraws(), menus_now(), (r = nug_event(&e, busy() ? 80 : -1))) >= 0) {
		struct win *w, *m;

		if (r == 0) {
			tick_all();
			continue;
		}
		w = by_id(e.win);
		m = modal_w();
		switch (e.type) {
		case NUG_MENU:		/* (from the menu bar, or its Command-key) */
			if (m) {
				nug_beep();	/* (the dialog first) */
				break;
			}
			menu_chosen(w ? w : front_w, e.x);
			break;
		case NUG_DOWN:
			if (!w)
				break;
			if (om.w) {		/* (a menu left open: this click chooses, or not) */
				menu_done(e.x, e.y, 1);
				break;
			}
			if (m && w != m) {
				nug_beep();
				break;
			}
			front_w = w;
			mx = e.x;
			my = e.y;
			button = 1;
			if (w->ops->click)
				w->ops->click(w, e.x, e.y, e.clicks == 2);
			break;
		case NUG_DRAG:
			mx = e.x;
			my = e.y;
			if (om.w && w == om.w)
				menu_track(e.x, e.y);
			else
				tick_all();
			break;
		case NUG_UP:
			mx = e.x;
			my = e.y;
			button = 0;
			if (om.w && w == om.w && !om.sticky)
				menu_done(e.x, e.y, 0);
			else if (w && w->ops->up && (!m || w == m))
				w->ops->up(w, e.x, e.y);
			break;
		case NUG_KEY:
			if (om.w)
				break;
			if (m)
				w = m;
			else if (!w)
				w = front_w;
			if (!w || !w->ops->key)
				break;
			if (w->ops == &ne_ops) {	/* (a document takes them in bursts) */
				w->ops->key(w, e.key, e.n);
				break;
			}
			/* the others a key at a time (an escape sequence whole) */
			for (r = 0; r < e.n && win_known(w); ) {
				int u = 1;

				if (e.key[r] == 033 && r + 2 < e.n && e.key[r + 1] == '[')
					u = r + 3 < e.n && e.key[r + 3] == '~' ? 4 : 3;
				else if (e.key[r] == 033 && r + 1 < e.n)
					u = 2;
				w->ops->key(w, e.key + r, u);
				r += u;
			}
			break;
		case NUG_SIZE:
			if (!w)
				break;
			w->w = e.x;
			w->h = e.y;
			if (w->ops->resized)
				w->ops->resized(w);
			win_redraw(w);
			break;
		case NUG_EXPOSE:
			if (w) {
				w->shown = 1;
				if (w->ops == &ne_ops) {	/* (its rows as shown: none yet) */
					ne_use(w);
					if (e.x == 0 && e.y == 0 && e.x1 >= w->w && e.y1 >= w->h)
						ne_invalidate();
				}
				do_draw(w, R(e.x, e.y, e.x1, e.y1));
			}
			break;
		case NUG_CLOSED:
			if (!w)
				break;
			if (e.x == 1) {		/* asked (a document): it may say no */
				if (w->ops == &ne_ops && !m) {
					ne_use(w);
					front_w = w;
					may_close(then_close);
				}
				break;
			}
			w->id = -1;		/* (gone already) */
			win_close(w);
			break;
		}
	}
	return 0;
}

