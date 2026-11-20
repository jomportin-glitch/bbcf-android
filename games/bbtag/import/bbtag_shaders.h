#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "nxgame.h"

namespace bbtag {

// Walks RomFS, decompresses any .bnshgz / .bnsh files found, hashes and extracts each stage's Maxwell bytecode into
// out_dir/bnsh/code_<sha1>.bin and ctrl_<sha1>.bin, and writes out_dir/bnsh/manifest.tsv for spirv_harness. Returns
// the number of unique code blocks extracted, or -1 with `error` set on failure.
long extract_shaders(const nxi::GameImage& game, const std::string& out_dir,
                     const std::function<void(int done, int total)>& progress, std::string& error);

}  // namespace bbtag
