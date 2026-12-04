#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <jni.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "bbcf_shaders.h"
#include "nxgame.h"

namespace {

static std::string tid_str(uint64_t t) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llX", (unsigned long long)t);
    return buf;
}

bool is_supported_title(uint64_t t) {
    uint64_t base = t & ~0xFFFull;
    return base == 0x0100EE800C93E000ull ||  // BlazBlue: Central Fiction Special Edition (USA)
           base == 0x0100BB400BF92000ull ||  // BlazBlue: Central Fiction Special Edition (EUR)
           base == 0x0100EE900AB58000ull;    // BlazBlue: Central Fiction Special Edition (JPN)
}

// Maps a base, update, or AOC Title ID to its canonical BBCF base Title ID, or 0 if not BBCF.
uint64_t bbcf_base_for_any(uint64_t tid, bool is_aoc) {
    uint64_t masked = tid & ~0xFFFull;
    if (is_aoc) {
        if (masked < 0x1000ull || (tid & 0xFFFull) == 0) return 0;
        masked -= 0x1000ull;
    }
    return is_supported_title(masked) ? masked : 0;
}

bool is_container_name(const std::string& name) {
    std::string l = name;
    for (char& c : l) c = char(std::tolower(static_cast<unsigned char>(c)));
    return l.size() >= 4 && (l.compare(l.size() - 4, 4, ".nsp") == 0 || l.compare(l.size() - 4, 4, ".xci") == 0);
}

std::atomic<int> g_phase{0}, g_done{0}, g_total{0};
std::mutex g_error_lock;
std::string g_error;

using HarnessMain = int (*)(int, const char**);
using HarnessProgress = void (*)(int*, int*);
HarnessProgress g_harness_progress = nullptr;

void set_error(const std::string& e) {
    std::lock_guard lk(g_error_lock);
    g_error = e;
}

std::string jstr(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    return out;
}

std::vector<std::string> jstr_array(JNIEnv* env, jobjectArray arr) {
    std::vector<std::string> out;
    if (!arr) return out;
    jsize n = env->GetArrayLength(arr);
    out.reserve(size_t(n));
    for (jsize i = 0; i < n; i++) {
        auto s = static_cast<jstring>(env->GetObjectArrayElement(arr, i));
        out.push_back(jstr(env, s));
        if (s) env->DeleteLocalRef(s);
    }
    return out;
}

void remove_tree(const std::string& path) {
    if (DIR* d = opendir(path.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            std::string p = path + "/" + n;
            struct stat st{};
            if (lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) remove_tree(p);
            else unlink(p.c_str());
        }
        closedir(d);
    }
    rmdir(path.c_str());
}

int fail(const std::string& e) {
    set_error(e);
    g_phase = 0;
    return 1;
}

