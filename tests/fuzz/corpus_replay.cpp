#include "common/xr_test.hpp"
#include "fuzz_harnesses.hpp"

#include "core/xrCore.h"
#include "core/FS.h"
#include "vfs/LocatorAPI.h"
#include "vfs/XML/XMLDocument.hpp"
#include "vfs/xr_ini.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
constexpr size_t kMaxSeedBytes = 4095;

struct FuzzCoreGuard
{
    FuzzCoreGuard() { Core.Initialize("fuzz_corpus_replay", nullptr, false); }
    ~FuzzCoreGuard() { Core._destroy(); }
};

bool DenyInclude(pcstr)
{
    return false;
}

bool ReadFileBytes(const fs::path& path, std::vector<uint8_t>& out)
{
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open())
        return false;
    const auto sz = ifs.tellg();
    if (sz < 0)
        return false;
    out.resize(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    if (sz > 0)
        ifs.read(reinterpret_cast<char*>(out.data()), sz);
    return ifs.good() || ifs.eof();
}

void ReplayDir(const fs::path& corpus_root, const char* subdir, int (*runner)(const uint8_t*, size_t))
{
    const fs::path dir = corpus_root / subdir;
    CHECK(fs::is_directory(dir));
    if (!fs::is_directory(dir))
        return;

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(dir))
    {
        if (entry.is_regular_file())
            files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());

    CHECK(files.size() >= 2u);
    for (const fs::path& file : files)
    {
        std::vector<uint8_t> bytes;
        CHECK(ReadFileBytes(file, bytes));
        CHECK(bytes.size() <= kMaxSeedBytes);
        CHECK_EQ(runner(bytes.data(), bytes.size()), 0);
    }
}

void TestIniTryParseBoundaries()
{
    CInifile::allow_include_func_t deny;
    deny.bind(&DenyInclude);

    // 1. Null IReader
    {
        CInifile ini;
        CHECK(!CInifile::TryParse(nullptr, ini, deny));
    }

    // 2. #include with null/empty path must fail cleanly without asserting
    {
        std::string txt = "#include \"other.ltx\"\r\n[sec]\r\na = 1\r\n";
        IReader r(txt.data(), txt.size());
        CInifile ini;
        CHECK(!CInifile::TryParse(&r, ini, nullptr, nullptr));
        IReader r2(txt.data(), txt.size());
        CHECK(!CInifile::TryParse(&r2, ini, nullptr, ""));
    }

    // 3. Unclosed section '['
    {
        std::string txt = "[unclosed\r\na = 1\r\n";
        IReader r(txt.data(), txt.size());
        CInifile ini;
        CHECK(!CInifile::TryParse(&r, ini, deny));
    }

    // 4. Duplicate section
    {
        std::string txt = "[dup]\r\na = 1\r\n[dup]\r\nb = 2\r\n";
        IReader r(txt.data(), txt.size());
        CInifile ini;
        CHECK(!CInifile::TryParse(&r, ini, deny));
    }

    // 5. Unknown parent inheritance
    {
        std::string txt = "[child]:no_such_parent\r\na = 1\r\n";
        IReader r(txt.data(), txt.size());
        CInifile ini;
        CHECK(!CInifile::TryParse(&r, ini, deny));
    }

    // 6. EOF inside multiline quote must not loop or read before buffer start
    {
        std::string txt = "[s]\nk=\"";
        IReader r(txt.data(), txt.size());
        CInifile ini;
        CHECK(CInifile::TryParse(&r, ini, deny));
        CHECK(ini.section_exist("s"));
    }

    // 7. Valid INI with inheritance parses cleanly
    {
        std::string txt = "[base]\r\na = 10\r\n[child]:base\r\nb = 20\r\n";
        IReader r(txt.data(), txt.size());
        CInifile ini;
        CHECK(CInifile::TryParse(&r, ini, deny));
        CHECK_EQ(ini.r_u32("child", "a"), 10u);
        CHECK_EQ(ini.r_u32("child", "b"), 20u);
    }
}

