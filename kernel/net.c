/* Kestrel OS - TCP/IP
 *
 * A small network stack, driven by polling: net_poll() runs from the
 * desktop's main loop, takes frames from the network card, answers ARP and
 * ping, and moves TCP along. Everything is event driven, so nothing ever
 * waits on the network with the desktop frozen.
 *
 *   Ethernet  -> ARP (who has this IP?), IPv4
 *   IPv4      -> ICMP (ping), UDP (DHCP, DNS), TCP (web pages)
 *
 * Limits, on purpose: IPv4 only, no fragment reassembly, TCP keeps only the
 * next in-order segment (the sender resends anything we drop).
 */
#include "net.h"

struct eth { uint8_t dst[6], src[6]; uint16_t type; } __attribute__((packed));
struct arp { uint16_t htype, ptype; uint8_t hlen, plen; uint16_t op; uint8_t sha[6]; uint32_t spa; uint8_t tha[6]; uint32_t tpa; } __attribute__((packed));
struct ipv4 { uint8_t vihl, tos; uint16_t len, id, frag; uint8_t ttl, proto; uint16_t csum; uint32_t src, dst; } __attribute__((packed));
struct icmp { uint8_t type, code; uint16_t csum, id, seq; } __attribute__((packed));
struct udp { uint16_t sport, dport, len, csum; } __attribute__((packed));
struct tcp { uint16_t sport, dport; uint32_t seq, ack; uint8_t off, flags; uint16_t win, csum, urg; } __attribute__((packed));

#define ETH_IP 0x0800
#define ETH_ARP 0x0806
#define P_ICMP 1
#define P_TCP 6
#define P_UDP 17
#define BROADCAST 0xFFFFFFFFu

static struct netif nic;
static bool have_nic, link_was_up;
static uint8_t my_mac[6];
static uint32_t my_ip, my_mask, my_gw, my_dns;
static uint32_t rx_count, tx_count, rx_other;
static uint8_t frame_out[1600], frame_in[1600];
static const uint8_t bcast_mac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

static uint32_t rand32(void)
{
    static uint32_t s;
    if (!s) {
        uint32_t lo, hi;
        __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
        s = lo ^ hi ^ 0x5A17C0DEu;
    }
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return s;
}

