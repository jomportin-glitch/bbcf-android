// The NVN present pass (docs/nvn/ANDROID-PORT.md A2; DEBUG-2.md #79): the window texture drawn into the swapchain
// image by a render pass instead of vkCmdBlitImage.
// - Rotated by the swapchain's preTransform: phones scan out portrait, and a pre-rotated image goes to the display
//   controller as is (the compositor rotates otherwise, on the GPU whenever system UI is on top).
// - Fit with bars: a 16:9 picture on a 19.5:9 screen keeps its shape.
// - Alpha 1: an Android surface may take the image's alpha as transparency (compositeAlpha INHERIT), and the game's
//   final image has no meaningful alpha.
// On by default on Android. NX_PRESENT_PASS=1 turns it on elsewhere (checking it on the Mac), =0 off (the blit).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#if defined(__linux__) || defined(__ANDROID__)
#include <unistd.h>
#endif

#include "nvn_vk.h"
#include "platform.h"
#include "touch_layout.h"

namespace nx::nvn {

using namespace nx::vk;

namespace {

// glslc -O --target-env=vulkan1.0 of present.vert:
//   #version 450
//   // A triangle covering the target; uv 0..1 across it (y down, as Vulkan framebuffer coordinates).
//   layout(location = 0) out vec2 uv;
//   void main() {
//       vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
//       uv = p;
//       gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
//   }
const uint32_t kVertex[] = {
    0x07230203, 0x00010000, 0x000d000b, 0x0000002f, 0x00000000, 0x00020011, 0x00000001, 0x0006000b, 0x00000001,
    0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001, 0x0008000f, 0x00000000,
    0x00000004, 0x6e69616d, 0x00000000, 0x0000000c, 0x00000018, 0x00000020, 0x00040047, 0x0000000c, 0x0000000b,
    0x0000002a, 0x00040047, 0x00000018, 0x0000001e, 0x00000000, 0x00030047, 0x0000001e, 0x00000002, 0x00050048,
    0x0000001e, 0x00000000, 0x0000000b, 0x00000000, 0x00050048, 0x0000001e, 0x00000001, 0x0000000b, 0x00000001,
    0x00050048, 0x0000001e, 0x00000002, 0x0000000b, 0x00000003, 0x00050048, 0x0000001e, 0x00000003, 0x0000000b,
    0x00000004, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020,
    0x00040017, 0x00000007, 0x00000006, 0x00000002, 0x00040015, 0x0000000a, 0x00000020, 0x00000001, 0x00040020,
    0x0000000b, 0x00000001, 0x0000000a, 0x0004003b, 0x0000000b, 0x0000000c, 0x00000001, 0x0004002b, 0x0000000a,
    0x0000000e, 0x00000001, 0x0004002b, 0x0000000a, 0x00000010, 0x00000002, 0x00040020, 0x00000017, 0x00000003,
    0x00000007, 0x0004003b, 0x00000017, 0x00000018, 0x00000003, 0x00040017, 0x0000001a, 0x00000006, 0x00000004,
    0x00040015, 0x0000001b, 0x00000020, 0x00000000, 0x0004002b, 0x0000001b, 0x0000001c, 0x00000001, 0x0004001c,
    0x0000001d, 0x00000006, 0x0000001c, 0x0006001e, 0x0000001e, 0x0000001a, 0x00000006, 0x0000001d, 0x0000001d,
    0x00040020, 0x0000001f, 0x00000003, 0x0000001e, 0x0004003b, 0x0000001f, 0x00000020, 0x00000003, 0x0004002b,
    0x0000000a, 0x00000021, 0x00000000, 0x0004002b, 0x00000006, 0x00000023, 0x40000000, 0x0004002b, 0x00000006,
    0x00000025, 0x3f800000, 0x0004002b, 0x00000006, 0x00000028, 0x00000000, 0x00040020, 0x0000002c, 0x00000003,
    0x0000001a, 0x0005002c, 0x00000007, 0x0000002e, 0x00000025, 0x00000025, 0x00050036, 0x00000002, 0x00000004,
    0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x0004003d, 0x0000000a, 0x0000000d, 0x0000000c, 0x000500c4,
    0x0000000a, 0x0000000f, 0x0000000d, 0x0000000e, 0x000500c7, 0x0000000a, 0x00000011, 0x0000000f, 0x00000010,
    0x0004006f, 0x00000006, 0x00000012, 0x00000011, 0x000500c7, 0x0000000a, 0x00000014, 0x0000000d, 0x00000010,
    0x0004006f, 0x00000006, 0x00000015, 0x00000014, 0x00050050, 0x00000007, 0x00000016, 0x00000012, 0x00000015,
    0x0003003e, 0x00000018, 0x00000016, 0x0005008e, 0x00000007, 0x00000024, 0x00000016, 0x00000023, 0x00050083,
    0x00000007, 0x00000027, 0x00000024, 0x0000002e, 0x00050051, 0x00000006, 0x00000029, 0x00000027, 0x00000000,
    0x00050051, 0x00000006, 0x0000002a, 0x00000027, 0x00000001, 0x00070050, 0x0000001a, 0x0000002b, 0x00000029,
    0x0000002a, 0x00000028, 0x00000025, 0x00050041, 0x0000002c, 0x0000002d, 0x00000020, 0x00000021, 0x0003003e,
    0x0000002d, 0x0000002b, 0x000100fd, 0x00010038,
};

// The picture and the touch controls: tools/shaders/present/present.frag + overlay.vert/frag.
#include "nvn_present_spirv.inc"

constexpr size_t kOverlayMax = 32;  // Overlay.shapes[32] in tools/shaders/present/overlay.vert

struct OverlayShapeGpu {
    float geom[4];     // x, y, radius, alpha
    uint32_t glyphs[4];  // g1_lo30, g2_lo30, g1_r6 | (g2_r6<<5) | (has_g1<<10) | (has_g2<<11), 0
};

// 44 5x7 glyphs matching plat::Glyph in touch_layout.h (0 none, 1..14 controls, 15..24 digits 0..9, 25..43 remaining A-Z).
constexpr uint8_t kOverlayFont[44][7] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},  // 0: none
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},  // 1: A
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},  // 2: B
    {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},  // 3: X
    {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04},  // 4: Y
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},  // 5: L
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},  // 6: R
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},  // 7: Z
    {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00},  // 8: +
    {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00},  // 9: -
    {0x00, 0x00, 0x04, 0x0E, 0x1F, 0x00, 0x00},  // 10: Up
    {0x00, 0x00, 0x1F, 0x0E, 0x04, 0x00, 0x00},  // 11: Down
    {0x00, 0x02, 0x06, 0x0E, 0x06, 0x02, 0x00},  // 12: Left
    {0x00, 0x08, 0x0C, 0x0E, 0x0C, 0x08, 0x00},  // 13: Right
    {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E},  // 14: 3
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},  // 15: 0
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},  // 16: 1
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},  // 17: 2
    {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},  // 18: 3
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},  // 19: 4
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},  // 20: 5
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},  // 21: 6
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},  // 22: 7
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},  // 23: 8
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},  // 24: 9
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E},  // 25: C
    {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C},  // 26: D
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},  // 27: E
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},  // 28: F
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F},  // 29: G
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},  // 30: H
    {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E},  // 31: I
    {0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C},  // 32: J
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11},  // 33: K
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11},  // 34: M
    {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11},  // 35: N
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},  // 36: O
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},  // 37: P
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D},  // 38: Q
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E},  // 39: S
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},  // 40: T
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},  // 41: U
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},  // 42: V
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11},  // 43: W
};

