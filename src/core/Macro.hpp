// Macro = list of button press/release events on a frame timeline, plus the edit operations the
// click editor needs (all undoable).  Pure C++, no game dependencies.
#pragma once

#include "Types.hpp"

#include <functional>
#include <string>
#include <vector>

namespace pf {

struct Action {
    uint32_t frame = 0;
    uint8_t sub = 0;  // 0 = start of the frame, 1 = second half-step (only human recordings use it)
    Button button = Button::Jump;
    bool down = true;
    bool player2 = false;

    bool operator==(Action const& o) const {
        return frame == o.frame && sub == o.sub && button == o.button && down == o.down &&
               player2 == o.player2;
    }
    bool operator!=(Action const& o) const { return !(*this == o); }
};

// A "click": a button held from `start` until `end` (exclusive).  Derived view of the actions.
struct Span {
    uint32_t start = 0;
    uint32_t end = kOpenEnd;
    uint8_t startSub = 0;
    uint8_t endSub = 0;
    Button button = Button::Jump;
    bool player2 = false;

    bool open() const { return end == kOpenEnd; }
    uint32_t length() const { return open() ? 0u : (end >= start ? end - start : 0u); }
};

struct EditResult {
    bool ok = true;
    std::string message;

    static EditResult success(std::string m = {}) { return EditResult{true, std::move(m)}; }
    static EditResult fail(std::string m) { return EditResult{false, std::move(m)}; }
    explicit operator bool() const { return ok; }
};

// 0..5 or -1 for an unsupported button id.
inline int keyIndex(Button b, bool player2) {
    unsigned v = static_cast<unsigned>(b);
    if (v < 1 || v > 3) return -1;
    return static_cast<int>(v - 1u) + (player2 ? 3 : 0);
}

class Macro {
public:
    std::string name;
    std::string levelName;
    std::string author;
    std::string notes;
    int64_t levelId = 0;
    double tps = 240.0;
    uint64_t seed = 0;  // RNG seed the level was recorded/generated with (0 = unknown)
    bool platformer = false;

    std::vector<Action> const& actions() const { return m_actions; }
    bool empty() const { return m_actions.empty(); }
    size_t size() const { return m_actions.size(); }
    void clear() { m_actions.clear(); }

    // Replace everything (sorted + normalised).  Returns how many redundant events were dropped.
    size_t setActions(std::vector<Action> actions);
    size_t add(Action const& a);
    // Stable sort by (frame, sub) and drop events that don't change anything (press while held...).
    size_t normalize();

    std::vector<Span> spans() const;
    void setSpans(std::vector<Span> spans);

    uint32_t lastFrame() const;
    uint32_t pressCount() const;
    // Buttons held after applying every action with frame <= `frame` / < `frame`.
    InputMask maskAt(uint32_t frame) const;
    InputMask maskBefore(uint32_t frame) const;

    // Events strictly before `frame` (a held button stays held).
    std::vector<Action> actionsBefore(uint32_t frame) const;
    // Drop every event at or after `frame`.
    void cutAt(uint32_t frame);
    // Zero all sub-steps (needed before the generator replays a human recording).
    bool hasSubSteps() const;

private:
    std::vector<Action> m_actions;
};

// Walks a macro forward in time; `at(frame)` must be called with non-decreasing frames
// (a smaller frame silently restarts from the beginning).
class MaskCursor {
public:
    explicit MaskCursor(Macro const& m) : m_(&m) {}
    InputMask at(uint32_t frame);
    void reset() {
        m_i = 0;
        m_mask = 0;
        m_last = 0;
    }

private:
    Macro const* m_;
    size_t m_i = 0;
    InputMask m_mask = 0;
    uint32_t m_last = 0;
};

// Undo/redo + every edit the click editor offers.  Span indices refer to Macro::spans() order.
class MacroEditor {
public:
    MacroEditor() = default;
    explicit MacroEditor(Macro m) : m_macro(std::move(m)) {}

    Macro& macro() { return m_macro; }
    Macro const& macro() const { return m_macro; }
    void setMacro(Macro m);

    bool canUndo() const { return !m_undo.empty(); }
    bool canRedo() const { return !m_redo.empty(); }
    bool undo();
    bool redo();
    size_t undoDepth() const { return m_undo.size(); }

    // -- single click edits ---------------------------------------------------------------
    EditResult insertSpan(uint32_t start, uint32_t length, Button b = Button::Jump,
                          bool player2 = false);
    EditResult removeSpan(size_t idx);
    EditResult moveSpan(size_t idx, int64_t deltaFrames);
    EditResult resizeSpan(size_t idx, int64_t deltaLength);
    EditResult setSpan(size_t idx, uint32_t start, uint32_t end);  // end == kOpenEnd: hold forever
    EditResult splitSpan(size_t idx, uint32_t atFrame, uint32_t gap = 1);
    EditResult mergeWithNext(size_t idx);
    EditResult duplicateSpan(size_t idx, int64_t offsetFrames);

    // -- bulk edits -------------------------------------------------------------------------
    EditResult shiftFrom(uint32_t frame, int64_t delta);                // everything at/after frame
    EditResult shiftRange(uint32_t from, uint32_t to, int64_t delta);   // inclusive range
    EditResult deleteRange(uint32_t from, uint32_t to, bool closeGap);  // [from, to)
    EditResult trimAfter(uint32_t frame);
    EditResult removeShortHolds(uint32_t minFrames);
    EditResult fillShortGaps(uint32_t maxGapFrames);
    EditResult snapToGrid(uint32_t grid);
    EditResult snapSubFrames();
    EditResult retimeTps(double newTps);
    EditResult clearAll();

private:
    EditResult editSpans(std::function<EditResult(std::vector<Span>&)> const& fn);
    EditResult editActions(std::function<EditResult(std::vector<Action>&)> const& fn);
    void pushUndo(std::vector<Action> before);

    Macro m_macro;
    std::vector<std::vector<Action>> m_undo;
    std::vector<std::vector<Action>> m_redo;
};

}  // namespace pf
