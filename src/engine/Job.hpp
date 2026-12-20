// A running Generate / Verify job.  It is a node on the running scene that drives pf::Generator a
// few milliseconds per real frame, shows a progress overlay with a Cancel button, mutes the game
// while it works, and writes the macro and the debug tables when it ends.
#pragma once

#include <Geode/Geode.hpp>

#include "../core/Generator.hpp"
#include "../core/LiveSim.hpp"
#include "Engine.hpp"
#include "GdBridge.hpp"

#include <memory>

namespace apf {

class Job : public cocos2d::CCNode {
public:
    static Job* create(GenRequest const& req);
    // quiet: the level is going away, so do not touch the scene and do not announce anything.
    void cancel(bool quiet);
    ~Job() override;

protected:
    bool init(GenRequest const& req);
    void update(float dt) override;
    void onExit() override;

private:
    void finish(bool cancelled, bool quiet);
    void buildOverlay();
    void refreshOverlay();
    void muteAudio();
    void restoreAudio();
    void writeDebugFiles();

    GenRequest m_req;
    // declaration order matters: the generator must be destroyed before the simulator it uses
    std::unique_ptr<GdBridge> m_bridge;
    std::unique_ptr<pf::LiveSim> m_sim;
    std::unique_ptr<pf::Generator> m_gen;

    bool m_done = false;
    bool m_muted = false;
    float m_music = 1.f;
    float m_sfx = 1.f;

    cocos2d::CCLabelBMFont* m_title = nullptr;
    cocos2d::CCLabelBMFont* m_line1 = nullptr;
    cocos2d::CCLabelBMFont* m_line2 = nullptr;
    cocos2d::CCLayerColor* m_bar = nullptr;
    float m_barWidth = 100.f;
};

}  // namespace apf
