#include <pthread.h>
#include <condition_variable>
#include <deque>
// GX2 core: command execution, display lists, context states, draws, clears,
// copies and presentation.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "gx2.h"
#include "gx2_cmd.h"
#include "gx2_regs.h"
#include "gx2_texture_regs.h"
#include "platform.h"
#include "runtime.h"
#include "../no_destroy.h"
#include "../aspect.h"
#ifdef __ANDROID__
#include "android/display_vsync.h"
#endif
#include <map>
#include <unistd.h>
#include <dirent.h>
#include "mem_writes.h"

using namespace Latte;

#ifdef __ANDROID__
namespace gfx::rp {  // 60 fps (generated), vk/reproj.cpp
void layout_root(const uint32_t* regs, bool tv);
void note_camera(const float eye[3], const float center[3], const float up[3], float fovy, float znear, float zfar);
}  // namespace gfx::rp
#endif

namespace gx2 {

// ---------------------------------------------------------------- register file and context states
static uint32 g_regs[kNumRegs];
static uint32* g_shadow = nullptr;  // register copy of the active GX2ContextState
static std::unordered_map<uint32, std::vector<uint32>> g_contexts;
// Register blocks ever written (in g_regs or any context). Every other block is zero everywhere, so
// a context switch copies only these instead of the whole 256 KiB register file.
constexpr uint32 kRegBlock = 64;
static bool g_reg_touched[kNumRegs / kRegBlock];
static std::vector<uint16_t> g_reg_blocks;
static void touch_regs_slow(uint32 first, uint32 n) {
    for (uint32 b = first / kRegBlock, e = (first + n - 1) / kRegBlock; b <= e && b < kNumRegs / kRegBlock; b++)
        if (!g_reg_touched[b]) {
            g_reg_touched[b] = true;
            g_reg_blocks.push_back((uint16_t)b);
        }
}
__attribute__((always_inline)) static inline void touch_regs(uint32 first, uint32 n) {
    if (!n) return;
    uint32 b = first / kRegBlock;  // (mostly one block, touched long ago)
    if (b == (first + n - 1) / kRegBlock && b < kNumRegs / kRegBlock && g_reg_touched[b]) return;
    touch_regs_slow(first, n);
}
static void touch_all_regs() { touch_regs(0, kNumRegs); }
static std::recursive_mutex g_exec_mutex;

uint32* regs() { return g_regs; }

// Register writes that can change how shaders are translated bump g_shader_state_gen; the
// renderer reuses its last shader lookup while it is unchanged. Uniforms, uniform/vertex buffer
// addresses and rewrites of an identical value don't count.
extern "C" { uint64_t g_shader_state_gen = 1; }
// any register change outside shader_irrelevant (the draw fast path in vk_draw.cpp: the shader
// filter leaves out texture addresses and the like, which a draw must resolve again)
extern "C" { uint64_t g_draw_state_gen = 1; }
// bumped on ALU uniform constant register writes per stage (0: PS 0..0x3FF, 1: VS 0x400..0xFFF)
extern "C" {
uint64_t g_alu_gen[2] = {1, 1};
uint64_t g_alu_blk_gen[2][64] = {};
}
static inline void bump_all_alu_gen() {
    g_alu_gen[0]++;
    g_alu_gen[1]++;
    for (int s = 0; s < 2; s++)
        for (int b = 0; b < 64; b++) g_alu_blk_gen[s][b]++;
}

static bool shader_irrelevant(uint32 reg) {
    if (reg >= mmSQ_ALU_CONSTANT0_0 && reg < mmSQ_ALU_CONSTANT0_0 + 0x1000) return true;
    for (uint32 base : {(uint32)mmSQ_VTX_UNIFORM_BLOCK_START, (uint32)mmSQ_PS_UNIFORM_BLOCK_START, (uint32)mmSQ_GS_UNIFORM_BLOCK_START})
        if (reg >= base && reg < base + 7 * 16) return true;
    if (reg >= mmSQ_VTX_ATTRIBUTE_BLOCK_START && reg < mmSQ_VTX_ATTRIBUTE_BLOCK_START + 7 * 16) {
        uint32 w = (reg - mmSQ_VTX_ATTRIBUTE_BLOCK_START) % 7;
        return w != 2;  // word 2 holds the stride
    }
    return false;
}

// The renderer may name exactly the register changes that alter its shader key (vk_draw.cpp);
// without a filter every register outside shader_irrelevant counts (the Metal renderer).
extern "C" { bool (*g_shader_reg_filter)(uint32 reg, uint32 oldv, uint32 newv) = nullptr; }
// ... and which registers it needs to look at (by register: kShaderRegNever, kShaderRegAlways, or
// kShaderRegCheck = ask the filter); null: ask the filter for every register
extern "C" { const uint8_t* g_shader_reg_kind = nullptr; }
// ... and is told after a register command changed any of those (first, count: the command's range;
// g_regs holds the new values), so it can keep its own summary of them up to date
extern "C" { void (*g_shader_regs_changed)(uint32 first, uint32 n) = nullptr; }
// bumped when registers change other than through register commands (a context loaded, a save
// state): the renderer's summary is to be rebuilt
extern "C" { uint64_t g_shader_bulk_gen = 1; }
// shader_irrelevant by register (looked up per changed register instead of the range checks)
static uint8_t g_irrelevant[kNumRegs];
static const bool g_irrelevant_filled = [] {
    for (uint32 r = 0; r < kNumRegs; r++) g_irrelevant[r] = shader_irrelevant(r);
    return true;
}();

// debug: WWHD_GEN_STATS=1 counts what bumps g_shader_state_gen (logged with the frame line)
static const bool g_gen_stats = getenv("WWHD_GEN_STATS") != nullptr;
static uint64_t g_gen_ctx = 0, g_gen_ctx_calls = 0, g_gen_regs = 0;
static std::unordered_map<uint32, uint64_t> g_gen_by_reg;

// register writes: copies of a few words mostly (display lists set registers in groups of 1-6), so
// short ones copy inline instead of calling memcpy
__attribute__((always_inline)) static inline void copy_words(uint32* d, const uint32* v, uint32 n) {
    if (n > 8) {
        memcpy(d, v, n * 4);
        return;
    }
    switch (n) {  // (a loop would become a memcpy call again)
    case 8: d[7] = v[7]; [[fallthrough]];
    case 7: d[6] = v[6]; [[fallthrough]];
    case 6: d[5] = v[5]; [[fallthrough]];
    case 5: d[4] = v[4]; [[fallthrough]];
    case 4: d[3] = v[3]; [[fallthrough]];
    case 3: d[2] = v[2]; [[fallthrough]];
    case 2: d[1] = v[1]; [[fallthrough]];
    case 1: d[0] = v[0]; [[fallthrough]];
    default: break;
    }
}
// (file scope: no guard check on every call, as a function-local static has)
static const bool g_coarse_gen = getenv("WWHD_COARSE_SHADER_GEN") != nullptr;  // debug: the old rule
// a write that changes a register (from word i on): which generations it bumps, then the copy
__attribute__((noinline)) static void apply_changed(uint32 first, const uint32* v, uint32 n, uint32 i) {
    const bool coarse = g_coarse_gen;
    bool draw = false, shader = false;
    const uint8_t* kind = coarse ? nullptr : g_shader_reg_kind;
    for (; i < n && !(draw && shader); i++) {
        const uint32 r = first + i;
        if (g_regs[r] == v[i] || g_irrelevant[r]) continue;
        draw = true;  // any state a draw resolves (textures, samplers, targets, ...)
        if (shader) continue;
        bool relevant;
        if (!g_shader_reg_filter || coarse) relevant = true;
        else if (kind) relevant = kind[r] == kShaderRegAlways || (kind[r] == kShaderRegCheck && g_shader_reg_filter(r, g_regs[r], v[i]));
        else relevant = g_shader_reg_filter(r, g_regs[r], v[i]);
        if (relevant) {
            shader = true;
            if (g_gen_stats) {
                g_gen_regs++;
                g_gen_by_reg[first + i]++;
            }
        }
    }
    if (shader) g_shader_state_gen++;
    if (draw) g_draw_state_gen++;
    copy_words(&g_regs[first], v, n);
    if (shader && g_shader_regs_changed) g_shader_regs_changed(first, n);
}

// debug (WWHD_GEN_STATS): register commands by kind, size and adjacency to the previous one
static uint64_t g_rs_calls, g_rs_words, g_rs_alu, g_rs_unchanged, g_rs_adjacent, g_rs_small[5], g_rs_prev_end;
static void reg_stats(uint32 first, uint32 n, bool alu, bool unchanged) {
    g_rs_calls++;
    g_rs_words += n;
    g_rs_alu += alu;
    g_rs_unchanged += unchanged;
    g_rs_adjacent += first == g_rs_prev_end;
    g_rs_prev_end = first + n;
    g_rs_small[n <= 1 ? 0 : n <= 2 ? 1 : n <= 4 ? 2 : n <= 8 ? 3 : 4]++;
}

__attribute__((always_inline)) static inline void apply_regs(uint32 first, const uint32* v, uint32 n) {
    if (first + n > kNumRegs) return;
    touch_regs(first, n);
    // uniform constants (most of the register traffic): no draw or shader state, nothing to compare
    if (first >= mmSQ_ALU_CONSTANT0_0 && first + n <= mmSQ_ALU_CONSTANT0_0 + 0x1000) {
        if (n == 0) return;
        uint32* r = &g_regs[first];
        uint32 i = 0;
        while (i < n && r[i] == v[i]) i++;
        if (g_gen_stats) reg_stats(first, n, true, i == n);
        if (g_shadow) copy_words(&g_shadow[first], v, n);
        if (i == n) return;
        uint32 e = n;
        while (e > i + 1 && r[e - 1] == v[e - 1]) e--;
        copy_words(&r[i], v + i, e - i);
        const uint32 off = first - mmSQ_ALU_CONSTANT0_0;
        const uint32 chgOff = off + i, chgEnd = off + e;
        if (chgOff < 0x400) {
            g_alu_gen[0]++;
            const uint32 b0 = chgOff >> 4;
            const uint32 b1 = (std::min<uint32>(chgEnd, 0x400) - 1) >> 4;
            for (uint32 b = b0; b <= b1; b++) g_alu_blk_gen[0][b]++;
        }
        if (chgEnd > 0x400) {
            g_alu_gen[1]++;
            if (chgOff < 0x800) {
                const uint32 s1 = chgOff > 0x400 ? chgOff - 0x400 : 0;
                const uint32 e1 = std::min<uint32>(chgEnd, 0x800) - 0x400;
                const uint32 b0 = s1 >> 4;
                const uint32 b1 = (e1 - 1) >> 4;
                for (uint32 b = b0; b <= b1; b++) g_alu_blk_gen[1][b]++;
            }
        }
        return;
    }
    const uint32* r = &g_regs[first];
    uint32 i = 0;
    while (i < n && r[i] == v[i]) i++;
    if (g_gen_stats) reg_stats(first, n, false, i == n);
    if (i < n) apply_changed(first, v, n, i);
    if (g_shadow) copy_words(&g_shadow[first], v, n);
}

// ---------------------------------------------------------------- display list recording
// Display lists being recorded, one slot per recording thread, found by the thread pointer. A
// thread_local here cost a dynamic TLS lookup per command (in a dlopened library every access goes
// through the TLS resolver): the WorkerMgr worker records nearly all the time, so every emit on
// every thread paid it (~4% of the worker on a Helio G85). A slot is only written by its owner.
// The owners sit apart from the positions: every emit on every thread scans the owners, while the
// recording thread writes its position per command (in one cache line, the line kept moving between
// the cores: ~2% of the worker on a Helio G85).
struct alignas(64) Recording {
    uint32 start = 0, pos = 0, end = 0;
};
constexpr int kMaxRecorders = 16;
alignas(64) static std::atomic<uintptr_t> g_rec_owner[kMaxRecorders];
static Recording g_recs[kMaxRecorders];
alignas(64) static std::atomic<int> g_recording{0};  // slots in use
static std::atomic<int> g_rec_slots{0};  // slots ever claimed (the scan's end)
static inline uintptr_t self_id() {
#if defined(__aarch64__) || defined(__x86_64__)
    return (uintptr_t)__builtin_thread_pointer();
#else
    return (uintptr_t)pthread_self();
#endif
}
static inline Recording* find_rec(uintptr_t id) {
    for (int i = 0, n = g_rec_slots.load(std::memory_order_relaxed); i < n; i++)
        if (g_rec_owner[i].load(std::memory_order_relaxed) == id) return &g_recs[i];
    return nullptr;
}
static inline Recording* recording() {
    if (!g_recording.load(std::memory_order_relaxed)) return nullptr;
    return find_rec(self_id());
}
static Recording* claim_rec() {
    uintptr_t id = self_id();
    if (Recording* r = find_rec(id)) return r;
    for (int i = 0; i < kMaxRecorders; i++) {
        uintptr_t z = 0;
        if (g_rec_owner[i].compare_exchange_strong(z, id)) {
            int n = g_rec_slots.load();
            while (n < i + 1 && !g_rec_slots.compare_exchange_weak(n, i + 1)) {}
            g_recording++;
            return &g_recs[i];
        }
    }
    LOG("[gx2] too many threads recording display lists");
    return nullptr;
}
static void release_rec(Recording* r) {
    r->start = r->pos = r->end = 0;
    g_rec_owner[r - g_recs].store(0);
    g_recording--;
}

static void execute_one(Op op, const uint32* p, uint32 n);

// ---------------------------------------------------------------- render thread
// Like the real GPU, command execution runs asynchronously to the game: GX2 calls append to a
// queue that a render thread turns into GPU work (Metal or Vulkan). WWHD_NO_RENDER_THREAD=1 executes inline.
static const bool g_render_thread = getenv("WWHD_NO_RENDER_THREAD") == nullptr;
// never destroyed (no_destroy.h): detached render thread waits on g_q_cv until process exit
static NoDestroy<std::mutex> g_q_mutex_store;
static std::mutex& g_q_mutex = g_q_mutex_store.value;
static NoDestroy<std::condition_variable> g_q_cv_store, g_q_done_cv_store;
static std::condition_variable& g_q_cv = g_q_cv_store.value;
static std::condition_variable& g_q_done_cv = g_q_done_cv_store.value;
static NoDestroy<std::vector<uint32>> g_q_pending_store, g_q_work_store;
static std::vector<uint32>& g_q_pending = g_q_pending_store.value;
static std::vector<uint32>& g_q_work = g_q_work_store.value;
static bool g_q_waiting = false;
static uint64_t g_fence_issued = 0, g_fence_done = 0;

static void render_thread_main() {
    platform::set_thread_name("GX2 render");
    platform::set_thread_high_priority();
    if (!getenv("WWHD_RENDER_LITTLE")) platform::prefer_big_cores(false);  // test switch: =1 leaves it to the system
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(g_q_mutex);
            g_q_waiting = true;
            g_q_cv.wait(lk, [] { return !g_q_pending.empty(); });
            g_q_waiting = false;
            g_q_work.swap(g_q_pending);
        }
        {
            std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
            gfx::with_autorelease_pool([] { execute(g_q_work.data(), (uint32)g_q_work.size()); });
        }
        g_q_work.clear();
#ifdef __ANDROID__
        platform::apply_thread_cores(true);  // the render thread follows the core setting
#endif
    }
}

