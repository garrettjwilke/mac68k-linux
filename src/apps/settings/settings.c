/*
 * Settings: tabbed System Settings (Date & Time, Sound, Screensaver, Mouse, Dock, Desktop).
 * Standalone NugDesk SDK app (nugapp.h).
 * Updates /root/.config/nugdesk/prefs + /root/.config/nugdesk/autoboot and notifies
 * nugdesk via nug_reload(NUG_RELOAD_PREFS) / nug_sysctl(...).
 */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "nugapp.h"

#define SW_W	360
#define SW_H	248
#define TAB_Y	8
#define TAB_H	20

enum { PG_TIME, PG_SOUND, PG_SAVER, PG_MOUSE, PG_DOCK, PG_DESK, NPG };

static const char *const tab_names[NPG] = {
	"Time", "Sound", "Saver", "Mouse", "Dock", "Desktop"
};
static const char *const saver_names[4] = {
	"Flashing Bars", "Bouncing Ball", "Lightspeed", "Checkerboard"
};
static const char *const mod_names[4] = { "None", "Command", "Option", "Shift" };
static const char *const dbl_names[3] = { "Maximize", "Minimize", "Window Shade" };

static int win;
static int page = PG_TIME;

/* Settings values */
static int snd_vol = 5, snd_alert = 0;
static int saver_mins = 5, saver_kind = 0;
static int mouse_speed = 2; /* 0..4 */
static int dock_autohide = 1, dock_peek = 1, dock_mod = 0, dbl_action = 2;
static int autoboot = 0;
static char status[56] = "";

static int parse_int(const char *s)
{
	int v = 0, neg = 0;
	if (*s == '-') { neg = 1; s++; }
	while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
	return neg ? -v : v;
}

static void load_prefs(void)
{
	char buf[2048], *l, *e;
	int fd = open("/root/.config/nugdesk/prefs", O_RDONLY), n;

	autoboot = access("/root/.config/nugdesk/autoboot", F_OK) == 0;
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
		if (!strncmp(l, "sound=", 6) && l[6] >= '0' && l[6] <= '7') {
			snd_vol = l[6] - '0';
			if (l[7] >= '0' && l[7] <= '5') snd_alert = l[7] - '0';
		} else if (!strncmp(l, "saver_time=", 11)) {
			saver_mins = parse_int(l + 11) / 60;
		} else if (!strncmp(l, "saver_kind=", 11)) {
			saver_kind = parse_int(l + 11);
			if (saver_kind < 0 || saver_kind > 3) saver_kind = 0;
		} else if (!strncmp(l, "mouse_speed=", 12)) {
			mouse_speed = parse_int(l + 12);
			if (mouse_speed < 0) mouse_speed = 0;
			if (mouse_speed > 4) mouse_speed = 4;
		} else if (!strncmp(l, "dock_autohide=", 14)) {
			dock_autohide = l[14] == '1';
		} else if (!strncmp(l, "dock_peek=", 10)) {
			dock_peek = l[10] == '1';
		} else if (!strncmp(l, "dock_mod=", 9)) {
			dock_mod = parse_int(l + 9) & 3;
		} else if (!strncmp(l, "dbl_action=", 11)) {
			dbl_action = parse_int(l + 11);
			if (dbl_action < 0 || dbl_action > 2) dbl_action = 2;
		} else if (!strncmp(l, "autoboot=", 9)) {
			autoboot = l[9] == '1';
		}
	}
}

static void put_kv(char **pp, const char *k, int v)
{
	char num[16], *p = *pp;
	int n = 0;
	while (*k) *p++ = *k++;
	if (v < 0) { *p++ = '-'; v = -v; }
	do { num[n++] = '0' + (v % 10); v /= 10; } while (v);
	while (n--) *p++ = num[n];
	*p++ = '\n';
	*pp = p;
}

