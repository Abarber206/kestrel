/* Kestrel OS - HTTP client
 * Fetches http:// addresses: look the name up, connect, ask, collect the
 * answer, follow redirects, undo "chunked" encoding. Requests move along a
 * step at a time from net_poll(), so nothing waits with the desktop frozen.
 *
 * https:// goes through Kestrel's own TLS (tls.c). In the browser version
 * the emulator's virtual network can't carry TLS (it fetches pages through
 * the browser itself), so there https is handed to it as plain http. */
#include "net.h"
#include "crypto.h"
#include "tls.h"

#define MAXREQ 8
#define MAXBODY (8u << 20)
static struct http_req *reqs[MAXREQ];

enum { PH_RESOLVE, PH_CONNECT, PH_TLS, PH_RECV, PH_END };

static void drop_connection(struct http_req *r)
{
    if (r->tls) { tls_free(r->tls); r->tls = NULL; }
    if (r->conn >= 0) tcp_close(r->conn);
    r->conn = -1;
}

static void fail(struct http_req *r, const char *msg)
{
    strncpy(r->error, msg, sizeof r->error - 1);
    r->state = HTTP_FAILED;
    drop_connection(r);
}

/* the trusted root certificates: every .pem file in /System/Certificates */
static void load_roots(void)
{
    static bool loaded;
    if (loaded) return;
    loaded = true;
    static struct fs_info list[16];
    int n = fs_list("/System/Certificates", list, 16), total = 0;
    for (int i = 0; i < n; i++) {
        const char *dot = strrchr(list[i].name, '.');
        if (list[i].is_dir || !dot || strcmp(dot, ".pem")) continue;
        char path[300];
        ksnprintf(path, sizeof path, "/System/Certificates/%s", list[i].name);
        void *data;
        uint32_t size;
        if (fs_read(path, &data, &size) == 0) {
            total += certstore_add_pem(data, size);
            kfree(data);                       /* the store keeps its own copies */
        }
    }
    klog("tls: %d trusted root certificates\n", total);
}

static int64_t clock_now(void)
{
    struct rtc_time tm;
    rtc_read(&tm);
    if (tm.year < 2024) return 0;              /* the clock isn't set: skip date checks */
    return days_from_civil(tm.year, tm.month, tm.day) * 86400 + tm.hour * 3600 + tm.minute * 60 + tm.second;
}

static int io_send(void *io, const void *d, int n) { return tcp_send(*(int *)io, d, n); }
static int io_recv(void *io, void *b, int max) { return tcp_recv(*(int *)io, b, max); }

static bool lower_eq(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
        if (!x) return true;
    }
    return true;
}

/* split http://host:port/path; https:// is fetched as http:// (see above) */
static bool parse_url(struct http_req *r, const char *url)
{
    const char *p = url;
    r->https = false;
    if (lower_eq(p, "http://", 7)) p += 7;
    else if (lower_eq(p, "https://", 8)) { p += 8; r->https = true; }
    else if (strstr(p, "://")) return false;
    int n = 0;
    while (*p && *p != '/' && *p != ':' && *p != '?' && *p != '#' && n < (int)sizeof r->host - 1) r->host[n++] = *p++;
    r->host[n] = 0;
    if (!n) return false;
    r->port = r->https ? 443 : 80;
    if (*p == ':') {
        p++;
        int port = 0;
        while (*p >= '0' && *p <= '9') port = port * 10 + (*p++ - '0');
        if (port <= 0 || port > 65535) return false;
        r->port = (uint16_t)port;
    }
    n = 0;
    if (*p != '/') r->path[n++] = '/';
    while (*p && *p != '#' && n < (int)sizeof r->path - 1) {
        char c = *p++;
        if (c == ' ') {                          /* spaces aren't allowed in a request line */
            if (n < (int)sizeof r->path - 3) { r->path[n++] = '%'; r->path[n++] = '2'; r->path[n++] = '0'; }
            continue;
        }
        r->path[n++] = c;
    }
    r->path[n] = 0;
    for (char *h = r->host; *h; h++) if (*h >= 'A' && *h <= 'Z') *h = (char)(*h + 32);
    return true;
}

