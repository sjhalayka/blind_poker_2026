// Blind Poker - reconstructed game state, rules, AI and drawing.
//
// Names below are ours; the original binary had no symbols. Comments mention
// the original's global addresses where that helps cross-referencing.
#pragma once

#include "GL/glew.h"

#include <cstdint>

#include "renderer.hpp"

class Game {
public:
    // Slot indices: player p, card i -> p*5+i (0..24); 25 = discard pile, 26 = deck.
    static constexpr int kDiscardSlot = 25;
    static constexpr int kDeckSlot = 26;
    static constexpr int kMaxPlayers = 5;

    bool loadTextures();
    void freeTextures();

    void reshape(int w, int h);
    void display();  // GLUT display callback body (draw + advance state)
    void mouse(int button, int state, int x, int y);
    void motion(int x, int y) { mouseX_ = x; mouseY_ = y; }

    void setAllAi(bool v) { allAi_ = v; }
    void setSeed(bool fixed, unsigned seed) { fixedSeed_ = fixed; seed_ = seed; }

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

    // ---- rules / AI ----
    void initTables();
    void deal();
    void advance(int clicked);
    int bestPossibleRank(int player, int newCard, int deckCardRevealed, int verbose);
    static void sortHand(int* c, const int* value, const int* suit);
    Result scoreHand(int player, const int* cards) const;
    void computeResults();
    bool clickInSlot(int slot) const;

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

    // ---- MSVC-compatible rand() so a given seed deals the same game ----
    void msvcSrand(unsigned s) { rng_ = s; }
    int msvcRand() { rng_ = rng_ * 214013u + 2531011u; return (int)((rng_ >> 16) & 0x7fff); }
    static float nowSeconds();

    Renderer gfx_;
    GLuint cardTex_ = 0;
    GLuint rankTex_ = 0;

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
    int state_ = 0;      // 0 deal, 1 pick pile, 2 deck card drawn, 3 place, 4 score, 5 game over

    int discardChoice_ = -1;  // 1 = took discard, 0 = drew from deck
    int deckChoice_ = -1;     // 1 = keep drawn card, 0 = throw it away
    int targetSlot_ = -1;     // 0..4, which face-down card to replace / turn over
    int cachedRank_ = -1;     // AI's "best possible rank" with the offered card
    int aiThinking_ = 0;
    float aiDeadline_ = 0.0f;

    Result results_[kMaxPlayers] = {};

    // input
    int clickFlag_ = 0;
    float clickX_ = 0.0f, clickY_ = 0.0f;
    int mouseX_ = 0, mouseY_ = 0;

    float lastDraw_ = 0.0f;
    unsigned rng_ = 1;

    bool allAi_ = false;
    bool fixedSeed_ = false;
    unsigned seed_ = 0;

    // constants from the original's data section
    static constexpr float kAnim = 0.5f;          // 0x40e050 base animation time
    static constexpr float kThink = 1.5f;         // 0x40e054 AI thinking time
    static constexpr float kHeldGreen = 0.75f;    // 0x40e020: green of the orange "card in hand" frame
};
