/*
 * ck-pkg-backend.c - Multi-distro package manager backend detection, safe
 *                    registry lookup, and pkexec install argv construction.
 */

#define _GNU_SOURCE
#include "ck-pkg-backend.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

const char *ck_pkg_backend_display_name(CkPkgBackend backend) {
    switch (backend) {
        case CK_PKG_BACKEND_APT:    return "APT (Debian / Ubuntu)";
        case CK_PKG_BACKEND_DNF:    return "DNF (Fedora / RHEL)";
        case CK_PKG_BACKEND_YUM:    return "YUM (RHEL / CentOS)";
        case CK_PKG_BACKEND_PACMAN: return "Pacman (Arch Linux)";
        case CK_PKG_BACKEND_ZYPPER: return "Zypper (openSUSE)";
        case CK_PKG_BACKEND_APK:    return "APK (Alpine Linux)";
        case CK_PKG_BACKEND_PKG:    return "pkg (FreeBSD)";
        default:                    return "None";
    }
}

const char *ck_pkg_backend_slug(CkPkgBackend backend) {
    switch (backend) {
        case CK_PKG_BACKEND_APT:    return "apt";
        case CK_PKG_BACKEND_DNF:    return "dnf";
        case CK_PKG_BACKEND_YUM:    return "yum";
        case CK_PKG_BACKEND_PACMAN: return "pacman";
        case CK_PKG_BACKEND_ZYPPER: return "zypper";
        case CK_PKG_BACKEND_APK:    return "apk";
        case CK_PKG_BACKEND_PKG:    return "pkg";
        default:                    return "none";
    }
}

bool ck_pkg_name_is_valid(const char *name) {
    if (!name || !name[0]) return false;
    /* Must start with alphanumeric so option injection (leading '-') is impossible */
    if (!isalnum((unsigned char)name[0])) return false;
    size_t len = 0;
    for (const char *p = name; *p; ++p) {
        unsigned char ch = (unsigned char)*p;
        if (!(isalnum(ch) || ch == '.' || ch == '+' || ch == '-' || ch == '_')) {
            return false;
        }
        if (++len >= CK_PKG_MAX_NAME) {
            return false;
        }
    }
    return true;
}

bool ck_pkg_which_prog(const char *prog, char *resolved_out, size_t out_sz) {
    if (resolved_out && out_sz > 0) resolved_out[0] = '\0';
    if (!prog || !prog[0]) return false;

    /* Extract leading token if caller passed an EXEC_STRING with arguments */
    char token[PATH_MAX];
    while (*prog && isspace((unsigned char)*prog)) prog++;
    size_t ti = 0;
    while (prog[ti] && !isspace((unsigned char)prog[ti]) && ti + 1 < sizeof(token)) {
        token[ti] = prog[ti];
        ti++;
    }
    token[ti] = '\0';
    if (!token[0]) return false;

    if (strchr(token, '/')) {
        if (access(token, X_OK) == 0) {
            struct stat st;
            if (stat(token, &st) == 0 && S_ISREG(st.st_mode)) {
                if (resolved_out && out_sz > 0) {
                    snprintf(resolved_out, out_sz, "%s", token);
                }
                return true;
            }
        }
        return false;
    }

    const char *path_env = getenv("PATH");
    if (!path_env || !path_env[0]) {
        path_env = "/usr/dt/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin";
    }
    char *copy = strdup(path_env);
    if (!copy) return false;

    bool found = false;
    char *saveptr = NULL;
    for (char *dir = strtok_r(copy, ":", &saveptr); dir; dir = strtok_r(NULL, ":", &saveptr)) {
        if (!dir[0]) continue;
        char cand[PATH_MAX * 2];
        snprintf(cand, sizeof(cand), "%s/%s", dir, token);
        struct stat st;
        if (access(cand, X_OK) == 0 && stat(cand, &st) == 0 && S_ISREG(st.st_mode)) {
            if (resolved_out && out_sz > 0) {
                snprintf(resolved_out, out_sz, "%s", cand);
            }
            found = true;
            break;
        }
    }
    free(copy);
    return found;
}

