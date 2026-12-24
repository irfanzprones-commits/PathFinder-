#include "Search.hpp"

#include <algorithm>
#include <cmath>

namespace pf {

namespace {

uint64_t splitmix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

uint64_t mixKey(uint64_t h, uint64_t v) {
    return splitmix(h ^ (v + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2)));
}

int64_t quant(double v, double step) {
    if (!(step > 0.0)) step = 1.0;
    return static_cast<int64_t>(std::floor(v / step));
}

}  // namespace

uint64_t stateKey(Obs const& o, InputMask mask, double qx, double qy, double qv) {
    uint64_t flags = static_cast<uint64_t>(o.mode) | (static_cast<uint64_t>(o.flipped) << 8) |
                     (static_cast<uint64_t>(o.onGround) << 9) | (static_cast<uint64_t>(o.dual) << 10) |
                     (static_cast<uint64_t>(mask) << 16) | (static_cast<uint64_t>(o.dashing) << 24) |
                     (static_cast<uint64_t>(o.buffered) << 25) | (static_cast<uint64_t>(o.orb) << 26);
    uint64_t h = 0x51ED270B3F1A2C4DULL;
    h = mixKey(h, static_cast<uint64_t>(quant(o.x, qx)));
    h = mixKey(h, static_cast<uint64_t>(quant(o.y, qy)));
    h = mixKey(h, static_cast<uint64_t>(quant(o.yVel, qv)));
    h = mixKey(h, static_cast<uint64_t>(quant(o.speed, 0.01)));
    h = mixKey(h, static_cast<uint64_t>(quant(o.size, 0.05)));
    h = mixKey(h, flags);
    // Moving objects: waiting in one place is not the same state a quarter of a second later.
    if (o.timed) h = mixKey(h, static_cast<uint64_t>(o.frame / 15));
    return h;
}

const char* nodeStatusName(NodeStatus s) {
    switch (s) {
        case NodeStatus::Kept: return "kept";
        case NodeStatus::Reserve: return "reserve";
        case NodeStatus::Pruned: return "pruned";
        case NodeStatus::Dead: return "dead";
        case NodeStatus::Banned: return "banned";
        case NodeStatus::Duplicate: return "duplicate";
        case NodeStatus::Doomed: return "doomed";
        case NodeStatus::Path: return "path";
        case NodeStatus::Solution: return "solution";
    }
    return "?";
}

std::vector<Action> segmentsToActions(std::vector<Segment> const& segs, InputMask initial) {
    std::vector<Action> out;
    InputMask cur = initial;
    for (auto const& s : segs) {
        InputMask diff = static_cast<InputMask>(cur ^ s.mask);
        if (!diff) continue;
        for (int bit = 0; bit < 6; ++bit) {
            InputMask b = static_cast<InputMask>(1u << bit);
            if (!(diff & b)) continue;
            Action a;
            a.frame = s.frame;
            a.sub = 0;
            a.button = static_cast<Button>((bit % 3) + 1);
            a.player2 = bit >= 3;
            a.down = (s.mask & b) != 0;
            out.push_back(a);
        }
        cur = s.mask;
    }
    return out;
}

// ------------------------------------------------------------------------------------------

BeamSearch::BeamSearch(ISimulator& sim, SearchOptions opt) : m_sim(sim), m_opt(std::move(opt)) {
    if (m_opt.chunk < 1) m_opt.chunk = 1;
    if (m_opt.beamWidth < 1) m_opt.beamWidth = 1;
    if (m_opt.perBucket < 1) m_opt.perBucket = 1;
    if (m_opt.maxBeamWidth < m_opt.beamWidth) m_opt.maxBeamWidth = m_opt.beamWidth;
    if (m_opt.widenFactor < 1.0) m_opt.widenFactor = 1.0;
}

uint64_t BeamSearch::rand64() {
    uint64_t x = m_rng;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    m_rng = x;
    return x * 0x2545F4914F6CDD1DULL;
}

