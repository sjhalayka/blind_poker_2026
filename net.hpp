// Tiny non-blocking TCP layer for Blind Poker multiplayer.
//
// Written against Winsock 2 (Windows). A thin POSIX shim in net.cpp lets the
// same code build on Linux/macOS for testing. No Winsock headers leak out of
// this file, so it can be included after GL/freeglut headers in any order.
//
// Wire format: every message is [u32 length][u8 type][payload], little-endian,
// where length counts the type byte plus the payload.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace net {

using Socket = std::uintptr_t;
constexpr Socket kInvalidSocket = ~(Socket)0;

constexpr uint16_t kDefaultPort = 27015;
constexpr uint32_t kMagic = 0x524B5042u;  // "BPKR"
constexpr uint16_t kProtocolVersion = 1;

enum MsgType : uint8_t {
    kMsgHello = 1,    // C->S  u32 magic, u16 version, u8 flags (bit 0 = spectate)
    kMsgWelcome = 2,  // S->C  u8 seat
    kMsgReject = 3,   // S->C  string reason
    kMsgState = 4,    // S->C  full game snapshot (see game_net.cpp)
    kMsgClick = 5,    // C->S  i8 slot (-1 = clicked outside every slot)
};

bool startup();   // WSAStartup(2.2)
void cleanup();   // WSACleanup

struct Message {
    uint8_t type = 0;
    std::vector<uint8_t> data;
};

// One connected TCP stream with buffered, non-blocking I/O.
class Connection {
public:
    explicit Connection(Socket s, std::string peer = std::string());
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    bool alive() const { return alive_; }
    const std::string& peer() const { return peer_; }

    // Queues one framed message and tries to send right away.
    void send(uint8_t type, const std::vector<uint8_t>& payload);
    // Sends what it can, receives what is waiting, appends complete messages.
    void pump(std::vector<Message>& out);
    void close();

private:
    void flush();
    Socket s_;
    std::string peer_;
    bool alive_ = true;
    std::vector<uint8_t> in_;
    std::vector<uint8_t> out_;
};

// Non-blocking listening socket.
class Listener {
public:
    ~Listener() { close(); }
    bool open(uint16_t port, std::string& err);
    // Returns kInvalidSocket when nobody is waiting. The accepted socket is
    // already non-blocking with TCP_NODELAY set.
    Socket accept(std::string& peer);
    void close();
    bool isOpen() const { return s_ != kInvalidSocket; }

private:
    Socket s_ = kInvalidSocket;
};

// Non-blocking connect that is polled once per frame, so the window keeps
// drawing (and the player can cancel) while it is in progress. Tries every
// address the host name resolves to, each for up to timeoutSeconds.
class Connector {
public:
    enum Status { kPending, kConnected, kFailed };
    ~Connector() { cancel(); }
    // Resolves the name (fast for an IP address) and starts the first attempt.
    bool start(const std::string& host, uint16_t port, float timeoutSeconds, std::string& err);
    // kConnected hands the socket (non-blocking, TCP_NODELAY) over in `out`.
    Status poll(Socket& out, std::string& err);
    void cancel();
    bool active() const { return list_ != nullptr; }

private:
    bool tryNext();
    void* list_ = nullptr;   // addrinfo* (kept opaque so no Winsock header leaks)
    void* next_ = nullptr;
    Socket s_ = kInvalidSocket;
    double deadline_ = 0.0;
    float timeout_ = 5.0f;
    std::string target_;
};

// Best guess at this computer's LAN address, the one others should type to
// join (the address of the interface with the default route). Sends nothing.
// Empty if there is no network.
std::string primaryLocalAddress();

// ---- little-endian serialisation helpers ----
class Writer {
public:
    std::vector<uint8_t> buf;
    void u8(uint8_t v) { buf.push_back(v); }
    void i8(int v) { buf.push_back((uint8_t)(int8_t)v); }
    void u16(uint16_t v) { u8((uint8_t)v); u8((uint8_t)(v >> 8)); }
    void u32(uint32_t v) { for (int i = 0; i < 4; ++i) u8((uint8_t)(v >> (8 * i))); }
    void f32(float f) { uint32_t v; std::memcpy(&v, &f, 4); u32(v); }
    void str(const std::string& s) {
        u16((uint16_t)s.size());
        buf.insert(buf.end(), s.begin(), s.end());
    }
};

class Reader {
public:
    Reader(const uint8_t* p, size_t n) : p_(p), n_(n) {}
    explicit Reader(const std::vector<uint8_t>& v) : p_(v.data()), n_(v.size()) {}
    bool ok() const { return ok_; }
    size_t remaining() const { return n_ - pos_; }
    uint8_t u8() {
        if (pos_ >= n_) { ok_ = false; return 0; }
        return p_[pos_++];
    }
    int i8() { return (int)(int8_t)u8(); }
    uint16_t u16() { uint16_t a = u8(); return (uint16_t)(a | (u8() << 8)); }
    uint32_t u32() {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= (uint32_t)u8() << (8 * i);
        return v;
    }
    float f32() { uint32_t v = u32(); float f; std::memcpy(&f, &v, 4); return f; }
    std::string str() {
        size_t len = u16();
        if (remaining() < len) { ok_ = false; return std::string(); }
        std::string s((const char*)p_ + pos_, len);
        pos_ += len;
        return s;
    }

private:
    const uint8_t* p_;
    size_t n_;
    size_t pos_ = 0;
    bool ok_ = true;
};

} // namespace net
