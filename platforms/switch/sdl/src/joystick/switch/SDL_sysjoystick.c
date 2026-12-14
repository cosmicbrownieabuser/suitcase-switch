/*
  aleks2: SDL3 joystick driver for Horizon, written for this port.

  The console's controllers all feed libnx's "default" pad, which merges handheld
  mode, a Pro Controller, a Joy-Con pair and a single Joy-Con held sideways into
  one player-one pad. The game reads player one and nothing else, so SDL gets one
  joystick, always present, and the question of which hardware is behind it
  stays with the system.

  Motion goes through SDL's joystick sensors (NXMotion* below), and rumble
  through libnx's vibration devices (NXRumble* below).

  Licensed like the rest of SDL (zlib).
*/
#include "SDL_internal.h"

#ifdef SDL_JOYSTICK_SWITCH

#include <switch.h>

#include "../SDL_sysjoystick.h"

// How many controllers Horizon may keep connected while this program runs. It is
// not how many players there are: the system refuses a pad beyond the number
// declared before the program ever sees it, so with one declared, a Joy-Con will
// not turn on while a Pro Controller is paired. The game still reads only the
// merged player-one pad.
#define NX_CONNECTABLE_PADS 4

#define NX_DEVICE_NAME "Nintendo Switch Controller"

// Joystick buttons, in the order SDL numbers them. The gamepad mapping below
// refers to these by index.
static const u64 k_buttons[] = {
    HidNpadButton_A,     HidNpadButton_B,     HidNpadButton_X,      HidNpadButton_Y,
    HidNpadButton_L,     HidNpadButton_R,     HidNpadButton_ZL,     HidNpadButton_ZR,
    HidNpadButton_Minus, HidNpadButton_Plus,  HidNpadButton_StickL, HidNpadButton_StickR,
    HidNpadButton_Up,    HidNpadButton_Down,  HidNpadButton_Left,   HidNpadButton_Right,
};

enum
{
    kButtonCount = SDL_arraysize(k_buttons),
    kAxisCount = 4,
};

// How the gamepad layer reads the joystick: the same layout SDL gives a Pro
// Controller on a PC, so a mod reads this pad the way it reads one there. SDL's
// face buttons are positional (SOUTH is the bottom one, Switch B; EAST the right
// one, Switch A), L/R are the shoulders and ZL/ZR the triggers. "type:switchpro"
// makes SDL label the face buttons as printed (SDL_GetGamepadButtonLabel). The
// game's own defaults for this layout are in Aurora (lib/dolphin/pad/pad.cpp,
// g_defaultButtonsSwitchConsole). Until v1.1-beta.3, a was Switch A and L/R were
// the triggers; Aurora moves mappings saved then onto this layout.
static const char k_mapping[] =
    "type:switchpro,a:b1,b:b0,x:b3,y:b2,leftshoulder:b4,rightshoulder:b5,lefttrigger:b6,righttrigger:b7,"
    "back:b8,start:b9,leftstick:b10,rightstick:b11,dpup:b12,dpdown:b13,dpleft:b14,dpright:b15,"
    "leftx:a0,lefty:a1,rightx:a2,righty:a3,";

// Motion: libnx's six-axis sensors, sent as SDL's. ACCEL and GYRO are the
// controller in hand: a Pro Controller, the console's attached Joy-Cons in
// handheld mode, or the right Joy-Con of a detached pair (the one held as a Wii
// Remote). ACCEL_L and GYRO_L are the left Joy-Con of a detached pair, and only
// a pair sends them. A single Joy-Con held sideways has no motion here.
//
// Units and axes: libnx gives g and revolutions per second in Nintendo's frame
// (X right, Y forward, Z up, and acceleration as the pull of gravity: a
// controller lying flat reads Z -1). SDL wants m/s^2 and radians per second with
// X right, Y up and Z toward the player, and acceleration pointing away from the
// ground (lying flat: Y +9.8). This is the frame SDL's HIDAPI Switch driver
// gives the same controllers.
enum
{
    kMotionHandheld,
    kMotionFullKey,
    kMotionDualLeft,
    kMotionDualRight,  // right after Left: one call gets the pair's two handles
    kMotionHandles,
};

