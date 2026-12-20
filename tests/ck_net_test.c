/* ck_net: loopback tests of the shared network play library (no X11). */
#include "../src/shared/net/ck_net.h"

#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

typedef struct {
    char lines[8][70000];
    int count;
} Seen;

static int on_line(const char *line, void *data)
{
    Seen *s = (Seen *)data;
    if (s->count < 8) snprintf(s->lines[s->count++], sizeof s->lines[0], "%s", line);
    return 0;
}

static void wait_fd(int fd, short events)
{
    struct pollfd p = {fd, events, 0};
    poll(&p, 1, 2000);
}

static void test_text(void)
{
    char buf[128], back[128], host[64];
    int port = 7;
    ck_net_encode("Jürgen & Co 100%", buf, sizeof buf);
    CHECK(!strchr(buf, ' '));
    ck_net_decode(buf, back, sizeof back);
    CHECK(strcmp(back, "Jürgen & Co 100%") == 0);
    ck_net_encode("", buf, sizeof buf);
    CHECK(strcmp(buf, "%") == 0);
    ck_net_decode("%", back, sizeof back);
    CHECK(back[0] == '\0');
    ck_net_decode("a%zzb%4", back, sizeof back); /* malformed escapes do no harm */
    CHECK(strlen(back) < 16);

    CHECK(ck_net_split_address(" example.org:1234 ", host, sizeof host, &port) == 0 && port == 1234 && strcmp(host, "example.org") == 0);
    port = 7;
    CHECK(ck_net_split_address("10.0.0.5", host, sizeof host, &port) == 0 && port == 7);
    CHECK(ck_net_split_address("[::1]:99", host, sizeof host, &port) == 0 && port == 99 && strcmp(host, "::1") == 0);
    port = 7;
    CHECK(ck_net_split_address("fe80::1", host, sizeof host, &port) == 0 && port == 7 && strcmp(host, "fe80::1") == 0);
    CHECK(ck_net_split_address("", host, sizeof host, &port) != 0);
    CHECK(ck_net_split_address("host:", host, sizeof host, &port) != 0);
    CHECK(ck_net_split_address("host:70000", host, sizeof host, &port) != 0);
    CHECK(ck_net_split_address("host:12x", host, sizeof host, &port) != 0);

    ck_net_clean_name("  An\tna\x01  ", buf, sizeof buf);
    CHECK(strcmp(buf, "Anna") == 0);
    ck_net_clean_name("ÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄ", buf, sizeof buf); /* 40 bytes: cut between characters */
    CHECK(strlen(buf) == 24);
    ck_net_clean_name("", buf, sizeof buf);
    CHECK(buf[0] != '\0');
}

static void test_tcp(void)
{
    char err[128] = "", address[64], *big;
    CkNetListener *l = ck_net_listen(0, 1, err, sizeof err);
    CkNetListener *l2, *l3;
    CkNetConn *guest, *host = NULL;
    Seen seen;
    int port;
    CHECK(l != NULL);
    if (!l) return;
    port = ck_net_listener_port(l);
    CHECK(port > 0);
    /* A taken port moves on to the next one. */
    l2 = ck_net_listen(port, 5, err, sizeof err);
    CHECK(l2 != NULL && ck_net_listener_port(l2) != port);
    l3 = ck_net_listen(port, 1, err, sizeof err);
    CHECK(l3 == NULL);
    ck_net_listener_close(l2);

    snprintf(address, sizeof address, "127.0.0.1:%d", port);
    guest = ck_net_connect(address, 1, 65536, err, sizeof err);
    CHECK(guest != NULL);
    if (!guest) return;
    CHECK(ck_net_conn_send(guest, "HELLO 1 Anna") == 0); /* queued while connecting */
    CHECK(ck_net_conn_send(guest, "two\nlines") != 0);
    wait_fd(ck_net_listener_fd(l), POLLIN);
    host = ck_net_accept(l, 65536);
    CHECK(host != NULL);
    if (!host) return;
    CHECK(ck_net_accept(l, 256) == NULL);
    CHECK(ck_net_conn_send(host, "WELCOME 1") == 0);

    /* The greeting may be readable before the connect was finished by a write event. */
    wait_fd(ck_net_conn_fd(guest), POLLIN);
    memset(&seen, 0, sizeof seen);
    CHECK(ck_net_conn_read(guest, on_line, &seen) == 0);
    CHECK(!ck_net_conn_connecting(guest));
    CHECK(seen.count == 1 && strcmp(seen.lines[0], "WELCOME 1") == 0);

    wait_fd(ck_net_conn_fd(host), POLLIN);
    memset(&seen, 0, sizeof seen);
    CHECK(ck_net_conn_read(host, on_line, &seen) == 0);
    CHECK(seen.count == 1 && strcmp(seen.lines[0], "HELLO 1 Anna") == 0);

    /* A long line and two short ones in one go. */
    big = (char *)malloc(60001);
    memset(big, 'x', 60000);
    big[60000] = '\0';
    CHECK(ck_net_conn_send(host, big) == 0);
    CHECK(ck_net_conn_send(host, "a") == 0);
    CHECK(ck_net_conn_send(host, "b") == 0);
    memset(&seen, 0, sizeof seen);
    for (int i = 0; i < 200 && seen.count < 3; ++i) {
        if (ck_net_conn_want_write(host)) CHECK(ck_net_conn_writable(host) == 0);
        wait_fd(ck_net_conn_fd(guest), POLLIN);
        CHECK(ck_net_conn_read(guest, on_line, &seen) == 0);
    }
    CHECK(seen.count == 3 && strlen(seen.lines[0]) == 60000 && strcmp(seen.lines[2], "b") == 0);
    free(big);

    /* Closing shows at the other side; a line sent just before still arrives. */
    CHECK(ck_net_conn_send(guest, "BYE") == 0);
    ck_net_conn_close(guest);
    wait_fd(ck_net_conn_fd(host), POLLIN);
    memset(&seen, 0, sizeof seen);
    CHECK(ck_net_conn_read(host, on_line, &seen) != 0);
    CHECK(seen.count == 1 && strcmp(seen.lines[0], "BYE") == 0);
    ck_net_conn_close(host);

    /* A line longer than allowed ends the connection. */
    guest = ck_net_connect(address, 1, 65536, err, sizeof err);
    wait_fd(ck_net_listener_fd(l), POLLIN);
    host = ck_net_accept(l, 16);
    CHECK(guest && host);
    if (guest && host) {
        wait_fd(ck_net_conn_fd(guest), POLLOUT);
        CHECK(ck_net_conn_writable(guest) == 0);
        ck_net_conn_send(guest, "this line is much longer than sixteen bytes");
        wait_fd(ck_net_conn_fd(host), POLLIN);
        CHECK(ck_net_conn_read(host, on_line, &seen) != 0);
    }
    ck_net_conn_close(guest);
    ck_net_conn_close(host);
    ck_net_listener_close(l);

    /* Nobody listens there any more: the refusal shows on the socket. */
    guest = ck_net_connect(address, 1, 256, err, sizeof err);
    if (guest) {
        wait_fd(ck_net_conn_fd(guest), POLLOUT);
        CHECK(ck_net_conn_writable(guest) != 0);
        ck_net_conn_close(guest);
    }
    CHECK(ck_net_connect("", 1, 256, err, sizeof err) == NULL);
}

