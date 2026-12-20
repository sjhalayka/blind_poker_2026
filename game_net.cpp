// Multiplayer for Blind Poker over TCP (Winsock 2 on Windows).
//
// Model: the host is authoritative. It runs the unchanged rules/AI state
// machine; joiners send nothing but "I clicked slot N" and draw whatever the
// host's latest snapshot says.
//
//  * Seats: the host is 1P; joiners take 2P, 3P, 4P in order. Empty seats are
//    played by the computer. A seat becomes human at the next deal, and goes
//    back to the computer at once if its player disconnects.
//  * Hidden cards: snapshots use per-game shuffled card ids, and a card's face
//    is only sent once it has been turned up, so a joiner cannot read the
//    deck or anybody's face-down cards out of the network traffic.
//  * Timing: animation start times are sent in host-clock seconds; each joiner
//    keeps an estimate of the host/local clock offset and converts them, so
//    cards move in step on every screen.
//  * Window size: card positions are sent as slot numbers and arc heights in
//    card units, so every player can size their own window freely.
#include "game.hpp"

#include "GL/freeglut.h"

#include <iostream>

using std::cout;
using std::endl;

namespace {
constexpr float kHelloTimeout = 5.0f;     // seconds a new connection has to say HELLO
constexpr float kKeepAlive = 1.0f;        // resend the snapshot at least this often
const char* kTitleBase = "Blind Poker (Alpha)";


void sendReject(net::Connection& c, const std::string& reason) {
    net::Writer w;
    w.str(reason);
    c.send(net::kMsgReject, w.buf);
}
} // namespace

int Game::humanCount() const {
    int n = 0;
    for (int p = 0; p < kSeats; ++p)
        if (seatIsHuman(p)) n++;
    return n;
}

// ---------------------------------------------------------------------------
// Start / stop
// ---------------------------------------------------------------------------
bool Game::startHost(uint16_t port, std::string& err) {
    shutdownNet();
    resetTable();
    if (!net::startup()) { err = "Could not start Winsock (WSAStartup failed)."; return false; }
    netStarted_ = true;
    if (!listener_.open(port, err)) { shutdownNet(); return false; }
    mode_ = Mode::Host;
    port_ = port;
    localSeat_ = 0;
    seatTaken_[0] = true;
    state_ = kStateLobby;   // full deck on the table while waiting for players
    localAddress_ = net::primaryLocalAddress();
    computeLayout();
    setScreen(Screen::None);
    cout << "Hosting Blind Poker on TCP port " << port << "." << endl
         << "Other players join with:  --join "
         << (localAddress_.empty() ? std::string("<this computer's address>") : localAddress_)
         << (port != net::kDefaultPort ? " --port " + std::to_string(port) : std::string()) << endl
         << "Empty seats are played by the computer. Click the table to deal." << endl;
    return true;
}

bool Game::startClient(const std::string& host, uint16_t port, bool spectate, std::string& err) {
    shutdownNet();
    resetTable();
    if (!net::startup()) { err = "Could not start Winsock (WSAStartup failed)."; return false; }
    netStarted_ = true;
    if (!connector_.start(host, port, 5.0f, err)) { shutdownNet(); return false; }
    mode_ = Mode::Client;
    spectate_ = spectate;
    connecting_ = true;
    joinTarget_ = host + ":" + std::to_string(port);
    port_ = port;
    cout << "Connecting to " << joinTarget_ << "..." << endl;
    return true;
}

void Game::shutdownNet() {
    peers_.clear();
    listener_.close();
    connector_.cancel();
    connecting_ = false;
    server_.reset();
    if (netStarted_) net::cleanup();
    netStarted_ = false;
}

