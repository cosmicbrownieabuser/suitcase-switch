#include <aurora/aurora.h>
#include <aurora/dvd.h>
#include <aurora/event.h>
#include <aurora/main.h>
#include <borealis/aurora_log.h>
#include <borealis/log.hpp>
#include <dolphin/gx.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "cf/icon_png.h"
#include "cf/version_config.h"
#ifdef __SWITCH__
#include "switch/startup.hpp" // platforms/switch
#endif
#if CF_BUILD_GAME
#include <cf/config.h>
#include <cf/frame.h>
#include <cf/debug.h>
#include <cf/shader_wait.h>
#include "game/boot.hpp"
#include "sdk/shutdown.h"
#include <suitcase/wpad_host.hpp>
#ifdef __SWITCH__
#include <aurora/gfx.h>
#include <aurora/perf.h>
#include <imgui.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <chrono>
#include "switch/disc_scan.hpp" // platforms/switch
#include "switch/disc_stats.hpp" // platforms/switch
#include "switch/profiler.hpp"  // platforms/switch
#include <cf/audio.h>
#include <cf/stall.h>
#include <malloc.h>
#include "sdk/thread_system.h"
#endif
#endif

namespace {
constexpr borealis::Log Log{"cf::main"};

// Ends everything in order (src/cf/sdk/shutdown.h), so no thread is left for the static destructors
void Shutdown(bool dvdOpen) {
#if CF_BUILD_GAME
    cf::ShutdownGame();
    borealis::config::flush();
    if (dvdOpen) {
        aurora_dvd_close();
    }
    suitcase::wpad::shutdown();
#else
    (void)dvdOpen;
#endif
    aurora_shutdown();
#if CF_BUILD_GAME
    cf::sdk::DestroyThreadSystem();
#endif
    borealis::log::shutdown();
}

struct WindowIcon {
    std::vector<unsigned char> rgba;
    uint32_t width = 0;
    uint32_t height = 0;
};

#ifndef __SWITCH__
// The embedded res/icon.png as tightly packed RGBA8, for AuroraConfig (SDL's PNG loader needs no SDL_Init).
// Not on Switch, which has no window icons: the NRO's icon is platforms/switch/icon.jpg
WindowIcon LoadWindowIcon() {
    WindowIcon icon;
    SDL_Surface* png = SDL_LoadPNG_IO(SDL_IOFromConstMem(kIconPng, sizeof(kIconPng)), true);
    SDL_Surface* rgba = png != nullptr ? SDL_ConvertSurface(png, SDL_PIXELFORMAT_RGBA32) : nullptr;
    SDL_DestroySurface(png);
    if (rgba == nullptr) {
        Log.warn("Could not load the window icon: {}", SDL_GetError());
        return icon;
    }
    icon.width = static_cast<uint32_t>(rgba->w);
    icon.height = static_cast<uint32_t>(rgba->h);
    const size_t rowSize = size_t{icon.width} * 4;
    icon.rgba.resize(rowSize * icon.height);
    for (uint32_t row = 0; row < icon.height; ++row) {
        std::memcpy(icon.rgba.data() + row * rowSize, static_cast<const unsigned char*>(rgba->pixels) + row * rgba->pitch,
                    rowSize);
    }
    SDL_DestroySurface(rgba);
    return icon;
}
#endif

#if CF_BUILD_GAME && defined(__SWITCH__)
// The console has no command line: the disc image is the first one in the data folder
// (sdmc:/switch/suitcase) of this build's version: its game ID and its disc revision (a build runs one
// version's code, and another revision's disc does not match it). Empty when there is none; `seen` then
// lists the versions that were there, for the message.
std::string FindSwitchDiscImage(std::string& seen) {
    namespace disc = suitcase::sw::disc;
    disc::ScanOptions options;
    options.directories.emplace_back(suitcase::sw::kDataRoot);
    const disc::ScanResult result = disc::scan(options);
    for (const disc::Candidate& candidate : result.candidates) {
        if (candidate.header.status == disc::HeaderStatus::Ok && candidate.header.game_id == CF_GAME_ID &&
            candidate.header.revision == CF_DISC_REVISION) {
            return candidate.path;
        }
    }
    for (const disc::Candidate& candidate : result.candidates) {
        if (candidate.header.status != disc::HeaderStatus::Ok) {
            Log.warn("Not used: {} ({})", candidate.path, disc::status_label(candidate.header.status));
            continue;
        }
        const std::string version = fmt::format("{} Rev {}", candidate.header.game_id, candidate.header.revision);
        Log.warn("Not used: {} ({}; this build is for {} Rev {})", candidate.path, version, CF_GAME_ID,
                 CF_DISC_REVISION);
        if (seen.find(version) == std::string::npos) {
            seen += (seen.empty() ? "" : ", ") + version;
        }
    }
    return {};
}
#endif
} // namespace