#define NX_MOTION_STATES 16
#define NX_STANDARD_GRAVITY 9.80665f
#define NX_TWO_PI 6.28318530717958647692f

typedef struct
{
    HidSixAxisSensorHandle handle;
    bool valid;         // libnx gave the handle
    bool started;       // hidStartSixAxisSensor took it
    u32 retry;          // updates to wait before trying to start it again
    u64 last_sample;    // sampling_number of the newest state sent; 0 before any
    Uint64 clock_ns;    // the sensor's own clock, advanced by each state's delta_time
} NXMotion;

// Rumble: each style the player-one pad can have has two vibration devices (the
// two Joy-Cons, or a Pro Controller's two motors). SDL's low and high
// frequency intensities drive the low and high bands of both, at the
// frequencies Nintendo's own defaults use; the controller in hand gets them and
// the others are stopped, so a controller put down does not keep buzzing.
enum
{
    kRumbleHandheld,
    kRumbleFullKey,
    kRumbleJoyDual,
    kRumbleStyles,
};

#define NX_RUMBLE_FREQ_LOW 160.0f
#define NX_RUMBLE_FREQ_HIGH 320.0f
// Full strength on HD rumble is harsh; a Wii Remote's motor was a buzz
#define NX_RUMBLE_MAX_AMP 0.8f

static struct
{
    PadState pad;
    u64 held;  // buttons seen at the previous update
    bool rumble_ready;  // the vibration devices were set up
    bool rumble_valid[kRumbleStyles];
    HidVibrationDeviceHandle rumble_handles[kRumbleStyles][2];
    bool motion_wanted;   // SDL has a sensor enabled
    bool motion_started;  // the six-axis sensors are running
    NXMotion motion[kMotionHandles];
} g_nx;

static bool NXJoystickInit(void)
{
    padConfigureInput(NX_CONNECTABLE_PADS, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_nx.pad);
    g_nx.held = 0;

    // Before the pad is announced, so it opens with this mapping. Should SDL
    // refuse it, NXJoystickGetGamepadMapping gives the same layout (without the
    // type, so the labels would be SDL's generic ones).
    char guid[33];
    char mapping[sizeof(k_mapping) + 128];
    SDL_GUIDToString(SDL_CreateJoystickGUIDForName(NX_DEVICE_NAME), guid, sizeof(guid));
    (void)SDL_snprintf(mapping, sizeof(mapping), "%s,%s,%s", guid, NX_DEVICE_NAME, k_mapping);
    if (SDL_AddGamepadMapping(mapping) < 0) {
        SDL_LogWarn(SDL_LOG_CATEGORY_INPUT, "Switch joystick: gamepad mapping refused: %s", SDL_GetError());
    }

    SDL_PrivateJoystickAdded(1);
    return true;
}

static int NXJoystickGetCount(void)
{
    return 1;
}

static void NXJoystickDetect(void)
{
}

static bool NXJoystickIsDevicePresent(Uint16 vendor_id, Uint16 product_id, Uint16 version, const char *name)
{
    return false;  // no other driver's device is ours
}

static const char *NXJoystickGetDeviceName(int index)
{
    return NX_DEVICE_NAME;
}

static const char *NXJoystickGetDevicePath(int index)
{
    return NULL;
}

static int NXJoystickGetDeviceSteamVirtualGamepadSlot(int index)
{
    return -1;
}

static int NXJoystickGetDevicePlayerIndex(int index)
{
    return -1;
}

static void NXJoystickSetDevicePlayerIndex(int index, int player)
{
}

