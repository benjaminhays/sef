/* See LICENSE file for copyright and license details. */
#include <ctype.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <curl/curl.h>

#include "config.h"

#define LEN(a)   (sizeof(a) / sizeof((a)[0]))
#define MAXDEPTH 8

typedef struct {
	int pos[MAXDEPTH]; /* address, e.g. { chapter, verse } */
	char *s;
} Seg;

typedef struct {
	char *buf;   /* raw reply; every string below points into it */
	size_t len;
	Seg *seg;
	size_t nseg;
	char *ref, *title, *license;
	int start[MAXDEPTH], nstart;
	int depth;   /* levels in a full address */
	int from;    /* first level worth printing */
	int daf;     /* level 0 is a Talmud page: 2a, 2b, 3a... */
} Text;

static CURL *curl;
static int nflag; /* strip vowels and cantillation */

static void
die(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	exit(1);
}

static void *
erealloc(void *p, size_t n)
{
	if (!(p = realloc(p, n)))
		die("sef: out of memory");
	return p;
}

/*
 * JSON, without building a tree: values are pointers into the reply.
 * The buffer is NUL-terminated and nothing here steps past the NUL.
 */
static char *
ws(char *s)
{
	while (*s && strchr(" \t\r\n,:", *s))
		s++;
	return s;
}

/* step over the value at s, return the start of the next one */
static char *
skip(char *s)
{
	int depth = 0;

	do {
		if (*s == '"') {
			for (s++; *s && *s != '"'; s++)
				if (*s == '\\' && s[1])
					s++;
			if (*s)
				s++;
		} else if (*s == '[' || *s == '{') {
			depth++;
			s++;
		} else if (*s == ']' || *s == '}') {
			depth--;
			s++;
		} else {
			s += strcspn(s, "\"[]{},: \t\r\n");
		}
		s = ws(s);
	} while (*s && depth > 0);
	return s;
}

/* value of key in the object at s; the first value if key is NULL */
static char *
get(char *s, const char *key)
{
	size_t n = key ? strlen(key) : 0;
	char *k;

	if (!s || *s != '{')
		return NULL;
	for (s = ws(s + 1); *s == '"'; s = skip(s)) {
		k = s + 1;
		s = skip(s);
		if (!key || (!strncmp(k, key, n) && k[n] == '"'))
			return *s ? s : NULL;
	}
	return NULL;
}

static unsigned long
hex4(const char *s)
{
	char b[5] = "";
	int i;

	for (i = 0; i < 4 && isxdigit((unsigned char)s[i]); i++)
		b[i] = s[i];
	return i == 4 ? strtoul(b, NULL, 16) : 0xfffd;
}

static int
ismark(unsigned long c)
{
	return c == 0x34f || (c >= 0x591 && c <= 0x5c7 &&
	       c != 0x5be && c != 0x5c0 && c != 0x5c3 && c != 0x5c6);
}

static char *
putrune(char *d, unsigned long c)
{
	/* control characters could drive the terminal: blank them */
	if (c < 0x20 || (c >= 0x7f && c < 0xa0))
		c = ' ';
	if (nflag && ismark(c))
		return d;
	if (c < 0x80) {
		*d++ = c;
	} else if (c < 0x800) {
		*d++ = 0xc0 | c >> 6;
		*d++ = 0x80 | (c & 0x3f);
	} else if (c < 0x10000) {
		*d++ = 0xe0 | c >> 12;
		*d++ = 0x80 | (c >> 6 & 0x3f);
		*d++ = 0x80 | (c & 0x3f);
	} else {
		*d++ = 0xf0 | c >> 18;
		*d++ = 0x80 | (c >> 12 & 0x3f);
		*d++ = 0x80 | (c >> 6 & 0x3f);
		*d++ = 0x80 | (c & 0x3f);
	}
	return d;
}

