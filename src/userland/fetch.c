/*
 * fetch: a tiny fastfetch for Nugget Linux on the Macintosh Plus (and,
 * built with -DLISA, the Lisa 2/10: lisa/mkrootfs.sh).
 *
 * It was a shell script, which took 17 seconds in MAME (half a minute on
 * a Plus): the shell's read takes a byte per system call, about 2 ms each
 * here, and interpreting even simple lines is slow on a 68000. In C each
 * file is one read, and the program starts in a fraction of a second (its
 * code runs in place from the ROM disk). (The mtd0 line: "mtd0: 000e8000
 * 000e8000 "ROMfs"": its size, in hex, follows the name.)
 */
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/sysinfo.h>

/*
 * No stdio: the C library's printf and scanf made it 79 KB, and the ROM
 * disk is in RAM -- every byte of it is memory programs don't get. So
 * output is collected in a buffer and written once, numbers by hand.
 */
static char out[1400];
static int len;

static void put(const char *s)
{
	while (*s && len < (int)sizeof(out))
		out[len++] = *s++;
}

static void putn(long v)
{
	char b[12];
	int i = sizeof(b) - 1;

	b[i] = 0;
	if (v < 0) {
		put("-");
		v = -v;
	}
	do
		b[--i] = '0' + v % 10;
	while ((v /= 10) && i);
	put(b + i);
}

/*
 * The picture, a line of it before each line of details (padded to the
 * same width), and the machine's particulars.
 */
#ifdef LISA
#define HOSTNAME	"lisa"
#define HOST		"Apple Lisa 2/10"
#define DISPLAY		"720x364, 1-bit, 60 Hz"
#define TERMINAL	"fbcon 120x33, 6x11 font"
#define MHZ		"5"
static const char *const logo[] = {
	"  ________________________     ",
	" |  _____________   ____  |    ",
	" | |             | |____| |    ",
	" | |   Nugget    |        |    ",
	" | |   >_        |        |    ",
	" | |             |  ____  |    ",
	" | |_____________| |_--_| |    ",
	" |________________________|    ",
	"   |____________________|      ",
	"  ________________________     ",
	" |________________________|    ",
};
#define BLANK		"                               "
#else
#define HOSTNAME	"macplus"
#define HOST		"Apple Macintosh Plus"
#define DISPLAY		"512x342, 1-bit, 60 Hz"
#define TERMINAL	"fbcon 85x31, 6x11 font"
#define MHZ		"7.83"
static const char *const logo[] = {
	"   ______________       ",
	"  |  __________  |      ",
	"  | |          | |      ",
	"  | |  Nugget  | |      ",
	"  | |  >_      | |      ",
	"  | |__________| |      ",
	"  |              |      ",
	"  |      ____  - |      ",
	"  |______________|      ",
	"   |____________|       ",
};
#define BLANK		"                        "
#endif

/* the machine: the Lisa's, or the Mac's from its ROM -- the Plus's version
 * word 0x0075; the SE's and the Classic's 0x0276, the Classic's ROM 512 KB
 * (its second 256 KB not the first again, as the SE's mirror is) */
static const char *host(void)
{
#ifdef LISA
	return HOST;
#else
	const unsigned char *r = (const unsigned char *)0x400000;
	int i;

	if ((r[8] << 8 | r[9]) == 0x0075)
		return HOST;
	for (i = 0; i < 64; i++)
		if (r[i] != r[0x40000 + i])
			return "Apple Macintosh Classic";
	return "Apple Macintosh SE";
#endif
}
#define NLOGO	((int)(sizeof(logo) / sizeof(logo[0])))
static int rows;

static void row(void)
{
	put(rows < NLOGO ? logo[rows] : BLANK);
	rows++;
}

/* a small file, whole, in one read */
static char *slurp(const char *path, char *buf, int size)
{
	int fd = open(path, O_RDONLY), n = 0;

	if (fd >= 0) {
		n = read(fd, buf, size - 1);
		close(fd);
	}
	buf[n > 0 ? n : 0] = 0;
	return buf;
}

/* the number (base 10 or 16) after "key" in buf, or -1 */
static long field(const char *buf, const char *key, int base)
{
	const char *p = strstr(buf, key);
	long v = 0;

	if (!p)
		return -1;
	for (p += strlen(key); *p == ' ' || *p == '\t'; p++)
		;
	for (;; p++) {
		int d = *p >= '0' && *p <= '9' ? *p - '0' :
			base == 16 && *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 : -1;

		if (d < 0)
			return v;
		v = v * base + d;
	}
}

