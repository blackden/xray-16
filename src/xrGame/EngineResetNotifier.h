#pragma once

#include "xrEngine/EngineRuntime.hpp"
#include "xrEngine/device.h"
#include "xrEngine/pure.h"

class CDeviceResetNotifier : public pureDeviceReset
{
public:
    CDeviceResetNotifier(const int prio = REG_PRIORITY_NORMAL)
    {
        xray::engine::GetDevice().seqDeviceReset.Add(this, prio);
    }
    virtual ~CDeviceResetNotifier() { xray::engine::GetDevice().seqDeviceReset.Remove(this); }
};

class CUIResetNotifier : public pureUIReset
{
public:
    CUIResetNotifier(const int uiResetPrio = REG_PRIORITY_NORMAL)
    {
        xray::engine::GetDevice().seqUIReset.Add(this, uiResetPrio);
    }
    virtual ~CUIResetNotifier() { xray::engine::GetDevice().seqUIReset.Remove(this); }
};
