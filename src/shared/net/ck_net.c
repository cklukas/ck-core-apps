/* ck_net: network play shared by the CK Core games. See ck_net.h. */
#include "ck_net.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pwd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#ifdef MSG_NOSIGNAL
#define CK_NET_SEND_FLAGS MSG_NOSIGNAL
#else
#define CK_NET_SEND_FLAGS 0
#endif

#define CK_NET_OUT_LIMIT (4u * 1024u * 1024u) /* bytes that may wait for a slow reader */
#define CK_NET_DGRAM_MAX 1024

struct CkNetConn {
    int fd;
    int connecting;
    size_t max_line;
    char *in;
    size_t in_len, in_cap;
    char *out;
    size_t out_len, out_cap;
    char peer[64];
};

struct CkNetListener {
    int fd;
    int port;
};

struct CkNetBeacon {
    int fd;
    char app[32];
    int tcp_port;
    char name[CK_NET_NAME_MAX];
    char reply[CK_NET_DGRAM_MAX];
};

struct CkNetFinder {
    int fd;
    int udp_port;
    char app[32];
    CkNetHostInfo hosts[CK_NET_MAX_HOSTS];
    int count;
};

static void set_err(char *err, size_t len, const char *text)
{
    if (err && len) snprintf(err, len, "%s", text);
}

static void prepare(int fd)
{
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    {
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
    }
#endif
}

static void numeric_name(const struct sockaddr *sa, socklen_t len, char *out, size_t out_len)
{
    char host[NI_MAXHOST] = "";
    if (getnameinfo(sa, len, host, sizeof host, NULL, 0, NI_NUMERICHOST) != 0) snprintf(host, sizeof host, "?");
    /* an IPv4 guest on the IPv6 socket */
    snprintf(out, out_len, "%.60s", strncmp(host, "::ffff:", 7) == 0 ? host + 7 : host);
}

/* ---- text fields */

size_t ck_net_encode(const char *text, char *out, size_t out_len)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;
    if (!out || out_len == 0) return 0;
    if (!text || !*text) {
        if (out_len > 1) out[n++] = '%';
        out[n] = '\0';
        return n;
    }
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
            if (n + 1 >= out_len) break;
            out[n++] = (char)*p;
        } else {
            if (n + 3 >= out_len) break;
            out[n++] = '%';
            out[n++] = hex[*p >> 4];
            out[n++] = hex[*p & 15];
        }
    }
    out[n] = '\0';
    return n;
}

