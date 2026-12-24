// The mod's brain: owns the macro that is "in memory", runs Record and Replay inside the live
// level, starts/stops generate jobs, and receives the calls from the game hooks (Hooks.cpp).
#pragma once

#include <Geode/Geode.hpp>

#include "../core/LiveSim.hpp"
#include "../core/Macro.hpp"
#include "../core/Timeline.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace apf {

class Job;

enum class RunMode { Idle, Record, Replay, Generate };

// Flags shared between the game hooks and the simulator bridge while a job owns the level.
struct SimFlags {
    bool jobActive = false;     // a generate/verify job owns the level
    bool stepping = false;      // we are inside GdBridge::runUpdate()
    bool waitingStart = false;  // let the game's own update run until the level has started
    bool injecting = false;     // handleButton is called by us, not by the player
    bool dead = false;          // a death was swallowed since the last restore/restart
    bool completed = false;     // the level completion was swallowed
    bool resetSeen = false;     // the level reset hook ran since the last restart request
};

struct GenRequest {
    bool verifyOnly = false;
    uint32_t startFrame = 0;  // keep the clicks before this frame and search from here
};

class Engine {
public:
    static Engine& get();

    // ---- the macro in memory: what Replay plays, Record writes and the editor edits ----
    pf::MacroEditor& editor() { return m_editor; }
    pf::Macro const& macro() const { return m_editor.macro(); }
    void replaceMacro(pf::Macro m) { m_editor.setMacro(std::move(m)); }

    // ---- state ----
    RunMode mode() const { return m_mode; }
    bool jobRunning() const { return m_job != nullptr; }
    SimFlags& sim() { return m_sim; }
    uint32_t slicesPerFrame() const;
    void rememberSlicesPerFrame(uint32_t slices);
    std::string hudText() const;
    std::string statusLine() const;
    std::string lastDebugBase;  // file name prefix of the last debug export ("" = none yet)
    uint64_t jobSeed() const { return m_jobSeed; }  // RNG seed pinned during the last job (0 = none)

    // ---- user actions ----
    void toggleRecord();
    void startRecord();
    void stopRecord(bool announce = true, std::string const& reason = {});
    void toggleReplay();
    void startReplay();
    void stopReplay(std::string const& why = {});
    void startJob(GenRequest const& req);
    void cancelJob(bool quiet = false);
    // Restart from the very start of the level (closes the pause menu first).
    bool restartLevel();

    // ---- called by Job ----
    void jobBegan(Job* job, pf::LiveSim* sim);
    void jobEnded(Job* job);
    // What the death and damage-check hooks saw during the last job, as lines for the debug log.
    std::vector<std::string> diagLines() const;

    // ---- helpers ----
    // Warnings and errors (good == false) are always shown; good news honours the setting.
    void notify(std::string const& text, bool good = true) const;
    static void closePauseMenu();
    static bool pauseMenuOpen();
    static std::string levelName();
    static int64_t levelId();
    static bool platformer();
    static bool twoPlayer();
    static pf::InputMask actualMask(GJBaseGameLayer* gl);
    static pf::InputMask activeBits(GJBaseGameLayer* gl);
    // Make the players hold exactly these buttons (only the differences are injected).
    void applyMask(GJBaseGameLayer* gl, pf::InputMask desired);
    void stampMacro(pf::Macro& m) const;

    // ---- hook entry points (see Hooks.cpp) ----
    void onProcessCommands(GJBaseGameLayer* gl);
    bool onHandleButton(GJBaseGameLayer* gl, bool down, int button, bool isPlayer1);  // false = swallow
    bool shouldSkipUpdate(GJBaseGameLayer* gl);
    void onResetBegin(PlayLayer* pl);
    void onResetEnd(PlayLayer* pl);
    // The game itself calls destroyPlayer(player, m_anticheatSpike) now and then to check that damage
    // works (PlayLayer::updateVerifyDamage).  That is not a death: Hooks.cpp hands it to the game
    // untouched (isDamageCheck) and tells us how it went (afterDamageCheck).  Everything else goes
    // through onDestroyPlayer.
    bool isDamageCheck(PlayLayer* pl, GameObject* object) const;
    void afterDamageCheck(PlayLayer* pl, PlayerObject* player, bool wasDead);
    bool onDestroyPlayer(PlayLayer* pl, PlayerObject* player, GameObject* object);  // true = let the game kill the player
    bool onEndAnimation();                    // false = a job is running: just note that the end was reached
    bool onLevelComplete(PlayLayer* pl);  // true = let the game finish the level
    void onCheckpointCreated(PlayLayer* pl, CheckpointObject* cp);
    void onCheckpointLoaded(PlayLayer* pl, CheckpointObject* cp);
    bool onPause(PlayLayer* pl);  // true = allow the pause menu
    void onQuit(PlayLayer* pl);
    void onLevelGone();

private:
    Engine() = default;

    void cacheSettings();
    void noteDeath(PlayerObject* player, GameObject* object);
    void inject(GJBaseGameLayer* gl, bool down, int button, bool player2);
    void beginAttempt(GJBaseGameLayer* gl);
    void replaySlice(GJBaseGameLayer* gl);
    uint32_t liveFrame() const { return m_clock.armed() ? m_clock.frame() : 0; }

    RunMode m_mode = RunMode::Idle;
    pf::MacroEditor m_editor;
    SimFlags m_sim;
    Job* m_job = nullptr;
    pf::LiveSim* m_liveSim = nullptr;

    // live record / replay
    pf::SliceClock m_clock;
    pf::Replayer m_replayer;
    std::vector<pf::Action> m_due;
    bool m_loadedCheckpoint = false;
    std::unordered_map<CheckpointObject*, int64_t> m_cpSlices;
    uint64_t m_attemptSeed = 0;
    uint64_t m_jobSeed = 0;
    bool m_invert = false;
    bool m_blockInput = true;
    uint32_t m_measuredSlices = 0;

    // Kept for the debug log; reset when a job begins.
    struct Diag {
        uint32_t damageChecks = 0;        // destroyPlayer(player, m_anticheatSpike) calls the game made
        uint32_t damageChecksKilled = 0;  // ... that left the player dead
        uint32_t deaths = 0;              // real deaths a job swallowed
        std::unordered_map<int, uint32_t> deathsByObject;  // by object id (-1 = no object)
        std::vector<std::string> firstDeaths;              // the first few, described
    };
    Diag m_diag;
};

}  // namespace apf
