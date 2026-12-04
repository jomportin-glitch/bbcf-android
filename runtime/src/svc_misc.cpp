// Small services that only need to answer "yes, fine": parental controls, add-on content, logging, power.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

#include <nx/cpu.h>
#include <nx/game.h>
#include <nx/runtime.h>

#include "game_image.h"
#include "ipc.h"
#include "platform.h"

namespace nx {

namespace {

std::vector<int> list_installed_aocs() {
    if (const nxi::GameImage* img = game_image()) return img->aoc_indices();
    std::vector<int> out;
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::u8path(plat::data_root()) / "extract" / "aoc";
    if (std::filesystem::is_directory(dir, ec)) {
        for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
            if (!e.is_directory(ec)) continue;
            auto u8 = e.path().filename().u8string();
            std::string name(u8.begin(), u8.end());
            char* end = nullptr;
            long v = std::strtol(name.c_str(), &end, 10);
            if (end && *end == '\0' && v > 0 && v < 0x800) out.push_back(int(v));
        }
        std::sort(out.begin(), out.end());
    }
    return out;
}

uint64_t aoc_base_id_for(uint64_t app_id = 0) {
    if (!app_id) {
        if (const nxi::GameImage* img = game_image()) app_id = img->title_id();
        else app_id = game::kInfo.program_id;
    }
    return (app_id & ~0xFFFull) + 0x1000ull;
}

std::shared_ptr<Service> make(const char* name, std::function<void(Service&)> setup = {}) {
    auto s = std::make_shared<Service>(name);
    if (setup) setup(*s);
    return s;
}

std::shared_ptr<Service> parental_control() {
    return make("IParentalControlService", [](Service& s) {
        s.cmds[1403] = [](IpcCtx& c) { c.push<uint8_t>(0); return 0u; };  // IsRestrictionEnabled
        s.cmds[1001] = [](IpcCtx&) { return 0u; };                          // CheckFreeCommunicationPermission
    });
}

void pctl(Service& s) {
    s.cmds[0] = [](IpcCtx& c) { c.push_object(parental_control()); return 0u; };  // CreateService
    s.cmds[1] = [](IpcCtx& c) { c.push_object(parental_control()); return 0u; };  // CreateServiceWithoutInitialize
}

ServiceRegistrar r_pctl("pctl", [] { return make("pctl", pctl); });
ServiceRegistrar r_pctl_s("pctl:s", [] { return make("pctl:s", pctl); });
ServiceRegistrar r_pctl_a("pctl:a", [] { return make("pctl:a", pctl); });
ServiceRegistrar r_pctl_r("pctl:r", [] { return make("pctl:r", pctl); });

static uint64_t read_uleb128(const uint8_t*& p, const uint8_t* end) {
    uint64_t v = 0;
    for (int shift = 0; p < end && shift < 64; shift += 7) {
        uint8_t b = *p++;
        v |= uint64_t(b & 0x7fu) << shift;
        if (!(b & 0x80u)) break;
    }
    return v;
}

ServiceRegistrar r_lm("lm", [] {
    return make("lm", [](Service& s) {
        s.cmds[0] = [](IpcCtx& c) {  // OpenLogger
            c.push_object(make("ILogger", [](Service& l) {
                l.cmds[0] = [](IpcCtx& lc) {  // Log
                    auto b = lc.in_buf(0);
                    if (!b.addr || b.size < 24) return 0u;
                    const uint8_t* raw = reinterpret_cast<const uint8_t*>(b.addr);
                    uint32_t payload_sz = 0;
                    std::memcpy(&payload_sz, raw + 20, 4);
                    const uint8_t* p = raw + 24;
                    const uint8_t* end = raw + std::min<size_t>(b.size, 24u + size_t(payload_sz));
                    std::string msg, file, func, mod;
                    uint32_t line = 0;
                    while (p < end) {
                        uint64_t key = read_uleb128(p, end);
                        uint64_t sz = read_uleb128(p, end);
                        if (sz > size_t(end - p)) break;
                        if (key == 2) msg.assign(reinterpret_cast<const char*>(p), size_t(sz));
                        else if (key == 3 && sz >= 4) std::memcpy(&line, p, 4);
                        else if (key == 4) file.assign(reinterpret_cast<const char*>(p), size_t(sz));
                        else if (key == 5) func.assign(reinterpret_cast<const char*>(p), size_t(sz));
                        else if (key == 6) mod.assign(reinterpret_cast<const char*>(p), size_t(sz));
                        p += sz;
                    }
                    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r')) msg.pop_back();
                    if (!msg.empty())
                        log("[lm %s:%u %s] %s", file.empty() ? mod.c_str() : file.c_str(), line, func.c_str(),
                            msg.c_str());
                    return 0u;
                };
                l.cmds[1] = [](IpcCtx&) { return 0u; };  // SetDestination
            }));
            return 0u;
        };
    });
});

ServiceRegistrar r_apm("apm", [] {
    return make("apm", [](Service& s) {
        s.cmds[0] = [](IpcCtx& c) { c.push_object(make("ISession")); return 0u; };  // OpenSession
        s.cmds[1] = [](IpcCtx& c) {  // GetPerformanceMode: boost (docked), normal with NX_HANDHELD (svc_am.cpp)
            c.push<uint32_t>(std::getenv("NX_HANDHELD") ? 0 : 1);
            return 0u;
        };
    });
});

ServiceRegistrar r_aoc("aoc:u", [] {
    return make("aoc:u", [](Service& s) {
        auto write_list = [](IpcCtx& c, uint32_t offset, uint32_t count) -> uint32_t {
            auto aocs = list_installed_aocs();
            auto out = c.out_buf(0);
            uint32_t cap = std::min<uint32_t>(count, uint32_t(out.size / 4));
            uint32_t written = 0;
            if (out.addr && offset < aocs.size()) {
                for (uint32_t i = 0; i < cap && offset + i < aocs.size(); i++) {
                    st<int32_t>(out.addr + uint64_t(i) * 4, int32_t(aocs[offset + i]));
                    written++;
                }
            }
            log("aoc:u ListAddOnContent(offset=%u, count=%u) -> %u (of %zu)", offset, count, written, aocs.size());
            c.push<uint32_t>(written);
            return 0u;
        };
        s.cmds[0] = [](IpcCtx& c) {  // CountAddOnContentByApplicationId
            auto aocs = list_installed_aocs();
            log("aoc:u CountAddOnContentByApplicationId -> %zu", aocs.size());
            c.push<uint32_t>(uint32_t(aocs.size()));
            return 0u;
        };
        s.cmds[1] = [write_list](IpcCtx& c) {  // ListAddOnContentByApplicationId(offset, count, app_id)
            return write_list(c, c.arg<uint32_t>(0), c.arg<uint32_t>(4));
        };
        s.cmds[2] = [](IpcCtx& c) {  // CountAddOnContent
            auto aocs = list_installed_aocs();
            log("aoc:u CountAddOnContent -> %zu", aocs.size());
            c.push<uint32_t>(uint32_t(aocs.size()));
            return 0u;
        };
        s.cmds[3] = [write_list](IpcCtx& c) {  // ListAddOnContent(offset, count)
            return write_list(c, c.arg<uint32_t>(0), c.arg<uint32_t>(4));
        };
        s.cmds[4] = [](IpcCtx& c) {  // GetAddOnContentBaseIdByApplicationId
            c.push<uint64_t>(aoc_base_id_for(c.arg<uint64_t>(0)));
            return 0u;
        };
        s.cmds[5] = [](IpcCtx& c) {  // GetAddOnContentBaseId
            c.push<uint64_t>(aoc_base_id_for(0));
            return 0u;
        };
        s.cmds[6] = [](IpcCtx&) { return 0u; };  // PrepareAddOnContentByApplicationId
        s.cmds[7] = [](IpcCtx&) { return 0u; };  // PrepareAddOnContent
        s.cmds[8] = [](IpcCtx& c) {              // GetAddOnContentListChangedEvent
            auto e = std::make_shared<KEvent>();
            e->state = std::make_shared<EventState>();
            c.out_copy.push_back(handle_add(e));
            return 0u;
        };
    });
});

// Direct nn::aoc HLE hooks (in case guest imports nn::aoc::* directly from sdk).
void AocNoop(CPU& c) { c.x[0] = 0; }
void AocCount(CPU& c) {
    auto aocs = list_installed_aocs();
    log("aoc: CountAddOnContent -> %zu", aocs.size());
    c.x[0] = uint64_t(aocs.size());
}
void AocList(CPU& c) {  // int ListAddOnContent(int* outIndices, int offset, int count [, ApplicationId])
    uint64_t out_ptr = c.x[0];
    int32_t offset = int32_t(c.x[1]);
    int32_t count = int32_t(c.x[2]);
    auto aocs = list_installed_aocs();
    int32_t written = 0;
    if (out_ptr && offset >= 0 && count > 0) {
        for (int32_t i = 0; i < count && size_t(offset + i) < aocs.size(); i++) {
            st<int32_t>(out_ptr + uint64_t(i) * 4, int32_t(aocs[size_t(offset + i)]));
            written++;
        }
    }
    log("aoc: ListAddOnContent(offset=%d, count=%d) -> %d (of %zu)", offset, count, written, aocs.size());
    c.x[0] = uint64_t(uint32_t(written));
}
void AocBaseId(CPU& c) { c.x[0] = aoc_base_id_for(0); }
void AocBaseIdApp(CPU& c) { c.x[0] = aoc_base_id_for(c.x[0]); }
void AocListChangedEvent(CPU& c) {
    if (!c.x[0]) return;
    static const uint64_t create = find_symbol("_ZN2nn2os17CreateSystemEventEPNS0_15SystemEventTypeENS0_14EventClearModeEb");
    if (create) {
        c.x[1] = 0;  // EventClearMode_AutoClear
        c.x[2] = 0;  // interProcess = false
        call(c, create);
    }
}

// friend:u (P4AU asks it for its play-history key at boot, and for the notification event): no friends, nothing to
// notify. IFriendService's unknown commands succeed with no output.
std::shared_ptr<Service> event_service(const char* name, uint32_t cmd) {
    return make(name, [cmd](Service& s) {
        s.cmds[cmd] = [](IpcCtx& c) {
            auto e = std::make_shared<KEvent>();
            e->state = std::make_shared<EventState>();
            c.out_copy.push_back(handle_add(e));
            return 0u;
        };
    });
}

void friend_service(Service& s) {
    s.cmds[0] = [](IpcCtx& c) {  // CreateFriendService
        c.push_object(make("IFriendService", [](Service& f) {
            f.cmds[10101] = [](IpcCtx& c) { c.push<uint32_t>(0); return 0u; };  // GetFriendList: count 0
            f.cmds[10102] = [](IpcCtx& c) { c.push<uint32_t>(0); return 0u; };  // UpdateFriendInfo
            f.cmds[10110] = [](IpcCtx& c) { c.push<uint32_t>(0); return 0u; };  // GetFriendProfileImage
            f.cmds[10600] = [](IpcCtx&) { return 0u; };                           // DeclareOpenOnlinePlaySession
            f.cmds[10601] = [](IpcCtx&) { return 0u; };                           // DeclareCloseOnlinePlaySession
            f.cmds[10610] = [](IpcCtx&) { return 0u; };                           // UpdateUserPresence
        }));
        return 0u;
    };
    s.cmds[1] = [](IpcCtx& c) { c.push_object(event_service("INotificationService", 0)); return 0u; };  // CreateNotificationService
    s.cmds[2] = [](IpcCtx& c) { c.push_object(make("IDaemonSuspendSessionService")); return 0u; };
}

ServiceRegistrar r_friend_u("friend:u", [] { return make("friend:u", friend_service); });
ServiceRegistrar r_friend_v("friend:v", [] { return make("friend:v", friend_service); });
ServiceRegistrar r_friend_m("friend:m", [] { return make("friend:m", friend_service); });
ServiceRegistrar r_friend_s("friend:s", [] { return make("friend:s", friend_service); });
ServiceRegistrar r_friend_a("friend:a", [] { return make("friend:a", friend_service); });

// bcat:u (Background Content Asymmetric Transmission: news/notices delivery cache, queried by BBTAG v2.0 on boot):
// empty delivery cache storage (0 directories).
std::shared_ptr<Service> bcat_progress_service() {
    return make("IDeliveryCacheProgressService", [](Service& s) {
        s.cmds[0] = [](IpcCtx& c) {  // GetEvent (signaled: sync complete)
            auto e = std::make_shared<KEvent>();
            e->state = std::make_shared<EventState>();
            e->state->signaled = true;
            c.out_copy.push_back(handle_add(e));
            return 0u;
        };
        s.cmds[1] = [](IpcCtx& c) {  // GetImpl (DeliveryCacheProgressImpl: state = 9 Done, result = 0)
            auto out = c.out_buf(0);
            if (out.addr && out.size) {
                std::memset(reinterpret_cast<void*>(out.addr), 0, out.size);
                if (out.size >= 4) st<int32_t>(out.addr, 9);
            }
            return 0u;
        };
    });
}

std::shared_ptr<Service> bcat_file_service() {
    return make("IDeliveryCacheFileService", [](Service& s) {
        s.cmds[0] = [](IpcCtx&) { return (2u << 9) | 122u; };  // Open: bcat NotFound
        s.cmds[1] = [](IpcCtx& c) { c.push<int64_t>(0); return 0u; };  // Read
        s.cmds[2] = [](IpcCtx& c) { c.push<int64_t>(0); return 0u; };  // GetSize
        s.cmds[3] = [](IpcCtx& c) { c.push<uint64_t>(0); c.push<uint64_t>(0); return 0u; };  // GetDigest
    });
}

std::shared_ptr<Service> bcat_dir_service() {
    return make("IDeliveryCacheDirectoryService", [](Service& s) {
        s.cmds[0] = [](IpcCtx&) { return (2u << 9) | 122u; };  // Open: bcat NotFound
        s.cmds[1] = [](IpcCtx& c) { c.push<int32_t>(0); return 0u; };  // Read
        s.cmds[2] = [](IpcCtx& c) { c.push<int32_t>(0); return 0u; };  // GetCount
    });
}

std::shared_ptr<Service> bcat_storage_service() {
    return make("IDeliveryCacheStorageService", [](Service& s) {
        s.cmds[0] = [](IpcCtx& c) { c.push_object(bcat_file_service()); return 0u; };  // CreateFileService
        s.cmds[1] = [](IpcCtx& c) { c.push_object(bcat_dir_service()); return 0u; };   // CreateDirectoryService
        s.cmds[10] = [](IpcCtx& c) { c.push<int32_t>(0); return 0u; };                 // EnumerateDeliveryCacheDirectory
    });
}

std::shared_ptr<Service> bcat_impl_service() {
    return make("IBcatService", [](Service& s) {
        s.cmds[10100] = [](IpcCtx& c) { c.push_object(bcat_progress_service()); return 0u; };
        s.cmds[10101] = [](IpcCtx& c) { c.push_object(bcat_progress_service()); return 0u; };
        s.cmds[10200] = [](IpcCtx&) { return 0u; };
        s.cmds[20100] = [](IpcCtx& c) { c.push_object(bcat_progress_service()); return 0u; };
        s.cmds[30100] = [](IpcCtx&) { return 0u; };
        s.cmds[30200] = [](IpcCtx&) { return 0u; };
        s.cmds[30201] = [](IpcCtx&) { return 0u; };
        s.cmds[90200] = [](IpcCtx&) { return 0u; };
    });
}

void bcat_creator(Service& s) {
    s.cmds[0] = [](IpcCtx& c) { c.push_object(bcat_impl_service()); return 0u; };      // CreateBcatService
    s.cmds[1] = [](IpcCtx& c) { c.push_object(bcat_storage_service()); return 0u; };   // CreateDeliveryCacheStorageService
    s.cmds[2] = [](IpcCtx& c) { c.push_object(bcat_storage_service()); return 0u; };   // CreateDeliveryCacheStorageServiceWithApplicationId
    s.cmds[3] = [](IpcCtx& c) { c.push_object(bcat_progress_service()); return 0u; };  // CreateDeliveryCacheProgressService
}

ServiceRegistrar r_bcat_u("bcat:u", [] { return make("bcat:u", bcat_creator); });
ServiceRegistrar r_bcat_a("bcat:a", [] { return make("bcat:a", bcat_creator); });
ServiceRegistrar r_bcat_m("bcat:m", [] { return make("bcat:m", bcat_creator); });
ServiceRegistrar r_bcat_s("bcat:s", [] { return make("bcat:s", bcat_creator); });


ServiceRegistrar r_ngc("ngc:u", [] {
    return make("ngc:u", [](Service& s) {
        s.cmds[0] = [](IpcCtx& c) { c.push<uint32_t>(1); return 0u; };  // GetContentVersion
        s.cmds[1] = [](IpcCtx& c) { c.push<uint32_t>(0); return 0u; };  // Check (0 = no profanity)
        s.cmds[2] = [](IpcCtx& c) {                                      // Mask (0 masked words)
            c.push<uint32_t>(0);
            auto in = c.in_buf(0), out = c.out_buf(0);
            if (in.addr && out.addr && in.addr != out.addr) {
                std::memcpy(reinterpret_cast<void*>(out.addr),
                            reinterpret_cast<const void*>(in.addr),
                            std::min(in.size, out.size));
            }
            return 0u;
        };
        s.cmds[3] = [](IpcCtx&) { return 0u; };                          // Reload
    });
});

ServiceRegistrar r_ngct("ngct:u", [] {
    return make("ngct:u", [](Service& s) {
        s.cmds[0] = [](IpcCtx& c) { c.push<uint8_t>(0); return 0u; };  // Match (false = clean)
        s.cmds[1] = [](IpcCtx& c) {                                     // Filter
            auto in = c.in_buf(0), out = c.out_buf(0);
            if (in.addr && out.addr && in.addr != out.addr) {
                std::memcpy(reinterpret_cast<void*>(out.addr),
                            reinterpret_cast<const void*>(in.addr),
                            std::min(in.size, out.size));
            }
            return 0u;
        };
    });
});

ServiceRegistrar r_fspsrv("fsp-srv", [] {
    return make("fsp-srv", [](Service& s) {
        s.cmds[1] = [](IpcCtx&) { return 0u; };  // Initialize / SetCurrentProcess
        s.cmds[200] = [](IpcCtx& c) {            // OpenDataStorageByCurrentProcess
            auto storage = make("IStorage", [](Service& st) {
                st.cmds[0] = [](IpcCtx& c) {     // Read(s64 offset, s64 size)
                    auto out = c.out_buf(0);
                    if (out.addr && out.size) std::memset(reinterpret_cast<void*>(out.addr), 0, out.size);
                    return 0u;
                };
                st.cmds[4] = [](IpcCtx& c) { c.push<int64_t>(0x10000); return 0u; };  // GetSize
            });
            c.push_object(storage);
            return 0u;
        };
        s.cmds[202] = [](IpcCtx& c) {            // OpenDataStorageBySystemDataId
            auto storage = make("IStorage", [](Service& st) {
                st.cmds[0] = [](IpcCtx& c) {     // Read(s64 offset, s64 size)
                    auto out = c.out_buf(0);
                    if (out.addr && out.size) std::memset(reinterpret_cast<void*>(out.addr), 0, out.size);
                    return 0u;
                };
                st.cmds[4] = [](IpcCtx& c) { c.push<int64_t>(0x10000); return 0u; };  // GetSize
            });
            c.push_object(storage);
            return 0u;
        };
    });
});

void NgcOk(CPU& c) { c.x[0] = 0; }

void NgcGetContentVersion(CPU& c) {
    if (c.x[1]) st<uint32_t>(c.x[1], 1u);
    c.x[0] = 0;
}

void NgcCheckProfanityWords(CPU& c) {
    // nn::Result ProfanityFilter::CheckProfanityWords(u32* outCheckResults, const CharT* const* words, size_t wordCount, ...)
    // Note: In some overloads wordCount is in x[2], in others words is in x[2] and wordCount is in x[3].
    // Check both x[2] and x[3]: if x[2] <= 64, count = x[2]; else if x[3] <= 64, count = x[3].
    uint64_t out_ptr = c.x[1];
    uint64_t count = (c.x[2] > 0 && c.x[2] <= 64) ? c.x[2] : ((c.x[3] > 0 && c.x[3] <= 64) ? c.x[3] : 1);
    if (out_ptr) {
        for (uint64_t i = 0; i < count; i++)
            st<uint32_t>(out_ptr + i * 4, 0u);
    }
    c.x[0] = 0;
}

void NgcMaskProfanityWordsInText(CPU& c) {
    // nn::Result ProfanityFilter::MaskProfanityWordsInText(int* outProfanityWordCount, CharT* inOutText, ...)
    // x[0] = this, x[1] = int* outProfanityWordCount (optional, can be nullptr!), x[2] = CharT* inOutText
    // Only write 0 to x[1] if x[1] is a valid pointer and NOT the text buffer itself
    if (c.x[1] && c.x[1] != c.x[2]) st<int32_t>(c.x[1], 0);
    c.x[0] = 0;
}

void NgcCountNumbers(CPU& c) {
    c.x[0] = 0;
}

void FsQueryMountSystemDataCacheSize(CPU& c) {
    // nn::Result nn::fs::QueryMountSystemDataCacheSize(size_t* outSize, nn::ncm::SystemDataId id)
    if (c.x[0]) st<uint64_t>(c.x[0], 0x1000ull);
    c.x[0] = 0;
}

NX_HLE("_ZN2nn3ngc15ProfanityFilterC1Ev", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilterC2Ev", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilterC1Eb", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilterC2Eb", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilterD1Ev", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilterD2Ev", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilterD0Ev", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilter10InitializeEPvm", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilter10InitializeEPvmb", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilter10InitializeEPvj", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilter10InitializeEPvjb", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilter10InitializeEPvmPKc", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilter10InitializeEPvjPKc", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilter8FinalizeEv", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilter17GetContentVersionEPj", NgcGetContentVersion);
NX_HLE("_ZN2nn3ngc15ProfanityFilter17GetContentVersionEPm", NgcGetContentVersion);
NX_HLE("_ZN2nn3ngc15ProfanityFilter11SetMaskModeENS1_8MaskModeE", NgcOk);
NX_HLE("_ZN2nn3ngc15ProfanityFilter11SetSkipModeENS1_19SkipAtSignCheckModeE", NgcOk);

// ContentsReader & MountSystemData safety guards
NX_HLE("_ZN2nn3ngc6detail14ContentsReader10InitializeEPvm", NgcOk);
NX_HLE("_ZN2nn3ngc6detail14ContentsReader13MountContentsEPvm", NgcOk);
NX_HLE("_ZN2nn3ngc6detail14ContentsReader13MountContentsEPvj", NgcOk);
NX_HLE("_ZN2nn3ngc6detail14ContentsReader15UnmountContentsEv", NgcOk);
NX_HLE("_ZN2nn3ngc6detail14ContentsReader8FinalizeEv", NgcOk);
NX_HLE("_ZN2nn2fs29QueryMountSystemDataCacheSizeEPmNS_3ncm12SystemDataIdE", FsQueryMountSystemDataCacheSize);
NX_HLE("_ZN2nn2fs15MountSystemDataEPKcNS_3ncm12SystemDataIdEPvm", NgcOk);

NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKcj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKcm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKcjj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKcjm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKcmj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKcmm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPmPKPKcmm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKcj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKcm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKcjj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKcmj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKcmm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKtj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKtm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKtjj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKtjm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKtmj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKtmm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKtj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKtm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKtjj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKtmj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKtmm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKPKtj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKPKtm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKPKtjj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKPKtmj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKPKtmm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKPKtj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKPKtm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKPKtmj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKPKtmm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKDsj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKDsm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKDsjj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKDsjm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKDsmj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKDsmm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKDsj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKDsm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKDsjj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKDsmj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKDsmm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKPKDsj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKPKDsm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKPKDsjj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKPKDsmj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjPKPKPKDsmm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKPKDsj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKPKDsm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKPKDsjj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKPKDsmj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPiPKPKPKDsmm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjjPPKcm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjjPPKcj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjjPPKtm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjjPPKtj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjjPPKDsm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjjPPKDsj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjmPPKcm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjmPPKDsm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPijPPKcm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPijPPKcj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPijPPKDsm", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPijPPKDsj", NgcCheckProfanityWords);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPc", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPcj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPcm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPcjj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPcjm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPcmj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPcmm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPlPcj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPlPcm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPlPcmm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPcj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPcm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPcjj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPcmj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPt", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPtj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPtm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPtjj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPtjm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPtmj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPtmm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPlPtj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPlPtm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPlPtmm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPtj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPtm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPtjj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPtmj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPDs", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPDsj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPDsm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPDsjj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPDsjm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPDsmj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPDsmm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPlPDsj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPlPDsm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPlPDsmm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPDsj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPDsm", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPDsjj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPjPDsmj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPjPKcmj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPjPKtmj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc15ProfanityFilter24MaskProfanityWordsInTextEPiPjPKDsmj", NgcMaskProfanityWordsInText);
NX_HLE("_ZN2nn3ngc12CountNumbersEPKc", NgcCountNumbers);
NX_HLE("_ZN2nn3ngc12CountNumbersEPKt", NgcCountNumbers);
NX_HLE("_ZN2nn3ngc12CountNumbersEPKDs", NgcCountNumbers);

