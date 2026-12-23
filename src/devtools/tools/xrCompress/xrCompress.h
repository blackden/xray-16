#pragma once

// L2 `devtools` tool (M3.6 #38): `xrCompress` front end over `devtools/tools/Archive.hpp`.
// Legacy MSVC tool ported to POSIX: argv parsing instead of GetCommandLine, a minimal LTX reader
// instead of CInifile + CLocatorAPI, std::filesystem instead of `$target_folder$`.

#include "devtools/tools/Archive.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xray::devtools::compress
{
struct Options
{
    std::filesystem::path target; // folder to pack
    std::filesystem::path ltx;    // -ltx: folder / file selection + [header]
    std::filesystem::path header; // -header: raw header chunk file (no -ltx)
    std::string filename;         // -filename: explicit archive name (volume number appended from 1)
    std::uint64_t max_size = archive::max_volume_size; // -max_size <MB>, capped at 1900 MB
    bool xdb = false;                                  // -xdb: "<target>.xdb<N>" instead of "<target>.pack_#<N>"
    bool fast = false;                                 // -fast: LZO1X-1
    bool store = false;                                // -store: no compression
};

// One LTX section, lines in file order (`key = value`, value may be empty).
struct LtxSection
{
    std::string name;
    std::vector<std::pair<std::string, std::string>> lines;
};

struct Ltx
{
    std::vector<LtxSection> sections;
    const LtxSection* Find(std::string_view name) const; // case-insensitive
};

// `;` and `//` comments, `[section]` (parents after ':' ignored), `key = value`.
bool ParseLtx(std::string_view text, Ltx& out);
bool LoadLtx(const std::filesystem::path& path, Ltx& out, std::string& error);
bool LtxBool(std::string_view value); // CInifile::isBool: on / yes / true / 1

// Legacy `xrCompressor::ProcessLTX`: [options] exclude_exts, [include_folders] path = recurse,
// [exclude_folders] path = recurse, [include_files], [header].
void BuildLtxJob(const std::filesystem::path& root, const Ltx& ltx, archive::PackJob& job);
// Legacy `ProcessTargetFolder`: every file and folder under `root` (legacy skip rules applied).
void BuildFolderJob(const std::filesystem::path& root, archive::PackJob& job);

// "<filename><N>" (N from 1), "<target>.xdb<N>" or "<target>.pack_#<N>".
std::filesystem::path VolumePath(const Options& options, int index);

int RunCompress(const Options& options);
// `-diff <new> <old> -out <dir> [-nocrc] [-nobinary] [-nosize]`.
int RunDifference(const std::vector<std::string_view>& args);
} // namespace xray::devtools::compress
