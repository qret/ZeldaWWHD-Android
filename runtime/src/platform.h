// Host OS services that differ between macOS and Android (Linux).
#pragma once
#include <pthread.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace platform {

// name of the calling thread, as shown by debuggers and profilers (truncated to 15 characters on Linux)
void set_thread_name(const char* name);
// game, render and service threads: ask the OS to keep them on fast cores
// (macOS QoS user-interactive; Android: a raised nice value and optionally the performance hint session).
// WWHD_NO_QOS=1 skips the priority.
void set_thread_high_priority(bool joinPerfHint = false);
// Android: where the render, record and game threads run (0 automatic, 1 performance cores, 2 prime core
// for the render thread, 3 prime core for the game thread); applied periodically on each thread.
void set_core_mode(int m);
int core_mode();
void apply_thread_cores(bool render);
void apply_record_cores();
enum class CoreRole { Game = 0, Render = 1, Record = 2 };
void note_thread_cpu(CoreRole role);
void format_thread_cpus(char* buf, int size);
// game and render thread: kept on the big cores where the scheduler places threads by load alone
// (no performance hint session: Android 12 and older, or the device refuses one). Without the
// session's guidance, a lighter render thread or the game thread drifts to the little cores (Snapdragon 855:
// render thread 10.6 ms a frame on big cores, 21 ms as scheduled). WWHD_BIG_CORES=0 never, 1 only
// without a session (default), 2 always.
// (game: the game's main thread, which frame interpolation also keeps on the fastest cores; see
// game_fast_cores in platform.cpp)
void prefer_big_cores(bool game);
// once per frame shown (render thread): reports the frame's CPU work of the game, render and present
// threads to Android's performance hint session (no-op elsewhere); framesPerStep: frames shown per
// 30 Hz game step (frame interpolation: 2 at 60 fps), which divides the target; frameLate: boost
// tightness when recent frames missed their budget
void perf_hint_frame(int framesPerStep = 1, bool frameLate = false);
// the busiest of those threads' CPU time over the last frame shown, ns (0: no hint session, unknown)
int64_t last_busiest_ns();
// bounds of the calling thread's stack: [lo, hi)
void thread_stack_bounds(uintptr_t& lo, uintptr_t& hi);
// CPU time consumed by a thread so far, in microseconds (0 if unavailable)
uint64_t thread_cpu_us(pthread_t t);

// reserve `size` bytes of zero-filled read/write memory at exactly `addr`; false if that range is taken
bool map_fixed(void* addr, size_t size);

// write a line to the platform log (stderr; Android: logcat + persistent session ring-buffer log)
void log_line(const char* line);
void init_session_log(const char* capturesDir);
void log_flush_signal_safe();
void set_verbose_log(bool on);
bool verbose_log();

// the process's memory mappings (and the system's limit), threads and memory, as one line into buf;
// async-signal-safe (reads /proc with plain syscalls). Issue #30: a GPU driver failed to mprotect a
// new thread's stack with "out of memory", which may be the mapping limit rather than RAM.
int process_numbers(char* buf, int size);

// The app in the background: main game loop and AX frame thread wait until resumed unless WWHD_BACKGROUND_RUN=1.
void set_game_paused(bool paused);
void wait_while_game_paused(bool log = true);

// print a host backtrace of the calling thread to stderr (async-signal-safe enough for the crash handler)
void print_backtrace(int fd = -1);  // also into fd (a crash log) when >= 0

}  // namespace platform
