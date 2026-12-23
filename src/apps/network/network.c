/*
 * Network: Ethernet / SLIP / BlueSCSI v2 Wi-Fi control panel.
 * Standalone NugDesk SDK app (nugapp.h).
 * Reads/writes /root/.config/nugdesk/network and notifies nugdesk via nug_reload(NUG_RELOAD_NET).
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "nugapp.h"

#define NW_W	340
#define NW_H	282
#define NBTN_W	84
#define NBTN_H	20
#define NBTN_Y	(NW_H - 30)

enum { TAB_ETH = 0, TAB_SLIP = 1, TAB_WIFI = 2 };
enum { F_ADDR = 0, F_ROUTER = 1, F_DNS = 2, NF = 3 };

/* BlueSCSI v2 DaynaPORT Wi-Fi ioctls (mirrors dayna.c) */
#define DAYNA_IOCTL_WIFI_INFO	(SIOCDEVPRIVATE + 0)
#define DAYNA_IOCTL_WIFI_SCAN	(SIOCDEVPRIVATE + 1)
#define DAYNA_IOCTL_WIFI_JOIN	(SIOCDEVPRIVATE + 2)
#define DAYNA_WIFI_MAX_NETS	10

struct dayna_wifi_entry {
	char ssid[64];
	uint8_t bssid[6];
	int8_t rssi;
	uint8_t channel;
	uint8_t flags;
	uint8_t _pad;
} __attribute__((packed));

struct dayna_wifi_scan {
	uint16_t count;
	struct dayna_wifi_entry entries[DAYNA_WIFI_MAX_NETS];
} __attribute__((packed));

struct dayna_wifi_join {
	char ssid[64];
	char key[64];
	uint8_t channel;
	uint8_t _pad;
} __attribute__((packed));

static int win;
static int active_tab = TAB_WIFI;
static int conn_type = TAB_ETH;		/* saved connection mode: TAB_ETH or TAB_SLIP */
static int slip_speed = 9600;
static int auto_conn = 1;
static char fld_buf[2][NF][20];
static int focus_f = 0;

/* Wi-Fi state */
static char wifi_ssid[64];
static char wifi_pass[64];
static int wifi_focus = 0;		/* 0 = SSID, 1 = Password */
static struct dayna_wifi_scan wifi_scan;
static int wifi_sel = -1;
static int wifi_top = 0;
static char wifi_live[64] = "Wi-Fi: (unknown)";
static char status_msg[72] = "Not connected.";

static const int bx[3] = { 12, (NW_W - NBTN_W) / 2, NW_W - 12 - NBTN_W };

static int field_y(int i) { return 48 + i * 26; }

#define WL_X	14
#define WL_Y	40
#define WL_W	(NW_W - 28)
#define WL_ROW	14
#define WL_VIS	5
#define WL_H	(WL_ROW * WL_VIS + 4)
#define WF_SSID_Y	(WL_Y + WL_H + 8)
#define WF_PASS_Y	(WF_SSID_Y + 24)
#define WF_AUTO_Y	(WF_PASS_Y + 28)

static void init_fields(void)
{
	strcpy(fld_buf[TAB_ETH][F_ADDR], "192.168.1.250");
	strcpy(fld_buf[TAB_ETH][F_ROUTER], "192.168.1.1");
	strcpy(fld_buf[TAB_ETH][F_DNS], "1.1.1.1");
	strcpy(fld_buf[TAB_SLIP][F_ADDR], "10.0.2.15");
	strcpy(fld_buf[TAB_SLIP][F_ROUTER], "10.0.2.2");
	strcpy(fld_buf[TAB_SLIP][F_DNS], "1.1.1.1");
	wifi_ssid[0] = 0;
	wifi_pass[0] = 0;
}

