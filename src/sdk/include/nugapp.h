/*
 * nugapp.h: the Nugget Linux desktop's SDK. A program built with it
 * (nugapp.c; see README.md) is an app of the desktop's own: it opens
 * windows, draws in them with the desktop's fonts and patterns, and gets
 * the mouse and keys there. The same app runs on the Macintosh Plus and on
 * the Lisa (nug_screen_w and nug_screen_h say which screen).
 *
 * Coordinates are a window's own: 0, 0 its content's top left. Drawing is
 * buffered: nug_show() sends it (nug_event() does too, before it waits).
 */
#ifndef NUGAPP_H
#define NUGAPP_H

/* nug_window()'s flags */
#define NUG_GROW	1		/* a size box: the user may resize it */
#define NUG_REDRAWS	2		/* the desktop keeps no picture of it when
					 * RAM is tight (saves its 1 bit a
					 * pixel): you get NUG_EXPOSE, and draw
					 * that part again. With RAM to spare the
					 * desktop keeps a shadow picture anyway,
					 * so uncovering is instant and redraws
					 * don't flash; you still get the first
					 * NUG_EXPOSE to draw it */
#define NUG_OWN_GROW	4		/* (with NUG_GROW) you draw the size box:
					 * a press in the bottom right 16 x 11 */
#define NUG_ASK_CLOSE	8		/* its close box only asks: NUG_CLOSED with
					 * x 1, the window still open; nug_close
					 * it (or not: "Save changes?") */
#define NUG_DIRECT	16		/* (with NUG_REDRAWS) the SDK draws on the
					 * screen itself while the desktop lets it
					 * (the Lisa: in front, nothing over it):
					 * fills, patterns, frames and bitmaps at
					 * once, no round trip; text still goes
					 * through the desktop. nug_direct says. */
#define NUG_MOVES	32		/* NUG_MOVE as the pointer moves with the
					 * button up, while the window's in front
					 * (a paddle that follows the mouse) */
#define NUG_NOPOINTER	64		/* (with NUG_DIRECT) while drawn on the
					 * screen itself, no pointer over it (else
					 * the SDK draws the pointer there) */
#define NUG_MAXIMIZED	128		/* (with NUG_GROW) open maximized; the
					 * requested x, y, w, h are kept as the
					 * restore bounds when unmaximized */
#define NUG_MAX_NO_TITLE 256		/* (with NUG_GROW) when maximized, fill
					 * the screen below the menu bar with no
					 * titlebar (locked until Restore Size) */
#define NUG_MULTI	512		/* allow more than one instance of this app;
					 * default: opening it again raises the
					 * running one instead */

/* fills (NUG_DIM: every other pixel made white -- something disabled) */
enum { NUG_WHITE, NUG_BLACK, NUG_GRAY, NUG_INVERT, NUG_DIM };

/* fonts: the system font (Chicago on the Plus, 6x11 on the Lisa), and
 * the terminal's fixed 6x13 */
enum { NUG_SYSTEM, NUG_MONO };

/* text colors: the system font's draws only its glyphs' pixels (white or
 * black); the fixed font's paints whole cells (black on white, or white
 * on black) */
enum { NUG_TEXT_WHITE, NUG_TEXT_BLACK, NUG_CELLS, NUG_CELLS_INVERSE };

/* nug_bits()'s ways: copied, black bits set, black bits cleared, inverted */
enum { NUG_COPY, NUG_OR, NUG_CLEAR, NUG_XOR };

/* events */
enum {
	NUG_NONE,	/* (nug_event's timeout) */
	NUG_DOWN,	/* the button pressed: x, y, clicks (2: a double click) */
	NUG_UP,		/* let go: x, y */
	NUG_DRAG,	/* moved with the button held: x, y */
	NUG_KEY,	/* typed: key[0..n-1] (an arrow: ESC [ A, as in a terminal) */
	NUG_SIZE,	/* resized to x by y: its picture is white, draw it all */
	NUG_CLOSED,	/* its close box: the window is gone */
	NUG_EXPOSE,	/* (NUG_REDRAWS) draw x, y to x1, y1 again */
	NUG_DONE,	/* a request's answer (nug_desk_pattern's save): x 1, done;
			 * x 2: nug_sync's (what was drawn is on the screen) */
	NUG_MOVE,	/* (NUG_MOVES) the pointer moved, the button up: x, y */
	NUG_MENU,	/* an item of your menus chosen: x its id (win: your window
			 * in front) */
	NUG_BOUNDS,	/* window content geometry changed: x, y = pos, x1 = w, y1 = h,
			 * clicks = maximized (0/1) */
	NUG_CONTEXT,	/* right button (or Ctrl-click) in the window: x, y; answer
			 * with a context menu (nug_context_item / nug_context_show) */
};

