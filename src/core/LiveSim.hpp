// pf::ISimulator on top of a *running* game.  The game is reached through IGameBridge (a handful of
// primitives); every protocol detail lives here so it can be tested with a fake game:
//
//   * restarting the level is asynchronous (the generator polls ready());
//   * "progress ticks per frame" is measured by forcing a few single steps;
//   * every step applies the requested buttons at its first slice;
//   * a checkpoint restores the world, the progress counter and the frame number;
//   * every restore is checked: if the player is not where the checkpoint was taken, the other
//     ways the bridge knows to restore are tried, and if none works the job stops with a message
//     that says so (instead of a search that quietly keeps walking forward and "finds" that
//     every path dies);
//   * a frame counter that stops behaving (time warp, paused game) aborts the job with a clear
//     message instead of producing nonsense.
#pragma once

#include "Search.hpp"
#include "Timeline.hpp"

#include <string>
#include <vector>

namespace pf {

class IGameBridge {
public:
    virtual ~IGameBridge() = default;

    virtual bool levelOpen() = 0;
    // Begin restarting from the very start of the level (asynchronous).
    virtual void restart() = 0;
    // true once the restarted level is running again.
    virtual bool running() = 0;
    // The game's progress counter (grows by one per slice).
    virtual uint64_t progress() = 0;
    // Run exactly one game step (one frame).  The game's hooks must call LiveSim::onSlice() at the
    // entry of every slice.
    virtual void runUpdate() = 0;
    // Player state; the `frame` field is ignored.
    virtual Obs observe() = 0;
    virtual SnapPtr saveState() = 0;
    // Put the game back to `snap`.  A bridge may know several ways of doing that (the game's own
    // loader is not always enough); `method` picks one of restoreMethods() of them, 0 being the
    // preferred one.  A bridge with a single way ignores `method`.
    virtual void restoreState(SnapPtr const& snap, uint32_t method) = 0;
    virtual uint32_t restoreMethods() const { return 1; }
    virtual std::string restoreMethodName(uint32_t /*method*/) const { return "default"; }
    // Which way to try first.  Asked once per job, when the restarted level is running.  A level
    // with orbs or moving objects needs a heavier rewind than a plain one.
    virtual uint32_t preferredRestoreMethod() { return 0; }
    virtual void setProgress(uint64_t progress) = 0;
    // Hold exactly these buttons from now on.
    virtual void applyMask(InputMask mask) = 0;
    // true while the host has to let the game's own update run (level start sequence).
    virtual void setWaitingForStart(bool) {}
};

struct LiveSimOptions {
    uint32_t slicesPerFrame = 0;         // 0 = measure
    uint32_t calibrationSteps = 7;
    uint32_t restartTimeoutPolls = 300;  // ready() polls before giving up (about 5 s at 60 fps)
    uint32_t maxStepRetries = 8;
    uint32_t mismatchLimit = 3;          // consecutive steps with an unexpected progress delta
    bool verifyRestore = true;           // check after every restore that the player is back
    uint32_t rewindTestFrames = 12;      // once per job: run, rewind, run again, compare
    double restoreTolerance = 0.5;       // how far (level units) the player may be from the saved spot;
                                         // one physics tick moves it by 1 to 2 units, so this is generous
};

class LiveSim : public ISimulator {
public:
    explicit LiveSim(IGameBridge& bridge, LiveSimOptions opt = {});

    // ISimulator
    bool ready() override;
    void resetToStart() override;
    Obs step(InputMask mask) override;
    Obs observe() override;
    SnapPtr save() override;
    void restore(SnapPtr const& snap) override;
    bool failed() const override { return m_failed; }
    bool useFullRewind() override;
    std::string errorMessage() const override { return m_error; }

    // Called by the game's hook at the entry of every slice while a step is running.
    void onSlice();

    // 0 until known.
    uint32_t slicesPerFrame() const { return m_slices; }
    bool measured() const { return m_measured; }
    uint32_t frame() const { return m_frame; }

    uint64_t steps() const { return m_steps; }
    uint64_t progressFixes() const { return m_progressFixes; }
    uint64_t mismatches() const { return m_mismatches; }
    // How many restores were checked, how many of them found the player somewhere else than
    // where the checkpoint was taken, and which restore method the bridge is using now.
    uint64_t restoreChecks() const { return m_restoreChecks; }
    uint64_t restoreMisses() const { return m_restoreMisses; }
    uint32_t restoreMethod() const { return m_method; }
    std::vector<std::string> const& notes() const { return m_notes; }

private:
    struct Snap {
        SnapPtr inner;
        uint64_t progress = 0;
        uint32_t frame = 0;
        Obs obs;  // where the player was when the checkpoint was taken
    };
    enum class Phase { Idle, Restarting, Ready };

    void beginRestart();
    void calibrate();
    void rewindTest();
    uint32_t rawStep(InputMask mask);
    void fail(std::string msg);
    void applyRestore(Snap const& s, uint32_t method);
    bool playerIsBack(Snap const& s, Obs* now);
    void recoverRestore(Snap const& s, Obs const& firstTry);

    IGameBridge& m_bridge;
    LiveSimOptions m_opt;
    Phase m_phase = Phase::Idle;
    bool m_failed = false;
    std::string m_error;

    uint32_t m_slices = 0;
    bool m_measured = false;
    bool m_needCalibration = true;
    bool m_needRewindTest = true;

    InputMask m_pending = 0;
    bool m_pendingValid = false;
    uint32_t m_frame = 0;
    uint32_t m_polls = 0;
    uint64_t m_stepsSinceReset = 0;
    uint32_t m_mismatchRun = 0;

    uint64_t m_steps = 0;
    uint64_t m_progressFixes = 0;
    uint64_t m_mismatches = 0;
    uint64_t m_restoreChecks = 0;
    uint64_t m_restoreMisses = 0;
    uint32_t m_method = 0;  // the restore method in use
    bool m_methodChosen = false;
    uint32_t m_badMethods = 0;  // one bit per method that failed the rewind test
    std::vector<std::string> m_notes;
};

}  // namespace pf
