// Host OS services: macOS (Mach) and Android/Linux implementations.
#include "platform.h"
#include "crash_info.h"

#include <fcntl.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <thread>

#ifdef __APPLE__
#include <execinfo.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <pthread/qos.h>
#else
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unwind.h>
#include <dlfcn.h>
#endif
#ifdef __ANDROID__
#include <android/log.h>
#include <dirent.h>
#include <sched.h>

#include <cerrno>
#include <mutex>
#include <vector>
#endif

namespace platform {

void thread_stack_bounds(uintptr_t& lo, uintptr_t& hi) {
    pthread_t self = pthread_self();
#ifdef __APPLE__
    hi = (uintptr_t)pthread_get_stackaddr_np(self);
    lo = hi - pthread_get_stacksize_np(self);
#else
    pthread_attr_t a;
    void* addr = nullptr;
    size_t size = 0;
    if (pthread_getattr_np(self, &a) == 0) {
        pthread_attr_getstack(&a, &addr, &size);
        pthread_attr_destroy(&a);
    }
    lo = (uintptr_t)addr;
    hi = lo + size;
#endif
}

#ifdef __ANDROID__
static void drop_inherited_big_cores();
#endif

void set_thread_name(const char* name) {
#ifdef __APPLE__
    pthread_setname_np(name);
#else
    char n[16];
    snprintf(n, sizeof n, "%s", name);
    pthread_setname_np(pthread_self(), n);
#endif
#ifdef __ANDROID__
    drop_inherited_big_cores();  // every thread names itself first thing
#endif
}

#ifdef __ANDROID__
// ---- Android Performance Hint API (ADPF, Android 13+; looked up at run time, the app supports 11+).
// The game, render and present threads form one session. Every game frame reports the CPU time of
// the busiest of them against a target below the frame interval, so the system raises CPU clocks
// before a frame runs late and lowers them when there is headroom, instead of reacting to load
// after the fact. WWHD_PERF_HINT=0 disables it, WWHD_PERF_HINT_MS sets the target (default 26).
namespace {
struct APerformanceHintManager;
struct APerformanceHintSession;
struct Adpf {
    APerformanceHintManager* (*getManager)();
    APerformanceHintSession* (*createSession)(APerformanceHintManager*, const int32_t*, size_t, int64_t);
    int (*reportActual)(APerformanceHintSession*, int64_t);
    int (*setThreads)(APerformanceHintSession*, const int32_t*, size_t);  // Android 14+, may be null
    int (*updateTarget)(APerformanceHintSession*, int64_t);
    APerformanceHintSession* session = nullptr;
    bool ok = false, failed = false;
    int64_t targetNs = 26000000;  // per game frame at 30 fps
    int64_t currentNs = 0;        // the session's target: per frame shown (frame interpolation divides it)
};
Adpf g_adpf;
std::mutex g_hint_mu;
std::mutex g_affinity_mu;  // always acquired after g_hint_mu (or standalone)
std::atomic<int64_t> g_last_busiest{0};
std::vector<int32_t> g_hint_tids;  // threads of the session, and those still to add
std::vector<uint64_t> g_hint_cpu;   // CPU time of each at the last frame, ns
bool g_hint_changed = false;

// ---- big cores (prefer_big_cores): applied once the session is known to be missing
std::vector<int32_t> g_big_tids;  // threads that asked
std::atomic<int> g_big_state{0};  // 0 undecided, 1 applied, -1 not applied (session, setting, one cluster)
cpu_set_t g_big_set;
int big_cores_mode() {
    static const int m = [] { const char* e = getenv("WWHD_BIG_CORES"); return e ? atoi(e) : 1; }();
    return m;
}
std::atomic<bool> g_pinned_any{false};  // a thread's affinity was set (new threads drop what they inherit)
// the game thread on the fastest cores while frame interpolation is on (WWHD_FAST_CORE=0: never)
int32_t g_game_tid = 0;
std::atomic<bool> g_game_fast{false};
// the cores above the slowest cluster (by maximum clock), or only the fastest; false on
// single-cluster devices
bool find_big_cores(cpu_set_t& set, char* desc, size_t descSize, bool fastest = false) {
    long maxf[CPU_SETSIZE] = {};
    long lo = 0, hi = 0;
    int n = 0;
    for (int c = 0; c < 64; c++) {
        char path[96];
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c);
        FILE* f = fopen(path, "r");
        if (!f) continue;
        if (fscanf(f, "%ld", &maxf[c]) != 1) maxf[c] = 0;
        fclose(f);
        if (maxf[c] > 0 && (!lo || maxf[c] < lo)) lo = maxf[c];
        hi = std::max(hi, maxf[c]);
        n = c + 1;
    }
    CPU_ZERO(&set);
    size_t at = 0;
    desc[0] = 0;
    for (int c = 0; c < n; c++)
        if (fastest ? maxf[c] == hi && hi > lo : maxf[c] > lo) {
            CPU_SET(c, &set);
            at += snprintf(desc + at, at < descSize ? descSize - at : 0, "%s%d", at ? "," : "", c);
        }
    return CPU_COUNT(&set) > 0;
}
void big_cores_apply(int32_t tid) {
    g_pinned_any = true;
    if (sched_setaffinity(tid, sizeof g_big_set, &g_big_set) != 0) {
        char msg[80];
        snprintf(msg, sizeof msg, "[perf] big cores: thread %d refused (%s)", tid, strerror(errno));
        log_line(msg);
    }
}
// called under g_hint_mu once the session's fate is known
void big_cores_decide(bool session) {
    if (g_big_state) return;
    const int mode = big_cores_mode();
    char desc[128];
    if (mode == 0 || !find_big_cores(g_big_set, desc, sizeof desc)) {
        g_big_state = -1;
        return;
    }
    std::lock_guard<std::mutex> alk(g_affinity_mu);
    g_big_state = 1;
    for (int32_t t : g_big_tids)
        if (t != g_game_tid || !g_game_fast.load(std::memory_order_relaxed)) big_cores_apply(t);  // (interpolation: the fastest cores already)
    char msg[192];
    snprintf(msg, sizeof msg, "[perf] big cores: game and render thread kept on cores %s (%s)", desc,
             session ? "big+prime cluster" : "no performance hint session");
    log_line(msg);
}

bool adpf_load() {
    if (g_adpf.ok || g_adpf.failed) return g_adpf.ok;
    g_adpf.failed = true;
    const char* env = getenv("WWHD_PERF_HINT");
    if (env && !strcmp(env, "0")) {
        log_line("[perf] performance hints off (WWHD_PERF_HINT=0)");
        return false;
    }
    if (const char* ms = getenv("WWHD_PERF_HINT_MS")) g_adpf.targetNs = (int64_t)(atof(ms) * 1e6);
    void* lib = dlopen("libandroid.so", RTLD_NOW);
    if (!lib) return false;
    g_adpf.getManager = (decltype(g_adpf.getManager))dlsym(lib, "APerformanceHint_getManager");
    g_adpf.createSession = (decltype(g_adpf.createSession))dlsym(lib, "APerformanceHint_createSession");
    g_adpf.reportActual = (decltype(g_adpf.reportActual))dlsym(lib, "APerformanceHint_reportActualWorkDuration");
    g_adpf.setThreads = (decltype(g_adpf.setThreads))dlsym(lib, "APerformanceHint_setThreads");
    g_adpf.updateTarget = (decltype(g_adpf.updateTarget))dlsym(lib, "APerformanceHint_updateTargetWorkDuration");
    if (!g_adpf.getManager || !g_adpf.createSession || !g_adpf.reportActual) {
        log_line("[perf] performance hints unavailable (Android 12 or older)");
        return false;
    }
    g_adpf.failed = false;
    g_adpf.ok = true;
    return true;
}

uint64_t tid_cpu_ns(int32_t tid) {
    // the kernel's per-thread CPU clock (CPUCLOCK_SCHED | per-thread); fails once the thread is gone
    clockid_t cid = (clockid_t)(((unsigned)~tid << 3) | 6);
    timespec ts;
    if (clock_gettime(cid, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
}  // namespace

// Frame interpolation needs the game thread's logic pass within one vsync tick. The scheduler places it
// by load, which is lower at 30 fps: on a Snapdragon 7+ Gen 3 it then stayed on the 2.6 GHz cores (logic pass 15
// ms CPU) instead of the 2.8 GHz prime core (11 ms), and paced interpolation left out every in-between
// frame for good. So while interpolation is on, the game thread is kept on the fastest cores (Snapdragon
// 7+ Gen 3 and 855: the prime core; Helio G85: the two big ones): Snapdragon 7+ Gen 3 60 fps, 100% of the in-between frames.
void game_fast_cores(bool on) {
    static const bool allowed = !getenv("WWHD_FAST_CORE") || atoi(getenv("WWHD_FAST_CORE")) != 0;
    if (!allowed || !g_game_tid || on == g_game_fast.load(std::memory_order_relaxed)) return;
    cpu_set_t set;
    char desc[128];
    if (on && !find_big_cores(set, desc, sizeof desc, true)) return;
    if (!on) {
        if (g_big_state == 1) set = g_big_set;
        else {
            CPU_ZERO(&set);
            for (int c = 0, n = (int)sysconf(_SC_NPROCESSORS_CONF); c < n && c < CPU_SETSIZE; c++) CPU_SET(c, &set);
        }
    }
    std::lock_guard<std::mutex> alk(g_affinity_mu);
    g_pinned_any = true;
    g_game_fast.store(on, std::memory_order_relaxed);
    if (!on && core_mode() != 0) return;
    if (sched_setaffinity(g_game_tid, sizeof set, &set) != 0) return;
    char msg[160];
    if (on) snprintf(msg, sizeof msg, "[perf] frame interpolation: game thread kept on the fastest cores (%s)", desc);
    else snprintf(msg, sizeof msg, "[perf] frame interpolation off: game thread placed as before");
    log_line(msg);
}

int64_t last_busiest_ns() { return g_last_busiest.load(std::memory_order_relaxed); }

void perf_hint_frame(int framesPerStep, bool frameLate) {
    std::lock_guard<std::mutex> lk(g_hint_mu);
    game_fast_cores(framesPerStep > 1 && core_mode() == 0);
    if (!adpf_load()) {
        big_cores_decide(false);
        return;
    }
    if (g_hint_tids.empty()) return;
    // CPU time of each thread since the last frame; drop threads that have exited
    int64_t busiest = 0;
    int32_t busiestTid = 0;
    for (size_t i = 0; i < g_hint_tids.size();) {
        uint64_t now = tid_cpu_ns(g_hint_tids[i]);
        if (!now) {
            g_hint_tids.erase(g_hint_tids.begin() + i);
            g_hint_cpu.erase(g_hint_cpu.begin() + i);
            g_hint_changed = true;
            continue;
        }
        if (g_hint_cpu[i]) {
            int64_t dt = (int64_t)(now - g_hint_cpu[i]);
            if (dt > busiest) {
                busiest = dt;
                busiestTid = g_hint_tids[i];
            }
        }
        g_hint_cpu[i] = now;
        i++;
    }
    if (!g_adpf.session) {
        APerformanceHintManager* m = g_adpf.getManager();
        g_adpf.currentNs = g_adpf.targetNs;
        g_adpf.session = m ? g_adpf.createSession(m, g_hint_tids.data(), g_hint_tids.size(), g_adpf.targetNs) : nullptr;
        if (!g_adpf.session) {
            log_line("[perf] performance hint session refused");
            g_adpf.ok = false;
            g_adpf.failed = true;
            big_cores_decide(false);
            return;
        }
        big_cores_decide(true);
        char msg[96];
        snprintf(msg, sizeof msg, "[perf] performance hint session: %zu threads, target %.1f ms", g_hint_tids.size(),
                 g_adpf.targetNs / 1e6);
        log_line(msg);
        g_hint_changed = false;
        return;
    }
    if (g_hint_changed && g_adpf.setThreads) g_adpf.setThreads(g_adpf.session, g_hint_tids.data(), g_hint_tids.size());
    // Frame interpolation shows framesPerStep frames per 30 Hz step: the target per frame is that much
    // shorter. Keep tighter headroom at >= 60 fps and tighten further while frames miss deadline so
    // big.LITTLE / MediaTek DVFS doesn't downclock performance cores mid-pipeline.
    static const bool customTarget = getenv("WWHD_PERF_HINT_MS") != nullptr;
    const int fpsDiv = std::max(1, framesPerStep);
    static int boostFrames = 0;
    if (fpsDiv <= 1) boostFrames = 0;
    else if (frameLate) boostFrames = 600;
    else if (boostFrames > 0) boostFrames--;
    // Hold a steady, tight target at >= 60 fps instead of cycling back up every 3 s and forcing
    // MediaTek / EAS PowerHAL to wait for another late frame before raising clocks again.
    const int64_t target = customTarget
        ? g_adpf.targetNs / fpsDiv
        : fpsDiv > 1
            ? std::max<int64_t>(2500000, (g_adpf.targetNs * (boostFrames > 0 ? 2 : 9)) / ((boostFrames > 0 ? 5 : 20) * fpsDiv))
            : g_adpf.targetNs / fpsDiv;
    static bool prevBoost = false;
    const bool curBoost = boostFrames > 0;
    if (target != g_adpf.currentNs) {
        int r = g_adpf.updateTarget ? g_adpf.updateTarget(g_adpf.session, target) : -1;
        if (verbose_log() || curBoost == prevBoost) {
            char msg[96];
            snprintf(msg, sizeof msg, "[perf] performance hint target %.1f ms%s (%d)", target / 1e6, r == 0 ? "" : " refused", r);
            log_line(msg);
        }
        g_adpf.currentNs = target;  // (refused: not asked again)
    }
    prevBoost = curBoost;
    g_hint_changed = false;
    // During frame interpolation, alternating hold frames do far less CPU work than logic frames.
    // Reporting raw hold-frame CPU time tricks big.LITTLE / MediaTek DVFS into downclocking Prime
    // and Performance cores right before the next heavy frame. Smooth over a short multi-frame window
    // and maintain a steady floor above target during active play so clocks do not droop mid-scene.
    static int64_t busiestHist[16]{};
    static uint32_t busiestIdx = 0;
    static int prevFpsDiv = 1;
    if (fpsDiv != prevFpsDiv) {
        memset(busiestHist, 0, sizeof(busiestHist));
        busiestIdx = 0;
        prevFpsDiv = fpsDiv;
    }
    const uint32_t win = fpsDiv > 1 ? (uint32_t)std::clamp(fpsDiv * 8, 2, 16) : 1u;
    busiestHist[busiestIdx++ % win] = busiest;
    int64_t reportedActual = busiest;
    if (win > 1 && busiest > 0) {
        for (uint32_t i = 0; i < win; i++) reportedActual = std::max(reportedActual, busiestHist[i]);
    }
    if (boostFrames > 0 && reportedActual > 0) {
        int64_t boostFloor = target + target / 2;
        if (reportedActual < boostFloor) reportedActual = boostFloor;
    } else if (fpsDiv > 1 && reportedActual > target / 2) {
        int64_t steadyFloor = target + target / 4;
        if (reportedActual < steadyFloor) reportedActual = steadyFloor;
    }
    if (reportedActual > 0) g_adpf.reportActual(g_adpf.session, reportedActual);
    g_last_busiest = busiest;
    static const bool logIt = getenv("WWHD_PERF_LOG") != nullptr;
    static int64_t sum = 0, n = 0;
    static int32_t lastPeakTid = 0;
    static int64_t peakNs = 0;
    if (!logIt && !verbose_log()) return;
    sum += busiest;
    if (busiest >= peakNs && busiestTid > 0) {
        peakNs = busiest;
        lastPeakTid = busiestTid;
    }
    if (++n == 300) {
        char comm[32] = "?";
        if (lastPeakTid > 0) {
            char path[64];
            snprintf(path, sizeof path, "/proc/self/task/%d/comm", lastPeakTid);
            if (FILE* f = fopen(path, "r")) {
                if (fgets(comm, sizeof comm, f)) {
                    size_t len = strlen(comm);
                    while (len > 0 && (comm[len - 1] == '\n' || comm[len - 1] == '\r')) comm[--len] = 0;
                }
                fclose(f);
            }
        }
        char msg[144];
        snprintf(msg, sizeof msg, "[perf] hint: busiest %.1f ms/frame (%s), target %.1f ms%s", sum / 300 / 1e6, comm,
                 g_adpf.currentNs / 1e6, boostFrames > 0 ? " [boost]" : "");
        log_line(msg);
        sum = n = 0;
        peakNs = 0;
        lastPeakTid = 0;
    }
}

static void perf_hint_add_thread() {
    const int32_t tid = (int32_t)syscall(SYS_gettid);
    std::lock_guard<std::mutex> lk(g_hint_mu);
    for (int32_t t : g_hint_tids)
        if (t == tid) return;
    g_hint_tids.push_back(tid);
    g_hint_cpu.push_back(0);
    g_hint_changed = true;
}
// A new thread inherits its creator's affinity: threads the game or render thread starts (game
// threads, shader compiles, the frame generation present thread) would crowd the big cores.
static void drop_inherited_big_cores() {
    if (!g_pinned_any.load(std::memory_order_relaxed)) return;
    cpu_set_t all;
    CPU_ZERO(&all);
    for (int c = 0, n = (int)sysconf(_SC_NPROCESSORS_CONF); c < n && c < CPU_SETSIZE; c++) CPU_SET(c, &all);
    sched_setaffinity(0, sizeof all, &all);
}

void prefer_big_cores(bool game) {
    perf_hint_add_thread();
    std::lock_guard<std::mutex> lk(g_hint_mu);
    std::lock_guard<std::mutex> alk(g_affinity_mu);
    const int32_t tid = (int32_t)syscall(SYS_gettid);
    if (game) g_game_tid = tid;
    g_big_tids.push_back(tid);
    if (g_big_state == 1) big_cores_apply(tid);
}
#else
void perf_hint_frame(int, bool) {}
int64_t last_busiest_ns() { return 0; }
void prefer_big_cores(bool) {}
#endif

// Core placement preference (0 automatic, 1 performance cores, 2 prime core for render, 3 prime core for game).
static std::atomic<int> g_core_mode{getenv("WWHD_CORE_MODE") ? atoi(getenv("WWHD_CORE_MODE")) : 0};
void set_core_mode(int m) { g_core_mode = std::clamp(m, 0, 3); }
int core_mode() { return g_core_mode; }

#ifdef __ANDROID__
namespace {
struct CoreSets {
    cpu_set_t all, prime, perf, big, perfRender, perfRecord;
    int nPrime = 0, nPerf = 0, nBig = 0;
    bool clusters = false, hasPerfSplit = false;
};
const CoreSets& core_sets() {
    static CoreSets c = [] {
        CoreSets r;
        long freq[64] = {}, best = 0, low = 0;
        int n = 0;
        for (; n < 64; n++) {
            char path[96];
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", n);
            FILE* f = fopen(path, "r");
            if (!f) break;
            if (fscanf(f, "%ld", &freq[n]) != 1) freq[n] = 0;
            fclose(f);
            best = std::max(best, freq[n]);
            low = n == 0 ? freq[n] : std::min(low, freq[n]);
        }
        CPU_ZERO(&r.all);
        CPU_ZERO(&r.prime);
        CPU_ZERO(&r.perf);
        CPU_ZERO(&r.big);
        CPU_ZERO(&r.perfRender);
        CPU_ZERO(&r.perfRecord);
        int perfIds[64] = {};
        for (int i = 0; i < n; i++) {
            CPU_SET(i, &r.all);
            if (freq[i] != low) { CPU_SET(i, &r.big); r.nBig++; }
            if (freq[i] == best) { CPU_SET(i, &r.prime); r.nPrime++; }
            else if (freq[i] != low) {
                CPU_SET(i, &r.perf);
                perfIds[r.nPerf++] = i;
            }
        }
        r.clusters = best > 0 && r.nPrime < n;
        if (r.nPerf >= 2) {
            // Pin Render and Record onto separate fixed performance cores so the scheduler stops bouncing
            // them across the cluster and leaves any remaining performance core(s) free for the GPU driver.
            CPU_SET(perfIds[r.nPerf - 1], &r.perfRender);
            CPU_SET(perfIds[r.nPerf - 2], &r.perfRecord);
            r.hasPerfSplit = true;
        }
        if (r.nPerf == 0) { r.perf = r.prime; r.nPerf = r.nPrime; }
        return r;
    }();
    return c;
}
}  // namespace
#endif

namespace {
std::atomic<int> g_role_cpu[3]{{-1}, {-1}, {-1}};

void apply_thread_role(CoreRole role) {
#ifdef __ANDROID__
    const CoreSets& c = core_sets();
    if (!c.clusters) return;
    static std::atomic<pid_t> g_role_tids[3]{{0}, {0}, {0}};
    const pid_t tid = (pid_t)syscall(SYS_gettid);
    g_role_tids[(int)role].store(tid, std::memory_order_relaxed);
    static const bool renderLittle = getenv("WWHD_RENDER_LITTLE") != nullptr;
    static const bool perfSplitAllowed = !getenv("WWHD_RENDER_SPLIT") || atoi(getenv("WWHD_RENDER_SPLIT")) != 0;
    const bool fast = g_game_fast.load(std::memory_order_relaxed);
    const int mode = g_core_mode.load(std::memory_order_relaxed);
    const bool bigAllowed = big_cores_mode() != 0 && c.nBig > 0;
    const bool splitPrimePerf = fast && bigAllowed && c.nPrime > 0 && c.nPerf >= 2 && c.nPrime < c.nBig;
    static thread_local int appliedMode = -1;
    static thread_local const cpu_set_t* appliedWant = nullptr;
    const cpu_set_t* want = &c.all;
    if (mode == 0) {
        if (role == CoreRole::Game) {
            want = fast ? &c.prime : bigAllowed ? &c.big : &c.all;
        } else if (role == CoreRole::Render) {
            want = (!renderLittle && bigAllowed)
                       ? (splitPrimePerf ? (perfSplitAllowed && c.hasPerfSplit ? &c.perfRender : &c.perf) : &c.big)
                       : &c.all;
        } else {
            want = bigAllowed ? (splitPrimePerf ? (perfSplitAllowed && c.hasPerfSplit ? &c.perfRecord : &c.perf) : &c.big)
                              : &c.all;
        }
    } else if (mode == 1) {
        want = &c.perf;
    } else if (mode == 2) {
        want = (role == CoreRole::Render) ? &c.prime : &c.perf;
    } else if (mode == 3) {
        want = (role == CoreRole::Game) ? &c.prime : &c.perf;
    }
    std::lock_guard<std::mutex> alk(g_affinity_mu);
    cpu_set_t now;
    bool same = sched_getaffinity(0, sizeof now, &now) == 0 && CPU_EQUAL(&now, want);
    if (same && appliedMode == mode && appliedWant == want) return;
    g_pinned_any = true;
    if (!same && sched_setaffinity(0, sizeof *want, want) != 0) return;
    if (appliedMode != mode || appliedWant != want) {
        const char* rname = role == CoreRole::Game ? "game" : role == CoreRole::Render ? "render" : "record";
        const char* where = want == &c.prime         ? "the prime core"
                          : want == &c.perfRender  ? "dedicated performance core (render)"
                          : want == &c.perfRecord  ? "dedicated performance core (record)"
                          : want == &c.perf        ? "the performance cores"
                          : want == &c.big         ? "the big cores"
                                                   : "every core";
        char msg[96];
        snprintf(msg, sizeof msg, "[platform] %s thread on %s", rname, where);
        log_line(msg);
    }
    appliedMode = mode;
    appliedWant = want;
    if (want == &c.all) return;
    // Driver threads spawned from the render/record thread inherit affinity: restore all cores for siblings.
    if (DIR* d = opendir("/proc/self/task")) {
        const pid_t gameTid = g_role_tids[0].load(std::memory_order_relaxed);
        const pid_t renderTid = g_role_tids[1].load(std::memory_order_relaxed);
        const pid_t recordTid = g_role_tids[2].load(std::memory_order_relaxed);
        auto isManaged = [&](pid_t t) {
            if (t == tid || t == gameTid || t == renderTid || t == recordTid) return true;
            for (int32_t bt : g_big_tids)
                if (t == bt) return true;
            return false;
        };
        while (dirent* e = readdir(d)) {
            pid_t t = (pid_t)atoi(e->d_name);
            cpu_set_t a;
            if (t <= 0 || isManaged(t) || sched_getaffinity(t, sizeof a, &a) != 0 || CPU_EQUAL(&a, &c.all)) continue;
            if (CPU_EQUAL(&a, want) || CPU_EQUAL(&a, &c.big) || CPU_EQUAL(&a, &c.perf) || CPU_EQUAL(&a, &c.prime) ||
                CPU_EQUAL(&a, &c.perfRender) || CPU_EQUAL(&a, &c.perfRecord))
                sched_setaffinity(t, sizeof c.all, &c.all);
        }
        closedir(d);
    }
#else
    (void)role;
#endif
}
}  // namespace

void apply_thread_cores(bool render) {
    apply_thread_role(render ? CoreRole::Render : CoreRole::Game);
}

void apply_record_cores() {
    apply_thread_role(CoreRole::Record);
}

void note_thread_cpu(CoreRole role) {
#ifdef __ANDROID__
    int c = sched_getcpu();
    if (c >= 0) g_role_cpu[(int)role].store(c, std::memory_order_relaxed);
#else
    (void)role;
#endif
}

void format_thread_cpus(char* buf, int size) {
    snprintf(buf, size, "G:%d,R:%d,C:%d",
             g_role_cpu[0].load(std::memory_order_relaxed),
             g_role_cpu[1].load(std::memory_order_relaxed),
             g_role_cpu[2].load(std::memory_order_relaxed));
}

void set_thread_high_priority(bool joinPerfHint) {
#ifdef __ANDROID__
    if (joinPerfHint) perf_hint_add_thread();
#else
    (void)joinPerfHint;
#endif
    if (getenv("WWHD_NO_QOS")) return;
#ifdef __APPLE__
    // keep guest threads on performance cores: the default QoS lets macOS park them on efficiency
    // cores, which showed up as the main thread holding its core without getting CPU time
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#else
    // Android's THREAD_PRIORITY_URGENT_DISPLAY; the scheduler favours big cores for low nice values.
    // Fails quietly where the app may not raise priorities.
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), -8);
#endif
}

uint64_t thread_cpu_us(pthread_t t) {
#ifdef __APPLE__
    mach_port_t port = pthread_mach_thread_np(t);
    thread_basic_info_data_t info;
    mach_msg_type_number_t cnt = THREAD_BASIC_INFO_COUNT;
    if (thread_info(port, THREAD_BASIC_INFO, (thread_info_t)&info, &cnt) != KERN_SUCCESS) return 0;
    return (uint64_t)info.user_time.seconds * 1000000 + info.user_time.microseconds +
           (uint64_t)info.system_time.seconds * 1000000 + info.system_time.microseconds;
#else
    clockid_t cid;
    timespec ts;
    if (pthread_getcpuclockid(t, &cid) != 0 || clock_gettime(cid, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
#endif
}

bool map_fixed(void* addr, size_t size) {
#ifdef __APPLE__
    mach_vm_address_t a = (mach_vm_address_t)addr;
    return mach_vm_allocate(mach_task_self(), &a, size, VM_FLAGS_FIXED) == KERN_SUCCESS;
#else
    // MAP_FIXED_NOREPLACE fails instead of clobbering an existing mapping; kernels older than 4.17
    // treat it as a hint, so the result is checked as well. NORESERVE: only touched pages count.
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
    void* p = mmap(addr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == MAP_FAILED) return false;
    if (p != addr) {
        munmap(p, size);
        return false;
    }
    return true;
#endif
}

namespace {
// lines of a /proc file, and the number after a "Key:" in it (-1 if missing); no allocation
long proc_lines(const char* path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    char b[4096];
    long n = 0;
    ssize_t r;
    while ((r = read(fd, b, sizeof b)) > 0)
        for (ssize_t i = 0; i < r; i++) n += b[i] == '\n';
    close(fd);
    return n;
}
long proc_value(const char* path, const char* key) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    char b[4096];
    ssize_t r = read(fd, b, sizeof b - 1);
    close(fd);
    if (r <= 0) return -1;
    b[r] = 0;
    const size_t kl = strlen(key);
    for (char* p = b; *p; p++) {
        if ((p == b || p[-1] == '\n') && !strncmp(p, key, kl)) {
            p += kl;
            while (*p == ' ' || *p == '\t' || *p == ':') p++;
            return strtol(p, nullptr, 10);
        }
    }
    return -1;
}
}  // namespace

int process_numbers(char* buf, int size) {
    long maps = proc_lines("/proc/self/maps"), limit = proc_value("/proc/sys/vm/max_map_count", "");
    long threads = proc_value("/proc/self/status", "Threads"), rss = proc_value("/proc/self/status", "VmRSS"),
         vsz = proc_value("/proc/self/status", "VmSize");
    char lim[40];
    if (limit > 0) snprintf(lim, sizeof lim, "limit %ld", limit);
    else snprintf(lim, sizeof lim, "limit not readable, usually 65530");  // apps may not read it (SELinux)
    int n = snprintf(buf, size, "%ld memory mappings (%s), %ld threads, RSS %ld MB, address space %ld MB", maps, lim, threads,
                     rss < 0 ? -1 : rss / 1024, vsz < 0 ? -1 : vsz / 1024);
    return n < 0 ? 0 : std::min(n, size - 1);
}

namespace {
std::atomic<bool> g_verbose_log{getenv("WWHD_VERBOSE_LOG") != nullptr};

constexpr size_t kLogSlots = 1024;
constexpr size_t kLogLineMax = 384;
constexpr uint64_t kSessionRotateBytes = 6u << 20;

struct LogSlot {
    std::atomic<uint8_t> state{0};  // 0: free, 1: writing, 2: ready
    uint16_t len = 0;
    uint64_t seq = 0;
    char text[kLogLineMax];
};

LogSlot g_log_ring[kLogSlots];
std::atomic<uint64_t> g_log_head{0};
std::atomic<uint64_t> g_log_tail_hint{0};
std::atomic<bool> g_log_active{false};
std::atomic<bool> g_log_in_crash{false};
std::atomic<int> g_session_fd{-1};
sem_t g_log_sem;
timespec g_log_t0{};
char g_session_cur_path[512]{};
char g_session_prev_path[512]{};

void write_all_fd(int fd, const char* data, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, data + off, n - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
}

void session_log_writer() {
    set_thread_name("wwhd-log");
    uint64_t tail = 0;
    uint64_t written = 0;
    while (!g_log_in_crash.load(std::memory_order_acquire)) {
        timespec ts{};
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 200000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        sem_timedwait(&g_log_sem, &ts);
        if (g_log_in_crash.load(std::memory_order_acquire)) break;
        const uint64_t head = g_log_head.load(std::memory_order_acquire);
        while (tail < head && !g_log_in_crash.load(std::memory_order_acquire)) {
            LogSlot& s = g_log_ring[tail % kLogSlots];
            uint8_t st = s.state.load(std::memory_order_acquire);
            if (st == 1) {
                for (int spin = 0; spin < 64 && st == 1; spin++) {
                    std::this_thread::yield();
                    st = s.state.load(std::memory_order_acquire);
                }
            }
            if (st == 2 && s.seq == tail) {
                int fd = g_session_fd.load(std::memory_order_relaxed);
                if (fd >= 0 && s.len > 0) {
                    write_all_fd(fd, s.text, s.len);
                    written += s.len;
                    if (written >= kSessionRotateBytes && g_session_prev_path[0]) {
                        const char note[] = "--- session log rotated at 6 MiB ---\n";
                        write_all_fd(fd, note, sizeof(note) - 1);
                        rename(g_session_cur_path, g_session_prev_path);
                        int nextFd = open(g_session_cur_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
                        if (nextFd >= 0) {
                            g_session_fd.store(nextFd, std::memory_order_release);
                            close(fd);
                            written = 0;
                        }
                    }
                }
                s.state.store(0, std::memory_order_release);
            }
            tail++;
            g_log_tail_hint.store(tail, std::memory_order_relaxed);
        }
    }
}
}  // namespace

void set_verbose_log(bool on) { g_verbose_log.store(on, std::memory_order_relaxed); }
bool verbose_log() { return g_verbose_log.load(std::memory_order_relaxed); }

void init_session_log(const char* capturesDir) {
    static std::atomic<bool> once{false};
    if (!capturesDir || !*capturesDir || strlen(capturesDir) > 450) return;
    if (once.exchange(true, std::memory_order_acq_rel)) return;
    mkdir(capturesDir, 0755);
    snprintf(g_session_cur_path, sizeof g_session_cur_path, "%s/session_current.log", capturesDir);
    snprintf(g_session_prev_path, sizeof g_session_prev_path, "%s/session_prev.log", capturesDir);
    struct stat st{};
    if (stat(g_session_cur_path, &st) == 0 && st.st_size > 0) rename(g_session_cur_path, g_session_prev_path);
    int fd = open(g_session_cur_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return;
    sem_init(&g_log_sem, 0, 0);
    clock_gettime(CLOCK_MONOTONIC, &g_log_t0);
    g_session_fd.store(fd, std::memory_order_release);
    g_log_active.store(true, std::memory_order_release);
    std::thread(session_log_writer).detach();
    log_line("[log] session log initialized");
}

void log_flush_signal_safe() {
    g_log_in_crash.store(true, std::memory_order_release);
    int fd = g_session_fd.load(std::memory_order_acquire);
    if (fd < 0) return;
    uint64_t tail = g_log_tail_hint.load(std::memory_order_relaxed);
    const uint64_t head = g_log_head.load(std::memory_order_acquire);
    if (head > tail + kLogSlots) tail = head - kLogSlots;
    for (uint64_t i = tail; i < head; i++) {
        LogSlot& s = g_log_ring[i % kLogSlots];
        if (s.state.load(std::memory_order_acquire) == 2 && s.len > 0) {
            write_all_fd(fd, s.text, s.len);
            s.state.store(0, std::memory_order_release);
        }
    }
    fsync(fd);
}

void log_line(const char* line) {
    if (!line) return;
    if (!g_log_in_crash.load(std::memory_order_relaxed)) {
#ifdef __ANDROID__
        __android_log_write(ANDROID_LOG_INFO, "wwhd", line);
#endif
        fputs(line, stderr);
        fputc('\n', stderr);
    }
    if (!g_log_active.load(std::memory_order_acquire) || g_log_in_crash.load(std::memory_order_acquire)) return;
    uint64_t ticket = g_log_head.fetch_add(1, std::memory_order_acq_rel);
    LogSlot& s = g_log_ring[ticket % kLogSlots];
    uint8_t expected = 0;
    if (!s.state.compare_exchange_strong(expected, 1, std::memory_order_acquire)) return;
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    long sec = (long)(now.tv_sec - g_log_t0.tv_sec);
    long msec = (now.tv_nsec - g_log_t0.tv_nsec) / 1000000L;
    if (msec < 0) {
        sec -= 1;
        msec += 1000;
    }
    if (sec < 0) {
        sec = 0;
        msec = 0;
    }
    int n = snprintf(s.text, kLogLineMax - 1, "[%02ld:%02ld.%03ld] ", sec / 60, sec % 60, msec);
    if (n < 0 || n >= (int)(kLogLineMax - 1)) n = 0;
    size_t out = (size_t)n;
    for (const char* p = line; *p && out + 1 < kLogLineMax - 1; p++) {
        char c = *p;
        if (c == '\n' || c == '\r') c = ' ';
        s.text[out++] = c;
    }
    s.text[out++] = '\n';
    s.len = (uint16_t)out;
    s.seq = ticket;
    s.state.store(2, std::memory_order_release);
    sem_post(&g_log_sem);
}

#ifndef __APPLE__
namespace {
struct UnwindState {
    void** frames;
    int n, max;
};
_Unwind_Reason_Code unwind_cb(struct _Unwind_Context* ctx, void* arg) {
    auto* s = (UnwindState*)arg;
    uintptr_t pc = _Unwind_GetIP(ctx);
    if (pc && s->n < s->max) s->frames[s->n++] = (void*)pc;
    return s->n < s->max ? _URC_NO_REASON : _URC_END_OF_STACK;
}
}  // namespace
#endif

void print_backtrace(int fd) {
    void* frames[64];
#ifdef __APPLE__
    int nf = backtrace(frames, 64);
    backtrace_symbols_fd(frames, nf, 2);
#else
    UnwindState s{frames, 0, 64};
    _Unwind_Backtrace(unwind_cb, &s);
    for (int i = 0; i < s.n; i++) {
        Dl_info info{};
        char buf[512];
        int len;
        uint32_t gf, off;
        if (crash_info::guest_function((uintptr_t)frames[i], &gf, &off)) {
            len = snprintf(buf, sizeof buf, "  #%02d %p game function %08X+%#x\n", i, frames[i], gf, off);
        } else if (dladdr(frames[i], &info) && info.dli_fname) {
            // the library's name only: Android's install folders have names unique to each install
            const char* lib = strrchr(info.dli_fname, '/');
            len = snprintf(buf, sizeof buf, "  #%02d %p %s+%#lx (%s)\n", i, frames[i], info.dli_sname ? info.dli_sname : "?",
                           (unsigned long)((uintptr_t)frames[i] - (uintptr_t)(info.dli_saddr ? info.dli_saddr : info.dli_fbase)),
                           lib ? lib + 1 : info.dli_fname);
        }
        else
            len = snprintf(buf, sizeof buf, "  #%02d %p\n", i, frames[i]);
#ifdef __ANDROID__
        __android_log_write(ANDROID_LOG_ERROR, "wwhd", buf);
#endif
        write(2, buf, len);
        if (fd >= 0) write(fd, buf, len);
    }
#endif
}

static std::mutex g_pause_mutex;
static std::condition_variable g_pause_cv;
static std::atomic<bool> g_game_paused{false};

void set_game_paused(bool paused) {
    static const bool keepRunning = getenv("WWHD_BACKGROUND_RUN") && atoi(getenv("WWHD_BACKGROUND_RUN"));
    if (keepRunning) return;
    {
        std::lock_guard<std::mutex> lk(g_pause_mutex);
        g_game_paused.store(paused, std::memory_order_relaxed);
    }
    g_pause_cv.notify_all();
}

void wait_while_game_paused(bool log) {
    if (!g_game_paused.load(std::memory_order_relaxed)) return;
    auto t0 = std::chrono::steady_clock::now();
    {
        std::unique_lock<std::mutex> lk(g_pause_mutex);
        g_pause_cv.wait(lk, [] { return !g_game_paused.load(std::memory_order_relaxed); });
    }
    if (!log) return;
    char line[96];
    snprintf(line, sizeof line, "[app] game paused in the background for %.1f s",
             std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    log_line(line);
}

}  // namespace platform