namespace cf::sdk {
void SetNandRoot(const char* userPath); // src/cf/sdk/nand_fs.cpp
void ImportConsoleAuthData();             // src/cf/sdk/dwc_port.cpp
uint64_t TakeRetraceWaitNs();             // src/cf/sdk/rvl_misc.cpp
}

#if CF_BUILD_GAME && defined(__SWITCH__)
namespace {
// Where the frames' time goes on the console, one numbered log line every 5 seconds. The main thread's time
// is split into its own work and its waits; the GX and render threads run beside it on their own cores.
// Waiting for GX means the GX thread is the bottleneck; waiting for a frame slot, the render thread or
// the GPU; waiting for the retrace, nothing (time to spare); a main thread that is mostly working is
// the game's own code. Of the working time, the part on a CPU core is computing; the rest is waiting for a
// lock or for a core that other threads have. The profile (platforms/switch/source/switch_profiler.cpp)
// marks the end of each window with the same number.
class FrameTiming {
public:
    using Clock = std::chrono::steady_clock;

    void add(bool tick, Clock::duration mainTime) {
        m_mainTime += mainTime;
        ++m_frames;
        m_ticks += tick ? 1 : 0;
        const auto now = Clock::now();
        if (now - m_windowStart < std::chrono::seconds(5)) {
            return;
        }
        AuroraPerfCounters counters{};
        aurora_perf_take(&counters);
        const double retraceNs = static_cast<double>(cf::sdk::TakeRetraceWaitNs());
        const uint64_t cpuNs = suitcase::sw::thread_cpu_ns();
        const double seconds = std::chrono::duration<double>(now - m_windowStart).count();
        const double frames = static_cast<double>(m_frames);
        const auto perFrame = [&](double ns) { return ns / 1e6 / frames; };
        const double mainMs = std::chrono::duration<double, std::milli>(m_mainTime).count() / frames;
        const double gxWait = perFrame(static_cast<double>(counters.gxWaitNs));
        const double slotWait = perFrame(static_cast<double>(counters.frameWaitNs));
        const double retraceWait = perFrame(retraceNs);
        // The whole window's CPU time over its frames: the loop's own bits between frames are in it too
        const double cpuMs = perFrame(static_cast<double>(cpuNs - m_cpuNs));
        // Pipelines made in the window (a new one is drawn only once it exists: what pops in) and still waiting
        const AuroraStats* stats = aurora_get_stats();
        const uint32_t created = stats->createdPipelines;
        const uint32_t skipped = aurora_skipped_draws();
        // The window's disc reads and pipeline making, in total: they come in bursts
        const suitcase::sw::DiscStats disc = suitcase::sw::take_disc_stats();
        const auto totalMs = [](uint64_t ns) { return static_cast<double>(ns) / 1e6; };
        // What a freeze needs told apart: memory, whether the audio still runs, a read that never ends
        const struct mallinfo heap = mallinfo();
        const uint64_t audioFrames = cf::audio::FramesRun();
        const double gxBusy = perFrame(static_cast<double>(counters.gxBusyNs));
        ++m_window;
        Log.info("timing #{} over {:.0f} s: {:.1f} fps, {:.1f} ticks/s | ms per frame: main thread {:.1f} (working "
                 "{:.1f}, on a CPU core {:.1f}; waiting for GX {:.1f}, for a frame slot {:.1f}, for the retrace "
                 "{:.1f}) | GX thread busy {:.1f} | render thread busy {:.1f} | pipelines made {}, waiting {}, "
                 "{:.0f} ms making them, draws left out {} | disc {} reads, {:.2f} MiB in {:.0f} ms ({:.0f} on a CPU core; {:.2f} MiB "
                 "from the SD card in {:.0f} ms; {} in progress, the oldest for {:.0f} ms) | heap in use {:.1f} MiB "
                 "| audio frames {} | {}",
                 m_window, seconds, frames / seconds, m_ticks / seconds, mainMs,
                 std::max(0.0, mainMs - gxWait - slotWait - retraceWait), cpuMs, gxWait, slotWait, retraceWait,
                 perFrame(static_cast<double>(counters.gxBusyNs)), perFrame(static_cast<double>(counters.renderBusyNs)),
                 created - m_created, stats->queuedPipelines, totalMs(counters.compileBusyNs), skipped - m_skipped,
                 disc.reads,
                 static_cast<double>(disc.bytes) / (1024.0 * 1024.0), totalMs(disc.readNs), totalMs(disc.cpuNs),
                 static_cast<double>(disc.fileBytes) / (1024.0 * 1024.0), totalMs(disc.fileNs), disc.inFlight,
                 totalMs(disc.oldestInFlightNs), static_cast<double>(heap.uordblks) / (1024.0 * 1024.0),
                 audioFrames - m_audioFrames, cf::game::HeapSummary());
        // A stall: two windows in a row (10 s) in which the game drew almost nothing, outside the shader
        // wait. Reported when found and again 30 s on, so what has not moved shows.
        m_quietWindows = gxBusy < 0.5 && cf::shaders::WaitSeconds() < 0.0 ? m_quietWindows + 1 : 0;
        if (m_quietWindows == 2 || m_quietWindows == 8) {
            report_stall(disc, audioFrames - m_audioFrames);
        }
        // After the second report: unstick a scene change held up by a process nothing will delete
        if (m_quietWindows == 8) {
            std::vector<std::string> lines;
            cf::game::RecoverStall(lines);
            for (const std::string& line : lines) {
                Log.warn("stall: {}", line);
            }
        }
        m_audioFrames = audioFrames;
        m_created = created;
        m_skipped = skipped;
        suitcase::sw::mark_sampler_window(m_window);
        m_windowStart = now;
        m_mainTime = {};
        m_frames = 0;
        m_ticks = 0;
        m_cpuNs = cpuNs;
    }

private:
    Clock::time_point m_windowStart = Clock::now();
    Clock::duration m_mainTime{};
    uint32_t m_frames = 0;
    uint32_t m_ticks = 0;
    uint32_t m_window = 0;
    uint64_t m_cpuNs = suitcase::sw::thread_cpu_ns();
    uint32_t m_created = aurora_get_stats()->createdPipelines;
    uint32_t m_skipped = aurora_skipped_draws();
    uint64_t m_audioFrames = cf::audio::FramesRun();
    uint32_t m_quietWindows = 0;

