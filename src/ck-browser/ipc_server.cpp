#include "ipc_server.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

std::string ck_browser_ipc_default_socket_path()
{
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (runtime && runtime[0] != '\0') {
        return std::string(runtime) + "/ck-browser.sock";
    }
    const char *cache = getenv("XDG_CACHE_HOME");
    if (cache && cache[0] != '\0') {
        std::string dir = std::string(cache) + "/ck-core";
        mkdir(dir.c_str(), 0700);
        return dir + "/ck-browser.sock";
    }
    const char *home = getenv("HOME");
    if (home && home[0] != '\0') {
        std::string cdir = std::string(home) + "/.cache";
        mkdir(cdir.c_str(), 0700);
        std::string dir = cdir + "/ck-core";
        mkdir(dir.c_str(), 0700);
        return dir + "/ck-browser.sock";
    }
    return "ck-browser.sock";
}

static bool fill_sockaddr(const std::string &path, struct sockaddr_un *addr)
{
    if (!addr || path.empty() || path.size() >= sizeof(addr->sun_path)) return false;
    memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    memcpy(addr->sun_path, path.c_str(), path.size() + 1);
    return true;
}

bool ck_browser_ipc_try_send_url(const std::string &socket_path, const std::string &url)
{
    struct sockaddr_un addr;
    if (!fill_sockaddr(socket_path, &addr)) return false;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return false;
    }
    std::string cmd = url.empty() ? "RAISE" : ("OPEN " + url);
    const char *act_tok = getenv("XDG_ACTIVATION_TOKEN");
    if (!act_tok || !act_tok[0]) {
        act_tok = getenv("DESKTOP_STARTUP_ID");
    }
    std::string msg;
    if (act_tok && act_tok[0] && strpbrk(act_tok, "\r\n\t") == NULL) {
        msg = std::string("ACTIVATE_TOKEN ") + act_tok + "\t" + cmd + "\n";
    } else {
        msg = cmd + "\n";
    }
    size_t sent = 0;
    while (sent < msg.size()) {
        ssize_t n = write(fd, msg.data() + sent, msg.size() - sent);
        if (n <= 0) {
            close(fd);
            return false;
        }
        sent += (size_t)n;
    }
    close(fd);
    return true;
}

int ck_browser_ipc_start_server(const std::string &socket_path)
{
    struct sockaddr_un addr;
    if (!fill_sockaddr(socket_path, &addr)) return -1;

    /* Check if an active server already owns the socket */
    int probe = socket(AF_UNIX, SOCK_STREAM, 0);
    if (probe >= 0) {
        if (connect(probe, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            close(probe);
            return -1;
        }
        close(probe);
    }
    unlink(socket_path.c_str());

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    chmod(socket_path.c_str(), 0600);
    if (listen(fd, 8) != 0) {
        close(fd);
        unlink(socket_path.c_str());
        return -1;
    }
    return fd;
}

bool ck_browser_ipc_accept_message(int listen_fd, std::string *out_url)
{
    if (listen_fd < 0) return false;
    for (;;) {
        int client = accept(listen_fd, NULL, NULL);
        if (client < 0) return false;

        char buf[4096];
        std::string line;
        ssize_t n = 0;
        while ((n = read(client, buf, sizeof(buf))) > 0) {
            line.append(buf, (size_t)n);
            if (line.find('\n') != std::string::npos || line.size() > 8192) break;
        }
        close(client);

        size_t nl = line.find_first_of("\r\n");
        if (nl != std::string::npos) line.resize(nl);
        if (line.empty()) {
            /* Ignore empty probe connections and check next queued client */
            continue;
        }

        if (line.rfind("ACTIVATE_TOKEN ", 0) == 0) {
            size_t tab = line.find('\t', 15);
            if (tab != std::string::npos) {
                std::string tok = line.substr(15, tab - 15);
                if (!tok.empty()) {
                    setenv("XDG_ACTIVATION_TOKEN", tok.c_str(), 1);
                }
                line = line.substr(tab + 1);
            }
        }

        if (line == "RAISE") {
            if (out_url) out_url->clear();
            return true;
        }
        if (line.rfind("OPEN ", 0) == 0) {
            if (out_url) *out_url = line.substr(5);
            return true;
        }
    }
}

void ck_browser_ipc_stop_server(int listen_fd, const std::string &socket_path)
{
    if (listen_fd >= 0) {
        close(listen_fd);
    }
    if (!socket_path.empty()) {
        unlink(socket_path.c_str());
    }
}
