#include "StdAfx.h"

#include "PHSoundPlayer.h"
#include "PhysicsShellHolder.h"
#include "GameMtlMedia.h"
CPHSoundPlayer::CPHSoundPlayer(CPhysicsShellHolder* obj)
{
    m_object = obj;
}
CPHSoundPlayer::~CPHSoundPlayer()
{
    m_sound.stop();
    m_object = NULL;
}

void CPHSoundPlayer::Play(SGameMtlPair* mtl_pair, const Fvector& pos)
{
    if (!m_sound._feedback())
    {
        Fvector vel;
        m_object->PHGetLinearVell(vel);
        if (vel.square_magnitude() > 0.01f)
        {
            auto& collide_sounds = GMLibMedia.Get(*mtl_pair).CollideSounds;
            VERIFY2(!collide_sounds.empty(), mtl_pair->dbg_Name());
            ref_sound& randSound = collide_sounds[Random.randI(collide_sounds.size())];
            m_sound.clone(randSound, st_Effect, sg_SourceType);
            m_sound.play_at_pos(smart_cast<CPhysicsShellHolder*>(m_object), pos);
        }
    }
}
