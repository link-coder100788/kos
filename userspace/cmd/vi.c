/*
 * vi.c - a small, self-contained vi clone built on POSIX APIs
 * (termios, read/write, poll, regex, sigaction, open/close).
 *
 * Build:  cc -O2 -Wall -o vi vi.c
 * Usage:  vi [+[line]] [file]
 *
 * Normal mode
 *   motions   h j k l  w b e W B E  0 ^ $ |  gg G  H M L  { }  %
 *             f F t T ; ,   / ? n N * #   'a `a ''   + - Enter Space
 *             arrows, Home/End, PgUp/PgDn
 *   operators d c y < >   (with any motion, or doubled: dd cc yy << >>)
 *   edits     i a I A o O  x X s S C D Y  r R  J ~  p P  u ^R  .
 *   scroll    ^F ^B ^D ^U ^E ^Y  zt zz zb (z<CR> z. z-)
 *   other     ma (marks)  ZZ ZQ  ^G  ^L  ^Z  :
 *   counts work on motions and most commands (3dw, d3w, 5j, 2p ...)
 *
 * Insert / replace mode
 *   ESC, Backspace, Del, Enter, ^W, ^U, ^V (literal), arrows
 *
 * Ex commands (with optional range: N  .  $  %  'a  N,M  .+N)
 *   :w [file]  :w!  :q  :q!  :wq  :x  :e [file]  :e!  :r file
 *   :N  :d  :y  :j  :>  :<  :s/pat/rep/[g]  :set nu|nonu  :f
 */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE 1
#define _DEFAULT_SOURCE 1

#include "../libc/ctype.h"
#include "../libc/errno.h"
#include "../libc/fcntl.h"
#include "../libc/limits.h"
#include "../libc/poll.h"
#include "../libc/regex.h"
#include "../libc/signal.h"
#include <stdarg.h>
#include "../libc/stdio.h"
#include "../libc/stdlib.h"
#include "../libc/string.h"
#include "../libc/sys/ioctl.h"
#include "../libc/sys/stat.h"
#include "../libc/sys/types.h"
#include "../libc/termios.h"
#include "../libc/unistd.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#undef CTRL
#define CTRL(k) ((k) & 0x1f)
#define ESC 27
#define TABSTOP 8
#define UNDOMAX 256
#define RECMAX 8192

enum { K_UP = 1000, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_PGUP, K_PGDN, K_DEL };
enum { M_NORMAL, M_INSERT, M_REPLACE };

typedef struct { char *s; int len, cap; } Line;
typedef struct { Line *l; int n, cy, cx; } Snap;
typedef struct { char *b; size_t n, cap; } Buf;

/* ---- editor state ---- */
static Line *L;
static int nl, capl;
static int cx, cy, wantx, rowoff, coloff;
static int rows = 24, cols = 80;
static int mode = M_NORMAL;
static int dirty, number;
static char fname[PATH_MAX];
static char msg[512];
static const char *cmdline_disp;

static struct termios orig_tio;
static int rawon;
static volatile sig_atomic_t winch;
static int pushback = -1;

static char *yank;
static int yanklen, yanklw;

static int marky[27], markx[27], markset[27]; /* a-z, plus 26 = previous context */

static Snap undo[UNDOMAX], redo[UNDOMAX];
static int nundo, nredo, undo_mark;

static int rec[RECMAX], reclen, recording;
static int dot[RECMAX], dotlen;
static int *replay, replaylen, replaypos;
static int changed, nodot;

static char lastsearch[256];
static int lastdir = 1;
static int lastf, lastfc;
static int mot_vert, mot_dollar;

static void refresh(void);
static void normal_cmd(void);
static void insert_key(int c);

/* ---- small utilities ---- */
static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

static void term_restore(void)
{
	if (!rawon)
		return;
	if (write(STDOUT_FILENO, "\x1b[?1049l", 8) < 0) { /* ignore */ }
	tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_tio);
	rawon = 0;
}

static void die(const char *s)
{
	int e = errno;
	term_restore();
	errno = e;
	perror(s);
	exit(1);
}

static void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n ? n : 1);
	if (!p) {
		term_restore();
		fputs("vi: out of memory\n", stderr);
		exit(1);
	}
	return p;
}

static void setmsg(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
}

static int wall(int fd, const char *s, size_t n)
{
	while (n) {
		ssize_t w = write(fd, s, n);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		s += w;
		n -= (size_t)w;
	}
	return 0;
}

static void ab(Buf *a, const char *s, size_t n)
{
	if (a->n + n + 1 > a->cap) {
		a->cap = (a->n + n + 1) * 2;
		a->b = xrealloc(a->b, a->cap);
	}
	memcpy(a->b + a->n, s, n);
	a->n += n;
	a->b[a->n] = 0;
}

static void abs_(Buf *a, const char *s) { ab(a, s, strlen(s)); }

static void abf(Buf *a, const char *fmt, ...)
{
	char t[512];
	va_list ap;
	int n;
	va_start(ap, fmt);
	n = vsnprintf(t, sizeof t, fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if (n >= (int)sizeof t)
		n = sizeof t - 1;
	ab(a, t, (size_t)n);
}

/* ---- terminal ---- */
static void term_raw(void)
{
	struct termios t;
	if (tcgetattr(STDIN_FILENO, &orig_tio) < 0)
		die("tcgetattr");
	t = orig_tio;
	t.c_iflag &= ~(tcflag_t)(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
	t.c_oflag &= ~(tcflag_t)OPOST;
	t.c_cflag |= CS8;
	t.c_lflag &= ~(tcflag_t)(ECHO | ICANON | IEXTEN | ISIG);
	t.c_cc[VMIN] = 1;
	t.c_cc[VTIME] = 0;
	if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &t) < 0)
		die("tcsetattr");
	rawon = 1;
	wall(STDOUT_FILENO, "\x1b[?1049h", 8);
}

static void getsize(void)
{
	struct winsize ws;
	if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
		rows = ws.ws_row;
		cols = ws.ws_col;
	} else {
		char *r = getenv("LINES"), *c = getenv("COLUMNS");
		if (r && atoi(r) > 0) rows = atoi(r);
		if (c && atoi(c) > 0) cols = atoi(c);
	}
	if (rows < 2) rows = 2;
	if (cols < 10) cols = 10;
}

static void on_winch(int sig) { (void)sig; winch = 1; }

static void suspend(void)
{
	term_restore();
	kill(0, SIGTSTP);
	term_raw();
	getsize();
}

/* Read one byte; timeout_ms < 0 blocks. Returns -1 on timeout. */
static int rawbyte(int timeout_ms)
{
	unsigned char c;
	if (pushback >= 0) {
		int p = pushback;
		pushback = -1;
		return p;
	}
	for (;;) {
		if (timeout_ms >= 0) {
			struct pollfd p;
			int r;
			p.fd = STDIN_FILENO;
			p.events = POLLIN;
			p.revents = 0;
			r = poll(&p, 1, timeout_ms);
			if (r == 0)
				return -1;
			if (r < 0) {
				if (errno == EINTR)
					continue;
				die("poll");
			}
		}
		ssize_t n = read(STDIN_FILENO, &c, 1);
		if (n == 1)
			return c;
		if (n == 0) {           /* EOF on terminal: bail out */
			term_restore();
			exit(1);
		}
		if (errno == EINTR) {
			if (winch) {
				winch = 0;
				getsize();
				refresh();
			}
			continue;
		}
		die("read");
	}
}

static int readkey(void)
{
	int c = rawbyte(-1), a, b, d;
	if (c != ESC)
		return c;
	if ((a = rawbyte(30)) < 0)
		return ESC;
	if (a != '[' && a != 'O') {
		pushback = a;
		return ESC;
	}
	if ((b = rawbyte(30)) < 0)
		return ESC;
	if (a == 'O') {
		switch (b) {
		case 'A': return K_UP;
		case 'B': return K_DOWN;
		case 'C': return K_RIGHT;
		case 'D': return K_LEFT;
		case 'H': return K_HOME;
		case 'F': return K_END;
		}
		return ESC;
	}
	if (b >= '0' && b <= '9') {
		d = rawbyte(30);
		if (d == '~') {
			switch (b) {
			case '1': case '7': return K_HOME;
			case '4': case '8': return K_END;
			case '3': return K_DEL;
			case '5': return K_PGUP;
			case '6': return K_PGDN;
			}
			return ESC;
		}
		while (d >= 0 && !(d >= '@' && d <= '~'))   /* swallow unknown sequence */
			d = rawbyte(30);
		return ESC;
	}
	switch (b) {
	case 'A': return K_UP;
	case 'B': return K_DOWN;
	case 'C': return K_RIGHT;
	case 'D': return K_LEFT;
	case 'H': return K_HOME;
	case 'F': return K_END;
	}
	return ESC;
}

