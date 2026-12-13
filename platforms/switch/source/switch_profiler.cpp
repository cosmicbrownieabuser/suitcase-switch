// A sampling profiler for the main thread, where the game runs (switch/profiler.hpp).
//
// Adapted from Alek's Ultimate NX Edition of Dusklight (src/dusk/sampler.cpp, CC0). A thread on core 2
// pauses the main thread (svcSetThreadActivity), reads its registers (svcGetThreadContext3), follows its
// frame records up the stack, and lets it go again. Nothing allocates, locks or logs while the main thread
// is paused, so the sampler can never wait for a lock that the game holds. The file is written afterwards,
// about a second's samples at a time, and flushed each time, so a crash loses at most that second.
//
// The game, Suitcase and Aurora are built with a frame record in every function that calls another
// (-fno-omit-frame-pointer: the root CMakeLists and platforms/switch/CMakeLists), so the chain of return
// addresses reaches main. A function that calls nothing keeps no record; its caller is in LR.
// platforms/switch/tools/profile_report.py turns the addresses into function names with the build's ELF.
//
// The file, one line each:
//   # ...                               the header
//   s <pc> <lr> <return address>...     a sample, as offsets from the NRO's first byte in hex ('-' when
//                                       the address is outside the NRO)
//   w <n>                               the end of timing window n (the log's "timing #n" line)
#include "switch/profiler.hpp"
#include "switch/startup.hpp"

#include <switch.h>

#include <atomic>
#include <cstdio>
#include <ctime>

extern "C" char _start[]; // the NRO's first byte (libnx's crt0); the ELF is linked with it at 0

