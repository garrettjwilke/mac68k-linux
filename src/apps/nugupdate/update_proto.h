/*
 * update_proto.h: Lightweight LAN differential Apps updater server (NUGUPD v1)
 * for mac68k-linux ("Network Update" app).
 *
 * Supports differential App updates (/apps) via CRC32 manifest + atomic
 * replace + .apps.idx rebuild + live NugDesk reload (no reboot).
 */
#ifndef UPDATE_PROTO_H
#define UPDATE_PROTO_H

#include <stdint.h>
#include <sys/select.h>

#define UPD_DEFAULT_PORT	4269
#define UPD_BUF_SIZE		4096
#define UPD_LINE_MAX		512
#define UPD_PATH_MAX		256

enum upd_state {
	UPD_IDLE = 0,		/* listening, no client connected */
	UPD_CONNECTED,		/* client connected, waiting for command */
	UPD_RECV_APP,		/* streaming APP_PUT payload */
};

typedef void (*upd_log_fn)(const char *msg, void *userdata);
typedef void (*upd_progress_fn)(const char *label, unsigned long done,
				unsigned long total, void *userdata);
typedef void (*upd_apps_reload_fn)(void *userdata);

struct upd_manifest_ent {
	uint32_t crc;
	uint32_t size;
	char rel[96];
};

struct upd_ctx {
	int listen_fd;
	int udp_fd;
	int client_fd;
	int port;
	int running;

	int require_pin;
	char pin[8];
	int authed;

	const char *apps_dir;		/* default "/apps" */

	enum upd_state state;
	char peer_ip[20];
	char status_label[64];
	unsigned long bytes_done;
	unsigned long bytes_total;

	/* APP_PUT state */
	char cur_rel[UPD_PATH_MAX];
	char cur_path[UPD_PATH_MAX];
	char tmp_path[UPD_PATH_MAX];
	unsigned int file_mode;
	int file_fd;
	uint32_t crc;

	/* In-memory manifest cache for /apps */
	struct upd_manifest_ent *mf;
	int mf_count;
	int mf_cap;

	/* Line input buffer */
	char line_buf[UPD_LINE_MAX];
	int line_len;

	/* Streaming I/O buffer */
	unsigned char io_buf[UPD_BUF_SIZE];

	int dirty;

	upd_log_fn log_cb;
	upd_progress_fn prog_cb;
	upd_apps_reload_fn apps_reload_cb;
	void *cb_ud;
};

int upd_init(struct upd_ctx *ctx, int port, const char *pin,
	     upd_log_fn log_cb, upd_progress_fn prog_cb,
	     upd_apps_reload_fn apps_reload_cb, void *cb_ud);
void upd_fill_fdset(struct upd_ctx *ctx, fd_set *rfds, fd_set *wfds, int *maxfd);
int upd_step(struct upd_ctx *ctx, fd_set *rfds, fd_set *wfds);
void upd_shutdown(struct upd_ctx *ctx);

void upd_get_local_ip(char *out, int cap);
void upd_gen_pin(char *out);
int upd_u64_to_str(unsigned long v, char *out);

#endif