static void start(struct http_req *r)
{
    r->phase = PH_RESOLVE;
    r->conn = -1;
    r->raw_len = 0;
    r->received = 0;
    r->expected = 0;
    r->secure = false;
    r->tls_info[0] = 0;
    r->started = timer_ms();
}

struct http_req *http_get(const char *url)
{
    int slot = -1;
    for (int i = 0; i < MAXREQ; i++) if (!reqs[i]) { slot = i; break; }
    struct http_req *r = kzalloc(sizeof *r);
    if (!r) return NULL;
    strncpy(r->url, url, sizeof r->url - 1);
    r->conn = -1;
    if (slot < 0) { fail(r, "too many downloads at once"); return r; }
    if (!parse_url(r, url)) { fail(r, "that isn't a web address Kestrel understands"); return r; }
    if (!net_ready()) { fail(r, "the network isn't connected"); return r; }
    reqs[slot] = r;
    start(r);
    return r;
}

void http_free(struct http_req *r)
{
    if (!r) return;
    for (int i = 0; i < MAXREQ; i++) if (reqs[i] == r) reqs[i] = NULL;
    drop_connection(r);
    if (r->raw) kfree(r->raw);
    if (r->body) kfree(r->body);
    kfree(r);
}

static const char *find_header(const char *hdrs, const char *name, int *len)
{
    int nl = (int)strlen(name);
    const char *p = hdrs;
    while ((p = strstr(p, "\r\n")) != NULL) {
        p += 2;
        if (p[0] == '\r') return NULL;
        if (lower_eq(p, name, nl) && p[nl] == ':') {
            const char *v = p + nl + 1;
            while (*v == ' ') v++;
            const char *e = strstr(v, "\r\n");
            *len = e ? (int)(e - v) : (int)strlen(v);
            return v;
        }
    }
    return NULL;
}