static void save_prefs(void)
{
	char old[2048], out[2560], *p = out, *l, *e;
	int fd, n = 0;

	mkdir("/root/.config", 0755);
	mkdir("/root/.config/nugdesk", 0755);

	/* Keep unrelated lines (pattern, wallpaper, dock_pins, desktop icon positions) */
	fd = open("/root/.config/nugdesk/prefs", O_RDONLY);
	if (fd >= 0) {
		n = read(fd, old, sizeof(old) - 1);
		close(fd);
		if (n < 0) n = 0;
	}
	old[n] = 0;
	for (l = old; *l; l = e) {
		int len;
		e = l + strcspn(l, "\r\n");
		len = e - l;
		if (*e) *e++ = 0;
		if (!len) continue;
		if (!strncmp(l, "sound=", 6) || !strncmp(l, "saver_time=", 11) ||
		    !strncmp(l, "saver_kind=", 11) || !strncmp(l, "mouse_speed=", 12) ||
		    !strncmp(l, "dock_autohide=", 14) || !strncmp(l, "dock_peek=", 10) ||
		    !strncmp(l, "dock_mod=", 9) || !strncmp(l, "dbl_action=", 11) ||
		    !strncmp(l, "autoboot=", 9))
			continue;
		if ((p - out) + len + 2 < (int)sizeof(out) - 256) {
			memcpy(p, l, len);
			p += len;
			*p++ = '\n';
		}
	}

	*p++ = 's'; *p++ = 'o'; *p++ = 'u'; *p++ = 'n'; *p++ = 'd'; *p++ = '=';
	*p++ = '0' + (snd_vol & 7);
	*p++ = '0' + (snd_alert % 6);
	*p++ = '\n';
	put_kv(&p, "saver_time=", saver_mins * 60);
	put_kv(&p, "saver_kind=", saver_kind);
	put_kv(&p, "mouse_speed=", mouse_speed);
	put_kv(&p, "dock_autohide=", dock_autohide);
	put_kv(&p, "dock_peek=", dock_peek);
	put_kv(&p, "dock_mod=", dock_mod);
	put_kv(&p, "dbl_action=", dbl_action);
	put_kv(&p, "autoboot=", autoboot);

	fd = open("/root/.config/nugdesk/prefs", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		write(fd, out, p - out);
		close(fd);
	}
	if (autoboot) {
		fd = open("/root/.config/nugdesk/autoboot", O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) close(fd);
	} else {
		unlink("/root/.config/nugdesk/autoboot");
	}
	nug_reload(NUG_RELOAD_PREFS);
	nug_sysctl(NUG_SYSCTL_VOLUME, snd_vol);
	strcpy(status, "Settings saved and applied.");
}

static void draw_btn(int x, int y, int w, int h, const char *label)
{
	int tw = nug_text_w(NUG_SYSTEM, label, strlen(label));
	nug_fill(win, x, y, x + w, y + h, NUG_WHITE);
	nug_frame(win, x, y, x + w, y + h);
	nug_text(win, x + (w - tw) / 2, y + 4, NUG_SYSTEM, NUG_TEXT_BLACK, label, strlen(label));
}

static void draw_chk(int x, int y, const char *label, int on)
{
	nug_frame(win, x, y + 2, x + 10, y + 12);
	if (on)
		nug_fill(win, x + 2, y + 4, x + 8, y + 10, NUG_BLACK);
	nug_text(win, x + 16, y, NUG_SYSTEM, NUG_TEXT_BLACK, label, strlen(label));
}

static void fmt_int(char *dst, int v)
{
	char t[16];
	int n = 0;
	if (v < 0) { *dst++ = '-'; v = -v; }
	do { t[n++] = '0' + (v % 10); v /= 10; } while (v);
	while (n--) *dst++ = t[n];
	*dst = 0;
}

