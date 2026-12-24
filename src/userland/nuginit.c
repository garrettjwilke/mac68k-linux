/*
 * nuginit: a small init for Nugget Linux, on the Lisa and the Mac Plus
 * (lisa/mkrootfs.sh and userland/build-userland.sh put it at /sbin/init).
 *
 * BusyBox's init stays in memory as long as the machine runs, and a BusyBox
 * process holds ~28 KB (its data, bss and stack) -- on a 2 MB Lisa, a good
 * part of what programs have, and on the Plus as much again as a program
 * needs to start. This does the little an init needs here in a few KB:
 *   - mounts /proc and /tmp (a ramfs), and quiets the console's log level
 *     (as dmesg -n 4)
 *   - runs /etc/rc (the banner, and whatever else is to run at startup)
 *   - keeps a login shell on tty1, and askfirst on the modem port (ttyS0)
 *     where there is one (the Plus), each started again when it exits
 *   - reaps the processes it inherits
 *   - shuts down as BusyBox's poweroff, reboot and halt ask (they signal
 *     process 1: USR2, TERM, USR1; the Lisa's power key runs poweroff):
 *     everything is sent TERM, then KILL, then sync and reboot(2)
 */
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <signal.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#include <linux/kd.h>
#include <linux/route.h>
#include <linux/sockios.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/syscall.h>
#include <sys/wait.h>

static volatile sig_atomic_t stop;	/* the reboot(2) command, once asked */

static void on_signal(int sig)
{
	stop = sig == SIGUSR2 ? RB_POWER_OFF : sig == SIGTERM ? RB_AUTOBOOT :
	       RB_HALT_SYSTEM;
}

static void say(const char *s)
{
	write(2, s, strlen(s));
}

/* what's kept running: each on its terminal, in a session of its own */
static struct {
	const char *tty, *path;
	char *const argv[2];
	pid_t pid;
	int absent;		/* no such terminal or program here */
} kept[] = {
#ifdef NUGDESK_ONLY
	{ "/dev/tty1", "/bin/nugdesk", { "/bin/nugdesk", 0 } },
#else
	{ "/dev/tty1", "/bin/sh", { "-sh", 0 } },
#endif
	{ "/dev/ttyS0", "/bin/askfirst", { "askfirst", 0 } },
};
#define NKEPT	(sizeof(kept) / sizeof(kept[0]))

/* argv[0] the program; on tty (if one) as its controlling terminal */
static pid_t start(const char *path, char *const argv[], char *const envp[],
		   const char *tty, const char *cwd)
{
	pid_t pid = vfork();

	if (pid == 0) {
		signal(SIGINT, SIG_DFL);
		if (tty) {
			struct termios t;

			setsid();
			close(0);
			if (open(tty, O_RDWR) != 0)
				_exit(127);
			ioctl(0, TIOCSCTTY, 0);
			/* (as BusyBox's init: no waiting on a modem's carrier) */
			if (tcgetattr(0, &t) == 0) {
				t.c_cflag |= CLOCAL | CREAD;
				tcsetattr(0, TCSANOW, &t);
			}
			dup2(0, 1);
			dup2(0, 2);
		}
		if (cwd)
			chdir(cwd);
		if (envp)
			execve(path, argv, envp);
		else
			execv(path, argv);
		_exit(127);
	}
	return pid;
}

static void touch(const char *path)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);

	if (fd >= 0)
		close(fd);
}

#ifdef NET_MOUNTS
struct dayna_wifi_entry {
	char ssid[64];
	unsigned char bssid[6];
	signed char rssi;
	unsigned char channel;
	unsigned char flags;
	unsigned char _pad;
} __attribute__((packed));

struct dayna_wifi_join {
	char ssid[64];
	char key[64];
	unsigned char channel;
	unsigned char _pad;
} __attribute__((packed));