/* All command input goes through here so '.' can record and replay it. */
static int getkey(void)
{
	int c;
	if (replay)
		c = replaypos < replaylen ? replay[replaypos++] : ESC;
	else
		c = readkey();
	if (recording && reclen < RECMAX)
		rec[reclen++] = c;
	return c;
}

/* ---- buffer primitives ---- */
static int iscont(int c) { return (c & 0xC0) == 0x80; }

static void lreserve(Line *l, int n)
{
	if (n + 1 > l->cap) {
		l->cap = imax((n + 1) * 2, 16);
		l->s = xrealloc(l->s, (size_t)l->cap);
	}
}

static void lset(Line *l, const char *s, int n)
{
	lreserve(l, n);
	memmove(l->s, s, (size_t)n);
	l->len = n;
	l->s[n] = 0;
}

static void ins_line(int at, const char *s, int n)
{
	if (nl + 1 > capl) {
		capl = capl ? capl * 2 : 64;
		L = xrealloc(L, (size_t)capl * sizeof *L);
	}
	memmove(&L[at + 1], &L[at], (size_t)(nl - at) * sizeof *L);
	nl++;
	L[at].s = NULL;
	L[at].len = L[at].cap = 0;
	lset(&L[at], s, n);
	dirty = changed = 1;
}

static void del_line(int at)
{
	free(L[at].s);
	memmove(&L[at], &L[at + 1], (size_t)(nl - at - 1) * sizeof *L);
	nl--;
	if (nl == 0)
		ins_line(0, "", 0);
	dirty = changed = 1;
}

static void ins_bytes(int y, int x, const char *s, int n)
{
	Line *l = &L[y];
	if (n <= 0)
		return;
	lreserve(l, l->len + n);
	memmove(l->s + x + n, l->s + x, (size_t)(l->len - x));
	memcpy(l->s + x, s, (size_t)n);
	l->len += n;
	l->s[l->len] = 0;
	dirty = changed = 1;
}

static void del_bytes(int y, int x, int n)
{
	Line *l = &L[y];
	if (x + n > l->len)
		n = l->len - x;
	if (n <= 0)
		return;
	memmove(l->s + x, l->s + x + n, (size_t)(l->len - x - n));
	l->len -= n;
	l->s[l->len] = 0;
	dirty = changed = 1;
}

static void split_line(int y, int x)
{
	ins_line(y + 1, L[y].s + x, L[y].len - x);
	L[y].len = x;
	L[y].s[x] = 0;
}

/* Insert text that may contain newlines; *y,*x advance to the end. */
static void ins_text(int *y, int *x, const char *s, int n)
{
	int i = 0;
	while (i < n) {
		const char *e = memchr(s + i, '\n', (size_t)(n - i));
		int seg = e ? (int)(e - (s + i)) : n - i;
		ins_bytes(*y, *x, s + i, seg);
		*x += seg;
		i += seg;
		if (e) {
			split_line(*y, *x);
			(*y)++;
			*x = 0;
			i++;
		}
	}
}

static char *get_text(int y1, int x1, int y2, int x2, int *outn)
{
	Buf b = {0};
	int y;
	if (y1 == y2) {
		ab(&b, L[y1].s + x1, (size_t)(x2 - x1));
	} else {
		ab(&b, L[y1].s + x1, (size_t)(L[y1].len - x1));
		ab(&b, "\n", 1);
		for (y = y1 + 1; y < y2; y++) {
			ab(&b, L[y].s, (size_t)L[y].len);
			ab(&b, "\n", 1);
		}
		ab(&b, L[y2].s, (size_t)x2);
	}
	if (!b.b)
		ab(&b, "", 0);
	*outn = (int)b.n;
	return b.b;
}

static char *get_lines(int y1, int y2, int *outn)
{
	Buf b = {0};
	int y;
	for (y = y1; y <= y2; y++) {
		ab(&b, L[y].s, (size_t)L[y].len);
		ab(&b, "\n", 1);
	}
	*outn = (int)b.n;
	return b.b;
}

static void del_text(int y1, int x1, int y2, int x2)
{
	int i;
	if (y1 == y2) {
		del_bytes(y1, x1, x2 - x1);
		return;
	}
	L[y1].len = x1;
	L[y1].s[x1] = 0;
	ins_bytes(y1, x1, L[y2].s + x2, L[y2].len - x2);
	for (i = y1 + 1; i <= y2; i++)
		del_line(y1 + 1);
	dirty = changed = 1;
}

static void set_yank(char *t, int n, int lw)
{
	free(yank);
	yank = t;
	yanklen = n;
	yanklw = lw;
}

/* ---- undo (whole-buffer snapshots) ---- */
static Snap snap_take(void)
{
	Snap s;
	int i;
	s.n = nl;
	s.cy = cy;
	s.cx = cx;
	s.l = xrealloc(NULL, (size_t)nl * sizeof(Line));
	for (i = 0; i < nl; i++) {
		s.l[i].len = L[i].len;
		s.l[i].cap = L[i].len + 1;
		s.l[i].s = xrealloc(NULL, (size_t)s.l[i].cap);
		memcpy(s.l[i].s, L[i].s, (size_t)L[i].len + 1);
	}
	return s;
}

static void snap_free(Snap *s)
{
	int i;
	for (i = 0; i < s->n; i++)
		free(s->l[i].s);
	free(s->l);
	s->l = NULL;
	s->n = 0;
}

static void snap_restore(Snap s)
{
	int i;
	for (i = 0; i < nl; i++)
		free(L[i].s);
	free(L);
	L = s.l;
	nl = capl = s.n;
	cy = s.cy;
	cx = s.cx;
}

static void push_snap(Snap *stack, int *n, Snap s)
{
	if (*n == UNDOMAX) {
		snap_free(&stack[0]);
		memmove(stack, stack + 1, (UNDOMAX - 1) * sizeof *stack);
		(*n)--;
	}
	stack[(*n)++] = s;
}

static void save_undo(void)
{
	push_snap(undo, &nundo, snap_take());
	while (nredo)
		snap_free(&redo[--nredo]);
}

static void undo_clear(void)
{
	while (nundo) snap_free(&undo[--nundo]);
	while (nredo) snap_free(&redo[--nredo]);
}

static void do_undo(void)
{
	if (!nundo) {
		setmsg("Already at oldest change");
		return;
	}
	push_snap(redo, &nredo, snap_take());
	snap_restore(undo[--nundo]);
	dirty = changed = 1;
}

static void do_redo(void)
{
	if (!nredo) {
		setmsg("Already at newest change");
		return;
	}
	push_snap(undo, &nundo, snap_take());
	snap_restore(redo[--nredo]);
	dirty = changed = 1;
}

/* ---- cursor helpers ---- */
static int nextc(int y, int x)
{
	int len = L[y].len;
	if (x >= len)
		return len;
	x++;
	while (x < len && iscont((unsigned char)L[y].s[x]))
		x++;
	return x;
}

static int prevc(int y, int x)
{
	if (x <= 0)
		return 0;
	x--;
	while (x > 0 && iscont((unsigned char)L[y].s[x]))
		x--;
	return x;
}

static int lastc(int y) { return L[y].len ? prevc(y, L[y].len) : 0; }

static int firstnb(int y)
{
	int x = 0;
	while (x < L[y].len && isblank((unsigned char)L[y].s[x]))
		x++;
	return x;
}

static int colfor(int y)
{
	int lc = lastc(y), x = wantx > lc ? lc : wantx;
	while (x > 0 && iscont((unsigned char)L[y].s[x]))
		x--;
	return x;
}

static int charat(int y, int x) { return x < L[y].len ? (unsigned char)L[y].s[x] : '\n'; }

static int fwd(int *y, int *x)
{
	if (*x < L[*y].len) { (*x)++; return 1; }
	if (*y + 1 < nl) { (*y)++; *x = 0; return 1; }
	return 0;
}

static int bwd(int *y, int *x)
{
	if (*x > 0) { (*x)--; return 1; }
	if (*y > 0) { (*y)--; *x = L[*y].len; return 1; }
	return 0;
}

