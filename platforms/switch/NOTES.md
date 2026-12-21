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

### Freeze at scene changes after 15-30 minutes (fix in testing)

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
