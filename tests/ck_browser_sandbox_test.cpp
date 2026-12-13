#include <cassert>
#include <cstdio>
#include <string>
#include <sys/stat.h>

#include "../src/ck-browser/sandbox_utils.h"

int main()
{
    /* CLI flag parsing */
    const char *argv_none[] = {"ck-browser", "https://example.com"};
    assert(!ck_browser_has_no_sandbox_arg(2, argv_none));
    const char *argv_flag[] = {"ck-browser", "--no-sandbox", "https://example.com"};
    assert(ck_browser_has_no_sandbox_arg(3, argv_flag));
    assert(!ck_browser_has_no_sandbox_arg(0, nullptr));

    /* Env flag parsing */
    assert(!ck_browser_env_flag_enabled(nullptr));
    assert(!ck_browser_env_flag_enabled(""));
    assert(!ck_browser_env_flag_enabled("0"));
    assert(!ck_browser_env_flag_enabled("false"));
    assert(ck_browser_env_flag_enabled("1"));
    assert(ck_browser_env_flag_enabled("true"));
    assert(ck_browser_env_flag_enabled("YES"));
    assert(ck_browser_env_flag_enabled(" on "));

    /* Setuid sandbox permission validation */
    assert(ck_browser_is_valid_suid_sandbox(0, S_IFREG | 04755));
    assert(!ck_browser_is_valid_suid_sandbox(1000, S_IFREG | 04755)); /* non-root owner */
    assert(!ck_browser_is_valid_suid_sandbox(0, S_IFREG | 0755));     /* missing setuid bit */
    assert(!ck_browser_is_valid_suid_sandbox(0, S_IFREG | 04777));    /* world-writable */
    assert(!ck_browser_is_valid_suid_sandbox(0, S_IFDIR | 04755));    /* directory */

    /* Decision matrix */
    {
        SandboxEnvironment env;
        env.userns_available = true;
        SandboxDecision d = ck_browser_evaluate_sandbox(env);
        assert(d.use_sandbox);
        assert(d.mode == "user-namespace");
    }
    {
        SandboxEnvironment env;
        env.userns_available = false;
        env.suid_sandbox_valid = true;
        env.suid_sandbox_path = "/usr/lib/ck-browser/chrome-sandbox";
        SandboxDecision d = ck_browser_evaluate_sandbox(env);
        assert(d.use_sandbox);
        assert(d.mode == "setuid-sandbox");
        assert(d.suid_sandbox_path == "/usr/lib/ck-browser/chrome-sandbox");
    }
    {
        SandboxEnvironment env;
        env.userns_available = false;
        env.suid_sandbox_valid = false;
        SandboxDecision d = ck_browser_evaluate_sandbox(env);
        assert(!d.use_sandbox);
        assert(d.mode == "disabled-fallback");
    }
    {
        SandboxEnvironment env;
        env.cli_no_sandbox = true;
        env.userns_available = true;
        SandboxDecision d = ck_browser_evaluate_sandbox(env);
        assert(!d.use_sandbox);
        assert(d.mode == "disabled");
    }
    {
        SandboxEnvironment env;
        env.env_no_sandbox = true;
        env.userns_available = true;
        SandboxDecision d = ck_browser_evaluate_sandbox(env);
        assert(!d.use_sandbox);
        assert(d.mode == "disabled");
    }
    {
        SandboxEnvironment env;
        env.is_root = true;
        env.userns_available = true;
        SandboxDecision d = ck_browser_evaluate_sandbox(env);
        assert(!d.use_sandbox);
        assert(d.mode == "disabled");
    }
    {
        SandboxEnvironment env;
        env.env_force_sandbox = true;
        SandboxDecision d = ck_browser_evaluate_sandbox(env);
        assert(d.use_sandbox);
        assert(d.mode == "forced");
    }

    printf("ck_browser_sandbox_test: all checks passed\n");
    return 0;
}
