#include "StdAfx.h"
#include "game_type.h"
#include "Level.h"

bool OnServer() noexcept
{
    return xray::engine::GetGameLevel() != nullptr ? Level().IsServer() : false;
}

bool OnClient() noexcept
{
    return xray::engine::GetGameLevel() != nullptr ? Level().IsClient() : false;
}

bool IsGameTypeSingle() noexcept
{
    return g_pGamePersistent->GameType() == eGameIDSingle;
}
