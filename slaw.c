#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

char *argv0;
char *argf_;

#include "arg.h"
#include "config.h"

#define LEN(x) (sizeof(x) / sizeof((x)[0]))
static const char *default_assistant_nick = "slaw";

enum role {
	ROLE_SYSTEM,
	ROLE_USER,
	ROLE_ASSISTANT,
};

struct message {
	enum role role;
	char *text;
};

struct conversation {
	struct message *items;
	size_t len;
	size_t cap;
};

static void die(const char *, ...) __attribute__((noreturn));
static void usage(const char *) __attribute__((noreturn));

static const char *role_string(enum role role);
static void *xmalloc(size_t);
static void *xrealloc(void *, size_t);
static char *xstrdup(const char *);
static size_t json_escape_len(const char *);
static char *json_escape_write(char *, size_t *, const char *);
static char *build_request(const struct conversation *, const struct transport *,
    const char *, size_t);
static int parse_response(const char *, char **, char *, size_t);
static int run_command_transport(const struct transport *, const char *,
    char **, char *, size_t);
static const struct transport *select_transport(const char *);
static const char *resolve_runtime_root(const char *);
static void ensure_name(const char *);
static char *path_build(const char *, const char *, const char *);
static void ensure_dir(const char *, mode_t);
static void ensure_fifo(const char *, mode_t);
static FILE *open_fifo_reader(const char *);
static FILE *open_log(const char *);
static void log_lines(FILE *, const char *, const char *);
static void log_history(FILE *, enum role, const char *);
static void format_timestamp(char *, size_t);
static void conversation_init(struct conversation *, size_t);
static void conversation_clear(struct conversation *);
static void conversation_free(struct conversation *);
static void conversation_remove_at(struct conversation *, size_t);
static void conversation_pop(struct conversation *);
static void conversation_pop_role(struct conversation *, enum role);
static void conversation_reset(struct conversation *, const char *);
static void conversation_append(struct conversation *, enum role, const char *);
static void emit_status(FILE *, const char *);
static int handle_command(const char *, struct conversation *, const struct transport *,
    char **, char **, FILE *, FILE *);
static uint32_t parse_u16(const char *);
static size_t encode_utf8(uint32_t, char *);
static const char *skip_ws(const char *);
static const char *find_matching(const char *, char, char);
static char *json_decode_string(const char *, const char **, char *, size_t);
static char *parse_content_array(const char *, const char **, char *, size_t);

static void
die(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "%s: ", argv0 ? argv0 : "slaw");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	if (fmt[0] && fmt[strlen(fmt) - 1] != '\n')
		fputc('\n', stderr);
	exit(EXIT_FAILURE);
}

static void
usage(const char *err)
{
	if (err && *err)
		fprintf(stderr, "%s\n", err);
	fprintf(stderr, "usage: %s [-n] [-q] [-d dir] [-s session] [-t transport]"
	    " [-m model] [-S prompt] [-N nick]\n", argv0 ? argv0 : "slaw");
	exit(EXIT_FAILURE);
}

static const char *
role_string(enum role role)
{
	switch (role) {
	case ROLE_SYSTEM:
		return "system";
	case ROLE_USER:
		return "user";
	case ROLE_ASSISTANT:
		return "assistant";
	}
	return "user";
}

static void *
xmalloc(size_t len)
{
	void *p;

	if ((p = malloc(len)) == NULL)
		die("malloc");
	return p;
}

static void *
xrealloc(void *ptr, size_t len)
{
	void *p;

	if ((p = realloc(ptr, len)) == NULL)
		die("realloc");
	return p;
}

static char *
xstrdup(const char *s)
{
	char *p;

	if ((p = strdup(s)) == NULL)
		die("strdup");
	return p;
}

static size_t
json_escape_len(const char *s)
{
	size_t len = 0;
	unsigned char c;

	for (; *s; s++) {
		c = (unsigned char)*s;
		switch (c) {
		case '\\':
		case '"':
		case '/':
		case '\b':
		case '\f':
		case '\n':
		case '\r':
		case '\t':
			len += 2;
			break;
		default:
			if (c < 0x20)
				len += 6; /* \u00XX */
			else
				len += 1;
			break;
		}
	}
	return len;
}

