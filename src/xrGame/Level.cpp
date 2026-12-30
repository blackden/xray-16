#include "pch_script.h"
#include "xrEngine/FDemoRecord.h"
#include "xrEngine/FDemoPlay.h"
#include "xrEngine/Environment.h"
#include "xrEngine/IGame_Persistent.h"
#include "ParticlesObject.h"
#include "Level.h"
#include "HUDManager.h"
#include "xrServer.h"
#include "NET_Queue.h"
#include "game_cl_base.h"
#include "entity_alive.h"
#include "ai_space.h"
#include "ai_debug.h"
#include "ShootingObject.h"
#include "GametaskManager.h"
#include "Level_Bullet_Manager.h"
#include "xrScriptEngine/script_process.hpp"
#include "xrScriptEngine/script_engine.hpp"
#include "team_base_zone.h"
#include "InfoPortion.h"
#include "xrAICore/Navigation/PatrolPath/patrol_path_storage.h"
#include "date_time.h"
#include "space_restriction_manager.h"
#include "seniority_hierarchy_holder.h"
#include "space_restrictor.h"
#include "client_spawn_manager.h"
#include "autosave_manager.h"
#include "ClimableObject.h"
#include "xrAICore/Navigation/level_graph.h"
#include "mt_config.h"
#include "map_manager.h"
#include "xrEngine/CameraManager.h"
#include "level_sounds.h"
#include "Car.h"
#include "trade_parameters.h"
#include "game_cl_base_weapon_usage_statistic.h"
#include "MainMenu.h"
#include "xrEngine/XR_IOConsole.h"
#include "Actor.h"
#include "player_hud.h"
#include "ui/UIGameTutorial.h"
#include "Message_Filter.h"
#include "DemoPlay_Control.h"
#include "DemoInfo.h"
#include "CustomDetector.h"
#include "xrPhysics/IPHWorld.h"
#include "xrPhysics/PHCommander.h"
#include "xrPhysics/console_vars.h"
#include "xrNetServer/NET_Messages.h"
#include "xrEngine/GameFont.h"
#include "GamePersistent.h"
#include "saved_game_wrapper.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>

#if defined(XR_PLATFORM_APPLE)
#include <libproc.h>
#include <unistd.h>
#elif defined(XR_PLATFORM_LINUX)
#include <cstdio>
#include <unistd.h>
#endif

#ifdef DEBUG
#include "level_debug.h"
#include "ai/stalker/ai_stalker.h"
#include "debug_renderer.h"
#include "PhysicObject.h"
#include "PHDebug.h"
#include "debug_text_tree.h"
#include "LevelGraphDebugRender.hpp"
#include "Include/xrRender/ObjectSpaceRender.h"
#endif

extern CUISequencer* g_tutorial;
extern CUISequencer* g_tutorial2;

float g_cl_lvInterp = 0.1;
u32 lvInterpSteps = 0;

CLevel::CLevel()
    : IPureClient(xray::engine::GetDevice().GetTimerGlobal())
#ifdef CONFIG_PROFILE_LOCKS
      ,
      DemoCS(MUTEX_PROFILE_ID(DemoCS))
#endif
{
    ZoneScoped;

    g_bDebugEvents = strstr(Core.Params, "-debug_ge") != nullptr;
    game_events = xr_new<NET_Queue_Event>();
    eChangeRP = xray::engine::GetEngine().Event.Handler_Attach("LEVEL:ChangeRP", this);
    eDemoPlay = xray::engine::GetEngine().Event.Handler_Attach("LEVEL:PlayDEMO", this);
    eChangeTrack = xray::engine::GetEngine().Event.Handler_Attach("LEVEL:PlayMusic", this);
    eEnvironment = xray::engine::GetEngine().Event.Handler_Attach("LEVEL:Environment", this);
    eEntitySpawn = xray::engine::GetEngine().Event.Handler_Attach("LEVEL:spawn", this);
    m_pBulletManager = xr_new<CBulletManager>();
    m_map_manager = xr_new<CMapManager>();
    m_game_task_manager = xr_new<CGameTaskManager>();
    m_dwDeltaUpdate = u32(fixed_step * 1000);
    m_seniority_hierarchy_holder = xr_new<CSeniorityHierarchyHolder>();
    m_level_sound_manager = xr_new<CLevelSoundManager>();
    m_space_restriction_manager = xr_new<CSpaceRestrictionManager>();
    m_client_spawn_manager = xr_new<CClientSpawnManager>();
    m_autosave_manager = xr_new<CAutosaveManager>();
#ifdef DEBUG
    m_debug_renderer = xr_new<CDebugRenderer>();
    levelGraphDebugRender = xr_new<LevelGraphDebugRender>();
    m_level_debug = xr_new<CLevelDebug>();
    if (xray::engine::Runtime().render_factory)
    {
        m_object_space_render = xr_new<FactoryPtr<IObjectSpaceRender>>();
        ObjectSpace.SetDebugRender(object_space_render());
    }
#endif
    m_ph_commander = xr_new<CPHCommander>();
    m_ph_commander_scripts = xr_new<CPHCommander>();
    pObjects4CrPr.clear();
    pActors4CrPr.clear();
    pHUD = xr_new<CHUDManager>();
    g_player_hud = xr_new<player_hud>();
    g_player_hud->load_default();
    GoldenAutotestParse();
    QaAutotestParse();
}

namespace
{
constexpr pcstr kGoldenCanonicalScenes[] = {
    "golden_01_zaton_day", "golden_02_storm_rain", "golden_03_night_light", "golden_04_combat_efx", "golden_05_ui_pda",
};

constexpr pcstr kGoldenCrossBackendScenes[] = {
    "golden_06_main_menu", "golden_07_hud_ammo",    "golden_05_ui_pda",
    "golden_01_zaton_day", "golden_08_jupiter_day", "golden_09_pripyat_day",
};

bool IsCrossBackendOnlyScene(pcstr scene_id)
{
    if (!scene_id)
        return false;
    return xr_strcmp(scene_id, "golden_06_main_menu") == 0 || xr_strcmp(scene_id, "golden_07_hud_ammo") == 0 ||
           xr_strcmp(scene_id, "golden_08_jupiter_day") == 0 || xr_strcmp(scene_id, "golden_09_pripyat_day") == 0;
}

struct LevelGoldenBatchState
{
    bool initialized{};
    bool batch_mode{};
    bool allow_fresh_start{};
    string16 mode{};
    xr_vector<xr_string> queue;
    size_t index{};
    string64 phase{};
};

LevelGoldenBatchState s_level_golden_batch;
xr_map<xr_string, xr_string> s_level_qa_session;
} // namespace

