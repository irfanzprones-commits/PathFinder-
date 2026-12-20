#include "Macro.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace pf {

namespace {

constexpr size_t kMaxUndo = 256;

bool frameLess(Action const& a, Action const& b) {
    if (a.frame != b.frame) return a.frame < b.frame;
    return a.sub < b.sub;
}

bool spanLess(Span const& a, Span const& b) {
    if (a.start != b.start) return a.start < b.start;
    if (a.startSub != b.startSub) return a.startSub < b.startSub;
    if (a.button != b.button) return static_cast<int>(a.button) < static_cast<int>(b.button);
    return a.player2 < b.player2;
}

std::string frames(int64_t n) {
    return std::to_string(n) + (n == 1 ? " frame" : " frames");
}

}  // namespace

// ------------------------------------------------------------------------------------------
// Macro
// ------------------------------------------------------------------------------------------

size_t Macro::normalize() {
    for (auto& a : m_actions) a.sub = a.sub ? 1 : 0;
    std::stable_sort(m_actions.begin(), m_actions.end(), frameLess);

    bool held[6] = {false, false, false, false, false, false};
    std::vector<Action> out;
    out.reserve(m_actions.size());
    size_t dropped = 0;
    for (auto const& a : m_actions) {
        int k = keyIndex(a.button, a.player2);
        if (k < 0 || held[k] == a.down) {
            ++dropped;
            continue;
        }
        held[k] = a.down;
        out.push_back(a);
    }
    m_actions.swap(out);
    return dropped;
}

size_t Macro::setActions(std::vector<Action> actions) {
    m_actions = std::move(actions);
    return normalize();
}

size_t Macro::add(Action const& a) {
    m_actions.push_back(a);
    return normalize();
}

std::vector<Span> Macro::spans() const {
    std::vector<Span> out;
    int open[6] = {-1, -1, -1, -1, -1, -1};
    for (auto const& a : m_actions) {
        int k = keyIndex(a.button, a.player2);
        if (k < 0) continue;
        if (a.down) {
            if (open[k] >= 0) continue;
            Span s;
            s.start = a.frame;
            s.startSub = a.sub;
            s.button = a.button;
            s.player2 = a.player2;
            s.end = kOpenEnd;
            out.push_back(s);
            open[k] = static_cast<int>(out.size()) - 1;
        } else {
            if (open[k] < 0) continue;
            out[static_cast<size_t>(open[k])].end = a.frame;
            out[static_cast<size_t>(open[k])].endSub = a.sub;
            open[k] = -1;
        }
    }
    std::stable_sort(out.begin(), out.end(), spanLess);
    return out;
}

void Macro::setSpans(std::vector<Span> spans) {
    std::vector<Span> perKey[6];
    for (auto s : spans) {
        int k = keyIndex(s.button, s.player2);
        if (k < 0) continue;
        s.startSub = s.startSub ? 1 : 0;
        s.endSub = s.endSub ? 1 : 0;
        if (!s.open() && s.end < s.start) s.end = s.start;
        perKey[k].push_back(s);
    }

    std::vector<Action> acts;
    for (int k = 0; k < 6; ++k) {
        auto& v = perKey[k];
        std::stable_sort(v.begin(), v.end(), spanLess);
        std::vector<Span> merged;
        for (auto const& s : v) {
            if (!merged.empty()) {
                Span& cur = merged.back();
                if (cur.open() || s.start < cur.end) {
                    // overlapping holds of the same button are one hold
                    if (cur.open() || s.open()) {
                        cur.end = kOpenEnd;
                    } else if (s.end > cur.end) {
                        cur.end = s.end;
                        cur.endSub = s.endSub;
                    }
                    continue;
                }
            }
            merged.push_back(s);
        }
        for (auto const& s : merged) {
            Action down;
            down.frame = s.start;
            down.sub = s.startSub;
            down.button = s.button;
            down.player2 = s.player2;
            down.down = true;
            acts.push_back(down);
            if (!s.open()) {
                Action up = down;
                up.frame = s.end;
                up.sub = s.endSub;
                up.down = false;
                acts.push_back(up);
            }
        }
    }
    // stable sort keeps the per-button order (release before the next press at the same frame)
    m_actions = std::move(acts);
    normalize();
}

uint32_t Macro::lastFrame() const {
    return m_actions.empty() ? 0u : m_actions.back().frame;
}

