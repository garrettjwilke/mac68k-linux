/*
 * File Browser: multi-window Unix file manager for Nugget Linux.
 * Standalone NugDesk SDK app (nugapp.h).
 * Supports sidebar places (/root, /apps, /tmp, /), list/sort views, File/Edit/View
 * menus, right-click context menu, copy/cut/paste/delete/new folder, and launching
 * apps or opening documents via nug_launch / nug_launch_arg.
 */
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "nugapp.h"

#define FB_W	360
#define FB_H	230
#define SIDE_W	72
#define HDR_H	20
#define ROW_H	16
#define MAX_ENT	128

enum {
	M_NEWWIN = 1, M_NEWDIR, M_UP, M_DELETE, M_REFRESH,
	M_SORT_NAME, M_SORT_SIZE,
	CTX_OPEN = 50, CTX_COPY, CTX_CUT, CTX_PASTE, CTX_DELETE, CTX_NEWDIR,
};

struct fentry {
	char name[48];
	unsigned long size;
	unsigned char is_dir;
	unsigned char is_exec;
};

static const struct { const char *label; const char *path; } places[] = {
	{ "Home", "/root" },
	{ "Apps", "/apps" },
	{ "Temp", "/tmp" },
	{ "Root", "/" },
};

static int win;
static int win_w = FB_W, win_h = FB_H;
static char cur_dir[160] = "/root";
static struct fentry *ents;
static int nents, sel_idx = -1, scroll_top = 0, sort_by_size = 0;

/* Shared file clipboard */
static char clip_path[200];
static int clip_cut = 0;

static int cmp_entry(const void *a, const void *b)
{
	const struct fentry *ea = a, *eb = b;
	if (ea->is_dir != eb->is_dir)
		return eb->is_dir - ea->is_dir;
	if (sort_by_size && !ea->is_dir && ea->size != eb->size)
		return ea->size < eb->size ? 1 : -1;
	return strcmp(ea->name, eb->name);
}

static void load_dir(void)
{
	DIR *d = opendir(cur_dir);
	struct dirent *de;

	nents = 0;
	sel_idx = -1;
	scroll_top = 0;
	if (!d || !ents) {
		if (d) closedir(d);
		return;
	}
	while ((de = readdir(d)) && nents < MAX_ENT) {
		char full[220];
		struct stat st;
		if (de->d_name[0] == '.')
			continue;
		strcpy(full, cur_dir);
		if (full[strlen(full) - 1] != '/')
			strcat(full, "/");
		strncat(full, de->d_name, sizeof(full) - strlen(full) - 1);
		if (stat(full, &st) != 0)
			continue;
		strncpy(ents[nents].name, de->d_name, 47);
		ents[nents].name[47] = 0;
		ents[nents].size = (unsigned long)st.st_size;
		ents[nents].is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
		ents[nents].is_exec = (!ents[nents].is_dir && (st.st_mode & 0111)) ? 1 : 0;
		nents++;
	}
	closedir(d);
	if (nents > 1)
		qsort(ents, nents, sizeof(ents[0]), cmp_entry);
	nug_title(win, cur_dir);
}

static void full_path_of(int idx, char *out, int cap)
{
	out[0] = 0;
	strncat(out, cur_dir, cap - 1);
	if (out[0] && out[strlen(out) - 1] != '/')
		strncat(out, "/", cap - strlen(out) - 1);
	strncat(out, ents[idx].name, cap - strlen(out) - 1);
}

static void fmt_size(char *out, unsigned long sz)
{
	char t[16];
	int n = 0;
	if (sz >= 1024) {
		sz /= 1024;
		do { t[n++] = '0' + (sz % 10); sz /= 10; } while (sz);
		while (n--) *out++ = t[n];
		*out++ = 'K';
	} else {
		do { t[n++] = '0' + (sz % 10); sz /= 10; } while (sz);
		while (n--) *out++ = t[n];
		*out++ = 'B';
	}
	*out = 0;
}

