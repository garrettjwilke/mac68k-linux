/*
 * nugedit-shim.h: the part of nugdesk that NugEdit's code (nugedit.c, taken
 * from nugdesk.c) uses, on the SDK (nugapp.h): its windows, drawing,
 * menus and Mac-disk helper, so the editor's own code can stay as it is.
 *
 * - windows: struct win and win_ops as nugdesk's; each one an SDK window
 *   (NUG_REDRAWS: drawn from the editor's state when uncovered), with its
 *   corner at 0, 0, so nugdesk's screen coordinates are the window's own.
 *   Drawing goes to the window being drawn (dw: do_draw sets it).
 * - menus (the strip's, the dialog's folder box): drawn in the window,
 *   below their title, and tracked with the button held (or, let go on
 *   the title, until the next click).
 * - the "Mac disk" helper: the desktop's own (pfs -s, the ProFile's),
 *   through nug_disk, one request at a time (each line of the answer to
 *   k, as nugdesk's).
 */
#ifndef NUGEDIT_SHIM_H
#define NUGEDIT_SHIM_H

#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include "nugapp.h"

typedef unsigned char u8;
typedef unsigned short u16;

#define max(a, b)	((a) > (b) ? (a) : (b))
#define min(a, b)	((a) < (b) ? (a) : (b))

struct rect { int x0, y0, x1, y1; };

static struct rect R(int x0, int y0, int x1, int y1)
{
	struct rect r = { x0, y0, x1, y1 };

	return r;
}

static int r_empty(struct rect r) { return r.x0 >= r.x1 || r.y0 >= r.y1; }

static struct rect r_and(struct rect a, struct rect b)
{
	return R(max(a.x0, b.x0), max(a.y0, b.y0), min(a.x1, b.x1), min(a.y1, b.y1));
}

/* fills (DIM: every other pixel cleared, a disabled thing's gray) */
enum { WHITE, BLACK, GRAY, INVERT, DIM };
enum { P_SET, P_CLR };
enum { A_NONE };
enum { WF_GROW = 1, WF_NOMOVE = 2, WF_MODAL = 4, WF_KEYS = 32, WF_ASK = 256 };
#define FW	6		/* the fixed font's cells */
#define FH	13
#define SW	nug_screen_w

struct win;
struct wmenus {
	int (*title_at)(struct win *w, int x, int y);	/* its menu at x, y, or -1 */
	void (*build)(struct win *w, int t, int *x, int *y);	/* add_mitem them; where */
	void (*title_draw)(struct win *w, int t, int inv);
	void (*choose)(struct win *w, int t, int item);
};

struct win_ops {
	void (*draw)(struct win *w, struct rect r);
	void (*key)(struct win *w, const char *s, int n);
	void (*close)(struct win *w);
	void (*click)(struct win *w, int x, int y, int dbl);
	void (*tick)(struct win *w);
	void (*resized)(struct win *w);
	void (*up)(struct win *w, int x, int y);
	void *spare;
	const struct wmenus *menus;
};

struct win {
	int x, y, w, h, flags, tile, shaded, minw, minh;
	char title[64];
	void *data;
	const struct win_ops *ops;
	int id;				/* the SDK's window */
	int dirty;			/* all of it to draw again (win_redraw) */
	int shown;			/* its first expose came: drawn from then on */
};

#define MAXW	4		/* (the SDK's windows an app may have) */
static struct win *wins[MAXW];
static int nwins;
static struct win *dw;			/* being drawn in */
static struct win *front_w;
static int font_h, mx, my, button, menu_tracking;

static struct win *front(void) { return front_w; }
static int quiet(void) { return 0; }
static int w_clear(struct win *w) { return 1; }	/* (NUG_REDRAWS: the desktop clips) */
static struct rect w_content(struct win *w) { return R(0, 0, w->w, w->h); }
static void ptr_hide_r(struct rect r) { }
static void place(struct win *w) { }
static void center(struct win *w) { }
static void center_new(struct win *w) { }
static void refresh_vol(int v) { }

static long long now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ---- strings ---- */

/* (the C library's strerror brings a table of every message, 3 KB: the
 * few a file's open or save can meet) */
static const char *ne_strerror(int e)
{
	switch (e) {
	case ENOENT: return "there's no such file";
	case EACCES: case EPERM: return "it isn't allowed";
	case ENOSPC: return "the disk is full";
	case EROFS: return "the disk can't be changed";
	case ENOMEM: return "there isn't enough memory";
	case EISDIR: return "it's a folder";
	case EIO: return "the disk couldn't be read or written";
	default: return "it didn't work";
	}
}
#define strerror(e)	ne_strerror(e)

