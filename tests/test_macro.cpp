#include "Macro.hpp"
#include "TestUtil.hpp"

using namespace pf;

namespace {

Action A(uint32_t frame, bool down, Button b = Button::Jump, bool p2 = false, uint8_t sub = 0) {
    Action a;
    a.frame = frame;
    a.sub = sub;
    a.button = b;
    a.down = down;
    a.player2 = p2;
    return a;
}

// clicks [10,15) [30,34) [50,60)
Macro threeClicks() {
    Macro m;
    m.setActions({A(10, true), A(15, false), A(30, true), A(34, false), A(50, true), A(60, false)});
    return m;
}

std::string dump(Macro const& m) {
    std::string out;
    for (auto const& s : m.spans()) {
        out += "[" + std::to_string(s.start) + ",";
        out += s.open() ? std::string("open") : std::to_string(s.end);
        out += ")";
    }
    return out;
}

}  // namespace

TEST(macro_normalize_drops_redundant_events) {
    Macro m;
    size_t dropped = m.setActions({A(20, false), A(10, true), A(12, true), A(20, false), A(25, false)});
    CHECK_EQ(dropped, 3u);  // release before any press, press while held, second release
    CHECK_EQ(m.size(), 2u);
    CHECK_EQ(m.actions()[0].frame, 10u);
    CHECK(m.actions()[0].down);
    CHECK_EQ(m.actions()[1].frame, 20u);
    CHECK(!m.actions()[1].down);
}

TEST(macro_sorts_stably_and_keeps_release_before_repress) {
    Macro m;
    // same frame: release, then press again (a re-click)
    m.setActions({A(10, true), A(30, false), A(30, true), A(40, false)});
    CHECK_EQ(m.size(), 4u);
    CHECK(!m.actions()[1].down);
    CHECK(m.actions()[2].down);
    CHECK_EQ(m.pressCount(), 2u);
}

TEST(macro_spans_roundtrip) {
    Macro m = threeClicks();
    auto sp = m.spans();
    CHECK_EQ(sp.size(), 3u);
    CHECK_EQ(sp[0].start, 10u);
    CHECK_EQ(sp[0].end, 15u);
    CHECK_EQ(sp[0].length(), 5u);
    CHECK_EQ(sp[2].start, 50u);

    Macro n;
    n.setSpans(sp);
    CHECK(n.actions() == m.actions());
}

TEST(macro_open_hold_is_a_span_without_end) {
    Macro m;
    m.setActions({A(10, true), A(20, true, Button::Right)});
    auto sp = m.spans();
    CHECK_EQ(sp.size(), 2u);
    CHECK(sp[0].open());
    CHECK_EQ(sp[0].length(), 0u);
    CHECK_EQ(m.maskAt(15), maskBit(Button::Jump));
    CHECK_EQ(m.maskAt(25), static_cast<InputMask>(maskBit(Button::Jump) | maskBit(Button::Right)));
}

TEST(macro_set_spans_merges_overlaps_per_button) {
    Macro m;
    Span a, b, c;
    a.start = 10; a.end = 20;
    b.start = 15; b.end = 30;                       // overlaps a
    c.start = 15; c.end = 18; c.button = Button::Right;  // other button: untouched
    m.setSpans({a, b, c});
    CHECK_EQ(m.spans().size(), 2u);
    CHECK_EQ(dump(m), "[10,30)[15,18)");
}

TEST(macro_mask_queries) {
    Macro m = threeClicks();
    CHECK_EQ(m.maskAt(9), InputMask{0});
    CHECK_EQ(m.maskAt(10), maskBit(Button::Jump));
    CHECK_EQ(m.maskAt(14), maskBit(Button::Jump));
    CHECK_EQ(m.maskAt(15), InputMask{0});
    CHECK_EQ(m.maskBefore(10), InputMask{0});
    CHECK_EQ(m.maskBefore(11), maskBit(Button::Jump));
    CHECK_EQ(m.maskBefore(0), InputMask{0});
    CHECK_EQ(m.lastFrame(), 60u);
    CHECK_EQ(m.pressCount(), 3u);
}

TEST(macro_cut_and_before) {
    Macro m = threeClicks();
    auto before = m.actionsBefore(32);
    CHECK_EQ(before.size(), 3u);  // 10 down, 15 up, 30 down  (the click at 30 stays held)
    m.cutAt(32);
    CHECK_EQ(m.size(), 3u);
    CHECK_EQ(m.maskAt(1000), maskBit(Button::Jump));
    m.cutAt(0);
    CHECK(m.empty());
}

TEST(macro_cursor_is_incremental_and_rewinds) {
    Macro m = threeClicks();
    MaskCursor c(m);
    CHECK_EQ(c.at(0), InputMask{0});
    CHECK_EQ(c.at(10), maskBit(Button::Jump));
    CHECK_EQ(c.at(15), InputMask{0});
    CHECK_EQ(c.at(50), maskBit(Button::Jump));
    CHECK_EQ(c.at(12), maskBit(Button::Jump));  // going backwards restarts silently
    CHECK_EQ(c.at(70), InputMask{0});
}