static void draw(void)
{
	int i, vis = (win_h - HDR_H - 4) / ROW_H;

	nug_fill(win, 0, 0, win_w, win_h, NUG_WHITE);
	/* Header bar */
	nug_fill(win, 0, 0, win_w, HDR_H, NUG_WHITE);
	nug_fill(win, 0, HDR_H - 1, win_w, HDR_H, NUG_BLACK);
	nug_frame(win, 4, 2, 34, HDR_H - 3);
	nug_text(win, 11, 4, NUG_SYSTEM, NUG_TEXT_BLACK, "Up", 2);
	nug_text(win, 42, 4, NUG_SYSTEM, NUG_TEXT_BLACK, cur_dir, strlen(cur_dir));

	/* Sidebar */
	nug_fill(win, SIDE_W, HDR_H, SIDE_W + 1, win_h, NUG_BLACK);
	for (i = 0; i < 4; i++) {
		int y = HDR_H + 6 + i * 20;
		int active = !strcmp(cur_dir, places[i].path);
		if (active) {
			nug_fill(win, 4, y - 2, SIDE_W - 4, y + 14, NUG_BLACK);
			nug_text(win, 10, y, NUG_SYSTEM, NUG_TEXT_WHITE, places[i].label, strlen(places[i].label));
		} else {
			nug_text(win, 10, y, NUG_SYSTEM, NUG_TEXT_BLACK, places[i].label, strlen(places[i].label));
		}
	}

	/* File list */
	for (i = 0; i < vis && scroll_top + i < nents; i++) {
		int idx = scroll_top + i;
		int y = HDR_H + 3 + i * ROW_H;
		int sel = (idx == sel_idx);
		int tc = sel ? NUG_TEXT_WHITE : NUG_TEXT_BLACK;
		char sz[16];

		if (sel)
			nug_fill(win, SIDE_W + 2, y, win_w - 2, y + ROW_H, NUG_BLACK);
		nug_text(win, SIDE_W + 8, y + 2, NUG_SYSTEM, tc,
			 ents[idx].is_dir ? "[D]" : "   ", 3);
		nug_text(win, SIDE_W + 32, y + 2, NUG_SYSTEM, tc,
			 ents[idx].name, strlen(ents[idx].name));
		if (!ents[idx].is_dir) {
			fmt_size(sz, ents[idx].size);
			nug_text(win, win_w - 48, y + 2, NUG_SYSTEM, tc, sz, strlen(sz));
		}
	}
	nug_show();
}

static void go_up(void)
{
	char *sl;
	if (!strcmp(cur_dir, "/"))
		return;
	sl = strrchr(cur_dir, '/');
	if (!sl || sl == cur_dir)
		strcpy(cur_dir, "/");
	else
		*sl = 0;
	load_dir();
	draw();
}

static void open_entry(int idx)
{
	char full[220];
	int l;

	if (idx < 0 || idx >= nents)
		return;
	full_path_of(idx, full, sizeof(full));
	if (ents[idx].is_dir) {
		strncpy(cur_dir, full, sizeof(cur_dir) - 1);
		cur_dir[sizeof(cur_dir) - 1] = 0;
		load_dir();
		draw();
		return;
	}
	l = strlen(full);
	if (l > 5 && !strcmp(full + l - 5, ".epub")) {
		nug_launch_arg("NugBook", full);
	} else if (ents[idx].is_exec || !strncmp(cur_dir, "/apps", 5)) {
		nug_launch(full);
	} else {
		nug_launch_arg("NugEdit", full);
	}
}

static void do_new_folder(void)
{
	char path[220];
	int i;
	for (i = 1; i < 100; i++) {
		char nbuf[8];
		int n = 0, v = i;
		strcpy(path, cur_dir);
		if (path[strlen(path) - 1] != '/') strcat(path, "/");
		strcat(path, "Untitled");
		if (i > 1) {
			strcat(path, "_");
			do { nbuf[n++] = '0' + (v % 10); v /= 10; } while (v);
			while (n--) {
				char c[2] = { nbuf[n], 0 };
				strcat(path, c);
			}
		}
		if (mkdir(path, 0755) == 0)
			break;
	}
	load_dir();
	draw();
}

static void do_delete(void)
{
	char full[220];
	if (sel_idx < 0 || sel_idx >= nents)
		return;
	full_path_of(sel_idx, full, sizeof(full));
	if (ents[sel_idx].is_dir)
		rmdir(full);
	else
		unlink(full);
	load_dir();
	draw();
}

static void do_paste(void)
{
	const char *base;
	char dst[220], buf[1024];
	int in, out, n;

	if (!clip_path[0])
		return;
	base = strrchr(clip_path, '/');
	base = base ? base + 1 : clip_path;
	strcpy(dst, cur_dir);
	if (dst[strlen(dst) - 1] != '/') strcat(dst, "/");
	strncat(dst, base, sizeof(dst) - strlen(dst) - 1);
	if (!strcmp(clip_path, dst))
		return;
	if (clip_cut && rename(clip_path, dst) == 0) {
		clip_path[0] = 0;
		load_dir();
		draw();
		return;
	}
	in = open(clip_path, O_RDONLY);
	if (in < 0) return;
	out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (out >= 0) {
		while ((n = read(in, buf, sizeof(buf))) > 0)
			write(out, buf, n);
		close(out);
		if (clip_cut) {
			unlink(clip_path);
			clip_path[0] = 0;
		}
	}
	close(in);
	load_dir();
	draw();
}

