#pragma once

class CSoundRender_Environment;

class XR_NOVTABLE CSoundRender_Effects
{
public:
    virtual ~CSoundRender_Effects() = default;

    virtual bool initialized() = 0;

    virtual void set_listener(const CSoundRender_Environment& env) = 0;
    virtual void get_listener(CSoundRender_Environment& env) = 0;

    virtual void commit() = 0;
    // Disconnect the effect from the output (`snd_efx 0`): the wet path goes silent at once.
    virtual void detach() = 0;
    // Route a freshly created voice (OpenAL source name) through the effect.
    virtual void attach_source(u32 source) = 0;
};
