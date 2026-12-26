// CTest `core_hardening` (M2.3 #25): regression net for the L0 `core` hardening of M2.2 #24.
//  - _CopyVal / _GetItem bounded copies (#59)
//  - RotateLogs numbered + `-unique_logs` timestamped rotation (#209), including the VFS-style
//    `\` separators CreateLog hands it on POSIX (the #24 review bug)
//  - StringFromUTF8 / StringToUTF8 on valid and malformed UTF-8 (C++20 decoder rewrite)

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "core/Text/StringConversion.hpp"
#include "core/log.h"
#include "core/xrCore.h"
#include "core/xrMemory.h"
#include "core/xrPool.h"
#include "core/xr_trims.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
// ---------------------------------------------------------------------------------------------
// _CopyVal / _GetItem (#59)

constexpr unsigned char kCanary = 0xA5;

// Members of one struct are laid out in order: an overrun of `buf` lands in `after` where it is
// visible even without ASan (ASan does not see intra-object overflows).
struct Guarded
{
    unsigned char before[8];
    char buf[8];
    unsigned char after[8];

    Guarded()
    {
        std::memset(before, kCanary, sizeof(before));
        std::memset(buf, 0x5A, sizeof(buf));
        std::memset(after, kCanary, sizeof(after));
    }
    bool canaries_intact() const
    {
        const auto ok = [](const unsigned char* p)
        { return std::all_of(p, p + 8, [](unsigned char c) { return c == kCanary; }); };
        return ok(before) && ok(after);
    }
};

void test_copyval_null_and_zero_size()
{
    _CopyVal("abc", static_cast<pstr>(nullptr), 8, ','); // must not crash
    Guarded g;
    _CopyVal("abc", g.buf, 0u, ',');
    CHECK(g.buf[0] == 0x5A); // untouched
    CHECK(g.canaries_intact());

    _CopyVal(nullptr, g.buf, sizeof(g.buf), ',');
    CHECK(g.buf[0] == '\0');
    CHECK(g.canaries_intact());
}

void test_copyval_exact_fit_and_truncation()
{
    Guarded g;
    _CopyVal("1234567", g.buf, sizeof(g.buf), ','); // 7 chars + NUL == 8: exact fit
    CHECK_STR(g.buf, "1234567");
    CHECK(g.canaries_intact());

    Guarded t;
    _CopyVal("123456789abcdef,tail", t.buf, sizeof(t.buf), ',');
    CHECK_STR(t.buf, "1234567"); // truncated to dst_size - 1
    CHECK(t.buf[7] == '\0');
    CHECK(t.canaries_intact());

    Guarded s;
    _CopyVal("ab,cdefghijkl", s.buf, sizeof(s.buf), ',');
    CHECK_STR(s.buf, "ab"); // stops at the separator
    CHECK(s.canaries_intact());

    Guarded one;
    _CopyVal("xyz", one.buf, 1, ',');
    CHECK(one.buf[0] == '\0'); // size 1: only the terminator fits
    CHECK(one.buf[1] == 0x5A);
    CHECK(one.canaries_intact());
}

void test_copyval_heap_exact_buffer()
{
    // Heap buffer of exactly dst_size bytes: ASan flags any 1-byte overrun.
    for (u32 size = 1; size <= 16; ++size)
    {
        auto buf = std::make_unique<char[]>(size);
        _CopyVal("0123456789abcdefghij", buf.get(), size, ',');
        CHECK(std::strlen(buf.get()) == size - 1);
    }
}

void test_getitem_bounds()
{
    pstr null_dst = nullptr;
    CHECK(_GetItem("a,b", 0, null_dst, 8u) == nullptr);

    Guarded g;
    CHECK(_GetItem("a,b", 0, +g.buf, 0u) == g.buf);
    CHECK(g.buf[0] == 0x5A); // dst_size == 0: untouched
    CHECK(g.canaries_intact());

    Guarded item;
    _GetItem("first, second ,third", 1, +item.buf, u32(sizeof(item.buf)));
    CHECK_STR(item.buf, "second"); // trimmed
    CHECK(item.canaries_intact());

    Guarded trunc;
    _GetItem("x,averyveryverylongitem,y", 1, +trunc.buf, u32(sizeof(trunc.buf)));
    CHECK_STR(trunc.buf, "averyve");
    CHECK(trunc.canaries_intact());

    Guarded missing;
    _GetItem("a,b", 5, +missing.buf, u32(sizeof(missing.buf)), ',', "dflt");
    CHECK_STR(missing.buf, "dflt"); // index past the end -> default
    CHECK(missing.canaries_intact());

    char arr[4];
    _GetItem("abcdef", 0, arr); // array overload passes sizeof(arr)
    CHECK_STR(arr, "abc");

    xr_string str;
    _GetItem("a, bb ,c", 1, str);
    CHECK_STR(std::string_view(str.data(), str.size()), "bb");
}

