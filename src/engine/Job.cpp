#include "Job.hpp"

#include "Build.hpp"
#include "Config.hpp"
#include "Deferred.hpp"
#include "Files.hpp"

#include <algorithm>
#include <chrono>

using namespace geode::prelude;

namespace apf {

namespace {

std::string clip(std::string s, size_t n) {
    if (s.size() > n) {
        s.resize(n);
        s += "...";
    }
    return s;
}

}  // namespace

Job* Job::create(GenRequest const& req) {
    auto* ret = new Job();
    if (ret->init(req)) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

Job::~Job() {
    // Safety net: if we are destroyed without having finished, give the game back.
    if (!m_done) {
        restoreAudio();
        Engine::get().jobEnded(this);
    }
}

bool Job::init(GenRequest const& req) {
    if (!CCNode::init()) return false;
    auto* pl = PlayLayer::get();
    auto scene = CCDirector::get()->getRunningScene();
    if (!pl || !scene) return false;

    Engine& eng = Engine::get();
    m_req = req;

    pf::Macro base = eng.macro();
    if (!req.verifyOnly && req.startFrame == 0) base.clear();  // a new search from scratch
    eng.stampMacro(base);

    pf::GenOptions opt = cfg::genOptions(Engine::platformer(), Engine::twoPlayer(), req.startFrame, req.verifyOnly);

    pf::LiveSimOptions liveOpt;
    int64_t forced = cfg::integer("adv-slices-per-frame");
    if (forced > 0) liveOpt.slicesPerFrame = static_cast<uint32_t>(std::clamp<int64_t>(forced, 1, 16));
    liveOpt.verifyRestore = cfg::flag("adv-verify-restore");

    m_bridge = std::make_unique<GdBridge>(eng);
    m_sim = std::make_unique<pf::LiveSim>(*m_bridge, liveOpt);
    m_gen = std::make_unique<pf::Generator>(*m_sim, std::move(base), opt);

    eng.jobBegan(this, m_sim.get());
    if (cfg::flag("gen-mute")) muteAudio();
    buildOverlay();
    scene->addChild(this, 1000);
    this->scheduleUpdate();
    m_gen->start();
    refreshOverlay();
    return true;
}

void Job::buildOverlay() {
    auto win = CCDirector::get()->getWinSize();
    float w = std::min(win.width - 20.f, 380.f);
    float h = 74.f;

    auto panel = CCLayerColor::create(ccColor4B{0, 0, 0, 175}, w, h);
    panel->setPosition({(win.width - w) / 2.f, win.height - h - 8.f});
    this->addChild(panel);

    m_title = CCLabelBMFont::create(m_req.verifyOnly ? "Auto-Pathfinder: verifying" : "Auto-Pathfinder: generating",
                                    "goldFont.fnt");
    m_title->setScale(0.5f);
    m_title->setAnchorPoint({0.f, 0.5f});
    m_title->setPosition({10.f, h - 12.f});
    panel->addChild(m_title);

    m_line1 = CCLabelBMFont::create("starting...", "bigFont.fnt");
    m_line1->setScale(0.3f);
    m_line1->setAnchorPoint({0.f, 0.5f});
    m_line1->setPosition({10.f, h - 30.f});
    panel->addChild(m_line1);

    m_line2 = CCLabelBMFont::create("", "chatFont.fnt");
    m_line2->setScale(0.6f);
    m_line2->setAnchorPoint({0.f, 0.5f});
    m_line2->setPosition({10.f, h - 46.f});
    panel->addChild(m_line2);

    m_barWidth = w - 20.f;
    auto barBg = CCLayerColor::create(ccColor4B{70, 70, 70, 255}, m_barWidth, 7.f);
    barBg->setPosition({10.f, 8.f});
    panel->addChild(barBg);
    m_bar = CCLayerColor::create(ccColor4B{90, 220, 120, 255}, 1.f, 7.f);
    m_bar->setPosition({10.f, 8.f});
    panel->addChild(m_bar);

    auto menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    panel->addChild(menu);
    auto cancelSpr = ButtonSprite::create("Cancel", 0.5f);
    auto cancelBtn = CCMenuItemExt::createSpriteExtra(cancelSpr, [this](CCMenuItemSpriteExtra*) { this->cancel(false); });
    cancelBtn->setPosition({w - 38.f, h - 18.f});
    menu->addChild(cancelBtn);
}

void Job::refreshOverlay() {
    if (!m_gen || !m_line1) return;
    pf::GenProgress p = m_gen->progress();
    // Three numbered steps, in plain words.
    std::string step;
    switch (p.phase) {
        case pf::GenPhase::Prefix: step = "Step 1 of 3: getting ready"; break;
        case pf::GenPhase::Search: step = fmt::format("Step 2 of 3: finding clicks  (best {:.1f}%)", p.bestPercent); break;
        case pf::GenPhase::Verify: step = fmt::format("Step 3 of 3: checking from the start  ({:.1f}%)", p.percent); break;
        default: step = "Finishing"; break;
    }
    std::string detail;
    if (p.phase == pf::GenPhase::Search) {
        if (p.look) detail = fmt::format("Ship lookahead: hold or release, two steps ahead.  Flights: {}", p.arcs);
        else if (p.ship) detail = fmt::format("Ship rule: pick a height, fly to it, crash, pick another.  Tries: {}", p.expansions);
        else detail = p.stepSize ? fmt::format("Play, die, rewind, try again.  Tries: {}  Timing: {} frame(s)", p.expansions, p.stepSize)
                            : fmt::format("Deep mode.  Tries: {}  Paths kept: {}", p.expansions, p.beam);
    } else if (p.phase == pf::GenPhase::Verify) {
        detail = "Replaying the result to make sure it finishes the level.";
    }
    if (p.round > 0) detail += fmt::format("  (fix #{})", p.round);
    m_line1->setString(step.c_str());
    m_line2->setString(detail.c_str());
    double frac = (p.phase == pf::GenPhase::Verify ? p.percent : p.bestPercent) / 100.0;
    frac = std::clamp(frac, 0.0, 1.0);
    m_bar->setContentSize({std::max(1.f, static_cast<float>(frac) * m_barWidth), 7.f});
}

void Job::update(float) {
    if (m_done) return;
    if (!PlayLayer::get()) {
        finish(true, true);
        return;
    }
    auto start = std::chrono::steady_clock::now();
    double budgetMs = static_cast<double>(std::clamp<int64_t>(cfg::integer("gen-budget-ms"), 1, 200));
    auto shouldYield = [&]() {
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return ms >= budgetMs;
    };
    bool done = m_gen->advance(shouldYield);
    refreshOverlay();
    if (done) finish(false, false);  // keep this the last statement: finish() may destroy us
}

void Job::onExit() {
    CCNode::onExit();
    // The scene is going away (level closed): clean up without touching the hierarchy.
    if (!m_done) finish(true, true);
}

void Job::cancel(bool quiet) {
    if (!m_done) finish(true, quiet);
}

void Job::muteAudio() {
    auto* audio = FMODAudioEngine::sharedEngine();
    if (!audio || m_muted) return;
    m_music = audio->m_musicVolume;
    m_sfx = audio->m_sfxVolume;
    audio->setBackgroundMusicVolume(0.f);
    audio->setEffectsVolume(0.f);
    m_muted = true;
}

void Job::restoreAudio() {
    if (!m_muted) return;
    m_muted = false;
    auto* audio = FMODAudioEngine::sharedEngine();
    if (!audio) return;
    audio->setBackgroundMusicVolume(m_music);
    audio->setEffectsVolume(m_sfx);
}

void Job::writeDebugFiles() {
    Engine& eng = Engine::get();
    std::string level = files::sanitize(Engine::levelName());
    if (level.empty()) level = "level";
    std::string base = level + "_" + std::to_string(Engine::levelId()) + "_" + files::timestamp() +
                       (m_req.verifyOnly ? "_verify" : "_generate");
    asp::fs::Path dir = files::debugDir();
    (void)files::writeText(dir / (base + "_summary.csv"), m_gen->summaryCsv());
    (void)files::writeText(dir / (base + "_trace.csv"), pf::traceToCsv(m_gen->trace()));
    (void)files::writeText(dir / (base + "_nodes.csv"), pf::nodesToCsv(m_gen->debugNodes()));
    (void)files::writeText(dir / (base + "_layers.csv"), pf::layersToCsv(m_gen->layerStats()));
    std::string log = std::string("[mod] Auto Pathfinder ") + kBuild + "\n";
    for (auto const& line : m_gen->log()) log += line + "\n";
    for (auto const& note : m_sim->notes()) log += "[simulator] " + note + "\n";
    for (auto const& note : m_bridge->notes()) log += "[bridge] " + note + "\n";
    log += fmt::format("[simulator] restores checked: {}, of which the player was not back: {}, restore method in use: {}\n",
                       m_sim->restoreChecks(), m_sim->restoreMisses(), m_bridge->restoreMethodName(m_sim->restoreMethod()));
    for (auto const& line : eng.diagLines()) log += "[game] " + line + "\n";
    (void)files::writeText(dir / (base + "_log.txt"), log);
    eng.lastDebugBase = base;
}

void Job::finish(bool cancelled, bool quiet) {
    if (m_done) return;
    m_done = true;
    this->retain();  // removing ourselves from the scene must not destroy us half way through
    this->unscheduleUpdate();

    Engine& eng = Engine::get();
    restoreAudio();
    if (!m_gen->finished()) m_gen->cancel();

    bool ok = m_gen->success();
    std::string message = m_gen->message();
    if (message.empty() && m_sim->failed()) message = m_sim->errorMessage();
    if (m_sim->measured()) eng.rememberSlicesPerFrame(m_sim->slicesPerFrame());

    bool keepResult = !m_req.verifyOnly && !cancelled &&
                      (ok || (cfg::flag("gen-keep-partial") && !m_gen->result().empty()));
    if (keepResult) {
        pf::Macro result = m_gen->result();
        eng.stampMacro(result);
        if (eng.jobSeed() != 0) result.seed = eng.jobSeed();
        eng.replaceMacro(std::move(result));
    }
    if (!quiet && cfg::flag("debug-csv")) writeDebugFiles();

    bool replayAfter = ok && !m_req.verifyOnly && !cancelled && cfg::flag("gen-replay-after");
    eng.jobEnded(this);

    if (!quiet) {
        if (cancelled) {
            eng.notify("Cancelled.", false);
        } else if (ok) {
            eng.notify(clip(message, 120));
        } else {
            FLAlertLayer::create("Auto-Pathfinder", message.empty() ? "The job failed." : message, "OK")->show();
        }
        this->removeFromParentAndCleanup(true);
        if (replayAfter) {
            Deferred::run(0.15f, [] { Engine::get().startReplay(); });
        } else {
            Deferred::run(0.15f, [] { Engine::get().restartLevel(); });
        }
    }
    this->release();
}

}  // namespace apf
