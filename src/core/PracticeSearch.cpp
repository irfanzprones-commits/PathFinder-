#include "Search.hpp"

#include <algorithm>

namespace pf {

namespace {
constexpr uint32_t kDeathsBeforeJumpBack = 40;
constexpr uint32_t kDeathsBeforeFinerSteps = 600;
constexpr uint32_t kDeathsBeforeGivingUp = 30000;
constexpr size_t kChoicesPerCheckpoint = 6;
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
    startPass();
}

void PracticeSearch::cancel() {
    if (m_state == State::Running) m_state = State::Cancelled;
}

// The order matters: the first option is what gets played when nothing is wrong.
PracticeSearch::Choice PracticeSearch::makeChoice(Obs const& o, uint32_t frame, InputMask prev) const {
    Choice c;
    c.frame = frame;
    c.step = m_step;
    auto add = [&](InputMask m) {
        if (std::find(c.options.begin(), c.options.end(), m) == c.options.end()) c.options.push_back(m);
    };
    InputMask const J = maskBit(Button::Jump), L = maskBit(Button::Left), R = maskBit(Button::Right);
    // Ship, wave and robot are steered by holding, so they keep doing what they were doing.
    // Everything else is tapped, so it lets go unless that dies.
    bool const holds = o.mode == 1 || o.mode == 4 || o.mode == 5;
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
    m_path.assign(1, makeChoice(m_startObs, m_startFrame, m_heldAtStart));
    m_checkpoints.assign(1, Checkpoint{0, m_startSnap});
    m_seen.clear();
    m_simDepth = 0;
    m_needRestore = true;
    m_deathsStuck = m_passStuck = m_sinceBest = 0;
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

// Play one choice (or one step of the run-up from the last checkpoint).
void PracticeSearch::tryNext() {
    size_t const tip = m_path.size() - 1;

    // Every option here has been tried: this spot is a dead end, go back one choice.
    if (m_path[tip].next >= m_path[tip].options.size()) {
        if (tip > 0) {
            popChoice(false);
            m_needRestore = true;
        } else if (m_step > 1) {
            m_step /= 2;
            startPass();
        } else {
            m_failure = "Every timing I tried dies, even frame by frame";
            m_state = State::Failed;
        }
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
    if (!runUp) c.mask = c.options[c.next++];
    InputMask const mask = c.mask;

    Obs o;
    uint32_t frame = c.frame;
    for (uint32_t i = 0; i < c.step; ++i) {
        o = m_sim.step(mask);
        ++frame;
        ++m_stats.simFrames;
        if (o.dead || o.completed || m_sim.failed()) break;
    }
    if (m_sim.failed()) {
        m_failure = m_sim.errorMessage().empty() ? std::string("The game reported an error") : m_sim.errorMessage();
        m_state = State::Failed;
        return;
    }
    if (runUp) {
        ++m_simDepth;
        if (o.dead) m_needRestore = true, popChoice(true);  // the game did not repeat itself
        return;
    }
    ++m_stats.expansions;

    if (o.completed) {
        m_solutionFrame = frame;
        m_state = State::Solved;
        m_bestObs = o;
        m_bestFrame = frame;
        debugRow(o, frame, mask, NodeStatus::Solution);
        return;
    }

    uint64_t const key = o.dead ? 0
                                : stateKey(o, mask, m_opt.fx * m_step, m_opt.fy * m_step, m_opt.fv * m_step);
    if (o.dead || !m_seen.insert(key).second) {
        debugRow(o, frame, mask, o.dead ? NodeStatus::Dead : NodeStatus::Duplicate);
        m_needRestore = true;
        ++m_deathsStuck;
        ++m_passStuck;
        if (++m_sinceBest >= kDeathsBeforeGivingUp) {
            m_failure = "Stuck in the same place after many tries";
            m_state = State::Failed;
            return;
        }
        if (m_step > 1 && m_passStuck >= kDeathsBeforeFinerSteps) {
            m_step /= 2;
            m_stats.stepSize = m_step;
            m_passStuck = 0;
            m_jumpFrames = 48;
            jumpBack();
        } else if (m_deathsStuck >= kDeathsBeforeJumpBack && m_path.size() > 1) {
            jumpBack();
        }
        return;
    }
    debugRow(o, frame, mask, NodeStatus::Kept);

    double const score = m_opt.platformer ? o.x : static_cast<double>(frame);
    if (score > m_bestScore) {
        m_bestScore = score;
        m_bestFrame = frame;
        m_bestObs = o;
        m_best = solution();
        m_deathsStuck = m_passStuck = m_sinceBest = 0;
        m_jumpFrames = 48;
        m_step = m_stats.stepSize = m_opt.chunk;  // past the hard part: back to fast steps
    }

    if (frame >= m_opt.maxFrames) {
        m_failure = "Reached the frame limit without finishing the level";
        m_state = State::Failed;
        return;
    }

    Choice nextChoice = makeChoice(o, frame, mask);
    nextChoice.key = key;
    m_path.push_back(std::move(nextChoice));
    ++m_simDepth;
    ++m_stats.layers;
    size_t const depth = m_path.size() - 1;
    if (depth % kChoicesPerCheckpoint == 0) {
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
        if (out.empty() || out.back().mask != c.mask) out.push_back(Segment{c.frame, c.mask});
    }
    return out;
}

}  // namespace pf
