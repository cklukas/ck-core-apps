#include "protocol.hpp"

#include <sstream>
#include <vector>

namespace cksb::net {

namespace {

std::vector<std::string> words(const std::string &s)
{
    std::vector<std::string> out;
    std::istringstream in(s);
    std::string w;
    while (in >> w) out.push_back(w);
    return out;
}

// A whole number in [lo, hi] written with digits only.
bool number(const std::string &s, int lo, int hi, int &out)
{
    if (s.empty() || s.size() > 6) return false;
    int v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    if (v < lo || v > hi) return false;
    out = v;
    return true;
}

bool flag(const std::string &s, bool &out)
{
    int v = 0;
    if (!number(s, 0, 1, v)) return false;
    out = v == 1;
    return true;
}

} // namespace

std::string cleanName(const std::string &raw)
{
    std::string out;
    for (unsigned char c : raw) {
        if (c < 0x20 || c == 0x7F) c = ' ';
        if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
        out.push_back(char(c));
    }
    if (out.size() > kMaxName) {
        out.resize(kMaxName);
        // Do not end in the middle of a UTF-8 character.
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) out.pop_back();
        if (!out.empty() && (static_cast<unsigned char>(out.back()) & 0x80)) out.pop_back();
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? std::string("Player") : out;
}

std::string encode(const Msg &m)
{
    switch (m.type) {
    case MsgType::Hello: return "HELLO " + std::to_string(m.version) + " " + cleanName(m.name);
    case MsgType::Rules:
        return std::string("RULES ") + (m.rules.salvo ? "1 " : "0 ") + (m.rules.mayTouch ? "1" : "0");
    case MsgType::Ready: return "READY";
    case MsgType::Fire: return "FIRE " + std::to_string(m.x) + " " + std::to_string(m.y);
    case MsgType::Result: {
        std::string s = "RESULT " + std::to_string(m.x) + " " + std::to_string(m.y) + " ";
        if (m.report.kind == Shot::Miss) return s + "miss";
        if (m.report.kind == Shot::Hit) return s + "hit";
        const Ship &sh = m.report.ship;
        return s + "sunk " + std::to_string(sh.type) + " " + std::to_string(sh.x) + " " + std::to_string(sh.y) +
               (sh.horizontal ? " h" : " v");
    }
    case MsgType::Reveal: return "REVEAL " + m.fleet;
    case MsgType::Rematch: return "REMATCH";
    case MsgType::Bye: return "BYE";
    }
    return "BYE";
}

bool parse(const std::string &line, Msg &m)
{
    if (line.empty() || line.size() > kMaxLine) return false;
    for (unsigned char c : line)
        if (c < 0x20 || c == 0x7F) return false;
    const std::vector<std::string> w = words(line);
    if (w.empty()) return false;
    m = Msg();
    const std::string &k = w[0];
    if (k == "HELLO") {
        if (w.size() < 3 || !number(w[1], 1, 9999, m.version)) return false;
        // The name is the rest of the line and may contain spaces.
        size_t p = line.find(w[1], 5) + w[1].size();
        const std::string raw = line.substr(p);
        m.name = cleanName(raw);
        if (raw.size() > kMaxName + 1) return false;
        m.type = MsgType::Hello;
        return true;
    }
    if (k == "RULES") {
        if (w.size() != 3 || !flag(w[1], m.rules.salvo) || !flag(w[2], m.rules.mayTouch)) return false;
        m.type = MsgType::Rules;
        return true;
    }
    if (k == "READY" || k == "REMATCH" || k == "BYE") {
        if (w.size() != 1) return false;
        m.type = k == "READY" ? MsgType::Ready : k == "REMATCH" ? MsgType::Rematch : MsgType::Bye;
        return true;
    }
    if (k == "FIRE") {
        if (w.size() != 3 || !number(w[1], 0, kSize - 1, m.x) || !number(w[2], 0, kSize - 1, m.y)) return false;
        m.type = MsgType::Fire;
        return true;
    }
    if (k == "RESULT") {
        if (w.size() < 4 || !number(w[1], 0, kSize - 1, m.x) || !number(w[2], 0, kSize - 1, m.y)) return false;
        m.type = MsgType::Result;
        if (w[3] == "miss" || w[3] == "hit") {
            if (w.size() != 4) return false;
            m.report.kind = w[3] == "miss" ? Shot::Miss : Shot::Hit;
            return true;
        }
        if (w[3] != "sunk" || w.size() != 8) return false;
        Ship &s = m.report.ship;
        if (!number(w[4], 0, kShipTypes - 1, s.type) || !number(w[5], 0, kSize - 1, s.x) ||
            !number(w[6], 0, kSize - 1, s.y) || (w[7] != "h" && w[7] != "v"))
            return false;
        s.horizontal = w[7] == "h";
        s.placed = true;
        s.hits = s.length();
        if (!s.inGrid() || !s.covers(m.x, m.y)) return false;
        m.report.kind = Shot::Sunk;
        return true;
    }
    if (k == "REVEAL") {
        if (w.size() != 1 + size_t(kShipTypes)) return false;
        for (size_t i = 1; i < w.size(); ++i) {
            const std::string &t = w[i];
            if (t.size() != 3 || t[0] < '0' || t[0] > '9' || t[1] < '0' || t[1] > '9' || (t[2] != 'h' && t[2] != 'v'))
                return false;
            if (i > 1) m.fleet += ' ';
            m.fleet += t;
        }
        m.type = MsgType::Reveal;
        return true;
    }
    return false;
}

} // namespace cksb::net
