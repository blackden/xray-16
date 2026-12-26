// L0 `core`: LZO1X compression/decompression tests for MIT `lzokay` replacement of `liblzo2`.
// Verifies compressible `.ltx`-like text, incompressible random data under `rtc_csize()`,
// dictionary API wrappers, and decompression of a canonical liblzo2 LZO1X-1 byte sequence.

#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "core/Compression/lzo_compressor.h"
#include "core/Compression/rt_compressor.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace
{
void test_compressible_ltx_roundtrip()
{
    std::string input;
    for (int i = 0; i < 64; ++i)
        input += "[section_" + std::to_string(i) + "]\nmax_dist = 180.0\nbase_volume = 0.95\n";

    std::vector<uint8_t> compressed(rtc_csize(static_cast<u32>(input.size())));
    const size_t csize = rtc_compress(compressed.data(), compressed.size(), input.data(), input.size());
    CHECK(csize > 0);
    CHECK(csize < input.size());

    std::vector<uint8_t> restored(input.size(), 0);
    const size_t dsize = rtc_decompress(restored.data(), restored.size(), compressed.data(), csize);
    CHECK_EQ(dsize, input.size());
    CHECK(std::memcmp(restored.data(), input.data(), input.size()) == 0);
}

void test_incompressible_random_roundtrip()
{
    constexpr size_t kLen = 4096;
    std::vector<uint8_t> input(kLen);
    uint32_t state = 0x12345678u;
    for (size_t i = 0; i < kLen; ++i)
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        input[i] = static_cast<uint8_t>(state & 0xffu);
    }

    std::vector<uint8_t> compressed(rtc_csize(static_cast<u32>(kLen)));
    const size_t csize = rtc_compress(compressed.data(), compressed.size(), input.data(), input.size());
    CHECK(csize > 0);
    CHECK(csize <= compressed.size());

    std::vector<uint8_t> restored(kLen, 0);
    const size_t dsize = rtc_decompress(restored.data(), restored.size(), compressed.data(), csize);
    CHECK_EQ(dsize, kLen);
    CHECK(restored == input);
}

void test_lzo_dict_wrapper_roundtrip()
{
    CHECK_EQ(lzo_initialize(), 0);
    CHECK(lzo_get_workmem_size() > 0);

    const std::string payload = "xray_dict_api_roundtrip_payload_"
                                "xray_dict_api_roundtrip_payload_"
                                "xray_dict_api_roundtrip_payload_";
    std::vector<uint8_t> work(lzo_get_workmem_size());
    std::vector<uint8_t> compressed(rtc_csize(static_cast<u32>(payload.size())));
    u32 outSize = static_cast<u32>(compressed.size());
    const int rc = lzo_compress_dict(payload.data(), static_cast<u32>(payload.size()), compressed.data(), outSize,
                                     work.data(), nullptr, 0);
    CHECK_EQ(rc, 0);
    CHECK(outSize > 0);

    std::vector<uint8_t> restored(payload.size(), 0);
    u32 decSize = static_cast<u32>(restored.size());
    const int dc = lzo_decompress_dict(compressed.data(), outSize, restored.data(), decSize, nullptr, nullptr, 0);
    CHECK_EQ(dc, 0);
    CHECK_EQ(decSize, static_cast<u32>(payload.size()));
    CHECK(std::memcmp(restored.data(), payload.data(), payload.size()) == 0);
}

void test_canonical_liblzo2_vector()
{
    // Produced by liblzo2 lzo1x_1_compress() from "STALKER_COP_LZO1X_COMPAT_TEST_" * 8 + "END" (243 bytes).
    static constexpr std::array<uint8_t, 57> kLzo1xBytes = {
        0x00, 0x0c, 0x53, 0x54, 0x41, 0x4c, 0x4b, 0x45, 0x52, 0x5f, 0x43, 0x4f, 0x50, 0x5f, 0x4c,
        0x5a, 0x4f, 0x31, 0x58, 0x5f, 0x43, 0x4f, 0x4d, 0x50, 0x41, 0x54, 0x5f, 0x54, 0x45, 0x53,
        0x54, 0x5f, 0x20, 0xa3, 0x74, 0x00, 0x0e, 0x58, 0x5f, 0x43, 0x4f, 0x4d, 0x50, 0x41, 0x54,
        0x5f, 0x54, 0x45, 0x53, 0x54, 0x5f, 0x45, 0x4e, 0x44, 0x11, 0x00, 0x00,
    };

    std::string expected;
    for (int i = 0; i < 8; ++i)
        expected += "STALKER_COP_LZO1X_COMPAT_TEST_";
    expected += "END";

    std::vector<uint8_t> restored(expected.size(), 0);
    const size_t dsize = rtc_decompress(restored.data(), restored.size(), kLzo1xBytes.data(), kLzo1xBytes.size());
    CHECK_EQ(dsize, expected.size());
    CHECK(std::memcmp(restored.data(), expected.data(), expected.size()) == 0);
}
} // namespace

int main()
{
    rtc_initialize();
    test_compressible_ltx_roundtrip();
    test_incompressible_random_roundtrip();
    test_lzo_dict_wrapper_roundtrip();
    test_canonical_liblzo2_vector();
    return xr_test::finish("core_lzo_roundtrip");
}