static char *put_num(char *p, unsigned long n, int min)
{
	char d[12];
	int k = 0;

	do
		d[k++] = '0' + n % 10;
	while (n /= 10);
	while (min-- > k)
		*p++ = ' ';
	while (k)
		*p++ = d[--k];
	*p = 0;
	return p;
}

static char *put_str(char *p, const char *s)
{
	while (*s)
		*p++ = *s++;
	*p = 0;
	return p;
}

/* d (n bytes) and the strings after it, to a NULL */
static void cat(char *d, int n, ...)
{
	va_list ap;
	const char *s;
	int l = strlen(d);

	va_start(ap, n);
	while ((s = va_arg(ap, const char *)))
		while (*s && l < n - 1)
			d[l++] = *s++;
	va_end(ap);
	d[l] = 0;
}

static int str_w(const char *s) { return nug_text_w(NUG_SYSTEM, s, strlen(s)); }

/* s, cut to fit w pixels ("..." at the end) */
static void fit(char *out, const char *s, int w)
{
	int n = strlen(s);

	if (n > 39)
		n = 39;
	memcpy(out, s, n);
	out[n] = 0;
	if (str_w(out) <= w)
		return;
	while (n > 0 && (out[n] = 0, str_w(out) + str_w("...") > w))
		n--;
	strcpy(out + n, "...");
}

/* a path's child (Unix: /; kind 2, a Mac-style disk's: :) */
static void child(char *out, const char *dir, const char *name)
{
	strcpy(out, dir);
	if (out[0] && out[strlen(out) - 1] != '/')
		strcat(out, "/");
	strcat(out, name);
}

static void child_of(int kind, char *out, const char *dir, const char *name)
{
	if (kind == 1) {
		child(out, dir, name);
		return;
	}
	strcpy(out, dir);
	if (out[0] && out[strlen(out) - 1] != ':')
		strcat(out, ":");
	strcat(out, name);
}

/* ---- drawing, into dw: only what meets clip (a part drawn again costs
 * that part's commands, not the window's) ---- */

static struct rect clip;

static int meets(int x0, int y0, int x1, int y1)
{
	return x0 < clip.x1 && x1 > clip.x0 && y0 < clip.y1 && y1 > clip.y0;
}

static void fill(int x0, int y0, int x1, int y1, int pat)
{
	if (!dw)
		return;
	x0 = max(x0, clip.x0);
	y0 = max(y0, clip.y0);
	x1 = min(x1, clip.x1);
	y1 = min(y1, clip.y1);
	if (x0 >= x1 || y0 >= y1)
		return;
	nug_fill(dw->id, x0, y0, x1, y1, pat == WHITE ? NUG_WHITE : pat == BLACK ? NUG_BLACK :
		 pat == GRAY ? NUG_GRAY : pat == DIM ? NUG_DIM : NUG_INVERT);
}

static void rect(int x, int y, int w, int h, int color)
{
	if (dw && meets(x, y, x + w, y + h))
		nug_frame(dw->id, x, y, x + w, y + h);
}

static void text(int x, int y, const char *s, int color)
{
	if (dw && meets(x, y, x + str_w(s), y + font_h))
		nug_text(dw->id, x, y, NUG_SYSTEM, color == WHITE ? NUG_TEXT_WHITE : NUG_TEXT_BLACK,
			 s, strlen(s));
}

static int text_w(const char *s, int n) { return nug_text_w(NUG_SYSTEM, s, n); }

static void text_n(int x, int y, const char *s, int n, int color)
{
	if (dw && n > 0 && meets(x, y, x + text_w(s, n), y + font_h))
		nug_text(dw->id, x, y, NUG_SYSTEM, color == WHITE ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, s, n);
}

/* a row of the fixed font's cells (inv: white on black) */
static void frow(int x, int y, const char *t, int n, int inv)
{
	if (dw && n > 0 && meets(x, y, x + n * FW, y + FH))
		nug_text(dw->id, x, y, NUG_MONO, inv ? NUG_CELLS_INVERSE : NUG_CELLS, t, n);
}

static void blit(int x, int y, int w, int h, const u16 *bits, int how)
{
	if (dw && meets(x, y, x + w, y + h))
		nug_bits(dw->id, x, y, w, h, bits, how == P_CLR ? NUG_CLEAR : NUG_OR);
}

static void do_draw(struct win *w, struct rect r)
{
	struct win *old = dw;
	struct rect oc = clip;

	r = r_and(r, w_content(w));
	if (r_empty(r))
		return;
	if (!w->shown) {		/* (not on the screen yet: its expose draws it) */
		w->dirty = 0;
		return;
	}
	dw = w;
	clip = r;
	w->ops->draw(w, r);
	clip = oc;
	dw = old;
}

/* all of it, once the events in hand are done (a burst of keys: once) */
static void win_redraw(struct win *w) { w->dirty = 1; }

