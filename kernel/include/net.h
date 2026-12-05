/* Kestrel OS - networking: Ethernet cards, TCP/IP, DNS, HTTP */
#ifndef NET_H
#define NET_H
#include "kernel.h"

/* ---- network cards (ne2k.c, rtl8139.c, e1000.c, rtl8168.c) ---- */
struct netif {
    const char *name;
    uint8_t mac[6];
    bool (*send)(const void *frame, uint32_t len);
    int (*poll)(void *buf, uint32_t max);       /* one received frame, or 0 */
    bool (*link_up)(void);
    uint32_t max_window;           /* small on-card buffers: don't let TCP send more than this */
    void (*details)(void);         /* optional: print what the card reports (net card) */
};
bool ne2k_probe(struct netif *n);
bool rtl8139_probe(struct netif *n);
bool e1000_probe(struct netif *n);
bool rtl8168_probe(struct netif *n);

/* ---- addresses: IPv4 addresses are kept in network byte order ---- */
static inline uint16_t htons(uint16_t v) { return (uint16_t)(v << 8 | v >> 8); }
static inline uint16_t ntohs(uint16_t v) { return htons(v); }
static inline uint32_t htonl(uint32_t v) { return __builtin_bswap32(v); }
static inline uint32_t ntohl(uint32_t v) { return __builtin_bswap32(v); }
#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
void ip_to_str(uint32_t ip, char *out);        /* out: 16 bytes */
bool str_to_ip(const char *s, uint32_t *ip);

/* ---- the stack (net.c) ---- */
struct net_status {
    bool card, link, configured;
    const char *card_name;
    uint8_t mac[6];
    uint32_t ip, mask, gateway, dns;
    uint32_t rx_packets, tx_packets;
    uint32_t rx_other;                 /* frames for other computers, ignored */
    uint32_t dhcp_requests, dhcp_replies;   /* address requests sent; any DHCP answers seen */
    int dhcp_last_type;                /* the last answer: 2 offer, 5 ack, 6 nak */
    bool dhcp_last_ours;               /* ...and whether it was meant for us */
    uint32_t dhcp_last_ip, dhcp_last_from;
};
void net_init(void);
void net_poll(void);                           /* call often: receives frames, runs timers */
void net_get_status(struct net_status *s);
bool net_ready(void);                          /* card found and address configured */
bool net_is_browser_relay(void);               /* v86's fetch() network in the browser version */
void net_renew(void);                          /* ask DHCP again */
void net_set_static(uint32_t ip, uint32_t mask, uint32_t gw, uint32_t dns);
void net_card_details(void);                   /* the card driver's own report */

/* ping: send an echo request; replies arrive through the callback */
typedef void (*ping_cb)(uint32_t from, uint16_t seq, uint32_t ms);
bool net_ping(uint32_t ip, uint16_t seq, ping_cb cb);

/* DNS: 1 = found (ip set), 0 = still asking (call again), -1 = no such name */
int dns_lookup(const char *name, uint32_t *ip);

/* TCP client connections */
enum { TCP_CONNECTING, TCP_OPEN, TCP_CLOSED, TCP_ERROR };
int tcp_connect(uint32_t ip, uint16_t port);   /* returns a handle, or -1 */
int tcp_state(int c);
const char *tcp_error(int c);
int tcp_send(int c, const void *data, int len);   /* bytes accepted */
int tcp_recv(int c, void *buf, int max);       /* bytes read; 0 = nothing yet; -1 = closed and drained */
void tcp_close(int c);                         /* also frees the handle */

/* ---- HTTP (http.c) ---- */
struct http_req {
    char url[512];
    int state;                     /* HTTP_BUSY, HTTP_DONE, HTTP_FAILED */
    int status;                    /* 200, 404, ... */
    char error[128];
    char content_type[64];
    char location[512];
    uint8_t *body;
    uint32_t body_len, expected;   /* expected = Content-Length, or 0 if unknown */
    uint32_t received;             /* raw bytes so far (for progress) */
    uint32_t expected_hdr;         /* size of the headers, once seen */
    bool secure;                   /* fetched over TLS (https) */
    bool via_browser;              /* the browser version fetched it for us */
    char tls_info[48];             /* e.g. "TLS 1.3, AES-128-GCM" */
    /* private */
    int phase, conn, redirects;
    bool https;
    struct tls *tls;
    char host[128], path[400];
    uint16_t port;
    uint32_t ip, started;
    uint8_t *raw;
    uint32_t raw_len, raw_cap;
};
enum { HTTP_BUSY, HTTP_DONE, HTTP_FAILED };
struct http_req *http_get(const char *url);
void http_poll_all(void);                      /* net_poll calls this */
void http_free(struct http_req *r);
void url_resolve(const char *base, const char *rel, char *out);   /* out: 512 bytes */

#endif
