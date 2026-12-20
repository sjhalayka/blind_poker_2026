// Layout, textures and drawing for Blind Poker, reconstructed from
// hp_glut.exe. Every quad below corresponds to a glBegin(GL_QUADS) block in
// the original, with the same vertex order, colours and texture coordinates.
#include "game.hpp"

#include "GL/freeglut.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "tga.hpp"

namespace {

constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
constexpr double kPi = 3.14159265358979323846;

void setQuadUV(float* uv, float u0, float v0, float u1, float v1) {
    // Order used throughout the original: (u0,v0) (u0,v1) (u1,v1) (u1,v0)
    uv[0] = u0; uv[1] = v0;
    uv[2] = u0; uv[3] = v1;
    uv[4] = u1; uv[5] = v1;
    uv[6] = u1; uv[7] = v0;
}

bool loadFromSearchPath(const char* name, TgaImage& img) {
    const std::string candidates[] = {
        std::string(name),
        std::string("assets/") + name,
        std::string("../assets/") + name,
        std::string("../") + name,
        std::string("./") + name,
    };
    for (const auto& path : candidates)
        if (loadTga(path, img)) return true;
    return false;
}

} // namespace

// ---------------------------------------------------------------------------
// Textures and atlas coordinates (0x409d20)
// ---------------------------------------------------------------------------
bool Game::loadTextures() {
    TgaImage cardImg, rankImg, fontImg;
    if (!loadFromSearchPath("card_texture.tga", cardImg)) return false;
    if (!loadFromSearchPath("rank_texture.tga", rankImg)) return false;
    if (!loadFromSearchPath("font_texture.tga", fontImg)) return false;
    cardTex_ = createTexture(cardImg.width, cardImg.height, cardImg.rgba.data());
    rankTex_ = createTexture(rankImg.width, rankImg.height, rankImg.rgba.data());
    // Menu font: drawn at many sizes, so it gets mipmaps.
    fontTex_ = createTexture(fontImg.width, fontImg.height, fontImg.rgba.data());
    glBindTexture(GL_TEXTURE_2D, fontTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);

    // Card faces: 8x8 grid of 1/8 tiles, card n at column n%8, row n/8.
    for (int c = 0; c < 52; ++c) {
        float u0 = (c % 8) * 0.125f, v0 = (c / 8) * 0.125f;
        setQuadUV(cardUV_[c], u0, v0, u0 + 0.125f, v0 + 0.125f);
    }
    setQuadUV(backUV_, 0.5f, 0.75f, 0.625f, 0.875f);     // tile 52: card back
    setQuadUV(tableUV_, 0.625f, 0.75f, 0.75f, 0.875f);   // tile 53: empty slot
    setQuadUV(glareUV_, 0.75f, 0.75f, 0.875f, 0.875f);   // tile 54: white glare / highlight
    setQuadUV(shadowUV_, 0.875f, 0.75f, 1.0f, 0.875f);   // tile 55: shadow
    for (int i = 0; i < 5; ++i)                          // "1P".."5P" tags
        setQuadUV(tagUV_[i], i * 0.09375f, 0.875f, i * 0.09375f + 0.09375f, 0.9375f);
    for (int i = 0; i < 10; ++i)                         // hand-name labels, ROYAL FLUSH first
        setQuadUV(rankUV_[i], 0.0f, i * 0.0625f, 0.375f, i * 0.0625f + 0.0625f);
    return true;
}

void Game::freeTextures() {
    if (cardTex_) glDeleteTextures(1, &cardTex_);
    if (rankTex_) glDeleteTextures(1, &rankTex_);
    if (fontTex_) glDeleteTextures(1, &fontTex_);
    cardTex_ = rankTex_ = fontTex_ = 0;
}

