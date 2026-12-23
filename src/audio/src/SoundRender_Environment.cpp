#include "stdafx.h"

#include "xrSound/SoundRender.h"
#include "SoundRender_Environment.h"

namespace
{
// EAX 2.0 listener ranges/defaults (eax.h): the level env data (`sEnvironment.xr`) is authored
// in these units (millibels, seconds). Kept here after the EAX backend was removed (M3.2 #34);
// SoundRender_EffectsA_EFX converts them to AL_EAXREVERB_* values.
struct EnvRange
{
    float min, max, def;
};
constexpr u32 env_generic = 0; // EAX_ENVIRONMENT_GENERIC
constexpr EnvRange env_room{-10000.f, 0.f, -1000.f};
constexpr EnvRange env_room_hf{-10000.f, 0.f, -100.f};
constexpr EnvRange env_room_rolloff{0.f, 10.f, 0.f};
constexpr EnvRange env_decay_time{0.1f, 20.f, 1.49f};
constexpr EnvRange env_decay_hf_ratio{0.1f, 2.f, 0.83f};
constexpr EnvRange env_reflections{-10000.f, 1000.f, -2602.f};
constexpr EnvRange env_reflections_delay{0.f, 0.3f, 0.007f};
constexpr EnvRange env_reverb{-10000.f, 2000.f, 200.f};
constexpr EnvRange env_reverb_delay{0.f, 0.1f, 0.011f};
constexpr EnvRange env_size{1.f, 100.f, 7.5f};
constexpr EnvRange env_diffusion{0.f, 1.f, 1.f};
constexpr EnvRange env_air_absorption_hf{-100.f, 0.f, -5.f};

void clamp_to(float& value, const EnvRange& range)
{
    ::clamp(value, range.min, range.max);
}
} // namespace

CSoundRender_Environment::CSoundRender_Environment()
{
    version = sdef_env_version;
    set_default();
}

CSoundRender_Environment::~CSoundRender_Environment() {}

void CSoundRender_Environment::set_default()
{
    Environment = env_generic;
    Room = env_room.def;
    RoomHF = env_room_hf.def;
    RoomRolloffFactor = env_room_rolloff.def;
    DecayTime = env_decay_time.def;
    DecayHFRatio = env_decay_hf_ratio.def;
    Reflections = env_reflections.def;
    ReflectionsDelay = env_reflections_delay.def;
    Reverb = env_reverb.def;
    ReverbDelay = env_reverb_delay.def;
    EnvironmentSize = env_size.def;
    EnvironmentDiffusion = env_diffusion.def;
    AirAbsorptionHF = env_air_absorption_hf.def;
}

void CSoundRender_Environment::set_identity()
{
    set_default();
    Room = env_room.min; // no room effect
    clamp();
}

void CSoundRender_Environment::lerp(CSoundRender_Environment& A, CSoundRender_Environment& B, float f)
{
    float fi = 1.f - f;

    Room = fi * A.Room + f * B.Room;
    RoomHF = fi * A.RoomHF + f * B.RoomHF;
    RoomRolloffFactor = fi * A.RoomRolloffFactor + f * B.RoomRolloffFactor;
    DecayTime = fi * A.DecayTime + f * B.DecayTime;
    DecayHFRatio = fi * A.DecayHFRatio + f * B.DecayHFRatio;
    Reflections = fi * A.Reflections + f * B.Reflections;
    ReflectionsDelay = fi * A.ReflectionsDelay + f * B.ReflectionsDelay;
    Reverb = fi * A.Reverb + f * B.Reverb;
    ReverbDelay = fi * A.ReverbDelay + f * B.ReverbDelay;
    EnvironmentSize = fi * A.EnvironmentSize + f * B.EnvironmentSize;
    EnvironmentDiffusion = fi * A.EnvironmentDiffusion + f * B.EnvironmentDiffusion;
    AirAbsorptionHF = fi * A.AirAbsorptionHF + f * B.AirAbsorptionHF;

    clamp();
}

void CSoundRender_Environment::clamp()
{
    clamp_to(Room, env_room);
    clamp_to(RoomHF, env_room_hf);
    clamp_to(RoomRolloffFactor, env_room_rolloff);
    clamp_to(DecayTime, env_decay_time);
    clamp_to(DecayHFRatio, env_decay_hf_ratio);
    clamp_to(Reflections, env_reflections);
    clamp_to(ReflectionsDelay, env_reflections_delay);
    clamp_to(Reverb, env_reverb);
    clamp_to(ReverbDelay, env_reverb_delay);
    clamp_to(EnvironmentSize, env_size);
    clamp_to(EnvironmentDiffusion, env_diffusion);
    clamp_to(AirAbsorptionHF, env_air_absorption_hf);
}