    // Every game thread: what it waits on, for how long, and where it is (offsets as in the profile)
    void report_stall(const suitcase::sw::DiscStats& disc, uint64_t audioFrames) {
        Log.warn("stall: the game has drawn almost nothing for {} s (not the shader wait) | disc reads in progress "
                 "{}, the oldest for {:.1f} s | audio frames in the last window {} | game threads:",
                 m_quietWindows * 5, disc.inFlight, static_cast<double>(disc.oldestInFlightNs) / 1e9, audioFrames);
        for (const cf::sdk::GameThreadInfo& t : cf::sdk::DescribeGameThreads()) {
            const std::string stack = t.hostHandle != 0 ? suitcase::sw::thread_stack_line(t.hostHandle)
                                                        : std::string(" (no handle)");
            if (t.waitKind != cf::sdk::WAIT_NONE) {
                Log.warn("stall:   thread {} entry {:x} priority {} state {} | waiting in {} on {} for {:.1f} s | "
                         "stack{}",
                         t.thread, suitcase::sw::nro_offset(t.entry), t.priority, t.state,
                         cf::sdk::WaitKindName(t.waitKind), t.waitOn, t.waitSeconds, stack);
            } else {
                Log.warn("stall:   thread {} entry {:x} priority {} state {} | not waiting | stack{}", t.thread,
                         suitcase::sw::nro_offset(t.entry), t.priority, t.state, stack);
            }
        }
        for (const std::string& line : cf::game::DescribeProcesses()) {
            Log.warn("stall:   {}", line);
        }
    }

public:
    FrameTiming() {
        // What was counted before the first window (startup, preparing shaders) is left out of it
        aurora_perf_take(nullptr);
        (void)cf::sdk::TakeRetraceWaitNs();
        (void)suitcase::sw::take_disc_stats();
    }
};

// A long wait behind a scene change's black screen (src/cf/game/shader_wait.cpp), mostly at a first launch: after
// a few seconds a line at the bottom says what is happening, under the game's own waiting icon
void DrawShaderWait() {
    if (cf::shaders::WaitSeconds() < 5.0) {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.92f),
                            ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;
    if (ImGui::Begin("##shader_wait", nullptr, flags)) {
        ImGui::SetWindowFontScale(1.3f);
        const uint32_t left = aurora_pipelines_needed();
        if (left > 0) {
            ImGui::Text("Preparing shaders: %u left", left);
        } else {
            ImGui::TextUnformatted("Preparing shaders");
        }
    }
    ImGui::End();
}

// True while + is held on a controller that Aurora has opened
bool PlusHeld() {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    bool held = false;
    for (int i = 0; ids != nullptr && i < count; ++i) {
        SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i]);
        held = held || (pad != nullptr && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START));
    }
    SDL_free(ids);
    return held;
}

