/*
 * App Manager: show/hide apps in the Apps menu and rebuild /apps/.apps.idx.
 * Standalone NugDesk SDK app (nugapp.h).
 */
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "nugapp.h"

#define AM_W	280
#define AM_H	260
#define ROW_H	18
#define LIST_Y	28
#define LIST_H	(AM_H - 68)
#define MAX_A	64

struct ent {
	char rel[48];
	int hidden;
};

static int win;
static struct ent items[MAX_A];
static int nitems, scroll_top;
static char status[48] = "Click an app to show/hide it.";

static int cmp_ent(const void *a, const void *b)
{
	return strcmp(((const struct ent *)a)->rel, ((const struct ent *)b)->rel);
}

static void scan_dir(const char *dir, const char *pfx)
{
	DIR *d = opendir(dir);
	struct dirent *de;

	if (!d)
		return;
	while ((de = readdir(d)) && nitems < MAX_A) {
		char full[96];
		struct stat st;
		if (de->d_name[0] == '.')
			continue;
		strcpy(full, dir);
		strcat(full, "/");
		strcat(full, de->d_name);
		if (stat(full, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			if (!pfx[0])
				scan_dir(full, de->d_name);
		} else if (S_ISREG(st.st_mode)) {
			char *r = items[nitems].rel;
			r[0] = 0;
			if (pfx[0]) {
				strncat(r, pfx, 20);
				strcat(r, "/");
			}
			strncat(r, de->d_name, 47 - strlen(r));
			items[nitems].hidden = 0;
			nitems++;
		}
	}
	closedir(d);
}

static void load_hidden(void)
{
	char buf[1024], *l, *e;
	int fd = open("/root/.config/nugdesk/hidden_apps", O_RDONLY), n, i;

	if (fd < 0)
		return;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return;
	buf[n] = 0;
	for (l = buf; *l; l = e) {
		e = l + strcspn(l, "\r\n");
		if (*e) *e++ = 0;
		for (i = 0; i < nitems; i++)
			if (!strcmp(items[i].rel, l))
				items[i].hidden = 1;
	}
}

static void save_all(void)
{
	int i, fd;

	mkdir("/root/.config", 0755);
	mkdir("/root/.config/nugdesk", 0755);
	fd = open("/root/.config/nugdesk/hidden_apps", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		for (i = 0; i < nitems; i++) {
			if (items[i].hidden) {
				write(fd, items[i].rel, strlen(items[i].rel));
				write(fd, "\n", 1);
			}
		}
		close(fd);
	}
	fd = open("/apps/.apps.idx", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		for (i = 0; i < nitems; i++) {
			if (!items[i].hidden) {
				write(fd, items[i].rel, strlen(items[i].rel));
				write(fd, "\n", 1);
			}
		}
		close(fd);
	}
	nug_reload(NUG_RELOAD_APPS);
	strcpy(status, "Saved and refreshed Apps menu.");
}

static void draw(void)
{
	int vis = LIST_H / ROW_H, i;

	nug_fill(win, 0, 0, AM_W, AM_H, NUG_WHITE);
	nug_text(win, 10, 8, NUG_SYSTEM, NUG_TEXT_BLACK, "Applications & Games (/apps):", 29);
	nug_frame(win, 10, LIST_Y, AM_W - 10, LIST_Y + LIST_H);
	for (i = 0; i < vis && scroll_top + i < nitems; i++) {
		int idx = scroll_top + i;
		int y = LIST_Y + 2 + i * ROW_H;
		nug_frame(win, 16, y + 3, 26, y + 13);
		if (!items[idx].hidden)
			nug_fill(win, 18, y + 5, 24, y + 11, NUG_BLACK);
		nug_text(win, 32, y + 2, NUG_SYSTEM, NUG_TEXT_BLACK, items[idx].rel, strlen(items[idx].rel));
	}
	nug_text(win, 10, AM_H - 34, NUG_SYSTEM, NUG_TEXT_BLACK, status, strlen(status));
	/* Up / Down / Save buttons */
	nug_frame(win, 10, AM_H - 22, 54, AM_H - 4);
	nug_text(win, 22, AM_H - 19, NUG_SYSTEM, NUG_TEXT_BLACK, "Up", 2);
	nug_frame(win, 60, AM_H - 22, 114, AM_H - 4);
	nug_text(win, 70, AM_H - 19, NUG_SYSTEM, NUG_TEXT_BLACK, "Down", 4);
	nug_frame(win, AM_W - 86, AM_H - 22, AM_W - 10, AM_H - 4);
	nug_text(win, AM_W - 64, AM_H - 19, NUG_SYSTEM, NUG_TEXT_BLACK, "Save", 4);
	nug_show();
}

int main(void)
{
	struct nug_event e;
	int vis = LIST_H / ROW_H;

	if (nug_init() < 0)
		return 1;
	scan_dir("/apps", "");
	if (nitems > 1)
		qsort(items, nitems, sizeof(items[0]), cmp_ent);
	load_hidden();
	nug_about("App Manager\nShow or hide apps in NugDesk's menu.");
	win = nug_window(AM_W, AM_H, NUG_REDRAWS, "App Manager");
	if (win < 0)
		return 1;
	draw();

	for (;;) {
		if (nug_event(&e, -1) < 0)
			break;
		if (e.type == NUG_CLOSED)
			break;
		if (e.type == NUG_EXPOSE) {
			draw();
		} else if (e.type == NUG_DOWN) {
			if (e.y >= LIST_Y && e.y < LIST_Y + LIST_H) {
				int idx = scroll_top + (e.y - LIST_Y - 2) / ROW_H;
				if (idx >= 0 && idx < nitems) {
					items[idx].hidden = !items[idx].hidden;
					draw();
				}
			} else if (e.y >= AM_H - 22 && e.y <= AM_H - 4) {
				if (e.x >= 10 && e.x <= 54 && scroll_top > 0) {
					scroll_top -= vis / 2;
					if (scroll_top < 0) scroll_top = 0;
					draw();
				} else if (e.x >= 60 && e.x <= 114 && scroll_top + vis < nitems) {
					scroll_top += vis / 2;
					draw();
				} else if (e.x >= AM_W - 86 && e.x <= AM_W - 10) {
					save_all();
					draw();
				}
			}
		} else if (e.type == NUG_KEY) {
			if (e.n == 1 && (e.key[0] == '\r' || e.key[0] == '\n')) {
				save_all();
				draw();
			}
		}
	}
	return 0;
}