/* decode the string at s in place; the result is never longer */
static char *
str(char *s)
{
	static const struct { const char *name; unsigned long c; } ent[] = {
		{ "&nbsp;", ' ' },  { "&thinsp;", ' ' }, { "&amp;", '&' },
		{ "&lt;", '<' },    { "&gt;", '>' },     { "&quot;", '"' },
		{ "&#39;", '\'' },
	};
	unsigned char *p;
	unsigned long c, lo;
	char *d = s, *ret = s;
	size_t i;
	int n;

	if (!s || *s != '"')
		return NULL;
	for (s++; *s && *s != '"'; ) {
		p = (unsigned char *)s;
		if (*s == '\\') {
			if (!*++s)
				break;
			c = (unsigned char)*s++;
			if (c == 'u') {
				c = hex4(s);
				for (n = 0; n < 4 && isxdigit((unsigned char)*s); n++)
					s++;
				if (c >= 0xd800 && c < 0xdc00 &&
				    s[0] == '\\' && s[1] == 'u' &&
				    (lo = hex4(s + 2)) >= 0xdc00 && lo < 0xe000) {
					c = 0x10000 + ((c - 0xd800) << 10) + (lo - 0xdc00);
					s += 6;
				} else if (c >= 0xd800 && c < 0xe000) {
					c = 0xfffd;
				}
				/* a malformed escape may be too short to hold U+FFFD */
				if (c == 0xfffd)
					c = '?';
			} else if (strchr("bfnrt", (int)c)) {
				c = ' ';
			}
		} else if (*p >= 0xc0) {
			n = *p >= 0xf0 ? 3 : *p >= 0xe0 ? 2 : 1;
			c = *p & (0x3f >> n);
			for (s++; n && (*s & 0xc0) == 0x80; n--)
				c = c << 6 | (*s++ & 0x3f);
			if (n)
				c = '?';
		} else {
			c = *p < 0x80 ? *p : '?';
			for (i = 0; c == '&' && i < LEN(ent); i++) {
				if (!strncmp(s, ent[i].name, strlen(ent[i].name))) {
					c = ent[i].c;
					s += strlen(ent[i].name) - 1;
					break;
				}
			}
			s++;
		}
		d = putrune(d, c);
	}
	*d = '\0';
	return ret;
}

static size_t
recv_cb(char *p, size_t size, size_t n, void *arg)
{
	Text *t = arg;

	n *= size;
	t->buf = erealloc(t->buf, t->len + n + 1);
	memcpy(t->buf + t->len, p, n);
	t->len += n;
	t->buf[t->len] = '\0';
	return n;
}

/* expand an abbreviation; anything else is returned as is */
static const char *
expand(const char *s)
{
	size_t i;

	for (i = 0; i < LEN(abbrevs); i++)
		if (!strcmp(s, abbrevs[i].name))
			return abbrevs[i].version;
	return s;
}

/* use version s in place of the configured one for its language */
static void
setversion(const char *s)
{
	const char *v = expand(s);
	size_t i;

	if (!strcmp(v, "hebrew") || !strncmp(v, "hebrew|", 7)) {
		versions[0] = v;
	} else if (!strcmp(v, "english") || !strncmp(v, "english|", 8)) {
		versions[1] = v;
	} else {
		fprintf(stderr, "sef: %s: unknown version, try one of:\n", s);
		for (i = 0; i < LEN(abbrevs); i++)
			fprintf(stderr, "%s\t%s\n", abbrevs[i].name, abbrevs[i].version);
		exit(1);
	}
}

/* one version per request, so a missing one can't hide the other */
static int
fetch(Text *t, const char *ref, const char *version)
{
	char *r, *v, *url;
	size_t n;
	long code = 0;
	CURLcode e;

	if (!(r = curl_easy_escape(curl, ref, 0)) ||
	    !(v = curl_easy_escape(curl, version, 0)))
		die("sef: out of memory");
	n = strlen(apiurl) + strlen(r) + strlen(v) + 64;
	url = erealloc(NULL, n);
	snprintf(url, n, "%s%s?version=%s&return_format=text_only", apiurl, r, v);
	curl_free(r);
	curl_free(v);

	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, t);
	e = curl_easy_perform(curl);
	curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
	free(url);
	if (e != CURLE_OK) {
		fprintf(stderr, "sef: %s\n", curl_easy_strerror(e));
		return -1;
	}
	if (!t->buf || *(r = ws(t->buf)) != '{' || code != 200 || get(r, "error")) {
		r = t->buf ? str(get(ws(t->buf), "error")) : NULL;
		if (r)
			fprintf(stderr, "sef: %s\n", r);
		else
			fprintf(stderr, "sef: %s: bad reply (HTTP %ld)\n", ref, code);
		return -1;
	}
	return 0;
}

