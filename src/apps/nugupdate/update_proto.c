/*
 * update_proto.c: Lightweight LAN differential updater server (NUGUPD v1).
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

#include "update_proto.h"

/* ---- Tiny formatting & CRC32 helpers (no stdio) ---- */

int upd_u64_to_str(unsigned long v, char *out)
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

static void u32_to_hex8(uint32_t v, char *out)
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

static uint32_t parse_hex32(const char *s, const char **endp)
{
	uint32_t v = 0;

	for (;;) {
		char c = *s;
		uint32_t d;

		if (c >= '0' && c <= '9')
			d = (uint32_t)(c - '0');
		else if (c >= 'a' && c <= 'f')
			d = (uint32_t)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			d = (uint32_t)(c - 'A' + 10);
		else
			break;
		v = (v << 4) | d;
		s++;
	}
	if (endp)
		*endp = s;
	return v;
}

/* Nibble-at-a-time CRC32 (IEEE 802.3): only 64 bytes of ROM table */
static const uint32_t crc32_nib[16] = {
	0x00000000U, 0x1db71064U, 0x3b6e20c8U, 0x26d930acU,
	0x76dc4190U, 0x6b6b51f4U, 0x4db26158U, 0x5005713cU,
	0xedb88320U, 0xf00f9344U, 0xd6d6a3e8U, 0xcb61b38cU,
	0x9b64c2b0U, 0x86d3d2d4U, 0xa00ae278U, 0xbdbdf21cU
};

static uint32_t crc32_update(uint32_t crc, const unsigned char *buf, int len)
{
	int i;

	for (i = 0; i < len; i++) {
		crc ^= buf[i];
		crc = (crc >> 4) ^ crc32_nib[crc & 0xf];
		crc = (crc >> 4) ^ crc32_nib[crc & 0xf];
	}
	return crc;
}