static char *
json_escape_write(char *dst, size_t *remain, const char *src)
{
	unsigned char c;
	char tmp[7];
	int n;

	for (; *src; src++) {
		c = (unsigned char)*src;
		switch (c) {
		case '\\':
			if (*remain < 2)
				die("json buffer exhausted");
			*dst++ = '\\';
			*dst++ = '\\';
			*remain -= 2;
			break;
		case '"':
			if (*remain < 2)
				die("json buffer exhausted");
			*dst++ = '\\';
			*dst++ = '"';
			*remain -= 2;
			break;
		case '/':
			if (*remain < 2)
				die("json buffer exhausted");
			*dst++ = '\\';
			*dst++ = '/';
			*remain -= 2;
			break;
		case '\b':
			if (*remain < 2)
				die("json buffer exhausted");
			*dst++ = '\\';
			*dst++ = 'b';
			*remain -= 2;
			break;
		case '\f':
			if (*remain < 2)
				die("json buffer exhausted");
			*dst++ = '\\';
			*dst++ = 'f';
			*remain -= 2;
			break;
		case '\n':
			if (*remain < 2)
				die("json buffer exhausted");
			*dst++ = '\\';
			*dst++ = 'n';
			*remain -= 2;
			break;
		case '\r':
			if (*remain < 2)
				die("json buffer exhausted");
			*dst++ = '\\';
			*dst++ = 'r';
			*remain -= 2;
			break;
		case '\t':
			if (*remain < 2)
				die("json buffer exhausted");
			*dst++ = '\\';
			*dst++ = 't';
			*remain -= 2;
			break;
		default:
			if (c < 0x20) {
				if (*remain < 6)
					die("json buffer exhausted");
				n = snprintf(tmp, sizeof tmp, "\\u%04X", c);
				memcpy(dst, tmp, n);
				dst += n;
				*remain -= n;
			} else {
				if (*remain < 1)
					die("json buffer exhausted");
				*dst++ = (char)c;
				*remain -= 1;
			}
			break;
		}
	}
	return dst;
}

static char *
build_request(const struct conversation *conv, const struct transport *tp,
    const char *model_override, size_t max_tokens)
{
	size_t total = 128;
	const char *model = model_override ? model_override : tp->model;
	size_t limit = max_tokens ? max_tokens : default_max_output_tokens;

	total += strlen(model);
	for (size_t i = 0; i < conv->len; i++) {
		total += strlen(role_string(conv->items[i].role));
		total += json_escape_len(conv->items[i].text);
		total += 32;
	}
	total += 1;

	char *buf = xmalloc(total);
	size_t remain = total;
	int n = snprintf(buf, remain,
	    "{\"model\":\"%s\",\"temperature\":%.3f,"
	    "\"max_output_tokens\":%zu,\"stream\":false,\"messages\":[",
	    model, tp->temperature ? tp->temperature : default_temperature,
	    limit);
	if (n < 0 || (size_t)n >= remain)
		die("json header overflow");
	char *p = buf + n;
	remain -= n;

	for (size_t i = 0; i < conv->len; i++) {
		const struct message *msg = &conv->items[i];
		if (i > 0) {
			if (remain < 1)
				die("json buffer exhausted");
			*p++ = ',';
			remain--;
		}
		n = snprintf(p, remain, "{\"role\":\"%s\",\"content\":\"",
		    role_string(msg->role));
		if (n < 0 || (size_t)n >= remain)
			die("json buffer exhausted");
		p += n;
		remain -= n;
		p = json_escape_write(p, &remain, msg->text);
		if (remain < 2)
			die("json buffer exhausted");
		*p++ = '"';
		*p++ = '}';
		remain -= 2;
	}

	if (remain < 3)
		die("json buffer exhausted");
	*p++ = ']';
	*p++ = '}';
	*p = '\0';
	return buf;
}

static int
hexvalue(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return 10 + (c - 'a');
	if (c >= 'A' && c <= 'F')
		return 10 + (c - 'A');
	return -1;
}

static uint32_t
parse_u16(const char *s)
{
	uint32_t v = 0;
	int d;

	for (int i = 0; i < 4; i++) {
		if ((d = hexvalue(s[i])) == -1)
			return UINT32_MAX;
		v = (v << 4) | (uint32_t)d;
	}
	return v;
}