static int hex_value(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

size_t ck_net_decode(const char *field, char *out, size_t out_len)
{
    size_t n = 0;
    if (!out || out_len == 0) return 0;
    for (const char *p = field ? field : ""; *p && n + 1 < out_len; ++p) {
        if (*p == '%') {
            const int a = hex_value((unsigned char)p[1]);
            const int b = a >= 0 ? hex_value((unsigned char)p[2]) : -1;
            if (b < 0) continue; /* a lone "%" stands for the empty text */
            if (a * 16 + b != 0) out[n++] = (char)(a * 16 + b);
            p += 2;
        } else {
            out[n++] = *p;
        }
    }
    out[n] = '\0';
    return n;
}

int ck_net_split_address(const char *text, char *host, size_t host_len, int *port)
{
    char a[300];
    const char *port_text = NULL;
    size_t len;
    if (!text || !host || host_len == 0) return -1;
    while (*text == ' ' || *text == '\t') ++text;
    len = strlen(text);
    while (len && (text[len - 1] == ' ' || text[len - 1] == '\t' || text[len - 1] == '\n')) --len;
    if (len == 0 || len >= sizeof a) return -1;
    memcpy(a, text, len);
    a[len] = '\0';
    if (a[0] == '[') {
        char *end = strchr(a, ']');
        if (!end) return -1;
        *end = '\0';
        if (end[1] == ':') port_text = end + 2;
        else if (end[1] != '\0') return -1;
        snprintf(host, host_len, "%s", a + 1);
    } else {
        char *colon = strchr(a, ':');
        if (colon && !strchr(colon + 1, ':')) {
            *colon = '\0';
            port_text = colon + 1;
        }
        snprintf(host, host_len, "%s", a); /* a name, an IPv4 address or a bare IPv6 address */
    }
    if (!host[0] || strlen(host) > 255) return -1;
    if (port_text) {
        long v = 0;
        size_t digits = strlen(port_text);
        if (digits == 0 || digits > 5) return -1;
        for (const char *p = port_text; *p; ++p) {
            if (*p < '0' || *p > '9') return -1;
            v = v * 10 + (*p - '0');
        }
        if (v < 1 || v > 65535) return -1;
        if (port) *port = (int)v;
    }
    return 0;
}

void ck_net_clean_name(const char *name, char *out, size_t out_len)
{
    size_t n = 0, limit;
    if (!out || out_len == 0) return;
    limit = out_len < CK_NET_NAME_MAX ? out_len : CK_NET_NAME_MAX;
    for (int pass = 0; pass < 2 && n == 0; ++pass) {
        const char *src = name;
        if (pass == 1) {
            const struct passwd *pw = getpwuid(getuid());
            src = pw && pw->pw_name ? pw->pw_name : "Player";
        }
        if (!src) continue;
        while (*src == ' ') ++src;
        for (const unsigned char *p = (const unsigned char *)src; *p; ++p) {
            size_t need = 1;
            if (*p < 0x20 || *p == 0x7F) continue;
            if (*p >= 0xF0) need = 4;
            else if (*p >= 0xE0) need = 3;
            else if (*p >= 0xC0) need = 2;
            else if (*p >= 0x80) continue; /* a stray continuation byte */
            if (n + need >= limit) break;
            if (need > 1) {
                size_t k = 1;
                while (k < need && (p[k] & 0xC0) == 0x80) ++k;
                if (k < need) continue; /* a broken character is dropped */
                memcpy(out + n, p, need);
                n += need;
                p += need - 1;
            } else {
                out[n++] = (char)*p;
            }
        }
        while (n && out[n - 1] == ' ') --n;
    }
    if (n == 0 && limit > 1) out[n++] = '?';
    out[n] = '\0';
}

void ck_net_local_addresses(char *out, size_t out_len)
{
    struct ifaddrs *list = NULL;
    size_t n = 0;
    if (!out || out_len == 0) return;
    out[0] = '\0';
    if (getifaddrs(&list) != 0) return;
    for (struct ifaddrs *i = list; i; i = i->ifa_next) {
        char a[INET_ADDRSTRLEN];
        int w;
        struct sockaddr_in sin;
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        if (!(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
        memcpy(&sin, i->ifa_addr, sizeof sin);
        if (!inet_ntop(AF_INET, &sin.sin_addr, a, sizeof a)) continue;
        w = snprintf(out + n, out_len - n, "%s%s", n ? ", " : "", a);
        if (w < 0 || (size_t)w >= out_len - n) {
            out[n] = '\0';
            break;
        }
        n += (size_t)w;
    }
    freeifaddrs(list);
}

/* ---- connections */

static CkNetConn *conn_new(int fd, size_t max_line)
{
    CkNetConn *c = (CkNetConn *)calloc(1, sizeof *c);
    if (!c) {
        close(fd);
        return NULL;
    }
    c->fd = fd;
    c->max_line = max_line ? max_line : 256;
    return c;
}

CkNetConn *ck_net_connect(const char *address, int default_port, size_t max_line, char *err, size_t err_len)
{
    char host[260], service[16];
    int port = default_port, rc;
    struct addrinfo hints, *list = NULL;
    CkNetConn *c = NULL;

    if (ck_net_split_address(address, host, sizeof host, &port) != 0) {
        set_err(err, err_len, "bad address");
        return NULL;
    }
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(service, sizeof service, "%d", port);
    rc = getaddrinfo(host, service, &hints, &list);
    if (rc != 0 || !list) {
        set_err(err, err_len, gai_strerror(rc));
        return NULL;
    }
    set_err(err, err_len, "no usable address");
    /* The first address that can be tried; a refusal shows when the socket becomes writable. */
    for (struct addrinfo *ai = list; ai && !c; ai = ai->ai_next) {
        int one = 1;
        const int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        prepare(fd);
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0 || errno == EINPROGRESS) {
            c = conn_new(fd, max_line);
            if (c) {
                c->connecting = 1;
                numeric_name(ai->ai_addr, ai->ai_addrlen, c->peer, sizeof c->peer);
            }
        } else {
            set_err(err, err_len, strerror(errno));
            close(fd);
        }
    }
    freeaddrinfo(list);
    return c;
}

void ck_net_conn_close(CkNetConn *c)
{
    if (!c) return;
    if (c->fd >= 0) close(c->fd);
    free(c->in);
    free(c->out);
    free(c);
}

int ck_net_conn_fd(const CkNetConn *c) { return c ? c->fd : -1; }
int ck_net_conn_connecting(const CkNetConn *c) { return c && c->connecting; }
int ck_net_conn_want_write(const CkNetConn *c) { return c && (c->connecting || c->out_len > 0); }
const char *ck_net_conn_peer(const CkNetConn *c) { return c ? c->peer : ""; }

static int finish_connect(CkNetConn *c)
{
    int e = 0;
    socklen_t len = sizeof e;
    if (!c->connecting) return 0;
    if (getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &e, &len) != 0 || e != 0) return -1;
    c->connecting = 0;
    return 0;
}

static int flush_out(CkNetConn *c)
{
    size_t done = 0;
    while (done < c->out_len) {
        const ssize_t n = send(c->fd, c->out + done, c->out_len - done, CK_NET_SEND_FLAGS);
        if (n > 0) {
            done += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        return -1;
    }
    if (done > 0) {
        if (done < c->out_len)
            memmove(c->out, c->out + done, c->out_len - done);
        c->out_len -= done;
    }
    return 0;
}

int ck_net_conn_send(CkNetConn *c, const char *line)
{
    size_t len;
    if (!c || !line || strchr(line, '\n')) return -1;
    len = strlen(line);
    if (c->out_len + len + 1 > CK_NET_OUT_LIMIT) return -1;
    if (c->out_len + len + 1 > c->out_cap) {
        size_t cap = c->out_cap ? c->out_cap : 1024;
        char *p;
        while (cap < c->out_len + len + 1) cap *= 2;
        p = (char *)realloc(c->out, cap);
        if (!p) return -1;
        c->out = p;
        c->out_cap = cap;
    }
    if (len > 0)
        memcpy(c->out + c->out_len, line, len);
    c->out[c->out_len + len] = '\n';
    c->out_len += len + 1;
    if (!c->connecting) (void)flush_out(c); /* an error shows at the next read */
    return 0;
}

int ck_net_conn_writable(CkNetConn *c)
{
    if (!c || c->fd < 0) return -1;
    if (finish_connect(c) != 0) return -1;
    return flush_out(c);
}

int ck_net_conn_read(CkNetConn *c, CkNetLineFn on_line, void *data)
{
    size_t start = 0;
    int result = 0, stop = 0;
    if (!c || c->fd < 0) return -1;
    /* Under Xt the greeting of the host can arrive before the socket is reported writable. */
    if (c->connecting) {
        if (finish_connect(c) != 0) return -1;
        if (flush_out(c) != 0) return -1;
    }
    for (;;) {
        ssize_t n;
        if (c->in_len + 4096 > c->in_cap) {
            const size_t cap = c->in_cap ? c->in_cap * 2 : 8192;
            char *p = (char *)realloc(c->in, cap);
            if (!p) return -1;
            c->in = p;
            c->in_cap = cap;
        }
        n = recv(c->fd, c->in + c->in_len, c->in_cap - c->in_len - 1, 0);
        if (n > 0) {
            c->in_len += (size_t)n;
            if (c->in_len > c->max_line + 2 && !memchr(c->in, '\n', c->in_len)) return -1; /* no line end in sight */
            if (c->in_len > 4 * c->max_line + 65536) break; /* let the owner work first */
            continue;
        }
        if (n == 0) result = -1; /* closed by the other side; lines already here are still delivered */
        else if (errno == EINTR) continue;
        else if (errno != EAGAIN && errno != EWOULDBLOCK) result = -1;
        break;
    }
    while (!stop) {
        char *nl = (char *)memchr(c->in + start, '\n', c->in_len - start);
        size_t len;
        if (!nl) break;
        len = (size_t)(nl - (c->in + start));
        if (len && nl[-1] == '\r') nl[-1] = '\0';
        *nl = '\0';
        if (len > c->max_line) return -1;
        if (on_line) stop = on_line(c->in + start, data);
        start += len + 1;
    }
    if (start > 0) {
        if (start < c->in_len)
            memmove(c->in, c->in + start, c->in_len - start);
        c->in_len -= start;
    }
    if (c->in_len > c->max_line + 1 && !memchr(c->in, '\n', c->in_len)) return -1;
    return result;
}

/* ---- listening */

static int listen_on(int family, int port)
{
    int one = 1, zero = 0, rc;
    const int fd = socket(family, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (family == AF_INET6) {
        struct sockaddr_in6 a;
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof zero); /* IPv4 too */
        memset(&a, 0, sizeof a);
        a.sin6_family = AF_INET6;
        a.sin6_addr = in6addr_any;
        a.sin6_port = htons((uint16_t)port);
        rc = bind(fd, (struct sockaddr *)&a, sizeof a);
    } else {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = htons((uint16_t)port);
        rc = bind(fd, (struct sockaddr *)&a, sizeof a);
    }
    if (rc != 0 || listen(fd, 8) != 0) {
        close(fd);
        return -1;
    }
    prepare(fd);
    return fd;
}

CkNetListener *ck_net_listen(int port, int tries, char *err, size_t err_len)
{
    int fd = -1;
    CkNetListener *l;
    struct sockaddr_storage ss;
    socklen_t len = sizeof ss;
    if (port == 0 || tries < 1) tries = 1;
    for (int i = 0; i < tries && fd < 0 && port + i <= 65535; ++i) {
        fd = listen_on(AF_INET6, port + i);
        if (fd < 0) fd = listen_on(AF_INET, port + i);
    }
    if (fd < 0) {
        set_err(err, err_len, strerror(errno));
        return NULL;
    }
    l = (CkNetListener *)calloc(1, sizeof *l);
    if (!l) {
        close(fd);
        return NULL;
    }
    l->fd = fd;
    memset(&ss, 0, sizeof ss);
    if (getsockname(fd, (struct sockaddr *)&ss, &len) == 0) {
        if (ss.ss_family == AF_INET6) {
            struct sockaddr_in6 sin6;
            memcpy(&sin6, &ss, sizeof sin6);
            l->port = ntohs(sin6.sin6_port);
        } else {
            struct sockaddr_in sin;
            memcpy(&sin, &ss, sizeof sin);
            l->port = ntohs(sin.sin_port);
        }
    }
    return l;
}

void ck_net_listener_close(CkNetListener *l)
{
    if (!l) return;
    if (l->fd >= 0) close(l->fd);
    free(l);
}

int ck_net_listener_fd(const CkNetListener *l) { return l ? l->fd : -1; }
int ck_net_listener_port(const CkNetListener *l) { return l ? l->port : 0; }

CkNetConn *ck_net_accept(CkNetListener *l, size_t max_line)
{
    struct sockaddr_storage ss;
    socklen_t len = sizeof ss;
    int fd, one = 1;
    CkNetConn *c;
    if (!l || l->fd < 0) return NULL;
    fd = accept(l->fd, (struct sockaddr *)&ss, &len);
    if (fd < 0) return NULL;
    prepare(fd);
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    c = conn_new(fd, max_line);
    if (c) numeric_name((struct sockaddr *)&ss, len, c->peer, sizeof c->peer);
    return c;
}

/* ---- discovery */

static int udp_socket(void)
{
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
}

static void clean_app(const char *app, char *out, size_t out_len)
{
    size_t n = 0;
    for (const char *p = app ? app : ""; *p && n + 1 < out_len; ++p)
        if (isalnum((unsigned char)*p) || *p == '-' || *p == '_') out[n++] = *p;
    out[n] = '\0';
}

static void build_reply(CkNetBeacon *b, const char *info)
{
    char name[CK_NET_NAME_MAX * 3 + 2], text[CK_NET_TEXT_MAX], enc[CK_NET_TEXT_MAX * 3 + 2];
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)(info ? info : "");
    /* The info is cut to what fits a datagram, on a character boundary. */
    for (; *p && n + 1 < 200; ++p)
        if (*p >= 0x20 && *p != 0x7F) text[n++] = (char)*p;
    if ((*p & 0xC0) == 0x80) {
        while (n && ((unsigned char)text[n - 1] & 0xC0) == 0x80) --n;
        if (n && (unsigned char)text[n - 1] >= 0xC0) --n;
    }
    text[n] = '\0';
    ck_net_encode(b->name, name, sizeof name);
    ck_net_encode(text, enc, sizeof enc);
    snprintf(b->reply, sizeof b->reply, "CKNET! %d %s %d %s %s", CK_NET_BEACON_VERSION, b->app, b->tcp_port, name, enc);
}

CkNetBeacon *ck_net_beacon_open(const char *app, int udp_port, int tcp_port, const char *name, const char *info)
{
    int one = 1;
    struct sockaddr_in a;
    CkNetBeacon *b = (CkNetBeacon *)calloc(1, sizeof *b);
    if (!b) return NULL;
    b->fd = udp_socket();
    if (b->fd < 0) {
        free(b);
        return NULL;
    }
    /* Several hosts on one machine can all hear the broadcast. */
    setsockopt(b->fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#ifdef SO_REUSEPORT
    setsockopt(b->fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
#endif
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)udp_port);
    if (bind(b->fd, (struct sockaddr *)&a, sizeof a) != 0) {
        close(b->fd);
        free(b);
        return NULL;
    }
    clean_app(app, b->app, sizeof b->app);
    b->tcp_port = tcp_port;
    ck_net_clean_name(name, b->name, sizeof b->name);
    build_reply(b, info);
    return b;
}

void ck_net_beacon_set_info(CkNetBeacon *b, const char *info)
{
    if (b) build_reply(b, info);
}

void ck_net_beacon_close(CkNetBeacon *b)
{
    if (!b) return;
    if (b->fd >= 0) close(b->fd);
    free(b);
}

int ck_net_beacon_fd(const CkNetBeacon *b) { return b ? b->fd : -1; }

void ck_net_beacon_service(CkNetBeacon *b)
{
    char want[64];
    if (!b || b->fd < 0) return;
    snprintf(want, sizeof want, "CKNET? %d %s", CK_NET_BEACON_VERSION, b->app);
    for (int i = 0; i < 32; ++i) { /* never loop for ever on a flood */
        char buf[CK_NET_DGRAM_MAX];
        struct sockaddr_in from;
        socklen_t len = sizeof from;
        const ssize_t n = recvfrom(b->fd, buf, sizeof buf - 1, 0, (struct sockaddr *)&from, &len);
        if (n <= 0) return;
        buf[n] = '\0';
        if (strcmp(buf, want) == 0) sendto(b->fd, b->reply, strlen(b->reply), 0, (struct sockaddr *)&from, len);
    }
}

CkNetFinder *ck_net_finder_open(const char *app, int udp_port)
{
    int one = 1;
    CkNetFinder *f = (CkNetFinder *)calloc(1, sizeof *f);
    if (!f) return NULL;
    f->fd = udp_socket();
    if (f->fd < 0) {
        free(f);
        return NULL;
    }
    setsockopt(f->fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    f->udp_port = udp_port;
    clean_app(app, f->app, sizeof f->app);
    return f;
}

void ck_net_finder_close(CkNetFinder *f)
{
    if (!f) return;
    if (f->fd >= 0) close(f->fd);
    free(f);
}

int ck_net_finder_fd(const CkNetFinder *f) { return f ? f->fd : -1; }
int ck_net_finder_count(const CkNetFinder *f) { return f ? f->count : 0; }
const CkNetHostInfo *ck_net_finder_host(const CkNetFinder *f, int index)
{
    return f && index >= 0 && index < f->count ? &f->hosts[index] : NULL;
}
void ck_net_finder_clear(CkNetFinder *f)
{
    if (f) f->count = 0;
}

void ck_net_finder_ask(CkNetFinder *f)
{
    char q[64];
    in_addr_t targets[34];
    int count = 0;
    struct ifaddrs *list = NULL;
    if (!f || f->fd < 0) return;
    snprintf(q, sizeof q, "CKNET? %d %s", CK_NET_BEACON_VERSION, f->app);
    targets[count++] = htonl(INADDR_LOOPBACK);
    targets[count++] = htonl(INADDR_BROADCAST);
    if (getifaddrs(&list) == 0) {
        for (struct ifaddrs *i = list; i && count < 34; i = i->ifa_next) {
            in_addr_t b;
            int known = 0;
            struct sockaddr_in broad;
            if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
            if (!(i->ifa_flags & IFF_UP) || !(i->ifa_flags & IFF_BROADCAST) ||
                !i->ifa_broadaddr || i->ifa_broadaddr->sa_family != AF_INET) continue;
            memcpy(&broad, i->ifa_broadaddr, sizeof broad);
            b = broad.sin_addr.s_addr;
            for (int k = 0; k < count; ++k) known = known || targets[k] == b;
            if (!known) targets[count++] = b;
        }
        freeifaddrs(list);
    }
    for (int k = 0; k < count; ++k) {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = targets[k];
        a.sin_port = htons((uint16_t)f->udp_port);
        sendto(f->fd, q, strlen(q), 0, (struct sockaddr *)&a, sizeof a);
    }
}

/* Parses "CKNET! 1 <app> <port> <name> <info>" for our app. */
static int parse_reply(const CkNetFinder *f, char *text, CkNetHostInfo *h)
{
    char *save = NULL, *tok[6];
    char raw[CK_NET_TEXT_MAX];
    int n = 0;
    long port = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        if (*p < 0x20 || *p == 0x7F) return -1;
    for (char *t = strtok_r(text, " ", &save); t && n < 6; t = strtok_r(NULL, " ", &save)) tok[n++] = t;
    if (n != 6 || strcmp(tok[0], "CKNET!") != 0 || atoi(tok[1]) != CK_NET_BEACON_VERSION) return -1;
    if (strcmp(tok[2], f->app) != 0) return -1;
    if (strlen(tok[3]) > 5 || strspn(tok[3], "0123456789") != strlen(tok[3])) return -1;
    port = atol(tok[3]);
    if (port < 1 || port > 65535) return -1;
    h->port = (int)port;
    ck_net_decode(tok[4], raw, sizeof raw);
    ck_net_clean_name(raw, h->name, sizeof h->name);
    ck_net_decode(tok[5], h->info, sizeof h->info);
    for (unsigned char *p = (unsigned char *)h->info; *p; ++p)
        if (*p < 0x20 || *p == 0x7F) *p = ' ';
    return 0;
}

int ck_net_finder_service(CkNetFinder *f)
{
    if (!f || f->fd < 0) return 0;
    for (int i = 0; i < 64; ++i) {
        char buf[CK_NET_DGRAM_MAX];
        struct sockaddr_in from;
        socklen_t len = sizeof from;
        CkNetHostInfo h;
        int known = 0, local;
        const ssize_t n = recvfrom(f->fd, buf, sizeof buf - 1, 0, (struct sockaddr *)&from, &len);
        if (n <= 0) break;
        buf[n] = '\0';
        memset(&h, 0, sizeof h);
        if (parse_reply(f, buf, &h) != 0) continue;
        if (!inet_ntop(AF_INET, &from.sin_addr, h.address, sizeof h.address)) continue;
        /* A host on this machine answers through the loopback address and
         * through the network; it is listed once. */
        local = strncmp(h.address, "127.", 4) == 0;
        for (int k = 0; k < f->count; ++k) {
            CkNetHostInfo *o = &f->hosts[k];
            const int o_local = strncmp(o->address, "127.", 4) == 0;
            if (o->port != h.port) continue;
            if (strcmp(o->address, h.address) == 0 || ((local || o_local) && strcmp(o->name, h.name) == 0)) {
                snprintf(o->info, sizeof o->info, "%s", h.info); /* the newest text wins */
                known = 1;
            }
        }
        if (!known && f->count < CK_NET_MAX_HOSTS) f->hosts[f->count++] = h;
    }
    return f->count;
}
