#include "Search.hpp"

#include <algorithm>
#include <cmath>

namespace pf {

namespace {
constexpr uint32_t kDeathsBeforeJumpBack = 40;
constexpr uint32_t kDeathsBeforeFinerSteps = 600;
constexpr uint32_t kDeathsBeforeGivingUp = 30000;
constexpr uint32_t kFramesPerCheckpoint = 24;
constexpr uint32_t kShipDeathsBeforeFiner = 1500;
constexpr uint32_t kShipDeathsBeforeLookahead = 300;  // ShipLook::WhenStuck
constexpr uint32_t kShipDeathsBeforeTaps = 5000;
constexpr double kShipLookAhead = 16.0;  // frames; larger = gentler steering
}  // namespace

PracticeSearch::PracticeSearch(ISimulator& sim, SearchOptions opt) : m_sim(sim), m_opt(std::move(opt)) {
    if (m_opt.chunk < 1) m_opt.chunk = 1;
}

void PracticeSearch::begin(SnapPtr startSnap, uint32_t startFrame, InputMask held, Obs startObs) {
    m_startSnap = std::move(startSnap);
    m_startFrame = startFrame;
    m_heldAtStart = held;
    m_startObs = startObs;
    m_step = m_opt.chunk;
    m_stats = SearchStats{};
    m_debugNodes.clear();
    m_failure.clear();
    m_best.clear();
    m_bestObs = startObs;
    m_bestFrame = startFrame;
    m_bestScore = m_opt.platformer ? startObs.x : static_cast<double>(startFrame);
    m_state = State::Running;
    m_shipLevel = 0;
    startPass();
}

void PracticeSearch::cancel() {
    if (m_state == State::Running) m_state = State::Cancelled;
}

PracticeSearch::ShipPlan PracticeSearch::shipPlan() const {
    ShipPlan plans[4];
    uint32_t n = 0;
    if (m_opt.shipLookahead == ShipLook::Always) plans[n++] = ShipPlan::Lookahead;
    if (m_opt.shipRule) plans[n++] = ShipPlan::Rule;
    if (m_opt.shipLookahead == ShipLook::WhenStuck) plans[n++] = ShipPlan::Lookahead;
    if (m_opt.shipRule) plans[n++] = ShipPlan::FineRule;
    return m_shipLevel < n ? plans[m_shipLevel] : ShipPlan::Taps;
}

// The order matters: the first option is what gets played when nothing is wrong.
PracticeSearch::Choice PracticeSearch::makeChoice(Obs const& o, uint32_t frame, InputMask prev, double vy) const {
    Choice c;
    c.frame = frame;
    c.step = m_step;
    c.vy = vy;
    c.start = o;
    auto add = [&](InputMask m) {
        if (std::find(c.options.begin(), c.options.end(), m) == c.options.end()) c.options.push_back(m);
    };
    InputMask const J = maskBit(Button::Jump), L = maskBit(Button::Left), R = maskBit(Button::Right);
    // Ship, wave and robot are steered by holding, so they keep doing what they were doing.
    // Everything else is tapped, so it lets go unless that dies.
    bool const holds = o.mode == 1 || o.mode == 4 || o.mode == 5;
    bool const ship = o.mode == 1 && !m_opt.platformer && m_opt.allowed.empty();
    ShipPlan const plan = shipPlan();
    if (ship && plan == ShipPlan::Lookahead) {
        c.look = true;
        c.step = std::max(m_opt.shipSegment, m_opt.lookMinSegment);
        resetBranches(c, prev);
        return c;
    }
    if (ship && (plan == ShipPlan::Rule || plan == ShipPlan::FineRule)) {
        uint32_t const rule = plan == ShipPlan::FineRule ? 1 : 0;
        c.ship = true;
        c.step = std::max<uint32_t>(4, m_opt.shipSegment >> rule);
        c.tick = rule == 0 ? 4 : 2;
        // Keep flying at the same height if possible, then try further and further away.
        double base = o.y;
        if (!m_path.empty() && m_path.back().ship) base = m_path.back().targets[m_path.back().next - 1];
        double const s = m_opt.shipSpacing / (rule + 1);
        for (double k : {0.0, 1.0, -1.0, 2.0, -2.0, 4.0, -4.0, 6.0, -6.0}) c.targets.push_back(base + k * s);
        return c;
    }
    if (!m_opt.allowed.empty()) {
        add(holds ? prev : InputMask{0});
        add(prev);
        for (InputMask m : m_opt.allowed) add(m);
    } else if (m_opt.platformer) {
        for (InputMask m : {R, static_cast<InputMask>(R | J), InputMask{0}, J, L, static_cast<InputMask>(L | J)}) add(m);
    } else {
        add(holds ? prev : InputMask{0});
        add(static_cast<InputMask>((holds ? prev : InputMask{0}) ^ J));
    }
    return c;
}

void PracticeSearch::startPass() {
    m_stats.stepSize = m_step;
    m_path.clear();
    m_path.push_back(makeChoice(m_startObs, m_startFrame, m_heldAtStart, 0));
    m_checkpoints.assign(1, Checkpoint{0, m_startSnap});
    m_seen.clear();
    m_simDepth = 0;
    m_needRestore = true;
    m_at.reset();
    m_deathsStuck = m_passStuck = m_sinceBest = m_shipStuck = m_arcStuck = 0;
    m_jumpFrames = 48;
}

void PracticeSearch::popChoice(bool forget) {
    // A choice abandoned by jumping back was not proven bad, so its state may be visited again.
    if (forget) m_seen.erase(m_path.back().key);
    m_path.pop_back();
    while (m_checkpoints.size() > 1 && m_checkpoints.back().depth >= m_path.size()) m_checkpoints.pop_back();
}

void PracticeSearch::jumpBack() {
    while (m_path.size() > 1 && m_path.back().frame + m_jumpFrames > m_bestFrame) popChoice(true);
    m_jumpFrames = std::min<uint32_t>(m_jumpFrames * 2, 960);
    m_deathsStuck = 0;
    ++m_stats.restarts;
    m_needRestore = true;
}

void PracticeSearch::debugRow(Obs const& o, uint32_t frame, InputMask mask, NodeStatus st) {
    if (!m_opt.debug || m_debugNodes.size() >= m_opt.debugMaxRows) return;
    DebugNode d;
    d.id = static_cast<uint32_t>(m_debugNodes.size() + 1);
    d.round = m_opt.round;
    d.layer = static_cast<uint32_t>(m_path.size());
    d.frame = frame;
    d.x = o.x;
    d.y = o.y;
    d.yVel = o.yVel;
    d.mode = o.mode;
    d.flipped = o.flipped;
    d.mask = mask;
    d.status = st;
    m_debugNodes.push_back(d);
}

// The ship rule: where will I be shortly?  Below the target: go up.  Above: go down.
// Holding means up, or down when gravity is flipped.
InputMask PracticeSearch::steer(double target, double y, double vy, bool flipped) {
    bool const up = y + vy * kShipLookAhead < target;
    return up != flipped ? maskBit(Button::Jump) : InputMask{0};
}

// The game repeats itself: if this height would press the same buttons as an earlier flight at
// every decision of that flight, it flies the same path and ends the same way.
bool PracticeSearch::sameAsEarlier(Choice const& c, double target) {
    for (auto const& flight : c.flown) {
        bool same = true;
        for (auto const& t : flight) {
            if (steer(target, t.y, t.vy, t.flipped) != t.mask) {
                same = false;
                break;
            }
        }
        if (same) return true;
    }
    return false;
}

// Plays one choice.  `again` repeats exactly what was pressed the first time.
Obs PracticeSearch::play(Choice& c, bool again) {
    m_at.reset();
    Obs o = c.start;
    double vy = c.vy, lastY = c.start.y;
    InputMask mask = 0;
    uint32_t const limit = again ? c.len : c.step;
    size_t at = 0;
    if (!again) c.inputs.clear();
    std::vector<Tick> flight;
    for (uint32_t i = 0; i < limit; ++i) {
        uint32_t const frame = c.frame + i;
        if (again) {
            while (at < c.inputs.size() && c.inputs[at].frame <= frame) mask = c.inputs[at++].mask;
        } else if (!c.ship) {
            mask = c.options[c.next - 1];
        } else if (i % c.tick == 0) {
            if (i > 0) vy = (o.y - lastY) / c.tick;
            lastY = o.y;
            mask = steer(c.targets[c.next - 1], o.y, vy, o.flipped);
            flight.push_back(Tick{o.y, vy, o.flipped, mask});
        }
        if (!again && (c.inputs.empty() || c.inputs.back().mask != mask)) c.inputs.push_back(Segment{frame, mask});

        double const before = o.y;
        o = m_sim.step(mask);
        m_vy = o.y - before;
        ++m_stats.simFrames;
        if (!again) c.len = i + 1;
        if (o.dead || o.completed || m_sim.failed()) break;
        if (!again && c.ship && o.mode != 1) break;  // left the ship: choose afresh
    }
    if (!again && c.ship) c.flown.push_back(std::move(flight));
    c.mask = mask;
    return o;
}

void PracticeSearch::goTo(SnapPtr const& snap) {
    if (m_at == snap) return;  // already there: no checkpoint load needed
    m_sim.restore(snap);
    ++m_stats.restores;
    m_at = snap;
}

// Every option here has been tried: this spot is a dead end, go back one choice.
void PracticeSearch::deadEnd() {
    Choice const& tip = m_path.back();
    if (m_path.size() > 1) {
        popChoice(false);
        m_needRestore = true;
    } else if (tip.ship || tip.look) {
        ++m_shipLevel;
        startPass();
    } else if (m_step > 1) {
        m_step /= 2;
        startPass();
    } else {
        m_failure = "Every timing I tried dies, even frame by frame";
        m_state = State::Failed;
    }
}

void PracticeSearch::solved(Obs const& o, uint32_t frame, InputMask mask) {
    m_solutionFrame = frame;
    m_state = State::Solved;
    m_bestObs = o;
    m_bestFrame = frame;
    debugRow(o, frame, mask, NodeStatus::Solution);
}

// `here` is a checkpoint of exactly this state when the caller already has one.
void PracticeSearch::accept(Obs const& o, uint32_t frame, InputMask mask, uint64_t key, SnapPtr const& here) {
    debugRow(o, frame, mask, NodeStatus::Kept);

    double const score = m_opt.platformer ? o.x : static_cast<double>(frame);
    if (score > m_bestScore) {
        m_bestScore = score;
        m_bestFrame = frame;
        m_bestObs = o;
        m_best = solution();
        m_deathsStuck = m_passStuck = m_sinceBest = m_shipStuck = m_arcStuck = 0;
        m_jumpFrames = 48;
        m_step = m_stats.stepSize = m_opt.chunk;  // past the hard part: back to fast steps
        m_shipLevel = 0;
    }

    if (frame >= m_opt.maxFrames) {
        m_failure = "Reached the frame limit without finishing the level";
        m_state = State::Failed;
        return;
    }

    Choice nextChoice = makeChoice(o, frame, mask, m_vy);
    nextChoice.key = key;
    bool const look = nextChoice.look;
    m_path.push_back(std::move(nextChoice));
    ++m_stats.layers;
    size_t const depth = m_path.size() - 1;
    if (here) {
        m_checkpoints.push_back(Checkpoint{depth, here});
    } else if (look || frame >= m_path[m_checkpoints.back().depth].frame + kFramesPerCheckpoint) {
        // the lookahead flies several arcs from the same spot, so it always needs one here
        SnapPtr snap = m_sim.save();
        if (!snap && look) {
            m_failure = "The game could not create a checkpoint during the ship lookahead";
            m_state = State::Failed;
            return;
        }
        m_at = snap;
        m_checkpoints.push_back(Checkpoint{depth, std::move(snap)});
        ++m_stats.saves;
    }
}

// Try one choice (or repeat one on the way back from the last checkpoint).
void PracticeSearch::tryNext() {
    size_t const tip = m_path.size() - 1;
    if (m_path[tip].look) {
        tryLook();
        return;
    }

    if (m_path[tip].next >= m_path[tip].count()) {
        deadEnd();
        return;
    }

    Choice& last = m_path[tip];
    if (last.ship && sameAsEarlier(last, last.targets[last.next])) {
        ++last.next;
        ++m_stats.skipped;
        return;
    }

    if (m_needRestore) {
        Checkpoint const& cp = m_checkpoints.back();
        m_sim.restore(cp.snap);
        ++m_stats.restores;
        m_at = cp.snap;
        m_simDepth = cp.depth;
        m_needRestore = false;
        return;
    }

    bool const runUp = m_simDepth < tip;
    Choice& c = m_path[m_simDepth];
    if (!runUp) ++c.next;
    Obs const o = play(c, runUp);
    if (m_sim.failed()) {
        m_failure = m_sim.errorMessage().empty() ? std::string("The game reported an error") : m_sim.errorMessage();
        m_state = State::Failed;
        return;
    }
    if (runUp) {
        ++m_simDepth;
        if (o.dead) {
            ++m_stats.drifts;
            popChoice(true);
            m_needRestore = true;
        } else if (m_simDepth == tip && std::abs(o.y - m_path[tip].start.y) > 0.5) {
            ++m_stats.drifts;  // the rewind did not bring everything back
        }
        return;
    }
    ++m_stats.expansions;
    m_stats.ship = c.ship;
    m_stats.look = false;
    uint32_t const frame = c.frame + c.len;
    InputMask const mask = c.mask;

    if (o.completed) {
        solved(o, frame, mask);
        return;
    }

    uint64_t key = 0;
    ShipPlan const now = shipPlan();
    uint32_t const fine = now == ShipPlan::FineRule ? 1 : now == ShipPlan::Taps ? 2 : 0;
    if (!o.dead) {
        key = c.ship ? stateKey(o, 0, m_opt.fx * 4, m_opt.shipSpacing / (4 * (fine + 1)), m_opt.shipQv / (fine + 1))
                     : stateKey(o, mask, m_opt.fx * m_step, m_opt.fy * m_step, m_opt.fv * m_step);
    }
    if (o.dead || !m_seen.insert(key).second) {
        debugRow(o, frame, mask, o.dead ? NodeStatus::Dead : NodeStatus::Duplicate);
        m_needRestore = true;
        if (++m_sinceBest >= kDeathsBeforeGivingUp) {
            m_failure = "Stuck in the same place after many tries";
            m_state = State::Failed;
        } else if (c.ship) {
            // No jumping back here: trying every height once cannot go round in circles.
            ++m_shipStuck;
            ShipPlan const plan = shipPlan();
            uint32_t const limit = m_opt.shipLookahead == ShipLook::WhenStuck ? kShipDeathsBeforeLookahead
                                                                              : kShipDeathsBeforeFiner;
            if ((plan == ShipPlan::Rule && m_shipStuck >= limit) ||
                (plan == ShipPlan::FineRule && m_shipStuck >= kShipDeathsBeforeTaps)) {
                ++m_shipLevel;
                m_jumpFrames = 96;
                jumpBack();
            }
        } else if (m_step > 1 && ++m_passStuck >= kDeathsBeforeFinerSteps) {
            m_step /= 2;
            m_stats.stepSize = m_step;
            m_passStuck = 0;
            m_jumpFrames = 48;
            jumpBack();
        } else if (++m_deathsStuck >= kDeathsBeforeJumpBack && m_path.size() > 1) {
            jumpBack();
        }
        return;
    }
    ++m_simDepth;
    accept(o, frame, mask, key, nullptr);
}

PracticeSearch::State PracticeSearch::advance(std::function<bool()> const& shouldYield) {
    while (m_state == State::Running) {
        tryNext();
        if (shouldYield && shouldYield()) break;
    }
    return m_state;
}

std::vector<Segment> PracticeSearch::solution() const {
    std::vector<Segment> out;
    for (auto const& c : m_path) {
        if (c.next == 0) break;  // not played yet
        for (auto const& in : c.inputs) {
            if (out.empty() || out.back().mask != in.mask) out.push_back(in);
        }
    }
    return out;
}

}  // namespace pf
