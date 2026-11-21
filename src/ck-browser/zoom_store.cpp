#include "zoom_store.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sys/stat.h>

static void ensure_parent_dir(const std::string &path)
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

std::string ZoomStore::defaultStoragePath()
{
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0] != '\0') {
        return std::string(xdg) + "/ck-core/ck-browser-zoom.tsv";
    }
    const char *home = getenv("HOME");
    if (home && home[0] != '\0') {
        return std::string(home) + "/.config/ck-core/ck-browser-zoom.tsv";
    }
    return "ck-browser-zoom.tsv";
}

std::string ZoomStore::normalizeHost(const std::string &host)
{
    std::string out;
    out.reserve(host.size());
    for (unsigned char c : host) {
        if (!std::isspace(c) && c != '\t' && c != '\r' && c != '\n') {
            out.push_back((char)std::tolower(c));
        }
    }
    return out;
}

ZoomStore::ZoomStore(const std::string &storage_path)
    : storage_path_(storage_path.empty() ? defaultStoragePath() : storage_path)
{
}

void ZoomStore::load()
{
    levels_.clear();
    std::ifstream in(storage_path_);
    if (!in.is_open()) return;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        std::string host = normalizeHost(line.substr(0, tab));
        if (host.empty()) continue;
        double level = std::strtod(line.substr(tab + 1).c_str(), nullptr);
        if (std::isfinite(level) && std::fabs(level) > 0.01) {
            levels_[host] = level;
        }
    }
}

bool ZoomStore::save() const
{
    ensure_parent_dir(storage_path_);
    std::ofstream out(storage_path_, std::ios::trunc);
    if (!out.is_open()) return false;
    out << std::fixed << std::setprecision(4);
    for (const auto &kv : levels_) {
        out << kv.first << '\t' << kv.second << '\n';
    }
    return out.good();
}

bool ZoomStore::getZoom(const std::string &host, double *out_level) const
{
    std::string key = normalizeHost(host);
    auto it = levels_.find(key);
    if (it == levels_.end()) return false;
    if (out_level) *out_level = it->second;
    return true;
}

void ZoomStore::setZoom(const std::string &host, double level)
{
    std::string key = normalizeHost(host);
    if (key.empty() || !std::isfinite(level)) return;
    if (std::fabs(level) <= 0.01) {
        if (levels_.erase(key) > 0) {
            save();
        }
        return;
    }
    levels_[key] = level;
    save();
}

void ZoomStore::clearAll()
{
    levels_.clear();
    save();
}

ZoomStore &ck_browser_zoom_store()
{
    static ZoomStore store;
    static bool loaded = false;
    if (!loaded) {
        store.load();
        loaded = true;
    }
    return store;
}