static int cls(int c, int big)
{
	if (c == ' ' || c == '\t' || c == '\n')
		return 0;
	if (big || isalnum(c) || c == '_' || c >= 0x80)
		return 1;
	return 2;
}

static int textrows(void) { return rows - 1; }

static int gutter(void)
{
	int w = 1, n = nl;
	if (!number)
		return 0;
	while (n >= 10) { n /= 10; w++; }
	return imax(w, 3) + 1;
}

static int rxof(int y, int x)
{
	int i, rx = 0;
	for (i = 0; i < x && i < L[y].len; i++) {
		int c = (unsigned char)L[y].s[i];
		if (c == '\t') rx += TABSTOP - rx % TABSTOP;
		else if (c < 32 || c == 127) rx += 2;
		else if (!iscont(c)) rx++;
	}
	return rx;
}

static int cursor_rx(void)
{
	int rx = rxof(cy, cx);
	if (mode == M_NORMAL && cx < L[cy].len && L[cy].s[cx] == '\t')
		rx += TABSTOP - rx % TABSTOP - 1;
	return rx;
}

/* ---- screen ---- */
static void scroll(void)
{
	int maxx, rx, tc, tr = textrows();
	if (cy >= nl) cy = nl - 1;
	if (cy < 0) cy = 0;
	maxx = mode == M_NORMAL ? lastc(cy) : L[cy].len;
	if (cx > maxx) cx = maxx;
	if (cx < 0) cx = 0;
	if (rowoff > nl - 1) rowoff = nl - 1;
	if (rowoff < 0) rowoff = 0;
	if (cy < rowoff) rowoff = cy;
	if (cy >= rowoff + tr) rowoff = cy - tr + 1;
	rx = cursor_rx();
	tc = imax(cols - gutter(), 1);
	if (rx < coloff) coloff = rx;
	if (rx >= coloff + tc) coloff = rx - tc + 1;
}

static void draw_line(Buf *a, int y, int off, int width)
{
	const unsigned char *s = (const unsigned char *)L[y].s;
	int i, k, rx = 0, shown = 0, len = L[y].len;
	for (i = 0; i < len; i++) {
		int c = s[i];
		if (c == '\t') {
			int w = TABSTOP - rx % TABSTOP;
			for (k = 0; k < w; k++, rx++)
				if (rx >= off && rx < off + width)
					ab(a, " ", 1);
			shown = 0;
		} else if (c < 32 || c == 127) {
			char t[2];
			t[0] = '^';
			t[1] = c == 127 ? '?' : (char)(c + '@');
			for (k = 0; k < 2; k++, rx++)
				if (rx >= off && rx < off + width)
					ab(a, &t[k], 1);
			shown = 0;
		} else if (iscont(c)) {
			if (shown)
				ab(a, (const char *)s + i, 1);
		} else {
			shown = rx >= off && rx < off + width;
			if (shown)
				ab(a, (const char *)s + i, 1);
			rx++;
		}
	}
}

static void refresh(void)
{
	Buf a = {0};
	int r, g, tc, crow, ccol, tr = textrows();

	scroll();
	g = gutter();
	tc = imax(cols - g, 1);
	abs_(&a, "\x1b[?25l\x1b[H");
	for (r = 0; r < tr; r++) {
		int y = rowoff + r;
		if (y >= nl) {
			abs_(&a, "\x1b[34m~\x1b[0m");
		} else {
			if (g)
				abf(&a, "\x1b[33m%*d\x1b[0m ", g - 1, y + 1);
			draw_line(&a, y, coloff, tc);
		}
		abs_(&a, "\x1b[K\r\n");
	}

	if (cmdline_disp) {
		int n = (int)strlen(cmdline_disp), w = cols - 1;
		const char *s = cmdline_disp + (n > w ? n - w : 0);
		abs_(&a, s);
		crow = rows;
		ccol = imin(n, w) + 1;
	} else {
		char left[512], right[64];
		int ln, rn, pad;
		if (msg[0])
			snprintf(left, sizeof left, "%s", msg);
		else if (mode == M_INSERT)
			snprintf(left, sizeof left, "-- INSERT --");
		else if (mode == M_REPLACE)
			snprintf(left, sizeof left, "-- REPLACE --");
		else
			left[0] = 0;
		snprintf(right, sizeof right, "%d,%d", cy + 1, cx + 1);
		ln = imin((int)strlen(left), cols - 1);
		rn = (int)strlen(right);
		ab(&a, left, (size_t)ln);
		pad = cols - 1 - ln - rn;
		if (pad >= 2) {
			while (pad-- > 0)
				ab(&a, " ", 1);
			ab(&a, right, (size_t)rn);
		}
		crow = cy - rowoff + 1;
		ccol = cursor_rx() - coloff + g + 1;
	}
	abs_(&a, "\x1b[K");
	abf(&a, "\x1b[%d;%dH\x1b[?25h", crow, ccol);
	wall(STDOUT_FILENO, a.b, a.n);
	free(a.b);
}

/* Read a line on the status line. Returns 0 if cancelled. */
static int prompt(const char *pfx, char *buf, int sz)
{
	char disp[1024];
	int n = 0, c;
	buf[0] = 0;
	for (;;) {
		snprintf(disp, sizeof disp, "%s%s", pfx, buf);
		cmdline_disp = disp;
		if (!replay)
			refresh();
		c = getkey();
		if (c == '\r' || c == '\n') {
			cmdline_disp = NULL;
			return 1;
		}
		if (c == ESC) {
			cmdline_disp = NULL;
			return 0;
		}
		if (c == 127 || c == CTRL('h')) {
			if (n == 0) {
				cmdline_disp = NULL;
				return 0;
			}
			do n--; while (n > 0 && iscont((unsigned char)buf[n]));
			buf[n] = 0;
			continue;
		}
		if (c == CTRL('u')) {
			n = 0;
			buf[0] = 0;
			continue;
		}
		if (c == CTRL('v'))
			c = getkey();
		if (c >= 0 && c < 256 && n < sz - 1 && (c >= 32 || c == '\t')) {
			buf[n++] = (char)c;
			buf[n] = 0;
		}
	}
}

/* ---- file I/O ---- */
static int read_into(const char *fn, int at, long *bytes)
{
	int fd = open(fn, O_RDONLY), cnt = 0;
	char *buf = NULL;
	size_t n = 0, cap = 0, i = 0;
	struct stat st;

	if (fd < 0)
		return -1;
	if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
		close(fd);
		errno = EISDIR;
		return -1;
	}
	for (;;) {
		ssize_t r;
		if (n + 65536 > cap) {
			cap = (cap + 65536) * 2;
			buf = xrealloc(buf, cap);
		}
		r = read(fd, buf + n, cap - n);
		if (r < 0) {
			int e = errno;
			if (e == EINTR)
				continue;
			close(fd);
			free(buf);
			errno = e;
			return -1;
		}
		if (r == 0)
			break;
		n += (size_t)r;
	}
	close(fd);
	while (i < n) {
		char *e = memchr(buf + i, '\n', n - i);
		size_t seg = e ? (size_t)(e - (buf + i)) : n - i;
		ins_line(at + cnt, buf + i, (int)seg);
		cnt++;
		i += seg + 1;
	}
	free(buf);
	*bytes = (long)n;
	return cnt;
}

static void load_file(const char *fn)
{
	long bytes = 0;
	int i, cnt;
	for (i = 0; i < nl; i++)
		free(L[i].s);
	nl = 0;
	undo_clear();
	cnt = read_into(fn, 0, &bytes);
	if (cnt < 0) {
		int e = errno;
		if (nl == 0)
			ins_line(0, "", 0);
		if (e == ENOENT)
			setmsg("\"%s\" [New File]", fn);
		else
			setmsg("\"%s\" %s", fn, strerror(e));
	} else {
		if (nl == 0)
			ins_line(0, "", 0);
		setmsg("\"%s\" %dL, %ldB", fn, cnt, bytes);
	}
	cy = cx = rowoff = coloff = wantx = 0;
	memset(markset, 0, sizeof markset);
	dirty = 0;
}

