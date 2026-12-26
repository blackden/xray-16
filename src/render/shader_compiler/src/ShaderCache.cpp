#include "render/shader_compiler/ShaderCompiler.hpp"

#include <cstring>
#include <fstream>

namespace xray::render::shader_compiler
{
namespace
{
constexpr char kCacheMagic[4] = {'X', 'S', 'G', 'C'};
constexpr uint32_t kMaxStringBytes = 1024u * 1024u;
constexpr uint32_t kMaxBytecodeBytes = 32u * 1024u * 1024u;
constexpr uint32_t kMaxItems = 4096u;

class ByteWriter
{
public:
    void WriteBytes(const void* data, size_t size)
    {
        const auto* p = static_cast<const uint8_t*>(data);
        m_buf.insert(m_buf.end(), p, p + size);
    }

    void WriteU8(uint8_t v) { m_buf.push_back(v); }

    void WriteU16(uint16_t v)
    {
        m_buf.push_back(static_cast<uint8_t>(v & 0xFFu));
        m_buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    }

    void WriteU32(uint32_t v)
    {
        m_buf.push_back(static_cast<uint8_t>(v & 0xFFu));
        m_buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        m_buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
        m_buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    }

    void WriteString(const std::string& s)
    {
        WriteU32(static_cast<uint32_t>(s.size()));
        if (!s.empty())
            WriteBytes(s.data(), s.size());
    }

    const std::vector<uint8_t>& Data() const noexcept { return m_buf; }

private:
    std::vector<uint8_t> m_buf;
};

class ByteReader
{
public:
    ByteReader(const uint8_t* data, size_t size) noexcept : m_data(data), m_size(size) {}

    bool ReadBytes(void* dst, size_t size) noexcept
    {
        if (size > m_size - m_pos)
            return false;
        if (size > 0)
            std::memcpy(dst, m_data + m_pos, size);
        m_pos += size;
        return true;
    }

    bool ReadU8(uint8_t& out) noexcept
    {
        if (1 > m_size - m_pos)
            return false;
        out = m_data[m_pos++];
        return true;
    }

    bool ReadU16(uint16_t& out) noexcept
    {
        if (2 > m_size - m_pos)
            return false;
        out = static_cast<uint16_t>(m_data[m_pos]) | (static_cast<uint16_t>(m_data[m_pos + 1]) << 8);
        m_pos += 2;
        return true;
    }

    bool ReadU32(uint32_t& out) noexcept
    {
        if (4 > m_size - m_pos)
            return false;
        out = static_cast<uint32_t>(m_data[m_pos]) | (static_cast<uint32_t>(m_data[m_pos + 1]) << 8) |
              (static_cast<uint32_t>(m_data[m_pos + 2]) << 16) | (static_cast<uint32_t>(m_data[m_pos + 3]) << 24);
        m_pos += 4;
        return true;
    }

    bool ReadString(std::string& out, uint32_t max_len = kMaxStringBytes)
    {
        uint32_t len = 0;
        if (!ReadU32(len) || len > max_len || len > m_size - m_pos)
            return false;
        out.resize(len);
        if (len > 0)
            std::memcpy(out.data(), m_data + m_pos, len);
        m_pos += len;
        return true;
    }

