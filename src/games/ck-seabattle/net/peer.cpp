#include "peer.hpp"

#include "protocol.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

namespace cksb::net {

namespace {

void prepare(int fd)
{
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
}

#ifdef MSG_NOSIGNAL
const int kSendFlags = MSG_NOSIGNAL;
#else
const int kSendFlags = 0;
#endif

int listenOn(int family, int port)
{
    int fd = socket(family, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1, zero = 0;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    int rc;
    if (family == AF_INET6) {
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof zero); // IPv4 too
        sockaddr_in6 a{};
        a.sin6_family = AF_INET6;
        a.sin6_addr = in6addr_any;
        a.sin6_port = htons(uint16_t(port));
        rc = bind(fd, reinterpret_cast<sockaddr *>(&a), sizeof a);
    } else {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = htons(uint16_t(port));
        rc = bind(fd, reinterpret_cast<sockaddr *>(&a), sizeof a);
    }
    if (rc != 0 || ::listen(fd, 1) != 0) {
        ::close(fd);
        return -1;
    }
    prepare(fd);
    return fd;
}

int boundPort(int fd)
{
    sockaddr_storage ss{};
    socklen_t len = sizeof ss;
    if (getsockname(fd, reinterpret_cast<sockaddr *>(&ss), &len) != 0) return 0;
    if (ss.ss_family == AF_INET6) return ntohs(reinterpret_cast<sockaddr_in6 *>(&ss)->sin6_port);
    return ntohs(reinterpret_cast<sockaddr_in *>(&ss)->sin_port);
}

std::string nameOf(const sockaddr *sa, socklen_t len)
{
    char host[NI_MAXHOST] = "";
    if (getnameinfo(sa, len, host, sizeof host, nullptr, 0, NI_NUMERICHOST) != 0) return "?";
    std::string s = host;
    if (s.rfind("::ffff:", 0) == 0) s = s.substr(7); // an IPv4 guest on the IPv6 socket
    return s;
}

} // namespace

bool splitAddress(const std::string &address, int defaultPort, std::string &host, int &port)
{
    std::string a = address;
    while (!a.empty() && (a.back() == ' ' || a.back() == '\t')) a.pop_back();
    while (!a.empty() && (a.front() == ' ' || a.front() == '\t')) a.erase(0, 1);
    std::string portText;
    if (!a.empty() && a[0] == '[') {
        const size_t end = a.find(']');
        if (end == std::string::npos) return false;
        host = a.substr(1, end - 1);
        if (end + 1 < a.size()) {
            if (a[end + 1] != ':') return false;
            portText = a.substr(end + 2);
            if (portText.empty()) return false;
        }
    } else {
        const size_t colon = a.find(':');
        if (colon != std::string::npos && a.find(':', colon + 1) == std::string::npos) {
            host = a.substr(0, colon);
            portText = a.substr(colon + 1);
            if (portText.empty()) return false;
        } else {
            host = a; // a name, an IPv4 address or a bare IPv6 address
        }
    }
    if (host.empty() || host.size() > 255) return false;
    port = defaultPort;
    if (!portText.empty()) {
        if (portText.size() > 5) return false;
        int v = 0;
        for (char c : portText) {
            if (c < '0' || c > '9') return false;
            v = v * 10 + (c - '0');
        }
        if (v < 1 || v > 65535) return false;
        port = v;
    }
    return true;
}

bool Peer::listen(int port, std::string &error)
{
    close();
    const int tries = port == 0 ? 1 : 10;
    for (int i = 0; i < tries && lfd_ < 0; ++i) {
        if (port + i > 65535) break;
        lfd_ = listenOn(AF_INET6, port + i);
        if (lfd_ < 0) lfd_ = listenOn(AF_INET, port + i);
    }
    if (lfd_ < 0) {
        error = std::strerror(errno);
        return false;
    }
    port_ = boundPort(lfd_);
    return true;
}

bool Peer::accept()
{
    if (lfd_ < 0) return false;
    sockaddr_storage ss{};
    socklen_t len = sizeof ss;
    const int fd = ::accept(lfd_, reinterpret_cast<sockaddr *>(&ss), &len);
    if (fd < 0) return false;
    prepare(fd);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    remote_ = nameOf(reinterpret_cast<sockaddr *>(&ss), len);
    ::close(lfd_); // one opponent only
    lfd_ = -1;
    fd_ = fd;
    connecting_ = false;
    inbuf_.clear();
    outbuf_.clear();
    return true;
}

bool Peer::connect(const std::string &address, int defaultPort, std::string &error)
{
    close();
    std::string host;
    int port = 0;
    if (!splitAddress(address, defaultPort, host, port)) {
        error = "bad address";
        return false;
    }
    addrinfo hints{}, *list = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    const int rc = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &list);
    if (rc != 0 || !list) {
        error = gai_strerror(rc);
        return false;
    }
    // The first address that can be tried; a refusal shows in onWritable().
    for (addrinfo *ai = list; ai && fd_ < 0; ai = ai->ai_next) {
        const int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        prepare(fd);
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        if (::connect(fd, ai->ai_addr, ai->ai_addrlen) == 0 || errno == EINPROGRESS) {
            fd_ = fd;
            connecting_ = true;
            remote_ = nameOf(ai->ai_addr, ai->ai_addrlen);
        } else {
            error = std::strerror(errno);
            ::close(fd);
        }
    }
    freeaddrinfo(list);
    return fd_ >= 0;
}

bool Peer::onReadable(std::vector<std::string> &lines)
{
    if (fd_ < 0) return false;
    char buf[1024];
    for (;;) {
        const ssize_t n = recv(fd_, buf, sizeof buf, 0);
        if (n > 0) {
            inbuf_.append(buf, size_t(n));
            size_t nl;
            while ((nl = inbuf_.find('\n')) != std::string::npos) {
                std::string line = inbuf_.substr(0, nl);
                inbuf_.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.size() > kMaxLine) return false;
                lines.push_back(line);
            }
            if (inbuf_.size() > kMaxLine) return false; // no line end in sight
            if (lines.size() > 64) return true;         // let the owner work first
            continue;
        }
        if (n == 0) return false; // closed by the other side
        if (errno == EINTR) continue;
        return errno == EAGAIN || errno == EWOULDBLOCK;
    }
}

bool Peer::flush()
{
    while (!outbuf_.empty()) {
        const ssize_t n = ::send(fd_, outbuf_.data(), outbuf_.size(), kSendFlags);
        if (n > 0) {
            outbuf_.erase(0, size_t(n));
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
    }
    return true;
}

bool Peer::onWritable()
{
    if (fd_ < 0) return false;
    if (connecting_) {
        int err = 0;
        socklen_t len = sizeof err;
        if (getsockopt(fd_, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0) return false;
        connecting_ = false;
    }
    return flush();
}

void Peer::send(const std::string &line)
{
    if (fd_ < 0) return;
    outbuf_ += line;
    outbuf_ += '\n';
    if (!connecting_) flush(); // an error shows at the next read
}

void Peer::close()
{
    if (lfd_ >= 0) ::close(lfd_);
    if (fd_ >= 0) ::close(fd_);
    lfd_ = fd_ = -1;
    port_ = 0;
    connecting_ = false;
    inbuf_.clear();
    outbuf_.clear();
}

} // namespace cksb::net
