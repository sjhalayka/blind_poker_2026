// Winsock 2 implementation of net.hpp (with a small POSIX fallback so the
// code can also be built and tested on Linux/macOS).
#include "net.hpp"

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  ifdef _MSC_VER
#    pragma comment(lib, "Ws2_32.lib")
#  endif
using NativeSocket = SOCKET;
static int lastError() { return WSAGetLastError(); }
static bool wouldBlock(int e) { return e == WSAEWOULDBLOCK; }
static bool connectPending(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
static void closeNative(NativeSocket s) { closesocket(s); }
static bool setNonBlocking(NativeSocket s, bool on) {
    u_long mode = on ? 1 : 0;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
}
static const int kSendFlags = 0;
#else
#  include <arpa/inet.h>
#  include <cerrno>
#  include <fcntl.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <unistd.h>
using NativeSocket = int;
#  define INVALID_SOCKET (-1)
#  define SOCKET_ERROR (-1)
static int lastError() { return errno; }
static bool wouldBlock(int e) { return e == EWOULDBLOCK || e == EAGAIN; }
static bool connectPending(int e) { return e == EINPROGRESS; }
static void closeNative(NativeSocket s) { ::close(s); }
static bool setNonBlocking(NativeSocket s, bool on) {
    int fl = fcntl(s, F_GETFL, 0);
    if (fl < 0) return false;
    return fcntl(s, F_SETFL, on ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK)) == 0;
}
#  ifdef MSG_NOSIGNAL
static const int kSendFlags = MSG_NOSIGNAL;
#  else
static const int kSendFlags = 0;
#  endif
#endif

#include <algorithm>
#include <chrono>

namespace net {

namespace {

NativeSocket nat(Socket s) { return (NativeSocket)s; }
Socket wrap(NativeSocket s) { return s == (NativeSocket)INVALID_SOCKET ? kInvalidSocket : (Socket)s; }

void setNoDelay(NativeSocket s) {
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
}

constexpr uint32_t kMaxMessage = 1u << 20;     // sanity limit for one frame
constexpr size_t kMaxPendingOut = 4u << 20;    // drop peers that stop reading

std::string addrToString(const sockaddr* sa) {
    char host[NI_MAXHOST] = "?";
    char serv[NI_MAXSERV] = "?";
    socklen_t len = sa->sa_family == AF_INET6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in);
    getnameinfo(sa, len, host, sizeof(host), serv, sizeof(serv), NI_NUMERICHOST | NI_NUMERICSERV);
    return std::string(host) + ":" + serv;
}

} // namespace

bool startup() {
#ifdef _WIN32
    WSADATA wsa;
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
    return true;
#endif
}

void cleanup() {
#ifdef _WIN32
    WSACleanup();
#endif
}

// ---------------------------------------------------------------------------
// Connection
// ---------------------------------------------------------------------------
Connection::Connection(Socket s, std::string peer) : s_(s), peer_(std::move(peer)) {
    alive_ = s_ != kInvalidSocket;
}

Connection::~Connection() { close(); }

void Connection::close() {
    if (s_ != kInvalidSocket) closeNative(nat(s_));
    s_ = kInvalidSocket;
    alive_ = false;
}

void Connection::send(uint8_t type, const std::vector<uint8_t>& payload) {
    if (!alive_) return;
    const uint32_t len = (uint32_t)payload.size() + 1;
    for (int i = 0; i < 4; ++i) out_.push_back((uint8_t)(len >> (8 * i)));
    out_.push_back(type);
    out_.insert(out_.end(), payload.begin(), payload.end());
    if (out_.size() > kMaxPendingOut) { close(); return; }
    flush();
}

void Connection::flush() {
    size_t sent = 0;
    while (alive_ && sent < out_.size()) {
        int chunk = (int)std::min<size_t>(out_.size() - sent, 1 << 16);
        int n = ::send(nat(s_), (const char*)out_.data() + sent, chunk, kSendFlags);
        if (n > 0) { sent += (size_t)n; continue; }
        if (n == SOCKET_ERROR && wouldBlock(lastError())) break;
        close();
        return;
    }
    out_.erase(out_.begin(), out_.begin() + sent);
}

void Connection::pump(std::vector<Message>& out) {
    if (!alive_) return;
    flush();
    char buf[8192];
    while (alive_) {
        int n = ::recv(nat(s_), buf, sizeof(buf), 0);
        if (n > 0) { in_.insert(in_.end(), buf, buf + n); continue; }
        if (n == 0) { close(); break; }  // orderly shutdown by the peer
        if (wouldBlock(lastError())) break;
        close();
        break;
    }
    // Split complete frames even if the socket just closed.
    size_t pos = 0;
    while (in_.size() - pos >= 5) {
        uint32_t len = 0;
        for (int i = 0; i < 4; ++i) len |= (uint32_t)in_[pos + i] << (8 * i);
        if (len == 0 || len > kMaxMessage) { close(); in_.clear(); return; }
        if (in_.size() - pos - 4 < len) break;
        Message m;
        m.type = in_[pos + 4];
        m.data.assign(in_.begin() + pos + 5, in_.begin() + pos + 4 + len);
        out.push_back(std::move(m));
        pos += 4 + len;
    }
    in_.erase(in_.begin(), in_.begin() + pos);
}

// ---------------------------------------------------------------------------
// Listener
// ---------------------------------------------------------------------------
bool Listener::open(uint16_t port, std::string& err) {
    close();
    // Dual-stack IPv6 socket so both IPv4 and IPv6 clients can join; fall back
    // to plain IPv4 if IPv6 is unavailable.
    NativeSocket s = ::socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    bool v6 = s != (NativeSocket)INVALID_SOCKET;
    if (v6) {
        int off = 0;
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&off, sizeof(off));
    } else {
        s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == (NativeSocket)INVALID_SOCKET) { err = "socket() failed"; return false; }
    }
