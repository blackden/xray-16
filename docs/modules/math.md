# Module: math (Layer L0)

## Purpose
Scalar, vector, matrix, quaternion, box/plane and colour math used by every
other layer, plus the small RNGs (`CRandom`, `CRandom32`, `fast_lc16`).
CMake `STATIC` target `xrMiscMath` (`src/math/`). Pure computation: no I/O,
no logging; the only global state is `Fidentity` and `Random`.

## Allowed Dependencies
- Lower layers: none (L0 leaf).
- External libraries: C++20 standard library only (`<cstdint>`, `<cmath>`,
  `<cassert>`, `<limits>`, `<algorithm>`, `<random>`).
- Forbidden: `xrCore`, `Common/`, `xrCommon/`, `xrAPI`, `Externals/`, any
  `${XRAY_SOURCE_DIR}/src` include root, any L1–L4 header. `xrCore` links
  `xrMiscMath` (`PUBLIC`), so `math` must never link `xrCore` (cycle).

## Public Contract (`include/math/`)
- `math_types.h`: `s8..s64`, `u8..u64`, `f32`, `f64`, `BOOL`, `type_max/min/zero/epsilon`,
  `flt_*`, `dbl_*`, `int_*`, `IC`/`ICF`/`ICN` (token-identical to
  `Common/Compiler.inl`; `xrCore/xr_types.h` includes it, no redefinitions),
  `XR_MATH_ASSERT(e)`.
- `math_constants.h`: `EPS*`, `PI*`, `M_PI`, `M_SQRT1_2`.
- `math_funcs_inline.h`: `_abs`, `_sqrt`, `_sin`, `_cos`, `fsimilar`, `fis_zero`,
  `deg2rad`, `clamp`, `clampr`, `snapto`, `_min`, `_max`, `_sqr`, `_valid`.
- `_bitwise.h`: `iFloor`, `iCeil`, `btw*`, `apx_asin/acos`.
- `_random.h`: `CRandom` (declares `extern CRandom Random;`).
- Globals `Fmatrix Fidentity` (`_matrix.h`) and `CRandom Random` are defined in
  `src/xrMiscMath.cpp`, so `xrMiscMath` links standalone (no undefined symbols).
  `xrCore` `_initialize_cpu()` (`_math.cpp`) seeds `Random` and fills `Fidentity`;
  without `xrCore`, `Fidentity` is zero until `Fidentity.identity()` is called.
- `_vector2.h`, `_vector3d.h`, `_vector3d_ext.h`, `_vector4.h`: `Fvector`, `Fvector2/3/4`, `Ivector*`.
- `_matrix.h`, `_matrix33.h`, `_quaternion.h`: `Fmatrix`, `Fmatrix33`, `Fquaternion`.
- `_plane.h`, `_plane2.h`, `_obb.h`, `_fbox.h`, `_fbox2.h`, `_rect.h`: geometry primitives.
- `_color.h`: `Fcolor`, `color_rgba/argb*`.
- `Random32.hpp`: `CRandom32`; `fast_lc16.hpp`: `fast_lc16` (URBG for `std::shuffle`).

Out-of-line definitions live in `src/` (`matrix.cpp`, `vector.cpp`,
`quaternion.cpp`, `vector3d_ext.cpp`, `xrMiscMath.cpp`, `fast_lc16.cpp`).

## Transitional Forwarders (until M2.2 #24)
- `src/xrCore/{math_constants.h,_bitwise.h,_random.h,_vector*.h,_matrix*.h,`
  `_quaternion.h,_plane*.h,_obb.h,_fbox*.h,_rect.h,_color.h}` and
  `src/xrCommon/math_funcs_inline.h` are 1-line `#include "math/..."` forwarders.
- `xrCore/_std_extensions.h` keeps only string helpers and includes
  `math/math_funcs_inline.h`.
- `xrCore` exposes `PUBLIC "${XRAY_SOURCE_DIR}/src"` (marked
  `TODO(M2.2 #24)`) so consumers keep building until `core`/`vfs` split.

## Invariants & Ownership
- Header-only types are trivially copyable PODs; no allocation, no threads.
- Assertions use `XR_MATH_ASSERT(e)` (`math_types.h`), not `VERIFY`/`xrDebug`
  and not bare `assert`. With `DEBUG` defined it expands to `<cassert>`
  `assert(e)`; otherwise to `do { (void)sizeof(e); } while (0)` (`e` is not
  evaluated). Gating on `DEBUG`, not `NDEBUG`, gives the same on/off matrix as
  `VERIFY`: active in Debug and Mixed (`cmake/XRay.Build.cmake` defines `DEBUG`
  for both), compiled out in Release/ReleaseMasterGold.
- `vector.h` (xrCore) includes these headers inside `#pragma pack(1)`; all
  types contain only `float`/`double`/`int` members, so layout is unchanged.
- Build hygiene: `cxx_std_20` (`PUBLIC`), `-Wall -Wextra -Werror` (`PRIVATE`).

## Verification
- Build: `xr-dev build linux-headless-debug --jobs 2 --errors-only`
- Graph: `xr-dev graph math` → `cmake_links: (none)`, `forbidden_includes_total: 0`,
  `has_root_src_include: false`.
- Unit tests: none yet (`ctest -R math` planned).
- Live oracle: not applicable.