uint32_t Macro::pressCount() const {
    uint32_t n = 0;
    for (auto const& a : m_actions)
        if (a.down) ++n;
    return n;
}

InputMask Macro::maskAt(uint32_t frame) const {
    InputMask m = 0;
    for (auto const& a : m_actions) {
        if (a.frame > frame) break;
        InputMask bit = maskBit(a.button, a.player2);
        m = a.down ? static_cast<InputMask>(m | bit) : static_cast<InputMask>(m & ~bit);
    }
    return m;
}

InputMask Macro::maskBefore(uint32_t frame) const {
    return frame == 0 ? InputMask{0} : maskAt(frame - 1);
}

std::vector<Action> Macro::actionsBefore(uint32_t frame) const {
    std::vector<Action> out;
    for (auto const& a : m_actions) {
        if (a.frame >= frame) break;
        out.push_back(a);
    }
    return out;
}

void Macro::cutAt(uint32_t frame) {
    auto it = std::find_if(m_actions.begin(), m_actions.end(),
                           [&](Action const& a) { return a.frame >= frame; });
    m_actions.erase(it, m_actions.end());
}

bool Macro::hasSubSteps() const {
    for (auto const& a : m_actions)
        if (a.sub) return true;
    return false;
}

// ------------------------------------------------------------------------------------------
// MaskCursor
// ------------------------------------------------------------------------------------------

InputMask MaskCursor::at(uint32_t frame) {
    if (frame < m_last) reset();
    m_last = frame;
    auto const& acts = m_->actions();
    while (m_i < acts.size() && acts[m_i].frame <= frame) {
        InputMask bit = maskBit(acts[m_i].button, acts[m_i].player2);
        m_mask = acts[m_i].down ? static_cast<InputMask>(m_mask | bit)
                                : static_cast<InputMask>(m_mask & ~bit);
        ++m_i;
    }
    return m_mask;
}

// ------------------------------------------------------------------------------------------
// MacroEditor
// ------------------------------------------------------------------------------------------

void MacroEditor::setMacro(Macro m) {
    m_macro = std::move(m);
    m_undo.clear();
    m_redo.clear();
}

void MacroEditor::pushUndo(std::vector<Action> before) {
    m_undo.push_back(std::move(before));
    if (m_undo.size() > kMaxUndo) m_undo.erase(m_undo.begin());
    m_redo.clear();
}

bool MacroEditor::undo() {
    if (m_undo.empty()) return false;
    m_redo.push_back(m_macro.actions());
    auto prev = std::move(m_undo.back());
    m_undo.pop_back();
    m_macro.setActions(std::move(prev));
    return true;
}

bool MacroEditor::redo() {
    if (m_redo.empty()) return false;
    m_undo.push_back(m_macro.actions());
    auto next = std::move(m_redo.back());
    m_redo.pop_back();
    m_macro.setActions(std::move(next));
    return true;
}

EditResult MacroEditor::editSpans(std::function<EditResult(std::vector<Span>&)> const& fn) {
    auto before = m_macro.actions();
    auto spans = m_macro.spans();
    EditResult r = fn(spans);
    if (!r.ok) return r;
    m_macro.setSpans(std::move(spans));
    if (m_macro.actions() == before) {
        return EditResult::success(r.message.empty() ? "Nothing changed" : r.message);
    }
    pushUndo(std::move(before));
    return r;
}

EditResult MacroEditor::editActions(std::function<EditResult(std::vector<Action>&)> const& fn) {
    auto before = m_macro.actions();
    auto acts = before;
    EditResult r = fn(acts);
    if (!r.ok) return r;
    size_t dropped = m_macro.setActions(std::move(acts));
    if (m_macro.actions() == before) {
        return EditResult::success(r.message.empty() ? "Nothing changed" : r.message);
    }
    pushUndo(std::move(before));
    if (dropped > 0) {
        if (!r.message.empty()) r.message += ". ";
        r.message += std::to_string(dropped) + " redundant event(s) merged";
    }
    return r;
}

EditResult MacroEditor::insertSpan(uint32_t start, uint32_t length, Button b, bool player2) {
    if (keyIndex(b, player2) < 0) return EditResult::fail("Unsupported button");
    if (length == 0) length = 1;
    return editSpans([&](std::vector<Span>& spans) {
        Span s;
        s.start = start;
        s.end = start + length;
        s.button = b;
        s.player2 = player2;
        spans.push_back(s);
        return EditResult::success("Click added (overlapping clicks are merged)");
    });
}

