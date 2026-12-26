#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace xray::render::shader_compiler::detail
{
struct SpirvBindingRemap
{
    uint32_t id{};
    uint32_t set{};
    uint32_t binding{};
};

// Patches OpDecorate (DescriptorSet = 34, Binding = 33) directly in a SPIR-V word stream,
// inserting missing OpDecorate instructions in the SPIR-V annotation section when absent.
bool PatchSpirvBindings(std::vector<uint32_t>& spirv, const std::vector<SpirvBindingRemap>& remaps,
                        std::string* error = nullptr);
} // namespace xray::render::shader_compiler::detail
