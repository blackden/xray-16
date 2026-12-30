# OpenXRay L0–L4 Dormant UB & Platform Assumptions Audit — Wave B Report

**Scope:** Milestone B1 (`xr-dev audit` / `xr-dev check` static ratchets) and Milestone B2 (`L0 + L2 + L3 + L4` static sweep, remediation, and 1-to-1 regression tests)  
**Branch:** `m6/wave-b-dormant-ub-static-sweep` (branched from Wave A merge commit `ff3d7cb43` / PR `#186`, baseline `v1.2.3` `2105914f4`)  
**Layers Audited:** `L0` (`core`, `vfs`, `cdb`, `math`, `materials`), `L1` (`platform`), `L2` (`render`, `audio`, `physics`, `scripting`, `ui_core`, `devtools`), `L3` (`engine`, `xr_3da`), `L4` (`xrServerEntities`, `xrAICore`, `xrGame`)

---

## 1. Executive Summary & Reconciliation Table

Wave B audited every active `std::sort`, `std::stable_sort`, `std::partial_sort`, `std::nth_element`, `std::lower_bound`, and `std::upper_bound` call site under `src/`, alongside non-`std::sort` ordering operators (`operator<`, `std::min_element`, `std::set_difference`), all L0 custom containers, `clang-tidy-19` (`cppcoreguidelines-pro-type-member-init`) and `-Wuninitialized` / `-Wuninitialized-const-reference` findings across `L0–L4`, timing/frame/precache assumptions (`dwPrecacheFrame`, `dwFrame`, `std::fmod`, `dt`), VFS path/encoding normalization, and binary save/archive deserialization.

### 1.1 Count Reconciliation (`v1.2.3` Baseline -> Wave A -> Wave B)

The pre-Wave-A specification (`ORIGINAL_REQUEST.md` and `SPEC.md §5`) cited two baseline counts measured against `v1.2.3`: **`133` `std::sort` sites** (`L0: 7, L2: 52, L3: 12, L4: 62`) and **`191` active sort/search sites** (`131` sort + `60` `lower_bound`/`upper_bound`). The table below reconciles every layer and sub-directory from `v1.2.3` (`HEAD~1`) through Wave A (`ff3d7cb43`) to the Wave B working tree (`m6/wave-b-dormant-ub-static-sweep`).

| Layer | `v1.2.3` (`HEAD~1`) Sort (Raw / Active) | `v1.2.3` (`HEAD~1`) Bound (Raw / Active) | `v1.2.3` Total (Raw / Active) | Wave A (`ff3d7cb43`) Delta | Wave B (`WT`) Delta | Current `WT` Sort (Active + Commented) | Current `WT` Bound (Active + Commented) | Current `WT` Total (Active / Raw) |
|---|---|---|---|---|---|---|---|---|
| **L0** (`core`, `vfs`, `cdb`, `math`, `materials`) | 7 / 7 | 17 / 17 (`15 lb + 2 ub`) | 24 / 24 | 0 | `2 sort -> stable_sort` (`AssociativeVector.hpp`) | `5 sort + 2 stable_sort` = **7** (`+0`) | `15 lb + 2 ub` = **17** (`+0`) | **24 / 24** |
| **L1** (`platform`) | 0 / 0 | 0 / 0 | 0 / 0 | 0 | 0 | **0** | **0** | **0 / 0** |
| **L2** (`render/backend_sdl_gpu`, `shared`, `deferred`, `backend_null`, `shader_compiler`, `audio`, `physics`, `scripting`, `ui_core`, `devtools`) | 52 / 50 (`49 sort + 3 stable_sort`; 2 commented) | 7 / 7 (`5 shared + 2 backend_null` `lb`) | 59 / 57 | `+1 sort` (`r_constants.cpp:157`), `+2 lb` (`SdlGpuConstants.cpp:59,123`) | `+1 sort, +1 lb` (`r__dsgraph_render.cpp:804,812` self-test) | `49 sort + 3 stable_sort` = **52** (`+2` commented) | `10 lb` = **10** (`+0`) | **62 / 64** |
| **L3** (`engine`, `xr_3da`) | 12 / 12 | 4 / 4 (`4 lb`) | 16 / 16 | 0 | 0 | `12 sort` = **12** (`+0`) | `4 lb` = **4** (`+0`) | **16 / 16** |
| **L4** (`xrServerEntities`, `xrAICore`, `xrGame`) | 62 / 61 (`60 sort + 2 stable_sort`; 1 commented) | 34 / 30 (`32 lb + 2 ub`; 4 commented) | 96 / 91 | 0 | 0 | `59 sort + 2 stable_sort` = **61** (`+1` commented) | `28 lb + 2 ub` = **30** (`+4` commented) | **91 / 96** |
| **Total (`src/`)** | **133 / 130** | **62 / 58** | **195 / 191*** | **+3** (`198` raw) | **+2** (`200` raw) | **132** (`+3` commented = **135**) | **61** (`+4` commented = **65**) | **193 / 200** |

\* **Reconciliation to `SPEC.md`'s `191` (`131` sort + `60` bound) and `133` `std::sort` baseline:**
1. **`133` sort (`L0: 7, L2: 52, L3: 12, L4: 62`):** Exact match to `v1.2.3` (`HEAD~1`) raw sort-family matches (`std::sort` + `std::stable_sort`) across `src/`.
2. **`131` active sort (`L0: 7, L2: 50, L3: 12, L4: 62`):** Subtracted the `2` commented-out L2 sites (`AnimationKeyCalculate.h:41` inside `/* ... */` and `ResourceManager_Reset.cpp:88` `// ... DX10 cut`), while retaining L4's raw `62` before subtracting the commented line `moving_objects_dynamic.cpp:180`.
3. **`60` bound (`L0: 17, L2: 5, L3: 4, L4: 34`):** Counted `L2` `backend_sdl_gpu/shared` (`5` `lower_bound` sites) excluding `backend_null` (`2` `lower_bound` sites in `NullVisuals.cpp`), and counted `L4` raw `34` (`32 lower_bound + 2 upper_bound`) before subtracting the `4` block-commented `lower_bound` sites (`Actor_Network.cpp:1369,1391` and `alife_communication_manager.cpp:297,924`).
4. **Post-baseline additions (`+5` sites -> `200` raw / `193` active):** Wave A (`#186`) added `r_constants.cpp:157` (`std::sort`, `R_constant_table::merge`) and `SdlGpuConstants.cpp:59,123` (`std::lower_bound`, replacing linear scan in `smem_container`/`SdlGpuConstants`). Wave B (`B2-L2`) added `r__dsgraph_render.cpp:804,812` (`VerifyL2RenderAudit()` self-test for `bone_map_p` `std::less<>{}`).
5. **Additional non-`std::sort` ordering sites fixed in Wave B:**
   - `L2` `src/ui_core/include/xrUICore/XML/UITextureMaster.h:27` (`sh_pair::operator<` `xr_map` key comparator: SWO violation + raw pointer `<`).
   - `L2` `src/render/backend_null/src/NullVisuals.cpp:1160` (`std::min_element` with unguarded `float blendAmount`).
   - `L3` `src/engine/src/Feel_Vision.cpp:131,143` (`2x std::set_difference` with raw `IGameObject*` `<`).
   - `L4` `src/xrServerEntities/smart_cast_stats.cpp:25` (`CStats::operator<` `xr_set` key with raw `LPCSTR` `<`) and `src/xrGame/moving_objects_dynamic.cpp:163,167,183` (paired `std::set_difference`/`std::inplace_merge`).

---

## 2. Full Per-Layer Sort & Search Site Classification

### 2.1 Layer L0 (`core`, `vfs`, `cdb`, `math`, `materials`) — 24 Active Sites (`5 sort + 2 stable_sort + 15 lower_bound + 2 upper_bound`)

