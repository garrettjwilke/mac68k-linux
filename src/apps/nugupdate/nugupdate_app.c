/*
 * Network Update: Differential LAN OS & Apps updater for mac68k-linux.
 * Standalone NugDesk SDK app modeled on File Transfer (nugxfer_app.c).
 *
 * - Locks NugDesk with nug_modal() while active so no other app touches disks.
 * - App updates install live to /apps and refresh NugDesk with no reboot.
 * - OS updates stage verified 16 KB chunks to /root, flash HD00 locally,
 *   sync disks, and trigger a clean reboot via kill(1, SIGTERM).
 */
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

#include "nugapp.h"
#include "update_proto.h"

#define WIN_W		336
#define WIN_H		236
#define BTN_H		20
#define BTN_Y		(WIN_H - 30)
#define LOG_LINES	4
#define LOG_LEN		48

static int win;
static struct upd_ctx upd;
static char local_ip[24];
static char pin_str[8];
static int use_pin = 1;
static int locked = 0;
static int flashing_os = 0;

static char log_ring[LOG_LINES][LOG_LEN];
static int log_count = 0;
static unsigned long last_drawn_done = 0;
static enum upd_state last_drawn_state = UPD_IDLE;

static void str_cat(char *dst, int cap, const char *src)
{
	int dl = (int)strlen(dst);
	int sl = (int)strlen(src);

	if (dl + sl >= cap)
		sl = cap - 1 - dl;
	if (sl > 0) {
		memcpy(dst + dl, src, sl);
		dst[dl + sl] = 0;
	}
}

static void fmt_bytes(unsigned long b, char *out, int cap)
{
	char num[24];

	out[0] = 0;
	if (b >= 1024UL * 1024UL) {
		upd_u64_to_str(b / (1024UL * 1024UL), num);
		str_cat(out, cap, num);
		str_cat(out, cap, ".");
		upd_u64_to_str(((b % (1024UL * 1024UL)) * 10) / (1024UL * 1024UL), num);
		str_cat(out, cap, num);
		str_cat(out, cap, " MB");
	} else if (b >= 1024UL) {
		upd_u64_to_str(b / 1024UL, num);
		str_cat(out, cap, num);
		str_cat(out, cap, " KB");
	} else {
		upd_u64_to_str(b, num);
		str_cat(out, cap, num);
		str_cat(out, cap, " B");
	}
}

static void add_log(const char *msg, void *ud)
{
	int i;
	(void)ud;

	if (log_count < LOG_LINES) {
		strncpy(log_ring[log_count], msg, LOG_LEN - 1);
		log_ring[log_count][LOG_LEN - 1] = 0;
		log_count++;
	} else {
		for (i = 0; i < LOG_LINES - 1; i++)
			memcpy(log_ring[i], log_ring[i + 1], LOG_LEN);
		strncpy(log_ring[LOG_LINES - 1], msg, LOG_LEN - 1);
		log_ring[LOG_LINES - 1][LOG_LEN - 1] = 0;
	}
}

static void on_apps_reload(void *ud)
{
	(void)ud;
	nug_reload(NUG_RELOAD_APPS);
}

static void draw_btn(int x, int y, int w, int h, const char *label, int def)
{
	int tw;

	nug_fill(win, x, y, x + w, y + h, NUG_WHITE);
	nug_frame(win, x, y, x + w, y + h);
	if (def)
		nug_frame(win, x - 2, y - 2, x + w + 2, y + h + 2);
	tw = nug_text_w(NUG_SYSTEM, label, (int)strlen(label));
	nug_text(win, x + (w - tw) / 2, y + 4, NUG_SYSTEM, NUG_TEXT_BLACK,
		 label, (int)strlen(label));
}

