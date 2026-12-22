/*
 * xfer_proto.c: Lightweight local TCP file transfer server (NUGXFER v1).
 *
 * Designed for 4 MB noMMU m68k uClinux (68000 / 68020) and portable to POSIX
 * hosts for automated testing. Avoids stdio (printf/scanf) to keep bFLT size
 * and per-process RAM minimal.
 */
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifdef __APPLE__
#include <sys/mount.h>
#include <sys/param.h>
#else
#include <sys/vfs.h>
#endif

#include "xfer_proto.h"

/* ---- Tiny formatting & CRC32 helpers (no stdio) ---- */

int xfer_u64_to_str(unsigned long v, char *out)
{
	char tmp[24];
	int n = 0, i;

	do {
		tmp[n++] = (char)('0' + (v % 10));
		v /= 10;
	} while (v);
	for (i = 0; i < n; i++)
		out[i] = tmp[n - 1 - i];
	out[n] = 0;
	return n;
}

static int u32_to_oct(unsigned int v, char *out)
{
	char tmp[16];
	int n = 0, i;

	v &= 07777;
	do {
		tmp[n++] = (char)('0' + (v & 7));
		v >>= 3;
	} while (v);
	for (i = 0; i < n; i++)
		out[i] = tmp[n - 1 - i];
	out[n] = 0;
	return n;
}

static void u32_to_hex8(unsigned int v, char *out)
{
	static const char hex[] = "0123456789abcdef";
	int i;

	for (i = 7; i >= 0; i--) {
		out[i] = hex[v & 0xf];
		v >>= 4;
	}
	out[8] = 0;
}

static unsigned long parse_ul(const char *s, const char **endp)
{
	unsigned long v = 0;

	while (*s >= '0' && *s <= '9') {
		v = v * 10 + (unsigned long)(*s - '0');
		s++;
	}
	if (endp)
		*endp = s;
	return v;
}

static unsigned int parse_oct(const char *s, const char **endp)
{
	unsigned int v = 0;

	while (*s >= '0' && *s <= '7') {
		v = (v << 3) | (unsigned int)(*s - '0');
		s++;
	}
	if (endp)
		*endp = s;
	return v;
}

/* Nibble-at-a-time CRC32 (IEEE 802.3): only 64 bytes of ROM table */
static const unsigned int crc32_nib[16] = {
	0x00000000U, 0x1db71064U, 0x3b6e20c8U, 0x26d930acU,
	0x76dc4190U, 0x6b6b51f4U, 0x4db26158U, 0x5005713cU,
	0xedb88320U, 0xf00f9344U, 0xd6d6a3e8U, 0xcb61b38cU,
	0x9b64c2b0U, 0x86d3d2d4U, 0xa00ae278U, 0xbdbdf21cU
};

static unsigned int crc32_update(unsigned int crc, const unsigned char *buf, int len)
{
	int i;

	for (i = 0; i < len; i++) {
		crc ^= buf[i];
		crc = (crc >> 4) ^ crc32_nib[crc & 0xf];
		crc = (crc >> 4) ^ crc32_nib[crc & 0xf];
	}
	return crc;
}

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

static void emit_log(struct xfer_ctx *ctx, const char *s)
{
	if (ctx->log_cb)
		ctx->log_cb(s, ctx->log_ud);
}

/* ---- Socket helpers ---- */

static void set_nonblock(int fd)
{
	int fl = fcntl(fd, F_GETFL, 0);

	if (fl >= 0)
		fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int send_all(int fd, const void *buf, int len)
{
	const unsigned char *p = (const unsigned char *)buf;
	int sent = 0;

	while (sent < len) {
		ssize_t n = send(fd, p + sent, len - sent, 0);

		if (n > 0) {
			sent += (int)n;
		} else if (n < 0 && (errno == EINTR)) {
			continue;
		} else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			fd_set wfds;
			struct timeval tv;

			FD_ZERO(&wfds);
			FD_SET(fd, &wfds);
			tv.tv_sec = 5;
			tv.tv_usec = 0;
			if (select(fd + 1, NULL, &wfds, NULL, &tv) <= 0)
				return -1;
		} else {
			return -1;
		}
	}
	return 0;
}

static void send_line(int fd, const char *s)
{
	send_all(fd, s, (int)strlen(s));
	send_all(fd, "\n", 1);
}

static void send_err(int fd, const char *msg)
{
	char buf[128];

	buf[0] = 0;
	str_cat(buf, sizeof(buf), "ERR ");
	str_cat(buf, sizeof(buf), msg);
	send_line(fd, buf);
}