#define NUG_POS_AUTO	(-32768)

struct nug_event {
	int type, win;
	int x, y, clicks;
	int x1, y1;	/* (NUG_EXPOSE: the corner past x, y) */
	int n;
	char key[32];
};

extern int nug_screen_w, nug_screen_h;

int nug_init(void);		/* 0, or -1: not started by the desktop */
int nug_fd(void);		/* readable when an event's waiting (select) */

int nug_window(int w, int h, int flags, const char *title);	/* its number, or -1 */
int nug_window_at(int x, int y, int w, int h, int flags, const char *title);
void nug_set_bounds(int win, int x, int y, int w, int h);
int nug_win_x(int win);
int nug_win_y(int win);
int nug_win_w(int win);
int nug_win_h(int win);
void nug_title(int win, const char *title);
void nug_close(int win);
void nug_min_size(int win, int w, int h);	/* (NUG_GROW) the smallest it may be made */

void nug_fill(int win, int x0, int y0, int x1, int y1, int pat);	/* x1, y1 past */
/* a pattern of your own: 8 rows, the top bit leftmost, its corner at x0, y0
 * (as the desktop's own fills: quick, where a bitmap of it is drawn a
 * pixel at a time) */
void nug_fill_pat(int win, int x0, int y0, int x1, int y1, const unsigned char pat[8]);
void nug_frame(int win, int x0, int y0, int x1, int y1);	/* a black outline */
void nug_text(int win, int x, int y, int font, int color, const char *s, int n);
void nug_bits(int win, int x, int y, int w, int h, const unsigned short *bits, int how);
/* as nug_bits, its rows stride words apart (a part of a bigger bitmap) */
void nug_bits_stride(int win, int x, int y, int w, int h, const unsigned short *bits, int stride, int how);
void nug_scroll(int win, int x0, int y0, int x1, int y1, int dx, int dy);
/* fast XOR selection highlight over a uniform character grid (cw x ch cells,
 * rows spaced step_y apart from x0, y0); inverts cells between (r0,c0) and
 * (r1,c1) in either order. row_bounds may be NULL to use [0, max_cols). */
void nug_hilite_span(int win, int x0, int y0, int cw, int ch, int step_y,
		     int r0, int c0, int r1, int c1, int max_cols,
		     int (*row_bounds)(int row, int *c_start, int *c_end, void *ctx),
		     void *ctx);
void nug_beep(void);
int nug_direct(int win);	/* 1: drawn on the screen itself, now */
/* (drawn on the screen itself) where its left edge is on the screen: a
 * bitmap whose x plus this is a multiple of 8, w too, goes to the screen
 * a row at a time (nug_bits), not a word at a time shifted; else 0 */
int nug_screen_x(int win);
/*
 * (drawn on the screen itself) the screen's bytes, for a game's own drawing
 * in the window's x0, y0 to x1, y1 there: the byte of the window's 0, 0
 * (its x on a byte: nug_screen_x(win) a multiple of 8), and a row's bytes
 * in *stride; NULL when not (the lease gone: nug_bits then). The pointer's
 * taken off that part first, as for nug_bits. Write only inside it.
 */
unsigned char *nug_screen_at(int win, int x0, int y0, int x1, int y1, int *stride);
void nug_sync(void);		/* NUG_DONE with x 2 comes when what you've drawn
				 * is on the screen: an animation draws its next
				 * frame then (the desktop keeps up, and so does
				 * what it does for everyone else) */
/*
 * The whole screen (a game's, full screen): 1 if it's lent to us -- the
 * desktop draws out of sight meanwhile, no pointer, the mouse not read; draw
 * on the screen itself (/dev/fb0; on the Plus its second screen too, and
 * page flipping: macplusfb's ioctls). 0: not now. nug_fullscreen(0) gives
 * it back, the desktop's picture back at once (as it is if the app quits).
 */
int nug_fullscreen(int on);
void nug_launch(const char *name);	/* another app opened (Applications, by name or path) */
void nug_launch_arg(const char *name, const char *arg);

/* Live desktop integration for system apps */
#define NUG_RELOAD_PREFS	1
#define NUG_RELOAD_WALLPAPER	2
#define NUG_RELOAD_APPS		4
#define NUG_RELOAD_NET		8
void nug_reload(int flags);

