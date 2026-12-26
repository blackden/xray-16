#include "stdafx.h"

#include "audio/SoundParams.hpp"

#include <vorbis/codec.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace xray::audio
{
namespace
{
char ascii_lower(char c) noexcept
{
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

bool ends_with_ogg(std::string_view s) noexcept
{
    if (s.size() < 4)
        return false;
    const std::string_view tail = s.substr(s.size() - 4);
    return tail[0] == '.' && ascii_lower(tail[1]) == 'o' && ascii_lower(tail[2]) == 'g' && ascii_lower(tail[3]) == 'g';
}

bool looks_like_text_vorbis_tag(const char* data, std::size_t len) noexcept
{
    if (!data || len == 0 || !std::memchr(data, '=', len))
        return false;
    for (std::size_t i = 0; i < len; ++i)
    {
        const auto ch = static_cast<unsigned char>(data[i]);
        if (ch < 0x20 || ch == 0x7f)
            return false;
    }
    return true;
}

template <typename T> T read_le(const char* src) noexcept
{
    T value{};
    std::memcpy(&value, src, sizeof(T));
    return value;
}

std::optional<std::uint32_t> parse_u32_token(const char* text) noexcept
{
    if (!text)
        return std::nullopt;
    while (*text && std::isspace(static_cast<unsigned char>(*text)))
        ++text;
    if (*text == '\0' || *text == '-')
        return std::nullopt;
    char* end = nullptr;
    const unsigned long v = std::strtoul(text, &end, 0);
    if (end == text)
        return std::nullopt;
    return static_cast<std::uint32_t>(v);
}

std::size_t count_literal_chars(std::string_view pattern) noexcept
{
    std::size_t count = 0;
    for (const char c : pattern)
    {
        if (c != '*' && c != '?')
            ++count;
    }
    return count;
}
} // namespace

void SoundParamOverride::ApplyOverlay(const SoundParamOverride& higher)
{
    if (higher.baseVolume)
        baseVolume = higher.baseVolume;
    if (higher.minDist)
        minDist = higher.minDist;
    if (higher.maxDist)
        maxDist = higher.maxDist;
    if (higher.maxAIDist)
        maxAIDist = higher.maxAIDist;
    if (higher.gameType)
        gameType = higher.gameType;
}

std::string SoundParamsRegistry::NormalizeSoundKey(std::string_view raw)
{
    std::size_t begin = 0;
    std::size_t end = raw.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(raw[begin])))
        ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(raw[end - 1])))
        --end;

    std::string_view trimmed = raw.substr(begin, end - begin);
    std::string out;
    out.reserve(trimmed.size());

    bool prevSlash = false;
    for (const char ch : trimmed)
    {
        if (ch == '/' || ch == '\\')
        {
            if (!out.empty() && !prevSlash)
                out.push_back('\\');
            prevSlash = true;
        }
        else
        {
            out.push_back(ascii_lower(ch));
            prevSlash = false;
        }
    }
    if (ends_with_ogg(out))
        out.resize(out.size() - 4);
    while (!out.empty() && out.back() == '\\')
        out.pop_back();
    return out;
}

bool SoundParamsRegistry::WildcardMatch(std::string_view pattern, std::string_view text)
{
    std::size_t pi = 0;
    std::size_t ti = 0;
    std::size_t starPi = std::string_view::npos;
    std::size_t starTi = 0;

    while (ti < text.size())
    {
        if (pi < pattern.size() && (pattern[pi] == '?' || pattern[pi] == text[ti]))
        {
            ++pi;
            ++ti;
        }
        else if (pi < pattern.size() && pattern[pi] == '*')
        {
            starPi = pi;
            starTi = ti;
            ++pi;
        }
        else if (starPi != std::string_view::npos)
        {
            pi = starPi + 1;
            ++starTi;
            ti = starTi;
        }
        else
        {
            return false;
        }
    }

    while (pi < pattern.size() && pattern[pi] == '*')
        ++pi;
    return pi == pattern.size();
}

void SoundParamsRegistry::Clear()
{
    m_exact.clear();
    m_wildcards.clear();
}

void SoundParamsRegistry::AddRule(std::string_view rawPattern, const SoundParamOverride& values)
{
    std::string key = NormalizeSoundKey(rawPattern);
    if (key.empty())
        return;

    if (key.find('*') != std::string::npos || key.find('?') != std::string::npos)
    {
        const std::size_t lit = count_literal_chars(key);
        m_wildcards.push_back(WildcardRule{
            .pattern = std::move(key),
            .literalCount = lit,
            .values = values,
        });
        std::sort(m_wildcards.begin(), m_wildcards.end(),
                  [](const WildcardRule& a, const WildcardRule& b)
                  {
                      if (a.literalCount != b.literalCount)
                          return a.literalCount > b.literalCount;
                      if (a.pattern.size() != b.pattern.size())
                          return a.pattern.size() > b.pattern.size();
                      return a.pattern < b.pattern;
                  });
    }
    else
    {
        auto& entry = m_exact[key];
        entry.ApplyOverlay(values);
    }
}

