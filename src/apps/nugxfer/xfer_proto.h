/*
 * xfer_proto.h: Lightweight local TCP file transfer server (NUGXFER v1)
 * for mac68k-linux. Shared by /bin/nugxfer (CLI) and File Transfer (NugDesk).
 *
 * Zero stdio, fixed 4 KB streaming buffer, non-blocking select()-driven state
 * machine, optional 4-digit PIN, CRC32 verification, and UDP LAN discovery.
 */
#ifndef XFER_PROTO_H
#define XFER_PROTO_H

#include <sys/select.h>

#define XFER_DEFAULT_PORT	4268
#define XFER_BUF_SIZE		4096
#define XFER_LINE_MAX		512
#define XFER_PATH_MAX		256

enum xfer_state {
	XFER_IDLE = 0,		/* listening, no client connected */
	XFER_CONNECTED,		/* client connected, waiting for command */
	XFER_SENDING,		/* streaming GET payload to client */
	XFER_RECEIVING,		/* streaming PUT payload from client */
};

typedef void (*xfer_log_fn)(const char *msg, void *userdata);

struct xfer_ctx {
	int listen_fd;
	int udp_fd;
	int client_fd;
	int port;
	int running;

	int require_pin;
	char pin[8];
	int authed;

	const char *root_prefix;	/* NULL on Mac; optional sandbox dir for host tests */

	enum xfer_state state;
	char peer_ip[20];
	char cur_path[XFER_PATH_MAX];
	char tmp_path[XFER_PATH_MAX];
	unsigned long bytes_done;
	unsigned long bytes_total;
	unsigned int file_mode;
	int file_fd;
	unsigned int crc;

	/* Line input buffer for commands */
	char line_buf[XFER_LINE_MAX];
	int line_len;

	/* Streaming I/O buffer */
	unsigned char io_buf[XFER_BUF_SIZE];
	int io_off;
	int io_len;

	/* Status dirty flag for UI redraws */
	int dirty;

	xfer_log_fn log_cb;
	void *log_ud;
};

/* Initialize and bind TCP + UDP sockets on port. Returns 0 on success, -1 on error. */
int xfer_init(struct xfer_ctx *ctx, int port, const char *pin, const char *root_prefix,
	      xfer_log_fn log_cb, void *log_ud);

/* Add active fds to select() sets and update *maxfd. */
void xfer_fill_fdset(struct xfer_ctx *ctx, fd_set *rfds, fd_set *wfds, int *maxfd);

/* Process ready fds from select(). Returns 1 if state/progress changed, 0 otherwise. */
int xfer_step(struct xfer_ctx *ctx, fd_set *rfds, fd_set *wfds);

/* Close all sockets, clean up partial temp files, and call sync(). */
void xfer_shutdown(struct xfer_ctx *ctx);

/* Populate out with local IPv4 address of eth0 or sl0 (or empty string if down). */
void xfer_get_local_ip(char *out, int cap);

/* Generate a 4-digit PIN string (out must be >= 5 bytes). */
void xfer_gen_pin(char *out);

/* Format unsigned long decimal into out; returns length. */
int xfer_u64_to_str(unsigned long v, char *out);

#endif