enum {
	NUG_SYSCTL_VOLUME = 1,
	NUG_SYSCTL_PREVIEW_SAVER,
	NUG_SYSCTL_RESET_NUGLAUNCH,
};
void nug_sysctl(int key, int val);

/* Lock the desktop exclusively to win (blocking other windows, menus, dock,
 * and global hotkeys). When dither != 0, draws the dock-edit dither pattern
 * over the rest of the screen so the user sees the OS is locked. Automatically
 * released if win is closed or the app exits. */
void nug_modal(int win, int on, int dither);

/* Signal that win is busy loading/working: shows the classic Mac wristwatch
 * cursor over win (or globally with NUG_BUSY_GLOBAL), and with NUG_BUSY_BLOCK
 * drops mouse clicks/drags/context menus inside win's content so misclicks
 * during slow loads can't trigger unintended actions. Moving the pointer
 * outside win still restores the arrow so other apps remain usable.
 * Flushes immediately; automatically cleared if win closes or the app exits. */
#define NUG_BUSY_NONE	0
#define NUG_BUSY_SHOW	1
#define NUG_BUSY_BLOCK	2
#define NUG_BUSY_GLOBAL	4
void nug_busy(int win, int flags);

/*
 * Draw only inside x0, y0 to x1, y1 of win until nug_clip_off(): fills,
 * frames, text, bitmaps and scrolls are clipped to the box, both here and
 * on the desktop, and the desktop only recomposes and redraws that part of
 * the screen. Use it for a box that changes on its own -- a text field as
 * it is typed in, a status line, a scrollbar (or just its thumb: clip to
 * the old and new thumb rectangles) -- and the rest of the window is never
 * touched. For an expose, clip to the exposed rect and draw it all.
 */
void nug_clip(int win, int x0, int y0, int x1, int y1);
void nug_clip_off(void);
/* The same, named for what they do: only this box is refreshed until
 * nug_update_end() (draw it, then nug_show() to put the update up). */
#define nug_update_begin(win, x0, y0, x1, y1)	nug_clip(win, x0, y0, x1, y1)
#define nug_update_end()			nug_clip_off()

/* the desktop's pattern: 8 rows, the top bit leftmost (nug_desk_pat: as it
 * is, from the desktop's hello); save 1: kept on a disk too (the Lisa's
 * ProFile), and NUG_DONE says whether it was */
extern unsigned char nug_desk_pat[8];
void nug_desk_pattern(const unsigned char pat[8], int save);

/*
 * The pointer's shape over parts of a window: n areas, each 5 shorts (x0
 * y0 x1 y1 shape, the window's terms, x1 y1 past it): NUG_PTR_HAND (a link,
 * as a browser's) or NUG_PTR_IBEAM (a field to type in); the arrow
 * elsewhere. The desktop changes it as the pointer moves, the app not
 * asked; sent again when they move (a page scrolled). n 0: none.
 */
#define NUG_PTR_ARROW	0
#define NUG_PTR_HAND	1
#define NUG_PTR_IBEAM	2
#define NUG_PTR_WATCH	4
void nug_pointer_areas(int win, const short *a, int n);

/* a request for the desktop's disk helper (the Lisa's ProFile: pfs -s's,
 * fields by tabs: "l\t@0ProFile:", "c\tFROM\tTO"...); k gets each line of
 * its answer; it waits for the last (events meanwhile kept). 0, or -1.
 * "n\t@0": the disk's name, as the desktop shows it ("n\tok\tNAME") */
int nug_disk(const char *req, void (*k)(const char *line, void *ctx), void *ctx);
/* short of memory: the desktop asked to free what it can (the Lisa's kept
 * copies of apps, in the RAM disk), and waited for: then try again */
void nug_room(void);
/* the machine restarted (the desktop does it, as its Restart: the disks'
 * changes out first); into 1: into the hard disk's DOOM, if it has it (if
 * not, the desktop says so, and nothing restarts) */
void nug_restart(int into);
/* End of an update: sends what was drawn since the last one and asks the
 * desktop to put it on the screen in one go (it composes off screen first,
 * so a fill never shows before the text drawn after it). nug_event() calls
 * this before waiting. */
void nug_show(void);
/* before a wait of its own (not nug_event's): the pointer put back, the
 * drawing sent -- as nug_event does */
void nug_wait_ready(void);

int nug_font_h(int font);
int nug_font_ascent(int font);
int nug_text_w(int font, const char *s, int n);
int nug_text_fit(int font, const char *s, int n, int max_w);