    size_t Remaining() const noexcept { return m_size - m_pos; }

private:
    const uint8_t* m_data;
    size_t m_size;
    size_t m_pos{0};
};
} // namespace

bool ShaderCompiler::WriteCacheFile(const std::filesystem::path& path, const CompiledShader& shader, std::string* error)
{
    ByteWriter w;
    w.WriteBytes(kCacheMagic, sizeof(kCacheMagic));
    w.WriteU32(CACHE_SCHEMA_VERSION);
    w.WriteU8(static_cast<uint8_t>(shader.format));
    w.WriteU8(static_cast<uint8_t>(shader.stage));
    w.WriteU16(0u);
    w.WriteU8(shader.has_uniform_buffer ? 1u : 0u);

    char key_buf[64]{};
    std::memset(key_buf, '0', sizeof(key_buf));
    if (!shader.cache_key.empty())
    {
        const size_t copy_len = shader.cache_key.size() < 64 ? shader.cache_key.size() : 64;
        std::memcpy(key_buf, shader.cache_key.data(), copy_len);
    }
    w.WriteBytes(key_buf, sizeof(key_buf));

    w.WriteString(shader.entry_point);
    w.WriteU32(static_cast<uint32_t>(shader.bytecode.size()));
    if (!shader.bytecode.empty())
        w.WriteBytes(shader.bytecode.data(), shader.bytecode.size());

    if (shader.has_uniform_buffer)
    {
        w.WriteString(shader.uniform_buffer.name);
        w.WriteU32(shader.uniform_buffer.set);
        w.WriteU32(shader.uniform_buffer.binding);
        w.WriteU32(shader.uniform_buffer.byte_size);
        w.WriteU32(static_cast<uint32_t>(shader.uniform_buffer.constants.size()));
        for (const auto& c : shader.uniform_buffer.constants)
        {
            w.WriteString(c.name);
            w.WriteU32(c.offset);
            w.WriteU32(c.size);
            w.WriteU32(c.array_elements);
            w.WriteU32(c.array_stride);
            w.WriteU32(c.matrix_columns);
            w.WriteU32(c.matrix_rows);
            w.WriteU32(c.matrix_stride);
            w.WriteU8(c.is_row_major ? 1u : 0u);
            w.WriteU8(c.is_integer ? 1u : 0u);
        }
    }

    w.WriteU32(static_cast<uint32_t>(shader.samplers.size()));
    for (const auto& s : shader.samplers)
    {
        w.WriteString(s.name);
        w.WriteU32(s.slot);
        w.WriteU32(s.set);
        w.WriteU8(static_cast<uint8_t>(s.texture_type));
        w.WriteU8(s.is_shadow_compare ? 1u : 0u);
    }

    std::error_code ec;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ec);
    if (ec)
    {
        if (error)
            *error = "Failed to create cache directory: " + ec.message();
        return false;
    }

    std::filesystem::path tmp_path = path;
    tmp_path += ".tmp";

    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            if (error)
                *error = "Failed to open .xsgc temp file for writing: " + tmp_path.string();
            return false;
        }
        const auto& data = w.Data();
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out)
        {
            if (error)
                *error = "Failed to write .xsgc file: " + tmp_path.string();
            return false;
        }
    }

    std::filesystem::rename(tmp_path, path, ec);
    if (ec)
    {
        std::filesystem::remove(tmp_path, ec);
        if (error)
            *error = "Failed to commit .xsgc cache file: " + path.string();
        return false;
    }
    return true;
}

