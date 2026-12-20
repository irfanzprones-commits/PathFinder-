// Toy side-scrolling worlds that implement pf::ISimulator, so the pathfinder can be tested without
// Geometry Dash.  They are deliberately GD-flavoured: a cube that auto-rejumps while the button is
// held, a ship that climbs while held, spikes that are lethal below a height, and a goal line.
#pragma once

#include "Search.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace toy {

struct Spike {
    double x, w, h;  // lethal while x in [x, x+w) and y < h
};
struct Gap {
    double x0, x1, lo, hi;  // ship: while x in [x0, x1) y must stay inside [lo, hi]
};

struct Level {
    enum class Kind { Cube, Ship, Platformer } kind = Kind::Cube;
    double endX = 600.0;
    double vx = 1.0;
    double jump = 1.0;
    double gravity = 0.0667;  // a jump lasts ~30 frames and peaks at ~7.5
    double ceiling = 30.0;    // ship
    std::vector<Spike> spikes;
    std::vector<Gap> corridor;

    // "Checkpoint restore loses something": a low hazard that only exists in runs that were never
    // restored from a snapshot (i.e. replays from the level start).
    bool hidden = false;
    Spike hiddenSpike{0, 0, 0};
};

struct State {
    uint32_t frame = 0;
    double x = 0, y = 0, yVel = 0;
    bool onGround = true;
    pf::InputMask held = 0;
    bool dead = false;
    bool completed = false;
};

class ToySim : public pf::ISimulator {
public:
    explicit ToySim(Level lvl) : m_lvl(std::move(lvl)) {}

    // knobs ---------------------------------------------------------------------------------
    int readyDelay = 0;                       // ready() answers false this many times after a reset
    uint64_t failAfterSteps = UINT64_MAX;     // failed() turns true after this many step() calls
    bool neverLearn = false;                  // hidden hazard stays invisible to restored runs

    // counters ------------------------------------------------------------------------------
    uint64_t steps = 0, saves = 0, restores = 0, resets = 0;
    bool steppedWhileBusy = false;

    Level const& level() const { return m_lvl; }
    State const& state() const { return m_s; }

    bool ready() override {
        if (m_pending > 0) {
            --m_pending;
            return false;
        }
        return true;
    }

    void resetToStart() override {
        ++resets;
        m_s = State{};
        m_clean = true;
        m_pending = readyDelay;
    }

    pf::Obs step(pf::InputMask mask) override {
        if (m_pending > 0) steppedWhileBusy = true;
        ++steps;
        m_s.held = mask;
        ++m_s.frame;
        if (!m_s.dead && !m_s.completed) physics(mask);
        return observe();
    }

    pf::Obs observe() override {
        pf::Obs o;
        o.frame = m_s.frame;
        o.x = m_s.x;
        o.y = m_s.y;
        o.yVel = m_s.yVel;
        o.percent = std::min(100.0, 100.0 * m_s.x / m_lvl.endX);
        o.speed = 1.0;
        o.size = 1.f;
        o.mode = m_lvl.kind == Level::Kind::Ship ? 1 : 0;
        o.onGround = m_s.onGround;
        o.held = m_s.held;
        o.dead = m_s.dead;
        o.completed = m_s.completed;
        return o;
    }

    pf::SnapPtr save() override {
        ++saves;
        return std::make_shared<State>(m_s);
    }

    void restore(pf::SnapPtr const& snap) override {
        ++restores;
        m_s = *static_cast<State const*>(snap.get());
        m_clean = false;
    }

    bool failed() const override { return steps >= failAfterSteps; }
    std::string errorMessage() const override { return failed() ? "toy sim exploded" : ""; }

private:
    bool hiddenActive() const { return m_lvl.hidden && (m_clean || m_learned); }

