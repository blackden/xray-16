#pragma once
#include "xrEngine/EngineAPI.h"
#include "xrEngine/EventAPI.h"
#include "xrEngine/pure.h"
#include "render/RenderEngineHost.hpp" // xray::render::IRenderHud (M3.4 #36)
#include "Include/xrRender/DeviceFlags.h"

extern Flags32 psHUD_Flags; // HUD_* bits: Include/xrRender/DeviceFlags.h

class IGameObject;

// Render_First / Render_Last / RenderActiveItemUI / RenderActiveItemUIQuery: xray::render::IRenderHud.
class XR_NOVTABLE CCustomHUD : public IEventReceiver, public CUIResetNotifier, public xray::render::IRenderHud
{
public:
    virtual void OnFrame() = 0;
    virtual void Load() = 0;
    virtual void OnDisconnected() = 0;
    virtual void OnConnected() = 0;
    virtual void net_Relcase(IGameObject* object) = 0;
};