| # | `File:Line` | Algorithm | Predicate / Key | Verdict | Fix Summary |
|---|---|---|---|---|---|
| 1 | `src/core/src/log.cpp:303` | `std::sort` | `a.first != b.first ? a.first > b.first : a.second > b.second` (`file_time_type`, `path`) | SAFE | Strict weak ordering on filesystem timestamp + path. |
| 2 | `src/core/src/xrsharedmem.cpp:41` | `std::lower_bound` | `smem_search` (`dwCRC`, `dwLength`) | SAFE | Bucket sorted via `bucket.insert(saved_place, result)` (4096 CRC buckets from Wave A). |
| 3 | `src/core/include/core/Containers/AssociativeVector.hpp:123` | `std::stable_sort` | `AssociativeVectorComparer` (was `std::sort`) | **BUGGY -> FIXED** | Changed `std::sort` to `std::stable_sort` + reverse-deduplication pass so duplicate keys in range ctor keep the last value instead of leaving duplicates in sorted storage. |
| 4 | `src/core/include/core/Containers/AssociativeVector.hpp:285` | `std::lower_bound` | `AssociativeVectorComparer` | **BUGGY -> FIXED** | Added `NaN` total-order guard in `AssociativeVectorComparer.hpp:21` for `std::less<float/double>` / `std::greater<float/double>`. |
| 5 | `src/core/include/core/Containers/AssociativeVector.hpp:293` | `std::lower_bound` | `AssociativeVectorComparer` (const) | **BUGGY -> FIXED** | Fixed via `AssociativeVectorComparer.hpp:21`. |
| 6 | `src/core/include/core/Containers/AssociativeVector.hpp:301` | `std::upper_bound` | `AssociativeVectorComparer` | **BUGGY -> FIXED** | Fixed via `AssociativeVectorComparer.hpp:21`. |
| 7 | `src/core/include/core/Containers/AssociativeVector.hpp:309` | `std::upper_bound` | `AssociativeVectorComparer` (const) | **BUGGY -> FIXED** | Fixed via `AssociativeVectorComparer.hpp:21`. |
| 8 | `src/core/include/core/Containers/AssociativeVector.hpp:358` | `std::stable_sort` | `AssociativeVectorComparer` (was `std::sort`) | **BUGGY -> FIXED** | Changed `std::sort` to `std::stable_sort` + deduplication pass + empty-range/small-`total` `log2` guard. |
| 9 | `src/cdb/include/cdb/xr_collide_defs.h:200` | `std::sort` | `rq_results::r_sort_pred` (`float range`) | **BUGGY -> FIXED** | Added `std::isnan` total-order guard (`NaN` ordered before finite, `!isnan(b)`). |
| 10 | `src/cdb/src/xrCDB_Collector.cpp:129` | `std::sort` | Lexicographical `(vertex_id0, vertex_id1, face_id)` (`u32 < u32`) | SAFE | Strict weak ordering on unsigned integers. |
| 11 | `src/vfs/src/LocatorAPI.cpp:826` | `std::sort` | `xr_strcmp(x.name, y.name) < 0` | SAFE | Strict weak ordering on directory entry filenames. |
| 12 | `src/vfs/src/LocatorAPI.cpp:1103` | `std::sort` | `xr_string` `a < b` | SAFE | Lexicographical `std::string`/`xr_string` comparison. |
| 13–24 | `src/vfs/src/xr_ini.cpp:327,427,604,807,897,906,951,962,990,1207,1226,1378` (12 sites) | `std::lower_bound` | `sect_pred` / `item_pred` (`xr_strcmp(lhs, val) < 0`) | **BUGGY -> FIXED** | Guarded null `S` / `L` / `Name.c_str()` / `first.c_str()` in `sect_pred`, `item_pred`, `section_exist`, `line_exist`, `r_string`, and `w_string` (`!S` / `!L` previously dereferenced null in `xr_strcmp`). |

### 2.2 Layer L2 (`render`, `audio`, `physics`, `scripting`, `ui_core`, `devtools`) — 62 Active + 2 Commented Sites (+ `std::min_element`, `sh_pair::operator<`)

#### A. `src/render/backend_sdl_gpu/`, `shared/`, & `deferred/` (43 active + 2 commented)

| # | `File:Line` | Algorithm | Predicate / Key | Verdict | Fix Summary |
|---|---|---|---|---|---|
| 1 | `SdlGpuConstants.cpp:51` | `std::sort` | `constant_name_less` (`safe_strcmp < 0`) | SAFE | Null-safe `strcmp` SWO (Wave A). |
| 2 | `SdlGpuConstants.cpp:59` | `std::lower_bound` | `constant_name_less_key` | SAFE | Pre-sorted table invariant enforced (Wave A). |
| 3 | `SdlGpuConstants.cpp:123` | `std::lower_bound` | `constant_name_less_key` | SAFE | Sorted table maintained on insert (Wave A). |
| 4 | `shared/r_constants.cpp:55` | `std::lower_bound` | `safe_strcmp(C->name.c_str(), name) < 0` | SAFE | Sorted invariant enforced in `parse()` / `merge()`. |
| 5 | `shared/r_constants.cpp:102` | `std::sort` | `constant_name_less` (`safe_strcmp < 0`) | SAFE | Strict weak ordering. |
| 6 | `shared/r_constants.cpp:157` | `std::sort` | `constant_name_less` (`safe_strcmp < 0`) | SAFE | Added in Wave A `R_constant_table::merge()`. |
| 7 | `shared/r__dsgraph_render_lods.cpp:96` | `std::sort` | `v1.first < v2.first` (`float` dot product) | **BUGGY -> FIXED** | Added `std::isnan` guard (`NaN` ordered before finite) against degenerate `0/0` `Ldir`. |
| 8 | `shared/DetailManager_CACHE.cpp:219` | `std::sort` | Default `<` on `u32` (`bestIndexes`) | SAFE | Unsigned integer `<`. |
| 9 | `shared/light_gi.cpp:68` | `std::sort` | `A.E > B.E` (`float`) | **BUGGY -> FIXED** | Added `std::isnan` guard (`NaN` ordered after finite). |
| 10 | `shared/r__sector_traversal.cpp:73` | `std::sort` | `d2 > d1` (`float distance_to_sqr`) | **BUGGY -> FIXED** | Added `std::isnan` guard preserving `d2 > d1`. |
| 11 | `shared/PSLibrary.cpp:63` | `std::lower_bound` | `xr_strcmp(a->Name(), b) < 0` | SAFE | Null `Name` guarded. |
| 12 | `shared/PSLibrary.cpp:87` | `std::lower_bound` | `xr_strcmp(a->m_Name, b) < 0` | SAFE | Null `m_Name` guarded. |
| 13–14 | `shared/PSLibrary.cpp:187,188` | `std::sort` | `ped_sort_pred` / `pgd_sort_pred` (`xr_strcmp < 0`) | SAFE | Strict weak ordering. |
| 15–16 | `shared/PSLibrary.cpp:269,270` | `std::sort` | `ped_sort_pred` / `pgd_sort_pred` (`xr_strcmp < 0`) | SAFE | Strict weak ordering. |
| 17 | `shared/LightTrack.cpp:564` | `std::sort` | `L1.energy > L2.energy` (`float`) | **BUGGY -> FIXED** | Added `std::isnan` guard (`NaN` ordered after finite). |
| 18 | `shared/FLOD.cpp:70` | `std::sort` | Default `<` on `float[3]` (`S.x..S.z`) | **BUGGY -> FIXED** | Added `std::isnan`-safe `float` `<` lambda. |
| 19 | `shared/AnimationKeyCalculate.h:41` | `std::sort` | *(commented out `/* ... */`)* | N/A | Commented-out legacy block. |
| 20 | `shared/AnimationKeyCalculate.h:55` | `std::sort` | `ConsistantKey::operator<` (`A.w > B.w` `float`) | **BUGGY -> FIXED** | Added `std::isnan` guard in `ConsistantKey::operator<`. |
| 21 | `shared/AnimationKeyCalculate.h:252` | `std::sort` | `ConsistantKey::operator<` (`A.w > B.w` `float`) | **BUGGY -> FIXED** | Fixed via `ConsistantKey::operator<`. |
| 22 | `deferred/r2_R_lights.cpp:41` | `std::sort` | `l1->X.S.size > l2->X.S.size` (`u32`) | SAFE | Unsigned integer `>`. |
| 23–26 | `shared/r__dsgraph_render.cpp:66,75,104,112` | `std::sort` | `cmp_pass` / `cmp_ssa` (`std::isnan` -> `-1.f` + `SPass::less`) | SAFE | Hardened in `v1.2.3` (`#184`). |
| 27–31 | `shared/r__dsgraph_render.cpp:546,559,567,575,608` | `std::sort` | `cmp_pass` / `cmp_ssa` (self-test) | SAFE | `VerifyDsgraphPassSortStrictWeakOrdering()`. |
| 32–33 | `shared/r__dsgraph_render.cpp:804,812` | `std::sort`, `std::lower_bound` | `std::less<>{}(a.first._get(), b.first._get())` | SAFE | Added in Wave B `VerifyL2RenderAudit()` self-test. |
| 34 | `shared/ResourceManager_Reset.cpp:78` | `std::sort` | `cmp_rt` (`A->_order < B->_order`, `u64`) | SAFE | Unsigned 64-bit `<`. |
| 35 | `shared/ResourceManager_Reset.cpp:88` | `std::sort` | *(commented out `// ... DX10 cut`)* | N/A | Commented-out DX10 line. |
| 36 | `shared/r__dsgraph_build.cpp:866` | `std::sort` | `d1 < d2` (`float distance_to_sqr`) | **BUGGY -> FIXED** | Added `std::isnan` guard (`NaN` ordered after finite). |
| 37–39 | `shared/Light_Package.cpp:43,44,45` | `std::stable_sort` | `pred_light_cmp` (`u32 query_order`, `float range >`) | **BUGGY -> FIXED** | Added `std::isnan` guard on `range` in `pred_light_cmp`. |
| 40 | `shared/HOM.cpp:248` | `std::sort` | `COP.distance_to_sqr(t0.center) < ...` (`float`) | **BUGGY -> FIXED** | Added `std::isnan` guard (`NaN` ordered after finite). |
| 41 | `shared/ResourceManager_Resources.cpp:378` | `std::sort` | `cmp_tl` (`_1.first < _2.first`, `u32`) | SAFE | Unsigned integer `<`. |
| 42 | `shared/SkeletonCustom.cpp:32` | `std::lower_bound` | `xr_strcmp(N.first.c_str(), B) < 0` | **BUGGY -> FIXED** | Added `if (!B || !bone_map_N) return BI_NONE;` null guard. |
| 43 | `shared/SkeletonCustom.cpp:45` | `std::lower_bound` | `N.first._get() < B._get()` (raw ptr `<`) | **BUGGY -> FIXED** | Switched to `std::less<>{}(N.first._get(), B._get())` + null `bone_map_P` guard. |
| 44 | `shared/SkeletonCustom.cpp:256` | `std::sort` | `xr_strcmp(A.first, B.first) < 0` | SAFE | String lexicographical SWO. |
| 45 | `shared/SkeletonCustom.cpp:258` | `std::sort` | `A.first._get() < B.first._get()` (raw ptr `<`) | **BUGGY -> FIXED** | Switched to `std::less<>{}(A.first._get(), B.first._get())`. |
| 46 | `shared/SkeletonCustom.cpp:326` | `std::sort` | Default `<` on `u16` (`faces`) | SAFE | Unsigned integer `<`. |

