// L2 `ui_core` (M3.5 #37): the UI service without the engine.
//  - UIContext install / remove, CurrentCore() follows the UICore lifetime
//  - injected mock services: render backend (shaders, scissor), hooks (frame, renderables, reset
//    requests), input, console, string table, light animations, sound, fonts
//  - ShaderHandle: lazy creation from the installed backend, deep copy, equality
//  - device / UI reset listener registry, incl. removal during a broadcast
//  - layout math: 1024x768 (1:1), widescreen kx, Retina display_scale (#101) and `ui_scale` clamp
//  - host `ui_scale` path (UpdateDisplayScale: auto 0 / explicit / unchanged) and font scale math
//  - real UICore on a scratch game tree: lifecycle, resets, scissor stack, CFontManager applying
//    the HiDPI scale to pixel fonts through IUIFont::SetScale (never SetHeight on them)
// No renderer, window, sound device or game data: everything behind UIContext is a mock here.

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "xrCore/xrCore.h"
#include "vfs/vfs.h"
#include "vfs/xr_ini.h"

#include "ui_core/IUICore.hpp"
#include "ui_core/UIContext.hpp"
#include "ui_core/UIScale.hpp"

#include "xrUICore/XML/UITextureMaster.h"
#include "xrUICore/XML/UIXmlInitBase.h"
#include "xrUICore/ui_base.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace ui = xray::ui;

namespace
{
bool Near(float a, float b, float eps = 1e-4f)
{
    return std::fabs(a - b) <= eps;
}

// --- mock services -------------------------------------------------------------------------

struct MockShader final : ui::IUIShaderResource
{
    std::string shader, texture;
    bool alive{};

    void Copy(const IUIShaderResource& from) override
    {
        const auto& other = static_cast<const MockShader&>(from);
        shader = other.shader;
        texture = other.texture;
        alive = other.alive;
    }
    void create(pcstr sh, pcstr tex) override
    {
        shader = sh ? sh : "";
        texture = tex ? tex : "";
        alive = true;
    }
    bool inited() const override { return alive; }
    void destroy() override { alive = false; }
    bool Equals(const IUIShaderResource& o) const override
    {
        const auto& other = static_cast<const MockShader&>(o);
        return shader == other.shader && texture == other.texture;
    }
    bool GetBaseTextureResolution(Fvector2& res) const override
    {
        res.set(64.0f, 64.0f);
        return alive;
    }
};

struct MockRender final : ui::IUIRenderBackend
{
    int shaders_created{};
    int scissor_calls{};
    bool scissor_on{};
    Irect last_scissor{};

    std::unique_ptr<ui::IUIShaderResource> CreateShader() override
    {
        ++shaders_created;
        return std::make_unique<MockShader>();
    }
    void SetShader(const ui::IUIShaderResource&) override {}
    void SetAlphaRef(int) override {}
    void SetScissor(const Irect* rect) override
    {
        ++scissor_calls;
        scissor_on = rect != nullptr;
        if (rect)
            last_scissor = *rect;
    }
    void PushPoint(float, float, float, u32, float, float) override {}
    void StartPrimitive(u32, ePrimitiveType, ePointType) override {}
    void FlushPrimitive() override {}
    pcstr UpdateShaderName(pcstr, pcstr sh_name) override { return sh_name; }
    void CacheSetXformWorld(const Fmatrix&) override {}
    void CacheSetCullMode(CullMode) override {}
};

// Records what CFontManager asks of a font. Texture glyphs are kTextureHeight pixels high.
struct MockFont final : IUIFont
{
    static constexpr float kTextureHeight = 16.0f;

    std::string section;
    std::string texture;
    u8 flags{};
    float height{kTextureHeight}; // 1x height
    float scale{1.0f};
    int initialized{};
    int set_height_calls{}; // SetHeight: device-independent only (VERIFY in CGameFont)
    int set_height_i_calls{};

    void Initialize(pcstr, pcstr tex) override
    {
        ++initialized;
        texture = tex ? tex : "";
        height = kTextureHeight;
        scale = 1.0f;
    }
    void SetColor(u32) override {}
    u32 GetColor() const override { return 0; }
    void SetHeightI(float S) override
    {
        CHECK(flags & fsDeviceIndependent);
        ++set_height_i_calls;
        height = S * 768.0f;
    }
    void SetHeight(float S) override
    {
        CHECK(flags & fsDeviceIndependent);
        ++set_height_calls;
        height = S;
    }
    float GetHeight() const override { return height * scale; }
    void SetScale(float s) override { scale = (std::isfinite(s) && s > 0.0f) ? s : 1.0f; }
    float GetScale() const override { return scale; }
    void SetInterval(float, float) override {}
    void SetInterval(const Fvector2&) override {}
    void SetAligment(EAligment) override {}
    float SizeOf_(pcstr) override { return 0.0f; }
    float SizeOf_(const xr_wide_char*) override { return 0.0f; }
    float SizeOf_(const char) override { return 0.0f; }
    float CurrentHeight_() override { return GetHeight(); }
    void OutSetI(float, float) override {}
    void OutSet(float, float) override {}
    Fvector2 GetPosition() const override { return {}; }
    void MasterOut(bool, bool, bool, bool, float, float, float, pcstr, va_list) override {}
    u32 smart_strlen(pcstr S) override { return xr_strlen(S); }
    std::pair<u32, u32> get_actions_text_length(pcstr) override { return {0, 0}; }
    bool IsMultibyte() const override { return false; }
    u16 SplitByWidth(u16*, u16, float, pcstr) override { return 0; }
    u16 GetCutLengthPos(float, pcstr) override { return 0; }
    void OutI(float, float, pcstr, ...) override {}
    void Out(float, float, pcstr, ...) override {}
    void OutNext(pcstr, ...) override {}
    void OutNextVA(pcstr, va_list) override {}
    void OutSkip(float) override {}
    void OnRender() override {}
    void Clear() override {}
};

struct MockFonts final : ui::IUIFontFactory
{
    int created{};
    std::vector<std::unique_ptr<MockFont>> fonts;

