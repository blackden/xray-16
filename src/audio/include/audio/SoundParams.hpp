#pragma once

// L2 `audio`: 3-tier sound source metadata resolution.
//   1. `configs/audio/sound_params.ltx` overrides (exact match overlays wildcard).
//   2. Legacy binary `vorbis_comment` payload (0x0001 / 0x0002 / 0x0003), bounds-checked.
//   3. Safe defaults for standard `.ogg` files without binary SDK comments.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class CInifile;
struct vorbis_comment;

namespace xray::audio
{
inline constexpr std::uint32_t kOggCommentVersionV1 = 0x0001u;
inline constexpr std::uint32_t kOggCommentVersionV2 = 0x0002u;
inline constexpr std::uint32_t kOggCommentVersionV3 = 0x0003u;

struct SoundSourceMetadata
{
    float baseVolume{1.0f};
    float minDist{1.0f};
    float maxDist{300.0f};
    float maxAIDist{300.0f};
    std::uint32_t gameType{0u};
};

struct SoundParamOverride
{
    std::optional<float> baseVolume;
    std::optional<float> minDist;
    std::optional<float> maxDist;
    std::optional<float> maxAIDist;
    std::optional<std::uint32_t> gameType;

    void ApplyOverlay(const SoundParamOverride& higher);
};

class SoundParamsRegistry
{
public:
    struct WildcardRule
    {
        std::string pattern;
        std::size_t literalCount{};
        SoundParamOverride values;
    };

    static std::string NormalizeSoundKey(std::string_view raw);
    static bool WildcardMatch(std::string_view pattern, std::string_view text);

    void Clear();
    void LoadFromIni(const CInifile& ini);
    void AddRule(std::string_view rawPattern, const SoundParamOverride& values);

    [[nodiscard]] SoundParamOverride Resolve(std::string_view logicalName) const;
    [[nodiscard]] bool Empty() const noexcept { return m_exact.empty() && m_wildcards.empty(); }

private:
    std::unordered_map<std::string, SoundParamOverride> m_exact;
    std::vector<WildcardRule> m_wildcards;
};

struct SoundMetadataResolveResult
{
    SoundSourceMetadata metadata;
    bool usedBinaryComment{false};
    bool invalidBinaryComment{false};
};

[[nodiscard]] SoundMetadataResolveResult ResolveSoundSourceMetadata(std::string_view logicalName,
                                                                    const vorbis_comment* ovm,
                                                                    const SoundParamsRegistry* registry);
} // namespace xray::audio
