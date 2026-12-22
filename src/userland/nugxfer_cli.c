/*
 * nugxfer_cli.c: Command-line local file transfer server for mac68k-linux.
 * Shares xfer_proto.c with the NugDesk File Transfer GUI app.
 *
 * Usage:
 *   nugxfer [-p PORT] [--pin XXXX | --no-pin] [--root DIR]
 */
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

#include "xfer_proto.h"

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig)
{
	(void)sig;
	g_stop = 1;
}

static void say(const char *s)
{
	write(1, s, strlen(s));
}

static void cli_log(const char *msg, void *ud)
{
	(void)ud;
	say("[nugxfer] ");
	say(msg);
	say("\n");
}

int main(int argc, char **argv)
{
	struct xfer_ctx ctx;
	int port = XFER_DEFAULT_PORT;
	int use_pin = 1;
	char pin[8];
	const char *root_prefix = NULL;
	char ip[24], pnum[16];
	int i;

	pin[0] = 0;
	for (i = 1; i < argc; i++) {
		if ((strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--port") == 0) && i + 1 < argc) {
			port = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--pin") == 0 && i + 1 < argc) {
			use_pin = 1;
			strncpy(pin, argv[++i], sizeof(pin) - 1);
			pin[sizeof(pin) - 1] = 0;
		} else if (strcmp(argv[i], "--no-pin") == 0) {
			use_pin = 0;
			pin[0] = 0;
		} else if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) {
			root_prefix = argv[++i];
		} else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			say("usage: nugxfer [-p PORT] [--pin XXXX | --no-pin] [--root DIR]\n");
			return 0;
		}
	}

	if (use_pin && !pin[0])
		xfer_gen_pin(pin);

	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	signal(SIGPIPE, SIG_IGN);

	if (xfer_init(&ctx, port, use_pin ? pin : NULL, root_prefix, cli_log, NULL) < 0) {
		say("nugxfer: failed to bind port\n");
		return 1;
	}

	xfer_get_local_ip(ip, sizeof(ip));
	xfer_u64_to_str((unsigned long)ctx.port, pnum);

	say("nugxfer listening on ");
	say(ip[0] ? ip : "0.0.0.0");
	say(":");
	say(pnum);
	if (use_pin) {
		say("  PIN: ");
		say(pin);
	} else {
		say("  (no PIN)");
	}
	say("\nPress Ctrl-C to stop and sync disks.\n");

	while (!g_stop) {
		fd_set rfds, wfds;
		struct timeval tv;
		int maxfd = -1;
		int r;

		FD_ZERO(&rfds);
		FD_ZERO(&wfds);
		xfer_fill_fdset(&ctx, &rfds, &wfds, &maxfd);
		tv.tv_sec = 1;
		tv.tv_usec = 0;

		r = select(maxfd + 1, &rfds, &wfds, NULL, &tv);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (r > 0)
			xfer_step(&ctx, &rfds, &wfds);
	}

	say("\nStopping nugxfer and syncing disks...\n");
	xfer_shutdown(&ctx);
	say("Done.\n");
	return 0;
}
