#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace xray::render::shader_compiler::detail
{
class Sha256
{
public:
    Sha256() noexcept;

    void Update(const void* data, size_t size) noexcept;
    void Update(std::string_view text) noexcept { Update(text.data(), text.size()); }
    void UpdateU32(uint32_t value) noexcept;
    void UpdateU8(uint8_t value) noexcept { Update(&value, 1); }

    [[nodiscard]] std::array<uint8_t, 32> Finalize() noexcept;
    [[nodiscard]] std::string FinalizeHex();

    [[nodiscard]] static std::string Hex(std::string_view text);

private:
    void ProcessBlock(const uint8_t block[64]) noexcept;

    uint32_t m_state[8]{};
    uint64_t m_bit_count{};
    uint8_t m_buffer[64]{};
    size_t m_buffer_len{};
};
} // namespace xray::render::shader_compiler::detail
