#include "stdafx.h"
#pragma hdrstop

#include "shared/BufferUtils.h"

#include <FlexibleVertexFormat.h>

#include <atomic>
#include <thread>
#include <vector>

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
constexpr u32 VertexUsageList[] = {
    3,   // D3DDECLUSAGE_POSITION
    ~0u, // D3DDECLUSAGE_BLENDWEIGHT
    ~0u, // D3DDECLUSAGE_BLENDINDICES
    5,   // D3DDECLUSAGE_NORMAL
    ~0u, // D3DDECLUSAGE_PSIZE
    8,   // D3DDECLUSAGE_TEXCOORD
    4,   // D3DDECLUSAGE_TANGENT
    6,   // D3DDECLUSAGE_BINORMAL
    ~0u, // D3DDECLUSAGE_TESSFACTOR
    3,   // D3DDECLUSAGE_POSITIONT
    0,   // D3DDECLUSAGE_COLOR
    7,   // D3DDECLUSAGE_FOG
    ~0u, // D3DDECLUSAGE_DEPTH
    ~0u, // D3DDECLUSAGE_SAMPLE
};

SDL_GPUVertexElementFormat ConvertDeclType(u8 decl_type) noexcept
{
    switch (decl_type)
    {
    case D3DDECLTYPE_FLOAT1:
        return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;
    case D3DDECLTYPE_FLOAT2:
        return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    case D3DDECLTYPE_FLOAT3:
        return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    case D3DDECLTYPE_FLOAT4:
        return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    case D3DDECLTYPE_D3DCOLOR:
    case D3DDECLTYPE_UBYTE4N:
        return SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM;
    case D3DDECLTYPE_UBYTE4:
        return SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4;
    case D3DDECLTYPE_SHORT2:
        return SDL_GPU_VERTEXELEMENTFORMAT_SHORT2;
    case D3DDECLTYPE_SHORT4:
        return SDL_GPU_VERTEXELEMENTFORMAT_SHORT4;
    case D3DDECLTYPE_SHORT2N:
        return SDL_GPU_VERTEXELEMENTFORMAT_SHORT2_NORM;
    case D3DDECLTYPE_SHORT4N:
        return SDL_GPU_VERTEXELEMENTFORMAT_SHORT4_NORM;
    case D3DDECLTYPE_USHORT2N:
        return SDL_GPU_VERTEXELEMENTFORMAT_USHORT2_NORM;
    case D3DDECLTYPE_USHORT4N:
        return SDL_GPU_VERTEXELEMENTFORMAT_USHORT4_NORM;
    case D3DDECLTYPE_FLOAT16_2:
        return SDL_GPU_VERTEXELEMENTFORMAT_HALF2;
    case D3DDECLTYPE_FLOAT16_4:
        return SDL_GPU_VERTEXELEMENTFORMAT_HALF4;
    default:
        return SDL_GPU_VERTEXELEMENTFORMAT_INVALID;
    }
}

SDL_GPUBuffer* CreateStaticGpuBuffer(SDL_GPUBufferUsageFlags usage, const void* data, u32 size_bytes,
                                     const char* debug_name)
{
    SDL_GPUDevice* dev = HW.GetGpuDevice();
    if (!dev || size_bytes == 0)
        return nullptr;

    SDL_GPUBufferCreateInfo ci{};
    ci.usage = usage;
    ci.size = size_bytes;
    SDL_GPUBuffer* buf = SDL_CreateGPUBuffer(dev, &ci);
    if (!buf)
        return nullptr;

    if (debug_name)
        SDL_SetGPUBufferName(dev, buf, debug_name);

    if (data)
        HW.Tape().QueueBufferUpload(buf, 0, data, size_bytes, false);

    return buf;
}
} // namespace

u32 GetFVFVertexSize(u32 FVF)
{
    return static_cast<u32>(::FVF::ComputeVertexSize(FVF));
}

u32 GetDeclVertexSize(const VertexElement* decl, u32 Stream)
{
    return static_cast<u32>(::FVF::ComputeVertexSize(decl, Stream));
}

