// Texture storage layout (docs/NVN.md, N4): how many bytes of a memory pool an NVN texture occupies, and how it is
// aligned. The SDK driver computes this through its device's surface-layout object, which only its own
// nvnDeviceInitialize (talking to the GPU kernel driver) sets up, so we compute it here: Maxwell block-linear.
//
// Format facts come from the driver's own format table (sdk+0xd34198 in SDK 16.2, 0x30 bytes per NVNformat):
//   word 2: block width (byte 0), block height (byte 1); word 4: bytes per block (byte 0).
// Block linear: the image is cut into GOBs of 64 bytes x 8 rows; GOBs stack vertically into blocks of
// 1..16 GOBs (the block height, picked per mip level from the level's height); a level's rows of blocks are
// 64-byte aligned in width and block-aligned in height. Pre-tiled data (BNTX) is laid out the same way, so the
// sizes must not come out smaller than the real driver's.
#include <algorithm>

#include "nvn.h"

namespace nx::nvn {

namespace {

constexpr uint64_t kFormatTable = 0xd34198;  // in sdk (SDK 16.2: Wonder)
constexpr uint32_t kFormatCount = 0xd0;
static uint32_t g_format_entry = 0x30;

struct FormatInfo {
    uint32_t block_w = 1, block_h = 1, bytes = 4;
};

// The table moves with the SDK (P5R's 13.3.2 has it at sdk+0xcd0d90; BBTAG has entry size 0x34 at sdk+0x923078;
// Wonder has 0xd34198 with 0x30). It is found by its entries: R8 (0x1) 1x1 of 1 byte, BC3 (0x44) 4x4 of 16,
// ASTC 12x12 (0x86) 12x12.
bool format_table_at(const LoadedModule& m, uint64_t off, uint32_t entry_size) {
    if (off + uint64_t(kFormatCount) * entry_size > m.size) return false;
    auto word = [&](uint32_t format, int k) {
        return reinterpret_cast<const uint32_t*>(m.base + off + uint64_t(format) * entry_size)[k];
    };
    return (word(0x1, 2) & 0xFFFF) == 0x0101 && (word(0x1, 4) & 0xFF) == 1 && (word(0x44, 2) & 0xFFFF) == 0x0404 &&
           (word(0x44, 4) & 0xFF) == 16 && (word(0x86, 2) & 0xFFFF) == 0x0C0C;
}

uint64_t format_table() {
    const LoadedModule* m = module_at(find_symbol("nvnBootstrapLoader"));
    if (!m) return 0;
    for (uint32_t es : {0x30u, 0x34u}) {
        if (format_table_at(*m, kFormatTable, es)) {
            g_format_entry = es;
            return m->base + kFormatTable;
        }
        for (uint64_t off = 0; off + uint64_t(kFormatCount) * es <= m->size; off += 4) {
            if (format_table_at(*m, off, es)) {
                g_format_entry = es;
                log("nvn: format table at %s (entry size %#x)", describe(m->base + off).c_str(), es);
                return m->base + off;
            }
        }
    }
    log("nvn: format table not found in sdk: using built-in NVN format layout fallback");
    return 0;
}

FormatInfo format_info_fallback(uint32_t format) {
    // Fallback when an SDK version's internal NVN format table layout isn't matched (e.g. SDK 21.4.1).
    if (format >= 0x41 && format <= 0x50) {
        // BC1 (0x41,0x42,0x45,0x46) and BC4 (0x49,0x4a) are 8 bytes per 4x4 block; BC2/BC3/BC5/BC6H/BC7 are 16 bytes.
        uint32_t b = (format == 0x41 || format == 0x42 || format == 0x45 || format == 0x46 ||
                      format == 0x49 || format == 0x4a)
                         ? 8u
                         : 16u;
        return {4, 4, b};
    }
    if (format >= 0x79 && format <= 0x94) {
        static constexpr uint8_t kBw[14] = {4, 5, 5, 6, 6, 8, 8, 8, 10, 10, 10, 10, 12, 12};
        static constexpr uint8_t kBh[14] = {4, 4, 5, 5, 6, 5, 6, 8, 5, 6, 8, 10, 10, 12};
        uint32_t idx = (format >= 0x87) ? (format - 0x87) : (format - 0x79);
        return {kBw[idx], kBh[idx], 16};
    }
    if (format == 0x33 || format == 0x35) return {1, 1, 4};  // D24, D24S8
    if (format == 0x36) return {1, 1, 8};                    // D32FS8
    if (format == 0x3f) return {1, 1, 4};                    // R11G11B10F
    VkFormat vf = vk_format(format);
    uint32_t b = vk_block_bytes(vf);
    if (b) return {1, 1, b};
    return {1, 1, 4};
}

FormatInfo format_info(uint32_t format) {
    static const uint64_t table = format_table();
    if (!table || format >= kFormatCount) return format_info_fallback(format);
    const uint32_t* e = reinterpret_cast<const uint32_t*>(table + uint64_t(format) * g_format_entry);
    uint32_t bw = e[2] & 0xFF, bh = (e[2] >> 8) & 0xFF, bytes = e[4] & 0xFF;
    if (bw && bh && bytes) return {bw, bh, bytes};
    return format_info_fallback(format);
}

uint32_t div_up(uint32_t a, uint32_t b) { return (a + b - 1) / b; }

// Block height in GOBs for a level `rows` block rows tall: the smallest power of two >= rows / 8, at most 16.
uint32_t block_height_gobs(uint32_t rows) {
    uint32_t gobs = div_up(rows, 8), h = 1;
    while (h < gobs && h < 16) h <<= 1;
    return h;
}

struct Layout {
    uint64_t size = 0, alignment = 512;
};

Layout compute(CPU& c, uint64_t builder) {
    uint32_t target = uint32_t(driver(c, "nvnTextureBuilderGetTarget", {builder}));
    uint32_t format = uint32_t(driver(c, "nvnTextureBuilderGetFormat", {builder}));
    uint32_t width = std::max<uint32_t>(1, uint32_t(driver(c, "nvnTextureBuilderGetWidth", {builder})));
    uint32_t height = std::max<uint32_t>(1, uint32_t(driver(c, "nvnTextureBuilderGetHeight", {builder})));
    uint32_t depth = std::max<uint32_t>(1, uint32_t(driver(c, "nvnTextureBuilderGetDepth", {builder})));
    if (target == 8 && depth < 6) depth = 6;  // NVN_TEXTURE_TARGET_CUBEMAP implicitly has 6 faces
    uint32_t levels = std::max<uint32_t>(1, uint32_t(driver(c, "nvnTextureBuilderGetLevels", {builder})));
    uint32_t samples = std::max<uint32_t>(1, uint32_t(driver(c, "nvnTextureBuilderGetSamples", {builder})));
    uint32_t stride = uint32_t(driver(c, "nvnTextureBuilderGetStride", {builder}));
    FormatInfo f = format_info(format);
    Layout l;
    if (target == 10) {  // NVN_TEXTURE_TARGET_BUFFER: 1D linear elements
        l.size = uint64_t(width) * f.bytes;
        l.alignment = 0x100;
        return l;
    }
    if (stride) {  // linear (pitch) texture
        l.size = uint64_t(stride) * div_up(height, f.block_h) * depth;
        l.alignment = 0x100;
        return l;
    }
    uint64_t layer = 0;
    uint32_t bh0 = block_height_gobs(div_up(height, f.block_h));
    for (uint32_t level = 0; level < levels; level++) {
        uint32_t w = std::max(1u, width >> level), h = std::max(1u, height >> level);
        uint32_t cols = div_up(w, f.block_w), rows = div_up(h, f.block_h);
        uint32_t bh = std::min(bh0, block_height_gobs(rows));
        uint64_t pitch = (uint64_t(cols) * f.bytes + 63) & ~63ull;
        uint64_t tall = (uint64_t(rows) + 8 * bh - 1) / (8 * bh) * (8 * bh);
        layer += pitch * tall;
    }
    uint64_t block = 512ull * bh0;  // one block: 64 bytes x 8 rows x block height
    layer = (layer + block - 1) / block * block;
    l.size = layer * depth * samples;
    l.alignment = block;
    return l;
}

void GetStorageSize(CPU& c) { c.x[0] = compute(c, c.x[0]).size; }            // size_t (const NVNtextureBuilder*)
void GetStorageAlignment(CPU& c) { c.x[0] = compute(c, c.x[0]).alignment; }  // size_t (const NVNtextureBuilder*)
void GetStorageClass(CPU& c) { c.x[0] = 0; }  // NVNstorageClass: only matters for compression / sparse tiles

}  // namespace

uint64_t texture_storage_size(CPU& c, uint64_t builder) { return compute(c, builder).size; }

void format_block(uint32_t format, uint32_t& block_w, uint32_t& block_h, uint32_t& bytes) {
    FormatInfo f = format_info(format);
    block_w = f.block_w, block_h = f.block_h, bytes = f.bytes;
}

NX_HLE("nvnTextureBuilderGetStorageSize", GetStorageSize);
NX_HLE("nvnTextureBuilderGetStorageAlignment", GetStorageAlignment);
NX_HLE("nvnTextureBuilderGetStorageClass", GetStorageClass);
NX_HLE("nvnTextureBuilderGetRawStorageClass", GetStorageClass);

}  // namespace nx::nvn
