#include "stdafx.h"

#include <imgui_internal.h>

void CRenderDevice::InitializeImGui()
{
    if (m_imgui_context)
        return;

    ZoneScoped;

    IMGUI_CHECKVERSION();

    ImGui::SetAllocatorFunctions([](size_t size, void* /*user_data*/) { return xr_malloc(size); },
                                 [](void* ptr, void* /*user_data*/) { xr_free(ptr); });
    m_imgui_context = ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();

    io.ConfigFlags |=
        ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad | ImGuiConfigFlags_DockingEnable;

    io.ConfigNavMoveSetMousePos = true;

    string_path fName;
    FS.update_path(fName, "$app_data_root$", io.IniFilename);
    convert_path_separators(fName);
    io.IniFilename = xr_strdup(fName);

    FS.update_path(fName, "$logs$", io.LogFilename);
    io.LogFilename = xr_strdup(fName);

    io.BackendPlatformName = "OpenXRay";

    io.ConfigDebugIsDebuggerPresent = xrDebug::DebuggerIsPresent();
#ifdef DEBUG
    io.ConfigErrorRecoveryEnableAssert = true;
    io.ConfigErrorRecoveryEnableTooltip = true;
    io.ConfigDebugHighlightIdConflicts = true;
#else
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = false;
    io.ConfigDebugHighlightIdConflicts = false;
#endif

    // Register platform interface (will be coupled with a renderer interface)
    ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();

    // Clipboard functionality
    platform_io.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) { SDL_SetClipboardText(text); };

    platform_io.Platform_GetClipboardTextFn = [](ImGuiContext* ctx) -> const char*
    {
        ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO(ctx);
        auto clipboard_text_data = static_cast<char*>(platform_io.Platform_ClipboardUserData);

        if (clipboard_text_data)
            SDL_free(clipboard_text_data);

        clipboard_text_data = SDL_GetClipboardText(); // SDL3: "" on failure, caller frees
        platform_io.Platform_ClipboardUserData = clipboard_text_data;

        return clipboard_text_data;
    };

    platform_io.Platform_SetImeDataFn = [](ImGuiContext* ctx, ImGuiViewport* viewport, ImGuiPlatformImeData* data)
    {
        if (data->WantVisible)
        {
            const SDL_Rect r{
                .x = (int)(data->InputPos.x - viewport->Pos.x),
                .y = (int)(data->InputPos.y - viewport->Pos.y + data->InputLineHeight),
                .w = 1,
                .h = (int)data->InputLineHeight,
            };
            auto window = static_cast<SDL_Window*>(viewport->PlatformHandle);
            // Non-viewport builds leave PlatformHandle empty: text input goes to the focused window.
            SDL_SetTextInputArea(window ? window : SDL_GetKeyboardFocus(), &r, 0);
        }
    };

