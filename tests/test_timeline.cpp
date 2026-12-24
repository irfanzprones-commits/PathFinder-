#include "TestUtil.hpp"
#include "Timeline.hpp"

using namespace pf;

namespace {

Action A(uint32_t frame, bool down, Button b = Button::Jump, uint8_t sub = 0, bool p2 = false) {
    Action a;
    a.frame = frame;
    a.sub = sub;
    a.button = b;
    a.down = down;
    a.player2 = p2;
    return a;
}

}  // namespace

TEST(clock_first_observation_is_slice_zero) {
    SliceClock c;
    c.setSlicesPerFrame(2);
    CHECK(!c.armed());
    CHECK(c.observe(500));
    CHECK(c.armed());
    CHECK_EQ(c.slice(), int64_t{0});
    CHECK_EQ(c.frame(), 0u);
    CHECK_EQ(int(c.sub()), 0);
    CHECK(!c.observe(501));
    CHECK_EQ(c.slice(), int64_t{1});
    CHECK_EQ(c.frame(), 0u);
    CHECK_EQ(int(c.sub()), 1);
    CHECK(!c.observe(502));
    CHECK_EQ(c.frame(), 1u);
    CHECK_EQ(int(c.sub()), 0);
    CHECK_EQ(c.sliceAt(510), int64_t{10});
    CHECK_EQ(c.sliceAt(400), int64_t{0});  // before the base
}

TEST(clock_rearm_and_backwards_counter_start_a_new_attempt) {
    SliceClock c;
    c.setSlicesPerFrame(2);
    c.observe(100);
    c.observe(105);
    CHECK_EQ(c.slice(), int64_t{5});
    CHECK(c.observe(3));  // counter went backwards
    CHECK_EQ(c.slice(), int64_t{0});
    c.observe(9);
    CHECK_EQ(c.slice(), int64_t{6});
    c.rearm();
    CHECK(!c.armed());
    CHECK_EQ(c.sliceAt(9), int64_t{0});
    CHECK(c.observe(9));
    CHECK_EQ(c.slice(), int64_t{0});
}

TEST(clock_rebase_after_a_checkpoint) {
    SliceClock c;
    c.setSlicesPerFrame(2);
    c.observe(10);
    c.observe(30);
    c.rebase(1000, 40);  // checkpoint loaded: the counter now says 1000 but we are at slice 40
    CHECK_EQ(c.slice(), int64_t{40});
    CHECK_EQ(c.frame(), 20u);
    c.observe(1001);
    CHECK_EQ(c.slice(), int64_t{41});
    c.rebase(5, 40);  // impossible counter: stays consistent
    CHECK_EQ(c.slice(), int64_t{5});
}

TEST(clock_maps_frames_and_sub_steps_to_slices) {
    SliceClock c;
    c.setSlicesPerFrame(2);
    CHECK_EQ(c.sliceOf(3, 0), int64_t{6});
    CHECK_EQ(c.sliceOf(3, 1), int64_t{7});
    CHECK_EQ(c.sliceOf(A(3, true, Button::Jump, 1)), int64_t{7});
    c.setSlicesPerFrame(1);
    CHECK_EQ(c.sliceOf(3, 1), int64_t{3});  // no second half-step to hold on to
    c.setSlicesPerFrame(0);                 // clamped
    CHECK_EQ(c.slicesPerFrame(), 1u);
    c.setSlicesPerFrame(99);
    CHECK_EQ(c.slicesPerFrame(), 16u);
}

TEST(calibrator_takes_the_median_and_ignores_zero_deltas) {
    SliceCalibrator cal(7);
    CHECK_EQ(cal.median(), 0u);
    for (uint32_t d : {1u, 0u, 2u, 2u, 2u, 2u, 5u}) cal.add(d);
    CHECK_EQ(cal.samples(), size_t{6});
    CHECK(!cal.done());
    cal.add(2);
    CHECK(cal.done());
    CHECK_EQ(cal.median(), 2u);
}

TEST(replayer_hands_out_each_action_once_and_in_order) {
    Macro m;
    m.setActions({A(0, true), A(3, false), A(3, true, Button::Jump, 1), A(5, false, Button::Jump, 1)});
    SliceClock c;
    c.setSlicesPerFrame(2);
    Replayer r;
    std::vector<Action> got;
    std::vector<std::pair<int64_t, size_t>> log;
    for (uint64_t p = 700; p < 720; ++p) {
        c.observe(p);
        size_t before = got.size();
        r.due(m, c, got);
        for (size_t i = before; i < got.size(); ++i) log.push_back({c.slice(), i});
    }
    CHECK_EQ(got.size(), size_t{4});
    CHECK(got[0] == A(0, true));
    CHECK(got[3] == A(5, false, Button::Jump, 1));
    // frame 0 -> slice 0; frame 3 -> slice 6; frame 3 sub 1 -> slice 7; frame 5 sub 1 -> slice 11
    CHECK_EQ(log[0].first, int64_t{0});
    CHECK_EQ(log[1].first, int64_t{6});
    CHECK_EQ(log[2].first, int64_t{7});
    CHECK_EQ(log[3].first, int64_t{11});
    CHECK(r.finished(m));
    r.reset();
    CHECK(!r.finished(m));
    CHECK_EQ(r.next(), size_t{0});
}

