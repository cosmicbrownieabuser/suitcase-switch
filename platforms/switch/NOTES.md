# Switch port: open issues and deferred work

## Open bugs

### Stray two-byte write past `sMenuWord` (worked around, cause not found)

- **Symptom:** crash to the Home menu right after loading a save on a later day. Atmosphère shows
  an Instruction Abort at address 0.
- **Crash path:** `fgMngProcThreadFunc` → `fgMngProc_procDayChange` → `dSaveShops_c::processDays`
  → `dSaveShop_c::updateMail` → `dMail_c::setupSystem` → `dMail_c::setTextFromLabel` →
  `dScript::Word_c::clear`, which calls through a null vtable slot.
- **Cause:** the static words in `src/dol/game/d_mail.cpp` sit back to back in `.bss`.
  `sMenuWord` (`m2d::stringWord_c`, 0x108 bytes) ends exactly where its text buffer ends, so a write
  two bytes past that end lands on the low bits of `sFooterWord`'s vtable pointer. The next letter
  then crashes. On the Wii the same write is harmless.
- **Workaround:** commit 5cd1458 gives each of the four words spare room after it on PC.
- **Still to do:** find the code that writes past the end. Candidates are the users of `sMenuWord`
  (`dLetterStyle_c::init` and the code near it in `d_mail.cpp`) and the `Word_c` /
  `m2d::Word_c` routines they call. Other `Word_c` subclasses could have the same overflow.
  One way to find it: check the guard after `sMenuWord` for non-zero bytes after each use.
- **Who it hits:** anyone who plays past the first day. The alpha (v0.1.0) has this bug, and
  nobody had reported it yet.

### Freeze at scene changes after 15-30 minutes (still open)

- **Symptom:** the screen stays black at a scene change (a house, the museum, a shop, the save
  screen) and HOME still works. Both the Korean and English builds do it.
- **What the logs showed:** the main loop kept running at 60 fps and the sound engine kept updating,
  but the game drew almost nothing, with no disc reads and no shader work. The game was stuck between
  scenes, waiting for something.
- **Suspected cause:** a missed wake-up in `OSSleepThread` (`src/cf/sdk/os_thread.cpp`). It let go
  of the interrupt lock before the thread joined the queue, so a wakeup could land in between and
  find nobody to wake. nw4r snd's `TaskManager` (the sound loader), `ut::DvdLockedFileStream` and
  `EGG::AsyncDisplay` sleep this way. The fix makes the thread join the queue first.
- **Diagnostics added in the same build:**
  - The timing line shows heap in use, audio frames, and disc reads still in progress.
  - A `stall:` report goes to the log when the game draws almost nothing for 10 s outside the shader
    wait (and again 30 s later). It lists every game thread: what it waits on, for how long, and
    its stack, using the same offsets as the profile.

- **After the `OSSleepThread` fix it still froze** (about 30 minutes in, leaving a house). The stall
  report showed:
  - The three game threads were idle and waiting normally: nw4r snd's two threads and the `mDvd`
    command thread. No disc read was in progress.
  - Heap use was flat (1064 to 1118 MiB over the session, rising only at loads), so this is not a
    leak in the port's own memory.
  - The audio engine kept running.
  - The profile showed the main loop running only `fManager_c`'s lists, almost empty: execute and
    draw nearly nothing, and the delete list retrying `fBase_c::deletePack` -> `preDelete`, which
    returns NOT_READY while a base still has a child. The old scene was never fully deleted, so the
    next one was never created.
- **Next:** the stall report now also lists the scene state (`m_nextScene`, `m_sceneCreated`,
  `m_nowScene`), the stop flags and dMain stop reasons, every base in the delete, create, execute and
  draw lists (profile/id, whether deletion was requested, first child), and the archive and command
  heaps (also on every timing line). That should name the base that never deletes.

- **The third freeze named it.** The scene (`S_STAGE` 1/1156) waited on `STR_MANAGER` 291/1181,
  which waited on `BALLOON_MNG` 288/1182, which waited on a `BALLOON` (289/1261, a speech balloon made
  later, during the visit). That balloon was in the connect tree but on no list (delete, create,
  execute or draw), so nothing would ever delete it, and every parent above it waited forever. It
  fits the tester's reports: each freeze was leaving somewhere with dialogue (the museum, a shop,
  the save screen, a house).
- **Next build:**
  - The stall report shows the orphan's lifecycle state, its flags and node links, and a trace of
    its lifecycle steps (from a ring kept by `fBase_c`) to find the path that loses it.
  - After the second report it puts the orphan up for deletion, so the scene change can finish
    (`cf::game::RecoverStall`).

- **Correction: `BALLOON` is the present balloon** that drifts over town (`d_a_balloonNP`), not a
  speech balloon. `BALLOON_MNG` exists only in town scenes; it checks at each minute ending in 4 and
  sends one by chance (12.5% to 87.5% at first, rising 12.5% per miss, rerolled whenever town is
  re-entered). So the freeze needs a balloon out while the player leaves town (a door or saving).
  The balloon lives in one static buffer (`l_balloonBuf`, its `operator delete` does nothing), so a
  dead balloon still reads as one: the orphan may be a deleted balloon its manager still links to.
- **To reproduce:** set `"game.debug.balloonTest": true` in `sdmc:/switch/suitcase/config.json` for
  a balloon at every new minute in town (while none is out). Each balloon sent is logged
  (`cf::balloon`).

- **Cause found (balloon test, 2026-12-22):** five freezes, one after each balloon but the first.
  The trace shows the balloon's lifecycle state was already `DELETING` when its create finished, so
  `connectProc` never started it (it was never drawn) and `deleteRequest` ignored it. devkitA64's
  GCC had dropped the `memset` in `daBalloon_c::operator new` (lifetime dead-store elimination, once
  the constructor was inlined; the ELF's `daBalloon_c_classInit` has no memset), so each balloon
  kept the last one's fields. **Fix:** `-fno-lifetime-dse` for GCC (CMakeLists.txt), which also
  covers the other zeroing allocators. The 40 s recovery rescued every freeze in the test.

## Korean build (RUUK01_01): experimental

- **Keyboard:** opens with the English layout and no word suggestions (13dc054). The decomp's
  per-language keyboard tables (`tiPcKeyboard`, `tiCellPhone`, `tiSignWindow`,
  `tiLanguageIndependentData`) stop at Dutch, so the Korean entries are empty.
- **Stand-ins:** `src/cf/game/textinput_kor.cpp` provides stand-ins for 20 text-input functions
  the decomp has not written (07b1fac). They are approximations, not matches of the original.
- **Proper Korean input needs:** the Korean key tables, Hangul composition, and the real versions
  of those 20 functions.

## Deferred features

- **Miis:** Harriet (`sp_catherine`) found no Miis.
  - Step 1: log how `RFL_DB.dat` is loaded from `nand/shared2/menu/FaceLib/`.
  - Step 2: import Miis from the Switch's Mii Maker. MiiJS (ISC) has the conversion tables.
  - Test with a copy of the save.
- **WiiConnect24:** the borealis socket change (local commit ab01f40 on borealis `switch-port`)
  is ready but not pushed. The Claude GitHub App doesn't have access to the borealis fork. Once
  it's added, push the commit and bump the gitlink in this repo.
