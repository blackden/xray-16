#include "StdAfx.h"
#include "Level.h"
#include "Level_Bullet_Manager.h"
#include "xrServer.h"
#include "game_cl_base.h"
#include "xrMessages.h"
#include "xrEngine/device.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/XR_IOConsole.h"
#include "MainMenu.h"
#include "UIGameCustom.h"
#include "player_name_modifyer.h"
#include "xrNetServer/NET_Messages.h"

int g_cl_save_demo = 0;

shared_str CLevel::OpenDemoFile(const char* demo_file_name)
{
    PrepareToPlayDemo(demo_file_name);
    return m_demo_server_options;
}
void CLevel::net_StartPlayDemo()
{
    net_Start(m_demo_server_options.c_str(), "localhost");
}
bool CLevel::net_Start(const char* op_server, const char* op_client)
{
    ZoneScoped;

    net_start_result_total = TRUE;

    if (op_server && strstr(op_server, "/new"))
    {
        if (xray::engine::Runtime().render)
        {
            xray::engine::Runtime().render->level_SetNextName("");
            xray::engine::Runtime().render->level_ClearRetainedCache();
        }
    }

    g_pGamePersistent->LoadBegin();
    if (g_pGamePersistent)
        g_pGamePersistent->BeginGameLoadSession();

    string256 player_name;
    modify_player_name(xr_strlen(Core.UserName) ? Core.UserName : Core.CompName, player_name);
    VERIFY(xr_strlen(player_name));

    // make Client Name if options doesn't have it
    LPCSTR NameStart = strstr(op_client, "/name=");
    if (!NameStart)
    {
        string512 tmp;
        xr_strcpy(tmp, op_client);
        xr_strcat(tmp, "/name=");
        xr_strcat(tmp, player_name);
        m_caClientOptions = tmp;
    }
    else
    {
        string1024 ret = "";
        LPCSTR begin = NameStart + xr_strlen("/name=");
        sscanf(begin, "%[^/]", ret);
        if (!xr_strlen(ret))
        {
            string1024 tmpstr;
            xr_strcpy(tmpstr, op_client);
            *(strstr(tmpstr, "name=") + 5) = 0;
            xr_strcat(tmpstr, player_name);
            pcstr ptmp = strchr(strstr(op_client, "name="), '/');
            if (ptmp)
                xr_strcat(tmpstr, ptmp);
            m_caClientOptions = tmpstr;
        }
        else
        {
            m_caClientOptions = op_client;
        };
    };
    m_caServerOptions = op_server;
    //---------------------------------------------------------------------
    if (!IsDemoPlay())
    {
        LPCSTR pdemosave = strstr(op_client, "/mpdemosave=");
        bool is_single = m_caServerOptions.size() != 0 ? (strstr(m_caServerOptions.c_str(), "single") != NULL) : false;
        int save_demo = g_cl_save_demo;
        if (pdemosave != NULL)
        {
            sscanf(pdemosave, "/mpdemosave=%d", &save_demo);
        }
        if (!is_single && save_demo)
        {
            PrepareToSaveDemo();
        }
    }
    //---------------------------------------------------------------------------
    g_loading_events.push_back(LOADING_EVENT(this, &CLevel::net_start1));
    g_loading_events.push_back(LOADING_EVENT(this, &CLevel::net_start2));
    g_loading_events.push_back(LOADING_EVENT(this, &CLevel::net_start3));
    g_loading_events.push_back(LOADING_EVENT(this, &CLevel::net_start4));
    g_loading_events.push_back(LOADING_EVENT(this, &CLevel::net_start5));
    g_loading_events.push_back(LOADING_EVENT(this, &CLevel::net_start6));

    return net_start_result_total;
}

shared_str level_version(const shared_str& server_options);
shared_str level_name(const shared_str& server_options);
bool CLevel::net_start1()
{
    ZoneScoped;

    // Start client and server if need it
    if (m_caServerOptions.size())
    {
        g_pGamePersistent->LoadTitle("st_server_starting");

        typedef IGame_Persistent::params params;
        params& p = g_pGamePersistent->m_game_params;
        // Connect
        Server = xr_new<xrServer>();

        if (xr_strcmp(p.m_alife, "alife"))
        {
            shared_str l_ver = game_sv_GameState::parse_level_version(m_caServerOptions);

            map_data.m_name = game_sv_GameState::parse_level_name(m_caServerOptions);

            g_pGamePersistent->LoadTitle(nullptr, true, map_data.m_name);

            const int id = g_pGamePersistent->Level_ID(map_data.m_name.c_str(), l_ver.c_str(), true);

            if (id < 0)
            {
                Log("Can't find level: ", map_data.m_name.c_str());
                net_start_result_total = FALSE;
                return true;
            }
        }
    }

    return true;
}

