/*
 * nugtabs.h: shared classic-Mac tab bar widget for NugDesk apps.
 *
 * Renders a horizontal strip of tabs with active (white) vs. inactive
 * (gray-dithered) backgrounds, proportional Chicago 12 title truncation,
 * optional per-tab close 'x' boxes, and a trailing '+' new-tab button.
 */
#ifndef NUGTABS_H
#define NUGTABS_H

#define NUG_TAB_H_DEF		20
#define NUG_TAB_MIN_W_DEF	48
#define NUG_TAB_MAX_W_DEF	120
#define NUG_TAB_CLOSE_W_DEF	14
#define NUG_TAB_PLUS_W_DEF	18

enum {
	NUG_TAB_NONE = 0,
	NUG_TAB_SELECT,		/* *tab_out = tab index */
	NUG_TAB_CLOSE,		/* *tab_out = tab index */
	NUG_TAB_PLUS,
};

typedef const char *(*nug_tab_label_fn)(int idx, void *ctx);

struct nug_tabbar {
	int y;			/* top y inside window */
	int h;			/* strip height (default NUG_TAB_H_DEF) */
	int start_x;		/* left x of first tab (e.g. 4 or after a toggle button) */
	int min_w;		/* minimum tab width */
	int max_w;		/* maximum tab width */
	int close_w;		/* close 'x' region width */
	int plus_w;		/* '+' button width */
	int allow_close;	/* 1: show & hit-test 'x' close boxes */
	int allow_plus;		/* 1: active '+' button, 0: grayed out */
};

void nug_tabs_init(struct nug_tabbar *tb, int y, int start_x);
int  nug_tabs_width(const struct nug_tabbar *tb, int win_w, int count);

/* Draw the tab strip. active1 may be -1 for single-pane apps (or a second
 * active tab index for split-pane apps like NugWiki). */
void nug_tabs_draw(int win, const struct nug_tabbar *tb, int win_w, int count,
		   int active0, int active1, nug_tab_label_fn label_fn, void *ctx);

/* Hit-test (x, y) against the tab strip. Returns NUG_TAB_*. */
int  nug_tabs_hit(const struct nug_tabbar *tb, int win_w, int count,
		  int x, int y, int *tab_out);

#endif
