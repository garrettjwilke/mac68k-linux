/*
 * askfirst: the serial port's shell, only once someone's there.
 *
 * init starts a shell on the modem port (ttyS0) for a computer on the other
 * end of a cable -- but mostly there's none, and a waiting shell is ~45 KB
 * of the Plus's ~1 MB (BusyBox's data, 32 KB in one piece, and the kernel's
 * side of it). BusyBox init's own "askfirst" waits in a forked copy of
 * itself, which needs an MMU: without one it starts the shell at once. So
 * this waits instead, in a few KB, and becomes the shell (exec) on Enter.
 *
 *   ttyS0::respawn:/bin/askfirst        (in /etc/inittab)
 */
#include <unistd.h>

static const char msg[] = "\r\nNugget Linux: press Enter for a shell.\r\n";

int main(void)
{
	char c;

	write(1, msg, sizeof(msg) - 1);
	for (;;) {
		if (read(0, &c, 1) != 1) {
			sleep(5);	/* (no port: init starts us again) */
			return 1;
		}
		if (c == '\n' || c == '\r')
			break;
	}
	/* "-sh": a login shell, as init's "-/bin/sh" makes it */
	execl("/bin/sh", "-sh", (char *)0);
	return 1;
}
