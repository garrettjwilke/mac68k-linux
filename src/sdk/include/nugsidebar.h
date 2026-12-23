/*
 * nugsidebar.h: shared collapsible, resizable sidebar widget for NugDesk apps.
 *
 * Provides the standard '<' / '>' collapse toggle button, scrollable item list
 * with classic Mac scrollbar on the inner edge, '<->' horizontal resize grip
 * with XOR rubber-band preview, and automatic content-rect layout so app
 * content "just fits" beside the sidebar.
 */
#ifndef NUGSIDEBAR_H
#define NUGSIDEBAR_H

#define NUG_SB_BAR_W	16	/* scrollbar / resize grip width */

enum {
	NUG_SB_LEFT = 0,
	NUG_SB_RIGHT = 1,
};

/* Return codes from nug_sb_down / nug_sb_drag / nug_sb_up */
enum {
	NUG_SB_NONE = 0,	/* event not inside sidebar */
	NUG_SB_HANDLED,		/* consumed (e.g. drag started/in progress) */
	NUG_SB_SELECT,		/* item clicked (*item_out set) */
	NUG_SB_SCROLL,		/* sidebar scroll offset changed: redraw sidebar */
	NUG_SB_RESIZED,		/* sidebar width committed on mouse-up: reflow app */
};

struct nug_sb_rects {
	int sb_x0, sb_x1;		/* entire sidebar (list + scrollbar) */
	int list_x0, list_x1;		/* item list column */
	int bar_x0, bar_x1;		/* inner scrollbar / bottom resize grip */
	int content_x0, content_x1;	/* remaining width for main app content */
};

struct nug_sidebar {
	int open;			/* 0 collapsed, 1 expanded */
	int side;			/* NUG_SB_LEFT or NUG_SB_RIGHT */
	int width;			/* desired width in px */
	int min_w, max_w;		/* clamped width bounds */
	int min_content_w;		/* minimum px reserved for main content */
	int row_h;			/* height of each list row in px */
	int pad_y;			/* top/bottom padding inside list */
	int dark;			/* 0 light, 1 dark mode */
	const char *empty_msg;		/* shown when count == 0 */

	int top;			/* first visible item index */
	int count;			/* total item count */
	int active;			/* highlighted item index, or -1 */

	/* internal drag state */
	int resize_drag;
	int resize_w;
	int resize_grab;
	int resize_line_x;
	int sb_drag;
	int sb_grab;
};

typedef const char *(*nug_sb_label_fn)(int idx, void *ctx);

void nug_sb_init(struct nug_sidebar *sb, int width, int min_w, int max_w, int row_h);
int nug_sb_width(const struct nug_sidebar *sb, int win_w);
void nug_sb_layout(const struct nug_sidebar *sb, int win_w, struct nug_sb_rects *r);
int nug_sb_rows(const struct nug_sidebar *sb, int y0, int y1);
void nug_sb_clamp_top(struct nug_sidebar *sb, int y0, int y1);

/* Draw the '<' / '>' collapse-expand toggle button inside (x, y, w, h). */
void nug_sb_draw_toggle(int win, const struct nug_sidebar *sb, int x, int y, int w, int h);

/* Draw the '<->' horizontal resize grip in the bottom chrome bar [y0..y1). */
void nug_sb_draw_grip(int win, const struct nug_sidebar *sb, int win_w, int y0, int y1);

/* Draw the sidebar list + inner scrollbar across [y0..y1). */
void nug_sb_draw(int win, struct nug_sidebar *sb, int win_w, int y0, int y1,
		 nug_sb_label_fn label_fn, void *ctx);

/* Hit-test an item at (x, y) inside [y0..y1). Returns item index or -1. */
int nug_sb_hit_item(const struct nug_sidebar *sb, int win_w, int y0, int y1, int x, int y);

/* Handle pointer events. y0..y1 is the sidebar vertical span; bot_y0..bot_y1 is
 * the bottom chrome bar containing the '<->' resize grip. */
int nug_sb_down(struct nug_sidebar *sb, int win, int win_w, int y0, int y1,
		int bot_y0, int bot_y1, int x, int y, int *item_out);
int nug_sb_drag(struct nug_sidebar *sb, int win, int win_w, int y0, int y1, int x, int y);
int nug_sb_up(struct nug_sidebar *sb, int win, int win_w, int y0, int y1);

#endif