/* ---- Path resolution ---- */

static int resolve_path(struct xfer_ctx *ctx, const char *req, char *out, int cap)
{
	if (!req || !req[0])
		req = "/";
	/* Reject traversal when root_prefix is active */
	if (ctx->root_prefix && strstr(req, ".."))
		return -1;

	out[0] = 0;
	if (ctx->root_prefix) {
		str_cat(out, cap, ctx->root_prefix);
		if (req[0] != '/')
			str_cat(out, cap, "/");
		str_cat(out, cap, req);
	} else {
		if (req[0] != '/')
			str_cat(out, cap, "/");
		str_cat(out, cap, req);
	}
	/* Strip trailing slashes except for root "/" */
	{
		int l = (int)strlen(out);

		while (l > 1 && out[l - 1] == '/')
			out[--l] = 0;
	}
	return 0;
}

static void make_tmp_path(const char *target, char *out, int cap)
{
	const char *slash = strrchr(target, '/');

	out[0] = 0;
	if (slash) {
		int dlen = (int)(slash - target) + 1;

		if (dlen >= cap - 16)
			dlen = cap - 16;
		memcpy(out, target, dlen);
		out[dlen] = 0;
		str_cat(out, cap, ".nugxfer.tmp");
	} else {
		str_cat(out, cap, ".nugxfer.tmp");
	}
}

/* ---- Client lifecycle ---- */

static void close_file_transfer(struct xfer_ctx *ctx, int abort_put)
{
	if (ctx->file_fd >= 0) {
		close(ctx->file_fd);
		ctx->file_fd = -1;
	}
	if (abort_put && ctx->tmp_path[0]) {
		unlink(ctx->tmp_path);
	}
	ctx->tmp_path[0] = 0;
	ctx->cur_path[0] = 0;
	ctx->bytes_done = 0;
	ctx->bytes_total = 0;
	ctx->io_off = 0;
	ctx->io_len = 0;
}

static void drop_client(struct xfer_ctx *ctx)
{
	int was_put = (ctx->state == XFER_RECEIVING);

	close_file_transfer(ctx, was_put);
	if (ctx->client_fd >= 0) {
		close(ctx->client_fd);
		ctx->client_fd = -1;
	}
	ctx->state = XFER_IDLE;
	ctx->authed = 0;
	ctx->line_len = 0;
	if (ctx->peer_ip[0]) {
		char msg[64];

		msg[0] = 0;
		str_cat(msg, sizeof(msg), "Disconnected: ");
		str_cat(msg, sizeof(msg), ctx->peer_ip);
		emit_log(ctx, msg);
		ctx->peer_ip[0] = 0;
	}
	ctx->dirty = 1;
}

/* ---- Command handlers ---- */

static void cmd_hello(struct xfer_ctx *ctx)
{
	char host[64];
	char resp[160];

	memset(host, 0, sizeof(host));
	if (gethostname(host, sizeof(host) - 1) != 0 || !host[0])
		strcpy(host, "mac68k");

	resp[0] = 0;
	str_cat(resp, sizeof(resp), "OK NUGXFER 1 ");
#if defined(__mc68020__)
	str_cat(resp, sizeof(resp), "68020 ");
#elif defined(__m68k__)
	str_cat(resp, sizeof(resp), "68000 ");
#else
	str_cat(resp, sizeof(resp), "host ");
#endif
	str_cat(resp, sizeof(resp), host);
	str_cat(resp, sizeof(resp), ctx->require_pin ? " 1" : " 0");
	send_line(ctx->client_fd, resp);
}

static void cmd_auth(struct xfer_ctx *ctx, const char *arg)
{
	if (!ctx->require_pin || strcmp(arg, ctx->pin) == 0) {
		ctx->authed = 1;
		send_line(ctx->client_fd, "OK");
		emit_log(ctx, "Auth OK");
	} else {
		send_err(ctx->client_fd, "auth");
		emit_log(ctx, "Auth failed (bad PIN)");
	}
}