// ---------------------------------------------------------------------------
// Host side
// ---------------------------------------------------------------------------
void Game::hostPollNetwork(float now) {
    // New connections.
    for (;;) {
        std::string peerName;
        net::Socket s = listener_.accept(peerName);
        if (s == net::kInvalidSocket) break;
        Peer p;
        p.conn.reset(new net::Connection(s, peerName));
        p.joinedAt = now;
        peers_.push_back(std::move(p));
    }

    for (Peer& p : peers_) {
        std::vector<net::Message> msgs;
        p.conn->pump(msgs);
        for (const net::Message& m : msgs) {
            if (!p.conn->alive()) break;
            net::Reader r(m.data);
            if (p.seat < 0) {
                if (m.type != net::kMsgHello) { p.conn->close(); break; }
                const uint32_t magic = r.u32();
                const uint16_t version = r.u16();
                const uint8_t flags = r.u8();
                if (!r.ok() || magic != net::kMagic) { p.conn->close(); break; }
                if (version != net::kProtocolVersion) {
                    sendReject(*p.conn, "Version mismatch: host speaks protocol " +
                                            std::to_string(net::kProtocolVersion));
                    p.conn->close();
                    break;
                }
                int seat = -1;
                for (int k = 1; k < kSeats; ++k)
                    if (!seatTaken_[k]) { seat = k; break; }
                if (seat < 0) {
                    sendReject(*p.conn, "The game is full (4 players).");
                    p.conn->close();
                    break;
                }
                p.seat = seat;
                p.spectate = (flags & 1) != 0;
                seatTaken_[seat] = true;
                seatHuman_[seat] = !p.spectate;
                net::Writer w;
                w.u8((uint8_t)seat);
                p.conn->send(net::kMsgWelcome, w.buf);
                lastSnapshot_.clear();  // make sure the newcomer gets a snapshot now
                cout << "Player " << (seat + 1) << " joined from " << p.conn->peer()
                     << (p.spectate ? " (watching; the computer plays this seat)" : "");
                if (!p.spectate && state_ >= 0 && state_ <= 4)
                    cout << " - takes over from the computer at the next deal";
                cout << endl;
            } else if (m.type == net::kMsgClick) {
                const int slot = r.i8();
                if (r.ok() && slot >= -1 && slot < 27) clicks_.push_back(Click{p.seat, slot});
            }
        }
        if (p.seat < 0 && p.conn->alive() && now - p.joinedAt > kHelloTimeout) p.conn->close();
    }

    // Drop dead connections and give their seats back to the computer.
    for (size_t i = 0; i < peers_.size();) {
        Peer& p = peers_[i];
        if (p.conn->alive()) { ++i; continue; }
        if (p.seat >= 0) {
            const int seat = p.seat;
            seatTaken_[seat] = false;
            seatHuman_[seat] = false;
            cout << "Player " << (seat + 1) << " left";
            if (state_ >= 0 && state_ <= 4 && playerType_[seat] == 0) {
                // Safe at any point of a turn: the AI branch of every state
                // picks up from where the human left off.
                playerType_[seat] = 1;
                cout << " - the computer takes over";
            }
            cout << endl;
            lastSnapshot_.clear();
        }
        peers_.erase(peers_.begin() + (long)i);
    }
}

