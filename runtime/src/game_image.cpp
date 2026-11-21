#include "game_image.h"

#include <fcntl.h>
#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <nx/runtime.h>

namespace fs = std::filesystem;

namespace nx {

namespace {

std::unique_ptr<nxi::GameImage> g_image;
std::once_flag g_once;

int open_read(const char* path) {
#if defined(_WIN32)
    return _open(path, _O_RDONLY | _O_BINARY | _O_NOINHERIT);
#else
    return ::open(path, O_RDONLY | O_CLOEXEC);
#endif
}

void close_fd(int fd) {
#if defined(_WIN32)
    _close(fd);
#else
    ::close(fd);
#endif
}

std::string base_name(const std::string& p) {
    size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? p : p.substr(s + 1);
}

bool is_container_file(const std::string& name) {
    std::string l = name;
    for (char& c : l) c = char(std::tolower(static_cast<unsigned char>(c)));
    return (l.size() >= 4 && (l.compare(l.size() - 4, 4, ".nsp") == 0 || l.compare(l.size() - 4, 4, ".xci") == 0));
}

void add_dlc_dir(const std::string& dir, std::vector<nxi::InputFile>& in) {
    if (dir.empty()) return;
    std::error_code ec;
    fs::path root = fs::u8path(dir);
    if (!fs::is_directory(root, ec)) return;
    std::vector<fs::path> found;
    for (auto& e : fs::directory_iterator(root, ec)) {
        if (!e.is_regular_file(ec)) continue;
        auto fn = e.path().filename().u8string();
        std::string name(fn.begin(), fn.end());
        if (is_container_file(name)) found.push_back(e.path());
    }
    std::sort(found.begin(), found.end());
    for (const auto& p : found) {
        auto u8p = p.u8string();
        std::string sp(u8p.begin(), u8p.end());
        int f = open_read(sp.c_str());
        if (f >= 0) in.push_back({base_name(sp), f});
        else log("game: warning: cannot open DLC file %s", sp.c_str());
    }
}

void open_image() {
    const char* fd = std::getenv("NX_GAME_FD");
    const char* path = std::getenv("NX_GAME_NSP");
    if (!(fd && *fd) && !(path && *path)) return;
    std::vector<nxi::InputFile> in;
    std::string shown;
    if (fd && *fd) {
        const char* name = std::getenv("NX_GAME_NAME");
        shown = name && *name ? name : "game.nsp";
        in.push_back({shown, std::atoi(fd)});
    } else {
        shown = base_name(path);
        int f = open_read(path);
        if (f < 0) fatal("game: cannot open %s", path);
        in.push_back({shown, f});
    }

    // Optional update NSP/XCI
    const char* ufd = std::getenv("NX_UPDATE_FD");
    const char* upath = std::getenv("NX_UPDATE_NSP");
    if (ufd && *ufd) {
        const char* uname = std::getenv("NX_UPDATE_NAME");
        std::string ushown = uname && *uname ? uname : "update.nsp";
        in.push_back({ushown, std::atoi(ufd)});
        shown += " + " + ushown;
    } else if (upath && *upath) {
        std::string ushown = base_name(upath);
        int f = open_read(upath);
        if (f < 0) fatal("game: cannot open update %s", upath);
        in.push_back({ushown, f});
        shown += " + " + ushown;
    }

    // Optional DLC NSPs via SAF descriptors (NX_DLC_COUNT, NX_DLC_FD_<i>, NX_DLC_NAME_<i>)
    if (const char* cnt_s = std::getenv("NX_DLC_COUNT"); cnt_s && *cnt_s) {
        int count = std::atoi(cnt_s);
        for (int i = 0; i < count; i++) {
            std::string kfd = "NX_DLC_FD_" + std::to_string(i);
            std::string kname = "NX_DLC_NAME_" + std::to_string(i);
            const char* dfd = std::getenv(kfd.c_str());
            if (!dfd || !*dfd) continue;
            const char* dname = std::getenv(kname.c_str());
            in.push_back({dname && *dname ? dname : ("dlc_" + std::to_string(i) + ".nsp"), std::atoi(dfd)});
        }
    }

    // Optional DLC directories (':'-separated on POSIX, ';'-separated on Windows)
    if (const char* dirs = std::getenv("NX_DLC_DIRS"); dirs && *dirs) {
#if defined(_WIN32)
        constexpr char kSep = ';';
#else
        constexpr char kSep = ':';
#endif
        std::string s(dirs);
        size_t pos = 0;
        while (pos <= s.size()) {
            size_t next = s.find(kSep, pos);
            std::string item = next == std::string::npos ? s.substr(pos) : s.substr(pos, next - pos);
            add_dlc_dir(item, in);
            if (next == std::string::npos) break;
            pos = next + 1;
        }
    }

    // Optional single/list DLC path(s) (PC convenience)
    if (const char* dpath = std::getenv("NX_DLC_NSP"); dpath && *dpath) {
        int f = open_read(dpath);
        if (f >= 0) in.push_back({base_name(dpath), f});
        else log("game: warning: cannot open DLC %s", dpath);
    }

    std::vector<int> keys;  // read while opening, then closed
    const char* k = std::getenv("NX_KEYS");
    if (!k || !*k) fatal("game: NX_KEYS (the prod.keys file) is not set");
    if ((keys.emplace_back(open_read(k))) < 0) fatal("game: cannot open the keys file");
    in.push_back({"prod.keys", keys.back()});
    if (const char* t = std::getenv("NX_TITLE_KEYS"); t && *t) {
        int f = open_read(t);
        if (f >= 0) keys.push_back(f), in.push_back({"title.keys", f});
    }
    std::string err;
    g_image = nxi::GameImage::open(in, 0, err);
    for (int f : keys) close_fd(f);
    if (!g_image) fatal("game: %s could not be read: %s", shown.c_str(), err.c_str());

    std::string extra;
    if (g_image->has_update()) {
        char buf[64];
        std::snprintf(buf, sizeof buf, ", update %016llx", (unsigned long long)g_image->update_title_id());
        extra += buf;
    }
    auto aocs = g_image->aoc_indices();
    if (!aocs.empty()) {
        extra += ", " + std::to_string(aocs.size()) + " DLC [";
        for (size_t i = 0; i < aocs.size(); i++) {
            if (i) extra += ",";
            extra += std::to_string(aocs[i]);
        }
        extra += "]";
    }
    log("game: %s read in place (title %016llx%s): %zu RomFS files, ExeFS %zu files", shown.c_str(),
        (unsigned long long)g_image->title_id(), extra.c_str(), g_image->file_count(), g_image->exefs().size());
}

}  // namespace

const nxi::GameImage* game_image() {
    std::call_once(g_once, open_image);
    return g_image.get();
}

std::string game_image_path(const std::string& path) {
    std::string out, part;
    auto flush = [&] {
        if (!part.empty() && part != ".") out += (out.empty() ? "" : "/") + part;
        part.clear();
    };
    for (char ch : path) {
        if (ch == '/' || ch == '\\') flush();
        else part += ch;
    }
    flush();
    return out;
}

}  // namespace nx
