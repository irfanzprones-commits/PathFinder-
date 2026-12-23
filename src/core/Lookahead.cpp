// The ship lookahead of the practice search.
//
// At each decision the ship's button is either left as it is or changed, for one stretch of
// frames, and after that the same again.  So there are four flights two stretches ahead:
//
//     release, release      release, hold      hold, release      hold, hold
//
// They are flown in the real game from a checkpoint, so mini ship, gravity portals and anything
// else the game does are simply part of the flight; nothing is modelled here.
//
//   * A first stretch that dies takes both of its flights with it.
//   * Only the FIRST stretch of the winner is committed; the next decision looks ahead again.
//   * A first stretch with two ways on beats one with a single way on; otherwise the button is
//     left alone (no extra click).  So when "leave it" has two ways on, "change it" cannot beat
//     it and is only flown if the search comes back here: that halves the checkpoint loads.
//   * If everything after the committed stretch dies, the search comes back and takes the
//     runner-up.
//   * When nothing here works out (all four die, or both survivors led nowhere), the stretch is
//     halved for this decision only (32, 16, 8, 4).  After that it goes back one decision.
//   * If it stays stuck, the finer ship rule and then taps take over (PracticeSearch.cpp).
#include "Search.hpp"

#include <algorithm>

namespace pf {

namespace {
constexpr uint32_t kArcDeathsBeforeMovingOn = 6000;
constexpr uint32_t kArcDeathsBeforeGivingUp = 30000;
constexpr uint64_t kLookKeys = 0xA5A5F00DC0FFEE11ULL;  // keeps these states apart from the ship rule's
}  // namespace

void PracticeSearch::resetBranches(Choice& c, InputMask prev) {
    c.branch[0] = Branch{};
    c.branch[1] = Branch{};
    c.branch[0].mask = prev;
    c.branch[1].mask = static_cast<InputMask>(prev ^ maskBit(Button::Jump));
}

// One piece of work per call (one flight, or one commit), so the game keeps drawing.
void PracticeSearch::tryLook() {
    Choice& c = m_path.back();
    for (Branch& b : c.branch) {
        Branch const& keep = c.branch[0];
        if (&b == &c.branch[1] && !keep.taken && keep.alive == 2) break;  // cannot be beaten
        if (!b.played) {
            flyFirst(c, b);
            return;
        }
        if (!b.dead && b.follows < 2) {
            flyFollow(c, b);
            return;
        }
    }

    int const pick = bestBranch(c);
    if (pick < 0) {
        if (c.step > m_opt.lookMinSegment) {
            c.step = std::max(m_opt.lookMinSegment, c.step / 2);
            ++m_stats.shrinks;
            resetBranches(c, c.branch[0].mask);
        } else {
            deadEnd();
        }
        return;
    }

    Branch& b = c.branch[pick];
    b.taken = true;
    uint32_t const frame = c.frame + b.len;
    // "Been in this state" is judged relative to the ship rule's scale: half a height step, twice
    // its speed resolution.
    uint64_t const key = stateKey(b.end, 0, m_opt.fx * 4, m_opt.shipSpacing / 2, m_opt.shipQv * 2) ^ kLookKeys;
    if (!m_seen.insert(key).second) {  // been here before and it led nowhere new
        debugRow(b.end, frame, b.mask, NodeStatus::Duplicate);
        return;
    }
    c.inputs.assign(1, Segment{c.frame, b.mask});
    c.mask = b.mask;
    c.len = b.len;
    c.next = 1;
    ++m_stats.expansions;
    m_vy = b.vy;

    size_t const depth = m_path.size();  // of the choice accept() is about to add
    SnapPtr const here = b.snap;
    Obs const end = b.end;
    InputMask const mask = b.mask;
    accept(end, frame, mask, key, here);  // invalidates c and b
    m_needRestore = m_at != here;
    m_simDepth = depth;
}

void PracticeSearch::flyFirst(Choice& c, Branch& b) {
    goTo(m_checkpoints.back().snap);  // saved when this choice was made
    m_at.reset();
    m_stats.look = true;
    m_stats.ship = false;
    ++m_stats.arcs;
    b.played = true;

    Obs o = c.start;
    double lastY = o.y;
    for (uint32_t i = 0; i < c.step; ++i) {
        lastY = o.y;
        o = m_sim.step(b.mask);
        ++m_stats.simFrames;
        b.len = i + 1;
        if (o.dead || o.completed || m_sim.failed() || o.mode != 1) break;
    }
    b.end = o;
    b.vy = o.y - lastY;
    if (m_sim.failed()) {
        m_failure = m_sim.errorMessage().empty() ? std::string("The game reported an error") : m_sim.errorMessage();
        m_state = State::Failed;
        return;
    }
    if (o.completed) {
        c.inputs.assign(1, Segment{c.frame, b.mask});
        c.mask = b.mask;
        c.len = b.len;
        c.next = 1;
        solved(o, c.frame + b.len, b.mask);
        return;
    }
    if (o.dead) {
        b.dead = true;
        arcDied(o, c.frame + b.len, b.mask);  // may rewind the path: touch nothing after this
        return;
    }
    b.snap = m_sim.save();
    if (!b.snap) {
        m_failure = "The game could not create a checkpoint during the ship lookahead";
        m_state = State::Failed;
        return;
    }
    ++m_stats.saves;
    m_at = b.snap;
    if (o.mode != 1) b.follows = b.alive = 2;  // left the ship alive: nothing left to look at
}

void PracticeSearch::flyFollow(Choice& c, Branch& b) {
    goTo(b.snap);
    m_at.reset();
    ++m_stats.arcs;
    // first carry on as before (the game is often still there), then the other way
    InputMask const mask = b.follows == 0 ? b.mask : static_cast<InputMask>(b.mask ^ maskBit(Button::Jump));
    ++b.follows;

    Obs o = b.end;
    uint32_t len = 0;
    while (len < c.step) {
        o = m_sim.step(mask);
        ++m_stats.simFrames;
        ++len;
        if (o.dead || o.completed || m_sim.failed() || o.mode != 1) break;
    }
    if (m_sim.failed()) {
        m_failure = m_sim.errorMessage().empty() ? std::string("The game reported an error") : m_sim.errorMessage();
        m_state = State::Failed;
        return;
    }
    uint32_t const frame = c.frame + b.len + len;
    if (o.completed) {
        c.inputs = {Segment{c.frame, b.mask}, Segment{c.frame + b.len, mask}};
        c.mask = mask;
        c.len = b.len + len;
        c.next = 1;
        solved(o, frame, mask);
        return;
    }
    if (o.dead) {
        arcDied(o, frame, mask);
        return;
    }
    ++b.alive;
}

// Where it died goes into the node table, so the debug CSV shows what the lookahead saw coming.
void PracticeSearch::arcDied(Obs const& o, uint32_t frame, InputMask mask) {
    ++m_stats.arcDeaths;
    debugRow(o, frame, mask, NodeStatus::Dead);
    if (++m_sinceBest >= kArcDeathsBeforeGivingUp) {
        m_failure = "Stuck in the same place after many tries";
        m_state = State::Failed;
    } else if (shipPlan() == ShipPlan::Lookahead && ++m_arcStuck >= kArcDeathsBeforeMovingOn) {
        m_arcStuck = 0;
        ++m_shipLevel;
        m_jumpFrames = 96;
        jumpBack();
    }
}

// The best first stretch not committed yet, or -1.
int PracticeSearch::bestBranch(Choice const& c) {
    auto usable = [](Branch const& b) { return b.played && !b.dead && !b.taken && b.alive > 0; };
    bool const keep = usable(c.branch[0]);
    bool const change = usable(c.branch[1]);
    if (keep && change) return c.branch[1].alive > c.branch[0].alive ? 1 : 0;
    return keep ? 0 : change ? 1 : -1;
}

}  // namespace pf
