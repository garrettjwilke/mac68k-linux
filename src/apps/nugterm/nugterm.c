/*
 * NugTerm: VT100 terminal emulator with scrollback, selection, and Copy/Paste.
 * Standalone NugDesk SDK app (nugapp.h).
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include "nugapp.h"

#define FW	6
#define FH	13
#define SBW	12
#define MAX_C	104
#define MAX_R	40
#define HIST	256

enum {
	M_CLEAR = 1, M_CLRHIST, M_RESET, M_INV, M_SZ64, M_SZ80,
};

struct cell {
	char ch;
	unsigned char attr; /* bit 0: inverse, bit 1: bold */
};

static int win, pty_fd = -1;
static pid_t sh_pid = -1;
static int cols = 80, rows = 20;
static int cur_r, cur_c, cur_attr;
static int inverse_video = 1;
static int sb_off; /* lines scrolled up into history */
static int hist_n, hist_head;

static struct cell scr[MAX_R][MAX_C];
static struct cell (*hist_buf)[MAX_C];
static int hist_len[HIST];

/* VT100 CSI parser state */
static int esc_st; /* 0: normal, 1: ESC, 2: CSI, 3: ignore next */
static int csi_p[8], csi_np, csi_priv;

/* Mouse selection */
static int sel_on, sel_drag, sel_r0, sel_c0, sel_r1, sel_c1;

static void clear_row(int r)
{
	int c;
	for (c = 0; c < MAX_C; c++) {
		scr[r][c].ch = ' ';
		scr[r][c].attr = 0;
	}
}

static void clear_screen(void)
{
	int r;
	for (r = 0; r < MAX_R; r++)
		clear_row(r);
	cur_r = cur_c = 0;
}

static void push_hist(const struct cell *row)
{
	int idx;
	if (!hist_buf)
		return;
	idx = (hist_head + hist_n) % HIST;
	if (hist_n == HIST) {
		idx = hist_head;
		hist_head = (hist_head + 1) % HIST;
	} else {
		hist_n++;
	}
	memcpy(hist_buf[idx], row, sizeof(struct cell) * MAX_C);
	hist_len[idx] = cols;
}

static void scroll_up(void)
{
	push_hist(scr[0]);
	memmove(scr[0], scr[1], sizeof(scr[0]) * (rows - 1));
	clear_row(rows - 1);
	if (sb_off > 0 && sb_off < hist_n)
		sb_off++;
}

static void put_ch(char ch)
{
	if (cur_c >= cols) {
		cur_c = 0;
		if (++cur_r >= rows) {
			cur_r = rows - 1;
			scroll_up();
		}
	}
	scr[cur_r][cur_c].ch = ch;
	scr[cur_r][cur_c].attr = (unsigned char)cur_attr;
	cur_c++;
}

static void handle_csi(char cmd)
{
	int p0 = csi_np > 0 ? csi_p[0] : 0;
	int p1 = csi_np > 1 ? csi_p[1] : 0;
	int i, r, c;

	if (csi_priv)
		return;
	switch (cmd) {
	case 'H':
	case 'f':
		cur_r = (p0 > 0 ? p0 - 1 : 0);
		cur_c = (p1 > 0 ? p1 - 1 : 0);
		if (cur_r >= rows) cur_r = rows - 1;
		if (cur_c >= cols) cur_c = cols - 1;
		break;
	case 'A':
		cur_r -= (p0 > 0 ? p0 : 1);
		if (cur_r < 0) cur_r = 0;
		break;
	case 'B':
		cur_r += (p0 > 0 ? p0 : 1);
		if (cur_r >= rows) cur_r = rows - 1;
		break;
	case 'C':
		cur_c += (p0 > 0 ? p0 : 1);
		if (cur_c >= cols) cur_c = cols - 1;
		break;
	case 'D':
		cur_c -= (p0 > 0 ? p0 : 1);
		if (cur_c < 0) cur_c = 0;
		break;
	case 'J':
		if (p0 == 2 || p0 == 3) {
			clear_screen();
		} else if (p0 == 0) {
			for (c = cur_c; c < cols; c++) { scr[cur_r][c].ch = ' '; scr[cur_r][c].attr = 0; }
			for (r = cur_r + 1; r < rows; r++) clear_row(r);
		} else if (p0 == 1) {
			for (r = 0; r < cur_r; r++) clear_row(r);
			for (c = 0; c <= cur_c && c < cols; c++) { scr[cur_r][c].ch = ' '; scr[cur_r][c].attr = 0; }
		}
		break;
	case 'K':
		if (p0 == 0) {
			for (c = cur_c; c < cols; c++) { scr[cur_r][c].ch = ' '; scr[cur_r][c].attr = 0; }
		} else if (p0 == 1) {
			for (c = 0; c <= cur_c && c < cols; c++) { scr[cur_r][c].ch = ' '; scr[cur_r][c].attr = 0; }
		} else if (p0 == 2) {
			clear_row(cur_r);
		}
		break;
	case 'm':
		if (csi_np == 0) {
			cur_attr = 0;
			break;
		}
		for (i = 0; i < csi_np; i++) {
			int v = csi_p[i];
			if (v == 0) cur_attr = 0;
			else if (v == 1) cur_attr |= 2;
			else if (v == 7) cur_attr |= 1;
			else if (v == 22) cur_attr &= ~2;
			else if (v == 27) cur_attr &= ~1;
		}
		break;
	case 'L':
		r = p0 > 0 ? p0 : 1;
		if (r > rows - cur_r) r = rows - cur_r;
		memmove(scr[cur_r + r], scr[cur_r], sizeof(scr[0]) * (rows - cur_r - r));
		for (i = 0; i < r; i++) clear_row(cur_r + i);
		break;
	case 'M':
		r = p0 > 0 ? p0 : 1;
		if (r > rows - cur_r) r = rows - cur_r;
		memmove(scr[cur_r], scr[cur_r + r], sizeof(scr[0]) * (rows - cur_r - r));
		for (i = 0; i < r; i++) clear_row(rows - 1 - i);
		break;
	case 'P':
		c = p0 > 0 ? p0 : 1;
		if (c > cols - cur_c) c = cols - cur_c;
		memmove(&scr[cur_r][cur_c], &scr[cur_r][cur_c + c], sizeof(struct cell) * (cols - cur_c - c));
		for (i = cols - c; i < cols; i++) { scr[cur_r][i].ch = ' '; scr[cur_r][i].attr = 0; }
		break;
	}
}