CkPkgBackend ck_pkg_detect_backend(void) {
    const char *override = getenv("CK_PKG_BACKEND");
    if (override && override[0]) {
        if (strcasecmp(override, "apt") == 0)    return CK_PKG_BACKEND_APT;
        if (strcasecmp(override, "dnf") == 0)    return CK_PKG_BACKEND_DNF;
        if (strcasecmp(override, "yum") == 0)    return CK_PKG_BACKEND_YUM;
        if (strcasecmp(override, "pacman") == 0) return CK_PKG_BACKEND_PACMAN;
        if (strcasecmp(override, "zypper") == 0) return CK_PKG_BACKEND_ZYPPER;
        if (strcasecmp(override, "apk") == 0)    return CK_PKG_BACKEND_APK;
        if (strcasecmp(override, "pkg") == 0)    return CK_PKG_BACKEND_PKG;
        if (strcasecmp(override, "none") == 0)   return CK_PKG_BACKEND_NONE;
    }

    if (ck_pkg_which_prog("apt-cache", NULL, 0) && ck_pkg_which_prog("apt-get", NULL, 0)) {
        return CK_PKG_BACKEND_APT;
    }
    if (ck_pkg_which_prog("dnf", NULL, 0)) {
        return CK_PKG_BACKEND_DNF;
    }
    if (ck_pkg_which_prog("yum", NULL, 0)) {
        return CK_PKG_BACKEND_YUM;
    }
    if (ck_pkg_which_prog("zypper", NULL, 0)) {
        return CK_PKG_BACKEND_ZYPPER;
    }
    if (ck_pkg_which_prog("pacman", NULL, 0)) {
        return CK_PKG_BACKEND_PACMAN;
    }
    if (ck_pkg_which_prog("apk", NULL, 0)) {
        return CK_PKG_BACKEND_APK;
    }
    if (ck_pkg_which_prog("pkg", NULL, 0)) {
        return CK_PKG_BACKEND_PKG;
    }
    return CK_PKG_BACKEND_NONE;
}

int ck_pkg_parse_candidates(
    const char *spec,
    char out_names[CK_PKG_MAX_CANDIDATES][CK_PKG_MAX_NAME]
) {
    if (!spec || !spec[0]) return 0;
    int count = 0;
    const char *p = spec;
    while (*p && count < CK_PKG_MAX_CANDIDATES) {
        while (*p && (*p == ',' || isspace((unsigned char)*p))) p++;
        if (!*p) break;
        char buf[CK_PKG_MAX_NAME];
        size_t bi = 0;
        while (*p && *p != ',' && !isspace((unsigned char)*p)) {
            if (bi + 1 < sizeof(buf)) {
                buf[bi++] = *p;
            } else {
                bi = sizeof(buf);
            }
            p++;
        }
        while (*p && *p != ',') p++;
        if (bi > 0 && bi < sizeof(buf)) {
            buf[bi] = '\0';
            if (ck_pkg_name_is_valid(buf)) {
                snprintf(out_names[count], CK_PKG_MAX_NAME, "%s", buf);
                count++;
            }
        }
    }
    return count;
}

