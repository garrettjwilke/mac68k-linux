/*
 * eth-up: bring up Ethernet (eth0: the Asante EN/SC or DaynaPORT on the SCSI
 * port) with a fixed address, a default route and a name server.
 *
 *   eth-up ADDRESS [ROUTER] [DNS] [NETMASK]
 *
 * A C program, so boot and the desktop can start the link without mapping
 * BusyBox's ~350 KB text just to run ifconfig and route.
 */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <linux/route.h>

static int set_addr(int s, const char *ifn, int req, const char *a)
{
	struct ifreq r;
	struct sockaddr_in *sin = (struct sockaddr_in *)&r.ifr_addr;

	memset(&r, 0, sizeof(r));
	strncpy(r.ifr_name, ifn, IFNAMSIZ - 1);
	sin->sin_family = AF_INET;
	if (!inet_aton(a, &sin->sin_addr))
		return -1;
	return ioctl(s, req, &r);
}

static int set_up(int s, const char *ifn)
{
	struct ifreq r;

	memset(&r, 0, sizeof(r));
	strncpy(r.ifr_name, ifn, IFNAMSIZ - 1);
	if (ioctl(s, SIOCGIFFLAGS, &r) < 0)
		return -1;
	r.ifr_flags |= IFF_UP | IFF_RUNNING;
	return ioctl(s, SIOCSIFFLAGS, &r);
}

static int default_route(int s, const char *gw)
{
	struct rtentry rt;
	struct sockaddr_in *sin;

	memset(&rt, 0, sizeof(rt));
	sin = (struct sockaddr_in *)&rt.rt_dst;
	sin->sin_family = AF_INET;
	sin = (struct sockaddr_in *)&rt.rt_genmask;
	sin->sin_family = AF_INET;
	ioctl(s, SIOCDELRT, &rt);
	sin = (struct sockaddr_in *)&rt.rt_gateway;
	sin->sin_family = AF_INET;
	if (!inet_aton(gw, &sin->sin_addr))
		return -1;
	rt.rt_flags = RTF_UP | RTF_GATEWAY;
	return ioctl(s, SIOCADDRT, &rt);
}

int main(int argc, char **argv)
{
	const char *addr, *gw, *dns, *mask;
	char gwbuf[16], dnsbuf[16];
	char *dot;
	int s, fd;

	if (argc < 2) {
		static const char usage[] =
			"usage: eth-up ADDRESS [ROUTER] [DNS] [NETMASK]   (e.g. eth-up 192.168.1.250)\n";
		write(2, usage, sizeof(usage) - 1);
		return 1;
	}
	addr = argv[1];
	if (argc > 2 && argv[2][0])
		gw = argv[2];
	else {
		strncpy(gwbuf, addr, sizeof(gwbuf) - 1);
		gwbuf[sizeof(gwbuf) - 1] = 0;
		dot = strrchr(gwbuf, '.');
		if (dot)
			strcpy(dot, ".1");
		gw = gwbuf;
	}
	if (argc > 3 && argv[3][0])
		dns = argv[3];
	else {
		strncpy(dnsbuf, gw, sizeof(dnsbuf) - 1);
		dnsbuf[sizeof(dnsbuf) - 1] = 0;
		dns = dnsbuf;
	}
	mask = (argc > 4 && argv[4][0]) ? argv[4] : "255.255.255.0";

	s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0)
		return 1;
	set_addr(s, "lo", SIOCSIFADDR, "127.0.0.1");
	set_up(s, "lo");
	if (set_addr(s, "eth0", SIOCSIFADDR, addr) < 0) {
		static const char err[] =
			"eth-up: no eth0 (is the SCSI Ethernet adapter on and connected?)\n";
		write(2, err, sizeof(err) - 1);
		close(s);
		return 1;
	}
	set_addr(s, "eth0", SIOCSIFNETMASK, mask);
	set_up(s, "eth0");
	default_route(s, gw);
	close(s);

	fd = open("/tmp/resolv.conf", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		char line[40];
		int n = snprintf(line, sizeof(line), "nameserver %s\n", dns);

		if (n > 0)
			write(fd, line, n);
		close(fd);
	}
	return 0;
}
