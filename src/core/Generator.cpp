#include "Generator.hpp"

#include <algorithm>

namespace pf {

const char* genPhaseName(GenPhase p) {
    switch (p) {
        case GenPhase::Idle: return "idle";
        case GenPhase::Prefix: return "preparing";
        case GenPhase::Search: return "searching";
        case GenPhase::Verify: return "verifying";
        case GenPhase::Done: return "done";
        case GenPhase::Failed: return "failed";
        case GenPhase::Cancelled: return "cancelled";
    }
    return "?";
}

Generator::Generator(ISimulator& sim, Macro base, GenOptions opt)
    : m_sim(sim), m_macro(std::move(base)), m_opt(std::move(opt)), m_cursor(m_macro) {
    m_userStart = m_opt.startFrame;
    m_startFrame = m_opt.startFrame;
}

void Generator::note(std::string line) {
    if (m_log.size() < 2000) m_log.push_back(std::move(line));
}

void Generator::start() {
    m_round = 0;
    m_message = "Starting";
    if (m_macro.hasSubSteps()) {
        auto spans = m_macro.spans();
        for (auto& s : spans) s.startSub = s.endSub = 0;
        m_macro.setSpans(std::move(spans));
        note("Sub-frame timings in the existing clicks were rounded to whole frames");
    }
    if (m_opt.verifyOnly) {
        m_phase = GenPhase::Verify;
        m_opt.maxRepairRounds = 0;
        m_needReset = true;
        note("Verify only: replaying the existing clicks");
        return;
    }
    m_macro.cutAt(m_startFrame);  // everything from the start frame on is regenerated
    m_phase = GenPhase::Prefix;
    m_needReset = true;
    note("Search starts at frame " + std::to_string(m_startFrame));
}

void Generator::cancel() {
    if (finished()) return;
    if (m_search) m_search->cancel();
    m_phase = GenPhase::Cancelled;
    m_message = "Cancelled";
}

void Generator::trackBest(Obs const& o) {
    if (o.percent > m_bestPercent) {
        m_bestPercent = o.percent;
        m_bestFrame = o.frame;
    }
    m_lastObs = o;
}

void Generator::failNow(std::string msg) {
    m_phase = GenPhase::Failed;
    m_message = std::move(msg);
    note("FAILED: " + m_message);
}

void Generator::finishOk(std::string msg) {
    m_phase = GenPhase::Done;
    m_message = std::move(msg);
    note(m_message);
}

void Generator::closeOpenHolds(uint32_t frame) {
    InputMask held = m_macro.maskAt(0xFFFFFFFFu);
    if (!held) return;
    auto acts = m_macro.actions();
    for (int bit = 0; bit < 6; ++bit) {
        if (!(held & (1u << bit))) continue;
        Action a;
        a.frame = std::max(frame, m_macro.lastFrame());
        a.button = static_cast<Button>((bit % 3) + 1);
        a.player2 = bit >= 3;
        a.down = false;
        acts.push_back(a);
    }
    m_macro.setActions(std::move(acts));
}

void Generator::beginPass() {
    m_sim.resetToStart();
    m_needReset = false;
    m_waiting = true;
    m_cursor.reset();
    m_f = 0;
}

SearchOptions Generator::searchOptionsForRound() const {
    SearchOptions o = m_opt.search;
    o.round = m_round;
    o.seed += 7919ULL * m_round;
    double growth = 1.0 + 0.5 * static_cast<double>(m_round);
    o.beamWidth = std::min<uint32_t>(o.maxBeamWidth, static_cast<uint32_t>(o.beamWidth * growth));
    // The practice search has no randomness: after a failed check, use finer timing instead.
    if (o.practice) o.shipSegment -= 8 * std::min<uint32_t>(m_round, 2);  // fly a different path this time
    if (o.practice) o.chunk = std::max<uint32_t>(1, o.chunk >> std::min<uint32_t>(m_round, 2));
    return o;
}

void Generator::stepPrefix() {
    if (m_needReset) {
        beginPass();
        m_trace.clear();
    }
    if (m_waiting) {
        if (!m_sim.ready()) return;
        m_waiting = false;
        if (m_sim.failed()) return;  // advance() reports the simulator's own reason
    }
    if (m_f < m_startFrame) {
        InputMask mask = m_cursor.at(m_f);
        Obs o = m_sim.step(mask);
        ++m_f;
        trackBest(o);
        if (o.completed) {
            finishOk("The existing clicks already finish the level - nothing to generate");
        } else if (o.dead) {
            failNow("The clicks before frame " + std::to_string(m_startFrame) + " already die at frame " +
                    std::to_string(m_f - 1) + " (" + std::to_string(static_cast<int>(o.percent)) + "%)");
        }
        return;
    }

    SnapPtr snap = m_sim.save();
    if (!snap) {
        failNow("The game could not create a checkpoint here");
        return;
    }
    InputMask held = m_f == 0 ? InputMask{0} : m_cursor.at(m_f - 1);
    SearchOptions const so = searchOptionsForRound();
    if (so.practice) m_search = std::make_unique<PracticeSearch>(m_sim, so);
    else m_search = std::make_unique<BeamSearch>(m_sim, so);
    m_search->begin(std::move(snap), m_startFrame, held, m_sim.observe());
    m_phase = GenPhase::Search;
    note("Round " + std::to_string(m_round) + ": search from frame " + std::to_string(m_startFrame));
}

void Generator::absorbSearch() {
    if (!m_search) return;
    m_search->finalizeDebug();
    auto nodes = m_search->takeDebugNodes();
    m_debugNodes.insert(m_debugNodes.end(), std::make_move_iterator(nodes.begin()),
                        std::make_move_iterator(nodes.end()));
    auto layers = m_search->takeLayerStats();
    m_layerStats.insert(m_layerStats.end(), layers.begin(), layers.end());
    SearchStats const& s = m_search->stats();
    m_totals.expansions += s.expansions;
    m_totals.simFrames += s.simFrames;
    m_totals.restores += s.restores;
    m_totals.saves += s.saves;
    m_totals.restarts += s.restarts;
    if (s.arcs) {
        note("Ship lookahead: " + std::to_string(s.arcs) + " flights, " + std::to_string(s.arcDeaths) +
             " of them died, stretch halved " + std::to_string(s.shrinks) + " time(s)");
    }
    m_totals.arcs += s.arcs;
    m_totals.arcDeaths += s.arcDeaths;
    if (s.drifts) note("Rewinds that did not land where they should: " + std::to_string(s.drifts));
    m_totals.layers = std::max(m_totals.layers, s.layers);
    m_totals.beamWidth = s.beamWidth;
    if (m_search->bestObs().percent > m_bestPercent) {
        m_bestPercent = m_search->bestObs().percent;
        m_bestFrame = m_search->bestFrame();
    }
}

void Generator::stepSearch(std::function<bool()> const& shouldYield) {
    auto st = m_search->advance(shouldYield);
    if (st == ISearch::State::Running) return;
    absorbSearch();

    auto append = [&](std::vector<Segment> const& segs) {
        auto acts = m_macro.actions();
        auto add = segmentsToActions(segs, m_search->heldAtStart());
        acts.insert(acts.end(), add.begin(), add.end());
        m_macro.setActions(std::move(acts));
    };

    if (st == ISearch::State::Solved) {
        uint32_t endFrame = m_search->solutionFrame();
        append(m_search->solution());
        note("Round " + std::to_string(m_round) + ": path found, " + std::to_string(m_macro.pressCount()) +
             " clicks, " + std::to_string(m_search->stats().restarts) + " backtracks");
        m_search.reset();
        if (m_opt.verify) {
            m_phase = GenPhase::Verify;
            m_needReset = true;
            m_message = "Verifying";
        } else {
            closeOpenHolds(endFrame);
            finishOk("Path found (not verified)");
        }
    } else if (st == ISearch::State::Failed) {
        append(m_search->bestPartial());
        std::string why = m_search->failure();
        m_search.reset();
        failNow(why + ". Best progress: " + std::to_string(static_cast<int>(m_bestPercent)) +
                "% - the partial clicks were kept so you can edit and continue from there");
    } else {
        m_search.reset();
        m_phase = GenPhase::Cancelled;
    }
}

void Generator::stepVerify() {
    if (m_needReset) {
        beginPass();
        m_trace.clear();
    }
    if (m_waiting) {
        if (!m_sim.ready()) return;
        m_waiting = false;
        if (m_sim.failed()) return;  // advance() reports the simulator's own reason
    }

    InputMask mask = m_cursor.at(m_f);
    Obs o = m_sim.step(mask);
    uint32_t frame = m_f++;
    trackBest(o);
    if (m_opt.traceStride <= 1 || frame % m_opt.traceStride == 0 || o.dead || o.completed)
        m_trace.push_back(o);

    if (o.completed) {
        if (!m_opt.verifyOnly) closeOpenHolds(m_f);
        finishOk("Verified: the level is completed in " + std::to_string(m_f) + " frames with " +
                 std::to_string(m_macro.pressCount()) + " clicks" +
                 (m_round ? " (after " + std::to_string(m_round) + " repair round(s))" : std::string()));
    } else if (o.dead) {
        repair(frame, "dies");
    } else if (m_f > m_macro.lastFrame() + m_opt.verifyTailFrames) {
        repair(m_f, "ends without finishing the level");
    }
}

void Generator::repair(uint32_t d, char const* why) {
    std::string where = "frame " + std::to_string(d) + " (" + std::to_string(static_cast<int>(m_lastObs.percent)) + "%)";
    if (m_opt.verifyOnly) {
        failNow(std::string("The replay ") + why + " at " + where);
        return;
    }
    if (d < m_userStart) {
        failNow(std::string("The replay ") + why + " at " + where +
                ", which is inside the clicks you provided - I left those alone");
        return;
    }
    if (m_round >= m_opt.maxRepairRounds) {
        failNow(std::string("The replay ") + why + " at " + where + " even after " +
                std::to_string(m_round) + " repair round(s)");
        return;
    }
    ++m_round;
    // A failed check can mean a rewind left an orb, pad or trigger used up: reset everything from now on.
    if (m_round >= 2 && m_sim.useFullRewind()) note("The check failed, so rewinds now reset the whole level first (slower)");
    uint32_t back = m_opt.repairBackFrames << std::min<uint32_t>(m_round - 1, 5);
    uint32_t s = d > back ? d - back : 0;
    s = std::max(s, m_userStart);
    m_startFrame = s;
    m_macro.cutAt(s);
    m_message = "Round " + std::to_string(m_round) + ": replay " + why + " at " + where +
                " - searching again from frame " + std::to_string(s);
    note(m_message);
    m_phase = GenPhase::Prefix;
    m_needReset = true;
}

bool Generator::advance(std::function<bool()> const& shouldYield) {
    while (!finished()) {
        if (m_sim.failed()) {
            failNow(m_sim.errorMessage().empty() ? std::string("The game reported an error")
                                                 : m_sim.errorMessage());
            break;
        }
        switch (m_phase) {
            case GenPhase::Prefix: stepPrefix(); break;
            case GenPhase::Search: stepSearch(shouldYield); break;
            case GenPhase::Verify: stepVerify(); break;
            default: return true;
        }
        if (finished()) break;
        if (m_waiting) return false;  // let the game finish restarting the level
        if (shouldYield && shouldYield()) return false;
    }
    return true;
}

GenProgress Generator::progress() const {
    GenProgress p;
    p.phase = m_phase;
    p.round = m_round;
    p.percent = m_lastObs.percent;
    p.bestPercent = m_bestPercent;
    p.bestFrame = m_bestFrame;
    p.frame = m_f;
    p.expansions = m_totals.expansions;
    p.restarts = m_totals.restarts;
    p.beamWidth = m_totals.beamWidth;
    p.arcs = m_totals.arcs;
    if (m_search) {
        p.layer = m_search->layer();
        p.beam = m_search->beamSize();
        p.frame = m_search->bestFrame();
        p.expansions += m_search->stats().expansions;
        p.restarts += m_search->stats().restarts;
        p.beamWidth = m_search->stats().beamWidth;
        p.stepSize = m_search->stats().stepSize;
        p.ship = m_search->stats().ship;
        p.look = m_search->stats().look;
        p.arcs += m_search->stats().arcs;
        p.percent = m_search->bestObs().percent;
        p.bestPercent = std::max(p.bestPercent, m_search->bestObs().percent);
    }
    return p;
}

std::string Generator::summaryCsv() const {
    std::string out = "key,value\n";
    auto row = [&](std::string const& k, std::string const& v) { out += k + "," + csv::quote(v) + "\n"; };
    row("result", genPhaseName(m_phase));
    row("message", m_message);
    row("repair_rounds", std::to_string(m_round));
    row("clicks", std::to_string(m_macro.pressCount()));
    row("last_action_frame", std::to_string(m_macro.lastFrame()));
    row("best_percent", csv::num(m_bestPercent, 2));
    row("best_frame", std::to_string(m_bestFrame));
    row("expansions", std::to_string(m_totals.expansions));
    row("simulated_frames", std::to_string(m_totals.simFrames));
    row("restores", std::to_string(m_totals.restores));
    row("saves", std::to_string(m_totals.saves));
    row("backtracks", std::to_string(m_totals.restarts));
    row("deepest_layer", std::to_string(m_totals.layers));
    row("lookahead_flights", std::to_string(m_totals.arcs));
    row("lookahead_flights_died", std::to_string(m_totals.arcDeaths));
    row("trace_rows", std::to_string(m_trace.size()));
    row("node_rows", std::to_string(m_debugNodes.size()));
    return out;
}

std::string nodesToCsv(std::vector<DebugNode> const& nodes) {
    std::string out = "round,layer,id,parent,frame,x,y,y_vel,mode,flipped,mask,score,status\n";
    out.reserve(out.size() + nodes.size() * 80);
    for (auto const& n : nodes) {
        out += std::to_string(n.round) + "," + std::to_string(n.layer) + "," + std::to_string(n.id) + "," +
               std::to_string(n.parent) + "," + std::to_string(n.frame) + "," + csv::num(n.x, 3) + "," +
               csv::num(n.y, 3) + "," + csv::num(n.yVel, 4) + "," + modeName(n.mode) + "," +
               (n.flipped ? "1" : "0") + "," + std::to_string(static_cast<int>(n.mask)) + "," +
               csv::num(n.score, 3) + "," + nodeStatusName(n.status) + "\n";
    }
    return out;
}

std::string layersToCsv(std::vector<LayerStat> const& layers) {
    std::string out = "round,layer,frame,beam,candidates,dead,banned,duplicates,pruned,reserve,best_x\n";
    for (auto const& l : layers) {
        out += std::to_string(l.round) + "," + std::to_string(l.layer) + "," + std::to_string(l.frame) + "," +
               std::to_string(l.beam) + "," + std::to_string(l.candidates) + "," + std::to_string(l.dead) +
               "," + std::to_string(l.banned) + "," + std::to_string(l.duplicates) + "," +
               std::to_string(l.pruned) + "," + std::to_string(l.reserve) + "," + csv::num(l.bestX, 3) + "\n";
    }
    return out;
}

}  // namespace pf
