/* Kestrel OS - network commands for the terminal: net, ping, host, wget
 * ping and wget keep running after the command returns (as a terminal
 * "job" that ticks ten times a second), so the desktop never freezes.
 * Ctrl+C stops them. */
#include "net.h"

static void finish_job(term_t *t)
{
    if (t->job_data) kfree(t->job_data);
    t->job_data = NULL;
    t->job = NULL;
    if (!t->win->closing) shell_prompt(t);
}

void cmd_net(int argc, char **argv)
{
    struct net_status s;
    if (argc > 1 && !strcmp(argv[1], "renew")) {
        net_renew();
        kprintf("Asking for a new address...\n");
        return;
    }
    if (argc > 1 && !strcmp(argv[1], "static")) {
        uint32_t ip, gw, dns, mask = IP4(255, 255, 255, 0);
        if (argc < 4 || !str_to_ip(argv[2], &ip) || !str_to_ip(argv[3], &gw)) {
            kprintf("Usage: net static <address> <router> [dns]\n");
            kprintf("For example: net static 192.168.1.50 192.168.1.1\n");
            kprintf("(Pick an address your router isn't giving to anything else.)\n");
            return;
        }
        if (argc < 5 || !str_to_ip(argv[4], &dns)) dns = gw;
        net_set_static(ip, mask, gw, dns);
        kprintf("Using %s with router %s. Try: ping %s\n", argv[2], argv[3], argv[3]);
        return;
    }
    net_get_status(&s);
    if (s.card && argc > 1 && !strcmp(argv[1], "card")) {
        kprintf("Card:     %s\n", s.card_name);
        net_card_details();
        return;
    }
    if (!s.card) {
        kprintf("No network card that Kestrel knows was found.\n");
        kprintf("Drivers: Intel PRO/1000 and I21x, Realtek RTL8111/8168 and RTL8139, NE2000.\n");
        kprintf("Type 'pci' to see this computer's devices. (Wi-Fi isn't supported yet.)\n");
        return;
    }
    char ip[16], mask[16], gw[16], dns[16];
    ip_to_str(s.ip, ip);
    ip_to_str(s.mask, mask);
    ip_to_str(s.gateway, gw);
    ip_to_str(s.dns, dns);
    kprintf("Card:     %s\n", s.card_name);
    kprintf("MAC:      %02x:%02x:%02x:%02x:%02x:%02x\n", s.mac[0], s.mac[1], s.mac[2], s.mac[3], s.mac[4], s.mac[5]);
    kprintf("Cable:    %s\n", s.link ? "connected" : "unplugged");
    if (s.configured) {
        kprintf("Address:  %s  (mask %s)\n", ip, mask);
        kprintf("Router:   %s\n", gw);
        kprintf("DNS:      %s\n", dns);
    } else {
        kprintf("Address:  none yet (asking DHCP: %u requests sent, %u answers seen)\n", s.dhcp_requests, s.dhcp_replies);
        if (s.dhcp_replies) {
            static const char *kinds[] = { "?", "offer", "?", "?", "?", "OK", "refusal" };
            char a[16], f[16];
            ip_to_str(s.dhcp_last_ip, a);
            ip_to_str(s.dhcp_last_from, f);
            kprintf("Last:     %s of %s from %s, %s\n", s.dhcp_last_type >= 0 && s.dhcp_last_type <= 6 ? kinds[s.dhcp_last_type] : "?",
                    a, f, s.dhcp_last_ours ? "for us" : "for another computer");
        }
    }
    kprintf("Packets:  %u received, %u sent\n", s.rx_packets, s.tx_packets);
    if (!s.configured && s.link)
        kprintf("No answer from the network yet. 'net card' shows what the card reports.\n");
}

/* ---- ping ---- */
struct pingjob {
    char host[128];
    uint32_t ip, next, started, sum, min, max;
    int sent, got, count;
    bool resolved;
};
static term_t *ping_term;

static void ping_reply(uint32_t from, uint16_t seq, uint32_t ms)
{
    term_t *t = ping_term;
    if (!t || !t->job_data) return;
    struct pingjob *p = t->job_data;
    char a[16];
    ip_to_str(from, a);
    g_term_out = t;
    kprintf("Reply from %s: seq=%u time=%u ms\n", a, seq, ms);
    p->got++;
    p->sum += ms;
    if (ms < p->min) p->min = ms;
    if (ms > p->max) p->max = ms;
}

static void ping_job(term_t *t, bool cancel)
{
    struct pingjob *p = t->job_data;
    uint32_t now = timer_ms();
    g_term_out = t;
    if (!p->resolved && !cancel) {
        int k = dns_lookup(p->host, &p->ip);
        if (k == 0 && now - p->started < 8000) return;
        if (k <= 0) {
            kprintf("ping: couldn't find %s\n", p->host);
            ping_term = NULL;
            finish_job(t);
            return;
        }
        p->resolved = true;
        char a[16];
        ip_to_str(p->ip, a);
        kprintf("Pinging %s [%s]:\n", p->host, a);
        p->next = now;
    }
    bool done = cancel || (p->sent >= p->count && now - p->next > 0 && (int32_t)(now - p->next) >= 0);
    if (!cancel && p->sent < p->count && (int32_t)(now - p->next) >= 0) {
        net_ping(p->ip, (uint16_t)(p->sent + 1), ping_reply);
        p->sent++;
        p->next = now + 1000;
        done = false;
    }
    if (done) {
        if (cancel) kprintf("^C\n");
        kprintf("%d sent, %d received", p->sent, p->got);
        if (p->got) kprintf(", time min %u / avg %u / max %u ms", p->min, p->sum / (uint32_t)p->got, p->max);
        kprintf("\n");
        ping_term = NULL;
        finish_job(t);
    }
}