// Commands queued since the last completed render_sync that may read guest memory the game can
// rewrite once GX2DrawDone returns (draws, display lists, copies, clears...). The game ends its frame
// with GX2DrawDone, copy to the scan buffers and swap, then GX2DrawDone again: that second wait only
// waited for the render thread to present (0.5 ms, up to 12 ms at 60 fps on a Snapdragon 7+ Gen 3), with nothing
// of the game's left to protect. GX2DrawDone now waits only when such a command is pending.
// WWHD_LAZY_DRAWDONE=0: always (as before).
static bool g_pending_reads = true;  // (under g_q_mutex)
static uint32 g_pending_ops = 0;     // debug (WWHD_TRACE_DRAWDONE): bit per op that set it
static bool reads_guest(Op op) {
    switch (op) {
    case OP_NOP: case OP_SET_REGS: case OP_COPY_TO_SCAN: case OP_SET_CONTEXT: case OP_SET_PROJ_REGS: case OP_FLUSH:
    case OP_DRAW_DONE: case OP_SWAP: case OP_SETUP_CONTEXT: case OP_FENCE: case OP_WARM:
    case OP_INVALIDATE:  // marks surfaces for a check at their next use (a draw, behind a later wait)
        return false;  // their payload carries what they need (or host state only)
    default:
        return true;
    }
}
static std::atomic<uint64_t> g_op_enq_ns{0}, g_op_enq_calls{0}, g_op_enq_notifies{0};
static std::atomic<uint64_t> g_op_inv_ns{0}, g_op_inv_calls{0}, g_op_inv_pages{0};
static std::atomic<uint64_t> g_op_sync_ns{0}, g_op_ubo_ns{0};

