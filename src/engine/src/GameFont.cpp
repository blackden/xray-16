#include "stdafx.h"
#pragma hdrstop

#include "GameFont.h"
#include "xr_level_controller.h"
#include "core/Text/StringConversion.hpp"
#include "Render.h"
#include "StringTable/StringTable.h"

#include "Include/xrRender/RenderFactory.h"
#include "Include/xrRender/FontRender.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wimplicit-int-float-conversion"
#pragma clang diagnostic ignored "-Wimplicit-float-conversion"
#pragma clang diagnostic ignored "-Wimplicit-int-conversion"
#pragma clang diagnostic ignored "-Wshorten-64-to-32"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wdouble-promotion"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#endif
#include "imstb_truetype.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

extern bool g_bRendering;
Fvector2 g_current_font_scale = {1.0f, 1.0f};
int ps_ui_vector_fonts = 1;
float ps_ui_font_scale = 1.0f;

namespace
{
float EffectiveVectorFontScale(float base_768p_px) noexcept
{
    const float s = std::clamp(ps_ui_font_scale, 0.75f, 2.0f);
    // Keep large display titles (32..50 px) gently scaled so they fit fixed XML caption boxes.
    if (base_768p_px > 25.0f)
        return 1.0f + (s - 1.0f) * 0.35f;
    return s;
}
struct VectorGlyph
{
    float u0{}, v0{}, u1{}, v1{};
    float x0{}, y0{}, x1{}, y1{};
    float advance_x{};
    bool has_bitmap{false};
    bool valid{false};
};

struct VectorGlyphPage
{
    std::array<VectorGlyph, 256> glyphs{};
};

struct VectorFontMapping
{
    pcstr pattern;
    pcstr ttf_file;
    float base_px_768p;
};

// Longer prefixes MUST precede shorter ones (e.g. console_01/02 before console).
constexpr VectorFontMapping kVectorFontMappings[] = {
    {"ui_font_hud_01", "openxray_mono.ttf", 14.5f},           {"ui_font_console_01", "openxray_mono.ttf", 18.0f},
    {"ui_font_console_02", "openxray_mono.ttf", 20.5f},       {"ui_font_console", "openxray_mono.ttf", 22.5f},
    {"ui_font_graff_19", "openxray_display_bold.ttf", 21.5f}, {"ui_font_graff_22", "openxray_display_bold.ttf", 25.0f},
    {"ui_font_graff_32", "openxray_display_bold.ttf", 36.0f}, {"ui_font_graff_40", "openxray_display_bold.ttf", 45.5f},
    {"ui_font_graff_50", "openxray_display_bold.ttf", 56.5f}, {"ui_font_letter_25", "openxray_sans_medium.ttf", 28.0f},
    {"ui_font_hud_02", "openxray_sans_medium.ttf", 18.0f},    {"ui_font_arial_14", "openxray_sans.ttf", 16.0f},
    {"ui_font_arial_21", "openxray_sans.ttf", 24.0f},         {"ui_font_letter_16", "openxray_sans.ttf", 18.0f},
    {"ui_font_letter_18", "openxray_sans.ttf", 20.5f},        {"ui_font_menu", "openxray_display_bold.ttf", 27.0f},
};

bool ContainsInsensitive(pcstr haystack, pcstr needle)
{
    if (!haystack || !needle || !needle[0])
        return false;
    for (pcstr h = haystack; *h; ++h)
    {
        pcstr p = h;
        pcstr n = needle;
        while (*p && *n && std::tolower(static_cast<unsigned char>(*p)) == std::tolower(static_cast<unsigned char>(*n)))
        {
            ++p;
            ++n;
        }
        if (!*n)
            return true;
    }
    return false;
}

const VectorFontMapping* ResolveVectorMapping(pcstr texture_name)
{
    if (!texture_name || !texture_name[0])
        return nullptr;
    for (const auto& entry : kVectorFontMappings)
    {
        if (ContainsInsensitive(texture_name, entry.pattern))
            return &entry;
    }
    return nullptr;
}

u32 LerpColor(u32 c0, u32 c1, float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    const auto lerp_ch = [t](u32 a, u32 b) -> u32 { return static_cast<u32>(float(a) + (float(b) - float(a)) * t); };
    return color_rgba(lerp_ch(color_get_R(c0), color_get_R(c1)), lerp_ch(color_get_G(c0), color_get_G(c1)),
                      lerp_ch(color_get_B(c0), color_get_B(c1)), lerp_ch(color_get_A(c0), color_get_A(c1)));
}

bool IsWordBreakSpace(xr_wide_char wc) noexcept
{
    return wc == 0x0020 || wc == 0x0009;
}
} // namespace

