// pkg: KOS's package manager.
//
//   pkg update                    fetch each source's package index
//   pkg list [-i | -u]            what's available (-i: installed, -u: upgradable)
//   pkg search <text>             packages whose name or description has text
//   pkg info <name>               a package's details
//   pkg files <name>              what an installed package put on the disk
//   pkg owner <path>              which package a file is from
//   pkg install <name|file.kpkg>...   install packages and what they need
//   pkg remove [-f] <name>...     remove packages (-f: even if others need them)
//   pkg upgrade                   upgrade everything that has a newer version
//   pkg verify [name]...          check installed files against their hashes
//
// Installing, removing and upgrading need root (sudo). The formats are
// tools/pkg's (see tools/pkg/src/format.rs), which builds the packages:
//
// - a package, .kpkg, is a gzip'd tar whose first member is .PKGINFO;
// - a repository has `index`, signed by `index.sig` (Ed25519, in hex), and
//   the .kpkg files, whose sha256s the index has;
// - /.kos/pkg/sources lists the repositories, a URL (http:// or https://)
//   or a folder on the disk per line;
// - /.kos/pkg/keys/*.pub are the public keys a signature must be from;
// - /.kos/pkg/lists/<n>.{index,sig,url} are the indexes `update` fetched,
//   checked again each time they're read;
// - /.kos/pkg/installed/<name> records each installed package: its
//   .PKGINFO, the sha256 of the .kpkg, and its folders and files with the
//   sha256 of each.
//
// A configuration file (`conffile`) that was changed on the disk is kept
// when its package is upgraded, with the new one next to it as <path>.new,
// and kept when the package is removed.

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#include "crypto.h"
#include "net.h"

#define PKG_DIR "/.kos/pkg"
#define DB_DIR PKG_DIR "/installed"
#define LISTS_DIR PKG_DIR "/lists"
#define CACHE_DIR PKG_DIR "/cache"
#define KEYS_DIR PKG_DIR "/keys"
#define SOURCES PKG_DIR "/sources"

// ---- small things -------------------------------------------------------------------

__attribute__((noreturn, format(printf, 1, 2))) static void die(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "pkg: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(1);
}

static void* xmalloc(size_t n) {
    void* p = malloc(n ? n : 1);
    if (!p) die("out of memory");
    return p;
}

static char* xstrdup(const char* s) {
    char* d = strdup(s);
    if (!d) die("out of memory");
    return d;
}

static char* fmt(const char* f, ...) {
    va_list ap;
    va_start(ap, f);
    char* s;
    if (vasprintf(&s, f, ap) < 0) die("out of memory");
    va_end(ap);
    return s;
}

// A growable list of strings.
typedef struct {
    char** v;
    int n, cap;
} strs;

static void push(strs* l, char* s) {
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->v = realloc(l->v, l->cap * sizeof *l->v);
        if (!l->v) die("out of memory");
    }
    l->v[l->n++] = s;
}

static int has(const strs* l, const char* s) {
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->v[i], s)) return 1;
    return 0;
}

// FAT ignores case, so paths are compared without it.
static int same_path(const char* a, const char* b) {
    return !strcasecmp(a, b);
}

static int has_path(const strs* l, const char* s) {
    for (int i = 0; i < l->n; i++)
        if (same_path(l->v[i], s)) return 1;
    return 0;
}

// Splits on spaces.
static void split_words(strs* out, const char* s) {
    while (*s) {
        while (*s == ' ') s++;
        const char* e = s;
        while (*e && *e != ' ') e++;
        if (e > s) push(out, strndup(s, e - s));
        s = e;
    }
}

static char* read_all(const char* path, size_t* len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 4096, n = 0;
    char* buf = xmalloc(cap + 1);
    size_t got;
    while ((got = fread(buf + n, 1, cap - n, f)) > 0) {
        n += got;
        if (n == cap) {
            cap *= 2;
            buf = realloc(buf, cap + 1);
            if (!buf) die("out of memory");
        }
    }
    fclose(f);
    buf[n] = 0;
    if (len) *len = n;
    return buf;
}

static int write_all(const char* path, const void* data, size_t len) {
    FILE* f = fopen(path, "wb");
    if (!f) return -1;
    int ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = 0;
    return ok ? 0 : -1;
}

static int exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static int is_dir(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static void mkdirs(const char* path) {
    char buf[512];
    snprintf(buf, sizeof buf, "%s", path);
    for (char* p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (!is_dir(buf)) mkdir(buf, 0755);
            *p = '/';
        }
    }
    if (!is_dir(buf) && mkdir(buf, 0755) < 0 && !is_dir(buf)) die("can't make %s: %s", buf, strerror(errno));
}

static void hexify(const uint8_t* b, size_t n, char* out) {
    for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", b[i]);
    out[2 * n] = 0;
}

static int unhexify(const char* s, uint8_t* out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (!isxdigit((unsigned char)s[2 * i]) || !isxdigit((unsigned char)s[2 * i + 1]) || sscanf(s + 2 * i, "%2x", &v) != 1) return -1;
        out[i] = (uint8_t)v;
    }
    return 0;
}