#### B. `src/render/backend_null/` & `src/render/shader_compiler/` (6 active sort/search + 1 `std::min_element`)

| # | `File:Line` | Algorithm | Predicate / Key | Verdict | Fix Summary |
|---|---|---|---|---|---|
| 47 | `backend_null/src/NullVisuals.cpp:371` | `std::sort` | `xr_strcmp(a.first, b.first) < 0` | SAFE | String lexicographical SWO. |
| 48 | `backend_null/src/NullVisuals.cpp:373` | `std::sort` | `a.first._get() < b.first._get()` (raw ptr `<`) | **BUGGY -> FIXED** | Switched to `std::less<>{}(a.first._get(), b.first._get())`. |
| 49 | `backend_null/src/NullVisuals.cpp:501` | `std::lower_bound` | `xr_strcmp(n.first.c_str(), s) < 0` | SAFE | Null-guarded. |
| 50 | `backend_null/src/NullVisuals.cpp:513` | `std::lower_bound` | `n.first._get() < s._get()` (raw ptr `<`) | **BUGGY -> FIXED** | Switched to `std::less<>{}(n.first._get(), s._get())`. |
| 51 | `shader_compiler/src/ShaderCompiler.cpp:916` | `std::sort` | `std::tie(orig_set, orig_binding, name, id) < ...` | SAFE | Strict weak ordering via `std::tie`. |
| 52 | `shader_compiler/src/VariantTable.cpp:365` | `std::sort` | `std::string` `operator<` | SAFE | Standard string comparison. |
| — | `backend_null/src/NullVisuals.cpp:1160` | `std::min_element` | `blendAmount < blendAmount` (`float`) | **BUGGY -> FIXED** | Added `std::isnan` guard. |

#### C. `src/audio/`, `src/physics/`, `src/scripting/`, `src/ui_core/`, `src/devtools/` (12 active sort/search + `sh_pair::operator<`)

| # | `File:Line` | Algorithm / Op | Predicate / Key | Verdict | Fix Summary |
|---|---|---|---|---|---|
| 53–54 | `audio/src/SoundParams.cpp:182,233` | `std::sort` | `literalCount >`, `pattern.size() >`, `pattern <` | SAFE | Integer + string SWO. |
| — | `physics/` | *(0 sites)* | — | N/A | None present. |
| 55–58 | `scripting/src/script_profiler.cpp:269,297,354,422` | `std::sort` | `duration() >` (`u64`), `count() >` (`u64`), `m_samples >` (`int`) | SAFE | Strict weak ordering on integers. |
| 59 | `ui_core/src/ScrollView/UIScrollView.cpp:190` | `std::sort` | Caller-supplied `m_sort_function` | SAFE (in `ui_core`) | Delegates checked at L4 call sites. |
| 60 | `devtools/src/DevToolsService.cpp:853` | `std::sort` | `std::strcmp(left->tool_name(), right->tool_name()) < 0` | SAFE | C-string SWO. |
| 61–62 | `devtools/tools/archive/src/Archive.cpp:605,606` | `std::sort` | `std::string` `operator<` | SAFE | Standard string comparison. |
| 63–64 | `devtools/tools/xrCompress/xrCompress.cpp:103,105` | `std::sort` | `std::string` `operator<` | SAFE | Standard string comparison. |
| — | `ui_core/include/xrUICore/XML/UITextureMaster.h:27` | `sh_pair::operator<` | `if (tex < o.tex) return true; else return shd < o.shd;` | **BUGGY -> FIXED** | Asymmetric SWO failure (returning `shd < o.shd` when `o.tex < tex`) + raw `str_value* <`. Fixed to `if (tex != o.tex) return std::less<>{}(tex._get(), o.tex._get()); return std::less<>{}(shd._get(), o.shd._get());`. |

### 2.3 Layer L3 (`engine`, `xr_3da`) — 16 Active Sites (`12 sort + 4 lower_bound`) + 2 `std::set_difference` (`0` in `src/xr_3da/`)

| # | `File:Line` | Algorithm | Predicate / Key | Verdict | Fix Summary |
|---|---|---|---|---|---|
| 1 | `src/engine/src/line_edit_control.cpp:103` | `std::sort` | Default `<` on `Base*` | **BUGGY -> FIXED** | Replaced with `std::less<Base*>{}`. |
| 2 | `src/engine/src/Feel_Vision.cpp:113` (+`:131,:143`) | `std::sort` (+2x `std::set_difference`) | Default `<` on `IGameObject*` | **BUGGY -> FIXED** | Replaced with `std::less<IGameObject*>{}` across `std::sort` and both `std::set_difference` calls. |
| 3 | `src/engine/src/xr_object_list.cpp:246` (`#if 0`) | `std::sort` | Default `<` on `IGameObject*` | **BUGGY -> FIXED** | Replaced with `std::less<IGameObject*>{}`. |
| 4 | `src/engine/src/xr_object_list.cpp:256` (`#ifdef DEBUG`) | `std::sort` | Default `<` on `IGameObject*` | **BUGGY -> FIXED** | Replaced with `std::less<IGameObject*>{}`. |
| 5 | `src/engine/src/EventAPI.cpp:67` (`ev_sort` `:51`) | `std::sort` | `E1->GetFull() < E2->GetFull()` (`pcstr`) | **BUGGY -> FIXED** | Compared raw `const char*` pointers; replaced with `xr_strcmp(n1 ? n1 : "", n2 ? n2 : "") < 0`. |
| 6 | `src/engine/src/ObjectAnimator.cpp:83` (`motion_sort_pred`) | `std::sort` | `a->name < b->name` (`shared_str`) | **BUGGY -> FIXED** | `shared_str::operator<` ordered by `str_value*` address; replaced with null-safe `xr_strcmp(sa, sb) < 0`. |
| 7 | `src/engine/src/ObjectAnimator.cpp:110` (`motion_find_pred`) | `std::lower_bound` | `a->name < b` (`shared_str`) | **BUGGY -> FIXED** | Replaced with null-safe `xr_strcmp(sa, b) < 0` matching `motion_sort_pred` + null guard on `(*it)->Name()`. |
| 8–10 | `src/engine/src/Environment_misc.cpp:850,932`, `Environment.cpp:245` | `std::sort` | `CEnvironment::sort_env_etl_pred` (`float exec_time_loaded`) | **BUGGY -> FIXED** | Updated `sort_env_etl_pred` in `Environment.h` to use `float_less_nan_safe`. |
| 11 | `src/engine/src/Environment.cpp:266` | `std::sort` | `CEnvironment::sort_env_pred` (`float exec_time`) | **BUGGY -> FIXED** | Guarded `denom` with `!fis_zero(denom)` in `SetWeatherFX` (preventing `0/0` `NaN`/`inf`) and updated `sort_env_pred` to use `float_less_nan_safe`. |
| 12–13 | `src/engine/src/Environment.cpp:316,329` | `std::lower_bound` | `lb_env_pred` (`x->exec_time < val`) | **BUGGY -> FIXED** | Updated `lb_env_pred` to `CEnvironment::float_less_nan_safe(x->exec_time, val)`. |
| 14 | `src/engine/src/xr_collide_form.cpp:46` | `std::lower_bound` | `E.elem_id < elem` (`u16`) | **BUGGY -> FIXED** | Missing `it != elements.end()` check + `BuildState()` set `I->elem_id = u16(-1)` breaking sorted order. Added `SElement::disabled`, kept `elem_id` sorted, and guarded `it != elements.end() && it->elem_id == elem_id && it->valid()`. |
| 15 | `src/engine/src/profiler.cpp:177` | `std::sort` | `xr_strcmp(first.m_timer_id, second.m_timer_id) < 0` | SAFE | Non-empty checked on insertion; SWO holds. |
| 16 | `src/engine/include/xrEngine/pure.h:110` | `std::sort` | `a.Prio > b.Prio` (`int`) | SAFE | Strict weak ordering without subtraction overflow. |