static inline uint64_t prof_thread_cpu_ns() {
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void take_out_prof(OutProf& out) {
    out.enq_ns = g_op_enq_ns.exchange(0, std::memory_order_relaxed);
    out.enq_calls = g_op_enq_calls.exchange(0, std::memory_order_relaxed);
    out.enq_notifies = g_op_enq_notifies.exchange(0, std::memory_order_relaxed);
    out.inv_ns = g_op_inv_ns.exchange(0, std::memory_order_relaxed);
    out.inv_calls = g_op_inv_calls.exchange(0, std::memory_order_relaxed);
    out.inv_pages = g_op_inv_pages.exchange(0, std::memory_order_relaxed);
    out.sync_ns = g_op_sync_ns.exchange(0, std::memory_order_relaxed);
    out.ubo_ns = g_op_ubo_ns.exchange(0, std::memory_order_relaxed);
}

static void enqueue2(Op op, bool hasHead, uint32 head, const uint32* payload, uint32 n) {
    static std::once_flag once;
    std::call_once(once, [] { std::thread(render_thread_main).detach(); });
    const bool prof = platform::verbose_log();
    const uint64_t t0 = prof ? prof_thread_cpu_ns() : 0;
    uint32 total = n + (hasHead ? 1 : 0);
    std::lock_guard<std::mutex> lk(g_q_mutex);
    if (reads_guest(op)) {
        g_pending_reads = true;
        g_pending_ops |= 1u << (op & 31);
    }
    size_t at = g_q_pending.size();
    g_q_pending.resize(at + 1 + total);
    uint32* w = g_q_pending.data() + at;
    *w++ = op | (total << 8);
    if (hasHead) *w++ = head;
    memcpy(w, payload, n * 4);
    bool notified = false;
    if (g_q_waiting) { g_q_cv.notify_one(); notified = true; }
    if (prof) {
        g_op_enq_ns.fetch_add(prof_thread_cpu_ns() - t0, std::memory_order_relaxed);
        g_op_enq_calls.fetch_add(1, std::memory_order_relaxed);
        if (notified) g_op_enq_notifies.fetch_add(1, std::memory_order_relaxed);
    }
}
static void enqueue(Op op, const uint32* payload, uint32 n) { enqueue2(op, false, 0, payload, n); }

// how GX2DrawDone waits for the render thread: 0 when queued commands may read guest memory
// (default), 1 one frame behind (previous DrawDone's fence), 2 never
static std::atomic<int> g_drawdone_mode{0};
void set_drawdone_mode(int m) { g_drawdone_mode.store(m, std::memory_order_relaxed); }
int drawdone_mode() { return g_drawdone_mode.load(std::memory_order_relaxed); }

static uint64_t issue_fence() {
    if (!g_render_thread) return 0;
    uint64_t id;
    {
        std::lock_guard<std::mutex> lk(g_q_mutex);
        id = ++g_fence_issued;
        g_pending_reads = false;  // everything queued so far is done once the fence is
    }
    uint32 w = (uint32)id;
    enqueue(OP_FENCE, &w, 1);
    return id;
}
static void wait_fence(uint64_t id) {
    if (!g_render_thread || !id) return;
    std::unique_lock<std::mutex> lk(g_q_mutex);
    g_q_done_cv.wait(lk, [&] { return g_fence_done >= id; });
}

// block the game thread until the render thread has executed everything queued so far
static void render_sync() { wait_fence(issue_fence()); }

// ---------------------------------------------------------------- uniform block snapshotting (async render thread)
// The game rewrites some uniform blocks (notably 0x800-byte light/shadow blocks) in guest memory
// without GX2DrawDone between uses. When the async GX2 render thread lags behind the game thread
// (especially on 60 fps hold passes), OP_DRAW reads overwritten data, causing 1-frame shadow/light
// flicker. Snapshot active uniform blocks into a host-only guest ring buffer before enqueueing.
// WWHD_SNAPSHOT_UBO=0 disables this for A/B testing.
static const bool g_snapshot_ubo = [] { const char* e = getenv("WWHD_SNAPSHOT_UBO"); return !e || atoi(e) != 0; }();
static std::mutex g_ubo_snap_mutex;
static constexpr uint32 kUboRingSize = 16u << 20;  // 16 MiB in host-only guest space (outside save states)
static uint32 g_ubo_ring_base = 0;
static uint32 g_ubo_ring_pos = 0;

struct UboLast { uint32 origAddr = 0, size = 0, snapAddr = 0; };
static constexpr uint32 kUboCacheBuckets = 256;
static constexpr uint32 kUboCacheWindow = 2u << 20;  // max 2 MiB age -> >= 14 MiB safety margin before ring wrap
static UboLast g_ubo_cache[kUboCacheBuckets][2];
static uint8_t g_ubo_cache_rr[kUboCacheBuckets];
static std::vector<std::pair<uint32, uint32>> g_dl_patches[9];  // guarded by g_ubo_snap_mutex, depth <= 8

struct BoundUbo { uint32 regBase = 0, origAddr = 0, size = 0, snapAddr = 0; };
static BoundUbo g_game_ubo[3][16];
static uint64_t g_game_ubo_mask = 0;  // bit (stage * 16 + index)

static std::atomic<uint64_t> g_ubo_snap_copied{0}, g_ubo_snap_reused{0}, g_ubo_snap_bytes{0};
static std::atomic<uint64_t> g_ubo_snap_draw_refresh{0}, g_ubo_snap_dl_patched{0};
static std::atomic<uint64_t> g_ubo_direct_calls{0}, g_ubo_rec_calls{0}, g_ubo_dl_calls{0};
static std::atomic<uint32> g_ubo_dl_max_bytes{0};
static std::atomic<uint64_t> g_ubo_snap_ns{0};

static inline bool is_guest_range(uint32 addr, uint32 size) {
    if (!addr || !size) return false;
    const uint64_t end = (uint64_t)addr + size;
    return (addr >= mem::kMem2Start && end <= mem::kMem2End) ||
           (addr >= mem::kRuntimeStart && end <= mem::kHostStart) ||
           (addr >= mem::kFgBucket && end <= mem::kFgBucket + mem::kFgBucketSize) ||
           (addr >= mem::kMem1 && end <= mem::kMem1 + mem::kMem1Size);
}

static inline bool is_guest_ubo_range(uint32 addr, uint32 size) {
    return size <= 65536 && is_guest_range(addr, size);
}

static inline int ubo_stage_for_base(uint32 base) {
    if (base == mmSQ_VTX_UNIFORM_BLOCK_START) return 0;
    if (base == mmSQ_PS_UNIFORM_BLOCK_START) return 1;
    if (base == mmSQ_GS_UNIFORM_BLOCK_START) return 2;
    return -1;
}

static inline bool decode_ubo_reg(uint32 reg, int& stage, uint32& index) {
    const uint32 bases[3] = {mmSQ_VTX_UNIFORM_BLOCK_START, mmSQ_PS_UNIFORM_BLOCK_START, mmSQ_GS_UNIFORM_BLOCK_START};
    for (int s = 0; s < 3; s++) {
        if (reg >= bases[s] && reg < bases[s] + 7 * 16 && (reg - bases[s]) % 7 == 0) {
            stage = s;
            index = (reg - bases[s]) / 7;
            return true;
        }
    }
    return false;
}

static inline uint32 ubo_alloc_size(uint32 size) {
    uint32 p = 256;
    while (p < size) p <<= 1;
    return p;
}

static uint32 ubo_ring_alloc_locked(uint32 bytes) {
    if (!g_ubo_ring_base) g_ubo_ring_base = mem::host_alloc(kUboRingSize, 0x100);
    uint32 aligned = (bytes + 0xFFu) & ~0xFFu;
    if (g_ubo_ring_pos + aligned > kUboRingSize) {
        g_ubo_ring_pos = 0;
        memset(g_ubo_cache, 0, sizeof g_ubo_cache);
    }
    uint32 dst = g_ubo_ring_base + g_ubo_ring_pos;
    g_ubo_ring_pos += aligned;
    return dst;
}

static uint32 snapshot_ubo_locked(uint32 addr, uint32 size) {
    const uint8_t* src = mem::ptr(addr);
    const uint32 bucket = ((addr >> 4) * 2654435761u) >> 24;
    int staleSlot = -1;
    for (int w = 0; w < 2; w++) {
        const auto& e = g_ubo_cache[bucket][w];
        if (!e.snapAddr || e.snapAddr < g_ubo_ring_base) {
            if (staleSlot < 0) staleSlot = w;
            continue;
        }
        const uint32 off = e.snapAddr - g_ubo_ring_base;
        if (g_ubo_ring_pos < off || (g_ubo_ring_pos - off) > kUboCacheWindow) {
            if (staleSlot < 0) staleSlot = w;
            continue;
        }
        if (e.origAddr == addr && e.size == size &&
            memcmp(mem::ptr(e.snapAddr), src, size) == 0) {
            g_ubo_snap_reused.fetch_add(1, std::memory_order_relaxed);
            return e.snapAddr;
        }
    }
    uint32 allocSz = ubo_alloc_size(size);
    uint32 snap = ubo_ring_alloc_locked(allocSz);
    uint8_t* dst = mem::ptr(snap);
    memcpy(dst, src, size);
    if (allocSz > size) memset(dst + size, 0, allocSz - size);
    uint32 w = (staleSlot >= 0) ? (uint32)staleSlot : (g_ubo_cache_rr[bucket] ^= 1u);
    g_ubo_cache[bucket][w] = {addr, size, snap};
    g_ubo_snap_copied.fetch_add(1, std::memory_order_relaxed);
    g_ubo_snap_bytes.fetch_add(size, std::memory_order_relaxed);
    return snap;
}

static void refresh_bound_ubos_locked() {
    uint64_t mask = g_game_ubo_mask;
    while (mask) {
        int bit = __builtin_ctzll(mask);
        mask &= mask - 1;
        BoundUbo& b = g_game_ubo[bit / 16][bit % 16];
        if (!is_guest_ubo_range(b.origAddr, b.size)) continue;
        if (memcmp(mem::ptr(b.origAddr), mem::ptr(b.snapAddr), b.size) != 0) {
            uint32 snap = snapshot_ubo_locked(b.origAddr, b.size);
            b.snapAddr = snap;
            uint32 w[7] = {snap, b.size - 1, 0, 1, 0, 0, 0xC0000000};
            enqueue2(OP_SET_REGS, true, b.regBase, w, 7);
            g_ubo_snap_draw_refresh.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

static uint32 maybe_patch_dl_ubos_locked(uint32 dlAddr, uint32 dlBytes, int depth = 0) {
    if (depth > 8 || !dlAddr || dlBytes < 4 || dlBytes > (4u << 20) || (dlBytes & 3)) return dlAddr;
    if (!is_guest_range(dlAddr, dlBytes)) return dlAddr;
    const uint32 count = dlBytes / 4;
    const uint32* words = (const uint32*)mem::ptr(dlAddr);
    auto& patches = g_dl_patches[depth];
    patches.clear();
    uint32 i = 0;
    while (i < count) {
        uint32 hdr = words[i];
        Op op = (Op)(hdr & 0xFF);
        uint32 n = hdr >> 8;
        if (op >= OP_COUNT || i + 1 + n > count) return dlAddr;
        if (op == OP_SET_CONTEXT) {
            g_game_ubo_mask = 0;
        } else if (op == OP_SET_REGS && n == 8) {
            int s = 0; uint32 idx = 0;
            if (decode_ubo_reg(words[i + 1], s, idx)) {
                uint32 addr = words[i + 2];
                uint32 sz = words[i + 3] + 1;
                if (is_guest_ubo_range(addr, sz)) {
                    uint32 snap = snapshot_ubo_locked(addr, sz);
                    patches.push_back({i + 2, snap});
                    g_game_ubo[s][idx] = {words[i + 1], addr, sz, snap};
                    g_game_ubo_mask |= 1ull << (s * 16 + idx);
                } else {
                    g_game_ubo_mask &= ~(1ull << (s * 16 + idx));
                }
            }
        } else if (op == OP_CALL && n == 2) {
            uint32 childAddr = words[i + 1];
            uint32 childBytes = words[i + 2];
            uint32 patchedChild = maybe_patch_dl_ubos_locked(childAddr, childBytes, depth + 1);
            if (patchedChild != childAddr) {
                patches.push_back({i + 1, patchedChild});
            }
        }
        i += 1 + n;
    }
    if (patches.empty()) return dlAddr;

    uint32 copyAddr = ubo_ring_alloc_locked(dlBytes);
    uint32* out = (uint32*)mem::ptr(copyAddr);
    memcpy(out, words, dlBytes);
    for (const auto& [off, val] : patches) out[off] = val;
    g_ubo_snap_dl_patched.fetch_add(1, std::memory_order_relaxed);
    return copyAddr;
}

// one command made of a head word (if hasHead) and a payload: written straight into the display
// list being recorded, or queued (no staging copy, set_regs)
__attribute__((noinline)) static void emit2_unrecorded(Op op, bool hasHead, uint32 head, const uint32* payload, uint32 n) {
    uint32 total = n + (hasHead ? 1 : 0);
    if (g_render_thread) {
        if (g_snapshot_ubo) {
            if (op == OP_DRAW || op == OP_DRAW_INDEXED) {
                const bool vlog = platform::verbose_log();
                auto t0 = vlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                std::lock_guard<std::mutex> ulk(g_ubo_snap_mutex);
                refresh_bound_ubos_locked();
                if (vlog) {
                    const uint64_t dns = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
                    g_ubo_snap_ns.fetch_add(dns, std::memory_order_relaxed);
                    g_op_ubo_ns.fetch_add(dns, std::memory_order_relaxed);
                }
                enqueue2(op, hasHead, head, payload, n);
                return;
            }
            if (op == OP_CALL && !hasHead && n == 2) {
                g_ubo_dl_calls.fetch_add(1, std::memory_order_relaxed);
                uint32 prevMax = g_ubo_dl_max_bytes.load(std::memory_order_relaxed);
                while (payload[1] > prevMax && !g_ubo_dl_max_bytes.compare_exchange_weak(prevMax, payload[1], std::memory_order_relaxed)) {}
                const bool vlog = platform::verbose_log();
                auto t0 = vlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                std::lock_guard<std::mutex> ulk(g_ubo_snap_mutex);
                refresh_bound_ubos_locked();
                uint32 p2[2] = {maybe_patch_dl_ubos_locked(payload[0], payload[1]), payload[1]};
                if (vlog) {
                    const uint64_t dns = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
                    g_ubo_snap_ns.fetch_add(dns, std::memory_order_relaxed);
                    g_op_ubo_ns.fetch_add(dns, std::memory_order_relaxed);
                }
                enqueue2(op, false, 0, p2, 2);
                return;
            }
            if (op == OP_SET_CONTEXT) {
                std::lock_guard<std::mutex> ulk(g_ubo_snap_mutex);
                g_game_ubo_mask = 0;
                enqueue2(op, hasHead, head, payload, n);
                return;
            }
        }
        enqueue2(op, hasHead, head, payload, n);
        return;
    }
    std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
    if (!hasHead) {
        execute_one(op, payload, n);
        return;
    }
    std::vector<uint32> buf(total);
    buf[0] = head;
    memcpy(&buf[1], payload, n * 4);
    execute_one(op, buf.data(), total);
}
static inline void emit2(Op op, bool hasHead, uint32 head, const uint32* payload, uint32 n) {
    uint32 total = n + (hasHead ? 1 : 0);
    Recording* r = recording();
    if (!r) {
        emit2_unrecorded(op, hasHead, head, payload, n);
        return;
    }
    uint32 bytes = 4 * (total + 1);
    if (r->pos + bytes > r->end) [[unlikely]] {
        LOG("[gx2] display list overflow at %08X", r->start);
        return;
    }
    uint32* w = (uint32*)mem::ptr(r->pos);
    r->pos += bytes;
    *w++ = op | (total << 8);
    if (hasHead) *w++ = head;
    copy_words(w, payload, n);
}

void emit(Op op, const uint32* payload, uint32 n) { emit2(op, false, 0, payload, n); }

// host-only commands never go into display lists
static void emit_host(Op op, std::initializer_list<uint32> payload) {
    if (g_render_thread) {
        if (g_snapshot_ubo && op == OP_SETUP_CONTEXT) {
            std::lock_guard<std::mutex> ulk(g_ubo_snap_mutex);
            g_game_ubo_mask = 0;
            enqueue(op, payload.begin(), (uint32)payload.size());
            return;
        }
        enqueue(op, payload.begin(), (uint32)payload.size());
        return;
    }
    std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
    execute_one(op, payload.begin(), (uint32)payload.size());
}

// 60 fps (generated, vk/reproj.cpp): the 3D camera of the frame being drawn, in order with its drawing
void framegen_camera(const float v[12]) {
    uint32 w[12];
    memcpy(w, v, sizeof w);
    if (g_render_thread) {
        enqueue(OP_FRAMEGEN_CAMERA, w, 12);
        return;
    }
    std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
    execute_one(OP_FRAMEGEN_CAMERA, w, 12);
}

void warm_while_held() { emit_host(OP_WARM, {}); }

void set_regs(uint32 first, const uint32* values, uint32 count) {
    if (count) emit2(OP_SET_REGS, true, first, values, count);
}
// (no stack canary for the value passed by address: it is only read)
__attribute__((no_stack_protector)) void set_reg(uint32 reg, uint32 value) { emit2(OP_SET_REGS, true, reg, &value, 1); }

void set_uniform_block(uint32 blockStart, uint32 index, uint32 addr, uint32 size) {
    uint32 w[7] = {addr, size - 1, 0, 1, 0, 0, 0xC0000000};
    if (!g_render_thread || !g_snapshot_ubo || recording() || index >= 16) {
        if (g_render_thread && g_snapshot_ubo && recording())
            g_ubo_rec_calls.fetch_add(1, std::memory_order_relaxed);
        set_regs(blockStart + index * 7, w, 7);
        return;
    }
    int stage = ubo_stage_for_base(blockStart);
    if (stage < 0) {
        set_regs(blockStart + index * 7, w, 7);
        return;
    }
    g_ubo_direct_calls.fetch_add(1, std::memory_order_relaxed);
    const bool vlog = platform::verbose_log();
    auto t0 = vlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    std::lock_guard<std::mutex> ulk(g_ubo_snap_mutex);
    if (is_guest_ubo_range(addr, size)) {
        uint32 snap = snapshot_ubo_locked(addr, size);
        w[0] = snap;
        g_game_ubo[stage][index] = {blockStart + index * 7, addr, size, snap};
        g_game_ubo_mask |= 1ull << (stage * 16 + index);
    } else {
        g_game_ubo_mask &= ~(1ull << (stage * 16 + index));
    }
    if (vlog) {
        const uint64_t dns = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        g_ubo_snap_ns.fetch_add(dns, std::memory_order_relaxed);
        g_op_ubo_ns.fetch_add(dns, std::memory_order_relaxed);
    }
    enqueue2(OP_SET_REGS, true, blockStart + index * 7, w, 7);
}

void execute(const uint32* words, uint32 count) {
    uint32 i = 0;
    while (i < count) {
        uint32 hdr = words[i];
        Op op = (Op)(hdr & 0xFF);
        uint32 n = hdr >> 8;
        if (op >= OP_COUNT || i + 1 + n > count) {
            LOG("[gx2] corrupt display list command %08X", hdr);
            return;
        }
        // register writes (~37000 commands a frame at Windfall, most rewriting the same values) right here,
        // without the calls through execute_one
        if (op == OP_SET_REGS && n) apply_regs(words[i + 1], &words[i + 2], n - 1);
        else execute_one(op, &words[i + 1], n);
        i += 1 + n;
    }
}

// The context whose registers g_regs holds since set_context loaded it: register writes go to both
// (apply_regs), so setting it again changes nothing. Skipping that saved the copy of every used
// register block and, as no shader-relevant register changes, the shader key lookups after it
// (~3% of the render thread at 60 fps). Unknown again after a new context or a loaded save state.
static const uint32* g_loaded_context = nullptr;
static void set_context(uint32 ctx) {
    if (g_gen_stats) g_gen_ctx_calls++;
    if (!ctx) {
        g_shadow = nullptr;
        return;
    }
    auto it = g_contexts.find(ctx);
    if (it == g_contexts.end()) {
        g_shadow = nullptr;
        return;
    }
    if (g_shadow == it->second.data() && g_loaded_context == g_shadow) return;
    g_shadow = it->second.data();
    static const bool init = (touch_regs(REGADDR::VGT_PRIMITIVE_TYPE, 1), true);  // gfx::draw writes it
    (void)init;
    for (uint16_t b : g_reg_blocks) memcpy(&g_regs[b * kRegBlock], &g_shadow[b * kRegBlock], kRegBlock * 4);
    g_loaded_context = g_shadow;
    g_shader_state_gen++;
    g_shader_bulk_gen++;
    g_draw_state_gen++;
    bump_all_alu_gen();
    if (g_gen_stats) g_gen_ctx++;
}

constexpr uint32 kColorBufferWords = 0x9C / 4, kDepthBufferWords = 0xAC / 4, kSurfaceWords = 0x74 / 4;
// struct copies carried in a command, placed back in guest memory for the renderer (commands run
// one at a time, so a couple of fixed slots suffice)
static uint32 unpack_struct(const uint32* words, uint32 count, int slot) {
    static uint32 scratch = 0;
    if (!scratch) scratch = mem::host_alloc(2 * 0x100, 0x40);
    uint32 addr = scratch + slot * 0x100;
    memcpy(mem::ptr(addr), words, count * 4);
    return addr;
}

static void execute_one(Op op, const uint32* p, uint32 n) {
    switch (op) {
    case OP_NOP: break;
    case OP_SET_REGS: apply_regs(p[0], p + 1, n - 1); break;
    case OP_DRAW: gfx::draw(g_regs, p[0], p[1], 0, 0, p[2], p[3]); break;
    case OP_DRAW_INDEXED: gfx::draw(g_regs, p[0], p[1], p[2], p[3], p[4], p[5]); break;
    case OP_CLEAR_COLOR: {
        const uint32* q = p + kColorBufferWords;
        float rgba[4] = {bitsf(q[0]), bitsf(q[1]), bitsf(q[2]), bitsf(q[3])};
        gfx::clear_color(g_regs, unpack_struct(p, kColorBufferWords, 0), rgba);
        break;
    }
    case OP_CLEAR_DEPTH: {
        const uint32* q = p + kDepthBufferWords;
        gfx::clear_depth_stencil(g_regs, unpack_struct(p, kDepthBufferWords, 0), bitsf(q[0]), q[1], q[2]);
        break;
    }
    case OP_CLEAR_BUFFERS: {
        uint32 cb = unpack_struct(p, kColorBufferWords, 0), db = unpack_struct(p + kColorBufferWords, kDepthBufferWords, 1);
        const uint32* q = p + kColorBufferWords + kDepthBufferWords;
        float rgba[4] = {bitsf(q[0]), bitsf(q[1]), bitsf(q[2]), bitsf(q[3])};
        gfx::clear_color(g_regs, cb, rgba);
        gfx::clear_depth_stencil(g_regs, db, bitsf(q[4]), q[5], q[6]);
        break;
    }
    case OP_COPY_SURFACE: {
        uint32 src = unpack_struct(p, kSurfaceWords, 0);
        const uint32* q = p + kSurfaceWords;
        uint32 dst = unpack_struct(q + 2, kSurfaceWords, 1);
        const uint32* r = q + 2 + kSurfaceWords;
        gfx::copy_surface(src, q[0], q[1], dst, r[0], r[1]);
        break;
    }
    case OP_COPY_TO_SCAN: gfx::copy_to_scan(unpack_struct(p, kColorBufferWords, 0), p[kColorBufferWords]); break;
    case OP_CALL: execute((const uint32*)mem::ptr(p[0]), p[1] / 4); break;
    case OP_SET_CONTEXT: set_context(p[0]); break;
    case OP_INVALIDATE: gfx::invalidate(p[0], p[1], p[2]); break;
    case OP_EXPAND_COLOR: case OP_EXPAND_DEPTH: break;  // MSAA/HiZ decompression: nothing to do on the host
    case OP_FLUSH: gfx::flush(); break;
    case OP_DRAW_DONE: gfx::draw_done(); break;
    case OP_SET_PROJ_REGS: {
        uint32 v[16];
        memcpy(v, p + 1, sizeof v);
        float kx, ky;
        if (n == 17 && gfx::target_aspect_factors(g_regs[mmCB_COLOR0_TILE] & 0xFFFF, g_regs[mmCB_COLOR0_FRAG], kx, ky))
            for (int i = 0; i < 4; i++) {  // rows x and y: the 16:9 layout space centred in the wider picture
                v[i] = gx2::fbits(gx2::bitsf(v[i]) / kx);
                v[4 + i] = gx2::fbits(gx2::bitsf(v[4 + i]) / ky);
            }
        apply_regs(p[0], v, std::min<uint32>(n - 1, 16));
        break;
    }
    case OP_PEEK_Z: gfx::peek_z(p, n); break;
    case OP_LAYOUT_ROOT: {
        uint32 w = g_regs[mmCB_COLOR0_TILE] & 0xFFFF, h = g_regs[mmCB_COLOR0_FRAG];
        aspect::layout_root_target(p[0], gfx::target_is_tv(w, h) ? aspect::kTvTarget : gfx::target_is_drc(w, h) ? aspect::kDrcTarget : aspect::kOtherTarget);
#ifdef __ANDROID__
        gfx::rp::layout_root(g_regs, gfx::target_is_tv(w, h));  // the scene is complete: copied aside (reproj.cpp)
#endif
        break;
    }
#ifdef __ANDROID__
    case OP_FRAMEGEN_CAMERA:
        if (n >= 12) {
            float v[12];
            memcpy(v, p, sizeof v);
            gfx::rp::note_camera(v, v + 3, v + 6, v[9], v[10], v[11]);
        }
        break;
#endif
    case OP_SWAP:
        if (n) gfx::set_frame_aspect(gx2::bitsf(p[0]), n > 1 ? gx2::bitsf(p[1]) : 0.0f);  // aspect ratios from the next frame on (aspect.cpp)
        gfx::swap();
        break;
    case OP_SETUP_CONTEXT:
        g_contexts[p[0]].assign(kNumRegs, 0);
        g_shadow = g_contexts[p[0]].data();
        g_loaded_context = nullptr;
        break;
    case OP_FENCE: {
        std::lock_guard<std::mutex> lk(g_q_mutex);
        g_fence_done = std::max<uint64_t>(g_fence_done, p[0]);
        g_q_done_cv.notify_all();
        break;
    }
    case OP_WARM: gfx::cache_warm_held(); break;
    default: break;
    }
}

// ---------------------------------------------------------------- default state
static void set_default_state() {
    // GX2SetShaderModeEx(UNIFORM_REGISTER, ...)
    LATTE_SQ_CONFIG sq;
    sq.set_DX9_CONSTS(true).set_ALU_INST_PREFER_VECTOR(true).set_PS_PRIO(3).set_VS_PRIO(2).set_GS_PRIO(1).set_ES_PRIO(0);
    set_reg(REGADDR::SQ_CONFIG, sq.getRawValue());
    set_reg(REGADDR::VGT_GS_MODE, 0);
    LATTE_PA_CL_VTE_CNTL vte{};
    vte.set_VPORT_X_OFFSET_ENA(true).set_VPORT_X_SCALE_ENA(true).set_VPORT_Y_OFFSET_ENA(true).set_VPORT_Y_SCALE_ENA(true);
    vte.set_VPORT_Z_OFFSET_ENA(true).set_VPORT_Z_SCALE_ENA(true).set_VTX_W0_FMT(true);
    set_reg(REGADDR::PA_CL_VTE_CNTL, vte.getRawValue());
    set_reg(REGADDR::DB_DEPTH_CONTROL, (1 << 1) | (1 << 2) | (1 << 4));  // z test + write, LESS
    LATTE_SX_ALPHA_TEST_CONTROL at;
    at.set_ALPHA_FUNC(LATTE_SX_ALPHA_TEST_CONTROL::E_ALPHA_FUNC::LESS).set_ALPHA_TEST_ENABLE(false);
    set_reg(REGADDR::SX_ALPHA_TEST_CONTROL, at.getRawValue());
    set_reg(REGADDR::SX_ALPHA_REF, 0);
    LATTE_PA_SU_SC_MODE_CNTL pm{};
    pm.set_FRONT_FACE(LATTE_PA_SU_SC_MODE_CNTL::E_FRONTFACE::CCW);
    pm.set_FRONT_POLY_MODE(LATTE_PA_SU_SC_MODE_CNTL::E_PTYPE::TRIANGLES).set_BACK_POLY_MODE(LATTE_PA_SU_SC_MODE_CNTL::E_PTYPE::TRIANGLES);
    set_reg(REGADDR::PA_SU_SC_MODE_CNTL, pm.getRawValue());
    set_reg(REGADDR::VGT_MULTI_PRIM_IB_RESET_INDX, 0xFFFFFFFF);
    set_reg(REGADDR::CB_TARGET_MASK, 0xFFFFFFFF);
    for (int i = 0; i < 4; i++) set_reg(REGADDR::CB_BLEND_RED + i, 0);
    set_reg(REGADDR::PA_SU_POINT_SIZE, LATTE_PA_SU_POINT_SIZE().set_WIDTH(8).set_HEIGHT(8).getRawValue());
    LATTE_CB_COLOR_CONTROL cc;
    cc.set_SPECIAL_OP(LATTE_CB_COLOR_CONTROL::E_SPECIALOP::NORMAL).set_ROP(LATTE_CB_COLOR_CONTROL::E_LOGICOP::COPY);
    set_reg(REGADDR::CB_COLOR_CONTROL, cc.getRawValue());
    LATTE_PA_CL_CLIP_CNTL clip{};
    clip.set_DX_LINEAR_ATTR_CLIP_ENA(true);
    set_reg(REGADDR::PA_CL_CLIP_CNTL, clip.getRawValue());
    set_reg(mmDB_DEPTH_CLEAR, fbits(1.0f));
}

}  // namespace gx2

using namespace gx2;

// ---------------------------------------------------------------- init / timing
// Display timing, modelled on the hardware: vsync ticks at 60 Hz on its own clock, and a requested
// flip executes on the first vsync that is at least `swap interval` vsyncs after the previous flip.
// Games pace themselves by waiting for vsync until their flips have executed.
static uint64_t g_swap_count = 0, g_flip_count = 0;
namespace gx2 { uint64_t flips_presented() { return __atomic_load_n(&g_flip_count, __ATOMIC_RELAXED); } }  // live fps in the title
static uint32 g_swap_interval = 1;  // as set by the game (frame interpolation halves it)
namespace interp { uint32_t effective_swap_interval(uint32_t game); }
static std::mutex g_flip_mutex;
static const auto g_vsync_epoch = std::chrono::steady_clock::now();
static constexpr int64_t kVsyncPeriodNs = 16683333;  // 59.94 Hz
// a flip also waits for the GPU to finish that frame, as on hardware: the game reuses a frame's
// buffers once its flip has executed
struct PendingFlip { uint64_t vsync, swap; };
static std::deque<PendingFlip> g_pending_flips;
static uint64_t g_last_flip_vsync = 0;
static uint64_t g_last_flip_time = 0;  // timebase
static int64_t g_count_offset = 0;     // guest-visible swap/flip counts minus ours (set by a loaded save state)

// The clock can run faster (fast forward, mods/turbo.cpp) or lock to the display's AChoreographer
// period (display_vsync.cpp): vsync n is at g_clock_base_ns + (n - g_clock_base_index) * period / rate.
static std::mutex g_clock_mutex;
static int64_t g_clock_base_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(g_vsync_epoch.time_since_epoch()).count();
static uint64_t g_clock_base_index = 0;
static int64_t g_clock_period_ns = kVsyncPeriodNs;
static double g_clock_rate = 1.0;
namespace interp { int vsync_rate(); void set_display_hz(int hz); }

static int64_t steady_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static uint64_t vsync_index_at(int64_t now_ns) {
    int64_t dt = now_ns - g_clock_base_ns;
    if (dt <= 0) return g_clock_base_index;
    return g_clock_base_index + (uint64_t)((double)dt * g_clock_rate / (double)g_clock_period_ns);
}
static uint64_t vsync_index() {
    std::lock_guard<std::mutex> lk(g_clock_mutex);
    return vsync_index_at(steady_ns());
}
static std::chrono::steady_clock::time_point vsync_time(uint64_t n) {
    std::lock_guard<std::mutex> lk(g_clock_mutex);
    const int64_t dn = (int64_t)n - (int64_t)g_clock_base_index;
    if (g_clock_rate == 1.0)
        return std::chrono::steady_clock::time_point(std::chrono::nanoseconds(g_clock_base_ns + dn * g_clock_period_ns));
    double s = (double)dn * (double)g_clock_period_ns * 1e-9 / g_clock_rate;
    return std::chrono::steady_clock::time_point(std::chrono::nanoseconds(g_clock_base_ns)) +
           std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(s));
}
namespace gx2 {
void set_clock_rate(double rate) {
    std::lock_guard<std::mutex> lk(g_clock_mutex);
    if (rate == g_clock_rate) return;
    int64_t now = steady_ns();
    g_clock_base_index = vsync_index_at(now);
    g_clock_base_ns = now;
    g_clock_rate = rate;
}
}  // namespace gx2

// Advance the phase anchor by whole periods so it stays near `now` without changing vsync_index_at(now)
static void align_clock_anchor(int64_t now, uint64_t minIdx) {
    int64_t k = (now - g_clock_base_ns) / g_clock_period_ns;
    if (k > 0) {
        g_clock_base_index += (uint64_t)k;
        g_clock_base_ns += k * g_clock_period_ns;
    }
    uint64_t afterIdx = vsync_index_at(now);
    if (afterIdx < minIdx) g_clock_base_index += (minIdx - afterIdx);
}

// called by display_vsync.cpp (AChoreographer timestamps in CLOCK_MONOTONIC / steady_clock ns)
void gx2_display_vsync(int64_t vsync_ns, int64_t display_period) {
    if (display_period > 0) {
        static int lastHz = 0;
        const int hz = (int)std::lround(1e9 / (double)display_period);
        if (hz > 0 && hz != lastHz) {
            lastHz = hz;
            interp::set_display_hz(hz);
        }
    }
    static const bool off = getenv("WWHD_NO_VSYNC_LOCK") != nullptr;
    if (off || display_period <= 0) return;
    const int64_t target = kVsyncPeriodNs / std::max(1, interp::vsync_rate());
    int64_t n = std::max<int64_t>(1, (target + display_period / 2) / display_period);
    int64_t period = n * display_period;
    std::lock_guard<std::mutex> lk(g_clock_mutex);
    if (g_clock_rate != 1.0) return;
    static bool lockedToDisplay = false;
    if (std::abs(period - target) * 50 > target) {
        lockedToDisplay = false;
        if (g_clock_period_ns != target) {
            int64_t now = steady_ns();
            g_clock_base_index = vsync_index_at(now);
            g_clock_base_ns = now;
            g_clock_period_ns = target;
        }
        return;
    }
    // Snap even small differences (e.g. 60.00 Hz display vs 59.94 Hz NTSC = 0.1%) so the guest
    // vsync clock does not drift by one frame every ~16 s against AChoreographer and FIFO present.
    if (!lockedToDisplay || std::abs(period - g_clock_period_ns) > 1000) {
        int64_t now = steady_ns();
        uint64_t curIdx = vsync_index_at(now);
        int64_t k = (now - vsync_ns) / period;
        int64_t anchor = vsync_ns + k * period;
        if (anchor > now) anchor -= period;
        g_clock_base_index = curIdx;
        g_clock_base_ns = anchor;
        g_clock_period_ns = period;
        lockedToDisplay = true;
        LOG("[gx2] vsync locked to the display: %.2f Hz (%lld x %.2f Hz)", 1e9 / period, (long long)n, 1e9 / display_period);
        return;
    }
    int64_t err = (vsync_ns - g_clock_base_ns) % display_period;
    if (err < 0) err += display_period;
    if (err > display_period / 2) err -= display_period;
    if (std::abs(err) > 100000) {
        int64_t now = steady_ns();
        uint64_t prevIdx = vsync_index_at(now);
        g_clock_base_ns += err / 4;
        align_clock_anchor(now, prevIdx);
    }
}

static void update_flips() {  // g_flip_mutex held
    uint64_t now = vsync_index();
    while (!g_pending_flips.empty()) {
        uint64_t at = std::max(g_pending_flips.front().vsync + 1, g_last_flip_vsync + interp::effective_swap_interval(g_swap_interval));
        if (at > now || gfx::frames_completed() < g_pending_flips.front().swap) break;
        at = now;
        g_pending_flips.pop_front();
        g_last_flip_vsync = at;
        g_last_flip_time = timebase::now();
        g_flip_count++;
    }
}

HLE(gx2, GX2Init) {
    set_default_state();
#ifdef __ANDROID__
    display_vsync::start();
#endif
    LOG("[gx2] initialized (native GX2 -> %s)", gfx::backend_name());
}

HLE(gx2, GX2SetupContextStateEx) {
    uint32 ctx = arg(c, 0);
    emit_host(OP_SETUP_CONTEXT, {ctx});
    set_default_state();
    // the context's "restore" display list lives inside the (0xA100 byte) context structure
    uint32 dl = ctx + 0x9800;
    uint32* w = (uint32*)mem::ptr(dl);
    w[0] = OP_SET_CONTEXT | (1u << 8);
    w[1] = ctx;
}
HLE(gx2, GX2SetContextState) { emit(OP_SET_CONTEXT, {arg(c, 0)}); }
HLE(gx2, GX2GetContextStateDisplayList) {
    if (arg(c, 1)) st32(arg(c, 1), arg(c, 0) + 0x9800);
    if (arg(c, 2)) st32(arg(c, 2), 8);
}

// ---------------------------------------------------------------- display lists
HLE(gx2, GX2BeginDisplayListEx) {
    if (Recording* r = claim_rec()) {
        r->start = r->pos = arg(c, 0);
        r->end = arg(c, 0) + arg(c, 1);
    }
}
HLE(gx2, GX2EndDisplayList) {
    uint32 size = 0;
    if (Recording* r = recording()) {
        size = r->pos - r->start;
        release_rec(r);
    }
    ret(c, size);
}
HLE(gx2, GX2GetCurrentDisplayList) {
    Recording* r = recording();
    if (arg(c, 0)) st32(arg(c, 0), r ? r->start : 0);
    if (arg(c, 1)) st32(arg(c, 1), r ? r->end - r->start : 0);
    ret(c, r != nullptr);
}
HLE(gx2, GX2CallDisplayList) { emit(OP_CALL, {arg(c, 0), arg(c, 1)}); }
HLE(gx2, GX2DirectCallDisplayList) { emit(OP_CALL, {arg(c, 0), arg(c, 1)}); }

// ---------------------------------------------------------------- draws
HLE(gx2, GX2DrawEx) { emit(OP_DRAW, {arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3)}); }
HLE(gx2, GX2DrawIndexedEx) { emit(OP_DRAW_INDEXED, {arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4), arg(c, 5)}); }

