#include "i18n.hpp"

#include <cstdlib>
#include <cstring>

namespace cksb {

static Lang g_lang = Lang::English;

void setLanguage(Lang l) { g_lang = l; }
Lang language() { return g_lang; }

Lang languageFromEnvironment()
{
    static const char *const vars[] = {"LC_ALL", "LC_MESSAGES", "LANG"};
    for (const char *v : vars) {
        const char *e = std::getenv(v);
        if (e && *e) return std::strncmp(e, "de", 2) == 0 ? Lang::German : Lang::English;
    }
    return Lang::English;
}

const char *tr(const LText &t)
{
    if (g_lang == Lang::German && t.de && *t.de) return t.de;
    return t.en ? t.en : "";
}

std::string trf(const LText &t, const std::string &a1, const std::string &a2, const std::string &a3)
{
    const std::string *args[3] = {&a1, &a2, &a3};
    std::string out;
    for (const char *p = tr(t); *p; ++p) {
        if (*p == '%' && p[1] >= '1' && p[1] <= '3') {
            out += *args[p[1] - '1'];
            ++p;
        } else {
            out += *p;
        }
    }
    return out;
}

} // namespace cksb
