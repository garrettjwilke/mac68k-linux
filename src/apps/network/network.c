/*
 * Network: Ethernet / SLIP control panel.
 * Standalone NugDesk SDK app (nugapp.h).
 * Reads/writes /root/.config/nugdesk/network and notifies nugdesk via nug_reload(NUG_RELOAD_NET).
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
#include <sys/wait.h>
#include <unistd.h>
#include "nugapp.h"

#define NW_W	300
#define NW_H	226
#define NBTN_W	78
#define NBTN_H	20
#define NBTN_Y	(NW_H - 30)

enum { ETH = 0, SLIP = 1 };
enum { F_ADDR = 0, F_ROUTER = 1, F_DNS = 2, NF = 3 };

static int win;
static int conn_type = ETH;
static int slip_speed = 9600;
static int auto_conn = 1;
static char fld_buf[2][NF][20];
static int focus_f = 0;
static char status_msg[64] = "Not connected.";

static const int bx[3] = { 12, NW_W - 12 - 2 * NBTN_W - 8, NW_W - 12 - NBTN_W };
static const char *const blab[3] = { "Save", "Disconnect", "Connect" };

static int field_y(int i) { return 48 + i * 26; }

static void init_fields(void)
{
	strcpy(fld_buf[ETH][F_ADDR], "192.168.1.250");
	strcpy(fld_buf[ETH][F_ROUTER], "192.168.1.1");
	strcpy(fld_buf[ETH][F_DNS], "1.1.1.1");
	strcpy(fld_buf[SLIP][F_ADDR], "10.0.2.15");
	strcpy(fld_buf[SLIP][F_ROUTER], "10.0.2.2");
	strcpy(fld_buf[SLIP][F_DNS], "1.1.1.1");
}

static void load_prefs(void)
{
	static const char *const key[2][NF] = {
		{ "eth.address=", "eth.router=", "eth.dns=" },
		{ "slip.address=", "slip.peer=", "slip.dns=" }
	};
	char buf[512], *l, *e;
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
		if (!strcmp(l, "type=slip")) conn_type = SLIP;
		else if (!strcmp(l, "type=ethernet")) conn_type = ETH;
		else if (!strcmp(l, "autoconnect=0")) auto_conn = 0;
		else if (!strcmp(l, "autoconnect=1")) auto_conn = 1;
		else if (!strncmp(l, "slip.speed=", 11))
			slip_speed = !strcmp(l + 11, "19200") ? 19200 : 9600;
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
	char out[512], *p = out;
	int fd;

	mkdir("/root/.config", 0755);
	mkdir("/root/.config/nugdesk", 0755);
	p += strlen(strcpy(p, conn_type == SLIP ? "type=slip\n" : "type=ethernet\n"));
	p += strlen(strcpy(p, auto_conn ? "autoconnect=1\n" : "autoconnect=0\n"));
	p += strlen(strcpy(p, "eth.address=")); p += strlen(strcpy(p, fld_buf[ETH][F_ADDR])); *p++ = '\n';
	p += strlen(strcpy(p, "eth.router="));  p += strlen(strcpy(p, fld_buf[ETH][F_ROUTER])); *p++ = '\n';
	p += strlen(strcpy(p, "eth.dns="));     p += strlen(strcpy(p, fld_buf[ETH][F_DNS])); *p++ = '\n';
	p += strlen(strcpy(p, "slip.address=")); p += strlen(strcpy(p, fld_buf[SLIP][F_ADDR])); *p++ = '\n';
	p += strlen(strcpy(p, "slip.peer="));    p += strlen(strcpy(p, fld_buf[SLIP][F_ROUTER])); *p++ = '\n';
	p += strlen(strcpy(p, "slip.dns="));     p += strlen(strcpy(p, fld_buf[SLIP][F_DNS])); *p++ = '\n';
	p += strlen(strcpy(p, slip_speed == 19200 ? "slip.speed=19200\n" : "slip.speed=9600\n"));

	fd = open("/root/.config/nugdesk/network", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		write(fd, out, p - out);
		close(fd);
		strcpy(status_msg, "Saved to /root/.config/nugdesk/network.");
	} else {
		strcpy(status_msg, "Could not save settings.");
	}
}

static void check_live(void)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	const char *ifs[2] = { "eth0", "sl0" };
	int i;

	if (s < 0)
		return;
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

static void do_connect(void)
{
	if (conn_type == ETH) {
		run_cmd("/bin/eth-up", fld_buf[ETH][F_ADDR], fld_buf[ETH][F_ROUTER], fld_buf[ETH][F_DNS]);
	} else {
		run_cmd("/bin/net-up", fld_buf[SLIP][F_ADDR], fld_buf[SLIP][F_ROUTER], fld_buf[SLIP][F_DNS]);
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

static void draw(void)
{
	static const char *const flab[2][NF] = {
		{ "IP Address:", "Router:", "DNS:" },
		{ "Local IP:", "Peer IP:", "DNS:" }
	};
	int i;

	nug_fill(win, 0, 0, NW_W, NW_H, NUG_WHITE);
	draw_radio(16, 14, "Ethernet", conn_type == ETH);
	draw_radio(110, 14, "SLIP", conn_type == SLIP);
	if (conn_type == SLIP) {
		draw_radio(180, 14, "9600", slip_speed == 9600);
		draw_radio(238, 14, "19200", slip_speed == 19200);
	}
	for (i = 0; i < NF; i++) {
		int y = field_y(i);
		char *s = fld_buf[conn_type][i];
		int l = strlen(s);
		nug_text(win, 16, y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, flab[conn_type][i], strlen(flab[conn_type][i]));
		nug_frame(win, 110, y, 276, y + 19);
		nug_text(win, 115, y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, s, l);
		if (i == focus_f) {
			int cx = 115 + nug_text_w(NUG_SYSTEM, s, l);
			nug_fill(win, cx, y + 2, cx + 1, y + 17, NUG_BLACK);
		}
	}
	nug_frame(win, 16, 130, 27, 141);
	if (auto_conn) {
		int k;
		for (k = 0; k < 9; k++) {
			nug_fill(win, 17 + k, 131 + k, 18 + k, 132 + k, NUG_BLACK);
			nug_fill(win, 25 - k, 131 + k, 26 - k, 132 + k, NUG_BLACK);
		}
	}
	nug_text(win, 34, 129, NUG_SYSTEM, NUG_TEXT_BLACK, "Auto-connect on boot", 20);
	nug_fill(win, 12, 152, NW_W - 12, 153, NUG_BLACK);
	nug_text(win, 16, 162, NUG_SYSTEM, NUG_TEXT_BLACK, status_msg, strlen(status_msg));
	for (i = 0; i < 3; i++)
		draw_btn(bx[i], NBTN_Y, NBTN_W, NBTN_H, blab[i], i == 2);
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
	nug_about("Network\nEthernet and SLIP network settings.");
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
				if (e.x >= 12 && e.x < 100) conn_type = ETH;
				else if (e.x >= 106 && e.x < 170) conn_type = SLIP;
				else if (conn_type == SLIP && e.x >= 176 && e.x < 234) slip_speed = 9600;
				else if (conn_type == SLIP && e.x >= 234) slip_speed = 19200;
				draw();
				continue;
			}
			for (i = 0; i < NF; i++) {
				int y = field_y(i);
				if (e.x >= 110 && e.x <= 276 && e.y >= y && e.y <= y + 19) {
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
			if (e.n == 1 && e.key[0] == '\t') {
				focus_f = (focus_f + 1) % NF;
				draw();
			} else if (e.n == 1 && (e.key[0] == '\r' || e.key[0] == '\n')) {
				do_connect();
				draw();
			} else if (e.n == 1) {
				char *s = fld_buf[conn_type][focus_f];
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