    IUIFont* CreateFont(pcstr section, pcstr, pcstr tex, u8 flags) override
    {
        ++created;
        auto font = std::make_unique<MockFont>();
        font->section = section;
        font->texture = tex ? tex : "";
        font->flags = flags;
        fonts.push_back(std::move(font));
        return fonts.back().get();
    }
    void DestroyFont(IUIFont* font) noexcept override
    {
        fonts.erase(std::remove_if(fonts.begin(), fonts.end(), [font](const auto& f) { return f.get() == font; }),
                    fonts.end());
    }

    MockFont* Find(const std::string& section) const
    {
        for (const auto& f : fonts)
            if (f->section == section)
                return f.get();
        return nullptr;
    }
};

struct MockSound final : ui::IUISoundSink
{
    std::unique_ptr<ui::IUISound> CreateSound(pcstr) override { return nullptr; }
};

struct MockInput final : ui::IUIInputSource
{
    bool KeyState(int) const override { return false; }
    bool GetMousePos(Ivector2& pos) const override
    {
        pos.set(0, 0);
        return false;
    }
    bool SetMousePos(const Ivector2&) override { return false; }
    bool IsExclusiveMode() const override { return false; }
    bool IsControllerActive() const override { return false; }
    bool IsBinded(EGameActions action, int dik, EKeyContext) const override
    {
        return action == kQUIT && dik == xray::platform::scancode::escape;
    }
    EGameActions GetBindedAction(int dik, EKeyContext) const override
    {
        return dik == xray::platform::scancode::escape ? kQUIT : kNOTBINDED;
    }
    EGameActions ActionNameToId(pcstr) const override { return kNOTBINDED; }
    int KeynameToDik(pcstr) const override { return xray::platform::scancode::unknown; }
    std::unique_ptr<ui::IUILineEdit> CreateLineEdit(size_t) override { return nullptr; }
};

struct MockConsole final : ui::IUIConsoleSink
{
    std::vector<std::string> executed;
    void Execute(pcstr command) override { executed.emplace_back(command); }
    pcstr GetString(pcstr) const override { return ""; }
    int GetInteger(pcstr, int& min, int& max) const override
    {
        min = 0;
        max = 1;
        return 0;
    }
    float GetFloat(pcstr, float& min, float& max) const override
    {
        min = 0.0f;
        max = 1.0f;
        return 0.0f;
    }
    bool GetBool(pcstr) const override { return false; }
    pcstr GetToken(pcstr) const override { return ""; }
    const xr_token* GetXRToken(pcstr) const override { return nullptr; }
};

struct MockStrings final : ui::IUIStringTable
{
    shared_str Translate(const shared_str& id) const override { return id; }
};

struct MockLightAnims final : ui::ILightAnimSource
{
    const ui::IUILightAnim* Find(pcstr) override { return nullptr; }
};

struct MockHooks final : ui::UIEngineHooks
{
    ui::UIFrameState frame;
    int metrics_refreshes{};
    int renderables{};
    int ui_reset_requests{};
    CUIDebugger* debugger{};

    ui::UIFrameState Frame() const override { return frame; }
    void RefreshWindowMetrics() override { ++metrics_refreshes; }
    void AddRenderable(ui::IUIRenderable&, int) override { ++renderables; }
    void RemoveRenderable(ui::IUIRenderable&) override { --renderables; }
    void RequestUIReset() override { ++ui_reset_requests; }
    void AttachDebugger(CUIDebugger* d) override { debugger = d; }

    void SetDisplay(u32 w, u32 h, u32 lw, u32 lh)
    {
        frame.width = w;
        frame.height = h;
        frame.logical_width = lw;
        frame.logical_height = lh;
    }
};

struct MockServices
{
    MockRender render;
    MockFonts fonts;
    MockSound sound;
    MockInput input;
    MockConsole console;
    MockLightAnims light_anims;
    MockStrings strings;
    MockHooks hooks;

