// The pathfinder itself: a resumable beam search over "which buttons are held for the next
// few frames", with state de-duplication, dead-end memory and backtracking.  It only talks to the
// game through ISimulator, so it is unit-tested against toy levels (tests/) and driven by the
// real game in src/engine/.
#pragma once

#include "Macro.hpp"
#include "Types.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pf {

using SnapPtr = std::shared_ptr<void>;  // opaque, owned and interpreted by the simulator

class ISimulator {
public:
    virtual ~ISimulator() = default;

    // false while an asynchronous operation (level restart) is still running.
    virtual bool ready() { return true; }
    // Go back to the true start of the level.  May complete asynchronously: wait for ready().
    virtual void resetToStart() = 0;
    // Advance exactly one frame, holding `mask` from the first moment of the frame.
    virtual Obs step(InputMask mask) = 0;
    virtual Obs observe() = 0;
    // Snapshot / rewind of the whole world (checkpoint).  Restoring must also restore which
    // buttons the players hold.
    virtual SnapPtr save() = 0;
    virtual void restore(SnapPtr const& snap) = 0;

    // The simulator can abort a job (e.g. the frame counter does not advance).
    // Switch to the most thorough (slower) way of rewinding.  false = there is no other way.
    virtual bool useFullRewind() { return false; }

    virtual bool failed() const { return false; }
    virtual std::string errorMessage() const { return {}; }
};

// Ship lookahead: try hold and release two stretches ahead before committing (Lookahead.cpp).
enum class ShipLook : uint8_t {
    Off,        // ship rule only
    WhenStuck,  // ship rule, and the lookahead where that keeps dying
    Always,     // lookahead first, the ship rule only if that stays stuck
};

struct SearchOptions {
    // true = "practice mode" search (PracticeSearch): play forward, rewind only after a death.
    // false = the older, much slower beam search.  `chunk` is the first step size for both.
    bool practice = false;
    // Ship rule (practice search): pick a flight height for a short stretch and steer to it.
    bool shipRule = true;
    uint32_t shipSegment = 32;     // frames flown towards one height
    double shipSpacing = 20.0;     // distance between the heights tried (a block is 30)
    double shipQv = 1.0;           // vertical speeds closer than this count as the same state
    ShipLook shipLookahead = ShipLook::Off;  // practice search only; stretches of shipSegment frames
    uint32_t lookMinSegment = 4;   // shortest stretch the lookahead halves down to
    uint32_t chunk = 3;            // frames per decision (1 = every frame can toggle the input)
    uint32_t beamWidth = 64;       // survivors kept per layer
    uint32_t perBucket = 2;        // max survivors that look alike (same quantised state)
    uint32_t maxFrames = 240u * 900u;  // give up past this absolute frame
    bool platformer = false;       // also search left/right
    std::vector<InputMask> allowed;    // explicit masks to try (empty = derived)

    double toggleCost = 1.0;       // prefer fewer presses/releases
    double toggleDecay = 0.97;     // per frame
    double qx = 4.0, qy = 3.0, qv = 0.35;  // diversity buckets
    double fx = 0.5, fy = 0.25, fv = 0.05; // dead-end memory resolution

    uint32_t reserveKeep = 4;      // pruned nodes remembered per layer for backtracking
    uint32_t reserveLayers = 64;   // how many layers back we can backtrack
    uint32_t maxRestarts = 64;
    double widenFactor = 1.25;     // beam growth after every backtrack
    uint32_t maxBeamWidth = 512;
    uint64_t seed = 0x2545F4914F6CDD1DULL;

    bool debug = true;             // collect the node table for the debug CSV
    uint32_t debugMaxRows = 150000;
    uint32_t round = 0;            // only used to label debug rows

    static SearchOptions quick() {
        SearchOptions o;
        o.chunk = 8;
        o.beamWidth = 24;
        return o;
    }
    static SearchOptions balanced() { return SearchOptions{}; }
    static SearchOptions thorough() {
        SearchOptions o;
        o.chunk = 2;
        o.beamWidth = 128;
        o.perBucket = 3;
        return o;
    }
};

struct Segment {
    uint32_t frame = 0;   // from this frame on ...
    InputMask mask = 0;   // ... these buttons are held
};

enum class NodeStatus : uint8_t { Kept, Reserve, Pruned, Dead, Banned, Duplicate, Doomed, Path, Solution };
const char* nodeStatusName(NodeStatus s);

