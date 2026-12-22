/*
 * Settings: sidebar-organized System Settings (Date & Time, Sound, Screensaver,
 * Mouse, Dock, Desktop) with Cancel / OK staging.
 * Standalone NugDesk SDK app (nugapp.h), matching NugDesk's original sidebar UI.
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "nugapp.h"

#define ST_W		440
#define ST_H		260
#define ST_SIDE_W	126
#define ST_ITEM_Y0	12
#define ST_ITEM_H	20
#define ST_CX		140
#define ST_BTN_W	72
#define ST_BTN_H	20
#define ST_BTN_Y	(ST_H - 34)
#define ST_OK_X		(ST_W - 14 - ST_BTN_W)
#define ST_CANCEL_X	(ST_OK_X - 12 - ST_BTN_W)
#define ST_CW		(ST_W - ST_CX - 12)
#define ST_MAX_HITS	40

#define ROW1		36
#define ROW2		62
#define PX		56
#define AX		(ST_CW - 20)
#define ROWZ		98
#define ROWA		124
#define MSG_Y		156
#define ZW		190
#define ZL_N		6
#define ZL_X		(PX - 4)
#define ZL_SB		16

#define SX		76
#define VX		(SX + 40)
#define AW		100
#define SND_ROW3	40
#define SND_ROW4	86
#define SND_MSG_Y	126

#define ACT_W		112
#define ACT_H		20
#define SV_WAIT_Y	30
#define SV_LIST_Y	56
#define SV_LIST_W	166
#define SV_LIST_N	4
#define SV_SB		16
#define SV_PREVIEW_X	176
#define SV_PAR_DY	22
#define SP_W		60
#define SP_B		20

#define NSAVER		4
#define SAVER_MAX_PAR	2
#define NMOUSE		4
#define NALERT		6

enum { P_MON, P_DAY, P_YEAR, P_HOUR, P_MIN, P_AMPM, NP };
enum { PG_TIME, PG_SOUND, PG_SAVER, PG_MOUSE, PG_DOCK, PG_NET, PG_DESK, NPG };
enum { H_NONE = -1, H_CANCEL, H_OK, H_SET, H_UP, H_DOWN, H_WALL, H_NET, H_PREVIEW, H_NLRESET,
       H_NET_CONN, H_NET_DISC };
enum { SH_PAGE, SH_SPUP, SH_SPDN, SH_ACT, SH_MSPEED, SH_AUTOBOOT,
       SH_DOCKAUTO, SH_DOCKPEEK, SH_DBL, SH_DOCKMOD,
       SH_NETTYPE, SH_NETSPD, SH_NETAUTO };
enum { NW_ETH = 0, NW_SLIP = 1 };
enum { NWF_ADDR = 0, NWF_ROUTER = 1, NWF_DNS = 2, NWF_N = 3 };
enum { NF_WAIT = 0, NF_PARAM = 1 };
enum { DBL_MAX = 0, DBL_MIN = 1, DBL_SHADE = 2 };
enum { DOCK_MOD_NONE = 0, DOCK_MOD_CMD, DOCK_MOD_OPT, DOCK_MOD_SHIFT };
enum { DST_NONE, DST_US, DST_EU, DST_AU, DST_NZ };

static const struct { const char *name; short off; char dst; } tzones[] = {
	{ "Hawaii (UTC-10)", -600, DST_NONE },
	{ "Alaska (UTC-9)", -540, DST_US },
	{ "US Pacific (UTC-8)", -480, DST_US },
	{ "US Mountain (UTC-7)", -420, DST_US },
	{ "Arizona (UTC-7)", -420, DST_NONE },
	{ "US Central (UTC-6)", -360, DST_US },
	{ "US Eastern (UTC-5)", -300, DST_US },
	{ "Atlantic (UTC-4)", -240, DST_US },
	{ "Newfoundland (UTC-3:30)", -210, DST_US },
	{ "Brazil (UTC-3)", -180, DST_NONE },
	{ "UTC", 0, DST_NONE },
	{ "UK, Ireland (UTC)", 0, DST_EU },
	{ "Central Europe (UTC+1)", 60, DST_EU },
	{ "Eastern Europe (UTC+2)", 120, DST_EU },
	{ "Moscow (UTC+3)", 180, DST_NONE },
	{ "India (UTC+5:30)", 330, DST_NONE },
	{ "China (UTC+8)", 480, DST_NONE },
	{ "Japan (UTC+9)", 540, DST_NONE },
	{ "Brisbane (UTC+10)", 600, DST_NONE },
	{ "Sydney (UTC+10)", 600, DST_AU },
	{ "New Zealand (UTC+12)", 720, DST_NZ },
};
#define NTZ	((int)(sizeof(tzones) / sizeof(tzones[0])))
#define TZ_UTC	10

static const char *const alert_names[NALERT] = { "Beep", "Chime", "Click", "Boing", "Drip", "None" };
static const int mdays[12] = { 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

struct date { int year, mon, mday, hour, min; };
struct st_hit { short x0, y0, x1, y1, kind, val; };

static int win, font_h;
static int page = PG_TIME;
static struct date dt;
static int dt_sel = P_MON, dt_edited = 0;
static int dt_px[NP], dt_pw[NP];
static int zopen = 0, ztop = 0, zsel = TZ_UTC;

/* Staged settings values */
static int vol_pick = 5, alert_pick = 0, tz_pick = TZ_UTC, tz_auto_pick = 0;
static int wait_pick = 5, saver_kind_pick = 0, mouse_pick = 1;
static int autoboot_pick = 0;
static int cfg_pick[NSAVER][SAVER_MAX_PAR];
static int dock_auto_pick = 1, dock_peek_pick = 1, dock_mod_pick = 0, dbl_pick = DBL_SHADE;
static int net_type_pick = NW_ETH, net_speed_pick = 9600, net_auto_pick = 1;
static char net_fld[2][NWF_N][20];
static int net_focus = 0;
static char net_status[64] = "Not connected.";
static char msg[64] = "";

static struct st_hit hits[ST_MAX_HITS];
static int nhits;

static const char *page_name(int i)
{
	switch (i) {
	case PG_TIME: return "Date & Time";
	case PG_SOUND: return "Sound";
	case PG_SAVER: return "Screensaver";
	case PG_MOUSE: return "Mouse";
	case PG_DOCK: return "Dock";
	case PG_NET: return "Network";
	default: return "Desktop";
	}
}

static const char *saver_name(int i)
{
	switch (i) {
	case 0: return "Flashing Bars";
	case 1: return "Bouncing Ball";
	case 2: return "Lightspeed";
	default: return "Checkerboard";
	}
}

static int saver_param_def(int kind, int i)
{
	switch (kind) {
	case 0: return i ? 4 : 16;
	case 1: return i ? 42 : 4;
	case 2: return i ? 5 : 64;
	default: return i ? 4 : 5;
	}
}