static void sha256_hex(const void* data, size_t len, char out[65]) {
    uint8_t h[SHA256_LEN];
    if (sha256(data, len, h) < 0) die("sha256 failed");
    hexify(h, SHA256_LEN, out);
}

// The sha256 of a file, or "" if it can't be read.
static void file_hash(const char* path, char out[65]) {
    size_t len;
    char* data = read_all(path, &len);
    if (!data) {
        out[0] = 0;
        return;
    }
    sha256_hex(data, len, out);
    free(data);
}

// ---- package info -------------------------------------------------------------------

typedef struct {
    char* name;
    char* version;
    char* description;
    strs depends;
    int required;
    strs conffiles;
    // In an index:
    char* sha256;
    long size;
    char* file;
    int source;      // which source (index into sources)
    // Installed:
    strs dirs;
    strs files;      // paths
    strs hashes;     // and their sha256s
} pkg;

// Takes one `key value` line into p.
static void take(pkg* p, char* line) {
    char* v = strchr(line, ' ');
    if (v) *v++ = 0;
    else v = "";
    if (!strcmp(line, "name")) p->name = xstrdup(v);
    else if (!strcmp(line, "version")) p->version = xstrdup(v);
    else if (!strcmp(line, "description")) p->description = xstrdup(v);
    else if (!strcmp(line, "depends")) split_words(&p->depends, v);
    else if (!strcmp(line, "required")) p->required = !strcmp(v, "yes");
    else if (!strcmp(line, "conffile")) push(&p->conffiles, xstrdup(v));
    else if (!strcmp(line, "sha256")) p->sha256 = xstrdup(v);
    else if (!strcmp(line, "size")) p->size = atol(v);
    else if (!strcmp(line, "file")) {
        // An index's `file <name>`, or an installed record's `file <hash> <path>`.
        char* sp = strchr(v, ' ');
        if (sp) {
            *sp = 0;
            push(&p->hashes, xstrdup(v));
            push(&p->files, xstrdup(sp + 1));
        } else {
            p->file = xstrdup(v);
        }
    } else if (!strcmp(line, "dir")) push(&p->dirs, xstrdup(v));
}

// Parses `key value` lines (text is changed).
static pkg* parse_pkg(char* text) {
    pkg* p = calloc(1, sizeof *p);
    if (!p) die("out of memory");
    for (char* line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        if (n && line[0] != '#') take(p, line);
    }
    if (!p->version) p->version = "";
    if (!p->description) p->description = "";
    return p;
}

static char* info_text(const pkg* p) {
    size_t cap = 4096, n = 0;
    char* s = xmalloc(cap);
    s[0] = 0;
#define ADD(...) do { \
        int w = snprintf(NULL, 0, __VA_ARGS__); \
        while (n + w + 1 > cap) { cap *= 2; s = realloc(s, cap); if (!s) die("out of memory"); } \
        n += sprintf(s + n, __VA_ARGS__); \
    } while (0)
    ADD("name %s\nversion %s\n", p->name, p->version);
    if (*p->description) ADD("description %s\n", p->description);
    if (p->depends.n) {
        ADD("depends");
        for (int i = 0; i < p->depends.n; i++) ADD(" %s", p->depends.v[i]);
        ADD("\n");
    }
    if (p->required) ADD("required yes\n");
    for (int i = 0; i < p->conffiles.n; i++) ADD("conffile %s\n", p->conffiles.v[i]);
    if (p->sha256) ADD("sha256 %s\n", p->sha256);
    for (int i = 0; i < p->dirs.n; i++) ADD("dir %s\n", p->dirs.v[i]);
    for (int i = 0; i < p->files.n; i++) ADD("file %s %s\n", p->hashes.v[i], p->files.v[i]);
#undef ADD
    return s;
}

// ---- what's installed ---------------------------------------------------------------

typedef struct {
    pkg** v;
    int n, cap;
} pkgs;

static void add_pkg(pkgs* l, pkg* p) {
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 16;
        l->v = realloc(l->v, l->cap * sizeof *l->v);
        if (!l->v) die("out of memory");
    }
    l->v[l->n++] = p;
}

static pkg* find(const pkgs* l, const char* name) {
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->v[i]->name, name)) return l->v[i];
    return NULL;
}

static void drop(pkgs* l, const char* name) {
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->v[i]->name, name)) {
            l->v[i] = l->v[--l->n];
            return;
        }
}

static pkgs installed;

static void load_installed(void) {
    DIR* d = opendir(DB_DIR);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char* path = fmt("%s/%s", DB_DIR, e->d_name);
        char* text = read_all(path, NULL);
        free(path);
        if (!text) continue;
        pkg* p = parse_pkg(text);
        if (p->name) add_pkg(&installed, p);
    }
    closedir(d);
}