namespace suitcase::sw {
namespace {

constexpr u64 kIntervalNs = 4'000'000;       // about 250 samples a second
constexpr s32 kPriority = 0x20;              // above the game's threads, so the samples come on time
constexpr int kCore = 2;                     // Aurora's render thread's core; the main thread runs on 0 and 1
constexpr u32 kMaxFrames = 40;               // return addresses kept per sample
constexpr size_t kBatch = 256;               // samples written at once
constexpr size_t kBatchRoom = kBatch + 64;   // and room for window marks beside them
constexpr u64 kNroSpan = 1ull << 30;         // an address this far past the NRO's start is not in it
constexpr u64 kMaxFileBytes = 160ull << 20;  // sampling stops at this size, to leave the SD card its space

struct Entry {
  bool mark;      // a window's end (pc is the window's number) rather than a sample
  u32 depth;      // return addresses in ret
  u64 pc;
  u64 lr;
  u64 ret[kMaxFrames];
};

Handle g_target = INVALID_HANDLE;
u64 g_stackLo = 0;
u64 g_stackHi = 0;
u64 g_base = 0;
Thread g_thread;
bool g_running = false;
std::FILE* g_file = nullptr;
u64 g_bytes = 0;
std::atomic<bool> g_stop{false};
std::atomic<u32> g_window{0};
Entry g_batch[kBatchRoom];

// A frame record has to lie inside the main thread's stack, with room for its two words
bool in_stack(u64 fp) {
  return (fp & 0x7) == 0 && fp >= g_stackLo && fp < g_stackHi && g_stackHi - fp >= 16;
}

// Between the two svcSetThreadActivity calls the main thread is stopped: only system calls and plain loads
// from its stack happen there
bool take_sample(Entry& e) {
  if (R_FAILED(svcSetThreadActivity(g_target, ThreadActivity_Paused))) {
    return false;
  }
  ThreadContext ctx;
  const Result rc = svcGetThreadContext3(&ctx, g_target);
  if (R_SUCCEEDED(rc)) {
    e.mark = false;
    e.pc = ctx.pc.x;
    e.lr = ctx.lr;
    e.depth = 0;
    u64 fp = ctx.fp;
    while (e.depth < kMaxFrames && in_stack(fp)) {
      const u64* record = reinterpret_cast<const u64*>(fp);
      e.ret[e.depth++] = record[1];
      const u64 next = record[0];
      if (next <= fp) {
        break; // the callers' records are further up the stack; anything else is not a chain
      }
      fp = next;
    }
  }
  svcSetThreadActivity(g_target, ThreadActivity_Runnable);
  return R_SUCCEEDED(rc);
}

char* put_hex(char* p, u64 value) {
  char digits[16];
  int n = 0;
  do {
    digits[n++] = "0123456789abcdef"[value & 0xF];
    value >>= 4;
  } while (value != 0);
  while (n > 0) {
    *p++ = digits[--n];
  }
  return p;
}

char* put_address(char* p, u64 address) {
  *p++ = ' ';
  if (address < g_base || address - g_base >= kNroSpan) {
    *p++ = '-';
    return p;
  }
  return put_hex(p, address - g_base);
}

void write_batch(size_t count) {
  char line[24 + 18 * (kMaxFrames + 2)];
  for (size_t i = 0; i < count; ++i) {
    const Entry& e = g_batch[i];
    char* p = line;
    if (e.mark) {
      *p++ = 'w';
      *p++ = ' ';
      p = put_hex(p, e.pc);
    } else {
      *p++ = 's';
      p = put_address(p, e.pc);
      p = put_address(p, e.lr);
      for (u32 f = 0; f < e.depth; ++f) {
        p = put_address(p, e.ret[f]);
      }
    }
    *p++ = '\n';
    const size_t length = static_cast<size_t>(p - line);
    std::fwrite(line, 1, length, g_file);
    g_bytes += length;
  }
  std::fflush(g_file);
}

void sampler_main(void*) {
  u32 seenWindow = 0;
  size_t count = 0;
  while (!g_stop.load(std::memory_order_acquire)) {
    const u32 window = g_window.load(std::memory_order_acquire);
    while (seenWindow != window && count < kBatchRoom) {
      Entry& e = g_batch[count++];
      e.mark = true;
      e.pc = ++seenWindow;
    }
    if (count < kBatchRoom && take_sample(g_batch[count])) {
      ++count;
    }
    if (count >= kBatch) {
      write_batch(count);
      count = 0;
      if (g_bytes >= kMaxFileBytes) {
        std::fputs("# stopped: the file reached its size limit\n", g_file);
        std::fflush(g_file);
        return;
      }
    }
    svcSleepThread(kIntervalNs);
  }
  if (count > 0) {
    write_batch(count);
  }
}

} // namespace

std::string start_sampler(std::string* why) {
  if (g_running) {
    *why = "already running";
    return {};
  }
  if (!envIsSyscallHinted(0x32) || !envIsSyscallHinted(0x33)) {
    *why = "the console does not allow svcSetThreadActivity and svcGetThreadContext3 here";
    return {};
  }
  // The main thread's stack, from where this function's frame is
  MemoryInfo info{};
  u32 pageInfo = 0;
  if (R_FAILED(svcQueryMemory(&info, &pageInfo, reinterpret_cast<u64>(__builtin_frame_address(0))))) {
    *why = "could not find the main thread's stack";
    return {};
  }
  g_stackLo = info.addr;
  g_stackHi = info.addr + info.size;
  g_target = envGetMainThreadHandle();
  g_base = reinterpret_cast<u64>(_start);

  char name[64];
  const std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_r(&now, &local);
  std::strftime(name, sizeof name, "profile-%Y%m%d-%H%M%S.txt", &local);
  std::string path = std::string(kLogDir) + "/" + name;
  g_file = std::fopen(path.c_str(), "w");
  if (g_file == nullptr) {
    *why = "could not create " + path;
    return {};
  }
  std::setvbuf(g_file, nullptr, _IOFBF, 64 * 1024);
  std::fprintf(g_file,
               "# suitcase sampler 1: the main thread every %llu ms, offsets from the NRO's first byte\n"
               "# start_sampler at %llx (to check that the ELF is this build's)\n"
               "# s <pc> <lr> <return addresses...> | w <n>: the end of timing window n\n",
               static_cast<unsigned long long>(kIntervalNs / 1'000'000),
               static_cast<unsigned long long>(reinterpret_cast<u64>(&start_sampler) - g_base));
  std::fflush(g_file);

  g_stop.store(false, std::memory_order_relaxed);
  if (R_FAILED(threadCreate(&g_thread, sampler_main, nullptr, nullptr, 0x10000, kPriority, kCore))) {
    std::fclose(g_file);
    g_file = nullptr;
    *why = "could not create the sampler's thread";
    return {};
  }
  if (R_FAILED(threadStart(&g_thread))) {
    threadClose(&g_thread);
    std::fclose(g_file);
    g_file = nullptr;
    *why = "could not start the sampler's thread";
    return {};
  }
  g_running = true;
  return path;
}

void mark_sampler_window(uint32_t window) {
  g_window.store(window, std::memory_order_release);
}

void stop_sampler() {
  if (!g_running) {
    return;
  }
  g_stop.store(true, std::memory_order_release);
  threadWaitForExit(&g_thread);
  threadClose(&g_thread);
  std::fclose(g_file);
  g_file = nullptr;
  g_running = false;
}

uint64_t thread_cpu_ns() {
  const u32 id = hosversionAtLeast(13, 0, 0) ? InfoType_ThreadTickCount : InfoType_ThreadTickCountDeprecated;
  u64 ticks = 0;
  if (R_FAILED(svcGetInfo(&ticks, id, threadGetCurHandle(), TickCountInfo_Total))) {
    return 0;
  }
  return armTicksToNs(ticks);
}

} // namespace suitcase::sw
