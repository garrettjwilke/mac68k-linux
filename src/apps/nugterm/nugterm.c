/*
 * NugTerm: Tabbed VT100 terminal emulator for NugDesk.
 * Uses nugtabs.h (multi-session tabs), nugsettings.h (Settings + PS1 builder),
 * and NUG_DIRECT shadow-screen diff rendering for flicker-free top/vi updates.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include "nugterm.h"

enum {
	M_NEWTAB = 1, M_CLOSETAB, M_SETTINGS,
	M_CLEAR, M_CLRHIST, M_RESET, M_INV, M_SZ64, M_SZ80,
};

struct cell {
	char ch;
	unsigned char attr; /* bit 0: inverse, bit 1: bold */
};

struct tab {
	int pty_fd;
	pid_t sh_pid;
	int serial;
	char label[16];
	int cur_r, cur_c, cur_attr;
	int sb_off;
	int hist_n, hist_head;
	int esc_st; /* 0: normal, 1: ESC, 2: CSI, 3: ignore next */
	int csi_p[8], csi_np, csi_priv;
	int sel_on, sel_drag, sel_r0, sel_c0, sel_r1, sel_c1;
	int dirty0, dirty1;
	int pending_scrolls;
	int thumb_drawn;
	long long hold_until;
	struct cell (*scr)[NT_MAX_C];
	struct cell (*hist_buf)[NT_MAX_C];
	int hist_len[NT_HIST];
};

static int win = -1;
static int cols = 80, rows = 20;
static struct nug_tabbar tabbar;
static struct tab *tabs[NT_MAX_TABS];
static int ntabs, cur_tab, next_serial;

/* Shared shadow buffer for active tab diffing */
static struct cell drawn[NT_MAX_R][NT_MAX_C];
static int drawn_ok, drawn_tab = -1, drawn_r = -1, drawn_c = -1;

