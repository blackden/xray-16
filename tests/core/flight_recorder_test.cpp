#include "common/xr_test.hpp"

#include "core/Debug/FlightRecorder.h"
#include "core/log.h"
#include "core/xrCore.h"
#include "core/xrDebug.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace
{
using xray::core::DumpFlightRecorder;
using xray::core::FlightEventKind;
using xray::core::RecordFlightEvent;
using xray::core::ResetFlightRecorderForTests;

void test_empty_and_reset()
{
    ResetFlightRecorderForTests();
    char buf[256] = "dirty";
    const size_t n = DumpFlightRecorder(buf, sizeof(buf));
    CHECK_EQ(n, size_t{0});
    CHECK_STR(buf, "");
}

void test_single_and_multi_events()
{
    ResetFlightRecorderForTests();

    RecordFlightEvent(FlightEventKind::EngineInit, "boot");
    RecordFlightEvent(FlightEventKind::LevelLoad, "zaton");
    RecordFlightEvent(FlightEventKind::AssetOpen, "actor.ogf");
    RecordFlightEvent(FlightEventKind::LuaCall, "main_menu");
    RecordFlightEvent(FlightEventKind::EventBus, "tick");
    RecordFlightEvent(FlightEventKind::NetSave, "autosave.scop");
    RecordFlightEvent(FlightEventKind::Shutdown, "exit");

    char buf[4096]{};
    const size_t n = DumpFlightRecorder(buf, sizeof(buf));
    CHECK(n > 0);
    CHECK_EQ(std::strlen(buf), n);

    const std::string dump(buf, n);
    const char* expected[] = {
        "[#1 ", "EngineInit] boot\n",   "[#2 ", "LevelLoad] zaton\n", "[#3 ", "AssetOpen] actor.ogf\n",
        "[#4 ", "LuaCall] main_menu\n", "[#5 ", "EventBus] tick\n",   "[#6 ", "NetSave] autosave.scop\n",
        "[#7 ", "Shutdown] exit\n",
    };

    size_t prev_pos = 0;
    for (const char* needle : expected)
    {
        const size_t pos = dump.find(needle, prev_pos);
        CHECK(pos != std::string::npos);
        if (pos != std::string::npos)
            prev_pos = pos;
    }
}

void test_wraparound_retains_last_64()
{
    ResetFlightRecorderForTests();

    for (int i = 0; i < 100; ++i)
    {
        char detail[32]{};
        std::snprintf(detail, sizeof(detail), "evt_%03d", i);
        RecordFlightEvent(FlightEventKind::EventBus, detail);
    }

    char buf[8192]{};
    const size_t n = DumpFlightRecorder(buf, sizeof(buf));
    CHECK(n > 0);
    CHECK_EQ(std::strlen(buf), n);

    const std::string dump(buf, n);
    CHECK(dump.find("evt_000") == std::string::npos);
    CHECK(dump.find("evt_035") == std::string::npos);

    const size_t lines = static_cast<size_t>(std::count(dump.begin(), dump.end(), '\n'));
    CHECK_EQ(lines, size_t{64});

    size_t prev_pos = 0;
    for (int i = 36; i < 100; ++i)
    {
        char needle[32]{};
        std::snprintf(needle, sizeof(needle), "evt_%03d\n", i);
        const size_t pos = dump.find(needle, prev_pos);
        CHECK(pos != std::string::npos);
        if (pos != std::string::npos)
            prev_pos = pos;
    }
}

void test_nullptr_and_detail_truncation()
{
    ResetFlightRecorderForTests();

    RecordFlightEvent(FlightEventKind::AssetOpen, nullptr);
    const std::string long_detail(120, 'X');
    RecordFlightEvent(FlightEventKind::LuaCall, long_detail.c_str());
    RecordFlightEvent(FlightEventKind::NetSave, "line1\nline2\rline3");

    char buf[2048]{};
    const size_t n = DumpFlightRecorder(buf, sizeof(buf));
    CHECK(n > 0);
    const std::string dump(buf, n);

    CHECK(dump.find("AssetOpen] \n") != std::string::npos);

    const std::string expected_trunc = "LuaCall] " + std::string(71, 'X') + "\n";
    CHECK(dump.find(expected_trunc) != std::string::npos);
    CHECK(dump.find(std::string(72, 'X')) == std::string::npos);

    CHECK(dump.find("NetSave] line1 line2 line3\n") != std::string::npos);
}

void test_small_buffer_and_zero_capacity()
{
    ResetFlightRecorderForTests();
    RecordFlightEvent(FlightEventKind::EngineInit, "hello_world");

    CHECK_EQ(DumpFlightRecorder(nullptr, 16), size_t{0});

    char untouched = 'Z';
    CHECK_EQ(DumpFlightRecorder(&untouched, 0), size_t{0});
    CHECK_EQ(untouched, 'Z');

    char one[2] = {'A', 'B'};
    CHECK_EQ(DumpFlightRecorder(one, 1), size_t{0});
    CHECK_EQ(one[0], '\0');
    CHECK_EQ(one[1], 'B');

    char small[16]{};
    const size_t n = DumpFlightRecorder(small, sizeof(small));
    CHECK_EQ(n, size_t{15});
    CHECK_EQ(small[15], '\0');
    CHECK_EQ(std::strlen(small), size_t{15});
}

void test_multithreaded_recording()
{
    ResetFlightRecorderForTests();

    constexpr int kThreads = 4;
    constexpr int kPerThread = 200;
    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t)
    {
        threads.emplace_back(
            [t]()
            {
                for (int i = 0; i < kPerThread; ++i)
                {
                    char detail[48]{};
                    std::snprintf(detail, sizeof(detail), "t%d_%03d", t, i);
                    RecordFlightEvent(FlightEventKind::AssetOpen, detail);
                }
            });
    }
    for (auto& th : threads)
        th.join();

    char buf[8192]{};
    const size_t n = DumpFlightRecorder(buf, sizeof(buf));
    CHECK(n > 0);
    CHECK_EQ(std::strlen(buf), n);

    std::istringstream iss(std::string(buf, n));
    std::string line;
    size_t count = 0;
    u64 prev_seq = 0;
    while (std::getline(iss, line))
    {
        ++count;
        CHECK(line.rfind("[#", 0) == 0);
        const size_t space_pos = line.find(' ');
        CHECK(space_pos != std::string::npos);
        const u64 seq = std::stoull(line.substr(2, space_pos - 2));
        CHECK(seq > prev_seq);
        prev_seq = seq;
        CHECK(line.find("AssetOpen] t") != std::string::npos);
    }
    CHECK_EQ(count, size_t{64});
}

