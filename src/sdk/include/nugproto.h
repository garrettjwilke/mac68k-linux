/*
 * nugproto.h: the wire between nugdesk (the desktop) and an app of its own
 * (nugapp.c, the SDK's library). Apps use nugapp.h, not this.
 *
 * nugdesk starts the app with two pipes: it reads nugdesk's messages on fd
 * 3 and writes its own on fd 4. A message is a u16 length (all of it,
 * these 4 bytes too), a u8 op and a u8 window (the app's number for it,
 * 1-NP_MAXWIN), then fields of s16 each, then (some ops) bytes: text, or a
 * bitmap. Big-endian, the 68000's own order.
 *
 * nugdesk keeps each window's picture and draws the app's commands into
 * it, then shows the parts that changed: the app never draws on the
 * screen, and nugdesk never waits for it (a window uncovered is drawn
 * from its picture at once).
 *
 * An app is marked as one by its last 8 bytes: NP_TRAILER (the SDK's
 * build appends it), so nugdesk knows to start it as an app, not in a
 * terminal.
 */
#ifndef NUGPROTO_H
#define NUGPROTO_H

#define NP_TRAILER	"NUGAPP1\n"
#define NP_MAX		2048		/* the longest message */
#define NP_MAXWIN	4		/* windows an app may have */
#define NP_FROM		3		/* the app's fd: nugdesk's messages */
#define NP_TO		4		/* the app's fd: its own */

/* the app's */
enum {
	NP_OPEN = 1,	/* w h flags, title: a window (flags NUG_GROW...) */
	NP_TITLE,	/* title */
	NP_CLOSE,	/* the window closed */
	NP_FILL,	/* x0 y0 x1 y1 pat */
	NP_TEXT,	/* x y font color, text */
	NP_BITS,	/* x y w h how, h rows of (w + 15) / 16 u16s */
	NP_SCROLL,	/* x0 y0 x1 y1 dx dy (dx a multiple of 8) */
	NP_BEEP,
	NP_DESKPAT,	/* save, then 8 bytes: the desktop's pattern (rows, top
			 * bit leftmost); save 1: kept on a disk too (NE_DONE) */
	NP_DISK,	/* a request for the desktop's disk helper (its fields
			 * by tabs, as nugdesk's own): the ProFile's files, for
			 * apps (NE_DISK, each line of the answer) */
	NP_LAUNCH,	/* name: another app opened (the ProFile's Applications') */
	NP_FRAME,	/* x0 y0 x1 y1: a black outline (one command, not four) */
	NP_SYNC,	/* answered NE_DONE 2 when the desktop has come to it: what
			 * came before is drawn (an animation's pace: a frame, and
			 * the next once the last is on the screen); with a field
			 * n, NE_DONE n (3: the SDK's own, its pointer's) */
	NP_DIRECT,	/* how: NE_DIRECT answered -- 0 given back (it draws on
			 * the screen no more), 2 not wanted (no screen to map) */
	NP_ROOM,	/* short of memory: the RAM disk's kept copies of apps
			 * deleted (those running too: they're loaded); NE_DONE 4 */
	NP_MENUS,	/* the app's menus, all of them (the menu bar's while it's
			 * in front, as on the Mac): records, see NPM_ below */
	NP_MENUITEM,	/* id flags: an item's NPM_ON, NPM_CHECK changed */
	NP_CAPTURE,	/* on [x y]: 1, the mouse read by the app itself (a game in
			 * play: no desktop woken for each report), answered
			 * NE_CAPTURE; 0 x y, given back, the pointer left at x, y
			 * (the window's terms) */
	NP_MINSIZE,	/* w h: the smallest it may be resized to */
	NP_FULL,	/* on: 1, the whole screen lent to the app (a game's full
			 * screen: the Plus's two screens, its own -- the desktop
			 * draws out of sight meanwhile, no pointer, the mouse
			 * not read), answered NE_FULL; 0, given back */
	NP_HOT,		/* (x0 y0 x1 y1 shape)...: where in the window the pointer
			 * is a hand (shape 1: a link's) or an I-beam (2: a field
			 * to type in) -- the desktop changes it as it moves; none:
			 * the arrow all over */
	NP_RESTART,	/* how: the machine restarted, as the Special menu's (an
			 * app's own button); how 1, into the hard disk's second
			 * system (DOOM: "Boot into DOOM") -- not there, an alert */
	NP_OPEN_AT,	/* x y w h flags, title: open a window at (x, y); x or y
			 * == NP_POS_AUTO lets the desktop place it */
	NP_BOUNDS,	/* x y w h: move and/or resize a window (NP_POS_AUTO keeps
			 * current x/y; <= 0 keeps current w/h) */
	NP_CLIP,	/* x0 y0 x1 y1: clip this window's drawing to the box (a
			 * text field, a status line, a scrollbar) and tell the
			 * desktop to compose/redraw only that part; win 0 or no
			 * fields: clip off */
	NP_CAPS,	/* caps: NPC_* (once at start: the SDK sends NP_PRESENT) */
	NP_PRESENT,	/* end of an update: everything drawn since the last one
			 * is composed off screen and put on the screen in one go */
	NP_CONTEXTMENU,	/* a right-click menu (one record each: id (2), key (1),
			 * flags (1: NPM_ON/NPM_CHECK), length (1), label; length 0:
			 * a separator), shown at the last NE_CONTEXT's x, y;
			 * chosen, its id comes back as NE_MENU */
	NP_RELOAD,	/* flags (NPR_*): ask nugdesk to reload prefs/wallpaper/apps/net */
	NP_SYSCTL,	/* key, val (NPS_*): live desktop control (volume, saver preview, etc.) */
	NP_MODAL,	/* on (0/1), dither (0/1): modal lock on this window (+ dither backdrop) */
	NP_BUSY,	/* flags (NPB_*): show watch cursor over this window (and optionally
			 * block clicks/drags/context inside it, or show globally) */
};

