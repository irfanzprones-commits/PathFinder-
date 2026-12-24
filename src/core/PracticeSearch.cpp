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
constexpr uint32_t kShipDeathsBeforeTaps = 5000;
constexpr double kShipLookAhead = 16.0;  // frames; larger = gentler steering
constexpr uint32_t kDriftsBeforeFullRewind = 3;
constexpr double kFarAway = 1000.0;      // a height that means "just keep holding / released"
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
    m_askedFullRewind = false;
    m_hardFrame = 0;
    startPass();
}

void PracticeSearch::cancel() {
    if (m_state == State::Running) m_state = State::Cancelled;
}

// The order matters: the first option is what gets played when nothing is wrong.
PracticeSearch::Choice PracticeSearch::makeChoice(Obs const& o, uint32_t frame, InputMask prev, double vy) const {
    Choice c;
    c.frame = frame;
    c.step = m_step;
    c.vy = vy;
    c.start = o;
    c.prev = prev;
    auto add = [&](InputMask m) {
        if (std::find(c.options.begin(), c.options.end(), m) == c.options.end()) c.options.push_back(m);
    };
    InputMask const J = maskBit(Button::Jump), L = maskBit(Button::Left), R = maskBit(Button::Right);
    bool const held = (prev & J) != 0;

    // Riding a dash orb: the only question is when to let go.  First ride it as far as it goes;
    // that flight tells which release moments exist.
    if (m_opt.dashRule && o.dashing && held) {
        c.rule = Rule::Dash;
        c.releases.push_back(0);
        c.step = std::max<uint32_t>(1, m_opt.maxDashFrames);
        return c;
    }
    // Touching a dash orb: decide every frame, and try the dash first.  A button that is already
    // held has to be let go before it can press again.
    bool const atDashOrb = m_opt.dashRule && o.orb == Orb::Dash;
    bool const atRing = m_opt.dashRule && o.orb == Orb::Ring && o.mode != 1 && o.mode != 4;

    // Ship, wave and robot are steered by holding, so they keep doing what they were doing.
    // Everything else is tapped, so it lets go unless that dies.
    bool const holds = o.mode == 1 || o.mode == 4 || o.mode == 5;
    bool const flightRules = !atDashOrb && m_shipLevel < 2 && !m_opt.platformer && m_opt.allowed.empty();
    if (o.mode == 1 && m_opt.shipRule && flightRules) {
        c.rule = Rule::Ship;
        c.step = std::max<uint32_t>(4, m_opt.shipSegment >> m_shipLevel);
        c.tick = m_shipLevel == 0 ? 4 : 2;
        // Keep flying at the same height if possible, then try further and further away.
        double base = o.y;
        if (!m_path.empty() && m_path.back().rule == Rule::Ship) base = m_path.back().aims[m_path.back().next - 1].y;
        double const s = m_opt.shipSpacing / (m_shipLevel + 1);
        for (double k : {0.0, 1.0, -1.0, 2.0, -2.0, 4.0, -4.0, 6.0, -6.0}) c.aims.push_back(Aim{base + k * s, 0.0, c.step});
        return c;
    }
    if (o.mode == 4 && m_opt.waveRule && flightRules) {
        c.rule = Rule::Wave;
        c.step = std::max<uint32_t>(2, m_opt.waveSegment);
        c.tick = 1;  // a wave turns at once, so every frame counts
        // Carry on the way the last flight went (same climb or drop), then the other ways.
        double carry = 0.0;
        if (!m_path.empty() && m_path.back().rule == Rule::Wave) {
            Choice const& last = m_path.back();
            carry = last.aims[last.next - 1].y - last.start.y;
        }
        double const s = m_opt.waveSpacing;
        auto aim = [&](double delta, double band, uint32_t frames) {
            Aim const next{o.y + delta, band, std::max<uint32_t>(2, frames)};
            for (Aim const& have : c.aims)
                if (std::abs(have.y - next.y) < 0.01 && have.band == next.band && have.frames == next.frames) return;
            c.aims.push_back(next);
        };
        // Relaxed flights first: they need far fewer clicks.
        aim(std::clamp(carry, -kFarAway, kFarAway), m_opt.waveBand, c.step);
        for (double k : {0.0, 1.0, -1.0, 2.0, -2.0}) aim(k * s, m_opt.waveBand, c.step);
        aim(kFarAway, m_opt.waveBand, c.step);
        aim(-kFarAway, m_opt.waveBand, c.step);
        for (double k : {4.0, -4.0}) aim(k * s, m_opt.waveBand, c.step);
        // Then exact ones for narrow openings.  A band of 0 zigzags just under its height; a
        // hair higher zigzags just above it.  In a very narrow slot only one of the two fits.
        for (double delta : {0.0, 0.5, s * 0.5, -s * 0.5, s, -s, kFarAway, -kFarAway}) aim(delta, 0.0, c.step / 2);
        return c;
    }
    if (!m_opt.allowed.empty()) {
        add(holds ? prev : InputMask{0});
        add(prev);
        for (InputMask m : m_opt.allowed) add(m);
    } else if (m_opt.platformer) {
        for (InputMask m : {R, static_cast<InputMask>(R | J), InputMask{0}, J, L, static_cast<InputMask>(L | J)}) add(m);
    } else if (atDashOrb) {
        add(static_cast<InputMask>(prev ^ J));  // press (or let go, to be able to press)
        add(prev);
    } else if (atRing && held) {
        add(static_cast<InputMask>(prev & ~J));
        add(prev);
    } else {
        add(holds ? prev : InputMask{0});
        add(static_cast<InputMask>((holds ? prev : InputMask{0}) ^ J));
    }
    if (atDashOrb) c.step = 1;
    else if (o.mode == 4) c.step = m_shipLevel >= 2 ? 1 : std::min<uint32_t>(m_step, 2);
    else if (atRing) c.step = std::min<uint32_t>(m_step, 2);
    c.shortened = atDashOrb || atRing || o.mode == 4;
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
    m_reverted = false;
    m_deathsStuck = m_passStuck = m_sinceBest = m_shipStuck = 0;
    m_jumpFrames = 48;
}