static uint32_t crc32_buf(const unsigned char *buf, int len)
{
	return crc32_update(0xffffffffU, buf, len) ^ 0xffffffffU;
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

static void str_set(char *dst, int cap, const char *src)
{
	dst[0] = 0;
	str_cat(dst, cap, src);
}

static void emit_log(struct upd_ctx *ctx, const char *s)
{
	if (ctx->log_cb)
		ctx->log_cb(s, ctx->cb_ud);
}

static void emit_prog(struct upd_ctx *ctx, const char *label,
		      unsigned long done, unsigned long total)
{
	str_set(ctx->status_label, sizeof(ctx->status_label), label);
	ctx->bytes_done = done;
	ctx->bytes_total = total;
	if (ctx->prog_cb)
		ctx->prog_cb(label, done, total, ctx->cb_ud);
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
		} else if (n < 0 && errno == EINTR) {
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

	str_set(buf, sizeof(buf), "ERR ");
	str_cat(buf, sizeof(buf), msg);
	send_line(fd, buf);
}

static int write_full(int fd, const void *buf, int len)
{
	const unsigned char *p = (const unsigned char *)buf;
	int off = 0;

	while (off < len) {
		ssize_t w = write(fd, p + off, len - off);

		if (w < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (w == 0)
			return -1;
		off += (int)w;
	}
	return 0;
}

static int read_full(int fd, void *buf, int len)
{
	unsigned char *p = (unsigned char *)buf;
	int off = 0;

	while (off < len) {
		ssize_t r = read(fd, p + off, len - off);

		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r == 0)
			return off;
		off += (int)r;
	}
	return off;
}

/* ---- Path & filesystem helpers ---- */

static int valid_relpath(const char *rel)
{
	const char *p;

	if (!rel || !rel[0] || rel[0] == '/')
		return 0;
	if (strstr(rel, ".."))
		return 0;
	for (p = rel; *p; p++) {
		if ((unsigned char)*p < 0x20)
			return 0;
	}
	return 1;
}

static void mkdir_p(const char *path)
{
	char tmp[UPD_PATH_MAX];
	char *p;

	str_set(tmp, sizeof(tmp), path);
	for (p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = 0;
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
	mkdir(tmp, 0755);
}

static void ensure_parent_dir(const char *fullpath)
{
	const char *sl = strrchr(fullpath, '/');
	char dir[UPD_PATH_MAX];
	int len;

	if (!sl || sl == fullpath)
		return;
	len = (int)(sl - fullpath);
	if (len >= (int)sizeof(dir))
		len = (int)sizeof(dir) - 1;
	memcpy(dir, fullpath, len);
	dir[len] = 0;
	mkdir_p(dir);
}

static void make_app_tmp_path(const char *target, char *out, int cap)
{
	const char *sl = strrchr(target, '/');

	out[0] = 0;
	if (sl) {
		int dlen = (int)(sl - target) + 1;

		if (dlen >= cap - 16)
			dlen = cap - 16;
		memcpy(out, target, dlen);
		out[dlen] = 0;
		str_cat(out, cap, ".nugupd.tmp");
	} else {
		str_cat(out, cap, ".nugupd.tmp");
	}
}

static int file_crc32(const char *path, unsigned char *buf, int bufsz, uint32_t *out_crc)
{
	int fd = open(path, O_RDONLY);
	uint32_t crc = 0xffffffffU;
	ssize_t n;

	if (fd < 0)
		return -1;
	while ((n = read(fd, buf, bufsz)) > 0)
		crc = crc32_update(crc, buf, (int)n);
	close(fd);
	if (n < 0)
		return -1;
	*out_crc = crc ^ 0xffffffffU;
	return 0;
}

/* ---- Manifest cache helpers (/apps/.nugupdate.manifest) ---- */

static void mf_clear(struct upd_ctx *ctx)
{
	free(ctx->mf);
	ctx->mf = NULL;
	ctx->mf_count = 0;
	ctx->mf_cap = 0;
}

static int mf_find(struct upd_ctx *ctx, const char *rel)
{
	int i;

	for (i = 0; i < ctx->mf_count; i++) {
		if (strcmp(ctx->mf[i].rel, rel) == 0)
			return i;
	}
	return -1;
}

static void mf_append(struct upd_ctx *ctx, const char *rel, uint32_t crc, uint32_t size)
{
	if (ctx->mf_count >= ctx->mf_cap) {
		int ncap = ctx->mf_cap ? ctx->mf_cap * 2 : 64;
		struct upd_manifest_ent *nm = realloc(ctx->mf, (size_t)ncap * sizeof(*nm));

		if (!nm)
			return;
		ctx->mf = nm;
		ctx->mf_cap = ncap;
	}
	ctx->mf[ctx->mf_count].crc = crc;
	ctx->mf[ctx->mf_count].size = size;
	str_set(ctx->mf[ctx->mf_count].rel, sizeof(ctx->mf[ctx->mf_count].rel), rel);
	ctx->mf_count++;
}

static void mf_set(struct upd_ctx *ctx, const char *rel, uint32_t crc, uint32_t size)
{
	int idx = mf_find(ctx, rel);

	if (idx >= 0) {
		ctx->mf[idx].crc = crc;
		ctx->mf[idx].size = size;
		return;
	}
	mf_append(ctx, rel, crc, size);
}

static void mf_remove(struct upd_ctx *ctx, const char *rel)
{
	int idx = mf_find(ctx, rel);

	if (idx >= 0) {
		if (idx < ctx->mf_count - 1)
			ctx->mf[idx] = ctx->mf[ctx->mf_count - 1];
		ctx->mf_count--;
	}
}

static void mf_load(struct upd_ctx *ctx, int include_hidden)
{
	char path[UPD_PATH_MAX];
	int fd;
	char line[256];
	int llen = 0;
	unsigned char rbuf[512];
	ssize_t n;

	mf_clear(ctx);
	str_set(path, sizeof(path), ctx->apps_dir);
	str_cat(path, sizeof(path), "/.nugupdate.manifest");
	fd = open(path, O_RDONLY);
	if (fd < 0)
		return;
	while ((n = read(fd, rbuf, sizeof(rbuf))) > 0) {
		int i;

		for (i = 0; i < (int)n; i++) {
			char c = (char)rbuf[i];

			if (c == '\n') {
				const char *p = line;
				uint32_t crc, sz;

				line[llen] = 0;
				if (llen > 0 && line[llen - 1] == '\r')
					line[--llen] = 0;
				if (llen > 10) {
					crc = parse_hex32(p, &p);
					while (*p == ' ' || *p == '\t') p++;
					sz = (uint32_t)parse_ul(p, &p);
					while (*p == ' ' || *p == '\t') p++;
					if (*p && valid_relpath(p) &&
					    (include_hidden || p[0] != '.'))
						mf_append(ctx, p, crc, sz);
				}
				llen = 0;
			} else if (llen < (int)sizeof(line) - 1) {
				line[llen++] = c;
			}
		}
	}
	close(fd);
}

static int cmp_mf(const void *a, const void *b)
{
	const struct upd_manifest_ent *ea = a, *eb = b;

	return strcmp(ea->rel, eb->rel);
}

static void mf_save(struct upd_ctx *ctx)
{
	char path[UPD_PATH_MAX], tmp[UPD_PATH_MAX];
	char line[256], hex[10], num[24];
	int fd, i;

	if (ctx->mf_count > 1)
		qsort(ctx->mf, (size_t)ctx->mf_count, sizeof(ctx->mf[0]), cmp_mf);

	str_set(path, sizeof(path), ctx->apps_dir);
	str_cat(path, sizeof(path), "/.nugupdate.manifest");
	str_set(tmp, sizeof(tmp), ctx->apps_dir);
	str_cat(tmp, sizeof(tmp), "/.nugupd.tmp");

	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return;
	for (i = 0; i < ctx->mf_count; i++) {
		u32_to_hex8(ctx->mf[i].crc, hex);
		upd_u64_to_str(ctx->mf[i].size, num);
		str_set(line, sizeof(line), hex);
		str_cat(line, sizeof(line), " ");
		str_cat(line, sizeof(line), num);
		str_cat(line, sizeof(line), " ");
		str_cat(line, sizeof(line), ctx->mf[i].rel);
		str_cat(line, sizeof(line), "\n");
		write_full(fd, line, (int)strlen(line));
	}
	fsync(fd);
	close(fd);
	rename(tmp, path);
}

/* Walk /apps recursively and populate fresh manifest list */
struct walk_state {
	struct upd_ctx *ctx;
	struct upd_manifest_ent *out;
	int count;
	int cap;
	int force_verify;
	int include_hidden;
	int recomputed;
};

static void walk_apps_dir(struct walk_state *ws, const char *rel_prefix)
{
	char dirpath[UPD_PATH_MAX];
	DIR *d;
	struct dirent *de;

	str_set(dirpath, sizeof(dirpath), ws->ctx->apps_dir);
	if (rel_prefix[0]) {
		str_cat(dirpath, sizeof(dirpath), "/");
		str_cat(dirpath, sizeof(dirpath), rel_prefix);
	}
	d = opendir(dirpath);
	if (!d)
		return;
	while ((de = readdir(d)) != NULL) {
		char rel[192], full[UPD_PATH_MAX];
		struct stat st;

		if (de->d_name[0] == '.' &&
		    (de->d_name[1] == 0 || (de->d_name[1] == '.' && de->d_name[2] == 0)))
			continue;
		if (strcmp(de->d_name, ".apps.idx") == 0 ||
		    strcmp(de->d_name, ".nugupdate.manifest") == 0 ||
		    strcmp(de->d_name, ".nugupd.tmp") == 0 ||
		    strcmp(de->d_name, ".nugxfer.tmp") == 0 ||
		    strcmp(de->d_name, ".DS_Store") == 0 ||
		    strcmp(de->d_name, ".Trashes") == 0 ||
		    strcmp(de->d_name, ".Spotlight-V100") == 0 ||
		    strcmp(de->d_name, ".fseventsd") == 0 ||
		    (de->d_name[0] == '.' && de->d_name[1] == '_'))
			continue;
		if (!ws->include_hidden && de->d_name[0] == '.')
			continue;

		rel[0] = 0;
		if (rel_prefix[0]) {
			str_cat(rel, sizeof(rel), rel_prefix);
			str_cat(rel, sizeof(rel), "/");
		}
		str_cat(rel, sizeof(rel), de->d_name);

		str_set(full, sizeof(full), ws->ctx->apps_dir);
		str_cat(full, sizeof(full), "/");
		str_cat(full, sizeof(full), rel);

		if (lstat(full, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			walk_apps_dir(ws, rel);
		} else if (S_ISREG(st.st_mode)) {
			uint32_t crc = 0;
			int cached = ws->force_verify ? -1 : mf_find(ws->ctx, rel);

			if (cached >= 0 && ws->ctx->mf[cached].size == (uint32_t)st.st_size) {
				crc = ws->ctx->mf[cached].crc;
			} else {
				if (file_crc32(full, ws->ctx->io_buf, UPD_BUF_SIZE, &crc) != 0)
					continue;
				ws->recomputed++;
			}
			if (ws->count >= ws->cap) {
				int ncap = ws->cap ? ws->cap * 2 : 64;
				struct upd_manifest_ent *no = realloc(ws->out, (size_t)ncap * sizeof(*no));

				if (!no)
					continue;
				ws->out = no;
				ws->cap = ncap;
			}
			ws->out[ws->count].crc = crc;
			ws->out[ws->count].size = (uint32_t)st.st_size;
			str_set(ws->out[ws->count].rel, sizeof(ws->out[ws->count].rel), rel);
			ws->count++;
		}
	}
	closedir(d);
}

/* Rebuild /apps/.apps.idx (top-level files + 1-level visible subdirs like Games/) */
static int cmp_str_ptr(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void rebuild_apps_idx(struct upd_ctx *ctx)
{
	DIR *d, *sd;
	struct dirent *de, *sde;
	char *names[128];
	int count = 0, i;
	char path[UPD_PATH_MAX], tmp[UPD_PATH_MAX];
	int fd;

	d = opendir(ctx->apps_dir);
	if (!d)
		return;
	while ((de = readdir(d)) != NULL && count < 128) {
		char full[UPD_PATH_MAX];
		struct stat st;

		if (de->d_name[0] == '.')
			continue;
		str_set(full, sizeof(full), ctx->apps_dir);
		str_cat(full, sizeof(full), "/");
		str_cat(full, sizeof(full), de->d_name);
		if (stat(full, &st) != 0)
			continue;
		if (S_ISREG(st.st_mode)) {
			names[count] = strdup(de->d_name);
			if (names[count])
				count++;
		} else if (S_ISDIR(st.st_mode)) {
			sd = opendir(full);
			if (!sd)
				continue;
			while ((sde = readdir(sd)) != NULL && count < 128) {
				char sfull[UPD_PATH_MAX], rel[128];
				struct stat sst;

				if (sde->d_name[0] == '.')
					continue;
				str_set(sfull, sizeof(sfull), full);
				str_cat(sfull, sizeof(sfull), "/");
				str_cat(sfull, sizeof(sfull), sde->d_name);
				if (stat(sfull, &sst) != 0 || !S_ISREG(sst.st_mode))
					continue;
				str_set(rel, sizeof(rel), de->d_name);
				str_cat(rel, sizeof(rel), "/");
				str_cat(rel, sizeof(rel), sde->d_name);
				names[count] = strdup(rel);
				if (names[count])
					count++;
			}
			closedir(sd);
		}
	}
	closedir(d);

	if (count > 1)
		qsort(names, (size_t)count, sizeof(names[0]), cmp_str_ptr);

	str_set(path, sizeof(path), ctx->apps_dir);
	str_cat(path, sizeof(path), "/.apps.idx");
	str_set(tmp, sizeof(tmp), ctx->apps_dir);
	str_cat(tmp, sizeof(tmp), "/.nugupd.tmp");

	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		for (i = 0; i < count; i++) {
			write_full(fd, names[i], (int)strlen(names[i]));
			write_full(fd, "\n", 1);
		}
		fsync(fd);
		close(fd);
		rename(tmp, path);
	}
	for (i = 0; i < count; i++)
		free(names[i]);
}

/* ---- HD00 helpers ---- */

static int open_hd0_raw(struct upd_ctx *ctx, int flags, struct upd_machd_info *info)
{
	int fd = open(ctx->hd0_path, flags);

	if (fd < 0)
		return -1;
	if (ctx->mock_hd0) {
		struct stat st;

		if (fstat(fd, &st) != 0) {
			close(fd);
			return -1;
		}
		if (info) {
			info->base_block = 96;
			info->total_blocks = (uint32_t)(st.st_size / 512);
			info->hfs_blocks = info->total_blocks > 96 ? info->total_blocks - 96 : info->total_blocks;
			info->scsi_id = 0;
			info->ro = 0;
		}
		return fd;
	}
	if (info) {
		if (ioctl(fd, UPD_MACHD_GET_INFO, info) != 0) {
			close(fd);
			return -1;
		}
	}
	{
		int one = 1;

		if (ioctl(fd, UPD_MACHD_SET_RAW, &one) != 0) {
			close(fd);
			return -1;
		}
	}
	return fd;
}

/* Fast signature of HD00: CRC32 of blocks 0..7 + CRC32 of first 4 KB of HFS partition */
static int compute_hd0_sig(int hd_fd, uint32_t base_block, unsigned char *buf,
			   uint32_t *sig1, uint32_t *sig2)
{
	if (lseek(hd_fd, 0, SEEK_SET) < 0 || read_full(hd_fd, buf, 4096) != 4096)
		return -1;
	*sig1 = crc32_buf(buf, 4096);
	if (lseek(hd_fd, (off_t)base_block * 512, SEEK_SET) < 0 ||
	    read_full(hd_fd, buf, 4096) != 4096)
		return -1;
	*sig2 = crc32_buf(buf, 4096);
	return 0;
}

#define HASH_MAGIC "NUGHASH1"
#define PKG_MAGIC  "NUGOSPK1"

struct hash_hdr {
	char magic[8];
	uint32_t total_chunks;
	uint32_t sig1;
	uint32_t sig2;
};

struct pkg_hdr {
	char magic[8];
	uint32_t num_chunks;
	uint32_t image_size;
};

struct pkg_rec_hdr {
	uint32_t chunk_idx;
	uint32_t len;
	uint32_t crc;
};

static void hash_cache_path(struct upd_ctx *ctx, char *out, int cap)
{
	str_set(out, cap, ctx->root_dir);
	str_cat(out, cap, "/.config/nugupdate/hd00.hashes");
}

static void os_pkg_path(struct upd_ctx *ctx, char *out, int cap)
{
	str_set(out, cap, ctx->root_dir);
	str_cat(out, cap, "/.nugupdate_os.pkg");
}

static int load_hash_cache(struct upd_ctx *ctx, uint32_t want_chunks,
			   uint32_t sig1, uint32_t sig2, uint32_t *out)
{
	char path[UPD_PATH_MAX];
	struct hash_hdr hdr;
	int fd;
	size_t bytes = (size_t)want_chunks * sizeof(uint32_t);

	hash_cache_path(ctx, path, sizeof(path));
	fd = open(path, O_RDONLY);
	if (fd < 0)
		return -1;
	if (read_full(fd, &hdr, (int)sizeof(hdr)) != (int)sizeof(hdr) ||
	    memcmp(hdr.magic, HASH_MAGIC, 8) != 0 ||
	    hdr.total_chunks != want_chunks ||
	    hdr.sig1 != sig1 || hdr.sig2 != sig2) {
		close(fd);
		return -1;
	}
	if (read_full(fd, out, (int)bytes) != (int)bytes) {
		close(fd);
		return -1;
	}
	close(fd);
	return 0;
}

static void save_hash_cache(struct upd_ctx *ctx, uint32_t total_chunks,
			    uint32_t sig1, uint32_t sig2, const uint32_t *hashes)
{
	char path[UPD_PATH_MAX];
	struct hash_hdr hdr;
	int fd;

	hash_cache_path(ctx, path, sizeof(path));
	ensure_parent_dir(path);
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return;
	memcpy(hdr.magic, HASH_MAGIC, 8);
	hdr.total_chunks = total_chunks;
	hdr.sig1 = sig1;
	hdr.sig2 = sig2;
	write_full(fd, &hdr, (int)sizeof(hdr));
	write_full(fd, hashes, (int)((size_t)total_chunks * sizeof(uint32_t)));
	fsync(fd);
	close(fd);
}

/* ---- Client lifecycle ---- */

static void close_active_transfer(struct upd_ctx *ctx, int abort_xfer)
{
	if (ctx->file_fd >= 0) {
		close(ctx->file_fd);
		ctx->file_fd = -1;
	}
	if (abort_xfer && ctx->tmp_path[0])
		unlink(ctx->tmp_path);
	ctx->tmp_path[0] = 0;
	ctx->cur_path[0] = 0;
	ctx->cur_rel[0] = 0;

	if (abort_xfer && ctx->pkg_fd >= 0) {
		char ppath[UPD_PATH_MAX];

		close(ctx->pkg_fd);
		ctx->pkg_fd = -1;
		os_pkg_path(ctx, ppath, sizeof(ppath));
		unlink(ppath);
		ctx->stage_expected_chunks = 0;
		ctx->stage_received_chunks = 0;
	}
	ctx->bytes_done = 0;
	ctx->bytes_total = 0;
	ctx->cur_chunk_got = 0;
}

static void drop_client(struct upd_ctx *ctx)
{
	int abort_xfer = (ctx->state == UPD_RECV_APP || ctx->state == UPD_RECV_CHUNK ||
			  ctx->pkg_fd >= 0);

	if (ctx->commit_pending)
		abort_xfer = 0;
	close_active_transfer(ctx, abort_xfer);
	if (ctx->client_fd >= 0) {
		close(ctx->client_fd);
		ctx->client_fd = -1;
	}
	if (!ctx->commit_pending)
		ctx->state = UPD_IDLE;
	ctx->authed = 0;
	ctx->line_len = 0;
	if (ctx->peer_ip[0]) {
		char msg[64];

		str_set(msg, sizeof(msg), "Disconnected: ");
		str_cat(msg, sizeof(msg), ctx->peer_ip);
		emit_log(ctx, msg);
		ctx->peer_ip[0] = 0;
	}
	ctx->dirty = 1;
}

/* ---- Command handlers ---- */

static void cmd_hello(struct upd_ctx *ctx)
{
	char host[64], resp[160];

	memset(host, 0, sizeof(host));
	if (gethostname(host, sizeof(host) - 1) != 0 || !host[0])
		strcpy(host, "mac68k");

	str_set(resp, sizeof(resp), "OK NUGUPD 1 ");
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

static void cmd_auth(struct upd_ctx *ctx, const char *arg)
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

static void cmd_apps_manifest(struct upd_ctx *ctx, int force_verify, int include_hidden)
{
	struct walk_state ws;
	char line[256], hex[10], num[24];
	int i;

	emit_log(ctx, force_verify ? "Scanning /apps (full CRC)..." : "Reading /apps manifest...");
	emit_prog(ctx, "Checking /apps...", 0, 0);
	mf_load(ctx, include_hidden);

	memset(&ws, 0, sizeof(ws));
	ws.ctx = ctx;
	ws.force_verify = force_verify;
	ws.include_hidden = include_hidden;
	walk_apps_dir(&ws, "");

	if (ws.count > 1)
		qsort(ws.out, (size_t)ws.count, sizeof(ws.out[0]), cmp_mf);

	mf_clear(ctx);
	ctx->mf = ws.out;
	ctx->mf_count = ws.count;
	ctx->mf_cap = ws.cap;
	if (ws.recomputed > 0)
		mf_save(ctx);

	str_set(line, sizeof(line), "OK ");
	upd_u64_to_str((unsigned long)ws.count, num);
	str_cat(line, sizeof(line), num);
	send_line(ctx->client_fd, line);

	for (i = 0; i < ws.count; i++) {
		u32_to_hex8(ws.out[i].crc, hex);
		upd_u64_to_str(ws.out[i].size, num);
		str_set(line, sizeof(line), hex);
		str_cat(line, sizeof(line), "\t");
		str_cat(line, sizeof(line), num);
		str_cat(line, sizeof(line), "\t");
		str_cat(line, sizeof(line), ws.out[i].rel);
		if (send_all(ctx->client_fd, line, (int)strlen(line)) < 0 ||
		    send_all(ctx->client_fd, "\n", 1) < 0)
			break;
	}
	ctx->dirty = 1;
}

static void cmd_app_put(struct upd_ctx *ctx, const char *arg)
{
	const char *p = arg;
	unsigned long size;
	unsigned int mode;
	char full[UPD_PATH_MAX];
	int fd;

	size = parse_ul(p, &p);
	while (*p == ' ') p++;
	mode = parse_oct(p, &p);
	while (*p == ' ') p++;
	if (!valid_relpath(p)) {
		send_err(ctx->client_fd, "bad path");
		return;
	}
	if (mode == 0)
		mode = 0755;

	str_set(full, sizeof(full), ctx->apps_dir);
	str_cat(full, sizeof(full), "/");
	str_cat(full, sizeof(full), p);
	ensure_parent_dir(full);
	make_app_tmp_path(full, ctx->tmp_path, sizeof(ctx->tmp_path));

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
	str_set(ctx->cur_rel, sizeof(ctx->cur_rel), p);
	str_set(ctx->cur_path, sizeof(ctx->cur_path), full);
	str_set(ctx->status_label, sizeof(ctx->status_label), "App: ");
	str_cat(ctx->status_label, sizeof(ctx->status_label), p);

	send_line(ctx->client_fd, "READY");

	if (size == 0) {
		char ok_line[24], hex[10];
		uint32_t fcrc = ctx->crc ^ 0xffffffffU;

		fsync(ctx->file_fd);
		close(ctx->file_fd);
		ctx->file_fd = -1;
		chmod(ctx->tmp_path, ctx->file_mode);
		if (rename(ctx->tmp_path, ctx->cur_path) != 0) {
			unlink(ctx->tmp_path);
			ctx->tmp_path[0] = 0;
			send_err(ctx->client_fd, "rename");
		} else {
			mf_set(ctx, ctx->cur_rel, fcrc, 0);
			u32_to_hex8(fcrc, hex);
			str_set(ok_line, sizeof(ok_line), "OK ");
			str_cat(ok_line, sizeof(ok_line), hex);
			send_line(ctx->client_fd, ok_line);
		}
		close_active_transfer(ctx, 0);
		ctx->state = UPD_CONNECTED;
		ctx->dirty = 1;
		return;
	}

	ctx->state = UPD_RECV_APP;
	ctx->dirty = 1;
}

static void cmd_app_rm(struct upd_ctx *ctx, const char *arg)
{
	char full[UPD_PATH_MAX], msg[96];

	if (!valid_relpath(arg)) {
		send_err(ctx->client_fd, "bad path");
		return;
	}
	str_set(full, sizeof(full), ctx->apps_dir);
	str_cat(full, sizeof(full), "/");
	str_cat(full, sizeof(full), arg);
	if (unlink(full) != 0 && errno != ENOENT) {
		send_err(ctx->client_fd, "unlink");
		return;
	}
	mf_remove(ctx, arg);
	str_set(msg, sizeof(msg), "Removed ");
	str_cat(msg, sizeof(msg), arg);
	emit_log(ctx, msg);
	send_line(ctx->client_fd, "OK");
	ctx->dirty = 1;
}

static void cmd_apps_finish(struct upd_ctx *ctx)
{
	rebuild_apps_idx(ctx);
	mf_save(ctx);
	sync();
	if (ctx->apps_reload_cb)
		ctx->apps_reload_cb(ctx->cb_ud);
	emit_log(ctx, "Apps updated & menu refreshed");
	send_line(ctx->client_fd, "OK");
	ctx->dirty = 1;
}

static void cmd_os_info(struct upd_ctx *ctx)
{
	struct upd_machd_info info;
	int fd = open_hd0_raw(ctx, O_RDONLY, &info);
	char line[128], num[24];

	if (fd < 0) {
		send_err(ctx->client_fd, "hd0 open/ioctl");
		return;
	}
	close(fd);

	str_set(line, sizeof(line), "OK ");
	upd_u64_to_str((unsigned long)info.total_blocks * 512UL, num);
	str_cat(line, sizeof(line), num);
	str_cat(line, sizeof(line), " ");
	upd_u64_to_str((unsigned long)info.base_block, num);
	str_cat(line, sizeof(line), num);
	str_cat(line, sizeof(line), " ");
	upd_u64_to_str((unsigned long)info.hfs_blocks, num);
	str_cat(line, sizeof(line), num);
	str_cat(line, sizeof(line), " ");
	upd_u64_to_str((unsigned long)info.ro, num);
	str_cat(line, sizeof(line), num);
	str_cat(line, sizeof(line), " ");
	upd_u64_to_str(UPD_CHUNK_SIZE, num);
	str_cat(line, sizeof(line), num);
	send_line(ctx->client_fd, line);
}

static void cmd_os_hashes(struct upd_ctx *ctx, int force_scan)
{
	struct upd_machd_info info;
	int fd = open_hd0_raw(ctx, O_RDONLY, &info);
	uint32_t total_bytes, total_chunks, sig1 = 0, sig2 = 0, i;
	uint32_t *hashes;
	int cached = 0;
	char line[64], num[24], hex[10];

	if (fd < 0) {
		send_err(ctx->client_fd, "hd0 open");
		return;
	}
	total_bytes = info.total_blocks * 512U;
	total_chunks = (total_bytes + UPD_CHUNK_SIZE - 1U) / UPD_CHUNK_SIZE;
	hashes = malloc((size_t)total_chunks * sizeof(uint32_t));
	if (!hashes) {
		close(fd);
		send_err(ctx->client_fd, "oom");
		return;
	}

	if (compute_hd0_sig(fd, info.base_block, ctx->io_buf, &sig1, &sig2) != 0) {
		free(hashes);
		close(fd);
		send_err(ctx->client_fd, "hd0 sig");
		return;
	}

	if (!force_scan && load_hash_cache(ctx, total_chunks, sig1, sig2, hashes) == 0) {
		cached = 1;
		emit_log(ctx, "HD00 hash cache hit");
	} else {
		emit_log(ctx, "Scanning HD00 chunks...");
		if (lseek(fd, 0, SEEK_SET) < 0) {
			free(hashes);
			close(fd);
			send_err(ctx->client_fd, "hd0 seek");
			return;
		}
		for (i = 0; i < total_chunks; i++) {
			uint32_t off = i * UPD_CHUNK_SIZE;
			int want = (int)((total_bytes - off) > UPD_CHUNK_SIZE
					 ? UPD_CHUNK_SIZE : (total_bytes - off));
			int got = read_full(fd, ctx->chunk_buf, want);

			if (got != want) {
				free(hashes);
				close(fd);
				send_err(ctx->client_fd, "hd0 read");
				return;
			}
			hashes[i] = crc32_buf(ctx->chunk_buf, want);
			if ((i & 7U) == 0 || i + 1 == total_chunks)
				emit_prog(ctx, "Scanning HD00...", i + 1, total_chunks);
		}
		save_hash_cache(ctx, total_chunks, sig1, sig2, hashes);
	}
	close(fd);

	str_set(line, sizeof(line), "OK ");
	upd_u64_to_str(total_chunks, num);
	str_cat(line, sizeof(line), num);
	str_cat(line, sizeof(line), cached ? " cached" : " scanned");
	send_line(ctx->client_fd, line);

	for (i = 0; i < total_chunks; i++) {
		u32_to_hex8(hashes[i], hex);
		if (send_all(ctx->client_fd, hex, 8) < 0 ||
		    send_all(ctx->client_fd, "\n", 1) < 0)
			break;
	}
	free(hashes);
	ctx->dirty = 1;
}

static void cmd_os_stage_begin(struct upd_ctx *ctx, const char *arg)
{
	const char *p = arg;
	uint32_t num_chunks, img_size;
	struct upd_machd_info info;
	struct pkg_hdr hdr;
	char ppath[UPD_PATH_MAX];
	int hfd;

	num_chunks = (uint32_t)parse_ul(p, &p);
	while (*p == ' ') p++;
	img_size = (uint32_t)parse_ul(p, &p);

	hfd = open_hd0_raw(ctx, O_RDWR, &info);
	if (hfd < 0) {
		send_err(ctx->client_fd, "hd0 not writable");
		return;
	}
	close(hfd);
	if (info.ro) {
		send_err(ctx->client_fd, "hd0 read-only");
		return;
	}
	if (img_size == 0 || img_size > info.total_blocks * 512U) {
		send_err(ctx->client_fd, "image larger than hd0");
		return;
	}

	if (ctx->pkg_fd >= 0) {
		close(ctx->pkg_fd);
		ctx->pkg_fd = -1;
	}
	os_pkg_path(ctx, ppath, sizeof(ppath));
	ctx->pkg_fd = open(ppath, O_RDWR | O_CREAT | O_TRUNC, 0644);
	if (ctx->pkg_fd < 0) {
		send_err(ctx->client_fd, "stage file create");
		return;
	}
	memcpy(hdr.magic, PKG_MAGIC, 8);
	hdr.num_chunks = num_chunks;
	hdr.image_size = img_size;
	if (write_full(ctx->pkg_fd, &hdr, (int)sizeof(hdr)) != 0) {
		close(ctx->pkg_fd);
		ctx->pkg_fd = -1;
		unlink(ppath);
		send_err(ctx->client_fd, "stage write");
		return;
	}
	ctx->stage_expected_chunks = num_chunks;
	ctx->stage_received_chunks = 0;
	ctx->stage_image_size = img_size;
	emit_log(ctx, "Staging OS update on /root...");
	send_line(ctx->client_fd, "OK");
	ctx->dirty = 1;
}

static void cmd_os_stage_chunk(struct upd_ctx *ctx, const char *arg)
{
	const char *p = arg;
	uint32_t idx, len, crc;

	if (ctx->pkg_fd < 0) {
		send_err(ctx->client_fd, "not staging");
		return;
	}
	idx = (uint32_t)parse_ul(p, &p);
	while (*p == ' ') p++;
	len = (uint32_t)parse_ul(p, &p);
	while (*p == ' ') p++;
	crc = parse_hex32(p, &p);

	if (len == 0 || len > UPD_CHUNK_SIZE ||
	    (uint64_t)idx * UPD_CHUNK_SIZE + len > ctx->stage_image_size) {
		send_err(ctx->client_fd, "bad chunk bounds");
		return;
	}

	ctx->cur_chunk_idx = idx;
	ctx->cur_chunk_len = len;
	ctx->cur_chunk_expect_crc = crc;
	ctx->cur_chunk_got = 0;
	ctx->bytes_done = ctx->stage_received_chunks;
	ctx->bytes_total = ctx->stage_expected_chunks;
	str_set(ctx->status_label, sizeof(ctx->status_label), "Staging OS update...");

	send_line(ctx->client_fd, "READY");
	ctx->state = UPD_RECV_CHUNK;
	ctx->dirty = 1;
}

static void cmd_os_commit(struct upd_ctx *ctx)
{
	if (ctx->pkg_fd < 0 || ctx->stage_received_chunks != ctx->stage_expected_chunks) {
		send_err(ctx->client_fd, "incomplete stage");
		return;
	}
	fsync(ctx->pkg_fd);
	close(ctx->pkg_fd);
	ctx->pkg_fd = -1;

	ctx->commit_pending = 1;
	ctx->state = UPD_APPLYING_OS;
	send_line(ctx->client_fd, "OK APPLYING");
	emit_log(ctx, "Staged OK; applying to HD00...");
	drop_client(ctx);
}

static void dispatch_line(struct upd_ctx *ctx, char *line)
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

	if (strcmp(line, "APPS_MANIFEST") == 0)
		cmd_apps_manifest(ctx, 0, 0);
	else if (strcmp(line, "APPS_MANIFEST all") == 0)
		cmd_apps_manifest(ctx, 0, 1);
	else if (strcmp(line, "APPS_MANIFEST verify") == 0)
		cmd_apps_manifest(ctx, 1, 0);
	else if (strcmp(line, "APPS_MANIFEST all verify") == 0)
		cmd_apps_manifest(ctx, 1, 1);
	else if (strncmp(line, "APP_PUT ", 8) == 0)
		cmd_app_put(ctx, line + 8);
	else if (strncmp(line, "APP_RM ", 7) == 0)
		cmd_app_rm(ctx, line + 7);
	else if (strcmp(line, "APPS_FINISH") == 0)
		cmd_apps_finish(ctx);
	else if (strcmp(line, "OS_INFO") == 0)
		cmd_os_info(ctx);
	else if (strcmp(line, "OS_HASHES") == 0)
		cmd_os_hashes(ctx, 0);
	else if (strcmp(line, "OS_HASHES force") == 0)
		cmd_os_hashes(ctx, 1);
	else if (strncmp(line, "OS_STAGE_BEGIN ", 15) == 0)
		cmd_os_stage_begin(ctx, line + 15);
	else if (strncmp(line, "OS_STAGE_CHUNK ", 15) == 0)
		cmd_os_stage_chunk(ctx, line + 15);
	else if (strcmp(line, "OS_COMMIT") == 0)
		cmd_os_commit(ctx);
	else if (strcmp(line, "SYNC") == 0) {
		sync();
		send_line(ctx->client_fd, "OK");
		emit_log(ctx, "Disks synced");
	} else {
		send_err(ctx->client_fd, "unknown command");
	}
}

/* ---- Local 2-phase OS commit (reads /root/.nugupdate_os.pkg -> writes /dev/hd0) ---- */

int upd_apply_staged_os(struct upd_ctx *ctx)
{
	char ppath[UPD_PATH_MAX];
	struct pkg_hdr hdr;
	struct pkg_rec_hdr rh;
	struct upd_machd_info info;
	int pfd = -1, hfd = -1;
	uint32_t i, total_bytes, total_chunks;
	uint32_t sig1 = 0, sig2 = 0;
	uint32_t *hashes = NULL;
	int have_hashes = 0;

	os_pkg_path(ctx, ppath, sizeof(ppath));
	pfd = open(ppath, O_RDONLY);
	if (pfd < 0)
		return -1;
	if (read_full(pfd, &hdr, (int)sizeof(hdr)) != (int)sizeof(hdr) ||
	    memcmp(hdr.magic, PKG_MAGIC, 8) != 0) {
		close(pfd);
		return -1;
	}

	/* Pass 1: Verify every staged chunk on /root BEFORE touching HD00 */
	emit_prog(ctx, "Verifying staged OS...", 0, hdr.num_chunks);
	for (i = 0; i < hdr.num_chunks; i++) {
		uint32_t got_crc;

		if (read_full(pfd, &rh, (int)sizeof(rh)) != (int)sizeof(rh) ||
		    rh.len == 0 || rh.len > UPD_CHUNK_SIZE ||
		    read_full(pfd, ctx->chunk_buf, (int)rh.len) != (int)rh.len) {
			close(pfd);
			return -1;
		}
		got_crc = crc32_buf(ctx->chunk_buf, (int)rh.len);
		if (got_crc != rh.crc) {
			close(pfd);
			return -1;
		}
	}

	/* Open HD00 raw read/write */
	hfd = open_hd0_raw(ctx, O_RDWR, &info);
	if (hfd < 0 || info.ro) {
		if (hfd >= 0) close(hfd);
		close(pfd);
		return -1;
	}
	total_bytes = info.total_blocks * 512U;
	total_chunks = (total_bytes + UPD_CHUNK_SIZE - 1U) / UPD_CHUNK_SIZE;
	hashes = malloc((size_t)total_chunks * sizeof(uint32_t));
	if (hashes && compute_hd0_sig(hfd, info.base_block, ctx->io_buf, &sig1, &sig2) == 0 &&
	    load_hash_cache(ctx, total_chunks, sig1, sig2, hashes) == 0) {
		have_hashes = 1;
	}

	/* Pass 2: Write verified chunks to HD00 */
	if (lseek(pfd, (off_t)sizeof(hdr), SEEK_SET) < 0) {
		free(hashes);
		close(hfd);
		close(pfd);
		return -1;
	}
	for (i = 0; i < hdr.num_chunks; i++) {
		off_t dst_off;

		if (read_full(pfd, &rh, (int)sizeof(rh)) != (int)sizeof(rh) ||
		    read_full(pfd, ctx->chunk_buf, (int)rh.len) != (int)rh.len) {
			free(hashes);
			close(hfd);
			close(pfd);
			return -1;
		}
		dst_off = (off_t)rh.chunk_idx * UPD_CHUNK_SIZE;
		if (lseek(hfd, dst_off, SEEK_SET) < 0 ||
		    write_full(hfd, ctx->chunk_buf, (int)rh.len) != 0) {
			free(hashes);
			close(hfd);
			close(pfd);
			return -1;
		}
		if (have_hashes && rh.chunk_idx < total_chunks)
			hashes[rh.chunk_idx] = rh.crc;
		emit_prog(ctx, "Writing HD00... DO NOT POWER OFF", i + 1, hdr.num_chunks);
	}

	if (have_hashes &&
	    compute_hd0_sig(hfd, info.base_block, ctx->io_buf, &sig1, &sig2) == 0) {
		save_hash_cache(ctx, total_chunks, sig1, sig2, hashes);
	}
	free(hashes);
	close(hfd);
	close(pfd);
	unlink(ppath);
	sync();
	ctx->commit_pending = 0;
	return 0;
}

/* ---- Streaming steps ---- */

static void step_recv_app(struct upd_ctx *ctx)
{
	unsigned long rem = ctx->bytes_total - ctx->bytes_done;
	int want = rem > UPD_BUF_SIZE ? UPD_BUF_SIZE : (int)rem;
	ssize_t n = recv(ctx->client_fd, ctx->io_buf, want, 0);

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
	if (write_full(ctx->file_fd, ctx->io_buf, (int)n) != 0) {
		send_err(ctx->client_fd, "write");
		close_active_transfer(ctx, 1);
		ctx->state = UPD_CONNECTED;
		ctx->dirty = 1;
		return;
	}
	ctx->crc = crc32_update(ctx->crc, ctx->io_buf, (int)n);
	ctx->bytes_done += (unsigned long)n;
	ctx->dirty = 1;

	if (ctx->bytes_done >= ctx->bytes_total) {
		char ok_line[24], hex[10], msg[96];
		uint32_t fcrc = ctx->crc ^ 0xffffffffU;

		fsync(ctx->file_fd);
		close(ctx->file_fd);
		ctx->file_fd = -1;
		chmod(ctx->tmp_path, ctx->file_mode);
		if (rename(ctx->tmp_path, ctx->cur_path) != 0) {
			unlink(ctx->tmp_path);
			ctx->tmp_path[0] = 0;
			send_err(ctx->client_fd, "rename");
		} else {
			mf_set(ctx, ctx->cur_rel, fcrc, (uint32_t)ctx->bytes_total);
			u32_to_hex8(fcrc, hex);
			str_set(ok_line, sizeof(ok_line), "OK ");
			str_cat(ok_line, sizeof(ok_line), hex);
			send_line(ctx->client_fd, ok_line);

			str_set(msg, sizeof(msg), "Updated ");
			str_cat(msg, sizeof(msg), ctx->cur_rel);
			emit_log(ctx, msg);
		}
		close_active_transfer(ctx, 0);
		ctx->state = UPD_CONNECTED;
		ctx->dirty = 1;
	}
}

static void step_recv_chunk(struct upd_ctx *ctx)
{
	uint32_t rem = ctx->cur_chunk_len - ctx->cur_chunk_got;
	ssize_t n = recv(ctx->client_fd, ctx->chunk_buf + ctx->cur_chunk_got, rem, 0);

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
	ctx->cur_chunk_got += (uint32_t)n;
	if (ctx->cur_chunk_got < ctx->cur_chunk_len)
		return;

	{
		uint32_t got_crc = crc32_buf(ctx->chunk_buf, (int)ctx->cur_chunk_len);
		struct pkg_rec_hdr rh;
		char ok_line[24], hex[10];

		if (got_crc != ctx->cur_chunk_expect_crc) {
			send_err(ctx->client_fd, "crc mismatch");
			ctx->state = UPD_CONNECTED;
			ctx->dirty = 1;
			return;
		}
		rh.chunk_idx = ctx->cur_chunk_idx;
		rh.len = ctx->cur_chunk_len;
		rh.crc = got_crc;
		if (write_full(ctx->pkg_fd, &rh, (int)sizeof(rh)) != 0 ||
		    write_full(ctx->pkg_fd, ctx->chunk_buf, (int)ctx->cur_chunk_len) != 0) {
			send_err(ctx->client_fd, "stage write");
			ctx->state = UPD_CONNECTED;
			ctx->dirty = 1;
			return;
		}
		ctx->stage_received_chunks++;
		ctx->bytes_done = ctx->stage_received_chunks;
		ctx->bytes_total = ctx->stage_expected_chunks;
		u32_to_hex8(got_crc, hex);
		str_set(ok_line, sizeof(ok_line), "OK ");
		str_cat(ok_line, sizeof(ok_line), hex);
		send_line(ctx->client_fd, ok_line);
		ctx->state = UPD_CONNECTED;
		ctx->dirty = 1;
	}
}

static void step_command_read(struct upd_ctx *ctx)
{
	char ch;
	ssize_t n;

	while (ctx->state == UPD_CONNECTED && ctx->client_fd >= 0) {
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
		} else if (ctx->line_len < UPD_LINE_MAX - 1) {
			ctx->line_buf[ctx->line_len++] = ch;
		}
	}
}

/* ---- UDP Discovery ---- */

static void step_udp(struct upd_ctx *ctx)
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
	if (strncmp(buf, "NUGUPD?", 7) != 0)
		return;

	memset(host, 0, sizeof(host));
	if (gethostname(host, sizeof(host) - 1) != 0 || !host[0])
		strcpy(host, "mac68k");

	str_set(resp, sizeof(resp), "NUGUPD! ");
	str_cat(resp, sizeof(resp), host);
#if defined(__mc68020__)
	str_cat(resp, sizeof(resp), " 68020 ");
#elif defined(__m68k__)
	str_cat(resp, sizeof(resp), " 68000 ");
#else
	str_cat(resp, sizeof(resp), " host ");
#endif
	upd_u64_to_str((unsigned long)ctx->port, pnum);
	str_cat(resp, sizeof(resp), pnum);
	str_cat(resp, sizeof(resp), ctx->require_pin ? " 1\n" : " 0\n");

	sendto(ctx->udp_fd, resp, strlen(resp), 0, (struct sockaddr *)&from, flen);
}

/* ---- Public API ---- */

int upd_init(struct upd_ctx *ctx, int port, const char *pin,
	     upd_log_fn log_cb, upd_progress_fn prog_cb,
	     upd_apps_reload_fn apps_reload_cb, void *cb_ud)
{
	struct sockaddr_in sa;
	int one = 1;

	memset(ctx, 0, sizeof(*ctx));
	ctx->listen_fd = -1;
	ctx->udp_fd = -1;
	ctx->client_fd = -1;
	ctx->file_fd = -1;
	ctx->pkg_fd = -1;
	ctx->port = port > 0 ? port : UPD_DEFAULT_PORT;
	ctx->apps_dir = "/apps";
	ctx->root_dir = "/root";
	ctx->hd0_path = "/dev/hd0";
	ctx->log_cb = log_cb;
	ctx->prog_cb = prog_cb;
	ctx->apps_reload_cb = apps_reload_cb;
	ctx->cb_ud = cb_ud;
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
	ctx->state = UPD_IDLE;
	ctx->dirty = 1;
	return 0;
}

void upd_fill_fdset(struct upd_ctx *ctx, fd_set *rfds, fd_set *wfds, int *maxfd)
{
	(void)wfds;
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
		FD_SET(ctx->client_fd, rfds);
		if (ctx->client_fd > *maxfd)
			*maxfd = ctx->client_fd;
	}
}

