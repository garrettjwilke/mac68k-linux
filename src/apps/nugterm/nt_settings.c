/*
 * nt_settings.c: NugTerm Settings window (nugsettings.h) with:
 *   - Appearance & Behavior
 *   - Shell & .profile editor (/root/.nugterm_profile)
 *   - Prompt (PS1) Builder with live preview (inspired by bash-prompt-generator)
 *   - Performance / BusyBox RAM cache control (/proc/nugget_text_cache)
 */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "nugterm.h"

#define ST_W	456
#define ST_H	286

enum {
	PG_APPEAR = 0,
	PG_SHELL,
	PG_PROMPT,
	PG_PERF,
	PG_COUNT
};

static const char *const pg_names[PG_COUNT] = {
	"Appearance",
	"Shell & Profile",
	"Prompt (PS1)",
	"Performance",
};

enum {
	H_CHK = 1,
	H_SIZE,
	H_PRESET,
	H_ELEM,
	H_PS1_ADDLIT,
	H_PS1_UNDO,
	H_PS1_CLEAR,
	H_CACHE_CLR,
	H_FIELD,
};

enum {
	CHK_DARK = 1,
	CHK_BOLD,
	CHK_UNDER,
	CHK_BELL,
	CHK_JUMP,
	CHK_USEPROF,
	CHK_CACHE,
};

enum {
	FLD_NONE = 0,
	FLD_STARTDIR,
	FLD_EXTRAPATH,
	FLD_INITCMD,
	FLD_PS1,
	FLD_PS1LIT,
};

struct nt_cfg nt_cfg;

static int st_win = -1;
static struct nug_settings st_ui;
static struct nt_cfg draft;
static char st_msg[64];

/* Editable fields (nugfield.h + nugui.h) */
static struct nf f_dir, f_path, f_init, f_ps1, f_lit;
static char lit_buf[40];
static int focus_fld = FLD_NONE;
static int drag_fld = FLD_NONE;

/* PS1 undo stack (stores previous lengths of draft.ps1) */
#define PS1_UNDO_MAX 24
static short ps1_undo[PS1_UNDO_MAX];
static int ps1_nundo;

/* Field geometry cache for click/drag hit-testing */
struct fbox { short x, y, w, h; };
static struct fbox fb_dir, fb_path, fb_init, fb_ps1, fb_lit;

struct ps1_elem {
	const char *label;
	const char *token;
	short w;
};

static const struct ps1_elem ps1_row1[] = {
	{ "\\u User",  "\\u", 48 },
	{ "\\h Host",  "\\h", 48 },
	{ "\\w Dir",   "\\w", 46 },
	{ "\\W Base",  "\\W", 50 },
	{ "\\t Time",  "\\t", 48 },
	{ "\\$ Sign",  "\\$", 48 },
};

static const struct ps1_elem ps1_row2[] = {
	{ "[",     "[",         20 },
	{ "]",     "]",         20 },
	{ "@",     "@",         22 },
	{ ":",     ":",         20 },
	{ ">",     ">",         20 },
	{ "-",     "-",         20 },
	{ "Spc",   " ",         32 },
	{ "Bold",  "\\e[1m",    38 },
	{ "Inv",   "\\e[7m",    30 },
	{ "Norm",  "\\e[0m",    40 },
};

struct ps1_preset {
	const char *label;
	const char *ps1;
};

static const struct ps1_preset ps1_presets[] = {
	{ "Default",   "mac68k-linux [ \\W ]: " },
	{ "User@Host", "\\u@\\h:\\w\\$ " },
	{ "Time+Dir",  "[\\t] \\W> " },
	{ "Bold",      "\\e[1m\\u@\\h\\e[0m:\\w\\$ " },
	{ "Minimal",   "\\W \\$ " },
};

static void copy_str(char *dst, int cap, const char *src)
{
	int n = 0;
	if (!dst || cap <= 0)
		return;
	if (src) {
		while (src[n] && n < cap - 1) {
			dst[n] = src[n];
			n++;
		}
	}
	dst[n] = 0;
}

static void append_str(char *dst, int cap, const char *src)
{
	int len = (int)strlen(dst);
	int i = 0;
	while (src[i] && len + i < cap - 1) {
		dst[len + i] = src[i];
		i++;
	}
	dst[len + i] = 0;
}

static void write_str(int fd, const char *s)
{
	int n = (int)strlen(s);
	if (n > 0)
		write(fd, s, n);
}

