// BlazBlue: Cross Tag Battle Special Edition (0100B61008208000 USA / 010014D00B89C000 EUR / 0100762006322000 JPN):
// what the shared runtime needs to know about the game, and what only BBTAG needs.
// Arc System Works' engine on nn::gfx over NVN; RomFS shaders in RomFS (gzip/shader or shader); films through nn::movie (subsdk0).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <nx/game.h>
#include <nx/runtime.h>

#include "platform.h"

namespace nx {

const game::Info game::kInfo = {"bbtag", "BlazBlue Cross Tag Battle", 0x0100B61008208000ull, "io.github.bbtagrecomp",
                                "private/bbtag", 0 /* main.npdm: system_resource_size = 0 */};

namespace {

// glslc, NVN's run-time GLSL compiler, is linked by nn::gfx but the game ships its shaders precompiled (.bnshgz / .bnsh).
void glslc_fail(CPU& c) {
    log("bbtag: %s called: run-time shader compilation is not supported", hle_current_name());
    c.x[0] = 0;
}

void glslc_nop(CPU& c) { c.x[0] = 0; }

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

// Disable nn::mem::StandardAllocator's thread-local heap cache (same workaround as P4AU / BBCF: avoids cross-thread
// TlsHeapCache free-list corruption on zero-size allocations).
void std_alloc_init(CPU& c) {
    static const uint64_t real = find_symbol("_ZN2nn3mem17StandardAllocator10InitializeEPvmb");
    c.x[3] = 0;
    if (real) call(c, real);
}

}  // namespace

NX_HLE("fputs", fputs_logged);
NX_HLE("_ZN2nn3mem17StandardAllocator10InitializeEPvmb", std_alloc_init);

NX_HLE("glslcInitialize", glslc_fail);
NX_HLE("glslcCompile", glslc_fail);
NX_HLE("glslcCompilePreSpecialized", glslc_fail);
NX_HLE("glslcCompileSpecialized", glslc_fail);
NX_HLE("glslcFinalize", glslc_nop);
NX_HLE("glslcSetAllocator", glslc_nop);
NX_HLE("glslcGetDefaultOptions", glslc_nop);
NX_HLE("glslcGetVersion", glslc_nop);

void game::after_init() {
    // ArcSys engine defaults to NVN's lower-left window origin (0) unless the game calls nvnDeviceSetWindowOriginMode
    // explicitly (nvn_device.cpp updates dynamically if called). Buffer cache across submits keeps repeated 2D/3D
    // fighting-game vertex uploads resident on the GPU. BBTAG never binds storage images: NX_IMAGE_STORAGE=0 keeps
    // Adreno's UBWC framebuffer compression active (~23% faster GPU on Adreno 610). Dedicated replay thread
    // (NX_REPLAY_THREAD=1) overlaps NVN replay with game logic across big cores during 2v2 fights without extra passes.
#if defined(_WIN32)
    if (!std::getenv("NX_ORIGIN_MODE")) _putenv_s("NX_ORIGIN_MODE", "0");
    if (!std::getenv("NX_BUFFER_CACHE")) _putenv_s("NX_BUFFER_CACHE", "1");
    if (!std::getenv("NX_IMAGE_STORAGE")) _putenv_s("NX_IMAGE_STORAGE", "0");
    if (!std::getenv("NX_REPLAY_THREAD")) _putenv_s("NX_REPLAY_THREAD", "1");
    if (!std::getenv("NX_FRAMESKIP")) _putenv_s("NX_FRAMESKIP", "1");
    if (!std::getenv("NX_STAGING_RING")) _putenv_s("NX_STAGING_RING", "1");
    if (!std::getenv("NX_UPLOAD_RING_MB")) _putenv_s("NX_UPLOAD_RING_MB", "128");
#else
    setenv("NX_ORIGIN_MODE", "0", 0);
    setenv("NX_BUFFER_CACHE", "1", 0);
    setenv("NX_IMAGE_STORAGE", "0", 0);
    setenv("NX_REPLAY_THREAD", "1", 0);
    setenv("NX_FRAMESKIP", "1", 0);
    setenv("NX_STAGING_RING", "1", 0);
    setenv("NX_UPLOAD_RING_MB", "128", 0);
#endif
}

void game::renderer_start() {}
void game::first_frame() {}

}  // namespace nx
