#pragma once

// Precompiled header of L2 `ui_core` (M3.5 #37): L0 (xrCore, vfs) + the module's own contracts.
// No engine (xrEngine), render, sound, scripting or ImGui headers: engine services come from
// xray::ui::Context().

#include "Common/Common.hpp"

#include "xrCore/xrCore.h"
#include "xrCore/_std_extensions.h"
#include "xrCore/log.h"
#include "xrCore/FS.h"
#include "xrCore/xr_token.h"
#include "vfs/vfs.h"

#include "platform/InputActions.hpp"
#include "platform/InputCodes.hpp"

#include "ui_core/IUICore.hpp"
#include "ui_core/UIContext.hpp"
#include "UIServices.hpp"

#include "ui_defs.h"
#include "ui_base.h"

#include "Windows/UIWindow.h"

// PURE_DYNAMIC_CAST: the legacy `smart_cast` of the widgets is a plain dynamic_cast.
#ifndef smart_cast
#define smart_cast dynamic_cast
#endif
