#include "EditorPopup.hpp"

#include "../engine/Engine.hpp"
#include "UiKit.hpp"

#include <algorithm>

using namespace geode::prelude;

namespace apf {

namespace {

EditorPopup* s_instance = nullptr;

constexpr float kW = 420.f;
constexpr float kH = 300.f;
constexpr int kRows = 6;
constexpr float kRowH = 22.f;
constexpr float kListX = 12.f;
constexpr float kListW = kW - 24.f;
constexpr float kListTop = 230.f;  // top edge of the first row

constexpr float kHeaderY = 244.f;
constexpr float kToolbar1Y = 84.f;
constexpr float kToolbar2Y = 58.f;
constexpr float kAddRowY = 30.f;

float rowCenterY(int i) {
    return kListTop - kRowH * 0.5f - kRowH * static_cast<float>(i);
}

std::string frameText(uint32_t frame, uint8_t sub) {
    return sub ? fmt::format("{}.5", frame) : std::to_string(frame);
}

char const* const kToolCaptions[] = {
    "Shift from A by C",   // 0
    "Shift range A..B by C",  // 1
    "Delete range [A, B)",  // 2
    "Cut range, close gap",  // 3
    "Trim after A",  // 4
    "Remove holds < A",  // 5
    "Fill gaps <= A",  // 6
    "Snap to grid A",  // 7
    "Snap half-frames",  // 8
    "Retime to A TPS",  // 9
    "Clear all clicks",  // 10
};
constexpr int kToolCount = static_cast<int>(sizeof(kToolCaptions) / sizeof(kToolCaptions[0]));

}  // namespace

// ------------------------------------------------------------------------------------------
// lifetime
// ------------------------------------------------------------------------------------------

void EditorPopup::open() {
    if (s_instance && s_instance->getParent()) return;  // already open
    s_instance = nullptr;
    if (auto popup = EditorPopup::create()) popup->show();
}

EditorPopup::~EditorPopup() {
    if (s_instance == this) s_instance = nullptr;
}

EditorPopup* EditorPopup::create() {
    auto ret = new EditorPopup();
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool EditorPopup::init() {
    if (!Popup::init(kW, kH)) return false;
    this->setTitle("Click editor");
    this->buildHeader();
    this->reloadSpans();
    this->buildPage();
    this->showSummary();
    s_instance = this;
    return true;
}

// ------------------------------------------------------------------------------------------
// header (tabs, undo/redo, pager, info line)
// ------------------------------------------------------------------------------------------

void EditorPopup::buildHeader() {
    auto menu = m_buttonMenu;
    m_info = ui::addLabel(m_mainLayer, "", {kW / 2.f, 261.f}, 0.6f, "chatFont.fnt", {0.5f, 0.5f}, 380.f);

    m_clicksTab = ui::addButton(menu, {44.f, kHeaderY}, "Clicks", 64, 0.45f,
                                [this] { this->switchTab(Tab::Clicks); }, 22.f, ui::Look::Active);
    m_toolsTab = ui::addButton(menu, {112.f, kHeaderY}, "Tools", 64, 0.45f,
                               [this] { this->switchTab(Tab::Tools); }, 22.f, ui::Look::Normal);

    ui::addButton(menu, {186.f, kHeaderY}, "Undo", 52, 0.42f, [this] {
        if (!this->canEdit()) return;
        bool did = Engine::get().editor().undo();
        this->say(did ? "Undone" : "Nothing to undo", did);
        this->reloadSpans();
        this->refreshAll();
    }, 22.f);
    ui::addButton(menu, {244.f, kHeaderY}, "Redo", 52, 0.42f, [this] {
        if (!this->canEdit()) return;
        bool did = Engine::get().editor().redo();
        this->say(did ? "Redone" : "Nothing to redo", did);
        this->reloadSpans();
        this->refreshAll();
    }, 22.f);

    m_prevBtn = ui::addButton(menu, {318.f, kHeaderY}, "<", 30, 0.45f,
                              [this] { this->goToPage(m_page - 1); }, 22.f);
    m_nextBtn = ui::addButton(menu, {390.f, kHeaderY}, ">", 30, 0.45f,
                              [this] { this->goToPage(m_page + 1); }, 22.f);
    m_pageLabel = ui::addLabel(m_mainLayer, "1/1", {354.f, kHeaderY}, 0.4f, "bigFont.fnt");
}

void EditorPopup::switchTab(Tab tab) {
    if (m_tab == tab) return;
    m_tab = tab;
    ui::relook(m_clicksTab, tab == Tab::Clicks ? ui::Look::Active : ui::Look::Normal);
    ui::relook(m_toolsTab, tab == Tab::Tools ? ui::Look::Active : ui::Look::Normal);
    this->buildPage();
}

void EditorPopup::refreshHeader() {
    bool clicks = m_tab == Tab::Clicks;
    int pages = static_cast<int>(this->pageCount());
    m_prevBtn->setVisible(clicks);
    m_nextBtn->setVisible(clicks);
    m_pageLabel->setVisible(clicks);
    m_prevBtn->setEnabled(clicks && m_page > 0);
    m_nextBtn->setEnabled(clicks && m_page + 1 < pages);
    m_pageLabel->setString(fmt::format("{}/{}", m_page + 1, pages).c_str());
    if (!m_messageActive) this->showSummary();
}

void EditorPopup::refreshAll() {
    this->refreshHeader();
    if (m_tab == Tab::Clicks) this->refreshList();
}

// ------------------------------------------------------------------------------------------
// messages
// ------------------------------------------------------------------------------------------

void EditorPopup::showSummary() {
    m_messageActive = false;
    auto& editor = Engine::get().editor();
    auto const& macro = editor.macro();
    std::string text = fmt::format("{} clicks  |  last frame {} ({})  |  {} undo step(s)", m_spans.size(),
                                   macro.lastFrame(), ui::seconds(macro.lastFrame(), macro.tps), editor.undoDepth());
    ui::setLabel(m_info, text, 0.6f, 380.f);
    m_info->setColor({255, 255, 255});
}

void EditorPopup::say(std::string const& text, bool ok) {
    m_messageActive = true;
    ui::setLabel(m_info, text, 0.6f, 380.f);
    m_info->setColor(ok ? ccColor3B{170, 255, 170} : ccColor3B{255, 130, 130});
    this->unschedule(schedule_selector(EditorPopup::clearMessage));
    this->scheduleOnce(schedule_selector(EditorPopup::clearMessage), 5.f);
}

void EditorPopup::clearMessage(float) {
    this->showSummary();
}

bool EditorPopup::canEdit() {
    auto mode = Engine::get().mode();
    if (mode != RunMode::Idle) {
        this->say("Stop recording, replaying or generating before you edit the clicks.", false);
        return false;
    }
    return true;
}

// ------------------------------------------------------------------------------------------
// pages
// ------------------------------------------------------------------------------------------

void EditorPopup::track(CCNode* node) {
    if (node) m_pageNodes.push_back(node);
}

void EditorPopup::clearPage() {
    for (auto node : m_rowNodes) ui::removeSafely(node);
    m_rowNodes.clear();
    for (auto node : m_pageNodes) ui::removeSafely(node);
    m_pageNodes.clear();
    m_addStart = m_addLength = nullptr;
    m_addButtonBtn = m_addPlayerBtn = nullptr;
    m_inA = m_inB = m_inC = nullptr;
}

void EditorPopup::buildPage() {
    this->clearPage();
    if (m_tab == Tab::Clicks)
        this->buildClicksPage();
    else
        this->buildToolsPage();
    this->refreshHeader();
}

void EditorPopup::buildClicksPage() {
    auto layer = m_mainLayer;
    auto menu = m_buttonMenu;

    this->track(ui::addBox(layer, {kListX, kListTop - kRows * kRowH}, {kListW, kRows * kRowH}, 70));

    // -- toolbar 1: move and length --
    this->track(ui::addLabel(layer, "Move", {14.f, kToolbar1Y}, 0.4f, "bigFont.fnt", {0.f, 0.5f}));
    struct Nudge {
        char const* caption;
        int64_t delta;
    };
    float x = 58.f;
    for (Nudge n : {Nudge{"-5", -5}, Nudge{"-1", -1}, Nudge{"+1", 1}, Nudge{"+5", 5}}) {
        this->track(ui::addButton(menu, {x + 18.f, kToolbar1Y}, n.caption, 36, 0.4f,
                                  [this, d = n.delta] {
                                      this->editSelected(
                                          [d](pf::MacroEditor& e, size_t i) { return e.moveSpan(i, d); }, d);
                                  },
                                  22.f));
        x += 40.f;
    }
    this->track(ui::addLabel(layer, "Length", {226.f, kToolbar1Y}, 0.4f, "bigFont.fnt", {0.f, 0.5f}));
    x = 276.f;
    for (Nudge n : {Nudge{"-1", -1}, Nudge{"+1", 1}, Nudge{"+5", 5}}) {
        this->track(ui::addButton(menu, {x + 18.f, kToolbar1Y}, n.caption, 36, 0.4f,
                                  [this, d = n.delta] {
                                      this->editSelected(
                                          [d](pf::MacroEditor& e, size_t i) { return e.resizeSpan(i, d); });
                                  },
                                  22.f));
        x += 40.f;
    }

    // -- toolbar 2: duplicate, split, merge, delete --
    this->track(ui::addButton(menu, {45.f, kToolbar2Y}, "Duplicate", 66, 0.4f,
                              [this] {
                                  if (m_selected < 0 || m_selected >= static_cast<int>(m_spans.size())) {
                                      this->say("Tap a click in the list first.", false);
                                      return;
                                  }
                                  auto const& s = m_spans[static_cast<size_t>(m_selected)];
                                  int64_t len = s.open() ? 5 : std::max<int64_t>(1, s.length());
                                  int64_t offset = len + 2;
                                  this->editSelected(
                                      [offset](pf::MacroEditor& e, size_t i) { return e.duplicateSpan(i, offset); },
                                      offset);
                              },
                              22.f));
    this->track(ui::addButton(menu, {113.f, kToolbar2Y}, "Split", 62, 0.4f,
                              [this] {
                                  if (m_selected < 0 || m_selected >= static_cast<int>(m_spans.size())) {
                                      this->say("Tap a click in the list first.", false);
                                      return;
                                  }
                                  auto const& s = m_spans[static_cast<size_t>(m_selected)];
                                  uint32_t at = s.start + std::max<uint32_t>(1, s.length() / 2);
                                  this->editSelected(
                                      [at](pf::MacroEditor& e, size_t i) { return e.splitSpan(i, at, 1); });
                              },
                              22.f));
    this->track(ui::addButton(menu, {197.f, kToolbar2Y}, "Merge next", 90, 0.4f,
                              [this] {
                                  this->editSelected(
                                      [](pf::MacroEditor& e, size_t i) { return e.mergeWithNext(i); });
                              },
                              22.f));
    this->track(ui::addButton(menu, {276.f, kToolbar2Y}, "Delete", 62, 0.4f,
                              [this] {
                                  this->editSelected(
                                      [](pf::MacroEditor& e, size_t i) { return e.removeSpan(i); });
                              },
                              22.f));

    // -- add a click --
    this->track(ui::addLabel(layer, "Add", {14.f, kAddRowY}, 0.4f, "bigFont.fnt", {0.f, 0.5f}));
    m_addStart = ui::addNumberInput(layer, {92.f, kAddRowY}, 72.f, "start", "");
    m_addLength = ui::addNumberInput(layer, {168.f, kAddRowY}, 60.f, "len", "5", 5);
    this->track(m_addStart);
    this->track(m_addLength);
    m_addButtonBtn = ui::addButton(menu, {235.f, kAddRowY}, pf::buttonName(m_addButton), 60, 0.42f, [this] {
        // cycle Jump -> Left -> Right
        switch (m_addButton) {
            case pf::Button::Jump: m_addButton = pf::Button::Left; break;
            case pf::Button::Left: m_addButton = pf::Button::Right; break;
            default: m_addButton = pf::Button::Jump; break;
        }
        ui::relabel(m_addButtonBtn, pf::buttonName(m_addButton));
    }, 22.f);
    m_addPlayerBtn = ui::addButton(menu, {286.f, kAddRowY}, m_addPlayer2 ? "P2" : "P1", 36, 0.42f, [this] {
        m_addPlayer2 = !m_addPlayer2;
        ui::relabel(m_addPlayerBtn, m_addPlayer2 ? "P2" : "P1");
    }, 22.f);
    this->track(m_addButtonBtn);
    this->track(m_addPlayerBtn);
    this->track(ui::addButton(menu, {342.f, kAddRowY}, "Add click", 66, 0.42f, [this] { this->addClick(); }, 22.f));

    this->refreshList();
}

void EditorPopup::buildToolsPage() {
    auto layer = m_mainLayer;
    auto menu = m_buttonMenu;

    // inputs A, B, C
    char const* names[3] = {"A", "B", "C"};
    char const* initial[3] = {"0", "0", "1"};
    TextInput** inputs[3] = {&m_inA, &m_inB, &m_inC};
    for (int k = 0; k < 3; ++k) {
        float x0 = 12.f + 132.f * static_cast<float>(k);
        this->track(ui::addLabel(layer, names[k], {x0 + 8.f, 214.f}, 0.5f, "goldFont.fnt"));
        *inputs[k] = ui::addNumberInput(layer, {x0 + 70.f, 214.f}, 96.f, names[k], initial[k], 9,
                                        k == 2 ? CommonFilter::Int : CommonFilter::Uint);
        this->track(*inputs[k]);
    }

    // the operations, two per row
    for (int i = 0; i < kToolCount; ++i) {
        float x = (i % 2 == 0) ? 107.f : 313.f;
        float y = 186.f - 26.f * static_cast<float>(i / 2);
        this->track(ui::addButton(menu, {x, y}, kToolCaptions[i], 192, 0.42f, [this, i] { this->runTool(i); }, 22.f));
    }

    this->track(ui::addLabel(layer, "A and B are frames. C is a number of frames (negative = earlier).",
                             {kW / 2.f, 26.f}, 0.5f, "chatFont.fnt", {0.5f, 0.5f}, kW - 30.f));
    this->track(ui::addLabel(layer, "Every change can be undone with the Undo button.", {kW / 2.f, 12.f}, 0.5f,
                             "chatFont.fnt", {0.5f, 0.5f}, kW - 30.f));
}

// ------------------------------------------------------------------------------------------
// the click list
// ------------------------------------------------------------------------------------------

size_t EditorPopup::pageCount() const {
    size_t n = m_spans.size();
    size_t rows = static_cast<size_t>(kRows);
    return std::max<size_t>(1, (n + rows - 1) / rows);
}

void EditorPopup::reloadSpans() {
    m_spans = Engine::get().macro().spans();
    if (m_selected >= static_cast<int>(m_spans.size())) m_selected = static_cast<int>(m_spans.size()) - 1;
    int pages = static_cast<int>(this->pageCount());
    m_page = std::clamp(m_page, 0, pages - 1);
}

void EditorPopup::goToPage(int page) {
    int pages = static_cast<int>(this->pageCount());
    m_page = std::clamp(page, 0, pages - 1);
    this->refreshHeader();
    this->refreshList();
}

void EditorPopup::select(int idx) {
    m_selected = idx;
    this->refreshList();
}

void EditorPopup::reselect(pf::Span const& before, int64_t startDelta) {
    int64_t wanted = static_cast<int64_t>(before.start) + startDelta;
    for (size_t i = 0; i < m_spans.size(); ++i) {
        auto const& s = m_spans[i];
        if (s.button == before.button && s.player2 == before.player2 && static_cast<int64_t>(s.start) == wanted) {
            m_selected = static_cast<int>(i);
            m_page = static_cast<int>(i) / kRows;
            return;
        }
    }
}

void EditorPopup::refreshList() {
    if (m_tab != Tab::Clicks) return;
    for (auto node : m_rowNodes) ui::removeSafely(node);
    m_rowNodes.clear();

    double tps = Engine::get().macro().tps;
    int first = m_page * kRows;
    for (int r = 0; r < kRows; ++r) {
        int idx = first + r;
        if (idx >= static_cast<int>(m_spans.size())) break;
        pf::Span const& s = m_spans[static_cast<size_t>(idx)];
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

        float cy = kRowH * 0.5f;
        std::string end = s.open() ? std::string("hold") : frameText(s.end, s.endSub);
        std::string len = s.open() ? std::string("-") : std::to_string(s.length());
        ui::addLabel(box, fmt::format("#{}", idx + 1), {8.f, cy}, 0.5f, "chatFont.fnt", {0.f, 0.5f});
        ui::addLabel(box, fmt::format("{} {}", pf::buttonName(s.button), s.player2 ? "P2" : "P1"), {44.f, cy}, 0.5f,
                     "chatFont.fnt", {0.f, 0.5f});
        ui::addLabel(box, "start " + frameText(s.start, s.startSub), {116.f, cy}, 0.5f, "chatFont.fnt", {0.f, 0.5f});
        ui::addLabel(box, "end " + end, {196.f, cy}, 0.5f, "chatFont.fnt", {0.f, 0.5f});
        ui::addLabel(box, "len " + len, {272.f, cy}, 0.5f, "chatFont.fnt", {0.f, 0.5f});
        ui::addLabel(box, ui::seconds(s.start, tps), {330.f, cy}, 0.5f, "chatFont.fnt", {0.f, 0.5f});

        auto item = CCMenuItemExt::createSpriteExtra(box, [this, idx](CCMenuItemSpriteExtra*) { this->select(idx); });
        item->m_animationEnabled = false;
        item->setPosition({kListX + kListW * 0.5f, rowCenterY(r)});
        m_buttonMenu->addChild(item);
        m_rowNodes.push_back(item);
    }

    if (m_spans.empty()) {
        auto label = ui::addLabel(m_mainLayer, "No clicks yet. Record, generate or import a macro, or add one below.",
                                  {kW / 2.f, kListTop - kRows * kRowH * 0.5f}, 0.6f, "chatFont.fnt", {0.5f, 0.5f},
                                  kListW - 20.f);
        label->setZOrder(2);
        m_rowNodes.push_back(label);
    }
}

// ------------------------------------------------------------------------------------------
// editing
// ------------------------------------------------------------------------------------------

void EditorPopup::finishEdit(pf::EditResult const& result, pf::Span const* before, int64_t startDelta) {
    std::string text = result.message;
    if (text.empty()) text = result.ok ? "Done" : "That did not work";
    this->say(text, result.ok);
    this->reloadSpans();
    if (result.ok && before) this->reselect(*before, startDelta);
    this->refreshAll();
}

template <class F>
void EditorPopup::editSelected(F&& op, int64_t startDelta) {
    if (!this->canEdit()) return;
    if (m_selected < 0 || m_selected >= static_cast<int>(m_spans.size())) {
        this->say("Tap a click in the list first.", false);
        return;
    }
    size_t idx = static_cast<size_t>(m_selected);
    pf::Span before = m_spans[idx];
    pf::EditResult result = op(Engine::get().editor(), idx);
    this->finishEdit(result, &before, startDelta);
}

template <class F>
void EditorPopup::editMacro(F&& op) {
    if (!this->canEdit()) return;
    pf::EditResult result = op(Engine::get().editor());
    this->finishEdit(result, nullptr, 0);
}

void EditorPopup::addClick() {
    if (!m_addStart || !m_addLength) return;
    std::string startText = m_addStart->getString();
    if (startText.empty()) {
        this->say("Type the frame where the click starts.", false);
        return;
    }
    uint32_t start = ui::parseUint(startText, 0);
    uint32_t length = std::max<uint32_t>(1, ui::parseUint(m_addLength->getString(), 5));
    if (!this->canEdit()) return;
    pf::EditResult result = Engine::get().editor().insertSpan(start, length, m_addButton, m_addPlayer2);
    pf::Span probe;
    probe.start = start;
    probe.button = m_addButton;
    probe.player2 = m_addPlayer2;
    this->finishEdit(result, &probe, 0);
}

void EditorPopup::runTool(int which) {
    uint32_t a = ui::parseUint(m_inA ? m_inA->getString() : std::string(), 0);
    uint32_t b = ui::parseUint(m_inB ? m_inB->getString() : std::string(), 0);
    int64_t c = ui::parseInt(m_inC ? m_inC->getString() : std::string(), 0);
    switch (which) {
        case 0: this->editMacro([=](pf::MacroEditor& e) { return e.shiftFrom(a, c); }); break;
        case 1: this->editMacro([=](pf::MacroEditor& e) { return e.shiftRange(a, b, c); }); break;
        case 2: this->editMacro([=](pf::MacroEditor& e) { return e.deleteRange(a, b, false); }); break;
        case 3: this->editMacro([=](pf::MacroEditor& e) { return e.deleteRange(a, b, true); }); break;
        case 4: this->editMacro([=](pf::MacroEditor& e) { return e.trimAfter(a); }); break;
        case 5: this->editMacro([=](pf::MacroEditor& e) { return e.removeShortHolds(a); }); break;
        case 6: this->editMacro([=](pf::MacroEditor& e) { return e.fillShortGaps(a); }); break;
        case 7: this->editMacro([=](pf::MacroEditor& e) { return e.snapToGrid(a); }); break;
        case 8: this->editMacro([](pf::MacroEditor& e) { return e.snapSubFrames(); }); break;
        case 9: this->editMacro([=](pf::MacroEditor& e) { return e.retimeTps(static_cast<double>(a)); }); break;
        case 10: {
            Ref<EditorPopup> self(this);
            createQuickPopup("Clear all clicks", "Remove every click from the macro in memory?\n(Undo brings them back.)",
                             "Cancel", "Clear", [self](FLAlertLayer*, bool confirmed) {
                                 if (!confirmed) return;
                                 self->editMacro([](pf::MacroEditor& e) { return e.clearAll(); });
                             });
            break;
        }
        default: break;
    }
}

}  // namespace apf