int run(int nsp_fd, const std::string& nsp_name, int update_fd, const std::string& update_name,
        const std::vector<int>& dlc_fds, const std::vector<std::string>& dlc_names,
        const std::vector<std::string>& dlc_dirs, const std::string& import_key,
        const std::string& keys, const std::string& title_keys,
        const std::string& data_dir, const std::string& work_dir, int jobs) {
    g_phase = 1, g_done = 0, g_total = 0;
    set_error("");

    // 1. Open game file, optional update, optional DLCs, and keys
    std::vector<nxi::InputFile> in;
    std::vector<int> owned_fds;
    auto close_owned = [&] {
        for (int f : owned_fds) close(f);
        owned_fds.clear();
    };

    in.push_back({nsp_name, nsp_fd});
    if (update_fd >= 0) {
        in.push_back({update_name.empty() ? "update.nsp" : update_name, update_fd});
    }
    for (size_t i = 0; i < dlc_fds.size(); i++) {
        if (dlc_fds[i] < 0) continue;
        std::string dn = (i < dlc_names.size() && !dlc_names[i].empty()) ? dlc_names[i]
                                                                          : ("dlc_" + std::to_string(i) + ".nsp");
        in.push_back({dn, dlc_fds[i]});
    }
    for (const std::string& dir : dlc_dirs) {
        if (dir.empty()) continue;
        if (DIR* d = opendir(dir.c_str())) {
            std::vector<std::string> names;
            while (dirent* e = readdir(d)) {
                std::string fn = e->d_name;
                if (fn == "." || fn == ".." || !is_container_name(fn)) continue;
                names.push_back(fn);
            }
            closedir(d);
            std::sort(names.begin(), names.end());
            for (const std::string& fn : names) {
                std::string full = dir + "/" + fn;
                int f = open(full.c_str(), O_RDONLY | O_CLOEXEC);
                if (f >= 0) {
                    owned_fds.push_back(f);
                    in.push_back({fn, f});
                }
            }
        }
    }

    int kfd = open(keys.c_str(), O_RDONLY | O_CLOEXEC);
    if (kfd < 0) {
        close_owned();
        return fail("cannot read prod.keys");
    }
    in.push_back({"prod.keys", kfd});
    int tfd = title_keys.empty() ? -1 : open(title_keys.c_str(), O_RDONLY | O_CLOEXEC);
    if (tfd >= 0) in.push_back({"title.keys", tfd});
    std::string err;
    auto game = nxi::GameImage::open(in, 0, err);
    close(kfd);
    if (tfd >= 0) close(tfd);
    if (!game) {
        close_owned();
        return fail(err);
    }
    if (!is_supported_title(game->title_id())) {
        std::string bad = tid_str(game->title_id());
        game.reset();
        close_owned();
        return fail("unsupported Title ID: " + bad +
                    " (expected BlazBlue: Central Fiction 0100EE800C93E000 / 0100BB400BF92000 / 0100EE900AB58000)");
    }
    auto main_it = game->exefs().find("main");
    if (main_it == game->exefs().end() || main_it->second.size() < 0x48) {
        game.reset();
        close_owned();
        return fail("the game file has no main");
    }
    char id[17] = {};
    for (int i = 0; i < 8; i++) std::snprintf(id + 2 * i, 3, "%02X", main_it->second[0x40 + i]);

    // 2. Extract and decompress .bnshgz shaders from RomFS (and any installed DLC/AOC RomFSes)
    g_phase = 2;
    remove_tree(work_dir);
    mkdir(work_dir.c_str(), 0700);
    const std::string extracted = work_dir + "/shaders";
    long blocks = bbcf::extract_shaders(*game, extracted, [](int d, int t) { g_done = d, g_total = t; }, err);
    game.reset();
    close_owned();
    if (blocks < 0) return fail(err);

    // 3. Translate with libspirvharness.so
    g_phase = 3, g_done = 0, g_total = int(blocks);
    void* lib = dlopen("libspirvharness.so", RTLD_NOW);
    if (!lib) return fail(std::string("the shader translator is missing: ") + dlerror());
    auto harness = reinterpret_cast<HarnessMain>(dlsym(lib, "spirv_harness_main"));
    g_harness_progress = reinterpret_cast<HarnessProgress>(dlsym(lib, "spirv_harness_progress"));
    if (!harness || !g_harness_progress) return fail("the shader translator is incomplete");
    mkdir(data_dir.c_str(), 0755);
    const std::string out_new = data_dir + "/spirv.new";
    remove_tree(out_new);
    std::string jobs_s = std::to_string(jobs > 0 ? jobs : 4);
    const char* args[] = {"--batch", extracted.c_str(), "--out", out_new.c_str(), "--jobs", jobs_s.c_str(), "--no-val"};
    int rc = harness(int(sizeof args / sizeof args[0]), args);
    if (rc != 0) return fail("the shader translation failed (code " + std::to_string(rc) + ")");

    // 4. Place into dataDir/spirv
    g_phase = 4;
    mkdir(data_dir.c_str(), 0755);
    const std::string out = data_dir + "/spirv", old = data_dir + "/spirv.old";
    remove_tree(old);
    rename(out.c_str(), old.c_str());
    if (rename(out_new.c_str(), out.c_str()) != 0) return fail("cannot write " + out);
    remove_tree(old);
    remove_tree(work_dir);
    if (FILE* f = std::fopen((out + "/import.txt").c_str(), "w")) {
        const std::string& key = import_key.empty() ? nsp_name : import_key;
        std::fprintf(f, "%s\n%s\n%ld shaders\n", key.c_str(), id, blocks);
        std::fclose(f);
    }
    g_phase = 5;
    return 0;
}

}  // namespace