int upd_step(struct upd_ctx *ctx, fd_set *rfds, fd_set *wfds)
{
	(void)wfds;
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
			if (ctx->client_fd >= 0 || ctx->commit_pending) {
				send_err(fd, "busy");
				close(fd);
			} else {
				char msg[64];

				set_nonblock(fd);
				ctx->client_fd = fd;
				ctx->state = UPD_CONNECTED;
				ctx->authed = ctx->require_pin ? 0 : 1;
				ctx->line_len = 0;
				strncpy(ctx->peer_ip, inet_ntoa(peer.sin_addr),
					sizeof(ctx->peer_ip) - 1);
				ctx->peer_ip[sizeof(ctx->peer_ip) - 1] = 0;
				str_set(msg, sizeof(msg), "Connected: ");
				str_cat(msg, sizeof(msg), ctx->peer_ip);
				emit_log(ctx, msg);
				ctx->dirty = 1;
			}
		}
	}

	if (ctx->client_fd >= 0 && FD_ISSET(ctx->client_fd, rfds)) {
		if (ctx->state == UPD_RECV_APP)
			step_recv_app(ctx);
		else if (ctx->state == UPD_RECV_CHUNK)
			step_recv_chunk(ctx);
		else if (ctx->state == UPD_CONNECTED)
			step_command_read(ctx);
	}

	return ctx->dirty;
}

void upd_shutdown(struct upd_ctx *ctx)
{
	if (!ctx->running)
		return;
	drop_client(ctx);
	mf_clear(ctx);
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

void upd_get_local_ip(char *out, int cap)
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

void upd_gen_pin(char *out)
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