void BeamSearch::begin(SnapPtr startSnap, uint32_t startFrame, InputMask held, Obs startObs) {
    m_startSnap = std::move(startSnap);
    m_startFrame = startFrame;
    m_heldAtStart = held;
    m_rng = splitmix(m_opt.seed) | 1ULL;
    m_nextId = 1;
    m_root = std::make_shared<Node>();
    m_root->id = 0;
    m_root->snap = m_startSnap;
    m_root->frame = startFrame;
    m_root->layer = 0;
    m_root->mask = held;
    m_root->obs = startObs;
    m_best = m_root;
    m_bestFrame = startFrame;
    m_bestObs = startObs;
    m_solution.reset();
    m_beam.assign(1, m_root);
    m_reserve.clear();
    m_banned.clear();
    m_layer = 0;
    m_width = m_opt.beamWidth;
    m_rootRestarts = 0;
    m_restartBase = 0;
    m_exhausted = false;
    m_stats = SearchStats{};
    m_stats.beamWidth = m_width;
    m_debugNodes.clear();
    m_layerStats.clear();
    m_debugCounter = 0;
    m_failure.clear();
    m_cursor = 0;
    m_childIdx = 0;
    m_candidates.clear();
    m_bucket.clear();
    m_layerDead = m_layerBanned = m_layerDup = m_layerPruned = 0;
    m_state = State::Running;
}

void BeamSearch::cancel() {
    if (m_state == State::Running) m_state = State::Cancelled;
}

void BeamSearch::fail(std::string reason) {
    m_failure = std::move(reason);
    m_state = State::Failed;
}

BeamSearch::State BeamSearch::advance(std::function<bool()> const& shouldYield) {
    while (m_state == State::Running) {
        if (m_beam.empty()) {  // cannot happen, but never spin on it
            fail("The search ran out of states");
            break;
        }
        if (m_cursor >= m_beam.size()) {
            finishLayer();
            if (m_state == State::Running && shouldYield && shouldYield()) break;
            continue;
        }
        NodePtr node = m_beam[m_cursor];
        if (m_childIdx == 0) buildMasks(node->mask);
        InputMask mask = m_masks[m_childIdx];
        expandOne(node, mask);
        if (m_state != State::Running) break;
        if (++m_childIdx >= m_masks.size()) {
            m_childIdx = 0;
            ++m_cursor;
        }
        if (shouldYield && shouldYield()) break;
    }
    return m_state;
}

void BeamSearch::buildMasks(InputMask prev) {
    m_masks.clear();
    m_masks.push_back(prev);
    auto add = [&](InputMask m) {
        if (std::find(m_masks.begin(), m_masks.end(), m) == m_masks.end()) m_masks.push_back(m);
    };
    InputMask J = maskBit(Button::Jump), L = maskBit(Button::Left), R = maskBit(Button::Right);
    if (!m_opt.allowed.empty()) {
        for (InputMask m : m_opt.allowed) add(m);
        return;
    }
    if (!m_opt.platformer) {
        add(static_cast<InputMask>(prev ^ J));
        return;
    }
    InputMask base = static_cast<InputMask>(prev & ~(J | L | R));
    for (int j = 0; j < 2; ++j)
        for (int d = 0; d < 3; ++d)
            add(static_cast<InputMask>(base | (j ? J : 0) | (d == 1 ? L : 0) | (d == 2 ? R : 0)));
}

void BeamSearch::addDebug(NodePtr const& n, NodeStatus st, bool force) {
    if (!m_opt.debug) return;
    ++m_debugCounter;
    size_t cap = m_opt.debugMaxRows;
    if (!force) {
        if (m_debugNodes.size() >= cap) return;
        bool bulk = st == NodeStatus::Dead || st == NodeStatus::Duplicate || st == NodeStatus::Banned;
        if (bulk && m_debugNodes.size() >= cap / 2 && (m_debugCounter % 8) != 0) return;
    }
    DebugNode d;
    d.id = n->id;
    d.parent = n->parent ? n->parent->id : 0;
    d.round = m_opt.round;
    d.layer = n->layer;
    d.frame = n->frame;
    d.x = n->obs.x;
    d.y = n->obs.y;
    d.yVel = n->obs.yVel;
    d.mode = n->obs.mode;
    d.flipped = n->obs.flipped;
    d.mask = n->mask;
    d.score = n->score;
    d.status = st;
    n->debugIndex = static_cast<uint32_t>(m_debugNodes.size());
    m_debugNodes.push_back(d);
}

void BeamSearch::markDebug(NodePtr const& n, NodeStatus st) {
    if (n && n->debugIndex < m_debugNodes.size()) m_debugNodes[n->debugIndex].status = st;
}

