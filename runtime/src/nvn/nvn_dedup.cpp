// Per-submit upload reuse (docs/nvn/DEBUG.md #30). A draw's buffers are copied from guest memory into the upload
// ring when it is replayed; the same camera block, scene constants and vertex buffers were copied again for every
// draw that bound them (~130 KB per draw, 50-70 MB per frame). Within one submit guest memory only changes through
// inline uniform updates (UpdateUniformBuffer, which invalidates what it overlaps) and compute results (ranges a
// dispatch writes are read from their written copy, nvn_written.cpp, and invalidated here): a copy made once can
// serve every later draw of the submit that binds the same bytes.
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <unordered_map>
#include <vector>

#include "nvn_draw_state.h"

namespace nx::nvn {
uint64_t hash_memory(const uint8_t* p, uint64_t size);  // nvn_sampler.cpp
}

namespace nx::nvn::replay {

namespace {

struct Entry {
    uint64_t size = 0, padded = 0;
    Upload upload;
};
// Flat open-addressed hash table (zero heap allocations per submit, O(1) generation reset) + live slot index list
// for dedup_invalidate (UpdateUniformBuffer / ClearBuffer). Replaces std::map<const uint8_t*, Entry> which allocated
// and freed 700+ tree nodes every frame.
struct Slot {
    const uint8_t* p = nullptr;
    uint64_t generation = 0;
    Entry entry;
};
constexpr uint32_t kDedupSlots = 8192;
Slot g_slots[kDedupSlots];
std::vector<uint32_t> g_live_slots;
uint64_t g_generation = 1;
uint64_t g_saved = 0, g_copied = 0;

inline uint32_t slot_hash(const uint8_t* p) {
    return uint32_t((uintptr_t(p) >> 4 ^ uintptr_t(p) >> 16) & (kDedupSlots - 1));
}

Slot* find_or_claim_slot(const uint8_t* p, bool& existed) {
    uint32_t idx = slot_hash(p);
    for (uint32_t k = 0; k < kDedupSlots; k++) {
        Slot& s = g_slots[(idx + k) & (kDedupSlots - 1)];
        if (s.generation != g_generation) {
            existed = false;
            return &s;
        }
        if (s.p == p) {
            existed = true;
            return &s;
        }
    }
    existed = false;
    return nullptr;
}

// NX_UPLOAD_STATS: bytes copied per kind, and of those the bytes equal to the last copy of the same address and size.
struct KindStats {
    uint64_t copies = 0, bytes = 0, same = 0;
};
KindStats g_kind[kUploadKinds];
std::unordered_map<const uint8_t*, std::pair<uint64_t, uint64_t>> g_last_hash;  // address -> (size, hash)

bool upload_stats_on() {
    static const bool on = std::getenv("NX_UPLOAD_STATS") != nullptr;
    return on;
}

void count_copy(const uint8_t* p, uint64_t size) {
    KindStats& k = g_kind[g_upload_kind < kUploadKinds ? g_upload_kind : kUploadOther];
    k.copies++, k.bytes += size;
    const uint64_t h = hash_memory(p, size);
    auto& last = g_last_hash[p];
    if (last.first == size && last.second == h) k.same += size;
    last = {size, h};
    static int logged[kUploadKinds] = {};
    const uint64_t f = g_frame.load(std::memory_order_relaxed);
    if (f >= 1800 && size >= 16384 && g_upload_kind < kUploadKinds && logged[g_upload_kind] < 25) {
        static const char* names[kUploadKinds] = {"other", "vertex", "index", "block"};
        logged[g_upload_kind]++;
        log("nvn upload sample (f%llu) %s: p=%p size=%llu KB", (unsigned long long)f, names[g_upload_kind],
            (const void*)p, (unsigned long long)(size >> 10));
    }
}

}  // namespace

UploadKind g_upload_kind = kUploadOther;

Upload dedup_upload(const uint8_t* p, uint64_t size, uint64_t padded, uint64_t align) {
    if (!p || !size) {
        Upload u = upload_alloc(padded, align);
        std::memset(u.ptr, 0, padded);
        return u;
    }
    static const bool off = std::getenv("NX_NO_DEDUP") != nullptr;  // bisecting: a fresh copy every time
    static const bool vert_tighten = !(std::getenv("NX_VERT_TIGHTEN") && std::getenv("NX_VERT_TIGHTEN")[0] == '0');
    bool existed = false;
    Slot* slot = off ? nullptr : find_or_claim_slot(p, existed);
    if (existed) {
        const Entry& e = slot->entry;
        if (((vert_tighten && g_upload_kind == kUploadVertex) ? (e.size >= size && e.padded >= padded)
                                                              : (e.size == size && e.padded == padded)) &&
            e.upload.offset % align == 0) {
            g_saved += padded;
            return e.upload;
        }
    }
    auto store = [&](const Upload& u) {
        if (off) return;
        if (g_live_slots.size() >= kDedupSlots / 2) {
            g_generation++;
            g_live_slots.clear();
            slot = find_or_claim_slot(p, existed);
        }
        if (slot) {
            slot->p = p;
            slot->entry = {size, padded, u};
            if (!existed) {
                slot->generation = g_generation;
                g_live_slots.push_back(uint32_t(slot - g_slots));
            }
        }
    };
    static const bool cache_blocks = !(std::getenv("NX_BUFFER_CACHE_BLOCKS") && std::getenv("NX_BUFFER_CACHE_BLOCKS")[0] == '0');
    Upload u;
    if (g_upload_kind != kUploadOther && (cache_blocks || g_upload_kind != kUploadBlock) &&
        cache_upload(p, size, padded, align, u)) {  // nvn_buffer_cache.cpp
        store(u);
        return u;
    }
    u = upload_alloc(padded, align);
    std::memcpy(u.ptr, p, size);
    if (padded > size) std::memset(u.ptr + size, 0, padded - size);
    if (upload_stats_on()) count_copy(p, size);
    store(u);
    g_copied += padded;
    return u;
}

void dedup_reset() {
    g_generation++;
    g_live_slots.clear();
}

void dedup_invalidate(const uint8_t* p, uint64_t size) {
    if (!p || !size || g_live_slots.empty()) return;
    const uint8_t* pend = p + size;
    // Open addressing requires either tombstones or bumping generation on overlap; since UpdateUniformBuffer rarely
    // overlaps multiple cached entries, clearing the whole generation if any entry overlaps is simple, O(1) probe-safe,
    // and avoids breaking linear-probe chains.
    for (uint32_t si : g_live_slots) {
        const Slot& s = g_slots[si];
        if (s.generation == g_generation && s.p < pend && s.p + s.entry.size > p) {
            g_generation++;
            g_live_slots.clear();
            return;
        }
    }
}

// c[0], the NVN driver's constants, as far as shaders read them (docs/nvn/TRANSLATOR.md): buffer descriptors
// {u64 GPU address; u32 size} of what is bound, which compute shaders search to find the buffer an address falls in
// (they wrote garbage with a zero table), and the maximum point size.
std::array<uint8_t, 0x1000> driver_constants(ShaderStage stage, int st) {
    std::array<uint8_t, 0x1000> c0{};
    auto put = [&](uint32_t at, const Range& r) {
        if (at + 12 > c0.size()) return;
        std::memcpy(c0.data() + at, &r.address, 8);
        uint32_t size = uint32_t(std::min<uint64_t>(r.size, 0xFFFFFFFFu));
        std::memcpy(c0.data() + at + 8, &size, 4);
    };
    if (stage == ShaderStage::Compute) {
        for (int n = 0; n < 16; n++) put(0x210 + 0x10 * n, g_state.uniforms[st][n]);
        for (int n = 0; n < 16; n++) put(0x310 + 0x10 * n, g_state.storage[st][n]);
    } else {
        int hw = stage == ShaderStage::Fragment ? 4 : 0;  // Maxwell stage numbers: vertex 0, fragment 4
        for (int n = 0; n < 16; n++) put(0x110 + 0x100 * hw + 0x10 * n, g_state.storage[st][n]);
        float max_point = 64.0f;
        std::memcpy(c0.data() + 0x610, &max_point, 4);
    }
    return c0;
}

void dedup_log() {
    if (g_copied + g_saved)
        log("nvn: uploads copied %.1f MB, reused %.1f MB", double(g_copied) / 1e6, double(g_saved) / 1e6);
    g_copied = g_saved = 0;
    static const char* names[kUploadKinds] = {"other", "vertex", "index", "uniform/storage"};
    for (int k = 0; k < kUploadKinds; k++) {
        KindStats& s = g_kind[k];
        if (s.copies)
            log("nvn: uploads of %s: %llu copies, %.1f MB, %.0f%% the same as their last copy", names[k],
                (unsigned long long)s.copies, double(s.bytes) / 1e6, 100.0 * double(s.same) / double(s.bytes));
        s = {};
    }
}

}  // namespace nx::nvn::replay