int main(int argc, char **argv)
{
	int mview;
	struct nug_event e;

	if (argc > 1 && argv[1] && argv[1][0]) {
		strncpy(cur_dir, argv[1], sizeof(cur_dir) - 1);
		cur_dir[sizeof(cur_dir) - 1] = 0;
	}
	if (nug_init() < 0)
		return 1;
	ents = calloc(MAX_ENT, sizeof(*ents));
	if (!ents)
		return 1;

	nug_about("File Browser\nUnix file manager for Nugget Linux.");
	nug_item(NUG_FILE, "New Window", M_NEWWIN, 'N');
	nug_item(NUG_FILE, "New Folder", M_NEWDIR, 0);
	nug_item(NUG_FILE, "Parent Folder", M_UP, 0);
	nug_item(NUG_FILE, "-", 0, 0);
	nug_item(NUG_FILE, "Delete", M_DELETE, 0);
	nug_item_enable(NUG_MCUT, 1);
	nug_item_enable(NUG_MCOPY, 1);
	nug_item_enable(NUG_MPASTE, 1);
	mview = nug_menu("View");
	nug_item(mview, "Sort by Name", M_SORT_NAME, 0);
	nug_item(mview, "Sort by Size", M_SORT_SIZE, 0);
	nug_item(mview, "-", 0, 0);
	nug_item(mview, "Refresh", M_REFRESH, 'R');
	nug_item_check(M_SORT_NAME, 1);

	win = nug_window(win_w, win_h, NUG_GROW | NUG_REDRAWS | NUG_MULTI, cur_dir);
	if (win < 0)
		return 1;
	nug_min_size(win, 220, 140);
	load_dir();
	draw();

	for (;;) {
		if (nug_event(&e, -1) < 0)
			break;
		if (e.type == NUG_CLOSED)
			break;
		if (e.type == NUG_EXPOSE) {
			draw();
		} else if (e.type == NUG_SIZE) {
			win_w = e.x;
			win_h = e.y;
			draw();
		} else if (e.type == NUG_DOWN) {
			if (e.y < HDR_H && e.x >= 4 && e.x <= 34) {
				go_up();
			} else if (e.y >= HDR_H && e.x < SIDE_W) {
				int p = (e.y - HDR_H - 4) / 20;
				if (p >= 0 && p < 4) {
					strcpy(cur_dir, places[p].path);
					load_dir();
					draw();
				}
			} else if (e.y >= HDR_H && e.x > SIDE_W) {
				int idx = scroll_top + (e.y - HDR_H - 3) / ROW_H;
				if (idx >= 0 && idx < nents) {
					sel_idx = idx;
					if (e.clicks >= 2)
						open_entry(idx);
					else
						draw();
				} else {
					sel_idx = -1;
					draw();
				}
			}
		} else if (e.type == NUG_CONTEXT) {
			nug_context_clear();
			if (sel_idx >= 0) {
				nug_context_item("Open", CTX_OPEN);
				nug_context_item("-", 0);
				nug_context_item("Copy", CTX_COPY);
				nug_context_item("Cut", CTX_CUT);
				nug_context_item("Delete", CTX_DELETE);
				nug_context_item("-", 0);
			}
			if (clip_path[0])
				nug_context_item("Paste", CTX_PASTE);
			nug_context_item("New Folder", CTX_NEWDIR);
			nug_context_show();
		} else if (e.type == NUG_KEY) {
			if (e.n == 1 && (e.key[0] == '\r' || e.key[0] == '\n')) {
				open_entry(sel_idx);
			} else if (e.n == 1 && (e.key[0] == 8 || e.key[0] == 127)) {
				go_up();
			} else if (e.n == 3 && e.key[0] == 0x1b && e.key[1] == '[') {
				if (e.key[2] == 'A' && sel_idx > 0) { sel_idx--; draw(); }
				else if (e.key[2] == 'B' && sel_idx + 1 < nents) { sel_idx++; draw(); }
			}
		} else if (e.type == NUG_MENU) {
			switch (e.x) {
			case M_NEWWIN: nug_launch_arg("File Browser", cur_dir); break;
			case M_NEWDIR: case CTX_NEWDIR: do_new_folder(); break;
			case M_UP: go_up(); break;
			case M_DELETE: case CTX_DELETE: do_delete(); break;
			case M_REFRESH: load_dir(); draw(); break;
			case CTX_OPEN: open_entry(sel_idx); break;
			case NUG_MCOPY: case CTX_COPY:
				if (sel_idx >= 0) { full_path_of(sel_idx, clip_path, sizeof(clip_path)); clip_cut = 0; }
				break;
			case NUG_MCUT: case CTX_CUT:
				if (sel_idx >= 0) { full_path_of(sel_idx, clip_path, sizeof(clip_path)); clip_cut = 1; }
				break;
			case NUG_MPASTE: case CTX_PASTE: do_paste(); break;
			case M_SORT_NAME:
				sort_by_size = 0;
				nug_item_check(M_SORT_NAME, 1); nug_item_check(M_SORT_SIZE, 0);
				load_dir(); draw();
				break;
			case M_SORT_SIZE:
				sort_by_size = 1;
				nug_item_check(M_SORT_NAME, 0); nug_item_check(M_SORT_SIZE, 1);
				load_dir(); draw();
				break;
			}
		}
	}
	return 0;
}