u32 GetDeclLength(const VertexElement* decl)
{
    return static_cast<u32>(::FVF::GetDeclLength(decl));
}

void ConvertVertexDeclaration(const xr_vector<VertexElement>& declIn, xr_vector<InputElementDesc>& declOut)
{
    declOut.clear();
    for (const D3DVERTEXELEMENT9& desc : declIn)
    {
        if (desc.Stream == 0xFF)
            break;

        const u32 base_loc =
            (desc.Usage < sizeof(VertexUsageList) / sizeof(VertexUsageList[0])) ? VertexUsageList[desc.Usage] : ~0u;
        if (base_loc == ~0u)
            continue;

        const SDL_GPUVertexElementFormat fmt = ConvertDeclType(desc.Type);
        if (fmt == SDL_GPU_VERTEXELEMENTFORMAT_INVALID)
            continue;

        SDL_GPUVertexAttribute attr{};
        attr.location = base_loc + desc.UsageIndex;
        attr.buffer_slot = desc.Stream;
        attr.format = fmt;
        attr.offset = desc.Offset;
        declOut.push_back(attr);
    }
}

void ConvertVertexDeclaration(const VertexElement* dxdecl, SDeclaration* decl)
{
    if (!decl)
        return;
    decl->vertex_stride = GetDeclVertexSize(dxdecl, 0);
    ConvertVertexDeclaration(decl->dcl_code, decl->gpu_attrs);
}

//-----------------------------------------------------------------------------
VertexStagingBuffer::~VertexStagingBuffer()
{
    Destroy();
}

void VertexStagingBuffer::Create(size_t size, bool allowReadBack /*= false*/)
{
    m_Size = size;
    m_AllowReadBack = allowReadBack;
    m_HostBuffer = xr_alloc<u8>(size);
    AddRef();
}

bool VertexStagingBuffer::IsValid() const
{
    return m_DeviceBuffer != nullptr;
}

void* VertexStagingBuffer::Map(size_t offset /*= 0*/, size_t size /*= 0*/, bool read /*= false*/)
{
    VERIFY2(m_HostBuffer, "Buffer wasn't created or already discarded");
    VERIFY2(!read || m_AllowReadBack, "Can't read from write only buffer");
    VERIFY2((size + offset) <= m_Size, "Map region is too large");
    return static_cast<u8*>(m_HostBuffer) + offset;
}

void VertexStagingBuffer::Unmap(bool doFlush /*= false*/)
{
    if (!doFlush)
        return;

    VERIFY2(!m_DeviceBuffer, "Attempting to upload buffer twice");
    VERIFY(m_HostBuffer && m_Size);

    m_DeviceBuffer = CreateStaticGpuBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, m_HostBuffer, static_cast<u32>(m_Size),
                                           "VertexStagingBuffer");
    if (m_DeviceBuffer)
        HW.RegisterStaticVBData(m_DeviceBuffer, m_HostBuffer, m_Size);

    if (!m_AllowReadBack)
        DiscardHostBuffer();
}

VertexBufferHandle VertexStagingBuffer::GetBufferHandle() const
{
    return m_DeviceBuffer;
}

void VertexStagingBuffer::Destroy()
{
    DiscardHostBuffer();
    m_Size = 0;
    if (m_DeviceBuffer)
    {
        HW.UnregisterStaticVBData(m_DeviceBuffer);
        HW.UnregisterWidenedVB(m_DeviceBuffer);
        if (HW.GetGpuDevice())
            SDL_ReleaseGPUBuffer(HW.GetGpuDevice(), m_DeviceBuffer);
        m_DeviceBuffer = nullptr;
    }
}

void VertexStagingBuffer::DiscardHostBuffer()
{
    if (m_HostBuffer)
        xr_free(m_HostBuffer);
}

size_t VertexStagingBuffer::GetSystemMemoryUsage() const
{
    return m_HostBuffer ? m_Size : 0;
}

size_t VertexStagingBuffer::GetVideoMemoryUsage() const
{
    return m_DeviceBuffer ? m_Size : 0;
}