static int write_file(const char *fn)
{
	Buf b = {0};
	long bytes = 0;
	int i, ok = 1, fd, e = 0;

	fd = open(fn, O_WRONLY | O_CREAT | O_TRUNC, 0666);
	if (fd < 0) {
		setmsg("\"%s\" %s", fn, strerror(errno));
		return 0;
	}
	if (!(nl == 1 && L[0].len == 0)) {
		for (i = 0; i < nl && ok; i++) {
			ab(&b, L[i].s, (size_t)L[i].len);
			ab(&b, "\n", 1);
			if (b.n >= 65536) {
				if (wall(fd, b.b, b.n) < 0) { ok = 0; e = errno; }
				bytes += (long)b.n;
				b.n = 0;
			}
		}
		if (ok && b.n) {
			if (wall(fd, b.b, b.n) < 0) { ok = 0; e = errno; }
			bytes += (long)b.n;
		}
	}
	free(b.b);
	if (close(fd) < 0 && ok) { ok = 0; e = errno; }
	if (!ok) {
		setmsg("\"%s\" write error: %s", fn, strerror(e));
		return 0;
	}
	setmsg("\"%s\" %dL, %ldB written", fn, nl, bytes);
	dirty = 0;
	return 1;
}

/* ---- search ---- */
static int next_match(regex_t *re, int y, int from, int *mstart)
{
	regmatch_t m;
	if (from > L[y].len)
		return 0;
	if (regexec(re, L[y].s + from, 1, &m, from ? REG_NOTBOL : 0) != 0)
		return 0;
	*mstart = from + (int)m.rm_so;
	return 1;
}

static int search(const char *pat, int dir, int *y, int *x)
{
	regex_t re;
	int i, p, from, ly;
	if (regcomp(&re, pat, REG_NEWLINE) != 0) {
		setmsg("Invalid pattern: %s", pat);
		return 0;
	}
	for (i = 0; i <= nl; i++) {
		if (dir > 0) {
			ly = (*y + i) % nl;
			from = 0;
			while (next_match(&re, ly, from, &p)) {
				if (i == 0 && p <= *x) {
					from = p + 1;
					continue;
				}
				if (ly < *y || (ly == *y && i)) setmsg("search hit BOTTOM, continuing at TOP");
				*y = ly;
				*x = p;
				regfree(&re);
				return 1;
			}
		} else {
			int best = -1;
			ly = ((*y - i) % nl + nl) % nl;
			from = 0;
			while (next_match(&re, ly, from, &p)) {
				if (i == 0 && p >= *x)
					break;
				best = p;
				from = p + 1;
			}
			if (best >= 0) {
				if (ly > *y || (ly == *y && i)) setmsg("search hit TOP, continuing at BOTTOM");
				*y = ly;
				*x = best;
				regfree(&re);
				return 1;
			}
		}
	}
	regfree(&re);
	return 0;
}

static int do_search(int dir, int n, int *y, int *x)
{
	int i;
	if (!lastsearch[0]) {
		setmsg("No previous regular expression");
		return 0;
	}
	for (i = 0; i < n; i++) {
		msg[0] = 0;
		if (!search(lastsearch, dir, y, x)) {
			setmsg("Pattern not found: %s", lastsearch);
			return 0;
		}
	}
	if (!msg[0])
		setmsg("%c%s", dir > 0 ? '/' : '?', lastsearch);
	return 1;
}

/* ---- motions ---- */
static void word_fwd(int *y, int *x, int big)
{
	int c = cls(charat(*y, *x), big);
	if (c) {
		while (cls(charat(*y, *x), big) == c)
			if (!fwd(y, x))
				return;
	} else if (!fwd(y, x)) {
		return;
	}
	while (cls(charat(*y, *x), big) == 0) {
		if (L[*y].len == 0)
			return;             /* empty line counts as a word */
		if (!fwd(y, x))
			return;
	}
}

static void word_back(int *y, int *x, int big)
{
	int c;
	if (!bwd(y, x))
		return;
	while (cls(charat(*y, *x), big) == 0 && L[*y].len != 0)
		if (!bwd(y, x))
			return;
	if (L[*y].len == 0)
		return;
	c = cls(charat(*y, *x), big);
	for (;;) {
		int ty = *y, tx = *x;
		if (!bwd(&ty, &tx) || ty != *y || cls(charat(ty, tx), big) != c)
			break;
		*x = tx;
	}
}

static void word_end(int *y, int *x, int big)
{
	int c;
	if (!fwd(y, x))
		return;
	while (cls(charat(*y, *x), big) == 0)
		if (!fwd(y, x))
			return;
	c = cls(charat(*y, *x), big);
	for (;;) {
		int ty = *y, tx = *x;
		if (!fwd(&ty, &tx) || ty != *y || cls(charat(ty, tx), big) != c)
			break;
		*x = tx;
	}
	while (*x > 0 && *x < L[*y].len && iscont((unsigned char)L[*y].s[*x]))
		(*x)--;
}

static int findc(int c, int ch, int n, int y, int *x, int *inc)
{
	const char *s = L[y].s;
	int len = L[y].len, q = *x, i;
	if (c == 'f' || c == 't') {
		for (i = 0; i < n; i++) {
			q++;
			while (q < len && s[q] != (char)ch)
				q++;
			if (q >= len)
				return 0;
		}
		if (c == 't')
			q--;
		*x = q;
		*inc = 1;
	} else {
		for (i = 0; i < n; i++) {
			q--;
			while (q >= 0 && s[q] != (char)ch)
				q--;
			if (q < 0)
				return 0;
		}
		if (c == 'T')
			q++;
		*x = q;
		*inc = 0;
	}
	return 1;
}

static int match_pair(int *y, int *x)
{
	static const char pairs[] = "(){}[]";
	const char *s = L[*y].s, *pp;
	int p = *x, len = L[*y].len, yy, xx, depth = 0, dir, idx;
	char o, m;
	while (p < len && !(s[p] && strchr(pairs, s[p])))
		p++;
	if (p >= len)
		return 0;
	o = s[p];
	pp = strchr(pairs, o);
	idx = (int)(pp - pairs);
	m = pairs[idx ^ 1];
	dir = idx % 2 == 0 ? 1 : -1;
	yy = *y;
	xx = p;
	for (;;) {
		int ch = charat(yy, xx);
		if (ch == (unsigned char)o) {
			depth++;
		} else if (ch == (unsigned char)m && --depth == 0) {
			*y = yy;
			*x = xx;
			return 1;
		}
		if (dir > 0 ? !fwd(&yy, &xx) : !bwd(&yy, &xx))
			return 0;
	}
}

static int is_jump(int c)
{
	return strchr("GgHML/?nN*#%{}'`", c) != NULL && c < 128 && c > 0;
}

/*
 * Apply motion `c` to (*y,*x). count==0 means "no count given".
 * op != 0 when called for an operator. Sets *lw (linewise) and *inc
 * (inclusive). Returns 0 if the motion failed.
 */
