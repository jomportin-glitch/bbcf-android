// Vertex inputs with integer formats (docs/nvn/DEBUG.md #20). The offline translator declares every vertex input as a
// float vec4 (TRANSLATOR.md, "What only the runtime knows"): on Maxwell an attribute of an integer format arrives in
// the shader as the integer's bits, and the code reinterprets them (skinning: `floatBitsToInt(blend_index) * 48`).
// With a float input, Vulkan/Metal convert the integer to a float value (3 -> 3.0 = 0x40400000), so every bone index
// was garbage and skinned models (every character) were drawn with matrices read from past the palette.
//
// patch_int_inputs() rewrites a module so the chosen locations are declared as ivec4/uvec4 and every load is bitcast
// back to the float the rest of the code expects: the Maxwell semantics exactly.
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

#include "nvn_pipeline.h"
#include "nvn_avatar_fast_spv.inc"

namespace nx::nvn {

namespace {

enum : uint32_t {
    OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypePointer = 32, OpFunction = 54, OpVariable = 59,
    OpLoad = 61, OpAccessChain = 65, OpInBoundsAccessChain = 66, OpDecorate = 71, OpBitcast = 124,
    DecorationLocation = 30, StorageInput = 1,
};

struct Inst {
    size_t at;  // word index
    uint32_t op, len;
};

// True if the instruction at `w` passes pointer `id` to something other than a load or an access chain: OpStore,
// OpCopyMemory, OpFunctionCall, OpCopyObject, OpPtrAccessChain, OpExtInst (InterpolateAt*); with `load`, OpLoad too.
// Only operand positions that hold ids are compared (a literal, such as an OpExtInst number, can equal the id).
bool other_pointer_use(const uint32_t* w, uint32_t op, uint32_t len, uint32_t id, bool load) {
    auto any = [&](uint32_t from, uint32_t to) {
        for (uint32_t k = from; k < std::min(to, len); k++)
            if (w[k] == id) return true;
        return false;
    };
    switch (op) {
        case 61: return load && any(3, 4);                    // OpLoad: the pointer
        case 62: case 63: return any(1, 3);                   // OpStore, OpCopyMemory: the two operands
        case 57: case 12: return any(op == 57 ? 4 : 5, len);  // OpFunctionCall, OpExtInst: the arguments
        case 83: case 67: return any(3, len);                 // OpCopyObject, OpPtrAccessChain
        default: return false;
    }
}

}  // namespace

// 0 float (as is), 1 unsigned integer bits, 2 signed integer bits.
uint32_t vertex_int_kind(uint32_t nvn_format) {
    switch (vk_vertex_format(nvn_format)) {
        case VK_FORMAT_R8_UINT: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8B8_UINT: case VK_FORMAT_R8G8B8A8_UINT:
        case VK_FORMAT_R16_UINT: case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16B16_UINT:
        case VK_FORMAT_R16G16B16A16_UINT: case VK_FORMAT_A2B10G10R10_UINT_PACK32:
            return 1;
        case VK_FORMAT_R8_SINT: case VK_FORMAT_R8G8_SINT: case VK_FORMAT_R8G8B8_SINT: case VK_FORMAT_R8G8B8A8_SINT:
        case VK_FORMAT_R16_SINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R16G16B16_SINT:
        case VK_FORMAT_R16G16B16A16_SINT: case VK_FORMAT_A2B10G10R10_SINT_PACK32:
            return 2;
        case VK_FORMAT_R32_UINT: case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R32G32B32_UINT:
        case VK_FORMAT_R32G32B32A32_UINT:
            return nvn_format >= 0x55 && nvn_format <= 0x68 ? 0 : 1;  // 32-bit "scaled" wants the value: keep float
        case VK_FORMAT_R32_SINT: case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32B32_SINT:
        case VK_FORMAT_R32G32B32A32_SINT:
            return nvn_format >= 0x55 && nvn_format <= 0x68 ? 0 : 2;
        default: return 0;
    }
}

bool patch_int_inputs(const std::vector<uint32_t>& in, const uint8_t kinds[16], std::vector<uint32_t>& out) {
    if (in.size() < 5) return false;
    std::vector<Inst> insts;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        insts.push_back({i, in[i] & 0xffff, len});
        i += len;
    }
    uint32_t bound = in[3];
    std::map<uint32_t, uint32_t> location;               // id -> Location
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> ints;  // (width, signed) -> id
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> vecs;  // (component, count) -> id
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> ptrs;  // (storage, pointee) -> id
    std::map<uint32_t, size_t> defined_at;               // type id -> word index
    uint32_t f32 = 0;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op == OpDecorate && n.len >= 4 && w[2] == DecorationLocation) location[w[1]] = w[3];
        else if (n.op == OpTypeInt && n.len == 4) ints[{w[2], w[3]}] = w[1];
        else if (n.op == OpTypeFloat && n.len == 3 && w[2] == 32) f32 = w[1];
        else if (n.op == OpTypeVector && n.len == 4) vecs[{w[2], w[3]}] = w[1];
        else if (n.op == OpTypePointer && n.len == 4) ptrs[{w[2], w[3]}] = w[1];
        if (n.op >= OpTypeInt && n.op <= OpTypePointer) defined_at[w[1]] = n.at;
    }
    if (!f32) return false;
    uint32_t v4f = vecs.count({f32, 4}) ? vecs[{f32, 4}] : 0;
    uint32_t ptr_v4f = v4f && ptrs.count({StorageInput, v4f}) ? ptrs[{StorageInput, v4f}] : 0;
    if (!ptr_v4f) return false;

    // The input variables to change, and the types they need (added before the first function when missing).
    std::map<uint32_t, uint32_t> patched;  // variable or access chain id -> signedness (0 unsigned, 1 signed)
    size_t insert_at = in.size();          // the new types go right before the first patched variable
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op != OpVariable || n.len < 4 || w[3] != StorageInput || w[1] != ptr_v4f) continue;
        auto l = location.find(w[2]);
        if (l == location.end() || l->second >= 16 || !kinds[l->second]) continue;
        patched[w[2]] = kinds[l->second] == 2 ? 1 : 0;
        insert_at = std::min(insert_at, n.at);
    }
    if (patched.empty()) return false;
    std::vector<uint32_t> types;
    struct Types { uint32_t scalar, vec4, ptr_scalar, ptr_vec4; } t[2] = {};
    bool ok = true;  // false if an existing type we reuse is declared after the insertion point
    for (uint32_t s = 0; s < 2; s++) {
        bool used = false;
        for (auto& p : patched) used |= p.second == s;
        if (!used) continue;
        auto get = [&](auto& table, std::pair<uint32_t, uint32_t> key, uint32_t op, uint32_t a, uint32_t b) {
            auto it = table.find(key);
            if (it != table.end()) {
                if (defined_at.count(it->second) && defined_at[it->second] > insert_at) ok = false;
                return it->second;
            }
            uint32_t id = bound++;
            types.insert(types.end(), {(4u << 16) | op, id, a, b});
            table[key] = id;
            return id;
        };
        t[s].scalar = get(ints, {32, s}, OpTypeInt, 32, s);
        t[s].vec4 = get(vecs, {t[s].scalar, 4}, OpTypeVector, t[s].scalar, 4);
        t[s].ptr_scalar = get(ptrs, {StorageInput, t[s].scalar}, OpTypePointer, StorageInput, t[s].scalar);
        t[s].ptr_vec4 = get(ptrs, {StorageInput, t[s].vec4}, OpTypePointer, StorageInput, t[s].vec4);
    }

    if (!ok) return false;
    out.assign(in.begin(), in.begin() + 5);
    for (const Inst& n : insts) {
        if (n.at == insert_at) out.insert(out.end(), types.begin(), types.end());
        std::vector<uint32_t> w(in.begin() + n.at, in.begin() + n.at + n.len);
        if (n.op == OpVariable && patched.count(w[2])) {
            w[1] = t[patched[w[2]]].ptr_vec4;
        } else if ((n.op == OpAccessChain || n.op == OpInBoundsAccessChain) && n.len >= 4 && patched.count(w[3])) {
            uint32_t s = patched[w[3]];
            if (n.len == 4) return false;  // a chain with no index: not produced by the translator
            w[1] = t[s].ptr_scalar;  // one index into a vec4: a scalar
            patched[w[2]] = s;
        } else if (n.op == OpLoad && n.len >= 4 && patched.count(w[3])) {
            uint32_t s = patched[w[3]], type = w[1], result = w[2], loaded = bound++;
            w[1] = type == v4f ? t[s].vec4 : t[s].scalar;
            w[2] = loaded;
            out.insert(out.end(), w.begin(), w.end());
            out.insert(out.end(), {(4u << 16) | OpBitcast, type, result, loaded});
            continue;
        } else if (n.op == 62 || n.op == 63 || n.op == 57 || n.op == 83 || n.op == 67) {
            // OpStore, OpCopyMemory, OpFunctionCall, OpCopyObject, OpPtrAccessChain on a patched pointer would keep
            // the float type (the translator emits none of them for inputs): leave this module as it is.
            for (uint32_t k = 1; k < n.len; k++)
                if (patched.count(w[k])) return false;
        }
        out.insert(out.end(), w.begin(), w.end());
    }
    out[3] = bound;
    return true;
}

