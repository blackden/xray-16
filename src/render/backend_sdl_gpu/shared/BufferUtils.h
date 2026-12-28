#pragma once

#include <atomic>

namespace xray::render::RENDER_NAMESPACE
{
u32 GetFVFVertexSize(u32 FVF);
u32 GetDeclVertexSize(const VertexElement* decl, u32 Stream);
u32 GetDeclLength(const VertexElement* decl);

inline bool dcl_equal(const VertexElement* a, const VertexElement* b)
{
    // check sizes
    const auto a_size = GetDeclLength(a);
    const auto b_size = GetDeclLength(b);
    if (a_size != b_size)
        return false;
    return 0 == memcmp(a, b, a_size * sizeof(VertexElement));
}

struct SDeclaration;

void ConvertVertexDeclaration(const VertexElement* dxdecl, SDeclaration* decl);
void ConvertVertexDeclaration(const xr_vector<VertexElement>& declIn, xr_vector<InputElementDesc>& declOut);

#ifdef USE_OGL
void SetGLVertexPointer(SDeclaration* decl, u32 baseOffset = 0);
#endif

namespace BufferUtils
{
HRESULT CreateConstantBuffer(ConstantBufferHandle* ppBuffer, u32 DataSize);
};

/**
 * Staging buffer abstraction provides a convenient way to upload vertex or index data into GPU memory.
 * It uses intermediate heap storage to handle host data which can be discarded or preserved for future
 * use in accordance to allocation policy.
 *
 * Two types of allocation available:
 * 1. Push once
 *    Such buffers can be mapped only for write and no data read back is available. Use this mode for cases
 *    when you have static geometry which you are going to upload only once and forget about it. To
 *    improve memory use the intermediate buffer will be discarded as soon as `Unmap()` called.
 * 2. Persistent
 *    In this case unmap operation doesn't discard heap storage content which can be accessed in order
 *    to read the data back. Mapping with read flag can be done multiple times but you won't be able to
 *    modify anything. The intermediate storage can be discarded explicitly to reclaim host memory.
 */

class VertexStagingBuffer
{
public:
    VertexStagingBuffer() = default;
    VertexStagingBuffer(const VertexStagingBuffer&) = delete;
    VertexStagingBuffer& operator=(const VertexStagingBuffer&) = delete;
    VertexStagingBuffer(VertexStagingBuffer&& other) noexcept
        : m_DeviceBuffer(other.m_DeviceBuffer), m_HostBuffer(other.m_HostBuffer), m_Size(other.m_Size),
          m_RefCounter(other.m_RefCounter.exchange(0u, std::memory_order_acq_rel)),
          m_AllowReadBack(other.m_AllowReadBack)
    {
        VERIFY(!other.m_HeapOwned);
        other.m_DeviceBuffer = nullptr;
        other.m_HostBuffer = nullptr;
        other.m_Size = 0;
        other.m_AllowReadBack = false;
    }
    VertexStagingBuffer& operator=(VertexStagingBuffer&& other) noexcept
    {
        if (this != &other)
        {
            VERIFY(!other.m_HeapOwned);
            Destroy();
            m_DeviceBuffer = other.m_DeviceBuffer;
            m_HostBuffer = other.m_HostBuffer;
            m_Size = other.m_Size;
            m_RefCounter.store(other.m_RefCounter.exchange(0u, std::memory_order_acq_rel), std::memory_order_release);
            m_AllowReadBack = other.m_AllowReadBack;
            other.m_DeviceBuffer = nullptr;
            other.m_HostBuffer = nullptr;
            other.m_Size = 0;
            other.m_AllowReadBack = false;
        }
        return *this;
    }
    ~VertexStagingBuffer();

    void MarkHeapAllocated() noexcept { m_HeapOwned = true; }
    void Create(size_t size, bool allowReadBack = false);
    bool IsValid() const;
    void* Map(size_t offset = 0, size_t size = 0, bool read = false);
    void Unmap(bool doFlush = false);
    VertexBufferHandle GetBufferHandle() const;
    void DiscardHostBuffer();

    void AddRef() { m_RefCounter.fetch_add(1u, std::memory_order_relaxed); }

