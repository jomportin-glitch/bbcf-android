// nn::vi (display/layers) and nv:: (graphics driver setup) at the API level. The layer is the platform's window
// (Win32 window / Android surface); its handle is the "native window" the game hands to vkCreateViSurfaceNN, which
// the Vulkan bridge turns into the platform's surface.
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>

#include <nx/runtime.h>

#include "kernel.h"
#include "platform.h"
#include "touch_layout.h"

namespace nx {

// NX_DISPLAY_HZ=<hz> (30..360; study fps-unlock-1710): the host vsync event and the present unit run at <hz> instead of
// 60. Experimental: Wonder's logic steps one 1/60 s unit per present interval, so above 60 the game runs fast.
uint64_t display_period_ns() {
    static const uint64_t p = [] {
        const char* e = std::getenv("NX_DISPLAY_HZ");
        int hz = e ? std::atoi(e) : 0;
        if (hz < 30 || hz > 360) return uint64_t(16'666'667);
        log("vi: display at %d Hz (NX_DISPLAY_HZ)", hz);
        return uint64_t(1'000'000'000ull / uint64_t(hz));
    }();
    return p;
}

// Effective vsync/present period scaled by the active slow-motion speed (100% = normal 60 Hz, 25% = 15 Hz, etc.).
uint64_t effective_display_period_ns() {
    int pct = std::clamp(plat::game_speed_pct(), 5, 100);
    return display_period_ns() * 100ull / uint64_t(pct);
}

namespace {

constexpr uint64_t kFakeDisplay = kKernelBase - 0x1000;  // opaque pointers, never dereferenced by the game
constexpr uint64_t kFakeLayer = kKernelBase - 0x2000;

void ok(CPU& c) { c.x[0] = 0; }

void OpenDefaultDisplay(CPU& c) {
    st<uint64_t>(c.x[0], kFakeDisplay);
    c.x[0] = 0;
}

void CreateLayer(CPU& c) {
    void* w = plat::create_window();
    log("vi: layer created -> native window %p", w);
    plat::release_window(w);
    st<uint64_t>(c.x[0], kFakeLayer);
    c.x[0] = 0;
}

void GetNativeWindow(CPU& c) {  // (void** out, Layer*)
    st<uint64_t>(c.x[0], uint64_t(plat::create_window()));
    c.x[0] = 0;
}

void nv_noop(CPU&) {}

// The display's vsync: a kernel event a host thread signals every 1/60 s. The game gets it as an nn::os
// SystemEvent (AttachSystemEvent with our read/write handles, auto clear: each wait consumes one vsync).
std::shared_ptr<EventState> g_vsync = std::make_shared<EventState>();

void vsync_thread() {
    plat::set_thread_name("vsync");
    uint64_t prev = plat::monotonic_ns();
    for (;;) {
        if (plat::frame_paused()) {
            if (plat::consume_vsync_step() > 0) {
                g_vsync->signaled = true;
                notify_all();
                prev = plat::monotonic_ns();
                continue;
            }
            plat::sleep_ns(6'000'000);
            prev = plat::monotonic_ns();
            continue;
        }
        uint64_t gen = plat::game_speed_gen();
        uint64_t period = effective_display_period_ns();
        uint64_t target = prev + period;
        for (;;) {
            if (plat::frame_paused()) break;
            uint64_t now = plat::monotonic_ns();
            if (plat::game_speed_gen() != gen) {
                gen = plat::game_speed_gen();
                period = effective_display_period_ns();
                target = prev + period;
            }
            if (now >= target) break;
            plat::sleep_ns(int64_t(std::min<uint64_t>(target - now, 8'000'000ull)));
        }
        if (plat::frame_paused()) continue;
        uint64_t now = plat::monotonic_ns();
        prev = (now > target + period) ? now : target;
        g_vsync->signaled = true;
        notify_all();
    }
}

void GetDisplayVsyncEvent(CPU& c) {  // (os::SystemEventType*, Display*)
    auto r = std::make_shared<KEvent>(), w = std::make_shared<KEvent>();
    r->state = w->state = g_vsync;
    uint32_t hr = handle_add(r), hw = handle_add(w);
    uint64_t attach = find_symbol("_ZN2nn2os17AttachSystemEventEPNS0_15SystemEventTypeEjbjbNS0_14EventClearModeE");
    uint64_t saved[8];
    for (int k = 0; k < 8; k++) saved[k] = c.x[k];
    c.x[1] = hr, c.x[2] = 1, c.x[3] = hw, c.x[4] = 1, c.x[5] = 1;  // x0: the SystemEventType; 1: AutoClear
    call(c, attach);
    for (int k = 0; k < 8; k++) c.x[k] = saved[k];
    static std::once_flag once;
    std::call_once(once, [] { std::thread(vsync_thread).detach(); });
    c.x[0] = 0;
}

}  // namespace

NX_HLE("_ZN2nn2vi10InitializeEv", ok);
NX_HLE("_ZN2nn2vi8FinalizeEv", ok);
NX_HLE("_ZN2nn2vi18OpenDefaultDisplayEPPNS0_7DisplayE", OpenDefaultDisplay);
NX_HLE("_ZN2nn2vi11OpenDisplayEPPNS0_7DisplayEPKc", OpenDefaultDisplay);
NX_HLE("_ZN2nn2vi12CloseDisplayEPNS0_7DisplayE", ok);
NX_HLE("_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayE", CreateLayer);
NX_HLE("_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayEii", CreateLayer);
NX_HLE("_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayEiill", CreateLayer);
NX_HLE("_ZN2nn2vi12DestroyLayerEPNS0_5LayerE", ok);
NX_HLE("_ZN2nn2vi19SetLayerScalingModeEPNS0_5LayerENS0_11ScalingModeE", ok);
NX_HLE("_ZN2nn2vi18SetLayerVisibilityEPNS0_5LayerEb", ok);
NX_HLE("_ZN2nn2vi15GetNativeWindowEPPvPNS0_5LayerE", GetNativeWindow);
NX_HLE("_ZN2nn2vi20GetDisplayVsyncEventEPNS_2os15SystemEventTypeEPNS0_7DisplayE", GetDisplayVsyncEvent);
NX_HLE("_ZN2nv20SetGraphicsAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", nv_noop);
NX_HLE("_ZN2nv28SetGraphicsDevtoolsAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", nv_noop);
NX_HLE("_ZN2nv18InitializeGraphicsEPvm", nv_noop);
NX_HLE("_ZN2nv16FinalizeGraphicsEv", nv_noop);

}  // namespace nx