static SDL_GUID NXJoystickGetDeviceGUID(int index)
{
    return SDL_CreateJoystickGUIDForName(NXJoystickGetDeviceName(index));
}

static SDL_JoystickID NXJoystickGetDeviceInstanceID(int index)
{
    return (SDL_JoystickID)index + 1;
}

static bool NXJoystickOpen(SDL_Joystick *joystick, int index)
{
    joystick->nbuttons = kButtonCount;
    joystick->naxes = kAxisCount;
    joystick->nhats = 0;
    // Joy-Cons and the Pro Controller sample motion at about 200 Hz
    SDL_PrivateJoystickAddSensor(joystick, SDL_SENSOR_GYRO, 200.0f);
    SDL_PrivateJoystickAddSensor(joystick, SDL_SENSOR_ACCEL, 200.0f);
    SDL_PrivateJoystickAddSensor(joystick, SDL_SENSOR_GYRO_L, 200.0f);
    SDL_PrivateJoystickAddSensor(joystick, SDL_SENSOR_ACCEL_L, 200.0f);
    SDL_SetBooleanProperty(SDL_GetJoystickProperties(joystick), SDL_PROP_JOYSTICK_CAP_RUMBLE_BOOLEAN, true);
    return true;
}

static bool NXJoystickRumbleTriggers(SDL_Joystick *joystick, Uint16 left, Uint16 right)
{
    return SDL_Unsupported();
}

static bool NXJoystickSetLED(SDL_Joystick *joystick, Uint8 red, Uint8 green, Uint8 blue)
{
    return SDL_Unsupported();
}

static bool NXJoystickSendEffect(SDL_Joystick *joystick, const void *data, int size)
{
    return SDL_Unsupported();
}

static void NXRumbleSetup(void)
{
    if (g_nx.rumble_ready) {
        return;
    }
    g_nx.rumble_ready = true;
    g_nx.rumble_valid[kRumbleHandheld] = R_SUCCEEDED(hidInitializeVibrationDevices(
        g_nx.rumble_handles[kRumbleHandheld], 2, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld));
    g_nx.rumble_valid[kRumbleFullKey] = R_SUCCEEDED(hidInitializeVibrationDevices(
        g_nx.rumble_handles[kRumbleFullKey], 2, HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey));
    g_nx.rumble_valid[kRumbleJoyDual] = R_SUCCEEDED(hidInitializeVibrationDevices(
        g_nx.rumble_handles[kRumbleJoyDual], 2, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual));
}

// The style of the controller in hand, as the motion code picks it; -1 for none
static int NXRumbleStyle(void)
{
    if (padIsNpadActive(&g_nx.pad, HidNpadIdType_No1)) {
        const u32 styles = hidGetNpadStyleSet(HidNpadIdType_No1);
        if (styles & HidNpadStyleTag_NpadFullKey) {
            return kRumbleFullKey;
        }
        if (styles & HidNpadStyleTag_NpadJoyDual) {
            return kRumbleJoyDual;
        }
        return -1;
    }
    return padIsHandheld(&g_nx.pad) ? kRumbleHandheld : -1;
}

static bool NXJoystickRumble(SDL_Joystick *joystick, Uint16 low, Uint16 high)
{
    NXRumbleSetup();
    // The console's "Controller Vibration" setting: off means none
    bool permitted = true;
    if (R_SUCCEEDED(hidIsVibrationPermitted(&permitted)) && !permitted) {
        low = high = 0;
    }

    const HidVibrationValue stop = {0.0f, NX_RUMBLE_FREQ_LOW, 0.0f, NX_RUMBLE_FREQ_HIGH};
    HidVibrationValue on = stop;
    on.amp_low = NX_RUMBLE_MAX_AMP * (float)low / 65535.0f;
    on.amp_high = NX_RUMBLE_MAX_AMP * (float)high / 65535.0f;

    const int active = NXRumbleStyle();
    bool sent = false;
    for (int i = 0; i < kRumbleStyles; ++i) {
        if (!g_nx.rumble_valid[i]) {
            continue;
        }
        const HidVibrationValue *value = i == active ? &on : &stop;
        const HidVibrationValue values[2] = {*value, *value};
        if (R_SUCCEEDED(hidSendVibrationValues(g_nx.rumble_handles[i], values, 2)) && i == active) {
            sent = true;
        }
    }
    return sent || (low == 0 && high == 0) ? true : SDL_Unsupported();
}