// ---------------------------------------------------------------- clears and copies
static float farg(Cpu* c, int i) { return (float)c->f[1 + i].ps0; }
// Struct parameters are copied into the command (as GX2 encodes them into the command buffer):
// games reuse one GX2ColorBuffer/GX2DepthBuffer and change its view between calls, also while
// recording display lists that run later.
static inline void copy_struct(uint32* dst, uint32 addr, uint32 words) {
    if (addr) memcpy(dst, mem::ptr(addr), words * 4);
    else memset(dst, 0, words * 4);
}
HLE(gx2, GX2ClearColor) {
    uint32 p[kColorBufferWords + 4];
    copy_struct(p, arg(c, 0), kColorBufferWords);
    for (int i = 0; i < 4; i++) p[kColorBufferWords + i] = fbits(farg(c, i));
    emit(OP_CLEAR_COLOR, p, kColorBufferWords + 4);
}
HLE(gx2, GX2ClearDepthStencilEx) {
    uint32 p[kDepthBufferWords + 3];
    copy_struct(p, arg(c, 0), kDepthBufferWords);
    p[kDepthBufferWords + 0] = fbits(farg(c, 0));
    p[kDepthBufferWords + 1] = arg(c, 1) & 0xFF;
    p[kDepthBufferWords + 2] = arg(c, 2);
    emit(OP_CLEAR_DEPTH, p, kDepthBufferWords + 3);
}
HLE(gx2, GX2ClearBuffersEx) {
    uint32 p[kColorBufferWords + kDepthBufferWords + 7];
    copy_struct(p, arg(c, 0), kColorBufferWords);
    copy_struct(p + kColorBufferWords, arg(c, 1), kDepthBufferWords);
    const uint32 off = kColorBufferWords + kDepthBufferWords;
    p[off + 0] = fbits(farg(c, 0));
    p[off + 1] = fbits(farg(c, 1));
    p[off + 2] = fbits(farg(c, 2));
    p[off + 3] = fbits(farg(c, 3));
    p[off + 4] = fbits(farg(c, 4));
    p[off + 5] = arg(c, 2) & 0xFF;
    p[off + 6] = arg(c, 3);
    emit(OP_CLEAR_BUFFERS, p, off + 7);
}
HLE(gx2, GX2SetClearDepthStencil) {
    auto* db = (GX2::GX2DepthBuffer*)mem::ptr(arg(c, 0));
    db->clearDepth = farg(c, 0);
    db->clearStencil = arg(c, 1) & 0xFF;
}
HLE(gx2, GX2CopySurface) {
    uint32 p[2 * kSurfaceWords + 4];
    copy_struct(p, arg(c, 0), kSurfaceWords);
    p[kSurfaceWords + 0] = arg(c, 1);
    p[kSurfaceWords + 1] = arg(c, 2);
    copy_struct(p + kSurfaceWords + 2, arg(c, 3), kSurfaceWords);
    p[2 * kSurfaceWords + 2] = arg(c, 4);
    p[2 * kSurfaceWords + 3] = arg(c, 5);
    emit(OP_COPY_SURFACE, p, 2 * kSurfaceWords + 4);
    // The copy is complete when GX2CopySurface returns: the game uses the result (and frees the
    // surfaces) right away. agl's tile-mode conversion (027B5EEC) copies into a temporary surface,
    // OSBlockMoves it back and frees it at once; executed later on the render thread, the copy wrote
    // into the freed memory after the heap had reused it (intermittent boot crash; original project
    // 5070881). A linear destination is also read by the CPU right away: the Picto Box JPEG-encodes
    // its picture from one (issue #22; the render thread writes it back, vk_surfaces.cpp). Not for
    // display lists: they run when called.
    if (!recording()) {
        BlockingScope b;
        render_sync();
    }
}
HLE(gx2, GX2CopyColorBufferToScanBuffer) {
    uint32 p[kColorBufferWords + 1];
    copy_struct(p, arg(c, 0), kColorBufferWords);
    p[kColorBufferWords] = arg(c, 1);
    emit(OP_COPY_TO_SCAN, p, kColorBufferWords + 1);
}
HLE(gx2, GX2ExpandAAColorBuffer) { emit(OP_EXPAND_COLOR, {arg(c, 0)}); }
HLE(gx2, GX2ExpandDepthBuffer) { emit(OP_EXPAND_DEPTH, {arg(c, 0)}); }
HLE(gx2, GX2Invalidate) {
    // the CPU bit flushes the range on the console (mem_writes.h); "everything" carries no information
    const bool prof = platform::verbose_log();
    const uint64_t t0 = prof ? prof_thread_cpu_ns() : 0;
    uint32 pages = 0;
    if ((arg(c, 0) & 0x40) && arg(c, 2) < 0x10000000) {
        if (prof && arg(c, 2) && arg(c, 2) < (16u << 20)) {
            uint32 last = (uint32)(((uint64_t)arg(c, 1) + arg(c, 2) - 1) >> 12);
            pages = last - (arg(c, 1) >> 12) + 1;
        }
        memw::mark(arg(c, 1), arg(c, 2));
    }
    emit(OP_INVALIDATE, {arg(c, 0), arg(c, 1), arg(c, 2)});
    if (prof) {
        g_op_inv_ns.fetch_add(prof_thread_cpu_ns() - t0, std::memory_order_relaxed);
        g_op_inv_calls.fetch_add(1, std::memory_order_relaxed);
        if (pages) g_op_inv_pages.fetch_add(pages, std::memory_order_relaxed);
    }
}