static long long now_ms(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (long long)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

static void mark_dirty(struct tab *t, int r)
{
	if (r < 0) r = 0;
	if (r >= rows) r = rows - 1;
	if (r < t->dirty0) t->dirty0 = r;
	if (r + 1 > t->dirty1) t->dirty1 = r + 1;
}

static void clear_row(struct tab *t, int r)
{
	int c;
	for (c = 0; c < NT_MAX_C; c++) {
		t->scr[r][c].ch = ' ';
		t->scr[r][c].attr = 0;
	}
	mark_dirty(t, r);
}

static void clear_screen(struct tab *t)
{
	int r;
	for (r = 0; r < NT_MAX_R; r++)
		clear_row(t, r);
	t->cur_r = t->cur_c = 0;
	t->dirty0 = 0;
	t->dirty1 = rows;
}

static void push_hist(struct tab *t, const struct cell *row)
{
	int idx;
	if (!t->hist_buf)
		return;
	idx = (t->hist_head + t->hist_n) % NT_HIST;
	if (t->hist_n == NT_HIST) {
		idx = t->hist_head;
		t->hist_head = (t->hist_head + 1) % NT_HIST;
	} else {
		t->hist_n++;
	}
	memcpy(t->hist_buf[idx], row, sizeof(struct cell) * NT_MAX_C);
	t->hist_len[idx] = cols;
}

static void scroll_up(struct tab *t)
{
	push_hist(t, t->scr[0]);
	memmove(t->scr[0], t->scr[1], sizeof(t->scr[0]) * (rows - 1));
	clear_row(t, rows - 1);
	if (t->sb_off > 0 && t->sb_off < t->hist_n) {
		t->sb_off++;
		t->dirty0 = 0;
		t->dirty1 = rows;
		return;
	}
	t->pending_scrolls++;
	if (t->dirty0 < t->dirty1) {
		if (t->dirty0 > 0) t->dirty0--;
		if (t->dirty1 > 0) t->dirty1--;
	}
	mark_dirty(t, rows - 2);
	mark_dirty(t, rows - 1);
}

static void put_ch(struct tab *t, char ch)
{
	if (t->cur_c >= cols) {
		t->cur_c = 0;
		if (++t->cur_r >= rows) {
			t->cur_r = rows - 1;
			scroll_up(t);
		}
	}
	t->scr[t->cur_r][t->cur_c].ch = ch;
	t->scr[t->cur_r][t->cur_c].attr = (unsigned char)t->cur_attr;
	mark_dirty(t, t->cur_r);
	t->cur_c++;
}

static void handle_csi(struct tab *t, char cmd)
{
	int p0 = t->csi_np > 0 ? t->csi_p[0] : 0;
	int p1 = t->csi_np > 1 ? t->csi_p[1] : 0;
	int i, r, c;

	if (t->csi_priv)
		return;
	mark_dirty(t, t->cur_r);
	switch (cmd) {
	case 'H':
	case 'f':
		t->cur_r = (p0 > 0 ? p0 - 1 : 0);
		t->cur_c = (p1 > 0 ? p1 - 1 : 0);
		if (t->cur_r >= rows) t->cur_r = rows - 1;
		if (t->cur_c >= cols) t->cur_c = cols - 1;
		break;
	case 'A':
		t->cur_r -= (p0 > 0 ? p0 : 1);
		if (t->cur_r < 0) t->cur_r = 0;
		break;
	case 'B':
		t->cur_r += (p0 > 0 ? p0 : 1);
		if (t->cur_r >= rows) t->cur_r = rows - 1;
		break;
	case 'C':
		t->cur_c += (p0 > 0 ? p0 : 1);
		if (t->cur_c >= cols) t->cur_c = cols - 1;
		break;
	case 'D':
		t->cur_c -= (p0 > 0 ? p0 : 1);
		if (t->cur_c < 0) t->cur_c = 0;
		break;
	case 'J':
		if (p0 == 2 || p0 == 3) {
			for (r = 0; r < rows; r++)
				clear_row(t, r);
			t->dirty0 = 0;
			t->dirty1 = rows;
			if (drawn_ok && tabs[cur_tab] == t)
				t->hold_until = now_ms() + 30;
		} else if (p0 == 0) {
			int full = (t->cur_r == 0 && t->cur_c == 0);
			for (c = t->cur_c; c < cols; c++) {
				t->scr[t->cur_r][c].ch = ' ';
				t->scr[t->cur_r][c].attr = 0;
			}
			mark_dirty(t, t->cur_r);
			for (r = t->cur_r + 1; r < rows; r++) {
				int had = 0;
				for (c = 0; c < cols; c++) {
					if (t->scr[r][c].ch != ' ' || t->scr[r][c].attr != 0) {
						t->scr[r][c].ch = ' ';
						t->scr[r][c].attr = 0;
						had = 1;
					}
				}
				if (had)
					mark_dirty(t, r);
			}
			if (full && drawn_ok && tabs[cur_tab] == t)
				t->hold_until = now_ms() + 30;
		} else if (p0 == 1) {
			for (r = 0; r < t->cur_r; r++)
				clear_row(t, r);
			for (c = 0; c <= t->cur_c && c < cols; c++) {
				t->scr[t->cur_r][c].ch = ' ';
				t->scr[t->cur_r][c].attr = 0;
			}
			mark_dirty(t, t->cur_r);
		}
		break;
	case 'K':
		if (p0 == 0) {
			for (c = t->cur_c; c < cols; c++) {
				t->scr[t->cur_r][c].ch = ' ';
				t->scr[t->cur_r][c].attr = 0;
			}
		} else if (p0 == 1) {
			for (c = 0; c <= t->cur_c && c < cols; c++) {
				t->scr[t->cur_r][c].ch = ' ';
				t->scr[t->cur_r][c].attr = 0;
			}
		} else if (p0 == 2) {
			clear_row(t, t->cur_r);
		}
		mark_dirty(t, t->cur_r);
		break;
	case 'm':
		if (t->csi_np == 0) {
			t->cur_attr = 0;
			break;
		}
		for (i = 0; i < t->csi_np; i++) {
			int v = t->csi_p[i];
			if (v == 0) t->cur_attr = 0;
			else if (v == 1) t->cur_attr |= 2;
			else if (v == 7) t->cur_attr |= 1;
			else if (v == 22) t->cur_attr &= ~2;
			else if (v == 27) t->cur_attr &= ~1;
		}
		break;
	case 'L':
		r = p0 > 0 ? p0 : 1;
		if (r > rows - t->cur_r) r = rows - t->cur_r;
		memmove(t->scr[t->cur_r + r], t->scr[t->cur_r],
			sizeof(t->scr[0]) * (rows - t->cur_r - r));
		for (i = 0; i < r; i++)
			clear_row(t, t->cur_r + i);
		t->dirty0 = t->cur_r;
		t->dirty1 = rows;
		break;
	case 'M':
		r = p0 > 0 ? p0 : 1;
		if (r > rows - t->cur_r) r = rows - t->cur_r;
		memmove(t->scr[t->cur_r], t->scr[t->cur_r + r],
			sizeof(t->scr[0]) * (rows - t->cur_r - r));
		for (i = 0; i < r; i++)
			clear_row(t, rows - 1 - i);
		t->dirty0 = t->cur_r;
		t->dirty1 = rows;
		break;
	case 'P':
		c = p0 > 0 ? p0 : 1;
		if (c > cols - t->cur_c) c = cols - t->cur_c;
		memmove(&t->scr[t->cur_r][t->cur_c], &t->scr[t->cur_r][t->cur_c + c],
			sizeof(struct cell) * (cols - t->cur_c - c));
		for (i = cols - c; i < cols; i++) {
			t->scr[t->cur_r][i].ch = ' ';
			t->scr[t->cur_r][i].attr = 0;
		}
		mark_dirty(t, t->cur_r);
		break;
	case 'n':
		if (p0 == 6 && t->pty_fd >= 0) {
			char reply[20];
			int n = 0, v;
			reply[n++] = 0x1b;
			reply[n++] = '[';
			v = t->cur_r + 1;
			if (v >= 10) reply[n++] = (char)('0' + v / 10);
			reply[n++] = (char)('0' + v % 10);
			reply[n++] = ';';
			v = t->cur_c + 1;
			if (v >= 100) reply[n++] = (char)('0' + v / 100);
			if (v >= 10) reply[n++] = (char)('0' + (v / 10) % 10);
			reply[n++] = (char)('0' + v % 10);
			reply[n++] = 'R';
			write(t->pty_fd, reply, n);
		}
		break;
	}
	mark_dirty(t, t->cur_r);
}

static void feed_bytes(struct tab *t, const char *s, int n)
{
	int i;
	for (i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)s[i];
		if (t->esc_st == 1) {
			if (ch == '[') {
				t->esc_st = 2;
				t->csi_np = 0;
				t->csi_priv = 0;
				t->csi_p[0] = 0;
			} else if (ch == '(' || ch == ')') {
				t->esc_st = 3;
			} else if (ch == 'c') {
				t->cur_attr = 0;
				clear_screen(t);
				t->esc_st = 0;
			} else if (ch == 'M') {
				if (t->cur_r > 0) t->cur_r--;
				else {
					memmove(t->scr[1], t->scr[0], sizeof(t->scr[0]) * (rows - 1));
					clear_row(t, 0);
					t->dirty0 = 0;
					t->dirty1 = rows;
				}
				t->esc_st = 0;
			} else {
				t->esc_st = 0;
			}
			continue;
		}
		if (t->esc_st == 2) {
			if (ch == '?') {
				t->csi_priv = 1;
			} else if (ch >= '0' && ch <= '9') {
				if (t->csi_np == 0) { t->csi_np = 1; t->csi_p[0] = 0; }
				t->csi_p[t->csi_np - 1] = t->csi_p[t->csi_np - 1] * 10 + (ch - '0');
			} else if (ch == ';') {
				if (t->csi_np == 0) { t->csi_np = 1; t->csi_p[0] = 0; }
				if (t->csi_np < 8) t->csi_p[t->csi_np++] = 0;
			} else if (ch >= 0x40 && ch <= 0x7e) {
				handle_csi(t, (char)ch);
				t->esc_st = 0;
			} else {
				t->esc_st = 0;
			}
			continue;
		}
		if (t->esc_st == 3) {
			t->esc_st = 0;
			continue;
		}
		switch (ch) {
		case 0x1b: t->esc_st = 1; break;
		case '\r': mark_dirty(t, t->cur_r); t->cur_c = 0; break;
		case '\n':
			mark_dirty(t, t->cur_r);
			if (++t->cur_r >= rows) {
				t->cur_r = rows - 1;
				scroll_up(t);
			}
			mark_dirty(t, t->cur_r);
			break;
		case '\b':
			mark_dirty(t, t->cur_r);
			if (t->cur_c > 0) t->cur_c--;
			break;
		case '\t':
			mark_dirty(t, t->cur_r);
			t->cur_c = (t->cur_c + 8) & ~7;
			if (t->cur_c >= cols) t->cur_c = cols - 1;
			break;
		case '\a':
			if (nt_cfg.bell_on)
				nug_beep();
			break;
		default:
			if (ch >= 0x20 && ch < 0x7f)
				put_ch(t, (char)ch);
			break;
		}
	}
}

