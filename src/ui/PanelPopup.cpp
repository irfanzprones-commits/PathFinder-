#include "PanelPopup.hpp"

#include "../engine/Config.hpp"
#include "../engine/Engine.hpp"
#include "../engine/Files.hpp"
#include "EditorPopup.hpp"
#include "ManagerPopup.hpp"
#include "UiKit.hpp"

using namespace geode::prelude;

namespace apf {

namespace {

PanelPopup* s_instance = nullptr;

constexpr float kWidth = 400.f;
constexpr float kHeight = 290.f;

std::string presetCaption() {
    return std::string("Preset: ") + cfg::presetName(cfg::preset());
}

std::string debugCaption() {
    return cfg::flag("debug-csv") ? "Debug CSV: on" : "Debug CSV: off";
}

}  // namespace

void PanelPopup::open() {
    if (s_instance) {
        if (s_instance->getParent()) {
            s_instance->onClose(nullptr);
            return;
        }
        s_instance = nullptr;  // closed, but not destroyed yet
    }
    if (auto popup = PanelPopup::create()) popup->show();
}

PanelPopup::~PanelPopup() {
    if (s_instance == this) s_instance = nullptr;
}

PanelPopup* PanelPopup::create() {
    auto ret = new PanelPopup();
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool PanelPopup::init() {
    if (!Popup::init(kWidth, kHeight)) return false;
    this->setTitle("Auto Pathfinder");

    auto layer = m_mainLayer;
    auto menu = m_buttonMenu;
    auto& engine = Engine::get();

    // ---- status ----
    ui::addBox(layer, {14.f, 224.f}, {kWidth - 28.f, 30.f}, 90);
    m_status = ui::addLabel(layer, engine.statusLine(), {kWidth / 2.f, 239.f}, 0.7f, "chatFont.fnt",
                            {0.5f, 0.5f}, kWidth - 44.f);

    // ---- row A: the four main actions ----
    // Each action closes the panel first (the game's own pause menu is closed by the engine), and
    // never touches the popup afterwards: closing may destroy it.
    bool recording = engine.mode() == RunMode::Record;
    bool replaying = engine.mode() == RunMode::Replay;
    bool busy = engine.jobRunning();

    m_recordBtn = ui::addButton(menu, {59.f, 196.f}, recording ? "Stop rec" : "Record", 84, 0.55f, [this] {
        this->onClose(nullptr);
        Engine::get().toggleRecord();
    });
    m_replayBtn = ui::addButton(menu, {153.f, 196.f}, replaying ? "Stop play" : "Replay", 84, 0.55f, [this] {
        this->onClose(nullptr);
        Engine::get().toggleReplay();
    });
    m_generateBtn = ui::addButton(menu, {247.f, 196.f}, busy ? "Cancel job" : "Generate", 84, 0.55f, [this] {
        // Read the start frame before closing: the input dies with the popup.
        uint32_t start = ui::parseUint(m_startInput ? m_startInput->getString() : std::string(), 0);
        this->onClose(nullptr);
        auto& e = Engine::get();
        if (e.jobRunning()) {
            e.cancelJob();
        } else {
            e.startJob(GenRequest{false, start});
        }
    });
    ui::addButton(menu, {341.f, 196.f}, "Verify", 84, 0.55f, [this] {
        this->onClose(nullptr);
        Engine::get().startJob(GenRequest{true, 0});
    });

    // ---- row B: where the generator takes over ----
    ui::addLabel(layer, "Generate from frame", {22.f, 158.f}, 0.4f, "bigFont.fnt", {0.f, 0.5f});
    m_startInput = ui::addNumberInput(layer, {222.f, 158.f}, 74.f, "0", "0");
    ui::addButton(menu, {290.f, 158.f}, "=end", 56, 0.45f,
                  [this] {
                      auto const& m = Engine::get().macro();
                      uint32_t at = m.empty() ? 0u : m.lastFrame() + 1u;
                      m_startInput->setString(std::to_string(at));
                  },
                  24.f);
    ui::addButton(menu, {352.f, 158.f}, "=0", 56, 0.45f, [this] { m_startInput->setString("0"); }, 24.f);

    // ---- row C: preset and debug switch ----
    m_presetBtn = ui::addButton(menu, {105.f, 120.f}, presetCaption().c_str(), 176, 0.5f, [this] {
        cfg::setPreset(cfg::nextPreset(cfg::preset()));
        ui::relabel(m_presetBtn, presetCaption().c_str());
    });
    m_debugBtn = ui::addButton(menu, {295.f, 120.f}, debugCaption().c_str(), 176, 0.5f, [this] {
        geode::Mod::get()->setSettingValue<bool>("debug-csv", !cfg::flag("debug-csv"));
        ui::relabel(m_debugBtn, debugCaption().c_str());
    });

    // ---- row D: the tools ----
    ui::addButton(menu, {74.f, 82.f}, "Edit clicks", 120, 0.5f, [] { EditorPopup::open(); });
    ui::addButton(menu, {200.f, 82.f}, "Macros", 120, 0.5f, [] { ManagerPopup::open(); });
    ui::addButton(menu, {326.f, 82.f}, "Settings", 120, 0.5f, [] { geode::openSettingsPopup(geode::Mod::get()); });

    // ---- row E: debug files ----
    ui::addButton(menu, {105.f, 46.f}, "Open debug folder", 176, 0.45f,
                  [] { files::openFolder(files::debugDir()); }, 24.f);
    ui::addButton(menu, {295.f, 46.f}, "Open macro folder", 176, 0.45f,
                  [] { files::openFolder(files::macrosDir()); }, 24.f);

    // ---- footer ----
    m_lastDebug = ui::addLabel(layer, "", {kWidth / 2.f, 24.f}, 0.5f, "chatFont.fnt", {0.5f, 0.5f}, kWidth - 30.f);
    ui::addLabel(layer, "Keys: F6 panel  F7 record  F8 replay  F9 generate  Shift+F9 cancel (change them in Settings)",
                 {kWidth / 2.f, 10.f}, 0.45f, "chatFont.fnt", {0.5f, 0.5f}, kWidth - 30.f);

    this->refresh(0.f);
    this->schedule(schedule_selector(PanelPopup::refresh), 0.4f);

    s_instance = this;
    return true;
}

void PanelPopup::refresh(float) {
    auto& engine = Engine::get();
    ui::setLabel(m_status, engine.statusLine(), 0.7f, kWidth - 44.f);
    std::string last = engine.lastDebugBase.empty() ? std::string("No debug tables written yet.")
                                                    : "Last debug tables: " + engine.lastDebugBase;
    ui::setLabel(m_lastDebug, last, 0.5f, kWidth - 30.f);
}

}  // namespace apf