static size_t
encode_utf8(uint32_t cp, char *out)
{
	if (cp <= 0x7F) {
		out[0] = cp;
		return 1;
	} else if (cp <= 0x7FF) {
		out[0] = 0xC0 | (cp >> 6);
		out[1] = 0x80 | (cp & 0x3F);
		return 2;
	} else if (cp <= 0xFFFF) {
		out[0] = 0xE0 | (cp >> 12);
		out[1] = 0x80 | ((cp >> 6) & 0x3F);
		out[2] = 0x80 | (cp & 0x3F);
		return 3;
	} else if (cp <= 0x10FFFF) {
		out[0] = 0xF0 | (cp >> 18);
		out[1] = 0x80 | ((cp >> 12) & 0x3F);
		out[2] = 0x80 | ((cp >> 6) & 0x3F);
		out[3] = 0x80 | (cp & 0x3F);
		return 4;
	}
	out[0] = (char)0xEF;
	out[1] = (char)0xBF;
	out[2] = (char)0xBD;
	return 3;
}

static const char *
skip_ws(const char *s)
{
	while (*s == ' ' || *s == '\n' || *s == '\t' || *s == '\r')
		s++;
	return s;
}

static const char *
find_matching(const char *s, char open, char close)
{
	int depth = 1;
	const char *p = s + 1;
	bool in_string = false;

	while (*p) {
		if (in_string) {
			if (*p == '\\' && p[1]) {
				p += 2;
				continue;
			}
			if (*p == '"') {
				in_string = false;
				p++;
				continue;
			}
			p++;
			continue;
		}
		if (*p == '"') {
			in_string = true;
			p++;
			continue;
		}
		if (*p == open) {
			depth++;
		} else if (*p == close) {
			depth--;
			if (depth == 0)
				return p + 1;
		}
		p++;
	}
	return NULL;
}

static char *
json_decode_string(const char *src, const char **endptr,
    char *errbuf, size_t errlen)
{
	size_t cap = 256, len = 0;
	char *buf;
	bool closed = false;

	if (src == NULL || *src != '"') {
		snprintf(errbuf, errlen, "expected string token");
		return NULL;
	}
	buf = xmalloc(cap);
	src++;

	while (*src) {
		if (*src == '"') {
			src++;
			closed = true;
			break;
		}
		if (*src == '\\') {
			src++;
			if (*src == '\0')
				break;
			switch (*src) {
			case '"':
			case '\\':
			case '/':
				if (len + 1 >= cap) {
					cap *= 2;
					buf = xrealloc(buf, cap);
				}
				buf[len++] = *src;
				break;
			case 'b':
				if (len + 1 >= cap) {
					cap *= 2;
					buf = xrealloc(buf, cap);
				}
				buf[len++] = '\b';
				break;
			case 'f':
				if (len + 1 >= cap) {
					cap *= 2;
					buf = xrealloc(buf, cap);
				}
				buf[len++] = '\f';
				break;
			case 'n':
				if (len + 1 >= cap) {
					cap *= 2;
					buf = xrealloc(buf, cap);
				}
				buf[len++] = '\n';
				break;
			case 'r':
				if (len + 1 >= cap) {
					cap *= 2;
					buf = xrealloc(buf, cap);
				}
				buf[len++] = '\r';
				break;
			case 't':
				if (len + 1 >= cap) {
					cap *= 2;
					buf = xrealloc(buf, cap);
				}
				buf[len++] = '\t';
				break;
			case 'u': {
				if (!src[1] || !src[2] || !src[3] || !src[4]) {
					snprintf(errbuf, errlen, "short unicode escape");
					free(buf);
					return NULL;
				}
				uint32_t code = parse_u16(src + 1);
				src += 4;
				if (code >= 0xD800 && code <= 0xDBFF) {
					if (src[1] == '\\' && src[2] == 'u') {
						if (!src[3] || !src[4] || !src[5] || !src[6]) {
							snprintf(errbuf, errlen, "short surrogate");
							free(buf);
							return NULL;
						}
						uint32_t low = parse_u16(src + 3);
						if (low >= 0xDC00 && low <= 0xDFFF) {
							code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
							src += 6;
						}
					}
				}
				char tmp[4];
				size_t w = encode_utf8(code, tmp);
				if (len + w >= cap) {
					while (len + w >= cap)
						cap *= 2;
					buf = xrealloc(buf, cap);
				}
				memcpy(buf + len, tmp, w);
				len += w;
				break;
			}
			default:
				if (len + 1 >= cap) {
					cap *= 2;
					buf = xrealloc(buf, cap);
				}
				buf[len++] = *src;
				break;
			}
		} else {
			if (len + 1 >= cap) {
				cap *= 2;
				buf = xrealloc(buf, cap);
			}
			buf[len++] = *src;
		}
		src++;
	}

	if (!closed) {
		free(buf);
		snprintf(errbuf, errlen, "unterminated string");
		return NULL;
	}

	buf[len] = '\0';
	if (endptr)
		*endptr = src;
	return buf;
}