/* entries in a folder, not counting dot-files: getdents64 straight (opendir
 * brings malloc and sysconf with it) */
struct dent {
	unsigned long long ino;
	long long off;
	unsigned short reclen;
	unsigned char type;
	char name[1];
};

static int count(const char *dir)
{
	static char buf[1024];
	int fd = open(dir, O_RDONLY | O_DIRECTORY), n = 0, got, i;

	if (fd < 0)
		return 0;
	while ((got = syscall(SYS_getdents64, fd, buf, sizeof(buf))) > 0)
		for (i = 0; i < got; i += ((struct dent *)(buf + i))->reclen)
			if (((struct dent *)(buf + i))->name[0] != '.')
				n++;
	close(fd);
	return n;
}

int main(void)
{
	char mem[1536], cpu[256], mtd[256], bogo[16] = "?", *p;
	struct utsname u;
	struct sysinfo si;
	long up, mt, ma;
	int i;

	uname(&u);
	sysinfo(&si);

	slurp("/proc/meminfo", mem, sizeof(mem));
	mt = field(mem, "MemTotal:", 10);
	ma = field(mem, "MemAvailable:", 10);
	if (ma < 0)
		ma = field(mem, "MemFree:", 10);

	slurp("/proc/cpuinfo", cpu, sizeof(cpu));
	if ((p = strstr(cpu, "BogoMips:"))) {
		for (p += 9; *p == ' ' || *p == '\t'; p++)
			;
		for (i = 0; i < 15 && *p > ' '; i++)
			bogo[i] = *p++;
		bogo[i] = 0;
	}

	slurp("/proc/mtd", mtd, sizeof(mtd));

	put("\n");
	row();
	put("root@");
	put(strcmp(u.nodename, "(none)") ? u.nodename : HOSTNAME);
	put("\n");
	row();
	put("------------\n");
	row();
#ifdef LISA
	{
		/* (the Lisa's MMU in use: a program's memory, this stack too,
		 * through windows from $200000; with lisa_mmu=off, where it is) */
		char here;

		put((unsigned long)&here >= 0x200000 ?
		    "OS: Nugget Linux (Lisa MMU, BusyBox userland)\n" :
		    "OS: Nugget Linux (no MMU, BusyBox userland)\n");
	}
#else
	put("OS: Nugget Linux 68K (no MMU, BusyBox userland)\n");
#endif
	row();
	put("Host: ");
	put(host());
	put("\n");
	row();
	put("Kernel: ");
	put(u.release);
	put(" m68k\n");
	row();
	put("Uptime: ");
	up = si.uptime;
	if (up < 60) {
		putn(up);
		put(" secs");
	} else {
		if (up >= 86400) {
			putn(up / 86400);
			put(" days, ");
		}
		if (up / 3600 % 24) {
			putn(up / 3600 % 24);
			put(" hours, ");
		}
		putn(up / 60 % 60);
		put(" mins");
	}
	put("\n");
	row();
	put("Processes: ");
	putn(si.procs);
	put("\n");
	row();
	put("Shell: BusyBox hush\n");
	row();
	put("Display: " DISPLAY "\n");
	row();
	put("Terminal: " TERMINAL "\n");
	row();
	put("CPU: Motorola 68000 @ " MHZ " MHz (");
	put(bogo);
	put(" BogoMIPS)\n");
	row();
	put("Memory: ");
	putn(mt - ma);
	put(" KiB / ");
	putn(mt);
	put(" KiB\n");
	row();
	put("Disk (/): ");
	putn(field(mtd, "mtd0:", 16) / 1024);
	put(" KiB ROMfs, read-only\n");
#ifdef LISA
	if ((i = open("/dev/profile", O_RDONLY)) >= 0) {
		long size = lseek(i, 0, SEEK_END);

		close(i);
		row();
		put("ProFile: ");
		putn(size / 1024);
		put(" KiB at /dev/profile\n");
	}
#endif
	row();
	put("Programs: ");
	putn(count("/bin") + count("/sbin") + count("/usr/bin") - 1);	/* not busybox */
	put(" applets\n");
	while (rows < NLOGO) {
		row();
		put("\n");
	}
	put("\n");
	row();
	put("\033[7m      \033[0m      \033[7m      \033[0m"
	    "      \033[7m      \033[0m      \n\n");
	write(1, out, len);
	return 0;
}