    u32 Release()
    {
        const u32 prev = m_RefCounter.fetch_sub(1u, std::memory_order_acq_rel);
        VERIFY2(prev > 0u, "Attempt to release unused object");
        if (prev == 1u)
        {
            Destroy();
            if (m_HeapOwned)
            {
                auto* self = this;
                xr_delete(self);
            }
        }
        return prev - 1u;
    }

    operator VertexBufferHandle() const { return m_DeviceBuffer; }

    bool operator==(VertexBufferHandle other) const { return other == m_DeviceBuffer; }
    bool operator==(const VertexStagingBuffer& other) const { return other.m_DeviceBuffer == m_DeviceBuffer; }

    size_t GetSystemMemoryUsage() const;
    size_t GetVideoMemoryUsage() const;

private:
    void Destroy();

    VertexBufferHandle m_DeviceBuffer{};
    HostBufferHandle m_HostBuffer{};
    size_t m_Size{};
    std::atomic<u32> m_RefCounter{0u};
    bool m_AllowReadBack{}; // specifies whether host will want to have the data back (e.g. skinning code)
    bool m_HeapOwned{false};
};

class IndexStagingBuffer
{
public:
    IndexStagingBuffer() = default;
    IndexStagingBuffer(const IndexStagingBuffer&) = delete;
    IndexStagingBuffer& operator=(const IndexStagingBuffer&) = delete;
    IndexStagingBuffer(IndexStagingBuffer&& other) noexcept
        : m_DeviceBuffer(other.m_DeviceBuffer), m_HostBuffer(other.m_HostBuffer), m_Size(other.m_Size),
          m_RefCounter(other.m_RefCounter.exchange(0u, std::memory_order_acq_rel)),
          m_AllowReadBack(other.m_AllowReadBack)
    {
        VERIFY(!other.m_HeapOwned);
        other.m_DeviceBuffer = nullptr;
        other.m_HostBuffer = nullptr;
        other.m_Size = 0;
        other.m_AllowReadBack = false;
    }
    IndexStagingBuffer& operator=(IndexStagingBuffer&& other) noexcept
    {
        if (this != &other)
        {
            VERIFY(!other.m_HeapOwned);
            Destroy();
            m_DeviceBuffer = other.m_DeviceBuffer;
            m_HostBuffer = other.m_HostBuffer;
            m_Size = other.m_Size;
            m_RefCounter.store(other.m_RefCounter.exchange(0u, std::memory_order_acq_rel), std::memory_order_release);
            m_AllowReadBack = other.m_AllowReadBack;
            other.m_DeviceBuffer = nullptr;
            other.m_HostBuffer = nullptr;
            other.m_Size = 0;
            other.m_AllowReadBack = false;
        }
        return *this;
    }
    ~IndexStagingBuffer();

    void MarkHeapAllocated() noexcept { m_HeapOwned = true; }
    void Create(size_t size, bool allowReadBack = false, bool managed = true);
    bool IsValid() const;
    void* Map(size_t offset = 0, size_t size = 0, bool read = false);
    void Unmap(bool doFlush = false);
    IndexBufferHandle GetBufferHandle() const;
    void DiscardHostBuffer();

    void AddRef() { m_RefCounter.fetch_add(1u, std::memory_order_relaxed); }

    u32 Release()
    {
        const u32 prev = m_RefCounter.fetch_sub(1u, std::memory_order_acq_rel);
        VERIFY2(prev > 0u, "Attempt to release unused object");
        if (prev == 1u)
        {
            Destroy();
            if (m_HeapOwned)
            {
                auto* self = this;
                xr_delete(self);
            }
        }
        return prev - 1u;
    }

    operator IndexBufferHandle() const { return m_DeviceBuffer; }

    bool operator==(IndexBufferHandle other) const { return other == m_DeviceBuffer; }
    bool operator==(const IndexStagingBuffer& other) const { return other.m_DeviceBuffer == m_DeviceBuffer; }

    size_t GetSystemMemoryUsage() const;
    size_t GetVideoMemoryUsage() const;

private:
    void Destroy();

