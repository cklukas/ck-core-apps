/*
 * ck_polkit_agent_test.c - Unit and socket-helper framing tests for
 *                          ck-polkit-agent.
 */

#define _GNU_SOURCE
#include "../src/ck-polkit-agent/ck-polkit-agent.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static void test_parse_lines(void)
{
    CkPolkitHelperEvent e1 = ck_polkit_parse_helper_line("PAM_PROMPT_ECHO_OFF Password: ");
    assert(e1.kind == CK_PK_LINE_PROMPT_ECHO_OFF);
    assert(strcmp(e1.payload, "Password: ") == 0);

    CkPolkitHelperEvent e2 = ck_polkit_parse_helper_line("PAM_PROMPT_ECHO_ON Verification code: ");
    assert(e2.kind == CK_PK_LINE_PROMPT_ECHO_ON);
    assert(strcmp(e2.payload, "Verification code: ") == 0);

    CkPolkitHelperEvent e3 = ck_polkit_parse_helper_line("PAM_ERROR_MSG Account locked");
    assert(e3.kind == CK_PK_LINE_ERROR_MSG);
    assert(strcmp(e3.payload, "Account locked") == 0);

    CkPolkitHelperEvent e4 = ck_polkit_parse_helper_line("SUCCESS");
    assert(e4.kind == CK_PK_LINE_SUCCESS);

    CkPolkitHelperEvent e5 = ck_polkit_parse_helper_line("FAILURE");
    assert(e5.kind == CK_PK_LINE_FAILURE);
}

static void test_identity_selection(void)
{
    CkPolkitIdentity ids[3] = {
        { 0, "root", "root" },
        { 1000, "alice", "Alice Admin" },
        { 501, "klukas", "Christian Klukas" },
    };
    assert(ck_polkit_select_default_identity(ids, 3, 501) == 2);
    assert(ck_polkit_select_default_identity(ids, 3, 9999) == 0);
    assert(ck_polkit_select_default_identity(ids, 0, 501) == -1);
}

static void test_socket_helper_roundtrip(void)
{
    char tmpl[] = "/var/tmp/ck-pk-sock-XXXXXX";
    const char *td = getenv("TMPDIR");
    char dirbuf[256];
    if (td && strlen(td) < 200) {
        snprintf(dirbuf, sizeof(dirbuf), "%s/ck-pk-XXXXXX", td);
    } else {
        snprintf(dirbuf, sizeof(dirbuf), "%s", tmpl);
    }
    char *dir = mkdtemp(dirbuf);
    assert(dir != NULL);

    char sock_path[300];
    snprintf(sock_path, sizeof(sock_path), "%s/helper.sock", dir);

    int lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(lfd >= 0);
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    assert(strlen(sock_path) < sizeof(sun.sun_path));
    memcpy(sun.sun_path, sock_path, strlen(sock_path) + 1);
    assert(bind(lfd, (struct sockaddr *)&sun, sizeof(sun)) == 0);
    assert(listen(lfd, 2) == 0);

    pid_t srv = fork();
    assert(srv >= 0);
    if (srv == 0) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) _exit(2);
        FILE *fp = fdopen(cfd, "r+");
        char uline[128] = {0}, cline[128] = {0}, pline[128] = {0};
        if (!fgets(uline, sizeof(uline), fp) || !fgets(cline, sizeof(cline), fp)) _exit(3);
        if (strcmp(uline, "klukas\n") != 0 || strcmp(cline, "cookie-wp14-123\n") != 0) _exit(4);
        fprintf(fp, "PAM_PROMPT_ECHO_OFF Password: \n");
        fflush(fp);
        if (!fgets(pline, sizeof(pline), fp)) _exit(5);
        if (strcmp(pline, "s3cr3t!\n") == 0) {
            fprintf(fp, "SUCCESS\n");
        } else {
            fprintf(fp, "FAILURE\n");
        }
        fflush(fp);
        fclose(fp);
        close(lfd);
        _exit(0);
    }
    close(lfd);

    setenv("CK_POLKIT_HELPER_SOCKET", sock_path, 1);
    CkPolkitHelperSession sess;
    assert(ck_polkit_helper_open(&sess, "klukas", "cookie-wp14-123"));

    char line[256];
    int rc = 0;
    for (int tries = 0; tries < 50 && (rc = ck_polkit_helper_read_line(&sess, line, sizeof(line))) == 0; ++tries) {
        usleep(10000);
    }
    assert(rc == 1);
    CkPolkitHelperEvent ev = ck_polkit_parse_helper_line(line);
    assert(ev.kind == CK_PK_LINE_PROMPT_ECHO_OFF);

    assert(ck_polkit_helper_send_response(&sess, "s3cr3t!"));
    for (int tries = 0; tries < 50 && (rc = ck_polkit_helper_read_line(&sess, line, sizeof(line))) == 0; ++tries) {
        usleep(10000);
    }
    assert(rc == 1);
    ev = ck_polkit_parse_helper_line(line);
    assert(ev.kind == CK_PK_LINE_SUCCESS);

    ck_polkit_helper_close(&sess);
    unsetenv("CK_POLKIT_HELPER_SOCKET");

    int st = 0;
    assert(waitpid(srv, &st, 0) == srv && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    unlink(sock_path);
    rmdir(dir);
}

int main(void)
{
    test_parse_lines();
    test_identity_selection();
    test_socket_helper_roundtrip();
#ifdef __linux__
    assert(ck_polkit_read_proc_start_time(getpid()) > 0);
#endif
    printf("ck-polkit-agent unit & socket-helper tests passed.\n");
    return 0;
}
