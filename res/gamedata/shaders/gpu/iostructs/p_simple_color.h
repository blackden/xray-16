
layout(location = 0) out vec4 SV_Target0;

layout(location = COLOR0) in float4 p_simple_C; // COLOR0;

float4 _main(float4 C);

void main()
{
    SV_Target0 = _main(p_simple_C);
}
