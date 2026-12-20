#include "ManagerPopup.hpp"

#include "../engine/Engine.hpp"
#include "../engine/Files.hpp"
#include "UiKit.hpp"

#include <algorithm>

using namespace geode::prelude;

namespace apf {

namespace {

ManagerPopup* s_instance = nullptr;

constexpr float kW = 420.f;
constexpr float kH = 300.f;
constexpr int kRows = 6;
constexpr float kRowH = 22.f;
constexpr float kListX = 12.f;
constexpr float kListW = kW - 24.f;
constexpr float kListTop = 230.f;

constexpr float kHeaderY = 244.f;
constexpr float kToolbarY = 80.f;
constexpr float kSaveY = 50.f;
constexpr float kFolderY = 20.f;

float rowCenterY(int i) {
    return kListTop - kRowH * 0.5f - kRowH * static_cast<float>(i);
}

}  // namespace

// ------------------------------------------------------------------------------------------
// lifetime
// ------------------------------------------------------------------------------------------

void ManagerPopup::open() {
    if (s_instance && s_instance->getParent()) return;
    s_instance = nullptr;
    if (auto popup = ManagerPopup::create()) popup->show();
}

ManagerPopup::~ManagerPopup() {
    if (s_instance == this) s_instance = nullptr;
}

ManagerPopup* ManagerPopup::create() {
    auto ret = new ManagerPopup();
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool ManagerPopup::init() {
    if (!Popup::init(kW, kH)) return false;
    this->setTitle("Macros");
    this->buildStatic();
    this->reload();
    this->refreshHeader();
    this->refreshList();
    this->showSummary();
    s_instance = this;
    return true;
}

void ManagerPopup::buildStatic() {
    auto layer = m_mainLayer;
    auto menu = m_buttonMenu;

    m_info = ui::addLabel(layer, "", {kW / 2.f, 261.f}, 0.6f, "chatFont.fnt", {0.5f, 0.5f}, 380.f);

    // tabs + pager
    m_libraryTab = ui::addButton(menu, {50.f, kHeaderY}, "Library", 76, 0.45f,
                                 [this] { this->switchSource(Source::Library); }, 22.f, ui::Look::Active);
    m_importsTab = ui::addButton(menu, {136.f, kHeaderY}, "Imports", 76, 0.45f,
                                 [this] { this->switchSource(Source::Imports); }, 22.f, ui::Look::Normal);
    m_prevBtn = ui::addButton(menu, {318.f, kHeaderY}, "<", 30, 0.45f, [this] { this->goToPage(m_page - 1); }, 22.f);
    m_nextBtn = ui::addButton(menu, {390.f, kHeaderY}, ">", 30, 0.45f, [this] { this->goToPage(m_page + 1); }, 22.f);
    m_pageLabel = ui::addLabel(layer, "1/1", {354.f, kHeaderY}, 0.4f, "bigFont.fnt");

    // list background
    ui::addBox(layer, {kListX, kListTop - kRows * kRowH}, {kListW, kRows * kRowH}, 70);

    // actions on the selected file
    m_loadBtn = ui::addButton(menu, {60.f, kToolbarY}, "Load", 90, 0.45f, [this] { this->loadSelected(); }, 22.f);
    m_deleteBtn = ui::addButton(menu, {160.f, kToolbarY}, "Delete", 90, 0.45f, [this] { this->deleteSelected(); }, 22.f);
    m_importBtn = ui::addButton(menu, {60.f, kToolbarY}, "Import", 90, 0.45f, [this] { this->importSelected(); }, 22.f);
    m_importBtn->setVisible(false);
    m_importBtn->setEnabled(false);
    ui::addLabel(layer, "Tap a file, then use these.", {380.f, kToolbarY}, 0.4f, "chatFont.fnt", {1.f, 0.5f});

    // save / export the macro in memory
    ui::addLabel(layer, "Name", {14.f, kSaveY}, 0.4f, "bigFont.fnt", {0.f, 0.5f});
    m_nameInput = TextInput::create(190.f, "macro name", "bigFont.fnt");
    m_nameInput->setCommonFilter(CommonFilter::Name);
    m_nameInput->setMaxCharCount(40);
    auto const& macro = Engine::get().macro();
    std::string initial = macro.name;
    if (initial.empty()) initial = files::sanitize(macro.levelName);
    m_nameInput->setString(initial);
    m_nameInput->ignoreAnchorPointForPosition(false);
    m_nameInput->setAnchorPoint({0.5f, 0.5f});
    m_nameInput->setPosition({160.f, kSaveY});
    layer->addChild(m_nameInput);
    ui::addButton(menu, {286.f, kSaveY}, "Save", 62, 0.45f, [this] { this->saveTyped(); }, 22.f);
    ui::addButton(menu, {356.f, kSaveY}, "Export CSV", 70, 0.4f, [this] { this->exportTyped(); }, 22.f);

    // folders
    ui::addLabel(layer, "Open folder", {14.f, kFolderY}, 0.35f, "bigFont.fnt", {0.f, 0.5f});
    ui::addButton(menu, {140.f, kFolderY}, "Macros", 70, 0.4f, [] { files::openFolder(files::macrosDir()); }, 20.f);
    ui::addButton(menu, {216.f, kFolderY}, "Imports", 70, 0.4f, [] { files::openFolder(files::importsDir()); }, 20.f);
    ui::addButton(menu, {292.f, kFolderY}, "Exports", 70, 0.4f, [] { files::openFolder(files::exportsDir()); }, 20.f);
    ui::addButton(menu, {368.f, kFolderY}, "Debug", 70, 0.4f, [] { files::openFolder(files::debugDir()); }, 20.f);
}

// ------------------------------------------------------------------------------------------
// source, list, paging
// ------------------------------------------------------------------------------------------

void ManagerPopup::switchSource(Source source) {
    if (m_source == source) return;
    m_source = source;
    ui::relook(m_libraryTab, source == Source::Library ? ui::Look::Active : ui::Look::Normal);
    ui::relook(m_importsTab, source == Source::Imports ? ui::Look::Active : ui::Look::Normal);
    bool library = source == Source::Library;
    m_loadBtn->setVisible(library);
    m_loadBtn->setEnabled(library);
    m_deleteBtn->setVisible(library);
    m_deleteBtn->setEnabled(library);
    m_importBtn->setVisible(!library);
    m_importBtn->setEnabled(!library);
    m_selected = -1;
    m_page = 0;
    this->reload();
    this->refreshHeader();
    this->refreshList();
}

void ManagerPopup::reload() {
    m_names = files::listCsv(m_source == Source::Library ? files::macrosDir() : files::importsDir());
    if (m_selected >= static_cast<int>(m_names.size())) m_selected = static_cast<int>(m_names.size()) - 1;
    int pages = static_cast<int>(this->pageCount());
    m_page = std::clamp(m_page, 0, pages - 1);
}

size_t ManagerPopup::pageCount() const {
    size_t rows = static_cast<size_t>(kRows);
    return std::max<size_t>(1, (m_names.size() + rows - 1) / rows);
}

void ManagerPopup::refreshHeader() {
    int pages = static_cast<int>(this->pageCount());
    m_prevBtn->setEnabled(m_page > 0);
    m_nextBtn->setEnabled(m_page + 1 < pages);
    m_pageLabel->setString(fmt::format("{}/{}", m_page + 1, pages).c_str());
    if (!m_messageActive) this->showSummary();
}

void ManagerPopup::goToPage(int page) {
    int pages = static_cast<int>(this->pageCount());
    m_page = std::clamp(page, 0, pages - 1);
    this->refreshHeader();
    this->refreshList();
}

void ManagerPopup::select(int idx) {
    m_selected = idx;
    if (idx >= 0 && idx < static_cast<int>(m_names.size())) {
        m_nameInput->setString(m_names[static_cast<size_t>(idx)]);
    }
    this->refreshList();
}

std::string ManagerPopup::selectedName() const {
    if (m_selected < 0 || m_selected >= static_cast<int>(m_names.size())) return {};
    return m_names[static_cast<size_t>(m_selected)];
}

std::string ManagerPopup::typedName() const {
    return m_nameInput ? m_nameInput->getString() : std::string();
}

void ManagerPopup::refreshList() {
    for (auto node : m_rowNodes) ui::removeSafely(node);
    m_rowNodes.clear();

    int first = m_page * kRows;
    for (int r = 0; r < kRows; ++r) {
        int idx = first + r;
        if (idx >= static_cast<int>(m_names.size())) break;
        bool selected = idx == m_selected;

        auto box = CCScale9Sprite::create("square02b_001.png", {0.f, 0.f, 80.f, 80.f});
        box->setContentSize({kListW, kRowH});
        if (selected) {
            box->setColor({90, 160, 255});
            box->setOpacity(170);
        } else {
            box->setColor({0, 0, 0});
            box->setOpacity(r % 2 ? 40 : 75);
        }
        ui::addLabel(box, m_names[static_cast<size_t>(idx)], {10.f, kRowH * 0.5f}, 0.65f, "chatFont.fnt", {0.f, 0.5f},
                     kListW - 24.f);

        auto item = CCMenuItemExt::createSpriteExtra(box, [this, idx](CCMenuItemSpriteExtra*) { this->select(idx); });
        item->m_animationEnabled = false;
        item->setPosition({kListX + kListW * 0.5f, rowCenterY(r)});
        m_buttonMenu->addChild(item);
        m_rowNodes.push_back(item);
    }

    if (m_names.empty()) {
        std::string text = m_source == Source::Library
                               ? "No saved macros yet. Type a name below and press Save."
                               : "Put .csv macro files into the imports folder (button below), then reopen this tab.";
        auto label = ui::addLabel(m_mainLayer, text, {kW / 2.f, kListTop - kRows * kRowH * 0.5f}, 0.6f, "chatFont.fnt",
                                  {0.5f, 0.5f}, kListW - 20.f);
        label->setZOrder(2);
        m_rowNodes.push_back(label);
    }
}

// ------------------------------------------------------------------------------------------
// messages
// ------------------------------------------------------------------------------------------

void ManagerPopup::showSummary() {
    m_messageActive = false;
    auto const& macro = Engine::get().macro();
    std::string text;
    if (macro.empty()) {
        text = "In memory: nothing yet";
    } else {
        text = fmt::format("In memory: {}{} clicks, last frame {}", macro.name.empty() ? "" : "\"" + macro.name + "\"  ",
                           macro.pressCount(), macro.lastFrame());
    }
    ui::setLabel(m_info, text, 0.6f, 380.f);
    m_info->setColor({255, 255, 255});
}

void ManagerPopup::say(std::string const& text, bool ok) {
    m_messageActive = true;
    ui::setLabel(m_info, text, 0.6f, 380.f);
    m_info->setColor(ok ? ccColor3B{170, 255, 170} : ccColor3B{255, 130, 130});
    this->unschedule(schedule_selector(ManagerPopup::clearMessage));
    this->scheduleOnce(schedule_selector(ManagerPopup::clearMessage), 6.f);
}

void ManagerPopup::clearMessage(float) {
    this->showSummary();
}

bool ManagerPopup::canChangeMacro() {
    if (Engine::get().mode() != RunMode::Idle) {
        this->say("Stop recording, replaying or generating first.", false);
        return false;
    }
    return true;
}

// ------------------------------------------------------------------------------------------
// actions
// ------------------------------------------------------------------------------------------

void ManagerPopup::loadSelected() {
    std::string name = this->selectedName();
    if (name.empty()) {
        this->say("Tap a macro in the list first.", false);
        return;
    }
    if (!this->canChangeMacro()) return;
    pf::Macro macro;
    auto result = files::loadMacro(name, macro);
    if (!result.ok) {
        this->say(result.message, false);
        return;
    }
    Engine::get().replaceMacro(std::move(macro));
    std::string text = result.message;
    if (!result.warnings.empty()) text += fmt::format(" ({} warning(s), see log)", result.warnings.size());
    for (auto const& w : result.warnings) geode::log::warn("macro \"{}\": {}", name, w);
    this->say(text, true);
    this->refreshHeader();
}

void ManagerPopup::importSelected() {
    std::string name = this->selectedName();
    if (name.empty()) {
        this->say("Tap a file in the list first.", false);
        return;
    }
    if (!this->canChangeMacro()) return;
    pf::Macro macro;
    auto result = files::importMacro(name, macro);
    if (!result.ok) {
        this->say(result.message, false);
        return;
    }
    Engine::get().replaceMacro(std::move(macro));
    std::string text = result.message;
    if (!result.warnings.empty()) text += fmt::format(" ({} warning(s), see log)", result.warnings.size());
    for (auto const& w : result.warnings) geode::log::warn("import \"{}\": {}", name, w);
    this->say(text + ". Press Save to keep it in the library.", true);
    this->refreshHeader();
}

void ManagerPopup::deleteSelected() {
    std::string name = this->selectedName();
    if (name.empty()) {
        this->say("Tap a macro in the list first.", false);
        return;
    }
    Ref<ManagerPopup> self(this);
    createQuickPopup("Delete macro", "Delete \"" + name + "\" from the library?\nThis cannot be undone.", "Cancel",
                     "Delete", [self, name](FLAlertLayer*, bool confirmed) {
                         if (!confirmed) return;
                         auto result = files::removeMacro(name);
                         self->say(result.message, result.ok);
                         self->m_selected = -1;
                         self->reload();
                         self->refreshHeader();
                         self->refreshList();
                     });
}

void ManagerPopup::doSave(std::string const& name) {
    auto result = files::saveMacro(Engine::get().macro(), name);
    this->say(result.message, result.ok);
    if (result.ok) {
        Engine::get().editor().macro().name = files::sanitize(name);
        if (m_source == Source::Library) {
            this->reload();
            auto it = std::find(m_names.begin(), m_names.end(), files::sanitize(name));
            if (it != m_names.end()) {
                m_selected = static_cast<int>(it - m_names.begin());
                m_page = m_selected / kRows;
            }
            this->refreshHeader();
            this->refreshList();
        }
    }
}

void ManagerPopup::saveTyped() {
    std::string name = files::sanitize(this->typedName());
    if (name.empty()) {
        this->say("Type a name for the macro first.", false);
        return;
    }
    if (Engine::get().macro().empty()) {
        this->say("There are no clicks to save yet.", false);
        return;
    }
    auto existing = files::listCsv(files::macrosDir());
    if (std::find(existing.begin(), existing.end(), name) == existing.end()) {
        this->doSave(name);
        return;
    }
    Ref<ManagerPopup> self(this);
    createQuickPopup("Replace macro", "\"" + name + "\" already exists. Replace it?", "Cancel", "Replace",
                     [self, name](FLAlertLayer*, bool confirmed) {
                         if (confirmed) self->doSave(name);
                     });
}

void ManagerPopup::exportTyped() {
    if (Engine::get().macro().empty()) {
        this->say("There are no clicks to export yet.", false);
        return;
    }
    std::string name = files::sanitize(this->typedName());
    if (name.empty()) name = files::sanitize(Engine::get().macro().name);
    auto result = files::exportMacro(Engine::get().macro(), name);
    this->say(result.message, result.ok);
}

}  // namespace apf
