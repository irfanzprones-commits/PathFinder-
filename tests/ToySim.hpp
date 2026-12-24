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

// Wave: an opening whose centre moves up and down with time (a moving obstacle).
struct MovingGap {
    double x0, x1, centre, half, amp, period, phase;
};
// A dash orb: a fresh (or buffered) press while touching it starts a straight flight that lasts
// while the button is held, at most until x reaches `stopX`.
struct DashOrb {
    double x, y, r, slope, stopX;
};

struct Level {
    enum class Kind { Cube, Ship, Platformer, Wave } kind = Kind::Cube;
    double endX = 600.0;
    double vx = 1.0;
    double jump = 1.0;
    double gravity = 0.0667;  // a jump lasts ~30 frames and peaks at ~7.5
    double ceiling = 30.0;    // ship
    std::vector<Spike> spikes;
    std::vector<Gap> corridor;
    std::vector<MovingGap> moving;
    std::vector<DashOrb> orbs;
    double waveSlope = 1.0;   // 2 = mini wave
    double startY = 0.0;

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
    bool fresh = false;   // the current press has not been used yet
    int dash = -1;        // orb being ridden
    uint32_t used = 0;    // bit per orb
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
        m_s.y = m_lvl.startY;
        m_s.onGround = m_lvl.startY <= 0;
        m_clean = true;
        m_pending = readyDelay;
    }

    pf::Obs step(pf::InputMask mask) override {
        if (m_pending > 0) steppedWhileBusy = true;
        ++steps;
        bool const was = pf::maskHas(m_s.held, pf::Button::Jump), is = pf::maskHas(mask, pf::Button::Jump);
        if (is && !was) m_s.fresh = true;
        if (!is) m_s.fresh = false;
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
        o.mode = m_lvl.kind == Level::Kind::Ship ? 1 : m_lvl.kind == Level::Kind::Wave ? 4 : 0;
        o.dashing = m_s.dash >= 0;
        o.buffered = !m_lvl.orbs.empty() && m_s.fresh;
        o.timed = !m_lvl.moving.empty();
        if (touching() >= 0) o.orb = pf::Orb::Dash;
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
    int touching() const {
        for (size_t i = 0; i < m_lvl.orbs.size(); ++i) {
            auto const& orb = m_lvl.orbs[i];
            if (!(m_s.used & (1u << i)) && std::fabs(m_s.x - orb.x) <= orb.r && std::fabs(m_s.y - orb.y) <= orb.r)
                return static_cast<int>(i);
        }
        return -1;
    }

    bool hiddenActive() const { return m_lvl.hidden && (m_clean || m_learned); }

    void physics(pf::InputMask mask) {
        auto& s = m_s;
        bool hold = pf::maskHas(mask, pf::Button::Jump);
        if (s.dash >= 0 && (!hold || s.x >= m_lvl.orbs[static_cast<size_t>(s.dash)].stopX)) {
            s.dash = -1;
            s.yVel = 0;
        }
        int const orb = touching();
        if (s.dash < 0 && orb >= 0 && s.fresh) {
            s.dash = orb;
            s.used |= 1u << orb;
            s.fresh = false;
            s.onGround = false;
        }
        if (s.dash >= 0) {
            s.x += m_lvl.vx;
            s.y += m_lvl.orbs[static_cast<size_t>(s.dash)].slope;
        } else switch (m_lvl.kind) {
            case Level::Kind::Wave: {
                double const v = m_lvl.vx * m_lvl.waveSlope;
                s.yVel = hold ? v : -v;
                s.y = std::clamp(s.y + s.yVel, 0.0, m_lvl.ceiling);
                s.x += m_lvl.vx;
                s.onGround = false;
                break;
            }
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
                    s.fresh = false;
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
        for (auto const& g : m_lvl.moving) {
            if (s.x < g.x0 || s.x >= g.x1) continue;
            double const c = g.centre + g.amp * std::sin(6.283185307179586 * (s.frame + g.phase) / g.period);
            if (std::fabs(s.y - c) > g.half) s.dead = true;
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
// Wave and dash levels, in the game's own scale (a block is 30, 1x speed is about 1.3 a frame).
// ------------------------------------------------------------------------------------------

inline Level waveBase() {
    Level l;
    l.kind = Level::Kind::Wave;
    l.vx = 1.3;
    l.ceiling = 240.0;
    l.startY = 105.0;
    return l;
}

// Narrow openings at changing heights.
inline Level tightWave(double half) {
    Level l = waveBase();
    double const c[] = {105, 135, 90, 150, 120, 75, 130, 100, 160, 115};
    for (int i = 0; i < 10; ++i) l.corridor.push_back({150.0 + i * 110.0, 180.0 + i * 110.0, c[i] - half, c[i] + half});
    l.endX = 1300;
    return l;
}

// A long flat slot that can only be crossed by clicking fast.
inline Level spamWave(double half) {
    Level l = waveBase();
    l.corridor.push_back({120, 900, 105 - half, 105 + half});
    l.endX = 1000;
    return l;
}

inline Level miniSpamWave() {
    Level l = spamWave(5);
    l.waveSlope = 2;
    return l;
}

// Openings that bob up and down.
inline Level movingWave() {
    Level l = waveBase();
    for (int i = 0; i < 8; ++i)
        l.moving.push_back({160.0 + i * 130.0, 200.0 + i * 130.0, 110, 9, 45, 190.0, i * 47.0});
    l.endX = 1250;
    return l;
}

// A pit too wide to jump: dash across it, and let go in time to pass under the low beam.
inline Level dashCube(double releaseFrom, double releaseTo) {
    Level l;
    l.vx = 1.3;
    l.jump = 3.0;
    l.gravity = 0.2;
    l.endX = releaseTo + 260;
    l.orbs = {{140, 15, 16, 0.0, 1e9}};
    l.spikes = {{125, releaseFrom - 125, 8}};
    // dashing into this kills; falling under it after letting go does not
    l.corridor = {};
    l.moving = {{releaseTo, releaseTo + 12, -40, 45, 0, 100, 0}};
    return l;
}

// Two dash orbs in a row: the second needs the button let go and pressed again.
inline Level chainDash() {
    Level l;
    l.vx = 1.3;
    l.jump = 3.0;
    l.gravity = 0.2;
    l.orbs = {{140, 15, 16, 0.4, 260}, {285, 40, 18, 0.0, 540}};
    l.spikes = {{125, 420, 8}};
    l.endX = 640;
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