static void draw_checkbox(int x, int y, const char *label, int on)
{
	int k;

	nug_fill(win, x, y, x + 11, y + 11, NUG_WHITE);
	nug_frame(win, x, y, x + 11, y + 11);
	if (on) {
		for (k = 0; k < 9; k++) {
			nug_fill(win, x + 1 + k, y + 1 + k, x + 2 + k, y + 2 + k, NUG_BLACK);
			nug_fill(win, x + 9 - k, y + 1 + k, x + 10 - k, y + 2 + k, NUG_BLACK);
		}
	}
	nug_text(win, x + 16, y - 1, NUG_SYSTEM, NUG_TEXT_BLACK, label, (int)strlen(label));
}

static void draw(void)
{
	char line[96], num[24], b1[24], b2[24];
	int i, y;

	nug_fill(win, 0, 0, WIN_W, WIN_H, NUG_WHITE);

	/* Top status banner */
	if (flashing_os) {
		const char *b = "WRITING OS TO HD00 - DO NOT POWER OFF";
		int bw = nug_text_w(NUG_SYSTEM, b, (int)strlen(b));

		nug_fill(win, 8, 8, WIN_W - 8, 26, NUG_BLACK);
		nug_text(win, (WIN_W - bw) / 2, 11, NUG_SYSTEM, NUG_TEXT_WHITE,
			 b, (int)strlen(b));
	} else if (upd.running) {
		const char *b = "OS LOCKED - NETWORK UPDATE MODE";
		int bw = nug_text_w(NUG_SYSTEM, b, (int)strlen(b));

		nug_fill(win, 8, 8, WIN_W - 8, 26, NUG_BLACK);
		nug_text(win, (WIN_W - bw) / 2, 11, NUG_SYSTEM, NUG_TEXT_WHITE,
			 b, (int)strlen(b));
	} else {
		const char *b = "Update Server Stopped (OS Unlocked)";
		int bw = nug_text_w(NUG_SYSTEM, b, (int)strlen(b));

		nug_frame(win, 8, 8, WIN_W - 8, 26);
		nug_text(win, (WIN_W - bw) / 2, 11, NUG_SYSTEM, NUG_TEXT_BLACK,
			 b, (int)strlen(b));
	}

	/* Connection info box */
	nug_frame(win, 8, 32, WIN_W - 8, 76);

	line[0] = 0;
	if (local_ip[0]) {
		str_cat(line, sizeof(line), "Address:  ");
		str_cat(line, sizeof(line), local_ip);
		str_cat(line, sizeof(line), " : ");
		upd_u64_to_str((unsigned long)(upd.running ? upd.port : UPD_DEFAULT_PORT), num);
		str_cat(line, sizeof(line), num);
	} else {
		str_cat(line, sizeof(line), "Address:  (No network - check Network app)");
	}
	nug_text(win, 16, 38, NUG_SYSTEM, NUG_TEXT_BLACK, line, (int)strlen(line));

	line[0] = 0;
	str_cat(line, sizeof(line), "PIN:  ");
	str_cat(line, sizeof(line), use_pin ? pin_str : "(disabled)");
	nug_text(win, 16, 56, NUG_SYSTEM, NUG_TEXT_BLACK, line, (int)strlen(line));
	draw_checkbox(188, 57, "Require PIN", use_pin);

	/* Status line */
	line[0] = 0;
	if (flashing_os || upd.state == UPD_APPLYING_OS) {
		str_cat(line, sizeof(line), upd.status_label[0] ? upd.status_label : "Applying OS update...");
	} else if (!upd.running) {
		str_cat(line, sizeof(line), "Status: Idle");
	} else if (upd.state == UPD_IDLE) {
		str_cat(line, sizeof(line), "Status: Waiting for host...");
	} else if (upd.state == UPD_CONNECTED) {
		str_cat(line, sizeof(line), "Connected: ");
		str_cat(line, sizeof(line), upd.peer_ip);
	} else if (upd.state == UPD_RECV_APP || upd.state == UPD_RECV_CHUNK) {
		str_cat(line, sizeof(line), upd.status_label);
	}
	nug_text(win, 10, 84, NUG_SYSTEM, NUG_TEXT_BLACK, line, (int)strlen(line));

	/* Progress bar */
	nug_frame(win, 10, 102, WIN_W - 10, 116);
	if (upd.bytes_total > 0 &&
	    (flashing_os || upd.state == UPD_RECV_APP || upd.state == UPD_RECV_CHUNK ||
	     upd.state == UPD_APPLYING_OS)) {
		int inner = (WIN_W - 24);
		unsigned long fill_w;

		if (upd.bytes_done >= upd.bytes_total)
			fill_w = (unsigned long)inner;
		else if (upd.bytes_total > 65536UL)
			fill_w = ((upd.bytes_done / 256UL) * (unsigned long)inner) /
				 (upd.bytes_total / 256UL + 1UL);
		else
			fill_w = (upd.bytes_done * (unsigned long)inner) / upd.bytes_total;
		if (fill_w > (unsigned long)inner)
			fill_w = (unsigned long)inner;
		if (fill_w > 0)
			nug_fill(win, 12, 104, 12 + (int)fill_w, 114, NUG_BLACK);

		line[0] = 0;
		if (upd.state == UPD_RECV_APP) {
			fmt_bytes(upd.bytes_done, b1, sizeof(b1));
			fmt_bytes(upd.bytes_total, b2, sizeof(b2));
			str_cat(line, sizeof(line), b1);
			str_cat(line, sizeof(line), " / ");
			str_cat(line, sizeof(line), b2);
		} else {
			upd_u64_to_str(upd.bytes_done, b1);
			upd_u64_to_str(upd.bytes_total, b2);
			str_cat(line, sizeof(line), "Chunk ");
			str_cat(line, sizeof(line), b1);
			str_cat(line, sizeof(line), " / ");
			str_cat(line, sizeof(line), b2);
		}
		nug_text(win, 10, 120, NUG_MONO, NUG_TEXT_BLACK, line, (int)strlen(line));
	} else {
		const char *hint = upd.running
			? "Run tools/nugupdate.py on host to update"
			: "Click Start & Lock to accept updates";

		nug_text(win, 10, 120, NUG_MONO, NUG_TEXT_BLACK, hint, (int)strlen(hint));
	}

	/* Activity log box */
	nug_frame(win, 10, 138, WIN_W - 10, 198);
	for (i = 0, y = 142; i < log_count; i++, y += 13)
		nug_text(win, 14, y, NUG_MONO, NUG_TEXT_BLACK, log_ring[i], (int)strlen(log_ring[i]));

	/* Bottom buttons */
	if (!flashing_os) {
		draw_btn(12, BTN_Y, 116, BTN_H, upd.running ? "Stop & Unlock" : "Start & Lock", 1);
		draw_btn(138, BTN_Y, 96, BTN_H, upd.running ? "Sync Disks" : "New PIN", 0);
		draw_btn(WIN_W - 84, BTN_Y, 72, BTN_H, "Quit", 0);
	}

	last_drawn_done = upd.bytes_done;
	last_drawn_state = upd.state;
	nug_show();
}