u32 CLevel::ProcessRssKb()
{
#if defined(XR_PLATFORM_APPLE)
    struct proc_taskinfo ti{};
    if (proc_pidinfo(getpid(), PROC_PIDTASKINFO, 0, &ti, static_cast<int>(sizeof(ti))) != static_cast<int>(sizeof(ti)))
    {
        return 0;
    }
    const u64 rss_kb = static_cast<u64>(ti.pti_resident_size) / 1024ULL;
    return rss_kb > static_cast<u64>(u32(-1)) ? u32(-1) : static_cast<u32>(rss_kb);
#elif defined(XR_PLATFORM_LINUX)
    std::FILE* f = std::fopen("/proc/self/statm", "r");
    if (!f)
        return 0;
    unsigned long long size_pages = 0;
    unsigned long long resident_pages = 0;
    const int parsed = std::fscanf(f, "%llu %llu", &size_pages, &resident_pages);
    std::fclose(f);
    if (parsed != 2)
        return 0;
    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0)
        return 0;
    const u64 rss_kb = (static_cast<u64>(resident_pages) * static_cast<u64>(page_size)) / 1024ULL;
    return rss_kb > static_cast<u64>(u32(-1)) ? u32(-1) : static_cast<u32>(rss_kb);
#else
    return 0;
#endif
}

bool CLevel::GoldenHasNext()
{
    return s_level_golden_batch.initialized && s_level_golden_batch.index + 1 < s_level_golden_batch.queue.size();
}

bool CLevel::GoldenIsBatch()
{
    return s_level_golden_batch.initialized && s_level_golden_batch.batch_mode;
}

bool CLevel::GoldenAdvance()
{
    if (!s_level_golden_batch.initialized || s_level_golden_batch.index + 1 >= s_level_golden_batch.queue.size())
        return false;

    pcstr next_scene = s_level_golden_batch.queue[s_level_golden_batch.index + 1].c_str();
    const bool has_save =
        CSavedGameWrapper::saved_game_exist(next_scene) && CSavedGameWrapper::valid_saved_game(next_scene);
    const bool allow_fresh = s_level_golden_batch.allow_fresh_start || IsCrossBackendOnlyScene(next_scene);
    if (!has_save && !allow_fresh)
    {
        Msg("[GOLDEN] ERROR %s missing_or_invalid_save", next_scene);
        xray::engine::GetConsole()->Execute("flush");
        xray::engine::GetConsole()->Execute("quit");
        return false;
    }

    ++s_level_golden_batch.index;
    s_level_golden_batch.phase[0] = '\0';
    s_level_qa_session.erase("golden_phase");
    if (xray::engine::GetGameLevel())
    {
        xr_strcpy(Level().m_golden.scene_id, next_scene);
        Level().m_golden.phase[0] = '\0';
    }

    if (has_save && !s_level_golden_batch.allow_fresh_start)
    {
        string512 cmd;
        xr_sprintf(cmd, "load %s", next_scene);
        xray::engine::GetConsole()->Execute(cmd);
    }
    else
    {
        xray::engine::GetConsole()->Execute("start server(all/single/alife/new) client(localhost)");
    }
    return true;
}

pcstr CLevel::QaSessionGet(pcstr key)
{
    if (!key)
        return "";
    const auto it = s_level_qa_session.find(xr_string(key));
    if (it == s_level_qa_session.end())
        return "";
    return it->second.c_str();
}

void CLevel::QaSessionSet(pcstr key, pcstr val)
{
    if (!key)
        return;
    s_level_qa_session[xr_string(key)] = val ? val : "";
}

void CLevel::QaSessionClear()
{
    s_level_qa_session.clear();
}

