// The descriptor sets of a draw or dispatch (split from nvn_draw.cpp): the textures its bindings name, resolved once
// per draw (gather_textures), the sets built from the bound state (build_sets) and bound (bind_sets), and the draw's
// shared inputs. The replay's CPU shortcuts of docs/nvn/PERF-PLAN.md live here and in nvn_draw.cpp; NX_DRAW_SLOW
// turns them off (draw_slow, nvn_draw_state.h). Everything here runs under the GPU lock, one draw at a time.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>

#include "nvn_draw_state.h"
#include "nvn_ultrawide.h"

namespace nx::nvn::replay {

using namespace nx::vk;

DrawTextures g_textures;

bool draw_slow(uint32_t what) {
    static const uint32_t mask = [] {
        const char* e = std::getenv("NX_DRAW_SLOW");
        if (!e) return 0u;
        uint32_t m = 0;
        for (; *e; e++) {  // only letters of "mehsu": those; anything else (1): all
            const char* letters = "mehsu";
            const char* at = std::strchr(letters, *e);
            if (!at) return ~0u;
            m |= 1u << (at - letters);
        }
        return m ? m : ~0u;
    }();
    return (mask & what) != 0;
}

uint32_t handle_texture(uint64_t handle, uint32_t* sampler) {
    if (sampler) *sampler = uint32_t(handle >> 20) & 0xFFF;
    return uint32_t(handle & 0xFFFFF);
}

namespace {

int api_stage(ShaderStage s) { return s == ShaderStage::Fragment ? 1 : s == ShaderStage::Compute ? 5 : 0; }

// The texture and sampler a handle names in the bound pools, looked up (texture_for without its cache).
// `has_sampler`: the sampler pool had the slot (`sampler` is left alone otherwise).
void lookup_handle(uint64_t handle, uint64_t& texture, SamplerInfo& sampler, ViewInfo* view,
                   bool* has_sampler = nullptr) {
    uint32_t sid = 0;
    uint32_t tid = handle_texture(handle, &sid);
    texture = 0;
    if (view) *view = {};
    // The pools' maps are read under the objects lock, and at the replay's mark (nvn_incarnation.cpp): the game's
    // recording thread registers the next frame's slots meanwhile (98% of the registrations, DEBUG.md #56).
    auto* tp = get<DescriptorPool>(g_state.texture_pool);
    auto* sp = get<DescriptorPool>(g_state.sampler_pool);
    PoolEntry e;
    {
        std::shared_lock lk(objects_lock());
        // A slot empty at the mark was registered after the lists were recorded but before the submit: the current
        // entry (NVN reads descriptors when the GPU runs; DEBUG.md #64). NX_MARK_EMPTY_OLD=1: the empty entry.
        if (tp && (!pool_entry_at(g_state.texture_pool, tid, t_replay_mark, e) || (!e.has && !mark_empty_old()))) {
            e = {};
            if (auto it = tp->textures.find(tid); it != tp->textures.end()) e.has = true, e.texture = it->second;
            if (auto it = tp->snapshots.find(tid); it != tp->snapshots.end()) e.snapshot = it->second;
            if (auto it = tp->views.find(tid); it != tp->views.end()) e.has_view = true, e.view = it->second;
        }
        SamplerSlot ss;
        // A slot empty at the mark was registered after the lists were recorded but before the submit (NVN reads
        // descriptors when the GPU runs): the current entry is the one.
        if (sp && sampler_entry_at(g_state.sampler_pool, sid, t_replay_mark, ss) && ss.has) {
            sampler = ss.info;
            if (has_sampler) *has_sampler = true;
        } else if (sp) {
            if (auto it = sp->samplers.find(sid); it != sp->samplers.end()) {
                sampler = it->second;
                if (has_sampler) *has_sampler = true;
            }
        }
    }
    if (tp) {
        texture = e.texture;
        // The slot's texture gone or re-initialized as another kind: the copy made at registration (nvn_objects.cpp).
        // NX_SNAPSHOT_SHAPE=1 also uses the copy when only the memory or size changed (the pool's descriptor copy):
        // it broke the course's foreground flowers (dynamic-resolution targets re-initialized every frame are meant
        // to be followed) and did not light the Goombas (docs/nvn/DEBUG.md #45).
        static const bool kind_only = std::getenv("NX_SNAPSHOT_SHAPE") == nullptr;
        // Re-initialized over other memory: the struct now holds another texture, while the pool's descriptor still
        // names the registered memory. Wonder registers its 64x36 aerial-haze texture in a new slot every frame and
        // reuses the struct for a dynamic-resolution target of the same format before the replay: 6.5% of course
        // frames sampled that target instead, and the background lost its haze for a frame (DEBUG-2 #92). A target
        // re-initialized in place (same memory, new size) is still followed (#45). NX_SNAPSHOT_MEMORY=0: as before.
        static const bool memory_rule = [] {
            const char* e = std::getenv("NX_SNAPSHOT_MEMORY");
            return !(e && e[0] == '0');
        }();
        if (texture && e.snapshot) {
            Texture* now = get<Texture>(texture);
            Texture* then = get<Texture>(e.snapshot);
            bool moved = now && then && !kind_only &&
                         (now->memory != then->memory || now->width != then->width || now->height != then->height ||
                          now->depth != then->depth || now->levels != then->levels);
            moved = moved || (now && then && memory_rule && now->memory != then->memory);
            if (then && (!now || moved || now->target != then->target || now->format != then->format)) texture = e.snapshot;
        }
        if (view && e.has_view) *view = e.view;
    }
}

}  // namespace

// NX_FRAME_SIG's watched draws: how a handle's texture slot resolves (the mark's entry against the current one).
std::string explain_texture_slot(uint64_t handle) {
    uint32_t sid = 0, tid = handle_texture(handle, &sid);
    auto* tp = get<DescriptorPool>(g_state.texture_pool);
    if (!tp) return "no pool";
    std::shared_lock lk(objects_lock());
    PoolEntry e;
    bool at_mark = pool_entry_at(g_state.texture_pool, tid, t_replay_mark, e);
    auto cur = tp->textures.find(tid);
    auto cs = tp->snapshots.find(tid);
    auto desc = [](uint64_t key) {
        auto o = objects().find(key);
        auto* t = o == objects().end() ? nullptr : dynamic_cast<Texture*>(o->second.get());
        char b[96];
        std::snprintf(b, sizeof b, "%llx(%ux%u f%x m%llx)", (unsigned long long)(key & 0xFFFFF), t ? t->width : 0,
                      t ? t->height : 0, t ? t->format : 0, (unsigned long long)(t ? t->memory : 0));
        return std::string(b);
    };
    char b[160];
    std::snprintf(b, sizeof b, "{id %x mark %llu now %llu: ", tid, (unsigned long long)t_replay_mark,
                  (unsigned long long)current_epoch());
    std::string s = b;
    if (at_mark) s += "at mark " + (e.has ? desc(e.texture) : std::string("empty")) + " snap " + desc(e.snapshot) + "; ";
    s += "current " + (cur != tp->textures.end() ? desc(cur->second) : std::string("none")) + " snap " +
         (cs != tp->snapshots.end() ? desc(cs->second) : std::string("none")) + "}";
    return s;
}

namespace {

// What a handle resolves to, once per submit (docs/nvn/PERF-PLAN.md step 4). The replay's mark (nvn_incarnation.cpp,
// DEBUG.md #55-#57) makes (texture pool, sampler pool, handle) -> (texture, its object, view) constant within a
// submit: every lookup answers as of the mark, and what the mark resolves to is freed only by drain_objects, between
// replays. Sampler slots have no such history; one registered again during a replay keeps its first value here. The
// image's state is not cached (sampled_ready and sampled_view run for every draw). Open addressing, no removal;
// emptied by bumping the generation.
struct HandleSlot {
    uint64_t generation = 0;  // g_handle_generation when filled
    uint64_t handle = 0, texture_pool = 0, sampler_pool = 0;  // the key (handle: its 32 bits)
    uint64_t texture = 0;       // as lookup_handle gives it
    Texture* object = nullptr;  // get<Texture>(texture)
    bool has_sampler = false;
    SamplerInfo sampler;
    ViewInfo view;
    VkSampler vk_sampler[16] = {};  // cached samplers by (shadow | depth_test<<1 | auto_mips<<2 | hw_lin<<3)
    VkImageView vk_view = VK_NULL_HANDLE;  // cached view for immutable uploaded textures (within this submit)
    VkImageLayout vk_view_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t vk_view_type = 0;  // uint32_t(view_type(shape)) + 1
};
constexpr uint32_t kHandleSlots = 8192;  // UE4 combat frames can exceed 1024 distinct handle pairs
HandleSlot g_handle_slots[kHandleSlots];
uint64_t g_handle_generation = 1, g_handle_mark = 0;
uint32_t g_handle_used = 0;
uint64_t g_handle_hits = 0, g_handle_misses = 0, g_sets_skipped = 0;

void handles_reset() { g_handle_generation++, g_handle_used = 0; }

// The slot of `handle` in the bound pools, filled on first use; null without a replay mark (NX_TEXTURE_RACE_OLD: a
// lookup then answers as of now) or with NX_DRAW_SLOW. Valid until the next call.
HandleSlot* handle_slot(uint64_t handle) {
    uint64_t mark = t_replay_mark;
    if (!mark || draw_slow(kSlowHandles)) return nullptr;
    if (mark != g_handle_mark || g_handle_used > kHandleSlots / 2) handles_reset(), g_handle_mark = mark;
    handle &= 0xFFFFFFFFull;  // 20 bits of texture id, 12 of sampler id
    uint64_t tp = g_state.texture_pool, sp = g_state.sampler_pool;
    uint64_t h = (handle + 1) * 0x9E3779B97F4A7C15ull ^ tp * 0xC2B2AE3D27D4EB4Full ^ sp * 0x165667B19E3779F9ull;
    for (uint32_t k = uint32_t(h >> 40);; k++) {
        HandleSlot& s = g_handle_slots[k & (kHandleSlots - 1)];
        if (s.generation == g_handle_generation) {
            if (s.handle != handle || s.texture_pool != tp || s.sampler_pool != sp) continue;
            g_handle_hits++;
            return &s;
        }
        s = HandleSlot{};
        s.generation = g_handle_generation, s.handle = handle, s.texture_pool = tp, s.sampler_pool = sp;
        lookup_handle(handle, s.texture, s.sampler, &s.view, &s.has_sampler);
        s.object = s.texture ? get<Texture>(s.texture) : nullptr;
        g_handle_used++, g_handle_misses++;
        return &s;
    }
}

// Host data every draw binds (the support buffer, c[0]) is the same for most draws of a submit, and was built and
// copied for each stage of each draw (~11 KB per draw). DEBUG.md #30's rule stands: dedup shares bytes by address, so
// only bytes that do not change during the submit may go through it, and the stack copies these were built in did.
// Here each distinct content gets a block of its own for the submit, found by what it is made from, and dedup keeps
// one upload of it. The blocks are reused from sets_begin_submit on, where dedup starts over too.
struct SupportBlock {
    float width = 0, height = 0, tscale = 1.0f;
    uint64_t scaled_tex_mask = 0;
    int32_t frag_tex_count = 0;
    SupportBuffer sb;
};
struct ConstantsBlock {
    int hw = 0;         // the key: the Maxwell stage (vertex 0, fragment 4) and the stage's storage bindings,
    Range storage[16];  // all driver_constants reads outside compute
    std::array<uint8_t, 0x1000> bytes;
};
constexpr size_t kBlocks = 64;  // more distinct ones in a submit: copied per draw, as before
std::vector<std::unique_ptr<SupportBlock>> g_support;
std::vector<std::unique_ptr<ConstantsBlock>> g_constants;
size_t g_support_used = 0, g_constants_used = 0;

void fill_support_buffer(SupportBuffer& sb, float width, float height, float tscale, uint64_t scaled_tex_mask,
                         int32_t frag_tex_count) {
    sb = support_buffer_defaults();
    const float sw = width * tscale, sh = height * tscale;
    support_buffer_set_viewport(sb, sw, sh);
    if (tscale < 0.999f) {
        sb.viewport_inverse[0] = width != 0 ? 2.0f / width : 0.0f;
        sb.viewport_inverse[1] = height != 0 ? 2.0f / height : 0.0f;
        sb.render_scale[0][0] = tscale;
    }
    if (scaled_tex_mask) {
        const float rs = res_scale_on() ? res_scale_factor() : bloom_scale_factor();
        sb.frag_scale_count[0] = frag_tex_count;
        for (uint64_t m = scaled_tex_mask; m; m &= m - 1) {
            uint32_t idx = uint32_t(__builtin_ctzll(m));
            sb.render_scale[1 + idx][0] = rs;
        }
    }
}

const SupportBuffer* support_block(float width, float height, float tscale, uint64_t scaled_tex_mask,
                                   int32_t frag_tex_count) {
    for (size_t k = 0; k < g_support_used; k++) {
        const SupportBlock& s = *g_support[k];
        if (std::memcmp(&s.width, &width, 4) == 0 && std::memcmp(&s.height, &height, 4) == 0 &&
            std::memcmp(&s.tscale, &tscale, 4) == 0 && s.scaled_tex_mask == scaled_tex_mask &&
            s.frag_tex_count == frag_tex_count)
            return &s.sb;
    }
    if (g_support_used == kBlocks) return nullptr;
    if (g_support_used == g_support.size()) g_support.push_back(std::make_unique<SupportBlock>());
    SupportBlock& b = *g_support[g_support_used++];
    b.width = width, b.height = height, b.tscale = tscale;
    b.scaled_tex_mask = scaled_tex_mask, b.frag_tex_count = frag_tex_count;
    fill_support_buffer(b.sb, width, height, tscale, scaled_tex_mask, frag_tex_count);
    return &b.sb;
}

const uint8_t* constants_block(ShaderStage stage, int st) {
    if (stage == ShaderStage::Compute) return nullptr;  // its table also lists the uniform blocks; a few per frame
    int hw = stage == ShaderStage::Fragment ? 4 : 0;
    const Range* key = g_state.storage[st];
    for (size_t k = 0; k < g_constants_used; k++)
        if (g_constants[k]->hw == hw && std::memcmp(g_constants[k]->storage, key, sizeof g_constants[k]->storage) == 0)
            return g_constants[k]->bytes.data();
    if (g_constants_used == kBlocks) return nullptr;
    if (g_constants_used == g_constants.size()) g_constants.push_back(std::make_unique<ConstantsBlock>());
    ConstantsBlock& b = *g_constants[g_constants_used++];
    b.hw = hw;
    std::memcpy(b.storage, key, sizeof b.storage);
    b.bytes = driver_constants(stage, st);
    return b.bytes.data();
}

// The buffer a descriptor points to: `bytes` copied into the upload buffer (at least 16 bytes, zero padded).
// Storage buffers written by compute shaders go back to guest memory after the submit (the GPU's writes are what the
// game and later work read; WriteBack in nvn_vk.h). One copy per written range, shared by the later work of the
// submit (nvn_written.cpp); g_write_backs: NX_COMPUTE_SEPARATE=1, a copy per binding.
std::vector<WriteBack> g_write_backs;
bool all_write_backs() {  // NX_WRITE_BACK_ALL=1: every compute storage binding, written or not (bisecting)
    static const bool on = std::getenv("NX_WRITE_BACK_ALL") != nullptr;
    return on;
}

// Zero padding after bound data (4 KB for uniform blocks, 64 KB for dynamically indexed ones and storage buffers) exists
// because Metal does not bound-check. Where the GPU has robustBufferAccess (Vulkan on Intel, NVIDIA, Adreno: every
// device but MoltenVK) a read past a binding's range returns 0 by itself, so the padding is pure CPU cost (a memset
// and a copy of up to 64 KB per unique block: ~6 MB per frame in gameplay on the Intel iGPU, 30% of the replay thread).
// NX_PAD_BUFFERS=1 brings the padding back (bisecting); Apple always pads.
uint64_t pad_min(uint64_t want) {
    static const bool pad = [] {
#if defined(__APPLE__)
        return true;
#else
        return std::getenv("NX_PAD_BUFFERS") != nullptr || !vk_features().robustBufferAccess;
#endif
    }();
    return pad ? want : 16;
}

// guest: the bytes are guest memory (a copy is shared by later draws of the submit); host scratch data (the support
// buffer, c[0]: on the stack, at the same address for every draw) is copied every time (docs/nvn/DEBUG.md #30).
VkDescriptorBufferInfo buffer_of(VkCommandBuffer cb, const void* bytes, uint64_t size, uint64_t min_size = 16,
                                 bool write_back = false, bool guest = true) {
    uint64_t n = std::max<uint64_t>((size + 15) & ~15ull, min_size);
    const auto* p = static_cast<const uint8_t*>(bytes);
    if (!write_back && guest) {
        g_upload_kind = kUploadBlock;
        Upload u = read_upload(cb, p, size, n, 256);
        g_upload_kind = kUploadOther;
        return {u.buffer, u.offset, n};
    }
    if (write_back && p && size && !written_separate()) {
        Upload u = written_bind(cb, p, size, n);
        return {u.buffer, u.offset, n};
    }
    Upload u = upload_alloc(n, 256);
    std::memset(u.ptr, 0, n);
    if (bytes && size) std::memcpy(u.ptr, bytes, size);
    // Only what a compute shader may have written goes back. Host scratch data came here too and was "written back"
    // after the submit to the stack address it had been built at (the support buffer and c[0] of every stage of every
    // draw, into a dead frame; with NX_ASYNC_GPU from whichever thread retired the submit). NX_DRAW_SLOW keeps that.
    if (bytes && size && (write_back || draw_slow(kSlowUploads)))
        g_write_backs.push_back({u.ptr, const_cast<uint8_t*>(static_cast<const uint8_t*>(bytes)), size});
    return {u.buffer, u.offset, n};
}

// ---- texel buffers (UniformTexelBuffer / StorageTexelBuffer) -----------------------------------------------------

uint64_t max_texel_elements() {
    static const uint64_t m = [] {
        VkPhysicalDeviceProperties props{};
        p_vkGetPhysicalDeviceProperties(vk_physical(), &props);
        return std::max<uint64_t>(props.limits.maxTexelBufferElements, 65536);
    }();
    return m;
}

bool texel_format_supported(VkFormat fmt, bool storage) {
    if (fmt == VK_FORMAT_UNDEFINED) return false;
    const uint32_t fi = uint32_t(fmt);
    const int si = storage ? 1 : 0;
    static int8_t fast[512][2] = {};  // 0 unknown, 1 no, 2 yes
    if (fi < 512 && fast[fi][si]) return fast[fi][si] == 2;
    static std::map<std::pair<VkFormat, bool>, bool> cache;
    if (fi >= 512) {
        if (auto it = cache.find({fmt, storage}); it != cache.end()) return it->second;
    }
    VkFormatProperties fp{};
    p_vkGetPhysicalDeviceFormatProperties(vk_physical(), fmt, &fp);
    VkFormatFeatureFlags need = storage ? VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT
                                        : VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT;
    bool ok = (fp.bufferFeatures & need) != 0;
    if (fi < 512) fast[fi][si] = ok ? 2 : 1;
    else cache[{fmt, storage}] = ok;
    return ok;
}

VkFormat texel_fallback_format(ScalarType component) {
    switch (component) {
        case ScalarType::Uint: return VK_FORMAT_R32_UINT;
        case ScalarType::Sint: return VK_FORMAT_R32_SINT;
        default: return VK_FORMAT_R32_SFLOAT;
    }
}

VkFormat resolve_texel_format(const Texture* t, const ViewInfo* view, const ImageShape& shape, bool storage) {
    uint32_t nvn_fmt = (view && view->format) ? view->format : (t ? t->format : 0);
    VkFormat fmt = nvn_fmt ? vk_format(nvn_fmt) : VK_FORMAT_UNDEFINED;
    if (texel_format_supported(fmt, storage)) return fmt;
    VkFormat fb = texel_fallback_format(shape.component);
    if (nvn_fmt) {
        static std::set<std::pair<uint32_t, bool>> logged;
        if (logged.insert({nvn_fmt, storage}).second)
            log("nvn/vk: texel buffer format %#x (Vulkan %d, storage %d) unsupported, using %d", nvn_fmt, int(fmt),
                int(storage), int(fb));
    }
    return fb;
}

bool texel_buffer_range(const Texture* t, const ViewInfo* view, const ImageShape& shape, bool storage,
                        const uint8_t*& p, uint64_t& size, VkFormat& fmt, uint32_t& bpp) {
    fmt = resolve_texel_format(t, view, shape, storage);
    bpp = vk_block_bytes(fmt);
    if (!bpp) bpp = 4;
    if (!t || !t->memory) return false;
    p = reinterpret_cast<const uint8_t*>(t->memory);
    uint64_t max_bytes = max_texel_elements() * bpp;
    size = t->storage_size ? t->storage_size : uint64_t(std::max(1u, t->width)) * bpp;
    if (t->pool_avail)
        size = std::min(size, t->pool_avail);
    else if (auto* pool = get<MemoryPool>(t->pool); pool && t->offset < pool->size)
        size = std::min(size, pool->size - t->offset);
    size = std::min<uint64_t>({size, 64ull << 20, max_bytes});
    return size > 0;
}

VkBufferView dummy_texel_buffer_view(VkFormat fmt) {
    static VkBuffer g_dummy_buf = VK_NULL_HANDLE;
    static VkDeviceMemory g_dummy_mem = VK_NULL_HANDLE;
    static std::map<VkFormat, VkBufferView> g_dummy_views;
    if (auto it = g_dummy_views.find(fmt); it != g_dummy_views.end()) return it->second;
    VkDevice d = vk_device();
    if (!g_dummy_buf) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = 4096;
        bi.usage = kUploadUsage;
        if (p_vkCreateBuffer(d, &bi, nullptr, &g_dummy_buf) == VK_SUCCESS) {
            VkMemoryRequirements req{};
            p_vkGetBufferMemoryRequirements(d, g_dummy_buf, &req);
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            ai.allocationSize = req.size;
            ai.memoryTypeIndex =
                memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            void* p = nullptr;
            if (p_vkAllocateMemory(d, &ai, nullptr, &g_dummy_mem) == VK_SUCCESS &&
                p_vkBindBufferMemory(d, g_dummy_buf, g_dummy_mem, 0) == VK_SUCCESS &&
                p_vkMapMemory(d, g_dummy_mem, 0, VK_WHOLE_SIZE, 0, &p) == VK_SUCCESS) {
                std::memset(p, 0, 4096);
                p_vkUnmapMemory(d, g_dummy_mem);
            }
        }
    }
    VkBufferViewCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};
    ci.buffer = g_dummy_buf;
    ci.format = fmt;
    ci.offset = 0;
    ci.range = 4096;
    VkBufferView v = VK_NULL_HANDLE;
    if (p_vkCreateBufferView(d, &ci, nullptr, &v) != VK_SUCCESS) {
        log("nvn/vk: dummy vkCreateBufferView failed for format %d", int(fmt));
    }
    g_dummy_views[fmt] = v;
    return v;
}