static void feed_bytes(const char *s, int n)
{
	int i;
	for (i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)s[i];
		if (esc_st == 1) {
			if (ch == '[') {
				esc_st = 2;
				csi_np = 0;
				csi_priv = 0;
				csi_p[0] = 0;
			} else if (ch == '(' || ch == ')') {
				esc_st = 3;
			} else if (ch == 'c') {
				cur_attr = 0;
				clear_screen();
				esc_st = 0;
			} else if (ch == 'M') {
				if (cur_r > 0) cur_r--;
				else {
					memmove(scr[1], scr[0], sizeof(scr[0]) * (rows - 1));
					clear_row(0);
				}
				esc_st = 0;
			} else {
				esc_st = 0;
			}
			continue;
		}
		if (esc_st == 2) {
			if (ch == '?') {
				csi_priv = 1;
			} else if (ch >= '0' && ch <= '9') {
				if (csi_np == 0) { csi_np = 1; csi_p[0] = 0; }
				csi_p[csi_np - 1] = csi_p[csi_np - 1] * 10 + (ch - '0');
			} else if (ch == ';') {
				if (csi_np == 0) { csi_np = 1; csi_p[0] = 0; }
				if (csi_np < 8) csi_p[csi_np++] = 0;
			} else if (ch >= 0x40 && ch <= 0x7e) {
				handle_csi((char)ch);
				esc_st = 0;
			} else {
				esc_st = 0;
			}
			continue;
		}
		if (esc_st == 3) {
			esc_st = 0;
			continue;
		}
		switch (ch) {
		case 0x1b: esc_st = 1; break;
		case '\r': cur_c = 0; break;
		case '\n':
			if (++cur_r >= rows) {
				cur_r = rows - 1;
				scroll_up();
			}
			break;
		case '\b':
			if (cur_c > 0) cur_c--;
			break;
		case '\t':
			cur_c = (cur_c + 8) & ~7;
			if (cur_c >= cols) cur_c = cols - 1;
			break;
		case '\a':
			nug_beep();
			break;
		default:
			if (ch >= 0x20 && ch < 0x7f)
				put_ch((char)ch);
			break;
		}
	}
}

static const struct cell *vis_row(int r)
{
	int v = r - sb_off;
	if (v >= 0)
		return scr[v];
	{
		int hidx = hist_n + v;
		if (hidx < 0 || hidx >= hist_n)
			return NULL;
		return hist_buf[(hist_head + hidx) % HIST];
	}
}