static void cmd_list(struct xfer_ctx *ctx, const char *arg)
{
	char path[XFER_PATH_MAX];
	DIR *d;
	struct dirent *de;
	int count = 0;
	char line[320], num[24];

	if (resolve_path(ctx, arg, path, sizeof(path)) < 0) {
		send_err(ctx->client_fd, "bad path");
		return;
	}

	/* First pass: count entries */
	d = opendir(path);
	if (!d) {
		send_err(ctx->client_fd, "opendir");
		return;
	}
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.' &&
		    (de->d_name[1] == 0 || (de->d_name[1] == '.' && de->d_name[2] == 0)))
			continue;
		count++;
	}
	closedir(d);

	line[0] = 0;
	str_cat(line, sizeof(line), "OK ");
	xfer_u64_to_str((unsigned long)count, num);
	str_cat(line, sizeof(line), num);
	send_line(ctx->client_fd, line);

	/* Second pass: stream entries */
	d = opendir(path);
	if (!d)
		return;
	while ((de = readdir(d)) != NULL) {
		char full[XFER_PATH_MAX + 64];
		struct stat st;
		char type_c = 'f';
		unsigned long sz = 0;
		unsigned int mode = 0644;

		if (de->d_name[0] == '.' &&
		    (de->d_name[1] == 0 || (de->d_name[1] == '.' && de->d_name[2] == 0)))
			continue;
		full[0] = 0;
		str_cat(full, sizeof(full), path);
		if (full[0] && full[strlen(full) - 1] != '/')
			str_cat(full, sizeof(full), "/");
		str_cat(full, sizeof(full), de->d_name);
		if (lstat(full, &st) == 0) {
			if (S_ISDIR(st.st_mode))
				type_c = 'd';
			else if (S_ISLNK(st.st_mode))
				type_c = 'l';
			else
				type_c = 'f';
			sz = (unsigned long)st.st_size;
			mode = (unsigned int)(st.st_mode & 07777);
		}
		line[0] = type_c;
		line[1] = '\t';
		line[2] = 0;
		xfer_u64_to_str(sz, num);
		str_cat(line, sizeof(line), num);
		str_cat(line, sizeof(line), "\t");
		u32_to_oct(mode, num);
		str_cat(line, sizeof(line), num);
		str_cat(line, sizeof(line), "\t");
		str_cat(line, sizeof(line), de->d_name);
		if (send_all(ctx->client_fd, line, (int)strlen(line)) < 0 ||
		    send_all(ctx->client_fd, "\n", 1) < 0)
			break;
	}
	closedir(d);
}

static void cmd_stat(struct xfer_ctx *ctx, const char *arg)
{
	char path[XFER_PATH_MAX], line[128], num[24];
	struct stat st;

	if (resolve_path(ctx, arg, path, sizeof(path)) < 0) {
		send_err(ctx->client_fd, "bad path");
		return;
	}
	if (lstat(path, &st) != 0) {
		send_err(ctx->client_fd, "not found");
		return;
	}
	line[0] = 0;
	str_cat(line, sizeof(line), "OK ");
	str_cat(line, sizeof(line), S_ISDIR(st.st_mode) ? "d " : S_ISLNK(st.st_mode) ? "l " : "f ");
	xfer_u64_to_str((unsigned long)st.st_size, num);
	str_cat(line, sizeof(line), num);
	str_cat(line, sizeof(line), " ");
	u32_to_oct((unsigned int)(st.st_mode & 07777), num);
	str_cat(line, sizeof(line), num);
	str_cat(line, sizeof(line), " ");
	xfer_u64_to_str((unsigned long)st.st_mtime, num);
	str_cat(line, sizeof(line), num);
	send_line(ctx->client_fd, line);
}

static void cmd_get(struct xfer_ctx *ctx, const char *arg)
{
	char path[XFER_PATH_MAX], line[64], num[24];
	struct stat st;
	int fd;

	if (resolve_path(ctx, arg, path, sizeof(path)) < 0) {
		send_err(ctx->client_fd, "bad path");
		return;
	}
	if (stat(path, &st) != 0 || S_ISDIR(st.st_mode)) {
		send_err(ctx->client_fd, "not a file");
		return;
	}
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		send_err(ctx->client_fd, "open");
		return;
	}

	line[0] = 0;
	str_cat(line, sizeof(line), "OK ");
	xfer_u64_to_str((unsigned long)st.st_size, num);
	str_cat(line, sizeof(line), num);
	send_line(ctx->client_fd, line);

	ctx->file_fd = fd;
	ctx->bytes_done = 0;
	ctx->bytes_total = (unsigned long)st.st_size;
	ctx->crc = 0xffffffffU;
	ctx->io_off = 0;
	ctx->io_len = 0;
	ctx->cur_path[0] = 0;
	str_cat(ctx->cur_path, sizeof(ctx->cur_path), arg);
	ctx->state = XFER_SENDING;
	ctx->dirty = 1;

	/* Zero-byte file finishes immediately */
	if (ctx->bytes_total == 0) {
		char crc_line[24], hex[10];

		u32_to_hex8(ctx->crc ^ 0xffffffffU, hex);
		crc_line[0] = 0;
		str_cat(crc_line, sizeof(crc_line), "CRC ");
		str_cat(crc_line, sizeof(crc_line), hex);
		send_line(ctx->client_fd, crc_line);
		{
			char msg[96];

			msg[0] = 0;
			str_cat(msg, sizeof(msg), "GET ");
			str_cat(msg, sizeof(msg), arg);
			str_cat(msg, sizeof(msg), " (0 B)");
			emit_log(ctx, msg);
		}
		close_file_transfer(ctx, 0);
		ctx->state = XFER_CONNECTED;
		ctx->dirty = 1;
	}
}

