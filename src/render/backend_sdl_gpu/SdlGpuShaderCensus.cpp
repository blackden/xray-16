#include "stdafx.h"
#include "SdlGpuShaderCensus.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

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
    std::once_flag init_flag;
    std::atomic<bool> active{false};
    std::mutex mutex;
    std::string scene_id;
    std::unordered_map<SDL_GPUShader*, std::string> vs_names;
    std::unordered_map<SDL_GPUShader*, std::string> ps_names;
    std::map<std::pair<std::string, std::string>, CensusCounts> counts;

    void EnsureInit()
    {
        std::call_once(init_flag,
                       [this]()
                       {
                           pcstr arg = strstr(Core.Params, "-golden ");
                           if (!arg)
                               return;
                           char mode[16]{};
                           char scene[128]{};
                           if (std::sscanf(arg + xr_strlen("-golden "), "%15[a-z]:%127[A-Za-z0-9_]", mode, scene) == 2)
                           {
                               scene_id = scene;
                               active.store(true, std::memory_order_relaxed);
                           }
                       });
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
    c.EnsureInit();
    return c.active.load(std::memory_order_relaxed);
}

void ShaderCensusRegisterVS(SDL_GPUShader* sh, pcstr logical_name)
{
    if (!sh || !logical_name)
        return;
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.vs_names[sh] = logical_name;
}

void ShaderCensusRegisterPS(SDL_GPUShader* sh, pcstr logical_name)
{
    if (!sh || !logical_name)
        return;
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.ps_names[sh] = logical_name;
}

void ShaderCensusUnregisterVS(SDL_GPUShader* sh)
{
    if (!sh)
        return;
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.vs_names.erase(sh);
}

void ShaderCensusUnregisterPS(SDL_GPUShader* sh)
{
    if (!sh)
        return;
    auto& c = GetCensus();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.ps_names.erase(sh);
}

void ShaderCensusRecordDraw(SDL_GPUShader* vs, SDL_GPUShader* ps, u32 primitives)
{
    auto& c = GetCensus();
    c.EnsureInit();
    if (!c.active.load(std::memory_order_relaxed))
        return;

    std::lock_guard<std::mutex> lock(c.mutex);

    std::string vs_name = "null";
    if (vs)
    {
        if (const auto it = c.vs_names.find(vs); it != c.vs_names.end() && !it->second.empty())
            vs_name = it->second;
        else if (const auto* meta = HW.FindShaderMeta(vs); meta && !meta->logical_name.empty())
            vs_name = meta->logical_name;
    }

    std::string ps_name = "null";
    if (ps)
    {
        if (const auto it = c.ps_names.find(ps); it != c.ps_names.end() && !it->second.empty())
            ps_name = it->second;
        else if (const auto* meta = HW.FindShaderMeta(ps); meta && !meta->logical_name.empty())
            ps_name = meta->logical_name;
    }

    auto& entry = c.counts[{vs_name, ps_name}];
    entry.draw_calls += 1;
    entry.primitives += primitives;
}

void ShaderCensusRecordDraw(const std::string& logical_vs, const std::string& logical_ps, u32 primitives)
{
    auto& c = GetCensus();
    c.EnsureInit();
    if (!c.active.load(std::memory_order_relaxed))
        return;

    std::lock_guard<std::mutex> lock(c.mutex);

    const std::string vs = logical_vs.empty() ? "null" : logical_vs;
    const std::string ps = logical_ps.empty() ? "null" : logical_ps;
    auto& entry = c.counts[{vs, ps}];
    entry.draw_calls += 1;
    entry.primitives += primitives;
}

void ShaderCensusFlush()
{
    auto& c = GetCensus();
    c.EnsureInit();
    if (!c.active.load(std::memory_order_relaxed))
        return;

    std::lock_guard<std::mutex> lock(c.mutex);

    for (const auto& [pair, stats] : c.counts)
    {
        Msg("[GOLDEN] SHADER_CENSUS %s vs=%s ps=%s draw_calls=%llu primitives=%llu", c.scene_id.c_str(),
            pair.first.c_str(), pair.second.c_str(), static_cast<unsigned long long>(stats.draw_calls),
            static_cast<unsigned long long>(stats.primitives));
    }
    c.counts.clear();
}
} // namespace xray::render::RENDER_NAMESPACE
