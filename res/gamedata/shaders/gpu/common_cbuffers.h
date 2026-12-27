#ifndef common_cbuffers_h_included
#define common_cbuffers_h_included

#ifdef XRAY_STAGE_VS
layout(std140, set = 1, binding = 0) uniform XRayGlobalsVS
{
    float4x4 m_WVP;
    float3x4 m_WV;
    float3x4 m_W;
    float3x4 m_V;
    float4x4 m_P;
    float4x4 m_VP;
    float4x4 m_texgen;
    float4x4 m_texgen_J;
    float4x4 mVPTexgen;
    float3x4 m_invW;
    float3x4 m_xform;
    float3x4 m_xform_v;

    float4 L_material;
    float4 hemi_cube_pos_faces;
    float4 hemi_cube_neg_faces;
    float4 dt_params;
    float4 timers;
    float4 fog_plane;
    float4 fog_params;
    float4 fog_color;
    float4 L_ambient;
    float4 L_hemi_color;
    float4 pos_decompression_params;
    float4 pos_decompression_params2;
    float4 parallax;
    float4 Ldynamic_color;
    float4 Ldynamic_pos;
    float4 Ldynamic_dir;
    float4 screen_res;
    float4 consts;
    float4 c_scale;
    float4 c_bias;
    float4 wind;
    float4 wave;
    float4 dir2D;
    float4 tfactor;

    float3 L_sun_color;
    float3 L_sun_dir_w;
    float3 eye_position;
    float3 eye_direction;
    float3 vMinBounds;
    float3 vMaxBounds;
    float2 c_sun;

    float4 FrustumClipPlane[6];
#ifdef XRAY_USE_DETAIL_ARRAY
    float4 array[61 * 4];
#endif
#if defined(SKIN_1) || defined(SKIN_2) || defined(SKIN_3) || defined(SKIN_4)
    float4 sbones_array[256 - 22];
#endif
};
#else
layout(std140, set = 3, binding = 0) uniform XRayGlobalsPS
{
    float4x4 m_WVP;
    float3x4 m_WV;
    float3x4 m_W;
    float3x4 m_V;
    float4x4 m_P;
    float4x4 m_VP;
    float3x4 m_v2w;
    float3x4 m_sunmask;
    float4x4 m_shadow;
    float4x4 m_current;
    float4x4 m_previous;

    float4 L_material;
    float4 hemi_cube_pos_faces;
    float4 hemi_cube_neg_faces;
    float4 dt_params;
    float4 timers;
    float4 fog_plane;
    float4 fog_params;
    float4 fog_color;
    float4 L_ambient;
    float4 L_hemi_color;
    float4 pos_decompression_params;
    float4 pos_decompression_params2;
    float4 parallax;
    float4 Ldynamic_color;
    float4 Ldynamic_pos;
    float4 Ldynamic_dir;
    float4 screen_res;
    float4 env_color;
    float4 color_grading;
    float4 color_balance;
    float4 dof_params;
    float4 volume_range;
    float4 sun_shafts_intensity;
    float4 b_params;
    float4 MiddleGray;
    float4 e_barrier;
    float4 e_weights;
    float4 e_kernel;
    float4 c_brightness;
    float4 c_colormap;
    float4 RainDensity;
    float4 RainFallof;
    float4 WorldX;
    float4 WorldZ;

    float3 L_sun_color;
    float3 L_sun_dir_w;
    float3 eye_position;
    float3 dof_kernel;
    float3 direction;
    float3 view_shadow_proj;
    float3 water_intensity;

    float2 m_blur;
    float ssao_noise_tile_factor;
    float ssao_kernel_size;

    float4 m_lmap[2];
    float4 weight[2];
};
#endif

#endif // common_cbuffers_h_included
