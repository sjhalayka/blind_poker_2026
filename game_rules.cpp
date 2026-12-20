// Rules, hand evaluation, AI and the turn state machine of Blind Poker,
// reconstructed from hp_glut.exe (2011). The logic intentionally mirrors the
// original, including its quirks, so that the AI plays the same way.
#include "game.hpp"

#include "GL/freeglut.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <iostream>
#include <random>
#include <utility>

using std::cout;
using std::endl;

namespace {
const char* kStars =
    "*****************************************************************************************";
}

Game::Game() {
    initTables();
    for (int i = 0; i < 52; ++i) { perm_[i] = i; faceCard_[i] = -1; }
}

float Game::nowSeconds() {
    // Original: (float)(clock() / 1000.0); clock() counts from process start.
    static const auto t0 = std::chrono::steady_clock::now();
    auto d = std::chrono::steady_clock::now() - t0;
    return (float)std::chrono::duration<double>(d).count();
}

// 0x40a200: card tables and an empty table.
void Game::initTables() {
    for (int i = 0; i < 52; ++i) {
        value_[i] = i % 13;  // 0 = '2' ... 8 = '10', 9 = J, 10 = Q, 11 = K, 12 = A
        suit_[i] = i / 13;   // 0 = hearts, 1 = spades, 2 = diamonds, 3 = clubs
    }
    for (int i = 0; i < 25; ++i) hand_[i] = -1;
    for (int i = 0; i < 52; ++i) {
        cards_[i] = CardAnim{1, kDeckSlot, kDeckSlot, 0, 0, 0, 0, 0};
    }
    for (int p = 0; p < kMaxPlayers; ++p) results_[p] = Result{0, 0, 0, 0, -1, -1};
}

// ---------------------------------------------------------------------------
// Console output helpers (0x401020, 0x401130, 0x401280)
// ---------------------------------------------------------------------------
void Game::printRank(int r) const {
    switch (r) {
        case 9: cout << "Royal Flush"; break;
        case 8: cout << "Straight Flush"; break;
        case 7: cout << "4 of a Kind"; break;
        case 6: cout << "Full House"; break;
        case 5: cout << "Flush"; break;
        case 4: cout << "Straight"; break;
        case 3: cout << "3 of a Kind"; break;
        case 2: cout << "2 Pair"; break;
        case 1: cout << "1 Pair"; break;
        case 0: cout << "High Cards"; break;
        default: break;
    }
}

void Game::printValue(int v) const {
    static const char kNames[] = "23456789?JQKA";
    if (v >= 0 && v <= 7) cout << kNames[v];
    else if (v == 8) cout << "10";
    else if (v >= 9 && v <= 12) cout << kNames[v];
    else cout << "INVALID CARD VALUE";
}

void Game::printSuit(int s) const {
    switch (s) {
        case 0: cout << 'h'; break;
        case 1: cout << 's'; break;
        case 2: cout << 'd'; break;
        case 3: cout << 'c'; break;
        default: cout << "INVALID CARD SUIT"; break;
    }
}

void Game::printCard(int c) const {
    printValue(value_[c]);
    printSuit(suit_[c]);
}

// ---------------------------------------------------------------------------
// Hand sorting (0x4028a0): ascending by value, then by suit; A-2-3-4-5 is
// rotated so the ace comes first.
// ---------------------------------------------------------------------------
void Game::sortHand(int* c, const int* value, const int* suit) {
    for (int i = 0; i < 5; ++i) if (c[i] == -1) return;
    for (int pass = 0; pass < 5; ++pass)
        for (int j = 0; j < 4; ++j)
            if (value[c[j]] > value[c[j + 1]]) std::swap(c[j], c[j + 1]);
    for (int pass = 0; pass < 5; ++pass)
        for (int j = 0; j < 4; ++j)
            if (value[c[j]] == value[c[j + 1]] && suit[c[j]] > suit[c[j + 1]])
                std::swap(c[j], c[j + 1]);
    if (value[c[0]] == 0 && value[c[1]] == 1 && value[c[2]] == 2 && value[c[3]] == 3 &&
        value[c[4]] == 12) {
        int a = c[4];
        c[4] = c[3]; c[3] = c[2]; c[2] = c[1]; c[1] = c[0]; c[0] = a;
    }
}