static void save_installed(const pkg* p) {
    mkdirs(DB_DIR);
    char* text = info_text(p);
    char* path = fmt("%s/%s", DB_DIR, p->name);
    char* tmp = fmt("%s.tmp", path);
    if (write_all(tmp, text, strlen(text)) < 0) die("can't write %s: %s", tmp, strerror(errno));
    unlink(path);
    if (rename(tmp, path) < 0) die("can't write %s: %s", path, strerror(errno));
    free(text);
    free(path);
    free(tmp);
}

// ---- sources and their indexes ------------------------------------------------------

static strs sources;
static pkgs available;

static void load_sources(void) {
    char* text = read_all(SOURCES, NULL);
    if (!text) return;
    for (char* line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        while (*line == ' ' || *line == '\t') line++;
        size_t n = strlen(line);
        while (n && (line[n - 1] == ' ' || line[n - 1] == '\r')) line[--n] = 0;
        if (!n || line[0] == '#') continue;
        // Without a trailing slash: files are <source>/<name>.
        while (n > 1 && line[n - 1] == '/') line[--n] = 0;
        push(&sources, xstrdup(line));
    }
}

// Is `sig` (hex) a signature of `data` by one of the trusted keys?
static int signed_by_trusted_key(const char* data, size_t len, const char* sig_hex) {
    uint8_t sig[64];
    if (strlen(sig_hex) < 128 || unhexify(sig_hex, sig, 64) < 0) return 0;
    DIR* d = opendir(KEYS_DIR);
    if (!d) return 0;
    struct dirent* e;
    int ok = 0;
    while (!ok && (e = readdir(d))) {
        size_t n = strlen(e->d_name);
        if (n < 5 || strcmp(e->d_name + n - 4, ".pub")) continue;
        char* path = fmt("%s/%s", KEYS_DIR, e->d_name);
        char* hex = read_all(path, NULL);
        free(path);
        uint8_t pk[32];
        if (hex && strlen(hex) >= 64 && unhexify(hex, pk, 32) == 0 && ed25519_verify(pk, data, len, sig)) ok = 1;
        free(hex);
    }
    closedir(d);
    return ok;
}

// Parses an index: "kos-repo 1", then stanzas.
static void parse_index(char* text, int source, pkgs* out) {
    if (strncmp(text, "kos-repo 1", 10)) {
        fprintf(stderr, "pkg: source %s: not a KOS package index\n", sources.v[source]);
        return;
    }
    char* at = text + 10;
    while (at) {
        char* next = strstr(at, "\n\n");
        if (next) *next = 0;
        pkg* p = parse_pkg(at);
        if (p->name && p->sha256 && p->file) {
            p->source = source;
            // The first source to have it wins.
            if (!find(out, p->name)) add_pkg(out, p);
        }
        at = next ? next + 2 : NULL;
    }
}

// The indexes `update` fetched, checked again.
static void load_available(void) {
    for (int i = 0; i < sources.n; i++) {
        char* ip = fmt("%s/%d.index", LISTS_DIR, i);
        char* sp = fmt("%s/%d.sig", LISTS_DIR, i);
        char* up = fmt("%s/%d.url", LISTS_DIR, i);
        size_t len;
        char* index = read_all(ip, &len);
        char* sig = read_all(sp, NULL);
        char* url = read_all(up, NULL);
        if (index && sig && url && !strcmp(url, sources.v[i])) {
            if (signed_by_trusted_key(index, len, sig)) parse_index(index, i, &available);
            else fprintf(stderr, "pkg: the saved index of %s isn't signed by a trusted key: run pkg update\n", sources.v[i]);
        }
        free(ip);
        free(sp);
        free(up);
        free(sig);
        free(url);
    }
}

// ---- fetching -----------------------------------------------------------------------

static int is_url(const char* s) {
    return !strncmp(s, "http://", 7) || !strncmp(s, "https://", 8);
}