static void cmd_put(struct xfer_ctx *ctx, const char *arg)
{
	const char *p = arg;
	unsigned long size;
	unsigned int mode;
	char path[XFER_PATH_MAX];
	int fd;

	size = parse_ul(p, &p);
	while (*p == ' ')
		p++;
	mode = parse_oct(p, &p);
	while (*p == ' ')
		p++;
	if (!*p || resolve_path(ctx, p, path, sizeof(path)) < 0) {
		send_err(ctx->client_fd, "bad args");
		return;
	}
	if (mode == 0)
		mode = 0644;

	make_tmp_path(path, ctx->tmp_path, sizeof(ctx->tmp_path));
	fd = open(ctx->tmp_path, O_WRONLY | O_CREAT | O_TRUNC, mode & 0777);
	if (fd < 0) {
		ctx->tmp_path[0] = 0;
		send_err(ctx->client_fd, "create");
		return;
	}

	ctx->file_fd = fd;
	ctx->file_mode = mode & 0777;
	ctx->bytes_done = 0;
	ctx->bytes_total = size;
	ctx->crc = 0xffffffffU;
	ctx->cur_path[0] = 0;
	str_cat(ctx->cur_path, sizeof(ctx->cur_path), path);

	send_line(ctx->client_fd, "READY");

	if (size == 0) {
		char ok_line[24], hex[10];

		fsync(ctx->file_fd);
		close(ctx->file_fd);
		ctx->file_fd = -1;
		chmod(ctx->tmp_path, ctx->file_mode);
		if (rename(ctx->tmp_path, ctx->cur_path) != 0) {
			unlink(ctx->tmp_path);
			ctx->tmp_path[0] = 0;
			send_err(ctx->client_fd, "rename");
		} else {
			u32_to_hex8(ctx->crc ^ 0xffffffffU, hex);
			ok_line[0] = 0;
			str_cat(ok_line, sizeof(ok_line), "OK ");
			str_cat(ok_line, sizeof(ok_line), hex);
			send_line(ctx->client_fd, ok_line);
			{
				char msg[96];

				msg[0] = 0;
				str_cat(msg, sizeof(msg), "PUT ");
				str_cat(msg, sizeof(msg), p);
				str_cat(msg, sizeof(msg), " (0 B)");
				emit_log(ctx, msg);
			}
		}
		close_file_transfer(ctx, 0);
		ctx->state = XFER_CONNECTED;
		ctx->dirty = 1;
		return;
	}

	ctx->state = XFER_RECEIVING;
	ctx->dirty = 1;
}

static void cmd_mkdir(struct xfer_ctx *ctx, const char *arg)
{
	char path[XFER_PATH_MAX];

	if (resolve_path(ctx, arg, path, sizeof(path)) < 0) {
		send_err(ctx->client_fd, "bad path");
		return;
	}
	if (mkdir(path, 0755) != 0 && errno != EEXIST) {
		send_err(ctx->client_fd, "mkdir");
		return;
	}
	send_line(ctx->client_fd, "OK");
}

static void cmd_rm(struct xfer_ctx *ctx, const char *arg)
{
	char path[XFER_PATH_MAX];
	struct stat st;

	if (resolve_path(ctx, arg, path, sizeof(path)) < 0) {
		send_err(ctx->client_fd, "bad path");
		return;
	}
	if (lstat(path, &st) != 0) {
		send_err(ctx->client_fd, "not found");
		return;
	}
	if (S_ISDIR(st.st_mode)) {
		if (rmdir(path) != 0) {
			send_err(ctx->client_fd, "rmdir");
			return;
		}
	} else {
		if (unlink(path) != 0) {
			send_err(ctx->client_fd, "unlink");
			return;
		}
	}
	send_line(ctx->client_fd, "OK");
	{
		char msg[96];

		msg[0] = 0;
		str_cat(msg, sizeof(msg), "RM ");
		str_cat(msg, sizeof(msg), arg);
		emit_log(ctx, msg);
	}
}