void SoundParamsRegistry::LoadFromIni(const CInifile& ini)
{
    Clear();
    for (const auto* sect : ini.sections())
    {
        if (!sect || !sect->Name.c_str())
            continue;
        const pcstr name = sect->Name.c_str();
        SoundParamOverride ovr;
        if (ini.line_exist(name, "min_dist"))
            ovr.minDist = ini.r_float(name, "min_dist");
        if (ini.line_exist(name, "max_dist"))
            ovr.maxDist = ini.r_float(name, "max_dist");
        if (ini.line_exist(name, "max_ai_dist"))
            ovr.maxAIDist = ini.r_float(name, "max_ai_dist");
        if (ini.line_exist(name, "base_volume"))
            ovr.baseVolume = ini.r_float(name, "base_volume");
        if (ini.line_exist(name, "game_type"))
            ovr.gameType = parse_u32_token(ini.r_string(name, "game_type"));

        std::string key = NormalizeSoundKey(name);
        if (key.empty())
            continue;
        if (key.find('*') != std::string::npos || key.find('?') != std::string::npos)
        {
            const std::size_t lit = count_literal_chars(key);
            m_wildcards.push_back(WildcardRule{std::move(key), lit, ovr});
        }
        else
        {
            m_exact[key].ApplyOverlay(ovr);
        }
    }

    std::sort(m_wildcards.begin(), m_wildcards.end(),
              [](const WildcardRule& a, const WildcardRule& b)
              {
                  if (a.literalCount != b.literalCount)
                      return a.literalCount > b.literalCount;
                  if (a.pattern.size() != b.pattern.size())
                      return a.pattern.size() > b.pattern.size();
                  return a.pattern < b.pattern;
              });
}

SoundParamOverride SoundParamsRegistry::Resolve(std::string_view logicalName) const
{
    const std::string key = NormalizeSoundKey(logicalName);
    SoundParamOverride out;
    if (key.empty())
        return out;

    for (const auto& rule : m_wildcards)
    {
        if (WildcardMatch(rule.pattern, key))
        {
            out = rule.values;
            break;
        }
    }

    if (const auto it = m_exact.find(key); it != m_exact.end())
        out.ApplyOverlay(it->second);

    return out;
}

SoundMetadataResolveResult ResolveSoundSourceMetadata(std::string_view logicalName, const vorbis_comment* ovm,
                                                      const SoundParamsRegistry* registry)
{
    // Priority 3: safe defaults for clean `.ogg` files without binary SDK comments.
    SoundMetadataResolveResult result;
    bool hadExplicitV3AiDist = false;

    // Priority 2: strictly bounds-checked legacy binary `vorbis_comment`.
    if (ovm && ovm->comments > 0 && ovm->user_comments && ovm->user_comments[0] && ovm->comment_lengths &&
        ovm->comment_lengths[0] > 0)
    {
        const char* data = ovm->user_comments[0];
        const auto len = static_cast<std::size_t>(ovm->comment_lengths[0]);

        if (len >= 4)
        {
            const std::uint32_t vers = read_le<std::uint32_t>(data);
            if (vers == kOggCommentVersionV1 && len >= 16)
            {
                result.metadata.minDist = read_le<float>(data + 4);
                result.metadata.maxDist = read_le<float>(data + 8);
                result.metadata.baseVolume = 1.0f;
                result.metadata.gameType = read_le<std::uint32_t>(data + 12);
                result.metadata.maxAIDist = result.metadata.maxDist;
                result.usedBinaryComment = true;
            }
            else if (vers == kOggCommentVersionV2 && len >= 20)
            {
                result.metadata.minDist = read_le<float>(data + 4);
                result.metadata.maxDist = read_le<float>(data + 8);
                result.metadata.baseVolume = read_le<float>(data + 12);
                result.metadata.gameType = read_le<std::uint32_t>(data + 16);
                result.metadata.maxAIDist = result.metadata.maxDist;
                result.usedBinaryComment = true;
            }
            else if (vers == kOggCommentVersionV3 && len >= 24)
            {
                result.metadata.minDist = read_le<float>(data + 4);
                result.metadata.maxDist = read_le<float>(data + 8);
                result.metadata.baseVolume = read_le<float>(data + 12);
                result.metadata.gameType = read_le<std::uint32_t>(data + 16);
                result.metadata.maxAIDist = read_le<float>(data + 20);
                result.usedBinaryComment = true;
                hadExplicitV3AiDist = true;
            }
            else if (!looks_like_text_vorbis_tag(data, len))
            {
                result.invalidBinaryComment = true;
            }
        }
        else if (!looks_like_text_vorbis_tag(data, len))
        {
            result.invalidBinaryComment = true;
        }
    }

    // Priority 1: `configs/audio/sound_params.ltx` overrides.
    if (registry)
    {
        const SoundParamOverride ovr = registry->Resolve(logicalName);
        if (ovr.minDist)
            result.metadata.minDist = *ovr.minDist;
        if (ovr.maxDist)
        {
            result.metadata.maxDist = *ovr.maxDist;
            if (!ovr.maxAIDist && !hadExplicitV3AiDist)
                result.metadata.maxAIDist = *ovr.maxDist;
        }
        if (ovr.maxAIDist)
            result.metadata.maxAIDist = *ovr.maxAIDist;
        if (ovr.baseVolume)
            result.metadata.baseVolume = *ovr.baseVolume;
        if (ovr.gameType)
            result.metadata.gameType = *ovr.gameType;
    }

    return result;
}
} // namespace xray::audio