struct CGameFont::VectorFontState
{
    xr_vector<u8> ttf_data;
    stbtt_fontinfo ttf_info{};
    xr_vector<u8> atlas;
    u32 atlas_w{};
    u32 atlas_h{};
    u32 pen_x{1};
    u32 pen_y{1};
    u32 row_h{};
    float baked_px{};
    float stbtt_scale{};
    float ascent_px{};
    bool atlas_dirty{false};
    bool atlas_full{false};
    std::array<std::unique_ptr<VectorGlyphPage>, 256> pages{};
    VectorGlyph fallback_glyph{};
    bool has_fallback{false};

    const VectorGlyph& EnsureGlyph(u16 cp)
    {
        const u32 page_idx = cp >> 8;
        const u32 slot_idx = cp & 0xFFu;
        if (!pages[page_idx])
            pages[page_idx] = std::make_unique<VectorGlyphPage>();

        VectorGlyph& glyph = pages[page_idx]->glyphs[slot_idx];
        if (glyph.valid)
            return glyph;

        if (cp == 0x0009u)
        {
            glyph.advance_x = EnsureGlyph(0x0020u).advance_x * 4.0f;
            glyph.has_bitmap = false;
            glyph.valid = true;
            return glyph;
        }

        const int glyph_idx = stbtt_FindGlyphIndex(&ttf_info, static_cast<int>(cp));
        if (glyph_idx == 0 && cp != 0x0020u && cp != 0x00A0u && cp != 0x3000u && cp != 0xFFFDu && cp != '?')
        {
            if (has_fallback)
            {
                glyph = fallback_glyph;
                glyph.valid = true;
                return glyph;
            }
        }

        int adv = 0;
        int lsb = 0;
        stbtt_GetCodepointHMetrics(&ttf_info, static_cast<int>(cp), &adv, &lsb);
        glyph.advance_x = float(adv) * stbtt_scale;

        int ix0 = 0;
        int iy0 = 0;
        int ix1 = 0;
        int iy1 = 0;
        stbtt_GetCodepointBitmapBox(&ttf_info, static_cast<int>(cp), stbtt_scale, stbtt_scale, &ix0, &iy0, &ix1, &iy1);
        const int gw = ix1 - ix0;
        const int gh = iy1 - iy0;

        if (gw <= 0 || gh <= 0)
        {
            glyph.has_bitmap = false;
            glyph.valid = true;
            return glyph;
        }

        if (atlas_full)
        {
            if (has_fallback)
                glyph = fallback_glyph;
            glyph.valid = true;
            return glyph;
        }

        // Shelf-pack with 1 px empty border on all sides of every bitmap.
        if (pen_x + static_cast<u32>(gw) + 1u > atlas_w)
        {
            pen_x = 1u;
            pen_y += row_h + 1u;
            row_h = 0u;
        }

        if (pen_x + static_cast<u32>(gw) + 1u > atlas_w || pen_y + static_cast<u32>(gh) + 1u > atlas_h)
        {
            atlas_full = true;
            if (has_fallback)
                glyph = fallback_glyph;
            glyph.valid = true;
            return glyph;
        }

        u8* dst = atlas.data() + static_cast<size_t>(pen_y) * atlas_w + pen_x;
        stbtt_MakeCodepointBitmap(&ttf_info, dst, gw, gh, static_cast<int>(atlas_w), stbtt_scale, stbtt_scale,
                                  static_cast<int>(cp));

        const float inv_w = 1.0f / float(atlas_w);
        const float inv_h = 1.0f / float(atlas_h);
        glyph.u0 = float(pen_x) * inv_w;
        glyph.v0 = float(pen_y) * inv_h;
        glyph.u1 = float(pen_x + static_cast<u32>(gw)) * inv_w;
        glyph.v1 = float(pen_y + static_cast<u32>(gh)) * inv_h;
        glyph.x0 = float(ix0);
        glyph.y0 = float(iy0);
        glyph.x1 = float(ix1);
        glyph.y1 = float(iy1);
        glyph.has_bitmap = true;
        glyph.valid = true;

        pen_x += static_cast<u32>(gw) + 1u;
        row_h = std::max(row_h, static_cast<u32>(gh));
        atlas_dirty = true;
        return glyph;
    }

    void PrebakeRange(u16 first, u16 last)
    {
        for (u32 cp = first; cp <= last; ++cp)
            EnsureGlyph(static_cast<u16>(cp));
    }
};