// ---- constant buffer reads past the bound size ------------------------------------------------------------------
// On Maxwell a constant buffer read past the bound size returns 0. The translator declares every bank as vec4[4096] and
// Metal checks nothing, so a computed index past the data reads whatever follows in the upload buffer. Wonder's lit
// materials (uber/agl fragment shaders) loop over a screen tile's light list in c[8]: the tile comes from gl_FragCoord
// scaled for a 384x216 grid (c[6][62].zw = 1/384, 1/216), so a 1920x1080 pass computes tiles up to ~800 while the bound
// list (0xb000 bytes) holds 144. The game relies on those reads returning 0 (no lights); here they returned garbage
// light counts, the loop ran for billions of iterations and Metal killed the command buffer (GPU hang ->
// VK_ERROR_DEVICE_LOST): the picture froze at the first talking-flower balloon of the prologue course while the game
// (and its sound) ran on (docs/nvn/DEBUG.md #21). Fix: the array index of such reads is clamped to 4095 (UMin: negative
// indices clamp too) and those bindings are bound zero-padded to 64 KB, so every read past the data returns 0.
bool clamp_uniform_indices(const std::vector<uint32_t>& in, std::vector<uint32_t>& out, uint64_t* bindings) {
    enum : uint32_t {
        OpExtInstImport = 11, OpExtInst = 12, OpConstant = 43, OpStore = 62, OpDecorate = 71, OpLabel = 248,
        DecorationBinding = 33, DecorationDescriptorSet = 34, StorageUniform = 2, GlslUMin = 38,
    };
    if (bindings) *bindings = 0;
    if (in.size() < 5) return false;
    std::vector<Inst> insts;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        insts.push_back({i, in[i] & 0xffff, len});
        i += len;
    }
    uint32_t glsl = 0, bound = in[3];
    std::map<uint32_t, uint32_t> binding, set, type_of;  // id -> Binding, DescriptorSet, value type
    std::map<uint32_t, uint32_t> ints;                    // int type id -> its 4095 constant (0: none yet)
    std::map<uint32_t, bool> uniform_var, constant;
    size_t first_function = in.size();
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op == OpExtInstImport && n.len >= 3 &&
            std::strcmp(reinterpret_cast<const char*>(w + 2), "GLSL.std.450") == 0)
            glsl = w[1];
        else if (n.op == OpDecorate && n.len >= 4 && w[2] == DecorationBinding) binding[w[1]] = w[3];
        else if (n.op == OpDecorate && n.len >= 4 && w[2] == DecorationDescriptorSet) set[w[1]] = w[3];
        else if (n.op == OpTypeInt && n.len == 4 && w[2] == 32) ints.emplace(w[1], 0);
        else if (n.op == OpVariable && n.len >= 4 && w[3] == StorageUniform) uniform_var[w[2]] = true;
        else if (n.op == OpConstant && n.len >= 4) {
            constant[w[2]] = true;
            if (ints.count(w[1]) && w[3] == 4095) ints[w[1]] = w[2];
        } else if (n.op == OpFunction) first_function = std::min(first_function, n.at);
        // Values inside functions: <op> <type> <id> (the few instructions without a result are skipped).
        if (n.at > first_function && n.len >= 3 && n.op != OpStore && n.op != OpDecorate && n.op != OpLabel &&
            n.op != OpFunction && (n.op < 246 || n.op > 256))
            type_of.emplace(w[2], w[1]);
    }
    if (!glsl) return false;
    // The chains to clamp: base a set 0 uniform variable, then member 0, then a computed array index.
    std::map<size_t, uint32_t> clamp;  // word index of the chain -> index type
    uint64_t mask = 0;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if ((n.op != OpAccessChain && n.op != OpInBoundsAccessChain) || n.len < 6 || !uniform_var.count(w[3])) continue;
        if (constant.count(w[5]) || set[w[3]] != 0 || !binding.count(w[3]) || binding[w[3]] >= 64) continue;
        auto t = type_of.find(w[5]);
        if (t == type_of.end() || !ints.count(t->second)) continue;
        clamp[n.at] = t->second;
        mask |= 1ull << binding[w[3]];
    }
    if (bindings) *bindings = mask;
    if (clamp.empty()) return false;
    std::vector<uint32_t> constants;
    for (auto& [type, id] : ints)
        if (!id) {
            id = bound++;
            constants.insert(constants.end(), {(4u << 16) | OpConstant, type, id, 4095});
        }
    out.assign(in.begin(), in.begin() + 5);
    for (const Inst& n : insts) {
        if (n.at == first_function) out.insert(out.end(), constants.begin(), constants.end());
        std::vector<uint32_t> w(in.begin() + n.at, in.begin() + n.at + n.len);
        if (auto c = clamp.find(n.at); c != clamp.end()) {
            uint32_t clamped = bound++;
            out.insert(out.end(), {(7u << 16) | OpExtInst, c->second, clamped, glsl, GlslUMin, w[5], ints[c->second]});
            w[5] = clamped;
        }
        out.insert(out.end(), w.begin(), w.end());
    }
    out[3] = bound;
    return true;
}

// ---- shared memory sized by the translator's default -------------------------------------------------------------
// The translator sizes a compute shader's shared memory with IGpuAccessor.QueryComputeSharedMemorySize(), which the
// harness does not answer: Ryujinx's default is 0xc000, so all 21 of Wonder's compute shaders that use shared memory
// declare uint[12288] (48 KB), past the M1's 32 KB of threadgroup memory, and Metal refuses the pipeline. The size
// the NVN compiler gave the program is in the control section (+0x754: 384..2312 bytes in Wonder; 0 exactly for the
// shaders without shared memory), the size Maxwell allocates per work group (docs/nvn/DEBUG.md #23).
// resize_shared_memory() redeclares the Workgroup array with ceil(bytes / 4) elements. Only shrinks.
bool resize_shared_memory(const std::vector<uint32_t>& in, uint32_t bytes, std::vector<uint32_t>& out) {
    enum : uint32_t { OpTypeArray = 28, OpConstant = 43, StorageWorkgroup = 4 };
    if (in.size() < 5 || !bytes) return false;
    std::vector<Inst> insts;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        insts.push_back({i, in[i] & 0xffff, len});
        i += len;
    }
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> constant, array, ptr;  // id -> (type, value) / (elem, length id)
    std::map<uint32_t, uint32_t> int_width;                                  //   / (storage, pointee)
    uint32_t var = 0, count = 0;
    size_t var_at = 0;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op == OpTypeInt && n.len == 4) int_width[w[1]] = w[2];
        else if (n.op == OpConstant && n.len == 4) constant[w[2]] = {w[1], w[3]};
        else if (n.op == OpTypeArray && n.len == 4) array[w[1]] = {w[2], w[3]};
        else if (n.op == OpTypePointer && n.len == 4) ptr[w[1]] = {w[2], w[3]};
        else if (n.op == OpVariable && n.len >= 4 && w[3] == StorageWorkgroup) var = w[2], var_at = n.at, count++;
    }
    if (count != 1) return false;  // none, or several (the translator declares one): leave the module as it is
    auto p = ptr.find(in[var_at + 1]);
    if (p == ptr.end()) return false;
    auto a = array.find(p->second.second);
    if (a == array.end() || int_width[a->second.first] != 32) return false;  // uint[N]
    auto c = constant.find(a->second.second);
    uint32_t elems = (bytes + 3) / 4;
    if (c == constant.end() || elems >= c->second.second) return false;
    // Uses other than access chains (a load or copy of the whole array) would need the old type.
    // (OpLoad, OpStore, OpCopyMemory, OpFunctionCall, OpCopyObject, OpPtrAccessChain; the translator emits none.)
    for (const Inst& n : insts)
        if (other_pointer_use(&in[n.at], n.op, n.len, var, true)) return false;
    uint32_t bound = in[3], length = bound++, type = bound++, pointer = bound++;
    out.assign(in.begin(), in.begin() + var_at);
    out.insert(out.end(), {(4u << 16) | OpConstant, c->second.first, length, elems,         //
                           (4u << 16) | OpTypeArray, type, a->second.first, length,          //
                           (4u << 16) | OpTypePointer, pointer, StorageWorkgroup, type});
    out.insert(out.end(), in.begin() + var_at, in.end());
    out[var_at + 12 + 1] = pointer;  // the variable's result type
    out[3] = bound;
    return true;
}

