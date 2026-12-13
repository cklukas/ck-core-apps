#include "sandbox_utils.h"

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#ifdef __linux__
#include <sched.h>
#endif

bool ck_browser_has_no_sandbox_arg(int argc, const char *const *argv)
{
    if (!argv || argc <= 0) return false;
    for (int i = 1; i < argc; ++i) {
        if (argv[i] && strcmp(argv[i], "--no-sandbox") == 0) {
            return true;
        }
    }
    return false;
}

bool ck_browser_env_flag_enabled(const char *value)
{
    if (!value || value[0] == '\0') return false;
    std::string lower;
    for (const unsigned char *p = (const unsigned char *)value; *p; ++p) {
        if (!std::isspace(*p)) {
            lower.push_back((char)std::tolower(*p));
        }
    }
    return lower == "1" || lower == "true" || lower == "yes" || lower == "on";
}

bool ck_browser_is_valid_suid_sandbox(uid_t owner_uid, mode_t mode)
{
    return S_ISREG(mode) && owner_uid == 0 && (mode & 07777) == 04755;
}

SandboxDecision ck_browser_evaluate_sandbox(const SandboxEnvironment &env)
{
    SandboxDecision decision;
    if (env.cli_no_sandbox) {
        decision.use_sandbox = false;
        decision.mode = "disabled";
        decision.reason = "disabled by --no-sandbox flag";
        return decision;
    }
    if (env.env_no_sandbox) {
        decision.use_sandbox = false;
        decision.mode = "disabled";
        decision.reason = "disabled by CK_BROWSER_NO_SANDBOX";
        return decision;
    }
    if (env.is_root) {
        decision.use_sandbox = false;
        decision.mode = "disabled";
        decision.reason = "running as root (uid 0)";
        return decision;
    }
    if (env.userns_available) {
        decision.use_sandbox = true;
        decision.mode = "user-namespace";
        decision.reason = "unprivileged user namespaces available";
        return decision;
    }
    if (env.suid_sandbox_valid && !env.suid_sandbox_path.empty()) {
        decision.use_sandbox = true;
        decision.mode = "setuid-sandbox";
        decision.reason = "valid root-owned setuid chrome-sandbox found";
        decision.suid_sandbox_path = env.suid_sandbox_path;
        return decision;
    }
    if (env.env_force_sandbox) {
        decision.use_sandbox = true;
        decision.mode = "forced";
        decision.reason = "forced by CK_BROWSER_SANDBOX";
        return decision;
    }
    decision.use_sandbox = false;
    decision.mode = "disabled-fallback";
    decision.reason = "neither unprivileged user namespaces nor setuid chrome-sandbox available";
    return decision;
}

namespace {

bool read_sysctl_int(const char *path, int *out_val)
{
    if (!path || !out_val) return false;
    std::ifstream in(path);
    if (!in.is_open()) return false;
    int val = 0;
    if (!(in >> val)) return false;
    *out_val = val;
    return true;
}

bool probe_unprivileged_userns()
{
#ifdef __linux__
    int val = 0;
    if (read_sysctl_int("/proc/sys/kernel/unprivileged_userns_clone", &val) && val == 0) {
        return false;
    }
    if (read_sysctl_int("/proc/sys/user/max_user_namespaces", &val) && val <= 0) {
        return false;
    }
    /*
     * Probe actual CLONE_NEWUSER creation in a short-lived child process so
     * AppArmor unprivileged userns restrictions (e.g. Ubuntu 24.04/26.04) and
     * container seccomp policies are detected accurately without mutating the
     * parent process namespace state.
     */
    pid_t pid = fork();
    if (pid < 0) {
        return false;
    }
    if (pid == 0) {
        /*
         * Ubuntu 23.10+ AppArmor (apparmor_restrict_unprivileged_userns=1)
         * permits unshare(CLONE_NEWUSER) for unconfined processes but denies
         * capability-gated namespace operations such as unshare(CLONE_NEWNS)
         * inside the new user namespace with EPERM. Chromium's zygote needs
         * both, so probe both in sequence.
         */
        if (unshare(CLONE_NEWUSER) == 0 && unshare(CLONE_NEWNS) == 0) {
            _exit(0);
        }
        _exit(1);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            return false;
        }
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#else
    return false;
#endif
}

std::string find_valid_suid_sandbox(const char *exe_dir)
{
    std::vector<std::string> candidates;
    const char *env_sandbox = getenv("CHROME_DEVEL_SANDBOX");
    if (env_sandbox && env_sandbox[0] != '\0') {
        candidates.emplace_back(env_sandbox);
    }
    if (exe_dir && exe_dir[0] != '\0') {
        candidates.emplace_back(std::string(exe_dir) + "/chrome-sandbox");
        candidates.emplace_back(std::string(exe_dir) + "/../lib/ck-browser/chrome-sandbox");
    }
    candidates.emplace_back("/usr/lib/ck-browser/chrome-sandbox");
    candidates.emplace_back("/usr/local/lib/ck-browser/chrome-sandbox");

    for (const auto &path : candidates) {
        struct stat st;
        if (stat(path.c_str(), &st) == 0 && ck_browser_is_valid_suid_sandbox(st.st_uid, st.st_mode)) {
            return path;
        }
    }
    return std::string();
}

} // namespace

SandboxDecision ck_browser_detect_sandbox_policy(int argc, const char *const *argv, const char *exe_dir)
{
    SandboxEnvironment env;
    env.cli_no_sandbox = ck_browser_has_no_sandbox_arg(argc, argv);
    env.env_no_sandbox = ck_browser_env_flag_enabled(getenv("CK_BROWSER_NO_SANDBOX"));
    env.env_force_sandbox = ck_browser_env_flag_enabled(getenv("CK_BROWSER_SANDBOX"));
    env.is_root = (geteuid() == 0);

    if (!env.cli_no_sandbox && !env.env_no_sandbox && !env.is_root) {
        env.userns_available = probe_unprivileged_userns();
        if (!env.userns_available) {
            env.suid_sandbox_path = find_valid_suid_sandbox(exe_dir);
            env.suid_sandbox_valid = !env.suid_sandbox_path.empty();
        }
    }
    return ck_browser_evaluate_sandbox(env);
}
