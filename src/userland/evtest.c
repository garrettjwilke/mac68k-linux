/*
 * evtest: show what an input device reports, one line per report.
 *   evtest [/dev/input/eventN]     (default: event1, the mouse)
 * Mouse reports print as "x <dx> y <dy> button <0|1>", other events as
 * "type <t> code <c> value <v>". Ctrl-C (Command-C) stops it.
 * No C library (its startup alone is ~50 KB static): its own _start and
 * system calls, so it costs the boot disk about 1 KB.
 */
#include <linux/input.h>
#include <linux/fcntl.h>

/* m68k system calls: number in d0, arguments in d1-d3, result in d0. */
static long sys3(long n, long a, long b, long c)
{
	register long d0 __asm__("d0") = n;
	register long d1 __asm__("d1") = a;
	register long d2 __asm__("d2") = b;
	register long d3 __asm__("d3") = c;

	__asm__ __volatile__("trap #0" : "+r"(d0) : "r"(d1), "r"(d2), "r"(d3) : "memory");
	return d0;
}
#define read(fd, b, n)		sys3(3, fd, (long)(b), n)
#define write(fd, b, n)		sys3(4, fd, (long)(b), n)
#define open(p, f)		sys3(5, (long)(p), f, 0)
#define ioctl(fd, r, a)		sys3(54, fd, r, (long)(a))

int main(int argc, char **argv);

/* bFLT start: argc, argv, envp on the stack. */
__asm__(".globl _start\n"
	"_start:\n"
	"	move.l	4(%sp),-(%sp)\n"	/* argv */
	"	move.l	4(%sp),-(%sp)\n"	/* argc */
	"	jsr	main\n"
	"	move.l	%d0,%d1\n"
	"	moveq	#1,%d0\n"		/* exit */
	"	trap	#0\n");

static char out[128];
static int len;

static void put(const char *s)
{
	while (*s && len < (int)sizeof(out) - 1)
		out[len++] = *s++;
}

static void num(int v)
{
	char b[12];
	int i = sizeof(b);
	unsigned int u = v < 0 ? -v : v;

	b[--i] = 0;
	do
		b[--i] = '0' + u % 10;
	while (u /= 10);
	if (v < 0)
		b[--i] = '-';
	put(b + i);
}

static void flush(void)
{
	out[len++] = '\n';
	write(1, out, len);
	len = 0;
}

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/dev/input/event1";
	struct input_event e;
	int fd = open(path, O_RDONLY), dx = 0, dy = 0, btn = -1, other = 0;
	char name[64];

	if (fd < 0) {
		put(path);
		put(": can't open");
		flush();
		return 1;
	}
	for (len = 0; len < (int)sizeof(name); len++)
		name[len] = 0;
	len = 0;
	ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
	put(path);
	put(": ");
	put(name);
	put(" (Ctrl-C stops)");
	flush();
	while (read(fd, &e, sizeof(e)) == sizeof(e)) {
		if (e.type == EV_SYN) {
			if (dx || dy || btn >= 0) {
				put("x ");
				num(dx);
				put(" y ");
				num(dy);
				if (btn >= 0) {
					put(" button ");
					num(btn);
				}
				flush();
			}
			dx = dy = 0;
			btn = -1;
		} else if (e.type == EV_REL && e.code == REL_X) {
			dx += e.value;
		} else if (e.type == EV_REL && e.code == REL_Y) {
			dy += e.value;
		} else if (e.type == EV_KEY && e.code == BTN_LEFT) {
			btn = e.value;
		} else if (!other++ || other < 50) {
			put("type ");
			num(e.type);
			put(" code ");
			num(e.code);
			put(" value ");
			num(e.value);
			flush();
		}
	}
	return 0;
}
