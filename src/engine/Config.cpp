#include "Config.hpp"

#include <algorithm>

namespace apf::cfg {

Preset preset() {
    return text("gen-preset") == "Deep" ? Preset::Deep : Preset::Fast;
}

char const* presetName(Preset p) {
    return p == Preset::Deep ? "Deep" : "Fast";
}

Preset nextPreset(Preset p) {
    return p == Preset::Fast ? Preset::Deep : Preset::Fast;
}

void setPreset(Preset p) {
    geode::Mod::get()->setSettingValue<std::string>("gen-preset", presetName(p));
}

pf::GenOptions genOptions(bool platformer, bool twoPlayer, uint32_t startFrame, bool verifyOnly) {
    pf::GenOptions g;
    // Fast = practice-mode search.  Deep = the old beam search, very slow but tries many paths.
    g.search = preset() == Preset::Deep ? pf::SearchOptions::thorough() : pf::SearchOptions::balanced();
    g.search.practice = preset() == Preset::Fast;
    if (g.search.practice) g.search.chunk = 4;
    pf::SearchOptions& s = g.search;

    int64_t chunk = integer("gen-chunk");
    if (chunk > 0) s.chunk = static_cast<uint32_t>(chunk);
    int64_t beam = integer("gen-beam");
    if (beam > 0) s.beamWidth = static_cast<uint32_t>(beam);
    s.maxRestarts = static_cast<uint32_t>(std::max<int64_t>(1, integer("gen-max-restarts")));
    s.platformer = platformer;
    // Fast mode only (the beam search has no ship rule or lookahead).
    std::string const ship = text("gen-ship-method");
    s.shipLookahead = ship == "Heights"     ? pf::ShipLook::Off
                      : ship == "Lookahead" ? pf::ShipLook::Always
                                            : pf::ShipLook::WhenStuck;

    // A snapshot of the real game is far heavier than one of the toy worlds the defaults were
    // tuned on, so remember fewer pruned nodes for backtracking.
    s.reserveKeep = std::min<uint32_t>(s.reserveKeep, 2);
    s.reserveLayers = std::min<uint32_t>(s.reserveLayers, 24);

    s.debug = flag("debug-csv");
    s.debugMaxRows = static_cast<uint32_t>(std::max<int64_t>(1000, integer("debug-max-rows")));

    if (twoPlayer && !platformer) {
        pf::InputMask j1 = pf::maskBit(pf::Button::Jump, false);
        pf::InputMask j2 = pf::maskBit(pf::Button::Jump, true);
        s.allowed = {0, j1, j2, static_cast<pf::InputMask>(j1 | j2)};
    }

    g.startFrame = startFrame;
    g.verify = flag("gen-verify");
    g.maxRepairRounds = static_cast<uint32_t>(std::max<int64_t>(0, integer("gen-repair-rounds")));
    g.verifyOnly = verifyOnly;
    return g;
}

}  // namespace apf::cfg
