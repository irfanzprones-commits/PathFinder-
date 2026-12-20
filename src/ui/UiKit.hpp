// Small helpers shared by the popups.  Every position is a plain panel coordinate:
// (0, 0) is the bottom-left corner of the popup's panel and y grows upwards, which is also the
// coordinate system of `m_mainLayer` and `m_buttonMenu` inside a geode::Popup.
#pragma once

#include <Geode/Geode.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

namespace apf::ui {

using namespace geode::prelude;

// Button looks.  Only textures that every GD install ships are used.
enum class Look { Normal, Active, Dim };

inline char const* lookTexture(Look look) {
    switch (look) {
        case Look::Active: return "GJ_button_02.png";
        case Look::Dim: return "GJ_button_04.png";
        default: return "GJ_button_01.png";
    }
}

// A text button with a fixed width (and, if `height` > 0, a fixed height).  `cb` is called as `cb()`.
template <class F>
CCMenuItemSpriteExtra* button(char const* text, int width, float scale, F&& cb, float height = 0.f,
                              Look look = Look::Normal) {
    auto sprite = ButtonSprite::create(text, width, 0, scale, true, "goldFont.fnt", lookTexture(look), height);
    return CCMenuItemExt::createSpriteExtra(
        sprite, [fn = std::forward<F>(cb)](CCMenuItemSpriteExtra*) mutable { fn(); });
}

// Creates a button, places it at `pos` (its centre) in `menu` and returns it.
template <class F>
CCMenuItemSpriteExtra* addButton(CCMenu* menu, CCPoint pos, char const* text, int width, float scale, F&& cb,
                                 float height = 0.f, Look look = Look::Normal) {
    auto item = button(text, width, scale, std::forward<F>(cb), height, look);
    item->setPosition(pos);
    menu->addChild(item);
    return item;
}

// Remove a node that may be the one whose callback is running right now.  The extra retain/autorelease
// keeps it alive until the end of the frame instead of destroying it inside its own callback.
inline void removeSafely(CCNode* node) {
    if (!node) return;
    node->retain();
    node->removeFromParent();
    node->autorelease();
}

// Swap the background of a button made with `button()` (for tab buttons and the like).
inline void relook(CCMenuItemSpriteExtra* item, Look look) {
    if (!item) return;
    if (auto spr = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) spr->updateBGImage(lookTexture(look));
}

// Change the caption of a button made with `button()`.
inline void relabel(CCMenuItemSpriteExtra* item, char const* text) {
    if (!item) return;
    if (auto spr = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) spr->setString(text);
}

// Scale a label so that it is never wider than `maxWidth` (0 = no limit).
inline void fitLabel(CCLabelBMFont* label, float baseScale, float maxWidth) {
    if (!label) return;
    label->setScale(baseScale);
    if (maxWidth <= 0.f) return;
    float width = label->getContentSize().width * baseScale;
    if (width > maxWidth && width > 0.f) label->setScale(baseScale * maxWidth / width);
}

inline CCLabelBMFont* addLabel(CCNode* parent, std::string const& text, CCPoint pos, float scale = 0.5f,
                               char const* font = "bigFont.fnt", CCPoint anchor = {0.5f, 0.5f},
                               float maxWidth = 0.f) {
    auto label = CCLabelBMFont::create(text.c_str(), font);
    label->setAnchorPoint(anchor);
    label->setPosition(pos);
    fitLabel(label, scale, maxWidth);
    parent->addChild(label);
    return label;
}

inline void setLabel(CCLabelBMFont* label, std::string const& text, float baseScale, float maxWidth = 0.f) {
    if (!label) return;
    label->setString(text.c_str());
    fitLabel(label, baseScale, maxWidth);
}

// A dark rounded box.  `pos` is the bottom-left corner.
inline CCScale9Sprite* addBox(CCNode* parent, CCPoint pos, CCSize size, GLubyte opacity = 90, int z = 1) {
    auto box = CCScale9Sprite::create("square02b_001.png", {0.f, 0.f, 80.f, 80.f});
    box->setColor({0, 0, 0});
    box->setOpacity(opacity);
    box->setContentSize(size);
    box->setAnchorPoint({0.f, 0.f});
    box->setPosition(pos);
    parent->addChild(box, z);
    return box;
}

// Only digits are accepted; anything else (or nothing) gives `fallback`.
inline uint32_t parseUint(std::string const& text, uint32_t fallback = 0) {
    if (text.empty() || text.size() > 9) return fallback;
    uint64_t value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return fallback;
        value = value * 10 + static_cast<uint64_t>(c - '0');
    }
    return static_cast<uint32_t>(value);
}

inline int64_t parseInt(std::string const& text, int64_t fallback = 0) {
    bool negative = !text.empty() && text[0] == '-';
    std::string digits = negative ? text.substr(1) : text;
    if (digits.empty() || digits.size() > 9) return fallback;
    int64_t value = 0;
    for (char c : digits) {
        if (c < '0' || c > '9') return fallback;
        value = value * 10 + (c - '0');
    }
    return negative ? -value : value;
}

// 1234 frames at 240 TPS -> "5.14 s"
inline std::string seconds(uint32_t frames, double tps) {
    if (tps <= 0.0) tps = 240.0;
    return fmt::format("{:.2f} s", static_cast<double>(frames) / tps);
}

// A TextInput that only accepts digits (or, with CommonFilter::Int, a leading minus as well).
inline TextInput* addNumberInput(CCNode* parent, CCPoint pos, float width, std::string const& placeholder,
                                 std::string const& initial, size_t maxChars = 9,
                                 CommonFilter filter = CommonFilter::Uint) {
    auto input = TextInput::create(width, placeholder, "bigFont.fnt");
    input->setCommonFilter(filter);
    input->setMaxCharCount(maxChars);
    input->setString(initial);
    input->ignoreAnchorPointForPosition(false);
    input->setAnchorPoint({0.5f, 0.5f});
    input->setPosition(pos);
    parent->addChild(input);
    return input;
}

}  // namespace apf::ui
