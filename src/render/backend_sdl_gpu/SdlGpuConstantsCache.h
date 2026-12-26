#pragma once

#include <array>
#include <cstring>

namespace xray::render::RENDER_NAMESPACE
{
class R_constants
{
public:
    static constexpr u32 MAX_UBO_BYTES = 32768u;

    void reset() noexcept
    {
        m_vs_buf.fill(0);
        m_ps_buf.fill(0);
        m_vs_dirty = true;
        m_ps_dirty = true;
    }

    [[nodiscard]] const u8* vs_data() const noexcept { return m_vs_buf.data(); }
    [[nodiscard]] const u8* ps_data() const noexcept { return m_ps_buf.data(); }
    [[nodiscard]] bool vs_dirty() const noexcept { return m_vs_dirty; }
    [[nodiscard]] bool ps_dirty() const noexcept { return m_ps_dirty; }
    void clear_vs_dirty() noexcept { m_vs_dirty = false; }
    void clear_ps_dirty() noexcept { m_ps_dirty = false; }
    void mark_dirty() noexcept
    {
        m_vs_dirty = true;
        m_ps_dirty = true;
    }

private:
    alignas(16) std::array<u8, MAX_UBO_BYTES> m_vs_buf{};
    alignas(16) std::array<u8, MAX_UBO_BYTES> m_ps_buf{};
    bool m_vs_dirty{true};
    bool m_ps_dirty{true};

    void write_bytes(u8* dst_base, bool& dirty_flag, u32 offset, const void* src, u32 bytes) noexcept
    {
        if (offset + bytes > MAX_UBO_BYTES)
        {
            VERIFY(!"UBO constant write out of 32768-byte bounds");
            return;
        }
        std::memcpy(dst_base + offset, src, bytes);
        dirty_flag = true;
    }

    ICF void set(R_constant* C, const R_constant_load& L, u8* dst_base, bool& dirty_flag, const Fmatrix& A)
    {
        VERIFY(RC_float == C->type);
        const u32 offset = L.location;
        switch (L.cls)
        {
        case RC_2x4:
        {
            // std140 mat4x2: 4 columns of vec2, each padded to 16 bytes
            const float cols[4][4] = {
                {A._11, A._12, 0.f, 0.f},
                {A._21, A._22, 0.f, 0.f},
                {A._31, A._32, 0.f, 0.f},
                {A._41, A._42, 0.f, 0.f},
            };
            write_bytes(dst_base, dirty_flag, offset, cols, sizeof(cols));
            break;
        }
        case RC_3x4:
        {
            // std140 mat4x3: 4 columns of vec3, each padded to 16 bytes
            const float cols[4][4] = {
                {A._11, A._12, A._13, 0.f},
                {A._21, A._22, A._23, 0.f},
                {A._31, A._32, A._33, 0.f},
                {A._41, A._42, A._43, 0.f},
            };
            write_bytes(dst_base, dirty_flag, offset, cols, sizeof(cols));
            break;
        }
        case RC_4x4:
        {
            // std140 mat4: 4 columns of vec4; matches Fmatrix row-major storage directly
            const float cols[4][4] = {
                {A._11, A._12, A._13, A._14},
                {A._21, A._22, A._23, A._24},
                {A._31, A._32, A._33, A._34},
                {A._41, A._42, A._43, A._44},
            };
            write_bytes(dst_base, dirty_flag, offset, cols, sizeof(cols));
            break;
        }
        default:
#ifdef DEBUG
            xrDebug::Fatal(DEBUG_INFO, "Invalid constant run-time-type for '%s'", C->name.c_str());
#else
            NODEFAULT;
#endif
        }
    }

    ICF void set(R_constant* C, const R_constant_load& L, u8* dst_base, bool& dirty_flag, const Fvector4& A)
    {
        VERIFY(RC_float == C->type);
        const u32 offset = L.location;
        switch (L.cls)
        {
        case RC_1x2:
            write_bytes(dst_base, dirty_flag, offset, &A, 8u);
            break;
        case RC_1x3:
            write_bytes(dst_base, dirty_flag, offset, &A, 12u);
            break;
        case RC_1x4:
            write_bytes(dst_base, dirty_flag, offset, &A, 16u);
            break;
        default:
#ifdef DEBUG
            xrDebug::Fatal(DEBUG_INFO, "Invalid constant run-time-type for '%s'", C->name.c_str());
#else
            NODEFAULT;
#endif
        }
    }

    ICF void set(R_constant* C, const R_constant_load& L, u8* dst_base, bool& dirty_flag, float x, float y, float z,
                 float w)
    {
        VERIFY(RC_float == C->type);
        const float v[4] = {x, y, z, w};
        const u32 offset = L.location;
        switch (L.cls)
        {
        case RC_1x2:
            write_bytes(dst_base, dirty_flag, offset, v, 8u);
            break;
        case RC_1x3:
            write_bytes(dst_base, dirty_flag, offset, v, 12u);
            break;
        case RC_1x4:
            write_bytes(dst_base, dirty_flag, offset, v, 16u);
            break;
        default:
#ifdef DEBUG
            xrDebug::Fatal(DEBUG_INFO, "Invalid constant run-time-type for '%s'", C->name.c_str());
#else
            NODEFAULT;
#endif
        }
    }