static void draw(void)
{
	int i, tw = (SW_W - 16) / NPG;

	nug_fill(win, 0, 0, SW_W, SW_H, NUG_WHITE);
	/* Tabs */
	for (i = 0; i < NPG; i++) {
		int x = 8 + i * tw;
		int nw = nug_text_w(NUG_SYSTEM, tab_names[i], strlen(tab_names[i]));
		if (i == page) {
			nug_fill(win, x, TAB_Y, x + tw - 2, TAB_Y + TAB_H, NUG_BLACK);
			nug_text(win, x + (tw - 2 - nw) / 2, TAB_Y + 4, NUG_SYSTEM, NUG_TEXT_WHITE,
				 tab_names[i], strlen(tab_names[i]));
		} else {
			nug_frame(win, x, TAB_Y, x + tw - 2, TAB_Y + TAB_H);
			nug_text(win, x + (tw - 2 - nw) / 2, TAB_Y + 4, NUG_SYSTEM, NUG_TEXT_BLACK,
				 tab_names[i], strlen(tab_names[i]));
		}
	}
	nug_fill(win, 8, TAB_Y + TAB_H, SW_W - 8, TAB_Y + TAB_H + 1, NUG_BLACK);

	/* Page contents */
	if (page == PG_TIME) {
		time_t now = time(NULL);
		struct tm *tm = localtime(&now);
		char line[48];
		strcpy(line, "System Clock: ");
		if (tm) {
			char nbuf[8];
			fmt_int(nbuf, tm->tm_year + 1900); strcat(line, nbuf); strcat(line, "-");
			if (tm->tm_mon + 1 < 10) strcat(line, "0");
			fmt_int(nbuf, tm->tm_mon + 1); strcat(line, nbuf); strcat(line, "-");
			if (tm->tm_mday < 10) strcat(line, "0");
			fmt_int(nbuf, tm->tm_mday); strcat(line, nbuf); strcat(line, " ");
			if (tm->tm_hour < 10) strcat(line, "0");
			fmt_int(nbuf, tm->tm_hour); strcat(line, nbuf); strcat(line, ":");
			if (tm->tm_min < 10) strcat(line, "0");
			fmt_int(nbuf, tm->tm_min); strcat(line, nbuf);
		}
		nug_text(win, 16, 48, NUG_SYSTEM, NUG_TEXT_BLACK, line, strlen(line));
		draw_btn(16, 78, 120, 20, "Sync NTP Time");
	} else if (page == PG_SOUND) {
		char vbuf[24];
		strcpy(vbuf, "Volume: ");
		fmt_int(vbuf + 8, snd_vol);
		strcat(vbuf, " / 7");
		nug_text(win, 16, 48, NUG_SYSTEM, NUG_TEXT_BLACK, vbuf, strlen(vbuf));
		draw_btn(16, 70, 40, 20, "-");
		draw_btn(64, 70, 40, 20, "+");
		draw_btn(120, 70, 90, 20, "Test Beep");
	} else if (page == PG_SAVER) {
		char mbuf[32];
		strcpy(mbuf, "Timeout (min, 0=off): ");
		fmt_int(mbuf + strlen(mbuf), saver_mins);
		nug_text(win, 16, 44, NUG_SYSTEM, NUG_TEXT_BLACK, mbuf, strlen(mbuf));
		draw_btn(210, 40, 28, 18, "-");
		draw_btn(244, 40, 28, 18, "+");
		for (i = 0; i < 4; i++)
			draw_chk(16, 72 + i * 20, saver_names[i], saver_kind == i);
		draw_btn(210, 72, 100, 20, "Preview");
	} else if (page == PG_MOUSE) {
		char sbuf[32];
		strcpy(sbuf, "Mouse Speed (0-4): ");
		fmt_int(sbuf + strlen(sbuf), mouse_speed);
		nug_text(win, 16, 48, NUG_SYSTEM, NUG_TEXT_BLACK, sbuf, strlen(sbuf));
		draw_btn(16, 74, 40, 20, "-");
		draw_btn(64, 74, 40, 20, "+");
	} else if (page == PG_DOCK) {
		char mbuf[40], dbuf[40];
		draw_chk(16, 44, "Auto-hide Dock", dock_autohide);
		draw_chk(16, 68, "Brief peek on startup", dock_peek);
		strcpy(mbuf, "Activate modifier: "); strcat(mbuf, mod_names[dock_mod]);
		draw_btn(16, 96, 220, 20, mbuf);
		strcpy(dbuf, "Titlebar double-click: "); strcat(dbuf, dbl_names[dbl_action]);
		draw_btn(16, 124, 240, 20, dbuf);
	} else if (page == PG_DESK) {
		draw_chk(16, 46, "Boot into NugDesk on startup", autoboot);
		draw_btn(16, 78, 130, 20, "Wallpaper...");
		draw_btn(158, 78, 130, 20, "Network...");
		draw_btn(16, 110, 180, 20, "Reset NugLaunch History");
	}

	if (status[0])
		nug_text(win, 16, SW_H - 46, NUG_SYSTEM, NUG_TEXT_BLACK, status, strlen(status));
	nug_fill(win, 8, SW_H - 32, SW_W - 8, SW_H - 31, NUG_BLACK);
	draw_btn(SW_W - 96, SW_H - 25, 84, 20, "Save");
	nug_show();
}

