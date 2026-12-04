// Platform-facing C++ API for Instant Replay Studio & Visual Bug Report Export (no Vulkan headers required).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nx::nvn {

void present_get_last_transform(float out_box[4], uint32_t& src_w, uint32_t& src_h, int32_t out_crop[4]);

std::string studio_get_frame_info_json(int rewind_offset);
std::vector<uint8_t> studio_get_frame_jpeg(int rewind_offset);
float studio_get_memory_mb();
void studio_arm_deep_capture();
bool studio_has_deep_capture();
void studio_clear_deep_capture();

struct BugReportParams {
    std::string out_dir;
    int bug_offset = 0;
    int before_offset = -1;
    int after_offset = -1;
    bool include_burst = false;
    int burst_radius = 4;
    bool has_roi = false;
    float roi_u0 = 0.0f, roi_v0 = 0.0f, roi_u1 = 1.0f, roi_v1 = 1.0f;
    std::string tags;
    std::string notes;
    std::string device_info;
};

bool studio_export_bug_report(const BugReportParams& params, std::string& err_out);

}  // namespace nx::nvn
