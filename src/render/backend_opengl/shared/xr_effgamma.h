#pragma once

#include "render/ColorGrading.hpp"

//-----------------------------------------------------------------------------------------------------------
// Gamma control: viewport gamma / brightness / contrast / balance (#214). Applied by the combine_2
// post-process pass (`color_grading.h`), not by the OS gamma ramp: the UI and the desktop stay
// untouched, and the default settings are an exact identity pass.
//-----------------------------------------------------------------------------------------------------------
namespace xray::render::RENDER_NAMESPACE
{
class CGammaControl
{
    ColorGrading m_settings{};
    ColorGradingUniforms m_uniforms{};

public:
    void Balance(float _r, float _g, float _b) { m_settings.balance.set(_r, _g, _b, 1.f); }
    void Balance(const Fcolor& C) { Balance(C.r, C.g, C.b); }
    void Gamma(float G) { m_settings.gamma = G; }
    void Brightness(float B) { m_settings.brightness = B; }
    void Contrast(float C) { m_settings.contrast = C; }
    void GetIP(float& G, float& B, float& C, Fcolor& Balance) const
    {
        G = m_settings.gamma;
        B = m_settings.brightness;
        C = m_settings.contrast;
        Balance.set(m_settings.balance);
    }

    [[nodiscard]] const ColorGrading& Settings() const { return m_settings; }
    // Uniforms of the last Update(): new settings take effect on the next frame after Update().
    [[nodiscard]] const ColorGradingUniforms& Uniforms() const { return m_uniforms; }

    void Update() { m_uniforms = MakeColorGradingUniforms(m_settings); }
};
} // namespace xray::render::RENDER_NAMESPACE
