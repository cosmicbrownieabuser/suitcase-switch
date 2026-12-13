# Nintendo Switch

A homebrew build of Suitcase for the Nintendo Switch, as an NRO started from the homebrew menu.
For now it is the aurora shell only (`CF_BUILD_GAME=OFF`): it opens the screen and clears it to
green, which shows that devkitA64, libnx, Dawn's Horizon platform and the Vulkan driver work together.

## Building

Needs devkitPro (devkitA64, libnx, `switch-tools`, and the portlibs `switch-zlib switch-zstd
switch-bzip2 switch-xz`), and the Mesa for Horizon SDK (`NAGA_VULKAN_ROOT`). From the repository root,
in a shell where `DEVKITPRO` is set and Visual Studio's CMake and Ninja come first on the path:

```
cmake --preset switch-release
cmake --build --preset switch-release
```

The result is `build/switch-release/suitcase.nro`. Copy it to `sdmc:/switch/suitcase/` and start it as a
title takeover: hold R while starting any installed game, then pick Suitcase in the homebrew menu.
Started from the Album it only shows how to start it properly. Its log goes to
`sdmc:/switch/suitcase/logs/`.

## Where this comes from

Almost everything here is from Alek's Ultimate NX Edition of Dusklight (Alexgg1014's Twilight Princess
fork, v1.1.6, CC0), cut down to what Suitcase needs:

- `cmake/` (the toolchain file and the driver finder), `../../cmake/SwitchPatches.cmake`,
  `SwitchSdlOverlay.cmake` and `SwitchDeps.cmake`: as in the fork. `FindNagaVulkan.cmake` lists the
  driver's libraries without a link group, because Suitcase already links everything in one.
- `patches/`: Dawn and Tracy fixes for Horizon, unchanged.
- `sdl/`: the fork's SDL3 video and joystick drivers for Horizon (zlib, like SDL).
- `source/` and `include/`: the POSIX shim, Vulkan setup and disc reader (nod's C API over ISO, RVZ,
  WIA and GCZ images, and Wii partitions), with Dusklight's paths changed to `sdmc:/switch/suitcase`.
  `switch_startup.cpp` is a much smaller version of the fork's, without the mod loader, self-update
  and exit audit.
- `third_party/nod-c/nod.h`: nod's C header.
- `icon.jpg`: drawn for this port.

`licenses/` keeps the notices of libnx, Mesa and xz, which end up in the NRO.

Wii images need the player's own Wii common key in `sdmc:/switch/suitcase/`: BootMii's `keys.bin`, or
the 16 bytes as `wii_common_key.bin` or `wii_common_key.txt`. It is never part of this repository or the NRO.

## Not yet done

- The game itself: borealis' config, socket and http need their Switch versions first.
- The SQLite shader and pipeline caches are off on the console, so shaders are compiled at every launch.
  Alek's fork has the SQLite VFS and libnx I/O shims they need.
- Joy-Con motion and HD rumble (Alek's `device_switch.cpp`).
