#pragma once

// Measuring where the main thread's time goes on the console (source/switch_profiler.cpp).

#include <cstdint>
#include <string>

namespace suitcase::sw {

// Starts sampling the calling thread, which has to be the main thread (the game runs there): every few
// milliseconds a thread on core 2 pauses it for a moment and writes down where it was and the calls that
// led there. The samples go to a new profile-<date>-<time>.txt in kLogDir, as they are taken.
//
// Returns the file's path; or an empty string, with the reason in `why`, when the console does not allow it
// or the file cannot be made.
std::string start_sampler(std::string* why);

// Ends timing window `window` in the profile: the samples written before this belong to the window that the
// log line "timing #<window>" describes. From the main thread.
void mark_sampler_window(uint32_t window);

// Stops the sampler and closes its file. Before the program ends.
void stop_sampler();

// The CPU time the calling thread has had so far, on every core, in nanoseconds.
uint64_t thread_cpu_ns();

} // namespace suitcase::sw