void test_gather_info_integration()
{
    ResetFlightRecorderForTests();
    RecordFlightEvent(FlightEventKind::EngineInit, "gather_boot");
    RecordFlightEvent(FlightEventKind::LevelLoad, "gather_zaton");

    std::vector<std::string> captured_logs;
    const auto prev_cb = SetLogCB(LogCallback(
        [](void* ctx, const char* s)
        {
            auto* vec = static_cast<std::vector<std::string>*>(ctx);
            vec->emplace_back(s ? s : "");
        },
        &captured_logs));

    string4096 assertionInfo{};
    const std::string huge_desc(3800, 'D');
    xrDebug::GatherInfo(assertionInfo, sizeof(assertionInfo), DEBUG_INFO, "expr_check", huge_desc.c_str(), "arg0",
                        "arg1");

    SetLogCB(prev_cb);

    bool found_header = false;
    bool found_boot = false;
    bool found_zaton = false;
    for (const std::string& line : captured_logs)
    {
        if (line.find("Flight Recorder") != std::string::npos)
            found_header = true;
        if (line.find("gather_boot") != std::string::npos)
            found_boot = true;
        if (line.find("gather_zaton") != std::string::npos)
            found_zaton = true;
    }

    CHECK(found_header);
    CHECK(found_boot);
    CHECK(found_zaton);

    // GatherInfo must leave >= 512 bytes of headroom in string4096 so Fail()'s xr_strcat
    // cannot hit ERANGE and clear assertionInfo[0] = '\0'.
    const size_t len = std::strlen(assertionInfo);
    CHECK(len > 0);
    CHECK(len <= sizeof(assertionInfo) - 512);

    const int cat_rc = xr_strcat(assertionInfo, "\r\nPress CANCEL to abort execution\r\n"
                                                "Press TRY AGAIN to continue execution\r\n"
                                                "Press CONTINUE to continue execution\r\n");
    CHECK_EQ(cat_rc, 0);
    CHECK(assertionInfo[0] != '\0');
}
} // namespace

int main()
{
    test_empty_and_reset();
    test_single_and_multi_events();
    test_wraparound_retains_last_64();
    test_nullptr_and_detail_truncation();
    test_small_buffer_and_zero_capacity();
    test_multithreaded_recording();
    test_gather_info_integration();

    return xr_test::finish("core_flight_recorder");
}