CGameFont::CGameFont(pcstr section, u8 flags)
{
    pFontRender = xray::engine::Runtime().render_factory->CreateFontRender();
    fCurrentHeight = 0.0f;
    fXStep = 0.0f;
    fYStep = 0.0f;
    uFlags = flags;

    pcstr explicit_ttf = pSettings->line_exist(section, "ttf") ? pSettings->r_string(section, "ttf") : nullptr;
    const float explicit_sz =
        (explicit_ttf && !(uFlags & fsDeviceIndependent) && pSettings->line_exist(section, "size"))
            ? pSettings->r_float(section, "size")
            : 0.0f;

    InitializeInternal(pSettings->r_string(section, "shader"), pSettings->r_string(section, "texture"), explicit_ttf,
                       explicit_sz);
    if (pSettings->line_exist(section, "size"))
    {
        float sz = pSettings->r_float(section, "size");
        if (uFlags & fsDeviceIndependent)
            SetHeightI(sz);
        else if (fCurrentHeight > 0.0f)
        {
            if (m_is_vector)
            {
                const u32 rt_h = std::max<u32>(xray::engine::GetDevice().dwHeight, 480u);
                sz *= EffectiveVectorFontScale(sz) * (float(rt_h) / 768.0f);
            }
            SetScale(sz / fCurrentHeight); // pixel font: `size` pixels instead of the texture height
        }
    }
    if (pSettings->line_exist(section, "interval"))
        SetInterval(pSettings->r_fvector2(section, "interval"));
}

CGameFont::CGameFont(pcstr shader, pcstr texture, u8 flags)
{
    pFontRender = xray::engine::Runtime().render_factory->CreateFontRender();
    fCurrentHeight = 0.0f;
    fXStep = 0.0f;
    fYStep = 0.0f;
    uFlags = flags;
    InitializeInternal(shader, texture, nullptr, 0.0f);
}

void CGameFont::Initialize(pcstr cShader, pcstr cTextureName)
{
    InitializeInternal(cShader, cTextureName, nullptr, 0.0f);
}

bool CGameFont::TryInitVectorFont(pcstr cShader, pcstr cTextureName, pcstr explicit_ttf, float explicit_size_768p)
{
    if (ps_ui_vector_fonts == 0 || !pFontRender)
        return false;

    const VectorFontMapping* mapping = ResolveVectorMapping(cTextureName);
    pcstr ttf_file = (explicit_ttf && explicit_ttf[0]) ? explicit_ttf : (mapping ? mapping->ttf_file : nullptr);
    if (!ttf_file || !ttf_file[0])
        return false;

    const float base_768p_px =
        (explicit_size_768p > 0.0f) ? explicit_size_768p : (mapping ? mapping->base_px_768p : 16.0f);

    string_path ttf_fn;
    if (!FS.exist(ttf_fn, "$game_fonts$", ttf_file))
        return false;

    IReader* reader = FS.r_open(ttf_fn);
    if (!reader || reader->length() <= 0)
    {
        if (reader)
            FS.r_close(reader);
        return false;
    }

    auto state = std::make_unique<VectorFontState>();
    state->ttf_data.resize(static_cast<size_t>(reader->length()));
    reader->r(state->ttf_data.data(), static_cast<size_t>(reader->length()));
    FS.r_close(reader);

    const int font_offset = stbtt_GetFontOffsetForIndex(state->ttf_data.data(), 0);
    if (font_offset < 0 || !stbtt_InitFont(&state->ttf_info, state->ttf_data.data(), font_offset))
        return false;

    const u32 rt_h = std::max<u32>(xray::engine::GetDevice().dwHeight, 480u);
    const float scale_mul = EffectiveVectorFontScale(base_768p_px);
    const float baked_px = std::clamp(std::round(base_768p_px * scale_mul * (float(rt_h) / 768.0f)), 10.0f, 128.0f);
    const u32 atlas_dim = (baked_px <= 40.0f) ? 1024u : 2048u;

    if (!pFontRender->InitializeDynamicAtlas(cShader, ttf_file, atlas_dim, atlas_dim))
        return false;

    state->atlas_w = atlas_dim;
    state->atlas_h = atlas_dim;
    state->atlas.assign(static_cast<size_t>(atlas_dim) * atlas_dim, 0u);
    state->pen_x = 1u;
    state->pen_y = 1u;
    state->row_h = 0u;
    state->baked_px = baked_px;
    state->stbtt_scale = stbtt_ScaleForPixelHeight(&state->ttf_info, baked_px);

    int ascent = 0;
    int descent = 0;
    int line_gap = 0;
    stbtt_GetFontVMetrics(&state->ttf_info, &ascent, &descent, &line_gap);
    state->ascent_px = std::round(float(ascent) * state->stbtt_scale);

    // Pre-bake ASCII, Latin-1/Extended-A, Cyrillic, common punctuation, and replacement glyph.
    state->PrebakeRange(0x0020u, 0x007Eu);
    state->PrebakeRange(0x00A0u, 0x017Fu);
    state->PrebakeRange(0x0400u, 0x045Fu);
    state->PrebakeRange(0x0490u, 0x0491u);
    state->PrebakeRange(0x2010u, 0x203Au);
    state->EnsureGlyph(0x20ACu);
    state->EnsureGlyph(0x2116u);
    state->EnsureGlyph(0x2122u);
    state->EnsureGlyph(0xFFFDu);

    if (stbtt_FindGlyphIndex(&state->ttf_info, 0xFFFD) != 0)
    {
        state->fallback_glyph = state->EnsureGlyph(0xFFFDu);
        state->has_fallback = true;
    }
    else if (stbtt_FindGlyphIndex(&state->ttf_info, '?') != 0)
    {
        state->fallback_glyph = state->EnsureGlyph('?');
        state->has_fallback = true;
    }

    pFontRender->UploadDynamicAtlas(state->atlas_w, state->atlas_h, state->atlas.data());
    state->atlas_dirty = false;

    m_vec = std::move(state);
    m_is_vector = true;

    fHeight = baked_px;
    fCurrentHeight = baked_px;
    fScale = 1.0f;
    fXStep = std::ceil(baked_px * 0.5f);
    fYStep = 0.0f;
    vTS.set(static_cast<int>(atlas_dim), static_cast<int>(atlas_dim));
    fTCHeight = baked_px / float(atlas_dim);
    uFlags |= (fsMultibyte | fsValid);
    return true;
}