void CLevel::GoldenAutotestParse()
{
    if (s_level_golden_batch.initialized)
    {
        if (s_level_golden_batch.index < s_level_golden_batch.queue.size())
        {
            xr_strcpy(m_golden.mode, s_level_golden_batch.mode);
            xr_strcpy(m_golden.scene_id, s_level_golden_batch.queue[s_level_golden_batch.index].c_str());
            xr_strcpy(m_golden.phase, s_level_golden_batch.phase);
            m_golden.requested = true;
            m_golden.started = false;
            m_golden.has_wall_tick = false;
            m_golden.last_tick_frame = u32(-1);
            m_golden.last_wall_tick = {};
        }
        return;
    }

    pcstr arg = strstr(Core.Params, "-golden ");
    if (!arg)
        return;

    // `-golden <mode>:<scene_spec>`, where <scene_spec> is a scene id, `all`, `cross_backend`, or `s1,s2,...`.
    string16 mode{};
    string512 scene_spec{};
    if (sscanf(arg + xr_strlen("-golden "), " %15[a-z]:%511[^ \t\r\n]", mode, scene_spec) != 2)
    {
        Msg("! [GOLDEN] ERROR - malformed -golden argument, expected -golden <mode>:<scene_id>");
        return;
    }

    xr_vector<xr_string> tokens;
    pcstr p = scene_spec;
    while (true)
    {
        pcstr tok_start = p;
        while (*p && *p != ',')
        {
            const char c = *p;
            const bool valid_char =
                (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
            if (!valid_char)
            {
                Msg("! [GOLDEN] ERROR - invalid character in scene_id '%s'", scene_spec);
                return;
            }
            ++p;
        }
        const size_t tok_len = static_cast<size_t>(p - tok_start);
        if (tok_len == 0)
        {
            Msg("! [GOLDEN] ERROR - empty scene_id token in '%s'", scene_spec);
            return;
        }
        if (tok_len >= sizeof(m_golden.scene_id))
        {
            Msg("! [GOLDEN] ERROR - scene_id token too long in '%s'", scene_spec);
            return;
        }
        tokens.emplace_back(tok_start, tok_len);
        if (*p != ',')
            break;
        ++p;
    }

    const bool is_all = tokens.size() == 1 && tokens[0] == "all";
    const bool is_cross_backend = tokens.size() == 1 && tokens[0] == "cross_backend";
    const bool is_batch = is_all || is_cross_backend || tokens.size() > 1;
    if (is_batch && xr_strcmp(mode, "verify") != 0)
    {
        Msg("! [GOLDEN] ERROR - batch mode is only supported for verify (got %s:%s)", mode, scene_spec);
        return;
    }

    s_level_golden_batch.queue.clear();
    if (is_all)
    {
        for (pcstr scene : kGoldenCanonicalScenes)
            s_level_golden_batch.queue.emplace_back(scene);
    }
    else if (is_cross_backend)
    {
        for (pcstr scene : kGoldenCrossBackendScenes)
            s_level_golden_batch.queue.emplace_back(scene);
    }
    else
    {
        s_level_golden_batch.queue = std::move(tokens);
    }

    xr_strcpy(s_level_golden_batch.mode, mode);
    s_level_golden_batch.index = 0;
    s_level_golden_batch.batch_mode = is_batch;
    s_level_golden_batch.allow_fresh_start = strstr(Core.Params, "/new)") != nullptr;
    s_level_golden_batch.phase[0] = '\0';
    s_level_qa_session.erase("golden_phase");
    s_level_golden_batch.initialized = true;

    xr_strcpy(m_golden.mode, s_level_golden_batch.mode);
    xr_strcpy(m_golden.scene_id, s_level_golden_batch.queue[0].c_str());
    m_golden.phase[0] = '\0';
    m_golden.requested = true;
    if (strstr(Core.Params, "-cross_backend_freeze") != nullptr)
        psDeviceFlags.set(rsConstantFPS, TRUE);
    Msg("* [GOLDEN] requested mode=%s scene=%s batch=%s count=%zu", m_golden.mode, m_golden.scene_id,
        is_batch ? "true" : "false", s_level_golden_batch.queue.size());
}

extern bool bShowPauseString;

void CLevel::GoldenAutotestTickFromMainMenu()
{
    if (m_golden.requested)
        GoldenAutotestUpdate();
}

void CLevel::GoldenAutotestUpdate()
{
    // g_actor check first: Actor() asserts on a null actor.
    if (!IsGameTypeSingle() || g_actor == nullptr || !bReady ||
        (!m_golden.started && xray::engine::GetDevice().Paused()) || xray::engine::GetDevice().dwPrecacheFrame != 0 ||
        load_screen_renderer.IsActive())
    {
        return;
    }

    const u32 cur_frame = xray::engine::GetDevice().dwFrame;
    if (m_golden.last_tick_frame == cur_frame)
        return;
    m_golden.last_tick_frame = cur_frame;

    const auto now = std::chrono::steady_clock::now();
    float dt_real = xray::engine::GetDevice().fTimeDeltaReal;
    if (m_golden.has_wall_tick)
    {
        const float wall_dt = std::chrono::duration<float>(now - m_golden.last_wall_tick).count();
        if (std::isfinite(wall_dt) && wall_dt > 0.0f)
            dt_real = wall_dt;
    }
    if (!std::isfinite(dt_real) || dt_real <= 0.0f)
        dt_real = 1e-6f;
    m_golden.last_wall_tick = now;
    m_golden.has_wall_tick = true;

    if (m_golden.started && xray::engine::GetDevice().Paused())
        bShowPauseString = false;

    pcstr function = m_golden.started ? "xr_golden.on_frame" : "xr_golden.init";
    try
    {
        if (!m_golden.started)
        {
            m_golden.started = true;
            luabind::functor<void> init;
            if (!xray::engine::Runtime().script_engine->functor(function, init))
                throw std::runtime_error("functor not found");
            init(static_cast<pcstr>(m_golden.mode), static_cast<pcstr>(m_golden.scene_id));
        }
        else
        {
            luabind::functor<void> on_frame;
            if (!xray::engine::Runtime().script_engine->functor(function, on_frame))
                throw std::runtime_error("functor not found");
            on_frame(dt_real);
        }
        if (m_golden.started && xray::engine::GetDevice().Paused())
            bShowPauseString = false;
        if (m_golden.started && strstr(Core.Params, "-cross_backend_freeze") != nullptr)
            psDeviceFlags.set(rsConstantFPS, xray::engine::GetDevice().Paused() ? FALSE : TRUE);
    }
    catch (const std::exception& e)
    {
        Msg("[GOLDEN] ERROR %s %s: %s", m_golden.scene_id, function, e.what());
        m_golden.requested = false;
        xray::engine::GetConsole()->Execute("flush");
        xray::engine::GetConsole()->Execute("quit");
    }
    catch (...)
    {
        Msg("[GOLDEN] ERROR %s %s: unknown exception", m_golden.scene_id, function);
        m_golden.requested = false;
        xray::engine::GetConsole()->Execute("flush");
        xray::engine::GetConsole()->Execute("quit");
    }
}

void CLevel::QaAutotestParse()
{
    pcstr arg = strstr(Core.Params, "-qa ");
    if (!arg)
        return;

    string128 raw_arg{};
    if (sscanf(arg + xr_strlen("-qa "), " %127[^ \t\r\n]", raw_arg) != 1)
    {
        Msg("! [QA] FAIL unknown malformed_qa_argument");
        return;
    }

    string128 scenario_id{};
    u32 soak_cycles = 0;
    pcstr colon = strchr(raw_arg, ':');
    if (colon)
    {
        const size_t id_len = static_cast<size_t>(colon - raw_arg);
        if (id_len == 0 || id_len >= sizeof(scenario_id))
        {
            Msg("! [QA] FAIL unknown malformed_qa_argument");
            return;
        }
        for (size_t i = 0; i < id_len; ++i)
        {
            const char c = raw_arg[i];
            const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
            if (!ok)
            {
                Msg("! [QA] FAIL unknown malformed_qa_argument");
                return;
            }
        }
        std::memcpy(scenario_id, raw_arg, id_len);
        scenario_id[id_len] = '\0';

        pcstr num_str = colon + 1;
        if (*num_str == '\0')
        {
            Msg("! [QA] FAIL %s malformed_qa_cycles", scenario_id);
            return;
        }
        u64 parsed = 0;
        for (pcstr p = num_str; *p; ++p)
        {
            if (*p < '0' || *p > '9')
            {
                Msg("! [QA] FAIL %s malformed_qa_cycles", scenario_id);
                return;
            }
            parsed = parsed * 10 + static_cast<u64>(*p - '0');
            if (parsed > 10000)
            {
                Msg("! [QA] FAIL %s malformed_qa_cycles", scenario_id);
                return;
            }
        }
        if (parsed == 0)
        {
            Msg("! [QA] FAIL %s malformed_qa_cycles", scenario_id);
            return;
        }
        soak_cycles = static_cast<u32>(parsed);
    }
    else
    {
        for (pcstr p = raw_arg; *p; ++p)
        {
            const char c = *p;
            const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
            if (!ok)
            {
                Msg("! [QA] FAIL unknown malformed_qa_argument");
                return;
            }
        }
        xr_strcpy(scenario_id, raw_arg);
    }

    xr_strcpy(m_qa.scenario_id, scenario_id);
    m_qa.soak_cycles = soak_cycles;
    m_qa.requested = true;
    Msg("* [QA] requested scenario=%s", m_qa.scenario_id);
}

void CLevel::QaAutotestUpdate()
{
    if (!IsGameTypeSingle() || g_actor == nullptr || !bReady || xray::engine::GetDevice().Paused() ||
        xray::engine::GetDevice().dwPrecacheFrame != 0 || load_screen_renderer.IsActive())
    {
        return;
    }

    // Process-wide init counter prevents save_load_cycle from restarting infinitely on reload.
    static u32 s_qa_init_count = 0;

    pcstr function = m_qa.started ? "xr_qa_bot.on_frame" : "xr_qa_bot.init";
    try
    {
        if (!m_qa.started)
        {
            m_qa.started = true;
            const bool resumed = s_qa_init_count > 0;
            if (!resumed)
            {
                s_level_qa_session.clear();
                if (m_qa.soak_cycles > 0)
                {
                    string32 buf;
                    xr_sprintf(buf, "%u", m_qa.soak_cycles);
                    s_level_qa_session["soak_total"] = buf;
                }
            }
            ++s_qa_init_count;
            luabind::functor<void> init;
            if (!xray::engine::Runtime().script_engine->functor(function, init))
                throw std::runtime_error("functor not found");
            init(static_cast<pcstr>(m_qa.scenario_id), resumed);
        }
        else
        {
            luabind::functor<void> on_frame;
            if (!xray::engine::Runtime().script_engine->functor(function, on_frame))
                throw std::runtime_error("functor not found");
            on_frame(xray::engine::GetDevice().fTimeDeltaReal);
        }
    }
    catch (const std::exception& e)
    {
        Msg("[QA] FAIL %s %s: %s", m_qa.scenario_id, function, e.what());
        m_qa.requested = false;
        xray::engine::GetConsole()->Execute("flush");
        xray::engine::GetConsole()->Execute("quit");
    }
    catch (...)
    {
        Msg("[QA] FAIL %s %s: unknown exception", m_qa.scenario_id, function);
        m_qa.requested = false;
        xray::engine::GetConsole()->Execute("flush");
        xray::engine::GetConsole()->Execute("quit");
    }
}

CLevel::~CLevel()
{
    ZoneScoped;

    if (g_pGamePersistent)
        GamePersistent().WaitPendingSave(false);

    xr_delete(g_player_hud);
    xr_delete(pHUD);
    Msg("- Destroying level");
    xray::engine::GetEngine().Event.Handler_Detach(eEntitySpawn, this);
    xray::engine::GetEngine().Event.Handler_Detach(eEnvironment, this);
    xray::engine::GetEngine().Event.Handler_Detach(eChangeTrack, this);
    xray::engine::GetEngine().Event.Handler_Detach(eDemoPlay, this);
    xray::engine::GetEngine().Event.Handler_Detach(eChangeRP, this);
    if (physics_world())
    {
        destroy_physics_world();
    }
    // destroy PSs
    for (auto& ps : m_StaticParticles)
        CParticlesObject::Destroy(ps);
    m_StaticParticles.clear();
    // Unload sounds
    // unload prefetched sounds
    sound_registry.clear();
    // unload static sounds
    for (auto& sound : static_Sounds)
    {
        sound->destroy();
        xr_delete(sound);
    }
    static_Sounds.clear();
    xr_delete(m_level_sound_manager);
    xr_delete(m_space_restriction_manager);
    xr_delete(m_seniority_hierarchy_holder);
    xr_delete(m_client_spawn_manager);
    xr_delete(m_autosave_manager);
#ifdef DEBUG
    xr_delete(levelGraphDebugRender);
    xr_delete(m_debug_renderer);
    ObjectSpace.SetDebugRender(nullptr);
    xr_delete(m_object_space_render);
#endif
    xray::engine::Runtime().script_engine->remove_script_process(ScriptProcessor::Level);
    xr_delete(game);
    xr_delete(game_events);
    xr_delete(m_pBulletManager);
    xr_delete(pStatGraphR);
    xr_delete(pStatGraphS);
    xr_delete(m_ph_commander);
    xr_delete(m_ph_commander_scripts);
    pObjects4CrPr.clear();
    pActors4CrPr.clear();
    ai().unload();
#ifdef DEBUG
    xr_delete(m_level_debug);
#endif
    xr_delete(m_map_manager);
    delete_data(m_game_task_manager);
    // here we clean default trade params
    // because they should be new for each saved/loaded game
    // and I didn't find better place to put this code in
    // XXX nitrocaster: find better place for this clean()
    CTradeParameters::clean();
    if (g_tutorial && g_tutorial->m_pStoredInputReceiver == this)
        g_tutorial->m_pStoredInputReceiver = nullptr;
    if (g_tutorial2 && g_tutorial2->m_pStoredInputReceiver == this)
        g_tutorial2->m_pStoredInputReceiver = nullptr;
    if (IsDemoPlay())
    {
        StopPlayDemo();
        if (m_reader)
        {
            FS.r_close(m_reader);
            m_reader = nullptr;
        }
    }
    xr_delete(m_msg_filter);
    xr_delete(m_demoplay_control);
    xr_delete(m_demo_info);
    if (IsDemoSave())
    {
        StopSaveDemo();
    }
}

shared_str CLevel::name() const
{
    return map_data.m_name;
}
void CLevel::GetLevelInfo(CServerInfo* si)
{
    if (Server && game)
    {
        Server->GetServerInfo(si);
    }
}

void CLevel::PrefetchSound(LPCSTR name)
{
    // preprocess sound name
    string_path tmp;
    xr_strcpy(tmp, name);
    xr_strlwr(tmp);
    if (strext(tmp))
        *strext(tmp) = 0;
    shared_str snd_name = tmp;
    // find in registry
    auto it = sound_registry.find(snd_name);
    // if find failed - preload sound
    if (it == sound_registry.end())
        sound_registry[snd_name].create(snd_name.c_str(), st_Effect, sg_SourceType);
}

// Game interface ////////////////////////////////////////////////////
int CLevel::get_RPID(LPCSTR /**name**/)
{
    /*
    // Gain access to string
    LPCSTR	params = pLevel->r_string("respawn_point",name);
    if (0==params)	return -1;

    // Read data
    Fvector4	pos;
    int			team;
    sscanf		(params,"%f,%f,%f,%d,%f",&pos.x,&pos.y,&pos.z,&team,&pos.w); pos.y += 0.1f;

    // Search respawn point
    svector<Fvector4,maxRP>	&rp = Level().get_team(team).RespawnPoints;
    for (int i=0; i<(int)(rp.size()); ++i)
    if (pos.similar(rp[i],EPS_L))	return i;
    */
    return -1;
}

bool g_bDebugEvents = false;

void CLevel::cl_Process_Event(u16 dest, u16 type, NET_Packet& P)
{
    ZoneScoped;

    // Msg("--- event[%d] for [%d]",type,dest);
    IGameObject* O = Objects.net_Find(dest);
    if (0 == O)
    {
#ifdef DEBUG
        Msg("* WARNING: c_EVENT[%d] to [%d]: unknown dest", type, dest);
#endif
        return;
    }
    CGameObject* GO = smart_cast<CGameObject*>(O);
    if (!GO)
    {
#ifndef MASTER_GOLD
        Msg("! ERROR: c_EVENT[%d] : non-game-object", dest);
#endif
        return;
    }
    if (type != GE_DESTROY_REJECT)
    {
        if (type == GE_DESTROY)
        {
            Game().OnDestroy(GO);
        }
        GO->OnEvent(P, type);
    }
    else
    {
        // handle GE_DESTROY_REJECT here
        u32 pos = P.r_tell();
        u16 id = P.r_u16();
        P.r_seek(pos);
        bool ok = true;
        IGameObject* D = Objects.net_Find(id);
        if (0 == D)
        {
#ifndef MASTER_GOLD
            Msg("! ERROR: c_EVENT[%d] : unknown dest", id);
#endif
            ok = false;
        }
        CGameObject* GD = smart_cast<CGameObject*>(D);
        if (!GD)
        {
#ifndef MASTER_GOLD
            Msg("! ERROR: c_EVENT[%d] : non-game-object", id);
#endif
            ok = false;
        }
        GO->OnEvent(P, GE_OWNERSHIP_REJECT);
        if (ok)
        {
            Game().OnDestroy(GD);
            GD->OnEvent(P, GE_DESTROY);
        }
    }
}

void CLevel::ProcessGameEvents()
{
    ZoneScoped;

    // Game events
    {
        NET_Packet P;
        u32 svT = timeServer() - NET_Latency;
        while (game_events->available(svT))
        {
            u16 ID, dest, type;
            game_events->get(ID, dest, type, P);
            switch (ID)
            {
            case M_SPAWN:
            {
                u16 dummy16;
                P.r_begin(dummy16);
                cl_Process_Spawn(P);
                break;
            }
            case M_EVENT:
            {
                cl_Process_Event(dest, type, P);
                break;
            }
            case M_MOVE_PLAYERS:
            {
                u8 Count = P.r_u8();
                for (u8 i = 0; i < Count; i++)
                {
                    u16 ID = P.r_u16();
                    Fvector NewPos, NewDir;
                    P.r_vec3(NewPos);
                    P.r_vec3(NewDir);
                    CActor* OActor = smart_cast<CActor*>(Objects.net_Find(ID));
                    if (0 == OActor)
                        break;
                    OActor->MoveActor(NewPos, NewDir);
                }
                NET_Packet PRespond;
                PRespond.w_begin(M_MOVE_PLAYERS_RESPOND);
                Send(PRespond, net_flags(TRUE, TRUE));
                break;
            }
            case M_STATISTIC_UPDATE:
            {
                if (GameID() != eGameIDSingle)
                    Game().m_WeaponUsageStatistic->OnUpdateRequest(&P);
                break;
            }
            case M_GAMEMESSAGE:
            {
                Game().OnGameMessage(P);
                break;
            }
            default:
            {
                VERIFY(0);
                break;
            }
            }
        }
    }
    if (OnServer() && GameID() != eGameIDSingle)
        Game().m_WeaponUsageStatistic->Send_Check_Respond();
}

void CLevel::MakeReconnect()
{
    if (!xray::engine::GetEngine().Event.Peek("KERNEL:disconnect"))
    {
        xray::engine::GetEngine().Event.Defer("KERNEL:disconnect");
        char const* server_options = nullptr;
        char const* client_options = nullptr;
        if (m_caServerOptions.c_str())
        {
            server_options = xr_strdup(m_caServerOptions.c_str());
        }
        else
        {
            server_options = xr_strdup("");
        }
        if (m_caClientOptions.c_str())
        {
            client_options = xr_strdup(m_caClientOptions.c_str());
        }
        else
        {
            client_options = xr_strdup("");
        }
        xray::engine::GetEngine().Event.Defer("KERNEL:start", size_t(server_options), size_t(client_options));
    }
}

void CLevel::OnFrame()
{
    ZoneScoped;

#ifdef DEBUG
    DBG_RenderUpdate();
#endif
    Fvector temp_vector;
    m_feel_deny.feel_touch_update(temp_vector, 0.f);
    const bool disable_crows = (GameID() != eGameIDSingle);
    if (!!psDeviceFlags.test(rsDisableObjectsAsCrows) != disable_crows)
        psDeviceFlags.set(rsDisableObjectsAsCrows, disable_crows);
    // commit events from bullet manager from prev-frame
    stats.BulletManagerCommit.Begin();
    BulletManager().CommitEvents();
    stats.BulletManagerCommit.End();
    // Client receive
    if (net_isDisconnected())
    {
        if (OnClient() && GameID() != eGameIDSingle)
        {
#ifdef DEBUG
            Msg("--- I'm disconnected, so clear all objects...");
#endif
            ClearAllObjects();
        }
        xray::engine::GetEngine().Event.Defer("kernel:disconnect");
        return;
    }
    else
    {
        stats.ClientRecv.Begin();
        ClientReceive();
        stats.ClientRecv.End();
    }
    ProcessGameEvents();
    if (m_bNeed_CrPr)
        make_NetCorrectionPrediction();
    // Run map manager synchronously on the main thread in Phase 2 to avoid racing RenderUI().
    MapManager().Update();
    if (IsGameTypeSingle() && xray::engine::GetDevice().dwPrecacheFrame == 0)
    {
        // XXX nitrocaster: was enabled in x-ray 1.5; to be restored or removed
        // if (g_mt_config.test(mtMap))
        //{
        //    Device.seqParallel.push_back(fastdelegate::FastDelegate0<>(
        //    m_game_task_manager,&CGameTaskManager::UpdateTasks));
        //}
        // else
        GameTaskManager().UpdateTasks();
    }
    // Inherited update
    inherited::OnFrame();
    // Draw client/server stats
    if (psDeviceFlags.test(rsStatistic))
    {
        IUIFont* F = UI().Font().pFontDI;
        if (!psNET_direct_connect)
        {
            if (IsServer())
            {
                const IServerStatistic* S = Server->GetStatistic();
                F->SetHeightI(0.015f);
                F->OutSetI(0.0f, 0.5f);
                F->SetColor(color_xrgb(0, 255, 0));
                F->OutNext("IN:  %4d/%4d (%2.1f%%)", S->bytes_in_real, S->bytes_in,
                           100.f * float(S->bytes_in_real) / float(S->bytes_in));
                F->OutNext("OUT: %4d/%4d (%2.1f%%)", S->bytes_out_real, S->bytes_out,
                           100.f * float(S->bytes_out_real) / float(S->bytes_out));
                F->OutNext("client_2_sever ping: %d", net_Statistic.getPing());
                F->OutNext("SPS/Sended : %4d/%4d", S->dwBytesPerSec, S->dwBytesSended);
                F->OutNext("sv_urate/cl_urate : %4d/%4d", psNET_ServerUpdate, psNET_ClientUpdate);
                F->SetColor(color_xrgb(255, 255, 255));
                struct net_stats_functor
                {
                    xrServer* m_server;
                    IUIFont* F;
                    void operator()(IClient* C)
                    {
                        m_server->UpdateClientStatistic(C);
                        F->OutNext("0x%08x: P(%d), BPS(%2.1fK), MRR(%2d), MSR(%2d), Retried(%2d), Blocked(%2d)",
                                   // Server->game->get_option_s(*C->Name,"name",*C->Name),
                                   C->ID.value(), C->stats.getPing(),
                                   float(C->stats.getBPS()), // /1024,
                                   C->stats.getMPS_Receive(), C->stats.getMPS_Send(), C->stats.getRetriedCount(),
                                   C->stats.dwTimesBlocked);
                    }
                };
                net_stats_functor tmp_functor;
                tmp_functor.m_server = Server;
                tmp_functor.F = F;
                Server->ForEachClientDo(tmp_functor);
            }
            if (IsClient())
            {
                IPureClient::UpdateStatistic();
                F->SetHeightI(0.015f);
                F->OutSetI(0.0f, 0.5f);
                F->SetColor(color_xrgb(0, 255, 0));
                F->OutNext("client_2_sever ping: %d", net_Statistic.getPing());
                F->OutNext("sv_urate/cl_urate : %4d/%4d", psNET_ServerUpdate, psNET_ClientUpdate);
                F->SetColor(color_xrgb(255, 255, 255));
                F->OutNext("BReceivedPs(%2d), BSendedPs(%2d), Retried(%2d), Blocked(%2d)",
                           net_Statistic.getReceivedPerSec(), net_Statistic.getSendedPerSec(),
                           net_Statistic.getRetriedCount(), net_Statistic.dwTimesBlocked);
#ifdef DEBUG
                if (!pStatGraphR)
                {
                    pStatGraphR = xr_new<CStatGraph>();
                    pStatGraphR->SetRect(50, 700, 300, 68, 0xff000000, 0xff000000);
                    // m_stat_graph->SetGrid(0, 0.0f, 10, 1.0f, 0xff808080, 0xffffffff);
                    pStatGraphR->SetMinMax(0.0f, 65536.0f, 1000);
                    pStatGraphR->SetStyle(CStatGraph::stBarLine);
                    pStatGraphR->AppendSubGraph(CStatGraph::stBarLine);
                }
                pStatGraphR->AppendItem(float(net_Statistic.getBPS()), 0xff00ff00, 0);
                F->OutSet(20.f, 700.f);
                F->OutNext("64 KBS");
#endif
            }
        }
    }
    else
    {
#ifdef DEBUG
        if (pStatGraphR)
            xr_delete(pStatGraphR);
#endif
    }
    g_pGamePersistent->Environment().SetGameTime(GetEnvironmentGameDayTimeSec(), game->GetEnvironmentGameTimeFactor());
    if (g_pGamePersistent)
        GamePersistent().DrainPendingSaveCallbacks();
    xray::engine::Runtime().script_engine->script_process(ScriptProcessor::Level)->update();
    if (m_golden.requested)
        GoldenAutotestUpdate();
    if (m_qa.requested)
        QaAutotestUpdate();
    m_ph_commander->update();
    m_ph_commander_scripts->update();
    stats.BulletManagerCommit.Begin();
    BulletManager().CommitRenderSet();
    stats.BulletManagerCommit.End();
    // Update static sounds synchronously on the main thread in Phase 2
    // to avoid racing CRenderDevice::dwPrecacheFrame decrements in RenderEnd().
    R_ASSERT(m_level_sound_manager);
    m_level_sound_manager->Update();

    // Run LUA-GC-STEP synchronously on the main thread in Phase 2.
    script_gc();
    if (pStatGraphR)
    {
        static float fRPC_Mult = 10.0f;
        static float fRPS_Mult = 1.0f;
        pStatGraphR->AppendItem(float(m_dwRPC) * fRPC_Mult, 0xffff0000, 1);
        pStatGraphR->AppendItem(float(m_dwRPS) * fRPS_Mult, 0xff00ff00, 0);
    }
}

int psLUA_GCSTEP = 100; // 10
int psLUA_GCTIMEOUT = 1000;

u32 ps_lua_gc_method = 1;

void CLevel::script_gc()
{
    ZoneScoped;
    if (ps_lua_gc_method == 0)
        return;

    AIStats.LuaGC.Begin();

    lua_State* const L = xray::engine::Runtime().script_engine->lua();
    const int cur_kb = lua_gc(L, LUA_GCCOUNT, 0);
    if (m_gc_last_kb <= 0)
        m_gc_last_kb = cur_kb;

    ++m_gc_frames_since_step;
    const bool heap_growth_trigger = (cur_kb - m_gc_last_kb) >= 8192;
    const bool frame_cap_trigger = m_gc_frames_since_step >= 8u;
    const bool anti_starvation = heap_growth_trigger || frame_cap_trigger;

    const u64 slack_ns = xray::engine::GetDevice().GetFrameSlackNs();
    const double slack_ms = static_cast<double>(slack_ns) * 1e-6;

    int step_budget = 0;
    int timeout_budget = 0;

    if (slack_ms >= 0.5)
    {
        const double scale = std::clamp(slack_ms / 4.0, 0.25, 2.0);
        step_budget = std::max(1, static_cast<int>(static_cast<double>(psLUA_GCSTEP) * scale));
        timeout_budget = std::clamp(static_cast<int>(slack_ns / 2000ULL), 250, psLUA_GCTIMEOUT);
    }
    else if (anti_starvation)
    {
        step_budget = std::max(1, psLUA_GCSTEP / 2);
        timeout_budget = std::min(psLUA_GCTIMEOUT, 500);
    }

    if (step_budget > 0)
    {
        switch (ps_lua_gc_method)
        {
        case 2:
            if (lua_gc(L, LUA_GCTIMEOUT, timeout_budget) >= 0)
                break;
            // LUA_GCTIMEOUT is unsupported, fallback to LUA_GCSTEP
            [[fallthrough]];

        default:
            ps_lua_gc_method = 1;
            [[fallthrough]];

        case 1:
            lua_gc(L, LUA_GCSTEP, step_budget);
            break;
        }
        m_gc_frames_since_step = 0;
        m_gc_last_kb = lua_gc(L, LUA_GCCOUNT, 0);
    }

    AIStats.LuaGC.End();
}

#ifdef DEBUG_PRECISE_PATH
void test_precise_path();
#endif

#ifdef DEBUG
extern Flags32 dbg_net_Draw_Flags;
#endif

void CLevel::OnRender()
{
    ZoneScoped;

    xray::engine::Runtime().render->BeforeWorldRender(); //--#SM+#-- +SecondVP+

#ifdef DEBUG
    CAI_Stalker* stalker = smart_cast<CAI_Stalker*>(Level().CurrentEntity());
    if (stalker)
        stalker->ShouldProcessOnRender(true);
#endif

    inherited::OnRender();
    if (!game)
        return;
    Game().OnRender();
    // Device.Statistic->TEST1.Begin();
    BulletManager().Render();
    // Device.Statistic->TEST1.End();

    xray::engine::Runtime().render->AfterWorldRender(); //--#SM+#-- +SecondVP+
    WorldRendered(true);

    if (!xray::engine::GetDevice().IsAnselActive)
        HUD().RenderUI();

#ifdef DEBUG
    physics_world()->OnRender();
#endif
#ifdef DEBUG
    if (ai().get_level_graph())
        levelGraphDebugRender->Render(ai().game_graph(), ai().level_graph());
#ifdef DEBUG_PRECISE_PATH
    test_precise_path();
#endif
    if (stalker)
    {
        stalker->OnRender();
        stalker->ShouldProcessOnRender(false);
    }
    if (bDebug)
    {
        for (u32 I = 0; I < Level().Objects.o_count(); I++)
        {
            IGameObject* _O = Level().Objects.o_get_by_iterator(I);
            CAI_Stalker* stalker = smart_cast<CAI_Stalker*>(_O);
            if (stalker)
                stalker->OnRender();
            CCustomMonster* monster = smart_cast<CCustomMonster*>(_O);
            if (monster)
                monster->OnRender();
            CPhysicObject* physic_object = smart_cast<CPhysicObject*>(_O);
            if (physic_object)
                physic_object->OnRender();
            CSpaceRestrictor* space_restrictor = smart_cast<CSpaceRestrictor*>(_O);
            if (space_restrictor)
                space_restrictor->OnRender();
            CClimableObject* climable = smart_cast<CClimableObject*>(_O);
            if (climable)
                climable->OnRender();
            CTeamBaseZone* team_base_zone = smart_cast<CTeamBaseZone*>(_O);
            if (team_base_zone)
                team_base_zone->OnRender();
            if (GameID() != eGameIDSingle)
            {
                CInventoryItem* pIItem = smart_cast<CInventoryItem*>(_O);
                if (pIItem)
                    pIItem->OnRender();
            }
            if (dbg_net_Draw_Flags.test(dbg_draw_skeleton)) // draw skeleton
            {
                CGameObject* pGO = smart_cast<CGameObject*>(_O);
                if (pGO && pGO != Level().CurrentViewEntity() && !pGO->H_Parent())
                {
                    if (pGO->Position().distance_to_sqr(xray::engine::GetDevice().vCameraPosition) < 400.0f)
                    {
                        pGO->dbg_DrawSkeleton();
                    }
                }
            }
        }
        //  [7/5/2005]
        if (Server && Server->GetGameState())
            Server->GetGameState()->OnRender();
        //  [7/5/2005]
        ObjectSpace.dbgRender();
        UI().Font().pFontStat->OutSet(170, 630);
        UI().Font().pFontStat->SetHeight(16.0f);
        UI().Font().pFontStat->SetColor(0xffff0000);
        if (Server)
            UI().Font().pFontStat->OutNext("Client Objects:      [%d]", Server->GetEntitiesNum());
        UI().Font().pFontStat->OutNext("Server Objects:      [%d]", Objects.o_count());
        UI().Font().pFontStat->OutNext("Interpolation Steps: [%d]", Level().GetInterpolationSteps());
        if (Server)
        {
            UI().Font().pFontStat->OutNext("Server updates size: [%d]", Server->GetLastUpdatesSize());
        }
        UI().Font().pFontStat->SetHeight(8.0f);
    }
#endif

#ifdef DEBUG
    if (bDebug)
    {
        DBG().draw_object_info();
        DBG().draw_text();
        DBG().draw_level_info();
    }
    debug_renderer().render();
    DBG().draw_debug_text();
    if (psAI_Flags.is(aiVision))
    {
        for (u32 I = 0; I < Level().Objects.o_count(); I++)
        {
            IGameObject* object = Objects.o_get_by_iterator(I);
            CAI_Stalker* stalker = smart_cast<CAI_Stalker*>(object);
            if (!stalker)
                continue;
            stalker->dbg_draw_vision();
        }
    }

    if (psAI_Flags.test(aiDrawVisibilityRays))
    {
        for (u32 I = 0; I < Level().Objects.o_count(); I++)
        {
            IGameObject* object = Objects.o_get_by_iterator(I);
            CAI_Stalker* stalker = smart_cast<CAI_Stalker*>(object);
            if (!stalker)
                continue;
            stalker->dbg_draw_visibility_rays();
        }
    }
#endif
}

void CLevel::OnEvent(EVENT E, u64 P1, u64 /**P2**/)
{
    ZoneScoped;

    if (E == eEntitySpawn)
    {
        char Name[128];
        Name[0] = 0;
        sscanf(LPCSTR(P1), "%s", Name);
        Level().g_cl_Spawn(Name, 0xff, M_SPAWN_OBJECT_LOCAL, Fvector().set(0, 0, 0));
    }
    else if (E == eChangeRP && P1)
    {
    }
    else if (E == eDemoPlay && P1)
    {
        char* name = (char*)P1;
        string_path RealName;
        xr_strcpy(RealName, name);
        xr_strcat(RealName, ".xrdemo");
        Cameras().AddCamEffector(xr_new<CDemoPlay>(RealName, 1.3f, 0));
    }
    else if (E == eChangeTrack && P1)
    {
        // int id = atoi((char*)P1);
        // Environment->Music_Play(id);
    }
    else if (E == eEnvironment)
    {
        // int id=0; float s=1;
        // sscanf((char*)P1,"%d,%f",&id,&s);
        // Environment->set_EnvMode(id,s);
    }
}

void CLevel::DumpStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    inherited::DumpStatistics(font, alert);
    stats.FrameEnd();
    font.OutNext("Client:");
    font.OutNext("- receive:    %2.2fms, %d", stats.ClientRecv.result, stats.ClientRecv.count);
    font.OutNext("- send:       %2.2fms, %d", stats.ClientSend.result, stats.ClientSend.count);
    font.OutNext("- int send:   %2.2fms, %d", stats.ClientSendInternal.result, stats.ClientSendInternal.count);
    font.OutNext("- bmcommit:   %2.2fms, %d", stats.BulletManagerCommit.result, stats.BulletManagerCommit.count);
    stats.FrameStart();
    if (Server)
        Server->DumpStatistics(font, alert);
    AIStats.FrameEnd();
    font.OutNext("AI think:     %2.2fms, %d", AIStats.Think.result, AIStats.Think.count);
    font.OutNext("- range:      %2.2fms, %d", AIStats.Range.result, AIStats.Range.count);
    font.OutNext("- path:       %2.2fms, %d", AIStats.Path.result, AIStats.Path.count);
    font.OutNext("- node:       %2.2fms, %d", AIStats.Node.result, AIStats.Node.count);
    font.OutNext("AI vision:    %2.2fms, %d", AIStats.Vis.result, AIStats.Vis.count);
    font.OutNext("- query:      %2.2fms", AIStats.VisQuery.result);
    font.OutNext("- rayCast:    %2.2fms", AIStats.VisRayTests.result);
    font.OutNext("LUA GC:       %d Kb, %2.2fms", lua_gc(xray::engine::Runtime().script_engine->lua(), LUA_GCCOUNT, 0),
                 AIStats.LuaGC.result);
    AIStats.FrameStart();
}