static int saver_param_min(int kind, int i)
{
	switch (kind) {
	case 0: return i ? 1 : 2;
	case 1: return i ? 8 : 1;
	case 2: return i ? 1 : 8;
	default: return 1;
	}
}

static int saver_param_max(int kind, int i)
{
	switch (kind) {
	case 0: return i ? 10 : 40;
	case 1: return i ? 120 : 10;
	case 2: return i ? 10 : 160;
	default: return i ? 16 : 10;
	}
}

static const char *saver_param_name(int kind, int i)
{
	switch (kind) {
	case 0: return i ? "Speed" : "Bars";
	case 1: return i ? "Ball size" : "Speed";
	case 2: return i ? "Speed" : "Stars";
	default: return i ? "Amount of flips" : "Flip speed";
	}
}

static const char *mouse_speed_name(int i)
{
	switch (i) {
	case 0: return "Slow";
	case 1: return "Normal";
	case 2: return "Fast";
	default: return "Very fast";
	}
}

static const char *dock_mod_name(int i)
{
	switch (i) {
	case DOCK_MOD_CMD: return "Command";
	case DOCK_MOD_OPT: return "Option";
	case DOCK_MOD_SHIFT: return "Shift";
	default: return "None";
	}
}

static int str_w(const char *s) { return nug_text_w(NUG_SYSTEM, s, strlen(s)); }
static int row_h(void) { return font_h + 2; }

static void draw_txt(int x, int y, const char *s, int col)
{
	nug_text(win, x, y, NUG_SYSTEM, col, s, strlen(s));
}

static void draw_rect(int x, int y, int w, int h)
{
	nug_frame(win, x, y, x + w, y + h);
}

static void record_hit(int x0, int y0, int x1, int y1, int kind, int val)
{
	if (nhits >= ST_MAX_HITS)
		return;
	hits[nhits].x0 = (short)x0;
	hits[nhits].y0 = (short)y0;
	hits[nhits].x1 = (short)x1;
	hits[nhits].y1 = (short)y1;
	hits[nhits].kind = (short)kind;
	hits[nhits].val = (short)val;
	nhits++;
}

static char *put_num(char *d, long v, int pad2)
{
	char t[16];
	int n = 0;
	if (v < 0) { *d++ = '-'; v = -v; }
	do { t[n++] = '0' + (v % 10); v /= 10; } while (v);
	if (pad2 && n < 2) *d++ = '0';
	while (n--) *d++ = t[n];
	*d = 0;
	return d;
}

static int parse_int(const char *s)
{
	int v = 0, neg = 0;
	if (*s == '-') { neg = 1; s++; }
	while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
	return neg ? -v : v;
}

static void date_of(long s, struct date *d)
{
	long z = s / 86400 + 719468, era, doe, yoe, doy, mp;
	era = (z >= 0 ? z : z - 146096) / 146097;
	doe = z - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	d->mday = doy - (153 * mp + 2) / 5 + 1;
	d->mon = mp < 10 ? mp + 2 : mp - 10;
	d->year = yoe + era * 400 + (d->mon <= 1);
	d->hour = (int)((s % 86400 + 86400) % 86400 / 3600);
	d->min = (int)((s % 3600 + 3600) % 3600 / 60);
}

static long secs_of(const struct date *c)
{
	long y = c->year, m = c->mon + 1, era, yoe, doy, doe;
	y -= m <= 2;
	era = y / 400;
	yoe = y - era * 400;
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + c->mday - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return ((era * 146097 + doe - 719468) * 24 + c->hour) * 3600L + c->min * 60L;
}

static int set_local(long t)
{
	char b[16], *p = put_num(b, t, 0);
	int fd = open("/proc/macplus_rtc", O_WRONLY), r;
	struct timeval tv = { t, 0 };

	r = settimeofday(&tv, NULL);
	if (fd >= 0) {
		*p++ = '\n';
		write(fd, b, p - b);
		close(fd);
	}
	return r;
}

static void check_net_live(void)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	const char *ifs[2] = { "eth0", "sl0" };
	int i;

	strcpy(net_status, "Not connected.");
	if (s < 0)
		return;
	for (i = 0; i < 2; i++) {
		struct ifreq ifr;
		memset(&ifr, 0, sizeof(ifr));
		strcpy(ifr.ifr_name, ifs[i]);
		if (ioctl(s, SIOCGIFFLAGS, &ifr) == 0 && (ifr.ifr_flags & IFF_UP)) {
			if (ioctl(s, SIOCGIFADDR, &ifr) == 0) {
				struct sockaddr_in *sa = (struct sockaddr_in *)&ifr.ifr_addr;
				char *ip = inet_ntoa(sa->sin_addr);
				strcpy(net_status, i == 0 ? "Ethernet up: " : "SLIP up: ");
				strncat(net_status, ip, sizeof(net_status) - strlen(net_status) - 1);
				break;
			}
		}
	}
	close(s);
}