// ---------------------------------------------------------------------------------------------
// RotateLogs (#209)

using xr_test::ReadFile;
using xr_test::TempDir;
using xr_test::WriteFile;

constexpr const char* kBase = "openxray_tester";

void PlantNumberedSet(const fs::path& dir)
{
    WriteFile(dir / "openxray_tester.log", "current");
    for (int n = 1; n <= 4; ++n)
        WriteFile(dir / ("openxray_tester.log." + std::to_string(n)), "old" + std::to_string(n));
    WriteFile(dir / "openxray_tester.bkp", "legacy backup");
    WriteFile(dir / "other_user.log", "foreign");
    WriteFile(dir / "openxray_tester.txt", "foreign txt");
    WriteFile(dir / "openxray_testerX.log.1", "foreign prefix");
}

void CheckNumberedRotation(const fs::path& dir)
{
    CHECK(!fs::exists(dir / "openxray_tester.log")); // moved away, caller opens a fresh one
    CHECK_STR(ReadFile(dir / "openxray_tester.log.1"), "current");
    CHECK_STR(ReadFile(dir / "openxray_tester.log.2"), "old1");
    CHECK_STR(ReadFile(dir / "openxray_tester.log.3"), "old2");
    CHECK_STR(ReadFile(dir / "openxray_tester.log.4"), "old3"); // old .log.4 ("old4") dropped
    CHECK(!fs::exists(dir / "openxray_tester.log.5"));          // never grows past maxKeep - 1
    CHECK(!fs::exists(dir / "openxray_tester.bkp"));            // legacy pre-#209 backup removed
    CHECK_STR(ReadFile(dir / "other_user.log"), "foreign");
    CHECK_STR(ReadFile(dir / "openxray_tester.txt"), "foreign txt");
    CHECK_STR(ReadFile(dir / "openxray_testerX.log.1"), "foreign prefix");
}

void test_rotate_numbered()
{
    TempDir tmp("rotate");
    CHECK(tmp.ok());
    if (!tmp.ok())
        return;
    PlantNumberedSet(tmp.path());
    RotateLogs(tmp.path().string().c_str(), kBase, 5);
    CheckNumberedRotation(tmp.path());

    // Second rotation with no current log: shifts the set again, still capped at .log.4.
    RotateLogs(tmp.path().string().c_str(), kBase, 5);
    CHECK(!fs::exists(tmp.path() / "openxray_tester.log.1"));
    CHECK_STR(ReadFile(tmp.path() / "openxray_tester.log.2"), "current");
    CHECK_STR(ReadFile(tmp.path() / "openxray_tester.log.4"), "old2");
    CHECK(!fs::exists(tmp.path() / "openxray_tester.log.5"));
}

void test_rotate_vfs_backslash_dir()
{
    // CreateLog gets `$logs$` from update_path() in VFS form: `\tmp\...\logs\`. On POSIX
    // std::filesystem treats `\` as a file name character; RotateLogs must normalize it.
    TempDir tmp("rotate_bs");
    CHECK(tmp.ok());
    if (!tmp.ok())
        return;
    PlantNumberedSet(tmp.path());
    std::string vfs_dir = tmp.path().string() + "/";
    std::replace(vfs_dir.begin(), vfs_dir.end(), '/', '\\');
    CHECK(vfs_dir.find('/') == std::string::npos);
    RotateLogs(vfs_dir.c_str(), kBase, 5);
    CheckNumberedRotation(tmp.path());
}