void CLevel::AddObject_To_Objects4CrPr(CGameObject* pObj)
{
    if (!pObj)
        return;
    for (CGameObject* obj : pObjects4CrPr)
    {
        if (obj == pObj)
            return;
    }
    pObjects4CrPr.push_back(pObj);
}
void CLevel::AddActor_To_Actors4CrPr(CGameObject* pActor)
{
    if (!pActor)
        return;
    if (!smart_cast<CActor*>(pActor))
        return;
    for (CGameObject* act : pActors4CrPr)
    {
        if (act == pActor)
            return;
    }
    pActors4CrPr.push_back(pActor);
}

void CLevel::RemoveObject_From_4CrPr(CGameObject* pObj)
{
    if (!pObj)
        return;
    auto objIt = std::find(pObjects4CrPr.begin(), pObjects4CrPr.end(), pObj);
    if (objIt != pObjects4CrPr.end())
    {
        pObjects4CrPr.erase(objIt);
    }
    auto aIt = std::find(pActors4CrPr.begin(), pActors4CrPr.end(), pObj);
    if (aIt != pActors4CrPr.end())
    {
        pActors4CrPr.erase(aIt);
    }
}

void CLevel::make_NetCorrectionPrediction()
{
    ZoneScoped;

    m_bNeed_CrPr = false;
    m_bIn_CrPr = true;
    u64 NumPhSteps = physics_world()->StepsNum();
    physics_world()->StepsNum() -= m_dwNumSteps;
    if (ph_console::g_bDebugDumpPhysicsStep && m_dwNumSteps > 10)
    {
        Msg("!!! TOO MANY PHYSICS STEPS FOR CORRECTION PREDICTION = %d !!!", m_dwNumSteps);
        m_dwNumSteps = 10;
    }
    physics_world()->Freeze();
    // setting UpdateData and determining number of PH steps from last received update
    for (CGameObject* obj : pObjects4CrPr)
    {
        if (!obj)
            continue;
        obj->PH_B_CrPr();
    }
    // first prediction from "delivered" to "real current" position
    // making enought PH steps to calculate current objects position based on their updated state
    for (u32 i = 0; i < m_dwNumSteps; i++)
    {
        physics_world()->Step();

        for (CGameObject* act : pActors4CrPr)
        {
            if (!act || act->CrPr_IsActivated())
                continue;
            act->PH_B_CrPr();
        }
    }
    for (CGameObject* obj : pObjects4CrPr)
    {
        if (!obj)
            continue;
        obj->PH_I_CrPr();
    }
    if (!InterpolationDisabled())
    {
        for (u32 i = 0; i < lvInterpSteps; i++) // second prediction "real current" to "future" position
        {
            physics_world()->Step();
        }
        for (CGameObject* obj : pObjects4CrPr)
        {
            if (!obj)
                continue;
            obj->PH_A_CrPr();
        }
    }
    physics_world()->UnFreeze();
    physics_world()->StepsNum() = NumPhSteps;
    m_dwNumSteps = 0;
    m_bIn_CrPr = false;
    pObjects4CrPr.clear();
    pActors4CrPr.clear();
}