// Started and stopped from the update, where the pad has been read
static bool NXJoystickSetSensorsEnabled(SDL_Joystick *joystick, bool enabled)
{
    g_nx.motion_wanted = enabled;
    return true;
}

// Every handle the player-one pad can have: which one is in use can change at
// any time, when the Joy-Cons come off the console or a Pro Controller turns on.
// Each is started the first time it is used (NXMotionSend), and tried again a
// second later if that failed.
static void NXMotionStart(void)
{
    HidSixAxisSensorHandle handles[2];
    SDL_zeroa(g_nx.motion);
    if (R_SUCCEEDED(hidGetSixAxisSensorHandles(handles, 1, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld))) {
        g_nx.motion[kMotionHandheld].handle = handles[0];
        g_nx.motion[kMotionHandheld].valid = true;
    }
    if (R_SUCCEEDED(hidGetSixAxisSensorHandles(handles, 1, HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey))) {
        g_nx.motion[kMotionFullKey].handle = handles[0];
        g_nx.motion[kMotionFullKey].valid = true;
    }
    if (R_SUCCEEDED(hidGetSixAxisSensorHandles(handles, 2, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual))) {
        g_nx.motion[kMotionDualLeft].handle = handles[0];
        g_nx.motion[kMotionDualLeft].valid = true;
        g_nx.motion[kMotionDualRight].handle = handles[1];
        g_nx.motion[kMotionDualRight].valid = true;
    }
    g_nx.motion_started = true;
}

static void NXMotionStop(void)
{
    for (int i = 0; i < kMotionHandles; ++i) {
        if (g_nx.motion[i].started) {
            hidStopSixAxisSensor(g_nx.motion[i].handle);
        }
    }
    SDL_zeroa(g_nx.motion);
    g_nx.motion_started = false;
}

// The states this sensor took since the last update, oldest first, as SDL's
static void NXMotionSend(SDL_Joystick *joystick, NXMotion *motion, SDL_SensorType accelType,
                         SDL_SensorType gyroType, Uint64 now)
{
    if (!motion->valid) {
        return;
    }
    if (!motion->started) {
        if (motion->retry > 0) {
            --motion->retry;
            return;
        }
        if (R_FAILED(hidStartSixAxisSensor(motion->handle))) {
            motion->retry = 60;
            return;
        }
        motion->started = true;
    }

    HidSixAxisSensorState states[NX_MOTION_STATES];
    const size_t count = hidGetSixAxisSensorStates(motion->handle, states, NX_MOTION_STATES);
    if (count == 0) {
        return;
    }

    // By sampling number, whatever order libnx keeps them in
    for (size_t i = 1; i < count; ++i) {
        const HidSixAxisSensorState state = states[i];
        size_t j = i;
        for (; j > 0 && states[j - 1].sampling_number > state.sampling_number; --j) {
            states[j] = states[j - 1];
        }
        states[j] = state;
    }

    // A controller that reconnected counts from the start again
    if (states[count - 1].sampling_number < motion->last_sample) {
        motion->last_sample = 0;
    }
    // At the start, only the newest: the older ones are from before anyone asked
    const size_t first = motion->last_sample == 0 ? count - 1 : 0;
    for (size_t i = first; i < count; ++i) {
        const HidSixAxisSensorState *state = &states[i];
        if ((state->attributes & HidSixAxisSensorAttribute_IsConnected) == 0 ||
            (motion->last_sample != 0 && state->sampling_number <= motion->last_sample)) {
            continue;
        }
        if (motion->last_sample == 0) {
            motion->clock_ns = now;
        } else {
            Uint64 step = state->delta_time;
            if (step < SDL_NS_PER_MS || step > 50 * SDL_NS_PER_MS) {
                step = 5 * SDL_NS_PER_MS;
            }
            motion->clock_ns += step;
        }
        motion->last_sample = state->sampling_number;

        const float accel[3] = {
            -state->acceleration.x * NX_STANDARD_GRAVITY,
            -state->acceleration.z * NX_STANDARD_GRAVITY,
            state->acceleration.y * NX_STANDARD_GRAVITY,
        };
        const float gyro[3] = {
            state->angular_velocity.x * NX_TWO_PI,
            state->angular_velocity.z * NX_TWO_PI,
            -state->angular_velocity.y * NX_TWO_PI,
        };
        SDL_SendJoystickSensor(now, joystick, accelType, motion->clock_ns, accel, 3);
        SDL_SendJoystickSensor(now, joystick, gyroType, motion->clock_ns, gyro, 3);
    }
}