// ---------------------------------------------------------------------------
// Camera and table layout (0x403b90). The table is 6.5 x 8.25 card units in
// portrait windows and rotates to 8.25 x 6.5 in landscape ones.
// ---------------------------------------------------------------------------
void Game::reshape(int w, int h) {
    winW_ = w < 1 ? 1 : w;
    winH_ = h < 1 ? 1 : h;
    glViewport(0, 0, winW_, winH_);
    computeLayout();
}

void Game::computeLayout() {
    const float fw = (float)winW_, fh = (float)winH_;
    const float aspect = fw / fh;
    if (winW_ > winH_) {
        portrait_ = 0;
        fovX_ = 45.0f;
        fovY_ = (float)((fh / fw) * 45.0);
    } else {
        portrait_ = 1;
        fovY_ = 45.0f;
        fovX_ = (float)(45.0 * aspect);
    }

    // The table always keeps its upright 6.5 x 8.25 card-unit layout (players are
    // rows, piles at the bottom) and is scaled to fill 90% of whichever window
    // dimension is the limiting one. The original rotated it to 8.25 x 6.5 in
    // landscape windows; this port deliberately does not.
    const float tableW = 6.5f, tableH = 8.25f;
    const float t = (float)std::tan(fovY_ * kDegToRad * 0.5);
    if (aspect < tableW / tableH)       // window narrower than the table: fit width
        scale_ = (float)((2.0f * aspect * t) / tableW * 0.9);
    else                                // otherwise fit height
        scale_ = (float)((2.0f * t) / tableH * 0.9);
    const float S = scale_;
    halfW_ = (float)(tableW * S * 0.5);
    halfH_ = (float)(tableH * S * 0.5);
    halfCard_ = (float)(S * 0.5);

    // Players are rows, player 4 (unused with 4 players) at the top. Row 0 (just
    // above the piles) is the local player's seat; in a network game the other
    // seats follow in turn order going up, so everyone sees their own hand at
    // the bottom. With localSeat_ = 0 this is exactly the original layout.
    const float step = (float)(S * 1.25);
    Vec3 rows[5][5];
    float x = (float)(S * 0.75) - halfW_;
    float y = halfH_ - (float)(S * 0.75);
    for (int i = 0; i < 5; ++i) { rows[4][i] = {x, y, 0.0f}; x += step; }
    for (int r = 3; r >= 0; --r)
        for (int i = 0; i < 5; ++i)
            rows[r][i] = {rows[r + 1][i].x, rows[r + 1][i].y - step, 0.0f};
    const float gap = (float)(S * 0.25);
    for (int i = 0; i < 5; ++i) rows[0][i].y -= gap;
    for (int p = 0; p < 5; ++p) {
        const int row = p >= kSeats ? p : (p - localSeat_ + kSeats) % kSeats;
        for (int i = 0; i < 5; ++i) slots_[p * 5 + i] = rows[row][i];
    }
    const float pileY = rows[0][0].y - (float)(S * 1.5);
    slots_[kDiscardSlot] = {-S, pileY, 0.0f};
    slots_[kDeckSlot] = {S, pileY, 0.0f};

    // Projection exactly as the original: perspective + lookAt from z = 1.
    Mat4 proj = Mat4::perspective(fovY_, (double)winW_ / (double)winH_, 0.1, 1.1);
    Mat4 view = Mat4::lookAt(0, 0, 1, 0, 0, 0, 0, 1, 0);
    tableProj_ = proj * view;
    gfx_.setProjection(tableProj_);
    gfx_.loadIdentity();
}

// ---------------------------------------------------------------------------
// Highlight square around a slot (glare tile tinted by colour)
// ---------------------------------------------------------------------------
void Game::drawHighlight(int slot, float z, float r, float g, float b, float a) {
    const float S = scale_;
    const float e = (float)(halfCard_ * 0.6 * 2.0);  // 0.6 * S
    const float f = (float)(S * 0.6);
    gfx_.pushMatrix();
    gfx_.translate(slots_[slot].x, slots_[slot].y, slots_[slot].z);
    gfx_.begin();
    gfx_.color(r, g, b, a);
    gfx_.texCoord(glareUV_[0], glareUV_[1]); gfx_.vertex(-e, f, z);
    gfx_.texCoord(glareUV_[2], glareUV_[3]); gfx_.vertex(-e, -f, z);
    gfx_.texCoord(glareUV_[4], glareUV_[5]); gfx_.vertex(e, -f, z);
    gfx_.texCoord(glareUV_[6], glareUV_[7]); gfx_.vertex(e, f, z);
    gfx_.end();
    gfx_.popMatrix();
}

