// ck-seabattle: small "key value" settings file holding many keys (options and
// per-game statistics). Every change is written back at once.
#ifndef CK_SEABATTLE_CORE_SETTINGS_HPP
#define CK_SEABATTLE_CORE_SETTINGS_HPP

#include <map>
#include <string>

namespace cksb {

class Settings {
public:
    // Reads the file if it exists; a missing file is an empty store.
    void open(const std::string &path);
    std::string get(const std::string &key, const std::string &fallback = {}) const;
    int getInt(const std::string &key, int fallback = 0) const;
    void set(const std::string &key, const std::string &value);
    void setInt(const std::string &key, int value);

private:
    void save() const;
    std::string path_;
    std::map<std::string, std::string> values_;
};

} // namespace cksb

#endif