static void NXMotionUpdate(SDL_Joystick *joystick, Uint64 now)
{
    if (g_nx.motion_wanted != g_nx.motion_started) {
        if (g_nx.motion_wanted) {
            NXMotionStart();
        } else {
            NXMotionStop();
        }
    }
    if (!g_nx.motion_started) {
        return;
    }

    // A controller on No1 is the one in hand (the console's own Joy-Cons are Handheld)
    NXMotion *primary = NULL;
    NXMotion *left = NULL;
    if (padIsNpadActive(&g_nx.pad, HidNpadIdType_No1)) {
        const u32 styles = hidGetNpadStyleSet(HidNpadIdType_No1);
        if (styles & HidNpadStyleTag_NpadFullKey) {
            primary = &g_nx.motion[kMotionFullKey];
        } else if (styles & HidNpadStyleTag_NpadJoyDual) {
            primary = &g_nx.motion[kMotionDualRight];
            left = &g_nx.motion[kMotionDualLeft];
        }
    } else if (padIsHandheld(&g_nx.pad)) {
        primary = &g_nx.motion[kMotionHandheld];
    }
    if (primary != NULL) {
        NXMotionSend(joystick, primary, SDL_SENSOR_ACCEL, SDL_SENSOR_GYRO, now);
    }
    if (left != NULL) {
        NXMotionSend(joystick, left, SDL_SENSOR_ACCEL_L, SDL_SENSOR_GYRO_L, now);
    }
}

// libnx reports sticks as signed 16-bit already, but -32768..32767 is not
// symmetric once negated, so Y goes through a clamp.
static Sint16 ToAxis(s32 value, bool invert)
{
    if (invert) {
        value = -value;
    }
    return (Sint16)SDL_clamp(value, SDL_JOYSTICK_AXIS_MIN, SDL_JOYSTICK_AXIS_MAX);
}

static void NXJoystickUpdate(SDL_Joystick *joystick)
{
    const Uint64 now = SDL_GetTicksNS();

    padUpdate(&g_nx.pad);
    const u64 held = padGetButtons(&g_nx.pad);
    const u64 flipped = held ^ g_nx.held;
    g_nx.held = held;

    if (flipped != 0) {
        for (int i = 0; i < kButtonCount; ++i) {
            if ((flipped & k_buttons[i]) != 0) {
                SDL_SendJoystickButton(now, joystick, (Uint8)i, (held & k_buttons[i]) != 0);
            }
        }
    }

    // SDL's Y axes grow downward, libnx's grow upward.
    const HidAnalogStickState left = padGetStickPos(&g_nx.pad, 0);
    const HidAnalogStickState right = padGetStickPos(&g_nx.pad, 1);
    SDL_SendJoystickAxis(now, joystick, 0, ToAxis(left.x, false));
    SDL_SendJoystickAxis(now, joystick, 1, ToAxis(left.y, true));
    SDL_SendJoystickAxis(now, joystick, 2, ToAxis(right.x, false));
    SDL_SendJoystickAxis(now, joystick, 3, ToAxis(right.y, true));

    NXMotionUpdate(joystick, now);
}

