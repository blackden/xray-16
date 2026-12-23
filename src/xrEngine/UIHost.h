#pragma once

// L3 `engine` (M3.5 #37): implements the engine services of the L2 `ui_core` module
// (xray::ui::UIContext over CRenderDevice, IUIRender / FactoryPtr<IUIShader>, CGameFont, ref_sound,
// CInput + key bindings + line_edit_control, CConsole, LALib, CStringTable, the editor (ImGui)),
// installs them with xray::ui::InstallContext() and forwards device / UI resets into the module.
// CEngine::Initialize() installs, CEngine::Destroy() removes. Also owns the HiDPI `ui_scale`
// console variable (#101): <= 0 = auto (drawable / logical ratio), else the user's factor.

class IUIShader;

namespace xray::ui
{
class ShaderHandle;
} // namespace xray::ui

namespace xray::engine
{
struct EngineContext;

void InstallUIHost(EngineContext& context);
void RemoveUIHost(EngineContext& context);

// Registers `ui_scale` (from CCC_Register()).
void RegisterUIConsoleCommands();

// Re-resolves the HiDPI scale from `ui_scale` and the current window into the ui_core context;
// true when it changed (a live UI core then needs a device + UI reset). Called at install, right
// after CRenderDevice::Create() (the first real window size), on device resets and by `ui_scale`.
bool RefreshUIDisplayScale();

// Legacy adapter for L3/L4 code that still talks to the renderer's IUIRender directly: the
// render object behind a ui_core shader handle (allocated on first use).
IUIShader& NativeUIShader(xray::ui::ShaderHandle& shader);
} // namespace xray::engine