/* Styled text rendering flags for nug_text_styled(). */
enum {
	NUG_TS_BOLD   = 0x01,
	NUG_TS_ITALIC = 0x02,
	NUG_TS_UNDER  = 0x04,
	NUG_TS_STRIKE = 0x08,
	NUG_TS_DOUBLE = 0x10,	/* 2x scaled heading */
	NUG_TS_SMALL  = 0x20,	/* compact/small text */
};
void nug_text_styled(int win, int x, int y, int font, int style, const char *s, int n);

/*
 * Menus: the menu bar's, as on the Mac, while your app is in front -- the
 * triangle menu, the application menu (your app's name, bold: the apps
 * open, to switch to, and Quit, Command-Q: all your windows, as their close
 * boxes), then yours: File, Edit, and any you add. Every app has File, with
 * Close (Command-W: your window in front, as its close box), and Edit,
 * with Undo, Cut, Copy, Paste and Clear, gray till you turn them on.
 *
 * nug_item adds an item to a menu (NUG_FILE: above Close; NUG_EDIT:
 * below the standard ones; NUG_APP: under About in the application menu),
 * with an id of yours (1 to 0x7fef) that comes back as NUG_MENU when it's
 * chosen, and a Command-key (a letter: 'N' for Command-N; 0 none), which
 * then chooses it rather than coming as a key.
 * A label "-" is a line between. The standard Edit items come as NUG_MENU
 * too, NUG_MUNDO and the rest, once nug_item_enable has turned them on.
 * To lay out Edit yourself, nug_item the standard ones into it with their
 * ids (NUG_MUNDO ...): the first such takes the SDK's own Edit items out.
 * Your menus go to the desktop as they change (at the next nug_event).
 */
#define NUG_FILE	0
#define NUG_EDIT	1
#define NUG_APP		(-1)	/* nug_item: under About in the application menu */
enum { NUG_MCLOSE = 0x7ff0, NUG_MQUIT, NUG_MUNDO, NUG_MCUT, NUG_MCOPY, NUG_MPASTE,
       NUG_MCLEAR, NUG_MSELALL, NUG_MHELP, NUG_MABOUT };	/* (the standard items' ids) */
int nug_menu(const char *title);	/* a menu of yours, after Edit: its number */
void nug_item(int menu, const char *label, int id, char key);
void nug_item_enable(int id, int on);	/* (on by default; the standard Edit ones off) */
void nug_item_check(int id, int on);	/* a check mark by it, or not */
void nug_menu_clear(int menu);		/* a menu of yours emptied (to fill again) */
/* an item that, chosen, comes as the keys sends typed (NUG_KEY): an app
 * that already does it with a key ("N" for New Game) needs no more */
void nug_item_keys(int menu, const char *label, char key, const char *sends);

/*
 * Right-click menu: when NUG_CONTEXT comes (x, y in the window), fill a
 * popup menu with nug_context_item (a label and an id of yours; NULL or "-"
 * is a line between) and call nug_context_show: it opens at that place, and
 * the item chosen comes as NUG_MENU with its id (NUG_MENU's x). Clear it
 * first with nug_context_clear (nug_context_show does that too).
 */
void nug_context_clear(void);
void nug_context_item(const char *label, int id);
void nug_context_show(void);

/*
 * Help: a Help menu, the bar's last, with "NAME Help...": chosen, the SDK
 * opens a window of its own, titled "NAME Help", with text in it (lines
 * apart at '\n'; the first, bold, a heading) and an OK button, and closes
 * it again (OK, Return, Escape, its close box) -- its events never reach
 * you. You get NUG_MENU with NUG_MHELP as it opens (a game pauses). text
 * is kept, not copied: a string that stays.
 */
void nug_help(const char *name, const char *text);

/*
 * About: the application menu's first item (the desktop's: "About NAME...")
 * opens a box of the SDK's, as Help's, with text (its first line a bold
 * heading: the name). Without nug_about: the name, and "An app for Nugget
 * Linux." You get NUG_MENU with NUG_MABOUT as it opens.
 */
void nug_about(const char *text);

/* the next event: 1, or 0 when timeout_ms (-1: forever) passed first, or
 * -1 when the desktop's gone (quit then) */
int nug_event(struct nug_event *e, int timeout_ms);
/* 1: another event's already waiting (a drag can be passed over for the
 * next one: a slow app keeps up with the pointer) */
int nug_queued(void);