u32 CLevel::GetInterpolationSteps()
{
    return lvInterpSteps;
}
void CLevel::UpdateDeltaUpd(u32 LastTime)
{
    u32 CurrentDelta = LastTime - m_dwLastNetUpdateTime;
    if (CurrentDelta < m_dwDeltaUpdate)
        CurrentDelta = iFloor(float(m_dwDeltaUpdate * 10 + CurrentDelta) / 11);
    m_dwLastNetUpdateTime = LastTime;
    m_dwDeltaUpdate = CurrentDelta;
    if (0 == g_cl_lvInterp)
        ReculcInterpolationSteps();
    else if (g_cl_lvInterp > 0)
    {
        lvInterpSteps = iCeil(g_cl_lvInterp / fixed_step);
    }
}

void CLevel::ReculcInterpolationSteps()
{
    lvInterpSteps = iFloor(float(m_dwDeltaUpdate) / (fixed_step * 1000));
    if (lvInterpSteps > 60)
        lvInterpSteps = 60;
    if (lvInterpSteps < 3)
        lvInterpSteps = 3;
}

bool CLevel::InterpolationDisabled()
{
    return g_cl_lvInterp < 0;
}
void CLevel::PhisStepsCallback(u32 Time0, u32 Time1)
{
    if (!Level().game)
        return;
    if (GameID() == eGameIDSingle)
        return;
    // #pragma todo("Oles to all: highly inefficient and slow!!!")
    //  fixed (Andy)
    /*
    for (xr_vector<IGameObject*>::iterator O=Level().Objects.objects.begin(); O!=Level().Objects.objects.end(); ++O)
    {
    if( smart_cast<CActor*>((*O)){
    CActor* pActor = smart_cast<CActor*>(*O);
    if (!pActor || pActor->Remote()) continue;
    pActor->UpdatePosStack(Time0, Time1);
    }
    };
    */
}