// Fetches an http:// URL over a plain TCP connection, streaming the body
// into `to`: any size (the kernel's HTTP client stops at 4 MiB). Follows
// a few redirects. 0 on success.
static int http_fetch(const char* url, const char* to, int redirects) {
    char host[256], port[8] = "80";
    const char* rest = url + 7;
    const char* slash = strchr(rest, '/');
    size_t hn = slash ? (size_t)(slash - rest) : strlen(rest);
    if (hn >= sizeof host) return -1;
    memcpy(host, rest, hn);
    host[hn] = 0;
    char* colon = strchr(host, ':');
    if (colon) {
        *colon = 0;
        snprintf(port, sizeof port, "%s", colon + 1);
    }
    const char* path = slash ? slash : "/";
    struct addrinfo hints = {0}, *ai;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &ai) != 0) {
        fprintf(stderr, "pkg: can't find %s\n", host);
        return -1;
    }
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0 || connect(s, ai->ai_addr, ai->ai_addrlen) < 0) {
        fprintf(stderr, "pkg: can't connect to %s:%s: %s\n", host, port, strerror(errno));
        freeaddrinfo(ai);
        if (s >= 0) close(s);
        return -1;
    }
    freeaddrinfo(ai);
    char* req = fmt("GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: kos-pkg\r\nConnection: close\r\n\r\n", path, host);
    size_t sent = 0, rl = strlen(req);
    while (sent < rl) {
        ssize_t w = send(s, req + sent, rl - sent, 0);
        if (w <= 0) break;
        sent += w;
    }
    free(req);
    // The headers, up to the blank line.
    char head[8192];
    size_t hl = 0;
    char* body = NULL;
    while (hl < sizeof head - 1) {
        ssize_t r = recv(s, head + hl, sizeof head - 1 - hl, 0);
        if (r <= 0) break;
        hl += r;
        head[hl] = 0;
        if ((body = strstr(head, "\r\n\r\n"))) break;
    }
    if (!body) {
        fprintf(stderr, "pkg: %s: no response\n", url);
        close(s);
        return -1;
    }
    *body = 0;
    body += 4;
    int status = 0;
    sscanf(head, "HTTP/%*s %d", &status);
    if ((status == 301 || status == 302 || status == 307 || status == 308) && redirects < 5) {
        char* loc = strcasestr(head, "\r\nLocation:");
        close(s);
        if (!loc) return -1;
        loc += 11;
        while (*loc == ' ') loc++;
        char* end = strstr(loc, "\r\n");
        char* target = end ? strndup(loc, end - loc) : xstrdup(loc);
        int r;
        if (!strncmp(target, "http://", 7)) r = http_fetch(target, to, redirects + 1);
        else {
            fprintf(stderr, "pkg: %s redirects to %s, which isn't plain http\n", url, target);
            r = -1;
        }
        free(target);
        return r;
    }
    if (status != 200) {
        fprintf(stderr, "pkg: %s: HTTP %d\n", url, status);
        close(s);
        return -1;
    }
    FILE* f = fopen(to, "wb");
    if (!f) {
        close(s);
        return -1;
    }
    size_t already = hl - (body - head);
    fwrite(body, 1, already, f);
    char buf[16384];
    ssize_t r;
    while ((r = recv(s, buf, sizeof buf, 0)) > 0) fwrite(buf, 1, r, f);
    close(s);
    return fclose(f) == 0 ? 0 : -1;
}

// Fetches an https:// URL with the kernel's client, which stops at 4 MiB:
// a file of `size` bytes (0: unknown, and small) comes in 2 MiB pieces
// (Range requests, which GitHub Pages and most servers answer). 0 on
// success.
static int https_fetch(const char* url, const char* to, long size) {
    const long piece = 2L << 20;
    FILE* f = fopen(to, "wb");
    if (!f) return -1;
    long at = 0;
    do {
        char range[64];
        http_request_t req = {0};
        req.url = url;
        if (size > piece) {
            long last = at + piece - 1 < size - 1 ? at + piece - 1 : size - 1;
            snprintf(range, sizeof range, "Range: bytes=%ld-%ld", at, last);
            req.headers = range;
        }
        http_response_t* resp = http_request(&req);
        int ok = resp && (resp->status == 200 || resp->status == 206);
        if (!resp) fprintf(stderr, "pkg: %s: no response\n", url);
        else if (!ok) fprintf(stderr, "pkg: %s: HTTP %d\n", url, resp->status);
        if (ok && resp->body_len == 0 && size > at) ok = 0;
        if (ok) fwrite(resp->body, 1, resp->body_len, f);
        at += ok ? (long)resp->body_len : 0;
        // A server that ignored the range sent everything (or as much as fits).
        int whole = ok && resp->status == 200;
        http_free(resp);
        if (!ok) {
            fclose(f);
            return -1;
        }
        if (whole) break;
    } while (size > piece && at < size);
    return fclose(f) == 0 ? 0 : -1;
}

// Fetches `name` from a source (a URL or a folder) into `to`; `size` is
// how big it should be (0: unknown).
static int fetch(const char* source, const char* name, const char* to, long size) {
    char* src = fmt("%s/%s", source, name);
    int r = -1;
    if (!strncmp(src, "http://", 7)) {
        r = http_fetch(src, to, 0);
    } else if (!strncmp(src, "https://", 8)) {
        r = https_fetch(src, to, size);
    } else {
        size_t len;
        char* data = read_all(src, &len);
        if (data) r = write_all(to, data, len);
        else fprintf(stderr, "pkg: can't read %s\n", src);
        free(data);
    }
    free(src);
    return r;
}

// ---- unpacking ----------------------------------------------------------------------

static uint64_t octal(const char* f, int n) {
    uint64_t v = 0;
    int i = 0;
    while (i < n && f[i] == ' ') i++;
    for (; i < n && f[i] >= '0' && f[i] <= '7'; i++) v = v * 8 + (f[i] - '0');
    return v;
}

// One member of a .kpkg, as it's read.
typedef struct {
    char path[512];   // absolute
    int dir;
    char* data;       // a file's contents
    size_t size;
} member;