static int wifi_autojoin(const char *ssid, const char *pass)
{
	struct ifreq ifr;
	struct dayna_wifi_entry ent;
	struct dayna_wifi_join req;
	int s, joined = 0;

	if (!ssid || !ssid[0])
		return 0;
	s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0)
		return 0;
	/* If BlueSCSI already joined via bluescsi.ini, don't disrupt it */
	memset(&ifr, 0, sizeof(ifr));
	memset(&ent, 0, sizeof(ent));
	strcpy(ifr.ifr_name, "eth0");
	ifr.ifr_data = (char *)&ent;
	if (ioctl(s, SIOCDEVPRIVATE + 0, &ifr) == 0 && ent.ssid[0]) {
		close(s);
		return 0;
	}
	memset(&ifr, 0, sizeof(ifr));
	memset(&req, 0, sizeof(req));
	strcpy(ifr.ifr_name, "eth0");
	strncpy(req.ssid, ssid, sizeof(req.ssid) - 1);
	if (pass)
		strncpy(req.key, pass, sizeof(req.key) - 1);
	ifr.ifr_data = (char *)&req;
	if (ioctl(s, SIOCDEVPRIVATE + 2, &ifr) == 0)
		joined = 1;
	close(s);
	return joined;
}

static void eth_up_now(const char *addr, const char *gw, const char *dns);

static void net_autoconnect(void)
{
	char buf[768], *l, *e;
	int fd, n, autoconn = 1, is_slip = 0;
	char e_addr[20] = "192.168.1.250", e_gw[20] = "192.168.1.1", e_dns[20] = "1.1.1.1";
	char s_addr[20] = "10.0.2.15", s_peer[20] = "10.0.2.2", s_dns[20] = "1.1.1.1";
	char w_ssid[64] = "", w_pass[64] = "";

	fd = open("/root/.config/nugdesk/network", O_RDONLY);
	if (fd >= 0) {
		n = read(fd, buf, sizeof(buf) - 1);
		close(fd);
		if (n > 0) {
			buf[n] = 0;
			for (l = buf; *l; l = e) {
				e = l + strcspn(l, "\r\n");
				if (*e) *e++ = 0;
				if (!strcmp(l, "autoconnect=0")) autoconn = 0;
				else if (!strcmp(l, "autoconnect=1")) autoconn = 1;
				else if (!strcmp(l, "type=slip")) is_slip = 1;
				else if (!strcmp(l, "type=ethernet")) is_slip = 0;
				else if (!strncmp(l, "eth.address=", 12)) { strncpy(e_addr, l + 12, 15); e_addr[15] = 0; }
				else if (!strncmp(l, "eth.router=", 11))  { strncpy(e_gw, l + 11, 15); e_gw[15] = 0; }
				else if (!strncmp(l, "eth.dns=", 8))      { strncpy(e_dns, l + 8, 15); e_dns[15] = 0; }
				else if (!strncmp(l, "slip.address=", 13)){ strncpy(s_addr, l + 13, 15); s_addr[15] = 0; }
				else if (!strncmp(l, "slip.peer=", 10))   { strncpy(s_peer, l + 10, 15); s_peer[15] = 0; }
				else if (!strncmp(l, "slip.dns=", 9))     { strncpy(s_dns, l + 9, 15); s_dns[15] = 0; }
				else if (!strncmp(l, "wifi.ssid=", 10))   { strncpy(w_ssid, l + 10, 63); w_ssid[63] = 0; }
				else if (!strncmp(l, "wifi.pass=", 10))   { strncpy(w_pass, l + 10, 63); w_pass[63] = 0; }
			}
		}
	}
	if (!autoconn)
		return;
	if (!is_slip) {
		if (w_ssid[0])
			wifi_autojoin(w_ssid, w_pass);
		eth_up_now(e_addr, e_gw, e_dns);
	} else if (access("/bin/net-up", X_OK) == 0) {
		char *const av[] = { "/bin/net-up", s_addr, s_peer, s_dns, 0 };
		start("/bin/net-up", av, 0, 0, 0);
	}
}

