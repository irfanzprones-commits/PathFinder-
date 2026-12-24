#include "GdBridge.hpp"

#include "Config.hpp"

#include <algorithm>
#include <memory>
#include <type_traits>
#include <utility>

using namespace geode::prelude;

namespace apf {

namespace {

// Loading a checkpoint outside the game's own respawn brought back velocity and the node position,
// but the physics carried on from wherever the previous branch had left the player.  So keep the
// positions ourselves and write them back.
struct PlayerPos {
    cocos2d::CCPoint node;      // what getPositionX/Y report
    cocos2d::CCPoint physics;   // PlayerObject::m_position
    cocos2d::CCPoint last;
};

PlayerPos positionOf(PlayerObject* p) {
    if (!p) return {};
    return {p->getPosition(), p->m_position, p->m_lastPosition};
}

void putBack(PlayerObject* p, PlayerPos const& pos) {
    if (!p) return;
    p->setPosition(pos.node);
    p->m_position = pos.physics;  // after setPosition, so it has the last word
    p->m_lastPosition = pos.last;
}

template <class T>
void copyIfPossible(T& to, T const& from) {
    if constexpr (std::is_copy_assignable_v<T>) to = from;
}

// Player fields that decide whether a press still counts and whether a dash is under way.  A
// rewind outside the game's own respawn cannot be trusted to bring them back.
struct PlayerState {
    bool jumpBuffered = false, stateRingJump = false, wasJumpBuffered = false, wasRobotJump = false;
    bool stateJumpBuffered = false, statePreJump = false, touchedRing = false, touchedCustomRing = false;
    bool touchedGravityPortal = false, touchedPad = false, ringJumpedSincePress = false, usedRingThisStep = false;
    bool dashing = false;
    double dashX = 0, dashY = 0, dashAngle = 0, dashStartTime = 0;
    DashRingObject* dashRing = nullptr;
    decltype(PlayerObject::m_usedRings) usedRings;
    decltype(PlayerObject::m_touchedRings) touchedRings;
};

void readState(PlayerObject* p, PlayerState& s) {
    if (!p) return;
    s.jumpBuffered = p->m_jumpBuffered;
    s.stateRingJump = p->m_stateRingJump;
    s.wasJumpBuffered = p->m_wasJumpBuffered;
    s.wasRobotJump = p->m_wasRobotJump;
    s.stateJumpBuffered = p->m_stateJumpBuffered;
    s.statePreJump = p->m_statePreJump;
    s.touchedRing = p->m_touchedRing;
    s.touchedCustomRing = p->m_touchedCustomRing;
    s.touchedGravityPortal = p->m_touchedGravityPortal;
    s.touchedPad = p->m_touchedPad;
    s.ringJumpedSincePress = p->m_ringJumpedSincePress;
    s.usedRingThisStep = p->m_usedRingThisStep;
    s.dashing = p->m_isDashing;
    s.dashX = p->m_dashX;
    s.dashY = p->m_dashY;
    s.dashAngle = p->m_dashAngle;
    s.dashStartTime = p->m_dashStartTime;
    s.dashRing = p->m_dashRing;
    copyIfPossible(s.usedRings, p->m_usedRings);
    copyIfPossible(s.touchedRings, p->m_touchedRings);
}

void writeState(PlayerObject* p, PlayerState const& s) {
    if (!p) return;
    p->m_jumpBuffered = s.jumpBuffered;
    p->m_stateRingJump = s.stateRingJump;
    p->m_wasJumpBuffered = s.wasJumpBuffered;
    p->m_wasRobotJump = s.wasRobotJump;
    p->m_stateJumpBuffered = s.stateJumpBuffered;
    p->m_statePreJump = s.statePreJump;
    p->m_touchedRing = s.touchedRing;
    p->m_touchedCustomRing = s.touchedCustomRing;
    p->m_touchedGravityPortal = s.touchedGravityPortal;
    p->m_touchedPad = s.touchedPad;
    p->m_ringJumpedSincePress = s.ringJumpedSincePress;
    p->m_usedRingThisStep = s.usedRingThisStep;
    p->m_isDashing = s.dashing;
    p->m_dashX = s.dashX;
    p->m_dashY = s.dashY;
    p->m_dashAngle = s.dashAngle;
    p->m_dashStartTime = s.dashStartTime;
    p->m_dashRing = s.dashRing;
    copyIfPossible(p->m_usedRings, s.usedRings);
    copyIfPossible(p->m_touchedRings, s.touchedRings);
}

bool isDashOrb(GameObject* o) {
    return o->m_objectType == GameObjectType::DashRing || o->m_objectType == GameObjectType::GravityDashRing;
}

bool isOrb(GameObject* o) {
    switch (o->m_objectType) {
        case GameObjectType::YellowJumpRing:
        case GameObjectType::PinkJumpRing:
        case GameObjectType::RedJumpRing:
        case GameObjectType::GravityRing:
        case GameObjectType::GreenRing:
        case GameObjectType::DropRing:
        case GameObjectType::CustomRing:
        case GameObjectType::SpiderOrb:
        case GameObjectType::TeleportOrb:
        case GameObjectType::DashRing:
        case GameObjectType::GravityDashRing: return true;
        default: return false;
    }
}

// Triggers that can move, turn, resize or remove something solid: move, toggle, rotate, follow,
// follow player Y, scale, the area move / rotate / scale triggers, advanced follow, keyframes.
bool movesGeometry(int objectId) {
    switch (objectId) {
        case 901: case 1049: case 1346: case 1347: case 1814: case 2067:
        case 3006: case 3007: case 3008: case 3016: case 3033: return true;
        default: return false;
    }
}

// A retained checkpoint plus what it does not (reliably) carry.
struct GdSnap {
    CheckpointObject* checkpoint = nullptr;
    uint64_t seed = 0;
    PlayerPos p1, p2;
    double yVel1 = 0, yVel2 = 0;
    pf::InputMask held = 0;
    PlayerState state1, state2;
    std::vector<std::pair<uint32_t, uint8_t>> used;  // index into m_tracked, activation bits