void test_rotate_max_keep_edge_cases()
{
    TempDir tmp("rotate_keep");
    CHECK(tmp.ok());
    if (!tmp.ok())
        return;
    const fs::path& dir = tmp.path();

    // maxKeep == 1: only the new log may exist -> the current one is deleted, nothing numbered.
    WriteFile(dir / "openxray_tester.log", "current");
    RotateLogs(dir.string().c_str(), kBase, 1);
    CHECK(!fs::exists(dir / "openxray_tester.log"));
    CHECK(!fs::exists(dir / "openxray_tester.log.1"));

    // maxKeep == 0 is treated as 1.
    WriteFile(dir / "openxray_tester.log", "current");
    RotateLogs(dir.string().c_str(), kBase, 0);
    CHECK(!fs::exists(dir / "openxray_tester.log"));

    // Null / empty base and a missing directory are no-ops.
    WriteFile(dir / "openxray_tester.log", "current");
    RotateLogs(dir.string().c_str(), nullptr, 5);
    RotateLogs(dir.string().c_str(), "", 5);
    RotateLogs((dir / "does_not_exist").string().c_str(), kBase, 5);
    CHECK_STR(ReadFile(dir / "openxray_tester.log"), "current");
}

void test_rotate_unique_logs()
{
    TempDir tmp("rotate_unique");
    CHECK(tmp.ok());
    if (!tmp.ok())
        return;
    const fs::path& dir = tmp.path();

    // Seven timestamped logs with strictly increasing mtimes (file name order is deliberately
    // different from mtime order: day-first stamps do not sort chronologically).
    const char* const stamps[] = {
        "05-01-24_10-00-00", "01-02-24_10-00-00", "30-01-24_10-00-00", "02-01-24_09-00-00",
        "15-03-24_08-00-00", "01-01-25_00-00-00", "31-12-23_23-59-59",
    };
    const auto now = fs::file_time_type::clock::now();
    std::vector<fs::path> by_age; // oldest first
    for (size_t i = 0; i < std::size(stamps); ++i)
    {
        const fs::path p = dir / (std::string(kBase) + "_" + stamps[i] + ".log");
        WriteFile(p, stamps[i]);
        fs::last_write_time(p, now - std::chrono::hours(100 - static_cast<int>(i)));
        by_age.push_back(p);
    }
    // Look-alikes that must survive: another user whose name extends ours, a non-timestamp suffix,
    // a different extension, and the numbered current log.
    const fs::path foreign_user = dir / "openxray_tester_bob_01-01-20_00-00-00.log";
    const fs::path not_stamp = dir / "openxray_tester_crash.log";
    const fs::path other_ext = dir / "openxray_tester_01-01-20_00-00-00.txt";
    for (const fs::path& p : {foreign_user, not_stamp, other_ext})
    {
        WriteFile(p, "keep");
        fs::last_write_time(p, now - std::chrono::hours(1000));
    }

    RotateLogs(dir.string().c_str(), kBase, 5);

    // maxKeep - 1 == 4 newest timestamped logs remain, the 3 oldest are gone.
    for (size_t i = 0; i < by_age.size(); ++i)
    {
        const bool should_exist = i >= by_age.size() - 4;
        if (fs::exists(by_age[i]) != should_exist)
            std::cerr << "  " << by_age[i].filename() << (should_exist ? " missing" : " not pruned") << "\n";
        CHECK(fs::exists(by_age[i]) == should_exist);
    }
    CHECK(fs::exists(foreign_user));
    CHECK(fs::exists(not_stamp));
    CHECK(fs::exists(other_ext));

    size_t stamped = 0;
    for (const auto& entry : fs::directory_iterator(dir))
    {
        const std::string name = entry.path().filename().string();
        if (name.starts_with("openxray_tester_") && name.ends_with(".log") && name.size() == 37)
            ++stamped;
    }
    CHECK(stamped == 4u);
}

// ---------------------------------------------------------------------------------------------
// StringFromUTF8 / StringToUTF8

std::string FromUtf8Classic(const char* s)
{
    const xr_string r = StringFromUTF8(s, std::locale::classic());
    return std::string(r.data(), r.size());
}

