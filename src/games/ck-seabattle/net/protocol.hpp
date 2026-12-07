// ck-seabattle: the lines two players exchange in a network game. One
// message per line, UTF-8, ended by '\n', at most kMaxLine bytes. Nothing
// from the other side is trusted: parse() checks every field.
#ifndef CK_SEABATTLE_NET_PROTOCOL_HPP
#define CK_SEABATTLE_NET_PROTOCOL_HPP

#include "../core/board.hpp"

#include <string>

namespace cksb::net {

constexpr int kVersion = 1;
constexpr int kDefaultPort = 24247; // TCP for the game, UDP for finding hosts
constexpr size_t kMaxLine = 256;
constexpr size_t kMaxName = 24; // bytes

enum class MsgType { Hello, Rules, Ready, Fire, Result, Reveal, Rematch, Bye };

struct Msg {
    MsgType type = MsgType::Bye;
    int version = kVersion; // Hello
    std::string name;       // Hello
    Rules rules;            // Rules
    int x = 0, y = 0;       // Fire, Result
    ShotReport report;      // Result
    std::string fleet;      // Reveal: Board::encode()
};

// The line without its '\n'.
std::string encode(const Msg &m);
// False when the line is not a well-formed message.
bool parse(const std::string &line, Msg &m);
// A player name that is safe to send and to show: printable, no line
// breaks, at most kMaxName bytes, never empty.
std::string cleanName(const std::string &raw);

} // namespace cksb::net

#endif