static char *
parse_content_array(const char *src, const char **endptr,
    char *errbuf, size_t errlen)
{
	const char *end = find_matching(src, '[', ']');
	const char *cursor;
	size_t cap = 256, len = 0;
	char *buf;
	bool appended = false;

	if (end == NULL) {
		snprintf(errbuf, errlen, "unterminated content array");
		return NULL;
	}

	cursor = src + 1;
	buf = xmalloc(cap);

	while (cursor < end) {
		const char *text_key = strstr(cursor, "\"text\"");
		const char *colon;
		const char *value;
		char *piece;
		const char *after;
		size_t piece_len;

		if (text_key == NULL || text_key >= end)
			break;
		colon = strchr(text_key, ':');
		if (colon == NULL || colon >= end) {
			cursor = text_key + 6;
			continue;
		}
		value = skip_ws(colon + 1);
		if (value >= end) {
			cursor = end;
			break;
		}
		if (*value != '"') {
			cursor = value + 1;
			continue;
		}

		piece = json_decode_string(value, &after, errbuf, errlen);
		if (piece == NULL) {
			free(buf);
			return NULL;
		}
		piece_len = strlen(piece);
		if (piece_len > 0) {
			if (appended) {
				if (len + 1 >= cap) {
					cap *= 2;
					buf = xrealloc(buf, cap);
				}
				buf[len++] = '\n';
			}
			if (len + piece_len + 1 >= cap) {
				while (len + piece_len + 1 >= cap)
					cap *= 2;
				buf = xrealloc(buf, cap);
			}
			memcpy(buf + len, piece, piece_len);
			len += piece_len;
			buf[len] = '\0';
			appended = true;
		}
		free(piece);
		cursor = after;
	}

	if (!appended) {
		free(buf);
		snprintf(errbuf, errlen, "response missing text content");
		return NULL;
	}

	if (endptr)
		*endptr = end;
	buf[len] = '\0';
	return buf;
}

static int
parse_response(const char *json, char **out, char *errbuf, size_t errlen)
{
	const char *ctx = strstr(json, "\"choices\"");
	const char *msg;
	const char *content;
	const char *colon;
	const char *value;
	char *buf;

	if (ctx == NULL)
		ctx = json;
	msg = strstr(ctx, "\"message\"");
	if (msg == NULL)
		msg = strstr(json, "\"message\"");
	content = msg ? strstr(msg, "\"content\"") : NULL;
	if (content == NULL)
		content = strstr(ctx, "\"content\"");
	if (content == NULL) {
		const char *errfield = strstr(json, "\"error\"");
		if (errfield) {
			const char *msgfield = strstr(errfield, "\"message\"");
			if (msgfield) {
				colon = strchr(msgfield, ':');
				if (colon) {
					value = skip_ws(colon + 1);
					if (*value == '"') {
						char *errtext = json_decode_string(value, NULL, errbuf, errlen);
						if (errtext) {
							snprintf(errbuf, errlen, "%s", errtext);
							free(errtext);
							return -1;
						}
					}
				}
			}
			snprintf(errbuf, errlen, "transport error");
			return -1;
		}
		snprintf(errbuf, errlen, "response missing content");
		return -1;
	}

	colon = strchr(content, ':');
	if (colon == NULL) {
		snprintf(errbuf, errlen, "malformed content field");
		return -1;
	}
	value = skip_ws(colon + 1);
	if (*value == '"') {
		buf = json_decode_string(value, NULL, errbuf, errlen);
	} else if (*value == '[') {
		buf = parse_content_array(value, NULL, errbuf, errlen);
	} else {
		snprintf(errbuf, errlen, "unexpected content token");
		return -1;
	}
	if (buf == NULL)
		return -1;
	*out = buf;
	return 0;
}

static const struct transport *
select_transport(const char *name)
{
	if (name == NULL)
		name = default_transport_name;
	for (size_t i = 0; i < transportslen; i++)
		if (strcmp(transports[i].name, name) == 0)
			return &transports[i];
	return NULL;
}

static const char *
resolve_runtime_root(const char *manual)
{
	if (manual && *manual)
		return manual;
	for (size_t i = 0; runtime_env_order[i]; i++) {
		const char *candidate = getenv(runtime_env_order[i]);
		if (candidate && *candidate)
			return candidate;
	}
	return default_rundir;
}