EditResult MacroEditor::removeSpan(size_t idx) {
    return editSpans([&](std::vector<Span>& spans) {
        if (idx >= spans.size()) return EditResult::fail("No such click");
        spans.erase(spans.begin() + static_cast<std::ptrdiff_t>(idx));
        return EditResult::success("Click removed");
    });
}

EditResult MacroEditor::moveSpan(size_t idx, int64_t delta) {
    return editSpans([&](std::vector<Span>& spans) {
        if (idx >= spans.size()) return EditResult::fail("No such click");
        Span& s = spans[idx];
        int64_t ns = static_cast<int64_t>(s.start) + delta;
        if (ns < 0) ns = 0;
        int64_t shift = ns - static_cast<int64_t>(s.start);
        s.start = static_cast<uint32_t>(ns);
        if (!s.open()) s.end = static_cast<uint32_t>(static_cast<int64_t>(s.end) + shift);
        return EditResult::success("Moved to frame " + std::to_string(s.start));
    });
}

EditResult MacroEditor::resizeSpan(size_t idx, int64_t delta) {
    return editSpans([&](std::vector<Span>& spans) {
        if (idx >= spans.size()) return EditResult::fail("No such click");
        Span& s = spans[idx];
        if (s.open()) return EditResult::fail("This click is held to the end - use Set to close it");
        int64_t ne = static_cast<int64_t>(s.end) + delta;
        if (ne <= static_cast<int64_t>(s.start)) return EditResult::fail("A click must last at least 1 frame");
        s.end = static_cast<uint32_t>(ne);
        return EditResult::success("Length is now " + frames(static_cast<int64_t>(s.end - s.start)));
    });
}

EditResult MacroEditor::setSpan(size_t idx, uint32_t start, uint32_t end) {
    return editSpans([&](std::vector<Span>& spans) {
        if (idx >= spans.size()) return EditResult::fail("No such click");
        if (end != kOpenEnd && end <= start) return EditResult::fail("Release must come after the press");
        spans[idx].start = start;
        spans[idx].end = end;
        return EditResult::success("Click updated");
    });
}

EditResult MacroEditor::splitSpan(size_t idx, uint32_t at, uint32_t gap) {
    if (gap == 0) gap = 1;
    return editSpans([&](std::vector<Span>& spans) {
        if (idx >= spans.size()) return EditResult::fail("No such click");
        Span s = spans[idx];
        if (at <= s.start) return EditResult::fail("Split point must be inside the click");
        if (!s.open() && static_cast<uint64_t>(at) + gap >= s.end)
            return EditResult::fail("Split point must be inside the click");
        Span a = s;
        a.end = at;
        a.endSub = 0;
        Span b = s;
        b.start = at + gap;
        b.startSub = 0;
        spans[idx] = a;
        spans.push_back(b);
        return EditResult::success("Click split");
    });
}

EditResult MacroEditor::mergeWithNext(size_t idx) {
    return editSpans([&](std::vector<Span>& spans) {
        if (idx >= spans.size()) return EditResult::fail("No such click");
        size_t j = spans.size();
        for (size_t k = idx + 1; k < spans.size(); ++k) {
            if (spans[k].button == spans[idx].button && spans[k].player2 == spans[idx].player2) {
                j = k;
                break;
            }
        }
        if (j == spans.size()) return EditResult::fail("There is no later click on the same button");
        Span& a = spans[idx];
        Span const& b = spans[j];
        if (a.open() || b.open()) {
            a.end = kOpenEnd;
        } else {
            a.end = std::max(a.end, b.end);
        }
        spans.erase(spans.begin() + static_cast<std::ptrdiff_t>(j));
        return EditResult::success("Clicks merged");
    });
}

EditResult MacroEditor::duplicateSpan(size_t idx, int64_t offset) {
    return editSpans([&](std::vector<Span>& spans) {
        if (idx >= spans.size()) return EditResult::fail("No such click");
        Span c = spans[idx];
        int64_t ns = static_cast<int64_t>(c.start) + offset;
        if (ns < 0) ns = 0;
        int64_t shift = ns - static_cast<int64_t>(c.start);
        c.start = static_cast<uint32_t>(ns);
        if (!c.open()) c.end = static_cast<uint32_t>(static_cast<int64_t>(c.end) + shift);
        spans.push_back(c);
        return EditResult::success("Click duplicated");
    });
}