static int run_capture_argv(char *const argv[], char *out_buf, size_t out_sz) {
    if (out_buf && out_sz > 0) out_buf[0] = '\0';
    int pfd[2];
    if (pipe(pfd) != 0) return -1;

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (pid == 0) {
        setenv("LC_ALL", "C", 1);
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        int devnull = fileno(fopen("/dev/null", "w"));
        if (devnull >= 0) dup2(devnull, STDERR_FILENO);
        close(pfd[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);

    size_t used = 0;
    char tmp[1024];
    ssize_t nr;
    while ((nr = read(pfd[0], tmp, sizeof(tmp))) > 0) {
        if (out_buf && out_sz > 1 && used + 1 < out_sz) {
            size_t avail = out_sz - 1 - used;
            size_t cp = (size_t)nr < avail ? (size_t)nr : avail;
            memcpy(out_buf + used, tmp, cp);
            used += cp;
            out_buf[used] = '\0';
        }
    }
    close(pfd[0]);

    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

static void trim_line(char *s) {
    if (!s) return;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' || isspace((unsigned char)s[n - 1]))) {
        s[--n] = '\0';
    }
}

static bool query_mock_dir(const char *mock_dir, CkPkgBackend backend, const char *pkg_name, CkPkgInfo *out) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", mock_dir, pkg_name);
    FILE *fp = fopen(path, "r");
    if (!fp) return false;

    out->backend = backend;
    out->available = true;
    snprintf(out->matched_pkg, sizeof(out->matched_pkg), "%s", pkg_name);
    snprintf(out->version, sizeof(out->version), "1.0.0");
    snprintf(out->summary, sizeof(out->summary), "%s package", pkg_name);

    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        trim_line(line);
        if (strncmp(line, "Version:", 8) == 0) {
            const char *v = line + 8;
            while (*v && isspace((unsigned char)*v)) v++;
            snprintf(out->version, sizeof(out->version), "%.*s", (int)(sizeof(out->version) - 1), v);
        } else if (strncmp(line, "Summary:", 8) == 0) {
            const char *v = line + 8;
            while (*v && isspace((unsigned char)*v)) v++;
            snprintf(out->summary, sizeof(out->summary), "%.*s", (int)(sizeof(out->summary) - 1), v);
        } else if (strncmp(line, "Installed:", 10) == 0) {
            const char *v = line + 10;
            while (*v && isspace((unsigned char)*v)) v++;
            out->installed = (strcmp(v, "1") == 0 || strcasecmp(v, "yes") == 0 || strcasecmp(v, "true") == 0);
        }
    }
    fclose(fp);
    return true;
}

