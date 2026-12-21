/*
 * nugfield.h: a line of text being typed into -- the editing of it, shared
 * by every text box (the SDK's apps, FrogSurf, the desktop's own): its
 * selection, typing over it, Delete, the arrows, a click, a drag, a double
 * click for a word (and a drag on by words), a triple click for all, and
 * Cut, Copy, Paste, Clear and Select All through the clipboard
 * (/tmp/.clipboard). No drawing here: each draws its own way, with the
 * selection inverted (nf_cells and nf_diff for those drawn in cells).
 */
#ifndef NUGFIELD_H
#define NUGFIELD_H

struct nf {
	char *s;		/* the text (s[len] 0) */
	int len, cap;		/* (cap: the most it holds) */
	int a, c;		/* the selection: anchor and caret (a == c: none) */
	int top;		/* (nf_cells) the first shown */
	int wa, wb;		/* (a double click's drag) the word clicked, or wa -1 */
};

/* what changed (nf_key and the rest): its text, or only the selection */
#define NF_TEXT		1
#define NF_SEL		2

void nf_init(struct nf *f, char *buf, int cap);	/* buf's text (cap bytes, its 0 too) */
void nf_set(struct nf *f, const char *s);	/* the text replaced: the caret at its end */
int nf_sel(const struct nf *f, int *x0, int *x1);	/* the selection's ends; 0: none */

/*
 * A key typed (as the SDK gives them: an arrow ESC [ C; Command a control
 * character): what it changed, and *used, its bytes (0: not one for a
 * field -- Return, Tab, Escape, Command-keys other than A C V X: the app's)
 */
int nf_key(struct nf *f, const char *k, int n, int *used);

/* the mouse, at the text's index i: pressed (clicks 1, 2: a word, 3: all), dragged */
int nf_down(struct nf *f, int i, int clicks);
int nf_drag(struct nf *f, int i);
int nf_shift(struct nf *f, int i);	/* a Shift-click: the selection on to i */

/* the Edit menu's */
int nf_cut(struct nf *f);
void nf_copy(const struct nf *f);
int nf_paste(struct nf *f);
int nf_clear(struct nf *f);
int nf_all(struct nf *f);
int nf_insert(struct nf *f, const char *s, int n);	/* typed over the selection */

/*
 * Drawn in cells (a fixed font): vis cells of it from f->top (moved so the
 * caret's in sight), into out (spaces past its end) and inv (1: inverted,
 * the selection's -- or the caret's cell, none selected and caret set)
 */
void nf_cells(struct nf *f, int vis, int caret, char *out, unsigned char *inv);
/* the text's index for a cell (x's): its place, from the first shown */
int nf_cell_index(const struct nf *f, int cell);
/* the cells that differ, now from was: draw(ctx, first, count, inverted)
 * for each run of them alike (all of them, all 0) */
void nf_diff(const char *was, const unsigned char *wasinv, const char *now,
	     const unsigned char *nowinv, int n, int all,
	     void (*draw)(void *ctx, int i, int n, int inv), void *ctx);

#endif
