// The macro manager: the saved macros (library), CSV files waiting in the imports folder, save,
// load, delete, export, and shortcuts to the mod's folders.
#pragma once

#include <Geode/Geode.hpp>

#include <string>
#include <vector>

namespace apf {

class ManagerPopup : public geode::Popup {
public:
    static void open();

    ~ManagerPopup() override;

protected:
    enum class Source { Library, Imports };

    static ManagerPopup* create();
    bool init() override;

    void buildStatic();
    void switchSource(Source source);
    void reload();
    void refreshList();
    void refreshHeader();
    void goToPage(int page);
    void select(int idx);
    size_t pageCount() const;
    std::string selectedName() const;
    std::string typedName() const;
    bool canChangeMacro();

    void say(std::string const& text, bool ok);
    void clearMessage(float dt);
    void showSummary();

    void loadSelected();
    void deleteSelected();
    void importSelected();
    void saveTyped();
    void exportTyped();
    void doSave(std::string const& name);

    Source m_source = Source::Library;
    std::vector<std::string> m_names;
    int m_selected = -1;
    int m_page = 0;
    bool m_messageActive = false;

    std::vector<cocos2d::CCNode*> m_rowNodes;

    cocos2d::CCLabelBMFont* m_info = nullptr;
    cocos2d::CCLabelBMFont* m_pageLabel = nullptr;
    geode::TextInput* m_nameInput = nullptr;
    CCMenuItemSpriteExtra* m_libraryTab = nullptr;
    CCMenuItemSpriteExtra* m_importsTab = nullptr;
    CCMenuItemSpriteExtra* m_prevBtn = nullptr;
    CCMenuItemSpriteExtra* m_nextBtn = nullptr;
    CCMenuItemSpriteExtra* m_loadBtn = nullptr;
    CCMenuItemSpriteExtra* m_deleteBtn = nullptr;
    CCMenuItemSpriteExtra* m_importBtn = nullptr;
};

}  // namespace apf
