// ck-seabattle: finding hosts on the local network without typing an
// address. A guest broadcasts a question on UDP; every waiting host answers
// with its game port, rules and player name.
//
//   guest -> broadcast:  CKSB? 1
//   host  -> guest:      CKSB! 1 <tcp-port> <salvo 0|1> <touch 0|1> <name>
#ifndef CK_SEABATTLE_NET_DISCOVERY_HPP
#define CK_SEABATTLE_NET_DISCOVERY_HPP

#include "../core/board.hpp"

#include <string>
#include <vector>

namespace cksb::net {

struct HostInfo {
    std::string name;    // the host's player name
    std::string address; // numeric, as seen by the guest
    int port = 0;        // TCP port of the game
    Rules rules;
    bool operator==(const HostInfo &o) const { return address == o.address && port == o.port; }
};

class Beacon {
public:
    Beacon() = default;
    ~Beacon() { close(); }
    Beacon(const Beacon &) = delete;
    Beacon &operator=(const Beacon &) = delete;

    // Host: answers questions arriving on `udpPort`.
    bool answer(int udpPort, int gamePort, const std::string &name, const Rules &rules);
    // Guest: opens a socket for asking.
    bool seek();
    // Guest: asks every reachable network (and this machine) once.
    void ask(int udpPort);
    int fd() const { return fd_; }
    // The socket is readable. A host answers questions; a guest adds hosts
    // it has not seen yet to `found`.
    void onReadable(std::vector<HostInfo> &found);
    void close();

private:
    int fd_ = -1;
    bool host_ = false;
    std::string reply_;
};

// The two datagrams, also used by the tests.
std::string beaconReply(int gamePort, const std::string &name, const Rules &rules);
bool parseBeaconReply(const std::string &text, HostInfo &info);

} // namespace cksb::net

#endif