void CLevel::SetNumCrSteps(u32 NumSteps)
{
    m_bNeed_CrPr = true;
    if (m_dwNumSteps > NumSteps)
        return;
    m_dwNumSteps = NumSteps;
    if (m_dwNumSteps > 1000000)
    {
        VERIFY(0);
    }
}

ALife::_TIME_ID CLevel::GetStartGameTime()
{
    return (game->GetStartGameTime());
}

ALife::_TIME_ID CLevel::GetGameTime()
{
    return (game->GetGameTime());
}

ALife::_TIME_ID CLevel::GetEnvironmentGameTime() const
{
    if (!game)
        return 0;
    return (game->GetEnvironmentGameTime());
}

u8 CLevel::GetDayTime()
{
    u32 dummy32, hours;
    GetGameDateTime(dummy32, dummy32, dummy32, hours, dummy32, dummy32, dummy32);
    VERIFY(hours < 256);
    return u8(hours);
}

float CLevel::GetGameDayTimeSec()
{
    return (float(s64(GetGameTime() % (24 * 60 * 60 * 1000))) / 1000.f);
}

u32 CLevel::GetGameDayTimeMS()
{
    return (u32(s64(GetGameTime() % (24 * 60 * 60 * 1000))));
}

float CLevel::GetEnvironmentGameDayTimeSec() const
{
    return (float(s64(GetEnvironmentGameTime() % (24 * 60 * 60 * 1000))) / 1000.f);
}