static int
nesting(char *s)
{
	int n, max = 0;

	if (*s != '[')
		return 0;
	/* anything deeper than MAXDEPTH is refused by the caller */
	for (s = ws(s + 1); *s && *s != ']'; s = skip(s)) {
		char *p = s;

		for (n = 0; *p == '['; n++)
			p = ws(p + 1);
		if (n >= MAXDEPTH)
			return MAXDEPTH + 1;
		if (n && (n = nesting(s)) > max)
			max = n;
	}
	return max + 1;
}

/*
 * Flatten nested text into segments. Counting starts at the requested
 * address along the leading edge, and at 1 everywhere else: 1:30-2:3
 * is [[1:30, 1:31], [2:1, 2:2, 2:3]].
 */
static void
walk(Text *t, char *s, int lvl, int edge, int *pos)
{
	char *next;
	int i;

	if (*s == '[' && lvl < t->depth) {
		for (i = 0, s = ws(s + 1); *s && *s != ']'; s = next, i++) {
			next = skip(s);
			pos[lvl] = i + (edge && lvl < t->nstart ? t->start[lvl] : 1);
			walk(t, s, lvl + 1, edge && !i, pos);
		}
	} else if ((s = str(s)) && *s) {
		if (!(t->nseg & (t->nseg - 1)))
			t->seg = erealloc(t->seg, (t->nseg ? t->nseg * 2 : 1) * sizeof(Seg));
		memcpy(t->seg[t->nseg].pos, pos, sizeof(t->seg->pos));
		t->seg[t->nseg++].s = s;
	}
}

static int
parse(Text *t)
{
	char *root = ws(t->buf), *ver, *text, *s, *title, *license, *ref, *end;
	int pos[MAXDEPTH] = { 0 }, n;

	ref = get(root, "ref");
	if ((s = get(root, "textDepth")))
		t->depth = atoi(s);
	if ((s = get(root, "sections")) && *s == '[') {
		for (s = ws(s + 1); *s && *s != ']' && t->nstart < MAXDEPTH; s = skip(s)) {
			n = strtol(s + (*s == '"'), &end, 10);
			if (!t->nstart && (*end == 'a' || *end == 'b')) {
				t->daf = 1;
				n = n * 2 + (*end == 'b');
			}
			pos[t->nstart] = t->start[t->nstart] = n;
			t->nstart++;
		}
	}

	ver = get(root, "versions");
	ver = ver && *ver == '[' ? ws(ver + 1) : NULL;
	if (!(text = get(ver, "text"))) {
		s = get(root, "warnings");
		s = s && *s == '[' ? get(ws(s + 1), NULL) : NULL;
		s = str(get(s, "message"));
		fprintf(stderr, "sef: %s\n", s ? s : "version not available");
		return 0;
	}
	title = get(ver, "versionTitle");
	license = get(ver, "license");

	n = nesting(text);
	if (t->depth < 1 || t->depth > MAXDEPTH || n > t->depth) {
		fprintf(stderr, "sef: unexpected text structure\n");
		return -1;
	}
	t->from = n ? t->depth - n : t->depth - 1;

	/* str() overwrites the buffer, so no get() from here on */
	t->ref = str(ref);
	t->title = str(title);
	t->license = str(license);
	walk(t, text, t->depth - n, 1, pos);
	return 0;
}

static void
print(FILE *fp, Text *t, size_t nt)
{
	size_t cur[LEN(versions)] = { 0 }, i, best;
	int from = MAXDEPTH, l;
	Seg *a, *b;

	for (i = 0; i < nt; i++)
		if (t[i].nseg && t[i].from < from)
			from = t[i].from;
	for (i = 0; i < nt && !t[i].nseg; i++)
		;
	fprintf(fp, "%s\n", t[i].ref ? t[i].ref : "");

	/* merge the versions by address, so gaps in one don't shift it */
	for (;;) {
		for (a = NULL, best = i = 0; i < nt; i++) {
			if (cur[i] >= t[i].nseg)
				continue;
			b = &t[i].seg[cur[i]];
			for (l = 0; a && l < MAXDEPTH - 1 && a->pos[l] == b->pos[l]; l++)
				;
			if (!a || b->pos[l] < a->pos[l]) {
				a = b;
				best = i;
			}
		}
		if (!a)
			break;
		cur[best]++;
		for (l = from; l < t[best].depth; l++) {
			if (l > from)
				fputc(':', fp);
			if (!l && t[best].daf)
				fprintf(fp, "%d%c", a->pos[l] / 2, "ab"[a->pos[l] & 1]);
			else
				fprintf(fp, "%d", a->pos[l]);
		}
		fprintf(fp, "\t%s\n", a->s);
	}
	for (i = 0; i < nt; i++)
		if (t[i].nseg && t[i].title)
			fprintf(fp, "-- %s (%s)\n", t[i].title,
			        t[i].license && *t[i].license ? t[i].license : "license unknown");
}