void BeamSearch::finalizeDebug() {
    if (!m_opt.debug) return;
    NodePtr leaf = m_solution ? m_solution : m_best;
    for (NodePtr cur = leaf; cur; cur = cur->parent) {
        if (cur == m_solution) continue;  // keeps its "solution" status
        if (cur->debugIndex < m_debugNodes.size()) markDebug(cur, NodeStatus::Path);
        else addDebug(cur, NodeStatus::Path, true);
    }
}

void BeamSearch::expandOne(NodePtr const& node, InputMask mask) {
    m_sim.restore(node->snap);
    ++m_stats.restores;

    Obs o = node->obs;
    uint32_t f = node->frame;
    for (uint32_t i = 0; i < m_opt.chunk; ++i) {
        o = m_sim.step(mask);
        ++f;
        ++m_stats.simFrames;
        if (o.dead || o.completed || m_sim.failed()) break;
    }
    ++m_stats.expansions;

    if (m_sim.failed()) {
        fail(m_sim.errorMessage().empty() ? std::string("The game reported an error") : m_sim.errorMessage());
        return;
    }

    auto child = std::make_shared<Node>();
    child->id = m_nextId++;
    child->parent = node;
    child->frame = f;
    child->layer = node->layer + 1;
    child->mask = mask;
    child->obs = o;

    if (o.completed) {
        m_solution = child;
        m_state = State::Solved;
        addDebug(child, NodeStatus::Solution, true);
        return;
    }
    if (o.dead) {
        ++m_layerDead;
        addDebug(child, NodeStatus::Dead);
        return;
    }

    // Clicking fast is how a wave flies, and a dash only lasts while held: neither is waste.
    bool const wave = o.mode == static_cast<uint8_t>(Mode::Wave);
    bool toggled = mask != node->mask;
    child->toggleLoad = node->toggleLoad * static_cast<float>(std::pow(m_opt.toggleDecay, m_opt.chunk)) +
                        (toggled && !wave ? 1.f : 0.f);
    child->toggles = node->toggles + (toggled ? 1u : 0u);
    child->heldFrames = node->heldFrames + (mask && !wave && !o.dashing ? f - node->frame : 0u);
    float noise = static_cast<float>(rand64() % 1000ULL) * 1e-6f;
    // toggleLoad fades, so on its own an old pointless click soon costs less than the noise.
    child->score = static_cast<float>(o.x) - static_cast<float>(m_opt.toggleCost) * child->toggleLoad -
                   0.01f * static_cast<float>(child->toggles) - 0.001f * static_cast<float>(child->heldFrames) + noise;
    child->key = stateKey(o, mask, m_opt.qx, wave ? m_opt.qy * 0.5 : m_opt.qy, m_opt.qv);
    child->fkey = stateKey(o, mask, m_opt.fx, m_opt.fy, m_opt.fv);

    if (m_banned.count(mixKey(child->layer, child->fkey))) {
        ++m_layerBanned;
        addDebug(child, NodeStatus::Banned);
        return;
    }

    // Only perBucket look-alike states survive a layer.  Buckets are coarse, so normally the
    // first ones found stay.  But when two states are the same at fine resolution their futures are
    // too: then keep the cheaper history (presses and frames held, which unlike toggleLoad do not
    // make an old long hold look better than a plain tap made just now).
    auto cost = [](NodePtr const& n) { return 4u * n->toggles + n->heldFrames; };
    auto& bucket = m_bucket[child->key];
    size_t slot = m_candidates.size();
    if (bucket.size() >= m_opt.perBucket) {
        // The parent still counts a skipped twin as "possibly alive" so a dead-end is never
        // declared on the strength of it.
        ++m_layerDup;
        for (size_t i : bucket) {
            if (m_candidates[i]->fkey == child->fkey && cost(child) < cost(m_candidates[i])) slot = i;
        }
        if (slot == m_candidates.size()) {
            ++node->liveKids;
            addDebug(child, NodeStatus::Duplicate);
            return;
        }
        markDebug(m_candidates[slot], NodeStatus::Duplicate);
    }

    child->snap = m_sim.save();
    ++m_stats.saves;
    ++node->liveKids;
    addDebug(child, NodeStatus::Kept);
    if (slot == m_candidates.size()) {
        bucket.push_back(slot);
        m_candidates.push_back(std::move(child));
    } else {
        m_candidates[slot] = std::move(child);
    }
}