static const struct cell *vis_row(struct tab *t, int r)
{
	int v = r - t->sb_off;
	if (v >= 0)
		return t->scr[v];
	{
		int hidx = t->hist_n + v;
		if (hidx < 0 || hidx >= t->hist_n || !t->hist_buf)
			return NULL;
		return t->hist_buf[(t->hist_head + hidx) % NT_HIST];
	}
}

static void draw_row_span(struct tab *t, int r, int c0, int c1)
{
	const struct cell *row = vis_row(t, r);
	char line[NT_MAX_C];
	int y = NT_TAB_H + r * NT_FH;
	int fg_cell = nt_cfg.dark_mode ? NUG_CELLS_INVERSE : NUG_CELLS;
	int inv_cell = nt_cfg.dark_mode ? NUG_CELLS : NUG_CELLS_INVERSE;
	int bg = nt_cfg.dark_mode ? NUG_BLACK : NUG_WHITE;
	int c;

	if (!row) {
		nug_fill(win, c0 * NT_FW, y, c1 * NT_FW, y + NT_FH, bg);
		return;
	}
	c = c0;
	while (c < c1) {
		int inv = (row[c].attr & 1) ? 1 : 0;
		int bld = ((row[c].attr & 2) && nt_cfg.show_bold) ? 1 : 0;
		int start = c;
		while (c < c1 &&
		       ((row[c].attr & 1) ? 1 : 0) == inv &&
		       (((row[c].attr & 2) && nt_cfg.show_bold) ? 1 : 0) == bld) {
			line[c - start] = row[c].ch ? row[c].ch : ' ';
			c++;
		}
		{
			int cell_col = inv ? inv_cell : fg_cell;
			int ink_col = (inv ^ nt_cfg.dark_mode) ? NUG_WHITE : NUG_BLACK;
			nug_text(win, start * NT_FW, y, NUG_MONO, cell_col, line, c - start);
			if (bld)
				nug_text(win, start * NT_FW + 1, y, NUG_MONO, ink_col, line, c - start);
		}
	}
	/* Cursor on this row */
	if (t->sb_off == 0 && r == t->cur_r && t->cur_c >= c0 && t->cur_c < c1) {
		int cx = t->cur_c * NT_FW;
		if (nt_cfg.under_cursor)
			nug_fill(win, cx, y + NT_FH - 2, cx + NT_FW, y + NT_FH, NUG_INVERT);
		else
			nug_fill(win, cx, y, cx + NT_FW, y + NT_FH, NUG_INVERT);
	}
}

