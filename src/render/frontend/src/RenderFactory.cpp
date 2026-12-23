#include "Include/xrRender/RenderFactory.h"

#include <atomic>

// The selected renderer's factory for FactoryPtr<I*> (M3.4 #36). Written by L3 on the main
// thread when a renderer is selected / released; read wherever a FactoryPtr is created.
namespace xray::render
{
namespace
{
std::atomic<IRenderFactory*> s_active_factory{nullptr};
} // namespace

IRenderFactory* ActiveRenderFactory() noexcept
{
    return s_active_factory.load(std::memory_order_acquire);
}

void SetActiveRenderFactory(IRenderFactory* factory) noexcept
{
    s_active_factory.store(factory, std::memory_order_release);
}
} // namespace xray::render