static void load_prefs(void)
{
	static const char *const key[2][NF] = {
		{ "eth.address=", "eth.router=", "eth.dns=" },
		{ "slip.address=", "slip.peer=", "slip.dns=" }
	};
	char buf[768], *l, *e;
	int fd = open("/root/.config/nugdesk/network", O_RDONLY), n, t, i;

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
		if (!strcmp(l, "type=slip")) { conn_type = TAB_SLIP; active_tab = TAB_SLIP; }
		else if (!strcmp(l, "type=ethernet")) { conn_type = TAB_ETH; active_tab = TAB_WIFI; }
		else if (!strcmp(l, "autoconnect=0")) auto_conn = 0;
		else if (!strcmp(l, "autoconnect=1")) auto_conn = 1;
		else if (!strncmp(l, "slip.speed=", 11))
			slip_speed = !strcmp(l + 11, "19200") ? 19200 : 9600;
		else if (!strncmp(l, "wifi.ssid=", 10)) {
			strncpy(wifi_ssid, l + 10, sizeof(wifi_ssid) - 1);
			wifi_ssid[sizeof(wifi_ssid) - 1] = 0;
		} else if (!strncmp(l, "wifi.pass=", 10)) {
			strncpy(wifi_pass, l + 10, sizeof(wifi_pass) - 1);
			wifi_pass[sizeof(wifi_pass) - 1] = 0;
		}
		for (t = 0; t < 2; t++)
			for (i = 0; i < NF; i++) {
				int kl = strlen(key[t][i]);
				if (!strncmp(l, key[t][i], kl)) {
					strncpy(fld_buf[t][i], l + kl, 15);
					fld_buf[t][i][15] = 0;
				}
			}
	}
}

static void save_prefs(void)
{
	char out[768], *p = out;
	int fd;

	mkdir("/root/.config", 0755);
	mkdir("/root/.config/nugdesk", 0755);
	p += strlen(strcpy(p, conn_type == TAB_SLIP ? "type=slip\n" : "type=ethernet\n"));
	p += strlen(strcpy(p, auto_conn ? "autoconnect=1\n" : "autoconnect=0\n"));
	p += strlen(strcpy(p, "eth.address=")); p += strlen(strcpy(p, fld_buf[TAB_ETH][F_ADDR])); *p++ = '\n';
	p += strlen(strcpy(p, "eth.router="));  p += strlen(strcpy(p, fld_buf[TAB_ETH][F_ROUTER])); *p++ = '\n';
	p += strlen(strcpy(p, "eth.dns="));     p += strlen(strcpy(p, fld_buf[TAB_ETH][F_DNS])); *p++ = '\n';
	p += strlen(strcpy(p, "slip.address=")); p += strlen(strcpy(p, fld_buf[TAB_SLIP][F_ADDR])); *p++ = '\n';
	p += strlen(strcpy(p, "slip.peer="));    p += strlen(strcpy(p, fld_buf[TAB_SLIP][F_ROUTER])); *p++ = '\n';
	p += strlen(strcpy(p, "slip.dns="));     p += strlen(strcpy(p, fld_buf[TAB_SLIP][F_DNS])); *p++ = '\n';
	p += strlen(strcpy(p, slip_speed == 19200 ? "slip.speed=19200\n" : "slip.speed=9600\n"));
	if (wifi_ssid[0]) {
		p += strlen(strcpy(p, "wifi.ssid=")); p += strlen(strcpy(p, wifi_ssid)); *p++ = '\n';
		p += strlen(strcpy(p, "wifi.pass=")); p += strlen(strcpy(p, wifi_pass)); *p++ = '\n';
	}

	fd = open("/root/.config/nugdesk/network", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		write(fd, out, p - out);
		close(fd);
		strcpy(status_msg, "Saved network settings.");
	} else {
		strcpy(status_msg, "Could not save settings.");
	}
}

static int dayna_ioctl_call(unsigned long cmd, void *arg)
{
	struct ifreq ifr;
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	int r;

	if (s < 0)
		return -1;
	memset(&ifr, 0, sizeof(ifr));
	strcpy(ifr.ifr_name, "eth0");
	ifr.ifr_data = (char *)arg;
	r = ioctl(s, cmd, &ifr);
	close(s);
	return r;
}

