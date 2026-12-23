#include "GdBridge.hpp"

#include <algorithm>
#include <memory>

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

// A retained checkpoint plus what it does not (reliably) carry.
struct GdSnap {
    CheckpointObject* checkpoint = nullptr;
    uint64_t seed = 0;
    PlayerPos p1, p2;
    double yVel1 = 0, yVel2 = 0;
    pf::InputMask held = 0;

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