//-----------------------------------------------------------------------------
IndexStagingBuffer::~IndexStagingBuffer()
{
    Destroy();
}

void IndexStagingBuffer::Create(size_t size, bool allowReadBack /*= false*/, bool /*managed = true*/)
{
    m_Size = size;
    m_AllowReadBack = allowReadBack;
    m_HostBuffer = xr_alloc<u8>(size);
    AddRef();
}

bool IndexStagingBuffer::IsValid() const
{
    return m_DeviceBuffer != nullptr;
}

void* IndexStagingBuffer::Map(size_t offset /*= 0*/, size_t size /*= 0*/, bool read /*= false*/)
{
    VERIFY2(m_HostBuffer, "Buffer wasn't created or already discarded");
    VERIFY2(!read || m_AllowReadBack, "Can't read from write only buffer");
    VERIFY2((size + offset) <= m_Size, "Map region is too large");
    return static_cast<u8*>(m_HostBuffer) + offset;
}

void IndexStagingBuffer::Unmap(bool doFlush /*= false*/)
{
    if (!doFlush)
        return;

    VERIFY2(!m_DeviceBuffer, "Attempting to upload buffer twice");
    VERIFY(m_HostBuffer && m_Size);

    m_DeviceBuffer =
        CreateStaticGpuBuffer(SDL_GPU_BUFFERUSAGE_INDEX, m_HostBuffer, static_cast<u32>(m_Size), "IndexStagingBuffer");

    if (!m_AllowReadBack)
        DiscardHostBuffer();
}

IndexBufferHandle IndexStagingBuffer::GetBufferHandle() const
{
    return m_DeviceBuffer;
}

void IndexStagingBuffer::Destroy()
{
    DiscardHostBuffer();
    m_Size = 0;
    if (m_DeviceBuffer)
    {
        if (HW.GetGpuDevice())
            SDL_ReleaseGPUBuffer(HW.GetGpuDevice(), m_DeviceBuffer);
        m_DeviceBuffer = nullptr;
    }
}

void IndexStagingBuffer::DiscardHostBuffer()
{
    if (m_HostBuffer)
        xr_free(m_HostBuffer);
}

size_t IndexStagingBuffer::GetSystemMemoryUsage() const
{
    return m_HostBuffer ? m_Size : 0;
}

size_t IndexStagingBuffer::GetVideoMemoryUsage() const
{
    return m_DeviceBuffer ? m_Size : 0;
}

//-----------------------------------------------------------------------------
VertexStreamBuffer::~VertexStreamBuffer()
{
    Destroy();
}

void VertexStreamBuffer::Create(size_t size)
{
    SDL_GPUDevice* dev = HW.GetGpuDevice();
    if (!dev || size == 0)
        return;

    auto ring = std::make_unique<SdlGpuStreamRing>();
    if (!ring->Create(dev, SDL_GPU_BUFFERUSAGE_VERTEX, static_cast<u32>(size), "VertexStreamBuffer"))
        return;

    m_DeviceBuffer = ring->Buffer();
    HW.Tape().RegisterStreamRing(ring.get());
    HW.RegisterStreamRing(m_DeviceBuffer, std::move(ring));
    AddRef();
}

void VertexStreamBuffer::Destroy()
{
    if (!m_DeviceBuffer)
        return;
    HW.UnregisterStreamRing(m_DeviceBuffer);
    m_DeviceBuffer = nullptr;
}

void* VertexStreamBuffer::Map(size_t offset, size_t size, bool flush /*= false*/)
{
    SdlGpuStreamRing* ring = HW.FindStreamRing(m_DeviceBuffer);
    VERIFY(ring);
    return ring ? ring->Map(HW.GetGpuDevice(), static_cast<u32>(offset), static_cast<u32>(size), flush) : nullptr;
}

void VertexStreamBuffer::Unmap()
{
    if (SdlGpuStreamRing* ring = HW.FindStreamRing(m_DeviceBuffer))
        ring->Unmap(HW.GetGpuDevice());
}

