#include "Generator.hpp"
#include "LiveSim.hpp"
#include "TestUtil.hpp"
#include "ToyBridge.hpp"

#include <string>

using namespace pf;

namespace {

// Polls ready() like the generator does; returns false when it never became ready.
bool waitReady(LiveSim& sim, int maxPolls = 2000) {
    for (int i = 0; i < maxPolls; ++i) {
        if (sim.ready()) return true;
    }
    return false;
}

struct Rig {
    toy::ToyBridge bridge;
    LiveSim sim;
    explicit Rig(toy::Level lvl, uint32_t slices, LiveSimOptions opt = {})
        : bridge(std::move(lvl), slices), sim(bridge, opt) {
        bridge.sim = &sim;
    }
};

bool generates(toy::Level const& lvl, uint32_t slices, bool firstShort, bool progressKept, uint64_t* fixes = nullptr,
               bool platformer = false) {
    Rig r(lvl, slices);
    r.bridge.firstStepShort = firstShort;
    r.bridge.restoreKeepsProgress = progressKept;
    r.bridge.restartResetsProgress = progressKept;
    GenOptions g;
    g.search = SearchOptions::balanced();
    g.search.platformer = platformer;
    Generator gen(r.sim, Macro{}, g);
    gen.start();
    int guard = 0;
    while (!gen.advance(nullptr)) {
        if (++guard > 5000000) return false;
    }
    if (fixes) *fixes = r.sim.progressFixes();
    if (!gen.success()) return false;
    if (r.sim.failed()) return false;
    return toy::replay(lvl, gen.result()).completed;
}

}  // namespace

TEST(livesim_measures_slices_per_frame) {
    for (uint32_t S : {1u, 2u, 3u, 4u}) {
        Rig r(toy::simpleCube(), S);
        r.sim.resetToStart();
        CHECK(waitReady(r.sim));
        CHECK(!r.sim.failed());
        CHECK_EQ(r.sim.slicesPerFrame(), S);
        CHECK(r.sim.measured());
        CHECK_EQ(r.bridge.restarts, uint64_t{2});  // once to measure, once to start over
        CHECK(!r.bridge.waitingFlag);
        CHECK_EQ(r.sim.observe().frame, 0u);
        Obs o = r.sim.step(0);
        CHECK_EQ(o.frame, 1u);
        CHECK_EQ(r.bridge.prog, uint64_t{S});  // a fresh attempt: the counter counts from 0
    }
}

TEST(livesim_override_skips_measuring) {
    LiveSimOptions opt;
    opt.slicesPerFrame = 2;
    Rig r(toy::simpleCube(), 2, opt);
    r.sim.resetToStart();
    CHECK(waitReady(r.sim));
    CHECK_EQ(r.sim.slicesPerFrame(), 2u);
    CHECK(!r.sim.measured());
    CHECK_EQ(r.bridge.restarts, uint64_t{2});  // the rewind test still runs, then starts over
}

TEST(livesim_waits_for_an_asynchronous_restart) {
    Rig r(toy::simpleCube(), 2);
    r.bridge.restartDelay = 10;
    r.sim.resetToStart();
    CHECK(r.bridge.waitingFlag);  // the host is told to let the game's own start sequence run
    CHECK(!r.sim.ready());
    CHECK(waitReady(r.sim));
    CHECK(!r.sim.failed());
}

TEST(livesim_applies_the_mask_at_the_first_slice_of_each_step) {
    for (uint32_t S : {2u, 3u}) {
        Rig r(toy::simpleCube(), S);
        r.sim.resetToStart();
        CHECK(waitReady(r.sim));
        r.bridge.maskSlice.clear();
        r.sim.step(maskBit(Button::Jump));
        r.sim.step(maskBit(Button::Jump));
        r.sim.step(0);
        CHECK_EQ(r.bridge.maskSlice.size(), size_t{3});
        for (uint32_t s : r.bridge.maskSlice) CHECK_EQ(s, 0u);
        CHECK_EQ(r.bridge.held, InputMask{0});
        // the world really saw the button: the cube jumped
        LiveSim& sim = r.sim;
        Obs o = sim.step(maskBit(Button::Jump));
        o = sim.step(maskBit(Button::Jump));
        CHECK(o.yVel > 0.0 || o.y > 0.0);
    }
}

