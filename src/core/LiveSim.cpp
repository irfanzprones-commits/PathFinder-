#include "LiveSim.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace pf {

namespace {

std::string num(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.2f", v);
    return buf;
}

}  // namespace

LiveSim::LiveSim(IGameBridge& bridge, LiveSimOptions opt) : m_bridge(bridge), m_opt(opt) {
    if (m_opt.slicesPerFrame > 0) {
        m_slices = std::clamp<uint32_t>(m_opt.slicesPerFrame, 1u, 16u);
        m_measured = false;
        m_needCalibration = false;
    }
}

void LiveSim::fail(std::string msg) {
    if (m_failed) return;
    m_failed = true;
    m_error = std::move(msg);
    m_notes.push_back("FAILED: " + m_error);
}

void LiveSim::beginRestart() {
    m_phase = Phase::Restarting;
    m_polls = 0;
    m_pendingValid = false;
    m_frame = 0;
    m_stepsSinceReset = 0;
    m_mismatchRun = 0;
    m_bridge.setWaitingForStart(true);
    m_bridge.restart();
}

void LiveSim::resetToStart() {
    if (m_failed) return;
    beginRestart();
}

bool LiveSim::ready() {
    if (m_failed) return true;  // let the caller notice failed()
    if (m_phase != Phase::Restarting) return true;
    if (!m_bridge.levelOpen()) {
        fail("The level was closed.");
        return true;
    }
    if (!m_bridge.running()) {
        if (++m_polls > m_opt.restartTimeoutPolls) {
            fail("The level did not restart in time. Try again from the pause menu.");
            return true;
        }
        return false;
    }
    m_bridge.setWaitingForStart(false);
    if (!m_methodChosen) {
        m_methodChosen = true;
        uint32_t const methods = std::max<uint32_t>(1, m_bridge.restoreMethods());
        m_method = std::min(m_bridge.preferredRestoreMethod(), methods - 1);
    }
    bool const testRewind = m_needRewindTest && m_opt.verifyRestore && m_opt.rewindTestFrames > 0;
    if (m_needCalibration || testRewind) {
        if (m_needCalibration) calibrate();
        if (!m_failed && testRewind) rewindTest();
        if (m_failed) return true;
        beginRestart();  // both ran the level for a few frames: start over
        return false;
    }
    m_phase = Phase::Ready;
    return true;
}

uint32_t LiveSim::rawStep(InputMask mask) {
    m_pending = mask;
    m_pendingValid = true;
    uint64_t before = m_bridge.progress();
    uint64_t after = before;
    for (uint32_t i = 0; i < std::max<uint32_t>(1, m_opt.maxStepRetries); ++i) {
        m_bridge.runUpdate();
        after = m_bridge.progress();
        if (after != before) break;
    }
    m_pendingValid = false;
    if (after == before) {
        fail("The game did not advance a frame. Make sure the level is not paused, then try again.");
        return 0;
    }
    if (after < before) {
        fail("The game's frame counter went backwards while stepping.");
        return 0;
    }
    return static_cast<uint32_t>(after - before);
}

void LiveSim::calibrate() {
    SliceCalibrator cal(m_opt.calibrationSteps);
    uint32_t guard = std::max<uint32_t>(1, m_opt.calibrationSteps) * 3;
    for (uint32_t i = 0; i < guard && !cal.done() && !m_failed; ++i) cal.add(rawStep(0));
    if (m_failed) return;
    uint32_t s = cal.median();
    if (s == 0) {
        fail("Could not measure how far the game advances per frame.");
        return;
    }
    m_slices = std::clamp<uint32_t>(s, 1u, 16u);
    m_measured = true;
    m_needCalibration = false;
    m_notes.push_back("Measured " + std::to_string(m_slices) + " progress tick(s) per frame");
}

// Reading the position straight after a restore only shows what the loader wrote, not what the
// physics will continue from.  So, once per job: run a few frames, rewind, run the same frames
// again, and require the same result.
void LiveSim::rewindTest() {
    m_needRewindTest = false;
    rawStep(0);  // the first step after a restart may be special: do not let it into the comparison
    if (m_failed) return;
    Snap s;
    s.inner = m_bridge.saveState();
    if (!s.inner) return;  // reported where the search needs a snapshot
    s.progress = m_bridge.progress();
    s.obs = m_bridge.observe();

    auto run = [&]() {
        std::vector<Obs> out;
        for (uint32_t i = 0; i < m_opt.rewindTestFrames && !m_failed; ++i) {
            rawStep(maskBit(Button::Jump));
            out.push_back(m_bridge.observe());
        }
        return out;
    };
    auto same = [](Obs const& a, Obs const& b) {
        return std::fabs(a.x - b.x) < 0.01 && std::fabs(a.y - b.y) < 0.01 && std::fabs(a.yVel - b.yVel) < 0.01 &&
               a.onGround == b.onGround && a.dead == b.dead;
    };

    std::vector<Obs> const expected = run();
    uint32_t const methods = std::max<uint32_t>(1, m_bridge.restoreMethods());
    std::string detail;
    for (uint32_t i = 0; i < methods && !m_failed; ++i) {
        uint32_t const method = (m_method + i) % methods;
        applyRestore(s, method);
        std::vector<Obs> const again = run();
        if (m_failed) return;
        size_t k = 0;
        while (k < expected.size() && same(expected[k], again[k])) ++k;
        if (k == expected.size()) {
            m_method = method;
            m_notes.push_back("Rewind test passed with restore method \"" + m_bridge.restoreMethodName(method) + "\"");
            return;
        }
        detail = "frame " + std::to_string(k + 1) + " after the rewind: x=" + num(again[k].x) + " y=" + num(again[k].y) +
                 ", first time: x=" + num(expected[k].x) + " y=" + num(expected[k].y);
        m_badMethods |= 1u << method;
        m_notes.push_back("Rewind test failed with restore method \"" + m_bridge.restoreMethodName(method) + "\": " + detail);
    }
    fail("Loading a checkpoint does not rewind the game completely (" + detail +
         "), so the search would be working from wrong positions. It stopped here.");
}

