// Host input on aurora's WPAD: aurora's own Wii Remote on channel 0, driven by its binding profiles.
//
// The keyboard and mouse are a Wii Remote and Nunchuk (aurora's keyboard defaults, plus Classic Controller
// controls so they keep working while a pad is attached). Every gamepad is a Classic Controller: its
// profile drives only Classic Controller controls, which City Folk does not read, so the adapter where the
// game reads its controllers (src/cf/input/classic_adapter.cpp, from EGG::CoreController::beginFrame)
// turns them into a Wii Remote and Nunchuk with suitcase's stick and pointer tuning. Standard pads map by
// the Xbox labels (south A, east B, west X, north Y), on the Switch by Nintendo's (east A, south B, north X,
// west Y); GameCube controllers by their own labels. A controller's
// gyro can move the pointer as well (take_motion_turn); its accelerometer reaches the game through aurora as
// the Wii Remote's, for shakes.
#include <suitcase/wpad_host.hpp>

#include <aurora/input.hpp>
#include <aurora/pad.hpp>
#include <aurora/wpad.hpp>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <unordered_set>
#include <vector>

namespace suitcase::wpad {
namespace {

namespace input = aurora::input;
namespace pad = aurora::pad;
using aurora::binding::Binding;
using aurora::binding::ControlId;
using aurora::binding::PhysicalInput;

PadSettings settings;
input::LayerId layer = input::kInvalidLayerId;
// The touch screen: the finger on it, and the tick from which it counts as A (touch_click)
uint64_t tick = 0;
bool touching = false;
input::PointerId touchFinger = 0;
uint64_t touchClickTick = 0;

void track_touch(const input::InputEvent& event) {
  if (event.source.id != input::touch_source().id) {
    return;
  }
  if (event.payload.is<input::InputEvent::Cancelled>()) {
    touching = false;
    return;
  }
  const auto* pointer = event.payload.get_if<input::InputEvent::PointerChanged>();
  if (pointer == nullptr) {
    return;
  }
  using Phase = input::InputEvent::PointerChanged::Phase;
  if (pointer->phase == Phase::Down && !touching) {
    touching = true;
    touchFinger = pointer->pointer;
    // update() makes this tick + 1 before the game reads the remotes: A starts the tick after that
    touchClickTick = tick + 2;
  } else if ((pointer->phase == Phase::Up || pointer->phase == Phase::Cancel) && pointer->pointer == touchFinger) {
    touching = false;
  }
}
// The gyro pointer: the controller in hand's turn, summed until the adapter takes it (take_motion_turn). Its
// gyro is SDL's GYRO (the right Joy-Con of a detached pair, a Pro Controller, the console in handheld mode); a pair
// also sends its left Joy-Con's readings (ACCEL_L, GYRO_L), which is how a pair is told apart.
struct Motion {
  input::SourceId source = 0;  // the controller the turn is from
  uint64_t gyroNs = 0;         // the last gyro reading's own clock; 0 before one
  uint64_t gyroSeen = 0;       // when the last gyro reading came, and the last from a pair's left Joy-Con
  uint64_t pairSeen = 0;
  float yaw = 0, pitch = 0;
  bool recenter = false;
};
Motion motion;
// Readings older than this do not count as the controller reporting motion
constexpr uint64_t kMotionFreshNs = 500'000'000;
// Slower than this (radians per second) a controller counts as still: a hand's tremor and the gyro's own noise
constexpr float kStillRadPerSec = 0.02f;
// The controllers whose gyro was turned on for the pointer
std::unordered_set<input::SourceId> motionEnabled;

void track_motion(const input::InputEvent& event) {
  if (event.source.kind != input::InputSource::Kind::Controller) {
    return;
  }
  if (event.payload.is<input::InputEvent::Cancelled>()) {
    if (event.source.id == motion.source) {
      motion = {};
    }
    return;
  }
  // The right stick's click recenters the pointer (the Classic Controller has no such button, so it is free)
  if (const auto* button = event.payload.get_if<input::InputEvent::ButtonChanged>()) {
    if (button->button == SDL_GAMEPAD_BUTTON_RIGHT_STICK && button->pressed) {
      motion.recenter = true;
    }
    return;
  }
  const auto* sensor = event.payload.get_if<input::InputEvent::SensorChanged>();
  if (sensor == nullptr) {
    return;
  }
  if (sensor->sensor == input::SensorKind::AccelLeft || sensor->sensor == input::SensorKind::GyroLeft) {
    motion.pairSeen = event.timestampNs;
    return;
  }
  if (sensor->sensor != input::SensorKind::Gyro) {
    return;
  }
  if (event.source.id != motion.source) {
    motion = {.source = event.source.id};
  }
  motion.gyroSeen = event.timestampNs;
  // SDL's gyro: radians per second, X right (pitch, nose up positive), Y up (yaw, to the left positive)
  const uint64_t at = sensor->sensorTimestampNs != 0 ? sensor->sensorTimestampNs : event.timestampNs;
  if (motion.gyroNs != 0 && at > motion.gyroNs) {
    const float seconds = static_cast<float>(std::min<uint64_t>(at - motion.gyroNs, 50'000'000)) / 1e9f;
    const float pitchRate = sensor->values[0];
    const float yawRate = sensor->values[1];
    if (std::isfinite(pitchRate) && std::isfinite(yawRate) && std::hypot(pitchRate, yawRate) >= kStillRadPerSec) {
      motion.yaw += yawRate * seconds;
      motion.pitch += pitchRate * seconds;
    }
  }
  motion.gyroNs = at;
}

// The pads whose profile was set up this run
std::unordered_set<input::SourceId> configured;

Binding key(ControlId target, SDL_Scancode scancode, float scale = 1.f) {
  return {.input = {.control = PhysicalInput::Key{scancode}}, .target = target, .scale = scale};
}

Binding button(ControlId target, SDL_GamepadButton gamepadButton) {
  return {.input = {.control = PhysicalInput::GamepadButton{gamepadButton}}, .target = target};
}

Binding axis(ControlId target, SDL_GamepadAxis gamepadAxis) {
  return {.input = {.control = PhysicalInput::GamepadAxis{gamepadAxis}}, .target = target};
}

enum class PadKind { Standard, GameCube, SwitchGameCube };

// From SDL's type and IDs, as aurora's gamepad defaults tell them apart
PadKind pad_kind(input::SourceId source) {
  const SDL_JoystickID joystick = input::gamepad_for_source(source);
  if (joystick != 0) {
    const SDL_GamepadType type = SDL_GetGamepadTypeForID(joystick);
    const Uint16 vendor = SDL_GetGamepadVendorForID(joystick);
    const Uint16 product = SDL_GetGamepadProductForID(joystick);
    if (type == SDL_GAMEPAD_TYPE_GAMECUBE || (vendor == 0x057E && product == 0x0337)) {
      return PadKind::GameCube;
    }
    if (type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO && product == 0x2073) {
      return PadKind::SwitchGameCube;
    }
  }
  return PadKind::Standard;
}

// A pad's profile: a Classic Controller, with only Classic Controller controls (the adapter makes the Wii
// Remote and Nunchuk), and suitcase's dead zones (the adapter's, radial) and trigger point
void configure(input::SourceId source) {
  const auto target = pad::ProfileTarget::controller(source);
  const pad::Profile* profile = pad::profile(target);
  pad::ProfileSettings profileSettings = profile != nullptr ? profile->settings : pad::ProfileSettings{};
  profileSettings.wpadExtension = 2; // WPAD_DEV_CLASSIC
  profileSettings.useDeadzones = false;
  profileSettings.emulateTriggers = true;
  profileSettings.leftTriggerThreshold = settings.triggerThreshold;
  profileSettings.rightTriggerThreshold = settings.triggerThreshold;
  pad::set_settings(target, profileSettings);

  const auto& c = aurora::wpad::controls();
  for (const ControlId control : {c.a, c.b, c.one, c.two, c.plus, c.minus, c.home, c.up, c.down, c.left, c.right,
                                  c.irX, c.irY, c.recenter, c.shake, c.fs.c, c.fs.z, c.fs.stickX, c.fs.stickY,
                                  c.fs.shake}) {
    pad::set_binding(target, control, {});
  }

  const auto& cl = c.cl;
  switch (pad_kind(source)) {
  case PadKind::GameCube:
    // SDL's GameCube buttons: A south, B west, X east, Y north, Z the right shoulder, and L and R's
    // digital clicks MISC3 and MISC4 (their analog travel is the triggers). Z is ZL (a photo); there is no ZR.
    pad::set_binding(target, cl.a, {button(cl.a, SDL_GAMEPAD_BUTTON_SOUTH)});
    pad::set_binding(target, cl.b, {button(cl.b, SDL_GAMEPAD_BUTTON_WEST)});
    pad::set_binding(target, cl.x, {button(cl.x, SDL_GAMEPAD_BUTTON_EAST)});
    pad::set_binding(target, cl.y, {button(cl.y, SDL_GAMEPAD_BUTTON_NORTH)});
    pad::set_binding(target, cl.zl, {button(cl.zl, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)});
    pad::set_binding(target, cl.zr, {});
    pad::set_binding(target, cl.l,
                     {axis(cl.l, SDL_GAMEPAD_AXIS_LEFT_TRIGGER), button(cl.l, SDL_GAMEPAD_BUTTON_MISC3)});
    pad::set_binding(target, cl.r,
                     {axis(cl.r, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER), button(cl.r, SDL_GAMEPAD_BUTTON_MISC4)});
    break;
  case PadKind::SwitchGameCube:
    // The Nintendo Switch Online GameCube controller (a Switch Pro type to SDL): L and R are the
    // shoulders, Z is Back (ZL, a photo)
    pad::set_binding(target, cl.a, {button(cl.a, SDL_GAMEPAD_BUTTON_SOUTH)});
    pad::set_binding(target, cl.b, {button(cl.b, SDL_GAMEPAD_BUTTON_WEST)});
    pad::set_binding(target, cl.x, {button(cl.x, SDL_GAMEPAD_BUTTON_EAST)});
    pad::set_binding(target, cl.y, {button(cl.y, SDL_GAMEPAD_BUTTON_NORTH)});
    pad::set_binding(target, cl.zl, {button(cl.zl, SDL_GAMEPAD_BUTTON_BACK)});
    pad::set_binding(target, cl.zr, {});
    pad::set_binding(target, cl.minus, {});
    pad::set_binding(target, cl.l, {button(cl.l, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)});
    pad::set_binding(target, cl.r, {button(cl.r, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)});
    break;
  case PadKind::Standard:
    break;
  }
}

} // namespace

void install() {
  if (layer != input::kInvalidLayerId) {
    return;
  }

  // The game draws its own cursor. aurora asks the layers from the top: over the debug UI (which takes
  // the mouse) the cursor shows.
  layer = input::register_layer({
      .label = "suitcase.cursor",
      .priority = input::kGameLayerPriority,
      .onEvent =
          [](const input::InputEvent& event, void*) {
            track_touch(event);
            track_motion(event);
            return input::EventResult::Pass;
          },
      .pointerMode = [](void*) { return settings.hideCursor ? input::PointerMode::Hidden : input::PointerMode::None; },
  });

  const auto& c = aurora::wpad::controls();
  const auto& cl = c.cl;
#if defined(__SWITCH__)
  // On a Switch the face buttons go by their labels, which sit where the Classic Controller's do: A east,
  // B south, X north, Y west
  pad::set_default_controller_bindings({
      button(cl.a, SDL_GAMEPAD_BUTTON_EAST),
      button(cl.b, SDL_GAMEPAD_BUTTON_SOUTH),
      button(cl.x, SDL_GAMEPAD_BUTTON_NORTH),
      button(cl.y, SDL_GAMEPAD_BUTTON_WEST),
  });
#else
  // Standard pads by the Xbox labels, as before (aurora's defaults go by Nintendo's: east A, south B)
  pad::set_default_controller_bindings({
      button(cl.a, SDL_GAMEPAD_BUTTON_SOUTH),
      button(cl.b, SDL_GAMEPAD_BUTTON_EAST),
      button(cl.x, SDL_GAMEPAD_BUTTON_WEST),
      button(cl.y, SDL_GAMEPAD_BUTTON_NORTH),
  });
#endif
  // With a pad (a Classic Controller) on port 0 the Nunchuk's controls are not read: the keyboard's
  // stick and Z also drive the Classic Controller's left stick and ZR, as the adapter maps them. (Its C
  // has no Classic Controller button: ZL is a photo.)
  pad::set_default_keyboard_bindings(0, {
                                            key(cl.leftX, SDL_SCANCODE_D, 1.f),
                                            key(cl.leftX, SDL_SCANCODE_A, -1.f),
                                            key(cl.leftY, SDL_SCANCODE_W, 1.f),
                                            key(cl.leftY, SDL_SCANCODE_S, -1.f),
                                            key(cl.zr, SDL_SCANCODE_SPACE),
                                        });
}

void shutdown() {
  if (layer != input::kInvalidLayerId) {
    input::unregister_layer(layer);
  }
  layer = input::kInvalidLayerId;
  configured.clear();
  motionEnabled.clear();
  motion = {};
}

void update() {
  ++tick;
  const bool wantMotion = settings.motionPointer != PadSettings::MotionPointer::Off;
  for (const input::InputSource& source : input::sources()) {
    if (source.kind != input::InputSource::Kind::Controller) {
      continue;
    }
    if (!configured.contains(source.id)) {
      configured.insert(source.id);
      configure(source.id);
    }
    // The gyro for the pointer, and the left Joy-Con's accelerometer, whose readings tell a pair apart (aurora
    // turns that one on too, as the Nunchuk's)
    if (wantMotion && !motionEnabled.contains(source.id) && input::has_sensor(source.id, input::SensorKind::Gyro)) {
      input::set_sensor_enabled(source.id, input::SensorKind::Gyro, true);
      if (input::has_sensor(source.id, input::SensorKind::AccelLeft)) {
        input::set_sensor_enabled(source.id, input::SensorKind::AccelLeft, true);
      }
      motionEnabled.insert(source.id);
    } else if (!wantMotion && motionEnabled.contains(source.id)) {
      input::set_sensor_enabled(source.id, input::SensorKind::Gyro, false);
      motionEnabled.erase(source.id);
    }
  }
}

void set_pad_settings(const PadSettings& value) {
  const bool reconfigure = value.triggerThreshold != settings.triggerThreshold;
  settings = value;
  settings.deadZone = std::clamp(value.deadZone, 0.f, 0.95f);
  if (reconfigure) {
    configured.clear();
  }
}

const PadSettings& pad_settings() { return settings; }

bool touch_click() { return touching && tick >= touchClickTick; }

bool take_motion_turn(MotionTurn* turn) {
  *turn = {.yaw = motion.yaw, .pitch = motion.pitch, .recenter = motion.recenter};
  motion.yaw = motion.pitch = 0;
  motion.recenter = false;

  const uint64_t now = SDL_GetTicksNS();
  auto fresh = [now](uint64_t seen) { return seen != 0 && seen <= now && now - seen < kMotionFreshNs; };
  switch (settings.motionPointer) {
  case PadSettings::MotionPointer::Off:
    return false;
  case PadSettings::MotionPointer::JoyConPair:
    return fresh(motion.gyroSeen) && fresh(motion.pairSeen);
  case PadSettings::MotionPointer::AnyController:
    return fresh(motion.gyroSeen);
  }
  return false;
}

} // namespace suitcase::wpad
