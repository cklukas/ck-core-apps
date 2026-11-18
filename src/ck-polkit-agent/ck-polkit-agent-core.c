/*
 * ck-polkit-agent-core.c - Protocol framing, helper socket/pipe management,
 *                          identity selection, and memory wiping for
 *                          ck-polkit-agent.
 */

#define _GNU_SOURCE
#include "ck-polkit-agent.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

void ck_polkit_zero_memory(void *buf, size_t len)
{
    if (!buf || len == 0) return;
    volatile unsigned char *p = (volatile unsigned char *)buf;
    while (len--) {
        *p++ = 0;
    }
}

uint64_t ck_polkit_read_proc_start_time(pid_t pid)
{
    char path[64];
    char buf[2048];
    if (pid <= 0) pid = getpid();
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);

    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';

    /* comm (field 2) is enclosed in parentheses and may contain spaces;
     * field 3 begins immediately after the last ')'. Field 22 is starttime. */
    const char *rparen = strrchr(buf, ')');
    if (!rparen || !rparen[1]) return 0;

    const char *p = rparen + 1;
    for (int field = 3; field <= 22; ++field) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) return 0;
        if (field == 22) {
            return (uint64_t)strtoull(p, NULL, 10);
        }
        while (*p && *p != ' ' && *p != '\t') ++p;
    }
    return 0;
}

CkPolkitHelperEvent ck_polkit_parse_helper_line(const char *line)
{
    CkPolkitHelperEvent ev = { CK_PK_LINE_UNKNOWN, "" };
    if (!line) return ev;

    if (strncmp(line, "PAM_PROMPT_ECHO_OFF ", 20) == 0) {
        ev.kind = CK_PK_LINE_PROMPT_ECHO_OFF;
        ev.payload = line + 20;
    } else if (strcmp(line, "PAM_PROMPT_ECHO_OFF") == 0) {
        ev.kind = CK_PK_LINE_PROMPT_ECHO_OFF;
        ev.payload = "Password:";
    } else if (strncmp(line, "PAM_PROMPT_ECHO_ON ", 19) == 0) {
        ev.kind = CK_PK_LINE_PROMPT_ECHO_ON;
        ev.payload = line + 19;
    } else if (strcmp(line, "PAM_PROMPT_ECHO_ON") == 0) {
        ev.kind = CK_PK_LINE_PROMPT_ECHO_ON;
        ev.payload = "Input:";
    } else if (strncmp(line, "PAM_ERROR_MSG ", 14) == 0) {
        ev.kind = CK_PK_LINE_ERROR_MSG;
        ev.payload = line + 14;
    } else if (strncmp(line, "PAM_TEXT_INFO ", 14) == 0) {
        ev.kind = CK_PK_LINE_TEXT_INFO;
        ev.payload = line + 14;
    } else if (strcmp(line, "SUCCESS") == 0) {
        ev.kind = CK_PK_LINE_SUCCESS;
        ev.payload = "";
    } else if (strcmp(line, "FAILURE") == 0) {
        ev.kind = CK_PK_LINE_FAILURE;
        ev.payload = "";
    } else {
        ev.payload = line;
    }
    return ev;
}

int ck_polkit_select_default_identity(const CkPolkitIdentity *ids,
                                      int count,
                                      uid_t current_uid)
{
    if (!ids || count <= 0) return -1;
    for (int i = 0; i < count; ++i) {
        if (ids[i].uid == (uint32_t)current_uid) {
            return i;
        }
    }
    return 0;
}

