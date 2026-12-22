#include "Generator.hpp"
#include "TestUtil.hpp"
#include "ToySim.hpp"

#include <cstdio>

using namespace pf;

namespace {

void practiceFinishes(toy::Level const& level, char const* name, bool platformer = false) {
    for (bool practice : {false, true}) {
        toy::ToySim sim(level);
        GenOptions g;
        g.search = SearchOptions::balanced();
        g.search.practice = practice;
        g.search.platformer = platformer;
        if (practice) g.search.chunk = 4;
        Generator gen(sim, Macro{}, g);
        gen.start();
        while (!gen.advance(nullptr)) {}
        std::printf("    %-9s %-8s ok=%d loads=%llu saves=%llu steps=%llu\n", name, practice ? "practice" : "beam",
                    gen.success() ? 1 : 0, static_cast<unsigned long long>(sim.restores),
                    static_cast<unsigned long long>(sim.saves), static_cast<unsigned long long>(sim.steps));
        if (practice) {
            CHECK(gen.success());
            CHECK(toy::replay(level, gen.result()).completed);
        }
    }
}

}  // namespace

TEST(practice_cube) { practiceFinishes(toy::simpleCube(), "cube"); }
TEST(practice_trap) { practiceFinishes(toy::trapCube(), "trap"); }
TEST(practice_ship) { practiceFinishes(toy::shipCorridor(), "ship"); }
TEST(practice_platformer) { practiceFinishes(toy::platformerLevel(), "platform", true); }
TEST(practice_random) {
    for (uint32_t seed = 0; seed < 8; ++seed) practiceFinishes(toy::randomCube(seed), "random");
}

TEST(practice_impossible_level_fails_and_keeps_progress) {
    toy::ToySim sim(toy::impossibleCube());
    GenOptions g;
    g.search.practice = true;
    g.search.chunk = 4;
    Generator gen(sim, Macro{}, g);
    gen.start();
    while (!gen.advance(nullptr)) {}
    CHECK(!gen.success());
    CHECK(gen.progress().bestPercent > 50.0);
}

TEST(failed_check_switches_to_full_rewind) {
    struct Sim : toy::ToySim {
        using toy::ToySim::ToySim;
        int asked = 0;
        bool useFullRewind() override { return ++asked == 1; }
    };
    toy::Level level = toy::simpleCube();
    level.hidden = true;  // only replays from the start can see this spike
    level.hiddenSpike = {215, 3, 1.0};
    Sim sim(level);
    GenOptions g;
    g.search.practice = true;
    g.search.chunk = 4;
    Generator gen(sim, Macro{}, g);
    gen.start();
    while (!gen.advance(nullptr)) {}
    CHECK(gen.rounds() == 0u || sim.asked > 0);
    std::printf("    rounds=%u asked=%d ok=%d\n", gen.rounds(), sim.asked, gen.success() ? 1 : 0);
}