/*
 * The mouse read here, not through the desktop (a game in play, its
 * window NUG_DIRECT and NUG_NOPOINTER): no desktop woken for each report,
 * the moves as they come (~46 a second on the Lisa). Asked for: given
 * while the window is in front, leased and the pointer over it; the same
 * NUG_MOVE (or NUG_DRAG), NUG_DOWN and NUG_UP come, kept inside the
 * window. nug_capture(win, 0) gives it back, the pointer where it got to.
 * Taken back by the desktop when the window isn't so any more (another in
 * front, a menu's Command-key's window...): nug_captured says. On the
 * Plus too: the kernel's pointer is off meanwhile, and every blank's move
 * comes (with the pointer on, the desktop gets them a fourth as often).
 */
void nug_capture(int win, int on);
int nug_captured(int win);	/* 1: the mouse is read here now */
/* where the pointer is now, in win (leased), as the kernel moves it -- not
 * the desktop's word of it, a move each few blanks and a moment late: 1,
 * or 0 if that's not to be had (not on the screen itself, not the Plus's
 * kernel pointer, or it's hidden). A press held: to start a drag the
 * moment it moves */
int nug_pointer(int win, int *x, int *y);
/* the button, as the kernel has it at each blank: 1 down, 0 up, -1 not to
 * be had (not the Plus's kernel) -- let go, known at once, not when the
 * desktop's word of it comes */
int nug_button(void);
/* the next of the screen's blanks: waited for (on the Plus, the kernel's
 * count, looked at in place); 0 if there's no such count (the Lisa) */
int nug_blank(void);
/* the mouse itself, as the kernel counts it at each blank (no desktop, no
 * pointer: a full-screen game's own): its moves since the last call, raw
 * (right, down: no acceleration), the button now, and the presses since
 * (a click between two calls counted too). 1, or 0 if it's not to be had
 * (not the Plus's kernel). The first call only starts the count */
int nug_mouse(int *dx, int *dy, int *down, int *presses);

/*
 * Game mode for a game in a window, while it's in play with the mouse read
 * here (on the Plus): the system's tick half as often -- its interrupt was
 * a long frame each time it came, a frame missed -- as in full screen,
 * and the mouse's moves still every blank. Off when it's paused or the
 * mouse is given back; the kernel's off anyway when the app's gone.
 */
void nug_game(int on);

/*
 * Sound: one voice, the Plus's (with the networking set; on the Lisa, and
 * the single disk, nothing plays). Notes are queued and played in turn
 * while the app goes on; nothing waits. The volume is the Settings
 * panel's (none: nothing plays).
 */
struct nug_note {
	unsigned short hz, hz2;	/* from, to (a glide; hz2 0: as hz); hz 0: a rest */
	unsigned short ms;
	unsigned char vol;	/* 1-255 */
	unsigned char flags;	/* NUG_FADE: fades as it plays (a pluck) */
};
#define NUG_FADE	1
void nug_tone(int hz, int ms);			/* a note, held */
void nug_glide(int hz, int hz2, int ms);	/* from one pitch to another */
void nug_notes(const struct nug_note *n, int count);
/* a tune: "T140 V6 C5/8 E5/8 G5/4. R/8 C6/2" -- T tempo (a quarter note's
 * beats a minute), V loudness 1-9, notes A-G (# or b), an octave 0-8 (4:
 * middle C's), /length (1, 2, 4, 8, 16), . dotted; R a rest. A note's
 * octave and length last till changed. Each note plucked (it fades). */
void nug_play(const char *tune);
void nug_sound_stop(void);			/* what's playing and queued: stopped */

/* the keys held that change others (the Lisa's console says), as bits:
 * Shift, Command, and the two Options apart (a game's keys to hold) */
#define NUG_MOD_SHIFT	1
#define NUG_MOD_ROPTION	2		/* (the right Option: AltGr) */
#define NUG_MOD_CMD	4
#define NUG_MOD_LOPTION	8		/* (the left Option: Alt) */
int nug_mods(void);

/* the text boxes' editing, shared (nugfield.h: a selection, typing,
 * a double click for a word, Cut, Copy, Paste) */
#include "nugfield.h"

/* collapsible, resizable sidebar widget (nugsidebar.h) */
#include "nugsidebar.h"

/* 1-bit PNG icon rendering helpers (nugicon.h) */
#include "nugicon.h"

/* sidebar-organized settings window API (nugsettings.h) */
#include "nugsettings.h"

/* classic-Mac tab bar widget (nugtabs.h) */
#include "nugtabs.h"

/* classic-Mac UI controls (nugui.h) */
#include "nugui.h"

#endif
