// Blind Poker - reconstructed game state, rules, AI and drawing.
//
// Names below are ours; the original binary had no symbols. Comments mention
// the original's global addresses where that helps cross-referencing.
//
// Multiplayer: one copy of the game runs as the host (authoritative: it deals,
// runs the AI for empty seats and applies every player's clicks) and up to
// three others join over TCP. Joiners only draw what the host sends them; see
// game_net.cpp.
#pragma once

#include "GL/glew.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "net.hpp"
#include "poker_ai.hpp"
#include "renderer.hpp"

class Game {
public:
    // Slot indices: player p, card i -> p*5+i (0..24); 25 = discard pile, 26 = deck.
    static constexpr int kDiscardSlot = 25;
    static constexpr int kDeckSlot = 26;
    static constexpr int kMaxPlayers = 5;
    static constexpr int kSeats = 4;          // playable seats ("1P".."4P")
    static constexpr int kStateLobby = 6;     // host waiting for players (multiplayer only)
    static constexpr int kStateIdle = 7;      // no game running (main menu)
    static constexpr const char* kWindowTitle = "Blind Poker (Alpha) - Copyright 2026 Steve Black et al.";

    enum class Mode { Local, Host, Client };

    bool loadTextures();
    void freeTextures();

    void reshape(int w, int h);
    void display();  // GLUT display callback body (draw only)
    void tick();     // GLUT idle: network + game state machine
    void mouse(int button, int state, int x, int y);
    void motion(int x, int y) { mouseX_ = x; mouseY_ = y; }
    void keyboard(unsigned char key);
    void special(int key);

    void setAllAi(bool v) { allAi_ = v; }
    void setSeed(bool fixed, unsigned seed) { fixedSeed_ = fixed; seed_ = seed; }

    // Starting a game. The menu calls these; so does main() for the command
    // line options. Call after the window and textures exist.
    void openMainMenu();
    // --host / --join: fills the menu fields and starts. On failure the Host or
    // Join screen is shown with the reason and false is returned.
    bool hostOrJoinFromCommandLine(bool host, const std::string& address, uint16_t port, bool spectate);
    void startLocalGame();
    bool startHost(uint16_t port, std::string& err);
    bool startClient(const std::string& host, uint16_t port, bool spectate, std::string& err);
    void shutdownNet();

    // Remembered menu entries (blindpoker.cfg in the working directory).
    void loadSettings();
    void saveSettings() const;

    int windowWidth() const { return winW_; }
    int windowHeight() const { return winH_; }

    Renderer& renderer() { return gfx_; }

    Game();

private:
    // ---- per-card animation record (0x40ecb0, 32 bytes x 52) ----
    struct CardAnim {
        int done;        // 1 once the move/flip has finished
        int fromSlot;
        int toSlot;
        float wobble;    // height of the arc the card follows
        float rotStart;  // degrees about Y; 0 = face down, 180 = face up
        float rotEnd;
        float start;     // seconds
        float duration;  // seconds
    };

    // ---- per-player final result (0x40f738, 24 bytes x 5) ----
    struct Result {
        int rank;
        uint32_t tiebreak;
        int player;
        int place;
        int value1;
        int value2;
    };

    struct Vec3 { float x, y, z; };

    struct Click { int seat; int slot; };

    // ---- in-window menu (game_menu.cpp) ----
    enum class Screen { None, Main, Host, Join, Pause };
    enum MenuAction {
        kActNone, kActPlayLocal, kActOpenHost, kActOpenJoin, kActQuit, kActStartHost,
        kActJoin, kActCancelJoin, kActBack, kActResume, kActLeave,
    };
    struct Widget {
        enum Kind { Button, Field, Toggle } kind = Button;
        MenuAction action = kActNone;
        float x = 0, y = 0, w = 0, h = 0;
        std::string label;
        std::string* text = nullptr;   // Field
        size_t maxLen = 0;             // Field
        bool digitsOnly = false;       // Field
        bool* flag = nullptr;          // Toggle
        bool primary = false;          // Button drawn in gold
    };
    struct MenuText {
        std::string s;
        float x, y, size;   // y = baseline
        float r, g, b, a;
        int align;          // 0 left, 1 centre, 2 right
    };
    struct MenuLayout {
        float px = 0, py = 0, pw = 0, ph = 0;   // panel; pw == 0 means no panel
        std::vector<Widget> widgets;
        std::vector<MenuText> texts;
    };

