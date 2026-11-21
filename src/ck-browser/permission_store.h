#ifndef CK_BROWSER_PERMISSION_STORE_H
#define CK_BROWSER_PERMISSION_STORE_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>

enum class PermissionDecision {
    Ask,
    Allow,
    Deny
};

class PermissionStore {
public:
    explicit PermissionStore(const std::string &storage_path = "");

    static std::string defaultStoragePath();

    void load();
    bool save() const;

    PermissionDecision lookup(const std::string &origin, const std::string &permission_key) const;
    void remember(const std::string &origin, const std::string &permission_key, bool allow);
    void clearAll();
    size_t count() const { return entries_.size(); }

private:
    std::string storage_path_;
    std::map<std::pair<std::string, std::string>, bool> entries_;
};

std::string ck_browser_permission_mask_label(uint32_t mask);

#endif // CK_BROWSER_PERMISSION_STORE_H