void PracticeSearch::popChoice(bool forget) {
    // A choice abandoned by jumping back was not proven bad, so its state may be visited again.
    if (forget) m_seen.erase(m_path.back().key);
    m_path.pop_back();
    while (m_checkpoints.size() > 1 && m_checkpoints.back().depth >= m_path.size()) m_checkpoints.pop_back();
}

// Jumping back leaves the choice being played half explored.  Put it at the end of the list so
// it is finished later: without this the search can report "every timing dies" while the way
// through was in a branch it had dropped.
void PracticeSearch::requeue(Choice& c) {
    // Only for waves.  A wave has to hold a precise line, so the branch dropped may be the only way.
    // Everywhere else, moving on for good is what gets the search out of a dead end quickly.
    if (c.next == 0 || c.rule == Rule::Dash || c.start.mode != 4) return;
    size_t const current = c.next - 1;
    if (c.steered()) {
        Aim const aim = c.aims[current];
        c.aims.push_back(aim);
        if (!c.flown.empty()) c.flown.pop_back();
    } else {
        InputMask const mask = c.options[current];
        c.options.push_back(mask);
    }
}

void PracticeSearch::jumpBack() {
    while (m_path.size() > 1 && m_path.back().frame + m_jumpFrames > m_bestFrame) {
        // A dash that still has release moments to try is not thrown away: making it again would
        // start from its first one, and the later ones would never be reached.
        Choice const& tip = m_path.back();
        if (tip.rule == Rule::Dash && tip.next > 0 && tip.next < tip.count()) break;
        popChoice(true);
    }
    requeue(m_path.back());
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

// A wave has no momentum: hold below the height, let go above it, and inside the band keep doing
// what it was doing.  Band 0 clicks as often as every frame, which is what a narrow slot needs.
InputMask PracticeSearch::steerWave(double target, double y, double band, bool flipped, InputMask prev) {
    InputMask const J = maskBit(Button::Jump);
    bool up = ((prev & J) != 0) != flipped;
    if (y < target - band) up = true;
    else if (y > target + band || (band <= 0.0 && y >= target)) up = false;
    return up != flipped ? J : InputMask{0};
}

InputMask PracticeSearch::steerFor(Choice const& c, Aim const& aim, Tick const& t) {
    return c.rule == Rule::Wave ? steerWave(aim.y, t.y, aim.band, t.flipped, t.prev)
                                : steer(aim.y, t.y, t.vy, t.flipped);
}

// The game repeats itself: if this flight would press the same buttons as an earlier one at every
// decision of that one, it flies the same path and ends the same way.  An earlier flight that was
// cut short (it died, or something changed) covers any flight at least that long.
bool PracticeSearch::sameAsEarlier(Choice const& c, Aim const& aim) {
    for (auto const& flight : c.flown) {
        bool const cut = flight.frames < flight.limit;
        if (cut ? aim.frames < flight.frames : aim.frames != flight.frames) continue;
        bool same = true;
        for (auto const& t : flight.ticks) {
            if (steerFor(c, aim, t) != t.mask) {
                same = false;
                break;
            }
        }
        if (same) return true;
    }
    return false;
}

// The dash was held for `flight` frames.  List the moments to let go instead: coarse steps first
// (latest moment first), then the ones in between.
void PracticeSearch::listReleases(Choice& c, uint32_t flight) const {
    for (uint32_t gap : {16u, 8u, 4u, 2u, 1u}) {
        for (uint32_t at = flight > 0 ? (flight - 1) / gap * gap : 0; at >= gap; at -= gap) {
            if (c.releases.size() > m_opt.maxReleases) return;
            if (std::find(c.releases.begin(), c.releases.end(), at) == c.releases.end()) c.releases.push_back(at);
        }
    }
}

// Plays one choice.  `again` repeats exactly what was pressed the first time.
Obs PracticeSearch::play(Choice& c, bool again) {
    Obs o = c.start;
    double vy = c.vy, lastY = c.start.y;
    InputMask const J = maskBit(Button::Jump);
    InputMask mask = c.prev;
    uint32_t const limit = again ? c.len : c.steered() ? c.aims[c.next - 1].frames : c.step;
    size_t at = 0;
    if (!again) c.inputs.clear();
    std::vector<Tick> flight;
    uint32_t const release = !again && c.rule == Rule::Dash ? c.releases[c.next - 1] : 0;
    for (uint32_t i = 0; i < limit; ++i) {
        uint32_t const frame = c.frame + i;
        if (again) {
            while (at < c.inputs.size() && c.inputs[at].frame <= frame) mask = c.inputs[at++].mask;
        } else if (c.rule == Rule::Taps) {
            mask = c.options[c.next - 1];
        } else if (c.rule == Rule::Dash) {
            mask = static_cast<InputMask>(release != 0 && i >= release ? c.prev & ~J : c.prev | J);
        } else if (i % c.tick == 0) {
            if (i > 0) vy = (o.y - lastY) / c.tick;
            lastY = o.y;
            Tick t{o.y, vy, o.flipped, 0, mask};
            t.mask = steerFor(c, c.aims[c.next - 1], t);
            mask = t.mask;
            flight.push_back(t);
        }
        if (!again && (c.inputs.empty() || c.inputs.back().mask != mask)) c.inputs.push_back(Segment{frame, mask});

        double const before = o.y;
        o = m_sim.step(mask);
        m_vy = o.y - before;
        ++m_stats.simFrames;
        if (!again) c.len = i + 1;
        if (o.dead || o.completed || m_sim.failed()) break;
        if (again) continue;
        // Stop early when the situation changes, so the next choice can react to it.
        if (c.rule == Rule::Dash) {
            if (release != 0 ? i >= release : !o.dashing) break;
            continue;
        }
        if (m_opt.dashRule && o.dashing) break;  // a dash began
        if (m_opt.dashRule && o.orb == Orb::Dash && c.start.orb != Orb::Dash) break;  // reached a dash orb
        if (c.steered() && o.mode != c.start.mode) break;  // left the ship / wave
        if (c.rule == Rule::Taps && o.mode == 4 && c.start.mode != 4) break;  // entered a wave
    }
    if (!again && c.steered()) c.flown.push_back(Flight{std::move(flight), c.len, limit});
    if (!again && c.rule == Rule::Dash && release == 0) listReleases(c, c.len);
    c.mask = mask;
    return o;
}

// Try one choice (or repeat one on the way back from the last checkpoint).
void PracticeSearch::tryNext() {
    size_t const tip = m_path.size() - 1;

    // Every option here has been tried: this spot is a dead end, go back one choice.
    if (m_path[tip].next >= m_path[tip].count()) {
        if (tip > 0) {
            popChoice(false);
            m_needRestore = true;
        } else if (m_path[tip].steered()) {
            // A wave offers its exact flights at once, so for it the next thing is taps.
            m_shipLevel = m_path[tip].rule == Rule::Wave ? 2 : m_shipLevel + 1;
            startPass();
        } else if (m_step > 1) {
            m_step /= 2;
            startPass();
        } else if (m_path[tip].step > 1) {
            // The step was halved along the way, but the first choices are still the coarse ones.
            m_step = m_path[tip].step / 2;
            m_hardFrame = m_bestFrame;
            startPass();
        } else if (m_reverted) {
            // Part of this pass ran on coarse timing again, so not everything was tried frame by
            // frame.  Go once more, keeping the fine timing further than last time.
            m_step = 1;
            m_shipLevel = 2;
            m_hardFrame = m_bestFrame;
            startPass();
        } else {
            m_failure = "Every timing I tried dies, even frame by frame";
            m_state = State::Failed;
        }
        return;
    }

    Choice& last = m_path[tip];
    if (last.steered() && sameAsEarlier(last, last.aims[last.next])) {
        ++last.next;
        ++m_stats.skipped;
        return;
    }

    if (m_needRestore) {
        Checkpoint const& cp = m_checkpoints.back();
        m_sim.restore(cp.snap);
        ++m_stats.restores;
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
        // Something (usually a moving object) keeps coming back differently: rewind the slow way.
        if (!m_askedFullRewind && m_stats.drifts >= kDriftsBeforeFullRewind) {
            m_askedFullRewind = true;
            m_sim.useFullRewind();
        }
        return;
    }
    ++m_stats.expansions;
    m_stats.ship = c.steered();
    uint32_t const frame = c.frame + c.len;
    InputMask const mask = c.mask;

    if (o.completed) {
        m_solutionFrame = frame;
        m_state = State::Solved;
        m_bestObs = o;
        m_bestFrame = frame;
        debugRow(o, frame, mask, NodeStatus::Solution);
        return;
    }

    uint64_t key = 0;
    Obs keyed = o;
    if (c.steered()) keyed.buffered = false;  // flights end the same whatever was last held
    if (!o.dead) {
        // Choices shorter than the usual step need a finer memory, or neighbours look the same.
        uint32_t const fine = c.rule == Rule::Dash ? 1 : c.shortened ? std::min<uint32_t>(m_step, c.step) : m_step;
        key = c.rule == Rule::Ship ? stateKey(keyed, 0, m_opt.fx * 4, m_opt.shipSpacing / (4 * (m_shipLevel + 1)),
                                              m_opt.shipQv / (m_shipLevel + 1))
              : c.rule == Rule::Wave
                  ? stateKey(keyed, 0, m_opt.fx * 2, m_opt.waveSpacing / 12, m_opt.shipQv)
                  : stateKey(keyed, mask, m_opt.fx * fine, m_opt.fy * fine, m_opt.fv * fine);
    }
    if (o.dead || !m_seen.insert(key).second) {
        debugRow(o, frame, mask, o.dead ? NodeStatus::Dead : NodeStatus::Duplicate);
        m_needRestore = true;
        if (++m_sinceBest >= kDeathsBeforeGivingUp) {
            m_failure = "Stuck in the same place after many tries";
            m_state = State::Failed;
        } else if (c.rule == Rule::Dash) {
            // Every release moment is tried once; no need to jump back.
        } else if (c.steered()) {
            // No jumping back here: trying every height once cannot go round in circles.
            ++m_shipStuck;
            if ((m_shipLevel == 0 && m_shipStuck >= kShipDeathsBeforeFiner) ||
                (m_shipLevel == 1 && m_shipStuck >= kShipDeathsBeforeTaps)) {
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
    debugRow(o, frame, mask, NodeStatus::Kept);

    double const score = m_opt.platformer ? o.x : static_cast<double>(frame);
    bool const newBest = score > m_bestScore;
    if (newBest) {
        m_bestScore = score;
        m_bestFrame = frame;
        m_bestObs = o;
        m_best = solution();
        m_deathsStuck = m_passStuck = m_sinceBest = m_shipStuck = 0;
        m_jumpFrames = 48;
        // Past the hard part: back to fast steps.  After a fresh pass the fine timing is kept
        // until the old furthest point is well behind, or the same trap would be met again.
        if (m_hardFrame == 0 || frame > m_hardFrame + 48) {
            m_step = m_stats.stepSize = m_opt.chunk;
            m_shipLevel = 0;
            m_hardFrame = 0;
            m_reverted = true;
        }
    }

    if (frame >= m_opt.maxFrames) {
        m_failure = "Reached the frame limit without finishing the level";
        m_state = State::Failed;
        return;
    }

    Choice nextChoice = makeChoice(o, frame, mask, m_vy);
    nextChoice.key = key;
    m_path.push_back(std::move(nextChoice));
    ++m_simDepth;
    ++m_stats.layers;
    size_t const depth = m_path.size() - 1;
    if (frame >= m_path[m_checkpoints.back().depth].frame + kFramesPerCheckpoint) {
        m_checkpoints.push_back(Checkpoint{depth, m_sim.save()});
        ++m_stats.saves;
    }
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