void BeamSearch::doom(NodePtr n) {
    while (n && !n->doomed) {
        n->doomed = true;
        n->snap.reset();
        m_banned.insert(mixKey(n->layer, n->fkey));
        markDebug(n, NodeStatus::Doomed);
        NodePtr p = n->parent;
        if (!p) {
            m_exhausted = true;
            break;
        }
        if (--p->liveKids > 0) break;
        n = p;
    }
}

void BeamSearch::noteBest(NodePtr const& n) {
    if (!m_best || n->layer > m_best->layer || (n->layer == m_best->layer && n->obs.x > m_best->obs.x)) {
        m_best = n;
        m_bestFrame = n->frame;
        m_bestObs = n->obs;
    }
}

void BeamSearch::finishLayer() {
    LayerStat ls;
    ls.round = m_opt.round;
    ls.layer = m_layer;
    ls.frame = m_beam.empty() ? m_startFrame : m_beam.front()->frame;
    ls.beam = static_cast<uint32_t>(m_beam.size());
    ls.candidates = static_cast<uint32_t>(m_candidates.size());
    ls.dead = m_layerDead;
    ls.banned = m_layerBanned;
    ls.duplicates = m_layerDup;
    double bestX = 0;
    for (auto const& c : m_candidates) bestX = std::max(bestX, c->obs.x);
    ls.bestX = bestX;

    for (auto& n : m_beam) {
        n->snap.reset();
        if (n->liveKids == 0 && !n->doomed) doom(n);
    }

    auto pushStat = [&]() {
        if (m_opt.debug && m_layerStats.size() < m_opt.debugMaxRows) m_layerStats.push_back(ls);
    };

    if (m_candidates.empty()) {
        pushStat();
        m_beam.clear();
        backtrack();
        return;
    }

    selectNext();
    ls.pruned = m_layerPruned;
    uint32_t reserved = 0;
    for (auto const& r : m_reserve) reserved += static_cast<uint32_t>(r.nodes.size());
    ls.reserve = reserved;
    pushStat();

    m_layerDead = m_layerBanned = m_layerDup = m_layerPruned = 0;

    if (!m_beam.empty() && m_beam.front()->frame >= m_opt.maxFrames) {
        fail("Reached the frame limit (" + std::to_string(m_opt.maxFrames) + ") without finishing the level");
    }
}

void BeamSearch::selectNext() {
    std::unordered_map<uint64_t, std::vector<NodePtr>> groups;
    std::vector<uint64_t> order;
    for (auto& c : m_candidates) {
        auto& g = groups[c->key];
        if (g.empty()) order.push_back(c->key);
        g.push_back(c);
    }
    auto better = [](NodePtr const& a, NodePtr const& b) {
        if (a->score != b->score) return a->score > b->score;
        return a->id < b->id;
    };
    for (uint64_t k : order) std::sort(groups[k].begin(), groups[k].end(), better);
    std::sort(order.begin(), order.end(), [&](uint64_t a, uint64_t b) {
        float sa = groups[a].front()->score, sb = groups[b].front()->score;
        if (sa != sb) return sa > sb;
        return a < b;
    });

    // Round-robin over the buckets so a crowd of near-identical states cannot push out the
    // lonely ones (those are usually the "unusual" jump timings that save the run later).
    std::vector<NodePtr> ranked;
    ranked.reserve(m_candidates.size());
    for (size_t r = 0;; ++r) {
        bool any = false;
        for (uint64_t k : order) {
            auto& g = groups[k];
            if (r < g.size()) {
                ranked.push_back(g[r]);
                any = true;
            }
        }
        if (!any) break;
    }

    size_t keep = std::min<size_t>(m_width, ranked.size());
    std::vector<NodePtr> selected(ranked.begin(), ranked.begin() + static_cast<std::ptrdiff_t>(keep));

    Reserve res;
    res.layer = m_layer + 1;
    for (size_t i = keep; i < ranked.size(); ++i) {
        if (res.nodes.size() < m_opt.reserveKeep) {
            res.nodes.push_back(ranked[i]);
            markDebug(ranked[i], NodeStatus::Reserve);
        } else {
            ranked[i]->snap.reset();
            markDebug(ranked[i], NodeStatus::Pruned);
        }
    }
    m_layerPruned = static_cast<uint32_t>(ranked.size() - keep);
    if (!res.nodes.empty()) {
        m_reserve.push_back(std::move(res));
        while (m_reserve.size() > m_opt.reserveLayers) m_reserve.pop_front();
    }

    for (auto& n : selected) noteBest(n);

    m_beam = std::move(selected);
    ++m_layer;
    m_stats.layers = std::max(m_stats.layers, m_layer);
    m_cursor = 0;
    m_childIdx = 0;
    m_candidates.clear();
    m_bucket.clear();
}