// ---------------------------------------------------------------------------
// One card with its move/flip animation (0x406f90). Returns 1 while moving.
// ---------------------------------------------------------------------------
int Game::drawCard(int card, float now, int raiseDiscard, int raiseDeck) {
    const float S = scale_;
    const float h = halfCard_;
    float zOff = 0.0f;
    if (raiseDiscard == 1 && discardCount_ > 0 && card == discard_[discardCount_ - 1]) zOff = 0.0f + S;
    if (raiseDeck == 1 && deckCount_ > 0 && card == deck_[deckCount_]) zOff = S + zOff;

    CardAnim& a = cards_[card];
    const float end = a.start + a.duration;
    float angle, x, y, z;
    int moving;
    if (end < now) {
        moving = 0;
        angle = a.rotEnd;
        x = slots_[a.toSlot].x;
        y = slots_[a.toSlot].y;
        z = slots_[a.toSlot].z + zOff;
        a.done = 1;
    } else {
        moving = 1;
        float t = 1.0f - (end - now) / a.duration;
        // The original evaluates pow(t, 2/3) here; before a card's start time t is
        // negative, the result is NaN and the card is simply not visible.
        if (t < 0.0f) return moving;
        float p = (float)std::pow((double)t, 2.0 / 3.0);
        angle = a.rotEnd * p + a.rotStart * (1.0f - p);
        const Vec3& to = slots_[a.toSlot];
        const Vec3& from = slots_[a.fromSlot];
        x = to.x * p + from.x * (1.0f - p);
        y = to.y * p + from.y * (1.0f - p);
        z = (float)std::sin(p * kPi) * a.wobble;
        if (p > 0.5f && zOff > z) z = zOff;
    }
    if (angle < 0.0f) angle = 0.0f;
    else if (angle > 180.0f) angle = 180.0f;

    gfx_.enableBlend();
    gfx_.enableTexture(cardTex_);

    // Shadow on the table while the card is lifted.
    if (z > (float)(S * 0.0001)) {
        float sx = (float)std::fabs(std::cos(angle * kDegToRad));
        float fade = (float)(1.0 - z / (S * 4.0));
        gfx_.pushMatrix();
        gfx_.translate(x, y, 0.0f);
        gfx_.scale(sx, 1.0f, 1.0f);
        gfx_.begin();
        gfx_.color(1, 1, 1, (float)(sx * 0.5 * fade + 0.1));
        gfx_.texCoord(shadowUV_[0], shadowUV_[1]); gfx_.vertex(-h, (float)(S * 0.5), 0);
        gfx_.texCoord(shadowUV_[2], shadowUV_[3]); gfx_.vertex(-h, (float)(S * -0.5), 0);
        gfx_.texCoord(shadowUV_[4], shadowUV_[5]); gfx_.vertex(h, (float)(S * -0.5), 0);
        gfx_.texCoord(shadowUV_[6], shadowUV_[7]); gfx_.vertex(h, (float)(S * 0.5), 0);
        gfx_.end();
        gfx_.popMatrix();
    }

    gfx_.pushMatrix();
    gfx_.translate(x, y, z);
    gfx_.rotate((float)(360.0 - angle), 0.0f, 1.0f, 0.0f);
    gfx_.begin();
    // Face (wound clockwise, so it is visible once the card is turned 180 degrees).
    gfx_.color(1, 1, 1, 1);
    // A joiner only learns a card's face once it is turned up (faceOf = -1 before).
    const int face = faceOf(card);
    const float* uv = face >= 0 ? cardUV_[face] : backUV_;
    gfx_.texCoord(uv[0], uv[1]); gfx_.vertex(h, (float)(S * 0.5), 0);
    gfx_.texCoord(uv[2], uv[3]); gfx_.vertex(h, (float)(S * -0.5), 0);
    gfx_.texCoord(uv[4], uv[5]); gfx_.vertex(-h, (float)(S * -0.5), 0);
    gfx_.texCoord(uv[6], uv[7]); gfx_.vertex(-h, (float)(S * 0.5), 0);
    // Back.
    gfx_.color(1, 1, 1, 1);
    gfx_.texCoord(backUV_[0], backUV_[1]); gfx_.vertex(-h, (float)(S * 0.5), 0);
    gfx_.texCoord(backUV_[2], backUV_[3]); gfx_.vertex(-h, (float)(S * -0.5), 0);
    gfx_.texCoord(backUV_[4], backUV_[5]); gfx_.vertex(h, (float)(S * -0.5), 0);
    gfx_.texCoord(backUV_[6], backUV_[7]); gfx_.vertex(h, (float)(S * 0.5), 0);
    // White flash that peaks when the card is edge-on (90 degrees).
    double g = angle < 180.0f ? std::fabs(angle - 90.0) / 90.0 : std::fabs(angle - 270.0) / 90.0;
    float glare = (float)(1.0 - std::pow(g, 1.0 / 3.0));
    gfx_.color(1, 1, 1, glare);
    const float hs = (float)(S * 0.5);
    gfx_.texCoord(glareUV_[0], glareUV_[1]); gfx_.vertex(-hs, hs, 0);
    gfx_.texCoord(glareUV_[2], glareUV_[3]); gfx_.vertex(-hs, -hs, 0);
    gfx_.texCoord(glareUV_[4], glareUV_[5]); gfx_.vertex(hs, -hs, 0);
    gfx_.texCoord(glareUV_[6], glareUV_[7]); gfx_.vertex(hs, hs, 0);
    gfx_.texCoord(glareUV_[0], glareUV_[1]); gfx_.vertex(hs, hs, 0);
    gfx_.texCoord(glareUV_[2], glareUV_[3]); gfx_.vertex(hs, -hs, 0);
    gfx_.texCoord(glareUV_[4], glareUV_[5]); gfx_.vertex(-hs, -hs, 0);
    gfx_.texCoord(glareUV_[6], glareUV_[7]); gfx_.vertex(-hs, hs, 0);
    gfx_.end();
    gfx_.popMatrix();

    gfx_.disableTexture();
    gfx_.disableBlend();
    return moving;
}

