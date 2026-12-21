/*
 * sntp: the time from a time server (SNTP, RFC 4330), for the desktop's
 * Settings ("Set the clock from the Internet").
 *
 *   sntp [SERVER...]     (else pool.ntp.org, then time.google.com)
 *
 * Prints the seconds since 1970, UTC, and exits 0; exits 1 if no server
 * answered. It doesn't set the clock: the desktop does, in local time (the
 * Plus's clock chip keeps local time, as Mac OS's does), from its time
 * zone. Each server is asked up to twice, 3 seconds each.
 *
 * If none answers -- the way out carries TCP alone (a WiFi modem's bridge,
 * a network that keeps UDP's port 123 shut) -- a web server's Date: header
 * instead (HEAD / over HTTP, to the second).
 *
 * No stdio (as fetch.c): the number written by hand, the program small.
 */
#include <string.h>
#include <unistd.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <netinet/in.h>

#define NTP_1970	2208988800UL	/* 1900 to 1970, in seconds */

static int ask(const char *host, unsigned long *secs)
{
	struct hostent *h = gethostbyname(host);
	struct sockaddr_in a;
	unsigned char p[48];
	int s, i, n;

	if (!h || h->h_addrtype != AF_INET)
		return 0;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons(123);
	memcpy(&a.sin_addr, h->h_addr_list[0], 4);
	s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0)
		return 0;
	for (i = 0; i < 2; i++) {
		struct timeval tv = { 3, 0 };
		fd_set rd;

		memset(p, 0, sizeof(p));
		p[0] = 0x23;		/* (no leap warning, version 4, a client) */
		if (sendto(s, p, sizeof(p), 0, (struct sockaddr *)&a, sizeof(a)) != sizeof(p))
			break;
		FD_ZERO(&rd);
		FD_SET(s, &rd);
		if (select(s + 1, &rd, NULL, NULL, &tv) <= 0)
			continue;
		n = recv(s, p, sizeof(p), 0);
		/* (a server's answer, mode 4, with a time: its transmit time,
		 * rounded to the second) */
		if (n >= 48 && (p[0] & 7) == 4 && p[1] != 0) {
			unsigned long t = (unsigned long)p[40] << 24 | p[41] << 16 | p[42] << 8 | p[43];

			close(s);
			*secs = t - NTP_1970 + (p[44] >= 0x80);
			return t != 0;
		}
	}
	close(s);
	return 0;
}

/* (the seconds since 1970 of a date: days from the civil date) */
static long days_from_civil(long y, int m, int d)
{
	long era, yoe, doy, doe;

	y -= m <= 2;
	era = y / 400;
	yoe = y - era * 400;
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static int num2(const char *p)
{
	return (p[0] - '0') * 10 + p[1] - '0';
}

/* a web server's clock: its Date: (as "Tue, 08 Dec 2026 05:31:12 GMT") */
static int ask_http(const char *host, unsigned long *secs)
{
	static const char mon[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	struct hostent *h = gethostbyname(host);
	struct sockaddr_in a;
	char b[1024], *p;
	int s, n = 0, k, m, i;
	struct timeval tv = { 8, 0 };
	fd_set rd;

	if (!h || h->h_addrtype != AF_INET)
		return 0;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons(80);
	memcpy(&a.sin_addr, h->h_addr_list[0], 4);
	s = socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0)
		return 0;
	if (connect(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
		close(s);
		return 0;
	}
	p = b;
	strcpy(p, "HEAD / HTTP/1.0\r\nHost: ");
	strcat(p, host);
	strcat(p, "\r\n\r\n");
	if (write(s, b, strlen(b)) < 0) {
		close(s);
		return 0;
	}
	while (n < (int)sizeof(b) - 1) {
		FD_ZERO(&rd);
		FD_SET(s, &rd);
		if (select(s + 1, &rd, NULL, NULL, &tv) <= 0)
			break;
		k = read(s, b + n, sizeof(b) - 1 - n);
		if (k <= 0)
			break;
		n += k;
		b[n] = 0;
		if (strstr(b, "\r\n\r\n"))
			break;
	}
	close(s);
	b[n] = 0;
	for (p = b; (p = strchr(p, '\n')); p++)	/* (the Date: line, any case) */
		if ((p[1] | 0x20) == 'd' && (p[2] | 0x20) == 'a' && (p[3] | 0x20) == 't' &&
		    (p[4] | 0x20) == 'e' && p[5] == ':')
			break;
	if (!p || !(p = strchr(p, ',')) || strlen(p) < 22)
		return 0;
	p += 2;					/* "08 Dec 2026 05:31:12" */
	for (m = 0; m < 12 && memcmp(p + 3, mon + 3 * m, 3); m++)
		;
	if (m == 12 || p[11] != ' ' || p[14] != ':' || p[17] != ':')
		return 0;
	i = num2(p);
	*secs = ((days_from_civil(num2(p + 7) * 100 + num2(p + 9), m + 1, i) * 24 + num2(p + 12)) * 60 +
		 num2(p + 15)) * 60 + num2(p + 18);
	return *secs > 1700000000UL;
}

int main(int argc, char **argv)
{
	static const char *const dflt[] = { "pool.ntp.org", "time.google.com" };
	unsigned long t;
	char b[16], *q = b + sizeof(b);
	int i, n = argc > 1 ? argc - 1 : 2;

	static const char *const web[] = { "www.google.com", "www.cloudflare.com" };
	int ok = 0;

	for (i = 0; i < n && !ok; i++)
		ok = ask(argc > 1 ? argv[i + 1] : dflt[i], &t);
	for (i = 0; i < 2 && !ok; i++)		/* (no time server: the web's clock) */
		ok = ask_http(web[i], &t);
	if (!ok)
		return 1;
	*--q = '\n';
	do
		*--q = '0' + t % 10;
	while (t /= 10);
	return write(1, q, b + sizeof(b) - q) < 0;
}
