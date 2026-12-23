/*
 * nugapp.c: the desktop's SDK (nugapp.h), on the wire of nugproto.h.
 * No stdio or malloc: an app built with it can be a few KB.
 */
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/select.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include "nugapp.h"
#include "nugproto.h"

/*
 * malloc's sysconf (an app's that uses malloc): it asks for the page size
 * and nothing else, but uClibc's sysconf brings opendir, its config file's
 * parser and with it stdio -- 7 KB of the program for one number. Here,
 * that number; libc's never linked. (A program of its own that needs
 * more than the page size: not one built with this.)
 */
long sysconf(int name)
{
	return name == _SC_PAGESIZE ? 4096 : -1;
}
long __GI_sysconf(int name) __attribute__((alias("sysconf")));

int nug_screen_w, nug_screen_h;

/* (a page of their own, taken by nug_init, not bss: the desktop's own
 * binary has FrogSurf in it, whose bss every desktop process would carry) */
#define OUTSZ	1024
static unsigned char *out, *in;
static int nout, nin, gone, out_pending;
static int sys_h = 11, sys_asc = 9, mono_w = 6, mono_h = 13, first = 32, count;
static unsigned char widths[224];
static unsigned char used[NP_MAXWIN + 1];

/*
 * Drawing on the screen itself (NUG_DIRECT): while the desktop leases the
 * window (NE_DIRECT 1), fills, patterns, frames and bitmaps go straight
 * into /dev/fb0 here, as the desktop would draw them (the same pixels: its
 * gray lined up with the screen), cut to the window's content. NE_DIRECT
 * 0 takes it back: answered at once (we're in nug_event, not drawing).
 */
static struct { int on, pend, x, y, w, h, noptr, moves, px, py; } dr[NP_MAXWIN + 1];
static struct { int x, y, w, h; } wb[NP_MAXWIN + 1];
static void cap_answer(int win, int on, int x, int y);	/* (nug_capture's) */
static int cap_win, cap_early, cap_own;	/* (cap_own: cap_x, cap_y ours, read here) */
static int ptr_win, ptr_x, ptr_y, ptr_b;	/* (the pointer as the desktop last said: its
					 * window, where, the button -- where a capture starts) */
static unsigned char *scr;		/* (mapped at the first lease) */
/*
 * The Plus: the kernel draws the pointer (/dev/kcursor), over our window
 * too -- we only step it aside as we draw (its busy count, and off the
 * screen where we'll draw), and draw none ourselves. (Drawn here, it moved
 * only as fast as the desktop's messages came: over Solitaire it lagged,
 * its bottom half behind its top at the window's edge.)
 */
/* (the kernel's cursor, shared with it: the SDK image's copy, or the
 * project's kernel source) */
#if __has_include("macplus_cursor.h")
#include "macplus_cursor.h"
#else
#include "asm/macplus_cursor.h"
#endif
#if __has_include("font6x13.h")
#include "font6x13.h"
#define NUGAPP_DIRECT_MONO 1
#endif
#if __has_include("romfont.h") && __has_include("font6x11.h")
#include "romfont.h"
#define NUGAPP_DIRECT_SYS 1
static int sys_font_ready;
#endif
static struct macplus_cursor *skc;
static int skc_held;
static int scr_stride;

int nug_direct(int win) { return win >= 1 && win <= NP_MAXWIN && dr[win].on; }
int nug_screen_x(int win) { return nug_direct(win) ? dr[win].x : 0; }
int nug_win_x(int win) { return win >= 1 && win <= NP_MAXWIN ? wb[win].x : 0; }
int nug_win_y(int win) { return win >= 1 && win <= NP_MAXWIN ? wb[win].y : 0; }
int nug_win_w(int win) { return win >= 1 && win <= NP_MAXWIN ? wb[win].w : 0; }
int nug_win_h(int win) { return win >= 1 && win <= NP_MAXWIN ? wb[win].h : 0; }

/*
 * The pointer, while a window's leased: the desktop doesn't draw it over
 * the window (we draw there), so we do, the part of it that's over the
 * window (the desktop draws the rest), from its moves (NE_MOVE, and the
 * button's events). Taken off before we draw where it is, and put back
 * as nug_event waits; taken off too when the desktop's to draw in the
 * window for us (text, a scroll), and put back once it has (NP_SYNC 3).
 */
static const unsigned short arrow_ink[16] = {
	0x0000, 0x4000, 0x6000, 0x7000, 0x7800, 0x7c00, 0x7e00, 0x7f00,
	0x7f80, 0x7fc0, 0x7c00, 0x6c00, 0x4600, 0x0600, 0x0300, 0x0000,
};
static const unsigned short arrow_mask[16] = {
	0xe000, 0xf000, 0xf800, 0xfc00, 0xfe00, 0xff00, 0xff80, 0xffc0,
	0xffe0, 0xffe0, 0xffe0, 0xff00, 0xff00, 0xef80, 0x0f80, 0x0780,
};
static int p_win, p_x, p_y;		/* (the window it's over, where: its terms) */
static int p_drawn, p_bx, p_sy;		/* (drawn: from byte p_bx, row p_sy) */
static int p_dirty, p_wait;		/* (the desktop to draw for us: not yet) */
/* (text and scrolls sent, not yet drawn: see pend_note) */
#define NPEND	16
static struct { short win, x0, y0, x1, y1; } tpend[NPEND];
static int ntpend, tpend_full;		/* (full: more than NPEND, any fill waits) */
static unsigned tseq, tseq_sent;
static int t6_out;
static void pend_clear(void);
static unsigned char p_under[16][3], p_m[16][3];

static void ptr_off(void)
{
	int r, b;

	if (!p_drawn)
		return;
	for (r = 0; r < 16; r++)
		for (b = 0; b < 3; b++)
			if (p_m[r][b]) {
				unsigned char *q = scr + (p_sy + r) * scr_stride + p_bx + b;

				*q = (*q & ~p_m[r][b]) | (p_under[r][b] & p_m[r][b]);
			}
	p_drawn = 0;
}

static void ptr_on(void)
{
	int w = p_win, x, y, r, b;

	if (skc) {			/* (the kernel's: back at its next blank) */
		if (skc_held) {
			skc_held = 0;
			mpc_done(skc);
		}
		return;
	}
	if (!w || !dr[w].on || dr[w].noptr || p_drawn || p_dirty || p_wait || !scr)
		return;
	x = dr[w].x + p_x - 1;		/* (its hot spot: 1, 1) */
	y = dr[w].y + p_y - 1;
	p_bx = x >> 3;
	p_sy = y;
	for (r = 0; r < 16; r++) {
		unsigned int m = (unsigned int)arrow_mask[r] << 8 >> (x & 7);
		unsigned int v = (unsigned int)arrow_ink[r] << 8 >> (x & 7);

		for (b = 0; b < 3; b++) {
			int yy = y + r, bx = p_bx + b, lo = dr[w].x - 8 * bx, hi = lo + dr[w].w;
			unsigned char in, bm, bv, *q;

			p_m[r][b] = 0;
			if (yy < dr[w].y || yy >= dr[w].y + dr[w].h || bx < 0 || bx >= scr_stride ||
			    lo >= 8 || hi <= 0)
				continue;
			/* (only the pixels over the window: the desktop draws the rest) */
			in = (0xff >> (lo > 0 ? lo : 0)) & (0xff << (8 - (hi < 8 ? hi : 8)));
			bm = (m >> (16 - 8 * b)) & in;
			bv = v >> (16 - 8 * b);
			if (!bm)
				continue;
			q = scr + yy * scr_stride + bx;
			p_under[r][b] = *q;
			p_m[r][b] = bm;
			*q = (*q & ~bm) | (bv & bm);
		}
	}
	p_drawn = 1;
}

/* about to draw x0..x1, y0..y1 (the screen's) ourselves: the pointer off it */
static void ptr_guard(int x0, int y0, int x1, int y1)
{
	if (skc) {
		if (!skc_held) {
			mpc_busy(skc);
			skc_held = 1;
		}
		if (skc->drawn && x0 < skc->dx + 24 && x1 > skc->dx && y0 < skc->dy + skc->h &&
		    y1 > skc->dy)
			mpc_erase(skc);
		return;
	}
	if (p_drawn && x0 < 8 * p_bx + 24 && x1 > 8 * p_bx && y0 < p_sy + 16 && y1 > p_sy)
		ptr_off();
}

/* the desktop's to draw in a leased window for us: the pointer off till it has */
static void ptr_desk(int win)
{
	if (nug_direct(win) && win == p_win) {
		ptr_off();
		p_dirty = 1;
	}
}

/* the pointer's at x, y in window win's terms */
static void ptr_at(int win, int x, int y)
{
	if (win != p_win || (x == p_x && y == p_y))
		return;
	ptr_off();
	p_x = x;
	p_y = y;
}

int nug_mods(void)
{
	static int fd = -2;
	char c = 6;			/* (TIOCLINUX 6: the shift state) */

	if (fd == -2)
		fd = open("/dev/tty0", O_RDONLY | O_NOCTTY);
	return fd >= 0 && ioctl(fd, TIOCLINUX, &c) == 0 ? (unsigned char)c : 0;
}

static void direct_answer(int win, int how);

int nug_fd(void) { return NP_FROM; }

static void put_out(const void *p, int len)
{
	int k = 0, n;

	while (k < len && !gone) {
		n = write(NP_TO, (const char *)p + k, len - k);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			gone = 1;
			break;
		}
		k += n;
	}
}

/* ---- menus (the bar's while we're in front: nugproto.h's NP_MENUS) ---- */

#define NM_MENUS	6
#define NM_ITEMS	40
static char nm_title[NM_MENUS][16];
static int nm_menus;
static struct nm_item {
	short id;
	char key;
	unsigned char flags, menu, std;	/* (std: the standard ones, placed apart) */
	char label[22];
	char sends[4];			/* (nug_item_keys: chosen, these come as typed) */
} nm_items[NM_ITEMS];
static int nm_n, nm_dirty, nm_sent;
static int help_menu = -1;		/* (nug_help's Help menu) */
static int app_menu = -1;		/* (NUG_APP: empty title, under About) */
static int ctx_win;			/* (the window of the last NUG_CONTEXT) */
static unsigned char nc_buf[320];	/* (nug_context_item's, until shown) */
static int nc_n;
static char about_name[32];		/* (the app's name: the desktop's, with About) */
static void msg(int op, int win, const short *f, int nf, const void *data, int len);

static struct nm_item *nm_find(int id)
{
	int i;

	for (i = 0; i < nm_n; i++)
		if (nm_items[i].id == id && nm_items[i].label[0])
			return &nm_items[i];
	return NULL;
}

static void nm_add(int menu, const char *label, int id, char key, int flags, int std)
{
	struct nm_item *it;

	if (nm_n == NM_ITEMS || menu < 0 || menu >= nm_menus)
		return;
	it = &nm_items[nm_n++];
	it->menu = menu;
	it->std = std;
	if (!label || !strcmp(label, "-")) {	/* (a line between) */
		it->id = 0;
		it->key = 0;
		it->flags = 0;
		it->label[0] = 0;
	} else {
		it->id = id;
		it->key = key >= 'a' && key <= 'z' ? key - 32 : key;
		it->flags = flags;
		it->sends[0] = 0;
		strncpy(it->label, label, sizeof(it->label) - 1);
		it->label[sizeof(it->label) - 1] = 0;
	}
	nm_dirty = 1;
}

int nug_menu(const char *title)
{
	if (nm_menus == NM_MENUS)
		return -1;
	strncpy(nm_title[nm_menus], title, sizeof(nm_title[0]) - 1);
	nm_dirty = 1;
	return nm_menus++;
}

void nug_item(int menu, const char *label, int id, char key)
{
	/* (a standard Edit item added by the app: it lays out Edit itself --
	 * the SDK's own Edit items out, the app's in its order) */
	if (menu == NUG_EDIT && id >= NPM_UNDO && id <= NPM_SELALL) {
		int i, j;

		for (i = j = 0; i < nm_n; i++)
			if (!(nm_items[i].std && nm_items[i].menu == NUG_EDIT))
				nm_items[j++] = nm_items[i];
		nm_n = j;
	}
	/* application menu extras: empty title, the desktop puts them under About */
	if (menu == NUG_APP) {
		if (app_menu < 0) {
			if (nm_menus == NM_MENUS)
				return;
			nm_title[nm_menus][0] = 0;
			app_menu = nm_menus++;
			nm_dirty = 1;
		}
		menu = app_menu;
	}
	nm_add(menu, label, id, key, id >= NPM_UNDO && id <= NPM_SELALL ? 0 : NPM_ON, 0);
}

