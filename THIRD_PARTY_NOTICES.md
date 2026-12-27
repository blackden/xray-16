# Third-Party Software Notices

This document records the third-party components, embedded sub-components, and build scripts in `blackden/xray-16`, their linking model, SPDX license identifiers, and compliance status under the non-commercial GSC Game World base EULA.

## 1. Bundled Dependencies (`Externals/`, `sdk/`, and in-tree headers)

| Component | Path | Linking | License (SPDX) | Source / Chosen Option |
|---|---|---|---|---|
| **LuaJIT 2.1.0-beta3** | `Externals/LuaJIT` | Static | `MIT` | Copyright © 2005–2021 Mike Pall (`Externals/LuaJIT/COPYRIGHT`). `Externals/LuaJIT-proj/CMakeLists.txt` carries LuaDist MIT notice (© 2007–2013 LuaDist). |
| **Lua 5.1/5.2 & dlmalloc (in LuaJIT)** | `Externals/LuaJIT/COPYRIGHT` | Static | `MIT` / Public Domain | Embedded notices: Lua.org, PUC-Rio (© 1994–2012) and Doug Lea (`dlmalloc`) |
| **luabind** | `Externals/luabind` | Static | `MIT` | Copyright © 2003 Daniel Wallin & Arvid Norberg (`Externals/luabind/LICENSE`) |
| **Dear ImGui** | `Externals/imgui` | Static | `MIT` | Copyright © 2014–2026 Omar Cornut (`Externals/imgui/LICENSE.txt`) |
| **stb headers (in ImGui)** | `Externals/imgui/imstb_*.h` | Static | `Unlicense` / Public Domain | Sean Barrett / RAD Game Tools (`imstb_rectpack.h`, `imstb_textedit.h`, `imstb_truetype.h`) |
| **GLI 0.8.3** | `Externals/gli` | Header-only | `MIT` | Dual-licensed (`Happy Bunny` OR `MIT`); **MIT** option selected (`Externals/gli/manual.md`) |
| **sse2neon** | `Externals/sse2neon` | Header-only | `MIT` | Copyright © 2015–2026 SSE2NEON Contributors (`Externals/sse2neon/LICENSE`) |
| **RenderDoc App API** | `Externals/renderdoc` | Header-only | `MIT` | Copyright © 2019–2023 Baldur Karlsson (`Externals/renderdoc/renderdoc_app.h`) |
| **xrLuaFix** | `Externals/xrLuaFix` | Static | `BSD-3-Clause` | Copyright © 2012 rvp, 2023 OpenXRay (`Externals/xrLuaFix/Licence.txt`) |
| **LuaFileSystem (lfs)** | `Externals/xrLuaFix/lfs` | Static | `MIT` | Copyright © 2003–2010 Kepler Project, 2010–2022 Authors (`Externals/xrLuaFix/lfs/LICENSE`) |
| **lua-pack** | `Externals/xrLuaFix/lua-pack` | Static | `MIT` | Copyright © 2015 Mashape, Inc. (`Externals/xrLuaFix/lua-pack/LICENSE`) |
| **lua-marshal** | `Externals/xrLuaFix/lua-marshal` | Static | `MIT` | Copyright © 2010 Richard Hundt (`Externals/xrLuaFix/lua-marshal/lmarshal.c:1-28`) |
| **Tracy Profiler** | `Externals/tracy` | Static (optional) | `BSD-3-Clause` | Copyright © 2017–2023 Bartosz Taudul (`Externals/tracy/LICENSE`) |
| **Open Dynamics Engine (ODE)** | `Externals/ode` | Static | `BSD-3-Clause` | Dual-licensed (`LGPL-2.1` OR `BSD-3-Clause`); **BSD-3-Clause** option selected (`Externals/ode/include/ode/ode.h`). Standard text supplied in `LICENSES/BSD-3-Clause.txt`. |
| **OPCODE 1.3** | `Externals/OPCODE` | Static | `LicenseRef-OPCODE-1.3` | Copyright © 2001 Pierre Terdiman (`Externals/OPCODE/Opcode.h`; see `LICENSES/LicenseRef-OPCODE-1.3.txt`). |
| **lzokay** | `Externals/lzokay` | Static (`xrCore`, `xrDevToolsArchive`) | `MIT` | Copyright © 2018 Jack Andersen (`Externals/lzokay/LICENSE`). Replaces GPL `liblzo2` for LZO1X archive and savegame compression. |
| **glad 2.0.6** | `sdk/include/glad/` | Unlinked SDK header | `CC0-1.0 AND Apache-2.0` | Generated header declares `(WTFPL OR CC0-1.0) AND Apache-2.0`; **CC0-1.0 AND Apache-2.0** option selected (`sdk/include/glad/gl.h:4`). Retained on disk; no longer compiled after `backend_opengl` retirement (`#123`). |
| **KHR/khrplatform.h** | `sdk/include/KHR/` | Unlinked SDK header | `MIT` | Copyright © 2008–2018 The Khronos Group Inc. (`sdk/include/KHR/khrplatform.h:4-25`). No longer compiled after `backend_opengl` retirement (`#123`). |
| **DirectXMesh / FlexibleVertexFormat** | `sdk/include/DirectXMesh/` | Header-only (`xrRender_SDLGPU`) | `MIT` | Copyright © Microsoft Corporation (`sdk/include/DirectXMesh/FlexibleVertexFormat.h:6-7`). |
| **TinyXML** | `src/vfs/include/vfs/XML/`, `src/vfs/src/XML/` | Static (`xrVfs`) | `Zlib` | Copyright © 2000–2006 Lee Thomason (`src/vfs/include/vfs/XML/tinyxml.h:1-23`). |
| **PPMd** | `src/core/src/Compression/Model.cpp`, `PPMd.h` | Static (`xrCore`) | Public Domain | Dmitry Shkarin (1997, 1999–2001). |
| **FastDelegate** | `src/core/include/core/fastdelegate.h` | Header-only (`xrCore`) | Public Domain / Author permissive | Don Clugston (2004); no explicit SPDX tag in source header. |
| **Filtered Image Rescaling** | `src/render/backend_sdl_gpu/shared/xrImage_Resampler.cpp` | Static (`xrRender_SDLGPU`) | Upstream sample | Dale Schumacher (`xrImage_Resampler.cpp:4`). |
| **PT Sans Narrow Regular** (`openxray_sans.ttf`) | `res/gamedata/fonts/openxray_sans.ttf` | Bundled asset | `OFL-1.1` | Copyright © 2010 ParaType Ltd. (unmodified; Reserved Font Names "PT Sans", "PT Serif", and "ParaType"; `LICENSES/OFL-1.1.txt`). |
| **PT Sans Narrow Bold** (`openxray_sans_medium.ttf`) | `res/gamedata/fonts/openxray_sans_medium.ttf` | Bundled asset | `OFL-1.1` | Copyright © 2010 ParaType Ltd. (unmodified; Reserved Font Names "PT Sans", "PT Serif", and "ParaType"; `LICENSES/OFL-1.1.txt`). |
| **OpenXRay Zone Display Bold** (`openxray_display_bold.ttf`) | `res/gamedata/fonts/openxray_display_bold.ttf` | Bundled asset | `OFL-1.1` | Derived from Oswald Bold (Copyright © 2016 The Oswald Project Authors); deterministic weathered edge contour derivative by Ragnar (blackden), renamed per `OFL-1.1` (`LICENSES/OFL-1.1.txt`). |
| **JetBrains Mono Regular** (`openxray_mono.ttf`) | `res/gamedata/fonts/openxray_mono.ttf` | Bundled asset | `OFL-1.1` | Copyright © 2020 The JetBrains Mono Project Authors; static `wght=400` instance (`LICENSES/OFL-1.1.txt`). |

