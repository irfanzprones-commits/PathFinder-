#include "Generator.hpp"
#include "TestUtil.hpp"
#include "ToySim.hpp"

using namespace pf;

namespace {

Action A(uint32_t frame, bool down, Button b = Button::Jump, uint8_t sub = 0) {
    Action a;
    a.frame = frame;
    a.sub = sub;
    a.button = b;
    a.down = down;
    return a;
}

GenOptions defaults() {
    GenOptions g;
    g.search = SearchOptions::balanced();
    return g;
}

// Calls advance() until the job ends; returns the number of calls that did not finish it.
int runGen(Generator& g, std::function<bool()> yield = nullptr, int limit = 5000000) {
    int calls = 0;
    while (!g.advance(yield)) {
        if (++calls > limit) return -1;
    }
    return calls;
}

// Hidden ground hazard in the flat stretch of simpleCube that only replays from the start can see.
toy::Level cubeWithHiddenHazard() {
    toy::Level l = toy::simpleCube();
    l.hidden = true;
    l.hiddenSpike = {215, 3, 1.0};
    return l;
}

// A 20 frame wide low hazard: only a single, well timed jump gets over it, so a search that cannot
// see it essentially never survives the verification pass by luck.
toy::Level cubeWithWideHazard() {
    toy::Level l = toy::simpleCube();
    l.hidden = true;
    l.hiddenSpike = {205, 20, 1.0};
    return l;
}

bool samePrefix(Macro const& a, Macro const& b, uint32_t beforeFrame) {
    return a.actionsBefore(beforeFrame) == b.actionsBefore(beforeFrame);
}

}  // namespace

TEST(gen_generates_a_verified_macro_from_scratch) {
    toy::ToySim sim(toy::simpleCube());
    Generator g(sim, Macro{}, defaults());
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.finished());
    CHECK(g.success());
    CHECK_EQ(g.rounds(), 0u);
    CHECK(g.phase() == GenPhase::Done);
    CHECK_CONTAINS(g.message(), "Verified");

    auto r = toy::replay(toy::simpleCube(), g.result());
    CHECK(r.completed);
    CHECK(!g.trace().empty());
    CHECK(g.trace().back().completed);
    CHECK(sim.resets >= 2u);  // one preparation pass + one verification pass
    CHECK_EQ(g.progress().phase, GenPhase::Done);
    CHECK(g.progress().bestPercent > 99.0);
    for (auto const& sp : g.result().spans()) CHECK(!sp.open());  // no click is left held forever
}

TEST(gen_without_verification_stops_after_the_search) {
    toy::ToySim sim(toy::simpleCube());
    GenOptions opt = defaults();
    opt.verify = false;
    Generator g(sim, Macro{}, opt);
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.success());
    CHECK_CONTAINS(g.message(), "not verified");
    CHECK_EQ(sim.resets, 1u);  // only the preparation pass, no replay from the start
    CHECK(g.trace().empty());
    for (auto const& sp : g.result().spans()) CHECK(!sp.open());
    CHECK(toy::replay(toy::simpleCube(), g.result()).completed);
}

TEST(gen_keeps_the_clicks_before_the_start_frame) {
    toy::ToySim sim(toy::simpleCube());
    Macro base;
    base.setActions({A(85, true), A(90, false)});
    GenOptions opt = defaults();
    opt.startFrame = 120;
    Generator g(sim, base, opt);
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.success());
    CHECK(samePrefix(g.result(), base, 120));
    CHECK_EQ(g.result().actionsBefore(120).size(), 2u);
    for (auto const& a : g.result().actions()) CHECK(a.frame < 120 || a.frame >= 120);
    bool later = false;
    for (auto const& a : g.result().actions())
        if (a.frame >= 120) later = true;
    CHECK(later);
    CHECK(toy::replay(toy::simpleCube(), g.result()).completed);
}

TEST(gen_discards_old_clicks_after_the_start_frame) {
    toy::ToySim sim(toy::simpleCube());
    Macro base;
    base.setActions({A(85, true), A(90, false), A(125, true), A(127, false)});  // 125 is a silly extra click
    GenOptions opt = defaults();
    opt.startFrame = 120;
    Generator g(sim, base, opt);
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.success());
    CHECK(samePrefix(g.result(), base, 120));
    for (auto const& a : g.result().actions()) {
        if (a.frame >= 120) {
            CHECK(!(a.frame == 125 && a.down));
        }
    }
    CHECK(toy::replay(toy::simpleCube(), g.result()).completed);
}

TEST(gen_fails_when_the_given_clicks_already_die) {
    toy::ToySim sim(toy::simpleCube());
    GenOptions opt = defaults();
    opt.startFrame = 150;  // nobody jumps over the spike at x=100
    Generator g(sim, Macro{}, opt);
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.phase() == GenPhase::Failed);
    CHECK(!g.success());
    CHECK_CONTAINS(g.message(), "already die");
}