static void run_net_cmd(const char *prog, const char *a1, const char *a2, const char *a3)
{
	pid_t pid = vfork();
	if (pid == 0) {
		execl(prog, prog, a1, a2, a3, (char *)0);
		_exit(127);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

static void load_net_prefs(void)
{
	static const char *const key[2][NWF_N] = {
		{ "eth.address=", "eth.router=", "eth.dns=" },
		{ "slip.address=", "slip.peer=", "slip.dns=" }
	};
	char buf[512], *l, *e;
	int fd = open("/root/.config/nugdesk/network", O_RDONLY), n, t, i;

	strcpy(net_fld[NW_ETH][NWF_ADDR], "192.168.1.250");
	strcpy(net_fld[NW_ETH][NWF_ROUTER], "192.168.1.1");
	strcpy(net_fld[NW_ETH][NWF_DNS], "1.1.1.1");
	strcpy(net_fld[NW_SLIP][NWF_ADDR], "10.0.2.15");
	strcpy(net_fld[NW_SLIP][NWF_ROUTER], "10.0.2.2");
	strcpy(net_fld[NW_SLIP][NWF_DNS], "1.1.1.1");
	net_auto_pick = 1;
	if (fd < 0) {
		check_net_live();
		return;
	}
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n > 0) {
		buf[n] = 0;
		for (l = buf; *l; l = e) {
			e = l + strcspn(l, "\r\n");
			if (*e) *e++ = 0;
			if (!strcmp(l, "type=slip")) net_type_pick = NW_SLIP;
			else if (!strcmp(l, "type=ethernet")) net_type_pick = NW_ETH;
			else if (!strcmp(l, "autoconnect=0")) net_auto_pick = 0;
			else if (!strcmp(l, "autoconnect=1")) net_auto_pick = 1;
			else if (!strncmp(l, "slip.speed=", 11))
				net_speed_pick = !strcmp(l + 11, "19200") ? 19200 : 9600;
			for (t = 0; t < 2; t++)
				for (i = 0; i < NWF_N; i++) {
					int kl = strlen(key[t][i]);
					if (!strncmp(l, key[t][i], kl)) {
						strncpy(net_fld[t][i], l + kl, 15);
						net_fld[t][i][15] = 0;
					}
				}
		}
	}
	check_net_live();
}

static void put_kv_str(char **pp, const char *k, const char *v);
static void put_kv_int(char **pp, const char *k, int v);

static void save_net_prefs(void)
{
	char out[512], *p = out;
	int fd;

	mkdir("/root/.config", 0755);
	mkdir("/root/.config/nugdesk", 0755);
	put_kv_str(&p, "type=", net_type_pick == NW_SLIP ? "slip" : "ethernet");
	put_kv_int(&p, "autoconnect=", net_auto_pick ? 1 : 0);
	put_kv_str(&p, "eth.address=", net_fld[NW_ETH][NWF_ADDR]);
	put_kv_str(&p, "eth.router=", net_fld[NW_ETH][NWF_ROUTER]);
	put_kv_str(&p, "eth.dns=", net_fld[NW_ETH][NWF_DNS]);
	put_kv_str(&p, "slip.address=", net_fld[NW_SLIP][NWF_ADDR]);
	put_kv_str(&p, "slip.peer=", net_fld[NW_SLIP][NWF_ROUTER]);
	put_kv_str(&p, "slip.dns=", net_fld[NW_SLIP][NWF_DNS]);
	put_kv_str(&p, "slip.speed=", net_speed_pick == 19200 ? "19200" : "9600");

	fd = open("/root/.config/nugdesk/network", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		write(fd, out, p - out);
		close(fd);
	}
}

static void init_defaults(void)
{
	int k, i;
	for (k = 0; k < NSAVER; k++)
		for (i = 0; i < SAVER_MAX_PAR; i++)
			cfg_pick[k][i] = saver_param_def(k, i);
	date_of(time(NULL), &dt);
	load_net_prefs();
}

static void load_prefs(void)
{
	char buf[2048], *l, *e;
	int fd = open("/root/.config/nugdesk/prefs", O_RDONLY), n, i;

	autoboot_pick = access("/root/.config/nugdesk/autoboot", F_OK) == 0;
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
			vol_pick = l[6] - '0';
			if (l[7] >= '0' && l[7] < '0' + NALERT)
				alert_pick = l[7] - '0';
		} else if (!strncmp(l, "timezone=", 9)) {
			for (i = 0; i < NTZ; i++)
				if (!strcmp(tzones[i].name, l + 9)) {
					tz_pick = i;
					break;
				}
		} else if (!strncmp(l, "timeauto=", 9)) {
			tz_auto_pick = l[9] == '1';
		} else if (!strncmp(l, "saver_time=", 11)) {
			wait_pick = parse_int(l + 11) / 60;
		} else if (!strncmp(l, "saver_kind=", 11)) {
			saver_kind_pick = parse_int(l + 11);
			if (saver_kind_pick < 0 || saver_kind_pick >= NSAVER)
				saver_kind_pick = 0;
		} else if (!strncmp(l, "savercfg", 8) && l[8] >= '0' && l[8] < '0' + NSAVER && l[9] == '=') {
			int k = l[8] - '0';
			char *c = strchr(l + 10, ',');
			cfg_pick[k][0] = parse_int(l + 10);
			if (c)
				cfg_pick[k][1] = parse_int(c + 1);
		} else if (!strncmp(l, "mouse_speed=", 12)) {
			mouse_pick = parse_int(l + 12);
			if (mouse_pick < 0 || mouse_pick >= NMOUSE)
				mouse_pick = 1;
		} else if (!strncmp(l, "dock_autohide=", 14)) {
			dock_auto_pick = l[14] == '1';
		} else if (!strncmp(l, "dock_peek=", 10)) {
			dock_peek_pick = l[10] == '1';
		} else if (!strncmp(l, "dock_mod=", 9)) {
			dock_mod_pick = parse_int(l + 9) & 3;
		} else if (!strncmp(l, "dbl_action=", 11)) {
			dbl_pick = parse_int(l + 11);
			if (dbl_pick < 0 || dbl_pick > 2) dbl_pick = DBL_SHADE;
		} else if (!strncmp(l, "autoboot=", 9)) {
			autoboot_pick = l[9] == '1';
		}
	}
}

static void put_kv_str(char **pp, const char *k, const char *v)
{
	char *p = *pp;
	while (*k) *p++ = *k++;
	while (*v) *p++ = *v++;
	*p++ = '\n';
	*pp = p;
}

static void put_kv_int(char **pp, const char *k, int v)
{
	char num[16];
	put_num(num, v, 0);
	put_kv_str(pp, k, num);
}

static void save_prefs(void)
{
	char old[2048], out[2560], *p = out, *l, *e;
	int fd, n = 0, k;

	mkdir("/root/.config", 0755);
	mkdir("/root/.config/nugdesk", 0755);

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
		if (!strncmp(l, "sound=", 6) || !strncmp(l, "timezone=", 9) ||
		    !strncmp(l, "timeauto=", 9) || !strncmp(l, "saver_time=", 11) ||
		    !strncmp(l, "saver_kind=", 11) || !strncmp(l, "savercfg", 8) ||
		    !strncmp(l, "mouse_speed=", 12) || !strncmp(l, "dock_autohide=", 14) ||
		    !strncmp(l, "dock_peek=", 10) || !strncmp(l, "dock_mod=", 9) ||
		    !strncmp(l, "dbl_action=", 11) || !strncmp(l, "autoboot=", 9))
			continue;
		if ((p - out) + len + 2 < (int)sizeof(out) - 384) {
			memcpy(p, l, len);
			p += len;
			*p++ = '\n';
		}
	}

	{
		char sb[4] = { (char)('0' + (vol_pick & 7)), (char)('0' + (alert_pick % NALERT)), 0 };
		put_kv_str(&p, "sound=", sb);
	}
	put_kv_str(&p, "timezone=", tzones[tz_pick].name);
	put_kv_int(&p, "timeauto=", tz_auto_pick ? 1 : 0);
	put_kv_int(&p, "saver_time=", wait_pick * 60);
	put_kv_int(&p, "saver_kind=", saver_kind_pick);
	for (k = 0; k < NSAVER; k++) {
		char key[12] = "savercfg0=", val[24], *q;
		key[8] = (char)('0' + k);
		q = put_num(val, cfg_pick[k][0], 0);
		*q++ = ',';
		put_num(q, cfg_pick[k][1], 0);
		put_kv_str(&p, key, val);
	}
	put_kv_int(&p, "mouse_speed=", mouse_pick);
	put_kv_int(&p, "dock_autohide=", dock_auto_pick ? 1 : 0);
	put_kv_int(&p, "dock_peek=", dock_peek_pick ? 1 : 0);
	put_kv_int(&p, "dock_mod=", dock_mod_pick);
	put_kv_int(&p, "dbl_action=", dbl_pick);
	put_kv_int(&p, "autoboot=", autoboot_pick ? 1 : 0);

	fd = open("/root/.config/nugdesk/prefs", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		write(fd, out, p - out);
		close(fd);
	}
	if (autoboot_pick) {
		fd = open("/root/.config/nugdesk/autoboot", O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) close(fd);
	} else {
		unlink("/root/.config/nugdesk/autoboot");
	}
	save_net_prefs();
	nug_reload(NUG_RELOAD_PREFS | NUG_RELOAD_NET);
	nug_sysctl(NUG_SYSCTL_VOLUME, vol_pick);
}

