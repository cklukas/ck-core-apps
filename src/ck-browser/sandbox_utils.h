#ifndef CK_BROWSER_SANDBOX_UTILS_H
#define CK_BROWSER_SANDBOX_UTILS_H

#include <string>
#include <sys/types.h>

struct SandboxEnvironment {
    bool cli_no_sandbox = false;
    bool env_no_sandbox = false;
    bool env_force_sandbox = false;
    bool is_root = false;
    bool userns_available = false;
    bool suid_sandbox_valid = false;
    std::string suid_sandbox_path;
};

struct SandboxDecision {
    bool use_sandbox = false;
    std::string mode;
    std::string reason;
    std::string suid_sandbox_path;
};

bool ck_browser_has_no_sandbox_arg(int argc, const char *const *argv);
bool ck_browser_env_flag_enabled(const char *value);
bool ck_browser_is_valid_suid_sandbox(uid_t owner_uid, mode_t mode);
SandboxDecision ck_browser_evaluate_sandbox(const SandboxEnvironment &env);
SandboxDecision ck_browser_detect_sandbox_policy(int argc, const char *const *argv, const char *exe_dir);

#endif // CK_BROWSER_SANDBOX_UTILS_H
