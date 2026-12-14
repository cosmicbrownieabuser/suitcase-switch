// Host input on aurora's WPAD (src/cf/input/host_input.cpp): aurora's own Wii Remote and binding profiles,
// with every gamepad a Classic Controller that the adapter turns into a Wii Remote and Nunchuk
// (src/cf/input/classic_adapter.cpp, cf/classic.h). The settings come from the config (src/cf/config) and
// show in the debug UI (src/cf/debug). Main thread only.
#pragma once

namespace suitcase::wpad {

// Sets up aurora's profiles and the cursor (after aurora_initialize); removes the cursor's layer (before
// aurora_shutdown)
void install();
void shutdown();
// Gives each newly connected gamepad its Classic Controller profile. Once a tick, before the Wii Remotes
// are sampled.
void update();

struct PadSettings {
  // Gain on a pad's left stick length, for gates whose diagonals fall short
  float stickGain = 1.f;
  // Radial stick dead zone, [0, 1), for drift: the game has its own per axis (KPAD's clamp)
  float deadZone = 0.1f;
  // Where an analog trigger counts as pressed
  float triggerThreshold = 0.5f;
  // The pointer's speed at full right-stick deflection, in pointer widths per second
  float pointerSpeed = 1.2f;
  // Hide the OS cursor over the game (it draws its own); layers above (the debug UI) still show it
  bool hideCursor = true;
  // What turning a controller does to the pointer, through its gyro: nothing, the pointer for a detached Joy-Con
  // pair (the right one, held as a Wii Remote), or the pointer for any controller that reports motion (a Pro
  // Controller, the console in handheld mode)
  enum class MotionPointer { Off, JoyConPair, AnyController };
  MotionPointer motionPointer = MotionPointer::JoyConPair;
  // The pointer's travel per turn: at 1, turning the controller 40 degrees crosses the screen
  float motionSensitivity = 1.f;
};

void set_pad_settings(const PadSettings& settings);
const PadSettings& pad_settings();

// The pad's left stick, as of the last sample
struct StickReading {
  bool connected = false;
  float rawX = 0, rawY = 0;         // the Classic Controller's stick, Y up
  int nunchukX = 0, nunchukY = 0;   // the Nunchuk counts made of it (before KPAD's clamp), Y up
};

StickReading left_stick_reading();

// The gyro pointer (PadSettings::motionPointer): how far the controller in hand turned since the last call, in
// radians (yaw to the left, pitch up), and whether its right stick was clicked (recenter). False while the gyro
// does not move the pointer: turned off, or no controller of the kind it is set for is reporting motion.
struct MotionTurn {
  float yaw = 0, pitch = 0;
  bool recenter = false;
};
bool take_motion_turn(MotionTurn* turn);

// A finger on the touch screen (handheld Switch) is the Wii Remote's pointer, through aurora's touch events;
// held there, it is also A, from the tick after it touched down, so that the pointer is in place first
bool touch_click();

} // namespace suitcase::wpad