static void nm_flag(int id, int bit, int on)
{
	struct nm_item *it = nm_find(id);
	int f;

	if (!it)
		return;
	f = on ? it->flags | bit : it->flags & ~bit;
	if (f == it->flags)
		return;
	it->flags = f;
	if (nm_dirty || !nm_sent)
		return;			/* (the whole goes soon anyway) */
	{
		short fl[2] = { id, f };

		msg(NP_MENUITEM, 0, fl, 2, NULL, 0);
	}
}

/* an item that, chosen, comes as keys typed (a game's New Game: its N key) */
void nug_item_keys(int menu, const char *label, char key, const char *sends)
{
	static int next = 0x7e00;	/* (ids of their own) */

	nug_item(menu, label, next, key);
	if (nm_n && nm_items[nm_n - 1].id == next)
		strncpy(nm_items[nm_n - 1].sends, sends, sizeof(nm_items[0].sends) - 1);
	next++;
}

/* a menu of yours emptied, to be filled again (a list that changes) */
void nug_menu_clear(int menu)
{
	int i, j;

	if (menu < 2 || menu >= nm_menus)	/* (not File or Edit) */
		return;
	for (i = j = 0; i < nm_n; i++)
		if (nm_items[i].menu != menu)
			nm_items[j++] = nm_items[i];
	nm_n = j;
	nm_dirty = 1;
}

void nug_item_enable(int id, int on) { nm_flag(id, NPM_ON, on); }
void nug_item_check(int id, int on) { nm_flag(id, NPM_CHECK, on); }

/* File and Edit, with their standard items (nug_init) */
static void nm_defaults(void)
{
	nug_menu("File");
	nug_menu("Edit");
	nm_add(NUG_FILE, "Close", NPM_CLOSE, 'W', NPM_ON, 1);	/* (Quit's the desktop's,
							 * in the application menu) */
	nm_add(NUG_EDIT, "Undo", NPM_UNDO, 'Z', 0, 1);
	nm_add(NUG_EDIT, "-", 0, 0, 0, 1);
	nm_add(NUG_EDIT, "Cut", NPM_CUT, 'X', 0, 1);
	nm_add(NUG_EDIT, "Copy", NPM_COPY, 'C', 0, 1);
	nm_add(NUG_EDIT, "Paste", NPM_PASTE, 'V', 0, 1);
	nm_add(NUG_EDIT, "Clear", NPM_CLEAR, 0, 0, 1);
}

/* (all of them to the desktop: File's own items above Close, Edit's
 * below its standard ones) */
static void nm_send(void)
{
	static unsigned char b[1024];
	int m, pass, i, n = 0, k;

	for (k = 0; k < nm_menus; k++) {
		int tl;

		/* (Help, nug_help's, the last) */
		m = help_menu < 0 || k < help_menu ? k : k < nm_menus - 1 ? k + 1 : help_menu;
		tl = strlen(nm_title[m]);

		if (n + 2 + tl > (int)sizeof(b))
			break;
		b[n++] = NPM_MENU;
		b[n++] = tl;
		memcpy(b + n, nm_title[m], tl);
		n += tl;
		for (pass = 0; pass < 2; pass++)
			for (i = 0; i < nm_n; i++) {
				struct nm_item *it = &nm_items[i];
				int l = strlen(it->label);

				if (it->menu != m || it->std != (m == NUG_FILE ? pass : !pass))
					continue;
				if (n + 5 + l > (int)sizeof(b))
					break;
				b[n++] = it->id >> 8;
				b[n++] = it->id;
				b[n++] = it->key;
				b[n++] = it->flags;
				b[n++] = l;
				memcpy(b + n, it->label, l);
				n += l;
			}
	}
	msg(NP_MENUS, 0, NULL, 0, b, n);
	nm_dirty = 0;
	nm_sent = 1;
}

static void out_flush(void)
{
	if (nout > 0) {
		put_out(out, nout);
		nout = 0;
		out_pending = 1;
	}
}

void nug_show(void)
{
	/* (the flag down first: nm_send's msg may come back here with the
	 * buffer still full -- and sent the menus again, and again, till the
	 * stack ran into the data: FrogSurf on the Plus) */
	static const unsigned char present[4] = { 0, 4, NP_PRESENT, 0 };

	if (nm_dirty) {
		nm_dirty = 0;
		nm_send();
	}
	out_flush();
	if (!out_pending)
		return;
	out_pending = 0;
	/* One update: the desktop composes all of it off screen and puts it
	 * on the screen in one pass (no fill showing before its text). */
	put_out(present, 4);
}

/* a message: op, window, nf fields, then len bytes of data */
static void msg(int op, int win, const short *f, int nf, const void *data, int len)
{
	int total = 4 + nf * 2 + len, i;
	unsigned char *p;

	if (total > NP_MAX)
		return;
	if (nout + total > OUTSZ)
		out_flush();
	if (total > OUTSZ) {		/* (a big bitmap: straight out) */
		p = out;
		*p++ = total >> 8;
		*p++ = total;
		*p++ = op;
		*p++ = win;
		for (i = 0; i < nf; i++) {
			*p++ = f[i] >> 8;
			*p++ = f[i];
		}
		nout = p - out;
		out_flush();
		put_out(data, len);
		out_pending = 1;
		return;
	}
	p = out + nout;
	*p++ = total >> 8;
	*p++ = total;
	*p++ = op;
	*p++ = win;
	for (i = 0; i < nf; i++) {
		*p++ = f[i] >> 8;
		*p++ = f[i];
	}
	memcpy(p, data, len);
	nout += total;
}

void nug_context_clear(void) { nc_n = 0; }

void nug_context_item(const char *label, int id)
{
	int l = 0, k;
	unsigned char *p;

	if (!label || !*label || !strcmp(label, "-")) {
		if (nc_n + 5 > (int)sizeof(nc_buf))
			return;
		p = nc_buf + nc_n;
		p[0] = p[1] = 0;
		p[2] = 0;
		p[3] = 0;
		p[4] = 0;
		nc_n += 5;
		return;
	}
	while (label[l] && l < 31)
		l++;
	if (nc_n + 5 + l > (int)sizeof(nc_buf))
		return;
	p = nc_buf + nc_n;
	p[0] = (unsigned char)(id >> 8);
	p[1] = (unsigned char)id;
	p[2] = 0;			/* (no Command-key: a right-click menu) */
	p[3] = NPM_ON;
	p[4] = (unsigned char)l;
	for (k = 0; k < l; k++)
		p[5 + k] = (unsigned char)label[k];
	nc_n += 5 + l;
}

void nug_context_show(void)
{
	if (nc_n > 0) {
		msg(NP_CONTEXTMENU, ctx_win, NULL, 0, nc_buf, nc_n);
		out_flush();
	}
	nc_n = 0;
}

static void game_mode(int on);

static int field(const unsigned char *m, int i)
{
	return (short)(m[4 + 2 * i] << 8 | m[5 + 2 * i]);
}

static int min_(int a, int b) { return a < b ? a : b; }
static int max_(int a, int b) { return a > b ? a : b; }