// ---- fragment inputs the vertex stage does not write -----------------------------------------------------------
// Metal links the stages by name: a fragment input with no vertex output of the same location fails the pipeline
// ("Fragment input(s) `user(locn6)` mismatching vertex shader output type(s) or not written by vertex shader"). On
// Maxwell such an attribute reads as (0, 0, 0, 1): Ryujinx initializes every output the next stage reads to that
// (Translator.cs, InitializeOutputComponent). default_unwritten_inputs() turns the chosen input locations of a
// fragment module into Private variables with that initializer (docs/nvn/DEBUG.md #24).
bool default_unwritten_inputs(const std::vector<uint32_t>& in, uint32_t locations, std::vector<uint32_t>& out) {
    enum : uint32_t { OpEntryPoint = 15, OpConstant = 43, OpConstantComposite = 44, StoragePrivate = 6, ModelFragment = 4 };
    if (in.size() < 5 || !locations) return false;
    std::vector<Inst> insts;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        insts.push_back({i, in[i] & 0xffff, len});
        i += len;
    }
    std::map<uint32_t, uint32_t> location, scalar_width;         // id -> Location / int or float width
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> vec, ptr;  // id -> (component, count) / (storage, pointee)
    bool fragment = false;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op == OpEntryPoint && n.len >= 3) fragment |= w[1] == ModelFragment;
        else if (n.op == OpDecorate && n.len >= 4 && w[2] == DecorationLocation) location[w[1]] = w[3];
        else if (n.op == OpTypeInt && n.len == 4) scalar_width[w[1]] = w[2];
        else if (n.op == OpTypeFloat && n.len == 3) scalar_width[w[1]] = w[2];
        else if (n.op == OpTypeVector && n.len == 4) vec[w[1]] = {w[2], w[3]};
        else if (n.op == OpTypePointer && n.len == 4) ptr[w[1]] = {w[2], w[3]};
    }
    if (!fragment) return false;

    // The variables: 32-bit scalars or vectors (the translator declares user attributes as vec4).
    uint32_t bound = in[3];
    std::map<uint32_t, uint32_t> patched;  // variable or access chain id -> Private pointer type of its result
    std::map<uint32_t, uint32_t> private_ptr;  // pointee -> new Private pointer type
    std::map<uint32_t, uint32_t> init;         // variable -> initializer
    std::vector<uint32_t> globals;
    size_t insert_at = in.size();
    auto pointer_to = [&](uint32_t pointee) {
        auto& id = private_ptr[pointee];
        if (!id) {
            id = bound++;
            globals.insert(globals.end(), {(4u << 16) | OpTypePointer, id, StoragePrivate, pointee});
        }
        return id;
    };
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op != OpVariable || n.len != 4 || w[3] != StorageInput) continue;
        auto l = location.find(w[2]);
        if (l == location.end() || l->second >= 32 || !(locations >> l->second & 1)) continue;
        auto p = ptr.find(w[1]);
        if (p == ptr.end()) return false;
        uint32_t pointee = p->second.second, comp = pointee, count = 1;
        if (auto v = vec.find(pointee); v != vec.end()) comp = v->second.first, count = v->second.second;
        if (scalar_width[comp] != 32) return false;  // arrays, blocks, 16/64-bit: not produced for attributes
        insert_at = std::min(insert_at, n.at);
        uint32_t zero = bound++, one = bound++, value = bound++;
        globals.insert(globals.end(), {(4u << 16) | OpConstant, comp, zero, 0u,  //
                                       (4u << 16) | OpConstant, comp, one, 0x3f800000u});  // 1.0f (bits for ints)
        if (count == 1) {
            value = zero;
        } else {
            globals.insert(globals.end(), {((3u + count) << 16) | OpConstantComposite, pointee, value});
            for (uint32_t k = 0; k < count; k++) globals.push_back(k == 3 ? one : zero);
        }
        pointer_to(comp);  // for the access chains
        patched[w[2]] = pointer_to(pointee);
        init[w[2]] = value;
    }
    if (patched.empty()) return false;

    const bool interface_private = in[1] >= 0x10400;  // SPIR-V 1.4+: every global is in the interface list
    out.assign(in.begin(), in.begin() + 5);
    for (const Inst& n : insts) {
        if (n.at == insert_at) out.insert(out.end(), globals.begin(), globals.end());
        std::vector<uint32_t> w(in.begin() + n.at, in.begin() + n.at + n.len);
        if (n.op == OpEntryPoint && !interface_private) {
            size_t k = 3;
            while (k < w.size() && (w[k] >> 24) != 0) k++;  // the name: a nul-terminated string
            std::vector<uint32_t> e(w.begin(), w.begin() + std::min(k + 1, w.size()));
            for (size_t j = k + 1; j < w.size(); j++)
                if (!patched.count(w[j])) e.push_back(w[j]);
            e[0] = uint32_t(e.size()) << 16 | OpEntryPoint;
            w = std::move(e);
        } else if (n.op == OpDecorate && n.len >= 3 && patched.count(w[1])) {
            continue;  // Location, interpolation: Input/Output only
        } else if (n.op == OpVariable && patched.count(w[2]) && init.count(w[2])) {
            w = {(5u << 16) | OpVariable, patched[w[2]], w[2], StoragePrivate, init[w[2]]};
        } else if ((n.op == OpAccessChain || n.op == OpInBoundsAccessChain) && n.len >= 4 && patched.count(w[3])) {
            auto p = ptr.find(w[1]);
            if (p == ptr.end() || !private_ptr.count(p->second.second)) return false;
            w[1] = patched[w[2]] = private_ptr[p->second.second];
        } else {
            for (auto& [id, type] : patched)
                if (other_pointer_use(w.data(), n.op, n.len, id, false)) return false;
        }
        out.insert(out.end(), w.begin(), w.end());
    }
    out[3] = bound;
    return true;
}

// ---- vertex outputs start at zero ----------------------------------------------------------------------------------
// A vertex shader may write an output only on some paths, or only some of its components: the rest is undefined in
// SPIR-V. On Maxwell it reads back as whatever the register held (zero in practice); Mesa ANV leaves the garbage of
// the previous vertex's registers there, NaN included, and the fragment shader that normalizes the tangent frame turns
// it into NaN lighting (the black characters and terrain on the Intel UHD, docs/nvn/studies/intel-60fps-1710.md).
// zero_vertex_outputs() gives every Location output variable of a vertex module a zero initializer. Defined results
// are unchanged: only a component that was never stored reads 0 instead of an undefined value.
bool zero_vertex_outputs(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    enum : uint32_t { OpEntryPointOp = 15, OpConstantNull = 46, StorageOutput = 3, ModelVertex = 0 };
    if (in.size() < 5) return false;
    std::vector<Inst> insts;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        insts.push_back({i, in[i] & 0xffff, len});
        i += len;
    }
    std::map<uint32_t, uint32_t> location, pointee;  // variable -> Location; pointer type -> pointee type
    bool vertex = false;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op == OpEntryPointOp && n.len >= 3) vertex |= w[1] == ModelVertex;
        else if (n.op == OpDecorate && n.len >= 4 && w[2] == DecorationLocation) location[w[1]] = w[3];
        else if (n.op == OpTypePointer && n.len == 4 && w[2] == StorageOutput) pointee[w[1]] = w[3];
    }
    if (!vertex) return false;
    uint32_t bound = in[3];
    bool any = false;
    out.assign(in.begin(), in.begin() + 5);
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op == OpVariable && n.len == 4 && w[3] == StorageOutput && location.count(w[2]) && pointee.count(w[1])) {
            uint32_t zero = bound++;
            out.insert(out.end(), {(3u << 16) | OpConstantNull, pointee[w[1]], zero});
            out.insert(out.end(), {(5u << 16) | OpVariable, w[1], w[2], StorageOutput, zero});
            any = true;
            continue;
        }
        out.insert(out.end(), w, w + n.len);
    }
    out[3] = bound;
    return any;
}

// ---- position invariance ----------------------------------------------------------------------------------------
// The colour pass after a depth pre-pass tests EQUAL against depth another vertex shader wrote (DEBUG-2 #60). Two
// shaders computing the same position can round differently when the driver contracts or reassociates them
// differently; Vulkan guarantees equal results only for outputs decorated Invariant. NVIDIA's compiler happens to
// agree, Mesa ANV (Intel) does not: the characters and the terrain stayed the pre-pass's black (0,0,0,1) on an Intel
// UHD. Decorating every vertex shader's Position Invariant makes the two passes agree (experimental, NX_INVARIANT=1 turns it on).
bool make_position_invariant(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    constexpr uint32_t OpMemberDecorate = 72, DecorationBuiltIn = 11, DecorationInvariant = 18, BuiltInPosition = 0;
    if (in.size() < 5) return false;
    out.assign(in.begin(), in.begin() + 5);
    bool changed = false;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16, op = in[i] & 0xffff;
        if (!len || i + len > in.size()) return false;
        out.insert(out.end(), in.begin() + i, in.begin() + i + len);
        const uint32_t* w = &in[i];
        if (op == OpDecorate && len == 4 && w[2] == DecorationBuiltIn && w[3] == BuiltInPosition) {
            out.insert(out.end(), {(3u << 16) | OpDecorate, w[1], DecorationInvariant});
            changed = true;
        } else if (op == OpMemberDecorate && len == 5 && w[3] == DecorationBuiltIn && w[4] == BuiltInPosition) {
            out.insert(out.end(), {(4u << 16) | OpMemberDecorate, w[1], w[2], DecorationInvariant});
            changed = true;
        }
        i += len;
    }
    return changed;
}