static void test_discovery(void)
{
    const int udp = 24300 + (int)(getpid() % 500);
    CkNetBeacon *b = ck_net_beacon_open("ck-test", udp, 4711, "Anna", "Skat, 2 of 3 seats free");
    CkNetBeacon *other = ck_net_beacon_open("ck-other", udp, 4712, "Bert", "x");
    CkNetFinder *f = ck_net_finder_open("ck-test", udp);
    CHECK(b && f);
    if (!b || !f) return;
    ck_net_finder_ask(f);
    for (int i = 0; i < 10; ++i) {
        struct pollfd p[3] = {{ck_net_beacon_fd(b), POLLIN, 0}, {ck_net_finder_fd(f), POLLIN, 0}, {ck_net_beacon_fd(other), POLLIN, 0}};
        poll(p, other ? 3 : 2, 100);
        ck_net_beacon_service(b);
        ck_net_beacon_service(other);
        ck_net_finder_service(f);
    }
    /* Found once, although it answers on the loopback and on the network address. */
    CHECK(ck_net_finder_count(f) == 1);
    if (ck_net_finder_count(f) >= 1) {
        const CkNetHostInfo *h = ck_net_finder_host(f, 0);
        CHECK(h->port == 4711);
        CHECK(strcmp(h->name, "Anna") == 0);
        CHECK(strcmp(h->info, "Skat, 2 of 3 seats free") == 0);
    }
    /* Updating beacon info with a short UTF-8 string ending in a multibyte
     * character must preserve the final character intact. */
    ck_net_beacon_set_info(b, "Men\xC3\xBC");
    ck_net_finder_ask(f);
    for (int i = 0; i < 10; ++i) {
        struct pollfd p[2] = {{ck_net_beacon_fd(b), POLLIN, 0}, {ck_net_finder_fd(f), POLLIN, 0}};
        poll(p, 2, 100);
        ck_net_beacon_service(b);
        ck_net_finder_service(f);
    }
    if (ck_net_finder_count(f) >= 1) {
        const CkNetHostInfo *h = ck_net_finder_host(f, 0);
        CHECK(strcmp(h->info, "Men\xC3\xBC") == 0);
    }
    CHECK(ck_net_finder_host(f, 5) == NULL);
    ck_net_finder_clear(f);
    CHECK(ck_net_finder_count(f) == 0);
    ck_net_beacon_close(b);
    ck_net_beacon_close(other);
    ck_net_finder_close(f);
}

int main(void)
{
    test_text();
    test_tcp();
    test_discovery();
    if (failures) {
        fprintf(stderr, "ck-net: %d check(s) failed\n", failures);
        return 1;
    }
    puts("ck-net tests passed");
    return 0;
}