TEST(macro_substeps_detected_and_cleared) {
    Macro m;
    m.setActions({A(10, true, Button::Jump, false, 1), A(14, false)});
    CHECK(m.hasSubSteps());
    MacroEditor e(m);
    CHECK(e.snapSubFrames().ok);
    CHECK(!e.macro().hasSubSteps());
}

TEST(editor_insert_remove_move_resize) {
    MacroEditor e(threeClicks());
    CHECK(e.insertSpan(70, 5).ok);
    CHECK_EQ(dump(e.macro()), "[10,15)[30,34)[50,60)[70,75)");
    CHECK(e.insertSpan(12, 10).ok);  // overlaps the first click: merged
    CHECK_EQ(dump(e.macro()), "[10,22)[30,34)[50,60)[70,75)");
    CHECK(e.removeSpan(1).ok);
    CHECK_EQ(dump(e.macro()), "[10,22)[50,60)[70,75)");
    CHECK(!e.removeSpan(9).ok);

    CHECK(e.moveSpan(0, 5).ok);
    CHECK_EQ(dump(e.macro()), "[15,27)[50,60)[70,75)");
    CHECK(e.moveSpan(0, -100).ok);  // clamps at frame 0, keeps the length
    CHECK_EQ(dump(e.macro()), "[0,12)[50,60)[70,75)");

    CHECK(e.resizeSpan(0, 3).ok);
    CHECK_EQ(dump(e.macro()), "[0,15)[50,60)[70,75)");
    size_t depth = e.undoDepth();
    EditResult bad = e.resizeSpan(0, -50);
    CHECK(!bad.ok);
    CHECK_EQ(e.undoDepth(), depth);  // failed edits are not undoable steps
}

TEST(editor_set_split_merge_duplicate) {
    MacroEditor e(threeClicks());
    CHECK(e.setSpan(0, 8, 12).ok);
    CHECK_EQ(dump(e.macro()), "[8,12)[30,34)[50,60)");
    CHECK(!e.setSpan(0, 20, 10).ok);
    CHECK(e.setSpan(2, 50, kOpenEnd).ok);
    CHECK_EQ(dump(e.macro()), "[8,12)[30,34)[50,open)");
    CHECK(e.setSpan(2, 50, 60).ok);

    CHECK(e.splitSpan(2, 55, 2).ok);
    CHECK_EQ(dump(e.macro()), "[8,12)[30,34)[50,55)[57,60)");
    CHECK(!e.splitSpan(0, 8, 1).ok);   // split point not inside
    CHECK(!e.splitSpan(0, 11, 5).ok);  // gap would swallow the rest

    CHECK(e.mergeWithNext(0).ok);
    CHECK_EQ(dump(e.macro()), "[8,34)[50,55)[57,60)");
    CHECK(e.duplicateSpan(0, 100).ok);
    CHECK_EQ(dump(e.macro()), "[8,34)[50,55)[57,60)[108,134)");
    CHECK(!e.mergeWithNext(3).ok);  // nothing later on this button
}

TEST(editor_shift_operations) {
    MacroEditor e(threeClicks());
    CHECK(e.shiftFrom(30, 10).ok);
    CHECK_EQ(dump(e.macro()), "[10,15)[40,44)[60,70)");
    size_t depth = e.undoDepth();
    EditResult bad = e.shiftFrom(40, -40);  // would run into the click before it
    CHECK(!bad.ok);
    CHECK_EQ(e.undoDepth(), depth);
    CHECK(e.shiftFrom(40, -20).ok);
    CHECK_EQ(dump(e.macro()), "[10,15)[20,24)[40,50)");

    CHECK(e.shiftRange(20, 24, 3).ok);
    CHECK_EQ(dump(e.macro()), "[10,15)[23,27)[40,50)");
    CHECK(!e.shiftRange(10, 15, -11).ok);  // would go below frame 0
}

TEST(editor_delete_range) {
    {
        MacroEditor e(threeClicks());
        CHECK(e.deleteRange(20, 40, true).ok);
        CHECK_EQ(dump(e.macro()), "[10,15)[30,40)");
    }
    {
        MacroEditor e(threeClicks());
        CHECK(e.deleteRange(20, 40, false).ok);
        CHECK_EQ(dump(e.macro()), "[10,15)[50,60)");
    }
    {
        MacroEditor e(threeClicks());  // the range is inside the last click
        CHECK(e.deleteRange(52, 56, false).ok);
        CHECK_EQ(dump(e.macro()), "[10,15)[30,34)[50,52)[56,60)");
    }
    {
        MacroEditor e(threeClicks());
        CHECK(e.deleteRange(52, 56, true).ok);  // closing the gap keeps it one click
        CHECK_EQ(dump(e.macro()), "[10,15)[30,34)[50,56)");
    }
    {
        MacroEditor e(threeClicks());
        CHECK(e.deleteRange(12, 32, true).ok);  // trims the tail of one and the head of the next
        CHECK_EQ(dump(e.macro()), "[10,14)[30,40)");  // 10-12 and the tail of the next click join up
    }
    {
        MacroEditor e(threeClicks());
        CHECK(!e.deleteRange(5, 5, true).ok);
    }
}