uint32_t pack_glyph_lo30(uint32_t g) {
    if (g == 0 || g >= std::size(kOverlayFont)) return 0;
    uint32_t v = 0;
    for (uint32_t r = 0; r < 6; r++) v |= uint32_t(kOverlayFont[g][r] & 31u) << (r * 5u);
    return v;
}

uint32_t pack_glyph_hi5(uint32_t g) {
    return (g > 0 && g < std::size(kOverlayFont)) ? uint32_t(kOverlayFont[g][6] & 31u) : 0;
}

struct Push {
    float rot[4], off[4], box[4], crop[4], extra[4];
};

#include "nvn_fsr_spirv.inc"

struct Pass {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipeline pipeline_yuv = VK_NULL_HANDLE;
    VkPipeline overlay_pipeline = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> framebuffers;
    VkExtent2D extent{};
    VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    bool failed = false;
    // FSR 1 (NX_FSR=1): EASU draws the shown part of the texture, upscaled, into `inter` (the size of the picture on
    // the target); the main pass then sharpens it (RCAS) into the swapchain image.
    VkRenderPass easu_pass = VK_NULL_HANDLE;
    VkPipeline easu = VK_NULL_HANDLE, rcas = VK_NULL_HANDLE;
    VkImage inter = VK_NULL_HANDLE;
    VkDeviceMemory inter_memory = VK_NULL_HANDLE;
    VkImageView inter_view = VK_NULL_HANDLE;
    VkFramebuffer inter_fb = VK_NULL_HANDLE;
    uint32_t inter_w = 0, inter_h = 0;
    bool fsr_logged = false;
    // Single-pass RGB -> packed planar YUV 4:2:0 (R8_UNORM, W x H*1.5) encoder for Instant Replay frame history.
    VkRenderPass hist_encode_pass = VK_NULL_HANDLE;
    VkDescriptorSetLayout hist_set_layout = VK_NULL_HANDLE;
    VkPipelineLayout hist_layout = VK_NULL_HANDLE;
    VkPipeline hist_encode_pipeline = VK_NULL_HANDLE;
    // Visual frame-history ring buffer (chunked VkDeviceMemory; YUV420 1.5 B/px, 2.67x smaller than RGBA8).
    std::vector<VkDeviceMemory> hist_mems;
    std::vector<GpuImage> hist_imgs;
    std::vector<VkFramebuffer> hist_fbs;
    bool hist_yuv = false;
    int hist_cap = 0;
    int hist_req_quality = -1;
    uint32_t hist_w = 0, hist_h = 0;
    int hist_head = 0;
    int hist_count = 0;
    uint64_t hist_total_seq = 0;
    int hist_failed_cap = 0;
    int hist_failed_qual = -1;
} g;

bool fsr_on() {
    static const bool on = [] {
        const char* e = std::getenv("NX_FSR");
        return e && e[0] == '1';
    }();
    return on;
}

float fsr_sharpness() {  // stops of sharpening: 0 the most, 2 none (FSR's own default is 0.2)
    static const float v = [] {
        const char* e = std::getenv("NX_FSR_SHARP");
        return e ? std::max(0.0f, std::min(2.0f, float(std::atof(e)))) : 0.2f;
    }();
    return v;
}