EditResult MacroEditor::shiftFrom(uint32_t frame, int64_t delta) {
    return editActions([&](std::vector<Action>& a) {
        int64_t lastBefore = 0;
        int64_t firstShifted = std::numeric_limits<int64_t>::max();
        for (auto const& x : a) {
            if (x.frame < frame) lastBefore = std::max<int64_t>(lastBefore, x.frame);
            else firstShifted = std::min<int64_t>(firstShifted, x.frame);
        }
        if (firstShifted == std::numeric_limits<int64_t>::max())
            return EditResult::success("There is nothing at or after that frame");
        if (delta < 0 && firstShifted + delta < lastBefore) {
            return EditResult::fail("That would overlap earlier clicks (at most " +
                                    frames(firstShifted - lastBefore) + " earlier)");
        }
        for (auto& x : a)
            if (x.frame >= frame) x.frame = static_cast<uint32_t>(static_cast<int64_t>(x.frame) + delta);
        return EditResult::success("Shifted everything from frame " + std::to_string(frame) + " by " +
                                   frames(delta));
    });
}

EditResult MacroEditor::shiftRange(uint32_t from, uint32_t to, int64_t delta) {
    if (to < from) std::swap(from, to);
    return editActions([&](std::vector<Action>& a) {
        for (auto const& x : a) {
            if (x.frame >= from && x.frame <= to && static_cast<int64_t>(x.frame) + delta < 0)
                return EditResult::fail("That would move clicks before frame 0");
        }
        for (auto& x : a)
            if (x.frame >= from && x.frame <= to)
                x.frame = static_cast<uint32_t>(static_cast<int64_t>(x.frame) + delta);
        return EditResult::success("Range shifted by " + frames(delta));
    });
}

EditResult MacroEditor::deleteRange(uint32_t from, uint32_t to, bool closeGap) {
    if (to < from) std::swap(from, to);
    if (to == from) return EditResult::fail("The range is empty");
    return editSpans([&](std::vector<Span>& spans) {
        std::vector<Span> out;
        uint32_t removed = to - from;
        // The click that was cut at `from` and the one that was cut at `to` (per button).  When the
        // gap is closed the button never left the key, so they become a single click again.
        int headAt[6] = {-1, -1, -1, -1, -1, -1};
        int tailAt[6] = {-1, -1, -1, -1, -1, -1};
        for (auto const& s : spans) {
            bool endsBefore = !s.open() && s.end <= from;
            bool startsAfter = s.start >= to;
            if (endsBefore || startsAfter) {
                out.push_back(s);
                continue;
            }
            int k = keyIndex(s.button, s.player2);
            bool startsInside = s.start >= from;
            bool endsInside = !s.open() && s.end <= to;
            if (startsInside && endsInside) continue;  // fully removed
            if (!startsInside && endsInside) {          // keeps the head
                Span h = s;
                h.end = from;
                h.endSub = 0;
                out.push_back(h);
                if (k >= 0) headAt[k] = static_cast<int>(out.size()) - 1;
            } else if (startsInside && !endsInside) {   // keeps the tail
                Span t = s;
                t.start = to;
                t.startSub = 0;
                out.push_back(t);
                if (k >= 0) tailAt[k] = static_cast<int>(out.size()) - 1;
            } else if (closeGap) {                       // spans over the whole range: just shorter
                out.push_back(s);
            } else {                                     // spans over the whole range: leave a gap
                Span h = s;
                h.end = from;
                h.endSub = 0;
                Span t = s;
                t.start = to;
                t.startSub = 0;
                out.push_back(h);
                out.push_back(t);
            }
        }
        if (closeGap) {
            for (auto& s : out) {
                if (s.start >= to) s.start -= removed;
                if (!s.open() && s.end >= to) s.end -= removed;
            }
            std::vector<bool> drop(out.size(), false);
            for (int k = 0; k < 6; ++k) {
                if (headAt[k] < 0 || tailAt[k] < 0) continue;
                out[static_cast<size_t>(headAt[k])].end = out[static_cast<size_t>(tailAt[k])].end;
                drop[static_cast<size_t>(tailAt[k])] = true;
            }
            std::vector<Span> kept;
            for (size_t i = 0; i < out.size(); ++i)
                if (!drop[i]) kept.push_back(out[i]);
            out = std::move(kept);
        }
        spans = std::move(out);
        return EditResult::success("Deleted frames " + std::to_string(from) + "-" + std::to_string(to));
    });
}