static int motion(int c, int count, int op, int *y, int *x, int *lw, int *inc)
{
	int n = count ? count : 1, i, tr = textrows();
	*lw = 0;
	*inc = 0;
	mot_vert = 0;
	mot_dollar = 0;

	switch (c) {
	case 'h': case K_LEFT: case CTRL('h'): case 127:
		if (*x == 0)
			return 0;
		for (i = 0; i < n && *x > 0; i++)
			*x = prevc(*y, *x);
		return 1;
	case 'l': case K_RIGHT: case ' ': {
		int lim = op ? L[*y].len : lastc(*y);
		if (*x >= lim)
			return 0;
		for (i = 0; i < n && *x < lim; i++)
			*x = nextc(*y, *x);
		return 1;
	}
	case 'j': case K_DOWN: case CTRL('j'): case CTRL('n'):
		if (*y + 1 >= nl)
			return 0;
		*y = imin(*y + n, nl - 1);
		*x = colfor(*y);
		*lw = 1;
		mot_vert = 1;
		return 1;
	case 'k': case K_UP: case CTRL('p'):
		if (*y == 0)
			return 0;
		*y = imax(*y - n, 0);
		*x = colfor(*y);
		*lw = 1;
		mot_vert = 1;
		return 1;
	case '+': case '\r':
		if (*y + 1 >= nl)
			return 0;
		*y = imin(*y + n, nl - 1);
		*x = firstnb(*y);
		*lw = 1;
		return 1;
	case '-':
		if (*y == 0)
			return 0;
		*y = imax(*y - n, 0);
		*x = firstnb(*y);
		*lw = 1;
		return 1;
	case '_':
		*y = imin(*y + n - 1, nl - 1);
		*x = firstnb(*y);
		*lw = 1;
		return 1;
	case '0': case K_HOME:
		*x = 0;
		return 1;
	case '^':
		*x = firstnb(*y);
		return 1;
	case '$': case K_END:
		*y = imin(*y + n - 1, nl - 1);
		*x = op ? L[*y].len : lastc(*y);
		mot_dollar = 1;
		return 1;
	case '|':
		*x = imin(n - 1, L[*y].len);
		while (*x > 0 && *x < L[*y].len && iscont((unsigned char)L[*y].s[*x]))
			(*x)--;
		return 1;
	case 'w': case 'W':
		for (i = 0; i < n; i++)
			word_fwd(y, x, c == 'W');
		return 1;
	case 'b': case 'B':
		for (i = 0; i < n; i++)
			word_back(y, x, c == 'B');
		return 1;
	case 'e': case 'E':
		for (i = 0; i < n; i++)
			word_end(y, x, c == 'E');
		*inc = 1;
		return 1;
	case 'G':
		*y = count ? imin(imax(n - 1, 0), nl - 1) : nl - 1;
		*x = firstnb(*y);
		*lw = 1;
		return 1;
	case 'g': {
		int ch = getkey();
		if (ch == 'g') {
			*y = count ? imin(imax(n - 1, 0), nl - 1) : 0;
			*x = firstnb(*y);
			*lw = 1;
			return 1;
		}
		if (ch == '_') {
			*y = imin(*y + n - 1, nl - 1);
			*x = L[*y].len;
			while (*x > 0 && isblank((unsigned char)L[*y].s[*x - 1]))
				(*x)--;
			*x = *x ? prevc(*y, *x) : 0;
			*inc = 1;
			return 1;
		}
		return 0;
	}
	case 'H':
		*y = imin(rowoff + n - 1, imin(nl - 1, rowoff + tr - 1));
		*x = firstnb(*y);
		*lw = 1;
		return 1;
	case 'L': {
		int bot = imin(nl - 1, rowoff + tr - 1);
		*y = imax(bot - (n - 1), rowoff);
		*x = firstnb(*y);
		*lw = 1;
		return 1;
	}
	case 'M': {
		int bot = imin(nl - 1, rowoff + tr - 1);
		*y = rowoff + (bot - rowoff) / 2;
		*x = firstnb(*y);
		*lw = 1;
		return 1;
	}
	case 'f': case 'F': case 't': case 'T': {
		int ch = getkey();
		if (ch == ESC || ch >= 256)
			return 0;
		lastf = c;
		lastfc = ch;
		return findc(c, ch, n, *y, x, inc);
	}
	case ';': case ',': {
		int cmd = lastf;
		if (!cmd)
			return 0;
		if (c == ',')
			cmd = cmd == 'f' ? 'F' : cmd == 'F' ? 'f' : cmd == 't' ? 'T' : 't';
		return findc(cmd, lastfc, n, *y, x, inc);
	}
	case '%':
		*inc = 1;
		return match_pair(y, x);
	case '}': {
		int yy = *y;
		for (i = 0; i < n; i++) {
			while (yy < nl - 1 && L[yy].len == 0) yy++;
			while (yy < nl - 1 && L[yy].len != 0) yy++;
		}
		*y = yy;
		*x = L[yy].len == 0 ? 0 : op ? L[yy].len : lastc(yy);
		return 1;
	}
	case '{': {
		int yy = *y;
		for (i = 0; i < n; i++) {
			while (yy > 0 && L[yy].len == 0) yy--;
			while (yy > 0 && L[yy].len != 0) yy--;
		}
		*y = yy;
		*x = 0;
		return 1;
	}
	case '/': case '?': {
		char buf[256];
		if (!prompt(c == '/' ? "/" : "?", buf, sizeof buf))
			return 0;
		if (buf[0])
			snprintf(lastsearch, sizeof lastsearch, "%s", buf);
		lastdir = c == '/' ? 1 : -1;
		return do_search(lastdir, n, y, x);
	}
	case 'n': case 'N':
		return do_search(c == 'n' ? lastdir : -lastdir, n, y, x);
	case '*': case '#': {
		const char *s = L[*y].s;
		int st = *x, en, k = 0, len = L[*y].len;
		while (st < len && cls((unsigned char)s[st], 0) != 1)
			st++;
		if (st >= len) {
			setmsg("No identifier under cursor");
			return 0;
		}
		while (st > 0 && cls((unsigned char)s[st - 1], 0) == 1)
			st--;
		en = st;
		while (en < len && cls((unsigned char)s[en], 0) == 1)
			en++;
		for (i = st; i < en && k < (int)sizeof lastsearch - 3; i++) {
			if (strchr(".[]*^$\\", s[i]))
				lastsearch[k++] = '\\';
			lastsearch[k++] = s[i];
		}
		lastsearch[k] = 0;
		lastdir = c == '*' ? 1 : -1;
		*x = st;
		return do_search(lastdir, n, y, x);
	}
	case '\'': case '`': {
		int ch = getkey(), m;
		if (ch == '\'' || ch == '`')
			m = 26;
		else if (ch >= 'a' && ch <= 'z')
			m = ch - 'a';
		else
			return 0;
		if (!markset[m]) {
			setmsg("Mark not set");
			return 0;
		}
		*y = imin(marky[m], nl - 1);
		if (c == '`') {
			*x = imin(markx[m], L[*y].len);
		} else {
			*x = firstnb(*y);
			*lw = 1;
		}
		return 1;
	}
	}
	return 0;
}

/* ---- operators ---- */
static void shift_lines(int y1, int y2, int dir)
{
	int y, k;
	save_undo();
	for (y = y1; y <= y2; y++) {
		if (!L[y].len)
			continue;
		if (dir > 0) {
			ins_bytes(y, 0, "\t", 1);
		} else if (L[y].s[0] == '\t') {
			del_bytes(y, 0, 1);
		} else {
			for (k = 0; k < TABSTOP && k < L[y].len && L[y].s[k] == ' '; k++)
				;
			del_bytes(y, 0, k);
		}
	}
	cy = y1;
	cx = firstnb(cy);
}

static void apply_op(int op, int y1, int x1, int y2, int x2, int lw, int inc)
{
	char *t;
	int n, i;

	if (y2 < y1 || (y2 == y1 && x2 < x1)) {
		int ty = y1, tx = x1;
		y1 = y2; x1 = x2; y2 = ty; x2 = tx;
	}
	/* exclusive motion ending at column 0 of a later line */
	if (!lw && !inc && y2 > y1 && x2 == 0) {
		y2--;
		x2 = L[y2].len;
		if (x1 <= firstnb(y1))
			lw = 1;
	}
	if (op == '<' || op == '>') {
		shift_lines(y1, y2, op == '>' ? 1 : -1);
		return;
	}
	if (lw) {
		t = get_lines(y1, y2, &n);
		if (op == 'y') {
			set_yank(t, n, 1);
			if (y2 - y1 + 1 > 2)
				setmsg("%d lines yanked", y2 - y1 + 1);
			cy = y1;
			return;
		}
		save_undo();
		set_yank(t, n, 1);
		if (op == 'd') {
			for (i = y1; i <= y2; i++)
				del_line(y1);
			cy = imin(y1, nl - 1);
			cx = firstnb(cy);
			if (y2 - y1 + 1 > 2)
				setmsg("%d fewer lines", y2 - y1 + 1);
		} else { /* c */
			for (i = y1 + 1; i <= y2; i++)
				del_line(y1 + 1);
			L[y1].len = 0;
			L[y1].s[0] = 0;
			dirty = changed = 1;
			cy = y1;
			cx = 0;
			mode = M_INSERT;
		}
		return;
	}
	if (inc)
		x2 = x2 < L[y2].len ? nextc(y2, x2) : L[y2].len;
	if (x1 > L[y1].len)
		x1 = L[y1].len;
	t = get_text(y1, x1, y2, x2, &n);
	if (op == 'y') {
		set_yank(t, n, 0);
		cy = y1;
		cx = x1;
		return;
	}
	save_undo();
	set_yank(t, n, 0);
	del_text(y1, x1, y2, x2);
	cy = y1;
	cx = x1;
	if (op == 'c')
		mode = M_INSERT;
}

