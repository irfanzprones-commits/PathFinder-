#include "Generator.hpp"
#include "TestUtil.hpp"
#include "ToyBridge.hpp"
#include "ToySim.hpp"

#include <cstdio>

using namespace pf;

namespace {

// Runs both search modes with the same settings the mod uses (see src/engine/Config.cpp).
void solves(toy::Level const& level, char const* name, bool needFast = true, bool needDeep = true) {
    for (bool practice : {true, false}) {
        toy::ToySim sim(level);
        GenOptions g;
        g.search = practice ? SearchOptions::balanced() : SearchOptions::thorough();
        g.search.practice = practice;
        if (practice) g.search.chunk = 4;
        g.search.reserveKeep = 2;
        g.search.reserveLayers = 24;
        g.search.debug = false;
        g.maxRepairRounds = 2;
        Generator gen(sim, Macro{}, g);
        gen.start();
        while (!gen.advance(nullptr)) {}
        std::printf("    %-16s %s ok=%d best=%5.1f%% steps=%-8llu clicks=%u\n", name, practice ? "fast" : "deep",
                    gen.success() ? 1 : 0, gen.progress().bestPercent, static_cast<unsigned long long>(sim.steps),
                    gen.result().pressCount());
        if (practice ? needFast : needDeep) {
            CHECK_MSG(gen.success(), std::string(name) + ": " + gen.message());
            CHECK(toy::replay(level, gen.result()).completed);
        }
    }
}

}  // namespace

TEST(wave_tight_gaps) { solves(toy::tightWave(4.0), "tight 8 wide"); }
TEST(wave_very_tight_gaps) { solves(toy::tightWave(1.5), "tight 3 wide"); }
TEST(wave_spam_slot) { solves(toy::spamWave(4.0), "spam 8 wide"); }
TEST(wave_narrow_spam_slot) { solves(toy::spamWave(1.4), "spam 2.8 wide"); }
TEST(wave_mini_spam) { solves(toy::miniSpamWave(), "mini spam"); }
TEST(wave_moving_openings) { solves(toy::movingWave(), "moving"); }
TEST(dash_full_hold) { solves(toy::dashCube(420, 600), "dash long"); }
TEST(dash_release_window) { solves(toy::dashCube(330, 372), "dash release"); }
TEST(dash_chain) { solves(toy::chainDash(), "dash chain"); }

TEST(preferred_restore_method_is_tried_first) {
    toy::ToyBridge bridge(toy::simpleCube(), 2);
    bridge.methods = 3;
    bridge.preferred = 2;
    bridge.workingMethod = 2;
    LiveSim sim(bridge);
    bridge.sim = &sim;
    sim.resetToStart();
    for (int i = 0; i < 100 && !sim.ready(); ++i) {}
    CHECK(!sim.failed());
    CHECK_EQ(sim.restoreMethod(), 2u);
    CHECK_EQ(bridge.restoreCalls, 1u);
}

TEST(never_switches_to_a_method_that_failed_the_rewind_test) {
    toy::ToyBridge bridge(toy::simpleCube(), 2);
    bridge.methods = 3;
    bridge.preferred = 2;
    bridge.workingMethod = 0;
    LiveSim sim(bridge);
    bridge.sim = &sim;
    sim.resetToStart();
    for (int i = 0; i < 100 && !sim.ready(); ++i) {}
    CHECK(!sim.failed());
    CHECK_EQ(sim.restoreMethod(), 0u);
    CHECK(!sim.useFullRewind());
    CHECK_EQ(sim.restoreMethod(), 0u);
}