// Reads the next member from the gzip'd tar. 1 got one, 0 the end, -1 error.
static int next_member(gzFile gz, member* m) {
    char h[512];
    for (;;) {
        int got = gzread(gz, h, 512);
        if (got == 0) return 0;
        if (got != 512) return -1;
        int empty = 1;
        for (int i = 0; i < 512; i++)
            if (h[i]) {
                empty = 0;
                break;
            }
        if (empty) return 0;
        char name[101], prefix[156];
        memcpy(name, h, 100);
        name[100] = 0;
        memcpy(prefix, h + 345, 155);
        prefix[155] = 0;
        m->size = octal(h + 124, 12);
        char type = h[156];
        if (prefix[0]) snprintf(m->path, sizeof m->path, "/%s/%s", prefix, name);
        else snprintf(m->path, sizeof m->path, "/%s", name);
        size_t pl = strlen(m->path);
        while (pl > 1 && m->path[pl - 1] == '/') m->path[--pl] = 0;
        if (strstr(m->path, "/../") || !strcmp(m->path + (pl >= 3 ? pl - 3 : 0), "/..") || strstr(m->path, "//")) return -1;
        m->dir = type == '5';
        if (type != '5' && type != '0' && type != 0) return -1;
        m->data = NULL;
        if (!m->dir) {
            m->data = xmalloc(m->size + 1);
            size_t done = 0;
            while (done < m->size) {
                int r = gzread(gz, m->data + done, (unsigned)(m->size - done > (1u << 30) ? (1u << 30) : m->size - done));
                if (r <= 0) {
                    free(m->data);
                    return -1;
                }
                done += r;
            }
            m->data[m->size] = 0;
            size_t pad = (512 - m->size % 512) % 512;
            char skip[512];
            if (pad && gzread(gz, skip, pad) != (int)pad) {
                free(m->data);
                return -1;
            }
        }
        return 1;
    }
}

// Replaces `path` with `data`, as nearly at once as FAT allows: written
// beside it first, then renamed over it.
static void put_file(const char* path, const char* data, size_t len) {
    char* tmp = fmt("%s.pkgtmp", path);
    if (write_all(tmp, data, len) < 0) die("can't write %s: %s", tmp, strerror(errno));
    if (exists(path) && unlink(path) < 0) die("can't replace %s: %s", path, strerror(errno));
    if (rename(tmp, path) < 0) die("can't write %s: %s", path, strerror(errno));
    free(tmp);
}

// ---- installing ---------------------------------------------------------------------

static int force;

// The installed package that has `path`, other than `except`.
static pkg* owner_of(const char* path, const char* except) {
    for (int i = 0; i < installed.n; i++) {
        pkg* p = installed.v[i];
        if (except && !strcmp(p->name, except)) continue;
        if (has_path(&p->files, path)) return p;
    }
    return NULL;
}

static void forget_file(pkg* p, const char* path) {
    for (int i = 0; i < p->files.n; i++)
        if (same_path(p->files.v[i], path)) {
            p->files.v[i] = p->files.v[p->files.n - 1];
            p->hashes.v[i] = p->hashes.v[p->hashes.n - 1];
            p->files.n--;
            p->hashes.n--;
            return;
        }
}

static const char* hash_in(const pkg* p, const char* path) {
    for (int i = 0; p && i < p->files.n; i++)
        if (same_path(p->files.v[i], path)) return p->hashes.v[i];
    return NULL;
}

// Installs (or upgrades to) the package in .kpkg file `path`, whose sha256
// is `sha`. Returns its name.
static char* install_file(const char* path, const char* sha) {
    gzFile gz = gzopen(path, "rb");
    if (!gz) die("can't open %s", path);
    member m;
    if (next_member(gz, &m) != 1 || strcmp(m.path, "/.PKGINFO")) die("%s: not a package (no .PKGINFO)", path);
    pkg* p = parse_pkg(m.data);
    if (!p->name) die("%s: its .PKGINFO has no name", path);
    p->sha256 = xstrdup(sha);
    pkg* old = find(&installed, p->name);
    int r;
    while ((r = next_member(gz, &m)) == 1) {
        if (!strcmp(m.path, "/.PKGINFO")) die("%s: two .PKGINFOs", path);
        if (m.dir) {
            mkdirs(m.path);
            push(&p->dirs, xstrdup(m.path));
            continue;
        }
        char* slash = strrchr(m.path, '/');
        if (slash && slash != m.path) {
            *slash = 0;
            mkdirs(m.path);
            *slash = '/';
        }
        pkg* other = owner_of(m.path, p->name);
        if (other) {
            printf("  %s moves from %s to %s\n", m.path, other->name, p->name);
            forget_file(other, m.path);
            save_installed(other);
        }
        char hash[65];
        sha256_hex(m.data, m.size, hash);
        int conf = has_path(&p->conffiles, m.path);
        int keep = 0;
        if (conf && exists(m.path)) {
            char now[65];
            file_hash(m.path, now);
            const char* was = hash_in(old, m.path);
            // Changed since it was installed (or was there before any package).
            if (strcmp(now, hash) && (!was || strcmp(now, was))) keep = 1;
        }
        if (keep) {
            char* alt = fmt("%s.new", m.path);
            put_file(alt, m.data, m.size);
            printf("  kept your %s; the package's is %s\n", m.path, alt);
            free(alt);
        } else {
            put_file(m.path, m.data, m.size);
        }
        push(&p->files, xstrdup(m.path));
        push(&p->hashes, xstrdup(hash));
        free(m.data);
    }
    gzclose(gz);
    if (r < 0) die("%s: damaged package (stopped partway: run pkg install again)", path);
    // What the old version had that this one hasn't.
    if (old) {
        for (int i = 0; i < old->files.n; i++) {
            const char* f = old->files.v[i];
            if (has_path(&p->files, f) || owner_of(f, old->name)) continue;
            if (has_path(&old->conffiles, f)) {
                char now[65];
                file_hash(f, now);
                if (strcmp(now, old->hashes.v[i])) continue;
            }
            unlink(f);
        }
        for (int i = old->dirs.n - 1; i >= 0; i--)
            if (!has_path(&p->dirs, old->dirs.v[i])) rmdir(old->dirs.v[i]);
        drop(&installed, old->name);
    }
    add_pkg(&installed, p);
    save_installed(p);
    return p->name;
}

