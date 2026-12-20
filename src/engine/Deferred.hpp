// Runs a function once, a short while from now, on the main thread.  Used for things that must not
// happen in the middle of the game's own update (restarting a level, opening a popup).
#pragma once

#include <Geode/Geode.hpp>

#include <functional>
#include <utility>

namespace apf {

class Deferred : public cocos2d::CCNode {
public:
    static void run(float delay, std::function<void()> fn) {
        auto scene = cocos2d::CCDirector::get()->getRunningScene();
        if (!scene) return;
        auto* d = new Deferred();
        if (!d->init(delay, std::move(fn))) {
            delete d;
            return;
        }
        d->autorelease();
        scene->addChild(d);
    }

protected:
    bool init(float delay, std::function<void()> fn) {
        if (!CCNode::init()) return false;
        m_left = delay;
        m_fn = std::move(fn);
        this->scheduleUpdate();
        return true;
    }

    void update(float dt) override {
        m_left -= dt;
        if (m_left > 0.f) return;
        this->unscheduleUpdate();
        auto fn = std::move(m_fn);
        m_fn = nullptr;
        this->removeFromParentAndCleanup(true);
        if (fn) fn();
    }

private:
    float m_left = 0.f;
    std::function<void()> m_fn;
};

}  // namespace apf
