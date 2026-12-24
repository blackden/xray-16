////////////////////////////////////////////////////////////////////////////
//	Module 		: object_factory.cpp
//	Created 	: 27.05.2004
//  Modified 	: 27.05.2004
//	Author		: Dmitriy Iassenev
//	Description : Object factory
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "object_factory.h"
#include "Common/object_broker.h"

#ifndef MASTER_GOLD
#include "xrEngine/DevToolsHost.h"
#endif

CObjectFactory* g_object_factory = nullptr;

CObjectFactory::CObjectFactory()
{
    ZoneScoped;
    m_actual = false;
    register_classes();
#ifndef MASTER_GOLD
    xray::engine::GetDevice().editor().RegisterTool(*this); // the legacy ide_tool registered itself the same way
#endif
}

CObjectFactory::~CObjectFactory()
{
    delete_data(m_clsids);
}
void CObjectFactory::init()
{
    ZoneScoped;
    register_script_classes();
}