/* the messages read so far: the first whole one, into e (1), else 0 */
static int parse(struct nug_event *e)
{
	int len, n;

	if (nin < 4)
		return 0;
	len = in[0] << 8 | in[1];
	if (len < 4 || len > NP_MAX) {		/* (lost our place: start again) */
		nin = 0;
		return 0;
	}
	if (nin < len)
		return 0;
	memset(e, 0, sizeof(*e));
	e->win = in[3];
	switch (in[2]) {
	case NE_HELLO:
		nug_screen_w = field(in, 0);
		nug_screen_h = field(in, 1);
		sys_h = field(in, 2);
		sys_asc = field(in, 3);
		mono_w = field(in, 4);
		mono_h = field(in, 5);
		first = field(in, 6);
		count = field(in, 7);
		if (count > (int)sizeof(widths))
			count = sizeof(widths);
		memcpy(widths, in + 20, count);
		if (len >= 20 + field(in, 7) + 8)	/* (a desktop that says its pattern) */
			memcpy(nug_desk_pat, in + 20 + field(in, 7), 8);
		e->type = -1;			/* (not the app's) */
		break;
	case NE_DOWN: {
		static int clk_win, clk_x, clk_y, clk_n;
		static unsigned long clk_ms;
		struct timeval tv;
		unsigned long now;
		int cx = field(in, 0), cy = field(in, 1), dx, dy;

		gettimeofday(&tv, NULL);
		now = (unsigned long)tv.tv_sec * 1000UL + (unsigned long)(tv.tv_usec / 1000);
		dx = cx - clk_x;
		dy = cy - clk_y;
		if (dx < 0) dx = -dx;
		if (dy < 0) dy = -dy;
		if (e->win == clk_win && (now - clk_ms) <= 500UL && dx <= 5 && dy <= 5)
			clk_n = clk_n < 3 ? clk_n + 1 : 3;
		else
			clk_n = field(in, 2) > 1 ? field(in, 2) : 1;
		clk_win = e->win;
		clk_x = cx;
		clk_y = cy;
		clk_ms = now;
		e->type = NUG_DOWN;
		ctx_win = e->win;
		e->clicks = clk_n;
		ptr_b = 1;
		goto ptr;
	}
	case NE_UP: e->type = NUG_UP; ptr_b = 0; goto ptr;
	case NE_MENU: {
		struct nm_item *it = nm_find(field(in, 0));

		e->type = NUG_MENU;
		e->x = field(in, 0);
		if (e->x == NPM_ABOUT && len > 6) {	/* (About: the app's name, the desktop's) */
			int n = len - 6 < (int)sizeof(about_name) - 1 ? len - 6 : (int)sizeof(about_name) - 1;

			memcpy(about_name, in + 6, n);
			about_name[n] = 0;
		}
		if (it && it->sends[0]) {	/* (nug_item_keys's: as typed) */
			e->type = NUG_KEY;
			e->n = strlen(it->sends);
			memcpy(e->key, it->sends, e->n);
		}
		break;
	}
	case NE_MOVE:
	case NE_DRAG:
		/* (the same window's next ones, already here: the last -- each
		 * would be a frame of a game's catching up) */
		while (nin >= len + 8) {
			unsigned char *n = in + len;
			int l = n[0] << 8 | n[1];

			if (l != 8 || n[2] != in[2] || n[3] != in[3])
				break;
			memmove(in, n, nin - len);
			nin -= len;
		}
		e->type = in[2] == NE_DRAG ? NUG_DRAG :
			  e->win >= 1 && e->win <= NP_MAXWIN && dr[e->win].moves ? NUG_MOVE : -1;
		ptr_b = in[2] == NE_DRAG;
	ptr:
		ptr_at(e->win, field(in, 0), field(in, 1));
		ptr_win = e->win, ptr_x = field(in, 0), ptr_y = field(in, 1);
		if (cap_win && e->win == cap_win) {	/* (the mouse read here: the desktop's
							 * own of it, till it's let us have it, late) */
			e->type = -1;
			break;
		}
		goto xy;
	case NE_SIZE:
		e->type = NUG_SIZE;
		e->x = field(in, 0);
		e->y = field(in, 1);
		if (e->win >= 1 && e->win <= NP_MAXWIN) {
			wb[e->win].w = e->x;
			wb[e->win].h = e->y;
		}
		break;
	case NE_BOUNDS:
		e->type = NUG_BOUNDS;
		e->x = field(in, 0);
		e->y = field(in, 1);
		e->x1 = field(in, 2);
		e->y1 = field(in, 3);
		e->clicks = len >= 14 ? field(in, 4) : 0;
		if (e->win >= 1 && e->win <= NP_MAXWIN) {
			wb[e->win].x = e->x;
			wb[e->win].y = e->y;
			wb[e->win].w = e->x1;
			wb[e->win].h = e->y1;
		}
		break;
	case NE_CONTEXT:
		e->type = NUG_CONTEXT;
		ctx_win = e->win;
		e->x = field(in, 0);
		e->y = field(in, 1);
		break;
	xy:
		e->x = field(in, 0);
		e->y = field(in, 1);
		break;
	case NE_KEY:
		e->type = NUG_KEY;
		n = len - 4;
		if (n > (int)sizeof(e->key))
			n = sizeof(e->key);
		memcpy(e->key, in + 4, n);
		e->n = n;
		break;
	case NE_EXPOSE:
		e->type = NUG_EXPOSE;
		e->x = field(in, 0);
		e->y = field(in, 1);
		e->x1 = field(in, 2);
		e->y1 = field(in, 3);
		/* (the same window's next ones, already here: one, around all of
		 * them -- each would be the app drawing it all again) */
		while (nin >= len + 12) {
			unsigned char *n = in + len;
			int l = n[0] << 8 | n[1];

			if (l != 12 || n[2] != NE_EXPOSE || n[3] != in[3])
				break;
			e->x = min_(e->x, (short)(n[4] << 8 | n[5]));
			e->y = min_(e->y, (short)(n[6] << 8 | n[7]));
			e->x1 = max_(e->x1, (short)(n[8] << 8 | n[9]));
			e->y1 = max_(e->y1, (short)(n[10] << 8 | n[11]));
			memmove(n, n + l, nin - len - l);
			nin -= l;
		}
		break;
	case NE_DONE:
		e->type = NUG_DONE;
		e->x = field(in, 0);
		if (e->x == 3) {		/* (ours: the desktop's drawn for us) */
			e->type = -1;
			if (p_wait)
				p_wait--;
		}
		if (e->x == 6) {		/* (ours: the text sent then's drawn) */
			e->type = -1;
			t6_out = 0;
			if (tseq_sent == tseq)
				pend_clear();
		}
		if (e->x == 5) {		/* (ours: a lease's start, see NE_DIRECT) */
			int w;

			e->type = -1;
			for (w = 1; w <= NP_MAXWIN; w++)
				if (dr[w].pend) {
					dr[w].pend = 0;
					dr[w].on = 1;
					ptr_off();
					p_win = w;
					p_x = dr[w].px;
					p_y = dr[w].py;
				}
		}
		break;
	case NE_FULL:			/* (nug_fullscreen's: late, or given back) */
		e->type = -1;
		if (!field(in, 0))
			game_mode(0);
		break;
	case NE_CAPTURE:
		e->type = -1;			/* (the SDK's own) */
		cap_answer(e->win, field(in, 0), field(in, 1), field(in, 2));
		break;
	case NE_DIRECT:
		e->type = -1;			/* (the SDK's own) */
		if (e->win < 1 || e->win > NP_MAXWIN)
			break;
		if (!field(in, 0)) {
			if (e->win == p_win)
				ptr_off();
			dr[e->win].on = dr[e->win].pend = 0;
			direct_answer(e->win, 0);
			break;
		}
		if (!scr) {
			int fd = open("/dev/fb0", O_RDWR);
			void *p;

			scr_stride = (nug_screen_w + 7) / 8;
			p = fd < 0 ? MAP_FAILED : mmap(NULL, scr_stride * nug_screen_h,
						      PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
			if (fd >= 0)
				close(fd);
			if (p == MAP_FAILED) {	/* (not to be: through the desktop) */
				direct_answer(e->win, 2);
				break;
			}
			scr = p;
			{	/* (the Plus's kernel pointer, if it's there) */
				int kf = open("/dev/kcursor", O_RDONLY);
				struct macplus_cursor *c;

				if (kf >= 0) {
					if (read(kf, &c, sizeof(c)) == sizeof(c))
						skc = c;
					close(kf);
				}
			}
		}
		dr[e->win].x = field(in, 1);
		dr[e->win].y = field(in, 2);
		dr[e->win].w = field(in, 3);
		dr[e->win].h = field(in, 4);
		dr[e->win].px = len >= 4 + 14 ? field(in, 5) : -100;	/* (the pointer) */
		dr[e->win].py = len >= 4 + 14 ? field(in, 6) : -100;
		/* (drawn here only once the desktop has drawn what we sent it
		 * before: NE_DONE 5 -- else a fill still on its way there could
		 * land after ours, over it: a ball's old place drawn again) */
		dr[e->win].pend = 1;
		{
			short f[1] = { 5 };

			msg(NP_SYNC, 0, f, 1, NULL, 0);
			nug_show();
		}
		break;
	case NE_CLOSED:
		e->type = NUG_CLOSED;
		if (len >= 6 && field(in, 0) == 1)
			e->x = 1;		/* (NUG_ASK_CLOSE: asked, still open) */
		else if (e->win <= NP_MAXWIN) {
			used[e->win] = 0;
			if (e->win == p_win)
				p_win = 0, p_drawn = 0;
		}
		break;
	default:
		e->type = -1;
	}
	memmove(in, in + len, nin - len);
	nin -= len;
	return 1;
}

/*
 * Reading the desktop's messages: nb, without waiting. A look for events
 * without a wait was a poll and then a read, two system calls, each turn
 * of a game's loop; now the pipe's left non-blocking while the looks go
 * on (one fcntl when it changes, not each time) and the read alone looks.
 */
static int nb_on;

static int rd(int nb)
{
	int n;

	if (nb != nb_on) {
		fcntl(NP_FROM, F_SETFL, nb ? O_NONBLOCK : 0);
		nb_on = nb;
	}
	n = read(NP_FROM, in + nin, NP_MAX - nin);
	if (n < 0 && errno == EAGAIN)
		return -2;			/* (nothing there) */
	return n;
}

/*
 * The window's lease taken back, looked for in what's come (without
 * waiting) before a big bitmap's drawn on the screen itself: a game in a
 * long frame (all of its table again, a few tiles) read it only after, the
 * desktop had waited long enough and drawn there, and the frame's rest
 * went on top -- left there once the window closed. Answered at once; the
 * message passed over when it's reached (the rest kept, in order).
 */
#define NE_DONE_HERE	0xff		/* (not one of the desktop's) */

/* (the screen's blanks so far, macplusfb's count: 0 if it's not had, the Lisa) */
#define MACPLUSFB_VBLADDR_	_IOR('F', 0x95, unsigned long)

/* the kernel's totals of the mouse's moves (x, y: right, down) and its
 * button (bit 0 down, the rest its changes' count), at each blank, read in
 * place -- after the blanks' count, where the Plus's kernel has them (not
 * the Lisa's): nug_capture's mouse with no system call, and none of its
 * moves through the input layer meanwhile (game mode 3) */
static volatile long *kms;

static int vbl_count(unsigned long *v)
{
	static volatile unsigned long *p;
	static int tried;

	if (!tried) {
		int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
		unsigned long a = 0;

		tried = 1;
		if (fd >= 0) {
			if (ioctl(fd, MACPLUSFB_VBLADDR_, &a) == 0 && a) {
				p = (volatile unsigned long *)a;
				if (p[3] == 0x4E4D5331)	/* ("NMS1": the mouse's totals after) */
					kms = (volatile long *)(p + 4);
			}
			close(fd);
		}
	}
	if (!p)
		return 0;
	*v = *p & 0x7fffffff;		/* (its top bit a flag) */
	return 1;
}

static unsigned long rd_v = ~0UL;	/* (the blank the desktop's messages were last
					 * read in, by lease_peek or nug_event's look:
					 * a game's frame read them three or four
					 * times, a system call each, half a ms) */

static void lease_peek(void)
{
	unsigned long v;
	int p, len, n, fresh = 1;

	if (vbl_count(&v)) {		/* (read in this blank or the last -- the last
					 * three, while a game reads the mouse here:
					 * enough, the desktop waits LEASE_WAIT, 300
					 * ms, to see the lease's given back) */
		fresh = v - rd_v >= (cap_win ? 4 : 2);
		if (fresh)
			rd_v = v;
	}
	if (nin < NP_MAX && fresh) {
		n = rd(1);
		if (n > 0)
			nin += n;
		else if (n == 0)
			gone = 1;
	}
	for (p = 0; p + 6 <= nin; p += len) {
		len = in[p] << 8 | in[p + 1];
		if (len < 4 || p + len > nin)
			break;
		if (in[p + 2] == NE_DIRECT && len >= 6 && !field(in + p, 0) &&
		    in[p + 3] >= 1 && in[p + 3] <= NP_MAXWIN) {
			int w = in[p + 3];

			if (w == p_win)
				ptr_off();
			dr[w].on = dr[w].pend = 0;
			direct_answer(w, 0);
			in[p + 2] = NE_DONE_HERE;
		}
	}
}

/*
 * The mouse read here (nug_capture): its PS/2 packets (mousedev's: the
 * button, dx, dy up), moved as the desktop moves its pointer (one for
 * one), kept inside the window; made the events the desktop would send,
 * a few at a time in cap_q (a button's change first where it was, then
 * the moves after it as one).
 */
static int cap_fd = -1, cap_want, cap_x, cap_y, cap_b, cap_n, cap_moved;
static long cap_tx, cap_ty, cap_tb;	/* (kms as last read) */
static unsigned char cap_pk[3];
static struct nug_event cap_q[6];
static int cap_qn;

/* (the blanks since the last read with moves in it, 1 to 4: macplusfb's
 * count; not had (the Lisa), 1) */
static unsigned long cap_vbl_last;

static int cap_blanks(void)
{
	unsigned long v;
	int n;

	if (!vbl_count(&v))
		return 1;
	if (!cap_vbl_last)
		cap_vbl_last = v - 1;
	n = (long)(v - cap_vbl_last);
	cap_vbl_last = v;
	return n < 1 ? 1 : n > 4 ? 4 : n;
}

static void cap_push(int type)
{
	struct nug_event *q;

	if (type == NUG_MOVE || type == NUG_DRAG) {	/* (one move: the last) */
		if (cap_qn && (cap_q[cap_qn - 1].type == NUG_MOVE || cap_q[cap_qn - 1].type == NUG_DRAG)) {
			cap_q[cap_qn - 1].x = cap_x, cap_q[cap_qn - 1].y = cap_y;
			return;
		}
	}
	if (cap_qn == (int)(sizeof(cap_q) / sizeof(cap_q[0])))
		return;
	q = &cap_q[cap_qn++];
	memset(q, 0, sizeof(*q));
	q->type = type;
	q->win = cap_win;
	q->x = cap_x, q->y = cap_y;
	q->clicks = type == NUG_DOWN;
}

/* (a move as the desktop's pointer makes it: Nano-X's acceleration, the
 * kernel's cursor's -- the mouse read here went no further than its raw
 * counts, slower than the pointer for the same hand. Over n blanks' worth
 * of moves at once (a frame missed: the kernel's reports of 2 blanks
 * merged), its threshold n times as far -- the speed's, not the batch's:
 * else a missed frame's move, two blanks' counts as one fast flick, went
 * more than twice as far, the paddle jumped) */
static int cap_accel(int d, int n)
{
	int a = d < 0 ? -d : d, t = 5 * n;

	if (a > t)
		a = t + (a - t) * 3;
	return d < 0 ? -a : a;
}

/* (what's come so far dropped: from here on, only what comes) */
static void cap_drain(void)
{
	unsigned char b[48];
	unsigned long v;

	if (vbl_count(&v) && kms) {
		cap_tx = kms[0], cap_ty = kms[1], cap_tb = kms[2];
		return;
	}
	while (read(cap_fd, b, sizeof(b)) > 0)
		;
}

static void cap_clamp(void)
{
	if (cap_x < 0)
		cap_x = 0;
	if (cap_x >= dr[cap_win].w)
		cap_x = dr[cap_win].w - 1;
	if (cap_y < 0)
		cap_y = 0;
	if (cap_y >= dr[cap_win].h)
		cap_y = dr[cap_win].h - 1;
}

/* (from the kernel's totals: the button first, where it was, then the
 * moves, as one) */
static void cap_read_kms(void)
{
	long dx = kms[0] - cap_tx, dy = kms[1] - cap_ty, b = kms[2];

	cap_tx += dx, cap_ty += dy;
	if (b != cap_tb) {
		int down = b & 1;

		if (down == cap_b) {	/* (down and up again, or up and down, between
					 * two looks: a click) */
			cap_push(cap_b ? NUG_UP : NUG_DOWN);
			cap_push(cap_b ? NUG_DOWN : NUG_UP);
		} else
			cap_push(down ? NUG_DOWN : NUG_UP);
		cap_b = down;
		cap_tb = b;
	}
	if (dx || dy) {
		int nb = cap_blanks();

		cap_x += cap_accel((int)dx, nb);
		cap_y += cap_accel((int)dy, nb);
		cap_clamp();
		cap_push(cap_b ? NUG_DRAG : NUG_MOVE);
	}
}

static void cap_read(void)
{
	unsigned char b[48];
	int n, i, nb = 0;

	if (!cap_win || cap_fd < 0)
		return;
	if (kms) {
		cap_read_kms();
		return;
	}
	while ((n = read(cap_fd, b, sizeof(b))) > 0) {
		for (i = 0; i < n; i++) {
			if (cap_n == 0 && !(b[i] & 8))
				continue;	/* (not a packet's start) */
			cap_pk[cap_n++] = b[i];
			if (cap_n < 3)
				continue;
			cap_n = 0;
			if ((cap_pk[0] & 1) != cap_b) {
				if (cap_moved)
					cap_push(cap_b ? NUG_DRAG : NUG_MOVE);
				cap_moved = 0;
				cap_b = cap_pk[0] & 1;
				cap_push(cap_b ? NUG_DOWN : NUG_UP);
			}
			if (!nb)
				nb = cap_blanks();
			cap_x += cap_accel((signed char)cap_pk[1], nb);
			cap_y -= cap_accel((signed char)cap_pk[2], nb);
			cap_clamp();
			cap_moved = 1;
		}
		if (n < (int)sizeof(b))
			break;
	}
	if (cap_moved)
		cap_push(cap_b ? NUG_DRAG : NUG_MOVE);
	cap_moved = 0;
}

static void cap_send(int win, int on)
{
	short f[3] = { on, cap_x, cap_y };

	msg(NP_CAPTURE, win, f, on ? 1 : 3, NULL, 0);
	nug_show();
}

void nug_capture(int win, int on)
{
	if (on) {
		if (cap_win == win || !nug_direct(win))
			return;
		if (cap_fd < 0)
			cap_fd = open("/dev/input/mice", O_RDONLY | O_NONBLOCK);
		if (cap_fd < 0)
			return;
		cap_want = win;
		if (ptr_win == win) {	/* (read here at once, from where the desktop last
					 * had it, the button as it was: its answer comes a
					 * moment later -- a card dragged jumped meanwhile) */
			cap_drain();
			cap_win = win;
			cap_x = ptr_x, cap_y = ptr_y, cap_b = ptr_b;
			if (skc && skc->on) {	/* (where the pointer is now, the kernel's:
						 * the moves since the press -- the desktop's
						 * word of it a moment late -- not dropped, a
						 * card dragged left behind them, under where
						 * the pointer had gone) */
				cap_x = skc->x - dr[win].x, cap_y = skc->y - dr[win].y;
				cap_clamp();
			}
			cap_n = cap_moved = cap_qn = 0;
			cap_early = cap_own = 1;
		}
		cap_send(win, 1);
		return;
	}
	cap_want = 0;
	if (cap_win == win) {
		cap_send(win, 0);
		cap_win = 0;
		cap_qn = 0;
	}
}

int nug_captured(int win) { return win && cap_win == win; }

int nug_button(void)
{
	unsigned long v;

	if (!vbl_count(&v) || !kms)
		return -1;
	return kms[2] & 1;
}

/* (asleep till then -- macplusfb's MACPLUSFB_WAITVBL: a look in a loop
 * till the count moved kept the processor, and the desktop, woken by the
 * mouse or by what we'd asked it, waited a scheduler's slice, 100 ms here,
 * for it: a card dragged in Solitaire moved only then. Its file kept open:
 * closed, it would end game mode) */
#define MACPLUSFB_WAITVBL_	_IOW('F', 0x93, unsigned long)

int nug_blank(void)
{
	static int bfd = -2;
	unsigned long v, w;

	if (!vbl_count(&v))
		return 0;
	if (bfd == -2)
		bfd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
	if (bfd >= 0 && ioctl(bfd, MACPLUSFB_WAITVBL_, v) == 0) {
		vbl_count(&w);
		if (w != v)
			return 1;
	}
	do
		vbl_count(&w);
	while (w == v);
	return 1;
}

int nug_mouse(int *dx, int *dy, int *down, int *presses)
{
	static long lx, ly, lb;
	static int started;
	unsigned long v;
	long x, y, b, c;

	*dx = *dy = *down = *presses = 0;
	if (!vbl_count(&v) || !kms)
		return 0;
	x = kms[0], y = kms[1], b = kms[2];
	if (!started) {
		started = 1;
		lx = x, ly = y, lb = b;
		*down = b & 1;
		return 1;
	}
	*dx = (int)(x - lx), *dy = (int)(y - ly);
	c = (b >> 1) - (lb >> 1);		/* (its changes since: down and up in turn) */
	if (c < 0)
		c = 0;
	*presses = (int)(lb & 1 ? c >> 1 : (c + 1) >> 1);
	*down = b & 1;
	lx = x, ly = y, lb = b;
	return 1;
}

int nug_pointer(int win, int *x, int *y)
{
	if (!skc || !skc->on || !nug_direct(win))
		return 0;
	*x = skc->x - dr[win].x;
	*y = skc->y - dr[win].y;
	return 1;
}

/*
 * Game mode, while the screen's ours: the system's tick half as often
 * (macplusfb's MACPLUSFB_GAME) -- some 5% more of the machine for the app.
 * Over when it's given back, or the app's gone (the kernel's, as the
 * screen's file closes).
 */
#define MACPLUSFB_GAME	_IOW('F', 0x94, int)
static int game_fd = -1;

static void game_mode(int on)
{
	if (on && game_fd < 0 && (game_fd = open("/dev/fb0", O_RDWR | O_CLOEXEC)) >= 0)
		ioctl(game_fd, MACPLUSFB_GAME, on);
	else if (!on && game_fd >= 0) {
		ioctl(game_fd, MACPLUSFB_GAME, 0);
		close(game_fd);
		game_fd = -1;
	}
}

/* (a game in a window, its mouse read here: the tick half as often meanwhile
 * as in full screen, the mouse's moves still every blank -- 2 to the
 * kernel. Not over a full screen's own) */
void nug_game(int on)
{
	unsigned long v;

	if (on && game_fd < 0)
		game_mode(cap_win && vbl_count(&v) && kms ? 3 : 2);	/* (3: none of the
								 * mouse's moves to the input
								 * layer: read from kms -- only
								 * with the mouse ours, else the
								 * desktop's pointer froze) */
	else if (!on && game_fd >= 0)
		game_mode(0);
}

/*
 * The whole screen, the app's (on), or given back: 1 if it's ours now. It
 * waits for the desktop's answer (NE_FULL), the events before it kept.
 */
int nug_fullscreen(int on)
{
	short f[1] = { on ? 1 : 0 };

	msg(NP_FULL, 0, f, 1, NULL, 0);
	nug_show();
	if (!on) {
		game_mode(0);
		return 0;
	}
	for (;;) {
		int p = 0, n;

		while (p + 4 <= nin) {
			int len = in[p] << 8 | in[p + 1];

			if (len < 4 || len > NP_MAX) {	/* (lost our place) */
				nin = 0;
				return 0;
			}
			if (p + len > nin)
				break;
			if (in[p + 2] == NE_FULL) {
				int r = len >= 6 ? field(in + p, 0) : 0;

				memmove(in + p, in + p + len, nin - p - len);
				nin -= len;
				game_mode(r);
				return r;
			}
			p += len;
		}
		if (gone || nin == NP_MAX)
			return 0;
		n = rd(0);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			gone = 1;
			return 0;
		}
		nin += n;
	}
}