// ---------------------------------------------------------------------------
// Hand scoring (0x402b00): rank 0..9 plus a tie-break number.
// ---------------------------------------------------------------------------
Game::Result Game::scoreHand(int player, const int* in) const {
    Result r{0, 0, player, 0, -1, -1};
    int c[5];
    for (int i = 0; i < 5; ++i) {
        c[i] = in[i];
        if (c[i] == -1) return r;
    }
    sortHand(c, value_, suit_);

    int counts[13] = {0};
    for (int i = 0; i < 5; ++i) counts[value_[c[i]]]++;
    int pairs = 0, trips = 0, quads = 0;
    for (int v = 0; v < 13; ++v) {
        if (counts[v] == 2) pairs++;
        else if (counts[v] == 3) trips++;
        else if (counts[v] == 4) quads++;
    }

    const int v0 = value_[c[0]], v1 = value_[c[1]], v2 = value_[c[2]],
              v3 = value_[c[3]], v4 = value_[c[4]];

    if (pairs == 0 && trips == 0 && quads == 0) {
        r.value1 = v4;
        bool flush = true;
        for (int i = 1; i < 5; ++i)
            if (suit_[c[0]] != suit_[c[i]]) { flush = false; break; }
        const uint32_t base = (uint32_t)(v1 + 20 * (v2 + 20 * (v3 + 20 * v4)) + 8421) * 20u;

        bool wheel = (v0 == 12 && v1 == 0 && v2 == 1 && v3 == 2 && v4 == 3);
        bool straight = wheel ||
                        (v1 == v0 + 1 && v2 == v1 + 1 && v3 == v2 + 1 && v4 == v3 + 1);
        if (straight) {
            if (!wheel && v4 == 12 && flush) {
                r.rank = 9;
                r.tiebreak = 0;
                return r;
            }
            r.rank = flush ? 8 : 4;
            if (v0 != 12) r.tiebreak += (uint32_t)(v0 + 1);
            r.tiebreak += base;
            return r;
        }
        r.rank = flush ? 5 : 0;
        r.tiebreak += (uint32_t)(v0 + 1) + base;
        return r;
    }

    if (quads == 1) {
        if (trips || pairs) return r;
        r.rank = 7;
        for (int v = 12; v >= 0; --v)
            if (counts[v] == 4) { r.value1 = v; r.tiebreak += (uint32_t)v * 160000u + 160000u; break; }
        for (int v = 12; v >= 0; --v)
            if (counts[v] == 1) { r.tiebreak += (uint32_t)(v + 1); break; }
        return r;
    }
    if (quads != 0) return r;

    if (trips == 1) {
        if (pairs == 1) {
            r.rank = 6;
            for (int v = 12; v >= 0; --v)
                if (counts[v] == 3) { r.value1 = v; r.tiebreak += (uint32_t)v * 160000u + 160000u; break; }
            for (int v = 12; v >= 0; --v)
                if (counts[v] == 2) { r.value2 = v; r.tiebreak += (uint32_t)(v + 1); break; }
            return r;
        }
        if (pairs != 0) return r;
        r.rank = 3;
        for (int v = 12; v >= 0; --v)
            if (counts[v] == 3) { r.value1 = v; r.tiebreak += (uint32_t)v * 160000u + 160000u; break; }
        int found = 0;
        for (int v = 12; v >= 0; --v) {
            if (counts[v] != 1) continue;
            if (found == 0) { r.tiebreak += (uint32_t)(20 * (v + 1)); found = 1; }
            else { r.tiebreak += (uint32_t)(v + 1); break; }
        }
        return r;
    }
    if (trips != 0) return r;

    if (pairs == 2) {
        r.rank = 2;
        int found = 0;
        for (int v = 12; v >= 0; --v) {
            if (counts[v] != 2) continue;
            if (found == 0) { r.tiebreak += (uint32_t)(160000 * (v + 1)); r.value1 = v; found = 1; }
            else { r.value2 = v; r.tiebreak += (uint32_t)v * 8000u + 8000u; break; }
        }
        for (int v = 12; v >= 0; --v)
            if (counts[v] == 1) { r.tiebreak += (uint32_t)(v + 1); break; }
        return r;
    }
    if (pairs == 1) {
        r.rank = 1;
        for (int v = 12; v >= 0; --v)
            if (counts[v] == 2) { r.value1 = v; r.tiebreak += (uint32_t)v * 160000u + 160000u; break; }
        int found = 0;
        for (int v = 12; v >= 0; --v) {
            if (counts[v] != 1) continue;
            if (found == 0) { r.tiebreak += (uint32_t)(400 * (v + 1)); found = 1; }
            else if (found == 1) { r.tiebreak += (uint32_t)(20 * (v + 1)); found = 2; }
            else { r.tiebreak += (uint32_t)(v + 1); break; }
        }
        return r;
    }
    return r;
}

// ---------------------------------------------------------------------------
// Final standings (0x4030d0)
// ---------------------------------------------------------------------------
void Game::computeResults() {
    Result sorted[kMaxPlayers];
    for (int p = 0; p < numPlayers_; ++p) {
        sortHand(&hand_[p * 5], value_, suit_);  // the original sorts hands in place here
        results_[p] = scoreHand(p, &hand_[p * 5]);
        sorted[p] = results_[p];
    }
    const int n = numPlayers_;
    for (int pass = 0; pass < n; ++pass)
        for (int j = 0; j < n - 1; ++j)
            if (sorted[j].rank < sorted[j + 1].rank) std::swap(sorted[j], sorted[j + 1]);
    for (int pass = 0; pass < n; ++pass)
        for (int j = 0; j < n - 1; ++j)
            if (sorted[j].rank == sorted[j + 1].rank && sorted[j].tiebreak < sorted[j + 1].tiebreak)
                std::swap(sorted[j], sorted[j + 1]);
    int place = 1;
    results_[sorted[0].player].place = 1;
    for (int i = 1; i < n; ++i) {
        if (!(sorted[i].rank == sorted[i - 1].rank && sorted[i].tiebreak == sorted[i - 1].tiebreak))
            place++;
        results_[sorted[i].player].place = place;
    }
}