bool CLevel::net_start2()
{
    if (net_start_result_total && m_caServerOptions.size())
    {
        ZoneScoped;
        GameDescriptionData game_descr;
        if ((m_connect_server_err = Server->Connect(m_caServerOptions, game_descr)) != xrServer::ErrNoError)
        {
            net_start_result_total = false;
            Msg("! Failed to start server.");
            return true;
        }
        Server->SLS_Default();
        map_data.m_name = Server->level_name(m_caServerOptions);
        g_pGamePersistent->LoadTitle(nullptr, true, map_data.m_name);
    }
    return true;
}

bool CLevel::net_start3()
{
    if (!net_start_result_total)
        return true;

    ZoneScoped;

    // add password string to client, if don't have one
    if (m_caServerOptions.size())
    {
        if (strstr(m_caServerOptions.c_str(), "psw=") && !strstr(m_caClientOptions.c_str(), "psw="))
        {
            string64 PasswordStr = "";
            const char* PSW = strstr(m_caServerOptions.c_str(), "psw=") + 4;
            if (strchr(PSW, '/'))
                strncpy_s(PasswordStr, PSW, strchr(PSW, '/') - PSW);
            else
                xr_strcpy(PasswordStr, PSW);

            string4096 tmp;
            xr_sprintf(tmp, "%s/psw=%s", m_caClientOptions.c_str(), PasswordStr);
            m_caClientOptions = tmp;
        };
    };
    return true;
}

bool CLevel::net_start4()
{
    if (!net_start_result_total)
        return true;

    ZoneScoped;
    g_loading_events.pop_front();

    g_loading_events.push_front(LOADING_EVENT(this, &CLevel::net_start_client6));
    g_loading_events.push_front(LOADING_EVENT(this, &CLevel::net_start_client5));
    g_loading_events.push_front(LOADING_EVENT(this, &CLevel::net_start_client4));
    g_loading_events.push_front(LOADING_EVENT(this, &CLevel::net_start_client3));
    g_loading_events.push_front(LOADING_EVENT(this, &CLevel::net_start_client2));
    g_loading_events.push_front(LOADING_EVENT(this, &CLevel::net_start_client1));

    return false;
}

bool CLevel::net_start5()
{
    if (net_start_result_total)
    {
        ZoneScoped;
        NET_Packet NP;
        NP.w_begin(M_CLIENTREADY);
        Game().local_player->net_Export(NP, TRUE);
        Send(NP, net_flags(TRUE, TRUE));

        if (OnClient() && Server)
        {
            Server->SLS_Clear();
        };
    };
    return true;
}
bool CLevel::net_start6()
{
    ZoneScoped;

    // init bullet manager
    BulletManager().Clear();
    BulletManager().Load();

    g_pGamePersistent->LoadEnd();

    if (net_start_result_total)
    {
        if (strstr(Core.Params, "-$"))
        {
            string256 buf{}, cmd{}, param{};
            const int result = sscanf(strstr(Core.Params, "-$") + 2, "%[^ ] %[^ ] ", cmd, param);
            if (result == 2)
            {
                strconcat(buf, cmd, " ", param);
                xray::engine::GetConsole()->Execute(buf);
            }
            else
            {
                Log("! The key '-$' is not being used correctly. Correct format: -$ <command> <param>");
            }
        }
    }
    else
    {
        if (xray::engine::Runtime().render)
        {
            xray::engine::Runtime().render->level_SetNextName("");
            xray::engine::Runtime().render->level_ClearRetainedCache();
        }
        Msg("! Failed to start client. Check the connection or level existance.");

        IGame_Level* level = xray::engine::GetGameLevel();
        g_pGamePersistent->DestroyLevel(level); // XXX: level destroying itself!!!
        xray::engine::SetGameLevel(level);
        xray::engine::GetConsole()->Execute("main_menu on");

        return true;
    }

    if (CurrentGameUI())
        CurrentGameUI()->OnConnected();

    return true;
}

void CLevel::InitializeClientGame(NET_Packet& P)
{
    ZoneScoped;

    string256 game_type_name;
    P.r_stringZ(game_type_name);
    if (game && !xr_strcmp(game_type_name, game->type_name()))
        return;

    xr_delete(game);
#ifdef DEBUG
    Msg("- Game configuring : Started ");
#endif // #ifdef DEBUG
    CLASS_ID clsid = game_GameState::getCLASS_ID(game_type_name, false);
    game = smart_cast<game_cl_GameState*>(xray::engine::GetEngine().External.pCreate(clsid));
    game->set_type_name(game_type_name);
    game->Init();
    m_bGameConfigStarted = TRUE;

    R_ASSERT(Load_GameSpecific_After());
}
