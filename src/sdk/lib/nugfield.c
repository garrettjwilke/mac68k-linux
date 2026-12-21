/*
 * nugfield.c: a line of text being typed into (nugfield.h) -- included by
 * nugapp.c (every SDK app has it) and by nugdesk.c.
 */
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "nugfield.h"

#define NF_CLIP	"/tmp/.clipboard"

void nf_init(struct nf *f, char *buf, int cap)
{
	f->s = buf;
	f->cap = cap - 1;
	f->len = strlen(buf);
	if (f->len > f->cap)
		f->s[f->len = f->cap] = 0;
	f->a = f->c = f->len;
	f->top = 0;
	f->wa = -1;
}

void nf_set(struct nf *f, const char *s)
{
	int n = strlen(s);

	if (n > f->cap)
		n = f->cap;
	memmove(f->s, s, n);
	f->s[f->len = n] = 0;
	f->a = f->c = n;
	f->wa = -1;
}

int nf_sel(const struct nf *f, int *x0, int *x1)
{
	*x0 = f->a < f->c ? f->a : f->c;
	*x1 = f->a < f->c ? f->c : f->a;
	return *x0 != *x1;
}

/* (the selection out: the caret where it began) */
static int cut_sel(struct nf *f)
{
	int x0, x1;

	if (!nf_sel(f, &x0, &x1))
		return 0;
	memmove(f->s + x0, f->s + x1, f->len - x1 + 1);
	f->len -= x1 - x0;
	f->a = f->c = x0;
	return 1;
}

int nf_insert(struct nf *f, const char *s, int n)
{
	int r = cut_sel(f) ? NF_TEXT : 0;

	if (n > f->cap - f->len)
		n = f->cap - f->len;
	if (n <= 0)
		return r;
	memmove(f->s + f->c + n, f->s + f->c, f->len - f->c + 1);
	memcpy(f->s + f->c, s, n);
	f->len += n;
	f->a = f->c += n;
	return NF_TEXT;
}

/* ---- words: letters and digits (and an apostrophe inside one: don't),
 * or a run of spaces, or of other marks ---- */

static int kind(const struct nf *f, int i)
{
	unsigned char c = f->s[i];

	if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
	    c >= 0x80)
		return 1;
	if (c == '\'' && i > 0 && i + 1 < f->len && kind(f, i - 1) == 1 && kind(f, i + 1) == 1)
		return 1;
	return c == ' ' ? 2 : 3;
}

/* the word at i (at the end: the one before it): its ends */
static void word(const struct nf *f, int i, int *w0, int *w1)
{
	int k;

	if (i >= f->len)
		i = f->len - 1;
	if (i < 0) {
		*w0 = *w1 = 0;
		return;
	}
	k = kind(f, i);
	for (*w0 = i; *w0 > 0 && kind(f, *w0 - 1) == k; --*w0)
		;
	for (*w1 = i + 1; *w1 < f->len && kind(f, *w1) == k; ++*w1)
		;
}

/* ---- the mouse ---- */

int nf_down(struct nf *f, int i, int clicks)
{
	int oa = f->a, oc = f->c;

	if (i < 0)
		i = 0;
	if (i > f->len)
		i = f->len;
	f->wa = -1;
	if (clicks >= 3) {
		f->a = 0, f->c = f->len;
	} else if (clicks == 2) {
		word(f, i, &f->wa, &f->wb);
		f->a = f->wa, f->c = f->wb;
	} else
		f->a = f->c = i;
	return f->a != oa || f->c != oc ? NF_SEL : 0;
}

int nf_drag(struct nf *f, int i)
{
	int oa = f->a, oc = f->c, w0, w1;

	if (i < 0)
		i = 0;
	if (i > f->len)
		i = f->len;
	if (f->wa < 0)
		f->c = i;
	else {				/* (by words, the one clicked kept) */
		word(f, i, &w0, &w1);
		if (i < f->wa)
			f->a = f->wb, f->c = w0;
		else
			f->a = f->wa, f->c = i >= f->wb ? w1 : f->wb;
	}
	return f->a != oa || f->c != oc ? NF_SEL : 0;
}

int nf_shift(struct nf *f, int i)
{
	int oa = f->a, oc = f->c, x0, x1;

	if (i < 0)
		i = 0;
	if (i > f->len)
		i = f->len;
	nf_sel(f, &x0, &x1);		/* (its far end kept) */
	f->a = i < x0 ? x1 : i > x1 ? x0 : f->a;
	f->c = i;
	f->wa = -1;
	return f->a != oa || f->c != oc ? NF_SEL : 0;
}

/* ---- the clipboard ---- */