static void draw_all(void)
{
	int r, c, w = cols * FW + SBW, h = rows * FH;
	int bg = inverse_video ? NUG_BLACK : NUG_WHITE;
	int fg_cell = inverse_video ? NUG_CELLS_INVERSE : NUG_CELLS;
	int inv_cell = inverse_video ? NUG_CELLS : NUG_CELLS_INVERSE;

	nug_fill(win, 0, 0, cols * FW, h, bg);
	for (r = 0; r < rows; r++) {
		const struct cell *row = vis_row(r);
		char line[MAX_C];
		if (!row)
			continue;
		c = 0;
		while (c < cols) {
			int inv = (row[c].attr & 1) ? 1 : 0;
			int start = c;
			while (c < cols && ((row[c].attr & 1) ? 1 : 0) == inv) {
				line[c - start] = row[c].ch ? row[c].ch : ' ';
				c++;
			}
			nug_text(win, start * FW, r * FH, NUG_MONO, inv ? inv_cell : fg_cell, line, c - start);
		}
	}
	/* Cursor */
	if (sb_off == 0 && cur_r >= 0 && cur_r < rows && cur_c >= 0 && cur_c < cols) {
		nug_fill(win, cur_c * FW, cur_r * FH, (cur_c + 1) * FW, (cur_r + 1) * FH, NUG_INVERT);
	}
	/* Selection highlight */
	if (sel_on) {
		nug_hilite_span(win, 0, 0, FW, FH, FH, sel_r0, sel_c0, sel_r1, sel_c1, cols, NULL, NULL);
	}
	/* Scrollbar */
	nug_fill(win, cols * FW, 0, w, h, NUG_WHITE);
	nug_fill(win, cols * FW, 0, cols * FW + 1, h, NUG_BLACK);
	if (hist_n > 0 && h > 20) {
		int track = h - 4;
		int th = (rows * track) / (rows + hist_n);
		int ty;
		if (th < 12) th = 12;
		ty = 2 + ((hist_n - sb_off) * (track - th)) / hist_n;
		nug_fill(win, cols * FW + 2, ty, w - 2, ty + th, NUG_BLACK);
	}
	nug_show();
}

static void set_pty_size(void)
{
	struct winsize ws;
	if (pty_fd < 0)
		return;
	ws.ws_col = (unsigned short)cols;
	ws.ws_row = (unsigned short)rows;
	ws.ws_xpixel = (unsigned short)(cols * FW);
	ws.ws_ypixel = (unsigned short)(rows * FH);
	ioctl(pty_fd, TIOCSWINSZ, &ws);
}

static int spawn_shell(void)
{
	int i, sfd = -1;
	char ppath[16] = "/dev/ptyp0";
	char tpath[16] = "/dev/ttyp0";

	for (i = 0; i < 4; i++) {
		ppath[9] = '0' + i;
		tpath[9] = '0' + i;
		pty_fd = open(ppath, O_RDWR | O_NOCTTY);
		if (pty_fd >= 0)
			break;
	}
	if (pty_fd < 0)
		return -1;
	fcntl(pty_fd, F_SETFL, O_NONBLOCK);
	set_pty_size();

	sh_pid = vfork();
	if (sh_pid == 0) {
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
		close(pty_fd);
		execl("/bin/sh", "-sh", (char *)0);
		_exit(127);
	}
	return sh_pid > 0 ? 0 : -1;
}