// Before the game starts, makes every pipeline it has used before: those in Aurora's pipeline cache, and in an
// initial_pipeline_cache.db next to the saves. Aurora queues them at startup to make in the background; made
// here instead, while the player waits, they are ready before anything draws with them, and nothing pops in.
// Pressing + starts the game at once and leaves the rest to the background. Returns false if the program
// is closing.
bool PrepareShaders() {
    const AuroraStats* stats = aurora_get_stats();
    const uint32_t total = stats->queuedPipelines;
    if (total == 0) {
        return true;
    }
    Log.info("preparing {} pipelines before the game starts", total);
    // Nothing else runs: the pipeline thread may use every core's spare time
    aurora_set_pipeline_boost(true);
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    bool plusWasHeld = PlusHeld();
    bool skipped = false;
    bool exiting = false;
    while (!exiting && stats->queuedPipelines != 0) {
        for (const AuroraEvent* event = aurora_update(); event != nullptr && event->type != AURORA_NONE; ++event) {
            exiting = exiting || event->type == AURORA_EXIT;
        }
        // A new press only, not a + still held from before
        const bool plusHeld = PlusHeld();
        if (plusHeld && !plusWasHeld) {
            skipped = true;
            break;
        }
        plusWasHeld = plusHeld;
        if (exiting || !aurora_begin_frame()) {
            SDL_Delay(16);
            continue;
        }
        const uint32_t left = std::min(stats->queuedPipelines, total);
        const uint32_t done = total - left;
        const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
        GXSetCopyClear(GXColor{0x10, 0x18, 0x10, 0xFF}, GX_MAX_Z24);
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.6f, 0.f), ImGuiCond_Always);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs |
                                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;
        if (ImGui::Begin("##prepare_shaders", nullptr, flags)) {
            ImGui::SetWindowFontScale(1.6f);
            ImGui::TextUnformatted("Preparing shaders");
            ImGui::Text("%u of %u", done, total);
            ImGui::ProgressBar(static_cast<float>(done) / static_cast<float>(total), ImVec2(-1.f, 0.f), "");
            if (done >= 8 && elapsed > 2.0) {
                const int remaining = static_cast<int>(elapsed / done * left);
                ImGui::Text("About %d min %02d s left", remaining / 60, remaining % 60);
            } else {
                ImGui::TextUnformatted(" ");
            }
            ImGui::Spacing();
            ImGui::TextWrapped("The game starts when this is done, so that nothing has to be compiled while you "
                               "play. Press + to start now instead.");
        }
        ImGui::End();
        aurora_end_frame();
    }
    aurora_set_pipeline_boost(false);
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
    const uint32_t left = std::min(stats->queuedPipelines, total);
    Log.info("prepared {} of {} pipelines in {:.1f} s{}", total - left, total, seconds,
             skipped ? "; + pressed, the rest are made in the background" : "");
    return !exiting;
}
} // namespace
#endif