void CGameFont::InitializeInternal(pcstr cShader, pcstr cTextureName, pcstr explicit_ttf, float explicit_size_768p)
{
    m_is_vector = false;
    m_vec.reset();

    uFlags &= ~(fsValid | fsMultibyte);
    vTS.set(1.f, 1.f); // обязательно !!!

    eCurrentAlignment = alLeft;
    vInterval.set(1.f, 1.f);

    strings.reserve(128);

    if (TryInitVectorFont(cShader, cTextureName, explicit_ttf, explicit_size_768p))
        return;

    string_path cTexture;

    pcstr _lang = StringTable().GetCurrentFontPrefix().c_str();
    bool is_di = strstr(cTextureName, "ui_font_hud_01") || strstr(cTextureName, "ui_font_hud_02") ||
                 strstr(cTextureName, "ui_font_console_02");
    if (_lang && !is_di)
        strconcat(cTexture, cTextureName, _lang);
    else
        xr_strcpy(cTexture, sizeof(cTexture), cTextureName);

    // check ini exist
    string_path fn, buf;
    xr_strcpy(buf, cTexture);
    if (strext(buf))
        *strext(buf) = 0;
    R_ASSERT2(FS.exist(fn, "$game_textures$", buf, ".ini"), fn);
    CInifile* ini = CInifile::Create(fn);

    nNumChars = 0x100;
    TCMap = (Fvector*)xr_realloc((void*)TCMap, nNumChars * sizeof(Fvector));

    if (ini->section_exist("mb_symbol_coords"))
    {
        nNumChars = 0x10000;
        TCMap = (Fvector*)xr_realloc((void*)TCMap, nNumChars * sizeof(Fvector));
        uFlags |= fsMultibyte;
        fHeight = ini->r_float("mb_symbol_coords", "height");

        fXStep = ceil(fHeight / 2.0f);

        // Searching for the first valid character

        Fvector vFirstValid = {0, 0, 0};

        if (ini->line_exist("mb_symbol_coords", "09608"))
        {
            Fvector v = ini->r_fvector3("mb_symbol_coords", "09608");
            vFirstValid.set(v.x, v.y, 1 + v[2] - v[0]);
        }
        else
            for (u32 i = 0; i < nNumChars; i++)
            {
                xr_sprintf(buf, sizeof(buf), "%05d", i);
                if (ini->line_exist("mb_symbol_coords", buf))
                {
                    Fvector v = ini->r_fvector3("mb_symbol_coords", buf);
                    vFirstValid.set(v.x, v.y, 1 + v[2] - v[0]);
                    break;
                }
            }

        // Filling entire character table

        for (u32 i = 0; i < nNumChars; i++)
        {
            xr_sprintf(buf, sizeof(buf), "%05d", i);
            if (ini->line_exist("mb_symbol_coords", buf))
            {
                Fvector v = ini->r_fvector3("mb_symbol_coords", buf);
                TCMap[i].set(v.x, v.y, 1 + v[2] - v[0]);
            }
            else
                TCMap[i] = vFirstValid; // "unassigned" unprintable characters
        }

        // Special case for space
        TCMap[0x0020].set(0, 0, 0);
        // Special case for ideographic space
        TCMap[0x3000].set(0, 0, 0);
    }
    else if (ini->section_exist("symbol_coords"))
    {
        float d = 0.0f;
        //. if(ini->section_exist("width_correction"))
        //. d = ini->r_float("width_correction", "value");

        fHeight = ini->r_float("symbol_coords", "height");
        for (u32 i = 0; i < nNumChars; i++)
        {
            xr_sprintf(buf, sizeof(buf), "%03d", i);
            Fvector v = ini->r_fvector3("symbol_coords", buf);
            TCMap[i].set(v.x, v.y, v[2] - v[0] + d);
        }
    }
    else
    {
        if (ini->section_exist("char widths"))
        {
            fHeight = ini->r_float("char widths", "height");
            int cpl = 16;
            for (u32 i = 0; i < nNumChars; i++)
            {
                xr_sprintf(buf, sizeof(buf), "%d", i);
                float w = ini->r_float("char widths", buf);
                TCMap[i].set((i % cpl) * fHeight, (i / cpl) * fHeight, w);
            }
        }
        else
        {
            R_ASSERT(ini->section_exist("font_size"));
            fHeight = ini->r_float("font_size", "height");
            float width = ini->r_float("font_size", "width");
            const int cpl = ini->r_s32("font_size", "cpl");
            for (u32 i = 0; i < nNumChars; i++)
                TCMap[i].set((i % cpl) * width, (i / cpl) * fHeight, width);
        }
    }

    fCurrentHeight = fHeight;
    fScale = 1.0f;

    CInifile::Destroy(ini);

    // Shading
    pFontRender->Initialize(cShader, cTexture);
}