    GdSnap() = default;
    GdSnap(GdSnap const&) = delete;
    GdSnap& operator=(GdSnap const&) = delete;
    ~GdSnap() {
        if (checkpoint) checkpoint->release();
    }
};

// pf::Mode numbering: cube=0 ship=1 ball=2 ufo=3 wave=4 robot=5 spider=6 swing=7
uint8_t vehicleOf(PlayerObject* p) {
    if (p->m_isShip) return 1;
    if (p->m_isBall) return 2;
    if (p->m_isBird) return 3;
    if (p->m_isDart) return 4;
    if (p->m_isRobot) return 5;
    if (p->m_isSpider) return 6;
    if (p->m_isSwing) return 7;
    return 0;
}

}  // namespace

bool GdBridge::levelOpen() {
    return PlayLayer::get() != nullptr;
}

void GdBridge::restart() {
    SimFlags& flags = m_engine.sim();
    flags.dead = false;
    flags.completed = false;
    flags.resetSeen = false;
    m_engine.restartLevel();
}

bool GdBridge::running() {
    auto* pl = PlayLayer::get();
    if (!pl || !pl->m_player1) return false;
    if (!m_engine.sim().resetSeen) return false;  // the restart has not happened yet
    return pl->m_started && !pl->m_player1->m_isDead;
}

uint64_t GdBridge::progress() {
    auto* pl = PlayLayer::get();
    return pl ? static_cast<uint64_t>(pl->m_gameState.m_currentProgress) : 0;
}

void GdBridge::runUpdate() {
    auto* pl = PlayLayer::get();
    if (!pl) return;
    // One physics tick is 1/240 s of level time; the extra factor keeps float error from
    // rounding the step count down to zero.
    float warp = std::clamp(pl->m_gameState.m_timeWarp, 0.f, 1.f);
    float dt = warp * (1.f / 240.f) * 1.001f;
    SimFlags& flags = m_engine.sim();
    flags.stepping = true;
    pl->m_extraDelta = 0.0;
    pl->GJBaseGameLayer::update(dt);  // goes through our update hook, which lets it pass while stepping
    flags.stepping = false;
}

void GdBridge::scanLevel() {
    auto* pl = PlayLayer::get();
    if (m_scanned || !pl || !pl->m_objects) return;
    m_scanned = true;
    size_t dashOrbs = 0;
    for (unsigned int i = 0; i < pl->m_objects->count(); ++i) {
        auto* object = static_cast<GameObject*>(pl->m_objects->objectAtIndex(i));
        if (!object) continue;
        if (movesGeometry(object->m_objectID)) m_timed = true;
        auto* enhanced = typeinfo_cast<EnhancedGameObject*>(object);
        if (!enhanced) continue;
        m_tracked.push_back(enhanced);
        if (isOrb(enhanced)) {
            m_orbs.push_back(enhanced);
            if (isDashOrb(enhanced)) ++dashOrbs;
        }
    }
    note(fmt::format("level scan: {} orbs ({} dash), moving triggers: {}, objects tracked for rewinds: {}",
                     m_orbs.size(), dashOrbs, m_timed ? "yes" : "no", m_tracked.size()));
}

// The orb the player is touching and could still set off.
pf::Orb GdBridge::orbAt(PlayerObject* player) const {
    cocos2d::CCRect const mine = player->getObjectRect();
    pf::Orb found = pf::Orb::None;
    for (auto* orb : m_orbs) {
        if (orb->m_activatedByPlayer1 && !orb->m_isMultiActivate) continue;
        if (!mine.intersectsRect(orb->getObjectRect())) continue;
        if (isDashOrb(orb)) return pf::Orb::Dash;
        found = pf::Orb::Ring;
    }
    return found;
}

uint32_t GdBridge::preferredRestoreMethod() {
    scanLevel();
    std::string const mode = cfg::text("adv-rewind");
    if (mode == "Quick") return 0;
    // Moved objects only go home when the level is reset, as practice mode does.  Orbs need the
    // player's own loader as well.
    if (mode == "Full" || m_timed) return 2;
    return m_orbs.empty() ? 0 : 1;
}

pf::Obs GdBridge::observe() {
    pf::Obs o;
    auto* pl = PlayLayer::get();
    if (!pl || !pl->m_player1) {
        o.dead = true;
        return o;
    }
    PlayerObject* p = pl->m_player1;
    SimFlags& flags = m_engine.sim();
    o.x = p->getPositionX();
    o.y = p->getPositionY();
    o.yVel = p->m_yVelocity;
    float length = pl->m_levelLength;
    o.percent = length > 1.f ? std::clamp(100.0 * o.x / static_cast<double>(length), 0.0, 100.0) : 0.0;
    o.speed = static_cast<double>(p->m_playerSpeed);
    o.size = p->m_vehicleSize;
    o.mode = vehicleOf(p);
    o.flipped = p->m_isUpsideDown;
    o.onGround = p->m_isOnGround;
    o.dual = pl->m_gameState.m_isDualMode;
    o.held = Engine::actualMask(pl);
    scanLevel();
    o.dashing = p->m_isDashing;
    o.buffered = !m_orbs.empty() && p->m_stateRingJump;  // only an orb can use a buffered click
    o.orb = orbAt(p);
    o.timed = m_timed;
    o.dead = flags.dead || p->m_isDead;
    o.completed = flags.completed || pl->m_levelEndAnimationStarted;
    return o;
}

pf::SnapPtr GdBridge::saveState() {
    auto* pl = PlayLayer::get();
    if (!pl) return nullptr;
    CheckpointObject* cp = pl->createCheckpoint();
    if (!cp) return nullptr;
    cp->retain();  // createCheckpoint hands out an autoreleased object
    auto snap = std::make_shared<GdSnap>();
    snap->checkpoint = cp;
    snap->seed = static_cast<uint64_t>(pl->m_randomSeed);
    snap->p1 = positionOf(pl->m_player1);
    snap->p2 = positionOf(pl->m_player2);
    snap->held = Engine::actualMask(pl);
    if (pl->m_player1) snap->yVel1 = pl->m_player1->m_yVelocity;
    if (pl->m_player2) snap->yVel2 = pl->m_player2->m_yVelocity;
    readState(pl->m_player1, snap->state1);
    readState(pl->m_player2, snap->state2);
    scanLevel();
    for (uint32_t i = 0; i < m_tracked.size(); ++i) {
        auto* object = m_tracked[i];
        uint8_t const bits = static_cast<uint8_t>((object->m_activated ? 1 : 0) | (object->m_activatedByPlayer1 ? 2 : 0) |
                                                  (object->m_activatedByPlayer2 ? 4 : 0));
        if (bits) snap->used.emplace_back(i, bits);
    }
    return snap;
}

std::string GdBridge::restoreMethodName(uint32_t method) const {
    switch (method) {
        case 0: return "game loader";
        case 1: return "game loader and players";
        case 2: return "practice-style respawn";
        default: return "method " + std::to_string(method);
    }
}

void GdBridge::note(std::string text) {
    geode::log::info("Auto-Pathfinder: {}", text);
    m_notes.push_back(std::move(text));
}

void GdBridge::restoreState(pf::SnapPtr const& snap, uint32_t method) {
    auto* pl = PlayLayer::get();
    auto const* s = static_cast<GdSnap const*>(snap.get());
    if (!pl || !s || !s->checkpoint) return;
    SimFlags& flags = m_engine.sim();
    flags.dead = false;
    flags.completed = false;
    CheckpointObject* cp = s->checkpoint;

    // Method 0 is the normal case.  The others only run after a check found the player somewhere
    // else than where the checkpoint was taken; say so once, before trying them, because the
    // heavier ones touch more of the game.
    if (method > 0 && method < 3 && !m_usedMethod[method]) {
        m_usedMethod[method] = true;
        note("restoring a checkpoint with \"" + restoreMethodName(method) + "\"");
    }

    // Buttons first: anything a press or release does to the player is then overwritten by the load.
    m_engine.applyMask(pl, s->held);

    switch (method) {
        case 1:
            // The game's loader, then hand each player its own part of the checkpoint again.
            pl->loadFromCheckpoint(cp);
            if (pl->m_player1 && cp->m_player1Checkpoint) pl->m_player1->loadFromCheckpoint(cp->m_player1Checkpoint);
            if (pl->m_player2 && cp->m_player2Checkpoint) pl->m_player2->loadFromCheckpoint(cp->m_player2Checkpoint);
            break;
        case 2: {
            // The way practice mode brings the player back after a death: the checkpoint goes on
            // the checkpoint stack and resetLevel() loads it.  resetLevel() only does that in
            // practice mode, which is switched on just for this call.
            if (!pl->m_checkpointArray) {
                pl->loadFromCheckpoint(cp);
                break;
            }
            bool practice = pl->m_isPracticeMode;
            int attempts = pl->m_attempts;
            pl->m_isPracticeMode = true;
            pl->m_checkpointArray->addObject(cp);
            pl->resetLevel();
            pl->m_checkpointArray->removeLastObject();
            pl->m_isPracticeMode = practice;
            pl->m_attempts = attempts;  // resetLevel() counts a new attempt
            break;
        }
        default:
            pl->loadFromCheckpoint(cp);
            break;
    }

    // A respawn lets go of the buttons, so hold them again.  Whatever this press sets off is
    // undone by the lines below.
    m_engine.applyMask(pl, s->held);

    // Orbs, pads and triggers used in the abandoned future count as unused again.
    for (auto* object : m_tracked) {
        object->m_activated = false;
        object->m_activatedByPlayer1 = false;
        object->m_activatedByPlayer2 = false;
    }
    for (auto const& [index, bits] : s->used) {
        m_tracked[index]->m_activated = (bits & 1) != 0;
        m_tracked[index]->m_activatedByPlayer1 = (bits & 2) != 0;
        m_tracked[index]->m_activatedByPlayer2 = (bits & 4) != 0;
    }
    writeState(pl->m_player1, s->state1);
    writeState(pl->m_player2, s->state2);

    putBack(pl->m_player1, s->p1);
    putBack(pl->m_player2, s->p2);
    pl->m_levelEndAnimationStarted = false;  // a branch that reached the end must not mark the others

    pl->m_queuedButtons.clear();  // clicks queued for the abandoned future
    pl->m_extraDelta = 0.0;
    pl->m_randomSeed = s->seed;
    // A ship is all momentum: put the exact vertical speed back in case the loader rounded it.
    if (pl->m_player1) pl->m_player1->m_yVelocity = s->yVel1;
    if (pl->m_player2) pl->m_player2->m_yVelocity = s->yVel2;
}

void GdBridge::setProgress(uint64_t progress) {
    auto* pl = PlayLayer::get();
    if (pl) pl->m_gameState.m_currentProgress = static_cast<unsigned int>(progress);
}

void GdBridge::applyMask(pf::InputMask mask) {
    m_engine.applyMask(PlayLayer::get(), mask);
}

void GdBridge::setWaitingForStart(bool waiting) {
    m_engine.sim().waitingStart = waiting;
}

}  // namespace apf