void CLevel::GetGameDateTime(u32& year, u32& month, u32& day, u32& hours, u32& mins, u32& secs, u32& milisecs)
{
    split_time(GetGameTime(), year, month, day, hours, mins, secs, milisecs);
}

float CLevel::GetGameTimeFactor()
{
    return game->GetGameTimeFactor();
}

void CLevel::SetGameTimeFactor(const float fTimeFactor)
{
    game->SetGameTimeFactor(fTimeFactor);
}

void CLevel::SetGameTimeFactor(ALife::_TIME_ID GameTime, const float fTimeFactor)
{
    game->SetGameTimeFactor(GameTime, fTimeFactor);
}

float CLevel::GetEnvironmentTimeFactor() const
{
    if (!game)
        return 0.0f;
    return game->GetEnvironmentGameTimeFactor();
}

void CLevel::SetEnvironmentTimeFactor(const float fTimeFactor)
{
    if (!game)
        return;
    game->SetEnvironmentGameTimeFactor(fTimeFactor);
}

void CLevel::SetEnvironmentGameTimeFactor(u64 const& GameTime, float const& fTimeFactor)
{
    if (!game)
        return;
    game->SetEnvironmentGameTimeFactor(GameTime, fTimeFactor);
}

bool CLevel::IsServer()
{
    if (!Server || IsDemoPlayStarted())
        return false;
    return true;
}

bool CLevel::IsClient()
{
    if (IsDemoPlayStarted())
        return true;
    if (Server)
        return false;
    return true;
}

void CLevel::OnAlifeSimulatorUnLoaded()
{
    MapManager().ResetStorage();
    GameTaskManager().ResetStorage();
}

void CLevel::OnAlifeSimulatorLoaded()
{
    MapManager().ResetStorage();
    GameTaskManager().ResetStorage();
    m_qa.started = false;
    if (s_level_golden_batch.initialized && s_level_golden_batch.index < s_level_golden_batch.queue.size())
    {
        m_golden.requested = true;
        m_golden.started = false;
        m_golden.has_wall_tick = false;
        m_golden.last_tick_frame = u32(-1);
        m_golden.last_wall_tick = {};
        xr_strcpy(m_golden.mode, s_level_golden_batch.mode);
        xr_strcpy(m_golden.scene_id, s_level_golden_batch.queue[s_level_golden_batch.index].c_str());
        xr_strcpy(m_golden.phase, s_level_golden_batch.phase);
    }
}

void CLevel::OnSessionTerminate(pcstr reason)
{
    MainMenu()->OnSessionTerminate(reason);
}
u32 GameID()
{
    return Game().Type();
}