/* ---- Widget helpers matching nugdesk.c ---- */

static void draw_heading(int lx, int ly, const char *lab)
{
	draw_txt(ST_CX + lx, ly, lab, NUG_TEXT_BLACK);
}

static void draw_radio(int lx, int ly, int on, const char *lab, int kind, int val)
{
	int x = ST_CX + lx, tw = str_w(lab);
	draw_rect(x, ly + 1, 12, 12);
	if (on)
		nug_fill(win, x + 3, ly + 4, x + 9, ly + 10, NUG_BLACK);
	draw_txt(x + 20, ly + 1, lab, NUG_TEXT_BLACK);
	record_hit(x - 4, ly, x + 20 + tw + 4, ly + row_h(), kind, val);
}

static void draw_checkbox(int lx, int ly, int on, const char *lab, int kind, int val)
{
	int x = ST_CX + lx, tw = str_w(lab), k;
	draw_rect(x, ly + 1, 12, 12);
	if (on) {
		for (k = 0; k < 9; k++) {
			nug_fill(win, x + 1 + k, ly + 2 + k, x + 2 + k, ly + 3 + k, NUG_BLACK);
			nug_fill(win, x + 9 - k, ly + 2 + k, x + 10 - k, ly + 3 + k, NUG_BLACK);
		}
	}
	draw_txt(x + 20, ly + 1, lab, NUG_TEXT_BLACK);
	record_hit(x - 4, ly, x + 20 + tw + 4, ly + row_h(), kind, val);
}

static void draw_action(int lx, int ly, const char *lab, int act)
{
	int x = ST_CX + lx, tw = str_w(lab);
	nug_fill(win, x, ly, x + ACT_W, ly + ACT_H, NUG_WHITE);
	draw_rect(x, ly, ACT_W, ACT_H);
	draw_txt(x + (ACT_W - tw) / 2, ly + (ACT_H - font_h) / 2, lab, NUG_TEXT_BLACK);
	record_hit(x, ly, x + ACT_W, ly + ACT_H, SH_ACT, act);
}

static void draw_bottom_btn(int which)
{
	int x = which ? ST_OK_X : ST_CANCEL_X, y = ST_BTN_Y;
	const char *lab = which ? "OK" : "Cancel";
	int tw = str_w(lab);

	nug_fill(win, x - 2, y - 2, x + ST_BTN_W + 2, y + ST_BTN_H + 2, NUG_WHITE);
	draw_rect(x, y, ST_BTN_W, ST_BTN_H);
	if (which)
		draw_rect(x - 1, y - 1, ST_BTN_W + 2, ST_BTN_H + 2);
	draw_txt(x + (ST_BTN_W - tw) / 2, y + (ST_BTN_H - font_h) / 2, lab, NUG_TEXT_BLACK);
}

static void part_str(int p, char *o)
{
	switch (p) {
	case P_MON:  put_num(o, dt.mon + 1, 1); break;
	case P_DAY:  put_num(o, dt.mday, 1); break;
	case P_YEAR: put_num(o, dt.year, 0); break;
	case P_HOUR: {
		int h = dt.hour % 12;
		put_num(o, h ? h : 12, 0);
		break;
	}
	case P_MIN:  put_num(o, dt.min, 1); break;
	default:     strcpy(o, dt.hour < 12 ? "AM" : "PM"); break;
	}
}

static void step_part(int dir)
{
	int leap = !(dt.year % 4) && ((dt.year % 100) || !(dt.year % 400));
	int maxd;

	dt_edited = 1;
	switch (dt_sel) {
	case P_MON:  dt.mon = (dt.mon + 12 + dir) % 12; break;
	case P_DAY:
		maxd = mdays[dt.mon] - (dt.mon == 1 && !leap);
		dt.mday += dir;
		if (dt.mday < 1) dt.mday = maxd;
		if (dt.mday > maxd) dt.mday = 1;
		break;
	case P_YEAR:
		dt.year += dir;
		if (dt.year < 1970) dt.year = 1970;
		if (dt.year > 2099) dt.year = 2099;
		break;
	case P_HOUR: dt.hour = (dt.hour + 24 + dir) % 24; break;
	case P_MIN:  dt.min = (dt.min + 60 + dir) % 60; break;
	case P_AMPM: dt.hour = (dt.hour + 12) % 24; break;
	}
	maxd = mdays[dt.mon] - (dt.mon == 1 && !leap);
	if (dt.mday > maxd) dt.mday = maxd;
}

static void draw_dt_row(int y, int first, int last, const char *sep)
{
	char p[8];
	int x = PX, i;

	for (i = first; i <= last; i++) {
		part_str(i, p);
		dt_px[i] = ST_CX + x - 2;
		dt_pw[i] = str_w(p) + 4;
		if (i == dt_sel)
			nug_fill(win, dt_px[i], y - 1, dt_px[i] + dt_pw[i], y - 1 + font_h + 2, NUG_BLACK);
		draw_txt(ST_CX + x, y, p, i == dt_sel ? NUG_TEXT_WHITE : NUG_TEXT_BLACK);
		x += str_w(p) + 2;
		if (i < last) {
			const char *q = (i == P_MIN) ? " " : sep;
			draw_txt(ST_CX + x + 2, y, q, NUG_TEXT_BLACK);
			x += str_w(q) + 6;
		}
	}
}