TEST(gen_recognises_a_prefix_that_already_wins) {
    toy::ToySim s0(toy::simpleCube());
    Generator first(s0, Macro{}, defaults());
    first.start();
    CHECK(runGen(first) >= 0);
    CHECK(first.success());

    toy::ToySim s1(toy::simpleCube());
    GenOptions opt = defaults();
    opt.startFrame = 100000;
    Generator g(s1, first.result(), opt);
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.success());
    CHECK_CONTAINS(g.message(), "nothing to generate");
    CHECK(g.result().actions() == first.result().actions());
}

TEST(gen_verify_only_accepts_a_good_macro_and_rejects_a_bad_one) {
    toy::ToySim s0(toy::simpleCube());
    Generator first(s0, Macro{}, defaults());
    first.start();
    CHECK(runGen(first) >= 0);

    {
        toy::ToySim sim(toy::simpleCube());
        GenOptions opt = defaults();
        opt.verifyOnly = true;
        Generator g(sim, first.result(), opt);
        g.start();
        CHECK(runGen(g) >= 0);
        CHECK(g.success());
        CHECK(g.trace().back().completed);
        CHECK(g.result().actions() == first.result().actions());  // left alone
        CHECK_EQ(sim.resets, 1u);
    }
    {
        Macro broken = first.result();
        MacroEditor e(broken);
        CHECK(e.removeSpan(0).ok);  // without its first click the cube runs into the first spike
        toy::ToySim sim(toy::simpleCube());
        GenOptions opt = defaults();
        opt.verifyOnly = true;
        Generator g(sim, e.macro(), opt);
        g.start();
        CHECK(runGen(g) >= 0);
        CHECK(g.phase() == GenPhase::Failed);
        CHECK_CONTAINS(g.message(), "dies");
        CHECK(!g.trace().empty());
        CHECK(g.trace().back().dead);
        CHECK(g.result().actions() == e.macro().actions());  // verify never edits
    }
}

TEST(gen_repairs_what_a_checkpoint_restore_hid) {
    toy::Level lvl = cubeWithHiddenHazard();
    toy::ToySim sim(lvl);
    Generator g(sim, Macro{}, defaults());
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK_MSG(g.success(), g.message());
    CHECK(g.rounds() >= 1u);  // the first verification died on the hidden hazard
    bool logged = false;
    for (auto const& line : g.log())
        if (line.find("searching again from frame") != std::string::npos) logged = true;
    CHECK(logged);

    // ground truth: a fresh run with the hazard visible
    auto r = toy::replay(lvl, g.result());
    CHECK(r.completed);
    CHECK(!r.died);
    CHECK_EQ(g.progress().round, g.rounds());
}

TEST(gen_repair_never_rewinds_into_the_users_clicks) {
    toy::Level lvl = cubeWithWideHazard();
    toy::ToySim sim(lvl);
    Macro base;
    base.setActions({A(85, true), A(90, false), A(153, true), A(158, false)});
    GenOptions opt = defaults();
    opt.startFrame = 190;
    Generator g(sim, base, opt);
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK_MSG(g.success(), g.message());
    CHECK(g.rounds() >= 1u);
    bool clamped = false;  // the repair wanted to go back ~96 frames but stopped at the user's frame
    for (auto const& line : g.log())
        if (line.find("searching again from frame 190") != std::string::npos) clamped = true;
    CHECK(clamped);
    CHECK(samePrefix(g.result(), base, 190));
    CHECK_EQ(g.result().actionsBefore(190).size(), 4u);
    CHECK(toy::replay(lvl, g.result()).completed);
}

TEST(gen_gives_up_after_the_configured_repair_rounds) {
    toy::Level lvl = toy::simpleCube();
    lvl.hidden = true;
    lvl.hiddenSpike = {215, 3, 100.0};  // nothing can jump over it
    toy::ToySim sim(lvl);
    sim.neverLearn = true;              // ... and the search never finds out
    GenOptions opt = defaults();
    opt.maxRepairRounds = 3;
    Generator g(sim, Macro{}, opt);
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.phase() == GenPhase::Failed);
    CHECK_EQ(g.rounds(), 3u);
    CHECK_CONTAINS(g.message(), "3 repair round");
    CHECK(!g.result().empty());  // the clicks found so far stay available for editing
    int repairs = 0;
    for (auto const& line : g.log())
        if (line.find("searching again") != std::string::npos) ++repairs;
    CHECK_EQ(repairs, 3);
}

TEST(gen_waits_for_the_game_to_finish_restarting) {
    toy::ToySim sim(toy::simpleCube());
    sim.readyDelay = 4;
    Generator g(sim, Macro{}, defaults());
    g.start();
    int waits = runGen(g);
    CHECK(waits >= 8);  // at least two restarts x 4 polls
    CHECK(g.success());
    CHECK(!sim.steppedWhileBusy);
}

TEST(gen_reports_a_failing_simulator) {
    toy::ToySim sim(toy::simpleCube());
    sim.failAfterSteps = 600;
    Generator g(sim, Macro{}, defaults());
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.phase() == GenPhase::Failed);
    CHECK_CONTAINS(g.message(), "toy sim exploded");
}

