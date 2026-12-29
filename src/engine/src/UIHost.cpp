// L3 implementation of the L2 `ui_core` engine services (M3.5 #37, HiDPI #101).

#include "stdafx.h"

#include "UIHost.h"

#include "device.h"
#include "EngineContext.hpp"
#include "platform/IWindow.hpp"
#include "GameFont.h"
#include "LightAnimLibrary.h"
#include "XR_IOConsole.h"
#include "xr_ioc_cmd.h"
#include "xr_input.h"
#include "xr_level_controller.h"
#include "line_edit_control.h"
#include "DevToolsHost.h"
#include "devtools/ImGuiHelpers.hpp"
#include "StringTable/StringTable.h"

#include "Include/xrRender/FactoryPtr.h"
#include "Include/xrRender/UIRender.h"
#include "Include/xrRender/UIShader.h"

#include "ui_core/IUICore.hpp"
#include "xrUICore/ui_debug.h"
#include "xrUICore/ui_styles.h"

#include <SDL3/SDL.h>

#include <memory>

float ps_ui_scale = 0.0f; // `ui_scale`: <= 0 auto (#101)
extern bool g_bRendering; // device.cpp

namespace xray::engine
{
namespace
{
EngineContext* s_engine_context{};

IUIRender& LegacyUIRender()
{
    IUIRender* render = s_engine_context && s_engine_context->ui_render ? s_engine_context->ui_render
                                                                        : xray::engine::Runtime().ui_render;
    VERIFY2(render, "ui host: no IUIRender (renderer not set up)");
    return *render;
}

// --- Render ---------------------------------------------------------------------------------

class EngineUIShader final : public ui::IUIShaderResource
{
public:
    FactoryPtr<IUIShader> native;

    void Copy(const ui::IUIShaderResource& from) override
    {
        native->Copy(*static_cast<const EngineUIShader&>(from).native);
    }
    void create(pcstr shader, pcstr texture) override { native->create(shader, texture); }
    bool inited() const override { return native->inited(); }
    void destroy() override { native->destroy(); }
    bool Equals(const ui::IUIShaderResource& other) const override
    {
        return *native == *static_cast<const EngineUIShader&>(other).native;
    }
    bool GetBaseTextureResolution(Fvector2& res) const override { return native->GetBaseTextureResolution(res); }
    ui::UIImGuiTexture GetImGuiTextureId() const override
    {
        static_assert(sizeof(ImTextureID) == sizeof(u64), "ui::UIImGuiTexture::texture must hold ImTextureID");
        const xrImTextureData data = native->GetImGuiTextureId();
        return {static_cast<u64>(data.texture), data.size};
    }
};

class EngineUIRenderBackend final : public ui::IUIRenderBackend
{
public:
    std::unique_ptr<ui::IUIShaderResource> CreateShader() override { return std::make_unique<EngineUIShader>(); }

    void SetShader(const ui::IUIShaderResource& shader) override
    {
        LegacyUIRender().SetShader(*static_cast<const EngineUIShader&>(shader).native);
    }
    void SetAlphaRef(int aref) override { LegacyUIRender().SetAlphaRef(aref); }
    void SetScissor(const Irect* rect) override { LegacyUIRender().SetScissor(const_cast<Irect*>(rect)); }
    void PushPoint(float x, float y, float z, u32 color, float u, float v) override
    {
        LegacyUIRender().PushPoint(x, y, z, color, u, v);
    }
    void StartPrimitive(u32 max_verts, ePrimitiveType prim_type, ePointType point_type) override
    {
        LegacyUIRender().StartPrimitive(max_verts, static_cast<IUIRender::ePrimitiveType>(prim_type),
                                        static_cast<IUIRender::ePointType>(point_type));
    }
    void FlushPrimitive() override { LegacyUIRender().FlushPrimitive(); }
    pcstr UpdateShaderName(pcstr tex_name, pcstr sh_name) override
    {
        return LegacyUIRender().UpdateShaderName(tex_name, sh_name);
    }
    void CacheSetXformWorld(const Fmatrix& m) override { LegacyUIRender().CacheSetXformWorld(m); }
    void CacheSetCullMode(CullMode mode) override
    {
        LegacyUIRender().CacheSetCullMode(static_cast<IUIRender::CullMode>(mode));
    }
};

static_assert(int(ui::IUIRenderBackend::ptTriList) == int(IUIRender::ptTriList));
static_assert(int(ui::IUIRenderBackend::ptLineList) == int(IUIRender::ptLineList));
static_assert(int(ui::IUIRenderBackend::pttLIT) == int(IUIRender::pttLIT));
static_assert(int(ui::IUIRenderBackend::cmCCW) == int(IUIRender::cmCCW));

// --- Fonts ----------------------------------------------------------------------------------

class EngineFontFactory final : public ui::IUIFontFactory
{
public:
    IUIFont* CreateFont(pcstr section, pcstr shader, pcstr texture, u8 flags) override
    {
        auto* font = xr_new<CGameFont>(shader, texture, flags);
#ifdef DEBUG
        font->m_font_name = section;
#else
        UNUSED(section);
#endif
        return font;
    }

