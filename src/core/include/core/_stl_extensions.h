#pragma once

#include "core/xr_types.h"
#include "math/_rect.h"
#include "math/_plane.h"
#include "math/_vector2.h"
#include "math/_vector3d.h"
#include "math/_color.h"
#include "core/_std_extensions.h"
#include "core/xrMemory.h"
#include "xrCommon/xr_array.h"
#include "xrCommon/xr_vector.h"
#include "xrCommon/xr_map.h"
#include "xrCommon/xr_set.h"
#include "xrCommon/xr_stack.h"
#include "xrCommon/xr_list.h"
#include "xrCommon/xr_deque.h"
#include "core/xrstring.h"
#include "xrCommon/xr_string.h"
#include "xrCommon/xr_unordered_map.h"
#include "core/xrDebug_macros.h" // only for pragma todo. Remove once handled.

#pragma todo("tamlin: This header includes pretty much every std collection there are. Compiler-hog! FIX!")

#include "xrCommon/predicates.h"

// tamlin: TODO (low priority, for a rainy day): Rename these macros from DEFINE_* to DECLARE_*
// Xottab_DUTY: TODO: or maybe use Im-Dex variant (Get rid of this DEFINE macroses)

// STL extensions
#include "core/FixedVector.h"
#include "core/buffer_vector.h"