// Downloads an available package into the cache (unless an earlier,
// interrupted run left it there) and checks it.
static char* download(const pkg* a) {
    mkdirs(CACHE_DIR);
    char* to = fmt("%s/%s", CACHE_DIR, a->file);
    char have[65];
    file_hash(to, have);
    if (strcmp(have, a->sha256)) {
        printf("fetching %s %s (%ld KB)\n", a->name, a->version, (a->size + 1023) / 1024);
        if (fetch(sources.v[a->source], a->file, to, a->size) < 0) die("can't fetch %s", a->file);
        file_hash(to, have);
        if (strcmp(have, a->sha256)) {
            unlink(to);
            die("%s: it isn't what the signed index says (sha256 %s, expected %s)", a->file, have, a->sha256);
        }
    }
    return to;
}

// Adds `name` and what it needs to `order`, dependencies first.
static void resolve(const char* name, strs* order, strs* stack) {
    if (has(order, name)) return;
    if (has(stack, name)) die("dependency loop at %s", name);
    pkg* a = find(&available, name);
    if (!a) {
        if (find(&installed, name)) return;  // installed from a file: keep it
        die("no package %s (pkg update? pkg search?)", name);
    }
    push(stack, (char*)name);
    for (int i = 0; i < a->depends.n; i++) resolve(a->depends.v[i], order, stack);
    stack->n--;
    push(order, (char*)name);
}

// Installs each in order whose installed version isn't the available one.
static int install_order(const strs* order) {
    int done = 0;
    for (int i = 0; i < order->n; i++) {
        pkg* a = find(&available, order->v[i]);
        if (!a) continue;
        pkg* have = find(&installed, a->name);
        if (have && have->sha256 && !strcmp(have->sha256, a->sha256)) continue;
        char* file = download(a);
        if (have) printf("upgrading %s %s -> %s\n", a->name, have->version, a->version);
        else printf("installing %s %s\n", a->name, a->version);
        install_file(file, a->sha256);
        // Installed: the download isn't needed any more (disks are small).
        unlink(file);
        free(file);
        done++;
    }
    return done;
}

static void need_root(const char* what) {
    if (getuid() != 0) die("%s needs root: sudo pkg %s ...", what, what);
}

// ---- commands -----------------------------------------------------------------------

static void cmd_update(void) {
    need_root("update");
    if (!sources.n) die("no sources in %s", SOURCES);
    mkdirs(LISTS_DIR);
    int ok = 0;
    for (int i = 0; i < sources.n; i++) {
        char* ip = fmt("%s/%d.index.new", LISTS_DIR, i);
        char* sp = fmt("%s/%d.sig.new", LISTS_DIR, i);
        printf("%s\n", sources.v[i]);
        if (fetch(sources.v[i], "index", ip, 0) < 0 || fetch(sources.v[i], "index.sig", sp, 0) < 0) {
            unlink(ip);
            unlink(sp);
            free(ip);
            free(sp);
            continue;
        }
        size_t len;
        char* index = read_all(ip, &len);
        char* sig = read_all(sp, NULL);
        if (!index || !sig || !signed_by_trusted_key(index, len, sig)) {
            fprintf(stderr, "pkg: %s: the index isn't signed by a trusted key (/.kos/pkg/keys): ignored\n", sources.v[i]);
            unlink(ip);
            unlink(sp);
        } else {
            char* fi = fmt("%s/%d.index", LISTS_DIR, i);
            char* fs = fmt("%s/%d.sig", LISTS_DIR, i);
            char* fu = fmt("%s/%d.url", LISTS_DIR, i);
            unlink(fi);
            unlink(fs);
            rename(ip, fi);
            rename(sp, fs);
            write_all(fu, sources.v[i], strlen(sources.v[i]));
            pkgs got = {0};
            parse_index(index, i, &got);
            printf("  %d packages\n", got.n);
            ok++;
            free(fi);
            free(fs);
            free(fu);
        }
        free(index);
        free(sig);
        free(ip);
        free(sp);
    }
    if (!ok) die("no source could be read");
    available.n = 0;
    load_available();
    int up = 0;
    for (int i = 0; i < installed.n; i++) {
        pkg* a = find(&available, installed.v[i]->name);
        if (a && strcmp(a->sha256, installed.v[i]->sha256 ? installed.v[i]->sha256 : "")) up++;
    }
    if (up) printf("%d package%s can be upgraded: pkg list -u\n", up, up == 1 ? "" : "s");
}