// ---------------------------------------------------------------------------
// Whole frame (0x407910)
// ---------------------------------------------------------------------------
void Game::render(float now) {
    const float S = scale_;
    const float hw = halfW_, hh = halfH_;
    gfx_.pushMatrix();

    // Felt.
    gfx_.disableTexture();
    gfx_.disableBlend();
    gfx_.begin();
    gfx_.color(0.388235f, 0.623529f, 0.192156f);
    gfx_.vertex(hw, hh, 0);
    gfx_.vertex(-hw, hh, 0);
    gfx_.vertex(-hw, -hh, 0);
    gfx_.vertex(hw, -hh, 0);
    gfx_.end();

    // Two-tone frame around the felt.
    const float e = (float)(S * 0.03125);
    gfx_.begin();
    gfx_.color(1.0f, 0.713726f, 0.337255f);
    gfx_.vertex(e - hw, hh - e, 0);
    gfx_.vertex(hw - e, hh - e, 0);
    gfx_.vertex(hw + e, hh + e, 0);
    gfx_.vertex(-hw - e, hh + e, 0);
    gfx_.color(1.0f, 0.917647f, 0.517647f);
    gfx_.vertex(-hw - e, hh + e, 0);
    gfx_.vertex(-hw - e, -hh - e, 0);
    gfx_.vertex(e - hw, e - hh, 0);
    gfx_.vertex(e - hw, hh - e, 0);
    gfx_.color(1.0f, 0.713726f, 0.337255f);
    gfx_.vertex(hw - e, e - hh, 0);
    gfx_.vertex(e - hw, e - hh, 0);
    gfx_.vertex(-hw - e, -hh - e, 0);
    gfx_.vertex(hw + e, -hh - e, 0);
    gfx_.color(1.0f, 0.917647f, 0.517647f);
    gfx_.vertex(hw + e, -hh - e, 0);
    gfx_.vertex(hw + e, hh + e, 0);
    gfx_.vertex(hw - e, hh - e, 0);
    gfx_.vertex(hw - e, e - hh, 0);
    gfx_.end();

    gfx_.enableBlend();
    gfx_.enableTexture(cardTex_);

    // Faint outline for every card position.
    for (int s = 0; s < 27; ++s) {
        gfx_.pushMatrix();
        gfx_.translate(slots_[s].x, slots_[s].y, slots_[s].z);
        gfx_.begin();
        gfx_.color(1, 1, 1, 0.2f);
        gfx_.texCoord(tableUV_[0], tableUV_[1]); gfx_.vertex(-halfCard_, (float)(S * 0.5), 0);
        gfx_.texCoord(tableUV_[2], tableUV_[3]); gfx_.vertex(-halfCard_, (float)(-S * 0.5), 0);
        gfx_.texCoord(tableUV_[4], tableUV_[5]); gfx_.vertex(halfCard_, (float)(-S * 0.5), 0);
        gfx_.texCoord(tableUV_[6], tableUV_[7]); gfx_.vertex(halfCard_, (float)(S * 0.5), 0);
        gfx_.end();
        gfx_.popMatrix();
    }

    bool allDone = true;
    for (int i = 0; i < 52; ++i)
        if (cards_[i].done == 0) { allDone = false; break; }

    // Which pile card is "in hand" and should hover.
    int raiseDiscard = 0, raiseDeck = 0;
    if (state_ == 2) raiseDeck = 1;
    else if (state_ == 3) {
        if (discardChoice_ == 1) raiseDiscard = 1;
        else if (deckChoice_ == 1) raiseDeck = 1;
    }

    if (allDone) {
        const float cycle = (float)std::fmod((double)now, 2.0);
        const float pulse = (float)((std::sin(cycle * 6.28319 * 0.5) + 1.0) * 0.5);
        // Red while a computer player is thinking, green when it is your move,
        // blue while another human player (network game) is deciding.
        float hr, hg, hb = 0.0f;
        if (playerType_[current_] == 1) { hr = 1.0f; hg = 0.0f; }
        else if (current_ == localSeat_ || mode_ == Mode::Local) { hr = 0.0f; hg = 1.0f; }
        else { hr = 0.2f; hg = 0.55f; hb = 1.0f; }

        // The original runs this block once per hand position, so the pile
        // highlights are drawn five times on top of each other.
        for (int i = 0; i < 5; ++i) {
            const int handSlot = current_ * 5 + i;
            const int card = hand_[handSlot];
            const bool handHint = card != -1 && faceDown_[handSlot] == 1 && cards_[card].done == 1;
            if (state_ == 1) {
                drawHighlight(kDiscardSlot, 0.0f, hr, hg, hb, pulse);
                drawHighlight(kDeckSlot, 0.0f, hr, hg, hb, pulse);
            } else if (state_ == 2) {
                drawHighlight(kDiscardSlot, 0.0f, hr, hg, hb, pulse);
                drawHighlight(kDeckSlot, S, 1.0f, kHeldGreen, 0.0f, 1.0f);
                if (handHint) drawHighlight(handSlot, 0.0f, hr, hg, hb, pulse);
            } else if (state_ == 3) {
                if (discardChoice_ == 1) drawHighlight(kDiscardSlot, S, 1.0f, kHeldGreen, 0.0f, 1.0f);
                else if (deckChoice_ == 1) drawHighlight(kDeckSlot, S, 1.0f, kHeldGreen, 0.0f, 1.0f);
                if (handHint) drawHighlight(handSlot, 0.0f, hr, hg, hb, pulse);
            }
        }

        if (state_ == 5) {
            // Gold band behind the winning hand(s) with a light sweeping across it.
            const float sweep = (float)(std::fmod((double)now, 4.0) * 0.25);
            for (int p = 0; p < numPlayers_; ++p) {
                if (results_[p].place != 1) continue;
                float c[4][3];  // corners: 0 top-left, 1 bottom-left, 2 bottom-right, 3 top-right
                for (auto& k : c) { k[0] = 1.0f; k[1] = 0.843137f; k[2] = 0.0980392f; }
                auto mix = [](float* k, double s) {
                    k[0] = (float)(s + (1.0 - s));
                    k[1] = (float)(0.843137 * (1.0 - s) + s);
                    k[2] = (float)(0.0980392 * (1.0 - s) + s);
                };
                float u = cycle;
                if (u <= 0.75f) {
                    u = (float)(u / 0.75);
                    if (u <= 0.5f) {
                        mix(c[1], std::sin(u * 6.28319));
                        if (!(u < 0.25f)) {
                            double s2 = std::sin((u - 0.25) * 6.28319);
                            mix(c[0], s2);
                            mix(c[2], s2);
                        }
                    } else {
                        if (!(u > 0.75f)) {
                            double s2 = std::sin((u - 0.25) * 6.28319);
                            mix(c[0], s2);
                            mix(c[2], s2);
                        }
                        mix(c[3], std::sin((u - 0.5) * 6.28319));
                    }
                }
                auto swap3 = [](float* a, float* b) {
                    for (int k = 0; k < 3; ++k) std::swap(a[k], b[k]);
                };
                if (sweep > 0.5f) { swap3(c[0], c[1]); swap3(c[2], c[3]); }
                else { swap3(c[0], c[3]); swap3(c[1], c[2]); }

                const Vec3& mid = slots_[p * 5 + 2];
                const float outer = (float)(S * 0.06875 + S * 0.55);
                const float inner = (float)(S * 0.55);
                const float wide = (float)(S * 44.0);
                gfx_.pushMatrix();
                gfx_.translate(mid.x, mid.y, mid.z);
                gfx_.begin();
                gfx_.color(0.2f, 0.2f, 0.2f, 1.0f);
                gfx_.texCoord(glareUV_[0], glareUV_[1]); gfx_.vertex(-wide, outer, 0);
                gfx_.texCoord(glareUV_[2], glareUV_[3]); gfx_.vertex(-wide, -outer, 0);
                gfx_.texCoord(glareUV_[4], glareUV_[5]); gfx_.vertex(wide, -outer, 0);
                gfx_.texCoord(glareUV_[6], glareUV_[7]); gfx_.vertex(wide, outer, 0);
                gfx_.color(c[0][0], c[0][1], c[0][2], 1.0f);
                gfx_.texCoord(glareUV_[0], glareUV_[1]); gfx_.vertex(-wide, inner, 0);
                gfx_.color(c[1][0], c[1][1], c[1][2], 1.0f);
                gfx_.texCoord(glareUV_[2], glareUV_[3]); gfx_.vertex(-wide, -inner, 0);
                gfx_.color(c[2][0], c[2][1], c[2][2], 1.0f);
                gfx_.texCoord(glareUV_[4], glareUV_[5]); gfx_.vertex(wide, -inner, 0);
                gfx_.color(c[3][0], c[3][1], c[3][2], 1.0f);
                gfx_.texCoord(glareUV_[6], glareUV_[7]); gfx_.vertex(wide, inner, 0);
                gfx_.end();
                gfx_.popMatrix();
            }
        }
    }

    gfx_.disableTexture();
    gfx_.disableBlend();

    // Cards: resting ones first, moving ones last so they pass over the rest.
    // Only the top two cards of the deck and of the discard pile are drawn.
    for (int pass = 0; pass < 2; ++pass) {
        const int wantDone = pass == 0 ? 1 : 0;
        auto drawIf = [&](int card) {
            if (card >= 0 && cards_[card].done == wantDone) drawCard(card, now, raiseDiscard, raiseDeck);
        };
        if (deckCount_ == 1) drawIf(deck_[1]);
        else if (deckCount_ > 1) { drawIf(deck_[deckCount_ - 1]); drawIf(deck_[deckCount_]); }
        if (discardCount_ == 1) drawIf(discard_[0]);
        else if (discardCount_ > 1) { drawIf(discard_[discardCount_ - 2]); drawIf(discard_[discardCount_ - 1]); }
        for (int s = 0; s < 25; ++s)
            if (hand_[s] != -1) drawIf(hand_[s]);
    }

    gfx_.enableBlend();
    gfx_.enableTexture(cardTex_);

    // "1P".."4P" tags; the active player (or the winner) is fully opaque.
    for (int p = 0; p < numPlayers_; ++p) {
        float alpha = 0.25f;
        bool lit;
        if (state_ == 5) lit = results_[p].place == 1;
        else if (state_ == kStateLobby) lit = p == 0 || seatTaken_[p];  // seats already filled
        else if (state_ == kStateIdle) lit = false;                      // no game yet
        else lit = p == current_;
        if (lit) alpha = 1.0f;
        const Vec3& first = slots_[p * 5];
        gfx_.pushMatrix();
        gfx_.translate((float)(first.x - S * 0.35), (float)(first.y + S * 0.5), first.z);
        gfx_.begin();
        gfx_.color(1, 1, 1, alpha);
        const float tx = (float)(S * 0.5 * 0.75), ty = (float)(S * 0.5 * 0.5);
        gfx_.texCoord(tagUV_[p][0], tagUV_[p][1]); gfx_.vertex(-tx, ty, 0);
        gfx_.texCoord(tagUV_[p][2], tagUV_[p][3]); gfx_.vertex(-tx, -ty, 0);
        gfx_.texCoord(tagUV_[p][4], tagUV_[p][5]); gfx_.vertex(tx, -ty, 0);
        gfx_.texCoord(tagUV_[p][6], tagUV_[p][7]); gfx_.vertex(tx, ty, 0);
        gfx_.end();
        gfx_.popMatrix();
    }

    // Hand names once the game is over.
    if (state_ == 5) {
        gfx_.enableTexture(rankTex_);
        for (int p = 0; p < numPlayers_; ++p) {
            float alpha = results_[p].place == 1 ? 1.0f : 0.25f;
            const Vec3& last = slots_[p * 5 + 4];
            int label = 9 - results_[p].rank;
            if (label < 0 || label > 9) continue;
            const float* uv = rankUV_[label];
            gfx_.pushMatrix();
            gfx_.translate((float)(last.x - S + S * 0.15), (float)(last.y + S * 0.5), last.z);
            gfx_.begin();
            gfx_.color(1, 1, 1, alpha);
            const float lx = (float)(S * 1.5), ly = (float)(S * 0.5 * 0.5);
            gfx_.texCoord(uv[0], uv[1]); gfx_.vertex(-lx, ly, 0);
            gfx_.texCoord(uv[2], uv[3]); gfx_.vertex(-lx, -ly, 0);
            gfx_.texCoord(uv[4], uv[5]); gfx_.vertex(lx, -ly, 0);
            gfx_.texCoord(uv[6], uv[7]); gfx_.vertex(lx, ly, 0);
            gfx_.end();
            gfx_.popMatrix();
        }
    }

    gfx_.disableTexture();
    gfx_.disableBlend();
    gfx_.popMatrix();

    // Menus, the lobby panel and the status bar go on top (game_menu.cpp).
    renderOverlay(now);
}