    IndexBufferHandle m_DeviceBuffer{};
    HostBufferHandle m_HostBuffer{};
    size_t m_Size{};
    std::atomic<u32> m_RefCounter{0u};
    bool m_AllowReadBack{}; // specifies whether host will want to have the data back (e.g. skinning code)
    bool m_HeapOwned{false};
};

/**
 * Stream buffer is another abstraction for mutable GPU data. It uses mapping to provide access
 * to its content. The buffer data is considered to be write only.
 *
 * There are two modes of mapping available:
 * 1. Append (default)
 *    All previous data kept untouched but can't be overwritten.
 * 2. Flush
 *    Previous buffer content is discarded.
 */
class VertexStreamBuffer
{
public:
    VertexStreamBuffer() = default;
    VertexStreamBuffer(const VertexStreamBuffer&) = delete;
    VertexStreamBuffer& operator=(const VertexStreamBuffer&) = delete;
    VertexStreamBuffer(VertexStreamBuffer&& other) noexcept
        : m_DeviceBuffer(other.m_DeviceBuffer), m_RefCounter(other.m_RefCounter.exchange(0u, std::memory_order_acq_rel))
    {
        other.m_DeviceBuffer = nullptr;
    }
    VertexStreamBuffer& operator=(VertexStreamBuffer&& other) noexcept
    {
        if (this != &other)
        {
            Destroy();
            m_DeviceBuffer = other.m_DeviceBuffer;
            m_RefCounter.store(other.m_RefCounter.exchange(0u, std::memory_order_acq_rel), std::memory_order_release);
            other.m_DeviceBuffer = nullptr;
        }
        return *this;
    }
    ~VertexStreamBuffer();

    void Create(size_t size);

    void* Map(size_t offset, size_t size, bool flush = false);
    void Unmap();
    bool IsValid() const;

    void AddRef() { m_RefCounter.fetch_add(1u, std::memory_order_relaxed); }

    u32 Release()
    {
        const u32 prev = m_RefCounter.fetch_sub(1u, std::memory_order_acq_rel);
        VERIFY2(prev > 0u, "Attempt to release unused object");
        if (prev == 1u)
            Destroy();
        return prev - 1u;
    }

    operator VertexBufferHandle() const { return m_DeviceBuffer; }

private:
    void Destroy();

    VertexBufferHandle m_DeviceBuffer{};
    std::atomic<u32> m_RefCounter{0u};
};

class IndexStreamBuffer
{
public:
    IndexStreamBuffer() = default;
    IndexStreamBuffer(const IndexStreamBuffer&) = delete;
    IndexStreamBuffer& operator=(const IndexStreamBuffer&) = delete;
    IndexStreamBuffer(IndexStreamBuffer&& other) noexcept
        : m_DeviceBuffer(other.m_DeviceBuffer), m_RefCounter(other.m_RefCounter.exchange(0u, std::memory_order_acq_rel))
    {
        other.m_DeviceBuffer = nullptr;
    }
    IndexStreamBuffer& operator=(IndexStreamBuffer&& other) noexcept
    {
        if (this != &other)
        {
            Destroy();
            m_DeviceBuffer = other.m_DeviceBuffer;
            m_RefCounter.store(other.m_RefCounter.exchange(0u, std::memory_order_acq_rel), std::memory_order_release);
            other.m_DeviceBuffer = nullptr;
        }
        return *this;
    }
    ~IndexStreamBuffer();

    void Create(size_t size);

    void* Map(size_t offset, size_t size, bool flush = false);
    void Unmap();
    bool IsValid() const;

    void AddRef() { m_RefCounter.fetch_add(1u, std::memory_order_relaxed); }

    u32 Release()
    {
        const u32 prev = m_RefCounter.fetch_sub(1u, std::memory_order_acq_rel);
        VERIFY2(prev > 0u, "Attempt to release unused object");
        if (prev == 1u)
            Destroy();
        return prev - 1u;
    }

    operator IndexBufferHandle() const { return m_DeviceBuffer; }

private:
    void Destroy();

    IndexBufferHandle m_DeviceBuffer{};
    std::atomic<u32> m_RefCounter{0u};
};
} // namespace xray::render::RENDER_NAMESPACE
