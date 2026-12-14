// What the Switch build does before and after main.
//
// libnx's startup code looks for a few symbols the program may define: __nx_applet_type chooses
// what kind of process this is, __nx_heap_size how big the heap is, and userAppInit/userAppExit run
// once before and after main, with the services they open. They live in this library, which is
// linked whole, so the linker always sees them.
//
// Based on Alek's Ultimate NX Edition of Dusklight (platforms/switch/source/switch_startup.cpp,
// CC0), without its mod loader, self-update and exit audit.
#include "switch/startup.hpp"
#include "switch/vulkan.hpp"

#include <switch.h>

#include <sys/stat.h>

#include <cstdio>

extern "C" {

// A full application, not an applet: applets get a small slice of memory.
u32 __nx_applet_type = AppletType_Application;

// 0 lets libnx give the heap everything the system leaves over.
size_t __nx_heap_size = 0;

void userAppInit(void) {
  suitcase::sw::vulkan_env_setup();  // before nv: the driver reads its environment when it starts
  nvInitialize();                    // the GPU service the Vulkan driver talks to
  romfsInit();                       // the NRO's own files (romfs:/), if it has any: fails quietly if not
}

void userAppExit(void) {
  romfsExit();
  nvExit();
}

} // extern "C"

namespace suitcase::sw {
namespace {

// Shown on the text console when started from the Album: the player has no other way to find out
// why nothing came up.
void explain_title_takeover() {
  show_message("Suitcase has to be started as a title takeover.\n"
               "\n"
               "Hold R while starting any game you own, then pick\n"
               "Suitcase from the homebrew menu.");
}

// mkdir cannot make a path in one go here, and failing for a folder that already exists is the
// normal case, so the results are not checked: a real failure shows up when something writes.
void ensure_data_root() {
  static constexpr const char* kFolders[] = {
      "sdmc:/switch",
      kDataRoot,
      "sdmc:/switch/suitcase/cache",
      kLogDir,
  };
  for (const char* folder : kFolders) {
    mkdir(folder, 0777);
  }
}

} // namespace

void show_message(const char* text) {
  consoleInit(nullptr);
  std::puts(text);
  std::puts("");
  std::puts("Press PLUS to quit.");
  consoleUpdate(nullptr);

  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  PadState pad;
  padInitializeDefault(&pad);
  while (appletMainLoop()) {
    padUpdate(&pad);
    if ((padGetButtonsDown(&pad) & HidNpadButton_Plus) != 0) {
      break;
    }
    consoleUpdate(nullptr);
  }
  consoleExit(nullptr);
}

bool begin_session() {
  if (appletGetAppletType() != AppletType_Application) {
    explain_title_takeover();
    return false;
  }
  // The main thread stays on core 0; Aurora places its own worker threads as they start.
  svcSetThreadCoreMask(threadGetCurHandle(), 0, 1u << 0);
  ensure_data_root();
  return true;
}

} // namespace suitcase::sw