static void
ensure_name(const char *name)
{
	if (name == NULL || *name == '\0')
		die("empty session name");
	for (const char *p = name; *p; p++)
		if (!(isalnum((unsigned char)*p) || *p == '-' || *p == '_' || *p == '.'))
			die("invalid character in session name: %c", *p);
}

static char *
path_build(const char *a, const char *b, const char *c)
{
	char buf[PATH_MAX];
	int n;

	if (a == NULL)
		a = ".";
	if (b && c)
		n = snprintf(buf, sizeof buf, "%s/%s/%s", a, b, c);
	else if (b)
		n = snprintf(buf, sizeof buf, "%s/%s", a, b);
	else
		n = snprintf(buf, sizeof buf, "%s", a);
	if (n < 0 || (size_t)n >= sizeof buf)
		die("path too long");
	return xstrdup(buf);
}

static void
ensure_dir(const char *path, mode_t mode)
{
	struct stat st;

	if (stat(path, &st) == -1) {
		if (errno != ENOENT || mkdir(path, mode) == -1)
			die("mkdir %s: %s", path, strerror(errno));
		return;
	}
	if (!S_ISDIR(st.st_mode))
		die("%s exists but is not a directory", path);
}

static void
ensure_fifo(const char *path, mode_t mode)
{
	struct stat st;

	if (stat(path, &st) == -1) {
		if (errno != ENOENT || mkfifo(path, mode) == -1)
			die("mkfifo %s: %s", path, strerror(errno));
		return;
	}
	if (!S_ISFIFO(st.st_mode))
		die("%s exists but is not a fifo", path);
}

static FILE *
open_fifo_reader(const char *path)
{
	int fd;

	for (;;) {
		fd = open(path, O_RDONLY);
		if (fd == -1) {
			if (errno == EINTR)
				continue;
			die("open %s: %s", path, strerror(errno));
		}
		break;
	}
	FILE *fh = fdopen(fd, "r");
	if (fh == NULL)
		die("fdopen:");
	setvbuf(fh, NULL, _IOLBF, 0);
	return fh;
}

static FILE *
open_log(const char *path)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);

	if (fd == -1)
		die("open %s: %s", path, strerror(errno));
	FILE *fh = fdopen(fd, "a");
	if (fh == NULL)
		die("fdopen:");
	setvbuf(fh, NULL, _IOLBF, 0);
	return fh;
}

static void
format_timestamp(char *buf, size_t len)
{
	struct timespec ts;
	struct tm tm;

	if (clock_gettime(CLOCK_REALTIME, &ts) == -1)
		die("clock_gettime:");
	if (localtime_r(&ts.tv_sec, &tm) == NULL)
		die("localtime_r:");
	if (strftime(buf, len, "%Y-%m-%d %H:%M:%S", &tm) == 0)
		die("strftime:");
}

static void
log_lines(FILE *fh, const char *nick, const char *text)
{
	if (fh == NULL || text == NULL)
		return;

	const char *line = text;
	char ts[32];

	do {
		const char *nl = strchr(line, '\n');
		size_t len = nl ? (size_t)(nl - line) : strlen(line);
		format_timestamp(ts, sizeof ts);
		fprintf(fh, "%s <%s> %.*s\n", ts, nick, (int)len, line);
		line = nl ? nl + 1 : NULL;
	} while (line && *line);
	fflush(fh);
}

static void
log_history(FILE *fh, enum role role, const char *text)
{
	if (fh == NULL || text == NULL)
		return;
	fprintf(fh, "%s\t%s\n", role_string(role), text);
	fflush(fh);
}

static void
conversation_init(struct conversation *conv, size_t cap)
{
	conv->items = xmalloc(cap * sizeof(*conv->items));
	conv->len = 0;
	conv->cap = cap;
}

static void
conversation_clear(struct conversation *conv)
{
	for (size_t i = 0; i < conv->len; i++) {
		free(conv->items[i].text);
		conv->items[i].text = NULL;
	}
	conv->len = 0;
}

static void
conversation_remove_at(struct conversation *conv, size_t idx)
{
	if (idx >= conv->len)
		return;
	free(conv->items[idx].text);
	if (idx + 1 < conv->len)
		memmove(&conv->items[idx], &conv->items[idx + 1],
		    (conv->len - idx - 1) * sizeof(*conv->items));
	conv->len--;
}

static void
conversation_pop(struct conversation *conv)
{
	if (conv->len == 0)
		return;
	conversation_remove_at(conv, conv->len - 1);
}

