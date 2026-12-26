#pragma once

namespace xray::render::RENDER_NAMESPACE
{
#if defined(MASTER_GOLD)
#define PIX_EVENT(Name)                                                                                                \
    do                                                                                                                 \
    {                                                                                                                  \
    } while (false)
#define PIX_EVENT_CTX(C, Name)                                                                                         \
    do                                                                                                                 \
    {                                                                                                                  \
    } while (false)
#else
#if defined(USE_OGL) || defined(USE_SDL_GPU)
#define PIX_EVENT(Name) dxPixEventWrapper pixEvent##Name(#Name)
#define PIX_EVENT_CTX(C, Name) dxPixEventWrapper pixEvent##Name(#Name)

class dxPixEventWrapper
{
public:
    dxPixEventWrapper(const char* name) { HW.BeginPixEvent(name); }
    ~dxPixEventWrapper() { HW.EndPixEvent(); }
};
#else
#error No graphics API selected or enabled!
#endif // USE_OGL || USE_SDL_GPU
#endif // MASTER_GOLD
} // namespace xray::render::RENDER_NAMESPACE