    ui::UIContext Context(float display_scale = 1.0f)
    {
        ui::UIContext ctx;
        ctx.render = &render;
        ctx.fonts = &fonts;
        ctx.sound = &sound;
        ctx.input = &input;
        ctx.console = &console;
        ctx.light_anims = &light_anims;
        ctx.strings = &strings;
        ctx.hooks = &hooks;
        ctx.display_scale = display_scale;
        return ctx;
    }
};

// --- context / services --------------------------------------------------------------------

void test_context_install()
{
    CHECK(!ui::HasContext());
    CHECK(ui::CurrentCore() == nullptr);

    ui::UIContext empty;
    CHECK(!empty.complete());
    CHECK(Near(empty.display_scale, 1.0f));
    CHECK(empty.display_scale_auto);

    MockServices mocks;
    ui::UIContext ctx = mocks.Context();
    CHECK(ctx.complete());
    ctx.debug = nullptr; // optional service
    CHECK(ctx.complete());

    ui::InstallContext(ctx);
    CHECK(ui::HasContext());
    CHECK(&ui::RenderBackend() == &mocks.render);
    CHECK(ui::Context().hooks == &mocks.hooks);

    // Services are reached only through the context.
    mocks.hooks.frame.time_global = 1234;
    CHECK_EQ(ui::FrameState().time_global, 1234u);
    ui::Context().console->Execute("ui_scale 2");
    CHECK_EQ(mocks.console.executed.size(), size_t(1));
    CHECK(ui::Context().input->IsBinded(kQUIT, xray::platform::scancode::escape));
    CHECK(ui::Context().input->GetBindedAction(xray::platform::scancode::tab) == kNOTBINDED);
    CHECK_STR(ui::Context().strings->Translate("st_ok").c_str(), "st_ok");

    // Host-side `ui_scale` updates go through SetDisplayScale (manual override, clamped).
    ui::SetDisplayScale(2.0f);
    CHECK(Near(ui::Context().display_scale, 2.0f));
    CHECK(!ui::Context().display_scale_auto);
    ui::SetDisplayScale(100.0f);
    CHECK(Near(ui::Context().display_scale, ui::MAX_DISPLAY_SCALE));

    ui::RemoveContext();
    CHECK(!ui::HasContext());
}

void test_shader_handle()
{
    MockServices mocks;
    ui::InstallContext(mocks.Context());

    ui::ShaderHandle a;
    CHECK(!a.allocated()); // constructed before use: no backend call yet
    CHECK_EQ(mocks.render.shaders_created, 0);

    ui::ShaderHandle empty_copy(a);
    CHECK(!empty_copy.allocated());
    CHECK(a == empty_copy); // both empty

    a->create("hud\\default", "ui\\ui_icons");
    CHECK(a.allocated());
    CHECK_EQ(mocks.render.shaders_created, 1);
    CHECK(a->inited());

    ui::ShaderHandle b(a); // deep copy: a second backend object with the same content
    CHECK_EQ(mocks.render.shaders_created, 2);
    CHECK(b == a);
    b->create("hud\\default", "ui\\ui_other");
    CHECK(!(b == a));
    CHECK_STR(static_cast<const MockShader&>(*a).texture.c_str(), "ui\\ui_icons");

    ui::ShaderHandle c;
    CHECK(static_cast<bool>(c)); // legacy FactoryPtr semantics: always "allocated"
    CHECK(c.allocated());

    ui::RemoveContext();
}

// --- reset listeners -----------------------------------------------------------------------

struct CountingDeviceListener final : ui::DeviceResetListener
{
    int resets{};
    std::unique_ptr<CountingDeviceListener>* victim{}; // destroyed during the broadcast
    void OnDeviceReset() override
    {
        ++resets;
        if (victim)
            victim->reset();
    }
};

struct CountingUIListener final : ui::UIResetListener
{
    int resets{};
    void OnUIReset() override { ++resets; }
};

void test_reset_listeners()
{
    auto second = std::make_unique<CountingDeviceListener>();
    CountingDeviceListener first;
    CountingUIListener ui_listener;

    ui::BroadcastDeviceReset();
    CHECK_EQ(first.resets, 1);
    CHECK_EQ(second->resets, 1);
    CHECK_EQ(ui_listener.resets, 0);

    ui::BroadcastUIReset();
    CHECK_EQ(ui_listener.resets, 1);

    // `first` registered after `second`; a listener destroyed inside a broadcast is skipped.
    {
        CountingDeviceListener killer;
        killer.victim = &second;
        ui::BroadcastDeviceReset(); // second (2), first (2), killer (1) -> deletes second
        CHECK(second == nullptr);
        CHECK_EQ(first.resets, 2);
        CHECK_EQ(killer.resets, 1);
    }
    ui::BroadcastDeviceReset();
    CHECK_EQ(first.resets, 3);

    // A copy registers on its own (like CDeviceResetNotifier).
    {
        CountingUIListener copy(ui_listener);
        ui::BroadcastUIReset();
        CHECK_EQ(ui_listener.resets, 2);
        CHECK_EQ(copy.resets, 2); // copied counter (1) + this reset
    }
}

// --- layout / HiDPI math (#101) ------------------------------------------------------------

void test_layout_math()
{
    // Reference 4:3 target: UI units are pixels.
    const ui::UILayout base = ui::ComputeLayout(1024, 768);
    CHECK(Near(base.scale_x, 1.0f));
    CHECK(Near(base.scale_y, 1.0f));
    CHECK(!base.widescreen);
    CHECK(Near(base.kx, 1.0f));

    // 4:3 at a higher resolution keeps the aspect (no kx squeeze).
    const ui::UILayout big43 = ui::ComputeLayout(1600, 1200);
    CHECK(Near(big43.scale_x, 1600.0f / 1024.0f));
    CHECK(Near(big43.scale_y, 1200.0f / 768.0f));
    CHECK(!big43.widescreen);
    CHECK(Near(big43.kx, 1.0f));

    // 16:9: `_16.xml` layouts use kx = (h / w) / (768 / 1024) = 0.75 for 1920x1080.
    const ui::UILayout wide = ui::ComputeLayout(1920, 1080);
    CHECK(wide.widescreen);
    CHECK(Near(wide.scale_x, 1.875f));
    CHECK(Near(wide.scale_y, 1.40625f));
    CHECK(Near(wide.kx, 0.75f));

    // 16:10 Retina drawable (2880x1800) and its 1x logical size give the same layout factors.
    const ui::UILayout retina = ui::ComputeLayout(2880, 1800);
    const ui::UILayout logical = ui::ComputeLayout(1440, 900);
    CHECK(retina.widescreen && logical.widescreen);
    CHECK(Near(retina.kx, logical.kx));
    CHECK(Near(retina.kx, 0.8333333f));
    CHECK(Near(retina.scale_x, 2.0f * logical.scale_x));

    // Just above 4:3 (5:4 is narrower) stays non-widescreen within the tolerance.
    CHECK(!ui::ComputeLayout(1280, 1024).widescreen);
    CHECK(!ui::ComputeLayout(1027, 768).widescreen);
}

void test_display_scale_math()
{
    // Auto (`ui_scale` <= 0): drawable / logical.
    CHECK(Near(ui::ResolveDisplayScale(0.0f, 1024, 768, 1024, 768), 1.0f));
    CHECK(Near(ui::ResolveDisplayScale(0.0f, 2880, 1800, 1440, 900), 2.0f));
    CHECK(Near(ui::ResolveDisplayScale(-1.0f, 3024, 1964, 1512, 982), 2.0f));
    CHECK(Near(ui::ResolveDisplayScale(0.0f, 1920, 0, 1280, 0), 1.5f)); // width fallback
    CHECK(Near(ui::ResolveDisplayScale(0.0f, 0, 0, 0, 0), 1.0f));       // unknown window

    // Explicit `ui_scale` wins over the window ratio; clamped to [MIN, MAX].
    CHECK(Near(ui::ResolveDisplayScale(1.25f, 2880, 1800, 1440, 900), 1.25f));
    CHECK(Near(ui::ResolveDisplayScale(10.0f, 0, 0, 0, 0), ui::MAX_DISPLAY_SCALE));
    CHECK(Near(ui::ResolveDisplayScale(0.1f, 0, 0, 0, 0), ui::MIN_DISPLAY_SCALE));
    CHECK(Near(ui::ResolveDisplayScale(0.0f, 100, 100, 1000, 1000), ui::MIN_DISPLAY_SCALE));
    CHECK(Near(ui::ResolveDisplayScale(std::nanf(""), 0, 0, 0, 0), 1.0f));

    // Pixel-sized fonts follow the scale; 1x stays untouched.
    CHECK(Near(ui::ScaleFontPixels(14.0f, 1.0f), 14.0f));
    CHECK(Near(ui::ScaleFontPixels(14.0f, 2.0f), 28.0f));
    CHECK(Near(ui::ScaleFontPixels(14.0f, 0.0f), 14.0f)); // invalid scale -> 1

    // EffectiveFontScale: auto mode keeps fonts at 1.0 (layout + texture1600 already scale),
    // while explicit `ui_scale` overrides apply directly (clamped).
    CHECK(Near(ui::EffectiveFontScale(2.0f, true), 1.0f));
    CHECK(Near(ui::EffectiveFontScale(2.0f, false), 2.0f));
    CHECK(Near(ui::EffectiveFontScale(1.5f, false), 1.5f));
    CHECK(Near(ui::EffectiveFontScale(10.0f, false), ui::MAX_DISPLAY_SCALE));

    // IUIFont::SetScale of UI fonts: device-independent fonts never follow the display scale.
    CHECK(Near(ui::FontScale(true, 0.0f, 16.0f, 2.0f), 1.0f));
    CHECK(Near(ui::FontScale(true, 0.02f, 16.0f, 2.0f), 1.0f));
    // Pixel fonts: texture height at 1x, doubled on a 2x Retina drawable.
    CHECK(Near(ui::FontScale(false, 0.0f, 16.0f, 1.0f), 1.0f));
    CHECK(Near(ui::FontScale(false, 0.0f, 16.0f, 2.0f), 2.0f));
    // Authored `size` (1x pixels) first resizes the texture glyphs: 24 / 16 = 1.5, then x2.
    CHECK(Near(ui::FontScale(false, 24.0f, 16.0f, 1.0f), 1.5f));
    CHECK(Near(ui::FontScale(false, 24.0f, 16.0f, 2.0f), 3.0f));
    // Degenerate sizes and scales fall back to the display scale / 1.
    CHECK(Near(ui::FontScale(false, 24.0f, 0.0f, 2.0f), 2.0f));
    CHECK(Near(ui::FontScale(false, -1.0f, 16.0f, 2.0f), 2.0f));
    CHECK(Near(ui::FontScale(false, 0.0f, 16.0f, 0.0f), 1.0f));
}

// Host path of `ui_scale` (CCC_UIScale / RefreshUIDisplayScale -> UpdateDisplayScale).
void test_update_display_scale()
{
    CHECK(!ui::UpdateDisplayScale(2.0f, 0, 0, 0, 0)); // no context: nothing to update

    MockServices mocks;
    ui::InstallContext(mocks.Context());

    // Before the window exists (InstallUIHost inside CEngine::Initialize): unknown sizes -> 1x.
    CHECK(!ui::UpdateDisplayScale(0.0f, 0, 0, 0, 0));
    CHECK(Near(ui::Context().display_scale, 1.0f));

    // After CRenderDevice::Create(): `ui_scale 0` (auto) picks up the 2x Retina drawable.
    CHECK(ui::UpdateDisplayScale(0.0f, 2880, 1800, 1440, 900));
    CHECK(Near(ui::Context().display_scale, 2.0f));
    CHECK(ui::Context().display_scale_auto);
    CHECK(!ui::UpdateDisplayScale(0.0f, 2880, 1800, 1440, 900)); // same window: no reset

    // Switching between auto `ui_scale 0` and manual `ui_scale 2` on 2x Retina changes font scaling
    // mode (`display_scale_auto`), so it triggers a UI reset.
    CHECK(ui::UpdateDisplayScale(2.0f, 2880, 1800, 1440, 900));
    CHECK(!ui::Context().display_scale_auto);
    CHECK(!ui::UpdateDisplayScale(2.0f, 2880, 1800, 1440, 900)); // repeating manual 2: no reset
    CHECK(ui::UpdateDisplayScale(0.0f, 2880, 1800, 1440, 900));
    CHECK(ui::Context().display_scale_auto);
    CHECK(ui::UpdateDisplayScale(1.5f, 2880, 1800, 1440, 900));
    CHECK(Near(ui::Context().display_scale, 1.5f));
    CHECK(!ui::Context().display_scale_auto);

    // Back to `ui_scale 0`: auto again (2x), then the window moves to a 1x display.
    CHECK(ui::UpdateDisplayScale(0.0f, 2880, 1800, 1440, 900));
    CHECK(Near(ui::Context().display_scale, 2.0f));
    CHECK(ui::Context().display_scale_auto);
    CHECK(ui::UpdateDisplayScale(0.0f, 1920, 1080, 1920, 1080));
    CHECK(Near(ui::Context().display_scale, 1.0f));
    CHECK(ui::Context().display_scale_auto);

    // Out-of-range `ui_scale` is clamped.
    CHECK(ui::UpdateDisplayScale(100.0f, 1920, 1080, 1920, 1080));
    CHECK(Near(ui::Context().display_scale, ui::MAX_DISPLAY_SCALE));
    CHECK(!ui::Context().display_scale_auto);

    ui::RemoveContext();
    CHECK(!ui::UpdateDisplayScale(0.0f, 2880, 1800, 1440, 900));
}

// --- UICore on a scratch game tree ---------------------------------------------------------

void BuildGameTree(const fs::path& root)
{
    fs::create_directories(root / "gamedata" / "configs" / "ui" / "textures_descr");
    fs::create_directories(root / "appdata");
    xr_test::WriteFile(root / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                            "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                            "$game_config$ = true| false| $game_data$| configs\\\r\n"
                                            "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                            "$logs$ = true| false| $app_data_root$| logs\\\r\n");
    xr_test::WriteFile(root / "gamedata" / "configs" / "ui" / "color_defs.xml",
                       // Same shape as res/gamedata/configs/ui/styles_/ui_style_cs/color_defs.xml.
                       "<colors>\r\n<color name=\"ui_red\" r=\"255\" g=\"0\" b=\"0\"/>\r\n</colors>\r\n");
}

// Font sections of CFontManager::InitializeFonts().
constexpr pcstr kFontSectionNames[] = {
    "hud_font_medium",
    "hud_font_di",
    "ui_font_arial_14",
    "ui_font_graffiti19_russian",
    "ui_font_graffiti22_russian",
    "ui_font_letterica16_russian",
    "ui_font_letterica18_russian",
    "ui_font_graff_32",
    "ui_font_graff_50",
    "ui_font_letter_25",
    "stat_font",
};
constexpr int kFontSections = static_cast<int>(std::size(kFontSectionNames));

struct IniFromText
{
    std::string text;
    IReader reader;
    CInifile ini;

    explicit IniFromText(const char* src) : text(src), reader(text.data(), text.size()), ini(&reader) {}
};

// CFontManager font sizes (see test_ui_core_on_game_tree): `ui_font_arial_14` has `size = 24`
// (1x pixels), `hud_font_di` / `stat_font` are device-independent with `size = 0.02`.
void CheckFontScales(const MockFonts& fonts, float display_scale)
{
    for (const pcstr section : kFontSectionNames)
    {
        const MockFont* f = fonts.Find(section);
        CHECK(f != nullptr);
        if (!f)
            continue;
        CHECK_EQ(f->set_height_calls, 0); // SetHeight is never used on pixel fonts
        const bool di = (f->flags & IUIFont::fsDeviceIndependent) != 0;
        if (di)
        {
            CHECK(Near(f->GetScale(), 1.0f));
            CHECK(Near(f->GetHeight(), 0.02f * 768.0f));
            CHECK(f->set_height_i_calls >= 1);
        }
        else if (std::string(section) == "ui_font_arial_14")
        {
            CHECK(Near(f->GetScale(), 1.5f * display_scale));
            CHECK(Near(f->GetHeight(), 24.0f * display_scale));
        }
        else
        {
            CHECK(Near(f->GetScale(), display_scale));
            CHECK(Near(f->GetHeight(), MockFont::kTextureHeight * display_scale));
        }
    }
}

// Startup on a Retina display (`ui_scale 0` auto): core.DisplayScale() reports the 2x backing
// ratio while fonts stay at 1.0x (ComputeLayout and `texture1600` already scale to physical px).
void test_ui_core_retina_start()
{
    MockServices mocks;
    mocks.hooks.SetDisplay(2880, 1800, 1440, 900);
    ui::InstallContext(mocks.Context());
    CHECK(ui::UpdateDisplayScale(0.0f, 2880, 1800, 1440, 900));
    {
        UICore core;
        CHECK(Near(core.DisplayScale(), 2.0f));
        CheckFontScales(mocks.fonts, 1.0f);
    }
    CHECK(mocks.fonts.fonts.empty()); // CFontManager destroyed every font
    ui::RemoveContext();
}

// Regression test for air13 2560x1440 Retina (`1280x720` logical): `ui_scale 0` selects
// `texture1600` and keeps pixel font scale at 1.0 (no 2x double-scaling), while explicit `ui_scale`
// overrides scale fonts as requested and returning to `0` restores 1.0.
void test_retina_2560x1440_texture1600()
{
    std::string text = "[ui_core_retina]\r\n";
    for (const pcstr section : kFontSectionNames)
    {
        text += std::string("[") + section +
                "]\r\nshader = font\r\n"
                "texture800 = ui\\ui_font_800\r\n"
                "texture = ui\\ui_font_1024\r\n"
                "texture1600 = ui\\ui_font_1600\r\n";
        if (std::string(section) == "ui_font_arial_14")
            text += "size = 24\r\n";
        else if (std::string(section) == "hud_font_di" || std::string(section) == "stat_font")
            text += "size = 0.02\r\n";
    }
    IniFromText settings(text.c_str());
    const CInifile* prev = pSettings;
    pSettings = &settings.ini;

    MockServices mocks;
    mocks.hooks.SetDisplay(2560, 1440, 1280, 720);
    ui::InstallContext(mocks.Context());
    CHECK(ui::UpdateDisplayScale(0.0f, 2560, 1440, 1280, 720));

    {
        UICore core;
        CHECK(Near(core.DisplayScale(), 2.0f));

        const MockFont* pixel_font = mocks.fonts.Find("ui_font_graffiti19_russian");
        const MockFont* sized_font = mocks.fonts.Find("ui_font_arial_14");
        const MockFont* di_font = mocks.fonts.Find("hud_font_di");
        CHECK(pixel_font != nullptr && sized_font != nullptr && di_font != nullptr);
        if (pixel_font && sized_font && di_font)
        {
            CHECK_STR(pixel_font->texture.c_str(), "ui\\ui_font_1600");
            CHECK_STR(sized_font->texture.c_str(), "ui\\ui_font_1600");
            CHECK(Near(pixel_font->GetScale(), 1.0f));
            CHECK(Near(sized_font->GetScale(), 1.5f));
            CHECK(Near(di_font->GetScale(), 1.0f));
        }

        // Manual `ui_scale 1.0`: keeps 1.0x pixel font scale.
        CHECK(ui::UpdateDisplayScale(1.0f, 2560, 1440, 1280, 720));
        ui::BroadcastDeviceReset();
        ui::BroadcastUIReset();
        CHECK(Near(core.DisplayScale(), 1.0f));
        if (pixel_font && sized_font)
        {
            CHECK(Near(pixel_font->GetScale(), 1.0f));
            CHECK(Near(sized_font->GetScale(), 1.5f));
        }

        // Manual `ui_scale 1.5`: scales pixel fonts to 1.5x.
        CHECK(ui::UpdateDisplayScale(1.5f, 2560, 1440, 1280, 720));
        ui::BroadcastDeviceReset();
        ui::BroadcastUIReset();
        CHECK(Near(core.DisplayScale(), 1.5f));
        if (pixel_font && sized_font)
        {
            CHECK(Near(pixel_font->GetScale(), 1.5f));
            CHECK(Near(sized_font->GetScale(), 2.25f));
        }

        // Manual `ui_scale 2.0`: scales pixel fonts to 2.0x.
        CHECK(ui::UpdateDisplayScale(2.0f, 2560, 1440, 1280, 720));
        ui::BroadcastDeviceReset();
        ui::BroadcastUIReset();
        CHECK(Near(core.DisplayScale(), 2.0f));
        if (pixel_font && sized_font)
        {
            CHECK(Near(pixel_font->GetScale(), 2.0f));
            CHECK(Near(sized_font->GetScale(), 3.0f));
        }

        // Returning to `ui_scale 0.0` (auto) triggers reset even from 2.0 and restores 1.0x fonts.
        CHECK(ui::UpdateDisplayScale(0.0f, 2560, 1440, 1280, 720));
        ui::BroadcastDeviceReset();
        ui::BroadcastUIReset();
        CHECK(Near(core.DisplayScale(), 2.0f));
        if (pixel_font && sized_font)
        {
            CHECK_STR(pixel_font->texture.c_str(), "ui\\ui_font_1600");
            CHECK(Near(pixel_font->GetScale(), 1.0f));
            CHECK(Near(sized_font->GetScale(), 1.5f));
        }
    }

    ui::RemoveContext();
    pSettings = prev;
}

void test_ui_core_lifecycle()
{
    MockServices mocks;
    mocks.hooks.SetDisplay(1024, 768, 1024, 768);
    ui::InstallContext(mocks.Context());

    {
        UICore core;
        CHECK(ui::CurrentCore() == &core);
        CHECK(mocks.fonts.created >= kFontSections); // CFontManager requests every UI font
        CHECK(mocks.hooks.debugger != nullptr);      // debugger attached through the hooks
        CHECK_EQ(mocks.hooks.renderables, 1);        // the cursor
        CHECK(mocks.hooks.metrics_refreshes >= 1);
        CHECK(Near(core.DisplayScale(), 1.0f));
        CHECK(Near(core.Layout().scale_x, 1.0f));
        CHECK(!core.is_widescreen());
        CHECK(Near(UICore::get_current_kx(), 1.0f));
        CheckFontScales(mocks.fonts, 1.0f);

        // 1:1 mapping at the reference size.
        Fvector2 p{};
        p.set(512.0f, 384.0f);
        core.ClientToScreenScaled(p);
        CHECK(Near(p.x, 512.0f) && Near(p.y, 384.0f));

        // Scissor stack: nested rects intersect, popping restores, the last pop disables.
        CHECK_EQ(core.ScissorDepth(), size_t(0));
        core.PushScissor(Frect{}.set(100.0f, 100.0f, 500.0f, 400.0f));
        CHECK_EQ(core.ScissorDepth(), size_t(1));
        CHECK(mocks.render.scissor_on);
        CHECK_EQ(mocks.render.last_scissor.x1, 100);
        CHECK_EQ(mocks.render.last_scissor.y2, 400);

        core.PushScissor(Frect{}.set(300.0f, 50.0f, 900.0f, 300.0f)); // clipped by the parent
        CHECK_EQ(core.ScissorDepth(), size_t(2));
        CHECK_EQ(mocks.render.last_scissor.x1, 300);
        CHECK_EQ(mocks.render.last_scissor.y1, 100);
        CHECK_EQ(mocks.render.last_scissor.x2, 500);
        CHECK_EQ(mocks.render.last_scissor.y2, 300);

        core.PushScissor(Frect{}.set(600.0f, 500.0f, 700.0f, 600.0f), /*overlapped=*/true);
        CHECK_EQ(mocks.render.last_scissor.x1, 600); // overlapped: only the screen clips
        core.PopScissor();

        core.PushScissor(Frect{}.set(800.0f, 600.0f, 900.0f, 700.0f)); // disjoint: empty rect
        CHECK_EQ(mocks.render.last_scissor.x1, 0);
        CHECK_EQ(mocks.render.last_scissor.x2, 0);
        core.PopScissor();

        core.PopScissor();
        CHECK_EQ(core.ScissorDepth(), size_t(1));
        CHECK(mocks.render.scissor_on);
        CHECK_EQ(mocks.render.last_scissor.x1, 100); // parent restored
        core.PopScissor();
        CHECK_EQ(core.ScissorDepth(), size_t(0));
        CHECK(!mocks.render.scissor_on);

        // Window becomes a 16:10 Retina display: the host resolves the scale, then broadcasts.
        mocks.hooks.SetDisplay(2880, 1800, 1440, 900);
        ui::SetDisplayScale(ui::ResolveDisplayScale(0.0f, 2880, 1800, 1440, 900));
        ui::BroadcastDeviceReset();
        CHECK(Near(core.DisplayScale(), 2.0f));
        CHECK(core.is_widescreen());
        CHECK(Near(UICore::get_current_kx(), 0.8333333f));
        CHECK(Near(core.Layout().scale_x, 2880.0f / 1024.0f));
        CHECK(Near(core.Layout().scale_y, 1800.0f / 768.0f));

        // Scissor in UI units maps to drawable pixels.
        core.PushScissor(Frect{}.set(0.0f, 0.0f, 512.0f, 384.0f));
        CHECK_EQ(mocks.render.last_scissor.x2, 1440);
        CHECK_EQ(mocks.render.last_scissor.y2, 900);
        core.PopScissor();

        // Fonts follow on the UI reset that `ui_scale` / the host requests after the device reset.
        ui::BroadcastUIReset();
        CheckFontScales(mocks.fonts, 2.0f);

        // Transitioning `ui_scale 0` <-> `ui_scale 2` on 2x Retina changes font scaling mode.
        CHECK(ui::UpdateDisplayScale(0.0f, 2880, 1800, 1440, 900));
        ui::BroadcastDeviceReset();
        CHECK(Near(core.DisplayScale(), 2.0f));
        ui::BroadcastUIReset();
        CheckFontScales(mocks.fonts, 1.0f);

        CHECK(ui::UpdateDisplayScale(2.0f, 2880, 1800, 1440, 900));
        ui::BroadcastDeviceReset();
        CHECK(Near(core.DisplayScale(), 2.0f));
        ui::BroadcastUIReset();
        CheckFontScales(mocks.fonts, 2.0f);

        // Explicit `ui_scale 1.5` on the same window.
        CHECK(ui::UpdateDisplayScale(1.5f, 2880, 1800, 1440, 900));
        ui::BroadcastDeviceReset();
        CHECK(Near(core.DisplayScale(), 1.5f));
        CHECK(Near(core.Layout().scale_x, 2880.0f / 1024.0f)); // layout follows pixels only
        ui::BroadcastUIReset();
        CheckFontScales(mocks.fonts, 1.5f);

        // UI reset (style switch) reloads the color table without the engine.
        ui::BroadcastUIReset();
        const CUIXmlInitBase::ColorDefs* colors = CUIXmlInitBase::GetColorDefs();
        const auto red = colors->find("ui_red");
        CHECK(red != colors->end());
        if (red != colors->end())
            CHECK_EQ(red->second, color_argb(255, 255, 0, 0));
    }
    CHECK(ui::CurrentCore() == nullptr);
    CHECK_EQ(mocks.hooks.renderables, 0); // cursor unregistered

    // Resets after UICore is gone reach nobody (no dangling listener).
    ui::BroadcastDeviceReset();
    ui::BroadcastUIReset();

    ui::RemoveContext();
}

void test_ui_core_on_game_tree()
{
    // CFontManager (created by UICore) reads `shader` and `texture` of every UI font section.
    std::string text = "[ui_core_test]\r\nvalue = 1\r\n";
    for (const pcstr section : kFontSectionNames)
    {
        text += std::string("[") + section + "]\r\nshader = font\r\ntexture = ui\\ui_font_test\r\n";
        if (std::string(section) == "ui_font_arial_14")
            text += "size = 24\r\n"; // pixel font with an authored 1x height
        else if (std::string(section) == "hud_font_di" || std::string(section) == "stat_font")
            text += "size = 0.02\r\n"; // device-independent: fraction of the render height
    }
    IniFromText settings(text.c_str());
    pSettings = &settings.ini;
    test_ui_core_lifecycle();
    test_ui_core_retina_start();
    pSettings = nullptr;
    test_retina_2560x1440_texture1600();
}

void test_sh_pair_strict_weak_ordering()
{
    // Regression test for sh_pair::operator< SWO violation: ("z", "1") vs ("a", "2").
    const sh_pair p1{shared_str("z"), shared_str("1")};
    const sh_pair p2{shared_str("a"), shared_str("2")};
    const sh_pair p3{shared_str("a"), shared_str("1")};

    CHECK(!(p1 < p1));
    CHECK(!(p2 < p2));
    CHECK(!(p1 < p2 && p2 < p1));
    CHECK(!(p2 < p3 && p3 < p2));
    CHECK(!(p1 < p3 && p3 < p1));

    xr_map<sh_pair, int> table;
    for (int i = 0; i < 32; ++i)
    {
        char tex[32];
        char shd[32];
        xr_sprintf(tex, "tex_%d", 31 - i);
        xr_sprintf(shd, "shd_%d", i % 5);
        table.emplace(sh_pair{shared_str(tex), shared_str(shd)}, i);
    }
    CHECK_EQ(table.size(), size_t(32));
    for (int i = 0; i < 32; ++i)
    {
        char tex[32];
        char shd[32];
        xr_sprintf(tex, "tex_%d", 31 - i);
        xr_sprintf(shd, "shd_%d", i % 5);
        const auto it = table.find(sh_pair{shared_str(tex), shared_str(shd)});
        CHECK(it != table.end());
        if (it != table.end())
            CHECK_EQ(it->second, i);
    }
}
} // namespace

int main()
{
    test_layout_math();
    test_display_scale_math();

    // UICore reads `$game_config$/ui/*` (color table, texture descriptions): a scratch game tree.
    xr_test::TempDir root("ui_core");
    CHECK(root.ok());
    if (!root.ok())
        return xr_test::finish("ui_core");
    BuildGameTree(root.path());
    const std::string fsgame = (root.path() / "fsgame.ltx").string();

    xray::vfs::RegisterCoreHooks();
    Core.Initialize("ui_core", "", /*init_fs=*/true, fsgame.c_str());
    CHECK(xr_FS != nullptr);
    if (xr_FS)
    {
        test_context_install();
        test_update_display_scale();
        test_shader_handle();
        test_reset_listeners();
        test_ui_core_on_game_tree();
        test_sh_pair_strict_weak_ordering();
    }
    Core._destroy();

    return xr_test::finish("ui_core");
}