CGameFont::~CGameFont()
{
    m_vec.reset();
    if (TCMap)
        xr_free(TCMap);

    // Shading
    xray::engine::Runtime().render_factory->DestroyFontRender(pFontRender);
}

static inline float DI2PX(float x)
{
    return float(iFloor((x + 1) * float(xray::engine::GetDevice().dwWidth) * 0.5f));
}
static inline float DI2PY(float y)
{
    return float(iFloor((y + 1) * float(xray::engine::GetDevice().dwHeight) * 0.5f));
}

void CGameFont::OutSet(float x, float y)
{
    fCurrentX = x;
    fCurrentY = y;
}

void CGameFont::OutSetI(float x, float y)
{
    OutSet(DI2PX(x), DI2PY(y));
}

u32 CGameFont::smart_strlen(pcstr S)
{
    return DecodeUtf8OrCp1251ToWide(nullptr, nullptr, 0, S);
}

std::pair<u32, u32> CGameFont::get_actions_text_length(pcstr s)
{
    u32 count = 0;
    u32 length = 0;

    while (s && s[0])
    {
        if (s[0] == GAME_ACTION_MARK)
        {
            static_assert(kLASTACTION < type_max<u8>, "Modify the code to have more than 255 actions.");
            if (!s[1])
                break;
            ++s;
            const EGameActions actionId = static_cast<EGameActions>(s[0]);

            cpcstr binding = GetActionBinding(actionId);
            length += DecodeUtf8OrCp1251ToWide(nullptr, nullptr, 0, binding);
            ++count;
        }
        ++s;
    }
    return {count, length};
}

