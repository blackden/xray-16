#pragma once

#include "r_constants.h"

#if defined(USE_OGL)
#include "gl/glr_constants_cache.h"
#elif defined(USE_SDL_GPU)
#include "SdlGpuConstantsCache.h"
#else
#error No graphics API selected or enabled!
#endif
