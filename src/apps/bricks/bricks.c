/*
 * Bricks: a ball, a paddle and a wall of bricks, for the desktop
 * (nugapp.h): an app of its own, which on the Lisa lives in the ProFile's
 * Games folder.
 *
 * Knock out the bricks with the ball, and keep it from going past the
 * paddle: the paddle follows the mouse (no button needed; no pointer over
 * the field while it's drawn on the screen itself), or the arrow keys, or
 * Z and / held (left, right: the keyboard's own events, /dev/input/event0
 * -- the Plus's two Shifts, its two Options, are one key each, the same
 * to the Mac whichever's pressed); a click or Space sends the ball
 * off. Where it hits the paddle sets its angle. Higher rows are worth
 * more. A cleared wall comes back, the ball a little faster. Three balls;
 * P (or Escape) pauses, N starts again, F shows the frames a second, A has
 * it play itself (again: you play), Command-Q and -W close.
 *
 * Drawn as it changes: each frame, only the ball, the paddle and a brick
 * that's hit (a frame is a few fills). In front, with nothing over it, it
 * draws on the screen itself (NUG_DIRECT: the desktop leases it the
 * window), a frame each of the screen's blanks (the Plus; the Lisa, as
 * fast as it goes); else through the desktop, the next frame
 * only once it has drawn the last (nug_sync): frames sent faster than
 * they're drawn queue up, and the screen -- and the keys and the mouse,
 * which the desktop brings -- fall seconds behind. The game moves by the clock, not by
 * frames, so it plays at the same speed however fast the drawing is.
 */
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <sched.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include "nugapp.h"
#include "romfont.h"	/* (the desktop's font, for the status line drawn here) */

#define COLS	10
#define FRAME	40			/* ms a frame (the Lisa's tick) */
#define ROWS	6

static int win, fh, tall;
/* the field and what's in it, in pixels (set for the screen in main) */
static int fw = 404, fhh, fx = 8, fy, bw, bh, gapb = 2, wall_y, pw = 56, ph, py, ballw = 6, ballh;
static int ww, wh;

static unsigned char brick[ROWS][COLS];
static int left_n;
static long score, best;
static int lives, level, running, paused, over;

/* the ball and paddle: positions in 1/256 pixel */
static long bx, by, vx, vy;		/* (v: 1/256 pixel a millisecond) */
static long padx;			/* the paddle's left edge */
static int drawn_bx = -1, drawn_by, drawn_px = -1;
static int key_dir;			/* (an arrow held: the next frames move) */
static int show_fps, fps, frames;	/* (F: frames a second, shown) */
static int demo;			/* (A: it plays itself) */
static int in_flight;			/* (a frame sent, not yet on the screen) */
static long flight_t;			/* (when) */
static long fps_t;
static long key_until;
static int kfd = -1;			/* the keyboard's events (Z and / held) */
static int z_held, slash_held;

/* the keyboard's events since last time: Z and / down or up */
static void held_keys(void)
{
	struct input_event ev[8];
	int n, i;

	while (kfd >= 0 && (n = read(kfd, ev, sizeof(ev))) > 0)
		for (i = 0; i < n / (int)sizeof(ev[0]); i++)
			if (ev[i].type == EV_KEY && ev[i].code == KEY_Z)
				z_held = ev[i].value != 0;
			else if (ev[i].type == EV_KEY && ev[i].code == KEY_SLASH)
				slash_held = ev[i].value != 0;
}
/* the mouse in play: the paddle glides to where it points (the moves come
 * ~30 ms apart, each a jump of pixels; drawn each turn, a glide over the
 * time between two of them looks like the hand's own motion) */
static long glide_to = -1, glide_v;	/* (1/256 px; 1/256 px a ms) */
static long glide_t;			/* (the last move's time) */

/*
 * The time. On the Plus, from the screen's blanks (macplusfb's count, read
 * where the kernel keeps it: 16.6 ms each): the system's clock moves only
 * a tick at a time, 40 ms -- turns between ticks saw no time pass, the
 * ball not moved, then 40 ms at once: it went in jumps, 25 a second,
 * however many turns were drawn. Elsewhere (the Lisa), the clock.
 */
