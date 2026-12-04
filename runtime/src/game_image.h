// The game read in place from the player's NSP or XCI (android/wonder/importer/nxgame.h): its ExeFS (the native
// loader's main and sdk), its RomFS (the rom: mount, hle_fs.cpp, with optional update/BKTR patch), and any installed
// DLC / Add-On Content RomFSes, decrypted at each read. Nothing is extracted.
//   NX_GAME_FD + NX_GAME_NAME     descriptor + name of the base NSP/XCI (Android launcher)
//   NX_GAME_NSP                   or its file path (PC)
//   NX_UPDATE_FD + NX_UPDATE_NAME optional update NSP/XCI descriptor + name (or NX_UPDATE_NSP)
//   NX_DLC_DIRS                   optional separator-delimited folders of DLC .nsp files (':' on POSIX, ';' on Win)
//   NX_DLC_COUNT + NX_DLC_FD_<i> + NX_DLC_NAME_<i>  optional SAF descriptors for DLC NSPs
//   NX_KEYS                       the player's prod.keys (NX_TITLE_KEYS: title.keys, when the dump needs it)
// Without NX_GAME_FD / NX_GAME_NSP the data folder's exefs/ and extract/romfs/ are used, as before.
#pragma once

#include <string>

#include "nxgame.h"

namespace nx {

// The image, opened on first use; null when no game file is configured. A configured file that does not open is fatal.
const nxi::GameImage* game_image();

// A RomFS path for the image: '/'-separated, no leading or doubled slashes, "." parts dropped.
std::string game_image_path(const std::string& path);

// The RomFS entry of a guest path ("rom:/a/b", "_nx:/a/b", "aoc:/a/b") when its mount is served from game_image(),
// or nullptr. When out_aoc is non-null, receives -1 for the main RomFS or the AOC index (>= 0) for a DLC mount.
const nxi::GameImage::Entry* guest_to_image_entry(const std::string& guest, int* out_aoc = nullptr);

}  // namespace nx