TEST(editor_trim_clean_snap) {
    {
        MacroEditor e(threeClicks());
        CHECK(e.trimAfter(32).ok);
        CHECK_EQ(dump(e.macro()), "[10,15)[30,32)");
    }
    {
        MacroEditor e(threeClicks());
        CHECK(e.removeShortHolds(5).ok);  // the 4-frame click goes
        CHECK_EQ(dump(e.macro()), "[10,15)[50,60)");
    }
    {
        MacroEditor e(threeClicks());
        CHECK(e.fillShortGaps(15).ok);
        CHECK_EQ(dump(e.macro()), "[10,34)[50,60)");
    }
    {
        MacroEditor e(threeClicks());
        CHECK(e.fillShortGaps(20).ok);
        CHECK_EQ(dump(e.macro()), "[10,60)");
    }
    {
        MacroEditor e(threeClicks());
        CHECK(e.snapToGrid(10).ok);
        CHECK_EQ(dump(e.macro()), "[10,20)[30,40)[50,60)");
        for (auto const& s : e.macro().spans()) {
            CHECK_EQ(s.start % 10, 0u);
            CHECK(s.open() || s.end % 10 == 0);
            CHECK(s.open() || s.end > s.start);
        }
        CHECK(!e.snapToGrid(1).ok);
    }
}

TEST(editor_retime_tps) {
    MacroEditor e(threeClicks());
    CHECK(e.retimeTps(120).ok);
    CHECK_EQ(e.macro().tps, 120.0);
    auto sp = e.macro().spans();
    CHECK_EQ(sp.size(), 3u);
    for (auto const& s : sp) CHECK(s.open() || s.end > s.start);
    CHECK_EQ(sp[2].start, 25u);
    CHECK_EQ(sp[2].end, 30u);
    CHECK(!e.retimeTps(0).ok);
    CHECK(!e.retimeTps(-5).ok);
}

TEST(editor_undo_redo_roundtrip) {
    MacroEditor e(threeClicks());
    auto original = e.macro().actions();
    CHECK(!e.canUndo());
    CHECK(!e.undo());

    CHECK(e.insertSpan(100, 4).ok);
    CHECK(e.moveSpan(0, 7).ok);
    CHECK(e.removeSpan(1).ok);
    CHECK(e.shiftFrom(50, 3).ok);
    auto finalActions = e.macro().actions();
    CHECK_EQ(e.undoDepth(), 4u);

    while (e.canUndo()) CHECK(e.undo());
    CHECK(e.macro().actions() == original);
    CHECK(e.canRedo());
    while (e.canRedo()) CHECK(e.redo());
    CHECK(e.macro().actions() == finalActions);

    // a new edit clears the redo stack
    CHECK(e.undo());
    CHECK(e.canRedo());
    CHECK(e.insertSpan(300, 2).ok);
    CHECK(!e.canRedo());
}

TEST(editor_noop_edits_are_not_undo_steps) {
    MacroEditor e(threeClicks());
    EditResult r = e.snapSubFrames();  // nothing to do
    CHECK(r.ok);
    CHECK_EQ(e.undoDepth(), 0u);
    r = e.trimAfter(1000);
    CHECK(r.ok);
    CHECK_EQ(e.undoDepth(), 0u);
}

TEST(editor_undo_depth_is_capped) {
    MacroEditor e(threeClicks());
    for (int i = 0; i < 400; ++i) CHECK(e.moveSpan(0, 1).ok);
    CHECK(e.undoDepth() <= 256u);
    int n = 0;
    while (e.undo()) ++n;
    CHECK_EQ(n, static_cast<int>(256));
}

TEST(editor_clear_all) {
    MacroEditor e(threeClicks());
    CHECK(e.clearAll().ok);
    CHECK(e.macro().empty());
    CHECK(e.undo());
    CHECK_EQ(e.macro().pressCount(), 3u);
}

TEST(macro_two_player_buttons_are_independent) {
    Macro m;
    m.setActions({A(10, true, Button::Jump, false), A(10, true, Button::Jump, true),
                  A(20, false, Button::Jump, false), A(30, false, Button::Jump, true)});
    CHECK_EQ(m.size(), 4u);
    CHECK_EQ(m.maskAt(15), static_cast<InputMask>(maskBit(Button::Jump) | maskBit(Button::Jump, true)));
    CHECK_EQ(m.maskAt(25), maskBit(Button::Jump, true));
    CHECK_EQ(m.spans().size(), 2u);
}
