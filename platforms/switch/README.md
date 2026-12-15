# Nintendo Switch

A homebrew build of Suitcase for the Nintendo Switch, as an NRO started from the homebrew menu.
`-DCF_BUILD_GAME=OFF` builds the aurora shell alone, which clears the screen to green: a quick check
that devkitA64, libnx, Dawn's Horizon platform and the Vulkan driver work together.

## Building

Needs devkitPro (devkitA64, libnx, `switch-tools`, and the portlibs `switch-zlib switch-zstd
switch-bzip2 switch-xz`), and the Mesa for Horizon SDK (`NAGA_VULKAN_ROOT`). From the repository root,
in a shell where `DEVKITPRO` is set and Visual Studio's CMake and Ninja come first on the path:

```
cmake --preset switch-release
cmake --build --preset switch-release
```

The result is `build/switch-release/suitcase.nro`. Copy it to `sdmc:/switch/suitcase/`, with your own
disc image of the game (`.iso` or `.rvz`) and your Wii's `keys.bin`, and start it as a title takeover:
hold R while starting any installed game, then pick Suitcase in the homebrew menu. Started from the
Album, or without a disc image, it only says what is missing. Saves, settings and the log
(`logs/`) go to the same folder, and the shader caches to `cache/`. At startup, before the game, a
"Preparing shaders" screen makes every pipeline the game has used before, so that nothing pops in
during play; + starts the game at once and leaves the rest to the background. When a new scene
needs shaders that were never made, it pauses behind the black screen until they are, and after
2 s the game shows its own waiting icon, as the Wii did while it loaded. The face buttons work as
labelled (A, B, X and Y sit where the Classic Controller's do). In handheld mode the touch
screen is the Wii Remote's pointer, and a finger held on it is A. With the Joy-Cons detached (docked
or not), turning the right one moves the pointer, as pointing a Wii Remote did: from hidden, a
deliberate turn brings the pointer back at the centre, and clicking the right stick recenters it.
Shaking the controller in hand is the Wii Remote's shake (the net, climbing out of a pitfall), and
the Wii Remote's rumble is the controller's (HD rumble; the console's Controller Vibration setting
turns it off). The
debug UI's Input window (or `input.motionPointer` and `input.motionSensitivity` in `config.json`)
turns the motion pointer off, or on for any controller with motion: a Pro Controller, the handheld
console. A single Joy-Con held sideways has no motion. A list of pipelines
recorded elsewhere can be put next to the saves as `initial_pipeline_cache.db`, for instance a PC's
`pipeline_cache.db` (from `%APPDATA%\suitcase` on Windows, with the game closed): the recipes are the
same on every platform. Put in `romfs/` instead, the list is built into the NRO, so a fresh install
prepares it at its first launch (`romfs/README.md`). Deleting `cache/` only means the shaders are compiled again.

## Other versions of the game

Each build runs one version of the game, chosen by `CF_VERSION` (`RUUE01_00` by default; the others are
listed in the top-level README). A build looks in `sdmc:/switch/suitcase/` for a disc image of exactly its
version, game ID and disc revision; given another version's disc it says which one it found. The homebrew
menu shows the version under the title. For a European disc, build a second tree for its revision (the
disc's revision is in the "Not used" line of the log, or on the message):

```powershell
cmake --preset switch-release -B build\switch-RUUP01_01 -DCF_VERSION=RUUP01_01
ninja -C build\switch-RUUP01_01
```

The first build of a new tree takes as long as the first build did. A European build starts in the
Switch's system language when the game has it (English, French, German, Italian, Spanish, Dutch), and in
English otherwise. Saves go to that version's own folder (`nand/title/00010000/52555550/` for RUUP01), and
the shader caches and `keys.bin` are shared. Only `RUUE01_00` has been played through on a Switch so far.

## Measuring speed

Every 5 seconds the log gets a numbered `timing #n` line: frames per second, and where the main
thread's time went (the game's own work, how much of it was on a CPU core, and its waits for the GX
thread, the render thread and the retrace). For now the game also samples the main thread and
Aurora's pipeline thread about 250 times a second into `logs/profile-<date>-<time>.txt`, with a line
at the end of each timing window (`source/switch_profiler.cpp`, from Alek's fork). To read it, with
the ELF from the same build (`--thread c` for the pipeline thread):

```
python platforms/switch/tools/profile_report.py <profile> --elf build/switch-release/Suitcase-RUUE01_00.elf --windows 20-40
```

## Where this comes from

Almost everything here is from Alek's Ultimate NX Edition of Dusklight (Alexgg1014's Twilight Princess
fork, v1.1.6, CC0), cut down to what Suitcase needs:

- `cmake/` (the toolchain file and the driver finder), `../../cmake/SwitchPatches.cmake`,
  `SwitchSdlOverlay.cmake` and `SwitchDeps.cmake`: as in the fork. `FindNagaVulkan.cmake` lists the
  driver's libraries without a link group, because Suitcase already links everything in one.
- `patches/`: Dawn and Tracy fixes for Horizon, unchanged.
- `sdl/`: the fork's SDL3 video and joystick drivers for Horizon (zlib, like SDL).
- `source/` and `include/`: the POSIX shim, Vulkan setup, borealis' file layer
  (`borealis_io_switch.cpp`, plus `read_file()`, which Suitcase's newer borealis has) and the disc
  reader (nod's C API over ISO, RVZ, WIA and GCZ images, and Wii partitions), with Dusklight's paths
  changed to `sdmc:/switch/suitcase`. `switch_libc.cpp` is new: a `rename` that replaces files, as
  saves need, 1 MiB thread stacks by default, and a `pipe` for the link.
  `switch_startup.cpp` is a much smaller version of the fork's, without the mod loader, self-update
  and exit audit. `switch_profiler.cpp` is the fork's sampler, following the whole chain of calls.
- `tools/profile_report.py`: the fork's report for the sampler's files.
- `third_party/nod-c/nod.h`: nod's C header.
- `icon.jpg`: drawn for this port.

`licenses/` keeps the notices of libnx, Mesa and xz, which end up in the NRO.

Wii images need the player's own Wii common key in `sdmc:/switch/suitcase/`: BootMii's `keys.bin`, or
the 16 bytes as `wii_common_key.bin` or `wii_common_key.txt`. It is never part of this repository or the NRO.

## Not yet done

- Online play: borealis reports sockets as unavailable on Switch, and its http has no backend here.
  Alek's fork has a Horizon network layer (`borealis_net_platform_switch.cpp`, `switch_sockets.cpp`,
  `switch_netdb.cpp`).
- Joy-Con motion and HD rumble (Alek's `device_switch.cpp`).