struct DebugNode {
    uint32_t id = 0;
    uint32_t parent = 0;
    uint32_t round = 0;
    uint32_t layer = 0;
    uint32_t frame = 0;
    double x = 0, y = 0, yVel = 0;
    uint8_t mode = 0;
    bool flipped = false;
    InputMask mask = 0;
    float score = 0.f;
    NodeStatus status = NodeStatus::Kept;
};

struct LayerStat {
    uint32_t round = 0;
    uint32_t layer = 0;
    uint32_t frame = 0;
    uint32_t beam = 0;
    uint32_t candidates = 0;
    uint32_t dead = 0;
    uint32_t banned = 0;
    uint32_t duplicates = 0;
    uint32_t pruned = 0;
    uint32_t reserve = 0;
    double bestX = 0;
};

struct SearchStats {
    uint64_t expansions = 0;  // choices tried
    uint64_t simFrames = 0;
    uint64_t restores = 0;
    uint64_t saves = 0;
    uint32_t restarts = 0;    // backtracks
    uint32_t layers = 0;      // deepest layer reached
    uint32_t beamWidth = 0;   // current (possibly widened) width
    uint32_t stepSize = 0;    // practice search: frames per decision in the current pass
    bool ship = false;        // the latest choice used the ship rule
    uint32_t drifts = 0;      // rewinds after which the player was not where it had been
    uint64_t skipped = 0;     // ship heights not flown: they would press exactly like an earlier one
    bool look = false;        // the latest choice used the ship lookahead
    uint64_t arcs = 0;        // ship lookahead: stretches flown to see what happens
    uint64_t arcDeaths = 0;   // ... of which died
    uint64_t shrinks = 0;     // ... times nothing worked out and the stretch was halved
};

// Turns "the held mask changes at these frames" into press/release actions.
std::vector<Action> segmentsToActions(std::vector<Segment> const& segments, InputMask initial);

// What the Generator needs from a search method.
class ISearch {
public:
    enum class State { Idle, Running, Solved, Failed, Cancelled };
    virtual ~ISearch() = default;
    virtual void begin(SnapPtr startSnap, uint32_t startFrame, InputMask heldMask, Obs startObs) = 0;
    virtual State advance(std::function<bool()> const& shouldYield) = 0;
    virtual void cancel() = 0;
    virtual std::string const& failure() const = 0;
    virtual std::vector<Segment> solution() const = 0;
    virtual std::vector<Segment> bestPartial() const = 0;
    virtual InputMask heldAtStart() const = 0;
    virtual uint32_t bestFrame() const = 0;
    virtual uint32_t solutionFrame() const = 0;
    virtual Obs const& bestObs() const = 0;
    virtual uint32_t layer() const = 0;
    virtual uint32_t beamSize() const = 0;
    virtual SearchStats const& stats() const = 0;
    virtual void finalizeDebug() = 0;
    virtual std::vector<DebugNode> takeDebugNodes() = 0;
    virtual std::vector<LayerStat> takeLayerStats() = 0;
};

class BeamSearch : public ISearch {
public:

    BeamSearch(ISimulator& sim, SearchOptions opt);

    // `startSnap` must be a snapshot of the state at `startFrame` (before that frame is stepped).
    void begin(SnapPtr startSnap, uint32_t startFrame, InputMask heldMask, Obs startObs);
    // Works until `shouldYield()` returns true (checked after every simulated child) or the
    // search finishes.
    State advance(std::function<bool()> const& shouldYield);
    void cancel();

    State state() const { return m_state; }
    std::string const& failure() const { return m_failure; }

    std::vector<Segment> solution() const;     // valid when Solved
    std::vector<Segment> bestPartial() const;  // deepest lineage so far (any state)
    InputMask heldAtStart() const { return m_heldAtStart; }
    uint32_t startFrame() const { return m_startFrame; }
    uint32_t bestFrame() const { return m_bestFrame; }
    uint32_t solutionFrame() const { return m_solution ? m_solution->frame : 0; }  // when Solved
    Obs const& bestObs() const { return m_bestObs; }
    uint32_t layer() const { return m_layer; }
    uint32_t beamSize() const { return static_cast<uint32_t>(m_beam.size()); }