void cmd_ping(int argc, char **argv)
{
    if (argc < 2) {
        kprintf("usage: ping <name or address> [count]   e.g. ping example.com\n");
        return;
    }
    if (!net_ready()) {
        kprintf("ping: the network isn't connected (type 'net' for details)\n");
        return;
    }
    term_t *t = g_term_out;
    if (!t || ping_term) {
        kprintf("ping: already running in another terminal\n");
        return;
    }
    struct pingjob *p = kzalloc(sizeof *p);
    if (!p) return;
    strncpy(p->host, argv[1], sizeof p->host - 1);
    p->count = argc > 2 ? atoi(argv[2]) : 4;
    if (p->count < 1) p->count = 1;
    if (p->count > 100) p->count = 100;
    p->min = 0xFFFFFFFF;
    p->started = timer_ms();
    ping_term = t;
    t->job_data = p;
    t->job = ping_job;
}

/* ---- host ---- */
struct hostjob { char name[128]; uint32_t started; };

static void host_job(term_t *t, bool cancel)
{
    struct hostjob *h = t->job_data;
    g_term_out = t;
    uint32_t ip;
    int k = cancel ? -1 : dns_lookup(h->name, &ip);
    if (k == 0 && timer_ms() - h->started < 8000) return;
    if (k == 1) {
        char a[16];
        ip_to_str(ip, a);
        kprintf("%s has address %s\n", h->name, a);
    } else {
        kprintf("%s: not found\n", h->name);
    }
    finish_job(t);
}

void cmd_host(int argc, char **argv)
{
    if (argc < 2) { kprintf("usage: host <name>\n"); return; }
    if (!net_ready()) { kprintf("host: the network isn't connected\n"); return; }
    struct hostjob *h = kzalloc(sizeof *h);
    if (!h || !g_term_out) return;
    strncpy(h->name, argv[1], sizeof h->name - 1);
    h->started = timer_ms();
    g_term_out->job_data = h;
    g_term_out->job = host_job;
}

/* ---- wget ---- */
struct wgetjob { struct http_req *r; char path[256]; uint32_t last_print, last_bytes; };

static void wget_job(term_t *t, bool cancel)
{
    struct wgetjob *j = t->job_data;
    g_term_out = t;
    if (cancel) {
        kprintf("^C\n");
        http_free(j->r);
        finish_job(t);
        return;
    }
    struct http_req *r = j->r;
    if (r->state == HTTP_BUSY) {
        uint32_t now = timer_ms();
        if (r->received && r->received != j->last_bytes && now - j->last_print > 1000) {
            char a[24];
            fs_format_size(r->received, a, sizeof a);
            kprintf("  %s so far\n", a);
            j->last_print = now;
            j->last_bytes = r->received;
        }
        return;
    }
    if (r->state == HTTP_FAILED) {
        kprintf("wget: %s\n", r->error);
    } else {
        int err = fs_write(j->path, r->body, r->body_len);
        char a[24];
        fs_format_size(r->body_len, a, sizeof a);
        if (err) kprintf("wget: couldn't save %s: %s\n", j->path, fs_strerror(err));
        else kprintf("Saved %s (%s, HTTP %d%s%s)\n", j->path, a, r->status, r->content_type[0] ? ", " : "", r->content_type);
        if (r->secure) kprintf("Secure connection: %s, certificate checked\n", r->tls_info);
    }
    http_free(r);
    finish_job(t);
}

void cmd_wget(int argc, char **argv)
{
    if (argc < 2) {
        kprintf("usage: wget <address> [file]   e.g. wget http://example.com/ page.html\n");
        return;
    }
    if (!net_ready()) {
        kprintf("wget: the network isn't connected (type 'net' for details)\n");
        return;
    }
    struct wgetjob *j = kzalloc(sizeof *j);
    if (!j || !g_term_out) return;
    const char *name = NULL;
    if (argc > 2) {
        name = argv[2];
    } else {
        const char *u = argv[1], *b = NULL;
        const char *s = strstr(u, "://");
        s = s ? s + 3 : u;
        for (const char *p = s; *p && *p != '?' && *p != '#'; p++) if (*p == '/') b = p + 1;
        name = (b && *b && *b != '?') ? b : "index.html";
    }
    char clean[128];
    int n = 0;
    for (const char *p = name; *p && *p != '?' && *p != '#' && n < 100; p++) clean[n++] = *p;
    clean[n] = 0;
    fs_join(g_term_out->cwd, clean, j->path);
    j->r = http_get(argv[1]);
    if (!j->r) { kfree(j); return; }
    kprintf("Downloading %s ...\n", argv[1]);
    g_term_out->job_data = j;
    g_term_out->job = wget_job;
}