// ---- float controls ---------------------------------------------------------------------------------------------
// Maxwell shaders keep infinities and NaNs (a min against 1/0, a compare of a NaN), and the translated code relies on it.
// Vulkan lets a compiler assume finite values unless the shader asks for SignedZeroInfNanPreserve (SPV_KHR_float_controls).
// NVIDIA's compiler preserves them anyway; Mesa ANV may fold them away (NX_FLOAT_CONTROLS=1 turns this on, 0 off).
bool preserve_inf_nan(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    constexpr uint32_t OpCapabilityOp = 17, OpExtensionOp = 10, OpEntryPointOp = 15, OpExecutionModeOp = 16;
    constexpr uint32_t CapSignedZeroInfNanPreserve = 4466, ModeSignedZeroInfNanPreserve = 4461;
    if (in.size() < 5) return false;
    size_t after_cap = 0, after_ext = 0, after_mode = 0;
    uint32_t entry = 0;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16, op = in[i] & 0xffff;
        if (!len || i + len > in.size()) return false;
        if (op == OpCapabilityOp) after_cap = i + len;
        else if (op == OpExtensionOp) after_ext = i + len;
        else if (op == OpEntryPointOp) { if (!entry) entry = in[i + 2]; after_mode = std::max(after_mode, i + len); }
        else if (op == OpExecutionModeOp) after_mode = std::max(after_mode, i + len);
        i += len;
    }
    if (!entry || !after_cap || !after_mode) return false;
    if (!after_ext) after_ext = after_cap;  // extensions follow the capabilities
    // "SPV_KHR_float_controls" as a literal string: 22 characters and a nul, 6 words.
    const char name[] = "SPV_KHR_float_controls";
    std::vector<uint32_t> ext((sizeof name + 3) / 4, 0);
    std::memcpy(ext.data(), name, sizeof name);
    ext.insert(ext.begin(), (uint32_t(ext.size() + 1) << 16) | OpExtensionOp);
    const std::vector<uint32_t> cap = {(2u << 16) | OpCapabilityOp, CapSignedZeroInfNanPreserve};
    const std::vector<uint32_t> mode = {(4u << 16) | OpExecutionModeOp, entry, ModeSignedZeroInfNanPreserve, 32};
    // The three insertion points in file order: capabilities, extensions, execution modes.
    size_t p[3] = {after_cap, std::max(after_ext, after_cap), after_mode};
    out.assign(in.begin(), in.begin() + long(p[0]));
    out.insert(out.end(), cap.begin(), cap.end());
    out.insert(out.end(), in.begin() + long(p[0]), in.begin() + long(p[1]));
    out.insert(out.end(), ext.begin(), ext.end());
    out.insert(out.end(), in.begin() + long(p[1]), in.begin() + long(p[2]));
    out.insert(out.end(), mode.begin(), mode.end());
    out.insert(out.end(), in.begin() + long(p[2]), in.end());
    return true;
}

// The translator declares fragment shader interlock (its host caps say the host has it: StaticGpuAccessor.cs) in
// every graphics stage of P5R, but no block uses it (no OpBegin/EndInvocationInterlockEXT, no interlock execution
// mode). Mobile GPUs lack VK_EXT_fragment_shader_interlock and the device never enables it: the OpCapability lines
// (pixel, sample, shading-rate interlock) and their OpExtension go.
bool strip_interlock(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    constexpr uint32_t OpExtension = 10, OpCapabilityOp = 17, OpFunction = 54;
    if (in.size() < 5) return false;
    out.assign(in.begin(), in.begin() + 5);
    bool changed = false;
    size_t i = 5;
    for (; i < in.size(); ) {
        uint32_t op = in[i] & 0xFFFF, len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        if (op == OpFunction) break;  // past the declarations: the rest is copied as it is
        bool drop = false;
        if (op == OpCapabilityOp && len == 2) drop = in[i + 1] == 5363 || in[i + 1] == 5372 || in[i + 1] == 5378;
        if (op == OpExtension && len >= 2)
            drop = std::strcmp(reinterpret_cast<const char*>(&in[i + 1]), "SPV_EXT_fragment_shader_interlock") == 0;
        if (drop)
            changed = true;
        else
            out.insert(out.end(), in.begin() + long(i), in.begin() + long(i + len));
        i += len;
    }
    out.insert(out.end(), in.begin() + long(i), in.end());
    return changed;
}

uint32_t unwritten_inputs(const ShaderInfo* vs, const ShaderInfo* fs) {
    uint32_t mask = 0;
    if (!vs || !fs) return 0;
    for (const ShaderIo& in : fs->refl.inputs)
        for (uint32_t l = in.location; l < in.location + in.array && l < 32; l++) mask |= 1u << l;
    for (const ShaderIo& out : vs->refl.outputs)
        for (uint32_t l = out.location; l < out.location + out.array && l < 32; l++) mask &= ~(1u << l);
    return mask;
}

