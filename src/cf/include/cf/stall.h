// What the game is doing when it stalls, for the log's stall report (src/cf/main.cpp,
// src/cf/game/stall_report.cpp). Main thread only, between frames.
#pragma once

#include <string>
#include <vector>

namespace cf {
namespace game {

// The scene's state, the bases in each of the process manager's lists, and the archive and command heaps
std::vector<std::string> DescribeProcesses();

// One short line: the archive and command heaps' free space and largest free block, in KiB
std::string HeapSummary();

} // namespace game
} // namespace cf