    ICF void set(R_constant* C, const R_constant_load& L, u8* dst_base, bool& dirty_flag, float A)
    {
        VERIFY(RC_float == C->type);
        VERIFY(RC_1x1 == L.cls);
        write_bytes(dst_base, dirty_flag, L.location, &A, sizeof(float));
    }

    ICF void set(R_constant* C, const R_constant_load& L, u8* dst_base, bool& dirty_flag, int A)
    {
        VERIFY(RC_int == C->type || RC_bool == C->type);
        VERIFY(RC_1x1 == L.cls);
        const s32 val = A;
        write_bytes(dst_base, dirty_flag, L.location, &val, sizeof(s32));
    }

    template <typename T> static u32 ArrayElementOffset(const R_constant_load& L, u32 e) noexcept
    {
        const u32 stride = L.index ? static_cast<u32>(L.index) : 16u;
        return L.location + e * stride;
    }

public:
    ICF void set(R_constant* C, const Fmatrix& A)
    {
        if (C->destination & RC_dest_pixel)
            set(C, C->ps, m_ps_buf.data(), m_ps_dirty, A);
        if (C->destination & RC_dest_vertex)
            set(C, C->vs, m_vs_buf.data(), m_vs_dirty, A);
    }

    ICF void set(R_constant* C, const Fvector4& A)
    {
        if (C->destination & RC_dest_pixel)
            set(C, C->ps, m_ps_buf.data(), m_ps_dirty, A);
        if (C->destination & RC_dest_vertex)
            set(C, C->vs, m_vs_buf.data(), m_vs_dirty, A);
    }

    ICF void set(R_constant* C, float x, float y, float z, float w)
    {
        if (C->destination & RC_dest_pixel)
            set(C, C->ps, m_ps_buf.data(), m_ps_dirty, x, y, z, w);
        if (C->destination & RC_dest_vertex)
            set(C, C->vs, m_vs_buf.data(), m_vs_dirty, x, y, z, w);
    }

    ICF void set(R_constant* C, float A)
    {
        if (C->destination & RC_dest_pixel)
            set(C, C->ps, m_ps_buf.data(), m_ps_dirty, A);
        if (C->destination & RC_dest_vertex)
            set(C, C->vs, m_vs_buf.data(), m_vs_dirty, A);
    }

    ICF void set(R_constant* C, int A)
    {
        if (C->destination & RC_dest_pixel)
            set(C, C->ps, m_ps_buf.data(), m_ps_dirty, A);
        if (C->destination & RC_dest_vertex)
            set(C, C->vs, m_vs_buf.data(), m_vs_dirty, A);
    }

    ICF void seta(R_constant* C, u32 e, const Fmatrix& A)
    {
        if (C->destination & RC_dest_pixel)
        {
            R_constant_load L = C->ps;
            L.location = ArrayElementOffset<Fmatrix>(C->ps, e);
            set(C, L, m_ps_buf.data(), m_ps_dirty, A);
        }
        if (C->destination & RC_dest_vertex)
        {
            R_constant_load L = C->vs;
            L.location = ArrayElementOffset<Fmatrix>(C->vs, e);
            set(C, L, m_vs_buf.data(), m_vs_dirty, A);
        }
    }

    ICF void seta(R_constant* C, u32 e, const Fvector4& A)
    {
        if (C->destination & RC_dest_pixel)
        {
            R_constant_load L = C->ps;
            L.location = ArrayElementOffset<Fvector4>(C->ps, e);
            set(C, L, m_ps_buf.data(), m_ps_dirty, A);
        }
        if (C->destination & RC_dest_vertex)
        {
            R_constant_load L = C->vs;
            L.location = ArrayElementOffset<Fvector4>(C->vs, e);
            set(C, L, m_vs_buf.data(), m_vs_dirty, A);
        }
    }

    ICF void seta(R_constant* C, u32 e, float x, float y, float z, float w)
    {
        if (C->destination & RC_dest_pixel)
        {
            R_constant_load L = C->ps;
            L.location = ArrayElementOffset<Fvector4>(C->ps, e);
            set(C, L, m_ps_buf.data(), m_ps_dirty, x, y, z, w);
        }
        if (C->destination & RC_dest_vertex)
        {
            R_constant_load L = C->vs;
            L.location = ArrayElementOffset<Fvector4>(C->vs, e);
            set(C, L, m_vs_buf.data(), m_vs_dirty, x, y, z, w);
        }
    }

    ICF void flush() {}
};
} // namespace xray::render::RENDER_NAMESPACE
