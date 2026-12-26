#version 450
#define XRAY_STAGE_VS 1

#include "common.h"
#include "skin.h"
#include "iostructs/v_model_shadow.h"

//////////////////////////////////////////////////////////////////////////////////////////
// Vertex
v2p_shadow_direct _main( v_model	I )
{
	v2p_shadow_direct	O ;
	float4 	hpos 	= mul( m_WVP, I.P );

	O.hpos 			= hpos;
#ifndef USE_HWSMAP
	O.depth 		= O.hpos.z;
#endif
 	return			O ;
}
