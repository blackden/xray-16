#pragma once

#include "r_constants.h"

#if defined(USE_OGL)
#include "Layers/xrRenderGL/glr_constants_cache.h"
#else
#error No graphics API selected or enabled!
#endif
