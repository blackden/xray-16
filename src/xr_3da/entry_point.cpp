#include "stdafx.h"

#include "xrEngine/x_ray.h"
#include "xrEngine/GameModule.hpp" // xray_get_game_module() (defined by the game, L4)
#include "Include/xrRender/xrRender.h"
#include "render/RenderBackendNull.hpp"   // `renderer_null` for the headless boot (M3.7 #39)
#include "render/RenderBackendSdlGpu.hpp" // `renderer_sdl_gpu` (M5.A-7 #103)

#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <getopt.h>

#include <span>

// Always request high performance GPU
extern "C"
{
    // https://docs.nvidia.com/gameworks/content/technologies/desktop/optimus.htm
    u32 NvOptimusEnablement = 0x00000001; // NVIDIA Optimus

    // https://gpuopen.com/amdpowerxpressrequesthighperformance/
    u32 AmdPowerXpressRequestHighPerformance = 0x00000001; // PowerXpress or Hybrid Graphics
}

RendererModule* const s_render_modules[] = {
    xray::render::GetOpenGLRendererModule(),
    xray::render::GetSdlGpuRendererModule(),
};

// `-platform null -nogame`: no window, no GL context (`renderer_null` default).
RendererModule* const s_headless_render_modules[] = {
    xray::render::GetNullRendererModule(),
};

// `-platform null -renderer renderer_sdl_gpu`: offscreen SDL_GPU without a window.
RendererModule* const s_headless_sdlgpu_render_modules[] = {
    xray::render::GetSdlGpuRendererModule(),
    xray::render::GetNullRendererModule(),
};

bool HasRendererCliToken(pcstr commandLine, pcstr expectedToken)
{
    if (!commandLine || !expectedToken)
        return false;

    constexpr pcstr flag = "-renderer";
    constexpr size_t flagLen = 9;
    const size_t expectedLen = strlen(expectedToken);
    for (pcstr p = strstr(commandLine, flag); p; p = strstr(p + 1, flag))
    {
        const bool leftOk = (p == commandLine) || (p[-1] == ' ' || p[-1] == '	');
        if (!leftOk || (p[flagLen] != ' ' && p[flagLen] != '	'))
            continue;

        pcstr tokenStart = p + flagLen;
        while (*tokenStart == ' ' || *tokenStart == '	')
            ++tokenStart;
        pcstr tokenEnd = tokenStart;
        while (*tokenEnd && *tokenEnd != ' ' && *tokenEnd != '	')
            ++tokenEnd;

        if (static_cast<size_t>(tokenEnd - tokenStart) == expectedLen &&
            strncmp(tokenStart, expectedToken, expectedLen) == 0)
        {
            return true;
        }
    }
    return false;
}

struct tracy_raii
{
    ~tracy_raii()
    {
#ifdef TRACY_ENABLE
        tracy::GetProfiler().RequestShutdown();
        while (!tracy::GetProfiler().HasShutdownFinished())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
#endif
    }
};

int entry_point(pcstr commandLine)
{
    tracy_raii raii;
    const auto backend = CApplication::SelectPlatform(commandLine);
    if (!backend)
        return EXIT_FAILURE;

    GameModule* game = strstr(commandLine, "-nogame") ? nullptr : xray_get_game_module();
    const bool headless = *backend == xray::platform::Backend::Null;

    const bool headlessSdlGpu = headless && HasRendererCliToken(commandLine, xray::render::RENDERER_SDL_GPU_MODE);
    const std::span<RendererModule* const> renderModules =
        headless ? (headlessSdlGpu ? std::span<RendererModule* const>{s_headless_sdlgpu_render_modules}
                                   : std::span<RendererModule* const>{s_headless_render_modules})
                 : std::span<RendererModule* const>{s_render_modules};
    CApplication app{commandLine, *backend, game, renderModules};

    return app.Run();
}

int main(int argc, char* argv[])
{
    int result = EXIT_FAILURE;

    try
    {
        char* commandLine = nullptr;
        int i;
        if (argc > 1)
        {
            size_t sum = 1;
            for (i = 1; i < argc; ++i)
                sum += strlen(argv[i]) + 1;

            commandLine = (char*)xr_malloc(sum);
            ZeroMemory(commandLine, sum);

            for (i = 1; i < argc; ++i)
            {
                strcat(commandLine, argv[i]);
                strcat(commandLine, " ");
            }

            result = entry_point(commandLine);

            xr_free(commandLine);
        }
        else
            result = entry_point("");
    }
    catch (const std::overflow_error& e)
    {
        _resetstkoflw();
        FATAL_F("stack overflow: %s", e.what());
    }
    catch (const std::runtime_error& e)
    {
        FATAL_F("runtime error: %s", e.what());
    }
    catch (const std::exception& e)
    {
        FATAL_F("exception: %s", e.what());
    }
    catch (...)
    {
        // this executes if f() throws std::string or int or any other unrelated type
    }

    return result;
}
