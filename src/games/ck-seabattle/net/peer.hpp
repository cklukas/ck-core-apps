// ck-seabattle: the TCP connection between two players. Nothing here
// blocks: the owner watches the file descriptors (Xt input in the game,
// poll() in the tests) and calls in when one is ready.
#ifndef CK_SEABATTLE_NET_PEER_HPP
#define CK_SEABATTLE_NET_PEER_HPP

#include <string>
#include <vector>

namespace cksb::net {

class Peer {
public:
    Peer() = default;
    ~Peer() { close(); }
    Peer(const Peer &) = delete;
    Peer &operator=(const Peer &) = delete;

    // Host: listens on `port`, or on one of the next nine when it is taken
    // (port 0: any free one). IPv6 and IPv4 where the system allows both.
    bool listen(int port, std::string &error);
    // Host: takes the waiting connection and stops listening. Further
    // players are not served.
    bool accept();
    // Guest: starts connecting to "host", "host:port" or "[v6]:port".
    bool connect(const std::string &address, int defaultPort, std::string &error);

    int listenFd() const { return lfd_; } // readable: accept()
    int fd() const { return fd_; }
    int port() const { return port_; } // the port listened on
    bool connecting() const { return fd_ >= 0 && connecting_; }
    bool connected() const { return fd_ >= 0 && !connecting_; }
    bool wantWrite() const { return fd_ >= 0 && (connecting_ || !outbuf_.empty()); }
    const std::string &remote() const { return remote_; }

    // The socket is readable: appends complete lines. False when the
    // connection ended or the other side sent a line that is too long.
    bool onReadable(std::vector<std::string> &lines);
    // The socket is writable: finishes connecting, sends what is waiting.
    // False when the connection failed.
    bool onWritable();
    // Queues one line ('\n' is added) and sends as much as goes out now.
    void send(const std::string &line);
    void close();

private:
    bool flush();

    int lfd_ = -1, fd_ = -1, port_ = 0;
    bool connecting_ = false;
    std::string inbuf_, outbuf_, remote_;
};

// Splits "host", "host:port" and "[v6]:port". False for an empty host or a bad port.
bool splitAddress(const std::string &address, int defaultPort, std::string &host, int &port);

} // namespace cksb::net

#endif