// Usage: suitcase-<version> <disc image>
int main(int argc, char* argv[]) {
#ifdef __SWITCH__
    // Started from the Album there is too little memory to run: the player has been told how to
    // start it instead
    if (!suitcase::sw::begin_session()) {
        return 0;
    }
    // Nothing reads stdout on the console, so the log goes to the SD card, each line as it is written:
    // a crash ends the program before borealis flushes, which would lose the lines that explain it
    borealis::log::init({.flushOn = borealis::LogLevel::Trace,
                         .fileDirectory = suitcase::sw::kLogDir,
                         .filePrefix = "suitcase"});
#else
    borealis::log::init({.filePrefix = "suitcase"});
#endif
#if CF_BUILD_GAME && defined(__SWITCH__)
    // Looked for before Aurora starts, so a missing disc can still be explained on the text screen
    std::string seenVersions;
    const std::string discImage = FindSwitchDiscImage(seenVersions);
    if (discImage.empty()) {
        Log.error("No disc image of {} Rev {} in {}", CF_GAME_ID, CF_DISC_REVISION, suitcase::sw::kDataRoot);
        borealis::log::shutdown();
        const std::string found =
            seenVersions.empty() ? std::string()
                                 : "\nFound " + seenVersions +
                                       ": each version of the game\nneeds the build of Suitcase made for it.\n";
        const std::string message =
            fmt::format("Suitcase could not find its disc image.\n"
                        "\n"
                        "This build is for {} Rev {}. Put your own copy of\n"
                        "the game (as .iso or .rvz) in sdmc:/switch/suitcase/,\n"
                        "with your Wii's keys.bin next to it.\n{}",
                        CF_GAME_ID, CF_DISC_REVISION, found);
        suitcase::sw::show_message(message.c_str());
        return 0;
    }
#endif
    Log.info("suitcase {} (game ID {}, revision {})", CF_VERSION_NAME, CF_GAME_ID, CF_DISC_REVISION);

#ifdef __SWITCH__
    WindowIcon icon;
#else
    WindowIcon icon = LoadWindowIcon();
#endif
    const AuroraConfig config{
        .appName = "suitcase",
#ifdef __SWITCH__
        // SDL's Switch build would use the working directory, which depends on how it was started
        .userPath = "sdmc:/switch/suitcase/",
        .cachePath = "sdmc:/switch/suitcase/cache/",
#endif
        // Centred: with no position SDL put the client area at the screen's corner, so the title bar
        // was above the top edge and the window could not be moved
        .windowPosX = SDL_WINDOWPOS_CENTERED,
        .windowPosY = SDL_WINDOWPOS_CENTERED,
        .iconRGBA8 = icon.rgba.empty() ? nullptr : icon.rgba.data(),
        .iconWidth = icon.width,
        .iconHeight = icon.height,
        .logCallback = borealis::log::aurora_callback(),
        // CF_GX_INLINE=1 processes GX commands on the game thread, so a GX failure has the game's stack
        .gxProcessingMode = std::getenv("CF_GX_INLINE") != nullptr ? GX_PROCESSING_INLINE : GX_PROCESSING_THREAD,
        // MEM1 is 24 MiB on the Wii. Heap contents grow on 64-bit (EGG::Heap::pcContentSize), and the
        // root heap gets the rest. MEM2 is the SDK layer's (src/cf/sdk/os_rvl.cpp).
        .mem1Size = 256 * 1024 * 1024,
    };
    const AuroraInfo info = aurora_initialize(argc, argv, &config);
    // appName is also the user directory's name, which stays lowercase (case-sensitive on Linux)
    if (info.window != nullptr) {
        SDL_SetWindowTitle(info.window, "Suitcase");
    }

#if CF_BUILD_GAME
    // The mouse, keyboard and gamepads on aurora's Wii Remote (src/cf/input/host_input.cpp)
    suitcase::wpad::install();
    // Saves and the other NAND files live in the user directory (src/cf/sdk/nand_fs.cpp)
    cf::sdk::SetNandRoot(info.userPath);
    cf::config::Load(info.userPath);
    cf::sdk::ImportConsoleAuthData();
    cf::debug::SetUserPath(info.userPath);

#ifndef __SWITCH__
    if (argc < 2) {
        Log.error("Usage: {} <disc image of {}>", argv[0], CF_GAME_ID);
        Shutdown(false);
        return 1;
    }
    const std::string discImage = argv[1];
#endif
    if (!aurora_dvd_open(discImage.c_str())) {
        Log.error("Could not open the disc image {}", discImage);
        Shutdown(false);
        return 1;
    }
#ifdef __SWITCH__
    if (!PrepareShaders()) {
        Shutdown(true);
        return 0;
    }
#endif
    if (!cf::BootGame()) {
        Shutdown(true);
        return 1;
    }
#endif

    bool exiting = false;
    bool paused = false;
#if CF_BUILD_GAME && defined(__SWITCH__)
    // While the port is being made faster: where the main thread's time goes, function by function
    std::string profileWhy;
    const std::string profilePath = suitcase::sw::start_sampler(&profileWhy);
    if (!profilePath.empty()) {
        Log.info("profiling the main thread into {}", profilePath);
    } else {
        Log.warn("not profiling: {}", profileWhy);
    }
    FrameTiming timing;
#endif
    while (!exiting) {
#if CF_BUILD_GAME && defined(__SWITCH__)
        const auto frameStart = FrameTiming::Clock::now();
#endif
#if CF_BUILD_GAME
        // A tick, or (above 60 FPS) a frame drawing the last tick again (cf/frame.h)
        const cf::frame::Step step = paused ? cf::frame::Step::Tick : cf::frame::NextStep(cf::CanPresentGameFrame());
        if (step == cf::frame::Step::Skip) {
            continue;
        }
#endif
        for (const AuroraEvent* event = aurora_update(); event != nullptr && event->type != AURORA_NONE; ++event) {
            switch (event->type) {
            case AURORA_EXIT:
                exiting = true;
                break;
            case AURORA_PAUSED:
                paused = true;
                break;
            case AURORA_UNPAUSED:
                paused = false;
                break;
            default:
                break;
            }
        }
        if (exiting || paused || !aurora_begin_frame()) {
            continue;
        }
#if CF_BUILD_GAME
        try {
            if (step == cf::frame::Step::Present) {
                cf::PresentGameFrame();
            } else {
                cf::RunGameFrame();
            }
            cf::debug::draw();
#ifdef __SWITCH__
            DrawShaderWait();
#endif
            // Saves the settings a moment after they change
            borealis::config::update();
        } catch (const cf::sdk::ExitRequested&) {
            // OSReturnToMenu and the like, on the main thread
            exiting = true;
        }
        if (cf::sdk::IsExitRequested()) {
            exiting = true;
        }
#else
        GXSetCopyClear(GXColor{0x20, 0x40, 0x20, 0xFF}, GX_MAX_Z24);
#endif
        aurora_end_frame();
#if CF_BUILD_GAME && defined(__SWITCH__)
        timing.add(step == cf::frame::Step::Tick, FrameTiming::Clock::now() - frameStart);
#endif
    }

#if CF_BUILD_GAME && defined(__SWITCH__)
    suitcase::sw::stop_sampler();
#endif
    Shutdown(true);
    return 0;
}