TEST(livesim_tolerates_a_short_first_step_after_a_restart) {
    for (uint32_t S : {2u, 3u}) {
        Rig r(toy::simpleCube(), S);
        r.bridge.firstStepShort = true;
        r.sim.resetToStart();
        CHECK(waitReady(r.sim));
        CHECK_EQ(r.sim.slicesPerFrame(), S);  // the median is not fooled by the odd first step
        for (int i = 0; i < 20; ++i) r.sim.step(0);
        CHECK(!r.sim.failed());
        CHECK_EQ(r.sim.mismatches(), uint64_t{0});
    }
}

TEST(livesim_restore_returns_to_the_saved_frame) {
    Rig r(toy::simpleCube(), 2);
    r.sim.resetToStart();
    CHECK(waitReady(r.sim));
    for (int i = 0; i < 30; ++i) r.sim.step(i >= 10 && i < 20 ? maskBit(Button::Jump) : InputMask{0});
    SnapPtr snap = r.sim.save();
    CHECK(snap != nullptr);
    Obs at30 = r.sim.observe();
    CHECK_EQ(at30.frame, 30u);
    for (int i = 0; i < 25; ++i) r.sim.step(0);
    CHECK_EQ(r.sim.observe().frame, 55u);

    r.sim.restore(snap);
    Obs back = r.sim.observe();
    CHECK_EQ(back.frame, 30u);
    CHECK_EQ(back.x, at30.x);
    CHECK_EQ(back.y, at30.y);

    // Stepping on gives the same states as stepping on the first time.
    Rig ref(toy::simpleCube(), 2);
    ref.sim.resetToStart();
    CHECK(waitReady(ref.sim));
    for (int i = 0; i < 30; ++i) ref.sim.step(i >= 10 && i < 20 ? maskBit(Button::Jump) : InputMask{0});
    for (int i = 0; i < 12; ++i) {
        Obs a = r.sim.step(maskBit(Button::Jump));
        Obs b = ref.sim.step(maskBit(Button::Jump));
        CHECK_EQ(a.frame, b.frame);
        CHECK_EQ(a.x, b.x);
        CHECK_EQ(a.y, b.y);
    }
}

TEST(livesim_fixes_a_progress_counter_the_checkpoint_did_not_restore) {
    LiveSimOptions opt;
    opt.rewindTestFrames = 0;
    Rig r(toy::simpleCube(), 2, opt);
    r.bridge.restoreKeepsProgress = false;
    r.sim.resetToStart();
    CHECK(waitReady(r.sim));
    for (int i = 0; i < 10; ++i) r.sim.step(0);
    SnapPtr snap = r.sim.save();
    uint64_t savedProgress = r.bridge.prog;
    for (int i = 0; i < 5; ++i) r.sim.step(0);
    r.sim.restore(snap);
    CHECK_EQ(r.bridge.prog, savedProgress);
    CHECK_EQ(r.sim.progressFixes(), uint64_t{1});
    for (int i = 0; i < 5; ++i) r.sim.step(0);
    CHECK(!r.sim.failed());
    CHECK_EQ(r.sim.mismatches(), uint64_t{0});
}

TEST(livesim_runs_the_whole_generator_on_toy_levels) {
    for (uint32_t S : {1u, 2u, 3u}) {
        for (bool firstShort : {false, true}) {
            for (bool kept : {true, false}) {
                uint64_t fixes = 0;
                CHECK_MSG(generates(toy::simpleCube(), S, firstShort, kept, &fixes),
                          "simpleCube S=" + std::to_string(S) + " firstShort=" + std::to_string(firstShort) +
                              " counterKept=" + std::to_string(kept));
                if (!kept) CHECK(fixes > 0);
            }
        }
    }
    CHECK(generates(toy::trapCube(), 2, true, false));
    CHECK(generates(toy::shipCorridor(), 3, false, true));
    CHECK(generates(toy::platformerLevel(), 2, true, true, nullptr, /*platformer=*/true));
}

TEST(livesim_verify_only_reports_the_trace_of_an_existing_macro) {
    // Generate once, then replay the result through a fresh live sim in verify-only mode.
    toy::Level lvl = toy::simpleCube();
    Macro macro;
    {
        Rig r(lvl, 2);
        GenOptions g;
        g.search = SearchOptions::balanced();
        Generator gen(r.sim, Macro{}, g);
        gen.start();
        while (!gen.advance(nullptr)) {}
        CHECK(gen.success());
        macro = gen.result();
    }
    Rig r2(lvl, 3);  // a different counter layout does not matter
    GenOptions v;
    v.verifyOnly = true;
    Generator gen(r2.sim, macro, v);
    gen.start();
    while (!gen.advance(nullptr)) {}
    CHECK(gen.success());
    CHECK(!gen.trace().empty());
    CHECK(gen.trace().back().completed);
}