void CGameFont::OnRender()
{
    if (strings.empty())
        return;

    // Layout moved here from the backend font renderer (M3.4 #36): the backend only draws quads.
    VERIFY(g_bRendering);
    pFontRender->SetShader();

    if (!(uFlags & fsValid))
    {
        vTS = pFontRender->GetTextureSize();
        fTCHeight = fHeight / float(vTS.y);
        uFlags |= fsValid;
    }

    for (u32 i = 0; i < strings.size();)
    {
        // calculate first-fit
        int count = 1;

        u32 length = smart_strlen(strings[i].string);
        auto [actionsCount, actionsLength] = get_actions_text_length(strings[i].string);
        if (actionsLength >= actionsCount * 2)
            length += actionsLength - actionsCount * 2;

        while ((i + count) < strings.size())
        {
            u32 L = smart_strlen(strings[i + count].string);
            auto [aC, aL] = get_actions_text_length(strings[i + count].string);
            if (aL >= aC * 2)
                L += aL - aC * 2;

            if ((L + length) < MAX_MB_CHARS)
            {
                count++;
                length += L;
            }
            else
                break;
        }

        m_quads.clear();
        m_quads.reserve(length * 4);

        // fill vertices
        const u32 last = i + count;
        for (; i < last; i++)
        {
            String& PS = strings[i];
            xr_wide_char wsStr[MAX_MB_CHARS];

            const u16 len = DecodeUtf8OrCp1251ToWide(wsStr, nullptr, MAX_MB_CHARS, PS.string);
            if (!len)
                continue;

            float X = float(iFloor(PS.x));
            float Y = float(iFloor(PS.y));
            const float S = PS.height * g_current_font_scale.y;
            float Y2 = Y + S;
            float fSize = 0.0f;

            if (PS.align)
                fSize = SizeOf_(wsStr);

            switch (PS.align)
            {
            case alCenter:
                X -= (iFloor(fSize * 0.5f)) * g_current_font_scale.x;
                break;
            case alRight:
                X -= iFloor(fSize);
                break;
            default:
                break;
            }

            const u32 clr = PS.c;
            u32 clr2 = PS.c;

            if (uFlags & fsGradient)
            {
                const u32 r = color_get_R(clr) / 2;
                const u32 g = color_get_G(clr) / 2;
                const u32 b = color_get_B(clr) / 2;
                const u32 a = color_get_A(clr);
                clr2 = color_rgba(r, g, b, a);
            }

            // The vertex shader cancels the D3D9 half-pixel correction, so make a fake offset
            X -= 0.5f;
            Y -= 0.5f;
            Y2 -= 0.5f;

            const bool vector_mode = m_is_vector && m_vec != nullptr;
            const float ratio_y = (vector_mode && m_vec->baked_px > 0.0f) ? (S / m_vec->baked_px) : fScale;
            const float ratio_x = (vector_mode && m_vec->baked_px > 0.0f)
                                      ? ((PS.height / m_vec->baked_px) * g_current_font_scale.x)
                                      : (fScale * g_current_font_scale.x);

            for (u16 j = 0; j < len; j++)
            {
                const xr_wide_char wc = wsStr[1 + j];
                if (wc == GAME_ACTION_MARK)
                {
                    static_assert(kLASTACTION < type_max<u8>, "Modify the code to have more than 255 actions.");
                    if (j + 1 >= len)
                        break;
                    ++j;
                    const EGameActions actionId = static_cast<EGameActions>(wsStr[1 + j]);
                    cpcstr binding = GetActionBinding(actionId);

                    xr_wide_char wideBinding[MAX_MB_CHARS];
                    const u16 bindingLen = DecodeUtf8OrCp1251ToWide(wideBinding, nullptr, MAX_MB_CHARS, binding);
                    for (u16 k = 0; k < bindingLen; ++k)
                    {
                        const xr_wide_char bwc = wideBinding[1 + k];
                        if (vector_mode)
                            ImprintVectorChar(bwc, X, Y, S, ratio_x, ratio_y, clr, clr2);
                        else if (IsMultibyte())
                            ImprintChar(GetCharTC(bwc), X, Y, Y2, clr, clr2, wideBinding, k);
                        else
                            ImprintChar(GetCharTC(UnicodeToCp1251Fallback(bwc)), X, Y, Y2, clr, clr2, wideBinding, k);
                    }
                }
                else
                {
                    if (vector_mode)
                        ImprintVectorChar(wc, X, Y, S, ratio_x, ratio_y, clr, clr2);
                    else if (IsMultibyte())
                        ImprintChar(GetCharTC(wc), X, Y, Y2, clr, clr2, wsStr, j);
                    else
                        ImprintChar(GetCharTC(UnicodeToCp1251Fallback(wc)), X, Y, Y2, clr, clr2, wsStr, j);
                }
            }
        }

        if (m_is_vector && m_vec && m_vec->atlas_dirty)
        {
            pFontRender->UploadDynamicAtlas(m_vec->atlas_w, m_vec->atlas_h, m_vec->atlas.data());
            m_vec->atlas_dirty = false;
        }

        pFontRender->DrawQuads(m_quads.data(), static_cast<u32>(m_quads.size()));
    }

    strings.clear();
}

void CGameFont::ImprintVectorChar(xr_wide_char wc, float& X, float Y, float S, float ratio_x, float ratio_y, u32 clr,
                                  u32 clr2)
{
    const VectorGlyph& g = m_vec->EnsureGlyph(wc);
    if (g.has_bitmap)
    {
        const float gx0 = X + g.x0 * ratio_x;
        const float gy0 = Y + (m_vec->ascent_px + g.y0) * ratio_y;
        const float gx1 = X + g.x1 * ratio_x;
        const float gy1 = Y + (m_vec->ascent_px + g.y1) * ratio_y;

        u32 top_clr = clr;
        u32 bot_clr = clr2;
        if ((uFlags & fsGradient) && S > 0.0f)
        {
            top_clr = LerpColor(clr, clr2, (gy0 - Y) / S);
            bot_clr = LerpColor(clr, clr2, (gy1 - Y) / S);
        }

        m_quads.push_back({gx0, gy1, bot_clr, g.u0, g.v1});
        m_quads.push_back({gx0, gy0, top_clr, g.u0, g.v0});
        m_quads.push_back({gx1, gy1, bot_clr, g.u1, g.v1});
        m_quads.push_back({gx1, gy0, top_clr, g.u1, g.v0});
    }
    X += g.advance_x * ratio_x * vInterval.x;
}