TEST(gen_can_be_cancelled) {
    toy::ToySim sim(toy::simpleCube());
    Generator g(sim, Macro{}, defaults());
    g.start();
    int n = 0;
    bool done = g.advance([&] { return ++n >= 40; });
    CHECK(!done);
    CHECK(!g.finished());
    g.cancel();
    CHECK(g.phase() == GenPhase::Cancelled);
    CHECK(g.finished());
    CHECK(!g.success());
    uint64_t steps = sim.steps;
    CHECK(g.advance(nullptr));
    CHECK_EQ(sim.steps, steps);
    g.cancel();  // harmless twice
    CHECK(g.phase() == GenPhase::Cancelled);
}

TEST(gen_time_slicing_does_not_change_the_result) {
    toy::Level lvl = cubeWithHiddenHazard();

    toy::ToySim s0(lvl);
    Generator a(s0, Macro{}, defaults());
    a.start();
    CHECK(runGen(a) >= 0);

    toy::ToySim s1(lvl);
    Generator b(s1, Macro{}, defaults());
    b.start();
    int n = 0;
    int slices = runGen(b, [&] { return ++n % 7 == 0; });
    CHECK(slices > 100);

    CHECK_EQ(a.success(), b.success());
    CHECK(a.result().actions() == b.result().actions());
    CHECK_EQ(a.rounds(), b.rounds());
}

TEST(gen_failure_keeps_the_best_partial_clicks) {
    toy::ToySim sim(toy::impossibleCube());
    GenOptions opt = defaults();
    opt.search.maxRestarts = 30;
    Generator g(sim, Macro{}, opt);
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.phase() == GenPhase::Failed);
    CHECK(!g.result().empty());
    CHECK_CONTAINS(g.message(), "Best progress");
    CHECK(g.progress().bestPercent > 20.0);
}

TEST(gen_rounds_sub_frame_clicks_to_whole_frames) {
    toy::ToySim sim(toy::simpleCube());
    Macro base;
    base.setActions({A(85, true, Button::Jump, 1), A(90, false, Button::Jump, 1)});
    GenOptions opt = defaults();
    opt.startFrame = 120;
    Generator g(sim, base, opt);
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.success());
    CHECK(!g.result().hasSubSteps());
    bool logged = false;
    for (auto const& line : g.log())
        if (line.find("Sub-frame") != std::string::npos) logged = true;
    CHECK(logged);
}

TEST(gen_debug_csv_outputs_are_well_formed) {
    toy::ToySim sim(toy::simpleCube());
    Generator g(sim, Macro{}, defaults());
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.success());

    std::string nodes = nodesToCsv(g.debugNodes());
    std::string layers = layersToCsv(g.layerStats());
    std::string trace = traceToCsv(g.trace());
    std::string summary = g.summaryCsv();

    auto lines = [](std::string const& s) {
        size_t n = 0;
        for (char c : s)
            if (c == '\n') ++n;
        return n;
    };
    CHECK_EQ(lines(nodes), g.debugNodes().size() + 1);
    CHECK_EQ(lines(layers), g.layerStats().size() + 1);
    CHECK_EQ(lines(trace), g.trace().size() + 1);
    CHECK_CONTAINS(nodes, "round,layer,id,parent,frame,x,y,y_vel,mode,flipped,mask,score,status");
    CHECK_CONTAINS(nodes, ",solution\n");
    CHECK_CONTAINS(nodes, ",path\n");
    CHECK_CONTAINS(nodes, ",dead\n");
    CHECK_CONTAINS(layers, "round,layer,frame,beam,candidates,dead,banned,duplicates,pruned,reserve,best_x");
    CHECK_CONTAINS(summary, "result,done");
    CHECK_CONTAINS(summary, "clicks,");
    CHECK_CONTAINS(summary, "repair_rounds,0");
    CHECK(g.totals().expansions > 0u);
    CHECK(!g.log().empty());

    // every row has as many cells as the header
    auto cellsIn = [](std::string const& line) { return csv::splitLine(line).size(); };
    size_t pos = nodes.find('\n');
    size_t want = cellsIn(nodes.substr(0, pos));
    size_t checked = 0;
    for (size_t p = pos + 1; p < nodes.size() && checked < 500;) {
        size_t e = nodes.find('\n', p);
        CHECK_EQ(cellsIn(nodes.substr(p, e - p)), want);
        p = e + 1;
        ++checked;
    }
}

TEST(gen_debug_rows_carry_the_repair_round) {
    toy::Level lvl = cubeWithHiddenHazard();
    toy::ToySim sim(lvl);
    Generator g(sim, Macro{}, defaults());
    g.start();
    CHECK(runGen(g) >= 0);
    CHECK(g.success());
    uint32_t maxRound = 0;
    for (auto const& n : g.debugNodes()) maxRound = std::max(maxRound, n.round);
    CHECK_EQ(maxRound, g.rounds());
    uint32_t layerRound = 0;
    for (auto const& l : g.layerStats()) layerRound = std::max(layerRound, l.round);
    CHECK_EQ(layerRound, g.rounds());
}
