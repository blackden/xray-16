#include "SpirvPatcher.hpp"

#include <unordered_map>

namespace xray::render::shader_compiler::detail
{
namespace
{
constexpr uint32_t kSpirvMagic = 0x07230203u;
constexpr uint16_t kOpDecorate = 71u;
constexpr uint32_t kDecorationBinding = 33u;
constexpr uint32_t kDecorationDescriptorSet = 34u;

bool is_pre_type_section_opcode(uint16_t op) noexcept
{
    // SPIR-V logical layout sections before Types/Constants/Variables:
    // Capabilities(17), Extensions(10), ExtInstImport(11), MemoryModel(14),
    // EntryPoint(15), ExecutionMode(16, 331), Debug(2..7, 330), Annotations(71..75, 332, 5632..5633).
    switch (op)
    {
    case 2:
    case 3:
    case 4:
    case 5:
    case 6:
    case 7:
    case 10:
    case 11:
    case 14:
    case 15:
    case 16:
    case 17:
    case 71:
    case 72:
    case 73:
    case 74:
    case 75:
    case 330:
    case 331:
    case 332:
    case 5632:
    case 5633:
        return true;
    default:
        return false;
    }
}
} // namespace

bool PatchSpirvBindings(std::vector<uint32_t>& spirv, const std::vector<SpirvBindingRemap>& remaps, std::string* error)
{
    if (remaps.empty())
        return true;

    if (spirv.size() < 5 || spirv[0] != kSpirvMagic)
    {
        if (error)
            *error = "Invalid SPIR-V header for binding patch";
        return false;
    }

    struct State
    {
        uint32_t set{};
        uint32_t binding{};
        bool has_set{};
        bool has_binding{};
    };

    std::unordered_map<uint32_t, State> states;
    states.reserve(remaps.size());
    for (const auto& r : remaps)
        states[r.id] = State{r.set, r.binding, false, false};

    size_t insert_pos = spirv.size();
    bool found_insert_pos = false;

    size_t idx = 5;
    while (idx < spirv.size())
    {
        const uint32_t inst = spirv[idx];
        const uint32_t wc = inst >> 16;
        const uint16_t op = static_cast<uint16_t>(inst & 0xFFFFu);
        if (wc == 0 || idx + wc > spirv.size())
        {
            if (error)
                *error = "Malformed SPIR-V instruction stream";
            return false;
        }

        if (!found_insert_pos && !is_pre_type_section_opcode(op))
        {
            insert_pos = idx;
            found_insert_pos = true;
        }

        if (op == kOpDecorate && wc >= 4)
        {
            const uint32_t target_id = spirv[idx + 1];
            const auto it = states.find(target_id);
            if (it != states.end())
            {
                const uint32_t decor = spirv[idx + 2];
                if (decor == kDecorationDescriptorSet)
                {
                    spirv[idx + 3] = it->second.set;
                    it->second.has_set = true;
                }
                else if (decor == kDecorationBinding)
                {
                    spirv[idx + 3] = it->second.binding;
                    it->second.has_binding = true;
                }
            }
        }

        idx += wc;
    }

    std::vector<uint32_t> extra_decorations;
    for (const auto& r : remaps)
    {
        const auto& st = states[r.id];
        if (!st.has_set)
        {
            extra_decorations.push_back((4u << 16) | kOpDecorate);
            extra_decorations.push_back(r.id);
            extra_decorations.push_back(kDecorationDescriptorSet);
            extra_decorations.push_back(st.set);
        }
        if (!st.has_binding)
        {
            extra_decorations.push_back((4u << 16) | kOpDecorate);
            extra_decorations.push_back(r.id);
            extra_decorations.push_back(kDecorationBinding);
            extra_decorations.push_back(st.binding);
        }
    }

    if (!extra_decorations.empty())
    {
        spirv.insert(spirv.begin() + static_cast<std::ptrdiff_t>(insert_pos), extra_decorations.begin(),
                     extra_decorations.end());
    }

    return true;
}
} // namespace xray::render::shader_compiler::detail