static bool write_all_str(int fd, const char *s, size_t len)
{
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, s + off, len - off);
        if (w > 0) {
            off += (size_t)w;
        } else if (w < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

static void set_nonblock(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    if (flags >= 0) {
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

static bool try_connect_helper_socket(CkPolkitHelperSession *sess,
                                      const char *sock_path,
                                      const char *username,
                                      const char *cookie)
{
    if (!sock_path || !sock_path[0]) return false;
    struct sockaddr_un sun;
    if (strlen(sock_path) >= sizeof(sun.sun_path)) return false;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;

    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", sock_path);

    if (connect(fd, (const struct sockaddr *)&sun, sizeof(sun)) != 0) {
        close(fd);
        return false;
    }

    /* Polkit >= 124 socket-activated helper reads <username>\n<cookie>\n */
    if (!write_all_str(fd, username, strlen(username)) ||
        !write_all_str(fd, "\n", 1) ||
        !write_all_str(fd, cookie, strlen(cookie)) ||
        !write_all_str(fd, "\n", 1)) {
        close(fd);
        return false;
    }

    set_nonblock(fd);
    sess->read_fd = fd;
    sess->write_fd = fd;
    sess->child_pid = -1;
    sess->is_socket = true;
    sess->line_len = 0;
    return true;
}

bool ck_polkit_helper_open(CkPolkitHelperSession *sess,
                           const char *username,
                           const char *cookie)
{
    if (!sess || !username || !username[0] || !cookie || !cookie[0]) {
        return false;
    }
    if (strchr(username, '\n') || strchr(cookie, '\n')) {
        return false;
    }

    memset(sess, 0, sizeof(*sess));
    sess->read_fd = -1;
    sess->write_fd = -1;
    sess->child_pid = -1;

    const char *env_sock = getenv("CK_POLKIT_HELPER_SOCKET");
    if (env_sock && env_sock[0]) {
        return try_connect_helper_socket(sess, env_sock, username, cookie);
    }

    const char *env_bin = getenv("CK_POLKIT_HELPER_PATH");
    if (!env_bin || !env_bin[0]) {
        if (try_connect_helper_socket(sess, "/run/polkit/agent-helper.socket", username, cookie)) {
            return true;
        }
    }

    const char *candidates[] = {
        (env_bin && env_bin[0]) ? env_bin : "/usr/lib/polkit-1/polkit-agent-helper-1",
        "/usr/lib/policykit-1/polkit-agent-helper-1",
        "/usr/libexec/polkit-agent-helper-1",
        NULL
    };

    const char *helper_bin = NULL;
    for (int i = 0; candidates[i]; ++i) {
        if (access(candidates[i], X_OK) == 0) {
            helper_bin = candidates[i];
            if (env_bin && env_bin[0]) break;
            break;
        }
    }
    if (!helper_bin) return false;

    int to_child[2] = { -1, -1 };
    int from_child[2] = { -1, -1 };
    if (pipe2(to_child, O_CLOEXEC) != 0) return false;
    if (pipe2(from_child, O_CLOEXEC) != 0) {
        close(to_child[0]);
        close(to_child[1]);
        return false;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);
        return false;
    }

    if (pid == 0) {
        close(to_child[1]);
        close(from_child[0]);
        if (dup2(to_child[0], STDIN_FILENO) < 0 ||
            dup2(from_child[1], STDOUT_FILENO) < 0) {
            _exit(127);
        }
        if (to_child[0] != STDIN_FILENO) close(to_child[0]);
        if (from_child[1] != STDOUT_FILENO) close(from_child[1]);
        execl(helper_bin, "polkit-agent-helper-1", username, (char *)NULL);
        _exit(127);
    }

    close(to_child[0]);
    close(from_child[1]);

    if (!write_all_str(to_child[1], cookie, strlen(cookie)) ||
        !write_all_str(to_child[1], "\n", 1)) {
        close(to_child[1]);
        close(from_child[0]);
        kill(pid, SIGTERM);
        (void)waitpid(pid, NULL, 0);
        return false;
    }

    set_nonblock(from_child[0]);
    sess->read_fd = from_child[0];
    sess->write_fd = to_child[1];
    sess->child_pid = pid;
    sess->is_socket = false;
    sess->line_len = 0;
    return true;
}

bool ck_polkit_helper_send_response(CkPolkitHelperSession *sess,
                                    const char *secret)
{
    if (!sess || sess->write_fd < 0) return false;
    const char *s = secret ? secret : "";
    return write_all_str(sess->write_fd, s, strlen(s)) &&
           write_all_str(sess->write_fd, "\n", 1);
}

int ck_polkit_helper_read_line(CkPolkitHelperSession *sess,
                               char *out_line,
                               size_t out_sz)
{
    if (!sess || sess->read_fd < 0 || !out_line || out_sz == 0) return -1;

    for (;;) {
        char *nl = memchr(sess->line_buf, '\n', sess->line_len);
        if (nl) {
            size_t len = (size_t)(nl - sess->line_buf);
            size_t copy_len = (len < out_sz - 1) ? len : (out_sz - 1);
            memcpy(out_line, sess->line_buf, copy_len);
            out_line[copy_len] = '\0';
            if (copy_len > 0 && out_line[copy_len - 1] == '\r') {
                out_line[copy_len - 1] = '\0';
            }
            size_t consumed = len + 1;
            memmove(sess->line_buf, sess->line_buf + consumed, sess->line_len - consumed);
            sess->line_len -= consumed;
            return 1;
        }

        if (sess->line_len + 1 >= sizeof(sess->line_buf)) {
            /* Truncate overlong line safely */
            size_t copy_len = (sess->line_len < out_sz - 1) ? sess->line_len : (out_sz - 1);
            memcpy(out_line, sess->line_buf, copy_len);
            out_line[copy_len] = '\0';
            sess->line_len = 0;
            return 1;
        }

        ssize_t r = read(sess->read_fd,
                         sess->line_buf + sess->line_len,
                         sizeof(sess->line_buf) - 1 - sess->line_len);
        if (r > 0) {
            sess->line_len += (size_t)r;
            continue;
        }
        if (r == 0) {
            if (sess->line_len > 0) {
                size_t copy_len = (sess->line_len < out_sz - 1) ? sess->line_len : (out_sz - 1);
                memcpy(out_line, sess->line_buf, copy_len);
                out_line[copy_len] = '\0';
                sess->line_len = 0;
                return 1;
            }
            return -1;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
        return -1;
    }
}

void ck_polkit_helper_close(CkPolkitHelperSession *sess)
{
    if (!sess) return;
    if (sess->read_fd >= 0) {
        if (sess->write_fd >= 0 && sess->write_fd != sess->read_fd) {
            close(sess->write_fd);
        }
        close(sess->read_fd);
    } else if (sess->write_fd >= 0) {
        close(sess->write_fd);
    }
    sess->read_fd = -1;
    sess->write_fd = -1;

    if (sess->child_pid > 0) {
        int st = 0;
        pid_t w = waitpid(sess->child_pid, &st, WNOHANG);
        if (w == 0) {
            kill(sess->child_pid, SIGTERM);
            (void)waitpid(sess->child_pid, &st, 0);
        }
        sess->child_pid = -1;
    }
    ck_polkit_zero_memory(sess->line_buf, sizeof(sess->line_buf));
    sess->line_len = 0;
}