// ---------------------------------------------------------------- submission and presentation
HLE(gx2, GX2Flush) { emit_host(OP_FLUSH, {}); }
// CPU time a thread of this process (by its name) used since the previous call, in ms (Linux
// /proc/self/task/<tid>/stat: utime + stime in clock ticks); 0 where unreadable
static double thread_cpu_ms(const char* name) {
#ifdef __linux__
    static std::map<std::string, long long> last;
    long long ticks = -1;
    if (DIR* d = opendir("/proc/self/task")) {
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            char path[64], comm[64] = {}, stat[512] = {};
            snprintf(path, sizeof path, "/proc/self/task/%s/comm", e->d_name);
            if (FILE* f = fopen(path, "r")) { if (!fgets(comm, sizeof comm, f)) comm[0] = 0; fclose(f); }
            comm[strcspn(comm, "\n")] = 0;
            if (strcmp(comm, name) != 0) continue;
            snprintf(path, sizeof path, "/proc/self/task/%s/stat", e->d_name);
            if (FILE* f = fopen(path, "r")) {
                size_t n = fread(stat, 1, sizeof stat - 1, f);
                stat[n] = 0;
                fclose(f);
                const char* p = strrchr(stat, ')');
                unsigned long long ut = 0, st = 0;
                // after ")": state ppid pgrp session tty tpgid flags minflt cminflt majflt cmajflt utime stime
                if (p && sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &ut, &st) == 2) ticks = (long long)(ut + st);
            }
            break;
        }
        closedir(d);
    }
    if (ticks < 0) return 0;
    long long& prev = last[name];
    double ms = prev ? (ticks - prev) * 1000.0 / sysconf(_SC_CLK_TCK) : 0;
    prev = ticks;
    return ms;
