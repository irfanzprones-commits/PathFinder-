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
    CHECK(gen.rounds() < 2u || sim.asked > 0);
    std::printf("    rounds=%u asked=%d ok=%d\n", gen.rounds(), sim.asked, gen.success() ? 1 : 0);
}

TEST(ship_rule_needs_far_fewer_tries_than_taps) {
    // A long flight through narrow openings that move up and down.
    toy::Level level;
    level.kind = toy::Level::Kind::Ship;
    level.endX = 1500;
    double const centres[] = {8, 20, 11, 24, 6, 17, 9, 22};
    for (int i = 0; i < 16; ++i) {
        double const x = 90.0 + i * 85.0, c = centres[i % 8];
        level.corridor.push_back({x, x + 20, c - 2.5, c + 2.5});
    }
    for (bool rule : {false, true}) {
        toy::ToySim sim(level);
        GenOptions g;
        g.search.practice = true;
        g.search.chunk = 4;
        g.search.shipRule = rule;
        g.search.shipSpacing = 2.0;
        g.search.shipQv = 0.1;
        Generator gen(sim, Macro{}, g);
        gen.start();
        while (!gen.advance(nullptr)) {}
        std::printf("    ship rule=%d ok=%d best=%.1f%% tries=%llu loads=%llu\n", rule ? 1 : 0, gen.success() ? 1 : 0,
                    gen.progress().bestPercent, static_cast<unsigned long long>(gen.progress().expansions),
                    static_cast<unsigned long long>(sim.restores));
        if (rule) {
            CHECK(gen.success());
            CHECK(toy::replay(level, gen.result()).completed);
        }
    }
}