/* NE_CAPTURE: given (from x, y), or not, or taken back */
static void cap_answer(int win, int on, int x, int y)
{
	if (!on) {			/* (not given, or taken back) */
		if (cap_win == win)
			cap_win = 0, cap_qn = 0;
		cap_early = cap_own = 0;
		return;
	}
	if (cap_want != win) {		/* (not wanted by now: back at once -- the
					 * pointer where we had it, if we'd read it) */
		if (!cap_own)
			cap_x = x, cap_y = y;
		cap_win = cap_early = cap_own = 0;
		cap_send(win, 0);
		return;
	}
	if (cap_early && cap_win == win) {	/* (read here already: as we have it) */
		cap_early = cap_own = 0;
		return;
	}
	cap_drain();			/* (the reports before it) */
	cap_win = win;
	cap_x = x, cap_y = y;
	cap_b = ptr_b;			/* (the button as it is: down, a drag's -- 0 made
					 * its next report a second press) */
	cap_n = cap_moved = cap_qn = 0;
}

/* 1: another event's waiting (a whole message here, or more to read): a
 * drag can be passed over for the next, as a slow app keeps up */
int nug_queued(void)
{
	int n;

	if (nin >= 4 && nin >= (in[0] << 8 | in[1]))
		return 1;
	if (cap_qn)
		return 1;
	if (nin >= NP_MAX)
		return 0;
	n = rd(1);			/* (what's there, read now: kept) */
	if (n > 0)
		nin += n;
	else if (n == 0)
		gone = 1;
	return n > 0;
}

/* ---- Help and About: nug_help's menu, and a window of ours for each ---- */

static const char *help_text, *about_text;
static char help_name[40], about_dflt[80];
static const char *info_text;		/* (the one open: help's, or about's) */
static int help_win, help_w, help_h, help_bx, help_by;
static int help_gap = 2;		/* (between lines: 0 for a long text, to fit) */
#define HELP_BW	64

void nug_help(const char *name, const char *text)
{
	char l[40];

	help_text = text;
	strncpy(help_name, name, 30);
	help_name[30] = 0;
	if (help_menu < 0)
		help_menu = nug_menu("Help");
	strcpy(l, help_name);
	strcat(l, " Help...");
	nug_item(help_menu, l, NUG_MHELP, 0);
}

void nug_about(const char *text) { about_text = text; }

static void help_draw(void)
{
	const char *p = info_text, *q;
	int fh = nug_font_h(NUG_SYSTEM), y = 12, first = 1;

	nug_fill(help_win, 0, 0, help_w, help_h, NUG_WHITE);
	for (; *p; p = *q ? q + 1 : q, first = 0) {
		q = strchr(p, '\n');
		if (!q)
			q = p + strlen(p);
		nug_text(help_win, 16, y, NUG_SYSTEM, NUG_TEXT_BLACK, p, q - p);
		if (first)		/* (the heading: bold) */
			nug_text(help_win, 17, y, NUG_SYSTEM, NUG_TEXT_BLACK, p, q - p);
		y += q == p ? fh / 2 + 1 : fh + help_gap;	/* (an empty line: half) */
		if (first)
			y += fh / 2;
	}
	/* OK, the default: ringed */
	nug_frame(help_win, help_bx, help_by, help_bx + HELP_BW, help_by + fh + 8);
	nug_frame(help_win, help_bx - 4, help_by - 3, help_bx + HELP_BW + 4, help_by + fh + 11);
	nug_frame(help_win, help_bx - 3, help_by - 2, help_bx + HELP_BW + 3, help_by + fh + 10);
	nug_text(help_win, help_bx + (HELP_BW - nug_text_w(NUG_SYSTEM, "OK", 2)) / 2, help_by + 4,
		 NUG_SYSTEM, NUG_TEXT_BLACK, "OK", 2);
}

static void help_close(void)
{
	nug_close(help_win);
	help_win = 0;
}

/* the window, sized to the text; drawn when the desktop exposes it (once:
 * drawn here too, it came twice) */
static void info_open(const char *title, const char *text)
{
	const char *p, *q;
	int fh = nug_font_h(NUG_SYSTEM), w, h, t;

	if (help_win)
		help_close();
	if (!text)
		return;
	info_text = text;
	/* (measured with the usual space between lines; again with none if
	 * that's taller than the screen, OK and all) */
	for (help_gap = 2;; help_gap = 0) {
		w = 200, h = 12 + fh / 2;
		for (p = text; *p; p = *q ? q + 1 : q) {
			q = strchr(p, '\n');
			if (!q)
				q = p + strlen(p);
			if ((t = nug_text_w(NUG_SYSTEM, p, q - p) + 1) > w)
				w = t;
			h += q == p ? fh / 2 + 1 : fh + help_gap;
		}
		if (!help_gap || h + 10 + fh + 22 <= nug_screen_h - 48)
			break;
	}
	help_w = w + 32;
	help_bx = help_w - 16 - HELP_BW;
	help_by = h + 10;
	help_h = help_by + fh + 8 + 14;
	if ((help_win = nug_window(help_w, help_h, NUG_REDRAWS, title)) < 0)
		help_win = 0;
}