static void check_wifi_live(void)
{
	struct dayna_wifi_entry ent;

	memset(&ent, 0, sizeof(ent));
	if (dayna_ioctl_call(DAYNA_IOCTL_WIFI_INFO, &ent) == 0) {
		if (ent.ssid[0]) {
			snprintf(wifi_live, sizeof(wifi_live), "Wi-Fi: %.34s (%d dBm)",
				 ent.ssid, (int)ent.rssi);
		} else {
			strcpy(wifi_live, "Wi-Fi: Not joined");
		}
	} else {
		strcpy(wifi_live, "Wi-Fi: No BlueSCSI DaynaPORT");
	}
}

static void check_live(void)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	const char *ifs[2] = { "eth0", "sl0" };
	int i;

	if (s >= 0) {
		strcpy(status_msg, "Not connected.");
		for (i = 0; i < 2; i++) {
			struct ifreq ifr;
			memset(&ifr, 0, sizeof(ifr));
			strcpy(ifr.ifr_name, ifs[i]);
			if (ioctl(s, SIOCGIFFLAGS, &ifr) == 0 && (ifr.ifr_flags & IFF_UP)) {
				if (ioctl(s, SIOCGIFADDR, &ifr) == 0) {
					struct sockaddr_in *sa = (struct sockaddr_in *)&ifr.ifr_addr;
					char *ip = inet_ntoa(sa->sin_addr);
					strcpy(status_msg, i == 0 ? "Ethernet up: " : "SLIP up: ");
					strncat(status_msg, ip, sizeof(status_msg) - strlen(status_msg) - 1);
					break;
				}
			}
		}
		close(s);
	}
	check_wifi_live();
}