#ifdef IMGUI_ENABLE_VIEWPORTS
    platform_io.Platform_CreateWindow = [](ImGuiViewport* viewport)
    {
        u32 render_flags{};
        GEnv.Render->ObtainRequiredWindowFlags(render_flags);

        SDL_WindowFlags sdl_flags = render_flags;
        // sdl_flags |= SDL_GetWindowFlags(bd->Window) & SDL_WINDOW_HIGH_PIXEL_DENSITY; // XXX: high DPI
        sdl_flags |= SDL_WINDOW_HIDDEN;
        sdl_flags |= (viewport->Flags & ImGuiViewportFlags_NoDecoration) ? SDL_WINDOW_BORDERLESS : 0;
        sdl_flags |= (viewport->Flags & ImGuiViewportFlags_NoDecoration) ? 0 : SDL_WINDOW_RESIZABLE;
        // See SDL hack in ImGui_ImplSDL3_ShowWindow().
        sdl_flags |= (viewport->Flags & ImGuiViewportFlags_NoTaskBarIcon) ? SDL_WINDOW_SKIP_TASKBAR : 0;
        sdl_flags |= (viewport->Flags & ImGuiViewportFlags_TopMost) ? SDL_WINDOW_ALWAYS_ON_TOP : 0;

        const auto vd = IM_NEW(ImGuiViewportData){viewport->Pos, viewport->Size, sdl_flags};
        viewport->PlatformUserData = vd;

        viewport->PlatformHandle = vd->Window;
        viewport->PlatformHandleRaw = nullptr;

#if defined(XR_PLATFORM_APPLE)
        viewport->PlatformHandleRaw =
            SDL_GetPointerProperty(SDL_GetWindowProperties(vd->Window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
#endif

        if (viewport->ParentViewportId)
        {
            const auto parentViewport = ImGui::FindViewportByID(viewport->ParentViewportId);
            SDL_SetWindowParent(vd->Window, (SDL_Window*)parentViewport->PlatformHandle);
        }
    };

    platform_io.Platform_DestroyWindow = [](ImGuiViewport* viewport)
    {
        if (const auto vd = static_cast<ImGuiViewportData*>(viewport->PlatformUserData))
        {
            IM_DELETE(vd);
        }
        viewport->PlatformUserData = nullptr;
        viewport->PlatformHandle = nullptr;
        viewport->PlatformHandleRaw = nullptr;
    };

    platform_io.Platform_ShowWindow = [](ImGuiViewport* viewport)
    {
        const auto vd = static_cast<ImGuiViewportData*>(viewport->PlatformUserData);
        SDL_ShowWindow(vd->Window);
    };

    platform_io.Platform_SetWindowPos = [](ImGuiViewport* viewport, ImVec2 pos)
    {
        const auto vd = static_cast<ImGuiViewportData*>(viewport->PlatformUserData);
        SDL_SetWindowPosition(vd->Window, (int)pos.x, (int)pos.y);
    };

    platform_io.Platform_GetWindowPos = [](ImGuiViewport* viewport)
    {
        const auto vd = static_cast<ImGuiViewportData*>(viewport->PlatformUserData);
        int x = 0, y = 0;
        SDL_GetWindowPosition(vd->Window, &x, &y);
        return ImVec2{(float)x, (float)y};
    };

    platform_io.Platform_SetWindowSize = [](ImGuiViewport* viewport, ImVec2 size)
    {
        const auto vd = static_cast<ImGuiViewportData*>(viewport->PlatformUserData);
        SDL_SetWindowSize(vd->Window, (int)size.x, (int)size.y);
    };

    platform_io.Platform_GetWindowSize = [](ImGuiViewport* viewport)
    {
        const auto vd = static_cast<ImGuiViewportData*>(viewport->PlatformUserData);
        int w = 0, h = 0;
        SDL_GetWindowSize(vd->Window, &w, &h);
        return ImVec2{(float)w, (float)h};
    };

    platform_io.Platform_SetWindowFocus = [](ImGuiViewport* viewport)
    {
        const auto vd = static_cast<ImGuiViewportData*>(viewport->PlatformUserData);
        SDL_RaiseWindow(vd->Window);
    };

    platform_io.Platform_GetWindowFocus = [](ImGuiViewport* viewport)
    {
        const auto vd = static_cast<ImGuiViewportData*>(viewport->PlatformUserData);
        return (SDL_GetWindowFlags(vd->Window) & SDL_WINDOW_INPUT_FOCUS) != 0;
    };

    platform_io.Platform_GetWindowMinimized = [](ImGuiViewport* viewport)
    {
        const auto vd = static_cast<ImGuiViewportData*>(viewport->PlatformUserData);
        return (SDL_GetWindowFlags(vd->Window) & SDL_WINDOW_MINIMIZED) != 0;
    };

    platform_io.Platform_SetWindowTitle = [](ImGuiViewport* viewport, const char* title)
    {
        const auto vd = static_cast<ImGuiViewportData*>(viewport->PlatformUserData);
        SDL_SetWindowTitle(vd->Window, title);
    };

    platform_io.Platform_SetWindowAlpha = [](ImGuiViewport* viewport, float alpha)
    {
        const auto vd = static_cast<ImGuiViewportData*>(viewport->PlatformUserData);
        SDL_SetWindowOpacity(vd->Window, alpha);
    };
#endif // IMGUI_ENABLE_VIEWPORTS

    editor().InitBackend();

    if (io.BackendFlags & ImGuiBackendFlags_PlatformHasViewports)
        io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
}

void CRenderDevice::DestroyImGui()
{
    if (!m_imgui_context)
        return;

    ZoneScoped;

    m_imgui_render->OnDeviceDestroy();
    GEnv.RenderFactory->DestroyImGuiRender(m_imgui_render);
    m_imgui_render = nullptr;

#ifdef IMGUI_ENABLE_VIEWPORTS
    ImGui::DestroyPlatformWindows();
#endif

    ImGuiIO& io = ImGui::GetIO();
    xr_free(io.IniFilename);
    xr_free(io.LogFilename);

    ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO(m_imgui_context);

    if (platform_io.Platform_ClipboardUserData)
    {
        SDL_free(platform_io.Platform_ClipboardUserData);
    }

    ImGui::DestroyContext(m_imgui_context);
    m_imgui_context = nullptr;
}