    SearchStats const& stats() const { return m_stats; }
    // Marks the final path in the debug table (adds rows even past the row cap).
    void finalizeDebug();
    std::vector<DebugNode> takeDebugNodes() { return std::move(m_debugNodes); }
    std::vector<LayerStat> takeLayerStats() { return std::move(m_layerStats); }

private:
    struct Node {
        uint32_t id = 0;
        std::shared_ptr<Node> parent;
        SnapPtr snap;
        uint32_t frame = 0;  // frames elapsed when this state is reached
        uint32_t layer = 0;
        InputMask mask = 0;  // buttons held during the chunk that led here
        Obs obs;
        float score = 0.f;
        float toggleLoad = 0.f;
        uint32_t toggles = 0;     // never decays: tie-break against pointless clicks
        uint32_t heldFrames = 0;  // ... and against holding the button for no reason
        uint64_t key = 0;    // coarse bucket (diversity)
        uint64_t fkey = 0;   // fine key (dead-end memory)
        int32_t liveKids = 0;
        bool doomed = false;
        uint32_t debugIndex = UINT32_MAX;
    };
    using NodePtr = std::shared_ptr<Node>;

    struct Reserve {
        uint32_t layer = 0;
        std::vector<NodePtr> nodes;
    };

    void expandOne(NodePtr const& node, InputMask mask);
    void buildMasks(InputMask prev);
    void finishLayer();
    void selectNext();
    void backtrack();
    void fail(std::string reason);
    void doom(NodePtr node);
    void noteBest(NodePtr const& n);
    void addDebug(NodePtr const& n, NodeStatus st, bool force = false);
    void markDebug(NodePtr const& n, NodeStatus st);
    std::vector<Segment> lineage(NodePtr const& leaf) const;
    uint64_t rand64();

    ISimulator& m_sim;
    SearchOptions m_opt;
    State m_state = State::Idle;
    std::string m_failure;

    SnapPtr m_startSnap;
    uint32_t m_startFrame = 0;
    InputMask m_heldAtStart = 0;
    NodePtr m_root;
    NodePtr m_solution;
    NodePtr m_best;
    uint32_t m_bestFrame = 0;
    Obs m_bestObs;

    std::vector<NodePtr> m_beam;
    size_t m_cursor = 0;
    size_t m_childIdx = 0;
    std::vector<InputMask> m_masks;
    std::vector<NodePtr> m_candidates;
    std::unordered_map<uint64_t, std::vector<size_t>> m_bucket;  // bucket -> indices into m_candidates
    std::unordered_set<uint64_t> m_banned;
    std::deque<Reserve> m_reserve;
    uint32_t m_layer = 0;
    uint32_t m_width = 0;
    uint32_t m_rootRestarts = 0;
    bool m_exhausted = false;
    uint32_t m_nextId = 1;
    uint64_t m_rng = 1;

    uint32_t m_layerDead = 0, m_layerBanned = 0, m_layerDup = 0, m_layerPruned = 0;

    SearchStats m_stats;
    std::vector<DebugNode> m_debugNodes;
    std::vector<LayerStat> m_layerStats;
    uint64_t m_debugCounter = 0;
};

uint64_t stateKey(Obs const& o, InputMask mask, double qx, double qy, double qv);

// Works like a player in practice mode.  It plays forward holding its current choice; when it
// dies it goes back to the last checkpoint, changes the latest choice it has not tried yet and
// carries on.  States it has already been in are not explored twice.  If it stays stuck it goes
// back further, and if it is still stuck it uses shorter steps (finer timing) until it gets past.
class PracticeSearch : public ISearch {
public:
    PracticeSearch(ISimulator& sim, SearchOptions opt);

    void begin(SnapPtr startSnap, uint32_t startFrame, InputMask heldMask, Obs startObs) override;
    State advance(std::function<bool()> const& shouldYield) override;
    void cancel() override;

