// XXX tamlin: This header is a HOG! It includes tons of headers, while it's the ONLY
// place defining f.ex. fsimilar, deg2rad, clampr. Split it up!
#pragma once
#ifndef _vector_included
#define _vector_included

#include "math/math_constants.h"
// Define types and namespaces (CPU & FPU)
#include "core/xr_types.h"
#include "core/_math.h"
#include "math/_bitwise.h"
#include "core/_std_extensions.h"
#include "xrCommon/math_funcs_inline.h"

struct Fquaternion;

#pragma pack(push)
#pragma pack(1)

#include "math/_random.h"

#include "math/_color.h"
#include "math/_vector3d.h"
#include "math/_vector2.h"
#include "math/_vector4.h"
#include "math/_matrix.h"
#include "math/_matrix33.h"
#include "math/_quaternion.h"
#include "math/_rect.h"
#include "math/_fbox.h"
#include "math/_fbox2.h"
#include "math/_obb.h"
#include "core/_sphere.h"
#include "core/_cylinder.h"
#include "math/_random.h"
#include "core/_compressed_normal.h"
#include "math/_plane.h"
#include "math/_plane2.h"
#include "core/_flags.h"
#include "xrCommon/math_funcs.h"
#ifdef DEBUG
#include "core/dump_string.h"
#endif
#pragma pack(pop)

#endif // include guard