static int calc_thumb_y(struct tab *t)
{
	int h = rows * NT_FH;
	int track, th;

	if (t->hist_n <= 0 || h <= 20)
		return -1;
	track = h - 4;
	th = (rows * track) / (rows + t->hist_n);
	if (th < 12) th = 12;
	return NT_TAB_H + 2 + ((t->hist_n - t->sb_off) * (track - th)) / t->hist_n;
}

static void draw_scrollbar(struct tab *t, int force)
{
	int w = cols * NT_FW + NT_SBW;
	int h = rows * NT_FH;
	int y0 = NT_TAB_H;
	int ty = calc_thumb_y(t);

	if (!force && ty == t->thumb_drawn)
		return;
	t->thumb_drawn = ty;
	nug_fill(win, cols * NT_FW, y0, w, y0 + h, NUG_WHITE);
	nug_fill(win, cols * NT_FW, y0, cols * NT_FW + 1, y0 + h, NUG_BLACK);
	if (ty >= 0) {
		int track = h - 4;
		int th = (rows * track) / (rows + t->hist_n);
		if (th < 12) th = 12;
		nug_fill(win, cols * NT_FW + 2, ty, w - 2, ty + th, NUG_BLACK);
	}
}

static const char *tab_label_cb(int idx, void *ctx)
{
	(void)ctx;
	return (idx >= 0 && idx < ntabs && tabs[idx]) ? tabs[idx]->label : "Shell";
}

static void draw_tabbar(void)
{
	int w = cols * NT_FW + NT_SBW;
	tabbar.allow_close = (ntabs > 1);
	tabbar.allow_plus = (ntabs < NT_MAX_TABS);
	nug_tabs_draw(win, &tabbar, w, ntabs, cur_tab, -1, tab_label_cb, NULL);
}

static void draw_all(void)
{
	struct tab *t = (cur_tab >= 0 && cur_tab < ntabs) ? tabs[cur_tab] : NULL;
	int r, h = rows * NT_FH;
	int bg = nt_cfg.dark_mode ? NUG_BLACK : NUG_WHITE;

	draw_tabbar();
	if (!t) {
		nug_fill(win, 0, NT_TAB_H, cols * NT_FW + NT_SBW, NT_TAB_H + h, bg);
		nug_show();
		return;
	}
	nug_fill(win, 0, NT_TAB_H, cols * NT_FW, NT_TAB_H + h, bg);
	for (r = 0; r < rows; r++)
		draw_row_span(t, r, 0, cols);
	if (t->sel_on) {
		nug_hilite_span(win, 0, NT_TAB_H, NT_FW, NT_FH, NT_FH,
				t->sel_r0, t->sel_c0, t->sel_r1, t->sel_c1,
				cols, NULL, NULL);
	}
	draw_scrollbar(t, 1);
	t->dirty0 = NT_MAX_R;
	t->dirty1 = 0;
	t->pending_scrolls = 0;

	if (t->sb_off == 0 && !t->sel_on) {
		for (r = 0; r < rows; r++)
			memcpy(drawn[r], t->scr[r], sizeof(struct cell) * cols);
		drawn_ok = 1;
		drawn_tab = cur_tab;
		drawn_r = t->cur_r;
		drawn_c = t->cur_c;
	} else {
		drawn_ok = 0;
	}
	nug_show();
}