static void run_cmd(const char *prog, const char *a1, const char *a2, const char *a3)
{
	pid_t pid = vfork();
	if (pid == 0) {
		execl(prog, prog, a1, a2, a3, (char *)0);
		_exit(127);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

static void draw(void);

static void do_wifi_scan(void)
{
	strcpy(status_msg, "Scanning Wi-Fi networks...");
	draw();
	memset(&wifi_scan, 0, sizeof(wifi_scan));
	if (dayna_ioctl_call(DAYNA_IOCTL_WIFI_SCAN, &wifi_scan) == 0) {
		wifi_sel = wifi_scan.count > 0 ? 0 : -1;
		wifi_top = 0;
		snprintf(status_msg, sizeof(status_msg), "Found %u Wi-Fi network(s).",
			 (unsigned)wifi_scan.count);
	} else {
		strcpy(status_msg, "Wi-Fi scan failed (check BlueSCSI NE*).");
	}
	check_wifi_live();
}

static void do_wifi_join(void)
{
	struct dayna_wifi_join req;
	struct dayna_wifi_entry ent;
	int step;

	if (!wifi_ssid[0]) {
		strcpy(status_msg, "Enter or select a Wi-Fi SSID first.");
		return;
	}
	conn_type = TAB_ETH;
	save_prefs();
	strcpy(status_msg, "Joining Wi-Fi...");
	draw();

	/* Quiet eth0 polling while BlueSCSI's CYW43 performs the WPA2 handshake */
	run_cmd("/sbin/ifconfig", "eth0", "down", NULL);

	memset(&req, 0, sizeof(req));
	strncpy(req.ssid, wifi_ssid, sizeof(req.ssid) - 1);
	strncpy(req.key, wifi_pass, sizeof(req.key) - 1);
	if (wifi_sel >= 0 && wifi_sel < (int)wifi_scan.count &&
	    strcmp(wifi_scan.entries[wifi_sel].ssid, wifi_ssid) == 0)
		req.channel = wifi_scan.entries[wifi_sel].channel;

	if (dayna_ioctl_call(DAYNA_IOCTL_WIFI_JOIN, &req) == 0) {
		int joined = 0;

		/* Let CYW43 finish the WPA2 handshake undisturbed for 10s first */
		for (step = 1; step <= 5; step++) {
			sleep(2);
			snprintf(status_msg, sizeof(status_msg), "Joining Wi-Fi... (%ds)", step * 2);
			draw();
		}
		for (step = 0; step < 3; step++) {
			if (step > 0) {
				sleep(4);
				snprintf(status_msg, sizeof(status_msg), "Joining Wi-Fi... (%ds)",
					 10 + step * 4);
				draw();
			}
			memset(&ent, 0, sizeof(ent));
			if (dayna_ioctl_call(DAYNA_IOCTL_WIFI_INFO, &ent) == 0 && ent.ssid[0]) {
				joined = 1;
				break;
			}
		}
		conn_type = TAB_ETH;
		run_cmd("/bin/eth-up", fld_buf[TAB_ETH][F_ADDR],
			fld_buf[TAB_ETH][F_ROUTER], fld_buf[TAB_ETH][F_DNS]);
		check_live();
		if (!joined)
			strcpy(status_msg, "Timed out waiting for Wi-Fi (check password).");
		nug_reload(NUG_RELOAD_NET);
	} else {
		run_cmd("/bin/eth-up", fld_buf[TAB_ETH][F_ADDR],
			fld_buf[TAB_ETH][F_ROUTER], fld_buf[TAB_ETH][F_DNS]);
		strcpy(status_msg, "Wi-Fi join command failed.");
		check_wifi_live();
		nug_reload(NUG_RELOAD_NET);
	}
}

static void do_connect(void)
{
	if (conn_type == TAB_ETH) {
		run_cmd("/bin/eth-up", fld_buf[TAB_ETH][F_ADDR], fld_buf[TAB_ETH][F_ROUTER], fld_buf[TAB_ETH][F_DNS]);
	} else {
		run_cmd("/bin/net-up", fld_buf[TAB_SLIP][F_ADDR], fld_buf[TAB_SLIP][F_ROUTER], fld_buf[TAB_SLIP][F_DNS]);
	}
	check_live();
	nug_reload(NUG_RELOAD_NET);
}

static void do_disconnect(void)
{
	run_cmd("/sbin/ifconfig", "eth0", "down", NULL);
	run_cmd("/sbin/ifconfig", "sl0", "down", NULL);
	check_live();
	nug_reload(NUG_RELOAD_NET);
}

static void draw_radio(int x, int y, const char *label, int on)
{
	nug_frame(win, x, y + 2, x + 10, y + 12);
	if (on)
		nug_fill(win, x + 2, y + 4, x + 8, y + 10, NUG_BLACK);
	nug_text(win, x + 15, y, NUG_SYSTEM, NUG_TEXT_BLACK, label, strlen(label));
}

static void draw_checkbox(int x, int y, const char *label, int on)
{
	nug_frame(win, x, y + 1, x + 11, y + 12);
	if (on) {
		int k;
		for (k = 0; k < 9; k++) {
			nug_fill(win, x + 1 + k, y + 2 + k, x + 2 + k, y + 3 + k, NUG_BLACK);
			nug_fill(win, x + 9 - k, y + 2 + k, x + 10 - k, y + 3 + k, NUG_BLACK);
		}
	}
	nug_text(win, x + 18, y, NUG_SYSTEM, NUG_TEXT_BLACK, label, strlen(label));
}

static void draw_btn(int x, int y, int w, int h, const char *label, int def)
{
	nug_fill(win, x, y, x + w, y + h, NUG_WHITE);
	nug_frame(win, x, y, x + w, y + h);
	if (def)
		nug_frame(win, x - 2, y - 2, x + w + 2, y + h + 2);
	{
		int tw = nug_text_w(NUG_SYSTEM, label, strlen(label));
		nug_text(win, x + (w - tw) / 2, y + 4, NUG_SYSTEM, NUG_TEXT_BLACK, label, strlen(label));
	}
}

static void draw_wifi_tab(void)
{
	int i;
	char stars[65];

	/* Scanned networks list */
	nug_frame(win, WL_X, WL_Y, WL_X + WL_W, WL_Y + WL_H);
	if (wifi_scan.count == 0) {
		const char *msg = "Click Scan to find nearby Wi-Fi networks";
		nug_text(win, WL_X + 8, WL_Y + 28, NUG_MONO, NUG_TEXT_BLACK, msg, strlen(msg));
	} else {
		for (i = 0; i < WL_VIS && wifi_top + i < (int)wifi_scan.count; i++) {
			int idx = wifi_top + i;
			int ry = WL_Y + 2 + i * WL_ROW;
			char row[64];
			int sel = (idx == wifi_sel);

			snprintf(row, sizeof(row), "%-28.28s %4ddBm%s",
				 wifi_scan.entries[idx].ssid,
				 (int)wifi_scan.entries[idx].rssi,
				 (wifi_scan.entries[idx].flags & 1) ? " *" : "");
			if (sel)
				nug_fill(win, WL_X + 1, ry, WL_X + WL_W - 1, ry + WL_ROW, NUG_BLACK);
			nug_text(win, WL_X + 5, ry + 1, NUG_MONO,
				 sel ? NUG_CELLS_INVERSE : NUG_CELLS, row, strlen(row));
		}
	}

	/* SSID field */
	nug_text(win, 14, WF_SSID_Y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, "SSID:", 5);
	nug_frame(win, 88, WF_SSID_Y, NW_W - 14, WF_SSID_Y + 19);
	nug_text(win, 93, WF_SSID_Y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, wifi_ssid, strlen(wifi_ssid));
	if (wifi_focus == 0) {
		int cx = 93 + nug_text_w(NUG_SYSTEM, wifi_ssid, strlen(wifi_ssid));
		if (cx < NW_W - 18)
			nug_fill(win, cx, WF_SSID_Y + 2, cx + 1, WF_SSID_Y + 17, NUG_BLACK);
	}

	/* Password field (masked) */
	nug_text(win, 14, WF_PASS_Y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, "Password:", 9);
	nug_frame(win, 88, WF_PASS_Y, NW_W - 14, WF_PASS_Y + 19);
	{
		int plen = strlen(wifi_pass);
		if (plen > 32) plen = 32;
		memset(stars, '*', plen);
		stars[plen] = 0;
		nug_text(win, 93, WF_PASS_Y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, stars, plen);
		if (wifi_focus == 1) {
			int cx = 93 + nug_text_w(NUG_SYSTEM, stars, plen);
			if (cx < NW_W - 18)
				nug_fill(win, cx, WF_PASS_Y + 2, cx + 1, WF_PASS_Y + 17, NUG_BLACK);
		}
	}

	draw_checkbox(14, WF_AUTO_Y, "Auto-connect on boot", auto_conn);

	nug_fill(win, 12, NW_H - 76, NW_W - 12, NW_H - 75, NUG_BLACK);
	nug_text(win, 14, NW_H - 68, NUG_MONO, NUG_TEXT_BLACK, wifi_live, strlen(wifi_live));
	nug_text(win, 14, NW_H - 52, NUG_SYSTEM, NUG_TEXT_BLACK, status_msg, strlen(status_msg));

	draw_btn(bx[0], NBTN_Y, NBTN_W, NBTN_H, "Scan", 0);
	draw_btn(bx[1], NBTN_Y, NBTN_W, NBTN_H, "Save", 0);
	draw_btn(bx[2], NBTN_Y, NBTN_W, NBTN_H, "Join", 1);
}

static void draw(void)
{
	static const char *const flab[2][NF] = {
		{ "IP Address:", "Router:", "DNS:" },
		{ "Local IP:", "Peer IP:", "DNS:" }
	};
	int i;

	nug_fill(win, 0, 0, NW_W, NW_H, NUG_WHITE);
	draw_radio(14, 14, "Wi-Fi", active_tab == TAB_WIFI);
	draw_radio(78, 14, "Ethernet", active_tab == TAB_ETH);
	draw_radio(168, 14, "SLIP", active_tab == TAB_SLIP);
	if (active_tab == TAB_SLIP) {
		draw_radio(226, 14, "9600", slip_speed == 9600);
		draw_radio(280, 14, "19200", slip_speed == 19200);
	}

	if (active_tab == TAB_WIFI) {
		draw_wifi_tab();
		nug_show();
		return;
	}

	for (i = 0; i < NF; i++) {
		int y = field_y(i);
		char *s = fld_buf[active_tab][i];
		int l = strlen(s);
		nug_text(win, 16, y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, flab[active_tab][i], strlen(flab[active_tab][i]));
		nug_frame(win, 110, y, NW_W - 24, y + 19);
		nug_text(win, 115, y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, s, l);
		if (i == focus_f) {
			int cx = 115 + nug_text_w(NUG_SYSTEM, s, l);
			nug_fill(win, cx, y + 2, cx + 1, y + 17, NUG_BLACK);
		}
	}
	draw_checkbox(16, 129, "Auto-connect on boot", auto_conn);
	draw_checkbox(14, WF_AUTO_Y, "Auto-connect on boot", auto_conn);

	nug_fill(win, 12, NW_H - 76, NW_W - 12, NW_H - 75, NUG_BLACK);
	nug_text(win, 14, NW_H - 68, NUG_MONO, NUG_TEXT_BLACK, wifi_live, strlen(wifi_live));
	nug_text(win, 14, NW_H - 52, NUG_SYSTEM, NUG_TEXT_BLACK, status_msg, strlen(status_msg));

	draw_btn(bx[0], NBTN_Y, NBTN_W, NBTN_H, "Save", 0);
	draw_btn(bx[1], NBTN_Y, NBTN_W, NBTN_H, "Disconnect", 0);
	draw_btn(bx[2], NBTN_Y, NBTN_W, NBTN_H, "Connect", 1);
	nug_show();
}

int main(void)
{
	struct nug_event e;

	if (nug_init() < 0)
		return 1;
	init_fields();
	load_prefs();
	check_live();
	nug_about("Network\nEthernet, SLIP, and BlueSCSI v2 Wi-Fi settings.");
	win = nug_window(NW_W, NW_H, NUG_REDRAWS, "Network");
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
			int i;
			if (e.y >= 10 && e.y <= 32) {
				if (e.x >= 10 && e.x < 74) { active_tab = TAB_WIFI; conn_type = TAB_ETH; check_wifi_live(); }
				else if (e.x >= 74 && e.x < 164) { active_tab = TAB_ETH; conn_type = TAB_ETH; }
				else if (e.x >= 164 && e.x < 222) { active_tab = TAB_SLIP; conn_type = TAB_SLIP; }
				else if (active_tab == TAB_SLIP && e.x >= 222 && e.x < 278) slip_speed = 9600;
				else if (active_tab == TAB_SLIP && e.x >= 278) slip_speed = 19200;
				draw();
				continue;
			}
			if (active_tab == TAB_WIFI) {
				if (e.x >= WL_X && e.x <= WL_X + WL_W && e.y >= WL_Y && e.y <= WL_Y + WL_H) {
					int row = (e.y - WL_Y - 2) / WL_ROW;
					int idx = wifi_top + row;
					if (idx >= 0 && idx < (int)wifi_scan.count) {
						wifi_sel = idx;
						strncpy(wifi_ssid, wifi_scan.entries[idx].ssid, sizeof(wifi_ssid) - 1);
						wifi_ssid[sizeof(wifi_ssid) - 1] = 0;
						wifi_focus = 1;	/* jump straight to password */
						draw();
					}
					continue;
				}
				if (e.x >= 88 && e.x <= NW_W - 14 && e.y >= WF_SSID_Y && e.y <= WF_SSID_Y + 19) {
					wifi_focus = 0; draw(); continue;
				}
				if (e.x >= 88 && e.x <= NW_W - 14 && e.y >= WF_PASS_Y && e.y <= WF_PASS_Y + 19) {
					wifi_focus = 1; draw(); continue;
				}
				if (e.y >= WF_AUTO_Y - 3 && e.y <= WF_AUTO_Y + 16 && e.x >= 12 && e.x <= 240) {
					auto_conn = !auto_conn; draw(); continue;
				}
				if (e.y >= NBTN_Y && e.y <= NBTN_Y + NBTN_H) {
					if (e.x >= bx[0] && e.x <= bx[0] + NBTN_W) { do_wifi_scan(); draw(); }
					else if (e.x >= bx[1] && e.x <= bx[1] + NBTN_W) { save_prefs(); draw(); }
					else if (e.x >= bx[2] && e.x <= bx[2] + NBTN_W) { do_wifi_join(); draw(); }
				}
				continue;
			}
			for (i = 0; i < NF; i++) {
				int y = field_y(i);
				if (e.x >= 110 && e.x <= NW_W - 24 && e.y >= y && e.y <= y + 19) {
					focus_f = i;
					draw();
					break;
				}
			}
			if (e.y >= 126 && e.y <= 145 && e.x >= 12 && e.x <= 240) {
				auto_conn = !auto_conn;
				draw();
				continue;
			}
			if (e.y >= NBTN_Y && e.y <= NBTN_Y + NBTN_H) {
				if (e.x >= bx[0] && e.x <= bx[0] + NBTN_W) { save_prefs(); draw(); }
				else if (e.x >= bx[1] && e.x <= bx[1] + NBTN_W) { do_disconnect(); draw(); }
				else if (e.x >= bx[2] && e.x <= bx[2] + NBTN_W) { do_connect(); draw(); }
			}
		} else if (e.type == NUG_KEY) {
			if (active_tab == TAB_WIFI) {
				if (e.n == 3 && e.key[0] == 27 && e.key[1] == '[') {
					if (e.key[2] == 'A' && wifi_sel > 0) {
						wifi_sel--;
						if (wifi_sel < wifi_top) wifi_top = wifi_sel;
						strncpy(wifi_ssid, wifi_scan.entries[wifi_sel].ssid, sizeof(wifi_ssid) - 1);
						draw();
					} else if (e.key[2] == 'B' && wifi_sel + 1 < (int)wifi_scan.count) {
						wifi_sel++;
						if (wifi_sel >= wifi_top + WL_VIS) wifi_top = wifi_sel - WL_VIS + 1;
						strncpy(wifi_ssid, wifi_scan.entries[wifi_sel].ssid, sizeof(wifi_ssid) - 1);
						draw();
					}
					continue;
				}
				if (e.n == 1 && e.key[0] == '\t') {
					wifi_focus = 1 - wifi_focus;
					draw();
				} else if (e.n == 1 && (e.key[0] == '\r' || e.key[0] == '\n')) {
					do_wifi_join();
					draw();
				} else if (e.n == 1) {
					char *s = wifi_focus == 0 ? wifi_ssid : wifi_pass;
					int l = strlen(s);
					unsigned char ch = (unsigned char)e.key[0];
					if ((ch == 8 || ch == 127) && l > 0) {
						s[l - 1] = 0;
					} else if (ch >= 0x20 && ch <= 0x7e && l < 62) {
						s[l] = (char)ch;
						s[l + 1] = 0;
					}
					draw();
				}
				continue;
			}
			if (e.n == 1 && e.key[0] == '\t') {
				focus_f = (focus_f + 1) % NF;
				draw();
			} else if (e.n == 1 && (e.key[0] == '\r' || e.key[0] == '\n')) {
				do_connect();
				draw();
			} else if (e.n == 1) {
				char *s = fld_buf[active_tab][focus_f];
				int l = strlen(s);
				unsigned char ch = (unsigned char)e.key[0];
				if ((ch == 8 || ch == 127) && l > 0) {
					s[l - 1] = 0;
				} else if (((ch >= '0' && ch <= '9') || ch == '.') && l < 15) {
					s[l] = (char)ch;
					s[l + 1] = 0;
				}
				draw();
			}
		}
	}
	return 0;
}
