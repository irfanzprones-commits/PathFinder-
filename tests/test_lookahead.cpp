// Ship lookahead: hold/release two stretches ahead (src/core/Lookahead.cpp).
#include "Generator.hpp"
#include "TestUtil.hpp"
#include "ToySim.hpp"

using namespace pf;

namespace {

struct Run {
    bool success = false;
    bool replays = false;
    uint64_t loads = 0, arcs = 0;
    std::string log, nodes, message;
};

Run fly(toy::Level const& level, ShipLook look, bool debug = false) {
    toy::ToySim sim(level);
    GenOptions g;
    g.search.practice = true;
    g.search.chunk = 4;
    g.search.debug = debug;
    g.search.shipLookahead = look;
    g.search.shipSpacing = 2.0;  // toy scale
    g.search.shipQv = 0.1;
    Generator gen(sim, Macro{}, g);
    gen.start();
    while (!gen.advance(nullptr)) {}
    Run r;
    r.success = gen.success();
    r.replays = r.success && toy::replay(level, gen.result()).completed;
    r.loads = sim.restores;
    r.arcs = gen.progress().arcs;
    for (auto const& line : gen.log()) r.log += line + "\n";
    r.nodes = nodesToCsv(gen.debugNodes());
    r.message = gen.message();
    return r;
}

toy::Level shape(double thrust, bool portals) {
    toy::Level s;
    s.thrust = thrust;
    if (portals) s.zones = {{250, 450, true, false}, {450, 700, false, true}, {700, 900, true, true}};
    return s;
}

}  // namespace

TEST(lookahead_flies_tight_random_ship_levels) {
    for (double thrust : {0.012, 0.05}) {
        for (uint32_t seed = 0; seed < 5; ++seed) {
            toy::Level const level = toy::randomShip(seed, shape(thrust, false), 40, 2.0);
            for (ShipLook look : {ShipLook::Always, ShipLook::WhenStuck}) {
                Run r = fly(level, look);
                CHECK_MSG(r.success && r.replays, r.message);
            }
        }
    }
}

TEST(lookahead_handles_mini_ship_and_gravity_portals) {
    for (double thrust : {0.012, 0.05}) {
        for (uint32_t seed = 0; seed < 5; ++seed) {
            Run r = fly(toy::randomShip(seed, shape(thrust, true), 45, 2.5), ShipLook::Always);
            CHECK_MSG(r.success && r.replays, r.message);
            CHECK(r.arcs > 0u);
        }
    }
}

TEST(lookahead_stays_out_of_the_way_until_the_ship_rule_is_stuck) {
    toy::Level const easy = toy::randomShip(1, shape(0.05, false), 70, 4.0);
    Run off = fly(easy, ShipLook::Off);
    Run automatic = fly(easy, ShipLook::WhenStuck);
    Run always = fly(easy, ShipLook::Always);
    CHECK(off.success && automatic.success && always.success);
    CHECK_EQ(off.arcs, uint64_t{0});
    CHECK_EQ(automatic.arcs, uint64_t{0});
    CHECK_EQ(automatic.loads, off.loads);
}

TEST(lookahead_halves_the_stretch_when_all_four_arcs_die) {
    // A long, low-headroom tunnel: holding or releasing for 32 frames always leaves it.
    toy::Level level;
    level.kind = toy::Level::Kind::Ship;
    level.endX = 300;
    level.thrust = 0.012;
    level.corridor = {{60, 220, 5, 10}};
    Run r = fly(level, ShipLook::Always);
    CHECK_MSG(r.success && r.replays, r.message);
    CHECK(r.log.find("stretch halved 0 ") == std::string::npos);
    CHECK_CONTAINS(r.log, "Ship lookahead:");
}

TEST(lookahead_writes_predicted_deaths_to_the_node_table) {
    Run r = fly(toy::randomShip(2, shape(0.05, false), 40, 2.0), ShipLook::Always, true);
    CHECK(r.success);
    CHECK_CONTAINS(r.nodes, ",dead\n");
}

TEST(lookahead_gives_up_on_an_impossible_ship_level) {
    toy::Level level;
    level.kind = toy::Level::Kind::Ship;
    level.endX = 300;
    level.corridor = {{150, 160, 50, 60}};  // above the ceiling
    Run r = fly(level, ShipLook::Always);
    CHECK(!r.success);
    CHECK(!r.message.empty());
}