static int cmp_pkg(const void* a, const void* b) {
    return strcmp((*(pkg* const*)a)->name, (*(pkg* const*)b)->name);
}

static void cmd_list(int argc, char** argv) {
    int only_installed = argc > 0 && !strcmp(argv[0], "-i");
    int only_upgradable = argc > 0 && !strcmp(argv[0], "-u");
    pkgs all = {0};
    for (int i = 0; i < available.n; i++) add_pkg(&all, available.v[i]);
    for (int i = 0; i < installed.n; i++)
        if (!find(&all, installed.v[i]->name)) add_pkg(&all, installed.v[i]);
    qsort(all.v, all.n, sizeof *all.v, cmp_pkg);
    for (int i = 0; i < all.n; i++) {
        pkg* p = all.v[i];
        pkg* have = find(&installed, p->name);
        pkg* a = find(&available, p->name);
        int newer = have && a && strcmp(a->sha256, have->sha256 ? have->sha256 : "");
        if (only_installed && !have) continue;
        if (only_upgradable && !newer) continue;
        const char* mark = newer ? "u" : have ? "i" : " ";
        printf("%s %-16s %-22s %s\n", mark, p->name, newer ? a->version : p->version, p->description);
    }
    if (!only_installed && !only_upgradable) printf("(i: installed, u: installed, newer version available)\n");
}

static void cmd_search(const char* text) {
    for (int i = 0; i < available.n; i++) {
        pkg* p = available.v[i];
        if (strcasestr(p->name, text) || strcasestr(p->description, text))
            printf("%s %-16s %s\n", find(&installed, p->name) ? "i" : " ", p->name, p->description);
    }
}

static void cmd_info(const char* name) {
    pkg* a = find(&available, name);
    pkg* have = find(&installed, name);
    if (!a && !have) die("no package %s", name);
    pkg* p = have ? have : a;
    printf("name         %s\n", p->name);
    printf("description  %s\n", p->description);
    if (have) printf("installed    %s (%d files)\n", have->version, have->files.n);
    else printf("installed    no\n");
    if (a) printf("available    %s, %ld KB, from %s\n", a->version, (a->size + 1023) / 1024, sources.v[a->source]);
    printf("depends      ");
    for (int i = 0; i < p->depends.n; i++) printf("%s ", p->depends.v[i]);
    printf("\n");
    if (p->required) printf("required     yes (part of every system)\n");
    strs users = {0};
    for (int i = 0; i < installed.n; i++)
        if (has(&installed.v[i]->depends, name)) push(&users, installed.v[i]->name);
    if (users.n) {
        printf("needed by    ");
        for (int i = 0; i < users.n; i++) printf("%s ", users.v[i]);
        printf("\n");
    }
}

static void cmd_files(const char* name) {
    pkg* p = find(&installed, name);
    if (!p) die("%s isn't installed", name);
    for (int i = 0; i < p->files.n; i++) printf("%s\n", p->files.v[i]);
}

static void cmd_owner(const char* path) {
    char abs[512];
    if (path[0] == '/') snprintf(abs, sizeof abs, "%s", path);
    else {
        char cwd[256];
        if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, "/");
        snprintf(abs, sizeof abs, "%s/%s", strcmp(cwd, "/") ? cwd : "", path);
    }
    pkg* p = owner_of(abs, NULL);
    if (!p) {
        // Commands: `pkg owner ls` finds /bin/ls.elf.b64.
        char* bin = fmt("/bin/%s.elf.b64", path);
        p = owner_of(bin, NULL);
        if (p) snprintf(abs, sizeof abs, "%s", bin);
        free(bin);
    }
    if (!p) die("no package has %s", abs);
    printf("%s: %s\n", abs, p->name);
}

