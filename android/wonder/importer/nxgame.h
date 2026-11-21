// The player's NSP or XCI used in place, without extracting it: the program's ExeFS files, its RomFS (with an
// optional update/BKTR patch applied over the base, sparse or not), and any matching Add-On Content (DLC / PublicData)
// RomFSes, all decrypted on the fly at each read. The RomFS is not hash-checked here; the ExeFS is. Reads are thread
// safe (pread, no shared buffers). Built from the importer's own pieces (nximport.cpp).
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "nximport.h"

namespace nxi {

struct ContentSummary {
    bool has_base = false;
    bool has_update = false;
    uint64_t base_title_id = 0;
    uint64_t update_title_id = 0;
    std::vector<uint64_t> aoc_title_ids;  // PublicData (DLC) NCA title IDs found
};

// Quickly inspects one or more NSP/XCI files with prod.keys / title.keys: checks container headers, decrypts NCA
// headers, verifies content keys, and reports base/update/DLC title IDs found. False with `error` set on failure.
bool inspect_content(const std::vector<InputFile>& inputs, ContentSummary& out, std::string& error);

class GameImage {
public:
    struct Entry {
        uint64_t off = 0, size = 0;  // a file: its bytes in the RomFS data
        bool dir = false;
    };

    // inputs: the base NSP/XCI (or split XCI parts), optional update NSP/XCI, optional DLC/AOC NSPs, and prod.keys
    // (plus title.keys if needed), as for run_import. title_id 0: the only game found. Null with `error` set on failure.
    static std::unique_ptr<GameImage> open(const std::vector<InputFile>& inputs, uint64_t title_id, std::string& error);
    ~GameImage();

    uint64_t title_id() const;
    bool has_update() const;
    uint64_t update_title_id() const;
    // The ExeFS files ("main", "sdk", "subsdk0", "main.npdm", ...), from the update if present, else base; hash-checked.
    const std::map<std::string, std::vector<uint8_t>>& exefs() const;
    // RomFS paths are '/'-separated with no leading slash ("CPK/ALL_USEU.CPK"); "" is the root. As dumped (case kept).
    const Entry* find(const std::string& path) const;
    std::vector<std::pair<std::string, Entry>> list(const std::string& dir) const;  // a folder's children
    size_t file_count() const;
    // Bytes of a RomFS file from `off`, clipped to its size. The count read (0 past the end or on a read error).
    uint64_t read(const Entry& file, uint64_t off, void* dst, uint64_t n) const;

    // Installed Add-On Content (DLC) for this title (AOC base = (title_id & ~0xFFF) + 0x1000).
    std::vector<int> aoc_indices() const;  // sorted ascending
    bool has_aoc(int index) const;
    const Entry* aoc_find(int index, const std::string& path) const;
    std::vector<std::pair<std::string, Entry>> aoc_list(int index, const std::string& dir) const;
    size_t aoc_file_count(int index) const;
    uint64_t aoc_read(int index, const Entry& file, uint64_t off, void* dst, uint64_t n) const;

private:
    GameImage();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// An NSO (an ExeFS module) as one flat image: text, ro and data at their offsets, each segment checked against its
// SHA-256 (tools/nso2bin.py's main.bin). False with `error` set on failure.
bool nso_to_flat_image(const std::vector<uint8_t>& nso, std::vector<uint8_t>& out, std::string& error);

}  // namespace nxi