    void DestroyFont(IUIFont* font) noexcept override
    {
        auto* game_font = static_cast<CGameFont*>(font);
        xr_delete(game_font);
    }
};

// --- Sound ----------------------------------------------------------------------------------

class EngineUISound final : public ui::IUISound
{
public:
    ref_sound sound;

    void Play2D() override
    {
        if (sound._handle())
            sound.play(nullptr, sm_2D);
    }
};

class EngineUISoundSink final : public ui::IUISoundSink
{
public:
    std::unique_ptr<ui::IUISound> CreateSound(pcstr name) override
    {
        auto result = std::make_unique<EngineUISound>();
        result->sound.create(name, st_Effect, sg_SourceType);
        return result;
    }
};

// --- Input ----------------------------------------------------------------------------------

class EngineLineEdit final : public ui::IUILineEdit
{
public:
    explicit EngineLineEdit(size_t buffer_size) : m_control(buffer_size) {}

    void init(size_t buffer_size, InitMode mode) override
    {
        m_control.init(buffer_size, static_cast<text_editor::init_mode>(mode));
    }
    void set_selected_mode(bool status) override { m_control.set_selected_mode(status); }
    void assign_callback(int dik, KeyState state, const Callback& callback) override
    {
        m_control.assign_callback(dik, static_cast<text_editor::key_state>(state), callback);
    }
    void on_ir_capture() override { m_control.on_ir_capture(); }
    void on_ir_release() override { m_control.on_ir_release(); }
    void on_key_press(int dik) override { m_control.on_key_press(dik); }
    void on_key_hold(int dik) override { m_control.on_key_hold(dik); }
    void on_key_release(int dik) override { m_control.on_key_release(dik); }
    void on_text_input(pcstr text) override { m_control.on_text_input(text); }
    void on_frame() override { m_control.on_frame(); }
    bool get_key_state(KeyState mask) const override
    {
        return m_control.get_key_state(static_cast<text_editor::key_state>(mask));
    }
    bool need_update() const override { return m_control.need_update(); }
    pcstr str_edit() const override { return m_control.str_edit(); }
    pcstr str_before_cursor() const override { return m_control.str_before_cursor(); }
    void set_edit(pcstr str) override { m_control.set_edit(str); }

private:
    text_editor::line_edit_control m_control;
};

static_assert(int(ui::IUILineEdit::im_read_only) == int(text_editor::im_read_only));
static_assert(int(ui::IUILineEdit::im_file_name_mode) == int(text_editor::im_file_name_mode));
static_assert(u32(ui::IUILineEdit::ks_force) == u32(text_editor::ks_force));

class EngineUIInputSource final : public ui::IUIInputSource
{
public:
    bool KeyState(int dik) const override
    {
        return xray::engine::GetInput() && xray::engine::GetInput()->iGetAsyncKeyState(dik);
    }
    bool GetMousePos(Ivector2& pos) const override
    {
        return xray::engine::GetInput() && xray::engine::GetInput()->iGetAsyncMousePos(pos);
    }
    bool SetMousePos(const Ivector2& pos) override
    {
        return xray::engine::GetInput() && xray::engine::GetInput()->iSetMousePos(pos);
    }
    bool IsExclusiveMode() const override
    {
        return xray::engine::GetInput() && xray::engine::GetInput()->IsExclusiveMode();
    }
    bool IsControllerActive() const override
    {
        return xray::engine::GetInput() && xray::engine::GetInput()->IsCurrentInputTypeController();
    }