static void cmd_install(int argc, char** argv) {
    need_root("install");
    strs order = {0}, stack = {0};
    for (int i = 0; i < argc; i++) {
        size_t n = strlen(argv[i]);
        if (n > 5 && !strcmp(argv[i] + n - 5, ".kpkg")) {
            // A package file: it's trusted because root asked for it.
            size_t len;
            char* data = read_all(argv[i], &len);
            if (!data) die("can't read %s", argv[i]);
            char hash[65];
            sha256_hex(data, len, hash);
            free(data);
            printf("installing %s (a file, not from a signed repository)\n", argv[i]);
            char* name = install_file(argv[i], hash);
            pkg* p = find(&installed, name);
            for (int d = 0; d < p->depends.n; d++)
                if (!find(&installed, p->depends.v[d])) resolve(p->depends.v[d], &order, &stack);
        } else {
            resolve(argv[i], &order, &stack);
        }
    }
    int n = install_order(&order);
    if (!n && order.n) printf("already installed, at the newest version\n");
}

static void remove_one(pkg* p) {
    for (int i = 0; i < p->files.n; i++) {
        const char* f = p->files.v[i];
        if (has_path(&p->conffiles, f)) {
            char now[65];
            file_hash(f, now);
            if (now[0] && strcmp(now, p->hashes.v[i])) {
                printf("  kept %s (you changed it)\n", f);
                continue;
            }
        }
        if (owner_of(f, p->name)) continue;
        unlink(f);
    }
    // Deepest first; only empty ones go.
    for (int i = p->dirs.n - 1; i >= 0; i--) rmdir(p->dirs.v[i]);
    char* rec = fmt("%s/%s", DB_DIR, p->name);
    unlink(rec);
    free(rec);
    drop(&installed, p->name);
}

static void cmd_remove(int argc, char** argv) {
    need_root("remove");
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "-f")) {
            force = 1;
            continue;
        }
        pkg* p = find(&installed, argv[i]);
        if (!p) die("%s isn't installed", argv[i]);
        if (p->required && !force) die("%s is part of every system; -f removes it anyway", p->name);
        for (int j = 0; j < installed.n && !force; j++)
            if (installed.v[j] != p && has(&installed.v[j]->depends, p->name)) die("%s needs %s (-f removes it anyway)", installed.v[j]->name, p->name);
        printf("removing %s %s\n", p->name, p->version);
        remove_one(p);
    }
}

static void cmd_upgrade(void) {
    need_root("upgrade");
    if (!available.n) die("no package lists: pkg update first");
    strs order = {0}, stack = {0};
    for (int i = 0; i < installed.n; i++)
        if (find(&available, installed.v[i]->name)) resolve(installed.v[i]->name, &order, &stack);
    // Packages every system has, new since this one was installed.
    for (int i = 0; i < available.n; i++)
        if (available.v[i]->required) resolve(available.v[i]->name, &order, &stack);
    int n = install_order(&order);
    printf(n ? "%d package%s upgraded or added\n" : "everything is up to date\n", n, n == 1 ? "" : "s");
}

static void cmd_verify(int argc, char** argv) {
    int bad = 0, checked = 0;
    for (int i = 0; i < installed.n; i++) {
        pkg* p = installed.v[i];
        if (argc && !has(&(strs){argv, argc, argc}, p->name)) continue;
        for (int j = 0; j < p->files.n; j++) {
            char now[65];
            file_hash(p->files.v[j], now);
            checked++;
            if (!now[0]) {
                printf("missing   %s (%s)\n", p->files.v[j], p->name);
                bad++;
            } else if (strcmp(now, p->hashes.v[j])) {
                printf("%s %s (%s)\n", has_path(&p->conffiles, p->files.v[j]) ? "changed  " : "DAMAGED  ", p->files.v[j], p->name);
                if (!has_path(&p->conffiles, p->files.v[j])) bad++;
            }
        }
    }
    printf("%d files checked, %d missing or damaged\n", checked, bad);
    if (bad) {
        printf("pkg install <package> puts them back\n");
        exit(1);
    }
}

static void usage(void) {
    printf("usage: pkg update | list [-i|-u] | search <text> | info <name> | files <name> | owner <path>\n"
           "       pkg install <name|file.kpkg>... | remove [-f] <name>... | upgrade | verify [name]...\n");
    exit(2);
}

int main(int argc, char** argv) {
    if (argc < 2) usage();
    const char* cmd = argv[1];
    argc -= 2;
    argv += 2;
    load_sources();
    load_installed();
    if (strcmp(cmd, "update")) load_available();
    if (!strcmp(cmd, "update")) cmd_update();
    else if (!strcmp(cmd, "list")) cmd_list(argc, argv);
    else if (!strcmp(cmd, "search") && argc == 1) cmd_search(argv[0]);
    else if (!strcmp(cmd, "info") && argc == 1) cmd_info(argv[0]);
    else if (!strcmp(cmd, "files") && argc == 1) cmd_files(argv[0]);
    else if (!strcmp(cmd, "owner") && argc == 1) cmd_owner(argv[0]);
    else if (!strcmp(cmd, "install") && argc) cmd_install(argc, argv);
    else if (!strcmp(cmd, "remove") && argc) cmd_remove(argc, argv);
    else if (!strcmp(cmd, "upgrade") && !argc) cmd_upgrade();
    else if (!strcmp(cmd, "verify")) cmd_verify(argc, argv);
    else usage();
    return 0;
}
