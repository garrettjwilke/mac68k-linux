/*
 * Calculator: nugdesk's (nxcalc's), as an app of its own (nugapp.h), so it
 * can live on a disk -- on the Lisa, the ProFile -- and cost no RAM until
 * it's opened. The same buttons and keys: digits and . + - * / as their
 * buttons, Return or = for =, Delete for <-, Esc for C; Command-C copies
 * the number and Command-V puts the clipboard's in (/tmp/.clipboard, as
 * the desktop's own apps share it), Command-Q and -W close.
 *
 * NUG_REDRAWS: the desktop keeps no picture of the window; it's drawn
 * again from here when uncovered.
 */
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include "nugapp.h"

#define CA_W	160
#define CA_H	200
#define CA_DISP	35
#define CA_COLS	4
#define CA_ROWS	5
#define BW	29		/* a button */
#define BH	23

static const char *const ca_labels[CA_ROWS * CA_COLS] = {
	"C", "<-", "+/-", "/",
	"7", "8", "9", "*",
	"4", "5", "6", "-",
	"1", "2", "3", "+",
	"0", ".", "=", NULL
};

static int win;
static char display[40] = "0";
static double acc;
static char pending;
static int entering, dot, held;	/* held: the button down + 1 */

/* n in decimal, at least min digits (spaces before: as nugdesk's put_num) */
static char *put_num(char *p, unsigned long n, int min)
{
	char t[12];
	int k = 0;

	do
		t[k++] = '0' + n % 10;
	while (n /= 10);
	while (min > k) {
		*p++ = ' ';
		min--;
	}
	while (k)
		*p++ = t[--k];
	*p = 0;
	return p;
}

/* a number shown as printf's %.10g would (no stdio's floats: they're big) */
static void ca_format(double v, char *out)
{
	char dig[12], *p = out;
	int e = 0, i, n, neg = v < 0;

	if (neg)
		v = -v;
	if (v < 1e-12) {
		strcpy(out, "0");
		return;
	}
	if (neg)
		*p++ = '-';
	if (v < 1e15 && v == (double)(long long)v) {	/* a whole number */
		unsigned long long u = (unsigned long long)v;

		if (u < 1000000000ULL)
			put_num(p, (unsigned long)u, 0);
		else {			/* (more than a long: in two) */
			char *q;

			p = put_num(p, (unsigned long)(u / 1000000000ULL), 0);
			put_num(p, (unsigned long)(u % 1000000000ULL), 9);
			for (q = p; *q == ' '; q++)
				*q = '0';
		}
		return;
	}
	while (v >= 10) {
		v /= 10;
		e++;
	}
	while (v < 1) {
		v *= 10;
		e--;
	}
	/* ten digits, rounded */
	for (i = 0; i < 10; i++) {
		int d = (int)v;

		dig[i] = '0' + d;
		v = (v - d) * 10;
	}
	if (v >= 5) {
		for (i = 9; i >= 0; i--) {
			if (dig[i] < '9') {
				dig[i]++;
				break;
			}
			dig[i] = '0';
		}
		if (i < 0) {			/* 9.99.. up to 10 */
			memmove(dig + 1, dig, 9);
			dig[0] = '1';
			e++;
		}
	}
	for (n = 10; n > 1 && dig[n - 1] == '0'; n--)
		;
	if (e >= -4 && e < 10) {
		if (e < 0) {
			*p++ = '0';
			*p++ = '.';
			for (i = -1; i > e; i--)
				*p++ = '0';
			for (i = 0; i < n; i++)
				*p++ = dig[i];
		} else {
			for (i = 0; i <= e; i++)
				*p++ = i < n ? dig[i] : '0';
			if (n > e + 1) {
				*p++ = '.';
				for (; i < n; i++)
					*p++ = dig[i];
			}
		}
		*p = 0;
		return;
	}
	*p++ = dig[0];
	if (n > 1) {
		*p++ = '.';
		for (i = 1; i < n; i++)
			*p++ = dig[i];
	}
	*p++ = 'e';
	*p++ = e < 0 ? '-' : '+';
	if (e < 0)
		e = -e;
	if (e < 10)
		*p++ = '0';
	put_num(p, e, 0);
}

