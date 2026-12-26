#pragma once

#include "Common/d3d9compat.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstdint>

namespace xray::render::RENDER_NAMESPACE
{
class SdlGpuState;

typedef enum D3D_CLEAR_FLAG
{
    D3D_CLEAR_DEPTH = 0x1L,
    D3D_CLEAR_STENCIL = 0x2L
} D3D_CLEAR_FLAG;

typedef enum D3D_COMPARISON_FUNC
{
    D3D_COMPARISON_NEVER = SDL_GPU_COMPAREOP_NEVER,
    D3D_COMPARISON_LESS = SDL_GPU_COMPAREOP_LESS,
    D3D_COMPARISON_EQUAL = SDL_GPU_COMPAREOP_EQUAL,
    D3D_COMPARISON_LESS_EQUAL = SDL_GPU_COMPAREOP_LESS_OR_EQUAL,
    D3D_COMPARISON_GREATER = SDL_GPU_COMPAREOP_GREATER,
    D3D_COMPARISON_NOT_EQUAL = SDL_GPU_COMPAREOP_NOT_EQUAL,
    D3D_COMPARISON_GREATER_EQUAL = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL,
    D3D_COMPARISON_ALWAYS = SDL_GPU_COMPAREOP_ALWAYS
} D3D_COMPARISON_FUNC;

struct XR_SDLGPU_VIEWPORT
{
    float TopLeftX{};
    float TopLeftY{};
    float Width{};
    float Height{};
    float MinDepth{0.f};
    float MaxDepth{1.f};
};

struct D3D_VIEWPORT : XR_SDLGPU_VIEWPORT
{
    using XR_SDLGPU_VIEWPORT::XR_SDLGPU_VIEWPORT;

    template <typename TopLeftCoords, typename Dimensions>
    D3D_VIEWPORT(TopLeftCoords x, TopLeftCoords y, Dimensions w, Dimensions h, float minZ, float maxZ)
        : XR_SDLGPU_VIEWPORT{
              static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h), minZ, maxZ,
          }
    {
    }
};

using D3D_QUERY = enum XR_SDLGPU_QUERY { D3D_QUERY_EVENT, D3D_QUERY_OCCLUSION };

using ID3DState = SdlGpuState;

#define DX11_ONLY(expr)                                                                                                \
    do                                                                                                                 \
    {                                                                                                                  \
    } while (0)

using IndexBufferHandle = SDL_GPUBuffer*;
using VertexBufferHandle = SDL_GPUBuffer*;
using ConstantBufferHandle = uint32_t;
using HostBufferHandle = void*;

using VertexElement = D3DVERTEXELEMENT9;
using InputElementDesc = SDL_GPUVertexAttribute;
} // namespace xray::render::RENDER_NAMESPACE