EditResult MacroEditor::trimAfter(uint32_t frame) {
    return editSpans([&](std::vector<Span>& spans) {
        std::vector<Span> out;
        for (auto s : spans) {
            if (s.start >= frame) continue;
            if (s.open() || s.end > frame) {
                s.end = frame;
                s.endSub = 0;
            }
            out.push_back(s);
        }
        spans = std::move(out);
        return EditResult::success("Trimmed everything from frame " + std::to_string(frame));
    });
}

EditResult MacroEditor::removeShortHolds(uint32_t minFrames) {
    return editSpans([&](std::vector<Span>& spans) {
        size_t before = spans.size();
        spans.erase(std::remove_if(spans.begin(), spans.end(),
                                   [&](Span const& s) { return !s.open() && s.length() < minFrames; }),
                    spans.end());
        return EditResult::success(std::to_string(before - spans.size()) + " short click(s) removed");
    });
}

EditResult MacroEditor::fillShortGaps(uint32_t maxGap) {
    return editSpans([&](std::vector<Span>& spans) {
        std::stable_sort(spans.begin(), spans.end(), spanLess);
        size_t merges = 0;
        for (size_t i = 0; i < spans.size(); ++i) {
            if (spans[i].open()) continue;
            for (size_t j = i + 1; j < spans.size(); ++j) {
                if (spans[j].button != spans[i].button || spans[j].player2 != spans[i].player2) continue;
                if (spans[j].start >= spans[i].end && spans[j].start - spans[i].end <= maxGap) {
                    spans[i].end = spans[j].open() ? kOpenEnd : std::max(spans[i].end, spans[j].end);
                    spans.erase(spans.begin() + static_cast<std::ptrdiff_t>(j));
                    ++merges;
                    --i;  // re-check the grown span
                }
                break;  // only the next span on this button can be a neighbour
            }
        }
        return EditResult::success(std::to_string(merges) + " gap(s) filled");
    });
}

EditResult MacroEditor::snapToGrid(uint32_t grid) {
    if (grid <= 1) return EditResult::fail("Grid size must be at least 2 frames");
    return editSpans([&](std::vector<Span>& spans) {
        auto snap = [&](uint32_t v) {
            return static_cast<uint32_t>(((static_cast<uint64_t>(v) + grid / 2) / grid) * grid);
        };
        for (auto& s : spans) {
            s.start = snap(s.start);
            s.startSub = 0;
            if (!s.open()) {
                s.end = snap(s.end);
                s.endSub = 0;
                if (s.end <= s.start) s.end = s.start + grid;
            }
        }
        return EditResult::success("Snapped to a " + frames(grid) + " grid");
    });
}

EditResult MacroEditor::snapSubFrames() {
    return editSpans([&](std::vector<Span>& spans) {
        for (auto& s : spans) {
            s.startSub = 0;
            s.endSub = 0;
        }
        return EditResult::success("Sub-steps removed");
    });
}

EditResult MacroEditor::retimeTps(double newTps) {
    if (!(newTps > 0.0) || !(m_macro.tps > 0.0)) return EditResult::fail("Invalid tick rate");
    double f = newTps / m_macro.tps;
    EditResult r = editSpans([&](std::vector<Span>& spans) {
        for (auto& s : spans) {
            s.start = static_cast<uint32_t>(std::llround(static_cast<double>(s.start) * f));
            s.startSub = 0;
            if (!s.open()) {
                s.end = static_cast<uint32_t>(std::llround(static_cast<double>(s.end) * f));
                s.endSub = 0;
                if (s.end <= s.start) s.end = s.start + 1;
            }
        }
        return EditResult::success("Converted frames from " + std::to_string(static_cast<int>(m_macro.tps)) +
                                   " to " + std::to_string(static_cast<int>(newTps)) + " TPS");
    });
    if (r.ok) m_macro.tps = newTps;
    return r;
}

EditResult MacroEditor::clearAll() {
    return editActions([&](std::vector<Action>& a) {
        a.clear();
        return EditResult::success("All clicks removed");
    });
}

}  // namespace pf