// NX_HW_BILINEAR=1: detect Abare Engine's 4-tap manual software bilinear pattern on RGBA sprite shaders
// (2 Floors -> fx/fy stored in Function vars, 4 OpImageSampleImplicitLod at (u0,v0),(u1,v0),(u0,v1),(u1,v1))
// and collapse the 4 NEAREST fetches + 16 bilinear FMAs into 1 hardware LINEAR sample at (u0+fx*(u1-u0), v0+fy*(v1-v0)).
// Palette-indexed shaders have >=12 Floors and are never touched.
bool patch_fs_hw_bilinear(const std::vector<uint32_t>& in, std::vector<uint32_t>& out, bool early_alpha_kill = false) {
    if (in.size() < 5) return false;
    uint32_t bound = in[3];
    if (!bound || bound > (1u << 20)) return false;
    std::vector<Inst> insts;
    insts.reserve(in.size() / 4);
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        insts.push_back({i, in[i] & 0xffff, len});
        i += len;
    }
    uint32_t f32_id = 0, vec2f_id = 0, bool_id = 0;
    size_t first_fn_idx = insts.size();
    bool has_kill_or_write = false;
    std::vector<uint32_t> load_src(bound, 0), store_dst(bound, 0), neg_src(bound, 0);
    std::vector<std::pair<uint32_t, uint32_t>> add_src(bound, {0, 0}), vec2_src(bound, {0, 0});
    uint32_t floor_ids[4] = {};
    uint32_t floor_cnt = 0;
    size_t samp_idx[8] = {};
    uint32_t samp_cnt = 0;
    uint32_t cur_label = 0, samp0_label = 0;
    bool in_fn = false;
    for (size_t idx = 0; idx < insts.size(); idx++) {
        const Inst& n = insts[idx];
        const uint32_t* w = &in[n.at];
        if (n.op == 20 && n.len == 2 && w[1] < bound) bool_id = w[1];
        else if (n.op == 22 && n.len == 3 && w[2] == 32 && w[1] < bound) f32_id = w[1];
        else if (n.op == 23 && n.len == 4 && f32_id && w[2] == f32_id && w[3] == 2 && w[1] < bound) vec2f_id = w[1];
        else if (n.op == 54) {
            if (first_fn_idx == insts.size()) first_fn_idx = idx;
            in_fn = true;
        } else if (n.op == 56) in_fn = false;
        else if (in_fn) {
            if (n.op == 248 && n.len >= 2) cur_label = w[1];
            else if (n.op == 252 || n.op == 4416 || n.op == 99) has_kill_or_write = true;
            if (n.op == 12 && n.len >= 6 && w[4] == 8) {  // Floor
                if (floor_cnt < 4) floor_ids[floor_cnt] = w[2];
                floor_cnt++;
            } else if (n.op == 87 && n.len >= 5) {  // OpImageSampleImplicitLod
                if (samp_cnt == 0) samp0_label = cur_label;
                if (samp_cnt < 8) samp_idx[samp_cnt] = idx;
                samp_cnt++;
            } else if (n.op == 61 && n.len >= 4 && w[2] < bound) {  // OpLoad
                load_src[w[2]] = w[3];
            } else if (n.op == 62 && n.len >= 3 && w[2] < bound) {  // OpStore
                store_dst[w[2]] = w[1];
            } else if (n.op == 127 && n.len >= 4 && w[2] < bound) {  // OpFNegate
                neg_src[w[2]] = w[3];
            } else if (n.op == 129 && n.len >= 5 && w[2] < bound) {  // OpFAdd
                add_src[w[2]] = {w[3], w[4]};
            } else if (n.op == 80 && n.len == 5 && vec2f_id && w[1] == vec2f_id && w[2] < bound) {  // vec2
                vec2_src[w[2]] = {w[3], w[4]};
            }
        }
    }
    if (!f32_id || !vec2f_id || floor_cnt != 2 || samp_cnt != 4) return false;

    // Locate var_fx and var_fy: Floor(p) -> neg = FNegate(floor) -> f = FAdd(p, neg) -> Store(var_f, f).
    uint32_t var_f[2] = {0, 0};
    for (int k = 0; k < 2; k++) {
        uint32_t fl = floor_ids[k];
        uint32_t neg_id = 0;
        for (uint32_t id = 0; id < bound; id++)
            if (neg_src[id] == fl) { neg_id = id; break; }
        if (!neg_id) return false;
        for (uint32_t id = 0; id < bound; id++) {
            if ((add_src[id].first == neg_id || add_src[id].second == neg_id) && store_dst[id]) {
                var_f[k] = store_dst[id];
                break;
            }
        }
        if (!var_f[k]) return false;
    }

    // Verify the 4 samples form the 2x2 grid (u0,v0), (u1,v0), (u0,v1), (u1,v1) on the same image.
    uint32_t uv_var[4][2] = {};
    uint32_t s_res[4] = {};
    uint32_t s_type[4] = {};
    uint32_t img_var = 0;
    for (int k = 0; k < 4; k++) {
        const uint32_t* w = &in[insts[samp_idx[k]].at];
        s_type[k] = w[1];
        s_res[k] = w[2];
        uint32_t iv = w[3] < bound ? load_src[w[3]] : 0;
        if (k == 0) img_var = iv;
        else if (!iv || iv != img_var) return false;
        uint32_t coord = w[4];
        if (coord >= bound) return false;
        auto [u_id, v_id] = vec2_src[coord];
        if (!u_id || !v_id || u_id >= bound || v_id >= bound) return false;
        uv_var[k][0] = load_src[u_id];
        uv_var[k][1] = load_src[v_id];
        if (!uv_var[k][0] || !uv_var[k][1]) return false;
    }
    uint32_t var_u0 = uv_var[0][0], var_v0 = uv_var[0][1];
    uint32_t var_u1 = uv_var[1][0], var_v1 = uv_var[2][1];
    if (var_u1 == var_u0 || var_v1 == var_v0) return false;
    if (uv_var[1][1] != var_v0 || uv_var[2][0] != var_u0 || uv_var[3][0] != var_u1 || uv_var[3][1] != var_v1)
        return false;

    const bool do_kill = early_alpha_kill && !has_kill_or_write && first_fn_idx < insts.size() && samp0_label != 0;
    bool need_bool = do_kill && !bool_id;
    uint32_t kill_bool = bool_id ? bool_id : (do_kill ? bound++ : 0);
    uint32_t kill_eps = do_kill ? bound++ : 0;
    uint32_t kill_a = do_kill ? bound++ : 0;
    uint32_t kill_cond = do_kill ? bound++ : 0;
    uint32_t kill_blk = do_kill ? bound++ : 0;
    uint32_t cont_blk = do_kill ? bound++ : 0;

    // Emit patched module: compute uv_lin = (u0 + fx*(u1-u0), v0 + fy*(v1-v0)) before sample 0,
    // use uv_lin in sample 0, optionally early-OpKill transparent pixels (s0.a <= 0.002) for SRC_ALPHA blends,
    // and turn samples 1..3 into OpCopyObject(s0_res).
    const uint32_t u0_l = bound++, v0_l = bound++, u1_l = bound++, v1_l = bound++;
    const uint32_t fx_l = bound++, fy_l = bound++;
    const uint32_t du = bound++, dv = bound++, dx = bound++, dy = bound++;
    const uint32_t ul = bound++, vl = bound++, uvl = bound++;
    out.assign(in.begin(), in.begin() + 5);
    out.reserve(in.size() + 96);
    for (size_t idx = 0; idx < insts.size(); idx++) {
        const Inst& n = insts[idx];
        const uint32_t* w = &in[n.at];
        if (do_kill && idx == first_fn_idx) {
            if (need_bool) out.insert(out.end(), {(2u << 16) | 20u, kill_bool});  // OpTypeBool
            const float eps = 0.002f;
            uint32_t eps_bits = 0;
            std::memcpy(&eps_bits, &eps, 4);
            out.insert(out.end(), {(4u << 16) | 43u, f32_id, kill_eps, eps_bits});  // OpConstant 0.002f
        }
        if (idx == samp_idx[0]) {
            out.insert(out.end(), {
                (4u << 16) | 61u, f32_id, u0_l, var_u0,
                (4u << 16) | 61u, f32_id, v0_l, var_v0,
                (4u << 16) | 61u, f32_id, u1_l, var_u1,
                (4u << 16) | 61u, f32_id, v1_l, var_v1,
                (4u << 16) | 61u, f32_id, fx_l, var_f[0],
                (4u << 16) | 61u, f32_id, fy_l, var_f[1],
                (5u << 16) | 131u, f32_id, du, u1_l, u0_l,      // OpFSub
                (5u << 16) | 131u, f32_id, dv, v1_l, v0_l,
                (5u << 16) | 133u, f32_id, dx, fx_l, du,        // OpFMul
                (5u << 16) | 133u, f32_id, dy, fy_l, dv,
                (5u << 16) | 129u, f32_id, ul, u0_l, dx,        // OpFAdd
                (5u << 16) | 129u, f32_id, vl, v0_l, dy,
                (5u << 16) | 80u, vec2f_id, uvl, ul, vl,        // OpCompositeConstruct
            });
            std::vector<uint32_t> s0(w, w + n.len);
            s0[4] = uvl;
            out.insert(out.end(), s0.begin(), s0.end());
            if (do_kill) {
                out.insert(out.end(), {
                    (5u << 16) | 81u, f32_id, kill_a, s_res[0], 3u,                   // OpCompositeExtract .a
                    (5u << 16) | 188u, kill_bool, kill_cond, kill_a, kill_eps,        // OpFOrdLessThanEqual
                    (3u << 16) | 247u, cont_blk, 0u,                                  // OpSelectionMerge
                    (4u << 16) | 250u, kill_cond, kill_blk, cont_blk,                 // OpBranchConditional
                    (2u << 16) | 248u, kill_blk,                                      // OpLabel kill_blk
                    (1u << 16) | 252u,                                                // OpKill
                    (2u << 16) | 248u, cont_blk,                                      // OpLabel cont_blk
                });
            }
        } else if (idx == samp_idx[1] || idx == samp_idx[2] || idx == samp_idx[3]) {
            out.insert(out.end(), {(4u << 16) | 83u, w[1], w[2], s_res[0]});  // OpCopyObject
        } else if (do_kill && n.op == 245) {  // OpPhi: update split block predecessor label
            std::vector<uint32_t> phi(w, w + n.len);
            for (uint32_t k = 4; k < n.len; k += 2)
                if (phi[k] == samp0_label) phi[k] = cont_blk;
            out.insert(out.end(), phi.begin(), phi.end());
        } else {
            out.insert(out.end(), w, w + n.len);
        }
    }
    out[3] = bound;
    return true;
}

bool fs_uses_hw_bilinear(const ShaderInfo* s) {
    if (!s || s->stage != ShaderStage::Fragment) return false;
    if (s->hw_bilinear >= 0) return s->hw_bilinear != 0;
    static const bool clean_on = [] {
        const char* e = std::getenv("NX_CLEAN_SHADERS");
        return e && e[0] == '1';
    }();
    if (clean_on) {
        for (const auto& e : kFastSpvTable)
            if (s->hash == e.hash) {
                s->hw_bilinear = e.hw_linear ? 1 : 0;
                return e.hw_linear;
            }
    }
    static const bool on = [] {
        const char* e = std::getenv("NX_HW_BILINEAR");
        return e && e[0] == '1';
    }();
    if (!on) {
        s->hw_bilinear = 0;
        return false;
    }
    std::vector<uint32_t> dummy;
    bool hit = patch_fs_hw_bilinear(s->spirv, dummy);
    s->hw_bilinear = hit ? 1 : 0;
    return hit;
}