/* a number from text (the display's, a paste's): its end in *end */
static double ca_parse(const char *s, const char **end)
{
	double v = 0, f = 1;
	int neg = 0, digits = 0, e = 0, eneg = 0;

	if (*s == '-')
		neg = 1, s++;
	else if (*s == '+')
		s++;
	for (; *s >= '0' && *s <= '9'; s++, digits++)
		v = v * 10 + (*s - '0');
	if (*s == '.')
		for (s++; *s >= '0' && *s <= '9'; s++, digits++)
			v += (*s - '0') * (f /= 10);
	if (digits && (*s == 'e' || *s == 'E')) {
		const char *t = s + 1;

		if (*t == '-' || *t == '+')
			eneg = *t++ == '-';
		if (*t >= '0' && *t <= '9') {
			for (; *t >= '0' && *t <= '9'; t++)
				e = e * 10 + (*t - '0');
			s = t;
			while (e--)
				v = eneg ? v / 10 : v * 10;
		}
	}
	if (end)
		*end = digits ? s : NULL;
	return neg ? -v : v;
}

static void ca_apply(double val)
{
	if (pending == '+')
		acc += val;
	else if (pending == '-')
		acc -= val;
	else if (pending == '*')
		acc *= val;
	else if (pending == '/') {
		if (val == 0.0) {
			strcpy(display, "Error");
			pending = 0;
			entering = dot = 0;
			return;
		}
		acc /= val;
	}
}

static void ca_press(const char *label)
{
	int l = strlen(display);
	double val;

	if (!strcmp(label, "C")) {
		acc = 0;
		pending = 0;
		entering = dot = 0;
		strcpy(display, "0");
	} else if (!strcmp(label, "<-")) {
		if (l > 0) {
			if (display[l - 1] == '.')
				dot = 0;
			display[l - 1] = 0;
			if (!display[0])
				strcpy(display, "0");
		}
		entering = display[0] != 0;
	} else if (!strcmp(label, "+/-")) {
		if (display[0] == '-')
			memmove(display, display + 1, l);
		else if (l && strcmp(display, "0") && l < (int)sizeof(display) - 1) {
			memmove(display + 1, display, l + 1);
			display[0] = '-';
		}
	} else if (strchr("+-*/", label[0]) && !label[1]) {
		val = ca_parse(display, NULL);
		if (!pending)
			acc = val;
		else
			ca_apply(val);
		pending = label[0];
		entering = dot = 0;
		if (strcmp(display, "Error"))
			ca_format(acc, display);
	} else if (!strcmp(label, "=")) {
		val = ca_parse(display, NULL);
		if (pending) {
			ca_apply(val);
			pending = 0;
			if (strcmp(display, "Error"))
				ca_format(acc, display);
			entering = dot = 0;
		} else
			ca_format(val, display);
	} else if (!strcmp(label, ".")) {
		if (!dot) {
			if (!entering) {
				strcpy(display, "0.");
				entering = 1;
			} else if (l < (int)sizeof(display) - 1)
				strcat(display, ".");
			dot = 1;
		}
	} else if (label[0] >= '0' && label[0] <= '9' && !label[1]) {
		if (!entering) {
			display[0] = label[0];
			display[1] = 0;
			entering = 1;
		} else if (!strcmp(display, "0") && label[0] != '0' && !dot) {
			display[0] = label[0];
		} else if (l < 24) {
			display[l] = label[0];
			display[l + 1] = 0;
		}
	}
}

static int bx(int i) { return 12 + (i % CA_COLS) * 35; }
static int by(int i) { return CA_DISP + 10 + (i / CA_COLS) * 29; }

static void draw_display(void)
{
	int tw = nug_text_w(NUG_SYSTEM, display, strlen(display)), x = CA_W - 12 - tw;

	nug_fill(win, 6, 6, CA_W - 6, CA_DISP - 5, NUG_WHITE);
	nug_text(win, x < 10 ? 10 : x, 5 + CA_DISP / 2 - 10, NUG_SYSTEM, NUG_TEXT_BLACK,
		 display, strlen(display));
}

