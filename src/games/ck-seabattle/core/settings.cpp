#include "settings.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

namespace cksb {

void Settings::open(const std::string &path)
{
    path_ = path;
    values_.clear();
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        size_t sp = line.find(' ');
        if (line.empty() || line[0] == '#' || sp == std::string::npos || sp == 0) continue;
        values_[line.substr(0, sp)] = line.substr(sp + 1);
    }
}

std::string Settings::get(const std::string &key, const std::string &fallback) const
{
    auto it = values_.find(key);
    return it == values_.end() ? fallback : it->second;
}

int Settings::getInt(const std::string &key, int fallback) const
{
    auto it = values_.find(key);
    if (it == values_.end()) return fallback;
    char *end = nullptr;
    long v = std::strtol(it->second.c_str(), &end, 10);
    return end == it->second.c_str() ? fallback : int(v);
}

void Settings::set(const std::string &key, const std::string &value)
{
    if (key.empty() || key.find_first_of(" \n") != std::string::npos) return;
    std::string clean = value;
    for (char &c : clean)
        if (c == '\n' || c == '\r') c = ' ';
    auto it = values_.find(key);
    if (it != values_.end() && it->second == clean) return;
    values_[key] = clean;
    save();
}

void Settings::setInt(const std::string &key, int value) { set(key, std::to_string(value)); }

void Settings::save() const
{
    if (path_.empty()) return;
    size_t slash = path_.rfind('/');
    if (slash != std::string::npos && slash > 0) mkdir(path_.substr(0, slash).c_str(), 0700);
    // Write a sibling file first so a crash never leaves a truncated store.
    std::string tmp = path_ + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) return;
        for (const auto &kv : values_) out << kv.first << ' ' << kv.second << '\n';
        if (!out.good()) return;
    }
    std::rename(tmp.c_str(), path_.c_str());
}

} // namespace cksb
