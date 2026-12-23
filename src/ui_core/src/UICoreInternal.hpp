#pragma once

// Private to L2 `ui_core` (M3.5 #37).

namespace xray::ui
{
class IUICore;

namespace detail
{
// UICore registers itself at the end of its constructor and unregisters first in its destructor.
void SetCurrentCore(IUICore* core) noexcept;
} // namespace detail
} // namespace xray::ui
