// CTest `game_secure_messaging` (Issue #91 / U3): regression test verifying
// secure_messaging::{generate_key,encrypt,decrypt} handle unaligned buffers
// without s32* alignment UB while preserving byte-for-byte ciphertext and checksums.

#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "secure_messaging.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace
{
void test_seed_and_key_generation()
{
    secure_messaging::seed_generator gen;
    const s32 s1 = gen.genrate();
    const s32 s2 = gen.genrate();
    CHECK(s1 >= 0);
    CHECK(s2 >= 0);

    constexpr std::array<s32, 3> kSeeds = {0x13572468, -42, 0};
    for (const s32 seed : kSeeds)
    {
        secure_messaging::key_t key_a{};
        secure_messaging::key_t key_b{};
        const u32 len_a = secure_messaging::generate_key(seed, key_a);
        const u32 len_b = secure_messaging::generate_key(seed, key_b);

        CHECK_EQ(len_a, key_a.m_key_length);
        CHECK_EQ(len_a, len_b);
        CHECK(len_a >= secure_messaging::key_t::min_key_length);
        CHECK(len_a < secure_messaging::key_t::max_key_length);

        for (u32 i = 0; i < len_a; ++i)
            CHECK_EQ(key_a.m_key[i], key_b.m_key[i]);
    }
}

void test_crypt_alignments_and_lengths()
{
    secure_messaging::key_t key{};
    const u32 key_len = secure_messaging::generate_key(0x5A3C19E7, key);
    CHECK(key_len >= secure_messaging::key_t::min_key_length);

    constexpr std::array<u32, 11> kLengths = {0, 1, 2, 3, 4, 5, 7, 13, 32, 67, 135};
    constexpr u8 kGuardByte = 0xA5;

    for (const u32 len : kLengths)
    {
        std::vector<u8> plaintext(len);
        for (u32 i = 0; i < len; ++i)
            plaintext[i] = static_cast<u8>((i * 73u + 19u) & 0xFFu);

        std::vector<u8> expected_cipher(len);
        u32 expected_enc_csum = 0;
        u32 expected_dec_csum = 0;

        for (size_t offset = 0; offset < 4; ++offset)
        {
            alignas(8) std::array<u8, 256> arena{};
            arena.fill(kGuardByte);

            u8* buf = arena.data() + offset;
            if (len > 0)
                std::memcpy(buf, plaintext.data(), len);

            const u32 enc_csum = secure_messaging::encrypt(buf, len, key);

            if (offset == 0)
            {
                if (len > 0)
                {
                    std::memcpy(expected_cipher.data(), buf, len);
                    CHECK(std::memcmp(buf, plaintext.data(), len) != 0);
                }
                expected_enc_csum = enc_csum;
            }
            else
            {
                CHECK_EQ(enc_csum, expected_enc_csum);
                if (len > 0)
                    CHECK_EQ(std::memcmp(buf, expected_cipher.data(), len), 0);
            }

            const u32 dec_csum = secure_messaging::decrypt(buf, len, key);

            if (offset == 0)
                expected_dec_csum = dec_csum;
            else
                CHECK_EQ(dec_csum, expected_dec_csum);

            CHECK_EQ(dec_csum, enc_csum);
            if (len > 0)
                CHECK_EQ(std::memcmp(buf, plaintext.data(), len), 0);
            else
                CHECK_EQ(enc_csum, 0u);

            for (size_t i = 0; i < offset; ++i)
                CHECK_EQ(arena[i], kGuardByte);
            for (size_t i = offset + len; i < arena.size(); ++i)
                CHECK_EQ(arena[i], kGuardByte);
        }
    }
}
} // namespace

int main()
{
    Core.Initialize("game_secure_messaging", "", /*init_fs=*/false);

    test_seed_and_key_generation();
    test_crypt_alignments_and_lengths();

    Core._destroy();
    return xr_test::finish("game_secure_messaging");
}
