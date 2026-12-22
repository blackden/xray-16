#pragma once

#include "xrSound/Sound.h"
#include "Include/xrRender/WallMarkArray.h"
#include "Include/xrRender/RenderFactory.h"
#include "materials/GameMtlLib.h"

// Runtime media of one SGameMtlPair: L2 sounds and wallmark shaders built
// from the pure name lists that L0 `materials` reads from gamemtl.xr.
struct SGameMtlPairMedia
{
    xr_vector<ref_sound> BreakingSounds;
    xr_vector<ref_sound> StepSounds;
    xr_vector<ref_sound> CollideSounds;
    FactoryPtr<IWallMarkArray> CollideMarks;
};

// Owns SGameMtlPairMedia for every pair of GMLib, indexed by SGameMtlPair::GetID().
// Lifetime: Load() right after GMLib.Load(), Unload() right before GMLib.Unload()
// (both in CGamePersistent).
class CGameMtlMedia
{
public:
    void Load(CGameMtlLibrary& lib);
    void Unload();

    [[nodiscard]] SGameMtlPairMedia& Get(const SGameMtlPair& pair);

private:
    xr_vector<SGameMtlPairMedia> m_pairs;
};

extern CGameMtlMedia GMLibMedia;
