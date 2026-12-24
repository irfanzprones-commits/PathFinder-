// Every hook in the mod.  They are deliberately thin: each one asks the Engine whether to let the
// game's own code run, and the Engine holds all the logic.
#include <Geode/Geode.hpp>

#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include "../ui/Hud.hpp"
#include "../ui/PanelPopup.hpp"
#include "Engine.hpp"

using namespace geode::prelude;

class $modify(APFGameLayer, GJBaseGameLayer) {
    // Replay and generate inject their buttons here, right before the game processes the slice.
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        apf::Engine::get().onProcessCommands(this);
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    // Recording happens here; during replay/generate human input is swallowed.
    void handleButton(bool down, int button, bool isPlayer1) {
        if (!apf::Engine::get().onHandleButton(this, down, button, isPlayer1)) return;
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    // While a job owns the level, the game's own frame update is replaced by the job's single steps.
    void update(float dt) {
        if (apf::Engine::get().shouldSkipUpdate(this)) return;
        GJBaseGameLayer::update(dt);
    }
};

class $modify(APFPlayLayer, PlayLayer) {
    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        if (auto hud = apf::Hud::create()) {
            hud->setID("hud"_spr);
            this->addChild(hud, 100);
        }
    }

    void resetLevel() {
        apf::Engine::get().onResetBegin(this);
        PlayLayer::resetLevel();
        apf::Engine::get().onResetEnd(this);
    }

    void resetLevelFromStart() {
        apf::Engine::get().onResetBegin(this);
        PlayLayer::resetLevelFromStart();
        apf::Engine::get().onResetEnd(this);
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        apf::Engine& engine = apf::Engine::get();
        // The game calls this by itself, with its hidden anti-cheat spike, to check that damage
        // works.  It is not a death, so it goes to the game untouched whatever a job, a recording
        // or a replay is doing.  (Treating it as a death made every step of every job "die".)
        if (engine.isDamageCheck(this, object)) {
            bool wasDead = player && player->m_isDead;
            PlayLayer::destroyPlayer(player, object);
            engine.afterDamageCheck(this, player, wasDead);
            return;
        }
        if (!engine.onDestroyPlayer(this, player, object)) return;
        PlayLayer::destroyPlayer(player, object);
    }

    // The end portal starts this before levelComplete().  A checkpoint does not undo it, so while a
    // job is searching it must not start at all.
    void playEndAnimationToPos(cocos2d::CCPoint position) {
        if (!apf::Engine::get().onEndAnimation()) return;
        PlayLayer::playEndAnimationToPos(position);
    }

    void playPlatformerEndAnimationToPos(cocos2d::CCPoint position, bool instant) {
        if (!apf::Engine::get().onEndAnimation()) return;
        PlayLayer::playPlatformerEndAnimationToPos(position, instant);
    }

    void levelComplete() {
        if (!apf::Engine::get().onLevelComplete(this)) return;
        PlayLayer::levelComplete();
    }

    CheckpointObject* createCheckpoint() {
        CheckpointObject* cp = PlayLayer::createCheckpoint();
        apf::Engine::get().onCheckpointCreated(this, cp);
        return cp;
    }

    void loadFromCheckpoint(CheckpointObject* checkpoint) {
        PlayLayer::loadFromCheckpoint(checkpoint);
        apf::Engine::get().onCheckpointLoaded(this, checkpoint);
    }

    void pauseGame(bool unk) {
        if (!apf::Engine::get().onPause(this)) return;
        PlayLayer::pauseGame(unk);
    }

    void onQuit() {
        apf::Engine::get().onQuit(this);
        PlayLayer::onQuit();
    }
};

class $modify(APFPauseLayer, PauseLayer) {
    // A small button in the corner of the pause menu opens the control panel.
    void customSetup() {
        PauseLayer::customSetup();
        auto win = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setID("menu"_spr);
        menu->setPosition({win.width - 48.f, 24.f});
        auto sprite = ButtonSprite::create("Auto-PF", 0.6f);
        auto button = CCMenuItemExt::createSpriteExtra(sprite, [](CCMenuItemSpriteExtra*) {
            apf::PanelPopup::open();
        });
        button->setID("button"_spr);
        menu->addChild(button);
        this->addChild(menu, 10);
    }
};
