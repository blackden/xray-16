#include "stdafx.h"
#include "glShaderCensus.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
struct CensusCounts
{
    u64 draw_calls{};
    u64 primitives{};
};

struct CensusState
{
    std::mutex mutex;
    bool initialized{};
    bool active{};
    std::string scene_id;
    std::unordered_map<GLuint, std::string> vs_names;
    std::unordered_map<GLuint, std::string> ps_names;
    std::unordered_map<const void*, std::pair<std::string, std::string>> pp_proto_names;
    std::unordered_map<GLuint, std::pair<std::string, std::string>> pp_names;
    std::map<std::pair<std::string, std::string>, CensusCounts> counts;

    void EnsureInit()
    {
        if (initialized)
            return;
        initialized = true;
        pcstr arg = strstr(Core.Params, "-golden ");
        if (!arg)
            return;
        char mode[16]{};
        char scene[128]{};
        if (std::sscanf(arg + xr_strlen("-golden "), "%15[a-z]:%127[A-Za-z0-9_]", mode, scene) == 2)
        {
            active = true;
            scene_id = scene;
        }
    }
};

CensusState& GetCensus()
{
    static CensusState s_census;
    return s_census;
}
} // namespace

bool IsGoldenCensusActive() noexcept
{
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.EnsureInit();
    return c.active;
}

void ShaderCensusRegisterVS(GLuint sh, pcstr logical_name)
{
    if (!sh || !logical_name || !logical_name[0])
        return;
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.EnsureInit();
    if (!c.active)
        return;
    c.vs_names[sh] = logical_name;
}

void ShaderCensusRegisterPS(GLuint sh, pcstr logical_name)
{
    if (!sh || !logical_name || !logical_name[0])
        return;
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.EnsureInit();
    if (!c.active)
        return;
    c.ps_names[sh] = logical_name;
}

void ShaderCensusRegisterPPProto(const void* pp_ptr, pcstr logical_vs, pcstr logical_ps)
{
    if (!pp_ptr)
        return;
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.EnsureInit();
    if (!c.active)
        return;
    c.pp_proto_names[pp_ptr] = {logical_vs ? logical_vs : "null", logical_ps ? logical_ps : "null"};
}

void ShaderCensusLinkPP(const void* pp_ptr, GLuint pp_id)
{
    if (!pp_ptr || !pp_id)
        return;
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.EnsureInit();
    if (!c.active)
        return;
    const auto it = c.pp_proto_names.find(pp_ptr);
    if (it != c.pp_proto_names.end())
        c.pp_names[pp_id] = it->second;
}

void ShaderCensusUnregisterVS(GLuint sh)
{
    if (!sh)
        return;
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.vs_names.erase(sh);
}

void ShaderCensusUnregisterPS(GLuint sh)
{
    if (!sh)
        return;
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.ps_names.erase(sh);
}

void ShaderCensusUnregisterPP(const void* pp_ptr, GLuint pp_id)
{
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    if (pp_ptr)
        c.pp_proto_names.erase(pp_ptr);
    if (pp_id)
        c.pp_names.erase(pp_id);
}

void ShaderCensusRecordDraw(GLuint pp, GLuint vs, GLuint ps, u32 primitives)
{
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.EnsureInit();
    if (!c.active)
        return;

    std::string logical_vs;
    std::string logical_ps;

    if (pp)
    {
        if (const auto it = c.pp_names.find(pp); it != c.pp_names.end())
        {
            logical_vs = it->second.first;
            logical_ps = it->second.second;
        }
    }
    if (logical_vs.empty() && vs)
    {
        if (const auto it = c.vs_names.find(vs); it != c.vs_names.end())
            logical_vs = it->second;
    }
    if (logical_ps.empty() && ps)
    {
        if (const auto it = c.ps_names.find(ps); it != c.ps_names.end())
            logical_ps = it->second;
    }

    if (logical_vs.empty())
        logical_vs = "null";
    if (logical_ps.empty())
        logical_ps = "null";

    auto& entry = c.counts[{std::move(logical_vs), std::move(logical_ps)}];
    entry.draw_calls += 1;
    entry.primitives += primitives;
}

void ShaderCensusFlush()
{
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.EnsureInit();
    if (!c.active)
        return;

    for (const auto& [pair, stats] : c.counts)
    {
        Msg("[GOLDEN] SHADER_CENSUS %s vs=%s ps=%s draw_calls=%llu primitives=%llu", c.scene_id.c_str(),
            pair.first.c_str(), pair.second.c_str(), static_cast<unsigned long long>(stats.draw_calls),
            static_cast<unsigned long long>(stats.primitives));
    }
    c.counts.clear();
}
} // namespace xray::render::RENDER_NAMESPACE