    bool IsBinded(EGameActions action, int dik, EKeyContext context) const override
    {
        return ::IsBinded(action, dik, context);
    }
    EGameActions GetBindedAction(int dik, EKeyContext context) const override
    {
        return ::GetBindedAction(dik, context);
    }
    EGameActions ActionNameToId(pcstr name) const override { return ::ActionNameToId(name, true); }
    int KeynameToDik(pcstr name) const override { return ::KeynameToDik(name, true); }

    std::unique_ptr<ui::IUILineEdit> CreateLineEdit(size_t buffer_size) override
    {
        return std::make_unique<EngineLineEdit>(buffer_size);
    }
};

// --- Console, strings, light animations -----------------------------------------------------

class EngineUIConsoleSink final : public ui::IUIConsoleSink
{
public:
    void Execute(pcstr command) override { xray::engine::GetConsole()->Execute(command); }
    pcstr GetString(pcstr name) const override { return xray::engine::GetConsole()->GetString(name); }
    int GetInteger(pcstr name, int& min, int& max) const override
    {
        return xray::engine::GetConsole()->GetInteger(name, min, max);
    }
    float GetFloat(pcstr name, float& min, float& max) const override
    {
        return xray::engine::GetConsole()->GetFloat(name, min, max);
    }
    bool GetBool(pcstr name) const override { return xray::engine::GetConsole()->GetBool(name); }
    pcstr GetToken(pcstr name) const override { return xray::engine::GetConsole()->GetToken(name); }
    const xr_token* GetXRToken(pcstr name) const override { return xray::engine::GetConsole()->GetXRToken(name); }
};

class EngineUIStringTable final : public ui::IUIStringTable
{
public:
    shared_str Translate(const shared_str& id) const override { return StringTable().translate(id); }
};

class EngineLightAnim final : public ui::IUILightAnim
{
public:
    explicit EngineLightAnim(CLAItem& item) : m_item(item) {}

    u32 CalculateRGB(float time, int& frame) const override { return m_item.CalculateRGB(time, frame); }
    u32 CalculateBGR(float time, int& frame) const override { return m_item.CalculateBGR(time, frame); }
    float Length_sec() const override { return m_item.Length_sec(); }

private:
    CLAItem& m_item;
};

class EngineLightAnimSource final : public ui::ILightAnimSource
{
public:
    const ui::IUILightAnim* Find(pcstr name) override
    {
        CLAItem* item = LALib.FindItem(name);
        if (!item)
            return nullptr;
        auto& adapter = m_adapters[item];
        if (!adapter)
            adapter = std::make_unique<EngineLightAnim>(*item);
        return adapter.get();
    }

    void Clear() { m_adapters.clear(); }

private:
    xr_map<CLAItem*, std::unique_ptr<EngineLightAnim>> m_adapters;
};

// --- Debug inspector (ImGui) ----------------------------------------------------------------

class ImGuiUIInspector final : public ui::IUIDebugInspector
{
public:
    bool CollapsingHeader(pcstr label) override { return ImGui::CollapsingHeader(label); }
    void Separator() override { ImGui::Separator(); }
    void SameLine() override { ImGui::SameLine(); }
    void Text(pcstr text) override { ImGui::TextUnformatted(text); }
    void LabelText(pcstr label, pcstr text) override { ImGui::LabelText(label, "%s", text); }
    void BulletText(pcstr text) override { ImGui::BulletText("%s", text); }
    void BeginDisabled(bool disabled) override { ImGui::BeginDisabled(disabled); }
    void EndDisabled() override { ImGui::EndDisabled(); }
    void SetItemTooltip(pcstr text) override { ImGui::SetItemTooltip("%s", text); }