static void flush_redraws(void)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i]->dirty && wins[i]->shown) {
			wins[i]->dirty = 0;
			do_draw(wins[i], w_content(wins[i]));
		}
}

static void win_redraw_r(struct win *w, struct rect r) { do_draw(w, r); }

/* ---- windows ---- */

static struct win *new_win(int w, int h, const char *title, const struct win_ops *ops)
{
	struct win *n = calloc(1, sizeof(*n));

	if (!n)
		return NULL;
	n->w = w;
	n->h = h;
	n->ops = ops;
	n->id = -1;
	strncpy(n->title, title, sizeof(n->title) - 1);
	return n;
}

static void win_add(struct win *w)
{
	int f = NUG_REDRAWS | (w->flags & WF_GROW ? NUG_GROW : 0) | (w->flags & WF_ASK ? NUG_ASK_CLOSE : 0);

	if (nwins == MAXW || (w->id = nug_window(w->w, w->h, f, w->title)) < 0) {
		if (w->ops->close)
			w->ops->close(w);
		free(w);
		nug_beep();
		return;
	}
	wins[nwins++] = w;
	front_w = w;			/* (drawn at its first expose) */
}

static int win_known(struct win *w)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i] == w)
			return 1;
	return 0;
}

/* (gone: its own close, the SDK's window out, if it's still there) */
static void win_close(struct win *w)
{
	int i;

	if (!win_known(w))
		return;
	for (i = 0; i < nwins && wins[i] != w; i++)
		;
	memmove(wins + i, wins + i + 1, (nwins - i - 1) * sizeof(wins[0]));
	nwins--;
	if (w->id >= 0)
		nug_close(w->id);
	if (w->ops->close)
		w->ops->close(w);
	if (front_w == w)
		front_w = nwins ? wins[nwins - 1] : NULL;
	if (dw == w)
		dw = NULL;
	free(w);
}

static void plain_close(struct win *w) { free(w->data); }

static struct win *by_id(int id)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i]->id == id)
			return wins[i];
	return NULL;
}

static struct win *modal_w(void)
{
	int i;

	for (i = nwins - 1; i >= 0; i--)
		if (wins[i]->flags & WF_MODAL)
			return wins[i];
	return NULL;
}

/* ---- menus, in the window: below their title, tracked while held ---- */

#define MAXI	16
static struct mitem { char label[24]; int id, en; char key; } mitems[MAXI];
static int menu_n;
static struct { struct win *w; int t, x, y, mw, mh, hot, sticky; } om = { NULL };
#define MI_H	16

static void add_mitem(const char *label, int action, int id, int en)
{
	if (menu_n == MAXI)
		return;
	strncpy(mitems[menu_n].label, label, sizeof(mitems[0].label) - 1);
	mitems[menu_n].id = id;
	mitems[menu_n].en = en && label[0];
	mitems[menu_n].key = 0;
	menu_n++;
}

static void menu_draw_item(int i)
{
	struct mitem *m = &mitems[i];
	int y = om.y + 1 + i * MI_H, inv = i == om.hot && m->en;
	struct win *old = dw;
	struct rect oc = clip;

	dw = om.w;
	clip = w_content(om.w);
	fill(om.x + 1, y, om.x + om.mw - 1, y + MI_H, inv ? BLACK : WHITE);
	if (!m->label[0])	/* a line between groups */
		fill(om.x + 1, y + MI_H / 2, om.x + om.mw - 1, y + MI_H / 2 + 1, DIM);
	else {
		text(om.x + 12, y + (MI_H - font_h) / 2, m->label, inv ? WHITE : BLACK);
		if (m->key) {	/* its Command key: "Cmd-X" (the Lisa's Apple key) */
			char k[8] = "Cmd-X";

			k[4] = m->key;
			text(om.x + om.mw - 10 - str_w(k), y + (MI_H - font_h) / 2, k, inv ? WHITE : BLACK);
		}
		if (!m->en)
			fill(om.x + 1, y, om.x + om.mw - 1, y + MI_H, DIM);
	}
	clip = oc;
	dw = old;
}