## 2. System, `FetchContent` & Build-Script Dependencies

| Component | Source Manifest | Linking | License (SPDX) | Compliance Status |
|---|---|---|---|---|
| **SDL3 (>= 3.2)** | `cmake/XRay.SDL3.cmake`, `Brewfile` | Dynamic / Static | `Zlib` | Compliant; retain Zlib notice (`LICENSES/Zlib.txt`) |
| **OpenAL Soft** | `cmake/XRay.Compiler.GNULike.cmake`, `Brewfile` | Dynamic (`.dylib`/`.so`) | `LGPL-2.1-or-later` | Compliant when dynamically linked and `LICENSES/LGPL-2.1-or-later.txt` + source offer ship inside release bundles (see `LGPL-2.1 §6` interoperability clarification in `License.txt`) |
| **libogg** | `cmake/FindOgg.cmake`, `Brewfile` | Dynamic | `BSD-3-Clause` | Compliant; retain notice in binary bundles (`FindOgg.cmake` derived from FreeOrion) |
| **libvorbis** | `cmake/FindVorbis.cmake`, `Brewfile` | Dynamic | `BSD-3-Clause` | Compliant; retain notice in binary bundles (`FindVorbis.cmake` derived from FreeOrion) |
| **libtheora** | `cmake/FindTheora.cmake`, `Brewfile` | Dynamic | `BSD-3-Clause` | Compliant; retain notice in binary bundles |
| **libjpeg-turbo** | `cmake/XRay.Compiler.GNULike.cmake`, `Brewfile` | Dynamic | `BSD-3-Clause AND IJG AND Zlib` | Compliant; retain IJG / BSD notices in binary bundles |
| **mimalloc** | `cmake/XRay.Compiler.GNULike.cmake` | Dynamic / Static | `MIT` | Compliant; retain MIT notice |
| **glslang** | `cmake/XRay.ShaderCompiler.cmake` | Static | `Apache-2.0 AND BSD-3-Clause AND MIT` | Compliant; preserve notices and license text |
| **SPIRV-Cross** | `cmake/XRay.ShaderCompiler.cmake` | Static | `Apache-2.0` | Compliant; preserve notices and Apache-2.0 text |

