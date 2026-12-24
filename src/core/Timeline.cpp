#include "Timeline.hpp"

#include <limits>

namespace pf {

bool SliceClock::observe(uint64_t progress) {
    bool fresh = false;
    if (!m_armed || progress < m_base) {
        m_armed = true;
        m_base = progress;
        fresh = true;
    }
    m_slice = static_cast<int64_t>(progress - m_base);
    return fresh;
}

void SliceClock::rebase(uint64_t progress, int64_t slice) {
    m_armed = true;
    slice = std::max<int64_t>(slice, 0);
    if (progress < static_cast<uint64_t>(slice)) {
        // Cannot happen with a sane counter; keep the clock consistent anyway.
        m_base = 0;
        m_slice = static_cast<int64_t>(progress);
        return;
    }
    m_base = progress - static_cast<uint64_t>(slice);
    m_slice = slice;
}

int64_t SliceClock::sliceAt(uint64_t progress) const {
    if (!m_armed || progress < m_base) return 0;
    return static_cast<int64_t>(progress - m_base);
}

uint32_t SliceCalibrator::median() const {
    if (m_samples.empty()) return 0;
    std::vector<uint32_t> v = m_samples;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

void Replayer::due(Macro const& macro, SliceClock const& clock, std::vector<Action>& out) {
    auto const& acts = macro.actions();
    if (m_next > acts.size()) m_next = acts.size();
    int64_t now = clock.slice();
    while (m_next < acts.size() && clock.sliceOf(acts[m_next]) <= now) {
        out.push_back(acts[m_next]);
        ++m_next;
    }
}

void Recorder::press(Macro& m, SliceClock const& clock, int64_t slice, Button b, bool down, bool player2) {
    if (slice < 0) slice = 0;
    int64_t s = clock.slicesPerFrame();
    Action a;
    a.frame = static_cast<uint32_t>(slice / s);
    a.sub = static_cast<uint8_t>(std::min<int64_t>(slice % s, 1));
    a.button = b;
    a.down = down;
    a.player2 = player2;
    m.add(a);
}

void Recorder::cutAtSlice(Macro& m, SliceClock const& clock, int64_t slice) {
    std::vector<Action> keep;
    keep.reserve(m.actions().size());
    for (auto const& a : m.actions()) {
        if (clock.sliceOf(a) < slice) keep.push_back(a);
    }
    m.setActions(std::move(keep));
}

size_t Recorder::syncHeld(Macro& m, SliceClock const& clock, int64_t slice, InputMask actual, InputMask active) {
    InputMask expected = m.maskAt(std::numeric_limits<uint32_t>::max());
    InputMask diff = static_cast<InputMask>((expected ^ actual) & active);
    if (!diff) return 0;
    if (slice < 0) slice = 0;
    int64_t s = clock.slicesPerFrame();
    // Never go back in time: an event before the last one would be re-ordered by normalize().
    uint32_t frame = static_cast<uint32_t>(slice / s);
    uint8_t sub = static_cast<uint8_t>(std::min<int64_t>(slice % s, 1));
    if (!m.empty()) {
        Action const& last = m.actions().back();
        if (last.frame > frame || (last.frame == frame && last.sub > sub)) {
            frame = last.frame;
            sub = last.sub;
        }
    }
    size_t added = 0;
    for (int bit = 0; bit < 6; ++bit) {
        if (!(diff & (1u << bit))) continue;
        Action a;
        a.frame = frame;
        a.sub = sub;
        a.button = static_cast<Button>((bit % 3) + 1);
        a.player2 = bit >= 3;
        a.down = (actual & (1u << bit)) != 0;
        m.add(a);
        ++added;
    }
    return added;
}

}  // namespace pf