static void flush_tab(void)
{
	struct tab *t = (cur_tab >= 0 && cur_tab < ntabs) ? tabs[cur_tab] : NULL;
	int r, d0, d1, any = 0;

	if (!t)
		return;
	if (t->hold_until) {
		if (now_ms() < t->hold_until)
			return;
		t->hold_until = 0;
	}
	if (t->pending_scrolls == 0 && t->dirty0 >= t->dirty1)
		return;
	if (!drawn_ok || drawn_tab != cur_tab || t->sb_off != 0 || t->sel_on) {
		draw_all();
		return;
	}

	/* Fast hardware-speed framebuffer scroll for batched scroll_up()s */
	if (t->pending_scrolls > 0) {
		int ps = t->pending_scrolls;
		t->pending_scrolls = 0;
		if (ps >= rows) {
			draw_all();
			return;
		}
		/* Erase old cursor before blitting so it doesn't leave a ghost */
		if (drawn_r >= 0 && drawn_r < rows && drawn_c >= 0 && drawn_c < cols) {
			int cy = NT_TAB_H + drawn_r * NT_FH;
			int cx = drawn_c * NT_FW;
			if (nt_cfg.under_cursor)
				nug_fill(win, cx, cy + NT_FH - 2, cx + NT_FW, cy + NT_FH, NUG_INVERT);
			else
				nug_fill(win, cx, cy, cx + NT_FW, cy + NT_FH, NUG_INVERT);
			drawn_r = -1;
			drawn_c = -1;
		}
		nug_scroll(win, 0, NT_TAB_H, cols * NT_FW, NT_TAB_H + rows * NT_FH,
			   0, -ps * NT_FH);
		memmove(drawn[0], drawn[ps], sizeof(drawn[0]) * (rows - ps));
		for (r = rows - ps; r < rows; r++) {
			int c;
			for (c = 0; c < cols; c++)
				drawn[r][c].ch = (char)0xff;
		}
		if (t->dirty0 > rows - ps) t->dirty0 = rows - ps;
		t->dirty1 = rows;
		any = 1;
	}

	d0 = t->dirty0;
	d1 = t->dirty1;
	t->dirty0 = NT_MAX_R;
	t->dirty1 = 0;
	if (d0 < 0) d0 = 0;
	if (d1 > rows) d1 = rows;

	{
		int cur_moved = (t->cur_r != drawn_r || t->cur_c != drawn_c);
		if (cur_moved && drawn_r >= 0 && drawn_r < rows) {
			if (drawn_r < d0) d0 = drawn_r;
			if (drawn_r + 1 > d1) d1 = drawn_r + 1;
		}
		if (cur_moved && t->cur_r >= 0 && t->cur_r < rows) {
			if (t->cur_r < d0) d0 = t->cur_r;
			if (t->cur_r + 1 > d1) d1 = t->cur_r + 1;
		}
		for (r = d0; r < d1; r++) {
			int c, c0 = cols, c1 = 0;
			int has_cur = cur_moved && (r == t->cur_r || r == drawn_r);
			if (!has_cur && memcmp(t->scr[r], drawn[r],
					       sizeof(struct cell) * cols) == 0)
				continue;
			for (c = 0; c < cols; c++) {
				if (t->scr[r][c].ch != drawn[r][c].ch ||
				    t->scr[r][c].attr != drawn[r][c].attr ||
				    (has_cur && ((r == t->cur_r && c == t->cur_c) ||
						 (r == drawn_r && c == drawn_c)))) {
					if (c < c0) c0 = c;
					c1 = c + 1;
				}
			}
			if (c0 < c1) {
				draw_row_span(t, r, c0, c1);
				memcpy(&drawn[r][c0], &t->scr[r][c0],
				       sizeof(struct cell) * (c1 - c0));
				any = 1;
			}
		}
		drawn_r = t->cur_r;
		drawn_c = t->cur_c;
	}
	draw_scrollbar(t, 0);
	if (any)
		nug_show();
}

static void set_pty_size(struct tab *t)
{
	struct winsize ws;
	if (!t || t->pty_fd < 0)
		return;
	ws.ws_col = (unsigned short)cols;
	ws.ws_row = (unsigned short)rows;
	ws.ws_xpixel = (unsigned short)(cols * NT_FW);
	ws.ws_ypixel = (unsigned short)(rows * NT_FH);
	ioctl(t->pty_fd, TIOCSWINSZ, &ws);
}

static int open_new_tab(void)
{
	struct tab *t;
	int i, fd = -1;
	char ppath[16] = "/dev/ptyp0";
	char tpath[16] = "/dev/ttyp0";

	if (ntabs >= NT_MAX_TABS)
		return -1;
	for (i = 0; i < 4; i++) {
		ppath[9] = (char)('0' + i);
		tpath[9] = (char)('0' + i);
		fd = open(ppath, O_RDWR | O_NOCTTY);
		if (fd >= 0)
			break;
	}
	if (fd < 0)
		return -1;
	fcntl(fd, F_SETFL, O_NONBLOCK);

	t = calloc(1, sizeof(*t));
	if (!t) {
		close(fd);
		return -1;
	}
	t->scr = calloc(NT_MAX_R, sizeof(*t->scr));
	if (!t->scr) {
		free(t);
		close(fd);
		return -1;
	}
	t->hist_buf = calloc(NT_HIST, sizeof(*t->hist_buf)); /* optional if low RAM */
	t->pty_fd = fd;
	t->sh_pid = -1;
	t->thumb_drawn = -2;
	t->serial = ++next_serial;
	t->label[0] = 'S'; t->label[1] = 'h'; t->label[2] = 'e';
	t->label[3] = 'l'; t->label[4] = 'l'; t->label[5] = ' ';
	t->label[6] = (char)('0' + (t->serial % 10));
	t->label[7] = 0;
	clear_screen(t);
	set_pty_size(t);

	tabs[ntabs] = t;
	cur_tab = ntabs;
	ntabs++;
	drawn_ok = 0;
	draw_all();

	t->sh_pid = vfork();
	if (t->sh_pid == 0) {
		int sfd;
		setsid();
		sfd = open(tpath, O_RDWR);
		if (sfd < 0)
			_exit(127);
		ioctl(sfd, TIOCSCTTY, 0);
		dup2(sfd, 0);
		dup2(sfd, 1);
		dup2(sfd, 2);
		if (sfd > 2)
			close(sfd);
		/* Close all parent PTY fds */
		for (i = 0; i < ntabs; i++)
			if (tabs[i] && tabs[i]->pty_fd >= 0)
				close(tabs[i]->pty_fd);
		execl("/bin/sh", "-sh", (char *)0);
		_exit(127);
	}
	if (t->sh_pid < 0) {
		close(t->pty_fd);
		free(t->hist_buf);
		free(t->scr);
		free(t);
		ntabs--;
		cur_tab = ntabs > 0 ? ntabs - 1 : 0;
		return -1;
	}
	return 0;
}