    void physics(pf::InputMask mask) {
        auto& s = m_s;
        bool hold = pf::maskHas(mask, pf::Button::Jump);
        switch (m_lvl.kind) {
            case Level::Kind::Cube:
            case Level::Kind::Platformer: {
                double dx = m_lvl.vx;
                if (m_lvl.kind == Level::Kind::Platformer) {
                    dx = pf::maskHas(mask, pf::Button::Right) ? m_lvl.vx
                         : pf::maskHas(mask, pf::Button::Left) ? -m_lvl.vx
                                                              : 0.0;
                }
                if (hold && s.onGround) {
                    s.yVel = m_lvl.jump;
                    s.onGround = false;
                }
                if (!s.onGround) {
                    s.yVel -= m_lvl.gravity;
                    s.y += s.yVel;
                    if (s.y <= 0) {
                        s.y = 0;
                        s.yVel = 0;
                        s.onGround = true;
                    }
                }
                s.x = std::max(0.0, s.x + dx);
                break;
            }
            case Level::Kind::Ship: {
                const double up = 0.05, down = 0.05, vmax = 0.6;
                s.yVel = std::clamp(s.yVel + (hold ? up : -down), -vmax, vmax);
                s.y += s.yVel;
                if (s.y < 0) {
                    s.y = 0;
                    s.yVel = 0;
                }
                if (s.y > m_lvl.ceiling) {
                    s.y = m_lvl.ceiling;
                    s.yVel = 0;
                }
                s.onGround = false;
                s.x += m_lvl.vx;
                break;
            }
        }

        for (auto const& sp : m_lvl.spikes) {
            if (s.x >= sp.x && s.x < sp.x + sp.w && s.y < sp.h) s.dead = true;
        }
        for (auto const& g : m_lvl.corridor) {
            if (s.x >= g.x0 && s.x < g.x1 && (s.y < g.lo || s.y > g.hi)) s.dead = true;
        }
        if (hiddenActive()) {
            auto const& h = m_lvl.hiddenSpike;
            if (s.x >= h.x && s.x < h.x + h.w && s.y < h.h) {
                s.dead = true;
                if (m_clean && !neverLearn) m_learned = true;  // "the model improves"
            }
        }
        if (!s.dead && s.x >= m_lvl.endX) s.completed = true;
    }

    Level m_lvl;
    State m_s;
    int m_pending = 0;
    bool m_clean = true;
    bool m_learned = false;
};

// ------------------------------------------------------------------------------------------
// Levels
// ------------------------------------------------------------------------------------------

inline Level simpleCube() {
    Level l;
    l.endX = 520;
    l.spikes = {{100, 4, 3}, {160, 4, 3}, {175, 4, 3}, {260, 8, 3}, {340, 3, 3},
                {346, 3, 3}, {352, 3, 3}, {430, 5, 3}};
    return l;
}

// Two spikes close together after a tall one: jumping for the first one too early lands inside
// the second one.
inline Level trapCube() {
    Level l;
    l.endX = 420;
    l.spikes = {{90, 4, 3}, {128, 4, 3}, {137, 4, 3}, {230, 4, 3}, {262, 4, 3}, {300, 4, 3}};
    return l;
}

inline Level shipCorridor() {
    Level l;
    l.kind = Level::Kind::Ship;
    l.endX = 520;
    l.corridor = {{100, 160, 9, 17}, {210, 270, 2, 9}, {320, 380, 18, 26}, {430, 480, 6, 14}};
    return l;
}

// A wall no jump can clear.
inline Level impossibleCube() {
    Level l;
    l.endX = 300;
    l.spikes = {{120, 4, 3}, {200, 6, 40}};
    return l;
}

inline Level platformerLevel() {
    Level l;
    l.kind = Level::Kind::Platformer;
    l.endX = 120;
    l.spikes = {{50, 4, 3}};
    return l;
}

// Deterministic pseudo random but always solvable: obstacles at least 45 frames apart, each of
// them clearable with a single jump.
inline Level randomCube(uint32_t seed) {
    uint64_t r = 0x9E3779B97F4A7C15ULL * (seed + 1);
    auto next = [&]() {
        r ^= r >> 12;
        r ^= r << 25;
        r ^= r >> 27;
        return static_cast<uint32_t>((r * 0x2545F4914F6CDD1DULL) >> 32);
    };
    Level l;
    double x = 80;
    int n = 5 + static_cast<int>(next() % 5);
    for (int i = 0; i < n; ++i) {
        double w = 3 + next() % 6;
        double h = 2 + next() % 3;
        l.spikes.push_back({x, w, h});
        x += w + 45 + next() % 30;
    }
    l.endX = x + 40;
    return l;
}

// ------------------------------------------------------------------------------------------
// Ground truth replay of a macro in a pristine sim.
// ------------------------------------------------------------------------------------------

struct ReplayResult {
    bool completed = false;
    bool died = false;
    uint32_t frame = 0;
    double percent = 0;
};

inline ReplayResult replay(Level const& lvl, pf::Macro const& macro, uint32_t extra = 800) {
    ToySim sim(lvl);
    sim.resetToStart();
    pf::MaskCursor cur(macro);
    ReplayResult r;
    uint32_t limit = macro.lastFrame() + extra;
    for (uint32_t f = 0; f < limit; ++f) {
        pf::Obs o = sim.step(cur.at(f));
        r.frame = f + 1;
        r.percent = o.percent;
        if (o.dead) {
            r.died = true;
            return r;
        }
        if (o.completed) {
            r.completed = true;
            return r;
        }
    }
    return r;
}

}  // namespace toy
