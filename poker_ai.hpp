// The computer player's brain for Blind Poker.
//
// Everything in here works from public information only: the cards lying face
// up, the card on offer, and which cards have been seen in the discard pile.
// Face-down cards and the deck are treated as one pool of unknown cards, just
// as they are for a person at the table. The caller never passes hidden cards
// in, so the computer cannot peek.
//
// How a decision is made: the rest of the game is played out thousands of
// times with the unknown cards in random order, once for each choice, and the
// choice that wins most often is taken. Inside those play-outs all four
// players follow a fast strategy that is looked up in tables (class Strategy).
//
// The work is done in small slices (Search::step) so that the window keeps
// drawing and the network keeps running while the computer thinks. This file
// depends on nothing but the standard library.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

namespace ai {

constexpr int kPlayers = 4;
constexpr int kCards = 52;   // card = suit * 13 + value; value 0 = '2' ... 12 = ace

// Small, fast random generator (SplitMix64). The search has its own so that it
// does not disturb the game's rand().
class Rng {
public:
    void seed(uint64_t s) { s_ = s; }
    uint64_t next() {
        uint64_t z = (s_ += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    int below(int n) { return (int)(((next() >> 32) * (uint64_t)n) >> 32); }
private:
    uint64_t s_ = 0;
};

// Strength of a finished hand: a higher number wins, equal numbers tie. Orders
// hands exactly like Game::scoreHand (rank first, then its tie-break).
// Layout: rank << 26 | values that form the hand << 13 | kickers, with each
// group of values as a bit mask (masks with equally many bits compare like the
// sorted values do).
inline uint32_t strength(const int* c) {
    uint32_t one = 0, two = 0, three = 0, four = 0;
    for (int i = 0; i < 5; ++i) {
        const uint32_t b = 1u << (c[i] % 13);
        four |= three & b; three |= two & b; two |= one & b; one |= b;
    }
    if (!two) {
        const int s = c[0] / 13;
        const bool flush = c[1] / 13 == s && c[2] / 13 == s && c[3] / 13 == s && c[4] / 13 == s;
        const uint32_t low = one & (0u - one);
        const bool wheel = one == 0x100Fu;            // A-2-3-4-5
        if (wheel || one == low * 31u) {
            const uint32_t top = wheel ? 8u : low << 4;  // the wheel is five high
            if (flush) return (top == 0x1000u ? 9u : 8u) << 26 | top;
            return 4u << 26 | top;
        }
        return (flush ? 5u : 0u) << 26 | one;
    }
    if (four) return 7u << 26 | four << 13 | (one & ~four);
    if (three) {
        const uint32_t pair = two & ~three;
        if (pair) return 6u << 26 | three << 13 | pair;
        return 3u << 26 | three << 13 | (one & ~three);
    }
    const bool twoPair = (two & (two - 1)) != 0;
    return (twoPair ? 2u : 1u) << 26 | two << 13 | (one & ~two);
}

// Face-up cards of one player, kept sorted so they can index a table.
struct Hand {
    int n = 0;
    int c[5] = {0, 0, 0, 0, 0};
    void add(int card) {
        int i = n++;
        for (; i > 0 && c[i - 1] > card; --i) c[i] = c[i - 1];
        c[i] = card;
    }
    bool has(int card) const {
        for (int i = 0; i < n; ++i) if (c[i] == card) return true;
        return false;
    }
    // Position among all sets of n cards (combinatorial number system).
    int index() const {
        int r = 0;
        if (n > 0) r += c[0];
        if (n > 1) r += c[1] * (c[1] - 1) / 2;
        if (n > 2) r += c[2] * (c[2] - 1) * (c[2] - 2) / 6;
        if (n > 3) r += c[3] * (c[3] - 1) * (c[3] - 2) / 6 * (c[3] - 3) / 4;
        return r;
    }
};

// ---------------------------------------------------------------------------
// Strategy: what is a partly turned-up hand worth, and which cards are worth
// taking? Worked out backwards from the finished hand: for every set of face-up
// cards, the value of the best play averaged over the cards that may come.
// ---------------------------------------------------------------------------
class Strategy {
public:
    static const Strategy& get() { static const Strategy s; return s; }

    // Take the offered discard (rather than draw from the deck)?
    bool take(const Hand& h, int card) const { return worth(h, card) >= node(h).draw; }
    // Keep the card drawn from the deck (rather than turn up one of our own)?
    bool keep(const Hand& h, int card) const { return worth(h, card) >= node(h).flip; }

    // The same for the last card, where it is known what has to be beaten.
    // mustBeat: strongest finished hand; last: nobody plays after us.
    bool takeLast(const Hand& h, uint32_t made, uint32_t mustBeat, bool last) const {
        return made > mustBeat && (last || made >= last_[h.index()].takeFrom);
    }
    bool keepLast(const Hand& h, uint32_t made, uint32_t mustBeat, bool last) const {
        return made > mustBeat && (last || made >= last_[h.index()].keepFrom);
    }

private:
    struct Node { float value, draw, flip; };         // 0-3 cards up
    struct LastNode { float value; uint32_t takeFrom, keepFrom; };  // 4 cards up

    std::vector<Node> nodes_[4];
    std::vector<LastNode> last_;
    std::vector<uint32_t> finals_;   // sorted sample of finished hands

    const Node& node(const Hand& h) const { return nodes_[h.n][h.index()]; }
    float worth(const Hand& h, int card) const {
        Hand k = h;
        k.add(card);
        if (h.n == 3) return last_[k.index()].value;
        return nodes_[(h.n + 1) & 3][k.index()].value;
    }

    // Chance that a finished hand beats three typical opponents.
    float winChance(uint32_t s) const {
        const float below = (float)(std::lower_bound(finals_.begin(), finals_.end(), s) - finals_.begin());
        const float f = below / (float)finals_.size();
        return f * f * f;
    }

    // Suits are interchangeable, so only one hand of each pattern is computed.
    static Hand canonical(const Hand& h) {
        int mask[4] = {0, 0, 0, 0};
        for (int i = 0; i < h.n; ++i) mask[h.c[i] / 13] |= 1 << (h.c[i] % 13);
        std::sort(mask, mask + 4);
        Hand r;
        for (int s = 0; s < 4; ++s)
            for (int v = 0; v < 13; ++v)
                if (mask[s] >> v & 1) r.add(s * 13 + v);
        return r;
    }

    template <class F> static void forEachHand(int n, F f) {
        int c[4] = {0, 1, 2, 3};
        for (;;) {
            Hand h;
            h.n = n;
            for (int i = 0; i < n; ++i) h.c[i] = c[i];
            f(h);
            int i = 0;
            for (; i < n; ++i) {
                const int limit = i + 1 < n ? c[i + 1] : kCards;
                if (c[i] + 1 < limit) { c[i]++; for (int j = 0; j < i; ++j) c[j] = j; break; }
            }
            if (i == n) return;
        }
    }

    // One turn: value[] of holding each possible next card -> value of the hand
    // before the turn, plus the two thresholds.
    static void solveTurn(const float* v, int n, float& value, float& draw, float& flip) {
        double sum = 0;
        for (int i = 0; i < n; ++i) sum += v[i];
        flip = (float)(sum / n);
        sum = 0;
        for (int i = 0; i < n; ++i) sum += std::max(v[i], flip);
        draw = (float)(sum / n);
        sum = 0;
        for (int i = 0; i < n; ++i) sum += std::max(v[i], draw);
        value = (float)(sum / n);
    }

    void solve() {
        static const int kCount[5] = {1, 52, 1326, 22100, 270725};
        last_.assign(kCount[4], LastNode{-1.0f, 0, 0});
        forEachHand(4, [&](const Hand& h) {
            const Hand k = canonical(h);
            LastNode& e = last_[k.index()];
            if (e.value < 0) {
                float v[kCards];
                uint32_t s[kCards];
                int n = 0;
                uint32_t prev = 0;
                float prevV = 0;
                for (int c = 0; c < kCards; ++c) {
                    if (k.has(c)) continue;
                    const int five[5] = {k.c[0], k.c[1], k.c[2], k.c[3], c};
                    s[n] = strength(five);
                    if (s[n] != prev) { prev = s[n]; prevV = winChance(prev); }
                    v[n++] = prevV;
                }
                float draw, flip;
                solveTurn(v, n, e.value, draw, flip);
                e.takeFrom = e.keepFrom = ~0u;
                for (int i = 0; i < n; ++i) {
                    if (v[i] >= draw) e.takeFrom = std::min(e.takeFrom, s[i]);
                    if (v[i] >= flip) e.keepFrom = std::min(e.keepFrom, s[i]);
                }
            }
            last_[h.index()] = e;
        });
        for (int size = 3; size >= 0; --size) {
            nodes_[size].assign(kCount[size], Node{-1.0f, 0, 0});
            forEachHand(size, [&](const Hand& h) {
                const Hand k = canonical(h);
                Node& e = nodes_[size][k.index()];
                if (e.value < 0) {
                    float v[kCards];
                    int n = 0;
                    for (int c = 0; c < kCards; ++c)
                        if (!k.has(c)) v[n++] = worth(k, c);
                    solveTurn(v, n, e.value, e.draw, e.flip);
                }
                nodes_[size][h.index()] = e;
            });
        }
    }

    Strategy();
};

// ---------------------------------------------------------------------------
// The table as everyone can see it.
// ---------------------------------------------------------------------------
struct Table {
    Hand hands[kPlayers];        // face-up cards only
    int current = 0;             // whose turn it is
    int turnsLeft = 20;          // including the current one
    int offered = -1;            // the discard, or the card just drawn
    bool drawn = false;          // offered came from the deck
    bool seen[kCards] = {};      // every card that is or has been face up
};

// Plays a game to its end from the start of `t.current`'s turn, with `top` on
// the discard pile and `pool` holding the unknown cards. Cards are picked from
// the pool at random as they turn up.
class Playout {
public:
    Playout(const Table& t, const int* pool, int poolSize) : n_(poolSize) {
        for (int p = 0; p < kPlayers; ++p) hands[p] = t.hands[p];
        for (int i = 0; i < poolSize; ++i) pool_[i] = pool[i];
        current = t.current;
        turnsLeft = t.turnsLeft;
    }
    Hand hands[kPlayers];
    int current, turnsLeft;
    bool forceDraw = false;      // the next turn has already declined the discard

    int draw(Rng& rng) {
        const int i = rng.below(n_);
        const int c = pool_[i];
        pool_[i] = pool_[--n_];
        return c;
    }
    void endTurn(int card) {
        hands[current].add(card);
        if (hands[current].n == 5) best_ = std::max(best_, final_[current] = strength(hands[current].c));
        current = (current + 1) % kPlayers;
        --turnsLeft;
    }
    void noteFinished() {   // hands that were complete before the play-out began
        for (int p = 0; p < kPlayers; ++p)
            if (hands[p].n == 5) best_ = std::max(best_, final_[p] = strength(hands[p].c));
    }
    void finish(int top, Rng& rng, const Strategy& st) {
        while (turnsLeft > 0) {
            const Hand& h = hands[current];
            const bool lastCard = h.n == 4, lastTurn = turnsLeft == 1;
            const bool mayTake = !forceDraw;
            forceDraw = false;
            if (mayTake && (lastCard ? st.takeLast(h, with(h, top), best_, lastTurn) : st.take(h, top))) {
                endTurn(top);
                if (turnsLeft) top = draw(rng);       // the replaced card goes on the pile
                continue;
            }
            const int c = draw(rng);
            if (lastCard ? st.keepLast(h, with(h, c), best_, lastTurn) : st.keep(h, c)) {
                endTurn(c);
                if (turnsLeft) top = draw(rng);
            } else {
                endTurn(draw(rng));
                top = c;
            }
        }
    }
    // 1 for a win, a share of it for a tie, 0 for a loss.
    float shareOf(int player) const {
        if (final_[player] != best_) return 0.0f;
        int winners = 0;
        for (int p = 0; p < kPlayers; ++p) if (final_[p] == best_) winners++;
        return 1.0f / (float)winners;
    }
    uint32_t finalOf(int p) const { return final_[p]; }

private:
    static uint32_t with(const Hand& h, int card) {
        const int five[5] = {h.c[0], h.c[1], h.c[2], h.c[3], card};
        return strength(five);
    }
    int pool_[kCards];
    int n_;
    uint32_t final_[kPlayers] = {0, 0, 0, 0};
    uint32_t best_ = 0;
};

inline Strategy::Strategy() {
    // What a "typical opponent" ends up with depends on how well everybody
    // plays, so start from plain five-card deals and let the strategy play
    // against itself and work it out again from the result.
    int all[kCards];
    for (int i = 0; i < kCards; ++i) all[i] = i;
    Rng rng;
    rng.seed(1);
    const Table empty;
    const int kRounds = 2, kGames = 3000;
    for (int round = 0; round < kRounds; ++round) {
        std::vector<uint32_t> sample;
        for (int g = 0; g < kGames; ++g) {
            Playout p(empty, all, kCards);
            if (round == 0) {
                while (p.turnsLeft) p.endTurn(p.draw(rng));
            } else {
                const int top = p.draw(rng);
                p.finish(top, rng, *this);
            }
            for (int k = 0; k < kPlayers; ++k) sample.push_back(p.finalOf(k));
        }
        std::sort(sample.begin(), sample.end());
        finals_.swap(sample);
        solve();
    }
}

// ---------------------------------------------------------------------------
// Search: one decision, spread over many calls to step().
//   drawn == false: yes = take the discard,    no = draw from the deck
//   drawn == true:  yes = keep the drawn card, no = throw it away and turn up
//                   one of our own cards
// ---------------------------------------------------------------------------
class Search {
public:
    void start(const Table& t, int playouts, uint32_t seed) {
        t_ = t;
        want_ = playouts;
        done_ = 0;
        yes_ = no_ = 0.0;
        rng_.seed(seed);
        n_ = 0;
        for (int c = 0; c < kCards; ++c) if (!t.seen[c]) pool_[n_++] = c;
    }
    bool finished() const { return done_ >= want_; }
    // Runs until finished or until about `seconds` have passed.
    void step(double seconds) {
        const auto t0 = std::chrono::steady_clock::now();
        while (!finished()) {
            for (int i = 0; i < 50 && !finished(); ++i) playOne();
            if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() >= seconds) return;
        }
    }
    double yesChance() const { return done_ ? yes_ / done_ : 0.0; }
    double noChance() const { return done_ ? no_ / done_ : 0.0; }
    bool answer() const { return yes_ >= no_; }

private:
    void playOne() {
        const Strategy& st = Strategy::get();
        const int me = t_.current;
        // Both choices meet the same luck, which cuts the noise. Each play-out needs
        // a fresh seed: on the very last turn, taking the card uses up no random
        // numbers, so simply carrying on from there would repeat one outcome.
        const uint64_t luck = rng_.next();
        Rng rng;
        {
            rng.seed(luck);
            Playout p(t_, pool_, n_);
            p.noteFinished();
            p.endTurn(t_.offered);
            if (p.turnsLeft) { const int top = p.draw(rng); p.finish(top, rng, st); }
            yes_ += p.shareOf(me);
        }
        {
            rng.seed(luck);
            Playout p(t_, pool_, n_);
            p.noteFinished();
            if (t_.drawn) {
                p.endTurn(p.draw(rng));
                p.finish(t_.offered, rng, st);
            } else {
                p.forceDraw = true;   // then keep the card or not by the strategy
                p.finish(-1, rng, st);
            }
            no_ += p.shareOf(me);
        }
        ++done_;
    }

    Table t_;
    int pool_[kCards];
    int n_ = 0;
    int want_ = 0, done_ = 0;
    double yes_ = 0.0, no_ = 0.0;
    Rng rng_;
};

} // namespace ai