static void close_tab(int idx)
{
	struct tab *t;
	int i;

	if (idx < 0 || idx >= ntabs)
		return;
	t = tabs[idx];
	if (t->sh_pid > 0)
		kill(t->sh_pid, SIGHUP);
	if (t->pty_fd >= 0)
		close(t->pty_fd);
	free(t->hist_buf);
	free(t->scr);
	free(t);
	for (i = idx; i < ntabs - 1; i++)
		tabs[i] = tabs[i + 1];
	tabs[--ntabs] = NULL;
	if (cur_tab >= ntabs)
		cur_tab = ntabs - 1;
	drawn_ok = 0;
	if (ntabs > 0)
		draw_all();
}

static void copy_selection(struct tab *t)
{
	int r0 = t->sel_r0, c0 = t->sel_c0, r1 = t->sel_r1, c1 = t->sel_c1;
	char buf[2048];
	int len = 0, r, fd;

	if (!t->sel_on)
		return;
	if (r0 > r1 || (r0 == r1 && c0 > c1)) {
		int tr = r0, tc = c0;
		r0 = r1; c0 = c1; r1 = tr; c1 = tc;
	}
	for (r = r0; r <= r1 && len < (int)sizeof(buf) - 2; r++) {
		const struct cell *row = vis_row(t, r);
		int cs = (r == r0) ? c0 : 0;
		int ce = (r == r1) ? c1 : cols - 1;
		int end = ce;
		if (!row)
			continue;
		while (end >= cs && (row[end].ch == ' ' || row[end].ch == 0))
			end--;
		for (; cs <= end && len < (int)sizeof(buf) - 2; cs++)
			buf[len++] = row[cs].ch ? row[cs].ch : ' ';
		if (r < r1)
			buf[len++] = '\n';
	}
	fd = open("/tmp/.nugclip", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		write(fd, buf, len);
		close(fd);
	}
}

static void paste_clip(struct tab *t)
{
	char buf[1024];
	int fd = open("/tmp/.nugclip", O_RDONLY), n;

	if (fd < 0 || !t || t->pty_fd < 0)
		return;
	n = read(fd, buf, sizeof(buf));
	close(fd);
	if (n > 0)
		write(t->pty_fd, buf, n);
}

static void apply_default_size(int *c_out, int *r_out)
{
	if (nt_cfg.def_size == 0) { *c_out = 64; *r_out = 18; }
	else if (nt_cfg.def_size == 1) { *c_out = 76; *r_out = 18; }
	else { *c_out = 80; *r_out = 20; }
	if (nug_screen_w > 0 && *c_out * NT_FW + NT_SBW + 16 > nug_screen_w)
		*c_out = (nug_screen_w - NT_SBW - 16) / NT_FW;
	if (nug_screen_h > 0 && NT_TAB_H + *r_out * NT_FH + 104 > nug_screen_h)
		*r_out = (nug_screen_h - 104 - NT_TAB_H) / NT_FH;
	if (*c_out < 40) *c_out = 40;
	if (*c_out > NT_MAX_C) *c_out = NT_MAX_C;
	if (*r_out < 10) *r_out = 10;
	if (*r_out > NT_MAX_R) *r_out = NT_MAX_R;
}

static void sync_copy_item(void)
{
	int on = (cur_tab >= 0 && cur_tab < ntabs && tabs[cur_tab]->sel_on) ? 1 : 0;
	nug_item_enable(NUG_MCOPY, on);
}

