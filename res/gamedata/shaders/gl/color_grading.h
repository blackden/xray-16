#ifndef COLOR_GRADING_H_INCLUDED
#define COLOR_GRADING_H_INCLUDED

// Viewport gamma / brightness / contrast / colour balance (#214), applied to the scene in
// combine_2 instead of the OS gamma ramp. Uniforms are packed on the CPU by
// xray::render::MakeColorGradingUniforms() (src/render/include/render/ColorGrading.hpp):
//   color_grading.x = 1 / gamma
//   color_grading.y = contrast scale  (contrast / 2 + 0.5)
//   color_grading.z = offset          ((brightness - contrast) / 4)
//   color_grading.w = 1 when enabled, 0 for the default settings
//   color_balance.rgb = per-channel balance multiplier
// The default settings skip the math entirely: an exact identity pass.
uniform float4 color_grading;
uniform float4 color_balance;

float3 apply_color_grading(float3 color)
{
    if (color_grading.w < 0.5)
        return color;
    float3 graded = pow(saturate(color), float3(color_grading.x, color_grading.x, color_grading.x));
    graded = graded * color_grading.y + color_grading.z;
    return saturate(graded * color_balance.rgb);
}

float4 apply_color_grading(float4 color)
{
    return float4(apply_color_grading(color.rgb), color.a);
}

#endif // COLOR_GRADING_H_INCLUDED
