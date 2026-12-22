/*
 * NugIRC: an IRC client for the Nugget Linux desktop (the SDK's, nugapp.h).
 *
 * A window: a status line (the channel, the network, your nickname), the
 * talk with its scroll bar, the channel's users at the right (a click: a
 * private talk) with theirs, and a line to type in, the size box at its
 * end. Up to three windows (File > New Window), each showing a channel of
 * its own. The Servers menu has ten servers of your own (Settings) and
 * Custom...; the Channel menu has Find Channels (a window of its own: the
 * busiest, or a search, a click to join) and what's open, Command-1 to 9.
 * What's typed goes to the channel in front, or is a command: /join /part
 * /msg /me /nick /topic /names /list /query /close /server /quit /ns /cs
 * /whois /away /raw.
 *
 * Settings (kept on the apps disk, NugPrefs:IRC): your nickname and a
 * second one, a real name, a quit message, times on lines, joins and
 * quits shown, a beep when your nickname's said, connecting again when
 * the line drops, the last server at start, and the servers: each a
 * name, an address and port, a server password (a bouncer's), a NickServ
 * password (SASL where the server has it, else IDENTIFY; GHOST if your
 * nickname's taken) and channels to join.
 *
 * Drawing: the fixed font's cells, painted whole (NUG_CELLS). Lines that
 * come in are kept, and drawn together before the app waits again: the
 * talk moved up once for them all (nug_scroll), and only the rows that
 * came in drawn. Each change is one batch, so nothing flashes.
 */
#define _GNU_SOURCE		/* (strcasestr) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "nugapp.h"

#define MX	4		/* the left margin */
#define SBW	16		/* a scroll bar's width */
#define MAXC	128		/* cells across, the most */
#define UCOLS	15		/* the users' column */
#define MAXV	3		/* talk windows */
#define MAXB	12		/* the server's, and channels and talks */
#define MAXL	200		/* lines kept a buffer */
#define MAXMEM	2000		/* users kept a channel */
#define INMAX	400
#define NSRV	10		/* the Servers menu's */
#define MINW	260
#define MINH	124

static int FW = 6, FH = 13, SFH = 12;

