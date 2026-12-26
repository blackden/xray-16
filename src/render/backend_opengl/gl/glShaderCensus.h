#pragma once

namespace xray::render::RENDER_NAMESPACE
{
bool IsGoldenCensusActive() noexcept;
void ShaderCensusRegisterVS(GLuint sh, pcstr logical_name);
void ShaderCensusRegisterPS(GLuint sh, pcstr logical_name);
void ShaderCensusRegisterPPProto(const void* pp_ptr, pcstr logical_vs, pcstr logical_ps);
void ShaderCensusLinkPP(const void* pp_ptr, GLuint pp_id);
void ShaderCensusUnregisterVS(GLuint sh);
void ShaderCensusUnregisterPS(GLuint sh);
void ShaderCensusUnregisterPP(const void* pp_ptr, GLuint pp_id);
void ShaderCensusRecordDraw(GLuint pp, GLuint vs, GLuint ps, u32 primitives);
void ShaderCensusFlush();
} // namespace xray::render::RENDER_NAMESPACE