### 2.4 Layer L4 (`xrServerEntities`, `xrAICore`, `xrGame`) — 91 Active + 5 Commented Sites (`96` Total)

#### A. `src/xrServerEntities/` (5 sort + 3 bound)

| # | `File:Line` | Algorithm | Predicate / Key | Verdict | Fix Summary |
|---|---|---|---|---|---|
| 1–3 | `xrServer_Objects_ALife.cpp:113,125,137` | `std::sort` | `story_name_predicate` / `SortStringsByAlphabetPred` (`xr_strcmp < 0`) | SAFE | Strict weak ordering on strings. |
| 4–6 | `object_factory_inline.h:71,83,116` | `std::lower_bound` | `CObjectItemPredicate` (`CLASS_ID < CLASS_ID`, `u64`) | SAFE | Pre-sorted via `actualize()`. |
| 7 | `object_factory_inline.h:149` | `std::sort` | `CObjectItemPredicate` (`CLASS_ID < CLASS_ID`, `u64`) | SAFE | Unsigned 64-bit `<`. |
| 8 | `smart_cast_stats.cpp:109` (`CStats::operator<` at `:25`) | `std::sort` + `xr_set` | `CStatsPredicate` (`u32 < u32`), `CStats::operator<` (`LPCSTR < LPCSTR`) | **BUGGY -> FIXED** | Replaced raw `m_from < stats.m_from` / `m_to < stats.m_to` pointer `<` in `CStats::operator<` with `std::less<LPCSTR>{}`. |

#### B. `src/xrAICore/` (0 sort + 11 bound)

| # | `File:Line` | Algorithm | Predicate / Key | Verdict | Fix Summary |
|---|---|---|---|---|---|
| 9–10 | `include/xrAICore/Navigation/level_graph_inline.h:659,665` | `std::lower_bound`, `std::upper_bound` | `&vertex::predicate2` / `&vertex::predicate` (`u32 < u32`) | SAFE | `m_nodes` sorted by `xz()`. |
| 11–12 | `Navigation/level_graph.cpp:220,300` | `std::lower_bound` | `CLevelVertex < u32` (`position().xz() < xz`) | SAFE | `m_nodes` sorted by `xz()`. |
| 13 | `include/xrAICore/Components/problem_solver_inline.h:78` | `std::lower_bound` | `evaluators().value_comp()` | **BUGGY -> FIXED** | Added `i == e` guard before `(*i).first` and post-search `i == e || (*i).first != (*I).condition()` guard in Release. |
| 14–16 | `include/xrAICore/Components/problem_solver_inline.h:94,122,369` | `std::lower_bound` | `SOperator < _operator_id_type` (`u32 < u32`) | SAFE | `m_operators` kept sorted via `emplace(I, ...)`. |
| 17 | `include/xrAICore/Components/condition_state_inline.h:41` | `std::lower_bound` | `_world_property::operator<` | **BUGGY -> FIXED** | Previously compared `(condition, value)` instead of `condition` only; changed `add_condition` `lower_bound` to `lhs.condition() < condition.condition()`. |
| 18 | `include/xrAICore/Components/condition_state_inline.h:52` | `std::lower_bound` | `_world_property(condition, 0)` | SAFE | `remove_condition` verifies `(*I).condition() == condition`. |
| 19 | `include/xrAICore/Components/condition_state_inline.h:194` | `std::lower_bound` | `_world_property(condition, 0)` | **BUGGY -> FIXED** | `property()` returned `&*I` without checking `(*I).condition() == condition`; added equality check returning `nullptr` when absent. |

#### C. `src/xrGame/` (57 active sort + 1 commented sort; 16 active bound + 4 commented bound)

