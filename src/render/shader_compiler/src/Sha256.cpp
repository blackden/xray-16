#include "Sha256.hpp"

#include <cstring>

namespace xray::render::shader_compiler::detail
{
namespace
{
constexpr uint32_t K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

constexpr uint32_t rotr(uint32_t x, uint32_t n) noexcept
{
    return (x >> n) | (x << (32u - n));
}
} // namespace

Sha256::Sha256() noexcept
{
    m_state[0] = 0x6a09e667u;
    m_state[1] = 0xbb67ae85u;
    m_state[2] = 0x3c6ef372u;
    m_state[3] = 0xa54ff53au;
    m_state[4] = 0x510e527fu;
    m_state[5] = 0x9b05688cu;
    m_state[6] = 0x1f83d9abu;
    m_state[7] = 0x5be0cd19u;
}

void Sha256::Update(const void* data, size_t size) noexcept
{
    if (!data || size == 0)
        return;

    const auto* bytes = static_cast<const uint8_t*>(data);
    m_bit_count += static_cast<uint64_t>(size) * 8ULL;

    if (m_buffer_len > 0)
    {
        const size_t space = 64 - m_buffer_len;
        const size_t take = size < space ? size : space;
        std::memcpy(m_buffer + m_buffer_len, bytes, take);
        m_buffer_len += take;
        bytes += take;
        size -= take;
        if (m_buffer_len == 64)
        {
            ProcessBlock(m_buffer);
            m_buffer_len = 0;
        }
    }

    while (size >= 64)
    {
        ProcessBlock(bytes);
        bytes += 64;
        size -= 64;
    }

    if (size > 0)
    {
        std::memcpy(m_buffer, bytes, size);
        m_buffer_len = size;
    }
}

void Sha256::UpdateU32(uint32_t value) noexcept
{
    const uint8_t le[4] = {
        static_cast<uint8_t>(value & 0xFFu),
        static_cast<uint8_t>((value >> 8) & 0xFFu),
        static_cast<uint8_t>((value >> 16) & 0xFFu),
        static_cast<uint8_t>((value >> 24) & 0xFFu),
    };
    Update(le, sizeof(le));
}

void Sha256::ProcessBlock(const uint8_t block[64]) noexcept
{
    uint32_t w[64]{};
    for (int i = 0; i < 16; ++i)
    {
        const size_t j = static_cast<size_t>(i) * 4;
        w[i] = (static_cast<uint32_t>(block[j]) << 24) | (static_cast<uint32_t>(block[j + 1]) << 16) |
               (static_cast<uint32_t>(block[j + 2]) << 8) | static_cast<uint32_t>(block[j + 3]);
    }
    for (int i = 16; i < 64; ++i)
    {
        const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = m_state[0];
    uint32_t b = m_state[1];
    uint32_t c = m_state[2];
    uint32_t d = m_state[3];
    uint32_t e = m_state[4];
    uint32_t f = m_state[5];
    uint32_t g = m_state[6];
    uint32_t h = m_state[7];

    for (int i = 0; i < 64; ++i)
    {
        const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t temp1 = h + S1 + ch + K[i] + w[i];
        const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    m_state[0] += a;
    m_state[1] += b;
    m_state[2] += c;
    m_state[3] += d;
    m_state[4] += e;
    m_state[5] += f;
    m_state[6] += g;
    m_state[7] += h;
}

std::array<uint8_t, 32> Sha256::Finalize() noexcept
{
    m_buffer[m_buffer_len++] = 0x80u;
    if (m_buffer_len > 56)
    {
        std::memset(m_buffer + m_buffer_len, 0, 64 - m_buffer_len);
        ProcessBlock(m_buffer);
        m_buffer_len = 0;
    }
    std::memset(m_buffer + m_buffer_len, 0, 56 - m_buffer_len);

    for (int i = 0; i < 8; ++i)
        m_buffer[56 + i] = static_cast<uint8_t>((m_bit_count >> ((7 - i) * 8)) & 0xFFu);
    ProcessBlock(m_buffer);

    std::array<uint8_t, 32> digest{};
    for (int i = 0; i < 8; ++i)
    {
        digest[i * 4 + 0] = static_cast<uint8_t>((m_state[i] >> 24) & 0xFFu);
        digest[i * 4 + 1] = static_cast<uint8_t>((m_state[i] >> 16) & 0xFFu);
        digest[i * 4 + 2] = static_cast<uint8_t>((m_state[i] >> 8) & 0xFFu);
        digest[i * 4 + 3] = static_cast<uint8_t>(m_state[i] & 0xFFu);
    }
    return digest;
}

std::string Sha256::FinalizeHex()
{
    static constexpr char hex[] = "0123456789abcdef";
    const auto digest = Finalize();
    std::string out;
    out.reserve(64);
    for (uint8_t b : digest)
    {
        out.push_back(hex[b >> 4]);
        out.push_back(hex[b & 0x0Fu]);
    }
    return out;
}

std::string Sha256::Hex(std::string_view text)
{
    Sha256 h;
    h.Update(text);
    return h.FinalizeHex();
}
} // namespace xray::render::shader_compiler::detail