static void NXJoystickClose(SDL_Joystick *joystick)
{
    if (g_nx.rumble_ready) {
        NXJoystickRumble(joystick, 0, 0);
    }
    g_nx.motion_wanted = false;
    if (g_nx.motion_started) {
        NXMotionStop();
    }
}

static void NXJoystickQuit(void)
{
}

// The fallback for k_mapping above, in SDL's raw form: the same layout.
static SDL_InputMapping OnButton(Uint8 index)
{
    SDL_InputMapping m;
    SDL_zero(m);
    m.kind = EMappingKind_Button;
    m.target = index;
    return m;
}

static SDL_InputMapping OnAxis(Uint8 index)
{
    SDL_InputMapping m;
    SDL_zero(m);
    m.kind = EMappingKind_Axis;
    m.target = index;
    return m;
}

static bool NXJoystickGetGamepadMapping(int index, SDL_GamepadMapping *out)
{
    SDL_zerop(out);

    // k_buttons indices: A=0 B=1 X=2 Y=3 L=4 R=5 ZL=6 ZR=7 Minus=8 Plus=9
    // StickL=10 StickR=11 Up=12 Down=13 Left=14 Right=15.
    out->a = OnButton(1);
    out->b = OnButton(0);
    out->x = OnButton(3);
    out->y = OnButton(2);
    out->leftshoulder = OnButton(4);
    out->rightshoulder = OnButton(5);
    out->lefttrigger = OnButton(6);
    out->righttrigger = OnButton(7);
    out->back = OnButton(8);
    out->start = OnButton(9);
    out->leftstick = OnButton(10);
    out->rightstick = OnButton(11);
    out->dpup = OnButton(12);
    out->dpdown = OnButton(13);
    out->dpleft = OnButton(14);
    out->dpright = OnButton(15);
    out->leftx = OnAxis(0);
    out->lefty = OnAxis(1);
    out->rightx = OnAxis(2);
    out->righty = OnAxis(3);
    return true;
}

SDL_JoystickDriver SDL_SWITCH_JoystickDriver = {
    .Init = NXJoystickInit,
    .GetCount = NXJoystickGetCount,
    .Detect = NXJoystickDetect,
    .IsDevicePresent = NXJoystickIsDevicePresent,
    .GetDeviceName = NXJoystickGetDeviceName,
    .GetDevicePath = NXJoystickGetDevicePath,
    .GetDeviceSteamVirtualGamepadSlot = NXJoystickGetDeviceSteamVirtualGamepadSlot,
    .GetDevicePlayerIndex = NXJoystickGetDevicePlayerIndex,
    .SetDevicePlayerIndex = NXJoystickSetDevicePlayerIndex,
    .GetDeviceGUID = NXJoystickGetDeviceGUID,
    .GetDeviceInstanceID = NXJoystickGetDeviceInstanceID,
    .Open = NXJoystickOpen,
    .Rumble = NXJoystickRumble,
    .RumbleTriggers = NXJoystickRumbleTriggers,
    .SetLED = NXJoystickSetLED,
    .SendEffect = NXJoystickSendEffect,
    .SetSensorsEnabled = NXJoystickSetSensorsEnabled,
    .Update = NXJoystickUpdate,
    .Close = NXJoystickClose,
    .Quit = NXJoystickQuit,
    .GetGamepadMapping = NXJoystickGetGamepadMapping,
};

#endif // SDL_JOYSTICK_SWITCH