struct BufferViewKey {
    VkBuffer buffer;
    uint64_t offset;
    uint64_t range;
    VkFormat format;
    bool operator==(const BufferViewKey& o) const {
        return buffer == o.buffer && offset == o.offset && range == o.range && format == o.format;
    }
};
struct BufferViewKeyHash {
    size_t operator()(const BufferViewKey& k) const {
        uint64_t h = uint64_t(reinterpret_cast<uintptr_t>(k.buffer)) * 0x9E3779B97F4A7C15ull;
        h ^= (k.offset + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
        h ^= (k.range + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
        h ^= (uint64_t(k.format) + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
        return size_t(h);
    }
};
std::unordered_map<BufferViewKey, VkBufferView, BufferViewKeyHash> g_submit_buffer_views;
std::unordered_map<BufferViewKey, VkBufferView, BufferViewKeyHash> g_cached_buffer_views;  // persistent for cache blocks

VkBufferView texel_buffer_view(VkCommandBuffer cb, uint64_t texture, const ViewInfo* view, const ImageShape& shape,
                               bool storage, bool write_back, const Texture* tex_hint = nullptr) {
    const Texture* t = tex_hint ? tex_hint : (texture ? get<Texture>(texture) : nullptr);
    const uint8_t* p = nullptr;
    uint64_t size = 0;
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    uint32_t bpp = 4;
    if (!texel_buffer_range(t, view, shape, storage, p, size, fmt, bpp))
        return dummy_texel_buffer_view(fmt);
    VkDescriptorBufferInfo bi = buffer_of(cb, p, size, std::max<uint64_t>(64, bpp), write_back, true);
    uint64_t max_bytes = max_texel_elements() * bpp;
    uint64_t range = std::min(bi.range, max_bytes);
    range = (range / bpp) * bpp;
    if (!bi.buffer || range < bpp) return dummy_texel_buffer_view(fmt);
    BufferViewKey key{bi.buffer, bi.offset, range, fmt};
    const bool persistent = cache_owns_buffer(bi.buffer);
    auto& table = persistent ? g_cached_buffer_views : g_submit_buffer_views;
    if (auto it = table.find(key); it != table.end()) return it->second;
    VkBufferViewCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};
    ci.buffer = bi.buffer;
    ci.format = fmt;
    ci.offset = bi.offset;
    ci.range = range;
    VkBufferView v = VK_NULL_HANDLE;
    if (p_vkCreateBufferView(vk_device(), &ci, nullptr, &v) != VK_SUCCESS || !v) {
        static int errs = 0;
        if (errs++ < 16)
            log("nvn/vk: vkCreateBufferView failed (fmt %d off %llu range %llu)", int(fmt),
                (unsigned long long)bi.offset, (unsigned long long)range);
        return dummy_texel_buffer_view(fmt);
    }
    if (persistent) {
        if (g_cached_buffer_views.size() >= 4096) {
            for (auto& [k, old_v] : g_cached_buffer_views) defer_buffer_view(old_v);
            g_cached_buffer_views.clear();
        }
        g_cached_buffer_views[key] = v;
    } else {
        defer_buffer_view(v);
        g_submit_buffer_views[key] = v;
    }
    return v;
}

// The sets being built: scratch kept from draw to draw (three vectors, one of them ~130 KB, were allocated per draw).
struct SetWrite {  // one write of a set, as the set cache compares it
    uint32_t binding = 0, type = 0;
    uint64_t a = 0, b = 0, c = 0;  // buffer, offset, range; or view, sampler, layout
};
struct Descriptors {
    VkDescriptorSet sets[4] = {};
    std::vector<VkWriteDescriptorSet> writes;
    std::vector<uint8_t> set_index;  // the set of each write (its dstSet is filled when the set is known)
    uint16_t set_writes[4][128] = {};
    uint8_t set_n[4] = {};
    bool set_overflow = false;
    std::vector<VkDescriptorBufferInfo> buffers;
    std::vector<VkDescriptorImageInfo> images;
    std::vector<VkBufferView> buffer_views;
    std::vector<SetWrite> key;  // scratch for the set cache
    uint8_t written_sets = 0;          // bit k: at least one write targets set k
    uint64_t dynamic = 0;              // set 0 bindings given a dynamic offset (ProgramLayout::dynamic)
    uint32_t dynamic_offset[64] = {};  // their ring offsets, by binding
};
Descriptors g_sets;

// The set cache (docs/nvn/android-perf/PLAN.md R3): a set with the same layout and the same writes as one made earlier
// in this submit is that set. Every draw allocated and wrote up to four sets (~1,500 allocations and ~5,000 writes per
// course frame), most of it driver time on Adreno; texture sets repeat across the draws of a material, and buffer sets
// whenever dedup gave the same ring offsets. Sets come from the submit's pool and are reset with it, so entries live
// one submit (sets_begin_submit). The writes are compared in full, not by hash only. NX_SET_CACHE=0: off.
struct CachedSet {
    uint64_t generation = 0, hash = 0;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    uint32_t at = 0, n = 0;  // its writes in g_set_arena
    VkDescriptorSet set = VK_NULL_HANDLE;
};
constexpr uint32_t kSetSlots = 32768;
CachedSet g_set_cache[kSetSlots];
std::vector<SetWrite> g_set_arena;
uint64_t g_set_generation = 1, g_set_hits = 0, g_set_misses = 0;
uint32_t g_set_used = 0;

bool set_cache_on() {
    static const bool on = [] {
        const char* e = std::getenv("NX_SET_CACHE");
        return !(e && e[0] == '0') && !draw_slow(kSlowEmptySets);
    }();
    return on;
}

template <typename H>
uint64_t handle_bits(H h) {
    uint64_t v = 0;
    std::memcpy(&v, &h, sizeof h < sizeof v ? sizeof h : sizeof v);
    return v;
}

// d.sets from the cache or newly made, the writes of the cached ones dropped and the rest pointed at their new sets.
void resolve_sets(const ProgramLayout& layout) {
    Descriptors& d = g_sets;
    bool any_hit = false, any_miss = false;
    for (uint32_t k = 0; k < 4; k++) {
        d.sets[k] = VK_NULL_HANDLE;
        if (!(d.written_sets >> k & 1)) continue;
        d.key.clear();
        uint64_t h = handle_bits(layout.sets[k]) * 0x9E3779B97F4A7C15ull;
        auto push_write = [&](const VkWriteDescriptorSet& w) {
            SetWrite e;
            e.binding = w.dstBinding, e.type = uint32_t(w.descriptorType);
            if (w.pBufferInfo)
                e.a = handle_bits(w.pBufferInfo->buffer), e.b = w.pBufferInfo->offset, e.c = w.pBufferInfo->range;
            else if (w.pImageInfo)
                e.a = handle_bits(w.pImageInfo->imageView), e.b = handle_bits(w.pImageInfo->sampler),
                e.c = uint64_t(w.pImageInfo->imageLayout);
            else if (w.pTexelBufferView)
                e.a = handle_bits(*w.pTexelBufferView);
            h = (h ^ (uint64_t(e.binding) << 32 | e.type)) * 0x100000001B3ull, h ^= h >> 31;
            h = (h ^ e.a) * 0x100000001B3ull, h ^= h >> 31;
            h = (h ^ e.b) * 0x100000001B3ull, h ^= h >> 31;
            h = (h ^ e.c) * 0x100000001B3ull, h ^= h >> 31;
            d.key.push_back(e);
        };
        if (!d.set_overflow) {
            const uint32_t n = d.set_n[k];
            const uint16_t* idxs = d.set_writes[k];
            for (uint32_t j = 0; j < n; j++) push_write(d.writes[idxs[j]]);
        } else {
            for (size_t i = 0; i < d.writes.size(); i++)
                if (d.set_index[i] == k) push_write(d.writes[i]);
        }
        if (d.key.empty()) continue;
        CachedSet* slot = nullptr;
        for (uint32_t probe = uint32_t(h >> 32);; probe++) {
            CachedSet& c = g_set_cache[probe & (kSetSlots - 1)];
            if (c.generation != g_set_generation) {
                slot = &c;
                break;
            }
            if (c.hash == h && c.layout == layout.sets[k] && c.n == d.key.size() &&
                std::memcmp(&g_set_arena[c.at], d.key.data(), d.key.size() * sizeof(SetWrite)) == 0) {
                d.sets[k] = c.set, g_set_hits++, any_hit = true;
                break;
            }
        }
        if (d.sets[k]) continue;
        any_miss = true;
        d.sets[k] = descriptor_set(layout.sets[k]), g_set_misses++;
        if (!d.set_overflow) {
            const uint32_t n = d.set_n[k];
            const uint16_t* idxs = d.set_writes[k];
            for (uint32_t j = 0; j < n; j++) d.writes[idxs[j]].dstSet = d.sets[k];
        } else {
            for (size_t i = 0; i < d.writes.size(); i++)
                if (d.set_index[i] == k) d.writes[i].dstSet = d.sets[k];
        }
        if (!d.sets[k] || g_set_used >= kSetSlots / 2) continue;
        *slot = {g_set_generation, h, layout.sets[k], uint32_t(g_set_arena.size()), uint32_t(d.key.size()), d.sets[k]};
        g_set_arena.insert(g_set_arena.end(), d.key.begin(), d.key.end());
        g_set_used++;
    }
    if (!any_miss) {
        d.writes.clear();
        return;
    }
    if (!any_hit) return;
    size_t kept = 0;  // the writes of new sets only
    for (size_t i = 0; i < d.writes.size(); i++)
        if (d.writes[i].dstSet) d.writes[kept++] = d.writes[i];
    d.writes.resize(kept);
}

}  // namespace

std::vector<WriteBack>& separate_write_backs() { return g_write_backs; }

void texture_for(uint64_t handle, uint64_t& texture, SamplerInfo& sampler, ViewInfo* view) {
    HandleSlot* s = handle_slot(handle);
    if (!s) return lookup_handle(handle, texture, sampler, view);
    texture = s->texture;
    if (s->has_sampler) sampler = s->sampler;
    if (view) *view = s->view;
}

// Descriptor sets for a program's stages from the bound state: buffers (sets 0/1), textures (set 2, g_textures as
// gather_textures left them), storage images (set 3). Records uploads and layout changes, so it runs outside render
// passes when textures or images need them. A set is allocated when its first binding is written: the sets no stage
// declares anything in (usually two of the four) are neither allocated nor bound.
void build_sets(VkCommandBuffer cb, const std::vector<const ShaderInfo*>& shaders, const ProgramLayout& layout) {
    Descriptors& d = g_sets;
    if (draw_slow(kSlowScratch))
        d = Descriptors{};
    else
        d.writes.clear(), d.set_index.clear(), d.buffers.clear(), d.images.clear(), d.buffer_views.clear();
    d.dynamic = 0;
    d.written_sets = 0;
    d.set_n[0] = d.set_n[1] = d.set_n[2] = d.set_n[3] = 0;
    d.set_overflow = false;
    const bool every_set = draw_slow(kSlowEmptySets), shared = !draw_slow(kSlowUploads), cached = set_cache_on();
    for (int k = 0; k < 4; k++) d.sets[k] = every_set ? descriptor_set(layout.sets[k]) : VK_NULL_HANDLE;
    auto set_of = [&](uint32_t k) {  // with the set cache, made (or found) in bind_sets
        d.written_sets |= uint8_t(1u << k);
        const size_t wi = d.set_index.size();
        d.set_index.push_back(uint8_t(k));
        if (k < 4 && d.set_n[k] < 128 && wi < 65535)
            d.set_writes[k][d.set_n[k]++] = uint16_t(wi);
        else
            d.set_overflow = true;
        if (cached) return VkDescriptorSet(VK_NULL_HANDLE);
        if (!d.sets[k]) d.sets[k] = descriptor_set(layout.sets[k]);
        return d.sets[k];
    };
    auto& writes = d.writes;
    auto& buffers = d.buffers;
    auto& images = d.images;
    auto& buffer_views = d.buffer_views;
    buffers.reserve(1024), images.reserve(1024), buffer_views.reserve(1024), writes.reserve(2048);  // pointers into them are kept
    float vw = g_state.has_viewport ? float(g_state.viewport[2]) : 1280.0f;
    float vh = g_state.has_viewport ? float(g_state.viewport[3]) : 720.0f;
    if (g_uw_wide && g_state.has_viewport) {  // NX_ULTRAWIDE: the viewport the shaders see is the widened one
        int32_t x = g_state.viewport[0], w = g_state.viewport[2];
        uw_span(x, w, UINT32_MAX);
        vw = float(w);
    }
    SupportBuffer sb;  // built when a binding gets a copy of its own
    bool sb_built = false;
    float tscale = 1.0f;
    uint64_t scaled_tex_mask = 0;
    int32_t frag_tex_count = 0;
    if (any_res_scale_on()) {
        tscale = g_res_scale_target;
        const DrawTextures& dt = g_textures;
        uint32_t idx = 0;
        for (size_t k = 0; k < dt.bindings.size() && idx < 64; k++) {
            if (dt.bindings[k].first->stage != ShaderStage::Fragment) continue;
            if (k < dt.resolved.size() && dt.resolved[k].img && dt.resolved[k].img->res_scale < 0.999f)
                scaled_tex_mask |= 1ull << idx;
            idx++;
        }
        frag_tex_count = int32_t(idx);
        for (size_t k = 0; k < dt.bindings.size() && idx < 64; k++) {
            if (dt.bindings[k].first->stage == ShaderStage::Fragment) continue;
            if (k < dt.resolved.size() && dt.resolved[k].img && dt.resolved[k].img->res_scale < 0.999f)
                scaled_tex_mask |= 1ull << idx;
            idx++;
        }
    }
    auto support = [&]() -> VkDescriptorBufferInfo {
        const SupportBuffer* block = shared ? support_block(vw, vh, tscale, scaled_tex_mask, frag_tex_count) : nullptr;
        if (block) {
            Upload u = dedup_upload(reinterpret_cast<const uint8_t*>(block), sizeof sb, sizeof sb, 256);
            return {u.buffer, u.offset, sizeof sb};
        }
        if (!sb_built) {
            fill_support_buffer(sb, vw, vh, tscale, scaled_tex_mask, frag_tex_count);
            sb_built = true;
        }
        return buffer_of(cb, &sb, sizeof sb, 16, false, false);
    };
    // A storage binding's bytes, and whether this compute stage writes them.
    auto storage = [](const ShaderInfo* s, const DescriptorBinding& b, int st, const uint8_t*& p, uint64_t& size) {
        const Range& r = b.nvn.index >= 0 && b.nvn.index < 16 ? g_state.storage[st][b.nvn.index] : Range{};
        p = r.address ? guest_bytes(r.address) : nullptr;
        size = p ? std::min<uint64_t>(r.size, 16ull << 20) : 0;
        return s->stage == ShaderStage::Compute &&
               (all_write_backs() || (b.binding < 64 && written_storage_bindings(s) >> b.binding & 1));
    };
    auto image_handle = [](const DescriptorBinding& b, int st) -> uint64_t {
        if (b.nvn.source == NvnSource::ImageBinding && b.nvn.index >= 0 && b.nvn.index < 16)
            return g_state.images[st][b.nvn.index];
        if (b.nvn.source == NvnSource::HandleInUniform && b.nvn.bank >= 3 && b.nvn.bank - 3 < 18) {
            const Range& r = g_state.uniforms[st][b.nvn.bank - 3];
            const uint8_t* p = r.address ? guest_bytes(r.address) : nullptr;
            if (p && b.nvn.word >= 0 && uint64_t(b.nvn.word) * 4 + 4 <= r.size)
                return *reinterpret_cast<const uint32_t*>(p + b.nvn.word * 4);
        }
        return 0;
    };
    // The written ranges first (nvn_written.cpp): two bindings of one dispatch that meet get one copy, and bindings
    // that read what the dispatch writes see it, as on the GPU. Only compute stages write ranges here.
    for (const ShaderInfo* s : shaders) {
        s->ensure_slices();
        if (s->stage != ShaderStage::Compute || written_separate()) continue;
        int st = api_stage(s->stage);
        if (s->has_storage_buf) {
            for (const DescriptorBinding* bp : s->set01_binds) {
                const DescriptorBinding& b = *bp;
                const uint8_t* p;
                uint64_t size;
                if (b.nvn.source == NvnSource::StorageBuffer && storage(s, b, st, p, size) && p && size)
                    written_bind(cb, p, size, std::max<uint64_t>((size + 15) & ~15ull, 0x10000));
            }
        }
        if (s->set_mask & 8) {
            for (const DescriptorBinding* bp : s->set3_binds) {
                const DescriptorBinding& b = *bp;
                if (b.type == DescriptorType::StorageTexelBuffer &&
                    (all_write_backs() || (b.binding < 64 && (written_image_bindings(s) >> b.binding & 1)))) {
                    uint64_t h = image_handle(b, st);
                    uint64_t tex = 0;
                    SamplerInfo si;
                    ViewInfo view;
                    if (h) texture_for(h & 0xFFFFF, tex, si, &view);
                    const Texture* tex_obj = tex ? get<Texture>(tex) : nullptr;
                    const uint8_t* tp = nullptr;
                    uint64_t tsize = 0;
                    VkFormat fmt = VK_FORMAT_UNDEFINED;
                    uint32_t bpp = 4;
                    if (texel_buffer_range(tex_obj, tex ? &view : nullptr, b.image, true, tp, tsize, fmt, bpp))
                        written_bind(cb, tp, tsize, std::max<uint64_t>((tsize + 15) & ~15ull, std::max<uint64_t>(64, bpp)));
                }
            }
        }
    }
    for (const ShaderInfo* s : shaders) {
        if (!(s->set_mask & 3)) continue;
        int st = api_stage(s->stage);
        for (const DescriptorBinding* bp : s->set01_binds) {
            const DescriptorBinding& b = *bp;
            VkDescriptorBufferInfo info{};
            switch (b.nvn.source) {
                case NvnSource::SupportBuffer: info = support(); break;
                case NvnSource::ConstantData: info = buffer_of(cb, s->constants.data(), s->constants.size()); break;
                case NvnSource::UniformBlock:
                case NvnSource::UniformAsStorage: {
                    const Range& r = b.nvn.index >= 0 && b.nvn.index < 18 ? g_state.uniforms[st][b.nvn.index] : Range{};
                    const uint8_t* p = r.address ? guest_bytes(r.address) : nullptr;
                    // Reads past the bound size return 0 on Maxwell and garbage on Metal (a UI shader read c3[10]
                    // of a 0x90-byte block and wrote Inf): the bound data goes in a zero-padded 4 KB at least.
                    // Banks the shader indexes with a computed value (clamped to 64 KB, nvn_spirv_patch.cpp): all
                    // 64 KB, so every read past the data returns 0 as on Maxwell.
                    if (static const bool tr8 = std::getenv("NX_TRACE_C8") != nullptr; tr8 && s->stage == ShaderStage::Fragment && b.nvn.index == 5 && p) {
                        static int shown = 0;
                        if (shown++ % 5000 == 0) {  // tile light counts of the uber shaders' c8: word at 8196 + tile * 256
                            const uint32_t* w = reinterpret_cast<const uint32_t*>(p);
                            std::string line;
                            uint32_t nonzero = 0;
                            for (uint32_t t = 0; t < 144 && (8196 + t * 256 + 4) <= r.size; t++) {
                                uint32_t c = w[(8196 + t * 256) / 4];
                                nonzero += c != 0;
                                if (t < 24) line += " " + std::to_string(c);
                            }
                            uint64_t nz = 0, first = UINT64_MAX;
                            for (uint64_t k = 0; k < r.size / 4; k++)
                                if (w[k]) nz++, first = std::min<uint64_t>(first, k);
                            log("c8 @%llx: fs %s size %llu overlaps_written %d tiles with lights %u; nonzero words %llu first at %lld; counts:%s",
                                (unsigned long long)r.address, s->hash.c_str(), (unsigned long long)r.size, int(written_overlaps(p, r.size)), nonzero,
                                (unsigned long long)nz, (long long)first, line.c_str());
                        }
                    }
                    bool indexed = b.set == 0 && b.binding < 64 && (dynamic_uniform_bindings(s) >> b.binding & 1);
                    const UboPack pack = (b.set == 0 && b.binding < 64) ? uniform_pack(s, b.binding) : UboPack{};
                    if (p && pack.len0 && !written_overlaps(p, r.size)) {
                        const uint64_t total = uint64_t(pack.len0) + uint64_t(pack.len1);
                        const uint64_t padded = std::max<uint64_t>((total + 15ull) & ~15ull, pad_min(indexed ? 0x10000 : 0x1000));
                        Upload u = upload_alloc(padded, 256);
                        const uint64_t c0 = r.size > pack.off0 ? std::min<uint64_t>(pack.len0, r.size - pack.off0) : 0;
                        if (c0) std::memcpy(u.ptr, p + pack.off0, c0);
                        if (c0 < pack.len0) std::memset(u.ptr + c0, 0, pack.len0 - c0);
                        if (pack.len1) {
                            const uint64_t c1 = r.size > pack.off1 ? std::min<uint64_t>(pack.len1, r.size - pack.off1) : 0;
                            if (c1) std::memcpy(u.ptr + pack.len0, p + pack.off1, c1);
                            if (c1 < pack.len1) std::memset(u.ptr + pack.len0 + c1, 0, pack.len1 - c1);
                        }
                        if (padded > total) std::memset(u.ptr + total, 0, padded - total);
                        info = {u.buffer, u.offset, padded};
                    } else {
                        uint64_t ubo_off = (b.set == 0 && b.binding < 64) ? uint64_t(uniform_min_bytes(s, b.binding)) : 0ull;
                        uint64_t ubo_cap = (b.set == 0 && b.binding < 64) ? uint64_t(uniform_max_bytes(s, b.binding)) : 0x10000ull;
                        if (p && ubo_off > 0) {
                            uint64_t end = std::min<uint64_t>(r.size, ubo_cap);
                            if (end > ubo_off)
                                info = buffer_of(cb, p + ubo_off, end - ubo_off, pad_min(indexed ? 0x10000 : 0x1000));
                            else
                                info = buffer_of(cb, nullptr, 0, pad_min(indexed ? 0x10000 : 0x1000));
                        } else {
                            info = buffer_of(cb, p, p ? std::min<uint64_t>(r.size, ubo_cap) : 0, pad_min(indexed ? 0x10000 : 0x1000));
                        }
                    }
                    break;
                }
                case NvnSource::StorageBuffer: {
                    const uint8_t* p;
                    uint64_t size;
                    bool written = storage(s, b, st, p, size);
                    bool graphics_writes =
                        s->stage != ShaderStage::Compute &&
                        (all_write_backs() || (b.binding < 64 && written_storage_bindings(s) >> b.binding & 1));
                    if (!written && graphics_writes && written_overlaps(p, size)) written_count_bind();
                    // At least 64 KB: Metal does not bound-check, and a shader writing past a small or missing
                    // buffer overwrote the next data in the upload buffer (garbage everywhere after a compute).
                    info = buffer_of(cb, p, size, written ? 0x10000 : pad_min(0x10000), written);
                    break;
                }
                case NvnSource::DriverConstants: {
                    if (const uint8_t* block = shared ? constants_block(s->stage, st) : nullptr) {
                        Upload u = dedup_upload(block, 0x1000, 0x1000, 256);
                        info = {u.buffer, u.offset, 0x1000};
                        break;
                    }
                    auto c0 = driver_constants(s->stage, st);
                    info = buffer_of(cb, c0.data(), c0.size(), 16, false, false);
                    break;
                }
                default: info = buffer_of(cb, nullptr, 0x1000, 16, false, false); break;
            }
            VkDescriptorType type = VkDescriptorType(b.type);
            if (b.set == 0 && b.binding < 64 && layout.dynamic >> b.binding & 1) {  // the offset goes with the bind
                d.dynamic |= 1ull << b.binding, d.dynamic_offset[b.binding] = uint32_t(info.offset);
                info.offset = 0, type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            }
            buffers.push_back(info);
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set_of(b.set);
            w.dstBinding = b.binding;
            w.descriptorCount = 1;
            w.descriptorType = type;
            w.pBufferInfo = &buffers.back();
            writes.push_back(w);
        }
    }
    const DrawTextures& t = g_textures;
    static const ResolvedTexture kEmptyResolved{};
    for (size_t k = 0; k < t.bindings.size(); k++) {
        auto [s, b] = t.bindings[k];
        const ResolvedTexture& r = k < t.resolved.size() ? t.resolved[k] : kEmptyResolved;
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set_of(2);
        w.dstBinding = b->binding;
        w.descriptorCount = 1;
        w.descriptorType = VkDescriptorType(b->type);
        if (b->type == DescriptorType::UniformTexelBuffer) {
            buffer_views.push_back(
                texel_buffer_view(cb, r.texture, r.texture ? &r.view : nullptr, b->image, false, false, r.tex_obj));
            w.pTexelBufferView = &buffer_views.back();
        } else {
            VkDescriptorImageInfo ii{};
            ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            if (r.ready && r.img && r.tex_obj) {
                HandleSlot* hs = static_cast<HandleSlot*>(r.handle_slot);
                const uint32_t vt_key = uint32_t(view_type(b->image)) + 1;
                if (hs && hs->vk_view && hs->vk_view_type == vt_key && !r.img->rendered && r.img->uploaded) {
                    ii.imageView = hs->vk_view;
                    ii.imageLayout = hs->vk_view_layout;
                } else {
                    ii.imageView = sampled_view_ready(cb, *r.tex_obj, *r.img, b->image, &r.view, &ii.imageLayout);
                    if (hs && !r.img->rendered && r.img->uploaded && ii.imageView) {
                        hs->vk_view = ii.imageView;
                        hs->vk_view_layout = ii.imageLayout;
                        hs->vk_view_type = vt_key;
                    }
                }
            } else {
                ii.imageView = r.texture ? sampled_view(cb, r.texture, b->image, &r.view, &ii.imageLayout)
                                         : dummy_view(cb, b->image);
            }
            const bool hw_lin = fs_uses_hw_bilinear(s) && r.sampler.min_filter == 0 && r.sampler.mag_filter == 0;
            const bool use_automip = r.img && r.img->auto_mips && (hw_lin || r.sampler.min_filter == 1 || r.sampler.min_filter >= 3);
            if (use_automip || hw_lin) {
                HandleSlot* hs = static_cast<HandleSlot*>(r.handle_slot);
                const uint32_t skey = (b->image.depth ? 1u : 0u) | (g_state.depth.depth_test ? 2u : 0u) |
                                      (use_automip ? 4u : 0u) | (hw_lin ? 8u : 0u);
                VkSampler cached_s = hs ? hs->vk_sampler[skey] : VK_NULL_HANDLE;
                if (cached_s) {
                    ii.sampler = cached_s;
                } else {
                    SamplerInfo ms = r.sampler;
                    if (use_automip) {
                        static const float bc_bias = [] {
                            const char* e = std::getenv("NX_BC_LOD_BIAS");
                            return e ? std::clamp(float(std::atof(e)), -2.0f, 3.0f) : 0.0f;
                        }();
                        ms.min_filter = 3;  // LINEAR_MIPMAP_NEAREST: 1 mip tap (2x faster TMU than trilinear on Adreno 610)
                        if (hw_lin) ms.mag_filter = 1;
                        ms.lod_min = 0.0f;
                        ms.lod_max = 16.0f;
                        ms.lod_bias += bc_bias;
                        ms.max_anisotropy = 1.0f;  // never burn 4x-16x aniso taps on 2D parallax layers
                    } else {
                        ms.min_filter = 1;
                        ms.mag_filter = 1;
                    }
                    ii.sampler = sampler_for(ms, b->image.depth, g_state.depth.depth_test);
                    if (hs) hs->vk_sampler[skey] = ii.sampler;
                }
            } else {
                ii.sampler = r.vk_sampler ? r.vk_sampler : sampler_for(r.sampler, b->image.depth, g_state.depth.depth_test);
            }
            images.push_back(ii);
            w.pImageInfo = &images.back();
        }
        writes.push_back(w);
    }
    for (const ShaderInfo* s : shaders) {
        if (!(s->set_mask & 8)) continue;
        int st = api_stage(s->stage);
        for (const DescriptorBinding* bp : s->set3_binds) {
            const DescriptorBinding& b = *bp;
            uint64_t handle = image_handle(b, st);
            uint64_t texture = 0;
            SamplerInfo si;
            ViewInfo view;
            if (handle) texture_for(handle & 0xFFFFF, texture, si, &view);
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set_of(3);
            w.dstBinding = b.binding;
            w.descriptorCount = 1;
            w.descriptorType = VkDescriptorType(b.type);
            if (b.type == DescriptorType::StorageTexelBuffer) {
                bool wb = s->stage == ShaderStage::Compute &&
                          (all_write_backs() || (b.binding < 64 && (written_image_bindings(s) >> b.binding & 1)));
                buffer_views.push_back(texel_buffer_view(cb, texture, texture ? &view : nullptr, b.image, true, wb));
                w.pTexelBufferView = &buffer_views.back();
            } else {
                VkDescriptorImageInfo ii{};
                ii.imageView = storage_view(cb, texture, b.image, texture ? &view : nullptr);
                ii.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
                images.push_back(ii);
                w.pImageInfo = &images.back();
            }
            writes.push_back(w);
        }
    }
}

// A set with no binding in the layout is statically used by no shader, so nothing need be bound there: the runs of
// sets build_sets allocated are bound, in ascending order (each bind leaves the lower sets, bound with this same
// layout, undisturbed).
void bind_sets(VkCommandBuffer cb, VkPipelineBindPoint point, const ProgramLayout& layout, bool rebind) {
    Descriptors& d = g_sets;
    if (!rebind) {
        if (set_cache_on()) resolve_sets(layout);
        if (!d.writes.empty()) p_vkUpdateDescriptorSets(vk_device(), uint32_t(d.writes.size()), d.writes.data(), 0, nullptr);
    }
    // Set 0's dynamic offsets, in binding order (every dynamic binding of the layout; one no stage wrote: 0).
    uint32_t offsets[64];
    uint32_t noff = 0;
    for (uint64_t m = layout.dynamic; m; m &= m - 1) {
        uint32_t b = uint32_t(__builtin_ctzll(m));
        offsets[noff++] = d.dynamic >> b & 1 ? d.dynamic_offset[b] : 0;
    }
    if (draw_slow(kSlowEmptySets)) {
        p_vkCmdBindDescriptorSets(cb, point, layout.layout, 0, 4, d.sets, noff, offsets);
        return;
    }
    for (uint32_t k = 0; k < 4;) {
        if (!d.sets[k]) {
            k++, g_sets_skipped++;
            continue;
        }
        uint32_t n = 1;
        while (k + n < 4 && d.sets[k + n]) n++;
        p_vkCmdBindDescriptorSets(cb, point, layout.layout, k, n, d.sets + k, k == 0 ? noff : 0, offsets);
        k += n;
    }
}

// Texture bindings of a program's stages and their handles, into g_textures. kNeedBreak: one needs a transfer or a
// layout change (so no render pass may be open while the sets are built); kSampledPending: one has a pending clear.
uint32_t gather_textures(const std::vector<const ShaderInfo*>& shaders) {
    DrawTextures& t = g_textures;
    if (draw_slow(kSlowScratch))
        t = DrawTextures{};
    else
        t.bindings.clear();
    uint32_t out = 0;
    for (const ShaderInfo* s : shaders) {
        s->ensure_slices();
        for (const DescriptorBinding* bp : s->set2_binds) t.bindings.push_back({s, bp});
        if (s->set_mask & 8) out |= kNeedBreak;  // storage images change layout
    }
    t.handles.resize(t.bindings.size());
    t.resolved.resize(t.bindings.size());
    const uint64_t submit_ns = submit_start_ns();
    const bool depth_test = g_state.depth.depth_test;
    for (size_t k = 0; k < t.bindings.size(); k++) {
        auto [s, b] = t.bindings[k];
        int st = api_stage(s->stage);
        uint64_t handle = 0;
        if (b->nvn.source == NvnSource::SamplerBinding && b->nvn.index >= 0 && b->nvn.index < 32) {
            handle = g_state.textures[st][b->nvn.index];
        } else if (b->nvn.source == NvnSource::HandleInUniform && b->nvn.bank >= 3 && b->nvn.bank - 3 < 18) {
            const Range& r = g_state.uniforms[st][b->nvn.bank - 3];
            const uint8_t* p = r.address ? guest_bytes(r.address) : nullptr;
            if (p && b->nvn.word >= 0 && uint64_t(b->nvn.word) * 4 + 4 <= r.size)
                handle = *reinterpret_cast<const uint32_t*>(p + b->nvn.word * 4);
        } else if (b->nvn.source == NvnSource::SeparateBinding) {
            uint64_t tex_h = 0, samp_h = 0;
            if (b->nvn.bank == 2 && b->nvn.index >= 0 && b->nvn.index < 128) {
                tex_h = g_state.separate_textures[st][b->nvn.index];
            } else if (b->nvn.bank == 2 && b->nvn.word >= 8 && b->nvn.word < 72 && (b->nvn.word - 8) % 2 == 0) {
                tex_h = g_state.textures[st][(b->nvn.word - 8) / 2];
            } else if (b->nvn.bank >= 3 && b->nvn.bank - 3 < 18) {
                const Range& r = g_state.uniforms[st][b->nvn.bank - 3];
                const uint8_t* p = r.address ? guest_bytes(r.address) : nullptr;
                if (p && b->nvn.word >= 0 && uint64_t(b->nvn.word) * 4 + 4 <= r.size)
                    tex_h = *reinterpret_cast<const uint32_t*>(p + b->nvn.word * 4);
            }
            if (b->nvn.handle_type == 1 || b->nvn.handle_type == 3) {
                if (b->nvn.sampler_bank == 2 && b->nvn.sampler_index >= 0 && b->nvn.sampler_index < 32) {
                    samp_h = g_state.separate_samplers[st][b->nvn.sampler_index];
                } else if (b->nvn.sampler_bank >= 3 && b->nvn.sampler_bank - 3 < 18) {
                    const Range& r = g_state.uniforms[st][b->nvn.sampler_bank - 3];
                    const uint8_t* p = r.address ? guest_bytes(r.address) : nullptr;
                    if (p && b->nvn.sampler_word >= 0 && uint64_t(b->nvn.sampler_word) * 4 + 4 <= r.size)
                        samp_h = *reinterpret_cast<const uint32_t*>(p + b->nvn.sampler_word * 4);
                }
            } else if (b->nvn.handle_type == 2 && b->nvn.sampler_word >= 0) {
                samp_h = (uint64_t(b->nvn.sampler_word) & 0xFFFull) << 20;
            }
            handle = (tex_h & 0xFFFFFull) | (samp_h & 0xFFF00000ull);
        }
        t.handles[k] = handle;
        ResolvedTexture& r = t.resolved[k];
        uint64_t texture = 0;
        Texture* tex_obj = nullptr;
        HandleSlot* hslot = nullptr;
        // A pool entry naming a texture that no longer exists samples the dummy, like no texture: it ended the
        // render pass at every draw (~1.4M times in a run, docs/nvn/DEBUG.md #34).
        if (HandleSlot* slot = handle_slot(handle)) {
            hslot = slot;
            if (slot->object) {
                texture = slot->texture;
                tex_obj = slot->object;
                slot->object->last_sampled = submit_ns;
            }
            r.view = slot->view;
            if (b->type != DescriptorType::UniformTexelBuffer) {
                r.sampler = slot->sampler;
                // The same for every draw (a cache key built per binding otherwise, nvn_sampler.cpp). NX_LOD_BIAS
                // applies to the 3D draws only: those that test depth.
                VkSampler& vk = slot->vk_sampler[(b->image.depth ? 1 : 0) + (depth_test ? 2 : 0)];
                if (!vk) vk = sampler_for(slot->sampler, b->image.depth, depth_test);
                r.vk_sampler = vk;
            } else {
                r.vk_sampler = VK_NULL_HANDLE;
            }
        } else {
            r.sampler = {};
            r.view = {};
            r.vk_sampler = VK_NULL_HANDLE;
            lookup_handle(handle, texture, r.sampler, &r.view);
            if (Texture* sampled = texture ? get<Texture>(texture) : nullptr) {
                tex_obj = sampled;
                sampled->last_sampled = submit_ns;
            } else {
                texture = 0;
            }
        }
        r.texture = texture;
        r.tex_obj = tex_obj;
        r.handle_slot = hslot;
        r.img = nullptr;
        r.ready = false;
        if (b->type == DescriptorType::UniformTexelBuffer) continue;
        if (!texture) {
            if (!dummy_ready(b->image)) out |= kNeedBreak;
            continue;
        }
        bool ready = tex_obj ? sampled_ready_tex(*tex_obj) : sampled_ready(texture);
        if (!ready) out |= kNeedBreak;
        GpuImage* img = (tex_obj && tex_obj->image) ? tex_obj->image.get() : image_of(texture);
        r.img = img;
        r.ready = ready;
        // Sampling one of the open pass's targets (a depth buffer read back by the character lighting) needs what
        // was rendered stored first: a fresh pass. SetRenderTargets used to end every pass, which did this by chance
        // (docs/nvn/DEBUG.md #35). Only when a draw of this pass wrote it (pass_wrote, nvn_draw.cpp).
        if (pass_wrote(img)) out |= kNeedBreak;
        if (clears_pending_image(img)) out |= kNeedBreak | kSampledPending;
    }
    return out;
}

// The zero stream (vertex binding 15): one per submit instead of 64 bytes per draw. Host bytes that never change, so
// dedup may share them.
Upload zero_stream() {
    static const uint8_t zeros[64] = {};
    if (!draw_slow(kSlowUploads)) return dedup_upload(zeros, sizeof zeros, sizeof zeros, 16);
    Upload z = upload_alloc(64, 16);
    std::memset(z.ptr, 0, 64);
    return z;
}

// draw_inputs (nvn_written.cpp) with the indices shared: a mesh drawn in several passes of a submit (depth, shadows,
// colour) had its index buffer copied each time. Guest bytes, like the vertex streams, so dedup's rule holds; 8-bit
// indices are widened per draw as before.
bool draw_inputs_shared(VkCommandBuffer cb, const ShaderInfo* vs, bool indexed, const Cmd& c, DrawInputs& in) {
    if (!indexed || draw_slow(kSlowUploads) || vk_index_type(c.mask) == VK_INDEX_TYPE_UINT8_EXT)
        return draw_inputs(cb, vs, indexed, c, in);
    draw_inputs(cb, vs, false, c, in);  // the vertex streams
    const uint8_t* p = guest_bytes(c.a[0]);
    if (!p) return false;
    in.index_type = vk_index_type(c.mask);
    uint64_t bytes = uint64_t(uint32_t(c.i[0])) * index_size(c.mask);
    g_upload_kind = kUploadIndex;
    if (!written_read(cb, p, bytes, bytes, index_size(c.mask), in.index)) in.index = dedup_upload(p, bytes, bytes, 16);
    g_upload_kind = kUploadOther;
    return true;
}

uint64_t compute_max_written_bytes(const ShaderInfo* cs) {
    if (!cs || cs->stage != ShaderStage::Compute) return 0;
    const int st = api_stage(cs->stage);
    const uint64_t sb_mask = written_storage_bindings(cs);
    const uint64_t img_mask = written_image_bindings(cs);
    uint64_t max_bytes = 0;
    for (const DescriptorBinding& b : cs->refl.bindings) {
        if (b.set < 2 && b.nvn.source == NvnSource::StorageBuffer &&
            (all_write_backs() || (b.binding < 64 && (sb_mask >> b.binding & 1)))) {
            const Range& r = b.nvn.index >= 0 && b.nvn.index < 16 ? g_state.storage[st][b.nvn.index] : Range{};
            if (r.address && guest_bytes(r.address))
                max_bytes = std::max(max_bytes, std::min<uint64_t>(r.size, 16ull << 20));
        } else if (b.set == 3 && b.type == DescriptorType::StorageTexelBuffer &&
                   (all_write_backs() || (b.binding < 64 && (img_mask >> b.binding & 1)))) {
            uint64_t h = 0;
            if (b.nvn.source == NvnSource::ImageBinding && b.nvn.index >= 0 && b.nvn.index < 16)
                h = g_state.images[st][b.nvn.index];
            else if (b.nvn.source == NvnSource::HandleInUniform && b.nvn.bank >= 3 && b.nvn.bank - 3 < 18) {
                const Range& r = g_state.uniforms[st][b.nvn.bank - 3];
                const uint8_t* p = r.address ? guest_bytes(r.address) : nullptr;
                if (p && b.nvn.word >= 0 && uint64_t(b.nvn.word) * 4 + 4 <= r.size)
                    h = *reinterpret_cast<const uint32_t*>(p + b.nvn.word * 4);
            }
            uint64_t tex = 0;
            SamplerInfo si;
            ViewInfo view;
            if (h) texture_for(h & 0xFFFFF, tex, si, &view);
            const Texture* tex_obj = tex ? get<Texture>(tex) : nullptr;
            const uint8_t* tp = nullptr;
            uint64_t tsize = 0;
            VkFormat fmt = VK_FORMAT_UNDEFINED;
            uint32_t bpp = 4;
            if (texel_buffer_range(tex_obj, tex ? &view : nullptr, b.image, true, tp, tsize, fmt, bpp))
                max_bytes = std::max(max_bytes, tsize);
        }
    }
    return max_bytes;
}

void sets_begin_submit() {
    handles_reset();
    g_set_generation++, g_set_used = 0, g_set_arena.clear();
    g_support_used = g_constants_used = 0;
    g_submit_buffer_views.clear();
}

void sets_log() {
    if (g_handle_hits + g_handle_misses + g_sets_skipped)
        log("nvn: texture handles: %llu from the submit's cache, %llu looked up; %llu empty descriptor sets skipped",
            (unsigned long long)g_handle_hits, (unsigned long long)g_handle_misses, (unsigned long long)g_sets_skipped);
    if (g_set_hits + g_set_misses)
        log("nvn: descriptor sets: %llu reused from the submit's cache, %llu made", (unsigned long long)g_set_hits,
            (unsigned long long)g_set_misses);
    g_handle_hits = g_handle_misses = g_sets_skipped = g_set_hits = g_set_misses = 0;
}

}  // namespace nx::nvn::replay
