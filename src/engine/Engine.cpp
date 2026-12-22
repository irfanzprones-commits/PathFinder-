#include "Engine.hpp"

#include "../core/Csv.hpp"
#include "Config.hpp"
#include "Deferred.hpp"
#include "Files.hpp"
#include "Job.hpp"

#include <algorithm>

using namespace geode::prelude;

namespace apf {

Engine& Engine::get() {
    static Engine instance;
    return instance;
}

// ------------------------------------------------------------------------------------------
// small helpers
// ------------------------------------------------------------------------------------------

void Engine::notify(std::string const& text, bool good) const {
    if (good && !cfg::flag("notifications")) return;
    Notification::create(text, good ? NotificationIcon::Success : NotificationIcon::Warning)->show();
}

void Engine::closePauseMenu() {
    auto scene = CCDirector::get()->getRunningScene();
    if (!scene) return;
    CCObject* obj = nullptr;
    CCARRAY_FOREACH(scene->getChildren(), obj) {
        if (auto pause = typeinfo_cast<PauseLayer*>(obj)) {
            pause->onResume(nullptr);
            return;
        }
    }
}

bool Engine::pauseMenuOpen() {
    auto scene = CCDirector::get()->getRunningScene();
    if (!scene) return false;
    CCObject* obj = nullptr;
    CCARRAY_FOREACH(scene->getChildren(), obj) {
        if (typeinfo_cast<PauseLayer*>(obj)) return true;
    }
    return false;
}

std::string Engine::levelName() {
    auto* pl = PlayLayer::get();
    if (!pl || !pl->m_level) return {};
    return std::string(pl->m_level->m_levelName);
}

int64_t Engine::levelId() {
    auto* pl = PlayLayer::get();
    if (!pl || !pl->m_level) return 0;
    return static_cast<int64_t>(pl->m_level->m_levelID.value());
}

bool Engine::platformer() {
    auto* pl = PlayLayer::get();
    if (!pl) return false;
    return pl->m_isPlatformer || (pl->m_levelSettings && pl->m_levelSettings->m_platformerMode);
}

bool Engine::twoPlayer() {
    auto* pl = PlayLayer::get();
    return pl && pl->m_levelSettings && pl->m_levelSettings->m_twoPlayerMode;
}

pf::InputMask Engine::actualMask(GJBaseGameLayer* gl) {
    pf::InputMask mask = 0;
    if (!gl) return mask;
    auto collect = [&](PlayerObject* player, bool player2) {
        if (!player) return;
        for (int b = 1; b <= 3; ++b) {
            auto it = player->m_holdingButtons.find(b);
            if (it != player->m_holdingButtons.end() && it->second) {
                mask = static_cast<pf::InputMask>(mask | pf::maskBit(static_cast<pf::Button>(b), player2));
            }
        }
    };
    collect(gl->m_player1, false);
    if (gl->m_levelSettings && gl->m_levelSettings->m_twoPlayerMode) collect(gl->m_player2, true);
    return mask;
}

pf::InputMask Engine::activeBits(GJBaseGameLayer* gl) {
    bool two = gl && gl->m_levelSettings && gl->m_levelSettings->m_twoPlayerMode;
    return two ? pf::InputMask{0x3F} : pf::InputMask{0x07};
}

void Engine::stampMacro(pf::Macro& m) const {
    m.levelName = levelName();
    m.levelId = levelId();
    m.platformer = platformer();
    m.tps = 240.0;
    if (m.name.empty()) {
        std::string n = files::sanitize(m.levelName);
        m.name = n.empty() ? std::string("macro") : n;
    }
}

uint32_t Engine::slicesPerFrame() const {
    int64_t forced = cfg::integer("adv-slices-per-frame");
    if (forced > 0) return static_cast<uint32_t>(std::clamp<int64_t>(forced, 1, 16));
    if (m_measuredSlices > 0) return m_measuredSlices;
    int64_t saved = Mod::get()->getSavedValue<int64_t>("slices-per-frame", 0);
    if (saved > 0) return static_cast<uint32_t>(std::clamp<int64_t>(saved, 1, 16));
    return 2;
}

void Engine::rememberSlicesPerFrame(uint32_t slices) {
    if (slices == 0) return;
    m_measuredSlices = slices;
    Mod::get()->setSavedValue<int64_t>("slices-per-frame", static_cast<int64_t>(slices));
}

void Engine::cacheSettings() {
    m_invert = cfg::flag("adv-invert-player-flag");
    m_blockInput = cfg::flag("replay-block-input");
}

std::string Engine::hudText() const {
    switch (m_mode) {
        case RunMode::Record:
            return fmt::format("REC  frame {}  clicks {}", liveFrame(), m_editor.macro().pressCount());
        case RunMode::Replay:
            return fmt::format("REPLAY  frame {} / {}", liveFrame(), m_editor.macro().lastFrame());
        default:
            return {};
    }
}

std::string Engine::statusLine() const {
    auto const& m = m_editor.macro();
    std::string info = m.empty() ? std::string("no macro yet")
                                 : fmt::format("{} clicks, {} frames", m.pressCount(), m.lastFrame());
    switch (m_mode) {
        case RunMode::Record: return fmt::format("Recording - frame {} ({})", liveFrame(), info);
        case RunMode::Replay: return fmt::format("Replaying - frame {} of {}", liveFrame(), m.lastFrame());
        case RunMode::Generate: return "Generating...";
        default: break;
    }
    std::string level = levelName();
    return (level.empty() ? std::string("No level open") : "Level: " + level) + "  |  " + info;
}

// ------------------------------------------------------------------------------------------
// injecting buttons
// ------------------------------------------------------------------------------------------

void Engine::inject(GJBaseGameLayer* gl, bool down, int button, bool player2) {
    // The third argument of handleButton is "isPlayer1" (Geode's name for it): the game's own
    // input queue calls it with !PlayerButtonCommand::m_isPlayer2, which is also what Click
    // Between Frames does.  Macros store "player2", so convert here.  Outside two-player levels
    // the game gives every input to player 1 whatever the flag says.
    bool isPlayer1 = (!player2) != m_invert;
    m_sim.injecting = true;
    gl->handleButton(down, button, isPlayer1);
    m_sim.injecting = false;
}

void Engine::applyMask(GJBaseGameLayer* gl, pf::InputMask desired) {
    if (!gl) return;
    pf::InputMask active = activeBits(gl);
    desired = static_cast<pf::InputMask>(desired & active);
    pf::InputMask diff = static_cast<pf::InputMask>((desired ^ actualMask(gl)) & active);
    for (int bit = 0; bit < 6; ++bit) {
        if (!(diff & (1u << bit))) continue;
        inject(gl, (desired & (1u << bit)) != 0, (bit % 3) + 1, bit >= 3);
    }
}

// ------------------------------------------------------------------------------------------
// record / replay
// ------------------------------------------------------------------------------------------

void Engine::toggleRecord() {
    if (m_mode == RunMode::Record)
        stopRecord();
    else
        startRecord();
}

void Engine::toggleReplay() {
    if (m_mode == RunMode::Replay)
        stopReplay("Replay stopped.");
    else
        startReplay();
}

void Engine::startRecord() {
    if (!PlayLayer::get()) {
        notify("Open a level first.", false);
        return;
    }
    if (m_job) {
        notify("A generate job is running. Cancel it first.", false);
        return;
    }
    if (m_mode == RunMode::Replay) stopReplay();
    cacheSettings();
    pf::Macro fresh;
    stampMacro(fresh);
    m_editor.setMacro(std::move(fresh));
    m_cpSlices.clear();
    m_clock.setSlicesPerFrame(slicesPerFrame());
    m_clock.rearm();
    m_mode = RunMode::Record;
    notify("Recording from the start of the level. Press the record key again to stop.");
    restartLevel();
}

void Engine::stopRecord(bool announce, std::string const& reason) {
    if (m_mode != RunMode::Record) return;
    m_mode = RunMode::Idle;
    pf::Macro& m = m_editor.macro();
    pf::Recorder::closeHolds(m, m_clock, m_clock.armed() ? m_clock.slice() : 0);
    m_cpSlices.clear();
    if (!announce) return;
    if (!reason.empty())
        notify(reason, false);
    else
        notify(fmt::format("Recorded {} clicks over {} frames.", m.pressCount(), m.lastFrame()));
}

void Engine::startReplay() {
    if (!PlayLayer::get()) {
        notify("Open a level first.", false);
        return;
    }
    if (m_job) {
        notify("A generate job is running. Cancel it first.", false);
        return;
    }
    if (m_editor.macro().empty()) {
        notify("There is nothing to replay yet. Record or generate a macro first.", false);
        return;
    }
    if (m_mode == RunMode::Record) stopRecord(false);
    auto const& m = m_editor.macro();
    int64_t id = levelId();
    if (m.levelId != 0 && id != 0 && m.levelId != id) {
        notify("This macro was made for \"" + m.levelName + "\", not for this level.", false);
    }
    cacheSettings();
    m_clock.setSlicesPerFrame(slicesPerFrame());
    m_clock.rearm();
    m_replayer.reset();
    m_mode = RunMode::Replay;
    notify(fmt::format("Replaying {} clicks.", m.pressCount()));
    restartLevel();
}

void Engine::stopReplay(std::string const& why) {
    if (m_mode != RunMode::Replay) return;
    m_mode = RunMode::Idle;
    if (auto* pl = PlayLayer::get()) applyMask(pl, 0);
    if (!why.empty()) notify(why);
}

bool Engine::restartLevel() {
    auto* pl = PlayLayer::get();
    if (!pl) return false;
    closePauseMenu();
    pl->resetLevelFromStart();
    return true;
}

void Engine::onLevelGone() {
    if (m_job) cancelJob(true);
    if (m_mode == RunMode::Record)
        stopRecord(false);
    else if (m_mode == RunMode::Replay)
        m_mode = RunMode::Idle;
    m_cpSlices.clear();
    m_clock.rearm();
}

// ------------------------------------------------------------------------------------------
// jobs
// ------------------------------------------------------------------------------------------

void Engine::startJob(GenRequest const& req) {
    if (!PlayLayer::get()) {
        notify("Open a level first.", false);
        return;
    }
    if (m_job) {
        notify("A job is already running.", false);
        return;
    }
    if (req.verifyOnly && m_editor.macro().empty()) {
        notify("There is no macro to verify. Record or generate one first.", false);
        return;
    }
    if (m_mode == RunMode::Record) stopRecord(false);
    if (m_mode == RunMode::Replay) stopReplay();
    closePauseMenu();
    if (!Job::create(req)) notify("Could not start the job.", false);
}

void Engine::cancelJob(bool quiet) {
    if (m_job) m_job->cancel(quiet);
}

void Engine::jobBegan(Job* job, pf::LiveSim* sim) {
    m_job = job;
    m_liveSim = sim;
    m_jobSeed = 0;
    m_diag = Diag{};
    m_sim = SimFlags{};
    m_sim.jobActive = true;
    m_mode = RunMode::Generate;
    cacheSettings();
}

void Engine::jobEnded(Job* job) {
    if (m_job == job) m_job = nullptr;
    m_liveSim = nullptr;
    m_sim = SimFlags{};
    m_mode = RunMode::Idle;
    m_clock.rearm();
}

// ------------------------------------------------------------------------------------------
// hook entry points
// ------------------------------------------------------------------------------------------

void Engine::beginAttempt(GJBaseGameLayer* gl) {
    m_replayer.reset();
    m_attemptSeed = static_cast<uint64_t>(gl->m_randomSeed);
    if (m_mode == RunMode::Record) {
        m_editor.macro().seed = m_attemptSeed;
    } else if (m_mode == RunMode::Replay) {
        applyMask(gl, 0);  // never start an attempt with a button left over from the last one
    }
}

void Engine::replaySlice(GJBaseGameLayer* gl) {
    m_due.clear();
    m_replayer.due(m_editor.macro(), m_clock, m_due);
    for (auto const& a : m_due) inject(gl, a.down, static_cast<int>(a.button), a.player2);
}

void Engine::onProcessCommands(GJBaseGameLayer* gl) {
    if (m_mode == RunMode::Idle) return;
    auto* pl = PlayLayer::get();
    if (!pl || static_cast<GJBaseGameLayer*>(pl) != gl || !gl->m_started) return;

    if (m_sim.jobActive) {
        if (m_sim.stepping && m_liveSim) m_liveSim->onSlice();
        return;
    }
    if (m_clock.observe(static_cast<uint64_t>(gl->m_gameState.m_currentProgress))) beginAttempt(gl);
    if (m_mode == RunMode::Replay) replaySlice(gl);
}

bool Engine::onHandleButton(GJBaseGameLayer* gl, bool down, int button, bool isPlayer1) {
    if (m_sim.injecting) return true;
    auto* pl = PlayLayer::get();
    if (!pl || static_cast<GJBaseGameLayer*>(pl) != gl) return true;
    if (m_sim.jobActive) return false;  // the job owns the controls
    switch (m_mode) {
        case RunMode::Replay: return !m_blockInput;
        case RunMode::Record:
            if (button >= 1 && button <= 3) {
                // Only two-player levels tell the players apart (see inject); everywhere else every
                // click is player 1's, so a click made with the "player 2" key is still recorded as such.
                bool player2 = twoPlayer() && ((!isPlayer1) != m_invert);
                int64_t slice = m_clock.armed() ? m_clock.slice() : 0;
                pf::Recorder::press(m_editor.macro(), m_clock, slice, static_cast<pf::Button>(button), down,
                                    player2);
            }
            return true;
        default: return true;
    }
}

bool Engine::shouldSkipUpdate(GJBaseGameLayer* gl) {
    if (!m_sim.jobActive || m_sim.stepping) return false;
    auto* pl = PlayLayer::get();
    if (!pl || static_cast<GJBaseGameLayer*>(pl) != gl) return false;
    if (m_sim.waitingStart && !gl->m_started) return false;  // the level's start sequence needs its update
    return true;
}

void Engine::onResetBegin(PlayLayer*) {
    m_clock.rearm();
    m_replayer.reset();
    m_loadedCheckpoint = false;
    m_sim.resetSeen = false;
}

void Engine::onResetEnd(PlayLayer* pl) {
    m_sim.resetSeen = true;
    if (m_sim.jobActive) {
        // Best effort: every restart of a job uses the RNG seed of its first attempt.
        if (cfg::flag("adv-lock-seed")) {
            if (m_jobSeed == 0)
                m_jobSeed = static_cast<uint64_t>(pl->m_randomSeed);
            else
                pl->m_randomSeed = m_jobSeed;
        }
        return;
    }
    if (m_mode == RunMode::Record && !m_loadedCheckpoint) {
        // a fresh attempt: whatever was recorded before is gone
        m_editor.macro().clear();
        m_cpSlices.clear();
    }
    if (m_mode == RunMode::Replay && cfg::flag("adv-lock-seed") && m_editor.macro().seed != 0) {
        pl->m_randomSeed = m_editor.macro().seed;
    }
}

// The game now and then calls destroyPlayer(player, m_anticheatSpike) itself, to see that damage
// still works (PlayLayer::updateVerifyDamage).  The game's own handler answers that call without
// killing anyone.  This mod used to treat it as a real death - so every single step of every job
// "died", on any level, even an empty one - and, in replays, to stop the replay at the first frame.
bool Engine::isDamageCheck(PlayLayer* pl, GameObject* object) const {
    return pl && object && object == pl->m_anticheatSpike;
}

void Engine::afterDamageCheck(PlayLayer*, PlayerObject* player, bool wasDead) {
    ++m_diag.damageChecks;
    bool killed = !wasDead && player && player->m_isDead;
    if (killed) ++m_diag.damageChecksKilled;
    if (!m_sim.jobActive) return;
    if (m_diag.damageChecks == 1) {
        geode::log::info("Auto-Pathfinder: the game ran its own damage check; it was passed on untouched");
    }
    if (killed && m_diag.damageChecksKilled == 1) {
        geode::log::warn("Auto-Pathfinder: the game's own damage check left the player dead, so every step of the job will look like a death");
    }
}

void Engine::noteDeath(PlayerObject* player, GameObject* object) {
    ++m_diag.deaths;
    ++m_diag.deathsByObject[object ? object->m_objectID : -1];
    if (m_diag.firstDeaths.size() >= 4) return;
    std::string what =
        object ? fmt::format("object id {} (type {}) at x={:.1f} y={:.1f}", object->m_objectID,
                             static_cast<int>(object->m_objectType), object->getPositionX(), object->getPositionY())
               : std::string("no object (a solid block, out of bounds, or a trigger)");
    if (player) what += fmt::format("; the player was at x={:.1f} y={:.1f}", player->getPositionX(), player->getPositionY());
    geode::log::info("Auto-Pathfinder: a death was swallowed: {}", what);
    m_diag.firstDeaths.push_back(what);
}

std::vector<std::string> Engine::diagLines() const {
    std::vector<std::string> out;
    out.push_back(fmt::format("damage checks the game made itself (passed on untouched): {}, of which left the player dead: {}",
                              m_diag.damageChecks, m_diag.damageChecksKilled));
    out.push_back(fmt::format("deaths the job swallowed: {}", m_diag.deaths));
    std::vector<std::pair<int, uint32_t>> byObject(m_diag.deathsByObject.begin(), m_diag.deathsByObject.end());
    std::sort(byObject.begin(), byObject.end(), [](auto const& a, auto const& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    for (size_t i = 0; i < byObject.size() && i < 5; ++i) {
        out.push_back(fmt::format("  deaths caused by object id {}: {}", byObject[i].first, byObject[i].second));
    }
    for (size_t i = 0; i < m_diag.firstDeaths.size(); ++i) {
        out.push_back(fmt::format("  death #{}: {}", i + 1, m_diag.firstDeaths[i]));
    }
    return out;
}

bool Engine::onDestroyPlayer(PlayLayer*, PlayerObject* player, GameObject* object) {
    if (m_sim.jobActive) {
        m_sim.dead = true;
        noteDeath(player, object);
        return false;  // the search just notes the death and rewinds
    }
    if (m_mode == RunMode::Replay && cfg::text("replay-on-death") == "Stop") {
        stopReplay(fmt::format("Replay stopped: the player died at frame {}.", liveFrame()));
    }
    return true;
}

bool Engine::onEndAnimation() {
    if (!m_sim.jobActive) return true;
    m_sim.completed = true;
    return false;
}

bool Engine::onLevelComplete(PlayLayer*) {
    if (m_sim.jobActive) {
        m_sim.completed = true;
        return false;
    }
    if (m_mode == RunMode::Record && cfg::flag("rec-stop-on-complete")) {
        stopRecord(true);
        return true;
    }
    if (m_mode == RunMode::Replay) {
        bool safe = cfg::flag("safe-mode");
        stopReplay(safe ? "Replay finished. Safe mode kept the completion from being registered."
                        : "Replay finished: level complete.");
        if (safe) {
            Deferred::run(0.3f, [] { Engine::get().restartLevel(); });
            return false;
        }
    }
    return true;
}

void Engine::onCheckpointCreated(PlayLayer* pl, CheckpointObject* cp) {
    if (m_mode != RunMode::Record || m_sim.jobActive || !cp || !pl || !m_clock.armed()) return;
    m_cpSlices[cp] = m_clock.sliceAt(static_cast<uint64_t>(pl->m_gameState.m_currentProgress));
}

void Engine::onCheckpointLoaded(PlayLayer* pl, CheckpointObject* cp) {
    if (m_sim.jobActive) return;
    m_loadedCheckpoint = true;
    if (m_mode == RunMode::Replay) {
        stopReplay("Replay stopped: a practice checkpoint was loaded.");
        return;
    }
    if (m_mode != RunMode::Record) return;
    auto it = m_cpSlices.find(cp);
    if (it == m_cpSlices.end() || !cfg::flag("rec-practice-trim")) {
        stopRecord(true, "Recording stopped: a practice checkpoint was loaded that this recording does not know. "
                         "Start recording before placing checkpoints, or turn on \"Trim on practice rewind\".");
        return;
    }
    int64_t cut = it->second;
    pf::Macro& m = m_editor.macro();
    pf::Recorder::cutAtSlice(m, m_clock, cut);
    m_clock.rebase(static_cast<uint64_t>(pl->m_gameState.m_currentProgress), cut);
    pf::Recorder::syncHeld(m, m_clock, cut, actualMask(pl), activeBits(pl));
    m_replayer.reset();
}

bool Engine::onPause(PlayLayer*) {
    // While a job runs the game must not pause (alt-tabbing would otherwise freeze it);
    // the overlay has a Cancel button and there is a cancel key.
    return !m_sim.jobActive;
}

void Engine::onQuit(PlayLayer*) {
    onLevelGone();
}

}  // namespace apf
