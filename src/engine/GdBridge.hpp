// pf::IGameBridge implemented on top of the live PlayLayer.  This is the only place that knows how
// to single-step, snapshot and observe the real game; everything protocol-like lives in
// pf::LiveSim (src/core/LiveSim.cpp) where it is unit-tested.
#pragma once

#include "../core/LiveSim.hpp"
#include "Engine.hpp"

#include <string>
#include <vector>

namespace apf {

class GdBridge : public pf::IGameBridge {
public:
    explicit GdBridge(Engine& engine) : m_engine(engine) {}

    bool levelOpen() override;
    void restart() override;
    bool running() override;
    uint64_t progress() override;
    void runUpdate() override;
    pf::Obs observe() override;
    pf::SnapPtr saveState() override;
    // Three ways to put the game back to a checkpoint, from the plainest to the heaviest.
    // pf::LiveSim checks after every restore that the player really went back and moves on to the
    // next way when it did not.
    void restoreState(pf::SnapPtr const& snap, uint32_t method) override;
    uint32_t preferredRestoreMethod() override;
    uint32_t restoreMethods() const override { return 3; }
    std::string restoreMethodName(uint32_t method) const override;
    void setProgress(uint64_t progress) override;
    void applyMask(pf::InputMask mask) override;
    void setWaitingForStart(bool waiting) override;

    // Things worth knowing when reading the debug log.
    std::vector<std::string> const& notes() const { return m_notes; }

private:
    void note(std::string text);
    // Once per job: find the orbs, the objects that remember being used, and moving triggers.
    void scanLevel();
    pf::Orb orbAt(PlayerObject* player) const;

    bool m_scanned = false;
    bool m_timed = false;                          // the level has triggers that move things
    std::vector<EnhancedGameObject*> m_tracked;    // owned by the level
    std::vector<EnhancedGameObject*> m_orbs;       // subset of the above

    Engine& m_engine;
    std::vector<std::string> m_notes;
    bool m_usedMethod[3] = {false, false, false};
};

}  // namespace apf