static void cmd_mv(struct xfer_ctx *ctx, const char *arg)
{
	const char *tab = strchr(arg, '\t');
	char old_req[XFER_PATH_MAX], old_p[XFER_PATH_MAX], new_p[XFER_PATH_MAX];
	int olen;

	if (!tab) {
		send_err(ctx->client_fd, "bad args");
		return;
	}
	olen = (int)(tab - arg);
	if (olen <= 0 || olen >= (int)sizeof(old_req)) {
		send_err(ctx->client_fd, "bad args");
		return;
	}
	memcpy(old_req, arg, olen);
	old_req[olen] = 0;
	if (resolve_path(ctx, old_req, old_p, sizeof(old_p)) < 0 ||
	    resolve_path(ctx, tab + 1, new_p, sizeof(new_p)) < 0) {
		send_err(ctx->client_fd, "bad path");
		return;
	}
	if (rename(old_p, new_p) != 0) {
		send_err(ctx->client_fd, "rename");
		return;
	}
	send_line(ctx->client_fd, "OK");
}

static void cmd_df(struct xfer_ctx *ctx, const char *arg)
{
	char path[XFER_PATH_MAX], line[80], num[24];
	struct statfs sf;
	unsigned long free_kb, total_kb;

	if (resolve_path(ctx, (arg && *arg) ? arg : "/", path, sizeof(path)) < 0) {
		send_err(ctx->client_fd, "bad path");
		return;
	}
	if (statfs(path, &sf) != 0) {
		send_err(ctx->client_fd, "statfs");
		return;
	}
	if (sf.f_bsize >= 1024) {
		unsigned long mul = (unsigned long)(sf.f_bsize / 1024);

		free_kb = (unsigned long)sf.f_bavail * mul;
		total_kb = (unsigned long)sf.f_blocks * mul;
	} else {
		unsigned long div = sf.f_bsize ? (1024UL / (unsigned long)sf.f_bsize) : 1;

		free_kb = (unsigned long)sf.f_bavail / div;
		total_kb = (unsigned long)sf.f_blocks / div;
	}
	line[0] = 0;
	str_cat(line, sizeof(line), "OK ");
	xfer_u64_to_str(free_kb, num);
	str_cat(line, sizeof(line), num);
	str_cat(line, sizeof(line), " ");
	xfer_u64_to_str(total_kb, num);
	str_cat(line, sizeof(line), num);
	send_line(ctx->client_fd, line);
}

static void dispatch_line(struct xfer_ctx *ctx, char *line)
{
	int len = (int)strlen(line);

	while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n'))
		line[--len] = 0;
	if (len == 0)
		return;

	if (strcmp(line, "HELLO") == 0) {
		cmd_hello(ctx);
		return;
	}
	if (strncmp(line, "AUTH ", 5) == 0) {
		cmd_auth(ctx, line + 5);
		return;
	}
	if (strcmp(line, "QUIT") == 0) {
		send_line(ctx->client_fd, "OK");
		drop_client(ctx);
		return;
	}
	if (ctx->require_pin && !ctx->authed) {
		send_err(ctx->client_fd, "auth required");
		return;
	}

	if (strcmp(line, "LIST") == 0)
		cmd_list(ctx, "/");
	else if (strncmp(line, "LIST ", 5) == 0)
		cmd_list(ctx, line + 5);
	else if (strncmp(line, "STAT ", 5) == 0)
		cmd_stat(ctx, line + 5);
	else if (strncmp(line, "GET ", 4) == 0)
		cmd_get(ctx, line + 4);
	else if (strncmp(line, "PUT ", 4) == 0)
		cmd_put(ctx, line + 4);
	else if (strncmp(line, "MKDIR ", 6) == 0)
		cmd_mkdir(ctx, line + 6);
	else if (strncmp(line, "RM ", 3) == 0)
		cmd_rm(ctx, line + 3);
	else if (strncmp(line, "MV ", 3) == 0)
		cmd_mv(ctx, line + 3);
	else if (strcmp(line, "DF") == 0)
		cmd_df(ctx, "/");
	else if (strncmp(line, "DF ", 3) == 0)
		cmd_df(ctx, line + 3);
	else if (strcmp(line, "SYNC") == 0) {
		sync();
		send_line(ctx->client_fd, "OK");
		emit_log(ctx, "Disks synced");
	} else {
		send_err(ctx->client_fd, "unknown command");
	}
}