static int
lookup(const char *ref, int which)
{
	Text t[LEN(versions)];
	const char *cmd;
	size_t i, nseg = 0;
	int ret = 0;
	FILE *fp = stdout;

	memset(t, 0, sizeof(t));
	for (i = 0; i < LEN(versions) && !ret; i++) {
		if (which >= 0 && (size_t)which != i)
			continue;
		if (fetch(&t[i], ref, expand(versions[i])) < 0 || parse(&t[i]) < 0)
			ret = 1;
		nseg += t[i].nseg;
	}
	if (!ret && !nseg) {
		fprintf(stderr, "sef: %s: no text\n", ref);
		ret = 1;
	}
	if (!ret) {
		if (isatty(STDOUT_FILENO)) {
			if (!(cmd = getenv("PAGER")) || !*cmd)
				cmd = pager;
			if (!(fp = popen(cmd, "w")))
				fp = stdout;
		}
		print(fp, t, LEN(versions));
		if (fp != stdout)
			pclose(fp);
		else if (fflush(stdout) || ferror(stdout))
			ret = 1;
	}
	for (i = 0; i < LEN(versions); i++) {
		free(t[i].buf);
		free(t[i].seg);
	}
	return ret;
}

static void
usage(void)
{
	die("usage: sef [-e | -h] [-nv] [-t version] [reference ...]");
}

int
main(int argc, char *argv[])
{
	struct curl_slist *hdr = NULL;
	char *line = NULL, *key, *s;
	size_t cap = 0, n;
	int c, i, which = -1, ret = 0;

	while ((c = getopt(argc, argv, "ehnt:v")) != -1) {
		switch (c) {
		case 'h': which = 0; break;
		case 'e': which = 1; break;
		case 'n': nflag = 1; break;
		case 't': setversion(optarg); break;
		case 'v': die("sef-" VERSION); break;
		default: usage(); break;
		}
	}
	argc -= optind;
	argv += optind;

	signal(SIGPIPE, SIG_IGN); /* quitting the pager early is fine */
	if (curl_global_init(CURL_GLOBAL_DEFAULT) || !(curl = curl_easy_init()))
		die("sef: cannot initialise curl");
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, recv_cb);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, "sef/" VERSION);
	curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout);
	if ((key = getenv("SEFARIA_API_KEY")) && *key) {
		n = strlen(key) + sizeof("x-api-key: ");
		s = erealloc(NULL, n);
		snprintf(s, n, "x-api-key: %s", key);
		hdr = curl_slist_append(NULL, s);
		curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdr);
		free(s);
	}

	if (argc) {
		for (n = 1, i = 0; i < argc; i++)
			n += strlen(argv[i]) + 1;
		line = erealloc(NULL, n);
		for (*line = '\0', i = 0; i < argc; i++) {
			if (i)
				strcat(line, " ");
			strcat(line, argv[i]);
		}
		ret = lookup(line, which);
	} else {
		/* interactive, or one reference per line on stdin */
		for (;;) {
			if (isatty(STDIN_FILENO)) {
				fputs(prompt, stderr);
				fflush(stderr);
			}
			if (getline(&line, &cap, stdin) < 0)
				break;
			line[strcspn(line, "\r\n")] = '\0';
			s = line + strspn(line, " \t");
			if (*s)
				ret |= lookup(s, which);
		}
		if (isatty(STDIN_FILENO))
			fputc('\n', stderr);
	}
	free(line);
	curl_slist_free_all(hdr);
	curl_easy_cleanup(curl);
	curl_global_cleanup();
	return ret;
}
