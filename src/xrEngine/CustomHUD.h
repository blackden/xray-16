#pragma once
#include "xrEngine/EngineAPI.h"
#include "xrEngine/EventAPI.h"
#include "xrEngine/pure.h"
#include "render/RenderEngineHost.hpp" // xray::render::IRenderHud (M3.4 #36)
#include "Include/xrRender/DeviceFlags.h"

extern Flags32 psHUD_Flags; // HUD_* bits: Include/xrRender/DeviceFlags.h

class IGameObject;

// Render_First / Render_Last / RenderActiveItemUI / RenderActiveItemUIQuery: xray::render::IRenderHud.
// Registered in the device's UI reset sequence for its whole life (was CUIResetNotifier, which
// is an L4-only shim since M3.7 #39); OnUIReset() stays a pureUIReset virtual for the game HUD.
class XR_NOVTABLE CCustomHUD : public IEventReceiver, public pureUIReset, public xray::render::IRenderHud
{
public:
    CCustomHUD();
    ~CCustomHUD() override;

    virtual void OnFrame() = 0;
    virtual void Load() = 0;
    virtual void OnDisconnected() = 0;
    virtual void OnConnected() = 0;
    virtual void net_Relcase(IGameObject* object) = 0;
};