static void help_open(void)
{
	char title[48];

	strcpy(title, help_name);
	strcat(title, " Help");
	info_open(title, help_text);
}

static void about_open(void)
{
	char title[48] = "About ";

	strcat(title, about_name);
	if (!about_text) {
		strcpy(about_dflt, about_name);
		strcat(about_dflt, "\nAn app for Nugget Linux.");
	}
	info_open(title, about_text ? about_text : about_dflt);
}

/* 1: the window's (taken care of here, not the app's) */
static int help_event(struct nug_event *e)
{
	if (e->type == NUG_MENU) {
		if (e->x == NUG_MHELP)
			help_open();	/* (and the app's: a game pauses) */
		else if (e->x == NUG_MABOUT)
			about_open();
		return 0;
	}
	if (!help_win || e->win != help_win)
		return 0;
	switch (e->type) {
	case NUG_EXPOSE:
		nug_clip(help_win, e->x, e->y, e->x1, e->y1);
		help_draw();
		nug_clip_off();
		break;
	case NUG_DOWN:
		if (e->x >= help_bx && e->x < help_bx + HELP_BW && e->y >= help_by &&
		    e->y < help_by + nug_font_h(NUG_SYSTEM) + 8)
			help_close();
		break;
	case NUG_KEY:
		if (e->n >= 1 && (e->key[0] == '\r' || e->key[0] == '\n' || e->key[0] == ' ' ||
				  (e->key[0] == 033 && e->n == 1)))
			help_close();
		break;
	case NUG_CLOSED:
		help_win = 0;
		break;
	}
	return 1;
}

/* (before a wait of the app's own -- nugnx's select: what nug_event does
 * before it waits) the pointer back where it was taken off for drawing
 * on the screen, the drawing sent */
void nug_wait_ready(void)
{
	if (p_dirty) {
		short f[1] = { 3 };

		msg(NP_SYNC, 0, f, 1, NULL, 0);
		p_dirty = 0;
		p_wait++;
	}
	ptr_on();
	nug_show();
}

int nug_event(struct nug_event *e, int timeout_ms)
{
	for (;;) {
		int n;

		while (parse(e))
			if (e->type >= 0 && !help_event(e))
				return 1;
		if (cap_qn) {			/* (the mouse, read here: nug_capture) */
			*e = cap_q[0];
			memmove(cap_q, cap_q + 1, --cap_qn * sizeof(cap_q[0]));
			return 1;
		}
		if ((ntpend || tpend_full) && !t6_out) {	/* (the text pending: told when drawn) */
			short f6[1] = { 6 };

			msg(NP_SYNC, 0, f6, 1, NULL, 0);
			t6_out = 1;
			tseq_sent = tseq;
		}
		if (p_dirty) {			/* (told when the desktop's drawn it) */
			short f[1] = { 3 };

			msg(NP_SYNC, 0, f, 1, NULL, 0);
			p_dirty = 0;
			p_wait++;
		}
		ptr_on();
		nug_show();
		if (gone)
			return -1;
		/* (no timeout: the read itself waits -- a select or poll first
		 * is another system call each time; with one, poll: lighter than
		 * select. A round trip on the Lisa: 42 ms through select, 37
		 * through poll, 33 through a read alone, lisa/test/rtt.sh) */
		if (timeout_ms == 0) {		/* (a look: the read alone -- once a
						 * blank at most, each: a game's frame
						 * looked again and again, after each
						 * move, a system call each time, some
						 * 0.3 ms; the mouse's moves come at the
						 * blank, the desktop's answers keep) */
			static unsigned long cap_seen = ~0UL;
			unsigned long v;
			int have = vbl_count(&v);

			if (!have || v != cap_seen) {
				cap_seen = v;
				cap_read();
				if (cap_qn)
					continue;
			}
			if (have && v - rd_v < (cap_win ? 4 : 1)) {	/* (a game reading the
									 * mouse here: its keys
									 * a few blanks late) */
				e->type = NUG_NONE;
				return 0;
			}
			rd_v = v;
			n = rd(1);
			if (n == -2) {
				e->type = NUG_NONE;
				return 0;
			}
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0) {
				gone = 1;
				return -1;
			}
			nin += n;
			continue;
		}
		if (timeout_ms > 0 || cap_win) {	/* (the mouse too, when it's ours) */
			struct pollfd p[2] = { { NP_FROM, POLLIN, 0 }, { cap_fd, POLLIN, 0 } };

			n = poll(p, cap_win ? 2 : 1, timeout_ms);
			if (n < 0 && errno == EINTR)
				continue;
			if (n == 0) {
				e->type = NUG_NONE;
				return 0;
			}
			if (cap_win && (p[1].revents & POLLIN)) {
				if (kms) {	/* (the moves read from the kernel's totals:
						 * what the device has, dropped -- left there,
						 * it was ready for good, and the poll came
						 * back at once, round and round, the machine
						 * all ours while a card was dragged) */
					unsigned char b[48];

					while (read(cap_fd, b, sizeof(b)) == (int)sizeof(b))
						;
				}
				cap_read();
				if (!(p[0].revents & POLLIN))
					continue;
			}
		}
		/* (after a poll's yes, as the pipe is: something's there) */
		n = rd(timeout_ms > 0 || cap_win ? nb_on : 0);
		if (n == -2)			/* (nothing after all) */
			continue;
		if (n <= 0 && !(n < 0 && errno == EINTR)) {
			gone = 1;
			return -1;
		}
		if (n > 0)
			nin += n;
	}
}

/*
 * A request for the desktop's disk helper: k gets each line of the answer
 * (a listing's "e" lines, then the last). It waits; the desktop's other
 * messages meanwhile stay, in order, for nug_event. 0, or -1 if the
 * desktop's gone.
 */
int nug_disk(const char *req, void (*k)(const char *line, void *ctx), void *ctx)
{
	msg(NP_DISK, 0, NULL, 0, req, strlen(req));
	nug_show();
	for (;;) {
		int p = 0, n;

		while (p + 4 <= nin) {
			int len = in[p] << 8 | in[p + 1];

			if (len < 4 || len > NP_MAX) {	/* (lost our place) */
				nin = 0;
				return -1;
			}
			if (p + len > nin)
				break;
			if (in[p + 2] == NE_DISK) {
				char line[256];
				int l = len - 4 < 255 ? len - 4 : 255;

				memcpy(line, in + p + 4, l);
				line[l] = 0;
				memmove(in + p, in + p + len, nin - p - len);
				nin -= len;
				if (k)
					k(line, ctx);
				if (line[0] != 'e')
					return 0;
				continue;
			}
			p += len;
		}
		if (gone || nin == NP_MAX)
			return -1;
		n = rd(0);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			gone = 1;
			return -1;
		}
		nin += n;
	}
}

/* NE_DONE code: waited for, the others meanwhile kept, in order */
static void wait_done(int code)
{
	for (;;) {
		int p = 0, n;

		while (p + 4 <= nin) {
			int len = in[p] << 8 | in[p + 1];

			if (len < 4 || len > NP_MAX) {
				nin = 0;
				return;
			}
			if (p + len > nin)
				break;
			if (in[p + 2] == NE_DONE && len >= 6 && (in[p + 4] << 8 | in[p + 5]) == code) {
				memmove(in + p, in + p + len, nin - p - len);
				nin -= len;
				return;
			}
			p += len;
		}
		if (gone || nin == NP_MAX)
			return;
		n = rd(0);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			gone = 1;
			return;
		}
		nin += n;
	}
}

void nug_restart(int into)
{
	short f[1] = { into };

	msg(NP_RESTART, 0, f, 1, NULL, 0);
	nug_show();
}

void nug_room(void)
{
	short f[1] = { 4 };

	msg(NP_ROOM, 0, NULL, 0, NULL, 0);
	msg(NP_SYNC, 0, f, 1, NULL, 0);	/* (NE_DONE 4 once it's done) */
	nug_show();
	wait_done(4);
}

