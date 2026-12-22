#include "stdafx.h"

// #include "xr_effgamma.h"
#include "xrCore/Media/Image.hpp"
#include "xrEngine/xrImage_Resampler.h"

namespace xray::render::RENDER_NAMESPACE
{
using namespace XRay::Media;

#define GAMESAVE_SIZE 128

#define SM_FOR_SEND_WIDTH 640
#define SM_FOR_SEND_HEIGHT 480

namespace
{
// Builds "<name>.jpg" for a caller-supplied screenshot name (e.g. `screenshot golden_01_zaton_day`).
// Only plain basenames are accepted: anything that could escape $screenshots$ is rejected.
bool MakeNamedScreenshotFile(string_path& buf, pcstr name)
{
    if (strchr(name, '/') || strchr(name, '\\') || strstr(name, ".."))
        return false;

    constexpr pcstr extension = ".jpg";
    const size_t nameLen = xr_strlen(name);
    const size_t extLen = xr_strlen(extension);
    const bool hasExtension = nameLen >= extLen && 0 == xr_stricmp(name + nameLen - extLen, extension);
    const size_t totalLen = nameLen + (hasExtension ? 0 : extLen);
    if (totalLen >= sizeof(buf))
        return false;

    xr_strcpy(buf, name);
    if (!hasExtension)
        xr_strcat(buf, extension);
    return true;
}
} // namespace

// XXX: Provide full implementation
void CRender::Screenshot(ScreenshotMode mode /*= SM_NORMAL*/, pcstr name /*= nullptr*/)
{
    switch (mode)
    {
    case SM_NORMAL:
    {
        const u32 w = Device.dwWidth;
        const u32 h = Device.dwHeight;
        const bool named = name && name[0];

        string_path buf;
        if (named)
        {
            if (!MakeNamedScreenshotFile(buf, name))
            {
                Msg("! Invalid screenshot name [%s]: only a plain file name is allowed", name);
                break;
            }
        }
        else
        {
            string64 time;
            xr_sprintf(buf, sizeof(buf), "ss_%s_%s_(%s).jpg", Core.UserName, timestamp(time),
                       g_pGameLevel ? g_pGameLevel->name().c_str() : "mainmenu");
        }

        IWriter* fs = FS.w_open("$screenshots$", buf);
        R_ASSERT(fs);

        xr_vector<u8> pixels;
        pixels.resize(size_t(w) * h * 3);

        // Named (deterministic) captures read the engine back buffer explicitly with tight packing,
        // so the result does not depend on whatever framebuffer / pack state is currently bound.
        GLint prevReadFramebuffer = 0;
        GLint prevPackAlignment = 4;
        if (named)
        {
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFramebuffer);
            glGetIntegerv(GL_PACK_ALIGNMENT, &prevPackAlignment);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, HW.pFB);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
        }

#ifdef XR_PLATFORM_WEB
        xr_vector<u8> rgba;
        rgba.resize(size_t(w) * h * 4);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        for (size_t i = 0, count = size_t(w) * h; i < count; ++i)
        {
            pixels[i * 3 + 0] = rgba[i * 4 + 0];
            pixels[i * 3 + 1] = rgba[i * 4 + 1];
            pixels[i * 3 + 2] = rgba[i * 4 + 2];
        }
#else
        glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
#endif

        if (named)
        {
            glPixelStorei(GL_PACK_ALIGNMENT, prevPackAlignment);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(prevReadFramebuffer));
        }

        Image img{w, h, pixels.data(), ImageDataFormat::RGB8};
        if (!img.SaveJPEG(*fs, 100, true))
            Log("! Failed to make a screenshot.");

        FS.w_close(fs);
        break;
    }

    case SM_FOR_GAMESAVE:
        // XXX: Implement
        break;

    default:
        VERIFY(!"CRender::Screenshot. This screenshot type is not supported for OGL.");
    }
}
} // namespace xray::render::RENDER_NAMESPACE