/* NP_BUSY flags */
#define NPB_NONE	0
#define NPB_SHOW	1	/* watch cursor over window (clicks still delivered) */
#define NPB_BLOCK	2	/* watch cursor over window + drop content clicks/drags/context */
#define NPB_GLOBAL	4	/* watch cursor across the whole screen */

/* NP_RELOAD flags */
#define NPR_PREFS	1
#define NPR_WALLPAPER	2
#define NPR_APPS	4
#define NPR_NET		8

/* NP_SYSCTL keys */
enum {
	NPS_VOLUME = 1,		/* val: 0..7 */
	NPS_PREVIEW_SAVER,	/* val: saver kind index */
	NPS_RESET_NUGLAUNCH,	/* val: 0 */
};

/* NP_CAPS: what the SDK will send (so the desktop knows to hold an update
 * until NP_PRESENT instead of showing it when the pipe is empty) */
#define NPC_PRESENT	1

#define NP_POS_AUTO	(-32768)

/*
 * NP_MENUS: a menu is NPM_MENU, a length and its title; then its items,
 * each an id (2 bytes), a Command-key (a capital letter, 0: none), flags
 * and a length and its label (length 0: a line between). The first menu is
 * File, the second Edit. Ids from NPM_STD on are the standard items: Close
 * and Quit the desktop does itself (as the close box), the rest come to the
 * app as any other (NE_MENU) when it's turned them on.
 */
#define NPM_MENU	0xff
#define NPM_ON		1	/* (flags) it can be chosen */
#define NPM_CHECK	2	/* a check mark by it */
#define NPM_STD		0x7ff0
enum { NPM_CLOSE = NPM_STD, NPM_QUIT, NPM_UNDO, NPM_CUT, NPM_COPY, NPM_PASTE,
       NPM_CLEAR, NPM_SELALL,
       NPM_HELP, NPM_ABOUT };