static void draw_time_page(void)
{
	int up, i, k;
	int zl_rh = font_h + 4, zl_y = ROWZ + font_h + 3, zl_h = ZL_N * zl_rh + 2;

	draw_txt(ST_CX, ROW1, "Date:", NUG_TEXT_BLACK);
	draw_txt(ST_CX, ROW2, "Time:", NUG_TEXT_BLACK);
	draw_dt_row(ROW1, P_MON, P_YEAR, "/");
	draw_dt_row(ROW2, P_HOUR, P_AMPM, ":");
	for (up = 1; up >= 0; up--) {
		int by = up ? ROW1 - 4 : ROW1 + 19;
		nug_fill(win, ST_CX + AX, by, ST_CX + AX + 20, by + 21, NUG_WHITE);
		draw_rect(ST_CX + AX, by, 20, 21);
		for (k = 0; k < 5; k++) {
			int y = up ? by + 7 + k : by + 13 - k;
			nug_fill(win, ST_CX + AX + 10 - k, y, ST_CX + AX + 11 + k, y + 1, NUG_BLACK);
		}
	}
	draw_txt(ST_CX, MSG_Y, msg, NUG_TEXT_BLACK);

	draw_txt(ST_CX, ROWZ, "Zone:", NUG_TEXT_BLACK);
	nug_fill(win, ST_CX + PX - 4, ROWZ - 3, ST_CX + PX - 4 + ZW, ROWZ + font_h + 3, NUG_WHITE);
	draw_rect(ST_CX + PX - 4, ROWZ - 3, ZW, font_h + 6);
	draw_txt(ST_CX + PX + 4, ROWZ, tzones[tz_pick].name, NUG_TEXT_BLACK);
	for (i = 0; i < 5; i++)
		nug_fill(win, ST_CX + PX - 4 + ZW - 16 + i, ROWZ + 3 + i,
			 ST_CX + PX - 4 + ZW - 7 - i, ROWZ + 4 + i, NUG_BLACK);

	draw_rect(ST_CX, ROWA + 1, 11, 11);
	if (tz_auto_pick) {
		for (k = 0; k < 9; k++) {
			nug_fill(win, ST_CX + 1 + k, ROWA + 2 + k, ST_CX + 2 + k, ROWA + 3 + k, NUG_BLACK);
			nug_fill(win, ST_CX + 9 - k, ROWA + 2 + k, ST_CX + 10 - k, ROWA + 3 + k, NUG_BLACK);
		}
	}
	draw_txt(ST_CX + 18, ROWA, "Set the clock from the Internet", NUG_TEXT_BLACK);

	if (zopen) {
		int lx = ST_CX + ZL_X, ly = zl_y, sx = lx + ZW - ZL_SB;
		int track = zl_h - 2 * ZL_SB, th = track * ZL_N / NTZ;
		int ty = ly + ZL_SB + (track - th) * ztop / (NTZ - ZL_N);

		nug_fill(win, lx, ly, lx + ZW, ly + zl_h, NUG_WHITE);
		draw_rect(lx, ly, ZW, zl_h);
		nug_fill(win, lx + 2, ly + zl_h, lx + ZW + 1, ly + zl_h + 1, NUG_BLACK);
		nug_fill(win, lx + ZW, ly + 2, lx + ZW + 1, ly + zl_h + 1, NUG_BLACK);
		for (k = 0; k < ZL_N; k++) {
			int z = ztop + k, ry = ly + 1 + k * zl_rh;
			if (z == zsel) {
				nug_fill(win, lx + 1, ry, sx, ry + zl_rh, NUG_BLACK);
				draw_txt(lx + 8, ry + 2, tzones[z].name, NUG_TEXT_WHITE);
			} else {
				draw_txt(lx + 8, ry + 2, tzones[z].name, NUG_TEXT_BLACK);
			}
		}
		draw_rect(sx, ly, ZL_SB, zl_h);
		nug_fill(win, sx + 1, ly + ZL_SB, sx + ZL_SB - 1, ly + zl_h - ZL_SB, NUG_GRAY);
		nug_fill(win, sx, ly + ZL_SB - 1, sx + ZL_SB, ly + ZL_SB, NUG_BLACK);
		nug_fill(win, sx, ly + zl_h - ZL_SB, sx + ZL_SB, ly + zl_h - ZL_SB + 1, NUG_BLACK);
		nug_fill(win, sx + 1, ty, sx + ZL_SB - 1, ty + th, NUG_WHITE);
		draw_rect(sx, ty, ZL_SB, th);
		for (k = 0; k < 4; k++) {
			nug_fill(win, sx + 8 - k, ly + 5 + k, sx + 9 + k, ly + 6 + k, NUG_BLACK);
			nug_fill(win, sx + 8 - k, ly + zl_h - 6 - k, sx + 9 + k, ly + zl_h - 5 - k, NUG_BLACK);
		}
	}
	draw_action(0, ST_BTN_Y, "Set Clock", H_SET);
}

static void draw_sound_page(void)
{
	int i;

	draw_txt(ST_CX, SND_ROW3, "Volume:", NUG_TEXT_BLACK);
	nug_fill(win, ST_CX + SX - 2, SND_ROW3 - 2, ST_CX + SX + 28, SND_ROW3 + font_h + 2,
		 vol_pick ? NUG_WHITE : NUG_BLACK);
	draw_rect(ST_CX + SX - 2, SND_ROW3 - 2, 30, font_h + 4);
	draw_txt(ST_CX + SX + 13 - str_w("Off") / 2, SND_ROW3, "Off",
		 vol_pick ? NUG_TEXT_BLACK : NUG_TEXT_WHITE);
	for (i = 1; i <= 7; i++) {
		int bx = ST_CX + VX + (i - 1) * 20, bh = 4 + i * 2;
		int by = SND_ROW3 + font_h + 1 - bh;
		nug_fill(win, bx, by, bx + 14, by + bh, i <= vol_pick ? NUG_BLACK : NUG_WHITE);
		draw_rect(bx, by, 14, bh);
	}
	draw_txt(ST_CX, SND_ROW4, "Alert:", NUG_TEXT_BLACK);
	nug_fill(win, ST_CX + SX - 2, SND_ROW4 - 3, ST_CX + SX - 2 + AW, SND_ROW4 + font_h + 3, NUG_WHITE);
	draw_rect(ST_CX + SX - 2, SND_ROW4 - 3, AW, font_h + 6);
	draw_txt(ST_CX + SX + 6, SND_ROW4, alert_names[alert_pick], NUG_TEXT_BLACK);
	draw_txt(ST_CX + SX - 2 + AW + 8, SND_ROW4, "(click: the next)", NUG_TEXT_BLACK);
	draw_txt(ST_CX, SND_MSG_Y, msg, NUG_TEXT_BLACK);
}

static int spin_get(int id)
{
	return id == NF_WAIT ? wait_pick : cfg_pick[saver_kind_pick][id - NF_PARAM];
}

static void spin_step(int id, int dir)
{
	int v = spin_get(id) + dir;
	int lo = id == NF_WAIT ? 0 : saver_param_min(saver_kind_pick, id - NF_PARAM);
	int hi = id == NF_WAIT ? 1440 : saver_param_max(saver_kind_pick, id - NF_PARAM);
	if (v < lo) v = lo;
	if (v > hi) v = hi;
	if (id == NF_WAIT) wait_pick = v;
	else cfg_pick[saver_kind_pick][id - NF_PARAM] = v;
}