void CGameFont::ImprintChar(const Fvector& l, float& X, float Y, float Y2, u32 clr, u32 clr2, const xr_wide_char* wsStr,
                            int j)
{
    // IUIFont::SetScale (HiDPI #101): quads and advances follow the font scale, like SizeOf_().
    const float scw = l.z * g_current_font_scale.x * fScale;
    const float fTCWidth = l.z / vTS.x;

    if (!fis_zero(l.z))
    {
        const float tu = (l.x / vTS.x);
        const float tv = (l.y / vTS.y);

        m_quads.push_back({X, Y2, clr2, tu, tv + fTCHeight});
        m_quads.push_back({X, Y, clr, tu, tv});
        m_quads.push_back({X + scw, Y2, clr2, tu + fTCWidth, tv + fTCHeight});
        m_quads.push_back({X + scw, Y, clr, tu + fTCWidth, tv});
    }
    X += scw * vInterval.x;
    if (IsMultibyte())
    {
        X -= 2 * fScale;
        if (IsNeedSpaceCharacter(wsStr[1 + j]))
            X += fXStep * fScale;
    }
}

float CGameFont::GlyphAdvance(xr_wide_char wc)
{
    if (m_is_vector && m_vec)
    {
        const float ratio = (m_vec->baked_px > 0.0f) ? ((fCurrentHeight * fScale) / m_vec->baked_px) : fScale;
        return m_vec->EnsureGlyph(wc).advance_x * ratio;
    }
    if (IsMultibyte())
    {
        float fDelta = GetCharTC(wc).z - 2.0f;
        if (IsNeedSpaceCharacter(wc))
            fDelta += fXStep;
        return fDelta * fScale;
    }
    return GetCharTC(UnicodeToCp1251Fallback(wc)).z * fScale;
}

u16 CGameFont::GetCutLengthPos(float fTargetWidth, pcstr pszText)
{
    VERIFY(pszText);
    if (!pszText || !pszText[0])
        return 0;

    xr_wide_char wsStr[MAX_MB_CHARS], wsPos[MAX_MB_CHARS];
    float fCurWidth = 0.0f;

    const u16 len = DecodeUtf8OrCp1251ToWide(wsStr, wsPos, MAX_MB_CHARS, pszText);

    u16 i = 1;
    for (; i <= len; i++)
    {
        const float fDelta = m_is_vector ? (GlyphAdvance(wsStr[i]) * vInterval.x) : GlyphAdvance(wsStr[i]);
        if ((fCurWidth + fDelta) > fTargetWidth)
            break;
        fCurWidth += fDelta;
    }

    return wsPos[i - 1];
}

u16 CGameFont::SplitByWidth(u16* puBuffer, u16 uBufferSize, float fTargetWidth, pcstr pszText)
{
    VERIFY(puBuffer && uBufferSize && pszText);
    if (!puBuffer || !uBufferSize || !pszText || !pszText[0])
        return 0;

    xr_wide_char wsStr[MAX_MB_CHARS], wsPos[MAX_MB_CHARS];
    float fCurWidth = 0.0f;
    u16 nLines = 0;

    const u16 len = DecodeUtf8OrCp1251ToWide(wsStr, wsPos, MAX_MB_CHARS, pszText);

    u16 lastBreakIdx = 0; // 1-based char index right after the most recent space/tab
    float widthAfterBreak = 0.0f;

    for (u16 i = 1; i <= len; i++)
    {
        const xr_wide_char wc = wsStr[i];
        const float fDelta = m_is_vector ? (GlyphAdvance(wc) * vInterval.x) : GlyphAdvance(wc);

        if (IsWordBreakSpace(wc))
        {
            fCurWidth += fDelta;
            lastBreakIdx = (i < len) ? static_cast<u16>(i + 1) : 0;
            widthAfterBreak = 0.0f;
            continue;
        }

        if ((fCurWidth + fDelta) > fTargetWidth && i > 1)
        {
            if (lastBreakIdx > 1 && lastBreakIdx <= i)
            {
                if (nLines >= uBufferSize)
                    break;
                puBuffer[nLines++] = wsPos[lastBreakIdx - 1];
                fCurWidth = widthAfterBreak + fDelta;
                lastBreakIdx = 0;
                widthAfterBreak = 0.0f;
            }
            else if (!IsBadStartCharacter(wc) && i < len && !IsBadEndCharacter(wsStr[i - 1]))
            {
                if (nLines >= uBufferSize)
                    break;
                puBuffer[nLines++] = wsPos[i - 1];
                fCurWidth = fDelta;
                lastBreakIdx = 0;
                widthAfterBreak = 0.0f;
            }
            else
            {
                fCurWidth += fDelta;
                if (lastBreakIdx)
                    widthAfterBreak += fDelta;
            }
        }
        else
        {
            fCurWidth += fDelta;
            if (lastBreakIdx)
                widthAfterBreak += fDelta;
        }
    }

    return nLines;
}

