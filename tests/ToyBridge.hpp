// A fake "running game" around the toy worlds, with the quirks the real game has: a progress
// counter that grows per slice, an asynchronous restart, a hook call at the entry of every slice
// and checkpoints that may or may not bring the counter back.
#pragma once

#include "LiveSim.hpp"
#include "ToySim.hpp"

#include <memory>
#include <vector>

namespace toy {

class ToyBridge : public pf::IGameBridge {
public:
    ToyBridge(Level lvl, uint32_t slicesPerFrame) : world(std::move(lvl)), S(slicesPerFrame) {
        world.resetToStart();
    }

    ToySim world;
    uint32_t S;
    pf::LiveSim* sim = nullptr;  // receives onSlice() like the game's hook would

    // knobs ---------------------------------------------------------------------------------
    int restartDelay = 2;                // running() answers false this many times after restart()
    bool restartResetsProgress = true;   // false: the counter keeps its value across restarts
    bool restoreKeepsProgress = true;    // false: loading a checkpoint leaves the counter alone
    bool firstStepShort = false;         // the first step after a restart advances one tick less
    bool stuck = false;                  // runUpdate() never advances
    bool neverRunning = false;
    bool open = true;
    bool saveFails = false;
    int speedChangeAfterSteps = -1;      // from this step on every step advances 2*S ticks (time warp like)
    // Restoring: `methods` ways to do it, of which only `workingMethod` really rewinds the world
    // (-1: none does - the game ignores the checkpoint like the real one did in the field).
    uint32_t methods = 1;
    int workingMethod = 0;
    double restoreJitter = 0.0;          // after a restore the player is reported this far off in x
    // What the real game did: a restore brings back the *reported* position, but physics carries
    // on from where it was.  Methods below this number have that defect.
    uint32_t stalePositionBelow = 0;
    bool stale = false;
    double shownX = 0, shownY = 0;

    // state / log ---------------------------------------------------------------------------
    uint64_t prog = 0;
    uint64_t restoreCalls = 0;
    uint32_t lastMethod = 0;
    bool jitterActive = false;
    pf::InputMask held = 0;
    int pending = 0;
    uint64_t stepsSinceRestart = 0;
    uint64_t restarts = 0, updates = 0;
    std::vector<uint32_t> maskSlice;  // slice (inside its step) at which a mask was applied
    uint32_t curSlice = 0;
    bool waitingFlag = false;

    bool levelOpen() override { return open; }

    void restart() override {
        ++restarts;
        world.resetToStart();
        held = 0;
        pending = restartDelay;
        stepsSinceRestart = 0;
        if (restartResetsProgress) prog = 0;
    }

    bool running() override {
        if (neverRunning) return false;
        if (pending > 0) {
            --pending;
            return false;
        }
        return true;
    }

    uint64_t progress() override { return prog; }

    void runUpdate() override {
        if (stuck) return;
        ++updates;
        stale = false;
        uint32_t slices = S;
        if (firstStepShort && stepsSinceRestart == 0 && S > 1) slices = S - 1;
        if (speedChangeAfterSteps >= 0 && stepsSinceRestart >= static_cast<uint64_t>(speedChangeAfterSteps))
            slices = S * 2;
        for (uint32_t i = 0; i < slices; ++i) {
            curSlice = i;
            if (sim) sim->onSlice();
            ++prog;
        }
        world.step(held);
        ++stepsSinceRestart;
        jitterActive = false;
    }

    pf::Obs observe() override {
        pf::Obs o = world.observe();
        if (jitterActive) o.x += restoreJitter;
        if (stale) {
            o.x = shownX;
            o.y = shownY;
        }
        return o;
    }

    pf::SnapPtr saveState() override {
        if (saveFails) return nullptr;
        auto s = std::make_shared<Saved>();
        s->world = world.save();
        s->prog = prog;
        s->held = held;
        return s;
    }

    void restoreState(pf::SnapPtr const& snap, uint32_t method) override {
        ++restoreCalls;
        lastMethod = method;
        if (workingMethod < 0 || method != static_cast<uint32_t>(workingMethod)) return;  // the game did nothing
        auto const* s = static_cast<Saved const*>(snap.get());
        State const before = world.state();
        world.restore(s->world);
        if (method < stalePositionBelow) {
            auto mixed = std::make_shared<State>(world.state());
            shownX = mixed->x;
            shownY = mixed->y;
            stale = true;
            mixed->x = before.x;
            mixed->y = before.y;
            world.restore(mixed);
        }
        if (restoreKeepsProgress)
            prog = s->prog;
        else
            prog += 11;  // the counter simply keeps running
        held = s->held;
        jitterActive = restoreJitter != 0.0;
    }

    uint32_t preferred = 0;
    uint32_t preferredRestoreMethod() override { return preferred; }
    uint32_t restoreMethods() const override { return methods; }
    std::string restoreMethodName(uint32_t m) const override { return "toy-" + std::to_string(m); }

    void setProgress(uint64_t p) override { prog = p; }

    void applyMask(pf::InputMask m) override {
        maskSlice.push_back(curSlice);
        held = m;
    }

    void setWaitingForStart(bool w) override { waitingFlag = w; }

private:
    struct Saved {
        pf::SnapPtr world;
        uint64_t prog = 0;
        pf::InputMask held = 0;
    };
};

}  // namespace toy