void test_utf8_valid_ascii_roundtrip()
{
    CHECK_STR(FromUtf8Classic("hello, world"), "hello, world");
    const xr_string to = StringToUTF8("hello, world", std::locale::classic());
    CHECK_STR(std::string_view(to.data(), to.size()), "hello, world");
    CHECK_STR(FromUtf8Classic(""), "");
}

void test_utf8_malformed_yields_replacement()
{
    // The classic locale cannot narrow non-ASCII: every decoded non-ASCII code point and every
    // U+FFFD come out as '?'. What matters is the count: one '?' per ill-formed maximal subpart.
    CHECK_STR(FromUtf8Classic("a\xC3\x28"
                              "b"),
              "a?(b");                            // bad continuation, '(' kept
    CHECK_STR(FromUtf8Classic("\xC0\xAF"), "??"); // overlong '/'
    CHECK_STR(FromUtf8Classic("\xED\xA0\x80"
                              "x"),
              "???x");                                      // UTF-16 surrogate
    CHECK_STR(FromUtf8Classic("\xF4\x90\x80\x80"), "????"); // > U+10FFFF
    CHECK_STR(FromUtf8Classic("abc\xE2\x82"), "abc?");      // truncated at the end: no over-read
    CHECK_STR(FromUtf8Classic("\xFF\xFE\xFD"), "???");
    CHECK_STR(FromUtf8Classic("\x80\x80"), "??"); // lone continuation bytes
    CHECK_STR(FromUtf8Classic("\xD0\x9F"), "?");  // valid П, just not narrowable in "C"
}

void test_utf8_heap_exact_inputs()
{
    // Inputs in heap buffers of exactly strlen + 1 bytes: a decoder reading past the terminator on
    // a truncated sequence would trip ASan here.
    for (const char* s : {"\xE2", "\xE2\x82", "\xF0\x9F\x98", "\xC3", "ok\xF4"})
    {
        const size_t n = std::strlen(s) + 1;
        auto buf = std::make_unique<char[]>(n);
        std::memcpy(buf.get(), s, n);
        const std::string out = FromUtf8Classic(buf.get());
        CHECK(!out.empty());
        CHECK(out.back() == '?');
    }
}

void test_utf8_to_utf8_encodes_classic_bytes()
{
    // In the "C" locale a byte >= 0x80 does not widen to a real code point: the encoder must still
    // emit well-formed UTF-8 for it (one sequence), never a raw high byte.
    const xr_string out = StringToUTF8("a\xE9z", std::locale::classic());
    CHECK(out.size() >= 3u);
    CHECK(out.front() == 'a');
    CHECK(out.back() == 'z');
    CHECK_STR(FromUtf8Classic(out.c_str()), "a?z"); // decodes back to exactly one code point
}

// ---------------------------------------------------------------------------------------------
// Over-aligned allocations (USE_PURE_ALLOC / mimalloc)