void CGameFont::MasterOut(bool bCheckDevice, bool bUseCoords, bool bScaleCoords, bool bUseSkip, float _x, float _y,
                          float _skip, pcstr fmt, va_list p)
{
    if (bCheckDevice && (!xray::engine::GetDevice().b_is_Active))
        return;

    String rs;

    rs.x = (bUseCoords ? (bScaleCoords ? (DI2PX(_x)) : _x) : fCurrentX);
    rs.y = (bUseCoords ? (bScaleCoords ? (DI2PY(_y)) : _y) : fCurrentY);
    rs.c = dwCurrentColor;
    rs.height = fCurrentHeight * fScale;
    rs.align = eCurrentAlignment;
    int vs_sz = vsnprintf(rs.string, sizeof(rs.string), fmt, p);

    rs.string[sizeof(rs.string) - 1] = 0;
    if (vs_sz == -1)
    {
        return;
    }

    if (vs_sz)
        strings.push_back(rs);

    if (bUseSkip)
        OutSkip(_skip);
}

#define MASTER_OUT(CHECK_DEVICE, USE_COORDS, SCALE_COORDS, USE_SKIP, X, Y, SKIP, FMT)                                  \
                                                                                                                       \
    {                                                                                                                  \
        va_list p;                                                                                                     \
        va_start(p, fmt);                                                                                              \
        MasterOut(CHECK_DEVICE, USE_COORDS, SCALE_COORDS, USE_SKIP, X, Y, SKIP, FMT, p);                               \
        va_end(p);                                                                                                     \
    }

void __cdecl CGameFont::OutI(float _x, float _y, pcstr fmt, ...)
{
    MASTER_OUT(false, true, true, false, _x, _y, 0.0f, fmt);
};

void __cdecl CGameFont::Out(float _x, float _y, pcstr fmt, ...)
{
    MASTER_OUT(true, true, false, false, _x, _y, 0.0f, fmt);
};

void __cdecl CGameFont::OutNext(pcstr fmt, ...)
{
    MASTER_OUT(true, false, false, true, 0.0f, 0.0f, 1.0f, fmt);
};

void CGameFont::OutNextVA(pcstr format, va_list args)
{
    MasterOut(true, false, false, true, 0.0f, 0.0f, 1.0f, format, args);
}

void CGameFont::OutSkip(float val)
{
    fCurrentY += val * CurrentHeight_();
}

float CGameFont::SizeOf_(const char cChar)
{
    if (m_is_vector && m_vec)
    {
        const u16 cp = (cChar == ' ') ? 0x0020u : static_cast<u16>(static_cast<u8>(cChar));
        return GlyphAdvance(cp) * vInterval.x;
    }
    return (GetCharTC((u16)(u8)(((IsMultibyte() && cChar == ' ')) ? 0 : cChar)).z * vInterval.x * fScale);
}

float CGameFont::SizeOf_(pcstr s)
{
    if (!(s && s[0]))
        return 0;

    xr_wide_char wsStr[MAX_MB_CHARS];
    DecodeUtf8OrCp1251ToWide(wsStr, nullptr, MAX_MB_CHARS, s);
    return SizeOf_(wsStr);
}

float CGameFont::SizeOf_(const xr_wide_char* wsStr)
{
    if (!(wsStr && wsStr[0]))
        return 0;

    const u16 len = wsStr[0];
    float X = 0.0f;

    for (u16 j = 1; j <= len; j++)
    {
        if (wsStr[j] == GAME_ACTION_MARK)
        {
            static_assert(kLASTACTION < type_max<u8>, "Modify the code to have more than 255 actions.");
            if (j + 1 > len)
                break;
            ++j;
            const EGameActions actionId = static_cast<EGameActions>(wsStr[j]);

            cpcstr binding = GetActionBinding(actionId);

            xr_wide_char wideBinding[MAX_MB_CHARS];
            const u16 bindingLen = DecodeUtf8OrCp1251ToWide(wideBinding, nullptr, MAX_MB_CHARS, binding);

            for (u16 i = 1; i <= bindingLen; ++i)
                X += GlyphAdvance(wideBinding[i]);
        }
        else
        {
            X += GlyphAdvance(wsStr[j]);
        }
    }
    return X * vInterval.x;
}

float CGameFont::CurrentHeight_()
{
    return fCurrentHeight * fScale * vInterval.y;
}

void CGameFont::SetHeightI(float S)
{
    VERIFY(uFlags & fsDeviceIndependent);
    const float scale_mul = m_is_vector ? EffectiveVectorFontScale(S * 768.0f) : 1.0f;
    fCurrentHeight = S * scale_mul * xray::engine::GetDevice().dwHeight;
};

void CGameFont::SetHeight(float S)
{
    VERIFY(uFlags & fsDeviceIndependent);
    fCurrentHeight = S;
};

void CGameFont::SetScale(float scale)
{
    fScale = (std::isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
}