// nn::aoc (Add-On Content / DLC)
NX_HLE("_ZN2nn3aoc10InitializeEv", AocNoop);
NX_HLE("_ZN2nn3aoc8FinalizeEv", AocNoop);
NX_HLE("_ZN2nn3aoc17CountAddOnContentEv", AocCount);
NX_HLE("_ZN2nn3aoc17CountAddOnContentENS_13ApplicationIdE", AocCount);
NX_HLE("_ZN2nn3aoc16ListAddOnContentEPiii", AocList);
NX_HLE("_ZN2nn3aoc16ListAddOnContentEPiiiNS_13ApplicationIdE", AocList);
NX_HLE("_ZN2nn3aoc21GetAddOnContentBaseIdEv", AocBaseId);
NX_HLE("_ZN2nn3aoc21GetAddOnContentBaseIdENS_13ApplicationIdE", AocBaseIdApp);
NX_HLE("_ZN2nn3aoc31GetAddOnContentListChangedEventEPNS_2os11SystemEventE", AocListChangedEvent);
NX_HLE("_ZN2nn3aoc37GetAddOnContentListChangedEventLegacyEPNS_2os11SystemEventE", AocListChangedEvent);
NX_HLE("_ZN2nn3aoc19PrepareAddOnContentEi", AocNoop);
NX_HLE("_ZN2nn3aoc19PrepareAddOnContentEiNS_13ApplicationIdE", AocNoop);
NX_HLE("_ZN2nn3aoc28CheckAddOnContentMountStatusEv", AocNoop);
NX_HLE("_ZN2nn3aoc23NotifyMountAddOnContentENS_3ncm6DataIdE", AocNoop);
NX_HLE("_ZN2nn3aoc25NotifyUnmountAddOnContentENS_3ncm6DataIdE", AocNoop);
NX_HLE("_ZN2nn3aoc29IsAddOnContentMountedForDebugENS_3ncm6DataIdE", AocNoop);
NX_HLE("_ZN2nn3aoc25ShowAddOnContentLostErrorEPKii", AocNoop);
NX_HLE("_ZN2nn3aoc56SetRequiredAddOnContentsOnContentsAvailabilityTransitionENS_4SpanIKiEE", AocNoop);

}  // namespace

}  // namespace nx