// The intermediate image for a picture of w x h pixels on the target, made again when the size changes.
bool fsr_inter(uint32_t w, uint32_t h) {
    if (g.inter && g.inter_w == w && g.inter_h == h) return true;
    VkDevice d = vk_device();
    if (g.inter) {  // a new size means a new window: the swapchain was remade, which waited for the queue
        p_vkDestroyFramebuffer(d, g.inter_fb, nullptr);
        p_vkDestroyImageView(d, g.inter_view, nullptr);
        p_vkDestroyImage(d, g.inter, nullptr);
        p_vkFreeMemory(d, g.inter_memory, nullptr);
        g.inter = VK_NULL_HANDLE, g.inter_view = VK_NULL_HANDLE, g.inter_fb = VK_NULL_HANDLE;
        g.inter_memory = VK_NULL_HANDLE;
    }
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D, ci.format = VK_FORMAT_R16G16B16A16_SFLOAT, ci.extent = {w, h, 1};
    ci.mipLevels = 1, ci.arrayLayers = 1, ci.samples = VK_SAMPLE_COUNT_1_BIT, ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (p_vkCreateImage(d, &ci, nullptr, &g.inter) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    p_vkGetImageMemoryRequirements(d, g.inter, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size, ai.memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (p_vkAllocateMemory(d, &ai, nullptr, &g.inter_memory) != VK_SUCCESS) return false;
    p_vkBindImageMemory(d, g.inter, g.inter_memory, 0);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = g.inter, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = ci.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (p_vkCreateImageView(d, &vi, nullptr, &g.inter_view) != VK_SUCCESS) return false;
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = g.easu_pass, fi.attachmentCount = 1, fi.pAttachments = &g.inter_view;
    fi.width = w, fi.height = h, fi.layers = 1;
    if (p_vkCreateFramebuffer(d, &fi, nullptr, &g.inter_fb) != VK_SUCCESS) return false;
    g.inter_w = w, g.inter_h = h;
    return true;
}

VkShaderModule module(const uint32_t* code, size_t bytes) {
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = bytes;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    p_vkCreateShaderModule(vk_device(), &ci, nullptr, &m);
    return m;
}

void destroy_targets() {
    VkDevice d = vk_device();
    for (VkFramebuffer f : g.framebuffers) p_vkDestroyFramebuffer(d, f, nullptr);
    for (VkImageView v : g.views) p_vkDestroyImageView(d, v, nullptr);
    g.framebuffers.clear(), g.views.clear();
    if (g.inter_fb) p_vkDestroyFramebuffer(d, g.inter_fb, nullptr);
    if (g.inter_view) p_vkDestroyImageView(d, g.inter_view, nullptr);
    if (g.inter) p_vkDestroyImage(d, g.inter, nullptr);
    if (g.inter_memory) p_vkFreeMemory(d, g.inter_memory, nullptr);
    g.inter_fb = VK_NULL_HANDLE, g.inter_view = VK_NULL_HANDLE, g.inter = VK_NULL_HANDLE;
    g.inter_memory = VK_NULL_HANDLE, g.inter_w = g.inter_h = 0;
}

// A triangle/quad pipeline drawn with vertex shader `vs_code` and fragment shader `fs_code` in render pass `pass`.
bool build_pipeline(VkRenderPass pass, const uint32_t* vs_code, size_t vs_bytes, const uint32_t* fs_code,
                    size_t fs_bytes, bool premul_blend, VkPipeline* out, VkPipelineLayout layout_override = VK_NULL_HANDLE) {
    VkDevice d = vk_device();
    VkShaderModule vs = module(vs_code, vs_bytes), fs = module(fs_code, fs_bytes);
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT, stages[0].module = vs, stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, stages[1].module = fs, stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL, rs.cullMode = VK_CULL_MODE_NONE, rs.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = 0xF;
    if (premul_blend) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1, cb.pAttachments = &blend;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2, ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.stageCount = 2, gp.pStages = stages;
    gp.pVertexInputState = &vin, gp.pInputAssemblyState = &ia, gp.pViewportState = &vp;
    gp.pRasterizationState = &rs, gp.pMultisampleState = &ms, gp.pColorBlendState = &cb, gp.pDynamicState = &ds;
    gp.layout = layout_override ? layout_override : g.layout, gp.renderPass = pass;
    VkResult r = p_vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &gp, nullptr, out);
    p_vkDestroyShaderModule(d, vs, nullptr);
    p_vkDestroyShaderModule(d, fs, nullptr);
    return r == VK_SUCCESS;
}

bool build_pipeline(VkRenderPass pass, const uint32_t* code, size_t bytes, VkPipeline* out) {
    return build_pipeline(pass, kVertex, sizeof kVertex, code, bytes, false, out);
}

bool make_hist_yuv_encoder() {
    if (g.hist_encode_pipeline) return true;
    VkDevice d = vk_device();
    if (!g.hist_encode_pass) {
        VkAttachmentDescription color{};
        color.format = VK_FORMAT_R8_UNORM;
        color.samples = VK_SAMPLE_COUNT_1_BIT;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &ref;
        VkSubpassDependency dep[2] = {};
        dep[0].srcSubpass = VK_SUBPASS_EXTERNAL, dep[0].dstSubpass = 0;
        dep[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dep[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dep[1].srcSubpass = 0, dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dep[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dep[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dep[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rpi.attachmentCount = 1, rpi.pAttachments = &color;
        rpi.subpassCount = 1, rpi.pSubpasses = &sub;
        rpi.dependencyCount = 2, rpi.pDependencies = dep;
        if (p_vkCreateRenderPass(d, &rpi, nullptr, &g.hist_encode_pass) != VK_SUCCESS) return false;
    }
    if (!g.hist_set_layout) {
        VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
                                       &g.sampler};
        VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dli.bindingCount = 1, dli.pBindings = &b;
        if (p_vkCreateDescriptorSetLayout(d, &dli, nullptr, &g.hist_set_layout) != VK_SUCCESS) return false;
    }
    if (!g.hist_layout) {
        VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
        VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pli.setLayoutCount = 1, pli.pSetLayouts = &g.hist_set_layout;
        pli.pushConstantRangeCount = 1, pli.pPushConstantRanges = &push;
        if (p_vkCreatePipelineLayout(d, &pli, nullptr, &g.hist_layout) != VK_SUCCESS) return false;
    }
    return build_pipeline(g.hist_encode_pass, kVertex, sizeof kVertex, kHistEncodeYuv, sizeof kHistEncodeYuv, false,
                          &g.hist_encode_pipeline, g.hist_layout);
}

// FSR's render pass (RGBA16F, left readable by the main pass) and the two pipelines.
bool make_fsr() {
    VkDevice d = vk_device();
    VkAttachmentDescription color{};
    color.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkSubpassDependency dep[2] = {};
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL, dep[0].dstSubpass = 0;  // the last frame's RCAS has read it
    dep[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dep[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[1].srcSubpass = 0, dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;  // RCAS reads what EASU wrote
    dep[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dep[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.attachmentCount = 1, rpi.pAttachments = &color;
    rpi.subpassCount = 1, rpi.pSubpasses = &sub;
    rpi.dependencyCount = 2, rpi.pDependencies = dep;
    if (p_vkCreateRenderPass(d, &rpi, nullptr, &g.easu_pass) != VK_SUCCESS) return false;
    return build_pipeline(g.easu_pass, kEasu, sizeof kEasu, &g.easu) &&
           build_pipeline(g.render_pass, kRcas, sizeof kRcas, &g.rcas);
}

bool make_pipeline(VkFormat format) {
    VkDevice d = vk_device();
    VkAttachmentDescription color{};
    color.format = format;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;  // hardware fast-clear for letterbox bars (present_quad skips bars)
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.attachmentCount = 1, rpi.pAttachments = &color;
    rpi.subpassCount = 1, rpi.pSubpasses = &sub;
    rpi.dependencyCount = 1, rpi.pDependencies = &dep;
    if (p_vkCreateRenderPass(d, &rpi, nullptr, &g.render_pass) != VK_SUCCESS) return false;

    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (p_vkCreateSampler(d, &si, nullptr, &g.sampler) != VK_SUCCESS) return false;
    VkDescriptorSetLayoutBinding b[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, &g.sampler},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dli.bindingCount = 2, dli.pBindings = b;
    if (p_vkCreateDescriptorSetLayout(d, &dli, nullptr, &g.set_layout) != VK_SUCCESS) return false;
    VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1, pli.pSetLayouts = &g.set_layout;
    pli.pushConstantRangeCount = 1, pli.pPushConstantRanges = &push;
    if (p_vkCreatePipelineLayout(d, &pli, nullptr, &g.layout) != VK_SUCCESS) return false;

    bool ok = build_pipeline(g.render_pass, kPresentQuadVertex, sizeof kPresentQuadVertex, kFragment, sizeof kFragment,
                             false, &g.pipeline) &&
              build_pipeline(g.render_pass, kOverlayVertex, sizeof kOverlayVertex, kOverlayFragment,
                             sizeof kOverlayFragment, true, &g.overlay_pipeline);
    if (ok) {
        if (!build_pipeline(g.render_pass, kFragmentYuv, sizeof kFragmentYuv, &g.pipeline_yuv))
            log("nvn/vk: YUV replay present pipeline unavailable");
        if (!make_hist_yuv_encoder())
            log("nvn/vk: YUV replay capture encoder unavailable (will fall back to RGBA8)");
    }
    if (ok && fsr_on() && !make_fsr()) log("nvn/vk: FSR unavailable: plain scaling");
    g.format = format;
    return ok;
}

}  // namespace

bool present_pass_wanted() {
    static const bool on = [] {
        const char* e = std::getenv("NX_PRESENT_PASS");
#if defined(__ANDROID__)
        return !e || e[0] != '0';
#else
        return (e && e[0] == '1') || fsr_on();  // FSR is a pass of this one
#endif
    }();
    return on;
}

void present_pass_release() { destroy_targets(); }  // before the swapchain whose images they view is destroyed
bool present_pass_failed() { return g.failed; }

bool present_pass_targets(VkFormat format, const std::vector<VkImage>& images, VkExtent2D extent,
                          VkSurfaceTransformFlagBitsKHR transform) {
    if (!present_pass_wanted() || g.failed) return false;
    destroy_targets();
    if (g.format != format && g.pipeline) {  // a new swapchain format: a new render pass and pipeline
        VkDevice d = vk_device();
        p_vkDestroyPipeline(d, g.pipeline, nullptr);
        if (g.pipeline_yuv) p_vkDestroyPipeline(d, g.pipeline_yuv, nullptr);
        if (g.overlay_pipeline) p_vkDestroyPipeline(d, g.overlay_pipeline, nullptr);
        p_vkDestroyRenderPass(d, g.render_pass, nullptr);
        g.pipeline = g.pipeline_yuv = g.overlay_pipeline = VK_NULL_HANDLE, g.render_pass = VK_NULL_HANDLE;
        if (g.easu) p_vkDestroyPipeline(d, g.easu, nullptr);
        if (g.rcas) p_vkDestroyPipeline(d, g.rcas, nullptr);
        if (g.easu_pass) p_vkDestroyRenderPass(d, g.easu_pass, nullptr);
        g.easu = g.rcas = VK_NULL_HANDLE, g.easu_pass = VK_NULL_HANDLE;
    }
    if (!g.pipeline && !make_pipeline(format)) {
        log("nvn/vk: present pass unavailable: frames are blitted");
        g.failed = true;
        return false;
    }
    VkDevice d = vk_device();
    for (VkImage img : images) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView v = VK_NULL_HANDLE;
        p_vkCreateImageView(d, &vi, nullptr, &v);
        g.views.push_back(v);
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = g.render_pass, fi.attachmentCount = 1, fi.pAttachments = &v;
        fi.width = extent.width, fi.height = extent.height, fi.layers = 1;
        VkFramebuffer fb = VK_NULL_HANDLE;
        if (p_vkCreateFramebuffer(d, &fi, nullptr, &fb) != VK_SUCCESS) return false;
        g.framebuffers.push_back(fb);
    }
    g.extent = extent, g.transform = transform;
    return true;
}

bool present_pass_record(VkCommandBuffer cb, GpuImage& src, const int32_t* crop, uint32_t index,
                         bool is_paused_redraw, bool is_yuv_history) {
    if (!g.pipeline || index >= g.framebuffers.size() || !src.view || src.levels != 1 || src.layers != 1 ||
        src.view_type != VK_IMAGE_VIEW_TYPE_2D || !(src.aspect & VK_IMAGE_ASPECT_COLOR_BIT))
        return false;
    const bool use_yuv = is_yuv_history && g.pipeline_yuv && g.hist_w > 0 && g.hist_h > 0;
    transition(cb, src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    // The set and the circles' uniform data come from this submit's slot (descriptor pool and upload ring, reset when
    // the slot is retired): nothing a frame still in flight reads is written. Per swapchain image they were not safe
    // (MAILBOX can hand an image back before the frame that last drew into it finished; review of DEBUG-2.md #88).
    VkDescriptorSet set = descriptor_set(g.set_layout);
    constexpr size_t kOverlayBytes = sizeof(OverlayShapeGpu) * kOverlayMax;
    Upload ubo = upload_alloc(kOverlayBytes, 256);
    std::memset(ubo.ptr, 0, kOverlayBytes);
    VkDescriptorImageInfo ii{g.sampler, src.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorBufferInfo bi{ubo.buffer, ubo.offset, kOverlayBytes};
    VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    w[0].dstSet = set, w[0].descriptorCount = 1, w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[0].pImageInfo = &ii;
    w[1].dstSet = set, w[1].dstBinding = 1, w[1].descriptorCount = 1, w[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    w[1].pBufferInfo = &bi;
    p_vkUpdateDescriptorSets(vk_device(), 2, w, 0, nullptr);

    Push p{};
    // Host uv -> upright uv, undoing the clockwise turn the display applies (as vk_present.cpp),
    // optionally composed with Instant Replay camera rotation (0/90/180/270 deg CW).
    static const float kRot[4][6] = {{1, 0, 0, 1, 0, 0}, {0, -1, 1, 0, 0, 1}, {-1, 0, 0, -1, 1, 1}, {0, 1, -1, 0, 1, 0}};
    int r_disp = g.transform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR    ? 1
                 : g.transform == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR ? 2
                 : g.transform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR ? 3
                                                                          : 0;
    float replay_zoom = 1.0f, replay_cx = 0.5f, replay_cy = 0.5f;
    int replay_rot = 0;
    const bool replay_on = plat::instant_replay_active();
    if (replay_on) {
        plat::instant_replay_camera(replay_zoom, replay_cx, replay_cy, &replay_rot);
    }
    int r = (r_disp + replay_rot) & 3;
    std::memcpy(p.rot, kRot[r], 4 * sizeof(float));
    p.off[0] = kRot[r][4], p.off[1] = kRot[r][5];
    bool sideways = r == 1 || r == 3;
    float tw = float(sideways ? g.extent.height : g.extent.width), th = float(sideways ? g.extent.width : g.extent.height);
    const int fill = replay_on ? 0 : plat::present_stretch_mode();

    float cx = 0, cy = 0, cw = 0, ch = 0;
    if (use_yuv) {
        // YUV420 history frames are already captured upright at logical size (g.hist_w x g.hist_h).
        cw = float(g.hist_w), ch = float(g.hist_h);
        p.crop[0] = 0.0f, p.crop[1] = 0.0f, p.crop[2] = 1.0f, p.crop[3] = 1.0f;
        if (fill == 2) {
            const float over = std::max(tw / cw, th / ch);
            const float fx = std::min(1.0f, tw / (cw * over)), fy = std::min(1.0f, th / (ch * over));
            p.crop[0] = (1.0f - fx) * 0.5f, p.crop[1] = (1.0f - fy) * 0.5f;
            p.crop[2] = fx, p.crop[3] = fy;
            cw *= fx, ch *= fy;
        }
        p.extra[0] = float(g.hist_w), p.extra[1] = float(g.hist_h);
    } else {
        // The part of the texture shown (nvnWindowSetCrop), fit into the upright target keeping its aspect.
        cw = float(src.width), ch = float(src.height);
        if (crop && crop[2] > 0 && crop[3] > 0 && crop[0] + crop[2] <= int32_t(src.width) &&
            crop[1] + crop[3] <= int32_t(src.height))
            cx = float(crop[0]), cy = float(crop[1]), cw = float(crop[2]), ch = float(crop[3]);
        // NX_STRETCH (the launcher's "Pantalla completa", live-reloadable): 0 keeps the picture's aspect with bars;
        // 1 stretches it over the whole screen; 2 fills the screen keeping the aspect, cutting what overflows.
        if (fill == 2) {
            const float over = std::max(tw / cw, th / ch);
            const float fx = std::min(1.0f, tw / (cw * over)), fy = std::min(1.0f, th / (ch * over));
            cx += cw * (1 - fx) / 2, cy += ch * (1 - fy) / 2, cw *= fx, ch *= fy;
        }
        p.crop[0] = cx / float(src.width), p.crop[1] = cy / float(src.height);
        p.crop[2] = cw / float(src.width), p.crop[3] = ch / float(src.height);
        if (origin_lower_left())  // row 0 is the bottom of the picture (and the crop's y counts from it): read upwards
            p.crop[1] = (cy + ch) / float(src.height), p.crop[3] = -ch / float(src.height);
    }

    float base_scale = std::min(tw / cw, th / ch);
    float bw = fill ? 1.0f : (cw * base_scale / tw);
    float bh = fill ? 1.0f : (ch * base_scale / th);

    // Apply Instant Replay smooth 2D camera zoom (1.0x..5.0x) and panning with square-pixel portrait/wide expansion!
    if (replay_on && replay_zoom > 1.001f) {
        const float mag_w = cw * base_scale * replay_zoom;
        const float mag_h = ch * base_scale * replay_zoom;
        bw = std::min(1.0f, mag_w / tw);
        bh = std::min(1.0f, mag_h / th);
        const float vw = std::min(1.0f, (bw * tw) / mag_w);
        const float vh = std::min(1.0f, (bh * th) / mag_h);
        const float clamped_x = std::clamp(replay_cx, 0.5f * vw, 1.0f - 0.5f * vw);
        const float clamped_y = std::clamp(replay_cy, 0.5f * vh, 1.0f - 0.5f * vh);
        const float u0 = clamped_x - 0.5f * vw;
        const float v0 = clamped_y - 0.5f * vh;
        p.crop[0] += p.crop[2] * u0;
        p.crop[1] += p.crop[3] * v0;
        p.crop[2] *= vw;
        p.crop[3] *= vh;
    }

    p.box[0] = (1 - bw) / 2, p.box[1] = (1 - bh) / 2, p.box[2] = bw, p.box[3] = bh;
    // The touch controls (platform_android_input.cpp), in upright uv; none elsewhere.
    plat::OverlayShape shapes[kOverlayMax];
    size_t count = plat::touch_overlay(shapes, kOverlayMax);
    // NX_SHOW_FPS=1 (live-reloadable): presents over the last second, top left.
    if (plat::show_fps_enabled() && !plat::instant_replay_active() && count < kOverlayMax) {
        static uint64_t t0 = plat::monotonic_ns(), frames = 0;
        static uint32_t fps = 0;
        uint64_t now = plat::monotonic_ns();
        if (!is_paused_redraw) {
            frames++;
            if (now - t0 >= 1'000'000'000ull)
                fps = uint32_t((frames * 1'000'000'000ull + (now - t0) / 2) / (now - t0)), frames = 0, t0 = now;
        }
        uint32_t v = std::min<uint32_t>(fps, 99);
        uint32_t label = plat::touch_label(plat::Glyph(plat::kGlyphDigit0 + v / 10), plat::Glyph(plat::kGlyphDigit0 + v % 10));
        shapes[count++] = {0.20f, 0.05f, 0.035f, 0.0f, label};
    }
    auto* dst = reinterpret_cast<OverlayShapeGpu*>(ubo.ptr);
    for (size_t k = 0; k < count; k++) {
        uint32_t g1 = shapes[k].label & plat::kGlyphMask;
        uint32_t g2 = (shapes[k].label >> plat::kGlyphShift) & plat::kGlyphMask;
        dst[k].geom[0] = shapes[k].x;
        dst[k].geom[1] = shapes[k].y;
        dst[k].geom[2] = shapes[k].r;
        dst[k].geom[3] = std::clamp(shapes[k].alpha, 0.0f, 1.0f);
        dst[k].glyphs[0] = pack_glyph_lo30(g1);
        dst[k].glyphs[1] = pack_glyph_lo30(g2);
        dst[k].glyphs[2] = pack_glyph_hi5(g1) | (pack_glyph_hi5(g2) << 5u) | ((g1 != 0u) ? 1024u : 0u) |
                           ((g2 != 0u) ? 2048u : 0u);
        dst[k].glyphs[3] = 0;
    }
    p.off[2] = float(count), p.off[3] = tw / th;

    // FSR 1: upscale the shown part into `inter` (the picture's size on the target), then sharpen it in the main pass.
    uint32_t out_w = uint32_t(bw * tw + 0.5f), out_h = uint32_t(bh * th + 0.5f);
    VkDescriptorSet rcas_set = VK_NULL_HANDLE;
    constexpr VkShaderStageFlags kPushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    if (!use_yuv && replay_zoom <= 1.001f && g.easu && g.rcas && r == 0 && out_w > cw * 1.01f && out_h > ch * 1.01f &&
        fsr_inter(out_w, out_h)) {
        if (!g.fsr_logged)
            log("nvn/vk: FSR 1: %.0fx%.0f -> %ux%u (sharpness %.2f stops)", cw, ch, out_w, out_h, fsr_sharpness()),
                g.fsr_logged = true;
        struct { float a[4], b[4], c[4], d[4]; } e{};
        e.a[0] = cw / float(out_w), e.a[1] = ch / float(out_h);
        e.a[2] = 0.5f * e.a[0] - 0.5f, e.a[3] = 0.5f * e.a[1] - 0.5f;
        e.b[0] = cx, e.b[1] = cy, e.b[2] = cw, e.b[3] = ch;
        VkRenderPassBeginInfo eb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        eb.renderPass = g.easu_pass, eb.framebuffer = g.inter_fb, eb.renderArea = {{0, 0}, {out_w, out_h}};
        p_vkCmdBeginRenderPass(cb, &eb, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport ev{0, 0, float(out_w), float(out_h), 0, 1};
        VkRect2D es{{0, 0}, {out_w, out_h}};
        p_vkCmdSetViewport(cb, 0, 1, &ev);
        p_vkCmdSetScissor(cb, 0, 1, &es);
        p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.easu);
        p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &set, 0, nullptr);
        p_vkCmdPushConstants(cb, g.layout, kPushStages, 0, sizeof e, &e);
        p_vkCmdDraw(cb, 3, 1, 0, 0);
        p_vkCmdEndRenderPass(cb);
        rcas_set = descriptor_set(g.set_layout);
        VkDescriptorImageInfo ri{g.sampler, g.inter_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet rw[2] = {w[0], w[1]};
        rw[0].dstSet = rcas_set, rw[0].pImageInfo = &ri;
        rw[1].dstSet = rcas_set;
        p_vkUpdateDescriptorSets(vk_device(), 2, rw, 0, nullptr);
        p.crop[0] = float(out_w), p.crop[1] = float(out_h), p.crop[2] = std::exp2(-fsr_sharpness()), p.crop[3] = 0;
    }

    VkClearValue clear_black{{{0.0f, 0.0f, 0.0f, 1.0f}}};
    VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.render_pass, rb.framebuffer = g.framebuffers[index], rb.renderArea = {{0, 0}, g.extent};
    rb.clearValueCount = 1, rb.pClearValues = &clear_black;
    p_vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v{0, 0, float(g.extent.width), float(g.extent.height), 0, 1};
    VkRect2D sc{{0, 0}, g.extent};
    p_vkCmdSetViewport(cb, 0, 1, &v);
    p_vkCmdSetScissor(cb, 0, 1, &sc);
    VkPipeline main_pipe = use_yuv ? g.pipeline_yuv : (rcas_set ? g.rcas : g.pipeline);
    p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, main_pipe);
    VkDescriptorSet main_set = rcas_set ? rcas_set : set;
    p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &main_set, 0, nullptr);
    p_vkCmdPushConstants(cb, g.layout, kPushStages, 0, sizeof p, &p);
    p_vkCmdDraw(cb, main_pipe == g.pipeline ? 6 : 3, 1, 0, 0);
    if (count > 0 && g.overlay_pipeline) {
        p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.overlay_pipeline);
        p_vkCmdDraw(cb, 6, uint32_t(count), 0, 0);
    }
    p_vkCmdEndRenderPass(cb);
    return true;
}

// NX_PRESENT_TEST=<w>x<h>[:<90|180|270>] (headless, with NX_DUMP_FRAMES): the pass draws into an offscreen image
// of that size and transform, and that image is dumped in place of the window texture. It checks the rotation, the
// fit and the alpha without a phone (a Galaxy S23 held sideways: 1080x2340:90).
GpuImage* present_pass_test_target() {
    static GpuImage img;
    static bool tried = false;
    if (tried) return img.image ? &img : nullptr;
    tried = true;
    const char* e = std::getenv("NX_PRESENT_TEST");
    uint32_t w = 0, h = 0, deg = 0;
    if (!e || std::sscanf(e, "%ux%u:%u", &w, &h, &deg) < 2 || !w || !h) return nullptr;
    VkDevice d = vk_device();
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D, ci.format = VK_FORMAT_R8G8B8A8_UNORM, ci.extent = {w, h, 1};
    ci.mipLevels = 1, ci.arrayLayers = 1, ci.samples = VK_SAMPLE_COUNT_1_BIT, ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (p_vkCreateImage(d, &ci, nullptr, &img.image) != VK_SUCCESS) return nullptr;
    VkMemoryRequirements req{};
    p_vkGetImageMemoryRequirements(d, img.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size, ai.memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    p_vkAllocateMemory(d, &ai, nullptr, &img.memory);
    p_vkBindImageMemory(d, img.image, img.memory, 0);
    img.format = VK_FORMAT_R8G8B8A8_UNORM, img.width = w, img.height = h;
    VkSurfaceTransformFlagBitsKHR t = deg == 90    ? VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR
                                      : deg == 180 ? VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR
                                      : deg == 270 ? VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR
                                                   : VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    if (!present_pass_targets(img.format, {img.image}, {w, h}, t)) {
        log("nvn/vk: present test: the pass is off (NX_PRESENT_PASS=1)");
        return nullptr;
    }
    log("nvn/vk: present test: %ux%u, turned %u degrees", w, h, deg);
    return &img;
}

int present_history_capacity() { return !g.hist_mems.empty() ? g.hist_cap : 0; }
int present_history_quality() { return !g.hist_mems.empty() ? g.hist_req_quality : -1; }
bool present_history_is_yuv() { return !g.hist_mems.empty() && g.hist_yuv; }

static uint64_t history_memory_budget_bytes() {
#if defined(__linux__) || defined(__ANDROID__)
    long pages = sysconf(_SC_PHYS_PAGES);
    long ps = sysconf(_SC_PAGESIZE);
    if (pages > 0 && ps > 0) {
        uint64_t total = uint64_t(pages) * uint64_t(ps);
        // Keep replay ring within 30% of physical RAM (capped 256 MB .. 2048 MB) to avoid Android LMK kills.
        return std::clamp<uint64_t>(total * 30ull / 100ull, 256ull << 20, 2048ull << 20);
    }
#endif
    return 1536ull << 20;
}

static void destroy_history() {
    VkDevice d = vk_device();
    for (VkFramebuffer fb : g.hist_fbs) {
        if (fb) p_vkDestroyFramebuffer(d, fb, nullptr);
    }
    g.hist_fbs.clear();
    for (auto& img : g.hist_imgs) {
        if (img.view) p_vkDestroyImageView(d, img.view, nullptr);
        if (img.image) p_vkDestroyImage(d, img.image, nullptr);
    }
    g.hist_imgs.clear();
    for (VkDeviceMemory m : g.hist_mems) {
        if (m) p_vkFreeMemory(d, m, nullptr);
    }
    g.hist_mems.clear();
    g.hist_yuv = false;
    g.hist_cap = 0;
    g.hist_req_quality = -1;
    g.hist_w = 0;
    g.hist_h = 0;
    g.hist_head = 0;
    g.hist_count = 0;
    g.hist_total_seq = 0;
    plat::set_frame_history_info(0, 0, 0, 0, false);
    plat::reset_frame_rewind();
}

static bool try_alloc_history(VkDevice d, int want_frames, uint32_t w, uint32_t h, int req_quality, bool use_yuv) {
    // Ensure even dimensions for YUV 4:2:0 chroma planes.
    w &= ~1u;
    h &= ~1u;
    const uint32_t img_h = use_yuv ? (h + h / 2u) : h;

    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = use_yuv ? VK_FORMAT_R8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {w, img_h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = use_yuv ? (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)
                       : (VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);

    g.hist_imgs.assign(size_t(want_frames), GpuImage{});
    if (use_yuv) g.hist_fbs.assign(size_t(want_frames), VK_NULL_HANDLE);
    VkMemoryRequirements req{};
    for (int i = 0; i < want_frames; i++) {
        if (p_vkCreateImage(d, &ci, nullptr, &g.hist_imgs[size_t(i)].image) != VK_SUCCESS) {
            destroy_history();
            return false;
        }
        if (i == 0) p_vkGetImageMemoryRequirements(d, g.hist_imgs[0].image, &req);
    }
    const uint64_t align = std::max<uint64_t>(req.alignment, 4096);
    const uint64_t stride = (req.size + align - 1) & ~(align - 1);
    const uint64_t est_total = stride * uint64_t(want_frames);
    const uint64_t budget = history_memory_budget_bytes();
    if (est_total > budget) {
        destroy_history();
        return false;
    }
    const uint32_t mem_type = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    // Chunk allocations at <= 64 MB each so mobile drivers with smaller maxMemoryAllocationSize handle 300-1200 frames safely.
    constexpr uint64_t kMaxChunkBytes = 64ull << 20;
    const int per_chunk = std::max(1, int(kMaxChunkBytes / std::max<uint64_t>(stride, 1)));
    uint64_t total_bytes = 0;

    for (int base = 0; base < want_frames; base += per_chunk) {
        int cnt = std::min(per_chunk, want_frames - base);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = stride * uint64_t(cnt);
        ai.memoryTypeIndex = mem_type;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        if (p_vkAllocateMemory(d, &ai, nullptr, &mem) != VK_SUCCESS) {
            destroy_history();
            return false;
        }
        g.hist_mems.push_back(mem);
        total_bytes += ai.allocationSize;
        for (int j = 0; j < cnt; j++) {
            const size_t idx = size_t(base + j);
            GpuImage& img = g.hist_imgs[idx];
            if (p_vkBindImageMemory(d, img.image, mem, stride * uint64_t(j)) != VK_SUCCESS) {
                destroy_history();
                return false;
            }
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = img.image;
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = ci.format;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (p_vkCreateImageView(d, &vi, nullptr, &img.view) != VK_SUCCESS) {
                destroy_history();
                return false;
            }
            if (use_yuv) {
                VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
                fi.renderPass = g.hist_encode_pass;
                fi.attachmentCount = 1;
                fi.pAttachments = &img.view;
                fi.width = w;
                fi.height = img_h;
                fi.layers = 1;
                if (p_vkCreateFramebuffer(d, &fi, nullptr, &g.hist_fbs[idx]) != VK_SUCCESS) {
                    destroy_history();
                    return false;
                }
            }
            img.format = ci.format;
            img.width = w;
            img.height = img_h;
            img.levels = 1;
            img.layers = 1;
            img.view_type = VK_IMAGE_VIEW_TYPE_2D;
            img.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
            img.layout = VK_IMAGE_LAYOUT_UNDEFINED;
        }
    }
    g.hist_yuv = use_yuv;
    g.hist_cap = want_frames;
    g.hist_req_quality = req_quality;
    g.hist_w = w;
    g.hist_h = h;
    g.hist_head = 0;
    g.hist_count = 0;
    g.hist_total_seq = 0;
    g.hist_failed_cap = 0;
    g.hist_failed_qual = -1;
    plat::set_frame_history_info(0, 0, w, h, use_yuv);
    log("nvn/vk: replay history ring allocated (%d frames @ %ux%u %s, %.1f MB in %zu chunk(s), budget %.0f MB)",
        want_frames, w, h, use_yuv ? "YUV420" : "RGBA8", double(total_bytes) / (1024.0 * 1024.0), g.hist_mems.size(),
        double(budget) / (1024.0 * 1024.0));
    return true;
}

void present_history_sync(int want_frames, int want_quality, uint32_t src_w, uint32_t src_h) {
    want_quality = std::clamp(want_quality, 0, 3);
    if (want_frames <= 0) {
        if (!g.hist_mems.empty()) destroy_history();
        g.hist_failed_cap = 0;
        g.hist_failed_qual = -1;
        return;
    }
    if (!g.hist_mems.empty() && g.hist_cap == want_frames && g.hist_req_quality == want_quality) return;
    if (g.hist_mems.empty() && g.hist_failed_cap == want_frames && g.hist_failed_qual == want_quality) return;
    if (!g.hist_mems.empty()) destroy_history();
    VkDevice d = vk_device();
    if (!d) return;

    const bool use_yuv = (g.hist_encode_pipeline != VK_NULL_HANDLE && g.pipeline_yuv != VK_NULL_HANDLE);
    // Tier 0: 640x360, Tier 1: 960x540, Tier 2: 1280x720, Tier 3: Native Full HD (capped to actual rendered size).
    uint32_t tier_w[4] = {640u, 960u, 1280u, 1920u};
    uint32_t tier_h[4] = {360u, 540u, 720u, 1080u};
    if (src_w >= 480u && src_h >= 270u) {
        const uint32_t cap_w = (src_w + 1u) & ~1u;
        const uint32_t cap_h = (src_h + 1u) & ~1u;
        for (int q = 0; q < 4; q++) {
            if (tier_w[q] > cap_w || tier_h[q] > cap_h) {
                tier_w[q] = cap_w;
                tier_h[q] = cap_h;
            }
        }
    }
    // Try requested quality first; gracefully step down if device RAM/VRAM budget cannot hold the full tier.
    for (int q = want_quality; q >= 0; q--) {
        if (q < want_quality && tier_w[q] == tier_w[q + 1] && tier_h[q] == tier_h[q + 1]) continue;
        if (try_alloc_history(d, want_frames, tier_w[q], tier_h[q], want_quality, use_yuv)) {
            if (q < want_quality)
                log("nvn/vk: replay history stepped down from tier %d to %ux%u", want_quality, tier_w[q], tier_h[q]);
            return;
        }
    }
    // Final ultra-compact fallback (480x270) so even 20s buffers work on low-RAM devices.
    if (try_alloc_history(d, want_frames, 480u, 270u, want_quality, use_yuv)) return;
    g.hist_failed_cap = want_frames;
    g.hist_failed_qual = want_quality;
    log("nvn/vk: frame history allocation failed (%d frames, quality %d)", want_frames, want_quality);
}

void present_history_capture(VkCommandBuffer cb, GpuImage& src, const int32_t* crop) {
    if (g.hist_mems.empty() || g.hist_cap <= 0 || !src.image || !src.width || !src.height) return;
    GpuImage& dst = g.hist_imgs[size_t(g.hist_head)];
    int32_t cx = 0, cy = 0, cw = int32_t(src.width), ch = int32_t(src.height);
    if (crop && crop[2] > 0 && crop[3] > 0 && crop[0] + crop[2] <= int32_t(src.width) &&
        crop[1] + crop[3] <= int32_t(src.height)) {
        cx = crop[0], cy = crop[1], cw = crop[2], ch = crop[3];
    }
    if (g.hist_yuv && g.hist_encode_pipeline && size_t(g.hist_head) < g.hist_fbs.size() && src.view &&
        src.levels == 1 && src.layers == 1 && src.view_type == VK_IMAGE_VIEW_TYPE_2D &&
        (src.aspect & VK_IMAGE_ASPECT_COLOR_BIT)) {
        transition(cb, src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        VkDescriptorSet hset = descriptor_set(g.hist_set_layout);
        VkDescriptorImageInfo ii{g.sampler, src.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = hset, w.dstBinding = 0, w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w.pImageInfo = &ii;
        p_vkUpdateDescriptorSets(vk_device(), 1, &w, 0, nullptr);

        Push hp{};
        hp.crop[0] = float(cx) / float(src.width);
        hp.crop[1] = float(cy) / float(src.height);
        hp.crop[2] = float(cw) / float(src.width);
        hp.crop[3] = float(ch) / float(src.height);
        if (origin_lower_left()) {
            hp.crop[1] = float(cy + ch) / float(src.height);
            hp.crop[3] = -float(ch) / float(src.height);
        }
        hp.extra[0] = float(g.hist_w);
        hp.extra[1] = float(g.hist_h);

        const uint32_t img_h = g.hist_h + g.hist_h / 2u;
        VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rb.renderPass = g.hist_encode_pass;
        rb.framebuffer = g.hist_fbs[size_t(g.hist_head)];
        rb.renderArea = {{0, 0}, {g.hist_w, img_h}};
        p_vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport vp{0, 0, float(g.hist_w), float(img_h), 0, 1};
        VkRect2D sc{{0, 0}, {g.hist_w, img_h}};
        p_vkCmdSetViewport(cb, 0, 1, &vp);
        p_vkCmdSetScissor(cb, 0, 1, &sc);
        p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.hist_encode_pipeline);
        p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.hist_layout, 0, 1, &hset, 0, nullptr);
        p_vkCmdPushConstants(cb, g.hist_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof hp, &hp);
        p_vkCmdDraw(cb, 3, 1, 0, 0);
        p_vkCmdEndRenderPass(cb);
        dst.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    } else if (!g.hist_yuv) {
        transition(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        transition(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[0] = {cx, cy, 0};
        blit.srcOffsets[1] = {cx + cw, cy + ch, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[0] = {0, 0, 0};
        blit.dstOffsets[1] = {int32_t(g.hist_w), int32_t(g.hist_h), 1};
        const VkFilter filter = (cw == int32_t(g.hist_w) && ch == int32_t(g.hist_h)) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        p_vkCmdBlitImage(cb, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, filter);
        transition(cb, dst, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    } else {
        return;
    }
    g.hist_head = (g.hist_head + 1) % g.hist_cap;
    if (g.hist_count < g.hist_cap) g.hist_count++;
    g.hist_total_seq++;
    plat::set_frame_history_info(g.hist_count, g.hist_total_seq, g.hist_w, g.hist_h, g.hist_yuv);
}

GpuImage* present_history_image(int rewind_offset) {
    if (g.hist_mems.empty() || g.hist_cap <= 0 || rewind_offset <= 0 || rewind_offset >= g.hist_count) return nullptr;
    int idx = (g.hist_head - 1 - rewind_offset + g.hist_cap * 2) % g.hist_cap;
    return &g.hist_imgs[size_t(idx)];
}

GpuImage* present_history_image_exact(int offset_from_newest) {
    if (g.hist_mems.empty() || g.hist_cap <= 0 || g.hist_count <= 0) return nullptr;
    int off = std::clamp(offset_from_newest, 0, g.hist_count - 1);
    int idx = (g.hist_head - 1 - off + g.hist_cap * 2) % g.hist_cap;
    return &g.hist_imgs[size_t(idx)];
}

}  // namespace nx::nvn
