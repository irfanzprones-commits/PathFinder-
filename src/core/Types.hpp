// Engine-independent basic types shared by the macro model, the CSV code and the
// pathfinder search.  Nothing in src/core may include Geode or Cocos headers.
#pragma once

#include <cstdint>
#include <string>

namespace pf {

// Same numeric values as GD's PlayerButton enum (1 = jump, 2 = left, 3 = right).
enum class Button : uint8_t { Jump = 1, Left = 2, Right = 3 };

// One bit per held button: bit0..2 = P1 jump/left/right, bit3..5 = P2 jump/left/right.
using InputMask = uint8_t;

constexpr InputMask maskBit(Button b, bool player2 = false) {
    return static_cast<InputMask>(1u << ((static_cast<unsigned>(b) - 1u) + (player2 ? 3u : 0u)));
}
constexpr bool maskHas(InputMask m, Button b, bool player2 = false) {
    return (m & maskBit(b, player2)) != 0;
}

// "Still held when the macro ends".
constexpr uint32_t kOpenEnd = 0xFFFFFFFFu;

enum class Mode : uint8_t { Cube = 0, Ship, Ball, Ufo, Wave, Robot, Spider, Swing };

inline const char* modeName(uint8_t m) {
    switch (m) {
        case 0: return "cube";
        case 1: return "ship";
        case 2: return "ball";
        case 3: return "ufo";
        case 4: return "wave";
        case 5: return "robot";
        case 6: return "spider";
        case 7: return "swing";
        default: return "?";
    }
}

inline const char* buttonName(Button b) {
    switch (b) {
        case Button::Jump: return "jump";
        case Button::Left: return "left";
        case Button::Right: return "right";
    }
    return "?";
}

// What kind of orb the player is touching and could still activate.
enum class Orb : uint8_t { None = 0, Ring = 1, Dash = 2 };

// What the simulator reports after every physics frame.  `frame` is the number of frames that
// have elapsed since the level started (i.e. the state is the one *after* the step).
struct Obs {
    uint32_t frame = 0;
    double x = 0.0;
    double y = 0.0;
    double yVel = 0.0;
    double percent = 0.0;
    double speed = 0.0;      // engine specific (e.g. the player speed multiplier)
    float size = 1.f;        // 1 = normal, ~0.6 = mini
    uint8_t mode = 0;        // pf::Mode
    bool flipped = false;    // upside-down gravity
    bool onGround = false;
    bool dual = false;
    InputMask held = 0;      // buttons the engine itself reports as held
    bool dead = false;
    bool completed = false;
    bool dashing = false;    // riding a dash orb: lasts only while the button stays held
    bool buffered = false;   // the held press has not been used yet, so it would still set off an orb
    bool timed = false;      // the level has moving objects: the same place at another time differs
    Orb orb = Orb::None;
};

}  // namespace pf