TEST(livesim_fails_clearly_when_the_game_does_not_advance) {
    Rig r(toy::simpleCube(), 2);
    r.bridge.stuck = true;
    r.sim.resetToStart();
    CHECK(waitReady(r.sim));  // ready() answers true so the caller can look at failed()
    CHECK(r.sim.failed());
    CHECK_CONTAINS(r.sim.errorMessage(), "did not advance");
    Generator gen(r.sim, Macro{}, GenOptions{});
    gen.start();
    while (!gen.advance(nullptr)) {}
    CHECK(!gen.success());
    CHECK_CONTAINS(gen.message(), "did not advance");
}

TEST(livesim_gives_up_when_the_level_never_restarts) {
    Rig r(toy::simpleCube(), 2);
    r.bridge.neverRunning = true;
    r.sim.resetToStart();
    CHECK(waitReady(r.sim, 10000));
    CHECK(r.sim.failed());
    CHECK_CONTAINS(r.sim.errorMessage(), "did not restart");
}

TEST(livesim_notices_when_the_level_is_closed) {
    Rig r(toy::simpleCube(), 2);
    r.sim.resetToStart();
    r.bridge.open = false;
    CHECK(waitReady(r.sim));
    CHECK(r.sim.failed());
    CHECK_CONTAINS(r.sim.errorMessage(), "closed");
}

TEST(livesim_aborts_on_a_speed_change_instead_of_producing_nonsense) {
    Rig r(toy::simpleCube(), 2);
    r.bridge.speedChangeAfterSteps = 15;  // after the measuring pass and some frames, steps double
    r.sim.resetToStart();
    CHECK(waitReady(r.sim));
    CHECK(!r.sim.failed());
    for (int i = 0; i < 40 && !r.sim.failed(); ++i) r.sim.step(0);
    CHECK(r.sim.failed());
    CHECK_CONTAINS(r.sim.errorMessage(), "game speed");
    CHECK(r.sim.mismatches() >= 3);
}

TEST(livesim_save_reports_failure_instead_of_crashing) {
    Rig r(toy::simpleCube(), 2);
    r.bridge.saveFails = true;
    r.sim.resetToStart();
    CHECK(waitReady(r.sim));
    CHECK(r.sim.save() == nullptr);
    Generator gen(r.sim, Macro{}, GenOptions{});
    gen.start();
    while (!gen.advance(nullptr)) {}
    CHECK(!gen.success());
    CHECK_CONTAINS(gen.message(), "checkpoint");
}

// ---------------------------------------------------------------------------------------------
// Every restore is checked.  In the field the game's checkpoint loader left the player where the
// last attempt had ended, so every branch of the search "died" one step after the root and the
// job reported "every path dies" on a level with a single spike - and on an empty one.
// ---------------------------------------------------------------------------------------------

TEST(livesim_checks_every_restore_and_finds_nothing_wrong_when_the_game_rewinds) {
    LiveSimOptions opt;
    opt.rewindTestFrames = 0;
    Rig r(toy::simpleCube(), 2, opt);
    r.sim.resetToStart();
    CHECK(waitReady(r.sim));
    for (int i = 0; i < 10; ++i) r.sim.step(0);
    SnapPtr snap = r.sim.save();
    CHECK(snap != nullptr);
    for (int round = 0; round < 5; ++round) {
        for (int i = 0; i < 7; ++i) r.sim.step(0);
        r.sim.restore(snap);
    }
    CHECK(!r.sim.failed());
    CHECK_EQ(r.sim.restoreChecks(), uint64_t{5});
    CHECK_EQ(r.sim.restoreMisses(), uint64_t{0});
    CHECK_EQ(r.sim.restoreMethod(), 0u);
    CHECK_EQ(r.bridge.restoreCalls, uint64_t{5});  // one call per restore: the check costs no extra restores
}