static void
conversation_pop_role(struct conversation *conv, enum role role)
{
	if (conv->len == 0)
		return;
	if (conv->items[conv->len - 1].role != role)
		return;
	conversation_pop(conv);
}

static void
conversation_free(struct conversation *conv)
{
	conversation_clear(conv);
	free(conv->items);
}

static void
conversation_evict(struct conversation *conv)
{
	size_t start = 0;
	bool trimmed_user = false;
	bool trimmed_assistant = false;

	if (conv->len == 0)
		return;
	if (conv->items[0].role == ROLE_SYSTEM)
		start = 1;
	if (start >= conv->len) {
		conversation_pop(conv);
		return;
	}

	while (start < conv->len && (!trimmed_user || !trimmed_assistant)) {
		enum role role = conv->items[start].role;
		conversation_remove_at(conv, start);
		if (role == ROLE_USER)
			trimmed_user = true;
		else if (role == ROLE_ASSISTANT)
			trimmed_assistant = true;
		else if (start == 0)
			break;
	}
}

static void
conversation_append(struct conversation *conv, enum role role, const char *text)
{
	if (conv->len >= conv->cap)
		conversation_evict(conv);
	conv->items[conv->len].role = role;
	conv->items[conv->len].text = xstrdup(text);
	conv->len++;
}

static void
conversation_reset(struct conversation *conv, const char *prompt)
{
	conversation_clear(conv);
	if (prompt && *prompt)
		conversation_append(conv, ROLE_SYSTEM, prompt);
}

static void
emit_status(FILE *out, const char *msg)
{
	if (out == NULL || msg == NULL)
		return;
	char ts[32];
	format_timestamp(ts, sizeof ts);
	fprintf(out, "%s  * %s\n", ts, msg);
	fflush(out);
}

static int
handle_command(const char *line, struct conversation *conv,
    const struct transport *tp, char **system_prompt,
    char **model_override, FILE *out, FILE *history)
{
	const char *arg = strchr(line, ' ');
	const char *val = arg ? skip_ws(arg + 1) : NULL;
	(void)tp;

	if (strcmp(line, "/quit") == 0)
		return 1;
	else if (strcmp(line, "/reset") == 0) {
		conversation_reset(conv, *system_prompt);
		log_history(history, ROLE_SYSTEM, *system_prompt);
		emit_status(out, "context reset");
		return 0;
	} else if (strncmp(line, "/system", 7) == 0) {
		if (val == NULL || *val == '\0') {
			emit_status(out, "usage: /system <prompt>");
			return 0;
		}
		free(*system_prompt);
		*system_prompt = xstrdup(val);
		conversation_reset(conv, *system_prompt);
		log_history(history, ROLE_SYSTEM, *system_prompt);
		emit_status(out, "system prompt updated");
		return 0;
	} else if (strncmp(line, "/model", 6) == 0) {
		if (val == NULL || *val == '\0') {
			emit_status(out, "usage: /model <name>");
			return 0;
		}
		free(*model_override);
		*model_override = xstrdup(val);
		char msg[128];
		snprintf(msg, sizeof msg, "model override set to %s", *model_override);
		emit_status(out, msg);
		return 0;
	}

	emit_status(out, "unknown command");
	if (history)
		log_history(history, ROLE_SYSTEM, line);
	return 0;
}

