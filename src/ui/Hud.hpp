// A small text readout in the corner of the level ("REC frame 412 clicks 9", "REPLAY ...").
// It is added to the PlayLayer when the level has finished loading.  When the level goes away
// (quit, scene change) its onExit tells the Engine so that recording/replay/jobs are ended cleanly.
#pragma once

#include <Geode/Geode.hpp>

#include <string>

namespace apf {

class Hud : public cocos2d::CCNode {
public:
    static Hud* create();

    void onExit() override;
    void update(float dt) override;

protected:
    bool init() override;

private:
    cocos2d::CCLabelBMFont* m_label = nullptr;
    std::string m_shown;
};

}  // namespace apf
