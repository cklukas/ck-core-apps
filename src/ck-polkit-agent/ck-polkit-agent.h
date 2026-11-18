/*
 * ck-polkit-agent.h - Native Motif Polkit Authentication Agent for CK Core CDE
 *                     (Wayland & X11/XLibre).
 */

#ifndef CK_POLKIT_AGENT_H
#define CK_POLKIT_AGENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define CK_POLKIT_MAX_IDENTITIES 16
#define CK_POLKIT_MAX_SECRET     512

typedef enum {
    CK_PK_LINE_UNKNOWN = 0,
    CK_PK_LINE_PROMPT_ECHO_OFF,
    CK_PK_LINE_PROMPT_ECHO_ON,
    CK_PK_LINE_ERROR_MSG,
    CK_PK_LINE_TEXT_INFO,
    CK_PK_LINE_SUCCESS,
    CK_PK_LINE_FAILURE
} CkPolkitHelperEventKind;

typedef struct {
    CkPolkitHelperEventKind kind;
    const char *payload;
} CkPolkitHelperEvent;

typedef struct {
    uint32_t uid;
    char username[128];
    char gecos[128];
} CkPolkitIdentity;

typedef struct {
    int read_fd;
    int write_fd;
    pid_t child_pid;
    bool is_socket;
    char line_buf[1024];
    size_t line_len;
} CkPolkitHelperSession;

void ck_polkit_zero_memory(void *buf, size_t len);
uint64_t ck_polkit_read_proc_start_time(pid_t pid);
CkPolkitHelperEvent ck_polkit_parse_helper_line(const char *line);

int ck_polkit_select_default_identity(const CkPolkitIdentity *ids,
                                      int count,
                                      uid_t current_uid);

bool ck_polkit_helper_open(CkPolkitHelperSession *sess,
                           const char *username,
                           const char *cookie);
bool ck_polkit_helper_send_response(CkPolkitHelperSession *sess,
                                    const char *secret);
/* Returns 1 when a complete line was extracted into out_line, 0 when more data
 * is needed, or -1 on EOF/error. */
int ck_polkit_helper_read_line(CkPolkitHelperSession *sess,
                               char *out_line,
                               size_t out_sz);
void ck_polkit_helper_close(CkPolkitHelperSession *sess);

#endif /* CK_POLKIT_AGENT_H */
