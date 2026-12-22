#include "StdAfx.h"
#include "GameMtlMedia.h"

CGameMtlMedia GMLibMedia;

namespace
{
void CreateSounds(xr_vector<ref_sound>& lst, const xr_vector<shared_str>& names)
{
    lst.resize(names.size());
    for (size_t k = 0; k < names.size(); ++k)
        lst[k].create(names[k].c_str(), st_Effect, sg_SourceType);
}

void DestroySounds(xr_vector<ref_sound>& lst)
{
    for (auto& snd : lst)
        snd.destroy();
    lst.clear();
}
} // namespace

void CGameMtlMedia::Load(CGameMtlLibrary& lib)
{
    ZoneScoped;

    R_ASSERT(m_pairs.empty());

    int max_id = -1;
    for (auto it = lib.FirstMaterialPair(); it != lib.LastMaterialPair(); ++it)
        max_id = std::max(max_id, (*it)->GetID());

    m_pairs.resize(static_cast<size_t>(max_id + 1));

    for (auto it = lib.FirstMaterialPair(); it != lib.LastMaterialPair(); ++it)
    {
        const SGameMtlPair& pair = **it;
        R_ASSERT(pair.GetID() >= 0);
        SGameMtlPairMedia& media = m_pairs[pair.GetID()];

        CreateSounds(media.BreakingSounds, pair.BreakingSoundNames);
        CreateSounds(media.StepSounds, pair.StepSoundNames);
        CreateSounds(media.CollideSounds, pair.CollideSoundNames);
        for (const shared_str& mark : pair.CollideMarkNames)
            media.CollideMarks->AppendMark(mark.c_str());
    }
}

void CGameMtlMedia::Unload()
{
    for (SGameMtlPairMedia& media : m_pairs)
    {
        DestroySounds(media.BreakingSounds);
        DestroySounds(media.StepSounds);
        DestroySounds(media.CollideSounds);
    }
    m_pairs.clear();
}

SGameMtlPairMedia& CGameMtlMedia::Get(const SGameMtlPair& pair)
{
    const int id = pair.GetID();
    R_ASSERT2(id >= 0 && static_cast<size_t>(id) < m_pairs.size(), "GameMtlMedia: pair media not loaded");
    return m_pairs[id];
}