// ---------------------------------------------------------------------------
// AI: best rank still reachable (0x401300).
//   newCard          - card being considered (-1 = none)
//   deckCardRevealed - 1 when the drawn deck card is face up (exclude it)
//   verbose          - 1 prints the grid of cards still available
// Known cards are the player's face-up cards plus newCard. The checks are
// deliberately the same rough heuristics as the original.
// ---------------------------------------------------------------------------
int Game::bestPossibleRank(int player, int newCard, int deckCardRevealed, int verbose) {
    int known[6];
    int n = 0;
    for (int i = 0; i < 5; ++i)
        if (faceDown_[player * 5 + i] == 0) known[n++] = hand_[player * 5 + i];
    if (newCard != -1) known[n++] = newCard;
    if (n < 1 || n > 5) return -1;
    const int missing = 5 - n;

    for (int pass = 0; pass < n; ++pass)
        for (int j = 0; j < n - 1; ++j)
            if (value_[known[j]] > value_[known[j + 1]]) std::swap(known[j], known[j + 1]);
    for (int pass = 0; pass < n; ++pass)
        for (int j = 0; j < n - 1; ++j)
            if (value_[known[j]] == value_[known[j + 1]] && suit_[known[j]] > suit_[known[j + 1]])
                std::swap(known[j], known[j + 1]);

    int have[52] = {0};
    int avail[52];
    for (int i = 0; i < 52; ++i) avail[i] = 1;
    for (int i = 0; i < discardCount_; ++i) avail[discard_[i]] = 0;
    for (int p = 0; p < numPlayers_; ++p)
        for (int i = 0; i < 5; ++i)
            if (faceDown_[p * 5 + i] == 0 && hand_[p * 5 + i] >= 0) avail[hand_[p * 5 + i]] = 0;
    for (int i = 0; i < n; ++i) { avail[known[i]] = 0; have[known[i]] = 1; }
    if (deckCardRevealed == 1 && deckCount_ > 0) avail[deck_[deckCount_]] = 0;

    auto av = [&](int suit, int v) { return avail[suit * 13 + v] == 1; };
    auto hv = [&](int suit, int v) { return have[suit * 13 + v] == 1; };
    auto availCount = [&](int v) {
        int c = 0;
        for (int s = 0; s < 4; ++s) if (av(s, v)) c++;
        return c;
    };
    auto anySuit = [&](int v) {
        for (int s = 0; s < 4; ++s) if (hv(s, v) || av(s, v)) return true;
        return false;
    };
    auto clampMissing = [&](int x) { return x > missing ? missing : x; };

    int maxV = -1, minV = 13;
    for (int i = 0; i < n; ++i) {
        int v = value_[known[i]];
        if (maxV < v) maxV = v;
        if (minV > v) minV = v;
    }
    int flushSuit = suit_[known[0]];
    int sameSuit = 1;
    for (int i = 1; i < n; ++i)
        if (suit_[known[i]] != flushSuit) { flushSuit = -1; sameSuit = 0; break; }

    int highRun = 0, lowRun = 0, midRun = 0;
    if (maxV == 12) {
        if (minV >= 8) highRun = 1;
    } else if (minV >= 8) {
        highRun = 1;
    } else if (maxV <= 3) {
        lowRun = 1;
    } else if (maxV - minV <= 5) {
        midRun = 1;
    }

    int counts[13] = {0};
    for (int i = 0; i < n; ++i) counts[value_[known[i]]]++;
    int pairs = 0, trips = 0, quads = 0;
    for (int v = 0; v < 13; ++v) {
        if (counts[v] == 2) pairs++;
        else if (counts[v] == 3) trips++;
        else if (counts[v] == 4) quads++;
    }
    if (pairs || trips || quads) { highRun = 0; midRun = 0; lowRun = 0; }

    for (int i = 0; i < n; ++i) { printCard(known[i]); cout << ' '; }

    if (verbose == 1) {
        cout << endl;
        cout << "Available: " << endl;
        for (int c = 0; c < 52; ++c) {
            if (avail[c] == 1) { printCard(c); cout << ' '; }
            else if (value_[c] == 8) cout << "*** ";
            else cout << "** ";
            if (value_[c] == 12) cout << endl;
        }
    }

    if (n == 5) return scoreHand(player, known).rank;

    // --- royal / straight flushes ---
    bool trySf = false;
    if (highRun == 1) {
        if (sameSuit == 1) {
            int cnt = 0;
            for (int i = 0; i < 5; ++i) {
                if (av(flushSuit, 8 + i) || hv(flushSuit, 8 + i)) cnt++;
                else break;
            }
            if (cnt == 5) return 9;
            trySf = true;
        }
    } else if ((lowRun == 1 || midRun == 1) && sameSuit == 1) {
        trySf = true;
    }
    if (trySf) {
        for (int s = 0; s < 8; ++s) {
            if (minV < s || minV > s + 4 || maxV < s || maxV > s + 4) continue;
            int cnt = 0;
            for (int i = 0; i < 5; ++i) {
                if (av(flushSuit, s + i) || hv(flushSuit, s + i)) cnt++;
                else break;
            }
            if (cnt == 5) return 8;
        }
    }
    if (lowRun == 1 && sameSuit == 1) {
        int cnt = 0;
        for (int i = 0; i < 4; ++i) {
            if (av(flushSuit, i) || hv(flushSuit, i)) cnt++;
            else break;
        }
        if (av(flushSuit, 12) || hv(flushSuit, 12)) cnt++;
        if (cnt == 5) return 8;
    }

    // --- four of a kind ---
    if (missing == 4)
        for (int v = 0; v < 13; ++v)
            if (av(0, v) && av(1, v) && av(2, v) && av(3, v)) return 7;
    for (int v = 0; v < 13; ++v) {
        if (counts[v] <= 0) continue;
        int need = 4 - counts[v];
        if (need > missing) continue;
        if (availCount(v) >= need) return 7;
    }

    // --- full house ---
    int distinct = 0;
    for (int v = 0; v < 13; ++v) if (counts[v] > 0) distinct++;
    if (distinct == 2) {
        int ca = 0, va = 0, cb = 0, vb = 0;
        for (int v = 0; v < 13; ++v) {
            if (counts[v] <= 0) continue;
            if (ca == 0) { ca = counts[v]; va = v; }
            else { cb = counts[v]; vb = v; break; }
        }
        int ta = clampMissing(availCount(va)) + ca;
        int tb = clampMissing(availCount(vb)) + cb;
        if ((ta >= 3 && tb >= 2) || (ta >= 2 && tb >= 3)) return 6;
    } else if (distinct == 1) {
        int ca = 0, va = 0;
        for (int v = 0; v < 13; ++v)
            if (counts[v] > 0) { ca = counts[v]; va = v; break; }
        int ta = clampMissing(availCount(va)) + ca;
        for (int v = 0; v < 13; ++v) {
            if (v == va) continue;
            int tv = clampMissing(availCount(v));
            if ((ta >= 3 && tv >= 2) || (ta >= 2 && tv >= 3)) return 6;
        }
    }

    // --- flush ---
    if (sameSuit == 1) {
        int cnt = 0;
        for (int v = 0; v < 13; ++v)
            if (av(flushSuit, v)) {
                cnt++;
                if (cnt == missing) return 5;
            }
    }

    // --- straight ---
    bool tryStraight = false;
    if (highRun == 1) {
        int cnt = 0;
        for (int i = 0; i < 5; ++i) {
            if (anySuit(8 + i)) cnt++;
            else break;
        }
        if (cnt == 5) return 4;
        tryStraight = true;
    } else if (lowRun == 1 || midRun == 1) {
        tryStraight = true;
    }
    if (tryStraight) {
        for (int s = 0; s < 8; ++s) {
            if (minV < s || minV > s + 4 || maxV < s || maxV > s + 4) continue;
            int cnt = 0;
            for (int i = 0; i < 5; ++i) {
                if (anySuit(s + i)) cnt++;
                else break;
            }
            if (cnt == 5) return 4;
        }
    }
    if (lowRun == 1) {
        int cnt = 0;
        for (int i = 0; i < 4; ++i) {
            if (anySuit(i)) cnt++;
            else break;
        }
        if (anySuit(12)) cnt++;
        if (cnt == 5) return 4;
    }

    // --- three of a kind ---
    if (missing >= 3)
        for (int v = 0; v < 13; ++v)
            if (availCount(v) >= 3) return 3;
    for (int v = 0; v < 13; ++v) {
        if (counts[v] <= 0) continue;
        int need = 3 - counts[v];
        if (need > missing) continue;
        if (availCount(v) >= need) return 3;
    }

    // --- two pair ---
    distinct = 0;
    for (int v = 0; v < 13; ++v) if (counts[v] > 0) distinct++;
    if (distinct == 3) {
        int ca = 0, va = 0, cb = 0, vb = 0, cc = 0, vc = 0;
        for (int v = 0; v < 13; ++v) {
            if (counts[v] <= 0) continue;
            if (ca == 0) { ca = counts[v]; va = v; }
            else if (cb == 0) { cb = counts[v]; vb = v; }
            else { cc = counts[v]; vc = v; break; }
        }
        int ta = clampMissing(availCount(va)) + ca;
        int tb = clampMissing(availCount(vb)) + cb;
        int tc = clampMissing(availCount(vc)) + cc;
        if (ta >= 2 && (tb >= 2 || tc >= 2)) return 2;
        if (tb >= 2 && tc >= 2) return 2;
    } else if (distinct == 2) {
        int ca = 0, va = 0, cb = 0, vb = 0;
        for (int v = 0; v < 13; ++v) {
            if (counts[v] <= 0) continue;
            if (ca == 0) { ca = counts[v]; va = v; }
            else { cb = counts[v]; vb = v; break; }
        }
        int ta = ca + clampMissing(availCount(va));
        int tb = clampMissing(availCount(vb)) + cb;
        int third = 0;
        for (int v = 0; v < 13; ++v) {
            if (v == va || v == vb) continue;
            third = clampMissing(availCount(v));
            if (third >= 2) break;
            third = 0;
        }
        if (ta >= 2 && (tb >= 2 || third >= 2)) return 2;
        if (tb >= 2 && third >= 2) return 2;
    } else if (distinct == 1) {
        int ca = 0, va = 0;
        for (int v = 0; v < 13; ++v)
            if (counts[v] > 0) { ca = counts[v]; va = v; break; }
        int ta = clampMissing(availCount(va)) + ca;
        int second = 0, v = 0;
        for (v = 0; v < 13; ++v) {
            if (v == va) continue;
            second = clampMissing(availCount(v));
            if (second >= 2) break;
            second = 0;
        }
        int third = 0;
        for (int w = v + 1; w < 13; ++w) {
            if (w == va) continue;
            third = clampMissing(availCount(w));
            if (third >= 2) break;
            third = 0;
        }
        if (ta >= 2 && (second >= 2 || third >= 2)) return 2;
        if (second >= 2 && third >= 2) return 2;
    }

    // --- one pair (the original prints each value's four cards while scanning) ---
    if (missing >= 2) {
        for (int v = 0; v < 13; ++v) {
            for (int s = 0; s < 4; ++s) { printCard(s * 13 + v); cout << ' '; }
            if (availCount(v) >= 2) return 1;
        }
    }
    for (int v = 0; v < 13; ++v) {
        if (counts[v] <= 0) continue;
        int need = 2 - counts[v];
        if (need > missing) continue;
        if (availCount(v) >= need) return 1;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Shuffle and deal (0x403340)
// ---------------------------------------------------------------------------
void Game::deal() {
    // Seats with a connected human are played by hand; the rest by the AI.
    for (int p = 0; p < kMaxPlayers; ++p) playerType_[p] = seatIsHuman(p) ? 0 : 1;

    unsigned seed;
    if (fixedSeed_) seed = seed_;
    else if (mode_ == Mode::Host) seed = std::random_device{}();  // a time seed could be guessed by a joiner
    else seed = (unsigned)std::time(nullptr);
    msvcSrand(seed);
    if (fixedSeed_) seed_++;  // next game in the same session gets a new deal

    // Card ids sent to joiners are shuffled independently of the deal, so the id
    // of a face-down card says nothing about which card it is.
    for (int i = 0; i < 52; ++i) perm_[i] = i;
    if (mode_ == Mode::Host) {
        std::mt19937 g(std::random_device{}());
        std::shuffle(perm_, perm_ + 52, g);
    }

    numPlayers_ = 4;
    round_ = 0;
    current_ = lastLoser_ + 1;
    if (current_ >= 4) current_ = 0;
    targetSlot_ = deckChoice_ = discardChoice_ = cachedRank_ = -1;
    turnInRound_ = 0;
    deckCount_ = 52;
    discardCount_ = 0;
    for (int i = 0; i < 52; ++i) deck_[i + 1] = i;

    for (int k = 0; k < 500000; ++k) {
        int a = msvcRand() % 52;
        int b;
        do { b = msvcRand() % 52; } while (b == a);
        std::swap(deck_[a + 1], deck_[b + 1]);
    }

    for (int i = 0; i < 25; ++i) hand_[i] = -1;
    for (int i = 0; i < 52; ++i) cards_[i] = CardAnim{1, kDeckSlot, kDeckSlot, 0, 0, 0, 0, 0};
    for (int p = 0; p < kMaxPlayers; ++p) results_[p] = Result{0, 0, 0, 0, -1, -1};

    const float t0 = nowSeconds();
    float t = t0;
    for (int i = 0; i < 5; ++i) {
        for (int e = current_; e < current_ + numPlayers_; ++e) {
            int p = e >= numPlayers_ ? e - numPlayers_ : e;
            int slot = p * 5 + i;
            int card = deck_[deckCount_--];
            CardAnim& a = cards_[card];
            a.done = 0;
            a.fromSlot = kDeckSlot;
            a.toSlot = slot;
            a.start = t;
            hand_[slot] = card;
            a.duration = kAnim * 0.5f;
            a.rotStart = 0.0f;
            a.rotEnd = 0.0f;
            int r = msvcRand() % 100;
            a.wobble = (float)((r / 99.0 * 2.0 + 2.0) * scale_);
            t = (float)(kAnim * 0.1 + t);
        }
    }

    int top = deck_[deckCount_];
    discard_[0] = top;
    discardCount_ = 1;
    deckCount_--;
    CardAnim& a = cards_[top];
    a.done = 0;
    a.fromSlot = kDeckSlot;
    a.toSlot = kDiscardSlot;
    a.start = (float)(kAnim * 0.1 * 25.0 + t0);
    a.duration = kAnim;
    a.rotStart = 0.0f;
    a.rotEnd = 180.0f;
    int r = msvcRand() % 100;
    for (int i = 0; i < 25; ++i) faceDown_[i] = 1;
    a.wobble = (float)((r / 99.0 * 2.0 + 2.0) * scale_);
}

bool Game::clickInSlot(int slot) const {
    const Vec3& s = slots_[slot];
    return s.x - halfCard_ < clickX_ && clickX_ < s.x + halfCard_ &&
           s.y - halfCard_ < clickY_ && clickY_ < s.y + halfCard_;
}

// Slots never overlap, so a click hits at most one. -1 = table / outside.
int Game::slotUnderClick() const {
    for (int s = 0; s < 27; ++s)
        if (clickInSlot(s)) return s;
    return -1;
}

bool Game::seatIsHuman(int seat) const {
    if (seat == 0) return !allAi_;   // the local player (or the host) sits at 1P
    return seatHuman_[seat];
}

// Whose clicks the state machine listens to right now.
bool Game::clickAccepted(int seat) const {
    switch (state_) {
    case 1: case 2: case 3: return seat == current_;
    case 5: return seat == 0 || seatHuman_[seat];   // any player may start the next deal
    case kStateLobby: return seat == 0;             // only the host starts the first game
    default: return false;
    }
}

void Game::printStandings() const {
    cout << kStars << endl;
    for (int i = numPlayers_; i >= 1; --i) {
        const Result& r = results_[i - 1];
        cout << "Player " << i << " in No. " << r.place << " place with ";
        printRank(r.rank);
        if (r.value2 == -1) {
            if (r.rank != 9 && r.rank != 0) {
                cout << " (";
                printValue(r.value1);
                cout << ')';
            }
        } else {
            cout << " (";
            printValue(r.value1);
            cout << "s over ";
            printValue(r.value2);
            cout << "s)";
        }
        cout << endl;
    }
}

// ---------------------------------------------------------------------------
// Turn state machine (body of the display callback after drawing, 0x4043f8..)
// ---------------------------------------------------------------------------
void Game::advance(int clicked, int clickSlot) {
    auto wobbleRand = [&]() {
        int r = msvcRand() % 100;
        return (float)((r / 99.0 * 2.0 + 2.0) * scale_);
    };

    // AI turn: shared decision for "take discard?" (state 1) and "keep deck card?" (state 2).
    auto aiDecide = [&](bool deckPhase, int offered) -> int {
        const char* noun = deckPhase ? "deck" : "discard";
        const int revealed = deckPhase ? 1 : 0;
        if (round_ == 0) {
            if (cachedRank_ == 9 || value_[offered] >= 8) {
                cout << "Keeping " << noun << " card: Makes royal flush, or is ten or higher..." << endl;
                return 1;
            }
            cout << "Ignoring " << noun << " card: Does not make royal flush, nor is ten or higher..." << endl;
            return 0;
        }
        cout << "Old hand: ";
        int oldRank = bestPossibleRank(current_, -1, revealed, 0);
        cout << endl << "Old hand best possible rank: ";
        printRank(oldRank);
        cout << endl;
        if (oldRank <= cachedRank_) {
            cout << "Keeping " << noun << " card: New hand is equal in rank to old hand." << endl;
            return 1;
        }
        cout << "Old hand is better than new hand. Comparing new hand to opponents' hands..." << endl;
        int numBetter = 0;
        for (int i = 0; i < numPlayers_; ++i) {
            if (i == current_) continue;
            cout << "P" << (i + 1) << ": ";
            int r = bestPossibleRank(i, -1, revealed, 0);
            cout << " (";
            printRank(r);
            cout << ")" << endl;
            if (r == cachedRank_) {
                bool oppAllUp = true;
                for (int k = 0; k < 5; ++k) if (faceDown_[i * 5 + k] != 0) oppAllUp = false;
                if (round_ == 4 && oppAllUp) {
                    // Last round, opponent fully revealed: compare actual hands, with the
                    // offered card dropped into our first face-down slot.
                    int mine[5], theirs[5];
                    for (int k = 0; k < 5; ++k) { mine[k] = hand_[current_ * 5 + k]; theirs[k] = hand_[i * 5 + k]; }
                    for (int k = 0; k < 5; ++k)
                        if (faceDown_[current_ * 5 + k] == 1) { mine[k] = offered; break; }
                    Result me = scoreHand(current_, mine);
                    Result them = scoreHand(i, theirs);
                    if (them.tiebreak > me.tiebreak) numBetter++;
                }
            } else if (r > cachedRank_) {
                numBetter++;
            }
        }
        cout << "Num better " << numBetter << endl;
        if (numBetter == 0) {
            cout << "Keeping " << noun << " card: No better opponent hands." << endl;
            return 1;
        }
        cout << "Ignoring " << noun << " card: Better opponent hands." << endl;
        return 0;
    };

    auto announce = [&](bool deckPhase, int offered) {
        if (deckPhase) {
            cout << endl << "Round " << (round_ + 1) << " Player " << (current_ + 1)
                 << " considering deck card ";
        } else {
            cout << kStars << endl;
            cout << "Round " << (round_ + 1) << " Player " << (current_ + 1)
                 << " considering discard card ";
        }
        printCard(offered);
        cout << endl << "New hand: ";
        cachedRank_ = bestPossibleRank(current_, offered, 0, 1);
        cout << "Best possible rank: ";
        printRank(cachedRank_);
        cout << endl;
    };

    switch (state_) {
    case 0:
        cout << "init" << endl;
        deal();
        state_ = 1;
        return;

    case 1: {  // choose the discard pile or the deck
        if (discardChoice_ == -1) {
            const int offered = discard_[discardCount_ - 1];
            const int type = playerType_[current_];
            if (type == 1) {
                if (aiThinking_ == 0) {
                    if (cachedRank_ == -1) announce(false, offered);
                    aiThinking_ = 1;
                    aiDeadline_ = (float)(nowSeconds() + kThink);
                    return;
                }
                if (!(aiDeadline_ <= nowSeconds())) return;
                discardChoice_ = aiDecide(false, offered);
                cachedRank_ = -1;
                aiThinking_ = 0;
                return;
            }
            if (type == 0) {
                if (cachedRank_ == -1) announce(false, offered);  // shown as a hint
                if (clicked != 1) return;
                if (clickSlot == kDiscardSlot) { cachedRank_ = -1; discardChoice_ = 1; return; }
                if (clickSlot == kDeckSlot) { cachedRank_ = -1; discardChoice_ = 0; return; }
                return;
            }
            cout << "INVALID PLAYER TYPE" << endl;
            return;
        }
        if (discardChoice_ == 1) {
            CardAnim& a = cards_[discard_[discardCount_ - 1]];
            a.done = 0;
            a.fromSlot = kDiscardSlot;
            state_ = 3;
            a.toSlot = kDiscardSlot;
            a.start = nowSeconds();
            a.duration = kAnim * 0.05f;
            a.rotStart = 180.0f;
            a.rotEnd = 180.0f;
            a.wobble = scale_;
            return;
        }
        if (discardChoice_ == 0) {
            CardAnim& a = cards_[deck_[deckCount_]];
            a.done = 0;
            a.fromSlot = kDeckSlot;
            state_ = 2;
            a.toSlot = kDeckSlot;
            a.start = nowSeconds();
            a.duration = kAnim * 0.25f;
            a.rotStart = 0.0f;
            a.rotEnd = 180.0f;
            a.wobble = scale_;
            return;
        }
        discardChoice_ = -1;
        cout << "INVALID discard pile CHOICE" << endl;
        return;
    }

    case 2: {  // a card was turned up from the deck: keep it or throw it away
        if (deckChoice_ == -1) {
            const int offered = deck_[deckCount_];
            const int type = playerType_[current_];
            if (type == 1) {
                if (aiThinking_ == 0) {
                    if (cachedRank_ == -1) announce(true, offered);
                    aiThinking_ = 1;
                    aiDeadline_ = (float)(nowSeconds() + kThink);
                    return;
                }
                if (!(aiDeadline_ <= nowSeconds())) return;
                deckChoice_ = aiDecide(true, offered);
                cachedRank_ = -1;
                aiThinking_ = 0;
                return;
            }
            if (type == 0) {
                if (cachedRank_ == -1) announce(true, offered);
                if (clicked != 1) return;
                if (clickSlot == kDiscardSlot) { cachedRank_ = -1; deckChoice_ = 0; return; }
                for (int i = 0; i < 5; ++i) {
                    if (faceDown_[current_ * 5 + i] != 1) continue;
                    if (clickSlot == current_ * 5 + i) {
                        cachedRank_ = -1;
                        deckChoice_ = 1;
                        targetSlot_ = i;
                        return;
                    }
                }
                return;
            }
            cout << "INVALID PLAYER TYPE" << endl;
            return;
        }
        if (deckChoice_ == 1) { state_ = 3; return; }
        if (deckChoice_ == 0) {
            int card = deck_[deckCount_];
            discard_[discardCount_] = card;
            discardCount_++;
            CardAnim& a = cards_[discard_[discardCount_ - 1]];
            a.done = 0;
            a.fromSlot = kDeckSlot;
            state_ = 3;
            deckCount_--;
            a.toSlot = kDiscardSlot;
            a.start = nowSeconds();
            a.duration = kAnim;
            a.rotStart = 180.0f;
            a.rotEnd = 180.0f;
            a.wobble = wobbleRand();
            return;
        }
        deckChoice_ = -1;
        cout << "INVALID deck CHOICE" << endl;
        return;
    }

    case 3: {  // choose which face-down card to replace / turn over
        if (targetSlot_ == -1) {
            const int type = playerType_[current_];
            if (type == 1) {
                if (aiThinking_ == 0) {
                    aiThinking_ = 1;
                    aiDeadline_ = (float)(nowSeconds() + kThink * 0.5);
                    return;
                }
                if (!(aiDeadline_ <= nowSeconds())) return;
                do {
                    targetSlot_ = msvcRand() % 5;
                } while (faceDown_[current_ * 5 + targetSlot_] != 1);
                aiThinking_ = 0;
                return;
            }
            if (type == 0) {
                if (round_ == 4)
                    for (int i = 0; i < 5; ++i)
                        if (faceDown_[current_ * 5 + i] == 1) targetSlot_ = i;
                if (clicked != 1) return;
                for (int i = 0; i < 5; ++i) {
                    if (faceDown_[current_ * 5 + i] != 1) continue;
                    if (clickSlot == current_ * 5 + i) { targetSlot_ = i; return; }
                }
                return;
            }
            cout << "INVALID PLAYER TYPE" << endl;
            return;
        }
        const int slot = current_ * 5 + targetSlot_;
        if (targetSlot_ >= 5 || faceDown_[slot] == 0) {
            targetSlot_ = -1;
            cout << "INVALID hand CHOICE" << endl;
            return;
        }
        if (discardChoice_ == 1) {
            // Swap the face-down card with the top of the discard pile.
            int old = hand_[slot];
            int taken = discard_[discardCount_ - 1];
            hand_[slot] = taken;
            CardAnim& o = cards_[old];
            o.done = 0;
            discard_[discardCount_ - 1] = old;
            o.fromSlot = slot;
            o.toSlot = kDiscardSlot;
            o.start = nowSeconds();
            o.duration = kAnim;
            o.rotStart = 0.0f;
            o.rotEnd = 180.0f;
            o.wobble = wobbleRand();
            CardAnim& t = cards_[taken];
            t.done = 0;
            t.fromSlot = kDiscardSlot;
            t.toSlot = slot;
            t.start = nowSeconds();
            t.duration = kAnim;
            t.rotStart = 180.0f;
            t.rotEnd = 180.0f;
            t.wobble = wobbleRand();
        } else if (deckChoice_ == 1) {
            // Kept the deck card: the face-down card goes to the discard pile.
            int old = hand_[slot];
            discard_[discardCount_] = old;
            int taken = deck_[deckCount_];
            deckCount_--;
            discardCount_++;
            hand_[slot] = taken;
            CardAnim& o = cards_[old];
            o.done = 0;
            o.fromSlot = slot;
            o.toSlot = kDiscardSlot;
            o.start = nowSeconds();
            o.duration = kAnim;
            o.rotStart = 0.0f;
            o.rotEnd = 180.0f;
            o.wobble = wobbleRand();
            CardAnim& t = cards_[taken];
            t.done = 0;
            t.fromSlot = kDeckSlot;
            t.toSlot = slot;
            t.start = nowSeconds();
            t.duration = kAnim;
            t.rotStart = 180.0f;
            t.rotEnd = 180.0f;
            t.wobble = wobbleRand();
        } else {
            // Threw the deck card away: simply turn the chosen card face up.
            CardAnim& c = cards_[hand_[slot]];
            c.done = 0;
            c.fromSlot = slot;
            c.toSlot = slot;
            c.start = nowSeconds();
            c.duration = kAnim;
            c.rotStart = 0.0f;
            c.rotEnd = 180.0f;
            c.wobble = wobbleRand();
        }
        faceDown_[slot] = 0;
        current_++;
        turnInRound_++;
        if (numPlayers_ == turnInRound_) { round_++; turnInRound_ = 0; }
        if (numPlayers_ == current_) current_ = 0;
        state_ = round_ >= 5 ? 4 : 1;
        targetSlot_ = deckChoice_ = discardChoice_ = -1;
        return;
    }

    case 4: {  // score, line the hands up, print the standings
        int saved[25];
        for (int i = 0; i < numPlayers_ * 5; ++i) saved[i] = hand_[i];
        computeResults();
        for (int p = 0; p < numPlayers_; ++p) {
            int* h = &hand_[p * 5];
            const int desc[5] = {h[4], h[3], h[2], h[1], h[0]};  // hand is sorted ascending
            const Result& r = results_[p];
            int k = 0;
            if (r.rank == 6) {
                for (int c : desc) if (value_[c] == r.value1) h[k++] = c;
                for (int c : desc) if (value_[c] == r.value2) h[k++] = c;
            } else if (r.rank == 7 || r.rank == 3 || r.rank == 1) {
                for (int c : desc) if (value_[c] == r.value1) h[k++] = c;
                for (int c : desc) if (value_[c] != r.value1) h[k++] = c;
            } else if (r.rank == 2) {
                for (int c : desc) if (value_[c] == r.value1) h[k++] = c;
                for (int c : desc) if (value_[c] == r.value2) h[k++] = c;
                for (int c : desc) if (value_[c] != r.value1 && value_[c] != r.value2) h[k++] = c;
            } else {
                for (int i = 0; i < 5; ++i) h[i] = desc[i];
            }
            // Slide every card that changed position to its new place.
            for (int i = 0; i < 5; ++i) {
                int card = saved[p * 5 + i];
                for (int j = 0; j < 5; ++j) {
                    if (card != h[j]) continue;
                    if (i == j) break;
                    CardAnim& a = cards_[card];
                    a.done = 0;
                    a.fromSlot = p * 5 + i;
                    a.toSlot = p * 5 + j;
                    a.start = nowSeconds();
                    a.duration = kAnim;
                    a.rotStart = 180.0f;
                    a.rotEnd = 180.0f;
                    a.wobble = wobbleRand();
                }
            }
        }

        // The worst-placed player (first one found) determines who starts next game.
        lastLoser_ = results_[0].player;
        int worst = results_[0].place;
        for (int p = 1; p < numPlayers_; ++p)
            if (results_[p].place > worst) { worst = results_[p].place; lastLoser_ = results_[p].player; }

        printStandings();
        state_ = 5;
        return;
    }

    case 5:  // game over: click anywhere for a new deal
        if (clicked == 1) state_ = 0;
        return;

    case kStateLobby:  // host waiting for players: the host clicks to deal
        if (clicked == 1) {
            cout << "Starting game with " << humanCount() << " human player(s)" << endl;
            state_ = 0;
        }
        return;

    default:
        return;
    }
}

// ---------------------------------------------------------------------------
// GLUT callbacks
// ---------------------------------------------------------------------------
void Game::display() {
    // The original redraws at most 120 times per second.
    float now = nowSeconds();
    if (!(now - lastDraw_ < 1.0 / 120.0)) {
        lastDraw_ = now;
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        render(now);
        glFlush();
        glutSwapBuffers();
    }
}

// Called from the GLUT idle callback. The original advanced the game inside
// the display callback; it now runs here so the host keeps the game (and the
// network) going even while its window is minimised and not being redrawn.
void Game::tick() {
    const float now = nowSeconds();
    if (mode_ == Mode::Client) {
        clientPollNetwork(now);
        updateTitle();
        return;
    }
    if (mode_ == Mode::Host) hostPollNetwork(now);
    // A local game waits while its menu is open (a network game can't).
    if (mode_ == Mode::Local && screen_ != Screen::None) return;

    // A card is finished once its animation time has run out (drawCard sets the
    // same flag while drawing; doing it here too keeps a hidden window going).
    bool allDone = true;
    for (int i = 0; i < 52; ++i) {
        CardAnim& a = cards_[i];
        if (a.done == 0 && a.start + a.duration < now) a.done = 1;
        if (a.done == 0) allDone = false;
    }

    // Nothing happens while any card is still moving; clicks made meanwhile are
    // dropped, as in the original. Otherwise the first click from the player
    // whose turn it is gets through.
    int clicked = 0, clickSlot = -1;
    if (allDone) {
        for (const Click& c : clicks_) {
            if (!clickAccepted(c.seat)) continue;
            clicked = 1;
            clickSlot = c.slot;
            break;
        }
    }
    clicks_.clear();
    if (allDone) advance(clicked, clickSlot);

    if (mode_ == Mode::Host) {
        hostBroadcast(false);
        updateTitle();
    }
}

void Game::mouse(int button, int state, int x, int y) {
    // GLUT_LEFT_BUTTON = 0, GLUT_UP = 1. Only left releases do anything.
    if (button != 0 || state == 0) return;
    if (screen_ != Screen::None) {   // a menu is open: it gets the click, not the table
        menuClick(x, y);
        return;
    }
    if (state_ == kStateIdle) return;
    float t = (float)std::tan(fovY_ * (3.14159265358979323846 / 180.0) * 0.5);
    float nx = (float)x / (float)(winW_ - 1);
    nx = nx * 2.0f - 1.0f;
    float aspect = (float)((double)winW_ / (double)winH_);
    clickX_ = aspect * t * nx;
    float ny = (float)y / (float)(winH_ - 1);
    clickY_ = -t * (ny * 2.0f - 1.0f);

    // Clicks travel as slot numbers, so every player can have their own window
    // size and their own seat at the bottom of the screen.
    const int slot = slotUnderClick();
    if (mode_ == Mode::Client) {
        if (server_ && server_->alive() && welcomed_) {
            net::Writer w;
            w.i8(slot);
            server_->send(net::kMsgClick, w.buf);
        }
        return;
    }
    clicks_.push_back(Click{localSeat_, slot});
}
