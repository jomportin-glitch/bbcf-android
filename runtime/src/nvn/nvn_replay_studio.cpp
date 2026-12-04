// Instant Replay Studio & Visual Bug Telemetry (Option C: Smart Async RAM JPEG ring + per-frame NVN draw telemetry).
//
// Memory & performance profile (tuned for Snapdragon 680 / Adreno 610):
//  - GPU VRAM: 1 blit image + 1 rewind display image + 3 async host-visible staging buffers (~8-12 MB at 540p)
//              instead of ~177 MB of uncompressed RGBA8 GPU ring images.
//  - System RAM: ~10-16 MB for 300 JPEG frames at 960x540 (or ~22-30 MB at 1280x720) + ~5-8 MB pre-allocated
//                per-frame NVN draw telemetry ring (zero per-draw allocations or string formatting during play).
//  - CPU: background JPEG worker pinned to efficiency/little cores (lowest max-freq cluster on Android) with nice +10,
//         non-blocking staging ring (skips a capture frame if encoder is busy — can never stall game FPS).
#include "nvn_replay_studio.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(__ANDROID__) || defined(__linux__)
#include <dlfcn.h>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <nx/game.h>
#include <nx/runtime.h>

#include "nvn_draw_state.h"
#include "nx_revision.h"
#include "platform.h"
#include "touch_layout.h"

namespace nx::nvn {

using namespace nx::vk;

VkQueue vk_queue();
uint32_t vk_queue_family();

namespace {

// ---- Android API 30+ libjnigraphics dynamic bindings (zero compile-time API 30 requirement, NEON libjpeg-turbo) ----

struct JniGraphicsApi {
    struct BitmapInfo {
        uint32_t width;
        uint32_t height;
        uint32_t stride;
        int32_t format;
        uint32_t flags;
    };
    using WriteFn = bool (*)(void* ctx, const void* data, size_t size);
    using CompressFn = int (*)(const BitmapInfo* info, int32_t dataspace, const void* pixels, int32_t format,
                               int32_t quality, void* userContext, WriteFn fn);
    using DecCreateBufFn = int (*)(const void* buffer, size_t length, void** outDecoder);
    using DecDeleteFn = void (*)(void* decoder);
    using DecSetFmtFn = int (*)(void* decoder, int32_t format);
    using DecGetHdrFn = const void* (*)(const void* decoder);
    using DecHdrDimFn = int32_t (*)(const void* header);
    using DecDecodeFn = int (*)(void* decoder, void* pixels, size_t stride, size_t size);

    bool probed = false;
    bool ok = false;
    CompressFn compress = nullptr;
    DecCreateBufFn dec_create = nullptr;
    DecDeleteFn dec_delete = nullptr;
    DecSetFmtFn dec_set_fmt = nullptr;
    DecGetHdrFn dec_get_hdr = nullptr;
    DecHdrDimFn dec_hdr_w = nullptr;
    DecHdrDimFn dec_hdr_h = nullptr;
    DecDecodeFn dec_decode = nullptr;