void TestArchiveHeaderTryParseBoundaries()
{
    // 1. Empty / short buffer
    {
        uint8_t small[4] = {0, 0, 0, 0};
        IReader r(small, sizeof(small));
        CLocatorAPI::archive_file_header hdr{};
        CHECK(!CLocatorAPI::TryParseArchiveHeader(r, hdr));
    }

    // 2. entry_size < ELEMENTS_SIZE
    {
        std::array<uint8_t, 32> buf{};
        const u16 bad_size = 4;
        std::memcpy(buf.data(), &bad_size, sizeof(bad_size));
        IReader r(buf.data(), buf.size());
        CLocatorAPI::archive_file_header hdr{};
        CHECK(!CLocatorAPI::TryParseArchiveHeader(r, hdr));
    }

    // 3. name_length >= sizeof(hdr.name)
    {
        std::array<uint8_t, 64> buf{};
        const u16 huge_size = CLocatorAPI::archive_file_header::ELEMENTS_SIZE + sizeof(string_path);
        std::memcpy(buf.data(), &huge_size, sizeof(huge_size));
        IReader r(buf.data(), buf.size());
        CLocatorAPI::archive_file_header hdr{};
        CHECK(!CLocatorAPI::TryParseArchiveHeader(r, hdr));
    }

    // 4. Truncated payload (declared name_length exceeds elapsed bytes)
    {
        std::array<uint8_t, 24> buf{};
        const u16 entry_size = CLocatorAPI::archive_file_header::ELEMENTS_SIZE + 12;
        std::memcpy(buf.data(), &entry_size, sizeof(entry_size));
        IReader r(buf.data(), buf.size());
        CLocatorAPI::archive_file_header hdr{};
        CHECK(!CLocatorAPI::TryParseArchiveHeader(r, hdr));
    }

    // 5. Valid entry roundtrip via archive_file_header writer constructor
    {
        CMemoryWriter w;
        CLocatorAPI::archive_file_header written(w, "configs\\system.ltx", 1234, 567, 0xCAFEBABEu, 4096);
        IReader r(w.pointer(), w.size());
        CLocatorAPI::archive_file_header parsed{};
        CHECK(CLocatorAPI::TryParseArchiveHeader(r, parsed));
        CHECK_EQ(parsed.size_real, 1234u);
        CHECK_EQ(parsed.size_compr, 567u);
        CHECK_EQ(parsed.crc, 0xCAFEBABEu);
        CHECK_EQ(parsed.ptr, 4096u);
        CHECK_STR(parsed.name, "configs\\system.ltx");
        CHECK(!CLocatorAPI::TryParseArchiveHeader(r, parsed));
    }
}
} // namespace

int main(int argc, char** argv)
{
    FuzzCoreGuard core_guard;

    const fs::path corpus_root = (argc >= 2 && argv[1] && argv[1][0]) ? fs::path(argv[1]) : fs::path("seed_corpus");

    ReplayDir(corpus_root, "inifile", &xray::fuzz::RunIniFile);
    ReplayDir(corpus_root, "xml_encoding", &xray::fuzz::RunXmlEncoding);
    ReplayDir(corpus_root, "level_node", &xray::fuzz::RunLevelNode);
    ReplayDir(corpus_root, "vfs_header", &xray::fuzz::RunVfsHeader);

    TestIniTryParseBoundaries();
    TestArchiveHeaderTryParseBoundaries();

    // Verify empty inputs across all 4 harnesses never trap.
    CHECK_EQ(xray::fuzz::RunIniFile(nullptr, 0), 0);
    CHECK_EQ(xray::fuzz::RunXmlEncoding(nullptr, 0), 0);
    CHECK_EQ(xray::fuzz::RunLevelNode(nullptr, 0), 0);
    CHECK_EQ(xray::fuzz::RunVfsHeader(nullptr, 0), 0);

    return xr_test::finish("fuzz_corpus_replay");
}
