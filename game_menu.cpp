// In-window menu for Blind Poker: main menu, host / join screens, in-game
// menu (Esc), the host's lobby panel and a status bar.
//
// GLUT's own pop-up menus can't be used: freeglut draws them with the legacy
// fixed-function pipeline, which a 4.3 core-profile context doesn't have, and
// they can't take typed text such as an IP address. So the menu is drawn
// here with the game's Renderer and a font atlas (font_texture.tga).
//
// It is built "immediate mode": buildMenu() lays out the current screen from
// scratch, and both drawing and mouse/keyboard handling use that layout, so
// they always agree with each other and with the window size.
#include "game.hpp"

#include "GL/freeglut.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>

#include "font_metrics.hpp"

using std::cout;
using std::endl;

namespace {

// Colours, picked to sit with the table: felt green, the gold frame.
constexpr float kGold[3] = {1.0f, 0.917647f, 0.517647f};
constexpr float kGoldDark[3] = {1.0f, 0.713726f, 0.337255f};
constexpr float kPanel[4] = {0.07f, 0.15f, 0.03f, 0.94f};
constexpr float kButton[3] = {0.24f, 0.40f, 0.12f};
constexpr float kError[3] = {1.0f, 0.45f, 0.40f};
constexpr float kInfo[3] = {0.80f, 0.92f, 0.75f};
constexpr float kMuted[3] = {0.66f, 0.76f, 0.62f};
const char* kSettingsFile = "blindpoker.cfg";

bool parsePort(const std::string& s, uint16_t& out) {
    if (s.empty() || s.size() > 5) return false;
    long v = std::strtol(s.c_str(), nullptr, 10);
    if (v < 1 || v > 65535) return false;
    out = (uint16_t)v;
    return true;
}

// Characters allowed in a host name / IPv4 / IPv6 address field.
bool addressChar(unsigned char c) {
    return std::isalnum(c) || c == '.' || c == '-' || c == ':' || c == '_' || c == '%' || c == '[' || c == ']';
}

std::string clipboardText() {
#ifdef _WIN32
    std::string out;
    if (!OpenClipboard(nullptr)) return out;
    if (HANDLE h = GetClipboardData(CF_TEXT)) {
        if (const char* p = (const char*)GlobalLock(h)) {
            out = p;
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
#else
    return std::string();
#endif
}

} // namespace

// ---------------------------------------------------------------------------
// Starting and leaving games
// ---------------------------------------------------------------------------

// Back to an empty table with the full deck, as before the first deal.
void Game::resetTable() {
    initTables();
    for (int i = 0; i < 52; ++i) { perm_[i] = i; faceCard_[i] = -1; }
    for (int i = 0; i < 25; ++i) faceDown_[i] = 0;
    deckCount_ = 52;
    for (int i = 0; i < 52; ++i) deck_[i + 1] = i;
    discardCount_ = 0;
    numPlayers_ = 4;
    current_ = 0;
    lastLoser_ = 6;
    round_ = turnInRound_ = 0;
    state_ = kStateIdle;
    discardChoice_ = deckChoice_ = targetSlot_ = cachedRank_ = -1;
    aiThinking_ = 0;
    clicks_.clear();
    for (int p = 0; p < kMaxPlayers; ++p) {
        seatHuman_[p] = seatTaken_[p] = false;
        playerType_[p] = p == 0 ? 0 : 1;
    }
    localSeat_ = 0;
    welcomed_ = spectate_ = lostConnection_ = haveClockOffset_ = false;
    clockOffset_ = 0.0f;
    lastSeenState_ = lastSeenTurn_ = -1;
    lastSnapshot_.clear();
    computeLayout();
}

void Game::leaveGame() {
    shutdownNet();
    mode_ = Mode::Local;
    resetTable();
    title_.clear();
    glutSetWindowTitle(kWindowTitle);
}

void Game::openMainMenu() {
    leaveGame();
    setScreen(Screen::Main);
}

void Game::startLocalGame() {
    leaveGame();
    state_ = 0;   // deal right away, as the original did at start-up
    setScreen(Screen::None);
}

void Game::setScreen(Screen s) {
    screen_ = s;
    menuMessage_.clear();
    menuMessageIsError_ = false;
    // Focus the first text field, or else the first button.
    focus_ = 0;
    MenuLayout m;
    buildMenu(m);
    for (size_t i = 0; i < m.widgets.size(); ++i)
        if (m.widgets[i].kind == Widget::Field) { focus_ = (int)i; break; }
}

void Game::activate(MenuAction a) {
    switch (a) {
    case kActPlayLocal:
        allAi_ = false;
        startLocalGame();
        break;
    case kActOpenHost: setScreen(Screen::Host); break;
    case kActOpenJoin: setScreen(Screen::Join); break;
    case kActQuit: glutLeaveMainLoop(); break;
    case kActStartHost: {
        uint16_t port;
        if (!parsePort(hostPort_, port)) {
            menuMessage_ = "Enter a port number from 1 to 65535.";
            menuMessageIsError_ = true;
            break;
        }
        allAi_ = hostWatch_;
        std::string err;
        if (startHost(port, err)) {
            saveSettings();
        } else {
            mode_ = Mode::Local;
            menuMessage_ = err;
            menuMessageIsError_ = true;
        }
        break;
    }
    case kActJoin: {
        uint16_t port;
        if (joinAddress_.empty()) {
            menuMessage_ = "Type the address of the computer that is hosting.";
            menuMessageIsError_ = true;
            break;
        }
        if (!parsePort(joinPort_, port)) {
            menuMessage_ = "Enter a port number from 1 to 65535.";
            menuMessageIsError_ = true;
            break;
        }
        std::string err;
        if (startClient(joinAddress_, port, joinSpectate_, err)) {
            menuMessage_ = "Connecting to " + joinAddress_ + "...";
            menuMessageIsError_ = false;
        } else {
            mode_ = Mode::Local;
            menuMessage_ = err;
            menuMessageIsError_ = true;
        }
        break;
    }
    case kActCancelJoin:
        leaveGame();
        setScreen(Screen::Join);
        break;
    case kActBack:
        if (mode_ != Mode::Local) leaveGame();   // e.g. still connecting
        setScreen(Screen::Main);
        break;
    case kActResume: setScreen(Screen::None); break;
    case kActLeave:
        leaveGame();
        setScreen(Screen::Main);
        break;
    default: break;
    }
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
float Game::uiScale() const {
    float k = std::min(winW_ / 554.0f, winH_ / 704.0f);
    return std::max(0.55f, std::min(k, 2.5f));
}

float Game::textWidth(const std::string& s, float size) {
    float w = 0.0f;
    for (unsigned char c : s) {
        int idx = (c >= 32 && c < 127) ? c - 32 : '?' - 32;
        w += font::kAdvance10[idx] / 10.0f;
    }
    return w * size / font::kSize;
}

namespace {
// Breaks text into lines no wider than maxW.
std::vector<std::string> wrapText(const std::string& text, float size, float maxW,
                                  float (*width)(const std::string&, float)) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    std::string word, line;
    while (in >> word) {
        std::string tryLine = line.empty() ? word : line + " " + word;
        if (!line.empty() && width(tryLine, size) > maxW) {
            lines.push_back(line);
            line = word;
        } else {
            line = tryLine;
        }
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}
} // namespace

void Game::buildMenu(MenuLayout& m) {
    m = MenuLayout();
    if (screen_ == Screen::None) return;
    const float k = uiScale();
    const float W = (float)winW_, H = (float)winH_;
    const float pw = std::min(W - 20.0f * k, 440.0f * k);
    const float px = (W - pw) * 0.5f;
    const float inner = pw - 56.0f * k;   // content width
    const float bx = px + 28.0f * k;
    const float bh = 42.0f * k, gap = 10.0f * k;
    const float body = 17.0f * k, small = 14.5f * k;
    float y = 24.0f * k;  // cursor, relative to the panel top

    auto text = [&](const std::string& s, float size, const float* c, int align) {
        y += size * 1.05f;
        const float x = align == 1 ? W * 0.5f : bx;
        m.texts.push_back({s, x, y, size, c[0], c[1], c[2], 1.0f, align});
        y += size * 0.38f;
    };
    auto para = [&](const std::string& s, float size, const float* c) {
        for (const std::string& l : wrapText(s, size, inner, &Game::textWidth)) text(l, size, c, 1);
    };
    auto title = [&](const std::string& s, float size) {
        text(s, size, kGold, 1);
        y += 10.0f * k;
    };
    auto button = [&](const std::string& label, MenuAction a, bool primary) {
        Widget w;
        w.kind = Widget::Button;
        w.action = a;
        w.label = label;
        w.primary = primary;
        w.x = bx; w.y = y; w.w = inner; w.h = bh;
        m.widgets.push_back(w);
        y += bh + gap;
    };
    auto field = [&](const std::string& label, std::string* s, size_t maxLen, bool digits) {
        text(label, small, kMuted, 0);
        y += 2.0f * k;
        Widget w;
        w.kind = Widget::Field;
        w.text = s;
        w.maxLen = maxLen;
        w.digitsOnly = digits;
        w.label = label;
        w.x = bx; w.y = y; w.w = inner; w.h = bh;
        m.widgets.push_back(w);
        y += bh + gap;
    };
    auto toggle = [&](const std::string& label, bool* flag) {
        Widget w;
        w.kind = Widget::Toggle;
        w.flag = flag;
        w.label = label;
        w.x = bx; w.y = y; w.w = inner; w.h = bh * 0.8f;
        m.widgets.push_back(w);
        y += w.h + gap;
    };
    auto message = [&]() {
        if (menuMessage_.empty()) return;
        para(menuMessage_, small, menuMessageIsError_ ? kError : kInfo);
        y += 6.0f * k;
    };

    switch (screen_) {
    case Screen::Main:
        title("BLIND POKER", 40.0f * k);
        para("Five cards each, all face down. Turn them up one by one and make the best hand.",
             small, kMuted);
        y += 8.0f * k;
        message();
        button("Play against the computer", kActPlayLocal, true);
        button("Host a network game", kActOpenHost, false);
        button("Join a network game", kActOpenJoin, false);
        button("Quit", kActQuit, false);
        break;

    case Screen::Host:
        title("Host a network game", 27.0f * k);
        para("Up to three others can join you over the network. Seats nobody takes are "
             "played by the computer.", small, kMuted);
        y += 6.0f * k;
        field("Port", &hostPort_, 5, true);
        toggle("Just watch (the computer plays 1P)", &hostWatch_);
        y += 4.0f * k;
        message();
        button("Start hosting", kActStartHost, true);
        button("Back", kActBack, false);
        break;

    case Screen::Join:
        title("Join a network game", 27.0f * k);
        field("Host's address (IP or computer name)", &joinAddress_, 63, false);
        field("Port", &joinPort_, 5, true);
        toggle("Just watch (the computer plays my seat)", &joinSpectate_);
        y += 4.0f * k;
        message();
        if (mode_ == Mode::Client) button("Cancel", kActCancelJoin, false);
        else button("Join", kActJoin, true);
        button("Back", kActBack, false);
        break;

    case Screen::Pause: {
        if (mode_ == Mode::Host) {
            title("Hosting", 27.0f * k);
            std::string where = localAddress_.empty() ? "this computer's address" : localAddress_;
            if (port_ != net::kDefaultPort) where += "  port " + std::to_string(port_);
            text("Others join at", small, kMuted, 1);
            text(where, body * 1.15f, kGold, 1);
            int joined = 1;
            for (int p = 1; p < kSeats; ++p) if (seatTaken_[p]) joined++;
            text(std::to_string(joined) + " of 4 seats taken", small, kMuted, 1);
        } else if (mode_ == Mode::Client) {
            title("Network game", 27.0f * k);
            text("You are " + std::to_string(localSeat_ + 1) + "P at " + joinTarget_, small, kMuted, 1);
        } else {
            title("Blind Poker", 27.0f * k);
        }
        y += 8.0f * k;
        message();
        if (!lostConnection_) button("Resume", kActResume, true);
        button(mode_ == Mode::Host ? "Stop hosting" : mode_ == Mode::Client ? "Leave game" : "Main menu",
               kActLeave, lostConnection_);
        button("Quit", kActQuit, false);
        break;
    }
    default: break;
    }

    y += 14.0f * k;
    m.pw = pw;
    m.ph = y;
    m.px = px;
    m.py = std::max(4.0f * k, (H - y) * 0.5f);
    for (Widget& w : m.widgets) w.y += m.py;
    for (MenuText& t : m.texts) t.y += m.py;
}

// The host's "waiting for players" card, shown over the empty table.
void Game::buildLobbyPanel(MenuLayout& m) const {
    m = MenuLayout();
    const float k = uiScale();
    const float W = (float)winW_, H = (float)winH_;
    const float pw = std::min(W - 40.0f * k, 360.0f * k);
    float y = 18.0f * k;
    auto text = [&](const std::string& s, float size, const float* c) {
        y += size * 1.05f;
        m.texts.push_back({s, W * 0.5f, y, size, c[0], c[1], c[2], 1.0f, 1});
        y += size * 0.42f;
    };
    if (mode_ == Mode::Host) {
        text("Waiting for players", 24.0f * k, kGold);
        y += 6.0f * k;
        text("Others choose Join and type", 14.5f * k, kMuted);
        text(localAddress_.empty() ? "this computer's address" : localAddress_, 25.0f * k, kGold);
        if (port_ != net::kDefaultPort) text("port " + std::to_string(port_), 16.0f * k, kGold);
        y += 8.0f * k;
        for (int p = 0; p < kSeats; ++p) {
            std::string who;
            if (p == 0) who = allAi_ ? "Computer (you are watching)" : "You";
            else if (seatHuman_[p]) who = "Player joined";
            else if (seatTaken_[p]) who = "Computer (player watching)";
            else who = "Computer";
            text(std::to_string(p + 1) + "P   " + who, 15.0f * k, seatTaken_[p] ? kInfo : kMuted);
        }
        y += 8.0f * k;
        text("Click anywhere to deal", 19.0f * k, kGold);
    } else {
        text("You are " + std::to_string(localSeat_ + 1) + "P", 24.0f * k, kGold);
        text("Waiting for the host to deal", 16.0f * k, kInfo);
    }
    y += 12.0f * k;
    m.pw = pw;
    m.ph = y;
    m.px = (W - pw) * 0.5f;
    m.py = (H - y) * 0.45f;
    for (MenuText& t : m.texts) t.y += m.py;
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
void Game::drawRect(float x, float y, float w, float h, float r, float g, float b, float a) {
    gfx_.disableTexture();
    gfx_.enableBlend();
    gfx_.begin();
    gfx_.color(r, g, b, a);
    gfx_.vertex(x, y, 0);
    gfx_.vertex(x, y + h, 0);
    gfx_.vertex(x + w, y + h, 0);
    gfx_.vertex(x + w, y, 0);
    gfx_.end();
}

void Game::drawFrame(float x, float y, float w, float h, float t, float r, float g, float b, float a) {
    drawRect(x, y, w, t, r, g, b, a);
    drawRect(x, y + h - t, w, t, r, g, b, a);
    drawRect(x, y + t, t, h - 2 * t, r, g, b, a);
    drawRect(x + w - t, y + t, t, h - 2 * t, r, g, b, a);
}

void Game::drawText(const std::string& s, float x, float baseline, float size,
                    float r, float g, float b, float a, int align, bool shadow) {
    if (s.empty() || !fontTex_) return;
    const float scale = size / font::kSize;
    const float w = textWidth(s, size);
    if (align == 1) x -= w * 0.5f;
    else if (align == 2) x -= w;
    const float atlasW = (float)(font::kCell * font::kColumns);
    const float atlasH = (float)(font::kCell * font::kRows);
    const float cs = font::kCell * scale;

    gfx_.enableBlend();
    gfx_.enableTexture(fontTex_);
    for (int pass = shadow ? 0 : 1; pass < 2; ++pass) {
        const float off = pass == 0 ? std::max(1.0f, size * 0.07f) : 0.0f;
        gfx_.begin();
        if (pass == 0) gfx_.color(0.0f, 0.0f, 0.0f, a * 0.6f);
        else gfx_.color(r, g, b, a);
        float pen = x;
        for (unsigned char c : s) {
            const int idx = (c >= 32 && c < 127) ? c - 32 : '?' - 32;
            if (c != ' ') {
                const float u0 = (idx % font::kColumns) * font::kCell / atlasW;
                const float v0 = (idx / font::kColumns) * font::kCell / atlasH;
                const float u1 = u0 + font::kCell / atlasW, v1 = v0 + font::kCell / atlasH;
                const float x0 = pen - font::kPad * scale + off;
                const float y0 = baseline - font::kBaseline * scale + off;
                gfx_.texCoord(u0, v0); gfx_.vertex(x0, y0, 0);
                gfx_.texCoord(u0, v1); gfx_.vertex(x0, y0 + cs, 0);
                gfx_.texCoord(u1, v1); gfx_.vertex(x0 + cs, y0 + cs, 0);
                gfx_.texCoord(u1, v0); gfx_.vertex(x0 + cs, y0, 0);
            }
            pen += font::kAdvance10[idx] / 10.0f * scale;
        }
        gfx_.end();
    }
    gfx_.disableTexture();
}

void Game::renderOverlay(float now) {
    const float k = uiScale();
    const float W = (float)winW_, H = (float)winH_;

    // Screen-space drawing: pixels, origin top-left, no depth test. The y flip
    // reverses the winding, so face culling is switched off too.
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    gfx_.setProjection(Mat4::ortho(0.0f, W, H, 0.0f, -1.0f, 1.0f));
    gfx_.pushMatrix();
    gfx_.loadIdentity();

    auto panel = [&](const MenuLayout& m) {
        drawRect(m.px, m.py, m.pw, m.ph, kPanel[0], kPanel[1], kPanel[2], kPanel[3]);
        drawFrame(m.px, m.py, m.pw, m.ph, std::max(2.0f, 3.0f * k), kGoldDark[0], kGoldDark[1], kGoldDark[2], 1.0f);
    };
    auto texts = [&](const MenuLayout& m) {
        for (const MenuText& t : m.texts) drawText(t.s, t.x, t.y, t.size, t.r, t.g, t.b, t.a, t.align);
    };

    if (screen_ == Screen::None) {
        if (state_ == kStateLobby) {
            MenuLayout m;
            buildLobbyPanel(m);
            panel(m);
            texts(m);
        }
        // Status bar along the bottom edge (below the table frame).
        if (state_ != kStateIdle) {
            const float bh = 24.0f * k, size = 13.5f * k, pad = 10.0f * k;
            const std::string right = "Esc: menu";
            const std::string left = statusText();
            if (!left.empty()) drawRect(0, H - bh, W, bh, 0, 0, 0, 0.45f);
            float ls = size;
            const float room = W - textWidth(right, size) - 3 * pad;
            if (textWidth(left, ls) > room) ls *= room / textWidth(left, ls);
            drawText(left, pad, H - bh * 0.3f, ls, kInfo[0], kInfo[1], kInfo[2], 1.0f, 0);
            drawText(right, W - pad, H - bh * 0.3f, size, kMuted[0], kMuted[1], kMuted[2], 0.9f, 2);
        }
    } else {
        drawRect(0, 0, W, H, 0.0f, 0.0f, 0.0f, 0.45f);   // dim the table
        MenuLayout m;
        buildMenu(m);
        panel(m);
        if (focus_ >= (int)m.widgets.size()) focus_ = 0;
        const float fs = 18.0f * k;
        for (size_t i = 0; i < m.widgets.size(); ++i) {
            const Widget& w = m.widgets[i];
            const bool hover = mouseX_ >= w.x && mouseX_ < w.x + w.w && mouseY_ >= w.y && mouseY_ < w.y + w.h;
            const bool focus = (int)i == focus_;
            const float t = std::max(1.5f, 2.0f * k);
            const float mid = w.y + w.h * 0.5f + fs * 0.36f;   // text baseline centred in the box
            switch (w.kind) {
            case Widget::Button: {
                float c[3] = {kButton[0], kButton[1], kButton[2]};
                if (w.primary) { c[0] = kGoldDark[0]; c[1] = kGoldDark[1] * 1.08f; c[2] = kGoldDark[2]; }
                const float lift = hover ? 1.18f : 1.0f;
                drawRect(w.x, w.y, w.w, w.h, std::min(1.0f, c[0] * lift), std::min(1.0f, c[1] * lift),
                         std::min(1.0f, c[2] * lift), 1.0f);
                if (focus) drawFrame(w.x, w.y, w.w, w.h, t, 1, 1, 1, 0.9f);
                if (w.primary) drawText(w.label, w.x + w.w * 0.5f, mid, fs, 0.15f, 0.10f, 0.02f, 1.0f, 1, false);
                else drawText(w.label, w.x + w.w * 0.5f, mid, fs, 1, 1, 1, 1, 1);
                break;
            }
            case Widget::Field: {
                drawRect(w.x, w.y, w.w, w.h, 0.02f, 0.05f, 0.01f, 1.0f);
                if (focus) drawFrame(w.x, w.y, w.w, w.h, t, kGold[0], kGold[1], kGold[2], 1.0f);
                else drawFrame(w.x, w.y, w.w, w.h, t, kMuted[0], kMuted[1], kMuted[2], hover ? 0.9f : 0.5f);
                const float pad = 10.0f * k;
                std::string shown = *w.text;
                while (!shown.empty() && textWidth(shown, fs) > w.w - 2 * pad - 4 * k) shown.erase(0, 1);
                if (shown.empty() && !focus && !w.digitsOnly)
                    drawText("e.g. 192.168.1.20", w.x + pad, mid, fs, kMuted[0], kMuted[1], kMuted[2], 0.6f, 0, false);
                drawText(shown, w.x + pad, mid, fs, 1, 1, 1, 1, 0, false);
                if (focus && std::fmod(now, 1.0f) < 0.6f) {
                    const float cx = w.x + pad + textWidth(shown, fs) + 1.0f * k;
                    drawRect(cx, w.y + w.h * 0.22f, std::max(1.5f, 2.0f * k), w.h * 0.56f, kGold[0], kGold[1], kGold[2], 1.0f);
                }
                break;
            }
            case Widget::Toggle: {
                const float box = w.h * 0.72f;
                const float bx = w.x, by = w.y + (w.h - box) * 0.5f;
                drawRect(bx, by, box, box, 0.02f, 0.05f, 0.01f, 1.0f);
                drawFrame(bx, by, box, box, t, focus || hover ? kGold[0] : kMuted[0], focus || hover ? kGold[1] : kMuted[1],
                          focus || hover ? kGold[2] : kMuted[2], 1.0f);
                if (*w.flag) {
                    const float in = box * 0.24f;
                    drawRect(bx + in, by + in, box - 2 * in, box - 2 * in, kGold[0], kGold[1], kGold[2], 1.0f);
                }
                drawText(w.label, bx + box + 10.0f * k, w.y + w.h * 0.5f + 16.0f * k * 0.36f, 16.0f * k,
                         focus ? kGold[0] : 1.0f, focus ? kGold[1] : 1.0f, focus ? kGold[2] : 1.0f, 1.0f, 0);
                break;
            }
            }
        }
        texts(m);
    }

    gfx_.popMatrix();
    gfx_.setProjection(tableProj_);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
void Game::menuClick(int x, int y) {
    MenuLayout m;
    buildMenu(m);
    for (size_t i = 0; i < m.widgets.size(); ++i) {
        const Widget& w = m.widgets[i];
        if (x < w.x || x >= w.x + w.w || y < w.y || y >= w.y + w.h) continue;
        focus_ = (int)i;
        if (w.kind == Widget::Button) activate(w.action);
        else if (w.kind == Widget::Toggle) *w.flag = !*w.flag;
        return;
    }
}

void Game::keyboard(unsigned char key) {
    if (screen_ == Screen::None) {
        // The original ignores the keyboard; Esc now opens the menu.
        if (key == 27 && state_ != kStateIdle) setScreen(Screen::Pause);
        return;
    }
    MenuLayout m;
    buildMenu(m);
    const int n = (int)m.widgets.size();
    if (n == 0) return;
    if (focus_ < 0 || focus_ >= n) focus_ = 0;
    Widget& w = m.widgets[focus_];

    auto primaryAction = [&]() {
        for (const Widget& o : m.widgets)
            if (o.kind == Widget::Button && o.primary) return o.action;
        return kActNone;
    };

    switch (key) {
    case 27:   // Esc: back / resume
        if (screen_ == Screen::Host || screen_ == Screen::Join) activate(kActBack);
        else if (screen_ == Screen::Pause && !lostConnection_) activate(kActResume);
        return;
    case 9:    // Tab / Shift+Tab
        focus_ = (glutGetModifiers() & GLUT_ACTIVE_SHIFT) ? (focus_ + n - 1) % n : (focus_ + 1) % n;
        return;
    case 13:   // Enter
        if (w.kind == Widget::Button) activate(w.action);
        else if (w.kind == Widget::Toggle) *w.flag = !*w.flag;
        else activate(primaryAction());
        return;
    case 8:    // Backspace (127 = Delete on some platforms)
    case 127:
        if (w.kind == Widget::Field && !w.text->empty()) {
            w.text->pop_back();
            if (menuMessageIsError_) menuMessage_.clear();
        }
        return;
    case 22: { // Ctrl+V
        if (w.kind != Widget::Field) return;
        for (char c : clipboardText()) {
            const unsigned char uc = (unsigned char)c;
            if (w.text->size() >= w.maxLen) break;
            if (w.digitsOnly ? std::isdigit(uc) != 0 : addressChar(uc)) w.text->push_back(c);
        }
        return;
    }
    case ' ':
        if (w.kind == Widget::Button) { activate(w.action); return; }
        if (w.kind == Widget::Toggle) { *w.flag = !*w.flag; return; }
        return;
    default:
        if (w.kind == Widget::Field && w.text->size() < w.maxLen &&
            (w.digitsOnly ? std::isdigit(key) != 0 : addressChar(key))) {
            w.text->push_back((char)key);
            if (menuMessageIsError_) menuMessage_.clear();
        }
        return;
    }
}

void Game::special(int key) {
    if (screen_ == Screen::None) return;
    MenuLayout m;
    buildMenu(m);
    const int n = (int)m.widgets.size();
    if (n == 0) return;
    if (key == GLUT_KEY_DOWN) focus_ = (focus_ + 1) % n;
    else if (key == GLUT_KEY_UP) focus_ = (focus_ + n - 1) % n;
}

// ---------------------------------------------------------------------------
// Settings: plain "key=value" lines.
// ---------------------------------------------------------------------------
void Game::loadSettings() {
    std::ifstream in(kSettingsFile);
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.pop_back();
        uint16_t port;
        if (key == "join_address" && v.size() <= 63 && std::all_of(v.begin(), v.end(), [](char c) { return addressChar((unsigned char)c); }))
            joinAddress_ = v;
        else if (key == "join_port" && parsePort(v, port)) joinPort_ = v;
        else if (key == "host_port" && parsePort(v, port)) hostPort_ = v;
        else if (key == "join_watch") joinSpectate_ = v == "1";
        else if (key == "host_watch") hostWatch_ = v == "1";
    }
}

void Game::saveSettings() const {
    std::ofstream out(kSettingsFile);
    if (!out) return;
    out << "join_address=" << joinAddress_ << "\n"
        << "join_port=" << joinPort_ << "\n"
        << "host_port=" << hostPort_ << "\n"
        << "join_watch=" << (joinSpectate_ ? 1 : 0) << "\n"
        << "host_watch=" << (hostWatch_ ? 1 : 0) << "\n";
}

bool Game::hostOrJoinFromCommandLine(bool host, const std::string& address, uint16_t port, bool spectate) {
    if (host) {
        hostPort_ = std::to_string(port);
        hostWatch_ = allAi_;
        setScreen(Screen::Host);
        activate(kActStartHost);
        return mode_ == Mode::Host;
    }
    joinAddress_ = address;
    joinPort_ = std::to_string(port);
    joinSpectate_ = spectate;
    setScreen(Screen::Join);
    activate(kActJoin);
    return mode_ == Mode::Client;
}