/* Bring Ethernet up in init itself: a shell eth-up maps BusyBox (~350 KB). */
static void eth_up_now(const char *addr, const char *gw, const char *dns)
{
	struct ifreq r;
	struct rtentry rt;
	struct sockaddr_in *sin;
	int s, fd;

	s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0)
		return;

	memset(&r, 0, sizeof(r));
	strncpy(r.ifr_name, "lo", IFNAMSIZ - 1);
	sin = (struct sockaddr_in *)&r.ifr_addr;
	sin->sin_family = AF_INET;
	inet_aton("127.0.0.1", &sin->sin_addr);
	ioctl(s, SIOCSIFADDR, &r);
	if (ioctl(s, SIOCGIFFLAGS, &r) == 0) {
		r.ifr_flags |= IFF_UP | IFF_RUNNING;
		ioctl(s, SIOCSIFFLAGS, &r);
	}

	memset(&r, 0, sizeof(r));
	strncpy(r.ifr_name, "eth0", IFNAMSIZ - 1);
	sin = (struct sockaddr_in *)&r.ifr_addr;
	sin->sin_family = AF_INET;
	if (!inet_aton(addr, &sin->sin_addr) || ioctl(s, SIOCSIFADDR, &r) < 0) {
		close(s);
		return;
	}
	sin = (struct sockaddr_in *)&r.ifr_netmask;
	sin->sin_family = AF_INET;
	inet_aton("255.255.255.0", &sin->sin_addr);
	ioctl(s, SIOCSIFNETMASK, &r);
	if (ioctl(s, SIOCGIFFLAGS, &r) == 0) {
		r.ifr_flags |= IFF_UP | IFF_RUNNING;
		ioctl(s, SIOCSIFFLAGS, &r);
	}

	memset(&rt, 0, sizeof(rt));
	sin = (struct sockaddr_in *)&rt.rt_dst;
	sin->sin_family = AF_INET;
	sin = (struct sockaddr_in *)&rt.rt_genmask;
	sin->sin_family = AF_INET;
	ioctl(s, SIOCDELRT, &rt);
	sin = (struct sockaddr_in *)&rt.rt_gateway;
	sin->sin_family = AF_INET;
	inet_aton(gw, &sin->sin_addr);
	rt.rt_flags = RTF_UP | RTF_GATEWAY;
	ioctl(s, SIOCADDRT, &rt);
	close(s);

	fd = open("/tmp/resolv.conf", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		char line[40];
		char *p = line;
		const char *d = dns && dns[0] ? dns : gw;

		memcpy(p, "nameserver ", 11);
		p += 11;
		while (*d && p < line + sizeof(line) - 2)
			*p++ = *d++;
		*p++ = '\n';
		write(fd, line, p - line);
		close(fd);
	}
}

static void drop_text_cache(void)
{
	int fd = open("/proc/nugget_text_cache", O_WRONLY);

	if (fd >= 0) {
		/* Evict and leave the cache off: idle NugDesk must not keep
		 * sntp (~32 KB) or BusyBox (~350 KB) after they exit. */
		write(fd, "0", 1);
		close(fd);
	}
}
#endif