TEST(livesim_uses_another_restore_method_when_the_first_does_not_rewind) {
    LiveSimOptions opt;
    opt.rewindTestFrames = 0;
    Rig r(toy::simpleCube(), 2, opt);
    r.bridge.methods = 3;
    r.bridge.workingMethod = 2;
    r.sim.resetToStart();
    CHECK(waitReady(r.sim));
    for (int i = 0; i < 10; ++i) r.sim.step(0);
    SnapPtr snap = r.sim.save();
    Obs saved = r.sim.observe();
    for (int i = 0; i < 6; ++i) r.sim.step(0);

    r.sim.restore(snap);
    CHECK(!r.sim.failed());
    CHECK_EQ(r.sim.restoreMethod(), 2u);
    CHECK_EQ(r.sim.restoreMisses(), uint64_t{1});
    Obs back = r.sim.observe();
    CHECK_EQ(back.frame, 10u);
    CHECK_EQ(back.x, saved.x);
    CHECK_EQ(back.y, saved.y);
    bool noted = false;
    for (auto const& n : r.sim.notes()) {
        if (n.find("toy-2") != std::string::npos && n.find("from now on") != std::string::npos) noted = true;
    }
    CHECK(noted);

    // From here on the method that works is used straight away: one call per restore.
    uint64_t before = r.bridge.restoreCalls;
    for (int i = 0; i < 4; ++i) r.sim.step(0);
    r.sim.restore(snap);
    CHECK(!r.sim.failed());
    CHECK_EQ(r.bridge.restoreCalls, before + 1);
    CHECK_EQ(r.bridge.lastMethod, 2u);
    CHECK_EQ(r.sim.restoreMisses(), uint64_t{1});
}

TEST(livesim_stops_with_a_clear_message_when_no_restore_method_rewinds) {
    LiveSimOptions opt;
    opt.rewindTestFrames = 0;
    Rig r(toy::simpleCube(), 2, opt);
    r.bridge.methods = 2;
    r.bridge.workingMethod = -1;
    r.sim.resetToStart();
    CHECK(waitReady(r.sim));
    for (int i = 0; i < 10; ++i) r.sim.step(0);
    SnapPtr snap = r.sim.save();
    for (int i = 0; i < 5; ++i) r.sim.step(0);
    r.sim.restore(snap);
    CHECK(r.sim.failed());
    CHECK_CONTAINS(r.sim.errorMessage(), "did not put the player back");
    CHECK_CONTAINS(r.sim.errorMessage(), "toy-0");
    CHECK_CONTAINS(r.sim.errorMessage(), "toy-1");
    CHECK_EQ(r.sim.restoreMisses(), uint64_t{1});
}

TEST(livesim_a_game_that_ignores_checkpoints_is_reported_and_not_mistaken_for_a_deadly_level) {
    Rig r(toy::simpleCube(), 2);
    r.bridge.workingMethod = -1;  // the field symptom: loading a checkpoint changes nothing
    GenOptions g;
    g.search = SearchOptions::balanced();
    Generator gen(r.sim, Macro{}, g);
    gen.start();
    int guard = 0;
    bool done = false;
    while (!done && guard < 200000) {
        done = gen.advance(nullptr);
        ++guard;
    }
    CHECK(done);
    CHECK(!gen.success());
    CHECK_CONTAINS(gen.message(), "does not rewind the game completely");
    CHECK(gen.message().find("Every path") == std::string::npos);
}

TEST(livesim_restore_check_ignores_tiny_differences_and_can_be_turned_off) {
    {  // noise far below the tolerance is not a problem
        Rig r(toy::simpleCube(), 2);
        r.bridge.restoreJitter = 0.01;
        r.sim.resetToStart();
        CHECK(waitReady(r.sim));
        for (int i = 0; i < 8; ++i) r.sim.step(0);
        SnapPtr snap = r.sim.save();
        for (int i = 0; i < 5; ++i) r.sim.step(0);
        r.sim.restore(snap);
        CHECK(!r.sim.failed());
        CHECK_EQ(r.sim.restoreMisses(), uint64_t{0});
    }
    {  // an offset above the tolerance, and no other method to try, is reported
        Rig r(toy::simpleCube(), 2);
        r.bridge.restoreJitter = 3.0;
        r.sim.resetToStart();
        CHECK(waitReady(r.sim));
        for (int i = 0; i < 8; ++i) r.sim.step(0);
        SnapPtr snap = r.sim.save();
        for (int i = 0; i < 5; ++i) r.sim.step(0);
        r.sim.restore(snap);
        CHECK(r.sim.failed());
    }
    {  // the check can be switched off: the same offset then goes unnoticed
        LiveSimOptions opt;
        opt.verifyRestore = false;
        Rig r(toy::simpleCube(), 2, opt);
        r.bridge.restoreJitter = 3.0;
        r.sim.resetToStart();
        CHECK(waitReady(r.sim));
        for (int i = 0; i < 8; ++i) r.sim.step(0);
        SnapPtr snap = r.sim.save();
        for (int i = 0; i < 5; ++i) r.sim.step(0);
        r.sim.restore(snap);
        CHECK(!r.sim.failed());
        CHECK_EQ(r.sim.restoreChecks(), uint64_t{0});
    }
}
