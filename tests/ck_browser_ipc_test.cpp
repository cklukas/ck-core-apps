#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>

#include "../src/ck-browser/ipc_server.h"

int main()
{
    const char *tmp_base = getenv("TMPDIR");
    if (!tmp_base || !tmp_base[0]) tmp_base = ".";
    std::string sock = std::string(tmp_base) + "/ck-b-ipc-" + std::to_string((long)getpid()) + ".sock";
    unlink(sock.c_str());

    /* Sending when no server exists returns false */
    assert(!ck_browser_ipc_try_send_url(sock, "https://example.org"));

    /* Stale file at socket path is cleaned up automatically */
    { std::ofstream f(sock); f << "stale"; }

    int listen_fd = ck_browser_ipc_start_server(sock);
    assert(listen_fd >= 0);

    /* Second server cannot hijack an active socket */
    assert(ck_browser_ipc_start_server(sock) == -1);

    /* Send OPEN <url> */
    assert(ck_browser_ipc_try_send_url(sock, "https://www.wikipedia.org/wiki/Motif"));
    std::string received;
    assert(ck_browser_ipc_accept_message(listen_fd, &received));
    assert(received == "https://www.wikipedia.org/wiki/Motif");

    /* Send RAISE (empty url) */
    unsetenv("XDG_ACTIVATION_TOKEN");
    assert(ck_browser_ipc_try_send_url(sock, ""));
    received = "non-empty";
    assert(ck_browser_ipc_accept_message(listen_fd, &received));
    assert(received.empty());

    /* Forward Wayland XDG_ACTIVATION_TOKEN alongside OPEN <url> */
    setenv("XDG_ACTIVATION_TOKEN", "dtmail-click-token-77", 1);
    assert(ck_browser_ipc_try_send_url(sock, "https://cde.example.org/mail-link"));
    unsetenv("XDG_ACTIVATION_TOKEN");
    assert(ck_browser_ipc_accept_message(listen_fd, &received));
    assert(received == "https://cde.example.org/mail-link");
    const char *restored_tok = getenv("XDG_ACTIVATION_TOKEN");
    assert(restored_tok && std::string(restored_tok) == "dtmail-click-token-77");
    unsetenv("XDG_ACTIVATION_TOKEN");

    ck_browser_ipc_stop_server(listen_fd, sock);
    assert(!ck_browser_ipc_try_send_url(sock, "https://example.org"));

    printf("ck_browser_ipc_test: all checks passed\n");
    return 0;
}