// NX_FS_RELAXED_PRECISION=1: decorate fragment shader color/blend/gradient float arithmetic with RelaxedPrecision
// so Adreno 610 executes it in FP16 (2x ALU throughput, 2x register capacity / wave occupancy), while preserving full
// FP32 for texture-coordinate slices, Floor/Fract/Ceil, FragCoord, bitcasts, and float/int conversions.
// Skips palette-indexed / LUT shaders (>2 Floors or bit-shift/bit-and ops) to prevent 8-bit palette banding.
bool patch_fs_relaxed_precision(const std::vector<uint32_t>& in, std::vector<uint32_t>& out, uint32_t* count_out = nullptr) {
    if (in.size() < 5) return false;
    const uint32_t bound = in[3];
    if (!bound || bound > (1u << 20)) return false;
    std::vector<Inst> insts;
    insts.reserve(in.size() / 4);
    uint32_t floor_cnt = 0;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        uint32_t op = in[i] & 0xffff;
        if (!len || i + len > in.size()) return false;
        if (op == 194 || op == 199) return false;  // ShiftRightLogical / BitwiseAnd: palette/packed shader, keep FP32
        if (op == 12 && len >= 5 && in[i + 4] == 8 && ++floor_cnt > 2) return false;  // >2 Floors: palette LUT shader
        insts.push_back({i, op, len});
        i += len;
    }
    auto is_header = [](uint32_t op) {
        switch (op) {
            case 17: case 10: case 11: case 14: case 15: case 16: case 330:
            case 3: case 4: case 5: case 6: case 7: case 8:
            case 71: case 72: case 73: case 74: case 75: return true;
            default: return false;
        }
    };
    size_t first_type = in.size();
    uint32_t f32_id = 0;
    std::vector<uint8_t> is_f32_type(bound, 0), ptr_fn_f32(bound, 0), has_relaxed(bound, 0), keep_fp32(bound, 0);
    std::vector<uint32_t> ptr_base(bound, 0), def_idx(bound, UINT32_MAX);
    std::vector<std::vector<uint32_t>> var_stores(bound);
    bool in_fn = false;
    for (size_t idx = 0; idx < insts.size(); idx++) {
        const Inst& n = insts[idx];
        const uint32_t* w = &in[n.at];
        if (first_type == in.size() && !is_header(n.op)) first_type = n.at;
        if (n.op == 71 && n.len >= 3 && w[1] < bound) {  // OpDecorate
            if (w[2] == 0) has_relaxed[w[1]] = 1;        // RelaxedPrecision
            if (n.len >= 4 && w[2] == 11 && w[3] == 15) keep_fp32[w[1]] = 1;  // BuiltIn FragCoord
        } else if (n.op == 22 && n.len == 3 && w[2] == 32 && w[1] < bound) {  // OpTypeFloat 32
            f32_id = w[1];
            is_f32_type[w[1]] = 1;
        } else if (n.op == 23 && n.len == 4 && f32_id && w[2] == f32_id && w[1] < bound) {  // OpTypeVector f32
            is_f32_type[w[1]] = 1;
        } else if (n.op == 32 && n.len == 4 && w[1] < bound && w[3] < bound) {  // OpTypePointer
            if (w[2] == 7 && is_f32_type[w[3]]) ptr_fn_f32[w[1]] = 1;  // Function storage class
        } else if (n.op == 54) {
            in_fn = true;
        } else if (n.op == 56) {
            in_fn = false;
        } else if (n.op == 59 && n.len >= 4 && w[2] < bound) {  // OpVariable
            ptr_base[w[2]] = w[2];
            if (in_fn) def_idx[w[2]] = uint32_t(idx);
        } else if (in_fn) {
            if ((n.op == 65 || n.op == 66) && n.len >= 4 && w[2] < bound && w[3] < bound) {  // AccessChain
                ptr_base[w[2]] = ptr_base[w[3]] ? ptr_base[w[3]] : w[3];
                def_idx[w[2]] = uint32_t(idx);
            } else if (n.op == 62 && n.len >= 3 && w[1] < bound && w[2] < bound) {  // OpStore
                uint32_t base = ptr_base[w[1]] ? ptr_base[w[1]] : w[1];
                if (base < bound) var_stores[base].push_back(w[2]);
            } else if (n.len >= 3 && w[2] < bound && n.op != 248 && n.op != 249 && n.op != 250 && n.op != 251 &&
                       n.op != 252 && n.op != 253 && n.op != 246 && n.op != 247) {
                def_idx[w[2]] = uint32_t(idx);
            }
        }
    }
    if (!f32_id || first_type == in.size()) return false;

    std::vector<uint32_t> wl;
    auto mark = [&](uint32_t id) {
        if (id < bound && !keep_fp32[id]) {
            keep_fp32[id] = 1;
            wl.push_back(id);
        }
    };
    for (uint32_t id = 0; id < bound; id++)
        if (keep_fp32[id]) wl.push_back(id);

    in_fn = false;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op == 54) { in_fn = true; continue; }
        if (n.op == 56) { in_fn = false; continue; }
        if (!in_fn) continue;
        if ((n.op >= 87 && n.op <= 91) || n.op == 95 || n.op == 96) {
            if (n.len >= 5) mark(w[4]);  // texture coordinate
            for (uint32_t k = 6; k < n.len; k++) mark(w[k]);  // lod/bias/grad/offset operands
        } else if (n.op == 124 || n.op == 109 || n.op == 110 || n.op == 111 || n.op == 112) {
            if (n.len >= 4) { mark(w[2]); mark(w[3]); }  // bitcasts & int<->float conversions
        } else if (n.op == 12 && n.len >= 5) {
            uint32_t ext = w[4];
            if (ext == 1 || ext == 2 || ext == 3 || ext == 8 || ext == 9 || ext == 10) {  // Round/Trunc/Floor/Ceil/Fract
                mark(w[2]);
                for (uint32_t k = 5; k < n.len; k++) mark(w[k]);
            }
        }
    }
    while (!wl.empty()) {
        uint32_t id = wl.back();
        wl.pop_back();
        for (uint32_t v : var_stores[id]) mark(v);
        if (def_idx[id] == UINT32_MAX) continue;
        const Inst& n = insts[def_idx[id]];
        const uint32_t* w = &in[n.at];
        if ((n.op >= 87 && n.op <= 91) || n.op == 95 || n.op == 96) continue;  // stop at texture fetches
        if (n.op == 61 && n.len >= 4) {  // OpLoad
            mark(w[3]);
            if (w[3] < bound && ptr_base[w[3]]) mark(ptr_base[w[3]]);
        } else if (n.op == 65 || n.op == 66) {  // AccessChain
            if (n.len >= 4) {
                mark(w[3]);
                if (w[3] < bound && ptr_base[w[3]]) mark(ptr_base[w[3]]);
            }
        } else if (n.op == 12 && n.len >= 5) {  // ExtInst
            for (uint32_t k = 5; k < n.len; k++) mark(w[k]);
        } else if (n.op == 245) {  // OpPhi: (val, block) pairs
            for (uint32_t k = 3; k + 1 < n.len; k += 2) mark(w[k]);
        } else if (n.op == 79 && n.len >= 5) {  // VectorShuffle
            mark(w[3]); mark(w[4]);
        } else if (n.op == 81 && n.len >= 4) {  // CompositeExtract
            mark(w[3]);
        } else if (n.op == 82 && n.len >= 5) {  // CompositeInsert
            mark(w[3]); mark(w[4]);
        } else if (n.op != 59) {
            for (uint32_t k = 3; k < n.len; k++) mark(w[k]);
        }
    }

    auto relaxable_ext = [](uint32_t ext) {
        switch (ext) {
            case 4: case 6: case 13: case 14: case 26: case 27: case 28: case 29: case 30:
            case 31: case 32: case 37: case 40: case 43: case 46: case 48: case 49: case 50:
            case 66: case 67: case 68: case 69: case 79: case 80: case 81: return true;
            default: return false;
        }
    };
    auto relaxable_op = [&](const Inst& n, const uint32_t* w) -> bool {
        if (n.op == 59 && n.len >= 4 && w[3] == 7 && w[1] < bound && ptr_fn_f32[w[1]]) return true;
        if (n.len < 3 || w[1] >= bound || !is_f32_type[w[1]]) return false;
        switch (n.op) {
            case 61: case 79: case 80: case 81: case 82:
            case 87: case 88: case 89: case 90: case 91:
            case 127: case 129: case 131: case 133: case 136: case 139: case 141: case 142: case 148:
            case 169: case 245:
                return true;
            case 12: return n.len >= 5 && relaxable_ext(w[4]);
            default: return false;
        }
    };

    std::vector<uint32_t> decs;
    uint32_t added = 0;
    in_fn = false;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op == 54) { in_fn = true; continue; }
        if (n.op == 56) { in_fn = false; continue; }
        if (!in_fn || n.len < 3) continue;
        uint32_t id = w[2];
        if (id >= bound || keep_fp32[id] || has_relaxed[id]) continue;
        if (!relaxable_op(n, w)) continue;
        has_relaxed[id] = 1;
        decs.push_back((3u << 16) | 71u);  // OpDecorate <id> RelaxedPrecision
        decs.push_back(id);
        decs.push_back(0u);
        added++;
    }
    if (!added) return false;
    out.clear();
    out.reserve(in.size() + decs.size());
    out.insert(out.end(), in.begin(), in.begin() + first_type);
    out.insert(out.end(), decs.begin(), decs.end());
    out.insert(out.end(), in.begin() + first_type, in.end());
    if (count_out) *count_out = added;
    return true;
}

