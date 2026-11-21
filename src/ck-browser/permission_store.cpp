#include "permission_store.h"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

static void ensure_parent_dir_exists(const std::string &path)
{
    size_t slash = path.rfind('/');
    if (slash == std::string::npos || slash == 0) return;
    std::string dir = path.substr(0, slash);
    size_t pos = 1;
    while ((pos = dir.find('/', pos)) != std::string::npos) {
        mkdir(dir.substr(0, pos).c_str(), 0755);
        pos++;
    }
    mkdir(dir.c_str(), 0755);
}

static std::string sanitize_tsv_field(const std::string &in)
{
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        if (c == '\t' || c == '\r' || c == '\n') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string PermissionStore::defaultStoragePath()
{
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0] != '\0') {
        return std::string(xdg) + "/ck-core/ck-browser-permissions.tsv";
    }
    const char *home = getenv("HOME");
    if (home && home[0] != '\0') {
        return std::string(home) + "/.config/ck-core/ck-browser-permissions.tsv";
    }
    return "ck-browser-permissions.tsv";
}

PermissionStore::PermissionStore(const std::string &storage_path)
    : storage_path_(storage_path.empty() ? defaultStoragePath() : storage_path)
{
}

void PermissionStore::load()
{
    entries_.clear();
    std::ifstream in(storage_path_);
    if (!in.is_open()) return;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        std::string origin = line.substr(0, t1);
        std::string perm = line.substr(t1 + 1, t2 - t1 - 1);
        std::string val = line.substr(t2 + 1);
        if (origin.empty() || perm.empty()) continue;
        if (val == "allow") {
            entries_[{origin, perm}] = true;
        } else if (val == "deny") {
            entries_[{origin, perm}] = false;
        }
    }
}

bool PermissionStore::save() const
{
    ensure_parent_dir_exists(storage_path_);
    std::ofstream out(storage_path_, std::ios::trunc);
    if (!out.is_open()) return false;
    for (const auto &kv : entries_) {
        out << sanitize_tsv_field(kv.first.first) << '\t'
            << sanitize_tsv_field(kv.first.second) << '\t'
            << (kv.second ? "allow" : "deny") << '\n';
    }
    return out.good();
}

PermissionDecision PermissionStore::lookup(const std::string &origin, const std::string &permission_key) const
{
    auto it = entries_.find({origin, permission_key});
    if (it == entries_.end()) return PermissionDecision::Ask;
    return it->second ? PermissionDecision::Allow : PermissionDecision::Deny;
}

void PermissionStore::remember(const std::string &origin, const std::string &permission_key, bool allow)
{
    if (origin.empty() || permission_key.empty()) return;
    entries_[{origin, permission_key}] = allow;
    save();
}

void PermissionStore::clearAll()
{
    entries_.clear();
    save();
}

std::string ck_browser_permission_mask_label(uint32_t mask)
{
    /* Matches cef_permission_request_types_t bitflags */
    struct FlagName {
        uint32_t bit;
        const char *name;
    };
    static const FlagName kFlags[] = {
        {1u << 1, "Camera"},
        {1u << 2, "Camera (Pan/Tilt/Zoom)"},
        {1u << 3, "Clipboard"},
        {1u << 8, "Geolocation"},
        {1u << 12, "Microphone"},
        {1u << 13, "MIDI"},
        {1u << 15, "Notifications"},
        {1u << 16, "Pointer Lock"},
        {1u << 19, "Screen Sharing"},
        {1u << 20, "Storage Access"},
    };
    std::string out;
    for (const auto &f : kFlags) {
        if (mask & f.bit) {
            if (!out.empty()) out += ", ";
            out += f.name;
        }
    }
    if (out.empty()) {
        std::ostringstream oss;
        oss << "Site Permission (0x" << std::hex << mask << ")";
        return oss.str();
    }
    return out;
}
