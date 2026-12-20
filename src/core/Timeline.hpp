// Slice / frame bookkeeping for the live game.  The recorder, the replayer and the simulator all
// share the same idea:
//
//   * the game advances in "slices" (one call of its input + physics step); a fixed number of
//     slices (`slicesPerFrame`, 2 on the game versions we know of) make one frame of the macro;
//   * the game exposes a running progress counter that grows by one per slice;
//   * slice 0 is the first slice of an attempt, whatever value the counter has at that moment.
//
// Everything here is plain C++ so it can be unit-tested without the game.
#pragma once

#include "Macro.hpp"
#include "Types.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace pf {

class SliceClock {
public:
    uint32_t slicesPerFrame() const { return m_s; }
    void setSlicesPerFrame(uint32_t s) { m_s = std::clamp<uint32_t>(s, 1u, 16u); }

    // The next observed counter value becomes slice 0.
    void rearm() {
        m_armed = false;
        m_base = 0;
        m_slice = 0;
    }
    bool armed() const { return m_armed; }

    // Feed the progress counter at the entry of a slice.  Returns true when this call started a
    // new attempt (first call after rearm(), or the counter went backwards).
    bool observe(uint64_t progress);
    // Declare that `progress` corresponds to `slice` (after the game loaded a checkpoint).
    void rebase(uint64_t progress, int64_t slice);
    // Slice number for a counter value (0 while not armed).
    int64_t sliceAt(uint64_t progress) const;

    int64_t slice() const { return m_slice; }
    uint32_t frame() const { return static_cast<uint32_t>(m_slice / m_s); }
    // 0 = first slice of the frame, 1 = any later slice
    uint8_t sub() const { return static_cast<uint8_t>(std::min<int64_t>(m_slice % m_s, 1)); }

    int64_t sliceOf(uint32_t frame, uint8_t sub) const {
        return static_cast<int64_t>(frame) * m_s + std::min<int64_t>(sub, static_cast<int64_t>(m_s) - 1);
    }
    int64_t sliceOf(Action const& a) const { return sliceOf(a.frame, a.sub); }

private:
    uint32_t m_s = 2;
    bool m_armed = false;
    uint64_t m_base = 0;
    int64_t m_slice = 0;
};

// Median of the progress deltas of a few forced single steps = slices per frame.
class SliceCalibrator {
public:
    explicit SliceCalibrator(size_t wanted = 7) : m_wanted(wanted) {}

    void add(uint32_t delta) {
        if (delta > 0) m_samples.push_back(delta);
    }
    size_t samples() const { return m_samples.size(); }
    bool done() const { return m_samples.size() >= m_wanted; }
    // 0 when nothing was measured
    uint32_t median() const;

private:
    size_t m_wanted;
    std::vector<uint32_t> m_samples;
};

// Hands out the macro's actions as the live game reaches their slice.
class Replayer {
public:
    void reset() { m_next = 0; }
    // Appends every not yet returned action whose slice is <= the clock's current slice.
    void due(Macro const& macro, SliceClock const& clock, std::vector<Action>& out);
    size_t next() const { return m_next; }
    bool finished(Macro const& macro) const { return m_next >= macro.actions().size(); }

private:
    size_t m_next = 0;
};

// Helpers that write what the human did into a macro.
struct Recorder {
    static void press(Macro& m, SliceClock const& clock, int64_t slice, Button b, bool down, bool player2);
    // Drop every event at or after `slice` (practice mode rewind).
    static void cutAtSlice(Macro& m, SliceClock const& clock, int64_t slice);
    // Add press/release events at `slice` so that the macro's held buttons equal `actual`
    // (restricted to the bits in `active`).  Returns how many events were added.
    static size_t syncHeld(Macro& m, SliceClock const& clock, int64_t slice, InputMask actual,
                           InputMask active = 0x3F);
    // Release everything still held at the end of the macro.
    static size_t closeHolds(Macro& m, SliceClock const& clock, int64_t slice) {
        return syncHeld(m, clock, slice, 0, 0x3F);
    }
};

}  // namespace pf
