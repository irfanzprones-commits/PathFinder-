// The click editor: a list of every click in the macro in memory (pressed at frame A, released at
// frame B) with per-click tools, bulk tools, undo and redo.  All edits go through pf::MacroEditor.
#pragma once

#include <Geode/Geode.hpp>

#include "../core/Macro.hpp"

#include <string>
#include <vector>

namespace apf {

class EditorPopup : public geode::Popup {
public:
    static void open();

    ~EditorPopup() override;

protected:
    enum class Tab { Clicks, Tools };

    static EditorPopup* create();
    bool init() override;

    // layout
    void buildHeader();
    void buildPage();
    void buildClicksPage();
    void buildToolsPage();
    void clearPage();
    void switchTab(Tab tab);
    void refreshList();
    void refreshHeader();
    void refreshAll();
    void track(cocos2d::CCNode* node);

    // selection / paging
    void reloadSpans();
    void select(int idx);
    void goToPage(int page);
    size_t pageCount() const;
    void reselect(pf::Span const& before, int64_t startDelta);

    // editing
    bool canEdit();
    void say(std::string const& text, bool ok);
    void clearMessage(float dt);
    void showSummary();
    void finishEdit(pf::EditResult const& result, pf::Span const* before, int64_t startDelta);
    template <class F>
    void editSelected(F&& op, int64_t startDelta = 0);
    template <class F>
    void editMacro(F&& op);
    void addClick();
    void runTool(int which);

    Tab m_tab = Tab::Clicks;
    std::vector<pf::Span> m_spans;
    int m_selected = -1;
    int m_page = 0;
    std::string m_message;
    bool m_messageActive = false;

    std::vector<cocos2d::CCNode*> m_pageNodes;  // everything that belongs to the current tab
    std::vector<cocos2d::CCNode*> m_rowNodes;   // the visible list rows

    cocos2d::CCLabelBMFont* m_info = nullptr;
    cocos2d::CCLabelBMFont* m_pageLabel = nullptr;
    CCMenuItemSpriteExtra* m_clicksTab = nullptr;
    CCMenuItemSpriteExtra* m_toolsTab = nullptr;
    CCMenuItemSpriteExtra* m_prevBtn = nullptr;
    CCMenuItemSpriteExtra* m_nextBtn = nullptr;

    // "add a click" row
    geode::TextInput* m_addStart = nullptr;
    geode::TextInput* m_addLength = nullptr;
    CCMenuItemSpriteExtra* m_addButtonBtn = nullptr;
    CCMenuItemSpriteExtra* m_addPlayerBtn = nullptr;
    pf::Button m_addButton = pf::Button::Jump;
    bool m_addPlayer2 = false;

    // tools page
    geode::TextInput* m_inA = nullptr;
    geode::TextInput* m_inB = nullptr;
    geode::TextInput* m_inC = nullptr;
};

}  // namespace apf