// Snapshot body (everything except the leading host timestamp).
std::vector<uint8_t> Game::buildSnapshot() const {
    net::Writer w;
    auto id = [&](int c) { return c < 0 ? -1 : perm_[c]; };

    w.u8((uint8_t)state_);
    w.i8(current_);
    w.u8((uint8_t)numPlayers_);
    w.u8((uint8_t)round_);
    w.i8(discardChoice_);
    w.i8(deckChoice_);
    uint8_t taken = 0, human = 0;
    for (int p = 0; p < kMaxPlayers; ++p) {
        w.u8((uint8_t)playerType_[p]);
        if (seatTaken_[p]) taken |= (uint8_t)(1 << p);
        if (seatIsHuman(p)) human |= (uint8_t)(1 << p);
    }
    w.u8(taken);
    w.u8(human);

    w.u8((uint8_t)deckCount_);
    for (int i = 1; i <= deckCount_; ++i) w.i8(id(deck_[i]));
    w.u8((uint8_t)discardCount_);
    for (int i = 0; i < discardCount_; ++i) w.i8(id(discard_[i]));
    for (int s = 0; s < 25; ++s) w.i8(id(hand_[s]));
    for (int s = 0; s < 25; ++s) w.u8((uint8_t)faceDown_[s]);

    // Animations in wire-id order. A card's face goes out only once it is (or
    // is turning) face up: every face-up move in the game has rotStart or
    // rotEnd at 180, and nothing is ever turned back down.
    int real[52];
    for (int c = 0; c < 52; ++c) real[perm_[c]] = c;
    const float S = scale_ > 0.0f ? scale_ : 1.0f;
    for (int k = 0; k < 52; ++k) {
        const int c = real[k];
        const CardAnim& a = cards_[c];
        const bool faceUp = a.rotStart > 90.0f || a.rotEnd > 90.0f;
        w.i8(faceUp ? c : -1);
        w.i8(a.fromSlot);
        w.i8(a.toSlot);
        w.f32(a.wobble / S);  // in card units: each window has its own scale
        w.f32(a.rotStart);
        w.f32(a.rotEnd);
        w.f32(a.start);
        w.f32(a.duration);
    }
    for (int p = 0; p < kMaxPlayers; ++p) {
        w.i8(results_[p].rank);
        w.i8(results_[p].place);
        w.i8(results_[p].value1);
        w.i8(results_[p].value2);
    }
    return w.buf;
}

void Game::hostBroadcast(bool force) {
    bool anyone = false;
    for (const Peer& p : peers_)
        if (p.seat >= 0 && p.conn->alive()) anyone = true;
    if (!anyone) return;

    const float now = nowSeconds();
    std::vector<uint8_t> snap = buildSnapshot();
    if (!force && snap == lastSnapshot_ && now - lastBroadcast_ < kKeepAlive) return;
    lastSnapshot_ = snap;
    lastBroadcast_ = now;

    net::Writer w;
    w.f32(now);
    w.buf.insert(w.buf.end(), snap.begin(), snap.end());
    for (Peer& p : peers_)
        if (p.seat >= 0 && p.conn->alive()) p.conn->send(net::kMsgState, w.buf);
}

