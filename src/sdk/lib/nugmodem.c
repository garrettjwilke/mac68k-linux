/*
 * nugmodem.c: TCP through a Hayes-style WiFi modem (nugmodem.h).
 *
 * What the modem says, in command mode (TheOldNet's firmware): CRLF, a
 * result, CRLF ("\r\nOK\r\n", "\r\nCONNECT 9600\r\n", "\r\nNO CARRIER
 * (00:00:12)\r\n", "\r\nNO ANSWER\r\n"), with other lines between. Data
 * starts right after CONNECT's CRLF, and "\r\nNO CARRIER (00:00:12)\r\n"
 * ends it when the far end closes. +++ with a second's quiet either side goes back
 * to command mode.
 */
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <termios.h>
#include <sys/select.h>
#include "nugmodem.h"

static int mfd = -1;
static int connected, ended;
/* the far end's close, as the modem says it in the data: the whole line
 * ('#' a digit), so that data with "NO CARRIER" in it isn't taken for it */
static const char nocarrier[] = "\r\nNO CARRIER (##:##:##)\r\n";
#define NCL	(sizeof(nocarrier) - 1)
static unsigned char held[NCL];		/* a tail that may be its start */
static int nheld;

static int nc_match(const unsigned char *b, int k)
{
	int i;

	for (i = 0; i < k; i++)
		if (nocarrier[i] == '#' ? b[i] < '0' || b[i] > '9' : b[i] != (unsigned char)nocarrier[i])
			return 0;
	return 1;
}

int nug_modem_fd(void) { return mfd; }

static speed_t speed(int baud)
{
	switch (baud) {
	case 300: return B300;
	case 1200: return B1200;
	case 2400: return B2400;
	case 4800: return B4800;
	case 19200: return B19200;
	case 38400: return B38400;
	case 57600: return B57600;
	default: return B9600;
	}
}

