// Waiting for a new scene's shaders behind the scene change's black screen (src/cf/include/cf/shader_wait.h).
//
// On the Wii a scene change fades to black, loads the next scene and fades it in; when loading keeps the screen
// black for 2 s, d_black_wait shows its waiting icon (the little bus). Loading is quick on the Switch, but the
// new scene's first frames can need pipelines (shaders) Aurora has never made, and until one is made, whatever
// uses it is left out: the scene appeared piece by piece. So the fade-in waits. The new scene runs for a few
// frames behind the black screen, then the game is stopped as the HOME menu stops it (dMain::addStop): it keeps
// drawing, so Aurora makes what the scene needs, but nothing moves on, so no cutscene or dialogue goes ahead
// unseen. Meanwhile the pipeline thread may use every core's spare time, and if the wait reaches 2 s the game
// shows its own waiting icon (drawn by d_sys, which keeps running), as the Wii did while it loaded.
// Other platforms make pipelines fast enough not to need this.
#include <cf/shader_wait.h>

#include <game/game/d_main.hpp>

#include <aurora/gfx.h>
#include <borealis/log_c.h>

#include <chrono>
#include <cstdint>

extern "C" void PADBlockInput(bool block); // aurora's dolphin/pad.h, which clashes with the game's headers

namespace cf {
namespace shaders {

#ifdef __SWITCH__
namespace {

using Clock = std::chrono::steady_clock;

// The new scene runs this many frames behind the black screen before it is stopped: its actors take their places
// and draw
constexpr int kRunFrames = 3;
// Then nothing may be missing for this many frames in a row (the GPU side runs a frame or two behind)
constexpr int kQuietFrames = 5;
// At most this long: a scene that keeps asking for new pipelines is shown anyway. A first launch with no
// pipelines made yet can need a minute for the title screen alone (about half a second each).
constexpr double kMaxSeconds = 120.0;

enum class State { Idle, Running, Stopped, Done };

State sState = State::Idle;
int sFrames = 0;
int sQuiet = 0;
bool sMissed = false;
uint32_t sSkipped = 0;
Clock::time_point sStart;
Clock::time_point sLastAsked;

void finish(const char* why) {
    if (dMain::isStopped(dMain::STOP_REASON_PC_SHADERS)) {
        dMain::removeStop(dMain::STOP_REASON_PC_SHADERS);
    }
    aurora_set_pipeline_boost(false);
    sState = State::Done;
    if (sMissed) {
        const double seconds = std::chrono::duration<double>(Clock::now() - sStart).count();
        borealis_log_printf(BOREALIS_LOG_INFO, "cf::shaders", "the scene waited %.1f s behind the black screen for "
                                                              "new shaders%s", seconds, why);
    }
}

} // namespace

bool HoldFadeIn() {
    const auto now = Clock::now();
    // Not asked on the frames before while it ran (the scene went away, another change started): a new wait
    if (sState == State::Running && now - sLastAsked > std::chrono::milliseconds(250)) {
        sState = State::Idle;
    }
    sLastAsked = now;
    switch (sState) {
    case State::Idle:
        sState = State::Running;
        sFrames = 0;
        sQuiet = 0;
        sMissed = false;
        sSkipped = aurora_skipped_draws();
        sStart = now;
        PADBlockInput(true);
        aurora_set_pipeline_boost(true);
        [[fallthrough]];
    case State::Running:
        if (++sFrames >= kRunFrames) {
            sState = State::Stopped;
            dMain::addStop(dMain::STOP_REASON_PC_SHADERS);
        }
        return true;
    case State::Stopped:
        // Something else let the game run again (the HOME menu closing clears every stop): stop it again
        if (!dMain::isStopped(dMain::STOP_REASON_PC_SHADERS)) {
            dMain::addStop(dMain::STOP_REASON_PC_SHADERS);
        }
        return true;
    case State::Done:
        sState = State::Idle;
        PADBlockInput(false);
        return false;
    }
    return false;
}

void Update() {
    if (sState != State::Stopped) {
        return;
    }
    const uint32_t skipped = aurora_skipped_draws();
    const bool missing = skipped != sSkipped || aurora_pipelines_needed() != 0;
    sSkipped = skipped;
    sMissed = sMissed || missing;
    sQuiet = missing ? 0 : sQuiet + 1;
    if (sQuiet >= kQuietFrames) {
        finish("");
    } else if (std::chrono::duration<double>(Clock::now() - sStart).count() >= kMaxSeconds) {
        finish(" (gave up)");
    }
}
double WaitSeconds() {
    if (sState != State::Running && sState != State::Stopped) {
        return -1.0;
    }
    return std::chrono::duration<double>(Clock::now() - sStart).count();
}
#else
bool HoldFadeIn() {
    return false;
}

void Update() {}

double WaitSeconds() {
    return -1.0;
}
#endif

} // namespace shaders
} // namespace cf