// ---------------------------------------------------------------------------
// Joiner side
// ---------------------------------------------------------------------------
bool Game::applySnapshot(const std::vector<uint8_t>& data, float now) {
    net::Reader r(data);
    const float hostNow = r.f32();

    // Parse into locals first and validate, so a bad packet changes nothing.
    const int state = r.u8(), current = r.i8(), numPlayers = r.u8(), round = r.u8();
    const int discardChoice = r.i8(), deckChoice = r.i8();
    int types[kMaxPlayers];
    for (int p = 0; p < kMaxPlayers; ++p) types[p] = r.u8();
    const uint8_t taken = r.u8();
    r.u8();  // human mask (informational)
    const int deckCount = r.u8();
    if (!r.ok() || deckCount > 52 || current < 0 || current >= kSeats || numPlayers != kSeats) return false;
    int deck[53] = {-1};
    for (int i = 1; i <= deckCount; ++i) deck[i] = r.i8();
    const int discardCount = r.u8();
    if (!r.ok() || discardCount > 52) return false;
    int discard[52];
    for (int i = 0; i < discardCount; ++i) discard[i] = r.i8();
    int hand[25], faceDown[25];
    for (int s = 0; s < 25; ++s) hand[s] = r.i8();
    for (int s = 0; s < 25; ++s) faceDown[s] = r.u8() ? 1 : 0;
    struct WireAnim { int face, from, to; float wob, rs, re, start, dur; } anim[52];
    for (int k = 0; k < 52; ++k) {
        WireAnim& a = anim[k];
        a.face = r.i8(); a.from = r.i8(); a.to = r.i8();
        a.wob = r.f32(); a.rs = r.f32(); a.re = r.f32(); a.start = r.f32(); a.dur = r.f32();
        if (a.face < -1 || a.face > 51 || a.from < 0 || a.from > 26 || a.to < 0 || a.to > 26) return false;
    }
    int res[kMaxPlayers][4];
    for (int p = 0; p < kMaxPlayers; ++p)
        for (int k = 0; k < 4; ++k) res[p][k] = r.i8();
    if (!r.ok()) return false;
    auto badId = [](int c) { return c < -1 || c > 51; };
    for (int i = 1; i <= deckCount; ++i) if (badId(deck[i])) return false;
    for (int i = 0; i < discardCount; ++i) if (badId(discard[i])) return false;
    for (int s = 0; s < 25; ++s) if (badId(hand[s])) return false;

    // Clock offset: hostNow - now = true offset - network delay. The largest
    // sample seen is the one with the least delay, so keep the maximum.
    const float sample = hostNow - now;
    if (!haveClockOffset_ || sample > clockOffset_) clockOffset_ = sample;
    haveClockOffset_ = true;

    state_ = state; current_ = current; numPlayers_ = numPlayers; round_ = round;
    discardChoice_ = discardChoice; deckChoice_ = deckChoice;
    for (int p = 0; p < kMaxPlayers; ++p) {
        playerType_[p] = types[p] ? 1 : 0;
        seatTaken_[p] = (taken >> p) & 1;
    }
    deckCount_ = deckCount;
    for (int i = 0; i <= 52; ++i) deck_[i] = i <= deckCount ? deck[i] : -1;
    deck_[0] = -1;
    discardCount_ = discardCount;
    for (int i = 0; i < 52; ++i) discard_[i] = i < discardCount ? discard[i] : -1;
    for (int s = 0; s < 25; ++s) { hand_[s] = hand[s]; faceDown_[s] = faceDown[s]; }
    for (int k = 0; k < 52; ++k) {
        const WireAnim& w = anim[k];
        CardAnim& a = cards_[k];
        faceCard_[k] = w.face;
        a.fromSlot = w.from;
        a.toSlot = w.to;
        a.wobble = w.wob * scale_;
        a.rotStart = w.rs;
        a.rotEnd = w.re;
        a.start = w.start - clockOffset_;
        a.duration = w.dur;
        a.done = a.start + a.duration < now ? 1 : 0;
    }
    for (int p = 0; p < kMaxPlayers; ++p) {
        results_[p].rank = res[p][0];
        results_[p].place = res[p][1];
        results_[p].value1 = res[p][2];
        results_[p].value2 = res[p][3];
        results_[p].player = p;
    }
    return true;
}