bool ck_pkg_query_single(CkPkgBackend backend, const char *pkg_name, CkPkgInfo *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->backend = backend;
    if (backend == CK_PKG_BACKEND_NONE || !ck_pkg_name_is_valid(pkg_name)) {
        return false;
    }

    const char *mock_dir = getenv("CK_PKG_MOCK_DIR");
    if (mock_dir && mock_dir[0]) {
        return query_mock_dir(mock_dir, backend, pkg_name, out);
    }

    char buf[8192];
    if (backend == CK_PKG_BACKEND_APT) {
        char *argv_pol[] = {(char *)"apt-cache", (char *)"policy", (char *)"--", (char *)pkg_name, NULL};
        if (run_capture_argv(argv_pol, buf, sizeof(buf)) != 0 || !buf[0]) {
            return false;
        }
        char cand_ver[128] = {0};
        char inst_ver[128] = {0};
        char *save = NULL;
        for (char *ln = strtok_r(buf, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
            while (*ln && isspace((unsigned char)*ln)) ln++;
            if (strncmp(ln, "Candidate:", 10) == 0) {
                const char *v = ln + 10;
                while (*v && isspace((unsigned char)*v)) v++;
                snprintf(cand_ver, sizeof(cand_ver), "%s", v);
            } else if (strncmp(ln, "Installed:", 10) == 0) {
                const char *v = ln + 10;
                while (*v && isspace((unsigned char)*v)) v++;
                snprintf(inst_ver, sizeof(inst_ver), "%s", v);
            }
        }
        if (!cand_ver[0] || strcmp(cand_ver, "(none)") == 0) {
            return false;
        }
        out->available = true;
        out->installed = (inst_ver[0] && strcmp(inst_ver, "(none)") != 0);
        snprintf(out->matched_pkg, sizeof(out->matched_pkg), "%s", pkg_name);
        snprintf(out->version, sizeof(out->version), "%s", cand_ver);

        char *argv_show[] = {(char *)"apt-cache", (char *)"show", (char *)"--no-all-versions", (char *)"--", (char *)pkg_name, NULL};
        if (run_capture_argv(argv_show, buf, sizeof(buf)) == 0 && buf[0]) {
            save = NULL;
            for (char *ln = strtok_r(buf, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
                if (strncmp(ln, "Description", 11) == 0) {
                    const char *colon = strchr(ln, ':');
                    if (colon) {
                        const char *v = colon + 1;
                        while (*v && isspace((unsigned char)*v)) v++;
                        snprintf(out->summary, sizeof(out->summary), "%s", v);
                        break;
                    }
                }
            }
        }
        return true;
    }

    if (backend == CK_PKG_BACKEND_DNF || backend == CK_PKG_BACKEND_YUM) {
        const char *bin = (backend == CK_PKG_BACKEND_DNF) ? "dnf" : "yum";
        char *argv_info[] = {(char *)bin, (char *)"info", (char *)"-q", (char *)"--", (char *)pkg_name, NULL};
        if (run_capture_argv(argv_info, buf, sizeof(buf)) != 0 || !buf[0]) {
            return false;
        }
        out->available = true;
        snprintf(out->matched_pkg, sizeof(out->matched_pkg), "%s", pkg_name);
        char *save = NULL;
        for (char *ln = strtok_r(buf, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
            if (strncasecmp(ln, "Installed Packages", 18) == 0) {
                out->installed = true;
            } else if (strncasecmp(ln, "Version", 7) == 0 && !out->version[0]) {
                const char *colon = strchr(ln, ':');
                if (colon) {
                    const char *v = colon + 1;
                    while (*v && isspace((unsigned char)*v)) v++;
                    snprintf(out->version, sizeof(out->version), "%s", v);
                }
            } else if (strncasecmp(ln, "Summary", 7) == 0 && !out->summary[0]) {
                const char *colon = strchr(ln, ':');
                if (colon) {
                    const char *v = colon + 1;
                    while (*v && isspace((unsigned char)*v)) v++;
                    snprintf(out->summary, sizeof(out->summary), "%s", v);
                }
            }
        }
        return true;
    }

    if (backend == CK_PKG_BACKEND_PACMAN) {
        char *argv_si[] = {(char *)"pacman", (char *)"-Si", (char *)"--", (char *)pkg_name, NULL};
        if (run_capture_argv(argv_si, buf, sizeof(buf)) != 0 || !buf[0]) {
            return false;
        }
        out->available = true;
        snprintf(out->matched_pkg, sizeof(out->matched_pkg), "%s", pkg_name);
        char *save = NULL;
        for (char *ln = strtok_r(buf, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
            if (strncasecmp(ln, "Version", 7) == 0) {
                const char *colon = strchr(ln, ':');
                if (colon) {
                    const char *v = colon + 1;
                    while (*v && isspace((unsigned char)*v)) v++;
                    snprintf(out->version, sizeof(out->version), "%s", v);
                }
            } else if (strncasecmp(ln, "Description", 11) == 0) {
                const char *colon = strchr(ln, ':');
                if (colon) {
                    const char *v = colon + 1;
                    while (*v && isspace((unsigned char)*v)) v++;
                    snprintf(out->summary, sizeof(out->summary), "%s", v);
                }
            }
        }
        char *argv_qi[] = {(char *)"pacman", (char *)"-Qi", (char *)"--", (char *)pkg_name, NULL};
        out->installed = (run_capture_argv(argv_qi, buf, sizeof(buf)) == 0);
        return true;
    }

    if (backend == CK_PKG_BACKEND_ZYPPER) {
        char *argv_z[] = {(char *)"zypper", (char *)"--non-interactive", (char *)"info", (char *)"--", (char *)pkg_name, NULL};
        if (run_capture_argv(argv_z, buf, sizeof(buf)) != 0 || !buf[0] || strstr(buf, "not found")) {
            return false;
        }
        out->available = true;
        snprintf(out->matched_pkg, sizeof(out->matched_pkg), "%s", pkg_name);
        char *save = NULL;
        for (char *ln = strtok_r(buf, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
            if (strncasecmp(ln, "Version", 7) == 0) {
                const char *colon = strchr(ln, ':');
                if (colon) {
                    const char *v = colon + 1;
                    while (*v && isspace((unsigned char)*v)) v++;
                    snprintf(out->version, sizeof(out->version), "%s", v);
                }
            } else if (strncasecmp(ln, "Summary", 7) == 0) {
                const char *colon = strchr(ln, ':');
                if (colon) {
                    const char *v = colon + 1;
                    while (*v && isspace((unsigned char)*v)) v++;
                    snprintf(out->summary, sizeof(out->summary), "%s", v);
                }
            } else if (strncasecmp(ln, "Installed", 9) == 0 && strstr(ln, "Yes")) {
                out->installed = true;
            }
        }
        return true;
    }

    if (backend == CK_PKG_BACKEND_APK) {
        char *argv_a[] = {(char *)"apk", (char *)"search", (char *)"-e", (char *)pkg_name, NULL};
        if (run_capture_argv(argv_a, buf, sizeof(buf)) != 0 || !buf[0]) {
            return false;
        }
        trim_line(buf);
        if (!buf[0]) return false;
        out->available = true;
        snprintf(out->matched_pkg, sizeof(out->matched_pkg), "%s", pkg_name);
        snprintf(out->version, sizeof(out->version), "%.*s", (int)(sizeof(out->version) - 1), buf);
        return true;
    }

    if (backend == CK_PKG_BACKEND_PKG) {
        char *argv_p[] = {(char *)"pkg", (char *)"rquery", (char *)"%n|%v|%c", (char *)pkg_name, NULL};
        if (run_capture_argv(argv_p, buf, sizeof(buf)) != 0 || !buf[0]) {
            return false;
        }
        trim_line(buf);
        char *bar1 = strchr(buf, '|');
        if (!bar1) return false;
        out->available = true;
        snprintf(out->matched_pkg, sizeof(out->matched_pkg), "%s", pkg_name);
        char *bar2 = strchr(bar1 + 1, '|');
        if (bar2) {
            *bar2 = '\0';
            snprintf(out->version, sizeof(out->version), "%s", bar1 + 1);
            snprintf(out->summary, sizeof(out->summary), "%s", bar2 + 1);
        } else {
            snprintf(out->version, sizeof(out->version), "%s", bar1 + 1);
        }
        return true;
    }

    return false;
}

bool ck_pkg_resolve_candidates(CkPkgBackend backend, const char *spec, CkPkgInfo *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->backend = backend;

    char names[CK_PKG_MAX_CANDIDATES][CK_PKG_MAX_NAME];
    int n = ck_pkg_parse_candidates(spec, names);
    for (int i = 0; i < n; ++i) {
        if (ck_pkg_query_single(backend, names[i], out)) {
            return true;
        }
    }
    return false;
}

int ck_pkg_build_install_argv(
    CkPkgBackend backend,
    const char *pkg_name,
    bool is_root,
    char arg_storage[CK_PKG_MAX_ARGS][256],
    char *argv_out[CK_PKG_MAX_ARGS + 1]
) {
    if (!arg_storage || !argv_out || backend == CK_PKG_BACKEND_NONE || !ck_pkg_name_is_valid(pkg_name)) {
        return 0;
    }

    const char *mock_dir = getenv("CK_PKG_MOCK_DIR");
    if (mock_dir && mock_dir[0]) {
        int n = 0;
        snprintf(arg_storage[n++], 256, "%s", "/bin/sh");
        snprintf(arg_storage[n++], 256, "%s", "-c");
        snprintf(arg_storage[n++], 256, "%s", "echo \"[mock] Installing $1...\"; touch \"$2/.installed_$1\"; echo \"[mock] Done.\"");
        snprintf(arg_storage[n++], 256, "%s", "sh");
        snprintf(arg_storage[n++], 256, "%s", pkg_name);
        snprintf(arg_storage[n++], 256, "%s", mock_dir);
        for (int i = 0; i < n; ++i) argv_out[i] = arg_storage[i];
        argv_out[n] = NULL;
        return n;
    }

    int n = 0;
    if (!is_root) {
        snprintf(arg_storage[n++], 256, "%s", "pkexec");
    }

    switch (backend) {
        case CK_PKG_BACKEND_APT:
            snprintf(arg_storage[n++], 256, "%s", "/bin/sh");
            snprintf(arg_storage[n++], 256, "%s", "-c");
            snprintf(
                arg_storage[n++], 256, "%s",
                "export DEBIAN_FRONTEND=noninteractive; "
                "apt-get install -y -- \"$1\" || (apt-get update && apt-get install -y -- \"$1\")"
            );
            snprintf(arg_storage[n++], 256, "%s", "ck-pkg-install");
            snprintf(arg_storage[n++], 256, "%s", pkg_name);
            break;
        case CK_PKG_BACKEND_DNF:
            snprintf(arg_storage[n++], 256, "%s", "dnf");
            snprintf(arg_storage[n++], 256, "%s", "install");
            snprintf(arg_storage[n++], 256, "%s", "-y");
            snprintf(arg_storage[n++], 256, "%s", "--");
            snprintf(arg_storage[n++], 256, "%s", pkg_name);
            break;
        case CK_PKG_BACKEND_YUM:
            snprintf(arg_storage[n++], 256, "%s", "yum");
            snprintf(arg_storage[n++], 256, "%s", "install");
            snprintf(arg_storage[n++], 256, "%s", "-y");
            snprintf(arg_storage[n++], 256, "%s", "--");
            snprintf(arg_storage[n++], 256, "%s", pkg_name);
            break;
        case CK_PKG_BACKEND_PACMAN:
            snprintf(arg_storage[n++], 256, "%s", "pacman");
            snprintf(arg_storage[n++], 256, "%s", "-S");
            snprintf(arg_storage[n++], 256, "%s", "--noconfirm");
            snprintf(arg_storage[n++], 256, "%s", "--needed");
            snprintf(arg_storage[n++], 256, "%s", "--");
            snprintf(arg_storage[n++], 256, "%s", pkg_name);
            break;
        case CK_PKG_BACKEND_ZYPPER:
            snprintf(arg_storage[n++], 256, "%s", "zypper");
            snprintf(arg_storage[n++], 256, "%s", "--non-interactive");
            snprintf(arg_storage[n++], 256, "%s", "install");
            snprintf(arg_storage[n++], 256, "%s", "--");
            snprintf(arg_storage[n++], 256, "%s", pkg_name);
            break;
        case CK_PKG_BACKEND_APK:
            snprintf(arg_storage[n++], 256, "%s", "apk");
            snprintf(arg_storage[n++], 256, "%s", "add");
            snprintf(arg_storage[n++], 256, "%s", "--");
            snprintf(arg_storage[n++], 256, "%s", pkg_name);
            break;
        case CK_PKG_BACKEND_PKG:
            snprintf(arg_storage[n++], 256, "%s", "pkg");
            snprintf(arg_storage[n++], 256, "%s", "install");
            snprintf(arg_storage[n++], 256, "%s", "-y");
            snprintf(arg_storage[n++], 256, "%s", "--");
            snprintf(arg_storage[n++], 256, "%s", pkg_name);
            break;
        default:
            return 0;
    }

    for (int i = 0; i < n; ++i) {
        argv_out[i] = arg_storage[i];
    }
    argv_out[n] = NULL;
    return n;
}