static void draw_button(int i)
{
	int x = bx(i), y = by(i);

	nug_fill(win, x, y, x + BW, y + BH, NUG_WHITE);
	nug_frame(win, x, y, x + BW, y + BH);
	if (ca_labels[i]) {
		int n = strlen(ca_labels[i]);

		nug_text(win, x + BW / 2 - nug_text_w(NUG_SYSTEM, ca_labels[i], n) / 2,
			 y + (BH - nug_font_h(NUG_SYSTEM)) / 2, NUG_SYSTEM, NUG_TEXT_BLACK,
			 ca_labels[i], n);
	}
	if (held == i + 1)
		nug_fill(win, x, y, x + BW, y + BH, NUG_INVERT);
}

static void draw_all(void)
{
	int i;

	nug_fill(win, 0, 0, CA_W, CA_H, NUG_WHITE);
	nug_frame(win, 5, 5, CA_W - 5, CA_DISP - 4);
	draw_display();
	for (i = 0; i < CA_ROWS * CA_COLS; i++)
		draw_button(i);
}

static int ca_hit(int x, int y)
{
	int i;

	for (i = 0; i < CA_ROWS * CA_COLS; i++)
		if (x >= bx(i) && x < bx(i) + BW && y >= by(i) && y < by(i) + BH)
			return i + 1;
	return 0;
}

static void copy_number(void)
{
	int fd = open("/tmp/.clipboard", O_WRONLY | O_CREAT | O_TRUNC, 0644);

	if (fd >= 0) {
		write(fd, display, strlen(display));
		close(fd);
	}
}

static void paste_number(void)
{
	char b[64], *p = b;
	int fd = open("/tmp/.clipboard", O_RDONLY), l = 0;
	const char *e;
	double v;

	if (fd >= 0) {
		l = read(fd, b, sizeof(b) - 1);
		close(fd);
	}
	b[l > 0 ? l : 0] = 0;
	while (*p == ' ' || *p == '\t' || *p == '\n')
		p++;
	v = ca_parse(p, &e);
	if (e) {
		ca_format(v, display);
		entering = 1;
		dot = strchr(display, '.') != NULL;
		draw_display();
	}
}

/* a key; 1 to quit */
static int ca_key(int ch)
{
	char k[2] = { 0, 0 };

	if (ch == 'C' - '@') {
		copy_number();
		return 0;
	}
	if (ch == 'V' - '@') {
		paste_number();
		return 0;
	}
	if (ch == 'Q' - '@' || ch == 'W' - '@')
		return 1;
	if ((ch >= '0' && ch <= '9') || (ch && strchr("+-*/.=", ch)))
		k[0] = ch;
	else if (ch == '\r' || ch == '\n')
		k[0] = '=';
	if (k[0])
		ca_press(k);
	else if (ch == 8 || ch == 127)
		ca_press("<-");
	else if (ch == 033)
		ca_press("C");
	else
		return 0;
	draw_display();
	return 0;
}

int main(void)
{
	struct nug_event e;

	if (nug_init() < 0)
		return 1;
	/* (the application menu's About) */
	nug_about("Calculator\n"
		  "Adds, subtracts, multiplies and divides.\n"
		  "Part of Nugget Linux.\n"
		  ":)");
	if ((win = nug_window(CA_W, CA_H, NUG_REDRAWS, "Calculator")) < 0)
		return 1;
	/* (drawn when the desktop's first expose comes, not before: drawn
	 * now it was drawn again for that, and for the "Opening" notice) */
	while (nug_event(&e, -1) >= 0) {
		switch (e.type) {
		case NUG_DOWN:
			if ((held = ca_hit(e.x, e.y)))
				draw_button(held - 1);
			break;
		case NUG_UP:
			if (held) {
				int h = held;

				held = 0;
				if (ca_hit(e.x, e.y) == h && ca_labels[h - 1]) {
					ca_press(ca_labels[h - 1]);
					draw_display();
				}
				draw_button(h - 1);
			}
			break;
		case NUG_KEY: {
			int i;

			/* (each key in turn; an arrow's ESC [ A isn't Esc) */
			for (i = 0; i < e.n; i++) {
				if (e.key[i] == 033 && i + 2 < e.n && e.key[i + 1] == '[') {
					i += 2;
					continue;
				}
				if (ca_key((unsigned char)e.key[i]))
					return 0;
			}
			break;
		}
		case NUG_EXPOSE:	/* (only what's in the part to draw is sent) */
			nug_clip(win, e.x, e.y, e.x1, e.y1);
			draw_all();
			nug_clip_off();
			break;
		case NUG_CLOSED:
			return 0;
		}
	}
	return 0;
}
