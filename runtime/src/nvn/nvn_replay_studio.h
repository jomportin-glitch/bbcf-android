// Instant Replay Studio & Visual Bug Telemetry (Option C: Smart Async RAM JPEG ring + per-frame NVN draw telemetry).
// Designed for low-RAM mobile GPUs (e.g. Adreno 610 / SD680): replaces large uncompressed GPU rewind rings with a
// tiny 2-3 slot async staging pipeline + background NEON JPEG encoder pinned to efficiency cores, paired with a
// pre-allocated zero-allocation NVN draw/pass telemetry ring for pinpointing rendering bugs in code.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "nvn_vk.h"
#include "replay_studio_api.h"

namespace nx::nvn {

struct ShaderInfo;

namespace replay {
struct ResolvedTexture;
}  // namespace replay

// Rolling in-memory log tail (called from nx::log in loader.cpp).
void studio_log_line(const char* line);

// ---- Async RAM JPEG Visual Rewind Ring (replaces uncompressed GPU hist_imgs) ------------------------------------

int studio_history_capacity();
int studio_history_quality();
void studio_history_sync(int want_frames, int quality);
// Records async GPU blit+copy into a free staging slot (never stalls GPU; skips if encoder busy or rate-limited).
bool studio_present_capture(VkCommandBuffer cb, GpuImage& src, const int32_t* crop, uint64_t frame_id,
                            uint64_t present_id, uint64_t now_ns, bool frameskipped);
// Called right after vkQueueSubmit / frame_submit to stamp the staging slot's submit serial (0 if synchronous).
void studio_present_submitted(uint64_t submit_serial);
// Decodes the rewound JPEG at `rewind_offset` (> 0) into a single reusable GPU texture for display while paused.
GpuImage* studio_present_rewind_image(VkCommandBuffer cb, int rewind_offset);
// Same, including offset == 0 (newest captured frame) for Instant Replay Studio playback.
GpuImage* studio_present_rewind_image_exact(VkCommandBuffer cb, int rewind_offset);
// Handles an on-demand synchronous full-resolution readback of live `src` (offset 0) while paused.
void studio_service_live_capture(VkCommandBuffer cb, GpuImage& src, const int32_t* crop);
// Releases Vulkan resources on device/swapchain shutdown.
void studio_release_vk();

// ---- Per-Frame NVN Draw Telemetry Ring & 1-Frame Deep Capture ---------------------------------------------------

enum StudioAnomaly : uint8_t {
    kAnomalyNoProgram = 0,
    kAnomalyNoPipeline = 1,
    kAnomalyNoIndices = 2,
    kAnomalySkippedCopy = 3,
};

void studio_record_draw(const Targets& t, uint32_t mode, bool indexed, const Cmd& c, const ShaderInfo* vs,
                        const ShaderInfo* fs, const std::vector<replay::ResolvedTexture>& resolved,
                        bool is_window_target);
void studio_record_dispatch(const ShaderInfo* cs, uint32_t x, uint32_t y, uint32_t z);
void studio_note_anomaly(StudioAnomaly kind);

}  // namespace nx::nvn