// NX_ZERO_ALPHA_DISCARD=1: for single-target alpha-blended passes without depth/stencil writes, emit OpKill before
// OpReturn when the output fragment is a mathematical blend no-op (mode 1: SRC_ALPHA/1-SRC_ALPHA and out.a <= 0.002;
// mode 2: ONE/1-SRC_ALPHA and dot(out,out) <= 4e-6). Avoids ROP blend read-modify-write on 70-85% empty parallax/VFX px.
bool patch_fs_zero_discard(const std::vector<uint32_t>& in, uint8_t mode, std::vector<uint32_t>& out) {
    if (in.size() < 5 || (mode != 1 && mode != 2)) return false;
    uint32_t bound = in[3];
    if (!bound || bound > (1u << 20)) return false;
    std::vector<Inst> insts;
    insts.reserve(in.size() / 4);
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        insts.push_back({i, in[i] & 0xffff, len});
        i += len;
    }
    uint32_t f32_id = 0, v4f_id = 0, bool_id = 0, ptr_out_v4f = 0;
    uint32_t out_var = 0, out_count = 0, ret_count = 0;
    size_t first_fn_idx = insts.size();
    std::map<uint32_t, uint32_t> loc;
    bool in_fn = false;
    for (size_t idx = 0; idx < insts.size(); idx++) {
        const Inst& n = insts[idx];
        const uint32_t* w = &in[n.at];
        if (n.op == 71 && n.len >= 4 && w[2] == 30) loc[w[1]] = w[3];
        else if (n.op == 20 && n.len == 2) bool_id = w[1];
        else if (n.op == 22 && n.len == 3 && w[2] == 32) f32_id = w[1];
        else if (n.op == 23 && n.len == 4 && f32_id && w[2] == f32_id && w[3] == 4) v4f_id = w[1];
        else if (n.op == 32 && n.len == 4 && w[2] == 3 && v4f_id && w[3] == v4f_id) ptr_out_v4f = w[1];
        else if (n.op == 59 && n.len >= 4 && w[3] == 3 && !in_fn) {
            out_count++;
            if (w[1] == ptr_out_v4f && loc.count(w[2]) && loc[w[2]] == 0) out_var = w[2];
        } else if (n.op == 54) {
            if (first_fn_idx == insts.size()) first_fn_idx = idx;
            in_fn = true;
        } else if (n.op == 56) in_fn = false;
        else if (in_fn) {
            if (n.op == 252 || n.op == 4416 || n.op == 99) return false;  // already kills or writes image
            if (n.op == 253) ret_count++;
        }
    }
    if (!f32_id || !v4f_id || !out_var || out_count != 1 || !ret_count || first_fn_idx == insts.size()) return false;

    const bool need_bool = (bool_id == 0);
    if (need_bool) bool_id = bound++;
    const uint32_t eps_id = bound++;
    const float eps = (mode == 1) ? 0.002f : 4.0e-6f;
    uint32_t eps_bits = 0;
    std::memcpy(&eps_bits, &eps, 4);

    out.assign(in.begin(), in.begin() + 5);
    out.reserve(in.size() + ret_count * 24 + 16);
    in_fn = false;
    for (size_t idx = 0; idx < insts.size(); idx++) {
        const Inst& n = insts[idx];
        const uint32_t* w = &in[n.at];
        if (idx == first_fn_idx) {
            if (need_bool) out.insert(out.end(), {(2u << 16) | 20u, bool_id});
            out.insert(out.end(), {(4u << 16) | 43u, f32_id, eps_id, eps_bits});
        }
        if (n.op == 54) in_fn = true;
        else if (n.op == 56) in_fn = false;
        if (in_fn && n.op == 253) {
            const uint32_t val = bound++, metric = bound++, cond = bound++, kill_blk = bound++, cont_blk = bound++;
            out.insert(out.end(), {(4u << 16) | 61u, v4f_id, val, out_var});  // OpLoad outColor
            if (mode == 1)
                out.insert(out.end(), {(5u << 16) | 81u, f32_id, metric, val, 3u});  // OpCompositeExtract .a
            else
                out.insert(out.end(), {(5u << 16) | 148u, f32_id, metric, val, val});  // OpDot(out, out)
            out.insert(out.end(), {
                (5u << 16) | 188u, bool_id, cond, metric, eps_id,    // OpFOrdLessThanEqual
                (3u << 16) | 247u, cont_blk, 0u,                     // OpSelectionMerge
                (4u << 16) | 250u, cond, kill_blk, cont_blk,         // OpBranchConditional
                (2u << 16) | 248u, kill_blk,                         // OpLabel kill_blk
                (1u << 16) | 252u,                                   // OpKill
                (2u << 16) | 248u, cont_blk,                         // OpLabel cont_blk
            });
        }
        out.insert(out.end(), w, w + n.len);
    }
    out[3] = bound;
    return true;
}

std::vector<uint32_t> patched_spirv(const ShaderInfo* s, const uint8_t* kinds, uint32_t unwritten, bool* int_inputs,
                                    uint8_t fs_discard) {
    static const bool clean_shaders = [] {
        const char* e = std::getenv("NX_CLEAN_SHADERS");
        return e && e[0] == '1';
    }();
    static const bool fast_early_discard = [] {
        const char* e = std::getenv("NX_FAST_EARLY_DISCARD");
        return e && e[0] == '1';
    }();
    std::vector<uint32_t> code;
    bool using_glsl_fast = false;
    if (clean_shaders && s &&
        (s->stage == ShaderStage::Fragment || (s->stage == ShaderStage::Vertex && !kinds))) {
        for (const auto& e : kFastSpvTable) {
            if (s->hash == e.hash) {
                const uint32_t* w = e.words;
                size_t cnt = e.count;
                uint8_t used_d = 0;
                if (fast_early_discard && fs_discard == 1 && e.words_d1 && e.count_d1) {
                    w = e.words_d1;
                    cnt = e.count_d1;
                    used_d = 1;
                } else if (fast_early_discard && fs_discard == 2 && e.words_d2 && e.count_d2) {
                    w = e.words_d2;
                    cnt = e.count_d2;
                    used_d = 2;
                }
                code.assign(w, w + cnt);
                using_glsl_fast = e.is_glsl;
                if (e.hw_linear) s->hw_bilinear = 1;
                static std::set<std::pair<std::string, uint8_t>> logged_clean;
                if (logged_clean.insert({s->hash, used_d}).second)
                    log("nvn/vk: shader %s: using %s fast path (%zu words%s%s)", s->hash.c_str(),
                        e.is_glsl ? "clean pure-SSA FP16" : "SSA-optimized", cnt, e.hw_linear ? ", HW linear" : "",
                        used_d == 1 ? ", early-discard-a" : (used_d == 2 ? ", early-discard-rgba" : ""));
                if (using_glsl_fast) {
                    if (int_inputs) *int_inputs = false;
                    return code;
                }
                break;
            }
        }
    }
    if (code.empty()) code = s->spirv;
    std::vector<uint32_t> next;  // each pass reads `code` and leaves its result in `next`
    if (strip_interlock(code, next)) code.swap(next);
    bool is_int = kinds && patch_int_inputs(code, kinds, next);
    if (is_int) code.swap(next);
    if (int_inputs) *int_inputs = is_int;
    if (s->stage == ShaderStage::Compute && s->control.shared_size &&
        resize_shared_memory(code, s->control.shared_size, next)) {
        code.swap(next);
        log("nvn/vk: shader %s: shared memory declared as %u bytes", s->hash.c_str(), s->control.shared_size);
    }
    if (unwritten) {
        bool ok = default_unwritten_inputs(code, unwritten, next);
        if (ok) code.swap(next);
        log("nvn/vk: shader %s: inputs %#x not written by the vertex stage%s", s->hash.c_str(), unwritten,
            ok ? " read (0, 0, 0, 1)" : ", left as they are");
    }
    if (clamp_uniform_indices(code, next, nullptr)) code.swap(next);
    static const bool zero_outputs = [] {  // NX_ZERO_VS_OUTPUTS=0 turns it off (1 turns it on for MoltenVK, not tried)
        const char* e = std::getenv("NX_ZERO_VS_OUTPUTS");
#if defined(__APPLE__)
        return e && e[0] == '1';
#else
        return !(e && e[0] == '0');
#endif
    }();
    if (zero_outputs && s->stage == ShaderStage::Vertex && zero_vertex_outputs(code, next)) code.swap(next);
    static const bool invariant = [] {
        const char* e = std::getenv("NX_INVARIANT");  // off by default: it did not change the Intel silhouettes
        return e && std::atoi(e) != 0;
    }();
    if (invariant && s->stage == ShaderStage::Vertex && make_position_invariant(code, next)) code.swap(next);
    static const bool fc = [] {
        const char* e = std::getenv("NX_FLOAT_CONTROLS");
        return e && std::atoi(e) != 0;
    }();
    if (fc && s->stage != ShaderStage::Compute && preserve_inf_nan(code, next)) code.swap(next);
    static const bool hw_bilin = [] {
        const char* e = std::getenv("NX_HW_BILINEAR");
        return e && e[0] == '1';
    }();
    static const bool zero_discard = [] {
        const char* e = std::getenv("NX_ZERO_ALPHA_DISCARD");
        return e && e[0] == '1';
    }();
    if (hw_bilin && s->stage == ShaderStage::Fragment) {
        const bool early_kill = zero_discard && fs_discard == 1;
        if (patch_fs_hw_bilinear(code, next, early_kill)) {
            code.swap(next);
            s->hw_bilinear = 1;
            static int logged = 0;
            if (logged++ < 20)
                log("nvn/vk: shader %s: collapsed 4-tap manual bilinear to 1-tap HW linear%s", s->hash.c_str(),
                    early_kill ? " + early alpha-kill" : "");
        }
    }
    static const bool fs_relaxed = [] {
        const char* e = std::getenv("NX_FS_RELAXED_PRECISION");
        return e && e[0] == '1';
    }();
    if (fs_relaxed && s->stage == ShaderStage::Fragment) {
        uint32_t n = 0;
        if (patch_fs_relaxed_precision(code, next, &n)) {
            code.swap(next);
            static int logged = 0;
            if (logged++ < 12) log("nvn/vk: shader %s: RelaxedPrecision on %u fragment ops", s->hash.c_str(), n);
        }
    }
    if (zero_discard && s->stage == ShaderStage::Fragment && fs_discard) {
        if (patch_fs_zero_discard(code, fs_discard, next)) {
            code.swap(next);
            static int logged = 0;
            if (logged++ < 12)
                log("nvn/vk: shader %s: zero-contribution OpKill (mode %u)", s->hash.c_str(), unsigned(fs_discard));
        }
    }
    return code;
}

uint64_t dynamic_uniform_bindings(const ShaderInfo* s) {
    if (s->masks_known) return s->dynamic_uniforms;
    static std::mutex lock;
    static std::map<const ShaderInfo*, uint64_t> cache;
    std::lock_guard lk(lock);
    auto it = cache.find(s);
    if (it != cache.end()) return it->second;
    std::vector<uint32_t> unused;
    uint64_t mask = 0;
    clamp_uniform_indices(s->spirv, unused, &mask);
    return cache[s] = mask;
}