static void draw_spin(int field_x, int ry, int id)
{
	int x = ST_CX + field_x, sp_h = font_h + 6, d, k;
	char b[12];

	nug_fill(win, x, ry, x + SP_W, ry + sp_h, NUG_WHITE);
	draw_rect(x, ry, SP_W, sp_h);
	put_num(b, spin_get(id), 0);
	draw_txt(x + 4, ry + 3, b, NUG_TEXT_BLACK);
	for (d = 0; d < 2; d++) {
		int bx = x + SP_W + d * SP_B;
		nug_fill(win, bx, ry, bx + SP_B, ry + sp_h, NUG_WHITE);
		draw_rect(bx, ry, SP_B, sp_h);
		for (k = 0; k < 5; k++) {
			if (!d)
				nug_fill(win, bx + 10 - k, ry + 4 + k, bx + 11 + k, ry + 5 + k, NUG_BLACK);
			else
				nug_fill(win, bx + 10 - k, ry + 13 - k, bx + 11 + k, ry + 14 - k, NUG_BLACK);
		}
		record_hit(bx, ry, bx + SP_B, ry + sp_h, d ? SH_SPDN : SH_SPUP, id);
	}
}

static void draw_saver_page(void)
{
	int i, sv_rh = font_h + 2, sv_h = SV_LIST_N * sv_rh + 4;
	int lx = ST_CX, ly = SV_LIST_Y, sx = lx + SV_LIST_W - SV_SB;
	int set_y = SV_LIST_Y + sv_h + 4, par_y = set_y + font_h + 8;

	draw_txt(ST_CX, SV_WAIT_Y + 3, "Wait:", NUG_TEXT_BLACK);
	draw_spin(40, SV_WAIT_Y, NF_WAIT);
	draw_txt(ST_CX + 146, SV_WAIT_Y + 3, "minutes (0 = never)", NUG_TEXT_BLACK);

	nug_fill(win, lx, ly, lx + SV_LIST_W, ly + sv_h, NUG_WHITE);
	draw_rect(lx, ly, SV_LIST_W, sv_h);
	for (i = 0; i < NSAVER; i++) {
		int ry = ly + 2 + i * sv_rh;
		if (i == saver_kind_pick) {
			nug_fill(win, lx + 1, ry, sx, ry + sv_rh - 1, NUG_BLACK);
			draw_txt(lx + 6, ry + 1, saver_name(i), NUG_TEXT_WHITE);
		} else {
			draw_txt(lx + 6, ry + 1, saver_name(i), NUG_TEXT_BLACK);
		}
	}
	draw_rect(sx, ly, SV_SB, sv_h);
	nug_fill(win, sx + 1, ly + SV_SB, sx + SV_SB - 1, ly + sv_h - SV_SB, NUG_GRAY);
	nug_fill(win, sx, ly + SV_SB - 1, sx + SV_SB, ly + SV_SB, NUG_BLACK);
	nug_fill(win, sx, ly + sv_h - SV_SB, sx + SV_SB, ly + sv_h - SV_SB + 1, NUG_BLACK);
	for (i = 0; i < 4; i++) {
		nug_fill(win, sx + 8 - i, ly + 5 + i, sx + 9 + i, ly + 6 + i, NUG_BLACK);
		nug_fill(win, sx + 8 - i, ly + sv_h - 6 - i, sx + 9 + i, ly + sv_h - 5 - i, NUG_BLACK);
	}
	draw_action(SV_PREVIEW_X, SV_LIST_Y, "Preview", H_PREVIEW);
	draw_heading(0, set_y, "Settings");
	nug_fill(win, ST_CX, set_y + font_h + 2, ST_CX + ST_CW, set_y + font_h + 3, NUG_BLACK);
	for (i = 0; i < SAVER_MAX_PAR; i++) {
		int py = par_y + i * SV_PAR_DY;
		draw_txt(ST_CX, py + 3, saver_param_name(saver_kind_pick, i), NUG_TEXT_BLACK);
		draw_spin(126, py, NF_PARAM + i);
	}
}

static void draw_mouse_page(void)
{
	int i, y = 32, rh = row_h();
	draw_heading(0, y, "Mouse speed");
	y += rh;
	for (i = 0; i < NMOUSE; i++) {
		draw_radio(0, y, mouse_pick == i, mouse_speed_name(i), SH_MSPEED, i);
		y += rh;
	}
}

static void draw_dock_page(void)
{
	static const char *const dl[3] = { "Maximize", "Minimize", "Window Shade" };
	static const int dv[3] = { DBL_MAX, DBL_MIN, DBL_SHADE };
	int rh = row_h(), y = 28, x, j;

	draw_checkbox(0, y, dock_auto_pick, "Auto-hide the dock", SH_DOCKAUTO, 0);
	y += rh;
	draw_checkbox(0, y, dock_peek_pick, "Show dock briefly when minimizing", SH_DOCKPEEK, 0);
	y += rh + 9;
	draw_heading(0, y, "Double-click title bar");
	y += rh + 2;
	for (x = 0, j = 0; j < 3; j++) {
		draw_radio(x, y, dbl_pick == dv[j], dl[j], SH_DBL, dv[j]);
		x += 20 + str_w(dl[j]) + 6;
	}
	y += rh + 9;
	draw_heading(0, y, "Dock activate modifier");
	y += rh + 2;
	for (x = 0, j = DOCK_MOD_NONE; j <= DOCK_MOD_SHIFT; j++) {
		const char *lab = dock_mod_name(j);
		draw_radio(x, y, dock_mod_pick == j, lab, SH_DOCKMOD, j);
		x += 20 + str_w(lab) + 6;
	}
}

static int net_field_y(int i) { return 56 + i * 24; }

static void draw_net_page(void)
{
	static const char *const flab[2][NWF_N] = {
		{ "IP Address:", "Router:", "DNS:" },
		{ "Local IP:", "Peer IP:", "DNS:" }
	};
	int i;

	draw_radio(0, 32, net_type_pick == NW_ETH, "Ethernet", SH_NETTYPE, NW_ETH);
	draw_radio(88, 32, net_type_pick == NW_SLIP, "SLIP", SH_NETTYPE, NW_SLIP);
	if (net_type_pick == NW_SLIP) {
		draw_radio(154, 32, net_speed_pick == 9600, "9600", SH_NETSPD, 9600);
		draw_radio(216, 32, net_speed_pick == 19200, "19200", SH_NETSPD, 19200);
	}
	for (i = 0; i < NWF_N; i++) {
		int y = net_field_y(i);
		char *s = net_fld[net_type_pick][i];
		draw_txt(ST_CX, y + 3, flab[net_type_pick][i], NUG_TEXT_BLACK);
		nug_fill(win, ST_CX + 86, y, ST_CX + 266, y + 18, NUG_WHITE);
		draw_rect(ST_CX + 86, y, 180, 18);
		draw_txt(ST_CX + 91, y + 3, s, NUG_TEXT_BLACK);
		if (i == net_focus) {
			int cx = ST_CX + 91 + str_w(s);
			nug_fill(win, cx, y + 2, cx + 1, y + 16, NUG_BLACK);
		}
	}
	draw_checkbox(0, 132, net_auto_pick, "Auto-connect to network on boot", SH_NETAUTO, 0);
	draw_action(0, 156, "Connect", H_NET_CONN);
	draw_action(122, 156, "Disconnect", H_NET_DISC);
	draw_txt(ST_CX, 184, net_status, NUG_TEXT_BLACK);
}

