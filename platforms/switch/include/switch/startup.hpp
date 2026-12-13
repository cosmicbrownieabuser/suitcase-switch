#pragma once

// Process setup for the Switch build. The shape follows Alek's Ultimate NX Edition of Dusklight
// (platforms/switch/source/switch_startup.cpp, CC0), cut down to what Suitcase needs.

namespace suitcase::sw {

// The folder Suitcase keeps its files in on the SD card, and where its logs go.
inline constexpr const char* kDataRoot = "sdmc:/switch/suitcase";
inline constexpr const char* kLogDir = "sdmc:/switch/suitcase/logs";

// Checks that the program was started as a title takeover and makes its folders on the SD card.
//
// Returns false when it was started from the Album instead: homebrew started that way runs as an
// applet, with a small slice of memory, and cannot run Suitcase. The player has then been told how
// to start it, has pressed Plus, and main should simply return.
bool begin_session();

// Shows `text` on the console's text screen and waits for Plus. Only before Aurora starts, which takes
// the screen over: for problems the player has to fix before Suitcase can run at all.
void show_message(const char* text);

} // namespace suitcase::sw
