// L2 `audio`: 3-tier sound source metadata resolution tests (`configs/audio/sound_params.ltx`
// exact/wildcard overrides, bounds-checked legacy binary `vorbis_comment`, safe defaults).

#include "core/FS.h"

#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "vfs/xr_ini.h"

#include "audio/SoundParams.hpp"

#include <vorbis/codec.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace
{
using xray::audio::kOggCommentVersionV1;
using xray::audio::kOggCommentVersionV2;
using xray::audio::kOggCommentVersionV3;
using xray::audio::ResolveSoundSourceMetadata;
using xray::audio::SoundMetadataResolveResult;
using xray::audio::SoundParamsRegistry;

template <typename T> void append_le(std::vector<char>& buf, T value)
{
    const auto* bytes = reinterpret_cast<const char*>(&value);
    buf.insert(buf.end(), bytes, bytes + sizeof(T));
}

vorbis_comment make_comment(char** ptr, int* len)
{
    vorbis_comment vc{};
    vc.user_comments = ptr;
    vc.comment_lengths = len;
    vc.comments = ptr && len ? 1 : 0;
    return vc;
}

void test_clean_ogg_defaults()
{
    const SoundMetadataResolveResult resNull = ResolveSoundSourceMetadata("ambient\\rain", nullptr, nullptr);
    CHECK(!resNull.usedBinaryComment);
    CHECK(!resNull.invalidBinaryComment);
    CHECK_NEAR(resNull.metadata.baseVolume, 1.0f, 1e-6);
    CHECK_NEAR(resNull.metadata.minDist, 1.0f, 1e-6);
    CHECK_NEAR(resNull.metadata.maxDist, 300.0f, 1e-6);
    CHECK_NEAR(resNull.metadata.maxAIDist, 300.0f, 1e-6);
    CHECK_EQ(resNull.metadata.gameType, 0u);

    vorbis_comment empty{};
    const SoundMetadataResolveResult resEmpty = ResolveSoundSourceMetadata("ambient\\rain.ogg", &empty, nullptr);
    CHECK(!resEmpty.usedBinaryComment);
    CHECK(!resEmpty.invalidBinaryComment);
    CHECK_NEAR(resEmpty.metadata.maxDist, 300.0f, 1e-6);
    CHECK_NEAR(resEmpty.metadata.maxAIDist, 300.0f, 1e-6);
}

void test_text_vorbis_comments_no_overread()
{
    // Heap-allocate exact byte sizes so ASan catches any out-of-bounds read.
    for (const char* tag : {"A=1", "TITLE=rain", "ENCODER=Lavc60.31.102"})
    {
        const std::size_t n = std::strlen(tag);
        std::vector<char> exact(tag, tag + n);
        char* ptr = exact.data();
        int len = static_cast<int>(n);
        const vorbis_comment vc = make_comment(&ptr, &len);

        const SoundMetadataResolveResult res = ResolveSoundSourceMetadata("nature\\wind", &vc, nullptr);
        CHECK(!res.usedBinaryComment);
        CHECK(!res.invalidBinaryComment);
        CHECK_NEAR(res.metadata.minDist, 1.0f, 1e-6);
        CHECK_NEAR(res.metadata.maxDist, 300.0f, 1e-6);
        CHECK_NEAR(res.metadata.maxAIDist, 300.0f, 1e-6);
        CHECK_NEAR(res.metadata.baseVolume, 1.0f, 1e-6);
        CHECK_EQ(res.metadata.gameType, 0u);
    }
}

void test_legacy_binary_vorbis_comments()
{
    // Version 0x0001 (16 bytes)
    {
        std::vector<char> v1;
        append_le<std::uint32_t>(v1, kOggCommentVersionV1);
        append_le<float>(v1, 2.5f);
        append_le<float>(v1, 80.0f);
        append_le<std::uint32_t>(v1, 0x0010u);
        char* ptr = v1.data();
        int len = static_cast<int>(v1.size());
        const vorbis_comment vc = make_comment(&ptr, &len);

        const SoundMetadataResolveResult res = ResolveSoundSourceMetadata("weapons\\pistol", &vc, nullptr);
        CHECK(res.usedBinaryComment);
        CHECK(!res.invalidBinaryComment);
        CHECK_NEAR(res.metadata.minDist, 2.5f, 1e-6);
        CHECK_NEAR(res.metadata.maxDist, 80.0f, 1e-6);
        CHECK_NEAR(res.metadata.baseVolume, 1.0f, 1e-6);
        CHECK_EQ(res.metadata.gameType, 0x0010u);
        CHECK_NEAR(res.metadata.maxAIDist, 80.0f, 1e-6);
    }

    // Version 0x0002 (20 bytes)
    {
        std::vector<char> v2;
        append_le<std::uint32_t>(v2, kOggCommentVersionV2);
        append_le<float>(v2, 3.0f);
        append_le<float>(v2, 120.0f);
        append_le<float>(v2, 0.75f);
        append_le<std::uint32_t>(v2, 0x0020u);
        char* ptr = v2.data();
        int len = static_cast<int>(v2.size());
        const vorbis_comment vc = make_comment(&ptr, &len);

        const SoundMetadataResolveResult res = ResolveSoundSourceMetadata("weapons\\rifle", &vc, nullptr);
        CHECK(res.usedBinaryComment);
        CHECK(!res.invalidBinaryComment);
        CHECK_NEAR(res.metadata.minDist, 3.0f, 1e-6);
        CHECK_NEAR(res.metadata.maxDist, 120.0f, 1e-6);
        CHECK_NEAR(res.metadata.baseVolume, 0.75f, 1e-6);
        CHECK_EQ(res.metadata.gameType, 0x0020u);
        CHECK_NEAR(res.metadata.maxAIDist, 120.0f, 1e-6);
    }

    // Version 0x0003 (24 bytes)
    {
        std::vector<char> v3;
        append_le<std::uint32_t>(v3, kOggCommentVersionV3);
        append_le<float>(v3, 4.0f);
        append_le<float>(v3, 200.0f);
        append_le<float>(v3, 0.9f);
        append_le<std::uint32_t>(v3, 0x08000080u);
        append_le<float>(v3, 140.0f);
        char* ptr = v3.data();
        int len = static_cast<int>(v3.size());
        const vorbis_comment vc = make_comment(&ptr, &len);

        const SoundMetadataResolveResult res = ResolveSoundSourceMetadata("weapons\\ak74_shot", &vc, nullptr);
        CHECK(res.usedBinaryComment);
        CHECK(!res.invalidBinaryComment);
        CHECK_NEAR(res.metadata.minDist, 4.0f, 1e-6);
        CHECK_NEAR(res.metadata.maxDist, 200.0f, 1e-6);
        CHECK_NEAR(res.metadata.baseVolume, 0.9f, 1e-6);
        CHECK_EQ(res.metadata.gameType, 0x08000080u);
        CHECK_NEAR(res.metadata.maxAIDist, 140.0f, 1e-6);
    }

    // Truncated 18-byte version 0x0003: must reject cleanly without overread.
    {
        std::vector<char> bad(18, 0);
        const std::uint32_t vers = kOggCommentVersionV3;
        std::memcpy(bad.data(), &vers, sizeof(vers));
        char* ptr = bad.data();
        int len = static_cast<int>(bad.size());
        const vorbis_comment vc = make_comment(&ptr, &len);

        const SoundMetadataResolveResult res = ResolveSoundSourceMetadata("weapons\\bad", &vc, nullptr);
        CHECK(!res.usedBinaryComment);
        CHECK(res.invalidBinaryComment);
        CHECK_NEAR(res.metadata.maxDist, 300.0f, 1e-6);
        CHECK_NEAR(res.metadata.maxAIDist, 300.0f, 1e-6);
    }
}

void test_ltx_wildcard_and_exact_overrides()
{
    const std::string ltxText = "[weapons\\*]\n"
                                "min_dist = 2.0\n"
                                "max_dist = 150.0\n"
                                "base_volume = 0.6\n"
                                "game_type = 0x00000002\n"
                                "\n"
                                "[weapons\\ak74_*]\n"
                                "min_dist = 3.5\n"
                                "max_dist = 180.0\n"
                                "max_ai_dist = 160.0\n"
                                "base_volume = 0.95\n"
                                "game_type = 0x00000004\n"
                                "\n"
                                "[weapons\\ak74_silenced]\n"
                                "max_dist = 45.0\n"
                                "base_volume = 0.4\n";

    SoundParamsRegistry registry;
    IReader reader(const_cast<char*>(ltxText.data()), static_cast<int>(ltxText.size()));
    CInifile ini(&reader);
    registry.LoadFromIni(ini);

    // Build a legacy v3 binary comment that Priority 1 must override.
    std::vector<char> v3;
    append_le<std::uint32_t>(v3, kOggCommentVersionV3);
    append_le<float>(v3, 1.0f);
    append_le<float>(v3, 999.0f);
    append_le<float>(v3, 0.25f);
    append_le<std::uint32_t>(v3, 0x0099u);
    append_le<float>(v3, 888.0f);
    char* ptr = v3.data();
    int len = static_cast<int>(v3.size());
    const vorbis_comment vc = make_comment(&ptr, &len);

    // Case-insensitive + slash normalization + `.ogg` stripping matches `[weapons\ak74_*]`.
    const SoundMetadataResolveResult wild = ResolveSoundSourceMetadata("weapons/AK74_Shot.ogg", &vc, &registry);
    CHECK(wild.usedBinaryComment);
    CHECK_NEAR(wild.metadata.minDist, 3.5f, 1e-6);
    CHECK_NEAR(wild.metadata.maxDist, 180.0f, 1e-6);
    CHECK_NEAR(wild.metadata.maxAIDist, 160.0f, 1e-6);
    CHECK_NEAR(wild.metadata.baseVolume, 0.95f, 1e-6);
    CHECK_EQ(wild.metadata.gameType, 0x00000004u);

    // Exact section overlays wildcard fields while inheriting unspecified ones.
    const SoundMetadataResolveResult exact = ResolveSoundSourceMetadata("weapons\\ak74_silenced", &vc, &registry);
    CHECK_NEAR(exact.metadata.minDist, 3.5f, 1e-6);     // inherited from weapons\ak74_*
    CHECK_NEAR(exact.metadata.maxDist, 45.0f, 1e-6);    // overridden by exact
    CHECK_NEAR(exact.metadata.maxAIDist, 160.0f, 1e-6); // inherited from weapons\ak74_*
    CHECK_NEAR(exact.metadata.baseVolume, 0.4f, 1e-6);  // overridden by exact
    CHECK_EQ(exact.metadata.gameType, 0x00000004u);     // inherited from weapons\ak74_*
}
} // namespace

int main()
{
    Core.Initialize("audio_sound_params", "", /*init_fs=*/false);

    test_clean_ogg_defaults();
    test_text_vorbis_comments_no_overread();
    test_legacy_binary_vorbis_comments();
    test_ltx_wildcard_and_exact_overrides();

    Core._destroy();
    return xr_test::finish("audio_sound_params");
}