Obs LiveSim::step(InputMask mask) {
    if (m_failed || m_phase != Phase::Ready) return observe();
    uint32_t delta = rawStep(mask);
    if (m_failed) return observe();
    ++m_frame;
    ++m_steps;
    ++m_stepsSinceReset;
    // The first step after a restart may be special in the game; every later one must advance
    // by exactly the measured amount.
    if (delta != m_slices && m_stepsSinceReset > 1) {
        ++m_mismatches;
        if (++m_mismatchRun >= std::max<uint32_t>(1, m_opt.mismatchLimit)) {
            fail("This level changes the game speed (time warp or similar), so one step is not exactly one "
                 "frame. Levels like that are not supported.");
        }
    } else {
        m_mismatchRun = 0;
    }
    return observe();
}

Obs LiveSim::observe() {
    Obs o = m_bridge.observe();
    o.frame = m_frame;
    return o;
}

SnapPtr LiveSim::save() {
    if (m_failed || m_phase != Phase::Ready) return nullptr;
    SnapPtr inner = m_bridge.saveState();
    if (!inner) return nullptr;
    auto s = std::make_shared<Snap>();
    s->inner = std::move(inner);
    s->progress = m_bridge.progress();
    s->frame = m_frame;
    s->obs = m_bridge.observe();  // what a restore has to bring back
    return s;
}

void LiveSim::applyRestore(Snap const& s, uint32_t method) {
    m_bridge.restoreState(s.inner, method);
    if (m_bridge.progress() != s.progress) {
        m_bridge.setProgress(s.progress);
        ++m_progressFixes;
    }
}

// Is the player where the checkpoint was taken?  (Position only: it is what a restore that did
// nothing gets wrong, and it is the one thing every vehicle and game mode has in common.)
bool LiveSim::playerIsBack(Snap const& s, Obs* now) {
    Obs o = m_bridge.observe();
    if (now) *now = o;
    return std::fabs(o.x - s.obs.x) <= m_opt.restoreTolerance && std::fabs(o.y - s.obs.y) <= m_opt.restoreTolerance;
}

// The preferred restore left the player somewhere else.  Try the other ways the bridge knows;
// when none works the search would walk on from wherever the player is and every branch of it
// would be wrong, so stop here and say what happened.
void LiveSim::recoverRestore(Snap const& s, Obs const& firstTry) {
    ++m_restoreMisses;
    uint32_t methods = std::max<uint32_t>(1, m_bridge.restoreMethods());
    std::string where = "the player was at x=" + num(firstTry.x) + " y=" + num(firstTry.y) + " instead of x=" +
                        num(s.obs.x) + " y=" + num(s.obs.y);
    std::string miss = "after loading a checkpoint (method \"" + m_bridge.restoreMethodName(m_method) + "\") " + where;
    std::string tried = "\"" + m_bridge.restoreMethodName(m_method) + "\"";
    for (uint32_t i = 1; i < methods; ++i) {
        uint32_t method = (m_method + i) % methods;
        applyRestore(s, method);
        if (playerIsBack(s, nullptr)) {
            m_notes.push_back("Restore check: " + miss + "; method \"" + m_bridge.restoreMethodName(method) +
                              "\" does put the player back, so it is used from now on");
            m_method = method;
            return;
        }
        tried += ", \"" + m_bridge.restoreMethodName(method) + "\"";
    }
    m_notes.push_back("Restore check: " + miss + "; no other method worked either (tried " + tried + ")");
    fail("The game did not put the player back after loading a checkpoint: " + where + " (tried " + tried +
         "). The search cannot work without that, so it stopped here. The log file in the debug folder has the details.");
}

void LiveSim::restore(SnapPtr const& snap) {
    auto const* s = static_cast<Snap const*>(snap.get());
    if (!s || m_failed) return;
    m_pendingValid = false;
    applyRestore(*s, m_method);
    if (m_opt.verifyRestore) {
        ++m_restoreChecks;
        Obs now;
        if (!playerIsBack(*s, &now)) recoverRestore(*s, now);
        if (m_failed) return;
    }
    m_frame = s->frame;
    m_stepsSinceReset = std::max<uint64_t>(m_stepsSinceReset, 2);
    m_mismatchRun = 0;
}

// By convention the bridge's last restore method is its most complete one.
bool LiveSim::useFullRewind() {
    uint32_t const last = std::max<uint32_t>(1, m_bridge.restoreMethods()) - 1;
    if (m_method == last || (m_badMethods & (1u << last))) return false;
    m_method = last;
    m_notes.push_back("Using restore method \"" + m_bridge.restoreMethodName(last) + "\" from now on");
    return true;
}

void LiveSim::onSlice() {
    if (!m_pendingValid) return;
    m_pendingValid = false;
    m_bridge.applyMask(m_pending);
}

}  // namespace pf