void nf_copy(const struct nf *f)
{
	int x0, x1, fd;

	if (!nf_sel(f, &x0, &x1))
		return;
	fd = open(NF_CLIP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return;
	x1 = write(fd, f->s + x0, x1 - x0) == x1 - x0;	/* (a short write: not much to do) */
	close(fd);
}

int nf_cut(struct nf *f)
{
	nf_copy(f);
	return cut_sel(f) ? NF_TEXT : 0;
}

int nf_clear(struct nf *f)
{
	return cut_sel(f) ? NF_TEXT : 0;
}

int nf_all(struct nf *f)
{
	int r = f->a != 0 || f->c != f->len ? NF_SEL : 0;

	f->a = 0, f->c = f->len;
	return r;
}

/* (a line's worth: its first line, tabs as spaces, nothing else unseen) */
int nf_paste(struct nf *f)
{
	char b[256];
	int fd = open(NF_CLIP, O_RDONLY), n = 0, i, k;

	if (fd < 0)
		return 0;
	n = read(fd, b, sizeof(b));
	close(fd);
	for (i = k = 0; i < n && b[i] != '\n' && b[i] != '\r'; i++)
		if (b[i] == '\t')
			b[k++] = ' ';
		else if ((unsigned char)b[i] >= ' ' && b[i] != 127)
			b[k++] = b[i];
	return nf_insert(f, b, k);
}

/* ---- keys ---- */

int nf_key(struct nf *f, const char *k, int n, int *used)
{
	unsigned char c = k[0];
	int x0, x1, oa = f->a, oc = f->c;

	*used = 1;
	if (c == 27 && n >= 3 && k[1] == '[') {	/* (an arrow, Home, End, Delete) */
		unsigned char e = k[2];

		*used = 3;
		if (e == '3' && n >= 4 && k[3] == '~') {	/* forward Delete */
			*used = 4;
			if (cut_sel(f))
				return NF_TEXT;
			if (f->c >= f->len)
				return 0;
			memmove(f->s + f->c, f->s + f->c + 1, f->len - f->c);
			f->len--;
			return NF_TEXT;
		}
		if (e == 'D' || e == 'C') {	/* (a selection: to its end that way) */
			if (nf_sel(f, &x0, &x1))
				f->c = e == 'D' ? x0 : x1;
			else if (e == 'D' && f->c > 0)
				f->c--;
			else if (e == 'C' && f->c < f->len)
				f->c++;
		} else if (e == 'H' || e == '1')
			f->c = 0;
		else if (e == 'F' || e == '4')
			f->c = f->len;
		else {
			*used = 0;		/* (Up, Down: the app's) */
			return 0;
		}
		if ((e == '1' || e == '4') && n >= 4 && k[3] == '~')
			*used = 4;
		f->a = f->c;
		f->wa = -1;
		return f->a != oa || f->c != oc ? NF_SEL : 0;
	}
	switch (c) {
	case 8:
	case 127:			/* Delete: the selection, or the one before */
		if (cut_sel(f))
			return NF_TEXT;
		if (!f->c)
			return 0;
		memmove(f->s + f->c - 1, f->s + f->c, f->len - f->c + 1);
		f->len--;
		f->a = --f->c;
		return NF_TEXT;
	case 'A' - '@':		/* (Command: these, as a Mac's) */
		return nf_all(f);
	case 'C' - '@':
		nf_copy(f);
		return 0;
	case 'X' - '@':
		return nf_cut(f);
	case 'V' - '@':
		return nf_paste(f);
	}
	if (c < ' ') {
		*used = 0;		/* (Return, Tab, Escape, the rest: the app's) */
		return 0;
	}
	return nf_insert(f, k, 1);
}

/* ---- drawn in cells ---- */

void nf_cells(struct nf *f, int vis, int caret, char *out, unsigned char *inv)
{
	int x0, x1, i, n, sel = nf_sel(f, &x0, &x1);

	if (vis < 1)
		return;
	if (f->c < f->top)		/* (the caret in sight) */
		f->top = f->c;
	if (f->c - f->top > vis - 1)
		f->top = f->c - vis + 1;
	if (f->top > 0 && f->len - f->top < vis - 1)	/* (shorter: more of it back) */
		f->top = f->len - vis + 1 > 0 ? f->len - vis + 1 : 0;
	n = f->len - f->top < vis ? f->len - f->top : vis;
	memset(out, ' ', vis);
	memcpy(out, f->s + f->top, n > 0 ? n : 0);
	for (i = 0; i < vis; i++) {
		int t = f->top + i;

		inv[i] = sel ? t >= x0 && t < x1 : caret && t == f->c;
	}
}

int nf_cell_index(const struct nf *f, int cell)
{
	int i = f->top + (cell < 0 ? 0 : cell);

	return i > f->len ? f->len : i;
}

void nf_diff(const char *was, const unsigned char *wasinv, const char *now,
	     const unsigned char *nowinv, int n, int all,
	     void (*draw)(void *ctx, int i, int n, int inv), void *ctx)
{
	int i = 0, j;

	while (i < n) {
		if (!all && was[i] == now[i] && wasinv[i] == nowinv[i]) {
			i++;
			continue;
		}
		/* (a run: changed, and inverted alike) */
		for (j = i + 1; j < n && nowinv[j] == nowinv[i] &&
		     (all || was[j] != now[j] || wasinv[j] != nowinv[j]); j++)
			;
		draw(ctx, i, j - i, nowinv[i]);
		i = j;
	}
}