static void copy_selection(void)
{
	int r0 = sel_r0, c0 = sel_c0, r1 = sel_r1, c1 = sel_c1;
	char buf[2048];
	int len = 0, r, fd;

	if (!sel_on)
		return;
	if (r0 > r1 || (r0 == r1 && c0 > c1)) {
		int tr = r0, tc = c0;
		r0 = r1; c0 = c1; r1 = tr; c1 = tc;
	}
	for (r = r0; r <= r1 && len < (int)sizeof(buf) - 2; r++) {
		const struct cell *row = vis_row(r);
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

static void paste_clip(void)
{
	char buf[1024];
	int fd = open("/tmp/.nugclip", O_RDONLY), n;

	if (fd < 0 || pty_fd < 0)
		return;
	n = read(fd, buf, sizeof(buf));
	close(fd);
	if (n > 0)
		write(pty_fd, buf, n);
}

int main(void)
{
	int mview;
	struct nug_event e;

	if (nug_init() < 0)
		return 1;
	hist_buf = calloc(HIST, sizeof(*hist_buf));
	if (nug_screen_w < 560) {
		cols = 76;
		rows = 18;
	}
	clear_screen();
	nug_about("NugTerm\nVT100 terminal with scrollback for Nugget Linux.");
	nug_item_enable(NUG_MCOPY, 1);
	nug_item_enable(NUG_MPASTE, 1);
	mview = nug_menu("View");
	nug_item(mview, "64 x 18", M_SZ64, 0);
	nug_item(mview, "80 x 20", M_SZ80, 0);
	nug_item(mview, "-", 0, 0);
	nug_item(mview, "Clear Screen", M_CLEAR, 'K');
	nug_item(mview, "Clear Scrollback", M_CLRHIST, 0);
	nug_item(mview, "Reset", M_RESET, 0);
	nug_item(mview, "-", 0, 0);
	nug_item(mview, "White on Black", M_INV, 0);
	nug_item_check(M_INV, inverse_video);

	win = nug_window(cols * FW + SBW, rows * FH, NUG_GROW | NUG_REDRAWS | NUG_MULTI, "NugTerm");
	if (win < 0)
		return 1;
	nug_min_size(win, 30 * FW + SBW, 6 * FH);
	if (spawn_shell() < 0)
		return 1;
	draw_all();

	for (;;) {
		fd_set rfds;
		int nfd = nug_fd(), maxfd = nfd > pty_fd ? nfd : pty_fd;
		struct timeval tv = { 0, 100000 };

		if (nug_queued()) {
			if (nug_event(&e, 0) < 0)
				break;
		} else {
			nug_wait_ready();
			FD_ZERO(&rfds);
			FD_SET(nfd, &rfds);
			if (pty_fd >= 0)
				FD_SET(pty_fd, &rfds);
			if (select(maxfd + 1, &rfds, NULL, NULL, &tv) < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if (pty_fd >= 0 && FD_ISSET(pty_fd, &rfds)) {
				char buf[512];
				int n = read(pty_fd, buf, sizeof(buf));
				if (n > 0) {
					sb_off = 0;
					sel_on = 0;
					feed_bytes(buf, n);
					draw_all();
				} else if (n == 0 || (n < 0 && errno != EAGAIN)) {
					break;
				}
			}
			if (!FD_ISSET(nfd, &rfds)) {
				if (sh_pid > 0 && waitpid(sh_pid, NULL, WNOHANG) > 0)
					break;
				continue;
			}
			if (nug_event(&e, 0) <= 0)
				continue;
		}

		if (e.type == NUG_CLOSED)
			break;
		else if (e.type == NUG_EXPOSE)
			draw_all();
		else if (e.type == NUG_SIZE) {
			cols = (e.x - SBW) / FW;
			rows = e.y / FH;
			if (cols < 20) cols = 20;
			if (cols > MAX_C) cols = MAX_C;
			if (rows < 4) rows = 4;
			if (rows > MAX_R) rows = MAX_R;
			if (cur_r >= rows) cur_r = rows - 1;
			if (cur_c >= cols) cur_c = cols - 1;
			set_pty_size();
			draw_all();
		} else if (e.type == NUG_KEY && pty_fd >= 0) {
			sb_off = 0;
			sel_on = 0;
			write(pty_fd, e.key, e.n);
		} else if (e.type == NUG_DOWN) {
			if (e.x >= cols * FW) {
				int h = rows * FH;
				if (hist_n > 0 && h > 0) {
					sb_off = hist_n - (e.y * hist_n) / h;
					if (sb_off < 0) sb_off = 0;
					if (sb_off > hist_n) sb_off = hist_n;
					draw_all();
				}
			} else {
				sel_r0 = sel_r1 = e.y / FH;
				sel_c0 = sel_c1 = e.x / FW;
				if (sel_r0 >= rows) sel_r0 = sel_r1 = rows - 1;
				if (sel_c0 >= cols) sel_c0 = sel_c1 = cols - 1;
				sel_on = 1;
				sel_drag = 1;
				draw_all();
			}
		} else if (e.type == NUG_DRAG && sel_drag) {
			sel_r1 = e.y / FH;
			sel_c1 = e.x / FW;
			if (sel_r1 < 0) sel_r1 = 0;
			if (sel_r1 >= rows) sel_r1 = rows - 1;
			if (sel_c1 < 0) sel_c1 = 0;
			if (sel_c1 >= cols) sel_c1 = cols - 1;
			draw_all();
		} else if (e.type == NUG_UP) {
			sel_drag = 0;
		} else if (e.type == NUG_MENU) {
			if (e.x == NUG_MCOPY) copy_selection();
			else if (e.x == NUG_MPASTE) paste_clip();
			else if (e.x == M_CLEAR) { clear_screen(); draw_all(); }
			else if (e.x == M_CLRHIST) { hist_n = hist_head = sb_off = 0; draw_all(); }
			else if (e.x == M_RESET) { cur_attr = esc_st = 0; clear_screen(); draw_all(); }
			else if (e.x == M_INV) {
				inverse_video = !inverse_video;
				nug_item_check(M_INV, inverse_video);
				draw_all();
			} else if (e.x == M_SZ64) {
				nug_set_bounds(win, NUG_POS_AUTO, NUG_POS_AUTO, 64 * FW + SBW, 18 * FH);
			} else if (e.x == M_SZ80) {
				nug_set_bounds(win, NUG_POS_AUTO, NUG_POS_AUTO, 80 * FW + SBW, 20 * FH);
			}
		}
	}
	if (sh_pid > 0)
		kill(sh_pid, SIGHUP);
	if (pty_fd >= 0)
		close(pty_fd);
	return 0;
}