    bool Button(pcstr label) override { return ImGui::Button(label); }
    bool Checkbox(pcstr label, bool* value) override { return ImGui::Checkbox(label, value); }
    bool DragFloat(pcstr label, float* value, float speed, float min, float max) override
    {
        return ImGui::DragFloat(label, value, speed, min, max);
    }
    bool DragFloat2(pcstr label, float* value) override { return ImGui::DragFloat2(label, value); }
    bool DragFloat4(pcstr label, float* value, float speed, float min, float max) override
    {
        return ImGui::DragFloat4(label, value, speed, min, max);
    }
    bool DragInt(pcstr label, int* value, float speed, int min, int max) override
    {
        return ImGui::DragInt(label, value, speed, min, max);
    }
    bool DragInt2(pcstr label, int* value) override { return ImGui::DragInt2(label, value); }
    bool DragU32(pcstr label, u32* value) override { return ImGui::DragScalar(label, ImGuiDataType_U32, value); }
    bool ColorEdit4(pcstr label, float* rgba) override { return ImGui::ColorEdit4(label, rgba); }
    bool ColorEdit4(pcstr label, u32& argb) override { return imgui::ColorEdit4(label, argb); }
    bool Selector(pcstr label, int& current, const pcstr* items, int count) override
    {
        return imgui::Selector(label, current, const_cast<cpcstr*>(items), count);
    }

    bool TreeNode(const void* id, u32 flags, pcstr text) override
    {
        ImGuiTreeNodeFlags f = ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_OpenOnArrow;
        if (flags & tree_selected)
            f |= ImGuiTreeNodeFlags_Selected;
        if (flags & tree_leaf)
            f |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_Bullet;
        return ImGui::TreeNodeEx(id, f, "%s", text);
    }
    void TreePop() override { ImGui::TreePop(); }
    bool IsItemClicked() override { return ImGui::IsItemClicked(); }
    bool IsItemHovered() override { return ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled); }

    void DrawRect(const Fvector2& lt, const Fvector2& rb, u32 color, bool foreground) override
    {
        const auto vp = ImGui::GetMainViewport();
        const auto list = foreground ? ImGui::GetForegroundDrawList(vp) : ImGui::GetBackgroundDrawList(vp);
        list->AddRect({lt.x, lt.y}, {rb.x, rb.y}, color);
    }
    void DrawLine(const Fvector2& from, const Fvector2& to, u32 color, float thickness) override
    {
        ImGui::GetForegroundDrawList(ImGui::GetMainViewport())
            ->AddLine({from.x, from.y}, {to.x, to.y}, color, thickness);
    }
    void DrawCircleFilled(const Fvector2& center, float radius, u32 color) override
    {
        ImGui::GetForegroundDrawList(ImGui::GetMainViewport())->AddCircleFilled({center.x, center.y}, radius, color);
    }
    void DrawText(const Fvector2& pos, u32 color, pcstr text) override
    {
        ImGui::GetForegroundDrawList(ImGui::GetMainViewport())->AddText({pos.x, pos.y}, color, text);
    }
    Fvector2 CalcTextSize(pcstr text) override
    {
        const ImVec2 size = ImGui::CalcTextSize(text);
        return {size.x, size.y};
    }
};

// The "UI Debugger" developer tool over the ui_core debugger state (was CUIDebugger itself).
class UIDebuggerTool final : public devtools::DevTool
{
public:
    explicit UIDebuggerTool(CUIDebugger& debugger) : m_debugger(debugger) {}

    void on_tool_frame() override;
    pcstr tool_name() const override { return "UI Debugger"; }