    // One remote player on the host.
    struct Peer {
        std::unique_ptr<net::Connection> conn;
        int seat = -1;          // -1 until HELLO has been accepted
        bool spectate = false;  // seat is played by the AI, the peer just watches
        float joinedAt = 0.0f;
    };

    // ---- rules / AI ----
    void initTables();
    void deal();
    void advance(int clicked, int clickSlot);
    ai::Table visibleTable(int offered, bool drawn) const;
    bool aiWorking();
    int bestPossibleRank(int player, int newCard, int deckCardRevealed, int verbose);
    static void sortHand(int* c, const int* value, const int* suit);
    Result scoreHand(int player, const int* cards) const;
    void computeResults();
    bool clickInSlot(int slot) const;
    int slotUnderClick() const;
    bool seatIsHuman(int seat) const;
    bool clickAccepted(int seat) const;
    void printStandings() const;

    // ---- console log helpers (same text as the original) ----
    void printValue(int v) const;
    void printSuit(int s) const;
    void printRank(int r) const;
    void printCard(int c) const;

    // ---- drawing ----
    void computeLayout();
    void render(float now);
    int drawCard(int card, float now, int raiseDiscard, int raiseDeck);
    void drawHighlight(int slot, float z, float r, float g, float b, float a);
    int faceOf(int card) const { return mode_ == Mode::Client ? faceCard_[card] : card; }

    // ---- menu (game_menu.cpp) ----
    void setScreen(Screen s);
    void buildMenu(MenuLayout& m);
    void buildLobbyPanel(MenuLayout& m) const;
    void renderOverlay(float now);
    void drawRect(float x, float y, float w, float h, float r, float g, float b, float a);
    void drawFrame(float x, float y, float w, float h, float t, float r, float g, float b, float a);
    void drawText(const std::string& s, float x, float baseline, float size,
                  float r, float g, float b, float a, int align, bool shadow = true);
    static float textWidth(const std::string& s, float size);
    void activate(MenuAction a);
    void menuClick(int x, int y);
    void leaveGame();
    void resetTable();
    std::string statusText() const;
    float uiScale() const;

    // ---- networking (game_net.cpp) ----
    void hostPollNetwork(float now);
    void hostBroadcast(bool force);
    std::vector<uint8_t> buildSnapshot() const;
    void clientPollNetwork(float now);
    bool applySnapshot(const std::vector<uint8_t>& data, float now);
    void updateTitle();
    int humanCount() const;

    // ---- MSVC-compatible rand() so a given seed deals the same game ----
    void msvcSrand(unsigned s) { rng_ = s; }
    int msvcRand() { rng_ = rng_ * 214013u + 2531011u; return (int)((rng_ >> 16) & 0x7fff); }
    static float nowSeconds();

    Renderer gfx_;
    GLuint cardTex_ = 0;
    GLuint rankTex_ = 0;
    GLuint fontTex_ = 0;
    Mat4 tableProj_ = Mat4::identity();   // perspective * lookAt of the table

    // window / camera
    int winW_ = 277*2, winH_ = 352*2;
    float fovY_ = 45.0f, fovX_ = 45.0f;
    int portrait_ = 1;
    float scale_ = 0.0f;       // S: card size in world units (0x40eca4)
    float halfCard_ = 0.0f;    // S/2 (0x40f40c)
    float halfW_ = 0.0f, halfH_ = 0.0f;
    Vec3 slots_[27] = {};

    // texture coordinates (4 corners, u/v) as built by the original
    float cardUV_[52][8] = {};
    float backUV_[8] = {}, tableUV_[8] = {}, glareUV_[8] = {}, shadowUV_[8] = {};
    float tagUV_[5][8] = {};
    float rankUV_[10][8] = {};

