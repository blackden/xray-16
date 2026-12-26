[English](README.md) | [Русский](README.ru.md)

# OpenXRay Modular

**Нативный движок для S.T.A.L.K.E.R.: Зов Припяти (`1.6.02`) под macOS Apple Silicon (`arm64`) и Linux — пересобранный в строгий 5-слойный статический модульный монолит.**

[![Release](https://img.shields.io/github/v/release/blackden/xray-16?label=Release)](https://github.com/blackden/xray-16/releases/latest)
![macOS](https://img.shields.io/badge/macOS-Apple%20Silicon%2014%2B-000000?logo=apple)
![Linux](https://img.shields.io/badge/Linux-x86__64-FCC624?logo=linux&logoColor=black)
![SDL3](https://img.shields.io/badge/Platform-SDL3-1A5FB4)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)
[![License](https://img.shields.io/badge/License-GSC%20NC%20%2B%20MIT%20%2B%20PolyForm--NC--1.0.0-lightgrey)](License.txt)
<!-- Двухконтурная лицензия Вариант 4: см. License.txt и NOTICE -->

---

## 1. Архитектура (5-слойный направленный граф зависимостей)

Форк основан на [OpenXRay/xray-16](https://github.com/OpenXRay/xray-16) и очищен примерно от 307 тыс. строк легаси (`Win32`, `DirectX`, `R1`–`R4`, `GameSpy` и внешний мультиплеер, `FreeBSD`, `Android`, `WebGL2`, рантайм-ветки `ТЧ`/`ЧН`). Вместо переплетённых DLL движок собирается в единый статический бинарник (`xr_3da`, 25 библиотек CMake `STATIC`) с зависимостями строго сверху вниз (`L4 -> L3 -> L2 -> L1 -> L0`).

```mermaid
flowchart TD
    L4["L4: game/cop (xrGame, xrServerEntities, xrAICore)"]
    L3["L3: engine (EngineContext, главный цикл, 3-слойный выход)"]
    L2["L2: Независимые сервисы (render/backend_sdl_gpu, audio, physics, scripting, ui_core, devtools)"]
    L1["L1: platform (SDL3, macos / linux / null)"]
    L0["L0: Базовый слой (core, vfs, math, cdb, materials)"]

    L4 --> L3
    L3 --> L2
    L3 --> L1
    L3 --> L0
    L2 --> L1
    L2 --> L0
    L1 --> L0
```

| Архитектурный инвариант | Значение | Детали |
| :--- | :---: | :--- |
| Модули CMake `STATIC` (`BUILD_SHARED_LIBS=OFF`) | `25` | Единый бинарник `xr_3da` без `dlopen` и макросов экспорта `*_API` |
| Циклы зависимостей между модулями | `0` | Строго ацикличный граф на всех 25 целях |
| Запрещённые кросс-слойные и боковые `#include` | `0` | Сервисы L2 (`render`, `audio`, `physics` и др.) не видят друг друга |
| Глобальные синглтоны в L0–L3 (`GEnv` / `Device` / `Engine`) | `0` | `xrAPI.h` и `GEnv` удалены; `L4` общается только через `EngineContext` |
| Легаси-макросы платформ (`Win32` / `DX` / `R1`–`R4`) | `0` | Контролируется автоматически через `xr-dev check` |
| Прямые `#include` от корня `src/` | `0` | Межмодульные вызовы идут строго через публичные заголовки `include/<mod>/` |

Архитектурные решения и контракты модулей:
- ADR: [0001 Five-Layer DAG](docs/adr/0001-five-layer-dag.md), [0002 PAL & SDL3](docs/adr/0002-pal-and-sdl3.md), [0003 Two-Layer Renderer](docs/adr/0003-two-layer-renderer.md), [0004 Static Binary & Ratchet](docs/adr/0004-static-single-binary-and-ratchet.md)
- Спецификации модулей: [docs/modules/README.md](docs/modules/README.md)

---

## 2. Ключевые отличия от upstream OpenXRay

- **Сфокусированная область:** только одиночная кампания **S.T.A.L.K.E.R.: Зов Припяти (`1.6.02`)** под **macOS Apple Silicon** и **Linux**. Изоляция `L0`–`L3` позволяет в будущем подключать другие игры или платформы отдельными модулями `L4`/`L1` без возврата `#ifdef`-хаоса в `game/cop`.
- **Платформа `SDL3` и чистое завершение:** нативное окно, ввод, масштабирование интерфейса под Retina HiDPI (`ui_scale`) и 3-слойный выход с watchdog-контролем (`KERNEL:QUIT`, без зависших процессов).
- **Нативный рендер SDL_GPU (`backend_sdl_gpu`):** Metal на Apple Silicon и Vulkan на Linux с единым корпусом шейдеров `#version 450` (`res/gamedata/shaders/gpu/`), компилируемым через `xrShaderCompiler` в `MSL`/`SPIR-V` за интерфейсом `IRenderBackend`.
- **Звук на OpenAL Soft:** авто-выбор HRTF для наушников (`ALC_DONT_CARE_SOFT` + `snd_hrtf`), пул из 64 каналов (`snd_targets`) и исправленный приоритет 2D-источников.
- **Кириллица на POSIX/APFS и совместимость с оригиналом CoP:** перекодировка имён сохранений и скриншотов `CP1251` <-> `UTF-8`, а также пустые Lua-заглушки главного меню/опций для запуска немодифицированных архивов игры без GameSpy.
- **Исправления под ARM64 `-O3`:** инициализация SIMD-каналов и `SSE2NEON_PRECISE_MINMAX` в `xrCDB` / `ISpatial`, плюс замена strict-aliasing кастов на `std::memcpy` в `Fbox3::Pick2` / `Fbox2::Pick2` для корректного наведения луча на двери, ящики и кнопки в Release-сборке.

---

## 3. Скачать и запустить (macOS Apple Silicon)

1. Скачай **`OpenXRay-1.0.1-macOS-arm64.dmg`** (или `-app.zip`) со страницы [Latest Release](https://github.com/blackden/xray-16/releases/latest).
2. **Подготовь файлы оригинальной игры** (игровые ресурсы в дистрибутив не входят). Помести папку `STALKER-CoP/` с файлом `fsgame.ltx` в одно из мест:
   - `~/Games/STALKER-CoP/`
   - Рядом с `OpenXRay.app`
   - Либо задай переменную `OPENXRAY_FSGAME_LTX=/path/to/STALKER-CoP/fsgame.ltx`
3. Установи `OpenXRay.app`. Бандл подписан локальной ad-hoc подписью без платной нотаризации Apple Developer ID, поэтому при первом запуске может потребоваться снять флаг карантина:
   ```bash
   xattr -dr com.apple.quarantine /Applications/OpenXRay.app
   ```

---

## 4. Сборка из исходников

### macOS Apple Silicon (`arm64`, macOS 14+)
```bash
brew bundle --file=Brewfile
git submodule update --init --recursive
cmake --preset macos-arm64-release
cmake --build --preset macos-arm64-release --parallel 4
ctest --test-dir build/macos-arm64-release --output-on-failure
# Сборка автономного OpenXRay.app:
make package
```

### Linux `x86_64` (Clang + lld + Ninja)
Доступные пресеты в `CMakePresets.json`: `linux-headless-debug`, `linux-asan-ubsan`, `linux-release`.
```bash
cmake --preset linux-release
cmake --build --preset linux-release
ctest --test-dir build/linux-release --output-on-failure
```

Проверка архитектурных границ, форматирования и графа зависимостей выполняется через `xr-dev check` и `xr-dev graph` (подробнее в [TOOLING.md](TOOLING.md)).

---

## 5. Верификация и контроль качества

- **Юнит-тесты и санитайзеры:** `25/25` CTest пройдены на Linux (`Debug`, `ASan+UBSan`, `Release -O3`) и macOS Apple Silicon (`Release -O3`): Core, VFS UTF-8, `Fbox` `-O3`, CDB SIMD, Platform, Audio, Render, Scripting, Physics, UI, DevTools и Engine.
- **Приёмка на macOS (Apple M1 `Release -O3`):** 5 эталонных сцен с `0` ошибок движка/Lua/OpenGL, 30 циклов `save/load` (`0` утечек и ассертов), 10/10 чистых выходов и живая игра на ванильном «Зове Припяти».
- **Автоматический храповик:** `xr-dev check` гарантирует `0` запрещённых инклудов, `0` синглтонов в L0–L3, `0` легаси-макросов и `0` прямых root-`src/` инклудов.

---

## 6. Дорожная карта (`v2.0`) и история изменений

- **Следующая веха (`M5`):** нативный рендер **`backend/sdl_gpu`** (**Metal** на macOS, **Vulkan** на Linux) поверх изолированного контракта `L2 render` с отказом от старых OpenGL-шейдеров на Apple Silicon.
- Подробные планы и журнал релизов: [ROADMAP.md](ROADMAP.md) | [CHANGELOG.md](CHANGELOG.md)

---

## 7. Благодарности и лицензия

Некоммерческий фанатский проект с открытым исходным кодом, не связанный с GSC Game World.

- **[GSC Game World](https://www.gsc-game.com/)** — авторы серии S.T.A.L.K.E.R.
- **Loxotron** — публикация исходного кода оригинального X-Ray Engine.
- **[Команда и контрибьюторы OpenXRay](https://github.com/OpenXRay/xray-16/graphs/contributors)** — многолетняя работа над 64-битной версией, портами под Linux и macOS, OpenGL-рендером и исправлениями в [OpenXRay/xray-16](https://github.com/OpenXRay/xray-16), на базе которой построен этот модульный форк.

Исходный код распространяется по некоммерческой лицензии GSC / OpenXRay — см. [License.txt](License.txt).