static void do_operator(int op, int count1)
{
	int c = getkey(), count2 = 0, count, y = cy, x = cx, lw = 0, inc = 0, i;

	while ((c >= '1' && c <= '9') || (count2 && c == '0')) {
		count2 = count2 * 10 + (c - '0');
		c = getkey();
	}
	if (c == ESC)
		return;
	count = (count1 ? count1 : 1) * (count2 ? count2 : 1);

	if (c == op) {                                   /* dd cc yy << >> */
		if (cy + count - 1 >= nl && count > 1 && cy == nl - 1)
			return;
		y = imin(cy + count - 1, nl - 1);
		apply_op(op, cy, 0, y, 0, 1, 0);
		return;
	}
	if (op == 'c' && (c == 'w' || c == 'W') && cls(charat(cy, cx), 0) != 0) {
		/* cw behaves like ce, but doesn't jump past a one-char word end */
		int big = c == 'W';
		for (i = 0; i < count; i++) {
			int ty = y, tx = x;
			if (i == 0 && (!fwd(&ty, &tx) || ty != y ||
			    cls(charat(ty, tx), big) != cls(charat(y, x), big)))
				continue;
			word_end(&y, &x, big);
		}
		apply_op(op, cy, cx, y, x, 0, 1);
		return;
	}
	if (!motion(c, (count1 || count2) ? count : 0, op, &y, &x, &lw, &inc))
		return;
	if ((c == 'w' || c == 'W') && y > cy) {
		/* the last word moved over was at end of line: stop there */
		int k, blank = 1;
		for (k = 0; k < x && k < L[y].len; k++)
			if (!isblank((unsigned char)L[y].s[k]))
				blank = 0;
		if (blank) {
			y--;
			x = L[y].len;
		}
	}
	apply_op(op, cy, cx, y, x, lw, inc);
}

static void put(int c, int n)
{
	int k, i;
	if (!yank) {
		setmsg("Nothing in register");
		return;
	}
	save_undo();
	if (yanklw) {
		int at = c == 'p' ? cy + 1 : cy, y = at;
		for (k = 0; k < n; k++) {
			for (i = 0; i < yanklen;) {
				const char *e = memchr(yank + i, '\n', (size_t)(yanklen - i));
				int seg = e ? (int)(e - (yank + i)) : yanklen - i;
				ins_line(y++, yank + i, seg);
				i += seg + 1;
			}
		}
		cy = at;
		cx = firstnb(cy);
	} else {
		int y = cy, x = cx, sy, sx;
		if (c == 'p' && L[cy].len)
			x = nextc(cy, cx);
		sy = y;
		sx = x;
		for (k = 0; k < n; k++)
			ins_text(&y, &x, yank, yanklen);
		if (memchr(yank, '\n', (size_t)yanklen)) {
			cy = sy;
			cx = sx;
		} else {
			cy = y;
			cx = x > 0 ? prevc(y, x) : 0;
		}
	}
}

static void join(int n)
{
	int i;
	if (n < 2)
		n = 2;
	if (cy + 1 >= nl)
		return;
	save_undo();
	for (i = 1; i < n && cy + 1 < nl; i++) {
		int fb = firstnb(cy + 1), alen = L[cy].len, sp = 0;
		if (alen > 0 && fb < L[cy + 1].len && L[cy + 1].s[fb] != ')' &&
		    !isblank((unsigned char)L[cy].s[alen - 1]))
			sp = 1;
		if (sp)
			ins_bytes(cy, alen, " ", 1);
		cx = L[cy].len - (sp ? 1 : 0);
		ins_bytes(cy, L[cy].len, L[cy + 1].s + fb, L[cy + 1].len - fb);
		del_line(cy + 1);
	}
}

/* ---- ex commands ---- */
static int parse_addr(char **pp, int *out)
{
	char *s = *pp;
	int base;
	if (*s == '.') {
		base = cy;
		s++;
	} else if (*s == '$') {
		base = nl - 1;
		s++;
	} else if (isdigit((unsigned char)*s)) {
		base = (int)strtol(s, &s, 10) - 1;
	} else if (*s == '\'' && s[1] >= 'a' && s[1] <= 'z') {
		if (!markset[s[1] - 'a'])
			return 0;
		base = marky[s[1] - 'a'];
		s += 2;
	} else if (*s == '+' || *s == '-') {
		base = cy;
	} else {
		return 0;
	}
	while (*s == '+' || *s == '-') {
		int sign = *s == '+' ? 1 : -1, k = 1;
		s++;
		if (isdigit((unsigned char)*s))
			k = (int)strtol(s, &s, 10);
		base += sign * k;
	}
	*out = base;
	*pp = s;
	return 1;
}

static const char *parse_part(const char *p, char d, char *out, size_t sz)
{
	size_t n = 0;
	while (*p && *p != d) {
		if (*p == '\\' && p[1] == d) {
			p++;
		} else if (*p == '\\' && p[1]) {
			if (n + 1 < sz) out[n++] = *p;
			p++;
		}
		if (n + 1 < sz) out[n++] = *p;
		p++;
	}
	out[n] = 0;
	if (*p == d)
		p++;
	return p;
}

static void substitute(int a1, int a2, const char *p)
{
	static char lpat[256], lrep[256];
	static int lg, have;
	char pat[256], rep[256];
	int g = 0, y, count = 0, lasty = -1, undone = 0;
	regex_t re;

	if (!*p) {
		if (!have) {
			setmsg("No previous substitute");
			return;
		}
		strcpy(pat, lpat);
		strcpy(rep, lrep);
		g = lg;
	} else {
		char d = *p++;
		if (isalnum((unsigned char)d) || d == '\\' || d == ' ') {
			setmsg("Invalid delimiter");
			return;
		}
		p = parse_part(p, d, pat, sizeof pat);
		p = parse_part(p, d, rep, sizeof rep);
		for (; *p; p++)
			if (*p == 'g')
				g = 1;
		if (!pat[0]) {
			if (!lastsearch[0]) {
				setmsg("No previous regular expression");
				return;
			}
			strcpy(pat, lastsearch);
		} else {
			strcpy(lastsearch, pat);
		}
		strcpy(lpat, pat);
		strcpy(lrep, rep);
		lg = g;
		have = 1;
	}
	if (regcomp(&re, pat, REG_NEWLINE) != 0) {
		setmsg("Invalid pattern: %s", pat);
		return;
	}
	for (y = a1; y <= a2; y++) {
		Buf out = {0};
		const char *s = L[y].s;
		int len = L[y].len, pos = 0, did = 0;
		while (pos <= len) {
			regmatch_t m[10];
			const char *r;
			int so, eo;
			if (regexec(&re, s + pos, 10, m, pos ? REG_NOTBOL : 0) != 0)
				break;
			so = pos + (int)m[0].rm_so;
			eo = pos + (int)m[0].rm_eo;
			ab(&out, s + pos, (size_t)(so - pos));
			for (r = rep; *r; r++) {
				if (*r == '&') {
					ab(&out, s + so, (size_t)(eo - so));
				} else if (*r == '\\' && r[1]) {
					r++;
					if (*r >= '0' && *r <= '9') {
						int gi = *r - '0';
						if (m[gi].rm_so >= 0)
							ab(&out, s + pos + m[gi].rm_so,
							   (size_t)(m[gi].rm_eo - m[gi].rm_so));
					} else if (*r == 't') {
						ab(&out, "\t", 1);
					} else {
						ab(&out, r, 1);
					}
				} else {
					ab(&out, r, 1);
				}
			}
			did = 1;
			count++;
			if (eo == so) {             /* empty match: step over a char */
				if (so < len)
					ab(&out, s + so, 1);
				pos = so + 1;
			} else {
				pos = eo;
			}
			if (!g)
				break;
		}
		if (did) {
			if (pos < len)
				ab(&out, s + pos, (size_t)(len - pos));
			if (!out.b)
				ab(&out, "", 0);
			if (!undone) {
				save_undo();
				undone = 1;
			}
			lset(&L[y], out.b, (int)out.n);
			dirty = changed = 1;
			lasty = y;
		}
		free(out.b);
	}
	regfree(&re);
	if (!count) {
		setmsg("Pattern not found: %s", pat);
		return;
	}
	cy = lasty;
	cx = firstnb(cy);
	if (count > 1)
		setmsg("%d substitutions", count);
}

static void file_info(void)
{
	setmsg("\"%s\"%s %d line%s --%d%%--", fname[0] ? fname : "[No Name]",
	       dirty ? " [Modified]" : "", nl, nl == 1 ? "" : "s",
	       (cy + 1) * 100 / nl);
}