static void draw_desk_page(void)
{
	int y = 32, rh = row_h();

	draw_heading(0, y, "Wallpaper");
	y += rh + 2;
	draw_action(0, y, "Wallpaper...", H_WALL);
	y += ACT_H + 14;
	draw_checkbox(0, y, autoboot_pick, "Boot into NugDesk on startup", SH_AUTOBOOT, 0);
	y += rh + 10;
	draw_heading(0, y, "NugLaunch");
	y += rh + 2;
	draw_action(0, y, "Reset NugLaunch", H_NLRESET);
	y += ACT_H + 6;
	draw_txt(ST_CX, y, msg, NUG_TEXT_BLACK);
}

static void draw(void)
{
	int i;
	const char *name = page_name(page);

	nhits = 0;
	nug_fill(win, 0, 0, ST_W, ST_H, NUG_WHITE);
	/* Left sidebar list */
	for (i = 0; i < NPG; i++) {
		int y = ST_ITEM_Y0 + i * ST_ITEM_H;
		if (i == page) {
			nug_fill(win, 4, y, ST_SIDE_W - 4, y + ST_ITEM_H - 2, NUG_BLACK);
			draw_txt(12, y + 3, page_name(i), NUG_TEXT_WHITE);
		} else {
			draw_txt(12, y + 3, page_name(i), NUG_TEXT_BLACK);
		}
		record_hit(0, y, ST_SIDE_W, y + ST_ITEM_H, SH_PAGE, i);
	}
	nug_fill(win, ST_SIDE_W, 0, ST_SIDE_W + 1, ST_H, NUG_BLACK);

	/* Page title (bold) + rule */
	draw_txt(ST_CX, 8, name, NUG_TEXT_BLACK);
	draw_txt(ST_CX + 1, 8, name, NUG_TEXT_BLACK);
	nug_fill(win, ST_CX, 24, ST_W - 12, 25, NUG_BLACK);

	switch (page) {
	case PG_TIME:  draw_time_page(); break;
	case PG_SOUND: draw_sound_page(); break;
	case PG_SAVER: draw_saver_page(); break;
	case PG_MOUSE: draw_mouse_page(); break;
	case PG_DOCK:  draw_dock_page(); break;
	case PG_NET:   draw_net_page(); break;
	default:       draw_desk_page(); break;
	}

	draw_bottom_btn(0);
	draw_bottom_btn(1);
	nug_show();
}