/* nugdesk's */
enum {
	NE_HELLO = 64,	/* screen w h, font h ascent, mono w h, first count,
			 * then count bytes: the system font's widths, then
			 * 8: the desktop's pattern */
	NE_DOWN,	/* x y clicks: the button pressed in the window */
	NE_UP,		/* x y: let go (where, in the window's terms) */
	NE_DRAG,	/* x y: moved, the button held */
	NE_KEY,		/* the keys typed (as the terminal gets them) */
	NE_SIZE,	/* w h: the window's new size: its picture is white */
	NE_CLOSED,	/* its close box clicked: the window's gone (or, with
			 * NPF_ASK_CLOSE, 1: asked to go, still open) */
	NE_EXPOSE,	/* x0 y0 x1 y1: draw that again (NPF_REDRAWS windows) */
	NE_DONE,	/* ok: how a request went (NP_DESKPAT's save): 1 done;
			 * 2: NP_SYNC's, come to */
	NE_DISK,	/* a line of the disk helper's answer (a listing's "e"
			 * lines, then the last) */
	NE_DIRECT,	/* on x y w h px py (NPF_DIRECT windows): 1, the window's
			 * content is wholly on the screen at x, y, w by h, nothing
			 * over it: draw there yourself (/dev/fb0), the pointer too
			 * while it's over it (at px, py in the window's terms; its
			 * moves come as NE_MOVE), unless NPF_NOPTR; 0, not now:
			 * the pointer taken off, answer NP_DIRECT 0 at once, and
			 * draw through the desktop */
	NE_MOVE,	/* x y: the pointer moved, the button up (NPF_MOVES, in
			 * front; or the window leased: the pointer's there) */
	NE_MENU,	/* id: an item of the app's menus chosen (from the bar, or
			 * its Command-key), its window the app's in front */
	NE_CAPTURE,	/* on x y: 1, the mouse is the app's (NP_CAPTURE), the
			 * pointer at x, y; 0, not (refused, or taken back: the
			 * window not in front or not leased any more) */
	NE_FULL,	/* on: 1, the screen is the app's (NP_FULL); 0, not
			 * (refused, or given back) */
	NE_BOUNDS,	/* x y w h [zoomed]: the window's content position, size,
			 * and maximized state (sent on open, move, resize, maximize, tile) */
	NE_CONTEXT,	/* x y: the right button (or Ctrl-click) pressed in the
			 * window; answer NP_CONTEXTMENU to show a menu there */
};

/* NP_OPEN's flags (nugapp.h's NUG_GROW...) */
#define NPF_GROW	1	/* it can be resized */
#define NPF_REDRAWS	2	/* no picture kept here (when RAM is tight): drawn
				 * on the screen, and the app asked (NE_EXPOSE) to
				 * draw what's uncovered again; with RAM to spare
				 * the desktop keeps a picture anyway (smooth) */
#define NPF_OWN_GROW	4	/* (with NPF_GROW) it draws its size box itself,
				 * in its content's bottom right corner */
#define NPF_ASK_CLOSE	8	/* its close box only asks: NE_CLOSED with 1, the
				 * window still open (the app closes it, or not) */
#define NPF_DIRECT	16	/* (with NPF_REDRAWS) it would draw on the screen
				 * itself when it can (NE_DIRECT): a game's frames
				 * without a round trip each */
#define NPF_MOVES	32	/* NE_MOVE as the pointer moves, the button up,
				 * while it's in front */
#define NPF_NOPTR	64	/* leased, no pointer over it at all */
#define NPF_MAXIMIZED	128	/* (with NPF_GROW) open maximized; x,y,w,h are restore bounds */
#define NPF_MAX_NOTITLE	256	/* (with NPF_GROW) when maximized, fill below menu bar with no titlebar */
#define NPF_MULTI	512	/* allow more than one instance of the app */

#endif