#else
    (void)name;
    return 0;
#endif
}

// GX2DrawDone calls and the time the game spent in them, for the periodic frame report
static std::atomic<uint64_t> g_drawdone_calls{0}, g_drawdone_wait_calls{0}, g_drawdone_us{0};
HLE(gx2, GX2DrawDone) {
    BlockingScope b;
    const bool prof = platform::verbose_log();
    const uint64_t cpuT0 = prof ? prof_thread_cpu_ns() : 0;
    auto t0 = std::chrono::steady_clock::now();
    emit_host(OP_DRAW_DONE, {});
    int mode = g_drawdone_mode.load(std::memory_order_relaxed);
    if (mode == 0 || !g_render_thread) {
        static const bool lazy = !getenv("WWHD_LAZY_DRAWDONE") || atoi(getenv("WWHD_LAZY_DRAWDONE")) != 0;
        bool wait = true;
        uint32 dbgOps = 0;
        if (lazy && g_render_thread) {
            std::lock_guard<std::mutex> lk(g_q_mutex);
            wait = g_pending_reads;
            dbgOps = g_pending_ops;
            g_pending_ops = 0;
        }
        if (wait) {
            g_drawdone_wait_calls++;
            render_sync();
        }
        // debug: WWHD_TRACE_DRAWDONE=n logs the guest call chain and the wait of n calls every 600
        static const int trace = getenv("WWHD_TRACE_DRAWDONE") ? atoi(getenv("WWHD_TRACE_DRAWDONE")) : 0;
        static uint64_t calls = 0;
        if (trace && calls++ % 600 < (uint64_t)trace) {
            char buf[256];
            int n = snprintf(buf, sizeof buf, "[gx2] DrawDone %s %.2f ms (ops %X), from lr=%08X", wait ? "waited" : "no wait",
                             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), dbgOps, c->lr);
            uint32_t sp = c->r[1];
            for (int i = 0; i < 8 && sp; i++) {
                uint32_t prev = ld32(sp);
                if (!prev || prev <= sp) break;
                n += snprintf(buf + n, sizeof buf - n, " <- %08X", ld32(prev + 4));
                sp = prev;
            }
            LOG("%s", buf);
        }
    } else {
        static uint64_t previous = 0;
        uint64_t id = issue_fence();
        if (mode == 1 && previous) wait_fence(previous);
        previous = id;
    }
    g_drawdone_calls++;
    g_drawdone_us += (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
    if (prof) g_op_sync_ns.fetch_add(prof_thread_cpu_ns() - cpuT0, std::memory_order_relaxed);
    ret(c, 1);
}
HLE(gx2, GX2SwapScanBuffers) {
    const bool prof = platform::verbose_log();
    const uint64_t cpuT0 = prof ? prof_thread_cpu_ns() : 0;
    struct SyncGuard {
        bool on;
        uint64_t t0;
        ~SyncGuard() {
            if (on) g_op_sync_ns.fetch_add(prof_thread_cpu_ns() - t0, std::memory_order_relaxed);
        }
    } syncGuard{prof, cpuT0};
    // debug: WWHD_TRACE_SWAP=n logs the guest call chain of the first n swaps
    static int trace = getenv("WWHD_TRACE_SWAP") ? atoi(getenv("WWHD_TRACE_SWAP")) : 0;
    if (trace > 0) {
        trace--;
        char buf[256];
        int n = snprintf(buf, sizeof buf, "[gx2] swap from lr=%08X", c->lr);
        uint32_t sp = c->r[1];
        for (int i = 0; i < 8 && sp; i++) {
            uint32_t prev = ld32(sp);
            if (!prev || prev <= sp) break;
            n += snprintf(buf + n, sizeof buf - n, " <- %08X", ld32(prev + 4));
            sp = prev;
        }
        LOG("%s", buf);
    }
    float drc;
    float a = aspect::on_swap(drc);  // aspect ratios of the next frame (game projections, render targets)
    emit_host(OP_SWAP, {gx2::fbits(a), gx2::fbits(drc)});
    {
        std::lock_guard<std::mutex> lk(g_flip_mutex);
        update_flips();
        g_swap_count++;
        g_pending_flips.push_back({vsync_index(), g_swap_count});
    }
#ifdef __ANDROID__
    {
        static uint32_t swaps = 0;
        platform::note_thread_cpu(platform::CoreRole::Game);
        if (swaps++ % 30 == 0) platform::apply_thread_cores(false);  // the game thread follows the core setting
    }
#endif
    if (g_swap_count % 300 == 1) {
        static auto last = std::chrono::steady_clock::now();
        auto now = std::chrono::steady_clock::now();
        double s = std::chrono::duration<double>(now - last).count();
        last = now;
        double renderMs = thread_cpu_ms("GX2 render");
        LOG("[gx2] frame %llu, %.1f swaps/s, swap interval %u; GX2DrawDone %.1f/frame (%llu waits), %.1f ms/frame; render thread CPU %.1f ms/frame",
            (unsigned long long)g_swap_count, 300 / s, g_swap_interval, g_drawdone_calls.exchange(0) / 300.0,
            (unsigned long long)g_drawdone_wait_calls.exchange(0), g_drawdone_us.exchange(0) / 300.0 / 1000.0, renderMs / 300.0);
        if (g_render_thread && g_snapshot_ubo) {
            uint64_t copied = g_ubo_snap_copied.exchange(0);
            uint64_t bytes = g_ubo_snap_bytes.exchange(0);
            uint64_t reused = g_ubo_snap_reused.exchange(0);
            uint64_t drawRef = g_ubo_snap_draw_refresh.exchange(0);
            uint64_t dlPatched = g_ubo_snap_dl_patched.exchange(0);
            uint64_t direct = g_ubo_direct_calls.exchange(0);
            uint64_t rec = g_ubo_rec_calls.exchange(0);
            uint64_t dlCalls = g_ubo_dl_calls.exchange(0);
            uint32 dlMax = g_ubo_dl_max_bytes.exchange(0);
            uint64_t snapNs = g_ubo_snap_ns.exchange(0);
            if (platform::verbose_log()) {
                LOG("[gx2] ubo-snap/frame: copied %.1f (%.1f KiB), reused %.1f, draw-refresh %.1f, dl-patched %.1f; calls direct %.1f rec %.1f dl %.1f (max %u KiB); time %.2f ms/frame",
                    copied / 300.0, bytes / 300.0 / 1024.0, reused / 300.0, drawRef / 300.0,
                    dlPatched / 300.0, direct / 300.0, rec / 300.0, dlCalls / 300.0, dlMax / 1024u, snapNs / 300.0 / 1e6);
            }
        }
        if (getenv("WWHD_SCHED_STATS")) threads::report_sched();
        if (g_gen_stats) {
            std::vector<std::pair<uint64_t, uint32>> top;
            for (auto& [r, c] : g_gen_by_reg) top.push_back({c, r});
            std::sort(top.rbegin(), top.rend());
            std::string t;
            for (size_t k = 0; k < top.size() && k < 8; k++) {
                char b[32];
                snprintf(b, sizeof b, " %04X:%.1f", top[k].second, top[k].first / 300.0);
                t += b;
            }
            LOG("[gx2] per frame: set_context %.1f (loads %.1f), shader-relevant register bumps %.1f; by register%s", g_gen_ctx_calls / 300.0,
                g_gen_ctx / 300.0, g_gen_regs / 300.0, t.c_str());
            g_gen_ctx = g_gen_ctx_calls = g_gen_regs = 0;
            g_gen_by_reg.clear();
            LOG("[gx2] per frame: register commands %.0f (%.0f words; uniform constants %.0f, unchanged %.0f, adjacent to the previous %.0f; "
                "by size 1:%.0f 2:%.0f 3-4:%.0f 5-8:%.0f more:%.0f)", g_rs_calls / 300.0, g_rs_words / 300.0, g_rs_alu / 300.0,
                g_rs_unchanged / 300.0, g_rs_adjacent / 300.0, g_rs_small[0] / 300.0, g_rs_small[1] / 300.0, g_rs_small[2] / 300.0,
                g_rs_small[3] / 300.0, g_rs_small[4] / 300.0);
            g_rs_calls = g_rs_words = g_rs_alu = g_rs_unchanged = g_rs_adjacent = 0;
            for (auto& k : g_rs_small) k = 0;
        }
    }
}
HLE(gx2, GX2GetSwapStatus) {
    std::lock_guard<std::mutex> lk(g_flip_mutex);
    update_flips();
    if (arg(c, 0)) st32(arg(c, 0), (uint32)(g_swap_count + g_count_offset));
    if (arg(c, 1)) st32(arg(c, 1), (uint32)(g_flip_count + g_count_offset));
    if (arg(c, 2)) st64(arg(c, 2), timebase::to_guest(g_last_flip_time));
    if (arg(c, 3)) st64(arg(c, 3), timebase::guest_now());
}
HLE(gx2, GX2SetSwapInterval) { g_swap_interval = std::max<uint32>(arg(c, 0), 1); }
HLE(gx2, GX2WaitForVsync) {
    const uint64_t target = vsync_index() + 1;
    threads::park_sleep_until(vsync_time(target));
    if (vsync_index() < target) {
        const auto targetTp = vsync_time(target);
        const auto rem = targetTp - std::chrono::steady_clock::now();
        if (rem > std::chrono::nanoseconds::zero() && rem <= std::chrono::milliseconds(2))
            threads::park_sleep_until(targetTp);
    }
    std::lock_guard<std::mutex> lk(g_flip_mutex);
    update_flips();
    static uint64_t calls = 0;
    if (getenv("WWHD_LOG_VSYNC") && ++calls % 60 == 0)
        LOG("[gx2] vsync %llu: swaps %llu flips %llu pending %zu", (unsigned long long)vsync_index(),
            (unsigned long long)g_swap_count, (unsigned long long)g_flip_count, g_pending_flips.size());
}