int main(void)
{
	static char *const rc[] = { "sh", "/etc/rc", 0 };
	static char *const desk_argv[] = { "/bin/nugdesk", 0 };
	static char *const desk_env_base[] = {
		"HOME=/root",
		"PATH=/bin:/sbin:/usr/bin",
		"TERM=linux",
		0
	};
#ifdef HD_MOUNTS
	static char *const desk_env_nugcc[] = {
		"HOME=/root",
		"PATH=/apps/.nugcc/bin:/bin:/sbin:/usr/bin",
		"NUGCC_DIR=/apps/.nugcc",
		"TERM=linux",
		0
	};
#endif
	char *const *desk_env = desk_env_base;
	struct sigaction sa;
	pid_t pid;
	unsigned i;
	int autoboot = 0;

	if (getpid() != 1)
		return 1;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;	/* (no SA_RESTART: wait() returns) */
	sigaction(SIGUSR1, &sa, 0);
	sigaction(SIGUSR2, &sa, 0);
	sigaction(SIGTERM, &sa, 0);
	signal(SIGINT, SIG_IGN);	/* (Ctrl-Alt-Del) */

	mount("proc", "/proc", "proc", 0, 0);
	mount("tmp", "/tmp", "ramfs", 0, 0);
	syscall(SYS_syslog, 8, 0, 4);	/* the console log level: warnings up */

#ifdef NET_MOUNTS
	/* Mount FAT SCSI disks directly in init to avoid spawning BusyBox 4x. */
	if (mount("scsi1", "/root", "macfat", 0, 0) == 0)
		touch("/tmp/.home");
#ifdef HD_MOUNTS
	if (mount("scsi2", "/apps", "macfat", 0, 0) == 0) {
		touch("/tmp/.apps");
		if (access("/apps/.nugcc/bin", X_OK) == 0)
			desk_env = desk_env_nugcc;
	}
	mkdir("/root/nugwiki", 0755);
	mount("scsi3", "/root/nugwiki", "macfat", MS_RDONLY, 0);
#endif
	net_autoconnect();
	drop_text_cache();
#endif

	/* which of them this machine has (the Lisa: no serial port) */
	for (i = 0; i < NKEPT; i++) {
		int fd = open(kept[i].tty, O_RDWR | O_NONBLOCK | O_NOCTTY);

		if (fd < 0 || access(kept[i].path, X_OK))
			kept[i].absent = 1;
		if (fd >= 0)
			close(fd);
	}

#ifdef NUGDESK_ONLY
	/* Headless/nugdesk-only build: always launch NugDesk directly on tty1. */
	if (!kept[0].absent) {
		touch("/tmp/.autoboot");
		kept[0].pid = start("/bin/nugdesk", desk_argv, desk_env, kept[0].tty, "/root");
		if (kept[0].pid > 0)
			autoboot = 1;
		else
			kept[0].pid = 0;
	}
#ifdef NET_MOUNTS
	drop_text_cache();
#endif
#else
	/* Autoboot straight into NugDesk without spawning /bin/sh for /etc/rc or /etc/profile. */
	if (!kept[0].absent &&
	    access("/root/.config/nugdesk/autoboot", F_OK) == 0 &&
	    access("/bin/nugdesk", X_OK) == 0) {
		touch("/tmp/.autoboot");
		kept[0].pid = start("/bin/nugdesk", desk_argv, desk_env, kept[0].tty, "/root");
		if (kept[0].pid > 0)
			autoboot = 1;
		else
			kept[0].pid = 0;
	}
#endif

	if (!autoboot) {
		pid = start("/bin/sh", rc, 0, 0, 0);
		while (pid > 0 && !stop && wait(0) != pid)
			;
	}
	while (!stop) {
		int waiting = 0;

		for (i = 0; i < NKEPT && !stop; i++) {
			if (kept[i].absent || kept[i].pid)
				continue;
#ifdef NUGDESK_ONLY
			if (i == 0)
				kept[i].pid = start(kept[i].path, kept[i].argv, desk_env, kept[i].tty, "/root");
			else
#endif
				kept[i].pid = start(kept[i].path, kept[i].argv, 0, kept[i].tty, 0);
			if (kept[i].pid < 0)
				kept[i].pid = 0;
		}
		for (i = 0; i < NKEPT; i++)
			waiting |= kept[i].pid != 0;
		if (!waiting) {		/* (none could start: try again soon) */
			sleep(1);
			continue;
		}
		pid = wait(0);
		for (i = 0; i < NKEPT; i++)
			if (kept[i].pid && (pid == kept[i].pid ||
					    (pid < 0 && errno == ECHILD))) {
				kept[i].pid = 0;
				if (pid > 0)
					sleep(1);	/* (one that can't start: not in a loop) */
			}
	}

	/* which it is, for the desktop's notice (nugdesk reads it at TERM) */
	{
		int fd = open("/tmp/.shutdown", O_WRONLY | O_CREAT | O_TRUNC, 0644);

		if (fd >= 0) {
			write(fd, stop == RB_POWER_OFF ? "off\n" : stop == RB_AUTOBOOT ?
			      "reboot\n" : "halt\n", stop == RB_AUTOBOOT ? 7 : 4);
			close(fd);
		}
	}
	say("\nThe system is going down.\n");
	kill(-1, SIGTERM);
	sleep(1);
	kill(-1, SIGKILL);
	while (wait(0) > 0)
		;
	umount("/root/nugwiki");
	umount("/apps");
	umount("/root");
	umount("/mnt");
	sync();
	/* the console back to text if the desktop left it in graphics (not to
	 * switch off: its notice stays up until the power goes) */
	if (stop != RB_POWER_OFF) {
		int vt = open("/dev/tty0", O_RDWR);

		if (vt >= 0)
			ioctl(vt, KDSETMODE, KD_TEXT);
	}
	reboot(stop);
	return 0;
}