    void init() {
        if (probed) return;
        probed = true;
#if defined(__ANDROID__)
        void* lib = dlopen("libjnigraphics.so", RTLD_NOW);
        if (!lib) return;
        compress = reinterpret_cast<CompressFn>(dlsym(lib, "AndroidBitmap_compress"));
        dec_create = reinterpret_cast<DecCreateBufFn>(dlsym(lib, "AImageDecoder_createFromBuffer"));
        dec_delete = reinterpret_cast<DecDeleteFn>(dlsym(lib, "AImageDecoder_delete"));
        dec_set_fmt = reinterpret_cast<DecSetFmtFn>(dlsym(lib, "AImageDecoder_setAndroidBitmapFormat"));
        dec_get_hdr = reinterpret_cast<DecGetHdrFn>(dlsym(lib, "AImageDecoder_getHeaderInfo"));
        dec_hdr_w = reinterpret_cast<DecHdrDimFn>(dlsym(lib, "AImageDecoderHeaderInfo_getWidth"));
        dec_hdr_h = reinterpret_cast<DecHdrDimFn>(dlsym(lib, "AImageDecoderHeaderInfo_getHeight"));
        dec_decode = reinterpret_cast<DecDecodeFn>(dlsym(lib, "AImageDecoder_decodeImage"));
        ok = compress && dec_create && dec_delete && dec_set_fmt && dec_get_hdr && dec_hdr_w && dec_hdr_h && dec_decode;
        log("studio: libjnigraphics NEON JPEG %s", ok ? "available" : "unavailable (using RGB565 fallback)");
#endif
    }
};

JniGraphicsApi g_gfx;
std::mutex g_gfx_init_lock;

bool ensure_gfx() {
    std::lock_guard lk(g_gfx_init_lock);
    g_gfx.init();
    return g_gfx.ok;
}

bool jpeg_write_cb(void* ctx, const void* data, size_t size) {
    auto* out = static_cast<std::vector<uint8_t>*>(ctx);
    const auto* bytes = static_cast<const uint8_t*>(data);
    out->insert(out->end(), bytes, bytes + size);
    return true;
}

// Encodes tightly-packed RGBA8 (upright) to JPEG bytes (or raw RGB565 fallback with magic header if unavailable).
bool encode_rgba_to_jpeg(const uint8_t* rgba, uint32_t w, uint32_t h, int quality, std::vector<uint8_t>& out,
                         bool& is_jpeg) {
    out.clear();
    if (!rgba || !w || !h) return false;
    if (ensure_gfx()) {
        JniGraphicsApi::BitmapInfo info{};
        info.width = w;
        info.height = h;
        info.stride = w * 4;
        info.format = 1;  // ANDROID_BITMAP_FORMAT_RGBA_8888
        info.flags = 1;   // ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE
        out.reserve(size_t(w) * h / 6);
        constexpr int32_t kDataSpaceSrgb = 142671872;  // ADATASPACE_SRGB
        constexpr int32_t kFormatJpeg = 0;             // ANDROID_BITMAP_COMPRESS_FORMAT_JPEG
        if (g_gfx.compress(&info, kDataSpaceSrgb, rgba, kFormatJpeg, quality, &out, jpeg_write_cb) == 0 && !out.empty()) {
            is_jpeg = true;
            return true;
        }
        out.clear();
    }
    // Fallback (API 29 or desktop): compact RGB565 in RAM (still 2x smaller than RGBA8).
    is_jpeg = false;
    out.resize(size_t(w) * h * 2);
    auto* dst = reinterpret_cast<uint16_t*>(out.data());
    const size_t n = size_t(w) * h;
    for (size_t i = 0; i < n; i++) {
        uint16_t r = rgba[i * 4 + 0] >> 3;
        uint16_t g = rgba[i * 4 + 1] >> 2;
        uint16_t b = rgba[i * 4 + 2] >> 3;
        dst[i] = uint16_t((r << 11) | (g << 5) | b);
    }
    return true;
}

bool decode_frame_to_rgba(const std::vector<uint8_t>& data, bool is_jpeg, uint32_t w, uint32_t h, uint8_t* dst) {
    if (data.empty() || !dst || !w || !h) return false;
    if (is_jpeg) {
        if (!ensure_gfx()) return false;
        void* dec = nullptr;
        if (g_gfx.dec_create(data.data(), data.size(), &dec) != 0 || !dec) return false;
        const void* hdr = g_gfx.dec_get_hdr(dec);
        const int32_t dw = hdr ? g_gfx.dec_hdr_w(hdr) : 0;
        const int32_t dh = hdr ? g_gfx.dec_hdr_h(hdr) : 0;
        bool ok = false;
        if (dw == int32_t(w) && dh == int32_t(h)) {
            g_gfx.dec_set_fmt(dec, 1);  // ANDROID_BITMAP_FORMAT_RGBA_8888
            ok = (g_gfx.dec_decode(dec, dst, size_t(w) * 4, size_t(w) * h * 4) == 0);
        }
        g_gfx.dec_delete(dec);
        return ok;
    }
    if (data.size() < size_t(w) * h * 2) return false;
    const auto* src = reinterpret_cast<const uint16_t*>(data.data());
    const size_t n = size_t(w) * h;
    for (size_t i = 0; i < n; i++) {
        uint16_t p = src[i];
        dst[i * 4 + 0] = uint8_t(((p >> 11) & 31) * 255 / 31);
        dst[i * 4 + 1] = uint8_t(((p >> 5) & 63) * 255 / 63);
        dst[i * 4 + 2] = uint8_t((p & 31) * 255 / 31);
        dst[i * 4 + 3] = 255;
    }
    return true;
}

void pin_to_efficiency_cores() {
#if defined(__ANDROID__) || defined(__linux__)
    uint64_t freqs[16] = {};
    uint64_t min_freq = UINT64_MAX;
    uint64_t max_freq = 0;
    int found = 0;
    for (int cpu = 0; cpu < 16; cpu++) {
        char path[96];
        std::snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", cpu);
        if (FILE* f = std::fopen(path, "r")) {
            unsigned long long khz = 0;
            if (std::fscanf(f, "%llu", &khz) == 1 && khz > 0) {
                freqs[cpu] = khz;
                min_freq = std::min<uint64_t>(min_freq, khz);
                max_freq = std::max<uint64_t>(max_freq, khz);
                found++;
            }
            std::fclose(f);
        }
    }
    if (found >= 4 && min_freq < max_freq) {
        cpu_set_t set;
        CPU_ZERO(&set);
        int count = 0;
        for (int cpu = 0; cpu < 16; cpu++) {
            if (freqs[cpu] > 0 && freqs[cpu] <= min_freq + 50000ull) {
                CPU_SET(cpu, &set);
                count++;
            }
        }
        if (count > 0) {
            sched_setaffinity(0, sizeof(set), &set);
            log("studio: JPEG worker pinned to %d efficiency cores (%llu kHz)", count, (unsigned long long)min_freq);
        }
    }
    setpriority(PRIO_PROCESS, 0, 10);
#endif
}

// ---- Rolling Log Tail Ring (512 lines) --------------------------------------------------------------------------

struct LogEntry {
    uint64_t frame = 0;
    uint64_t ns = 0;
    std::string line;
};

constexpr size_t kLogRingCap = 512;
std::mutex g_log_ring_lock;
std::array<LogEntry, kLogRingCap> g_log_ring;
size_t g_log_ring_head = 0;
size_t g_log_ring_count = 0;

// ---- Per-Frame NVN Draw Telemetry Ring --------------------------------------------------------------------------

constexpr uint32_t kMaxDrawsPerFrame = 768;
constexpr size_t kTelemetryRingCap = 192;

enum DrawFlagBits : uint32_t {
    kFlagCompute = 1u << 0,
    kFlagIndexed = 1u << 1,
    kFlagDepthTest = 1u << 2,
    kFlagDepthWrite = 1u << 3,
    kFlagStencilTest = 1u << 4,
    kFlagBlendEnable = 1u << 5,
    kFlagAlphaTest = 1u << 6,
    kFlagCullEnable = 1u << 7,
    kFlagUndefTex = 1u << 8,
    kFlagRtTex = 1u << 9,
    kFlagSelfSample = 1u << 10,
    kFlagMissingTex = 1u << 11,
    kFlagWindowTarget = 1u << 12,
    kFlagHasScissor = 1u << 13,
};

struct TelemetryDraw {
    uint64_t color0_tex = 0;
    uint64_t depth_tex = 0;
    uint16_t vs_id = 0;
    uint16_t fs_id = 0;
    uint16_t cs_id = 0;
    uint16_t draw_seq = 0;
    uint16_t target_w = 0;
    uint16_t target_h = 0;
    uint16_t color_fmt = 0;
    uint16_t depth_fmt = 0;
    int16_t vp_x = 0, vp_y = 0, vp_w = 0, vp_h = 0;
    int16_t sc_x = 0, sc_y = 0, sc_w = 0, sc_h = 0;
    uint32_t vert_count = 0;
    uint16_t instances = 1;
    uint8_t color_count = 0;
    uint8_t tex_count = 0;
    uint16_t tex0_w = 0;
    uint16_t tex0_h = 0;
    uint16_t tex0_fmt = 0;
    uint8_t depth_func = 0;
    uint8_t blend_src_dst = 0;  // low 4 bits src_rgb, high 4 bits dst_rgb
    uint32_t flags = 0;
};

struct FrameTelemetry {
    uint64_t seq = 0;
    uint64_t frame_id = 0;
    uint64_t present_id = 0;
    uint64_t timestamp_ns = 0;
    uint32_t total_draws = 0;
    uint32_t total_dispatches = 0;
    uint32_t anomaly_no_program = 0;
    uint32_t anomaly_no_pipeline = 0;
    uint32_t anomaly_no_indices = 0;
    uint32_t anomaly_skipped_copy = 0;
    uint32_t undef_tex_draws = 0;
    uint32_t self_sample_draws = 0;
    uint32_t missing_tex_draws = 0;
    uint16_t win_w = 0, win_h = 0;
    int16_t crop[4] = {};
    uint8_t frameskipped = 0;
    uint8_t stretch_mode = 0;
    uint8_t origin_ll = 0;
    std::vector<TelemetryDraw> draws;
};

// Interned shader hash table (written only under GPU lock; snapshot-copied under g_telem_lock on publish).
std::vector<std::string> g_shader_names = {"-"};
std::unordered_map<std::string, uint16_t> g_shader_ids;
std::unordered_map<const ShaderInfo*, uint16_t> g_shader_ptr_ids;
std::mutex g_telem_lock;
std::vector<std::string> g_shader_names_pub = {"-"};

// Active building frame (only touched on GPU/replay thread — zero locking per draw!).
FrameTelemetry g_cur_telem;
// Published telemetry ring (protected by g_telem_lock, swapped once per present).
std::vector<FrameTelemetry> g_telem_ring;
size_t g_telem_head = 0;
size_t g_telem_count = 0;
uint64_t g_telem_seq = 0;

uint16_t intern_shader_gpu(const ShaderInfo* s) {
    if (!s || s->hash.empty()) return 0;
    auto pit = g_shader_ptr_ids.find(s);
    if (pit != g_shader_ptr_ids.end()) return pit->second;
    auto it = g_shader_ids.find(s->hash);
    if (it != g_shader_ids.end()) {
        g_shader_ptr_ids.emplace(s, it->second);
        return it->second;
    }
    if (g_shader_names.size() >= 65000) return 0;
    uint16_t id = uint16_t(g_shader_names.size());
    g_shader_names.push_back(s->hash);
    g_shader_ids.emplace(s->hash, id);
    g_shader_ptr_ids.emplace(s, id);
    return id;
}

const std::string& shader_name_pub(uint16_t id) {
    static const std::string kDash = "-";
    return id < g_shader_names_pub.size() ? g_shader_names_pub[id] : kDash;
}

uint64_t publish_current_telemetry(uint64_t frame_id, uint64_t present_id, uint64_t now_ns, uint32_t win_w,
                                   uint32_t win_h, const int32_t* crop, bool frameskipped) {
    if (!plat::replay_telemetry_enabled()) {
        g_cur_telem.draws.clear();
        g_cur_telem.total_draws = 0;
        g_cur_telem.total_dispatches = 0;
        return 0;
    }
    std::lock_guard lk(g_telem_lock);
    if (g_telem_ring.empty()) {
        g_telem_ring.resize(kTelemetryRingCap);
    }
    if (g_shader_names_pub.size() < g_shader_names.size()) {
        g_shader_names_pub.insert(g_shader_names_pub.end(),
                                  g_shader_names.begin() + ptrdiff_t(g_shader_names_pub.size()), g_shader_names.end());
    }
    uint64_t seq = ++g_telem_seq;
    g_cur_telem.seq = seq;
    g_cur_telem.frame_id = frame_id;
    g_cur_telem.present_id = present_id;
    g_cur_telem.timestamp_ns = now_ns;
    g_cur_telem.win_w = uint16_t(std::min<uint32_t>(win_w, 65535));
    g_cur_telem.win_h = uint16_t(std::min<uint32_t>(win_h, 65535));
    if (crop) {
        for (int i = 0; i < 4; i++) g_cur_telem.crop[i] = int16_t(std::clamp(crop[i], -32768, 32767));
    } else {
        g_cur_telem.crop[0] = g_cur_telem.crop[1] = 0;
        g_cur_telem.crop[2] = int16_t(g_cur_telem.win_w);
        g_cur_telem.crop[3] = int16_t(g_cur_telem.win_h);
    }
    g_cur_telem.frameskipped = frameskipped ? 1 : 0;
    g_cur_telem.stretch_mode = uint8_t(plat::present_stretch_mode());
    g_cur_telem.origin_ll = origin_lower_left() ? 1 : 0;

    FrameTelemetry& slot = g_telem_ring[g_telem_head];
    // Swap vectors so pre-reserved capacity is reused with zero allocations!
    std::vector<TelemetryDraw> recycle = std::move(slot.draws);
    slot = std::move(g_cur_telem);
    g_cur_telem = FrameTelemetry{};
    g_cur_telem.draws = std::move(recycle);
    g_cur_telem.draws.clear();
    if (g_cur_telem.draws.capacity() < 512) g_cur_telem.draws.reserve(512);

    g_telem_head = (g_telem_head + 1) % kTelemetryRingCap;
    if (g_telem_count < kTelemetryRingCap) g_telem_count++;
    return seq;
}

const FrameTelemetry* find_telemetry_locked(uint64_t seq, uint64_t fallback_frame_id) {
    if (g_telem_ring.empty() || g_telem_count == 0) return nullptr;
    if (seq != 0) {
        for (size_t i = 0; i < g_telem_count; i++) {
            size_t idx = (g_telem_head + kTelemetryRingCap - 1 - i) % kTelemetryRingCap;
            if (g_telem_ring[idx].seq == seq) return &g_telem_ring[idx];
        }
    }
    if (fallback_frame_id != 0) {
        const FrameTelemetry* best = nullptr;
        uint64_t best_diff = UINT64_MAX;
        for (size_t i = 0; i < g_telem_count; i++) {
            size_t idx = (g_telem_head + kTelemetryRingCap - 1 - i) % kTelemetryRingCap;
            const auto& f = g_telem_ring[idx];
            uint64_t diff = f.frame_id >= fallback_frame_id ? (f.frame_id - fallback_frame_id)
                                                            : (fallback_frame_id - f.frame_id);
            if (diff < best_diff) {
                best_diff = diff;
                best = &f;
                if (diff == 0) break;
            }
        }
        if (best && best_diff <= 4) return best;
    }
    return &g_telem_ring[(g_telem_head + kTelemetryRingCap - 1) % kTelemetryRingCap];
}

// ---- 1-Frame Deep Live Capture State ----------------------------------------------------------------------------

struct DeepCaptureState {
    std::atomic<bool> armed{false};
    std::atomic<bool> ready{false};
    uint64_t captured_frame = 0;
    std::string trace;
    std::vector<uint64_t> targets;
    std::vector<std::string> saved_files;
    std::mutex lock;
} g_deep;

// ---- Async RAM JPEG Visual Rewind Ring --------------------------------------------------------------------------

struct EncodedFrame {
    uint64_t seq = 0;
    uint64_t frame_id = 0;
    uint64_t present_id = 0;
    uint64_t timestamp_ns = 0;
    uint64_t telemetry_seq = 0;
    uint32_t w = 0, h = 0;
    uint32_t src_w = 0, src_h = 0;
    int32_t crop[4] = {};
    bool is_jpeg = true;
    std::vector<uint8_t> data;
};

constexpr int kStagingSlots = 6;

enum class SlotState : uint8_t { kFree = 0, kGpuPending = 1, kEncoding = 2 };

struct StagingSlot {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapped = nullptr;
    uint64_t size = 0;
    std::atomic<SlotState> state{SlotState::kFree};
    uint64_t submit_serial = 0;
    uint64_t frame_id = 0;
    uint64_t present_id = 0;
    uint64_t timestamp_ns = 0;
    uint64_t telemetry_seq = 0;
    uint32_t w = 0, h = 0;
    uint32_t src_w = 0, src_h = 0;
    int32_t crop[4] = {};
};

struct ReplayVkState {
    bool initialized = false;
    int cap_frames = 0;
    int res_mode = -1;
    uint32_t cap_w = 0, cap_h = 0;
    int failed_cap = 0;
    int failed_res = -1;

    // 1 device-local blit target (cap_w x cap_h RGBA8)
    GpuImage blit_img;
    // 3 async host-visible readback slots
    StagingSlot slots[kStagingSlots];
    int active_slot = -1;
    uint64_t last_capture_ns = 0;

    // 1 reusable GPU display image + upload staging buffer for paused rewind playback
    GpuImage disp_img;
    VkBuffer disp_buf = VK_NULL_HANDLE;
    VkDeviceMemory disp_buf_mem = VK_NULL_HANDLE;
    uint8_t* disp_mapped = nullptr;
    uint64_t disp_decoded_seq = 0;

    // Dedicated one-shot command buffer for paused full-res live capture & deep target readback
    VkCommandPool util_pool = VK_NULL_HANDLE;
    VkCommandBuffer util_cb = VK_NULL_HANDLE;
    VkFence util_fence = VK_NULL_HANDLE;

    // RAM ring of compressed JPEG frames
    std::mutex ring_lock;
    std::vector<EncodedFrame> ring;
    int ring_cap = 0;
    int ring_head = 0;
    int ring_count = 0;
    uint64_t ring_seq = 0;
    uint64_t ring_bytes = 0;

    // Background JPEG worker thread
    std::mutex worker_lock;
    std::condition_variable worker_cv;
    std::deque<int> encode_queue;
    std::thread worker;
    bool worker_stop = false;
    bool worker_started = false;