/* ---- Streaming steps ---- */

static void step_sending(struct xfer_ctx *ctx)
{
	if (ctx->io_off >= ctx->io_len) {
		unsigned long rem = ctx->bytes_total - ctx->bytes_done;
		int want = rem > XFER_BUF_SIZE ? XFER_BUF_SIZE : (int)rem;
		ssize_t n;

		if (want == 0) {
			char crc_line[24], hex[10], msg[96], num[24];

			u32_to_hex8(ctx->crc ^ 0xffffffffU, hex);
			crc_line[0] = 0;
			str_cat(crc_line, sizeof(crc_line), "CRC ");
			str_cat(crc_line, sizeof(crc_line), hex);
			send_line(ctx->client_fd, crc_line);

			msg[0] = 0;
			str_cat(msg, sizeof(msg), "GET ");
			str_cat(msg, sizeof(msg), ctx->cur_path);
			str_cat(msg, sizeof(msg), " (");
			xfer_u64_to_str(ctx->bytes_total, num);
			str_cat(msg, sizeof(msg), num);
			str_cat(msg, sizeof(msg), " B)");
			emit_log(ctx, msg);

			close_file_transfer(ctx, 0);
			ctx->state = XFER_CONNECTED;
			ctx->dirty = 1;
			return;
		}
		n = read(ctx->file_fd, ctx->io_buf, want);
		if (n <= 0) {
			drop_client(ctx);
			return;
		}
		ctx->crc = crc32_update(ctx->crc, ctx->io_buf, (int)n);
		ctx->io_off = 0;
		ctx->io_len = (int)n;
	}

	{
		ssize_t w = send(ctx->client_fd, ctx->io_buf + ctx->io_off,
				 ctx->io_len - ctx->io_off, 0);

		if (w > 0) {
			ctx->io_off += (int)w;
			ctx->bytes_done += (unsigned long)w;
			ctx->dirty = 1;
		} else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
			return;
		} else {
			drop_client(ctx);
		}
	}
}

static void step_receiving(struct xfer_ctx *ctx)
{
	unsigned long rem = ctx->bytes_total - ctx->bytes_done;
	int want = rem > XFER_BUF_SIZE ? XFER_BUF_SIZE : (int)rem;
	ssize_t n;

	n = recv(ctx->client_fd, ctx->io_buf, want, 0);
	if (n < 0) {
		if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
			return;
		drop_client(ctx);
		return;
	}
	if (n == 0) {
		drop_client(ctx);
		return;
	}

	{
		int off = 0;

		while (off < (int)n) {
			ssize_t w = write(ctx->file_fd, ctx->io_buf + off, (int)n - off);

			if (w <= 0) {
				if (w < 0 && errno == EINTR)
					continue;
				send_err(ctx->client_fd, "write");
				close_file_transfer(ctx, 1);
				ctx->state = XFER_CONNECTED;
				ctx->dirty = 1;
				return;
			}
			off += (int)w;
		}
	}

	ctx->crc = crc32_update(ctx->crc, ctx->io_buf, (int)n);
	ctx->bytes_done += (unsigned long)n;
	ctx->dirty = 1;

	if (ctx->bytes_done >= ctx->bytes_total) {
		char ok_line[24], hex[10], msg[96], num[24];
		const char *disp = ctx->cur_path;

		if (ctx->root_prefix) {
			int pl = (int)strlen(ctx->root_prefix);

			if (strncmp(disp, ctx->root_prefix, pl) == 0)
				disp += pl;
		}
		fsync(ctx->file_fd);
		close(ctx->file_fd);
		ctx->file_fd = -1;
		chmod(ctx->tmp_path, ctx->file_mode);
		if (rename(ctx->tmp_path, ctx->cur_path) != 0) {
			unlink(ctx->tmp_path);
			ctx->tmp_path[0] = 0;
			send_err(ctx->client_fd, "rename");
		} else {
			u32_to_hex8(ctx->crc ^ 0xffffffffU, hex);
			ok_line[0] = 0;
			str_cat(ok_line, sizeof(ok_line), "OK ");
			str_cat(ok_line, sizeof(ok_line), hex);
			send_line(ctx->client_fd, ok_line);

			msg[0] = 0;
			str_cat(msg, sizeof(msg), "PUT ");
			str_cat(msg, sizeof(msg), disp);
			str_cat(msg, sizeof(msg), " (");
			xfer_u64_to_str(ctx->bytes_total, num);
			str_cat(msg, sizeof(msg), num);
			str_cat(msg, sizeof(msg), " B)");
			emit_log(ctx, msg);
		}
		close_file_transfer(ctx, 0);
		ctx->state = XFER_CONNECTED;
		ctx->dirty = 1;
	}
}

