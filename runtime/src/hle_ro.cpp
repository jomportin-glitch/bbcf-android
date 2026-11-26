// nn::ro (runtime-loaded NROs). The only NRO Hades ships is the Epic Online Services SDK (romfs:/nro/
// EOSSDK-Switch-Shipping.nro), used for online features. It is not recompiled: loading reports failure and the
// game carries on offline.
#include <cstdlib>
#include <cstring>
#include <nx/runtime.h>

namespace nx {

namespace {

constexpr uint32_t kRoNotLoaded = (2u << 9) | 22u;  // ro module 22

void ro_ok(CPU& c) { c.x[0] = 0; }

void GetBufferSize(CPU& c) {  // (size_t* out, const void* nro)
    st<uint64_t>(c.x[0], 0x1000);
    c.x[0] = 0;
}

void LoadModule(CPU& c) {
    const char* ok = std::getenv("NX_RO_STUB_OK");
    if (ok && ok[0] == '1') {
        log("nn::ro::LoadModule(mod=%llx, nro=%llx, buf=%llx, sz=%llx): stubbing success (NX_RO_STUB_OK=1)",
            (unsigned long long)c.x[0], (unsigned long long)c.x[1], (unsigned long long)c.x[2],
            (unsigned long long)c.x[3]);
        if (c.x[0]) std::memset(reinterpret_cast<void*>(c.x[0]), 0, 0x20);
        c.x[0] = 0;
        return;
    }
    log("nn::ro::LoadModule: NRO not supported (EOS SDK); reporting failure");
    c.x[0] = kRoNotLoaded;
}

void LookupModuleSymbol(CPU& c) {  // (uintptr_t* out, const Module* mod, const char* name)
    const char* name = reinterpret_cast<const char*>(c.x[2]);
    if (!name) {
        c.x[0] = kRoNotLoaded;
        return;
    }
    uint64_t addr = hle_lookup(name) ? hle_address(name) : find_symbol(name);
    if (!addr) {
        const char* ok = std::getenv("NX_RO_STUB_OK");
        if (ok && ok[0] == '1') {
            log("nn::ro::LookupModuleSymbol(%s) -> stub thunk", name);
            addr = hle_address(name);
        }
    }
    if (addr) {
        if (c.x[0]) st<uint64_t>(c.x[0], addr);
        c.x[0] = 0;
    } else {
        log("nn::ro::LookupModuleSymbol(%s) -> not found", name);
        c.x[0] = kRoNotLoaded;
    }
}

}  // namespace

NX_HLE("_ZN2nn2ro10InitializeEv", ro_ok);
NX_HLE("_ZN2nn2ro8FinalizeEv", ro_ok);
NX_HLE("_ZN2nn2ro18RegisterModuleInfoEPNS0_16RegistrationInfoEPKv", ro_ok);
NX_HLE("_ZN2nn2ro20UnregisterModuleInfoEPNS0_16RegistrationInfoE", ro_ok);
NX_HLE("_ZN2nn2ro13GetBufferSizeEPmPKv", GetBufferSize);
NX_HLE("_ZN2nn2ro10LoadModuleEPNS0_6ModuleEPKvPvmib", LoadModule);
NX_HLE("_ZN2nn2ro12UnloadModuleEPNS0_6ModuleE", ro_ok);
NX_HLE("_ZN2nn2ro18LookupModuleSymbolEPmPKNS0_6ModuleEPKc", LookupModuleSymbol);

}  // namespace nx
