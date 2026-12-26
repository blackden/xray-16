#pragma once

#include <SDL3/SDL_gpu.h>
#include <string>

namespace xray::render::RENDER_NAMESPACE
{
bool IsGoldenCensusActive() noexcept;
void ShaderCensusRegisterVS(SDL_GPUShader* sh, pcstr logical_name);
void ShaderCensusRegisterPS(SDL_GPUShader* sh, pcstr logical_name);
void ShaderCensusUnregisterVS(SDL_GPUShader* sh);
void ShaderCensusUnregisterPS(SDL_GPUShader* sh);
void ShaderCensusRecordDraw(SDL_GPUShader* vs, SDL_GPUShader* ps, u32 primitives);
void ShaderCensusRecordDraw(const std::string& logical_vs, const std::string& logical_ps, u32 primitives);
void ShaderCensusFlush();
} // namespace xray::render::RENDER_NAMESPACE