static void step_command_read(struct xfer_ctx *ctx)
{
	char ch;
	ssize_t n;

	/* Read byte-by-byte until '\n' so we never over-read past a PUT header into binary payload */
	while (ctx->state == XFER_CONNECTED && ctx->client_fd >= 0) {
		n = recv(ctx->client_fd, &ch, 1, 0);
		if (n < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
				return;
			drop_client(ctx);
			return;
		}
		if (n == 0) {
			drop_client(ctx);
			return;
		}
		if (ch == '\n') {
			ctx->line_buf[ctx->line_len] = 0;
			ctx->line_len = 0;
			dispatch_line(ctx, ctx->line_buf);
		} else if (ctx->line_len < XFER_LINE_MAX - 1) {
			ctx->line_buf[ctx->line_len++] = ch;
		}
	}
}

/* ---- UDP Discovery ---- */

static void step_udp(struct xfer_ctx *ctx)
{
	char buf[64], resp[160], host[64], pnum[16];
	struct sockaddr_in from;
	socklen_t flen = sizeof(from);
	ssize_t n;

	n = recvfrom(ctx->udp_fd, buf, sizeof(buf) - 1, 0,
		     (struct sockaddr *)&from, &flen);
	if (n <= 0)
		return;
	buf[n] = 0;
	if (strncmp(buf, "NUGXFER?", 8) != 0)
		return;

	memset(host, 0, sizeof(host));
	if (gethostname(host, sizeof(host) - 1) != 0 || !host[0])
		strcpy(host, "mac68k");

	resp[0] = 0;
	str_cat(resp, sizeof(resp), "NUGXFER! ");
	str_cat(resp, sizeof(resp), host);
#if defined(__mc68020__)
	str_cat(resp, sizeof(resp), " 68020 ");
#elif defined(__m68k__)
	str_cat(resp, sizeof(resp), " 68000 ");
#else
	str_cat(resp, sizeof(resp), " host ");
#endif
	xfer_u64_to_str((unsigned long)ctx->port, pnum);
	str_cat(resp, sizeof(resp), pnum);
	str_cat(resp, sizeof(resp), ctx->require_pin ? " 1\n" : " 0\n");

	sendto(ctx->udp_fd, resp, strlen(resp), 0,
	       (struct sockaddr *)&from, flen);
}

/* ---- Public API ---- */