bool VertexStreamBuffer::IsValid() const
{
    return m_DeviceBuffer != nullptr;
}

//-----------------------------------------------------------------------------
IndexStreamBuffer::~IndexStreamBuffer()
{
    Destroy();
}

void IndexStreamBuffer::Create(size_t size)
{
    SDL_GPUDevice* dev = HW.GetGpuDevice();
    if (!dev || size == 0)
        return;

    auto ring = std::make_unique<SdlGpuStreamRing>();
    if (!ring->Create(dev, SDL_GPU_BUFFERUSAGE_INDEX, static_cast<u32>(size), "IndexStreamBuffer"))
        return;

    m_DeviceBuffer = ring->Buffer();
    HW.Tape().RegisterStreamRing(ring.get());
    HW.RegisterStreamRing(m_DeviceBuffer, std::move(ring));
    AddRef();
}

void IndexStreamBuffer::Destroy()
{
    if (!m_DeviceBuffer)
        return;
    HW.UnregisterStreamRing(m_DeviceBuffer);
    m_DeviceBuffer = nullptr;
}

void* IndexStreamBuffer::Map(size_t offset, size_t size, bool flush /*= false*/)
{
    SdlGpuStreamRing* ring = HW.FindStreamRing(m_DeviceBuffer);
    VERIFY(ring);
    return ring ? ring->Map(HW.GetGpuDevice(), static_cast<u32>(offset), static_cast<u32>(size), flush) : nullptr;
}

void IndexStreamBuffer::Unmap()
{
    if (SdlGpuStreamRing* ring = HW.FindStreamRing(m_DeviceBuffer))
        ring->Unmap(HW.GetGpuDevice());
}

bool IndexStreamBuffer::IsValid() const
{
    return m_DeviceBuffer != nullptr;
}

namespace
{
template <typename BufferT> bool ExerciseBufferAtomicRefcount()
{
    constexpr u32 kThreads = 4;
    constexpr u32 kIters = 2000;

    BufferT buf;
    buf.AddRef();

    std::atomic<bool> start{false};
    std::atomic<bool> ok{true};
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (u32 t = 0; t < kThreads; ++t)
    {
        workers.emplace_back(
            [&]()
            {
                while (!start.load(std::memory_order_acquire))
                    std::this_thread::yield();
                for (u32 i = 0; i < kIters; ++i)
                {
                    buf.AddRef();
                    if (buf.Release() == 0u)
                        ok.store(false, std::memory_order_relaxed);
                }
            });
    }
    start.store(true, std::memory_order_release);
    for (std::thread& w : workers)
        w.join();

    if (!ok.load(std::memory_order_acquire))
        return false;
    if (buf.Release() != 0u)
        return false;

    // Concurrent terminal release: exactly one thread must observe 0 (Destroy trigger).
    for (u32 round = 0; round < 32; ++round)
    {
        for (u32 t = 0; t < kThreads; ++t)
            buf.AddRef();

        std::atomic<bool> go{false};
        std::atomic<u32> zero_count{0u};
        workers.clear();
        for (u32 t = 0; t < kThreads; ++t)
        {
            workers.emplace_back(
                [&]()
                {
                    while (!go.load(std::memory_order_acquire))
                        std::this_thread::yield();
                    if (buf.Release() == 0u)
                        zero_count.fetch_add(1u, std::memory_order_relaxed);
                });
        }
        go.store(true, std::memory_order_release);
        for (std::thread& w : workers)
            w.join();

        if (zero_count.load(std::memory_order_acquire) != 1u)
            return false;
    }

    return true;
}
} // namespace

bool VerifyBufferUtilsAtomicRefcounting()
{
    return ExerciseBufferAtomicRefcount<VertexStagingBuffer>() && ExerciseBufferAtomicRefcount<IndexStagingBuffer>() &&
           ExerciseBufferAtomicRefcount<VertexStreamBuffer>() && ExerciseBufferAtomicRefcount<IndexStreamBuffer>();
}
} // namespace xray::render::RENDER_NAMESPACE
