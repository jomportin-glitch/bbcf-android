// Avatar Legends: The Fighting Game (0100CBB027BA4000):
// Abare Engine (BGFX over NVN, FMOD over nn::audio::AudioOut + hwopus, nn::movie for videos, SDK 21.4.1).
// Compressed RomFS (*.pak); shaders translated on-demand via libspirvharness.so and cached under <data_root>/spirv/.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <nx/game.h>
#include <nx/runtime.h>

#include "platform.h"

namespace nx {

const game::Info game::kInfo = {"avatar", "Avatar Legends", 0x0100CBB027BA4000ull, "io.github.avatarrecomp",
                                "private/avatar", 0 /* main.npdm: system_resource_size = 0 */};

namespace {

void glslc_fail(CPU& c) {
    log("avatar: %s called: run-time shader compilation is not supported", hle_current_name());
    c.x[0] = 0;
}

void noop_zero(CPU& c) { c.x[0] = 0; }

// Offline EOS SDK stubs (EOSSDK-Switch-Shipping.nro is not loaded; keep offline modes clean without stalling).
void eos_not_configured(CPU& c) { c.x[0] = 20; }  // EOS_NotConfigured
void eos_true(CPU& c) { c.x[0] = 1; }
void eos_result_str(CPU& c) {
    static char kMsg[] = "EOS_NotConfigured";
    c.x[0] = reinterpret_cast<uint64_t>(kMsg);
}
void eos_net_status_str(CPU& c) {
    static char kMsg[] = "EOS_NS_Offline";
    c.x[0] = reinterpret_cast<uint64_t>(kMsg);
}

// Copy every fputs line into the log (assertion messages), then forward to the real one.
void fputs_logged(CPU& c) {
    static const uint64_t real = find_symbol("fputs");
    const char* s = reinterpret_cast<const char*>(c.x[0]);
    if (s) {
        std::string line(s, strnlen(s, 1024));
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        log("[guest fputs] %s", line.c_str());
    }
    if (real) call(c, real);
    else c.x[0] = 0;
}

// Disable nn::mem::StandardAllocator's thread-local heap cache to avoid cross-thread TlsHeapCache corruption.
void std_alloc_init(CPU& c) {
    static const uint64_t real = find_symbol("_ZN2nn3mem17StandardAllocator10InitializeEPvmb");
    c.x[3] = 0;
    if (real) call(c, real);
}

// SDK 21 libc++ steady_clock::now() / clock_gettime() can throw system_error if Horizon clock_gettime fails before
// nn::time::Initialize(); provide direct guest-scaled monotonic implementations (respecting slow-motion and frame
// pause via system_tick() @ 19.2 MHz) and realtime clock matching libc++ ABI (ns / us).
uint64_t guest_monotonic_ns() {
    return uint64_t((unsigned __int128)system_tick() * 10000ull / 192ull);
}

void steady_clock_now(CPU& c) {
    c.x[0] = guest_monotonic_ns();
}

void system_clock_now(CPU& c) {
    auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                  std::chrono::system_clock::now().time_since_epoch())
                  .count();
    c.x[0] = uint64_t(us);
}

void hle_clock_gettime(CPU& c) {
    int clk = int(c.x[0]);
    uint64_t ts = c.x[1];
    if (ts) {
        if (clk == 0) {  // CLOCK_REALTIME
            auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
            st<int64_t>(ts, ns / 1'000'000'000ll);
            st<int64_t>(ts + 8, ns % 1'000'000'000ll);
        } else {  // CLOCK_MONOTONIC / raw / coarse / boottime
            uint64_t ns = guest_monotonic_ns();
            st<int64_t>(ts, int64_t(ns / 1'000'000'000ull));
            st<int64_t>(ts + 8, int64_t(ns % 1'000'000'000ull));
        }
    }
    c.x[0] = 0;
}

uint64_t g_main_base = 0;
uint64_t g_orig_read_file = 0;

std::string read_libcxx_string(uint64_t addr) {
    uint8_t b0 = ld<uint8_t>(addr);
    if (b0 & 1) {
        uint64_t len = ld<uint64_t>(addr + 8);
        uint64_t ptr = ld<uint64_t>(addr + 16);
        if (!ptr || len > 4096) return {};
        return std::string(reinterpret_cast<const char*>(ptr), size_t(len));
    }
    size_t len = b0 >> 1;
    if (len > 22) return {};
    return std::string(reinterpret_cast<const char*>(addr + 1), len);
}

// Avatar Legends' ReadFile helper (main+0x155040) uses nn::fs for save:/ paths, but falls back to std::ifstream
// (sdk fopen) for rom:/ paths, which fails because sdk's stdio layer has no HLE rom: mount. That caused
// rom:/data/engine.ini (including string_PauseStateRoot = pause_state_root) and other rom:/ text/json files
// to fail silently. Fall back to read_game_file() when std::ifstream returns empty.
void hook_read_file(CPU& c) {
    std::string in_path = read_libcxx_string(c.x[0]);
    uint64_t out_str = c.x[8];
    uint64_t out_info = c.x[1];
    if (g_orig_read_file) call(c, g_orig_read_file);
    if (!out_str) return;
    uint8_t b0 = ld<uint8_t>(out_str);
    bool empty = (b0 & 1) ? (ld<uint64_t>(out_str + 8) == 0) : ((b0 >> 1) == 0);
    if (!empty || in_path.empty()) return;

    auto try_rel = [](const std::string& rel, std::string& out_data, std::string& used_rel) -> bool {
        if (rel.empty()) return false;
        std::string d = read_game_file(rel);
        if (d.empty()) return false;
        out_data = std::move(d);
        used_rel = rel;
        return true;
    };
    std::string data, used_rel;
    std::string p = in_path;
    if (p.rfind("rom:/", 0) == 0) p = p.substr(5);
    else if (p.rfind("rom:", 0) == 0) p = p.substr(4);
    while (!p.empty() && p[0] == '/') p.erase(0, 1);
    if (!try_rel(p, data, used_rel) && p.rfind("!data/", 0) == 0) {
        std::string sub = p.substr(6);
        if (!try_rel(sub, data, used_rel)) try_rel("data/" + sub, data, used_rel);
    }
    if (data.empty()) return;

    CPU tmp = c;
    tmp.x[0] = out_str;
    tmp.x[1] = reinterpret_cast<uint64_t>(data.data());
    tmp.x[2] = data.size();
    call(tmp, g_main_base + 0x154f60);
    if (out_info) {
        st<uint64_t>(out_info + 8, data.size());
        st<uint8_t>(out_info + 0x10, 1);
    }
    log("avatar: ReadFile('%s') -> served %zu bytes from romfs '%s'", in_path.c_str(), data.size(), used_rel.c_str());
}

void set_default_env(const char* name, const char* value) {
#if defined(_WIN32)
    if (!std::getenv(name)) _putenv_s(name, value);
#else
    setenv(name, value, 0);
#endif
}

}  // namespace

NX_HLE("fputs", fputs_logged);
NX_HLE("_ZN2nn3mem17StandardAllocator10InitializeEPvmb", std_alloc_init);
NX_HLE("_ZNSt3__16chrono12steady_clock3nowEv", steady_clock_now);
NX_HLE("_ZNSt3__16chrono12system_clock3nowEv", system_clock_now);
NX_HLE("clock_gettime", hle_clock_gettime);

NX_HLE("glslcInitialize", glslc_fail);
NX_HLE("glslcCompile", glslc_fail);
NX_HLE("glslcCompilePreSpecialized", glslc_fail);
NX_HLE("glslcCompileSpecialized", glslc_fail);
NX_HLE("glslcFinalize", noop_zero);
NX_HLE("glslcSetAllocator", noop_zero);
NX_HLE("glslcGetDefaultOptions", noop_zero);
NX_HLE("glslcGetVersion", noop_zero);

// EOS SDK offline stubs (main dynamically imports these from EOSSDK-Switch-Shipping.nrs).
NX_HLE("EOS_Initialize", eos_not_configured);
NX_HLE("EOS_Shutdown", eos_not_configured);
NX_HLE("EOS_Logging_SetCallback", eos_not_configured);
NX_HLE("EOS_Logging_SetLogLevel", eos_not_configured);
NX_HLE("EOS_Platform_Create", noop_zero);
NX_HLE("EOS_Platform_Release", noop_zero);
NX_HLE("EOS_Platform_Tick", noop_zero);
NX_HLE("EOS_Platform_SetNetworkStatus", eos_not_configured);
NX_HLE("EOS_Platform_Switch_SetNintendoProductUserIdMapping", eos_not_configured);
NX_HLE("EOS_Platform_GetConnectInterface", noop_zero);
NX_HLE("EOS_Platform_GetStatsInterface", noop_zero);
NX_HLE("EOS_Platform_GetSessionsInterface", noop_zero);
NX_HLE("EOS_Platform_GetTitleStorageInterface", noop_zero);
NX_HLE("EOS_EResult_ToString", eos_result_str);
NX_HLE("EOS_EResult_IsOperationComplete", eos_true);
NX_HLE("EOS_ENetworkStatus_ToString", eos_net_status_str);
NX_HLE("EOS_ProductUserId_IsValid", noop_zero);
NX_HLE("EOS_Connect_AddNotifyAuthExpiration", noop_zero);
NX_HLE("EOS_Connect_RemoveNotifyAuthExpiration", noop_zero);
NX_HLE("EOS_Connect_AddNotifyLoginStatusChanged", noop_zero);
NX_HLE("EOS_Connect_RemoveNotifyLoginStatusChanged", noop_zero);
NX_HLE("EOS_Connect_CopyIdToken", eos_not_configured);
NX_HLE("EOS_Connect_IdToken_Release", noop_zero);
NX_HLE("EOS_Connect_Login", noop_zero);
NX_HLE("EOS_Connect_CreateUser", noop_zero);
NX_HLE("EOS_Stats_QueryStats", noop_zero);
NX_HLE("EOS_Stats_IngestStat", noop_zero);
NX_HLE("EOS_Stats_CopyStatByName", eos_not_configured);
NX_HLE("EOS_Stats_Stat_Release", noop_zero);
NX_HLE("EOS_Sessions_CreateSessionModification", eos_not_configured);
NX_HLE("EOS_Sessions_UpdateSessionModification", eos_not_configured);
NX_HLE("EOS_Sessions_UpdateSession", noop_zero);
NX_HLE("EOS_Sessions_DestroySession", noop_zero);
NX_HLE("EOS_Sessions_CreateSessionSearch", eos_not_configured);
NX_HLE("EOS_SessionModification_SetPermissionLevel", eos_not_configured);
NX_HLE("EOS_SessionModification_AddAttribute", eos_not_configured);
NX_HLE("EOS_SessionModification_Release", noop_zero);
NX_HLE("EOS_SessionSearch_SetParameter", eos_not_configured);
NX_HLE("EOS_SessionSearch_Find", noop_zero);
NX_HLE("EOS_SessionSearch_Release", noop_zero);
NX_HLE("EOS_SessionSearch_GetSearchResultCount", noop_zero);
NX_HLE("EOS_SessionSearch_CopySearchResultByIndex", eos_not_configured);
NX_HLE("EOS_SessionDetails_CopySessionAttributeByIndex", eos_not_configured);
NX_HLE("EOS_SessionDetails_CopySessionAttributeByKey", eos_not_configured);
NX_HLE("EOS_SessionDetails_Attribute_Release", noop_zero);
NX_HLE("EOS_SessionDetails_CopyInfo", eos_not_configured);
NX_HLE("EOS_SessionDetails_Info_Release", noop_zero);
NX_HLE("EOS_SessionDetails_Release", noop_zero);
NX_HLE("EOS_TitleStorage_QueryFileList", noop_zero);
NX_HLE("EOS_TitleStorage_ReadFile", noop_zero);
NX_HLE("EOS_TitleStorage_GetFileMetadataCount", noop_zero);
NX_HLE("EOS_TitleStorage_CopyFileMetadataAtIndex", eos_not_configured);
NX_HLE("EOS_TitleStorage_FileMetadata_Release", noop_zero);

void game::after_init() {
    set_default_env("NX_RO_STUB_OK", "1");
    set_default_env("NX_JIT_SHADERS", "1");
    set_default_env("NX_ORIGIN_MODE", "0");
    set_default_env("NX_BUFFER_CACHE", "1");
    set_default_env("NX_BUFFER_CACHE_BLOCKS", "0");
    set_default_env("NX_ASYNC_POOL_FINALIZE", "1");
    set_default_env("NX_SMOOTH_CLOCK", "1");
    set_default_env("NX_IMAGE_STORAGE", "0");
    set_default_env("NX_REPLAY_THREAD", "1");
    set_default_env("NX_FRAMESKIP", "0");
    set_default_env("NX_AV_SYNC", "0");
    set_default_env("NX_REPLAY_PAUSE_PROMPT", "0");
    set_default_env("NX_STAGING_RING", "1");
    set_default_env("NX_UPLOAD_RING_MB", "128");
    set_default_env("NX_RING_CACHED", "1");
    set_default_env("NX_SUBMIT_CHUNK_DRAWS", "0");
    set_default_env("NX_D24S8", "1");
    set_default_env("NX_BC_AUTOMIP", "1");
    set_default_env("NX_DETACH_UNUSED_DEPTH", "1");
    set_default_env("NX_TIGHT_CLEAR_AREA", "1");
    set_default_env("NX_OPTIMAL_RT_LAYOUT", "1");
    set_default_env("NX_HALF_BLOOM", "1");
    set_default_env("NX_BLOOM_SCALE", "0.20");
    set_default_env("NX_BLOOM_RGBA8", "1");
    set_default_env("NX_BC_LOD_BIAS", "0.5");
    set_default_env("NX_HW_BILINEAR", "1");
    set_default_env("NX_FS_RELAXED_PRECISION", "1");
    set_default_env("NX_CLEAN_SHADERS", "1");
    set_default_env("NX_FAST_EARLY_DISCARD", "1");
    set_default_env("NX_ZERO_ALPHA_DISCARD", "0");

    // SDK 21's pthread_cond_clockwait calls sdk's clock_gettime directly (not via PLT).
    // Follow a single-instruction unconditional B thunk if present and hook the target.
    if (uint64_t cg = find_symbol("clock_gettime")) {
        uint32_t w = ld<uint32_t>(cg);
        if ((w & 0xFC000000u) == 0x14000000u) {
            int64_t off = (int64_t(int32_t(w << 6)) >> 6) * 4;
            cg = uint64_t(int64_t(cg) + off);
        }
        uint64_t orig = hook_function(cg, hle_clock_gettime);
        log("avatar: hooked internal clock_gettime at %s -> %llx", describe(cg).c_str(), (unsigned long long)orig);
    }

    // Hook ReadFile (main+0x155040) in Avatar Legends v327680 so rom:/ files opened via std::ifstream
    // (including rom:/data/engine.ini) load cleanly from the game image.
    for (const auto& m : g_modules) {
        if (m.info && m.info->name && std::strcmp(m.info->name, "main") == 0) {
            g_main_base = m.base;
            uint64_t rf = m.base + 0x155040;
            if (m.size > 0x155060 && ld<uint32_t>(rf) == 0xa9bd7bfdu && ld<uint32_t>(rf + 0xc) == 0xd10b83ffu) {
                g_orig_read_file = hook_function(rf, hook_read_file);
                log("avatar: hooked ReadFile at %s -> %llx", describe(rf).c_str(), (unsigned long long)g_orig_read_file);
            }
            break;
        }
    }
}

void game::renderer_start() {}
void game::first_frame() {}

}  // namespace nx