// scan buffers: the game renders into its own color buffers and copies to "scan buffers";
// the renderer presents whatever was copied to the TV target.
// (buffer, size, mode, surfaceFormat, bufferingMode): an sRGB format means scan-out applies the encoding
HLE(gx2, GX2SetTVBuffer) {
    LOG("[gx2] TV buffer format %X, mode %u (1-2 480p, 3 720p, 5-7 1080p), %u buffers", arg(c, 3), arg(c, 2), arg(c, 4));
    gfx::set_tv_format(arg(c, 3), true);
}
HLE(gx2, GX2SetDRCBuffer) { gfx::set_tv_format(arg(c, 3), false); }
HLE(gx2, GX2SetTVScale) {}
HLE(gx2, GX2SetDRCScale) {}
HLE(gx2, GX2SetTVEnable) {}
HLE(gx2, GX2SetDRCEnable) {}
HLE(gx2, GX2CalcTVSize) {
    // (mode, format, bufferingMode, uint32* size, bool* scaleNeeded)
    uint32 mode = arg(c, 0), buffers = std::max<uint32>(arg(c, 2), 1);
    uint32 w = mode >= 5 ? 1920 : mode <= 2 ? 854 : 1280, h = mode >= 5 ? 1080 : mode <= 2 ? 480 : 720;
    st32(arg(c, 3), w * h * 4 * buffers);
    st32(arg(c, 4), 0);
}
HLE(gx2, GX2CalcDRCSize) {
    st32(arg(c, 3), 854 * 480 * 4 * std::max<uint32>(arg(c, 2), 1));
    st32(arg(c, 4), 0);
}