bool CSoundRender_Environment::load(IReader* fs)
{
    version = fs->r_u32();
    if (version < 0x0003)
        return false;

    // if (version >= 0x0003)
    {
        fs->r_stringZ(name);

        Room = fs->r_float();
        RoomHF = fs->r_float();
        RoomRolloffFactor = fs->r_float();
        DecayTime = fs->r_float();
        DecayHFRatio = fs->r_float();
        Reflections = fs->r_float();
        ReflectionsDelay = fs->r_float();
        Reverb = fs->r_float();
        ReverbDelay = fs->r_float();
        EnvironmentSize = fs->r_float();
        EnvironmentDiffusion = fs->r_float();
        AirAbsorptionHF = fs->r_float();
    }

    if (version >= 0x0004)
        Environment = fs->r_u32();

    return true;
}

void CSoundRender_Environment::save(IWriter* fs)
{
    fs->w_u32(sdef_env_version);
    fs->w_stringZ(name);

    fs->w_float(Room);
    fs->w_float(RoomHF);
    fs->w_float(RoomRolloffFactor);
    fs->w_float(DecayTime);
    fs->w_float(DecayHFRatio);
    fs->w_float(Reflections);
    fs->w_float(ReflectionsDelay);
    fs->w_float(Reverb);
    fs->w_float(ReverbDelay);
    fs->w_float(EnvironmentSize);
    fs->w_float(EnvironmentDiffusion);
    fs->w_float(AirAbsorptionHF);

    if (sdef_env_version >= 0x0004)
        fs->w_u32(Environment);
}

//////////////////////////////////////////////////////////////////////////
void SoundEnvironment_LIB::Load(pcstr name)
{
    R_ASSERT(library.empty());
    IReader* F = FS.r_open(name);
    IReader* C;
    library.reserve(256);
    for (u32 chunk = 0; nullptr != (C = F->open_chunk(chunk)); chunk++)
    {
        CSoundRender_Environment* E = xr_new<CSoundRender_Environment>();
        if (E->load(C))
            library.push_back(E);
        C->close();
    }
    FS.r_close(F);
}
bool SoundEnvironment_LIB::Save(pcstr name)
{
    IWriter* F = FS.w_open(name);
    if (F)
    {
        for (u32 chunk = 0; chunk < library.size(); chunk++)
        {
            F->open_chunk(chunk);
            library[chunk]->save(F);
            F->close_chunk();
        }
        FS.w_close(F);
        return true;
    }
    return false;
}
void SoundEnvironment_LIB::Unload()
{
    for (auto& lib : library)
        xr_delete(lib);
    library.clear();
}
int SoundEnvironment_LIB::GetID(pcstr name)
{
    for (auto it = library.begin(); it != library.end(); ++it)
        if (0 == xr_stricmp(name, (*it)->name.c_str()))
            return int(it - library.begin());
    return -1;
}
CSoundRender_Environment* SoundEnvironment_LIB::Get(pcstr name)
{
    for (const auto& it : library)
        if (0 == xr_stricmp(name, it->name.c_str()))
            return it;
    return nullptr;
}
CSoundRender_Environment* SoundEnvironment_LIB::Get(int id)
{
    return library[id];
}
CSoundRender_Environment* SoundEnvironment_LIB::Append(CSoundRender_Environment* parent)
{
    library.push_back(parent ? xr_new<CSoundRender_Environment>(*parent) : xr_new<CSoundRender_Environment>());
    return library.back();
}
void SoundEnvironment_LIB::Remove(pcstr name)
{
    for (auto it = library.begin(); it != library.end(); ++it)
        if (0 == xr_stricmp(name, (*it)->name.c_str()))
        {
            xr_delete(*it);
            library.erase(it);
            break;
        }
}
void SoundEnvironment_LIB::Remove(int id)
{
    xr_delete(library[id]);
    library.erase(library.begin() + id);
}
SoundEnvironment_LIB::SE_VEC& SoundEnvironment_LIB::Library()
{
    return library;
}