#ifndef _WIN32
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
#endif
    int rc;
    if (v6) {
        sockaddr_in6 a{};
        a.sin6_family = AF_INET6;
        a.sin6_addr = in6addr_any;
        a.sin6_port = htons(port);
        rc = ::bind(s, (const sockaddr*)&a, sizeof(a));
    } else {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = htons(port);
        rc = ::bind(s, (const sockaddr*)&a, sizeof(a));
    }
    if (rc == SOCKET_ERROR) {
        err = "bind() failed on port " + std::to_string(port) + " (error " + std::to_string(lastError()) +
              ") - is another game already hosting?";
        closeNative(s);
        return false;
    }
    if (::listen(s, 8) == SOCKET_ERROR || !setNonBlocking(s, true)) {
        err = "listen() failed (error " + std::to_string(lastError()) + ")";
        closeNative(s);
        return false;
    }
    s_ = wrap(s);
    return true;
}

Socket Listener::accept(std::string& peer) {
    if (s_ == kInvalidSocket) return kInvalidSocket;
    sockaddr_storage addr{};
    socklen_t len = sizeof(addr);
    NativeSocket c = ::accept(nat(s_), (sockaddr*)&addr, &len);
    if (c == (NativeSocket)INVALID_SOCKET) return kInvalidSocket;
    if (!setNonBlocking(c, true)) { closeNative(c); return kInvalidSocket; }
    setNoDelay(c);
    peer = addrToString((const sockaddr*)&addr);
    return wrap(c);
}

void Listener::close() {
    if (s_ != kInvalidSocket) closeNative(nat(s_));
    s_ = kInvalidSocket;
}

// ---------------------------------------------------------------------------
// Client connect (non-blocking)
// ---------------------------------------------------------------------------
namespace {
double monoSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

bool Connector::start(const std::string& host, uint16_t port, float timeoutSeconds, std::string& err) {
    cancel();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* res = nullptr;
    const std::string service = std::to_string(port);
    if (host.empty() || getaddrinfo(host.c_str(), service.c_str(), &hints, &res) != 0 || !res) {
        err = "Could not find a computer called '" + host + "'.";
        return false;
    }
    list_ = res;
    next_ = res;
    timeout_ = timeoutSeconds;
    target_ = host + ":" + service;
    if (!tryNext()) {
        err = "Could not connect to " + target_ + ".";
        cancel();
        return false;
    }
    return true;
}

// Starts a connect to the next resolved address; false when none are left.
bool Connector::tryNext() {
    if (s_ != kInvalidSocket) { closeNative(nat(s_)); s_ = kInvalidSocket; }
    while (next_) {
        addrinfo* ai = (addrinfo*)next_;
        next_ = ai->ai_next;
        NativeSocket s = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == (NativeSocket)INVALID_SOCKET) continue;
        if (!setNonBlocking(s, true)) { closeNative(s); continue; }
        int rc = ::connect(s, ai->ai_addr, (int)ai->ai_addrlen);
        if (rc == 0 || connectPending(lastError())) {
            s_ = wrap(s);
            deadline_ = monoSeconds() + timeout_;
            return true;
        }
        closeNative(s);
    }
    return false;
}

Connector::Status Connector::poll(Socket& out, std::string& err) {
    out = kInvalidSocket;
    if (!list_) { err = "Not connecting."; return kFailed; }
    for (;;) {
        if (s_ == kInvalidSocket) {
            err = "Could not connect to " + target_ + ". Check the address, and that the host is "
                  "hosting and allows the game through its firewall.";
            cancel();
            return kFailed;
        }
        NativeSocket s = nat(s_);
        fd_set wr, ex;
        FD_ZERO(&wr); FD_ZERO(&ex);
        FD_SET(s, &wr); FD_SET(s, &ex);
        timeval tv{0, 0};
        int n = select((int)s + 1, nullptr, &wr, &ex, &tv);
        if (n > 0) {
            int soerr = 0;
            socklen_t sl = sizeof(soerr);
            getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soerr, &sl);
            if (soerr == 0 && FD_ISSET(s, &wr) && !FD_ISSET(s, &ex)) {
                setNoDelay(s);
                out = s_;
                s_ = kInvalidSocket;  // ownership moves to the caller
                cancel();
                return kConnected;
            }
            tryNext();   // refused / unreachable: next address
            continue;
        }
        if (n < 0 || monoSeconds() > deadline_) { tryNext(); continue; }
        return kPending;
    }
}

void Connector::cancel() {
    if (s_ != kInvalidSocket) closeNative(nat(s_));
    s_ = kInvalidSocket;
    if (list_) freeaddrinfo((addrinfo*)list_);
    list_ = next_ = nullptr;
}

// "Connecting" a UDP socket sends no packets; it only makes the OS pick the
// outgoing interface, whose address getsockname() then reports.
std::string primaryLocalAddress() {
    NativeSocket s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == (NativeSocket)INVALID_SOCKET) return std::string();
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &to.sin_addr);
    std::string result;
    if (::connect(s, (const sockaddr*)&to, sizeof(to)) == 0) {
        sockaddr_in me{};
        socklen_t len = sizeof(me);
        char buf[INET_ADDRSTRLEN] = "";
        if (getsockname(s, (sockaddr*)&me, &len) == 0 && me.sin_addr.s_addr != 0 &&
            inet_ntop(AF_INET, &me.sin_addr, buf, sizeof(buf)))
            result = buf;
    }
    closeNative(s);
    return result;
}

} // namespace net