| # | `File:Line` | Algorithm | Predicate / Key | Verdict | Fix Summary |
|---|---|---|---|---|---|
| 20 | `space_restriction_holder.cpp:67` | `std::sort` | `pred_str()` (`xr_strcmp < 0`) | SAFE | Strict weak ordering. |
| 21 | `PhraseDialog.cpp:135` | `std::sort` | `PhraseGoodwillPred` (`int > int`) | SAFE | Strict weak ordering. |
| 22–23 | `stalker_animation_manager_debug.cpp:102,130` | `std::sort` | `frame_count` / `blend_count` (`u32`); map key `_get() < _get()` | **BUGGY -> FIXED** | Replaced raw `const str_value* <` in `animation_id_predicate` and `blend_id_predicate` with `std::less<const str_value*>{}`. |
| 24 | `alife_switch_manager.cpp:143` | `std::sort` | `u16 < u16` | SAFE | Unsigned 16-bit `<`. |
| 25–27 | `level_debug.h:47,55,62` | `std::sort` | `sort_id_pred` (`u32 < u32`) | SAFE | Unsigned 32-bit `<`. |
| 28–29 | `GametaskManager.cpp:119,242` | `std::stable_sort` | `task_prio_pred` (`u32 > u32`) | SAFE | Unsigned 32-bit `>`. |
| 30 | `entity_alive.cpp:843` | `std::sort` | `sort_surface_area_predicate` (`float > float`) | **BUGGY -> FIXED** | Added `std::isnan` total-order guard. |
| 31 | `space_restriction_shape.cpp:121` | `std::sort` | `u32 < u32` | SAFE | Unsigned 32-bit `<`. |
| 32–33 | `cover_manager.cpp:225,236` | `std::sort`, `std::lower_bound` | `id_predicate_less` (`_get() < _get()`) | **BUGGY -> FIXED** | Replaced raw `const str_value* <` with `std::less<const str_value*>{}`. |
| 34 | `UIDialogHolder.cpp:274` | `std::sort` | `dlgItem::operator<` (`(int)enabled > (int)itm.enabled`) | SAFE | Integer `>`. |
| 35 | `ai_stalker_alife.cpp:260` | `std::sort` | `CTradeItem::operator<` (`u16 < u16`) | SAFE | Unsigned 16-bit `<`. |
| 36 | `UIGameCustom.cpp:69` | `std::sort` | `s1->IsActual() > s2->IsActual()` (`bool > bool`) | SAFE | Boolean SWO. |
| 37 | `WeaponKnife.cpp:878` | `std::sort` | `shapes_compare_predicate` (`float < float`) | **BUGGY -> FIXED** | Added `std::isnan` total-order guard in `WeaponKnife.h`. |
| 38–41 | `ai/monsters/ai_monster_squad_rest.cpp:74,78,82,86` | `std::sort` | `CPredicateSideSort` (`float > float`) | **BUGGY -> FIXED** | Added `std::isnan` total-order guard. |
| 42 | `ai/monsters/burer/burer_state_attack_tele_inline.h:232` | `std::sort` | `CPhysicsShellHolder* < CPhysicsShellHolder*` | **BUGGY -> FIXED** | Passed `std::less<const CPhysicsShellHolder*>{}`. |
| 43 | `ai/monsters/burer/burer_state_attack_tele_inline.h:409` | `std::sort` | `best_object_predicate2` (`float < float`) | **BUGGY -> FIXED** | Added `std::isnan` total-order guard. |
| 44–45 | `moving_objects_dynamic.cpp:159,177` | `std::sort` | `moving_object* < moving_object*` (+ `set_difference`, `inplace_merge`) | **BUGGY -> FIXED** | Passed `std::less<const moving_object*>{}` consistently. |
| 46 | `moving_objects_dynamic.cpp:180` | `// std::sort` | *(commented out)* | N/A | Commented-out line. |
| 47 | `moving_objects_dynamic.cpp:419` | `std::sort` | `&priority::predicate2` (`float <` + `moving_object* <`) | **BUGGY -> FIXED** | Fixed `priority::predicate` (`std::less`) + `std::isnan` guard in `predicate2`. |
| 48–49 | `moving_objects_dynamic.cpp:445,520` | `std::sort`, `std::lower_bound` | `moving_object* < moving_object*` | **BUGGY -> FIXED** | Passed `std::less<const moving_object*>{}`. |
| 50 | `map_manager.cpp:260` | `std::sort` | `SLocationKey::operator<` (`actual >`, `CMapLocation* <`) | **BUGGY -> FIXED** | Replaced raw pointer `<` in `map_location_defs.h:15` with `std::less<const CMapLocation*>{}`. |
| 51 | `DemoInfo.cpp:113` | `std::sort` | `sort_team_players_by_spots` (`u8 <`, `u32 >`) | SAFE | Integer comparison. |
| 52–53 | `space_restriction_base.cpp:48,50` | `std::sort` | `u32 < u32` / `vertex(v0)->position().xz() < ...` | SAFE | Unsigned 32-bit `<`. |
| 54 | `actor_communication.cpp:295` | `std::sort` | `SDefNewsMsg::operator<` (`u32 > u32`) | SAFE | Unsigned 32-bit `>`. |
| 55–60 | `fs_registrator_script.cpp:136,138,140,142,144,146` | `std::sort` | `nameSorter` (`xr_strcmp < 0`), `sizeSorter`/`modifSorter` (`u32`) | SAFE | Strict weak ordering. |
| 61 | `Inventory.cpp:522` | `std::sort` | `shared_str < shared_str` (raw `str_value* <`) | **BUGGY -> FIXED** | Added deterministic `xr_strcmp(lhs, rhs) < 0` comparator. |
| 62 | `alife_spawn_registry_inline.h:35` | `std::sort` | `u16 < u16` | SAFE | Unsigned 16-bit `<`. |
| 63 | `PhraseDialogManager.cpp:84` | `std::sort` | `dialog_priority` (`int > int`) | SAFE | Signed integer `>`. |
| 64 | `space_restriction.cpp:135` | `std::sort` | `u32 < u32` | SAFE | Unsigned 32-bit `<`. |
| 65–67 | `ai/monsters/ai_monster_squad_attack.cpp:110,156,176` | `std::sort` | `sort_predicate` (`float > float`) | **BUGGY -> FIXED** | Added `std::isnan` total-order guard. |
| 68 | `WeaponBinocularsVision.cpp:273` | `std::sort` | `SBinocVisibleObj* < SBinocVisibleObj*` | **BUGGY -> FIXED** | Sorted pointers by address instead of `*lhs < *rhs` (`flVisObjNotValid`); added dereferencing comparator. |
| 69 | `ai/monsters/poltergeist/poltergeist_telekinesis.cpp:245` | `std::sort` | `best_object_predicate2` (`float < float`) | **BUGGY -> FIXED** | Added `std::isnan` total-order guard. |
| 70 | `space_restriction_composition.cpp:142` | `std::sort` | `u32 < u32` | SAFE | Unsigned 32-bit `<`. |
| 71 | `detail_path_manager_smooth.cpp:321` | `std::sort` | `SDist::operator<` (`float <`, divides by `angular_velocity`) | **BUGGY -> FIXED** | Added `std::isnan` total-order guard in `detail_path_manager.h`. |
| 72 | `agent_enemy_manager.cpp:188` | `std::sort` | `CMemberEnemy::operator<` (`float > float`) | **BUGGY -> FIXED** | Added `std::isnan` total-order guard in `member_enemy_inline.h`. |
| 73–76 | `ui/UIInventoryUtilities.cpp:102`, `UIActorMenuInventory.cpp:441`, `UIActorMenuTrade.cpp:88`, `UIActorMenuDeadBodySearch.cpp:81` | `std::sort` | `GreaterRoomInRuck` (`cNameSect() > cNameSect()`, raw `str_value* >`) | **BUGGY -> FIXED** | Replaced raw `str_value* >` with `xr_strcmp(...) > 0` in `UIInventoryUtilities.cpp`. |
| 77–78 | `Level_load.cpp:250,256` | `std::sort`, `std::lower_bound` | `translation_pair::operator<` (`u32 <`) | SAFE | Sorted immediately prior to lookup. |
| 79 | `ui/UIMainIngameWnd.cpp:643` | `std::sort` | `npc_visibility::operator<` (`float < float`) | **BUGGY -> FIXED** | Added `std::isnan` total-order guard in `UIMainIngameWnd.h`. |
| 80 | `object_handler.cpp:345` | `std::lower_bound` | `_world_property::operator<` | SAFE | Checks `found != properties_end && *found == strap_property`. |
| 81 | `space_restriction_bridge.cpp:74` | `std::lower_bound` | `CFindByXZ_predicate` (`u32 < u32`) | SAFE | `border()` sorted by `xz()` in `process_borders()`. |
| 82–83 | `alife_communication_manager.cpp:297,924` | `std::lower_bound` | *(commented out `/** ... **/`) * | N/A | Dead/commented code. |
| 84–85 | `Actor_Network.cpp:1369,1391` | `std::lower_bound` | *(commented out `/* ... */`)* | N/A | Dead/commented code. |
| 86 | `alife_spawn_registry_spawn.cpp:42` | `std::lower_bound` | `u16 < u16` | SAFE | `objects` sorted by `process_spawns()`. |
| 87–88 | `LevelGraphDebugRender.cpp:611,618` | `std::lower_bound`, `std::upper_bound` | `CLevelGraph::vertex::predicate2` / `predicate` (`u32`) | SAFE | Strict weak ordering. |
| 89 | `object_handler_planner.cpp:558` | `std::lower_bound` | `SOperator < u32` | **BUGGY -> FIXED** | `remove_operators()` and `remove_evaluators()` dereferenced `end()` when `I == end()`; added `I == end()` guards. |
| 90–92 | `action_planner_inline.h:257,274,294` | `std::lower_bound` | `CWorldProperty::operator<` | SAFE | All three guard `J != end() && (*J).condition() == it.first`. |
| 93 | `ai_obstacle.cpp:224` | `std::lower_bound` | `CLevelVertex < u32` | SAFE | `m_nodes` sorted by `xz()`. |
| 94–95 | `ai/stalker/ai_stalker_debug.cpp:171,187` | `std::lower_bound` | `CWorldProperty::operator<` | SAFE | Both guard `J != end() && (*J).condition() == (*I).first`. |
| 96 | `ai/monsters/states/monster_state_attack_on_run_inline.h:219` | `std::lower_bound` | `CLevelVertex < u32` | SAFE | `m_nodes` sorted by `xz()`. |

---

## 3. L0 Custom Containers Audit