void BeamSearch::backtrack() {
    ++m_stats.restarts;

    auto resetLayerState = [&]() {
        m_cursor = 0;
        m_childIdx = 0;
        m_candidates.clear();
        m_bucket.clear();
        m_layerDead = m_layerBanned = m_layerDup = m_layerPruned = 0;
    };
    auto restartFromRoot = [&]() {
        m_root->snap = m_startSnap;
        m_root->liveKids = 0;
        m_root->doomed = false;
        m_beam.assign(1, m_root);
        m_layer = 0;
        m_reserve.clear();
        m_rng = splitmix(m_opt.seed + 0x1000ULL * (m_rootRestarts + 1)) | 1ULL;
        resetLayerState();
    };

    // Out of alternatives with this step size: the timing that gets through may be finer than
    // that, so halve the step and search again before giving up.
    auto refine = [&]() {
        if (m_opt.chunk <= 1) return false;
        m_opt.chunk /= 2;
        m_banned.clear();
        m_exhausted = false;
        m_rootRestarts = 0;
        m_restartBase = m_stats.restarts;
        restartFromRoot();
        return true;
    };

    if (m_exhausted) {
        if (refine()) return;
        // everything below the root has been proven fatal at this resolution; forget what we
        // "learned" (it may be too coarse) and try once more with a wider beam
        if (++m_rootRestarts > 2) {
            fail("Every path I could find dies - the level may need a different approach "
                 "(try a smaller step, a wider beam or the platformer option)");
            return;
        }
        m_banned.clear();
        m_exhausted = false;
        m_width = std::min<uint32_t>(m_opt.maxBeamWidth, m_width * 2);
        m_stats.beamWidth = m_width;
        restartFromRoot();
        return;
    }

    if (m_stats.restarts - m_restartBase > m_opt.maxRestarts) {
        if (refine()) return;
        fail("Gave up after " + std::to_string(m_opt.maxRestarts) + " backtracks");
        return;
    }

    uint32_t grown = static_cast<uint32_t>(std::ceil(static_cast<double>(m_width) * m_opt.widenFactor));
    m_width = std::min<uint32_t>(m_opt.maxBeamWidth, std::max<uint32_t>(m_width + 1, grown));
    m_stats.beamWidth = m_width;

    while (!m_reserve.empty()) {
        Reserve& r = m_reserve.back();
        r.nodes.erase(std::remove_if(r.nodes.begin(), r.nodes.end(),
                                     [](NodePtr const& n) { return n->doomed || !n->snap; }),
                      r.nodes.end());
        if (r.nodes.empty()) {
            m_reserve.pop_back();
            continue;
        }
        size_t take = std::min<size_t>(m_width, r.nodes.size());
        m_beam.assign(r.nodes.begin(), r.nodes.begin() + static_cast<std::ptrdiff_t>(take));
        r.nodes.erase(r.nodes.begin(), r.nodes.begin() + static_cast<std::ptrdiff_t>(take));
        m_layer = r.layer;
        if (r.nodes.empty()) m_reserve.pop_back();
        resetLayerState();
        for (auto& n : m_beam) markDebug(n, NodeStatus::Kept);
        return;
    }

    if (refine()) return;
    if (++m_rootRestarts > 3) {
        fail("Ran out of alternatives after " + std::to_string(m_stats.restarts) + " backtracks");
        return;
    }
    restartFromRoot();
}

std::vector<Segment> BeamSearch::lineage(NodePtr const& leaf) const {
    std::vector<Segment> rev;
    for (Node const* n = leaf.get(); n && n->parent; n = n->parent.get()) {
        rev.push_back(Segment{n->parent->frame, n->mask});
    }
    std::reverse(rev.begin(), rev.end());
    std::vector<Segment> out;
    for (auto const& s : rev) {
        if (out.empty() || out.back().mask != s.mask) out.push_back(s);
    }
    return out;
}

std::vector<Segment> BeamSearch::solution() const {
    return m_solution ? lineage(m_solution) : std::vector<Segment>{};
}

std::vector<Segment> BeamSearch::bestPartial() const {
    return m_best ? lineage(m_best) : std::vector<Segment>{};
}

}  // namespace pf