static void open_menu_at(struct win *w, int t)
{
	int i, wmax = 0;

	menu_n = 0;
	w->ops->menus->build(w, t, &om.x, &om.y);
	if (!menu_n)
		return;
	for (i = 0; i < menu_n; i++) {
		int k = str_w(mitems[i].label) + (mitems[i].key ? str_w("Cmd-X") + 24 : 0);

		if (k > wmax)
			wmax = k;
	}
	om.w = w;
	om.t = t;
	om.mw = wmax + 24;
	om.mh = menu_n * MI_H + 2;
	if (om.x + om.mw > w->w)
		om.x = max(0, w->w - om.mw);
	if (om.y + om.mh > w->h)
		om.mh = (w->h - om.y - 2) / MI_H * MI_H + 2;
	om.hot = -1;
	om.sticky = 0;
	w->ops->menus->title_draw(w, t, 1);
	{
		struct win *old = dw;
		struct rect oc = clip;

		dw = w;
		clip = w_content(w);
		fill(om.x, om.y, om.x + om.mw, om.y + om.mh, WHITE);
		rect(om.x, om.y, om.mw, om.mh, BLACK);
		fill(om.x + om.mw, om.y + 2, om.x + om.mw + 1, om.y + om.mh + 1, BLACK);	/* (its shadow) */
		fill(om.x + 2, om.y + om.mh, om.x + om.mw + 1, om.y + om.mh + 1, BLACK);
		clip = oc;
		dw = old;
	}
	for (i = 0; i < menu_n && 1 + (i + 1) * MI_H <= om.mh; i++)
		menu_draw_item(i);
	menu_tracking = 1;
}

static int menu_item_at(int x, int y)
{
	int i;

	if (x < om.x || x >= om.x + om.mw || y < om.y + 1)
		return -1;
	i = (y - om.y - 1) / MI_H;
	return i < menu_n && 1 + (i + 1) * MI_H <= om.mh ? i : -1;
}

static void menu_track(int x, int y)
{
	int i = menu_item_at(x, y), old = om.hot;

	if (i == old)
		return;
	om.hot = i;
	if (old >= 0)
		menu_draw_item(old);
	if (i >= 0)
		menu_draw_item(i);
}

/* let go (or a click, if it stayed open): an item, or nothing */
static void menu_done(int x, int y, int click)
{
	struct win *w = om.w;
	int i = menu_item_at(x, y), t = om.t;

	if (!click && i < 0 && w->ops->menus->title_at(w, x, y) == t && !om.sticky) {
		om.sticky = 1;		/* let go on its title: it stays open */
		return;
	}
	om.w = NULL;
	menu_tracking = 0;
	w->ops->menus->title_draw(w, t, 0);
	do_draw(w, R(om.x, om.y, om.x + om.mw + 1, om.y + om.mh + 1));
	if (i >= 0 && mitems[i].en)
		w->ops->menus->choose(w, t, mitems[i].id);
}

/* ---- the "Mac disk" helper: the desktop's (pfs -s, the ProFile's) ---- */

struct hk { void (*k)(const char *, int); int ctx; };

static void hk_line(const char *line, void *p)
{
	struct hk *h = p;

	if (h->k)
		h->k(line, h->ctx);
}

/* a request: fields joined by tabs; k told each line of the answer (a
 * listing's "e" lines, then the last) -- here and now (nug_disk waits) */
static void hfs_ask(void (*k)(const char *, int), int ctx, const char *a, const char *b,
		    const char *c)
{
	char cmd[300];
	struct hk h = { k, ctx };

	cmd[0] = 0;
	cat(cmd, sizeof(cmd), a, b ? "\t" : "", b ? b : "", c ? "\t" : "", c ? c : "", (char *)0);
	if (nug_disk(cmd, hk_line, &h) < 0 && k)
		k("? err the desktop has gone", ctx);
}

static int ok(const char *a) { return !strncmp(a + 1, "\tok", 3); }

/* field n of a tab-split answer, into out */
static const char *field(const char *a, int n, char *out, int len)
{
	int k = 0;

	while (n-- > 0 && (a = strchr(a, '\t')))
		a++;
	if (!a)
		a = "";
	while (*a && *a != '\t' && k < len - 1)
		out[k++] = *a++;
	out[k] = 0;
	return out;
}

/* the ProFile, as a disk the dialogs list: its name ("m": mounted), or 0 */
static char pf_answer[64];

static void pf_got(const char *a, int ctx)
{
	strncpy(pf_answer, a, sizeof(pf_answer) - 1);
}

static int profile_name(char *name, int n, int *locked)
{
	static char got[32];
	static int tried, lk;
	char t[4];

	if (!tried) {
		tried = 1;
		if (!access("/dev/profile", F_OK)) {
			hfs_ask(pf_got, 0, "m", "0", NULL);
			if (ok(pf_answer)) {
				field(pf_answer, 2, got, sizeof(got));
				lk = field(pf_answer, 3, t, sizeof(t))[0] == '1';
			}
		}
	}
	if (!got[0])
		return 0;
	strncpy(name, got, n - 1);
	name[n - 1] = 0;
	*locked = lk;
	return 1;
}

#define HOME_VOL 5

static int home_mounted(void)
{
	struct stat sr, sh;

	return stat("/", &sr) == 0 && stat("/root", &sh) == 0 &&
	       sr.st_dev != sh.st_dev && access("/root", W_OK) == 0;
}

/* the text boxes (the dialogs': Save As, Find), as nugdesk's */
#include "nugtbox.c"

#endif