static void ex(char *cmd)
{
	char *p = cmd, *arg, name[16];
	int a1 = cy, a2 = cy, naddr = 0, k = 0, bang = 0;
	size_t al;

	while (*p == ':' || *p == ' ')
		p++;
	if (*p == '%') {
		a1 = 0;
		a2 = nl - 1;
		naddr = 2;
		p++;
	} else if (parse_addr(&p, &a1)) {
		naddr = 1;
		a2 = a1;
		if (*p == ',' || *p == ';') {
			p++;
			if (parse_addr(&p, &a2))
				naddr = 2;
		}
	}
	a1 = imax(0, imin(a1, nl - 1));
	a2 = imax(0, imin(a2, nl - 1));
	if (a1 > a2) {
		int t = a1;
		a1 = a2;
		a2 = t;
	}
	while (*p == ' ')
		p++;
	if (!*p) {
		if (naddr) {
			marky[26] = cy; markx[26] = cx; markset[26] = 1;
			cy = a2;
			cx = firstnb(cy);
		}
		return;
	}
	if (isalpha((unsigned char)*p))
		while (isalpha((unsigned char)*p) && k < 15)
			name[k++] = *p++;
	else
		name[k++] = *p++;
	name[k] = 0;
	if (*p == '!') {
		bang = 1;
		p++;
	}
	while (*p == ' ')
		p++;
	arg = p;

#define IS(s) (strcmp(name, (s)) == 0)
	if (IS("s") || IS("substitute") || IS("&")) {
		substitute(a1, a2, IS("&") ? "" : arg);
		return;
	}
	al = strlen(arg);
	while (al && arg[al - 1] == ' ')
		arg[--al] = 0;

	if (IS("w") || IS("write") || IS("wq") || IS("x") || IS("xit") || IS("exit")) {
		int quit = !(IS("w") || IS("write"));
		const char *fn = *arg ? arg : fname;
		if ((IS("x") || IS("xit") || IS("exit")) && !dirty && !*arg)
			exit(0);
		if (!*fn) {
			setmsg("No file name");
			return;
		}
		if (!fname[0])
			snprintf(fname, sizeof fname, "%s", arg);
		if (write_file(fn) && quit)
			exit(0);
		return;
	}
	if (IS("q") || IS("quit")) {
		if (dirty && !bang) {
			setmsg("No write since last change (add ! to override)");
			return;
		}
		exit(0);
	}
	if (IS("e") || IS("edit")) {
		if (dirty && !bang) {
			setmsg("No write since last change (add ! to override)");
			return;
		}
		if (*arg)
			snprintf(fname, sizeof fname, "%s", arg);
		if (!fname[0]) {
			setmsg("No file name");
			return;
		}
		load_file(fname);
		return;
	}
	if (IS("r") || IS("read")) {
		long b = 0;
		int at = (naddr ? a2 : cy) + 1, cnt;
		if (!*arg) {
			setmsg("No file name");
			return;
		}
		save_undo();
		cnt = read_into(arg, at, &b);
		if (cnt < 0) {
			setmsg("\"%s\" %s", arg, strerror(errno));
		} else {
			setmsg("\"%s\" %dL, %ldB", arg, cnt, b);
			if (cnt > 0) {
				cy = at;
				cx = firstnb(cy);
			}
		}
		return;
	}
	if (IS("d") || IS("delete")) {
		apply_op('d', a1, 0, a2, 0, 1, 0);
		return;
	}
	if (IS("y") || IS("yank")) {
		apply_op('y', a1, 0, a2, 0, 1, 0);
		return;
	}
	if (IS("j") || IS("join")) {
		cy = a1;
		join(naddr == 2 ? a2 - a1 + 1 : 2);
		return;
	}
	if (IS(">") || IS("<")) {
		shift_lines(a1, a2, IS(">") ? 1 : -1);
		return;
	}
	if (IS("f") || IS("file")) {
		if (*arg)
			snprintf(fname, sizeof fname, "%s", arg);
		file_info();
		return;
	}
	if (IS("se") || IS("set")) {
		if (!strcmp(arg, "nu") || !strcmp(arg, "number"))
			number = 1;
		else if (!strcmp(arg, "nonu") || !strcmp(arg, "nonumber"))
			number = 0;
		else
			setmsg("Unknown option: %s", arg);
		return;
	}
	setmsg("Not an editor command: %s", name);
#undef IS
}

/* ---- insert mode ---- */
static void insert_key(int c)
{
	int literal = 0;
	switch (c) {
	case ESC:
		mode = M_NORMAL;
		if (cx > 0)
			cx = prevc(cy, cx);
		wantx = cx;
		return;
	case '\r': case '\n':
		split_line(cy, cx);
		cy++;
		cx = 0;
		return;
	case 127: case CTRL('h'):
		if (cx > 0) {
			int p = prevc(cy, cx);
			if (mode == M_INSERT)
				del_bytes(cy, p, cx - p);
			cx = p;
		} else if (cy > 0 && mode == M_INSERT) {
			int px = L[cy - 1].len;
			ins_bytes(cy - 1, px, L[cy].s, L[cy].len);
			del_line(cy);
			cy--;
			cx = px;
		} else if (cy > 0) {
			cy--;
			cx = L[cy].len;
		}
		return;
	case K_DEL:
		if (cx < L[cy].len) {
			del_bytes(cy, cx, nextc(cy, cx) - cx);
		} else if (cy + 1 < nl) {
			ins_bytes(cy, cx, L[cy + 1].s, L[cy + 1].len);
			del_line(cy + 1);
		}
		return;
	case CTRL('w'): {
		int p = cx;
		while (p > 0 && isblank((unsigned char)L[cy].s[p - 1])) p--;
		if (p > 0 && cls((unsigned char)L[cy].s[p - 1], 0) == 2)
			while (p > 0 && cls((unsigned char)L[cy].s[p - 1], 0) == 2) p--;
		else
			while (p > 0 && cls((unsigned char)L[cy].s[p - 1], 0) == 1) p--;
		del_bytes(cy, p, cx - p);
		cx = p;
		return;
	}
	case CTRL('u'):
		del_bytes(cy, 0, cx);
		cx = 0;
		return;
	case K_LEFT:
		cx = prevc(cy, cx);
		wantx = cx;
		return;
	case K_RIGHT:
		cx = nextc(cy, cx);
		wantx = cx;
		return;
	case K_UP: case K_DOWN:
		if (c == K_UP ? cy > 0 : cy + 1 < nl) {
			cy += c == K_UP ? -1 : 1;
			cx = imin(wantx, L[cy].len);
			while (cx > 0 && cx < L[cy].len && iscont((unsigned char)L[cy].s[cx]))
				cx--;
		}
		return;
	case K_HOME:
		cx = 0;
		return;
	case K_END:
		cx = L[cy].len;
		return;
	case K_PGUP: case K_PGDN:
		return;
	case CTRL('v'):
		c = getkey();
		literal = 1;
		break;
	}
	if (c < 0 || c >= 256)
		return;
	if (c < 32 && c != '\t' && !literal)
		return;
	{
		char ch = (char)c;
		if (mode == M_REPLACE && cx < L[cy].len && !iscont(c))
			del_bytes(cy, cx, nextc(cy, cx) - cx);
		ins_bytes(cy, cx, &ch, 1);
		cx++;
	}
}

