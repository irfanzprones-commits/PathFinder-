// The main control panel: record / replay / generate / verify, the generator preset, the debug CSV
// switch and doors to the click editor, the macro manager and the settings.
#pragma once

#include <Geode/Geode.hpp>

namespace apf {

class PanelPopup : public geode::Popup {
public:
    // Opens the panel; if it is already open it is closed instead (so the panel key toggles it).
    static void open();

    ~PanelPopup() override;

protected:
    static PanelPopup* create();
    bool init() override;
    void refresh(float dt);

    cocos2d::CCLabelBMFont* m_status = nullptr;
    geode::TextInput* m_startInput = nullptr;
    CCMenuItemSpriteExtra* m_recordBtn = nullptr;
    CCMenuItemSpriteExtra* m_replayBtn = nullptr;
    CCMenuItemSpriteExtra* m_generateBtn = nullptr;
    CCMenuItemSpriteExtra* m_presetBtn = nullptr;
    CCMenuItemSpriteExtra* m_debugBtn = nullptr;
    cocos2d::CCLabelBMFont* m_lastDebug = nullptr;
};

}  // namespace apf