#define MACPLUSFB_VBLADDR	_IOR('F', 0x95, unsigned long)
static volatile unsigned long *vblp;
static unsigned long vbl0;

static void clock_open(void)
{
	unsigned long a = 0;
	int fd = open("/dev/fb0", O_RDWR);

	if (fd >= 0 && ioctl(fd, MACPLUSFB_VBLADDR, &a) == 0 && a) {
		vblp = (volatile unsigned long *)a;
		vbl0 = *vblp & 0x7fffffff;
	}
	if (fd >= 0)
		close(fd);
}

static long now_ms(void)
{
	struct timespec t;

	if (vblp)
		return (long)((*vblp & 0x7fffffff) - vbl0) * 133 >> 3;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

/* ---- drawing ---- */

static void text(int x, int y, const char *s, int color)
{
	nug_text(win, x, y, NUG_SYSTEM, color, s, strlen(s));
}

/* each row its own pattern: black at the top (the most points) */
static const unsigned char pats[ROWS][8] = {
	{ 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
	{ 0xee, 0xbb, 0xee, 0xbb, 0xee, 0xbb, 0xee, 0xbb },
	{ 0xaa, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa, 0x55 },
	{ 0xcc, 0xcc, 0x33, 0x33, 0xcc, 0xcc, 0x33, 0x33 },
	{ 0x88, 0x22, 0x88, 0x22, 0x88, 0x22, 0x88, 0x22 },
	{ 0xff, 0x80, 0x80, 0x80, 0xff, 0x08, 0x08, 0x08 },
};

static void brick_box(int r, int c, int *x0, int *y0)
{
	*x0 = fx + gapb + c * (bw + gapb);
	*y0 = wall_y + r * (bh + gapb);
}

static void draw_brick(int r, int c)
{
	int x0, y0;

	brick_box(r, c, &x0, &y0);
	if (!brick[r][c]) {
		nug_fill(win, x0, y0, x0 + bw, y0 + bh, NUG_WHITE);
		return;
	}
	nug_fill_pat(win, x0, y0, x0 + bw, y0 + bh, pats[r]);
	nug_frame(win, x0, y0, x0 + bw, y0 + bh);
}

static char *num(char *s, long v)
{
	char t[12];
	int k = 0;

	if (!v)
		t[k++] = '0';
	for (; v; v /= 10)
		t[k++] = '0' + v % 10;
	while (k)
		*s++ = t[--k];
	*s = 0;
	return s;
}

static char shown_l[80], shown_r[48];	/* (what the status line shows now) */

static void draw_status(void)
{
	char s[80], r[48], *p;
	int y = (fy - fh) / 2;

	p = num(strcpy(s, "Score ") + 6, score);
	p = num(strcpy(p, "  Balls ") + 8, lives);
	p = num(strcpy(p, "  Wall ") + 7, level);
	num(strcpy(p, "  Best ") + 7, best);
	if (over)
		strcpy(r, "Game over: N to play again");
	else if (paused)
		strcpy(r, "Paused: P goes on");
	else if (!running && !demo)
		strcpy(r, "Click or Space: go");
	else if (show_fps)
		strcpy(num(r, fps), " frames a second");
	else
		r[0] = 0;
	/*
	 * (drawn here, in the desktop's own font, into a picture of the line,
	 * and put there in one go -- through the desktop, the old text put
	 * out in white and the new in black, the line flashed as the game
	 * drew straight on the screen, and what was left of the old showed
	 * under the new)
	 */
	if (!strcmp(s, shown_l) && !strcmp(r, shown_r))
		return;
	{
		int words = (ww + 15) / 16, h = fy - 1;
		unsigned short *bm = calloc(words * h, 2);

		if (!bm)
			return;
		y = (h - rf_h) / 2;
		rf_draw(bm, words, h, fx, y, s);
		if (r[0])
			rf_draw(bm, words, h, ww - fx - rf_width(r), y, r);
		nug_bits_stride(win, 0, 0, ww & ~7, h, bm, words, NUG_COPY);
		free(bm);
	}
	strcpy(shown_l, s);
	strcpy(shown_r, r);
}

/*
 * Moved: drawn where it is now first, then what's left of where it was
 * taken off (the strips the new one doesn't cover) -- taken off first, it
 * was gone from the screen a moment each step, and at ~90 steps a second
 * the ball flickered.
 */
static void move_rect(int ox, int oy, int nx, int ny, int w, int h)
{
	int y0 = oy > ny ? oy : ny, y1 = oy + h < ny + h ? oy + h : ny + h;

	nug_fill(win, nx, ny, nx + w, ny + h, NUG_BLACK);
	if (ox < 0)
		return;
	if (oy < ny)			/* (above it) */
		nug_fill(win, ox, oy, ox + w, oy + h < ny ? oy + h : ny, NUG_WHITE);
	if (oy + h > ny + h)		/* (below it) */
		nug_fill(win, ox, oy > ny + h ? oy : ny + h, ox + w, oy + h, NUG_WHITE);
	if (y0 < y1) {			/* (beside it, in the rows they share) */
		if (ox < nx)
			nug_fill(win, ox, y0, ox + w < nx ? ox + w : nx, y1, NUG_WHITE);
		if (ox + w > nx + w)
			nug_fill(win, ox > nx + w ? ox : nx + w, y0, ox + w, y1, NUG_WHITE);
	}
}

static void draw_paddle(void)
{
	int x = padx >> 8;

	if (drawn_px == x)
		return;
	move_rect(drawn_px, py, x, py, pw, ph);
	drawn_px = x;
}

static void draw_ball(void)
{
	int x = bx >> 8, y = by >> 8;

	if (drawn_bx == x && drawn_by == y)
		return;
	move_rect(drawn_bx, drawn_by, x, y, ballw, ballh);
	drawn_bx = x, drawn_by = y;
}

static void draw_all(void)
{
	int r, c;

	nug_fill(win, 0, 0, ww, wh, NUG_WHITE);
	nug_frame(win, fx - 1, fy - 1, fx + fw + 1, fy + fhh + 1);
	shown_l[0] = shown_r[0] = 1;	/* (both halves drawn again) */
	draw_status();
	for (r = 0; r < ROWS; r++)
		for (c = 0; c < COLS; c++)
			draw_brick(r, c);
	drawn_px = drawn_bx = -1;
	draw_paddle();
	draw_ball();
}

/* ---- the game ---- */

static void new_wall(void)
{
	memset(brick, 1, sizeof(brick));
	left_n = ROWS * COLS;
}

/* the ball on the paddle, waiting to go */
static void serve(void)
{
	running = 0;
	bx = padx + ((long)(pw - ballw) << 7);
	by = (long)(py - ballh) << 8;		/* (on it, touching) */
}

static long speed(void)			/* 1/256 pixel a ms, across */
{
	return 40 + level * 5;		/* (~0.16 px/ms: 160 px/s, then faster) */
}

static void launch(void)
{
	if (running || over || paused)
		return;
	running = 1;
	vx = (rand() & 1) ? speed() / 2 : -speed() / 2;
	vy = -(speed() * (tall ? 2 : 3)) / 3;	/* (the Lisa's tall pixels: fewer) */
}

/* ---- sound ---- */

/* (an event's blip wanted this frame: the most important one played, once
 * the frame's steps are done -- several bricks or bounces a frame: one) */
static int snd_hz, snd_ms, snd_vol, snd_pri;
static long snd_t;

static void sfx(int pri, int hz, int ms, int vol)
{
	if (pri > snd_pri)
		snd_hz = hz, snd_ms = ms, snd_vol = vol, snd_pri = pri;
}

static void sfx_flush(long t)
{
	struct nug_note n;

	if (!snd_pri)
		return;
	if (t - snd_t >= 30 || t < snd_t) {	/* (at most one each 30 ms: none queue up) */
		n.hz = snd_hz, n.hz2 = 0, n.ms = snd_ms;
		n.vol = snd_vol, n.flags = NUG_FADE;
		nug_notes(&n, 1);
		snd_t = t;
	}
	snd_pri = 0;
}

static void jingle(const char *tune)	/* (whatever's playing cut off) */
{
	snd_pri = 0;
	nug_sound_stop();
	nug_play(tune);
}

static void new_game(void)
{
	score = 0;
	lives = 3;
	level = 1;
	over = paused = 0;
	new_wall();
	padx = (long)(fx + (fw - pw) / 2) << 8;
	serve();
}

static void lose_ball(void)
{
	/* (a ball gone: a soft fall, not a buzz) */
	static const struct nug_note gone = { 620, 310, 280, 140, NUG_FADE };

	lives--;
	if (lives <= 0) {
		over = 1;
		if (score > best)
			best = score;
		jingle("T150 V5 G5/8 E5/8 C5/8 G4/4");
	} else {
		snd_pri = 0;
		nug_sound_stop();
		nug_notes(&gone, 1);
	}
	serve();
	draw_status();
}

/* which row and column each pixel of the wall is in (-1: a gap), made
 * once: a 68000's 32-bit divide is a library call, ~300 cycles, and this
 * is asked four times a pixel the ball moves near the wall */
#define MAXFW	512
#define MAXWH	(ROWS * 16)
static signed char row_of[MAXWH], col_of[MAXFW];

static void make_tables(void)
{
	int i;

	for (i = 0; i < MAXWH; i++)
		row_of[i] = i < ROWS * (bh + gapb) && i % (bh + gapb) < bh ? i / (bh + gapb) : -1;
	for (i = 0; i < MAXFW; i++) {
		int k = i - gapb;

		col_of[i] = k >= 0 && k < COLS * (bw + gapb) && k % (bw + gapb) < bw ? k / (bw + gapb) : -1;
	}
}

/* the brick the point (x, y) is in, if any */
static int brick_at(int x, int y, int *r, int *c)
{
	int cy = y - wall_y, cx = x - fx;

	if (cy < 0 || cy >= MAXWH || cx < 0 || cx >= MAXFW)
		return 0;
	cy = row_of[cy];
	cx = col_of[cx];
	if (cy < 0 || cx < 0)
		return 0;
	*r = cy, *c = cx;
	return brick[cy][cx];
}

static int status_due;			/* (a hit: the score drawn soon, not each time) */

static void hit_brick(int r, int c)
{
	brick[r][c] = 0;
	left_n--;
	score += (ROWS - r) * 10;
	draw_brick(r, c);
	status_due = 1;
	sfx(3, 660 + (ROWS - 1 - r) * 130, 40, 140);	/* (higher rows higher) */
	if (!left_n) {			/* a new wall, a faster ball */
		level++;
		jingle("T180 V6 C5/16 E5/16 G5/16 C6/8");
		new_wall();
		/* (the ball off first: its erasing, after, would leave a hole
		 * in the new wall) */
		if (drawn_bx >= 0)
			nug_fill(win, drawn_bx, drawn_by, drawn_bx + ballw, drawn_by + ballh,
				 NUG_WHITE);
		drawn_bx = -1;
		for (r = 0; r < ROWS; r++)
			for (c = 0; c < COLS; c++)
				draw_brick(r, c);
		serve();
		draw_status();
	}
}

/* STEP ms of the ball (the tests only when it's reached a new pixel: a
 * 68000's divides are slow, and it's a new pixel ~1 step in 3) */
#define STEP	2
static int step(void)			/* 1: off the paddle (the frame ends there) */
{
	long nx = bx + vx * STEP, ny = by + vy * STEP;
	int x = nx >> 8, y = ny >> 8, r, c;

	if (x == (bx >> 8) && y == (by >> 8)) {
		bx = nx, by = ny;
		return 0;
	}

	if (x < fx) {
		nx = (long)fx << 8;
		vx = -vx;
		sfx(1, 1200, 15, 70);	/* (a wall: a quiet tick) */
	} else if (x + ballw > fx + fw) {
		nx = (long)(fx + fw - ballw) << 8;
		vx = -vx;
		sfx(1, 1200, 15, 70);
	}
	if (y < fy) {
		ny = (long)fy << 8;
		vy = -vy;
		sfx(1, 1200, 15, 70);
	}
	/* the paddle: bounced up, the angle from where it hit */
	if (vy > 0 && y + ballh >= py && y + ballh <= py + ph + 2 &&
	    x + ballw > (padx >> 8) && x < (padx >> 8) + pw) {
		long off = (long)(x + ballw / 2 - (padx >> 8)) * 2000 / pw - 1000;	/* -1000..1000 */
		long s = speed();

		vx = s * off / 1000;
		if (vx > -s / 4 && vx < s / 4)
			vx = vx < 0 ? -s / 4 : s / 4;
		vy = -(s * (tall ? 2 : 3)) / 3;
		ny = (long)(py - ballh) << 8;	/* (touching it) */
		bx = nx, by = ny;
		sfx(2, 560 + (off < 0 ? -off : off) / 8, 45, 160);	/* (the edges a little higher) */
		return 1;
	}
	/* the bricks: the corners of the ball where it's going (only near
	 * the wall) */
	if (y < wall_y + ROWS * (bh + gapb) && y + ballh > wall_y) {
		if (brick_at(x, y, &r, &c) || brick_at(x + ballw - 1, y, &r, &c) ||
		    brick_at(x, y + ballh - 1, &r, &c) || brick_at(x + ballw - 1, y + ballh - 1, &r, &c)) {
			int oy = by >> 8, x0, y0;

			brick_box(r, c, &x0, &y0);
			/* (from the side: across reversed; else up and down) */
			if (oy + ballh > y0 && oy < y0 + bh)
				vx = -vx;
			else
				vy = -vy;
			hit_brick(r, c);
			nx = bx, ny = by;	/* (back where it was: no going through) */
		}
	}
	bx = nx, by = ny;
	if ((by >> 8) + ballh >= fy + fhh)	/* (gone before it's over the edge) */
		lose_ball();
	return 0;
}

static void paddle_to(int x);

static void paddle_glide(int x, long t)	/* the mouse moved: toward x */
{
	long l = x - pw / 2, d = t - glide_t;

	if (l < fx)
		l = fx;
	if (l > fx + fw - pw)
		l = fx + fw - pw;
	/* (over the time since the last move: the paddle keeps the hand's
	 * pace, there when the next comes. A first move after a rest: a
	 * move's usual 30 ms) */
	if (d < 15 || d > 80)
		d = d < 15 ? 15 : 30;
	glide_t = t;
	glide_to = l << 8;
	glide_v = (glide_to - padx) / d;
	if (!glide_v)
		padx = glide_to, glide_to = -1;
}

static void paddle_to(int x)		/* its middle at x */
{
	int l = x - pw / 2;

	if (l < fx)
		l = fx;
	if (l > fx + fw - pw)
		l = fx + fw - pw;
	padx = (long)l << 8;
	glide_to = -1;
	if (!running && !over)
		serve();
}

/* ---- the app ---- */

int main(void)
{
	struct nug_event e;
	long last, next = 0, carry = 0, t, status_t = 0;
	int i, r, opt_dir = 0, smooth, opt_m = 0, skip_poll = 0, ne;
	int aiming, apx = 0, apy = 0, aim_x = -1;
	long drawn_t = 0, tick_t = 0, el, cap_t = -1000;
	/* (a test's: the mouse taken while it plays itself, A -- its frames
	 * with a real mouse moving, lisa/test/brickcap2.sh) */
	int cap_test = getenv("BRICKS_CAPTEST") != NULL;

	if (nug_init() < 0)
		return 1;
	clock_open();
	kfd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);	/* (Z and /) */
	/* (the application menu's About) */
	nug_about("Bricks\n"
		  "A ball, a paddle and a wall of bricks.\n"
		  "Part of Nugget Linux.");
	fh = nug_font_h(NUG_SYSTEM);
	font_load();			/* (the status line's: drawn here, romfont.h) */
	tall = nug_screen_h < nug_screen_w / 2 + 40;	/* (the Lisa's tall pixels) */
	bw = (fw - gapb) / COLS - gapb;
	fw = COLS * (bw + gapb) + gapb;
	bh = tall ? 8 : 12;
	ph = tall ? 4 : 6;
	ballh = tall ? 4 : 6;
	fy = fh + 10;
	fhh = tall ? 230 : 250;
	if (fy + fhh + 8 > nug_screen_h - 40)
		fhh = nug_screen_h - 40 - fy - 8;
	wall_y = fy + (tall ? 24 : 36);
	py = fy + fhh - ph - (tall ? 6 : 8);
	make_tables();
	ww = fx + fw + 8;
	wh = fy + fhh + 8;
	srand(time(NULL) ^ getpid());
	new_game();
	/* (the menu bar's File: New Game, its N key) */
	nug_item_keys(NUG_FILE, "New Game", 'N', "N");
	nug_item(NUG_FILE, "-", 0, 0);
	/* (the Help menu: a quick guide, in a window the SDK keeps) */
	nug_help("Bricks",
		 "Bricks\n"
		 "Knock out every brick with the ball, and keep the ball\n"
		 "from getting past your paddle. Higher rows score more.\n"
		 "A cleared wall comes back, and the ball goes a little faster.\n"
		 "You have three balls.\n"
		 "\n"
		 "Move the paddle with the mouse, the left and right arrows,\n"
		 "or by holding Z (left) and / (right).\n"
		 "Click, or press Space, to send the ball off.\n"
		 "Where the ball meets the paddle sets its angle.\n"
		 "\n"
		 "P or Escape pauses (and gives the pointer back while the\n"
		 "ball's moving: the paddle has the mouse then).\n"
		 "N starts a new game.\n"
		 "A lets it play by itself (A again: you play).\n"
		 "F shows the frame rate.");
	if ((win = nug_window(ww, wh, NUG_REDRAWS | NUG_DIRECT | NUG_MOVES | NUG_NOPOINTER,
			      "Bricks")) < 0)
		return 1;
	last = now_ms();
	t = last;
	for (;;) {
		/* (a frame each FRAME ms: wait only what's left of it, none if
		 * it's late -- a wait is rounded up to the clock's 40 ms ticks;
		 * the clock read once a frame: a system call is ~1 ms here) */
		long w = next - t;

		if (in_flight && running && !paused) {
			/* (the last frame's on its way: wait for it, asleep -- woken
			 * every frame to step the ball, this took the desktop's time
			 * and it drew a frame a second; given up on, if lost) */
			w = t - flight_t < 500 ? 500 - (t - flight_t) : 0;
			if (!w)
				in_flight = 0;
		}
		else if (w < 0 || w > FRAME) {
			/* (late: no wait -- but the desktop, if it's waiting for
			 * the processor, gets it first. Not in smooth play: there
			 * a yield could cost a whole slice of the scheduler's, 100
			 * ms here, a turn: the ball went 8 steps a second) */
			w = 0;
			if (!(running && !paused && nug_direct(win)))
				sched_yield();
		}
		/* (nothing moving: wait for an event -- but in front, with the
		 * ball to serve, a frame at a time: Z or / held moves the
		 * paddle, and a key held says nothing) */
		if (!(running && !paused) && !key_dir && !demo &&
		    (paused || over || running || !nug_direct(win)))
			w = -1;
		/* (the ball in play, drawn on the screen itself: no wait -- a
		 * small step each time round, the desktop let in between; see
		 * below) */
		smooth = running && !paused && nug_direct(win);
		/* (the ball on the paddle, to be served: the pointer, the
		 * kernel's, followed each blank -- the mouse not ours, the
		 * pointer free to go to the menus; the desktop's word of each
		 * move, each 4th blank and late, had it stutter) */
		aiming = !running && !over && !paused && !demo && nug_direct(win) &&
			 nug_pointer(win, &apx, &apy);
		if (aiming)
			smooth = 1;
		if (smooth)
			w = 0;
		if (smooth && vblp) {	/* (a turn a blank: the ball and paddle drawn once each) */
			static unsigned long seen;
			unsigned long v;

			while ((v = *vblp) == seen)
				;
			seen = v;
		}
		/* (the ball moving, drawn on the screen itself: the mouse read
		 * here, not through the desktop -- nug_capture; asked again each
		 * second if refused or taken back. Paused (P, Escape), between
		 * balls, over, playing itself: given back, the pointer where the
		 * paddle was -- it was kept between balls too, and the pointer
		 * couldn't leave the window for the menus or the close box) */
		if (nug_direct(win) && running && !paused && (!demo || cap_test)) {
			if (!nug_captured(win) && (t - cap_t >= 1000 || t < cap_t)) {
				cap_t = t;
				nug_capture(win, 1);
			}
		} else
			nug_capture(win, 0);
		nug_game(smooth && nug_captured(win));	/* (the tick half as often, the
							 * mouse's moves read in place, none
							 * through the input layer) */
		/* (smooth: the events looked for each third turn -- each look a
		 * system call, a few ms here, and a turn is a step drawn; but the
		 * mouse read here each turn, all that's waiting taken: one event
		 * each third turn, the paddle went where the mouse had been, in
		 * jumps. A turn a blank: each turn) */
		ne = 0;
		if (smooth && !vblp && !nug_captured(win) && ++skip_poll < 3) {
			r = 0;
			e.type = NUG_NONE;
		} else {
			skip_poll = 0;
	again:
			r = nug_event(&e, w);
		}
		if (r < 0)
			break;
		if (r > 0)
			switch (e.type) {
			case NUG_DOWN:
				paddle_to(e.x);
				if (e.y > fy)
					launch();
				break;
			case NUG_DRAG:
			case NUG_MOVE:		/* (the paddle follows the mouse) */
				if (demo)
					;
				else if (nug_captured(win))
					paddle_to(e.x);
				else if (aiming)
					;	/* (followed already, each blank) */	/* (read here each blank: where it
							 * is, at once -- glided to, a frame
							 * behind) */
				else if (running && !paused && nug_direct(win))
					paddle_glide(e.x, now_ms());
				else
					paddle_to(e.x);
				break;
			case NUG_KEY:
				for (i = 0; i < e.n; i++) {
					char c = e.key[i];

					if (c == 033 && i + 2 < e.n && e.key[i + 1] == '[') {
						c = e.key[i + 2];
						i += 2;
						if (c == 'C' || c == 'D') {	/* (held: it repeats) */
							key_dir = c == 'C' ? 1 : -1;
							key_until = t + 160;
						}
					} else if (c == ' ')
						launch();
					else if (c == 'p' || c == 'P') {
						if (!over)
							paused = !paused;
						draw_status();
					} else if (c == 033) {	/* (Escape alone: a pause, the
								 * mouse given back) */
						if (running && !paused) {
							paused = 1;
							draw_status();
						}
					} else if (c == 'n' || c == 'N') {
						nug_sound_stop();
						new_game();
						draw_all();
					} else if (c == 'a' || c == 'A') {
						demo = !demo;
						launch();
					} else if (c == 'f' || c == 'F') {
						show_fps = !show_fps;
						draw_status();
					} else if (c == 'Q' - '@' || c == 'W' - '@')
						return 0;
				}
				if (!running)
					draw_status();
				break;
			case NUG_EXPOSE:
				nug_clip(win, e.x, e.y, e.x1, e.y1);
				draw_all();
				nug_clip_off();
				break;
			case NUG_MENU:		/* (the help shown: paused) */
				if ((e.x == NUG_MHELP || e.x == NUG_MABOUT) && running && !paused) {
					paused = 1;
					draw_status();
				}
				break;
			case NUG_DONE:
				if (e.x == 2)		/* (the last frame's drawn) */
					in_flight = 0;
				break;
			case NUG_CLOSED:
				return 0;
			}
		if (r > 0 && smooth && ++ne < 8) {	/* (and the next, if one's there) */
			w = 0;
			goto again;
		}
		/* the time gone by: the game moved on that much (none while it
		 * waited for a key or a click: paused, or the ball not off) */
		t = now_ms();
		if (w < 0)
			last = t;
		if (t >= next)
			next = t + FRAME;
		/*
		 * The time to move the game on by: the time gone by (on the
		 * Plus, the blanks counted: now_ms). In play, drawn on the screen
		 * itself, that's a small step each turn, a turn each blank (the
		 * Lisa: as many as the processor allows).
		 */
		el = t - last;
		if (t / 40 != tick_t) {		/* (each 40 ms: Z and / looked at) */
			tick_t = t / 40;
			opt_m = 1;
		}
		if (!smooth)
			opt_m = 1;
		/* Z and / held: left, right (looked at each 40 ms: a system call) */
		if (opt_m) {
			held_keys();
			opt_dir = 0;
			if (nug_direct(win) && !paused && !over)
				opt_dir = slash_held - z_held;
			opt_m = 0;
		}
		if (glide_to >= 0) {		/* (the mouse: on toward it) */
			padx += glide_v * el;
			if ((glide_v > 0) == (padx >= glide_to) || !(running && !paused))
				padx = glide_to, glide_to = -1;
		}
		if (key_dir || opt_dir) {	/* an arrow: 0.3 px a ms while it repeats */
			padx += el * 77 * (key_dir ? key_dir : opt_dir);
			if (t > key_until)
				key_dir = 0;
			if ((padx >> 8) < fx)
				padx = (long)fx << 8;
			if ((padx >> 8) > fx + fw - pw)
				padx = (long)(fx + fw - pw) << 8;
			if (!running && !over)
				serve();
		}
		if (running && !paused) {
			long n = el + carry;

			if (n > 200)		/* (a long stall: not all at once) */
				n = 200;
			/* (a bounce off the paddle ends the frame there, the rest
			 * of the time the next frame's: else the ball's drawn
			 * where it got to after, above the paddle, and seems to
			 * bounce off the air) */
			for (; n >= STEP && running; n -= STEP)
				if (step()) {
					n -= STEP;
					break;
				}
			carry = n;
		}
		sfx_flush(t);
		last = t;
		if (aiming && apx != aim_x) {	/* (where the pointer's got to) */
			aim_x = apx;
			paddle_to(apx);
		}
		if (demo && running)		/* (the paddle under the ball) */
			paddle_to((bx >> 8) + ballw / 2 + (vx > 0 ? 6 : -6));
		else if (demo && !over)
			launch();
		if (t - fps_t >= 1000) {	/* (each second: the count) */
			fps = frames * 1000 / (t - fps_t);
			frames = 0;
			fps_t = t;
			if (show_fps && running)
				status_due = 1;
		}
		/* (drawn at most once in 3/4 of a frame, not for each event: a
		 * mouse moved by hand sends dozens a second, and each was a frame
		 * drawn -- the desktop, drawing the pointer, starved. Not "a
		 * frame due": a wait comes back on the clock's tick, often just
		 * before, and the frame was a tick late) */
		if (!smooth && t - drawn_t < FRAME * 3 / 4)
			continue;
		drawn_t = t;
		if (nug_direct(win))		/* (drawn on the screen itself: at once) */
			in_flight = 0;
		if (in_flight)			/* (not yet: the game goes on, unseen) */
			continue;
		draw_paddle();
		draw_ball();
		/* (the status line is ~60 characters for the desktop to draw:
		 * from hits, at most once a second) */
		if (status_due && t - status_t >= 1000) {
			draw_status();
			status_due = 0;
			status_t = t;
		}
		if (!nug_direct(win)) {
			nug_sync();
			in_flight = 1;
			flight_t = t;
		}
		frames++;
	}
	return 0;
}