## 3. Rust Developer Tooling (`tools-rs/Cargo.toml` & `Cargo.lock`)

`xr-dev` belongs to **Contour A (`Clean-Room Studio Core`)** — `Copyright © 2026 Ragnar (blackden)`, publicly licensed under `PolyForm-Noncommercial-1.0.0` (commercial use requires a separate paid license from Ragnar) and is not linked into `xr_3da` or shipped to end users. Direct dependencies: `clap`, `serde`, `serde_json`, `toml` (`MIT OR Apache-2.0`). Transitive dependencies locked in `tools-rs/Cargo.lock` (37 external crates, 38 total package entries including `xr-dev`; permissive `MIT` / `Apache-2.0` / `Unlicense` ecosystem): `anstream`, `anstyle`, `anstyle-parse`, `anstyle-query`, `anstyle-wincon`, `clap_builder`, `clap_derive`, `clap_lex`, `colorchoice`, `equivalent`, `hashbrown`, `heck`, `indexmap`, `is_terminal_polyfill`, `itoa`, `memchr`, `once_cell_polyfill`, `proc-macro2`, `quote`, `serde_core`, `serde_derive`, `serde_spanned`, `strsim`, `syn`, `toml_datetime`, `toml_edit`, `toml_write`, `unicode-ident`, `utf8parse`, `windows-link`, `windows-sys`, `winnow`, `zmij` (plus direct deps `clap`, `serde`, `serde_json`, `toml`).

## 4. Completed Remediations (`#127`)

1. Replaced `liblzo2` (`GPL-2.0-or-later`) with vendored MIT `lzokay` (`Externals/lzokay`, target `xrLzokay`) across `xrCore` and `xrDevToolsArchive` (`xr_3da`, `xrUnpack`, `xrCompress`), and removed `cmake/FindLZO.cmake`, `sdk/include/lzo/`, `brew "lzo"`, and `liblzo2-dev`.
2. Updated `scripts/mac/package_app.sh`, `scripts/mac/package_all_in_one.sh`, `cmake/XRay.Packaging.cmake`, and `.github/workflows/release.yml` to ship `License.txt`, `NOTICE`, `THIRD_PARTY_NOTICES.md`, and `LICENSES/` (all 10 texts, including `PolyForm-Noncommercial-1.0.0.txt`, `LGPL-2.1-or-later.txt`, and `OFL-1.1.txt`, replacing `Bitstream-Vera.txt`).
3. Added explicit private-local-use warning in `scripts/mac/package_all_in_one.sh` for optional local bundling of `STALKER-CoP/` assets.
4. Removed unused `OPENSSL_NO_DEPRECATED` from `src/core/CMakeLists.txt` and updated stale `2.0.5` version metadata/comments in `Externals/LuaJIT-proj/CMakeLists.txt`.
