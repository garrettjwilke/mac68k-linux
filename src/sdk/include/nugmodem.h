/*
 * nugmodem.h: TCP connections through a Hayes-style WiFi modem on a serial
 * port (TheOldNet's ESP8266 modem, and the Zimodem family): the modem
 * makes the connection itself (ATDThost:port), so the computer needs no
 * network stack, only the serial port. For the Lisa, which has none.
 *
 *	if (nug_modem_open("/dev/ttyS0", 9600) < 0)	   no modem there
 *	if (nug_modem_dial("frogfind.com", 80, 30000) == 0) {
 *		write(nug_modem_fd(), request, n);
 *		while ((n = nug_modem_read(buf, sizeof(buf), 30000)) > 0)
 *			...					   the reply
 *		nug_modem_hangup();
 *	}
 *
 * The modem says "NO CARRIER (hh:mm:ss)" when the far end closes:
 * nug_modem_read() takes that line out of the data, and returns 0 then.
 * One modem at a time. No stdio or malloc (nugmodem.c). The modem's echo
 * goes off (ATE0) and its telnet handling too (ATNET0), not saved: binary
 * data passes through.
 */
#ifndef NUGMODEM_H
#define NUGMODEM_H

/* the port at that speed, and the modem answering AT: its fd, or -1 */
int nug_modem_open(const char *dev, int baud);
int nug_modem_fd(void);
void nug_modem_close(void);

/* a command (no "AT" needed in front, nor the CR): 0 OK, -1 ERROR (or
 * another result), -2 no answer within ms; what it printed before its
 * result in reply (lines ended by \n), if reply */
int nug_modem_cmd(const char *cmd, char *reply, int max, int ms);

/* a TCP connection: 0 connected, -1 refused (NO ANSWER, ERROR...), -2 no
 * answer within ms */
int nug_modem_dial(const char *host, int port, int ms);

/* what's come over the connection: > 0 bytes (n at least 32), 0 when it's
 * closed, -4 nothing within ms (0: what's there now; -1: forever) */
int nug_modem_read(void *buf, int n, int ms);

/* the connection closed (+++, ATH), if it isn't already */
void nug_modem_hangup(void);

#endif
