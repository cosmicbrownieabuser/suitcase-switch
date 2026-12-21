#pragma once

// How the game's disc reads went (source/iso_nod_shim.cpp), for the timing log.

#include <cstdint>

namespace suitcase::sw {

struct DiscStats {
    uint64_t reads = 0;     // reads the game made
    uint64_t bytes = 0;     // what they returned
    uint64_t readNs = 0;    // how long they took, start to end
    uint64_t cpuNs = 0;     // of that, on a CPU core (unpacking and decrypting)
    uint64_t fileBytes = 0; // what was read from the image file on the SD card for them
    uint64_t fileNs = 0;    // and how long that took
    uint32_t inFlight = 0;          // reads started and not finished, at the time of the call
    uint64_t oldestInFlightNs = 0;  // how long the oldest of those has been going
};

// The counts since the last call, which starts them again.
DiscStats take_disc_stats();

} // namespace suitcase::sw