void Game::clientPollNetwork(float now) {
    // Joining from the menu (or --join): fall back to the Join screen with the
    // reason if it does not work out.
    auto failJoin = [&](const std::string& why) {
        cout << why << endl;
        leaveGame();
        setScreen(Screen::Join);
        menuMessage_ = why;
        menuMessageIsError_ = true;
    };

    if (connecting_) {
        net::Socket s;
        std::string err;
        switch (connector_.poll(s, err)) {
        case net::Connector::kPending:
            return;
        case net::Connector::kFailed:
            failJoin(err);
            return;
        case net::Connector::kConnected: {
            connecting_ = false;
            server_.reset(new net::Connection(s, joinTarget_));
            net::Writer w;
            w.u32(net::kMagic);
            w.u16(net::kProtocolVersion);
            w.u8(spectate_ ? 1 : 0);
            server_->send(net::kMsgHello, w.buf);
            cout << "Connected to " << joinTarget_ << ", waiting for a seat..." << endl;
            break;
        }
        }
    }
    if (!server_) return;

    std::vector<net::Message> msgs;
    server_->pump(msgs);
    for (const net::Message& m : msgs) {
        net::Reader r(m.data);
        switch (m.type) {
        case net::kMsgWelcome: {
            const int seat = r.u8();
            if (!r.ok() || seat >= kSeats) break;
            localSeat_ = seat;
            welcomed_ = true;
            computeLayout();  // put our own seat in the bottom row
            if (screen_ == Screen::Join) setScreen(Screen::None);
            saveSettings();   // remember the address that worked
            cout << "You are player " << (seat + 1) << "P"
                 << (spectate_ ? " (watching; the computer plays your seat)" : "") << endl;
            break;
        }
        case net::kMsgReject: {
            const std::string why = r.str();
            failJoin("The host turned you away: " + why);
            return;
        }
        case net::kMsgState: {
            if (!welcomed_) break;
            if (!applySnapshot(m.data, now)) {
                cout << "Ignoring a malformed snapshot from the host" << endl;
                break;
            }
            // A little console commentary, since the game log lives on the host.
            if (state_ == 5 && lastSeenState_ != 5) printStandings();
            if (state_ == 1 && (lastSeenState_ != 1 || lastSeenTurn_ != current_) &&
                current_ == localSeat_ && playerType_[current_] == 0)
                cout << "Your turn: click the discard pile or the deck." << endl;
            lastSeenState_ = state_;
            lastSeenTurn_ = current_;
            break;
        }
        default:
            break;
        }
    }
    if (!server_->alive() && !lostConnection_) {
        if (!welcomed_) {
            failJoin("The host closed the connection before giving you a seat.");
            return;
        }
        lostConnection_ = true;
        cout << "Lost the connection to the host." << endl;
        setScreen(Screen::Pause);
        menuMessage_ = "Lost the connection to the host.";
        menuMessageIsError_ = true;
    }
}

// ---------------------------------------------------------------------------
// Window title doubles as a status line in network games.
// ---------------------------------------------------------------------------
// What is going on, in a few words. Shown in the window title and in the
// status bar along the bottom of the window. Empty for a local game.
std::string Game::statusText() const {
    auto turnText = [&]() -> std::string {
        if (state_ < 1 || state_ > 3) return std::string();
        // Clicks only count once every card has stopped moving (as in the
        // original), so only say "your turn" from then on, like the highlight.
        bool settled = true;
        for (int i = 0; i < 52; ++i)
            if (cards_[i].done == 0) settled = false;
        if (current_ == localSeat_ && playerType_[current_] == 0)
            return settled ? "your turn" : "your turn next";
        return std::to_string(current_ + 1) + "P's turn" + (playerType_[current_] == 1 ? " (computer)" : "");
    };
    std::string t;
    if (mode_ == Mode::Host) {
        int joined = 1;
        for (int p = 1; p < kSeats; ++p) if (seatTaken_[p]) joined++;
        t = "Hosting - " + std::to_string(joined) + "/4 connected";
        if (state_ == kStateLobby) t += " - click to deal";
        else if (state_ == 5) t += " - click for a new deal";
        else if (!turnText().empty()) t += " - " + turnText();
    } else if (mode_ == Mode::Client) {
        if (!welcomed_) {
            t = connecting_ ? "Connecting to " + joinTarget_ + "..." : "Waiting for a seat...";
        } else {
            t = "You are " + std::to_string(localSeat_ + 1) + "P";
            if (lostConnection_) t += " - disconnected from the host";
            else if (state_ == kStateLobby) t += " - waiting for the host to deal";
            else if (state_ == 5) t += " - click for a new deal";
            else {
                if (!turnText().empty()) t += " - " + turnText();
                if (!spectate_ && playerType_[localSeat_] == 1) t += " - the computer plays for you until the next deal";
            }
        }
    }
    return t;
}

void Game::updateTitle() {
    if (mode_ == Mode::Local) return;
    const std::string t = std::string(kTitleBase) + " - " + statusText();
    if (t != title_) {
        title_ = t;
        glutSetWindowTitle(t.c_str());
    }
}
