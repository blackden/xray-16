#version 450
#define XRAY_STAGE_VS 1

#include "common.h"

layout(location = POSITION) in float4 P;

void main ()
{
	gl_Position = mul ( m_WVP, P );
}
