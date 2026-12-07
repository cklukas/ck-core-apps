#include "discovery.hpp"

#include "protocol.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cstring>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sstream>
#include <sys/socket.h>
#include <unistd.h>

namespace cksb::net {

namespace {

const char kQuestion[] = "CKSB? 1";

int udpSocket()
{
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
}

} // namespace

std::string beaconReply(int gamePort, const std::string &name, const Rules &rules)
{
    return "CKSB! 1 " + std::to_string(gamePort) + (rules.salvo ? " 1" : " 0") + (rules.mayTouch ? " 1 " : " 0 ") +
           cleanName(name);
}

bool parseBeaconReply(const std::string &text, HostInfo &info)
{
    if (text.size() > kMaxLine) return false;
    for (unsigned char c : text)
        if (c < 0x20 || c == 0x7F) return false;
    std::istringstream in(text);
    std::string tag, version, port, salvo, touch;
    if (!(in >> tag >> version >> port >> salvo >> touch) || tag != "CKSB!" || version != "1") return false;
    if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos) return false;
    const int p = std::atoi(port.c_str());
    if (p < 1 || p > 65535) return false;
    if ((salvo != "0" && salvo != "1") || (touch != "0" && touch != "1")) return false;
    std::string name;
    std::getline(in, name);
    if (name.size() > kMaxName + 1) return false;
    info.port = p;
    info.rules.salvo = salvo == "1";
    info.rules.mayTouch = touch == "1";
    info.name = cleanName(name);
    return true;
}

bool Beacon::answer(int udpPort, int gamePort, const std::string &name, const Rules &rules)
{
    close();
    fd_ = udpSocket();
    if (fd_ < 0) return false;
    int one = 1;
    // Several hosts on one machine can all hear the broadcast.
    setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#ifdef SO_REUSEPORT
    setsockopt(fd_, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(uint16_t(udpPort));
    if (bind(fd_, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0) {
        close();
        return false;
    }
    host_ = true;
    reply_ = beaconReply(gamePort, name, rules);
    return true;
}

bool Beacon::seek()
{
    close();
    fd_ = udpSocket();
    if (fd_ < 0) return false;
    int one = 1;
    setsockopt(fd_, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    host_ = false;
    return true;
}

void Beacon::ask(int udpPort)
{
    if (fd_ < 0 || host_) return;
    std::vector<in_addr_t> targets = {htonl(INADDR_LOOPBACK), htonl(INADDR_BROADCAST)};
    ifaddrs *list = nullptr;
    if (getifaddrs(&list) == 0) {
        for (ifaddrs *i = list; i; i = i->ifa_next) {
            if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
            if (!(i->ifa_flags & IFF_UP) || !(i->ifa_flags & IFF_BROADCAST) || !i->ifa_broadaddr) continue;
            const in_addr_t b = reinterpret_cast<sockaddr_in *>(i->ifa_broadaddr)->sin_addr.s_addr;
            if (std::find(targets.begin(), targets.end(), b) == targets.end()) targets.push_back(b);
        }
        freeifaddrs(list);
    }
    for (in_addr_t t : targets) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = t;
        a.sin_port = htons(uint16_t(udpPort));
        sendto(fd_, kQuestion, sizeof kQuestion - 1, 0, reinterpret_cast<sockaddr *>(&a), sizeof a);
    }
}

void Beacon::onReadable(std::vector<HostInfo> &found)
{
    if (fd_ < 0) return;
    for (int i = 0; i < 32; ++i) { // never loop for ever on a flood
        char buf[kMaxLine + 1];
        sockaddr_in from{};
        socklen_t len = sizeof from;
        const ssize_t n = recvfrom(fd_, buf, sizeof buf, 0, reinterpret_cast<sockaddr *>(&from), &len);
        if (n <= 0) return;
        const std::string text(buf, size_t(n));
        if (host_) {
            if (text == kQuestion)
                sendto(fd_, reply_.data(), reply_.size(), 0, reinterpret_cast<sockaddr *>(&from), len);
            continue;
        }
        HostInfo info;
        if (!parseBeaconReply(text, info)) continue;
        char addr[INET_ADDRSTRLEN] = "";
        if (!inet_ntop(AF_INET, &from.sin_addr, addr, sizeof addr)) continue;
        info.address = addr;
        // A host on this machine answers once through the loopback address
        // and once through the network; it is listed once.
        const bool local = info.address.rfind("127.", 0) == 0;
        bool known = false;
        for (const HostInfo &h : found) {
            const bool hLocal = h.address.rfind("127.", 0) == 0;
            if (h == info || (h.port == info.port && h.name == info.name && (local || hLocal))) known = true;
        }
        if (!known && found.size() < 32) found.push_back(info);
    }
}

void Beacon::close()
{
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    host_ = false;
}

} // namespace cksb::net