static int
run_command_transport(const struct transport *tp, const char *body,
    char **out, char *errbuf, size_t errlen)
{
	const char *key = getenv(api_key_env);
	const char *org = getenv(organization_env);
	char *auth = NULL;
	char *org_header = NULL;
	char *timeout_value = NULL;
	size_t base = 0;
	int pipe_stdin[2];
	int pipe_stdout[2];
	pid_t pid;
	ssize_t n;
	size_t len = 0;
	size_t cap = 4096;
	char *buf = xmalloc(cap);
	char tmp[4096];

	if (key == NULL || *key == '\0') {
		snprintf(errbuf, errlen, "%s is unset", api_key_env);
		free(buf);
		free(timeout_value);
		return -1;
	}
	if (asprintf(&auth, "Authorization: Bearer %s", key) == -1)
		die("asprintf");
	if (org && *org)
		if (asprintf(&org_header, "OpenAI-Organization: %s", org) == -1)
			die("asprintf");
	if (default_timeout_ms > 0) {
		double seconds = (double)default_timeout_ms / 1000.0;
		if (asprintf(&timeout_value, "%.3f", seconds) == -1)
			die("asprintf");
	}

	while (tp->cmd[base])
		base++;
	size_t extra = (auth ? 2 : 0) + (org_header ? 2 : 0) +
	    (timeout_value ? 2 : 0);
	char **argv = xmalloc((base + extra + 1) * sizeof(char *));
	size_t idx = 0;
	for (; idx < base; idx++)
		argv[idx] = (char *)tp->cmd[idx];
	if (timeout_value) {
		argv[idx++] = "-m";
		argv[idx++] = timeout_value;
	}
	if (auth) {
		argv[idx++] = "-H";
		argv[idx++] = auth;
	}
	if (org_header) {
		argv[idx++] = "-H";
		argv[idx++] = org_header;
	}
	argv[idx] = NULL;

	if (pipe(pipe_stdin) == -1 || pipe(pipe_stdout) == -1)
		die("pipe:");

	pid = fork();
	if (pid == -1)
		die("fork:");
	if (pid == 0) {
		if (dup2(pipe_stdin[0], STDIN_FILENO) == -1 ||
		    dup2(pipe_stdout[1], STDOUT_FILENO) == -1)
			_exit(111);
		close(pipe_stdin[0]);
		close(pipe_stdin[1]);
		close(pipe_stdout[0]);
		close(pipe_stdout[1]);
		execvp(argv[0], argv);
		_exit(127);
	}

	close(pipe_stdin[0]);
	close(pipe_stdout[1]);

	size_t bodylen = strlen(body);
	const char *bp = body;
	while (bodylen > 0) {
		n = write(pipe_stdin[1], bp, bodylen);
		if (n == -1) {
			if (errno == EINTR)
				continue;
			snprintf(errbuf, errlen, "write: %s", strerror(errno));
			close(pipe_stdin[1]);
			close(pipe_stdout[0]);
			free(argv);
			free(auth);
			free(org_header);
			free(timeout_value);
			free(buf);
			return -1;
		}
		bodylen -= n;
		bp += n;
	}
	close(pipe_stdin[1]);

	while ((n = read(pipe_stdout[0], tmp, sizeof tmp)) > 0) {
		if (len + (size_t)n > max_response_bytes) {
			snprintf(errbuf, errlen, "response exceeds %zu bytes",
			    max_response_bytes);
			close(pipe_stdout[0]);
			free(argv);
			free(auth);
			free(org_header);
			free(timeout_value);
			free(buf);
			return -1;
		}
		if (len + (size_t)n + 1 > cap) {
			while (len + (size_t)n + 1 > cap)
				cap *= 2;
			buf = xrealloc(buf, cap);
		}
		memcpy(buf + len, tmp, n);
		len += n;
	}
	close(pipe_stdout[0]);

	int status;
	while (waitpid(pid, &status, 0) == -1)
		if (errno != EINTR)
			die("waitpid:");

	if (n == -1) {
		snprintf(errbuf, errlen, "read: %s", strerror(errno));
		free(argv);
		free(auth);
		free(org_header);
		free(timeout_value);
		free(buf);
		return -1;
	}

	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		snprintf(errbuf, errlen, "transport exited with %d", WEXITSTATUS(status));
		free(argv);
		free(auth);
		free(org_header);
		free(timeout_value);
		free(buf);
		return -1;
	}

	buf[len] = '\0';
	*out = buf;
	free(argv);
	free(auth);
	free(org_header);
	free(timeout_value);
	return 0;
}

