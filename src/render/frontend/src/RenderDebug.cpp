// L2 `render` (M3.6 #38): process-wide GL error ring and pipeline debug toggles.
#include "pch.hpp"

#include "render/RenderDebug.hpp"

#include <algorithm>

namespace xray::render
{
void GLErrorRing::Push(std::uint32_t error, const char* expr, const char* file, int line) noexcept
{
    const std::lock_guard<std::mutex> guard(m_lock);
    m_records[m_total % GL_ERROR_RING_CAPACITY] = GLErrorRecord{Frame(), error, expr, file, line};
    ++m_total;
}

std::uint64_t GLErrorRing::Total() const noexcept
{
    const std::lock_guard<std::mutex> guard(m_lock);
    return m_total;
}

std::uint64_t GLErrorRing::CopySince(std::uint64_t since, std::vector<GLErrorRecord>& out) const
{
    out.clear();
    const std::lock_guard<std::mutex> guard(m_lock);
    if (since >= m_total)
        return m_total;
    const std::uint64_t oldest_held = m_total > GL_ERROR_RING_CAPACITY ? m_total - GL_ERROR_RING_CAPACITY : 0;
    const std::uint64_t first = std::max(since, oldest_held);
    out.reserve(static_cast<std::size_t>(m_total - first));
    for (std::uint64_t i = first; i < m_total; ++i)
        out.push_back(m_records[i % GL_ERROR_RING_CAPACITY]);
    return m_total;
}

GLErrorRing& GetGLErrorRing() noexcept
{
    static GLErrorRing ring;
    return ring;
}

RenderDebugToggles& GetRenderDebugToggles() noexcept
{
    static RenderDebugToggles toggles;
    return toggles;
}
} // namespace xray::render
