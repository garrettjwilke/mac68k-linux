/*
 * nugdesk: the Nugget Linux desktop in one program, on the Mac Plus
 * (-DMACPLUS) and on the Lisa. It looks and works as the Plus's Nano-X
 * desktop (NADS: desktop/, nxfiles and nanowm), drawn straight to the
 * screen with no window server:
 *
 *   - the menu bar: the triangle (About, Settings, Restart, Shut Down,
 *     Quit Desktop), Apps, Disk, Edit, and the time
 *   - windows framed as on the Lisa: a white caption, the front window's
 *     title white in a black box between bars, close and minimize boxes at
 *     the left, a grow strip under the ones that resize; an outline while
 *     one's dragged or sized, through the desktop's gray; a title bar
 *     double-click WindowShades the window (or maximizes/minimizes, as
 *     Settings says), and shaded windows keep their title bar
 *   - an auto-hiding dock at the bottom: pinned app shortcuts and the
 *     running apps, minimized windows restored from their app's icon
 *   - the desktop's icons down the right (Nugget, the RAM disk, the
 *     Trash) and folder windows of icons, with a scroll bar
 *   - alerts, and the Lisa's Wait box
 *   - apps: Terminal (the shell on a pty), NugMon, About
 *
 * The system font is the Plus ROM's Chicago, read from the ROM (the Lisa
 * has none: the kernel's 6x11 there); the terminal's and NugMon's is
 * X's 6x13 (public domain), as the Plus desktop's. On the Plus the kernel
 * draws the pointer (/dev/kcursor, asm/macplus_cursor.h), as for Nano-X:
 * it moves while we're busy. On the Lisa, we draw it.
 *
 * There's no copy of what's under a window: what's uncovered is drawn
 * again (the desktop, then each window from the back). An open menu keeps
 * what's under it, and puts it back.
 *
 * The mouse is /dev/input/mice, the keys the console's (raw: they go to
 * the window in front; Option-N a new terminal, Option-W closes the front
 * window, Option-Q quits), and the console is in graphics mode while we
 * run.
 *
 * NUGDESK_SCRIPT=file: mouse and keys from a file instead, a line each,
 * for testing in MAME (whose mouse a script can't move):
 *   move X Y      the pointer to X, Y
 *   down / up     the left button
 *   rdown / rup   the right button
 *   rclick        a right click
 *   dbl           a double click
 *   key TEXT      typed (\n, \r, \e, \\ as in C; \cX Control-X)
 *   wait MS       before the next line
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <poll.h>
#include <sys/time.h>
#include <sys/wait.h>

/* every program the desktop starts gives up its asking to stay in RAM
 * (keep_in, at main), which a child would have from the fork */
static void keep_in(int on);
#define execl(...)	(keep_in(0), execl(__VA_ARGS__))
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>		/* (rename only) */
#include <linux/fd.h>
#if defined(MACPLUS) && !defined(SINGLE)	/* (the set's: networking) */
#include <sys/socket.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/route.h>
#endif

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned short GR_BITMAP;

#include "font6x11.h"		/* (the build makes these: the kernel's 6x11, */
#include "font6x13.h"		/*  X's 6x13 from Microwindows) */
#include "aboutlogo.h"		/* (desktop/: the About box's logo, 64x64) */
#include "wmicons.h"		/* the apps' icons */
#include "nugproto.h"		/* apps of their own (the SDK's) */

#ifdef MACPLUS
#ifndef SINGLE
#ifndef NO_HFS
#define MACDISK	1		/* Mac floppies (hfsd: the set's, not the single disk's) */
#else
#define NO_FLOPPIES 1
#endif
#define EDITOR	1		/* NugEdit (the set's) */
#endif
#include "asm/macplus_cursor.h"	/* (the kernel's: the pointer it draws) */
#define SW	512
#define SH	342
#define STRIDE	64
#define MACHINE	"Macintosh"
#else
#define SW	720
#define SH	364
#define STRIDE	90
#define MACHINE	"Lisa"
#define MACDISK	1		/* the ProFile's files: pfs (lisa/pfs.c), as hfsd, */
#define PROFILE	1		/*  its disk drive 0 */
#define FINDER	1		/* the Finder's ways: names on two lines, a View menu,
				 * renaming, a Trash that keeps, icons moved and
				 * shortcuts on the desktop (the Plus's disk is full) */
#define APPMENUS 1		/* the menu bar the front app's (its File, Edit, ...),
				 * the Application menu at the right: System 7's */
#endif
#if defined(MACDISK) && !defined(PROFILE) && !defined(NO_FLOPPIES)
#define FLOPPIES 1		/* (Floppy Saver: the Plus set's) */
#endif
#if defined(MACPLUS) && !defined(SINGLE)
/* the Plus set as the Lisa: the Finder's ways and the apps' menu bars */
#define FINDER	1
#define APPMENUS 1
#define SND_PANEL	1	/* (sound: the networking kernels' /dev/sound) */
#endif
#if defined(PROFILE) || (defined(MACPLUS) && !defined(SINGLE) && !defined(NO_HFS))
#define APPDISK	1		/* apps on a disk, in its Applications and Games
				 * folders (the Lisa's ProFile, a Plus floppy):
				 * the Apps menu's, each run from a copy on the
				 * RAM disk (pf_vol: that disk's icon) */
#endif
#if defined(MACPLUS) && defined(APPDISK)
#define ROOMCHECK 1		/* an app's room looked for before it starts;
				 * short, Free Memory: the desktop started again */
#endif

static u8 *fb;
static u8 *scr_fb;			/* (the screen's: fb may be a window's picture) */
/* what's drawn on: the screen, or an app's window's picture (fb pointed
 * at it; apps of their own) */
static int stride = STRIDE, surf_w = SW;

/* (no stdio: uClibc's printf and time zones are a good part of a program
 * here, and every KB of the root is RAM) */
static char *put_num(char *p, unsigned long n, int width)
{
	char t[12];
	int k = 0;

	do
		t[k++] = '0' + n % 10;
	while (n /= 10);
	while (width-- > k)
		*p++ = ' ';
	while (k)
		*p++ = t[--k];
	*p = 0;
	return p;
}

static int hexnum_c(int c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 :
	       c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* a hex number from *p on (spaces first), *p left after it */
static unsigned long hexnum_s(char **p)
{
	unsigned long n = 0;
	int d;

	while (**p == ' ' || **p == '\t')
		(*p)++;
	while ((d = hexnum_c(**p)) >= 0) {
		n = n * 16 + d;
		(*p)++;
	}
	return n;
}

static char *put_str(char *p, const char *s)
{
	while (*s)
		*p++ = *s++;
	*p = 0;
	return p;
}

/* strings, one after another, into d (n long): the last NULL */
static void cat(char *d, int n, ...)
{
	va_list ap;
	const char *s;
	int k = strlen(d);

	va_start(ap, n);
	while ((s = va_arg(ap, const char *)))
		while (*s && k < n - 1)
			d[k++] = *s++;
	d[k] = 0;
	va_end(ap);
}

#define SET(buf, ...)	((buf)[0] = 0, cat(buf, sizeof(buf), __VA_ARGS__, (char *)0))
#define ADD(buf, ...)	cat(buf, sizeof(buf), __VA_ARGS__, (char *)0)

static void say(const char *s)
{
	write(2, s, strlen(s));
}

/* ms from the desktop's start (32-bit sums: a 64-bit multiply and divide
 * are library calls on the 68000, and this is asked several times a loop;
 * good for 24 days) */
/*
 * select(), done with poll(): the same set in and out, but the kernel's
 * work is less -- select zeroes and copies three sets each way, and on the
 * Lisa a round trip between two processes was 42 ms through select, 37
 * through poll (lisa/test/rtt.sh).
 */
static int poll_set(int maxfd, fd_set *rd, struct timeval *tv)
{
	struct pollfd pf[32];
	int np = 0, fd, n, i;

	for (fd = 0; fd <= maxfd && np < 32; fd++)
		if (FD_ISSET(fd, rd)) {
			pf[np].fd = fd;
			pf[np].events = POLLIN;
			pf[np++].revents = 0;
		}
	n = poll(pf, np, tv ? tv->tv_sec * 1000 + tv->tv_usec / 1000 : -1);
	FD_ZERO(rd);
	if (n > 0)
		for (i = 0; i < np; i++)
			if (pf[i].revents & (POLLIN | POLLHUP | POLLERR))
				FD_SET(pf[i].fd, rd);
	return n;
}

/* the main loop's clock, read once a turn (after its wait): for what runs
 * each turn and only wants roughly when -- the ticks, the clock, the
 * drives, the tray. Each read is a system call, 1-2 ms on the Lisa, and a
 * turn took five or six of them: a mouse moved by hand is ~60 turns a
 * second, and that was most of the machine */
static long long loop_ms;

#ifdef KEYLOG
/*
 * (A test build, NUGDESK_CFLAGS=-DKEYLOG: each key's time from read to
 * drawn, to /tmp/keylog -- in the desktop's own window, at once; an app's,
 * when its next drawing is on the screen.)
 */
static long long kl_t0;
static int kl_app;
int kl_frows;

static long long kl_now(void)
{
	struct timeval tv;

	gettimeofday(&tv, NULL);
	return (long long)tv.tv_sec * 1000000 + tv.tv_usec;
}

static void kl_done(const char *where)
{
	FILE *f;

	if (!kl_t0 || !(f = fopen("/tmp/keylog", "a")))
		return;
	fprintf(f, "%s %lld frows %d\n", where, (kl_now() - kl_t0) / 1000, kl_frows);
	kl_frows = 0;
	fclose(f);
	kl_t0 = 0;
}
#endif

/* (the screen's blanks counted, by the kernel, read where it keeps them
 * -- MACPLUSFB_VBLADDR: no MMU; 16.6 ms each. The clock's 40 ms steps
 * were too coarse to pace an app's drags by: see blank_ms) */
#define MACPLUSFB_VBLADDR _IOR('F', 0x95, unsigned long)
static volatile unsigned long *vbl_cnt;

static long long now_ms(void);

/* ms, by the blanks (16.6 ms apart), where the clock (now_ms) moves by 40 */
static long long blank_ms(void)
{
	unsigned long n;

	if (!vbl_cnt)
		return now_ms();
	n = *vbl_cnt;
	return (long long)n * 16 + (n * 5 >> 3);
}

static long long now_ms(void)
{
	static long base = -1;
	struct timeval tv;

	gettimeofday(&tv, NULL);
	if (base < 0)
		base = tv.tv_sec;
	return (long)(tv.tv_sec - base) * 1000 + (long)tv.tv_usec / 1000;
}

/* MemAvailable (free, and the page cache that can go), in bytes (-1: unknown) */
static long mem_avail(void)
{
	char b[200], *q;
	int fd = open("/proc/meminfo", O_RDONLY), n;

	if (fd < 0)
		return -1;
	n = read(fd, b, sizeof(b) - 1);
	close(fd);
	if (n <= 0)
		return -1;
	b[n] = 0;
	if (!(q = strstr(b, "MemAvailable:")))
		return -1;
	return atol(q + 13) * 1024;
}

#ifdef TLOG	/* (a test's, NUGDESK_CFLAGS=-DTLOG: when each thing happened,
		 * in /tmp/tl -- the clock's ms, the CPU's, what) */
#include <sys/times.h>
static void tl(const char *a, const char *b)
{
	char t[200], *p = put_num(t, (unsigned long)blank_ms(), 0);
	int fd = open("/tmp/tl", O_WRONLY | O_CREAT | O_APPEND, 0644);
	struct tms tt;

	times(&tt);	/* (its time on the CPU too, in 100ths: against the clock's) */
	*p++ = ' ';
	p = put_num(p, (unsigned long)(tt.tms_utime + tt.tms_stime), 0);
	*p++ = ' ';
	p = put_str(p, a);
	*p++ = ' ';
	strncpy(p, b ? b : "", 60);
	p[60] = 0;
	p += strlen(p);
	*p++ = '\n';
	write(fd, t, p - t);
	close(fd);
}
#else
#define tl(a, b)
#endif

static int quit;
static int button;			/* the mouse's, as last seen */
static int mouse_rdown;			/* right button (or Ctrl-click) down: a right click */
struct win;
static void open_menu_at(struct win *owner, int which);
static void close_menu(void);
static void open_context(int x, int y, void (*build)(void), void (*choose)(int, int));

/* Screensaver: a few built-in flashing patterns for old CRTs, after the
 * screen has been idle for saver_secs (0: never). The mouse speed is a
 * percent of the raw pointer motion (the Plus's kernel cursor reads
 * macplus_cursor.speed; ours scales the reports). */
#define NSAVER	4
#define SAVER_MAX_PAR	3
static int saver_cfg[NSAVER][SAVER_MAX_PAR];
static const char *saver_name(int i)
{
	switch (i) {
	case 0: return "Flashing Bars";
	case 1: return "Bouncing Ball";
	case 2: return "Lightspeed";
	default: return "Checkerboard";
	}
}
static int saver_nparams(int kind)
{
	(void)kind;
	return 2;
}
static int saver_param_def(int kind, int i)
{
	switch (kind) {
	case 0: return i ? 4 : 16;		/* bars, speed */
	case 1: return i ? 42 : 4;		/* speed, ball size */
	case 2: return i ? 5 : 64;		/* stars, speed */
	default: return i ? 4 : 5;		/* flip speed, flips per size */
	}
}
static int saver_param_min(int kind, int i)
{
	switch (kind) {
	case 0: return i ? 1 : 2;
	case 1: return i ? 8 : 1;
	case 2: return i ? 1 : 8;
	default: return 1;
	}
}
static int saver_param_max(int kind, int i)
{
	switch (kind) {
	case 0: return i ? 10 : 40;
	case 1: return i ? 120 : 10;
	case 2: return i ? 10 : 160;
	default: return i ? 16 : 10;
	}
}
static const char *saver_param_name(int kind, int i)
{
	switch (kind) {
	case 0: return i ? "Speed" : "Bars";
	case 1: return i ? "Ball size" : "Speed";
	case 2: return i ? "Speed" : "Stars";
	default: return i ? "Amount of flips" : "Flip speed";
	}
}
static int saver_clamp(int kind, int i, int v)
{
	int lo = saver_param_min(kind, i), hi = saver_param_max(kind, i);

	return v < lo ? lo : v > hi ? hi : v;
}
static void saver_defaults(void)
{
	int k, i;

	for (k = 0; k < NSAVER; k++)
		for (i = 0; i < saver_nparams(k); i++)
			saver_cfg[k][i] = saver_param_def(k, i);
}
#define NMOUSE	4
static int mouse_speed = 1;
static int autoboot;			/* boot straight into the desktop */
static int mouse_speed_pct(void)
{
	switch (mouse_speed) {
	case 0: return 50;
	case 1: return 100;
	case 2: return 150;
	default: return 200;
	}
}
static const char *mouse_speed_name(int i)
{
	switch (i) {
	case 0: return "Slow";
	case 1: return "Normal";
	case 2: return "Fast";
	default: return "Very fast";
	}
}
static int saver_secs = 300;
static int saver_kind;
static int saver_on;
static long long saver_last, saver_next, saver_grace_until;
static u8 *saver_buf;
static int saver_cur_kind;
static int saver_cur_cfg[SAVER_MAX_PAR];
static unsigned int saver_frame;
static int mouse_remx, mouse_remy;
static int saver_suppress, saver_swallow;
static void saver_touch(void);
static void saver_wake(void);
static void saver_stop(void);
static void saver_tick(void);
static void mouse_speed_apply(void);
static int saver_direct_busy(void);
static struct appc *full_c;		/* (the app its NP_FULL has the screen) */
static struct win *cap_win;		/* (the app its NP_CAPTURE reads the mouse) */

/* Window-control and dock preferences (kept with the desktop's prefs) */
enum { DBL_MAX, DBL_MIN, DBL_SHADE };
static int dbl_action = DBL_SHADE;	/* title bar double-click: Window Shade */
static int dock_autohide = 1;
static int dock_peek = 1;
enum { DOCK_MOD_NONE, DOCK_MOD_CMD, DOCK_MOD_OPT, DOCK_MOD_SHIFT };
static int dock_modifier = DOCK_MOD_NONE;
#define DOCK_MAXPINS	10
#define DOCK_MAXENT	10
#define DOCK_PICK_MAX	24
struct dockent;
static char (*dock_pins)[24];
static char (*dock_edit_pins)[24];
static char (*dock_pick)[24];
static struct dockent *dock_ents;
static int ndock_pins, ndock_edit;
static int dock_pins_init;
static int dock_edit, dock_sel, dock_add_at;
static int dock_pick_n, dock_pick_top;
static const char *const dock_default_pins[] = {
	"NugEdit", "Scribble", "Calculator", "NugMon", "NugTerm",
};
#define NDOCK_DEFAULT	(int)(sizeof(dock_default_pins) / sizeof(dock_default_pins[0]))

/* pipes from helpers, watched in the main loop: fd and what reads it */
#define NWATCH	8
static struct { int fd; void (*read)(void); } watch[NWATCH];

static void fd_watch(int fd, void (*rd)(void))
{
	int i;

	for (i = 0; i < NWATCH; i++)
		if (!watch[i].read) {
			watch[i].fd = fd;
			watch[i].read = rd;
			return;
		}
}

static void fd_unwatch(int fd)
{
	int i;

	for (i = 0; i < NWATCH; i++)
		if (watch[i].read && watch[i].fd == fd)
			watch[i].read = NULL;
}

/* ---- drawing, within clip ---- */

struct rect {
	int x0, y0, x1, y1;		/* x1, y1 past the edge */
};

static struct rect clip = { 0, 0, SW, SH };

enum { WHITE, BLACK, GRAY, INVERT, DIM, DESK, PAT };	/* DIM: half the pixels white;
						 * DESK the desktop's pattern; PAT fill_pat's */

static int max(int a, int b) { return a > b ? a : b; }
static int min(int a, int b) { return a < b ? a : b; }

static struct rect r_and(struct rect a, struct rect b)
{
	struct rect r = { max(a.x0, b.x0), max(a.y0, b.y0), min(a.x1, b.x1), min(a.y1, b.y1) };

	return r;
}

static int r_empty(struct rect r) { return r.x0 >= r.x1 || r.y0 >= r.y1; }

static int r_eq(struct rect a, struct rect b)
{
	return a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1;
}

static struct rect R(int x0, int y0, int x1, int y1)
{
	struct rect r = { x0, y0, x1, y1 };

	return r;
}

static struct rect r_union(struct rect a, struct rect b)
{
	if (r_empty(a))
		return b;
	if (r_empty(b))
		return a;
	return R(min(a.x0, b.x0), min(a.y0, b.y0), max(a.x1, b.x1), max(a.y1, b.y1));
}

static int r_in(struct rect r, int x, int y)
{
	return x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1;
}

/* the desktop's pattern, lined up with the screen: the Mac's 50% gray,
 * unless Wallpaper's changed it */
static u8 desk_pat[8] = { 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 };
#if defined(MACPLUS) && defined(FINDER)
/*
 * Or a picture (Wallpaper's): a MacPaint document from the disk's Wallpapers
 * folder, the screen's size -- its top left on the screen's, under the
 * menu bar its top rows. NULL: the pattern.
 */
#define WALLPICS 1
#define PIC_BYTES	(STRIDE * SH)
#define PIC_NAME(p)	((char *)(p) + PIC_BYTES)	/* (its name after it: 32 bytes) */
#define TH_W	170		/* the Wallpaper window's preview: a third its size */
#define TH_H	114
#define TH_WW	11		/* (its rows' words) */
/*
 * mkwallpapers.py's pictures, after the MacPaint document: the picture's
 * bits as they are (PIC_BYTES), "NUGR", then the preview ("NUGT", its rows:
 * TH_BYTES) -- at the start, the bits read straight into the desktop's,
 * nothing to unpack (a dithered photo's PackBits is all but as big, and
 * unpacking it took 0.22 s in MAME).
 */
#define TH_BYTES	(4 + TH_H * TH_WW * 2)
#define RAW_AT(size)	((size) - TH_BYTES - 4 - PIC_BYTES)
static u8 *desk_pic;
#define desk_pic_name	(desk_pic ? PIC_NAME(desk_pic) : "")

/*
 * The pictures' words, in one string, each after the last's NUL: a string's
 * address costs a slot in the data (-msep-data's table), and the desktop's
 * data is at its 32 KB block's limit -- one slot, not twenty.
 */
enum { T_WPDESK, T_WALLS, T_WPSEL, T_CANT, T_CHOOSE, T_SET, T_LOOK, T_NOFOLD, T_NOPICS,
       T_NOMEM, T_OPEN, T_PNTG, T_USEIT, T_NOW, T_PICEQ, T_PATTERN, T_PICTURE, T_DEFAULT, T_MAGIC, T_RAW, T_BAYER,
       T_PC3 };

static const char *wpt(int i)
{
	const char *t = "/tmp/.wpdesk\0:Wallpapers:\0/tmp/.wpsel\0Can't read it.\0"
		"Choose a picture first.\0Desktop picture set.\0Looking...\0No Wallpapers folder.\0"
		"No pictures in Wallpapers.\0Not enough memory.\0Opening it...\0PNTG\0"
		"Set Desktop to use it.\0This is the desktop's now.\0picture=\0Pattern\0Picture\0"
		"Ladybug\0"		/* (the desktop's picture till another's chosen) */
		"NUGT\0"		/* (a picture's preview, after it) */
		"NUGR\0"		/* (its bits as they are, before that) */
		/* (a 4 by 4 ordered dither's thresholds, the bits in 3: each + 1) */
		"\1\11\3\13\15\5\17\7\4\14\2\12\20\10\16\6\0\1\2\2\3\2\3\3\4";

	while (i--)
		t += strlen(t) + 1;
	return t;
}

/* the picture's part in r (and the clip): its bytes straight in, the edge
 * bytes' pixels in r only */
static void pic_fill(struct rect r)
{
	int y, bx0, bx1;
	u8 m0, m1;

	r = r_and(r, clip);
	if (r_empty(r))
		return;
	bx0 = r.x0 >> 3, bx1 = (r.x1 - 1) >> 3;
	m0 = 0xff >> (r.x0 & 7), m1 = 0xff << (7 - ((r.x1 - 1) & 7));
	if (bx0 == bx1)
		m0 &= m1;
	for (y = r.y0; y < r.y1; y++) {
		u8 *d = fb + y * stride;
		const u8 *b = desk_pic + y * STRIDE;

		d[bx0] = (d[bx0] & ~m0) | (b[bx0] & m0);
		if (bx1 > bx0) {
			if (bx1 - bx0 > 1)
				memcpy(d + bx0 + 1, b + bx0 + 1, bx1 - bx0 - 1);
			d[bx1] = (d[bx1] & ~m1) | (b[bx1] & m1);
		}
	}
}
#endif
static const u8 *fill_pat;		/* PAT's, its top left at fill_ox, fill_oy */
static int fill_ox, fill_oy;

/* draw68000.S: a fill's rows, a line of text's scanline, by hand */
void fill_rows(u8 *p, long stride, long h, long longs, long m0, long m1,
	       const u32 *tab, long how);
void text_row(u8 *row, const u16 *const *gp, const u8 *wid, long n, long nb,
	      long r2, long white);

/* the byte of pattern pat on row y */
static u8 pat_byte(int pat, int y)
{
	return pat == BLACK ? 0xff : pat == GRAY ? ((y & 1) ? 0x55 : 0xAA) :
	       pat == DIM ? ((y & 1) ? 0xAA : 0x55) : pat == DESK ? desk_pat[y & 7] :
	       pat == PAT ? (u8)(fill_pat[(y - fill_oy) & 7] >> (fill_ox & 7) |
				 fill_pat[(y - fill_oy) & 7] << (8 - (fill_ox & 7))) : 0;
}

static void fill(int x0, int y0, int x1, int y1, int pat)
{
	struct rect r = r_and(R(x0, y0, x1, y1), clip);
	int y;
	u8 *row;

	if (r_empty(r))
		return;
	/*
	 * The rows by hand (fill_rows): what's the same on each -- the edges'
	 * masks, the middle's bytes, words and longs, the pattern's eight
	 * rows -- worked out once here, not each row. (The middle lines up the
	 * same on every row only when the stride's even: else, as below.)
	 */
	if (!(stride & 1)) {
		int b0 = r.x0 >> 3, b1 = (r.x1 - 1) >> 3, mid = b1 - b0 - 1, i,
		    n = r.y1 - r.y0 < 8 ? r.y1 - r.y0 : 8;
		long how = pat == INVERT ? 1 : pat == DIM ? 2 : 0, longs = 0;
		u8 m0 = 0xff >> (r.x0 & 7), m1 = 0xff << (7 - ((r.x1 - 1) & 7));
		u32 tab[8];

		/* (the rows' bytes, as the longs the rows use: a solid fill's one
		 * in all eight; else only the rows there are -- most fills are
		 * small, and pat_byte for each of eight cost what the rows did) */
		if (pat == WHITE || pat == BLACK || pat == INVERT) {
			u32 v = pat == WHITE ? 0 : 0xffffffffu;

			for (i = 0; i < 8; i++)
				tab[i] = v;
		} else
			for (i = 0; i < n; i++) {
				u8 v = pat_byte(pat, r.y0 + i);

				tab[i] = (pat == DIM ? (u8)~v : v) * 0x01010101u;
			}
		row = fb + r.y0 * stride + b0;
		if (b0 == b1)
			m0 &= m1;
		else {
			how |= 0x800;			/* (a last byte, under m1) */
			if (mid > 0) {
				if ((long)(row + 1) & 1) {	/* (a byte first: then even) */
					how |= 0x100;
					mid--;
				}
				longs = mid >> 2;
				if (mid & 2)
					how |= 0x200;
				if (mid & 1)
					how |= 0x400;
			}
		}
		fill_rows(row, stride, r.y1 - r.y0, longs, m0, m1, tab, how);
		return;
	}
	for (y = r.y0, row = fb + r.y0 * stride; y < r.y1; y++, row += stride) {
		u8 v;
		int b0 = r.x0 >> 3, b1 = (r.x1 - 1) >> 3, b;
		u8 m0 = 0xff >> (r.x0 & 7), m1 = 0xff << (7 - ((r.x1 - 1) & 7));

		v = pat_byte(pat, y);
		if (b0 == b1)
			m0 &= m1;
		if (pat == INVERT || pat == DIM) {
			if (pat == INVERT) {
				row[b0] ^= m0;
				for (b = b0 + 1; b < b1; b++)
					row[b] ^= 0xff;
				if (b0 != b1)
					row[b1] ^= m1;
			} else {
				row[b0] &= ~(v & m0);
				for (b = b0 + 1; b < b1; b++)
					row[b] &= ~v;
				if (b0 != b1)
					row[b1] &= ~(v & m1);
			}
			continue;
		}
		row[b0] = (row[b0] & ~m0) | (v & m0);
		if (b0 != b1) {
			memset(row + b0 + 1, v, b1 - b0 - 1);
			row[b1] = (row[b1] & ~m1) | (v & m1);
		}
	}
}

/* a rectangle's outline, w by h at x, y (as GrRect) */
static void rect(int x, int y, int w, int h, int pat)
{
	fill(x, y, x + w, y + 1, pat);
	fill(x, y + h - 1, x + w, y + h, pat);
	fill(x, y + 1, x + 1, y + h - 1, pat);
	fill(x + w - 1, y + 1, x + w, y + h - 1, pat);
}

/* the n first bits of v at x, y: how they're put */
enum { P_COPY, P_SET, P_CLR, P_XOR };

static void put_bits(int x, int y, u16 v, int n, int how)
{
	unsigned int vv, mm, allow = ~0u;
	int b, i;

	if (n <= 0 || y < clip.y0 || y >= clip.y1 || x >= clip.x1 || x + n <= clip.x0)
		return;
	if (x < clip.x0 || x + n > clip.x1) {
		allow = 0;
		for (i = 0; i < n; i++)
			if (x + i >= clip.x0 && x + i < clip.x1)
				allow |= 0x800000u >> ((x & 7) + i);
	}
	/* 24 bits: the first pixel at bit 23 - (x & 7) */
	vv = ((unsigned int)v << 8) >> (x & 7);
	mm = ((((0xffffu << (16 - n)) & 0xffff) << 8) >> (x & 7)) & allow;
	if (how != P_COPY)
		mm &= vv;
	for (b = 0; b < 3; b++) {
		int bx = (x >> 3) + b;
		u8 bm = mm >> (16 - 8 * b), bv = vv >> (16 - 8 * b), *p;

		if (!bm || bx < 0 || bx >= stride)
			continue;
		p = fb + y * stride + bx;
		switch (how) {
		case P_COPY: *p = (*p & ~bm) | (bv & bm); break;
		case P_SET: *p |= bm; break;
		case P_CLR: *p &= ~bm; break;
		case P_XOR: *p ^= bm; break;
		}
	}
}

/* a bitmap of w by h, rows of (w + 15) / 16 words */
static void blit_s(int x, int y, int w, int h, const u16 *bits, int words, int how)
{
	int r, c;

	for (r = 0; r < h; r++)
		for (c = 0; c < (w + 15) / 16; c++)
			put_bits(x + 16 * c, y + r, bits[r * words + c], min(16, w - 16 * c), how);
}

static void blit(int x, int y, int w, int h, const u16 *bits, int how)
{
	int r, c, words = (w + 15) / 16;

	/* (copied on a byte, all of its width inside the clip: its rows' bytes
	 * straight in -- a paint program's picture, sent whole) */
	if (how == P_COPY && !(x & 7) && x >= clip.x0 && x + w <= clip.x1 && x >= 0 &&
	    x + w <= surf_w) {
		int nb = w >> 3, tail = w & 7;
		u8 tm = 0xff << (8 - tail);
		u8 *row = fb + (y > clip.y0 ? y : clip.y0) * stride + (x >> 3);

		for (r = y < clip.y0 ? clip.y0 - y : 0; r < h && y + r < clip.y1; r++, row += stride) {
			const u8 *src = (const u8 *)(bits + r * words);

			memcpy(row, src, nb);
			if (tail)
				row[nb] = (row[nb] & ~tm) | (src[nb] & tm);
		}
		return;
	}
	/* (all of it inside the clip: its rows straight, a word shifted once
	 * and put in its three bytes, without put_bits' checks a word -- an
	 * icon's mask and picture, two of these, were each 64 calls) */
	if (x >= clip.x0 && x + w <= clip.x1 && y >= clip.y0 && y + h <= clip.y1 &&
	    x >= 0 && y >= 0 && x + w <= surf_w) {
		int sh = x & 7;
		u8 *row = fb + y * stride + (x >> 3);

		for (r = 0; r < h; r++, row += stride) {
			const u16 *src = bits + r * words;
			u8 *p = row;

			for (c = 0; c < words; c++, p += 2) {
				int n = w - 16 * c;
				unsigned int vv = ((unsigned int)src[c] << 8) >> sh;
				unsigned int mm = (((n >= 16 ? 0xffffu : (0xffffu << (16 - n)) & 0xffff) << 8)) >> sh;
				int b;

				if (how != P_COPY)
					mm &= vv;
				for (b = 0; b < 3; b++) {
					u8 bm = mm >> (16 - 8 * b), bv = vv >> (16 - 8 * b);

					if (!bm)
						continue;
					switch (how) {
					case P_COPY: p[b] = (p[b] & ~bm) | (bv & bm); break;
					case P_SET: p[b] |= bm; break;
					case P_CLR: p[b] &= ~bm; break;
					case P_XOR: p[b] ^= bm; break;
					}
				}
			}
		}
		return;
	}
	for (r = 0; r < h; r++)
		for (c = 0; c < words; c++)
			put_bits(x + 16 * c, y + r, bits[r * words + c], min(16, w - 16 * c), how);
}

static unsigned int isqrt(unsigned int v)
{
	unsigned int r = 0, b = 1u << 30;

	while (b > v)
		b >>= 2;
	while (b) {
		if (v >= r + b) {
			v -= r + b;
			r = (r >> 1) + b;
		} else
			r >>= 1;
		b >>= 2;
	}
	return r;
}

/* ---- fonts ---- */

/*
 * The system font (menus, titles, labels, dialogs): Chicago 12, the Plus
 * ROM's own (FONT 12 in its resources), its printable ASCII copied out as
 * the Plus desktop's server does (genfont.c); the kernel's 6x11 where
 * there's no such ROM (the Lisa).
 */
#define CH_FIRST	32
#define CH_COUNT	95
/* (these three: malloc'd, by the desktop only -- FrogSurf and modem are
 * this program too, and every process of it would carry them in bss) */
static u16 *sf_bits;		/* [CH_COUNT * 16] */
static u8 sf_w[CH_COUNT];
static int font_h = 11, font_asc = 9;

static int sf_alloc(void)
{
	if (!sf_bits)
		sf_bits = calloc(CH_COUNT * 16, sizeof(*sf_bits));
	return sf_bits != NULL;
}

static void sysfont_6x11(void)
{
	int c, r;

	if (!sf_alloc())
		return;

	for (c = 0; c < CH_COUNT; c++) {
		sf_w[c] = 6;
		for (r = 0; r < 11; r++)
			sf_bits[c * 16 + r] = font6x11[(CH_FIRST + c) * 11 + r] << 8;
	}
	font_h = 11;
	font_asc = 9;
}

#ifdef MACPLUS
#define ROM_BASE	((const u8 *)0x400000)
/* (the Plus's ROM is 128 KB; the SE's and the Classic's (version word not
 * 0x0075) 256 and 512, their resources' data reaching past 128 KB) */
#define ROM_SIZE	((ROM_BASE[8] << 8 | ROM_BASE[9]) == 0x0075 ? 0x20000UL : 0x40000UL)

static unsigned rd16(const u8 *p) { return p[0] << 8 | p[1]; }

/* the Mac, from its ROM: the Plus's version word 0x0075; the SE's and the
 * Classic's 0x0276, the Classic's ROM 512 KB (its second 256 KB not the
 * first again, as the SE's mirror is) */
static const char *mac_model(void)
{
	if (rd16(ROM_BASE + 8) == 0x0075)
		return "Macintosh Plus";
	return memcmp(ROM_BASE, ROM_BASE + 0x40000, 64) ? "Macintosh Classic" : "Macintosh SE";
}
static unsigned long rd32(const u8 *p) { return (unsigned long)rd16(p) << 16 | rd16(p + 2); }

/* FONT 12 in the ROM: its data, or NULL */
static const u8 *rom_font(void)
{
	const u8 *r = ROM_BASE, *map, *tl, *e;
	unsigned long m = rd32(r + 0x1a);	/* the resource map's offset */
	int nt, i, j;

	if (m < 0x100 || m + 4 + 32 > ROM_SIZE)
		return NULL;
	map = r + m + 4;
	tl = map + rd16(map + 24);		/* the type list */
	if (tl < r || tl + 2 > r + ROM_SIZE)
		return NULL;
	nt = rd16(tl) + 1;
	for (i = 0; i < nt && i < 64; i++) {
		const u8 *t = tl + 2 + 8 * i;

		if (t + 8 > r + ROM_SIZE || memcmp(t, "FONT", 4))
			continue;
		for (j = 0; j <= (int)rd16(t + 4); j++) {
			unsigned long d;

			e = tl + rd16(t + 6) + 12 * j;
			if (e + 8 > r + ROM_SIZE || rd16(e) != 12)
				continue;
			d = rd32(e + 4) & 0xffffff;
			return d + 26 < ROM_SIZE ? r + d : NULL;
		}
	}
	return NULL;
}

/* CURS 4 (classic Mac wristwatch) in the ROM: 32 B ink, 32 B mask, 2 B hy, 2 B hx */
static const u8 *rom_curs(int id)
{
	const u8 *r = ROM_BASE, *map, *tl, *e;
	unsigned long m = rd32(r + 0x1a);
	int nt, i, j;

	if (m < 0x100 || m + 4 + 32 > ROM_SIZE)
		return NULL;
	map = r + m + 4;
	tl = map + rd16(map + 24);
	if (tl < r || tl + 2 > r + ROM_SIZE)
		return NULL;
	nt = rd16(tl) + 1;
	for (i = 0; i < nt && i < 64; i++) {
		const u8 *t = tl + 2 + 8 * i;

		if (t + 8 > r + ROM_SIZE || memcmp(t, "CURS", 4))
			continue;
		for (j = 0; j <= (int)rd16(t + 4); j++) {
			unsigned long d;

			e = tl + rd16(t + 6) + 12 * j;
			if (e + 8 > r + ROM_SIZE || (short)rd16(e) != id)
				continue;
			d = rd32(e + 4) & 0xffffff;
			return d + 68 <= ROM_SIZE ? r + d : NULL;
		}
	}
	return NULL;
}

static int sysfont_chicago(void)
{
	const u8 *f = rom_font(), *bits, *loc, *ow;
	int fc, lc, h, rw, kern, c, y, x;

	if (!f)
		return 0;
	fc = rd16(f + 2);
	lc = rd16(f + 4);
	kern = (short)rd16(f + 8);
	h = rd16(f + 14);
	rw = rd16(f + 24);
	if (fc > CH_FIRST || lc < CH_FIRST + CH_COUNT - 1 || h > 16 || h < 8 || rw < 1)
		return 0;
	bits = f + 26;
	loc = bits + rw * 2 * h;
	ow = loc + 2 * (lc - fc + 3);
	if (ow + 2 * (lc - fc + 3) > ROM_BASE + ROM_SIZE || !sf_alloc())
		return 0;
	for (c = 0; c < CH_COUNT; c++) {
		int i = CH_FIRST + c - fc, owv, x0, x1, off, wid;

		if (rd16(ow + 2 * i) == 0xffff)
			i = lc - fc + 1;
		owv = rd16(ow + 2 * i);
		x0 = rd16(loc + 2 * i);
		x1 = rd16(loc + 2 * i + 2);
		off = (owv >> 8) + kern;
		wid = owv & 0xff;
		if (wid > 16)
			wid = 16;
		sf_w[c] = wid;
		for (y = 0; y < h; y++) {
			u16 v = 0;

			for (x = x0; x < x1; x++) {
				int px = off + x - x0;

				if (px >= 0 && px < 16 && (bits[y * rw * 2 + x / 8] >> (7 - x % 8) & 1))
					v |= 0x8000 >> px;
			}
			sf_bits[c * 16 + y] = v;
		}
	}
	font_h = h;
	font_asc = rd16(f + 18);
	return 1;
}
#endif

static int ch_index(u8 c)
{
	return c >= CH_FIRST && c < CH_FIRST + CH_COUNT ? c - CH_FIRST : '?' - CH_FIRST;
}

static int text_w(const char *s, int n)
{
	int w = 0;

	while (n-- > 0 && *s)
		w += sf_w[ch_index(*s++)];
	return w;
}

static int str_w(const char *s) { return text_w(s, strlen(s)); }

/* n characters of s at x, its top at y, in BLACK or WHITE (only the
 * glyphs' own pixels: the ground's what's there) */
static void text_n(int x, int y, const char *s, int n, int color)
{
	int w = text_w(s, n), r0, r1;

	/* (cut by the clip's side: the glyphs wholly showing through the fast
	 * way below, the one or two cut, slowly) */
	r0 = max(0, clip.y0 - y);
	r1 = min(font_h, clip.y1 - y);
	if (r0 >= r1 || x >= clip.x1 || x + w + 16 <= clip.x0)
		return;
	if ((x < clip.x0 || x < 0 || x + w > clip.x1) && n > 1) {
		int k = 0, gx = x;
		const char *p = s;

		/* (one glyph at a time: each as the whole string would be) */
		for (; k < n && *p; k++, p++) {
			int cw = sf_w[ch_index(*p)];

			if (gx + cw > clip.x0 - 16 && gx < clip.x1)
				text_n(gx, y, p, 1, color);
			gx += cw;
		}
		return;
	}
	/* all of it showing (nearly always): a row of the whole string at a
	 * time, the glyphs' bits gathered and put a byte at a time */
	if (x >= clip.x0 && x >= 0 && x + w + 16 <= surf_w && x + w <= clip.x1) {
		const u16 *gp[64];
		u8 wd[64];
		int r, m = 0;
		const char *q = s;

		/* (by hand, text_row: each glyph's bits and width looked up once
		 * for the string, not on each of its rows) */
		for (r = n; r-- > 0 && *q && m < 64; q++, m++) {
			int c = ch_index(*q);

			gp[m] = sf_bits + c * 16;
			wd[m] = sf_w[c];
		}
		if (!(r >= 0 && *q)) {		/* (all of it: under 64) */
			for (r = r0; r < r1; r++)
				text_row(fb + (y + r) * stride + (x >> 3), gp, wd, m, x & 7, r * 2,
					 color == WHITE);
			return;
		}
		for (r = r0; r < r1; r++) {
			u8 *row = fb + (y + r) * stride + (x >> 3);
			unsigned long acc = 0;
			int nb = x & 7, k;
			const char *p = s;

			for (k = n; k-- > 0 && *p; p++) {
				int c = ch_index(*p);

				acc |= ((unsigned long)sf_bits[c * 16 + r] << 16) >> nb;
				nb += sf_w[c];
				while (nb >= 8) {
					if (color == WHITE)
						*row++ &= ~(u8)(acc >> 24);
					else
						*row++ |= (u8)(acc >> 24);
					acc <<= 8;
					nb -= 8;
				}
			}
			/* (what's left: the last glyph's, past its advance too) */
			for (k = 0; k < 3 && acc; k++) {
				if (color == WHITE)
					*row++ &= ~(u8)(acc >> 24);
				else
					*row++ |= (u8)(acc >> 24);
				acc <<= 8;
			}
		}
		return;
	}
	for (; n-- > 0 && *s; s++) {
		int c = ch_index(*s), r;

		if (x < clip.x1 && x + sf_w[c] > clip.x0 && y < clip.y1 && y + font_h > clip.y0)
			for (r = 0; r < font_h; r++)
				put_bits(x, y + r, sf_bits[c * 16 + r], 16, color == WHITE ? P_CLR : P_SET);
		x += sf_w[c];
	}
}

static void text(int x, int y, const char *s, int color)
{
	text_n(x, y, s, strlen(s), color);
}

/* ---- text boxes: their editing nugfield.c's (the SDK's apps' too), drawn
 * by nugtbox.c ---- */

#include "nugfield.c"
#include "nugtbox.c"

/* the fixed font (the terminal's, NugMon's, the tiles'): 6x13, a cell
 * painted (black on white, or inverted) */
#define FW	6
#define FH	13

/* (a terminal's cells: bit 7 bold -- drawn twice, a pixel apart. frow and
 * glyph look at it only while this is set: elsewhere such a byte's no
 * glyph, a blank) */
static u8 frow_bold;

static void glyph(int x, int y, u8 c, int inv)
{
	const u8 *g;
	int r, b = 0;

	if (x >= clip.x1 || x + FW <= clip.x0 || y >= clip.y1 || y + FH <= clip.y0)
		return;
	if (frow_bold && (c & 0x80))
		b = 1, c &= 0x7f;
	if (c < 32 || c > 126)
		c = ' ';
	g = font6x13 + FH * (c - 32);
	for (r = 0; r < FH; r++) {
		u8 v = b ? (g[r] | g[r] >> 1) & 0xfc : g[r];

		put_bits(x, y + r, (u16)(inv ? ~v : v) << 8, FW, P_COPY);
	}
}

/*
 * n cells of the fixed font in a row, opaque (inv: white on black): when
 * all of it shows, each scanline of the row gathered and put a byte at a
 * time (a glyph at a time was most of a terminal's or NugEdit's drawing)
 */
/* a cell's glyph in font6x13 (a space for what it hasn't) */
static int cell_glyph(char ch)
{
	u8 c = ch;

	return c < 32 || c > 126 ? 0 : c - 32;
}

/*
 * A terminal's background seen through (Translucent Background): its
 * shade, and the desktop behind it -- its picture, or its pattern, lined up
 * with the screen -- a quarter of whose pixels show: of white on black,
 * the desktop's white ones on a grid of dots; of black on white, its black
 * ones. Its letters solid, a line round each (the shade's: black round
 * white, white round black), to be read over the picture. frow_glass:
 * 1 white on black, 2 black on white, 0 not (terminal rows' alone).
 */
static u8 frow_glass;
static long long glass_at;	/* (a terminal seen through: its last redrawn whole) */
static int glass_due;		/* (and one waits: the loop back soon, for it) */
#define TCOLS_MAX	110		/* (a terminal's columns, at most: TCOLS) */

/* (the grid: white on black's an eighth of the pixels -- darker, the
 * user's choice; black on white's a quarter) */
#define GLASS_GRID(y, dark)	((dark) ? ((y) & 1 ? 0 : (y) & 2 ? 0x22 : 0x88) : ((y) & 1 ? 0x22 : 0x88))

static u8 glass_bg(int y, int bx, int dark)
{
	u8 w, g = GLASS_GRID(y, dark);

#ifdef WALLPICS
	w = desk_pic ? desk_pic[y * STRIDE + bx] : desk_pat[y & 7];
#else
	w = desk_pat[y & 7];
#endif
	return dark ? (u8)~(~w & g) : (u8)(w & g);
}

/* (byte bx's bits from x0 to x1) */
static u8 bits_in(int bx, int x0, int x1)
{
	int lo = max(x0, bx * 8), hi = min(x1, bx * 8 + 8);

	return lo >= hi ? 0 : (u8)((0xff >> (lo - bx * 8)) & (0xff << (bx * 8 + 8 - hi)));
}

/* (x0, y0 to x1, y1 in the clip: the background alone) */
static void glass_fill(int x0, int y0, int x1, int y1, int dark)
{
	int y, bx;

	x0 = max(x0, max(clip.x0, 0)), x1 = min(x1, min(clip.x1, surf_w));
	y0 = max(y0, clip.y0), y1 = min(y1, clip.y1);
	for (y = y0; y < y1 && x0 < x1; y++)
		for (bx = x0 >> 3; bx <= (x1 - 1) >> 3; bx++) {
			u8 m = bits_in(bx, x0, x1), *p = fb + y * stride + bx;

			*p = (*p & ~m) | (glass_bg(y, bx, dark) & m);
		}
}

/*
 * (The font's glyphs made ready, once, at the first: [0] each bold, [1] the
 * line round each, [2] round each bold -- 95 glyphs of FH rows each, as
 * font6x13. Not worked out each cell each scanline: that was 2.5 s a
 * terminal's redraw in MAME.)
 */
static u8 *glass_tab;

static int glass_tables(void)
{
	int c, r, k;

	if (glass_tab)
		return 1;
	if (!(glass_tab = malloc(3 * 95 * FH)))
		return 0;
	for (k = 0; k < 2; k++)
		for (c = 0; c < 95; c++)
			for (r = 0; r < FH; r++) {
				const u8 *f = font6x13 + FH * c;
				u8 g = f[r], gu = r ? f[r - 1] : 0, gd = r < FH - 1 ? f[r + 1] : 0, h;

				if (k) {
					g = (g | g >> 1) & 0xfc;
					gu = (gu | gu >> 1) & 0xfc;
					gd = (gd | gd >> 1) & 0xfc;
					glass_tab[FH * c + r] = g;
				}
				h = g | gu | gd;
				glass_tab[(1 + k) * 95 * FH + FH * c + r] = (h | h >> 1 | h << 1) & 0xfc;
			}
	return 1;
}

/* (n cells at x, y over the background: each scanline's letters and their
 * lines gathered a byte at a time -- four cells three bytes, as frow's --
 * then put over the background, the desktop's bytes read along the row) */
static void glass_row(int x, int y, const char *t, int n, int dark)
{
	u8 gb[(TCOLS_MAX * FW) / 8 + 4], hb[(TCOLS_MAX * FW) / 8 + 4];
	const u8 *gp[TCOLS_MAX], *hp[TCOLS_MAX];
	int r, r0 = max(0, clip.y0 - y), r1 = min(FH, clip.y1 - y), k, i, nbytes;
	int x0 = max(x, max(clip.x0, 0)), x1 = min(x + n * FW, min(clip.x1, surf_w)), bx0 = x >> 3;

	if (x0 >= x1 || n > TCOLS_MAX || !glass_tables())
		return;
	for (k = 0; k < n; k++) {	/* (each cell's glyph and line, at row 0) */
		u8 c = t[k];
		int b = frow_bold && (c & 0x80), gi;

		if (frow_bold)
			c &= 0x7f;
		gi = FH * cell_glyph(c);
		gp[k] = b ? glass_tab + gi : font6x13 + gi;
		hp[k] = glass_tab + (b ? 2 : 1) * 95 * FH + gi;
	}
	nbytes = ((x & 7) + n * FW + 7) >> 3;
	for (r = r0; r < r1; r++) {
		int yy = y + r;
		u8 grid = GLASS_GRID(yy, dark), pat = desk_pat[yy & 7], *d = fb + yy * stride + bx0;
#ifdef WALLPICS
		const u8 *wall = desk_pic ? desk_pic + yy * STRIDE + bx0 : NULL;
#else
		const u8 *wall = NULL;
#endif

		k = 0, i = 0;
		if (!(x & 7))		/* (on a byte: four cells, three bytes) */
			for (; k + 4 <= n; k += 4, i += 3) {
				u8 g0 = gp[k][r], g1 = gp[k + 1][r], g2 = gp[k + 2][r], g3 = gp[k + 3][r];
				u8 h0 = hp[k][r], h1 = hp[k + 1][r], h2 = hp[k + 2][r], h3 = hp[k + 3][r];

				gb[i] = g0 | g1 >> 6, gb[i + 1] = g1 << 2 | g2 >> 4, gb[i + 2] = g2 << 4 | g3 >> 2;
				hb[i] = h0 | h1 >> 6, hb[i + 1] = h1 << 2 | h2 >> 4, hb[i + 2] = h2 << 4 | h3 >> 2;
			}
		{			/* (the rest: shifted in) */
			unsigned long ag = 0, ah = 0;
			int nb = (x + k * FW) & 7;

			for (; k < n; k++) {
				ag |= ((unsigned long)gp[k][r] << 24) >> nb;
				ah |= ((unsigned long)hp[k][r] << 24) >> nb;
				nb += FW;
				while (nb >= 8) {
					gb[i] = ag >> 24, hb[i++] = ah >> 24;
					ag <<= 8, ah <<= 8;
					nb -= 8;
				}
			}
			if (nb)
				gb[i] = ag >> 24, hb[i++] = ah >> 24;
		}
		for (k = 0; k < nbytes; k++) {
			int bx = bx0 + k;
			u8 w = wall ? wall[k] : pat, bg, v, m;

			m = bx * 8 >= x0 && bx * 8 + 8 <= x1 ? 0xff : bits_in(bx, x0, x1);
			if (!m)
				continue;
			bg = dark ? (u8)~(~w & grid) : (u8)(w & grid);
			v = dark ? (u8)((bg | hb[k]) & ~gb[k]) : (u8)((bg & ~hb[k]) | gb[k]);
			d[k] = m == 0xff ? v : (u8)((d[k] & ~m) | (v & m));
		}
	}
}

static void frow(int x, int y, const char *t, int n, int inv)
{
#ifdef KEYLOG
	{ extern int kl_frows; kl_frows++; }
#endif
	int r, k, r0, r1, k0, k1, cx0, cx1;

	if (n <= 0)
		return;
	if (frow_glass) {
		glass_row(x, y, t, n, frow_glass == 1);
		return;
	}
	/*
	 * Blanks at the end: a fill, not glyphs (a terminal's first draw was
	 * ~1,300 blank cells, glyph by glyph: 0.7 s in MAME, over a second on
	 * the Plus; a line of text ends in blanks too).
	 */
	for (k = n; k > 0 && t[k - 1] == ' '; k--)
		;
	if (n - k >= 4) {
		fill(x + k * FW, y, x + n * FW, y + FH, inv ? BLACK : WHITE);
		n = k;
		if (!n)
			return;
	}
	/* (clipped: the scanlines showing, and the cells wholly showing
	 * gathered as below; only a cell cut by the clip's side, slowly) */
	r0 = max(0, clip.y0 - y);
	r1 = min(FH, clip.y1 - y);
	cx0 = max(clip.x0, 0);
	cx1 = min(clip.x1, surf_w);
	if (r0 >= r1 || x >= cx1 || x + n * FW <= cx0)
		return;
	k0 = x >= cx0 ? 0 : (cx0 - x + FW - 1) / FW;
	k1 = x + n * FW <= cx1 ? n : (cx1 - x) / FW;
	if (k0 > 0)
		glyph(x + (k0 - 1) * FW, y, t[k0 - 1], inv);
	if (k1 < n && k1 >= k0)
		glyph(x + k1 * FW, y, t[k1], inv);
	if (k1 <= k0)
		return;
	x += k0 * FW;
	t += k0;
	n = k1 - k0;
	/* on a byte (a terminal's rows are): four cells are three bytes, put
	 * as they are, a group of four at a time down its scanlines */
	if (!(x & 7) && n >= 4) {
		u8 im = inv ? 0xff : 0, *col = fb + (y + r0) * stride + (x >> 3);
		int m = n & ~3;

		for (k = 0; k < m && frow_bold; k += 4, col += 3) {	/* (bold cells among them) */
			const u8 *a = font6x13 + FH * cell_glyph(t[k] & 0x7f) + r0;
			const u8 *b = font6x13 + FH * cell_glyph(t[k + 1] & 0x7f) + r0;
			const u8 *c = font6x13 + FH * cell_glyph(t[k + 2] & 0x7f) + r0;
			const u8 *d = font6x13 + FH * cell_glyph(t[k + 3] & 0x7f) + r0;
			u8 ba = (signed char)t[k] >> 7, bb = (signed char)t[k + 1] >> 7, bc = (signed char)t[k + 2] >> 7,
			   bd = (signed char)t[k + 3] >> 7, *p = col;

			for (r = r0; r < r1; r++, p += stride, a++, b++, c++, d++) {
				u8 g0 = ((*a | (*a >> 1 & ba)) ^ im) & 0xfc, g1 = ((*b | (*b >> 1 & bb)) ^ im) & 0xfc;
				u8 g2 = ((*c | (*c >> 1 & bc)) ^ im) & 0xfc, g3 = ((*d | (*d >> 1 & bd)) ^ im) & 0xfc;

				p[0] = g0 | g1 >> 6;
				p[1] = g1 << 2 | g2 >> 4;
				p[2] = g2 << 4 | g3 >> 2;
			}
		}
		for (k = 0; k < m && !frow_bold; k += 4, col += 3) {
			const u8 *a = font6x13 + FH * cell_glyph(t[k]) + r0;
			const u8 *b = font6x13 + FH * cell_glyph(t[k + 1]) + r0;
			const u8 *c = font6x13 + FH * cell_glyph(t[k + 2]) + r0;
			const u8 *d = font6x13 + FH * cell_glyph(t[k + 3]) + r0;
			u8 *p = col;

			for (r = r0; r < r1; r++, p += stride) {
				u8 g0 = (*a++ ^ im) & 0xfc, g1 = (*b++ ^ im) & 0xfc;
				u8 g2 = (*c++ ^ im) & 0xfc, g3 = (*d++ ^ im) & 0xfc;

				p[0] = g0 | g1 >> 6;
				p[1] = g1 << 2 | g2 >> 4;
				p[2] = g2 << 4 | g3 >> 2;
			}
		}
		x += m * FW;
		t += m;
		n -= m;
	}
	if (n <= 0)
		return;
	for (r = r0; r < r1; r++) {
		u8 *p = fb + (y + r) * stride + (x >> 3);
		int nb = x & 7;
		unsigned long acc = nb ? (unsigned long)(*p & (0xff << (8 - nb))) << 24 : 0;

		for (k = 0; k < n; k++) {
			u8 c = t[k], g, b = frow_bold && (c & 0x80);

			if (b)
				c &= 0x7f;
			if (c < 32 || c > 126)
				c = ' ';
			g = font6x13[FH * (c - 32) + r];
			if (b)
				g = (g | g >> 1) & 0xfc;
			if (inv)
				g = ~g & 0xfc;
			acc |= ((unsigned long)g << 24) >> nb;
			nb += FW;
			while (nb >= 8) {
				*p++ = acc >> 24;
				acc <<= 8;
				nb -= 8;
			}
		}
		if (nb)
			*p = (u8)(acc >> 24) | (*p & (0xff >> nb));
	}
}

/*
 * n of the fixed font's glyphs in a row, transparent: only their black
 * pixels set (or, set 0, cleared to white) -- an app's text over what's
 * there (FrogSurf's page). Each glyph's scanline shifted to where it goes
 * and put in two bytes, its cells wholly in the clip; a cell cut by it,
 * slowly (each scanline of each glyph a put_bits was most of a page's
 * drawing: 1.7 s for FrogSurf's About page in MAME).
 */
static void gtext(int x, int y, const char *t, int n, int set)
{
	int r, k, r0 = max(0, clip.y0 - y), r1 = min(FH, clip.y1 - y);
	int cx0 = max(clip.x0, 0), cx1 = min(clip.x1, surf_w);

	if (n <= 0 || r0 >= r1)
		return;
	for (k = 0; k < n; k++, x += FW) {
		const u8 *g = font6x13 + FH * cell_glyph(t[k]) + r0;
		int sh = x & 7;
		u8 *p = fb + (y + r0) * stride + (x >> 3);

		if (t[k] == ' ' || x + FW <= cx0 || x >= cx1)
			continue;
		if (x < cx0 || x + FW > cx1 || (x >> 3) + 1 >= stride) {	/* (cut: slowly) */
			for (r = r0; r < r1; r++)
				put_bits(x, y + r, (u16)g[r - r0] << 8, FW, set ? P_SET : P_CLR);
			continue;
		}
		for (r = r0; r < r1; r++, p += stride) {
			unsigned int v = (unsigned int)(*g++ & 0xfc) << 8 >> sh;

			if (set) {
				p[0] |= v >> 8;
				p[1] |= v;
			} else {
				p[0] &= ~(v >> 8);
				p[1] &= ~v;
			}
		}
	}
}

static void ftext(int x, int y, const char *s, int n)
{
	for (; n-- > 0 && *s; s++, x += FW)
		glyph(x, y, *s, 0);
}

/* ---- the pointer: a black arrow with a white halo (the Plus desktop's) ---- */

static const u16 arrow_ink[16] = {
	0x0000, 0x4000, 0x6000, 0x7000, 0x7800, 0x7c00, 0x7e00, 0x7f00,
	0x7f80, 0x7fc0, 0x7c00, 0x6c00, 0x4600, 0x0600, 0x0300, 0x0000,
};
static const u16 arrow_mask[16] = {
	0xe000, 0xf000, 0xf800, 0xfc00, 0xfe00, 0xff00, 0xff80, 0xffc0,
	0xffe0, 0xffe0, 0xffe0, 0xff00, 0xff00, 0xef80, 0x0f80, 0x0780,
};
#define HOTX	1
#define HOTY	1
/*
 * Over an app's window, where it says (NP_HOT): a pointing hand (over a
 * link, as a browser's), or the I-beam (a field to type in); the desktop
 * changes it as the pointer moves, no app asked each time
 */
static const u16 hand_ink[16] = {
	0x0c00, 0x1200, 0x1200, 0x1200, 0x1380, 0x1270, 0x124c, 0xd24a,
	0x900a, 0x8802, 0x4002, 0x2002, 0x2004, 0x1004, 0x0808, 0x0ff8,
};
static const u16 hand_mask[16] = {
	0x1e00, 0x3f00, 0x3f00, 0x3f80, 0x3ff0, 0x3ffc, 0xfffe, 0xffff,
	0xffff, 0xffff, 0xffff, 0x7fff, 0x7ffe, 0x3ffe, 0x1ffc, 0x1ffc,
};
static const u16 ibeam_ink[16] = {
	0x0c60, 0x0280, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100,
	0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0280, 0x0c60,
};
/* (over the bar between two windows at the screen's sides: left and right,
 * as it's dragged) */
static const u16 lr_ink[16] = {
	0x0000, 0x0000, 0x0280, 0x0280, 0x0280, 0x1290, 0x3298, 0x7efc,
	0x7efc, 0x3298, 0x1290, 0x0280, 0x0280, 0x0280, 0x0000, 0x0000,
};
static const u16 lr_mask[16] = {
	0x0000, 0x07c0, 0x07c0, 0x07c0, 0x3ff8, 0x7ffc, 0xfffe, 0xfffe,
	0xfffe, 0xfffe, 0x7ffc, 0x3ff8, 0x07c0, 0x07c0, 0x07c0, 0x0000,
};
/* Classic Mac wristwatch (CURS 4): loaded from Mac ROM at startup when present */
static u16 watch_ink[16] = {
	0x0fc0, 0x0fc0, 0x0fc0, 0x0fc0, 0x1020, 0x2090, 0x2090, 0x2098,
	0x2718, 0x2010, 0x2010, 0x1020, 0x0fc0, 0x0fc0, 0x0fc0, 0x0fc0,
};
static u16 watch_mask[16] = {
	0x0fc0, 0x0fc0, 0x0fc0, 0x0fc0, 0x1fe0, 0x3ff0, 0x3ff0, 0x3ff8,
	0x3ff8, 0x3ff0, 0x3ff0, 0x1fe0, 0x0fc0, 0x0fc0, 0x0fc0, 0x0fc0,
};
static struct pshape {
	const u16 *ink, *mask;
	int hx, hy;
} pshapes[5] = {
	{ arrow_ink, arrow_mask, HOTX, HOTY },
	{ hand_ink, hand_mask, 4, 0 },
	{ ibeam_ink, ibeam_ink, 7, 8 },
	{ lr_ink, lr_mask, 7, 7 },
	{ watch_ink, watch_mask, 8, 8 },
};
static const struct pshape *pshape = &pshapes[0];
static long long launch_busy_until;	/* watch cursor while an app is launching */

#ifdef MACPLUS
static void rom_watch_load(void)
{
	const u8 *d = rom_curs(4);
	int r;

	if (!d)
		return;
	for (r = 0; r < 16; r++) {
		watch_ink[r] = (u16)rd16(d + 2 * r);
		watch_mask[r] = (u16)rd16(d + 32 + 2 * r);
	}
	pshapes[4].hy = (short)rd16(d + 64);
	pshapes[4].hx = (short)rd16(d + 66);
}
#endif

static int mx = SW / 2, my = SH / 2;

#ifdef MACPLUS
/*
 * The kernel draws it, at each vertical blank, unless we're drawing (busy):
 * we set busy before drawing, and take it off the screen first if we'll
 * draw where it is; clear busy when done, and it's back within 16 ms.
 */
static struct macplus_cursor *kc;
static int kc_held;			/* (we hold its busy count: once at most) */
/* (the kernel draws the pointer, over a game's window too: its moves not
 * sent to a game just for it to draw the pointer) */
static int kc_draws(void) { return kc != NULL; }

static void kc_open(void)
{
	struct macplus_cursor *c;
	int fd = open("/dev/kcursor", O_RDONLY);

	if (fd < 0)
		return;
	if (read(fd, &c, sizeof(c)) != sizeof(c)) {
		close(fd);
		return;
	}
	fcntl(fd, F_SETFD, FD_CLOEXEC);		/* kept open: closed, it goes */
	mpc_busy(c);
	c->on = 0;
	c->drawn = 0;
	c->x = mx;
	c->y = my;
	c->minx = 0;
	c->miny = 0;
	c->maxx = SW - 1;
	c->maxy = SH - 1;
	c->thresh = 5;			/* (Nano-X's acceleration) */
	c->scale = 3;
	c->speed = (short)mouse_speed_pct();
	c->pitch = STRIDE;
	c->rows = SH;
	c->screen = fb;
	c->h = 16;
	c->hotx = pshape->hx;
	c->hoty = pshape->hy;
	memcpy(c->mask, pshape->mask, sizeof(c->mask));
	memcpy(c->ink, pshape->ink, sizeof(c->ink));
	mpc_preshift(c);
	c->on = 1;
	kc = c;
	mpc_done(c);
}
#else
static int kc_draws(void) { return 0; }	/* (the Lisa: we draw it) */
#endif

static void mouse_speed_apply(void)
{
#ifdef MACPLUS
	if (kc)
		kc->speed = (short)mouse_speed_pct();
#endif
	mouse_remx = mouse_remy = 0;
}

/* one report's delta scaled by the mouse speed (keeps the fraction) */
static int mouse_step(int d, int *rem)
{
	int v = d * mouse_speed_pct() + *rem;
	int q = v / 100;

	*rem = v - q * 100;
	return q;
}

/* ours (no kernel cursor): drawn over the screen, what was under it kept */
static int ptr_on;
static u8 under[16][3];
static u8 under_m[16][3];		/* (its bits we drew: not those over a leased
					 * window, which its app draws) */
static int under_x, under_y;	/* (under_x: its byte's, by 8) */
static int under_px;			/* (its x, to the pixel, as drawn) */

static void scr_touch(struct rect r);	/* (a leased window's: taken back first) */
#ifndef MACPLUS
static int ptr_leased(void);		/* (the pointer over a leased window: not drawn) */
static u8 ptr_lease_bits(int y, int bx);	/* (a byte's pixels its app draws) */
static int lease_in(struct rect r);	/* (a leased window there at all) */
#endif

/* the pointer, if it's in r, taken off (the pointer's own moves: no lease
 * taken back for it) */
static void ptr_hide_r0(struct rect r)
{
	int row, b;

#ifdef MACPLUS
	if (kc) {
		if (!kc_held) {
			mpc_busy(kc);
			kc_held = 1;
		}
		if (kc->drawn && !r_empty(r_and(r, R(kc->dx, kc->dy, kc->dx + 24, kc->dy + 16))))
			mpc_erase(kc);
		return;
	}
#endif
	if (!ptr_on || r_empty(r_and(r, R(under_x, under_y, under_x + 24, under_y + 16))))
		return;
	for (row = 0; row < 16 && under_y + row < SH; row++)
		for (b = 0; b < 3 && (under_x >> 3) + b < STRIDE; b++)
			if (under_y + row >= 0 && (under_x >> 3) + b >= 0) {
				u8 *p = &fb[(under_y + row) * STRIDE + (under_x >> 3) + b], m = under_m[row][b];

				*p = (*p & ~m) | (under[row][b] & m);
			}
	ptr_on = 0;
}

/* about to draw in r: the pointer off it, and any window of an app's that
 * draws there itself taken back from it first */
static void ptr_hide_r(struct rect r)
{
	scr_touch(r);
	ptr_hide_r0(r);
}

static void ptr_hide(void)
{
	ptr_hide_r(R(0, 0, SW, SH));
}

static void ptr_show(void)
{
	int row, b, x = mx - pshape->hx, y = my - pshape->hy;

	if (saver_on)
		return;
#ifdef MACPLUS
	if (kc) {
		if (kc_held) {
			kc_held = 0;
			mpc_done(kc);	/* (the kernel puts it back) */
		}
		return;
	}
#endif
#ifndef MACPLUS
	if (ptr_leased()) {		/* (over a window that draws itself: hidden) */
		ptr_hide_r0(R(0, 0, SW, SH));
		return;
	}
#endif
	/*
	 * Where it is already (to the pixel: kept by the byte, a move of less
	 * than 8 across wasn't seen, and it went in jumps of 8), nothing to do.
	 * Else moved in one pass down the screen, as the Plus's kernel does:
	 * on each row the old one's pixels put back, then the new one's drawn
	 * -- taken off whole and drawn again, it was off the screen between,
	 * and the screen showed it flicker and lag.
	 */
	if (ptr_on && under_px == x && under_y == y)
		return;
	{
		int old = ptr_on, ox = under_x, oy = under_y;
		int top = old && oy < y ? oy : y, bot = (old && oy > y ? oy : y) + 16;
		u8 nu[16][3], nm[16][3];
#ifndef MACPLUS
		/* (a leased window by it at all: else no window looked for at
		 * each of its 48 bytes -- most of what drawing it cost) */
		int near = lease_in(R(x - 8, top, x + 32, bot));
#endif

		memset(nm, 0, sizeof(nm));
		for (row = top; row < bot; row++) {
			int r;

			if (row < 0 || row >= SH)
				continue;
			r = row - oy;
			if (old && r >= 0 && r < 16)
				for (b = 0; b < 3; b++) {
					int bx = (ox >> 3) + b;

					if (bx >= 0 && bx < STRIDE && under_m[r][b]) {
						u8 *p = fb + row * STRIDE + bx;

						*p = (*p & ~under_m[r][b]) | (under[r][b] & under_m[r][b]);
					}
				}
			r = row - y;
			if (r >= 0 && r < 16) {
				unsigned int m = (unsigned int)pshape->mask[r] << 8 >> (x & 7);
				unsigned int v = (unsigned int)pshape->ink[r] << 8 >> (x & 7);

				for (b = 0; b < 3; b++) {
					int bx = (x >> 3) + b;
					u8 *p, bm = m >> (16 - 8 * b), bv = v >> (16 - 8 * b);

					if (bx < 0 || bx >= STRIDE)
						continue;
#ifndef MACPLUS
					if (near)
						bm &= ~ptr_lease_bits(row, bx);	/* (over a leased window: its app's) */
#endif
					p = fb + row * STRIDE + bx;
					nu[r][b] = *p;
					nm[r][b] = bm;
					*p = (*p & ~bm) | (bv & bm);
				}
			}
		}
		memcpy(under, nu, sizeof(under));
		memcpy(under_m, nm, sizeof(under_m));
	}
	under_x = x & ~7;
	under_px = x;
	under_y = y;
	ptr_on = 1;
}

/* the pointer's moved to x, y (by a script, or our own reckoning) */
/* the pointer's shape now (pshapes: 0 the arrow, 1 the hand, 2 the I-beam,
 * 3 left and right) */
static void ptr_shape(int k)
{
	if (pshape == &pshapes[k])
		return;
	ptr_hide_r0(R(0, 0, SW, SH));	/* (off, in its old shape) */
	pshape = &pshapes[k];
#ifdef MACPLUS
	if (kc) {
		kc->hotx = pshape->hx;
		kc->hoty = pshape->hy;
		memcpy(kc->mask, pshape->mask, sizeof(kc->mask));
		memcpy(kc->ink, pshape->ink, sizeof(kc->ink));
		mpc_preshift(kc);
	}
#endif
	ptr_show();
}

static void ptr_set(int x, int y)
{
	mx = min(SW - 1, max(0, x));
	my = min(SH - 1, max(0, y));
#ifdef MACPLUS
	if (kc) {
		kc->x = mx;
		kc->y = my;
	}
#endif
}

/* ---- icons: 32x32, a bitmap and its mask (nxfiles' shapes) ---- */

enum { I_FOLDER, I_DOC, I_TEXT, I_APP, I_FLOPPY, I_BADDISK, I_HD, I_RAM, I_TRASH, I_TRASHFULL,
       I_COUNT };

typedef struct {
	u16 bits[64];
	u16 mask[64];
} Icon;

static Icon *icons;		/* [I_COUNT], allocated */

static void ipx(u16 *b, int x, int y)
{
	if (x >= 0 && x < 32 && y >= 0 && y < 32)
		b[y * 2 + (x >> 4)] |= 0x8000 >> (x & 15);
}

static void ihline(u16 *b, int x1, int x2, int y)
{
	for (; x1 <= x2; x1++)
		ipx(b, x1, y);
}

static void ivline(u16 *b, int x, int y1, int y2)
{
	for (; y1 <= y2; y1++)
		ipx(b, x, y1);
}

static void ibox(u16 *b, int x1, int y1, int x2, int y2)
{
	ihline(b, x1, x2, y1);
	ihline(b, x1, x2, y2);
	ivline(b, x1, y1, y2);
	ivline(b, x2, y1, y2);
}

static void ifill(u16 *b, int x1, int y1, int x2, int y2)
{
	for (; y1 <= y2; y1++)
		ihline(b, x1, x2, y1);
}

static void page(Icon *ic)
{
	int i;

	ibox(ic->bits, 6, 1, 25, 30);
	for (i = 0; i < 6; i++) {
		ic->bits[(1 + i) * 2 + 1] &= ~(0xffff >> (4 + i));
		ipx(ic->bits, 20 + i, 1 + i);
	}
	ivline(ic->bits, 19, 1, 7);
	ihline(ic->bits, 19, 25, 7);
	ivline(ic->bits, 25, 7, 30);
	ifill(ic->mask, 6, 1, 25, 30);
	for (i = 0; i < 6; i++)
		ic->mask[(1 + i) * 2 + 1] &= ~(0xffff >> (5 + i));
}

static void make_icons(void)
{
	Icon *ic;
	int i, x, y;

	ic = &icons[I_FOLDER];
	ibox(ic->bits, 0, 9, 31, 27);
	ihline(ic->bits, 4, 11, 6);
	ihline(ic->bits, 2, 3, 7);
	ihline(ic->bits, 12, 13, 7);
	ihline(ic->bits, 1, 2, 8);
	ihline(ic->bits, 13, 14, 8);
	ifill(ic->mask, 0, 9, 31, 27);
	ifill(ic->mask, 4, 6, 11, 6);
	ifill(ic->mask, 2, 7, 13, 7);
	ifill(ic->mask, 1, 8, 14, 8);

	page(&icons[I_DOC]);
	page(&icons[I_TEXT]);
	for (i = 11; i <= 26; i += 3)
		ihline(icons[I_TEXT].bits, 9, i == 26 ? 16 : 22, i);

	ic = &icons[I_APP];
	ibox(ic->bits, 2, 4, 29, 27);
	ifill(ic->bits, 2, 4, 29, 9);
	ihline(ic->bits, 6, 18, 14);
	ihline(ic->bits, 6, 24, 17);
	ihline(ic->bits, 6, 14, 20);
	ifill(ic->bits, 6, 23, 8, 24);
	ifill(ic->mask, 2, 4, 29, 27);

	ic = &icons[I_FLOPPY];
	ibox(ic->bits, 2, 2, 29, 29);
	ibox(ic->bits, 9, 2, 23, 12);
	ifill(ic->bits, 18, 4, 20, 10);
	ibox(ic->bits, 6, 16, 25, 29);
	ihline(ic->bits, 9, 22, 20);
	ihline(ic->bits, 9, 19, 23);
	ifill(ic->mask, 2, 2, 29, 29);

	icons[I_BADDISK] = icons[I_FLOPPY];
	ic = &icons[I_BADDISK];
	for (y = 17; y <= 28; y++)
		for (x = 7; x <= 24; x++)
			ic->bits[y * 2 + (x >> 4)] &= ~(0x8000 >> (x & 15));
	ihline(ic->bits, 14, 17, 18);
	ipx(ic->bits, 13, 19); ipx(ic->bits, 18, 19);
	ipx(ic->bits, 18, 20); ipx(ic->bits, 17, 21);
	ipx(ic->bits, 16, 22); ivline(ic->bits, 15, 23, 24);
	ipx(ic->bits, 15, 27);

	ic = &icons[I_HD];
	ibox(ic->bits, 1, 10, 30, 23);
	ihline(ic->bits, 4, 20, 14);
	ifill(ic->bits, 24, 18, 26, 19);
	ihline(ic->bits, 2, 29, 24);
	ifill(ic->mask, 1, 10, 30, 24);

	ic = &icons[I_RAM];
	ifill(ic->bits, 7, 7, 24, 24);
	for (i = 9; i <= 23; i += 3) {
		ihline(ic->bits, 2, 6, i);
		ihline(ic->bits, 25, 29, i);
	}
	ifill(ic->mask, 7, 7, 24, 24);
	for (i = 9; i <= 23; i += 3) {
		ihline(ic->mask, 2, 6, i);
		ihline(ic->mask, 25, 29, i);
	}
	for (y = 10; y <= 21; y++)		/* its label: white, a square */
		for (x = 10; x <= 21; x++)
			ic->bits[y * 2 + (x >> 4)] &= ~(0x8000 >> (x & 15));
	ibox(ic->bits, 12, 12, 19, 19);

	/* the Trash: a can with a lid and a handle, four grooves; full, the
	 * same lid lifted off and tipped, what's in it showing between (the
	 * one becomes the other, the lid no smaller) (desktop/trash.py draws them) */
	{
		static const unsigned int eb[32] = {
			0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x0003c000, 0x00042000,
			0x0ffffff0, 0x08000010, 0x0ffffff0, 0x03ffffc0, 0x02000040, 0x02000040,
			0x02222240, 0x02444440, 0x02444440, 0x02444440, 0x02444440, 0x02444440,
			0x02444440, 0x02444440, 0x02444440, 0x02444440, 0x02444440, 0x02444440,
			0x02444440, 0x02444440, 0x02444440, 0x02222240, 0x02000040, 0x02000040,
			0x01ffff80, 0x00000000 };
		static const unsigned int em[32] = {
			0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x0003c000, 0x0007e000,
			0x0ffffff0, 0x0ffffff0, 0x0ffffff0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0,
			0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0,
			0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0,
			0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0,
			0x01ffff80, 0x00000000 };
#ifdef FINDER
		static const unsigned int fb[32] = {
			0x00000000, 0x0003c000, 0x0fc42000, 0x083ffff0, 0x0fc00010, 0x003ffff0,
			0x00c14180, 0x0122a240, 0x02141420, 0x03ffffc0, 0x02000040, 0x02000040,
			0x02222240, 0x02444440, 0x02444440, 0x02444440, 0x02444440, 0x02444440,
			0x02444440, 0x02444440, 0x02444440, 0x02444440, 0x02444440, 0x02444440,
			0x02444440, 0x02444440, 0x02444440, 0x02222240, 0x02000040, 0x02000040,
			0x01ffff80, 0x00000000 };
		static const unsigned int fm[32] = {
			0x00000000, 0x0003c000, 0x0fc7e000, 0x0ffffff0, 0x0ffffff0, 0x003ffff0,
			0x00ffff80, 0x01ffffc0, 0x03ffffe0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0,
			0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0,
			0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0,
			0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0, 0x03ffffc0,
			0x01ffff80, 0x00000000 };
#endif
#ifdef FINDER
		static const unsigned int *const tt[2][2] = { { eb, em }, { fb, fm } };
#else
		static const unsigned int *const tt[1][2] = { { eb, em } };	/* (no full one) */
#endif
		int k;

		for (k = 0; k < (int)(sizeof(tt) / sizeof(tt[0])); k++) {
			ic = &icons[k ? I_TRASHFULL : I_TRASH];
			for (y = 0; y < 32; y++) {
				ic->bits[y * 2] = tt[k][0][y] >> 16;
				ic->bits[y * 2 + 1] = tt[k][0][y];
				ic->mask[y * 2] = tt[k][1][y] >> 16;
				ic->mask[y * 2 + 1] = tt[k][1][y];
			}
		}
	}
}

/* an icon (from I_COUNT on, an app's own: wm_icons[icon - I_COUNT]): on
 * white, its mask needn't be drawn unless it's selected */
static void draw_icon(int x, int y, int icon, int sel, int on_white)
{
	const u16 *bits = icon < I_COUNT ? icons[icon].bits : wm_icons[icon - I_COUNT];
	const u16 *mask = icon < I_COUNT ? icons[icon].mask : wm_masks[icon - I_COUNT];

	if (sel || !on_white)
		blit(x, y, 32, 32, mask, sel ? P_SET : P_CLR);
	blit(x, y, 32, 32, bits, sel ? P_CLR : P_SET);
}

/* an icon grayed (a disk not ready yet): its outline kept (dotted, it was
 * lost in the desktop's gray), the lines within every other dot */
static void draw_icon_dim(int x, int y, int icon)
{
	const u16 *bits = icon < I_COUNT ? icons[icon].bits : wm_icons[icon - I_COUNT];
	const u16 *mask = icon < I_COUNT ? icons[icon].mask : wm_masks[icon - I_COUNT];
	u16 g[64];
	int r;

	for (r = 0; r < 32; r++) {
		unsigned long m = (unsigned long)mask[r * 2] << 16 | mask[r * 2 + 1];
		unsigned long up = r ? (unsigned long)mask[r * 2 - 2] << 16 | mask[r * 2 - 1] : 0;
		unsigned long dn = r < 31 ? (unsigned long)mask[r * 2 + 2] << 16 | mask[r * 2 + 3] : 0;
		unsigned long b = (unsigned long)bits[r * 2] << 16 | bits[r * 2 + 1];
		unsigned long in = m & up & dn & m << 1 & m >> 1;	/* (the mask's edge not in it) */
		unsigned long v = (b & ~in) | (b & in & (r & 1 ? 0x55555555UL : 0xAAAAAAAAUL));

		g[r * 2] = v >> 16;
		g[r * 2 + 1] = v;
	}
	blit(x, y, 32, 32, mask, P_CLR);
	blit(x, y, 32, 32, g, P_SET);
}

/* a label centered at cx, its top at y: a white box (black, selected) */
static void draw_label(int cx, int y, const char *s, int sel)
{
	int w = str_w(s);

	fill(cx - w / 2 - 2, y, cx - w / 2 + w + 2, y + font_h + 1, sel ? BLACK : WHITE);
	text(cx - w / 2, y, s, sel ? WHITE : BLACK);
}

/* two names the same but for case, spaces and hyphens ("Chuck-a Puck",
 * the icons' "chuck-a-puck": its icon was never found) */
static int name_is(const char *a, const char *b)
{
	for (;; a++, b++) {
		while (*a == ' ' || *a == '-')
			a++;
		while (*b == ' ' || *b == '-')
			b++;
		if ((*a | 0x20) != (*b | 0x20) || !*a || !*b)
			return !*a && !*b;
	}
}

/* the app's icon for a name ("Terminal", "nugmon"), or -1 */
static int app_icon(const char *name)
{
	unsigned i;

	if (name_is(name, "File Browser"))
		return I_COUNT + WMI_FOLDER;
	for (i = 0; i < sizeof(wm_icon_names) / sizeof(wm_icon_names[0]); i++)
		if (name_is(name, wm_icon_names[i].name))
			return I_COUNT + wm_icon_names[i].icon;
	return -1;
}

/* ---- windows ---- */

/* a double click's time: the Lisa, slower, may come to the second late */
#ifdef MACPLUS
#define DBL_MS	500
#else
#define DBL_MS	800
#endif

#define MBH		20	/* the menu bar */
#define CYCAPTION	19
#define CYTEXTBASE	13
#define TOP		(1 + CYCAPTION + 1)	/* the frame above the content */
#define CYGROW		11	/* the grow strip */
#define CXGROW		16
#define MAXWIN		10

enum { WF_GROW = 1, WF_NOMOVE = 2, WF_MODAL = 4, WF_LIVE = 8, WF_PLAIN = 16, WF_KEYS = 32,
       WF_LIVEALL = 64, WF_OWNGROW = 128, WF_ASKCLOSE = 256, WF_MAX_NOTITLE = 512,
       WF_DITHER = 1024 };
/* ASKCLOSE: an app's window that its close box (or Option-W) only asks to
 * close (NE_CLOSED, 1): the app closes it, or not (NugEdit's "Save changes?") */
/* LIVEALL: its live tile's all its own (no label); OWNGROW: it can be
 * resized, but draws its size box itself, in its content's bottom right
 * corner (an app's: NUG_OWN_GROW), so there's no grow strip */

struct win;
struct win_ops {
	void (*draw)(struct win *w, struct rect r);	/* content, within r */
	void (*key)(struct win *w, const char *s, int n);
	void (*close)(struct win *w);
	void (*click)(struct win *w, int x, int y, int dbl);	/* in the content */
	void (*tick)(struct win *w);		/* now and then (timers, the pointer) */
	void (*resized)(struct win *w);
	void (*up)(struct win *w, int x, int y);	/* the button let go */
	void (*tile)(struct win *w, int x, int y);	/* a live tile's inside */
	const struct wmenus *menus;		/* menus of its own (NugEdit's strip) */
	const char *app;			/* a built-in app's: its name (the menu bar's) */
	const char *const *mnames;		/* (and the titles of its menus there) */
	void (*moved)(struct win *w);		/* window moved to a new (x, y) */
	void (*right)(struct win *w, int x, int y);	/* right-click in the content */
};

/* a window's menus: its titles (where they are on the screen), each built
 * (add_mitem) when it opens, and what's done with the item chosen */
struct wmenus {
	int (*title_at)(struct win *w, int x, int y);	/* -1: none there */
	void (*build)(struct win *w, int t, int *x, int *y);	/* where it opens */
	void (*title)(struct win *w, int t, int inv);	/* drawn, inverted or not */
	void (*choose)(struct win *w, int t, int item);
};

struct win {
	int x, y, w, h;			/* the content */
	int minw, minh;
	char title[40];
	const struct win_ops *ops;
	void *data;
	int flags;
	int icon;			/* its tile's (I_ or an app's) */
	int tile;			/* minimized to the dock (1), else 0 */
	int shaded;			/* WindowShade: title bar only */
	unsigned seq;			/* (opened: for a stable order in the dock) */
	int zoomed, zx, zy, zw, zh;	/* maximized: where it was before */
	int side;			/* (let go at the screen's side: 1 its left half,
					 * 2 its right -- tile_half's; 0 not) */
};

static struct win *wins[MAXWIN];	/* from the back; the last is in front */
static int nwins;

static struct rect w_content(struct win *w) { return R(w->x, w->y, w->x + w->w, w->y + w->h); }

static int grow_h(struct win *w) { return (w->flags & WF_GROW) ? CYGROW + 1 : 0; }

/* maximized without a titlebar/frame (opt-in per window via NUG_MAX_NO_TITLE) */
static int w_notitle(struct win *w)
{
	return (w->flags & WF_MAX_NOTITLE) && w->zoomed && !w->side;
}

static int can_minimize(struct win *w)
{
	return !(w->flags & (WF_PLAIN | WF_NOMOVE | WF_MODAL));
}

static int can_shade(struct win *w)
{
	return can_minimize(w) && !w_notitle(w);
}

/* all of it: the border, the caption, the grow strip (ignoring WindowShade) */
static struct rect w_outer_full(struct win *w)
{
	if (w->flags & WF_PLAIN)		/* (no frame: the Wait box) */
		return R(w->x, w->y, w->x + w->w, w->y + w->h);
	if (w_notitle(w))
		return R(w->x, w->y, w->x + w->w, w->y + w->h);
	return R(w->x - 1, w->y - TOP, w->x + w->w + 1, w->y + w->h + grow_h(w) + 1);
}

/* what shows on screen: shaded, just the title bar at the top */
static struct rect w_outer(struct win *w)
{
	if (w->shaded && !(w->flags & WF_PLAIN) && !w_notitle(w))
		return R(w->x - 1, w->y - TOP, w->x + w->w + 1, w->y);
	return w_outer_full(w);
}

static struct win *front(void)
{
	int i;

	for (i = nwins - 1; i >= 0; i--)
		if (!wins[i]->tile && !wins[i]->shaded)
			return wins[i];
	return NULL;
}

static struct win *modal(void)
{
	struct win *f = front();

	return f && (f->flags & WF_MODAL) ? f : NULL;
}

/* the bars beside a front window's title, as on the Lisa */
#define LISA_BARS_W	24

static void lisa_bars(int edge, int dir, int y)
{
	static const u8 width[] = { 4, 3, 2, 1, 1, 1 };
	int i, d = 1;

	for (i = 0; i < (int)sizeof(width); i++) {
		int x = dir > 0 ? edge + d : edge - d - width[i] + 1;

		fill(x, y, x + width[i], y + CYCAPTION, BLACK);
		d += width[i] + 1;
	}
}

/* the frame: as nanowm's (nxpaintnc.c, SCHEME_MAC) */
static void draw_frame(struct win *w)
{
	struct rect o = w_outer(w);
	int x = w->x, y = o.y0 + 1, cw = w->w, active = w == front();
	int minb = can_minimize(w);
	int left = x + 13 + 8 + (minb ? 16 : 0), right = x + cw - 4;
	int tw = 0, tx = 0, box = 0, bars = 0, solid = 0, has = w->title[0] != 0;
	int n = 11, bx = o.x0 + 8, by = y + (CYCAPTION - n) / 2;
	int mbx = bx + n + 5;

	rect(o.x0, o.y0, o.x1 - o.x0, o.y1 - o.y0, BLACK);
	if (has) {
		tw = str_w(w->title);
		box = tw + 12;
		bars = LISA_BARS_W;
		if (right - left < box + 2 * bars)
			bars = 0, solid = active;
		tx = x + (cw - box) / 2;
		if (tx - bars < left)
			tx = left + bars;
		if (tx + box + bars > right)
			tx = max(left + bars, right - bars - box);
	}
	if (active && has && !solid) {
		fill(x, y, x + cw, y + CYCAPTION, WHITE);
		fill(tx, y, tx + box, y + CYCAPTION, BLACK);
		if (bars) {
			lisa_bars(tx - 1, -1, y);
			lisa_bars(tx + box, 1, y);
		}
	} else
		fill(x, y, x + cw, y + CYCAPTION, solid ? BLACK : WHITE);
	/* the close box: a plain square; on black, an opening */
	if (solid)
		fill(bx + 1, by + 1, bx + n - 1, by + n - 1, WHITE);
	else
		rect(bx, by, n, n, BLACK);
	/* the minimize box: a second square beside the close box, with a line */
	if (minb) {
		if (solid)
			fill(mbx + 1, by + 1, mbx + n - 1, by + n - 1, WHITE);
		else
			rect(mbx, by, n, n, BLACK);
		fill(mbx + 3, by + n / 2, mbx + n - 3, by + n / 2 + 1, BLACK);
	}
	if (has)
		text(tx + 6, y + CYTEXTBASE - font_asc, w->title, active ? WHITE : BLACK);
	fill(x, y + CYCAPTION, x + cw, y + CYCAPTION + 1, BLACK);
	if ((w->flags & WF_GROW) && !w->shaded) {
		/* the grow strip: a line, white, the grow box at the right */
		int sy = w->y + w->h + 1, gx = x + cw - CXGROW;

		fill(x, sy - 1, x + cw, sy, BLACK);
		fill(x, sy, x + cw, sy + CYGROW, WHITE);
		fill(gx, sy, gx + 1, sy + CYGROW, BLACK);
		rect(gx + 6, sy + 3, 7, 6, BLACK);
		rect(gx + 4, sy + 1, 5, 5, BLACK);
	}
}

/* ---- the dock: pinned shortcuts and running apps, bottom centre ---- */

#define DOCK_H		40
#define DOCK_CELL	36
#define DOCK_GAP	2
#define DOCK_PAD	4

struct dockent {
	char name[24];
	short icon;
	unsigned char pinned, running, minimized, shaded, focused, avail;
	unsigned seq;
};
static int dock_n;
static int dock_dirty = 1;
static int dock_shown;			/* showing (or forced by !dock_autohide) */
static int dock_hot = -1, dock_held = -1;
static long long dock_hide_at, dock_peek_at;
static struct rect dock_prev_rect;

static void repaint(struct rect r);
static void win_raise(struct win *w);
static void restore_tile(struct win *w);
static void win_present(struct win *w);
static void window_shade_toggle(struct win *w);
static void dock_launch(const char *name);
static int dock_avail(const char *name);
static void dock_peek_now(void);
static void dock_show(void);
static void dock_hide(void);
static void dock_edge_push(void);
static void win_app_key(struct win *w, char *out, int n);
#ifdef FINDER
static int desk_focused(void);
#endif
static const struct win_ops term_ops;
static const struct win_ops aw_ops;

static int dock_fit(void)
{
	int n = (SW - 2 * DOCK_PAD + DOCK_GAP) / (DOCK_CELL + DOCK_GAP);

	return n < 1 ? 1 : n;
}

static int dock_visible(void)
{
	return (dock_shown || !dock_autohide || dock_edit);
}

static struct rect dock_rect(void)
{
	int n = dock_edit ? DOCK_MAXPINS : (dock_n < dock_fit() ? dock_n : dock_fit());
	int w = n > 0 ? 2 * DOCK_PAD + n * DOCK_CELL + (n - 1) * DOCK_GAP : 0;
	int x = (SW - w) / 2;

	return R(x, SH - DOCK_H, x + w, SH);
}

static int dock_btn_w(const char *s) { return str_w(s) + 10; }


/* the strip above the dock: the highlighted app's name, in the centre */
static struct rect dock_label_rect(void)
{
	struct rect d = dock_rect();
	int i, n = dock_n < dock_fit() ? dock_n : dock_fit();
	int w = d.x1 - d.x0, cx = (d.x0 + d.x1) / 2, h = font_h + 6, x;
	int btns = dock_edit ? dock_btn_w("Cancel") + 4 + dock_btn_w("Save")
			     : dock_btn_w("Edit") + 10;

	for (i = 0; i < n; i++) {
		int tw = str_w(dock_ents[i].name) + 12 + btns;

		if (tw > w)
			w = tw;
	}
	if (dock_edit && w < 2 * DOCK_PAD + DOCK_MAXPINS * DOCK_CELL +
	    (DOCK_MAXPINS - 1) * DOCK_GAP)
		w = 2 * DOCK_PAD + DOCK_MAXPINS * DOCK_CELL + (DOCK_MAXPINS - 1) * DOCK_GAP;
	if (!dock_edit && w < dock_btn_w("Edit") + 8)
		w = dock_btn_w("Edit") + 8;
	if (w > SW - 4)
		w = SW - 4;
	if (w < 1)
		w = 1;
	x = cx - w / 2;
	if (x < 0)
		x = 0;
	if (x + w > SW)
		x = SW - w;
	{
		int by = r_empty(d) ? SH : SH - DOCK_H;

		return R(x, by - h, x + w, by);
	}
}

static struct rect dock_edit_btn_rect(void)
{
	struct rect l = dock_label_rect();
	const char *s = dock_edit ? "Save" : "Edit";
	int w = dock_btn_w(s);

	return R(l.x1 - 3 - w, l.y0 + 2, l.x1 - 3, l.y1 - 2);
}

static struct rect dock_cancel_btn_rect(void)
{
	struct rect l = dock_label_rect(), e = dock_edit_btn_rect();
	int w = dock_btn_w("Cancel");

	return R(e.x0 - 4 - w, l.y0 + 2, e.x0 - 4, l.y1 - 2);
}

static struct rect dock_ctrl_rect(void)
{
	struct rect l = dock_label_rect();
	int h = font_h + 6;

	if (!dock_edit || dock_sel < 0 || dock_add_at >= 0)
		return R(0, 0, 0, 0);
	return R(l.x0, l.y0 - h, l.x1, l.y0);
}

static const char *dock_ctrl_label(int i)
{
	return i == 0 ? "Move Left" : i == 1 ? "Move Right" : "Remove";
}

static int dock_ctrl_btn_rect(int which, struct rect *out)
{
	struct rect c = dock_ctrl_rect();
	int w[3], i, total = 0, x;

	if (r_empty(c))
		return 0;
	for (i = 0; i < 3; i++) {
		w[i] = str_w(dock_ctrl_label(i)) + 10;
		total += w[i] + (i ? 8 : 0);
	}
	x = c.x0 + (c.x1 - c.x0 - total) / 2;
	if (x < c.x0 + 3)
		x = c.x0 + 3;
	for (i = 0; i < 3; i++) {
		if (i == which) {
			*out = R(x, c.y0 + 2, x + w[i], c.y1 - 2);
			return 1;
		}
		x += w[i] + 8;
	}
	return 0;
}

#define DOCK_PICK_ROWS	8
static int dock_pick_rows(void)
{
	int r = dock_pick_n > 0 ? dock_pick_n : 1;

	return r > DOCK_PICK_ROWS ? DOCK_PICK_ROWS : r;
}

static struct rect dock_add_rect(void)
{
	struct rect l = dock_label_rect();
	int rows = dock_pick_rows(), rh = font_h + 2;
	int h = font_h + 4 + rows * rh + 4, y0, y1;

	if (!dock_edit || dock_add_at < 0)
		return R(0, 0, 0, 0);
	y1 = l.y0;
	y0 = y1 - h;
	if (y0 < MBH)
		y0 = MBH;
	return R(l.x0, y0, l.x1, y1);
}

static struct rect dock_add_row_rect(int i)
{
	struct rect a = dock_add_rect();
	int rh = font_h + 2, x0 = a.x0 + 4, x1 = a.x1 - 4;
	int y;

	if (dock_pick_n > dock_pick_rows())
		x1 = a.x1 - 16;
	y = a.y0 + font_h + 4 + 2 + i * rh;
	return R(x0, y, x1, y + rh);
}

static struct rect dock_add_scroll_rect(int down)
{
	struct rect a = dock_add_rect();
	int rows = dock_pick_rows(), rh = font_h + 2;
	int sx = a.x1 - 15, y0 = a.y0 + font_h + 4 + 2;
	int h = rows * rh;

	if (dock_pick_n <= rows)
		return R(0, 0, 0, 0);
	return down ? R(sx, y0 + h / 2, a.x1 - 3, y0 + h)
		    : R(sx, y0, a.x1 - 3, y0 + h / 2);
}

static struct rect dock_full_rect(void)
{
	struct rect d = dock_rect(), l = dock_label_rect();

	if (r_empty(d))
		return l;
	return R(min(d.x0, l.x0), l.y0, max(d.x1, l.x1), d.y1);
}

static struct rect dock_ui_rect(void)
{
	struct rect u = dock_full_rect();

	u = r_union(u, dock_ctrl_rect());
	u = r_union(u, dock_add_rect());
	return u;
}

static struct rect dock_cell(int i)
{
	struct rect d = dock_rect();

	return R(d.x0 + DOCK_PAD + i * (DOCK_CELL + DOCK_GAP), d.y0 + 2,
		 d.x0 + DOCK_PAD + i * (DOCK_CELL + DOCK_GAP) + DOCK_CELL, d.y1 - 2);
}

static int dock_find(const char *name)
{
	int i;

	for (i = 0; i < dock_n; i++)
		if (!strcasecmp(dock_ents[i].name, name))
			return i;
	return -1;
}

static void dock_add(const char *name, int pinned)
{
	int i = dock_find(name);

	if (i >= 0) {
		dock_ents[i].pinned |= pinned;
		return;
	}
	if (dock_n >= DOCK_MAXENT)
		return;
	i = dock_n++;
	memset(&dock_ents[i], 0, sizeof(dock_ents[i]));
	strncpy(dock_ents[i].name, name, sizeof(dock_ents[i].name) - 1);
	dock_ents[i].icon = app_icon(name);
	if (dock_ents[i].icon < 0)
		dock_ents[i].icon = I_COUNT + WMI_GENERIC;
	dock_ents[i].pinned = pinned;
}

static void dock_sync(void)
{
	int i, j;

	if (!dock_dirty)
		return;
	dock_dirty = 0;
	dock_n = 0;
	for (i = 0; i < (dock_edit ? ndock_edit : ndock_pins); i++)
		dock_add(dock_edit ? dock_edit_pins[i] : dock_pins[i], 1);
	for (i = 0; i < nwins; i++) {
		struct win *w = wins[i];
		char nm[24];
		int k;

		if (w->ops != &term_ops && w->ops != &aw_ops && !w->ops->app)
			continue;
		win_app_key(w, nm, sizeof(nm));
		if (!nm[0])
			continue;
		k = dock_find(nm);
		if (k < 0) {
			if (dock_edit)
				continue;
			dock_add(nm, 0);
			k = dock_find(nm);
		}
		if (k < 0)
			continue;
		if (!dock_ents[k].seq || w->seq < dock_ents[k].seq)
			dock_ents[k].seq = w->seq;
		dock_ents[k].running = 1;
		if (w->tile)
			dock_ents[k].minimized = 1;
		if (w->shaded)
			dock_ents[k].shaded = 1;
	}
	/* (open apps not pinned: in the order they opened, not z-order) */
	for (i = 0; i < dock_n; i++)
		if (!dock_ents[i].pinned)
			break;
	for (j = i + 1; j < dock_n; j++) {
		struct dockent e = dock_ents[j];
		int k = j;

		while (k > i && dock_ents[k - 1].seq > e.seq) {
			dock_ents[k] = dock_ents[k - 1];
			k--;
		}
		dock_ents[k] = e;
	}
	for (j = 0; j < dock_n; j++)
		dock_ents[j].avail = (unsigned char)dock_avail(dock_ents[j].name);
	/* the focused app is the front window's */
	{
		struct win *f = front();

#ifdef FINDER
		if (f && desk_focused())
			f = NULL;
#endif
		if (f) {
			char nm[24];

			win_app_key(f, nm, sizeof(nm));
			for (j = 0; j < dock_n; j++)
				if (!strcasecmp(dock_ents[j].name, nm))
					dock_ents[j].focused = 1;
		}
	}
}

static void dock_changed(void)
{
	struct rect old = dock_prev_rect;

	dock_dirty = 1;
	dock_sync();
	if (dock_visible()) {
		struct rect now = dock_ui_rect();

		if (!r_eq(old, now))
			repaint(old);
		repaint(now);
		dock_prev_rect = now;
	} else
		dock_prev_rect = R(0, 0, 0, 0);
}

static int dock_occludes(struct rect r)
{
	if (dock_edit)
		return 1;
	return dock_visible() && !r_empty(r_and(r, dock_ui_rect()));
}

static void dock_button(struct rect b, const char *s)
{
	fill(b.x0, b.y0, b.x1, b.y1, WHITE);
	rect(b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0, BLACK);
	text(b.x0 + (b.x1 - b.x0 - str_w(s)) / 2,
	     b.y0 + (b.y1 - b.y0 - font_h) / 2, s, BLACK);
}

static void dock_draw(void)
{
	struct rect d, l, old = clip;
	int i, n = dock_edit ? DOCK_MAXPINS : (dock_n < dock_fit() ? dock_n : dock_fit());
	int hi, rows, top;

	if (!dock_visible() && !dock_edit)
		return;
	d = dock_rect();
	l = dock_label_rect();
	old = clip;
	clip = r_and(clip, dock_ui_rect());
	if (r_empty(clip)) {
		clip = old;
		return;
	}
	fill(l.x0, l.y0, l.x1, l.y1, WHITE);
	rect(l.x0, l.y0, l.x1 - l.x0, l.y1 - l.y0, BLACK);
	{
		struct rect eb = dock_edit_btn_rect(), cb = dock_cancel_btn_rect();
		int tx1 = dock_edit ? cb.x0 - 4 : eb.x0 - 4;

		hi = dock_edit ? dock_sel : (dock_held >= 0 ? dock_held : dock_hot);
		if (hi >= 0 && hi < dock_n) {
			char lab[24];
			int m = strlen(dock_ents[hi].name);
			int lw = tx1 - (l.x0 + 4);

			if (lw < 8)
				lw = 8;
			while (m > 1 && text_w(dock_ents[hi].name, m) > lw)
				m--;
			memcpy(lab, dock_ents[hi].name, m);
			lab[m] = 0;
			text(l.x0 + 4 + (lw - str_w(lab)) / 2, l.y0 + 3, lab, BLACK);
		}
		if (dock_edit)
			dock_button(cb, "Cancel");
		dock_button(eb, dock_edit ? "Save" : "Edit");
	}
	if (dock_edit && dock_sel >= 0) {
		struct rect c = dock_ctrl_rect();

		if (!r_empty(c)) {
			struct rect b;

			fill(c.x0, c.y0, c.x1, c.y1, WHITE);
			rect(c.x0, c.y0, c.x1 - c.x0, c.y1 - c.y0, BLACK);
			for (i = 0; i < 3; i++)
				if (dock_ctrl_btn_rect(i, &b))
					dock_button(b, dock_ctrl_label(i));
		}
	}
	if (n > 0) {
		fill(d.x0, d.y0, d.x1, d.y1, WHITE);
		rect(d.x0, d.y0, d.x1 - d.x0, d.y1 - d.y0, BLACK);
		fill(d.x0 + 1, d.y0 + 1, d.x1 - 1, d.y0 + 2, WHITE);
	}
	for (i = 0; i < n; i++) {
		struct rect c = dock_cell(i);
		int filled = dock_edit ? i < ndock_edit : i < dock_n;

		if (!filled) {
			int cx = (c.x0 + c.x1) / 2, cy = (c.y0 + c.y1) / 2;

			fill(cx - 5, cy - 1, cx + 6, cy + 1, BLACK);
			fill(cx - 1, cy - 5, cx + 2, cy + 6, BLACK);
			continue;
		}
		{
			struct dockent *e = &dock_ents[i];
			int sel = dock_edit ? i == dock_sel : (i == dock_hot || i == dock_held);
			int by = d.y1 - 5;

			if (sel)
				fill(c.x0, c.y0, c.x1, c.y1, INVERT);
			if (!e->avail && !e->running)
				draw_icon_dim(c.x0 + 2, c.y0, e->icon);
			else
				draw_icon(c.x0 + 2, c.y0, e->icon, sel, 1);
			if (!dock_edit) {
				if (e->minimized)	/* a little box: minimized */
					rect(c.x0 + 13, by - 1, 11, 4, BLACK);
				else if (e->running)	/* a filled bar: open */
					fill(c.x0 + 13, by, c.x0 + 24, by + 2, BLACK);
				if (e->focused)
					fill(c.x0 + 13, by, c.x0 + 24, by + 1, BLACK);
			}
		}
	}
	if (dock_edit && dock_add_at >= 0) {
		struct rect a = dock_add_rect();

		fill(a.x0, a.y0, a.x1, a.y1, WHITE);
		rect(a.x0, a.y0, a.x1 - a.x0, a.y1 - a.y0, BLACK);
		text(a.x0 + 6, a.y0 + 2, "Add app", BLACK);
		fill(a.x0 + 2, a.y0 + font_h + 4, a.x1 - 2, a.y0 + font_h + 5, BLACK);
		rows = dock_pick_rows();
		top = dock_pick_top;
		if (top > dock_pick_n - rows)
			top = dock_pick_n - rows;
		if (top < 0)
			top = 0;
		dock_pick_top = top;
		if (dock_pick_n <= 0)
			text(a.x0 + 8, a.y0 + font_h + 7, "No apps to add", BLACK);
		else
			for (i = 0; i < rows && top + i < dock_pick_n; i++) {
				struct rect r = dock_add_row_rect(i);

				text(r.x0 + 4, r.y0 + 1, dock_pick[top + i], BLACK);
			}
		if (dock_pick_n > rows) {
			struct rect su = dock_add_scroll_rect(0), sd = dock_add_scroll_rect(1);
			int sx = (su.x0 + su.x1) / 2, k;

			fill(su.x0, su.y0, su.x1, sd.y1, WHITE);
			rect(su.x0, su.y0 - 1, su.x1 - su.x0, sd.y1 - su.y0 + 2, BLACK);
			for (k = 0; k < 4; k++) {
				fill(sx - k, su.y0 + 5 + k, sx + k + 1, su.y0 + 6 + k, BLACK);
				fill(sx - k, sd.y1 - 6 - k, sx + k + 1, sd.y1 - 5 - k, BLACK);
			}
		}
	}
	clip = old;
}

/* a checkerboard dither over the screen, keeping half the pixels as they were */
static void dither_fill(struct rect b)
{
	int y, b0, b1, k;

	if (r_empty(b))
		return;
	b0 = b.x0 >> 3;
	b1 = (b.x1 - 1) >> 3;
	for (y = b.y0; y < b.y1; y++) {
		u8 *row = fb + y * stride;
		u8 d = 0x88 >> (y & 3);	/* (a diagonal dotted 25% dither) */
		u8 m0 = 0xff >> (b.x0 & 7);
		u8 m1 = 0xff << (7 - ((b.x1 - 1) & 7));

		if (b0 == b1)
			row[b0] ^= (u8)(d & m0 & m1);
		else {
			row[b0] ^= (u8)(d & m0);
			for (k = b0 + 1; k < b1; k++)
				row[k] ^= d;
			row[b1] ^= (u8)(d & m1);
		}
	}
}

static void dither_over(struct rect r, struct rect skip)
{
	struct rect a = r_and(r, skip);

	if (r_empty(a)) {
		dither_fill(r);
		return;
	}
	if (r.y0 < a.y0)
		dither_fill(R(r.x0, r.y0, r.x1, a.y0));
	if (a.y1 < r.y1)
		dither_fill(R(r.x0, a.y1, r.x1, r.y1));
	if (r.x0 < a.x0)
		dither_fill(R(r.x0, a.y0, a.x0, a.y1));
	if (a.x1 < r.x1)
		dither_fill(R(a.x1, a.y0, r.x1, a.y1));
}

static int dock_item_at(int x, int y)
{
	int i, n;

	if (!dock_visible() || !r_in(dock_rect(), x, y))
		return -1;
	dock_sync();
	n = dock_n < dock_fit() ? dock_n : dock_fit();
	for (i = 0; i < n; i++)
		if (r_in(dock_cell(i), x, y))
			return i;
	return -1;
}

static int dock_slot_at(int x, int y)
{
	int i, n;

	if (!r_in(dock_rect(), x, y))
		return -1;
	dock_sync();
	n = dock_edit ? DOCK_MAXPINS : (dock_n < dock_fit() ? dock_n : dock_fit());
	for (i = 0; i < n; i++)
		if (r_in(dock_cell(i), x, y))
			return i;
	return -1;
}

/* the app's window with that name, frontmost or first minimized */
static struct win *dock_find_win(const char *name, int minimized)
{
	int i;

	for (i = nwins - 1; i >= 0; i--) {
		struct win *w = wins[i];
		char nm[24];

		if (!!w->tile != minimized)
			continue;
		win_app_key(w, nm, sizeof(nm));
		if (!strcasecmp(nm, name))
			return w;
	}
	return NULL;
}

static void dock_activate(int i)
{
	char name[24];
	struct win *w;

	dock_sync();
	if (i < 0 || i >= dock_n || i >= dock_fit())
		return;
	strcpy(name, dock_ents[i].name);
	if (dock_ents[i].focused)
		return;			/* the focused app's icon: a no-op */
	if (dock_ents[i].minimized) {
		w = dock_find_win(name, 1);
		if (w) {
			restore_tile(w);
			return;
		}
	}
	if (dock_ents[i].running) {
		w = dock_find_win(name, 0);
		if (w) {
			if (w->shaded)
				window_shade_toggle(w);
			else
				win_raise(w);
			return;
		}
	}
	dock_launch(name);
}

#ifdef EDITOR
static int net_up(void);
static void network(void);
static void tray_check(void);
#endif

/* ---- the desktop's icons: the volumes, the Trash ---- */

#ifdef FINDER
#define DIW	84
#define DIH	58		/* (a name on two lines, in the same rows) */
#else
#define DIW	72
#define DIH	50
#endif
#define DIX	(SW - DIW - 2)
/* a name's room under an icon: its cell less a margin (the Plus's Chicago is
 * wider: "Applications", 80, on one line in an 84 cell) */
#ifdef MACPLUS
#define LABEL_IN	2
#else
#define LABEL_IN	6
#endif
#ifdef NO_HFS
#define APPS_VOL 3
#endif
#define TRASH	4
#define HOME_VOL 5
#define SHORT0	6
#ifdef FINDER
#define NSHORT	8		/* shortcuts on the desktop, after the disks and the Trash */
#define NDICONS	(SHORT0 + NSHORT)
#else
#define NDICONS	SHORT0
#endif

/* the volumes (a floppy in each drive: 2 internal, 3 external), the Trash */
enum { VS_EMPTY, VS_LOOK, VS_UNIX, VS_HFS, VS_NUGGET, VS_OTHER, VS_SHORT };

static struct dicon {
	char name[32];
	const char *path;		/* a Unix volume's folder */
	int icon, state, locked;
	int dim;			/* (a hard disk still mounting: grayed, not to be used) */
#ifdef FINDER
	int x, y;			/* where it is (moved by dragging: kept) */
	int tvol;			/* a shortcut's: what it opens (VS_SHORT) */
	u8 tkind;
	char tpath[100];
#endif
#ifdef FINDER
} dicons[NDICONS];	/* (filled in main: as data, its shortcuts' room was 2 KB of the
			 * file, in RAM, and as much again in the process's) */
static const struct { const char *name, *path; u8 icon, state; } dicon0[SHORT0] = {
#else
} dicons[NDICONS] = {
#endif
	{ "Nugget", "/", I_HD, VS_UNIX },
	{ "RAM Disk", "/tmp", I_RAM, VS_EMPTY },
	{ "", NULL, I_FLOPPY, VS_EMPTY },
#ifdef NO_HFS
	{ "Apps", "/apps", I_HD, VS_EMPTY },
#else
	{ "", NULL, I_FLOPPY, VS_EMPTY },
#endif
	{ "Trash", NULL, I_TRASH, VS_EMPTY },
	{ "Home", "/root", I_HD, VS_EMPTY },
};
static int dsel = -1;
static unsigned dpick;			/* (desktop icons, several selected: a bit each) */

static int home_mounted(void)
{
	struct stat sr, sh;

	return stat("/", &sr) == 0 && stat("/root", &sh) == 0 &&
	       sr.st_dev != sh.st_dev && access("/root", W_OK) == 0;
}

#ifdef NO_HFS
static int apps_mounted(void)
{
	struct stat sr, sa;

	return stat("/", &sr) == 0 && stat("/apps", &sa) == 0 &&
	       sr.st_dev != sa.st_dev && access("/apps", R_OK) == 0;
}
#endif

/* When Home (/root) is mounted, hide Nugget (/), RAM Disk (/tmp), and
 * Nugget HD on the desktop (they remain accessible via the Finder Places
 * sidebar). Under NO_HFS, slot 3 is Apps (/apps) and stays visible on desktop. */
static int desk_hidden(int i)
{
	if (dicons[HOME_VOL].state != VS_UNIX)
		return 0;
#ifdef NO_HFS
	return i == 0 || i == 1 || i == 2;
#else
	return i == 0 || i == 1 || (i == 3 && dicons[3].icon == I_HD);
#endif
}

#ifdef FINDER
/* a name being typed in place of an icon's label (a file's, a disk's) */
static struct {
	int on, pend, drag;		/* typing; or to start, at `at` (a slow second click);
					 * drag: a selection being dragged in it */
	long long at;
	int serial, item, desk;		/* a folder window's item, or a desktop icon */
	char buf[32];
	struct nf f;			/* (its editing: nugfield.h) */
} ren = { 0, 0, 0, 0, 0, -1, -1, "", { 0 } };

static void ren_box(int cx, int y, int left);
#endif

/* (grayed -- a disk still mounting, or its apps still being listed -- isn't
 * to be used yet) */
static int shown(int i)
{
	return !desk_hidden(i) && dicons[i].state != VS_EMPTY && dicons[i].state != VS_LOOK &&
	       !dicons[i].dim;
}

static int desk_y(int i)
{
	if (i == TRASH)
		return SH - DIH - 4;
	if (i == HOME_VOL)
		return 26;
#ifdef NO_HFS
	if (i == APPS_VOL)
		return 26 + 58;
#endif
	return 26 + i * 58;
}
#ifdef FINDER
#define dix(i)	(dicons[i].x)
#define diy(i)	(dicons[i].y)
#else
#define dix(i)	DIX
#define diy(i)	desk_y(i)
#endif

/* a name cut to fit w (into out, 16 long) */
static void fit(char *out, const char *name, int w)
{
	int n = strlen(name);

	if (n > 15)
		n = 15;
	while (n > 1 && text_w(name, n) > w)
		n--;
	memcpy(out, name, n);
	out[n] = 0;
}

/* a name cut to w on one line (out: 16), ".." at its end if it's cut */
static void cut_to(char *out, const char *s, int w)
{
	int n = strlen(s), all = n;

	if (n > 15)
		n = 15;
	while (n > 1 && text_w(s, n) > w)
		n--;
	memcpy(out, s, n);
	out[n] = 0;
	if (n < all && n > 2)
		out[n - 1] = out[n - 2] = '.';
}

/* a name on two lines of w: broken at a space if there's one in the first
 * line's room, else where it's full; the second cut, if it must be */
static void wrap2(const char *s, int w, char *l1, char *l2)
{
	int n = strlen(s), k = n > 15 ? 15 : n, b;

	while (k > 1 && text_w(s, k) > w)
		k--;
	l2[0] = 0;
	if (k >= n) {
		strcpy(l1, s);
		return;
	}
	for (b = k; b > 0 && s[b] != ' '; b--)
		;
	if (b > 0) {
		memcpy(l1, s, b);
		l1[b] = 0;
		cut_to(l2, s + b + 1, w);
	} else {
		memcpy(l1, s, k);
		l1[k] = 0;
		cut_to(l2, s + k, w);
	}
}


static int mac_ready(void);
static int has_settings(void);
static void settings_open(void);
#ifdef FINDER
static void view_menu(void);
static void view_do(int action, int arg);
static int trash_full(void);
static void empty_trash(void);
static void trash_look(void);
#endif
static int front_editor(int *sel);
static void editor_edit(int copy);
static void close_editors(void (*k)(void));
static void do_restart(void);
#ifdef ROOMCHECK
static int doom_arm(void);	/* (ROOMCHECK's: "Boot into DOOM") */
#endif
static int drag_hl(void);

/* ---- the menu bar ---- */

#define MITEM_H		16
#ifdef FINDER
#define NMENUS		3		/* triangle, Edit, View */
#else
#define NMENUS		2		/* triangle, Edit */
#endif
enum { A_NONE, A_ABOUT, A_SETTINGS, A_RESTART, A_SHUTDOWN, A_QUIT, A_APP, A_EJECT, A_INIT,
       A_COPY, A_PASTE, A_SDK, A_PFAPP, A_SUB, A_VIEW, A_SORT, A_EMPTY, A_ARRANGE,
       A_APPITEM, A_APPSW, A_TERMITEM, A_WINITEM, A_FOCUS };

/* apps of their own (the SDK's, in /apps) */
static void sdk_scan(void);
static void sdk_run(int i);
#ifdef NO_HFS
static void sdk_wait_done(void);
static void apps_rebuild_index(void);
static void apps_scan_fs(void);
#endif
static int is_app_file(const char *path);
static int app_launch(const char *path, const char *run);
static int app_activate_name(const char *name);
static const char *app_arg;		/* (app_launch: an argument for it, once) */
#ifdef APPDISK
static void edit_text(const char *doc, int unix_, const char *title);
static int pic_open(const char *doc, const char *name, int typed);
static void pf_apps_scan(int d);
static void pf_gone(int vol);
static void pf_at(char *l);
static int pf_has(const char *name);
static int pf_find(const char *name);
static void pfc_touched(const char *cmd);
static int pfc_free_unused(const char *keep);
static void pfc_trim(void);
static void pf_run(const char *loc, const char *name, const char *arg);
#define NPF	32
static char (*pf_apps)[32];	/* the ProFile's Applications and Games (pf_apps_scan) */
static int pf_vol = 2;		/* (the apps disk: the ProFile; on the Plus, the disk
				 * with an Applications folder, else one with Games --
				 * where NugPrefs is kept, and an app's "@0") */
static char pf_dir[NPF];	/* (which: 0 Applications, 1 Games) */
static long pf_size[NPF];	/* (each one's file, in bytes: its copy's room) */
static char pf_from[NPF];	/* (the disk each is on: the Plus's, Apps and Games
				 * floppies, one in each drive) */
static int npf;
static const char *const pf_dirs[2] = { "Applications", "Games" };
#endif
#ifdef NO_HFS
#define NSDK		40
#define NSDK_DIRS	12
static char sdk_names[NSDK][32];
static signed char sdk_cat[NSDK];	/* -1: top-level /apps; >=0: index in sdk_dirs */
static u8 sdk_hidden[NSDK];		/* 1: hidden from Apps menu (still in /apps Finder) */
static char sdk_dirs[NSDK_DIRS][32];
static int nsdk, nsdk_dirs;
#else
static char sdk_names[8][32];
static int nsdk;
#endif

struct mitem {
	char label[32];
	u8 action, arg, enabled;
	char key;			/* its Command-key, shown at the right */
	u8 check;			/* (a check mark at its left) */
};

#ifdef APPMENUS
/*
 * The bar's titles, as what's in front has them: the triangle, then for an
 * app (or a terminal) its application menu (BK_SWITCH: its name, bold:
 * About, Minimize, Quit) and its menus (BK_APP + its menu; a terminal's
 * BK_TERM + 0 File, 1 Edit) -- or for the desktop its own (1-4, by those
 * numbers).
 */
#define NBAR		10
#define BK_APP		0x40
#define BK_SWITCH	0x80
#define BK_TERM		0x20
#define BK_WIN		0x10		/* a built-in app's own menu (its win_ops' mnames) */
static int menu_pre_next;		/* (menus drawn ahead: menu_prerender) */
static const char *const desk_titles[NMENUS] = { NULL, "Edit", "View" };
static const char *mtitles[NBAR] = { NULL, "Edit", "View" };
static u8 bar_k[NBAR] = { 0, 1, 2 };
static int nbar = NMENUS;
#define NTITLES		nbar
#elif defined(FINDER)
static const char *const mtitles[NMENUS] = { NULL, "Edit", "View" };	/* 0: the triangle */
#else
static const char *const mtitles[NMENUS] = { NULL, "Edit" };	/* 0: the triangle */
#endif
#ifndef NTITLES
#define NTITLES		NMENUS
#define NBAR		NMENUS
#endif
static int mtitle_x[NBAR], mtitle_w[NBAR];
static struct mitem mitems[24];
static int menu_n, menu_x, menu_y = MBH - 1, menu_w, menu_h;
static struct win *menu_owner;	/* whose menu: NULL the menu bar's */
static int open_menu = -1, menu_hot = -1, menu_tracking, menu_sticky;
#define CTX_MENU	1000		/* (open_menu's value for a popup context menu) */
static int menu_ctx;			/* a context menu is open (not the bar's) */
static int ctx_x, ctx_y;		/* where it opened (the pointer's screen place) */
static void (*ctx_build_cb)(void);	/* fills mitems for it */
static void (*ctx_choose_cb)(int item, int arg);	/* what its item chose */
static short ctx_ids[24];		/* (an app's items' ids) */
static struct appc *ctx_app_c;
static int ctx_app_winid;
static u8 *menu_under;		/* what's under the open menu */
static int under_bx, under_bw;	/* its bytes: from, how many */

/* the apps (built in), as the Apps menu lists them, in order */
static void new_terminal(void);
static void nugmon(void);
static void about(void);
static void files_app(void);
static const struct win_ops term_ops;
static const struct win_ops aw_ops;
#if defined(MACPLUS) && !defined(NO_FLOPPIES)
static void nuginstall(void);
#ifdef FLOPPIES
static void floppysaver(void);
#endif
#endif
#ifdef EDITOR
static void nugedit(void);
static void settings(void);
#endif

static const struct app {
	const char *name;
	void (*run)(void);
	int multi;			/* (future: more than one allowed) */
} apps[] = {
	{ "File Browser", files_app, 1 },
#ifdef EDITOR
#endif
#ifdef FLOPPIES
	{ "FloppySaver", floppysaver },
#endif
#ifdef EDITOR
	{ "NugEdit", nugedit },
#endif
#if defined(MACPLUS) && !defined(NO_FLOPPIES)
	{ "NuggetInstall", nuginstall },
#endif
	{ "NugMon", nugmon },
	{ "NugTerm", new_terminal },
};
#define NAPPS	(int)(sizeof(apps) / sizeof(apps[0]))

#if defined(MACPLUS) && defined(APPDISK)
/* one of the desktop's own apps (the Apps menu: before a disk's copy) */
static int builtin_app(const char *name)
{
	int i;

	for (i = 0; i < NAPPS; i++)
		if (!strcasecmp(apps[i].name, name))
			return 1;
	return 0;
}
#endif

static int mitem_h(const struct mitem *m)
{
	return m->label[0] ? MITEM_H : 8;	/* "" is a separator */
}

static void add_mitem(const char *label, int action, int arg, int enabled)
{
	struct mitem *m;

	if (menu_n >= (int)(sizeof(mitems) / sizeof(mitems[0])))
		return;
	m = &mitems[menu_n++];
	strncpy(m->label, label, sizeof(m->label) - 1);
	m->label[sizeof(m->label) - 1] = 0;
	m->action = action;
	m->arg = arg;
	m->enabled = enabled;
	m->key = 0;
	m->check = 0;
}

#ifdef APPMENUS
static void app_menu_build(int m);
/* NugTerm's menus: File, Edit, View (its sizes, clearing, its settings) */
enum { TI_NEW = 1, TI_NEWTAB, TI_CLOSETAB, TI_SETTINGS, TI_CLOSE, TI_COPYSCR, TI_PASTE, TI_SAVE, TI_COPY, TI_ALL, TI_SIZE1, TI_SIZE2,
       TI_SIZE3, TI_CLEAR, TI_CLEARSB, TI_RESET, TI_BELL, TI_UNDER, TI_JUMP, TI_DARK, TI_BOLD, TI_GLASS };

static void switch_menu(void);
static void term_menu_build(int m);
static void win_menu_build(int m);
#endif
static void build_menu_desk(int which);

static void build_menu(int which)
{
	menu_n = 0;
#ifdef APPMENUS
	if (bar_k[which] & BK_SWITCH) {
		switch_menu();
		return;
	}
	if (bar_k[which] & BK_APP) {
		app_menu_build(bar_k[which] & 0x3f);
		return;
	}
	if (bar_k[which] & BK_TERM) {
		term_menu_build(bar_k[which] & 0x1f);
		return;
	}
	if (bar_k[which] & BK_WIN) {
		win_menu_build(bar_k[which] & 0x0f);
		return;
	}
	which = bar_k[which];
#endif
	build_menu_desk(which);
}

static int drive_hd;		/* drive 1 a hard disk (below) */

/*
 * The Apps menu's apps: the built-in ones, /apps' (the SDK's), and
 * (APPDISK) the apps disk's, each with its kind -- a menu of its own (the
 * Apps menu's Accessories, Games ...), or -1: the Apps menu's own. A game
 * on the disk (its Games folder) is a game; the rest by name (app_cats);
 * one not named there, the Apps menu's.
 */
#ifdef APPDISK
enum { C_ACC, C_GAMES, C_NET, C_SYS, C_UTIL, NCAT };
static const char *const cat_names[NCAT] = { "Accessories", "Games", "Internet", "System", "Utilities" };
static const struct { const char *name; u8 cat; } app_cats[] = {
	{ "Calculator", C_ACC }, { "NugEdit", C_ACC }, { "Scribble", C_ACC },
	{ "FrogSurf", C_NET }, { "NugIRC", C_NET }, { "NugMUD", C_NET },
	{ "NugMon", C_SYS }, { "NugTerm", C_SYS },
	{ "FloppySaver", C_UTIL }, { "NuggetInstall", C_UTIL },
};
#define NPF_OR_0	NPF

static int app_cat(const char *name)
{
	int i;

	for (i = 0; i < (int)(sizeof(app_cats) / sizeof(app_cats[0])); i++)
		if (!strcasecmp(app_cats[i].name, name))
			return app_cats[i].cat;
	return -1;
}
#else
#define NCAT		1
#define NPF_OR_0	0
static const char *const cat_names[1] = { "" };
static int app_cat(const char *name) { (void)name; return -1; }
#endif

struct appent {
	const char *name;
	u8 action, arg;
	signed char cat;
};

static int app_list(struct appent *l, int max)
{
	int i, n = 0;

	for (i = 0; i < NAPPS && n < max; i++)
		if (strcmp(apps[i].name, "FloppySaver") || !access("/bin/floppysaver", X_OK)) {
#ifdef APPDISK
			/* (a game on the disk: in Games, not here. The Plus: its
			 * own NugEdit, not the disk's copy -- no second program a
			 * key goes through, some 100 ms a key against 20) */
#ifdef MACPLUS
			if (pf_find(apps[i].name) >= 0 && pf_dir[pf_find(apps[i].name)] == 1)
				continue;
#else
			if (pf_has(apps[i].name))
				continue;
#endif
#endif
			l[n].name = apps[i].name, l[n].action = A_APP, l[n].arg = i;
			l[n].cat = app_cat(apps[i].name), n++;
		}
	sdk_scan();
	for (i = 0; i < nsdk && n < max; i++) {
		l[n].name = sdk_names[i], l[n].action = A_SDK, l[n].arg = i;
		l[n].cat = app_cat(sdk_names[i]), n++;
	}
#ifdef APPDISK
	for (i = 0; i < npf && n < max; i++)
		if (strcasecmp(pf_apps[i], "Settings") && strcasecmp(pf_apps[i], "Wallpaper")
#ifdef MACPLUS
		    && (pf_dir[i] == 1 || !builtin_app(pf_apps[i]))	/* (its own, above; a game
								 * the disk's: its own's left out) */
#endif
		    ) {
			l[n].name = pf_apps[i], l[n].action = A_PFAPP, l[n].arg = i;
			l[n].cat = pf_dir[i] == 1 ? C_GAMES : app_cat(pf_apps[i]), n++;
		}
#endif
	return n;
}

/* the currently running apps, in the desktop menu (top to bottom) */
static void win_raise(struct win *w);
static void restore_tile(struct win *w);
static struct win **run_wins;
static int nrun;

static int is_running_win(struct win *w)
{
	return w->ops == &term_ops || w->ops == &aw_ops || w->ops->app != NULL;
}

static void app_window_label(struct win *w, char *out, int n)
{
	const char *s = w->ops->app && w->ops->app[0] ? w->ops->app : w->title;

	if (!s || !*s)
		s = w->ops == &term_ops ? "NugTerm" : "App";
	strncpy(out, s, (size_t)n - 1);
	out[n - 1] = 0;
}

static int add_running_items(int max)
{
	int i, n = 0;

	nrun = 0;
	if (!run_wins && !(run_wins = malloc(MAXWIN * sizeof(*run_wins))))
		return 0;
	for (i = nwins - 1; i >= 0 && n < max; i--) {
		struct win *w = wins[i];
		char lab[32];

		if (!is_running_win(w))
			continue;
		run_wins[n] = w;
		app_window_label(w, lab, sizeof(lab));
		add_mitem(lab, A_FOCUS, n, 1);
		if (w == front() && menu_n)
			mitems[menu_n - 1].check = 1;
		n++;
	}
	nrun = n;
	return n;
}

static void focus_running(int n)
{
	struct win *w;
	int i;

	if (!run_wins || n < 0 || n >= nrun)
		return;
	w = run_wins[n];
	for (i = 0; i < nwins && wins[i] != w; i++)
		;
	if (i == nwins)
		return;
	win_present(w);
}

static void build_menu_desk(int which)
{
	if (which == 0) {
		int maxrun;

		add_mitem("About mac68k Linux...", A_ABOUT, 0, 1);
		add_mitem("Settings...", A_SETTINGS, 0, has_settings());
		add_mitem("", A_NONE, 0, 0);
#ifdef NUGDESK_ONLY
		maxrun = 20 - menu_n - 3;	/* (space kept for the items below) */
#else
		maxrun = 20 - menu_n - 5;	/* (space kept for the items below) */
#endif
		if (maxrun > MAXWIN)
			maxrun = MAXWIN;
		if (maxrun > 0 && add_running_items(maxrun))
			add_mitem("", A_NONE, 0, 0);
		add_mitem("Restart", A_RESTART, 0, 1);
		add_mitem("Shut Down", A_SHUTDOWN, 0, 1);
#ifndef NUGDESK_ONLY
		add_mitem("", A_NONE, 0, 0);
		add_mitem("Quit Desktop", A_QUIT, 0, 1);
#endif
	}
#ifdef FINDER
	else if (which == 2) {		/* View: the folder in front's */
		view_menu();
	}
#endif
	else {				/* Edit */
		int sel = 0, ed = front_editor(&sel);

		add_mitem("Copy", A_COPY, 0, ed && sel);
		add_mitem("Paste", A_PASTE, 0, ed && !access("/tmp/.clipboard", F_OK));
	}
}

static void layout_bar(void)
{
	int i, x = 8;

	for (i = 0; i < NTITLES; i++) {
		mtitle_x[i] = x;
		mtitle_w[i] = i ? str_w(mtitles[i]) + 16 : 28;
#ifdef APPMENUS
		if (bar_k[i] & BK_SWITCH)
			mtitle_w[i]++;		/* (bold) */
#endif
		x += mtitle_w[i];
	}
}

/* where the Mac has its apple: a triangle, point down */
static const u16 tri_bits[12] = {
	0xFFF8, 0x7FF0, 0x7FF0, 0x3FE0, 0x3FE0, 0x1FC0,
	0x1FC0, 0x0F80, 0x0F80, 0x0700, 0x0700, 0x0200
};

static void draw_title(int i, int inv)
{
	int x = mtitle_x[i], w = mtitle_w[i];

	fill(x, 1, x + w, MBH - 1, inv ? BLACK : WHITE);
	if (i == 0)
		blit(x + (w - 13) / 2, (MBH - 12) / 2, 13, 12, tri_bits, inv ? P_CLR : P_SET);
	else {
		text(x + 8, (MBH - font_h) / 2, mtitles[i], inv ? WHITE : BLACK);
#ifdef APPMENUS
		if (bar_k[i] & BK_SWITCH)	/* (the application's name: bold, twice) */
			text(x + 9, (MBH - font_h) / 2, mtitles[i], inv ? WHITE : BLACK);
#endif
	}
}

static char clock_text[12];

/* the network: an Ethernet socket left of the clock, gray when nothing's
 * connected (the set's: it has networking); a click opens Network */
#define TRAY_X	(SW - 90 - 22)
#define TRAY_W	16
#ifdef EDITOR
static int tray_shown = -1;
#endif

#ifdef SND_PANEL
/* the volume: a speaker left of the network's, its waves as loud as it is
 * (a cross: none); a click, a slider under it (vol_*, by the sound code) */
#define VOL_X	(TRAY_X - 24)
static int snd_vol = 5;
static int vol_open;			/* the slider showing */
#define VOL_UP	vol_open

static void draw_vol_icon(void)
{
	static const u16 spk[12] = { 0x0000, 0x0400, 0x0C00, 0x1C00, 0xFC00, 0xFC00,
				     0xFC00, 0xFC00, 0x1C00, 0x0C00, 0x0400, 0x0000 };
	static const u16 wv[4][12] = {
		{ 0x0000, 0x0000, 0x0000, 0x0084, 0x0048, 0x0030, 0x0030, 0x0048, 0x0084 },	/* (none) */
		{ 0x0000, 0x0000, 0x0000, 0x0000, 0x0100, 0x0080, 0x0080, 0x0100 },
		{ 0x0000, 0x0000, 0x0040, 0x0020, 0x0010, 0x0010, 0x0010, 0x0010, 0x0020, 0x0040 },
		{ 0x0008, 0x0004, 0x0002, 0x0002, 0x0002, 0x0002, 0x0002, 0x0002, 0x0002, 0x0002,
		  0x0004, 0x0008 } };
	int n = snd_vol ? (snd_vol + 2) / 3 : 0, i, k;	/* (1-7: one wave to three) */
	u16 b[12];

	for (i = 0; i < 12; i++) {
		b[i] = spk[i];
		for (k = n ? 1 : 0; k <= n; k++)
			b[i] |= wv[k][i];
	}
	fill(VOL_X - 3, 1, VOL_X + 19, MBH - 1, vol_open ? BLACK : WHITE);
	blit(VOL_X, (MBH - 12) / 2, 16, 12, b, vol_open ? P_CLR : P_SET);
}
#endif

#ifndef SND_PANEL
#define VOL_UP	0
#endif

static void draw_tray(void)
{
#ifdef SND_PANEL
	draw_vol_icon();
#endif
#ifdef EDITOR
	static const u16 jack[12] = {
		0x0000, 0x0000, 0x0838, 0x1C38, 0x3E38, 0x7F38, 0x1CFE, 0x1C7C, 0x1C38, 0x1C10, 0x0000, 0x0000 };
	u16 b[12];
	int i;

	for (i = 0; i < 12; i++)
		b[i] = tray_shown ? jack[i] : jack[i] & (i & 1 ? 0x5555 : 0xAAAA);
	blit(TRAY_X, (MBH - 12) / 2, 16, 12, b, P_SET);
#endif
}

static void draw_menubar(void)
{
	int i;

	fill(0, 0, SW, MBH - 1, WHITE);
	fill(0, MBH - 1, SW, MBH, BLACK);
	for (i = 0; i < NTITLES; i++)
		draw_title(i, i == open_menu);
	text(SW - 14 - str_w(clock_text), (MBH - font_h) / 2, clock_text, BLACK);
	draw_tray();
}

/* ---- the desktop: its gray, its icons, the tiles ---- */

static struct rect dicon_rect(int i) { return R(dix(i), diy(i), dix(i) + DIW, diy(i) + DIH); }

#ifdef FINDER
/* a shortcut's arrow, in the corner of its icon (at x, y): on the desktop,
 * and in the Trash */
static void short_arrow(int x, int y)
{
	static const u16 arrow[9] = { 0xff80, 0x8080, 0x9e80, 0x8680, 0x8a80, 0x9280,
				      0xa080, 0x8080, 0xff80 };

	blit(x, y + 23, 9, 9, arrow, P_COPY);
}
#endif

static void draw_desk_icon(int i)
{
	char l[16], l2[16];
	int sel = i == dsel || i == drag_hl() || (dpick >> i & 1);

#if defined(FINDER) && !defined(MACPLUS)
	wrap2(dicons[i].name, DIW - LABEL_IN, l, l2);
#else
	/* (the Plus: one line -- Chicago's taller, the screen shorter) */
	fit(l, dicons[i].name, DIW - LABEL_IN);
	l2[0] = 0;
#endif
	if (dicons[i].dim)
		draw_icon_dim(dix(i) + (DIW - 32) / 2, diy(i), dicons[i].icon);
	else
		draw_icon(dix(i) + (DIW - 32) / 2, diy(i), dicons[i].icon, sel, 0);
#ifdef FINDER
	if (dicons[i].state == VS_SHORT)
		short_arrow(dix(i) + (DIW - 32) / 2, diy(i));
	if (ren.on && ren.serial == 0 && ren.desk == i) {
		ren_box(dix(i) + DIW / 2, diy(i) + 34, 0);
		return;
	}
#endif
	draw_label(dix(i) + DIW / 2, diy(i) + 34, l, sel);
	if (l2[0])
		draw_label(dix(i) + DIW / 2, diy(i) + 35 + font_h, l2, sel);
	if (dicons[i].dim) {		/* (its name grayed too: as a menu's item can't be) */
		int w = max(str_w(l), str_w(l2));

		fill(dix(i) + DIW / 2 - w / 2, diy(i) + 34, dix(i) + DIW / 2 + w / 2 + 1,
		     diy(i) + 35 + font_h * (l2[0] ? 2 : 1), DIM);
	}
}

#ifdef APPMENUS
static void bar_draw(void);
#endif

static void draw_desktop(void)
{
	int i;

#ifdef WALLPICS
	if (desk_pic)
		pic_fill(R(0, MBH, SW, SH));
	else
#endif
	fill(0, MBH, SW, SH, DESK);
	for (i = 0; i < NDICONS; i++)
		if ((shown(i) || (!desk_hidden(i) && dicons[i].dim)) &&
		    !r_empty(r_and(clip, dicon_rect(i))))
			draw_desk_icon(i);
#ifdef APPMENUS
	bar_draw();
#endif
}

/* a window's part in r: its frame, and its content */
static void draw_win_part(struct win *w, struct rect r)
{
	struct rect c = w->shaded ? R(0, 0, 0, 0) : r_and(r, w_content(w));

	clip = r;
	if (!(w->flags & WF_PLAIN) && !w_notitle(w))
		draw_frame(w);
	if (!r_empty(c)) {
		clip = c;
		w->ops->draw(w, c);
	}
}

/*
 * Everything in r drawn again, each pixel once: from the front window
 * back, each into what's left of r that the ones in front don't cover,
 * then the desktop and the menu bar into the rest.
 */
#define MAXR	64

static int desk_only;		/* (repaint: the desktop only, the windows left as they are) */

/*
 * (A menu open: what's under it was kept, to be put back when it closes --
 * drawn over meanwhile, it was put back out of date, and the desktop drawn
 * over the menu: so the area's kept, and drawn after.)
 */
static struct rect rep_pend;

/*
 * Everything drawn off the screen first, in a band of the screen's rows,
 * and then put there in one go: drawn on the screen itself, an area showed
 * blank (filled white) before what's on it came back -- a field flashed at
 * each key typed, a window was seen drawn again for any change. So only
 * the pixels that change are ever seen to. (The Plus: the whole screen's
 * height at once, 22 KB; the Lisa, short of memory: 128 rows at a time.)
 */
#ifdef MACPLUS
#define BATCH_ROWS	128		/* fallback if a full-screen band can't be had */
#else
#define BATCH_ROWS	128
#endif
static u8 *band_buf;		/* band_rows of the screen's */
static int band_rows;		/* SH when the whole screen fits: one pass */
static int banding;
static struct rect rep_after;

static int glass_win(struct win *w);
static void repaint_draw(struct rect r);
static void band_put(const u8 *band, struct rect r);
static int win_fast_draw(struct win *w);	/* (defined with the app windows) */

static int band_alloc(void)
{
	long fr;

	if (band_buf)
		return 1;
	fr = mem_avail();
	if ((fr < 0 || fr >= 384L * 1024) && (band_buf = malloc(STRIDE * SH))) {
		band_rows = SH;
		return 1;
	}
	if ((band_buf = malloc(BATCH_ROWS * STRIDE))) {
		band_rows = BATCH_ROWS;
		return 1;
	}
	return 0;
}

static void repaint(struct rect r)
{
	int y, bx0, bx1;

	if (saver_on)
		return;
	r = r_and(r, R(0, 0, SW, SH));
	if (banding) {			/* (asked for while drawing: after) */
		if (!r_empty(r))
			rep_after = r_empty(rep_after) ? r :
				    R(min(rep_after.x0, r.x0), min(rep_after.y0, r.y0),
				      max(rep_after.x1, r.x1), max(rep_after.y1, r.y1));
		return;
	}
	if (r_empty(r) || open_menu >= 0 || VOL_UP || fb != scr_fb || stride != STRIDE) {
		repaint_draw(r);
		return;
	}
	/*
	 * A part of the front window's content: copy it straight from its
	 * picture, with no band in between (the picture already holds what's
	 * to be shown, so there's still no half-drawn update on screen).
	 */
	if (!desk_only && nwins > 0) {
		struct win *fw = front();

		if (fw && !fw->tile && !fw->shaded && !glass_win(fw) && win_fast_draw(fw) &&
		    !dock_occludes(r)) {
			struct rect fc = w_content(fw);

			if (r.x0 >= fc.x0 && r.y0 >= fc.y0 && r.x1 <= fc.x1 && r.y1 <= fc.y1) {
				struct rect oc = clip;

				clip = r;
				ptr_hide_r(r);
				fw->ops->draw(fw, r);
				clip = oc;
				return;
			}
		}
	}
	if (!band_alloc()) {
		repaint_draw(r);
		return;
	}
	ptr_hide_r(r);
	bx0 = r.x0 >> 3;
	bx1 = (r.x1 + 7) >> 3;
	for (y = r.y0; y < r.y1; y += band_rows) {
		struct rect s = R(r.x0, y, r.x1, min(r.y1, y + band_rows));
		int i, opaque = (desk_only && !nwins);

		if (!opaque && nwins > 0 && !desk_only && !(s.x0 & 7) && !(s.x1 & 7)) {
			struct win *fw = front();
			if (fw && !fw->tile && !fw->shaded && !glass_win(fw)) {
				struct rect fc = w_content(fw);
				if (s.x0 >= fc.x0 && s.y0 >= fc.y0 && s.x1 <= fc.x1 && s.y1 <= fc.y1)
					opaque = 1;
			}
		}
		for (i = s.y0; i < s.y1 && !opaque; i++)	/* (its columns only --
				 * skipped when s is fully covered by opaque content) */
			memcpy(band_buf + (i - s.y0) * STRIDE + bx0, scr_fb + i * STRIDE + bx0,
			       bx1 - bx0);
		fb = band_buf - s.y0 * STRIDE;	/* (its rows in the band) */
		banding = 1;
		repaint_draw(s);
		banding = 0;
		fb = scr_fb;
		band_put(band_buf, s);
	}
	if (!r_empty(rep_after)) {
		r = rep_after;
		rep_after = R(0, 0, 0, 0);
		repaint(r);
	}
}

/*
 * Part r of a picture put where drawing goes (fb, stride -- the screen, or
 * a band being composed off it): r's bytes only, its edge bytes' pixels in
 * r only. The picture's rows are pstride bytes, its first the destination's
 * row py, its first byte the destination's byte pbx.
 */
static void pic_put(const u8 *pic, int pstride, int pbx, int py, struct rect r)
{
	int y, bx0 = r.x0 >> 3, bx1 = (r.x1 + 7) >> 3;
	u8 m0 = 0xff >> (r.x0 & 7), m1 = r.x1 & 7 ? (u8)(0xff << (8 - (r.x1 & 7))) : 0xff;

	if (r_empty(r))
		return;
	if (bx1 - bx0 == 1)
		m0 &= m1;
	for (y = r.y0; y < r.y1; y++) {
		u8 *d = fb + y * stride;
		const u8 *b = pic + (y - py) * pstride - pbx;

		d[bx0] = (d[bx0] & ~m0) | (b[bx0] & m0);
		if (bx1 - bx0 > 1) {
			if (bx1 - bx0 > 2)
				memcpy(d + bx0 + 1, b + bx0 + 1, bx1 - bx0 - 2);
			d[bx1 - 1] = (d[bx1 - 1] & ~m1) | (b[bx1 - 1] & m1);
		}
	}
}

/*
 * Off-screen pictures for the desktop's own (built-in) windows, as SDK
 * apps have: draw the window into its picture, then put only the changed
 * part on the screen (pic_put) -- a white fill never shows before its text.
 * A row's bytes are rounded up to even, for fill_rows' fast path.
 */
struct wpic_ctx {
	u8 *fb;
	int stride, surf_w;
	struct rect clip;
};

static int wpic_bytes(int w, int h, int *pstride)
{
	int s = (w + 7) >> 3;

	if (s & 1)
		s++;
	*pstride = s;
	return s * h;
}

static void wpic_begin(struct wpic_ctx *c, u8 *bits, int pstride, int w, int h, struct rect cl)
{
	c->fb = fb;
	c->stride = stride;
	c->surf_w = surf_w;
	c->clip = clip;
	fb = bits;
	stride = pstride;
	surf_w = w;
	clip = r_and(cl, R(0, 0, w, h));
}

static void wpic_end(struct wpic_ctx *c)
{
	fb = c->fb;
	stride = c->stride;
	surf_w = c->surf_w;
	clip = c->clip;
}

/* rows r.y0.. of a band (laid out as the screen's, from its row r.y0) */
static void band_put(const u8 *band, struct rect r)
{
	pic_put(band, STRIDE, 0, r.y0, r);
}

static void repaint_draw(struct rect r)
{
	struct rect left[MAXR], next[MAXR], old = clip;
	int n = 1, m, i, j;

	r = r_and(r, R(0, 0, SW, SH));
	if (r_empty(r))
		return;
	if (open_menu >= 0 || VOL_UP) {
		if (r_empty(rep_pend))
			rep_pend = r;
		else
			rep_pend = R(min(rep_pend.x0, r.x0), min(rep_pend.y0, r.y0),
				     max(rep_pend.x1, r.x1), max(rep_pend.y1, r.y1));
		return;
	}
	ptr_hide_r(r);
	left[0] = r;
	for (i = nwins - 1; i >= 0 && n; i--) {
		struct win *w = wins[i];
		struct rect o = w_outer(w);

		if (w->tile)
			continue;
		for (j = m = 0; j < n; j++) {
			struct rect L = left[j], a = r_and(L, o);
			int y0, y1;

			if (r_empty(a)) {
				next[m++] = L;
				continue;
			}
			if (m + 4 > MAXR)
				break;
			if (!desk_only)
				draw_win_part(w, a);
			y0 = max(L.y0, o.y0);
			y1 = min(L.y1, o.y1);
			if (L.y0 < o.y0)
				next[m++] = R(L.x0, L.y0, L.x1, o.y0);
			if (L.y1 > o.y1)
				next[m++] = R(L.x0, o.y1, L.x1, L.y1);
			if (L.x0 < o.x0)
				next[m++] = R(L.x0, y0, o.x0, y1);
			if (L.x1 > o.x1)
				next[m++] = R(o.x1, y0, L.x1, y1);
		}
		memcpy(left, next, m * sizeof(left[0]));
		n = m;
	}
	for (j = 0; j < n; j++) {
		clip = left[j];
		if (clip.y1 > MBH)
			draw_desktop();
		if (clip.y0 < MBH)
			draw_menubar();
	}
	if (dock_edit)
		dither_over(r, dock_ui_rect());
	else {
		struct win *mw = modal();

		if (mw && (mw->flags & WF_DITHER))
			dither_over(r, w_outer(mw));
	}
	if (dock_visible() || dock_edit) {
		struct win *mw = modal();

		if (dock_edit || !mw || !(mw->flags & WF_DITHER)) {
			clip = r_and(r, dock_ui_rect());
			dock_draw();
		}
	}
	clip = old;
}

/* the title bar (an activation changes it) */
static struct rect w_title(struct win *w)
{
	if ((w->flags & WF_PLAIN) || w_notitle(w))
		return R(0, 0, 0, 0);
	return R(w->x - 1, w->y - TOP, w->x + w->w + 1, w->y);
}

/* where a new window goes: as nanowm's, a step down and right from the
 * last, its content's left on a byte (copies and text are whole bytes) */
static void place(struct win *w)
{
	static int lastx, lasty;
	int width = w->w + 2, height = w->h + TOP + grow_h(w) + 1, x, y;

	x = lastx + 20;
	if (x + width > SW)
		x = 0;
	lastx = x;
	y = lasty + 20;
	if (y + height > SH)
		y = 0;
	if (y < MBH + 6)		/* (a little below the menu bar, not against it) */
		y = MBH + 6;
	lasty = y;
	w->x = ((x + 1 + 4) & ~7);
	w->y = y + TOP;
}

/* centered, as the desktop's dialogs */
static void center(struct win *w)
{
	/* (in the screen below the menu bar: its frame, title bar and all) */
	int outer = TOP + w->h + 1;

	w->x = ((SW - w->w - 2) / 2 + 1 + 4) & ~7;
	w->y = MBH + (SH - MBH - outer) / 2 + TOP;
	if (w->y < MBH + TOP)
		w->y = MBH + TOP;
}

/* (a test script that starts "cascade": windows placed as before they were
 * centered -- its clicks in them were written for that) */
static int cascade_windows;

/* an app's window, new: centered (not on top of one there already: down
 * and right of it) */
static void center_new(struct win *w)
{
	int i, moved = 1, n = 0;

	if (cascade_windows) {
		place(w);
		return;
	}
	center(w);
	while (moved && n++ < 8) {
		moved = 0;
		for (i = 0; i < nwins; i++)
			if (wins[i]->x == w->x && wins[i]->y == w->y && !wins[i]->tile) {
				w->x += 16;
				w->y += 16;
				moved = 1;
			}
	}
	if (w->y + w->h + grow_h(w) > SH)
		w->y = MBH + TOP;
}

static void win_add(struct win *w)
{
	struct win *was = front();

	if (nwins == MAXWIN) {
		if (w->ops->close)
			w->ops->close(w);
		free(w);
		return;
	}
	if (!w->minw)
		w->minw = 80, w->minh = 40;
	wins[nwins++] = w;
	dock_changed();
	if (was)
		repaint(w_title(was));
	repaint(w_outer(w));
}

static int win_index(struct win *w)
{
	int i;

	for (i = 0; i < nwins && wins[i] != w; i++)
		;
	return i;
}

static void win_raise(struct win *w)
{
	struct win *was = front();
	int i = win_index(w);

	if (i == nwins || wins[nwins - 1] == w)
		return;
	memmove(wins + i, wins + i + 1, (nwins - i - 1) * sizeof(wins[0]));
	wins[nwins - 1] = w;
	dock_changed();
	repaint(w_outer(w));
	if (was)
		repaint(w_title(was));
}

/* a window gone, nothing drawn (the caller draws what it uncovered) */
static void win_remove(struct win *w)
{
	int i = win_index(w);

	if (i == nwins)
		return;
	memmove(wins + i, wins + i + 1, (nwins - i - 1) * sizeof(wins[0]));
	nwins--;
	dock_dirty = 1;
	if (w->ops->close)
		w->ops->close(w);
	free(w);
}

static void win_close(struct win *w)
{
	struct rect r = w->tile ? R(0, 0, 0, 0) : w_outer(w);
	int was_dither = (w->flags & WF_DITHER) != 0;
	int i = win_index(w);

	if (i == nwins)
		return;
	memmove(wins + i, wins + i + 1, (nwins - i - 1) * sizeof(wins[0]));
	nwins--;
	if (w->ops->close)
		w->ops->close(w);
	dock_changed();
	if (was_dither)
		repaint(R(0, 0, SW, SH));
	else if (!r_empty(r))
		repaint(r);
	if (front())
		repaint(w_title(front()));
	free(w);
}

/* minimized: into the dock */
static void minimize(struct win *w)
{
	struct rect r;

	if (!can_minimize(w) || w->tile)
		return;
	r = w_outer(w);
	w->tile = 1;
	w->shaded = 0;
	dock_changed();
	dock_peek_now();
	/* (behind the others: the desktop's) */
	repaint(r);
	if (front())
		repaint(w_title(front()));
}

/* WindowShade: keep the title bar, hide the content and grow strip */
static void window_shade_toggle(struct win *w)
{
	struct rect was;
	struct win *oldf;

	if (!can_shade(w) || w->tile)
		return;
	was = w_outer(w);
	oldf = front();
	if (w->shaded) {
		int i = win_index(w);

		w->shaded = 0;
		if (i < nwins) {
			memmove(wins + i, wins + i + 1, (nwins - i - 1) * sizeof(wins[0]));
			wins[nwins - 1] = w;
		}
		dock_changed();
		repaint(w_outer(w));
		if (oldf && oldf != w)
			repaint(w_title(oldf));
	} else {
		w->shaded = 1;
		dock_changed();
		dock_peek_now();
		repaint(was);
		if (front())
			repaint(w_title(front()));
	}
}

static void restore_tile(struct win *w)
{
	int i = win_index(w);

	if (!w->tile)
		return;
	w->tile = 0;
	w->shaded = 0;
	if (i < nwins) {
		memmove(wins + i, wins + i + 1, (nwins - i - 1) * sizeof(wins[0]));
		wins[nwins - 1] = w;
	}
	dock_changed();
	repaint(w_outer(w));
	for (i = 0; i < nwins - 1; i++)
		if (!wins[i]->tile)
			repaint(w_title(wins[i]));
}

/* show a window: unminimize or unshade it, and bring it to the front */
static void win_present(struct win *w)
{
	if (!w)
		return;
	if (w->tile)
		restore_tile(w);
	else if (w->shaded)
		window_shade_toggle(w);
	else
		win_raise(w);
}

/* an app's window already open: raise it (or restore its tile) */
static int builtin_activate(const char *name)
{
	int i;

	for (i = nwins - 1; i >= 0; i--) {
		struct win *w = wins[i];

		if ((w->ops->app && !strcasecmp(w->ops->app, name)) ||
		    (w->ops == &term_ops && !strcasecmp(name, "NugTerm"))) {
			win_present(w);
			return 1;
		}
	}
	return 0;
}

static void run_builtin_app(const struct app *a)
{
	if (!a->multi && builtin_activate(a->name))
		return;
	a->run();
}

/* r, less what's in n: drawn again (up to four pieces) */
static void repaint_minus(struct rect r, struct rect n)
{
	struct rect a = r_and(r, n);

	if (r_empty(a)) {
		repaint(r);
		return;
	}
	if (r.y0 < a.y0)
		repaint(R(r.x0, r.y0, r.x1, a.y0));
	if (a.y1 < r.y1)
		repaint(R(r.x0, a.y1, r.x1, r.y1));
	if (r.x0 < a.x0)
		repaint(R(r.x0, a.y0, a.x0, a.y1));
	if (a.x1 < r.x1)
		repaint(R(a.x1, a.y0, r.x1, a.y1));
}

static int w_clear(struct win *w);

/*
 * A window to x, y (its content's corner; x on a byte, as it was). In
 * front and showing whole, before and after, its pixels are copied there
 * (whole bytes: x moves by 8s) and only what it uncovered is drawn again,
 * and the bits of bytes beside it the copy brought along. Drawing all of
 * it again took the Lisa a long time.
 */
static int glass_win(struct win *w);

static void move_window(struct win *w, int x, int y)
{
	struct rect was = w_outer(w), now;
	int dx = x - w->x, dy = y - w->y, row, b0, b1, ok_;

	ok_ = w == front() && w_clear(w) && was.x0 >= 0 && was.x1 <= SW && was.y0 >= MBH &&
	      was.y1 <= SH && !(dx & 7) && !glass_win(w);
	w->x = x;
	w->y = y;
	now = w_outer(w);
	if (ok_ && dock_occludes(now))
		ok_ = 0;
	/* (moved down past the screen's bottom: the rows that land on it) */
	if (!ok_ || now.x0 < 0 || now.x1 > SW || now.y0 < MBH) {
		/* (the window once, then what it uncovered: each drawn once) */
		repaint(now);
		repaint_minus(was, now);
		if (w->ops->moved)
			w->ops->moved(w);
		return;
	}
	ptr_hide_r(R(min(was.x0, now.x0), min(was.y0, now.y0), max(was.x1, now.x1),
		     min(SH, max(was.y1, now.y1))));
	b0 = was.x0 >> 3;
	b1 = (was.x1 + 7) >> 3;
	if (dy > 0) {
		for (row = min(was.y1, SH - dy) - 1; row >= was.y0; row--)
			memmove(fb + (row + dy) * STRIDE + b0 + dx / 8, fb + row * STRIDE + b0, b1 - b0);
	} else
		for (row = was.y0; row < was.y1; row++)
			memmove(fb + (row + dy) * STRIDE + b0 + dx / 8, fb + row * STRIDE + b0, b1 - b0);
	repaint_minus(was, now);
	/* (the bytes either side: what was beside it came too) */
	repaint(R(now.x0 & ~7, now.y0, now.x0, now.y1));
	repaint(R(now.x1, now.y0, (now.x1 + 7) & ~7, now.y1));
	if (w->ops->moved)
		w->ops->moved(w);
}

/* a menu open, or an outline up: drawing waits */
static struct win *dragging, *sizing;

static int quiet(void)
{
	return open_menu >= 0 || VOL_UP || dragging || sizing || dock_edit;
}

/* a window's content again (an app's, as it changes) */
static void win_redraw(struct win *w)
{
	if (quiet() || w->tile || w->shaded)
		return;
	repaint(w_content(w));
}

/* part of a window drawn again: r in its content's terms */
static void win_redraw_r(struct win *w, struct rect r)
{
	if (quiet() || w->tile || w->shaded)
		return;
	repaint(r_and(R(w->x + r.x0, w->y + r.y0, w->x + r.x1, w->y + r.y1), w_content(w)));
}

/*
 * A live window's picture, as it changes (NugMon's):
 * drawn straight over what's there, only the parts that change, when
 * nothing's in front of it (live_update tells its drawing so); else
 * through repaint.
 */
static int live_update;

static int w_clear(struct win *w);

/* a live window's change, others partly over it: only the parts that show
 * (through repaint, the windows over it were drawn again too -- an app's,
 * with no picture kept here, white and then its own drawing, each time
 * NugMon looked) -- r less the windows from i on (those in front of it) */
static void win_pieces(struct win *w, struct rect r, int i)
{
	struct rect o, old = clip;

	for (; i < nwins; i++) {
		if (wins[i]->tile)
			continue;
		o = w_outer(wins[i]);
		if (r_empty(r_and(r, o)))
			continue;
		if (o.y0 > r.y0)
			win_pieces(w, R(r.x0, r.y0, r.x1, o.y0), i + 1);
		if (o.y1 < r.y1)
			win_pieces(w, R(r.x0, o.y1, r.x1, r.y1), i + 1);
		if (o.x0 > r.x0)
			win_pieces(w, R(r.x0, max(r.y0, o.y0), o.x0, min(r.y1, o.y1)), i + 1);
		if (o.x1 < r.x1)
			win_pieces(w, R(o.x1, max(r.y0, o.y0), r.x1, min(r.y1, o.y1)), i + 1);
		return;
	}
	if (r_empty(r))
		return;
	ptr_hide_r(r);
	clip = r;
	live_update = 1;
	w->ops->draw(w, r);
	live_update = 0;
	clip = old;
}

static void live_redraw(struct win *w)
{
	struct rect r, old = clip;

	if (quiet() || saver_on || w->tile || w->shaded)
		return;
	if (!w_clear(w)) {		/* (the parts that show: not the windows
					 * over it drawn again) */
		int i;

		for (i = 0; i < nwins && wins[i] != w; i++)
			;
		if (i < nwins) {
			struct rect c = w_content(w);

			if (c.x0 < 0)
				c.x0 = 0;
			if (c.y0 < MBH)
				c.y0 = MBH;
			if (c.x1 > SW)
				c.x1 = SW;
			if (c.y1 > SH)
				c.y1 = SH;
			win_pieces(w, c, i + 1);
			return;
		}
	}
	if (!w_clear(w)) {
		win_redraw(w);
		return;
	}
	r = w_content(w);
	ptr_hide_r(r);
	clip = r;
	live_update = 1;
	w->ops->draw(w, r);
	live_update = 0;
	clip = old;
}

static struct win *new_win(int w, int h, const char *title, const struct win_ops *ops)
{
	static unsigned win_seq;
	struct win *n = calloc(1, sizeof(*n));

	if (!n)
		return NULL;
	n->seq = ++win_seq;
	n->w = w;
	n->h = h;
	strncpy(n->title, title, sizeof(n->title) - 1);
	n->ops = ops;
	n->icon = app_icon(title);
	if (n->icon < 0)
		n->icon = I_COUNT + WMI_GENERIC;
	return n;
}

static void plain_close(struct win *w)
{
	free(w->data);
}

/* ---- the outline: dragging and sizing, as the Mac's ---- */

/*
 * A 1-pixel rectangle inverted through the desktop's gray: solid over the
 * desktop, dotted over a window. Drawn twice, it's gone.
 */
static void outline(int x, int y, int w, int h)
{
	int x2 = x + w - 1, y2 = y + h - 1, yy;
	struct rect old = clip;

	if (w <= 0 || h <= 0)
		return;
	ptr_hide_r(R(x, y, x + w, y + h));
	clip = R(0, 0, SW, SH);
	for (yy = max(y, 0); yy <= y2 && yy < SH; yy++) {
		u8 pat = (yy & 1) ? 0x55 : 0xAA;

		if (yy == y || yy == y2) {
			int xx;

			for (xx = max(x, 0); xx <= x2 && xx < SW; xx++)
				if (pat & (0x80 >> (xx & 7)))
					fb[yy * STRIDE + (xx >> 3)] ^= 0x80 >> (xx & 7);
		} else {
			if (x >= 0 && x < SW)
				fb[yy * STRIDE + (x >> 3)] ^= pat & (0x80 >> (x & 7));
			if (x2 != x && x2 >= 0 && x2 < SW)
				fb[yy * STRIDE + (x2 >> 3)] ^= pat & (0x80 >> (x2 & 7));
		}
	}
	clip = old;
}

/* ---- the Wait box (the Lisa's): a black triangle, point down ---- */

#define WAIT_W	300
#define WAIT_H	72

static void wait_box(const char *msg)
{
	int bx = (SW - WAIT_W) / 2, by = (SH - WAIT_H) / 2, y, tw = 60, th = 50;
	int tx = bx + 16, ty = by + (WAIT_H - th) / 2;
	struct rect old = clip;

	ptr_hide();
	clip = R(0, 0, SW, SH);
	fill(bx, by, bx + WAIT_W, by + WAIT_H, WHITE);
	rect(bx, by, WAIT_W, WAIT_H, BLACK);
	rect(bx + 3, by + 3, WAIT_W - 6, WAIT_H - 6, BLACK);
	rect(bx + 4, by + 4, WAIT_W - 8, WAIT_H - 8, BLACK);
	for (y = 0; y < th; y++) {
		int half = (tw / 2) * (th - 1 - y) / (th - 1);

		fill(tx + tw / 2 - half, ty + y, min(tx + tw / 2 + half + 1, tx + tw), ty + y + 1, BLACK);
	}
	text(tx + (tw - str_w("Wait")) / 2, ty + 3, "Wait", WHITE);
	text(tx + tw + 20, by + (WAIT_H - font_h) / 2, msg, BLACK);
	clip = old;
}

/* ---- alerts: a message, and a button or two ---- */

#define BW	76
#define BH	20
#define ALERT_LINES	5

struct alert {
	char msg[ALERT_LINES][48];
	int lines;
	const char *b0, *b1;	/* b1: the action (the default), b0 Cancel */
	int held;		/* the button held down + 1 */
	int bw;			/* its buttons' width: BW, or the longer label's */
	void (*done)(int yes);
};

static int alert_bx(struct win *w, int i)
{
	int bw = ((struct alert *)w->data)->bw;

	return w->x + (i == 0 ? w->w - 16 - bw : w->w - 16 - 2 * bw - 12);
}

static void alert_draw(struct win *w, struct rect r)
{
	struct alert *a = w->data;
	int i, nb = a->b1 ? 2 : 1, by = w->y + w->h - 30;

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	for (i = 0; i < a->lines; i++)
		text(w->x + 16, w->y + 14 + i * (font_h + 2), a->msg[i], BLACK);
	for (i = 0; i < nb; i++) {
		const char *t = i ? a->b0 : (a->b1 ? a->b1 : a->b0);
		int bx = alert_bx(w, i), bw = a->bw;

		rect(bx, by, bw, BH, BLACK);
		if (i == 0)
			rect(bx - 2, by - 2, bw + 4, BH + 4, BLACK);
		text(bx + (bw - str_w(t)) / 2, by + (BH - font_h) / 2, t, BLACK);
		if (a->held == i + 1)
			fill(bx, by, bx + bw, by + BH, INVERT);
	}
}

static int alert_hit(struct win *w, int x, int y)
{
	struct alert *a = w->data;
	int i, nb = a->b1 ? 2 : 1, by = w->h - 30;

	for (i = 0; i < nb; i++) {
		int bx = alert_bx(w, i) - w->x;

		if (x >= bx && x < bx + a->bw && y >= by && y < by + BH)
			return i + 1;
	}
	return 0;
}

static void alert_finish(struct win *w, int chosen)
{
	struct alert *a = w->data;
	void (*done)(int) = a->done;
	int yes = a->b1 && chosen == 0;

	win_close(w);
	if (done)
		done(yes);
}

static void alert_click(struct win *w, int x, int y, int dbl)
{
	struct alert *a = w->data;

	a->held = alert_hit(w, x, y);
	if (a->held)		/* (the button only) */
		win_redraw_r(w, R(alert_bx(w, a->held - 1) - w->x - 4, w->h - 34,
				  alert_bx(w, a->held - 1) - w->x + a->bw + 4, w->h - 26 + BH));
}

static void alert_up(struct win *w, int x, int y)
{
	struct alert *a = w->data;
	int h = a->held;

	if (!h)
		return;
	a->held = 0;
	if (alert_hit(w, x - w->x, y - w->y) == h)
		alert_finish(w, h - 1);
	else
		win_redraw_r(w, R(alert_bx(w, h - 1) - w->x - 4, w->h - 34,
				  alert_bx(w, h - 1) - w->x + a->bw + 4, w->h - 26 + BH));
}

static void alert_key(struct win *w, const char *s, int n)
{
	struct alert *a = w->data;

	if (n == 1 && (s[0] == '\r' || s[0] == '\n'))
		alert_finish(w, 0);
	else if (n == 1 && s[0] == 033)
		alert_finish(w, a->b1 ? 1 : 0);
}

static void alert_close(struct win *w)
{
	free(w->data);
}

static const struct win_ops alert_ops = { alert_draw, alert_key, alert_close, alert_click,
					  NULL, NULL, alert_up };

/* msg: lines at '\n'; b1 NULL: only b0 (OK) */
static void alert(const char *msg, const char *b0, const char *b1, void (*done)(int yes))
{
	struct alert *a = calloc(1, sizeof(*a));
	struct win *w;
	int W = 360, H = 110, i;

	if (!a)
		return;
	while (*msg && a->lines < ALERT_LINES) {
		int n = strcspn(msg, "\n");

		if (n > 47) {		/* (too long: at the last space that fits) */
			n = 47;
			while (n > 20 && msg[n] != ' ')
				n--;
			if (msg[n] != ' ')
				n = 47;
		}
		memcpy(a->msg[a->lines], msg, n);
		if (msg[n] == ' ')
			n++;
		if (str_w(a->msg[a->lines]) + 32 > W)
			W = str_w(a->msg[a->lines]) + 32;
		a->lines++;
		msg += n;
		if (*msg == '\n')
			msg++;
	}
	if (W > SW - 12)
		W = SW - 12;
	i = 14 + a->lines * (font_h + 2) + 46;
	if (i > H)
		H = i;
	a->b0 = b0;
	a->b1 = b1;
	a->done = done;
	a->bw = max(BW, max(str_w(b0), b1 ? str_w(b1) : 0) + 20);	/* ("Empty Trash": wider) */
	W = max(W, 2 * a->bw + 44);
	w = new_win(W, H, "", &alert_ops);
	if (!w) {
		free(a);
		return;
	}
	w->data = a;
	w->flags = WF_NOMOVE | WF_MODAL;
	center(w);
	win_add(w);
}

/* ---- NugTerm: the shell on a pty, a few VT100 codes ---- */

/*
 * What's scrolled off the top is kept (8 KB a window, some 300 lines) and
 * shown again with the scroll bar at the right. With a menu bar (NT_MORE:
 * not the single disk's) also: a selection (drag, or a double click for a
 * word) to copy, Select All, Save Text As (with NugEdit's dialog), Clear
 * Screen, Clear Scrollback, Reset, window sizes, and three settings kept
 * with the desktop's: the bell's beep, the cursor's shape, and a key typed
 * going back to the bottom.
 */
#define TCOLS	110
#define TROWS	28
#define TSBW	16		/* the scroll bar */
#define TTABH	20		/* tab bar height */
#define NTABS	4		/* max tabs per NugTerm window */
#define SBSIZE	8192		/* the scrollback: lines as [len][chars][len] */
#define SBM	(SBSIZE - 1)
#ifdef APPMENUS
#define NT_MORE	1
#endif

struct term;
struct tgroup {
	struct term *tabs[NTABS];
	int ntabs, cur, next_id;
};

struct term {
	struct tgroup *grp;		/* shared tab group */
	char label[12];			/* tab label ("Shell 1", ...) */
	int fd;				/* the pty's master */
	pid_t pid;
	int cols, rows;
	int cx, cy;			/* the cursor */
	int esc, par[4], npar;		/* in an escape sequence */
	int dirty0, dirty1;		/* screen rows to draw again */
	int d0, d1;			/* and rows of the window's */
#ifdef APPDISK
	char run[64];			/* a ProFile program's copy: deleted with it */
#endif
	u8 *sb;				/* the scrollback (NULL: none) */
	int sb_tail, sb_used, nsb;	/* its oldest line, bytes, lines */
	unsigned long sb_total;		/* lines ever put in it */
	int view;			/* lines scrolled back (0: the screen) */
	u8 attr;			/* (ANSI's now: 1 bold, 2 a color -- a cell's bit 7) */
	int thumb_drawn;		/* (-1: none, -2: not drawn yet) */
	int sb_held, thumb_drag, thumb_dy;
	long long held_at;
#ifdef NT_MORE
	unsigned long anchor, cur;	/* the selection: line * 128 + column */
	int sel_on, sel_drag, words, serial;
#endif
	char cell[TROWS][TCOLS];
	char drawn[TROWS][TCOLS];	/* last drawn cells at view == 0 */
	int drawn_ok, drawn_cx, drawn_cy;
	long long hold_until;		/* coalesce redraw briefly after CSI J */
};

/* the settings: beep at the bell, an underline for the cursor, a key typed
 * goes back to the bottom; white on black (else black on white), and bold
 * and colored text shown bold; the desktop seen through it (frow_glass) */
static u8 nt_bell = 1, nt_under, nt_jump = 1, nt_dark = 1, nt_bold = 1, nt_glass;
static u8 nt_cache_on_quit = 1, nt_def_size;
static int nt_cfg_loaded;

static void nt_cache_write(char c)
{
	int fd = open("/proc/nugget_text_cache", O_WRONLY);
	if (fd >= 0) {
		write(fd, &c, 1);
		close(fd);
	}
}

static void nt_settings_load(void)
{
	char buf[1024], *p, *e;
	int fd, n;

	nt_cfg_loaded = 1;
	fd = open("/root/.config/nugterm/settings", O_RDONLY);
	if (fd < 0)
		return;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return;
	buf[n] = 0;
	for (p = buf; *p; p = e) {
		e = p;
		while (*e && *e != '\n' && *e != '\r')
			e++;
		while (*e == '\n' || *e == '\r')
			*e++ = 0;
		if (!strncmp(p, "dark=", 5)) nt_dark = atoi(p + 5) != 0;
		else if (!strncmp(p, "bold=", 5)) nt_bold = atoi(p + 5) != 0;
		else if (!strncmp(p, "under=", 6)) nt_under = atoi(p + 6) != 0;
		else if (!strncmp(p, "bell=", 5)) nt_bell = atoi(p + 5) != 0;
		else if (!strncmp(p, "jump=", 5)) nt_jump = atoi(p + 5) != 0;
		else if (!strncmp(p, "size=", 5)) {
			int s = atoi(p + 5);
			if (s >= 0 && s <= 2) nt_def_size = (u8)s;
		} else if (!strncmp(p, "cache=", 6)) nt_cache_on_quit = atoi(p + 6) != 0;
	}
	nt_cache_write(nt_cache_on_quit ? '1' : '0');
}
#ifdef NT_MORE
static int nt_serial;
#endif

#ifdef APPDISK
static const char *term_run;		/* (new_terminal_cmd's next one's) */
#endif

/* ---- the scrollback ---- */

/* line i's offset (0: the oldest), from whichever end is nearer */
static int sb_off(struct term *t, int i)
{
	int o, k;

	if (i < t->nsb / 2) {
		for (o = t->sb_tail, k = 0; k < i; k++)
			o = (o + t->sb[o] + 2) & SBM;
		return o;
	}
	o = (t->sb_tail + t->sb_used) & SBM;
	for (k = t->nsb; k > i; k--)
		o = (o - t->sb[(o - 1) & SBM] - 2) & SBM;
	return o;
}

/* a row going off the top, kept: the lines dropped to make room */
static int sb_push(struct term *t, const char *row)
{
	int n, o, k, gone = 0;

	if (!t->sb)
		return 0;
	for (n = t->cols; n > 0 && row[n - 1] == ' '; n--)
		;
	while (SBSIZE - t->sb_used < n + 2 && t->nsb) {
		k = t->sb[t->sb_tail] + 2;
		t->sb_tail = (t->sb_tail + k) & SBM;
		t->sb_used -= k;
		t->nsb--;
		gone++;
	}
	o = (t->sb_tail + t->sb_used) & SBM;
	t->sb[o] = n;
	for (k = 0; k < n; k++)
		t->sb[(o + 1 + k) & SBM] = row[k];
	t->sb[(o + 1 + n) & SBM] = n;
	t->sb_used += n + 2;
	t->nsb++;
	t->sb_total++;
	return gone;
}

/* line L (counted since the start) into out, t->cols wide: its length
 * without the blanks at the end, or -1 if it's gone */
/* (a line's text as text: not bold, a blank kept for what wasn't ASCII) */
static void t_plain(char *b, int n)
{
	for (; n > 0; n--, b++)
		if ((*b &= 0x7f) == 0x7f)
			*b = '?';
}

static int t_line(struct term *t, unsigned long L, char *out)
{
	unsigned long base = t->sb_total - t->nsb;
	int n, k, o;

	memset(out, ' ', TCOLS);
	if (L >= t->sb_total) {
		if (L - t->sb_total >= (unsigned long)t->rows)
			return -1;
		memcpy(out, t->cell[L - t->sb_total], t->cols);
		for (n = t->cols; n > 0 && out[n - 1] == ' '; n--)
			;
		return n;
	}
	if (L < base)
		return -1;
	o = sb_off(t, L - base);
	n = t->sb[o];
	for (k = 0; k < n && k < TCOLS; k++)
		out[k] = t->sb[(o + 1 + k) & SBM];
	return n;
}

/* the line shown in the window's row d */
static unsigned long d_line(struct term *t, int d)
{
	return t->sb_total - t->view + d;
}

static void term_dirty(struct term *t, int row)
{
	if (row < t->dirty0)
		t->dirty0 = row;
	if (row + 1 > t->dirty1)
		t->dirty1 = row + 1;
}

/* rows of the window's (not the screen's), to draw again */
static void d_dirty(struct term *t, int d0, int d1)
{
	d0 = max(d0, 0);
	d1 = min(d1, t->rows);
	if (d0 >= d1)
		return;
	t->d0 = min(t->d0, d0);
	t->d1 = max(t->d1, d1);
}

#ifdef NT_MORE
/* the selection's columns in line L: [*c0, *c1), or 0 */
static int sel_cols(struct term *t, unsigned long L, int *c0, int *c1)
{
	unsigned long a = min(t->anchor, t->cur), b = max(t->anchor, t->cur);

	if (!t->sel_on || L < a / 128 || L > b / 128)
		return 0;
	*c0 = L == a / 128 ? (int)(a % 128) : 0;
	*c1 = L == b / 128 ? (int)(b % 128) : TCOLS;
	return *c0 < *c1;
}

/* the selection's lines, to draw again */
static void sel_dirty(struct term *t)
{
	unsigned long a = min(t->anchor, t->cur) / 128, b = max(t->anchor, t->cur) / 128,
		      top = d_line(t, 0);

	if (b + 1 <= top || a >= top + t->rows)
		return;
	d_dirty(t, a < top ? 0 : (int)(a - top), (int)(b + 1 - top));
}

static void sel_clear(struct term *t)
{
	if (!t->sel_on)
		return;
	sel_dirty(t);
	t->sel_on = 0;
}
#endif

/* ---- drawing ---- */

/* the scroll bar's thumb: its top (window-relative), or -1 */
static int t_thumb(struct win *w)
{
	struct term *t = w->data;
	int track = (w->h - TTABH) - 2 * TSBW;

	if (!t->nsb || track <= TSBW)
		return -1;
	return TTABH + TSBW + (int)((long)(track - TSBW) * (t->nsb - t->view) / t->nsb);
}

static int term_tab_w(struct win *w, int ntabs)
{
	int avail = w->w - 8 - 18;
	int tw = ntabs > 0 ? avail / ntabs : 80;
	if (tw < 48) tw = 48;
	if (tw > 110) tw = 110;
	return tw;
}

static void term_tabbar_draw(struct win *w)
{
	struct term *t = w->data;
	struct tgroup *g = t->grp;
	int ntabs = g ? g->ntabs : 1;
	int cur = g ? g->cur : 0;
	int tw = term_tab_w(w, ntabs);
	int x = w->x + 4, y = w->y, i;

	fill(w->x, y, w->x + w->w, y + TTABH, GRAY);
	fill(w->x, y + TTABH - 1, w->x + w->w, y + TTABH, BLACK);
	for (i = 0; i < ntabs; i++) {
		int tx = x + i * tw;
		int act = (i == cur);
		const char *lbl = (g && g->tabs[i]) ? g->tabs[i]->label : "Shell";
		int ty = y + (TTABH - font_h) / 2;

		fill(tx, y + 2, tx + tw - 1, y + TTABH - (act ? 0 : 1), act ? WHITE : GRAY);
		fill(tx, y + 2, tx + tw - 1, y + 3, BLACK);
		fill(tx, y + 2, tx + 1, y + TTABH, BLACK);
		fill(tx + tw - 2, y + 2, tx + tw - 1, y + TTABH, BLACK);
		if (act)
			fill(tx + 1, y + TTABH - 1, tx + tw - 2, y + TTABH, WHITE);
		text(tx + 6, ty, lbl, BLACK);
		if (ntabs > 1) {
			int cx = tx + tw - 12, cy = y + TTABH / 2;
			fill(cx - 2, cy - 2, cx + 3, cy - 1, BLACK);
			fill(cx - 1, cy - 1, cx + 2, cy + 2, BLACK);
			fill(cx - 2, cy + 2, cx + 3, cy + 3, BLACK);
		}
	}
	/* '+' button */
	{
		int px = x + ntabs * tw + 2;
		int py = y + 3;
		int col = ntabs < NTABS ? BLACK : GRAY;
		fill(px, py, px + 15, py + 14, WHITE);
		rect(px, py, 15, 14, col);
		fill(px + 4, py + 6, px + 11, py + 8, col);
		fill(px + 6, py + 4, px + 8, py + 10, col);
	}
}

static void term_bar(struct win *w)
{
	struct term *t = w->data;
	int x = w->x + w->w - TSBW, y = w->y + TTABH, h = w->h - TTABH, i, ty = t_thumb(w);

	fill(x, y, x + TSBW, y + h, WHITE);
	fill(x, y, x + 1, y + h, BLACK);
	fill(x, y + TSBW - 1, x + TSBW, y + TSBW, BLACK);
	fill(x, y + h - TSBW, x + TSBW, y + h - TSBW + 1, BLACK);
	for (i = 0; i < 5; i++) {		/* the arrows */
		fill(x + 8 - i, y + 4 + i, x + 9 + i, y + 5 + i, BLACK);
		fill(x + 8 - i, y + h - 5 - i, x + 9 + i, y + h - 4 - i, BLACK);
	}
	if (ty >= 0) {
		int aty = w->y + ty;
		fill(x + 1, y + TSBW, x + TSBW, y + h - TSBW, GRAY);
		fill(x + 1, aty, x + TSBW, aty + TSBW, WHITE);
		rect(x, aty, TSBW, TSBW, BLACK);
	}
	t->thumb_drawn = ty;
}

/* the window's row d, columns c0 to c1 */
static void term_row(struct win *w, int d, int c0, int c1)
{
	struct term *t = w->data;
	unsigned long L = d_line(t, d);
	char buf[TCOLS];
	int y = w->y + TTABH + d * FH, s0 = 0, s1 = 0, cur = -1, c, k;

	t_line(t, L, buf);
	if (L == t->sb_total + t->cy)
		cur = t->cx;
#ifdef NT_MORE
	if (!sel_cols(t, L, &s0, &s1))
		s0 = s1 = 0;
#endif
	for (c = c0, k = 0; c < c1; c++)	/* (bold cells: shown so, or not) */
		if (buf[c] & 0x80) {
			if (!nt_bold)
				buf[c] &= 0x7f;
			k = 1;
		}
	frow_bold = k && nt_bold;
	/* runs of cells alike: inverted (selected, or the block cursor) or not */
	for (c = c0; c < c1; c = k) {
		int inv = (c >= s0 && c < s1) ^ (c == cur && !nt_under);

		for (k = c + 1; k < c1 && ((k >= s0 && k < s1) ^ (k == cur && !nt_under)) == inv &&
		     k != cur; k++)
			;
		if (c == cur)
			k = c + 1;
		frow_glass = nt_glass && !inv ? (nt_dark ? 1 : 2) : 0;	/* (selected, the
								 * cursor: solid) */
		frow(w->x + c * FW, y, buf + c, k - c, inv ^ nt_dark);
		frow_glass = 0;
		if (c == cur && nt_under)
			fill(w->x + c * FW, y + FH - 2, w->x + c * FW + FW, y + FH - 1,
			     (c >= s0 && c < s1) ^ nt_dark ? WHITE : BLACK);
	}
	frow_bold = 0;
}

static void term_draw(struct win *w, struct rect r)
{
	struct term *t = w->data;
	int tx1 = w->x + w->w - TSBW;
	int ty0 = w->y + TTABH;
	int row0 = max(0, (r.y0 - ty0) / FH), row1 = min(t->rows, (r.y1 - ty0 + FH - 1) / FH);
	int col0 = max(0, (r.x0 - w->x) / FW), col1 = min(t->cols, (r.x1 - w->x + FW - 1) / FW);
	int row;

	if (r.y0 < ty0)
		term_tabbar_draw(w);
	for (row = row0; row < row1; row++)
		term_row(w, row, col0, col1);
	if (t->view == 0 && !t->sel_on) {
		if (t->drawn_ok) {
			for (row = row0; row < row1; row++)
				memcpy(&t->drawn[row][col0], &t->cell[row][col0], col1 - col0);
			if (t->cy >= row0 && t->cy < row1 && t->cx >= col0 && t->cx < col1) {
				t->drawn_cx = t->cx;
				t->drawn_cy = t->cy;
			}
		} else if (row0 == 0 && row1 == t->rows && col0 == 0 && col1 == t->cols) {
			for (row = 0; row < t->rows; row++)
				memcpy(t->drawn[row], t->cell[row], t->cols);
			t->drawn_cx = t->cx;
			t->drawn_cy = t->cy;
			t->drawn_ok = 1;
		}
	} else {
		t->drawn_ok = 0;
	}
	/* what's past the cells */
	if (nt_glass) {
		glass_fill(w->x + t->cols * FW, max(r.y0, ty0), min(r.x1, tx1), r.y1, nt_dark);
		glass_fill(r.x0, ty0 + t->rows * FH, min(r.x1, tx1), r.y1, nt_dark);
	} else {
		fill(w->x + t->cols * FW, max(r.y0, ty0), min(r.x1, tx1), r.y1, nt_dark ? BLACK : WHITE);
		fill(r.x0, ty0 + t->rows * FH, min(r.x1, tx1), r.y1, nt_dark ? BLACK : WHITE);
	}
	if (r.x1 > tx1 && r.y1 > ty0)
		term_bar(w);
}

/* is all of the window's content showing (none in front of it)? */
static int w_clear(struct win *w)
{
	struct rect c = w_content(w);
	int i;

	if (w->tile || w->shaded || c.x0 < 0 || c.y0 < MBH || c.x1 > SW || c.y1 > SH ||
	    dock_occludes(c))
		return 0;
	for (i = win_index(w) + 1; i < nwins; i++)
		if (!wins[i]->tile && !r_empty(r_and(c, w_outer(wins[i]))))
			return 0;
	return 1;
}

/* r drawn: straight onto the screen if nothing's in front, else repaint */
static void term_put_r(struct win *w, struct rect r)
{
	if (saver_on || w->tile || w->shaded)
		return;
	if (w_clear(w) && !nt_glass) {	/* (seen through: drawn aside, put at once --
					 * all of it again each scroll, not seen wiped) */
		struct rect old = clip;

		ptr_hide_r(r);
		clip = r;
		term_draw(w, clip);
		clip = old;
	} else
		repaint(r);
}

/* what changed, drawn */
static void term_flush(struct win *w)
{
	struct term *t = w->data;
	int d0 = t->d0, d1 = t->d1;

	if (quiet() || w->tile || w->shaded)
		return;
	if (t->hold_until) {
		if (now_ms() < t->hold_until)
			return;
		t->hold_until = 0;
	}
	if (t->dirty0 < t->dirty1) {
		d0 = min(d0, t->dirty0 + t->view);
		d1 = max(d1, min(t->dirty1 + t->view, t->rows));
	}
	if (nt_glass && d1 - d0 > 3) {	/* (seen through, scrolled: all of it again --
					 * not more than once a second while the lines
					 * come; the rest of them, after) */
		long long now = now_ms();

		if (now - glass_at < 1000) {	/* (each ~0.9 s in MAME: once a second) */
			glass_due = 1;
			return;
		}
		glass_at = now;
	}
	t->dirty0 = t->d0 = TROWS;
	t->dirty1 = t->d1 = 0;
	if (d0 < d1) {
		if (t->drawn_ok && t->view == 0 && !t->sel_on &&
		    !saver_on && w_clear(w) && !nt_glass) {
			struct rect old = clip;
			int row, cur_moved = (t->cx != t->drawn_cx || t->cy != t->drawn_cy);

			/* Ensure old cursor row is also checked if cursor moved outside [d0, d1) */
			if (cur_moved && t->drawn_cy >= 0 && t->drawn_cy < t->rows) {
				if (t->drawn_cy < d0) d0 = t->drawn_cy;
				if (t->drawn_cy + 1 > d1) d1 = t->drawn_cy + 1;
			}
			for (row = d0; row < d1; row++) {
				int c, c0 = t->cols, c1 = 0;
				int has_cur = cur_moved && (row == t->cy || row == t->drawn_cy);

				if (!has_cur && memcmp(t->cell[row], t->drawn[row], t->cols) == 0)
					continue;
				for (c = 0; c < t->cols; c++) {
					if (t->cell[row][c] != t->drawn[row][c] ||
					    (has_cur && ((row == t->cy && c == t->cx) ||
							 (row == t->drawn_cy && c == t->drawn_cx)))) {
						if (c < c0) c0 = c;
						c1 = c + 1;
					}
				}
				if (c0 < c1) {
					struct rect rr = R(w->x + c0 * FW, w->y + TTABH + row * FH,
							   w->x + c1 * FW,
							   min(w->y + TTABH + (row + 1) * FH, w->y + w->h));
					ptr_hide_r(rr);
					clip = rr;
					term_row(w, row, c0, c1);
					memcpy(&t->drawn[row][c0], &t->cell[row][c0], c1 - c0);
				}
			}
			clip = old;
			t->drawn_cx = t->cx;
			t->drawn_cy = t->cy;
		} else {
			term_put_r(w, R(w->x, w->y + TTABH + d0 * FH, w->x + w->w - TSBW,
					w->y + min(TTABH + d1 * FH, w->h)));
		}
	}
	if (t_thumb(w) != t->thumb_drawn)
		term_put_r(w, R(w->x + w->w - TSBW, w->y + TTABH, w->x + w->w, w->y + w->h));
}

/* the window's rows moved by k (k > 0: down), the pixels, if all of it
 * shows; else 0 */
static int term_shift(struct win *w, int k)
{
	struct term *t = w->data;
	int bytes = (t->cols * FW + 7) / 8, n = t->rows - abs(k), y;
	int ty0 = w->y + TTABH;
	u8 *base = fb + (w->x >> 3);

	if (quiet() || !w_clear(w) || n <= 0 || TTABH + t->rows * FH > w->h || nt_glass ||
	    (t->grp && t->grp->tabs[t->grp->cur] != t))
		return 0;		/* (seen through: drawn again, the desktop stays) */
	ptr_hide_r(w_content(w));
	if (k > 0)
		for (y = ty0 + t->rows * FH - 1; y >= ty0 + k * FH; y--)
			memcpy(base + y * STRIDE, base + (y - k * FH) * STRIDE, bytes);
	else
		for (y = ty0; y < ty0 + n * FH; y++)
			memcpy(base + y * STRIDE, base + (y - k * FH) * STRIDE, bytes);
	/* (a byte cut by the scroll bar's edge: it, again) */
	if (t->cols * FW + 8 > w->w - TSBW)
		t->thumb_drawn = -2;
	if (t->drawn_ok) {
		if (k == -1) {
			int r;

			for (r = 0; r < t->rows - 1; r++)
				memcpy(t->drawn[r], t->drawn[r + 1], t->cols);
			memset(t->drawn[t->rows - 1], 0xff, t->cols);
			if (t->drawn_cy > 0)
				t->drawn_cy--;
		} else {
			t->drawn_ok = 0;
		}
	}
	return 1;
}

/* the view at v lines back */
static void term_view_to(struct win *w, int v)
{
	struct term *t = w->data;
	int k;

	v = max(0, min(v, t->nsb));
	k = v - t->view;
	if (!k)
		return;
	t->view = v;
	if (abs(k) < t->rows && term_shift(w, k)) {
		if (k > 0)
			d_dirty(t, 0, k);
		else
			d_dirty(t, t->rows + k, t->rows);
	} else
		d_dirty(t, 0, t->rows);
	/* (the cursor's row: it moved with the rest, or showed it there) */
	d_dirty(t, t->cy + t->view, t->cy + t->view + 1);
	d_dirty(t, t->cy + t->view - k, t->cy + t->view - k + 1);
	term_flush(w);
}

static void term_scroll(struct win *w)
{
	struct term *t = w->data;
	int r, gone;

#ifdef NT_MORE
	/* (lines that go out of the scrollback, selected: not any more) */
	if (t->sel_on && t->nsb && min(t->anchor, t->cur) / 128 < t->sb_total - t->nsb + 1)
		sel_clear(t);
#endif
	gone = sb_push(t, t->cell[0]);
	for (r = 0; r < t->rows - 1; r++)
		memcpy(t->cell[r], t->cell[r + 1], TCOLS);
	memset(t->cell[t->rows - 1], ' ', TCOLS);
	if (t->view) {			/* scrolled back: what's shown stays */
		t->view = min(t->view + 1 - gone, t->nsb);
		if (gone)
			d_dirty(t, 0, t->rows);
		return;
	}
	if (term_shift(w, -1)) {	/* showing whole: the pixels up */
		/* (rows not drawn yet moved up too: still to draw, there) */
		if (t->dirty0 < t->dirty1) {
			t->dirty0 = max(0, t->dirty0 - 1);
			t->dirty1--;
		}
		if (t->d0 < t->d1) {
			t->d0 = max(0, t->d0 - 1);
			t->d1--;
		}
		term_dirty(t, t->rows - 1);
		term_dirty(t, t->rows - 2);	/* (the cursor was there) */
	} else {
		t->dirty0 = 0;
		t->dirty1 = t->rows;
	}
}

static void term_newline(struct win *w)
{
	struct term *t = w->data;

	term_dirty(t, t->cy);
	if (++t->cy == t->rows) {
		t->cy = t->rows - 1;
		term_scroll(w);
	}
	term_dirty(t, t->cy);
}

/* the screen cleared but for the cursor's line, at the top */
static void term_clear(struct win *w)
{
	struct term *t = w->data;

	memmove(t->cell[0], t->cell[t->cy], TCOLS);
	memset(t->cell[1], ' ', (TROWS - 1) * TCOLS);
	t->cy = 0;
	t->dirty0 = 0;
	t->dirty1 = t->rows;
	t->drawn_ok = 0;
}

/* the bell: a beep, if it's wanted (not more than four a second) */
#ifdef SND_PANEL
/*
 * Sound, the Settings panel's: the volume (the kernel's, 0 none to 7) and
 * the alert sound (an app's nug_beep, NugTerm's bell, the desktop's own).
 * Notes as the kernel takes them (sound.c, the SDK's struct nug_note).
 */
struct snote { u16 hz, hz2, ms; u8 vol, flags; };
static int snd_alert = 1;
static const char *const alert_names[] = { "Beep", "Chime", "Click", "Boing", "Drip", "None" };
#define NALERT	6

static void snd_notes(const struct snote *n, int k)
{
	static int fd = -2;

	if (fd == -2)
		fd = open("/dev/sound", O_WRONLY | O_NONBLOCK);
	if (fd >= 0)
		write(fd, n, k * sizeof(*n));
}

static void alert_play(int a)
{
	static const struct snote beep[] = { { 880, 0, 140, 200, 1 } };
	static const struct snote chime[] = { { 1047, 0, 110, 190, 1 }, { 1319, 0, 200, 190, 1 } };
	static const struct snote click[] = { { 2000, 0, 20, 220, 1 } };
	static const struct snote boing[] = { { 300, 700, 80, 200, 0 }, { 700, 260, 170, 200, 1 } };
	static const struct snote drip[] = { { 1600, 700, 90, 200, 1 } };

	switch (a) {
	case 0: snd_notes(beep, 1); break;
	case 1: snd_notes(chime, 2); break;
	case 2: snd_notes(click, 1); break;
	case 3: snd_notes(boing, 2); break;
	case 4: snd_notes(drip, 1); break;
	}
}

/* the volume changed: a low tick, as loud as it's now */
static void vol_tick(void)
{
	static const struct snote tick[] = { { 520, 0, 50, 220, 1 } };

	snd_notes(tick, 1);
}

static void snd_set_vol(int v)
{
	int fd = open("/proc/macplus_volume", O_WRONLY);
	char c = '0' + v;

	if (v != snd_vol && !vol_open)		/* (the bar's speaker as loud) */
		repaint(R(VOL_X - 3, 0, VOL_X + 19, MBH - 1));
	snd_vol = v;
	if (fd >= 0) {
		write(fd, &c, 1);
		close(fd);
	}
}

/*
 * The bar's speaker, clicked: a slider under it, the volume (its foot none),
 * drawn over what's there (kept, put back when it goes) as a menu is. A
 * press on the speaker dragged down to it and let go: set, and gone; a
 * click: it stays for clicks and drags, till a click elsewhere.
 */
#define VP_W	29
#define VP_H	98
#define VP_X	(VOL_X + 8 - VP_W / 2)
#define VP_Y	(MBH - 1)
#define VP_CX	(VP_X + VP_W / 2)
#define VP_KY(v)	(VP_Y + 14 + (7 - (v)) * 10)	/* (the knob's middle, at v) */

static u8 *vol_under;
static int vol_bx, vol_bw;
static int vol_down, vol_drag, vol_sticky, vol_moved;
static struct win *st_win;
static u8 *st_back;		/* Settings' off-screen compose buffer */
static void close_menu(void);
static void prefs_save(void);

static struct rect vol_rect(void)
{
	return R(VP_X, VP_Y, VP_X + VP_W + 1, VP_Y + VP_H + 1);	/* (its shadow too) */
}

static void vol_icon_now(void)
{
	struct rect old = clip;

	ptr_hide_r(R(VOL_X - 3, 0, VOL_X + 19, MBH - 1));
	clip = R(0, 0, SW, SH);
	draw_vol_icon();
	clip = old;
}

/* (drawn aside, then put on the screen at once: no flicker as it moves) */
static void vol_draw(void)
{
	struct rect r = vol_rect(), old = clip;
	u8 *buf = malloc((r.y1 - r.y0) * STRIDE);
	int ky = VP_KY(snd_vol);

	if (!buf)
		return;
	fb = buf - r.y0 * STRIDE;
	clip = r;
	fill(VP_X, VP_Y, VP_X + VP_W, VP_Y + VP_H, WHITE);
	rect(VP_X, VP_Y, VP_W, VP_H, BLACK);
	fill(VP_X + 1, VP_Y + VP_H, VP_X + VP_W + 1, VP_Y + VP_H + 1, BLACK);
	fill(VP_X + VP_W, VP_Y + 1, VP_X + VP_W + 1, VP_Y + VP_H, BLACK);
	rect(VP_CX - 2, VP_KY(7) - 2, 5, VP_KY(0) - VP_KY(7) + 5, BLACK);	/* the track */
	fill(VP_CX - 2, ky, VP_CX + 3, VP_KY(0) + 3, BLACK);		/* (filled up to it) */
	fill(VP_CX - 7, ky - 4, VP_CX + 8, ky + 5, WHITE);		/* the knob */
	rect(VP_CX - 7, ky - 4, 15, 9, BLACK);
	fill(VP_CX - 4, ky, VP_CX + 5, ky + 1, BLACK);
	fb = scr_fb;
	clip = old;
	ptr_hide_r(r);
	band_put(buf, r);
	free(buf);
}

static void vol_show(void)
{
	struct rect r = vol_rect();
	int y;

	if (open_menu >= 0)
		close_menu();
	ptr_hide_r(r);
	vol_bx = r.x0 >> 3;
	vol_bw = ((r.x1 + 7) >> 3) - vol_bx;
	vol_under = malloc(vol_bw * (r.y1 - r.y0));
	if (vol_under)
		for (y = r.y0; y < r.y1; y++)
			memcpy(vol_under + (y - r.y0) * vol_bw, fb + y * STRIDE + vol_bx, vol_bw);
	vol_open = 1;
	vol_down = 1;
	vol_drag = vol_sticky = vol_moved = 0;
	vol_icon_now();
	vol_draw();
}

static void vol_hide(void)
{
	struct rect r = vol_rect();
	int y;

	ptr_hide_r(r);
	vol_open = vol_down = vol_drag = 0;
	if (vol_under) {
		for (y = r.y0; y < r.y1; y++)
			memcpy(fb + y * STRIDE + vol_bx, vol_under + (y - r.y0) * vol_bw, vol_bw);
		free(vol_under);
		vol_under = NULL;
	} else
		repaint(r);
	vol_icon_now();
	if (vol_moved && st_win)	/* (Settings, its volume as now) */
		win_redraw(st_win);
	if (!r_empty(rep_pend)) {	/* (what changed while it was up) */
		r = rep_pend;
		rep_pend = R(0, 0, 0, 0);
		repaint(r);
	}
}

/* the pointer at y: the volume there */
static void vol_at(int y)
{
	int v = 7 - (y - VP_KY(7) + 5) / 10;

	if (y < VP_KY(7) - 5)
		v = 7;
	v = v < 0 ? 0 : v > 7 ? 7 : v;
	if (v == snd_vol)
		return;
	snd_set_vol(v);
	vol_moved = 1;
	vol_icon_now();
	vol_draw();
}
#endif

/* the alert sound (an app's nug_beep too) */
static void sys_beep(void)
{
#ifdef SND_PANEL
	static long long at;

	if (now_ms() - at < 250)
		return;
	at = now_ms();
	alert_play(snd_alert);
#endif
}

static void term_bell(void)
{
#ifdef NT_MORE
	if (nt_bell)
		sys_beep();
#endif
}

static void term_csi(struct win *w, char c)
{
	struct term *t = w->data;
	int n = t->npar ? t->par[0] : 0, n1 = n ? n : 1, i;

	term_dirty(t, t->cy);
	switch (c) {
	case 'A': t->cy = max(0, t->cy - n1); break;
	case 'B': t->cy = min(t->rows - 1, t->cy + n1); break;
	case 'C': t->cx = min(t->cols - 1, t->cx + n1); break;
	case 'D': t->cx = max(0, t->cx - n1); break;
	case 'H':
	case 'f':
		t->cy = min(t->rows - 1, max(0, n1 - 1));
		t->cx = min(t->cols - 1, max(0, (t->npar > 1 && t->par[1] ? t->par[1] : 1) - 1));
		break;
	case 'J':
		if (n == 2) {
			memset(t->cell, ' ', sizeof(t->cell));
			t->dirty0 = 0;
			t->dirty1 = t->rows;
			if (t->drawn_ok)
				t->hold_until = now_ms() + 30;
		} else {
			int full = (t->cx == 0 && t->cy == 0);
			memset(&t->cell[t->cy][t->cx], ' ', TCOLS - t->cx);
			for (i = t->cy + 1; i < t->rows; i++)
				memset(t->cell[i], ' ', TCOLS);
			t->dirty1 = t->rows;
			if (full && t->drawn_ok)
				t->hold_until = now_ms() + 30;
		}
		break;
	case 'K':
		if (n == 0)
			memset(&t->cell[t->cy][t->cx], ' ', TCOLS - t->cx);
		else if (n == 1)
			memset(t->cell[t->cy], ' ', t->cx + 1);
		else
			memset(t->cell[t->cy], ' ', TCOLS);
		break;
	case 'm':			/* (bold, a color: the cells shown bold) */
		for (i = 0; i < (t->npar ? t->npar : 1); i++) {
			int p = t->npar ? t->par[i] : 0;

			if (p == 0)
				t->attr = 0;
			else if (p == 1)
				t->attr |= 1;
			else if (p == 22)
				t->attr &= ~1;
			else if ((p >= 31 && p <= 36) || (p >= 90 && p <= 97) || p == 38)
				t->attr |= 2;
			else if (p == 30 || p == 37 || p == 39)
				t->attr &= ~2;
		}
		break;
	case 'n':
		if (n == 6) {
			char buf[16], *p = buf;

			*p++ = 033;
			*p++ = '[';
			p = put_num(p, t->cy + 1, 0);
			*p++ = ';';
			p = put_num(p, t->cx + 1, 0);
			*p++ = 'R';
			write(t->fd, buf, p - buf);
		}
		break;
	}
	term_dirty(t, t->cy);
}

static void term_put(struct win *w, u8 c)
{
	struct term *t = w->data;

#ifdef NT_MORE
	/* (the screen's text changing under a selection: it goes) */
	if (t->sel_on && max(t->anchor, t->cur) / 128 >= t->sb_total)
		sel_clear(t);
#endif
	if (t->esc == 1) {
		t->esc = c == '[' ? 2 : 0;
		t->npar = 0;
		t->par[0] = t->par[1] = 0;
		return;
	}
	if (t->esc == 2) {
		if (c >= '0' && c <= '9') {
			if (!t->npar)
				t->npar = 1;
			t->par[t->npar - 1] = t->par[t->npar - 1] * 10 + c - '0';
		} else if (c == ';') {
			if (t->npar < 4)
				t->par[t->npar++] = 0;
			if (t->npar == 1)
				t->par[t->npar++] = 0;
		} else if (c != '?') {
			t->esc = 0;
			term_csi(w, c);
		}
		return;
	}
	switch (c) {
	case 033: t->esc = 1; return;
	case '\r': term_dirty(t, t->cy); t->cx = 0; return;
	case '\n': term_newline(w); return;
	case '\b': if (t->cx) t->cx--; term_dirty(t, t->cy); return;
	case '\t': t->cx = min(t->cols - 1, (t->cx + 8) & ~7); term_dirty(t, t->cy); return;
	case 7: term_bell(); return;
	}
	if (c < ' ')
		return;
	if (t->cx >= t->cols) {
		t->cx = 0;
		term_newline(w);
	}
	/* (a byte past ASCII: 127, a blank -- bit 7 is bold's) */
	t->cell[t->cy][t->cx++] = (c > 126 ? 127 : c) | (t->attr && c != ' ' ? 0x80 : 0);
	term_dirty(t, t->cy);
	if (t->cx == t->cols)
		t->cx = t->cols - 1;
}

static void term_key(struct win *w, const char *s, int n)
{
	struct term *t = w->data;

	if (t->view && nt_jump)
		term_view_to(w, 0);
	write(t->fd, s, n);
}

/* ---- the mouse: the scroll bar, a selection ---- */

static void term_held(struct win *w)
{
	struct term *t = w->data;
	int k = t->sb_held;

	/* (-1, 1: a line back, on; -2, 2: a page) */
	term_view_to(w, t->view - (k == -1 || k == 1 ? k : k / 2 * (t->rows - 1)));
}

#ifdef NT_MORE
static int t_word(int c)
{
	return c > ' ' && !strchr("\"'`()[]{}<>|;,", c);
}

/* the position at (x, y) in the window: line * 128 + column */
static unsigned long term_pos(struct win *w, int x, int y)
{
	struct term *t = w->data;
	int d = max(0, min(t->rows - 1, y / FH)), c = max(0, min(t->cols, (x + FW / 2) / FW));

	return d_line(t, d) * 128 + c;
}

/* p, moved to the start (end) of the word it's in */
static unsigned long word_edge(struct term *t, unsigned long p, int end)
{
	char buf[TCOLS];
	int c = p % 128;

	t_line(t, p / 128, buf);
	t_plain(buf, TCOLS);
	if (end) {
		while (c < t->cols && t_word((u8)buf[c]))
			c++;
	} else
		while (c > 0 && t_word((u8)buf[c - 1]))
			c--;
	return p - p % 128 + c;
}

static void sel_to(struct win *w, unsigned long p)
{
	struct term *t = w->data;

	sel_dirty(t);
	if (t->words) {
		unsigned long a = min(t->anchor, t->cur), b = max(t->anchor, t->cur);

		if (p < a) {
			t->anchor = b;
			t->cur = word_edge(t, p, 0);
		} else {
			t->anchor = a;
			t->cur = max(word_edge(t, p, 1), b);
		}
	} else
		t->cur = p;
	t->sel_on = t->anchor != t->cur;
	sel_dirty(t);
	term_flush(w);
}
#endif

static int term_add_tab(struct win *w, const char *cmd);
static void term_close_tab(struct win *w, int idx);

static void term_click(struct win *w, int x, int y, int dbl)
{
	struct term *t = w->data;

	if (y < TTABH) {
		struct tgroup *g = t->grp;
		int ntabs = g ? g->ntabs : 1;
		int tw = term_tab_w(w, ntabs);
		int px = 4 + ntabs * tw + 2;

		if (x >= px && x < px + 16) {
			term_add_tab(w, NULL);
			return;
		}
		if (g && x >= 4 && x < 4 + ntabs * tw) {
			int idx = (x - 4) / tw;
			int rx = (x - 4) - idx * tw;
			if (ntabs > 1 && rx >= tw - 16) {
				term_close_tab(w, idx);
				return;
			}
			if (idx != g->cur) {
				g->cur = idx;
				w->data = g->tabs[idx];
				g->tabs[idx]->drawn_ok = 0;
				win_redraw(w);
			}
		}
		return;
	}
	if (x >= w->w - TSBW) {		/* the scroll bar: held, it goes on */
		int ty = t_thumb(w);

		if (ty < 0)
			return;
		if (y < TTABH + TSBW)
			t->sb_held = -1;
		else if (y >= w->h - TSBW)
			t->sb_held = 1;
		else if (y < ty)
			t->sb_held = -2;
		else if (y >= ty + TSBW)
			t->sb_held = 2;
		else {
			t->thumb_drag = 1;
			t->thumb_dy = y - ty;
			return;
		}
		term_held(w);
		t->held_at = now_ms() + 350;
		return;
	}
#ifdef NT_MORE
	sel_clear(t);
	t->anchor = t->cur = term_pos(w, x, y - TTABH);
	t->words = dbl;
	if (dbl) {
		t->anchor = word_edge(t, t->cur, 0);
		t->cur = word_edge(t, t->cur, 1);
		t->sel_on = t->anchor != t->cur;
		sel_dirty(t);
	}
	t->sel_drag = 1;
	term_flush(w);
#endif
}

/* while the button's held: the scroll bar goes on, the thumb or the
 * selection follows the pointer (the view scrolls at the top and bottom) */
static void term_tick(struct win *w)
{
	struct term *t = w->data;

	if (!button) {
		t->sb_held = t->thumb_drag = 0;
#ifdef NT_MORE
		t->sel_drag = 0;
#endif
		return;
	}
	if (t->sb_held && now_ms() >= t->held_at) {
		term_held(w);
		t->held_at = now_ms() + 80;
	}
	if (t->thumb_drag && t->nsb) {
		int track = (w->h - TTABH) - 2 * TSBW - TSBW;
		int y = my - (w->y + TTABH) - t->thumb_dy - TSBW;

		if (track > 0)
			term_view_to(w, t->nsb - (int)((long)max(0, min(y, track)) * t->nsb / track));
	}
#ifdef NT_MORE
	if (t->sel_drag) {
		int y = my - (w->y + TTABH);

		if (y < 0)
			term_view_to(w, t->view + 1);
		else if (y >= t->rows * FH)
			term_view_to(w, t->view - 1);
		sel_to(w, term_pos(w, mx - w->x, y));
	}
#endif
}

static void term_up(struct win *w, int x, int y)
{
	struct term *t = w->data;

	t->sb_held = t->thumb_drag = 0;
#ifdef NT_MORE
	t->sel_drag = 0;
#endif
}

/* (the desktop's loop wakes for the tick only while the button's held) */
static int term_due(struct win *w)
{
	struct term *t = w->data;

#ifdef NT_MORE
	if (t->sel_drag)
		return 1;
#endif
	return t->sb_held || t->thumb_drag || t->hold_until != 0;
}

static void term_free_one(struct term *t)
{
	close(t->fd);
	if (t->pid > 0)
		kill(t->pid, SIGHUP);
#ifdef APPDISK
	if (t->run[0])
		unlink(t->run);
#endif
	free(t->sb);
	free(t);
}

static void term_close(struct win *w)
{
	struct term *t = w->data;
	struct tgroup *g = t->grp;
	int i, other_terms = 0;

	if (g) {
		for (i = 0; i < g->ntabs; i++)
			term_free_one(g->tabs[i]);
		free(g);
	} else {
		term_free_one(t);
	}
	if (!nt_cache_on_quit) {
		for (i = 0; i < nwins; i++)
			if (wins[i] != w && wins[i]->ops == &term_ops)
				other_terms = 1;
		if (!other_terms)
			nt_cache_write('0');
	}
}

/* sized: as many cells as fit, the pty told (and so the shell) */
static void term_resized_one(struct win *w, struct term *t)
{
	struct winsize ws;

	t->cols = max(1, min(TCOLS, (w->w - TSBW) / FW));
	t->rows = max(1, min(TROWS, (w->h - TTABH) / FH));
	t->drawn_ok = 0;
	if (t->cx >= t->cols)
		t->cx = t->cols - 1;
	if (t->cy >= t->rows)
		t->cy = t->rows - 1;
	t->thumb_drawn = -2;
	ws.ws_row = t->rows;
	ws.ws_col = t->cols;
	ws.ws_xpixel = ws.ws_ypixel = 0;
	ioctl(t->fd, TIOCSWINSZ, &ws);
}

static void term_resized(struct win *w)
{
	struct term *t = w->data;
	struct tgroup *g = t->grp;
	int i;

	if (g) {
		for (i = 0; i < g->ntabs; i++)
			term_resized_one(w, g->tabs[i]);
	} else {
		term_resized_one(w, t);
	}
}

/* (a terminal seen through: moved, it's drawn again, not its pixels) */
static int glass_win(struct win *w)
{
	return nt_glass && w->ops == &term_ops;
}

/* (the desktop behind changed: each terminal seen through drawn again) */
static void glass_redraw(void)
{
	int i;

	for (i = 0; nt_glass && i < nwins; i++)
		if (wins[i]->ops == &term_ops && !wins[i]->tile && !wins[i]->shaded)
			win_redraw(wins[i]);
}

static const struct win_ops term_ops = { term_draw, term_key, term_close, term_click, term_tick,
					 term_resized, term_up };

#define NPTY	4

static struct term *term_spawn_tab(struct win *w, struct tgroup *g, const char *cmd)
{
	static const char *const pty[NPTY] = { "/dev/ptyp0", "/dev/ptyp1", "/dev/ptyp2", "/dev/ptyp3" };
	static const char *const tty[NPTY] = { "/dev/ttyp0", "/dev/ttyp1", "/dev/ttyp2", "/dev/ttyp3" };
	struct term *t;
	int i, fd = -1;

	for (i = 0; i < NPTY && fd < 0; i++)
		fd = open(pty[i], O_RDWR | O_NONBLOCK);
	if (fd < 0)
		return NULL;
	i--;
	t = calloc(1, sizeof(*t));
	if (!t) {
		close(fd);
		return NULL;
	}
	t->grp = g;
	memset(t->cell, ' ', sizeof(t->cell));
	t->fd = fd;
	t->dirty0 = t->d0 = TROWS;
	t->sb = malloc(SBSIZE);		/* (none, if there's no room: no scrollback) */
	t->thumb_drawn = -2;
#ifdef NT_MORE
	t->serial = ++nt_serial;
#endif
	g->next_id++;
	put_num(put_str(t->label, "Shell "), g->next_id, 0);
	t->label[sizeof(t->label) - 1] = 0;
#ifdef APPDISK
	if (term_run)
		strncpy(t->run, term_run, sizeof(t->run) - 1);
	term_run = NULL;
#endif
	term_resized_one(w, t);
	t->pid = vfork();
	if (t->pid == 0) {
		int s;

		setsid();
		s = open(tty[i], O_RDWR);
		if (s >= 0) {
			ioctl(s, TIOCSCTTY, 0);
			dup2(s, 0);
			dup2(s, 1);
			dup2(s, 2);
			if (s > 2)
				close(s);
		}
		if (cmd)
			execl("/bin/sh", "sh", "-c", cmd, (char *)0);
		else
			execl("/bin/sh", "-sh", (char *)0);
		_exit(127);
	}
	return t;
}

static int term_add_tab(struct win *w, const char *cmd)
{
	struct term *cur = w->data;
	struct tgroup *g = cur->grp;
	struct term *nt;

	if (!g || g->ntabs >= NTABS)
		return -1;
	nt = term_spawn_tab(w, g, cmd);
	if (!nt) {
		alert("No more terminals can be opened.\nClose one first.", "OK", NULL, NULL);
		return -1;
	}
	g->tabs[g->ntabs] = nt;
	g->cur = g->ntabs;
	g->ntabs++;
	w->data = nt;
	nt->drawn_ok = 0;
	win_redraw(w);
	return 0;
}

static void term_close_tab(struct win *w, int idx)
{
	struct term *cur = w->data;
	struct tgroup *g = cur->grp;
	int i;

	if (!g || idx < 0 || idx >= g->ntabs)
		return;
	if (g->ntabs <= 1) {
		win_close(w);
		return;
	}
	term_free_one(g->tabs[idx]);
	for (i = idx; i < g->ntabs - 1; i++)
		g->tabs[i] = g->tabs[i + 1];
	g->ntabs--;
	if (g->cur >= g->ntabs)
		g->cur = g->ntabs - 1;
	w->data = g->tabs[g->cur];
	g->tabs[g->cur]->drawn_ok = 0;
	win_redraw(w);
}

/* a terminal: the shell, or (cmd) a command, under title */
static void new_terminal_cmd(const char *cmd, const char *title)
{
	struct win *w;
	struct tgroup *g;
	struct term *t;
	int cols_init = 64, rows_init = 20;

	if (!nt_cfg_loaded)
		nt_settings_load();
	if (nt_def_size == 0) { cols_init = 64; rows_init = 18; }
	else if (nt_def_size == 1) { cols_init = 76; rows_init = 18; }
	else { cols_init = 80; rows_init = 20; }
	if (cols_init * FW + TSBW + 16 > SW)
		cols_init = (SW - TSBW - 16) / FW;
	if (TTABH + rows_init * FH + 64 > SH)
		rows_init = (SH - 64 - TTABH) / FH;

#ifdef APPDISK
	pfc_free_unused(NULL);	/* (a shell's programs need the room more) */
#endif

	w = new_win(cols_init * FW + TSBW, TTABH + rows_init * FH, title ? title : "NugTerm", &term_ops);
	g = calloc(1, sizeof(*g));
	if (!w || !g) {
		free(w);
		free(g);
		return;
	}
	w->icon = I_COUNT + WMI_TERMINAL;
	w->flags = WF_GROW;
	w->minw = 20 * FW + TSBW;
	w->minh = TTABH + 4 * FH;
	t = term_spawn_tab(w, g, cmd);
	if (!t) {
		free(w);
		free(g);
		alert("No more terminals can be opened.\nClose one first.", "OK", NULL, NULL);
		return;
	}
	g->tabs[0] = t;
	g->ntabs = 1;
	g->cur = 0;
	w->data = t;
	center_new(w);
	win_add(w);
}

static void new_terminal(void)
{
	if (builtin_activate("NugTerm"))
		return;
	new_terminal_cmd(NULL, NULL);
}

/* a command run in a terminal, which waits for Return before it closes */
static void run_in_terminal(const char *what, const char *path, const char *title)
{
	char cmd[180];

	strcpy(cmd, what);
	strcat(cmd, "'");			/* (quoted: a name with a space) */
	strncat(cmd, path, 100);
	strcat(cmd, "'; echo; echo '(press Return)'; read x");
	new_terminal_cmd(cmd, title);
}

/* a /proc file, into a buffer of its own (malloc'd, at its first: the
 * desktop's data and bss are at the limit of a 32 KB block, and a shell
 * started beside it needs that block size) */
#define PBUF	512
static char *pbuf;

static char *slurp(const char *path)
{
	static char none[1];
	int fd, n = 0;

	if (!pbuf && !(pbuf = malloc(PBUF)))
		return none;
	if ((fd = open(path, O_RDONLY)) >= 0) {
		n = read(fd, pbuf, PBUF - 1);
		close(fd);
	}
	pbuf[n > 0 ? n : 0] = 0;
	return pbuf;
}

static unsigned long pnum(char **p)
{
	unsigned long n = 0;

	while (**p == ' ' || **p == '\t')
		(*p)++;
	while (**p >= '0' && **p <= '9')
		n = n * 10 + *(*p)++ - '0';
	return n;
}

#ifdef MACPLUS
static unsigned long hexnum(const char *p)
{
	unsigned long n = 0;

	for (;; p++) {
		int d = *p >= '0' && *p <= '9' ? *p - '0' : *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 : -1;

		if (d < 0)
			return n;
		n = n * 16 + d;
	}
}
#endif

/* "123.45" as hundredths */
static unsigned long hundredths(char **p)
{
	unsigned long n = pnum(p) * 100;

	if (**p == '.') {
		(*p)++;
		if (**p >= '0' && **p <= '9')
			n += (*(*p)++ - '0') * 10;
		if (**p >= '0' && **p <= '9')
			n += *(*p)++ - '0';
	}
	return n;
}

/* ---- About Nugget Linux ---- */

#define ABOUT_LINES	9
#define ABOUT_TX	(16 + 64 + 18)

struct about {
	char lines[ABOUT_LINES][60];
	int held;
};

static void about_draw(struct win *w, struct rect r)
{
	struct about *a = w->data;
	int i, bx = w->x + w->w - 16 - BW, by = w->y + w->h - 30;

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	blit(w->x + 16, w->y + 14, 64, 64, about_logo, P_SET);
	for (i = 0; i < ABOUT_LINES; i++)
		text(w->x + ABOUT_TX, w->y + 14 + i * (font_h + 2), a->lines[i], BLACK);
	if (a->held)
		fill(bx, by, bx + BW, by + BH, BLACK);
	else
		rect(bx, by, BW, BH, BLACK);
	rect(bx - 2, by - 2, BW + 4, BH + 4, BLACK);
	text(bx + (BW - str_w("OK")) / 2, by + (BH - font_h) / 2, "OK", a->held ? WHITE : BLACK);
}

static int about_on_ok(struct win *w, int x, int y)
{
	return x >= w->w - 16 - BW && x < w->w - 16 && y >= w->h - 30 && y < w->h - 30 + BH;
}

static void about_click(struct win *w, int x, int y, int dbl)
{
	struct about *a = w->data;

	if (about_on_ok(w, x, y)) {
		a->held = 1;
		/* (the button only: the whole window drawn again looked like a
		 * flash just before it went) */
		win_redraw_r(w, R(w->w - 16 - BW - 4, w->h - 34, w->w - 12, w->h - 26 + BH));
	}
}

static void about_up(struct win *w, int x, int y)
{
	struct about *a = w->data;

	if (!a->held)
		return;
	a->held = 0;
	if (about_on_ok(w, x - w->x, y - w->y))
		win_close(w);
	else
		win_redraw_r(w, R(w->w - 16 - BW - 4, w->h - 34, w->w - 12, w->h - 26 + BH));
}

static void about_key(struct win *w, const char *s, int n)
{
	/* Return, Esc, Command-W, -Q */
	if (n == 1 && (s[0] == '\r' || s[0] == '\n' || s[0] == 033 || s[0] == 'W' - '@' ||
		       s[0] == 'Q' - '@'))
		win_close(w);
}

static const struct win_ops about_ops = { about_draw, about_key, plain_close, about_click,
					  NULL, NULL, about_up };

static void about(void)
{
	struct about *a = calloc(1, sizeof(*a));
	struct utsname u;
	struct sysinfo si;
	unsigned long total = 0, avail = 0, ram = 0, secs;
	struct win *w;
	char *p, *q;
	int i, W = 360;

	if (!a)
		return;
	p = slurp("/proc/meminfo");
	for (; *p; p++) {
		if (!strncmp(p, "MemTotal:", 9)) {
			p += 9;
			total = pnum(&p);
		} else if (!strncmp(p, "MemAvailable:", 13)) {
			p += 13;
			avail = pnum(&p);
		}
	}
#ifdef MACPLUS
	/* the RAM fitted: the screen is 0x5900 below its top on the Plus */
	p = strstr(slurp("/proc/iomem"), "macplusfb");
	if (p) {
		while (p > pbuf && p[-1] != '\n')
			p--;
		while (*p == ' ')
			p++;
		ram = (hexnum(p) + 0x5900) / 1024;
	}
	strcpy(a->lines[0], "mac68k Linux 0.6");
	p = put_str(a->lines[3], "Computer: ");
	p = put_str(p, mac_model());
	{
		char *ci = slurp("/proc/cpuinfo");
		int is_020 = strstr(ci, "68020") != NULL;
		int is_radius = strstr(ci, "Radius") != NULL;
		int has_fpu = strstr(ci, "MC68881") != NULL || strstr(ci, "68882") != NULL;

		if (is_020) {
			p = put_str(p, ", MC68020 16 MHz");
			if (has_fpu)
				p = put_str(p, " + MC68881");
			if (is_radius)
				put_str(p, " (Radius 16)");
		} else {
			put_str(p, ", Motorola 68000 at 7.83 MHz");
		}
	}
	strcpy(a->lines[4], "Screen: 512 x 342, black and white");
#else
	ram = 2048;
	strcpy(a->lines[0], "Nugget Linux on the Apple Lisa");
	strcpy(a->lines[3], "Computer: Apple Lisa 2/10, Motorola 68000 at 5 MHz");
	strcpy(a->lines[4], "Screen: 720 x 364, black and white");
#endif
	strcpy(a->lines[1], "Developed by Sean Malseed (Action Retro)");
	p = put_str(a->lines[5], "Memory: ");
	if (ram >= 1024) {
		p = put_num(p, ram / 1024, 0);
		p = put_str(p, ram % 1024 >= 512 ? ".5 MB, " : " MB, ");
	}
	p = put_num(p, total, 0);
	p = put_str(p, " KB for programs, ");
	p = put_num(p, avail, 0);
	put_str(p, " KB free");
	p = put_str(a->lines[6], "System: Linux ");
	if (!uname(&u)) {
		q = u.release;
		while (*q && *q != '-')
			*p++ = *q++;
		*p = 0;
	}
#ifdef MACPLUS
	put_str(p, " without an MMU, BusyBox");
#else
	put_str(p, " with the Lisa's MMU, BusyBox");
#endif
	strcpy(a->lines[7], "Desktop: Nugget Advanced Desktop System (NADS)");
	sysinfo(&si);
	secs = si.uptime;
	p = put_str(a->lines[8], "Running for ");
	if (secs < 60) {
		p = put_num(p, secs, 0);
		put_str(p, " seconds");
	} else if (secs < 3600) {
		p = put_num(p, secs / 60, 0);
		put_str(p, secs < 120 ? " minute" : " minutes");
	} else {
		p = put_num(p, secs / 3600, 0);
		p = put_str(p, secs < 7200 ? " hour, " : " hours, ");
		p = put_num(p, secs / 60 % 60, 0);
		put_str(p, secs / 60 % 60 == 1 ? " minute" : " minutes");
	}
	for (i = 0; i < ABOUT_LINES; i++)
		if (ABOUT_TX + str_w(a->lines[i]) + 16 > W)
			W = ABOUT_TX + str_w(a->lines[i]) + 16;
	if (W > 500)
		W = 500;
	w = new_win(W, 14 + ABOUT_LINES * (font_h + 2) + 46, "About mac68k Linux", &about_ops);
	if (!w) {
		free(a);
		return;
	}
	w->data = a;
	center(w);
	win_add(w);
}

/* the kernel takes any run of free pages for a program (its FreeRun, in
 * /proc/meminfo: Nugget's Plus kernels), not only an aligned power of two */
static int free_runs = -1;		/* (-1: not looked yet) */

/* FreeRun, in bytes; -1 if the kernel hasn't one (meminfo's longer than
 * slurp's buffer) */
static long free_run(void)
{
	char b[1600], *p;
	int fd = open("/proc/meminfo", O_RDONLY), n = 0;

	if (fd >= 0) {
		n = read(fd, b, sizeof(b) - 1);
		close(fd);
	}
	b[n > 0 ? n : 0] = 0;
	p = strstr(b, "FreeRun:");
	free_runs = p != NULL;
	if (!p)
		return -1;
	p += 8;
	return pnum(&p) * 1024;
}

/* the largest free piece of memory, in bytes: the longest run of free
 * pages (FreeRun), else the biggest block (/proc/buddyinfo: how many of
 * each size, 4 KB, 8 KB ... 4 MB, are free) */
static unsigned long block_largest(void)
{
	long r = free_run();
	char *p;
	unsigned long b = 0;
	int k;

	if (r >= 0)
		return r;
	p = strstr(slurp("/proc/buddyinfo"), "DMA");
	if (p) {
		p += 3;
		for (k = 0; k < 11; k++)
			if (pnum(&p))
				b = 4096UL << k;
	}
	return b;
}

/* ---- NugMon: the CPU, memory, the largest free piece ---- */

#define MON_W	80
#define GW	(MON_W - 8)
#define GH	24
#define MON_MS	2000

struct mon {
	u8 hist[GW];			/* CPU %, oldest first */
	int cpu;
	unsigned long free_k, total_k, block_k, swap_k;
	unsigned long last_up, last_idle;
	long long at;
};

static void mon_sample(struct mon *m)
{
	struct sysinfo si;
	char *p = slurp("/proc/uptime");
	unsigned long up = hundredths(&p), idle = hundredths(&p);

	if (m->last_up && up > m->last_up) {
		unsigned long du = up - m->last_up, di = idle - m->last_idle;

		m->cpu = di >= du ? 0 : 100 - (int)(di * 100 / du);
	}
	memmove(m->hist, m->hist + 1, GW - 1);
	m->hist[GW - 1] = m->cpu;
	m->last_up = up;
	m->last_idle = idle;
	if (!sysinfo(&si)) {
		m->free_k = si.freeram * si.mem_unit / 1024;
		m->total_k = si.totalram * si.mem_unit / 1024;
	}
	m->block_k = block_largest() / 1024;
#ifndef MACPLUS
	p = slurp("/proc/lisaswap");	/* (KB out on the ProFile) */
	m->swap_k = pnum(&p);
#endif
}

/* the last w samples, h high, at x, y */
static void mon_graph(struct mon *m, int x, int y, int w, int h)
{
	int i;

	/* each column: its white, then its black (no white over it all first) */
	for (i = 0; i < w; i++) {
		int n = (m->hist[GW - w + i] * h + 50) / 100;

		fill(x + i, y, x + i + 1, y + h - n, WHITE);
		if (n)
			fill(x + i, y + h - n, x + i + 1, y + h, BLACK);
	}
}

static void mon_line(int x, int y, const char *label, unsigned long v, const char *unit)
{
	char s[24], *p = put_str(s, label);

	p = put_num(p, v, 0);
	put_str(p, unit);
	ftext(x, y, s, strlen(s));		/* (its cells white behind it) */
	fill(x + strlen(s) * FW, y, x + MON_W - 8, y + FH, WHITE);
}

static void mon_draw(struct win *w, struct rect r)
{
	struct mon *m = w->data;
	int x = w->x, y = w->y + 3, bw;

	if (!live_update)
		fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	mon_line(x + 4, y, "CPU ", m->cpu, "%");
	y += FH;
	rect(x + 3, y - 1, GW + 2, GH + 2, BLACK);
	mon_graph(m, x + 4, y, GW, GH);
	y += GH + 4;
	mon_line(x + 4, y, "Free ", m->free_k, "K");
	y += FH;
	bw = m->total_k ? (int)((long)(MON_W - 10) * (m->total_k - m->free_k) / m->total_k) : 0;
	rect(x + 4, y, MON_W - 8, 8, BLACK);
	fill(x + 5, y + 1, x + 5 + bw, y + 7, BLACK);
	fill(x + 5 + bw, y + 1, x + MON_W - 5, y + 7, WHITE);
	y += 11;
	mon_line(x + 4, y, "Block ", m->block_k, "K");
#ifndef MACPLUS
	y += FH;
	mon_line(x + 4, y, "Swap ", m->swap_k, "K");
#endif
}

/* minimized: its tile's live, the graph and the CPU's share */
static void mon_tile(struct win *w, int x, int y)
{
	struct mon *m = w->data;
	char s[12], *p = put_num(put_str(s, "CPU "), m->cpu > 100 ? 100 : m->cpu, 0);
	int tw;

	*p++ = '%';
	*p = 0;
	if (!live_update) {
		fill(x + 1, y + 1, x + 50, y + 50, WHITE);
		rect(x + 5, y + 4, 42, 27, BLACK);
	}
	mon_graph(m, x + 6, y + 5, 40, 25);
	tw = strlen(s) * FW;
	/* the label, and white either side of it (it may be shorter now) */
	fill(x + 1, y + 35, x + (51 - tw) / 2, y + 35 + FH, WHITE);
	ftext(x + (51 - tw) / 2, y + 35, s, strlen(s));
	fill(x + (51 - tw) / 2 + tw, y + 35, x + 50, y + 35 + FH, WHITE);
}

static void mon_tick(struct win *w)
{
	struct mon *m = w->data;

	if (loop_ms - m->at < MON_MS)
		return;
	m->at = loop_ms;
	mon_sample(m);
	live_redraw(w);
}

static const struct win_ops mon_ops = { mon_draw, NULL, plain_close, NULL, mon_tick,
					NULL, NULL, mon_tile,
	.app = "NugMon" };

static void nugmon(void)
{
	if (builtin_activate("NugMon"))
		return;
#ifdef MACPLUS
	struct win *w = new_win(MON_W, 3 + FH + GH + 4 + FH + 11 + FH + 3, "NugMon", &mon_ops);
#else
	struct win *w = new_win(MON_W, 3 + FH + GH + 4 + FH + 11 + 2 * FH + 3, "NugMon", &mon_ops);
#endif
	struct mon *m = calloc(1, sizeof(*m));

	if (!w || !m) {
		free(w);
		free(m);
		return;
	}
	mon_sample(m);
	m->at = now_ms();
	w->data = m;
	w->flags = WF_LIVE | WF_LIVEALL;
	/* the top left, a little in from the corner */
	w->x = 8;
	w->y = MBH + 6 + TOP;
	win_add(w);
}

#define TICK_MS	150		/* (the windows that tick: looked at so often) */

/* ---- folders: a directory's files, as icons ---- */

/* (a name on two lines, in every build -- the single disk's too) */
#define CELLW	84		/* ("Applications" and more on a line) */
#define CELLH	66
#define SBW	16

enum { K_FOLDER, K_APP, K_TEXT, K_FILE, K_MACAPP, K_SHORT };	/* (K_SHORT: a shortcut in the Trash) */
/*
 * A listing's line (e, kind, type, creator, size, name) one of our apps on
 * a disk: the ProFile's programs; on the Plus an application of ours by its
 * creator, NUGL (a Mac application, MacPaint's say, is a file there: Linux
 * can't run it)
 */
#ifdef PROFILE
#define nug_app_line(a, k)	((k)[0] == 'a')
#elif defined(MACDISK)		/* (hfsd's listings: none on the single disk) */
static const char *field(const char *a, int i, char *out, int n);
static int nug_app_line(const char *a, const char *k)
{
	char c[8];

	return k[0] == 'a' && !strcmp(field(a, 3, c, sizeof(c)), "NUGL");
}
#endif

struct item {
	char name[32];
	char label[16], label2[16];	/* as shown: cut to fit its cell (two lines) */
	u8 kind;
	u8 vol;				/* its disk (the Trash's window: each its own) */
	u8 sicon;			/* (K_SHORT: the icon of what it opens) */
	u8 picked;			/* (one of several selected: Shift, or a box drawn) */
	long size;			/* (-1: a folder's, or not known) */
};

struct folder {
	int vol;			/* its disk: dicons[vol] */
	char path[120];			/* Unix "/tmp/x", or Mac "Disk:Folder" */
	struct item *items;
	int n, cap, scroll, sel;	/* scroll: in pixels */
	int serial, loading;		/* (a Mac folder's listing, as it comes) */
	int hl;				/* shown taking a drop */
	u8 list, sortby;		/* (FINDER) a list, not icons; by name, size, kind */
	short px, py, pw, ph;		/* (where it was, pw not 0: the desktop started again) */
};
static short next_place[4];		/* (folder_open's next: where it was; [2] 0 none) */

static int is_mac(int vol)
{
#ifdef NO_HFS
	(void)vol;
	return 0;
#else
	return vol == 2 || vol == 3;
#endif
}

static int is_text(const char *path, const struct stat *st)
{
	char buf[256];
	int fd, n, i;
	const char *dot = strrchr(path, '.');

	if (dot && (!strcmp(dot, ".txt") || !strcmp(dot, ".c") || !strcmp(dot, ".h") ||
		    !strcmp(dot, ".sh") || !strcmp(dot, ".md")))
		return 1;
	if (st->st_size == 0)
		return 1;
	if ((fd = open(path, O_RDONLY | O_NONBLOCK)) < 0)
		return 0;
	n = read(fd, buf, sizeof(buf));
	close(fd);
	for (i = 0; i < n; i++)
		if (!buf[i])
			return 0;
	return n >= 0;
}

static void make_label(struct item *it)
{
	wrap2(it->name, CELLW - LABEL_IN, it->label, it->label2);
}

static void child(char *out, const char *dir, const char *name)
{
	strcpy(out, dir);
	if (strcmp(dir, "/"))
		strcat(out, "/");
	strncat(out, name, 60);
}

/* a name in a folder of volume vol: Unix's /, the Mac's : */
static void child_of(int vol, char *out, const char *dir, const char *name)
{
	int l;

	if (!is_mac(vol)) {
		child(out, dir, name);
		return;
	}
	strcpy(out, dir);
	l = strlen(out);
	if (l && out[l - 1] != ':')
		strcat(out, ":");
	strncat(out, name, 40);
}

static struct item *add_item(struct folder *f, const char *name, int kind)
{
	struct item *it;

	if (f->n == f->cap) {
		int nc = f->cap ? f->cap * 2 : 32;
		struct item *ni = realloc(f->items, nc * sizeof(*ni));

		if (!ni)
			return NULL;
		f->items = ni;
		f->cap = nc;
	}
	it = &f->items[f->n++];
	memset(it, 0, sizeof(*it));
	strncpy(it->name, name, sizeof(it->name) - 1);
	it->kind = kind;
	it->size = -1;
	it->vol = f->vol;
	make_label(it);
	return it;
}

#ifdef FINDER
static const char *kind_name(const struct item *it)
{
	return it->kind == K_FOLDER ? "folder" : it->kind == K_APP || it->kind == K_MACAPP ?
	       "application" : it->kind == K_TEXT ? "text" : it->kind == K_SHORT ? "shortcut" :
	       "document";
}
#endif

/* a before b? (by name; or as the View menu says) */
static int item_after(struct folder *f, const struct item *a, const struct item *b)
{
#ifdef FINDER
	if (f->sortby == 1 && a->size != b->size)	/* the biggest first, folders last */
		return a->size < b->size;
	if (f->sortby == 2) {
		int k = strcmp(kind_name(a), kind_name(b));

		if (k)
			return k > 0;
	}
#endif
	return strcasecmp(a->name, b->name) > 0;
}

static void sort_items(struct folder *f)
{
	int i, j;

	for (i = 1; i < f->n; i++)		/* by name, as the Mac's */
		for (j = i; j > 0 && item_after(f, &f->items[j - 1], &f->items[j]); j--) {
			struct item t = f->items[j];

			f->items[j] = f->items[j - 1];
			f->items[j - 1] = t;
		}
}

static void mac_list(struct folder *f);

#ifdef FINDER
static void trash_load(struct folder *f);
#endif

static void folder_load(struct folder *f)
{
	DIR *d;
	struct dirent *de;
	struct stat st;
	char full[170];
	int bindir = !strcmp(f->path, "/bin") || !strcmp(f->path, "/sbin") ||
		     !strcmp(f->path, "/usr/bin") || !strcmp(f->path, "/usr/sbin") ||
		     !strcmp(f->path, "/apps") || !strncmp(f->path, "/apps/", 6);

	f->n = 0;
#ifdef FINDER
	if (f->vol == TRASH) {		/* the Trash: the RAM disk's, then the ProFile's */
		trash_load(f);
		return;
	}
#endif
	if (is_mac(f->vol)) {
		mac_list(f);
		return;
	}
	if (!(d = opendir(f->path)))
		return;
	while ((de = readdir(d))) {
		int kind;

		if (de->d_name[0] == '.')
			continue;
		if (de->d_type == DT_DIR)
			kind = K_FOLDER;
		else if ((de->d_type == DT_LNK || de->d_type == DT_REG) && bindir)
			kind = K_APP;
		else {
			child(full, f->path, de->d_name);
			if (stat(full, &st) < 0)
				continue;
			if (S_ISDIR(st.st_mode))
				kind = K_FOLDER;
			else if (!S_ISREG(st.st_mode))
				kind = K_FILE;
			else if (st.st_mode & 0111)
				kind = K_APP;
			else
				kind = is_text(full, &st) ? K_TEXT : K_FILE;
		}
		if (!add_item(f, de->d_name, kind))
			break;
		if (kind != K_FOLDER) {		/* (its size, for a list) */
			child(full, f->path, de->d_name);
			f->items[f->n - 1].size = stat(full, &st) == 0 ? st.st_size : -1;
		}
	}
	closedir(d);
	sort_items(f);
}

#ifdef FINDER
#define SIDEW	76		/* Places sidebar width in Finder windows */
#define SIDEROW	16
static int f_side(struct win *w)
{
	(void)w;
	return dicons[HOME_VOL].state == VS_UNIX ? SIDEW : 0;
}

static int side_places(int vols[5], const char *names[5])
{
	int n = 0;

	vols[n] = HOME_VOL; names[n++] = "Home";
#ifdef NO_HFS
	if (dicons[APPS_VOL].state == VS_UNIX) {
		vols[n] = APPS_VOL;
		names[n++] = "Apps";
	}
#endif
	vols[n] = 0; names[n++] = "/";
#ifndef NO_HFS
	if (dicons[3].state == VS_HFS) {
		vols[n] = 3;
		names[n++] = dicons[3].name;
	}
#endif
	return n;
}

static void side_draw(struct win *w, struct rect r)
{
	struct folder *f = w->data;
	int vols[5], n, i;
	const char *names[5];
	int sx = f_side(w);

	if (!sx || r.x0 >= w->x + sx)
		return;
	fill(w->x, w->y, w->x + sx - 1, w->y + w->h, WHITE);
	fill(w->x + sx - 1, w->y, w->x + sx, w->y + w->h, BLACK);
	n = side_places(vols, names);
	for (i = 0; i < n; i++) {
		int y = w->y + 4 + i * SIDEROW, sel = f->vol == vols[i];
		char lb[16];

		if (y >= w->y + w->h)
			break;
		cut_to(lb, names[i], sx - 10);
		if (sel)
			fill(w->x + 2, y, w->x + sx - 3, y + SIDEROW - 2, BLACK);
		text(w->x + 5, y + (SIDEROW - 2 - font_h) / 2, lb, sel ? WHITE : BLACK);
	}
}
#else
#define f_side(w)	0
#endif

static int cols_of(struct win *w)
{
	int c = (w->w - SBW - f_side(w)) / CELLW;

	return c < 1 ? 1 : c;
}

#ifdef FINDER
#define LHDR	16		/* a list: its header, a row */
#define LROW	14
#define is_list(w) (((struct folder *)(w)->data)->list)
#else
#define is_list(w) 0
#define LHDR	0
#define LROW	1
#endif

static int content_h(struct win *w)
{
	struct folder *f = w->data;
	int c = cols_of(w);

	if (is_list(w))
		return LHDR + f->n * LROW + 4;
	return ((f->n + c - 1) / c) * CELLH + 4;
}

static void clamp_scroll(struct win *w)
{
	struct folder *f = w->data;
	int m = content_h(w) - w->h;

	if (f->scroll > m)
		f->scroll = m;
	if (f->scroll < 0)
		f->scroll = 0;
}

static int item_icon(const struct item *it)
{
	int i;

	switch (it->kind) {
	case K_FOLDER: return I_FOLDER;
	case K_APP: return (i = app_icon(it->name)) >= 0 ? i : I_APP;
	case K_MACAPP: return (i = app_icon(it->name)) >= 0 ? i : I_APP;
	case K_TEXT: return I_TEXT;
	case K_SHORT: return it->sicon;
	default: return I_DOC;
	}
}

static void item_pos(struct win *w, int i, int *x, int *y)
{
	struct folder *f = w->data;
	int c = cols_of(w), sx = f_side(w);

	if (is_list(w)) {
		*x = w->x + sx;
		*y = w->y + LHDR + 2 + i * LROW - f->scroll;
		return;
	}
	*x = w->x + sx + (i % c) * CELLW;
	*y = w->y + (i / c) * CELLH + 4 - f->scroll;
}

static void draw_scrollbar(struct win *w)
{
	struct folder *f = w->data;
	int x = w->x + w->w - SBW, y = w->y, ch = content_h(w), track = w->h - 2 * SBW, i;

	fill(x, y, x + SBW, y + w->h, WHITE);
	fill(x, y, x + 1, y + w->h, BLACK);
	fill(x, y + SBW - 1, x + SBW, y + SBW, BLACK);
	fill(x, y + w->h - SBW, x + SBW, y + w->h - SBW + 1, BLACK);
	for (i = 0; i < 5; i++) {		/* the arrows */
		fill(x + 8 - i, y + 4 + i, x + 9 + i, y + 5 + i, BLACK);
		fill(x + 8 - i, y + w->h - 5 - i, x + 9 + i, y + w->h - 4 - i, BLACK);
	}
	if (ch > w->h && track > SBW) {		/* scrollable: gray, the thumb */
		int ty = y + SBW + (track - SBW) * f->scroll / (ch - w->h);

		fill(x + 1, y + SBW, x + SBW, y + SBW + track, GRAY);
		fill(x + 1, ty, x + SBW, ty + SBW, WHITE);
		rect(x, ty, SBW, SBW, BLACK);
	}
}

#ifdef FINDER
/* a list's columns: the name's, the size's right edge, the kind's */
#define LNAME	22
static int lsize_x(struct win *w) { return w->w - SBW - f_side(w) - 96; }
static int lkind_x(struct win *w) { return w->w - SBW - f_side(w) - 88; }

/* small pictures for a list: a folder, a document, an application */
static const u16 mini[3][11] = {
	{ 0x7000, 0x8800, 0xfff0, 0x8010, 0x8010, 0x8010, 0x8010, 0x8010, 0xfff0, 0, 0 },
	{ 0x7f00, 0x4180, 0x41c0, 0x4040, 0x4040, 0x4040, 0x4040, 0x4040, 0x4040, 0x7fc0, 0 },
	{ 0x1e00, 0x2100, 0x4c80, 0x9e40, 0x9e40, 0x4c80, 0x2100, 0x1e00, 0, 0, 0 },
};

static void list_draw(struct win *w, struct rect r)
{
	struct folder *f = w->data;
	struct rect oc = clip;
	static const char *const hd[3] = { "Name", "Size", "Kind" };
	int sx = f_side(w);
	int i, hx[3] = { LNAME, lsize_x(w) - 30, lkind_x(w) };

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	side_draw(w, r);
	for (i = 0; i < 3; i++) {	/* the header: the sorted column's underlined */
		text(w->x + sx + hx[i], w->y + 2, hd[i], BLACK);
		if (i == f->sortby)
			fill(w->x + sx + hx[i], w->y + 3 + font_h,
			     w->x + sx + hx[i] + str_w(hd[i]),
			     w->y + 4 + font_h, BLACK);
	}
	fill(w->x + sx, w->y + LHDR - 1, w->x + w->w - SBW, w->y + LHDR, BLACK);
	clip = r_and(clip, R(w->x + sx, w->y + LHDR, w->x + w->w - SBW, w->y + w->h));
	for (i = 0; i < f->n; i++) {
		struct item *it = &f->items[i];
		int x, y, sel = i == f->sel || it->picked || i == f->hl, n = strlen(it->name);
		char sz[12], nm[32];

		item_pos(w, i, &x, &y);
		if (y >= r.y1 || y + LROW <= r.y0)
			continue;
		blit(x + 4, y + 1, 12, 11, mini[it->kind == K_FOLDER ? 0 :
					     it->kind == K_APP || it->kind == K_MACAPP ? 2 : 1], P_SET);
		while (n > 1 && text_w(it->name, n) > lsize_x(w) - 40 - LNAME)
			n--;
		if (ren.on && ren.serial == f->serial && ren.item == i)
			ren_box(x + LNAME - 3, y - 1, 1);
		else {
		if (sel)
			fill(x + LNAME - 2, y, x + LNAME + text_w(it->name, n) + 2, y + LROW - 1, BLACK);
		memcpy(nm, it->name, n);
		nm[n] = 0;
		text(x + LNAME, y + (LROW - 1 - font_h) / 2, nm, sel ? WHITE : BLACK);
		}
		if (it->size >= 0) {		/* bytes, or K */
			strcpy(put_num(sz, it->size < 1024 ? it->size : (it->size + 1023) / 1024, 0),
			       it->size < 1024 ? " B" : "K");
			text(x + lsize_x(w) - str_w(sz), y + (LROW - 1 - font_h) / 2, sz, BLACK);
		} else
			text(x + lsize_x(w) - str_w("--"), y + (LROW - 1 - font_h) / 2, "--", BLACK);
		text(x + lkind_x(w), y + (LROW - 1 - font_h) / 2, kind_name(it), BLACK);
	}
	clip = oc;
	if (r.x1 > w->x + w->w - SBW)
		draw_scrollbar(w);
}
#endif

static void folder_draw(struct win *w, struct rect r)
{
	struct folder *f = w->data;
	struct rect oc = clip;
	int i, sx = f_side(w);

#ifdef FINDER
	if (f->list) {
		list_draw(w, r);
		return;
	}
#endif
	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
#ifdef FINDER
	side_draw(w, r);
	if (sx)
		clip = r_and(clip, R(w->x + sx, w->y, w->x + w->w - SBW, w->y + w->h));
#endif
	for (i = 0; i < f->n; i++) {
		int x, y, sel = i == f->sel || f->items[i].picked || i == f->hl;

		item_pos(w, i, &x, &y);
		if (x >= r.x1 || x + CELLW <= r.x0 || y >= r.y1 || y + CELLH <= r.y0)
			continue;
		draw_icon(x + (CELLW - 32) / 2, y, item_icon(&f->items[i]), sel, 1);
#ifdef FINDER
		if (f->items[i].kind == K_SHORT)
			short_arrow(x + (CELLW - 32) / 2, y);
		if (ren.on && ren.serial == f->serial && ren.item == i) {
			ren_box(x + CELLW / 2, y + 34, 0);
			continue;
		}
#endif
		draw_label(x + CELLW / 2, y + 34, f->items[i].label, sel);
		if (f->items[i].label2[0])
			draw_label(x + CELLW / 2, y + 35 + font_h, f->items[i].label2, sel);
	}
	clip = oc;
	if (r.x1 > w->x + w->w - SBW)
		draw_scrollbar(w);
}

static void folder_cell_redraw(struct win *w, int i)
{
	int x, y;

	if (i < 0 || quiet())
		return;
	item_pos(w, i, &x, &y);
	if (is_list(w))
		repaint(r_and(R(x, max(y, w->y + LHDR), w->x + w->w - SBW, y + LROW), w_content(w)));
	else
		repaint(r_and(R(x, y, x + CELLW, y + CELLH), w_content(w)));
}

/* the selection: item i of w (or desktop icon d), nothing else */
static void select_only(struct win *keep, int idx, int d)
{
	int i, was;

	for (i = 0; i < nwins; i++) {
		struct folder *f = wins[i]->data;

		if (wins[i]->ops->draw == folder_draw) {
			int want = wins[i] == keep ? idx : -1;

			if (f->sel != want) {
				was = f->sel;
				f->sel = want;
				folder_cell_redraw(wins[i], was);
				folder_cell_redraw(wins[i], want);
			}
		}
	}
	if (dsel != d) {
		was = dsel;
		dsel = d;
		if (was >= 0)
			repaint(dicon_rect(was));
		if (d >= 0)
			repaint(dicon_rect(d));
	}
}

/* the console's Shift (1) and Command (Ctrl: 4): NugEdit's, or this */
#ifdef EDITOR
static int shift_state(void);
#else
static int shift_state(void)
{
	char c = 6;

	return ioctl(0, TIOCLINUX, &c) == 0 ? (u8)c : 0;
}
#endif

#ifdef EDITOR
static void nugedit_open(int drive, const char *path);
#endif
static void folder_open(int vol, const char *path, const char *name);
static void folder_open_ex(int vol, const char *path, const char *name, int force);
static void try_close(struct win *w);
#ifdef FINDER
static void folder_right(struct win *w, int x, int y);
static void fm_clip_set(struct win *w, int cut);
static void fm_paste(struct win *w);
static void fm_delete(struct win *w);
static void fm_new_folder(struct win *w);
static void fm_new_window(struct win *w);
static void fm_select_all(struct win *w);
#endif
static void drag_start(struct win *w, int item, int desk);
static void mac_open_file(struct folder *f, struct item *it);
#ifdef FINDER
static int sel_count(struct folder *f);
static void drag_keep(void);
static void drag_box(struct folder *f);
static void picks_clear(void);
static void picks_clear_others(struct win *keep);
#endif

static const struct app *builtin(const char *name)
{
	int i;

	for (i = 0; i < NAPPS; i++)
		if (!strcasecmp(name, apps[i].name))
			return &apps[i];
	if (!strcasecmp(name, "nugmon"))
		return builtin("NugMon");
#if defined(MACPLUS) && !defined(NO_FLOPPIES)
	if (!strcasecmp(name, "nuginstall"))
		return builtin("NuggetInstall");
#endif
	return NULL;
}

/* is it us, by a link or under another name? (run, it'd take the screen) */
static int is_nugdesk(const char *path)
{
	struct stat a, b;

	return stat(path, &a) == 0 && stat("/bin/nugdesk", &b) == 0 && a.st_ino == b.st_ino &&
	       a.st_dev == b.st_dev;
}

static void open_fi(struct folder *f, struct item *it);

static void trash_dir(int vol, char *out);

static void open_item(struct win *w, int i)
{
	struct folder *f = w->data;

#ifdef FINDER
	if (f->items[i].kind == K_SHORT) {
		alert("This shortcut is in the Trash.\nDrag it to the desktop to use it again.",
		      "OK", NULL, NULL);
		return;
	}
	if (f->vol == TRASH) {		/* (where it is: its disk's Trash) */
		struct folder tf;

		memset(&tf, 0, sizeof(tf));
		tf.vol = f->items[i].vol;
		trash_dir(tf.vol, tf.path);
		open_fi(&tf, &f->items[i]);
		return;
	}
#endif
	open_fi(f, &f->items[i]);
}

#ifdef FINDER
/* a shortcut opened: what it's to (a folder, a file, an app) */
static void short_open(int i)
{
	struct dicon *d = &dicons[i];
	struct folder tf;
	struct item ti;
	char *e = strrchr(d->tpath, is_mac(d->tvol) ? ':' : '/');
	struct stat st;

	if (!is_mac(d->tvol) && stat(d->tpath, &st) < 0) {
		alert("What this shortcut opens isn't there any more.", "OK", NULL, NULL);
		return;
	}
	if (d->tkind == K_FOLDER) {
		/* (titled as the folder is, not the shortcut) */
		folder_open(d->tvol, d->tpath, e && e[1] ? e + 1 : d->name);
		return;
	}
	memset(&tf, 0, sizeof(tf));
	memset(&ti, 0, sizeof(ti));
	tf.vol = d->tvol;
	if (e) {
		int n = e - d->tpath;

		memcpy(tf.path, d->tpath, n < (int)sizeof(tf.path) ? n : (int)sizeof(tf.path) - 1);
		if (!n || (is_mac(d->tvol) && !strchr(tf.path, ':')))
			strcat(tf.path, is_mac(d->tvol) ? ":" : "/");
		strncpy(ti.name, e + 1, sizeof(ti.name) - 1);
	}
	ti.kind = d->tkind;
	open_fi(&tf, &ti);
}
#endif

static const struct app *builtin_stub(const char *path)
{
	char b[48], *e;
	int fd = open(path, O_RDONLY), n;

	if (fd < 0)
		return NULL;
	n = read(fd, b, sizeof(b) - 1);
	close(fd);
	if (n <= 11 || memcmp(b, "NUGBUILTIN:", 11))
		return NULL;
	b[n] = 0;
	if ((e = strpbrk(b + 11, "\r\n")))
		*e = 0;
	return builtin(b + 11);
}

static void open_fi(struct folder *f, struct item *it)
{
	const struct app *a;
	char full[170];

	child_of(f->vol, full, f->path, it->name);
	if (it->kind == K_FOLDER)
		folder_open(f->vol, full, it->name);
	else if (is_mac(f->vol))
		mac_open_file(f, it);
	else if (it->kind == K_APP) {
		if ((a = builtin_stub(full)) || (a = builtin(it->name)))
			run_builtin_app(a);
		else if (is_nugdesk(full)) {	/* (another of us: never) */
			char m[80];

			m[0] = 0;
			cat(m, sizeof(m), "\"", it->name, "\" isn't part of this desktop.", (char *)0);
			alert(m, "OK", NULL, NULL);
		} else if (is_app_file(full))	/* (one of the SDK's) */
			app_launch(full, NULL);
		else
			run_in_terminal("", full, it->name);
	}
#ifdef APPDISK
	else if (pic_open(full, it->name, 0))
		;
#endif
	else if (it->kind == K_TEXT)
#ifdef EDITOR
		if (!builtin_activate("NugEdit"))
			nugedit_open(-1, full);
#elif defined(PROFILE)
		edit_text(full, 1, it->name);
#else
		run_in_terminal("more ", full, it->name);
#endif
}

static int hit_item(struct win *w, int x, int y)
{
	struct folder *f = w->data;
	int sx = f_side(w), c = cols_of(w), col, row, i, ix, iy;

	if (x < sx || x >= w->w - SBW)
		return -1;
	x -= sx;
	col = x / CELLW;
#ifdef FINDER
	if (is_list(w)) {		/* a row: its name's part */
		if (y < LHDR)
			return -1;
		i = (y + f->scroll - LHDR - 2) / LROW;
		if (y + f->scroll - LHDR - 2 < 0 || i < 0 || i >= f->n || x >= lkind_x(w) + 70)
			return -1;
		return i;
	}
#endif
	if (col >= c)
		return -1;
	row = (y + f->scroll - 4) / CELLH;
	i = row * c + col;
	if (i < 0 || i >= f->n || y + f->scroll - 4 < 0)
		return -1;
	item_pos(w, i, &ix, &iy);
	ix -= w->x + sx;
	iy -= w->y;
	if ((y - iy < 33 && x - ix >= (CELLW - 32) / 2 && x - ix < (CELLW + 32) / 2) ||
	    (y - iy >= 33 && y - iy < 34 + (font_h + 1) * (f->items[i].label2[0] ? 2 : 1)))
		return i;
	return -1;
}

#ifdef FINDER
static void folder_goto(struct win *w, int vol)
{
	struct folder *f = w->data;
	char p[120];

	if (vol == TRASH) {
		p[0] = 0;
	} else if (is_mac(vol)) {
		if (dicons[vol].state != VS_HFS)
			return;
		p[0] = 0;
		cat(p, sizeof(p), dicons[vol].name, ":", (char *)0);
	} else {
		if (!dicons[vol].path)
			return;
		strncpy(p, dicons[vol].path, sizeof(p) - 1);
		p[sizeof(p) - 1] = 0;
	}
	f->vol = vol;
	strncpy(f->path, p, sizeof(f->path) - 1);
	f->path[sizeof(f->path) - 1] = 0;
	f->scroll = 0;
	f->sel = -1;
	f->hl = -1;
	f->n = 0;
	strncpy(w->title, dicons[vol].name, sizeof(w->title) - 1);
	w->title[sizeof(w->title) - 1] = 0;
	w->icon = dicons[vol].icon;
	folder_load(f);
	repaint(w_title(w));
	win_redraw(w);
}
#endif

static void folder_scroll_redraw(struct win *w, int was)
{
	struct folder *f = w->data;
	int sx = f_side(w);
	int top = f->list ? LHDR : 0;
	int dy = -(f->scroll - was);
	int vh = w->h - top;

	if (dy == 0)
		return;
	if (w == front() && w_clear(w) && !quiet() && !w->tile && !w->shaded &&
	    vh > 0 && (dy > 0 ? dy < vh : -dy < vh)) {
		int x0 = w->x + sx, x1 = w->x + w->w - SBW;
		int y0 = w->y + top, y1 = w->y + w->h;
		int b0 = (x0 + 7) >> 3, b1 = x1 >> 3, row;

		if (b1 > b0) {
			struct rect sr = R(x0, y0, x1, y1);
			ptr_hide_r(sr);
			if (dy > 0) {
				for (row = y1 - 1; row >= y0 + dy; row--)
					memmove(scr_fb + row * STRIDE + b0,
						scr_fb + (row - dy) * STRIDE + b0, b1 - b0);
				repaint(R(x0, y0, x1, y0 + dy));
			} else {
				for (row = y0; row < y1 + dy; row++)
					memmove(scr_fb + row * STRIDE + b0,
						scr_fb + (row - dy) * STRIDE + b0, b1 - b0);
				repaint(R(x0, y1 + dy, x1, y1));
			}
			/* edge bytes if x0 or x1 wasn't byte-aligned */
			if (x0 & 7)
				repaint(R(x0, y0, b0 << 3, y1));
			if (x1 & 7)
				repaint(R(b1 << 3, y0, x1, y1));
			repaint(R(x1, w->y, w->x + w->w, w->y + w->h));
			return;
		}
	}
	win_redraw(w);
}

static void folder_click(struct win *w, int x, int y, int dbl)
{
	struct folder *f = w->data;
	int i, sx = f_side(w);

#ifdef FINDER
	if (sx && x < sx) {			/* Places sidebar */
		int vols[5], n = side_places(vols, (const char *[5]){ 0 });
		int row = (y - 4) / SIDEROW;

		if (y >= 4 && row >= 0 && row < n)
			folder_goto(w, vols[row]);
		return;
	}
#endif
	if (x >= w->w - SBW) {			/* the scroll bar */
		int page = w->h - CELLH, was = f->scroll;

		if (y < SBW)
			f->scroll -= CELLH;
		else if (y >= w->h - SBW)
			f->scroll += CELLH;
		else {
			int track = w->h - 2 * SBW, ch = content_h(w);
			int ty = ch > w->h ? SBW + (track - SBW) * f->scroll / (ch - w->h) : SBW;

			f->scroll += y < ty ? -page : page;
		}
		clamp_scroll(w);
		if (f->scroll != was)
			folder_scroll_redraw(w, was);
		return;
	}
#ifdef FINDER
	if (f->list && y < LHDR) {		/* a column's heading: sorted by it */
		int lx = x - sx;

		view_do(A_SORT, lx >= lkind_x(w) ? 2 : lx >= lsize_x(w) - 40 ? 1 : 0);
		return;
	}
#endif
	i = hit_item(w, x, y);
#ifdef FINDER
	if (i >= 0 && (shift_state() & 1)) {	/* Shift: one more selected, or one less */
		int was = f->sel;

		ren.pend = 0;
		if (dsel >= 0 || dpick)		/* (not the desktop's and a folder's at once) */
			select_only(w, f->sel, -1);
		picks_clear_others(w);
		if (f->sel >= 0)
			f->items[f->sel].picked = 1;
		f->items[i].picked = !f->items[i].picked;
		f->sel = f->items[i].picked ? i : -1;
		if (f->sel < 0)			/* (another of them the one, if any) */
			for (x = 0; x < f->n && f->sel < 0; x++)
				if (f->items[x].picked)
					f->sel = x;
		folder_cell_redraw(w, was);
		folder_cell_redraw(w, i);
		if (f->items[i].picked)
			drag_start(w, i, -1);
		return;
	}
	if (dbl && i >= 0 && (i == f->sel || f->items[i].picked)) {
		ren.pend = 0;
		picks_clear();
		select_only(w, i, -1);
		open_item(w, i);
		return;
	}
	if (i >= 0 && (f->items[i].picked || i == f->sel) && sel_count(f) > 1) {
		int was = f->sel;		/* (one of several: all dragged, or this one alone) */

		f->items[was >= 0 ? was : i].picked = 1;
		f->items[i].picked = 1;
		f->sel = i;
		folder_cell_redraw(w, was);
		drag_start(w, i, -1);
		drag_keep();
		return;
	}
#else
	if (dbl && i >= 0 && i == f->sel) {
		open_item(w, i);
		return;
	}
#endif
#ifdef FINDER
	/* a click on the name of what's selected: renamed, a moment later
	 * (if it's not a double click, or a drag) */
	if (!dbl && i >= 0 && i == f->sel) {
		int ix, iy;

		item_pos(w, i, &ix, &iy);
		if (f->list ? x >= sx + LNAME - 2 : y - (iy - w->y) >= 33) {
			ren.pend = 1;
			ren.at = now_ms() + DBL_MS;
			ren.serial = f->serial;
			ren.item = i;
			ren.desk = -1;
		}
	}
#endif
#ifdef FINDER
	picks_clear();
#endif
	select_only(w, i, -1);
	if (i >= 0)
		drag_start(w, i, -1);
#ifdef FINDER
	else if (!f->list || y >= LHDR)	/* the space: a box, what it takes selected */
		drag_box(f);
#endif
}

#ifdef FINDER
static const char *const fm_bar[] = { "File", "Edit", "View", NULL };
static int fm_mtitle(struct win *w, int x, int y);
static void fm_mbuild(struct win *w, int t, int *x, int *y);
static void fm_mtitle_draw(struct win *w, int t, int inv);
static void fm_mchoose(struct win *w, int t, int item);
static const struct wmenus fm_menus = { fm_mtitle, fm_mbuild, fm_mtitle_draw, fm_mchoose };
#endif

static void folder_key(struct win *w, const char *s, int n)
{
	struct folder *f = w->data;

	if (n != 1)
		return;
#ifdef FINDER
	switch (s[0]) {
	case 'W' - '@':				/* Command-W: close */
		win_close(w);
		return;
	case 'O' - '@':				/* Command-O: open */
		if (f->sel >= 0)
			open_item(w, f->sel);
		return;
	case 'N' - '@':				/* Command-N: new window */
		fm_new_window(w);
		return;
	case 'C' - '@':				/* Command-C: copy */
		fm_clip_set(w, 0);
		return;
	case 'X' - '@':				/* Command-X: cut */
		fm_clip_set(w, 1);
		return;
	case 'V' - '@':				/* Command-V: paste */
		fm_paste(w);
		return;
	case 'A' - '@':				/* Command-A: select all */
		fm_select_all(w);
		return;
	}
#else
	if (s[0] == 'W' - '@')			/* Command-W */
		win_close(w);
	else if (s[0] == 'O' - '@' && f->sel >= 0)	/* Command-O */
		open_item(w, f->sel);
#endif
}

static void home_cfg_dir(void)
{
	mkdir("/root/.config", 0755);
	mkdir("/root/.config/nugdesk", 0755);
}

/* remembered folder window geometry (x, y, w, h), persisted in ~/.config/nugdesk/window */
static short fgeom[4];
static int fgeom_loaded;

static void fgeom_load(void)
{
	char *p;
	int v[4], i;

	if (fgeom_loaded)
		return;
	fgeom_loaded = 1;
	if (dicons[HOME_VOL].state != VS_UNIX)
		return;
	p = slurp("/root/.config/nugdesk/window");
	if (!*p)
		return;
	for (i = 0; i < 4; i++) {
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p < '0' || *p > '9')
			return;
		v[i] = pnum(&p);
	}
	if (v[2] > 0 && v[3] > 0)
		for (i = 0; i < 4; i++)
			fgeom[i] = v[i];
}

static void fgeom_save(struct win *w)
{
	char b[48], *q = b;
	int fd;

	fgeom[0] = w->x;
	fgeom[1] = w->y;
	fgeom[2] = w->w;
	fgeom[3] = w->h;
	fgeom_loaded = 1;
	if (dicons[HOME_VOL].state != VS_UNIX)
		return;
	home_cfg_dir();
	q = put_num(q, w->x, 0);
	*q++ = ' ';
	q = put_num(q, w->y, 0);
	*q++ = ' ';
	q = put_num(q, w->w, 0);
	*q++ = ' ';
	q = put_num(q, w->h, 0);
	*q++ = '\n';
	fd = open("/root/.config/nugdesk/window", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		write(fd, b, q - b);
		close(fd);
	}
}

static void folder_close(struct win *w)
{
	struct folder *f = w->data;

	fgeom_save(w);
	free(f->items);
	free(f);
}

static void folder_resized(struct win *w)
{
	clamp_scroll(w);
	fgeom_save(w);
}

#ifdef FINDER
static const struct win_ops folder_ops = { folder_draw, folder_key, folder_close, folder_click,
					   NULL, folder_resized, .menus = &fm_menus,
					   .app = "File Browser", .mnames = fm_bar,
					   .right = folder_right };
#else
static const struct win_ops folder_ops = { folder_draw, folder_key, folder_close, folder_click,
					   NULL, folder_resized, .app = "File Browser" };
#endif

#ifdef FINDER
/* the desktop has the focus: clicked since a window was (or none is open) */
static int desk_focus;
static struct win *desk_focus_w;

static int desk_focused(void)
{
	return !front() || (desk_focus && front() == desk_focus_w);
}

static void desk_arrange(void);

static struct folder *front_folder(void)
{
	struct win *w = front();

	return w && w->ops == &folder_ops ? w->data : NULL;
}

static void view_menu(void)
{
	struct folder *f = front_folder();
	static const char *const v[5] = { "as Icons", "as List", "by Name", "by Size", "by Kind" };
	int i;

	for (i = 0; i < 5; i++) {
		if (i == 2)
			add_mitem("", A_NONE, 0, 0);
		add_mitem(v[i], i < 2 ? A_VIEW : A_SORT, i < 2 ? i : i - 2, f != NULL);
		mitems[menu_n - 1].check = f && (i < 2 ? f->list == i : f->sortby == i - 2);
	}
	add_mitem("", A_NONE, 0, 0);
	add_mitem("Arrange", A_ARRANGE, 0, desk_focused());
}

/* the folder in front: icons or a list; sorted by name, size or kind */
static void view_do(int action, int arg)
{
	struct win *w = front();
	struct folder *f;

	if (!w || w->ops != &folder_ops)
		return;
	f = w->data;
	if (action == A_VIEW)
		f->list = arg;
	else {
		f->sortby = arg;
		sort_items(f);
	}
	f->sel = -1;
	f->scroll = 0;
	win_redraw(w);
}
#endif

static int folder_serial;

/*
 * A folder's window sized to what's in it, as it opens: as many columns as
 * icons, 2 to 5, and as many rows as they take, 3 and a half at most (the
 * half row: there's more, scrolled to).
 */
static void folder_fit(struct win *w)
{
	struct folder *f = w->data;
	int sx = f_side(w), maxc = sx ? 3 : 5;
	int n = f->n, c = n <= 2 ? 2 : n < maxc ? n : maxc;
	int rows = n ? (n + c - 1) / c : 1, h = rows * CELLH;

	if (sx && h < 3 * CELLH)
		h = 3 * CELLH;
	if (h > 4 * CELLH)
		h = 4 * CELLH;
	w->w = c * CELLW + SBW + sx;
	if (w->w > SW - 24)
		w->w = SW - 24;
	w->h = h + 4;
}

/* (a Mac disk's folder: its window shown once its listing's come, the
 * right size at once -- not shown empty, then sized again) */
#define NPEND	4
static struct win *pend_win[NPEND];

static void folder_show(struct win *w)
{
	struct folder *f = w->data;

	folder_fit(w);
	place(w);
	if (f->pw) {			/* (as it was before Free Memory) */
		w->x = min(max(f->px, 1), SW - 40);
		w->y = min(max(f->py, MBH + TOP), SH - 20);
		w->w = max(f->pw, w->minw);
		w->h = max(f->ph, w->minh);
	} else {
		fgeom_load();
		if (fgeom[2] > 0 && fgeom[3] > 0) {
			int i, shifted = 1;

			w->w = min(max(fgeom[2], w->minw), SW - 8);
			w->h = min(max(fgeom[3], w->minh), SH - MBH - TOP - 8);
			w->x = min(max(fgeom[0], 1), SW - 40);
			w->y = min(max(fgeom[1], MBH + TOP), SH - 20);
			while (shifted) {
				shifted = 0;
				for (i = 0; i < nwins; i++)
					if (wins[i]->ops == &folder_ops && !wins[i]->tile && !wins[i]->shaded &&
					    wins[i]->x == w->x && wins[i]->y == w->y) {
						w->x = min(w->x + 16, SW - 40);
						w->y = min(w->y + 16, SH - 20);
						shifted = 1;
					}
			}
		}
	}
	win_add(w);
}

static void folder_open_ex(int vol, const char *path, const char *name, int force)
{
	struct win *w;
	struct folder *f;
	int i;

	if (!force) {
		for (i = 0; i < NPEND; i++)	/* (asked for already, its listing to come) */
			if (pend_win[i] && ((struct folder *)pend_win[i]->data)->vol == vol &&
			    !strcmp(((struct folder *)pend_win[i]->data)->path, path))
				return;
		for (i = 0; i < nwins; i++)	/* already open: to the front */
			if (wins[i]->ops == &folder_ops && ((struct folder *)wins[i]->data)->vol == vol &&
			    !strcmp(((struct folder *)wins[i]->data)->path, path)) {
				win_present(wins[i]);
				return;
			}
	}
	w = new_win(5 * CELLW + SBW, 3 * CELLH + 4, name, &folder_ops);
	f = calloc(1, sizeof(*f));
	if (!w || !f) {
		free(w);
		free(f);
		return;
	}
	strncpy(f->path, path, sizeof(f->path) - 1);
	f->vol = vol;
	f->sel = -1;
	f->hl = -1;
	f->serial = ++folder_serial;
	f->px = next_place[0];
	f->py = next_place[1];
	f->pw = next_place[2];
	f->ph = next_place[3];
	next_place[2] = 0;
	w->data = f;
	folder_load(f);
	w->flags = WF_GROW;
	w->icon = I_COUNT + WMI_FOLDER;
	/* (a disk's top folder: the disk's icon on its tile) */
	if ((!is_mac(vol) && dicons[vol].path && !strcmp(path, dicons[vol].path)) ||
	    (is_mac(vol) && strchr(path, ':') == path + strlen(path) - 1) || vol == TRASH)
		w->icon = dicons[vol].icon;
	w->minw = CELLW + SBW + f_side(w);
	w->minh = 3 * SBW + 8;
	if (f->loading)				/* (a Mac disk's: when its listing's come) */
		for (i = 0; i < NPEND; i++)
			if (!pend_win[i]) {
				pend_win[i] = w;
				return;
			}
	folder_show(w);
}

static void folder_open(int vol, const char *path, const char *name)
{
	folder_open_ex(vol, path, name, 0);
}

static void files_app(void)
{
	struct win *w = front();

	if (w && w->ops == &folder_ops) {
		struct folder *f = w->data;

		folder_open_ex(f->vol, f->path, w->title, 1);
		return;
	}
	if (dicons[HOME_VOL].state == VS_UNIX)
		folder_open_ex(HOME_VOL, dicons[HOME_VOL].path, dicons[HOME_VOL].name, 1);
	else
		folder_open_ex(0, dicons[0].path, dicons[0].name, 1);
}

/* a folder window, by its serial number (it may have gone meanwhile) */
static struct win *folder_by_serial(int serial)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &folder_ops && ((struct folder *)wins[i]->data)->serial == serial)
			return wins[i];
	for (i = 0; i < NPEND; i++)
		if (pend_win[i] && ((struct folder *)pend_win[i]->data)->serial == serial)
			return pend_win[i];
	return NULL;
}


/* ---- Mac floppies: hfsd (hfs/hfsd.c) does their work ---- */

/*
 * hfsd, an applet of the set's hfsutil, runs as long as we do (where it's
 * there: not on the single disk) and keeps each floppy's Mac volume
 * mounted. We ask it a line at a time and go on; its answers come back
 * through the main loop. The drives are looked at every 2 s (an ioctl on
 * each: is a disk in?); a disk put in is mounted, and shown on the desktop
 * under its name. NuggetInstall and Floppy Saver have the drives while
 * they're open (hold_drives).
 */
#ifdef MACDISK
#define MACFD_STATUS	_IOR(2, 0x60, int)	/* bit 0: a disk in, bit 1: locked */

struct hreq {
	char cmd[300];
	void (*k)(const char *ans, int ctx);	/* each line of the answer */
	int ctx;
};

static pid_t hd_pid;
static int hd_in = -1, hd_out = -1, hd_rn, hq_n, hq_sent, drives_held, have_drive[2];
static int drive_hd;		/* drive 1 is an HD20 on the external port (/dev/hd0) */

/* a drive's device: drive 1 the HD20's when that's there (hfsd's the same) */
static const char *drive_dev(int d)
{
	return d && drive_hd ? "/dev/hd0" : d ? "/dev/fd1" : "/dev/fd0";
}
static char hd_rbuf[320];
#define HQ_N	12
static struct hreq *hq;		/* [HQ_N] */
static long long floppy_at;

static void hd_send(void)
{
	if (hq_sent || !hq_n || hd_in < 0)
		return;
	tl("send", hq[0].cmd);
	write(hd_in, hq[0].cmd, strlen(hq[0].cmd));
	write(hd_in, "\n", 1);
	hq_sent = 1;
}

/* a request: fields joined by tabs (k: told each line of the answer) */
static void hfs_ask(void (*k)(const char *, int), int ctx, const char *a, const char *b,
		    const char *c)
{
	struct hreq *r;

	if (!hq)
		hq = calloc(HQ_N, sizeof(*hq));
	if (hd_in < 0 || !hq || hq_n == HQ_N) {
		if (k)
			k("? err no Mac disk helper", ctx);
		return;
	}
	r = &hq[hq_n++];
	r->cmd[0] = 0;
	cat(r->cmd, sizeof(r->cmd), a, b ? "\t" : "", b ? b : "", c ? "\t" : "", c ? c : "",
	    (char *)0);
#ifdef APPDISK
	pfc_touched(r->cmd);
#endif
	r->k = k;
	r->ctx = ctx;
	hd_send();
}

/* (as hfs_ask, but next -- ahead of those waiting, after the one being
 * done: a read that's waited for, the desktop's picture at the start, not
 * behind the listings asked for as the disk came) */
static void hfs_ask_next(void (*k)(const char *, int), int ctx, const char *a, const char *b,
			 const char *c)
{
	int n = hq_n, was = hq_sent, at = was ? 1 : 0;

	hq_sent = 1;			/* (none sent by asking: the first waiting
					 * would go ahead of it) */
	hfs_ask(k, ctx, a, b, c);
	hq_sent = was;
	if (hq_n == n + 1 && n > at) {
		struct hreq r = hq[n];

		memmove(hq + at + 1, hq + at, (n - at) * sizeof(hq[0]));
		hq[at] = r;
	}
	hd_send();
}

static void hd_read(void)
{
	char b[128];
	int n = read(hd_out, b, sizeof(b)), i;

	if (n <= 0) {			/* gone: no more Mac disks */
		fd_unwatch(hd_out);
		close(hd_out);
		hd_out = -1;
		close(hd_in);
		hd_in = -1;
		return;
	}
	for (i = 0; i < n; i++) {
		struct hreq r;

		if (b[i] != '\n') {
			if (hd_rn < (int)sizeof(hd_rbuf) - 1)
				hd_rbuf[hd_rn++] = b[i];
			continue;
		}
		hd_rbuf[hd_rn] = 0;
		hd_rn = 0;
		if (!hq_n)
			continue;
		if (hd_rbuf[0] == 'e') {		/* a line of a listing */
			if (hq[0].k)
				hq[0].k(hd_rbuf, hq[0].ctx);
			continue;
		}
		tl("done", hd_rbuf);
		r = hq[0];			/* done: the next one goes */
		memmove(hq, hq + 1, (--hq_n) * sizeof(hq[0]));
		hq_sent = 0;
		if (r.k)
			r.k(hd_rbuf, r.ctx);
		hd_send();
	}
}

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

static int ok(const char *a)
{
	return !strncmp(a + 1, "\tok", 3);
}

static int mac_ready(void)
{
	return hd_in >= 0 && !drives_held;
}

#ifdef APPDISK
static void run_clean(void);
#endif

#ifndef PROFILE
/* the hard disk's volume name, read straight off it (its HFS partition's,
 * through the partition map; or the whole disk's): 0 if it hasn't one */
static int hd_vname(char *name)
{
	unsigned char b[512];
	long start = 0, i, n = 1;
	int fd = open("/dev/hd0", O_RDONLY), ok = 0;

	if (fd < 0)
		return 0;
	if (pread(fd, b, 512, 0) == 512 && b[0] == 'E' && b[1] == 'R')
		for (i = 1; i <= n && i < 64; i++) {	/* (the map's entries: blocks 1 on) */
			if (pread(fd, b, 512, i * 512) != 512 || b[0] != 'P' || b[1] != 'M')
				break;
			n = (long)b[4] << 24 | (long)b[5] << 16 | b[6] << 8 | b[7];
			if (!memcmp(b + 48, "Apple_HFS", 10)) {
				start = (long)b[8] << 24 | (long)b[9] << 16 | b[10] << 8 | b[11];
				break;
			}
		}
	if (pread(fd, b, 512, (start + 2) * 512) == 512 && b[0] == 'B' && b[1] == 'D' &&
	    b[0x24] > 0 && b[0x24] <= 27) {
		memcpy(name, b + 0x25, b[0x24]);
		name[b[0x24]] = 0;
		ok = 1;
	}
	close(fd);
	return ok;
}
#endif

static void mount(int d);

static void hfsd_start(void)
{
	int pin[2], pout[2];

#ifdef PROFILE
	static const char helper[] = "/bin/pfs";
#else
	static const char helper[] = "/bin/hfsd";
#endif

	if (access(helper, X_OK) || pipe(pin) < 0)
		return;
	if (pipe(pout) < 0) {
		close(pin[0]);
		close(pin[1]);
		return;
	}
	hd_pid = vfork();
	if (hd_pid == 0) {
		dup2(pin[0], 0);
		dup2(pout[1], 1);
		close(pin[0]);
		close(pin[1]);
		close(pout[0]);
		close(pout[1]);
#ifdef PROFILE
		execl(helper, "pfs", "-s", (char *)0);
#else
		execl(helper, "hfsd", (char *)0);
#endif
		_exit(127);
	}
	close(pin[0]);
	close(pout[1]);
	if (hd_pid < 0) {
		close(pin[1]);
		close(pout[0]);
		return;
	}
	hd_in = pin[1];
	hd_out = pout[0];
	fcntl(hd_in, F_SETFD, FD_CLOEXEC);
	fcntl(hd_out, F_SETFD, FD_CLOEXEC);
	fd_watch(hd_out, hd_read);
#ifdef PROFILE
	run_clean();
	have_drive[0] = !access("/dev/profile", F_OK);
#else
#ifndef NO_FLOPPIES
	have_drive[0] = !access("/dev/fd0", F_OK);
	have_drive[1] = !access("/dev/fd1", F_OK);
#endif
	/* a hard disk (HD20, SCSI): drive 1, before an external floppy --
	 * shown grayed under its name at once, till hfsd has it mounted */
	if (!access("/dev/hd0", F_OK)) {
		have_drive[1] = drive_hd = 1;
		if (hd_vname(dicons[3].name)) {
			dicons[3].icon = I_HD;
			dicons[3].dim = 1;
		}
		mount(1);		/* (now: not at the drives' first look, 2 s on) */
	}
#endif
}

/* the floppies' changes out, hfsd gone (it unmounts them as it goes):
 * before a restart or shutdown, and when we quit */
static void hfsd_stop(void)
{
	if (hd_in < 0)
		return;
	close(hd_in);
	hd_in = -1;
	if (hd_pid > 0)
		waitpid(hd_pid, NULL, 0);
	hd_pid = 0;
}

static void icon_changed(int i)
{
	if (dsel == i && !shown(i))
		dsel = -1;
	repaint(dicon_rect(i));
}

static void close_vol_wins(int vol)
{
	int i;

	for (i = nwins - 1; i >= 0; i--)
		if (wins[i]->ops == &folder_ops && ((struct folder *)wins[i]->data)->vol == vol)
			win_close(wins[i]);
}

#if defined(EDITOR) || defined(PROFILE) || defined(APPDISK)
static void prefs_look(int d);
#endif
#ifdef EDITOR
static void nw_load(int d, int win);
static int net_up(void);
#endif

static void mounted(const char *a, int d)
{
	struct dicon *v = &dicons[2 + d];
	char t[32];

	if (ok(a)) {
		v->state = VS_HFS;
		field(a, 2, v->name, sizeof(v->name));
		v->locked = field(a, 3, t, sizeof(t))[0] == '1';
#ifdef PROFILE
		v->icon = I_HD;
#else
		v->icon = d && drive_hd ? I_HD : I_FLOPPY;
#endif
#if defined(EDITOR) || defined(PROFILE) || defined(APPDISK)
		prefs_look(d);		/* (its desktop pattern, if it keeps one) */
#ifdef FINDER
		trash_look();		/* (its Trash: full or not) */
#endif
#endif
#ifdef APPDISK
		pf_apps_scan(d);	/* (its Applications: the Apps menu's -- grayed
					 * till they're in it: pf_listed) */
		v->dim = 1;
#endif
#ifdef EDITOR
		if (!net_up())		/* (its network settings: connected so) */
			nw_load(d, 0);
#endif
	} else if (!strncmp(a, "m\tnug", 5)) {
		v->state = VS_NUGGET;
		strcpy(v->name, "Nugget disk");
		v->icon = I_FLOPPY;
	} else {
		v->state = VS_OTHER;
		strcpy(v->name, "Unreadable");
		v->icon = I_BADDISK;
	}
#ifdef APPDISK
	if (!ok(a))
#endif
		v->dim = 0;
	icon_changed(2 + d);
}

static void mount(int d)
{
	char n[2] = { '0' + d, 0 };

	dicons[2 + d].state = VS_LOOK;
	hfs_ask(mounted, d, "m", n, NULL);
}

/* every 2 s, while hfsd isn't busy: disks put in (not while a game has the
 * whole screen: a look at a drive is the processor's for a moment, a
 * game's frame late -- a hitch every 2 s; after, the next look sees it) */
static void floppy_tick(void)
{
#ifdef NO_FLOPPIES
	return;
#else
	int d, fd, st;

	if (hd_in < 0 || drives_held || hq_n || loop_ms - floppy_at < 2000 || full_c)
		return;
	floppy_at = loop_ms;
#ifdef PROFILE
	if (have_drive[0] && dicons[2].state == VS_EMPTY)	/* (once, at the start) */
		mount(0);
	return;
#endif
	for (d = 0; d < 2; d++) {
		if (!have_drive[d] || dicons[2 + d].state != VS_EMPTY)
			continue;
		st = 0;
		fd = open(drive_dev(d), O_RDONLY | O_NONBLOCK);
		if (fd >= 0) {
			ioctl(fd, MACFD_STATUS, &st);
			close(fd);
		}
		if (st & 1)
			mount(d);
	}
#endif
}

static void ejected(const char *a, int d)
{
	dicons[2 + d].state = VS_EMPTY;
#ifdef APPDISK
	pf_gone(2 + d);
#endif
	icon_changed(2 + d);
}

static void eject(int i)
{
	char n[2] = { '0' + i - 2, 0 };

#ifdef PROFILE
	return;				/* (the ProFile: never) */
#endif
	if (!is_mac(i) || !shown(i) || (i == 3 && drive_hd))
		return;			/* (nor the HD20) */
	close_vol_wins(i);
	dicons[i].state = VS_LOOK;	/* (not looked at again till it's out) */
	icon_changed(i);
	hfs_ask(ejected, i - 2, "j", n, NULL);
}

/* NuggetInstall's, Floppy Saver's: the drives let go of, then back */
static void hold_drives(void)
{
	int d;

	if (drives_held++ || hd_in < 0)
		return;
	for (d = 0; d < 2; d++)
		if (dicons[2 + d].state != VS_EMPTY) {
			char n[2] = { '0' + d, 0 };

			close_vol_wins(2 + d);
			dicons[2 + d].state = VS_EMPTY;
#ifdef APPDISK
			pf_gone(2 + d);
#endif
			icon_changed(2 + d);
			hfs_ask(NULL, 0, "u", n, NULL);
		}
}

static void release_drives(void)
{
	if (drives_held)
		drives_held--;
	floppy_at = 0;
}

#endif

/* ---- the Wait box, as a window of its own (nothing else can be done) ---- */

static void waitw_draw(struct win *w, struct rect r)
{
	int y, tw = 60, th = 50, tx = w->x + 16, ty = w->y + (WAIT_H - th) / 2;

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	rect(w->x, w->y, w->w, WAIT_H, BLACK);
	rect(w->x + 3, w->y + 3, w->w - 6, WAIT_H - 6, BLACK);
	rect(w->x + 4, w->y + 4, w->w - 8, WAIT_H - 8, BLACK);
	for (y = 0; y < th; y++) {
		int half = (tw / 2) * (th - 1 - y) / (th - 1);

		fill(tx + tw / 2 - half, ty + y, min(tx + tw / 2 + half + 1, tx + tw), ty + y + 1, BLACK);
	}
	text(tx + (tw - str_w("Wait")) / 2, ty + 3, "Wait", WHITE);
	text(tx + tw + 20, w->y + (WAIT_H - font_h) / 2, w->title, BLACK);
}

static const struct win_ops waitw_ops = { waitw_draw };

static struct win *wait_open(const char *msg)
{
	/* (as wide as its message needs: "Opening Great Borrow Car 6..."
	 * ran past the edge) */
	struct win *w = new_win(max(WAIT_W, 16 + 60 + 20 + str_w(msg) + 20), WAIT_H, msg, &waitw_ops);

	if (!w)
		return NULL;
	w->flags = WF_PLAIN | WF_MODAL | WF_NOMOVE;
	w->x = (SW - w->w) / 2;
	w->y = (SH - WAIT_H) / 2;
	win_add(w);
	return w;
}

#ifdef MACDISK
static struct win *init_wait;

static void init_done(const char *a, int d)
{
	char w[100], m[160];

	if (init_wait)
		win_close(init_wait);
	init_wait = NULL;
	if (!ok(a)) {
		m[0] = 0;
		cat(m, sizeof(m), "Initializing failed (", field(a, 2, w, sizeof(w)),
		    ").\nIf the disk is locked, unlock it and try again.", (char *)0);
		alert(m, "OK", NULL, NULL);
	}
	mount(d);
}

static int init_drive;

static void init_ok(int yes)
{
	char n[2] = { '0' + init_drive, 0 };

	if (!yes)
		return;
	close_vol_wins(2 + init_drive);
	dicons[2 + init_drive].state = VS_LOOK;
	init_wait = wait_open("Initializing...");
#ifdef PROFILE
	hfs_ask(init_done, init_drive, "v", n, "ProFile");
#else
	hfs_ask(init_done, init_drive, "v", n, "Untitled");
#endif
}

static void initialize(int i)
{
	struct dicon *v = &dicons[i];
	char m[200];

	if (!is_mac(i) || !shown(i))
		return;
	init_drive = i - 2;
	m[0] = 0;
#ifdef PROFILE
	if (v->state == VS_HFS)
		cat(m, sizeof(m), "Erase everything on \"", v->name, "\"?\nThe files and folders on it "
		    "will be lost.", (char *)0);
	else
		cat(m, sizeof(m), "The ProFile's files couldn't be read.\nInitialize them? "
		    "Everything there will be erased.", (char *)0);
	alert(m, "Cancel", v->state == VS_HFS ? "Erase" : "Initialize", init_ok);
	return;
#endif
	if (v->state == VS_HFS)
		cat(m, sizeof(m), "Erase the disk \"", v->name, "\"?\nEverything on it will be lost.",
		    (char *)0);
	else if (v->state == VS_NUGGET)
		cat(m, sizeof(m), "This is a Nugget Linux disk, not a Mac disk.\nInitialize it as a "
		    "Mac disk? Nugget Linux\non it will be erased.", (char *)0);
	else
		cat(m, sizeof(m), "This disk couldn't be read as a Mac disk.\nInitialize it? "
		    "Everything on it will be erased.", (char *)0);
	alert(m, "Cancel", v->state == VS_HFS ? "Erase" : "Initialize", init_ok);
}

/* a Mac folder's listing: an item a line ("e K TYPE CREATOR SIZE NAME") */
static int listed_vol = 2;		/* (a Trash listing's disk: trash_listed0, 1) */
static void listed(const char *a, int serial)
{
	struct win *w = folder_by_serial(serial);
	struct folder *f;
	char k[4], name[40];

	if (!w)
		return;
	f = w->data;
	if (a[0] == 'e') {
		struct item *it;
		char sz[12];

		field(a, 1, k, sizeof(k));
		field(a, 5, name, sizeof(name));
#ifdef FINDER
		if (name[0] == '.')		/* (the Trash's own folder, and such) */
			return;
#endif
		it = add_item(f, name, k[0] == 'd' ? K_FOLDER : k[0] == 't' ? K_TEXT :
			      nug_app_line(a, k) ? K_MACAPP : K_FILE);
		if (it && f->vol == TRASH)
			it->vol = listed_vol;	/* (that disk's Trash) */
#ifdef WALLPICS
		{
			char ty[6];	/* (a MacPaint document: Scribble's to open) */

			if (it && it->kind == K_FILE && !strcmp(field(a, 2, ty, sizeof(ty)), wpt(T_PNTG)))
				it->sicon = 1;
		}
#endif
		field(a, 4, sz, sizeof(sz));
		if (it && k[0] != 'd' && sz[0] >= '0' && sz[0] <= '9') {
			int q;

			it->size = 0;
			for (q = 0; sz[q] >= '0' && sz[q] <= '9'; q++)
				it->size = it->size * 10 + sz[q] - '0';
		}
		return;
	}
	f->loading = 0;
	sort_items(f);
	{
		int i;

		for (i = 0; i < NPEND; i++)	/* (its window waited for this: shown now) */
			if (pend_win[i] == w) {
				pend_win[i] = NULL;
				folder_show(w);
				return;
			}
	}
	clamp_scroll(w);
	win_redraw(w);
}

static void mac_list(struct folder *f)
{
	char loc[130] = "@0";

	loc[1] = '0' + f->vol - 2;
	strncat(loc, f->path, sizeof(loc) - 3);
	f->loading = 1;
	hfs_ask(listed, f->serial, "l", loc, NULL);
}

/* a Mac disk's file opened: text, a copy in /tmp to read */
static char view_title[32];

static void viewed(const char *a, int ctx)
{
	char w[100], m[160];

	if (ok(a)) {
		run_in_terminal("more ", "/tmp/.view", view_title);
		return;
	}
	m[0] = 0;
	cat(m, sizeof(m), "The file couldn't be read (", field(a, 2, w, sizeof(w)), ").", (char *)0);
	alert(m, "OK", NULL, NULL);
}

#ifdef APPDISK
/*
 * A program on the ProFile: copied to the RAM disk (/tmp/.runN-name), run
 * there in a terminal, deleted when the terminal closes. pfs makes the copy at its full size first,
 * so ramfs keeps it in one piece and the program's code runs from it, as
 * from the root: no second copy loaded.
 */
static char run_path[64], run_title[32];
static char run_arg[170];		/* (for an app: a document for it to open) */
static char run_loc[80];		/* (where on the ProFile it's from) */
static int run_n, run_slot = -1, run_retry;
static struct win *run_wait;
/* the Wait box kept up from the copy till the app's first window opens
 * (an app makes its pictures and the rest first: gone, it seemed to have
 * crashed) */
static struct win *pending_wait, *launch_wait;
static struct appc *launch_app;
static long long launch_t;

static void launch_wait_done(void)
{
	if (launch_wait)
		win_close(launch_wait);
	launch_wait = NULL;
	launch_app = NULL;
}

/*
 * The apps' copies, kept: an app's copy (/tmp/.runcK-Name) stays on the
 * RAM disk after it quits, so opening it again skips the copy -- most of
 * the wait -- and a second of it runs from the same copy, so its code is
 * shared (it needs only its data). Kept while nothing needs the room: an
 * app that can't start, or a copy that can't be made, has the unused ones
 * deleted and is tried again; and at most PFC_KEEP of them unused. A
 * change to the ProFile there (a copy onto it, a delete, a rename, a
 * disk going) forgets them.
 */
#define NPFC		6
#ifdef NO_FLOPPIES
#define PFC_KEEP	0		/* unlink exited /tmp/.runc* copies immediately to save RAMfs */
#else
#define PFC_KEEP	(96 * 1024)
#endif
static struct pfc {
	char loc[80];			/* ProFile:folder:name; "" a free slot */
	char path[48];
	long size;
	unsigned used;			/* (when last opened: the oldest goes first) */
} pfc[NPFC];
static unsigned pfc_clock;
static int pfc_busy(const char *path);	/* (an app runs from it) */
static void pfc_orphan(const char *path);	/* (deleted when it ends) */

static void pfc_drop(struct pfc *e)
{
	if (!e->loc[0])
		return;
	if (pfc_busy(e->path))
		pfc_orphan(e->path);
	else
		unlink(e->path);
	e->loc[0] = 0;
}

/* all of them deleted, those apps run from too (they're loaded: the
 * file's only for the next start) -- an app asked for room */
static void pfc_room(void)
{
	int i;

	for (i = 0; i < NPFC; i++)
		if (pfc[i].loc[0]) {
			unlink(pfc[i].path);
			pfc[i].loc[0] = 0;
		}
}

/* the copies no app runs from, deleted (but keep's): how many */
static int pfc_free_unused(const char *keep)
{
	int i, n = 0;

	for (i = 0; i < NPFC; i++)
		if (pfc[i].loc[0] && !pfc_busy(pfc[i].path) && (!keep || strcmp(keep, pfc[i].path))) {
			pfc_drop(&pfc[i]);
			n++;
		}
	return n;
}

/* MemAvailable (free, and the page cache that can go), in bytes (-1: unknown) */
static long mem_free(void)
{
	char b[200], *q;
	int fd = open("/proc/meminfo", O_RDONLY), n;

	if (fd < 0)
		return -1;
	n = read(fd, b, sizeof(b) - 1);
	close(fd);
	if (n <= 0)
		return -1;
	b[n] = 0;
	if (!(q = strstr(b, "MemAvailable:")))
		return -1;
	return atol(q + 13) * 1024;
}

/* the unused ones kept to PFC_KEEP, and while MemAvailable stays over
 * PFC_FREE, the oldest deleted first */
#define PFC_FREE	(32 * 1024)
/* (an app started with less available than this uses its copy up: ran_go) */
#define PFC_ROOMY	(160 * 1024)
static void pfc_trim(void)
{
	long fr = mem_free();

	for (;;) {
		long t = 0;
		int i, old = -1;

		for (i = 0; i < NPFC; i++)
			if (pfc[i].loc[0] && !pfc_busy(pfc[i].path)) {
				t += pfc[i].size;
				if (old < 0 || pfc[i].used < pfc[old].used)
					old = i;
			}
		if (old < 0 || (t <= PFC_KEEP && (fr < 0 || fr >= PFC_FREE)))
			return;
		if (fr >= 0)
			fr += pfc[old].size;
		pfc_drop(&pfc[old]);
	}
}

/* a request for the disk helper: if it changes the ProFile where a copy
 * came from (or the disk goes), that copy's forgotten */
static void pfc_touched(const char *cmd)
{
	char f[3][90];
	int i, k, n;

	if (cmd[0] == 'u' || cmd[0] == 'j') {
		for (i = 0; i < NPFC; i++)
			pfc_drop(&pfc[i]);
		return;
	}
	if (!strchr("cxrkf", cmd[0]))
		return;
	for (k = 0; k < 3; k++)
		field(cmd, k, f[k], sizeof(f[k]));
	for (k = cmd[0] == 'c' ? 2 : 1; k < 3; k++) {	/* (a copy: only its target) */
		if (f[k][0] != '@' || !f[k][1])
			continue;
		n = strlen(f[k]);	/* (with its drive: pfc's locs have theirs) */
		for (i = 0; i < NPFC; i++)
			if (pfc[i].loc[0] && !strncasecmp(pfc[i].loc, f[k], n) &&
			    (!pfc[i].loc[n] || pfc[i].loc[n] == ':'))
				pfc_drop(&pfc[i]);
	}
}

#ifdef ROOMCHECK
/*
 * Room for an app, looked for before it starts. The Plus has no MMU: a
 * program's memory can't be moved, and each of its pieces needs a free
 * one as big, a power of two (its copy on the RAM disk, then its data,
 * bss and stack; its code runs from the copy). Short, the kept copies are
 * deleted; still short, Free Memory is offered: the desktop quits and
 * starts again, giving back all its own pieces, scattered across memory
 * -- the app started first, then its folder windows opened where they
 * were.
 */
static int apps_open(void);
static void room_ok(int yes);
static void again_ready(int vol);
static int again_run;			/* (the app being started after Free Memory: not offered again) */
static char room_loc[170], room_name[32], room_arg[160];

static unsigned long pow2_up(unsigned long n)
{
	unsigned long b = 4096;

	if (free_runs < 0)
		free_run();
	if (free_runs)		/* (any run of pages will do: whole pages) */
		return (n + 4095) & ~4095UL;

	while (b < n)
		b <<= 1;
	return b;
}

/* the piece its data, bss and stack take (binfmt_flat's), 0 unknown */
static unsigned long app_data_need(const char *path)
{
	unsigned char h[40];
	unsigned long v[9], extra;
	int fd = open(path, O_RDONLY), n, i;

	if (fd < 0)
		return 0;
	n = read(fd, h, sizeof(h));
	if (n >= 24 && !memcmp(h, "NFAT", 4)) {
		unsigned long off0 = (unsigned long)h[8] << 24 | (unsigned long)h[9] << 16 |
				     h[10] << 8 | h[11];
		unsigned long off2 = (unsigned long)h[16] << 24 | (unsigned long)h[17] << 16 |
				     h[18] << 8 | h[19];
#ifdef __mc68020__
		unsigned long off = off2 ? off2 : off0;
#else
		unsigned long off = off0;
#endif
		n = (off && lseek(fd, off, SEEK_SET) == (off_t)off) ? read(fd, h, sizeof(h)) : 0;
	}
	close(fd);
	if (n < 40 || memcmp(h, "bFLT", 4))
		return 0;
	/* (rev, entry, data_start, data_end, bss_end, stack, reloc_start,
	 * reloc_count, flags) */
	for (i = 0; i < 9; i++)
		v[i] = (unsigned long)h[4 * i + 4] << 24 | (unsigned long)h[4 * i + 5] << 16 |
		       h[4 * i + 6] << 8 | h[4 * i + 7];
	extra = v[4] - v[3] + v[5];
	if (v[7] * 4 > extra)
		extra = v[7] * 4;
	return pow2_up(v[3] - v[2] + extra + 512);	/* (and its arguments, on its stack) */
}

/* the largest piece free, the kept copies (but keep) deleted if it's
 * less than need */
static unsigned long room_have(unsigned long need, const char *keep)
{
	unsigned long b = block_largest();

	if (b >= need || !pfc_free_unused(keep))
		return b;
	return block_largest();
}

/* short: Free Memory offered (the app to start the run_ one) */
static void room_ask(unsigned long need, unsigned long have)
{
	char m[300], a[12], b[12];

	strcpy(room_loc, run_loc);
	strcpy(room_name, run_title);
	strcpy(room_arg, run_arg);
	put_num(a, need / 1024, 0)[0] = 0;
	put_num(b, have / 1024, 0)[0] = 0;
	m[0] = 0;
	cat(m, sizeof(m), "Not enough memory for \"", run_title, "\": it needs ", a,
	    " KB in one piece, and the largest free is ", b, " KB.\n",
	    "Free Memory starts the desktop again to make room", apps_open() ?
	    "; open apps and terminals will quit." : ".", (char *)0);
	alert(m, "Cancel", "Free Memory", room_ok);
}
#endif

static void ran_go(void);
static void again_after(void);

static void ran(const char *a, int ctx)
{
	char w[100], m[200];

	if (ok(a)) {			/* (its Wait box: the app's, if it starts) */
		pending_wait = run_wait;
		run_wait = NULL;
		ran_go();
		if (pending_wait)
			win_close(pending_wait);
		pending_wait = NULL;
		return;
	}
	if (run_wait)
		win_close(run_wait);
	run_wait = NULL;
	if (!ok(a)) {
		unlink(run_path);
		if (!run_retry && pfc_free_unused(NULL)) {	/* (room made: again) */
			char l[170];

			run_retry = 1;
			strcpy(l, run_loc);
			m[0] = 0;
			cat(m, sizeof(m), "Opening ", run_title, "...", (char *)0);
			run_wait = wait_open(m);
			hfs_ask(ran, 0, "c", l, run_path);
			return;
		}
		run_slot = -1;
		m[0] = 0;
		cat(m, sizeof(m), "\"", run_title, "\" couldn't be copied to the RAM disk to run (",
		    field(a, 2, w, sizeof(w)), ").", (char *)0);
		alert(m, "OK", NULL, NULL);
		again_after();
		return;
	}
	ran_go();
}

static int app_launch_pf(const char *path, const char *run);

/* its copy there: run */
static void ran_go1(void)
{
	char m[200];
	int slot = run_slot;

	run_slot = -1;
	if (is_app_file(run_path)) {	/* (one of the SDK's: its copy kept, or deleted as it ends) */
		struct stat st;
#ifdef ROOMCHECK
		/* (its data's piece: a second of it, the code's shared) */
		unsigned long need = app_data_need(run_path), have;

		if (need && (have = room_have(need, run_path)) < need && !again_run) {
			if (slot >= 0 && !pfc[slot].loc[0]) {	/* (the copy kept, for after) */
				strcpy(pfc[slot].loc, run_loc);
				strcpy(pfc[slot].path, run_path);
				pfc[slot].size = stat(run_path, &st) == 0 ? st.st_size : 0;
			} else if (slot < 0)
				unlink(run_path);
			room_ask(need, have);
			return;
		}
#endif

		if (slot >= 0 && !pfc[slot].loc[0]) {	/* (a new copy: kept) */
			strcpy(pfc[slot].loc, run_loc);
			strcpy(pfc[slot].path, run_path);
			pfc[slot].size = stat(run_path, &st) == 0 ? st.st_size : 0;
		}
		if (slot >= 0)
			pfc[slot].used = ++pfc_clock;
		app_arg = run_arg[0] ? run_arg : NULL;
#ifdef PROFILE		/* (the Lisa) */
		/*
		 * Short of memory, the copy is used up as the app starts (marked
		 * with the sticky bit): its code becomes the app's own memory,
		 * which the kernel can move and swap with it (the RAM disk's can
		 * be neither: fs/ramfs/file-nommu.c), and the copy's deleted. A
		 * second of it, or plenty of room, runs from the copy as before.
		 */
		{
			long fr = mem_free();

			if (fr >= 0 && fr < PFC_ROOMY && !pfc_busy(run_path) &&
			    stat(run_path, &st) == 0 && chmod(run_path, (st.st_mode & 07777) | S_ISVTX) == 0) {
				app_launch_pf(run_path, NULL);
				unlink(run_path);
				if (slot >= 0)
					pfc[slot].loc[0] = 0;
				run_arg[0] = 0;
				pfc_trim();
				return;
			}
		}
#endif
		if (app_launch_pf(run_path, slot >= 0 ? NULL : run_path) < 0 && slot < 0)
			unlink(run_path);
		run_arg[0] = 0;
		pfc_trim();
		return;
	}
	if (slot >= 0 && pfc[slot].loc[0])	/* (was an app's: no longer) */
		pfc[slot].loc[0] = 0;
	pfc_free_unused(NULL);		/* (a shell program: the room's its) */
	/* (deleted when its window closes: an rm here may find no room to start) */
	m[0] = 0;
	cat(m, sizeof(m), "'", run_path, "'; echo; echo '(press Return)'; read x", (char *)0);	/* (quoted: "Chuck-a Puck") */
	term_run = run_path;
	new_terminal_cmd(m, run_title);
	if (term_run) {			/* (no terminal) */
		unlink(run_path);
		term_run = NULL;
	}
}

static void ran_go(void)
{
	ran_go1();
	again_after();
}

/*
 * A program on the ProFile (loc: ProFile:folder:name), run: copied to the
 * RAM disk and run from there (an app as one, arg its argument: a document
 * to open). One at a time (its copy's on its way).
 */
static void pf_run(const char *loc, const char *name, const char *arg)
{
	char l[170] = "@0", n[12], m[100];
	struct stat st;
	int i;

	if (app_activate_name(name))
		return;
	if (run_wait)			/* (another on its way: one at a time) */
		return;
	/* (loc "@N..." on drive N, else the apps disk's) */
	if (loc[0] == '@')
		l[0] = 0;
	else
		pf_at(l);
	cat(l, sizeof(l), loc, (char *)0);
	loc = l;
	run_title[0] = 0;
	strncpy(run_title, name, sizeof(run_title) - 1);
	run_arg[0] = 0;
	if (arg)
		strncpy(run_arg, arg, sizeof(run_arg) - 1);
	run_loc[0] = 0;
	strncpy(run_loc, loc, sizeof(run_loc) - 1);
	run_retry = 0;
	run_slot = -1;
	for (i = 0; i < NPFC; i++)	/* (its copy kept: run that) */
		if (pfc[i].loc[0] && !strcasecmp(pfc[i].loc, loc)) {
			struct stat ch;

			if (stat(pfc[i].path, &st) < 0) {
				pfc[i].loc[0] = 0;
				break;
			}
			/* (the shell's pfs changed the ProFile since it was made:
			 * it may be out of date, so a new copy) */
			if (stat("/tmp/.pfs-changed", &ch) == 0 && ch.st_mtime >= st.st_mtime) {
				pfc_drop(&pfc[i]);
				break;
			}
			strcpy(run_path, pfc[i].path);
			run_slot = i;
			ran_go();
			return;
		}
	for (i = 0; i < NPFC && run_slot < 0; i++)	/* a slot for its copy */
		if (!pfc[i].loc[0])
			run_slot = i;
	for (i = 0; i < NPFC && run_slot < 0; i++)	/* (or the oldest unused one's) */
		if (!pfc_busy(pfc[i].path) && (run_slot < 0 || pfc[i].used < pfc[run_slot].used))
			run_slot = i;
	if (run_slot >= 0)
		pfc_drop(&pfc[run_slot]);
	run_path[0] = 0;
	if (run_slot >= 0) {
		put_num(n, run_slot, 0)[0] = 0;
		cat(run_path, sizeof(run_path), "/tmp/.runc", n, "-", name, (char *)0);
	} else {			/* (every slot's in use: a copy of its own) */
		put_num(n, ++run_n, 0)[0] = 0;
		cat(run_path, sizeof(run_path), "/tmp/.run", n, "-", name, (char *)0);
	}
#ifdef ROOMCHECK
	{	/* (its copy's piece: the file's size, from the disk's listing) */
		int k = pf_find(name);
		unsigned long need = k >= 0 ? pow2_up(pf_size[k]) : 0, have;

		if (need && (have = room_have(need, NULL)) < need && !again_run) {
			run_slot = -1;
			room_ask(need, have);
			return;
		}
	}
#endif
	m[0] = 0;
	cat(m, sizeof(m), "Opening ", name, "...", (char *)0);
	run_wait = wait_open(m);
	hfs_ask(ran, 0, "c", l, run_path);
}

/* the ProFile's apps (its Applications folder's programs), read when it
 * mounts: for the Apps menu, Settings..., and apps that open others */

static int pf_find(const char *name);

/* (the apps the disk vol holds) */
static int pf_count(int vol)
{
	int i, n = 0;

	for (i = 0; i < npf; i++)
		n += pf_from[i] == vol;
	return n;
}

/* (ctx: the folder, 0 Applications, 1 Games; and the disk, times 16) */
static void pf_listed(const char *a, int ctx)
{
	char k[4], name[32];
	int dir = ctx & 15, vol = ctx >> 4;

	if (a[0] != 'e') {
		if (dir == 1 && dicons[vol].dim) {	/* (the last of them: the disk's ready) */
			dicons[vol].dim = 0;
			icon_changed(vol);
		}
#ifdef ROOMCHECK
		if (dir == 1)
			again_ready(vol);
#endif
		return;
	}
	if (npf == NPF)
		return;
	field(a, 1, k, sizeof(k));
	if (!nug_app_line(a, k))
		return;
	field(a, 5, name, sizeof(name));
	if (pf_find(name) >= 0)		/* (on both: the first's) */
		return;
	/* (the apps disk: the one with Applications, else any with apps) */
	if (dir == 0 || dicons[pf_vol].state != VS_HFS || !pf_count(pf_vol))
		pf_vol = vol;
	pf_dir[npf] = dir;
	pf_from[npf] = vol;
	{
		char sz[12];

		field(a, 4, sz, sizeof(sz));
		pf_size[npf] = atol(sz);
	}
	strcpy(pf_apps[npf++], name);
	dock_dirty = 1;
}

/* (the disk vol's apps out of the list) */
static void pf_drop(int vol)
{
	int i, k;

	for (i = k = 0; i < npf; i++)
		if (pf_from[i] != vol) {
			if (k != i) {
				strcpy(pf_apps[k], pf_apps[i]);
				pf_size[k] = pf_size[i];
				pf_dir[k] = pf_dir[i];
				pf_from[k] = pf_from[i];
			}
			k++;
		}
	npf = k;
}

/* (a disk's apps, as it mounts: the Plus's, from both drives' -- the
 * Apps floppy in one, the Games in the other, say) */
static void pf_apps_scan(int d)
{
	char loc[80] = "@0";
	int vol = 2 + d;

	dock_dirty = 1;
	pf_drop(vol);
	loc[1] = '0' + d;
	cat(loc, sizeof(loc), dicons[vol].name, ":Applications", (char *)0);
	hfs_ask(pf_listed, 0 | vol << 4, "l", loc, NULL);
	loc[2] = 0;			/* (and the games: no folder, no games) */
	cat(loc, sizeof(loc), dicons[vol].name, ":Games", (char *)0);
	hfs_ask(pf_listed, 1 | vol << 4, "l", loc, NULL);
}

/* a disk gone: its apps too; if it was the apps disk, the other drive's now */
static void pf_gone(int vol)
{
	int o = vol == 2 ? 3 : 2;

	dock_dirty = 1;
	pf_drop(vol);
	if (vol == pf_vol && o < NDICONS && dicons[o].state == VS_HFS)
		pf_vol = o;
}

/* an app's place: "@N" and its disk's Folder:Name */
static void pf_loc(int i, char *l, int n)
{
	l[0] = '@';
	l[1] = '0' + pf_from[i] - 2;
	l[2] = 0;
	cat(l, n, dicons[(int)pf_from[i]].name, ":", pf_dirs[(int)pf_dir[i]], ":", pf_apps[i], (char *)0);
}

/* "@N" and the apps disk's drive, for its locations */
static void pf_at(char *l)
{
	l[0] = '@';
	l[1] = '0' + pf_vol - 2;
	l[2] = 0;
}

/* the ProFile's app of that name: its index, else -1 (pf_has: there?) */
static int pf_find(const char *name)
{
	int i;

	for (i = 0; i < npf; i++)
		if (!strcasecmp(pf_apps[i], name))
			return i;
	return -1;
}

static int pf_has(const char *name)
{
	return pf_find(name) >= 0;
}

static void pf_app_open(const char *name)
{
	char loc[80];

	int i = pf_find(name);

	if (i < 0 || dicons[(int)pf_from[i]].state != VS_HFS) {
		char m[80];

		m[0] = 0;
#ifdef PROFILE
		cat(m, sizeof(m), "\"", name, "\" isn't on the ProFile.", (char *)0);
#else
		cat(m, sizeof(m), "\"", name, "\" isn't on a disk in a drive.\nPut in the Applications disk.", (char *)0);
#endif
		alert(m, "OK", NULL, NULL);
		return;
	}
	pf_loc(i, loc, sizeof(loc));
	pf_run(loc, name, NULL);
}

/*
 * A text file opened: in NugEdit, the ProFile's (an app: copied to the
 * RAM disk and run as the ProFile's programs are, the document its
 * argument -- a Unix path, or ProFile:folder:name), if it's there; else
 * read in a terminal (more), as before.
 */
static void ed_open(const char *doc, int unix_, const char *title)
{
	char loc[80];

	if (pf_has("NugEdit") && dicons[(int)pf_from[pf_find("NugEdit")]].state == VS_HFS) {
		pf_loc(pf_find("NugEdit"), loc, sizeof(loc));
		pf_run(loc, "NugEdit", doc);
		return;
	}
	if (unix_)			/* (a Unix file: read where it is) */
		run_in_terminal("more ", doc, title);
	else {				/* (the ProFile's: a copy, to read) */
		char l[170] = "@0";

		strncpy(view_title, title, sizeof(view_title) - 1);
		unlink("/tmp/.view");
		cat(l, sizeof(l), doc, (char *)0);
		hfs_ask(viewed, 0, "c", l, "/tmp/.view");
	}
}

/* a picture (.pbm; a MacPaint document, .pntg or a Mac disk's typed
 * PNTG: typed) opened: in Scribble, the ProFile's, if it's there */
static int pic_open(const char *doc, const char *name, int typed)
{
	const char *dot = strrchr(name, '.');
	char loc[80];

	if (!typed && (!dot || (strcasecmp(dot, ".pbm")
#ifdef WALLPICS
				&& strcasecmp(dot + 1, wpt(T_PNTG))
#endif
				)))
		return 0;
	if (!pf_has("Scribble") ||
	    dicons[(int)pf_from[pf_find("Scribble")]].state != VS_HFS)
		return 0;
	pf_loc(pf_find("Scribble"), loc, sizeof(loc));
	pf_run(loc, "Scribble", doc);
	return 1;
}

/* doc: a Unix path (unix 1) or ProFile:... */
static void edit_text(const char *doc, int unix_, const char *title)
{
	ed_open(doc, unix_, title);
}

/* what an earlier desktop left running there */
static void run_clean(void)
{
	DIR *d = opendir("/tmp");
	struct dirent *de;
	char p[80];

	if (!d)
		return;
	while ((de = readdir(d)))
		if (!strncmp(de->d_name, ".run", 4) && strlen(de->d_name) < 70) {
			strcpy(p, "/tmp/");
			strcat(p, de->d_name);
			unlink(p);
		}
	closedir(d);
}
#endif

static void mac_open_file(struct folder *f, struct item *it)
{
	char loc[170] = "@0", m[100];

#ifdef APPDISK
	if (it->kind == K_MACAPP) {
		char n[12];
#ifdef PROFILE
		const struct app *a = builtin(it->name);

		if (a) {		/* (one of ours, as a disk's own) */
			run_builtin_app(a);
			return;
		}
#endif
		(void)n;
		loc[1] = '0' + f->vol - 2;
		child_of(f->vol, loc + 2, f->path, it->name);
		pf_run(loc, it->name, NULL);
		return;
	}
	loc[1] = '0' + f->vol - 2;
	child_of(f->vol, loc + 2, f->path, it->name);
	if (pic_open(loc + 2, it->name, it->kind == K_FILE && it->sicon))
		return;
#endif
	if (it->kind != K_TEXT) {
		m[0] = 0;
#ifdef PROFILE
		cat(m, sizeof(m), "\"", it->name, "\" can't be opened.", (char *)0);
#else
		cat(m, sizeof(m), "\"", it->name, "\" is a Mac file: Nugget Linux can't open it.",
		    (char *)0);
#endif
		alert(m, "OK", NULL, NULL);
		return;
	}
	loc[1] = '0' + f->vol - 2;
	child_of(f->vol, loc + 2, f->path, it->name);
#ifdef EDITOR
	if (!builtin_activate("NugEdit"))
		nugedit_open(f->vol - 2, loc + 2);
	return;
#endif
#ifdef PROFILE
	edit_text(loc + 2, 0, it->name);
	return;
#endif
	strncpy(view_title, it->name, sizeof(view_title) - 1);
	unlink("/tmp/.view");
	hfs_ask(viewed, 0, "c", loc, "/tmp/.view");
}
#else
static int ok(const char *a) { (void)a; return 0; }
static char *field(const char *s, int n, char *out, int lim)
{ (void)s; (void)n; if (lim > 0) out[0] = 0; return out; }
static void hfs_ask(void (*k)(const char *, int), int ctx, const char *c, const char *a, const char *b)
{ (void)k; (void)ctx; (void)c; (void)a; (void)b; }
static void hold_drives(void) { }
static void release_drives(void) { }
static int mac_ready(void) { return 0; }
static void hfsd_stop(void) { }
static void mac_list(struct folder *f) { (void)f; }
static void mac_open_file(struct folder *f, struct item *it) { (void)f; (void)it; }
#endif

/* ---- jobs: a command run, and what's done when it ends ---- */

#define NJOBS	2
static struct { pid_t pid; void (*k)(int ok); } jobs[NJOBS];

static int job_run(void (*k)(int ok), const char *prog, const char *a1, const char *a2,
		   const char *a3)
{
	int i;
	pid_t p;

	for (i = 0; i < NJOBS && jobs[i].pid; i++)
		;
	if (i == NJOBS)
		return -1;
	p = vfork();
	if (p == 0) {
		execl(prog, prog, a1, a2, a3, (char *)0);
		_exit(127);
	}
	if (p < 0)
		return -1;
	jobs[i].pid = p;
	jobs[i].k = k;
	return 0;
}

/* (the main loop: each child that's ended) */
static void job_reaped(pid_t p, int st)
{
	int i;

	for (i = 0; i < NJOBS; i++)
		if (jobs[i].pid == p) {
			void (*k)(int) = jobs[i].k;

			jobs[i].pid = 0;
			if (k)
				k(WIFEXITED(st) && WEXITSTATUS(st) == 0);
		}
}

/* a volume's windows read again (after a change) */
static void refresh_vol(int vol)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &folder_ops && ((struct folder *)wins[i]->data)->vol == vol) {
			struct folder *f = wins[i]->data;

			f->n = 0;
			f->sel = -1;
			folder_load(f);
			clamp_scroll(wins[i]);
			win_redraw(wins[i]);
		}
}

/* a place, as hfsd takes it: a Unix path, or "@D" and a Mac path */
static void loc_of(int vol, const char *path, char *out)
{
	if (is_mac(vol)) {
		out[0] = '@';
		out[1] = '0' + vol - 2;
		strcpy(out + 2, path);
	} else
		strcpy(out, path);
}

static int writable(int vol)
{
	return vol == 1 || (vol == HOME_VOL && dicons[HOME_VOL].state == VS_UNIX) ||
#ifdef NO_HFS
	       (vol == APPS_VOL && dicons[APPS_VOL].state == VS_UNIX) ||
#endif
	       (is_mac(vol) && dicons[vol].state == VS_HFS && !dicons[vol].locked);
}

/* ---- dragging icons: copy, move, delete (the Trash), eject ---- */

static struct drag {
	int active, moving;		/* pressed on an icon; and moved off it */
	int serial, item;		/* a folder's item (serial: its window), */
	int desk;			/* or a desktop icon (-1: not) */
	int x0, y0, ox, oy, lx, ly;	/* where it started; the outline's offset, where it is */
	int hl_desk, hl_serial, hl_item;	/* what's shown taking it */
	int keep;			/* (pressed on one of several selected: kept so,
					 * unless it's let go without a drag) */
	int box, bx, by;		/* (a box drawn on a folder's empty space, from) */
} drag = { 0 };

/* the drop being done (its steps answered one after another) */
static struct drop {
	int fvol, tvol, kind;
	char from[180], to[200], name[32];
	struct win *wait;
	u8 copy;			/* copy even within the same disk (paste's Copy) */
	u8 result;			/* (its outcome: 1 done, for a queued cut's delete) */
} dp;

static int drag_hl(void) { return drag.active ? drag.hl_desk : -1; }

#ifdef FINDER
static void drag_keep(void) { drag.keep = 1; }

static void drag_box(struct folder *f)
{
	drag_start(NULL, -1, -1);
	drag.serial = f->serial;
	drag.box = 1;
	drag.bx = mx;
	drag.by = my;
}
#endif

static void drag_start(struct win *w, int item, int desk)
{
	drag.active = 1;
	drag.moving = 0;
	drag.serial = w ? ((struct folder *)w->data)->serial : 0;
	drag.item = item;
	drag.desk = desk;
	drag.x0 = mx;
	drag.y0 = my;
	drag.hl_desk = -1;
	drag.hl_serial = 0;
	drag.hl_item = -1;
	drag.keep = drag.box = 0;
	if (w) {
		int x, y;

		item_pos(w, item, &x, &y);
		drag.ox = x + (CELLW - 32) / 2 - mx;
		drag.oy = y - my;
	} else if (desk >= 0) {
		drag.ox = dix(desk) + (DIW - 32) / 2 - mx;
		drag.oy = diy(desk) - my;
	}
}

/* the front folder window under x, y (or NULL), and the desktop icon */
static struct win *drop_window(int x, int y, int *desk)
{
	int i;

	*desk = -1;
	for (i = nwins - 1; i >= 0; i--)
		if (!wins[i]->tile && !wins[i]->shaded && r_in(w_outer(wins[i]), x, y)) {
			struct win *w = wins[i], *from = drag.serial ? folder_by_serial(drag.serial) : NULL;

			if (w->ops != &folder_ops || !r_in(w_content(w), x, y))
				return NULL;
			/* (the Trash's window: as its icon, for anything but
			 * what's in it already -- shortcuts too, which go into
			 * no other window) */
			if (((struct folder *)w->data)->vol == TRASH &&
			    !(from && ((struct folder *)from->data)->vol == TRASH)) {
				*desk = TRASH;
				return NULL;
			}
			return w;
		}
	for (i = 0; i < NDICONS; i++)
		if (shown(i) && r_in(dicon_rect(i), x, y))
			*desk = i;
	return NULL;
}

static struct folder *drag_folder(void)
{
	struct win *w = drag.serial ? folder_by_serial(drag.serial) : NULL;

	return w ? w->data : NULL;
}


#ifdef FINDER
/* ---- several selected: Shift-click, or a box drawn on a folder's space ---- */


/* how many are selected in f (its picks and its one) */
static int sel_count(struct folder *f)
{
	int i, n = 0;

	for (i = 0; i < f->n; i++)
		if (f->items[i].picked || i == f->sel)
			n++;
	return n;
}

/* the picks of every folder but keep's, and the desktop's, cleared */
static void picks_clear_others(struct win *keep)
{
	int i, k;

	for (i = 0; i < nwins; i++)
		if (wins[i] != keep && wins[i]->ops->draw == folder_draw) {
			struct folder *f = wins[i]->data;

			for (k = 0; k < f->n; k++)
				if (f->items[k].picked) {
					f->items[k].picked = 0;
					folder_cell_redraw(wins[i], k);
				}
		}
	for (i = 0; i < NDICONS; i++)
		if (dpick >> i & 1) {
			dpick &= ~(1u << i);
			repaint(dicon_rect(i));
		}
}

static int dsel_count(void)
{
	int i, n = 0;

	for (i = 0; i < NDICONS; i++)
		if ((dpick >> i & 1) || i == dsel)
			n++;
	return n;
}

/* none picked anywhere (the one selected left as it is) */
static void picks_clear(void)
{
	int i, k;

	for (i = 0; i < nwins; i++)
		if (wins[i]->ops->draw == folder_draw) {
			struct folder *f = wins[i]->data;

			for (k = 0; k < f->n; k++)
				if (f->items[k].picked) {
					f->items[k].picked = 0;
					folder_cell_redraw(wins[i], k);
				}
		}
	for (i = 0; i < NDICONS; i++)
		if (dpick >> i & 1) {
			dpick &= ~(1u << i);
			repaint(dicon_rect(i));
		}
}

/*
 * A drop of several: each done in turn, as if dragged alone, the next once
 * the last is through (its disk's helper answered, its Wait box gone, no
 * question up). By name, as a folder's items move when it's read again.
 */
#define GRP_MAX	48
static struct {
	int on, serial, n, next, x, y, confirmed;
	char (*names)[32];
	int desks[16], nd;
} grp;

static int grp_busy(void);

static void grp_start_now(void);

static void grp_trash_ok(int yes)
{
	if (!yes) {
		free(grp.names);
		grp.names = NULL;
		grp.on = 0;
		return;
	}
	grp.confirmed = 1;
	grp_start_now();
}

static void grp_start_now(void)
{
	grp.on = 1;
	grp.next = 0;
}

static void grp_step(void);
#endif

/* would the desktop icon take what's dragged? */
static int takes(int i)
{
	struct folder *f = drag_folder();

#ifdef FINDER
	if (i == TRASH && !f && drag.desk >= SHORT0)	/* (a shortcut: taken away) */
		return 1;
#endif
	if (i == TRASH)			/* deletes a file, ejects a floppy */
#ifdef PROFILE
		return f ? f->vol != 0 && writable(f->vol) : 0;
#else
		return f ? f->vol != 0 && writable(f->vol) : is_mac(drag.desk);
#endif
	if (!f || i < 0)
		return 0;
	return writable(i) && i != drag.desk;
}

static void set_highlight(int desk, int serial, int item)
{
	struct win *w;

	if (desk != drag.hl_desk) {
		int was = drag.hl_desk;

		drag.hl_desk = desk;
		if (was >= 0)
			repaint(dicon_rect(was));
		if (desk >= 0)
			repaint(dicon_rect(desk));
	}
	if (serial != drag.hl_serial || item != drag.hl_item) {
		if (drag.hl_serial && (w = folder_by_serial(drag.hl_serial))) {
			((struct folder *)w->data)->hl = -1;
			folder_cell_redraw(w, drag.hl_item);
		}
		drag.hl_serial = serial;
		drag.hl_item = item;
		if (serial && (w = folder_by_serial(serial))) {
			((struct folder *)w->data)->hl = item;
			folder_cell_redraw(w, item);
		}
	}
}

#ifdef FINDER
/* the box being drawn, in the screen's terms (its window's content, at most) */
static struct rect box_rect(void)
{
	struct win *w = folder_by_serial(drag.serial);
	struct rect r = R(min(drag.bx, mx), min(drag.by, my), max(drag.bx, mx) + 1, max(drag.by, my) + 1);

	if (!drag.serial)		/* (the desktop's: below the menu bar) */
		return r_and(r, R(0, MBH, SW, SH));
	return w ? r_and(r, w_content(w)) : R(0, 0, 0, 0);
}
#endif

static void drag_moved(void)
{
	struct win *w;
	int desk, i = -1, x, y;

#ifdef FINDER
	if (drag.box) {
		struct rect b;

		if (!drag.moving) {
			if (mx - drag.x0 < 4 && drag.x0 - mx < 4 && my - drag.y0 < 4 && drag.y0 - my < 4)
				return;
			drag.moving = 1;
		} else
			outline(drag.lx, drag.ly, drag.ox, drag.oy);	/* (erased) */
		b = box_rect();
		drag.lx = b.x0;
		drag.ly = b.y0;
		drag.ox = b.x1 - b.x0;
		drag.oy = b.y1 - b.y0;
		outline(drag.lx, drag.ly, drag.ox, drag.oy);
		return;
	}
#endif
	if (!drag.moving) {
		if (mx - drag.x0 < 4 && drag.x0 - mx < 4 && my - drag.y0 < 4 && drag.y0 - my < 4)
			return;
		drag.moving = 1;
#ifdef FINDER
		ren.pend = 0;
#endif
	} else
		outline(drag.lx, drag.ly, 32, 32);	/* (erased) */
	/* what would take it, shown selected */
	w = drop_window(mx, my, &desk);
	if (w) {
		struct folder *f = w->data;

		i = hit_item(w, mx - w->x, my - w->y);
		if (i < 0 || f->items[i].kind != K_FOLDER || !drag.serial ||
		    (f->serial == drag.serial && i == drag.item) || !writable(f->vol))
			i = -1;
	} else if (!takes(desk))
		desk = -1;
	set_highlight(w ? -1 : desk, i >= 0 ? ((struct folder *)w->data)->serial : 0, i);
	x = mx + drag.ox;
	y = my + drag.oy;
	outline(x, y, 32, 32);
	drag.lx = x;
	drag.ly = y;
}

/* the steps of a drop, as the answers come */
/*
 * After a copy, move or delete: the folders it changed read again, then
 * the Wait box gone and they drawn, once (the box going drew what was
 * under it, then each folder drew itself again, and the folder copied
 * from, which a copy doesn't change)
 */
static void after_change(int vol, int vol2)
{
	struct rect bb = R(SW, SH, 0, 0);
	int i;

#ifdef NO_HFS
	if (vol == APPS_VOL || vol2 == APPS_VOL)
		apps_rebuild_index();
#endif
	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &folder_ops) {
			struct folder *f = wins[i]->data;

			if (f->vol != vol && f->vol != vol2 && f->vol != TRASH)
				continue;
			f->n = 0;
			f->sel = -1;
			folder_load(f);
			clamp_scroll(wins[i]);
			if (!wins[i]->tile && !wins[i]->shaded) {
				struct rect c = w_content(wins[i]);

				bb = R(min(bb.x0, c.x0), min(bb.y0, c.y0), max(bb.x1, c.x1), max(bb.y1, c.y1));
			}
		}
	if (dp.wait) {
		struct rect o = w_outer(dp.wait);

		win_remove(dp.wait);
		dp.wait = NULL;
		bb = R(min(bb.x0, o.x0), min(bb.y0, o.y0), max(bb.x1, o.x1), max(bb.y1, o.y1));
	}
	if (!r_empty(bb))
		repaint(bb);
}

static void drop_end(int ok_, const char *verb)
{
	char m[80];

	dp.result = ok_ ? 1 : 0;
	/* (a copy changes only where it went) */
	after_change(dp.tvol, !strcmp(verb, "copied") ? dp.tvol : dp.fvol);
	if (!ok_) {
		m[0] = 0;
		cat(m, sizeof(m), "It couldn't be ", verb, ".\nIs the disk full or locked?", (char *)0);
		alert(m, "OK", NULL, NULL);
	}
}

static void copied_job(int ok_) { drop_end(ok_, "copied"); }
static void copied(const char *a, int ctx)
{
#ifdef MACDISK
	if (is_mac(dp.tvol)) {		/* (written out) */
		char n[2] = { '0' + dp.tvol - 2, 0 };

		hfs_ask(NULL, 0, "f", n, NULL);
	}
#endif
	drop_end(ok(a), "copied");
}
static void moved(const char *a, int ctx) { drop_end(ok(a), "moved"); }

#ifdef NO_HFS
static int apps_op_ok;
static void do_op(void);
static void apps_do_op_ok(int yes)
{
	if (!yes)
		return;
	apps_op_ok = 1;
	do_op();
	apps_op_ok = 0;
}
#endif

static void do_op(void)
{
	char lf[190], lt[210], m[60];

#ifdef NO_HFS
	if (!apps_op_ok && (dp.fvol == APPS_VOL || dp.tvol == APPS_VOL)) {
		alert("Changing Apps will rebuild\nthe Apps menu index.", "Cancel", "Accept", apps_do_op_ok);
		return;
	}
#endif
	loc_of(dp.fvol, dp.from, lf);
	loc_of(dp.tvol, dp.to, lt);
	if (dp.fvol == dp.tvol && !dp.copy) {	/* within a disk: moved */
		if (!is_mac(dp.fvol)) {
			drop_end(rename(dp.from, dp.to) == 0, "moved");
			return;
		}
#ifdef MACDISK
		hfs_ask(moved, 0, "r", lf, lt);
#endif
		return;
	}
	m[0] = 0;
	cat(m, sizeof(m), "Copying ", dp.name, "...", (char *)0);
	dp.wait = wait_open(m);
#ifdef MACDISK
#ifdef PROFILE
	if (is_mac(dp.fvol) || is_mac(dp.tvol)) {	/* (pfs: only to or from it) */
#else
	if (mac_ready() || is_mac(dp.fvol) || is_mac(dp.tvol)) {
#endif
		hfs_ask(copied, 0, "c", lf, lt);
		return;
	}
#endif
	if (job_run(copied_job, "/bin/cp", "-R", dp.from, dp.to) < 0)
		drop_end(0, "copied");
}

static void deleted_end(int ok_)
{
	dp.result = ok_ ? 1 : 0;
	after_change(dp.fvol, dp.fvol);
	if (!ok_)
		alert("It couldn't all be deleted.", "OK", NULL, NULL);
}

static void deleted_job(int ok_) { deleted_end(ok_); }
static void deleted(const char *a, int ctx)
{
#ifdef MACDISK
	char n[2] = { '0' + dp.fvol - 2, 0 };

	hfs_ask(NULL, 0, "f", n, NULL);
#endif
	deleted_end(ok(a));
}

/* delete at (vol, path), then k */
static void delete_at(int vol, const char *path, void (*kj)(int), void (*kh)(const char *, int))
{
	char l[200];

	loc_of(vol, path, l);
#ifdef MACDISK
	if (is_mac(vol)) {
		hfs_ask(kh, 0, "x", l, NULL);
		return;
	}
#endif
	if (job_run(kj, "/bin/rm", "-rf", path, NULL) < 0)
		kj(0);
}

static void trash_ok(int yes)
{
	if (!yes)
		return;
	dp.wait = wait_open("Deleting...");
	delete_at(dp.fvol, dp.from, deleted_job, deleted);
}

/* the one there, deleted: now the copy or move */
static void replaced_job(int ok_)
{
	if (dp.wait)
		win_close(dp.wait);
	dp.wait = NULL;
	if (!ok_) {
		alert("The one there couldn't all be deleted.", "OK", NULL, NULL);
		refresh_vol(dp.tvol);
		return;
	}
	do_op();
}

static void replaced(const char *a, int ctx) { replaced_job(ok(a)); }

static void replace_ok(int yes)
{
	if (!yes)
		return;
	dp.wait = wait_open("Replacing...");
	delete_at(dp.tvol, dp.to, replaced_job, replaced);
}

/* is something already where it goes? */
static void there(int kind)
{
	char q[120];
	int n;

	if (!kind) {
		do_op();
		return;
	}
	if (dp.fvol == dp.tvol && !strcmp(dp.from, dp.to))
		return;			/* (itself) */
	n = strlen(dp.to);
	if (dp.fvol == dp.tvol && !strncmp(dp.from, dp.to, n) && (dp.from[n] == '/' || dp.from[n] == ':')) {
		alert("That folder holds what you're dragging:\nit can't be replaced by it.", "OK",
		      NULL, NULL);
		return;
	}
	q[0] = 0;
	cat(q, sizeof(q), "\"", dp.name, "\" is already there.\nReplace it?", (char *)0);
	alert(q, "Cancel", "Replace", replace_ok);
}

static void there_mac(const char *a, int ctx)
{
	there(a[2] == 'd' || a[2] == 'f');
}

#ifdef FINDER
/* ---- the Trash: what's put in it kept in its disk's .Trash, till it's emptied ---- */

/* how many in each: the RAM disk's, and each Mac disk's (the ProFile's;
 * on the Plus, a floppy in either drive) */
static int trash_ram, trash_mac[2];
#define trash_pf	(trash_mac[0] + trash_mac[1])
#ifdef PROFILE
#define TRASH_VOLS	1		/* (the ProFile) */
#else
#define TRASH_VOLS	2		/* (the Plus's two drives) */
#endif
/* (what goes in the Trash from vol is kept there: the RAM disk, and a Mac
 * disk in a drive -- either of the Plus's, not the first alone: from a hard
 * disk in the second, a file was deleted for good) */
#define KEEPS_TRASH(vol)	((vol) >= 1 && (vol) <= 1 + TRASH_VOLS)

static void trash_dir(int vol, char *out)
{
	if (vol == 1)
		strcpy(out, "/tmp/.Trash");
	else {
		strcpy(out, dicons[vol].name);
		strcat(out, ":.Trash");
	}
}

/* the Trash's icon: full or not */
static void trash_icon(void)
{
	int want = trash_ram + trash_pf ? I_TRASHFULL : I_TRASH;

	if (dicons[TRASH].icon != want) {
		dicons[TRASH].icon = want;
		repaint(dicon_rect(TRASH));
	}
}

static int trash_counting[2];

static void trash_listed(const char *a, int d)
{
	if (a[0] == 'e') {
		trash_counting[d]++;
		return;
	}
	trash_mac[d] = ok(a) ? trash_counting[d] : 0;
	trash_icon();
}

/* how many are in the Trash: the RAM disk's at once, the Mac disks' asked */
static void trash_look(void)
{
	DIR *d = opendir("/tmp/.Trash");
	struct dirent *de;
	char loc[60] = "@0";
	int v;

	trash_ram = 0;
	while (d && (de = readdir(d)))
		trash_ram += de->d_name[0] != '.';
	if (d)
		closedir(d);
	trash_icon();
#ifdef MACDISK
	for (v = 0; v < TRASH_VOLS; v++) {
		trash_mac[v] = 0;
		if (dicons[2 + v].state == VS_HFS) {
			loc[1] = '0' + v;
			trash_dir(2 + v, loc + 2);
			trash_counting[v] = 0;
			hfs_ask(trash_listed, v, "l", loc, NULL);
		}
	}
#else
	(void)v;
	(void)loc;
#endif
	trash_icon();
}

#ifdef MACDISK
/* (each drive's Trash listed: its items that drive's -- hfsd answers in
 * order, a listing's lines before the next's) */
static void trash_listed0(const char *a, int serial) { listed_vol = 2; listed(a, serial); }
static void trash_listed1(const char *a, int serial) { listed_vol = 3; listed(a, serial); }
#endif

/* the Trash's window: every disk's */
/*
 * A shortcut put in the Trash: a small file there (the RAM disk's Trash),
 * named as it is, holding what it opens -- "NUGSHORT", then its disk, kind,
 * icon and path, tab apart. Dragged back to the desktop, it's a shortcut
 * again; the Trash emptied, gone.
 */
#define SHORT_MAGIC	"NUGSHORT\t"
static int atoi_(const char *s);

/* path a trashed shortcut? its icon (and, d given, its fields into it), else -1 */
static int short_file(const char *path, struct dicon *d)
{
	char b[160], f[8][110];
	int fd = open(path, O_RDONLY), n, k = 0, j = 0, i;

	if (fd < 0)
		return -1;
	n = read(fd, b, sizeof(b) - 1);
	close(fd);
	if (n < 9 || memcmp(b, SHORT_MAGIC, 9))
		return -1;
	b[n] = 0;
	for (i = 9; i <= n && k < 8; i++)
		if (b[i] == '\t' || b[i] == '\n' || !b[i]) {
			f[k++][j] = 0;
			j = 0;
		} else if (j < (int)sizeof(f[0]) - 1)
			f[k][j++] = b[i];
	if (k < 4)
		return -1;
	if (d) {
		d->tvol = atoi_(f[0]);
		d->tkind = atoi_(f[1]);
		d->icon = atoi_(f[2]);
		strncpy(d->tpath, f[3], sizeof(d->tpath) - 1);
	}
	return atoi_(f[2]);
}

static void trash_load(struct folder *f)
{
	DIR *d = opendir("/tmp/.Trash");
	struct dirent *de;
	struct stat st;
	char full[170], loc[60] = "@0";
	int v;

	while (d && (de = readdir(d))) {
		struct item *it;

		if (de->d_name[0] == '.')
			continue;
		child(full, "/tmp/.Trash", de->d_name);
		if (lstat(full, &st) < 0)
			continue;
		{
			int sicon = short_file(full, NULL);

			it = add_item(f, de->d_name, sicon >= 0 ? K_SHORT : S_ISDIR(st.st_mode) ?
				      K_FOLDER : st.st_mode & 0111 ? K_APP : is_text(full, &st) ? K_TEXT :
				      K_FILE);
			if (!it)
				break;
			if (sicon >= 0)
				it->sicon = sicon;
		}
		it->vol = 1;
		if (!S_ISDIR(st.st_mode))
			it->size = st.st_size;
	}
	if (d)
		closedir(d);
	sort_items(f);
#ifdef MACDISK
	for (v = 0; v < TRASH_VOLS; v++)
		if (dicons[2 + v].state == VS_HFS) {
			loc[1] = '0' + v;
			trash_dir(2 + v, loc + 2);
			f->loading = 1;
			hfs_ask(v ? trash_listed1 : trash_listed0, f->serial, "l", loc, NULL);
		}
#else
	(void)v;
	(void)loc;
#endif
}

#ifdef MACDISK
static void trashed(const char *a, int vol)
{
	if (!ok(a)) {
		char w[80], m[120];

		m[0] = 0;
		cat(m, sizeof(m), "It couldn't be put in the Trash (", field(a, 2, w, sizeof(w)), ").",
		    (char *)0);
		alert(m, "OK", NULL, NULL);
	}
	after_change(vol, vol);
	trash_look();
}
#endif

static void trashed_unix(int ok_, int vol)
{
	if (!ok_)
		alert("It couldn't be put in the Trash.", "OK", NULL, NULL);
	after_change(vol, vol);
	trash_look();
}

static int rm_tree(const char *path, int depth);

#ifdef NO_HFS
static void to_trash(void);
static void apps_trash_ok(int yes)
{
	if (!yes)
		return;
	apps_op_ok = 1;
	to_trash();
	apps_op_ok = 0;
}
#endif

/* dp's file to its disk's Trash (one of the same name there before it: out) */
static void to_trash(void)
{
	char to[180];
#ifdef MACDISK
	char lf[190], lt[190];
#endif

	if (!writable(dp.fvol)) {
		alert("That disk is locked: nothing on it can be changed.", "OK", NULL, NULL);
		return;
	}
#ifdef NO_HFS
	if (!apps_op_ok && dp.fvol == APPS_VOL) {
		alert("Deleting from Apps will rebuild\nthe Apps menu index.", "Cancel", "Accept", apps_trash_ok);
		return;
	}
#endif
#ifdef APPDISK
	{				/* (the ProFile's folders the desktop needs) */
		char *c = strchr(dp.from, ':');

		if ((dp.fvol == pf_vol || pf_count(dp.fvol)) && c && !strchr(c + 1, ':') &&
		    (!strcmp(c + 1, "Applications") || !strcmp(c + 1, "Games") ||
		     !strcmp(c + 1, "NugPrefs"))) {
			alert("The desktop needs this folder: it can't go in the Trash.", "OK", NULL, NULL);
			return;
		}
	}
#endif
	trash_dir(dp.fvol, to);
	if (dp.fvol == 1) {
		struct stat st;
		int n = 2;

		mkdir(to, 0755);
		child(to, "/tmp/.Trash", dp.name);
		while (lstat(to, &st) == 0 && n < 100) {	/* (as the Mac: "name 2") */
			char nn[40], k[8];

			put_num(k, n++, 0)[0] = 0;
			nn[0] = 0;
			cat(nn, sizeof(nn), dp.name, " ", k, (char *)0);
			child(to, "/tmp/.Trash", nn);
		}
		trashed_unix(rename(dp.from, to) == 0, 1);
		return;
	}
	if (!is_mac(dp.fvol)) {
		trashed_unix(rm_tree(dp.from, 0) == 0, dp.fvol);
		return;
	}
#ifdef MACDISK
	loc_of(dp.fvol, to, lt);
	hfs_ask(NULL, 0, "k", lt, NULL);
	{
		char in[180];

		child_of(dp.fvol, in, to, dp.name);
		loc_of(dp.fvol, in, lt);
	}
	hfs_ask(NULL, 0, "x", lt, NULL);
	loc_of(dp.fvol, dp.from, lf);
	hfs_ask(trashed, dp.fvol, "r", lf, lt);
#endif
}

static int trash_full(void) { return trash_ram + trash_pf > 0; }
/* a folder and all in it deleted, here (no rm: starting one can find no room) */
static int rm_tree(const char *path, int depth)
{
	struct stat st;
	DIR *d;
	struct dirent *de;
	int bad = 0;

	if (lstat(path, &st) < 0)
		return 0;
	if (!S_ISDIR(st.st_mode))
		return unlink(path);
	if (depth > 8 || !(d = opendir(path)))
		return -1;
	while ((de = readdir(d))) {
		char sub[180];		/* (on the stack: 8 deep at most) */

		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		if (strlen(path) + strlen(de->d_name) + 2 > sizeof(sub)) {
			bad = -1;
			continue;
		}
		child(sub, path, de->d_name);
		if (rm_tree(sub, depth + 1) < 0)
			bad = -1;
		else
			rewinddir(d);	/* (the listing changed under it) */
	}
	closedir(d);
	return rmdir(path) < 0 ? -1 : bad;
}

static void emptied_ram(int ok_)
{
	if (!ok_)
		alert("Some of the RAM disk's Trash couldn't be deleted.", "OK", NULL, NULL);
	after_change(1, 1);
	trash_look();
}
static void emptied_pf(const char *a, int vol) { after_change(vol, vol); trash_look(); }

static void empty_ok(int yes)
{
	char loc[60] = "@0";
	int v;

	if (!yes)
		return;
	if (trash_ram)
		emptied_ram(rm_tree("/tmp/.Trash", 0) == 0);
#ifdef MACDISK
	for (v = 0; v < TRASH_VOLS; v++)
		if (trash_mac[v] && dicons[2 + v].state == VS_HFS) {
			loc[1] = '0' + v;
			trash_dir(2 + v, loc + 2);
			hfs_ask(emptied_pf, 2 + v, "x", loc, NULL);
		}
#else
	(void)v;
	(void)loc;
#endif
}

static void empty_trash(void)
{
	char m[100], k[12];

	put_num(k, trash_ram + trash_pf, 0)[0] = 0;
	m[0] = 0;
	cat(m, sizeof(m), "Permanently delete what's in the Trash (", k,
	    trash_ram + trash_pf == 1 ? " item" : " items", ")?", (char *)0);
	alert(m, "Cancel", "Empty Trash", empty_ok);
}

static int over_win(int x, int y)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (!wins[i]->tile && !wins[i]->shaded && r_in(w_outer(wins[i]), x, y))
			return 1;
	return 0;
}

static void prefs_save(void);

/* desktop icon i to x, y (its cell's corner), kept */
static void desk_move(int i, int x, int y)
{
	struct rect was = dicon_rect(i);

	x = max(0, min(x, SW - DIW));
	y = max(MBH + 2, min(y, SH - DIH));
	if (x == dix(i) && y == diy(i))
		return;
	dicons[i].x = x;
	dicons[i].y = y;
	repaint(was);
	repaint(dicon_rect(i));
	prefs_save();
}

/*
 * View > Arrange: the desktop's icons back in order. The disks and the
 * Trash where they start; the shortcuts in columns to their left.
 */
static void desk_arrange(void)
{
	int i, k = 0, rows = (SH - DIH - 26) / 58 + 1;

	for (i = 0; i < NDICONS; i++) {
		if (i >= SHORT0 && dicons[i].state != VS_SHORT)
			continue;
		dicons[i].x = i < SHORT0 ? DIX : DIX - DIW * (1 + k / rows);
		dicons[i].y = i < SHORT0 ? desk_y(i) : 26 + (k % rows) * 58;
		if (i >= SHORT0)
			k++;
	}
	repaint(R(0, MBH, SW, SH));
	prefs_save();
}

static int item_icon(const struct item *it);

/* a shortcut to item it of folder f, at x, y: a desktop icon that opens it */
static void short_make(struct folder *f, struct item *it, int x, int y)
{
	struct dicon *d;
	int i;

	for (i = SHORT0; i < NDICONS && dicons[i].state == VS_SHORT; i++)
		;
	if (i == NDICONS) {
		alert("There's no room for more shortcuts on the desktop.\nDrag one to the Trash first.",
		      "OK", NULL, NULL);
		return;
	}
	d = &dicons[i];
	memset(d, 0, sizeof(*d));
	strcpy(d->name, it->name);
	d->tvol = f->vol;
	d->tkind = it->kind;
	child_of(f->vol, d->tpath, f->path, it->name);
	d->icon = item_icon(it);
	d->state = VS_SHORT;
	d->x = dicons[0].x;		/* (then where it was let go) */
	d->y = dicons[0].y;
	desk_move(i, x, y);
	repaint(dicon_rect(i));
}
#endif

static void do_drop(void)
{
	struct folder *f = drag_folder();
	struct win *w;
	int desk, n;
	struct stat st;
	char todir[180];
#ifdef MACDISK
	char l[200];
#endif

	w = drop_window(mx, my, &desk);
#ifdef FINDER
	if (!f && drag.desk >= SHORT0 && desk == TRASH) {	/* a shortcut: in the Trash */
		struct dicon *s = &dicons[drag.desk];
		char to[80], line[180], k[8], *q;
		struct stat st;
		int n = 2, fd;

		mkdir("/tmp/.Trash", 0755);
		child(to, "/tmp/.Trash", s->name);
		while (lstat(to, &st) == 0 && n < 100) {	/* (as the Mac: "name 2") */
			char nn[40];

			put_num(k, n++, 0)[0] = 0;
			nn[0] = 0;
			cat(nn, sizeof(nn), s->name, " ", k, (char *)0);
			child(to, "/tmp/.Trash", nn);
		}
		q = put_str(line, SHORT_MAGIC);
		q = put_num(q, s->tvol, 0);
		*q++ = '\t';
		q = put_num(q, s->tkind, 0);
		*q++ = '\t';
		q = put_num(q, s->icon, 0);
		*q++ = '\t';
		q = put_str(q, s->tpath);
		*q++ = '\n';
		if ((fd = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0 ||
		    write(fd, line, q - line) != q - line) {
			if (fd >= 0)
				close(fd);
			unlink(to);
			alert("It couldn't be put in the Trash (the RAM disk is full).", "OK", NULL, NULL);
			return;
		}
		close(fd);
		dicons[drag.desk].state = VS_EMPTY;
#ifdef APPDISK
		pf_gone(drag.desk);
#endif
		repaint(dicon_rect(drag.desk));
		dsel = -1;
		prefs_save();
		after_change(1, 1);		/* (the Trash's window, if it's open) */
		trash_look();
		return;
	}
	/* a shortcut in the Trash: back on the desktop, and only there */
	if (f && f->vol == TRASH && f->items[drag.item].kind == K_SHORT) {
		char from[80];
		struct dicon *d;
		int i;

		if (w || desk >= 0 || over_win(mx, my)) {
			if (!(desk == TRASH && !w))
				alert("A shortcut goes back on the desktop: drag it there.", "OK", NULL, NULL);
			return;
		}
		for (i = SHORT0; i < NDICONS && dicons[i].state == VS_SHORT; i++)
			;
		if (i == NDICONS) {
			alert("There's no room for more shortcuts on the desktop.", "OK", NULL, NULL);
			return;
		}
		child(from, "/tmp/.Trash", f->items[drag.item].name);
		d = &dicons[i];
		memset(d, 0, sizeof(*d));
		if (short_file(from, d) < 0)
			return;
		strncpy(d->name, f->items[drag.item].name, sizeof(d->name) - 1);
		d->state = VS_SHORT;
		d->x = dicons[0].x;
		d->y = dicons[0].y;
		unlink(from);
		desk_move(i, mx + drag.ox - (DIW - 32) / 2, my + drag.oy);
		repaint(dicon_rect(i));
		after_change(1, 1);
		trash_look();
		return;
	}
	if (!f && drag.desk >= 0 && !w && desk < 0 && !over_win(mx, my)) {	/* moved */
		desk_move(drag.desk, mx + drag.ox - (DIW - 32) / 2, my + drag.oy);
		return;
	}
	if (f && f->vol != TRASH && !w && desk < 0 && !over_win(mx, my)) {	/* a shortcut to it */
		short_make(f, &f->items[drag.item], mx + drag.ox - (DIW - 32) / 2, my + drag.oy);
		return;
	}
#endif
	if (!f) {			/* a floppy dragged: to the Trash, ejected */
#ifdef MACDISK
		if (desk == TRASH && is_mac(drag.desk))
			eject(drag.desk);
#endif
		return;
	}
	if (!w && desk < 0)
		return;
	memset(&dp, 0, sizeof(dp));
	dp.fvol = f->vol;
	strncpy(dp.name, f->items[drag.item].name, sizeof(dp.name) - 1);
	dp.kind = f->items[drag.item].kind;
	child_of(f->vol, dp.from, f->path, dp.name);
#ifdef FINDER
	if (f->vol == TRASH) {		/* (from the Trash: from where it really is) */
		char td[60];

		dp.fvol = f->items[drag.item].vol;
		trash_dir(dp.fvol, td);
		child_of(dp.fvol, dp.from, td, dp.name);
	}
	if ((!w && desk == TRASH) || (w && ((struct folder *)w->data)->vol == TRASH)) {
		if (f->vol == TRASH)
			return;			/* (in the Trash already) */
		if (KEEPS_TRASH(dp.fvol)) {	/* the RAM disk's, a Mac disk's: kept */
			to_trash();
			return;
		}
	}
#endif
	if (!w && desk == TRASH) {
		dp.tvol = dp.fvol;
		if (!writable(dp.fvol)) {
			alert(dp.fvol == 0 ? "The Nugget disk can't be changed." :
			      "That disk is locked: nothing on it can be changed.", "OK", NULL, NULL);
			return;
		}
		{
			char q[120];

			q[0] = 0;
			if (dp.kind == K_FOLDER)
				cat(q, sizeof(q), "Permanently delete the folder \"", dp.name,
				    "\"\nand everything in it?", (char *)0);
			else
				cat(q, sizeof(q), "Permanently delete \"", dp.name, "\"?", (char *)0);
#ifdef FINDER
			if (grp.on && grp.confirmed) {	/* (asked once, for all of them) */
				trash_ok(1);
				return;
			}
#endif
			alert(q, "Cancel", "Delete", trash_ok);
		}
		return;
	}
	/* the folder it goes in: one in a window, the window's, or a disk's */
	if (w) {
		struct folder *tf = w->data;
		int i = hit_item(w, mx - w->x, my - w->y);

		dp.tvol = tf->vol;
		if (i >= 0 && tf->items[i].kind == K_FOLDER && !(tf == f && i == drag.item))
			child_of(tf->vol, todir, tf->path, tf->items[i].name);
		else
			strcpy(todir, tf->path);
	} else {
		dp.tvol = desk;
		if (desk == TRASH || (is_mac(desk) && dicons[desk].state != VS_HFS))
			return;
		if (is_mac(desk)) {
			strcpy(todir, dicons[desk].name);
			strcat(todir, ":");
		} else
			strcpy(todir, dicons[desk].path);
	}
	if (dp.tvol == dp.fvol && !strcmp(todir, f->path))
		return;			/* dropped where it was */
	if (!writable(dp.tvol)) {
#ifdef PROFILE
		alert(dp.tvol == 0 ? "The Nugget disk can't be changed.\nUse the RAM disk or the ProFile." :
#else
		alert(dp.tvol == 0 ? "The Nugget disk can't be changed.\nUse the RAM disk or a floppy." :
#endif
		      "That disk is locked: nothing can be put on it.", "OK", NULL, NULL);
		return;
	}
	child_of(dp.tvol, dp.to, todir, dp.name);
	n = strlen(dp.to);
	if (dp.tvol == dp.fvol && !strncmp(dp.to, dp.from, strlen(dp.from)) &&
	    (dp.to[strlen(dp.from)] == '/' || dp.to[strlen(dp.from)] == ':')) {
		alert("A folder can't go inside itself.", "OK", NULL, NULL);
		return;
	}
	(void)n;
	if (is_mac(dp.tvol)) {
#ifdef MACDISK
		loc_of(dp.tvol, dp.to, l);
		hfs_ask(there_mac, 0, "s", l, NULL);
#endif
		return;
	}
	there(lstat(dp.to, &st) == 0);
}

#ifdef FINDER
/* the box let go: what it touches selected */
static void box_select(void)
{
	struct win *w = folder_by_serial(drag.serial);
	struct folder *f;
	struct rect b = R(drag.lx, drag.ly, drag.lx + drag.ox, drag.ly + drag.oy);
	int i, x, y;

	if (!drag.serial) {		/* the desktop's: its icons the box touches */
		for (i = 0; i < NDICONS; i++)
			if (shown(i) && !r_empty(r_and(b, dicon_rect(i)))) {
				dpick |= 1u << i;
				if (dsel < 0)
					dsel = i;
				repaint(dicon_rect(i));
			}
		return;
	}
	if (!w)
		return;
	f = w->data;
	for (i = 0; i < f->n; i++) {
		struct rect c;

		item_pos(w, i, &x, &y);
		c = f->list ? R(w->x, y, w->x + w->w - SBW, y + LROW) : R(x, y, x + CELLW, y + CELLH);
		if (!r_empty(r_and(b, c))) {
			f->items[i].picked = 1;
			if (f->sel < 0)
				f->sel = i;
		}
	}
	win_redraw(w);
}

/* a drop of several (a folder's, or the desktop's): begun */
static void grp_begin(void)
{
	struct folder *f = drag_folder();
	struct win *w;
	int desk, i, k;

	w = drop_window(mx, my, &desk);
	if (!drag.serial) {			/* the desktop's: to the Trash, or moved */
		int dx = mx - drag.x0, dy = my - drag.y0, one = drag.desk;

		for (i = 0; i < NDICONS; i++) {
			if (!((dpick >> i & 1) || i == dsel) || !shown(i))
				continue;
			if (!w && desk == TRASH && i != TRASH) {
				drag.desk = i;
				do_drop();
			} else if (!w && desk < 0 && !over_win(mx, my))
				desk_move(i, dix(i) + dx, diy(i) + dy);
		}
		drag.desk = one;
		if (w || (desk >= 0 && desk != TRASH)) {	/* (onto a disk, a window: the one) */
			drag.desk = one;
			do_drop();
		}
		picks_clear();
		dsel = -1;
		return;
	}
	if (!f)
		return;
	/* onto the desktop itself: a shortcut to each, where each was dragged
	 * (one at a time, the next was dropped on the last's new icon -- a
	 * disk's, to it: "That disk is locked") */
	if (f->vol != TRASH && !w && desk < 0 && !over_win(mx, my)) {
		struct win *fw = folder_by_serial(drag.serial);
		int x0, y0;

		if (!fw)
			return;
		item_pos(fw, drag.item, &x0, &y0);
		for (i = 0; i < f->n; i++)
			if ((f->items[i].picked || i == f->sel) && f->items[i].kind != K_SHORT) {
				int x, y, k;

				for (k = 5; k < NDICONS && dicons[k].state == VS_SHORT; k++)
					;
				if (k == NDICONS) {	/* (full: said once) */
					alert("There's no room for more shortcuts on the desktop.\n"
					      "Drag one to the Trash first.", "OK", NULL, NULL);
					break;
				}
				item_pos(fw, i, &x, &y);
				short_make(f, &f->items[i], mx + drag.ox - (DIW - 32) / 2 + x - x0,
					   my + drag.oy + y - y0);
			}
		return;
	}
	free(grp.names);
	grp.names = malloc(GRP_MAX * sizeof(grp.names[0]));
	if (!grp.names) {
		do_drop();			/* (no room: the one) */
		return;
	}
	for (i = k = 0; i < f->n && k < GRP_MAX; i++)
		if (f->items[i].picked || i == f->sel)
			strcpy(grp.names[k++], f->items[i].name);
	grp.n = k;
	grp.serial = drag.serial;
	grp.x = mx;
	grp.y = my;
	grp.confirmed = 0;
	/* deleted for good, not kept in the Trash (as do_drop asks): asked once */
	if (!w && desk == TRASH && f->vol != TRASH && !KEEPS_TRASH(f->vol) && writable(f->vol)) {
		char q[80], nb[8];

		put_num(nb, k, 0)[0] = 0;
		q[0] = 0;
		cat(q, sizeof(q), "Permanently delete these ", nb, " items?", (char *)0);
		alert(q, "Cancel", "Delete", grp_trash_ok);
		return;
	}
	grp_start_now();
}

static int grp_busy(void)
{
	int i;

	if (
#ifdef MACDISK
	    hq_n ||
#endif
	    dp.wait || (nwins && wins[nwins - 1]->ops == &alert_ops))
		return 1;
	for (i = 0; i < NJOBS; i++)
		if (jobs[i].pid)
			return 1;
	return 0;
}

/* each loop: the next of several dropped, once the last's through */
static void grp_step(void)
{
	struct win *w;
	struct folder *f;
	int i, sx, sy;

	if (!grp.on || grp_busy())
		return;
	w = folder_by_serial(grp.serial);
	if (!w || grp.next >= grp.n) {
		free(grp.names);
		grp.names = NULL;
		grp.on = grp.confirmed = 0;
		return;
	}
	f = w->data;
	for (i = 0; i < f->n && strcmp(f->items[i].name, grp.names[grp.next]); i++)
		;
	grp.next++;
	if (i == f->n)				/* (gone meanwhile) */
		return;
	sx = mx, sy = my;
	mx = grp.x, my = grp.y;
	drag.serial = grp.serial;
	drag.item = i;
	drag.desk = -1;
	do_drop();
	mx = sx, my = sy;
}
#endif

static void drag_up(void)
{
	int was = drag.moving;


	drag.active = 0;
#ifdef FINDER
	if (drag.box) {			/* a box drawn: what it touches selected */
		drag.box = 0;
		if (was) {
			outline(drag.lx, drag.ly, drag.ox, drag.oy);
			box_select();
		}
		return;
	}
	if (!was) {
		if (drag.keep) {	/* one of several, let go: it alone selected */
			picks_clear();
			select_only(drag.serial ? folder_by_serial(drag.serial) : NULL,
				    drag.serial ? drag.item : -1, drag.serial ? -1 : drag.desk);
		}
		return;
	}
#else
	if (!was)
		return;
#endif
	outline(drag.lx, drag.ly, 32, 32);
	set_highlight(-1, 0, -1);
#ifdef FINDER
	{
		struct folder *f = drag_folder();

		if ((f && sel_count(f) > 1) || (!drag.serial && dsel_count() > 1)) {
			grp_begin();
			return;
		}
	}
#endif
	do_drop();
}

#ifdef FINDER
/* ---- renaming in place ---- */

#define REN_W	150		/* (the most the box is redrawn across) */

static int ren_where(int *cx, int *y, int *left);
static int ren_wide;		/* (the widest the box has been: all of it redrawn,
				 * a long name's edges too, as it shrinks) */

/* the box: the name typed so far, a caret after it; centered at cx (or
 * from cx, left), its top at y */
static void ren_box(int cx, int y, int left)
{
	int w = max(str_w(ren.buf) + 8, 30), x = left ? cx : cx - w / 2;

	if (w + 4 > ren_wide)
		ren_wide = w + 4;

	fill(x, y, x + w, y + font_h + 3, WHITE);
	rect(x, y, w, font_h + 3, BLACK);
	tbox_draw(&ren.f, x + 4, y + 1, w - 6, 1);	/* (the selection, or the caret) */
}

/* its text's left */
static int ren_x(void)
{
	int cx, y, left, w = max(str_w(ren.buf) + 8, 30);

	if (!ren_where(&cx, &y, &left))
		return 0;
	return (left ? cx : cx - w / 2) + 4;
}

/* where the box is: center (or left), top; 0 if it isn't shown */
static int ren_where(int *cx, int *y, int *left)
{
	*left = 0;
	if (ren.serial) {
		struct win *w = folder_by_serial(ren.serial);
		struct folder *f;
		int x;

		if (!w || w->tile || w->shaded)
			return 0;
		f = w->data;
		if (ren.item >= f->n)
			return 0;
		item_pos(w, ren.item, &x, y);
		if (f->list) {
			*cx = x + LNAME - 3;
			*y -= 1;
			*left = 1;
		} else {
			*cx = x + CELLW / 2;
			*y += 34;
		}
		return 1;
	}
	*cx = dix(ren.desk) + DIW / 2;
	*y = diy(ren.desk) + 34;
	return 1;
}

static void ren_redraw(void)
{
	int cx, y, left, w = max(REN_W, ren_wide);

	if (ren_where(&cx, &y, &left))
		repaint(R(left ? cx : cx - w / 2, y, (left ? cx : cx - w / 2) + w,
			  y + 2 * (font_h + 1) + 2));
}

static int ren_hit(int x, int y)
{
	int cx, ty, left, w = max(str_w(ren.buf) + 8, 30);

	if (!ren_where(&cx, &ty, &left))
		return 0;
	if (!left)
		cx -= w / 2;
	return x >= cx && x < cx + w && y >= ty && y < ty + font_h + 3;
}

static void ren_start(void)
{
	const char *name = NULL;

	if (ren.serial) {
		struct win *w = folder_by_serial(ren.serial);
		struct folder *f = w ? w->data : NULL;

		if (!f || f->sel != ren.item || ren.item >= f->n || f->vol == 0 || f->vol == TRASH)
			return;			/* (Nugget's can't be changed; the Trash's, no) */
		name = f->items[ren.item].name;
#ifdef APPDISK
		/* (the ProFile's folders the desktop looks for by name) */
		if ((f->vol == pf_vol || pf_count(f->vol)) && strchr(f->path, ':') == f->path + strlen(f->path) - 1 &&
		    (!strcmp(name, "Applications") || !strcmp(name, "Games") ||
		     !strcmp(name, "NugPrefs"))) {
			alert("Unable to rename this item.", "OK", NULL, NULL);
			return;
		}
#endif
	} else {
#ifdef PROFILE
		if (dsel != ren.desk || (ren.desk == 2 && dicons[2].state != VS_HFS))
			return;
#else
		if (dsel != ren.desk || is_mac(ren.desk))	/* (hfsd can't rename a floppy) */
			return;
#endif
		name = dicons[ren.desk].name;
	}
	strncpy(ren.buf, name, sizeof(ren.buf) - 1);
	ren.buf[sizeof(ren.buf) - 1] = 0;
	nf_init(&ren.f, ren.buf, sizeof(ren.buf));
	ren.f.a = 0;			/* (all of it selected: a key replaces it) */
	ren_wide = 0;
	ren.on = 1;
	ren.drag = 0;
	ren_redraw();
}

static void ren_tick(void)
{
	if (ren.pend && !button && now_ms() >= ren.at) {
		ren.pend = 0;
		ren_start();
	}
}

static void prefs_save(void);
static void ren_vol_done(const char *a, int ctx);
static void ren_file_done(const char *a, int vol);

/* the typing over: the name taken (keep), or not */
#ifdef NO_HFS
static char apps_ren_from[180], apps_ren_to[180];
static void apps_ren_ok(int yes)
{
	if (!yes)
		return;
	if (rename(apps_ren_from, apps_ren_to) < 0)
		alert("It couldn't be renamed.", "OK", NULL, NULL);
	after_change(APPS_VOL, APPS_VOL);
}
#endif

static void ren_end(int keep)
{
	char name[32];

	if (!ren.on)
		return;
	ren.on = 0;
	strcpy(name, ren.buf);
	ren_redraw();
	if (!keep || !name[0])
		return;
	if (!ren.serial) {			/* a disk */
		if (!strcmp(name, dicons[ren.desk].name))
			return;
		if (ren.desk == 2) {		/* the ProFile's own name (pfs) */
			hfs_ask(ren_vol_done, 0, "n", name, NULL);
			strcpy(ren.buf, name);
			return;
		}
		strcpy(dicons[ren.desk].name, name);	/* (Nugget's, the RAM disk's: ours) */
		repaint(dicon_rect(ren.desk));
		prefs_save();
		return;
	}
	{
		struct win *w = folder_by_serial(ren.serial);
		struct folder *f = w ? w->data : NULL;
		char from[180], to[180], lf[190], lt[190];
		struct stat st;

		if (!f || ren.item >= f->n || !strcmp(name, f->items[ren.item].name))
			return;
		child_of(f->vol, from, f->path, f->items[ren.item].name);
		child_of(f->vol, to, f->path, name);
		if (is_mac(f->vol)) {
			loc_of(f->vol, from, lf);
			loc_of(f->vol, to, lt);
			hfs_ask(ren_file_done, f->vol, "r", lf, lt);
			return;
		}
		if (lstat(to, &st) == 0)
			alert("That name is taken: there's one there already.", "OK", NULL, NULL);
#ifdef NO_HFS
		else if (f->vol == APPS_VOL) {
			strcpy(apps_ren_from, from);
			strcpy(apps_ren_to, to);
			alert("Renaming in Apps will rebuild\nthe Apps menu index.", "Cancel", "Accept", apps_ren_ok);
			return;
		}
#endif
		else if (rename(from, to) < 0)
			alert("It couldn't be renamed.", "OK", NULL, NULL);
		after_change(f->vol, f->vol);
	}
}

static void ren_file_done(const char *a, int vol)
{
#ifdef MACDISK
	if (!ok(a)) {
		char w[80], m[120];

		m[0] = 0;
		cat(m, sizeof(m), "It couldn't be renamed (", field(a, 2, w, sizeof(w)), ").", (char *)0);
		alert(m, "OK", NULL, NULL);
	}
#else
	(void)a;
#endif
	after_change(vol, vol);
}

/* the ProFile renamed: its name in the folders open on it too */
static void ren_vol_done(const char *a, int ctx)
{
	int i, n = strlen(dicons[2].name);

	if (!ok(a)) {
		alert("The ProFile couldn't be renamed.", "OK", NULL, NULL);
		return;
	}
	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &folder_ops) {
			struct folder *f = wins[i]->data;
			char p[120];

			if (f->vol != 2 || strncmp(f->path, dicons[2].name, n) || f->path[n] != ':')
				continue;
			strcpy(p, ren.buf);
			strncat(p, f->path + n, sizeof(p) - strlen(p) - 1);
			strcpy(f->path, p);
			if (!strcmp(wins[i]->title, dicons[2].name)) {
				strncpy(wins[i]->title, ren.buf, sizeof(wins[i]->title) - 1);
				if (!wins[i]->tile && !wins[i]->shaded)
					repaint(w_outer(wins[i]));
			}
		}
	strcpy(dicons[2].name, ren.buf);
	repaint(dicon_rect(2));
}

static void ren_keys(const char *s, int n)
{
	int i, used, x0, x1;

	for (i = 0; i < n; i += used ? used : 1) {
		unsigned char c = s[i];

		used = 1;
		if (c == 033 && n == 1) {	/* Escape (alone): as it was */
			ren_end(0);
			return;
		}
		if (c == '\r' || c == '\n') {
			ren_end(1);
			return;
		}
		if (c >= 32 && c < 127 && (c == '/' || c == ':' ||	/* (not in a name; nor wider) */
		    (!nf_sel(&ren.f, &x0, &x1) && text_w(ren.buf, ren.f.len) >= REN_W - 16)))
			continue;
		nf_key(&ren.f, s + i, n - i, &used);
	}
	ren_redraw();
}

/* a press in the box: the caret, a word, all of it; then dragged */
static void ren_down(int x, int y)
{
	tbox_down(&ren.f, ren_x(), x, y);
	ren.drag = 1;
	ren_redraw();
}

static void ren_moved(int x)
{
	if (ren.drag && nf_drag(&ren.f, tbox_index(&ren.f, x - ren_x())))
		ren_redraw();
}

/* ---- File Browser: File/Edit/View menus, context menu, clipboard, operations ---- */

#define FMCLIP	"/tmp/.fmclip"

enum {
	FM_ACT_OPEN = 1, FM_ACT_RENAME, FM_ACT_COPY, FM_ACT_CUT, FM_ACT_PASTE,
	FM_ACT_DELETE, FM_ACT_NEWFOLDER, FM_ACT_NEWWIN, FM_ACT_CLOSEWIN,
	FM_ACT_SELALL,
	FM_ACT_VIEW_ICONS = 20, FM_ACT_VIEW_LIST, FM_ACT_SORT_NAME, FM_ACT_SORT_SIZE,
	FM_ACT_SORT_KIND
};

static int fm_clip_exists(void) { return access(FMCLIP, F_OK) == 0; }

/* ---- the file manager's operation queue (copy/cut/paste/delete) ---- */

#define FMQ_MAX		32
enum { FMQ_COPY = 1, FMQ_MOVE, FMQ_TRASH, FMQ_REMOVE };
struct fmqent {
	int fvol, tvol, kind, op;
	u8 needs;			/* only if the previous op succeeded */
	char from[180], to[200], name[32];
};
static struct {
	struct fmqent *e;
	int n, next, on, cut;
} fmq;
static int fmq_running;
static int fmq_last_ok = 1;

static void fmq_reset(int cut)
{
	free(fmq.e);
	fmq.e = NULL;
	fmq.n = fmq.next = 0;
	fmq.on = 0;
	fmq.cut = cut;
	fmq_running = 0;
	fmq_last_ok = 1;
}

static void fmq_clear(void)
{
	free(fmq.e);
	fmq.e = NULL;
	fmq.n = fmq.next = fmq.on = fmq.cut = 0;
	fmq_running = 0;
}

static struct fmqent *fmq_add(int fvol, int tvol, int kind, int op, const char *from,
			      const char *to, const char *name, int needs)
{
	struct fmqent *e;

	if (!fmq.e || fmq.n >= FMQ_MAX)
		return NULL;
	e = &fmq.e[fmq.n++];
	memset(e, 0, sizeof(*e));
	e->fvol = fvol;
	e->tvol = tvol;
	e->kind = kind;
	e->op = op;
	e->needs = (u8)needs;
	strncpy(e->from, from ? from : "", sizeof(e->from) - 1);
	strncpy(e->to, to ? to : "", sizeof(e->to) - 1);
	strncpy(e->name, name ? name : "", sizeof(e->name) - 1);
	return e;
}

/* each loop: the next of the queue, once the last operation is through */
static void fmq_step(void)
{
	struct fmqent *e;

	if (!fmq.on || !fmq.e)
		return;
	if (fmq_running) {
		if (grp_busy())
			return;
		fmq_running = 0;
		fmq_last_ok = dp.result != 0;
	}
	if (fmq.next >= fmq.n) {
		int cut = fmq.cut;

		fmq_clear();
		if (cut)
			unlink(FMCLIP);
		return;
	}
	e = &fmq.e[fmq.next++];
	if (e->needs && !fmq_last_ok)
		return;
	memset(&dp, 0, sizeof(dp));
	dp.fvol = e->fvol;
	dp.tvol = e->tvol;
	dp.kind = e->kind;
	strcpy(dp.from, e->from);
	strcpy(dp.to, e->to);
	strcpy(dp.name, e->name);
	dp.copy = e->op == FMQ_COPY;
	dp.result = 0;
	fmq_running = 1;
	switch (e->op) {
	case FMQ_COPY:
	case FMQ_MOVE:
		if (is_mac(dp.tvol)) {
			char l[210];

			loc_of(dp.tvol, dp.to, l);
			hfs_ask(there_mac, 0, "s", l, NULL);
		} else {
			struct stat st;

			there(lstat(dp.to, &st) == 0);
		}
		break;
	case FMQ_TRASH:
		to_trash();
		break;
	case FMQ_REMOVE:
		dp.wait = wait_open("Deleting...");
		delete_at(dp.fvol, dp.from, deleted_job, deleted);
		break;
	}
}

static int fm_selected(struct folder *f, int i)
{
	return f->items[i].picked || i == f->sel;
}

static int fm_sel_count(struct folder *f)
{
	int i, n = 0;

	for (i = 0; i < f->n; i++)
		if (fm_selected(f, i))
			n++;
	return n;
}

static int fm_sel_first(struct folder *f)
{
	int i;

	for (i = 0; i < f->n; i++)
		if (fm_selected(f, i))
			return i;
	return -1;
}

static void fm_select_all(struct win *w)
{
	struct folder *f = w->data;
	int i;

	picks_clear();
	for (i = 0; i < f->n; i++)
		f->items[i].picked = 1;
	f->sel = f->n ? 0 : -1;
	win_redraw(w);
}

static void fm_clip_set(struct win *w, int cut)
{
	struct folder *f = w->data;
	char hdr[2], line[280];
	int fd, i, n = 0;

	if (f->vol == TRASH)
		return;
	if ((fd = open(FMCLIP, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) {
		alert("The clipboard couldn't be written.", "OK", NULL, NULL);
		return;
	}
	hdr[0] = cut ? 'X' : 'C';
	hdr[1] = '\n';
	write(fd, hdr, 2);
	for (i = 0; i < f->n; i++) {
		char *q = line;
		struct item *it = &f->items[i];

		if (!fm_selected(f, i))
			continue;
		q = put_num(q, f->vol, 0);
		*q++ = '\t';
		q = put_num(q, it->kind, 0);
		*q++ = '\t';
		q = put_str(q, f->path);
		*q++ = '\t';
		q = put_str(q, it->name);
		*q++ = '\n';
		write(fd, line, q - line);
		n++;
	}
	close(fd);
	if (!n)
		unlink(FMCLIP);
}

static void fm_uniq_name(struct folder *f, const char *base, char *out, int n)
{
	int k = 2, i, used;

	for (;;) {
		char suf[8], *q = suf;

		strncpy(out, base, n - 8);
		out[n - 8] = 0;
		*q++ = ' ';
		q = put_num(q, k, 0);
		strncat(out, suf, n - strlen(out) - 1);
		used = 0;
		for (i = 0; i < f->n; i++)
			if (!strcasecmp(f->items[i].name, out)) {
				used = 1;
				break;
			}
		if (!used)
			return;
		k++;
	}
}

static int fm_nested(const char *from, const char *to)
{
	int n = strlen(from);

	return !strncmp(from, to, n) && (to[n] == '/' || to[n] == ':');
}

static int fm_split4(char *line, char *out[4])
{
	int n = 0;
	char *p = line;

	while (n < 4) {
		char *t;

		out[n++] = p;
		t = strchr(p, '\t');
		if (!t)
			return 0;
		*t = 0;
		p = t + 1;
	}
	return 1;
}

static void fm_paste(struct win *w)
{
	struct folder *f = w->data;
	char *buf, *p;
	char line[320];
	int fd, n;

	if (f->vol == TRASH || !writable(f->vol)) {
		alert(f->vol == 0 ? "The Nugget disk can't be changed." :
		      "That disk is locked: nothing can be put on it.", "OK", NULL, NULL);
		return;
	}
	if ((fd = open(FMCLIP, O_RDONLY)) < 0)
		return;
	if (!(buf = malloc(2049))) {
		close(fd);
		return;
	}
	n = read(fd, buf, 2048);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	if (n < 2 || buf[1] != '\n' || (buf[0] != 'C' && buf[0] != 'X')) {
		free(buf);
		return;
	}
	fmq_reset(buf[0] == 'X');
	fmq.e = calloc(FMQ_MAX, sizeof(*fmq.e));
	if (!fmq.e) {
		free(buf);
		return;
	}
	p = buf + 2;
	while (*p && fmq.n < FMQ_MAX) {
		char *eol = strchr(p, '\n'), *fld[4];
		int cut = buf[0] == 'X';

		if (!eol)
			eol = p + strlen(p);
		n = eol - p;
		if (n >= (int)sizeof(line))
			n = sizeof(line) - 1;
		memcpy(line, p, n);
		line[n] = 0;
		p = *eol ? eol + 1 : eol;
		if (!fm_split4(line, fld))
			continue;
		{
			int fvol = atoi_(fld[0]), kind = atoi_(fld[1]);
			char *dir = fld[2], *name = fld[3];
			char from[180], to[200], uname[32];
			int op;

			child_of(fvol, from, dir, name);
			if (fvol == f->vol && !strcmp(dir, f->path) && cut)
				continue;	/* cut/paste in the same folder: no-op */
			if (!cut && fvol == f->vol && !strcmp(dir, f->path)) {
				fm_uniq_name(f, name, uname, sizeof(uname));
				name = uname;
			}
			child_of(f->vol, to, f->path, name);
			if (kind == K_FOLDER && fvol == f->vol && fm_nested(from, to))
				continue;
			if (cut && fvol == f->vol)
				op = FMQ_MOVE;
			else {
				op = FMQ_COPY;
				if (cut) {	/* across disks: copy it, then remove it */
					if (!fmq_add(fvol, f->vol, kind, FMQ_COPY, from, to, name, 0))
						break;
					if (!fmq_add(fvol, fvol, kind, FMQ_REMOVE, from, "", name, 1))
						break;
					continue;
				}
			}
			if (!fmq_add(fvol, f->vol, kind, op, from, to, name, 0))
				break;
		}
	}
	free(buf);
	if (!fmq.n) {
		fmq_clear();
		return;
	}
	fmq.on = 1;
}

static void fm_delete_ok(int yes)
{
	if (yes && fmq.e)
		fmq.on = 1;
	else
		fmq_clear();
}

static void fm_delete(struct win *w)
{
	struct folder *f = w->data;
	int i, keep;

	if (f->vol == TRASH || !writable(f->vol)) {
		alert(f->vol == 0 ? "The Nugget disk can't be changed." :
		      "That disk is locked: nothing on it can be changed.", "OK", NULL, NULL);
		return;
	}
	keep = f->vol == 1 || is_mac(f->vol);
	fmq_reset(0);
	fmq.e = calloc(FMQ_MAX, sizeof(*fmq.e));
	if (!fmq.e)
		return;
	for (i = 0; i < f->n && fmq.n < FMQ_MAX; i++) {
		char from[180];

		if (!fm_selected(f, i))
			continue;
		child_of(f->vol, from, f->path, f->items[i].name);
		fmq_add(f->vol, f->vol, f->items[i].kind, keep ? FMQ_TRASH : FMQ_REMOVE,
			from, "", f->items[i].name, 0);
	}
	if (!fmq.n) {
		fmq_clear();
		return;
	}
	if (keep) {
		fmq.on = 1;
		return;
	}
	{
		char q[140], nb[8];

		q[0] = 0;
		put_num(nb, fmq.n, 0)[0] = 0;
		if (fmq.n == 1) {
			cat(q, sizeof(q), "Permanently delete \"", fmq.e[0].name, "\"?", (char *)0);
		} else
			cat(q, sizeof(q), "Permanently delete these ", nb, " items?", (char *)0);
		alert(q, "Cancel", "Delete", fm_delete_ok);
	}
}

static void fm_mkdir_done(const char *a, int vol)
{
#ifdef MACDISK
	if (!ok(a)) {
		alert("The folder couldn't be created.", "OK", NULL, NULL);
		return;
	}
#else
	(void)a;
#endif
	after_change(vol, vol);
}

static void fm_new_folder(struct win *w)
{
	struct folder *f = w->data;
	char name[32], full[180];
	int k = 1, i, used;

	if (f->vol == TRASH || !writable(f->vol)) {
		alert(f->vol == 0 ? "The Nugget disk can't be changed." :
		      "That disk is locked: nothing on it can be changed.", "OK", NULL, NULL);
		return;
	}
	for (;;) {
		if (k == 1)
			strcpy(name, "New Folder");
		else {
			strcpy(name, "New Folder ");
			put_num(name + 11, k, 0);
		}
		used = 0;
		for (i = 0; i < f->n; i++)
			if (!strcasecmp(f->items[i].name, name)) {
				used = 1;
				break;
			}
		if (!used)
			break;
		k++;
	}
	child_of(f->vol, full, f->path, name);
	if (is_mac(f->vol)) {
		char loc[190];

		loc_of(f->vol, full, loc);
		hfs_ask(fm_mkdir_done, f->vol, "k", loc, NULL);
		return;
	}
	if (mkdir(full, 0755) < 0) {
		alert("The folder couldn't be created.", "OK", NULL, NULL);
		return;
	}
	after_change(f->vol, f->vol);
}

static void fm_new_window(struct win *w)
{
	struct folder *f = w->data;

	folder_open_ex(f->vol, f->path, w->title, 1);
}

static void fm_rename_item(struct win *w, int i)
{
	struct folder *f = w->data;

	if (i < 0 || i >= f->n || f->vol == TRASH || !writable(f->vol))
		return;
	picks_clear();
	select_only(w, i, -1);
	ren.pend = 0;
	ren.serial = f->serial;
	ren.item = i;
	ren.desk = -1;
	ren_start();
}

/* ---- the File Browser's menu bar (File, Edit, View) ---- */

static void fm_add_key(const char *label, int arg, char key, int enabled)
{
	add_mitem(label, A_NONE, arg, enabled);
	if (menu_n) {
		mitems[menu_n - 1].key = key;
		mitems[menu_n - 1].arg = (u8)arg;
	}
}

static int fm_mtitle(struct win *w, int x, int y) { (void)w; (void)x; (void)y; return -1; }
static void fm_mtitle_draw(struct win *w, int t, int inv) { (void)w; (void)t; (void)inv; }

static void fm_mbuild(struct win *w, int t, int *x, int *y)
{
	struct folder *f = w ? w->data : NULL;
	int ro, cnt;

	if (!f)
		return;
	ro = f->vol == TRASH || !writable(f->vol);
	cnt = fm_sel_count(f);
	if (t == 0) {			/* File */
		fm_add_key("New Window", FM_ACT_NEWWIN, 'N', 1);
		fm_add_key("New Folder", FM_ACT_NEWFOLDER, 0, !ro);
		add_mitem("", A_NONE, 0, 0);
		fm_add_key("Close Window", FM_ACT_CLOSEWIN, 'W', 1);
	} else if (t == 1) {		/* Edit */
		fm_add_key("Rename", FM_ACT_RENAME, 0, cnt == 1 && !ro);
		add_mitem("", A_NONE, 0, 0);
		fm_add_key("Cut", FM_ACT_CUT, 'X', cnt > 0 && !ro);
		fm_add_key("Copy", FM_ACT_COPY, 'C', cnt > 0 && f->vol != TRASH);
		fm_add_key("Paste", FM_ACT_PASTE, 'V', !ro && fm_clip_exists());
		fm_add_key("Delete", FM_ACT_DELETE, 0, cnt > 0 && !ro);
		add_mitem("", A_NONE, 0, 0);
		fm_add_key("Select All", FM_ACT_SELALL, 'A', f->n > 0);
	} else {			/* View */
		fm_add_key("as Icons", FM_ACT_VIEW_ICONS, 0, 1);
		if (menu_n)
			mitems[menu_n - 1].check = !f->list;
		fm_add_key("as List", FM_ACT_VIEW_LIST, 0, 1);
		if (menu_n)
			mitems[menu_n - 1].check = f->list;
		add_mitem("", A_NONE, 0, 0);
		fm_add_key("by Name", FM_ACT_SORT_NAME, 0, 1);
		if (menu_n)
			mitems[menu_n - 1].check = f->sortby == 0;
		fm_add_key("by Size", FM_ACT_SORT_SIZE, 0, 1);
		if (menu_n)
			mitems[menu_n - 1].check = f->sortby == 1;
		fm_add_key("by Kind", FM_ACT_SORT_KIND, 0, 1);
		if (menu_n)
			mitems[menu_n - 1].check = f->sortby == 2;
	}
	*x = w->x;
	*y = w->y;
}

static void fm_mchoose(struct win *w, int t, int item)
{
	struct folder *f;
	int arg;

	(void)t;
	if (!w || w->ops != &folder_ops)
		return;
	f = w->data;
	arg = mitems[item].arg;
	switch (arg) {
	case FM_ACT_NEWWIN:
		fm_new_window(w);
		break;
	case FM_ACT_NEWFOLDER:
		fm_new_folder(w);
		break;
	case FM_ACT_CLOSEWIN:
		try_close(w);
		break;
	case FM_ACT_RENAME:
		if (fm_sel_count(f) == 1)
			fm_rename_item(w, fm_sel_first(f));
		break;
	case FM_ACT_COPY:
		fm_clip_set(w, 0);
		break;
	case FM_ACT_CUT:
		fm_clip_set(w, 1);
		break;
	case FM_ACT_PASTE:
		fm_paste(w);
		break;
	case FM_ACT_DELETE:
		fm_delete(w);
		break;
	case FM_ACT_SELALL:
		fm_select_all(w);
		break;
	case FM_ACT_VIEW_ICONS:
	case FM_ACT_VIEW_LIST:
		f->list = arg == FM_ACT_VIEW_LIST;
		f->sel = -1;
		f->scroll = 0;
		win_redraw(w);
		break;
	case FM_ACT_SORT_NAME:
	case FM_ACT_SORT_SIZE:
	case FM_ACT_SORT_KIND:
		f->sortby = arg == FM_ACT_SORT_NAME ? 0 : arg == FM_ACT_SORT_SIZE ? 1 : 2;
		sort_items(f);
		f->sel = -1;
		f->scroll = 0;
		win_redraw(w);
		break;
	}
}

/* ---- the File Browser's right-click menu ---- */

static struct win *fm_ctx_w;
static int fm_ctx_item = -1;

static void fm_ctx_build(void)
{
	struct win *w = fm_ctx_w;
	struct folder *f;
	int ro, cnt;

	if (!w || w->ops != &folder_ops)
		return;
	f = w->data;
	ro = f->vol == TRASH || !writable(f->vol);
	cnt = fm_sel_count(f);
	if (fm_ctx_item >= 0 && fm_ctx_item < f->n) {
		add_mitem("Open", A_NONE, FM_ACT_OPEN, cnt <= 1);
		add_mitem("", A_NONE, 0, 0);
		fm_add_key("Rename", FM_ACT_RENAME, 0, cnt == 1 && !ro);
		fm_add_key("Copy", FM_ACT_COPY, 0, f->vol != TRASH);
		fm_add_key("Cut", FM_ACT_CUT, 0, !ro);
		fm_add_key("Paste", FM_ACT_PASTE, 0, !ro && fm_clip_exists());
		add_mitem("", A_NONE, 0, 0);
		fm_add_key("Delete", FM_ACT_DELETE, 0, !ro);
	} else {
		fm_add_key("New Folder", FM_ACT_NEWFOLDER, 0, !ro);
		fm_add_key("Paste", FM_ACT_PASTE, 0, !ro && fm_clip_exists());
	}
}

static void fm_ctx_choose(int item, int arg)
{
	struct win *w = fm_ctx_w;
	struct folder *f;

	(void)item;
	if (!w || w->ops != &folder_ops)
		return;
	f = w->data;
	switch (arg) {
	case FM_ACT_OPEN:
		if (fm_ctx_item >= 0 && fm_ctx_item < f->n)
			open_item(w, fm_ctx_item);
		break;
	case FM_ACT_RENAME:
		fm_rename_item(w, fm_ctx_item);
		break;
	case FM_ACT_COPY:
		fm_clip_set(w, 0);
		break;
	case FM_ACT_CUT:
		fm_clip_set(w, 1);
		break;
	case FM_ACT_PASTE:
		fm_paste(w);
		break;
	case FM_ACT_DELETE:
		fm_delete(w);
		break;
	case FM_ACT_NEWFOLDER:
		fm_new_folder(w);
		break;
	}
}

static void folder_right(struct win *w, int x, int y)
{
	struct folder *f = w->data;
	int i, sx = f_side(w);

	if (sx && x < sx)
		return;
	if (x >= w->w - SBW)
		return;
	if (f->list && y < LHDR)
		return;
	i = hit_item(w, x, y);
	if (i >= 0) {
		if (!(f->items[i].picked || i == f->sel)) {
			picks_clear();
			select_only(w, i, -1);
		}
	} else {
		picks_clear();
		select_only(w, -1, -1);
	}
	fm_ctx_w = w;
	fm_ctx_item = i;
	open_context(mx, my, fm_ctx_build, fm_ctx_choose);
}
#endif

#if defined(MACPLUS) && !defined(NO_FLOPPIES)
/* ---- NuggetInstall: Nugget Linux onto blank floppies ---- */

/*
 * As the Plus desktop's NuggetInstall (desktop/nuginstall.c): it looks at
 * what's in each drive and says what to put where; with two drives a disk
 * is copied from one to the other, with one a part at a time, the disks
 * swapped (each swap checked: the disk copied is known by its first 4 KB,
 * and told from the new copy by its last 4 KB, which is written last).
 *
 * The floppy work is a helper's, fdcopy -s (fdcopy.c): looking at a disk,
 * the sums, and the copy, through its buffers, a dot a piece back to us.
 * We only ask the drives if there's a disk in (an ioctl: no waiting), so
 * the desktop goes on while it works. Cancel (or closing it) kills the
 * helper, which gives its memory back.
 *
 * Disks: disk 1 has the loader's header at 0xA00 (floppy/layout.h), disk 2
 * its own there.
 */
#define MACFD_STATUS	_IOR(2, 0x60, int)	/* bit 0: a disk in, bit 1: locked */
#define NI_W	420
#define NI_H	296
#define NBW	104
#define NBH	22
#define NBY	(NI_H - 36)
#define NDY	166			/* the drives' pictures */
#define NDW	172
#define NDH	42
#define NPY	(NDY + NDH + 22)	/* the progress bar */
#define NCH	200			/* a disk: 800 KB in 4 KB pieces */
#define MINBUF	8			/* the least to copy with, one drive */
#define MINBUF2	3			/* ...two drives */
#define RESERVE	8
#define FACT_SECS 15

enum { D_EMPTY, D_D1, D_D2, D_BLANK, D_MAC, D_OTHER, D_COPY };
enum { NS_WELCOME, NS_NEED_SRC, NS_NEED_DST, NS_CONFIRM, NS_COPY, NS_AGAIN_SRC,
       NS_AGAIN_DST, NS_DONE, NS_FAILED, NS_NODRIVE, NS_LOOK };

static const char *const facts[] = {
	"The chicken nugget was developed in the 1950s by Robert C. Baker.",
	"Most nuggets are made of chicken, but this one is made of Linux.",
	"Chicken nuggets were originally called \"Chicken Crispies\".",
	"Perdue Farms trademarked dinosaur-shaped nuggets in 1991.",
	"Chicken nuggets typically contain 40 to 50 calories per piece.",
	"Chicken nuggets were first developed in a Cornell University lab in 1963.",
	"McDonald's released their popular nuggets in the US in 1983.",
};
#define NFACTS	(int)(sizeof(facts) / sizeof(facts[0]))

struct ni {
	struct drv {
		int dev, fd, kind, locked, has2, erase_ok, same;
		char id[9], name[28];
	} dr[2];
	int ndrv, st, held, blink, step, ndisks, want, src, dst;
	char setid[9];
	int parts, part, pa, pb, writing, done_ops;
	long srcsum, dstsum;
	int fact;
	long long fact_at, poll_at;
	char head[64], body[480], note[120];
	const char *blab[3];
	int cy;				/* the welcome's choice: its y */
	/* the helper: its pid, its pipes, the answer it's working on */
	pid_t hpid;
	int hin, hout, rn;
	char rbuf[96];
	void (*k)(const char *ans);
	int look;			/* the drive being looked at (i) */
};

static struct win *ni_win;
static struct ni *N;


static const char *dname(int i)
{
	return N->dr[i].dev ? "external drive" : "internal drive";
}

static const char *what(int k)
{
	if ((N->ndisks ? N->ndisks : N->want) == 1)
		return "the Nugget Linux Single Disk";
	return k == 1 ? "Nugget Linux Disk 1" : "Nugget Linux Disk 2";
}

static const char *contents(int i)
{
	static char s[34];
	struct drv *d = &N->dr[i];

	switch (d->kind) {
	case D_EMPTY:
		return "empty";
	case D_D1:
		return d->has2 ? "Nugget Linux Disk 1" : "Nugget Linux Single Disk";
	case D_D2:
		return "Nugget Linux Disk 2";
	case D_COPY:
		if ((N->ndisks ? N->ndisks : N->want) == 1)
			return "Nugget Linux Single Disk";
		return N->step == 1 ? "Nugget Linux Disk 1" : "Nugget Linux Disk 2";
	case D_MAC:
		SET(s, "\"", d->name, "\"");
		return s;
	case D_BLANK:
		return d->locked ? "Locked disk" : "Blank disk";
	}
	return d->locked ? "Locked disk" : "A disk";
}

static int wants_disk(int i)
{
	if (N->dr[i].kind != D_EMPTY)
		return 0;
	switch (N->st) {
	case NS_NEED_SRC:
	case NS_AGAIN_SRC:
	case NS_AGAIN_DST:
		return 1;
	case NS_NEED_DST:
		return N->ndrv == 1 || i == N->dst;
	}
	return 0;
}

static int box_x(int i)
{
	return N->ndrv == 1 ? (NI_W - NDW) / 2 : i == 0 ? NI_W / 2 - NDW - 22 : NI_W / 2 + 22;
}

static int nbx(int i)
{
	return NI_W - 20 - NBW - (i == 1 ? 0 : i == 0 ? NBW + 14 : 2 * (NBW + 14));
}

/* s, broken into lines at spaces to fit w ('\n' a new line): the y after */
static int wrap(int x, int y, int w, const char *s, int draw)
{
	while (*s) {
		int n = 0, fit = 0;

		while (s[n] && s[n] != '\n') {
			while (s[n] && s[n] != ' ' && s[n] != '\n')
				n++;
			if (text_w(s, n) > w && fit)
				break;
			fit = n;
			if (s[n] == ' ')
				n++;
		}
		if (!fit || s[fit] == '\n' || !s[fit])
			fit = n;
		if (draw)
			text_n(x, y, s, fit, BLACK);
		y += font_h + 1;
		s += fit;
		while (*s == ' ')
			s++;
		if (*s == '\n') {
			s++;
			y += 4;
		}
	}
	return y;
}

/* a circle of radius r at cx, cy: its outline, or filled */
static void circle(int cx, int cy, int r, int filled)
{
	int x, y;

	for (y = -r; y <= r; y++)
		for (x = -r; x <= r; x++) {
			int d = x * x + y * y;

			if (filled ? d <= r * r + 1 : d <= r * r + r && d > r * r - r)
				fill(cx + x, cy + y, cx + x + 1, cy + y + 1, BLACK);
		}
}

static const char *const choice[2] = { "Two-disk set (desktop)", "Single disk (shell only)" };

static int choice_x(int c)
{
	return c ? 16 + 16 + str_w(choice[0]) + 28 : 16;
}

static int prog_on(void)
{
	return N->st == NS_COPY || N->st == NS_AGAIN_SRC || N->st == NS_AGAIN_DST ||
	       ((N->st == NS_NEED_DST || N->st == NS_CONFIRM) && N->ndrv == 1 && N->done_ops);
}

/* the welcome's text, when it's long, where the drives go */
static int ni_wfull(void)
{
	int y;

	if (N->st != NS_WELCOME)
		return 0;
	y = wrap(16, 22 + font_h, NI_W - 32, N->body, 0);
	if (N->note[0])
		y = wrap(16, y + 4, NI_W - 32, N->note, 0);
	return y + 6 + font_h + 2 > NDY - 18;
}

static void ni_draw(struct win *w, struct rect r)
{
	int ox = w->x, oy = w->y, y, i, c, full = ni_wfull();

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	/* the heading (bold: twice), a line, what to do, a note */
	text(ox + 16, oy + 12, N->head, BLACK);
	text(ox + 17, oy + 12, N->head, BLACK);
	fill(ox + 16, oy + 14 + font_h, ox + NI_W - 15, oy + 15 + font_h, BLACK);
	y = wrap(ox + 16, oy + 22 + font_h, NI_W - 32, N->body, 1);
	if (N->note[0])
		y = wrap(ox + 16, y + 4, NI_W - 32, N->note, 1);
	if (N->st == NS_WELCOME) {
		N->cy = y + 6 - oy;
		for (c = 0; c < 2; c++) {
			int x = ox + choice_x(c);

			circle(x + 5, y + 6 + 6, 5, 0);
			if ((c ? 1 : 2) == N->want)
				circle(x + 5, y + 6 + 6, 2, 1);
			text(x + 16, y + 6, choice[c], BLACK);
		}
		y += 6 + font_h + 2;
	}
	/* a Nugget Fact, if there's room above the drives */
	if (N->fact >= 0 && !full) {
		int bh = 3 * (font_h + 1), fy = oy + NDY - 30 - bh;

		if (fy < y + 8)
			fy = y + 8;
		if (fy + bh <= oy + NDY - 18) {
			text(ox + 16, fy, "Nugget Fact:", BLACK);
			text(ox + 17, fy, "Nugget Fact:", BLACK);
			wrap(ox + 16, fy + font_h + 1, NI_W - 32, facts[N->fact], 1);
		}
	}
	/* the drives: a box, its slot (a disk's edge in it), what's in it */
	for (i = 0; i < N->ndrv && !full; i++) {
		int x = ox + box_x(i), dy = oy + NDY, cx = x + NDW / 2, j;
		const char *cs = contents(i), *lab = N->dr[i].dev ? "External drive" : "Internal drive";

		rect(x, dy, NDW, NDH, BLACK);
		if (wants_disk(i)) {
			rect(x - 1, dy - 1, NDW + 2, NDH + 2, BLACK);
			rect(x - 2, dy - 2, NDW + 4, NDH + 4, BLACK);
			if (!N->blink) {	/* an arrow at it, blinking */
				fill(cx - 2, dy - 16, cx + 3, dy - 11, BLACK);
				for (j = 0; j < 7; j++)
					fill(cx - 7 + j, dy - 11 + j, cx + 8 - j, dy - 10 + j, BLACK);
			}
		}
		fill(cx - 40, dy + 9, cx + 41, dy + 14, BLACK);
		if (N->dr[i].kind != D_EMPTY)
			fill(cx - 36, dy + 10, cx + 37, dy + 13, WHITE);
		text(cx - str_w(cs) / 2, dy + 20, cs, BLACK);
		text(cx - str_w(lab) / 2, dy + NDH + 3, lab, BLACK);
	}
	/* from the drive copied to the one copied onto */
	if (N->ndrv == 2 && !full && N->st == NS_COPY) {
		int x0 = ox + box_x(0) + NDW + 4, x1 = ox + box_x(1) - 4, fy = oy + NDY + NDH / 2, j;

		fill(x0 + 2, fy - 1, x1 - 1, fy + 1, BLACK);
		for (j = 0; j < 6; j++)
			if (N->src == 0)
				fill(x1 - 2 - j, fy - j, x1 - 1 - j, fy + j, BLACK);
			else
				fill(x0 + 2 + j, fy - j, x0 + 3 + j, fy + j, BLACK);
	}
	if (prog_on()) {
		int pw = NI_W - 48;

		rect(ox + 24, oy + NPY, pw, 12, BLACK);
		fill(ox + 26, oy + NPY + 2, ox + 26 + (pw - 4) * N->done_ops / (2 * NCH), oy + NPY + 10, BLACK);
	}
	/* the buttons: [1] the default (heavier), [0] left of it, [2] left of that */
	for (i = 0; i < 3; i++) {
		int x = ox + nbx(i), by = oy + NBY;

		if (!N->blab[i])
			continue;
		fill(x, by, x + NBW, by + NBH, i == N->held ? BLACK : WHITE);
		rect(x, by, NBW, NBH, BLACK);
		if (i == 1) {
			rect(x - 2, by - 2, NBW + 4, NBH + 4, BLACK);
			rect(x - 3, by - 3, NBW + 6, NBH + 6, BLACK);
		}
		text(x + (NBW - str_w(N->blab[i])) / 2, by + (NBH - font_h) / 2, N->blab[i],
		     i == N->held ? WHITE : BLACK);
	}
}

/*
 * What was last drawn, a sum of each part: only what's changed is drawn
 * again (all of it, each time, made the window flash).
 */
static unsigned long sum_str(unsigned long h, const char *t)
{
	while (t && *t)
		h = (h ^ (u8)*t++) * 16777619UL;
	return h * 31 + 7;
}

static unsigned long ni_sum[8];		/* text, drives 2, flow, progress, buttons 3 */
static int ni_full_was = -1;

static void ni_part(int k, unsigned long v, struct rect r)
{
	if (ni_sum[k] == v)
		return;
	ni_sum[k] = v;
	repaint(r_and(R(ni_win->x + r.x0, ni_win->y + r.y0, ni_win->x + r.x1, ni_win->y + r.y1),
		      w_content(ni_win)));
}

static void ni_show(void)
{
	int i, full;

	if (quiet() || ni_win->tile || ni_win->shaded)
		return;
	full = ni_wfull();
	if (full != ni_full_was) {		/* (the drives in, or out): all */
		ni_full_was = full;
		memset(ni_sum, 0, sizeof(ni_sum));
		repaint(w_content(ni_win));
	}
	ni_part(0, sum_str(sum_str(sum_str(2166136261UL, N->head), N->body), N->note) * 31 +
		(N->st == NS_WELCOME ? N->want : 0) * 7 + N->fact + 1,
		R(0, 0, NI_W, full ? NBY - 8 : NDY - 18));
	for (i = 0; i < N->ndrv && !full; i++)
		ni_part(1 + i, sum_str(N->dr[i].kind * 3 + wants_disk(i) + 1, contents(i)),
			R(box_x(i) - 8, NDY - 18, box_x(i) + NDW + 8, NDY + NDH + 5 + font_h));
	if (N->ndrv == 2 && !full)
		ni_part(3, (N->st == NS_COPY) * 5 + N->src + 1,
			R(box_x(0) + NDW + 8, NDY, box_x(1) - 8, NDY + NDH));
	ni_part(4, prog_on() * 1000 + N->done_ops + 1, R(24, NPY, NI_W - 24, NPY + 12));
	for (i = 0; i < 3; i++)
		ni_part(5 + i, sum_str(i == N->held ? 2 : 1, N->blab[i]),
			R(nbx(i) - 3, NBY - 3, nbx(i) + NBW + 3, NBY + NBH + 3));
}

static void ni_show(void);

static void ni_show_progress(void)
{
	ni_show();
}

static void buttons(const char *left, const char *right)
{
	N->blab[0] = left;
	N->blab[1] = right;
	N->blab[2] = NULL;
	N->held = -1;
}

static int free_pages(void)
{
	char *p = strstr(slurp("/proc/meminfo"), "MemFree:");

	if (!p)
		return 0;
	p += 8;
	return pnum(&p) / 4;
}

/* --- the helper --- */

static void helper(const char *cmd, void (*k)(const char *ans))
{
	N->k = k;
	N->rn = 0;
	write(N->hin, cmd, strlen(cmd));
	write(N->hin, "\n", 1);
}

/* a command: its letter, a drive, numbers */
static void hcmd(char c, int d, int a, int b, int l, int nargs, void (*k)(const char *))
{
	char s[40], *p = s;

	*p++ = c;
	*p++ = ' ';
	p = put_num(p, d, 0);
	if (nargs > 0)
		*p++ = ' ', p = put_num(p, a, 0);
	if (nargs > 1)
		*p++ = ' ', p = put_num(p, b, 0);
	if (nargs > 2)
		*p++ = ' ', p = put_num(p, l, 0);
	helper(s, k);
}

static long ans_num(const char *a)
{
	long v = 0;
	int neg = 0;

	a += 2;
	if (*a == '-')
		neg = 1, a++;
	while (*a >= '0' && *a <= '9')
		v = v * 10 + *a++ - '0';
	return neg ? -v : v;
}

/* what the helper's said: dots (a piece each), and an answer line */
static void ni_helper_read(void)
{
	char b[64];
	int n = read(N->hout, b, sizeof(b)), i;

	if (n <= 0) {			/* gone (killed?): nothing more from it */
		fd_unwatch(N->hout);
		close(N->hout);
		N->hout = -1;
		return;
	}
	for (i = 0; i < n; i++) {
		if (b[i] == '.' && N->rn == 0) {
			N->done_ops++;
			if (N->done_ops % 4 == 0)
				ni_show_progress();
			continue;
		}
		if (b[i] != '\n') {
			if (N->rn < (int)sizeof(N->rbuf) - 1)
				N->rbuf[N->rn++] = b[i];
			continue;
		}
		N->rbuf[N->rn] = 0;
		N->rn = 0;
		if (N->k) {
			void (*k)(const char *) = N->k;

			N->k = NULL;
			k(N->rbuf);
		}
	}
}

/* --- the drives --- */

static int disk_in(int i)
{
	int s = 0;

	if (ioctl(N->dr[i].fd, MACFD_STATUS, &s) < 0)
		return 0;
	N->dr[i].locked = (s & 2) != 0;
	return s & 1;
}

static void ni_eject(int i)
{
	ioctl(N->dr[i].fd, FDEJECT, 0);
	N->dr[i].kind = D_EMPTY;
	N->dr[i].erase_ok = 0;
}

static int nempty(void)
{
	int i, n = 0;

	for (i = 0; i < N->ndrv; i++)
		n += N->dr[i].kind == D_EMPTY;
	return n;
}

static int ours(int i)
{
	return (N->dr[i].kind == D_D1 || N->dr[i].kind == D_D2) && N->ndisks &&
	       !strcmp(N->dr[i].id, N->setid);
}

static int is_src(int i)
{
	if (N->step == 1)
		return N->dr[i].kind == D_D1 && (N->dr[i].has2 ? 2 : 1) == N->want;
	return N->dr[i].kind == D_D2 && ours(i);
}

static int could_target(int i)
{
	switch (N->dr[i].kind) {
	case D_BLANK:
	case D_MAC:
	case D_OTHER:
		return 1;
	case D_D1:
	case D_D2:
		return N->ndisks && !ours(i);
	}
	return 0;
}

static const char *where(void)
{
	static char s[32];
	int i;

	if (N->ndrv == 1)
		return "the drive";
	if (nempty() == 2)
		return "either drive";
	for (i = 0; i < N->ndrv; i++)
		if (N->dr[i].kind == D_EMPTY)
			break;
	SET(s, "the ", dname(i < N->ndrv ? i : 0));
	return s;
}

/* why drive i's disk isn't wanted where it is, into note; then it's ejected */
static void out(int i, int as_src)
{
	struct drv *d = &N->dr[i];

	if (d->kind == D_COPY)
		SET(N->note, "The new disk is out: label it \"", what(N->step), "\".");
	else if (as_src && d->kind == D_D1 && N->step == 1 && (d->has2 ? 2 : 1) != N->want)
		SET(N->note, d->has2 ? "That's Nugget Linux Disk 1 of the two-disk set, but the "
		    "single disk was chosen." : "That's the single disk, but the two-disk set was chosen.");
	else if (d->kind == D_D2 && N->step == 1)
		SET(N->note, "Nugget Linux Disk 2 is out for now: it's copied after Disk 1.");
	else if (d->kind == D_D1 && N->step == 2 && ours(i))
		SET(N->note, "That's Nugget Linux Disk 1, which is done. Disk 2 is next.");
	else if (!as_src && ours(i))
		SET(N->note, "That's Nugget Linux Disk ", d->kind == D_D1 ? "1" : "2",
		    " of this set: it can't be written on.");
	else if (!as_src && d->locked)
		SET(N->note, "That disk is locked. Slide its tab to unlock it, or use another disk.");
	else if (d->kind == D_D1 || d->kind == D_D2)
		SET(N->note, "That disk is from a different Nugget Linux.");
	else if (as_src && N->ndrv == 2)
		SET(N->note, "The disk in the ", dname(i), " is out, to make room.");
	else
		SET(N->note, "That isn't ", what(N->step), ".");
	ni_eject(i);
}

static void fail(const char *h, const char *b);
static void welcome(void);
static void start_copy(void);
static void begin_read(void);
static void begin_write(void);

/* drive t as the one to write on: 0 it's ready, else waiting */
static int target_ok(int t)
{
	struct drv *d = &N->dr[t];

	if (d->kind == D_EMPTY || (N->ndrv == 1 && is_src(t)) || !could_target(t) || d->locked) {
		if (d->kind != D_EMPTY) {
			if (N->ndrv == 1 && is_src(t)) {
				SET(N->note, "That's the disk being copied. Put in a blank disk now.");
				ni_eject(t);
			} else
				out(t, 0);
		}
		N->st = NS_NEED_DST;
		N->dst = t;
		SET(N->head, "Insert a blank disk");
		SET(N->body, "Put a blank 800K disk in the ", N->ndrv == 1 ? "drive" : dname(t), ": ",
		    what(N->step), " goes onto it. Everything on it will be erased.");
		buttons(NULL, "Cancel");
		return 1;
	}
	if (d->kind != D_BLANK && !d->erase_ok) {
		N->st = NS_CONFIRM;
		N->dst = t;
		SET(N->head, "Erase this disk?");
		if (d->kind == D_MAC)
			SET(N->body, "The disk in the ", dname(t), " is the Mac disk \"", d->name,
			    "\". Everything on it will be erased, to put ", what(N->step), " on it.");
		else if (d->kind == D_OTHER)
			SET(N->body, "The disk in the ", dname(t), " has something on it. It will be "
			    "erased, to put ", what(N->step), " on it.");
		else
			SET(N->body, "The disk in the ", dname(t), " has a different Nugget Linux on "
			    "it. It will be erased, to put ", what(N->step), " on it.");
		buttons("Eject", "Install");
		return 1;
	}
	N->dst = t;
	return 0;
}

/* what's next, from what's in the drives */
static void plan(void)
{
	int i, s = -1;

	for (i = 0; i < N->ndrv; i++)
		if (is_src(i))
			s = i;
	if (s < 0) {
		if (!nempty()) {
			int e = N->ndrv - 1;

			for (i = N->ndrv - 1; i >= 0; i--)
				if (!could_target(i))
					e = i;
			out(e, 1);
		} else if (N->ndrv == 2)
			for (i = 0; i < N->ndrv; i++)
				if (N->dr[i].kind != D_EMPTY && !could_target(i))
					out(i, 1);
		N->st = NS_NEED_SRC;
		SET(N->head, "Insert ", what(N->step));
		if (N->step == 1 && N->want == 1)
			SET(N->body, "Put the single Nugget Linux disk (the shell, on one disk) in ",
			    where(), ".");
		else if (N->step == 1)
			SET(N->body, "Put ", what(1), " in ", where(), ". It's the disk that starts "
			    "Nugget Linux.");
		else
			SET(N->body, "Put Nugget Linux Disk 2 in ", where(), ".");
		buttons(NULL, "Cancel");
		return;
	}
	N->src = s;
	if (N->step == 1) {
		strcpy(N->setid, N->dr[s].id);
		N->ndisks = N->dr[s].has2 ? 2 : 1;
		SET(N->head, "Insert ", what(N->step));
	}
	if (N->ndrv == 1 || !target_ok(1 - s))
		start_copy();
}

/* --- the copy --- */

static void copy_text(void)
{
	char pt[32] = "", a[8], b[8];

	if (N->parts > 1) {
		put_num(a, N->part, 0);
		put_num(b, N->parts, 0);
		SET(pt, " (part ", a, " of ", b, ")");
	}
	SET(N->head, "Copying ", what(N->step));
	if (N->writing)
		SET(N->body, "Writing the new disk", pt, "...");
	else
		SET(N->body, "Reading ", what(N->step), pt, "...");
	if (N->ndrv == 1)
		ADD(N->body, "\nLeave the disk in till NuggetInstall asks for the other one.");
	buttons(NULL, "Cancel");
}

static void read_done(const char *a);
static void write_done(const char *a);

static void begin_read(void)
{
	N->pa = NCH * (N->part - 1) / N->parts;
	N->pb = NCH * N->part / N->parts;
	N->writing = 0;
	N->st = NS_COPY;
	copy_text();
	ni_show();
	hcmd('r', N->dr[N->src].dev, N->pa, N->pb, 0, 2, read_done);
}

static void begin_write(void)
{
	N->writing = 1;
	N->dr[N->dst].kind = D_COPY;
	N->st = NS_COPY;
	copy_text();
	ni_show();
	hcmd('w', N->dr[N->dst].dev, N->pa, N->pb, N->part == N->parts, 3, write_done);
}

static void got_srcsum(const char *a)
{
	N->srcsum = ans_num(a);
	N->note[0] = 0;
	begin_read();
}

static void got_bufs(const char *a)
{
	long n = ans_num(a);

	if (!n) {
		fail("Not enough memory", "There isn't enough free memory to copy the disk. "
		     "Close some programs and try again, or close the desktop and copy from the "
		     "text screen (the desktop starts again afterwards).");
		N->blab[2] = "Quit";
		N->blab[0] = "Close Desktop";
		ni_show();
		return;
	}
	N->parts = (NCH + n - 1) / n;
	N->part = 1;
	N->done_ops = 0;
	if (N->ndrv == 1 && N->parts > 1) {
		SET(N->note, "Looking at the end of the disk...");
		ni_show();
		hcmd('s', N->dr[N->src].dev, NCH - 1, 0, 0, 1, got_srcsum);
		return;
	}
	begin_read();
}

static void got_first(const char *a)
{
	if (ans_num(a) < 0) {
		fail("The disk can't be read", NULL);
		return;
	}
	hcmd('a', N->ndrv == 2 ? MINBUF2 : MINBUF, 0, 0, 0, 0, got_bufs);
}

static void start_copy(void)
{
	N->note[0] = 0;
	N->writing = 0;
	N->st = NS_LOOK;
	SET(N->head, "Copying ", what(N->step));
	SET(N->body, "Getting ready...");
	buttons(NULL, "Cancel");
	ni_show();
	hcmd('f', N->dr[N->src].dev, 0, 0, 0, 0, got_first);
}

static void disk_done(void)
{
	if (N->ndrv == 2)
		ni_eject(N->src);
	ni_eject(N->dst);
	if (N->step < N->ndisks) {
		N->step++;
		plan();
		SET(N->note, "Disk 1 is done: label the new disk \"Nugget Linux Disk 1\".");
		if (N->st == NS_NEED_SRC && N->ndrv == 2 && nempty() == 2)
			SET(N->body, "Put Nugget Linux Disk 2 in either drive, and another blank "
			    "disk in the other.");
		return;
	}
	N->st = NS_DONE;
	SET(N->head, "Nugget Linux is installed");
	if (N->ndisks == 2)
		SET(N->body, "The new set is ready. Label the disks \"Nugget Linux Disk 1\" and "
		    "\"Nugget Linux Disk 2\". To start it, put Disk 1 in the internal drive and "
		    "turn the Mac on; it asks for Disk 2.");
	else
		SET(N->body, "The new disk is ready: label it \"Nugget Linux\". To start it, put "
		    "it in the internal drive and turn the Mac on.");
	N->note[0] = 0;
	buttons("Quit", "Make Another");
}

static void read_done(const char *a)
{
	if (ans_num(a) < 0) {
		fail("The disk can't be read", NULL);
		return;
	}
	if (N->ndrv == 2) {
		begin_write();
		return;
	}
	ni_eject(N->src);
	if (N->part == 1) {
		target_ok(0);
		SET(N->head, "Now insert a blank disk");
	} else {
		N->st = NS_AGAIN_DST;
		SET(N->head, "Insert the new disk again");
		SET(N->body, "Put the disk you're installing on (the new disk) back in the drive.");
		buttons(NULL, "Cancel");
	}
	ni_show();
}

static void write_done(const char *a)
{
	if (ans_num(a) < 0) {
		fail("The new disk can't be written", NULL);
		return;
	}
	if (N->part < N->parts) {
		N->part++;
		if (N->ndrv == 2) {
			begin_read();
			return;
		}
		ni_eject(N->dst);
		N->st = NS_AGAIN_SRC;
		SET(N->head, "Insert ", what(N->step), " again");
		SET(N->body, "Put ", what(N->step), " (the disk being copied) back in the drive.");
		buttons(NULL, "Cancel");
		ni_show();
		return;
	}
	N->dr[N->dst].kind = D_COPY;
	disk_done();
	ni_show();
}

static void got_dstsum(const char *a)
{
	N->dstsum = ans_num(a);
	N->note[0] = 0;
	begin_write();
}

/* the target, accepted: with one drive, its last piece first (to know it
 * from the disk copied when it comes back) */
static void target_ready(void)
{
	if (N->ndrv == 1) {
		if (N->parts > 1) {
			SET(N->note, "Looking at the new disk...");
			ni_show();
			hcmd('s', N->dr[N->dst].dev, NCH - 1, 0, 0, 1, got_dstsum);
			return;
		}
		begin_write();
	} else
		start_copy();
}

static void fail(const char *h, const char *b)
{
	N->st = NS_FAILED;
	SET(N->head, h);
	if (b)
		SET(N->body, b);
	else if (N->writing)
		SET(N->body, "Writing the new disk failed. If it's locked, unlock it (slide its "
		    "tab); otherwise try another disk.");
	else
		SET(N->body, what(N->step), " couldn't be read: it may be damaged, or dirty. "
		    "Try again, or copy it from another set.");
	N->note[0] = 0;
	N->done_ops = 0;
	buttons("Quit", "Try Again");
	ni_show();
}

/* --- disks coming in --- */

/* a disk put back (one drive, a swap): is it the one wanted? */
static void again_checked(int i, int same)
{
	if (same && N->st == NS_AGAIN_DST && N->dr[i].locked) {
		SET(N->note, "That disk is locked now. Unlock it (slide its tab), and put it in again.");
		same = 0;
	}
	if (!same) {
		ni_eject(i);
		ni_show();
		return;
	}
	N->note[0] = 0;
	if (N->st == NS_AGAIN_SRC)
		begin_read();
	else
		begin_write();
}

static void got_againsum(const char *a)
{
	long s = ans_num(a);
	int i = N->look;

	if (N->st == NS_AGAIN_SRC && s != N->srcsum) {
		SET(N->note, "That's the new disk. Put in ", what(N->step), ", the disk being copied.");
		again_checked(i, 0);
	} else if (N->st == NS_AGAIN_DST && s == N->srcsum) {
		SET(N->note, "That's ", what(N->step), ", the disk being copied. Put in the new disk.");
		again_checked(i, 0);
	} else
		again_checked(i, 1);
}

static void inserted(int i)
{
	switch (N->st) {
	case NS_NEED_SRC:
	case NS_NEED_DST:
		if (N->st == NS_NEED_DST && N->ndrv == 1) {
			if (!target_ok(i))
				target_ready();
			break;
		}
		N->note[0] = 0;
		plan();
		break;
	case NS_AGAIN_SRC:
	case NS_AGAIN_DST:
		/* the disk copied and the new one start the same; the new one's
		 * end isn't copied yet */
		if (N->dr[i].kind != D_EMPTY && N->dr[i].same && N->srcsum != N->dstsum) {
			N->look = i;
			hcmd('s', N->dr[i].dev, NCH - 1, 0, 0, 1, got_againsum);
			return;
		}
		if (!N->dr[i].same)
			SET(N->note, N->st == NS_AGAIN_SRC ? "That isn't " : "That isn't the disk "
			    "you're installing on.", N->st == NS_AGAIN_SRC ? what(N->step) : "",
			    N->st == NS_AGAIN_SRC ? "." : "");
		again_checked(i, N->dr[i].same);
		return;
	}
	ni_show();
}

/* the helper's look at a disk: "i K HAS2 ID SAME NAME" */
static void identified(const char *a)
{
	int i = N->look;
	struct drv *d = &N->dr[i];
	int st = N->st;

	d->kind = a[2] == '1' ? D_D1 : a[2] == '2' ? D_D2 : a[2] == 'm' ? D_MAC :
		  a[2] == 'x' ? D_OTHER : D_BLANK;
	d->erase_ok = 0;
	d->has2 = a[4] == '1';
	memcpy(d->id, a + 6, 8);
	d->id[8] = 0;
	d->same = a[15] == '1';
	strncpy(d->name, a + 17, sizeof(d->name) - 1);
	N->note[0] = 0;
	if (st == NS_WELCOME || st == NS_DONE || st == NS_FAILED || st == NS_CONFIRM) {
		if (st == NS_WELCOME && d->kind == D_D1) {
			N->want = d->has2 ? 2 : 1;
			welcome();
		}
		ni_show();
	} else
		inserted(i);
}

static void identify(int i)
{
	N->look = i;
	SET(N->note, "Looking at the disk in the ", dname(i), "...");
	ni_show();
	hcmd('i', N->dr[i].dev, 0, 0, 0, 0, identified);
}

/* now and then while waiting: disks in or out */
static void poll_drives(void)
{
	int i;

	if (N->k || N->hout < 0 || N->st == NS_NODRIVE)
		return;
	for (i = 0; i < N->ndrv; i++) {
		int in = disk_in(i);

		if (in && N->dr[i].kind == D_EMPTY) {
			identify(i);
			return;
		}
		if (!in && N->dr[i].kind != D_EMPTY) {
			N->dr[i].kind = D_EMPTY;
			N->dr[i].erase_ok = 0;
			if ((N->st == NS_NEED_SRC || N->st == NS_NEED_DST || N->st == NS_CONFIRM) &&
			    !(N->ndrv == 1 && N->done_ops))
				plan();
			ni_show();
		}
	}
}

static void welcome(void)
{
	int n = free_pages() - RESERVE, p;
	char k[8];

	N->st = NS_WELCOME;
	N->ndisks = 0;
	SET(N->head, "Welcome to NuggetInstall");
	SET(N->body, "NuggetInstall copies Nugget Linux onto blank 800K floppies (everything on "
	    "them is erased). You can do a single disk shell-only install, or a dual-disk "
	    "desktop set install.\n");
	if (N->ndrv == 2)
		ADD(N->body, "Each disk is copied from one drive to the other.");
	else {
		p = n >= MINBUF ? (NCH + n - 1) / n : 0;
		put_num(k, 2 * p - 1, 0);
		if (p == 1)
			ADD(N->body, "With one drive, you'll swap each disk for its new copy once.");
		else if (p && p <= 3)
			ADD(N->body, "With one drive, you'll swap disks about ", k, " times for each disk.");
		else {
			if (p)
				ADD(N->body, "With one drive and the desktop open, that's about ", k,
				    " swaps a disk. ");
			else
				ADD(N->body, "With one drive and the desktop open, there isn't memory "
				    "to copy through. ");
			ADD(N->body, "Close Desktop copies from the text screen instead, with far fewer.");
			N->note[0] = 0;
			buttons(p ? "Copy Here" : NULL, "Close Desktop");
			N->blab[2] = "Quit";
			return;
		}
	}
	N->note[0] = 0;
	buttons("Quit", "Begin");
}

/* Close Desktop: the shell's installer, then the desktop again */
static const char *after_quit;

static void ni_button(int b)
{
	const char *l = N->blab[b];

	if (!l)
		return;
	if (!strcmp(l, "Quit") || !strcmp(l, "Cancel")) {
		win_close(ni_win);
		return;
	}
	if (!strcmp(l, "Close Desktop")) {
		after_quit = "echo; nuggetinstall; echo 'Starting the desktop again...'; exec desktop";
		quit = 1;
	} else if (!strcmp(l, "Begin") || !strcmp(l, "Copy Here")) {
		N->step = 1;
		N->ndisks = 0;
		plan();
	} else if (!strcmp(l, "Make Another")) {
		N->step = 1;
		welcome();
	} else if (!strcmp(l, "Try Again")) {
		N->note[0] = 0;
		if (N->ndrv == 1)
			ni_eject(0);
		else if (N->writing)
			ni_eject(N->dst);
		plan();
	} else if (!strcmp(l, "Install")) {
		N->dr[N->dst].erase_ok = 1;
		if (N->ndrv == 1 && N->done_ops)
			target_ready();
		else
			plan();
	} else if (!strcmp(l, "Eject")) {
		ni_eject(N->dst);
		if (N->ndrv == 1 && N->done_ops)
			target_ok(N->dst);
		else
			plan();
	}
	ni_show();
}

static int ni_on_button(int x, int y)
{
	int i;

	for (i = 0; i < 3; i++)
		if (N->blab[i] && x >= nbx(i) && x < nbx(i) + NBW && y >= NBY && y < NBY + NBH)
			return i;
	return -1;
}

static void ni_click(struct win *w, int x, int y, int dbl)
{
	int c;

	if (N->st == NS_WELCOME && y >= N->cy - 2 && y <= N->cy + font_h + 2)
		for (c = 0; c < 2; c++)
			if (x >= choice_x(c) && x < choice_x(c) + 16 + str_w(choice[c])) {
				N->want = c ? 1 : 2;
				welcome();
				ni_show();
				return;
			}
	N->held = ni_on_button(x, y);
	if (N->held >= 0)
		ni_show();
}

static void ni_up(struct win *w, int x, int y)
{
	int b = N->held;

	if (b < 0)
		return;
	N->held = -1;
	ni_show();
	if (ni_on_button(x - w->x, y - w->y) == b)
		ni_button(b);
}

static void ni_key(struct win *w, const char *s, int n)
{
	if (n != 1)
		return;
	if (s[0] == '\r' || s[0] == '\n')
		ni_button(1);
	else if (s[0] == 033 || s[0] == 'Q' - '@' || s[0] == 'W' - '@')
		win_close(w);
}

static void ni_tick(struct win *w)
{
	long long t = now_ms();

	if (t - N->fact_at >= FACT_SECS * 1000) {
		int f;

		do
			f = rand() % NFACTS;
		while (f == N->fact);
		N->fact = f;
		N->fact_at = t;
		ni_show();
	}
	if (t - N->poll_at < 500)
		return;
	N->poll_at = t;
	N->blink = !N->blink;
	if (!quiet() && !w->tile && !w->shaded) {
		int i;

		for (i = 0; i < N->ndrv; i++)
			if (wants_disk(i)) {
				int cx = w->x + box_x(i) + NDW / 2;

				repaint(R(cx - 8, w->y + NDY - 16, cx + 9, w->y + NDY - 4));
			}
	}
	poll_drives();
	ni_show();		/* (what changed while a menu was open, too) */
}

static void ni_close(struct win *w)
{
	int i;

	if (N->hpid > 0) {		/* (its buffers, its drives: given back) */
		kill(N->hpid, SIGKILL);
		waitpid(N->hpid, NULL, 0);
	}
	if (N->hin >= 0)
		close(N->hin);
	if (N->hout >= 0) {
		fd_unwatch(N->hout);
		close(N->hout);
	}
	for (i = 0; i < N->ndrv; i++)
		close(N->dr[i].fd);
	free(N);
	N = NULL;
	ni_win = NULL;
	release_drives();
}

static const struct win_ops ni_ops = { ni_draw, ni_key, ni_close, ni_click, ni_tick, NULL, ni_up,
	.app = "NuggetInstall" };

static void nuginstall(void)
{
	static char dev[] = "/dev/fd0";
	struct win *w;
	int i, pin[2], pout[2];

	if (ni_win) {
		win_present(ni_win);
		return;
	}
	hold_drives();
	N = calloc(1, sizeof(*N));
	w = new_win(NI_W, NI_H, "NuggetInstall", &ni_ops);
	if (!N || !w) {
		free(N);
		free(w);
		N = NULL;
		release_drives();
		return;
	}
	N->hin = N->hout = -1;
	N->fact = -1;
	N->held = -1;
	N->want = 2;
	N->step = 1;
	srand(time(NULL) ^ getpid());
	for (i = 0; i < 2; i++) {
		dev[7] = '0' + i;
		if (access(dev, F_OK))
			continue;
		N->dr[N->ndrv].dev = i;
		N->dr[N->ndrv].fd = open(dev, O_RDONLY | O_NONBLOCK);
		if (N->dr[N->ndrv].fd >= 0)
			N->ndrv++;
	}
	/* the helper, on two pipes */
	if (N->ndrv && pipe(pin) == 0) {
		if (pipe(pout) == 0) {
			N->hpid = vfork();
			if (N->hpid == 0) {
				dup2(pin[0], 0);
				dup2(pout[1], 1);
				close(pin[0]);
				close(pin[1]);
				close(pout[0]);
				close(pout[1]);
				execl("/bin/fdcopy", "fdcopy", "-s", (char *)0);
				_exit(127);
			}
			close(pout[1]);
			N->hout = pout[0];
			fcntl(N->hout, F_SETFD, FD_CLOEXEC);
			fd_watch(N->hout, ni_helper_read);
		}
		close(pin[0]);
		N->hin = pin[1];
		fcntl(N->hin, F_SETFD, FD_CLOEXEC);
	}
	if (!N->ndrv || N->hout < 0) {
		N->st = NS_NODRIVE;
		SET(N->head, "No floppy drives");
		SET(N->body, "NuggetInstall found no floppy drive to use.");
		buttons(NULL, "Quit");
	} else
		welcome();
	w->data = N;
	ni_win = w;
	ni_full_was = -1;
	w->x = ((SW - NI_W - 2) / 2 + 1 + 4) & ~7;
	w->y = MBH + (SH - MBH - NI_H - 22) / 2 + TOP;
	win_add(w);
}

#endif

#if defined(FLOPPIES) || defined(WALLPICS)
static const u16 ring_bits[12] = { 0x0F00, 0x30C0, 0x4020, 0x4020, 0x8010, 0x8010,
	0x8010, 0x8010, 0x4020, 0x4020, 0x30C0, 0x0F00 };
static const u16 dot_bits[12] = { 0, 0, 0, 0x0F00, 0x1F80, 0x1F80, 0x1F80, 0x1F80,
	0x0F00, 0, 0, 0 };

/* a radio button: a ring, a dot in it when on (grayed: disabled) */
static void radio(int x, int y, int on, const char *label, int en)
{
	fill(x, y, x + 90, y + 14, WHITE);
	blit(x, y + 1, 12, 12, ring_bits, P_SET);
	if (on)
		blit(x, y + 1, 12, 12, dot_bits, P_SET);
	text(x + 18, y + (14 - font_h) / 2, label, BLACK);
	if (!en)
		fill(x, y, x + 90, y + 14, DIM);
}
#endif

#ifdef FLOPPIES
/* ---- Floppy Saver: format a floppy as a Mac disk, bad sectors set aside ---- */

/*
 * As the Plus desktop's FloppySaver (nxfiles.c, saver_app): the drive,
 * the disk's name and size, then Format (after an alert). The work is the
 * floppysaver command's (hfs/floppysaver.c, libhfs: on the set, not the
 * single disk), run as a helper with -m: it says how far it's got, a line
 * at a time, and we draw the bar for the 80 tracks.
 */
#define SV_W	330
#define SV_H	218
#define SV_X	84
#define SV_DRIVE_Y 52
#define SV_NAME_Y 76
#define SV_SIZE_Y 108
#define SV_STAT_Y 134
#define SV_BAR_Y 154
#define SV_BTN_Y (SV_H - 34)
#define SV_FMT_X (SV_W - 16 - 84)
#define SV_QUIT_X (SV_FMT_X - 14 - 84)

struct saver {
	int drive, sides, have[2], track, held;
	char name[28], msg[120], how[80];
	struct nf nf;			/* (the name's editing: nugfield.h) */
	int ndrag;			/* a selection being dragged in it */
	pid_t pid;			/* the helper, while it formats */
	int fd, rn, quit_after;
	char rbuf[128];
};

static struct win *sv_win;
static struct saver *SV;

static void sv_button(int x0, int y0, int x, const char *t, int def)
{
	int held = SV->held == x;

	fill(x0 + x, y0 + SV_BTN_Y, x0 + x + 84, y0 + SV_BTN_Y + 20, held ? BLACK : WHITE);
	rect(x0 + x, y0 + SV_BTN_Y, 84, 20, BLACK);
	if (def) {
		rect(x0 + x - 2, y0 + SV_BTN_Y - 2, 88, 24, BLACK);
		rect(x0 + x - 3, y0 + SV_BTN_Y - 3, 90, 26, BLACK);
	}
	text(x0 + x + (84 - str_w(t)) / 2, y0 + SV_BTN_Y + (20 - font_h) / 2, t, held ? WHITE : BLACK);
}

static void sv_draw(struct win *w, struct rect r)
{
	int x0 = w->x, y0 = w->y, tw = str_w(SV->name), busy = SV->pid > 0, y, k, n;
	const char *m = SV->msg;

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	text(x0 + 16, y0 + 10, "Formats a floppy, sets any bad sectors aside,", BLACK);
	text(x0 + 16, y0 + 10 + font_h + 2, "and makes it a Mac disk.", BLACK);
	text(x0 + 16, y0 + SV_DRIVE_Y + (14 - font_h) / 2, "Drive:", BLACK);
	text(x0 + 16, y0 + SV_NAME_Y + 3, "Name:", BLACK);
	text(x0 + 16, y0 + SV_SIZE_Y + (14 - font_h) / 2, "Size:", BLACK);
	radio(x0 + SV_X, y0 + SV_DRIVE_Y, SV->drive == 0, "Internal", SV->have[0]);
	radio(x0 + SV_X + 110, y0 + SV_DRIVE_Y, SV->drive == 1, "External", SV->have[1]);
	rect(x0 + SV_X, y0 + SV_NAME_Y, SV_W - SV_X - 16, 20, BLACK);
	(void)tw;
	tbox_draw(&SV->nf, x0 + SV_X + 4, y0 + SV_NAME_Y + 3, SV_W - SV_X - 24, !busy);
	radio(x0 + SV_X, y0 + SV_SIZE_Y, SV->sides == 2, "800K", 1);
	radio(x0 + SV_X + 110, y0 + SV_SIZE_Y, SV->sides == 1, "400K", 1);
	/* the message (two lines at most), then the bar or how it went */
	y = y0 + SV_STAT_Y;
	n = strlen(m);
	if (text_w(m, n) > SV_W - 32) {
		for (k = n; k > 0 && (m[k] != ' ' || text_w(m, k) > SV_W - 32); k--)
			;
		if (k > 0) {
			text_n(x0 + 16, y, m, k, BLACK);
			m += k + 1;
			y += font_h + 3;
		}
	}
	text(x0 + 16, y, m, BLACK);
	y += font_h + 3;
	if (SV->track >= 0) {
		rect(x0 + 16, y0 + SV_BAR_Y, SV_W - 32, 12, BLACK);
		fill(x0 + 18, y0 + SV_BAR_Y + 2, x0 + 18 + (SV_W - 36) * (SV->track + 1) / 80,
		     y0 + SV_BAR_Y + 10, BLACK);
	} else if (SV->how[0])
		text(x0 + 16, max(y, y0 + SV_BAR_Y), SV->how, BLACK);
	sv_button(x0, y0, SV_QUIT_X, "Quit", 0);
	sv_button(x0, y0, SV_FMT_X, "Format", 1);
}

/* the message and the bar only (each track: all of it was too slow) */
static void sv_status_area(void)
{
	if (quiet() || sv_win->tile || sv_win->shaded)
		return;
	repaint(r_and(R(sv_win->x + 16, sv_win->y + SV_STAT_Y, sv_win->x + SV_W - 16,
			sv_win->y + SV_BTN_Y - 4), w_content(sv_win)));
}

static void sv_status(const char *m)
{
	strncpy(SV->msg, m, sizeof(SV->msg) - 1);
	SV->msg[sizeof(SV->msg) - 1] = 0;
	win_redraw(sv_win);
}

static void sv_done(void)
{
	close(SV->fd);
	fd_unwatch(SV->fd);
	SV->fd = -1;
	waitpid(SV->pid, NULL, 0);
	SV->pid = 0;
	SV->track = -1;
	if (SV->quit_after)
		win_close(sv_win);
	else
		win_redraw(sv_win);
}

/* a line from floppysaver -m */
static void sv_line(const char *l)
{
	char *p = (char *)l + 2, n[8];
	int v;

	switch (l[0]) {
	case 't':
		SV->track = pnum(&p);
		v = pnum(&p);
		put_num(n, SV->track + 1, 0);
		SET(SV->msg, "Formatting: track ", n, " of 80", v ? " (bad sectors found)" : "");
		sv_status_area();
		break;
	case 'm':
		SV->track = -1;
		sv_status("Making the Mac disk...");
		break;
	case 'h':
		strncpy(SV->how, p, sizeof(SV->how) - 1);
		break;
	case 'd':
		v = pnum(&p);
		put_num(n, v, 0);
		SET(SV->msg, "\"", SV->name, "\" is ready: ", SV->sides == 1 ? "400K" : "800K", ", ");
		if (v)
			ADD(SV->msg, n, v == 1 ? " bad sector set aside." : " bad sectors set aside.");
		else
			ADD(SV->msg, "no bad sectors.");
		break;
	case 'e':
		SET(SV->msg, p);
		break;
	}
}

static void sv_read(void)
{
	char b[64];
	int n = read(SV->fd, b, sizeof(b)), i;

	if (n <= 0) {			/* it's finished */
		sv_done();
		return;
	}
	for (i = 0; i < n; i++) {
		if (b[i] != '\n') {
			if (SV->rn < (int)sizeof(SV->rbuf) - 1)
				SV->rbuf[SV->rn++] = b[i];
			continue;
		}
		SV->rbuf[SV->rn] = 0;
		SV->rn = 0;
		sv_line(SV->rbuf);
	}
}

static int sv_disk_in(void)
{
	char dev[] = "/dev/fd0";
	int fd, st = 0;

	dev[7] = '0' + SV->drive;
	fd = open(dev, O_RDONLY | O_NONBLOCK);
	if (fd >= 0) {
		ioctl(fd, MACFD_STATUS, &st);
		close(fd);
	}
	return st & 1;
}

static void sv_erase_ok(int yes)
{
	int p[2];
	char d[2] = { '0', 0 };

	if (!SV)
		return;
	if (!yes) {
		sv_status("");
		return;
	}
	if (pipe(p) < 0)
		return;
	d[0] = '0' + SV->drive;
	SV->how[0] = 0;
	SV->rn = 0;
	SV->pid = vfork();
	if (SV->pid == 0) {
		dup2(p[1], 1);
		dup2(p[1], 2);
		close(p[0]);
		close(p[1]);
		execl("/bin/floppysaver", "floppysaver", "-m", SV->sides == 1 ? "-4" : "-8", "-n",
		      SV->name, d, (char *)0);
		_exit(127);
	}
	close(p[1]);
	if (SV->pid < 0) {
		close(p[0]);
		SV->pid = 0;
		return;
	}
	SV->fd = p[0];
	fcntl(SV->fd, F_SETFD, FD_CLOEXEC);
	fd_watch(SV->fd, sv_read);
	SV->track = 0;
	sv_status("Formatting...");
}

static void sv_format(void)
{
	int n = strlen(SV->name);

	if (SV->pid > 0)
		return;
	if (!n || n > 27 || strchr(SV->name, ':')) {
		sv_status("Give the disk a name (at most 27 characters).");
		return;
	}
	if (!sv_disk_in()) {
		sv_status(SV->drive ? "Insert a disk in the external drive." :
			  "Insert a disk in the internal drive.");
		return;
	}
	alert(SV->drive ? "Erase the disk in the external drive, and everything on it?" :
	      "Erase the disk in the internal drive, and everything on it?", "Cancel", "Erase",
	      sv_erase_ok);
}

static void sv_quit(struct win *w)
{
	if (SV->pid > 0) {		/* (when the disk's done) */
		SV->quit_after = 1;
		sv_status("Floppy Saver quits when the disk is done.");
		return;
	}
	win_close(w);
}

static void sv_click(struct win *w, int x, int y, int dbl)
{
	int k;

	if (SV->pid > 0) {
		if (y >= SV_BTN_Y && y < SV_BTN_Y + 20 && x >= SV_QUIT_X && x < SV_QUIT_X + 84)
			SV->held = SV_QUIT_X;
		win_redraw(w);
		return;
	}
	if (x >= SV_X && x < SV_W - 16 && y >= SV_NAME_Y && y < SV_NAME_Y + 20) {	/* (the name) */
		tbox_down(&SV->nf, w->x + SV_X + 4, w->x + x, w->y + y);
		SV->ndrag = 1;
		win_redraw(w);
		return;
	}
	for (k = 0; k < 2; k++) {
		int rx = SV_X + 110 * k;

		if (x < rx || x >= rx + 90)
			continue;
		if (y >= SV_DRIVE_Y && y < SV_DRIVE_Y + 14 && SV->have[k])
			SV->drive = k;
		if (y >= SV_SIZE_Y && y < SV_SIZE_Y + 14)
			SV->sides = 2 - k;
	}
	if (y >= SV_BTN_Y && y < SV_BTN_Y + 20) {
		if (x >= SV_FMT_X && x < SV_FMT_X + 84)
			SV->held = SV_FMT_X;
		else if (x >= SV_QUIT_X && x < SV_QUIT_X + 84)
			SV->held = SV_QUIT_X;
	}
	win_redraw(w);
}

/* (a selection dragged in the name) */
static void sv_tick(struct win *w)
{
	if (!SV->ndrag)
		return;
	if (!button)
		SV->ndrag = 0;
	else if (nf_drag(&SV->nf, tbox_index(&SV->nf, mx - w->x - SV_X - 4)))
		win_redraw(w);
}

static void sv_up(struct win *w, int x, int y)
{
	int b = SV->held;

	SV->ndrag = 0;
	if (!b)
		return;
	SV->held = 0;
	win_redraw(w);
	x -= w->x;
	y -= w->y;
	if (y >= SV_BTN_Y && y < SV_BTN_Y + 20 && x >= b && x < b + 84) {
		if (b == SV_FMT_X)
			sv_format();
		else
			sv_quit(w);
	}
}

static void sv_key(struct win *w, const char *s, int n)
{
	if (s[0] == '\r' || s[0] == '\n')
		sv_format();
	else if (s[0] == 'Q' - '@' || s[0] == 'W' - '@')
		sv_quit(w);
	else if (SV->pid > 0)
		return;
	else
		tbox_keys(&SV->nf, s, n, ":");	/* (a Mac disk's name: no colon) */
	win_redraw(w);
}

static void sv_close(struct win *w)
{
	if (SV->pid > 0) {		/* (closed from the menu: let it finish) */
		fd_unwatch(SV->fd);
		close(SV->fd);
	}
	free(SV);
	SV = NULL;
	sv_win = NULL;
	release_drives();
}

static const struct win_ops sv_ops = { sv_draw, sv_key, sv_close, sv_click, sv_tick, NULL, sv_up,
	.app = "FloppySaver" };

static void floppysaver(void)
{
	struct win *w;
	int i;

	if (sv_win) {
		win_present(sv_win);
		return;
	}
	hold_drives();
	SV = calloc(1, sizeof(*SV));
	w = new_win(SV_W, SV_H, "FloppySaver", &sv_ops);
	if (!SV || !w) {
		free(SV);
		free(w);
		SV = NULL;
		release_drives();
		return;
	}
	for (i = 0; i < 2; i++)
		SV->have[i] = !access(i ? "/dev/fd1" : "/dev/fd0", F_OK);
	SV->drive = SV->have[0] ? 0 : 1;
	SV->sides = 2;
	SV->track = -1;
	SV->fd = -1;
	strcpy(SV->name, "Untitled");
	nf_init(&SV->nf, SV->name, sizeof(SV->name));
	SV->nf.a = 0;			/* (all of it selected) */
	w->data = SV;
	sv_win = w;
	center_new(w);
	win_add(w);
}

#endif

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
#ifdef EDITOR
#define NE_MAXR	27		/* rows and columns at most (the screen's) */
#define NE_MAXC	86
#ifdef APPMENUS
#define NE_STRIP	0	/* (its File and Edit the menu bar's: no strip) */
#else
#define NE_STRIP	1
#endif
#define NE_MB	18		/* the menu strip, its line at the bottom */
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
	/* the strip: File and Edit */
	if (NE_STRIP && r.y0 < y + NE_MB) {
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

/* part of the window drawn again: straight, if nothing's in front of it */
static void ne_paint(struct rect r)
{
	r = r_and(r, w_content(EW));
	if (r_empty(r) || quiet() || EW->tile || EW->shaded)
		return;
	if (w_clear(EW)) {
		struct rect old = clip;

		ptr_hide_r(r);
		clip = r;
		ne_draw(EW, r);
		clip = old;
	} else
		repaint(r);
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
			int m = k > 0 ? k : -k, y0 = EW->y + NE_TY, bytes = E->tw / 8, y;

			ptr_hide_r(w_content(EW));
			if (k > 0) {
				for (y = y0 + (E->rows - m) * FH - 1; y >= y0; y--)
					memcpy(fb + (y + m * FH) * STRIDE + (EW->x >> 3),
					       fb + y * STRIDE + (EW->x >> 3), bytes);
				memmove(&E->shown[m], &E->shown[0], (E->rows - m) * sizeof(E->shown[0]));
				for (r = 0; r < m; r++)
					E->shown[r].valid = 0;
			} else {
				for (y = y0; y < y0 + (E->rows - m) * FH; y++)
					memcpy(fb + y * STRIDE + (EW->x >> 3),
					       fb + (y + m * FH) * STRIDE + (EW->x >> 3), bytes);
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
	if (!EW->tile)
		repaint(w_title(EW));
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
	for (d = 0; d < 2; d++)
		if (dicons[2 + d].state == VS_HFS) {
			strcpy(f->v[f->nv].name, dicons[2 + d].name);
			f->v[f->nv].drive = d;
			f->v[f->nv].locked = dicons[2 + d].locked;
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

	return ioctl(0, TIOCLINUX, &c) == 0 ? (u8)c : 0;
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
	/* the caret blinks (in front) */
	if (w == front() && E->cur == E->anchor && now_ms() - E->caret_at >= 530 && !w->tile &&
	    !w->shaded && !quiet()) {
		layout();
		if (!E->caret_on) {
			E->caret_row = row_of(E->cur);
			E->caret_col = E->caret_row >= 0 ? col_of(E->starts[E->caret_row], E->cur) : -1;
		}
		E->caret_on = !E->caret_on && E->caret_row >= 0;
		E->caret_at = now_ms();
		if (E->caret_row >= 0)
			caret_xor(E->caret_row, E->caret_col);	/* (on or off) */
	} else if (w != front() && E->caret_on) {
		E->caret_on = 0;
		if (E->caret_row >= 0)
			caret_xor(E->caret_row, E->caret_col);
	}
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

static const char *const ne_bar[] = { "File", "Edit", NULL };
static const struct win_ops ne_ops = { ne_draw, ne_key, ne_close, ne_click, ne_tick, ne_resized,
				       ne_up, NULL, &ne_menus, .app = "NugEdit", .mnames = ne_bar };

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
	w->flags = WF_GROW | WF_KEYS;	/* (keys in bursts: typed, then drawn once) */
	w->icon = I_COUNT + WMI_NUGEDIT;
	w->minw = 20 * FW + NE_SBW;
	w->minh = NE_TY + 3 * FH + 3;
	ne_geometry(w);
	center_new(w);
	win_add(w);
	ne_use(w);
	if (path)
		open_doc(drive, path);
}

static void nugedit(void)
{
	nugedit_open(-1, NULL);
}

/* Quit Desktop, Restart, Shut Down: each NugEdit with changes asked first
 * (Cancel in one: none of it); then k */
static void (*closing_then)(void);

static void close_next(struct win *w, int ok_);

static void close_editors(void (*k)(void))
{
	int i;

	closing_then = k;
	for (i = nwins - 1; i >= 0; i--)
		if (wins[i]->ops == &ne_ops && ((struct ed *)wins[i]->data)->curop !=
		    ((struct ed *)wins[i]->data)->saved_at) {
			win_present(wins[i]);
			ne_use(wins[i]);
			may_close(close_next);
			return;
		}
	if (k)
		k();
}

static void close_next(struct win *w, int ok_)
{
	if (!ok_)
		return;			/* (canceled: the desktop stays) */
	E->saved_at = E->curop;
	close_editors(closing_then);
}

/* the desktop's Edit menu: the NugEdit in front's */
static int front_editor(int *sel)
{
	struct win *f = front();

	if (!f || f->ops != &ne_ops)
		return 0;
	ne_use(f);
	*sel = E->cur != E->anchor;
	return 1;
}

static void editor_edit(int copy)
{
	int sel;

	if (front_editor(&sel))
		do_cmd(1, copy ? E_COPY : E_PASTE);
}
static int has_settings(void) { return 1; }
static void settings_open(void) { settings(); }
#else
#ifdef APPDISK
static int pf_has(const char *name);
static void pf_app_open(const char *name);
static int has_settings(void) { return pf_has("Settings"); }
static void settings_open(void) { pf_app_open("Settings"); }
#else
static int has_settings(void) { return 0; }
static void settings_open(void) { }
#endif
static int front_editor(int *sel) { return 0; }
static void editor_edit(int copy) { }
static void close_editors(void (*k)(void)) { k(); }
#endif



#if defined(EDITOR) || defined(PROFILE) || defined(APPDISK)
/* ---- the desktop's pattern, kept on a disk (NugPrefs:Desktop) ---- */

/* the desktop's pattern, now: all of the desktop drawn again */
static void set_desk_pattern(const u8 *p)
{
	memcpy(desk_pat, p, 8);
#ifdef WALLPICS
	free(desk_pic);		/* (a pattern chosen: the picture gone) */
	desk_pic = NULL;
#endif
	desk_only = 1;		/* (the windows haven't changed: around them) */
	repaint(R(0, MBH, SW, SH));
	desk_only = 0;
	glass_redraw();
}

#ifdef WALLPICS
/* the desktop's picture, now: pic (malloc'd, the screen's size and its
 * name's 32 bytes: the desktop's from now on), called name */
static void set_desk_picture(u8 *pic, const char *name)
{
	if (desk_pic != pic)
		free(desk_pic);
	desk_pic = pic;
	if (name != PIC_NAME(pic)) {
		strncpy(PIC_NAME(pic), name, 31);
		PIC_NAME(pic)[31] = 0;
	}
	desk_only = 1;
	repaint(R(0, MBH, SW, SH));
	desk_only = 0;
	glass_redraw();
}

/*
 * A MacPaint document's picture (the Unix file f): its top left, the
 * screen's size, into pic. Its format: a 512-byte header, then 720 rows of
 * 72 bytes, each row PackBits'd (n < 128: n + 1 bytes as they are; else the
 * next byte 257 - n times). 0: not one.
 */
static int pntg_bits(const u8 *b, long n, u8 *pic)
{
	const u8 *q = b + 512, *e = b + n;
	u8 row[72 + 128];
	int y;

	for (y = 0; y < SH; y++) {
		int k = 0;

		while (k < 72 && q < e) {
			int c = *q++;

			if (c < 128) {
				if (q + c + 1 > e)
					break;
				memcpy(row + k, q, c + 1);
				k += c + 1, q += c + 1;
			} else if (c > 128) {
				if (q >= e)
					break;
				memset(row + k, *q++, 257 - c);
				k += 257 - c;
			}
		}
		if (k < 72)
			break;
		memcpy(pic + y * STRIDE, row, STRIDE);
	}
	return y == SH;
}

static int pntg_read(const char *f, u8 *pic)
{
	int fd = open(f, O_RDONLY), ok_ = 0;
	long n;
	u8 *b;

	if (fd < 0)
		return 0;
	n = lseek(fd, 0, SEEK_END);
	b = n > 512 && n < 65536 ? malloc(n) : NULL;
	if (b && lseek(fd, 0, SEEK_SET) == 0 && read(fd, b, n) == n)
		ok_ = pntg_bits(b, n, pic);
	free(b);
	close(fd);
	return ok_;
}

/* (the desktop's picture, by name, from disk d's Wallpapers folder: on it
 * when it's read -- the pattern, if it can't be. pic_pend: its room, its
 * name after it) */
static u8 *pic_pend;

static void desk_pic_read(const char *a, int d)
{
	u8 *pic = pic_pend;

	pic_pend = NULL;
	if (pic && ok(a) && pntg_read(wpt(T_WPDESK), pic) == 1) {
		set_desk_picture(pic, PIC_NAME(pic));
		tl("pic-drawn", 0);
	} else {
		free(pic);
		if (!desk_pic) {
			desk_only = 1;	/* (the pattern, kept in its place) */
			repaint(R(0, MBH, SW, SH));
			desk_only = 0;
		}
	}
	unlink(wpt(T_WPDESK));
}

/*
 * At the start, where the picture is on the disk (hfsd's "p": its runs of
 * 512-byte blocks), then read there straight, into memory -- through hfsd
 * ("c", into a file of ours, then that read), 1.2 s in MAME, and 0.24
 * more to unpack it; this, 0.3 to find it, 0.4 to read its bits as they
 * are (RAW_AT). pic_loc: where it is, for "c" if this can't be.
 */
#ifndef NO_HFS
#define PIC_RUNS	12
static unsigned long *pic_run;	/* [PIC_RUNS][2]: block, count */
static int pic_nrun;
static char *pic_loc;

/* len bytes of the picture's file from off, through its runs, into dst */
static int pic_dev_read(int fd, long off, long len, u8 *dst)
{
	long base = 0;
	int i;

	for (i = 0; i < pic_nrun && len > 0; i++) {
		long rl = (long)pic_run[2 * i + 1] * 512, k;

		if (off < base + rl) {
			k = min(len, base + rl - off);
			if (pread(fd, dst, k, (off_t)pic_run[2 * i] * 512 + off - base) != k)
				return 0;
			dst += k, off += k, len -= k;
		}
		base += rl;
	}
	return len <= 0;
}

static void desk_pic_where(const char *a, int d)
{
	char dev[16], sz[12], m[4];
	long n = 0;
	int fd = -1, done = 0;
	u8 *b = NULL;

	if (a[0] == 'e') {		/* (a run) */
		char *q;

		if (pic_nrun < PIC_RUNS && pic_run) {
			pic_run[2 * pic_nrun] = strtoul(a + 2, &q, 10);
			pic_run[2 * pic_nrun + 1] = *q ? strtoul(q + 1, NULL, 10) : 0;
		}
		pic_nrun++;
		return;
	}
	if (ok(a) && pic_run && pic_nrun <= PIC_RUNS && pic_pend) {
		n = atol(field(a, 3, sz, sizeof(sz)));
		fd = open(field(a, 2, dev, sizeof(dev)), O_RDONLY);
	}
	if (fd >= 0 && n > 512 && RAW_AT(n) >= 512 &&	/* (its bits as they are) */
	    pic_dev_read(fd, RAW_AT(n) + PIC_BYTES, 4, (u8 *)m) && !memcmp(m, wpt(T_RAW), 4))
		done = pic_dev_read(fd, RAW_AT(n), PIC_BYTES, pic_pend);
	if (fd >= 0 && !done && n > 512 && n < 65536 && (b = malloc(n)))	/* (unpacked) */
		done = pic_dev_read(fd, 0, n, b) && pntg_bits(b, n, pic_pend);
	if (fd >= 0)
		close(fd);
	free(b);
	free(pic_run);
	pic_run = NULL;
	if (done) {
		u8 *pic = pic_pend;

		pic_pend = NULL;
		set_desk_picture(pic, PIC_NAME(pic));
		tl("pic-drawn", 0);
	} else if (pic_pend && pic_loc)	/* (as it was: a copy, then read) */
		hfs_ask_next(desk_pic_read, d, "c", pic_loc, wpt(T_WPDESK));
	else
		desk_pic_read(a, d);	/* (the pattern, if it's none) */
	free(pic_loc);
	pic_loc = NULL;
}
#endif

#ifdef NO_HFS
/* POSIX wallpaper lookup: user override in ~/.config/nugdesk/wallpapers first,
 * then built-in /wallpapers on HD00 romfs. */
static int wp_find_path(const char *name, char *out, int outsz)
{
	if (!name || !*name)
		return 0;
	if (dicons[HOME_VOL].state == VS_UNIX) {
		out[0] = 0;
		cat(out, outsz, "/root/.config/nugdesk/wallpapers/", name, (char *)0);
		if (access(out, R_OK) == 0)
			return 1;
	}
	out[0] = 0;
	cat(out, outsz, "/wallpapers/", name, (char *)0);
	return access(out, R_OK) == 0;
}

static int wp_load_bits(const char *path, u8 *dst)
{
	struct stat st;
	int fd, done = 0;
	char m[4];
	u8 *b = NULL;

	fd = open(path, O_RDONLY);
	if (fd < 0)
		return 0;
	if (fstat(fd, &st) == 0 && st.st_size > 512) {
		long n = st.st_size;

		if (RAW_AT(n) >= 512 &&
		    pread(fd, m, 4, RAW_AT(n) + PIC_BYTES) == 4 &&
		    !memcmp(m, wpt(T_RAW), 4) &&
		    pread(fd, dst, PIC_BYTES, RAW_AT(n)) == PIC_BYTES)
			done = 1;
		if (!done && n < 65536 && (b = malloc(n))) {
			if (pread(fd, b, n, 0) == n)
				done = pntg_bits(b, n, dst);
			free(b);
		}
	}
	close(fd);
	return done;
}

static void desk_pic_load(const char *name, int d)
{
	char path[160];
	u8 *pic;

	(void)d;
	if (!wp_find_path(name, path, sizeof(path)))
		return;
	if (!(pic = malloc(PIC_BYTES + 32)))
		return;
	if (wp_load_bits(path, pic))
		set_desk_picture(pic, name);
	else
		free(pic);
}
#else
static void desk_pic_load(const char *name, int d)
{
	if (pic_pend || !(pic_pend = malloc(PIC_BYTES + 32)) || !(pic_loc = malloc(100))) {
		free(pic_pend);
		pic_pend = NULL;
		return;
	}
	strncpy(PIC_NAME(pic_pend), name, 31);
	PIC_NAME(pic_pend)[31] = 0;
	pic_loc[0] = '@', pic_loc[1] = '0' + d, pic_loc[2] = 0;
	cat(pic_loc, 100, dicons[2 + d].name, wpt(T_WALLS), name, (char *)0);
	pic_run = malloc(PIC_RUNS * 2 * sizeof(*pic_run));
	pic_nrun = 0;
	hfs_ask_next(desk_pic_where, d, "p", pic_loc, NULL);	/* (first: it's waited for) */
}
#endif
#endif


static void hex8(const u8 *p, char *h)
{
	static const char x[] = "0123456789ABCDEF";
	int i;

	for (i = 0; i < 8; i++) {
		h[2 * i] = x[p[i] >> 4];
		h[2 * i + 1] = x[p[i] & 15];
	}
	h[16] = 0;
}


#ifdef FINDER
#define PREFS_MAX	2400
static int atoi_(const char *s);
static int item_icon(const struct item *it);
/* the rest of NugPrefs:Desktop: Nugget's and the RAM disk's names */
#ifdef SND_PANEL
/*
 * Time zones: the Plus's clock chip keeps local time (as Mac OS's does), so
 * the system's clock is local time too; a zone's for the time server's
 * answer (UTC: sntp.c), and its summer time, by its rule. A zone changed:
 * the clock moved with it, the moment the same.
 */
enum { DST_NONE, DST_US, DST_EU, DST_AU, DST_NZ };
static const struct tzone {
	const char *name;
	short off;			/* (minutes east of UTC, standard time) */
	char dst;
} tzones[] = {
	{ "Hawaii (UTC-10)", -600, DST_NONE },
	{ "Alaska (UTC-9)", -540, DST_US },
	{ "US Pacific (UTC-8)", -480, DST_US },
	{ "US Mountain (UTC-7)", -420, DST_US },
	{ "Arizona (UTC-7)", -420, DST_NONE },
	{ "US Central (UTC-6)", -360, DST_US },
	{ "US Eastern (UTC-5)", -300, DST_US },
	{ "Atlantic (UTC-4)", -240, DST_US },
	{ "Newfoundland (UTC-3:30)", -210, DST_US },
	{ "Brazil (UTC-3)", -180, DST_NONE },
	{ "UTC", 0, DST_NONE },
	{ "UK, Ireland (UTC)", 0, DST_EU },
	{ "Central Europe (UTC+1)", 60, DST_EU },
	{ "Eastern Europe (UTC+2)", 120, DST_EU },
	{ "Moscow (UTC+3)", 180, DST_NONE },
	{ "India (UTC+5:30)", 330, DST_NONE },
	{ "China (UTC+8)", 480, DST_NONE },
	{ "Japan (UTC+9)", 540, DST_NONE },
	{ "Brisbane (UTC+10)", 600, DST_NONE },
	{ "Sydney (UTC+10)", 600, DST_AU },
	{ "New Zealand (UTC+12)", 720, DST_NZ },
};
#define NTZ	((int)(sizeof(tzones) / sizeof(tzones[0])))
#define TZ_UTC	10
static int tz_zone = TZ_UTC;		/* (tzones') */
static int tz_auto;			/* the clock set from a time server, online */
#endif

static void prefs_more(const char *b)
{
	int i;
	const char *p;

	if ((p = strstr(b, "dock_autohide=")))
		dock_autohide = p[14] == '1';
	if ((p = strstr(b, "dock_peek=")))
		dock_peek = p[10] == '1';
	if ((p = strstr(b, "dock_mod="))) {
		int v = atoi_(p + 9);

		if (v >= DOCK_MOD_NONE && v <= DOCK_MOD_SHIFT)
			dock_modifier = v;
	}
	if ((p = strstr(b, "dbl_action="))) {
		int v = atoi_(p + 11);

		if (v >= DBL_MAX && v <= DBL_SHADE)
			dbl_action = v;
	}
	if (strstr(b, "dock_pins=1")) {
		ndock_pins = 0;
		dock_pins_init = 1;
	}

	{
		const char *p = strstr(b, "nugterm=");

		if (p && p[8] && p[9] && p[10]) {
			nt_bell = p[8] == '1';
			nt_under = p[9] == '1';
			nt_jump = p[10] == '1';
			if (p[11] == '0' || p[11] == '1')	/* (later: the colors, bold) */
				nt_dark = p[11] == '1';
			if (p[11] && (p[12] == '0' || p[12] == '1'))
				nt_bold = p[12] == '1';
			if (p[11] && p[12] && (p[13] == '0' || p[13] == '1'))
				nt_glass = p[13] == '1';
		}
	}
	{
		const char *p = strstr(b, "saver_time=");
		int v, k;

		if (p) {
			v = atoi_(p + 11);
			if (v >= 0 && v <= 86400 && !(v % 60))
				saver_secs = v;
		}
		if ((p = strstr(b, "saver_kind="))) {
			v = atoi_(p + 11);
			if (v >= 0 && v < NSAVER)
				saver_kind = v;
		}
		if ((p = strstr(b, "mouse_speed="))) {
			v = atoi_(p + 12);
			if (v >= 0 && v < NMOUSE)
				mouse_speed = v;
		}
		if ((p = strstr(b, "autoboot=")))
			autoboot = p[9] == '1';
		for (k = 0; k < NSAVER; k++) {
			char key[24], *kp = put_str(key, "savercfg");
			int j, n = saver_nparams(k);

			kp = put_num(kp, k, 0);
			*kp++ = '=';
			*kp = 0;
			if (!(p = strstr(b, key)))
				continue;
			p += kp - key;
			for (j = 0; j < n; j++) {
				saver_cfg[k][j] = saver_clamp(k, j, atoi_(p));
				while (*p && *p != ',' && *p != '\n')
					p++;
				if (*p == ',')
					p++;
				else
					break;
			}
		}
	}
#ifdef SND_PANEL
	{
		const char *p = strstr(b, "sound=");	/* the volume, the alert sound */

		if (p && p[6] >= '0' && p[6] <= '7' && p[7] >= '0' && p[7] < '0' + NALERT) {
			snd_alert = p[7] - '0';
			snd_set_vol(p[6] - '0');
		}
	}
	{
		const char *p = strstr(b, "timezone=");	/* the zone (its name); set online */
		int z, n;

		for (z = 0; p && z < NTZ; z++) {
			n = strlen(tzones[z].name);
			if (!strncmp(p + 9, tzones[z].name, n) && (p[9 + n] == '\n' || !p[9 + n]))
				tz_zone = z;
		}
		if ((p = strstr(b, "timeauto=")))
			tz_auto = p[9] == '1';
	}
#endif

	for (i = 0; i < 2; i++) {
		char k[8] = "name0=", *p;
		int n = 0;

		k[4] = '0' + i;
		if (!(p = strstr(b, k)))
			continue;
		p += 6;
		while (p[n] && p[n] != '\n' && n < 31)
			n++;
		if (!n)
			continue;
		memcpy(dicons[i].name, p, n);
		dicons[i].name[n] = 0;
		repaint(dicon_rect(i));
	}
	/* "p N X Y": where disk or Trash N is; "s VOL X Y KIND NAME PATH": a
	 * shortcut (tabs between); "d\tNAME": a dock pin */
	for (; *b; b += strcspn(b, "\n"), b += *b == '\n') {
		char f[7][100];
		int k, j = 0, v, x, y;

		if (b[0] == 'd' && b[1] == '\t') {
			char nm[24];

			for (j = 2, k = 0; b[j] && b[j] != '\n' && k < 23; j++)
				nm[k++] = b[j];
			nm[k] = 0;
			if (k && ndock_pins < DOCK_MAXPINS)
				strcpy(dock_pins[ndock_pins++], nm);
			continue;
		}
		if ((b[0] != 'p' && b[0] != 's') || b[1] != '\t')
			continue;
		for (k = 0; k < 7; k++) {
			int m = 0;

			while (b[j] && b[j] != '\t' && b[j] != '\n') {
				if (m < 99)
					f[k][m++] = b[j];
				j++;
			}
			f[k][m] = 0;
			if (b[j] == '\t')
				j++;
			else
				break;
		}
		if (k < (b[0] == 'p' ? 3 : 6))
			continue;
		v = atoi_(f[1]);
		x = atoi_(f[2]);
		y = atoi_(f[3]);
		if (b[0] == 'p' && v >= 0 && v < SHORT0) {
			repaint(dicon_rect(v));
			dicons[v].x = x;
			dicons[v].y = y;
			repaint(dicon_rect(v));
		} else if (b[0] == 's') {
			struct item ti;

			for (i = SHORT0; i < NDICONS && dicons[i].state == VS_SHORT; i++)
				;
			if (i == NDICONS)
				continue;
			memset(&dicons[i], 0, sizeof(dicons[i]));
			strncpy(dicons[i].name, f[5], 31);
			strncpy(dicons[i].tpath, f[6], sizeof(dicons[i].tpath) - 1);
			dicons[i].tvol = v;
			dicons[i].tkind = atoi_(f[4]);
			dicons[i].x = x;
			dicons[i].y = y;
			memset(&ti, 0, sizeof(ti));
			strcpy(ti.name, dicons[i].name);
			ti.kind = dicons[i].tkind;
			dicons[i].icon = item_icon(&ti);
			dicons[i].state = VS_SHORT;
			repaint(dicon_rect(i));
		}
	}
}

static int atoi_(const char *s)
{
	int n = 0, neg = *s == '-';

	for (s += neg; *s >= '0' && *s <= '9'; s++)
		n = n * 10 + *s - '0';
	return neg ? -n : n;
}

/* all that's kept, as NugPrefs:Desktop's lines: into b, its length */
static int prefs_text(char *b)
{
	char h[17], *q = b;
	int i;

	hex8(desk_pat, h);
	q = put_str(put_str(q, "pattern="), h);
	*q++ = '\n';
#ifdef WALLPICS
	/* (the picture over it: its name -- none, a pattern chosen: no line
	 * at all is the first picture's, T_DEFAULT) */
	q = put_str(put_str(put_str(q, wpt(T_PICEQ)), desk_pic_name), "\n");
#endif
	q = put_str(q, "nugterm=");	/* NugTerm's: beep, underline, to the bottom */
	*q++ = '0' + nt_bell;
	*q++ = '0' + nt_under;
	*q++ = '0' + nt_jump;
	*q++ = '0' + nt_dark;
	*q++ = '0' + nt_bold;
	*q++ = '0' + nt_glass;
	*q++ = '\n';
#ifdef SND_PANEL
	q = put_str(q, "sound=");	/* the volume, the alert sound */
	*q++ = '0' + snd_vol;
	*q++ = '0' + snd_alert;
	*q++ = '\n';
	q = put_str(put_str(q, "timezone="), tzones[tz_zone].name);	/* the time zone; */
	q = put_str(q, tz_auto ? "\ntimeauto=1\n" : "\ntimeauto=0\n");	/* set online */
#endif
	q = put_str(q, "saver_time=");
	q = put_num(q, (unsigned long)saver_secs, 0);
	*q++ = '\n';
	q = put_str(q, "saver_kind=");
	q = put_num(q, (unsigned long)saver_kind, 0);
	*q++ = '\n';
	q = put_str(q, "mouse_speed=");
	q = put_num(q, (unsigned long)mouse_speed, 0);
	*q++ = '\n';
	q = put_str(q, "autoboot=");
	*q++ = autoboot ? '1' : '0';
	*q++ = '\n';
	{
		int st, j;

		for (st = 0; st < NSAVER; st++) {
			q = put_str(q, "savercfg");
			q = put_num(q, st, 0);
			*q++ = '=';
			for (j = 0; j < saver_nparams(st); j++) {
				if (j)
					*q++ = ',';
				q = put_num(q, saver_cfg[st][j], 0);
			}
			*q++ = '\n';
		}
	}
	for (i = 0; i < 2; i++) {
		char k[8] = "name0=";

		k[4] = '0' + i;
		q = put_str(put_str(q, k), dicons[i].name);
		*q++ = '\n';
	}
	q = put_str(put_str(q, "dock_autohide="), dock_autohide ? "1\n" : "0\n");
	q = put_str(put_str(q, "dock_peek="), dock_peek ? "1\n" : "0\n");
	q = put_str(q, "dock_mod=");
	q = put_num(q, (unsigned long)dock_modifier, 0);
	*q++ = '\n';
	q = put_str(q, "dbl_action=");
	q = put_num(q, (unsigned long)dbl_action, 0);
	*q++ = '\n';
	q = put_str(q, "dock_pins=1\n");
	for (i = 0; i < ndock_pins; i++) {
		q = put_str(put_str(q, "d\t"), dock_pins[i]);
		*q++ = '\n';
	}
	for (i = 0; i < NDICONS; i++) {	/* where each is; the shortcuts */
		if (i >= SHORT0 && dicons[i].state != VS_SHORT)
			continue;
		q = put_str(q, i < SHORT0 ? "p\t" : "s\t");
		q = put_num(q, i < SHORT0 ? i : dicons[i].tvol, 0);
		*q++ = '\t';
		q = put_num(q, dix(i), 0);
		*q++ = '\t';
		q = put_num(q, diy(i), 0);
		if (i >= SHORT0) {
			*q++ = '\t';
			q = put_num(q, dicons[i].tkind, 0);
			q = put_str(put_str(put_str(put_str(q, "\t"), dicons[i].name), "\t"),
				    dicons[i].tpath);
		}
		*q++ = '\n';
	}
	return q - b;
}

static void prefs_saved(const char *a, int d) { }

/* what's kept: in ~/.config/nugdesk/desktop if Home is mounted, else ProFile */
static void prefs_save(void)
{
	char loc[80] = "@0", *b;
	int fd, n;

	if (dicons[HOME_VOL].state == VS_UNIX) {
		if (!(b = malloc(PREFS_MAX)))
			return;
		n = prefs_text(b);
		home_cfg_dir();
		fd = open("/root/.config/nugdesk/desktop", O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			write(fd, b, n);
			close(fd);
		}
		if (autoboot) {
			fd = open("/root/.config/nugdesk/autoboot",
				  O_WRONLY | O_CREAT | O_TRUNC, 0644);
			if (fd >= 0) {
				write(fd, "1\n", 2);
				close(fd);
			}
		} else
			unlink("/root/.config/nugdesk/autoboot");
		free(b);
		return;
	}
#ifdef APPDISK
	if (dicons[pf_vol].state != VS_HFS || dicons[pf_vol].locked || !(b = malloc(PREFS_MAX)))
		return;
	n = prefs_text(b);
	fd = open("/tmp/.prefsave", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || write(fd, b, n) != n) {
		if (fd >= 0)
			close(fd);
		free(b);
		return;
	}
	close(fd);
	free(b);
	pf_at(loc);
	cat(loc, sizeof(loc), dicons[pf_vol].name, ":NugPrefs", (char *)0);
	hfs_ask(NULL, 0, "k", loc, NULL);
	strcat(loc, ":Desktop");
	hfs_ask(NULL, 0, "x", loc, NULL);
	hfs_ask(prefs_saved, 0, "c", "/tmp/.prefsave", loc);
#else
	(void)loc;
#endif
}
#else
#define PREFS_MAX	64
#endif

static void prefs_apply(char *b, int d)
{
	char *p;
	int i;
	u8 pat[8];
#ifdef WALLPICS
	char nm[32];
	const char *want = wpt(T_DEFAULT);
#endif

#ifdef FINDER
	prefs_more(b);
#endif
#ifdef WALLPICS
	/* (the picture it says -- "" none; no line, the first picture) */
	if ((p = strstr(b, wpt(T_PICEQ)))) {
		p += 8;
		for (i = 0; i < 31 && p[i] && p[i] != '\n'; i++)
			nm[i] = p[i];
		nm[i] = 0;
		want = nm;
	}
#endif
	if ((p = strstr(b, "pattern="))) {
		p += 8;
		for (i = 0; i < 8; i++) {
			int hi = hexnum_c(p[2 * i]), lo = hexnum_c(p[2 * i + 1]);

			if (hi < 0 || lo < 0)
				break;
			pat[i] = hi << 4 | lo;
		}
#ifdef WALLPICS
		/* (a picture too: the pattern kept under it, not drawn -- the
		 * picture's drawn once, when it's read) */
		if (i == 8 && *want && d >= 0) {
			memcpy(desk_pat, pat, 8);
			i = 0;
		}
#endif
		if (i == 8)
			set_desk_pattern(pat);
	}
#ifdef WALLPICS
	if (d >= 0 && *want && strcmp(want, desk_pic_name))
		desk_pic_load(want, d);
#endif
}

static int prefs_load_home(int d)
{
	char *b;
	int fd, n = 0;

	if (dicons[HOME_VOL].state != VS_UNIX)
		return 0;
	fd = open("/root/.config/nugdesk/desktop", O_RDONLY);
	if (fd < 0)
		return 0;
	b = malloc(PREFS_MAX);
	if (!b) {
		close(fd);
		return 0;
	}
	n = read(fd, b, PREFS_MAX - 1);
	close(fd);
	b[n > 0 ? n : 0] = 0;
	prefs_apply(b, d);
	free(b);
	return 1;
}

/* a Mac disk put in: its NugPrefs:Desktop's pattern on the desktop */
static void prefs_read(const char *a, int d)
{
	char *b;
	int fd, n = 0;

	if (!ok(a) || !(b = malloc(PREFS_MAX))) {	/* (not kept: a moment's) */
#ifdef WALLPICS
		if (!ok(a) && !desk_pic)	/* (none kept: the first picture, if it's there) */
			desk_pic_load(wpt(T_DEFAULT), d);
#endif
		return;
	}
	fd = open("/tmp/.prefs", O_RDONLY);
	if (fd >= 0) {
		n = read(fd, b, PREFS_MAX - 1);
		close(fd);
	}
	unlink("/tmp/.prefs");
	b[n > 0 ? n : 0] = 0;
	prefs_apply(b, d);
	free(b);
}


static void prefs_look(int d)
{
	char loc[80] = "@0";

	if (prefs_load_home(d))
		return;
	loc[1] = '0' + d;
	cat(loc, sizeof(loc), dicons[2 + d].name, ":NugPrefs:Desktop", (char *)0);
	unlink("/tmp/.prefs");
	hfs_ask(prefs_read, d, "c", loc, "/tmp/.prefs");
}


#ifdef APPDISK
/*
 * The Lisa: an app's pattern (Wallpaper's, NP_DESKPAT), on the desktop and
 * kept on the ProFile as NugPrefs:Desktop, read again whenever the desktop
 * starts (mounted). The app's told how it went (NE_DONE: 1 saved).
 */
struct appc;
static void app_done(struct appc *c, int okay);
static struct appc *pat_app;

static void pat_saved(const char *a, int d)
{
	unlink("/tmp/.wallpaper");
	app_done(pat_app, ok(a));
	pat_app = NULL;
}

static void desk_save(struct appc *c, const u8 *pat)
{
	char loc[80] = "@0", h[17], line[32], *b = line;
	int fd, n;

	set_desk_pattern(pat);
	if (dicons[pf_vol].state != VS_HFS || dicons[pf_vol].locked || pat_app) {
		app_done(c, 0);
		return;
	}
#ifdef FINDER
	if (!(b = malloc(PREFS_MAX))) {	/* (the pattern's set: kept with the rest) */
		app_done(c, 0);
		return;
	}
	n = prefs_text(b);
	(void)h;
#else
	hex8(pat, h);
	n = put_str(put_str(line, "pattern="), h) - line;
	line[n++] = '\n';
#endif
	fd = open("/tmp/.wallpaper", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	n = fd >= 0 && write(fd, b, n) == n;
	if (fd >= 0)
		close(fd);
	if (b != line)
		free(b);
	if (!n) {
		app_done(c, 0);
		return;
	}
	pat_app = c;
	/* (in order: the folder, made if it isn't there; the old one out; the new in) */
	pf_at(loc);
	cat(loc, sizeof(loc), dicons[pf_vol].name, ":NugPrefs", (char *)0);
	hfs_ask(NULL, 0, "k", loc, NULL);
	strcat(loc, ":Desktop");
	hfs_ask(NULL, 0, "x", loc, NULL);
	hfs_ask(pat_saved, 0, "c", "/tmp/.wallpaper", loc);
}
#endif
#endif

/*
 * ---- the screensaver ----
 *
 * After saver_secs of no mouse or key (0: never), a full-screen pattern
 * takes the screen and flashes (inverting all the pixels about once a
 * second, with moving bars/shapes) to exercise a CRT's phosphor and keep
 * it from burning in. Any mouse move, button or key gives the desktop
 * back at once, without passing that event on. It doesn't start over an
 * app that owns the screen or the mouse, or while something is being
 * dragged.
 */
#define SAVER_FRAME_MS	60

static int saver_blocked(void)
{
	int blocked = cap_win || dragging || sizing || drag.active || fb != scr_fb ||
		      saver_direct_busy() || full_c || dock_edit || modal();
	return blocked;
}

static int saver_wave(int t, int span)
{
	int p;

	if (span <= 0)
		return 0;
	p = t % (span * 2);
	if (p < 0)
		p += span * 2;
	return p <= span ? p : span * 2 - p;
}

static void saver_disc(int cx, int cy, int r, int color)
{
	int dy, rr = r * r;

	for (dy = -r; dy <= r; dy++) {
		int dx = (int)isqrt((unsigned int)(rr - dy * dy));

		fill(cx - dx, cy + dy, cx + dx + 1, cy + dy + 1, color);
	}
}

static void saver_pixel(int x, int y, int color)
{
	u8 *p, m;

	if (x < 0 || x >= SW || y < 0 || y >= SH)
		return;
	p = fb + y * stride + (x >> 3);
	m = 0x80 >> (x & 7);
	if (color == BLACK)
		*p |= m;
	else
		*p &= ~m;
}

static void saver_line(int x0, int y0, int x1, int y1, int color)
{
	int dx = x1 > x0 ? x1 - x0 : x0 - x1;
	int dy = y1 > y0 ? y1 - y0 : y0 - y1;
	int sx = x0 < x1 ? 1 : -1;
	int sy = y0 < y1 ? 1 : -1;
	int err = dx - dy;

	for (;;) {
		int e2;

		saver_pixel(x0, y0, color);
		if (x0 == x1 && y0 == y1)
			break;
		e2 = err * 2;
		if (e2 > -dy) {
			err -= dy;
			x0 += sx;
		}
		if (e2 < dx) {
			err += dx;
			y0 += sy;
		}
	}
}

static void saver_warp_pt(int cx, int cy, int bx, int by, int t, int *x, int *y)
{
	*x = cx + ((bx - cx) * t >> 9);
	*y = cy + ((by - cy) * t >> 9);
}

static void saver_draw(void)
{
	struct rect old = clip;
	u8 *ofb = fb;
	int ostr = stride, osw = surf_w;
	int *c = saver_cur_cfg;
	int f = (int)(saver_frame & 0x7ffff);
	int flash = (saver_frame / 16) & 1;
	int i;

	clip = R(0, 0, SW, SH);
	if (saver_buf && ofb == scr_fb) {
		fb = saver_buf;
		stride = STRIDE;
		surf_w = SW;
	}
	switch (saver_cur_kind) {
	case 0: {			/* sliding bars, alternating colors */
		int n = c[0], speed = c[1];
		int bar = SW / n;
		int off, inv, x;

		if (bar < 4)
			bar = 4;
		off = (f * speed) % (bar * 2);
		inv = (f / (20 - speed)) & 1;
		fill(0, 0, SW, SH, inv ? BLACK : WHITE);
		for (x = -off; x < SW; x += bar * 2) {
			int x0 = max(0, x), x1 = min(SW, x + bar);

			if (x1 > x0)
				fill(x0, 0, x1, SH, inv ? WHITE : BLACK);
		}
		break;
	}
	case 1: {			/* a big ball bouncing around */
		int speed = c[0], r = c[1];
		int sx = speed, sy = max(1, speed * 3 / 4);
		int bx, by;

		if (r * 2 >= SH)
			r = SH / 2 - 1;
		if (r * 2 >= SW)
			r = SW / 2 - 1;
		bx = r + saver_wave(f * sx, SW - 2 * r);
		by = r + saver_wave(f * sy, SH - 2 * r);
		fill(0, 0, SW, SH, flash ? BLACK : WHITE);
		saver_disc(bx, by, r, flash ? WHITE : BLACK);
		break;
	}
	case 2: {			/* lightspeed: streaks flying out from the middle */
		int n = c[0], speed = c[1];
		int cx = SW / 2, cy = SH / 2;
		int fg = flash ? BLACK : WHITE;

		fill(0, 0, SW, SH, flash ? WHITE : BLACK);
		for (i = 0; i < n; i++) {
			int prog = f * speed * 4 + i * 97;
			int cyc = prog >> 9, t1 = prog & 511;
			int seed = i * 73 + cyc * 101;
			int edge = seed & 3;
			int along = (seed * 29 + i * 17) & 511;
			int bx, by, t2, x1, y1, x2, y2;

			if (edge < 2) {
				bx = along * SW >> 9;
				by = edge ? SH - 1 : 0;
			} else {
				by = along * SH >> 9;
				bx = edge == 2 ? 0 : SW - 1;
			}
			t2 = t1 + 24 + (t1 >> 3);
			if (t2 > 511)
				t2 = 511;
			saver_warp_pt(cx, cy, bx, by, t1, &x1, &y1);
			saver_warp_pt(cx, cy, bx, by, t2, &x2, &y2);
			saver_line(x1, y1, x2, y2, fg);
		}
		break;
	}
	default: {			/* checkerboard: variable 1..32, flip-flop */
		int speed = c[0], nflip = c[1];
		int flip_n = f / (20 - speed);
		int idx = (flip_n / nflip) % 10;
		int flip = (flip_n % nflip) & 1;
		int ex = idx <= 5 ? idx : 10 - idx;
		int bs = 1 << ex;

		if (bs == 1 || bs == 2 || bs == 4) {
			/* small checks are one 8x8 dither tile, repeated */
			u8 pat[8];
			int px, py;

			for (py = 0; py < 8; py++) {
				u8 rowb = 0;

				for (px = 0; px < 8; px++)
					if (((px / bs) + (py / bs)) & 1)
						rowb |= 0x80 >> px;
				pat[py] = rowb;
			}
			fill_pat = pat;
			fill_ox = fill_oy = 0;
			fill(0, 0, SW, SH, PAT);
			if (flip)
				fill(0, 0, SW, SH, INVERT);
		} else {
			/* 8, 16, 32: byte-aligned, one row built and copied */
			u8 rb[STRIDE];
			int bytes = SW >> 3, bb = bs >> 3, row, y;

			for (row = 0, y = 0; y < SH; y += bs, row++) {
				int xb, cnt = 0, cc = 0, yy, y1;
				u8 v = 0;

				for (xb = 0; xb < bytes; xb++) {
					if (!cnt) {
						v = ((row + cc + flip) & 1) ? 0xff : 0;
						cc++;
						cnt = bb;
					}
					rb[xb] = v;
					cnt--;
				}
				y1 = min(SH, y + bs);
				for (yy = y; yy < y1; yy++)
					memcpy(fb + yy * stride, rb, (size_t)bytes);
			}
		}
		break;
	}
	}
	if (saver_buf && ofb == scr_fb)
		memcpy(ofb, saver_buf, (size_t)STRIDE * SH);
	fb = ofb;
	stride = ostr;
	surf_w = osw;
	clip = old;
}

static void saver_begin(int kind, const int *cfg)
{
	int i;

	if (kind < 0 || kind >= NSAVER)
		kind = 0;
	if (open_menu >= 0)
		close_menu();
#ifdef SND_PANEL
	if (VOL_UP)
		vol_hide();
#endif
	saver_cur_kind = kind;
	for (i = 0; i < SAVER_MAX_PAR; i++)
		saver_cur_cfg[i] = i < saver_nparams(kind) ? saver_clamp(kind, i, cfg[i]) : 0;
	if (!saver_buf)
		saver_buf = malloc((size_t)STRIDE * SH);
	saver_on = 1;
	saver_grace_until = 0;
	saver_frame = 0;
	saver_last = now_ms();
	saver_next = saver_last + SAVER_FRAME_MS;
	ptr_hide();
	saver_draw();
}

static void saver_start(void)
{
	saver_begin(saver_kind, saver_cfg[saver_kind]);
}

/* Preview is the screensaver itself, shown at once with the settings being
 * edited: it stays until the mouse or a key wakes it, as when the idle
 * timer started it. */
static void saver_start_preview(int kind, const int *cfg)
{
	saver_begin(kind, cfg);
	saver_grace_until = now_ms() + 500;
}

static void saver_stop(void)
{
	if (!saver_on)
		return;
	saver_on = 0;
	saver_grace_until = 0;
	saver_last = now_ms();
	if (saver_buf) {
		free(saver_buf);
		saver_buf = NULL;
	}
	repaint(R(0, 0, SW, SH));
	ptr_show();
}

static void saver_touch(void)
{
	saver_last = now_ms();
}

static void saver_wake(void)
{
	if (saver_on)
		saver_stop();
	else
		saver_touch();
}

static void saver_tick(void)
{
	long long now = now_ms();

	if (saver_on) {
		if (now >= saver_next) {
			saver_frame++;
			saver_draw();
			saver_next = now + SAVER_FRAME_MS;
		}
		return;
	}
	if (saver_secs <= 0 || saver_blocked())
		return;
	if (now - saver_last >= (long long)saver_secs * 1000)
		saver_start();
}

/* ---- NugLaunch: the app launcher (Command-Space) ---- */

/*
 * A small box at the top of the screen (no title bar, not moved or sized):
 * type part of an app's name and press Return to start it (or bring it to
 * the front); Up and Down pick among the matches, Escape or a click outside
 * closes it. With nothing typed, the running apps are listed (the same list
 * the triangle menu has), and Return brings the chosen one forward.
 *
 * Apps come from the same index the Apps menu uses (app_list, or /apps'
 * .apps.idx on the Home image), cached while the box is open; typing only
 * filters and sorts that list, never touches a disk. Matches are case-
 * insensitive substrings ("wiki" finds "NugWiki"). Those with the most
 * launches come first, ties alphabetically, so the first few letters pick
 * the alphabetically first app until another one is used more. Counts are
 * kept in ~/.config/nugdesk/nuglaunch, separate from the desktop's prefs.
 */
#define NGL_W		360
#define NGL_ROWS	7
#define NGL_QMAX	44
#define NGL_MAX		64
#define NGL_MAXUSE	64
#define NGL_CFG		"/root/.config/nugdesk/nuglaunch"
#define NGL_TMP		"/root/.config/nugdesk/nuglaunch.tmp"
#define NGL_CFG_MAX	4096

enum { NGL_APP, NGL_SDK, NGL_PF };

struct ngl_ent {
	char name[32];
	u8 kind, arg;
	u16 uses;
};

struct ngl_use {
	char name[32];
	u16 count;
};

struct ngl_launch {
	char query[NGL_QMAX + 1];
	int qlen, sel, top;
	struct ngl_ent ent[NGL_MAX];
	int nent;
	int res[NGL_MAX];
	int nres;
	struct win *run[MAXWIN];
	char runlab[MAXWIN][32];
	struct ngl_use use[NGL_MAXUSE];
	int nuses;
	u8 *back;			/* composed picture of the box, or NULL */
	int bstride;
};

static int ngl_list_y(void)
{
	return 7 + font_h + 4 + 1 + 4;
}

static int ngl_height(void)
{
	return 2 + ngl_list_y() + NGL_ROWS * (font_h + 3) + 4;
}

static int ngl_use_get(struct ngl_launch *d, const char *name)
{
	int i;

	for (i = 0; i < d->nuses; i++)
		if (!strcasecmp(d->use[i].name, name))
			return d->use[i].count;
	return 0;
}

static void ngl_uses_load(struct ngl_launch *d)
{
	char *b, *p;
	int fd, n;

	d->nuses = 0;
	fd = open(NGL_CFG, O_RDONLY);
	if (fd < 0)
		return;
	if (!(b = malloc(NGL_CFG_MAX))) {
		close(fd);
		return;
	}
	n = read(fd, b, NGL_CFG_MAX - 1);
	close(fd);
	b[n > 0 ? n : 0] = 0;
	for (p = b; *p;) {
		unsigned long c = 0;
		char nm[32];
		int k = 0, i, any = 0;

		while (*p == '\n' || *p == '\r')
			p++;
		if (!*p)
			break;
		while (*p >= '0' && *p <= '9') {
			c = c * 10 + (*p++ - '0');
			if (c > 65535)
				c = 65535;
			any = 1;
		}
		while (*p == ' ' || *p == '\t')
			p++;
		if (!any) {
			while (*p && *p != '\n')
				p++;
			continue;
		}
		while (*p && *p != '\n' && *p != '\r' && k < (int)sizeof(nm) - 1)
			nm[k++] = *p++;
		while (*p && *p != '\n')
			p++;
		if (*p == '\n')
			p++;
		nm[k] = 0;
		if (!k)
			continue;
		for (i = 0; i < d->nuses; i++)
			if (!strcasecmp(d->use[i].name, nm)) {
				unsigned long v = d->use[i].count + c;

				d->use[i].count = (u16)(v > 65535 ? 65535 : v);
				break;
			}
		if (i == d->nuses && d->nuses < NGL_MAXUSE) {
			strcpy(d->use[d->nuses].name, nm);
			d->use[d->nuses].count = (u16)c;
			d->nuses++;
		}
	}
	free(b);
}

static int ngl_write_all(int fd, const char *b, int n)
{
	int off = 0;

	while (off < n) {
		int k = write(fd, b + off, n - off);

		if (k <= 0)
			return -1;
		off += k;
	}
	return 0;
}

static void ngl_uses_save(struct ngl_launch *d)
{
	char *b = malloc(NGL_CFG_MAX), *q;
	int fd, i;

	if (!b)
		return;
	q = b;
	for (i = 0; i < d->nuses; i++) {
		const char *nm = d->use[i].name;
		int k;

		if (!*nm || !d->use[i].count)
			continue;
		q = put_num(q, d->use[i].count, 0);
		*q++ = '\t';
		for (k = 0; nm[k] && q - b < NGL_CFG_MAX - 3; k++)
			*q++ = nm[k];
		*q++ = '\n';
	}
	home_cfg_dir();
	fd = open(NGL_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		if (ngl_write_all(fd, b, q - b) == 0) {
			fsync(fd);
			close(fd);
			rename(NGL_TMP, NGL_CFG);
		} else {
			close(fd);
			unlink(NGL_TMP);
		}
	}
	free(b);
}

/* one more launch of name (the most-used sort's count) */
static void ngl_use_bump(struct ngl_launch *d, const char *name)
{
	int i, slot = -1;

	for (i = 0; i < d->nuses; i++)
		if (!strcasecmp(d->use[i].name, name)) {
			slot = i;
			break;
		}
	if (slot < 0) {
		if (d->nuses < NGL_MAXUSE)
			slot = d->nuses++;
		else {				/* (full: replace the least used) */
			slot = 0;
			for (i = 1; i < d->nuses; i++)
				if (d->use[i].count < d->use[slot].count)
					slot = i;
			if (d->use[slot].count > 1)
				slot = -1;
		}
		if (slot < 0)
			return;
		strncpy(d->use[slot].name, name, sizeof(d->use[slot].name) - 1);
		d->use[slot].name[sizeof(d->use[slot].name) - 1] = 0;
		d->use[slot].count = 0;
	}
	if (d->use[slot].count < 65535)
		d->use[slot].count++;
	ngl_uses_save(d);
}

/* Settings' Desktop page: forget NugLaunch's launch counts */
static void nuglaunch_reset(void)
{
	unlink(NGL_CFG);
	unlink(NGL_TMP);
}

static void ngl_add(struct ngl_launch *d, const char *name, int kind, int arg)
{
	int i;
	struct ngl_ent *e;

	if (!name || !*name || d->nent >= NGL_MAX)
		return;
	for (i = 0; i < d->nent; i++)
		if (!strcasecmp(d->ent[i].name, name))
			return;
	e = &d->ent[d->nent++];
	strncpy(e->name, name, sizeof(e->name) - 1);
	e->name[sizeof(e->name) - 1] = 0;
	e->kind = (u8)kind;
	e->arg = (u8)arg;
	e->uses = 0;
}

#ifdef APPDISK
static void pf_app_open(const char *name);
#endif

static void ngl_index_build(struct ngl_launch *d)
{
	int i, j;

	d->nent = 0;
	ngl_uses_load(d);
#ifdef NO_HFS
	sdk_scan();
	for (i = 0; i < NAPPS; i++) {
		if (!strcmp(apps[i].name, "FloppySaver") && access("/bin/floppysaver", X_OK))
			continue;
		ngl_add(d, apps[i].name, NGL_APP, i);
	}
	for (i = 0; i < nsdk; i++)
		if (!sdk_hidden[i])
			ngl_add(d, sdk_names[i], NGL_SDK, i);
#elif defined(APPDISK)
	{
		struct appent l[NAPPS + 8 + NPF_OR_0];
		int n = app_list(l, (int)(sizeof(l) / sizeof(l[0])));

		for (i = 0; i < n; i++)
			ngl_add(d, l[i].name, l[i].action == A_APP ? NGL_APP :
				l[i].action == A_SDK ? NGL_SDK : NGL_PF, l[i].arg);
	}
#else
	sdk_scan();
	for (i = 0; i < NAPPS; i++) {
		if (!strcmp(apps[i].name, "FloppySaver") && access("/bin/floppysaver", X_OK))
			continue;
		ngl_add(d, apps[i].name, NGL_APP, i);
	}
	for (i = 0; i < nsdk; i++)
		ngl_add(d, sdk_names[i], NGL_SDK, i);
#endif
	/* alphabetically, so equal counts keep that order */
	for (i = 1; i < d->nent; i++) {
		struct ngl_ent t = d->ent[i];

		for (j = i; j > 0 && strcasecmp(d->ent[j - 1].name, t.name) > 0; j--)
			d->ent[j] = d->ent[j - 1];
		d->ent[j] = t;
	}
	for (i = 0; i < d->nent; i++)
		d->ent[i].uses = (u16)ngl_use_get(d, d->ent[i].name);
}

static int ngl_match(const char *name, const char *q)
{
	int i, j;

	for (i = 0; name[i]; i++) {
		for (j = 0; q[j]; j++) {
			int a = (u8)name[i + j], b = (u8)q[j];

			if (!a)
				return 0;
			if (a >= 'A' && a <= 'Z')
				a += 'a' - 'A';
			if (b >= 'A' && b <= 'Z')
				b += 'a' - 'A';
			if (a != b)
				break;
		}
		if (!q[j])
			return 1;
	}
	return 0;
}

static void ngl_filter(struct ngl_launch *d)
{
	int i, j;

	d->nres = 0;
	d->sel = 0;
	d->top = 0;
	if (!d->qlen) {
		for (i = nwins - 1; i >= 0 && d->nres < MAXWIN; i--) {
			struct win *w = wins[i];

			if (!is_running_win(w))
				continue;
			d->run[d->nres] = w;
			app_window_label(w, d->runlab[d->nres], sizeof(d->runlab[0]));
			d->nres++;
		}
		return;
	}
	for (i = 0; i < d->nent && d->nres < NGL_MAX; i++)
		if (ngl_match(d->ent[i].name, d->query))
			d->res[d->nres++] = i;
	/* stable by count: alphabetically first among the equally used */
	for (i = 1; i < d->nres; i++) {
		int k = d->res[i];
		u16 u = d->ent[k].uses;

		for (j = i; j > 0 && d->ent[d->res[j - 1]].uses < u; j--)
			d->res[j] = d->res[j - 1];
		d->res[j] = k;
	}
}

static const char *ngl_label(struct ngl_launch *d, int i)
{
	return d->qlen ? d->ent[d->res[i]].name : d->runlab[i];
}

static void ngl_paint(struct win *w, int ox, int oy)
{
	struct ngl_launch *d = w->data;
	int bw = w->w - 2, bh = w->h - 2;
	int i, ly0 = oy + ngl_list_y(), rh = font_h + 3;
	int tx = ox + 8, ty = oy + 7, sep = ty + font_h + 4;

	fill(ox + 2, oy + 2, ox + w->w, oy + w->h, BLACK);
	fill(ox, oy, ox + bw, oy + bh, WHITE);
	rect(ox, oy, bw, bh, BLACK);
	text(tx, ty, d->query, BLACK);
	fill(tx + str_w(d->query), ty, tx + str_w(d->query) + 1, ty + font_h, BLACK);
	fill(ox + 4, sep, ox + bw - 4, sep + 1, BLACK);
	if (d->qlen && !d->nres) {
		const char *m = "No matching apps";
		int mw = str_w(m);

		text(ox + 10, ly0 + 1, m, BLACK);
		fill(ox + 10, ly0 + 1, ox + 10 + mw, ly0 + 1 + font_h, DIM);
		return;
	}
	for (i = 0; i < NGL_ROWS && d->top + i < d->nres; i++) {
		int ri = d->top + i, y = ly0 + i * rh, sel = ri == d->sel;
		const char *s = ngl_label(d, ri);
		char lb[32];
		int n = strlen(s), k;

		while (n > 1 && text_w(s, n) > bw - 20)
			n--;
		for (k = 0; k < n; k++)
			lb[k] = s[k];
		lb[n] = 0;
		if (sel) {
			fill(ox + 4, y, ox + bw - 4, y + rh - 1, BLACK);
			text(ox + 10, y + (rh - font_h) / 2, lb, WHITE);
		} else
			text(ox + 10, y + (rh - font_h) / 2, lb, BLACK);
	}
}

static struct rect ngl_text_rect(struct win *w, int oldw, int neww)
{
	int mw = max(oldw, neww);
	int x1 = 8 + mw + 2;

	if (x1 > w->w - 4)
		x1 = w->w - 4;
	return R(7, 6, x1, 7 + font_h + 1);
}

static struct rect ngl_list_rect(struct win *w)
{
	return R(1, ngl_list_y(), w->w - 3, w->h - 3);
}

static struct rect ngl_row_rect(struct win *w, int ri, int top)
{
	int y = ngl_list_y() + (ri - top) * (font_h + 3);

	return r_and(R(1, y, w->w - 3, y + font_h + 3), ngl_list_rect(w));
}

/* compose lr into the box's picture, then put just lr on the screen */
static void ngl_update(struct win *w, struct rect lr)
{
	struct ngl_launch *d = w->data;

	lr = r_and(lr, R(0, 0, w->w, w->h));
	if (r_empty(lr))
		return;
	if (d->back) {
		struct wpic_ctx pc;

		wpic_begin(&pc, d->back, d->bstride, w->w, w->h, lr);
		ngl_paint(w, 0, 0);
		wpic_end(&pc);
	}
	win_redraw_r(w, lr);
}

static void ngl_draw(struct win *w, struct rect r)
{
	struct ngl_launch *d = w->data;
	struct rect out = r_and(r, R(w->x, w->y, w->x + w->w, w->y + w->h));

	out = r_and(out, R(0, 0, SW, SH));
	if (r_empty(out))
		return;
	if (d->back) {
		pic_put(d->back, d->bstride, w->x >> 3, w->y, out);
		return;
	}
	ngl_paint(w, w->x, w->y);
}

static void ngl_close_cb(struct win *w)
{
	struct ngl_launch *d = w->data;

	if (d) {
		free(d->back);
		free(d);
	}
}

static void ngl_activate(struct win *w)
{
	struct ngl_launch *d = w->data;
	int kind = 0, arg = 0;
	struct win *tw = NULL;
	char name[32];

	if (d->sel < 0 || d->sel >= d->nres)
		return;
	if (!d->qlen) {
		tw = d->run[d->sel];
		win_close(w);
		if (tw) {
			int i;

			for (i = 0; i < nwins && wins[i] != tw; i++)
				;
			if (i < nwins)
				win_present(tw);
		}
		return;
	}
	kind = d->ent[d->res[d->sel]].kind;
	arg = d->ent[d->res[d->sel]].arg;
	strcpy(name, d->ent[d->res[d->sel]].name);
	ngl_use_bump(d, name);
	win_close(w);
	if (kind == NGL_APP) {
		if (arg >= 0 && arg < NAPPS)
			run_builtin_app(&apps[arg]);
	}
#ifdef APPDISK
	else if (kind == NGL_PF) {
		pf_app_open(pf_apps[arg]);
	}
#endif
	else if (kind == NGL_SDK) {
		sdk_run(arg);
	}
}

static void ngl_key(struct win *w, const char *s, int n)
{
	struct ngl_launch *d = w->data;
	int sel0 = d->sel, top0 = d->top;
	int oldw = str_w(d->query);
	int query_changed = 0, sel_changed = 0;

	while (n > 0) {
		u8 c = (u8)*s;

		if (c == 033 && n >= 3 && s[1] == '[' && s[2] == 'A') {
			if (d->nres) {
				d->sel = d->sel > 0 ? d->sel - 1 : d->nres - 1;
				if (d->sel < d->top)
					d->top = d->sel;
				if (d->sel >= d->top + NGL_ROWS)
					d->top = d->sel - NGL_ROWS + 1;
				sel_changed = 1;
			}
			s += 3;
			n -= 3;
			continue;
		}
		if (c == 033 && n >= 3 && s[1] == '[' && s[2] == 'B') {
			if (d->nres) {
				d->sel = d->sel + 1 < d->nres ? d->sel + 1 : 0;
				if (d->sel < d->top)
					d->top = d->sel;
				if (d->sel >= d->top + NGL_ROWS)
					d->top = d->sel - NGL_ROWS + 1;
				sel_changed = 1;
			}
			s += 3;
			n -= 3;
			continue;
		}
		if (c == 033) {
			win_close(w);
			return;
		}
		if (c == '\r' || c == '\n') {
			ngl_activate(w);
			return;
		}
		if (c == '\t') {
			if (d->nres) {
				d->sel = d->sel + 1 < d->nres ? d->sel + 1 : 0;
				if (d->sel < d->top)
					d->top = d->sel;
				if (d->sel >= d->top + NGL_ROWS)
					d->top = d->sel - NGL_ROWS + 1;
				sel_changed = 1;
			}
			s++;
			n--;
			continue;
		}
		if (c == 8 || c == 127) {
			if (d->qlen) {
				d->qlen--;
				d->query[d->qlen] = 0;
				ngl_filter(d);
				query_changed = 1;
				sel_changed = 0;
			}
			s++;
			n--;
			continue;
		}
		if (c >= 32 && c < 127) {
			if (d->qlen < NGL_QMAX) {
				d->query[d->qlen++] = (char)c;
				d->query[d->qlen] = 0;
				ngl_filter(d);
				query_changed = 1;
				sel_changed = 0;
			}
			s++;
			n--;
			continue;
		}
		s++;
		n--;
	}
	if (query_changed) {
		ngl_update(w, ngl_text_rect(w, oldw, str_w(d->query)));
		ngl_update(w, ngl_list_rect(w));
	} else if (sel_changed) {
		if (d->top != top0)
			ngl_update(w, ngl_list_rect(w));
		else if (d->sel != sel0) {
			ngl_update(w, ngl_row_rect(w, sel0, top0));
			ngl_update(w, ngl_row_rect(w, d->sel, d->top));
		}
	}
}

static const struct win_ops ngl_ops = { ngl_draw, ngl_key, ngl_close_cb };

static struct win *ngl_find(void)
{
	int i;

	for (i = nwins - 1; i >= 0; i--)
		if (wins[i]->ops == &ngl_ops)
			return wins[i];
	return NULL;
}

static void ngl_open(void)
{
	struct ngl_launch *d;
	struct win *w;
	int bstride, bytes;

	if (ngl_find())
		return;
	d = calloc(1, sizeof(*d));
	w = new_win(NGL_W, ngl_height(), "", &ngl_ops);
	if (!d || !w) {
		free(d);
		free(w);
		return;
	}
	w->data = d;
	w->flags = WF_PLAIN | WF_NOMOVE | WF_MODAL | WF_KEYS;
	w->x = ((SW - w->w) / 2) & ~7;	/* (on a byte: the picture's rows line up) */
	w->y = MBH + 18;
	ngl_index_build(d);
	ngl_filter(d);
	bytes = wpic_bytes(w->w, w->h, &bstride);
	if (bytes > 0 && (d->back = calloc(1, bytes))) {
		struct wpic_ctx pc;

		d->bstride = bstride;
		wpic_begin(&pc, d->back, bstride, w->w, w->h, R(0, 0, w->w, w->h));
		ngl_paint(w, 0, 0);
		wpic_end(&pc);
	}
	win_add(w);
}

static int ngl_hotkey(const char *s, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		u8 c = (u8)s[i];

		if (c == 0)				/* Command-Space (Command is Ctrl) */
			return 1;
		if (c == ' ' && (shift_state() & 4))	/* (Command held with Space) */
			return 1;
	}
	return 0;
}

static void ngl_toggle(void)
{
	struct win *w = ngl_find();

	if (w)
		win_close(w);
	else
		ngl_open();
}

#ifdef EDITOR
/* ---- Settings: tabs and sections (as NugWiki's) ---- */

/*
 * A sidebar of sections (Date & Time, Sound, Screensaver, Mouse, Dock, Desktop),
 * radio choices for each and Cancel / OK at the bottom, as NugWiki's
 * settings window: changes are staged and only kept on OK (Set Clock and
 * the Desktop buttons act at once, as before). The date and time follow
 * the clock until one of their parts is changed: click a part (it's
 * inverted), then the arrows beside them, the Up and Down keys, or digits;
 * Tab (or Left, Right) goes from part to part. Set Clock sets the system
 * time and the Plus's clock chip (/proc/macplus_rtc). Double-click the
 * date or the time and it can be typed instead ("11/28/2026", "10:29 PM"
 * or "22:29"). Like Mac OS, the chip keeps local time, and so does Nugget
 * Linux. The network set's: a time zone, and the clock set from a time
 * server while online (sntp, its UTC, made the zone's time). The
 * Screensaver page sets how long the screen waits before a flashing
 * screensaver starts and which one; the Mouse page its speed.
 */
#define ST_W		440
#define ST_H		260
#define ST_SIDE_W	126
#define ST_ITEM_Y0	12
#define ST_ITEM_H	20
#define ST_CX		140
#define ST_BTN_W	72
#define ST_BTN_H	20
#define ST_BTN_Y	(ST_H - 34)
#define ST_OK_X		(ST_W - 14 - ST_BTN_W)
#define ST_CANCEL_X	(ST_OK_X - 12 - ST_BTN_W)
#define ST_MAX_HITS	32
#define ST_CW		(ST_W - ST_CX - 12)

#define ROW1		36
#define ROW2		62
#define PX		56
#define AX		(ST_CW - 20)
#define MSG_Y		156
#define ROWZ		98
#define ROWA		124
#define ZW		190
#define ZL_N		6
#define ZL_RH		(font_h + 4)
#define ZL_X		(PX - 4)
#define ZL_Y		(ROWZ + font_h + 3)
#define ZL_H		(ZL_N * ZL_RH + 2)
#define ZL_SB		16
#define SX		76
#define VX		(SX + 40)
#define AW		100
#define SND_ROW3	40
#define SND_ROW4	86
#define SND_MSG_Y	126
#define ACT_W		112
#define ACT_H		20
#define SV_WAIT_Y	30
#define SV_LIST_Y	56
#define SV_LIST_W	166
#define SV_LIST_N	4
#define SV_LIST_RH	(font_h + 2)
#define SV_LIST_H	(SV_LIST_N * SV_LIST_RH + 4)
#define SV_SB		16
#define SV_PREVIEW_X	176
#define SV_SET_Y	(SV_LIST_Y + SV_LIST_H + 4)
#define SV_PAR_Y	(SV_SET_Y + font_h + 8)
#define SV_PAR_DY	22
#define SP_W		60
#define SP_B		20
#define SP_H		(font_h + 6)

enum { P_MON, P_DAY, P_YEAR, P_HOUR, P_MIN, P_AMPM, NP };
enum { PG_TIME, PG_SOUND, PG_SAVER, PG_MOUSE, PG_DOCK, PG_DESK, NPG };
static const char *st_page_name(int i)
{
	switch (i) {
	case PG_TIME: return "Date & Time";
	case PG_SOUND: return "Sound";
	case PG_SAVER: return "Screensaver";
	case PG_MOUSE: return "Mouse";
	case PG_DOCK: return "Dock";
	default: return "Desktop";
	}
}
enum { H_NONE = -1, H_CANCEL, H_OK, H_SET, H_UP, H_DOWN, H_WALL, H_NET, H_PREVIEW, H_NLRESET };
enum { SH_PAGE, SH_FIELD, SH_SPUP, SH_SPDN, SH_ACT, SH_MSPEED, SH_AUTOBOOT,
       SH_DOCKAUTO, SH_DOCKPEEK, SH_DBL, SH_DOCKMOD };
enum { NF_NONE = -1, NF_WAIT = 0, NF_PARAM = 1 };

static const int mdays[12] = { 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

struct date { int year, mon, mday, hour, min; };	/* mon 0-11 */

struct st_hit {
	short x0, y0, x1, y1;
	short kind, val;
};

struct settings {
	struct date t;			/* what's shown */
	int sel, edited, held, typed, editing;	/* editing: 1 the date, 2 the time */
	char ebuf[20], msg[64];
	int px[NP], pw[NP];
	long long at, last_click;
	int last_row;
	int zopen, ztop, zsel;		/* (the zones' list: open, its first shown, the lit one) */
	int page;
	int vol_pick, alert_pick, tz_pick, tz_auto_pick;
	int wait_pick, saver_kind_pick, mouse_pick;
	int autoboot_pick;
	int cfg_pick[NSAVER][SAVER_MAX_PAR];
	int list_top, num_edit, num_fresh;
	int dock_auto_pick, dock_peek_pick, dock_mod_pick, dbl_pick;
	int held_x0, held_y0, held_x1, held_y1;
	struct st_hit hits[ST_MAX_HITS];
	int nhits;
};

static struct win *st_win;

/* the date and time of the seconds since 1970 (days to the civil date) */
static void date_of(long s, struct date *d)
{
	long z = s / 86400 + 719468, era, doe, yoe, doy, mp;

	era = (z >= 0 ? z : z - 146096) / 146097;
	doe = z - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	d->mday = doy - (153 * mp + 2) / 5 + 1;
	d->mon = mp < 10 ? mp + 2 : mp - 10;
	d->year = yoe + era * 400 + (d->mon <= 1);
	d->hour = s % 86400 / 3600;
	d->min = s % 3600 / 60;
}

static long secs_of(const struct date *c)
{
	long y = c->year, m = c->mon + 1, era, yoe, doy, doe;

	y -= m <= 2;
	era = y / 400;
	yoe = y - era * 400;
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + c->mday - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return ((era * 146097 + doe - 719468) * 24 + c->hour) * 3600L + c->min * 60L;
}

#ifdef SND_PANEL
/* a month's day: the n-th Sunday (n < 0: the last); mon 0-11 */
static int sunday(int y, int mon, int n)
{
	struct date d = { y, mon, 1, 0, 0 };
	int dow, last;

	if (n > 0) {
		dow = (int)((secs_of(&d) / 86400 + 4) % 7);	/* (1970's first: a Thursday) */
		return 1 + (7 - dow) % 7 + 7 * (n - 1);
	}
	last = mdays[mon] - (mon == 1 && (y % 4 || (y % 100 == 0 && y % 400)));
	d.mday = last;
	dow = (int)((secs_of(&d) / 86400 + 4) % 7);
	return last - dow;
}

/* seconds since 1970 of a day's hour, as UTC */
static long tz_at(int y, int mon, int mday, int hour)
{
	struct date d = { y, mon, mday, hour, 0 };

	return secs_of(&d);
}

/* the zone's offset from UTC (seconds) at the moment utc: its summer
 * time's, when it's on (by the zone's rule, as it now stands) */
static long zone_off(long utc)
{
	const struct tzone *z = &tzones[tz_zone];
	long std = z->off * 60L, a, b;
	struct date d;
	int on = 0;

	if (z->dst == DST_NONE)
		return std;
	date_of(utc + std, &d);
	switch (z->dst) {
	case DST_US:	/* the second Sunday of March, 2 AM; the first of November */
		a = tz_at(d.year, 2, sunday(d.year, 2, 2), 2) - std;
		b = tz_at(d.year, 10, sunday(d.year, 10, 1), 2) - std - 3600;
		on = utc >= a && utc < b;
		break;
	case DST_EU:	/* the last Sundays of March and October, 1 AM UTC */
		a = tz_at(d.year, 2, sunday(d.year, 2, -1), 1);
		b = tz_at(d.year, 9, sunday(d.year, 9, -1), 1);
		on = utc >= a && utc < b;
		break;
	case DST_AU:	/* from the first Sunday of October to April's */
		a = tz_at(d.year, 9, sunday(d.year, 9, 1), 2) - std;
		b = tz_at(d.year, 3, sunday(d.year, 3, 1), 3) - std - 3600;
		on = utc >= a || utc < b;
		break;
	default:	/* New Zealand: the last Sunday of September to April's first */
		a = tz_at(d.year, 8, sunday(d.year, 8, -1), 2) - std;
		b = tz_at(d.year, 3, sunday(d.year, 3, 1), 3) - std - 3600;
		on = utc >= a || utc < b;
	}
	return std + (on ? 3600 : 0);
}

/* now, UTC (the clock's local, less the zone's offset) */
static long utc_now(void)
{
	long l = time(NULL);

	return l - zone_off(l - tzones[tz_zone].off * 60L);
}

/* the clock (the system's and the chip's: local time) set to t */
static int set_local(long t)
{
	char b[16], *p = put_num(b, t, 0);
	int fd = open("/proc/macplus_rtc", O_WRONLY), r;

	*p++ = '\n';
	r = fd >= 0 && write(fd, b, p - b) == p - b;
	if (fd >= 0)
		close(fd);
	clock_text[0] = 0;		/* (the menu bar's, again) */
	return r;
}

/* ---- the time from a time server (sntp, a helper: it waits, not us) ---- */

static pid_t sntp_pid;
static int sntp_fd = -1, sntp_n;
static char sntp_buf[24];
static long long sntp_next;		/* (when to ask again: loop_ms) */

static void st_said(const char *m);

static void sntp_read(void)
{
	/* (st 0 unless waitpid says otherwise: the main loop's waitpid(-1) may
	 * have reaped sntp first -- it prints only a time it got, checked below) */
	int n = read(sntp_fd, sntp_buf + sntp_n, sizeof(sntp_buf) - 1 - sntp_n), st = 0;
	long u = 0;
	const char *p;

	if (n > 0) {
		sntp_n += n;
		if (sntp_n < (int)sizeof(sntp_buf) - 1)
			return;
	}
	fd_unwatch(sntp_fd);
	close(sntp_fd);
	sntp_fd = -1;
	if (sntp_pid > 0 && waitpid(sntp_pid, &st, 0) != sntp_pid)
		st = 0;
	sntp_buf[sntp_n] = 0;
	for (p = sntp_buf; *p >= '0' && *p <= '9'; p++)
		u = u * 10 + *p - '0';
	if (st == 0 && u > 1700000000L && set_local(u + zone_off(u))) {
		sntp_next = loop_ms + 6 * 3600 * 1000LL;	/* (again in six hours) */
		st_said("The clock is set from the Internet.");
	} else {
		sntp_next = loop_ms + 10 * 60 * 1000LL;		/* (in ten minutes) */
		st_said("No time server answered.");
	}
}

/* the time asked for (online, sntp there, not asking already) */
static void sntp_start(void)
{
	int pout[2];

	if (sntp_fd >= 0 || !net_up() || access("/bin/sntp", X_OK) || pipe(pout))
		return;
	sntp_pid = vfork();
	if (sntp_pid == 0) {
		int nul = open("/dev/null", O_RDWR);

		dup2(nul, 0);
		dup2(pout[1], 1);
		dup2(nul, 2);
		execl("/bin/sntp", "sntp", (char *)0);
		_exit(127);
	}
	close(pout[1]);
	if (sntp_pid < 0) {
		close(pout[0]);
		return;
	}
	sntp_fd = pout[0];
	sntp_n = 0;
	fcntl(sntp_fd, F_SETFD, FD_CLOEXEC);
	fd_watch(sntp_fd, sntp_read);
	sntp_next = loop_ms + 10 * 60 * 1000LL;
	st_said("Asking a time server...");
}

/* (each 2 s, tray_check's: online and set to, when it's time) */
static void sntp_check(int online)
{
	if (online && tz_auto && sntp_fd < 0 && loop_ms >= sntp_next)
		sntp_start();
}

/* the zone changed: the clock moved with it (the moment the same) */
static void tz_set(int z)
{
	long u = utc_now();

	tz_zone = z;
	set_local(u + zone_off(u));	/* (no time server asked: the moment's known) */
}
#endif

static void st_part(struct settings *s, int i, char *o)
{
	int h = s->t.hour % 12;

	switch (i) {
	case P_MON: put_num(o, s->t.mon + 1, 0); break;
	case P_DAY: put_num(o, s->t.mday, 0); break;
	case P_YEAR: put_num(o, s->t.year, 0); break;
	case P_HOUR: put_num(o, h ? h : 12, 0); break;
	case P_MIN: o[0] = '0' + s->t.min / 10; o[1] = '0' + s->t.min % 10; o[2] = 0; break;
	default: strcpy(o, s->t.hour < 12 ? "AM" : "PM");
	}
}

static int st_row_h(void) { return font_h + 2; }

static void st_record(struct settings *s, int x0, int y0, int x1, int y1, int kind, int val)
{
	struct st_hit *h;

	if (s->nhits >= ST_MAX_HITS)
		return;
	h = &s->hits[s->nhits++];
	h->x0 = (short)x0;
	h->y0 = (short)y0;
	h->x1 = (short)x1;
	h->y1 = (short)y1;
	h->kind = (short)kind;
	h->val = (short)val;
}

static void st_row(struct win *w, int y, int first, int last, const char *sep)
{
	struct settings *s = w->data;
	char p[8];
	int x = PX, i, ox = w->x + ST_CX, oy = w->y;

	for (i = first; i <= last; i++) {
		st_part(s, i, p);
		s->px[i] = ST_CX + x - 2;
		s->pw[i] = str_w(p) + 4;
		if (i == s->sel)
			fill(w->x + s->px[i], oy + y - 1, w->x + s->px[i] + s->pw[i],
			     oy + y - 1 + font_h + 2, BLACK);
		text(ox + x, oy + y, p, i == s->sel ? WHITE : BLACK);
		x += str_w(p) + 2;
		if (i < last) {
			const char *q = i == P_MIN ? " " : sep;

			text(ox + x + 2, oy + y, q, BLACK);
			x += str_w(q) + 6;
		}
	}
}

static void st_heading(struct win *w, int lx, int ly, const char *lab)
{
	text(w->x + ST_CX + lx, w->y + ly, lab, BLACK);
}

static void st_radio(struct win *w, int lx, int ly, int on, const char *lab, int kind, int val)
{
	struct settings *s = w->data;
	int x = w->x + ST_CX + lx, y = w->y + ly, tw = str_w(lab);

	rect(x, y + 1, 12, 12, BLACK);
	if (on)
		fill(x + 3, y + 4, x + 9, y + 10, BLACK);
	text(x + 20, y + 1, lab, BLACK);
	st_record(s, ST_CX + lx - 4, ly, ST_CX + lx + 20 + tw + 4, ly + st_row_h(), kind, val);
}

static void st_checkbox(struct win *w, int lx, int ly, int on, const char *lab, int kind, int val)
{
	struct settings *s = w->data;
	int x = w->x + ST_CX + lx, y = w->y + ly;
	int tw = str_w(lab), k;

	rect(x, y + 1, 12, 12, BLACK);
	if (on)
		for (k = 0; k < 9; k++) {
			fill(x + 1 + k, y + 2 + k, x + 2 + k, y + 3 + k, BLACK);
			fill(x + 9 - k, y + 2 + k, x + 10 - k, y + 3 + k, BLACK);
		}
	text(x + 20, y + 1, lab, BLACK);
	st_record(s, ST_CX + lx - 4, ly, ST_CX + lx + 20 + tw + 4, ly + st_row_h(), kind, val);
}

static void st_action(struct win *w, int lx, int ly, const char *lab, int on, int act)
{
	struct settings *s = w->data;
	int x = w->x + ST_CX + lx, y = w->y + ly, tw = str_w(lab);

	fill(x, y, x + ACT_W, y + ACT_H, on ? BLACK : WHITE);
	rect(x, y, ACT_W, ACT_H, BLACK);
	text(x + (ACT_W - tw) / 2, y + (ACT_H - font_h) / 2, lab, on ? WHITE : BLACK);
	st_record(s, ST_CX + lx, ly, ST_CX + lx + ACT_W, ly + ACT_H, SH_ACT, act);
}

static void st_draw_btn(struct win *w, int which, int on)
{
	int x = w->x + (which ? ST_OK_X : ST_CANCEL_X), y = w->y + ST_BTN_Y;
	const char *lab = which ? "OK" : "Cancel";
	int tw = str_w(lab);

	fill(x - 2, y - 2, x + ST_BTN_W + 2, y + ST_BTN_H + 2, WHITE);
	fill(x, y, x + ST_BTN_W, y + ST_BTN_H, on ? BLACK : WHITE);
	rect(x, y, ST_BTN_W, ST_BTN_H, BLACK);
	if (which)
		rect(x - 1, y - 1, ST_BTN_W + 2, ST_BTN_H + 2, BLACK);
	text(x + (ST_BTN_W - tw) / 2, y + (ST_BTN_H - font_h) / 2, lab, on ? WHITE : BLACK);
}

static void st_draw_time(struct win *w)
{
	struct settings *s = w->data;
	int i, up, x0 = w->x + ST_CX, y0 = w->y;

	text(x0, y0 + ROW1, "Date:", BLACK);
	text(x0, y0 + ROW2, "Time:", BLACK);
	for (i = 1; i <= 2; i++) {
		int y = i == 1 ? ROW1 : ROW2;

		if (s->editing == i) {		/* typed into, as a field */
			rect(x0 + PX - 4, y0 + y - 3, AX - PX - 8, font_h + 6, BLACK);
			text(x0 + PX, y0 + y, s->ebuf, BLACK);
			fill(x0 + PX + str_w(s->ebuf), y0 + y - 1, x0 + PX + str_w(s->ebuf) + 1,
			     y0 + y - 1 + font_h, BLACK);
		} else if (i == 1)
			st_row(w, ROW1, P_MON, P_YEAR, "/");
		else
			st_row(w, ROW2, P_HOUR, P_AMPM, ":");
	}
	for (up = 1; up >= 0; up--) {		/* the arrows: one up, one down */
		int by = up ? ROW1 - 4 : ROW1 + 19, on = s->held == (up ? H_UP : H_DOWN), k;

		fill(x0 + AX, y0 + by, x0 + AX + 20, y0 + by + 21, on ? BLACK : WHITE);
		rect(x0 + AX, y0 + by, 20, 21, BLACK);
		for (k = 0; k < 5; k++) {
			int y = up ? by + 7 + k : by + 13 - k;

			fill(x0 + AX + 10 - k, y0 + y, x0 + AX + 11 + k, y0 + y + 1, on ? WHITE : BLACK);
		}
	}
	text(x0, y0 + MSG_Y, s->msg, BLACK);
#ifdef SND_PANEL
	/* the time zone: its name in a box, a click: a list, under it; and
	 * set online, or not */
	text(x0, y0 + ROWZ, "Zone:", BLACK);
	fill(x0 + PX - 4, y0 + ROWZ - 3, x0 + PX - 4 + ZW, y0 + ROWZ + font_h + 3, WHITE);
	rect(x0 + PX - 4, y0 + ROWZ - 3, ZW, font_h + 6, BLACK);
	text(x0 + PX + 4, y0 + ROWZ, tzones[s->tz_pick].name, BLACK);
	for (i = 0; i < 5; i++)
		fill(x0 + PX - 4 + ZW - 16 + i, y0 + ROWZ + 3 + i, x0 + PX - 4 + ZW - 7 - i,
		     y0 + ROWZ + 4 + i, BLACK);
	fill(x0, y0 + ROWA + 1, x0 + 11, y0 + ROWA + 12, WHITE);
	rect(x0, y0 + ROWA + 1, 11, 11, BLACK);
	if (s->tz_auto_pick) {		/* (a cross, as the Mac's check box) */
		int k;

		for (k = 0; k < 9; k++) {
			fill(x0 + 1 + k, y0 + ROWA + 2 + k, x0 + 2 + k, y0 + ROWA + 3 + k, BLACK);
			fill(x0 + 9 - k, y0 + ROWA + 2 + k, x0 + 10 - k, y0 + ROWA + 3 + k, BLACK);
		}
	}
	text(x0 + 18, y0 + ROWA, "Set the clock from the Internet", BLACK);
	if (s->zopen) {			/* the zones' list, over what's under it */
		int lx = x0 + ZL_X, ly = y0 + ZL_Y, sx = lx + ZW - ZL_SB, k;
		int track = ZL_H - 2 * ZL_SB, th = track * ZL_N / NTZ;
		int ty = ly + ZL_SB + (track - th) * s->ztop / (NTZ - ZL_N);

		fill(lx, ly, lx + ZW, ly + ZL_H, WHITE);
		rect(lx, ly, ZW, ZL_H, BLACK);
		fill(lx + 2, ly + ZL_H, lx + ZW + 1, ly + ZL_H + 1, BLACK);	/* (its shadow) */
		fill(lx + ZW, ly + 2, lx + ZW + 1, ly + ZL_H + 1, BLACK);
		for (k = 0; k < ZL_N; k++) {
			int z = s->ztop + k, ry = ly + 1 + k * ZL_RH;

			text(lx + 8, ry + 2, tzones[z].name, BLACK);
			if (z == s->zsel)
				fill(lx + 1, ry, sx, ry + ZL_RH, INVERT);
		}
		rect(sx, ly, ZL_SB, ZL_H, BLACK);	/* the scroll bar: arrows, a thumb */
		fill(sx + 1, ly + ZL_SB, sx + ZL_SB - 1, ly + ZL_H - ZL_SB, DIM);
		fill(sx, ly + ZL_SB - 1, sx + ZL_SB, ly + ZL_SB, BLACK);
		fill(sx, ly + ZL_H - ZL_SB, sx + ZL_SB, ly + ZL_H - ZL_SB + 1, BLACK);
		fill(sx + 1, ty, sx + ZL_SB - 1, ty + th, WHITE);
		rect(sx, ty, ZL_SB, th, BLACK);
		for (k = 0; k < 4; k++) {
			fill(sx + 8 - k, ly + 5 + k, sx + 9 + k, ly + 6 + k, BLACK);
			fill(sx + 8 - k, ly + ZL_H - 6 - k, sx + 9 + k, ly + ZL_H - 5 - k, BLACK);
		}
	}
#endif
	st_action(w, 0, ST_BTN_Y, "Set Clock", s->held == H_SET, H_SET);
}

static void st_draw_sound(struct win *w)
{
	struct settings *s = w->data;
	int x0 = w->x + ST_CX, y0 = w->y;

#ifdef SND_PANEL
	int i;

	text(x0, y0 + SND_ROW3, "Volume:", BLACK);
	fill(x0 + SX - 2, y0 + SND_ROW3 - 2, x0 + SX + 28, y0 + SND_ROW3 + font_h + 2,
	     s->vol_pick ? WHITE : BLACK);
	rect(x0 + SX - 2, y0 + SND_ROW3 - 2, 30, font_h + 4, BLACK);
	text(x0 + SX + 13 - str_w("Off") / 2, y0 + SND_ROW3, "Off",
	     s->vol_pick ? BLACK : WHITE);
	for (i = 1; i <= 7; i++) {
		int bx = x0 + VX + (i - 1) * 20, bh = 4 + i * 2, by = y0 + SND_ROW3 + font_h + 1 - bh;

		fill(bx, by, bx + 14, by + bh, i <= s->vol_pick ? BLACK : WHITE);
		rect(bx, by, 14, bh, BLACK);
	}
	text(x0, y0 + SND_ROW4, "Alert:", BLACK);
	fill(x0 + SX - 2, y0 + SND_ROW4 - 3, x0 + SX - 2 + AW, y0 + SND_ROW4 + font_h + 3, WHITE);
	rect(x0 + SX - 2, y0 + SND_ROW4 - 3, AW, font_h + 6, BLACK);
	text(x0 + SX + 6, y0 + SND_ROW4, alert_names[s->alert_pick], BLACK);
	text(x0 + SX - 2 + AW + 8, y0 + SND_ROW4, "(click: the next)", BLACK);
	text(x0, y0 + SND_MSG_Y, s->msg, BLACK);
#else
	(void)s;
	text(x0, y0 + 40, "No sound on this Mac.", BLACK);
#endif
}

static int st_spin_get(struct settings *s, int id)
{
	if (id == NF_WAIT)
		return s->wait_pick;
	return s->cfg_pick[s->saver_kind_pick][id - NF_PARAM];
}

static void st_spin_bounds(int id, int kind, int *lo, int *hi)
{
	if (id == NF_WAIT) {
		*lo = 0;
		*hi = 1440;
	} else {
		int i = id - NF_PARAM;

		*lo = saver_param_min(kind, i);
		*hi = saver_param_max(kind, i);
	}
}

static void st_spin_set(struct settings *s, int id, int v)
{
	int lo, hi;

	st_spin_bounds(id, s->saver_kind_pick, &lo, &hi);
	if (v < lo)
		v = lo;
	if (v > hi)
		v = hi;
	if (id == NF_WAIT)
		s->wait_pick = v;
	else
		s->cfg_pick[s->saver_kind_pick][id - NF_PARAM] = v;
}

static void st_spin_draw(struct win *w, int field_x, int ry, int id)
{
	struct settings *s = w->data;
	int x = w->x + ST_CX + field_x, y = w->y + ry;
	int d, k;
	char b[12];

	fill(x, y, x + SP_W, y + SP_H, WHITE);
	rect(x, y, SP_W, SP_H, BLACK);
	if (s->num_edit == id) {
		text(x + 4, y + 3, s->ebuf, BLACK);
		fill(x + 4 + str_w(s->ebuf), y + 3, x + 5 + str_w(s->ebuf), y + 3 + font_h, BLACK);
	} else {
		put_num(b, (unsigned long)st_spin_get(s, id), 0);
		text(x + 4, y + 3, b, BLACK);
	}
	st_record(s, ST_CX + field_x, ry, ST_CX + field_x + SP_W, ry + SP_H, SH_FIELD, id);
	for (d = 0; d < 2; d++) {
		int bx = x + SP_W + d * SP_B;

		fill(bx, y, bx + SP_B, y + SP_H, WHITE);
		rect(bx, y, SP_B, SP_H, BLACK);
		for (k = 0; k < 5; k++)
			if (!d)
				fill(bx + 10 - k, y + 4 + k, bx + 11 + k, y + 5 + k, BLACK);
			else
				fill(bx + 10 - k, y + 13 - k, bx + 11 + k, y + 14 - k, BLACK);
		st_record(s, ST_CX + field_x + SP_W + d * SP_B, ry,
			  ST_CX + field_x + SP_W + (d + 1) * SP_B, ry + SP_H,
			  d ? SH_SPDN : SH_SPUP, id);
	}
}

static void st_draw_saver(struct win *w)
{
	struct settings *s = w->data;
	int x0 = w->x + ST_CX, y0 = w->y;
	int i, kind = s->saver_kind_pick;
	int top = s->list_top, n = NSAVER, vis = SV_LIST_N;
	int lx = x0, ly = y0 + SV_LIST_Y, sx = lx + SV_LIST_W - SV_SB;

	if (top > n - vis)
		top = n - vis;
	if (top < 0)
		top = 0;
	s->list_top = top;
	text(x0, y0 + SV_WAIT_Y + 3, "Wait:", BLACK);
	st_spin_draw(w, 40, SV_WAIT_Y, NF_WAIT);
	text(x0 + 146, y0 + SV_WAIT_Y + 3, "minutes (0 = never)", BLACK);
	fill(lx, ly, lx + SV_LIST_W, ly + SV_LIST_H, WHITE);
	rect(lx, ly, SV_LIST_W, SV_LIST_H, BLACK);
	for (i = 0; i < vis; i++) {
		int idx = top + i, ry;

		if (idx >= n)
			break;
		ry = ly + 2 + i * SV_LIST_RH;
		if (idx == kind) {
			fill(lx + 1, ry, sx, ry + SV_LIST_RH - 1, BLACK);
			text(lx + 6, ry + 1, saver_name(idx), WHITE);
		} else
			text(lx + 6, ry + 1, saver_name(idx), BLACK);
	}
	rect(sx, ly, SV_SB, SV_LIST_H, BLACK);
	fill(sx + 1, ly + SV_SB, sx + SV_SB - 1, ly + SV_LIST_H - SV_SB, DIM);
	fill(sx, ly + SV_SB - 1, sx + SV_SB, ly + SV_SB, BLACK);
	fill(sx, ly + SV_LIST_H - SV_SB, sx + SV_SB, ly + SV_LIST_H - SV_SB + 1, BLACK);
	if (n > vis) {
		int track = SV_LIST_H - 2 * SV_SB, th = track * vis / n;
		int ty;

		if (th < 4)
			th = 4;
		ty = ly + SV_SB + (track - th) * top / (n - vis);
		fill(sx + 1, ty, sx + SV_SB - 1, ty + th, WHITE);
		rect(sx, ty, SV_SB, th, BLACK);
	}
	for (i = 0; i < 4; i++) {
		fill(sx + 8 - i, ly + 5 + i, sx + 9 + i, ly + 6 + i, BLACK);
		fill(sx + 8 - i, ly + SV_LIST_H - 6 - i, sx + 9 + i, ly + SV_LIST_H - 5 - i, BLACK);
	}
	st_action(w, SV_PREVIEW_X, SV_LIST_Y, "Preview", s->held == H_PREVIEW, H_PREVIEW);
	st_heading(w, 0, SV_SET_Y, "Settings");
	fill(x0, y0 + SV_SET_Y + font_h + 2, x0 + ST_CW, y0 + SV_SET_Y + font_h + 3, BLACK);
	for (i = 0; i < saver_nparams(kind); i++) {
		int py = SV_PAR_Y + i * SV_PAR_DY;

		text(x0, y0 + py + 3, saver_param_name(kind, i), BLACK);
		st_spin_draw(w, 126, py, NF_PARAM + i);
	}
}

static void st_draw_mouse(struct win *w)
{
	struct settings *s = w->data;
	int i, y = 32, rh = st_row_h();

	st_heading(w, 0, y, "Mouse speed");
	y += rh;
	for (i = 0; i < NMOUSE; i++) {
		st_radio(w, 0, y, s->mouse_pick == i, mouse_speed_name(i), SH_MSPEED, i);
		y += rh;
	}
}

static const char *st_dock_mod_name(int i)
{
	switch (i) {
	case DOCK_MOD_CMD: return "Command";
	case DOCK_MOD_OPT: return "Option";
	case DOCK_MOD_SHIFT: return "Shift";
	default: return "None";
	}
}

static int st_dock_auto_y(void) { return 28; }
static int st_dock_peek_y(void) { return 28 + st_row_h(); }
static int st_dock_dhead_y(void) { return st_dock_peek_y() + st_row_h() + 9; }
static int st_dock_dbl_y(void) { return st_dock_dhead_y() + st_row_h() + 2; }
static int st_dock_mhead_y(void) { return st_dock_dbl_y() + st_row_h() + 9; }
static int st_dock_mod_y(void) { return st_dock_mhead_y() + st_row_h() + 2; }

static void st_draw_dock(struct win *w)
{
	struct settings *s = w->data;

	st_checkbox(w, 0, st_dock_auto_y(), s->dock_auto_pick, "Auto-hide the dock",
		    SH_DOCKAUTO, 0);
	st_checkbox(w, 0, st_dock_peek_y(), s->dock_peek_pick,
		    "Show dock briefly when minimizing", SH_DOCKPEEK, 0);
	st_heading(w, 0, st_dock_dhead_y(), "Double-click title bar");
	{
		static const char *const dl[] = { "Maximize", "Minimize", "Window Shade" };
		static const int dv[] = { DBL_MAX, DBL_MIN, DBL_SHADE };
		int x = 0, j, y = st_dock_dbl_y();

		for (j = 0; j < 3; j++) {
			st_radio(w, x, y, s->dbl_pick == dv[j], dl[j], SH_DBL, dv[j]);
			x += 20 + str_w(dl[j]) + 6;
		}
	}
	st_heading(w, 0, st_dock_mhead_y(), "Dock activate modifier");
	{
		int x = 0, j, y = st_dock_mod_y();

		for (j = DOCK_MOD_NONE; j <= DOCK_MOD_SHIFT; j++) {
			const char *lab = st_dock_mod_name(j);

			st_radio(w, x, y, s->dock_mod_pick == j, lab, SH_DOCKMOD, j);
			x += 20 + str_w(lab) + 6;
		}
	}
}

static int st_desk_auto_y(void)
{
	int rh = st_row_h();

	return 32 + (rh + 2) + ACT_H + 12 + (rh + 2) + ACT_H + 14;
}

static int st_desk_nl_y(void)
{
	return st_desk_auto_y() + st_row_h() + 6;
}

static int st_desk_nl_msg_y(void)
{
	return st_desk_nl_y() + st_row_h() + 2 + ACT_H + 5;
}

static void st_draw_desk(struct win *w)
{
	struct settings *s = w->data;
	int x0 = w->x + ST_CX, y0 = w->y;
	int y = 32, rh = st_row_h(), ny = st_desk_nl_y();

	st_heading(w, 0, y, "Wallpaper");
	y += rh + 2;
	st_action(w, 0, y, "Wallpaper...", s->held == H_WALL, H_WALL);
	y += ACT_H + 12;
	st_heading(w, 0, y, "Network");
	y += rh + 2;
	st_action(w, 0, y, "Network...", s->held == H_NET, H_NET);
	st_checkbox(w, 0, st_desk_auto_y(), s->autoboot_pick,
		    "Boot into NugDesk on startup", SH_AUTOBOOT, 0);
	st_heading(w, 0, ny, "NugLaunch");
	st_action(w, 0, ny + rh + 2, "Reset NugLaunch", s->held == H_NLRESET, H_NLRESET);
	text(x0, y0 + st_desk_nl_msg_y(), s->msg, BLACK);
}

static void st_paint(struct win *w, struct rect r)
{
	struct settings *s = w->data;
	int i, x0 = w->x, y0 = w->y;
	const char *name;

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	s->nhits = 0;
	for (i = 0; i < NPG; i++) {
		int y = ST_ITEM_Y0 + i * ST_ITEM_H;

		if (i == s->page) {
			fill(x0 + 4, y0 + y, x0 + ST_SIDE_W - 4, y0 + y + ST_ITEM_H - 2, BLACK);
			text(x0 + 12, y0 + y + 3, st_page_name(i), WHITE);
		} else {
			text(x0 + 12, y0 + y + 3, st_page_name(i), BLACK);
		}
		st_record(s, 0, y, ST_SIDE_W, y + ST_ITEM_H, SH_PAGE, i);
	}
	fill(x0 + ST_SIDE_W, y0, x0 + ST_SIDE_W + 1, y0 + ST_H, BLACK);
	name = st_page_name(s->page);
	text(x0 + ST_CX, y0 + 8, name, BLACK);
	text(x0 + ST_CX + 1, y0 + 8, name, BLACK);
	fill(x0 + ST_CX, y0 + 24, x0 + ST_W - 12, y0 + 25, BLACK);
	switch (s->page) {
	case PG_TIME: st_draw_time(w); break;
	case PG_SOUND: st_draw_sound(w); break;
	case PG_SAVER: st_draw_saver(w); break;
	case PG_MOUSE: st_draw_mouse(w); break;
	case PG_DOCK: st_draw_dock(w); break;
	default: st_draw_desk(w); break;
	}
	st_draw_btn(w, 0, s->held == H_CANCEL);
	st_draw_btn(w, 1, s->held == H_OK);
}

/*
 * Compose the whole pane off screen (when there's RAM) and put only the
 * rect asked for on the screen: a click never shows a white wipe first.
 * Without the buffer, draw straight into r as before.
 */
static void st_draw(struct win *w, struct rect r)
{
	struct rect wr = r_and(R(w->x, w->y, w->x + ST_W, w->y + ST_H), R(0, 0, SW, SH));
	struct rect out = r_and(r, wr);

	if (fb == scr_fb && stride == STRIDE && !r_empty(out)) {
		if (!st_back)
			st_back = malloc((size_t)STRIDE * SH);
		if (st_back) {
			struct rect oc = clip;
			u8 *ofb = fb;
			int ostr = stride, osw = surf_w;

			fb = st_back;
			stride = STRIDE;
			surf_w = SW;
			clip = wr;
			st_paint(w, wr);
			fb = ofb;
			stride = ostr;
			surf_w = osw;
			clip = oc;
			pic_put(st_back, STRIDE, 0, 0, out);
			return;
		}
	}
	st_paint(w, r);
}

static void st_rdraw(struct win *w, int x0, int y0, int x1, int y1)
{
	if (st_win)
		win_redraw_r(w, R(x0, y0, x1, y1));
}

static void st_rdraw_content(struct win *w, int y0, int y1)
{
	st_rdraw(w, ST_CX, y0, ST_W, y1);
}

static void st_rdraw_page(struct win *w, int i)
{
	st_rdraw(w, 0, ST_ITEM_Y0 + i * ST_ITEM_H, ST_SIDE_W,
		 ST_ITEM_Y0 + (i + 1) * ST_ITEM_H);
}

static void st_rdraw_btn(struct win *w, int which)
{
	int x = which ? ST_OK_X : ST_CANCEL_X;

	st_rdraw(w, x - 4, ST_BTN_Y - 4, x + ST_BTN_W + 4, ST_BTN_Y + ST_BTN_H + 4);
}

static void st_rdraw_held(struct win *w, struct settings *s)
{
	st_rdraw(w, s->held_x0 - 4, s->held_y0 - 4, s->held_x1 + 4, s->held_y1 + 4);
}

static void st_rdraw_spin(struct win *w, int id)
{
	int fx = id == NF_WAIT ? 40 : 126;
	int fy = id == NF_WAIT ? SV_WAIT_Y : SV_PAR_Y + (id - NF_PARAM) * SV_PAR_DY;

	st_rdraw(w, ST_CX + fx - 2, fy - 2, ST_CX + fx + SP_W + 2 * SP_B + 3, fy + SP_H + 2);
}

static void st_rdraw_clock(struct win *w)
{
	st_rdraw(w, ST_CX - 4, ROW1 - 6, ST_CX + AX + 24, ROW2 + font_h + 6);
}

static void st_rdraw_msg(struct win *w)
{
	st_rdraw(w, ST_CX - 2, MSG_Y - 2, ST_W, MSG_Y + font_h + 4);
}

static void st_rdraw_zbox(struct win *w)
{
	st_rdraw(w, ST_CX + PX - 5, ROWZ - 4, ST_CX + PX - 4 + ZW + 1,
		 ROWZ + font_h + 4);
}

static void st_rdraw_zlist(struct win *w)
{
	st_rdraw(w, ST_CX + ZL_X - 1, ZL_Y - 1, ST_CX + ZL_X + ZW + 3,
		 ZL_Y + ZL_H + 3);
}

static void st_rdraw_check(struct win *w)
{
	st_rdraw(w, ST_CX - 4, ROWA - 3,
		 ST_CX + 22 + str_w("Set the clock from the Internet"), ROWA + font_h + 5);
}

static void st_rdraw_saverlist(struct win *w)
{
	st_rdraw(w, ST_CX - 1, SV_LIST_Y - 1, ST_CX + SV_LIST_W + 2,
		 SV_LIST_Y + SV_LIST_H + 2);
}

static void st_rdraw_savercfg(struct win *w)
{
	st_rdraw(w, ST_CX - 2, SV_SET_Y - 2, ST_W, ST_BTN_Y - 2);
}

static void st_rdraw_mouse_row(struct win *w, int i)
{
	int rh = st_row_h();
	int y = 32 + rh + i * rh;

	st_rdraw(w, ST_CX - 4, y - 1, ST_W, y + rh + 1);
}

static void st_rdraw_autoboot(struct win *w)
{
	int y = st_desk_auto_y();

	st_rdraw(w, ST_CX - 4, y - 2, ST_W, y + st_row_h() + 2);
}

static void st_rdraw_desk_nlmsg(struct win *w)
{
	int y = st_desk_nl_msg_y();

	st_rdraw(w, ST_CX - 2, y - 2, ST_W, y + font_h + 4);
}

static void st_rdraw_snd_row(struct win *w, int y)
{
	st_rdraw(w, ST_CX - 2, y - 6, ST_W, y + font_h + 6);
}

static void st_step(struct settings *s, int d)
{
	struct date *t = &s->t;

	if (s->sel < 0)
		s->sel = P_HOUR;
	switch (s->sel) {
	case P_MON: t->mon = (t->mon + 12 + d) % 12; break;
	case P_DAY: t->mday = (t->mday - 1 + mdays[t->mon] + d) % mdays[t->mon] + 1; break;
	case P_YEAR: t->year += d; if (t->year < 1970) t->year = 1970; break;
	case P_HOUR: t->hour = (t->hour / 12) * 12 + (t->hour % 12 + 12 + d) % 12; break;
	case P_MIN: t->min = (t->min + 60 + d) % 60; break;
	default: t->hour = (t->hour + 12) % 24;
	}
	if (t->mday > mdays[t->mon])
		t->mday = mdays[t->mon];
	s->edited = 1;
	s->typed = 0;
	s->msg[0] = 0;
}

static void st_digit(struct settings *s, int c)
{
	struct date *t = &s->t;
	int v, lo, hi;

	if (s->sel < 0 || s->sel == P_AMPM)
		return;
	switch (s->sel) {
	case P_MON: v = t->mon + 1; lo = 1; hi = 12; break;
	case P_DAY: v = t->mday; lo = 1; hi = 31; break;
	case P_YEAR: v = t->year; lo = 1970; hi = 2100; break;
	case P_HOUR: v = t->hour % 12 ? t->hour % 12 : 12; lo = 1; hi = 12; break;
	default: v = t->min; lo = 0; hi = 59;
	}
	v = s->typed ? (s->sel == P_YEAR ? (v * 10 + c) % 10000 : (v % 10) * 10 + c) : c;
	s->typed = 1;
	if (!(s->sel == P_YEAR && v < 1000) && (v < lo || v > hi))
		v = c >= lo ? c : lo;
	switch (s->sel) {
	case P_MON: t->mon = v - 1; break;
	case P_DAY: t->mday = v; break;
	case P_YEAR: if (v >= lo) t->year = v; break;
	case P_HOUR: t->hour = (t->hour >= 12 ? 12 : 0) + v % 12; break;
	default: t->min = v;
	}
	s->edited = 1;
	s->msg[0] = 0;
}

static void st_set_clock(struct settings *s)
{
	char b[16], *p = put_num(b, secs_of(&s->t), 0);
	int fd = open("/proc/macplus_rtc", O_WRONLY);

	*p++ = '\n';
	if (fd < 0 || write(fd, b, p - b) != p - b)
		strcpy(s->msg, "The clock couldn't be set.");
	else {
		strcpy(s->msg, "The clock is set.");
		s->edited = 0;
		s->sel = -1;
		clock_text[0] = 0;	/* (the menu bar's, again) */
	}
	if (fd >= 0)
		close(fd);
}

static int st_num(const char **p)
{
	int v = -1;

	while (**p == ' ')
		(*p)++;
	while (**p >= '0' && **p <= '9')
		v = (v < 0 ? 0 : v * 10) + *(*p)++ - '0';
	return v;
}

static int st_commit(struct settings *s)
{
	const char *p = s->ebuf;
	int a, b, c;

	if (s->editing == 1) {
		a = st_num(&p);
		if (*p == '/' || *p == '-' || *p == '.')
			p++;
		b = st_num(&p);
		if (*p == '/' || *p == '-' || *p == '.')
			p++;
		c = st_num(&p);
		if (c >= 0 && c < 100)
			c += 2000;
		if (a < 1 || a > 12 || b < 1 || b > mdays[a - 1] || c < 1970 || c > 2100) {
			strcpy(s->msg, "A date as 11/28/2026, please.");
			return 0;
		}
		s->t.mon = a - 1;
		s->t.mday = b;
		s->t.year = c;
	} else {
		a = st_num(&p);
		if (*p == ':' || *p == '.')
			p++;
		b = st_num(&p);
		while (*p == ' ')
			p++;
		c = (*p | 0x20) == 'a' ? 1 : (*p | 0x20) == 'p' ? 2 : 0;
		if (b < 0)
			b = 0;
		if (a < 0 || b > 59 || (c && (a < 1 || a > 12)) || (!c && a > 23)) {
			strcpy(s->msg, "A time as 10:29 PM, or 22:29, please.");
			return 0;
		}
		s->t.hour = c ? a % 12 + (c == 2 ? 12 : 0) : a;
		s->t.min = b;
	}
	s->edited = 1;
	s->msg[0] = 0;
	return 1;
}

static void st_begin_edit(struct settings *s, int row)
{
	char p[8], *q;

	s->editing = row;
	s->sel = -1;
	if (row == 1) {
		q = put_num(s->ebuf, s->t.mon + 1, 0);
		*q++ = '/';
		q = put_num(q, s->t.mday, 0);
		*q++ = '/';
		put_num(q, s->t.year, 0);
	} else {
		st_part(s, P_HOUR, p);
		q = put_str(s->ebuf, p);
		*q++ = ':';
		*q++ = '0' + s->t.min / 10;
		*q++ = '0' + s->t.min % 10;
		put_str(q, s->t.hour < 12 ? " AM" : " PM");
	}
	s->edited = 1;
	s->msg[0] = 0;
}

static int st_in(int x, int y, int bx, int by, int bw, int bh)
{
	return x >= bx && x < bx + bw && y >= by && y < by + bh;
}

static int st_spin_parse(const char *p)
{
	int v = 0;

	while (*p >= '0' && *p <= '9')
		v = v * 10 + *p++ - '0';
	return v;
}

static void st_num_begin(struct settings *s, int id)
{
	s->num_edit = id;
	s->num_fresh = 1;
	put_num(s->ebuf, (unsigned long)st_spin_get(s, id), 0);
}

static void st_num_commit(struct settings *s)
{
	if (s->num_edit == NF_NONE)
		return;
	if (s->ebuf[0])
		st_spin_set(s, s->num_edit, st_spin_parse(s->ebuf));
	s->num_edit = NF_NONE;
	s->num_fresh = 0;
}

static void st_spin_show(struct settings *s)
{
	if (s->num_edit != NF_NONE) {
		put_num(s->ebuf, (unsigned long)st_spin_get(s, s->num_edit), 0);
		s->num_fresh = 1;
	}
}

static void wallpaper(void);
static void network(void);

static void st_rdraw_clock_msg(struct win *w)
{
	st_rdraw_clock(w);
	st_rdraw_msg(w);
}

static void st_apply(struct win *w)
{
	struct settings *s = w->data;
	int i, j;

	if (s->editing && !st_commit(s)) {
		st_rdraw_clock_msg(w);
		return;
	}
	st_num_commit(s);
	if (s->edited) {		/* (Set Clock's: the date and time changed) */
		st_set_clock(s);
		if (s->edited) {
			st_rdraw_clock_msg(w);
			return;
		}
	}
#ifdef SND_PANEL
	if (s->vol_pick != snd_vol) {
		snd_set_vol(s->vol_pick);
		vol_tick();
	}
	if (s->alert_pick != snd_alert)
		snd_alert = s->alert_pick;
	if (s->tz_pick != tz_zone)
		tz_set(s->tz_pick);
	if (s->tz_auto_pick != tz_auto) {
		tz_auto = s->tz_auto_pick;
		if (tz_auto && net_up()) {
			sntp_next = 0;
			sntp_start();
		}
	}
#endif
	saver_secs = s->wait_pick * 60;
	for (i = 0; i < NSAVER; i++)
		for (j = 0; j < saver_nparams(i); j++)
			saver_cfg[i][j] = saver_clamp(i, j, s->cfg_pick[i][j]);
	if (s->saver_kind_pick != saver_kind)
		saver_kind = s->saver_kind_pick;
	if (s->mouse_pick != mouse_speed) {
		mouse_speed = s->mouse_pick;
		mouse_speed_apply();
	}
	autoboot = s->autoboot_pick ? 1 : 0;
	dock_autohide = s->dock_auto_pick;
	dock_peek = s->dock_peek_pick;
	dock_modifier = s->dock_mod_pick;
	dbl_action = s->dbl_pick;
	if (!dock_autohide)
		dock_shown = 1;
	dock_dirty = 1;
	dock_changed();
	if (dock_autohide && dock_shown && !r_in(dock_full_rect(), mx, my))
		dock_hide();
	saver_touch();
	prefs_save();
	win_close(w);
}

static void st_click(struct win *w, int x, int y, int dbl)
{
	struct settings *s = w->data;
	int i, lx = x - ST_CX;

#ifdef SND_PANEL
	if (s->page == PG_TIME && s->zopen) {	/* the zones' list: a zone, its scroll bar */
		int sx = ZL_X + ZW - ZL_SB, track = ZL_H - 2 * ZL_SB, th = track * ZL_N / NTZ;
		int ty = ZL_Y + ZL_SB + (track - th) * s->ztop / (NTZ - ZL_N);

		if (st_in(lx, y, ZL_X, ZL_Y, ZW - ZL_SB, ZL_H)) {
			int k = (y - ZL_Y - 1) / ZL_RH;

			if (k >= 0 && k < ZL_N) {
				int z = s->ztop + k;

				if (z < NTZ) {
					s->tz_pick = z;
					s->zsel = z;
					s->msg[0] = 0;
				}
			}
			s->zopen = 0;
		} else if (st_in(lx, y, sx, ZL_Y, ZL_SB, ZL_H)) {
			s->ztop += y < ZL_Y + ZL_SB ? -1 : y >= ZL_Y + ZL_H - ZL_SB ? 1 :
				   y < ty ? -ZL_N : y >= ty + th ? ZL_N : 0;
			s->ztop = s->ztop < 0 ? 0 : s->ztop > NTZ - ZL_N ? NTZ - ZL_N : s->ztop;
		} else
			s->zopen = 0;		/* (a click elsewhere: only shut) */
		st_rdraw_zlist(w);
		st_rdraw_zbox(w);
		if (!s->zopen)
			st_rdraw_msg(w);
		return;
	}
#endif
	if (y >= ST_BTN_Y && y < ST_BTN_Y + ST_BTN_H) {
		if (x >= ST_CANCEL_X && x < ST_CANCEL_X + ST_BTN_W) {
			s->held = H_CANCEL;
			s->held_x0 = ST_CANCEL_X, s->held_y0 = ST_BTN_Y;
			s->held_x1 = ST_CANCEL_X + ST_BTN_W, s->held_y1 = ST_BTN_Y + ST_BTN_H;
			st_rdraw_btn(w, 0);
			return;
		}
		if (x >= ST_OK_X && x < ST_OK_X + ST_BTN_W) {
			s->held = H_OK;
			s->held_x0 = ST_OK_X, s->held_y0 = ST_BTN_Y;
			s->held_x1 = ST_OK_X + ST_BTN_W, s->held_y1 = ST_BTN_Y + ST_BTN_H;
			st_rdraw_btn(w, 1);
			return;
		}
	}
	if (s->page == PG_SAVER &&
	    st_in(lx, y, 0, SV_LIST_Y, SV_LIST_W, SV_LIST_H)) {
		int top = s->list_top, n = NSAVER, vis = SV_LIST_N;
		int sbx = SV_LIST_W - SV_SB, oldk = s->saver_kind_pick;
		int oldnum = s->num_edit;

		if (s->editing && !st_commit(s)) {
			st_rdraw_clock_msg(w);
			return;
		}
		s->editing = 0;
		st_num_commit(s);
		if (oldnum != NF_NONE)
			st_rdraw_spin(w, oldnum);
		if (lx >= sbx) {
			if (n > vis) {
				if (y < SV_LIST_Y + SV_SB)
					top--;
				else if (y >= SV_LIST_Y + SV_LIST_H - SV_SB)
					top++;
				else {
					int track = SV_LIST_H - 2 * SV_SB;
					int th = track * vis / n;
					int ty;

					if (th < 4)
						th = 4;
					ty = SV_LIST_Y + SV_SB +
					     (track - th) * top / (n - vis);
					if (y < ty)
						top -= vis;
					else if (y >= ty + th)
						top += vis;
				}
				if (top > n - vis)
					top = n - vis;
				if (top < 0)
					top = 0;
				s->list_top = top;
			}
		} else {
			int k = (y - (SV_LIST_Y + 2)) / SV_LIST_RH;

			if (k >= 0 && k < vis && top + k < n) {
				s->saver_kind_pick = top + k;
				s->msg[0] = 0;
			}
		}
		st_rdraw_saverlist(w);
		if (oldk != s->saver_kind_pick)
			st_rdraw_savercfg(w);
		return;
	}
	for (i = 0; i < s->nhits; i++) {
		struct st_hit *h = &s->hits[i];
		int oldnum;

		if (!st_in(x, y, h->x0, h->y0, h->x1 - h->x0, h->y1 - h->y0))
			continue;
		if (h->kind == SH_FIELD) {
			if (s->editing && !st_commit(s)) {
				st_rdraw_clock_msg(w);
				return;
			}
			s->editing = 0;
			if (s->num_edit != h->val) {
				oldnum = s->num_edit;
				st_num_commit(s);
				if (oldnum != NF_NONE)
					st_rdraw_spin(w, oldnum);
				st_num_begin(s, h->val);
				st_rdraw_spin(w, h->val);
			}
			return;
		}
		if (s->editing && !st_commit(s)) {
			st_rdraw_clock_msg(w);
			return;
		}
		s->editing = 0;
		oldnum = s->num_edit;
		st_num_commit(s);
		if (oldnum != NF_NONE && h->kind != SH_PAGE)
			st_rdraw_spin(w, oldnum);
		if (h->kind == SH_SPUP || h->kind == SH_SPDN) {
			st_spin_set(s, h->val, st_spin_get(s, h->val) +
				    (h->kind == SH_SPUP ? 1 : -1));
			st_rdraw_spin(w, h->val);
			return;
		}
		if (h->kind == SH_ACT) {
			s->held = h->val;
			s->held_x0 = h->x0, s->held_y0 = h->y0;
			s->held_x1 = h->x1, s->held_y1 = h->y1;
			st_rdraw_held(w, s);
			return;
		}
		switch (h->kind) {
		case SH_PAGE:
			if (h->val >= 0 && h->val < NPG && h->val != s->page) {
				int old = s->page;

				s->page = h->val;
				s->zopen = 0;
				s->msg[0] = 0;
				st_rdraw_page(w, old);
				st_rdraw_page(w, h->val);
				st_rdraw_content(w, 0, ST_H);
			}
			break;
		case SH_MSPEED:
			if (h->val >= 0 && h->val < NMOUSE && h->val != s->mouse_pick) {
				int old = s->mouse_pick;

				s->mouse_pick = h->val;
				st_rdraw_mouse_row(w, old);
				st_rdraw_mouse_row(w, h->val);
			}
			break;
		case SH_AUTOBOOT:
			s->autoboot_pick = !s->autoboot_pick;
			st_rdraw_autoboot(w);
			break;
		case SH_DOCKAUTO:
			s->dock_auto_pick = !s->dock_auto_pick;
			st_rdraw(w, ST_CX - 4, st_dock_auto_y() - 2, ST_W,
				 st_dock_auto_y() + st_row_h() + 2);
			break;
		case SH_DOCKPEEK:
			s->dock_peek_pick = !s->dock_peek_pick;
			st_rdraw(w, ST_CX - 4, st_dock_peek_y() - 2, ST_W,
				 st_dock_peek_y() + st_row_h() + 2);
			break;
		case SH_DBL:
			if (h->val >= DBL_MAX && h->val <= DBL_SHADE && h->val != s->dbl_pick) {
				s->dbl_pick = h->val;
				st_rdraw(w, ST_CX - 4, st_dock_dbl_y() - 1, ST_W,
					 st_dock_dbl_y() + st_row_h() + 1);
			}
			break;
		case SH_DOCKMOD:
			if (h->val >= DOCK_MOD_NONE && h->val <= DOCK_MOD_SHIFT &&
			    h->val != s->dock_mod_pick) {
				s->dock_mod_pick = h->val;
				st_rdraw(w, ST_CX - 4, st_dock_mod_y() - 1, ST_W,
					 st_dock_mod_y() + st_row_h() + 1);
			}
			break;
		}
		return;
	}
	if (s->page == PG_TIME) {
		int row = st_in(lx, y, PX - 4, ROW1 - 3, AX - PX - 8, font_h + 6) ? 1 :
			  st_in(lx, y, PX - 4, ROW2 - 3, AX - PX - 8, font_h + 6) ? 2 : 0;

		/* a double-click on the date or the time: typed */
		if (row && !s->editing && row == s->last_row && now_ms() - s->last_click < 500) {
			st_begin_edit(s, row);
			s->last_row = 0;
			st_rdraw_clock_msg(w);
			return;
		}
		s->last_row = row;
		s->last_click = now_ms();
#ifdef SND_PANEL
		if (st_in(lx, y, PX - 4, ROWZ - 3, ZW, font_h + 6)) {
			s->zopen = 1;
			s->zsel = s->tz_pick;
			s->ztop = s->tz_pick - ZL_N / 2;
			s->ztop = s->ztop < 0 ? 0 : s->ztop > NTZ - ZL_N ? NTZ - ZL_N : s->ztop;
			st_rdraw_zlist(w);
			return;
		}
		if (st_in(lx, y, 0, ROWA - 2, 18 + str_w("Set the clock from the Internet"),
			  font_h + 4)) {
			s->tz_auto_pick = !s->tz_auto_pick;
			s->msg[0] = 0;
			st_rdraw_check(w);
			st_rdraw_msg(w);
			return;
		}
#endif
		if (st_in(lx, y, AX, ROW1 - 4, 20, 21)) {
			s->held = H_UP;
			s->held_x0 = ST_CX + AX, s->held_y0 = ROW1 - 4;
			s->held_x1 = ST_CX + AX + 20, s->held_y1 = ROW1 - 4 + 21;
		} else if (st_in(lx, y, AX, ROW1 + 19, 20, 21)) {
			s->held = H_DOWN;
			s->held_x0 = ST_CX + AX, s->held_y0 = ROW1 + 19;
			s->held_x1 = ST_CX + AX + 20, s->held_y1 = ROW1 + 19 + 21;
		}
		if (s->editing && !(s->held < 0 && row == s->editing)) {
			if (st_commit(s))	/* (a click elsewhere: what's typed is taken) */
				s->editing = 0;
			else {
				st_rdraw_clock_msg(w);
				return;
			}
		}
		if (s->held < 0)
			for (i = 0; i < NP; i++)
				if (st_in(x, y, s->px[i], (i < P_HOUR ? ROW1 : ROW2) - 1,
					  s->pw[i], font_h + 2)) {
					s->sel = i;
					s->typed = 0;
					s->edited = 1;
				}
		st_rdraw_clock_msg(w);
		return;
	}
#ifdef SND_PANEL
	if (s->page == PG_SOUND) {
		if (st_in(lx, y, SX - 2, SND_ROW3 - 4, 30, font_h + 8) ||
		    st_in(lx, y, VX - 3, SND_ROW3 - 4, 7 * 20, font_h + 8)) {
			int v = lx < VX - 3 ? 0 : (lx - (VX - 3)) / 20 + 1;	/* Off, or a bar */

			if (v > 7)
				v = 7;
			s->vol_pick = v;
			st_rdraw_snd_row(w, SND_ROW3);
			return;
		}
		if (st_in(lx, y, SX - 2, SND_ROW4 - 3, AW, font_h + 6)) {
			s->alert_pick = (s->alert_pick + 1) % NALERT;	/* the next sound, heard */
			alert_play(s->alert_pick);
			st_rdraw_snd_row(w, SND_ROW4);
			return;
		}
	}
#endif
	if (s->num_edit != NF_NONE) {
		int id = s->num_edit;

		st_num_commit(s);
		st_rdraw_spin(w, id);
	}
}

static void st_up(struct win *w, int x, int y)
{
	struct settings *s = w->data;
	int b = s->held;

	if (b < 0)
		return;
	s->held = H_NONE;
	x -= w->x;
	y -= w->y;
	if (b == H_CANCEL) {
		if (st_in(x, y, s->held_x0, s->held_y0, s->held_x1 - s->held_x0,
			  s->held_y1 - s->held_y0)) {
			win_close(w);
			return;
		}
		st_rdraw_btn(w, 0);
		return;
	}
	if (b == H_OK) {
		if (st_in(x, y, s->held_x0, s->held_y0, s->held_x1 - s->held_x0,
			  s->held_y1 - s->held_y0)) {
			st_apply(w);
			if (st_win)
				st_rdraw_btn(w, 1);
			return;
		}
		st_rdraw_btn(w, 1);
		return;
	}
	if (st_in(x, y, s->held_x0, s->held_y0, s->held_x1 - s->held_x0,
		  s->held_y1 - s->held_y0)) {
		if (b == H_SET)
			st_set_clock(s);
		else if (b == H_UP)
			st_step(s, 1);
		else if (b == H_DOWN)
			st_step(s, -1);
		else if (b == H_WALL)
			wallpaper();
		else if (b == H_NET)
			network();
		else if (b == H_PREVIEW)
			saver_start_preview(s->saver_kind_pick,
					    s->cfg_pick[s->saver_kind_pick]);
		else if (b == H_NLRESET) {
			nuglaunch_reset();
			strcpy(s->msg, "NugLaunch preferences reset.");
		}
	}
	if (st_win) {
		if (b == H_UP || b == H_DOWN) {
			st_rdraw_clock(w);
			st_rdraw_msg(w);
		} else {
			st_rdraw_held(w, s);
			if (b == H_SET)
				st_rdraw_msg(w);
			else if (b == H_NLRESET)
				st_rdraw_desk_nlmsg(w);
		}
	}
}

static void st_key(struct win *w, const char *k, int n)
{
	struct settings *s = w->data;
	int ch = (u8)k[0];

	if (n == 3 && k[0] == 033 && k[1] == '[')
		ch = k[2] == 'A' ? 1001 : k[2] == 'B' ? 1002 : k[2] == 'C' ? 1003 : k[2] == 'D' ? 1004 : 0;
	else if (n != 1)
		return;
	if (ch == 'W' - '@' || ch == 'Q' - '@') {
		win_close(w);
		return;
	}
	if (s->num_edit != NF_NONE) {
		int id = s->num_edit, l = strlen(s->ebuf);

		if (ch == 033) {
			s->num_edit = NF_NONE;
			s->num_fresh = 0;
		} else if (ch == '\r' || ch == '\n' || ch == '\t') {
			st_num_commit(s);
		} else if (ch == 1001 || ch == 1002) {
			st_spin_set(s, id, st_spin_get(s, id) + (ch == 1001 ? 1 : -1));
			st_spin_show(s);
		} else if (ch == 8 || ch == 127) {
			if (s->num_fresh) {
				s->ebuf[0] = 0;
				s->num_fresh = 0;
			} else if (l)
				s->ebuf[l - 1] = 0;
		} else if (ch >= '0' && ch <= '9') {
			if (s->num_fresh) {
				s->ebuf[0] = 0;
				s->num_fresh = 0;
				l = 0;
			}
			if (l < (int)sizeof(s->ebuf) - 1) {
				s->ebuf[l] = ch;
				s->ebuf[l + 1] = 0;
			}
		}
		st_rdraw_spin(w, id);
		return;
	}
	if (s->page != PG_TIME) {
		if (ch == 033)
			win_close(w);
		return;
	}
	if (s->editing && !(ch > 0 && ch < 32 && ch != '\r' && ch != '\n' && ch != '\t' && ch != 8 &&
			    ch != 27)) {
		int l = strlen(s->ebuf);

		if (ch == '\r' || ch == '\n') {
			if (st_commit(s))
				s->editing = 0;
		} else if (ch == '\t') {
			if (st_commit(s))
				st_begin_edit(s, 3 - s->editing);
		} else if (ch == 033) {
			s->editing = 0;
			s->msg[0] = 0;
		} else if ((ch == 8 || ch == 127) && l)
			s->ebuf[l - 1] = 0;
		else if (ch >= ' ' && ch < 127 && l < (int)sizeof(s->ebuf) - 1) {
			s->ebuf[l] = ch;
			s->ebuf[l + 1] = 0;
		}
		st_rdraw_clock_msg(w);
		return;
	}
#ifdef SND_PANEL
	if (s->zopen) {				/* the zones' list: Up, Down, Return, Escape */
		if (ch == 1001 || ch == 1002) {
			s->zsel += ch == 1001 ? -1 : 1;
			s->zsel = s->zsel < 0 ? 0 : s->zsel >= NTZ ? NTZ - 1 : s->zsel;
			if (s->zsel < s->ztop)
				s->ztop = s->zsel;
			if (s->zsel >= s->ztop + ZL_N)
				s->ztop = s->zsel - ZL_N + 1;
		} else if (ch == '\r' || ch == '\n') {
			s->tz_pick = s->zsel;
			s->zopen = 0;
		} else if (ch == 033)
			s->zopen = 0;
		else
			return;
		st_rdraw_zlist(w);
		st_rdraw_zbox(w);
		return;
	}
#endif
	if (ch == '\r' || ch == '\n')
		st_set_clock(s);
	else if ((ch == '\t' && !(shift_state() & 1)) || ch == 1003)
		s->sel = (s->sel + 1) % NP, s->typed = 0;
	else if (ch == '\t' || ch == 1004)	/* (Shift-Tab: back) */
		s->sel = (s->sel + NP - 1) % NP, s->typed = 0;
	else if (ch == 1001)
		st_step(s, 1);
	else if (ch == 1002)
		st_step(s, -1);
	else if (ch == 'a' || ch == 'A' || ch == 'p' || ch == 'P') {
		if ((ch | 0x20) == 'a' ? s->t.hour >= 12 : s->t.hour < 12)
			s->t.hour = (s->t.hour + 12) % 24;
		s->edited = 1;
	} else if (ch >= '0' && ch <= '9')
		st_digit(s, ch - '0');
	else
		return;
	st_rdraw_clock_msg(w);
}

/* following the clock, till something's changed */
static void st_tick(struct win *w)
{
	struct settings *s = w->data;

	if (s->edited || now_ms() - s->at < 5000)
		return;
	s->at = now_ms();
	{
		int m = s->t.min;

		date_of(time(NULL), &s->t);
		if (s->t.min != m && s->page == PG_TIME)
			st_rdraw_clock(w);
	}
}

static void st_close(struct win *w)
{
	free(w->data);
	free(st_back);
	st_back = NULL;
	st_win = NULL;
}

static const struct win_ops st_ops = { st_draw, st_key, st_close, st_click, st_tick, NULL, st_up,
	.app = "Settings" };

#ifdef SND_PANEL
/* (the time server's news, in the Settings window if it's open; its time
 * shown the clock's again) */
static void st_said(const char *m)
{
	struct settings *s;

	if (!st_win)
		return;
	s = st_win->data;
	strcpy(s->msg, m);
	s->edited = 0;
	s->sel = -1;
	date_of(time(NULL), &s->t);
	if (s->page == PG_TIME)
		st_rdraw_clock_msg(st_win);
}
#endif

static void settings(void)
{
	struct settings *s;
	struct win *w;

	if (st_win) {
		win_present(st_win);
		return;
	}
	s = calloc(1, sizeof(*s));
	w = new_win(ST_W, ST_H, "Settings", &st_ops);
	if (!s || !w) {
		free(s);
		free(w);
		return;
	}
	s->sel = -1;
	s->held = H_NONE;
	s->page = PG_TIME;
#ifdef SND_PANEL
	s->vol_pick = snd_vol;
	s->alert_pick = snd_alert;
	s->tz_pick = tz_zone;
	s->tz_auto_pick = tz_auto;
#endif
	s->wait_pick = saver_secs / 60;
	if (s->wait_pick > 1440)
		s->wait_pick = 1440;
	s->saver_kind_pick = saver_kind;
	s->mouse_pick = mouse_speed;
	s->autoboot_pick = autoboot;
	s->dock_auto_pick = dock_autohide;
	s->dock_peek_pick = dock_peek;
	s->dock_mod_pick = dock_modifier;
	s->dbl_pick = dbl_action;
	memcpy(s->cfg_pick, saver_cfg, sizeof(s->cfg_pick));
	s->list_top = saver_kind >= SV_LIST_N ? saver_kind - SV_LIST_N + 1 : 0;
	s->num_edit = NF_NONE;
	date_of(time(NULL), &s->t);
	s->at = now_ms();
	w->data = s;
	st_win = w;
	center_new(w);
	win_add(w);
}

/* ---- Wallpaper: the desktop's pattern (desktop/wallpaper.c's) ---- */

/*
 * A palette of patterns to pick from, the chosen one in fat bits to draw
 * in (a click turns a pixel over, a drag paints), and a preview; Set
 * Desktop puts it on the desktop now, Save keeps it on a Mac disk
 * ("NugPrefs:Desktop"), and it comes back whenever that disk is put in.
 */
#define WP_W	392
#define WP_H	262
#define WFX	16
#define WFY	34
#define WC	11
#define WPVX	(WFX + 8 * WC + 16)
#define WPVY	WFY
#define WPVW	(WP_W - 16 - WPVX)
#define WPVH	(8 * WC + 1)
#define WSY	(WFY + WPVH + 14)
#define WSW	20
#define WSG	3
#define WSN	16
#define WSX	((WP_W - WSN * (WSW + WSG) + WSG) / 2)
#define WMY	(WSY + 2 * (WSW + WSG) + 6)
#define WBW_SAVE	96
#define WBW_SET	112
#define WBTN_H	20
#define WBTN_Y	(WP_H - 32)

static const u8 pats[][8] = {
	{ 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 },
	{ 0x88, 0x22, 0x88, 0x22, 0x88, 0x22, 0x88, 0x22 },
	{ 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD },
	{ 0x80, 0x00, 0x08, 0x00, 0x80, 0x00, 0x08, 0x00 },
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
	{ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
	{ 0xFF, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00 },
	{ 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88 },
	{ 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80 },
	{ 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01 },
	{ 0x03, 0x06, 0x0C, 0x18, 0x30, 0x60, 0xC0, 0x81 },
	{ 0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81 },
	{ 0xFF, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	{ 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
	{ 0xF0, 0xF0, 0xF0, 0xF0, 0x0F, 0x0F, 0x0F, 0x0F },
	{ 0xCC, 0xCC, 0x33, 0x33, 0xCC, 0xCC, 0x33, 0x33 },
	{ 0xFF, 0x80, 0x80, 0x80, 0xFF, 0x08, 0x08, 0x08 },
	{ 0x10, 0x28, 0x44, 0x82, 0x44, 0x28, 0x10, 0x00 },
	{ 0x3C, 0x42, 0x81, 0x81, 0x81, 0x81, 0x42, 0x3C },
	{ 0x00, 0x00, 0x18, 0x3C, 0x3C, 0x18, 0x00, 0x00 },
	{ 0x00, 0x81, 0x42, 0x24, 0x18, 0x00, 0x00, 0x00 },
	{ 0x00, 0x30, 0x48, 0x84, 0x03, 0x00, 0x00, 0x00 },
	{ 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00 },
	{ 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC },
	{ 0xFE, 0xFE, 0xFE, 0xFE, 0xFE, 0xFE, 0xFE, 0x00 },
	{ 0x22, 0x00, 0x88, 0x00, 0x22, 0x00, 0x88, 0x00 },
	{ 0x66, 0xFF, 0xFF, 0x7E, 0x3C, 0x18, 0x00, 0x00 },
	{ 0x10, 0x10, 0xFE, 0x38, 0x6C, 0x00, 0x00, 0x00 },
	{ 0x00, 0x1C, 0x3E, 0x7F, 0x3E, 0x1C, 0x00, 0x00 },
	{ 0x18, 0x18, 0xFF, 0x18, 0x18, 0x18, 0x00, 0x00 },
	{ 0xF0, 0x88, 0x88, 0xF0, 0x0F, 0x11, 0x11, 0x0F },
	{ 0xAA, 0x00, 0xAA, 0x00, 0xAA, 0x00, 0xAA, 0x00 },
};
#define NPAT	(int)(sizeof(pats) / sizeof(pats[0]))

#ifdef WALLPICS
/*
 * Or a picture: the disk's Wallpapers folder's MacPaint documents in a list,
 * the one chosen a third its size beside it.
 */
#define WPN	32		/* pictures listed, at most */
#define WLX	16		/* the list */
#define WLY	34
#define WLW	160
#define WLR	16		/* (a row) */
#define WLN	9		/* (rows shown) */
#define WLH	(WLN * WLR + 2)
#define WSB	13		/* (its scroll strip: more than WLN) */
#define WTX	(WP_W - 16 - TH_W - 2)
#define WTY	34
#endif

struct wallp {
	int held, sel, paint;
	u8 pat[8];
	char msg[96];
	char drive;			/* (saving: to which floppy) */
#ifdef WALLPICS
	int mode;			/* 0 a pattern, 1 a picture */
	int listed;			/* (the pictures: 1 asked for, 2 listed) */
	int n, cur, top, want;		/* (cur: the one chosen, -1 none; top: the first
					 * shown; want: its read's number, the latest's) */
	char names[WPN][32];
	long sizes[WPN];		/* (each one's file's: its preview at its end) */
	u8 *img;			/* cur's picture, once read (img_ok) */
	int img_ok, th_ok;		/* (th_ok: its preview's in thumb) */
	int then;			/* (read for Set Desktop: 1, Save: 2) */
	u16 thumb[TH_H * TH_WW];	/* (and a third its size, shown) */
#endif
};

static struct win *wp_win;

static int wp_bx(int i) { return i ? WP_W - 16 - WBW_SET : 16; }
static int wp_bw(int i) { return i ? WBW_SET : WBW_SAVE; }

/*
 * A part of it drawn again, not all of it (each click, each message, the
 * button pressed and let go: the whole window, three or four times over,
 * slow to watch on the Plus). In the window's own coordinates.
 */
static void wp_part(struct win *w, int x0, int y0, int x1, int y1)
{
	if (!quiet() && !w->tile && !w->shaded)
		repaint(R(w->x + x0, w->y + y0, w->x + x1, w->y + y1));
}

static void wp_btn_part(struct win *w, int i)
{
	wp_part(w, wp_bx(i) - 3, WBTN_Y - 3, wp_bx(i) + wp_bw(i) + 3, WBTN_Y + WBTN_H + 3);
}

static void wp_msg_part(struct win *w)
{
	wp_part(w, 0, WMY - 1, w->w, WMY + font_h + 1);
}

static void wp_pat_part(struct win *w)		/* the fat bits and the preview */
{
	wp_part(w, WFX, WFY, WPVX + WPVW, WFY + WPVH);
}

static void wp_pal_part(struct win *w)		/* the swatches */
{
	wp_part(w, WSX - 2, WSY - 2, WSX + WSN * (WSW + WSG) + 2, WSY + 2 * (WSW + WSG) + 2);
}

#ifdef WALLPICS
static void wp_pics_draw(struct win *w, struct wallp *p)
{
	int x0 = w->x, y0 = w->y, i, more = p->n > WLN, lw = WLW - (more ? WSB : 0);

	rect(x0 + WLX, y0 + WLY, WLW, WLH, BLACK);
	for (i = 0; i < WLN && p->top + i < p->n; i++) {
		int k = p->top + i, y = y0 + WLY + 1 + i * WLR, on = k == p->cur, n;
		const char *nm = p->names[k];

		for (n = strlen(nm); n > 1 && text_w(nm, n) > lw - 10; n--)
			;
		if (on)
			fill(x0 + WLX + 1, y, x0 + WLX + lw - (more ? 0 : 1), y + WLR, BLACK);
		{
			char l[32];

			memcpy(l, nm, n);
			l[n] = 0;
			text(x0 + WLX + 5, y + (WLR - font_h) / 2, l, on ? WHITE : BLACK);
		}
	}
	if (more) {			/* (its scroll strip: up, down) */
		int sx = x0 + WLX + WLW - WSB, sy = y0 + WLY, r;

		fill(sx, sy, sx + 1, sy + WLH, BLACK);
		fill(sx, sy + WLH / 2, sx + WSB, sy + WLH / 2 + 1, BLACK);
		for (r = 0; r < 5; r++) {
			fill(sx + 6 - r, sy + 4 + r, sx + 7 + r, sy + 5 + r, BLACK);
			fill(sx + 6 - r, sy + WLH - 5 - r, sx + 7 + r, sy + WLH - 4 - r, BLACK);
		}
	}
	rect(x0 + WTX, y0 + WTY, TH_W + 2, TH_H + 2, BLACK);
	if (p->th_ok)
		blit(x0 + WTX + 1, y0 + WTY + 1, TH_W, TH_H, p->thumb, P_COPY);
}
#endif

static void wp_draw(struct win *w, struct rect r)
{
	struct wallp *p = w->data;
	int x0 = w->x, y0 = w->y, i, rr, c;
	static const char *const lab[2] = { "Save", "Set Desktop" };

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
#ifdef WALLPICS
	radio(x0 + 16, y0 + 8, !p->mode, wpt(T_PATTERN), 1);
	radio(x0 + 120, y0 + 8, p->mode, wpt(T_PICTURE), 1);
	if (p->mode) {
		wp_pics_draw(w, p);
		goto below;
	}
#else
	text(x0 + 16, y0 + 10, "Pick a pattern, or click in the big one to draw.", BLACK);
#endif
	/* the fat bits */
	rect(x0 + WFX, y0 + WFY, 8 * WC + 1, 8 * WC + 1, BLACK);
	for (rr = 1; rr < 8; rr++) {
		fill(x0 + WFX, y0 + WFY + rr * WC, x0 + WFX + 8 * WC, y0 + WFY + rr * WC + 1, BLACK);
		fill(x0 + WFX + rr * WC, y0 + WFY, x0 + WFX + rr * WC + 1, y0 + WFY + 8 * WC, BLACK);
	}
	for (rr = 0; rr < 8; rr++)
		for (c = 0; c < 8; c++)
			if (p->pat[rr] >> (7 - c) & 1)
				fill(x0 + WFX + 1 + c * WC, y0 + WFY + 1 + rr * WC,
				     x0 + WFX + c * WC + WC, y0 + WFY + rr * WC + WC, BLACK);
	/* the preview */
	rect(x0 + WPVX, y0 + WPVY, WPVW, WPVH, BLACK);
	fill_pat = p->pat;
	fill_ox = x0 + WPVX + 1;
	fill_oy = y0 + WPVY + 1;
	fill(fill_ox, fill_oy, x0 + WPVX + WPVW - 1, y0 + WPVY + WPVH - 1, PAT);
	/* the palette: the chosen one in a heavier frame */
	for (i = 0; i < NPAT; i++) {
		int x = x0 + WSX + i % WSN * (WSW + WSG), y = y0 + WSY + i / WSN * (WSW + WSG);

		fill_pat = pats[i];
		fill_ox = x + 1;
		fill_oy = y + 1;
		fill(x + 1, y + 1, x + WSW - 1, y + WSW - 1, PAT);
		rect(x, y, WSW, WSW, BLACK);
		if (i == p->sel) {
			rect(x - 1, y - 1, WSW + 2, WSW + 2, BLACK);
			rect(x - 2, y - 2, WSW + 4, WSW + 4, BLACK);
		}
	}
#ifdef WALLPICS
below:
#endif
	text(x0 + 16, y0 + WMY, p->msg, BLACK);
	for (i = 0; i < 2; i++) {
		int x = x0 + wp_bx(i), y = y0 + WBTN_Y, bw = wp_bw(i);

		fill(x, y, x + bw, y + WBTN_H, i == p->held ? BLACK : WHITE);
		rect(x, y, bw, WBTN_H, BLACK);
		if (i) {
			rect(x - 2, y - 2, bw + 4, WBTN_H + 4, BLACK);
			rect(x - 3, y - 3, bw + 6, WBTN_H + 6, BLACK);
		}
		text(x + (bw - str_w(lab[i])) / 2, y + (WBTN_H - font_h) / 2, lab[i],
		     i == p->held ? WHITE : BLACK);
	}
}


static void wp_msg(const char *m)
{
	strncpy(((struct wallp *)wp_win->data)->msg, m, 95);
	wp_msg_part(wp_win);
}

static void wp_pat_msg(struct wallp *p)
{
	strcpy(p->msg, memcmp(p->pat, desk_pat, 8) ? "Apply new desktop pattern." :
	       "This is the current desktop pattern.");
}


#ifndef WALLPICS
/* Save: on a Mac disk, as NugPrefs:Desktop (made, if it isn't there) --
 * (the Plus set's: with the rest it keeps, prefs_save, wp_apply's) */
static void wp_saved(const char *a, int d)
{
	char m[96];

	unlink("/tmp/.wallpaper");
	if (!wp_win)
		return;
	m[0] = 0;
	if (ok(a)) {
		char n[2] = { '0' + d, 0 };

		hfs_ask(NULL, 0, "f", n, NULL);
		cat(m, sizeof(m), "Saved on the disk \"", dicons[2 + d].name, "\".",
		    (char *)0);
	} else {
		char wy[60];

		cat(m, sizeof(m), "Not saved: ", field(a, 2, wy, sizeof(wy)), (char *)0);
	}
	wp_msg(m);
}

static void wp_save(struct wallp *p)
{
	char loc[80] = "@0", h[17], line[32], *q;
	int d, fd;

	set_desk_pattern(p->pat);
	for (d = 0; d < 2 && !(dicons[2 + d].state == VS_HFS && !dicons[2 + d].locked); d++)
		;
	if (d == 2) {
		wp_msg("To save it, insert a Mac disk.");
		return;
	}
	hex8(p->pat, h);
	q = put_str(put_str(line, "pattern="), h);
	*q++ = '\n';
	fd = open("/tmp/.wallpaper", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || write(fd, line, q - line) != q - line) {
		if (fd >= 0)
			close(fd);
		wp_msg("The RAM disk is full.");
		return;
	}
	close(fd);
	wp_msg("Saving...");
	/* (all at once: hfsd does them in order, before anything asked after,
	 * an eject say) the folder (there already: no matter), the old one
	 * out, the new one in */
	loc[1] = '0' + d;
	cat(loc, sizeof(loc), dicons[2 + d].name, ":NugPrefs", (char *)0);
	hfs_ask(NULL, d, "k", loc, NULL);
	strcat(loc, ":Desktop");
	hfs_ask(NULL, d, "x", loc, NULL);
	hfs_ask(wp_saved, d, "c", "/tmp/.wallpaper", loc);
}
#endif

#ifdef WALLPICS
static void wp_list_part(struct win *w) { wp_part(w, WLX, WLY, WLX + WLW, WLY + WLH); }
static void wp_th_part(struct win *w) { wp_part(w, WTX, WTY, WTX + TH_W + 2, WTY + TH_H + 2); }

/* (a third its size: each 3 by 3's black pixels, 0 to 9, through a 4 by 4
 * ordered dither -- 8 across at a time, 3 bytes of each row) */
static void wp_thumb(struct wallp *p)
{
	const u8 *bayer = (const u8 *)wpt(T_BAYER), *pc3 = (const u8 *)wpt(T_PC3);	/* (each + 1) */
	int x, y, g, j;

	memset(p->thumb, 0, sizeof(p->thumb));
	for (y = 0; y < TH_H; y++) {
		const u8 *r0 = p->img + 3 * y * STRIDE, *r1 = r0 + STRIDE, *r2 = r1 + STRIDE;
		const u8 *bz = bayer + 4 * (y & 3);	/* (+ 1: 18 more, the test's) */

		for (g = 0; 8 * g < TH_W; g++) {
			unsigned long a = (unsigned long)r0[3 * g] << 16 | r0[3 * g + 1] << 8 | r0[3 * g + 2],
				      b = (unsigned long)r1[3 * g] << 16 | r1[3 * g + 1] << 8 | r1[3 * g + 2],
				      c = (unsigned long)r2[3 * g] << 16 | r2[3 * g + 1] << 8 | r2[3 * g + 2];

			for (j = 0; j < 8 && 8 * g + j < TH_W; j++) {
				int sh = 21 - 3 * j, k = pc3[a >> sh & 7] + pc3[b >> sh & 7] + pc3[c >> sh & 7] - 3;

				x = 8 * g + j;
				if (32 * k > 18 * bz[x & 3] - 9)
					p->thumb[y * TH_WW + (x >> 4)] |= 0x8000 >> (x & 15);
			}
		}
	}
}

static void wp_apply(struct wallp *p, int save);

/* (its message: it's the desktop's now, or Set Desktop to use it) */
static void wp_pic_msg(struct wallp *p)
{
	if (p->mode)
		strcpy(p->msg, desk_pic && !strcmp(desk_pic_name, p->names[p->cur]) ? wpt(T_NOW) :
		       wpt(T_USEIT));
}

/* (the chosen one's picture, read -- good, or not: kept for Set Desktop,
 * Save, then done; its preview made from it if it has none) */
static void wp_pic_in(struct wallp *p, int good)
{
	int then = p->then;

	p->then = 0;
	if (good) {
		p->img_ok = 1;
		if (!p->th_ok) {
			wp_thumb(p);
			p->th_ok = 1;
		}
		wp_pic_msg(p);
	} else if (p->mode)
		strcpy(p->msg, p->img ? wpt(T_CANT) : wpt(T_NOMEM));
	wp_th_part(wp_win);
	wp_msg_part(wp_win);
	if (then && p->img_ok)
		wp_apply(p, then == 2);
}

#ifndef NO_HFS
static struct wallp *wp_asked(int ctx)
{
	struct wallp *p = wp_win ? wp_win->data : NULL;

	if (p && ctx == p->want && !p->img)	/* (not: another's been asked for since) */
		p->img = malloc(PIC_BYTES + 4);	/* (+4: the thumb's last bytes read past) */
	return p && ctx == p->want ? p : NULL;
}

static void wp_pic_read(const char *a, int ctx)
{
	struct wallp *p = wp_asked(ctx);

	if (p)
		wp_pic_in(p, ok(a) && p->img && pntg_read(wpt(T_WPSEL), p->img));
	unlink(wpt(T_WPSEL));
}

/* (its bits as they are, mkwallpapers.py's: RAW_AT -- or, not there, the
 * whole document, unpacked) */
static void wp_loc(struct wallp *p, char *loc, int n);

static void wp_raw_read(const char *a, int ctx)
{
	struct wallp *p = wp_asked(ctx);
	int fd = -1, good = 0;
	char loc[100];

	if (p && p->img && ok(a) && (fd = open(wpt(T_WPSEL), O_RDONLY)) >= 0)
		good = read(fd, p->img, PIC_BYTES + 4) == PIC_BYTES + 4 &&
		       !memcmp(p->img + PIC_BYTES, wpt(T_RAW), 4);
	if (fd >= 0)
		close(fd);
	unlink(wpt(T_WPSEL));
	if (!p)
		return;
	if (good || !p->img)
		wp_pic_in(p, good);
	else {
		wp_loc(p, loc, sizeof(loc));
		hfs_ask(wp_pic_read, p->want, "c", loc, wpt(T_WPSEL));
	}
}
#endif

#ifdef NO_HFS
static void wp_read_all(struct wallp *p)
{
	char path[160];
	int good = 0;

	if (!p->img && !(p->img = malloc(PIC_BYTES + 4))) {
		wp_pic_in(p, 0);
		return;
	}
	if (wp_find_path(p->names[p->cur], path, sizeof(path)))
		good = wp_load_bits(path, p->img);
	wp_pic_in(p, good);
}

static void wp_choose(struct win *w, int k)
{
	struct wallp *p = w->data;
	char path[160], b[TH_BYTES];
	int fd, n = 0;

	if (k == p->cur && p->th_ok)
		return;
	p->cur = k;
	p->img_ok = p->th_ok = p->then = 0;
	++p->want;
	if (k < p->top)
		p->top = k;
	if (k >= p->top + WLN)
		p->top = k - WLN + 1;
	if (p->sizes[k] > 512 + TH_BYTES && wp_find_path(p->names[k], path, sizeof(path))) {
		fd = open(path, O_RDONLY);
		if (fd >= 0) {
			n = pread(fd, b, TH_BYTES, p->sizes[k] - TH_BYTES);
			close(fd);
		}
	}
	if (n == TH_BYTES && !memcmp(b, wpt(T_MAGIC), 4)) {
		memcpy(p->thumb, b + 4, TH_BYTES - 4);
		p->th_ok = 1;
		wp_pic_msg(p);
		wp_list_part(w);
		wp_th_part(w);
		wp_msg_part(w);
	} else {
		wp_read_all(p);
		wp_list_part(w);
	}
}

static void wp_scan_dir(struct wallp *p, const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	struct stat st;
	char path[160];
	int i;

	if (!d)
		return;
	while ((de = readdir(d)) && p->n < WPN) {
		if (de->d_name[0] == '.' || strlen(de->d_name) > 31)
			continue;
		for (i = 0; i < p->n; i++)
			if (!strcmp(p->names[i], de->d_name))
				break;
		if (i < p->n)
			continue;
		path[0] = 0;
		cat(path, sizeof(path), dir, "/", de->d_name, (char *)0);
		if (stat(path, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size <= 512)
			continue;
		p->sizes[p->n] = st.st_size;
		strcpy(p->names[p->n++], de->d_name);
	}
	closedir(d);
}

static void wp_list(struct win *w)
{
	struct wallp *p = w->data;
	int i, j, c = 0;

	p->listed = 2;
	p->n = 0;
	if (dicons[HOME_VOL].state == VS_UNIX)
		wp_scan_dir(p, "/root/.config/nugdesk/wallpapers");
	wp_scan_dir(p, "/wallpapers");
	for (i = 1; i < p->n; i++)
		for (j = i; j > 0 && strcasecmp(p->names[j - 1], p->names[j]) > 0; j--) {
			char tn[32];
			long ts = p->sizes[j];

			strcpy(tn, p->names[j]);
			strcpy(p->names[j], p->names[j - 1]);
			strcpy(p->names[j - 1], tn);
			p->sizes[j] = p->sizes[j - 1];
			p->sizes[j - 1] = ts;
		}
	if (!p->n) {
		if (p->mode)
			wp_msg(wpt(T_NOPICS));
		wp_list_part(w);
		return;
	}
	for (i = 0; i < p->n; i++)
		if (!strcmp(p->names[i], desk_pic_name))
			c = i;
	wp_choose(w, c);
}
#else
/* (where the chosen one is: in loc) */
static void wp_loc(struct wallp *p, char *loc, int n)
{
	pf_at(loc);
	cat(loc, n, dicons[pf_vol].name, wpt(T_WALLS), p->names[p->cur], (char *)0);
}

/* (its whole picture asked for: wp_pic_read) */
static void wp_read_all(struct wallp *p)
{
	char loc[100], more[40], *q;
	long n = p->sizes[p->cur];

	wp_loc(p, loc, sizeof(loc));
	if (RAW_AT(n) >= 512) {
		q = put_num(more, RAW_AT(n), 0);
		*q++ = '\t';
		q = put_num(q, PIC_BYTES + 4, 0);
		*q++ = '\t';
		strcpy(q, wpt(T_WPSEL));
		hfs_ask(wp_raw_read, p->want, "g", loc, more);
	} else
		hfs_ask(wp_pic_read, p->want, "c", loc, wpt(T_WPSEL));
}

/* (its preview, read from its file's end: "NUGT", then the rows as thumb
 * has them -- mkwallpapers.py's; none, its whole picture read for one:
 * TH_BYTES) */

static void wp_th_read(const char *a, int ctx)
{
	struct wallp *p;
	char b[TH_BYTES];
	int fd, n = 0;

	if (!wp_win)
		return;
	p = wp_win->data;
	if (ctx != p->want)
		return;
	if (ok(a) && (fd = open(wpt(T_WPSEL), O_RDONLY)) >= 0) {
		n = read(fd, b, TH_BYTES);
		close(fd);
	}
	unlink(wpt(T_WPSEL));
	if (n != TH_BYTES || memcmp(b, wpt(T_MAGIC), 4)) {
		wp_read_all(p);
		return;
	}
	memcpy(p->thumb, b + 4, TH_BYTES - 4);
	p->th_ok = 1;
	wp_pic_msg(p);
	wp_th_part(wp_win);
	wp_msg_part(wp_win);
}

static void wp_choose(struct win *w, int k)
{
	struct wallp *p = w->data;
	char loc[100], more[40], *q;

	if (k == p->cur && p->th_ok)
		return;
	p->cur = k;
	p->img_ok = p->th_ok = p->then = 0;
	++p->want;
	if (k < p->top)
		p->top = k;
	if (k >= p->top + WLN)
		p->top = k - WLN + 1;
	if (p->sizes[k] > 512 + TH_BYTES) {	/* (its preview: from its end, alone) */
		wp_loc(p, loc, sizeof(loc));
		q = put_num(more, p->sizes[k] - TH_BYTES, 0);
		*q++ = '\t';
		q = put_num(q, TH_BYTES, 0);
		*q++ = '\t';
		strcpy(q, wpt(T_WPSEL));
		hfs_ask(wp_th_read, p->want, "g", loc, more);
	} else
		wp_read_all(p);
	strcpy(p->msg, wpt(T_OPEN));
	wp_list_part(w);
	wp_th_part(w);
	wp_msg_part(w);
}

/* (the Wallpapers folder's: each a MacPaint document's name) */
static void wp_listed(const char *a, int ctx)
{
	struct wallp *p;
	char t[8];
	int i, c = 0;

	if (!wp_win)
		return;
	p = wp_win->data;
	if (a[0] == 'e') {
		if (p->n < WPN && !strcmp(field(a, 2, t, sizeof(t)), wpt(T_PNTG))) {
			char sz[12];

			p->sizes[p->n] = atol(field(a, 4, sz, sizeof(sz)));
			field(a, 5, p->names[p->n++], 32);
		}
		return;
	}
	p->listed = 2;
	if (!p->n) {
		if (p->mode)
			wp_msg(wpt(T_NOPICS));
		wp_list_part(wp_win);
		return;
	}
	for (i = 0; i < p->n; i++)
		if (!strcmp(p->names[i], desk_pic_name))
			c = i;
	wp_choose(wp_win, c);
}

static void wp_list(struct win *w)
{
	struct wallp *p = w->data;
	char loc[100];

	if (dicons[pf_vol].state != VS_HFS) {
		p->listed = 2;
		strcpy(p->msg, wpt(T_NOFOLD));
		return;
	}
	pf_at(loc);
	cat(loc, sizeof(loc), dicons[pf_vol].name, wpt(T_WALLS), (char *)0);
	loc[strlen(loc) - 1] = 0;	/* (the folder: no colon after) */
	p->listed = 1;
	p->n = 0;
	strcpy(p->msg, wpt(T_LOOK));
	hfs_ask(wp_listed, 0, "l", loc, NULL);
}
#endif

/* Pattern, or Picture: the window's middle drawn again */
static void wp_mode(struct win *w, int m)
{
	struct wallp *p = w->data;

	if (p->mode == m)
		return;
	p->mode = m;
	if (!m)
		wp_pat_msg(p);
	else if (!p->listed)
		wp_list(w);
	else
		strcpy(p->msg, p->listed == 1 ? wpt(T_LOOK) :
		       !p->n ? wpt(T_NOPICS) :
		       !p->th_ok ? wpt(T_OPEN) : desk_pic && !strcmp(desk_pic_name, p->names[p->cur]) ?
		       wpt(T_NOW) : wpt(T_USEIT));
	wp_part(w, 0, 0, w->w, WBTN_Y - 4);
}

static void wp_scroll(struct win *w, int d)
{
	struct wallp *p = w->data;
	int t = p->top + d;

	if (t > p->n - WLN)
		t = p->n - WLN;
	if (t < 0)
		t = 0;
	if (t != p->top) {
		p->top = t;
		wp_list_part(w);
	}
}

static void wp_pics_click(struct win *w, int x, int y)
{
	struct wallp *p = w->data;
	int i;

	if (x < WLX || x >= WLX + WLW || y < WLY + 1 || y >= WLY + WLH - 1)
		return;
	if (p->n > WLN && x >= WLX + WLW - WSB) {
		wp_scroll(w, y < WLY + WLH / 2 ? -1 : 1);
		return;
	}
	i = p->top + (y - WLY - 1) / WLR;
	if (i < p->n)
		wp_choose(w, i);
}
#endif

/* Set Desktop (save 0), or Save: the pattern or the picture on the
 * desktop -- kept, saved */
#ifndef WALLPICS
static void wp_save(struct wallp *p);
#endif

static void wp_apply(struct wallp *p, int save)
{
#ifdef WALLPICS
	if (p->mode) {
		u8 *c;

		if (!p->img_ok) {	/* (the whole picture: read first, then this) */
			if (p->cur < 0 || p->listed != 2) {
				wp_msg(wpt(T_CHOOSE));
				return;
			}
			if (!p->then) {
				p->then = save ? 2 : 1;
				wp_read_all(p);
			}
			wp_msg(wpt(T_OPEN));
			return;
		}
		if (!(c = malloc(PIC_BYTES + 32))) {
			wp_msg(wpt(T_NOMEM));
			return;
		}
		memcpy(c, p->img, PIC_BYTES);
		set_desk_picture(c, p->names[p->cur]);
	} else
		set_desk_pattern(p->pat);
	if (save) {		/* (with the rest the desktop keeps: ~/.config/nugdesk/desktop or NugPrefs) */
#ifdef NO_HFS
		if (dicons[HOME_VOL].state != VS_UNIX) {
			wp_msg("Home disk is not mounted.");
			return;
		}
		prefs_save();
		wp_msg("Saved in Home preferences.");
		return;
#else
		if (dicons[pf_vol].state != VS_HFS || dicons[pf_vol].locked) {
			wp_msg("To save it, insert a Mac disk.");
			return;
		}
		prefs_save();
		{
			char m[96], n[2] = { '0' + pf_vol - 2, 0 };

			hfs_ask(NULL, 0, "f", n, NULL);	/* (written out now: the Plus is
							 * often just switched off) */

			m[0] = 0;
			cat(m, sizeof(m), "Saved on the disk \"", dicons[pf_vol].name, "\".", (char *)0);
			wp_msg(m);
		}
		return;
#endif
	}
	wp_msg(p->mode ? wpt(T_SET) : "Desktop pattern applied.");
#else
	if (save)
		wp_save(p);
	else {
		set_desk_pattern(p->pat);
		wp_msg("Desktop pattern applied.");
	}
#endif
}

static int wp_fat_at(int x, int y, int *r, int *c)
{
	if (x < WFX + 1 || y < WFY + 1 || x >= WFX + 8 * WC || y >= WFY + 8 * WC)
		return 0;
	*c = (x - WFX - 1) / WC;
	*r = (y - WFY - 1) / WC;
	return 1;
}

static int wp_swatch_at(int x, int y)
{
	int i;

	for (i = 0; i < NPAT; i++) {
		int sx = WSX + i % WSN * (WSW + WSG), sy = WSY + i / WSN * (WSW + WSG);

		if (x >= sx && x < sx + WSW && y >= sy && y < sy + WSW)
			return i;
	}
	return -1;
}

static int wp_btn_at(int x, int y)
{
	int i;

	for (i = 0; i < 2; i++)
		if (x >= wp_bx(i) && x < wp_bx(i) + wp_bw(i) && y >= WBTN_Y && y < WBTN_Y + WBTN_H)
			return i;
	return -1;
}

static void wp_set_bit(struct win *w, int r, int c, int v)
{
	struct wallp *p = w->data;
	u8 m = 0x80 >> c;

	if (((p->pat[r] & m) != 0) == v)
		return;
	p->pat[r] ^= m;
	wp_pat_msg(p);
	wp_part(w, WFX + c * WC, WFY + r * WC, WFX + (c + 1) * WC + 1, WFY + (r + 1) * WC + 1);
	wp_part(w, WPVX, WPVY, WPVX + WPVW, WPVY + WPVH);
}

static void wp_click(struct win *w, int x, int y, int dbl)
{
	struct wallp *p = w->data;
	int r, c, i;

#ifdef WALLPICS
	if (y >= 8 && y < 22 && x >= 16 && x < 106) {
		wp_mode(w, 0);
		return;
	}
	if (y >= 8 && y < 22 && x >= 120 && x < 210) {
		wp_mode(w, 1);
		return;
	}
	if (p->mode) {
		if ((p->held = wp_btn_at(x, y)) >= 0)
			wp_btn_part(w, p->held);
		else
			wp_pics_click(w, x, y);
		return;
	}
#endif
	if (wp_fat_at(x, y, &r, &c)) {
		p->paint = !(p->pat[r] >> (7 - c) & 1);
		wp_set_bit(w, r, c, p->paint);
	} else if ((i = wp_swatch_at(x, y)) >= 0) {
		p->sel = i;
		memcpy(p->pat, pats[i], 8);
		wp_pat_msg(p);
		wp_pat_part(w);
		wp_pal_part(w);
		wp_msg_part(w);
	} else if ((p->held = wp_btn_at(x, y)) >= 0)
		wp_btn_part(w, p->held);
}

/* the button held: a drag in the fat bits paints */
static void wp_tick(struct win *w)
{
	struct wallp *p = w->data;
	int r, c;

	if (p->paint < 0)
		return;
	if (!button) {
		p->paint = -1;
		return;
	}
	if (wp_fat_at(mx - w->x, my - w->y, &r, &c))
		wp_set_bit(w, r, c, p->paint);
}

static void wp_up(struct win *w, int x, int y)
{
	struct wallp *p = w->data;
	int b = p->held;

	p->paint = -1;
	if (b < 0)
		return;
	p->held = -1;
	wp_btn_part(w, b);
	if (wp_btn_at(x - w->x, y - w->y) != b)
		return;
	wp_apply(p, b == 0);
}

static void wp_key(struct win *w, const char *k, int n)
{
	struct wallp *p = w->data;

#ifdef WALLPICS
	if (p->mode && p->n) {		/* (Up, Down -- W, S on the Plus's keyboard: the
					 * one before, the next) */
		int d = n == 3 && k[0] == 033 && k[1] == '[' ? (k[2] == 'A' ? -1 : k[2] == 'B' ? 1 : 0) :
			n == 1 && (k[0] == 'w' || k[0] == 'W') ? -1 : n == 1 && (k[0] == 's' || k[0] == 'S') ? 1 : 0;

		if (d) {
			if (p->cur + d >= 0 && p->cur + d < p->n)
				wp_choose(w, p->cur + d);
			return;
		}
	}
#endif
	if (n != 1)
		return;
	if (k[0] == '\r' || k[0] == '\n')
		wp_apply(p, 0);
	else if (k[0] == 033 || k[0] == 'W' - '@' || k[0] == 'Q' - '@')
		win_close(w);
}

static void wp_close(struct win *w)
{
#ifdef WALLPICS
	free(((struct wallp *)w->data)->img);
#endif
	free(w->data);
	wp_win = NULL;
}

static const struct win_ops wp_ops = { wp_draw, wp_key, wp_close, wp_click, wp_tick, NULL, wp_up,
	.app = "Wallpaper" };

static void wallpaper(void)
{
	struct wallp *p;
	struct win *w;
	int i;

	if (wp_win) {
		win_present(wp_win);
		return;
	}
	p = calloc(1, sizeof(*p));
	w = new_win(WP_W, WP_H, "Wallpaper", &wp_ops);
	if (!p || !w) {
		free(p);
		free(w);
		return;
	}
	p->held = p->paint = -1;
	memcpy(p->pat, desk_pat, 8);
	p->sel = -1;
	for (i = 0; i < NPAT; i++)
		if (!memcmp(p->pat, pats[i], 8))
			p->sel = i;
	strcpy(p->msg, "This is the current desktop pattern.");
	w->data = p;
	wp_win = w;
#ifdef WALLPICS
	p->cur = -1;
	if (desk_pic) {			/* (a picture on the desktop: the pictures first) */
		p->mode = 1;
		wp_list(w);
	}
#endif
	center_new(w);
	win_add(w);
}



#endif

#ifdef EDITOR
/* ---- Network: the network settings (desktop/network.c's) ---- */

/*
 * Ethernet (the EN/SC or a DaynaPORT) or the serial port (SLIP: net-up): an address, the
 * router (SLIP: the other end) and a name server, and for SLIP its speed.
 * Connect, Disconnect, and Save: onto a Mac floppy, "NugPrefs:Network".
 * A floppy with them, put in while nothing's connected, connects as they
 * say (once a session). What's connected is read from the interfaces
 * themselves (eth0, sl0), the routing table and /tmp/resolv.conf.
 */
#define NW_W	300
#define NW_H	206
#define NFX	112		/* the fields' left */
#define NFW	150
#define NFLD_H	18
#define NBTN_W	84
#define NBTN_H	20
#define NBTN_Y	(NW_H - 30)

enum { ETH, SLIP };
enum { F_ADDR, F_ROUTER, F_DNS, NF };
static const int nw_fy[NF] = { 42, 66, 90 };
enum { NB_SAVE, NB_DISC, NB_CONN, NNB };
static const int nw_bx[NNB] = { 12, NW_W - 12 - 2 * NBTN_W - 12, NW_W - 12 - NBTN_W };
static const char *const nw_blab[NNB] = { "Save", "Disconnect", "Connect" };

static struct {
	int type, speed, focus, held, tried, busy;
	char fld[2][NF][16];
	char msg[96];
} NW = { ETH, 9600, F_ADDR, -1 };

static struct win *nw_win;
static int nw_sock = -1;

/* the field in focus's editing (nugfield.h), bound to it */
static struct nf nwf;
static int nw_drag;		/* a selection being dragged in it */

static struct nf *nw_nf(void)
{
	char *f = NW.fld[NW.type][NW.focus];

	if (nwf.s != f || nwf.len != (int)strlen(f))
		nf_init(&nwf, f, sizeof(NW.fld[0][0]));
	return &nwf;
}

/* what was last shown (nw_show): only what's changed since drawn again */
static struct {
	int valid, type, speed, focus, held;
	char fld[NF][16], msg[96];
} nw_was;

static void nw_part(struct win *w, int x0, int y0, int x1, int y1);
static void nw_field_part(struct win *w, int i);

static void nw_mark(void)
{
	nw_was.valid = 1;
	nw_was.type = NW.type;
	nw_was.speed = NW.speed;
	nw_was.focus = NW.focus;
	nw_was.held = NW.held;
	memcpy(nw_was.fld, NW.fld[NW.type], sizeof(nw_was.fld));
	memcpy(nw_was.msg, NW.msg, sizeof(nw_was.msg));
}

/*
 * The window brought up to date: the parts that changed (a field, the
 * speed, the message, a button), not all of it -- opened, it was drawn
 * again as the settings came from the disk, and again as it connected.
 */
static void nw_show(void)
{
	struct win *w = nw_win;
	int i;

	if (!w)
		return;
	if (!nw_was.valid || nw_was.type != NW.type) {
		win_redraw(w);
		nw_mark();
		return;
	}
	for (i = 0; i < NF; i++)
		if (strcmp(nw_was.fld[i], NW.fld[NW.type][i]) ||
		    (nw_was.focus != NW.focus && (i == nw_was.focus || i == NW.focus)))
			nw_field_part(w, i);
	if (nw_was.speed != NW.speed && NW.type == SLIP)
		nw_part(w, NFX - 2, 112, NFX + 166, 132);
	if (strcmp(nw_was.msg, NW.msg))
		nw_part(w, 12, 136, NW_W - 12, NBTN_Y - 4);
	if (nw_was.held != NW.held)
		for (i = 0; i < NNB; i++)
			if (i == nw_was.held || i == NW.held)
				nw_part(w, nw_bx[i] - 3, NBTN_Y - 3, nw_bx[i] + NBTN_W + 3,
					NBTN_Y + NBTN_H + 3);
	nw_mark();
}

static int if_up(const char *name, char *addr, char *peer)
{
	struct ifreq r;

	if (nw_sock < 0 && (nw_sock = socket(AF_INET, SOCK_DGRAM, 0)) < 0)
		return 0;
	memset(&r, 0, sizeof(r));
	strncpy(r.ifr_name, name, IFNAMSIZ - 1);
	if (ioctl(nw_sock, SIOCGIFFLAGS, &r) < 0 || !(r.ifr_flags & IFF_UP))
		return 0;
	if (addr && ioctl(nw_sock, SIOCGIFADDR, &r) == 0)
		strcpy(addr, inet_ntoa(((struct sockaddr_in *)&r.ifr_addr)->sin_addr));
	if (peer && ioctl(nw_sock, SIOCGIFDSTADDR, &r) == 0)
		strcpy(peer, inet_ntoa(((struct sockaddr_in *)&r.ifr_dstaddr)->sin_addr));
	return 1;
}

static int wifi_cached = -2;		/* -2: unchecked, -1: not BlueSCSI Wi-Fi, 0/1: joined */
static long long wifi_checked_ms;
static int wifi_cache_dirty;

static int dayna_wifi_joined(void)
{
	struct ifreq ifr;
	struct {
		char ssid[64];
		unsigned char bssid[6];
		signed char rssi;
		unsigned char channel;
		unsigned char flags;
		unsigned char _pad;
	} __attribute__((packed)) ent;
	int s, r;

	/* Throttle SCSI WIFI_INFO ioctls: 12s when waiting to join, 30s once joined */
	if (!wifi_cache_dirty && wifi_cached != -2 &&
	    (modal() || loop_ms - wifi_checked_ms < (wifi_cached == 0 ? 12000 : 30000)))
		return wifi_cached;

	wifi_cache_dirty = 0;
	wifi_checked_ms = loop_ms;
	s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0)
		return wifi_cached == -2 ? -1 : wifi_cached;
	memset(&ifr, 0, sizeof(ifr));
	memset(&ent, 0, sizeof(ent));
	strcpy(ifr.ifr_name, "eth0");
	ifr.ifr_data = (char *)&ent;
	r = ioctl(s, 0x89F0 /* SIOCDEVPRIVATE + 0 */, &ifr);
	close(s);
	if (r != 0)
		wifi_cached = -1;	/* not a BlueSCSI Wi-Fi DaynaPORT */
	else
		wifi_cached = ent.ssid[0] != 0 ? 1 : 0;
	return wifi_cached;
}

static int net_up(void)
{
	if (if_up("eth0", NULL, NULL)) {
		int w = dayna_wifi_joined();

		/* On BlueSCSI Wi-Fi, require actual Wi-Fi association; on wired/emu, eth0 UP suffices */
		if (w >= 0)
			return w;
		return 1;
	}
	return if_up("sl0", NULL, NULL);
}

/* the default route's gateway, from /proc/net/route (in hex) */
static void router(char *out)
{
	char *p = slurp("/proc/net/route"), *l;

	for (l = p; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		unsigned long dst, gw;
		char *t = strchr(l, '\t');

		if (!t)
			continue;
		dst = hexnum_s(&t);
		gw = hexnum_s(&t);
		if (!dst && gw) {
			struct in_addr a;

			a.s_addr = gw;
			strcpy(out, inet_ntoa(a));
			return;
		}
	}
}

static void name_server(char *out)
{
	char *p = strstr(slurp("/tmp/resolv.conf"), "nameserver ");
	int n;

	if (!p)
		return;
	p += 11;
	n = strcspn(p, " \t\r\n");
	if (n > 15)
		n = 15;
	memcpy(out, p, n);
	out[n] = 0;
}

/* which is connected (ETH, SLIP), -1 none; its settings into the fields */
static int live(int fill_)
{
	char a[16] = "", p[16] = "", r[16] = "", d[16] = "";
	int t = if_up("eth0", a, NULL) ? ETH : if_up("sl0", a, p) ? SLIP : -1;

	if (t < 0 || !fill_)
		return t;
	router(r);
	name_server(d);
	strcpy(NW.fld[t][F_ADDR], a);
	strcpy(NW.fld[t][F_ROUTER], t == SLIP && p[0] ? p : r);
	strcpy(NW.fld[t][F_DNS], d);
	NW.type = t;
	return t;
}

static void say_live(void)
{
	char a[16] = "";
	int t = if_up("eth0", a, NULL) ? ETH : if_up("sl0", a, NULL) ? SLIP : -1;

	NW.msg[0] = 0;
	if (t < 0)
		cat(NW.msg, sizeof(NW.msg), "Not connected.", (char *)0);
	else
		cat(NW.msg, sizeof(NW.msg), "Connected by ", t == ETH ? "Ethernet" : "the serial port",
		    ", as ", a, ".", (char *)0);
}

/* the saved settings, a line each ("eth.address=...") */
static void nw_lines(char *b)
{
	static const char *const key[2][NF] = {
		{ "eth.address=", "eth.router=", "eth.dns=" },
		{ "slip.address=", "slip.peer=", "slip.dns=" } };
	char *l, *e;
	int t, i;

	for (l = b; *l; l = e) {
		e = l + strcspn(l, "\r\n");
		if (*e)
			*e++ = 0;
		if (!strcmp(l, "type=slip"))
			NW.type = SLIP;
		else if (!strcmp(l, "type=ethernet"))
			NW.type = ETH;
		else if (!strncmp(l, "slip.speed=", 11))
			NW.speed = !strcmp(l + 11, "19200") ? 19200 : 9600;
		for (t = 0; t < 2; t++)
			for (i = 0; i < NF; i++)
				if (!strncmp(l, key[t][i], strlen(key[t][i]))) {
					strncpy(NW.fld[t][i], l + strlen(key[t][i]), 15);
					NW.fld[t][i][15] = 0;
				}
	}
}

/* ---- connecting ---- */

static int set_flags(const char *ifn, int up)
{
	struct ifreq r;

	if (nw_sock < 0 && (nw_sock = socket(AF_INET, SOCK_DGRAM, 0)) < 0)
		return -1;
	memset(&r, 0, sizeof(r));
	strncpy(r.ifr_name, ifn, IFNAMSIZ - 1);
	if (ioctl(nw_sock, SIOCGIFFLAGS, &r) < 0)
		return -1;
	if (up)
		r.ifr_flags |= IFF_UP | IFF_RUNNING;
	else
		r.ifr_flags &= ~IFF_UP;
	return ioctl(nw_sock, SIOCSIFFLAGS, &r);
}

static int set_addr(const char *ifn, int req, const char *a)
{
	struct ifreq r;
	struct sockaddr_in *sin = (struct sockaddr_in *)&r.ifr_addr;

	memset(&r, 0, sizeof(r));
	strncpy(r.ifr_name, ifn, IFNAMSIZ - 1);
	sin->sin_family = AF_INET;
	inet_aton(a, &sin->sin_addr);
	return ioctl(nw_sock, req, &r);
}

static int default_route(const char *gw)
{
	struct rtentry rt;
	struct sockaddr_in *sin;

	memset(&rt, 0, sizeof(rt));
	sin = (struct sockaddr_in *)&rt.rt_dst;
	sin->sin_family = AF_INET;
	sin = (struct sockaddr_in *)&rt.rt_genmask;
	sin->sin_family = AF_INET;
	ioctl(nw_sock, SIOCDELRT, &rt);
	if (!gw)
		return 0;
	sin = (struct sockaddr_in *)&rt.rt_gateway;
	sin->sin_family = AF_INET;
	inet_aton(gw, &sin->sin_addr);
	rt.rt_flags = RTF_UP | RTF_GATEWAY;
	return ioctl(nw_sock, SIOCADDRT, &rt);
}

/* slattach (SLIP's: net-up's) stopped, which takes sl0 away */
static void stop_slattach(void)
{
	DIR *d = opendir("/proc");
	struct dirent *de;

	if (!d)
		return;
	while ((de = readdir(d))) {
		char path[32], *p;

		if (de->d_name[0] < '1' || de->d_name[0] > '9')
			continue;
		p = put_str(path, "/proc/");
		p = put_str(p, de->d_name);
		put_str(p, "/comm");
		if (!strncmp(slurp(path), "slattach", 8)) {
			p = de->d_name;
			kill((pid_t)pnum(&p), SIGTERM);
		}
	}
	closedir(d);
}

static void disconnect(void)
{
	if (if_up("eth0", NULL, NULL)) {
		default_route(NULL);
		set_flags("eth0", 0);
	}
	if (if_up("sl0", NULL, NULL)) {
		stop_slattach();
		set_flags("sl0", 0);
	}
}

static void write_resolv(const char *d)
{
	char l[40], *p = put_str(put_str(l, "nameserver "), d);
	int fd = open("/tmp/resolv.conf", O_WRONLY | O_CREAT | O_TRUNC, 0644);

	*p++ = '\n';
	if (fd >= 0) {
		write(fd, l, p - l);
		close(fd);
	}
}

static int eth_up(const char *a, const char *r, const char *d)
{
	char gw[16], *dot;

	set_addr("lo", SIOCSIFADDR, "127.0.0.1");
	set_flags("lo", 1);
	if (set_addr("eth0", SIOCSIFADDR, a) < 0) {
		strcpy(NW.msg, "No Ethernet: is the SCSI adapter on and connected?");
		return -1;
	}
	set_addr("eth0", SIOCSIFNETMASK, "255.255.255.0");
	set_flags("eth0", 1);
	strcpy(gw, r[0] ? r : a);
	if (!r[0] && (dot = strrchr(gw, '.')))
		strcpy(dot, ".1");
	if (default_route(gw) < 0) {
		NW.msg[0] = 0;
		cat(NW.msg, sizeof(NW.msg), "The router ", gw, " couldn't be set.", (char *)0);
		return -1;
	}
	write_resolv(d[0] ? d : gw);
	return 0;
}

/* (four numbers, 0 to 255, dots between: inet_aton took "10.2" too, as
 * 10.0.0.2 -- not what was meant) */
static int valid(const char *s)
{
	int i, n, digits;

	for (i = 0; i < 4; i++) {
		for (n = digits = 0; *s >= '0' && *s <= '9'; s++, digits++)
			if ((n = n * 10 + (*s - '0')) > 255 || digits == 3)
				return 0;
		if (!digits || *s != (i < 3 ? '.' : 0))
			return 0;
		if (i < 3)
			s++;
	}
	return 1;
}

/* net-up done (SLIP): its last line said */
static void slip_done(int ok_)
{
	char *p = slurp("/tmp/.network"), *l = NULL;

	NW.busy = 0;
	for (; *p; p += strcspn(p, "\n"), p += *p == '\n')
		if (*p > ' ')
			l = p;
	if (l) {
		int n = strcspn(l, "\n");

		if (n > 95)
			n = 95;
		memcpy(NW.msg, l, n);
		NW.msg[n] = 0;
	}
	unlink("/tmp/.network");
	if (ok_) {
		if (NW.fld[SLIP][F_DNS][0])
			write_resolv(NW.fld[SLIP][F_DNS]);
		say_live();
	}
	nw_show();
}

static void connect_(void)
{
	char cmd[120], k[8], *a = NW.fld[NW.type][F_ADDR], *r = NW.fld[NW.type][F_ROUTER],
	     *d = NW.fld[NW.type][F_DNS];

	if ((a[0] && !valid(a)) || (r[0] && !valid(r)) || (d[0] && !valid(d))) {
		strcpy(NW.msg, "Invalid address.");	/* (one typed, not one) */
		return;
	}
	if (!a[0] || (NW.type == SLIP && r[0] == 0)) {	/* (none yet: what's wanted) */
		strcpy(NW.msg, NW.type == SLIP ? "Give an address and the other end's, as 10.0.2.15." :
		       "Give an address, as 192.168.1.250.");
		return;
	}
	disconnect();
	if (NW.type == ETH) {
		if (eth_up(a, r, d) == 0)
			say_live();
		return;
	}
	/* SLIP: net-up (slattach stays running), a job */
	put_num(k, NW.speed, 0);
	cmd[0] = 0;
	cat(cmd, sizeof(cmd), "net-up ", k, " ", a, " ", r, " >/tmp/.network 2>&1", (char *)0);
	strcpy(NW.msg, "Connecting...");
	NW.busy = 1;
	if (job_run(slip_done, "/bin/sh", "-c", cmd, NULL) < 0) {
		NW.busy = 0;
		strcpy(NW.msg, "It couldn't be started.");
	}
}

/* ---- the saved settings, on a Mac floppy ---- */

static int nw_floppy(void)
{
	int d;

	for (d = 0; d < 2; d++)
		if (dicons[2 + d].state == VS_HFS)
			return d;
	return -1;
}

static void nw_loaded(const char *a, int win)
{
	char *b;

	if (ok(a) && (b = strdup(slurp("/tmp/.netprefs")))) {
		nw_lines(b);
		free(b);
		if (win)
			say_live();
		else if (!net_up() && !NW.tried) {	/* put in: connected as they say */
			NW.tried = 1;
			connect_();
		}
	} else if (win)
		strcpy(NW.msg, live(0) < 0 ? "No network settings saved on the disk." : NW.msg);
	unlink("/tmp/.netprefs");
	nw_show();
}

static void nw_load(int d, int win)
{
	char loc[80] = "@0";

	if (dicons[HOME_VOL].state == VS_UNIX && access("/root/.config/nugdesk/network", F_OK) == 0) {
		char *b = strdup(slurp("/root/.config/nugdesk/network"));

		if (b) {
			nw_lines(b);
			free(b);
			if (win)
				say_live();
			else if (!net_up() && !NW.tried) {
				NW.tried = 1;
				connect_();
			}
		}
		nw_show();
		return;
	}
	loc[1] = '0' + d;
	cat(loc, sizeof(loc), dicons[2 + d].name, ":NugPrefs:Network", (char *)0);
	unlink("/tmp/.netprefs");
	hfs_ask(nw_loaded, win, "c", loc, "/tmp/.netprefs");
}

static void nw_saved(const char *a, int d)
{
	char wy[60];

	unlink("/tmp/.netsave");
	NW.msg[0] = 0;
	if (ok(a)) {
		char n[2] = { '0' + d, 0 };

		hfs_ask(NULL, 0, "f", n, NULL);
		cat(NW.msg, sizeof(NW.msg), "Saved on the disk \"", dicons[2 + d].name, "\".", (char *)0);
	} else
		cat(NW.msg, sizeof(NW.msg), "Not saved: ", field(a, 2, wy, sizeof(wy)), (char *)0);
	nw_show();
}

static void nw_save(void)
{
	char b[300], k[8], loc[80] = "@0";
	int d = nw_floppy(), fd, n;

	put_num(k, NW.speed, 0);
	b[0] = 0;
	cat(b, sizeof(b), "type=", NW.type == ETH ? "ethernet" : "slip",
	    "\neth.address=", NW.fld[ETH][0], "\neth.router=", NW.fld[ETH][1], "\neth.dns=", NW.fld[ETH][2],
	    "\nslip.address=", NW.fld[SLIP][0], "\nslip.peer=", NW.fld[SLIP][1],
	    "\nslip.dns=", NW.fld[SLIP][2], "\nslip.speed=", k, "\n", (char *)0);
	n = strlen(b);
	if (dicons[HOME_VOL].state == VS_UNIX) {
		home_cfg_dir();
		fd = open("/root/.config/nugdesk/network", O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd < 0 || write(fd, b, n) != n) {
			if (fd >= 0)
				close(fd);
			strcpy(NW.msg, "Could not save in ~/.config/nugdesk.");
		} else {
			close(fd);
			strcpy(NW.msg, "Saved in ~/.config/nugdesk.");
		}
		nw_show();
		return;
	}
	if (d < 0 || dicons[2 + d].locked) {
		strcpy(NW.msg, "To save, insert a Mac disk.");
		return;
	}
	fd = open("/tmp/.netsave", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || write(fd, b, n) != n) {
		if (fd >= 0)
			close(fd);
		strcpy(NW.msg, "The RAM disk is full.");
		return;
	}
	close(fd);
	strcpy(NW.msg, "Saving on the disk...");
	loc[1] = '0' + d;
	cat(loc, sizeof(loc), dicons[2 + d].name, ":NugPrefs", (char *)0);
	hfs_ask(NULL, d, "k", loc, NULL);
	strcat(loc, ":Network");
	hfs_ask(NULL, d, "x", loc, NULL);
	hfs_ask(nw_saved, d, "c", "/tmp/.netsave", loc);
}

/* ---- the window ---- */

static const u16 nw_ring[11] = { 0x1F00, 0x6080, 0x4040, 0x8020, 0x8020, 0x8020, 0x8020, 0x8020,
				 0x4040, 0x6080, 0x1F00 };
static const u16 nw_dot[11] = { 0, 0, 0x0E00, 0x1F00, 0x3F80, 0x3F80, 0x3F80, 0x1F00, 0x0E00, 0, 0 };

static void nw_radio(int x, int y, int on, const char *label)
{
	blit(x, y + 1, 11, 11, nw_ring, P_SET);
	if (on)
		blit(x, y + 1, 11, 11, nw_dot, P_SET);
	text(x + 16, y, label, BLACK);
}

static void nw_draw(struct win *w, struct rect r)
{
	static const char *const lab[2][NF] = {
		{ "Address:", "Router:", "Name server:" },
		{ "Address:", "Other end:", "Name server:" } };
	int i, x0 = w->x, y0 = w->y;

	fill(r.x0, r.y0, r.x1, r.y1, WHITE);
	text(x0 + 12, y0 + 12, "Connect by:", BLACK);
	nw_radio(x0 + NFX, y0 + 12, NW.type == ETH, "Ethernet");
	nw_radio(x0 + NFX + 84, y0 + 12, NW.type == SLIP, "Serial (SLIP)");
	for (i = 0; i < NF; i++) {
		int y = y0 + nw_fy[i];

		text(x0 + 12, y + 2, lab[NW.type][i], BLACK);
		rect(x0 + NFX, y, NFW, NFLD_H, BLACK);
		if (i == NW.focus)		/* (its selection, or the caret) */
			tbox_draw(nw_nf(), x0 + NFX + 4, y + 2, NFW - 8, 1);
		else
			text(x0 + NFX + 4, y + 2, NW.fld[NW.type][i], BLACK);
	}
	if (NW.type == SLIP) {
		text(x0 + 12, y0 + 116, "Speed:", BLACK);
		nw_radio(x0 + NFX, y0 + 116, NW.speed == 9600, "9600");
		nw_radio(x0 + NFX + 84, y0 + 116, NW.speed == 19200, "19200");
	}
	fill(x0 + 12, y0 + 134, x0 + NW_W - 12, y0 + 135, BLACK);
	text(x0 + 12, y0 + 140, NW.msg, BLACK);
	for (i = 0; i < NNB; i++) {
		int x = x0 + nw_bx[i], y = y0 + NBTN_Y;

		fill(x, y, x + NBTN_W, y + NBTN_H, i == NW.held ? BLACK : WHITE);
		rect(x, y, NBTN_W, NBTN_H, BLACK);
		if (i == NB_CONN) {
			rect(x - 2, y - 2, NBTN_W + 4, NBTN_H + 4, BLACK);
			rect(x - 3, y - 3, NBTN_W + 6, NBTN_H + 6, BLACK);
		}
		text(x + (NBTN_W - str_w(nw_blab[i])) / 2, y + (NBTN_H - font_h) / 2, nw_blab[i],
		     i == NW.held ? WHITE : BLACK);
	}
}

static int nw_in(int x, int y, int bx, int by, int bw, int bh)
{
	return x >= bx && x < bx + bw && y >= by && y < by + bh;
}

static void nw_act(int b)
{
	if (NW.busy)
		return;
	if (b == NB_SAVE)
		nw_save();
	else if (b == NB_DISC) {
		disconnect();
		say_live();
	} else
		connect_();
	nw_show();
	tray_check();
}

/*
 * A part of it drawn again (a field, a button), not all of it: each click
 * in a field and each key typed redrew the whole window, slow and
 * distracting on the Plus. In the window's own coordinates.
 */
static void nw_part(struct win *w, int x0, int y0, int x1, int y1)
{
	if (!quiet() && !w->tile && !w->shaded)
		repaint(R(w->x + x0, w->y + y0, w->x + x1, w->y + y1));
}

static void nw_field_part(struct win *w, int i)
{
	nw_part(w, NFX - 2, nw_fy[i] - 2, NFX + NFW + 2, nw_fy[i] + NFLD_H + 2);
}

static void nw_click(struct win *w, int x, int y, int dbl)
{
	int i, was = NW.focus;

	if (nw_in(x, y, NFX, 10, 80, 16) || nw_in(x, y, NFX + 84, 10, 110, 16)) {
		NW.type = nw_in(x, y, NFX, 10, 80, 16) ? ETH : SLIP;
		win_redraw(w);		/* (its fields change: all of it) */
	} else if (NW.type == SLIP && nw_in(x, y, NFX, 114, 80, 16)) {
		NW.speed = 9600;
		nw_part(w, NFX - 2, 112, NFX + 166, 132);
	} else if (NW.type == SLIP && nw_in(x, y, NFX + 84, 114, 80, 16)) {
		NW.speed = 19200;
		nw_part(w, NFX - 2, 112, NFX + 166, 132);
	} else {
		for (i = 0; i < NF; i++)
			if (nw_in(x, y, NFX, nw_fy[i], NFW, NFLD_H)) {
				NW.focus = i;	/* (a selection in it, dragged on) */
				tbox_down(nw_nf(), w->x + NFX + 4, w->x + x, w->y + y);
				nw_drag = 1;
				nw_field_part(w, i);
			}
		if (NW.focus != was)
			nw_field_part(w, was);
		for (i = 0; i < NNB; i++)
			if (nw_in(x, y, nw_bx[i], NBTN_Y, NBTN_W, NBTN_H)) {
				NW.held = i;
				nw_part(w, nw_bx[i] - 3, NBTN_Y - 3, nw_bx[i] + NBTN_W + 3,
					NBTN_Y + NBTN_H + 3);
			}
	}
}

/* (a selection dragged in a field) */
static void nw_tick(struct win *w)
{
	if (!nw_drag)
		return;
	if (!button)
		nw_drag = 0;
	else if (nf_drag(nw_nf(), tbox_index(nw_nf(), mx - w->x - NFX - 4)))
		nw_field_part(w, NW.focus);
}

static void nw_up(struct win *w, int x, int y)
{
	int b = NW.held;

	nw_drag = 0;
	if (b < 0)
		return;
	NW.held = -1;
	nw_part(w, nw_bx[b] - 3, NBTN_Y - 3, nw_bx[b] + NBTN_W + 3, NBTN_Y + NBTN_H + 3);
	if (nw_in(x - w->x, y - w->y, nw_bx[b], NBTN_Y, NBTN_W, NBTN_H))
		nw_act(b);
}

static void nw_key(struct win *w, const char *k, int n)
{
	struct nf *t = nw_nf();
	int ch = (u8)k[0], x0, x1, i, used;

	if (ch == 'W' - '@' || ch == 'Q' - '@') {
		win_close(w);
		return;
	}
	if (ch == 'C' - '@' || ch == 'X' - '@') {	/* the selection, or the field's address */
		if (nf_sel(t, &x0, &x1) && ch == 'X' - '@')
			nf_cut(t);
		else if (x1 > x0)
			nf_copy(t);
		else {
			int fd = open("/tmp/.clipboard", O_WRONLY | O_CREAT | O_TRUNC, 0644);

			if (fd >= 0) {
				x0 = write(fd, t->s, t->len) == t->len;
				close(fd);
			}
		}
	} else if (ch == 'V' - '@') {		/* an address in: its digits and dots */
		char *p = slurp("/tmp/.clipboard"), a[16];
		int m = 0;

		for (; *p && m < 15; p++)
			if ((*p >= '0' && *p <= '9') || *p == '.')
				a[m++] = *p;
			else if (m)
				break;
		if (m)
			nf_insert(t, a, m);
	} else if (ch == '\r' || ch == '\n') {
		nw_act(NB_CONN);
		return;
	} else if (ch == '\t') {
		int was = NW.focus;

		NW.focus = (NW.focus + (shift_state() & 1 ? NF - 1 : 1)) % NF;	/* (Shift-Tab: back) */
		nf_all(nw_nf());
		nw_field_part(w, was);	/* (the one left: after, drawn as not the
					 * focus -- before, its caret was drawn
					 * again, and stayed) */
	} else
		for (i = 0; i < n; i += used ? used : 1) {	/* (an address: digits, dots) */
			ch = (u8)k[i];
			used = 1;
			if (ch >= ' ' && ch != 127 && !((ch >= '0' && ch <= '9') || ch == '.'))
				continue;
			nf_key(t, k + i, n - i, &used);
		}
	nw_field_part(w, NW.focus);	/* (only the field typed in) */
}

static void nw_close(struct win *w)
{
	nw_win = NULL;
}

static const struct win_ops nw_ops = { nw_draw, nw_key, nw_close, nw_click, nw_tick, NULL, nw_up,
	.app = "Network" };

/* the menu bar's network icon, every 2 s: drawn again if it's changed */
static void tray_check(void)
{
	static long long at;
	int on;

	if (loop_ms - at < 2000 && tray_shown >= 0)
		return;
	at = loop_ms;
	on = net_up();
	if (on != tray_shown) {
		tray_shown = on;
		repaint(R(TRAY_X, 0, TRAY_X + TRAY_W, MBH - 1));
	}
#ifdef SND_PANEL
	sntp_check(on);			/* (the clock from a time server, when it's time) */
#endif
}

static void network(void)
{
	struct win *w;
	int d;

	if (nw_win) {
		win_present(nw_win);
		return;
	}
	w = new_win(NW_W, NW_H, "Network", &nw_ops);
	if (!w)
		return;
	nw_win = w;
	NW.held = -1;
	/* what's connected now, else what's saved */
	if (live(1) >= 0)
		say_live();
	else if ((d = nw_floppy()) >= 0) {
		strcpy(NW.msg, "Reading the settings from the disk...");
		nw_load(d, 1);
	} else
		strcpy(NW.msg, "Not connected.");
	center_new(w);
	win_add(w);
	nw_mark();		/* (as drawn) */
}
#endif

/* ---- apps of their own: the SDK's (nugapp/, its wire nugapp/nugproto.h) ---- */

/*
 * A program built with the SDK runs as an app of the desktop's: started
 * here with two pipes (fds 3 and 4), it asks for windows and sends drawing
 * commands; each window keeps its picture here (1 bit a pixel, the
 * window's size), the commands drawn into it with the desktop's own
 * drawing (fb pointed at the picture), and what changed shown through
 * repaint. So a window uncovered is drawn at once, without the app, and
 * nothing here waits for it. The mouse and keys in its windows go to it.
 */
#ifdef PROFILE
#define NAPPC	5		/* (the Lisa: apps' memory, code too, moves and goes
				 * to the ProFile when short, so more fit) */
#else
#define NAPPC	6
#endif

struct appc {
	pid_t pid;
	pid_t was;			/* (gone: its pid, till it's reaped and told) */
	int reaped, st;			/* (reaped before its pipes said it went) */
	char name[24];			/* (for telling how it ended) */
	int opened;			/* it opened a window */
	int in, out;			/* its messages; ours to it */
	int n;
	char run[64];			/* a ProFile app's copy: deleted after */
	int acks;			/* NP_DIRECT answers come (a lease taken back) */
	int reading;			/* (in app_read: not to be read again inside) */
	char exe[64];			/* what it runs from */
	unsigned caps;			/* NPC_* (NP_CAPS: it sends NP_PRESENT) */
	int multi;			/* (NPF_MULTI: it allows several instances) */
	int clip_win;			/* NP_CLIP's window, or 0 (none) */
	struct rect clip;		/* NP_CLIP: drawing clipped to it (window's terms) */
#ifdef APPDISK
	char pfloc[80];			/* (from the ProFile: there, to try again) */
	char pfarg[170];
	int retried;
#endif
	u16 *buf;			/* NP_MAX bytes, while it runs (not in our
					 * bss: nugdesk's data, bss and stack are
					 * one block, kept under 32 KB) */
#ifdef APPMENUS
	u8 *menus;			/* its NP_MENUS (malloc'd), menus_len long */
	int menus_len, menus_gen;	/* (menus_gen: up each change) */
#endif
};

#define AW_NDIRTY	16
struct awin {
	struct appc *c;
	int id, pstride, down, lx, ly;
	u8 *pic;			/* NULL: drawn on the screen (NUG_REDRAWS) */
	struct rect dirty[AW_NDIRTY];	/* disjoint dirty rects to be shown */
	int ndirty;
	struct rect expose;		/* NUG_REDRAWS: to be drawn again by the app */
	int sized;			/* (just resized: it draws it all anyway) */
	int direct;			/* NPF_DIRECT: it would draw on the screen itself */
	int leased;			/* ...and may now, in lease (the content's rect) */
	struct rect lease;
	int moves, noptr;		/* NPF_MOVES, NPF_NOPTR */
	int mlx, mly;			/* (the last NE_MOVE's place) */
	long long mt;			/* (when: see aw_tick) */
	long long dt;			/* (the last NE_DRAG's time: the same) */
	short *hot;			/* (NP_HOT: x0 y0 x1 y1 shape, each; the
					 * window's terms) */
	int nhot;
	int busy;			/* (NP_BUSY: NPB_SHOW / NPB_BLOCK / NPB_GLOBAL) */
	short rcx, rcy;			/* (the last right-click, window's terms) */
};

/* an NE_MOVE held back (aw_tick): the loop's wait short till it's sent */
static int move_held;

static void app_context_menu(struct appc *c, struct win *w, const u8 *p, int len);

static struct appc appcs[NAPPC];
#ifdef APPDISK
static struct appc *last_app;		/* (app_launch's latest) */

static int pfc_busy(const char *path)
{
	int i;

	for (i = 0; i < NAPPC; i++)
		if ((appcs[i].pid || appcs[i].was) && !strcmp(appcs[i].exe, path))
			return 1;
	return 0;
}

static void pfc_orphan(const char *path)
{
	int i;

	for (i = 0; i < NAPPC; i++)
		if ((appcs[i].pid || appcs[i].was) && !strcmp(appcs[i].exe, path))
			strcpy(appcs[i].run, path);
}

/* a ProFile app started from its copy: where from, to try again */
static int app_launch(const char *path, const char *run);
static int app_launch_pf(const char *path, const char *run)
{
	int r, retried = run_retry;

	last_app = NULL;
	r = app_launch(path, run);
	if (r >= 0 && last_app) {
		strcpy(last_app->pfloc, run_loc);
		strcpy(last_app->pfarg, run_arg);
		last_app->retried = retried;
		launch_wait_done();	/* (Wait, till its first window) */
		if (pending_wait)
			launch_wait = pending_wait;
		else {
			char m[60] = "Opening ";

			strncat(m, last_app->name, 40);
			strcat(m, "...");
			launch_wait = wait_open(m);
		}
		pending_wait = NULL;
		launch_app = last_app;
		launch_t = now_ms();
	}
	return r;
}
#endif

static int is_app_file(const char *path)
{
	char t[8];
	int fd = open(path, O_RDONLY), ok_ = 0;

	if (fd < 0)
		return 0;
	if (lseek(fd, -8, SEEK_END) >= 0 && read(fd, t, 8) == 8)
		ok_ = !memcmp(t, NP_TRAILER, 8);
	close(fd);
	return ok_;
}

static void app_send(struct appc *c, int op, int id, const short *f, int nf, const void *d, int len)
{
	u8 m[4 + 2 * 8 + 256];
	int total = 4 + 2 * nf + len, i;

	if (!c || c->out < 0 || total > (int)sizeof(m))
		return;
	m[0] = total >> 8;
	m[1] = total;
	m[2] = op;
	m[3] = id;
	for (i = 0; i < nf; i++) {
		m[4 + 2 * i] = f[i] >> 8;
		m[5 + 2 * i] = f[i];
	}
	memcpy(m + 4 + 2 * nf, d, len);
	write(c->out, m, total);	/* (non-blocking: a full pipe drops it) */
}

#ifdef APPDISK
/* how a request the app made went (NE_DONE): 1 done */
static void app_done(struct appc *c, int okay)
{
	short f[1] = { okay };

	app_send(c, NE_DONE, 0, f, 1, NULL, 0);
}
#endif

static void aw_expose(struct awin *a, struct rect r)
{
	a->expose = r_empty(a->expose) ? r : R(min(a->expose.x0, r.x0), min(a->expose.y0, r.y0),
					       max(a->expose.x1, r.x1), max(a->expose.y1, r.y1));
}

/* its picture, onto the screen (r: within its content); with none
 * (NUG_REDRAWS), white, and the app asked to draw it again */
static void aw_draw(struct win *w, struct rect r)
{
	struct awin *a = w->data;
	int y, b0 = (r.x0 - w->x) >> 3, b1 = (r.x1 - 1 - w->x) >> 3, b;
	u8 m0 = 0xff >> ((r.x0 - w->x) & 7), m1 = 0xff << (7 - ((r.x1 - 1 - w->x) & 7));

	if (r_empty(r))
		return;
	if (!a->pic) {
		fill(r.x0, r.y0, r.x1, r.y1, WHITE);
		aw_expose(a, R(r.x0 - w->x, r.y0 - w->y, r.x1 - w->x, r.y1 - w->y));
		return;
	}
	if (b0 == b1)
		m0 &= m1;
	{
		/* (a row's middle copied whole, not a byte at a time: an app's
		 * window scrolled, the most of the desktop's time) */
		const u8 *s = a->pic + (r.y0 - w->y) * a->pstride;
		u8 *d = fb + r.y0 * STRIDE + (w->x >> 3);

		(void)b;
		for (y = r.y0; y < r.y1; y++, s += a->pstride, d += STRIDE) {
			d[b0] = (d[b0] & ~m0) | (s[b0] & m0);
			if (b0 != b1) {
				if (b1 - b0 > 1)
					memcpy(d + b0 + 1, s + b0 + 1, b1 - b0 - 1);
				d[b1] = (d[b1] & ~m1) | (s[b1] & m1);
			}
		}
	}
}

static int aw_pic(struct win *w)
{
	struct awin *a = w->data;

	free(a->pic);
	a->pstride = (w->w + 7) >> 3;
	a->pic = calloc(1, a->pstride * w->h);	/* (white) */
	return a->pic ? 0 : -1;
}

/*
 * A NUG_REDRAWS window's 1-bit picture is 7-19 KB. On a machine with RAM to
 * spare, keep one anyway: uncovering is instant (no white flash and no ask to
 * redraw), and redraws can be composed in the picture and shown in one go.
 * On a tight machine (the Plus, the Lisa) keep none, as before.
 */
#define AW_PIC_ROOM	(192 * 1024)
static int aw_auto_pic(struct win *w)
{
	long sz = ((long)(w->w + 7) >> 3) * w->h, fr = mem_avail();

	if (fr < 0 || fr < sz + AW_PIC_ROOM)
		return -1;
	return aw_pic(w);
}

static int win_fast_draw(struct win *w)
{
	if (w->ops != &aw_ops)
		return 1;
	return ((struct awin *)w->data)->pic != NULL;
}

static void aw_send_bounds(struct win *w)
{
	struct awin *a = w->data;
	short f[5] = { w->x, w->y, w->w, w->h, w->zoomed ? 1 : 0 };

	if (a->c)
		app_send(a->c, NE_BOUNDS, a->id, f, 5, NULL, 0);
}

static void aw_moved(struct win *w)
{
	aw_send_bounds(w);
}

static void aw_resized(struct win *w)
{
	struct awin *a = w->data;
	short f[2] = { w->w, w->h };

	a->ndirty = 0;
	a->expose = R(0, 0, 0, 0);
	if (a->pic)
		aw_pic(w);
	else
		a->sized = 1;		/* (NE_SIZE: it draws everything) */
	app_send(a->c, NE_SIZE, a->id, f, 2, NULL, 0);
	aw_send_bounds(w);
}

static void lease_off(struct win *w);
static void ptr_pick(void);

static void aw_close(struct win *w)
{
	struct awin *a = w->data;

	/* (its lease back first, the app's answer waited for: closed and the
	 * desktop drawn where it was, a game still drawing on the screen
	 * itself left its last frames there) */
	lease_off(w);
	if (a->c && a->c->clip_win == a->id)
		a->c->clip_win = 0;
	a->ndirty = 0;
	a->busy = 0;
	app_send(a->c, NE_CLOSED, a->id, NULL, 0, NULL, 0);
	if (a->nhot && r_in(w_content(w), mx, my))
		ptr_shape(0);		/* (the arrow: picked again as it moves) */
	free(a->hot);
	free(a->pic);
	free(a);
	ptr_pick();
}

/* a line of the disk helper's answer, to the app that asked (NP_DISK) */
static void app_disk_k(const char *a, int i)
{
	app_send(&appcs[i], NE_DISK, 0, NULL, 0, a, min((int)strlen(a), 250));
}

/* the close box (or Option-W): closed, or (WF_ASKCLOSE) its app asked */
static void try_close(struct win *w)
{
#ifdef EDITOR
	if (w->ops == &ne_ops) {	/* (a document: "Save changes?" first) */
		ne_use(w);
		may_close(then_close);
		return;
	}
#endif
	if (w->flags & WF_ASKCLOSE) {
		struct awin *a = w->data;
		short f[1] = { 1 };

		app_send(a->c, NE_CLOSED, a->id, f, 1, NULL, 0);
		return;
	}
	win_close(w);
}

static void aw_click(struct win *w, int x, int y, int dbl)
{
	struct awin *a = w->data;
	short f[3] = { x, y, dbl ? 2 : 1 };

	if (a->busy & NPB_BLOCK)
		return;
	a->down = 1;
	a->lx = a->rcx = x;
	a->ly = a->rcy = y;
	app_send(a->c, NE_DOWN, a->id, f, 3, NULL, 0);
}

static void aw_up(struct win *w, int x, int y)
{
	struct awin *a = w->data;
	short f[2] = { mx - w->x, my - w->y };

	if (!a->down)
		return;
	a->down = 0;
	app_send(a->c, NE_UP, a->id, f, 2, NULL, 0);
}

/*
 * Does an app's window need the loop's tick soon: an expose to send. (Not
 * otherwise: with any app open the desktop woke every 150 ms for nothing,
 * some 7% of the processor, typing's too. Its moves wake the loop anyway.)
 */
static int aw_due(struct win *w)
{
	struct awin *a = w->data;

	return !r_empty(a->expose);
}

static void aw_tick(struct win *w)
{
	struct awin *a = w->data;
	short f[2] = { mx - w->x, my - w->y };

	if (!r_empty(a->expose) && !quiet()) {
		short e[4] = { a->expose.x0, a->expose.y0, a->expose.x1, a->expose.y1 };

		if (!a->sized)
			app_send(a->c, NE_EXPOSE, a->id, e, 4, NULL, 0);
		a->expose = R(0, 0, 0, 0);
	}
	a->sized = 0;

	/* (the button up: its moves, to an app that follows them in front, or
	 * draws the pointer itself, leased) */
	if (!a->down && (f[0] != a->mlx || f[1] != a->mly) &&
	    ((a->moves && nwins && wins[nwins - 1] == w) || (a->leased && !a->noptr && !kc_draws()))) {
		/* (a game with no pointer over it -- Bricks' paddle -- draws a
		 * frame at most each 40 ms: its moves at most each 30, the last
		 * where it stopped. A hand's mouse is ~60 a second, each a wake
		 * of the game and a switch to it and back: the machine was all
		 * kernel, and the desktop's own pointer lagged) */
		long long t = 0;

		if (a->noptr && (t = blank_ms()) - a->mt < 30) {
			move_held = 1;
			return;
		}
		a->mt = t;
		a->mlx = f[0];
		a->mly = f[1];
		app_send(a->c, NE_MOVE, a->id, f, 2, NULL, 0);
	}
	if (!a->down || (f[0] == a->lx && f[1] == a->ly))
		return;
	/* (a drag's too at most each 30 ms, the last where it stopped: each
	 * one the game's wake and a switch there and back -- on the Plus a
	 * card dragged in Solitaire was mostly that, and jerky) */
	{
		long long t = blank_ms();	/* (by the blanks: the clock's 40 ms steps
						 * made it each 40 or 80 -- a fast drag a jump
						 * or two) */

		if (t - a->dt < 30) {
			move_held = 1;
			return;
		}
		a->dt = t;
	}
	a->lx = f[0];
	a->ly = f[1];
	app_send(a->c, NE_DRAG, a->id, f, 2, NULL, 0);
}

static void aw_key(struct win *w, const char *s, int n)
{
	struct awin *a = w->data;

	while (n > 0) {
		int k = n > 32 ? 32 : n;

		app_send(a->c, NE_KEY, a->id, NULL, 0, s, k);
		s += k;
		n -= k;
	}
}

static void aw_context(struct win *w, int x, int y)
{
	struct awin *a = w->data;
	short f[2] = { x, y };

	if (a->busy & NPB_BLOCK)
		return;
	a->rcx = x;
	a->rcy = y;
	if (a->c)
		app_send(a->c, NE_CONTEXT, a->id, f, 2, NULL, 0);
}

static const struct win_ops aw_ops = {
	.draw = aw_draw, .key = aw_key, .close = aw_close, .click = aw_click,
	.tick = aw_tick, .resized = aw_resized, .up = aw_up, .moved = aw_moved,
	.right = aw_context
};

#ifdef APPMENUS
static int over_bar(void);
#endif

/* the pointer's shape where it is: over an app's window, its NP_HOT's; over
 * the bar between the sides' windows (or it dragged), left and right */
static void ptr_pick(void)
{
	int i, j, k = 0;

	if (launch_busy_until) {
		if (now_ms() < launch_busy_until) {
			ptr_shape(4);
			return;
		}
		launch_busy_until = 0;
	}
	for (i = 0; i < nwins; i++) {
		if (wins[i]->ops == &aw_ops) {
			struct awin *a = wins[i]->data;

			if (a && (a->busy & NPB_GLOBAL)) {
				ptr_shape(4);
				return;
			}
		}
	}
	if (dock_edit) {
		ptr_shape(0);
		return;
	}
	if (dock_visible() && dock_n > 0 && r_in(dock_full_rect(), mx, my) && open_menu < 0) {
		ptr_shape(0);
		return;
	}
	for (i = nwins - 1; i >= 0 && open_menu < 0; i--) {
		struct win *w = wins[i];

		if (w->tile || !r_in(w_outer(w), mx, my))
			continue;
		if (w->ops == &aw_ops && !w->shaded && r_in(w_content(w), mx, my)) {
			struct awin *a = w->data;
			int x = mx - w->x, y = my - w->y;

			if (a->busy & (NPB_SHOW | NPB_BLOCK)) {
				k = 4;
				break;
			}
			for (j = 0; j < a->nhot; j++) {
				const short *h = a->hot + 5 * j;

				if (x >= h[0] && y >= h[1] && x < h[2] && y < h[3]) {
					k = (h[4] >= 0 && h[4] <= 2) || h[4] == 4 ? h[4] : 0;
					break;
				}
			}
		}
		break;
	}
#ifdef APPMENUS
	if (open_menu < 0 && over_bar())
		k = 3;
#endif
	ptr_shape(k);
}

#ifdef APPMENUS
/* ---- the menu bar: the front app's menus (its NP_MENUS), as on the Mac ---- */

static struct appc *bar_app;		/* whose menus are in the bar (NULL: ours) */
static int bar_term;			/* (a terminal's: the Terminal's menus) */
static int bar_gen;
static char bar_tbuf[NBAR][16];

/* the app in front: its window on top, and the desktop not clicked since */
static struct appc *front_app(void)
{
	struct win *w = front();

	if (desk_focused() || !w || w->ops != &aw_ops)
		return NULL;
	return ((struct awin *)w->data)->c;
}

static const u8 *am_next(const u8 *p)
{
	return p + (p[0] == NPM_MENU ? 2 + p[1] : 5 + p[4]);
}

/* a terminal in front (the desktop not clicked since) */
static int front_term(void)
{
	struct win *w = front();

	return !desk_focused() && w && w->ops == &term_ops;
}

/* a built-in app's window in front (NugEdit, Settings...): its
 * name and menus the menu bar's, as an app's */
static const struct win_ops *bar_bops;

static struct win *front_builtin(void)
{
	struct win *w = front();

	return !desk_focused() && w && w->ops->app ? w : NULL;
}

static const struct win_ops *front_builtin_ops(void)
{
	struct win *w = front_builtin();

	return w ? w->ops : NULL;
}

/* the titles for what's in front, and where they go */
static void bar_set(void)
{
	struct appc *c = front_app();
	int i, k = 0, term = !c && front_term();
	struct win *bw = c || term ? NULL : front_builtin();

	nbar = 0;
	mtitles[nbar] = NULL;
	bar_k[nbar++] = 0;
	if (c || term || bw) {
		mtitles[nbar] = c ? c->name : term ? "NugTerm" : bw->ops->app;
		bar_k[nbar++] = BK_SWITCH;
	}
	if (bw) {
		for (i = 0; bw->ops->mnames && bw->ops->mnames[i] && nbar < NBAR - 1; i++) {
			mtitles[nbar] = bw->ops->mnames[i];
			bar_k[nbar++] = BK_WIN | i;
		}
	} else if (term) {
		mtitles[nbar] = "File";
		bar_k[nbar++] = BK_TERM | 0;
		mtitles[nbar] = "Edit";
		bar_k[nbar++] = BK_TERM | 1;
		mtitles[nbar] = "View";
		bar_k[nbar++] = BK_TERM | 2;
	} else if (c && c->menus) {
		const u8 *p = c->menus, *e = p + c->menus_len;

		for (; p < e && nbar < NBAR - 1; p = am_next(p))
			if (p[0] == NPM_MENU) {
				int l = min(p[1], (int)sizeof(bar_tbuf[0]) - 1);

				/* empty title: application-menu extras (under About) */
				if (l == 0) {
					k++;
					continue;
				}
				memcpy(bar_tbuf[nbar], p + 2, l);
				bar_tbuf[nbar][l] = 0;
				mtitles[nbar] = bar_tbuf[nbar];
				bar_k[nbar++] = BK_APP | k++;
			}
	} else
		for (i = 1; i < NMENUS; i++) {
			mtitles[nbar] = desk_titles[i];
			bar_k[nbar++] = i;
		}
	bar_app = c;
	bar_term = term;
	menu_pre_next = 0;		/* (its menus to draw ahead: menu_prerender) */
	bar_bops = bw ? bw->ops : NULL;
	bar_gen = c ? c->menus_gen : 0;
	layout_bar();
}

/* (each loop, no menu open: the bar again if what's in front has changed) */
static void bar_check(void)
{
	struct appc *c = front_app();
	struct rect old = clip;

	if (saver_on)
		return;
	if (open_menu >= 0 || (c == bar_app && (!c || c->menus_gen == bar_gen) &&
				(c || front_term() == bar_term) &&
				(c || bar_term || front_builtin_ops() == bar_bops)))
		return;
	bar_set();
	ptr_hide_r(R(0, 0, SW, MBH));
	clip = R(0, 0, SW, MBH);
	draw_menubar();
	clip = old;
}

/* the front app's menu m, as items */
static void app_menu_build(int m)
{
	struct appc *c = bar_app;
	const u8 *p, *e;
	int k = -1, i = 0;

	if (!c || !c->menus)
		return;
	for (p = c->menus, e = p + c->menus_len; p < e; p = am_next(p)) {
		char l[32];
		int n;

		if (p[0] == NPM_MENU) {
			k++;
			i = 0;
			continue;
		}
		if (k == m) {
			n = min(p[4], (int)sizeof(l) - 1);
			memcpy(l, p + 5, n);
			l[n] = 0;
			add_mitem(l, n ? A_APPITEM : A_NONE, i, n && (p[3] & NPM_ON));
			if (menu_n) {
				mitems[menu_n - 1].key = p[2];
				mitems[menu_n - 1].check = (p[3] & NPM_CHECK) != 0;
			}
		}
		i++;
	}
}

/* c's top window (minimized or not), or NULL */
static struct win *app_top(struct appc *c, int tiles)
{
	int i;

	for (i = nwins - 1; i >= 0; i--)
		if (wins[i]->ops == &aw_ops && ((struct awin *)wins[i]->data)->c == c &&
		    (tiles || (!wins[i]->tile && !wins[i]->shaded)))
			return wins[i];
	return NULL;
}

/* an item of c's chosen: Close and Quit ours (as close boxes), the rest its */
static void app_choose(struct appc *c, int id)
{
	struct win *w = app_top(c, 0);

	if (id == NPM_CLOSE) {
		if (w)
			try_close(w);
		return;
	}
	if (id == NPM_QUIT) {
		struct win *ws[NAPPC * NP_MAXWIN];
		int i, n = 0;

		for (i = 0; i < nwins && n < (int)(sizeof(ws) / sizeof(ws[0])); i++)
			if (wins[i]->ops == &aw_ops && ((struct awin *)wins[i]->data)->c == c)
				ws[n++] = wins[i];
		if (!n && c->pid)
			kill(c->pid, SIGTERM);
		while (n-- > 0) {		/* (each still there: a close may close others) */
			for (i = 0; i < nwins && wins[i] != ws[n]; i++)
				;
			if (i < nwins)
				try_close(ws[n]);
		}
		return;
	}
	{
		short f[1] = { id };

		app_send(c, NE_MENU, w ? ((struct awin *)w->data)->id : 0, f, 1, NULL, 0);
	}
}

/* item i of the bar's title t (an app's menu) chosen */
static void app_item(int t, int i)
{
	struct appc *c = bar_app;
	const u8 *p, *e;
	int k = -1, j = 0, m = bar_k[t] & 0x3f;

	if (!c || !c->menus)
		return;
	for (p = c->menus, e = p + c->menus_len; p < e; p = am_next(p)) {
		if (p[0] == NPM_MENU) {
			k++;
			j = 0;
			continue;
		}
		if (k == m && j == i) {
			if (p[3] & NPM_ON)
				app_choose(c, p[0] << 8 | p[1]);
			return;
		}
		j++;
	}
}

/* title t a moment black, as a Command-key chooses from its menu */
static void title_flash(int t)
{
	struct rect old = clip;

	clip = R(0, 0, SW, MBH);
	ptr_hide_r(R(0, 0, SW, MBH));
	if (t < nbar) {
		draw_title(t, 1);
		usleep(60000);
		draw_title(t, 0);
	}
	clip = old;
}

static void app_minimize(struct appc *c);

/* Command-Q, -M: the application menu's Quit, Minimize */
static void app_flash_name(struct appc *c, int key)
{
	if (c != bar_app)
		bar_set();
	title_flash(1);
	if (key == 'Q')
		app_choose(c, NPM_QUIT);
	else
		app_minimize(c);
}

/* a Command-key (Ctrl: the letter's control code) of the front app's items:
 * chosen, its menu's title flashed; 0 if none of its items has it on */
static int app_key(int ch)
{
	struct appc *c = front_app();
	const u8 *p, *e;
	int key, t = 1, app_extra = 0;

	if (!c || ch < 1 || ch > 26 || ch == 8 || ch == 9 || ch == 10 || ch == 13)
		return 0;
	key = 'A' + ch - 1;
	for (p = c->menus, e = p + c->menus_len; p && p < e; p = am_next(p)) {
		if (p[0] == NPM_MENU) {
			app_extra = (p[1] == 0);	/* empty title: under About */
			if (!app_extra)
				t++;
			continue;
		}
		if (p[2] == key && (p[3] & NPM_ON)) {
			if (c != bar_app)
				bar_set();
			title_flash(app_extra ? 1 : t);
			app_choose(c, p[0] << 8 | p[1]);
			return 1;
		}
	}
	if (key == 'Q' || key == 'M') {	/* Quit, Minimize: the application menu's */
		app_flash_name(c, key);
		return 1;
	}
	return 0;
}

static struct win *app_menu_win(void);

/* the application menu: About, Maximize, Minimize, Quit -- the app's in front, or
 * the terminals' (no Command-keys there: Command is the shell's Control) */
static void switch_menu(void)
{
	const char *name = bar_app ? bar_app->name : bar_bops ? bar_bops->app : "NugTerm";
	char l[40];
	int extras = 0;

	strcpy(l, "About ");
	strncat(l, name, sizeof(l) - 10);
	strcat(l, "...");
	add_mitem(l, A_APPSW, 0xfd, 1);
	add_mitem("", A_NONE, 0, 0);		/* (a line under About) */
	if (!bar_app && !bar_bops) {
		add_mitem("Settings...", A_TERMITEM, TI_SETTINGS, 1);
		add_mitem("", A_NONE, 0, 0);
	}
	/* app's NUG_APP items (empty-title menu): under About, before Maximize */
	if (bar_app && bar_app->menus) {
		const u8 *p = bar_app->menus, *e = p + bar_app->menus_len;
		int in = 0;

		for (; p < e; p = am_next(p)) {
			if (p[0] == NPM_MENU) {
				in = (p[1] == 0);
				continue;
			}
			if (!in)
				continue;
			{
				char lab[32];
				int n = min(p[4], (int)sizeof(lab) - 1);
				int id = (p[0] << 8) | p[1];

				memcpy(lab, p + 5, n);
				lab[n] = 0;
				if (!n)
					add_mitem("", A_NONE, 0, 0);
				else {
					add_mitem(lab, A_APPSW, id, (p[3] & NPM_ON) != 0);
					if (menu_n) {
						mitems[menu_n - 1].key = p[2];
						mitems[menu_n - 1].check = (p[3] & NPM_CHECK) != 0;
					}
				}
				extras = 1;
			}
		}
	}
	if (extras)
		add_mitem("", A_NONE, 0, 0);
	{
		struct win *w = app_menu_win();

		add_mitem(w && w->zoomed ? "Restore Size" : "Maximize", A_APPSW, 0xfb,
			  w && (w->flags & (WF_GROW | WF_OWNGROW)));
		add_mitem("Minimize", A_APPSW, 0xfc, can_minimize(w));
	}
	if (bar_app)
		mitems[menu_n - 1].key = 'M';
	add_mitem("", A_NONE, 0, 0);
	strcpy(l, "Quit ");
	strncat(l, name, sizeof(l) - 6);
	add_mitem(l, A_APPSW, 0xfe, 1);
	if (bar_app)
		mitems[menu_n - 1].key = 'Q';
}

/* the window the application menu's Minimize and Maximize are for */
static struct win *app_menu_win(void)
{
	struct win *w;

	if (bar_bops)
		return front_builtin();
	if (bar_app)
		return app_top(bar_app, 0);
	return (w = front()) && w->ops == &term_ops ? w : NULL;
}

/*
 * A window that can be resized: as big as the screen below the menu bar
 * (its sides' frame just off the screen, as the Mac's zoom), or,
 * maximized already, back where and as it was.
 */
static void maximize(struct win *w)
{
	struct rect was;

	if (!w || w->tile || w->shaded || !(w->flags & (WF_GROW | WF_OWNGROW)))
		return;
	was = w_outer(w);
	w->side = 0;
	if (w->zoomed) {
		w->x = w->zx, w->y = w->zy, w->w = w->zw, w->h = w->zh;
		w->zoomed = 0;
	} else {
		w->zx = w->x, w->zy = w->y, w->zw = w->w, w->zh = w->h;
		w->x = 0;
		w->w = SW;
		w->zoomed = 1;
		if (w_notitle(w)) {
			w->y = MBH;
			w->h = SH - MBH;
		} else {
			w->y = MBH + TOP;
			w->h = SH - w->y - grow_h(w) - 1;
		}
	}
	if (w->ops->resized)
		w->ops->resized(w);
	repaint(w_outer(w));
	repaint_minus(was, w_outer(w));
}

/*
 * A window that can be resized, let go of with the pointer at the screen's
 * left or right edge (side 1, 2): that half of the screen below the menu
 * bar, the two halves' frames one line in the middle, the outer side's
 * just off the screen (as maximized). As maximized: Restore Size puts it
 * back where and as it was.
 */
/*
 * The two halves: split_x the right one's content's left (on a byte), the
 * left one's right frame 3 before it; between the two frames the bar, a
 * gray pixel wide, drawn as the desktop's (in the gap: no window's) -- when
 * there's a window at each side, it's dragged (the bar or either frame
 * beside it) to move the split, each side's windows made wider or narrower
 * with it.
 */
static int split_x = SW / 2, bar_shown = -1;	/* (bar_shown: its x drawn, -1 none) */
static int bar_drag, bar_dx, bar_nx;		/* (dragged: its outline at bar_nx) */

#define BAR_GAP		3			/* (the left frame to the right content) */

/* (a window at that side, showing -- not w; NULL none) */
static struct win *side_win(int side, struct win *not)
{
	int i;

	for (i = nwins - 1; i >= 0; i--)
		if (wins[i]->side == side && !wins[i]->tile && !wins[i]->shaded && wins[i] != not)
			return wins[i];
	return NULL;
}

static struct rect bar_rect(int x)
{
	return R(x - BAR_GAP + 1, MBH, x - 1, SH);
}

/* (the pointer on the bar or a frame beside it -- no other window in front
 * of it there -- or dragging it) */
static int over_bar(void)
{
	int i;

	if (bar_drag)
		return 1;
	if (bar_shown < 0 || !r_in(R(bar_shown - BAR_GAP, MBH, bar_shown, SH), mx, my))
		return 0;
	for (i = nwins - 1; i >= 0; i--)
		if (!wins[i]->tile && !wins[i]->shaded && r_in(w_outer(wins[i]), mx, my))
			return wins[i]->side != 0;
	return 1;
}

static void bar_draw(void)
{
	struct rect b, old = clip;
	int y, cy;

	if (bar_shown < 0)
		return;
	b = bar_rect(bar_shown);
	clip = r_and(clip, b);
	if (!r_empty(clip)) {
		fill(b.x0, b.y0, b.x1, b.y1, GRAY);
		cy = (b.y0 + b.y1) / 2;		/* (at its middle a darker gray: a grip) */
		for (y = cy - 9; y < cy + 9; y += 2)
			fill(b.x0, y, b.x1, y + 1, BLACK);
	}
	clip = old;
}

/* (the bar drawn, or taken away, as the windows are now) */
static void split_check(void)
{
	int now = side_win(1, NULL) && side_win(2, NULL) ? split_x : -1, was = bar_shown;

	if (now == was || dragging || sizing || bar_drag)
		return;
	bar_shown = now;
	if (was >= 0)
		repaint(bar_rect(was));
	if (now >= 0)
		repaint(bar_rect(now));
}

/* (w at its side, as split_x has it) */
static void side_place(struct win *w)
{
	w->x = w->side == 1 ? 0 : split_x;
	w->y = MBH + TOP;
	w->w = w->side == 1 ? split_x - BAR_GAP : SW - split_x;
	w->h = SH - w->y - grow_h(w) - 1;
	w->w = max(w->w, w->minw);
	w->h = max(w->h, w->minh);
}

static void tile_half(struct win *w, int side)
{
	struct rect was = w_outer(w);

	if (!w->zoomed)
		w->zx = w->x, w->zy = w->y, w->zw = w->w, w->zh = w->h;
	if (!side_win(1, w) && !side_win(2, w))	/* (none else at a side: halves again) */
		split_x = SW / 2;
	w->side = side;
	side_place(w);
	w->zoomed = 1;
	if (w->ops->resized)
		w->ops->resized(w);
	repaint(w_outer(w));
	repaint_minus(was, w_outer(w));
	split_check();
}

/* the bar let go at x: each side's windows (the minimized too, for when
 * they're back) to it */
static void split_to(int x)
{
	int i;

	if (x == split_x)
		return;
	split_x = x;
	for (i = 0; i < nwins; i++)
		if (wins[i]->side) {
			side_place(wins[i]);
			if (wins[i]->ops->resized)
				wins[i]->ops->resized(wins[i]);
		}
	bar_shown = split_x;
	repaint(R(0, MBH, SW, SH));	/* (both halves and the bar: drawn aside, put at once) */
}

/* (the bar's x for the pointer at mx: on a byte, each side's windows no
 * narrower than they may be) */
static int bar_at(int x)
{
	int lo = 64, hi = SW - 64, i;

	x = (x + 4) & ~7;
	for (i = 0; i < nwins; i++)
		if (wins[i]->side == 1)
			lo = max(lo, wins[i]->minw + BAR_GAP);
		else if (wins[i]->side == 2)
			hi = min(hi, SW - wins[i]->minw);
	return x < lo ? (lo + 7) & ~7 : x > hi ? hi & ~7 : x;
}

/* c's window in front, minimized */
static void app_minimize(struct appc *c)
{
	struct win *w = app_top(c, 0);

	if (w)
		minimize(w);
}

static void term_about(void)
{
	/* (an alert: four lines, 47 characters each, at most) */
	alert("NugTerm\n"
	      "Nugget Linux's own, built into the desktop:\n"
	      "a shell (BusyBox's) in a window. Command-C\n"
	      "stops a command (Command is the Control key).",
	      "OK", NULL, NULL);
}

/* every terminal closed */
static void term_quit_all(void)
{
	int i;

	for (i = nwins - 1; i >= 0; i--)
		if (i < nwins && wins[i]->ops == &term_ops)
			try_close(wins[i]);
}

static void app_switch(int i)
{
	struct win *w;

	if (bar_bops) {			/* a built-in app's */
		struct win *f = front_builtin();
		char m[80];
		int k;

		if (i == 0xfd) {
			m[0] = 0;
			cat(m, sizeof(m), bar_bops->app, "\nNugget Linux's own, built into the desktop.",
			    (char *)0);
			alert(m, "OK", NULL, NULL);
		} else if (i == 0xfc && f)
			minimize(f);
		else if (i == 0xfb)
			maximize(f);
		else if (i == 0xfe)	/* (each of its windows: an editor asks first) */
			for (k = nwins - 1; k >= 0; k--)
				if (k < nwins && wins[k]->ops == bar_bops)
					try_close(wins[k]);
		return;
	}
	/* Maximize / Minimize / Quit use 0xfb..0xfe — handle them before the
	 * NUG_APP catch-all (ids < NPM_STD), or Quit would be sent to the app
	 * as a menu event and do nothing (Command-Q still worked via NPM_QUIT). */
	if (i == 0xfd) {		/* About: the app's own box (the SDK's) */
		if (bar_app) {
			short f[1] = { NPM_ABOUT };

			w = app_top(bar_app, 0);
			app_send(bar_app, NE_MENU, w ? ((struct awin *)w->data)->id : 0, f, 1,
				 bar_app->name, strlen(bar_app->name));
		} else
			term_about();
	} else if (i == 0xfb) {		/* Maximize, or back */
		maximize(app_menu_win());
	} else if (i == 0xfc) {		/* Minimize */
		if (bar_app)
			app_minimize(bar_app);
		else if ((w = front()) && w->ops == &term_ops)
			minimize(w);
	} else if (i == 0xfe) {		/* Quit */
		if (bar_app)
			app_choose(bar_app, NPM_QUIT);
		else
			term_quit_all();
	} else if (i < NPM_STD && bar_app) {	/* NUG_APP item under About */
		app_choose(bar_app, i);
	}
}

/* the most rows and columns that fit on the screen */
static int nt_max_rows(void) { return min(TROWS, (SH - MBH - TOP - CYGROW - TTABH - 2) / FH); }
static int nt_max_cols(void) { return min(TCOLS, (SW - 2 - TSBW) / FW); }

static void term_menu_build(int m)
{
	struct win *w = front();
	struct term *t = w && w->ops == &term_ops ? w->data : NULL;
	char l[16], *p;

	if (m == 0) {
		add_mitem("New Tab", A_TERMITEM, TI_NEWTAB, t && t->grp && t->grp->ntabs < NTABS);
		add_mitem("Close Tab", A_TERMITEM, TI_CLOSETAB, t != NULL);
		add_mitem("", A_NONE, 0, 0);
		add_mitem("New NugTerm", A_TERMITEM, TI_NEW, 1);
#ifdef EDITOR
		add_mitem("Save Text As...", A_TERMITEM, TI_SAVE, t != NULL);
#endif
		add_mitem("", A_NONE, 0, 0);
		add_mitem("Close", A_TERMITEM, TI_CLOSE, 1);
	} else if (m == 1) {
		add_mitem("Copy", A_TERMITEM, TI_COPY, t && t->sel_on);
		add_mitem("Copy Screen", A_TERMITEM, TI_COPYSCR, t != NULL);
		add_mitem("Paste", A_TERMITEM, TI_PASTE, !access("/tmp/.clipboard", F_OK));
		add_mitem("Select All", A_TERMITEM, TI_ALL, t != NULL);
	} else {
		p = put_num(put_str(l, "80 x "), min(24, nt_max_rows()), 0);
		*p = 0;
		add_mitem(l, A_TERMITEM, TI_SIZE1, t != NULL);
		add_mitem("80 x 20", A_TERMITEM, TI_SIZE2, t != NULL);
		add_mitem("Largest", A_TERMITEM, TI_SIZE3, t != NULL);
		add_mitem("", A_NONE, 0, 0);
		add_mitem("Clear Screen", A_TERMITEM, TI_CLEAR, t != NULL);
		add_mitem("Clear Scrollback", A_TERMITEM, TI_CLEARSB, t && t->nsb);
		add_mitem("Reset", A_TERMITEM, TI_RESET, t != NULL);
		add_mitem("", A_NONE, 0, 0);
#ifdef MACPLUS
		add_mitem("Beep on Bell", A_TERMITEM, TI_BELL, 1);
		mitems[menu_n - 1].check = nt_bell;
#endif
		add_mitem("Underline Cursor", A_TERMITEM, TI_UNDER, 1);
		mitems[menu_n - 1].check = nt_under;
		add_mitem("Scroll to Bottom on Typing", A_TERMITEM, TI_JUMP, 1);
		mitems[menu_n - 1].check = nt_jump;
		add_mitem("", A_NONE, 0, 0);
		add_mitem("White on Black", A_TERMITEM, TI_DARK, 1);
		mitems[menu_n - 1].check = nt_dark;
		add_mitem("Bold for Bold and Color", A_TERMITEM, TI_BOLD, 1);
		mitems[menu_n - 1].check = nt_bold;
		add_mitem("Translucent Background", A_TERMITEM, TI_GLASS, 1);
		mitems[menu_n - 1].check = nt_glass;
	}
}

/* a built-in app's menu m (NugEdit's File, Edit): its window's own, built
 * as its strip would, chosen through it */
static int bar_win_m;

static void win_menu_build(int m)
{
	struct win *w = front_builtin();
	int x, y, i;

	if (!w || !w->ops->menus)
		return;
	w->ops->menus->build(w, m, &x, &y);
	for (i = 0; i < menu_n; i++)
		if (mitems[i].label[0])
			mitems[i].action = A_WINITEM;
	bar_win_m = m;
}

static void win_item(int i)
{
	struct win *w = front_builtin();

	if (w && w->ops->menus)
		w->ops->menus->choose(w, bar_win_m, i);
}

/* the text from line L0 to (not with) position e, its lines' trailing
 * blanks off, into fd (the selection's: from position a) */
static void term_text(struct term *t, int fd, unsigned long a, unsigned long e)
{
	char buf[TCOLS + 1];
	unsigned long L;

	for (L = a / 128; L <= e / 128; L++) {
		int c0 = L == a / 128 ? (int)(a % 128) : 0, c1, n = t_line(t, L, buf);

		if (n < 0)
			continue;
		t_plain(buf, n);
		c1 = L == e / 128 ? min(n, (int)(e % 128)) : n;
		if (L > a / 128)
			write(fd, "\n", 1);
		if (c1 > c0)
			write(fd, buf + c0, c1 - c0);
	}
}

/* the first and last positions of everything kept (the screen's blank
 * rows at the bottom left out) */
static void term_all(struct term *t, unsigned long *a, unsigned long *e)
{
	char buf[TCOLS];
	int r = t->rows - 1, n = 0;

	while (r > 0 && (n = t_line(t, t->sb_total + r, buf)) <= 0)
		r--;
	if (r == 0)
		n = max(0, t_line(t, t->sb_total, buf));
	*a = (t->sb_total - t->nsb) * 128;
	*e = (t->sb_total + r) * 128 + n;
}

#ifdef EDITOR
/* Save Text As: the whole of it, onto the RAM disk or a Mac disk */
static void nt_saved(const char *a, int d)
{
	char wy[100], m[160];

	unlink("/tmp/.ntsave");
	if (ok(a)) {
		char n[2] = { '0' + d, 0 };

		hfs_ask(NULL, 0, "f", n, NULL);		/* (written out) */
		refresh_vol(2 + d);
		return;
	}
	m[0] = 0;
	cat(m, sizeof(m), "It couldn't be saved:\n", field(a, 2, wy, sizeof(wy)), ".", (char *)0);
	alert(m, "OK", NULL, NULL);
}

static void nt_save_chosen(int ok_, int drive, const char *path, int serial)
{
	struct term *t = NULL;
	unsigned long a, e;
	char loc[170];
	int i, fd;

	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &term_ops && ((struct term *)wins[i]->data)->serial == serial)
			t = wins[i]->data;
	if (!ok_ || !t)
		return;
	fd = open(drive < 0 ? path : "/tmp/.ntsave", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		alert(errno == EROFS ? "The Nugget disk can't be changed:\nsave on the RAM disk "
		      "or a floppy." : "It couldn't be saved.", "OK", NULL, NULL);
		return;
	}
	term_all(t, &a, &e);
	term_text(t, fd, a, e);
	write(fd, "\n", 1);
	close(fd);
	if (drive < 0) {
		refresh_vol(!strncmp(path, "/root", 5) ? HOME_VOL : 1);
		return;
	}
	loc[0] = '@';
	loc[1] = '0' + drive;
	strncpy(loc + 2, path, sizeof(loc) - 3);
	loc[sizeof(loc) - 1] = 0;
	/* (the one there out, a Mac file can't be written over; the new one in) */
	hfs_ask(NULL, drive, "x", loc, NULL);
	hfs_ask(nt_saved, drive, "c", "/tmp/.ntsave", loc);
}
#endif

/* the front NugTerm to cols by rows, kept on the screen */
static void term_size(struct win *w, int cols, int rows)
{
	struct rect was = w_outer(w);

	w->w = cols * FW + TSBW;
	w->h = TTABH + rows * FH;
	if (w->x + w->w + 1 > SW)
		w->x = max(0, (SW - 1 - w->w) & ~7);
	if (w->y + w->h + grow_h(w) + 1 > SH)
		w->y = max(MBH + TOP, SH - 1 - grow_h(w) - w->h);
	term_resized(w);
	repaint(w_outer(w));
	repaint_minus(was, w_outer(w));
}

#ifdef FINDER
static void prefs_save(void);
#endif

static void term_item(int i)
{
	struct win *w = front();
	struct term *t;
	int fd, c, n;
	char b[256];

	if (i == TI_NEW) {
		new_terminal();
		return;
	}
	if (i == TI_SETTINGS) {
		dock_launch("NugTerm Settings");
		return;
	}
	if (i == TI_BELL || i == TI_UNDER || i == TI_JUMP || i == TI_DARK || i == TI_BOLD ||
	    i == TI_GLASS) {
		u8 *o = i == TI_BELL ? &nt_bell : i == TI_UNDER ? &nt_under : i == TI_JUMP ? &nt_jump :
			i == TI_DARK ? &nt_dark : i == TI_BOLD ? &nt_bold : &nt_glass;

		*o = !*o;
		if (i == TI_DARK || i == TI_BOLD || i == TI_GLASS)	/* (each terminal: all of
									 * it, now) */
			for (c = 0; c < nwins; c++)
				if (wins[c]->ops == &term_ops)
					win_redraw(wins[c]);
		if (i == TI_UNDER)		/* (the cursors, as they are now) */
			for (c = 0; c < nwins; c++)
				if (wins[c]->ops == &term_ops) {
					t = wins[c]->data;
					term_dirty(t, t->cy);
					term_flush(wins[c]);
				}
#ifdef FINDER
		prefs_save();
#endif
		return;
	}
	if (!w || w->ops != &term_ops)
		return;
	t = w->data;
	switch (i) {
	case TI_NEWTAB:
		term_add_tab(w, NULL);
		break;
	case TI_CLOSETAB:
		if (t->grp)
			term_close_tab(w, t->grp->cur);
		else
			try_close(w);
		break;
	case TI_CLOSE:
		try_close(w);
		break;
	case TI_COPYSCR:		/* the screen's text, its lines' trailing spaces off */
	case TI_COPY:
		if ((fd = open("/tmp/.clipboard", O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0)
			return;
		if (i == TI_COPY)
			term_text(t, fd, min(t->anchor, t->cur), max(t->anchor, t->cur));
		else {
			term_text(t, fd, t->sb_total * 128, (t->sb_total + t->rows - 1) * 128 + TCOLS);
			write(fd, "\n", 1);
		}
		close(fd);
		break;
	case TI_PASTE:
		if ((fd = open("/tmp/.clipboard", O_RDONLY)) < 0)
			return;
		if (t->view && nt_jump)
			term_view_to(w, 0);
		while ((n = read(fd, b, sizeof(b))) > 0) {	/* (typed: newlines as Return) */
			for (c = 0; c < n; c++)
				if (b[c] == '\n')
					b[c] = '\r';
			write(t->fd, b, n);
		}
		close(fd);
		break;
	case TI_ALL:
		sel_clear(t);
		term_all(t, &t->anchor, &t->cur);
		t->sel_on = t->anchor != t->cur;
		sel_dirty(t);
		term_flush(w);
		break;
#ifdef EDITOR
	case TI_SAVE:
		file_dialog(1, "NugTerm Text", nt_save_chosen, t->serial);
		break;
#endif
	case TI_SIZE1:
	case TI_SIZE2:
	case TI_SIZE3:
		term_size(w, i == TI_SIZE3 ? nt_max_cols() : 80,
			  i == TI_SIZE1 ? min(24, nt_max_rows()) : i == TI_SIZE2 ? min(20, nt_max_rows()) :
			  nt_max_rows());
		break;
	case TI_RESET:			/* (its own state: an escape sequence half in) */
		t->esc = t->npar = t->attr = 0;
		/* fall through */
	case TI_CLEAR:
		sel_clear(t);
		term_clear(w);
		term_view_to(w, 0);
		term_flush(w);
		break;
	case TI_CLEARSB:
		sel_clear(t);
		t->nsb = t->sb_used = t->sb_tail = 0;
		t->view = 0;
		d_dirty(t, 0, t->rows);
		term_flush(w);
		break;
	}
}
#endif

static struct win *aw_find(struct appc *c, int id)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &aw_ops && ((struct awin *)wins[i]->data)->c == c &&
		    ((struct awin *)wins[i]->data)->id == id)
			return wins[i];
	return NULL;
}

static int fld(const u8 *m, int i) { return (short)(m[4 + 2 * i] << 8 | m[5 + 2 * i]); }

static int clamp_win_x(int x, int w)
{
	int maxx = SW - w - 1;

	if (maxx < 8)
		return max(1, maxx);
	if (x < 8)
		x = 8;
	if (x > maxx)
		x = maxx;
	x = (x + 4) & ~7;
	if (x > maxx)
		x = maxx & ~7;
	if (x < 8)
		x = 8;
	return x;
}

static int clamp_win_y(int y, int h)
{
	int miny = MBH + TOP;
	int maxy = SH - h - 1;

	if (maxy < miny)
		return miny;
	if (y < miny)
		return miny;
	if (y > maxy)
		return maxy;
	return y;
}

static void aw_open(struct appc *c, int id, const u8 *m, int len, int with_pos)
{
	struct win *w;
	struct awin *a;
	char t[32];
	int off = with_pos ? 14 : 10;
	int n = len - off;
	int rx = with_pos ? fld(m, 0) : NP_POS_AUTO;
	int ry = with_pos ? fld(m, 1) : NP_POS_AUTO;
	int ww = fld(m, with_pos ? 2 : 0), hh = fld(m, with_pos ? 3 : 1);
	int fl = fld(m, with_pos ? 4 : 2);
	int auto_pic = 0;

#ifdef APPDISK
	if (c == launch_app)
		launch_wait_done();
#elif defined(NO_HFS)
	sdk_wait_done();
#endif

	if (id < 1 || id > NP_MAXWIN || aw_find(c, id))
		return;
	if (nwins >= MAXWIN) {		/* (told, not left waiting for it) */
		alert("There are too many windows open.\nClose one, then try again.", "OK", NULL, NULL);
		app_send(c, NE_CLOSED, id, NULL, 0, NULL, 0);
		return;
	}
	if (n > 31)
		n = 31;
	memcpy(t, m + off, n > 0 ? n : 0);
	t[n > 0 ? n : 0] = 0;
	ww = max(40, min(ww, SW - 4));
	hh = max(20, min(hh, SH - MBH - TOP - 4));
	w = new_win(ww, hh, t, &aw_ops);
	a = calloc(1, sizeof(*a));
	if (!w || !a) {
		free(w);
		free(a);
		return;
	}
	a->c = c;
	a->id = id;
	a->ndirty = 0;
	if (fl & NPF_MULTI)
		c->multi = 1;
	if (c->clip_win == id)
		c->clip_win = 0;
	w->data = a;
	c->opened = 1;
	if (launch_busy_until) {
		launch_busy_until = 0;
		ptr_pick();
	}
	if (app_icon(c->name) >= 0)	/* (its own, minimized) */
		w->icon = app_icon(c->name);
	w->flags = WF_KEYS | (fl & NPF_GROW ? (fl & NPF_OWN_GROW ? WF_OWNGROW : WF_GROW) : 0) |
		   (fl & NPF_ASK_CLOSE ? WF_ASKCLOSE : 0) |
		   (fl & NPF_MAX_NOTITLE ? WF_MAX_NOTITLE : 0);
	w->minw = 60;
	w->minh = 30;
	a->direct = (fl & NPF_DIRECT) && (fl & NPF_REDRAWS);
	a->noptr = (fl & NPF_NOPTR) != 0;	/* (no pointer: it may capture the mouse) */
	a->moves = (fl & NPF_MOVES) != 0;
	a->mlx = a->mly = -32768;
	if (!(fl & NPF_REDRAWS)) {
		if (aw_pic(w) < 0) {
			free(a);
			free(w);
			return;
		}
	} else if (!(fl & NPF_DIRECT) && aw_auto_pic(w) == 0)
		auto_pic = 1;
	if (with_pos && rx != NP_POS_AUTO && ry != NP_POS_AUTO) {
		w->x = clamp_win_x(rx, w->w);
		w->y = clamp_win_y(ry, w->h);
	} else
		center_new(w);
	if ((fl & NPF_MAXIMIZED) && (w->flags & (WF_GROW | WF_OWNGROW))) {
		w->zx = w->x;
		w->zy = w->y;
		w->zw = w->w;
		w->zh = w->h;
		w->x = 0;
		w->w = SW;
		w->zoomed = 1;
		if (w_notitle(w)) {
			w->y = MBH;
			w->h = SH - MBH;
		} else {
			w->y = MBH + TOP;
			w->h = SH - w->y - grow_h(w) - 1;
		}
		if (a->pic && aw_pic(w) < 0) {
			free(a);
			free(w);
			return;
		}
	}
	if (auto_pic)		/* (its first expose: let it draw its picture) */
		a->expose = R(0, 0, w->w, w->h);
	win_add(w);
	aw_send_bounds(w);
	if (w->zoomed) {
		short sf[2] = { w->w, w->h };
		app_send(c, NE_SIZE, id, sf, 2, NULL, 0);
	}
}

static void aw_set_bounds(struct win *w, int rx, int ry, int rw, int rh)
{
	int nw = rw > 0 ? max(w->minw, min(rw, SW - 4)) : w->w;
	int nh = rh > 0 ? max(w->minh, min(rh, SH - MBH - TOP - 4)) : w->h;
	int nx = rx != NP_POS_AUTO ? clamp_win_x(rx, nw) : clamp_win_x(w->x, nw);
	int ny = ry != NP_POS_AUTO ? clamp_win_y(ry, nh) : clamp_win_y(w->y, nh);

	if (w->tile) {
		w->x = nx;
		w->y = ny;
		if (nw != w->w || nh != w->h) {
			w->w = nw;
			w->h = nh;
			aw_resized(w);
		} else
			aw_send_bounds(w);
		return;
	}
	if (nw != w->w || nh != w->h) {
		struct rect was = w_outer(w), now;

		w->zoomed = 0;
		w->side = 0;
		w->x = nx;
		w->y = ny;
		w->w = nw;
		w->h = nh;
		now = w_outer(w);
		aw_resized(w);
		repaint(now);
		repaint_minus(was, now);
	} else if (nx != w->x || ny != w->y) {
		w->zoomed = 0;
		w->side = 0;
		move_window(w, nx, ny);
	} else
		aw_send_bounds(w);
}

/*
 * One command, drawn where fb, stride, surf_w and clip say, its coordinates
 * (the window's) moved by ox, oy; what it changed, in the window's terms.
 */
static struct rect aw_do(struct win *w, int op, const u8 *m, int len, int ox, int oy)
{
	struct rect ch = R(0, 0, 0, 0);

	switch (op) {
	case NP_FILL: {
		int p = fld(m, 4);

		ch = R(fld(m, 0), fld(m, 1), fld(m, 2), fld(m, 3));
		if (p == 5 && len >= 14 + 8) {	/* a pattern of the app's (its 8 bytes after) */
			fill_pat = m + 14;
			fill_ox = ch.x0 + ox;
			fill_oy = ch.y0 + oy;
			fill(ch.x0 + ox, ch.y0 + oy, ch.x1 + ox, ch.y1 + oy, PAT);
			break;
		}
		fill(ch.x0 + ox, ch.y0 + oy, ch.x1 + ox, ch.y1 + oy,
		     p == 1 ? BLACK : p == 2 ? GRAY : p == 3 ? INVERT : p == 4 ? DIM : WHITE);
		break;
	}
	case NP_FRAME:
		ch = R(fld(m, 0), fld(m, 1), fld(m, 2), fld(m, 3));
		if (!r_empty(ch))
			rect(ch.x0 + ox, ch.y0 + oy, ch.x1 - ch.x0, ch.y1 - ch.y0, BLACK);
		break;
	case NP_TEXT: {
		int x = fld(m, 0), y = fld(m, 1), font = fld(m, 2), col = fld(m, 3), n = len - 12;
		const char *s = (const char *)m + 12;

		if (n <= 0)
			break;
		if (font == 1) {
			ch = R(x, y, x + FW * n, y + FH);
			x += ox;
			if (col >= 2)
				frow(x, y + oy, s, n, col == 3);
			else
				gtext(x, y + oy, s, n, col);	/* (transparent) */
		} else {
			text_n(x + ox, y + oy, s, n, col ? BLACK : WHITE);
			ch = R(x, y, x + text_w(s, n) + 16, y + font_h);
		}
		break;
	}
	case NP_BITS: {
		int bw = fld(m, 2), bh = fld(m, 3), words = (bw + 15) / 16;

		if (bw <= 0 || bh <= 0 || 14 + bh * words * 2 > len)
			break;
		ch = R(fld(m, 0), fld(m, 1), fld(m, 0) + bw, fld(m, 1) + bh);
		blit(ch.x0 + ox, ch.y0 + oy, bw, bh, (const u16 *)(m + 14), fld(m, 4) & 3);
		break;
	}
	case NP_SCROLL: {
		struct rect r = r_and(R(fld(m, 0) + ox, fld(m, 1) + oy, fld(m, 2) + ox, fld(m, 3) + oy), clip);
		int dx = fld(m, 4) & ~7, dy = fld(m, 5), y, bx0, bx1;

		/* the part of r that stays in r, moved */
		struct rect s = r_and(R(r.x0 - dx, r.y0 - dy, r.x1 - dx, r.y1 - dy), r);

		ch = R(r.x0 - ox, r.y0 - oy, r.x1 - ox, r.y1 - oy);
		if (r_empty(s))
			break;
		bx0 = s.x0 >> 3;
		bx1 = (s.x1 + 7) >> 3;
		if (dy <= 0)
			for (y = s.y0; y < s.y1; y++)
				memmove(fb + (y + dy) * stride + bx0 + dx / 8, fb + y * stride + bx0, bx1 - bx0);
		else
			for (y = s.y1 - 1; y >= s.y0; y--)
				memmove(fb + (y + dy) * stride + bx0 + dx / 8, fb + y * stride + bx0, bx1 - bx0);
		break;
	}
	}
	return r_and(ch, R(0, 0, w->w, w->h));
}

/* the parts of w's content nothing covers (the windows in front, an open
 * menu), on the screen: how many (at most lim; -1: too many) */
static struct rect menu_rect(void);

static int aw_visible(struct win *w, struct rect *out, int lim)
{
	int i, j, k, n = 1, me = -1;

	for (i = 0; i < nwins; i++)
		if (wins[i] == w)
			me = i;
	if (me < 0 || w->tile || w->shaded)
		return 0;
	out[0] = r_and(w_content(w), R(0, MBH, SW, SH));
	for (i = me + 1; i <= nwins && n; i++) {
		struct rect o, next[16];
		int m = 0;

		if (i < nwins) {
			if (wins[i]->tile)
				continue;
			o = w_outer(wins[i]);
		} else if (open_menu >= 0)
			o = menu_rect();
#ifdef SND_PANEL
		else if (vol_open && i == nwins)
			o = vol_rect();
#endif
		else if (dock_visible() && dock_n > 0)
			o = dock_full_rect();
		else
			break;
		for (j = 0; j < n; j++) {
			struct rect L = out[j], c = r_and(L, o);
			int y0, y1;

			if (r_empty(c)) {
				if (m < 16)
					next[m++] = L;
				continue;
			}
			if (m + 4 > 16)
				return -1;	/* (too many pieces: ask for it again) */
			y0 = max(L.y0, o.y0);
			y1 = min(L.y1, o.y1);
			if (L.y0 < o.y0)
				next[m++] = R(L.x0, L.y0, L.x1, o.y0);
			if (L.y1 > o.y1)
				next[m++] = R(L.x0, o.y1, L.x1, L.y1);
			if (L.x0 < o.x0)
				next[m++] = R(L.x0, y0, o.x0, y1);
			if (L.x1 > o.x1)
				next[m++] = R(o.x1, y0, L.x1, y1);
		}
		for (k = 0; k < m && k < lim; k++)
			out[k] = next[k];
		n = min(m, lim);
	}
	return n;
}

static struct win *drawing_for;		/* (its own commands: its lease kept) */

static void aw_dirty_add(struct awin *a, struct rect ch)
{
	int i;

	if (r_empty(ch))
		return;
	for (i = 0; i < a->ndirty; i++) {
		struct rect d = a->dirty[i];
		if (ch.x0 <= d.x1 && ch.x1 >= d.x0 && ch.y0 <= d.y1 && ch.y1 >= d.y0) {
			a->dirty[i] = R(min(d.x0, ch.x0), min(d.y0, ch.y0),
					max(d.x1, ch.x1), max(d.y1, ch.y1));
			return;
		}
	}
	if (a->ndirty < AW_NDIRTY) {
		a->dirty[a->ndirty++] = ch;
		return;
	}
	a->dirty[0] = R(min(a->dirty[0].x0, ch.x0), min(a->dirty[0].y0, ch.y0),
			max(a->dirty[0].x1, ch.x1), max(a->dirty[0].y1, ch.y1));
}

/* one command: into the window's picture (shown later, dirty), or (no
 * picture: NUG_REDRAWS) onto the screen, into each part that shows */
static void aw_cmd(struct win *w, int op, const u8 *m, int len)
{
	struct awin *a = w->data;
	u8 *ofb = fb;
	int ost = stride, osw = surf_w;
	struct rect oc = clip, ch, part[16];
	struct rect ac = R(0, 0, w->w, w->h);
	int n, i;

	if (a->c && a->c->clip_win == a->id)
		ac = r_and(ac, a->c->clip);
	if (r_empty(ac)) {
		if (!a->pic)
			aw_expose(a, R(0, 0, w->w, w->h));
		return;
	}
	if (!a->pic && w->shaded) {
		aw_expose(a, R(0, 0, w->w, w->h));
		return;
	}
	if (!a->pic) {
		n = quiet() ? -1 : aw_visible(w, part, 16);
		if (n < 0) {
			/* (a menu, a window being moved: drawn again later, by the app) */
			aw_expose(a, R(0, 0, w->w, w->h));
			return;
		}
		if (n > 0) {		/* (NP_CLIP: only the box asked for) */
			struct rect sc = R(w->x + ac.x0, w->y + ac.y0,
					   w->x + ac.x1, w->y + ac.y1);
			int k = 0;

			for (i = 0; i < n; i++) {
				struct rect p = r_and(part[i], sc);

				if (!r_empty(p))
					part[k++] = p;
			}
			n = k;
			if (!n)
				return;
		}
		if (op == NP_SCROLL && (n != 1 || !r_eq(part[0], w_content(w)))) {
			/*
			 * Partly covered: each part that shows scrolled in itself,
			 * and the strip at its edge that should have come from
			 * outside it (from under the window over it) drawn again by
			 * the app; an expose already asked for moved with the rest.
			 */
			int dx = fld(m, 4) & ~7, dy = fld(m, 5);
			struct rect sr = R(fld(m, 0) + w->x, fld(m, 1) + w->y, fld(m, 2) + w->x,
					   fld(m, 3) + w->y);

			if (!r_empty(a->expose))
				a->expose = r_and(R(min(a->expose.x0, a->expose.x0 + dx),
						    min(a->expose.y0, a->expose.y0 + dy),
						    max(a->expose.x1, a->expose.x1 + dx),
						    max(a->expose.y1, a->expose.y1 + dy)),
						  R(0, 0, w->w, w->h));
			drawing_for = w;
			for (i = 0; i < n; i++) {
				struct rect d = r_and(part[i], sr), b;

				if (r_empty(d))
					continue;
				clip = part[i];
				ptr_hide_r(part[i]);
				aw_do(w, op, m, len, w->x, w->y);
				b = dy < 0 ? R(d.x0, max(d.y0, d.y1 + dy), d.x1, d.y1) :
				    R(d.x0, d.y0, d.x1, min(d.y1, d.y0 + dy));
				if (dy && !r_empty(b))
					aw_expose(a, R(b.x0 - w->x, b.y0 - w->y, b.x1 - w->x, b.y1 - w->y));
				b = dx < 0 ? R(max(d.x0, d.x1 + dx), d.y0, d.x1, d.y1) :
				    R(d.x0, d.y0, min(d.x1, d.x0 + dx), d.y1);
				if (dx && !r_empty(b))
					aw_expose(a, R(b.x0 - w->x, b.y0 - w->y, b.x1 - w->x, b.y1 - w->y));
			}
			drawing_for = NULL;
			clip = oc;
			return;
		}
		drawing_for = w;
		for (i = 0; i < n; i++) {
			clip = part[i];
			ptr_hide_r(part[i]);
			aw_do(w, op, m, len, w->x, w->y);
		}
		drawing_for = NULL;
		clip = oc;
		/* (the pointer shown again once, by the main loop when the batch is
		 * done: shown after each command it was drawn hundreds of times) */
		return;
	}
	fb = a->pic;
	stride = a->pstride;
	surf_w = w->w;
	clip = ac;
	ch = aw_do(w, op, m, len, 0, 0);
	fb = ofb;
	stride = ost;
	surf_w = osw;
	clip = oc;
	ch = r_and(ch, ac);
	if (r_empty(ch))
		return;
	aw_dirty_add(a, ch);
}

static void app_ended(struct appc *c, int st);

static void full_off(void);

static void app_gone(struct appc *c)
{
	int i;

#ifdef APPDISK
	if (c == launch_app)
		launch_wait_done();
#elif defined(NO_HFS)
	sdk_wait_done();
#endif

	fd_unwatch(c->in);
	close(c->in);
	close(c->out);
	c->in = c->out = -1;
	if (full_c == c)		/* (the screen it had: back) */
		full_off();
	for (i = nwins - 1; i >= 0; i--)
		if (i < nwins && wins[i]->ops == &aw_ops && ((struct awin *)wins[i]->data)->c == c) {
			((struct awin *)wins[i]->data)->c = NULL;
			win_close(wins[i]);
		}
	if (c->run[0])
		unlink(c->run);
	c->run[0] = 0;
	c->caps = 0;
	c->clip_win = 0;
	c->was = c->pid;		/* (how it ended: app_reaped, when it's reaped) */
	c->pid = 0;
	if (launch_busy_until)
		launch_busy_until = 0;
	ptr_pick();
#ifdef MACPLUS
	if (kc)				/* (its hold on the kernel's pointer, if it went
					 * holding it: the pointer frozen else) */
		kc->busy = kc_held;
#endif
	if (c->reaped) {		/* (reaped already: told now) */
		c->reaped = 0;
		c->was = 0;
		app_ended(c, c->st);
	}
	free(c->buf);
	c->buf = NULL;
#ifdef APPMENUS
	free(c->menus);
	c->menus = NULL;
	c->menus_len = 0;
	c->menus_gen++;
#endif
}

/* an app that ended: if it ended badly, say how */
static void app_ended(struct appc *c, int st)
{
	const char *why = NULL;
	char m[120];

	if (WIFSIGNALED(st) && WTERMSIG(st) != SIGTERM && !c->opened)
		/* (killed before it had a window: only SIGKILL is out of memory;
		 * SIGILL/SIGSEGV/SIGBUS are real crashes, e.g. 68020 binary on 68000) */
		why = WTERMSIG(st) == SIGKILL ? "couldn't start: there isn't enough memory.\nQuit another app, then try again." :
		      WTERMSIG(st) == SIGILL  ? "couldn't start: bad instruction (wrong CPU/FPU build?)." :
		      WTERMSIG(st) == SIGBUS  ? "couldn't start (bus error)." :
		      WTERMSIG(st) == SIGSEGV ? "couldn't start (memory fault)." :
		      "couldn't start (crashed).";
	else if (WIFSIGNALED(st))
		why = WTERMSIG(st) == SIGKILL ? "quit: there wasn't enough memory." :
		      WTERMSIG(st) == SIGTERM ? NULL :
		      WTERMSIG(st) == SIGSEGV ? "quit unexpectedly (it crashed: memory it may not touch)." :
		      WTERMSIG(st) == SIGBUS ? "quit unexpectedly (it crashed: a bus error)." :
		      WTERMSIG(st) == SIGILL ? "quit unexpectedly (it crashed: a bad instruction)." :
		      "quit unexpectedly (it crashed).";
	else if (WIFEXITED(st) && WEXITSTATUS(st) == 127)
		why = "couldn't start: there isn't enough memory.\nQuit another app, then try again.";
	else if (WIFEXITED(st) && WEXITSTATUS(st) && !c->opened)
		why = "couldn't open: there may not be enough memory.";
#ifdef APPDISK
	/* (short of memory at its start: the kept copies but its own deleted,
	 * and tried again, once -- even with none to delete: on the real Lisa
	 * a first start from the ProFile could find no room where a second,
	 * moments later, did) */
	if (why && !c->opened && strstr(why, "memory") && c->pfloc[0] && !c->retried) {
		char loc[80], arg[170], name[24];

		pfc_free_unused(c->exe);
		strcpy(loc, c->pfloc);
		strcpy(arg, c->pfarg);
		strcpy(name, c->name);
		c->pfloc[0] = 0;
		pf_run(loc, name, arg[0] ? arg : NULL);
		run_retry = 1;
		if (last_app)
			last_app->retried = 1;
		return;
	}
	if (why && strstr(why, "memory"))
		pfc_free_unused(NULL);
	else if (!c->pid && !c->was)
		pfc_trim();
#endif
	if (why) {
		m[0] = 0;
		cat(m, sizeof(m), "\"", c->name, "\" ", why, (char *)0);
		alert(m, "OK", NULL, NULL);
	}
}

/* an app's process reaped: told now if its pipes have gone, else when
 * they do (app_gone) */
static void app_reaped(pid_t p, int st)
{
	int i;

	for (i = 0; i < NAPPC; i++) {
		struct appc *c = &appcs[i];

		if (c->was && c->was == p) {
			c->was = 0;
			app_ended(c, st);
		} else if (c->pid == p) {
			c->reaped = 1;
			c->st = st;
		}
	}
}

/*
 * A game's own mouse (NP_CAPTURE): while its window is in front, leased
 * and wants no pointer (Bricks in play), the app reads /dev/input/mice
 * itself and the desktop doesn't at all -- each report had woken it, and
 * the switches to it and back were most of what a moving mouse cost a
 * game. Taken back (and the app told) as soon as the window isn't so any
 * more: another in front (Command-M, Command-Q, a launch), the lease
 * gone, the window closed. Given back, the pointer is where the game left
 * it; the reports the desktop didn't read meanwhile are dropped. Not on
 * the Plus (its kernel moves the pointer itself).
 */
/*
 * The whole screen lent to an app (NP_FULL: a game's full screen, on the
 * Plus its two screens, page flipping): the desktop draws meanwhile into
 * full_shadow, a copy of the screen (scr_fb and fb pointed there), so what
 * it shows when it's given back is all up to date, put back at once -- no
 * pointer, no other app drawing on the screen itself, the mouse not read.
 */
static u8 *full_real, *full_shadow;
static int fb_fd = -1;			/* (/dev/fb0: the screen shown, the main one) */
static int cap_drain;			/* (the reports left meanwhile: to drop) */

static void pointer_to(int x, int y, int b);

static int cap_ok(struct win *w)	/* (still in front, leased) */
{
	struct awin *a;

	if (!nwins || wins[nwins - 1] != w || w->ops != &aw_ops)
		return 0;
	a = w->data;
	return a->c && a->leased;	/* (not only a game with no pointer: Solitaire,
					 * a card being dragged -- the card the pointer
					 * meanwhile, each blank's move its own) */
}

static void capture_end(int x, int y, int tell)
{
	struct win *w = cap_win;
	int i;

	cap_win = NULL;
	cap_drain = 1;
#ifdef MACPLUS
	if (kc)				/* (the kernel's pointer again: pointer_to places it) */
		kc->on = 1;
#endif
	for (i = 0; i < nwins && wins[i] != w; i++)
		;
	if (i == nwins)			/* (closed: nothing to tell) */
		return;
	if (tell && w->ops == &aw_ops && ((struct awin *)w->data)->c) {
		short f[3] = { 0, 0, 0 };

		app_send(((struct awin *)w->data)->c, NE_CAPTURE, ((struct awin *)w->data)->id,
			 f, 3, NULL, 0);
	}
	if (x >= 0)
		pointer_to(x < 0 ? 0 : x >= SW ? SW - 1 : x, y < 0 ? 0 : y >= SH ? SH - 1 : y, button);
}

/* each loop: taken back if its window isn't so any more */
static void capture_check(void)
{
	if (cap_win && !cap_ok(cap_win))
		capture_end(-1, -1, 1);
}

/* the screen given back (asked, or the app's gone): the main screen shown,
 * the desktop's picture on it at once, the pointer back */
static void full_off(void)
{
	struct appc *c = full_c;
	short f[1] = { 0 };

	if (!c)
		return;
	full_c = NULL;
#ifdef MACPLUS
	if (fb_fd >= 0)
		ioctl(fb_fd, _IOW('F', 0x90, int), 0);	/* (MACPLUSFB_PAGE: the main one) */
#endif
	memcpy(full_real, full_shadow, STRIDE * SH);
	fb = scr_fb = full_real;
	free(full_shadow);
	full_shadow = NULL;
	cap_drain = 1;			/* (the mouse's reports meanwhile: dropped) */
#ifdef MACPLUS
	if (kc) {
		kc->drawn = 0;		/* (its picture of what was under it: gone) */
		kc->on = 1;
	}
#endif
	if (c->in >= 0)
		app_send(c, NE_FULL, 0, f, 1, NULL, 0);
	repaint(R(0, 0, SW, SH));
}

static void full_msg(struct appc *c, int on)
{
	short f[1] = { 0 };
	int i;

	if (!on) {
		if (full_c == c)
			full_off();
		return;
	}
	if (full_c || quiet() || fb != scr_fb || !(full_shadow = malloc(STRIDE * SH))) {
		app_send(c, NE_FULL, 0, f, 1, NULL, 0);	/* (not now) */
		return;
	}
	for (i = 0; i < nwins; i++)	/* (no other app drawing on the screen itself) */
		if (wins[i]->ops == &aw_ops && ((struct awin *)wins[i]->data)->c != c)
			lease_off(wins[i]);
	ptr_hide_r0(R(0, 0, SW, SH));
#ifdef MACPLUS
	if (kc)
		kc->on = 0;
#endif
	if (cap_win)
		capture_end(-1, -1, 1);
#ifdef APPDISK
	if (c == launch_app)		/* (full screen, no window first: it's open) */
		launch_wait_done();
#endif
	memcpy(full_shadow, scr_fb, STRIDE * SH);
	full_real = scr_fb;
	fb = scr_fb = full_shadow;
	full_c = c;
	f[0] = 1;
	app_send(c, NE_FULL, 0, f, 1, NULL, 0);
}

static void capture_msg(struct appc *c, struct win *w, int on, int x, int y)
{
	short f[3] = { 0, 0, 0 };

	if (!on) {
		if (w && cap_win == w)
			capture_end(x >= 0 ? x + w->x : -1, y + w->y, 0);
		return;
	}
	if (w && (!cap_win || cap_win == w) && cap_ok(w)) {
		struct rect *l = &((struct awin *)w->data)->lease;

		if (mx >= l->x0 && mx < l->x1 && my >= l->y0 && my < l->y1) {
			cap_win = w;
			f[0] = 1;
			f[1] = mx - w->x;
			f[2] = my - w->y;
#ifdef MACPLUS
			if (kc) {	/* (the kernel's pointer off: the game reads the mouse) */
				ptr_hide_r0(R(0, 0, SW, SH));
				kc->on = 0;
			}
#endif
		}
	}
	app_send(c, NE_CAPTURE, w ? ((struct awin *)w->data)->id : 0, f, 3, NULL, 0);
}

static void app_read_(struct appc *c);

/*
 * An app's batch of drawing, wholly in a few rows (a field typed in, a
 * display, a line): drawn in the band (repaint's) and put on the screen
 * in one go, not command by command -- a fill and then its text showed
 * the fill alone, a flash at each key. Its rows on the screen, or an
 * empty rect: drawn as it comes (a scroll, a window opened, anything but
 * fills, frames, text and bitmaps of windows drawn on the screen).
 */
static struct rect batch_rows(struct appc *c, int p)
{
	struct rect bb = R(0, 0, 0, 0), none = R(0, 0, 0, 0);
	int k = 0;

	while (c->n - p >= 4) {
		const u8 *m = (const u8 *)c->buf + p;
		int len = m[0] << 8 | m[1], op = m[2];
		struct win *w;
		struct rect r;

		if (len < 4 || len > NP_MAX || c->n - p < len)
			break;
		w = aw_find(c, m[3]);
		if (!w || w->tile || w->shaded || ((struct awin *)w->data)->pic)
			return none;
		if (op == NP_FILL || op == NP_FRAME)
			r = R(fld(m, 0), fld(m, 1), fld(m, 2), fld(m, 3));
		else if (op == NP_BITS)
			r = R(fld(m, 0), fld(m, 1), fld(m, 0) + fld(m, 2), fld(m, 1) + fld(m, 3));
		else if (op == NP_TEXT && len > 12)
			r = fld(m, 2) == 1 ? R(fld(m, 0), fld(m, 1), fld(m, 0) + FW * (len - 12),
					       fld(m, 1) + FH) :
			    R(fld(m, 0), fld(m, 1), fld(m, 0) + text_w((const char *)m + 12, len - 12) + 16,
			      fld(m, 1) + font_h);
		else
			return none;
		r = r_and(R(r.x0 + w->x, r.y0 + w->y, r.x1 + w->x, r.y1 + w->y), w_content(w));
		if (!r_empty(r))
			bb = r_empty(bb) ? r : R(min(bb.x0, r.x0), min(bb.y0, r.y0),
						 max(bb.x1, r.x1), max(bb.y1, r.y1));
		k++;
		p += len;
	}
	bb = r_and(bb, R(0, 0, SW, SH));
	return k >= 2 && bb.y1 - bb.y0 <= BATCH_ROWS ? bb : none;
}

static void app_read(struct appc *c)
{
	c->reading++;
	app_read_(c);
	c->reading--;
}

/*
 * Show what an app has drawn into its windows' pictures. An app that sends
 * NP_PRESENT (the SDK's nug_show) tells us when an update is complete, so
 * nothing goes on the screen until then: a fill and its text (or a whole
 * page) arrive as one update, never with the white fill alone first. An app
 * that doesn't send NP_PRESENT has its drawing shown when its messages have
 * been read, as before.
 */
static void app_flush(struct appc *c, int force)
{
	int i;

	if (!c || (!force && (c->caps & NPC_PRESENT)))
		return;
	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &aw_ops && ((struct awin *)wins[i]->data)->c == c) {
			struct win *w = wins[i];
			struct awin *a = w->data;
			int k;

			if (!w->tile && !w->shaded && !dock_edit)
				for (k = 0; k < a->ndirty; k++)
					repaint(R(w->x + a->dirty[k].x0, w->y + a->dirty[k].y0,
						  w->x + a->dirty[k].x1, w->y + a->dirty[k].y1));
			a->ndirty = 0;
		}
}

static void app_read_(struct appc *c)
{
	int n, i, p, more = 0;
	u8 *m;
	struct rect bb;

again:
	n = read(c->in, (u8 *)c->buf + c->n, NP_MAX - c->n);
	m = (u8 *)c->buf;
	if (n <= 0) {
		if (n < 0 && errno == EAGAIN)
			goto flush;
		app_gone(c);
		return;
	}
	c->n += n;
	bb = R(0, 0, 0, 0);
	if (!banding && !quiet() && fb == scr_fb && stride == STRIDE && band_alloc())
		bb = batch_rows(c, 0);
	if (!r_empty(bb)) {
		int y, bx0 = bb.x0 >> 3, bx1 = (bb.x1 + 7) >> 3;

		ptr_hide_r(bb);
		for (y = bb.y0; y < bb.y1; y++)	/* (its columns only) */
			memcpy(band_buf + (y - bb.y0) * STRIDE + bx0, scr_fb + y * STRIDE + bx0,
			       bx1 - bx0);
		fb = band_buf - bb.y0 * STRIDE;
		banding = 1;
	}
	/*
	 * The messages in turn, from where each starts (p); what's left of the
	 * last to the buffer's start once, after. (Moved there after each one,
	 * a batch of a hundred was a hundred moves of up to 2 KB: most of the
	 * desktop's time as an app drew.) Only a bitmap needs its u16s on an
	 * even address: copied to one if it isn't.
	 */
	for (p = 0;;) {
		int left = c->n - p, len;
		struct win *w;

		m = (u8 *)c->buf + p;
		len = left >= 4 ? m[0] << 8 | m[1] : 0;
		if (left >= 4 && (len < 4 || len > NP_MAX)) {
			p = c->n;		/* (lost its place) */
			break;
		}
		if (left < 4 || left < len)
			break;
		if (m[2] == NP_BITS && ((unsigned long)m & 1)) {
			static u16 *even;	/* (from the heap: not in the 32 KB block) */

			if (!even && !(even = malloc(NP_MAX))) {
				p += len;
				continue;
			}
			memcpy(even, m, len);
			m = (u8 *)even;
		}
		w = aw_find(c, m[3]);
		switch (m[2]) {
		case NP_CAPS:
			c->caps = len >= 6 ? (unsigned)fld(m, 0) : NPC_PRESENT;
			break;
		case NP_CLIP:
			if (m[3] && len >= 12) {
				c->clip_win = m[3];
				c->clip = R(fld(m, 0), fld(m, 1), fld(m, 2), fld(m, 3));
			} else {
				c->clip_win = 0;
				c->clip = R(0, 0, 0, 0);
			}
			break;
		case NP_PRESENT:
			app_flush(c, 1);
			break;
		case NP_OPEN:
			app_flush(c, 1);
			aw_open(c, m[3], m, len, 0);
			break;
		case NP_OPEN_AT:
			app_flush(c, 1);
			if (len >= 14)
				aw_open(c, m[3], m, len, 1);
			break;
		case NP_BOUNDS:
			app_flush(c, 1);
			if (w && len >= 12)
				aw_set_bounds(w, fld(m, 0), fld(m, 1), fld(m, 2), fld(m, 3));
			break;
		case NP_TITLE:
			app_flush(c, 1);
			if (w) {
				int k = min(len - 4, (int)sizeof(w->title) - 1);

				memcpy(w->title, m + 4, k);
				w->title[k] = 0;
				if (!w->tile)
					repaint(w_title(w));
			}
			break;
		case NP_CLOSE:
			app_flush(c, 1);
			if (w) {
				((struct awin *)w->data)->c = NULL;	/* (not told) */
				win_close(w);
			}
			break;
		case NP_DIRECT:		/* a lease given back (0), or not wanted (2) */
			c->acks++;
			if (w && len >= 6 && fld(m, 0) == 2) {
				((struct awin *)w->data)->direct = 0;
				((struct awin *)w->data)->leased = 0;
			}
			break;
		case NP_FULL:		/* (the whole screen the app's, or given back) */
			app_flush(c, 1);
			full_msg(c, len >= 6 ? fld(m, 0) : 0);
			break;
		case NP_CAPTURE:	/* (the mouse the app's, or given back) */
			capture_msg(c, w, len >= 6 ? fld(m, 0) : 0,
				    len >= 10 ? fld(m, 1) : -1, len >= 10 ? fld(m, 2) : -1);
			break;
		case NP_SYNC: {		/* (what came before is drawn: say so) */
			short f[1] = { len >= 6 ? fld(m, 0) : 2 };

			app_flush(c, 1);
			app_send(c, NE_DONE, 0, f, 1, NULL, 0);
			break;
		}
		case NP_BEEP:
			sys_beep();
			break;
		case NP_RESTART:	/* (an app's Restart: "Boot into DOOM") */
			app_flush(c, 1);
#ifdef ROOMCHECK
			if (len >= 6 && fld(m, 0) == 1 && doom_arm() < 0) {
				alert("DOOM isn't on this disk.\n"
				      "It's on the hard disk once it's been built in.", "OK", NULL, NULL);
				break;
			}
#endif
			close_editors(do_restart);
			break;
		case NP_HOT:		/* (where the pointer's a hand, an I-beam) */
			if (w) {
				struct awin *a = w->data;
				int n = (len - 4) / 10;

				free(a->hot);
				a->hot = n > 0 ? malloc(n * 10) : NULL;
				a->nhot = a->hot ? n : 0;
				for (i = 0; i < 5 * a->nhot; i++)
					a->hot[i] = fld(m, i);
				ptr_pick();
			}
			break;
		case NP_MINSIZE:	/* (the smallest it may be resized to) */
			if (w && len >= 8) {
				w->minw = max(60, fld(m, 0));
				w->minh = max(30, fld(m, 1));
			}
			break;
		case NP_ROOM:		/* (an app short of memory: the kept copies) */
#ifdef APPDISK
			pfc_room();
#endif
			break;
		case NP_LAUNCH: {	/* another app opened ("Name" or "Name\tArg") */
			char req[256], *tab, path[160];
			int l = min(len - 4, (int)sizeof(req) - 1);

			app_flush(c, 1);
			memcpy(req, m + 4, l);
			req[l] = 0;
			tab = strchr(req, '\t');
			if (tab) {
				*tab++ = 0;
				app_arg = tab;
			}
#ifdef APPDISK
			pf_app_open(req);
#else
			if (req[0] == '/') {
				app_launch(req, NULL);
			} else {
				path[0] = 0;
				cat(path, sizeof(path), "/apps/", req, (char *)0);
				if (access(path, X_OK) != 0) {
					path[0] = 0;
					cat(path, sizeof(path), "/apps/Games/", req, (char *)0);
				}
				if (access(path, X_OK) != 0) {
					path[0] = 0;
					cat(path, sizeof(path), "/bin/", req, (char *)0);
				}
				if (access(path, X_OK) == 0)
					app_launch(path, NULL);
			}
#endif
			app_arg = NULL;
			break;
		}
		case NP_RELOAD: {
			int fl = len >= 6 ? fld(m, 0) : 0;

			app_flush(c, 1);
			if (fl & (NPR_PREFS | NPR_WALLPAPER))
				prefs_load_home(0);
			if (fl & NPR_APPS)
				apps_scan_fs();
			if (fl & NPR_NET) {
				wifi_cache_dirty = 1;
				tray_shown = -1;
				tray_check();
				draw_menubar();
			}
			break;
		}
		case NP_SYSCTL: {
			int k = len >= 6 ? fld(m, 0) : 0;
			int v = len >= 8 ? fld(m, 1) : 0;

			app_flush(c, 1);
			if (k == NPS_VOLUME) {
				snd_set_vol(v);
				vol_icon_now();
			} else if (k == NPS_PREVIEW_SAVER) {
				if (v >= 0 && v < NSAVER)
					saver_start_preview(v, saver_cfg[v]);
			} else if (k == NPS_RESET_NUGLAUNCH) {
				nuglaunch_reset();
			}
			break;
		}
		case NP_MODAL: {
			int on = len >= 6 ? fld(m, 0) : 0;
			int dith = len >= 8 ? fld(m, 1) : 0;

			app_flush(c, 1);
			if (w) {
				if (on) {
					struct win *was = front();
					int was_tile = w->tile;
					int was_shaded = w->shaded;

					w->tile = 0;
					w->shaded = 0;
					w->flags |= WF_MODAL | (dith ? WF_DITHER : 0);
					if (was != w) {
						int idx = win_index(w);

						if (idx < nwins) {
							memmove(wins + idx, wins + idx + 1,
								(nwins - idx - 1) * sizeof(wins[0]));
							wins[nwins - 1] = w;
						}
					}
					if (dith) {
						dock_shown = 0;
						dock_hot = -1;
						repaint(R(0, 0, SW, SH));
					} else if (was_tile) {
						repaint(R(0, 0, SW, SH));
					} else if (was != w || was_shaded) {
						repaint(w_outer(w));
						if (was && was != w)
							repaint(w_title(was));
					} else {
						repaint(w_title(w));
					}
				} else {
					int was = (w->flags & WF_DITHER) != 0;

					w->flags &= ~(WF_MODAL | WF_DITHER);
					if (was)
						repaint(R(0, 0, SW, SH));
					else if (!w->tile)
						repaint(w_title(w));
				}
			}
			break;
		}
		case NP_BUSY: {
			int fl = len >= 6 ? fld(m, 0) : 0;

			if (w && w->ops == &aw_ops) {
				struct awin *a = w->data;

				a->busy = fl;
				if (fl & NPB_BLOCK)
					a->down = 0;
				ptr_pick();
			}
			break;
		}
#ifdef APPMENUS
		case NP_MENUS: {	/* its menus, all of them (the bar's, in front) */
			int l = len - 4;
			u8 *b = l > 0 ? malloc(l) : NULL;

			app_flush(c, 1);
			free(c->menus);
			c->menus = b;
			c->menus_len = b ? l : 0;
			if (b)
				memcpy(b, m + 4, l);
			c->menus_gen++;
			break;
		}
		case NP_MENUITEM: {	/* an item's flags: on, checked */
			u8 *p = c->menus, *e = p + c->menus_len;
			int id = fld(m, 0);

			app_flush(c, 1);
			for (; p && p < e; p += p[0] == NPM_MENU ? 2 + p[1] : 5 + p[4])
				if (p[0] != NPM_MENU && (p[0] << 8 | p[1]) == id) {
					p[3] = fld(m, 1);
					c->menus_gen++;
				}
			break;
		}
#endif
		case NP_CONTEXTMENU:
			app_flush(c, 1);
			if (w)
				app_context_menu(c, w, m + 4, len - 4);
			break;
		case NP_DISK: {		/* a request for the disk helper */
#ifdef MACDISK
			char req[200];
			int l = min(len - 4, (int)sizeof(req) - 1);

			memcpy(req, m + 4, l);
			req[l] = 0;
#ifdef APPDISK
			/* (an app's "@0", the Lisa's ProFile: the apps disk's drive) */
			{
				char *q;

				for (q = req; (q = strstr(q, "@0")); q += 2)
					if (q == req || q[-1] == '\t')
						q[1] = '0' + pf_vol - 2;
			}
#endif
			if (!strncmp(req, "n\t@", 3)) {	/* (n @D: the disk's name, "n ok NAME" --
							 * "@0", the apps disk's, as above) */
				int v = 2 + (req[3] == '1');
				char a[48];

				a[0] = 0;
				if (v >= 2 && v < NDICONS && dicons[v].state == VS_HFS)
					cat(a, sizeof(a), "n\tok\t", dicons[v].name, (char *)0);
				else
					strcpy(a, "n\terr\tno disk");
				app_disk_k(a, c - appcs);
				break;
			}
			hfs_ask(app_disk_k, c - appcs, req, NULL, NULL);
#else
			app_disk_k("? err no disk helper here", c - appcs);
#endif
			break;
		}
		case NP_DESKPAT:	/* save, then the pattern's 8 bytes */
			app_flush(c, 1);
			if (len >= 4 + 2 + 8) {
#ifdef APPDISK
				if (m[4] << 8 | m[5])
					desk_save(c, m + 6);
				else
#endif
				{
					set_desk_pattern(m + 6);
					if (m[4] << 8 | m[5]) {
						short ok = 1;
						prefs_save();
						app_send(c, NE_DONE, 0, &ok, 1, NULL, 0);
					}
				}
			}
			break;
		default:
			if (w)
				aw_cmd(w, m[2], m, len);
		}
		p += len;
		if (!c->buf)		/* (it went: app_gone) */
			break;
	}
	if (!r_empty(bb)) {
		banding = 0;
		fb = scr_fb;
		band_put(band_buf, bb);
	}
#ifdef KEYLOG
	if (kl_app)
		kl_done("app");
#endif
	if (!c->buf)
		return;
	if (p) {
		memmove(c->buf, (u8 *)c->buf + p, c->n - p);
		c->n -= p;
	}
	/*
	 * More already sent: read it before what's changed goes on the screen
	 * (a scroll and the rows after it are some 16 KB, 2 KB a read: shown
	 * a read at a time, the scroll was seen before its rows, and the area
	 * put on the screen eight times).
	 */
	if (more < 16) {
		more++;
		goto again;
	}
flush:
	if (c->caps & NPC_PRESENT)
		;	/* (the app says when its update is complete: NP_PRESENT) */
	else
		app_flush(c, 1);
}

/*
 * Leases: an app's NPF_DIRECT window draws on the screen itself (the SDK
 * maps /dev/fb0), with no round trip a frame, while its content is wholly
 * there with nothing over it -- in front, no menu open, nothing dragged.
 * (The Plus: the kernel draws the pointer, and keeps it out of the leased
 * window -- kc's lx0..ly1 -- where the app draws it itself.)
 * Anything the desktop is to draw over it (ptr_hide_r, before any drawing:
 * scr_touch) takes the lease back first, and waits (a little) for the app
 * to say it has stopped. The pointer isn't drawn over a leased window.
 */
#define LEASE_WAIT	300		/* ms for the app's answer, at most */

static void lease_off(struct win *w)
{
	struct awin *a = w->data;
	struct appc *c = a->c;
	short f[1] = { 0 };
	long long until;
	int acks;

	if (!a->leased)
		return;
	a->leased = 0;
#ifdef MACPLUS
	if (kc && (!c || c->in < 0 || c->reading)) {
		ptr_hide_r0(R(0, 0, SW, SH));
		kc->lx0 = kc->lx1 = 0;
	}
#endif
	if (!c || c->in < 0)
		return;
	acks = c->acks;
	app_send(c, NE_DIRECT, a->id, f, 1, NULL, 0);
	if (c->reading)			/* (it's being read: its answer comes later) */
		return;
	until = now_ms() + LEASE_WAIT;
	while (c->acks == acks && c->in >= 0) {
		long long d = until - now_ms();
		struct timeval tv;
		fd_set rd;

		if (d <= 0)
			break;
		tv.tv_sec = 0;
		tv.tv_usec = d * 1000;
		FD_ZERO(&rd);
		FD_SET(c->in, &rd);
		if (select(c->in + 1, &rd, NULL, NULL, &tv) <= 0)
			break;
		app_read(c);		/* (its messages, drawn as usual, to its answer) */
	}
	ptr_hide_r0(R(0, 0, SW, SH));	/* (drawn again, whole: ours now) */
#ifdef MACPLUS
	if (kc)				/* (taken off as drawn, its part there left out:
					 * now the kernel's pointer may go there again) */
		kc->lx0 = kc->lx1 = 0;
#endif
}

static void scr_touch(struct rect r)
{
	int i;

	if (fb != scr_fb)
		return;
	for (i = 0; i < nwins; i++) {
		struct win *w = wins[i];

		if (w->ops == &aw_ops && w != drawing_for && ((struct awin *)w->data)->leased &&
		    !r_empty(r_and(r, ((struct awin *)w->data)->lease)))
			lease_off(w);
	}
}

#ifndef MACPLUS
/* over a leased window that wants no pointer at all (NPF_NOPTR): its tip
 * (the rest of it, partly over one, is cut off there: ptr_lease_bits) */
static int ptr_leased(void)
{
	struct rect p = R(mx, my, mx + 1, my + 1);
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &aw_ops && ((struct awin *)wins[i]->data)->leased &&
		    ((struct awin *)wins[i]->data)->noptr &&
		    !r_empty(r_and(p, ((struct awin *)wins[i]->data)->lease)))
			return 1;
	return 0;
}

/* a leased window in r (the pointer's place: its bytes looked at then) */
static int lease_in(struct rect r)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &aw_ops && ((struct awin *)wins[i]->data)->leased &&
		    !r_empty(r_and(r, ((struct awin *)wins[i]->data)->lease)))
			return 1;
	return 0;
}

/* the pixels of screen byte bx in row y over a leased window (whose app
 * draws the pointer there itself, or wants none) */
static u8 ptr_lease_bits(int y, int bx)
{
	u8 bits = 0;
	int i;

	for (i = 0; i < nwins; i++) {
		struct awin *a = wins[i]->data;
		int lo, hi;

		if (wins[i]->ops != &aw_ops || !a->leased ||
		    y < a->lease.y0 || y >= a->lease.y1)
			continue;
		lo = a->lease.x0 - 8 * bx;
		hi = a->lease.x1 - 8 * bx;
		if (lo >= 8 || hi <= 0)
			continue;
		bits |= (0xff >> (lo > 0 ? lo : 0)) & (0xff << (8 - (hi < 8 ? hi : 8)));
	}
	return bits;
}

#endif

/* each loop: each NPF_DIRECT window leased if it can be, and not if not */
static void leases_check(void)
{
	struct rect part[16];
	int i;

	for (i = 0; i < nwins; i++) {
		struct win *w = wins[i];
		struct awin *a;
		struct rect c;
		int can;

		if (w->ops != &aw_ops)
			continue;
		a = w->data;
		if (!a->direct)
			continue;
		c = w_content(w);
		can = a->c && a->c->in >= 0 && !quiet() && !w->tile && !w->shaded && i == nwins - 1 &&
		      !dock_occludes(c) && (!full_c || a->c == full_c) &&
		      c.x0 >= 0 && c.y0 >= MBH && c.x1 <= SW && c.y1 <= SH &&
		      aw_visible(w, part, 16) == 1 && r_eq(part[0], c);
		if (a->leased && (!can || !r_eq(a->lease, c)))
			lease_off(w);
		if (can && !a->leased) {
			short f[7] = { 1, c.x0, c.y0, c.x1 - c.x0, c.y1 - c.y0, mx - c.x0, my - c.y0 };

			ptr_hide_r0(c);
			a->lease = c;
			a->leased = 1;
#ifdef MACPLUS
			if (kc && a->noptr) {	/* (else the kernel draws the pointer over it:
						 * the game steps it aside as it draws) */
				kc->lx0 = c.x0;
				kc->ly0 = c.y0;
				kc->lx1 = c.x1;
				kc->ly1 = c.y1;
			}
#endif
			app_send(a->c, NE_DIRECT, a->id, f, 7, NULL, 0);
		}
	}
}

static int saver_direct_busy(void)
{
	int i;

	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &aw_ops && ((struct awin *)wins[i]->data)->leased)
			return 1;
	return 0;
}

/* a running app of this name: its windows brought to the front (unless
 * it opted into NPF_MULTI / NUG_MULTI) */
static int app_activate_name(const char *name)
{
	int i, j;

	if (builtin_activate(name))
		return 1;
	for (i = 0; i < NAPPC; i++) {
		struct appc *c = &appcs[i];

		if (!c->pid || c->multi || strcasecmp(c->name, name))
			continue;
		for (j = nwins - 1; j >= 0; j--) {
			struct win *w = wins[j];

			if (w->ops == &aw_ops && ((struct awin *)w->data)->c == c) {
				win_present(w);
				break;
			}
		}
		return 1;
	}
	return 0;
}

static void app_name_from_path(const char *path, char *out, int n)
{
	const char *b = strrchr(path, '/');

	b = b ? b + 1 : path;
	if (!strncmp(b, ".run", 4) && strchr(b, '-'))
		b = strchr(b, '-') + 1;	/* (a ProFile app's copy: /tmp/.runN-Name) */
	strncpy(out, b, (size_t)n - 1);
	out[n - 1] = 0;
}

/* the app identity of a window, for the dock */
static void win_app_key(struct win *w, char *out, int n)
{
	const char *s = NULL;

	out[0] = 0;
	if (w->ops == &term_ops)
		s = "NugTerm";
	else if (w->ops == &aw_ops) {
		struct awin *a = w->data;

		if (a && a->c && a->c->name[0])
			s = a->c->name;
	} else if (w->ops->app && w->ops->app[0])
		s = w->ops->app;
	if (!s || !*s)
		s = w->title;
	if (!s)
		return;
	strncpy(out, s, (size_t)n - 1);
	out[n - 1] = 0;
}

static int dock_avail(const char *name)
{
	int i;

	if (builtin(name))
		return 1;
	for (i = 0; i < nsdk; i++)
		if (!strcasecmp(sdk_names[i], name))
			return 1;
#ifdef APPDISK
	if (pf_find(name) >= 0 && dicons[(int)pf_from[pf_find(name)]].state == VS_HFS)
		return 1;
#endif
	return 0;
}

static void dock_launch(const char *name)
{
	const struct app *a = builtin(name);
	int i;

	if (a) {
		run_builtin_app(a);
		return;
	}
	sdk_scan();
	for (i = 0; i < nsdk; i++)
		if (!strcasecmp(sdk_names[i], name)) {
			sdk_run(i);
			return;
		}
#ifdef APPDISK
	if (pf_find(name) >= 0) {
		pf_app_open(name);
		return;
	}
#endif
	{
		char m[80];

		m[0] = 0;
		cat(m, sizeof(m), "\"", name, "\" isn't available.", (char *)0);
		alert(m, "OK", NULL, NULL);
	}
}

static void app_read0(void) { app_read(&appcs[0]); }
static void app_read1(void) { app_read(&appcs[1]); }
static void app_read2(void) { app_read(&appcs[2]); }
static void app_read3(void) { app_read(&appcs[3]); }
static void app_read4(void) { app_read(&appcs[4]); }
static void app_read5(void) { app_read(&appcs[5]); }

/* path started as an app (run: a copy to delete when it ends) */
static int app_launch(const char *path, const char *run)
{
	static void (*const rd[NAPPC])(void) = {
		app_read0, app_read1, app_read2, app_read3, app_read4, app_read5
	};
	struct appc *c = NULL;
	int to[2], from[2], i;
	short f[8];
	u8 hello[16 + CH_COUNT];
	char nm[24];

	app_name_from_path(path, nm, sizeof(nm));
	if (app_activate_name(nm))
		return 0;
	for (i = 0; i < NAPPC && !c; i++)
		if (!appcs[i].pid)
			c = &appcs[i];
	if (!c) {
		alert("No more apps can be open.\nQuit one first.", "OK", NULL, NULL);
		return -1;
	}
	i = c - appcs;
	if (!c->buf && !(c->buf = malloc(NP_MAX)))
		return -1;
	if (pipe(to) < 0)
		return -1;
	if (pipe(from) < 0) {
		close(to[0]);
		close(to[1]);
		return -1;
	}
	fcntl(to[0], F_SETFD, FD_CLOEXEC);
	fcntl(to[1], F_SETFD, FD_CLOEXEC);
	fcntl(from[0], F_SETFD, FD_CLOEXEC);
	fcntl(from[1], F_SETFD, FD_CLOEXEC);
	launch_busy_until = now_ms() + 4000;
	ptr_pick();
	c->pid = vfork();
	if (c->pid == 0) {
		int nul = open("/dev/null", O_RDWR);

		/* (out of the way of 3 and 4 first) */
		int a = fcntl(to[0], F_DUPFD, 10), b = fcntl(from[1], F_DUPFD, 10);

		dup2(a, NP_FROM);		/* (dup2: open across the exec) */
		dup2(b, NP_TO);
		close(a);
		close(b);
		if (nul >= 0) {
			dup2(nul, 0);
			dup2(nul, 1);
			dup2(nul, 2);
		}
		/* (a little behind the desktop: a game busy every frame still
		 * leaves it the pointer and the menus at once) */
		setpriority(PRIO_PROCESS, 0, 4);
		execl(path, path, app_arg, (char *)0);
		_exit(127);
	}
	app_arg = NULL;
	close(to[0]);
	close(from[1]);
	if (c->pid < 0) {
		close(to[1]);
		close(from[0]);
		c->pid = 0;
		launch_busy_until = 0;
		ptr_pick();
		return -1;
	}
	c->out = to[1];
	c->in = from[0];
	c->n = 0;
	c->opened = 0;
	c->reaped = 0;
	c->caps = 0;
	c->multi = 0;
	c->clip_win = 0;
	c->clip = R(0, 0, 0, 0);
	app_name_from_path(path, c->name, sizeof(c->name));
	c->run[0] = 0;
	if (run)
		strncpy(c->run, run, sizeof(c->run) - 1);
	c->exe[0] = 0;
	strncpy(c->exe, path, sizeof(c->exe) - 1);
#ifdef APPDISK
	c->pfloc[0] = c->pfarg[0] = 0;
	c->retried = 0;
	last_app = c;
#endif
	fcntl(c->out, F_SETFD, FD_CLOEXEC);
	fcntl(c->in, F_SETFD, FD_CLOEXEC);
	fcntl(c->out, F_SETFL, O_NONBLOCK);
	fcntl(c->in, F_SETFL, O_NONBLOCK);
	fd_watch(c->in, rd[i]);
	f[0] = SW;
	f[1] = SH;
	f[2] = font_h;
	f[3] = font_asc;
	f[4] = FW;
	f[5] = FH;
	f[6] = CH_FIRST;
	f[7] = CH_COUNT;
	memcpy(hello, sf_w, CH_COUNT);
	memcpy(hello + CH_COUNT, desk_pat, 8);	/* (and the desktop's pattern) */
	app_send(c, NE_HELLO, 0, f, 8, hello, CH_COUNT + 8);
	return 0;
}

/* the apps of their own in /apps (the Apps menu's, after the built-in ones) */
#ifndef NSDK
#define NSDK	8
#endif

#ifdef NO_HFS
static int sdk_loaded;
static struct win *sdk_wait;

static void sdk_wait_done(void)
{
	if (sdk_wait) {
		struct win *w = sdk_wait;

		sdk_wait = NULL;
		win_close(w);
	}
}

static int sdk_dir_idx(const char *dir)
{
	int i;

	for (i = 0; i < nsdk_dirs; i++)
		if (!strcmp(sdk_dirs[i], dir))
			return i;
	if (nsdk_dirs >= NSDK_DIRS)
		return -1;
	strncpy(sdk_dirs[nsdk_dirs], dir, 31);
	sdk_dirs[nsdk_dirs][31] = 0;
	return nsdk_dirs++;
}

static void apps_write_index(void)
{
	int fd, i;
	char line[80];

	fd = open("/apps/.apps.idx", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return;
	for (i = 0; i < nsdk; i++) {
		line[0] = 0;
		if (sdk_hidden[i])
			strcat(line, "-");
		if (sdk_cat[i] >= 0 && sdk_cat[i] < nsdk_dirs)
			cat(line, sizeof(line), sdk_dirs[(int)sdk_cat[i]], "/", sdk_names[i], "\n", (char *)0);
		else
			cat(line, sizeof(line), sdk_names[i], "\n", (char *)0);
		write(fd, line, strlen(line));
	}
	close(fd);
}

static void apps_scan_fs(void)
{
	DIR *d = opendir("/apps");
	struct dirent *de;
	char p[128];
	struct stat st;

	nsdk = 0;
	nsdk_dirs = 0;
	if (!d)
		return;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.' || strlen(de->d_name) > 31)
			continue;
		strcpy(p, "/apps/");
		strcat(p, de->d_name);
		if (lstat(p, &st) < 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			DIR *sd;
			struct dirent *sde;
			int ci = sdk_dir_idx(de->d_name);

			if (ci < 0)
				continue;
			if ((sd = opendir(p))) {
				while ((sde = readdir(sd)) && nsdk < NSDK) {
					char sp[160];
					struct stat sst;

					if (sde->d_name[0] == '.' || strlen(sde->d_name) > 31)
						continue;
					sp[0] = 0;
					cat(sp, sizeof(sp), p, "/", sde->d_name, (char *)0);
					if (lstat(sp, &sst) < 0 || !S_ISREG(sst.st_mode))
						continue;
					strcpy(sdk_names[nsdk], sde->d_name);
					sdk_cat[nsdk] = ci;
					sdk_hidden[nsdk++] = 0;
				}
				closedir(sd);
			}
		} else if (S_ISREG(st.st_mode) && nsdk < NSDK) {
			strcpy(sdk_names[nsdk], de->d_name);
			sdk_cat[nsdk] = -1;
			sdk_hidden[nsdk++] = 0;
		}
	}
	closedir(d);
	/* sort alphabetically by folder/name */
	{
		int i, j;

		for (i = 1; i < nsdk; i++)
			for (j = i; j > 0; j--) {
				char a[70], b[70];

				a[0] = b[0] = 0;
				if (sdk_cat[j - 1] >= 0)
					cat(a, sizeof(a), sdk_dirs[(int)sdk_cat[j - 1]], "/", sdk_names[j - 1], (char *)0);
				else
					strcpy(a, sdk_names[j - 1]);
				if (sdk_cat[j] >= 0)
					cat(b, sizeof(b), sdk_dirs[(int)sdk_cat[j]], "/", sdk_names[j], (char *)0);
				else
					strcpy(b, sdk_names[j]);
				if (strcasecmp(a, b) <= 0)
					break;
				{
					char tn[32];
					signed char tc = sdk_cat[j];
					u8 th = sdk_hidden[j];

					strcpy(tn, sdk_names[j]);
					strcpy(sdk_names[j], sdk_names[j - 1]);
					strcpy(sdk_names[j - 1], tn);
					sdk_cat[j] = sdk_cat[j - 1];
					sdk_cat[j - 1] = tc;
					sdk_hidden[j] = sdk_hidden[j - 1];
					sdk_hidden[j - 1] = th;
				}
			}
	}
}

static void apps_rebuild_index(void)
{
	/* Preserve hidden flags from current table before re-scanning /apps */
	char (*old_h)[68] = NULL;
	int nold = 0, i, j;

	if (nsdk > 0 && (old_h = malloc(nsdk * sizeof(*old_h)))) {
		for (i = 0; i < nsdk; i++)
			if (sdk_hidden[i]) {
				old_h[nold][0] = 0;
				if (sdk_cat[i] >= 0 && sdk_cat[i] < nsdk_dirs)
					cat(old_h[nold], sizeof(old_h[0]), sdk_dirs[(int)sdk_cat[i]], "/", sdk_names[i], (char *)0);
				else
					strcpy(old_h[nold], sdk_names[i]);
				nold++;
			}
	}
	apps_scan_fs();
	sdk_loaded = 1;
	if (old_h) {
		for (i = 0; i < nsdk; i++) {
			char cur[68];

			cur[0] = 0;
			if (sdk_cat[i] >= 0 && sdk_cat[i] < nsdk_dirs)
				cat(cur, sizeof(cur), sdk_dirs[(int)sdk_cat[i]], "/", sdk_names[i], (char *)0);
			else
				strcpy(cur, sdk_names[i]);
			for (j = 0; j < nold; j++)
				if (!strcmp(cur, old_h[j])) {
					sdk_hidden[i] = 1;
					break;
				}
		}
		free(old_h);
	}
	apps_write_index();
}

static void sdk_scan(void)
{
	int fd, n;
	char buf[2048];

	if (sdk_loaded)
		return;
	sdk_loaded = 1;
	nsdk = 0;
	nsdk_dirs = 0;

	/* Fast path: read pre-configured /apps/.apps.idx (single SCSI sector) */
	fd = open("/apps/.apps.idx", O_RDONLY);
	if (fd >= 0) {
		n = read(fd, buf, sizeof(buf) - 1);
		close(fd);
		if (n > 0) {
			char *p = buf, *e;

			buf[n] = 0;
			while (*p && nsdk < NSDK) {
				char *sl;
				int ci = -1, hid = 0;

				e = strchr(p, '\n');
				if (e)
					*e++ = 0;
				else
					e = p + strlen(p);
				if (*p && *p != '#' && *p != '.') {
					int l = strlen(p);

					if (l > 0 && p[l - 1] == '\r')
						p[--l] = 0;
					if (*p == '-') {
						hid = 1;
						p++;
					}
					sl = strchr(p, '/');
					if (sl) {
						*sl++ = 0;
						ci = sdk_dir_idx(p);
						p = sl;
					}
					if (*p && strlen(p) <= 31 && (ci >= 0 || !sl)) {
						strcpy(sdk_names[nsdk], p);
						sdk_cat[nsdk] = ci;
						sdk_hidden[nsdk++] = hid;
					}
				}
				p = e;
			}
			return;
		}
	}

	/* Fallback if .apps.idx is missing: one-time directory scan */
	apps_scan_fs();
}

static void sdk_run(int i)
{
	char p[128], m[60];
	const struct app *a;

	if (i < 0 || i >= nsdk)
		return;
	p[0] = 0;
	if (sdk_cat[i] >= 0 && sdk_cat[i] < nsdk_dirs)
		cat(p, sizeof(p), "/apps/", sdk_dirs[(int)sdk_cat[i]], "/", sdk_names[i], (char *)0);
	else
		cat(p, sizeof(p), "/apps/", sdk_names[i], (char *)0);
	if ((a = builtin_stub(p))) {
		run_builtin_app(a);
		return;
	}
	if (app_activate_name(sdk_names[i]))
		return;
	sdk_wait_done();
	m[0] = 0;
	cat(m, sizeof(m), "Opening ", sdk_names[i], "...", (char *)0);
	sdk_wait = wait_open(m);
	if (app_launch(p, NULL) < 0)
		sdk_wait_done();
}
#else
static void sdk_scan(void)
{
	DIR *d = opendir("/apps");
	struct dirent *de;
	char p[80];
	struct stat st;

	nsdk = 0;
	if (!d)
		return;
	while ((de = readdir(d)) && nsdk < NSDK) {
		if (de->d_name[0] == '.' || strlen(de->d_name) > 31)
			continue;
		strcpy(p, "/apps/");
		strcat(p, de->d_name);
		if (lstat(p, &st) < 0 || !S_ISREG(st.st_mode) || !is_app_file(p))
			continue;
		strcpy(sdk_names[nsdk++], de->d_name);
	}
	closedir(d);
}

static void sdk_run(int i)
{
	char p[80];

	if (i < 0 || i >= nsdk)
		return;
	strcpy(p, "/apps/");
	strcat(p, sdk_names[i]);
	if (!app_activate_name(sdk_names[i]))
		app_launch(p, NULL);
}
#endif

/* at the end: the apps told (their pipes closed), and waited for a little */
#ifdef ROOMCHECK
/* apps open, or terminals (Free Memory quits them) */
static int apps_open(void)
{
	int i;

	for (i = 0; i < NAPPC; i++)
		if (appcs[i].pid > 0)
			return 1;
	for (i = 0; i < nwins; i++)
		if (wins[i]->ops == &term_ops)
			return 1;
	return 0;
}
#endif

static void apps_stop(void)
{
	int i;

	for (i = 0; i < NAPPC; i++)
		if (appcs[i].pid > 0) {
			kill(appcs[i].pid, SIGTERM);
			if (appcs[i].run[0])
				unlink(appcs[i].run);
		}
}

/* ---- the desktop's icons: a click, a double click ---- */

#ifdef FINDER
static void short_open(int i);
#endif

static void desk_click(int dbl)
{
	int i;

	for (i = 0; i < NDICONS; i++) {
		struct rect r = dicon_rect(i);
		int ix = dix(i) + (DIW - 32) / 2, cx = dix(i) + DIW / 2, lw;
		char l[16], l2[16];

		if (!shown(i))
			continue;
#if defined(FINDER) && !defined(MACPLUS)	/* (as draw_desk_icon) */
		wrap2(dicons[i].name, DIW - LABEL_IN, l, l2);
		lw = max(str_w(l), str_w(l2));
#else
		fit(l, dicons[i].name, DIW - LABEL_IN);
		l2[0] = 0;
		lw = str_w(l);
#endif

		/* the icon, or its label */
		if ((r_in(R(ix, r.y0, ix + 32, r.y0 + 33), mx, my)) ||
		    r_in(R(cx - lw / 2 - 2, r.y0 + 34, cx - lw / 2 + lw + 2,
			   r.y0 + 35 + font_h + (l2[0] ? font_h + 1 : 0)), mx, my))
			break;
	}
	if (i == NDICONS)
		i = -1;
#ifdef FINDER
	if (!dbl && i >= 0 && i == dsel && (i <= 2 || dicons[i].state == VS_SHORT) &&
	    my >= diy(i) + 34) {	/* (a disk's name, a shortcut's) */
		ren.pend = 1;
		ren.at = now_ms() + DBL_MS;
		ren.serial = 0;
		ren.item = -1;
		ren.desk = i;
	}
	if (dbl)
		ren.pend = 0;
#endif
	if (dbl && i >= 0 && i == dsel) {
#ifdef FINDER
		if (dicons[i].state == VS_SHORT) {
			short_open(i);
			return;
		}
		if (i == TRASH) {
		}
#endif
		if (dicons[i].path)
			folder_open(i, dicons[i].path, dicons[i].name);
#ifdef MACDISK
		else if (dicons[i].state == VS_HFS) {
			char root[40];

			strcpy(root, dicons[i].name);
			strcat(root, ":");
			folder_open(i, root, dicons[i].name);
		} else if (i == 2 || i == 3)
			initialize(i);
#endif
		return;
	}
#ifdef FINDER
	if (i >= 0 && !dbl && (shift_state() & 1)) {	/* Shift: one more, or one less */
		int k;

		ren.pend = 0;
		select_only(NULL, -1, dsel);		/* (no folder's at once) */
		for (k = 0; k < nwins; k++)
			if (wins[k]->ops->draw == folder_draw) {
				struct folder *f = wins[k]->data;
				int j;

				for (j = 0; j < f->n; j++)
					if (f->items[j].picked) {
						f->items[j].picked = 0;
						folder_cell_redraw(wins[k], j);
					}
			}
		if (dsel >= 0)
			dpick |= 1u << dsel;
		dpick ^= 1u << i;
		k = dsel;
		dsel = (dpick >> i & 1) ? i : -1;
		for (k = 0; k < NDICONS && dsel < 0; k++)
			if (dpick >> k & 1)
				dsel = k;
		repaint(dicon_rect(i));
		if (dpick >> i & 1)
			drag_start(NULL, 0, i);
		return;
	}
	if (i >= 0 && ((dpick >> i & 1) || i == dsel) && dsel_count() > 1) {
		if (dsel >= 0)			/* (one of several: all dragged) */
			dpick |= 1u << dsel;
		dpick |= 1u << i;
		dsel = i;
		drag_start(NULL, 0, i);
		drag.keep = 1;
		return;
	}
	if (dpick)
		picks_clear();
#endif
	select_only(NULL, -1, i);
#ifdef FINDER
	if (i >= 0)			/* (moved about the desktop, or a shortcut trashed) */
		drag_start(NULL, 0, i);
	else if (!dbl) {		/* the space: a box, the icons it takes selected */
		drag_start(NULL, -1, -1);
		drag.box = 1;
		drag.bx = mx;
		drag.by = my;
	}
#else
	if (is_mac(i))
		drag_start(NULL, 0, i);
#endif
}

/* ---- the menus ---- */

static struct rect menu_rect(void)
{
	return R(menu_x, menu_y, menu_x + menu_w, menu_y + menu_h);
}

static int mitem_y(int i)
{
	int y = menu_y + 2, k;

	for (k = 0; k < i; k++)
		y += mitem_h(&mitems[k]);
	return y;
}

static void draw_mitem(int i, int hot)
{
	struct mitem *m = &mitems[i];
	int y = mitem_y(i), x;

	if (!m->label[0]) {			/* a dotted separator */
		for (x = 1; x < menu_w - 3; x += 2)
			fill(menu_x + x, y + 3, menu_x + x + 1, y + 4, BLACK);
		return;
	}
	fill(menu_x + 1, y, menu_x + menu_w - 3, y + MITEM_H, hot ? BLACK : WHITE);
	text(menu_x + 14, y + (MITEM_H - font_h) / 2, m->label, hot ? WHITE : BLACK);
	if (m->check) {			/* a check mark */
		static const u16 tick[7] = { 0x0200, 0x0600, 0x0c00, 0x9800, 0xf000, 0x6000, 0x2000 };

		blit(menu_x + 3, y + (MITEM_H - 7) / 2, 7, 7, tick, hot ? P_CLR : P_SET);
	}
	if (m->key) {			/* the Command key's cloverleaf, the key */
		static const u16 clover[9] = {
			0x6300, 0x9480, 0x9480, 0x7F00, 0x1400, 0x7F00, 0x9480, 0x9480, 0x6300
		};
		char k[2] = { m->key, 0 };

		blit(menu_x + menu_w - 32, y + 3, 9, 9, clover, hot ? P_CLR : P_SET);
		text(menu_x + menu_w - 20, y + (MITEM_H - font_h) / 2, k, hot ? WHITE : BLACK);
	}
	if (m->action == A_SUB) {		/* a menu of its own: a triangle */
		int k;

		for (k = 0; k < 4; k++)
			fill(menu_x + menu_w - 16 + k, y + MITEM_H / 2 - 4 + k, menu_x + menu_w - 15 + k,
			     y + MITEM_H / 2 + 4 - k, hot ? WHITE : BLACK);
	}
	if (!m->enabled)			/* grayed: half its pixels out */
		fill(menu_x + 1, y, menu_x + menu_w - 3, y + MITEM_H, DIM);
}

/*
 * A submenu (the Apps menu's Accessories, Games ...): opened at its
 * item's right while that item's hot, its own items, what's under it
 * kept as the menu's is.
 */
#if defined(APPDISK) || defined(NO_HFS)
/* (its items: allocated while it's open -- kept, 1.2 KB, they took the
 * desktop's data past the 32 KB a process may have beside a shell) */
static struct mitem *subitems;
static int sub_n, sub_x, sub_y, sub_w, sub_h, sub_hot = -1, sub_open, sub_of = -1;
static u8 *sub_under;
static int sub_bx, sub_bw;

static struct rect sub_rect(void) { return R(sub_x, sub_y, sub_x + sub_w, sub_y + sub_h); }

static void draw_subitem(int i, int hot)
{
	int y = sub_y + 2 + i * MITEM_H;

	fill(sub_x + 1, y, sub_x + sub_w - 3, y + MITEM_H, hot ? BLACK : WHITE);
	text(sub_x + 14, y + (MITEM_H - font_h) / 2, subitems[i].label, hot ? WHITE : BLACK);
}

static void close_sub(void)
{
	struct rect b = sub_rect(), old = clip;
	int y;

	free(subitems);
	subitems = NULL;
	if (!sub_open)
		return;
	ptr_hide_r(b);
	if (sub_under) {
		for (y = b.y0; y < b.y1 && y < SH; y++)
			memcpy(fb + y * STRIDE + sub_bx, sub_under + (y - b.y0) * sub_bw, sub_bw);
		free(sub_under);
		sub_under = NULL;
	} else {
		clip = R(0, 0, SW, SH);
		repaint(b);
		clip = old;
	}
	sub_open = 0;
	sub_hot = sub_of = -1;
}

static int mitem_y(int i);

static void open_sub(int item)
{
	struct rect b, old = clip;
	int i, j, w = 0, y;

	close_sub();
	sub_n = 0;
#ifdef NO_HFS
	if (!(subitems = malloc(NSDK * sizeof(*subitems))))
		return;
	for (i = 0; i < nsdk && sub_n < NSDK; i++)
		if (!sdk_hidden[i] && sdk_cat[i] == mitems[item].arg) {
			struct mitem *m = &subitems[sub_n++];

			memset(m, 0, sizeof(*m));
			strncpy(m->label, sdk_names[i], sizeof(m->label) - 1);
			m->action = A_SDK;
			m->arg = i;
			m->enabled = 1;
		}
#else
	if (!(subitems = malloc(NPF * sizeof(*subitems))))
		return;
	{				/* its kind's apps, by name */
		struct appent l[NAPPS + 8 + NPF];
		int n = app_list(l, (int)(sizeof(l) / sizeof(l[0])));

		for (i = 0; i < n && sub_n < NPF; i++)
			if (l[i].cat == mitems[item].arg) {
				struct mitem *m = &subitems[sub_n++];

				memset(m, 0, sizeof(*m));
				strncpy(m->label, l[i].name, sizeof(m->label) - 1);
				m->action = l[i].action;
				m->arg = l[i].arg;
				m->enabled = 1;
			}
	}
#endif
	for (i = 1; i < sub_n; i++)
		for (j = i; j > 0 && strcasecmp(subitems[j - 1].label, subitems[j].label) > 0; j--) {
			struct mitem t = subitems[j];

			subitems[j] = subitems[j - 1];
			subitems[j - 1] = t;
		}
	if (!sub_n)
		return;
	for (i = 0; i < sub_n; i++)
		w = max(w, str_w(subitems[i].label));
	sub_w = w + 28 + 2;
	sub_h = 2 + sub_n * MITEM_H + 4;
	sub_x = menu_x + menu_w - 4;
	sub_y = mitem_y(item) - 2;
	if (sub_x + sub_w > SW)		/* (no room at the right: at the left) */
		sub_x = menu_x - sub_w + 4;
	if (sub_y + sub_h > SH)
		sub_y = SH - sub_h;
	b = sub_rect();
	ptr_hide_r(b);
	sub_bx = b.x0 >> 3;
	sub_bw = ((b.x1 + 7) >> 3) - sub_bx;
	sub_under = malloc(sub_bw * (b.y1 - b.y0));
	if (sub_under)
		for (y = b.y0; y < b.y1; y++)
			memcpy(sub_under + (y - b.y0) * sub_bw, fb + y * STRIDE + sub_bx, sub_bw);
	clip = R(0, 0, SW, SH);
	fill(sub_x, sub_y, sub_x + sub_w, sub_y + sub_h, WHITE);
	rect(sub_x, sub_y, sub_w - 2, sub_h - 2, BLACK);
	fill(sub_x + sub_w - 2, sub_y + 2, sub_x + sub_w, sub_y + sub_h, BLACK);
	fill(sub_x + 2, sub_y + sub_h - 2, sub_x + sub_w, sub_y + sub_h, BLACK);
	for (i = 0; i < sub_n; i++)
		draw_subitem(i, 0);
	clip = old;
	sub_open = 1;
	sub_of = item;
	sub_hot = -1;
}

static int subitem_at(int x, int y)
{
	if (!sub_open || x < sub_x + 1 || x >= sub_x + sub_w - 3 || y < sub_y + 2 ||
	    y >= sub_y + 2 + sub_n * MITEM_H)
		return -1;
	return (y - sub_y - 2) / MITEM_H;
}

static int in_sub(int x, int y)
{
	return sub_open && x >= sub_x && x < sub_x + sub_w && y >= sub_y && y < sub_y + sub_h;
}
#else
static const int sub_open = 0;
static void close_sub(void) { }
static int in_sub(int x, int y) { return 0; }
#endif

/*
 * A menu drawn off the screen and shown in one go (drawn there, its items
 * came one by one: a quarter second on the Plus), and kept: opened again
 * the same -- its items, where it is -- only put back on the screen.
 * (Only its rows' bytes are kept: a few KB a menu, on the heap.)
 */
#define MENU_PICS	4
static struct menu_pic {
	unsigned sig;
	struct rect r;
	u8 *rows;			/* r's bytes only: rows of bw, from byte bx */
	int bx, bw;
} menu_pics[MENU_PICS];

static unsigned menu_sig(void)
{
	unsigned h = 2166136261u;
	int i;
	const char *p;

	h = (h ^ (unsigned)open_menu) * 16777619u;
	h = (h ^ (unsigned)(menu_owner != NULL)) * 16777619u;
	h = (h ^ (unsigned)menu_ctx) * 16777619u;
	h = (h ^ (unsigned)(menu_x << 16 | menu_y)) * 16777619u;
	h = (h ^ (unsigned)(menu_w << 16 | menu_h)) * 16777619u;
	h = (h ^ (unsigned)menu_hot) * 16777619u;
	for (i = 0; i < menu_n; i++) {
		for (p = mitems[i].label; *p; p++)
			h = (h ^ (u8)*p) * 16777619u;
		h = (h ^ (unsigned)(mitems[i].enabled << 24 | mitems[i].check << 16 |
				    (u8)mitems[i].key << 8 | mitems[i].action)) * 16777619u;
	}
	return h;
}

static void draw_menu_now(void)
{
	int i, x = menu_x, y = menu_y, w = menu_w, h = menu_h;

	fill(x, y, x + w, y + h, WHITE);
	rect(x, y, w - 2, h - 2, BLACK);
	fill(x + w - 2, y + 2, x + w, y + h, BLACK);	/* the shadow */
	fill(x + 2, y + h - 2, x + w, y + h, BLACK);
	for (i = 0; i < menu_n; i++)
		draw_mitem(i, i == menu_hot);
}

/* a menu's picture on the screen: all of its rectangle but the corners its
 * shadow leaves (what's under it shows there: not the picture's) */
static void menu_put(const struct menu_pic *mp)
{
	int x = menu_x, y = menu_y, w = menu_w, h = menu_h;
	struct rect r = mp->r;

	pic_put(mp->rows, mp->bw, mp->bx, r.y0, r_and(r, R(x, y, x + w - 2, y + 2)));
	pic_put(mp->rows, mp->bw, mp->bx, r.y0, r_and(r, R(x, y + 2, x + w, y + h - 2)));
	pic_put(mp->rows, mp->bw, mp->bx, r.y0, r_and(r, R(x + 2, y + h - 2, x + w, y + h)));
}

/* (pre: drawn ahead, kept but not shown -- menu_prerender) */
static void draw_menu_to(int pre)
{
	struct rect old = clip, r = r_and(menu_rect(), R(0, 0, SW, SH));
	struct menu_pic *mp = NULL;
	unsigned sig;
	int i, h = r.y1 - r.y0;
	u8 *buf;

	clip = R(0, 0, SW, SH);
	if (fb != scr_fb || stride != STRIDE || r_empty(r)) {
		if (!pre)
			draw_menu_now();
		clip = old;
		return;
	}
	sig = menu_sig();
	for (i = 0; i < MENU_PICS; i++)
		if (menu_pics[i].rows && menu_pics[i].sig == sig && r_eq(menu_pics[i].r, r)) {
			if (!pre)
				menu_put(&menu_pics[i]);	/* (as it was drawn before) */
			clip = old;
			return;
		}
	/* (a slot for it: this menu's own, by its title, else a free one) */
	i = open_menu >= 0 && open_menu < MENU_PICS && !menu_owner ? open_menu : MENU_PICS - 1;
	mp = &menu_pics[i];
	free(mp->rows);
	mp->rows = NULL;
	buf = malloc(h * STRIDE);	/* (drawn as the screen's rows, kept as its bytes) */
	if (!buf) {
		if (!pre)
			draw_menu_now();
		clip = old;
		return;
	}
	fb = buf - r.y0 * STRIDE;
	draw_menu_now();
	fb = scr_fb;
	mp->bx = r.x0 >> 3;
	mp->bw = ((r.x1 + 7) >> 3) - mp->bx;
	mp->rows = malloc(h * mp->bw);
	if (mp->rows)
		for (i = 0; i < h; i++)
			memcpy(mp->rows + i * mp->bw, buf + i * STRIDE + mp->bx, mp->bw);
	mp->sig = sig;
	mp->r = r;
	if (!pre) {
		if (mp->rows)
			menu_put(mp);
		else
			band_put(buf, r);
	}
	free(buf);
	clip = old;
}

static void draw_menu(void)
{
	draw_menu_to(0);
}

/*
 * The menu bar's menus drawn ahead, while nothing's happening (a second of
 * it): one at a time, each kept, so a menu opened the first time is shown
 * at once too. (A menu that's changed since -- an item grayed -- is drawn
 * anew when it opens, as ever.)
 */
static void menu_layout(struct win *owner, int which);
static int menu_pre_next;		/* the bar's next title to draw ahead (bar_set: 0) */

static int menu_pre_pending(void)
{
	return menu_pre_next < NTITLES;
}

static void menu_prerender(void)
{
	int which;

	if (open_menu >= 0 || quiet() || fb != scr_fb)
		return;
	while ((which = menu_pre_next++) < NTITLES) {
		open_menu = which;	/* (menu_sig's: as when it's opened) */
		menu_hot = -1;
		menu_layout(NULL, which);
		if (menu_n)
			draw_menu_to(1);
		open_menu = -1;
		menu_owner = NULL;
		menu_n = 0;
		return;			/* (one at a time) */
	}
}

static void close_menu(void)
{
	struct rect b;
	int y;

	if (open_menu < 0)
		return;
	close_sub();			/* (its submenu first: it's over it) */
	b = menu_rect();
	ptr_hide_r(R(0, 0, SW, b.y1));
	if (menu_under) {			/* put back what was under it */
		for (y = b.y0; y < b.y1 && y < SH; y++)
			memcpy(fb + y * STRIDE + under_bx, menu_under + (y - b.y0) * under_bw, under_bw);
		free(menu_under);
		menu_under = NULL;
	}
	clip = R(0, 0, SW, SH);
	if (!menu_ctx) {
		if (menu_owner)
			menu_owner->ops->menus->title(menu_owner, open_menu, 0);
		else
			draw_title(open_menu, 0);
	}
	open_menu = menu_hot = -1;
	if (menu_ctx) {
		menu_ctx = 0;
		ctx_build_cb = NULL;
	}
	menu_tracking = menu_sticky = 0;
	if (!under_bw)
		repaint(b);
	under_bw = 0;
	if (!r_empty(rep_pend)) {	/* (what changed while it was open) */
		b = rep_pend;
		rep_pend = R(0, 0, 0, 0);
		repaint(b);
	}
}

/* a menu's items, and its place and size (what it is, before it's drawn) */
static void menu_layout(struct win *owner, int which)
{
	int i, w = 0, keys = 0;

	menu_owner = owner;
	if (!menu_ctx || ctx_build_cb)
		menu_n = 0;
	if (menu_ctx) {
		menu_x = ctx_x;
		menu_y = ctx_y;
		if (ctx_build_cb)
			ctx_build_cb();
	} else if (owner)
		owner->ops->menus->build(owner, which, &menu_x, &menu_y);
	else {
		build_menu(which);
		menu_x = mtitle_x[which];
		menu_y = MBH - 1;
	}
	for (i = 0; i < menu_n; i++) {
		w = max(w, str_w(mitems[i].label) + (mitems[i].action == A_SUB ? 16 : 0));
		keys |= mitems[i].key;
	}
	menu_w = w + 28 + 2 + (keys ? 36 : 0);
	menu_h = 2 + 2 + 2;
	for (i = 0; i < menu_n; i++)
		menu_h += mitem_h(&mitems[i]);
	if (menu_x + menu_w > SW)
		menu_x = SW - menu_w;
	if (menu_y + menu_h > SH)
		menu_y = SH - menu_h;
	if (menu_x < 0)
		menu_x = 0;
	if (menu_y < 0)
		menu_y = 0;
}

/* a menu opened: the menu bar's (owner NULL), or a window's */
static void open_menu_at(struct win *owner, int which)
{
	struct rect b;
	int y;

	close_menu();
	menu_layout(owner, which);
	open_menu = which;
	menu_hot = -1;
	b = menu_rect();
	ptr_hide_r(R(0, 0, SW, b.y1));
	/* what's under it kept (none: it's drawn again when it closes) */
	under_bx = b.x0 >> 3;
	under_bw = ((b.x1 + 7) >> 3) - under_bx;
	menu_under = malloc(under_bw * (b.y1 - b.y0));
	if (menu_under)
		for (y = b.y0; y < b.y1; y++)
			memcpy(menu_under + (y - b.y0) * under_bw, fb + y * STRIDE + under_bx, under_bw);
	else
		under_bw = 0;
	clip = R(0, 0, SW, SH);
	if (owner)
		owner->ops->menus->title(owner, which, 1);
	else
		draw_title(which, 1);
	draw_menu();
}

static void open_menu_n(int which)
{
	open_menu_at(NULL, which);
}

/*
 * A context menu (right-click): a popup at x, y (screen terms). build fills
 * mitems (the caller's labels), choose gets the item chosen (and its arg).
 * It is the same menu the bar's is: one open at a time, the items taken
 * with the mouse (or a click outside closes it).
 */
static void open_context(int x, int y, void (*build)(void), void (*choose)(int, int))
{
	struct rect b;
	int by;

	close_menu();
	menu_ctx = 1;
	ctx_build_cb = build;
	ctx_choose_cb = choose;
	ctx_x = x;
	ctx_y = y;
	menu_layout(NULL, CTX_MENU);
	ctx_build_cb = NULL;
	if (!menu_n) {
		menu_ctx = 0;
		ctx_choose_cb = NULL;
		return;
	}
	open_menu = CTX_MENU;
	menu_hot = -1;
	menu_tracking = button ? 1 : 0;
	menu_sticky = button ? 0 : 1;
	b = menu_rect();
	ptr_hide_r(R(0, 0, SW, b.y1));
	under_bx = b.x0 >> 3;
	under_bw = ((b.x1 + 7) >> 3) - under_bx;
	menu_under = malloc(under_bw * (b.y1 - b.y0));
	if (menu_under)
		for (by = b.y0; by < b.y1; by++)
			memcpy(menu_under + (by - b.y0) * under_bw, fb + by * STRIDE + under_bx, under_bw);
	else
		under_bw = 0;
	clip = R(0, 0, SW, SH);
	draw_menu();
}

/* an app's NP_CONTEXTMENU: the SDK sends items; shown at its last click */
static void open_ctx_ready(int x, int y, void (*choose)(int, int))
{
	struct rect b;
	int by;

	close_menu();
	menu_ctx = 1;
	ctx_build_cb = NULL;
	ctx_choose_cb = choose;
	ctx_x = x;
	ctx_y = y;
	menu_layout(NULL, CTX_MENU);
	if (!menu_n) {
		menu_ctx = 0;
		ctx_choose_cb = NULL;
		return;
	}
	open_menu = CTX_MENU;
	menu_hot = -1;
	menu_tracking = button ? 1 : 0;
	menu_sticky = button ? 0 : 1;
	b = menu_rect();
	ptr_hide_r(R(0, 0, SW, b.y1));
	under_bx = b.x0 >> 3;
	under_bw = ((b.x1 + 7) >> 3) - under_bx;
	menu_under = malloc(under_bw * (b.y1 - b.y0));
	if (menu_under)
		for (by = b.y0; by < b.y1; by++)
			memcpy(menu_under + (by - b.y0) * under_bw, fb + by * STRIDE + under_bx, under_bw);
	else
		under_bw = 0;
	clip = R(0, 0, SW, SH);
	draw_menu();
}

static void app_ctx_choose(int item, int arg)
{
	struct appc *c = ctx_app_c;
	short id = arg >= 0 && arg < 24 ? ctx_ids[arg] : 0;

	(void)item;
	if (!id || !c || c->in < 0)
		return;
	{
		short f[1] = { id };

		app_send(c, NE_MENU, ctx_app_winid, f, 1, NULL, 0);
	}
}

/* NP_CONTEXTMENU: an app's popup menu (records as NP_MENUS's items) */
static void app_context_menu(struct appc *c, struct win *w, const u8 *p, int len)
{
	struct awin *a = w->data;
	int i = 0;

	close_menu();
	menu_n = 0;
	while (p && i + 5 <= len && menu_n < 24) {
		int id = p[i] << 8 | p[i + 1], flags = p[i + 3], l = p[i + 4];
		char lab[32];
		int k = l < 31 ? l : 31;

		if (i + 5 + l > len)
			break;
		if (l == 0 || (l == 1 && p[i + 5] == '-')) {
			add_mitem("", A_NONE, 0, 0);
		} else {
			memcpy(lab, p + i + 5, k);
			lab[k] = 0;
			add_mitem(lab, A_NONE, menu_n, (flags & NPM_ON) != 0);
			if (menu_n) {
				int idx = menu_n - 1;

				ctx_ids[idx] = (short)id;
				mitems[idx].arg = (u8)idx;
				mitems[idx].check = (flags & NPM_CHECK) != 0;
			}
		}
		i += 5 + l;
	}
	if (!menu_n)
		return;
	ctx_app_c = c;
	ctx_app_winid = a->id;
	open_ctx_ready(w->x + a->rcx, w->y + a->rcy, app_ctx_choose);
}

/* the title under the pointer, of the open menu's owner (the bar's) */
static int mtitle_at(int x, int y);

static int open_title_at(int x, int y)
{
	if (menu_ctx)
		return -1;
	if (menu_owner)
		return menu_owner->ops->menus->title_at(menu_owner, x, y);
	return mtitle_at(x, y);
}

static int mitem_at(int x, int y)
{
	int i;

	if (open_menu < 0 || x < menu_x + 1 || x >= menu_x + menu_w - 3)
		return -1;
	for (i = 0; i < menu_n; i++) {
		int iy = mitem_y(i);

		if (y >= iy && y < iy + mitem_h(&mitems[i]))
			return mitems[i].label[0] && mitems[i].enabled ? i : -1;
	}
	return -1;
}

static int mtitle_at(int x, int y)
{
	int i;

	if (y < 0 || y >= MBH)
		return -1;
	for (i = 0; i < NTITLES; i++)
		if (x >= mtitle_x[i] && x < mtitle_x[i] + mtitle_w[i])
			return i;
	return -1;
}

static void hfsd_stop(void);

static void do_restart(void)
{
	hfsd_stop();
	kill(1, SIGTERM);	/* (as reboot: init's) */
}

#ifdef ROOMCHECK
/*
 * "Boot into DOOM" (an app's NP_RESTART 1): the hard disk's second system
 * armed -- stage 2 boots it, once (floppy/stage2.c). Where its flag block
 * is: the boot blocks' payload offset (the first, at 0x8C), and there the
 * stage 2 header's (S2_ALT, its part 2 offset). 0, or -1: no DOOM here.
 */
static int doom_arm(void)
{
	unsigned char b[512];
	unsigned long off;
	int fd = open("/dev/hd0", O_RDWR), r = -1;

	if (fd < 0)
		return -1;
	if (read(fd, b, 512) != 512)
		goto out;
	off = (unsigned long)b[0x8C] << 24 | b[0x8D] << 16 | b[0x8E] << 8 | b[0x8F];
	if (off & 511 || lseek(fd, off, SEEK_SET) != (off_t)off || read(fd, b, 512) != 512 ||
	    memcmp(b, "MacPlusLinuxBoot", 16) || !(b[43] & 2))
		goto out;
	off = (unsigned long)b[28] << 24 | b[29] << 16 | b[30] << 8 | b[31];
	if (off & 511 || lseek(fd, off, SEEK_SET) != (off_t)off || read(fd, b, 512) != 512 ||
	    memcmp(b, "MacPlusLinuxDOOM", 16))
		goto out;
	b[16] = b[17] = b[18] = 0, b[19] = 1;	/* (armed) */
	if (lseek(fd, off, SEEK_SET) == (off_t)off && write(fd, b, 512) == 512)
		r = 0;
out:
	close(fd);
	return r;
}
#endif

static void do_shutdown(void)
{
	hfsd_stop();
	kill(1, SIGUSR2);	/* (as poweroff) */
}

static void do_quit(void)
{
	quit = 1;
}

#ifdef ROOMCHECK
/*
 * Free Memory: what to do as the desktop starts again (/tmp/.nugdesk-again:
 * the app to start, "r", and each folder window, "f", where it was), and
 * the desktop quit -- main then starts it again (again).
 */
static int again;

static void do_again(void)
{
	int fd = open("/tmp/.nugdesk-again", O_WRONLY | O_CREAT | O_TRUNC, 0644), i, k;
	char b[400], *q;

	if (fd >= 0) {
		b[0] = 0;
		cat(b, sizeof(b), "r\t", room_loc, "\t", room_name, "\t", room_arg, "\n", (char *)0);
		write(fd, b, strlen(b));
		for (i = 0; i < nwins; i++)
			if (wins[i]->ops == &folder_ops && !wins[i]->tile && !wins[i]->shaded) {
				struct folder *f = wins[i]->data;
				int v[5] = { f->vol, wins[i]->x, wins[i]->y, wins[i]->w, wins[i]->h };

				q = put_str(b, "f");
				for (k = 0; k < 5; k++) {
					*q++ = '\t';
					q = put_num(q, v[k], 0);
				}
				*q = 0;
				cat(b, sizeof(b), "\t", f->path, "\t", wins[i]->title, "\n", (char *)0);
				write(fd, b, strlen(b));
			}
		close(fd);
	}
	wait_open("Freeing memory...");
	again = 1;
	quit = 1;
}

static void room_ok(int yes)
{
	if (yes)
		close_editors(do_again);
}

/* (as it starts: what Free Memory left to do) */
static char *again_todo;
static char again_loc[170], again_name[32], again_arg[160];

static void again_load(void)
{
	char *p = slurp("/tmp/.nugdesk-again"), *e;

	unlink("/tmp/.nugdesk-again");
	if (!*p || !(again_todo = malloc(strlen(p) + 1)))
		return;
	strcpy(again_todo, p);
	if (p[0] == 'r' && (e = strchr(again_todo, '\n'))) {
		*e = 0;			/* (its fields: not the newline) */
		field(again_todo, 1, again_loc, sizeof(again_loc));
		field(again_todo, 2, again_name, sizeof(again_name));
		field(again_todo, 3, again_arg, sizeof(again_arg));
		memmove(again_todo, e + 1, strlen(e + 1) + 1);
	}
}

/* the folder windows that were open, those whose disks are here */
static void again_folders(void)
{
	char *l = again_todo, *e, v[8], path[120], title[40];
	int n[5], k, left = 0;

	if (!again_todo)
		return;
	for (; *l; l = e + 1) {
		if (!(e = strchr(l, '\n')))
			break;
		if (l[0] != 'f')
			continue;
		*e = 0;			/* (its fields: not the newline) */
		for (k = 0; k < 5; k++)
			n[k] = atoi(field(l, k + 1, v, sizeof(v)));
		if (is_mac(n[0]) && dicons[n[0]].state != VS_HFS) {
			left = 1;		/* (its disk not yet mounted) */
			*e = '\n';
			continue;
		}
		field(l, 6, path, sizeof(path));
		field(l, 7, title, sizeof(title));
		l[0] = '-';
		for (k = 0; k < 4; k++)
			next_place[k] = n[k + 1];
		folder_open(n[0], path, title);
		next_place[2] = 0;
		*e = '\n';
	}
	if (!left) {
		free(again_todo);
		again_todo = NULL;
	}
}

/* a disk's apps listed: the app Free Memory was for, started (its room
 * not offered again); or, none, the folders */
static void again_ready(int vol)
{
	if (again_name[0] && again_loc[0] == '@' && 2 + again_loc[1] - '0' == vol) {
		char loc[170], name[32], arg[160];

		strcpy(loc, again_loc);
		strcpy(name, again_name);
		strcpy(arg, again_arg);
		again_name[0] = 0;
		again_run = 1;
		pf_run(loc, name, arg[0] ? arg : NULL);
		if (!run_wait)		/* (started at once, or not at all) */
			again_after();
		return;
	}
	if (!again_name[0])
		again_folders();
}

static void again_after(void)
{
	if (!again_run)
		return;
	again_run = 0;
	again_folders();
}
#elif defined(APPDISK)
static void again_after(void) { }
#endif

/* (each NugEdit with changes asked first) */
static void restart_ok(int yes)
{
	if (yes)
		close_editors(do_restart);
}

static void shutdown_ok(int yes)
{
	if (yes)
		close_editors(do_shutdown);
}

static int launch_sysapp(const char *name, const char *arg)
{
	char path[96];

	path[0] = 0;
	cat(path, sizeof(path), "/apps/", name, (char *)0);
	if (access(path, X_OK) != 0)
		return 0;
	app_arg = arg;
	app_launch(path, NULL);
	app_arg = NULL;
	return 1;
}

static void do_mitem(int i)
{
	struct mitem m = mitems[i];
	struct win *owner = menu_owner;
	int t = open_menu, wasctx = menu_ctx;
	void (*cc)(int, int) = ctx_choose_cb;

	close_menu();
	if (wasctx) {
		if (cc)
			cc(i, m.arg);
		return;
	}
	if (owner) {
		owner->ops->menus->choose(owner, t, i);
		return;
	}
	switch (m.action) {
	case A_ABOUT:
		about();
		break;
	case A_SETTINGS:
		if (!launch_sysapp("Settings", NULL))
			settings_open();
		break;
	case A_RESTART:
		alert("Restart the " MACHINE "?", "Cancel", "Restart", restart_ok);
		break;
	case A_SHUTDOWN:
		alert("Shut down the " MACHINE "?", "Cancel", "Shut Down", shutdown_ok);
		break;
	case A_QUIT:
		close_editors(do_quit);
		break;
	case A_FOCUS:
		focus_running(m.arg);
		break;
	case A_COPY:
	case A_PASTE:
		editor_edit(m.action == A_COPY);
		break;
	case A_APP:
		run_builtin_app(&apps[m.arg]);
		break;
	case A_SDK:
		sdk_run(m.arg);
		break;
#ifdef APPDISK
	case A_PFAPP:
		pf_app_open(pf_apps[m.arg]);
		break;
#endif
#ifdef FINDER
	case A_VIEW:
	case A_SORT:
		view_do(m.action, m.arg);
		break;
	case A_ARRANGE:
		desk_arrange();
		break;
#ifdef APPMENUS
	case A_APPITEM:
		app_item(t, m.arg);
		break;
	case A_APPSW:
		app_switch(m.arg);
		break;
	case A_TERMITEM:
		term_item(m.arg);
		break;
	case A_WINITEM:
		win_item(i);
		break;
#endif
	case A_EMPTY:
		empty_trash();
		break;
#endif
#ifdef MACDISK
	case A_EJECT:
		eject(m.arg);
		break;
	case A_INIT:
		initialize(m.arg);
		break;
#endif
	}
}

/* ---- the mouse ---- */

static int drag_dx, drag_dy, drag_x, drag_y;	/* the outline: where */
static int drag_ow, drag_oh;			/* (and its size) */
static int drag_free, drag_px, drag_py;		/* (a side's window: pulled away from it --
						 * past 3 pixels -- its outline its size
						 * before; where the pointer was pressed) */
static int size_w, size_h;			/* sizing: the outline's size */
static struct win *closing;			/* its close box held */
static struct win *minimizing;			/* its minimize box held */
static int click_dbl;

static struct rect closebox(struct win *w)
{
	struct rect o = w_outer(w);

	return R(o.x0 + 7, o.y0 + 3, o.x0 + 7 + 13, o.y0 + 3 + 13);
}

static struct rect minbox(struct win *w)
{
	struct rect o = w_outer(w);

	return R(o.x0 + 7 + 16, o.y0 + 3, o.x0 + 7 + 16 + 13, o.y0 + 3 + 13);
}

static void invert_closebox(struct win *w)
{
	struct rect o = w_outer(w), old = clip;

	ptr_hide_r(o);
	clip = R(0, 0, SW, SH);
	fill(o.x0 + 8, o.y0 + 6, o.x0 + 8 + 9, o.y0 + 6 + 9, INVERT);
	clip = old;
}

static void invert_minbox(struct win *w)
{
	struct rect o = w_outer(w), old = clip;

	ptr_hide_r(o);
	clip = R(0, 0, SW, SH);
	fill(o.x0 + 24, o.y0 + 6, o.x0 + 24 + 9, o.y0 + 6 + 9, INVERT);
	clip = old;
}

static struct rect grow_box(struct win *w)
{
	struct rect o = w_outer(w);

	return R(o.x1 - 1 - CXGROW, o.y1 - 1 - CYGROW, o.x1 - 1, o.y1 - 1);
}

/* ---- dock input and autohide ---- */

#define DOCK_HIDE_MS	700
#define DOCK_PEEK_MS	1000
static int dock_down;			/* the button went down on the dock */

static void dock_pick_build(void)
{
	struct appent l[DOCK_PICK_MAX];
	int n = app_list(l, DOCK_PICK_MAX), i, k;

	dock_pick_n = 0;
	for (i = 0; i < n && dock_pick_n < DOCK_PICK_MAX; i++) {
		const char *name = l[i].name;
		int used = 0;

		if (!name || !*name)
			continue;
		for (k = 0; k < ndock_edit; k++)
			if (!strcasecmp(dock_edit_pins[k], name)) {
				used = 1;
				break;
			}
		for (k = 0; !used && k < dock_pick_n; k++)
			if (!strcasecmp(dock_pick[k], name))
				used = 1;
		if (!used) {
			strncpy(dock_pick[dock_pick_n], name, 23);
			dock_pick[dock_pick_n][23] = 0;
			dock_pick_n++;
		}
	}
}

static void dock_edit_refresh(struct rect old)
{
	struct rect now;

	dock_dirty = 1;
	dock_sync();
	now = dock_ui_rect();
	repaint(r_union(old, now));
	dock_prev_rect = now;
}

static void dock_edit_enter(void)
{
	int i;

	for (i = 0; i < ndock_pins && i < DOCK_MAXPINS; i++)
		strcpy(dock_edit_pins[i], dock_pins[i]);
	ndock_edit = ndock_pins;
	dock_edit = 1;
	dock_sel = -1;
	dock_add_at = -1;
	dock_pick_n = 0;
	dock_pick_top = 0;
	dock_hot = -1;
	dock_held = -1;
	dock_shown = 1;
	dock_hide_at = 0;
	dock_dirty = 1;
	dock_sync();
	dock_prev_rect = dock_ui_rect();
	repaint(R(0, 0, SW, SH));
}

static void dock_edit_exit(int save)
{
	if (save) {
		ndock_pins = ndock_edit;
		memcpy(dock_pins, dock_edit_pins, DOCK_MAXPINS * sizeof(*dock_pins));
		dock_pins_init = 1;
#ifdef FINDER
		prefs_save();
#endif
	}
	dock_edit = 0;
	dock_sel = -1;
	dock_add_at = -1;
	dock_pick_n = 0;
	dock_pick_top = 0;
	dock_hot = -1;
	dock_held = -1;
	dock_hide_at = 0;
	dock_dirty = 1;
	dock_sync();
	dock_prev_rect = dock_visible() ? dock_ui_rect() : R(0, 0, 0, 0);
	repaint(R(0, 0, SW, SH));
}

static void dock_edit_click(int x, int y)
{
	struct rect old = dock_ui_rect();
	struct rect b;
	int i;

	if (dock_add_at >= 0) {
		int rows = dock_pick_rows();

		if (!r_in(dock_add_rect(), x, y)) {
			dock_add_at = -1;
			dock_pick_n = 0;
			dock_edit_refresh(old);
			return;
		}
		if (dock_pick_n > rows) {
			if (r_in(dock_add_scroll_rect(0), x, y)) {
				if (dock_pick_top > 0)
					dock_pick_top--;
				dock_edit_refresh(old);
				return;
			}
			if (r_in(dock_add_scroll_rect(1), x, y)) {
				if (dock_pick_top < dock_pick_n - rows)
					dock_pick_top++;
				dock_edit_refresh(old);
				return;
			}
		}
		for (i = 0; i < rows; i++) {
			struct rect r = dock_add_row_rect(i);

			if (!r_in(r, x, y))
				continue;
			i += dock_pick_top;
			if (i < dock_pick_n && ndock_edit < DOCK_MAXPINS) {
				strcpy(dock_edit_pins[ndock_edit], dock_pick[i]);
				dock_sel = ndock_edit;
				ndock_edit++;
			}
			dock_add_at = -1;
			dock_pick_n = 0;
			dock_edit_refresh(old);
			return;
		}
		return;
	}
	if (r_in(dock_edit_btn_rect(), x, y)) {
		dock_edit_exit(1);
		return;
	}
	if (r_in(dock_cancel_btn_rect(), x, y)) {
		dock_edit_exit(0);
		return;
	}
	if (dock_sel >= 0) {
		for (i = 0; i < 3; i++)
			if (dock_ctrl_btn_rect(i, &b) && r_in(b, x, y))
				break;
		if (i < 3) {
			char t[24];

			if (i == 0 && dock_sel > 0) {
				strcpy(t, dock_edit_pins[dock_sel]);
				strcpy(dock_edit_pins[dock_sel], dock_edit_pins[dock_sel - 1]);
				strcpy(dock_edit_pins[dock_sel - 1], t);
				dock_sel--;
				dock_edit_refresh(old);
			} else if (i == 1 && dock_sel + 1 < ndock_edit) {
				strcpy(t, dock_edit_pins[dock_sel]);
				strcpy(dock_edit_pins[dock_sel], dock_edit_pins[dock_sel + 1]);
				strcpy(dock_edit_pins[dock_sel + 1], t);
				dock_sel++;
				dock_edit_refresh(old);
			} else if (i == 2) {
				if (dock_sel + 1 < ndock_edit)
					memmove(dock_edit_pins[dock_sel], dock_edit_pins[dock_sel + 1],
						(ndock_edit - dock_sel - 1) * sizeof(dock_edit_pins[0]));
				ndock_edit--;
				dock_sel = -1;
				dock_edit_refresh(old);
			}
			return;
		}
	}
	i = dock_slot_at(x, y);
	if (i < 0)
		return;
	if (i < ndock_edit) {
		if (dock_sel != i) {
			dock_sel = i;
			dock_edit_refresh(old);
		}
		return;
	}
	if (ndock_edit < DOCK_MAXPINS) {
		dock_pick_build();
		dock_pick_top = 0;
		dock_add_at = ndock_edit;
		dock_sel = -1;
		dock_edit_refresh(old);
	}
}

static int dock_blocked(void)
{
	int b = saver_on || full_c || cap_win || open_menu >= 0 || VOL_UP ||
		dragging || sizing || modal() != NULL;

#ifdef APPMENUS
	b = b || bar_drag;
#endif
	return b;
}

static int dock_mod_ok(void)
{
	int m;

	if (dock_modifier == DOCK_MOD_NONE)
		return 1;
	m = shift_state();
	switch (dock_modifier) {
	case DOCK_MOD_CMD: return (m & 4) != 0;
	case DOCK_MOD_OPT: return (m & 2) != 0;
	case DOCK_MOD_SHIFT: return (m & 1) != 0;
	}
	return 1;
}

static void dock_edge_push(void)
{
	if (!dock_autohide || dock_shown || dock_edit || button || dock_blocked())
		return;
	if (!dock_mod_ok())
		return;
	dock_show();
}

static void dock_show(void)
{
	if (dock_shown || dock_edit || dock_blocked())
		return;
	dock_dirty = 1;
	dock_sync();
	dock_shown = 1;
	dock_hot = -1;
	dock_hide_at = 0;
	dock_prev_rect = dock_full_rect();
	repaint(dock_prev_rect);
}

static void dock_hide(void)
{
	struct rect r;

	if (!dock_shown || !dock_autohide || dock_held >= 0 || dock_edit)
		return;
	r = dock_ui_rect();
	dock_shown = 0;
	dock_hot = -1;
	dock_hide_at = 0;
	dock_prev_rect = R(0, 0, 0, 0);
	repaint(r);
}

static void dock_peek_now(void)
{
	if (!dock_autohide || !dock_peek || dock_edit || saver_on || full_c || cap_win)
		return;
	if (!dock_shown)
		dock_show();
	if (dock_shown)
		dock_hide_at = loop_ms + DOCK_PEEK_MS;
}

static void dock_set_hot(int h)
{
	int n = dock_n < dock_fit() ? dock_n : dock_fit();
	int old = dock_hot;

	if (h < 0 || h >= n)
		h = -1;
	if (h == old)
		return;
	dock_hot = h;
	if (!dock_visible())
		return;
	if (old >= 0 && old < n)
		repaint(dock_cell(old));
	if (h >= 0)
		repaint(dock_cell(h));
	repaint(dock_label_rect());
}

static void dock_mouse_moved(void)
{
	if (dock_edit || open_menu >= 0 || VOL_UP || saver_on || full_c || cap_win)
		return;
	dock_sync();
	if (!dock_autohide) {
		dock_set_hot(dock_item_at(mx, my));
		return;
	}
	if (dock_shown) {
		if (r_in(dock_full_rect(), mx, my)) {
			dock_hide_at = 0;
			dock_set_hot(dock_item_at(mx, my));
		} else {
			dock_set_hot(-1);
			if (!dock_held && !dock_hide_at) {
				dock_hide_at = loop_ms + DOCK_HIDE_MS;
				dock_peek_at = 0;
			}
		}
	} else
		dock_set_hot(-1);
}

static int dock_mouse_down(void)
{
	int i;

	if (dock_edit) {
		dock_down = 1;
		dock_edit_click(mx, my);
		return 1;
	}
	if (modal()) {
		if (dock_visible() && r_in(dock_full_rect(), mx, my))
			return 1;
		return 0;
	}
	if (dock_visible() && r_in(dock_full_rect(), mx, my)) {
		dock_down = 1;
		if (open_menu >= 0) {
			close_menu();
			return 1;
		}
		if (r_in(dock_edit_btn_rect(), mx, my)) {
			dock_edit_enter();
			return 1;
		}
		dock_sync();
		i = dock_item_at(mx, my);
		if (i >= 0) {
			dock_held = i;
			dock_hot = i;
			dock_hide_at = 0;
			repaint(dock_cell(i));
			repaint(dock_label_rect());
		}
		return 1;
	}
	return 0;
}

static int dock_mouse_up(void)
{
	int i;

	if (dock_edit) {
		dock_down = 0;
		return 1;
	}
	if (!dock_down)
		return 0;
	dock_down = 0;
	i = dock_held;
	dock_held = -1;
	if (i >= 0 && dock_visible()) {
		repaint(dock_cell(i));
		repaint(dock_label_rect());
	}
	if (i >= 0 && dock_visible() && dock_item_at(mx, my) == i)
		dock_activate(i);
	dock_set_hot(dock_item_at(mx, my));
	return 1;
}

static void dock_tick(void)
{
	if (dock_dirty)
		dock_changed();
	if (dock_edit) {
		dock_shown = 1;
		dock_hide_at = 0;
		dock_hot = -1;
		return;
	}
	if (open_menu >= 0) {
		if (dock_shown)
			dock_hide_at = 0;
		return;
	}
	if (!dock_autohide) {
		dock_shown = 1;
		return;
	}
	if (saver_on || full_c || cap_win) {
		if (dock_shown) {
			dock_shown = 0;
			dock_hot = -1;
			dock_held = -1;
			dock_hide_at = 0;
			dock_prev_rect = R(0, 0, 0, 0);
		}
		return;
	}
	if (!dock_shown)
		return;
	if (dock_held >= 0 || r_in(dock_full_rect(), mx, my)) {
		dock_hide_at = 0;
		return;
	}
	if (!dock_hide_at)
		dock_hide_at = loop_ms + DOCK_HIDE_MS;
	else if (loop_ms >= dock_hide_at && !button)
		dock_hide();
}


/* ---- dock right-click: remove a pinned app, or pin a running one ---- */

#ifdef FINDER
static void prefs_save(void);
#endif

enum { DOCK_CTX_REMOVE = 1, DOCK_CTX_PIN };
static int dock_ctx_mode;
static char dock_ctx_name[24];

static void dock_pin_remove(const char *name)
{
	int i;

	for (i = 0; i < ndock_pins; i++)
		if (!strcasecmp(dock_pins[i], name)) {
			memmove(dock_pins[i], dock_pins[i + 1],
				(ndock_pins - i - 1) * sizeof(dock_pins[0]));
			ndock_pins--;
			dock_pins_init = 1;
			dock_dirty = 1;
			dock_changed();
#ifdef FINDER
			prefs_save();
#endif
			return;
		}
}

static void dock_pin_add(const char *name)
{
	if (ndock_pins >= DOCK_MAXPINS)
		return;
	strncpy(dock_pins[ndock_pins], name, sizeof(dock_pins[0]) - 1);
	dock_pins[ndock_pins][sizeof(dock_pins[0]) - 1] = 0;
	ndock_pins++;
	dock_pins_init = 1;
	dock_dirty = 1;
	dock_changed();
#ifdef FINDER
	prefs_save();
#endif
}

static void dock_ctx_build(void)
{
	if (dock_ctx_mode == DOCK_CTX_REMOVE)
		add_mitem("Remove App from Dock", A_NONE, DOCK_CTX_REMOVE, 1);
	else if (dock_ctx_mode == DOCK_CTX_PIN)
		add_mitem("Pin to Dock", A_NONE, DOCK_CTX_PIN, 1);
}

static void dock_ctx_choose(int item, int arg)
{
	(void)item;
	if (arg == DOCK_CTX_REMOVE)
		dock_pin_remove(dock_ctx_name);
	else if (arg == DOCK_CTX_PIN)
		dock_pin_add(dock_ctx_name);
}

static void dock_context_show(int i)
{
	dock_sync();
	if (i < 0 || i >= dock_n)
		return;
	if (dock_ents[i].pinned)
		dock_ctx_mode = DOCK_CTX_REMOVE;
	else if (dock_ents[i].running)
		dock_ctx_mode = DOCK_CTX_PIN;
	else
		return;
	strncpy(dock_ctx_name, dock_ents[i].name, sizeof(dock_ctx_name) - 1);
	dock_ctx_name[sizeof(dock_ctx_name) - 1] = 0;
	open_context(mx, my, dock_ctx_build, dock_ctx_choose);
}

#ifdef FINDER
static void ren_end(int keep);
static int ren_hit(int x, int y);
#endif

static void right_mouse_down(void)
{
	struct win *m = modal();
	int i;

	if (dock_edit)
		return;
	if (open_menu >= 0)
		close_menu();
	{
		struct win *nw = ngl_find();

		if (nw) {
			if (!r_in(w_outer(nw), mx, my))
				win_close(nw);
			return;
		}
	}
#ifdef FINDER
	ren.pend = 0;
	if (ren.on) {
		if (ren_hit(mx, my))
			return;
		ren_end(1);
	}
#endif
	if (dock_visible() && r_in(dock_full_rect(), mx, my)) {
		dock_sync();
		i = dock_item_at(mx, my);
		if (i >= 0)
			dock_context_show(i);
		return;
	}
	for (i = nwins - 1; i >= 0; i--) {
		struct win *w = wins[i];

		if (w->tile || w->shaded || !r_in(w_outer(w), mx, my))
			continue;
		if (m && w != m)
			return;
		if (!r_in(w_content(w), mx, my)) {
			win_raise(w);
			return;
		}
		win_raise(w);
#ifdef FINDER
		if (desk_focus)
			dock_dirty = 1;
		desk_focus = 0;
#endif
		if (w->ops->right)
			w->ops->right(w, mx - w->x, my - w->y);
		return;
	}
	if (m)
		return;
#ifdef FINDER
	desk_focus = 1;
	desk_focus_w = front();
	dock_dirty = 1;
#endif
}

/* a second click soon after one, at the same place, on the same thing */
static int double_click(void *on, int ms)
{
	static long long at;
	static int x, y;
	static void *in;
	long long t = now_ms();
	int dbl = t - at < ms && in == on && mx - x < 5 && x - mx < 5 && my - y < 5 && y - my < 5;

	at = dbl ? 0 : t;
	x = mx;
	y = my;
	in = on;
	return dbl;
}

#ifdef FINDER
static void ren_end(int keep);
static int ren_hit(int x, int y);
static void ren_down(int x, int y);
static void ren_moved(int x);
#endif

static void mouse_down(void)
{
	struct win *m = modal();
	int i, t;

	if (mouse_rdown) {
		right_mouse_down();
		return;
	}
	if (dock_edit) {
		dock_mouse_down();
		return;
	}
	{
		struct win *nw = ngl_find();

		if (nw) {
			if (!r_in(w_outer(nw), mx, my))
				win_close(nw);
			return;		/* (a click outside closes it, and goes no further) */
		}
	}
	if (dock_mouse_down())
		return;
#ifdef FINDER
	ren.pend = 0;
	if (ren.on) {
		if (ren_hit(mx, my)) {		/* (in its box: a selection) */
			ren_down(mx, my);
			return;
		}
		ren_end(1);			/* (elsewhere: the name taken) */
	}
#endif

#ifdef SND_PANEL
	if (vol_open) {			/* in the slider: set; elsewhere: it goes */
		if (r_in(vol_rect(), mx, my)) {
			vol_down = vol_drag = 1;
			vol_at(my);
		} else
			vol_hide();
		return;
	}
	if (!m && my < MBH && mx >= VOL_X - 3 && mx < VOL_X + 19) {
		vol_show();
		return;
	}
#endif
#ifdef EDITOR
	if (!m && my < MBH && mx >= TRAY_X - 2 && mx < TRAY_X + TRAY_W + 2) {
		if (!launch_sysapp("Network", NULL))
			network();
		return;
	}
#endif
#ifdef FINDER
	/* the clock: a double click, Settings (its date and time) */
	if (!m && my < MBH && mx >= SW - 16 - str_w(clock_text)) {
		if (double_click((void *)clock_text, DBL_MS) && has_settings())
			settings_open();
		return;
	}
#endif
	t = mtitle_at(mx, my);
	if (!m && t >= 0) {
		if (open_menu == t && menu_sticky)
			close_menu();
		else
			open_menu_n(t);
		menu_tracking = 1;
		return;
	}
	if (open_menu >= 0) {
		if (r_in(menu_rect(), mx, my) || in_sub(mx, my))
			menu_tracking = 1;
		else if (menu_owner && open_title_at(mx, my) == open_menu && menu_sticky)
			close_menu();
		else
			close_menu();		/* a click elsewhere: only that */
		return;
	}
#ifdef APPMENUS
	if (!m && over_bar()) {		/* the bar (or a frame beside it): dragged */
		bar_drag = 1;
		bar_dx = mx - bar_shown;
		bar_nx = bar_shown;
		outline(bar_nx - BAR_GAP, MBH, BAR_GAP + 1, SH - MBH);
		return;
	}
#endif
	for (i = nwins - 1; i >= 0; i--) {
		struct win *w = wins[i];
		struct rect o = w_outer(w);

		if (w->tile || !r_in(o, mx, my))
			continue;
		if (m && w != m)
			return;			/* an alert waits */
		win_raise(w);
#ifdef FINDER
		if (desk_focus)
			dock_dirty = 1;
		desk_focus = 0;
#endif
		if (w->flags & WF_PLAIN)
			return;
		if (!w_notitle(w) && !w->shaded && (w->flags & WF_OWNGROW) &&
		    r_in(R(w->x + w->w - CXGROW, w->y + w->h - CYGROW, w->x + w->w, w->y + w->h), mx, my)) {
			sizing = w;		/* (its own box: as the grow box) */
			drag_x = o.x0;
			drag_y = o.y0;
			size_w = o.x1 - o.x0;
			size_h = o.y1 - o.y0;
			drag_dx = mx;
			drag_dy = my;
			outline(drag_x, drag_y, size_w, size_h);
			return;
		}
		if (!w->shaded && r_in(w_content(w), mx, my)) {
			click_dbl = double_click(w, DBL_MS + 100);
			if (w->ops->click)
				w->ops->click(w, mx - w->x, my - w->y, click_dbl);
			return;
		}
		if (r_in(closebox(w), mx, my)) {
			closing = w;
			invert_closebox(w);
			return;
		}
		if (can_minimize(w) && r_in(minbox(w), mx, my)) {
			minimizing = w;
			invert_minbox(w);
			return;
		}
		if (!w_notitle(w) && !w->shaded && (w->flags & WF_GROW) && r_in(grow_box(w), mx, my)) {
			sizing = w;
			drag_x = o.x0;
			drag_y = o.y0;
			size_w = o.x1 - o.x0;
			size_h = o.y1 - o.y0;
			drag_dx = mx;
			drag_dy = my;
			outline(drag_x, drag_y, size_w, size_h);
			return;
		}
		if (my < w->y) {			/* the caption */
			if (double_click(&w->title, DBL_MS)) {
				if (w->shaded)
					window_shade_toggle(w);
				else if (dbl_action == DBL_SHADE)
					window_shade_toggle(w);
				else if (dbl_action == DBL_MIN)
					minimize(w);
#ifdef APPMENUS
				else if (w->flags & (WF_GROW | WF_OWNGROW))
					maximize(w);
#endif
				return;
			}
			if (w->flags & WF_NOMOVE)
				return;
			dragging = w;
			drag_dx = mx - o.x0;
			drag_dy = my - o.y0;
			drag_x = o.x0;
			drag_y = o.y0;
			drag_ow = o.x1 - o.x0;
			drag_oh = o.y1 - o.y0;
			drag_free = 0;
			drag_px = mx, drag_py = my;
			outline(drag_x, drag_y, drag_ow, drag_oh);
		}
		return;
	}
	if (m)
		return;
#ifdef FINDER
	desk_focus = 1;
	desk_focus_w = front();
	dock_dirty = 1;
#endif
	desk_click(double_click(NULL, DBL_MS + 200));
}

static void mouse_moved(void)
{
	dock_mouse_moved();
	if (dock_edit)
		return;
#ifdef FINDER
	if (ren.on && ren.drag) {
		ren_moved(mx);
		return;
	}
#endif
#ifdef SND_PANEL
	if (vol_open) {
		if (vol_down && (vol_drag || r_in(vol_rect(), mx, my))) {
			vol_drag = 1;
			vol_at(my);
		}
		return;
	}
#endif
	if (open_menu >= 0) {
		int t = open_title_at(mx, my), it;

		if (t >= 0 && t != open_menu && menu_tracking) {
			open_menu_at(menu_owner, t);
			menu_tracking = 1;
			return;
		}
		if (!menu_tracking && !menu_sticky)
			return;
#if defined(APPDISK) || defined(NO_HFS)
		if (in_sub(mx, my)) {		/* in the submenu: its item lit */
			struct rect old = clip;

			it = subitem_at(mx, my);
			if (it != sub_hot) {
				ptr_hide_r(sub_rect());
				clip = R(0, 0, SW, SH);
				if (sub_hot >= 0)
					draw_subitem(sub_hot, 0);
				sub_hot = it;
				if (it >= 0)
					draw_subitem(it, 1);
				clip = old;
			}
			return;
		}
#endif
		it = mitem_at(mx, my);
		if (it < 0 && sub_open)
			return;			/* (on the way to the submenu: it stays) */
		if (it != menu_hot) {
			struct rect old = clip;

			if (sub_open)
				close_sub();
			ptr_hide_r(menu_rect());
			clip = R(0, 0, SW, SH);
			if (menu_hot >= 0)
				draw_mitem(menu_hot, 0);
			menu_hot = it;
			if (it >= 0)
				draw_mitem(it, 1);
			clip = old;
#if defined(APPDISK) || defined(NO_HFS)
			if (it >= 0 && !menu_owner && mitems[it].action == A_SUB)
				open_sub(it);
#endif
		}
	} else if (dragging) {
		struct win *d = dragging;
		int x, y;

		if (d->side && !drag_free && (abs(mx - drag_px) > 3 || abs(my - drag_py) > 3)) {
			/* (pulled away from its side: its outline as it was
			 * before, the pointer as far across it) */
			int ow = drag_ow - d->w + d->zw, oh = drag_oh - d->h + d->zh;

			outline(drag_x, drag_y, drag_ow, drag_oh);
			drag_dx = (long)drag_dx * ow / drag_ow;
			drag_dy = min(drag_dy, oh - 1);
			drag_ow = ow, drag_oh = oh;
			drag_free = 1;
			drag_x = mx - drag_dx, drag_y = max(MBH, my - drag_dy);
			outline(drag_x, drag_y, drag_ow, drag_oh);
		}
		x = mx - drag_dx, y = max(MBH, my - drag_dy);
		if (x != drag_x || y != drag_y) {
			outline(drag_x, drag_y, drag_ow, drag_oh);
			drag_x = x;
			drag_y = y;
			outline(drag_x, drag_y, drag_ow, drag_oh);
		}
#ifdef APPMENUS
	} else if (bar_drag) {
		int x = bar_at(mx - bar_dx);

		if (x != bar_nx) {
			outline(bar_nx - BAR_GAP, MBH, BAR_GAP + 1, SH - MBH);
			bar_nx = x;
			outline(bar_nx - BAR_GAP, MBH, BAR_GAP + 1, SH - MBH);
		}
#endif
	} else if (drag.active) {
		drag_moved();
	} else if (sizing) {
		struct rect o = w_outer(sizing);
		int w = max(mx - o.x0, 1), h = max(my - o.y0, 1);

		if (w != size_w || h != size_h) {
			outline(drag_x, drag_y, size_w, size_h);
			size_w = w;
			size_h = h;
			outline(drag_x, drag_y, size_w, size_h);
		}
	}
}

static void mouse_up(void)
{
	int i;

	if (mouse_rdown)
		return;
	if (dock_mouse_up())
		return;
#ifdef FINDER
	ren.drag = 0;
#endif
#ifdef SND_PANEL
	if (vol_open) {
		vol_down = 0;
		if (vol_drag) {
			vol_drag = 0;
			vol_tick();
			prefs_save();
			if (!vol_sticky)
				vol_hide();
		} else if (!vol_sticky && my < MBH && mx >= VOL_X - 3 && mx < VOL_X + 19)
			vol_sticky = 1;		/* clicked: stays for a click */
		else if (!vol_sticky)
			vol_hide();
		return;
	}
#endif

	if (open_menu >= 0) {
		int it = mitem_at(mx, my);

		menu_tracking = 0;
#if defined(APPDISK) || defined(NO_HFS)
		if (in_sub(mx, my)) {		/* an app chosen (or not) */
			int s = subitem_at(mx, my);
			struct mitem m;

			if (s >= 0)
				m = subitems[s];
			close_menu();
			if (s >= 0)
				switch (m.action) {
				case A_APP:
					run_builtin_app(&apps[m.arg]);
					break;
				case A_SDK:
					sdk_run(m.arg);
					break;
#ifdef APPDISK
				case A_PFAPP:
					pf_app_open(pf_apps[m.arg]);
					break;
#endif
				}
			return;
		}
		if (it >= 0 && mitems[it].action == A_SUB) {
			menu_sticky = 1;	/* (let go on a submenu's item: open, for a click) */
			return;
		}
#endif
		if (it >= 0)
			do_mitem(it);
		else if ((menu_ctx || open_title_at(mx, my) == open_menu) && !menu_sticky)
			menu_sticky = 1;	/* clicked: stays open for a click */
		else
			close_menu();
#ifdef APPMENUS
	} else if (bar_drag) {
		outline(bar_nx - BAR_GAP, MBH, BAR_GAP + 1, SH - MBH);
		bar_drag = 0;
		split_to(bar_nx);
		ptr_pick();		/* (not over the bar now, maybe: the arrow) */
#endif
	} else if (dragging) {
		struct win *w = dragging;
		struct rect was = w_outer(w);

		outline(drag_x, drag_y, drag_ow, drag_oh);
		dragging = NULL;
		/* (let go at the screen's left or right edge: that half, if it
		 * can be resized) */
#ifdef APPMENUS			/* (maximizing's, the menus': not the single disk's) */
		if ((mx <= 2 || mx >= SW - 3) && !w->tile && !w->shaded &&
		    (w->flags & (WF_GROW | WF_OWNGROW))) {
			tile_half(w, mx <= 2 ? 1 : 2);
			return;
		}
#endif
		/* its content's left on a byte */
		drag_x = ((drag_x + 1 + 4) & ~7) - 1;
#ifdef APPMENUS
		if (w->side) {		/* (at a side: pulled away, as it was before
					 * it went there, where it's let go) */
			if (!drag_free)
				return;
			w->side = w->zoomed = 0;
			w->w = w->zw, w->h = w->zh;
			w->x = drag_x + 1, w->y = drag_y + TOP;
			if (w->ops->resized)
				w->ops->resized(w);
			repaint(w_outer(w));
			repaint_minus(was, w_outer(w));
			split_check();
			return;
		}
#endif
		if (drag_x != was.x0 || drag_y != was.y0)
			move_window(w, drag_x + 1, drag_y + TOP);
	} else if (sizing) {
		struct win *w = sizing;
		struct rect was = w_outer(w);
		int nw = w->w + (mx - drag_dx), nh = w->h + (my - drag_dy);

		outline(drag_x, drag_y, size_w, size_h);
		sizing = NULL;
		nw = max(nw, w->minw);
		nh = max(nh, w->minh);
		if (nw != w->w || nh != w->h) {
			w->zoomed = 0;		/* (sized by hand: not maximized now) */
			w->side = 0;
			w->w = nw;
			w->h = nh;
			if (w->ops->resized)
				w->ops->resized(w);
			/* (the window once, then only what it uncovered) */
			repaint(w_outer(w));
			repaint_minus(was, w_outer(w));
		} else
			repaint(was);
	} else if (closing) {
		struct win *w = closing;

		closing = NULL;
		invert_closebox(w);
		if (r_in(closebox(w), mx, my)) {
			if (w->ops == &alert_ops)
				alert_finish(w, ((struct alert *)w->data)->b1 ? 1 : 0);
			else
				try_close(w);
		}
	} else if (minimizing) {
		struct win *w = minimizing;

		minimizing = NULL;
		invert_minbox(w);
		if (r_in(minbox(w), mx, my))
			minimize(w);
	} else if (drag.active) {
		drag_up();
	} else if (front() && front()->ops->up && r_in(w_outer(front()), mx, my))
		front()->ops->up(front(), mx, my);
	else if (front() && front()->ops->up)
		front()->ops->up(front(), -1, -1);
}

static void right_mouse_down(void);

static void pointer_to(int x, int y, int b)
{
	if (saver_on) {
		if (now_ms() < saver_grace_until) {	/* (preview: let go first) */
			ptr_set(x, y);
			if (b != button) {
				button = b;
				if (b)
					saver_swallow = 1;
				else
					saver_swallow = 0;
			}
			return;
		}
		saver_wake();
		saver_suppress = 1;	/* (the event that woke it isn't sent on) */
		ptr_set(x, y);
		if (b)
			saver_swallow = 1;
		if (b != button)
			button = b;
		return;
	}
	saver_touch();
	if (saver_suppress || saver_swallow) {
		ptr_set(x, y);
		if (b != button) {
			button = b;
			if (b)
				saver_swallow = 1;
			else
				saver_swallow = 0;
		}
		return;
	}
	if (x != mx || y != my) {
		ptr_set(x, y);
		mouse_moved();
		ptr_pick();
	}
	if (b && !button) {
		button = b;
		/* right button, or Ctrl-click (the console's Command bit) */
		if ((b & 2) || ((b & 1) && (shift_state() & 4)))
			mouse_rdown = 1;
		mouse_down();
	} else if (!b && button) {
		button = b;
		mouse_up();
		mouse_rdown = 0;
	}
}

/* ---- the test script ---- */

#define SCRIPT_MAX	2048
static char *script_buf, *script;	/* the next line, NULL: none */
static long long script_at;	/* ms: when its next line is due */
/* "sweep X0 X1 Y MS": the pointer back and forth along Y for MS, 4 pixels
 * each 16 ms, as a mouse moved by hand (a "move" jumps: a game's sees
 * none of a real mouse's stream) */
static int sw_x0, sw_x1, sw_y, sw_x, sw_dir;
static long long sw_end;

static int num(char **p)
{
	int n = 0;

	while (**p == ' ')
		(*p)++;
	while (**p >= '0' && **p <= '9')
		n = n * 10 + *(*p)++ - '0';
	return n;
}

static void script_load(const char *file)
{
	int fd = open(file, O_RDONLY), n;

	if (fd < 0 || (!script_buf && !(script_buf = malloc(SCRIPT_MAX)))) {
		if (fd >= 0)
			close(fd);
		return;
	}
	n = read(fd, script_buf, SCRIPT_MAX - 1);
	close(fd);
	if (n > 0) {
		script_buf[n] = 0;
		script = script_buf;
		if (!strncmp(script, "cascade\n", 8)) {
			cascade_windows = 1;
			script += 8;
		}
	}
}

static void keys_to_front(const char *s, int n);
#ifdef FINDER
static void ren_keys(const char *s, int n);
static void ren_tick(void);
#endif

static void script_step(void)
{
	char out[128], *line, *p;
	int n = 0, x;

	if (sw_end) {			/* (a sweep on: its next step, when due) */
		long long t = now_ms();

		if (t < script_at)
			return;
		if (t >= sw_end) {
			sw_end = 0;
		} else {
			sw_x += 4 * sw_dir;
			if (sw_x >= sw_x1 || sw_x <= sw_x0)
				sw_dir = -sw_dir;
			pointer_to(sw_x, sw_y, button);
			script_at = t + 16;
			return;
		}
	}
	if (script && !*script)
		script = NULL;
	while (script && *script && now_ms() >= script_at) {
		line = script;
		script += strcspn(script, "\n");
		if (*script)
			*script++ = 0;
		p = line + 5;
		if (!strncmp(line, "move ", 5)) {
			int y;

			x = num(&p);
			y = num(&p);
			/* (a move past the screen's bottom: a push at its edge,
			 * for testing the dock's reveal) */
			if (y >= SH && !button)
				dock_edge_push();
			pointer_to(x, y, button);
		} else if (!strcmp(line, "down"))
			pointer_to(mx, my, 1);
		else if (!strcmp(line, "up"))
			pointer_to(mx, my, 0);
		else if (!strcmp(line, "rdown"))
			pointer_to(mx, my, 2);
		else if (!strcmp(line, "rup"))
			pointer_to(mx, my, 0);
		else if (!strcmp(line, "rclick")) {
			pointer_to(mx, my, 2);
			pointer_to(mx, my, 0);
		} else if (!strcmp(line, "dbl")) {
			pointer_to(mx, my, 1);
			pointer_to(mx, my, 0);
			pointer_to(mx, my, 1);
			pointer_to(mx, my, 0);
		} else if (!strncmp(line, "wait ", 5))
			script_at = now_ms() + num(&p);
		else if (!strncmp(line, "sweep ", 6)) {
			p = line + 6;
			sw_x0 = num(&p);
			sw_x1 = num(&p);
			sw_y = num(&p);
			sw_end = now_ms() + num(&p);
			sw_x = sw_x0;
			sw_dir = 1;
			script_at = now_ms();
			break;
		}
		else if (!strncmp(line, "key ", 4)) {
			for (p = line + 4, n = 0; *p && n < (int)sizeof(out); p++) {
				if (*p == '\\' && p[1]) {
					p++;
					if (*p == 'c' && p[1])	/* \cX: Control-X (Command-X) */
						out[n++] = *++p & 0x1f;
					else
						out[n++] = *p == 'n' ? '\n' : *p == 'r' ? '\r' : *p == 'e' ? 033 : *p;
				} else
					out[n++] = *p;
			}
			keys_to_front(out, n);
		}
	}
}

/* ---- the clock in the menu bar: 12-hour, as the Mac's ---- */

static void clock_tick(void)
{
	static long long at = -1000;
	unsigned int m, h;
	char s[12], *p;

	if (loop_ms - at < 1000 && loop_ms >= at)	/* (once a second) */
		return;
	at = loop_ms;
	m = (unsigned int)(time(NULL) % 86400) / 60, h = m / 60 % 12;

	p = put_num(s, h ? h : 12, 0);
	*p++ = ':';
	*p++ = '0' + m % 60 / 10;
	*p++ = '0' + m % 10;
	put_str(p, m / 60 < 12 ? " AM" : " PM");
	if (strcmp(s, clock_text)) {
		strcpy(clock_text, s);
		repaint(R(SW - 90, 0, SW, MBH - 1));
	}
}

/* ---- going down (init's TERM: a restart or shutdown) ---- */

static volatile sig_atomic_t going_down;

static void on_term(int sig)
{
	going_down = 1;
}

static void shutdown_notice(void)
{
	char *what = slurp("/tmp/.shutdown");

	wait_box(!strncmp(what, "reboot", 6) ? "Restarting..." :
		 !strncmp(what, "halt", 4) ? "Stopping..." : "Shutting down...");
	for (;;)
		pause();
}

static struct termios saved;
static int vt = -1;		/* the console in front (graphics mode while we run) */

static void restore(void)
{
#ifdef MACPLUS
	if (kc) {
		mpc_busy(kc);
		mpc_erase(kc);
		kc->on = 0;
	}
#endif
	ioctl(vt, KDSETMODE, KD_TEXT);
	tcsetattr(0, TCSANOW, &saved);
	write(1, "\033[H\033[J", 6);
}

#ifdef APPMENUS
static int app_key(int ch);
#endif

static void keys_to_front(const char *s, int n)
{
	struct win *f = front();

	if (dock_edit)
		return;
	if (saver_on) {
		if (now_ms() < saver_grace_until) {
			saver_suppress = 1;
			return;
		}
		saver_wake();		/* (a key wakes it, and isn't sent on) */
		saver_suppress = 1;
		return;
	}
	if (saver_suppress)
		return;
	saver_touch();
	if (ngl_hotkey(s, n)) {
		if (open_menu >= 0)
			close_menu();
		ngl_toggle();
		return;
	}
	if (open_menu >= 0)
		return;
#ifdef APPMENUS
	if (n == 1 && app_key((u8)s[0]))	/* (a Command-key of the front app's menus) */
		return;
#endif
#ifdef FINDER
	if (ren.on) {
		ren_keys(s, n);
		return;
	}
#endif
	/* Option-N, -W, -Q (the console's Escape and the key) */
	if (!modal() && n == 2 && s[0] == 033 && (s[1] == 'n' || s[1] == 'N'))
		new_terminal();
	else if (n == 2 && s[0] == 033 && (s[1] == 'w' || s[1] == 'W')) {
		if (f && !(f->flags & WF_MODAL))
			try_close(f);
	}
#ifndef NUGDESK_ONLY
	else if (!modal() && n == 2 && s[0] == 033 && (s[1] == 'q' || s[1] == 'Q'))
		quit = 1;
#endif
#ifdef MACDISK
	else if (!modal() && n == 1 && s[0] == 'E' - '@' && is_mac(dsel))	/* Command-E */
		eject(dsel);
#endif
	else if (f && f->ops->key) {
		/* a burst of keys, one at a time (an escape sequence whole), for
		 * all but the terminal and NugEdit, which take them together */
		if (f->ops == &term_ops || f->flags & WF_KEYS) {
			f->ops->key(f, s, n);
			return;
		}
		while (n > 0 && f == front()) {
			int k = 1;

			if (s[0] == 033 && n >= 3 && s[1] == '[') {
				k = 3;
				while (k < n && k < 6 && !(s[k - 1] >= '@' && s[k - 1] <= '~' && k > 2))
					k++;
			} else if (s[0] == 033 && n >= 2)
				k = 2;
			f->ops->key(f, s, k);
			s += k;
			n -= k;
		}
	}
}

/*
 * The desktop asks to stay in RAM (on): the Lisa's swap takes a process
 * with an oom_score_adj below 0 only when nothing else can go
 * (arch/m68k/68000/lisa/swap.c), and every app waits on the desktop; the
 * out-of-memory killer passes it over too.
 */
static void keep_in(int on)
{
	int fd = open("/proc/self/oom_score_adj", O_WRONLY);

	if (fd >= 0) {
		write(fd, on ? "-500\n" : "0\n", on ? 5 : 2);
		close(fd);
	}
}

/*
 * (No shorter scheduler slice for the desktop: one of 30 ms, under the 40
 * ms tick, froze the real Lisa with Bubbles in play -- the livelock the
 * kernel's 100 ms base slice is there to prevent; see lisa/NOTES.md.)
 */

static void dock_seed_defaults(void)
{
	int i;

	if (dock_pins_init)
		return;
	for (i = 0; i < NDOCK_DEFAULT && ndock_pins < DOCK_MAXPINS; i++)
		strcpy(dock_pins[ndock_pins++], dock_default_pins[i]);
	dock_pins_init = 1;
}

int main(int argc, char **argv)
{
	struct fb_fix_screeninfo fix;
	struct termios raw;
	int fbfd, mice, i, keys = 1;
	u8 mbuf[3];
	int mn = 0;
	char *sc = getenv("NUGDESK_SCRIPT");

	(void)argc;
	(void)argv;
#ifdef FINDER
	for (i = 0; i < SHORT0; i++) {	/* the disks and the Trash (dicons: not data) */
		strcpy(dicons[i].name, dicon0[i].name);
		dicons[i].path = dicon0[i].path;
		dicons[i].icon = dicon0[i].icon;
		dicons[i].state = dicon0[i].state;
	}
#endif
	if (home_mounted())
		dicons[HOME_VOL].state = VS_UNIX;
#ifdef NO_HFS
	if (apps_mounted())
		dicons[APPS_VOL].state = VS_UNIX;
	sdk_scan();
#endif
	saver_defaults();
	keep_in(1);
	tl("start", 0);
	/* one desktop at a time (a second would draw over the first, its
	 * own pointer too) */
	{
		char *p = slurp("/tmp/.nugdesk"), b[16];
		int fd;

		if (*p && kill((pid_t)pnum(&p), 0) == 0) {
			say("nugdesk: the desktop is running already\n");
			return 1;
		}
		p = put_num(b, getpid(), 0);
		*p++ = '\n';
		fd = open("/tmp/.nugdesk", O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			write(fd, b, p - b);
			close(fd);
		}
	}
	fb_fd = fbfd = open("/dev/fb0", O_RDWR);
	{
		unsigned long va = 0;

		if (fbfd >= 0 && ioctl(fbfd, MACPLUSFB_VBLADDR, &va) == 0 && va)
			vbl_cnt = (volatile unsigned long *)va;
	}
	if (fbfd < 0 || ioctl(fbfd, FBIOGET_FSCREENINFO, &fix)) {
		say("nugdesk: no screen (/dev/fb0)\n");
		return 1;
	}
	fb = mmap(0, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
	scr_fb = fb;
	if (fb == MAP_FAILED) {
		say("nugdesk: can't map the screen\n");
		return 1;
	}
	icons = calloc(I_COUNT, sizeof(*icons));
	dock_pins = calloc(DOCK_MAXPINS, sizeof(*dock_pins));
	dock_edit_pins = calloc(DOCK_MAXPINS, sizeof(*dock_edit_pins));
	dock_pick = calloc(DOCK_PICK_MAX, sizeof(*dock_pick));
	dock_ents = calloc(DOCK_MAXENT, sizeof(*dock_ents));
#ifdef APPDISK
	pf_apps = calloc(NPF, sizeof(*pf_apps));
#endif
	if (!icons || !dock_pins || !dock_edit_pins || !dock_pick || !dock_ents
#ifdef APPDISK
	    || !pf_apps
#endif
	    ) {
		say("nugdesk: no memory\n");
		return 1;
	}
	make_icons();
#ifdef MACPLUS
	if (!sysfont_chicago())
#endif
		sysfont_6x11();
#ifdef MACPLUS
	rom_watch_load();
#endif
	layout_bar();
	mice = open("/dev/input/mice", O_RDONLY | O_NONBLOCK);
	if (sc)
		script_load(sc);
	tcgetattr(0, &saved);
	raw = saved;
	cfmakeraw(&raw);
	tcsetattr(0, TCSANOW, &raw);
	vt = open("/dev/tty0", O_RDWR);
	ioctl(vt, KDSETMODE, KD_GRAPHICS);
	signal(SIGPIPE, SIG_IGN);
	{
		struct sigaction sa;

		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = on_term;	/* (no SA_RESTART: select returns) */
		sigaction(SIGTERM, &sa, NULL);
	}
#ifdef MACPLUS
	kc_open();
#endif
#ifdef MACDISK
	hfsd_start();
#endif
#ifdef ROOMCHECK
	again_load();
#endif
#ifdef FINDER
	for (i = 0; i < SHORT0; i++) {	/* (the icons' places, till the ProFile says) */
		dicons[i].x = DIX;
		dicons[i].y = desk_y(i);
	}
#endif
#ifdef MACDISK
	prefs_load_home(-1);
#elif defined(NO_HFS)
	if (!prefs_load_home(0)) {
#ifdef WALLPICS
		desk_pic_load(wpt(T_DEFAULT), 0);
#endif
	}
#endif
	dock_seed_defaults();
	dock_dirty = 1;
	dock_sync();
	if (!dock_autohide) {
		dock_shown = 1;
		dock_prev_rect = dock_full_rect();
	}
	clock_tick();
	repaint(R(0, 0, SW, SH));
	ptr_show();
	tl("painted", 0);
	script_at = now_ms();
	saver_last = now_ms();

	while (!quit) {
		fd_set rd;
		struct timeval tv = { 1, 0 };
		int maxfd = 0, n;
		char buf[256];

		capture_check();
#ifdef APPMENUS
		split_check();		/* (a window at each side, or not now: the bar) */
#endif
		if (cap_drain && !cap_win && mice >= 0) {	/* (a game's had it) */
			u8 junk[48];

			while (read(mice, junk, sizeof(junk)) > 0)
				;
			mn = 0;
			cap_drain = 0;
		}
		FD_ZERO(&rd);
		if (keys)
			FD_SET(0, &rd);
		if (mice >= 0 && !cap_win && !full_c) {	/* (not while a game reads it, or has the screen) */
			FD_SET(mice, &rd);
			maxfd = mice;
		}
		for (i = 0; i < nwins; i++)
			if (wins[i]->ops == &term_ops) {
				struct term *t = wins[i]->data;
				struct tgroup *g = t->grp;
				int ti;

				if (g) {
					for (ti = 0; ti < g->ntabs; ti++) {
						FD_SET(g->tabs[ti]->fd, &rd);
						maxfd = max(maxfd, g->tabs[ti]->fd);
					}
				} else {
					FD_SET(t->fd, &rd);
					maxfd = max(maxfd, t->fd);
				}
			}
		for (i = 0; i < NWATCH; i++)
			if (watch[i].read) {
				FD_SET(watch[i].fd, &rd);
				maxfd = max(maxfd, watch[i].fd);
			}
		for (i = 0; i < nwins; i++)
			if (wins[i]->ops->tick && (wins[i]->ops != &aw_ops || aw_due(wins[i])) &&
			    (wins[i]->ops != &term_ops || term_due(wins[i]))) {
				tv.tv_sec = 0;
				tv.tv_usec = TICK_MS * 1000;
			}
		if (sw_end) {			/* (a test script's sweep: its steps) */
			tv.tv_sec = 0;
			tv.tv_usec = 16000;
		}
#ifdef FINDER
		if (ren.pend) {			/* (a rename to start soon) */
			tv.tv_sec = 0;
			tv.tv_usec = 100000;
		}
#endif
		if (menu_pre_pending() && (tv.tv_sec || tv.tv_usec > 500000)) {
			tv.tv_sec = 0;		/* (menus still to draw ahead) */
			tv.tv_usec = 500000;
		}
		if (move_held) {		/* (a move held back: sent soon) */
			move_held = 0;
			if (tv.tv_sec || tv.tv_usec > 30000) {
				tv.tv_sec = 0;
				tv.tv_usec = 30000;
			}
		}
#ifdef KEYLOG
		/* (NUGDESK_TESTKEYS="AT EVERY TEXT": typed here, from second AT
		 * on, a key every EVERY ms) */
		{
			static const char *tk;
			static long long tk_at, tk_every;

			if (!tk && getenv("NUGDESK_TESTKEYS")) {
				char *e;

				tk_at = strtol(getenv("NUGDESK_TESTKEYS"), &e, 10) * 1000;
				tk_every = strtol(e, &e, 10);
				tk = e + 1;
			}
			if (tk && *tk) {
				long long d = tk_at - now_ms();

				if (d <= 0) {
					int k = *tk == 033 && tk[1] && tk[2] ? 3 : 1;	/* (an arrow whole) */

					kl_t0 = kl_now();
					scr_fb[63] ^= 0xff;
					keys_to_front(tk, k);
					tk += k;
					kl_app = nwins && wins[nwins - 1]->ops == &aw_ops;
					if (!kl_app)
						kl_done("desk");
					tk_at += tk_every;
					d = tk_every;
				}
				if (d < 1000 && (tv.tv_sec || tv.tv_usec > d * 1000)) {
					tv.tv_sec = 0;
					tv.tv_usec = d * 1000;
				}
			}
		}
#endif
		if (script) {
			long long d = script_at - now_ms();

			if (d < 0)
				d = 0;
			if (d < 1000) {
				tv.tv_sec = 0;
				tv.tv_usec = d * 1000;
			}
		}
		if (glass_due) {	/* (a terminal seen through waits to be drawn: soon) */
			glass_due = 0;
			tv.tv_sec = 0;
			tv.tv_usec = 100000;
		}
		if (saver_on) {		/* (the next frame: soon) */
			long long d = saver_next - now_ms();

			if (d < 1)
				d = 1;
			if (d < 1000 && (tv.tv_sec || tv.tv_usec > (int)(d * 1000))) {
				tv.tv_sec = 0;
				tv.tv_usec = (int)(d * 1000);
			}
		} else if (saver_secs > 0) {	/* (when it's due to start) */
			long long d = (long long)saver_secs * 1000 - (now_ms() - saver_last);

			if (d < 1)
				d = 1;
			if (d < 1000 && (tv.tv_sec || tv.tv_usec > (int)(d * 1000))) {
				tv.tv_sec = 0;
				tv.tv_usec = (int)(d * 1000);
			}
		}
		if (dock_autohide && dock_shown && dock_hide_at) {
			long long d = dock_hide_at - now_ms();

			if (d < 1)
				d = 1;
			if (d < 1000 && (tv.tv_sec || tv.tv_usec > (int)(d * 1000))) {
				tv.tv_sec = 0;
				tv.tv_usec = (int)(d * 1000);
			}
		}
		n = poll_set(maxfd, &rd, &tv);
		loop_ms = now_ms();
		{	/* (a second of nothing: a menu drawn ahead) */
			static long long busy_at;

			if (n != 0)
				busy_at = loop_ms;
			else if (loop_ms - busy_at >= 1000 && menu_pre_pending())
				menu_prerender();
		}
		if (going_down)
			shutdown_notice();
		if (n < 0 && errno != EINTR) {
			char e[32];

			put_num(put_str(e, "nugdesk: select failed, errno "), errno, 0);
			say(e);
			say("\n");
			break;
		}
		if (n > 0 && mice >= 0 && FD_ISSET(mice, &rd)) {
			u8 mb[48];
			int k, j, x = mx, y = my, b = button, moved = 0;

			/* PS/2 packets: buttons, dx, dy (up) -- all that's waiting
			 * in one read (a byte a read was four system calls a
			 * packet, ~6 ms on the Lisa), the pointer moved once to
			 * where they end (but where the button changes: there) */
			while ((k = read(mice, mb, sizeof(mb))) > 0) {
				for (j = 0; j < k; j++) {
					u8 c = mb[j];

					if (mn == 0 && !(c & 8))
						continue;
					mbuf[mn++] = c;
					if (mn < 3)
						continue;
					mn = 0;
					/* (mousedev starts a packet as the button changes,
					 * and adds the moves after it to that packet: the
					 * change first, where the pointer was, then the
					 * moves -- else a click on a menu's title, the mouse
					 * moved on while it drew, let go over an item) */
					if ((mbuf[0] & 3) != b) {
						if (moved)
							pointer_to(x, y, b);
						b = mbuf[0] & 3;
						pointer_to(mx, my, b);
						x = mx, y = my;
						moved = 0;
					}
					{
						int dx = mouse_step((signed char)mbuf[1], &mouse_remx);
						int dy = -mouse_step((signed char)mbuf[2], &mouse_remy);

						/* (at the bottom edge already: moving further
						 * down is a push past it, for the dock) */
						if (!b && my >= SH - 1 && dy > 0)
							dock_edge_push();
						x += dx;
						y += dy;
					}
#ifdef MACPLUS
					if (kc)		/* (the kernel's moved it already) */
						x = kc->x, y = kc->y;
#endif
					moved = 1;
				}
				if (k < (int)sizeof(mb))
					break;		/* (all of it: no read to find out) */
			}
			if (moved)
				pointer_to(x, y, b);
			ptr_show();	/* (at once: not after the rest of the loop) */
		}
		for (i = 0; n > 0 && i < NWATCH; i++)
			if (watch[i].read && FD_ISSET(watch[i].fd, &rd))
				watch[i].read();
		if (n > 0 && keys && FD_ISSET(0, &rd)) {
			int k = read(0, buf, sizeof(buf));

			if (k == 0)
				keys = 0;	/* (no keyboard: /dev/null, a test) */
			else if (k > 0) {
#ifdef KEYLOG
				kl_t0 = kl_now();
				scr_fb[63] ^= 0xff;	/* (a mark: MAME's frames) */
#endif
				keys_to_front(buf, k);
#ifdef KEYLOG
				kl_app = nwins && wins[nwins - 1]->ops == &aw_ops;
				if (!kl_app)
					kl_done("desk");
#endif
			}
		}
		for (i = 0; n > 0 && i < nwins; i++) {
			struct win *w = wins[i];
			struct term *active;
			struct tgroup *g;
			int ti, ntabs_w;

			if (w->ops != &term_ops)
				continue;
			active = w->data;
			g = active->grp;
			ntabs_w = g ? g->ntabs : 1;
			for (ti = 0; ti < ntabs_w; ti++) {
				struct term *t = g ? g->tabs[ti] : active;
				int k, j, budget = 4096, gone = 0;

				if (!FD_ISSET(t->fd, &rd))
					continue;
				w->data = t;
				while (budget > 0) {
					k = read(t->fd, buf, sizeof(buf));
					if (k > 0) {
						for (j = 0; j < k; j++)
							term_put(w, buf[j]);
						budget -= k;
					} else {
						if (k == 0 || errno != EAGAIN)
							gone = 1;
						break;
					}
				}
				w->data = active;
				if (gone) {
					t->pid = 0;
					if (g && g->ntabs > 1) {
						term_close_tab(w, ti);
						active = w->data;
						ntabs_w = g->ntabs;
						ti--;
					} else {
						win_close(w);
						i = nwins;
						break;
					}
				}
			}
		}
		for (i = 0; i < nwins; i++)
			if (wins[i]->ops == &term_ops)
				term_flush(wins[i]);
		if (unlink("/tmp/.nugterm_cfg_reload") == 0) {
			nt_settings_load();
			for (i = 0; i < nwins; i++)
				if (wins[i]->ops == &term_ops) {
					((struct term *)wins[i]->data)->drawn_ok = 0;
					win_redraw(wins[i]);
				}
		}
		{
			static long long house_ms;
			if (loop_ms - house_ms >= 100 || n == 0) {
				pid_t p;
				int st;

				house_ms = loop_ms;
				while ((p = waitpid(-1, &st, WNOHANG)) > 0) {
					job_reaped(p, st);
					app_reaped(p, st);
				}
				clock_tick();
#ifdef EDITOR
				tray_check();
#endif
			}
		}
		saver_tick();
		dock_tick();
		if (launch_busy_until && now_ms() >= launch_busy_until) {
			launch_busy_until = 0;
			ptr_pick();
		}
		for (i = 0; i < nwins; i++)
			if (wins[i]->ops->tick)
				wins[i]->ops->tick(wins[i]);
		script_step();
		saver_suppress = 0;
#ifdef FINDER
		ren_tick();
#endif
#ifdef MACDISK
		floppy_tick();
#endif
		leases_check();
#ifdef FINDER
		grp_step();		/* (several dropped: the next) */
		fmq_step();		/* (the file manager's copy/cut/paste/delete) */
#endif
#ifdef APPMENUS
		bar_check();
#ifdef APPDISK
		if (launch_wait && now_ms() - launch_t > 40000)
			launch_wait_done();	/* (no window yet: not kept waiting) */
#endif
#endif
		ptr_show();
	}
#ifdef ROOMCHECK
	/*
	 * Free Memory: the desktop started again, the screen left as it is
	 * (no windows closed one by one, no console between: the new one
	 * draws over it) -- its apps and terminals ended, the kept copies
	 * deleted, every file closed.
	 */
	if (again) {
		apps_stop();
		hfsd_stop();
		pfc_room();
		tcsetattr(0, TCSANOW, &saved);
		unlink("/tmp/.nugdesk");
		for (i = 3; i < 64; i++)
			close(i);
		unsetenv("NUGDESK_SCRIPT");
		execl("/bin/nugdesk", "nugdesk", (char *)0);
		restore();	/* (not there: as Quit) */
		return 1;
	}
#endif
	if (saver_on)
		saver_stop();
	while (nwins)
		win_close(wins[nwins - 1]);
	apps_stop();
#ifdef MACDISK
	hfsd_stop();		/* (the floppies' changes out) */
#endif
	restore();
	unlink("/tmp/.nugdesk");
#ifdef MACPLUS
#if defined(MACPLUS) && !defined(NO_FLOPPIES)
	if (after_quit)		/* (Close Desktop, in NuggetInstall) */
		execl("/bin/sh", "sh", "-c", after_quit, (char *)0);
#endif
#endif
	return 0;
}