static uint32_t parse_dec(const char *s, int len)
{
    uint32_t v = 0;
    for (int i = 0; i < len && s[i] >= '0' && s[i] <= '9'; i++) v = v * 10 + (uint32_t)(s[i] - '0');
    return v;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* make url absolute against base (out: 512 bytes) */
void url_resolve(const char *base, const char *rel, char *out)
{
    while (*rel == ' ') rel++;
    if (strstr(rel, "://") || !base[0]) { strncpy(out, rel, 511); out[511] = 0; return; }
    char b[512];
    strncpy(b, base, 511);
    b[511] = 0;
    char *hash = strchr(b, '#');
    if (hash) *hash = 0;
    char *scheme_end = strstr(b, "://");
    char *host_start = scheme_end ? scheme_end + 3 : b;
    char *path_start = strchr(host_start, '/');
    if (rel[0] == '/' && rel[1] == '/') {                      /* //host/path */
        if (scheme_end) scheme_end[1] = 0;
        ksnprintf(out, 512, "%s%s", scheme_end ? b : "http:", rel);
        return;
    }
    if (!rel[0]) { ksnprintf(out, 512, "%s", b); return; }
    if (rel[0] == '#') { ksnprintf(out, 512, "%s%s", b, rel); return; }
    if (rel[0] == '?') {
        char *q = strchr(b, '?');
        if (q) *q = 0;
        ksnprintf(out, 512, "%s%s", b, rel);
        return;
    }
    if (rel[0] == '/') {
        if (path_start) *path_start = 0;
        ksnprintf(out, 512, "%s%s", b, rel);
        return;
    }
    char *q = strchr(host_start, '?');
    if (q) *q = 0;
    char *last = path_start ? strrchr(path_start, '/') : NULL;
    if (last) last[1] = 0;
    else strcat(b, "/");
    char tmp[512];
    ksnprintf(tmp, sizeof tmp, "%s%s", b, rel);
    /* tidy "./" and "../" */
    char *ps = strstr(tmp, "://");
    ps = ps ? strchr(ps + 3, '/') : strchr(tmp, '/');
    if (!ps) { strcpy(out, tmp); return; }
    char *o = out;
    size_t pre = (size_t)(ps - tmp);
    memcpy(o, tmp, pre);
    o += pre;
    char *seg = ps;
    while (*seg) {
        if (!strncmp(seg, "/./", 3)) { seg += 2; continue; }
        if (!strncmp(seg, "/../", 4) || !strcmp(seg, "/..")) {
            while (o > out + pre && o[-1] != '/') o--;
            if (o > out + pre) o--;
            seg += 3;
            if (!*seg) *o++ = '/';
            continue;
        }
        *o++ = *seg++;
        if (o - out >= 510) break;
    }
    *o = 0;
}

static void finish(struct http_req *r)
{
    if (r->tls) {
        r->secure = true;
        strncpy(r->tls_info, tls_info(r->tls), sizeof r->tls_info - 1);
    }
    drop_connection(r);
    if (!r->raw) { fail(r, "the server sent nothing back"); return; }
    r->raw[r->raw_len] = 0;
    char *hend = strstr((char *)r->raw, "\r\n\r\n");
    if (strncmp((char *)r->raw, "HTTP/", 5) || !hend) { fail(r, "the server's answer didn't make sense"); return; }
    char *sp = strchr((char *)r->raw, ' ');
    r->status = sp ? (int)parse_dec(sp + 1, 3) : 0;
    hend[2] = 0;                                   /* headers end with a lone \r\n */
    const char *hdrs = (const char *)r->raw;
    int len;
    const char *v = find_header(hdrs, "content-type", &len);
    if (v) { int n = len < 63 ? len : 63; memcpy(r->content_type, v, (size_t)n); r->content_type[n] = 0; }
    r->location[0] = 0;
    v = find_header(hdrs, "location", &len);
    if (v) { int n = len < 511 ? len : 511; memcpy(r->location, v, (size_t)n); r->location[n] = 0; }
    v = find_header(hdrs, "x-fetch-resp-url", &len);          /* the browser version followed redirects */
    if (v && len > 7 && len < 500) { memcpy(r->url, v, (size_t)len); r->url[len] = 0; }
    bool chunked = false;
    v = find_header(hdrs, "transfer-encoding", &len);
    if (v && len >= 7 && lower_eq(v, "chunked", 7)) chunked = true;

    uint8_t *body = (uint8_t *)hend + 4;
    uint32_t blen = r->raw_len - (uint32_t)(body - r->raw);
    if (r->expected && blen > r->expected) blen = r->expected;
    uint8_t *out = kmalloc(blen + 1);
    if (!out) { fail(r, "not enough memory"); return; }
    uint32_t olen = 0;
    if (chunked) {
        uint32_t i = 0;
        while (i < blen) {
            uint32_t size = 0;
            int h;
            while (i < blen && (h = hexval((char)body[i])) >= 0) { size = size * 16 + (uint32_t)h; i++; }
            while (i < blen && body[i] != '\n') i++;
            i++;
            if (!size) break;
            if (size > blen - i) size = blen - i;
            memcpy(out + olen, body + i, size);
            olen += size;
            i += size + 2;
        }
    } else {
        memcpy(out, body, blen);
        olen = blen;
    }
    out[olen] = 0;

    if (r->status >= 300 && r->status < 400 && r->location[0] && r->status != 304) {
        kfree(out);
        char next[512];
        url_resolve(r->url, r->location, next);
        if (++r->redirects > 6) { fail(r, "the site redirected too many times"); return; }
        strcpy(r->url, next);
        if (!parse_url(r, next)) { fail(r, "the site redirected somewhere odd"); return; }
        start(r);
        return;
    }
    r->body = out;
    r->body_len = olen;
    kfree(r->raw);
    r->raw = NULL;
    r->state = HTTP_DONE;
}

static void step(struct http_req *r)
{
    if (timer_ms() - r->started > 30000) { fail(r, "the site took too long to answer"); return; }
    switch (r->phase) {
    case PH_RESOLVE: {
        int k = dns_lookup(r->host, &r->ip);
        if (k < 0) { fail(r, "couldn't find that site (no such name)"); return; }
        if (k == 0) return;
        r->conn = tcp_connect(r->ip, r->port);
        if (r->conn < 0) { fail(r, "couldn't open a connection"); return; }
        r->phase = PH_CONNECT;
        break;
    }
    case PH_CONNECT: {
        int s = tcp_state(r->conn);
        if (s == TCP_CONNECTING) return;
        if (s != TCP_OPEN && r->https && net_is_browser_relay()) {
            /* the browser version's network only carries http: it fetches the
             * page through the browser, which does the https part itself */
            drop_connection(r);
            r->https = false;
            r->via_browser = true;
            r->port = 80;
            r->phase = PH_RESOLVE;
            return;
        }
        if (s != TCP_OPEN) { fail(r, tcp_error(r->conn)); return; }
        if (r->https) {
            load_roots();
            r->tls = tls_new(r->host, io_send, io_recv, &r->conn, clock_now());
            if (!r->tls) { fail(r, "not enough memory for a secure connection"); return; }
            r->phase = PH_TLS;
            return;
        }
        r->phase = PH_TLS;
    }
        __attribute__((fallthrough));
    case PH_TLS: {
        if (r->tls) {
            int st = tls_step(r->tls);
            if (st == TLS_HANDSHAKING) return;
            if (st != TLS_OPEN) {
                char m[128];
                ksnprintf(m, sizeof m, "couldn't connect securely: %s", tls_error(r->tls));
                fail(r, m);
                return;
            }
        }
        char req[700];
        ksnprintf(req, sizeof req,
                  "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/4.0 (compatible; Kestrel/" OS_VERSION ")\r\n"
                  "Accept: text/html, text/plain, */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n",
                  r->path, r->host);
        if (r->tls) tls_write(r->tls, req, (int)strlen(req));
        else tcp_send(r->conn, req, (int)strlen(req));
        r->phase = PH_RECV;
        r->started = timer_ms();
        break;
    }
    case PH_RECV: {
        for (;;) {
            if (r->raw_len + 4096 + 1 > r->raw_cap) {
                if (r->raw_cap >= MAXBODY) { fail(r, "the file is too big (over 8 MB)"); return; }
                uint32_t cap = r->raw_cap ? r->raw_cap * 2 : 16384;
                uint8_t *n = kmalloc(cap + 1);
                if (!n) { fail(r, "not enough memory"); return; }
                if (r->raw) { memcpy(n, r->raw, r->raw_len); kfree(r->raw); }
                r->raw = n;
                r->raw_cap = cap;
            }
            int got = r->tls ? tls_read(r->tls, r->raw + r->raw_len, 4096) : tcp_recv(r->conn, r->raw + r->raw_len, 4096);
            if (got > 0) {
                r->raw_len += (uint32_t)got;
                r->received = r->raw_len;
                r->started = timer_ms();               /* still making progress */
                if (!r->expected) {
                    r->raw[r->raw_len] = 0;
                    char *e = strstr((char *)r->raw, "\r\n\r\n");
                    if (e) {
                        char save = e[2];
                        e[2] = 0;
                        int len;
                        const char *v = find_header((char *)r->raw, "content-length", &len);
                        if (v) r->expected = parse_dec(v, len);
                        e[2] = save;
                        r->expected_hdr = (uint32_t)(e + 4 - (char *)r->raw);
                    }
                }
                if (r->expected && r->raw_len >= r->expected_hdr + r->expected) { finish(r); return; }
                continue;
            }
            if (got < 0 || (!r->tls && tcp_state(r->conn) == TCP_ERROR)) { finish(r); return; }
            return;
        }
    }
    }
}

void http_poll_all(void)
{
    for (int i = 0; i < MAXREQ; i++) {
        struct http_req *r = reqs[i];
        if (r && r->state == HTTP_BUSY) step(r);
    }
}
