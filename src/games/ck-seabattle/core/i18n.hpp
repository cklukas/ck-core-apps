// ck-seabattle: two-language text (English/German) kept side by side.
#ifndef CK_SEABATTLE_CORE_I18N_HPP
#define CK_SEABATTLE_CORE_I18N_HPP

#include <string>

namespace cksb {

enum class Lang { English, German };

struct LText {
    const char *en = "";
    const char *de = "";
};

void setLanguage(Lang l);
Lang language();
// Picks the language from LC_ALL / LC_MESSAGES / LANG ("de*" selects German).
Lang languageFromEnvironment();

const char *tr(const LText &t);

// Replaces %1..%3 in the translated text with the given arguments.
std::string trf(const LText &t, const std::string &a1 = {}, const std::string &a2 = {},
                const std::string &a3 = {});

} // namespace cksb

#endif