// ---------------------------------------------------------------- misc queries
HLE(gx2, GX2TempGetGPUVersion) { ret(c, 2); }
HLE(gx2, GX2CalcGeometryShaderInputRingBufferSize) { ret(c, arg(c, 0) * 4 * 0x1000); }
HLE(gx2, GX2CalcGeometryShaderOutputRingBufferSize) { ret(c, arg(c, 0) * 4 * 0x1000); }
HLE(gx2, GX2CalcFetchShaderSizeEx) {
    uint32 n = arg(c, 0);
    uint32 cf = ((((n + 15) / 16) + 1) * 8 + 0xF) & ~0xFu;
    ret(c, std::max<uint32>(cf + n * 16, 16 + n * 16));
}
HLE(gx2, GX2GPUTimeToCPUTime) { ret64(c, arg64(c, 3)); }
HLE(gx2, GX2SampleTopGPUCycle) { if (arg(c, 0)) st64(arg(c, 0), timebase::guest_now()); }
HLE(gx2, GX2SampleBottomGPUCycle) { if (arg(c, 0)) st64(arg(c, 0), timebase::guest_now()); }

// ---------------------------------------------------------------- save states
#include "../savestate.h"
namespace gfx { void ss_reset_surfaces(); }

// the game is frozen between frames: finish all queued GPU work and let pending flips execute, so no
// command reads guest memory while it is replaced and the swap/flip counts agree
void gx2_ss_drain() {
    emit_host(OP_DRAW_DONE, {});
    render_sync();
    for (int i = 0; i < 300; i++) {
        {
            std::lock_guard<std::mutex> lk(g_flip_mutex);
            update_flips();
            if (g_pending_flips.empty()) return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    LOG("[savestate] flips still pending after 300 ms");
}

void gx2_ss_save(ss::Writer& w) {
    std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
    w.u32(kNumRegs);
    w.bytes(g_regs, sizeof g_regs);
    uint32 active = 0;
    std::vector<uint32> keys;
    for (auto& [k, v] : g_contexts) {
        keys.push_back(k);
        if (g_shadow == v.data()) active = k;
    }
    std::sort(keys.begin(), keys.end());
    w.u32((uint32)keys.size());
    for (uint32 k : keys) {
        w.u32(k);
        w.u32((uint32)g_contexts[k].size());
        w.bytes(g_contexts[k].data(), g_contexts[k].size() * 4);
    }
    w.u32(active);
    w.u32(g_swap_interval);
    std::lock_guard<std::mutex> fl(g_flip_mutex);
    w.u64(g_swap_count + g_count_offset);
}

bool gx2_ss_check(ss::Reader r, std::string& why) {
    if (r.u32() != kNumRegs) { why = "GX2 register file size differs"; return false; }
    return r.ok;
}

void gx2_ss_load(ss::Reader& r) {
    std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
    r.u32();
    r.bytes(g_regs, sizeof g_regs);
    g_shader_bulk_gen++;
    touch_all_regs();  // a loaded state may use any register
    g_contexts.clear();
    uint32 n = r.u32();
    for (uint32 i = 0; i < n && r.ok; i++) {
        uint32 k = r.u32(), words = r.u32();
        auto& v = g_contexts[k];
        v.resize(words);
        r.bytes(v.data(), (size_t)words * 4);
    }
    uint32 active = r.u32();
    auto it = g_contexts.find(active);
    g_shadow = active && it != g_contexts.end() ? it->second.data() : nullptr;
    g_loaded_context = nullptr;
    g_shader_state_gen++;
    g_draw_state_gen++;
    bump_all_alu_gen();
    g_swap_interval = std::max<uint32>(r.u32(), 1);
    uint64_t guest_swaps = r.u64();
    {
        std::lock_guard<std::mutex> fl(g_flip_mutex);
        g_count_offset = (int64_t)guest_swaps - (int64_t)g_swap_count;
    }
    gfx::ss_reset_surfaces();
    aspect::ss_reset();  // layouts recompute their matrices for the current aspect
}