static void write_num(int fd, int v)
{
	char b[16];
	int i = 0, neg = 0;
	if (v < 0) {
		neg = 1;
		v = -v;
	}
	if (v == 0) {
		b[i++] = '0';
	} else {
		char tmp[16];
		int k = 0;
		while (v > 0) {
			tmp[k++] = (char)('0' + (v % 10));
			v /= 10;
		}
		if (neg)
			b[i++] = '-';
		while (k > 0)
			b[i++] = tmp[--k];
	}
	write(fd, b, i);
}

static void ensure_cfg_dir(void)
{
	mkdir("/root/.config", 0755);
	mkdir(NT_CFG_DIR, 0755);
}

void nt_cfg_defaults(struct nt_cfg *c)
{
	memset(c, 0, sizeof(*c));
	c->dark_mode = 1;
	c->show_bold = 1;
	c->under_cursor = 0;
	c->bell_on = 1;
	c->jump_on_key = 1;
	c->def_size = (nug_screen_w > 0 && nug_screen_w < 560) ? 1 : 2;
	c->cache_on_quit = 1;
	c->use_profile = 1;
	copy_str(c->ps1, sizeof(c->ps1), "mac68k-linux [ \\W ]: ");
	copy_str(c->start_dir, sizeof(c->start_dir), "/root");
	c->extra_path[0] = 0;
	c->init_cmd[0] = 0;
}

void nt_cache_apply(int enabled)
{
	int fd = open(NT_CACHE_PROC, O_WRONLY);
	if (fd >= 0) {
		char c = enabled ? '1' : '0';
		write(fd, &c, 1);
		close(fd);
	}
}

void nt_cache_clear(void)
{
	int fd = open(NT_CACHE_PROC, O_WRONLY);
	if (fd >= 0) {
		write(fd, "c", 1);
		close(fd);
	}
}

int nt_cache_status(int *enabled_out, int *kb_out)
{
	char buf[32];
	int fd = open(NT_CACHE_PROC, O_RDONLY), n;
	int en = 0, kb = 0;
	const char *p;

	if (fd < 0)
		return -1;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return -1;
	buf[n] = 0;
	en = (buf[0] == '1') ? 1 : 0;
	p = buf;
	while (*p && *p != ' ')
		p++;
	while (*p == ' ')
		p++;
	while (*p >= '0' && *p <= '9') {
		kb = kb * 10 + (*p - '0');
		p++;
	}
	if (enabled_out) *enabled_out = en;
	if (kb_out) *kb_out = kb;
	return 0;
}

void nt_cfg_load(struct nt_cfg *c)
{
	char buf[1024], *p, *e;
	int fd, n;

	nt_cfg_defaults(c);
	fd = open(NT_CFG_PATH, O_RDONLY);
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
		if (!strncmp(p, "dark=", 5)) c->dark_mode = atoi(p + 5) != 0;
		else if (!strncmp(p, "bold=", 5)) c->show_bold = atoi(p + 5) != 0;
		else if (!strncmp(p, "under=", 6)) c->under_cursor = atoi(p + 6) != 0;
		else if (!strncmp(p, "bell=", 5)) c->bell_on = atoi(p + 5) != 0;
		else if (!strncmp(p, "jump=", 5)) c->jump_on_key = atoi(p + 5) != 0;
		else if (!strncmp(p, "size=", 5)) {
			int s = atoi(p + 5);
			if (s >= 0 && s <= 2) c->def_size = s;
		}
		else if (!strncmp(p, "cache=", 6)) c->cache_on_quit = atoi(p + 6) != 0;
		else if (!strncmp(p, "profile=", 8)) c->use_profile = atoi(p + 8) != 0;
		else if (!strncmp(p, "ps1=", 4)) copy_str(c->ps1, sizeof(c->ps1), p + 4);
		else if (!strncmp(p, "dir=", 4)) copy_str(c->start_dir, sizeof(c->start_dir), p + 4);
		else if (!strncmp(p, "path=", 5)) copy_str(c->extra_path, sizeof(c->extra_path), p + 5);
		else if (!strncmp(p, "init=", 5)) copy_str(c->init_cmd, sizeof(c->init_cmd), p + 5);
	}
}

