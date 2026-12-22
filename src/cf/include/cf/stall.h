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

// A process (fBase_c) lifecycle step, kept in a ring for the report (src/dol/framework/f_base.cpp)
enum TraceEvent {
    TRACE_CONSTRUCT,      // extra: the parent's id
    TRACE_RUN_CREATE,     // after the first create attempt
    TRACE_CREATE_RESULT,  // extra: the MAIN_STATE_e
    TRACE_RETRY_CREATE,   // a deferred create retry goes on the create list
    TRACE_START_EXECUTE,  // a deferred start goes on the execute and draw lists
    TRACE_DELETE_REQUEST, // before the request is accepted or ignored
    TRACE_TO_DELETE_LIST,
    TRACE_DELETED,
};
void TraceBase(int event, const void* base, unsigned prof, unsigned id, int phase, int state, bool deleteRequested,
               bool deferExecute, bool deferRetryCreate, unsigned extra);

// Once a stall has lasted: a child that holds up its parent's deletion and is on no list is put on the delete
// list. Lines for the log go in log; true if it did anything.
bool RecoverStall(std::vector<std::string>& log);

} // namespace game
} // namespace cf
