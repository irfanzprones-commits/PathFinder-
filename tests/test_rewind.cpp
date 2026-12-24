#include "Generator.hpp"
#include "LiveSim.hpp"
#include "TestUtil.hpp"
#include "ToyBridge.hpp"

using namespace pf;

namespace {

struct Run {
    bool success;
    std::string message;
    Macro macro;
};

Run generate(toy::Level const& lvl, uint32_t staleBelow) {
    toy::ToyBridge b(lvl, 2);
    b.stalePositionBelow = staleBelow;
    LiveSim sim(b);
    b.sim = &sim;
    GenOptions g;
    g.search = SearchOptions::thorough();
    Generator gen(sim, Macro{}, g);
    gen.start();
    for (int i = 0; i < 5000000 && !gen.advance(nullptr); ++i) {
    }
    return {gen.success(), gen.message(), gen.result()};
}

toy::Level flat() {
    toy::Level l;
    l.endX = 418;
    return l;
}

}  // namespace

TEST(rewind_test_stops_when_physics_position_is_not_restored) {
    Run r = generate(flat(), 1);
    CHECK(!r.success);
    CHECK(r.message.find("does not rewind the game completely") != std::string::npos);
}

TEST(empty_level_gets_no_clicks) {
    Run r = generate(flat(), 0);
    CHECK(r.success);
    CHECK_EQ(r.macro.pressCount(), size_t{0});
}

TEST(low_ceiling_that_punishes_jumping_gets_no_clicks) {
    toy::Level l = flat();
    l.corridor = {{14, 40, -1, 5}};
    Run r = generate(l, 0);
    CHECK(r.success);
    CHECK_EQ(r.macro.pressCount(), size_t{0});
}

TEST(single_block_is_jumped) {
    toy::Level l = flat();
    l.spikes = {{181, 4, 3}};
    Run r = generate(l, 0);
    CHECK(r.success);
    CHECK(toy::replay(l, r.macro).completed);
    CHECK_EQ(r.macro.pressCount(), size_t{1});
}

TEST(rewind_test_switches_to_a_restore_method_that_works) {
    toy::ToyBridge b(flat(), 2);
    b.methods = 2;
    b.workingMethod = 1;  // method 0 does not rewind
    LiveSim sim(b);
    b.sim = &sim;
    sim.resetToStart();
    int polls = 0;
    while (!sim.ready() && ++polls < 1000) {
    }
    CHECK(!sim.failed());
    CHECK_EQ(sim.restoreMethod(), 1u);
}