static void on_progress(const char *label, unsigned long done,
			unsigned long total, void *ud)
{
	(void)label;
	(void)done;
	(void)total;
	(void)ud;
	draw();
}

static void start_server(void)
{
	if (upd.running)
		return;
	upd_get_local_ip(local_ip, sizeof(local_ip));
	if (upd_init(&upd, UPD_DEFAULT_PORT, use_pin ? pin_str : NULL,
		     add_log, on_progress, on_apps_reload, NULL) < 0) {
		add_log("Error: could not bind port 4269", NULL);
		nug_beep();
		return;
	}
	locked = 1;
	nug_modal(win, 1, 1);
	add_log("Ready for OS & App updates", NULL);
}

static void stop_server(void)
{
	if (!upd.running)
		return;
	upd_shutdown(&upd);
	if (locked) {
		nug_modal(win, 0, 0);
		locked = 0;
	}
	add_log("Stopped & disks synced", NULL);
}

int main(void)
{
	struct nug_event e;
	int wx, wy, running_app = 1;

	signal(SIGPIPE, SIG_IGN);
	if (nug_init() < 0)
		return 1;

	upd_get_local_ip(local_ip, sizeof(local_ip));
	upd_gen_pin(pin_str);

	nug_about("Network Update\nDifferential LAN updater for mac68k-linux OS & Apps.");
	wx = (nug_screen_w - WIN_W) / 2;
	wy = (nug_screen_h - WIN_H) / 2;
	if (wx < 8) wx = 8;
	if (wy < 24) wy = 24;

	win = nug_window_at(wx, wy, WIN_W, WIN_H, NUG_REDRAWS | NUG_ASK_CLOSE, "Network Update");
	if (win < 0)
		return 1;

	if (local_ip[0])
		start_server();
	else
		add_log("Network interface not up", NULL);

	draw();

	while (running_app) {
		fd_set rfds, wfds;
		struct timeval tv;
		int nfd = nug_fd();
		int maxfd = nfd;
		int r;

		if (upd.commit_pending) {
			flashing_os = 1;
			draw();
			if (upd_apply_staged_os(&upd) == 0) {
				add_log("OS updated! Rebooting...", NULL);
				upd.status_label[0] = 0;
				str_cat(upd.status_label, sizeof(upd.status_label), "Rebooting...");
				draw();
				sync();
				kill(1, SIGTERM);
				for (;;)
					sleep(10);
			} else {
				flashing_os = 0;
				upd.commit_pending = 0;
				upd.state = UPD_IDLE;
				add_log("ERROR: OS update failed!", NULL);
				nug_beep();
				draw();
			}
		}

		nug_wait_ready();

		FD_ZERO(&rfds);
		FD_ZERO(&wfds);
		FD_SET(nfd, &rfds);
		upd_fill_fdset(&upd, &rfds, &wfds, &maxfd);

		tv.tv_sec = 0;
		tv.tv_usec = 250000;

		r = select(maxfd + 1, &rfds, &wfds, NULL, &tv);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			break;
		}

		if (r > 0 && FD_ISSET(nfd, &rfds)) {
			int got = nug_event(&e, 1);

			while (got > 0) {
				if (e.type == NUG_CLOSED) {
					running_app = 0;
					break;
				} else if (e.type == NUG_EXPOSE) {
					draw();
				} else if (e.type == NUG_DOWN) {
					if (e.x >= 184 && e.x <= 310 && e.y >= 52 && e.y <= 72) {
						if (!upd.running || upd.state == UPD_IDLE) {
							use_pin = !use_pin;
							if (upd.running) {
								upd.require_pin = use_pin;
								if (use_pin)
									strncpy(upd.pin, pin_str, sizeof(upd.pin) - 1);
								else
									upd.pin[0] = 0;
							}
							draw();
						} else {
							nug_beep();
						}
					} else if (e.y >= BTN_Y && e.y <= BTN_Y + BTN_H) {
						if (e.x >= 12 && e.x <= 128) {
							if (upd.running)
								stop_server();
							else
								start_server();
							draw();
						} else if (e.x >= 138 && e.x <= 234) {
							if (upd.running) {
								sync();
								add_log("Disks synced", NULL);
							} else {
								upd_gen_pin(pin_str);
							}
							draw();
						} else if (e.x >= WIN_W - 84 && e.x <= WIN_W - 12) {
							running_app = 0;
							break;
						}
					}
				} else if (e.type == NUG_KEY) {
					if (e.n == 1 && (e.key[0] == 'q' || e.key[0] == 'Q')) {
						running_app = 0;
						break;
					}
				}
				got = nug_queued() ? nug_event(&e, 0) : 0;
			}
		}

		if (running_app && r > 0 && upd_step(&upd, &rfds, &wfds)) {
			if (upd.state != last_drawn_state ||
			    upd.bytes_done == upd.bytes_total ||
			    upd.state == UPD_RECV_CHUNK ||
			    upd.bytes_done >= last_drawn_done + 8192UL ||
			    upd.bytes_done < last_drawn_done) {
				draw();
			}
		}
	}

	stop_server();
	nug_close(win);
	return 0;
}
