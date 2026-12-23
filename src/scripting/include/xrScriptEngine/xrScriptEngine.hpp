#pragma once

extern "C"
{
    typedef struct lua_State lua_State;
    typedef struct lua_Debug lua_Debug;
}

class CScriptEngine; // was forward-declared by Include/xrAPI/xrAPI.h before M3.5 #37
