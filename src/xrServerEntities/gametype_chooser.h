#pragma once

#include "xrCore/_std_extensions.h"
#include "xrCore/_flags.h"
#include "xrCore/xrstring.h"
#include "xrCommon/xr_vector.h"

// fwd. decl.
class IReader;
class IWriter;
class CInifile;

#include "xrEngine/GameTypeIds.h" // enum EGameIDs (L3, M3.7 #39)

// This enum should "extend" EGameIDs with the values which are defined in SoC.
// It's necessary for correct displaying game types in the unified master-list
enum EGameIDs_ext
{
    eGameIDTeamDeathmatch_SoC = u32(6),
    eGameIDArtefactHunt_SoC = u32(7),
};

inline EGameIDs ParseStringToGameType(pcstr str)
{
    const auto IS = [str](pcstr name) { return !xr_strcmp(str, name); };

    if (IS("single"))
        return eGameIDSingle;
    if (IS("deathmatch") || IS("dm"))
        return eGameIDDeathmatch;
    if (IS("teamdeathmatch") || IS("tdm"))
        return eGameIDTeamDeathmatch;
    if (IS("artefacthunt") || IS("ah"))
        return eGameIDArtefactHunt;
    if (IS("capturetheartefact") || IS("cta"))
        return eGameIDCaptureTheArtefact;
    if (IS("dominationzone"))
        return eGameIDDominationZone;
    if (IS("teamdominationzone"))
        return eGameIDTeamDominationZone;
    return eGameIDNoGame; // EGameIDs
}

class PropValue;
class PropItem;
using PropItemVec = xr_vector<PropItem*>;

struct GameTypeChooser
{
    Flags16 m_GameType;
#ifndef MASTER_GOLD
    void FillProp(LPCSTR pref, PropItemVec& items);
#endif

#ifdef _EDITOR
    bool LoadStream(IReader& F);
    bool LoadLTX(CInifile& ini, LPCSTR sect_name, bool bOldFormat);
    void SaveStream(IWriter&);
    void SaveLTX(CInifile& ini, LPCSTR sect_name);
#endif
    void SetDefaults() { m_GameType.one(); }
    bool MatchType(const u16 t) const { return (t == eGameIDNoGame) || !!m_GameType.test(t); };
};
