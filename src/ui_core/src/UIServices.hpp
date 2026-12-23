#pragma once

// Private to L2 `ui_core` (M3.5 #37): short accessors of the installed engine services.
// Non-null by contract: Context() and InstallContext() R_ASSERT an installed, complete context.

#include "ui_core/IUICore.hpp"

namespace xray::ui
{
inline UIEngineHooks& Hooks()
{
    return *Context().hooks;
}
inline IUIInputSource& InputSource()
{
    return *Context().input;
}
inline IUIConsoleSink& ConsoleSink()
{
    return *Context().console;
}
inline IUIStringTable& Strings()
{
    return *Context().strings;
}
inline ILightAnimSource& LightAnims()
{
    return *Context().light_anims;
}
inline IUISoundSink& Sounds()
{
    return *Context().sound;
}
inline IUIFontFactory& FontFactory()
{
    return *Context().fonts;
}
// nullptr when the engine provides no inspector.
inline IUIDebugInspector* Inspector()
{
    return HasContext() ? Context().debug : nullptr;
}

inline shared_str Translate(const shared_str& id)
{
    return Strings().Translate(id);
}
} // namespace xray::ui