/* ---- normal mode ---- */
static void normal_cmd(void)
{
	int count = 0, c = getkey(), n, i, y = cy, x = cx, lw, inc;

	while ((c >= '1' && c <= '9') || (count && c == '0')) {
		count = count * 10 + (c - '0');
		c = getkey();
	}
	n = count ? count : 1;

	switch (c) {
	case ESC:
		return;
	case ':': {
		char buf[512];
		nodot = 1;
		if (prompt(":", buf, sizeof buf))
			ex(buf);
		return;
	}
	case 'i':
		save_undo();
		mode = M_INSERT;
		return;
	case 'a':
		save_undo();
		cx = nextc(cy, cx);
		mode = M_INSERT;
		return;
	case 'I':
		save_undo();
		cx = firstnb(cy);
		mode = M_INSERT;
		return;
	case 'A':
		save_undo();
		cx = L[cy].len;
		mode = M_INSERT;
		return;
	case 'o':
		save_undo();
		ins_line(cy + 1, "", 0);
		cy++;
		cx = 0;
		mode = M_INSERT;
		return;
	case 'O':
		save_undo();
		ins_line(cy, "", 0);
		cx = 0;
		mode = M_INSERT;
		return;
	case 'R':
		save_undo();
		mode = M_REPLACE;
		return;
	case 'x': case K_DEL: {
		int e = cx;
		if (!L[cy].len)
			return;
		for (i = 0; i < n && e < L[cy].len; i++)
			e = nextc(cy, e);
		apply_op('d', cy, cx, cy, e, 0, 0);
		return;
	}
	case 'X': {
		int s = cx;
		if (cx == 0)
			return;
		for (i = 0; i < n && s > 0; i++)
			s = prevc(cy, s);
		apply_op('d', cy, s, cy, cx, 0, 0);
		return;
	}
	case 's': {
		int e = cx;
		if (!L[cy].len) {
			save_undo();
			mode = M_INSERT;
			return;
		}
		for (i = 0; i < n && e < L[cy].len; i++)
			e = nextc(cy, e);
		apply_op('c', cy, cx, cy, e, 0, 0);
		return;
	}
	case 'S':
		apply_op('c', cy, 0, imin(cy + n - 1, nl - 1), 0, 1, 0);
		return;
	case 'C': case 'D': {
		int y2 = imin(cy + n - 1, nl - 1);
		if (c == 'C' && !L[cy].len && y2 == cy) {
			save_undo();
			mode = M_INSERT;
			return;
		}
		apply_op(c == 'C' ? 'c' : 'd', cy, cx, y2, L[y2].len, 0, 1);
		return;
	}
	case 'Y':
		apply_op('y', cy, 0, imin(cy + n - 1, nl - 1), 0, 1, 0);
		return;
	case 'd': case 'c': case 'y': case '<': case '>':
		do_operator(c, count);
		return;
	case 'p': case 'P':
		put(c, n);
		return;
	case 'J':
		join(n);
		return;
	case 'r': {
		int ch = getkey(), e = cx;
		if (ch == ESC || ch >= 256 || !L[cy].len)
			return;
		for (i = 0; i < n; i++) {
			if (e >= L[cy].len)
				return;
			e = nextc(cy, e);
		}
		save_undo();
		del_bytes(cy, cx, e - cx);
		if (ch == '\r' || ch == '\n') {
			split_line(cy, cx);
			cy++;
			cx = 0;
		} else {
			char b = (char)ch;
			for (i = 0; i < n; i++)
				ins_bytes(cy, cx + i, &b, 1);
			cx += n - 1;
		}
		return;
	}
	case '~':
		if (!L[cy].len)
			return;
		save_undo();
		for (i = 0; i < n && cx < L[cy].len; i++) {
			unsigned char ch = (unsigned char)L[cy].s[cx];
			if (islower(ch))
				L[cy].s[cx] = (char)toupper(ch);
			else if (isupper(ch))
				L[cy].s[cx] = (char)tolower(ch);
			cx = nextc(cy, cx);
		}
		dirty = changed = 1;
		return;
	case 'u':
		nodot = 1;
		do_undo();
		return;
	case CTRL('r'):
		nodot = 1;
		do_redo();
		return;
	case '.': {
		static int buf[RECMAX];
		int len = dotlen, k;
		nodot = 1;
		if (!len || replay)
			return;
		memcpy(buf, dot, (size_t)len * sizeof *buf);
		for (k = 0; k < n; k++) {
			replay = buf;
			replaylen = len;
			replaypos = 0;
			do {
				normal_cmd();
				while (mode != M_NORMAL)
					insert_key(getkey());
			} while (replaypos < replaylen);
			replay = NULL;
		}
		return;
	}
	case 'Z': {
		int ch = getkey();
		char b[4];
		if (ch == 'Z') {
			strcpy(b, "x");
			ex(b);
		} else if (ch == 'Q') {
			strcpy(b, "q!");
			ex(b);
		}
		return;
	}
	case 'm': {
		int ch = getkey();
		if (ch >= 'a' && ch <= 'z') {
			marky[ch - 'a'] = cy;
			markx[ch - 'a'] = cx;
			markset[ch - 'a'] = 1;
		}
		return;
	}
	case CTRL('g'):
		file_info();
		return;
	case CTRL('l'):
		wall(STDOUT_FILENO, "\x1b[2J", 4);
		return;
	case CTRL('z'):
		suspend();
		return;
	case CTRL('f'): case K_PGDN: {
		int tr = textrows();
		rowoff = imin(rowoff + n * imax(tr - 2, 1), nl - 1);
		if (cy < rowoff)
			cy = rowoff;
		cx = firstnb(cy);
		return;
	}
	case CTRL('b'): case K_PGUP: {
		int tr = textrows();
		rowoff = imax(rowoff - n * imax(tr - 2, 1), 0);
		if (cy >= rowoff + tr)
			cy = rowoff + tr - 1;
		cx = firstnb(cy);
		return;
	}
	case CTRL('d'): case CTRL('u'): {
		int h = imax(textrows() / 2, 1) * (count ? count : 1);
		if (c == CTRL('d')) {
			if (cy == nl - 1)
				return;
			rowoff = imin(rowoff + h, imax(nl - textrows(), 0));
			cy = imin(cy + h, nl - 1);
		} else {
			if (cy == 0)
				return;
			rowoff = imax(rowoff - h, 0);
			cy = imax(cy - h, 0);
		}
		cx = firstnb(cy);
		return;
	}
	case CTRL('e'):
		rowoff = imin(rowoff + n, nl - 1);
		if (cy < rowoff) {
			cy = rowoff;
			cx = colfor(cy);
		}
		return;
	case CTRL('y'):
		rowoff = imax(rowoff - n, 0);
		if (cy >= rowoff + textrows()) {
			cy = rowoff + textrows() - 1;
			cx = colfor(cy);
		}
		return;
	case 'z': {
		int ch = getkey(), tr = textrows();
		if (count)
			cy = imin(count - 1, nl - 1);
		if (ch == '\r' || ch == 't')
			rowoff = cy;
		else if (ch == '.' || ch == 'z')
			rowoff = imax(cy - tr / 2, 0);
		else if (ch == '-' || ch == 'b')
			rowoff = imax(cy - tr + 1, 0);
		if (ch == '\r' || ch == '.' || ch == '-')
			cx = firstnb(cy);
		return;
	}
	default: {
		int oy = cy, ox = cx;
		if (!motion(c, count, 0, &y, &x, &lw, &inc))
			return;
		if (c < 128 && is_jump(c)) {
			marky[26] = oy;
			markx[26] = ox;
			markset[26] = 1;
		}
		cy = y;
		cx = x;
		if (mot_dollar)
			wantx = INT_MAX;
		else if (!mot_vert)
			wantx = cx;
		return;
	}
	}
}

static void finish_cmd(void)
{
	recording = 0;
	if (changed && !nodot && reclen > 0) {
		memcpy(dot, rec, (size_t)reclen * sizeof *rec);
		dotlen = reclen;
	}
	if (!changed)
		while (nundo > undo_mark)
			snap_free(&undo[--nundo]);
}

int main(int argc, char **argv)
{
	struct sigaction sa;
	int i, gotoline = 0; /* 0 = none, -1 = last line */
	const char *file = NULL;

	for (i = 1; i < argc; i++) {
		if (argv[i][0] == '+')
			gotoline = argv[i][1] ? atoi(argv[i] + 1) : -1;
		else if (!file)
			file = argv[i];
	}
	if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
		fputs("vi: standard input and output must be a terminal\n", stderr);
		return 1;
	}

	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_winch;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;               /* no SA_RESTART: let read() see EINTR */
	sigaction(SIGWINCH, &sa, NULL);

	getsize();
	term_raw();
	atexit(term_restore);

	if (file) {
		snprintf(fname, sizeof fname, "%s", file);
		load_file(fname);
	} else {
		ins_line(0, "", 0);
		dirty = 0;
	}
	if (gotoline) {
		cy = gotoline < 0 ? nl - 1 : imin(gotoline - 1, nl - 1);
		cx = firstnb(cy);
	}
	changed = 0;

	for (;;) {
		refresh();
		msg[0] = 0;
		if (mode != M_NORMAL) {
			insert_key(getkey());
			if (mode == M_NORMAL)
				finish_cmd();
			continue;
		}
		reclen = 0;
		recording = 1;
		changed = 0;
		nodot = 0;
		undo_mark = nundo;
		normal_cmd();
		if (mode == M_NORMAL)
			finish_cmd();
	}
}
