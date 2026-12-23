// Orchestrates one "Generate" job on top of ISimulator:
//   prefix replay -> beam search -> verification replay from the real level start -> (on failure)
//   rewind a little and search again.  Everything is resumable so the game can run it a few
//   milliseconds per real frame.
#pragma once

#include "Csv.hpp"
#include "Macro.hpp"
#include "Search.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pf {

struct GenOptions {
    SearchOptions search;
    uint32_t startFrame = 0;         // the search starts here, earlier clicks come from the base macro
    uint32_t maxRepairRounds = 6;
    uint32_t repairBackFrames = 96;  // first rewind distance, doubles every round (capped at x32)
    uint32_t verifyTailFrames = 600; // keep simulating this long after the last click
    bool verify = true;
    bool verifyOnly = false;         // just replay the base macro and record the trace
    uint32_t traceStride = 1;        // keep every Nth frame in the trace
};

enum class GenPhase { Idle, Prefix, Search, Verify, Done, Failed, Cancelled };
const char* genPhaseName(GenPhase p);

struct GenProgress {
    GenPhase phase = GenPhase::Idle;
    uint32_t round = 0;
    uint32_t frame = 0;
    double percent = 0;
    double bestPercent = 0;
    uint32_t bestFrame = 0;
    uint32_t layer = 0;
    uint32_t beam = 0;
    uint32_t beamWidth = 0;
    uint64_t expansions = 0;
    uint32_t restarts = 0;
    bool ship = false;
    bool look = false;      // the latest work was a ship lookahead flight
    uint64_t arcs = 0;      // ship lookahead flights so far
    uint32_t stepSize = 0;  // practice search only (0 = beam search)
};

class Generator {
public:
    Generator(ISimulator& sim, Macro base, GenOptions opt);

    void start();
    // Returns true once the job is finished (Done / Failed / Cancelled).  Call again after a
    // `false` return; it stops early when `shouldYield()` is true or the game is still busy.
    bool advance(std::function<bool()> const& shouldYield);
    void cancel();

    GenPhase phase() const { return m_phase; }
    bool finished() const {
        return m_phase == GenPhase::Done || m_phase == GenPhase::Failed || m_phase == GenPhase::Cancelled;
    }
    bool success() const { return m_phase == GenPhase::Done; }
    Macro const& result() const { return m_macro; }
    std::string const& message() const { return m_message; }
    GenProgress progress() const;

    std::vector<Obs> const& trace() const { return m_trace; }
    std::vector<DebugNode> const& debugNodes() const { return m_debugNodes; }
    std::vector<LayerStat> const& layerStats() const { return m_layerStats; }
    std::vector<std::string> const& log() const { return m_log; }
    SearchStats const& totals() const { return m_totals; }
    uint32_t rounds() const { return m_round; }

    std::string summaryCsv() const;

private:
    void stepPrefix();
    void stepSearch(std::function<bool()> const& shouldYield);
    void stepVerify();
    void repair(uint32_t frame, char const* why);
    void failNow(std::string msg);
    void finishOk(std::string msg);
    // A click still held when the level ended gets a release on the completion frame, so every
    // generated click is a proper closed click in the editor.
    void closeOpenHolds(uint32_t frame);
    void beginPass();
    void absorbSearch();
    void trackBest(Obs const& o);
    SearchOptions searchOptionsForRound() const;
    void note(std::string line);

    ISimulator& m_sim;
    Macro m_macro;
    GenOptions m_opt;
    GenPhase m_phase = GenPhase::Idle;
    std::string m_message;

    uint32_t m_userStart = 0;
    uint32_t m_startFrame = 0;
    uint32_t m_round = 0;
    uint32_t m_f = 0;
    bool m_needReset = false;
    bool m_waiting = false;
    MaskCursor m_cursor;
    Obs m_lastObs;
    double m_bestPercent = 0;
    uint32_t m_bestFrame = 0;

    std::unique_ptr<ISearch> m_search;
    std::vector<Obs> m_trace;
    std::vector<DebugNode> m_debugNodes;
    std::vector<LayerStat> m_layerStats;
    std::vector<std::string> m_log;
    SearchStats m_totals;
};

// Debug tables (CSV)
std::string nodesToCsv(std::vector<DebugNode> const& nodes);
std::string layersToCsv(std::vector<LayerStat> const& layers);

}  // namespace pf