void test_overaligned_allocations()
{
    auto check_aligned = [](void* p, size_t align, size_t bytes)
    {
        CHECK(p != nullptr);
        if (!p)
            return;
        CHECK((reinterpret_cast<std::uintptr_t>(p) % align) == 0);
        std::memset(p, 0xAB, bytes);
    };

    void* p32 = ::operator new(128, std::align_val_t{32});
    check_aligned(p32, 32, 128);
    ::operator delete(p32, std::align_val_t{32});

    void* p64 = ::operator new(256, std::align_val_t{64});
    check_aligned(p64, 64, 256);
    ::operator delete(p64, 256, std::align_val_t{64});

    void* arr64 = ::operator new[](96, std::align_val_t{64}, std::nothrow);
    check_aligned(arr64, 64, 96);
    ::operator delete[](arr64, std::align_val_t{64});

    for (size_t align : {size_t{32}, size_t{64}, size_t{128}})
    {
        void* m = Memory.mem_alloc(128, align);
        check_aligned(m, align, 128);
        Memory.mem_free(m, align);
    }

    void* r = Memory.mem_realloc(nullptr, 64, 64);
    CHECK(r != nullptr);
    if (r)
    {
        CHECK((reinterpret_cast<std::uintptr_t>(r) % 64) == 0);
        auto* bytes = static_cast<unsigned char*>(r);
        for (size_t i = 0; i < 64; ++i)
            bytes[i] = static_cast<unsigned char>(i ^ 0x5A);

        void* r2 = Memory.mem_realloc(r, 256, 64);
        CHECK(r2 != nullptr);
        if (r2)
        {
            CHECK((reinterpret_cast<std::uintptr_t>(r2) % 64) == 0);
            const auto* bytes2 = static_cast<const unsigned char*>(r2);
            bool preserved = true;
            for (size_t i = 0; i < 64; ++i)
            {
                if (bytes2[i] != static_cast<unsigned char>(i ^ 0x5A))
                {
                    preserved = false;
                    break;
                }
            }
            CHECK(preserved);
            std::memset(r2, 0xCD, 256);
            Memory.mem_free(r2, 64);
        }
        else
        {
            Memory.mem_free(r, 64);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// poolSS 4-byte-aligned slot regression (UBSan misaligned pointer load/store on odd slots)

struct PoolSlot4ByteAligned
{
    u32 a{0x11223344u};
    u32 b{0x55667788u};
    u32 c{0x99AABBCCu};

    ~PoolSlot4ByteAligned() { a = 0; }
};
static_assert(sizeof(PoolSlot4ByteAligned) == 12);
static_assert(alignof(PoolSlot4ByteAligned) == 4);

void test_poolss_unaligned_slots()
{
    poolSS<PoolSlot4ByteAligned, 8> pool;
    PoolSlot4ByteAligned* items[12]{};

    for (size_t i = 0; i < std::size(items); ++i)
    {
        items[i] = pool.create();
        CHECK(items[i] != nullptr);
        CHECK(items[i]->a == 0x11223344u);
        CHECK(items[i]->b == 0x55667788u);
        CHECK(items[i]->c == 0x99AABBCCu);
        items[i]->a = static_cast<u32>(i + 1);
    }

    CHECK(reinterpret_cast<std::uintptr_t>(items[1]) - reinterpret_cast<std::uintptr_t>(items[0]) == 12u);

    for (size_t i = 0; i < std::size(items); ++i)
    {
        CHECK(items[i]->a == static_cast<u32>(i + 1));
        pool.destroy(items[i]);
        CHECK(items[i] == nullptr);
    }

    for (size_t i = 0; i < std::size(items); ++i)
    {
        items[i] = pool.create();
        CHECK(items[i] != nullptr);
        CHECK(items[i]->a == 0x11223344u);
    }
    for (size_t i = 0; i < std::size(items); ++i)
    {
        pool.destroy(items[i]);
        CHECK(items[i] == nullptr);
    }
    pool.clear();
}

void test_select_posix_login_name()
{
    CHECK_STR(xrCore::SelectPosixLoginName("ragnar",
                                           "\xD0\x94\xD0\xB5\xD0\xBD\xD0\xB8\xD1\x81 "
                                           "\xD0\xA4\xD0\xB5\xD0\xB4\xD0\xBE\xD1\x80\xD0\xBE\xD0\xB2",
                                           "other", "other"),
              "ragnar");
    CHECK_STR(xrCore::SelectPosixLoginName("", "Full Name", "env_login", "logname"), "env_login");
    CHECK_STR(xrCore::SelectPosixLoginName(nullptr, "Full Name", "", "logname"), "logname");
    CHECK_STR(xrCore::SelectPosixLoginName(nullptr, "Full Name", nullptr, nullptr), "Full Name");
    CHECK(xrCore::SelectPosixLoginName(nullptr, "", nullptr, "") == nullptr);
}
} // namespace

int main()
{
    test_copyval_null_and_zero_size();
    test_copyval_exact_fit_and_truncation();
    test_copyval_heap_exact_buffer();
    test_getitem_bounds();

    test_rotate_numbered();
    test_rotate_vfs_backslash_dir();
    test_rotate_max_keep_edge_cases();
    test_rotate_unique_logs();

    test_utf8_valid_ascii_roundtrip();
    test_utf8_malformed_yields_replacement();
    test_utf8_heap_exact_inputs();
    test_utf8_to_utf8_encodes_classic_bytes();

    test_overaligned_allocations();
    test_poolss_unaligned_slots();
    test_select_posix_login_name();

    return xr_test::finish("core_hardening");
}
