// suitcase's settings (src/cf/include/cf/config.h). The vars are defined here, where
// <borealis/config_codec.hpp> gives them their JSON encoding; keys are "<group>.<name>".
#include <cf/config.h>
#include <cf/game_config.h>

#include <borealis/config_codec.hpp>
#include <borealis/log.hpp>

#include <suitcase/wpad_host.hpp>

#include <cf/audio.h>
#include <cf/frame.h>
#include <cf/screen.h>

#include <algorithm>
#include <filesystem>
#include <string>

namespace cf {
namespace config {

namespace game {

borealis::config::Var<bool> resettiDisabled{"game.resettiDisabled", false};
borealis::config::Var<bool> skipSplashScreens{"game.skipSplashScreens", true};
borealis::config::Var<float> grassDeteriorationScale{"game.grass.detScale", 1.0f};
borealis::config::Var<float> grassRestorationScale{"game.grass.restScale", 1.0f};
// For testing: a present balloon at the start of every minute in town, while none is out
borealis::config::Var<bool> balloonTest{"game.debug.balloonTest", false};

bool IsResettiDisabled() {
    return resettiDisabled;
}

bool SkipSplashScreens() {
    return skipSplashScreens;
}

float GetGrassDeteriorationScale() {
    return grassDeteriorationScale;
}

float GetGrassRestorationScale() {
    return grassRestorationScale;
}

bool BalloonTest() {
    return balloonTest;
}

void NoteBalloonSent(bool test) {
    constexpr borealis::Log BalloonLog{"cf::balloon"};
    BalloonLog.info("a present balloon was sent{}", test ? " (game.debug.balloonTest)" : "");
}

}

namespace {
constexpr borealis::Log Log{"cf::config"};
} // namespace

namespace graphics {

borealis::config::Var<bool> widescreen{"graphics.widescreen", true};
borealis::config::Var<int> frameRate{"graphics.frameRate", frame::kTickRate, {.min = 0, .max = 1000}};

} // namespace graphics

namespace audio {

borealis::config::Var<float> volume{"audio.volume", 1.f, {.min = 0.f, .max = 1.f}};

} // namespace audio

namespace online {

borealis::config::Var<cf::online::Service> service{"online.service", cf::online::Service::WiiLink};

} // namespace online

namespace debug {

borealis::config::Var<bool> showFps{"debug.showFps", false};

} // namespace debug

namespace input {

borealis::config::Var<float> stickGain{"input.stickGain", 1.f, {.min = 1.f, .max = 2.f}};
borealis::config::Var<float> deadZone{"input.deadZone", 0.1f, {.min = 0.f, .max = 0.5f}};
borealis::config::Var<float> triggerThreshold{"input.triggerThreshold", 0.5f, {.min = 0.1f, .max = 0.9f}};
borealis::config::Var<float> pointerSpeed{"input.pointerSpeed", 1.2f, {.min = 0.2f, .max = 4.f}};
borealis::config::Var<bool> hideCursor{"input.hideCursor", true};
// suitcase::wpad::PadSettings::MotionPointer: 0 off, 1 a detached Joy-Con pair, 2 any controller with motion
borealis::config::Var<int> motionPointer{"input.motionPointer", 1, {.min = 0, .max = 2}};
borealis::config::Var<float> motionSensitivity{"input.motionSensitivity", 1.f, {.min = 0.25f, .max = 4.f}};

namespace {

void ApplyPadSettings() {
    suitcase::wpad::set_pad_settings({
        .stickGain = stickGain,
        .deadZone = deadZone,
        .triggerThreshold = triggerThreshold,
        .pointerSpeed = pointerSpeed,
        .hideCursor = hideCursor,
        .motionPointer = static_cast<suitcase::wpad::PadSettings::MotionPointer>(std::clamp<int>(motionPointer, 0, 2)),
        .motionSensitivity = motionSensitivity,
    });
}

} // namespace

} // namespace input

void Load(const char* userPath) {
    const std::u8string dir(reinterpret_cast<const char8_t*>(userPath));
    const auto status = borealis::config::load({.path = std::filesystem::path(dir) / "config.json"});
    if (!status && status.code != borealis::config::ErrorCode::FileMissing) {
        Log.warn("Could not load the config: {}", status.message);
    }

    // Applied now and on every change, for the vars' lifetime
    for (borealis::config::Var<float>* var :
         {&input::stickGain, &input::deadZone, &input::triggerThreshold, &input::pointerSpeed,
          &input::motionSensitivity}) {
        var->on_change([] { input::ApplyPadSettings(); }).release();
    }
    input::hideCursor.on_change([] { input::ApplyPadSettings(); }).release();
    input::motionPointer.on_change([] { input::ApplyPadSettings(); }).release();
    input::ApplyPadSettings();

    if (game::balloonTest) {
        Log.warn("game.debug.balloonTest is on: a present balloon every minute in town");
    }

    // The game reads it once, at boot: later changes apply at the next start
    screen::SetWidescreen(graphics::widescreen);

    graphics::frameRate.observe([](int rate) { frame::SetFrameRate(rate); }).release();
    audio::volume.observe([](float value) { cf::audio::SetVolume(value); }).release();
    online::service.observe([](cf::online::Service value) { cf::online::SetCurrent(value); }).release();
}

} // namespace config
} // namespace cf
