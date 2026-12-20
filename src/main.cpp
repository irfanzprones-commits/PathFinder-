// Hotkeys.  The keys are keybind settings (see mod.json) so players can rebind them in the mod's
// settings.  A listener returns true to consume the key press and false to let it through; presses
// are ignored by Geode while a text field has focus.
#include <Geode/Geode.hpp>

#include "engine/Engine.hpp"
#include "ui/PanelPopup.hpp"

using namespace geode::prelude;

namespace {

void openPanel() {
    auto& engine = apf::Engine::get();
    if (engine.jobRunning()) {
        engine.notify("A job is running. Press the cancel key or use the Cancel button on screen.", false);
        return;
    }
    // Inside a level the panel opens on top of the pause menu, so the game stands still while you use it.
    if (auto pl = PlayLayer::get()) {
        if (!apf::Engine::pauseMenuOpen()) pl->pauseGame(false);
    }
    apf::PanelPopup::open();
}

void stopWhatever() {
    auto& engine = apf::Engine::get();
    switch (engine.mode()) {
        case apf::RunMode::Generate: engine.cancelJob(); break;
        case apf::RunMode::Replay: engine.stopReplay("Stopped with the cancel key."); break;
        case apf::RunMode::Record: engine.stopRecord(true, "Stopped with the cancel key."); break;
        default: break;
    }
}

}  // namespace

$on_mod(Loaded) {
    // down && !repeat triggers the action; key repeats are swallowed so a held key does not retrigger.
    listenForKeybindSettingPresses("key-panel", [](Keybind const&, bool down, bool repeat, double) {
        if (!down) return false;
        if (!repeat) openPanel();
        return true;
    });
    listenForKeybindSettingPresses("key-record", [](Keybind const&, bool down, bool repeat, double) {
        if (!down) return false;
        if (!repeat) apf::Engine::get().toggleRecord();
        return true;
    });
    listenForKeybindSettingPresses("key-replay", [](Keybind const&, bool down, bool repeat, double) {
        if (!down) return false;
        if (!repeat) apf::Engine::get().toggleReplay();
        return true;
    });
    listenForKeybindSettingPresses("key-generate", [](Keybind const&, bool down, bool repeat, double) {
        if (!down) return false;
        if (!repeat) apf::Engine::get().startJob(apf::GenRequest{false, 0});
        return true;
    });
    listenForKeybindSettingPresses("key-cancel", [](Keybind const&, bool down, bool repeat, double) {
        if (!down) return false;
        if (!repeat) stopWhatever();
        return true;
    });
}