int xfer_init(struct xfer_ctx *ctx, int port, const char *pin, const char *root_prefix,
	      xfer_log_fn log_cb, void *log_ud)
{
	struct sockaddr_in sa;
	int one = 1;

	memset(ctx, 0, sizeof(*ctx));
	ctx->listen_fd = -1;
	ctx->udp_fd = -1;
	ctx->client_fd = -1;
	ctx->file_fd = -1;
	ctx->port = port > 0 ? port : XFER_DEFAULT_PORT;
	ctx->root_prefix = root_prefix;
	ctx->log_cb = log_cb;
	ctx->log_ud = log_ud;
	if (pin && pin[0]) {
		ctx->require_pin = 1;
		strncpy(ctx->pin, pin, sizeof(ctx->pin) - 1);
	}

	ctx->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (ctx->listen_fd < 0)
		return -1;
	setsockopt(ctx->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_ANY);
	sa.sin_port = htons((unsigned short)ctx->port);
	if (bind(ctx->listen_fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 ||
	    listen(ctx->listen_fd, 2) < 0) {
		close(ctx->listen_fd);
		ctx->listen_fd = -1;
		return -1;
	}
	set_nonblock(ctx->listen_fd);

	/* Best-effort UDP discovery listener */
	ctx->udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (ctx->udp_fd >= 0) {
		setsockopt(ctx->udp_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
		if (bind(ctx->udp_fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
			close(ctx->udp_fd);
			ctx->udp_fd = -1;
		} else {
			set_nonblock(ctx->udp_fd);
		}
	}

	ctx->running = 1;
	ctx->state = XFER_IDLE;
	ctx->dirty = 1;
	return 0;
}

void xfer_fill_fdset(struct xfer_ctx *ctx, fd_set *rfds, fd_set *wfds, int *maxfd)
{
	if (!ctx->running)
		return;
	if (ctx->listen_fd >= 0) {
		FD_SET(ctx->listen_fd, rfds);
		if (ctx->listen_fd > *maxfd)
			*maxfd = ctx->listen_fd;
	}
	if (ctx->udp_fd >= 0) {
		FD_SET(ctx->udp_fd, rfds);
		if (ctx->udp_fd > *maxfd)
			*maxfd = ctx->udp_fd;
	}
	if (ctx->client_fd >= 0) {
		if (ctx->state == XFER_SENDING) {
			FD_SET(ctx->client_fd, wfds);
		} else {
			FD_SET(ctx->client_fd, rfds);
		}
		if (ctx->client_fd > *maxfd)
			*maxfd = ctx->client_fd;
	}
}

int xfer_step(struct xfer_ctx *ctx, fd_set *rfds, fd_set *wfds)
{
	if (!ctx->running)
		return 0;

	ctx->dirty = 0;

	if (ctx->udp_fd >= 0 && FD_ISSET(ctx->udp_fd, rfds))
		step_udp(ctx);

	if (ctx->listen_fd >= 0 && FD_ISSET(ctx->listen_fd, rfds)) {
		struct sockaddr_in peer;
		socklen_t plen = sizeof(peer);
		int fd = accept(ctx->listen_fd, (struct sockaddr *)&peer, &plen);

		if (fd >= 0) {
			if (ctx->client_fd >= 0) {
				send_err(fd, "busy");
				close(fd);
			} else {
				char msg[64];

				set_nonblock(fd);
				ctx->client_fd = fd;
				ctx->state = XFER_CONNECTED;
				ctx->authed = ctx->require_pin ? 0 : 1;
				ctx->line_len = 0;
				strncpy(ctx->peer_ip, inet_ntoa(peer.sin_addr),
					sizeof(ctx->peer_ip) - 1);
				ctx->peer_ip[sizeof(ctx->peer_ip) - 1] = 0;
				msg[0] = 0;
				str_cat(msg, sizeof(msg), "Connected: ");
				str_cat(msg, sizeof(msg), ctx->peer_ip);
				emit_log(ctx, msg);
				ctx->dirty = 1;
			}
		}
	}

	if (ctx->client_fd >= 0) {
		if (ctx->state == XFER_SENDING && FD_ISSET(ctx->client_fd, wfds))
			step_sending(ctx);
		else if (ctx->state == XFER_RECEIVING && FD_ISSET(ctx->client_fd, rfds))
			step_receiving(ctx);
		else if (ctx->state == XFER_CONNECTED && FD_ISSET(ctx->client_fd, rfds))
			step_command_read(ctx);
	}

	return ctx->dirty;
}

void xfer_shutdown(struct xfer_ctx *ctx)
{
	if (!ctx->running)
		return;
	drop_client(ctx);
	if (ctx->listen_fd >= 0) {
		close(ctx->listen_fd);
		ctx->listen_fd = -1;
	}
	if (ctx->udp_fd >= 0) {
		close(ctx->udp_fd);
		ctx->udp_fd = -1;
	}
	ctx->running = 0;
	sync();
}

void xfer_get_local_ip(char *out, int cap)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	const char *ifs[2] = { "eth0", "sl0" };
	int i;

	if (cap > 0)
		out[0] = 0;
	if (s < 0)
		return;
	for (i = 0; i < 2; i++) {
		struct ifreq ifr;

		memset(&ifr, 0, sizeof(ifr));
		strcpy(ifr.ifr_name, ifs[i]);
		if (ioctl(s, SIOCGIFFLAGS, &ifr) == 0 && (ifr.ifr_flags & IFF_UP)) {
			if (ioctl(s, SIOCGIFADDR, &ifr) == 0) {
				struct sockaddr_in *sa = (struct sockaddr_in *)&ifr.ifr_addr;

				strncpy(out, inet_ntoa(sa->sin_addr), cap - 1);
				out[cap - 1] = 0;
				break;
			}
		}
	}
	close(s);
}

void xfer_gen_pin(char *out)
{
	unsigned int r = 0;
	int fd = open("/dev/urandom", O_RDONLY);
	int i;

	if (fd >= 0) {
		read(fd, &r, sizeof(r));
		close(fd);
	}
	if (r == 0)
		r = (unsigned int)time(NULL) ^ ((unsigned int)getpid() * 2654435761U);
	for (i = 0; i < 4; i++) {
		out[i] = (char)('0' + (r % 10));
		r /= 10;
	}
	out[4] = 0;
}
