/*
 * ck-pkg-backend.h - Multi-distribution package registry probe and
 *                    Polkit-elevated installation command builder for CK Core.
 */

#ifndef CK_PKG_BACKEND_H
#define CK_PKG_BACKEND_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CK_PKG_MAX_CANDIDATES 8
#define CK_PKG_MAX_NAME       128
#define CK_PKG_MAX_ARGS       16

typedef enum {
    CK_PKG_BACKEND_NONE = 0,
    CK_PKG_BACKEND_APT,
    CK_PKG_BACKEND_DNF,
    CK_PKG_BACKEND_YUM,
    CK_PKG_BACKEND_PACMAN,
    CK_PKG_BACKEND_ZYPPER,
    CK_PKG_BACKEND_APK,
    CK_PKG_BACKEND_PKG
} CkPkgBackend;

typedef struct {
    CkPkgBackend backend;
    bool         available;
    bool         installed;
    char         matched_pkg[CK_PKG_MAX_NAME];
    char         version[128];
    char         summary[256];
} CkPkgInfo;

const char  *ck_pkg_backend_display_name(CkPkgBackend backend);
const char  *ck_pkg_backend_slug(CkPkgBackend backend);
CkPkgBackend ck_pkg_detect_backend(void);

bool ck_pkg_name_is_valid(const char *name);
bool ck_pkg_which_prog(const char *prog, char *resolved_out, size_t out_sz);

int ck_pkg_parse_candidates(
    const char *spec,
    char out_names[CK_PKG_MAX_CANDIDATES][CK_PKG_MAX_NAME]
);

bool ck_pkg_query_single(CkPkgBackend backend, const char *pkg_name, CkPkgInfo *out);

bool ck_pkg_resolve_candidates(
    CkPkgBackend backend,
    const char *spec,
    CkPkgInfo *out
);

int ck_pkg_build_install_argv(
    CkPkgBackend backend,
    const char *pkg_name,
    bool is_root,
    char arg_storage[CK_PKG_MAX_ARGS][256],
    char *argv_out[CK_PKG_MAX_ARGS + 1]
);

#ifdef __cplusplus
}
#endif

#endif /* CK_PKG_BACKEND_H */
