#pragma once

// L2 `devtools` (M3.6 #38): read-only A-Life view for `ALifeInspector`. Implemented by L4 (game
// simulator); devtools never includes `xrGame` / `xrServerEntities`.

#include <cstdint>
#include <string>
#include <vector>

namespace xray::devtools
{
struct ALifeSummary
{
    std::uint32_t objects_total = 0;
    std::uint32_t objects_online = 0;
    std::string actor_level;
    float switch_distance = 0.0f; // online / offline radius, metres
    std::uint64_t game_time = 0;  // ALife game time, ms
};

struct ALifeObjectInfo
{
    std::uint16_t id = 0xffff;
    std::uint16_t parent_id = 0xffff; // 0xffff = no parent
    std::string name;
    std::string section;
    std::string level;
    bool online = false;
    float position[3]{};
};

class IALifeDebugDataSource
{
public:
    virtual ~IALifeDebugDataSource() = default;

    virtual bool IsAvailable() const = 0; // false: no simulator (main menu, `-nogame`)
    virtual ALifeSummary GetSummary() const = 0;
    virtual void EnumerateObjects(std::vector<ALifeObjectInfo>& out) const = 0;
};
} // namespace xray::devtools