extern "C" {

JNIEXPORT jint JNICALL Java_io_github_bbcfrecomp_Importer_run(
    JNIEnv* env, jclass, jint nsp_fd, jstring nsp_name, jint update_fd, jstring update_name,
    jintArray dlc_fds_arr, jobjectArray dlc_names_arr, jobjectArray dlc_dirs_arr, jstring import_key,
    jstring keys, jstring title_keys, jstring data_dir, jstring work_dir, jint jobs) {
    std::vector<int> dlc_fds;
    if (dlc_fds_arr) {
        jsize n = env->GetArrayLength(dlc_fds_arr);
        dlc_fds.resize(size_t(n));
        if (n > 0) env->GetIntArrayRegion(dlc_fds_arr, 0, n, reinterpret_cast<jint*>(dlc_fds.data()));
    }
    return run(nsp_fd, jstr(env, nsp_name), update_fd, jstr(env, update_name),
               dlc_fds, jstr_array(env, dlc_names_arr), jstr_array(env, dlc_dirs_arr),
               jstr(env, import_key), jstr(env, keys), jstr(env, title_keys),
               jstr(env, data_dir), jstr(env, work_dir), jobs);
}

JNIEXPORT jobjectArray JNICALL Java_io_github_bbcfrecomp_Importer_inspect(
    JNIEnv* env, jclass, jint fd, jstring name_s, jstring keys_s, jstring title_keys_s) {
    set_error("");
    std::string name = jstr(env, name_s);
    std::string keys = jstr(env, keys_s);
    std::string title_keys = jstr(env, title_keys_s);

    std::vector<nxi::InputFile> in;
    in.push_back({name.empty() ? "content.nsp" : name, fd});
    int kfd = open(keys.c_str(), O_RDONLY | O_CLOEXEC);
    if (kfd < 0) {
        set_error("cannot read prod.keys");
        return nullptr;
    }
    in.push_back({"prod.keys", kfd});
    int tfd = title_keys.empty() ? -1 : open(title_keys.c_str(), O_RDONLY | O_CLOEXEC);
    if (tfd >= 0) in.push_back({"title.keys", tfd});

    nxi::ContentSummary sum;
    std::string err;
    bool ok = nxi::inspect_content(in, sum, err);
    close(kfd);
    if (tfd >= 0) close(tfd);
    if (!ok) {
        set_error(err);
        return nullptr;
    }

    int kinds = (sum.has_base ? 1 : 0) + (sum.has_update ? 1 : 0) + (!sum.aoc_title_ids.empty() ? 1 : 0);
    std::string kind = kinds > 1 ? "multi"
                     : sum.has_base ? "base"
                     : sum.has_update ? "update"
                     : !sum.aoc_title_ids.empty() ? "dlc"
                     : "empty";

    std::string aoc_csv;
    uint64_t bbcf_base = 0;
    bool all_bbcf = kinds > 0;
    auto check_base = [&](uint64_t tid, bool is_aoc) {
        uint64_t b = bbcf_base_for_any(tid, is_aoc);
        if (!b) {
            all_bbcf = false;
        } else if (bbcf_base == 0) {
            bbcf_base = b;
        } else if (bbcf_base != b) {
            all_bbcf = false;
        }
    };
    if (sum.has_base) check_base(sum.base_title_id, false);
    if (sum.has_update) check_base(sum.update_title_id, false);
    for (size_t i = 0; i < sum.aoc_title_ids.size(); i++) {
        if (i) aoc_csv += ",";
        aoc_csv += tid_str(sum.aoc_title_ids[i]);
        check_base(sum.aoc_title_ids[i], true);
    }

    std::string vals[5] = {
        kind,
        sum.has_base ? tid_str(sum.base_title_id) : "",
        sum.has_update ? tid_str(sum.update_title_id) : "",
        aoc_csv,
        (all_bbcf && bbcf_base) ? tid_str(bbcf_base) : "",
    };
    jclass strCls = env->FindClass("java/lang/String");
    jobjectArray out = env->NewObjectArray(5, strCls, nullptr);
    for (int i = 0; i < 5; i++) {
        jstring js = env->NewStringUTF(vals[i].c_str());
        env->SetObjectArrayElement(out, i, js);
        env->DeleteLocalRef(js);
    }
    return out;
}

JNIEXPORT jintArray JNICALL Java_io_github_bbcfrecomp_Importer_progress(JNIEnv* env, jclass) {
    int v[3] = {g_phase.load(), g_done.load(), g_total.load()};
    if (v[0] == 3 && g_harness_progress) g_harness_progress(&v[1], &v[2]);
    jintArray a = env->NewIntArray(3);
    env->SetIntArrayRegion(a, 0, 3, v);
    return a;
}

JNIEXPORT jstring JNICALL Java_io_github_bbcfrecomp_Importer_error(JNIEnv* env, jclass) {
    std::lock_guard lk(g_error_lock);
    return env->NewStringUTF(g_error.c_str());
}

}  // extern "C"