    // On-demand synchronous full-res live frame capture (offset 0) while paused
    std::atomic<bool> live_req{false};
    std::mutex live_lock;
    std::condition_variable live_cv;
    std::vector<uint8_t> live_jpeg;
    uint32_t live_w = 0, live_h = 0;
    bool live_is_jpeg = true;
    uint64_t live_gen = 0;
} g_rep;

void encoder_thread_main() {
    pin_to_efficiency_cores();
    for (;;) {
        int slot_idx = -1;
        {
            std::unique_lock lk(g_rep.worker_lock);
            g_rep.worker_cv.wait(lk, [] { return g_rep.worker_stop || !g_rep.encode_queue.empty(); });
            if (g_rep.worker_stop) break;
            slot_idx = g_rep.encode_queue.front();
            g_rep.encode_queue.pop_front();
        }
        if (slot_idx < 0 || slot_idx >= kStagingSlots) continue;
        StagingSlot& s = g_rep.slots[slot_idx];
        if (!s.mapped || s.w == 0 || s.h == 0) {
            s.state.store(SlotState::kFree, std::memory_order_release);
            continue;
        }
        std::vector<uint8_t> encoded;
        bool is_jpeg = true;
        const int jpg_q = (g_rep.res_mode >= 3) ? 93 : (g_rep.res_mode == 0 ? 84 : 86);
        bool ok = encode_rgba_to_jpeg(s.mapped, s.w, s.h, jpg_q, encoded, is_jpeg);
        if (ok && !encoded.empty()) {
            std::lock_guard lk(g_rep.ring_lock);
            if (g_rep.ring_cap > 0 && !g_rep.ring.empty()) {
                EncodedFrame& dst = g_rep.ring[size_t(g_rep.ring_head)];
                if (g_rep.ring_bytes >= dst.data.size()) g_rep.ring_bytes -= dst.data.size();
                dst.seq = ++g_rep.ring_seq;
                dst.frame_id = s.frame_id;
                dst.present_id = s.present_id;
                dst.timestamp_ns = s.timestamp_ns;
                dst.telemetry_seq = s.telemetry_seq;
                dst.w = s.w;
                dst.h = s.h;
                dst.src_w = s.src_w;
                dst.src_h = s.src_h;
                std::memcpy(dst.crop, s.crop, sizeof(dst.crop));
                dst.is_jpeg = is_jpeg;
                dst.data = std::move(encoded);
                g_rep.ring_bytes += dst.data.size();
                g_rep.ring_head = (g_rep.ring_head + 1) % g_rep.ring_cap;
                if (g_rep.ring_count < g_rep.ring_cap) g_rep.ring_count++;
                plat::set_frame_history_info(g_rep.ring_count, g_rep.ring_seq, dst.w, dst.h, false);
            }
        }
        s.state.store(SlotState::kFree, std::memory_order_release);
    }
}

void ensure_worker_started() {
    if (g_rep.worker_started) return;
    g_rep.worker_stop = false;
    g_rep.worker = std::thread(encoder_thread_main);
    g_rep.worker_started = true;
}

void stop_worker() {
    if (!g_rep.worker_started) return;
    {
        std::lock_guard lk(g_rep.worker_lock);
        g_rep.worker_stop = true;
        g_rep.encode_queue.clear();
    }
    g_rep.worker_cv.notify_all();
    if (g_rep.worker.joinable()) g_rep.worker.join();
    g_rep.worker_started = false;
}

void drain_worker_idle() {
    if (!g_rep.worker_started) return;
    for (int tries = 0; tries < 200; tries++) {
        bool busy = false;
        for (int i = 0; i < kStagingSlots; i++) {
            if (g_rep.slots[i].state.load(std::memory_order_acquire) == SlotState::kEncoding) busy = true;
        }
        if (!busy) break;
        plat::sleep_ns(2'000'000);
    }
}

void destroy_vk_resources() {
    drain_worker_idle();
    VkDevice d = vk_device();
    if (d) {
        if (g_rep.blit_img.view) p_vkDestroyImageView(d, g_rep.blit_img.view, nullptr);
        if (g_rep.blit_img.image) p_vkDestroyImage(d, g_rep.blit_img.image, nullptr);
        if (g_rep.blit_img.memory) p_vkFreeMemory(d, g_rep.blit_img.memory, nullptr);
        g_rep.blit_img = GpuImage{};

        if (g_rep.disp_img.view) p_vkDestroyImageView(d, g_rep.disp_img.view, nullptr);
        if (g_rep.disp_img.image) p_vkDestroyImage(d, g_rep.disp_img.image, nullptr);
        if (g_rep.disp_img.memory) p_vkFreeMemory(d, g_rep.disp_img.memory, nullptr);
        g_rep.disp_img = GpuImage{};

        if (g_rep.disp_buf_mem && g_rep.disp_mapped) p_vkUnmapMemory(d, g_rep.disp_buf_mem);
        if (g_rep.disp_buf) p_vkDestroyBuffer(d, g_rep.disp_buf, nullptr);
        if (g_rep.disp_buf_mem) p_vkFreeMemory(d, g_rep.disp_buf_mem, nullptr);
        g_rep.disp_buf = VK_NULL_HANDLE;
        g_rep.disp_buf_mem = VK_NULL_HANDLE;
        g_rep.disp_mapped = nullptr;
        g_rep.disp_decoded_seq = 0;

        for (int i = 0; i < kStagingSlots; i++) {
            auto& s = g_rep.slots[i];
            if (s.memory && s.mapped) p_vkUnmapMemory(d, s.memory);
            if (s.buffer) p_vkDestroyBuffer(d, s.buffer, nullptr);
            if (s.memory) p_vkFreeMemory(d, s.memory, nullptr);
            s.buffer = VK_NULL_HANDLE;
            s.memory = VK_NULL_HANDLE;
            s.mapped = nullptr;
            s.size = 0;
            s.state.store(SlotState::kFree, std::memory_order_release);
        }
    }
    g_rep.initialized = false;
    g_rep.cap_frames = 0;
    g_rep.res_mode = -1;
    g_rep.cap_w = g_rep.cap_h = 0;
    g_rep.active_slot = -1;
    {
        std::lock_guard lk(g_rep.ring_lock);
        g_rep.ring.clear();
        g_rep.ring_cap = 0;
        g_rep.ring_head = 0;
        g_rep.ring_count = 0;
        g_rep.ring_bytes = 0;
    }
    plat::set_frame_history_info(0, g_rep.ring_seq, 0, 0, false);
    plat::reset_frame_rewind();
}

bool make_rgba_image(uint32_t w, uint32_t h, VkImageUsageFlags usage, bool make_view, GpuImage& out) {
    VkDevice d = vk_device();
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {w, h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    if (p_vkCreateImage(d, &ci, nullptr, &out.image) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    p_vkGetImageMemoryRequirements(d, out.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (p_vkAllocateMemory(d, &ai, nullptr, &out.memory) != VK_SUCCESS) return false;
    if (p_vkBindImageMemory(d, out.image, out.memory, 0) != VK_SUCCESS) return false;
    if (make_view) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = out.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = ci.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (p_vkCreateImageView(d, &vi, nullptr, &out.view) != VK_SUCCESS) return false;
    }
    out.format = ci.format;
    out.width = w;
    out.height = h;
    out.levels = 1;
    out.layers = 1;
    out.view_type = VK_IMAGE_VIEW_TYPE_2D;
    out.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    out.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    return true;
}

bool make_host_buffer(uint64_t bytes, VkBufferUsageFlags usage, VkBuffer& buf, VkDeviceMemory& mem, uint8_t*& mapped) {
    VkDevice d = vk_device();
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = bytes;
    bi.usage = usage;
    if (p_vkCreateBuffer(d, &bi, nullptr, &buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    p_vkGetBufferMemoryRequirements(d, buf, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    // Prefer host-cached coherent memory so background JPEG readback hits CPU caches instead of uncached DRAM.
    const VkMemoryPropertyFlags plain = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const VkMemoryPropertyFlags cached = plain | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    uint32_t mtype = UINT32_MAX;
    VkPhysicalDeviceMemoryProperties mp{};
    p_vkGetPhysicalDeviceMemoryProperties(vk_physical(), &mp);
    for (uint32_t k = 0; k < mp.memoryTypeCount; k++) {
        if ((req.memoryTypeBits >> k & 1) && (mp.memoryTypes[k].propertyFlags & cached) == cached) {
            mtype = k;
            break;
        }
    }
    ai.memoryTypeIndex = (mtype != UINT32_MAX) ? mtype : memory_type(req.memoryTypeBits, plain);
    if (p_vkAllocateMemory(d, &ai, nullptr, &mem) != VK_SUCCESS) return false;
    if (p_vkBindBufferMemory(d, buf, mem, 0) != VK_SUCCESS) return false;
    void* ptr = nullptr;
    if (p_vkMapMemory(d, mem, 0, VK_WHOLE_SIZE, 0, &ptr) != VK_SUCCESS) return false;
    mapped = static_cast<uint8_t*>(ptr);
    return true;
}

bool ensure_util_cmd() {
    if (g_rep.util_pool) return true;
    VkDevice d = vk_device();
    if (!d) return false;
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = vk_queue_family();
    if (p_vkCreateCommandPool(d, &pi, nullptr, &g_rep.util_pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = g_rep.util_pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    if (p_vkAllocateCommandBuffers(d, &ai, &g_rep.util_cb) != VK_SUCCESS) return false;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    return p_vkCreateFence(d, &fi, nullptr, &g_rep.util_fence) == VK_SUCCESS;
}

// One-shot synchronous GPU readback of any color GpuImage (with optional crop & Y-flip) -> JPEG bytes.
bool readback_gpu_image_jpeg(GpuImage& src, const int32_t* crop, bool flip_y, int quality, std::vector<uint8_t>& out,
                             uint32_t& out_w, uint32_t& out_h, bool& out_is_jpeg) {
    out.clear();
    if (!src.image || src.layout == VK_IMAGE_LAYOUT_UNDEFINED || !(src.aspect & VK_IMAGE_ASPECT_COLOR_BIT)) return false;
    if (!ensure_util_cmd()) return false;
    VkDevice d = vk_device();

    int32_t cx = 0, cy = 0, cw = int32_t(src.width), ch = int32_t(src.height);
    if (crop && crop[2] > 0 && crop[3] > 0 && crop[0] + crop[2] <= int32_t(src.width) &&
        crop[1] + crop[3] <= int32_t(src.height)) {
        cx = crop[0];
        cy = crop[1];
        cw = crop[2];
        ch = crop[3];
    }
    if (cw <= 0 || ch <= 0) return false;
    // Cap huge targets to 1280x720 for reasonable report file sizes.
    uint32_t dw = uint32_t(cw), dh = uint32_t(ch);
    if (dw > 1280 || dh > 720) {
        float sc = std::min(1280.0f / float(dw), 720.0f / float(dh));
        dw = std::max(1u, uint32_t(std::round(float(dw) * sc)));
        dh = std::max(1u, uint32_t(std::round(float(dh) * sc)));
    }

    GpuImage tmp;
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    uint8_t* mapped = nullptr;
    uint64_t bytes = uint64_t(dw) * dh * 4;
    bool ok = make_rgba_image(dw, dh, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, false, tmp) &&
              make_host_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, buf, mem, mapped);
    if (ok) {
        VkCommandBuffer cb = g_rep.util_cb;
        p_vkResetCommandBuffer(cb, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        p_vkBeginCommandBuffer(cb, &bi);
        VkImageLayout back = src.layout;
        transition(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        transition(cb, tmp, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[0] = {cx, flip_y ? (cy + ch) : cy, 0};
        blit.srcOffsets[1] = {cx + cw, flip_y ? cy : (cy + ch), 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[0] = {0, 0, 0};
        blit.dstOffsets[1] = {int32_t(dw), int32_t(dh), 1};
        p_vkCmdBlitImage(cb, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tmp.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        transition(cb, tmp, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy r{};
        r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        r.imageExtent = {dw, dh, 1};
        p_vkCmdCopyImageToBuffer(cb, tmp.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &r);
        transition(cb, src, back);
        p_vkEndCommandBuffer(cb);

        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        p_vkResetFences(d, 1, &g_rep.util_fence);
        if (p_vkQueueSubmit(vk_queue(), 1, &si, g_rep.util_fence) == VK_SUCCESS &&
            p_vkWaitForFences(d, 1, &g_rep.util_fence, VK_TRUE, 2'000'000'000ull) == VK_SUCCESS) {
            ok = encode_rgba_to_jpeg(mapped, dw, dh, quality, out, out_is_jpeg);
            if (ok) {
                out_w = dw;
                out_h = dh;
            }
        } else {
            ok = false;
        }
    }
    if (mem && mapped) p_vkUnmapMemory(d, mem);
    if (buf) p_vkDestroyBuffer(d, buf, nullptr);
    if (mem) p_vkFreeMemory(d, mem, nullptr);
    if (tmp.image) p_vkDestroyImage(d, tmp.image, nullptr);
    if (tmp.memory) p_vkFreeMemory(d, tmp.memory, nullptr);
    return ok;
}

void write_bytes_file(const std::string& path, const void* data, size_t size) {
    if (FILE* f = plat::fopen_utf8(path, "wb")) {
        if (size > 0) std::fwrite(data, 1, size, f);
        std::fclose(f);
    }
}

void write_ppm_from_rgb565(const std::string& path, const std::vector<uint8_t>& data, uint32_t w, uint32_t h) {
    if (data.size() < size_t(w) * h * 2) return;
    if (FILE* f = plat::fopen_utf8(path, "wb")) {
        std::fprintf(f, "P6\n%u %u\n255\n", w, h);
        const auto* src = reinterpret_cast<const uint16_t*>(data.data());
        std::vector<uint8_t> row(size_t(w) * 3);
        for (uint32_t y = 0; y < h; y++) {
            for (uint32_t x = 0; x < w; x++) {
                uint16_t p = src[size_t(y) * w + x];
                row[x * 3 + 0] = uint8_t(((p >> 11) & 31) * 255 / 31);
                row[x * 3 + 1] = uint8_t(((p >> 5) & 63) * 255 / 63);
                row[x * 3 + 2] = uint8_t((p & 31) * 255 / 31);
            }
            std::fwrite(row.data(), 1, row.size(), f);
        }
        std::fclose(f);
    }
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (static_cast<unsigned char>(c) >= 0x20) out.push_back(c);
    }
    return out;
}

bool draw_overlaps_roi(const TelemetryDraw& d, bool has_roi, float u0, float v0, float u1, float v1, bool origin_ll) {
    if (!has_roi) return true;
    if (d.flags & kFlagCompute) return true;
    if (d.target_w == 0 || d.target_h == 0) return false;
    // Map normalized top-down game ROI [u0..u1, v0..v1] into this render target's pixel space.
    float rx0 = u0 * float(d.target_w);
    float rx1 = u1 * float(d.target_w);
    float ry0 = (origin_ll ? (1.0f - v1) : v0) * float(d.target_h);
    float ry1 = (origin_ll ? (1.0f - v0) : v1) * float(d.target_h);

    float vx0 = float(d.vp_x), vx1 = float(d.vp_x + d.vp_w);
    float vy0 = float(d.vp_y), vy1 = float(d.vp_y + d.vp_h);
    if (vx1 <= vx0 || vy1 <= vy0) {
        vx0 = 0;
        vx1 = float(d.target_w);
        vy0 = 0;
        vy1 = float(d.target_h);
    }
    if (d.flags & kFlagHasScissor) {
        float sx0 = float(d.sc_x), sx1 = float(d.sc_x + d.sc_w);
        float sy0 = float(d.sc_y), sy1 = float(d.sc_y + d.sc_h);
        vx0 = std::max(vx0, sx0);
        vy0 = std::max(vy0, sy0);
        vx1 = std::min(vx1, sx1);
        vy1 = std::min(vy1, sy1);
    }
    return vx1 > rx0 && vx0 < rx1 && vy1 > ry0 && vy0 < ry1;
}

void write_telemetry_json(const std::string& path, const FrameTelemetry& ft, bool has_roi, float u0, float v0, float u1,
                          float v1) {
    std::ostringstream os;
    os << "{\n";
    os << "  \"frame_id\": " << ft.frame_id << ",\n";
    os << "  \"present_id\": " << ft.present_id << ",\n";
    os << "  \"win_size\": [" << ft.win_w << ", " << ft.win_h << "],\n";
    os << "  \"crop\": [" << ft.crop[0] << ", " << ft.crop[1] << ", " << ft.crop[2] << ", " << ft.crop[3] << "],\n";
    os << "  \"frameskipped\": " << (ft.frameskipped ? "true" : "false") << ",\n";
    os << "  \"origin_lower_left\": " << (ft.origin_ll ? "true" : "false") << ",\n";
    os << "  \"total_draws\": " << ft.total_draws << ",\n";
    os << "  \"total_dispatches\": " << ft.total_dispatches << ",\n";
    os << "  \"anomalies\": {\"no_program\": " << ft.anomaly_no_program << ", \"no_pipeline\": " << ft.anomaly_no_pipeline
       << ", \"no_indices\": " << ft.anomaly_no_indices << ", \"skipped_copy\": " << ft.anomaly_skipped_copy
       << ", \"undef_tex_draws\": " << ft.undef_tex_draws << ", \"self_sample_draws\": " << ft.self_sample_draws
       << ", \"missing_tex_draws\": " << ft.missing_tex_draws << "},\n";
    os << "  \"draws\": [\n";
    for (size_t i = 0; i < ft.draws.size(); i++) {
        const auto& d = ft.draws[i];
        bool ov = draw_overlaps_roi(d, has_roi, u0, v0, u1, v1, ft.origin_ll != 0);
        char hex_c0[24], hex_dp[24];
        std::snprintf(hex_c0, sizeof hex_c0, "0x%llx", (unsigned long long)d.color0_tex);
        std::snprintf(hex_dp, sizeof hex_dp, "0x%llx", (unsigned long long)d.depth_tex);
        os << "    {\"seq\": " << d.draw_seq
           << ", \"type\": \"" << ((d.flags & kFlagCompute) ? "compute" : "draw") << "\""
           << ", \"overlaps_roi\": " << (ov ? "true" : "false")
           << ", \"vs\": \"" << shader_name_pub(d.vs_id) << "\""
           << ", \"fs\": \"" << shader_name_pub(d.fs_id) << "\""
           << ", \"cs\": \"" << shader_name_pub(d.cs_id) << "\""
           << ", \"color0\": \"" << hex_c0 << "\", \"depth\": \"" << hex_dp << "\""
           << ", \"target\": [" << d.target_w << ", " << d.target_h << "]"
           << ", \"fmt\": [" << d.color_fmt << ", " << d.depth_fmt << "]"
           << ", \"vp\": [" << d.vp_x << ", " << d.vp_y << ", " << d.vp_w << ", " << d.vp_h << "]"
           << ", \"sc\": [" << d.sc_x << ", " << d.sc_y << ", " << d.sc_w << ", " << d.sc_h << "]"
           << ", \"verts\": " << d.vert_count << ", \"inst\": " << d.instances
           << ", \"tex_count\": " << int(d.tex_count)
           << ", \"tex0\": [" << d.tex0_w << ", " << d.tex0_h << ", " << d.tex0_fmt << "]"
           << ", \"flags\": " << d.flags
           << ", \"anom\": \""
           << ((d.flags & kFlagUndefTex) ? "UNDEF_TEX " : "")
           << ((d.flags & kFlagSelfSample) ? "SELF_SAMPLE " : "")
           << ((d.flags & kFlagMissingTex) ? "MISSING_TEX " : "")
           << "\""
           << "}" << (i + 1 < ft.draws.size() ? ",\n" : "\n");
    }
    os << "  ]\n}\n";
    std::string body = os.str();
    write_bytes_file(path, body.data(), body.size());
}

void finish_deep_capture_gpu(uint64_t frame_id) {
    if (!g_deep.armed.exchange(false, std::memory_order_acq_rel)) return;
    std::string dir = plat::data_root() + "/deep_capture";
    plat::make_dirs(dir);
    std::lock_guard lk(g_deep.lock);
    g_deep.saved_files.clear();
    g_deep.captured_frame = frame_id;
    std::string trace_path = dir + "/deep_trace.txt";
    write_bytes_file(trace_path, g_deep.trace.data(), g_deep.trace.size());
    g_deep.saved_files.push_back("deep_trace.txt");

    int idx = 0;
    for (uint64_t tex_handle : g_deep.targets) {
        if (idx >= 6) break;
        GpuImage* img = image_of(tex_handle);
        if (!img || !img->image || img->layout == VK_IMAGE_LAYOUT_UNDEFINED || !(img->aspect & VK_IMAGE_ASPECT_COLOR_BIT))
            continue;
        std::vector<uint8_t> jpg;
        uint32_t w = 0, h = 0;
        bool is_jpg = true;
        if (readback_gpu_image_jpeg(*img, nullptr, origin_lower_left(), 90, jpg, w, h, is_jpg)) {
            char name[96];
            std::snprintf(name, sizeof name, "target_%d_%llx_%ux%u_f%x.%s", idx, (unsigned long long)tex_handle, w, h,
                          img->nvn_format, is_jpg ? "jpg" : "ppm");
            std::string full = dir + "/" + name;
            if (is_jpg) write_bytes_file(full, jpg.data(), jpg.size());
            else write_ppm_from_rgb565(full, jpg, w, h);
            g_deep.saved_files.push_back(name);
            idx++;
        }
    }
    g_deep.ready.store(true, std::memory_order_release);
    log("studio: deep capture completed for frame %llu (%d render targets, %zu trace bytes)",
        (unsigned long long)frame_id, idx, g_deep.trace.size());
}

}  // namespace

// ---- Public API -------------------------------------------------------------------------------------------------

void studio_log_line(const char* line) {
    if (!line) return;
    std::lock_guard lk(g_log_ring_lock);
    LogEntry& e = g_log_ring[g_log_ring_head];
    e.frame = g_frame.load(std::memory_order_relaxed);
    e.ns = plat::monotonic_ns();
    e.line = line;
    g_log_ring_head = (g_log_ring_head + 1) % kLogRingCap;
    if (g_log_ring_count < kLogRingCap) g_log_ring_count++;
}

int studio_history_capacity() { return g_rep.initialized ? g_rep.cap_frames : 0; }
int studio_history_quality() { return g_rep.initialized ? g_rep.res_mode : -1; }

void studio_history_sync(int want_frames, int quality) {
    quality = std::clamp(quality, 0, 3);
    if (want_frames <= 0) {
        if (g_rep.initialized) destroy_vk_resources();
        g_rep.failed_cap = 0;
        g_rep.failed_res = -1;
        return;
    }
    if (g_rep.initialized && g_rep.cap_frames == want_frames && g_rep.res_mode == quality) return;
    if (!g_rep.initialized && g_rep.failed_cap == want_frames && g_rep.failed_res == quality) return;
    if (g_rep.initialized) destroy_vk_resources();

    VkDevice d = vk_device();
    if (!d) return;

    // Option C Async RAM JPEG sizes: 0 = 360p (640x360), 1 = 540p (960x540), 2/3 = 720p (1280x720)
    const uint32_t w = (quality == 0) ? 640u : (quality == 1 ? 960u : 1280u);
    const uint32_t h = (quality == 0) ? 360u : (quality == 1 ? 540u : 720u);
    const uint64_t frame_bytes = uint64_t(w) * h * 4;

    bool ok = make_rgba_image(w, h, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, false,
                              g_rep.blit_img) &&
              make_rgba_image(w, h, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, true,
                              g_rep.disp_img) &&
              make_host_buffer(frame_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, g_rep.disp_buf, g_rep.disp_buf_mem,
                               g_rep.disp_mapped);
    for (int i = 0; ok && i < kStagingSlots; i++) {
        auto& s = g_rep.slots[i];
        ok = make_host_buffer(frame_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, s.buffer, s.memory, s.mapped);
        s.size = frame_bytes;
        s.state.store(SlotState::kFree, std::memory_order_release);
    }
    if (!ok) {
        destroy_vk_resources();
        g_rep.failed_cap = want_frames;
        g_rep.failed_res = quality;
        log("studio: async replay ring allocation failed (%d frames @ %ux%u)", want_frames, w, h);
        return;
    }

    ensure_gfx();
    ensure_worker_started();
    {
        std::lock_guard lk(g_rep.ring_lock);
        g_rep.ring.clear();
        g_rep.ring.resize(size_t(want_frames));
        g_rep.ring_cap = want_frames;
        g_rep.ring_head = 0;
        g_rep.ring_count = 0;
        g_rep.ring_bytes = 0;
    }
    g_rep.initialized = true;
    g_rep.cap_frames = want_frames;
    g_rep.res_mode = quality;
    g_rep.cap_w = w;
    g_rep.cap_h = h;
    g_rep.failed_cap = 0;
    g_rep.failed_res = -1;
    g_rep.last_capture_ns = 0;
    plat::set_frame_history_info(0, g_rep.ring_seq, w, h, false);
    log("studio: async RAM JPEG replay ring ready (%d frames @ %ux%u Q%d, %.1f MB staging)", want_frames, w, h, quality,
        double(frame_bytes * (kStagingSlots + 1)) / (1024.0 * 1024.0));
}

bool studio_present_capture(VkCommandBuffer cb, GpuImage& src, const int32_t* crop, uint64_t frame_id,
                            uint64_t present_id, uint64_t now_ns, bool frameskipped) {
    // Always publish this frame's NVN draw telemetry once per live present.
    const uint64_t telem_seq = publish_current_telemetry(frame_id, present_id, now_ns, src.width, src.height, crop,
                                                         frameskipped);

    if (!g_rep.initialized || g_rep.cap_frames <= 0 || !src.image || !src.width || !src.height) return false;

    // Reclaim any dangling slot if a previous present aborted before studio_present_submitted().
    if (g_rep.active_slot >= 0 && g_rep.active_slot < kStagingSlots) {
        g_rep.slots[g_rep.active_slot].submit_serial = 0;
        g_rep.slots[g_rep.active_slot].state.store(SlotState::kFree, std::memory_order_release);
        g_rep.active_slot = -1;
    }

    // 1. Promote any finished GPU staging slots to the background JPEG encoder (non-blocking!).
    const uint64_t completed = async_gpu() ? frame_completed() : UINT64_MAX;
    for (int i = 0; i < kStagingSlots; i++) {
        auto& s = g_rep.slots[i];
        if (s.state.load(std::memory_order_acquire) == SlotState::kGpuPending && s.submit_serial <= completed) {
            s.state.store(SlotState::kEncoding, std::memory_order_release);
            {
                std::lock_guard lk(g_rep.worker_lock);
                g_rep.encode_queue.push_back(i);
            }
            g_rep.worker_cv.notify_one();
        }
    }

    // 2. Smart capture cadence: at 30 Hz mode (default for SD680), skip if < 28 ms since last capture.
    const int rate = plat::replay_capture_rate();
    if (rate <= 35 && g_rep.last_capture_ns > 0 && now_ns > g_rep.last_capture_ns &&
        (now_ns - g_rep.last_capture_ns) < 28'000'000ull && !g_deep.armed.load(std::memory_order_relaxed)) {
        return false;
    }

    // 3. Pick a free staging slot; if all busy, drop this capture frame without stalling!
    int free_idx = -1;
    for (int i = 0; i < kStagingSlots; i++) {
        if (g_rep.slots[i].state.load(std::memory_order_acquire) == SlotState::kFree) {
            free_idx = i;
            break;
        }
    }
    if (free_idx < 0) return false;

    int32_t cx = 0, cy = 0, cw = int32_t(src.width), ch = int32_t(src.height);
    if (crop && crop[2] > 0 && crop[3] > 0 && crop[0] + crop[2] <= int32_t(src.width) &&
        crop[1] + crop[3] <= int32_t(src.height)) {
        cx = crop[0];
        cy = crop[1];
        cw = crop[2];
        ch = crop[3];
    }

    transition(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    transition(cb, g_rep.blit_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    // Flip Y during hardware blit if origin_lower_left() so stored JPEGs are always upright!
    const bool flip = origin_lower_left();
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[0] = {cx, flip ? (cy + ch) : cy, 0};
    blit.srcOffsets[1] = {cx + cw, flip ? cy : (cy + ch), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[0] = {0, 0, 0};
    blit.dstOffsets[1] = {int32_t(g_rep.cap_w), int32_t(g_rep.cap_h), 1};
    p_vkCmdBlitImage(cb, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_rep.blit_img.image,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

    transition(cb, g_rep.blit_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    StagingSlot& s = g_rep.slots[free_idx];
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {g_rep.cap_w, g_rep.cap_h, 1};
    p_vkCmdCopyImageToBuffer(cb, g_rep.blit_img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.buffer, 1, &copy);

    s.frame_id = frame_id;
    s.present_id = present_id;
    s.timestamp_ns = now_ns;
    s.telemetry_seq = telem_seq;
    s.w = g_rep.cap_w;
    s.h = g_rep.cap_h;
    s.src_w = src.width;
    s.src_h = src.height;
    s.crop[0] = cx;
    s.crop[1] = cy;
    s.crop[2] = cw;
    s.crop[3] = ch;
    s.submit_serial = UINT64_MAX;
    s.state.store(SlotState::kGpuPending, std::memory_order_release);
    g_rep.active_slot = free_idx;
    g_rep.last_capture_ns = now_ns;
    return true;
}

void studio_present_submitted(uint64_t submit_serial) {
    if (g_rep.active_slot >= 0 && g_rep.active_slot < kStagingSlots) {
        int idx = g_rep.active_slot;
        g_rep.active_slot = -1;
        StagingSlot& s = g_rep.slots[idx];
        if (submit_serial == 0) {
            if (async_gpu()) {
                // Async submit failed or was skipped without queuing commands: release the slot so it never leaks.
                s.submit_serial = 0;
                s.state.store(SlotState::kFree, std::memory_order_release);
            } else {
                // Synchronous path: GPU work is already finished, hand to encoder immediately.
                s.submit_serial = 0;
                s.state.store(SlotState::kEncoding, std::memory_order_release);
                {
                    std::lock_guard lk(g_rep.worker_lock);
                    g_rep.encode_queue.push_back(idx);
                }
                g_rep.worker_cv.notify_one();
            }
        } else {
            s.submit_serial = submit_serial;
        }
    }
    if (g_deep.armed.load(std::memory_order_acquire)) {
        if (async_gpu()) frame_wait_all();
        finish_deep_capture_gpu(g_frame.load(std::memory_order_relaxed));
    }
}

GpuImage* studio_present_rewind_image_exact(VkCommandBuffer cb, int rewind_offset) {
    if (!g_rep.initialized || rewind_offset < 0 || !g_rep.disp_img.image || !g_rep.disp_mapped) return nullptr;

    // Wait for any in-flight GPU work before draining pending capture slots and before overwriting the single
    // display upload buffer (disp_mapped) / disp_img during paused playback or scrubbing.
    if (async_gpu()) frame_wait_all();

    // Drain any already-completed GPU staging slots first so recent frames appear immediately upon pausing.
    const uint64_t completed = async_gpu() ? frame_completed() : UINT64_MAX;
    for (int i = 0; i < kStagingSlots; i++) {
        auto& s = g_rep.slots[i];
        if (s.state.load(std::memory_order_acquire) == SlotState::kGpuPending && s.submit_serial <= completed) {
            s.state.store(SlotState::kEncoding, std::memory_order_release);
            {
                std::lock_guard lk(g_rep.worker_lock);
                g_rep.encode_queue.push_back(i);
            }
            g_rep.worker_cv.notify_one();
        }
    }

    uint64_t seq = 0;
    uint32_t fw = 0, fh = 0;
    bool is_jpeg = true;
    std::vector<uint8_t> copy_bytes;
    {
        std::lock_guard lk(g_rep.ring_lock);
        if (g_rep.ring_cap <= 0 || rewind_offset >= g_rep.ring_count) return nullptr;
        int idx = (g_rep.ring_head - 1 - rewind_offset + g_rep.ring_cap * 2) % g_rep.ring_cap;
        const EncodedFrame& f = g_rep.ring[size_t(idx)];
        if (f.data.empty() || f.w != g_rep.cap_w || f.h != g_rep.cap_h) return nullptr;
        seq = f.seq;
        if (seq == g_rep.disp_decoded_seq) {
            return &g_rep.disp_img;
        }
        fw = f.w;
        fh = f.h;
        is_jpeg = f.is_jpeg;
        copy_bytes = f.data;
    }

    if (!decode_frame_to_rgba(copy_bytes, is_jpeg, fw, fh, g_rep.disp_mapped)) return nullptr;

    transition(cb, g_rep.disp_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {fw, fh, 1};
    p_vkCmdCopyBufferToImage(cb, g_rep.disp_buf, g_rep.disp_img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    transition(cb, g_rep.disp_img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    g_rep.disp_decoded_seq = seq;
    return &g_rep.disp_img;
}

GpuImage* studio_present_rewind_image(VkCommandBuffer cb, int rewind_offset) {
    return rewind_offset > 0 ? studio_present_rewind_image_exact(cb, rewind_offset) : nullptr;
}

void studio_service_live_capture(VkCommandBuffer, GpuImage& src, const int32_t* crop) {
    if (!g_rep.live_req.exchange(false, std::memory_order_acq_rel)) return;
    if (async_gpu()) frame_wait_all();
    std::vector<uint8_t> jpg;
    uint32_t w = 0, h = 0;
    bool is_jpeg = true;
    readback_gpu_image_jpeg(src, crop, origin_lower_left(), 92, jpg, w, h, is_jpeg);
    {
        std::lock_guard lk(g_rep.live_lock);
        g_rep.live_jpeg = std::move(jpg);
        g_rep.live_w = w;
        g_rep.live_h = h;
        g_rep.live_is_jpeg = is_jpeg;
        g_rep.live_gen++;
    }
    g_rep.live_cv.notify_all();
}

void studio_release_vk() {
    stop_worker();
    destroy_vk_resources();
    VkDevice d = vk_device();
    if (d) {
        if (g_rep.util_fence) p_vkDestroyFence(d, g_rep.util_fence, nullptr);
        if (g_rep.util_pool) p_vkDestroyCommandPool(d, g_rep.util_pool, nullptr);
    }
    g_rep.util_fence = VK_NULL_HANDLE;
    g_rep.util_pool = VK_NULL_HANDLE;
    g_rep.util_cb = VK_NULL_HANDLE;
}

// ---- Per-Frame NVN Draw Telemetry Hooks -------------------------------------------------------------------------

void studio_record_draw(const Targets& t, uint32_t, bool indexed, const Cmd& c, const ShaderInfo* vs,
                        const ShaderInfo* fs, const std::vector<replay::ResolvedTexture>& resolved,
                        bool is_window_target) {
    const bool deep = g_deep.armed.load(std::memory_order_relaxed);
    if (!deep && (!plat::replay_telemetry_enabled() || !plat::rewind_buffer_enabled())) return;

    g_cur_telem.total_draws++;

    // Per-submit single-entry handle caches: avoids ~5,500 shared_lock(objects_lock()) + hash lookups per frame
    // when hundreds of consecutive draws share the same render target, depth buffer, and sprite atlas texture.
    static uint64_t s_cache_submit = 0;
    static uint64_t s_c0_key = 0, s_dt_key = 0, s_rt_key = 0;
    static const Texture* s_c0_tex = nullptr;
    static const Texture* s_dt_tex = nullptr;
    static const GpuImage* s_c0_img = nullptr;
    static const GpuImage* s_rt_img = nullptr;
    const uint64_t cur_submit = submit_start_ns();
    if (cur_submit != s_cache_submit) {
        s_cache_submit = cur_submit;
        s_c0_key = s_dt_key = s_rt_key = 0;
        s_c0_tex = s_dt_tex = nullptr;
        s_c0_img = s_rt_img = nullptr;
    }

    const uint64_t c0_handle = t.color_count ? t.colors[0] : 0;
    const Texture* t0 = nullptr;
    const GpuImage* c0_img = nullptr;
    if (c0_handle) {
        if (c0_handle == s_c0_key) {
            t0 = s_c0_tex;
            c0_img = s_c0_img;
        } else {
            t0 = get<Texture>(c0_handle);
            c0_img = image_of(c0_handle);
            s_c0_key = c0_handle;
            s_c0_tex = t0;
            s_c0_img = c0_img;
        }
    }
    const Texture* dt = nullptr;
    if (t.depth) {
        if (t.depth == s_dt_key) {
            dt = s_dt_tex;
        } else {
            dt = get<Texture>(t.depth);
            s_dt_key = t.depth;
            s_dt_tex = dt;
        }
    }

    uint32_t flags = 0;
    if (indexed) flags |= kFlagIndexed;
    if (replay::g_state.depth.depth_test) flags |= kFlagDepthTest;
    if (replay::g_state.depth.depth_write) flags |= kFlagDepthWrite;
    if (replay::g_state.depth.stencil_test) flags |= kFlagStencilTest;
    if (replay::g_state.color.blend_enable[0]) flags |= kFlagBlendEnable;
    if (replay::g_state.color.alpha_test) flags |= kFlagAlphaTest;
    if (replay::g_state.polygon.cull != 0) flags |= kFlagCullEnable;
    if (is_window_target) flags |= kFlagWindowTarget;
    if (replay::g_state.has_scissor) flags |= kFlagHasScissor;

    uint16_t tex0_w = 0, tex0_h = 0, tex0_fmt = 0;
    for (size_t k = 0; k < resolved.size(); k++) {
        const auto& rt = resolved[k];
        if (!rt.texture) {
            flags |= kFlagMissingTex;
            continue;
        }
        const GpuImage* img = nullptr;
        if (rt.texture == s_rt_key) {
            img = s_rt_img;
        } else {
            img = image_of(rt.texture);
            s_rt_key = rt.texture;
            s_rt_img = img;
        }
        if (img) {
            if (img->layout == VK_IMAGE_LAYOUT_UNDEFINED) flags |= kFlagUndefTex;
            if (img->rendered) flags |= kFlagRtTex;
            if (c0_img && img == c0_img) flags |= kFlagSelfSample;
            if (k == 0) {
                tex0_w = uint16_t(std::min<uint32_t>(img->width, 65535));
                tex0_h = uint16_t(std::min<uint32_t>(img->height, 65535));
                tex0_fmt = uint16_t(img->nvn_format & 0xFFFFu);
            }
        }
    }
    if (flags & kFlagUndefTex) g_cur_telem.undef_tex_draws++;
    if (flags & kFlagSelfSample) g_cur_telem.self_sample_draws++;
    if (flags & kFlagMissingTex) g_cur_telem.missing_tex_draws++;

    if (g_cur_telem.draws.size() < kMaxDrawsPerFrame) {
        TelemetryDraw d{};
        d.color0_tex = t.color_count ? t.colors[0] : 0;
        d.depth_tex = t.depth;
        d.vs_id = intern_shader_gpu(vs);
        d.fs_id = intern_shader_gpu(fs);
        d.cs_id = 0;
        d.draw_seq = uint16_t(std::min<uint32_t>(g_cur_telem.total_draws, 65535));
        d.target_w = t0 ? uint16_t(std::min<uint32_t>(t0->width, 65535)) : (dt ? uint16_t(std::min<uint32_t>(dt->width, 65535)) : 0);
        d.target_h = t0 ? uint16_t(std::min<uint32_t>(t0->height, 65535)) : (dt ? uint16_t(std::min<uint32_t>(dt->height, 65535)) : 0);
        d.color_fmt = t0 ? uint16_t(t0->format & 0xFFFFu) : 0;
        d.depth_fmt = dt ? uint16_t(dt->format & 0xFFFFu) : 0;
        if (replay::g_state.has_viewport) {
            d.vp_x = int16_t(std::clamp(replay::g_state.viewport[0], -32768, 32767));
            d.vp_y = int16_t(std::clamp(replay::g_state.viewport[1], -32768, 32767));
            d.vp_w = int16_t(std::clamp(replay::g_state.viewport[2], -32768, 32767));
            d.vp_h = int16_t(std::clamp(replay::g_state.viewport[3], -32768, 32767));
        } else {
            d.vp_w = int16_t(std::min<uint16_t>(d.target_w, 32767));
            d.vp_h = int16_t(std::min<uint16_t>(d.target_h, 32767));
        }
        if (replay::g_state.has_scissor) {
            d.sc_x = int16_t(std::clamp(replay::g_state.scissor[0], -32768, 32767));
            d.sc_y = int16_t(std::clamp(replay::g_state.scissor[1], -32768, 32767));
            d.sc_w = int16_t(std::clamp(replay::g_state.scissor[2], -32768, 32767));
            d.sc_h = int16_t(std::clamp(replay::g_state.scissor[3], -32768, 32767));
        }
        d.vert_count = uint32_t(indexed ? c.i[0] : c.i[1]);
        d.instances = uint16_t(std::clamp(c.i[3] > 0 ? c.i[3] : 1, 1, 65535));
        d.color_count = uint8_t(std::min<uint32_t>(t.color_count, 8));
        d.tex_count = uint8_t(std::min<size_t>(resolved.size(), 255));
        d.tex0_w = tex0_w;
        d.tex0_h = tex0_h;
        d.tex0_fmt = tex0_fmt;
        d.depth_func = uint8_t(replay::g_state.depth.depth_func & 0xFu);
        d.blend_src_dst = uint8_t((replay::g_state.blend[0].src_rgb & 0xFu) |
                                  ((replay::g_state.blend[0].dst_rgb & 0xFu) << 4));
        d.flags = flags;
        g_cur_telem.draws.push_back(d);
    }

    if (deep) {
        std::lock_guard lk(g_deep.lock);
        if (t.color_count && t.colors[0] && g_deep.targets.size() < 6) {
            if (std::find(g_deep.targets.begin(), g_deep.targets.end(), t.colors[0]) == g_deep.targets.end()) {
                if (t0 && t0->width >= 128 && t0->height >= 128) g_deep.targets.push_back(t.colors[0]);
            }
        }
        if (g_deep.trace.size() < 512 * 1024) {
            char b[512];
            std::snprintf(b, sizeof b,
                          "draw#%u tgt=%llx(%ux%u f%x) depth=%llx(f%x dt=%u dw=%u df=%u st=%u) blend=%u(%u/%u) "
                          "vp=%d,%d,%d,%d sc=%d,%d,%d,%d vs=%s fs=%s %s=%d tex=%zu%s%s%s\n",
                          g_cur_telem.total_draws, (unsigned long long)(t.color_count ? t.colors[0] : 0),
                          t0 ? t0->width : 0, t0 ? t0->height : 0, t0 ? t0->format : 0, (unsigned long long)t.depth,
                          dt ? dt->format : 0, replay::g_state.depth.depth_test, replay::g_state.depth.depth_write,
                          replay::g_state.depth.depth_func, replay::g_state.depth.stencil_test,
                          replay::g_state.color.blend_enable[0], replay::g_state.blend[0].src_rgb,
                          replay::g_state.blend[0].dst_rgb, replay::g_state.viewport[0], replay::g_state.viewport[1],
                          replay::g_state.viewport[2], replay::g_state.viewport[3], replay::g_state.scissor[0],
                          replay::g_state.scissor[1], replay::g_state.scissor[2], replay::g_state.scissor[3],
                          vs ? vs->hash.c_str() : "-", fs ? fs->hash.c_str() : "-", indexed ? "idx" : "arr",
                          indexed ? c.i[0] : c.i[1], resolved.size(), (flags & kFlagUndefTex) ? " [UNDEF_TEX]" : "",
                          (flags & kFlagSelfSample) ? " [SELF_SAMPLE]" : "",
                          (flags & kFlagMissingTex) ? " [MISSING_TEX]" : "");
            g_deep.trace += b;
        }
    }
}

void studio_record_dispatch(const ShaderInfo* cs, uint32_t x, uint32_t y, uint32_t z) {
    const bool deep = g_deep.armed.load(std::memory_order_relaxed);
    if (!deep && (!plat::replay_telemetry_enabled() || !plat::rewind_buffer_enabled())) return;
    g_cur_telem.total_dispatches++;
    if (g_cur_telem.draws.size() < kMaxDrawsPerFrame) {
        TelemetryDraw d{};
        d.cs_id = intern_shader_gpu(cs);
        d.draw_seq = uint16_t(std::min<uint32_t>(g_cur_telem.total_draws + g_cur_telem.total_dispatches, 65535));
        d.vp_w = int16_t(std::min<uint32_t>(x, 32767));
        d.vp_h = int16_t(std::min<uint32_t>(y, 32767));
        d.vert_count = x * y * z;
        d.flags = kFlagCompute;
        g_cur_telem.draws.push_back(d);
    }
    if (deep) {
        std::lock_guard lk(g_deep.lock);
        if (g_deep.trace.size() < 512 * 1024) {
            char b[160];
            std::snprintf(b, sizeof b, "dispatch#%u cs=%s groups=%ux%ux%u\n", g_cur_telem.total_dispatches,
                          cs ? cs->hash.c_str() : "-", x, y, z);
            g_deep.trace += b;
        }
    }
}

void studio_note_anomaly(StudioAnomaly kind) {
    if (!plat::replay_telemetry_enabled() || !plat::rewind_buffer_enabled()) return;
    switch (kind) {
        case kAnomalyNoProgram: g_cur_telem.anomaly_no_program++; break;
        case kAnomalyNoPipeline: g_cur_telem.anomaly_no_pipeline++; break;
        case kAnomalyNoIndices: g_cur_telem.anomaly_no_indices++; break;
        case kAnomalySkippedCopy: g_cur_telem.anomaly_skipped_copy++; break;
    }
}

// ---- Studio Control, Query & Export APIs ------------------------------------------------------------------------

void studio_arm_deep_capture() {
    {
        std::lock_guard lk(g_deep.lock);
        g_deep.trace.clear();
        g_deep.targets.clear();
        g_deep.saved_files.clear();
        g_deep.captured_frame = 0;
    }
    g_deep.ready.store(false, std::memory_order_release);
    g_deep.armed.store(true, std::memory_order_release);
    plat::request_frame_step_exact(1);
}

bool studio_has_deep_capture() { return g_deep.ready.load(std::memory_order_acquire); }

void studio_clear_deep_capture() {
    g_deep.armed.store(false, std::memory_order_release);
    g_deep.ready.store(false, std::memory_order_release);
    std::lock_guard lk(g_deep.lock);
    g_deep.trace.clear();
    g_deep.targets.clear();
    g_deep.saved_files.clear();
}

float studio_get_memory_mb() {
    uint64_t bytes = 0;
    {
        std::lock_guard lk(g_rep.ring_lock);
        bytes += g_rep.ring_bytes;
    }
    if (g_rep.initialized) {
        bytes += uint64_t(g_rep.cap_w) * g_rep.cap_h * 4 * (kStagingSlots + 2);
    }
    {
        std::lock_guard lk(g_telem_lock);
        for (const auto& ft : g_telem_ring) {
            bytes += sizeof(FrameTelemetry) + ft.draws.capacity() * sizeof(TelemetryDraw);
        }
    }
    return float(double(bytes) / (1024.0 * 1024.0));
}

std::string studio_get_frame_info_json(int rewind_offset) {
    uint64_t frame_id = g_frame.load(std::memory_order_relaxed);
    uint64_t present_id = 0;
    uint64_t telem_seq = 0;
    uint32_t w = g_rep.cap_w, h = g_rep.cap_h;
    uint64_t jpeg_bytes = 0;
    int hist_count = 0;
    int64_t age_ms = 0;

    {
        std::lock_guard lk(g_rep.ring_lock);
        hist_count = g_rep.ring_count;
        if (hist_count > 0) {
            int off = std::clamp(rewind_offset, 0, hist_count - 1);
            int idx = (g_rep.ring_head - 1 - off + g_rep.ring_cap * 2) % g_rep.ring_cap;
            int live_idx = (g_rep.ring_head - 1 + g_rep.ring_cap) % g_rep.ring_cap;
            const EncodedFrame& f = g_rep.ring[size_t(idx)];
            const EncodedFrame& live = g_rep.ring[size_t(live_idx)];
            if (f.seq != 0) {
                if (rewind_offset > 0) {
                    frame_id = f.frame_id;
                    present_id = f.present_id;
                    w = f.w;
                    h = f.h;
                } else {
                    w = f.src_w ? f.src_w : g_rep.cap_w;
                    h = f.src_h ? f.src_h : g_rep.cap_h;
                    present_id = live.present_id;
                }
                telem_seq = f.telemetry_seq;
                jpeg_bytes = f.data.size();
                if (live.timestamp_ns >= f.timestamp_ns) {
                    age_ms = int64_t((live.timestamp_ns - f.timestamp_ns) / 1'000'000ull);
                }
            }
        }
    }

    uint32_t draws = 0, dispatches = 0, anomalies = 0;
    {
        std::lock_guard lk(g_telem_lock);
        if (const FrameTelemetry* ft = find_telemetry_locked(telem_seq, frame_id)) {
            draws = ft->total_draws;
            dispatches = ft->total_dispatches;
            anomalies = ft->anomaly_no_program + ft->anomaly_no_pipeline + ft->anomaly_no_indices +
                        ft->anomaly_skipped_copy + ft->undef_tex_draws + ft->self_sample_draws;
        }
    }

    char buf[384];
    std::snprintf(buf, sizeof buf,
                  "{\"frame\":%llu,\"present\":%llu,\"w\":%u,\"h\":%u,\"draws\":%u,\"dispatches\":%u,"
                  "\"anomalies\":%u,\"jpegBytes\":%llu,\"ageMs\":%lld,\"histCount\":%d,\"memMb\":%.1f,"
                  "\"deepReady\":%s}",
                  (unsigned long long)frame_id, (unsigned long long)present_id, w, h, draws, dispatches, anomalies,
                  (unsigned long long)jpeg_bytes, (long long)age_ms, hist_count, double(studio_get_memory_mb()),
                  studio_has_deep_capture() ? "true" : "false");
    return buf;
}

static bool capture_live_frame_sync(std::vector<uint8_t>& out, uint32_t& out_w, uint32_t& out_h, bool& out_is_jpeg) {
    uint64_t prev_gen = 0;
    {
        std::lock_guard lk(g_rep.live_lock);
        prev_gen = g_rep.live_gen;
    }
    g_rep.live_req.store(true, std::memory_order_release);
    plat::request_paused_redraw();

    std::unique_lock lk(g_rep.live_lock);
    bool got = g_rep.live_cv.wait_for(lk, std::chrono::milliseconds(800),
                                      [prev_gen] { return g_rep.live_gen != prev_gen; });
    if (got && !g_rep.live_jpeg.empty()) {
        out = g_rep.live_jpeg;
        out_w = g_rep.live_w;
        out_h = g_rep.live_h;
        out_is_jpeg = g_rep.live_is_jpeg;
        return true;
    }
    return false;
}

std::vector<uint8_t> studio_get_frame_jpeg(int rewind_offset) {
    if (rewind_offset <= 0) {
        std::vector<uint8_t> live;
        uint32_t w = 0, h = 0;
        bool is_jpg = true;
        if (capture_live_frame_sync(live, w, h, is_jpg) && is_jpg) return live;
    }
    std::lock_guard lk(g_rep.ring_lock);
    if (g_rep.ring_cap <= 0 || g_rep.ring_count <= 0) return {};
    int off = std::clamp(rewind_offset, 0, g_rep.ring_count - 1);
    int idx = (g_rep.ring_head - 1 - off + g_rep.ring_cap * 2) % g_rep.ring_cap;
    const EncodedFrame& f = g_rep.ring[size_t(idx)];
    return f.is_jpeg ? f.data : std::vector<uint8_t>{};
}

bool studio_export_bug_report(const BugReportParams& p, std::string& err_out) {
    if (p.out_dir.empty()) {
        err_out = "empty output directory";
        return false;
    }
    std::string frames_dir = p.out_dir + "/frames";
    std::string telem_dir = p.out_dir + "/telemetry";
    plat::make_dirs(p.out_dir);
    plat::make_dirs(frames_dir);
    plat::make_dirs(telem_dir);

    auto get_slot_copy = [](int offset, EncodedFrame& out) -> bool {
        std::lock_guard lk(g_rep.ring_lock);
        if (g_rep.ring_cap <= 0 || g_rep.ring_count <= 0) return false;
        int off = std::clamp(offset, 0, g_rep.ring_count - 1);
        int idx = (g_rep.ring_head - 1 - off + g_rep.ring_cap * 2) % g_rep.ring_cap;
        const EncodedFrame& f = g_rep.ring[size_t(idx)];
        if (f.data.empty()) return false;
        out = f;
        return true;
    };

    auto save_frame = [&](int offset, const std::string& stem, EncodedFrame& meta_out) -> bool {
        if (offset == 0) {
            std::vector<uint8_t> live;
            uint32_t w = 0, h = 0;
            bool is_jpg = true;
            get_slot_copy(0, meta_out);
            if (capture_live_frame_sync(live, w, h, is_jpg) && !live.empty()) {
                meta_out.w = w;
                meta_out.h = h;
                meta_out.is_jpeg = is_jpg;
                meta_out.frame_id = g_frame.load(std::memory_order_relaxed);
                if (is_jpg) write_bytes_file(frames_dir + "/" + stem + ".jpg", live.data(), live.size());
                else write_ppm_from_rgb565(frames_dir + "/" + stem + ".ppm", live, w, h);
                return true;
            }
        }
        if (!get_slot_copy(offset, meta_out)) return false;
        if (meta_out.is_jpeg) {
            write_bytes_file(frames_dir + "/" + stem + ".jpg", meta_out.data.data(), meta_out.data.size());
        } else {
            write_ppm_from_rgb565(frames_dir + "/" + stem + ".ppm", meta_out.data, meta_out.w, meta_out.h);
        }
        return true;
    };

    EncodedFrame bug_meta{}, before_meta{}, after_meta{};
    bool has_bug_img = save_frame(p.bug_offset, "frame_bug_raw", bug_meta);
    bool has_before_img = (p.before_offset >= 0) && save_frame(p.before_offset, "frame_before", before_meta);
    bool has_after_img = (p.after_offset >= 0) && save_frame(p.after_offset, "frame_after", after_meta);

    int burst_saved = 0;
    if (p.include_burst && p.burst_radius > 0) {
        int hist_max = std::max(0, plat::frame_history_count() - 1);
        int lo = std::max(0, p.bug_offset - p.burst_radius);
        int hi = std::min(hist_max, p.bug_offset + p.burst_radius);
        // Save oldest -> newest
        for (int off = hi; off >= lo; off--) {
            EncodedFrame fm{};
            char stem[64];
            std::snprintf(stem, sizeof stem, "burst_%02d_off%d", burst_saved, off);
            if (save_frame(off, stem, fm)) burst_saved++;
        }
    }

    // Snapshot matching telemetry frames.
    FrameTelemetry bug_ft{}, before_ft{};
    bool has_bug_ft = false, has_before_ft = false;
    {
        std::lock_guard lk(g_telem_lock);
        if (const FrameTelemetry* f = find_telemetry_locked(bug_meta.telemetry_seq, bug_meta.frame_id)) {
            bug_ft = *f;
            has_bug_ft = true;
        }
        if (p.before_offset >= 0) {
            if (const FrameTelemetry* f = find_telemetry_locked(before_meta.telemetry_seq, before_meta.frame_id)) {
                before_ft = *f;
                has_before_ft = true;
            }
        }
        if (has_bug_ft) {
            write_telemetry_json(telem_dir + "/draws_bug.json", bug_ft, p.has_roi, p.roi_u0, p.roi_v0, p.roi_u1,
                                 p.roi_v1);
        }
        if (has_before_ft) {
            write_telemetry_json(telem_dir + "/draws_before.json", before_ft, p.has_roi, p.roi_u0, p.roi_v0, p.roi_u1,
                                 p.roi_v1);
        }
    }

    // Copy config.txt
    {
        std::ifstream src_cfg(plat::data_root() + "/config.txt", std::ios::binary);
        if (src_cfg) {
            std::ostringstream ss;
            ss << src_cfg.rdbuf();
            std::string body = ss.str();
            write_bytes_file(telem_dir + "/config.txt", body.data(), body.size());
        }
    }

    // Write rolling log tail.
    {
        std::ostringstream ls;
        std::lock_guard lk(g_log_ring_lock);
        size_t start = (g_log_ring_head + kLogRingCap - g_log_ring_count) % kLogRingCap;
        for (size_t i = 0; i < g_log_ring_count; i++) {
            const auto& e = g_log_ring[(start + i) % kLogRingCap];
            ls << "[F#" << e.frame << "] " << e.line << "\n";
        }
        std::string body = ls.str();
        write_bytes_file(telem_dir + "/log_tail.txt", body.data(), body.size());
    }

    // Copy deep capture files if available.
    std::vector<std::string> copied_deep;
    if (studio_has_deep_capture()) {
        std::string deep_src = plat::data_root() + "/deep_capture";
        std::string deep_dst = p.out_dir + "/deep_capture";
        plat::make_dirs(deep_dst);
        std::lock_guard lk(g_deep.lock);
        for (const auto& name : g_deep.saved_files) {
            std::ifstream in(deep_src + "/" + name, std::ios::binary);
            if (!in) continue;
            std::ostringstream ss;
            ss << in.rdbuf();
            std::string body = ss.str();
            write_bytes_file(deep_dst + "/" + name, body.data(), body.size());
            copied_deep.push_back(name);
        }
    }

    // ---- Generate AI-and-Human-Readable REPORT.md ---------------------------------------------------------------
    std::ostringstream md;
    md << "# " << game::kInfo.title << " Visual Bug Report\n\n";
    md << "- **Build Revision:** `" << NX_REVISION << "`\n";
    if (!p.device_info.empty()) md << "- **Device:** " << p.device_info << "\n";
    md << "- **Bug Tags:** " << (p.tags.empty() ? "(none)" : p.tags) << "\n";
    md << "- **Description:** " << (p.notes.empty() ? "(none provided)" : p.notes) << "\n\n";

    md << "## Captured Frames\n";
    md << "- **Bug Frame:** offset `-" << p.bug_offset << "` · Frame `#" << bug_meta.frame_id << "` · Present `#"
       << bug_meta.present_id << "` · Image `" << bug_meta.w << "x" << bug_meta.h << "` (source `" << bug_meta.src_w
       << "x" << bug_meta.src_h << "`)" << (has_bug_img ? " → `frames/frame_bug_raw.jpg` & `frames/frame_bug_annotated.png`" : " (image unavailable)") << "\n";
    if (has_before_img) {
        md << "- **Before (Normal) Frame:** offset `-" << p.before_offset << "` · Frame `#" << before_meta.frame_id
           << "` → `frames/frame_before.jpg`\n";
    }
    if (has_after_img) {
        md << "- **After Frame:** offset `-" << p.after_offset << "` · Frame `#" << after_meta.frame_id
           << "` → `frames/frame_after.jpg`\n";
    }
    if (burst_saved > 0) {
        md << "- **Burst Sequence:** " << burst_saved << " consecutive frames in `frames/burst_*.jpg`\n";
    }
    if (!copied_deep.empty()) {
        md << "- **Deep Live Capture:** " << copied_deep.size() << " files in `deep_capture/` (Frame `#"
           << g_deep.captured_frame << "`)\n";
    }
    md << "\n";

    if (p.has_roi) {
        uint32_t gw = bug_meta.crop[2] > 0 ? uint32_t(bug_meta.crop[2]) : (bug_meta.src_w ? bug_meta.src_w : bug_meta.w);
        uint32_t gh = bug_meta.crop[3] > 0 ? uint32_t(bug_meta.crop[3]) : (bug_meta.src_h ? bug_meta.src_h : bug_meta.h);
        int gx0 = int(std::round(p.roi_u0 * float(gw)));
        int gy0 = int(std::round(p.roi_v0 * float(gh)));
        int gx1 = int(std::round(p.roi_u1 * float(gw)));
        int gy1 = int(std::round(p.roi_v1 * float(gh)));
        md << "## Marked Bug Region (ROI)\n";
        md << "- **Normalized Game UVs (top-down):** `(" << p.roi_u0 << ", " << p.roi_v0 << ")` → `(" << p.roi_u1
           << ", " << p.roi_v1 << ")`\n";
        md << "- **Game Frame Pixels (" << gw << "x" << gh << "):** `x=" << gx0 << ", y=" << gy0
           << ", w=" << (gx1 - gx0) << ", h=" << (gy1 - gy0) << "`\n\n";
    }

    if (has_bug_ft) {
        std::lock_guard lk(g_telem_lock);
        md << "## Render Pipeline Summary (Bug Frame #" << bug_ft.frame_id << ")\n";
        md << "- **Draws:** " << bug_ft.total_draws << " (captured " << bug_ft.draws.size()
           << ") · **Compute Dispatches:** " << bug_ft.total_dispatches << "\n";
        md << "- **Window / Crop:** `" << bug_ft.win_w << "x" << bug_ft.win_h << "` crop `[" << bug_ft.crop[0] << ","
           << bug_ft.crop[1] << "," << bug_ft.crop[2] << "," << bug_ft.crop[3] << "]` · `origin_lower_left="
           << int(bug_ft.origin_ll) << "` · `stretch=" << int(bug_ft.stretch_mode)
           << "` · `frameskipped=" << int(bug_ft.frameskipped) << "`\n";
        md << "- **Anomalies:** `no_program=" << bug_ft.anomaly_no_program
           << "` `no_pipeline=" << bug_ft.anomaly_no_pipeline
           << "` `no_indices=" << bug_ft.anomaly_no_indices
           << "` `skipped_copy=" << bug_ft.anomaly_skipped_copy
           << "` `undef_tex=" << bug_ft.undef_tex_draws
           << "` `self_sample=" << bug_ft.self_sample_draws
           << "` `missing_tex=" << bug_ft.missing_tex_draws << "`\n\n";

        // Before vs Bug shader diff
        if (has_before_ft) {
            std::map<std::string, int> bug_fs, bef_fs;
            for (const auto& d : bug_ft.draws) {
                std::string k = (d.flags & kFlagCompute) ? ("CS:" + shader_name_pub(d.cs_id))
                                                         : ("FS:" + shader_name_pub(d.fs_id));
                bug_fs[k]++;
            }
            for (const auto& d : before_ft.draws) {
                std::string k = (d.flags & kFlagCompute) ? ("CS:" + shader_name_pub(d.cs_id))
                                                         : ("FS:" + shader_name_pub(d.fs_id));
                bef_fs[k]++;
            }
            md << "## Before (F#" << before_ft.frame_id << ") vs. Bug (F#" << bug_ft.frame_id << ") Shader Diff\n";
            md << "- Draw count delta: `" << int64_t(bug_ft.total_draws) - int64_t(before_ft.total_draws)
               << "` · Dispatch delta: `" << int64_t(bug_ft.total_dispatches) - int64_t(before_ft.total_dispatches)
               << "`\n";
            int diffs = 0;
            for (const auto& [k, n] : bug_fs) {
                int prev = bef_fs.count(k) ? bef_fs[k] : 0;
                if (n != prev && diffs++ < 30) {
                    md << "  - `" << k << "`: " << prev << " → " << n << " (" << (n > prev ? "+" : "") << (n - prev) << ")\n";
                }
            }
            for (const auto& [k, prev] : bef_fs) {
                if (!bug_fs.count(k) && diffs++ < 30) {
                    md << "  - `" << k << "`: " << prev << " → 0 (-" << prev << ")\n";
                }
            }
            if (diffs == 0) md << "  - (Identical shader pass counts — likely uniform/state/texture/depth/tiling difference)\n";
            md << "\n";
        }

        // Suspect draws overlapping ROI (prioritize anomalies, then unique passes hitting ROI).
        md << "## Top Suspect Draws Overlapping Marked Area\n";
        md << "| Draw# | Target (WxH f) | VS Hash | FS / CS Hash | Viewport | Verts | State / Anomalies |\n";
        md << "|---:|---|---|---|---|---:|---|\n";
        int shown = 0;
        auto emit_row = [&](const TelemetryDraw& d) {
            char tgt[48], vp[48];
            std::snprintf(tgt, sizeof tgt, "%llx %ux%u f%x", (unsigned long long)(d.color0_tex & 0xFFFFFu), d.target_w,
                          d.target_h, d.color_fmt);
            std::snprintf(vp, sizeof vp, "%d,%d %dx%d", d.vp_x, d.vp_y, d.vp_w, d.vp_h);
            md << "| " << d.draw_seq << " | `" << tgt << "` | `" << shader_name_pub(d.vs_id) << "` | `"
               << ((d.flags & kFlagCompute) ? ("CS:" + shader_name_pub(d.cs_id)) : shader_name_pub(d.fs_id))
               << "` | `" << vp << "` | " << d.vert_count << " | "
               << ((d.flags & kFlagBlendEnable) ? "blend " : "")
               << ((d.flags & kFlagDepthTest) ? "dt " : "")
               << ((d.flags & kFlagDepthWrite) ? "dw " : "")
               << ((d.flags & kFlagStencilTest) ? "st " : "")
               << ((d.flags & kFlagWindowTarget) ? "**WIN** " : "")
               << ((d.flags & kFlagUndefTex) ? "**UNDEF_TEX** " : "")
               << ((d.flags & kFlagSelfSample) ? "**SELF_SAMPLE** " : "")
               << ((d.flags & kFlagMissingTex) ? "**MISSING_TEX** " : "")
               << "|\n";
            shown++;
        };
        // Pass 1: anomalous draws overlapping ROI
        for (const auto& d : bug_ft.draws) {
            if (shown >= 35) break;
            if ((d.flags & (kFlagUndefTex | kFlagSelfSample | kFlagMissingTex)) &&
                draw_overlaps_roi(d, p.has_roi, p.roi_u0, p.roi_v0, p.roi_u1, p.roi_v1, bug_ft.origin_ll != 0)) {
                emit_row(d);
            }
        }
        // Pass 2: deduplicated (target, fs, vs) draws overlapping ROI (especially late/window/post-process passes!)
        std::map<std::string, bool> seen_pass;
        for (auto it = bug_ft.draws.rbegin(); it != bug_ft.draws.rend() && shown < 45; ++it) {
            const auto& d = *it;
            if (!draw_overlaps_roi(d, p.has_roi, p.roi_u0, p.roi_v0, p.roi_u1, p.roi_v1, bug_ft.origin_ll != 0))
                continue;
            char key[96];
            std::snprintf(key, sizeof key, "%llx:%u:%u:%u", (unsigned long long)d.color0_tex, d.vs_id, d.fs_id, d.cs_id);
            if (seen_pass.emplace(key, true).second) emit_row(d);
        }
        if (shown == 0) md << "| - | (no draws overlapped ROI) | - | - | - | - | - |\n";
        md << "\n";
    } else {
        md << "## Render Pipeline Summary\n- Draw telemetry was disabled or not yet recorded for this frame.\n\n";
    }

    md << "## Files Included\n";
    md << "- `REPORT.md` — this summary\n";
    md << "- `frames/` — raw + annotated bug frame(s)\n";
    md << "- `telemetry/draws_bug.json` — full structured draw/pass list with `overlaps_roi` tags\n";
    md << "- `telemetry/config.txt` — active runtime config\n";
    md << "- `telemetry/log_tail.txt` — last 512 runtime log lines with frame numbers\n";
    if (!copied_deep.empty()) md << "- `deep_capture/` — verbose single-frame draw trace + intermediate render targets\n";

    std::string report_body = md.str();
    write_bytes_file(p.out_dir + "/REPORT.md", report_body.data(), report_body.size());
    log("studio: bug report exported to %s", p.out_dir.c_str());
    return true;
}

}  // namespace nx::nvn
