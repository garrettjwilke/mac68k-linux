/*
 * update_proto.h: Lightweight LAN differential updater server (NUGUPD v1)
 * for mac68k-linux ("Network Update" app).
 *
 * Supports:
 *   - Differential App updates (/apps) via CRC32 manifest + atomic replace
 *     + .apps.idx rebuild + live NugDesk reload (no reboot).
 *   - Differential OS updates (HD00) via 16 KB chunk CRC32 diff + 2-phase
 *     safe staging on /root + local flash to /dev/hd0 raw + clean reboot.
 */
#ifndef UPDATE_PROTO_H
#define UPDATE_PROTO_H

#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/select.h>

#define UPD_DEFAULT_PORT	4269
#define UPD_BUF_SIZE		4096
#define UPD_CHUNK_SIZE		16384
#define UPD_LINE_MAX		512
#define UPD_PATH_MAX		256

/* Mirrors struct machd_info / ioctls in arch/m68k/include/asm/macplus.h */
struct upd_machd_info {
	uint32_t base_block;
	uint32_t hfs_blocks;
	uint32_t total_blocks;
	int32_t  scsi_id;
	uint32_t ro;
};
#define UPD_MACHD_GET_INFO	_IOR('M', 0x20, struct upd_machd_info)
#define UPD_MACHD_SET_RAW	_IOW('M', 0x21, int)

enum upd_state {
	UPD_IDLE = 0,		/* listening, no client connected */
	UPD_CONNECTED,		/* client connected, waiting for command */
	UPD_RECV_APP,		/* streaming APP_PUT payload */
	UPD_RECV_CHUNK,		/* streaming OS_STAGE_CHUNK payload */
	UPD_APPLYING_OS,	/* flashing staged OS chunks to HD00 */
};

typedef void (*upd_log_fn)(const char *msg, void *userdata);
typedef void (*upd_progress_fn)(const char *label, unsigned long done,
				unsigned long total, void *userdata);
typedef void (*upd_apps_reload_fn)(void *userdata);

struct upd_manifest_ent {
	uint32_t crc;
	uint32_t size;
	char rel[192];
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

	/* Paths (defaults on Mac; overridable for host loopback tests) */
	const char *apps_dir;		/* default "/apps" */
	const char *root_dir;		/* default "/root" */
	const char *hd0_path;		/* default "/dev/hd0" */
	int mock_hd0;			/* 1 for host tests with regular file */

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

	/* OS staging state */
	int pkg_fd;
	uint32_t stage_expected_chunks;
	uint32_t stage_received_chunks;
	uint32_t stage_image_size;
	uint32_t cur_chunk_idx;
	uint32_t cur_chunk_len;
	uint32_t cur_chunk_expect_crc;
	uint32_t cur_chunk_got;
	int commit_pending;

	/* In-memory manifest cache for /apps */
	struct upd_manifest_ent *mf;
	int mf_count;
	int mf_cap;

	/* Line input buffer */
	char line_buf[UPD_LINE_MAX];
	int line_len;

	/* Buffers */
	unsigned char io_buf[UPD_BUF_SIZE];
	unsigned char chunk_buf[UPD_CHUNK_SIZE];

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

/* Apply staged /root/.nugupdate_os.pkg to HD00. Returns 0 on success, -1 on error. */
int upd_apply_staged_os(struct upd_ctx *ctx);

/* Helpers */
void upd_get_local_ip(char *out, int cap);
void upd_gen_pin(char *out);
int upd_u64_to_str(unsigned long v, char *out);

#endif
