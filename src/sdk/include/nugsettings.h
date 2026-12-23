/*
 * nugsettings.h: shared sidebar-organized Settings window API for NugDesk apps.
 *
 * Matches the classic Macintosh System Settings layout (left category sidebar,
 * vertical divider, bold page title + rule, checkboxes, radios, action buttons,
 * Cancel and double-bordered OK buttons).
 */
#ifndef NUGSETTINGS_H
#define NUGSETTINGS_H

#define NUG_ST_W		440
#define NUG_ST_H		260
#define NUG_ST_SIDE_W		126
#define NUG_ST_ITEM_Y0		12
#define NUG_ST_ITEM_H		20
#define NUG_ST_CX		140
#define NUG_ST_BTN_W		72
#define NUG_ST_BTN_H		20
#define NUG_ST_ACT_W		112
#define NUG_ST_ACT_H		20
#define NUG_ST_MAX_HITS		48

/* Return codes from nug_st_click() / nug_st_key() */
enum {
	NUG_ST_NONE = 0,
	NUG_ST_CANCEL,
	NUG_ST_OK,
	NUG_ST_PAGE,		/* st->page changed to the clicked sidebar category */
	NUG_ST_HIT,		/* recorded control hit (*kind_out, *val_out) */
};

struct nug_st_hit {
	short x0, y0, x1, y1;
	short kind, val;
};

struct nug_settings {
	int win;
	int w, h;
	int side_w;		/* sidebar width (default NUG_ST_SIDE_W) */
	int cx;			/* content origin x (default side_w + 14) */
	int cw;			/* content width (w - cx - 12) */
	int btn_y;		/* bottom button row y (h - 34) */
	int ok_x, cancel_x;
	int font_h;
	int page;
	int npages;
	const char *const *page_names;
	struct nug_st_hit hits[NUG_ST_MAX_HITS];
	int nhits;
};

void nug_st_init(struct nug_settings *st, int win, int w, int h,
		 const char *const *page_names, int npages);

/* Begin/end a full redraw of the settings window.
 * nug_st_begin() clears hits, fills white, draws the left category sidebar +
 * divider + bold page heading + horizontal rule, and records sidebar hits.
 * nug_st_end() draws Cancel & OK buttons and calls nug_show(). */
void nug_st_begin(struct nug_settings *st);
void nug_st_end(struct nug_settings *st);

/* Standard widgets (lx is relative to st->cx; ly is window y). */
int  nug_st_row_h(const struct nug_settings *st);
void nug_st_heading(struct nug_settings *st, int lx, int ly, const char *label);
void nug_st_rule(struct nug_settings *st, int lx, int ly, int w);
void nug_st_text(struct nug_settings *st, int lx, int ly, const char *text);
void nug_st_checkbox(struct nug_settings *st, int lx, int ly, int on,
		     const char *label, int kind, int val);
void nug_st_radio(struct nug_settings *st, int lx, int ly, int on,
		  const char *label, int kind, int val);
void nug_st_button(struct nug_settings *st, int lx, int ly, int w, int h,
		   const char *label, int kind, int val);

/* Record a custom hit rectangle in window coordinates. */
void nug_st_hit_add(struct nug_settings *st, int x0, int y0, int x1, int y1,
		    int kind, int val);

/* Handle a NUG_DOWN click or NUG_KEY press in the settings window. */
int nug_st_click(struct nug_settings *st, int x, int y, int *kind_out, int *val_out);
int nug_st_key(struct nug_settings *st, const char *key, int n);

#endif
