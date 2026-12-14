// Waiting for a new scene's shaders behind the scene change's black screen (src/cf/include/cf/shader_wait.h).
//
// On the Wii a scene change fades to black, loads the next scene and fades it in; when loading keeps the screen
// black for 2 s, d_black_wait shows its waiting icon (the little bus). Loading is quick on the Switch, but the
// new scene's first frames can need pipelines (shaders) Aurora has never made, and until one is made, whatever
// uses it is left out: the scene appeared piece by piece. So the fade-in waits: the new scene runs and draws
// behind the black screen, Aurora makes what it asks for, and if that takes 2 s the game shows its own waiting
// icon, as the Wii did while it loaded. The input is held back meanwhile, so the player cannot walk off unseen.
// Other platforms make pipelines fast enough not to need this.
#include <cf/shader_wait.h>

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

// The new scene draws at least this many frames behind the black screen, so that it has asked for its pipelines
constexpr int kMinFrames = 3;
// and then nothing may be missing for this many frames in a row (the GPU side runs a frame or two behind)
constexpr int kQuietFrames = 5;
// At most this long: a scene that keeps asking for new pipelines is shown anyway
constexpr double kMaxSeconds = 30.0;

bool sHolding = false;
int sFrames = 0;
int sQuiet = 0;
uint32_t sSkipped = 0;
Clock::time_point sStart;
Clock::time_point sLastAsked;

} // namespace

bool HoldFadeIn() {
    const auto now = Clock::now();
    // Not asked on the frames before (the scene went away, another change started): a new wait
    if (sHolding && now - sLastAsked > std::chrono::milliseconds(250)) {
        sHolding = false;
    }
    sLastAsked = now;
    if (!sHolding) {
        sHolding = true;
        sFrames = 0;
        sQuiet = 0;
        sSkipped = aurora_skipped_draws();
        sStart = now;
        PADBlockInput(true);
    }
    ++sFrames;
    const uint32_t skipped = aurora_skipped_draws();
    const bool missing = skipped != sSkipped || aurora_pipelines_needed() != 0;
    sSkipped = skipped;
    sQuiet = missing ? 0 : sQuiet + 1;
    const double seconds = std::chrono::duration<double>(now - sStart).count();
    if ((sFrames < kMinFrames || sQuiet < kQuietFrames) && seconds < kMaxSeconds) {
        return true;
    }

    sHolding = false;
    PADBlockInput(false);
    if (sFrames > kMinFrames + kQuietFrames) {
        borealis_log_printf(BOREALIS_LOG_INFO, "cf::shaders", "the scene waited %.1f s behind the black screen for "
                                                              "new shaders", seconds);
    }
    return false;
}
#else
bool HoldFadeIn() {
    return false;
}
#endif

} // namespace shaders
} // namespace cf
