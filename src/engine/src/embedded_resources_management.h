#pragma once

#ifndef IDI_ICON_COP
#define IDI_ICON_COP 111
#define IDI_ICON_CS 112
#define IDI_ICON_SOC 113
#endif

inline SDL_Surface* XRSDL_SurfaceVerticalFlip(SDL_Surface*& source)
{
    ZoneScoped;
    const size_t pitch = source->pitch;
    const size_t height = source->h;

    // Flip the surface in-place without allocation
    u8* pixels = static_cast<u8*>(source->pixels);
    for (size_t row = 0; row < height / 2; ++row)
    {
        u8* top_row = pixels + row * pitch;
        u8* bottom_row = pixels + (height - row - 1) * pitch;

        // Swap the rows without temporary allocation
        for (size_t col = 0; col < pitch; ++col)
        {
            std::swap(top_row[col], bottom_row[col]);
        }
    }

    return source;
}

inline SDL_Surface* ExtractSplashScreen()
{
    ZoneScoped;

    // You need to place logo.bmp beside fsgame.ltx
    return SDL_LoadBMP("logo.bmp");
}

inline void ExtractAndSetWindowIcon(SDL_Window* wnd, int iconIdx)
{
    ZoneScoped;
    SDL_Surface* surface = nullptr;
    switch (iconIdx)
    {
    case IDI_ICON_COP:
        surface = SDL_LoadBMP("icon_cop.bmp");
        break;
    case IDI_ICON_CS:
        surface = SDL_LoadBMP("icon_cs.bmp");
        break;
    case IDI_ICON_SOC:
        surface = SDL_LoadBMP("icon_soc.bmp");
        break;
    }
    if (surface)
    {
        SDL_SetWindowIcon(wnd, surface); // SDL copies the pixels
        SDL_DestroySurface(surface);
    }
}
