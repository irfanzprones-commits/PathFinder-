#include "Hud.hpp"

#include "../engine/Config.hpp"
#include "../engine/Engine.hpp"

using namespace geode::prelude;

namespace apf {

Hud* Hud::create() {
    auto ret = new Hud();
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool Hud::init() {
    if (!CCNode::init()) return false;
    auto win = CCDirector::get()->getWinSize();
    m_label = CCLabelBMFont::create("", "chatFont.fnt");
    m_label->setAnchorPoint({0.f, 1.f});
    m_label->setPosition({8.f, win.height - 8.f});
    m_label->setScale(0.7f);
    m_label->setOpacity(190);
    m_label->setVisible(false);
    this->addChild(m_label);
    this->scheduleUpdate();
    return true;
}

void Hud::update(float) {
    std::string text;
    if (cfg::flag("show-hud")) text = Engine::get().hudText();
    if (text != m_shown) {
        m_shown = text;
        m_label->setString(text.c_str());
    }
    m_label->setVisible(!m_shown.empty());
}

void Hud::onExit() {
    CCNode::onExit();
    Engine::get().onLevelGone();
}

}  // namespace apf