/* ---- text forms of addresses ---- */
void ip_to_str(uint32_t ip, char *out)
{
    const uint8_t *b = (const uint8_t *)&ip;
    ksnprintf(out, 16, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

bool str_to_ip(const char *s, uint32_t *ip)
{
    uint8_t b[4];
    for (int i = 0; i < 4; i++) {
        if (*s < '0' || *s > '9') return false;
        int v = 0;
        while (*s >= '0' && *s <= '9') { v = v * 10 + (*s++ - '0'); if (v > 255) return false; }
        b[i] = (uint8_t)v;
        if (i < 3 && *s++ != '.') return false;
    }
    if (*s) return false;
    memcpy(ip, b, 4);
    return true;
}

/* ---- checksums ---- */
static uint32_t sum16(const void *data, uint32_t len, uint32_t sum)
{
    const uint8_t *p = data;
    while (len > 1) { sum += (uint32_t)p[0] << 8 | p[1]; p += 2; len -= 2; }
    if (len) sum += (uint32_t)p[0] << 8;
    return sum;
}

static uint16_t fold(uint32_t sum)
{
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return htons((uint16_t)~sum);
}

static uint16_t pseudo_csum(uint32_t src, uint32_t dst, uint8_t proto, const void *seg, uint32_t len)
{
    uint32_t s = sum16(&src, 4, 0);
    s = sum16(&dst, 4, s);
    s += proto;
    s += len;
    return fold(sum16(seg, len, s));
}

/* ---- Ethernet ---- */
static void eth_send(const uint8_t *dst, uint16_t type, const void *payload, uint32_t len)
{
    if (!have_nic || len > 1500) return;
    struct eth *e = (struct eth *)frame_out;
    memcpy(e->dst, dst, 6);
    memcpy(e->src, my_mac, 6);
    e->type = htons(type);
    memcpy(frame_out + 14, payload, len);
    uint32_t total = 14 + len;
    if (total < 60) { memset(frame_out + total, 0, 60 - total); total = 60; }
    if (nic.send(frame_out, total)) tx_count++;
}

/* ---- ARP ---- */
#define NARP 16
static struct { uint32_t ip; uint8_t mac[6]; bool valid; } arp_cache[NARP];
#define NPEND 8
static struct { bool used; uint32_t hop, since, last_req; uint16_t len; uint8_t data[1500]; } pend[NPEND];

static void arp_request(uint32_t ip)
{
    struct arp a = { htons(1), htons(ETH_IP), 6, 4, htons(1), { 0 }, my_ip, { 0 }, ip };
    memcpy(a.sha, my_mac, 6);
    eth_send(bcast_mac, ETH_ARP, &a, sizeof a);
}

static const uint8_t *arp_find(uint32_t ip)
{
    for (int i = 0; i < NARP; i++)
        if (arp_cache[i].valid && arp_cache[i].ip == ip) return arp_cache[i].mac;
    return NULL;
}

static void arp_learn(uint32_t ip, const uint8_t *mac)
{
    int slot = -1;
    for (int i = 0; i < NARP; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) { slot = i; break; }
        if (!arp_cache[i].valid && slot < 0) slot = i;
    }
    if (slot < 0) slot = (int)(rand32() % NARP);
    arp_cache[slot].ip = ip;
    memcpy(arp_cache[slot].mac, mac, 6);
    arp_cache[slot].valid = true;
    for (int i = 0; i < NPEND; i++) {             /* send what was waiting for this address */
        if (pend[i].used && pend[i].hop == ip) {
            eth_send(mac, ETH_IP, pend[i].data, pend[i].len);
            pend[i].used = false;
        }
    }
}

static void arp_input(const struct arp *a, uint32_t len)
{
    if (len < sizeof *a || ntohs(a->ptype) != ETH_IP) return;
    if (a->spa) arp_learn(a->spa, a->sha);
    if (ntohs(a->op) == 1 && my_ip && a->tpa == my_ip) {
        struct arp r = { htons(1), htons(ETH_IP), 6, 4, htons(2), { 0 }, my_ip, { 0 }, a->spa };
        memcpy(r.sha, my_mac, 6);
        memcpy(r.tha, a->sha, 6);
        eth_send(a->sha, ETH_ARP, &r, sizeof r);
    }
}

/* ---- IPv4 ---- */
static void ip_send(uint32_t dst, uint8_t proto, const void *payload, uint32_t len)
{
    static uint8_t pkt[1500];
    static uint16_t ident;
    if (len + 20 > 1500) return;
    struct ipv4 *h = (struct ipv4 *)pkt;
    h->vihl = 0x45;
    h->tos = 0;
    h->len = htons((uint16_t)(20 + len));
    h->id = htons(++ident);
    h->frag = htons(0x4000);                  /* don't fragment */
    h->ttl = 64;
    h->proto = proto;
    h->csum = 0;
    h->src = my_ip;
    h->dst = dst;
    h->csum = fold(sum16(h, 20, 0));
    memcpy(pkt + 20, payload, len);
    if (dst == BROADCAST) {
        eth_send(bcast_mac, ETH_IP, pkt, 20 + len);
        return;
    }
    uint32_t hop = ((dst & my_mask) == (my_ip & my_mask) || !my_gw) ? dst : my_gw;
    const uint8_t *mac = arp_find(hop);
    if (mac) {
        eth_send(mac, ETH_IP, pkt, 20 + len);
        return;
    }
    for (int i = 0; i < NPEND; i++) {
        if (!pend[i].used) {
            pend[i].used = true;
            pend[i].hop = hop;
            pend[i].since = pend[i].last_req = timer_ms();
            pend[i].len = (uint16_t)(20 + len);
            memcpy(pend[i].data, pkt, 20 + len);
            break;
        }
    }
    arp_request(hop);
}

/* ---- ICMP ---- */
static ping_cb ping_callback;
static struct { uint16_t seq; uint32_t sent; } pings[8];

bool net_ping(uint32_t ip, uint16_t seq, ping_cb cb)
{
    if (!net_ready()) return false;
    uint8_t buf[8 + 32];
    struct icmp *m = (struct icmp *)buf;
    m->type = 8;
    m->code = 0;
    m->csum = 0;
    m->id = htons(0x4B53);
    m->seq = htons(seq);
    for (int i = 0; i < 32; i++) buf[8 + i] = (uint8_t)('a' + i % 23);
    m->csum = fold(sum16(buf, sizeof buf, 0));
    ping_callback = cb;
    pings[seq % 8].seq = seq;
    pings[seq % 8].sent = timer_ms();
    ip_send(ip, P_ICMP, buf, sizeof buf);
    return true;
}

static void icmp_input(const struct ipv4 *ip, const uint8_t *data, uint32_t len)
{
    if (len < 8) return;
    const struct icmp *m = (const struct icmp *)data;
    if (m->type == 8) {                          /* someone is pinging us: answer */
        static uint8_t reply[1480];
        if (len > sizeof reply) return;
        memcpy(reply, data, len);
        struct icmp *r = (struct icmp *)reply;
        r->type = 0;
        r->csum = 0;
        r->csum = fold(sum16(reply, len, 0));
        ip_send(ip->src, P_ICMP, reply, len);
    } else if (m->type == 0 && ntohs(m->id) == 0x4B53 && ping_callback) {
        uint16_t seq = ntohs(m->seq);
        if (pings[seq % 8].seq == seq)
            ping_callback(ip->src, seq, timer_ms() - pings[seq % 8].sent);
    }
}

/* ---- UDP ---- */
typedef void (*udp_cb)(uint32_t from, uint16_t sport, const uint8_t *data, uint32_t len);
#define NUDP 4
static struct { uint16_t port; udp_cb cb; } udp_socks[NUDP];

static void udp_bind(uint16_t port, udp_cb cb)
{
    for (int i = 0; i < NUDP; i++)
        if (!udp_socks[i].port || udp_socks[i].port == port) { udp_socks[i].port = port; udp_socks[i].cb = cb; return; }
}

static void udp_send(uint32_t dst, uint16_t sport, uint16_t dport, const void *data, uint32_t len)
{
    static uint8_t seg[1480];
    if (len + 8 > sizeof seg) return;
    struct udp *u = (struct udp *)seg;
    u->sport = htons(sport);
    u->dport = htons(dport);
    u->len = htons((uint16_t)(8 + len));
    u->csum = 0;
    memcpy(seg + 8, data, len);
    u->csum = pseudo_csum(my_ip, dst, P_UDP, seg, 8 + len);
    if (!u->csum) u->csum = 0xFFFF;
    ip_send(dst, P_UDP, seg, 8 + len);
}

static void udp_input(const struct ipv4 *ip, const uint8_t *data, uint32_t len)
{
    if (len < 8) return;
    const struct udp *u = (const struct udp *)data;
    uint32_t ulen = ntohs(u->len);
    if (ulen < 8 || ulen > len) return;
    uint16_t dport = ntohs(u->dport);
    for (int i = 0; i < NUDP; i++)
        if (udp_socks[i].port == dport && udp_socks[i].cb)
            udp_socks[i].cb(ip->src, ntohs(u->sport), data + 8, ulen - 8);
}

/* ---- DHCP: getting an address ---- */
enum { D_IDLE, D_DISCOVER, D_REQUEST, D_BOUND };
static int dhcp_state;
static uint32_t dhcp_xid, dhcp_offer, dhcp_server, dhcp_sent, dhcp_tries;
static uint32_t dhcp_requests, dhcp_replies;
static struct { int type; bool ours; uint32_t ip, from; } dhcp_last;   /* the last DHCP answer seen */

struct dhcp {
    uint8_t op, htype, hlen, hops;
    uint32_t xid;
    uint16_t secs, flags;
    uint32_t ciaddr, yiaddr, siaddr, giaddr;
    uint8_t chaddr[16], sname[64], file[128];
    uint32_t magic;
    uint8_t options[312];
} __attribute__((packed));

static void dhcp_send(int type)
{
    static struct dhcp d;
    memset(&d, 0, sizeof d);
    d.op = 1;
    d.htype = 1;
    d.hlen = 6;
    d.xid = dhcp_xid;
    d.flags = htons(0x8000);                   /* please broadcast the answer */
    memcpy(d.chaddr, my_mac, 6);
    d.magic = htonl(0x63825363);
    uint8_t *o = d.options;
    *o++ = 53; *o++ = 1; *o++ = (uint8_t)type;
    if (type == 3) {
        *o++ = 50; *o++ = 4; memcpy(o, &dhcp_offer, 4); o += 4;
        *o++ = 54; *o++ = 4; memcpy(o, &dhcp_server, 4); o += 4;
    }
    *o++ = 61; *o++ = 7; *o++ = 1; memcpy(o, my_mac, 6); o += 6;   /* client id: our MAC */
    *o++ = 57; *o++ = 2; *o++ = 0x02; *o++ = 0x40;             /* we take replies up to 576 bytes */
    *o++ = 12; *o++ = 7; memcpy(o, "kestrel", 7); o += 7;      /* our host name */
    *o++ = 55; *o++ = 3; *o++ = 1; *o++ = 3; *o++ = 6;        /* we'd like: mask, router, DNS */
    *o++ = 255;
    uint32_t size = (uint32_t)(o - (uint8_t *)&d);
    if (size < 300) size = 300;            /* BOOTP's minimum: many routers ignore shorter */
    uint32_t save = my_ip;
    my_ip = 0;
    udp_send(BROADCAST, 68, 67, &d, size);
    dhcp_requests++;
    my_ip = save;
    dhcp_sent = timer_ms();
}

static void dhcp_input(uint32_t from, uint16_t sport, const uint8_t *data, uint32_t len)
{
    const struct dhcp *d = (const struct dhcp *)data;
    if (len >= 240 && d->op == 2) {
        /* remember it for `net`, even when it's another computer's (we hear everything) */
        dhcp_replies++;
        dhcp_last.ours = d->xid == dhcp_xid && !memcmp(d->chaddr, my_mac, 6);
        dhcp_last.ip = d->yiaddr;
        dhcp_last.from = from;
        dhcp_last.type = 0;
        for (const uint8_t *q = d->options, *qe = data + len; q + 2 < qe && *q != 255; q += *q ? 2 + q[1] : 1)
            if (q[0] == 53) { dhcp_last.type = q[2]; break; }
    }
    if (len < 240 || d->op != 2 || d->xid != dhcp_xid || ntohl(d->magic) != 0x63825363) return;
    int type = 0;
    uint32_t mask = 0, router = 0, dns = 0, server = 0;
    const uint8_t *o = d->options, *end = data + len;
    while (o < end && *o != 255) {
        if (*o == 0) { o++; continue; }
        if (o + 2 > end || o + 2 + o[1] > end) break;
        uint8_t code = o[0], l = o[1];
        const uint8_t *v = o + 2;
        if (code == 53 && l >= 1) type = v[0];
        if (code == 1 && l >= 4) memcpy(&mask, v, 4);
        if (code == 3 && l >= 4) memcpy(&router, v, 4);
        if (code == 6 && l >= 4) memcpy(&dns, v, 4);
        if (code == 54 && l >= 4) memcpy(&server, v, 4);
        o += 2 + l;
    }
    if (type == 2 && dhcp_state == D_DISCOVER) {           /* an offer */
        dhcp_offer = d->yiaddr;
        dhcp_server = server ? server : from;
        dhcp_state = D_REQUEST;
        dhcp_tries = 0;
        dhcp_send(3);
    } else if (type == 5 && dhcp_state == D_REQUEST) {     /* acknowledged: we have an address */
        my_ip = d->yiaddr;
        my_mask = mask ? mask : IP4(255, 255, 255, 0);
        my_gw = router;
        my_dns = dns ? dns : router;
        dhcp_state = D_BOUND;
        char a[16];
        ip_to_str(my_ip, a);
        klog("net: address %s from DHCP\n", a);
    } else if (type == 6) {                                /* refused: start over */
        dhcp_state = D_DISCOVER;
        dhcp_send(1);
    }
}

/* `net static`: use a fixed address instead of asking DHCP */
void net_set_static(uint32_t ip, uint32_t mask, uint32_t gw, uint32_t dns)
{
    my_ip = ip;
    my_mask = mask;
    my_gw = gw;
    my_dns = dns;
    dhcp_state = D_BOUND;
    char a[16];
    ip_to_str(ip, a);
    klog("net: fixed address %s\n", a);
}

void net_renew(void)
{
    if (!have_nic) return;
    my_ip = 0;
    dhcp_xid = rand32();
    dhcp_state = D_DISCOVER;
    dhcp_tries = 0;
    dhcp_send(1);
}

/* ---- DNS ---- */
#define NDNS 16
static struct { char name[96]; uint32_t ip; int state; uint32_t asked, tries; uint16_t id; } dns_cache[NDNS];
enum { DNS_EMPTY, DNS_ASKING, DNS_FOUND, DNS_FAILED };
#define DNS_PORT 5353

static void dns_ask(int i)
{
    uint8_t q[300];
    memset(q, 0, 12);
    q[0] = (uint8_t)(dns_cache[i].id >> 8);
    q[1] = (uint8_t)dns_cache[i].id;
    q[2] = 0x01;                               /* recursion desired */
    q[5] = 1;                                  /* one question */
    uint32_t o = 12;
    const char *s = dns_cache[i].name;
    while (*s && o < 280) {
        const char *dot = strchr(s, '.');
        uint32_t l = dot ? (uint32_t)(dot - s) : (uint32_t)strlen(s);
        if (l == 0 || l > 63) break;
        q[o++] = (uint8_t)l;
        memcpy(q + o, s, l);
        o += l;
        s += l;
        if (*s == '.') s++;
    }
    q[o++] = 0;
    q[o++] = 0; q[o++] = 1;                    /* type A */
    q[o++] = 0; q[o++] = 1;                    /* class IN */
    udp_send(my_dns, DNS_PORT, 53, q, o);
    dns_cache[i].asked = timer_ms();
    dns_cache[i].tries++;
}

static uint32_t skip_name(const uint8_t *d, uint32_t len, uint32_t o)
{
    while (o < len) {
        if (d[o] == 0) return o + 1;
        if ((d[o] & 0xC0) == 0xC0) return o + 2;
        o += 1 + d[o];
    }
    return len;
}

static void dns_input(uint32_t from, uint16_t sport, const uint8_t *d, uint32_t len)
{
    if (len < 12) return;
    uint16_t id = (uint16_t)(d[0] << 8 | d[1]);
    int i = 0;
    while (i < NDNS && !(dns_cache[i].state == DNS_ASKING && dns_cache[i].id == id)) i++;
    if (i == NDNS) return;
    int rcode = d[3] & 15, qd = d[4] << 8 | d[5], an = d[6] << 8 | d[7];
    uint32_t o = 12;
    for (int k = 0; k < qd; k++) o = skip_name(d, len, o) + 4;
    for (int k = 0; k < an && o < len; k++) {
        o = skip_name(d, len, o);
        if (o + 10 > len) break;
        uint16_t type = (uint16_t)(d[o] << 8 | d[o + 1]);
        uint16_t rdlen = (uint16_t)(d[o + 8] << 8 | d[o + 9]);
        o += 10;
        if (type == 1 && rdlen == 4 && o + 4 <= len) {
            memcpy(&dns_cache[i].ip, d + o, 4);
            dns_cache[i].state = DNS_FOUND;
            return;
        }
        o += rdlen;
    }
    (void)rcode;
    dns_cache[i].state = DNS_FAILED;               /* no address in the answer */
}

/* /System/hosts: "address name [name...]" lines, like /etc/hosts */
#define NHOSTS 32
static struct { char name[64]; uint32_t ip; } hosts[NHOSTS];
static int nhosts = -1;

static void load_hosts(void)
{
    nhosts = 0;
    void *data;
    uint32_t size;
    if (!fs_ready() || fs_read("/System/hosts", &data, &size) != 0) return;
    char *p = data;
    while (*p && nhosts < NHOSTS) {
        char *line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;
        char *tok[8];
        int nt = 0;
        for (char *q = line; *q && nt < 8;) {
            while (*q == ' ' || *q == '\t' || *q == '\r') *q++ = 0;
            if (!*q) break;
            tok[nt++] = q;
            while (*q && *q != ' ' && *q != '\t' && *q != '\r') q++;
        }
        uint32_t a;
        if (nt < 2 || !str_to_ip(tok[0], &a)) continue;
        for (int i = 1; i < nt && nhosts < NHOSTS; i++) {
            strncpy(hosts[nhosts].name, tok[i], sizeof hosts[0].name - 1);
            hosts[nhosts].ip = a;
            nhosts++;
        }
    }
    kfree(data);
}

int dns_lookup(const char *name, uint32_t *ip)
{
    if (str_to_ip(name, ip)) return 1;
    if (!strcmp(name, "localhost")) { *ip = IP4(127, 0, 0, 1); return 1; }
    if (nhosts < 0) load_hosts();
    for (int i = 0; i < nhosts; i++)
        if (!strcmp(hosts[i].name, name)) { *ip = hosts[i].ip; return 1; }
    for (int i = 0; i < NDNS; i++) {
        if (dns_cache[i].state != DNS_EMPTY && !strcmp(dns_cache[i].name, name)) {
            if (dns_cache[i].state == DNS_FOUND) { *ip = dns_cache[i].ip; return 1; }
            if (dns_cache[i].state == DNS_FAILED) {
                dns_cache[i].state = DNS_EMPTY;        /* forget it, so a retry asks again */
                return -1;
            }
            return 0;
        }
    }
    if (!net_ready() || strlen(name) >= sizeof dns_cache[0].name) return -1;
    int i = 0;
    while (i < NDNS && dns_cache[i].state != DNS_EMPTY && dns_cache[i].state != DNS_FAILED) i++;
    if (i == NDNS) i = (int)(rand32() % NDNS);
    strcpy(dns_cache[i].name, name);
    dns_cache[i].state = DNS_ASKING;
    dns_cache[i].tries = 0;
    dns_cache[i].id = (uint16_t)rand32();
    dns_ask(i);
    return 0;
}

/* ---- TCP ---- */
enum { T_FREE, T_SYN_SENT, T_ESTABLISHED, T_FIN_WAIT1, T_FIN_WAIT2, T_CLOSE_WAIT, T_LAST_ACK,
       T_TIME_WAIT, T_DONE };
#define F_FIN 0x01
#define F_SYN 0x02
#define F_RST 0x04
#define F_PSH 0x08
#define F_ACK 0x10
#define NTCP 8
#define RXSIZE (64 * 1024)
#define TXSIZE (16 * 1024)
#define MSS 1460

struct tcb {
    int state;
    bool app_closed;               /* the program let go of it */
    bool fin_rcvd, fin_queued, fin_sent;
    uint32_t rip;
    uint16_t rport, lport;
    uint32_t snd_una, snd_nxt, snd_wnd, iss;
    uint32_t rcv_nxt;
    uint8_t *rx;                   /* ring */
    uint32_t rx_head, rx_len;
    uint8_t *tx;                   /* bytes from snd_una on */
    uint32_t tx_len;
    uint32_t rto, last_send, retries, opened;
    int dupacks;
    char error[64];
};
static struct tcb tcbs[NTCP];

static uint16_t rx_window(struct tcb *t)
{
    uint32_t free = RXSIZE - t->rx_len, cap = nic.max_window ? nic.max_window : 65535;
    return (uint16_t)(free > cap ? cap : free);
}

static void tcp_segment(struct tcb *t, uint8_t flags, uint32_t seq, const uint8_t *data, uint32_t len)
{
    static uint8_t seg[1500];
    struct tcp *h = (struct tcp *)seg;
    uint32_t hl = 20;
    h->sport = htons(t->lport);
    h->dport = htons(t->rport);
    h->seq = htonl(seq);
    h->ack = htonl(t->rcv_nxt);
    h->flags = flags;
    h->win = htons(rx_window(t));
    h->csum = 0;
    h->urg = 0;
    if (flags & F_SYN) {                       /* tell the other side our segment size */
        seg[20] = 2; seg[21] = 4; seg[22] = MSS >> 8; seg[23] = MSS & 0xFF;
        hl = 24;
    }
    h->off = (uint8_t)((hl / 4) << 4);
    if (len) memcpy(seg + hl, data, len);
    h->csum = pseudo_csum(my_ip, t->rip, P_TCP, seg, hl + len);
    ip_send(t->rip, P_TCP, seg, hl + len);
}

static void tcp_send_rst(uint32_t to, uint16_t sport, uint16_t dport, uint32_t seq, uint32_t ack, bool with_ack)
{
    struct tcb tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.rip = to;
    tmp.lport = sport;
    tmp.rport = dport;
    tmp.rcv_nxt = ack;
    tcp_segment(&tmp, (uint8_t)(F_RST | (with_ack ? F_ACK : 0)), seq, NULL, 0);
}

/* send whatever the window allows; fin goes out after the last byte */
static void tcp_output(struct tcb *t)
{
    if (t->state != T_ESTABLISHED && t->state != T_CLOSE_WAIT && t->state != T_FIN_WAIT1 && t->state != T_LAST_ACK)
        return;
    uint32_t wnd = t->snd_wnd ? t->snd_wnd : 1;
    for (;;) {
        uint32_t off = t->snd_nxt - t->snd_una;
        if (t->fin_sent && off > t->tx_len) break;
        uint32_t unsent = t->tx_len > off ? t->tx_len - off : 0;
        uint32_t in_flight = off;
        if (!unsent) break;
        if (in_flight >= wnd) break;
        uint32_t n = unsent;
        if (n > MSS) n = MSS;
        if (n > wnd - in_flight) n = wnd - in_flight;
        tcp_segment(t, F_ACK | F_PSH, t->snd_nxt, t->tx + off, n);
        t->snd_nxt += n;
        t->last_send = timer_ms();
    }
    if (t->fin_queued && !t->fin_sent && t->snd_nxt - t->snd_una == t->tx_len) {
        tcp_segment(t, F_FIN | F_ACK, t->snd_nxt, NULL, 0);
        t->snd_nxt++;
        t->fin_sent = true;
        t->last_send = timer_ms();
        t->state = (t->state == T_CLOSE_WAIT || t->state == T_LAST_ACK) ? T_LAST_ACK : T_FIN_WAIT1;
    }
}

static void tcp_free(struct tcb *t)
{
    if (t->rx) kfree(t->rx);
    if (t->tx) kfree(t->tx);
    memset(t, 0, sizeof *t);
}

static void tcp_fail(struct tcb *t, const char *why)
{
    strncpy(t->error, why, sizeof t->error - 1);
    t->state = T_DONE;
    if (t->app_closed) tcp_free(t);
}

static void tcp_input(const struct ipv4 *ip, const uint8_t *data, uint32_t len)
{
    if (len < 20) return;
    const struct tcp *h = (const struct tcp *)data;
    uint32_t hl = (uint32_t)(h->off >> 4) * 4;
    if (hl < 20 || hl > len) return;
    uint16_t sport = ntohs(h->sport), dport = ntohs(h->dport);
    uint32_t seq = ntohl(h->seq), ack = ntohl(h->ack);
    const uint8_t *payload = data + hl;
    uint32_t plen = len - hl;
    struct tcb *t = NULL;
    for (int i = 0; i < NTCP; i++)
        if (tcbs[i].state != T_FREE && tcbs[i].rip == ip->src && tcbs[i].rport == sport && tcbs[i].lport == dport)
            t = &tcbs[i];
    if (!t) {                                   /* nobody is listening: say so */
        if (!(h->flags & F_RST)) {
            if (h->flags & F_ACK) tcp_send_rst(ip->src, dport, sport, ack, 0, false);
            else tcp_send_rst(ip->src, dport, sport, 0, seq + plen + ((h->flags & F_SYN) ? 1 : 0), true);
        }
        return;
    }
    if (h->flags & F_RST) {
        tcp_fail(t, t->state == T_SYN_SENT ? "the server refused the connection" : "the connection was reset");
        return;
    }
    if (t->state == T_SYN_SENT) {
        if ((h->flags & (F_SYN | F_ACK)) == (F_SYN | F_ACK) && ack == t->iss + 1) {
            t->rcv_nxt = seq + 1;
            t->snd_una = t->snd_nxt = ack;
            t->snd_wnd = ntohs(h->win);
            t->state = T_ESTABLISHED;
            t->rto = 1000;
            t->retries = 0;
            tcp_segment(t, F_ACK, t->snd_nxt, NULL, 0);
            tcp_output(t);
        }
        return;
    }
    if (t->state == T_DONE) return;

    /* acknowledgements */
    if (h->flags & F_ACK) {
        if ((int32_t)(ack - t->snd_una) > 0 && (int32_t)(ack - t->snd_nxt) <= 0) {
            uint32_t n = ack - t->snd_una;
            uint32_t data_acked = n > t->tx_len ? t->tx_len : n;
            memmove(t->tx, t->tx + data_acked, t->tx_len - data_acked);
            t->tx_len -= data_acked;
            t->snd_una = ack;
            t->rto = 1000;
            t->retries = 0;
            t->dupacks = 0;
            t->last_send = timer_ms();
            if (t->fin_sent && t->snd_una == t->snd_nxt) {        /* our FIN was received */
                if (t->state == T_FIN_WAIT1) t->state = T_FIN_WAIT2;
                else if (t->state == T_LAST_ACK) { t->state = T_DONE; if (t->app_closed) { tcp_free(t); return; } }
            }
        } else if (ack == t->snd_una && t->snd_nxt != t->snd_una && !plen) {
            if (++t->dupacks == 3) {                              /* fast retransmit */
                t->snd_nxt = t->snd_una;
                t->dupacks = 0;
            }
        }
        t->snd_wnd = ntohs(h->win);
    }

    /* data, in order only */
    bool need_ack = false;
    if (plen) {
        need_ack = true;
        if (seq == t->rcv_nxt && !t->fin_rcvd && t->app_closed) {
            t->rcv_nxt += plen;                                   /* nobody will read it: accept and drop */
        } else if (seq == t->rcv_nxt && !t->fin_rcvd) {
            uint32_t room = RXSIZE - t->rx_len, n = plen < room ? plen : room;
            for (uint32_t i = 0; i < n; i++)
                t->rx[(t->rx_head + t->rx_len + i) % RXSIZE] = payload[i];
            t->rx_len += n;
            t->rcv_nxt += n;
            if (n < plen) plen = n;                               /* the rest will come again */
        }
    }
    if ((h->flags & F_FIN) && seq + plen == t->rcv_nxt && !t->fin_rcvd) {
        t->fin_rcvd = true;
        t->rcv_nxt++;
        need_ack = true;
        if (t->state == T_ESTABLISHED) t->state = T_CLOSE_WAIT;
        else if (t->state == T_FIN_WAIT1 || t->state == T_FIN_WAIT2) t->state = T_TIME_WAIT;
        t->last_send = timer_ms();
    } else if (h->flags & F_FIN) {
        need_ack = true;
    }
    if (need_ack) tcp_segment(t, F_ACK, t->snd_nxt, NULL, 0);
    tcp_output(t);
}

static void tcp_timers(void)
{
    uint32_t now = timer_ms();
    for (int i = 0; i < NTCP; i++) {
        struct tcb *t = &tcbs[i];
        if (t->state == T_FREE) continue;
        if (t->state == T_TIME_WAIT && now - t->last_send > 1000) {
            t->state = T_DONE;
            if (t->app_closed) { tcp_free(t); continue; }
        }
        if (t->state == T_DONE) {
            if (t->app_closed) tcp_free(t);
            continue;
        }
        if (t->app_closed && now - t->opened > 120000) { tcp_free(t); continue; }   /* give up on stuck closes */
        bool outstanding = t->state == T_SYN_SENT || t->snd_nxt != t->snd_una;
        if (outstanding && now - t->last_send > t->rto) {
            if (++t->retries > (t->state == T_SYN_SENT ? 5u : 8u)) {
                tcp_fail(t, t->state == T_SYN_SENT ? "the server didn't answer" : "the connection timed out");
                continue;
            }
            t->rto = t->rto < 8000 ? t->rto * 2 : 16000;
            t->last_send = now;
            if (t->state == T_SYN_SENT) {
                tcp_segment(t, F_SYN, t->iss, NULL, 0);
            } else {
                t->snd_nxt = t->snd_una;                          /* go back and resend */
                t->fin_sent = false;
                tcp_output(t);
            }
        }
    }
}

int tcp_connect(uint32_t ip, uint16_t port)
{
    if (!net_ready()) return -1;
    int i = 0;
    while (i < NTCP && tcbs[i].state != T_FREE) i++;
    if (i == NTCP) return -1;
    struct tcb *t = &tcbs[i];
    memset(t, 0, sizeof *t);
    t->rx = kmalloc(RXSIZE);
    t->tx = kmalloc(TXSIZE);
    if (!t->rx || !t->tx) { tcp_free(t); return -1; }
    static uint16_t next_port;
    if (!next_port) next_port = (uint16_t)(49152 + rand32() % 8000);
    t->rip = ip;
    t->rport = port;
    t->lport = next_port++;
    if (next_port > 65000) next_port = 49152;
    t->iss = rand32();
    t->snd_una = t->snd_nxt = t->iss + 1;
    t->state = T_SYN_SENT;
    t->rto = 1000;
    t->opened = t->last_send = timer_ms();
    tcp_segment(t, F_SYN, t->iss, NULL, 0);
    return i;
}

static struct tcb *handle(int c)
{
    if (c < 0 || c >= NTCP || tcbs[c].state == T_FREE || tcbs[c].app_closed) return NULL;
    return &tcbs[c];
}

int tcp_state(int c)
{
    struct tcb *t = handle(c);
    if (!t) return TCP_ERROR;
    switch (t->state) {
    case T_SYN_SENT: return TCP_CONNECTING;
    case T_ESTABLISHED: case T_FIN_WAIT1: case T_FIN_WAIT2: return TCP_OPEN;
    case T_DONE: return t->error[0] ? TCP_ERROR : TCP_CLOSED;
    default: return t->rx_len ? TCP_OPEN : TCP_CLOSED;
    }
}

const char *tcp_error(int c)
{
    struct tcb *t = handle(c);
    return t && t->error[0] ? t->error : "the connection failed";
}

int tcp_send(int c, const void *data, int len)
{
    struct tcb *t = handle(c);
    if (!t || len <= 0 || t->fin_queued) return 0;
    if (t->state != T_ESTABLISHED && t->state != T_CLOSE_WAIT) return 0;
    uint32_t room = TXSIZE - t->tx_len, n = (uint32_t)len < room ? (uint32_t)len : room;
    memcpy(t->tx + t->tx_len, data, n);
    t->tx_len += n;
    tcp_output(t);
    return (int)n;
}

int tcp_recv(int c, void *buf, int max)
{
    struct tcb *t = handle(c);
    if (!t) return -1;
    if (!t->rx_len) return (t->fin_rcvd || t->state == T_DONE) ? -1 : 0;
    uint16_t before = rx_window(t);
    uint32_t n = t->rx_len < (uint32_t)max ? t->rx_len : (uint32_t)max;
    for (uint32_t i = 0; i < n; i++) ((uint8_t *)buf)[i] = t->rx[(t->rx_head + i) % RXSIZE];
    t->rx_head = (t->rx_head + n) % RXSIZE;
    t->rx_len -= n;
    /* the window opened up a lot: tell the sender */
    if (before < MSS * 2 && rx_window(t) >= MSS * 2 && t->state != T_DONE && !t->fin_rcvd)
        tcp_segment(t, F_ACK, t->snd_nxt, NULL, 0);
    return (int)n;
}

void tcp_close(int c)
{
    struct tcb *t = handle(c);
    if (!t) return;
    t->app_closed = true;
    t->rx_len = 0;
    if (t->state == T_ESTABLISHED || t->state == T_CLOSE_WAIT) {
        t->fin_queued = true;
        tcp_output(t);
    } else if (t->state == T_SYN_SENT) {
        tcp_free(t);
    } else if (t->state == T_DONE) {
        tcp_free(t);
    }
}

/* ---- receiving ---- */

/* a connection's receive buffer is nearly full: leave frames waiting on the
 * card until the program reads some (some peers, like the browser version's
 * virtual router, never resend what we'd have to drop) */
static bool rx_backlogged(void)
{
    for (int i = 0; i < NTCP; i++)
        if (tcbs[i].state != T_FREE && !tcbs[i].app_closed && RXSIZE - tcbs[i].rx_len < 2 * MSS + 64) return true;
    return false;
}

static void ip_input(const uint8_t *pkt, uint32_t len)
{
    if (len < 20) return;
    const struct ipv4 *h = (const struct ipv4 *)pkt;
    uint32_t hl = (uint32_t)(h->vihl & 15) * 4;
    uint32_t total = ntohs(h->len);
    if ((h->vihl >> 4) != 4 || hl < 20 || total < hl || total > len) return;
    if (ntohs(h->frag) & 0x3FFF) return;           /* fragments: not supported */
    if (my_ip && h->dst != my_ip && h->dst != BROADCAST && (h->dst | my_mask) != BROADCAST) return;
    const uint8_t *data = pkt + hl;
    uint32_t dlen = total - hl;
    switch (h->proto) {
    case P_ICMP: icmp_input(h, data, dlen); break;
    case P_UDP: udp_input(h, data, dlen); break;
    case P_TCP: if (my_ip) tcp_input(h, data, dlen); break;
    }
}

void net_poll(void)
{
    if (!have_nic) return;
    static bool busy;
    if (busy) return;
    busy = true;
    for (int n = 0; n < 64; n++) {
        if (rx_backlogged()) {
            http_poll_all();
            if (rx_backlogged()) break;
        }
        int len = nic.poll(frame_in, sizeof frame_in);
        if (len <= 0) break;
        rx_count++;
        rng_stir((uint32_t)len);                       /* packet timing is a little random */
        if (len < 14) continue;
        /* only frames for us, broadcast or multicast (some cards accept everything) */
        if (!(frame_in[0] & 1) && memcmp(frame_in, my_mac, 6)) { rx_other++; continue; }
        const struct eth *e = (const struct eth *)frame_in;
        uint16_t type = ntohs(e->type);
        if (type == ETH_ARP) arp_input((const struct arp *)(frame_in + 14), (uint32_t)len - 14);
        else if (type == ETH_IP) ip_input(frame_in + 14, (uint32_t)len - 14);
    }

    uint32_t now = timer_ms();
    static uint32_t last_timer;
    if (now - last_timer >= 50) {
        last_timer = now;
        bool up = nic.link_up ? nic.link_up() : true;
        if (up && !link_was_up) net_renew();            /* cable plugged in: get an address */
        link_was_up = up;
        if ((dhcp_state == D_DISCOVER || dhcp_state == D_REQUEST) && now - dhcp_sent > 3000) {
            if (dhcp_state == D_REQUEST && ++dhcp_tries > 3) { dhcp_state = D_DISCOVER; dhcp_tries = 0; }
            dhcp_send(dhcp_state == D_DISCOVER ? 1 : 3);
        }
        for (int i = 0; i < NPEND; i++) {
            if (!pend[i].used) continue;
            if (now - pend[i].since > 3000) pend[i].used = false;
            else if (now - pend[i].last_req > 1000) { pend[i].last_req = now; arp_request(pend[i].hop); }
        }
        for (int i = 0; i < NDNS; i++) {
            if (dns_cache[i].state != DNS_ASKING || now - dns_cache[i].asked < 2000) continue;
            if (dns_cache[i].tries >= 3) dns_cache[i].state = DNS_FAILED;
            else dns_ask(i);
        }
        tcp_timers();
    }
    http_poll_all();
    busy = false;
}

bool net_ready(void) { return have_nic && dhcp_state == D_BOUND && my_ip; }

bool net_is_browser_relay(void) { return net_ready() && my_gw == IP4(192, 168, 86, 1) && nic.max_window; }

void net_card_details(void)
{
    if (have_nic && nic.details) nic.details();
    else kprintf("This card's driver has nothing more to report.\n");
}

void net_get_status(struct net_status *s)
{
    memset(s, 0, sizeof *s);
    s->card = have_nic;
    s->card_name = have_nic ? nic.name : "none";
    s->link = have_nic && (nic.link_up ? nic.link_up() : true);
    s->configured = net_ready();
    memcpy(s->mac, my_mac, 6);
    s->ip = my_ip;
    s->mask = my_mask;
    s->gateway = my_gw;
    s->dns = my_dns;
    s->rx_packets = rx_count;
    s->rx_other = rx_other;
    s->dhcp_requests = dhcp_requests;
    s->dhcp_replies = dhcp_replies;
    s->dhcp_last_type = dhcp_last.type;
    s->dhcp_last_ours = dhcp_last.ours;
    s->dhcp_last_ip = dhcp_last.ip;
    s->dhcp_last_from = dhcp_last.from;
    s->tx_packets = tx_count;
}

void net_init(void)
{
    memset(&nic, 0, sizeof nic);
    if (!(e1000_probe(&nic) || rtl8168_probe(&nic) || rtl8139_probe(&nic) || ne2k_probe(&nic))) {
        klog("net: no network card found\n");
        return;
    }
    have_nic = true;
    memcpy(my_mac, nic.mac, 6);
    klog("net: %s, MAC %02x:%02x:%02x:%02x:%02x:%02x\n", nic.name, my_mac[0], my_mac[1], my_mac[2],
         my_mac[3], my_mac[4], my_mac[5]);
    udp_bind(68, dhcp_input);
    udp_bind(DNS_PORT, dns_input);
    link_was_up = nic.link_up ? nic.link_up() : true;
    if (link_was_up) net_renew();
}
