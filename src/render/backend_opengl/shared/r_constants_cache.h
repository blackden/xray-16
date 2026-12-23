#pragma once

#include "r_constants.h"

#if defined(USE_OGL)
#include "gl/glr_constants_cache.h"
#else
#error No graphics API selected or enabled!
#endif
