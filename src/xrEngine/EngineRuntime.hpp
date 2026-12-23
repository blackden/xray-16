#pragma once

// L3 `engine`: access to the running engine (M3.7 #39).
//
// CApplication owns the EngineContext and the L3 engine objects (CEngine, CRenderDevice,
// CConsole, CInput) and binds the context here for its whole lifetime. Engine code that is
// not handed the context explicitly (scheduled objects, renderables, level objects created by
// the game's factory) reaches it through these accessors instead of the removed globals.
//
// GetEngine() / GetDevice() require a bound runtime. The pointer accessors return nullptr
// while the object does not exist; Runtime() returns an empty context when unbound, so
// service reads (`Runtime().render`) see nullptr outside the engine's lifetime.

#include "EngineContext.hpp"

namespace xray::engine
{
// CApplication only: bind on construction, unbind (nullptr) after shutdown.
void BindRuntime(EngineContext* context) noexcept;

[[nodiscard]] EngineContext* TryRuntime() noexcept;
[[nodiscard]] EngineContext& Runtime() noexcept;

[[nodiscard]] CEngine& GetEngine() noexcept;
[[nodiscard]] CRenderDevice& GetDevice() noexcept;
[[nodiscard]] CConsole* GetConsole() noexcept;
[[nodiscard]] CInput* GetInput() noexcept;
[[nodiscard]] IGame_Level* GetGameLevel() noexcept;

// Level load/unload (IGame_Level, IGame_Persistent): updates the context and its L4 mirror.
void SetGameLevel(IGame_Level* level) noexcept;
} // namespace xray::engine