int main(void)
{
	struct nug_event e;
	int tw = (SW_W - 16) / NPG;

	if (nug_init() < 0)
		return 1;
	load_prefs();
	nug_about("Settings\nSystem Settings for Nugget Linux.");
	win = nug_window(SW_W, SW_H, NUG_REDRAWS, "Settings");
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
			if (e.y >= TAB_Y && e.y <= TAB_Y + TAB_H && e.x >= 8) {
				int p = (e.x - 8) / tw;
				if (p >= 0 && p < NPG) {
					page = p;
					status[0] = 0;
					draw();
				}
				continue;
			}
			if (e.y >= SW_H - 25 && e.y <= SW_H - 5 && e.x >= SW_W - 96 && e.x <= SW_W - 12) {
				save_prefs();
				draw();
				continue;
			}
			if (page == PG_TIME) {
				if (e.x >= 16 && e.x <= 136 && e.y >= 78 && e.y <= 98) {
					pid_t pid = vfork();
					if (pid == 0) {
						execl("/bin/sntp", "sntp", "pool.ntp.org", (char *)0);
						_exit(127);
					}
					strcpy(status, "Syncing time via SNTP...");
					draw();
				}
			} else if (page == PG_SOUND) {
				if (e.y >= 70 && e.y <= 90) {
					if (e.x >= 16 && e.x <= 56 && snd_vol > 0) {
						snd_vol--;
						nug_sysctl(NUG_SYSCTL_VOLUME, snd_vol);
					} else if (e.x >= 64 && e.x <= 104 && snd_vol < 7) {
						snd_vol++;
						nug_sysctl(NUG_SYSCTL_VOLUME, snd_vol);
					} else if (e.x >= 120 && e.x <= 210) {
						nug_beep();
					}
					draw();
				}
			} else if (page == PG_SAVER) {
				if (e.y >= 40 && e.y <= 58) {
					if (e.x >= 210 && e.x <= 238 && saver_mins > 0) saver_mins--;
					else if (e.x >= 244 && e.x <= 272 && saver_mins < 60) saver_mins++;
					draw();
				} else if (e.x >= 210 && e.x <= 310 && e.y >= 72 && e.y <= 92) {
					nug_sysctl(NUG_SYSCTL_PREVIEW_SAVER, saver_kind);
				} else if (e.x >= 16 && e.x <= 190 && e.y >= 72 && e.y < 152) {
					saver_kind = (e.y - 72) / 20;
					draw();
				}
			} else if (page == PG_MOUSE) {
				if (e.y >= 74 && e.y <= 94) {
					if (e.x >= 16 && e.x <= 56 && mouse_speed > 0) mouse_speed--;
					else if (e.x >= 64 && e.x <= 104 && mouse_speed < 4) mouse_speed++;
					draw();
				}
			} else if (page == PG_DOCK) {
				if (e.y >= 42 && e.y <= 60) dock_autohide = !dock_autohide;
				else if (e.y >= 66 && e.y <= 84) dock_peek = !dock_peek;
				else if (e.y >= 96 && e.y <= 116) dock_mod = (dock_mod + 1) & 3;
				else if (e.y >= 124 && e.y <= 144) dbl_action = (dbl_action + 1) % 3;
				draw();
			} else if (page == PG_DESK) {
				if (e.y >= 44 && e.y <= 62) { autoboot = !autoboot; draw(); }
				else if (e.y >= 78 && e.y <= 98 && e.x >= 16 && e.x <= 146) nug_launch("Wallpaper");
				else if (e.y >= 78 && e.y <= 98 && e.x >= 158 && e.x <= 288) nug_launch("Network");
				else if (e.y >= 110 && e.y <= 130 && e.x >= 16 && e.x <= 196) {
					nug_sysctl(NUG_SYSCTL_RESET_NUGLAUNCH, 0);
					strcpy(status, "NugLaunch history cleared.");
					draw();
				}
			}
		}
	}
	return 0;
}