/* Write a single-quoted shell value safely: ' -> '\'' */
static void write_sh_quoted(int fd, const char *s)
{
	write(fd, "'", 1);
	while (*s) {
		if (*s == '\'')
			write(fd, "'\\''", 4);
		else
			write(fd, s, 1);
		s++;
	}
	write(fd, "'", 1);
}

/* Write a single-quoted PS1 value, converting \e to literal ESC (0x1b) so hush
 * renders bold/inverse without needing $(printf ...) command substitution. */
static void write_ps1_quoted(int fd, const char *s)
{
	write(fd, "'", 1);
	while (*s) {
		if (s[0] == '\\' && s[1] == 'e') {
			char esc = 0x1b;
			write(fd, &esc, 1);
			s += 2;
		} else if (*s == '\'') {
			write(fd, "'\\''", 4);
			s++;
		} else {
			write(fd, s, 1);
			s++;
		}
	}
	write(fd, "'", 1);
}

static void write_profile_file(const struct nt_cfg *c)
{
	int fd;

	if (!c->use_profile) {
		unlink(NT_PROFILE_PATH);
		return;
	}
	fd = open(NT_PROFILE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return;
	write_str(fd, "# Managed by NugTerm Settings\n");
	if (c->ps1[0]) {
		write_str(fd, "export PS1=");
		write_ps1_quoted(fd, c->ps1);
		write_str(fd, "\n");
	}
	if (c->extra_path[0]) {
		write_str(fd, "export PATH=");
		write_sh_quoted(fd, c->extra_path);
		write_str(fd, ":\"$PATH\"\n");
	}
	if (c->start_dir[0] && strcmp(c->start_dir, "/root") != 0) {
		write_str(fd, "[ -d ");
		write_sh_quoted(fd, c->start_dir);
		write_str(fd, " ] && cd ");
		write_sh_quoted(fd, c->start_dir);
		write_str(fd, "\n");
	}
	if (c->init_cmd[0]) {
		write_str(fd, c->init_cmd);
		write_str(fd, "\n");
	}
	close(fd);
}

void nt_cfg_save(const struct nt_cfg *c)
{
	int fd;

	ensure_cfg_dir();
	fd = open(NT_CFG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		write_str(fd, "dark="); write_num(fd, c->dark_mode); write_str(fd, "\n");
		write_str(fd, "bold="); write_num(fd, c->show_bold); write_str(fd, "\n");
		write_str(fd, "under="); write_num(fd, c->under_cursor); write_str(fd, "\n");
		write_str(fd, "bell="); write_num(fd, c->bell_on); write_str(fd, "\n");
		write_str(fd, "jump="); write_num(fd, c->jump_on_key); write_str(fd, "\n");
		write_str(fd, "size="); write_num(fd, c->def_size); write_str(fd, "\n");
		write_str(fd, "cache="); write_num(fd, c->cache_on_quit); write_str(fd, "\n");
		write_str(fd, "profile="); write_num(fd, c->use_profile); write_str(fd, "\n");
		write_str(fd, "ps1="); write_str(fd, c->ps1); write_str(fd, "\n");
		write_str(fd, "dir="); write_str(fd, c->start_dir); write_str(fd, "\n");
		write_str(fd, "path="); write_str(fd, c->extra_path); write_str(fd, "\n");
		write_str(fd, "init="); write_str(fd, c->init_cmd); write_str(fd, "\n");
		close(fd);
	}
	write_profile_file(c);
	nt_cache_apply(c->cache_on_quit);
	fd = open("/tmp/.nugterm_cfg_reload", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0)
		close(fd);
}

/* ---- Live PS1 Preview renderer (renders escapes + bold/inverse in NUG_MONO) ---- */

static void draw_ps1_preview(int win, int x, int y, int w, int h,
			     const char *ps1, int dark, int show_bold)
{
	char out[96];
	unsigned char attr[96];
	int len = 0, cur_a = 0, i = 0;
	int maxc = (w - 10) / NT_FW;
	int bg = dark ? NUG_BLACK : NUG_WHITE;
	int fg_norm = dark ? NUG_CELLS_INVERSE : NUG_CELLS;
	int fg_inv  = dark ? NUG_CELLS : NUG_CELLS_INVERSE;

	if (maxc > (int)sizeof(out) - 1)
		maxc = (int)sizeof(out) - 1;
	if (maxc < 1)
		maxc = 1;

	nug_fill(win, x, y, x + w, y + h, bg);
	nug_frame(win, x, y, x + w, y + h);

	while (ps1[i] && len < maxc) {
		if (ps1[i] == '\\' && ps1[i + 1]) {
			const char *sub = NULL;
			char nxt = ps1[i + 1];
			if (nxt == 'u') sub = "root";
			else if (nxt == 'h' || nxt == 'H') sub = "macplus";
			else if (nxt == 'w') sub = "~/src";
			else if (nxt == 'W') sub = "src";
			else if (nxt == 't') sub = "17:15:02";
			else if (nxt == 'T') sub = "05:15:02";
			else if (nxt == 'A') sub = "17:15";
			else if (nxt == '$') sub = "#";
			else if (nxt == '\\') sub = "\\";
			else if (nxt == 'e' && ps1[i + 2] == '[') {
				int k = i + 3, val = 0;
				while (ps1[k] >= '0' && ps1[k] <= '9') {
					val = val * 10 + (ps1[k] - '0');
					k++;
				}
				if (ps1[k] == 'm') {
					if (val == 0) cur_a = 0;
					else if (val == 1) cur_a |= 2;
					else if (val == 7) cur_a |= 1;
					i = k + 1;
					continue;
				}
			}
			if (sub) {
				while (*sub && len < maxc) {
					out[len] = *sub++;
					attr[len++] = (unsigned char)cur_a;
				}
				i += 2;
				continue;
			}
		}
		out[len] = ps1[i++];
		attr[len++] = (unsigned char)cur_a;
	}
	/* Append sample command text in normal style */
	{
		const char *sample = "ls -la";
		while (*sample && len < maxc) {
			out[len] = *sample++;
			attr[len++] = 0;
		}
	}

	/* Render runs by attribute */
	{
		int ty = y + (h - NT_FH) / 2;
		int c = 0;
		while (c < len) {
			int a = attr[c];
			int start = c;
			int inv = (a & 1) ? 1 : 0;
			int bld = ((a & 2) && show_bold) ? 1 : 0;
			while (c < len && attr[c] == a)
				c++;
			{
				int cell_col = inv ? fg_inv : fg_norm;
				int ink_col = (inv ^ dark) ? NUG_WHITE : NUG_BLACK;
				nug_text(win, x + 5 + start * NT_FW, ty, NUG_MONO,
					 cell_col, out + start, c - start);
				if (bld)
					nug_text(win, x + 6 + start * NT_FW, ty, NUG_MONO,
						 ink_col, out + start, c - start);
			}
		}
	}
}

static void draw_field_box(int id, struct nf *f, struct fbox *box,
			   int lx, int ly, int w, int h)
{
	int ax = st_ui.cx + lx;
	box->x = (short)ax;
	box->y = (short)ly;
	box->w = (short)w;
	box->h = (short)h;
	nug_tbox_draw(st_win, f, ax, ly, w, h, focus_fld == id, 0);
	nug_st_hit_add(&st_ui, ax, ly, ax + w, ly + h, H_FIELD, id);
}

static void settings_draw(void)
{
	int rh, y;

	if (st_win < 0)
		return;
	rh = nug_st_row_h(&st_ui);
	nug_st_begin(&st_ui);
	y = 46;

	if (st_ui.page == PG_APPEAR) {
		static const char *const sz_lbl[3] = { "64 x 18", "76 x 18", "80 x 20" };
		int i, rx;

		nug_st_heading(&st_ui, 0, y, "Display & behavior");
		y += rh;
		nug_st_checkbox(&st_ui, 0, y, draft.dark_mode,
				"White on Black (inverse video)", H_CHK, CHK_DARK);
		y += rh;
		nug_st_checkbox(&st_ui, 0, y, draft.show_bold,
				"Show bold text attributes", H_CHK, CHK_BOLD);
		y += rh;
		nug_st_checkbox(&st_ui, 0, y, draft.under_cursor,
				"Underline cursor (instead of block)", H_CHK, CHK_UNDER);
		y += rh;
		nug_st_checkbox(&st_ui, 0, y, draft.bell_on,
				"Beep on terminal bell", H_CHK, CHK_BELL);
		y += rh;
		nug_st_checkbox(&st_ui, 0, y, draft.jump_on_key,
				"Scroll to bottom on keypress", H_CHK, CHK_JUMP);
		y += rh + 6;
		nug_st_heading(&st_ui, 0, y, "Default window size");
		y += rh;
		rx = 0;
		for (i = 0; i < 3; i++) {
			nug_st_radio(&st_ui, rx, y, draft.def_size == i,
				     sz_lbl[i], H_SIZE, i);
			rx += 96;
		}
	} else if (st_ui.page == PG_SHELL) {
		nug_st_checkbox(&st_ui, 0, y, draft.use_profile,
				"Apply profile settings in new shells", H_CHK, CHK_USEPROF);
		y += rh + 4;

		nug_st_heading(&st_ui, 0, y, "Startup directory");
		y += 15;
		draw_field_box(FLD_STARTDIR, &f_dir, &fb_dir, 0, y, st_ui.cw, 20);
		y += 28;

		nug_st_heading(&st_ui, 0, y, "Extra PATH directory (prepended)");
		y += 15;
		draw_field_box(FLD_EXTRAPATH, &f_path, &fb_path, 0, y, st_ui.cw, 20);
		y += 28;

		nug_st_heading(&st_ui, 0, y, "Alias or startup command");
		y += 15;
		draw_field_box(FLD_INITCMD, &f_init, &fb_init, 0, y, st_ui.cw, 20);
		y += 26;

		nug_st_text(&st_ui, 0, y, "Saved to /root/.nugterm_profile (new tabs).");
	} else if (st_ui.page == PG_PROMPT) {
		int i, bx;

		/* Presets */
		nug_st_text(&st_ui, 0, y + 2, "Presets:");
		bx = 50;
		for (i = 0; i < (int)(sizeof(ps1_presets) / sizeof(ps1_presets[0])); i++) {
			int bw = (i == 1) ? 62 : 48;
			nug_st_button(&st_ui, bx, y, bw, 17, ps1_presets[i].label, H_PRESET, i);
			bx += bw + 4;
		}
		y += 23;

		/* Prompt element palette (2 rows) */
		nug_st_heading(&st_ui, 0, y, "Click elements to append:");
		y += 15;
		bx = 0;
		for (i = 0; i < (int)(sizeof(ps1_row1) / sizeof(ps1_row1[0])); i++) {
			nug_st_button(&st_ui, bx, y, ps1_row1[i].w, 17,
				      ps1_row1[i].label, H_ELEM, i);
			bx += ps1_row1[i].w + 3;
		}
		y += 21;
		bx = 0;
		for (i = 0; i < (int)(sizeof(ps1_row2) / sizeof(ps1_row2[0])); i++) {
			nug_st_button(&st_ui, bx, y, ps1_row2[i].w, 17,
				      ps1_row2[i].label, H_ELEM, 100 + i);
			bx += ps1_row2[i].w + 3;
		}
		y += 22;

		/* Literal text + Undo / Clear */
		nug_st_text(&st_ui, 0, y + 3, "Text:");
		draw_field_box(FLD_PS1LIT, &f_lit, &fb_lit, 36, y, 112, 19);
		nug_st_button(&st_ui, 152, y, 42, 19, "Add", H_PS1_ADDLIT, 0);
		nug_st_button(&st_ui, 200, y, 46, 19, "Undo", H_PS1_UNDO, 0);
		nug_st_button(&st_ui, 250, y, 46, 19, "Clear", H_PS1_CLEAR, 0);
		y += 25;

		/* Editable PS1 value */
		nug_st_text(&st_ui, 0, y + 3, "PS1:");
		draw_field_box(FLD_PS1, &f_ps1, &fb_ps1, 32, y, st_ui.cw - 32, 19);
		y += 24;

		/* Live preview */
		nug_st_heading(&st_ui, 0, y, "Preview:");
		y += 14;
		draw_ps1_preview(st_win, st_ui.cx, y, st_ui.cw, 24,
				 draft.ps1, draft.dark_mode, draft.show_bold);
	} else if (st_ui.page == PG_PERF) {
		int en = 0, kb = 0;
		char stat_line[64];

		nug_st_heading(&st_ui, 0, y, "BusyBox RAM Cache");
		y += rh;
		nug_st_checkbox(&st_ui, 0, y, draft.cache_on_quit,
				"Keep BusyBox cached in RAM on quit", H_CHK, CHK_CACHE);
		y += rh + 4;
		nug_st_text(&st_ui, 0, y, "Reopening NugTerm is near-instant (< 0.1 s).");
		y += 15;
		nug_st_text(&st_ui, 0, y, "Automatically freed if another app needs RAM.");
		y += 15;
		nug_st_text(&st_ui, 0, y, "Disable to release BusyBox RAM immediately on quit.");
		y += rh + 8;

		copy_str(stat_line, sizeof(stat_line), "Status: ");
		if (nt_cache_status(&en, &kb) == 0) {
			char nbuf[16];
			int k = 0, v = kb;
			append_str(stat_line, sizeof(stat_line), en ? "Enabled (" : "Disabled (");
			if (v == 0) {
				nbuf[k++] = '0';
			} else {
				char tmp[16];
				int t = 0;
				while (v > 0) { tmp[t++] = (char)('0' + (v % 10)); v /= 10; }
				while (t > 0) nbuf[k++] = tmp[--t];
			}
			nbuf[k] = 0;
			append_str(stat_line, sizeof(stat_line), nbuf);
			append_str(stat_line, sizeof(stat_line), " KB cached)");
		} else {
			append_str(stat_line, sizeof(stat_line), "Not supported by kernel");
		}
		nug_st_text(&st_ui, 0, y, stat_line);
		y += rh + 4;
		nug_st_button(&st_ui, 0, y, 128, NUG_ST_ACT_H,
			      "Clear Cache Now", H_CACHE_CLR, 0);
		if (st_msg[0])
			nug_st_text(&st_ui, 138, y + 4, st_msg);
	}

	nug_st_end(&st_ui);
}

static struct nf *active_nf(void)
{
	switch (focus_fld) {
	case FLD_STARTDIR:  return &f_dir;
	case FLD_EXTRAPATH: return &f_path;
	case FLD_INITCMD:   return &f_init;
	case FLD_PS1:       return &f_ps1;
	case FLD_PS1LIT:    return &f_lit;
	default:            return NULL;
	}
}

static struct fbox *field_box_for(int id)
{
	switch (id) {
	case FLD_STARTDIR:  return &fb_dir;
	case FLD_EXTRAPATH: return &fb_path;
	case FLD_INITCMD:   return &fb_init;
	case FLD_PS1:       return &fb_ps1;
	case FLD_PS1LIT:    return &fb_lit;
	default:            return NULL;
	}
}

static void ps1_push_undo(void)
{
	if (ps1_nundo < PS1_UNDO_MAX)
		ps1_undo[ps1_nundo++] = (short)strlen(draft.ps1);
}

static void ps1_append_token(const char *tok)
{
	ps1_push_undo();
	append_str(draft.ps1, sizeof(draft.ps1), tok);
	nf_set(&f_ps1, draft.ps1);
}

void nt_settings_open(void)
{
	if (st_win >= 0) {
		settings_draw();
		return;
	}
	draft = nt_cfg;
	st_msg[0] = 0;
	lit_buf[0] = 0;
	ps1_nundo = 0;
	focus_fld = FLD_NONE;
	drag_fld = FLD_NONE;

	nf_init(&f_dir, draft.start_dir, sizeof(draft.start_dir));
	nf_init(&f_path, draft.extra_path, sizeof(draft.extra_path));
	nf_init(&f_init, draft.init_cmd, sizeof(draft.init_cmd));
	nf_init(&f_ps1, draft.ps1, sizeof(draft.ps1));
	nf_init(&f_lit, lit_buf, sizeof(lit_buf));

	st_win = nug_window(ST_W, ST_H, NUG_REDRAWS, "NugTerm Settings");
	if (st_win < 0)
		return;
	nug_st_init(&st_ui, st_win, ST_W, ST_H, pg_names, PG_COUNT);
	settings_draw();
}

int nt_settings_win(void)
{
	return st_win;
}

void nt_settings_close(void)
{
	if (st_win >= 0) {
		nug_close(st_win);
		st_win = -1;
	}
	focus_fld = drag_fld = FLD_NONE;
}

int nt_settings_event(const struct nug_event *e)
{
	int hk = 0, hv = 0, r;

	if (st_win < 0 || e->win != st_win)
		return 0;

	if (e->type == NUG_CLOSED) {
		st_win = -1;
		focus_fld = drag_fld = FLD_NONE;
		return 0;
	}
	if (e->type == NUG_EXPOSE) {
		settings_draw();
		return 0;
	}
	if (e->type == NUG_UP) {
		drag_fld = FLD_NONE;
		return 0;
	}
	if (e->type == NUG_DRAG && drag_fld != FLD_NONE) {
		struct nf *f = active_nf();
		struct fbox *b = field_box_for(drag_fld);
		if (f && b) {
			int idx = nug_tbox_index(f, e->x - (b->x + 4), 0);
			if (nf_drag(f, idx))
				settings_draw();
		}
		return 0;
	}
	if (e->type == NUG_KEY) {
		struct nf *f = active_nf();
		if (f) {
			int used = 0;
			int chg = nf_key(f, e->key, e->n, &used);
			if (used) {
				if (chg)
					settings_draw();
				return 0;
			}
		}
		r = nug_st_key(&st_ui, e->key, e->n);
		if (r == NUG_ST_CANCEL) {
			nt_settings_close();
			return 0;
		}
		if (r == NUG_ST_OK) {
			nt_cfg = draft;
			nt_cfg_save(&nt_cfg);
			nt_settings_close();
			return 1;
		}
		return 0;
	}
	if (e->type == NUG_DOWN) {
		r = nug_st_click(&st_ui, e->x, e->y, &hk, &hv);
		if (r == NUG_ST_CANCEL) {
			nt_settings_close();
			return 0;
		}
		if (r == NUG_ST_OK) {
			nt_cfg = draft;
			nt_cfg_save(&nt_cfg);
			nt_settings_close();
			return 1;
		}
		if (r == NUG_ST_PAGE) {
			focus_fld = FLD_NONE;
			st_msg[0] = 0;
			settings_draw();
			return 0;
		}
		if (r == NUG_ST_HIT) {
			if (hk == H_FIELD) {
				struct fbox *b = field_box_for(hv);
				struct nf *f;
				focus_fld = hv;
				drag_fld = hv;
				f = active_nf();
				if (f && b) {
					int idx = nug_tbox_index(f, e->x - (b->x + 4), 0);
					nf_down(f, idx, e->clicks > 0 ? e->clicks : 1);
				}
				settings_draw();
				return 0;
			}
			focus_fld = FLD_NONE;
			if (hk == H_CHK) {
				if (hv == CHK_DARK) draft.dark_mode = !draft.dark_mode;
				else if (hv == CHK_BOLD) draft.show_bold = !draft.show_bold;
				else if (hv == CHK_UNDER) draft.under_cursor = !draft.under_cursor;
				else if (hv == CHK_BELL) draft.bell_on = !draft.bell_on;
				else if (hv == CHK_JUMP) draft.jump_on_key = !draft.jump_on_key;
				else if (hv == CHK_USEPROF) draft.use_profile = !draft.use_profile;
				else if (hv == CHK_CACHE) draft.cache_on_quit = !draft.cache_on_quit;
			} else if (hk == H_SIZE) {
				draft.def_size = hv;
			} else if (hk == H_PRESET) {
				if (hv >= 0 && hv < (int)(sizeof(ps1_presets) / sizeof(ps1_presets[0]))) {
					ps1_push_undo();
					copy_str(draft.ps1, sizeof(draft.ps1), ps1_presets[hv].ps1);
					nf_set(&f_ps1, draft.ps1);
				}
			} else if (hk == H_ELEM) {
				if (hv >= 0 && hv < (int)(sizeof(ps1_row1) / sizeof(ps1_row1[0])))
					ps1_append_token(ps1_row1[hv].token);
				else if (hv >= 100 && hv - 100 < (int)(sizeof(ps1_row2) / sizeof(ps1_row2[0])))
					ps1_append_token(ps1_row2[hv - 100].token);
			} else if (hk == H_PS1_ADDLIT) {
				if (lit_buf[0]) {
					ps1_append_token(lit_buf);
					lit_buf[0] = 0;
					nf_set(&f_lit, "");
				}
			} else if (hk == H_PS1_UNDO) {
				if (ps1_nundo > 0) {
					int prev = ps1_undo[--ps1_nundo];
					if (prev >= 0 && prev < (int)sizeof(draft.ps1)) {
						draft.ps1[prev] = 0;
						nf_set(&f_ps1, draft.ps1);
					}
				}
			} else if (hk == H_PS1_CLEAR) {
				ps1_push_undo();
				draft.ps1[0] = 0;
				nf_set(&f_ps1, "");
			} else if (hk == H_CACHE_CLR) {
				nt_cache_clear();
				copy_str(st_msg, sizeof(st_msg), "Cache cleared.");
			}
			settings_draw();
		} else {
			if (focus_fld != FLD_NONE) {
				focus_fld = FLD_NONE;
				settings_draw();
			}
		}
	}
	return 0;
}
