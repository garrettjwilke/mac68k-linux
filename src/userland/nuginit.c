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
#include <signal.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <linux/kd.h>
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
	{ "/dev/tty1", "/bin/sh", { "-sh", 0 } },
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

int main(void)
{
	static char *const rc[] = { "sh", "/etc/rc", 0 };
	static char *const desk_argv[] = { "/bin/nugdesk", 0 };
	static char *const desk_env[] = {
		"HOME=/root",
		"PATH=/bin:/sbin:/usr/bin",
		"TERM=linux",
		0
	};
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
	if (mount("scsi2", "/apps", "macfat", 0, 0) == 0)
		touch("/tmp/.apps");
	mkdir("/root/nugwiki", 0755);
	mount("scsi3", "/root/nugwiki", "macfat", MS_RDONLY, 0);
#endif
#endif

	/* which of them this machine has (the Lisa: no serial port) */
	for (i = 0; i < NKEPT; i++) {
		int fd = open(kept[i].tty, O_RDWR | O_NONBLOCK | O_NOCTTY);

		if (fd < 0 || access(kept[i].path, X_OK))
			kept[i].absent = 1;
		if (fd >= 0)
			close(fd);
	}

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