TEST(replayer_catches_up_when_slices_are_skipped_and_survives_edits) {
    Macro m;
    m.setActions({A(1, true), A(2, false), A(4, true), A(6, false)});
    SliceClock c;
    c.setSlicesPerFrame(2);
    Replayer r;
    std::vector<Action> got;
    c.observe(0);
    c.observe(9);  // the game jumped straight to slice 9: frames 1, 2 and 4 are due
    r.due(m, c, got);
    CHECK_EQ(got.size(), size_t{3});
    m.cutAt(2);  // the macro shrinks under the replayer's feet
    r.due(m, c, got);
    CHECK_EQ(got.size(), size_t{3});
    CHECK(r.finished(m));
}

TEST(recorder_converts_slices_to_frame_and_sub_step) {
    Macro m;
    SliceClock c;
    c.setSlicesPerFrame(2);
    Recorder::press(m, c, 7, Button::Jump, true, false);   // frame 3, second half
    Recorder::press(m, c, 12, Button::Jump, false, false);  // frame 6, first half
    Recorder::press(m, c, -4, Button::Left, true, true);    // negative slices are clamped
    CHECK_EQ(m.size(), size_t{3});
    CHECK(m.actions()[0] == A(0, true, Button::Left, 0, true));
    CHECK(m.actions()[1] == A(3, true, Button::Jump, 1));
    CHECK(m.actions()[2] == A(6, false, Button::Jump, 0));
    c.setSlicesPerFrame(3);
    Macro m3;
    Recorder::press(m3, c, 8, Button::Jump, true, false);  // frame 2, third slice -> "second half"
    CHECK(m3.actions()[0] == A(2, true, Button::Jump, 1));
}

TEST(recorder_cut_keeps_events_before_the_slice) {
    Macro m;
    SliceClock c;
    c.setSlicesPerFrame(2);
    m.setActions({A(2, true), A(3, false), A(3, true, Button::Jump, 1), A(5, false)});
    Recorder::cutAtSlice(m, c, 7);  // frame 3, second half: keeps (3, sub 0), drops (3, sub 1)
    CHECK_EQ(m.size(), size_t{2});
    CHECK(m.actions()[1] == A(3, false));
    Recorder::cutAtSlice(m, c, 0);
    CHECK(m.empty());
}

TEST(recorder_sync_held_reconciles_the_macro_with_reality) {
    Macro m;
    SliceClock c;
    c.setSlicesPerFrame(2);
    m.setActions({A(2, true)});  // the macro thinks jump is held
    CHECK_EQ(Recorder::syncHeld(m, c, 10, 0), size_t{1});  // the game says nothing is held
    CHECK_EQ(m.maskAt(0xFFFFFFFEu), InputMask{0});
    CHECK(m.actions().back() == A(5, false));
    // reality has a button the macro does not know about
    CHECK_EQ(Recorder::syncHeld(m, c, 20, maskBit(Button::Right)), size_t{1});
    CHECK_EQ(m.maskAt(0xFFFFFFFEu), maskBit(Button::Right));
    // already in sync: nothing to add
    CHECK_EQ(Recorder::syncHeld(m, c, 30, maskBit(Button::Right)), size_t{0});
    // bits outside `active` are left alone
    CHECK_EQ(Recorder::syncHeld(m, c, 30, 0, maskBit(Button::Jump)), size_t{0});
}

TEST(recorder_sync_never_goes_back_in_time) {
    Macro m;
    SliceClock c;
    c.setSlicesPerFrame(2);
    m.setActions({A(9, true)});
    Recorder::syncHeld(m, c, 4, 0);  // slice 4 is frame 2, but the macro already has an event at frame 9
    CHECK_EQ(m.size(), size_t{2});
    CHECK_EQ(m.actions().back().frame, 9u);
    CHECK(!m.actions().back().down);
}

TEST(recorder_close_holds_releases_everything) {
    Macro m;
    SliceClock c;
    c.setSlicesPerFrame(2);
    m.setActions({A(1, true), A(2, true, Button::Left, 0, true)});
    CHECK_EQ(Recorder::closeHolds(m, c, 40), size_t{2});
    for (auto const& sp : m.spans()) CHECK(!sp.open());
    CHECK_EQ(m.maskAt(0xFFFFFFFEu), InputMask{0});
}