int nug_init(void)
{
	struct nug_event e;

	if (fcntl(NP_FROM, F_GETFD) < 0 || fcntl(NP_TO, F_GETFD) < 0)
		return -1;
	if (!in) {
		void *p = mmap(NULL, NP_MAX + OUTSZ, PROT_READ | PROT_WRITE,
			       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

		if (p == MAP_FAILED)
			return -1;
		in = p;
		out = in + NP_MAX;
	}
	/* the hello first (nugdesk sends it as it starts us) */
	while (!count) {
		int n;

		if (parse(&e))
			continue;
		n = rd(0);
		if (n <= 0)
			return -1;
		nin += n;
	}
	{
		short f[1] = { NPC_PRESENT };

		msg(NP_CAPS, 0, f, 1, NULL, 0);	/* (every update ends with NP_PRESENT) */
	}
	nm_defaults();			/* (File and Edit: sent with what's next) */
	return 0;
}

int nug_window(int w, int h, int flags, const char *title)
{
	short f[3];
	int i;

	for (i = 1; i <= NP_MAXWIN && used[i]; i++)
		;
	if (i > NP_MAXWIN)
		return -1;
	used[i] = 1;
	dr[i].noptr = (flags & NUG_NOPOINTER) != 0;
	dr[i].moves = (flags & NUG_MOVES) != 0;
	wb[i].x = wb[i].y = NUG_POS_AUTO;
	wb[i].w = w;
	wb[i].h = h;
	f[0] = w;
	f[1] = h;
	f[2] = flags;
	msg(NP_OPEN, i, f, 3, title, strlen(title));
	return i;
}

int nug_window_at(int x, int y, int w, int h, int flags, const char *title)
{
	short f[5];
	int i;

	for (i = 1; i <= NP_MAXWIN && used[i]; i++)
		;
	if (i > NP_MAXWIN)
		return -1;
	used[i] = 1;
	dr[i].noptr = (flags & NUG_NOPOINTER) != 0;
	dr[i].moves = (flags & NUG_MOVES) != 0;
	wb[i].x = x;
	wb[i].y = y;
	wb[i].w = w;
	wb[i].h = h;
	f[0] = x;
	f[1] = y;
	f[2] = w;
	f[3] = h;
	f[4] = flags;
	msg(NP_OPEN_AT, i, f, 5, title, strlen(title));
	return i;
}

void nug_set_bounds(int win, int x, int y, int w, int h)
{
	short f[4] = { x, y, w, h };

	if (win < 1 || win > NP_MAXWIN)
		return;
	msg(NP_BOUNDS, win, f, 4, NULL, 0);
}

void nug_pointer_areas(int win, const short *a, int n)
{
	if (n > (NP_MAX - 4) / 10)
		n = (NP_MAX - 4) / 10;	/* (the most a message holds) */
	msg(NP_HOT, win, a, 5 * (n > 0 ? n : 0), NULL, 0);
}

void nug_title(int win, const char *title)
{
	msg(NP_TITLE, win, NULL, 0, title, strlen(title));
}

void nug_min_size(int win, int w, int h)
{
	short f[2] = { w, h };

	msg(NP_MINSIZE, win, f, 2, NULL, 0);
}

void nug_close(int win)
{
	if (win < 1 || win > NP_MAXWIN)
		return;
	used[win] = 0;
	if (win == p_win) {
		ptr_off();
		p_win = 0;
	}
	dr[win].on = 0;
	msg(NP_CLOSE, win, NULL, 0, NULL, 0);
}

/*
 * The clip (nug_clip): drawing outside it isn't sent -- a part drawn
 * again (an expose's) costs that part's commands, not the window's. Fills
 * are cut to it (a window's white wipe would else wipe what isn't drawn
 * again); text, frames and bitmaps that meet it are sent whole.
 */
static int clip_on, cwin, cx0, cy0, cx1, cy1;

void nug_clip(int win, int x0, int y0, int x1, int y1)
{
	short f[4] = { x0, y0, x1, y1 };

	clip_on = 1;
	cwin = win;
	cx0 = x0;
	cy0 = y0;
	cx1 = x1;
	cy1 = y1;
	/* Tell the desktop too: it clips every command to the box and only
	 * recomposes/redraws that part of the screen. */
	msg(NP_CLIP, win, f, 4, NULL, 0);
}

void nug_clip_off(void)
{
	clip_on = 0;
	msg(NP_CLIP, 0, NULL, 0, NULL, 0);
}

static int outside(int win, int x0, int y0, int x1, int y1)
{
	return clip_on && win == cwin && (x1 <= cx0 || x0 >= cx1 || y1 <= cy0 || y0 >= cy1);
}

/* (a fill cut to the clip: 0 if nothing's left) */
/*
 * Leased, fills and bitmaps go to the screen at once, while text and
 * scrolls go through the desktop, a moment later: a fill over text not yet
 * drawn went first, and the text landed on top of what replaced it (two
 * button labels on one button). So what's sent is noted till the desktop
 * says it's drawn (NP_SYNC 6, sent as nug_event waits), and a fill over any
 * of it first waits for that (NP_SYNC 7: a round trip, only then).
 */

static void pend_note(int win, int x0, int y0, int x1, int y1)
{
	if (!nug_direct(win))
		return;
	tseq++;
	if (ntpend == NPEND) {
		tpend_full = 1;
		return;
	}
	tpend[ntpend].win = win;
	tpend[ntpend].x0 = x0, tpend[ntpend].y0 = y0;
	tpend[ntpend].x1 = x1, tpend[ntpend].y1 = y1;
	ntpend++;
}

static void pend_clear(void)
{
	ntpend = 0;
	tpend_full = 0;
}

/* a direct drawing at x0, y0 to x1, y1: after what's pending under it */
static void pend_wait(int win, int x0, int y0, int x1, int y1)
{
	int i, hit = tpend_full;
	short f[1] = { 7 };

	for (i = 0; i < ntpend && !hit; i++)
		hit = tpend[i].win == win && x0 < tpend[i].x1 && tpend[i].x0 < x1 &&
		      y0 < tpend[i].y1 && tpend[i].y0 < y1;
	if (!hit)
		return;
	msg(NP_SYNC, 0, f, 1, NULL, 0);
	nug_show();
	wait_done(7);
	pend_clear();
}

static int cut(int win, int *x0, int *y0, int *x1, int *y1)
{
	if (clip_on && win == cwin) {
		*x0 = max_(*x0, cx0);
		*y0 = max_(*y0, cy0);
		*x1 = min_(*x1, cx1);
		*y1 = min_(*y1, cy1);
	}
	return *x0 < *x1 && *y0 < *y1;
}

static void direct_answer(int win, int how)
{
	short f[1] = { how };

	msg(NP_DIRECT, win, f, 1, NULL, 0);
	nug_show();
}

/* (x0..x1, y0..y1 in the window's terms) cut to its content, made the
 * screen's: 0 if nothing's left */
static int scr_cut(int win, int *x0, int *y0, int *x1, int *y1)
{
	*x0 = max_(*x0, 0) + dr[win].x;
	*y0 = max_(*y0, 0) + dr[win].y;
	*x1 = min_(*x1, dr[win].w) + dr[win].x;
	*y1 = min_(*y1, dr[win].h) + dr[win].y;
	return *x0 < *x1 && *y0 < *y1;
}

/* Direct framebuffer 68000/68020 ASM primitives (draw68000.S & draw_direct68k.S) */
extern void fill_rows(unsigned char *p, long stride, long h, long longs,
		      long m0, long m1, const unsigned long *tab, long how);
extern void text_row(unsigned char *row, const unsigned short *const *gp,
		     const unsigned char *wid, long n, long nb, long r2, long white);
extern void mono6x13_cells_asm(unsigned char *dst, long stride,
			       const unsigned char *font, const char *s,
			       long n, long bitoff, long inv);
extern void blit_1bpp_shift_asm(unsigned char *dst, long dstride,
				const unsigned short *src, long sstride_w,
				long w, long h, long bitoff);
extern void scroll_fb_rect_asm(unsigned char *fb, long stride,
			       long b0, long b1, long m0, long m1,
			       long r0, long r1, long dy);

/* pat: NUG_WHITE ... NUG_DIM, or 5 with p (its corner at px, py: screen) */
static void scr_fill(int x0, int y0, int x1, int y1, int pat, const unsigned char *p, int px, int py)
{
	unsigned char *row = scr + y0 * scr_stride;
	int b0 = x0 >> 3, b1 = (x1 - 1) >> 3;
	unsigned char m0 = 0xff >> (x0 & 7), m1 = 0xff << (7 - ((x1 - 1) & 7));
	unsigned long tab[8];
	long how, longs = 0;
	int i, mid;

	ptr_guard(x0, y0, x1, y1);
	if (b0 == b1)
		m0 &= m1;
	for (i = 0; i < 8; i++) {
		int y = y0 + i;
		unsigned char v;

		if (pat == NUG_BLACK || pat == NUG_INVERT)
			v = 0xff;
		else if (pat == NUG_GRAY)
			v = (y & 1) ? 0x55 : 0xaa;
		else if (pat == NUG_DIM)
			v = (y & 1) ? 0x55 : 0xaa;	/* fill_rows dim: bits to KEEP (~mask) */
		else if (pat == 5) {
			unsigned char b = p[(y - py) & 7];
			int sh = px & 7;

			v = sh ? (unsigned char)(b >> sh | b << (8 - sh)) : b;
		} else
			v = 0;
		tab[i] = (unsigned long)v * 0x01010101UL;
	}
	how = pat == NUG_INVERT ? 1 : pat == NUG_DIM ? 2 : 0;
	if (b1 > b0) {
		how |= 0x800;		/* last byte under m1 */
		mid = b1 - b0 - 1;
		if (mid > 0) {
			if (((long)(row + b0 + 1)) & 1) {
				how |= 0x100;	/* leading odd byte */
				mid--;
			}
			longs = mid >> 2;
			if (mid & 2)
				how |= 0x200;	/* trailing word */
			if (mid & 1)
				how |= 0x400;	/* trailing byte */
		}
	}
	fill_rows(row + b0, scr_stride, y1 - y0, longs, m0, m1, tab, how);
}

void nug_fill(int win, int x0, int y0, int x1, int y1, int pat)
{
	short f[5];

	if (!cut(win, &x0, &y0, &x1, &y1))
		return;
	if (nug_direct(win)) {
		pend_wait(win, x0, y0, x1, y1);
		if (scr_cut(win, &x0, &y0, &x1, &y1))
			scr_fill(x0, y0, x1, y1, pat, NULL, 0, 0);
		return;
	}
	f[0] = x0;
	f[1] = y0;
	f[2] = x1;
	f[3] = y1;
	f[4] = pat;
	msg(NP_FILL, win, f, 5, NULL, 0);
}

void nug_fill_pat(int win, int x0, int y0, int x1, int y1, const unsigned char pat[8])
{
	int ox = x0, oy = y0, dx, dy, i;
	unsigned char p[8];
	short f[5];

	if (!cut(win, &x0, &y0, &x1, &y1))
		return;
	if (nug_direct(win)) {		/* (its corner where it was: the screen's) */
		pend_wait(win, x0, y0, x1, y1);
		int px = ox + dr[win].x, py = oy + dr[win].y;

		if (scr_cut(win, &x0, &y0, &x1, &y1))
			scr_fill(x0, y0, x1, y1, 5, pat, px, py);
		return;
	}
	/* (cut: the pattern turned to start where the fill now does) */
	dx = (x0 - ox) & 7;
	dy = (y0 - oy) & 7;
	for (i = 0; i < 8; i++) {
		unsigned char b = pat[(i + dy) & 7];

		p[i] = dx ? (unsigned char)(b << dx | b >> (8 - dx)) : b;
	}
	f[0] = x0;
	f[1] = y0;
	f[2] = x1;
	f[3] = y1;
	f[4] = 5;			/* (5: the pattern that follows) */
	msg(NP_FILL, win, f, 5, p, 8);
}

void nug_frame(int win, int x0, int y0, int x1, int y1)
{
	short f[4] = { x0, y0, x1, y1 };

	if (x0 >= x1 || y0 >= y1 || outside(win, x0, y0, x1, y1))
		return;
	if (nug_direct(win)) {		/* (as the desktop: four lines) */
		pend_wait(win, x0, y0, x1, y1);
		int s0, s1, s2, s3;

		s0 = x0, s1 = y0, s2 = x1, s3 = y0 + 1;
		if (scr_cut(win, &s0, &s1, &s2, &s3))
			scr_fill(s0, s1, s2, s3, NUG_BLACK, NULL, 0, 0);
		s0 = x0, s1 = y1 - 1, s2 = x1, s3 = y1;
		if (scr_cut(win, &s0, &s1, &s2, &s3))
			scr_fill(s0, s1, s2, s3, NUG_BLACK, NULL, 0, 0);
		s0 = x0, s1 = y0 + 1, s2 = x0 + 1, s3 = y1 - 1;
		if (scr_cut(win, &s0, &s1, &s2, &s3))
			scr_fill(s0, s1, s2, s3, NUG_BLACK, NULL, 0, 0);
		s0 = x1 - 1, s1 = y0 + 1, s2 = x1, s3 = y1 - 1;
		if (scr_cut(win, &s0, &s1, &s2, &s3))
			scr_fill(s0, s1, s2, s3, NUG_BLACK, NULL, 0, 0);
		return;
	}
	msg(NP_FRAME, win, f, 4, NULL, 0);
}

#ifdef NUGAPP_DIRECT_MONO
static void scr_text_mono(int sx, int sy, int color, const char *s, int n)
{
	int r, i, clear = (color == NUG_TEXT_WHITE || color == NUG_CELLS_INVERSE);
	int x_byte = sx >> 3, nb0 = sx & 7;

	if (color == NUG_CELLS || color == NUG_CELLS_INVERSE) {
		mono6x13_cells_asm(scr + sy * scr_stride + x_byte, scr_stride,
				   font6x13, s, n, nb0, color == NUG_CELLS_INVERSE);
		return;
	}
	for (r = 0; r < 13; r++) {
		unsigned char *dst = scr + (sy + r) * scr_stride + x_byte;
		unsigned long acc = 0;
		int nb = nb0;

		for (i = 0; i < n; i++) {
			unsigned char ch = (unsigned char)s[i];
			unsigned long g = (ch >= 32 && ch < 127)
				? (unsigned long)font6x13[(ch - 32) * 13 + r] : 0;
			acc |= (g << 24) >> nb;
			nb += 6;
#ifdef __mc68020__
			if (nb >= 16) {
				unsigned short w = (unsigned short)(acc >> 16);
				if (clear)
					*(unsigned short *)dst &= (unsigned short)~w;
				else
					*(unsigned short *)dst |= w;
				dst += 2;
				acc <<= 16;
				nb -= 16;
			}
#endif
			while (nb >= 8) {
				unsigned char b = (unsigned char)(acc >> 24);
				if (clear)
					*dst++ &= (unsigned char)~b;
				else
					*dst++ |= b;
				acc <<= 8;
				nb -= 8;
			}
		}
		while (acc) {
			unsigned char b = (unsigned char)(acc >> 24);
			if (clear)
				*dst++ &= (unsigned char)~b;
			else
				*dst++ |= b;
			acc <<= 8;
		}
	}
}
#endif

#ifdef NUGAPP_DIRECT_SYS
static void scr_text_sys(int sx, int sy, int white, const char *s, int n)
{
	const unsigned short *gp[200];
	unsigned char wd[200];
	int i, r;

	if (!sys_font_ready) {
		font_load();
		sys_font_ready = 1;
	}
	for (i = 0; i < n; i++) {
		int c = (unsigned char)s[i] - CH_FIRST;

		if (c < 0 || c >= CH_COUNT)
			c = '?' - CH_FIRST;
		gp[i] = fbits[c];
		wd[i] = fwid[c];
	}
	for (r = 0; r < rf_h; r++)
		text_row(scr + (sy + r) * scr_stride + (sx >> 3),
			 gp, wd, n, sx & 7, r * 2, white);
}
#endif

void nug_text(int win, int x, int y, int font, int color, const char *s, int n)
{
	short f[4] = { x, y, font, color };

	if (n <= 0)
		return;
	if (n > 200)
		n = 200;
	if (clip_on && outside(win, x, y, x + nug_text_w(font, s, n), y + nug_font_h(font)))
		return;
#ifdef NUGAPP_DIRECT_MONO
	if (nug_direct(win) && scr && font == NUG_MONO &&
	    x >= 0 && y >= 0 && x + n * 6 <= dr[win].w && y + 13 <= dr[win].h &&
	    (!clip_on || win != cwin ||
	     (x >= cx0 && y >= cy0 && x + n * 6 <= cx1 && y + 13 <= cy1))) {
		int sx = x + dr[win].x, sy = y + dr[win].y;
		pend_wait(win, x, y, x + n * 6, y + 13);
		ptr_guard(sx, sy, sx + n * 6, sy + 13);
		scr_text_mono(sx, sy, color, s, n);
		return;
	}
#endif
#ifdef NUGAPP_DIRECT_SYS
	if (nug_direct(win) && scr && font == NUG_SYSTEM &&
	    (color == NUG_TEXT_BLACK || color == NUG_TEXT_WHITE)) {
		int tw = nug_text_w(NUG_SYSTEM, s, n);
		int fh = sys_font_ready ? rf_h : sys_h;

		/* text_row may spill up to 2px past advance on italic/kerned glyphs */
		if (x >= 0 && y >= 0 && x + tw + 2 <= dr[win].w && y + fh <= dr[win].h &&
		    (!clip_on || win != cwin ||
		     (x >= cx0 && y >= cy0 && x + tw + 2 <= cx1 && y + fh <= cy1))) {
			int sx = x + dr[win].x, sy = y + dr[win].y;

			pend_wait(win, x, y, x + tw + 2, y + fh);
			ptr_guard(sx, sy, sx + tw + 2, sy + fh);
			scr_text_sys(sx, sy, color == NUG_TEXT_WHITE, s, n);
			return;
		}
	}
#endif
	ptr_desk(win);
	pend_note(win, x, y, x + nug_text_w(font, s, n), y + nug_font_h(font));
	msg(NP_TEXT, win, f, 4, s, n);
}

/* (in strips that fit a message) */
unsigned char *nug_screen_at(int win, int x0, int y0, int x1, int y1, int *stride)
{
	if (!nug_direct(win))
		return NULL;
	lease_peek();			/* (still ours?) */
	if (!nug_direct(win) || (dr[win].x & 7))
		return NULL;
	pend_wait(win, x0, y0, x1, y1);
	ptr_guard(x0 + dr[win].x, y0 + dr[win].y, x1 + dr[win].x, y1 + dr[win].y);
	*stride = scr_stride;
	return scr + dr[win].y * scr_stride + (dr[win].x >> 3);
}

void nug_bits(int win, int x, int y, int w, int h, const unsigned short *bits, int how)
{
	nug_bits_stride(win, x, y, w, h, bits, (w + 15) / 16, how);
}

/* Styled text: fast path for plain/under/strike/Chicago-bold, and a shared 1bpp
 * scratch strip for bold/italic/2x-double/small monospace runs. */
static unsigned short ts_buf[40 * 26];	/* up to 640px wide x 26px tall */

static unsigned short expand_2x_6(unsigned char g)
{
	unsigned short out = 0;
	int b;

	for (b = 0; b < 6; b++) {
		if (g & (0x80 >> b))
			out |= (unsigned short)(0xC000u >> (b * 2));
	}
	return out;
}

void nug_text_styled(int win, int x, int y, int font, int style, const char *s, int n)
{
	int tw, fh;

	if (n <= 0 || !s)
		return;
	if (n > 100)
		n = 100;

	/* Fast path: plain, underline, strikethrough, or Chicago 12 bold */
	if (style == 0 ||
	    (style & ~(NUG_TS_UNDER | NUG_TS_STRIKE)) == 0 ||
	    (font == NUG_SYSTEM && !(style & (NUG_TS_ITALIC | NUG_TS_DOUBLE | NUG_TS_SMALL)))) {
		tw = nug_text_w(font, s, n);
		fh = nug_font_h(font);
		nug_text(win, x, y, font,
			 (font == NUG_MONO && !(style & NUG_TS_BOLD)) ? NUG_CELLS : NUG_TEXT_BLACK,
			 s, n);
		if (style & NUG_TS_BOLD)
			nug_text(win, x + 1, y, font, NUG_TEXT_BLACK, s, n);
		if (style & NUG_TS_UNDER)
			nug_fill(win, x, y + fh - 1, x + tw, y + fh, NUG_BLACK);
		if (style & NUG_TS_STRIKE)
			nug_fill(win, x, y + fh / 2, x + tw, y + fh / 2 + 1, NUG_BLACK);
		return;
	}

#ifdef NUGAPP_DIRECT_MONO
	/* 2x scaled heading (12x26 per char from 6x13 mono) */
	if (style & NUG_TS_DOUBLE) {
		int max_c = 52;
		int cn = n > max_c ? max_c : n;
		int px_w = cn * 12 + 2;
		int stride = (px_w + 15) / 16;
		int r, i;

		if (stride > 40)
			stride = 40;
		memset(ts_buf, 0, (size_t)stride * 26 * sizeof(unsigned short));
		for (r = 0; r < 13; r++) {
			unsigned short *row0 = ts_buf + (r * 2) * stride;
			unsigned short *row1 = ts_buf + (r * 2 + 1) * stride;
			int slant = (style & NUG_TS_ITALIC) ? (r < 4 ? 2 : (r >= 9 ? 0 : 1)) : 0;

			for (i = 0; i < cn; i++) {
				unsigned char ch = (unsigned char)s[i];
				unsigned char g = (ch >= 32 && ch < 127)
					? font6x13[(ch - 32) * 13 + r] : 0;
				unsigned short bits;
				int bx, wi, sh;

				if (!g)
					continue;
				bits = expand_2x_6(g);
				if (style & NUG_TS_BOLD)
					bits |= (unsigned short)(bits >> 1);
				bx = i * 12 + slant;
				wi = bx >> 4;
				sh = bx & 15;
				if (wi < stride) {
					row0[wi] |= (unsigned short)(bits >> sh);
					row1[wi] |= (unsigned short)(bits >> sh);
				}
				if (sh && wi + 1 < stride) {
					row0[wi + 1] |= (unsigned short)(bits << (16 - sh));
					row1[wi + 1] |= (unsigned short)(bits << (16 - sh));
				}
			}
		}
		nug_bits_stride(win, x, y, px_w, 26, ts_buf, stride, NUG_OR);
		if (style & NUG_TS_UNDER)
			nug_fill(win, x, y + 24, x + cn * 12, y + 26, NUG_BLACK);
		if (style & NUG_TS_STRIKE)
			nug_fill(win, x, y + 12, x + cn * 12, y + 14, NUG_BLACK);
		return;
	}

	/* 1x styled mono (bold, italic, small) */
	{
		static const unsigned char small_rows[11] = { 0, 1, 2, 4, 5, 6, 7, 8, 10, 11, 12 };
		int is_small = (style & NUG_TS_SMALL) != 0;
		int h = is_small ? 11 : 13;
		int yoff = is_small ? 2 : 0;
		int px_w = n * 6 + 2;
		int stride = (px_w + 15) / 16;
		int r, i;

		if (stride > 40)
			stride = 40;
		memset(ts_buf, 0, (size_t)stride * (size_t)h * sizeof(unsigned short));
		for (r = 0; r < h; r++) {
			int sr = is_small ? small_rows[r] : r;
			unsigned short *row = ts_buf + r * stride;
			int slant = (style & NUG_TS_ITALIC) ? (sr < 4 ? 2 : (sr >= 9 ? 0 : 1)) : 0;

			for (i = 0; i < n; i++) {
				unsigned char ch = (unsigned char)s[i];
				unsigned char g = (ch >= 32 && ch < 127)
					? font6x13[(ch - 32) * 13 + sr] : 0;
				unsigned short bits;
				int bx, wi, sh;

				if (!g)
					continue;
				bits = (unsigned short)((unsigned short)g << 8);
				if (style & NUG_TS_BOLD)
					bits |= (unsigned short)(bits >> 1);
				bx = i * 6 + slant;
				wi = bx >> 4;
				sh = bx & 15;
				if (wi < stride)
					row[wi] |= (unsigned short)(bits >> sh);
				if (sh && wi + 1 < stride)
					row[wi + 1] |= (unsigned short)(bits << (16 - sh));
			}
		}
		nug_bits_stride(win, x, y + yoff, px_w, h, ts_buf, stride, NUG_OR);
		tw = n * 6;
		if (style & NUG_TS_UNDER)
			nug_fill(win, x, y + 12, x + tw, y + 13, NUG_BLACK);
		if (style & NUG_TS_STRIKE)
			nug_fill(win, x, y + 6, x + tw, y + 7, NUG_BLACK);
		return;
	}
#else
	tw = nug_text_w(font, s, n);
	fh = nug_font_h(font);
	nug_text(win, x, y, font, NUG_TEXT_BLACK, s, n);
	if (style & NUG_TS_BOLD)
		nug_text(win, x + 1, y, font, NUG_TEXT_BLACK, s, n);
	if (style & NUG_TS_UNDER)
		nug_fill(win, x, y + fh - 1, x + tw, y + fh, NUG_BLACK);
	if (style & NUG_TS_STRIKE)
		nug_fill(win, x, y + fh / 2, x + tw, y + fh / 2 + 1, NUG_BLACK);
#endif
}

void nug_bits_stride(int win, int x, int y, int w, int h, const unsigned short *bits, int stride, int how)
{
	int words = (w + 15) / 16, rows, r;

	if (words <= 0 || h <= 0 || outside(win, x, y, x + w, y + h))
		return;
	if (nug_direct(win) && words * h >= 256)
		lease_peek();		/* (a big one: the lease still ours?) */
	if (nug_direct(win)) {		/* (a word of 16 at a time, cut to the window) */
		pend_wait(win, x, y, x + w, y + h);
		int r, c;

		ptr_guard(x + dr[win].x, y + dr[win].y, x + w + dr[win].x, y + h + dr[win].y);
		/* a copy that starts on a byte and is all inside: a row at a time
		 * (a game's map, a row of its cells at once) */
		if (how == NUG_COPY && !((x + dr[win].x) & 7) && !(w & 7) && x >= 0 && y >= 0 &&
		    x + w <= dr[win].w && y + h <= dr[win].h) {
			unsigned char *d = scr + (y + dr[win].y) * scr_stride + ((x + dr[win].x) >> 3);
			int nb = w >> 3, k;

			/* (a game's rows are short: the library's memcpy, for a
			 * dozen bytes, cost more than the copying -- words when
			 * both are even, as the screen and a bitmap's rows are) */
			for (r = 0; r < h; r++, d += scr_stride) {
				const unsigned char *b = (const unsigned char *)(bits + r * stride);

				if (!((long)d & 1) && !(nb & 1)) {
					unsigned short *dw = (unsigned short *)d;
					const unsigned short *bw = (const unsigned short *)b;

					/* (longs: on the 68000 any even
					 * address takes one; a dbra loop,
					 * 15 cycles a word -- C's took 30) */
					if (nb >= 4) {
						unsigned long *dl = (unsigned long *)dw;
						const unsigned long *bl = (const unsigned long *)bw;
						long n = (nb >> 2) - 1;

						__asm__ volatile ("1: move.l (%1)+,(%0)+\n\tdbra %2,1b"
								  : "+a" (dl), "+a" (bl), "+d" (n) : : "memory");
						dw = (unsigned short *)dl, bw = (const unsigned short *)bl;
					}
					if (nb & 2)
						*dw = *bw;
				} else
					for (k = 0; k < nb; k++)
						d[k] = b[k];
			}
			return;
		}
		/* any other all inside: fast 68k/68020 ASM for NUG_COPY, or general loop */
		if (x >= 0 && y >= 0 && x + w <= dr[win].w && y + h <= dr[win].h) {
			int sx = x + dr[win].x, sh = sx & 7, b;
			unsigned char *row = scr + (y + dr[win].y) * scr_stride + (sx >> 3);

			if (how == NUG_COPY) {
				blit_1bpp_shift_asm(row, scr_stride, bits, stride, w, h, sh);
				return;
			}
			for (r = 0; r < h; r++, row += scr_stride) {
				unsigned char *q = row;

				for (c = 0; c < words; c++, q += 2) {
					int n = w - 16 * c;
					unsigned int v = ((unsigned int)bits[r * stride + c] << 8) >> sh;
					unsigned int m = ((n >= 16 ? 0xffffu : (0xffffu << (16 - n)) & 0xffff) << 8) >> sh;

					if (how != NUG_COPY)
						m &= v;
					for (b = 0; b < 3; b++) {
						unsigned char bm = m >> (16 - 8 * b), bv = v >> (16 - 8 * b);

						if (!bm)
							continue;
						if (how == NUG_COPY)
							q[b] = (q[b] & ~bm) | (bv & bm);
						else if (how == NUG_OR)
							q[b] |= bm;
						else if (how == NUG_CLEAR)
							q[b] &= ~bm;
						else
							q[b] ^= bm;
					}
				}
			}
			return;
		}
		for (r = 0; r < h; r++) {
			int wy = y + r;

			if (wy < 0 || wy >= dr[win].h)
				continue;
			for (c = 0; c < words; c++) {
				int wx = x + 16 * c, n = w - 16 * c > 16 ? 16 : w - 16 * c, sx, b;
				unsigned int v, m;

				/* (the window's edge: the pixels outside it masked off) */
				m = n >= 16 ? 0xffff : (0xffff << (16 - n)) & 0xffff;
				if (wx < 0)
					m &= 0xffff >> (-wx > 16 ? 16 : -wx);
				if (wx + 16 > dr[win].w)
					m &= wx >= dr[win].w ? 0 : (0xffff << (16 - (dr[win].w - wx))) & 0xffff;
				if (!m)
					continue;
				v = bits[r * stride + c];
				sx = wx + dr[win].x;
				/* 24 bits: the first pixel at bit 23 - (sx & 7) */
				v = (v << 8) >> (sx & 7);
				m = (m << 8) >> (sx & 7);
				if (how != NUG_COPY)
					m &= v;
				for (b = 0; b < 3; b++) {
					unsigned char bm = m >> (16 - 8 * b), bv = v >> (16 - 8 * b), *q;

					if (!bm)
						continue;
					q = scr + (wy + dr[win].y) * scr_stride + (sx >> 3) + b;
					if (how == NUG_COPY)
						*q = (*q & ~bm) | (bv & bm);
					else if (how == NUG_OR)
						*q |= bm;
					else if (how == NUG_CLEAR)
						*q &= ~bm;
					else
						*q ^= bm;
				}
			}
		}
		return;
	}
	rows = (NP_MAX - 4 - 10) / (words * 2);
	if (rows < 1)
		return;			/* (wider than any screen) */
	for (r = 0; r < h; r += rows) {
		int k = h - r < rows ? h - r : rows;
		short f[5] = { x, y + r, w, k, how };

		if (stride == words)
			msg(NP_BITS, win, f, 5, bits + r * words, k * words * 2);
		else {			/* (its rows put together) */
			static unsigned short t[NP_MAX / 2];
			int i, j;

			for (i = 0; i < k; i++)
				for (j = 0; j < words; j++)
					t[i * words + j] = bits[(r + i) * stride + j];
			msg(NP_BITS, win, f, 5, t, k * words * 2);
		}
	}
}

void nug_scroll(int win, int x0, int y0, int x1, int y1, int dx, int dy)
{
	short f[6] = { x0, y0, x1, y1, dx, dy };

	/* Fast path for leased NUG_DIRECT windows: scroll /dev/fb0 directly. */
	if (nug_direct(win) && scr) {
		int sx0 = x0 < 0 ? 0 : x0;
		int sy0 = y0 < 0 ? 0 : y0;
		int sx1 = x1 > dr[win].w ? dr[win].w : x1;
		int sy1 = y1 > dr[win].h ? dr[win].h : y1;

		if (sx0 < sx1 && sy0 < sy1 && dx == 0 && dy != 0) {
			int px0 = dr[win].x + sx0, px1 = dr[win].x + sx1;
			int py0 = dr[win].y + sy0, py1 = dr[win].y + sy1;
			int b0 = px0 >> 3, b1 = (px1 - 1) >> 3;
			unsigned char m0 = 0xff >> (px0 & 7);
			unsigned char m1 = 0xff << (7 - ((px1 - 1) & 7));

			pend_wait(win, sx0, sy0, sx1, sy1);
			ptr_guard(px0, py0, px1, py1);
			scroll_fb_rect_asm(scr, scr_stride, b0, b1, m0, m1, py0, py1, dy);
			return;
		}
		if (!ntpend && !tpend_full && !(dx & 7) &&
		    ((dr[win].x + x0) & 7) == 0 && ((dr[win].x + x1) & 7) == 0 &&
		    sx0 < sx1 && sy0 < sy1 && (dx || dy)) {
			int b0 = (dr[win].x + sx0) >> 3;
			int b1 = (dr[win].x + sx1) >> 3;
			int db = dx >> 3;
			int sb0 = b0 - (db > 0 ? 0 : db);
			int sb1 = b1 - (db > 0 ? db : 0);
			int nb = sb1 - sb0;

			if (nb > 0) {
				int r, r0 = sy0 + dr[win].y, r1 = sy1 + dr[win].y;

				ptr_guard(dr[win].x + sx0, r0, dr[win].x + sx1, r1);
				if (dy > 0) {
					for (r = r1 - 1; r >= r0 + dy; r--)
						memmove(scr + r * scr_stride + sb0 + db,
							scr + (r - dy) * scr_stride + sb0, nb);
				} else if (dy < 0) {
					for (r = r0; r < r1 + dy; r++)
						memmove(scr + r * scr_stride + sb0 + db,
							scr + (r - dy) * scr_stride + sb0, nb);
				} else {
					for (r = r0; r < r1; r++)
						memmove(scr + r * scr_stride + sb0 + db,
							scr + r * scr_stride + sb0, nb);
				}
				return;
			}
		}
	}
	ptr_desk(win);
	pend_note(win, x0, y0, x1, y1);
	msg(NP_SCROLL, win, f, 6, NULL, 0);
}

void nug_hilite_span(int win, int x0, int y0, int cw, int ch, int step_y,
		     int r0, int c0, int r1, int c1, int max_cols,
		     int (*row_bounds)(int row, int *c_start, int *c_end, void *ctx),
		     void *ctx)
{
	int r;

	if (r0 > r1 || (r0 == r1 && c0 > c1)) {
		int t;
		t = r0; r0 = r1; r1 = t;
		t = c0; c0 = c1; c1 = t;
	}
	if (r0 == r1 && c0 == c1)
		return;
	for (r = r0; r <= r1; r++) {
		int lo = 0, hi = max_cols, a, b;

		if (row_bounds && !row_bounds(r, &lo, &hi, ctx))
			continue;
		a = (r == r0 && c0 > lo) ? c0 : lo;
		b = (r == r1 && c1 < hi) ? c1 : hi;
		if (a < b) {
			int ry = y0 + r * step_y;
			nug_fill(win, x0 + a * cw, ry, x0 + b * cw, ry + ch, NUG_INVERT);
		}
	}
}

void nug_beep(void) { msg(NP_BEEP, 0, NULL, 0, NULL, 0); }

/* ---- sound: notes to /dev/sound (the kernel's queue) ---- */

static int snd_fd = -2;

void nug_notes(const struct nug_note *n, int count)
{
	if (snd_fd == -2)
		snd_fd = open("/dev/sound", O_WRONLY | O_NONBLOCK);
	if (snd_fd >= 0 && count > 0)
		(void)!write(snd_fd, n, count * sizeof(*n));
}

void nug_tone(int hz, int ms)
{
	struct nug_note n = { hz, 0, ms, 180, 0 };

	nug_notes(&n, 1);
}

void nug_glide(int hz, int hz2, int ms)
{
	struct nug_note n = { hz, hz2, ms, 180, 0 };

	nug_notes(&n, 1);
}

void nug_sound_stop(void)
{
	struct nug_note n = { 0xffff, 0, 0, 0, 0 };

	nug_notes(&n, 1);
}

/* octave 4's notes, in hundredths of a hertz, from C */
static const unsigned int oct4[12] = { 26163, 27718, 29366, 31113, 32963, 34923, 36999,
				       39200, 41530, 44000, 46616, 49388 };

void nug_play(const char *t)
{
	struct nug_note n[32];
	int k = 0, tempo = 120, vol = 160, oct = 4, len = 4;

	while (*t && k < 32) {
		char c = *t++ & ~32;		/* (upper case) */
		int semi = -1, ms;

		if (c == 'T' || c == 'V') {
			int v = 0;

			while (*t >= '0' && *t <= '9')
				v = v * 10 + *t++ - '0';
			if (c == 'T' && v >= 20)
				tempo = v;
			else if (c == 'V' && v >= 1 && v <= 9)
				vol = v * 28;
			continue;
		}
		if (c >= 'A' && c <= 'G')
			semi = "\x09\x0b\x00\x02\x04\x05\x07"[c - 'A'];
		else if (c != 'R')
			continue;		/* (spaces, commas) */
		if (*t == '#')
			semi++, t++;
		else if (*t == 'b')
			semi--, t++;
		if (*t >= '0' && *t <= '8')
			oct = *t++ - '0';
		if (*t == '/') {
			int l = 0;

			t++;
			while (*t >= '0' && *t <= '9')
				l = l * 10 + *t++ - '0';
			if (l >= 1 && l <= 64)
				len = l;
		}
		ms = 240000 / tempo / len;	/* (a whole note: four beats) */
		if (*t == '.')
			ms += ms / 2, t++;
		n[k].hz2 = 0;
		n[k].ms = ms;
		n[k].vol = vol;
		n[k].flags = NUG_FADE;
		if (c == 'R')
			n[k].hz = 0;
		else {
			int o = oct;
			unsigned int h;

			if (semi < 0)
				semi += 12, o--;
			if (semi > 11)
				semi -= 12, o++;
			h = oct4[semi];
			h = o >= 4 ? h << (o - 4) : h >> (4 - o);
			n[k].hz = (h + 50) / 100;
		}
		k++;
	}
	nug_notes(n, k);
}

void nug_sync(void)
{
	msg(NP_SYNC, 0, NULL, 0, NULL, 0);
	nug_show();
}

void nug_launch(const char *name) { msg(NP_LAUNCH, 0, NULL, 0, name, strlen(name)); }

void nug_launch_arg(const char *name, const char *arg)
{
	char buf[256];
	int nl = strlen(name), al = arg ? strlen(arg) : 0;

	if (!arg || !*arg) {
		nug_launch(name);
		return;
	}
	if (nl + 1 + al >= (int)sizeof(buf))
		return;
	memcpy(buf, name, nl);
	buf[nl] = '\t';
	memcpy(buf + nl + 1, arg, al);
	msg(NP_LAUNCH, 0, NULL, 0, buf, nl + 1 + al);
}

void nug_reload(int flags)
{
	short f[1] = { (short)flags };

	msg(NP_RELOAD, 0, f, 1, NULL, 0);
	nug_show();
}

void nug_sysctl(int key, int val)
{
	short f[2] = { (short)key, (short)val };

	msg(NP_SYSCTL, 0, f, 2, NULL, 0);
	nug_show();
}

void nug_modal(int win, int on, int dither)
{
	short f[2] = { (short)(on ? 1 : 0), (short)(dither ? 1 : 0) };

	msg(NP_MODAL, win, f, 2, NULL, 0);
	nug_show();
}

void nug_busy(int win, int flags)
{
	short f[1] = { (short)flags };

	msg(NP_BUSY, win, f, 1, NULL, 0);
	nug_show();
}

unsigned char nug_desk_pat[8] = { 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 };

void nug_desk_pattern(const unsigned char pat[8], int save)
{
	short f[1] = { save };

	memcpy(nug_desk_pat, pat, 8);
	msg(NP_DESKPAT, 0, f, 1, pat, 8);
}

int nug_font_h(int font) { return font == NUG_MONO ? mono_h : sys_h; }
int nug_font_ascent(int font) { return font == NUG_MONO ? mono_h - 3 : sys_asc; }

int nug_text_w(int font, const char *s, int n)
{
	int w = 0;

	if (font == NUG_MONO)
		return n * mono_w;
	for (; n-- > 0 && *s; s++) {
		int c = (unsigned char)*s - first;

		w += c >= 0 && c < count ? widths[c] : widths['?' - first];
	}
	return w;
}

int nug_text_fit(int font, const char *s, int n, int max_w)
{
	int w = 0, i;

	if (n <= 0 || max_w <= 0)
		return 0;
	if (font == NUG_MONO) {
		int fit = max_w / mono_w;

		return fit < n ? fit : n;
	}
	for (i = 0; i < n && s[i]; i++) {
		int c = (unsigned char)s[i] - first;
		int cw = c >= 0 && c < count ? widths[c] : widths['?' - first];

		if (w + cw > max_w)
			break;
		w += cw;
	}
	return i;
}

/* (the text boxes' editing: every app has it) */
#include "nugfield.c"