int
main(int argc, char *argv[])
{
	const char *session = default_session;
	const char *transport_name = default_transport_name;
	const char *root_override = NULL;
	char *model_override = NULL;
	char *system_prompt = NULL;
	char *assistant_nick = NULL;
	const struct transport *tp;
	const char *root;
	char *state_dir = NULL;
	char *inpath = NULL;
	char *outpath = NULL;
	char *histpath = NULL;
	bool dry_run = false;
	bool echo_input = true;
	FILE *input = NULL;
	FILE *out = NULL;
	FILE *history = NULL;
	char *line = NULL;
	size_t linesz = 0;
	struct conversation conv;

	ARGBEGIN {
	case 'd':
		root_override = EARGF("missing dir");
		break;
	case 's':
		session = EARGF("missing session");
		break;
	case 't':
		transport_name = EARGF("missing transport");
		break;
	case 'm':
		free(model_override);
		model_override = xstrdup(EARGF("missing model"));
		break;
	case 'S':
		free(system_prompt);
		system_prompt = xstrdup(EARGF("missing prompt"));
		break;
	case 'n':
		dry_run = true;
		break;
	case 'q':
		echo_input = false;
		break;
	case 'N':
		free(assistant_nick);
		assistant_nick = xstrdup(EARGF("missing nick"));
		break;
	case 'V':
		printf("slaw %s\n", VERSION);
		return 0;
	case 'h':
	default:
		usage(NULL);
	ARGEND

	if (argc)
		usage("extra arguments");

	if (assistant_nick == NULL)
		assistant_nick = xstrdup(default_assistant_nick);

	ensure_name(session);
	tp = select_transport(transport_name);
	if (tp == NULL)
		die("unknown transport %s", transport_name);

	if (system_prompt == NULL) {
		if (tp->system_prompt)
			system_prompt = xstrdup(tp->system_prompt);
		else
			system_prompt = xstrdup("");
	}

	root = resolve_runtime_root(root_override);

	ensure_dir(root, 0750);
	char *root_slaw = path_build(root, fifo_root, NULL);
	ensure_dir(root_slaw, 0750);
	free(root_slaw);
	state_dir = path_build(root, fifo_root, session);
	ensure_dir(state_dir, 0750);

	inpath = path_build(state_dir, default_fifo_name, NULL);
	outpath = path_build(state_dir, default_log_name, NULL);
	histpath = path_build(state_dir, default_history_name, NULL);

	ensure_fifo(inpath, 0600);
	int keepfd = open(inpath, O_WRONLY | O_NONBLOCK); /* keep writer alive */

	out = open_log(outpath);
	history = open_log(histpath);
	input = open_fifo_reader(inpath);

	conversation_init(&conv, tp->max_history ? tp->max_history : 24);
	conversation_reset(&conv, system_prompt);
	log_history(history, ROLE_SYSTEM, system_prompt);

	emit_status(out, "slaw ready");

	signal(SIGPIPE, SIG_IGN);

	for (;;) {
		ssize_t nread = getline(&line, &linesz, input);
		if (nread == -1) {
			if (feof(input)) {
				clearerr(input);
				fclose(input);
				input = open_fifo_reader(inpath);
				continue;
			}
			if (errno == EINTR)
				continue;
			die("getline:");
		}

		while (nread > 0 &&
		    (line[nread - 1] == '\n' || line[nread - 1] == '\r'))
			line[--nread] = '\0';

		if (line[0] == '\0')
			continue;

		if (line[0] == '/' && line[1] == '/') {
			memmove(line, line + 1, nread);
			nread--;
		} else if (line[0] == '/') {
			int rc = handle_command(line, &conv, tp,
			    &system_prompt, &model_override, out, history);
			if (rc == 1)
				break;
			continue;
		}

			conversation_append(&conv, ROLE_USER, line);
			log_history(history, ROLE_USER, line);
			if (echo_input)
				log_lines(out, "me", line);

			if (dry_run) {
				char buf[256];
				snprintf(buf, sizeof buf, "(dry-run echo) %s", line);
				conversation_append(&conv, ROLE_ASSISTANT, buf);
				log_history(history, ROLE_ASSISTANT, buf);
				log_lines(out, assistant_nick, buf);
				continue;
			}

		char errbuf[256];
		char *body = build_request(&conv, tp, model_override,
		    tp->max_output_tokens ? tp->max_output_tokens :
		    default_max_output_tokens);
		char *raw = NULL;
		int rc = run_command_transport(tp, body, &raw, errbuf, sizeof errbuf);
		free(body);
		if (rc == -1) {
			conversation_pop_role(&conv, ROLE_USER);
			emit_status(out, errbuf);
			continue;
		}

		char *assistant = NULL;
		if (parse_response(raw, &assistant, errbuf, sizeof errbuf) == -1) {
			free(raw);
			conversation_pop_role(&conv, ROLE_USER);
			emit_status(out, errbuf);
			continue;
		}
		free(raw);

			conversation_append(&conv, ROLE_ASSISTANT, assistant);
			log_history(history, ROLE_ASSISTANT, assistant);
			log_lines(out, assistant_nick, assistant);
			free(assistant);
		}

	free(line);
	conversation_free(&conv);
	fclose(input);
	if (out)
		fclose(out);
	if (history)
		fclose(history);
	if (keepfd != -1)
		close(keepfd);
	free(system_prompt);
	free(model_override);
	free(assistant_nick);
	free(state_dir);
	free(inpath);
	free(outpath);
	free(histpath);
	return 0;
}