int main(void)
{
	int mview;
	struct nug_event e;

	if (nug_init() < 0)
		return 1;
	nt_cfg_load(&nt_cfg);
	nt_cache_apply(nt_cfg.cache_on_quit);
	apply_default_size(&cols, &rows);

	nug_about("NugTerm\nTabbed VT100 terminal with scrollback & PS1 builder.");
	nug_item(NUG_APP, "Settings...", M_SETTINGS, ',');
	nug_item(NUG_FILE, "New Tab", M_NEWTAB, 0);
	nug_item(NUG_FILE, "Close Tab", M_CLOSETAB, 0);
	/* Replace default Edit items with shortcut-free Copy/Paste so Command (=Ctrl)
	 * keys like Ctrl+C, Ctrl+V, Ctrl+X, Ctrl+Z always reach the shell. */
	nug_item(NUG_EDIT, "Copy", NUG_MCOPY, 0);
	nug_item(NUG_EDIT, "Paste", NUG_MPASTE, 0);
	nug_item_enable(NUG_MCOPY, 0);
	nug_item_enable(NUG_MPASTE, 1);

	mview = nug_menu("View");
	nug_item(mview, "64 x 18", M_SZ64, 0);
	nug_item(mview, "80 x 20", M_SZ80, 0);
	nug_item(mview, "-", 0, 0);
	nug_item(mview, "Clear Screen", M_CLEAR, 0);
	nug_item(mview, "Clear Scrollback", M_CLRHIST, 0);
	nug_item(mview, "Reset", M_RESET, 0);
	nug_item(mview, "-", 0, 0);
	nug_item(mview, "White on Black", M_INV, 0);
	nug_item_check(M_INV, nt_cfg.dark_mode);

	nug_tabs_init(&tabbar, 0, 4);
	{
		int ww = cols * NT_FW + NT_SBW;
		int wh = NT_TAB_H + rows * NT_FH;
		if (nug_screen_h > 0 && nug_screen_h <= 400) {
			int wx = (nug_screen_w - ww) / 2;
			if (wx < 4) wx = 4;
			win = nug_window_at(wx, 42, ww, wh,
					    NUG_DIRECT | NUG_GROW | NUG_REDRAWS | NUG_MULTI,
					    "NugTerm");
		} else {
			win = nug_window(ww, wh,
					 NUG_DIRECT | NUG_GROW | NUG_REDRAWS | NUG_MULTI,
					 "NugTerm");
		}
	}
	if (win < 0)
		return 1;
	nug_min_size(win, 30 * NT_FW + NT_SBW, NT_TAB_H + 6 * NT_FH);

	if (open_new_tab() < 0)
		return 1;

	while (ntabs > 0) {
		fd_set rfds;
		int nfd = nug_fd(), maxfd = nfd, i;
		struct timeval tv = { 0, 100000 };

		if (cur_tab >= 0 && cur_tab < ntabs && tabs[cur_tab]->hold_until)
			tv.tv_usec = 20000;

		if (nug_queued()) {
			if (nug_event(&e, 0) < 0)
				break;
		} else {
			nug_wait_ready();
			FD_ZERO(&rfds);
			FD_SET(nfd, &rfds);
			for (i = 0; i < ntabs; i++) {
				if (tabs[i]->pty_fd >= 0) {
					FD_SET(tabs[i]->pty_fd, &rfds);
					if (tabs[i]->pty_fd > maxfd)
						maxfd = tabs[i]->pty_fd;
				}
			}
			if (select(maxfd + 1, &rfds, NULL, NULL, &tv) < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			for (i = 0; i < ntabs; i++) {
				struct tab *t = tabs[i];
				if (t->pty_fd >= 0 && FD_ISSET(t->pty_fd, &rfds)) {
					char buf[512];
					int budget = 4096, n;
					int closed = 0;
					while (budget > 0) {
						n = read(t->pty_fd, buf, sizeof(buf));
						if (n > 0) {
							if (t->sb_off != 0) t->sb_off = 0;
							t->sel_on = 0;
							feed_bytes(t, buf, n);
							budget -= n;
						} else {
							if (n == 0 || errno != EAGAIN)
								closed = 1;
							break;
						}
					}
					if (closed) {
						close_tab(i);
						i--;
						if (ntabs == 0)
							break;
					}
				}
			}
			if (ntabs == 0)
				break;
			flush_tab();
			if (!FD_ISSET(nfd, &rfds)) {
				for (i = 0; i < ntabs; i++) {
					if (tabs[i]->sh_pid > 0 &&
					    waitpid(tabs[i]->sh_pid, NULL, WNOHANG) > 0) {
						tabs[i]->sh_pid = -1;
						close_tab(i);
						i--;
					}
				}
				continue;
			}
			if (nug_event(&e, 0) <= 0)
				continue;
		}

		/* Route Settings window events */
		if (nt_settings_win() >= 0 && e.win == nt_settings_win()) {
			if (nt_settings_event(&e)) {
				nug_item_check(M_INV, nt_cfg.dark_mode);
				drawn_ok = 0;
				draw_all();
			}
			continue;
		}

		if (e.type == NUG_CLOSED && e.win == win)
			break;
		else if (e.type == NUG_EXPOSE && e.win == win) {
			drawn_ok = 0;
			draw_all();
		} else if (e.type == NUG_SIZE && e.win == win) {
			cols = (e.x - NT_SBW) / NT_FW;
			rows = (e.y - NT_TAB_H) / NT_FH;
			if (cols < 20) cols = 20;
			if (cols > NT_MAX_C) cols = NT_MAX_C;
			if (rows < 4) rows = 4;
			if (rows > NT_MAX_R) rows = NT_MAX_R;
			for (i = 0; i < ntabs; i++) {
				if (tabs[i]->cur_r >= rows) tabs[i]->cur_r = rows - 1;
				if (tabs[i]->cur_c >= cols) tabs[i]->cur_c = cols - 1;
				set_pty_size(tabs[i]);
			}
			drawn_ok = 0;
			draw_all();
		} else if (e.type == NUG_KEY && cur_tab >= 0 && cur_tab < ntabs) {
			struct tab *t = tabs[cur_tab];
			if (nt_cfg.jump_on_key && t->sb_off != 0) {
				t->sb_off = 0;
				drawn_ok = 0;
				draw_all();
			}
			if (t->sel_on) {
				t->sel_on = 0;
				sync_copy_item();
			}
			if (t->pty_fd >= 0)
				write(t->pty_fd, e.key, e.n);
		} else if (e.type == NUG_DOWN && e.win == win) {
			if (e.y < NT_TAB_H) {
				int ti = -1;
				int w = cols * NT_FW + NT_SBW;
				int th = nug_tabs_hit(&tabbar, w, ntabs, e.x, e.y, &ti);
				if (th == NUG_TAB_SELECT && ti >= 0 && ti < ntabs && ti != cur_tab) {
					cur_tab = ti;
					sync_copy_item();
					drawn_ok = 0;
					draw_all();
				} else if (th == NUG_TAB_CLOSE && ti >= 0 && ti < ntabs && ntabs > 1) {
					close_tab(ti);
					sync_copy_item();
				} else if (th == NUG_TAB_PLUS) {
					open_new_tab();
					sync_copy_item();
				}
			} else if (cur_tab >= 0 && cur_tab < ntabs) {
				struct tab *t = tabs[cur_tab];
				int ty = e.y - NT_TAB_H;
				if (e.x >= cols * NT_FW) {
					int h = rows * NT_FH;
					if (t->hist_n > 0 && h > 0) {
						t->sb_off = t->hist_n - (ty * t->hist_n) / h;
						if (t->sb_off < 0) t->sb_off = 0;
						if (t->sb_off > t->hist_n) t->sb_off = t->hist_n;
						drawn_ok = 0;
						draw_all();
					}
				} else {
					t->sel_r0 = t->sel_r1 = ty / NT_FH;
					t->sel_c0 = t->sel_c1 = e.x / NT_FW;
					if (t->sel_r0 >= rows) t->sel_r0 = t->sel_r1 = rows - 1;
					if (t->sel_c0 >= cols) t->sel_c0 = t->sel_c1 = cols - 1;
					t->sel_on = 1;
					t->sel_drag = 1;
					sync_copy_item();
					drawn_ok = 0;
					draw_all();
				}
			}
		} else if (e.type == NUG_DRAG && e.win == win && cur_tab >= 0 && cur_tab < ntabs) {
			struct tab *t = tabs[cur_tab];
			if (t->sel_drag) {
				int ty = e.y - NT_TAB_H;
				t->sel_r1 = ty / NT_FH;
				t->sel_c1 = e.x / NT_FW;
				if (t->sel_r1 < 0) t->sel_r1 = 0;
				if (t->sel_r1 >= rows) t->sel_r1 = rows - 1;
				if (t->sel_c1 < 0) t->sel_c1 = 0;
				if (t->sel_c1 >= cols) t->sel_c1 = cols - 1;
				drawn_ok = 0;
				draw_all();
			}
		} else if (e.type == NUG_UP && cur_tab >= 0 && cur_tab < ntabs) {
			tabs[cur_tab]->sel_drag = 0;
		} else if (e.type == NUG_MENU) {
			struct tab *t = (cur_tab >= 0 && cur_tab < ntabs) ? tabs[cur_tab] : NULL;
			if (e.x == M_SETTINGS) nt_settings_open();
			else if (e.x == M_NEWTAB) open_new_tab();
			else if (e.x == M_CLOSETAB) {
				if (ntabs > 1) close_tab(cur_tab);
				else break;
			}
			else if (e.x == NUG_MCOPY && t) {
				if (t->sel_on) copy_selection(t);
				else if (t->pty_fd >= 0) write(t->pty_fd, "\003", 1);
			}
			else if (e.x == NUG_MPASTE && t) paste_clip(t);
			else if (e.x == M_CLEAR && t) { clear_screen(t); drawn_ok = 0; draw_all(); }
			else if (e.x == M_CLRHIST && t) { t->hist_n = t->hist_head = t->sb_off = 0; drawn_ok = 0; draw_all(); }
			else if (e.x == M_RESET && t) { t->cur_attr = t->esc_st = 0; clear_screen(t); drawn_ok = 0; draw_all(); }
			else if (e.x == M_INV) {
				nt_cfg.dark_mode = !nt_cfg.dark_mode;
				nug_item_check(M_INV, nt_cfg.dark_mode);
				nt_cfg_save(&nt_cfg);
				drawn_ok = 0;
				draw_all();
			} else if (e.x == M_SZ64) {
				nug_set_bounds(win, NUG_POS_AUTO, NUG_POS_AUTO,
					       64 * NT_FW + NT_SBW, NT_TAB_H + 18 * NT_FH);
			} else if (e.x == M_SZ80) {
				nug_set_bounds(win, NUG_POS_AUTO, NUG_POS_AUTO,
					       80 * NT_FW + NT_SBW, NT_TAB_H + 20 * NT_FH);
			}
		}
	}

	nt_settings_close();
	while (ntabs > 0)
		close_tab(ntabs - 1);
	if (!nt_cfg.cache_on_quit)
		nt_cache_apply(0);
	return 0;
}