    std::string const& failure() const override { return m_failure; }
    std::vector<Segment> solution() const override;
    std::vector<Segment> bestPartial() const override { return m_best; }
    InputMask heldAtStart() const override { return m_heldAtStart; }
    uint32_t bestFrame() const override { return m_bestFrame; }
    uint32_t solutionFrame() const override { return m_solutionFrame; }
    Obs const& bestObs() const override { return m_bestObs; }
    uint32_t layer() const override { return static_cast<uint32_t>(m_path.size()); }
    uint32_t beamSize() const override { return 1; }
    SearchStats const& stats() const override { return m_stats; }
    void finalizeDebug() override {}
    std::vector<DebugNode> takeDebugNodes() override { return std::move(m_debugNodes); }
    std::vector<LayerStat> takeLayerStats() override { return {}; }

private:
    // What the ship rule saw and did at one of its decisions.
    struct Tick {
        double y = 0, vy = 0;
        bool flipped = false;
        InputMask mask = 0;
    };
    // Ship lookahead: one first stretch (hold or release) and what can follow it.
    struct Branch {
        InputMask mask = 0;
        bool played = false, dead = false, taken = false;
        uint32_t len = 0;    // frames of the first stretch
        Obs end;             // state after it
        double vy = 0;       // vertical movement per frame there
        SnapPtr snap;        // checkpoint of that state
        int follows = 0;     // second stretches flown (0..2)
        int alive = 0;       // ... that survived
    };
    struct Choice {
        uint32_t frame = 0;  // frames elapsed before this choice is played
        std::vector<InputMask> options;
        size_t next = 0;     // options[next - 1] is the one being played
        InputMask mask = 0;
        uint64_t key = 0;    // state this choice starts from
        uint32_t step = 4;   // how many frames it is held for (ship: at most)
        uint32_t len = 0;    // how many frames were really played
        std::vector<Segment> inputs;  // what was pressed, for playing it again
        bool ship = false;
        std::vector<double> targets;  // ship: flight heights to try instead of `options`
        std::vector<std::vector<Tick>> flown;  // ship: the flights already tried from here
        uint32_t tick = 4;   // ship: frames between steering decisions
        double vy = 0;       // vertical movement per frame when the choice starts
        Obs start;
        bool look = false;   // ship lookahead; `step` is then the stretch length
        Branch branch[2];    // [0] keeps the button as it is, [1] changes it
        size_t count() const { return ship ? targets.size() : options.size(); }
    };
    struct Checkpoint {
        size_t depth = 0;    // taken just before m_path[depth] is played
        SnapPtr snap;
    };

    Choice makeChoice(Obs const& o, uint32_t frame, InputMask prev, double vy) const;
    void startPass();
    void tryNext();
    // Lookahead.cpp
    static void resetBranches(Choice& c, InputMask prev);
    void tryLook();
    void flyFirst(Choice& c, Branch& b);
    void flyFollow(Choice& c, Branch& b);
    void arcDied(Obs const& o, uint32_t frame, InputMask mask);
    static int bestBranch(Choice const& c);
    void deadEnd();
    void goTo(SnapPtr const& snap);
    // A choice led to a live, new state: note progress and set up the next decision.
    void accept(Obs const& o, uint32_t frame, InputMask mask, uint64_t key, SnapPtr const& here);
    void solved(Obs const& o, uint32_t frame, InputMask mask);
    // How the next ship decision is made (depends on the setting and on how stuck we are).
    enum class ShipPlan { Rule, FineRule, Lookahead, Taps };
    ShipPlan shipPlan() const;
    Obs play(Choice& c, bool again);
    static InputMask steer(double target, double y, double vy, bool flipped);
    static bool sameAsEarlier(Choice const& c, double target);
    void jumpBack();
    void popChoice(bool forget);
    void debugRow(Obs const& o, uint32_t frame, InputMask mask, NodeStatus st);

    ISimulator& m_sim;
    SearchOptions m_opt;
    State m_state = State::Idle;
    std::string m_failure;

    SnapPtr m_startSnap;
    uint32_t m_startFrame = 0;
    InputMask m_heldAtStart = 0;
    Obs m_startObs;
    double m_vy = 0;            // vertical movement per frame after the last play()
    uint32_t m_shipLevel = 0;  // how far down the ShipPlan list we are; back to 0 after a new best
    uint32_t m_shipStuck = 0;  // ship rule deaths since the last new best
    uint32_t m_arcStuck = 0;   // the same for lookahead arcs

    uint32_t m_step = 4;
    std::vector<Choice> m_path;
    std::vector<Checkpoint> m_checkpoints;
    std::unordered_set<uint64_t> m_seen;
    size_t m_simDepth = 0;     // how many choices of m_path the game has played
    bool m_needRestore = false;
    SnapPtr m_at;              // the checkpoint the game is exactly at right now, if any

    std::vector<Segment> m_best;
    double m_bestScore = 0;
    uint32_t m_bestFrame = 0;
    Obs m_bestObs;
    uint32_t m_solutionFrame = 0;
    uint32_t m_deathsStuck = 0;   // since the last jump back
    uint32_t m_passStuck = 0;     // since the last change of step size
    uint32_t m_sinceBest = 0;     // since the last new best
    uint32_t m_jumpFrames = 48;

    SearchStats m_stats;
    std::vector<DebugNode> m_debugNodes;
};

}  // namespace pf