| Container / Header | Findings | Remediation & Invariant |
|---|---|---|
| `src/core/include/core/Containers/FixedMap.h` (`xr_fixed_map`) | **(Wave A Finding #1):** `std::is_trivial_v<xr_fixed_map_node<K,T>>` was always `false` due to user-defined dtor/copy, yet `resize()` deallocated old `nodes` without calling `~value_type()`; `add()` left stale `node->second` after `clear()`; `insert()`/`insert_anyway()` used raw pointer `<` and unguarded `float` `<`. | Fixed in Wave A (`#186`): unconditional `cur->~value_type()` across `[nodes, nodes + limit)` in `resize()` and `destroy()`; `add()` resets `node->second = T{}`; `key_less()` uses `std::isnan` total order for floating-point keys and `std::less<K>{}` for pointers. Verified by `core_fixed_map` under ASan/LSan. |
| `src/core/include/core/Containers/AssociativeVector.hpp` & `AssociativeVectorComparer.hpp` | `rend()` returned `iterator` instead of `reverse_iterator`; `key_comp()` / `value_comp()` discarded stateful `TComparer` state; `insert(where, val)` tested `where != end() && (where - begin()) == size()` (impossible) and dereferenced `*(where + 1)` (`end()` OOB!); bulk `insert(first, last)` lacked empty-range / `total > 1` `log2` guard and used `std::sort` without deduplicating colliding keys; range ctor didn't deduplicate; floating-point `std::less`/`std::greater` lacked `NaN` SWO guard. | Fixed in B2-L0: `rend()` returns `reverse_iterator`; `key_comp()`/`value_comp()` return stored `TComparer`; `insert(where, val)` checks `where == end()` and `where == begin()` safely; bulk `insert` and range ctor use `std::stable_sort` + single-pass last-wins deduplication; `AssociativeVectorComparer::operator()` enforces `NaN` total order for `std::less<TKey>`/`std::greater<TKey>`. |
| `src/core/include/core/buffer_vector.h` & `buffer_vector_inline.h` | `insert(where, count, value)` computed `iterator e = where - 1` (one-before-`begin()` pointer UB when `where == begin()`) and copied `value` by reference even when `value` aliased an element in `[where, m_end)`; `insert` / `erase` used copy instead of `std::move`; `erase(where)` lacked bounds `VERIFY`. | Fixed in B2-L0: added `value_copy(value)` before shifting; rewrote backward shift loop using `while (i != where)` (`--i; --j; construct(j, std::move(*i)); destroy(i);`) with zero `where - 1` pointer arithmetic; added `construct(pointer, value_type&&)` and `VERIFY(where >= m_begin && where < m_end)`. |
| `src/core/include/core/FixedVector.h` (`svector`) | `assign(p, c)` rejected `c == 0` (`VERIFY(c > 0)`) and unconditionally called `CopyMemory` on non-trivially-copyable `value_type`; `insert(id, V)` rejected `id == count` (`VERIFY(id < count)`), lacked `count < dim` check, and took `reference V` without self-alias copy; `last()`/`inc()` lacked bounds guards; `insert`/`erase` copied instead of moving. | Fixed in B2-L0: `assign()` accepts `c == 0` and uses `if constexpr (std::is_trivially_copyable_v<value_type>)` for `CopyMemory` vs element-wise assignment; `insert(u32 id, const_reference V)` enforces `id <= count && count < dim`, makes a local `value_type val(V)`, and shifts with `std::move`; `inc()` enforces `VERIFY(count < dim)`. |
| `src/core/include/core/xr_resource.h` (`resptr_core`) | Missing move ctor/move assignment (`resptr_core(self&&)` / `operator=(self&&)`); `p_` uninitialized in `resptr_base` default state; `get_pointer` / `static_pointer_cast` / `dynamic_pointer_cast` called non-existent `.get()` instead of `._get()`; `operator<` / `operator>` used raw pointer comparison instead of `std::less<>{}`. | Fixed in B2-L0: zero-initialized `T* p_{nullptr}`; added noexcept move ctor & self-move-safe move assignment; fixed `._get()` helpers; verified copy `_set` increments `rhs` before `_dec` (self-assign safe). |
| `src/core/include/core/intrusive_ptr.h` | `operator<` and `operator>` compared raw `m_object` pointers across unrelated allocations. | Fixed in B2-L0: converted to `std::less<const object_type*>{}(m_object, rhs.m_object)` and symmetric reverse call for `>`. |
| `src/core/include/core/xrsharedmem.h` & `src/core/src/xrsharedmem.cpp` | Wave A sharded `smem_container` into 4096 CRC buckets (`std::atomic<u32> dwReference`); `operator<`/`operator>` in `xrsharedmem.h` still compared raw `smem_value*` pointers. | Fixed in B2-L0: converted `operator<` / `operator>` to `std::less<const smem_value*>{}`. |
| `src/core/include/core/xrstring.h` | `shared_str::operator<` / `operator>` compared raw `str_value*` pointers (`a._get() < b._get()`). | Fixed in B2-L0: converted to `std::less<const str_value*>{}`. (All L2–L4 string-order sorts calling `shared_str <` were separately updated to `xr_strcmp`.) |
| `src/core/include/core/xrPool.h` (`poolSS`) | Audited `block_create()`, `create()`, `destroy()`, and `clear()`. | **SAFE:** Uses `std::memcpy` for freelist next-pointer punning (`static_assert(sizeof(T) >= sizeof(T*))`) with placement `new` / explicit `~T()`; no UB found. |

---

## 4. Uninitialized Members Audit (`clang-tidy-19` & `-Wuninitialized`)

| Layer | TUs / Scope Scanned | Findings Triaged & Fixed |
|---|---|---|
| **L0** (`core`, `vfs`, `cdb`) | `src/core/`, `src/vfs/`, `src/cdb/` | `BasicPostProcessAnimator` (`PostProcess.hpp`): initialized `m_EffectorParams{}`, `m_Params{}`, `m_factor{}`, `m_dest_factor{}`, `m_bStop{}`, `m_factor_speed{}`, `m_bCyclic{false}`, `m_start_time{}`, `f_length{}`; `CSMotion` (`Motion.hpp`/`Motion.cpp`): initialized `CCustomMotion` (`mtype{mtObject}`, `iFrameStart{0}`, `iFrameEnd{0}`, `fFPS{30.f}`), `COMotion::envs{}`, `CSMotion` fields + `CSMotion(CSMotion*)` copy-ctor member initializer list and null-guarded `src.envs[ch]`; `ISpatial_DB` (`ISpatial.h`): initialized `string64 Name{}`; `xrCore` (`xrCore.cpp`): initialized `ApplicationTitle{}`; `LocatorAPI.h` / `LocatorAPI.cpp`: `hSrcFile = -1` (was `0` = stdin!), `_reader{nullptr}`, `_used{0}`. |
| **L2** (`backend_sdl_gpu/shared` + `deferred`) | **154 TUs** (`clang-tidy-19` `cppcoreguidelines-pro-type-member-init`) -> **31 constructor warnings** (out of 168 total incl. local stack matrices) | Fixed all high-risk pointer/resource/state fields: `CKinematics` (`m_lod`, `bone_instances`, `bones`, `bone_map_N`, `bone_map_P`, `pUserData`, `wm_frame`, `iRoot`, `visimask`, `Update_Callback*` + `if (bones)` guard in `Release()`); `IRender_DetailModel` (`vertices`, `indices`, `number_*`, `m_Flags`, `m_fMin/MaxScale`); `SGeometry::vb_stride{0}`; `CROS_impl` (`dwFrameSmooth{u32(-1)}`, `shadow_gen_frame{u32(-1)}`, `result{}`, `hemi_cube{}`, `hemi_cube_smooth{}`); `CBlender_Compile`; `CPortal` & `CPortalTraverser`; `smapvis`; `CSkeletonX`; `DetailManager::cache_cx/cz`; `texture_spec`; `CRenderTarget`, `render_sun`, `CRender` (`deferred/r2.h`, `gl_rendertarget.h`). |
| **L3** (`engine`) | **79 TUs** (`clang-tidy-19` `cppcoreguidelines-pro-type-member-init`) -> **70 unique warnings** | Fixed all high-risk pointer/resource/state fields: `CConsole::eConsole{}` + `CConsole::Destroy()` / `CEventAPI::Handler_Detach()` handle nulling on `dwRefCount > 0` (prevented refcount underflow); `CCF_Skeleton` (`dwFrame{u32(-1)}`, `dwFrameTL{u32(-1)}`, `vis_mask{}`); `CEnvironment` & `CEnvModifier`; `CStats` (`statsFont{}`, `fpsFont{}`, `xr_delete(fpsFont)` in `~CStats()`); `CTheoraStream`/`CTheoraSurface` (`if (source) FS.r_close(source)`); `CEngine::eQuit{}`; `IGame_Level`; `IGame_Persistent`; `CDemoRecord` & `CDemoPlay`; `line_edit_control` & `edit_actions`; `CEffect_Thunderbolt`, `CLensFlare`, `CGameFont`, `CObjectList`, `CSheduler`, `Feel::Vision`, `CPerlinNoise*`, `CEffectorPP`, `CProfiler`, `pure_relcase`, `lanim_wrapper`. |
| **L4** (`xrAICore`, `xrServerEntities`, `xrGame`) | `-Wuninitialized-const-reference` (`graph_abstract_inline.h`) + `clang-tidy-19` on `patrol_path*`, `alife_storage_manager`, `UIPdaWnd`, `UIActorMenuInitialize`, `Weapon*`, `Actor`, `Level`, plus header destructor audit | Fixed `graph_abstract_inline.h:258,261,284,289,292` (`u32 id{}`, `vertex_id{}`, `vertex_id0{}`, `vertex_id1{}`, `edge_weight{}` passed to `load_data(const T&, ...)`). Initialized uninitialized raw UI/weapon/actor/net pointers and flags in `UIPdaWnd.h`, `UIActorMenu.h`, `UIActorInfo.h`, `UICharacterInfo.h`, `UIColorAnimatorWrapper.h` (`isCyclic{true}`), `ArtefactDetectorUI.h`, `UIFactionWarWnd.h`, `UIMapWnd.h`, `UITaskWnd.h`, `UIGameTutorial.h`, `Weapon.h`, `WeaponMagazined.h`, `WeaponBinocularsVision.h`, `Actor.h` (`m_sndShockEffector{}`, `m_pPhysics_support{}`, `m_holder_id{-1}`, etc.), `Level.h`, `Level_network_Demo.h`, `NET_Queue.h`, `controller.h`, `melee_checker.h`, `monster_morale.h`. |

---

## 5. Timings, Frames, Paths & Binary Serialization Audit

### 5.1 `dwPrecacheFrame` & `dwFrame` Caches

- **`PreCache(2)` & `dwPrecacheFrame`:** Audited all **17 sites in L3** and **16 sites in L4**. All runtime checks use `== 0`, `!= 0`, `> 0`, or `<= 2`. Only 3 legacy sites retain upper bounds `> 2` (`FDemoPlay.cpp` `PreCache(50, false)`, `game_sv_single.cpp` / `Level_network_start_client.cpp` `clamp(g_precache_frames, 1, 60)`), which are explicitly allowlisted in `audit.rs` (`precache-assumption`).
- **`dwFrame` Caches:** Audited `m_BriefInfo_CalcFrame`, `dwXF_Frame`, `dwFP_Frame`, `dwUpdateSounds_Frame`, `m_updatedFrame`, `m_drawn_frame`, `dwFrame_AsCrow` (L4), `CCF_Skeleton::dwFrame`/`dwFrameTL` (L3), and `CROS_impl::dwFrameSmooth`/`shadow_gen_frame` (L2). Fixed uninitialized frame counters (`u32(-1)` in `CCF_Skeleton` and `CROS_impl`; `{0}` in `WeaponMagazined.h`) that could match `Device.dwFrame` on frame 0/1 and skip initialization.

### 5.2 `std::fmod`, `fTimeGlobal`, and `dt` Scaling

| Layer | File:Line | Issue | Remediation / Status |
|---|---|---|---|
| **L2** | `backend_sdl_gpu/SdlGpuDetailManager_VS.cpp:38` | `WrapAngleTwoPi` | **SAFE:** Guards `!std::isfinite`, wraps negative `std::fmod`, clamps `>= PI_MUL_2` / `-0.0f`. |
| **L2** | `deferred/r2_rendertarget_phase_PP.cpp:25` | `while (im_noise_time < 0) im_noise_time += fps_time;` spin loop after long stall/`dt` | **FIXED:** O(1) finite-guarded `std::fmod`. |
| **L2** | `deferred/r2_rendertarget_phase_luminance.cpp:179`, `phase_bloom.cpp:142` | Legacy `0.9f / 0.1f` per-frame EMA smoothing | Preserved intentionally for `STALKER-CoP-golden` tone-mapping parity (advisory). |
| **L3** | `engine/LightAnimLibrary.cpp` & `.h` | `fmodf(T, ...)` negative/boundary `frame == iFrameCount`, `NaN`/`Inf`/`fFPS <= 0`, `--Keys.begin()` in `InterpolateRGB`/`PrevKeyFrame`, `Keys.rend()` deref in `FirstKeyFrame()` | **FIXED:** `double` `std::fmod`, negative-phase wrap, `std::isfinite` & `<= 0` guards, `clamp(frame, 0, iFrameCount - 1)`, `Keys.begin()` fix in `FirstKeyFrame()`. |
| **L3** | `engine/thunderbolt.cpp:303` | Fallthrough after `state = stIdle` called `CalculateRGB(current_time / life_time)` with `> 1.f` or `0/0` | **FIXED:** Early return on `current_time > life_time || life_time <= EPS_S`, clamped `[0, 1]`. |
| **L3** | `engine/CameraManager.cpp:203` | `fHeight_2 / fWidth_2` divided by `0.0f` (`+inf * 0.0f = NaN` when paused) | **FIXED:** Guarded with `!fis_zero(width2)`. |
| **L3** | `engine/Rain.cpp:270` | `clamp(t, 0.001f, 1.0f)` drifted while `Paused()` (`fTimeDelta == 0.0f`) | **FIXED:** Lower bound lowered to `0.0f`. |
| **L4** | `ActorAnimation.cpp:614`, `stalker_animation_pair.cpp:142`, `control_animation.cpp:116` | Unchecked `timeTotal == 0` division in `std::fmod` phase wrap | **FIXED:** Guarded `!fis_zero(timeTotal)` and wrapped negative `pos` into `[0, 1)`. |
| **L4** | `ui/ArtefactDetectorUI.cpp:17` | Single-step `if (P.x < -2*m_step)` drift on large `dt` hitch | **FIXED:** `std::fmod` wrap guarded by `m_step > EPS`. |

### 5.3 VFS Paths, Encoding (`NFC`/`NFD`), and Binary Serialization

- **VFS Paths & `NFC`/`NFD` (`src/vfs/`):** `PathEncoding.cpp` and `PosixPath.cpp` already fold macOS HFS+/APFS Cyrillic NFD sequences to NFC before CP1251 lookup and retry `NFC -> NFD -> raw` on `ENOENT`. Wave B additionally fixed:
  - `LocatorAPI.cpp:1451,1460`: `FSType` bitmask check used bitwise OR (`(fsType | FSType::Virtual) == ...`) instead of `&`, breaking `FSType::Any` lookups; fixed to `&`.
  - `LocatorAPI.cpp` & `LocatorAPI_defs.cpp`: normalized `/` vs `\` via `restore_path_separators()` in `check_for_file`, `file_find_it`, `FS_Path::_set`, `FS_Path::_update`, and `dir_delete`; freed leaked `cur_item->name` / `r_it->name` strings in `dir_delete()`.
  - `LocatorAPI.h:107` & `LocatorAPI.cpp:400`: initialized POSIX `hSrcFile = -1` (previously `0` = stdin, causing `if (hSrcFile)` to treat fd `0` as closed).
- **Binary Serialization, 64-bit `st_size`, & Alignment (`L0` + `L4`):**
  - `LocatorAPI.cpp:2559`: added `CLocatorAPI::archive_file_header::TryParseArchiveHeader()` validating `size >= ELEMENTS_SIZE` and `name_length < sizeof(name)` against unsigned underflow / stack buffer overflow on malformed `.db`/`.xdb` headers.
  - `FS_internal.cpp:18..80,185,269`: widened `FILE_MAPPINGS` key from truncated `*(u32*)&address` to `uintptr_t`, guarded `file_len >= 8` in `FileDecompress`, and changed `CVirtualFileReader::Size` cast from `(int)file_info.st_size` to `static_cast<size_t>(file_info.st_size)`.
  - `stream_reader.cpp:50,141` & `stream_reader_inline.h:20`: guarded `m_current_window_size == 0` in `map()`, checked `MAP_FAILED` / `nullptr` in `unmap()`, and rewrote `CStreamReader::r_stringZ(shared_str&)` to handle NUL terminators across 4 KiB window boundaries and EOF without buffer overrun.
  - `core/src/FS.cpp:251`: fixed `IReader::r_stringZ(char*, size_t)` reading from `Pos > 0` (previously computed `xr_strlen((char*)data)` from offset `0`) and guarding `tgt_sz > 0` / buffer overflow.
  - `xrGame/alife_storage_manager.cpp:234`: closed leaked `IReader* stream` (`FS.r_close(stream)`) when `!gameSaveIsValid`.
  - `xrGame/alife_object_registry.cpp:100,120`: added `R_ASSERT2(tNetPacket.B.count <= NET_PacketSizeLimit, ...)` before `file_stream.r(...)` to prevent 16 KiB `NET_Packet` stack overflow on corrupt saves.
  - `xrGame/saved_game_wrapper.cpp`: raised minimum valid header check from `8` to `3 * sizeof(u32)` (`12` bytes) and replaced raw `xr_malloc`/`xr_free` `source_data` with `xr_vector<u8>` RAII across 4 early-return paths.
  - `xrAICore/.../vertex_manager_hash_fixed_inline.h:18`: replaced `*(u32 const*)&val` strict-aliasing UB with `static_cast<u32>(reinterpret_cast<uintptr_t>(val))`.

---

## 6. `xr-dev audit` / `xr-dev check` Static Ratchet Rules & 1-to-1 Test Inventory

### 6.1 Milestone B1 Static Ratchet Rules (`tools-rs/crates/xr-dev/src/audit.rs` & `check.rs`)

Integrated into `static_gate_findings()` and enforced as fail-closed high-severity blockers by both `xr-dev check` and `xr-dev audit --strict`:

| Rule ID | Severity | Detector Scope & Invariant | Legacy Allowlist |
|---|---|---|---|
| `sort-comparator-swo` | `high` | Scans `std::{sort,stable_sort,partial_sort,nth_element,lower_bound,upper_bound}` in `src/**` (excluding `Externals/`, `null/`, `backend_null/`, `empty/`) for `std::less_equal` / `std::greater_equal`, inline lambdas, local lambdas, bool functions, and functor `operator()` whose ordering `return` uses `<=` or `>=` (exempting early bounds guards). | **0** entries (zero-tolerance across `L0–L4`). |
| `raw-container-memop` | `high` | Tracks scope bindings and flags `CopyMemory`, `ZeroMemory`, `memcpy`, and `memset` applied directly to `&container` / container pointers or `sizeof(container)` for `xr_vector`, `xr_string`, `xr_map`, `xr_set`, `std::vector`, `std::string`, `AssociativeVector`, `xr_fixed_map` (allowing `.data()`, `&v[0]`, and `value_type`). | **0** entries (zero-tolerance across `L0–L4`). |
| `precache-assumption` | `high` | Flags `dwPrecacheFrame` / `dwPrecacheTotal` / `precache_frame` comparisons or assignments `> 2` and `PreCache(N, ...)` / `clamp(..., N)` with literal `N > 2`. | `3` legacy sites (`FDemoPlay.cpp: PreCache(50, false)`, `game_sv_single.cpp` & `Level_network_start_client.cpp`: `clamp(g_precache_frames, 1, 60)`). |

*(Existing static gate rules also active in `xr-dev check`: `tls-lambda-capture`, `split-refcount-dec`, `dock-zero-ref`, and `vfs-overlay-parity`. `empty-switch-case` remains an advisory/explicit-audit rule in `xr-dev audit` covering 93 pre-existing legacy switch stubs.)*

### 6.2 1-to-1 Regression Test Inventory

#### C++ CTest Targets (Wave A + Wave B)

| CTest Target | Layer | File(s) | Bugs / Invariants Covered |
|---|---|---|---|
| `core_fixed_map` | L0 | `tests/core/fixed_map_test.cpp` | `xr_fixed_map::resize()` dtor calls on non-trivial nodes, `clear()` + `add()` reset, `std::less<void*>` pointer ordering, `NaN` key root-preservation. |
| `core_shared_mem` | L0 | `tests/core/shared_mem_test.cpp` | `smem_container` 4096-bucket `std::lower_bound`, `std::atomic<u32>` refcount, `dock()` / `clean()` concurrency. |
| `container_audit_test` | L0 | `tests/core/container_audit_test.cpp` | `AssociativeVector` hinted `insert(where, val)` at `begin()`/`end()`/middle/wrong-hint/duplicate, `rend()`, stateful `key_comp()`/`value_comp()`, bulk `insert(first, last)` deduplication, `NaN` keys; `buffer_vector` `begin()` insert & self-alias/self-assign; `svector` non-trivial `assign`/`insert`/`erase`; `resptr_core` move/self-assign; `intrusive_ptr`/`ref_smem`/`shared_str` `std::less`; `BasicPostProcessAnimator` & `CSMotion` member init; `IReader::r_stringZ` at `Pos > 0`. |
| `vfs_hardening` | L0 | `tests/vfs/vfs_hardening_test.cpp` | `TryParseArchiveHeader` underflow rejection, `CInifile` null-key/section safety, `FSType::Any` bitmask lookup, `/` path normalization, `CStreamReader::r_stringZ` cross-window NUL, `dir_delete` string cleanup under LSan. |
| `l2_audit_test` | L2 | `tests/render/l2_audit_test.cpp` | `light_Package::sort()` `NaN` range SWO, `ConsistantKey::operator<` `NaN` weight SWO, `CKinematics`/`CDetail`/`SGeometry`/`CROS_impl` default-ctor + `Release`/`Unload` member-init safety, `bone_map_p` `std::less<>{}` sort + `lower_bound`. |
| `render_null` | L2 | `tests/render/render_null_test.cpp` | `NullKinematics::LL_BoneID(shared_str)` `std::less<>{}` lookup + `NullKinematicsAnimated::BlendAdd` `NaN` `blendAmount` guard. |
| `sdl_gpu_constants_test` | L2 | `tests/render/sdl_gpu_constants_test.cpp` | `R_constant_table` / `SdlGpuConstants` sorted invariant under `_GLIBCXX_DEBUG`. |
| `ui_core` | L2 | `tests/ui_core/ui_core_test.cpp` | `test_sh_pair_strict_weak_ordering()` (`sh_pair::operator<` irreflexivity, asymmetry, and `xr_map` lookup). |
| `engine_ub_and_timing_test` | L3 | `tests/engine/ub_and_timing_test.cpp` | `CEnvironment::float_less_nan_safe` SWO, `CLAItem` `std::fmod` wrap & `FirstKeyFrame`/`PrevKeyFrame`/`NextKeyFrame` bounds, `CCF_Skeleton::SElement::disabled` sorted `lower_bound`, `CEventAPI::Dump` & `Handler_Detach`, `CConsole` uninit destroy, `CObjectAnimator` `xr_strcmp` sort/search, `CCameraManager::Update` zero-width guard, `CStats` uninit destroy. |
| `ai_l4_regression` | L4 | `tests/oracle/l4_regression_test.cpp` | `CGraphAbstractSerialize::load/save` roundtrip (`-Wuninitialized-const-reference` fix), `CConditionState::property/add_condition/remove_condition` `lower_bound` mismatch fix, `hash_fixed_vertex_manager::to_u32()` `uintptr_t` fix, `NaN`-safe float `std::sort`, `std::less<const int*>` `binary_search`. |

#### Rust Unit Tests (`tools-rs/crates/xr-dev`)

- **`audit::tests` (11 tests):** `sort_comparator_swo_flags_non_strict_and_ignores_early_guards`, `raw_container_memop_flags_direct_container_and_allows_data_or_pod`, `precache_assumption_flags_new_sites_and_respects_allowlist`, plus `empty_switch_case`, `tls_lambda_capture`, `split_refcount_dec`, `dock_zero_ref`, `vfs_overlay_parity` (x3), `bfs_expands_two_hops_bidirectionally`.
- **`check::tests` (9 tests):** `audit_static_gate_blocks_ub_regressions` (verifies `xr-dev check` blocks `sort-comparator-swo`, `raw-container-memop`, and `precache-assumption` regressions), `docs_budget_rules`, `baseline_lifecycle`, `format_helpers`, `pak_allowlist_ceiling_enforced`, `test_link_hygiene_detects_missing_external_libs`, `format_check_with_clang_format_file_in_git_repo`, `default_base_skips_origin_main_equal_to_head`, `fix_format_bulk_guard_paths_and_staged`.

---

## 7. Local Gate Status at Report Generation

- `cargo test --manifest-path tools-rs/Cargo.toml --bin xr-dev audit::tests`: **11/11 passed**
- `cargo test --manifest-path tools-rs/Cargo.toml --bin xr-dev check::tests`: **9/9 passed**
- `xr-dev check`: `audit_checks: ok`, `docs_budget: ok`, `format_check: ok (155 files)`, `metrics: 0/0/0/0`, `regressions: (none)`, `test_link_hygiene: ok` (`atlas_sync: stale` pending `xr-dev atlas --write` on the integration branch).
- `xr-dev graph render` / `ui_core` / `engine` / `xrAICore` / `xrGame`: `forbidden_includes_total: 0`, `has_root_src_include: false`, `singleton_refs: (none)`.
- Full `hal9000` (`linux-stl-debug-asan`, `linux-asan-ubsan`, `linux-release`, `clang-tidy-19`) and `macmini` (`macos-arm64-debug`, Metal validation) verification gates execute in Milestone B3.