    // cards
    int value_[52] = {};
    int suit_[52] = {};
    CardAnim cards_[52] = {};

    // table
    int hand_[25] = {};
    int faceDown_[25] = {};
    int deck_[53] = {};   // 1-based: deck_[deckCount_] is the top card
    int deckCount_ = 0;
    int discard_[52] = {};
    int discardCount_ = 0;

    int numPlayers_ = 4;
    int playerType_[kMaxPlayers] = {0, 1, 1, 1, 1};  // 0 = human, 1 = computer
    int current_ = 0;
    int lastLoser_ = 6;  // 0x40e034, next game starts with the player after it
    int round_ = 0;
    int turnInRound_ = 0;
    int state_ = 0;      // 0 deal, 1 pick pile, 2 deck card drawn, 3 place, 4 score, 5 game over, 6 lobby

    int discardChoice_ = -1;  // 1 = took discard, 0 = drew from deck
    int deckChoice_ = -1;     // 1 = keep drawn card, 0 = throw it away
    int targetSlot_ = -1;     // 0..4, which face-down card to replace / turn over
    int cachedRank_ = -1;     // "best possible rank" with the offered card (console log)
    int aiThinking_ = 0;
    float aiDeadline_ = 0.0f;
    ai::Search aiSearch_;     // the decision being worked out (poker_ai.hpp)

    Result results_[kMaxPlayers] = {};

    // input
    float clickX_ = 0.0f, clickY_ = 0.0f;
    int mouseX_ = 0, mouseY_ = 0;
    std::vector<Click> clicks_;  // clicks waiting for the state machine (host/local)

    float lastDraw_ = 0.0f;
    unsigned rng_ = 1;

    bool allAi_ = false;
    bool fixedSeed_ = false;
    unsigned seed_ = 0;

    // ---- multiplayer ----
    Mode mode_ = Mode::Local;
    int localSeat_ = 0;                  // the seat drawn in the bottom row
    bool seatHuman_[kMaxPlayers] = {};   // seat has a connected human (host's view)
    bool seatTaken_[kMaxPlayers] = {};   // seat has a connected peer (human or spectator)
    int perm_[52] = {};                  // host: real card -> id sent on the wire
    int faceCard_[52] = {};              // client: wire id -> real card, -1 while face down
    uint16_t port_ = 0;

    net::Listener listener_;
    std::vector<Peer> peers_;
    std::vector<uint8_t> lastSnapshot_;
    float lastBroadcast_ = 0.0f;

    bool netStarted_ = false;
    std::string localAddress_;           // shown to the host for others to type

    net::Connector connector_;
    bool connecting_ = false;
    std::string joinTarget_;
    std::unique_ptr<net::Connection> server_;
    bool welcomed_ = false;
    bool spectate_ = false;
    bool lostConnection_ = false;
    float clockOffset_ = 0.0f;     // estimate of hostClock - localClock
    bool haveClockOffset_ = false;
    int lastSeenState_ = -1;
    int lastSeenTurn_ = -1;
    std::string title_;

    // menu state
    Screen screen_ = Screen::None;
    int focus_ = 0;                  // index of the focused widget
    std::string menuMessage_;
    bool menuMessageIsError_ = false;
    std::string joinAddress_;
    std::string joinPort_ = "27015";
    std::string hostPort_ = "27015";
    bool joinSpectate_ = false;
    bool hostWatch_ = false;

    // constants from the original's data section
    static constexpr float kAnim = 0.5f;          // 0x40e050 base animation time
    static constexpr float kThink = 1.5f;         // 0x40e054 AI thinking time
    static constexpr float kHeldGreen = 0.75f;    // 0x40e020: green of the orange "card in hand" frame

    // Computer player: play-outs per decision (more = steadier choices), and the
    // longest it may work per tick so that drawing and the network keep going.
    static constexpr int kAiPlayouts = 20000;
    static constexpr double kAiSlice = 0.004;     // seconds
};