static long long now_ms(void)
{
	struct timeval tv;

	gettimeofday(&tv, NULL);
	return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static int is_chan(const char *s)
{
	return s[0] == '#' || s[0] == '&';
}

/* ---- settings ---- */

struct srv {
	char name[24], host[64], port[6], pass[40], ns[40], join[256];
};

static struct cfg {
	char nick[32], alt[32], real[48], quit[80];
	int stamps, joins, beep, again, start, users;
	struct srv s[NSRV];
} cfg;

static const struct srv def_srv[] = {
	{ "Libera.Chat", "irc.libera.chat", "6667", "", "", "" },
	{ "OFTC", "irc.oftc.net", "6667", "", "", "" },
	{ "EFnet", "irc.efnet.org", "6667", "", "", "" },
	{ "Undernet", "irc.undernet.org", "6667", "", "", "" },
	{ "IRCnet", "open.ircnet.net", "6667", "", "", "" },
	{ "Rizon", "irc.rizon.net", "6667", "", "", "" },
};

static char last_serv[80], custom[80];
static int pref_w, pref_h;		/* (the window's size, kept) */

/* ---- buffers: the server's (0), channels, private talks ---- */

struct line {
	char *s;
	short nr, nw;		/* its rows, at nw cells across */
	char hl;		/* (your nickname in it: drawn inverted) */
};

struct buf {
	char name[48];
	char topic[160];	/* (a channel's) */
	struct line ln[MAXL];
	int n, head;		/* lines, the oldest's slot */
	int unread;		/* 1, 2: your nickname said */
	char **mem;		/* its users ("@nick", "+nick", "nick") */
	int nmem, cmem;
	int names_done;		/* (a 366 came: the next 353 starts again) */
	int mdirty;		/* (to sort) */
	int tot_rows, tot_w;	/* cached total_rows() at tot_w columns */
};
static struct buf bufs[MAXB];
static int nbufs = 1;

/* ---- the windows that show them ---- */

struct view {
	int win, W, H;
	int rows, tcols, ucols, icols;	/* (ucols 0: no users' column) */
	int ty0, iny, tsx, ux, usx;	/* the talk's top, the input's; x's */
	int cur, sb, mtop;		/* the buffer; rows back; the first user */
	int pend, full;			/* rows come in, not drawn; all of it */
	int udirty, sdirty, tdirty, idirty;	/* users, status, topic, input: to draw */
	int thumb;			/* the talk's thumb as drawn (-2: none yet) */
	char title[48];
	char in[INMAX + 1];
	struct nf f;			/* the line typed (nugfield.h) */
	char shown[MAXC];		/* the input row as drawn, */
	unsigned char shinv[MAXC];	/* (its cells inverted) */
	int ishown, idrag;		/* (idrag: selecting in it, the button down) */
};
static struct view views[MAXV];
static struct view *fv;			/* the one in front (last used) */

static char nick[32], net[32] = "", host[64];
static struct srv conn;			/* the server connected to */
static int cur_srv = -1;		/* slot in cfg.s[], or -1 */
static int sock = -1, state;	/* 0 none, 1 connecting, 2 registering, 3 on */
static int looking, port_to, tries;	/* (state 1, sock the name server's: a lookup) */
static unsigned short dns_id;
static long long conn_t0, join_at, regain_at, again_at, last_rx;
static int again_n, pinged, sasl, sasl_ok, tried_alt;
static char ibuf[4096];
static int ilen;
static int next_hl;			/* (the next add(): your nickname in it) */

/* ---- wrapping: a line's rows, broken at spaces (the rows after its
 * first indented) ---- */

#define INDENT	6
#define MAXR	24

/* where each row of s starts (st[]) at w cells across: how many rows */
static int breaks(const char *s, int w0, int *st)
{
	int n = strlen(s), a = 0, k = 1, w = w0, j;

	st[0] = 0;
	while (n - a > w && k < MAXR) {
		for (j = a + w; j > a && s[j] != ' '; j--)
			;
		a = j > a ? j + 1 : a + w;	/* (no space: cut where it ends) */
		st[k++] = a;
		w = w0 - INDENT;
	}
	return k;
}

/* row r of s, as w cells (blanks after) */
static void row_of(const char *s, int w, int r, char *out)
{
	int st[MAXR], k = breaks(s, w, st), a = st[r], e = r + 1 < k ? st[r + 1] : (int)strlen(s);
	int i = r ? INDENT : 0;

	memset(out, ' ', w);
	while (e > a && s[e - 1] == ' ')
		e--;
	if (e - a > w - i)
		e = a + w - i;
	if (e > a)
		memcpy(out + i, s + a, e - a);
}

static struct line *line_at(struct buf *b, int i)	/* i: 0 the oldest */
{
	return &b->ln[(b->head + i) % MAXL];
}

static int lrows(struct line *L, int w)
{
	int st[MAXR];

	if (L->nw != w) {
		L->nr = breaks(L->s, w, st);
		L->nw = w;
	}
	return L->nr;
}

static int total_rows(struct buf *b, int w)
{
	int i, t = 0;

	if (b->tot_w == w)
		return b->tot_rows;
	for (i = 0; i < b->n; i++)
		t += lrows(line_at(b, i), w);
	b->tot_rows = t;
	b->tot_w = w;
	return t;
}

/* ---- a channel's users ---- */

static const char *bare(const char *m)		/* the nick, its @ or + off */
{
	while (*m == '@' || *m == '+' || *m == '%' || *m == '~' || *m == '&')
		m++;
	return m;
}

static int rank(const char *m)
{
	return *m == '~' || *m == '&' || *m == '@' ? 0 : *m == '%' ? 1 : *m == '+' ? 2 : 3;
}

static int mem_cmp(const void *a, const void *b)
{
	const char *x = *(char *const *)a, *y = *(char *const *)b;
	int d = rank(x) - rank(y);

	return d ? d : strcasecmp(bare(x), bare(y));
}

static int mem_find(struct buf *b, const char *nk)
{
	int i;

	for (i = 0; i < b->nmem; i++)
		if (!strcasecmp(bare(b->mem[i]), nk))
			return i;
	return -1;
}

static void mem_add(struct buf *b, const char *m)
{
	int i = mem_find(b, bare(m));
	char *s;

	if (i >= 0) {				/* (there: its prefix as now) */
		if (strcmp(b->mem[i], m) && (s = strdup(m))) {
			free(b->mem[i]);
			b->mem[i] = s;
			b->mdirty = 1;
		}
		return;
	}
	if (b->nmem == MAXMEM)
		return;
	if (b->nmem == b->cmem) {
		int c = b->cmem ? b->cmem * 2 : 64;
		char **nm = realloc(b->mem, c * sizeof(*nm));

		if (!nm)
			return;
		b->mem = nm;
		b->cmem = c;
	}
	if (!(s = strdup(m)))
		return;
	b->mem[b->nmem++] = s;
	b->mdirty = 1;
}

static int mem_del(struct buf *b, const char *nk)
{
	int i = mem_find(b, nk);

	if (i < 0)
		return 0;
	free(b->mem[i]);
	b->mem[i] = b->mem[--b->nmem];
	b->mdirty = 1;
	return 1;
}

static void mem_clear(struct buf *b)
{
	while (b->nmem)
		free(b->mem[--b->nmem]);
	b->mdirty = 1;
}

/* a nick's mark in b (+o: '@', +v: '+'), on or off */
static void mem_mode(struct buf *b, const char *nk, char mark, int on)
{
	int i = mem_find(b, nk);
	char s[64];

	if (i < 0)
		return;
	if (on)
		snprintf(s, sizeof(s), "%c%s", mark, nk);
	else if (*b->mem[i] == mark)
		snprintf(s, sizeof(s), "%s", nk);
	else
		return;
	mem_add(b, s);
}

/* ---- drawing: cells, scroll bars, the size box ---- */

static void cells(int w, int x, int y, const char *s, int n, int inv)
{
	if (w >= 0 && n > 0)
		nug_text(w, x, y, NUG_MONO, inv ? NUG_CELLS_INVERSE : NUG_CELLS, s, n);
}

static void stext(int w, int x, int y, const char *s)
{
	nug_text(w, x, y, NUG_SYSTEM, NUG_TEXT_BLACK, s, strlen(s));
}

/* a scroll bar from y0 to y1 at x: its frame and arrows (right: a line
 * at its right too, a bar between two parts of the window) */
static void bar_frame(int w, int x, int y0, int y1, int right)
{
	int i;

	nug_fill(w, x, y0, x + SBW, y1, NUG_WHITE);
	nug_fill(w, x, y0, x + 1, y1, NUG_BLACK);
	if (right)
		nug_fill(w, x + SBW - 1, y0, x + SBW, y1, NUG_BLACK);
	nug_fill(w, x, y0 + SBW - 1, x + SBW, y0 + SBW, NUG_BLACK);
	nug_fill(w, x, y1 - SBW, x + SBW, y1 - SBW + 1, NUG_BLACK);
	for (i = 0; i < 5; i++) {
		nug_fill(w, x + 8 - i, y0 + 4 + i, x + 9 + i, y0 + 5 + i, NUG_BLACK);
		nug_fill(w, x + 8 - i, y1 - 5 - i, x + 9 + i, y1 - 4 - i, NUG_BLACK);
	}
}

/* its thumb's top for pos of max (-1: nothing to scroll) */
static int bar_thumb(int y0, int y1, int pos, int max)
{
	int track = y1 - y0 - 2 * SBW;

	if (max <= 0 || track < SBW)
		return -1;
	if (pos > max)
		pos = max;
	if (pos < 0)
		pos = 0;
	return y0 + SBW + (int)((long)(track - SBW) * pos / max);
}

/* its track and thumb (gray, the thumb white; all white: nothing to scroll) */
static void bar_track(int w, int x, int y0, int y1, int ty, int right)
{
	int x1 = x + SBW - (right ? 1 : 0);

	if (y1 - y0 < 2 * SBW)
		return;
	nug_fill(w, x + 1, y0 + SBW, x1, y1 - SBW, ty < 0 ? NUG_WHITE : NUG_GRAY);
	if (ty >= 0) {
		nug_fill(w, x + 1, ty, x1, ty + SBW, NUG_WHITE);
		nug_frame(w, x, ty, x + SBW, ty + SBW);
	}
}

enum { H_NONE, H_UP, H_DN, H_PUP, H_PDN, H_THUMB };

static int bar_hit(int y, int y0, int y1, int ty)
{
	if (y < y0 + SBW)
		return H_UP;
	if (y >= y1 - SBW)
		return H_DN;
	if (ty < 0)
		return H_NONE;
	return y < ty ? H_PUP : y >= ty + SBW ? H_PDN : H_THUMB;
}

/* the size box, the window's bottom right (where the desktop looks for it) */
static void grow_box(int w, int W, int H, int y0)
{
	int gx = W - SBW, sy = y0 + (H - y0 - 9) / 2 - 1;	/* (the icon's 9 rows, centered) */

	nug_fill(w, gx, y0, W, H, NUG_WHITE);
	nug_fill(w, gx, y0, gx + 1, H, NUG_BLACK);
	nug_frame(w, gx + 6, sy + 3, gx + 13, sy + 9);
	nug_frame(w, gx + 4, sy + 1, gx + 9, sy + 6);
}

/* ---- a talk window's parts ---- */

static int view_n(struct view *v) { return (int)(v - views); }

static struct view *view_of(int win)
{
	int i;

	for (i = 0; i < MAXV; i++)
		if (views[i].win >= 0 && views[i].win == win)
			return &views[i];
	return NULL;
}

static void layout(struct view *v)
{
	v->ty0 = 2 * FH + 8;		/* (the status, the topic, then the talk) */
	v->iny = v->H - FH - 3;
	v->rows = (v->iny - 4 - v->ty0) / FH;
	if (v->rows < 1)
		v->rows = 1;
	v->usx = v->W - SBW;
	if (cfg.users) {
		v->ucols = UCOLS;
		v->ux = v->usx - 2 - UCOLS * FW;
		v->tsx = v->ux - 4 - SBW;
	} else {
		v->ucols = 0;
		v->tsx = v->W - SBW;
	}
	v->tcols = (v->tsx - MX - 2) / FW;
	if (v->tcols > MAXC)
		v->tcols = MAXC;
	if (v->tcols < INDENT + 4)
		v->tcols = INDENT + 4;
	v->icols = (v->W - SBW - MX - 2) / FW;
	if (v->icols > MAXC)
		v->icols = MAXC;
	v->ishown = 0;
	v->idirty = 1;
	v->thumb = -2;
}

#define BAR_Y0		(2 * FH + 6)
#define BAR_Y1(v)	((v)->iny - 3)

static int talk_max(struct view *v)
{
	return total_rows(&bufs[v->cur], v->tcols) - v->rows;
}

static int talk_thumb(struct view *v)
{
	int m = talk_max(v);

	return bar_thumb(BAR_Y0, BAR_Y1(v), m - v->sb, m);
}

/* one row of talk: the line's row, inverted where your nickname's said */
static void talk_row(struct view *v, int r, struct line *L, int j)
{
	char row[MAXC];
	int y = v->ty0 + r * FH, a, e;

	if (!L) {
		memset(row, ' ', v->tcols);
		cells(v->win, MX, y, row, v->tcols, 0);
		return;
	}
	row_of(L->s, v->tcols, j, row);
	if (!L->hl) {
		cells(v->win, MX, y, row, v->tcols, 0);
		return;
	}
	for (a = 0; a < v->tcols && row[a] == ' '; a++)
		;
	for (e = v->tcols; e > a && row[e - 1] == ' '; e--)
		;
	cells(v->win, MX, y, row, a, 0);
	cells(v->win, MX + a * FW, y, row + a, e - a, 1);
	cells(v->win, MX + e * FW, y, row + e, v->tcols - e, 0);
}

/* talk rows r0 to r1 - 1 (0 the top) */
static void talk_rows(struct view *v, int r0, int r1)
{
	struct buf *B = &bufs[v->cur];
	int kt = v->sb + v->rows - 1 - r0, kb = v->sb + v->rows - r1;	/* (rows up from the bottom) */
	int i, j, k, acc = 0;

	for (i = B->n - 1; i >= 0 && acc <= kt; i--) {
		struct line *L = line_at(B, i);
		int nr = lrows(L, v->tcols);

		for (j = 0; j < nr; j++) {
			k = acc + nr - 1 - j;
			if (k >= kb && k <= kt)
				talk_row(v, v->sb + v->rows - 1 - k, L, j);
		}
		acc += nr;
	}
	for (k = acc > kb ? acc : kb; k <= kt; k++)	/* (before the oldest: blank) */
		talk_row(v, v->sb + v->rows - 1 - k, NULL, 0);
}

/* what the users' column lists: a channel's users; else what's open */
static int ulist_n(struct view *v)
{
	return is_chan(bufs[v->cur].name) ? bufs[v->cur].nmem : nbufs;
}

static int urows(struct view *v) { return v->rows - 1; }

static void draw_users(struct view *v)
{
	struct buf *B = &bufs[v->cur];
	char s[UCOLS + 1];
	int r, n, ch = is_chan(B->name), y1 = BAR_Y1(v);

	v->udirty = 0;
	if (!v->ucols)
		return;
	if (B->mdirty && B->nmem) {
		qsort(B->mem, B->nmem, sizeof(B->mem[0]), mem_cmp);
		B->mdirty = 0;
	}
	n = ulist_n(v);
	if (v->mtop > n - urows(v))
		v->mtop = n - urows(v);
	if (v->mtop < 0 || !ch)
		v->mtop = 0;
	if (ch)
		snprintf(s, sizeof(s), " %d user%s", n, n == 1 ? "" : "s");
	else
		snprintf(s, sizeof(s), " Open");
	memset(s + strlen(s), ' ', UCOLS - strlen(s));
	cells(v->win, v->ux, v->ty0, s, UCOLS, 1);
	for (r = 0; r < urows(v); r++) {
		int i = v->mtop + r;

		memset(s, ' ', UCOLS);
		if (i < n) {
			const char *m = ch ? B->mem[i] : bufs[i].name;
			int k = strlen(m);

			if (!ch && bufs[i].unread)	/* (lines not seen yet) */
				s[0] = '*';
			memcpy(s + 1, m, k < UCOLS - 1 ? k : UCOLS - 1);
		}
		cells(v->win, v->ux, v->ty0 + (r + 1) * FH, s, UCOLS, !ch && i == v->cur);
	}
	bar_track(v->win, v->usx, BAR_Y0, y1,
		  ch ? bar_thumb(BAR_Y0, y1, v->mtop, n - urows(v)) : -1, 0);
}

/* the line under the status: a channel's topic (a click: all of it, in the talk) */
static void draw_topic(struct view *v)
{
	struct buf *B = &bufs[v->cur];
	char s[MAXC + 1], t[200];
	int n = (v->W - 2 * MX) / FW, k;

	v->tdirty = 0;
	if (n > MAXC)
		n = MAXC;
	if (!v->cur)
		snprintf(t, sizeof(t), "What the server says");
	else if (!is_chan(B->name))
		snprintf(t, sizeof(t), "Talking with %s, just the two of you", B->name);
	else
		snprintf(t, sizeof(t), "%s", B->topic[0] ? B->topic : "(No topic)");
	k = snprintf(s, sizeof(s), " %s", t);
	if (k > n) {			/* (too long: the rest with a click) */
		k = n;
		memcpy(s + n - 3, "...", 3);
	}
	memset(s + k, ' ', n - k);
	cells(v->win, MX, FH + 4, s, n, 0);
}

static void draw_status(struct view *v)
{
	char s[MAXC + 1], act[40] = "";
	int i, k = 0, n = (v->W - 2 * MX) / FW;

	v->sdirty = 0;
	for (i = 0; i < nbufs; i++)
		if (bufs[i].unread && k < 30)
			k += snprintf(act + k, sizeof(act) - k, "%s%d%s", k ? "," : "  [", i + 1,
				      bufs[i].unread > 1 ? "!" : "");
	if (k)
		snprintf(act + k, sizeof(act) - k, "]");
	if (n > MAXC)
		n = MAXC;
	snprintf(s, sizeof(s), " %s%s%s  %s%s%s", bufs[v->cur].name,
		 net[0] ? " on " : "", net, nick,
		 state == 3 ? "" : looking ? "  (looking up)" : state ? "  (connecting)" :
		 again_at ? "  (connecting again soon)" : "  (not connected)",
		 v->sb ? "  -- more --" : act);
	if ((i = strlen(s)) < n)
		memset(s + i, ' ', n - i);
	cells(v->win, MX, 1, s, n, 1);
}

/* the line typed in: only the cells that changed (the caret, the selection) */
static struct view *dv;
static void input_run(void *ctx, int i, int n, int inv)
{
	(void)ctx;
	cells(dv->win, MX + i * FW, dv->iny, dv->shown + i, n, inv);
}

static void draw_input(struct view *v, int clip)
{
	char s[MAXC];
	unsigned char inv[MAXC];
	int vis = v->icols - 2;

	v->idirty = 0;
	if (vis < 2)
		return;
	memset(s, ' ', v->icols);
	memset(inv, 0, v->icols);
	s[0] = '>';
	nf_cells(&v->f, vis, 1, s + 2, inv + 2);
	dv = v;
	{
		char was[MAXC];
		unsigned char wasinv[MAXC];

		memcpy(was, v->shown, v->icols);
		memcpy(wasinv, v->shinv, v->icols);
		memcpy(v->shown, s, v->icols);
		memcpy(v->shinv, inv, v->icols);
		if (clip)
			nug_update_begin(v->win, MX, v->iny, MX + v->icols * FW, v->iny + FH);
		nf_diff(was, wasinv, s, inv, v->icols, !v->ishown, input_run, NULL);
		if (clip)
			nug_update_end();
	}
	v->ishown = 1;
}

static void view_title(struct view *v)
{
	const char *t = v->cur ? bufs[v->cur].name : "NugIRC";

	if (v->win >= 0 && strcmp(t, v->title)) {
		snprintf(v->title, sizeof(v->title), "%s", t);
		nug_title(v->win, t);
	}
}

static void draw_all(struct view *v)
{
	int W = v->W, H = v->H, y1 = BAR_Y1(v);

	nug_fill(v->win, 0, 0, W, H, NUG_WHITE);
	nug_fill(v->win, 0, 0, W, FH + 2, NUG_BLACK);
	nug_fill(v->win, 0, BAR_Y0 - 1, W, BAR_Y0, NUG_BLACK);
	nug_fill(v->win, 0, y1, W, y1 + 1, NUG_BLACK);
	bar_frame(v->win, v->tsx, BAR_Y0, y1, v->ucols != 0);
	if (v->ucols)
		bar_frame(v->win, v->usx, BAR_Y0, y1, 0);
	grow_box(v->win, W, H, y1 + 1);
	v->ishown = 0;
	v->pend = v->full = 0;
	talk_rows(v, 0, v->rows);
	v->thumb = talk_thumb(v);
	bar_track(v->win, v->tsx, BAR_Y0, y1, v->thumb, v->ucols != 0);
	draw_users(v);
	draw_status(v);
	draw_topic(v);
	draw_input(v, 0);
}

/* what's changed, drawn (before the app waits: lines come in a batch) */
static void flush_view(struct view *v)
{
	int m, t;

	if (v->win < 0)
		return;
	if (!v->full && !v->pend && !v->udirty && !v->sdirty && !v->tdirty &&
	    !v->idirty && v->ishown && v->thumb != -2)
		return;
	if (v->full || v->pend || v->thumb == -2) {
		m = talk_max(v);
		if (v->sb > 0 && v->sb > m) {	/* (lines gone from the top) */
			v->sb = m > 0 ? m : 0;
			v->full = 1;
		}
		if (v->full || v->pend >= v->rows) {
			talk_rows(v, 0, v->rows);
		} else if (v->pend) {
			nug_scroll(v->win, MX, v->ty0, MX + v->tcols * FW, v->ty0 + v->rows * FH, 0,
				   -v->pend * FH);
			talk_rows(v, v->rows - v->pend, v->rows);
		}
		v->full = v->pend = 0;
		t = bar_thumb(BAR_Y0, BAR_Y1(v), m - v->sb, m);
		if (t != v->thumb) {
			bar_track(v->win, v->tsx, BAR_Y0, BAR_Y1(v), t, v->ucols != 0);
			v->thumb = t;
		}
	}
	if (v->udirty)
		draw_users(v);
	if (v->sdirty)
		draw_status(v);
	if (v->tdirty)
		draw_topic(v);
	if (v->idirty || !v->ishown)
		draw_input(v, 1);
}

static void flush_all(void)
{
	int i;

	for (i = 0; i < MAXV; i++)
		flush_view(&views[i]);
}

/* the talk moved to sb rows back: the rows still showing moved with it */
static void talk_to(struct view *v, int sb)
{
	int m = talk_max(v), d;

	if (sb > m)
		sb = m;
	if (sb < 0)
		sb = 0;
	d = sb - v->sb;
	if (!d)
		return;
	if (v->sb == 0 || sb == 0)
		v->sdirty = 1;		/* (-- more --) */
	v->sb = sb;
	if (v->pend || v->full || d >= v->rows || -d >= v->rows) {
		v->full = 1;
		return;
	}
	nug_scroll(v->win, MX, v->ty0, MX + v->tcols * FW, v->ty0 + v->rows * FH, 0, d * FH);
	if (d > 0)
		talk_rows(v, 0, d);
	else
		talk_rows(v, v->rows + d, v->rows);
}

/* every window's users' column again where it's b's (or the list of what's open) */
static void users_changed(int b)
{
	int i;

	for (i = 0; i < MAXV; i++)
		if (views[i].win >= 0 && (views[i].cur == b || b < 0 || !is_chan(bufs[views[i].cur].name)))
			views[i].udirty = 1;
}

static void status_all(void)
{
	int i;

	for (i = 0; i < MAXV; i++)
		views[i].sdirty = 1;
}

static int shown_anywhere(int b)
{
	int i;

	for (i = 0; i < MAXV; i++)
		if (views[i].win >= 0 && views[i].cur == b)
			return 1;
	return 0;
}

/* ---- the menus ---- */

static int m_serv, m_chan;
enum { ID_NEWWIN = 80, ID_SETTINGS, ID_USERS, ID_DISC = 90, ID_CUSTOM, ID_EDITSRV,
       ID_SERV = 100, ID_FIND = 189, ID_JOIN, ID_LEAVE, ID_BUF = 200 };

static void chan_menu(void)
{
	int i, c = fv ? fv->cur : 0;

	nug_menu_clear(m_chan);
	nug_item(m_chan, "Find Channels...", ID_FIND, 'F');
	nug_item(m_chan, "Join Channel...", ID_JOIN, 'J');
	nug_item(m_chan, "Leave", ID_LEAVE, 0);
	nug_item(m_chan, "-", 0, 0);
	nug_item(m_chan, "Show Users", ID_USERS, 0);
	nug_item_check(ID_USERS, cfg.users);
	nug_item(m_chan, "-", 0, 0);
	for (i = 0; i < nbufs; i++) {
		char l[22];

		snprintf(l, sizeof(l), "%s", bufs[i].name);
		nug_item(m_chan, l, ID_BUF + i, i < 9 ? '1' + i : 0);
		nug_item_check(ID_BUF + i, i == c);
	}
	nug_item_enable(ID_LEAVE, c > 0);
	nug_item_enable(ID_DISC, sock >= 0 || again_at);
}

static void serv_menu(void)
{
	int i;

	nug_menu_clear(m_serv);
	for (i = 0; i < NSRV; i++)
		if (cfg.s[i].name[0] && cfg.s[i].host[0])
			nug_item(m_serv, cfg.s[i].name, ID_SERV + i, 0);
	nug_item(m_serv, "Custom...", ID_CUSTOM, 'K');
	nug_item(m_serv, "-", 0, 0);
	nug_item(m_serv, "Edit Servers...", ID_EDITSRV, 0);
	nug_item(m_serv, "-", 0, 0);
	nug_item(m_serv, "Disconnect", ID_DISC, 0);
	nug_item_enable(ID_DISC, sock >= 0 || again_at);
}

static void switch_to(struct view *v, int i)
{
	if (!v || i < 0 || i >= nbufs)
		return;
	if (v->cur != i) {
		v->cur = i;
		v->sb = v->mtop = 0;
		v->full = 1;
		v->udirty = v->tdirty = 1;
	}
	if (bufs[i].unread) {
		bufs[i].unread = 0;
		status_all();
		users_changed(-1);
	}
	v->sdirty = 1;
	view_title(v);
	chan_menu();
}

/* ---- lines in ---- */

/* the ASCII the font has: IRC's colors and bold out, UTF-8 a '?' each */
static void clean(const char *s, char *d, int max)
{
	int n = 0;

	while (*s && n < max - 1) {
		unsigned char c = *s++;

		if (c == 3) {			/* a color: ^C, up to 2 digits, ,2 more */
			if (*s >= '0' && *s <= '9') s++;
			if (*s >= '0' && *s <= '9') s++;
			if (*s == ',' && s[1] >= '0' && s[1] <= '9') {
				s += 2;
				if (*s >= '0' && *s <= '9') s++;
			}
		} else if (c >= 0xc0) {		/* a character UTF-8's: one '?' */
			d[n++] = '?';
			while ((unsigned char)*s >= 0x80 && (unsigned char)*s < 0xc0)
				s++;
		} else if (c >= 0x80) {
			d[n++] = '?';
		} else if (c == '\t') {
			d[n++] = ' ';
		} else if (c >= 32 && c < 127)
			d[n++] = c;
	}
	d[n] = 0;
}

static int find_buf(const char *name)
{
	int i;

	for (i = 0; i < nbufs; i++)
		if (!strcasecmp(bufs[i].name, name))
			return i;
	return -1;
}

static int open_buf(const char *name)
{
	int i = find_buf(name);

	if (i >= 0)
		return i;
	if (nbufs == MAXB)
		return 0;		/* (the server's, then) */
	i = nbufs++;
	memset(&bufs[i], 0, sizeof(bufs[i]));
	snprintf(bufs[i].name, sizeof(bufs[i].name), "%s", name);
	chan_menu();
	users_changed(-1);
	return i;
}

static void close_buf(int i)
{
	int k;

	if (i <= 0 || i >= nbufs)
		return;
	for (k = 0; k < bufs[i].n; k++)
		free(line_at(&bufs[i], k)->s);
	mem_clear(&bufs[i]);
	free(bufs[i].mem);
	memmove(&bufs[i], &bufs[i + 1], (nbufs - i - 1) * sizeof(bufs[0]));
	nbufs--;
	for (k = 0; k < MAXV; k++) {
		struct view *v = &views[k];

		if (v->win < 0 || v->cur < i)
			continue;
		if (v->cur == i) {		/* (what it showed is gone: the one before) */
			v->cur = -1;
			switch_to(v, i - 1);
		} else
			v->cur--;
		view_title(v);
		v->sdirty = v->udirty = v->tdirty = 1;
	}
	users_changed(-1);
	status_all();
	chan_menu();
}

/* a line into buffer b: the time first; each window showing it moves up for it */
static void add(int b, const char *fmt, ...)
{
	struct buf *B = &bufs[b];
	char raw[600], txt[600], *l;
	struct line *L;
	va_list ap;
	int i, hl = next_hl;

	next_hl = 0;
	va_start(ap, fmt);
	vsnprintf(raw, sizeof(raw), fmt, ap);
	va_end(ap);
	clean(raw, txt, sizeof(txt));
	l = malloc(strlen(txt) + 7);
	if (!l)
		return;
	if (cfg.stamps) {
		time_t t = time(NULL);
		struct tm *tm = localtime(&t);

		sprintf(l, "%02d:%02d %s", tm->tm_hour, tm->tm_min, txt);
	} else
		strcpy(l, txt);
	if (B->n == MAXL) {
		free(B->ln[B->head].s);
		B->head = (B->head + 1) % MAXL;
		B->n--;
	}
	L = &B->ln[(B->head + B->n++) % MAXL];
	L->s = l;
	L->nw = 0;
	L->hl = hl;
	B->tot_w = 0;
	if (!shown_anywhere(b)) {
		if (B->unread < 1 + hl) {
			B->unread = 1 + hl;
			status_all();
			users_changed(-1);
		}
		return;
	}
	for (i = 0; i < MAXV; i++) {
		struct view *v = &views[i];

		if (v->win < 0 || v->cur != b)
			continue;
		if (v->sb)		/* (scrolled back: kept where it is) */
			v->sb += lrows(L, v->tcols);
		else
			v->pend += lrows(L, v->tcols);
	}
}

/* your nickname in s, as a word */
static int mentions(const char *s)
{
	int n = strlen(nick);
	const char *p = s;

	if (!n)
		return 0;
	while ((p = strcasestr(p, nick))) {
		char a = p == s ? ' ' : p[-1], z = p[n];

		if (!strchr("abcdefghijklmnopqrstuvwxyz0123456789_-[]{}|^`\\", a | 32) &&
		    !strchr("abcdefghijklmnopqrstuvwxyz0123456789_-[]{}|^`\\", z | 32))
			return 1;
		p += n;
	}
	return 0;
}

/* ---- the server ---- */

static void send_line(const char *fmt, ...)
{
	char s[600];
	int n, off = 0;
	va_list ap;

	if (sock < 0 || state < 2)
		return;
	va_start(ap, fmt);
	n = vsnprintf(s, sizeof(s) - 2, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof(s) - 3)
		n = sizeof(s) - 3;
	s[n++] = '\r';
	s[n++] = '\n';
	while (off < n) {
		int k = write(sock, s + off, n - off);

		if (k < 0 && (errno == EAGAIN || errno == EINTR)) {
			fd_set w;
			struct timeval tv = { 2, 0 };

			FD_ZERO(&w);
			FD_SET(sock, &w);
			if (select(sock + 1, NULL, &w, NULL, &tv) <= 0)
				break;
			continue;
		}
		if (k <= 0)
			break;
		off += k;
	}
}

static void list_status(const char *msg);

static const char *quit_msg(void)
{
	return cfg.quit[0] ? cfg.quit : "NugIRC on Nugget Linux";
}

/* the connection closed: by you (asked), or it dropped (then perhaps again) */
static void disconnect(const char *why, int asked)
{
	int i, was = state;

	if (asked && again_at) {
		again_at = 0;
		add(0, "-- Not connecting again.");
	}
	if (sock < 0) {
		chan_menu();
		serv_menu();
		status_all();
		return;
	}
	if (state >= 2 && asked)
		send_line("QUIT :%s", why ? why : quit_msg());
	close(sock);
	sock = -1;
	state = looking = 0;
	ilen = 0;
	join_at = regain_at = 0;
	for (i = 1; i < nbufs; i++)
		mem_clear(&bufs[i]);
	add(0, "-- Disconnected.");
	if (!asked && cfg.again && was == 3 && again_n < 8) {
		int s = again_n < 3 ? 10 : 60;

		again_at = now_ms() + s * 1000;
		again_n++;
		add(0, "-- Connecting again in %d seconds (Servers > Disconnect: not).", s);
		for (i = 1; i < nbufs; i++)
			if (is_chan(bufs[i].name))
				add(i, "-- Disconnected: connecting again in %d seconds.", s);
	}
	chan_menu();
	serv_menu();
	users_changed(-1);
	status_all();
	list_status("Not connected.");
}

/* a connection that didn't happen: perhaps again, as a dropped one */
static void failed(void)
{
	if (sock >= 0)
		close(sock);
	sock = -1;
	state = looking = 0;
	if (again_at == 0 && again_n > 0 && again_n < 8 && cfg.again) {
		again_at = now_ms() + 60000;
		again_n++;
		add(0, "-- Trying again in a minute (Servers > Disconnect: not).");
	}
	chan_menu();
	serv_menu();
	status_all();
}

/* ---- the settings: /root/.config/nugirc/prefs on Home (or NugPrefs:IRC on HFS) ---- */

#define CFG_ROOT	"/root/.config"
#define CFG_DIR		"/root/.config/nugirc"
#define CFG_PREFS	"/root/.config/nugirc/prefs"
#define CFG_TMP		"/root/.config/nugirc/prefs.tmp"
#define PREFS_TMP	"/tmp/.nugirc"

static int prefs_home_ok(void)
{
	struct stat sr, sh;

	return stat("/", &sr) == 0 && stat("/root", &sh) == 0 &&
	       sr.st_dev != sh.st_dev && access("/root", W_OK) == 0;
}

static int write_all(int fd, const char *buf, int n)
{
	int off = 0;

	while (off < n) {
		int w = (int)write(fd, buf + off, (size_t)(n - off));

		if (w <= 0) {
			if (w < 0 && errno == EINTR)
				continue;
			return -1;
		}
		off += w;
	}
	return 0;
}

static void cfg_defaults(void)
{
	int i;

	memset(&cfg, 0, sizeof(cfg));
	cfg.stamps = cfg.joins = cfg.beep = cfg.again = cfg.start = cfg.users = 1;
	strcpy(cfg.real, "NugIRC user");
	strcpy(cfg.quit, "NugIRC on Nugget Linux");
	for (i = 0; i < (int)(sizeof(def_srv) / sizeof(def_srv[0])); i++)
		cfg.s[i] = def_srv[i];
}

/* value v (to e) into d */
static void val(char *d, int max, const char *v, const char *e)
{
	int n = e - v < max - 1 ? e - v : max - 1;

	if (n < 0)
		n = 0;
	memcpy(d, v, n);
	d[n] = 0;
}

static void prefs_parse(char *b)
{
	char *p, *e, *v;
	int srvs = 0;

	for (p = b; *p; p = *e ? e + 1 : e) {
		e = p + strcspn(p, "\r\n");
		if (!(v = memchr(p, '=', e - p)))
			continue;
		v++;
#define K(k)	(v - p == (int)sizeof(k) && !strncmp(p, k "=", sizeof(k)))
		if (K("nick"))
			val(cfg.nick, sizeof(cfg.nick), v, e);
		else if (K("alt"))
			val(cfg.alt, sizeof(cfg.alt), v, e);
		else if (K("real"))
			val(cfg.real, sizeof(cfg.real), v, e);
		else if (K("quit"))
			val(cfg.quit, sizeof(cfg.quit), v, e);
		else if (K("server"))
			val(last_serv, sizeof(last_serv), v, e);
		else if (K("custom"))
			val(custom, sizeof(custom), v, e);
		else if (K("opts") && e - v >= 6) {
			cfg.stamps = v[0] == '1', cfg.joins = v[1] == '1', cfg.beep = v[2] == '1';
			cfg.again = v[3] == '1', cfg.start = v[4] == '1', cfg.users = v[5] == '1';
		} else if (K("size"))
			sscanf(v, "%d,%d", &pref_w, &pref_h);
		else if (p[0] == 's' && p[1] >= '0' && p[1] <= '9' && p[2] == '=') {
			struct srv *S = &cfg.s[p[1] - '0'];
			char *f[7];
			int k = 0;

			if (!srvs++)		/* (the list's yours: the defaults out) */
				memset(cfg.s, 0, sizeof(cfg.s));
			f[0] = v;
			while (k < 5 && (f[k + 1] = memchr(f[k], '\t', e - f[k])))
				f[++k]++;
			for (; k < 6; k++)
				f[k + 1] = e + 1;
#define F(i, d)	val(d, sizeof(d), f[i], f[i + 1] - 1 < e ? f[i + 1] - 1 : e)
			F(0, S->name); F(1, S->host); F(2, S->port);
			F(3, S->pass); F(4, S->ns); F(5, S->join);
#undef F
		} else if (K("servers") && !srvs++)
			memset(cfg.s, 0, sizeof(cfg.s));	/* (none, by choice) */
#undef K
	}
}

static void prefs_save(void);

static void prefs_load(void)
{
	static char b[8192];
	int fd, n = 0;

	if (prefs_home_ok()) {
		fd = open(CFG_PREFS, O_RDONLY);
		if (fd >= 0) {
			n = (int)read(fd, b, sizeof(b) - 1);
			close(fd);
			b[n > 0 ? n : 0] = 0;
			if (n > 0)
				prefs_parse(b);
			return;
		}
	}
	unlink(PREFS_TMP);
	if (nug_disk("c\t@0:NugPrefs:IRC\t" PREFS_TMP, NULL, NULL) < 0)
		return;
	if ((fd = open(PREFS_TMP, O_RDONLY)) >= 0) {
		n = (int)read(fd, b, sizeof(b) - 1);
		close(fd);
	}
	unlink(PREFS_TMP);
	b[n > 0 ? n : 0] = 0;
	if (n > 0) {
		prefs_parse(b);
		if (prefs_home_ok())
			prefs_save();		/* (migrated from HFS NugPrefs) */
	}
}

static void prefs_save(void)
{
	static char b[8192];
	int fd, l, i;

	l = snprintf(b, sizeof(b), "nick=%s\nalt=%s\nreal=%s\nquit=%s\nserver=%s\ncustom=%s\n"
		     "opts=%d%d%d%d%d%d\nsize=%d,%d\nservers=\n", cfg.nick, cfg.alt, cfg.real,
		     cfg.quit, last_serv, custom, cfg.stamps, cfg.joins, cfg.beep, cfg.again,
		     cfg.start, cfg.users, pref_w, pref_h);
	for (i = 0; i < NSRV && l < (int)sizeof(b); i++) {
		struct srv *S = &cfg.s[i];

		if (S->name[0] || S->host[0])
			l += snprintf(b + l, sizeof(b) - l, "s%d=%s\t%s\t%s\t%s\t%s\t%s\n", i, S->name,
				      S->host, S->port, S->pass, S->ns, S->join);
	}
	if (l > (int)sizeof(b))
		l = sizeof(b);
	if (prefs_home_ok()) {
		mkdir(CFG_ROOT, 0755);
		mkdir(CFG_DIR, 0755);
		fd = open(CFG_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0600);
		if (fd >= 0) {
			int ok = write_all(fd, b, l) == 0;

			if (ok)
				fsync(fd);
			close(fd);
			if (ok && rename(CFG_TMP, CFG_PREFS) == 0)
				return;
			unlink(CFG_TMP);
		}
		fd = open(CFG_PREFS, O_WRONLY | O_CREAT | O_TRUNC, 0600);
		if (fd >= 0) {
			if (write_all(fd, b, l) == 0)
				fsync(fd);
			close(fd);
		}
		return;
	}
	fd = open(PREFS_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return;
	l = write_all(fd, b, l) == 0;
	close(fd);
	if (l) {
		/* (the folder, made if it isn't there; the old one out; the new in) */
		nug_disk("k\t@0:NugPrefs", NULL, NULL);
		nug_disk("x\t@0:NugPrefs:IRC", NULL, NULL);
		nug_disk("c\t" PREFS_TMP "\t@0:NugPrefs:IRC", NULL, NULL);
		nug_disk("f\t@0", NULL, NULL);		/* (written out) */
	}
	unlink(PREFS_TMP);
}

static int srv_port(const struct srv *S)
{
	int p = atoi(S->port);

	return p > 0 ? p : 6667;
}

static int srv_find_match(const char *h, int port)
{
	int i;

	if (!h || !h[0])
		return -1;
	for (i = 0; i < NSRV; i++)
		if (cfg.s[i].host[0] && !strcasecmp(cfg.s[i].host, h) &&
		    (port <= 0 || srv_port(&cfg.s[i]) == port))
			return i;
	return -1;
}

static int srv_find_cur(void)
{
	if (cur_srv >= 0 && cur_srv < NSRV && cfg.s[cur_srv].host[0] &&
	    !strcasecmp(cfg.s[cur_srv].host, conn.host) &&
	    srv_port(&cfg.s[cur_srv]) == srv_port(&conn))
		return cur_srv;
	cur_srv = srv_find_match(conn.host, srv_port(&conn));
	return cur_srv;
}

/* ensure server (h, port, pass) is in cfg.s[], returning its slot or -1 if full */
static int srv_remember(const char *h, const char *port_s, const char *pass)
{
	int p = port_s && atoi(port_s) > 0 ? atoi(port_s) : 6667;
	int i = srv_find_match(h, p), changed = 0;

	if (i >= 0) {
		if (pass && pass[0] && strcmp(cfg.s[i].pass, pass)) {
			snprintf(cfg.s[i].pass, sizeof(cfg.s[i].pass), "%s", pass);
			changed = 1;
		}
		if (changed)
			prefs_save();
		return i;
	}
	for (i = 0; i < NSRV; i++)
		if (!cfg.s[i].host[0] && !cfg.s[i].name[0]) {
			memset(&cfg.s[i], 0, sizeof(cfg.s[i]));
			snprintf(cfg.s[i].name, sizeof(cfg.s[i].name), "%s", h);
			snprintf(cfg.s[i].host, sizeof(cfg.s[i].host), "%s", h);
			snprintf(cfg.s[i].port, sizeof(cfg.s[i].port), "%d", p);
			if (pass && pass[0])
				snprintf(cfg.s[i].pass, sizeof(cfg.s[i].pass), "%s", pass);
			serv_menu();
			prefs_save();
			return i;
		}
	return -1;
}

static int join_has(const char *list, const char *ch)
{
	size_t cl = strlen(ch);
	const char *p = list;

	while (*p) {
		size_t n;

		p += strspn(p, " ,");
		n = strcspn(p, " ,");
		if (n == cl && !strncasecmp(p, ch, n))
			return 1;
		if (cl > 1 && is_chan(ch) && !is_chan(p) && n == cl - 1 &&
		    !strncasecmp(p, ch + 1, n))
			return 1;
		p += n;
	}
	return 0;
}

static int join_add(char *list, size_t max, const char *ch)
{
	size_t len, cl;

	if (!is_chan(ch) || join_has(list, ch))
		return 0;
	len = strlen(list);
	cl = strlen(ch);
	if (len + (len ? 1 : 0) + cl + 1 > max)
		return 0;
	if (len)
		list[len++] = ' ';
	memcpy(list + len, ch, cl + 1);
	return 1;
}

static int join_del(char *list, const char *ch)
{
	char out[256];
	size_t cl = strlen(ch), k = 0;
	const char *p = list;
	int removed = 0;

	out[0] = 0;
	while (*p) {
		size_t n;

		p += strspn(p, " ,");
		n = strcspn(p, " ,");
		if (!n)
			break;
		if ((n == cl && !strncasecmp(p, ch, n)) ||
		    (cl > 1 && is_chan(ch) && !is_chan(p) && n == cl - 1 &&
		     !strncasecmp(p, ch + 1, n))) {
			removed = 1;
		} else if (k + (k ? 1 : 0) + n + 1 < sizeof(out)) {
			if (k)
				out[k++] = ' ';
			memcpy(out + k, p, n);
			k += n;
			out[k] = 0;
		}
		p += n;
	}
	if (removed)
		snprintf(list, sizeof(conn.join), "%s", out);
	return removed;
}

static void chan_remember(const char *ch)
{
	int si;

	if (!is_chan(ch))
		return;
	join_add(conn.join, sizeof(conn.join), ch);
	si = srv_find_cur();
	if (si >= 0 && join_add(cfg.s[si].join, sizeof(cfg.s[si].join), ch))
		prefs_save();
}

static void chan_forget(const char *ch)
{
	int si;

	if (!is_chan(ch))
		return;
	join_del(conn.join, ch);
	si = srv_find_cur();
	if (si >= 0 && join_del(cfg.s[si].join, ch))
		prefs_save();
}

static const char *want_nick(void)
{
	return cfg.nick[0] ? cfg.nick : nick;
}

/* ---- connecting ---- */

/* the connection to a, started (the loop waits for it) */
static void connect_addr(struct in_addr a)
{
	struct sockaddr_in sa;

	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port_to);
	sa.sin_addr = a;
	sock = socket(AF_INET, SOCK_STREAM, 0);
	if (sock < 0) {
		add(0, "-- No socket: %s", strerror(errno));
		failed();
		return;
	}
	fcntl(sock, F_SETFL, fcntl(sock, F_GETFL) | O_NONBLOCK);
	if (connect(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0 && errno != EINPROGRESS) {
		add(0, "-- Couldn't connect: %s", strerror(errno));
		failed();
		return;
	}
	state = 1;
	conn_t0 = now_ms();
	add(0, "-- Connecting to %s (%s), port %d...", host, inet_ntoa(a), port_to);
	chan_menu();
	status_all();
}

/*
 * The host's address, asked of the name server ourselves (a DNS query over
 * UDP, answered in the loop): gethostbyname waited, the window still, for
 * as long as the resolver's retries took when there was no answer.
 */
static void dns_send(void)
{
	unsigned char q[300];
	const char *p = host;
	int n = 12;

	memset(q, 0, 12);
	q[0] = dns_id >> 8;
	q[1] = dns_id;
	q[2] = 1;			/* (recursion wanted) */
	q[5] = 1;			/* one question */
	while (*p && n < 260) {		/* the name as labels */
		int l = strcspn(p, ".");

		q[n++] = l;
		memcpy(q + n, p, l);
		n += l;
		p += l + (p[l] == '.');
	}
	q[n++] = 0;
	q[n++] = 0, q[n++] = 1;		/* A */
	q[n++] = 0, q[n++] = 1;		/* IN */
	send(sock, q, n, 0);
	conn_t0 = now_ms();
}

/* a name in a DNS message at *o, skipped */
static int dns_skip(const unsigned char *m, int n, int o)
{
	while (o < n && m[o]) {
		if ((m[o] & 0xc0) == 0xc0)
			return o + 2;
		o += m[o] + 1;
	}
	return o + 1;
}

static void dns_answer(void)
{
	unsigned char m[512];
	int n = recv(sock, m, sizeof(m), 0), o, k, an;

	if (n < 12 || (m[0] << 8 | m[1]) != dns_id)
		return;			/* (not ours) */
	close(sock);
	sock = -1;
	looking = 0;
	an = m[6] << 8 | m[7];
	o = dns_skip(m, n, 12) + 4;
	for (k = 0; (m[3] & 15) == 0 && k < an && o + 10 <= n; k++) {
		int type = m[o = dns_skip(m, n, o)] << 8 | m[o + 1], len = m[o + 8] << 8 | m[o + 9];

		o += 10;
		if (type == 1 && len == 4 && o + 4 <= n) {
			struct in_addr a;

			memcpy(&a, m + o, 4);
			connect_addr(a);
			return;
		}
		o += len;
	}
	add(0, "-- There's no %s.", host);
	failed();
}

/* the name server, from /tmp/resolv.conf */
static int name_server(struct in_addr *a)
{
	char b[200], *p;
	int fd = open("/tmp/resolv.conf", O_RDONLY), n = 0;

	if (fd >= 0) {
		n = read(fd, b, sizeof(b) - 1);
		close(fd);
	}
	b[n > 0 ? n : 0] = 0;
	if (!(p = strstr(b, "nameserver")))
		return 0;
	p += 10;
	p[strcspn(p, "\r\n")] = 0;
	return inet_aton(p + strspn(p, " \t"), a);
}

/* to server S (one of the menu's, or not), its name kept as the last */
static void connect_to(const struct srv *S, const char *keep)
{
	struct sockaddr_in sa;
	struct in_addr a;
	int was = again_n;

	disconnect(NULL, 1);
	again_n = was;
	if (keep && strcmp(keep, last_serv)) {
		snprintf(last_serv, sizeof(last_serv), "%s", keep);
		prefs_save();
	}
	conn = *S;
	if (S >= cfg.s && S < cfg.s + NSRV)
		cur_srv = (int)(S - cfg.s);
	else
		cur_srv = srv_find_match(S->host, srv_port(S));
	snprintf(net, sizeof(net), "%s", S->name[0] ? S->name : S->host);
	snprintf(host, sizeof(host), "%s", S->host);
	port_to = atoi(S->port) > 0 ? atoi(S->port) : 6667;
	switch_to(fv, 0);
	if (inet_aton(host, &a)) {	/* (an address: nothing to look up) */
		connect_addr(a);
		return;
	}
	if (!name_server(&a)) {
		add(0, "-- No name server: is the network up (the Network panel)?");
		net[0] = 0;
		failed();
		return;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(53);
	sa.sin_addr = a;
	sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (sock < 0 || connect(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		add(0, "-- No socket: %s", strerror(errno));
		failed();
		return;
	}
	fcntl(sock, F_SETFL, fcntl(sock, F_GETFL) | O_NONBLOCK);
	state = 1;
	looking = 1;
	tries = 1;
	dns_id = rand();
	add(0, "-- Looking up %s...", host);
	dns_send();
	chan_menu();
	serv_menu();
	status_all();
}

/* "Name", or "host[:port] [pass]": one of the menu's, or that host */
static void server_named(const char *s)
{
	struct srv S;
	char h[64], port_s[6], pass[40], *c;
	int i, port = 0;

	for (i = 0; i < NSRV; i++)
		if (cfg.s[i].host[0] && (!strcasecmp(s, cfg.s[i].name) || !strcasecmp(s, cfg.s[i].host))) {
			connect_to(&cfg.s[i], cfg.s[i].name[0] ? cfg.s[i].name : cfg.s[i].host);
			return;
		}
	h[0] = port_s[0] = pass[0] = 0;
	snprintf(h, sizeof(h), "%s", s);
	if ((c = strchr(h, ' '))) {
		*c++ = 0;
		while (*c == ' ')
			c++;
		if (atoi(c) > 0) {
			char *p2 = strchr(c, ' ');

			if (p2) {
				*p2++ = 0;
				while (*p2 == ' ')
					p2++;
				snprintf(pass, sizeof(pass), "%s", p2);
			}
			port = atoi(c);
			snprintf(port_s, sizeof(port_s), "%d", port);
		} else if (*c)
			snprintf(pass, sizeof(pass), "%s", c);
	}
	if ((c = strchr(h, ':'))) {
		*c++ = 0;
		if (atoi(c) > 0) {
			port = atoi(c);
			snprintf(port_s, sizeof(port_s), "%d", port);
		}
	}
	i = srv_remember(h, port_s, pass);
	if (i >= 0) {
		connect_to(&cfg.s[i], cfg.s[i].name[0] ? cfg.s[i].name : cfg.s[i].host);
		return;
	}
	memset(&S, 0, sizeof(S));
	snprintf(S.host, sizeof(S.host), "%s", h);
	snprintf(S.port, sizeof(S.port), "%d", port > 0 ? port : 6667);
	snprintf(S.pass, sizeof(S.pass), "%s", pass);
	connect_to(&S, s);
}

/* the connection's made (or not): logging in */
static void connected(void)
{
	int err = 0;
	socklen_t l = sizeof(err);

	getsockopt(sock, SOL_SOCKET, SO_ERROR, &err, &l);
	if (err) {
		add(0, "-- Couldn't connect: %s", strerror(err));
		failed();
		return;
	}
	state = 2;
	last_rx = now_ms();
	pinged = sasl = sasl_ok = tried_alt = 0;
	if (cfg.nick[0])
		snprintf(nick, sizeof(nick), "%s", cfg.nick);
	add(0, "-- Connected. Logging in as %s...", nick);
	if (conn.pass[0])
		send_line("PASS %s", conn.pass);
	if (conn.ns[0]) {		/* (SASL, if the server has it) */
		sasl = 1;
		send_line("CAP LS 302");
	}
	send_line("NICK %s", nick);
	send_line("USER %s 0 * :%s", nick, cfg.real[0] ? cfg.real : "NugIRC user");
	status_all();
}

static void b64(const unsigned char *s, int n, char *o)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	int i;

	for (i = 0; i < n; i += 3) {
		int v = s[i] << 16 | (i + 1 < n ? s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);

		*o++ = t[v >> 18 & 63];
		*o++ = t[v >> 12 & 63];
		*o++ = i + 1 < n ? t[v >> 6 & 63] : '=';
		*o++ = i + 2 < n ? t[v & 63] : '=';
	}
	*o = 0;
}

/* the channels to join: the server's, and those open (connected again) */
static void do_joins(void)
{
	char j[450], *p;
	int i, k = 0;

	j[0] = 0;
	join_at = 0;
	for (p = conn.join; *p && k < 420; ) {
		int n;

		p += strspn(p, " ,");
		n = strcspn(p, " ,");
		if (n && k + n + 2 < 420)
			k += snprintf(j + k, sizeof(j) - k, "%s%s%.*s", k ? "," : "",
				      is_chan(p) ? "" : "#", n, p);
		p += n;
	}
	for (i = 1; i < nbufs; i++)
		if (is_chan(bufs[i].name) && k + (int)strlen(bufs[i].name) + 2 < 420 &&
		    !join_has(j, bufs[i].name))
			k += snprintf(j + k, sizeof(j) - k, "%s%s", k ? "," : "", bufs[i].name);
	if (k)
		send_line("JOIN %s", j);
}

/* ---- Find Channels: a window of its own ---- */

#define LMAX	300
#define LY0	(2 * FH + 8)	/* the results' first row */

static int lwin = -1, lW, lH, lnrows, lcols, lwait;	/* the window; a LIST under way */
static char lq[40];			/* what's searched for */
static int lqn;
static struct lres { char name[40], topic[64]; int users; } *lres;
static int nlres, ltop;
static char lmsg[MAXC + 1];

#define LB_Y0		(LY0 - 3)
#define LB_Y1		(lH - 15)

static void list_layout(void)
{
	lnrows = (LB_Y1 - LY0) / FH;
	if (lnrows < 1)
		lnrows = 1;
	lcols = (lW - SBW - MX - 2) / FW;
	if (lcols > MAXC)
		lcols = MAXC;
}

static void list_bar(void)
{
	bar_track(lwin, lW - SBW, LB_Y0, LB_Y1, bar_thumb(LB_Y0, LB_Y1, ltop, nlres - lnrows), 0);
}

static void list_row(int r)
{
	char s[MAXC + 1];
	int i = ltop + r;

	memset(s, ' ', lcols);
	if (i < nlres) {
		int n = snprintf(s, sizeof(s), " %-22.22s %5d  %s", lres[i].name, lres[i].users,
				 lres[i].topic);

		if (n < lcols)
			s[n] = ' ';
	}
	cells(lwin, MX, LY0 + r * FH, s, lcols, 0);
}

static void list_draw_rows(void)
{
	int r;

	for (r = 0; r < lnrows; r++)
		list_row(r);
	list_bar();
}

static void list_top(void)
{
	char s[MAXC];
	int n = lqn, k = strlen(lmsg), w = (lW - 2 * MX) / FW;

	if (w > MAXC)
		w = MAXC;
	if (n > w - 8)
		n = w - 8;
	memset(s, ' ', w);
	memcpy(s, " Find: ", 7);
	memcpy(s + 7, lq, n);
	cells(lwin, MX, 2, s, w, 0);
	cells(lwin, MX + (7 + n) * FW, 2, " ", 1, 1);
	memset(s, ' ', w);
	memcpy(s, lmsg, k < w ? k : w);
	cells(lwin, MX, FH + 4, s, w, 1);
}

static void list_status(const char *msg)
{
	snprintf(lmsg, sizeof(lmsg), " %s", msg);
	if (lwin >= 0)
		list_top();
}

static void list_draw_all(void)
{
	nug_fill(lwin, 0, 0, lW, lH, NUG_WHITE);
	nug_fill(lwin, 0, LB_Y0 - 1, lW, LB_Y0, NUG_BLACK);
	nug_fill(lwin, lW - SBW, LB_Y1, lW, LB_Y1 + 1, NUG_BLACK);
	bar_frame(lwin, lW - SBW, LB_Y0, LB_Y1, 0);
	grow_box(lwin, lW, lH, LB_Y1 + 1);
	list_top();
	list_draw_rows();
}

static void list_open(void)
{
	if (lwin >= 0)
		return;
	if (!lres && !(lres = malloc(LMAX * sizeof(*lres))))
		return;
	if (state < 3)		/* (what it says, as things are now) */
		list_status("Connect first: choose a network from the Servers menu.");
	else if (!lwait && (!lmsg[0] || !strncmp(lmsg, " Connect", 8) || !strncmp(lmsg, " Not", 4)))
		list_status("Return: the busiest channels. Or type part of a name.");
	if (!lW) {
		lW = fv ? fv->W : 500;
		lH = LY0 + 18 * FH + 16;
	}
	lwin = nug_window(lW, lH, NUG_REDRAWS | NUG_GROW | NUG_OWN_GROW, "Find Channels");
	if (lwin >= 0)
		nug_min_size(lwin, 300, LY0 + 4 * FH + 16);
	else
		add(fv ? fv->cur : 0, "-- Too many windows: close one first.");
	list_layout();
}

static void list_close(void)
{
	if (lwin >= 0)
		nug_close(lwin);
	lwin = -1;
	lwait = 0;
}

/* Return in the window: a full name joins it; else a LIST, filtered by the
 * server (busy networks have tens of thousands of channels: over SLIP at
 * 9600 baud, minutes) */
/*
 * A join you asked for: its channel shown at once, saying it's coming --
 * the server's answer, over a slow line from a busy server, took seconds,
 * and till then nothing showed. Its answer (or its error, a 4xx: to the
 * channel in front) comes to it there.
 */
static void user_join(const char *name)
{
	char c[64];
	int b;

	snprintf(c, sizeof(c), "%s%s", is_chan(name) ? "" : "#", name);
	send_line("JOIN %s", c);
	b = open_buf(c);
	if (b <= 0)
		return;
	if (!bufs[b].names_done)
		add(b, "-- Joining %s...", c);
	if (fv && !shown_anywhere(b))
		switch_to(fv, b);
}

static void list_search(void)
{
	char q[44];

	if (state < 3) {
		list_status("Connect first: choose a network from the Servers menu.");
		return;
	}
	memcpy(q, lq, lqn);
	q[lqn] = 0;
	if (is_chan(q) && !strchr(q, '*')) {
		list_close();
		user_join(q);
		return;
	}
	nlres = ltop = 0;
	lwait = 1;
	list_draw_rows();
	if (lqn) {
		send_line("LIST *%s*", q[0] == '#' ? q + 1 : q);
		list_status("Searching...");
	} else {
		send_line("LIST >100");
		list_status("Finding the busiest channels...");
	}
}

static int lres_cmp(const void *a, const void *b)
{
	return ((const struct lres *)b)->users - ((const struct lres *)a)->users;
}

/* a 322: one channel; kept if it matches (servers that don't filter) */
static void list_got(const char *ch, int users, const char *topic)
{
	struct lres *L;
	char q[44];

	if (nlres == LMAX)
		return;
	memcpy(q, lq, lqn);
	q[lqn] = 0;
	if (lqn && !strcasestr(ch, q[0] == '#' ? q + 1 : q))
		return;
	if (!lqn && users < 100)
		return;
	L = &lres[nlres++];
	snprintf(L->name, sizeof(L->name), "%s", ch);
	clean(topic, L->topic, sizeof(L->topic));
	L->users = users;
	if (lwin >= 0 && nlres - 1 - ltop < lnrows)
		list_row(nlres - 1 - ltop);
}

static void list_end(void)
{
	char m[MAXC];

	lwait = 0;
	qsort(lres, nlres, sizeof(*lres), lres_cmp);
	if (nlres)
		snprintf(m, sizeof(m), "%d channel%s. Click one to join it.", nlres,
			 nlres == 1 ? "" : "s");
	else
		snprintf(m, sizeof(m), "None found.");
	list_status(m);
	if (lwin >= 0)
		list_draw_rows();
}

static void list_to(int top)
{
	if (top > nlres - lnrows)
		top = nlres - lnrows;
	if (top < 0)
		top = 0;
	if (top == ltop)
		return;
	ltop = top;
	list_draw_rows();
}

static void list_typed(const char *k, int n)
{
	int i, changed = 0;

	for (i = 0; i < n; i++) {
		unsigned char c = k[i];

		if (c == 033 && i + 2 < n && k[i + 1] == '[') {
			list_to(ltop + (k[i + 2] == 'A' ? -lnrows : k[i + 2] == 'B' ? lnrows : 0));
			i += 2;
		} else if (c == '\r' || c == '\n') {
			list_search();
			return;
		} else if (c == 8 || c == 127) {
			if (lqn) {
				lqn--;
				changed = 1;
			}
		} else if (c >= 32 && c < 127 && lqn < (int)sizeof(lq)) {
			lq[lqn++] = c;
			changed = 1;
		}
	}
	if (changed)
		list_top();
}

/* ---- scroll bars held: the talk's, the users', the list's ---- */

enum { BAR_TALK, BAR_USERS = MAXV, BAR_LIST = 2 * MAXV };

static struct { int on, bar, part, y, dy; long long next; } held;

/* bar's window, place, and where it's scrolled to of how far, a page */
static int bar_geom(int bar, int *x, int *y0, int *y1, int *pos, int *max, int *page)
{
	struct view *v = bar < BAR_LIST ? &views[bar % MAXV] : NULL;

	if (bar == BAR_LIST) {
		*x = lW - SBW, *y0 = LB_Y0, *y1 = LB_Y1;
		*pos = ltop, *max = nlres - lnrows, *page = lnrows;
		return lwin;
	}
	*y0 = BAR_Y0, *y1 = BAR_Y1(v);
	if (bar < BAR_USERS) {
		*x = v->tsx;
		*max = talk_max(v);
		*pos = *max - v->sb;
		*page = v->rows - 1;
	} else {
		*x = v->usx;
		*max = is_chan(bufs[v->cur].name) ? ulist_n(v) - urows(v) : 0;
		*pos = v->mtop;
		*page = urows(v) - 1;
	}
	return v->win;
}

static void bar_set(int bar, int pos)
{
	struct view *v = bar < BAR_LIST ? &views[bar % MAXV] : NULL;

	if (bar == BAR_LIST)
		list_to(pos);
	else if (bar < BAR_USERS)
		talk_to(v, talk_max(v) - pos);
	else if (pos != v->mtop) {
		v->mtop = pos;
		draw_users(v);		/* (it clamps) */
	}
}

/* one step of what's held (an arrow, the gray), if the pointer's still on it */
static void bar_step(void)
{
	int x, y0, y1, pos, max, page, ty;

	bar_geom(held.bar, &x, &y0, &y1, &pos, &max, &page);
	ty = bar_thumb(y0, y1, pos, max);
	if (held.part != bar_hit(held.y, y0, y1, ty))
		return;			/* (the thumb's come to the pointer) */
	if (page < 1)
		page = 1;
	bar_set(held.bar, pos + (held.part == H_UP ? -1 : held.part == H_DN ? 1 :
				 held.part == H_PUP ? -page : page));
}

static void bar_down(int bar, int y)
{
	int x, y0, y1, pos, max, page, ty;

	bar_geom(bar, &x, &y0, &y1, &pos, &max, &page);
	ty = bar_thumb(y0, y1, pos, max);
	held.on = 1;
	held.bar = bar;
	held.y = y;
	held.part = bar_hit(y, y0, y1, ty);
	held.dy = y - ty;
	held.next = now_ms() + 350;
	if (held.part == H_THUMB || held.part == H_NONE)
		return;
	bar_step();
}

static void bar_drag(int y)
{
	int x, y0, y1, pos, max, page, track;

	held.y = y;
	if (held.part != H_THUMB)
		return;
	bar_geom(held.bar, &x, &y0, &y1, &pos, &max, &page);
	track = y1 - y0 - 3 * SBW;
	if (track > 0 && max > 0)
		bar_set(held.bar, (int)((long)(y - held.dy - y0 - SBW) * max + track / 2) / track);
}

/* the window's bars: which, at x, y (-1 none) */
static int view_bar(struct view *v, int x, int y)
{
	if (y < BAR_Y0 || y >= BAR_Y1(v))
		return -1;
	if (x >= v->tsx && x < v->tsx + SBW)
		return BAR_TALK + view_n(v);
	if (v->ucols && x >= v->usx)
		return BAR_USERS + view_n(v);
	return -1;
}

/* ---- forms: Settings, and Custom (a server of your own) ---- */

enum { C_FIELD, C_CHECK, C_BUTTON, C_LABEL };

struct ctl {
	char kind, secret;
	short x, y, w;		/* (a field's w: cells; a button's: pixels) */
	const char *label;
	char *buf;
	short max;
	int *flag;
	int id;
};

#define MAXCTL	28
struct form {
	int win, W, H, n, focus, held, def, cancel;
	struct nf fe;				/* the field typed in (nugfield.h) */
	int fdrag;				/* (selecting in it, the button down) */
	struct ctl c[MAXCTL];
	void (*done)(int id);			/* a button */
	void (*extra)(int x, int y);		/* a click elsewhere */
	void (*draw_extra)(void);
};
static struct form fs = { -1 }, fc = { -1 };	/* Settings, Custom */

#define FLD_H	(FH + 4)

/* (the field in focus: its text, to type in, all of it selected) */
static void form_fe(struct form *f)
{
	struct ctl *c = &f->c[f->focus];

	nf_init(&f->fe, c->buf, c->max);
	f->fe.a = 0;
}

static struct ctl *ctl_add(struct form *f, int kind, int x, int y, int w, const char *label)
{
	struct ctl *c = &f->c[f->n++];

	memset(c, 0, sizeof(*c));
	c->kind = kind, c->x = x, c->y = y, c->w = w, c->label = label;
	return c;
}

static void field(struct form *f, int x, int y, int w, char *buf, int max, int secret)
{
	struct ctl *c = ctl_add(f, C_FIELD, x, y, w, NULL);

	c->buf = buf, c->max = max, c->secret = secret;
}

static void label(struct form *f, int x, int y, const char *s)
{
	ctl_add(f, C_LABEL, x, y, 0, s);
}

static void check(struct form *f, int x, int y, int *v, const char *s)
{
	ctl_add(f, C_CHECK, x, y, 0, s)->flag = v;
}

static void button(struct form *f, int x, int y, int w, const char *s, int id)
{
	ctl_add(f, C_BUTTON, x, y, w, s)->id = id;
}

static void ctl_draw(struct form *f, int i)
{
	struct ctl *c = &f->c[i];
	int w = f->win;

	if (c->kind == C_LABEL) {
		stext(w, c->x, c->y + (FLD_H - SFH) / 2, c->label);
	} else if (c->kind == C_FIELD) {
		char s[MAXC];
		unsigned char inv[MAXC];
		int n = strlen(c->buf), k, j;

		memset(s, ' ', c->w);
		memset(inv, 0, c->w);
		if (i == f->focus)		/* (its selection, or the caret) */
			nf_cells(&f->fe, c->w, 1, s, inv);
		else
			memcpy(s, c->buf, n < c->w ? n : c->w);
		j = i == f->focus ? f->fe.len - f->fe.top : n;	/* (a password's: as stars) */
		for (k = 0; c->secret && k < c->w && k < j; k++)
			s[k] = '*';
		nug_frame(w, c->x, c->y, c->x + c->w * FW + 6, c->y + FLD_H);
		for (k = 0; k < c->w; k = j) {	/* (runs: inverted, or not) */
			for (j = k + 1; j < c->w && inv[j] == inv[k]; j++)
				;
			cells(w, c->x + 3 + k * FW, c->y + 2, s + k, j - k, inv[k]);
		}
	} else if (c->kind == C_CHECK) {
		int y = c->y + 2;

		nug_fill(w, c->x, y, c->x + 12, y + 12, NUG_WHITE);
		nug_frame(w, c->x, y, c->x + 12, y + 12);
		if (*c->flag) {
			int k;

			for (k = 0; k < 10; k++) {
				nug_fill(w, c->x + 1 + k, y + 1 + k, c->x + 2 + k, y + 2 + k, NUG_BLACK);
				nug_fill(w, c->x + 10 - k, y + 1 + k, c->x + 11 - k, y + 2 + k, NUG_BLACK);
			}
		}
		stext(w, c->x + 17, y + (12 - SFH) / 2 + 1, c->label);
	} else {
		int x = c->x, y = c->y, x1 = x + c->w, y1 = y + 20, tw = nug_text_w(NUG_SYSTEM,
					c->label, strlen(c->label)), on = f->held == i;

		nug_fill(w, x - 3, y - 3, x1 + 3, y1 + 3, NUG_WHITE);
		nug_fill(w, x, y, x1, y1, on ? NUG_BLACK : NUG_WHITE);
		nug_frame(w, x, y, x1, y1);
		if (c->id == f->def) {
			nug_frame(w, x - 2, y - 2, x1 + 2, y1 + 2);
			nug_frame(w, x - 3, y - 3, x1 + 3, y1 + 3);
		}
		nug_text(w, x + (c->w - tw) / 2, y + (20 - SFH) / 2, NUG_SYSTEM,
			 on ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, c->label, strlen(c->label));
	}
}

static void form_draw(struct form *f)
{
	int i;

	nug_fill(f->win, 0, 0, f->W, f->H, NUG_WHITE);
	for (i = 0; i < f->n; i++)
		ctl_draw(f, i);
	if (f->draw_extra)
		f->draw_extra();
}

static void form_focus(struct form *f, int i)
{
	int was = f->focus;

	f->focus = i;
	form_fe(f);
	if (was >= 0 && was != i)
		ctl_draw(f, was);
	ctl_draw(f, i);
}

/* Tab, Shift-Tab: the next field, or the one before */
static void form_tab(struct form *f, int d)
{
	int i = f->focus;

	do
		i = (i + d + f->n) % f->n;
	while (f->c[i].kind != C_FIELD && i != f->focus);
	form_focus(f, i);
}

static void form_key(struct form *f, const char *k, int n)
{
	int i, changed = 0, used;

	for (i = 0; i < n; i += used ? used : 1) {
		unsigned char ch = k[i];

		used = 0;
		if (ch == 033 && n == 1) {
			f->done(f->cancel);
			return;
		} else if (ch == '\r' || ch == '\n') {
			f->done(f->def);
			return;
		} else if (ch == '\t') {
			form_tab(f, nug_mods() & NUG_MOD_SHIFT ? -1 : 1);
		} else if (ch == 'U' - '@') {
			nf_set(&f->fe, "");
			changed = 1;
		} else if (nf_key(&f->fe, k + i, n - i, &used))
			changed = 1;
	}
	if (changed)
		ctl_draw(f, f->focus);
}

static int ctl_at(struct form *f, int x, int y)
{
	int i;

	for (i = 0; i < f->n; i++) {
		struct ctl *c = &f->c[i];
		int x1 = c->kind == C_FIELD ? c->x + c->w * FW + 6 : c->kind == C_BUTTON ? c->x + c->w :
			 c->kind == C_CHECK ? c->x + 17 + nug_text_w(NUG_SYSTEM, c->label,
						strlen(c->label)) : c->x;
		int y1 = c->kind == C_BUTTON ? c->y + 20 : c->y + FLD_H;

		if (c->kind != C_LABEL && x >= c->x && x < x1 && y >= c->y && y < y1)
			return i;
	}
	return -1;
}

static void form_down(struct form *f, int x, int y, int clicks)
{
	int i = ctl_at(f, x, y);
	struct ctl *c;

	if (i < 0) {
		if (f->extra)
			f->extra(x, y);
		return;
	}
	c = &f->c[i];
	if (c->kind == C_FIELD) {	/* (a selection's start: dragged on) */
		if (i != f->focus)
			form_focus(f, i);
		if (nug_mods() & NUG_MOD_SHIFT)
			nf_shift(&f->fe, nf_cell_index(&f->fe, (x - c->x - 3 + FW / 2) / FW));
		else
			nf_down(&f->fe, nf_cell_index(&f->fe, (x - c->x - 3 + FW / 2) / FW), clicks);
		f->fdrag = 1;
		ctl_draw(f, i);
	} else if (c->kind == C_CHECK) {
		*c->flag = !*c->flag;
		ctl_draw(f, i);
	} else if (c->kind == C_BUTTON) {
		f->held = i;
		ctl_draw(f, i);
	}
}

/* (a field's selection, dragged) */
static void form_drag(struct form *f, int x)
{
	struct ctl *c = &f->c[f->focus];

	if (nf_drag(&f->fe, nf_cell_index(&f->fe, (x - c->x - 3 + FW / 2) / FW)))
		ctl_draw(f, f->focus);
}

static void form_up(struct form *f, int x, int y)
{
	int i = f->held;

	f->fdrag = 0;
	if (i < 0)
		return;
	f->held = -1;
	ctl_draw(f, i);
	if (ctl_at(f, x, y) == i)
		f->done(f->c[i].id);
}

static int form_open(struct form *f, int W, int H, const char *title)
{
	f->W = W, f->H = H;
	f->held = -1;
	f->win = nug_window(W, H, NUG_REDRAWS, title);
	if (f->win < 0)
		add(fv ? fv->cur : 0, "-- Too many windows: close one first.");
	return f->win;
}

static void form_close(struct form *f)
{
	if (f->win >= 0)
		nug_close(f->win);
	f->win = -1;
}

/* ---- Settings ---- */

static struct cfg ed;			/* (what's being changed) */
static int ed_sel;			/* the server shown */
enum { B_SAVE = 1, B_CANCEL, B_CONNECT };
#define SL_X	8
#define SL_Y	138
#define SL_W	(18 * FW + 4)
static int sf0;				/* the first of the server's fields */

static void st_list_row(int i)
{
	char s[20];
	const char *n = ed.s[i].name[0] ? ed.s[i].name : ed.s[i].host[0] ? ed.s[i].host : "-";

	snprintf(s, sizeof(s), " %-17.17s", n);
	cells(fs.win, SL_X + 2, SL_Y + 2 + i * FH, s, 18, i == ed_sel);
}

static void st_list(void)
{
	int i;

	nug_frame(fs.win, SL_X, SL_Y, SL_X + SL_W, SL_Y + NSRV * FH + 4);
	for (i = 0; i < NSRV; i++)
		st_list_row(i);
}

/* the server's fields, onto slot i */
static void st_bind(int i)
{
	struct srv *S = &ed.s[i];
	struct ctl *c = &fs.c[sf0];

	c[0].buf = S->name, c[1].buf = S->host, c[2].buf = S->port;
	c[3].buf = S->pass, c[4].buf = S->ns, c[5].buf = S->join;
}

static void st_click(int x, int y)
{
	int i = (y - SL_Y - 2) / FH, was = ed_sel, k;

	if (x < SL_X || x >= SL_X + SL_W || y < SL_Y + 2 || i >= NSRV)
		return;
	ed_sel = i;
	st_bind(i);
	st_list_row(was);
	st_list_row(i);
	if (fs.focus >= sf0 && fs.focus < sf0 + 6)
		form_fe(&fs);
	for (k = 0; k < 6; k++)
		ctl_draw(&fs, sf0 + k);
}

static void st_done(int id)
{
	int i;

	if (id == B_SAVE) {
		for (i = 0; i < NSRV; i++)	/* (a name, or the address as it) */
			if (!ed.s[i].name[0] && ed.s[i].host[0])
				snprintf(ed.s[i].name, sizeof(ed.s[i].name), "%s", ed.s[i].host);
		i = ed.users != cfg.users || ed.stamps != cfg.stamps;
		cfg = ed;
		if (state > 0 && conn.host[0]) {
			int si = srv_find_cur();

			if (si >= 0)
				conn = cfg.s[si];
		}
		serv_menu();
		chan_menu();
		if (i) {			/* (the windows laid out again) */
			int k;

			for (k = 0; k < MAXV; k++)
				if (views[k].win >= 0) {
					layout(&views[k]);
					draw_all(&views[k]);
				}
		}
		if (state < 2 && cfg.nick[0] && strcmp(nick, cfg.nick)) {
			snprintf(nick, sizeof(nick), "%s", cfg.nick);
			status_all();
		} else if (state >= 2 && cfg.nick[0] && strcasecmp(nick, cfg.nick))
			send_line("NICK %s", cfg.nick);
		prefs_save();
	}
	form_close(&fs);
}

static void st_draw_extra(void)
{
	nug_fill(fs.win, 0, 115, fs.W, 116, NUG_BLACK);
	st_list();
}

static int sw(const char *t) { return nug_text_w(NUG_SYSTEM, t, strlen(t)); }

static int max_w(const char *const *t, int n)
{
	int i, m = 0;

	for (i = 0; i < n; i++)
		if (sw(t[i]) > m)
			m = sw(t[i]);
	return m;
}

static void settings_open(int sel)
{
	static const char *const top[] = { "Nickname", "Real name", "Quit message" };
	static const char *const srv[] = { "Name", "Address", "Port", "Server password",
					   "NickServ password", "Join channels" };
	struct form *f = &fs;
	int W = 490, fx = 8 + max_w(top, 3) + 10, rx = SL_X + SL_W + 12, sx = rx + max_w(srv, 6) + 10;
	int y, x2, k, cols;

	if (f->win >= 0)
		return;
	ed = cfg;
	if (!ed.nick[0])			/* (the one you have now) */
		snprintf(ed.nick, sizeof(ed.nick), "%s", nick);
	ed_sel = sel;
	f->n = 0;
	f->done = st_done;
	f->extra = st_click;
	f->draw_extra = st_draw_extra;
	f->def = B_SAVE, f->cancel = B_CANCEL;
	y = 6;
	label(f, 8, y, top[0]);
	field(f, fx, y, 15, ed.nick, sizeof(ed.nick), 0);
	x2 = fx + 15 * FW + 6 + 14;
	label(f, x2, y, "Second choice");
	x2 += sw("Second choice") + 10;
	field(f, x2, y, (W - 8 - x2 - 6) / FW, ed.alt, sizeof(ed.alt), 0);
	y += 20;
	cols = (W - 8 - fx - 6) / FW;
	label(f, 8, y, top[1]);
	field(f, fx, y, cols < 40 ? cols : 40, ed.real, sizeof(ed.real), 0);
	y += 20;
	label(f, 8, y, top[2]);
	field(f, fx, y, cols, ed.quit, sizeof(ed.quit), 0);
	y += 22;
	x2 = W / 2;
	check(f, 8, y, &ed.stamps, "Times on lines");
	check(f, x2, y, &ed.joins, "Joins and quits");
	y += 15;
	check(f, 8, y, &ed.beep, "Beep at my nickname");
	check(f, x2, y, &ed.again, "Connect again if dropped");
	y += 15;
	check(f, 8, y, &ed.start, "Connect to the last server at start");
	label(f, SL_X, 119, "Servers (the Servers menu):");
	y = SL_Y;
	for (k = 0; k < 6; k++)
		label(f, rx, y + k * 20, srv[k]);
	cols = (W - 8 - sx - 6) / FW;
	sf0 = f->n;			/* (the server's six fields, in a row: st_bind) */
	field(f, sx, y, 20, NULL, sizeof(ed.s[0].name), 0);
	field(f, sx, y + 20, cols, NULL, sizeof(ed.s[0].host), 0);
	field(f, sx, y + 40, 6, NULL, sizeof(ed.s[0].port), 0);
	field(f, sx, y + 60, 20, NULL, sizeof(ed.s[0].pass), 1);
	field(f, sx, y + 80, 20, NULL, sizeof(ed.s[0].ns), 1);
	field(f, sx, y + 100, cols, NULL, sizeof(ed.s[0].join), 0);
	st_bind(sel);
	f->W = W;
	f->H = SL_Y + NSRV * FH + 4 + 18;
	button(f, W - 196, f->H - 28, 84, "Cancel", B_CANCEL);
	button(f, W - 96, f->H - 28, 84, "Save", B_SAVE);
	f->focus = 1;			/* (the nickname) */
	form_fe(f);
	form_open(f, f->W, f->H, "NugIRC Settings");
}

/* ---- Custom: a server not in the menu ---- */

static char cu_host[64], cu_port[6], cu_pass[40];

static void cu_done(int id)
{
	if (id == B_CONNECT && cu_host[0]) {
		struct srv S;
		char keep[80];
		int si;

		memset(&S, 0, sizeof(S));
		snprintf(S.host, sizeof(S.host), "%s", cu_host);
		snprintf(S.port, sizeof(S.port), "%s", cu_port[0] ? cu_port : "6667");
		snprintf(S.pass, sizeof(S.pass), "%s", cu_pass);
		snprintf(keep, sizeof(keep), atoi(S.port) == 6667 ? "%s" : "%s:%s", S.host, S.port);
		snprintf(custom, sizeof(custom), "%s", keep);
		si = srv_remember(S.host, S.port, S.pass);
		form_close(&fc);
		again_n = 0;
		if (si >= 0)
			connect_to(&cfg.s[si], cfg.s[si].name[0] ? cfg.s[si].name : cfg.s[si].host);
		else
			connect_to(&S, keep);
		return;
	}
	form_close(&fc);
}

static void custom_open(void)
{
	struct form *f = &fc;
	char *c;

	if (f->win >= 0)
		return;
	snprintf(cu_host, sizeof(cu_host), "%s", custom);
	strcpy(cu_port, "6667");
	cu_pass[0] = 0;
	if ((c = strchr(cu_host, ':'))) {
		*c = 0;
		snprintf(cu_port, sizeof(cu_port), "%s", c + 1);
	}
	f->n = 0;
	f->done = cu_done;
	f->extra = NULL;
	f->draw_extra = NULL;
	f->def = B_CONNECT, f->cancel = B_CANCEL;
	label(f, 10, 8, "Address");
	field(f, 100, 8, 30, cu_host, sizeof(cu_host), 0);
	label(f, 10, 30, "Port");
	field(f, 100, 30, 6, cu_port, sizeof(cu_port), 0);
	label(f, 10, 52, "Password");
	field(f, 100, 52, 20, cu_pass, sizeof(cu_pass), 1);
	button(f, 300 - 196, 82, 84, "Cancel", B_CANCEL);
	button(f, 300 - 96, 82, 84, "Connect", B_CONNECT);
	f->focus = 1;
	form_fe(f);
	form_open(f, 300, 112, "Connect to a Server");
}

static struct form *form_of(int win)
{
	return win < 0 ? NULL : fs.win == win ? &fs : fc.win == win ? &fc : NULL;
}

/* ---- what the server says ---- */

/* the nick in a prefix (nick!user@host) */
static void who_of(const char *pfx, char *out, int max)
{
	int n = strcspn(pfx, "!@");

	if (n >= max)
		n = max - 1;
	memcpy(out, pfx, n);
	out[n] = 0;
}

static void identified(void)
{
	if (join_at)
		join_at = now_ms();	/* (the channels now: as yourself) */
}

static void cap(int np, char **p)
{
	const char *sub = np >= 2 ? p[1] : "", *caps = p[np - 1];

	if (!strcmp(sub, "LS")) {
		static int has;

		if (strstr(caps, "sasl"))
			has = 1;
		if (np >= 4 && !strcmp(p[2], "*"))
			return;		/* (more to come) */
		if (has && conn.ns[0])
			send_line("CAP REQ :sasl");
		else {
			send_line("CAP END");
			sasl = 0;
		}
		has = 0;
	} else if (!strcmp(sub, "ACK") && strstr(caps, "sasl")) {
		send_line("AUTHENTICATE PLAIN");
	} else if (!strcmp(sub, "NAK")) {
		send_line("CAP END");
		sasl = 0;
	}
}

static void topic_set(int b, const char *t)
{
	int i;

	clean(t, bufs[b].topic, sizeof(bufs[b].topic));
	for (i = 0; i < MAXV; i++)
		if (views[i].win >= 0 && views[i].cur == b)
			views[i].tdirty = 1;
}

static void got_line(char *l)
{
	char *pfx = NULL, *cmd, *p[16], *trail = NULL, who[48] = "";
	int np = 0, b, num, i;

	last_rx = now_ms();
	pinged = 0;
	if (*l == ':') {
		pfx = l + 1;
		l = strchr(l, ' ');
		if (!l)
			return;
		*l++ = 0;
		who_of(pfx, who, sizeof(who));
	}
	while (*l == ' ')
		l++;
	cmd = l;
	while (*l && *l != ' ')
		l++;
	while (*l == ' ')
		*l++ = 0;
	while (*l && np < 15) {
		if (*l == ':') {
			trail = l + 1;
			break;
		}
		p[np++] = l;
		while (*l && *l != ' ')
			l++;
		while (*l == ' ')
			*l++ = 0;
	}
	if (trail)
		p[np++] = trail;
	else
		trail = np ? p[np - 1] : "";
	if (!strcmp(cmd, "PING")) {
		send_line("PONG :%s", trail);
		return;
	}
	if (!strcmp(cmd, "PONG"))
		return;
	if (!strcmp(cmd, "CAP") && np >= 2) {
		cap(np, p);
		return;
	}
	if (!strcmp(cmd, "AUTHENTICATE") && !strcmp(trail, "+")) {
		unsigned char a[200];
		char o[280];
		const char *u = want_nick();
		int n = snprintf((char *)a, sizeof(a), "%s%c%s%c%s", u, 0, u, 0, conn.ns);

		b64(a, n < (int)sizeof(a) ? n : (int)sizeof(a) - 1, o);
		send_line("AUTHENTICATE %s", o);
		return;
	}
	if (!strcmp(cmd, "PRIVMSG") && np >= 2) {
		int me_to = !strcasecmp(p[0], nick);
		char *t = p[1];

		b = open_buf(me_to ? who : p[0]);
		if (t[0] == 1) {		/* CTCP */
			char *e = strchr(t + 1, 1);

			if (e)
				*e = 0;
			if (!strncmp(t + 1, "ACTION ", 7)) {
				next_hl = me_to || mentions(t + 8);
				if (next_hl && cfg.beep)
					nug_beep();
				add(b, "* %s %s", who, t + 8);
			} else if (!strcmp(t + 1, "VERSION"))
				send_line("NOTICE %s :\001VERSION NugIRC on Nugget Linux\001", who);
			else if (!strncmp(t + 1, "PING", 4))
				send_line("NOTICE %s :\001%s\001", who, t + 1);
			return;
		}
		next_hl = me_to || mentions(t);
		if (next_hl && cfg.beep)
			nug_beep();
		add(b, "<%s> %s", who, t);
		return;
	}
	if (!strcmp(cmd, "NOTICE") && np >= 2) {
		b = pfx && strchr(pfx, '!') && find_buf(p[0]) > 0 ? find_buf(p[0]) : fv ? fv->cur : 0;
		if (p[1][0] == 1)
			return;
		if (!strcasecmp(who, "NickServ") && (strcasestr(p[1], "now identified") ||
						     strcasestr(p[1], "now logged in") ||
						     strcasestr(p[1], "recognized")))
			identified();
		add(b, "-%s- %s", who[0] ? who : "*", p[1]);
		return;
	}
	if (!strcmp(cmd, "JOIN") && np >= 1) {
		int me = !strcasecmp(who, nick);

		b = open_buf(p[0]);
		if (me || cfg.joins)
			add(b, "--> %s has joined %s", who, p[0]);
		mem_add(&bufs[b], who);
		users_changed(b);
		if (me) {
			chan_remember(p[0]);
			if (!shown_anywhere(b))
				switch_to(fv, b);
		}
		return;
	}
	if (!strcmp(cmd, "PART") && np >= 1) {
		int me = !strcasecmp(who, nick);

		b = find_buf(p[0]);
		if (me) {
			chan_forget(p[0]);
			if (b > 0)
				close_buf(b);
			return;
		}
		if (b > 0) {
			if (cfg.joins)
				add(b, "<-- %s has left%s%s", who, np > 1 ? ": " : "", np > 1 ? p[1] : "");
			mem_del(&bufs[b], who);
			users_changed(b);
		}
		return;
	}
	if (!strcmp(cmd, "QUIT")) {		/* in each channel they were in */
		int seen = 0;

		for (i = 1; i < nbufs; i++)
			if (mem_del(&bufs[i], who)) {
				if (cfg.joins)
					add(i, "<-- %s has quit%s%s", who, np ? ": " : "", np ? trail : "");
				users_changed(i);
				seen = 1;
			}
		if (!seen && find_buf(who) > 0)
			add(find_buf(who), "<-- %s has quit", who);
		return;
	}
	if (!strcmp(cmd, "NICK") && np >= 1) {
		int me = !strcasecmp(who, nick);

		if (me) {
			snprintf(nick, sizeof(nick), "%s", p[0]);
			status_all();
			if (!strcasecmp(nick, want_nick()) && conn.ns[0] && !sasl_ok && regain_at < 0) {
				send_line("PRIVMSG NickServ :IDENTIFY %s", conn.ns);
				regain_at = 0;
			}
		}
		for (i = 1; i < nbufs; i++) {
			int k = mem_find(&bufs[i], who);

			if (k >= 0) {
				char s[64];
				int pre = bare(bufs[i].mem[k]) - bufs[i].mem[k];

				snprintf(s, sizeof(s), "%.*s%s", pre, bufs[i].mem[k], p[0]);
				mem_del(&bufs[i], who);
				mem_add(&bufs[i], s);
				if (cfg.joins || me)
					add(i, "-- %s is now %s", who, p[0]);
				users_changed(i);
			}
		}
		if ((b = find_buf(who)) > 0) {	/* (a talk with them: their new name) */
			snprintf(bufs[b].name, sizeof(bufs[b].name), "%s", p[0]);
			for (i = 0; i < MAXV; i++)
				if (views[i].win >= 0 && views[i].cur == b)
					view_title(&views[i]);
			chan_menu();
		}
		if (me)
			add(0, "-- You're now %s", p[0]);
		return;
	}
	if (!strcmp(cmd, "KICK") && np >= 2) {
		b = find_buf(p[0]);
		next_hl = !strcasecmp(p[1], nick);
		add(b > 0 ? b : 0, "<-- %s was kicked from %s by %s%s%s", p[1], p[0], who,
		    np > 2 ? ": " : "", np > 2 ? p[2] : "");
		if (b > 0) {
			mem_del(&bufs[b], p[1]);
			users_changed(b);
		}
		return;
	}
	if (!strcmp(cmd, "MODE") && np >= 2 && is_chan(p[0]) && (b = find_buf(p[0])) > 0) {
		const char *m = p[1];
		int on = 1, a = 2;

		for (; *m; m++) {
			if (*m == '+' || *m == '-') {
				on = *m == '+';
				continue;
			}
			if (strchr("ovhaq", *m) && a < np)
				mem_mode(&bufs[b], p[a++], *m == 'v' ? '+' : *m == 'h' ? '%' : '@', on);
			else if (strchr("beIk", *m) || (*m == 'l' && on))
				a++;
		}
		{
			char ms[120];
			int k = 0, x;

			for (x = 1; x < np && k < (int)sizeof(ms) - 2; x++)
				k += snprintf(ms + k, sizeof(ms) - k, "%s%s", x > 1 ? " " : "", p[x]);
			add(b, "-- %s sets mode %s", who, ms);
		}
		users_changed(b);
		return;
	}
	if (!strcmp(cmd, "TOPIC") && np >= 2) {
		b = find_buf(p[0]);
		if (b > 0)
			topic_set(b, p[1]);
		add(b > 0 ? b : 0, "-- %s set the topic: %s", who, p[1]);
		return;
	}
	if (!strcmp(cmd, "ERROR")) {
		add(0, "-- %s", trail);
		disconnect(NULL, 0);
		return;
	}
	num = atoi(cmd);
	if (!num)
		return;
	if (num == 1) {				/* welcome: logged in */
		state = 3;
		again_n = 0;
		if (np >= 1)
			snprintf(nick, sizeof(nick), "%s", p[0]);
		if (sasl) {			/* (no CAP answer came: done with it) */
			send_line("CAP END");
			sasl = 0;
		}
		add(0, "-- %s", trail);
		add(0, "-- Logged in. Channel > Find Channels (Command-F) to find one to join.");
		join_at = now_ms();
		if (conn.ns[0] && strcasecmp(nick, want_nick())) {
			/* (yours is taken: it's freed, then taken back, then identified) */
			send_line("PRIVMSG NickServ :GHOST %s %s", want_nick(), conn.ns);
			regain_at = now_ms() + 3000;
		} else if (conn.ns[0] && !sasl_ok)
			send_line("PRIVMSG NickServ :IDENTIFY %s", conn.ns);
		if (conn.ns[0] && !sasl_ok)
			join_at = now_ms() + 5000;	/* (or once NickServ says) */
		status_all();
		chan_menu();
		serv_menu();
		list_status("Return: the busiest channels. Or type part of a name.");
		return;
	}
	if (num == 903) {			/* SASL: in */
		sasl_ok = 1;
		sasl = 0;
		add(0, "-- Identified to NickServ.");
		send_line("CAP END");
		return;
	}
	if (num >= 902 && num <= 907 && num != 903) {
		if (num == 904 || num == 905 || num == 902)
			add(0, "-- NickServ didn't take the password (Settings: NickServ pass.).");
		if (sasl) {
			send_line("CAP END");
			sasl = 0;
		}
		return;
	}
	if (num == 900) {			/* logged in to an account */
		identified();
		return;
	}
	if ((num == 433 || num == 432) && state == 2) {	/* the nick's taken */
		int n = strlen(nick);

		if (!tried_alt && cfg.alt[0] && strcasecmp(nick, cfg.alt)) {
			snprintf(nick, sizeof(nick), "%s", cfg.alt);
			tried_alt = 1;
		} else if (n < (int)sizeof(nick) - 1) {
			nick[n] = '_';
			nick[n + 1] = 0;
		}
		add(0, "-- That nickname's taken: trying %s", nick);
		send_line("NICK %s", nick);
		return;
	}
	if (num == 332 && np >= 3) {		/* a channel's topic */
		b = find_buf(p[1]);
		if (b > 0)
			topic_set(b, p[2]);
		add(b > 0 ? b : 0, "-- Topic: %s", p[2]);
		return;
	}
	if (num == 353 && np >= 4) {		/* who's there: into its users */
		char *s = p[3], *e;

		b = find_buf(p[2]);
		if (b <= 0)
			return;
		if (bufs[b].names_done) {
			mem_clear(&bufs[b]);
			bufs[b].names_done = 0;
		}
		while (*s) {
			e = strchr(s, ' ');
			if (e)
				*e = 0;
			if (*s)
				mem_add(&bufs[b], s);
			if (!e)
				break;
			s = e + 1;
		}
		return;
	}
	if (num == 366 && np >= 2) {		/* the end of them */
		b = find_buf(p[1]);
		if (b > 0) {
			bufs[b].names_done = 1;
			users_changed(b);
		}
		return;
	}
	if (num == 321)				/* LIST's start */
		return;
	if (num == 322 && np >= 3) {		/* LIST: a channel */
		if (lwait)
			list_got(p[1], atoi(p[2]), np >= 4 ? p[3] : "");
		return;
	}
	if (num == 323) {			/* LIST's end */
		if (lwait)
			list_end();
		return;
	}
	if (num == 333 || num == 4 || num == 5)
		return;
	/* the rest: what it says, in the server's buffer (or the one in front) */
	add(num >= 400 && fv ? fv->cur : 0, "-- %s", trail);
}

static void read_sock(void)
{
	int k = read(sock, ibuf + ilen, sizeof(ibuf) - 1 - ilen), i, a = 0;

	if (k <= 0) {
		if (k < 0 && (errno == EAGAIN || errno == EINTR))
			return;
		add(0, "-- The server closed the connection.");
		disconnect(NULL, 0);
		return;
	}
	ilen += k;
	for (i = 0; i < ilen; i++)
		if (ibuf[i] == '\n') {
			ibuf[i] = 0;
			if (i > a && ibuf[i - 1] == '\r')
				ibuf[i - 1] = 0;
			got_line(ibuf + a);
			if (sock < 0)
				return;
			a = i + 1;
		}
	if (a == 0 && ilen == (int)sizeof(ibuf) - 1)	/* (a line too long: dropped) */
		a = ilen;
	memmove(ibuf, ibuf + a, ilen - a);
	ilen -= a;
}

/* ---- what's typed ---- */

static void command(struct view *v, char *s)
{
	char *arg = strchr(s, ' ');
	const char *to = bufs[v->cur].name;

	if (arg)
		*arg++ = 0;
	else
		arg = "";
	while (*arg == ' ')
		arg++;
	if (!strcasecmp(s, "join") || !strcasecmp(s, "j")) {
		if (*arg)
			user_join(arg);
		else
			list_open();
	} else if (!strcasecmp(s, "part") || !strcasecmp(s, "leave")) {
		if (v->cur > 0 && is_chan(to))
			send_line("PART %s :%s", to, *arg ? arg : "Bye");
		else
			close_buf(v->cur);
	} else if (!strcasecmp(s, "close")) {
		if (v->cur > 0 && is_chan(to)) {
			chan_forget(to);
			send_line("PART %s", to);
		}
		close_buf(v->cur);
	} else if (!strcasecmp(s, "msg") || !strcasecmp(s, "query")) {
		char *t = strchr(arg, ' ');
		int b;

		if (t)
			*t++ = 0;
		if (!*arg)
			return;
		b = open_buf(arg);
		switch_to(v, b);
		if (t && *t) {
			send_line("PRIVMSG %s :%s", arg, t);
			add(b, "<%s> %s", nick, t);
		}
	} else if (!strcasecmp(s, "ns") || !strcasecmp(s, "cs")) {
		if (*arg) {
			if (s[0] == 'n' || s[0] == 'N') {
				const char *p = arg;

				if (!strncasecmp(p, "identify ", 9))
					p += 9;
				else if (!strncasecmp(p, "id ", 3))
					p += 3;
				else
					p = NULL;
				if (p) {
					const char *pw, *sp;

					while (*p == ' ')
						p++;
					sp = strchr(p, ' ');
					if (sp) {
						while (*sp == ' ')
							sp++;
						pw = *sp ? sp : p;
					} else
						pw = p;
					if (*pw) {
						int si = srv_find_cur();
						size_t n = strcspn(pw, " \t\r\n");

						if (n >= sizeof(conn.ns))
							n = sizeof(conn.ns) - 1;
						memcpy(conn.ns, pw, n);
						conn.ns[n] = 0;
						if (si >= 0 && strcmp(cfg.s[si].ns, conn.ns)) {
							snprintf(cfg.s[si].ns, sizeof(cfg.s[si].ns), "%s", conn.ns);
							prefs_save();
						}
					}
				}
			}
			send_line("PRIVMSG %s :%s", s[0] == 'n' || s[0] == 'N' ? "NickServ" : "ChanServ", arg);
		}
	} else if (!strcasecmp(s, "me")) {
		if (v->cur > 0) {
			send_line("PRIVMSG %s :\001ACTION %s\001", to, arg);
			add(v->cur, "* %s %s", nick, arg);
		}
	} else if (!strcasecmp(s, "nick")) {
		if (!*arg)
			return;
		snprintf(cfg.nick, sizeof(cfg.nick), "%s", arg);
		prefs_save();
		if (state >= 2)
			send_line("NICK %s", arg);
		else {
			snprintf(nick, sizeof(nick), "%s", arg);
			add(0, "-- You'll be %s.", nick);
			status_all();
		}
	} else if (!strcasecmp(s, "topic")) {
		if (v->cur > 0)
			send_line(*arg ? "TOPIC %s :%s" : "TOPIC %s", to, arg);
	} else if (!strcasecmp(s, "names")) {
		if (v->cur > 0)
			send_line("NAMES %s", to);
	} else if (!strcasecmp(s, "whois")) {
		if (*arg)
			send_line("WHOIS %s", arg);
	} else if (!strcasecmp(s, "away")) {
		send_line(*arg ? "AWAY :%s" : "AWAY", arg);
	} else if (!strcasecmp(s, "list")) {
		list_open();
	} else if (!strcasecmp(s, "server") || !strcasecmp(s, "connect")) {
		if (*arg) {
			again_n = 0;
			server_named(arg);
		}
	} else if (!strcasecmp(s, "quit") || !strcasecmp(s, "disconnect")) {
		disconnect(*arg ? arg : NULL, 1);
	} else if (!strcasecmp(s, "raw") || !strcasecmp(s, "quote")) {
		send_line("%s", arg);
	} else
		add(v->cur, "-- No such command: /%s (Help, in the menu bar, has them)", s);
}

static void enter(struct view *v)
{
	char s[INMAX + 1];

	strcpy(s, v->f.s);
	nf_set(&v->f, "");
	v->idirty = 1;
	talk_to(v, 0);			/* (back to the bottom) */
	if (!s[0])
		return;
	if (s[0] == '/' && s[1] != '/') {
		command(v, s + 1);
		return;
	}
	if (v->cur == 0) {
		add(0, "-- Join a channel to talk: Channel > Find Channels, or /join #channel");
		return;
	}
	if (state < 3) {
		add(v->cur, "-- Not connected.");
		return;
	}
	send_line("PRIVMSG %s :%s", bufs[v->cur].name, s[0] == '/' ? s + 1 : s);
	add(v->cur, "<%s> %s", nick, s[0] == '/' ? s + 1 : s);
}

static void typed(struct view *v, const char *k, int n)
{
	int i, used;

	for (i = 0; i < n; i += used ? used : 1) {
		unsigned char c = k[i];

		used = 0;
		if (c == 033 && i + 2 < n && k[i + 1] == '[' && (k[i + 2] == 'A' || k[i + 2] == 'B')) {
			talk_to(v, v->sb + (k[i + 2] == 'A' ? 1 : -1) * v->rows / 2);
			used = 3;
		} else if (c == '\r' || c == '\n')
			enter(v);
		else if (c == 'U' - '@') {	/* (Control-U: all of it out) */
			nf_set(&v->f, "");
			v->idirty = 1;
		} else if (c == 'E' - '@') {	/* (Control-E: to its end) */
			nf_key(&v->f, "\033[F", 3, &used), used = 1;
			v->idirty = 1;
		} else {
			nf_key(&v->f, k + i, n - i, &used);
			v->idirty = 1;
		}
	}
}

/* a click in a talk window: the bars; the users' column -- a name, a
 * private talk with them (the Server's: what's open, switched to); the
 * line typed in, the caret there */
static void clicked(struct view *v, int x, int y, int clicks)
{
	struct buf *B = &bufs[v->cur];
	int r = (y - v->ty0) / FH, i, bar = view_bar(v, x, y);

	if (bar >= 0) {
		bar_down(bar, y);
		return;
	}
	if (y > FH + 2 && y < BAR_Y0 && v->cur && is_chan(B->name)) {
		add(v->cur, "-- Topic: %s", B->topic[0] ? B->topic : "(none)");
		return;
	}
	if (y >= v->iny - 2 && x < v->W - SBW) {	/* (a selection's start: dragged on) */
		i = nf_cell_index(&v->f, (x - MX + FW / 2) / FW - 2);
		if (nug_mods() & NUG_MOD_SHIFT)
			nf_shift(&v->f, i);
		else
			nf_down(&v->f, i, clicks);
		v->idrag = 1;
		v->idirty = 1;
		return;
	}
	if (!v->ucols || x < v->ux || y < v->ty0 || r >= v->rows || r == 0)
		return;
	i = (is_chan(B->name) ? v->mtop : 0) + r - 1;
	if (i >= ulist_n(v))
		return;
	if (is_chan(B->name)) {
		char who[48];

		snprintf(who, sizeof(who), "%s", bare(B->mem[i]));
		if (strcasecmp(who, nick))
			switch_to(v, open_buf(who));
	} else
		switch_to(v, i);
}

static void list_click(int x, int y)
{
	int i = ltop + (y - LY0) / FH;

	if (x >= lW - SBW && y >= LB_Y0 && y < LB_Y1) {
		bar_down(BAR_LIST, y);
		return;
	}
	if (y < LY0 || y >= LY0 + lnrows * FH || i >= nlres)
		return;
	{
		char n[64];

		snprintf(n, sizeof(n), "%s", lres[i].name);	/* (list_close: its list gone) */
		list_close();
		user_join(n);
	}
}

static void paste(struct view *v)
{
	FILE *f = fopen("/tmp/.clipboard", "r");
	char s[INMAX];
	int n;

	if (!f)
		return;
	n = fread(s, 1, sizeof(s), f);
	fclose(f);
	if (n > 0)
		typed(v, s, n);
}

/* ---- the windows ---- */

static void view_open(int b, int W, int H)
{
	int i;

	for (i = 0; i < MAXV && views[i].win >= 0; i++)
		;
	if (i == MAXV) {
		add(fv ? fv->cur : 0, "-- Three windows is the most.");
		return;
	}
	memset(&views[i], 0, sizeof(views[i]));
	nf_init(&views[i].f, views[i].in, sizeof(views[i].in));
	views[i].W = W;
	views[i].H = H;
	views[i].cur = b;
	views[i].win = nug_window(W, H, NUG_REDRAWS | NUG_GROW | NUG_OWN_GROW,
				  b ? bufs[b].name : "NugIRC");
	if (views[i].win < 0) {
		add(fv ? fv->cur : 0, "-- Too many windows: close one first.");
		return;
	}
	snprintf(views[i].title, sizeof(views[i].title), "%s", b ? bufs[b].name : "NugIRC");
	nug_min_size(views[i].win, MINW, MINH);
	layout(&views[i]);
	fv = &views[i];
	chan_menu();
}

static int views_open(void)
{
	int i, n = 0;

	for (i = 0; i < MAXV; i++)
		n += views[i].win >= 0;
	return n;
}

static const char help_text[] =
	"NugIRC\n"
	"Choose a network from the Servers menu, then Channel > Find\n"
	"Channels (Command-F): click one to join it. What you type goes\n"
	"to the channel in front; click its topic to see all of it, or a\n"
	"user at the right to talk privately. The Channel menu switches\n"
	"channels (Command-1 to 9); File > New Window shows another.\n"
	"File > Settings: your nickname, servers, NickServ passwords.\n"
	"\n"
	"/join #channel  /part  /msg nick text  /me does a thing\n"
	"/nick name  /query nick  /topic [text]  /names  /list\n"
	"/whois nick  /away [why]  /ns, /cs text  /close  /quit\n"
	"/server host[:port]";

/* an event from the desktop: -1 when it's time to go */
static int handle(struct nug_event *e)
{
	struct view *v = view_of(e->win);
	struct form *f = form_of(e->win);
	int lw = lwin >= 0 && e->win == lwin;

	if (v && v != fv && e->type != NUG_EXPOSE && e->type != NUG_SIZE) {
		fv = v;			/* (the one in front: the menus are its) */
		chan_menu();
	}
	switch (e->type) {
	case NUG_EXPOSE:
		if (!v && !f && !lw)
			break;
		if (v)
			flush_view(v);		/* (lines waiting: the whole talk moved for them first) */
		nug_clip(e->win, e->x, e->y, e->x1, e->y1);
		if (v)
			draw_all(v);
		else if (f)
			form_draw(f);
		else
			list_draw_all();
		nug_clip_off();
		break;
	case NUG_SIZE:
		if (v) {
			v->W = e->x, v->H = e->y;
			pref_w = v->W, pref_h = v->H;
			layout(v);
			draw_all(v);
		} else if (lw) {
			lW = e->x, lH = e->y;
			list_layout();
			list_to(ltop);
			list_draw_all();
		}
		break;
	case NUG_KEY:
		if (lw)
			list_typed(e->key, e->n);
		else if (f)
			form_key(f, e->key, e->n);
		else if (v)
			typed(v, e->key, e->n);
		break;
	case NUG_DOWN:
		held.on = 0;
		if (lw)
			list_click(e->x, e->y);
		else if (f)
			form_down(f, e->x, e->y, e->clicks);
		else if (v)
			clicked(v, e->x, e->y, e->clicks);
		break;
	case NUG_DRAG:
		if (held.on)
			bar_drag(e->y);
		else if (f && f->fdrag)
			form_drag(f, e->x);
		else if (v && v->idrag && nf_drag(&v->f, nf_cell_index(&v->f, (e->x - MX + FW / 2) / FW - 2)))
			draw_input(v, 1);
		break;
	case NUG_UP:
		held.on = 0;
		if (v)
			v->idrag = 0;
		if (f)
			form_up(f, e->x, e->y);
		break;
	case NUG_MENU:
		v = fv;
		if (e->x >= ID_SERV && e->x < ID_SERV + NSRV) {
			struct srv *S = &cfg.s[e->x - ID_SERV];

			again_n = 0;
			connect_to(S, S->name[0] ? S->name : S->host);
		} else if (e->x == ID_CUSTOM)
			custom_open();
		else if (e->x == ID_EDITSRV)
			settings_open(0);
		else if (e->x == ID_SETTINGS)
			settings_open(0);
		else if (e->x == ID_DISC)
			disconnect(NULL, 1);
		else if (e->x == ID_NEWWIN)
			view_open(v ? v->cur : 0, v ? v->W : 500, v ? v->H : 260);
		else if (e->x == ID_USERS) {
			int k;

			cfg.users = !cfg.users;
			for (k = 0; k < MAXV; k++)
				if (views[k].win >= 0) {
					layout(&views[k]);
					draw_all(&views[k]);
				}
			chan_menu();
			prefs_save();
		} else if (e->x == ID_FIND)
			list_open();
		else if (e->x == ID_JOIN && v) {
			nf_set(&v->f, "/join #");
			v->idirty = 1;
		} else if (e->x == ID_LEAVE && v) {
			char p[] = "part";

			command(v, p);
		} else if (e->x >= ID_BUF && e->x < ID_BUF + MAXB)
			switch_to(v, e->x - ID_BUF);
		else if (e->x == NUG_MPASTE && f && f->focus >= 0) {
			nf_paste(&f->fe);
			ctl_draw(f, f->focus);
		} else if (e->x == NUG_MPASTE && v)
			paste(v);
		else if (e->x >= NUG_MCUT && e->x <= NUG_MSELALL && (f ? f->focus >= 0 : v != NULL)) {
			struct nf *t = f ? &f->fe : &v->f;	/* (Cut, Copy, Clear, Select All) */

			if (f && f->c[f->focus].secret && (e->x == NUG_MCUT || e->x == NUG_MCOPY))
				;		/* (a password stays put) */
			else if (e->x == NUG_MCUT)
				nf_cut(t);
			else if (e->x == NUG_MCOPY)
				nf_copy(t);
			else if (e->x == NUG_MCLEAR)
				nf_clear(t);
			else if (e->x == NUG_MSELALL)
				nf_all(t);
			if (f)
				ctl_draw(f, f->focus);
			else if (v)
				v->idirty = 1;
		}
		break;
	case NUG_CLOSED:
		if (lw) {			/* (Find Channels: just that) */
			lwin = -1;
			lwait = 0;
			break;
		}
		if (f) {
			f->win = -1;
			break;
		}
		if (v) {
			v->win = -1;
			if (held.on && held.bar % MAXV == view_n(v))
				held.on = 0;
			if (!views_open())
				return -1;	/* (the last: so are we) */
			if (fv == v) {
				int k;

				for (k = 0; k < MAXV && views[k].win < 0; k++)
					;
				fv = &views[k];
			}
			chan_menu();
		}
		break;
	}
	return 0;
}

/* what's due: a held bar's next step, joins, a nickname back, connecting
 * again, a line that's gone quiet */
static void timers(void)
{
	long long t = now_ms();

	if (held.on && held.part != H_THUMB && t >= held.next) {
		bar_step();
		held.next = t + (held.part == H_UP || held.part == H_DN ? 60 : 150);
	}
	if (state == 3 && join_at && t >= join_at)
		do_joins();
	if (state == 3 && regain_at > 0 && t >= regain_at) {
		send_line("NICK %s", want_nick());
		regain_at = -1;		/* (then IDENTIFY, once it's ours) */
	}
	if (again_at && t >= again_at && sock < 0) {
		again_at = 0;
		add(0, "-- Connecting again...");
		connect_to(&conn, NULL);
	}
	if (state >= 2 && t - last_rx > (pinged ? 300000 : 240000)) {
		if (!pinged) {
			send_line("PING :nugirc");
			pinged = 1;
		} else {
			add(0, "-- The server stopped answering.");
			disconnect(NULL, 0);
		}
	}
}

int main(void)
{
	struct nug_event e;
	int i, W, H;

	if (nug_init() < 0)
		return 1;
	for (i = 0; i < MAXV; i++)
		views[i].win = -1;
	FW = nug_text_w(NUG_MONO, "m", 1);
	FH = nug_font_h(NUG_MONO);
	SFH = nug_font_h(NUG_SYSTEM);
	srand(time(NULL) ^ getpid());
	snprintf(nick, sizeof(nick), "nugget%d", 100 + rand() % 900);
	strcpy(bufs[0].name, "Server");
	cfg_defaults();
	prefs_load();
	if (cfg.nick[0])
		snprintf(nick, sizeof(nick), "%s", cfg.nick);
	nug_about("NugIRC\nAn IRC client. Part of Nugget Linux.");
	nug_help("NugIRC", help_text);
	nug_item(NUG_FILE, "New Window", ID_NEWWIN, 'N');
	nug_item(NUG_FILE, "Settings...", ID_SETTINGS, 0);
	nug_item(NUG_FILE, "-", 0, 0);
	m_serv = nug_menu("Servers");
	serv_menu();
	m_chan = nug_menu("Channel");
	nug_item_enable(NUG_MPASTE, 1);
	nug_item_enable(NUG_MCUT, 1);	/* (the line typed's, or a field's) */
	nug_item_enable(NUG_MCOPY, 1);
	nug_item_enable(NUG_MCLEAR, 1);
	nug_item_enable(NUG_MSELALL, 1);
	/* (the Plus: a little smaller, centered with room around it) */
	W = nug_screen_w < 600 ? 480 : MX * 2 + 80 * FW + 2 * SBW + 6;
	H = 2 * FH + 8 + (nug_screen_w < 600 ? 16 : 17) * FH + 7 + FH + 3;
	if (pref_w >= MINW && pref_h >= MINH)
		W = pref_w, H = pref_h;
	if (W > nug_screen_w - 8)
		W = nug_screen_w - 8;
	if (H > nug_screen_h - 48)
		H = nug_screen_h - 48;
	pref_w = W, pref_h = H;
	view_open(0, W, H);
	if (!fv)
		return 1;
	W = pref_w, H = pref_h;
	add(0, "-- Welcome to NugIRC. You're %s (/nick or File > Settings to change it).", nick);
	if (last_serv[0] && cfg.start)
		server_named(last_serv);	/* (where you were last time) */
	else
		add(0, "-- Choose a network from the Servers menu.");
	for (;;) {
		fd_set r, w;
		struct timeval tv;
		int fd = nug_fd(), m = fd;

		if (nug_queued()) {		/* (events already read: first) */
			if (nug_event(&e, 0) > 0 && handle(&e) < 0)
				break;
			continue;
		}
		timers();
		flush_all();
		FD_ZERO(&r);
		FD_ZERO(&w);
		FD_SET(fd, &r);
		if (sock >= 0) {
			FD_SET(sock, state == 1 && !looking ? &w : &r);
			if (sock > m)
				m = sock;
		}
		if (held.on && held.part != H_THUMB) {
			long long d = held.next - now_ms();

			if (d < 0)
				d = 0;
			tv.tv_sec = d / 1000;
			tv.tv_usec = d % 1000 * 1000;
		} else if (looking || state == 1 || join_at || regain_at > 0 || again_at) {
			tv.tv_sec = 1;
			tv.tv_usec = 0;
		} else {
			tv.tv_sec = 5;
			tv.tv_usec = 0;
		}
		nug_wait_ready();
		if (select(m + 1, &r, &w, NULL, &tv) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (sock >= 0 && looking) {
			if (FD_ISSET(sock, &r))
				dns_answer();
			else if (now_ms() - conn_t0 > 2000) {	/* (asked again, twice) */
				if (tries++ < 3) {
					add(0, "-- No answer from the name server yet...");
					dns_send();
				} else {
					add(0, "-- The name server didn't answer. Is the network up?");
					failed();
				}
			}
		} else if (sock >= 0 && state == 1) {
			if (FD_ISSET(sock, &w))
				connected();
			else if (now_ms() - conn_t0 > 20000) {
				add(0, "-- No answer from %s.", host);
				failed();
			}
		} else if (sock >= 0 && FD_ISSET(sock, &r))
			read_sock();
		if (FD_ISSET(fd, &r)) {
			/* Non-zero timeout bypasses nug_event(..., 0)'s VBL throttle so
			 * select() never busy-spins on an unread pipe. */
			i = nug_event(&e, 1);
			if (i < 0 || (i > 0 && handle(&e) < 0))
				break;
			while (nug_queued()) {
				i = nug_event(&e, 0);
				if (i < 0 || (i > 0 && handle(&e) < 0))
					goto quit;
			}
		}
	}
quit:
	list_close();
	form_close(&fs);
	form_close(&fc);
	disconnect(NULL, 1);
	if (pref_w != W || pref_h != H)
		prefs_save();		/* (the window's size, for next time) */
	return 0;
}