static void ensure_uniform_bounds(const ShaderInfo* s) {
    if (!s || s->ubo_max_ready) return;
    for (uint32_t k = 0; k < 64; k++) {
        s->ubo_min_bytes[k] = 0u;
        s->ubo_max_bytes[k] = 0x10000u;
        s->ubo_pack[k] = {};
    }
    static const bool clean_shaders = [] {
        const char* e = std::getenv("NX_CLEAN_SHADERS");
        return e && e[0] == '1';
    }();
    const uint32_t* words = s->spirv.data();
    size_t count = s->spirv.size();
    bool is_clean_glsl = false;
    uint32_t shift_b4 = 0, shift_b22 = 0;
    UboPack pack_b4{}, pack_b22{};
    if (clean_shaders) {
        for (const auto& e : kFastSpvTable) {
            if (s->hash == e.hash && e.is_glsl && e.words && e.count >= 5) {
                words = e.words;
                count = e.count;
                is_clean_glsl = true;
                shift_b4 = e.ubo_shift_b4;
                shift_b22 = e.ubo_shift_b22;
                pack_b4 = {e.pack_b4[0], e.pack_b4[1], e.pack_b4[2], e.pack_b4[3]};
                pack_b22 = {e.pack_b22[0], e.pack_b22[1], e.pack_b22[2], e.pack_b22[3]};
                break;
            }
        }
    }
    if (count >= 5) {
        std::map<uint32_t, uint32_t> bind_of, set_of, const_int;
        std::map<uint32_t, bool> int32_type, uniform_var;
        uint32_t max_idx[64] = {};
        bool touched[64] = {};
        bool dynamic[64] = {};
        for (size_t i = 5; i < count;) {
            uint32_t len = words[i] >> 16, op = words[i] & 0xffff;
            if (!len || i + len > count) break;
            const uint32_t* w = &words[i];
            if (op == 71 && len >= 4 && w[2] == 33) bind_of[w[1]] = w[3];
            else if (op == 71 && len >= 4 && w[2] == 34) set_of[w[1]] = w[3];
            else if (op == 21 && len == 4 && w[2] == 32) int32_type[w[1]] = true;
            else if (op == 43 && len == 4 && int32_type.count(w[1])) const_int[w[2]] = w[3];
            else if (op == 59 && len >= 4 && w[3] == 2) uniform_var[w[2]] = true;
            else if ((op == 65 || op == 66) && len >= 5 && uniform_var.count(w[3])) {
                if (set_of[w[3]] == 0 && bind_of.count(w[3]) && bind_of[w[3]] < 64) {
                    uint32_t b = bind_of[w[3]];
                    touched[b] = true;
                    auto m0 = const_int.find(w[4]);
                    if (len < 6 || m0 == const_int.end() || m0->second != 0) {
                        dynamic[b] = true;
                    } else if (auto ci = const_int.find(w[5]); ci != const_int.end() && ci->second < 4096) {
                        if (ci->second > max_idx[b]) max_idx[b] = ci->second;
                    } else if (is_clean_glsl && b == 22) {
                        // All clean GLSL palette shaders clamp dynamic fp_c3 indices to (195 - shift_vec4) + [0..255].
                        const uint32_t pal_max = 450u - (shift_b22 >> 4);
                        if (pal_max > max_idx[b]) max_idx[b] = pal_max;
                    } else {
                        dynamic[b] = true;
                    }
                }
            } else if (op == 61 || op == 62 || op == 63 || op == 57 || op == 83 || op == 67) {
                for (uint32_t k = 1; k < len; k++) {
                    if (uniform_var.count(w[k]) && set_of[w[k]] == 0 && bind_of.count(w[k]) && bind_of[w[k]] < 64)
                        dynamic[bind_of[w[k]]] = true;
                }
            }
            i += len;
        }
        if (shift_b4) s->ubo_min_bytes[4] = shift_b4;
        if (shift_b22) s->ubo_min_bytes[22] = shift_b22;
        if (pack_b4.len0) s->ubo_pack[4] = pack_b4;
        if (pack_b22.len0) s->ubo_pack[22] = pack_b22;
        for (uint32_t k = 0; k < 64; k++) {
            if (touched[k] && !dynamic[k]) {
                uint32_t bytes = s->ubo_min_bytes[k] + (max_idx[k] + 1u) * 16u;
                s->ubo_max_bytes[k] = std::min<uint32_t>(0x10000u, std::max<uint32_t>(s->ubo_min_bytes[k] + 256u, bytes));
            }
        }
    }
    s->ubo_max_ready = true;
}

uint32_t uniform_min_bytes(const ShaderInfo* s, uint32_t binding) {
    if (!s || binding >= 64) return 0u;
    ensure_uniform_bounds(s);
    return s->ubo_min_bytes[binding];
}

uint32_t uniform_max_bytes(const ShaderInfo* s, uint32_t binding) {
    if (!s || binding >= 64) return 0x10000u;
    ensure_uniform_bounds(s);
    return s->ubo_max_bytes[binding];
}

UboPack uniform_pack(const ShaderInfo* s, uint32_t binding) {
    if (!s || binding >= 64) return {};
    ensure_uniform_bounds(s);
    return s->ubo_pack[binding];
}

// Bindings (set 0..1, binding < 64) of storage buffers the shader writes: OpStore or an atomic through a pointer into
// them. Compute results are copied back to guest memory after the submit only for these, and a submit with
// write-backs is waited for before the next replay (NX_ASYNC_GPU): read-only storage counted too (DEBUG.md #32).
uint64_t written_storage_bindings(const ShaderInfo* s) {
    if (s->masks_known) return s->written_storage;
    static std::mutex lock;
    static std::map<const ShaderInfo*, uint64_t> cache;
    std::lock_guard lk(lock);
    if (auto it = cache.find(s); it != cache.end()) return it->second;
    const std::vector<uint32_t>& in = s->spirv;
    std::map<uint32_t, uint32_t> binding, base;  // variable -> binding; pointer -> the variable it points into
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16, op = in[i] & 0xffff;
        if (!len || i + len > in.size()) break;
        const uint32_t* w = &in[i];
        if (op == 71 && len >= 4 && w[2] == 33) binding[w[1]] = w[3];  // OpDecorate Binding
        if (op == 59 && len >= 4) base[w[2]] = w[2];                    // OpVariable
        if ((op == 65 || op == 66 || op == 67) && len >= 4 && base.count(w[3])) base[w[2]] = base[w[3]];
        i += len;
    }
    uint64_t mask = 0;
    auto mark = [&](uint32_t ptr) {
        auto b = base.find(ptr);
        if (b == base.end()) mask = ~0ull;  // a pointer not traced to a variable: assume every binding is written
        else if (binding.count(b->second) && binding[b->second] < 64) mask |= 1ull << binding[b->second];
    };
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16, op = in[i] & 0xffff;
        if (!len || i + len > in.size()) break;
        const uint32_t* w = &in[i];
        if ((op == 62 || op == 63 || op == 228) && len >= 3) mark(w[1]);  // OpStore, OpCopyMemory, OpAtomicStore
        else if (((op >= 229 && op <= 242) || op == 5614 || op == 5615 || op == 6035) && len >= 4)
            mark(w[3]);  // read-modify-write atomics (float ones too)
        i += len;
    }
    return cache[s] = mask;
}

// Bindings (set 3, binding < 64) of storage images / storage texel buffers the shader actually writes:
// OpImageWrite or OpImageTexelPointer (for atomics). Read-only StorageTexelBuffers do not need write-back.
uint64_t written_image_bindings(const ShaderInfo* s) {
    static std::mutex lock;
    static std::map<const ShaderInfo*, uint64_t> cache;
    std::lock_guard lk(lock);
    if (auto it = cache.find(s); it != cache.end()) return it->second;
    const std::vector<uint32_t>& in = s->spirv;
    std::map<uint32_t, uint32_t> binding, dset, base, loaded_from;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16, op = in[i] & 0xffff;
        if (!len || i + len > in.size()) break;
        const uint32_t* w = &in[i];
        if (op == 71 && len >= 4 && w[2] == 33) binding[w[1]] = w[3];  // OpDecorate Binding
        if (op == 71 && len >= 4 && w[2] == 34) dset[w[1]] = w[3];     // OpDecorate DescriptorSet
        if (op == 59 && len >= 4) base[w[2]] = w[2];                    // OpVariable
        if ((op == 65 || op == 66) && len >= 4 && base.count(w[3])) base[w[2]] = base[w[3]];  // AccessChain
        if (op == 61 && len >= 4 && base.count(w[3])) loaded_from[w[2]] = base[w[3]];         // OpLoad
        i += len;
    }
    uint64_t mask = 0;
    auto mark_var = [&](uint32_t var) {
        auto ds = dset.find(var);
        if (ds != dset.end() && ds->second != 3) return;
        auto b = binding.find(var);
        if (b == binding.end()) mask = ~0ull;
        else if (b->second < 64) mask |= 1ull << b->second;
    };
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16, op = in[i] & 0xffff;
        if (!len || i + len > in.size()) break;
        const uint32_t* w = &in[i];
        if (op == 99 && len >= 4) {  // OpImageWrite: w[1] is loaded image
            auto it = loaded_from.find(w[1]);
            if (it == loaded_from.end()) mask = ~0ull;
            else mark_var(it->second);
        } else if (op == 67 && len >= 5) {  // OpImageTexelPointer: w[3] is pointer to image variable
            auto it = base.find(w[3]);
            if (it == base.end()) mask = ~0ull;
            else mark_var(it->second);
        }
        i += len;
    }
    return cache[s] = mask;
}

}  // namespace nx::nvn
