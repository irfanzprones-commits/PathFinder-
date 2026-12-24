#include "Search.hpp"
#include "TestUtil.hpp"
#include "ToySim.hpp"

#include <chrono>

using namespace pf;

namespace {

Action A(uint32_t frame, bool down, Button b = Button::Jump) {
    Action a;
    a.frame = frame;
    a.button = b;
    a.down = down;
    return a;
}

BeamSearch::State runSearch(toy::ToySim& sim, BeamSearch& bs, uint32_t startFrame = 0, InputMask held = 0) {
    bs.begin(sim.save(), startFrame, held, sim.observe());
    while (bs.advance(nullptr) == BeamSearch::State::Running) {
    }
    return bs.state();
}

Macro macroFrom(std::vector<Segment> const& segs, InputMask held = 0) {
    Macro m;
    m.setActions(segmentsToActions(segs, held));
    return m;
}

double seconds(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace

TEST(segments_to_actions) {
    InputMask J = maskBit(Button::Jump), R = maskBit(Button::Right);
    auto acts = segmentsToActions({{10, J}, {20, 0}, {30, static_cast<InputMask>(J | R)}}, 0);
    CHECK_EQ(acts.size(), 4u);
    CHECK(acts[0] == A(10, true));
    CHECK(acts[1] == A(20, false));
    CHECK(acts[2] == A(30, true));
    CHECK(acts[3] == A(30, true, Button::Right));

    // buttons already held at the start do not produce events
    auto none = segmentsToActions({{5, J}}, J);
    CHECK(none.empty());
    auto rel = segmentsToActions({{5, J}, {8, 0}}, J);
    CHECK_EQ(rel.size(), 1u);
    CHECK(rel[0] == A(8, false));
}

TEST(search_solves_simple_cube) {
    toy::ToySim sim(toy::simpleCube());
    sim.resetToStart();
    BeamSearch bs(sim, SearchOptions::balanced());
    CHECK(runSearch(sim, bs) == BeamSearch::State::Solved);
    Macro m = macroFrom(bs.solution());
    auto r = toy::replay(sim.level(), m);
    CHECK(r.completed);
    CHECK(!r.died);
    CHECK(m.pressCount() >= 1u);
    CHECK(m.pressCount() <= 24u);  // the search prefers few clicks, so nothing silly
    CHECK(bs.stats().expansions > 100u);
    CHECK(bs.stats().saves > 0u);
}

TEST(search_solves_ship_corridor) {
    toy::ToySim sim(toy::shipCorridor());
    sim.resetToStart();
    SearchOptions o = SearchOptions::balanced();
    o.chunk = 2;
    BeamSearch bs(sim, o);
    CHECK(runSearch(sim, bs) == BeamSearch::State::Solved);
    auto r = toy::replay(sim.level(), macroFrom(bs.solution()));
    CHECK(r.completed);
}

TEST(search_solves_many_random_levels) {
    int solved = 0;
    for (uint32_t seed = 0; seed < 30; ++seed) {
        toy::Level lvl = toy::randomCube(seed);
        toy::ToySim sim(lvl);
        sim.resetToStart();
        BeamSearch bs(sim, SearchOptions::balanced());
        auto st = runSearch(sim, bs);
        CHECK_MSG(st == BeamSearch::State::Solved, "seed " + std::to_string(seed) + ": " + bs.failure());
        if (st != BeamSearch::State::Solved) continue;
        auto r = toy::replay(lvl, macroFrom(bs.solution()));
        CHECK_MSG(r.completed, "seed " + std::to_string(seed));
        if (r.completed) ++solved;
    }
    CHECK_EQ(solved, 30);
}

TEST(search_presets_all_work) {
    for (auto opt : {SearchOptions::quick(), SearchOptions::balanced(), SearchOptions::thorough()}) {
        toy::ToySim sim(toy::simpleCube());
        sim.resetToStart();
        BeamSearch bs(sim, opt);
        CHECK(runSearch(sim, bs) == BeamSearch::State::Solved);
        CHECK(toy::replay(sim.level(), macroFrom(bs.solution())).completed);
    }
}

TEST(search_backtracks_out_of_a_trap_with_a_tiny_beam) {
    toy::ToySim sim(toy::trapCube());
    sim.resetToStart();
    SearchOptions o;
    o.beamWidth = 1;
    o.perBucket = 1;
    o.chunk = 3;
    o.maxRestarts = 500;
    o.maxBeamWidth = 64;
    BeamSearch bs(sim, o);
    CHECK(runSearch(sim, bs) == BeamSearch::State::Solved);
    CHECK(bs.stats().restarts > 0u);
    CHECK(toy::replay(sim.level(), macroFrom(bs.solution())).completed);

    // the debug table must tell the story: dead ends were learned and alternatives were kept
    bs.finalizeDebug();
    auto nodes = bs.takeDebugNodes();
    size_t doomed = 0, reserve = 0, dead = 0, solution = 0, path = 0;
    for (auto const& n : nodes) {
        if (n.status == NodeStatus::Doomed) ++doomed;
        if (n.status == NodeStatus::Reserve || n.status == NodeStatus::Kept) ++reserve;
        if (n.status == NodeStatus::Dead) ++dead;
        if (n.status == NodeStatus::Solution) ++solution;
        if (n.status == NodeStatus::Path) ++path;
    }
    CHECK(doomed > 0u);
    CHECK(reserve > 0u);
    CHECK(dead > 0u);
    CHECK_EQ(solution, 1u);
    CHECK(path > 10u);
}

TEST(search_reports_impossible_levels) {
    toy::ToySim sim(toy::impossibleCube());
    sim.resetToStart();
    SearchOptions o = SearchOptions::balanced();
    o.maxRestarts = 40;
    BeamSearch bs(sim, o);
    auto t0 = std::chrono::steady_clock::now();
    auto st = runSearch(sim, bs);
    CHECK(seconds(t0) < 30.0);
    CHECK(st == BeamSearch::State::Failed);
    CHECK(!bs.failure().empty());
    CHECK(bs.bestFrame() >= 100u);   // got past the first spike ...
    CHECK(bs.bestObs().x < 205.0);   // ... but never past the wall at x=200
    CHECK(bs.state() == BeamSearch::State::Failed);

    // the partial lineage is usable: it survives up to the wall
    Macro partial = macroFrom(bs.bestPartial());
    auto r = toy::replay(sim.level(), partial);
    CHECK(r.died);
    CHECK(r.frame >= 150u);
}

TEST(search_is_resumable_and_deterministic) {
    toy::ToySim a(toy::simpleCube());
    a.resetToStart();
    BeamSearch straight(a, SearchOptions::balanced());
    CHECK(runSearch(a, straight) == BeamSearch::State::Solved);

    toy::ToySim b(toy::simpleCube());
    b.resetToStart();
    BeamSearch sliced(b, SearchOptions::balanced());
    sliced.begin(b.save(), 0, 0, b.observe());
    int slices = 0;
    uint64_t lastExp = 0;
    while (true) {
        auto st = sliced.advance([] { return true; });  // yield after every single expansion
        ++slices;
        CHECK(sliced.stats().expansions <= lastExp + 2u);  // at most one child per slice (+ layer wrap-up)
        lastExp = sliced.stats().expansions;
        if (st != BeamSearch::State::Running) {
            CHECK(st == BeamSearch::State::Solved);
            break;
        }
        if (slices > 2000000) break;
    }
    CHECK(slices > 500);

    auto sa = straight.solution(), sb = sliced.solution();
    CHECK_EQ(sa.size(), sb.size());
    bool same = sa.size() == sb.size();
    for (size_t i = 0; same && i < sa.size(); ++i) same = sa[i].frame == sb[i].frame && sa[i].mask == sb[i].mask;
    CHECK(same);
}

TEST(search_cancel_stops_work) {
    toy::ToySim sim(toy::simpleCube());
    sim.resetToStart();
    BeamSearch bs(sim, SearchOptions::balanced());
    bs.begin(sim.save(), 0, 0, sim.observe());
    int n = 0;
    auto st = bs.advance([&] { return ++n >= 5; });
    CHECK(st == BeamSearch::State::Running);
    bs.cancel();
    CHECK(bs.state() == BeamSearch::State::Cancelled);
    uint64_t exp = bs.stats().expansions;
    CHECK(bs.advance(nullptr) == BeamSearch::State::Cancelled);
    CHECK_EQ(bs.stats().expansions, exp);
}

TEST(search_platformer_uses_left_right_and_jump) {
    toy::ToySim sim(toy::platformerLevel());
    sim.resetToStart();
    SearchOptions o = SearchOptions::balanced();
    o.platformer = true;
    o.maxFrames = 2000;
    BeamSearch bs(sim, o);
    CHECK(runSearch(sim, bs) == BeamSearch::State::Solved);
    Macro m = macroFrom(bs.solution());
    bool usesRight = false;
    for (auto const& a : m.actions())
        if (a.button == Button::Right) usesRight = true;
    CHECK(usesRight);
    CHECK(toy::replay(sim.level(), m).completed);
}

TEST(search_platformer_fails_without_the_option) {
    toy::ToySim sim(toy::platformerLevel());  // the player never moves unless Right is held
    sim.resetToStart();
    SearchOptions o = SearchOptions::balanced();
    o.platformer = false;
    o.maxFrames = 300;
    o.maxRestarts = 8;
    BeamSearch bs(sim, o);
    CHECK(runSearch(sim, bs) == BeamSearch::State::Failed);
}

TEST(search_can_start_in_the_middle_of_a_level) {
    toy::ToySim sim(toy::simpleCube());
    sim.resetToStart();
    Macro prefix;
    prefix.setActions({A(85, true), A(90, false)});  // clears the first spike
    MaskCursor cur(prefix);
    Obs o;
    for (uint32_t f = 0; f < 120; ++f) o = sim.step(cur.at(f));
    CHECK(!o.dead);

    BeamSearch bs(sim, SearchOptions::balanced());
    CHECK(runSearch(sim, bs, 120, 0) == BeamSearch::State::Solved);
    auto segs = bs.solution();
    CHECK(!segs.empty());
    for (auto const& s : segs) CHECK(s.frame >= 120u);

    Macro full = prefix;
    auto acts = full.actions();
    auto more = segmentsToActions(segs, 0);
    acts.insert(acts.end(), more.begin(), more.end());
    full.setActions(acts);
    CHECK(toy::replay(sim.level(), full).completed);
}

TEST(search_survives_nonsense_options) {
    toy::ToySim sim(toy::simpleCube());
    sim.resetToStart();
    SearchOptions o;
    o.chunk = 0;
    o.beamWidth = 0;
    o.perBucket = 0;
    o.widenFactor = 0.1;
    o.maxBeamWidth = 0;
    o.maxRestarts = 100;
    BeamSearch bs(sim, o);
    auto st = runSearch(sim, bs);
    CHECK(st == BeamSearch::State::Solved);
}

TEST(search_frame_limit_is_reported) {
    toy::Level lvl;       // flat, endless-feeling level
    lvl.endX = 100000;
    toy::ToySim sim(lvl);
    sim.resetToStart();
    SearchOptions o = SearchOptions::quick();
    o.maxFrames = 200;
    BeamSearch bs(sim, o);
    CHECK(runSearch(sim, bs) == BeamSearch::State::Failed);
    CHECK_CONTAINS(bs.failure(), "frame limit");
    CHECK(bs.bestFrame() >= 190u);
}

TEST(search_debug_tables) {
    toy::ToySim sim(toy::simpleCube());
    sim.resetToStart();
    BeamSearch bs(sim, SearchOptions::balanced());
    CHECK(runSearch(sim, bs) == BeamSearch::State::Solved);
    bs.finalizeDebug();
    auto nodes = bs.takeDebugNodes();
    auto layers = bs.takeLayerStats();
    CHECK(!nodes.empty());
    CHECK(!layers.empty());
    CHECK_EQ(layers.front().layer, 0u);

    size_t solution = 0, path = 0;
    for (auto const& n : nodes) {
        if (n.status == NodeStatus::Solution) ++solution;
        if (n.status == NodeStatus::Path) ++path;
    }
    CHECK_EQ(solution, 1u);
    CHECK(path > 50u);
    for (size_t i = 1; i < layers.size(); ++i) CHECK(layers[i].frame >= layers[i - 1].frame);
}

TEST(search_debug_off_and_row_cap) {
    {
        toy::ToySim sim(toy::simpleCube());
        sim.resetToStart();
        SearchOptions o = SearchOptions::balanced();
        o.debug = false;
        BeamSearch bs(sim, o);
        CHECK(runSearch(sim, bs) == BeamSearch::State::Solved);
        bs.finalizeDebug();
        CHECK(bs.takeDebugNodes().empty());
        CHECK(bs.takeLayerStats().empty());
    }
    {
        toy::ToySim sim(toy::simpleCube());
        sim.resetToStart();
        SearchOptions o = SearchOptions::balanced();
        o.debugMaxRows = 300;
        BeamSearch bs(sim, o);
        CHECK(runSearch(sim, bs) == BeamSearch::State::Solved);
        bs.finalizeDebug();
        auto nodes = bs.takeDebugNodes();
        CHECK(nodes.size() < 300u + 400u);  // cap + the forced rows of the final path
        bool hasSolution = false;
        for (auto const& n : nodes)
            if (n.status == NodeStatus::Solution) hasSolution = true;
        CHECK(hasSolution);
    }
}