static void put(const char *s)
{
	int n = strlen(s), k;

	while (n > 0) {
		k = write(mfd, s, n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			return;
		s += k;
		n -= k;
	}
}

/* readable within ms (-1: forever)? */
static int wait_in(int ms)
{
	fd_set rd;
	struct timeval tv;
	int r;

	do {
		FD_ZERO(&rd);
		FD_SET(mfd, &rd);
		tv.tv_sec = ms / 1000;
		tv.tv_usec = (ms % 1000) * 1000;
		r = select(mfd + 1, &rd, NULL, NULL, ms < 0 ? NULL : &tv);
	} while (r < 0 && errno == EINTR);
	return r > 0;
}

static void quiet(int ms)
{
	struct timeval tv = { ms / 1000, (ms % 1000) * 1000 };

	select(0, NULL, NULL, NULL, &tv);
}

/* a line (CR and LF left out; empty ones skipped): its length, -2 if
 * none comes within ms. A byte at a time: it mustn't read past CONNECT's
 * line into the data. */
static int line(char *l, int max, int ms)
{
	int n = 0;
	char c;

	for (;;) {
		if (!wait_in(ms))
			return -2;
		if (read(mfd, &c, 1) != 1)
			return -2;
		if (c == '\r')
			continue;
		if (c == '\n') {
			if (!n)
				continue;
			l[n] = 0;
			return n;
		}
		if (n < max - 1)
			l[n++] = c;
	}
}

static int starts(const char *s, const char *p)
{
	return !strncmp(s, p, strlen(p));
}

/* a final result? 0 OK, 1 CONNECT, -1 the others, 2 not one */
static int result(const char *l)
{
	if (!strcmp(l, "OK") || !strcmp(l, "0"))
		return 0;
	if (starts(l, "CONNECT"))
		return 1;
	if (!strcmp(l, "ERROR") || starts(l, "NO CARRIER") || !strcmp(l, "NO ANSWER") ||
	    !strcmp(l, "BUSY") || !strcmp(l, "NO DIALTONE"))
		return -1;
	return 2;
}

static void drain(void)
{
	char b[64];

	while (wait_in(0) && read(mfd, b, sizeof(b)) > 0)
		;
}

int nug_modem_cmd(const char *cmd, char *reply, int max, int ms)
{
	char l[128];
	int r, k = 0;

	if (reply && max)
		reply[0] = 0;
	put("AT");
	put(cmd);
	put("\r");
	for (;;) {
		if (line(l, sizeof(l), ms) < 0)
			return -2;
		r = result(l);
		if (r == 0)
			return 0;
		if (r < 0 || r == 1)
			return -1;
		if (!strncmp(l, "AT", 2) && !strcmp(l + 2, cmd))
			continue;		/* (its echo, before ATE0) */
		if (reply && k + (int)strlen(l) + 2 < max) {
			strcpy(reply + k, l);
			k += strlen(l);
			reply[k++] = '\n';
			reply[k] = 0;
		}
	}
}

int nug_modem_open(const char *dev, int baud)
{
	struct termios t;
	int i;

	nug_modem_close();
	mfd = open(dev, O_RDWR | O_NOCTTY);
	if (mfd < 0)
		return -1;
	memset(&t, 0, sizeof(t));
	t.c_cflag = CS8 | CREAD | CLOCAL;
	t.c_cc[VMIN] = 1;
	cfsetispeed(&t, speed(baud));
	cfsetospeed(&t, speed(baud));
	tcsetattr(mfd, TCSANOW, &t);
	/* awake? (it may be in a call still: +++ and hang up) */
	for (i = 0; i < 2; i++) {
		put("\r");
		quiet(200);
		drain();
		if (nug_modem_cmd("", NULL, 0, 2000) == 0)
			break;
		quiet(1100);
		put("+++");
		quiet(1100);
		drain();
		nug_modem_cmd("H", NULL, 0, 2000);
	}
	if (i == 2) {
		nug_modem_close();
		return -1;
	}
	nug_modem_cmd("E0", NULL, 0, 2000);
	nug_modem_cmd("V1", NULL, 0, 2000);
	nug_modem_cmd("NET0", NULL, 0, 2000);	/* (an ERROR if it hasn't one) */
	return mfd;
}

void nug_modem_close(void)
{
	if (mfd >= 0) {
		if (connected)
			nug_modem_hangup();
		tcflush(mfd, TCOFLUSH);	/* (what didn't go: not waited for) */
		close(mfd);
	}
	mfd = -1;
	connected = 0;
}

int nug_modem_dial(const char *host, int port, int ms)
{
	char l[128], p[8];
	int r, i = sizeof(p);

	if (mfd < 0)
		return -1;
	if (connected)
		nug_modem_hangup();
	drain();
	p[--i] = 0;
	do
		p[--i] = '0' + port % 10;
	while ((port /= 10) && i);
	put("ATDT");
	put(host);
	put(":");
	put(p + i);
	put("\r");
	for (;;) {
		if (line(l, sizeof(l), ms) < 0)
			return -2;
		r = result(l);
		if (r == 1)
			break;
		if (r <= 0)
			return -1;
	}
	connected = 1;
	ended = 0;
	nheld = 0;
	return 0;
}

/* how much of b's end could be the start of "\r\nNO CARRIER" */
static int tail_match(const unsigned char *b, int n)
{
	int k;

	for (k = n < (int)NCL - 1 ? n : (int)NCL - 1; k > 0; k--)
		if (nc_match(b + n - k, k))
			return k;
	return 0;
}

int nug_modem_read(void *buf, int n, int ms)
{
	unsigned char *b = buf;
	int got, i;

	if (!connected || ended)
		return 0;
	for (;;) {
		if (!wait_in(ms))
			return -4;
		memcpy(b, held, nheld);
		got = read(mfd, b + nheld, n - nheld);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0) {
			ended = 1;
			return 0;
		}
		got += nheld;
		nheld = 0;
		for (i = 0; i + (int)NCL <= got; i++)
			if (b[i] == '\r' && nc_match(b + i, NCL))
				break;
		if (i + (int)NCL <= got) {	/* the far end closed */
			ended = 1;
			connected = 0;
			if (i)
				return i;
			return 0;
		}
		nheld = tail_match(b, got);
		memcpy(held, b + got - nheld, nheld);
		if (got - nheld > 0)
			return got - nheld;
	}
}

void nug_modem_hangup(void)
{
	if (mfd < 0)
		return;
	if (connected && !ended) {
		quiet(1100);
		put("+++");
		quiet(1100);
		drain();
		nug_modem_cmd("H", NULL, 0, 3000);
	}
	drain();
	connected = 0;
	ended = 0;
	nheld = 0;
}