    void reset_settings() override { m_debugger.ResetSettings(); }
    void apply_setting(pcstr line) override { m_debugger.ApplySetting(line); }
    void save_settings(ImGuiTextBuffer* buffer) const override
    {
        R_ASSERT1_CURE(buffer, return);
        xr_string text;
        m_debugger.SaveSettings(text);
        buffer->append(text.c_str());
    }
    size_t estimate_settings_size() const override { return m_debugger.EstimateSettingsSize(); }

private:
    CUIDebugger& m_debugger;
};

void UIDebuggerTool::on_tool_frame()
{
#ifndef MASTER_GOLD
    if (!get_open_state())
        return;

    auto& state = m_debugger.State();

    if (ImGui::Begin(tool_name(), &get_open_state(), xray::engine::GetDevice().editor().GetToolWindowFlags()))
    {
        if (ImGui::BeginMenuBar())
        {
            ImGui::Checkbox("Draw rects", &state.settings.drawWndRects);

            if (ImGui::BeginMenu("Options"))
            {
                if (ImGui::Button("Reset options"))
                    m_debugger.ResetSettings();

                ImGui::Checkbox("Randomly coloured rects", &state.settings.coloredRects);

                ImGui::Text("");
                ImGui::Text("Rect colouring:");

                auto& colors = state.settings.colors;

                imgui::ColorEdit4("Examined", colors.examined);
                imgui::ItemHelp("A window that is hovered here, in the tree of the UI Debugger");
                imgui::ColorEdit4("Focused", colors.focused);
                imgui::ItemHelp("Window currectly selected in the focus system");

                ImGui::BeginDisabled(state.settings.coloredRects);
                imgui::ColorEdit4("Normal", colors.normal);
                imgui::ItemHelp("Just a normal window");
                imgui::ColorEdit4("Normal hovered", colors.normalHovered);
                imgui::ItemHelp("Just a normal window hovered by in-game cursor");
                imgui::ColorEdit4("Valuable focusable", colors.focusableValuable);
                imgui::ItemHelp("Window that is currently valuable in the focus system");
                imgui::ColorEdit4("Valuable focusable hovered", colors.focusableValuableHovered);
                imgui::ItemHelp("Valuable window hovered by in-game cursor");
                imgui::ColorEdit4("Non valuable focusable", colors.focusableNonValuable);
                imgui::ItemHelp("Window that is currently non-valuable in the focus system");
                imgui::ColorEdit4("Non valuable focusable hovered", colors.focusableNonValuableHovered);
                imgui::ItemHelp("Non-valuable window hovered by in-game cursor");
                ImGui::EndDisabled();

                imgui::ColorEdit4("Direction arrow", colors.directionArrow);
                imgui::ItemHelp("The color of the arrow being drawn when examining the focus system");
                imgui::ColorEdit4("Direction text", colors.directionText);
                imgui::ItemHelp("The color of the text being drawn when examining the focus system");

                ImGui::EndMenu();
            }

            if (UIStyles && ImGui::BeginMenu("Styles"))
            {
                if (ImGui::BeginCombo("##", UIStyles->GetCurrentStyleName()))
                {
                    for (const auto& [name, id] : UIStyles->GetToken())
                    {
                        if (!name)
                            continue;
                        if (ImGui::Selectable(name, name == UIStyles->GetCurrentStyleName()))
                            UIStyles->SetStyle(name, true);
                    }
                    ImGui::EndCombo();
                }

                if (ImGui::Button("Reload UI"))
                    UIStyles->Reset();

                ImGui::EndMenu();
            }

            ImGui::EndMenuBar();
        }

        constexpr ImGuiTableFlags flags = ImGuiTableFlags_Resizable | ImGuiTableFlags_Reorderable |
                                          ImGuiTableFlags_BordersInner | ImGuiTableFlags_SizingFixedFit |
                                          ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY;

        if (ImGui::BeginTable("UI tree and properties", 2, flags))
        {
            ImGui::TableSetupColumn("Tree");
            ImGui::TableSetupColumn("Selected element properties", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();

            ImGui::TableNextColumn();
            for (const auto& window : m_debugger.RootWindows())
            {
                window->FillDebugTree(state);
                m_debugger.CommitSelection();
            }
            ImGui::TableNextColumn();
            if (state.selected)
            {
                const bool debug = xrDebug::DebuggerIsPresent();
                if (ImGui::Button("Debug break at element"))
                {
                    if (debug)
                        DEBUG_BREAK;
                }
                if (!debug)
                    ImGui::SetItemTooltip("No debugger attached to the process");

                state.selected->FillDebugInfo();
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
#endif
}

// --- Engine hooks ---------------------------------------------------------------------------

class UIRenderBridge final : public pureRender
{
public:
    explicit UIRenderBridge(ui::IUIRenderable& renderable) : m_renderable(renderable) {}
    void OnRender() override { m_renderable.OnRender(); }
    [[nodiscard]] ui::IUIRenderable& Renderable() const noexcept { return m_renderable; }

private:
    ui::IUIRenderable& m_renderable;
};

class EngineUIHooks final : public ui::UIEngineHooks
{
public:
    ui::UIFrameState Frame() const override
    {
        ui::UIFrameState s;
        s.width = xray::engine::GetDevice().dwWidth;
        s.height = xray::engine::GetDevice().dwHeight;
        s.logical_width = static_cast<u32>(std::max(xray::engine::GetDevice().m_rcWindowClient.w, 0));
        s.logical_height = static_cast<u32>(std::max(xray::engine::GetDevice().m_rcWindowClient.h, 0));
        s.cursor_fits_display = m_cursor_fits_display;
        s.time_global = xray::engine::GetDevice().dwTimeGlobal;
        s.time_continual = xray::engine::GetDevice().dwTimeContinual;
        s.frame = xray::engine::GetDevice().dwFrame;
        s.time_delta = xray::engine::GetDevice().fTimeDelta;
        s.time_factor = xray::engine::GetDevice().time_factor();
        s.rendering = g_bRendering;
        return s;
    }

    void RefreshWindowMetrics() override
    {
        xray::engine::GetDevice().UpdateWindowRects();
        const int w = xray::engine::GetDevice().m_rcWindowClient.w;
        const int h = xray::engine::GetDevice().m_rcWindowClient.h;
        // The system cursor can reach the whole client area when it fits on the window's own
        // display (logical points on both sides).
        SDL_Rect display{};
        const SDL_DisplayID id =
            xray::engine::GetDevice().m_sdlWnd ? SDL_GetDisplayForWindow(xray::engine::GetDevice().m_sdlWnd) : 0;
        if (id && SDL_GetDisplayBounds(id, &display))
            m_cursor_fits_display = display.w >= w && display.h >= h;
    }

    void AddRenderable(ui::IUIRenderable& renderable, int priority) override
    {
        auto& bridge = m_bridges.emplace_back(std::make_unique<UIRenderBridge>(renderable));
        xray::engine::GetDevice().seqRender.Add(bridge.get(), priority);
    }

    void RemoveRenderable(ui::IUIRenderable& renderable) override
    {
        for (auto it = m_bridges.begin(); it != m_bridges.end();)
        {
            if (&(*it)->Renderable() == &renderable)
            {
                xray::engine::GetDevice().seqRender.Remove(it->get());
                it = m_bridges.erase(it);
            }
            else
                ++it;
        }
    }

    void RequestUIReset() override { xray::engine::GetDevice().seqUIReset.Process(); }

    void AttachDebugger(CUIDebugger* debugger) override
    {
        m_tool.reset();
        if (debugger)
        {
            m_tool = std::make_unique<UIDebuggerTool>(*debugger);
            xray::engine::GetDevice().editor().RegisterTool(*m_tool); // unregisters itself on destruction
        }
    }

    void Shutdown()
    {
        for (auto& bridge : m_bridges)
            xray::engine::GetDevice().seqRender.Remove(bridge.get());
        m_bridges.clear();
        m_tool.reset();
    }

private:
    xr_vector<std::unique_ptr<UIRenderBridge>> m_bridges;
    std::unique_ptr<UIDebuggerTool> m_tool;
    bool m_cursor_fits_display{true};
};

// Engine device / UI resets -> ui_core reset listeners (UICore, fonts, cursor, text lines).
class UIResetBridge final : public pureDeviceReset, public pureUIReset
{
    CRenderDevice& m_device;

public:
    explicit UIResetBridge(CRenderDevice& device) : m_device(device)
    {
        m_device.seqDeviceReset.Add(this, REG_PRIORITY_NORMAL);
        m_device.seqUIReset.Add(this, REG_PRIORITY_NORMAL);
    }
    // `pure*` interfaces have no virtual destructor; `final` + unique_ptr<UIResetBridge> owner.
    ~UIResetBridge()
    {
        m_device.seqUIReset.Remove(this);
        m_device.seqDeviceReset.Remove(this);
    }
    UIResetBridge(const UIResetBridge&) = delete;
    UIResetBridge& operator=(const UIResetBridge&) = delete;

    void OnDeviceReset() override
    {
        RefreshUIDisplayScale();
        ui::BroadcastDeviceReset();
    }
    void OnUIReset() override { ui::BroadcastUIReset(); }
};

EngineUIRenderBackend s_render;
EngineFontFactory s_fonts;
EngineUISoundSink s_sound;
EngineUIInputSource s_input;
EngineUIConsoleSink s_console;
EngineLightAnimSource s_light_anims;
EngineUIStringTable s_strings;
EngineUIHooks s_hooks;
ImGuiUIInspector s_inspector;
std::unique_ptr<UIResetBridge> s_reset_bridge;

// `ui_scale`: applies immediately (layout + fonts) when a UI core is alive.
class CCC_UIScale final : public CCC_Float
{
public:
    CCC_UIScale(pcstr name, float* value, float min, float max) : CCC_Float(name, value, min, max) {}

    void Execute(pcstr args) override
    {
        CCC_Float::Execute(args);
        // Compare the resolved scale, not the variable: `ui_scale 0` (auto) on a 2x display
        // after `ui_scale 2` changes nothing, while `ui_scale 0` after `1.5` gives 2.
        if (!RefreshUIDisplayScale() || !ui::CurrentCore())
            return;
        ui::BroadcastDeviceReset(); // layout (UICore::OnDeviceReset)
        s_hooks.RequestUIReset();   // fonts (CFontManager::OnUIReset -> IUIFont::SetScale)
    }
};
} // namespace

bool RefreshUIDisplayScale()
{
    // Drawable pixels vs logical points of the main window (L1 IWindow); without a window the
    // render size and the client rect (headless: equal, scale 1).
    int pixel_w = static_cast<int>(xray::engine::GetDevice().dwWidth),
        pixel_h = static_cast<int>(xray::engine::GetDevice().dwHeight);
    int logical_w = xray::engine::GetDevice().m_rcWindowClient.w,
        logical_h = xray::engine::GetDevice().m_rcWindowClient.h;
    if (s_engine_context && s_engine_context->main_window)
    {
        s_engine_context->main_window->GetSizeInPixels(pixel_w, pixel_h);
        s_engine_context->main_window->GetSize(logical_w, logical_h);
    }
    return ui::UpdateDisplayScale(ps_ui_scale, pixel_w, pixel_h, logical_w, logical_h);
}

void InstallUIHost(EngineContext& context)
{
    s_engine_context = &context;

    ui::UIContext ctx;
    ctx.render = &s_render;
    ctx.fonts = &s_fonts;
    ctx.sound = &s_sound;
    ctx.input = &s_input;
    ctx.console = &s_console;
    ctx.light_anims = &s_light_anims;
    ctx.strings = &s_strings;
    ctx.hooks = &s_hooks;
#ifndef MASTER_GOLD
    ctx.debug = &s_inspector;
#endif
    ui::InstallContext(ctx);
    // No main window yet (CEngine::Initialize runs before CRenderDevice::Create): 1x for now;
    // CApplication refreshes it right after device.Create(), before the UI core exists.
    RefreshUIDisplayScale();

    s_reset_bridge = std::make_unique<UIResetBridge>(*context.device);
}

void RemoveUIHost(EngineContext& context)
{
    s_reset_bridge.reset();
    s_hooks.Shutdown();
    s_light_anims.Clear();
    ui::RemoveContext();
    context.ui = nullptr;
    s_engine_context = nullptr;
}

void RegisterUIConsoleCommands()
{
    CMD4(CCC_UIScale, "ui_scale", &ps_ui_scale, 0.0f, ui::MAX_DISPLAY_SCALE);
}

IUIShader& NativeUIShader(ui::ShaderHandle& shader)
{
    return *static_cast<EngineUIShader&>(*shader).native;
}
} // namespace xray::engine
