/*
 * NugMon: CPU, memory, and largest free contiguous block monitor.
 * Standalone NugDesk SDK app (nugapp.h).
 */
#include <fcntl.h>
#include <string.h>
#include <sys/sysinfo.h>
#include <unistd.h>
#include "nugapp.h"

#define MON_W	80
#define FW	6
#define FH	13
#define GW	(MON_W - 8)
#define GH	24
#define MON_H	(3 + FH + GH + 4 + FH + 11 + FH + 3)
#define MON_MS	2000

static unsigned char hist[GW];
static int cpu_pct;
static unsigned long free_k, total_k, block_k;
static unsigned long last_up, last_idle;
static int win;

static int slurp(const char *path, char *buf, int cap)
{
	int fd = open(path, O_RDONLY), n;

	if (fd < 0)
		return 0;
	n = read(fd, buf, cap - 1);
	close(fd);
	if (n < 0)
		n = 0;
	buf[n] = 0;
	return n;
}

static unsigned long pnum(char **pp)
{
	char *p = *pp;
	unsigned long v = 0;

	while (*p == ' ' || *p == '\t')
		p++;
	while (*p >= '0' && *p <= '9')
		v = v * 10 + (*p++ - '0');
	*pp = p;
	return v;
}

static unsigned long hundredths(char **pp)
{
	unsigned long v = pnum(pp) * 100;
	char *p = *pp;

	if (*p == '.') {
		p++;
		if (*p >= '0' && *p <= '9')
			v += (*p++ - '0') * 10;
		if (*p >= '0' && *p <= '9')
			v += *p++ - '0';
		while (*p >= '0' && *p <= '9')
			p++;
	}
	*pp = p;
	return v;
}

static unsigned long block_largest(void)
{
	char buf[512], *p = buf;
	unsigned long best = 0;
	int ord;

	if (!slurp("/proc/buddyinfo", buf, sizeof(buf)))
		return 0;
	while (*p) {
		char *e = strchr(p, '\n');
		char *q = strstr(p, "Normal");

		if (!q)
			q = strstr(p, "DMA");
		if (q && (!e || q < e)) {
			while (*q && *q != ' ' && *q != '\t')
				q++;
			for (ord = 0; ord < 16 && *q && *q != '\n'; ord++) {
				unsigned long c = pnum(&q);

				if (c) {
					unsigned long sz = 4096UL << ord;
					if (sz > best)
						best = sz;
				}
			}
		}
		if (!e)
			break;
		p = e + 1;
	}
	return best;
}

static void sample(void)
{
	char buf[128], *p = buf;
	struct sysinfo si;
	unsigned long up, idle;

	if (slurp("/proc/uptime", buf, sizeof(buf))) {
		up = hundredths(&p);
		idle = hundredths(&p);
		if (last_up && up > last_up) {
			unsigned long du = up - last_up;
			unsigned long di = idle > last_idle ? idle - last_idle : 0;

			cpu_pct = di >= du ? 0 : 100 - (int)(di * 100 / du);
		}
		last_up = up;
		last_idle = idle;
	}
	memmove(hist, hist + 1, GW - 1);
	hist[GW - 1] = (unsigned char)(cpu_pct > 100 ? 100 : cpu_pct);
	if (!sysinfo(&si)) {
		free_k = si.freeram * si.mem_unit / 1024;
		total_k = si.totalram * si.mem_unit / 1024;
	}
	block_k = block_largest() / 1024;
}

static char *put_str(char *d, const char *s)
{
	while (*s)
		*d++ = *s++;
	*d = 0;
	return d;
}

static char *put_num(char *d, unsigned long v)
{
	char t[16];
	int n = 0;

	do {
		t[n++] = '0' + (v % 10);
		v /= 10;
	} while (v);
	while (n--)
		*d++ = t[n];
	*d = 0;
	return d;
}

static void draw_line(int x, int y, const char *label, unsigned long v, const char *unit)
{
	char s[24], *p;
	int l;

	p = put_str(s, label);
	p = put_num(p, v);
	put_str(p, unit);
	l = strlen(s);
	nug_text(win, x, y, NUG_MONO, NUG_CELLS, s, l);
	if (l * FW < MON_W - 8)
		nug_fill(win, x + l * FW, y, x + MON_W - 8, y + FH, NUG_WHITE);
}

static void draw(void)
{
	int y = 3, i, bw;

	nug_fill(win, 0, 0, MON_W, MON_H, NUG_WHITE);
	draw_line(4, y, "CPU ", cpu_pct, "%");
	y += FH;
	nug_frame(win, 3, y - 1, 3 + GW + 2, y - 1 + GH + 2);
	for (i = 0; i < GW; i++) {
		int n = (hist[i] * GH + 50) / 100;

		if (n < GH)
			nug_fill(win, 4 + i, y, 5 + i, y + GH - n, NUG_WHITE);
		if (n > 0)
			nug_fill(win, 4 + i, y + GH - n, 5 + i, y + GH, NUG_BLACK);
	}
	y += GH + 4;
	draw_line(4, y, "Free ", free_k, "K");
	y += FH;
	bw = total_k ? (int)((long)(MON_W - 10) * (long)(total_k - free_k) / (long)total_k) : 0;
	if (bw < 0)
		bw = 0;
	if (bw > MON_W - 10)
		bw = MON_W - 10;
	nug_frame(win, 4, y, 4 + MON_W - 8, y + 8);
	if (bw > 0)
		nug_fill(win, 5, y + 1, 5 + bw, y + 7, NUG_BLACK);
	if (bw < MON_W - 10)
		nug_fill(win, 5 + bw, y + 1, MON_W - 5, y + 7, NUG_WHITE);
	y += 11;
	draw_line(4, y, "Block ", block_k, "K");
	nug_show();
}

int main(void)
{
	struct nug_event e;

	if (nug_init() < 0)
		return 1;
	nug_about("NugMon\nCPU, memory, and largest free block monitor.");
	win = nug_window_at(8, 26, MON_W, MON_H, NUG_REDRAWS, "NugMon");
	if (win < 0)
		return 1;
	sample();
	draw();
	for (;;) {
		int r = nug_event(&e, MON_MS);

		if (r < 0)
			break;
		if (r == 0) {
			sample();
			draw();
			continue;
		}
		if (e.type == NUG_CLOSED)
			break;
		if (e.type == NUG_EXPOSE)
			draw();
	}
	return 0;
}