static int handle_click(int x, int y)
{
	int i;

	/* Open timezone dropdown captures clicks first */
	if (page == PG_TIME && zopen) {
		int zl_rh = font_h + 4, lx = ST_CX + ZL_X, ly = ROWZ + font_h + 3;
		int zl_h = ZL_N * zl_rh + 2, sx = lx + ZW - ZL_SB;
		if (x >= lx && x < lx + ZW && y >= ly && y < ly + zl_h) {
			if (x >= sx) {
				if (y < ly + ZL_SB && ztop > 0) ztop--;
				else if (y >= ly + zl_h - ZL_SB && ztop < NTZ - ZL_N) ztop++;
				else {
					int t = (y - ly - ZL_SB) * (NTZ - ZL_N) / (zl_h - 2 * ZL_SB);
					if (t < 0) t = 0;
					if (t > NTZ - ZL_N) t = NTZ - ZL_N;
					ztop = t;
				}
			} else {
				int k = (y - ly - 1) / zl_rh;
				if (k >= 0 && k < ZL_N && ztop + k < NTZ) {
					tz_pick = zsel = ztop + k;
					zopen = 0;
				}
			}
			draw();
			return 0;
		}
		zopen = 0;
		draw();
		return 0;
	}

	/* Cancel / OK buttons */
	if (y >= ST_BTN_Y && y < ST_BTN_Y + ST_BTN_H) {
		if (x >= ST_CANCEL_X && x < ST_CANCEL_X + ST_BTN_W)
			return 1;
		if (x >= ST_OK_X && x < ST_OK_X + ST_BTN_W) {
			save_prefs();
			return 1;
		}
	}

	/* Recorded hit targets (sidebar, radios, checkboxes, spin buttons, actions) */
	for (i = 0; i < nhits; i++) {
		struct st_hit *h = &hits[i];
		if (x < h->x0 || x >= h->x1 || y < h->y0 || y >= h->y1)
			continue;
		switch (h->kind) {
		case SH_PAGE:
			if (page != h->val) {
				page = h->val;
				zopen = 0;
				msg[0] = 0;
				draw();
			}
			return 0;
		case SH_MSPEED:   mouse_pick = h->val; draw(); return 0;
		case SH_AUTOBOOT: autoboot_pick = !autoboot_pick; draw(); return 0;
		case SH_DOCKAUTO: dock_auto_pick = !dock_auto_pick; draw(); return 0;
		case SH_DOCKPEEK: dock_peek_pick = !dock_peek_pick; draw(); return 0;
		case SH_DBL:      dbl_pick = h->val; draw(); return 0;
		case SH_DOCKMOD:  dock_mod_pick = h->val; draw(); return 0;
		case SH_NETTYPE:  net_type_pick = h->val; draw(); return 0;
		case SH_NETSPD:   net_speed_pick = h->val; draw(); return 0;
		case SH_NETAUTO:  net_auto_pick = !net_auto_pick; draw(); return 0;
		case SH_SPUP:     spin_step(h->val, 1); draw(); return 0;
		case SH_SPDN:     spin_step(h->val, -1); draw(); return 0;
		case SH_ACT:
			if (h->val == H_SET) {
				set_local(secs_of(&dt));
				dt_edited = 0;
				strcpy(msg, "Clock set.");
				draw();
			} else if (h->val == H_WALL) {
				nug_launch("Wallpaper");
			} else if (h->val == H_NET) {
				nug_launch("Network");
			} else if (h->val == H_NET_CONN) {
				save_net_prefs();
				if (net_type_pick == NW_ETH)
					run_net_cmd("/bin/eth-up", net_fld[NW_ETH][NWF_ADDR],
						    net_fld[NW_ETH][NWF_ROUTER], net_fld[NW_ETH][NWF_DNS]);
				else
					run_net_cmd("/bin/net-up", net_fld[NW_SLIP][NWF_ADDR],
						    net_fld[NW_SLIP][NWF_ROUTER], net_fld[NW_SLIP][NWF_DNS]);
				check_net_live();
				nug_reload(NUG_RELOAD_NET);
				draw();
			} else if (h->val == H_NET_DISC) {
				run_net_cmd("/sbin/ifconfig", "eth0", "down", NULL);
				run_net_cmd("/sbin/ifconfig", "sl0", "down", NULL);
				check_net_live();
				nug_reload(NUG_RELOAD_NET);
				draw();
			} else if (h->val == H_PREVIEW) {
				nug_sysctl(NUG_SYSCTL_PREVIEW_SAVER, saver_kind_pick);
			} else if (h->val == H_NLRESET) {
				nug_sysctl(NUG_SYSCTL_RESET_NUGLAUNCH, 0);
				strcpy(msg, "NugLaunch history cleared.");
				draw();
			}
			return 0;
		}
	}

	/* Page-specific controls */
	if (page == PG_TIME) {
		/* Date/Time part selection */
		for (i = 0; i < NP; i++) {
			int ry = i <= P_YEAR ? ROW1 : ROW2;
			if (x >= dt_px[i] && x < dt_px[i] + dt_pw[i] && y >= ry - 2 && y < ry + font_h + 4) {
				dt_sel = i;
				draw();
				return 0;
			}
		}
		/* Up / Down stepper arrows */
		if (x >= ST_CX + AX && x < ST_CX + AX + 20) {
			if (y >= ROW1 - 4 && y < ROW1 + 17) { step_part(1); draw(); return 0; }
			if (y >= ROW1 + 19 && y < ROW1 + 40) { step_part(-1); draw(); return 0; }
		}
		/* Timezone box */
		if (x >= ST_CX + PX - 4 && x < ST_CX + PX - 4 + ZW && y >= ROWZ - 3 && y < ROWZ + font_h + 3) {
			zopen = 1;
			zsel = tz_pick;
			ztop = tz_pick - ZL_N / 2;
			if (ztop < 0) ztop = 0;
			if (ztop > NTZ - ZL_N) ztop = NTZ - ZL_N;
			draw();
			return 0;
		}
		/* Internet time checkbox */
		if (x >= ST_CX && x < ST_W - 12 && y >= ROWA - 2 && y < ROWA + font_h + 4) {
			tz_auto_pick = !tz_auto_pick;
			if (tz_auto_pick) {
				pid_t pid = vfork();
				if (pid == 0) {
					execl("/bin/sntp", "sntp", "pool.ntp.org", (char *)0);
					_exit(127);
				}
			}
			draw();
			return 0;
		}
	} else if (page == PG_SOUND) {
		/* Off button + 7 volume bars */
		if (y >= SND_ROW3 - 4 && y < SND_ROW3 + font_h + 4) {
			if (x >= ST_CX + SX - 2 && x < ST_CX + SX + 28) {
				vol_pick = 0;
				nug_sysctl(NUG_SYSCTL_VOLUME, 0);
				draw();
				return 0;
			}
			for (i = 1; i <= 7; i++) {
				int bx = ST_CX + VX + (i - 1) * 20;
				if (x >= bx - 2 && x < bx + 16) {
					vol_pick = i;
					nug_sysctl(NUG_SYSCTL_VOLUME, i);
					nug_beep();
					draw();
					return 0;
				}
			}
		}
		/* Alert sound cycler */
		if (x >= ST_CX + SX - 2 && x < ST_CX + SX - 2 + AW &&
		    y >= SND_ROW4 - 3 && y < SND_ROW4 + font_h + 3) {
			alert_pick = (alert_pick + 1) % NALERT;
			if (alert_pick < NALERT - 1)
				nug_beep();
			draw();
			return 0;
		}
	} else if (page == PG_SAVER) {
		int sv_rh = font_h + 2, sv_h = SV_LIST_N * sv_rh + 4;
		if (x >= ST_CX && x < ST_CX + SV_LIST_W - SV_SB && y >= SV_LIST_Y && y < SV_LIST_Y + sv_h) {
			int idx = (y - SV_LIST_Y - 2) / sv_rh;
			if (idx >= 0 && idx < NSAVER) {
				saver_kind_pick = idx;
				draw();
			}
		}
	} else if (page == PG_NET) {
		for (i = 0; i < NWF_N; i++) {
			int fy = net_field_y(i);
			if (x >= ST_CX + 86 && x < ST_CX + 266 && y >= fy && y < fy + 18) {
				net_focus = i;
				draw();
				return 0;
			}
		}
	}
	return 0;
}

int main(void)
{
	struct nug_event e;

	if (nug_init() < 0)
		return 1;
	font_h = nug_font_h(NUG_SYSTEM);
	init_defaults();
	load_prefs();
	nug_about("Settings\nSystem Settings for Nugget Linux.");
	win = nug_window(ST_W, ST_H, NUG_REDRAWS, "Settings");
	if (win < 0)
		return 1;
	draw();

	for (;;) {
		int r = nug_event(&e, page == PG_TIME && !dt_edited ? 1000 : -1);
		if (r < 0)
			break;
		if (r == 0) {
			if (page == PG_TIME && !dt_edited) {
				struct date cur;
				date_of(time(NULL), &cur);
				if (cur.min != dt.min || cur.hour != dt.hour || cur.mday != dt.mday) {
					dt = cur;
					draw();
				}
			}
			continue;
		}
		if (e.type == NUG_CLOSED)
			break;
		if (e.type == NUG_EXPOSE) {
			draw();
		} else if (e.type == NUG_DOWN) {
			if (handle_click(e.x, e.y))
				break;
		} else if (e.type == NUG_KEY) {
			if (e.n == 1 && e.key[0] == 0x1b) {
				if (zopen) { zopen = 0; draw(); }
				else break;
			} else if (e.n == 1 && (e.key[0] == '\r' || e.key[0] == '\n')) {
				save_prefs();
				break;
			} else if (page == PG_TIME) {
				if (e.n == 1 && e.key[0] == '\t') {
					dt_sel = (dt_sel + 1) % NP;
					draw();
				} else if (e.n == 3 && e.key[0] == 0x1b && e.key[1] == '[') {
					if (e.key[2] == 'A') { step_part(1); draw(); }
					else if (e.key[2] == 'B') { step_part(-1); draw(); }
					else if (e.key[2] == 'C') { dt_sel = (dt_sel + 1) % NP; draw(); }
					else if (e.key[2] == 'D') { dt_sel = (dt_sel + NP - 1) % NP; draw(); }
				}
			} else if (page == PG_NET && e.n == 1) {
				unsigned char ch = (unsigned char)e.key[0];
				if (ch == '\t') {
					net_focus = (net_focus + 1) % NWF_N;
					draw();
				} else {
					char *s = net_fld[net_type_pick][net_focus];
					int l = strlen(s);
					if ((ch == 8 || ch == 127) && l > 0) {
						s[l - 1] = 0;
						draw();
					} else if (((ch >= '0' && ch <= '9') || ch == '.') && l < 15) {
						s[l] = (char)ch;
						s[l + 1] = 0;
						draw();
					}
				}
			}
		}
	}
	return 0;
}