bool ShaderCompiler::ReadCacheFile(const std::filesystem::path& path, CompiledShader& out_shader, std::string* error)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
    {
        if (error)
            *error = "Cannot open .xsgc cache file: " + path.string();
        return false;
    }
    const auto end_pos = in.tellg();
    if (end_pos <= 0)
    {
        if (error)
            *error = "Empty .xsgc cache file: " + path.string();
        return false;
    }
    const size_t file_size = static_cast<size_t>(end_pos);
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> raw(file_size);
    if (!in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(file_size)))
    {
        if (error)
            *error = "Failed to read .xsgc cache file: " + path.string();
        return false;
    }

    ByteReader r(raw.data(), raw.size());
    char magic[4]{};
    if (!r.ReadBytes(magic, sizeof(magic)) || std::memcmp(magic, kCacheMagic, sizeof(kCacheMagic)) != 0)
    {
        if (error)
            *error = "Invalid .xsgc magic header";
        return false;
    }

    uint32_t schema = 0;
    if (!r.ReadU32(schema) || schema != CACHE_SCHEMA_VERSION)
    {
        if (error)
            *error = "Unsupported .xsgc schema version";
        return false;
    }

    uint8_t format_raw = 0;
    uint8_t stage_raw = 0;
    uint16_t reserved = 0;
    uint8_t has_ubo = 0;
    if (!r.ReadU8(format_raw) || !r.ReadU8(stage_raw) || !r.ReadU16(reserved) || !r.ReadU8(has_ubo))
    {
        if (error)
            *error = "Truncated .xsgc header";
        return false;
    }
    if (format_raw > static_cast<uint8_t>(TargetFormat::MSL) || stage_raw > static_cast<uint8_t>(ShaderStage::Pixel) ||
        reserved != 0)
    {
        if (error)
            *error = "Corrupt .xsgc header fields";
        return false;
    }

    char key_buf[64]{};
    if (!r.ReadBytes(key_buf, sizeof(key_buf)))
    {
        if (error)
            *error = "Truncated .xsgc cache key";
        return false;
    }

    CompiledShader parsed;
    parsed.format = static_cast<TargetFormat>(format_raw);
    parsed.stage = static_cast<ShaderStage>(stage_raw);
    parsed.has_uniform_buffer = (has_ubo != 0);
    parsed.cache_key.assign(key_buf, sizeof(key_buf));
    parsed.from_cache = true;

    if (!r.ReadString(parsed.entry_point))
    {
        if (error)
            *error = "Invalid .xsgc entry point";
        return false;
    }

    uint32_t bc_len = 0;
    if (!r.ReadU32(bc_len) || bc_len > kMaxBytecodeBytes || bc_len > r.Remaining())
    {
        if (error)
            *error = "Invalid .xsgc bytecode length";
        return false;
    }
    parsed.bytecode.resize(bc_len);
    if (bc_len > 0 && !r.ReadBytes(parsed.bytecode.data(), bc_len))
        return false;

    if (parsed.has_uniform_buffer)
    {
        uint32_t num_consts = 0;
        if (!r.ReadString(parsed.uniform_buffer.name) || !r.ReadU32(parsed.uniform_buffer.set) ||
            !r.ReadU32(parsed.uniform_buffer.binding) || !r.ReadU32(parsed.uniform_buffer.byte_size) ||
            !r.ReadU32(num_consts) || num_consts > kMaxItems)
        {
            if (error)
                *error = "Corrupt .xsgc uniform buffer header";
            return false;
        }
        parsed.uniform_buffer.constants.reserve(num_consts);
        for (uint32_t i = 0; i < num_consts; ++i)
        {
            ReflectedConstant c;
            uint8_t row_major = 0;
            uint8_t is_int = 0;
            if (!r.ReadString(c.name) || !r.ReadU32(c.offset) || !r.ReadU32(c.size) || !r.ReadU32(c.array_elements) ||
                !r.ReadU32(c.array_stride) || !r.ReadU32(c.matrix_columns) || !r.ReadU32(c.matrix_rows) ||
                !r.ReadU32(c.matrix_stride) || !r.ReadU8(row_major) || !r.ReadU8(is_int))
            {
                if (error)
                    *error = "Corrupt .xsgc constant reflection entry";
                return false;
            }
            c.is_row_major = (row_major != 0);
            c.is_integer = (is_int != 0);
            parsed.uniform_buffer.constants.push_back(std::move(c));
        }
    }

    uint32_t num_samplers = 0;
    if (!r.ReadU32(num_samplers) || num_samplers > kMaxItems)
    {
        if (error)
            *error = "Corrupt .xsgc sampler count";
        return false;
    }
    parsed.samplers.reserve(num_samplers);
    for (uint32_t i = 0; i < num_samplers; ++i)
    {
        ReflectedSampler s;
        uint8_t tex_type = 0;
        uint8_t shadow = 0;
        if (!r.ReadString(s.name) || !r.ReadU32(s.slot) || !r.ReadU32(s.set) || !r.ReadU8(tex_type) ||
            !r.ReadU8(shadow) || tex_type > static_cast<uint8_t>(ReflectedTextureType::Buffer))
        {
            if (error)
                *error = "Corrupt .xsgc sampler reflection entry";
            return false;
        }
        s.texture_type = static_cast<ReflectedTextureType>(tex_type);
        s.is_shadow_compare = (shadow != 0);
        parsed.samplers.push_back(std::move(s));
    }

    if (r.Remaining() != 0)
    {
        if (error)
            *error = "Trailing bytes in .xsgc cache file";
        return false;
    }

    out_shader = std::move(parsed);
    return true;
}
} // namespace xray::render::shader_compiler
