#include "stdafx.h"
#pragma hdrstop

#include "IGame_Persistent.h"
#include "GameFont.h"
#include "ILoadingScreen.h"
#include "PerformanceAlert.hpp"
#include "StringTable/StringTable.h"
#include "cdb/xrCDB.h"
#include "core/Threading/TaskManager.hpp"
#include "xrScriptEngine/script_engine.hpp"

#ifndef _EDITOR
#include "Environment.h"
#include "IGame_Level.h"
#include "XR_IOConsole.h"
#include "Render.h"
#include "PS_instance.h"
#include "CustomHUD.h"
#endif

IGame_Persistent* g_pGamePersistent = nullptr;

namespace xray::engine
{
ScopedLoadPhaseTimer::ScopedLoadPhaseTimer(IGame_Persistent* persistent, LoadPhaseKind kind) noexcept
    : m_persistent(persistent), m_kind(kind)
{
    if (!m_persistent)
        return;
    m_start_tp = std::chrono::steady_clock::now();
    if (m_kind == LoadPhaseKind::Spawn)
    {
        m_start_load_draw_ms = m_persistent->GetLoadDrawMs();
        m_start_lua_ms = m_persistent->GetLoadLuaMs();
    }
}

ScopedLoadPhaseTimer::~ScopedLoadPhaseTimer() noexcept
{
    if (!m_persistent)
        return;
    const double wall_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_start_tp).count();
    if (m_kind == LoadPhaseKind::Spawn)
    {
        const double load_draw_delta = m_persistent->GetLoadDrawMs() - m_start_load_draw_ms;
        const double lua_delta = m_persistent->GetLoadLuaMs() - m_start_lua_ms;
        m_persistent->RecordLoadPhase(m_kind, std::max(0.0, wall_ms - load_draw_delta - lua_delta));
    }
    else
    {
        m_persistent->RecordLoadPhase(m_kind, wall_ms);
    }
}
} // namespace xray::engine

IGame_Persistent::IGame_Persistent()
{
    ZoneScoped;

    eStart = xray::engine::GetEngine().Event.Handler_Attach("KERNEL:start", this);
    eStartLoad = xray::engine::GetEngine().Event.Handler_Attach("KERNEL:load", this);
    eDisconnect = xray::engine::GetEngine().Event.Handler_Attach("KERNEL:disconnect", this);
    eStartMPDemo = xray::engine::GetEngine().Event.Handler_Attach("KERNEL:start_mp_demo", this);

    xray::engine::GetDevice().seqFrame.Add(this, REG_PRIORITY_HIGH + 1);
    xray::engine::GetDevice().seqAppActivate.Add(this);
    xray::engine::GetDevice().seqAppDeactivate.Add(this);

    pEnvironment = xr_new<CEnvironment>();

    m_pGShaderConstants = xr_new<ShadersExternalData>(); //--#SM+#--

    m_pSound = xray::engine::Runtime().sound->create_scene();
    DefaultSoundScene = m_pSound;
}

IGame_Persistent::~IGame_Persistent()
{
    ZoneScoped;

    xray::engine::Runtime().sound->destroy_scene(m_pSound);
    DefaultSoundScene = nullptr;

    xray::engine::GetDevice().seqFrame.Remove(this);
    xray::engine::GetDevice().seqAppActivate.Remove(this);
    xray::engine::GetDevice().seqAppDeactivate.Remove(this);

    xray::engine::GetEngine().Event.Handler_Detach(eDisconnect, this);
    xray::engine::GetEngine().Event.Handler_Detach(eStartLoad, this);
    xray::engine::GetEngine().Event.Handler_Detach(eStart, this);
    xray::engine::GetEngine().Event.Handler_Detach(eStartMPDemo, this);

#ifndef _EDITOR
    xr_delete(pEnvironment);
#endif
    xr_delete(m_pGShaderConstants); //--#SM+#--
}

void IGame_Persistent::OnAppActivate() {}
void IGame_Persistent::OnAppDeactivate() {}

void IGame_Persistent::OnAppStart()
{
    ZoneScoped;

    const u64 phys_bytes = QueryPhysicalMemoryBytes();
    const MemoryBudgetTier tier = ClassifyMemoryBudgetTier(phys_bytes);
    const size_t cdb_extra_bytes =
        (tier == MemoryBudgetTier::Standard16GiBPlus) ? kDefaultCdbPriorLevelBudgetBytes : 0u;
    const size_t render_budget_bytes =
        (tier == MemoryBudgetTier::Standard16GiBPlus) ? kDefaultRenderRetainedBudgetBytes : 0u;
    CDB::LevelModelCache::Instance().SetMaxExtraBytes(cdb_extra_bytes);
    if (IRender* r = xray::engine::Runtime().render)
        r->SetMemoryBudgetBytes(render_budget_bytes);
    Msg("* [mem-budget] phys=%llu MiB tier=%s cdb_extra=%zu MiB render_budget=%zu MiB",
        static_cast<unsigned long long>(phys_bytes / (1024ull * 1024ull)),
        (tier == MemoryBudgetTier::Standard16GiBPlus) ? "Standard16GiBPlus" : "Low8GiB",
        cdb_extra_bytes / (1024ull * 1024ull), render_budget_bytes / (1024ull * 1024ull));

#ifndef _EDITOR
    Environment().load();
#endif

    Level_Scan();
}

void IGame_Persistent::OnAppEnd()
{
    ZoneScoped;

#ifndef _EDITOR
    Environment().unload();
#endif
    OnGameEnd();

    for (auto& level : Levels)
    {
        xr_free(level.folder);
        xr_free(level.name);
    }
    Levels.clear();
}

void IGame_Persistent::Level_Append(pcstr folder)
{
    ZoneScoped;
    string_path N1, N2, N3, N4;

    strconcat(N1, folder, "level");
    strconcat(N2, folder, "level.ltx");
    strconcat(N3, folder, "level.geom");
    strconcat(N4, folder, "level.cform");

    if (FS.exist("$game_levels$", N1) && FS.exist("$game_levels$", N2) && FS.exist("$game_levels$", N3) &&
        FS.exist("$game_levels$", N4))
    {
        Levels.emplace_back(sLevelInfo{xr_strdup(folder), nullptr});
    }
}

void IGame_Persistent::Level_Scan()
{
    ZoneScoped;

    for (auto& level : Levels)
    {
        xr_free(level.folder);
        xr_free(level.name);
    }
    Levels.clear();

    xr_vector<char*>* folder = FS.file_list_open("$game_levels$", FS_ListFolders | FS_RootOnly);
    if (!folder)
    {
        Log("! No levels found in game data");
        return;
    }

    for (cpcstr i : *folder)
        Level_Append(i);

    FS.file_list_close(folder);
}

void gen_logo_name(string_path& dest, pcstr level_name, int num = -1)
{
    strconcat(sizeof(dest), dest, "intro" DELIMITER "intro_", level_name);

    const auto len = xr_strlen(dest);
    if (dest[len - 1] == _DELIMITER)
        dest[len - 1] = 0;

    if (num < 0)
        return;

    string16 buff;
    xr_strcat(dest, sizeof(dest), "_");
    xr_strcat(dest, sizeof(dest), xr_itoa(num + 1, buff, 10));
}

// Return true if logo exists
// Always sets the path even if logo doesn't exist
bool set_logo_path(string_path& path, pcstr levelName, int count = -1)
{
    gen_logo_name(path, levelName, count);
    string_path temp2;
    return FS.exist(temp2, "$game_textures$", path, ".dds") || FS.exist(temp2, "$level$", path, ".dds");
}

void IGame_Persistent::Level_Set(u32 id)
{
    ZoneScoped;

    if (id >= Levels.size())
        return;
    FS.get_path("$level$")->_set(Levels[id].folder);
    Level_Current = id;

    static string_path path;
    path[0] = 0;

    int count = 0;
    while (true)
    {
        if (set_logo_path(path, Levels[id].folder, count))
            count++;
        else
            break;
    }

    if (count)
    {
        const int num = ::Random.randI(count);
        gen_logo_name(path, Levels[id].folder, num);
    }
    else if (!set_logo_path(path, Levels[id].folder))
    {
        if (!set_logo_path(path, "no_start_picture"))
            path[0] = 0;
    }

    if (path[0])
        m_pLoadingScreen->SetLevelLogo(path);
}

int IGame_Persistent::Level_ID(pcstr name, pcstr ver, bool bSet)
{
    ZoneScoped;

    int result = -1;
    bool arch_res = false;

    for (CLocatorAPI::archive& A : FS.m_archives)
    {
        if (!A.hSrcFile)
        {
            cpcstr ln = A.header->r_string("header", "level_name");
            cpcstr lv = A.header->r_string("header", "level_ver");
            if (0 == xr_stricmp(ln, name) && 0 == xr_stricmp(lv, ver))
            {
                FS.LoadArchive(A);
                arch_res = true;
            }
        }
    }

    if (arch_res)
        Level_Scan();

    string256 buffer;
    strconcat(sizeof(buffer), buffer, name, DELIMITER);
    for (u32 I = 0; I < Levels.size(); ++I)
    {
        if (0 == xr_stricmp(buffer, Levels[I].folder))
        {
            result = int(I);
            break;
        }
    }

    if (bSet && result != -1)
        Level_Set(result);

    if (arch_res)
        g_pGamePersistent->OnAssetsChanged();
    return result;
}

CInifile* IGame_Persistent::GetArchiveHeader(pcstr name, pcstr ver)
{
    for (const CLocatorAPI::archive& A : FS.m_archives)
    {
        if (!A.header)
            continue;

        cpcstr ln = A.header->r_string("header", "level_name");
        cpcstr lv = A.header->r_string("header", "level_ver");
        if (0 == xr_stricmp(ln, name) && 0 == xr_stricmp(lv, ver))
        {
            return A.header;
        }
    }
    return nullptr;
}

void IGame_Persistent::OnEvent(EVENT E, u64 P1, u64 P2)
{
    ZoneScoped;

    if (E == eStart)
    {
        pstr op_server = pstr(P1);
        pstr op_client = pstr(P2);
        Level_Current = u32(-1);
        R_ASSERT(nullptr == xray::engine::GetGameLevel());
        xray::engine::GetConsole()->Execute("main_menu off");
        xray::engine::GetConsole()->Hide();
        //-----------------------------------------------------------
        PreStart(op_server);
        //-----------------------------------------------------------
        xray::engine::SetGameLevel(CreateLevel());
        R_ASSERT(xray::engine::GetGameLevel());
        LoadBegin();
        BeginGameLoadSession();
        Start(op_server);
        xray::engine::GetGameLevel()->net_Start(op_server, op_client);
        LoadEnd();
        xr_free(op_server);
        xr_free(op_client);
    }
    else if (E == eDisconnect)
    {
        const bool is_quit = xray::engine::GetEngine().Event.Peek("KERNEL:quit");
        if (xray::engine::GetInput() != nullptr && is_quit)
            xray::engine::GetInput()->GrabInput(false);

        if (is_quit)
        {
            if (IRender* r = xray::engine::Runtime().render)
            {
                r->level_SetNextName("");
                r->level_ClearRetainedCache();
            }
            CDB::LevelModelCache::Instance().Clear();
        }

        if (xray::engine::GetGameLevel())
        {
            const bool show = xray::engine::GetConsole()->bVisible;
            xray::engine::GetConsole()->Hide();
            if (TaskScheduler)
                TaskScheduler->Drain();
            xray::engine::GetGameLevel()->net_Stop();
            IGame_Level* level = xray::engine::GetGameLevel();
            DestroyLevel(level);
            xray::engine::SetGameLevel(level);
            if (show)
                xray::engine::GetConsole()->Show();

            if ((false == xray::engine::GetEngine().Event.Peek("KERNEL:quit")) &&
                (false == xray::engine::GetEngine().Event.Peek("KERNEL:start")))
            {
                xray::engine::GetConsole()->Execute("main_menu off");
                xray::engine::GetConsole()->Execute("main_menu on");
            }
        }
        Disconnect();
    }
    else if (E == eStartMPDemo)
    {
        pstr demo_file = pstr(P1);

        R_ASSERT(nullptr == xray::engine::GetGameLevel());

        xray::engine::GetConsole()->Execute("main_menu off");
        xray::engine::GetConsole()->Hide();
        xray::engine::GetDevice().Reset(false);

        xray::engine::SetGameLevel(CreateLevel());
        VERIFY(xray::engine::GetGameLevel());
        const shared_str server_options = xray::engine::GetGameLevel()->OpenDemoFile(demo_file);

        //-----------------------------------------------------------
        PreStart(server_options.c_str());
        //-----------------------------------------------------------

        LoadBegin();
        BeginGameLoadSession();
        Start(""); // server_options.c_str()); - no prefetch !
        xray::engine::GetGameLevel()->net_StartPlayDemo();
        LoadEnd();

        xr_free(demo_file);
    }
}

void IGame_Persistent::PreStart(pcstr op)
{
    ZoneScoped;

    string256 prev_type;
    params new_game_params;
    xr_strcpy(prev_type, m_game_params.m_game_type);
    new_game_params.parse_cmd_line(op);

    // change game type
    if (0 != xr_strcmp(prev_type, new_game_params.m_game_type))
    {
        OnGameEnd();
    }
}
void IGame_Persistent::Start(pcstr op)
{
    ZoneScoped;

    string256 prev_type;
    xr_strcpy(prev_type, m_game_params.m_game_type);
    m_game_params.parse_cmd_line(op);
    // change game type
    if ((0 != xr_strcmp(prev_type, m_game_params.m_game_type)))
    {
        if (*m_game_params.m_game_type)
            OnGameStart();
    }
    else
        UpdateGameType();

    {
        std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
        VERIFY(ps_destroy.empty());
    }
}

void IGame_Persistent::Disconnect()
{
    ZoneScoped;
#ifndef _EDITOR
    // clear "need to play" particles
    destroy_particles(true);
#endif
}

void IGame_Persistent::OnGameStart()
{
    ZoneScoped;
#ifndef _EDITOR
    LoadTitle("st_prefetching_objects");
    if (!strstr(Core.Params, "-noprefetch"))
        Prefetch();
#endif
}

#ifndef _EDITOR
void IGame_Persistent::Prefetch()
{
    ZoneScoped;

    BeginGameLoadSession();

    // prefetch game objects & models
    CTimer timer;
    timer.Start();
    const auto memoryBefore = Memory.mem_usage();

    Log("Loading objects...");
    {
        xray::engine::ScopedLoadPhaseTimer obj_timer(this, xray::engine::LoadPhaseKind::ObjectPrefetch);
        ObjectPool.prefetch();
    }

    Log("Loading models...");
    {
        xray::engine::ScopedLoadPhaseTimer models_timer(this, xray::engine::LoadPhaseKind::ModelsPrefetch);
        xray::engine::Runtime().render->models_Prefetch();
    }

    Log("Loading textures...");
    xray::engine::Runtime().render->ResourcesDeferredUpload();

    const auto memoryAfter = Memory.mem_usage() - memoryBefore;

    Msg("* [prefetch] time:   %d ms", timer.GetElapsed_ms());
    Msg("* [prefetch] memory: %d Kb", memoryAfter / 1024);
}
#endif

void IGame_Persistent::OnGameEnd()
{
    ZoneScoped;

#ifndef _EDITOR
    ObjectPool.clear();
    if (IRender* r = xray::engine::Runtime().render)
    {
        r->level_SetNextName("");
        r->level_ClearRetainedCache();
        r->ResourcesDestroyNecessaryTextures();
        r->models_Clear(true);
    }
    CDB::LevelModelCache::Instance().Clear();
#endif
}

void IGame_Persistent::LoadBegin()
{
    if (ll_dwReference.fetch_add(1u, std::memory_order_acq_rel) == 0u)
    {
        loaded = false;
        phase_timer.Start();
        load_stage = 0;
        max_load_stage = 0;
        m_load_stats = xray::engine::LoadStatsSnapshot{};
        m_load_stats_pending = true;
        m_has_level_load_work = false;
        m_last_updated_progress_pct = 0;
        m_load_wall_start = std::chrono::steady_clock::now();
        m_load_draw_throttle.Reset();
        if (IRender* r = xray::engine::Runtime().render)
            r->ResetLoadStats();
    }
}

void IGame_Persistent::LoadEnd()
{
    const u32 prev = ll_dwReference.fetch_sub(1u, std::memory_order_acq_rel);
    VERIFY(prev > 0u);
    if (prev == 1u)
    {
        Msg("* phase time: %d ms", phase_timer.GetElapsed_ms());
        Msg("* phase cmem: %d K", Memory.mem_usage() / 1024);
        xray::engine::GetConsole()->Execute("stat_memory");
        EnsureFinalLoadingFrameDrawn();
        EmitLoadStatsIfPending();
        loaded = true;
    }
}

void IGame_Persistent::BeginGameLoadSession() noexcept
{
    m_has_level_load_work = true;
}

bool IGame_Persistent::IsLevelLoadSessionActive() const noexcept
{
    return m_load_stats_pending && m_has_level_load_work && !loaded;
}

void IGame_Persistent::RecordLoadPhase(xray::engine::LoadPhaseKind phase, double ms) noexcept
{
    if (!IsLevelLoadSessionActive() || ms <= 0.0)
        return;

    using xray::engine::LoadPhaseKind;
    switch (phase)
    {
    case LoadPhaseKind::Cdb:
        m_load_stats.cdb_ms += ms;
        break;
    case LoadPhaseKind::Spawn:
        m_load_stats.spawn_ms += ms;
        break;
    case LoadPhaseKind::Lua:
        m_load_stats.lua_ms += ms;
        break;
    case LoadPhaseKind::ObjectPrefetch:
        m_load_stats.obj_prefetch_ms += ms;
        break;
    case LoadPhaseKind::ModelsPrefetch:
        m_load_stats.models_prefetch_ms += ms;
        break;
    }
}

int IGame_Persistent::CurrentProgressPct() const noexcept
{
    if (max_load_stage <= 0)
        return 0;
    const int clamped_stage = std::min(load_stage, max_load_stage);
    return std::clamp((clamped_stage * 100) / max_load_stage, 0, 100);
}

void IGame_Persistent::MarkFinalLoadingFrameDrawn() noexcept
{
    if (m_last_updated_progress_pct >= 100)
        m_load_draw_throttle.MarkFinalDrawn();
}

void IGame_Persistent::EmitLoadStatsIfPending()
{
    if (!m_load_stats_pending)
        return;
    m_load_stats_pending = false;
    if (!m_has_level_load_work)
        return;

    m_load_stats.vfs_ms = xr_FS ? FS.GetInitTimeMs() : 0.0;
    if (IRender* r = xray::engine::Runtime().render)
    {
        const xray::render::RenderLoadStats rstats = r->GetLoadStats();
        m_load_stats.xsgc_read_ms = rstats.shader_cache_read_ms;
        m_load_stats.xsgc_compile_ms = rstats.shader_compile_ms;
        m_load_stats.xsgc_hits = rstats.shader_cache_hits;
        m_load_stats.xsgc_misses = rstats.shader_cache_misses;
        m_load_stats.upload_cpu_ms = rstats.deferred_upload_cpu_ms;
        m_load_stats.upload_gpu_ms = rstats.deferred_upload_gpu_ms;
        m_load_stats.textures_uploaded = rstats.textures_uploaded;
    }
    m_load_stats.total_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_load_wall_start).count();

    const xr_string line = xray::engine::FormatLoadStatsLine(m_load_stats);
    Log(line.c_str());
}

void IGame_Persistent::LoadTitle(pcstr ls_title, bool change_tip, shared_str map_name)
{
    ZoneScoped;

    if (m_pLoadingScreen)
    {
        if (ls_title)
        {
            string256 buff;
            xr_sprintf(buff, "%s%s", StringTable().translate(ls_title).c_str(), "...");
            m_pLoadingScreen->SetStageTitle(buff);
        }
        else if (!change_tip)
            m_pLoadingScreen->SetStageTitle("");
    }

    if (change_tip)
    {
        ZoneScopedN("Change tip");

        bool noTips = false;
        string512 buff;
        u8 tip_num{};
        const bool is_single = !xr_strcmp(m_game_params.m_game_type, "single");
        {
            xray::engine::ScopedLoadPhaseTimer lua_timer(this, xray::engine::LoadPhaseKind::Lua);
            luabind::functor<u8> m_functor;
            if (is_single)
            {
                if (xray::engine::Runtime().script_engine->functor("loadscreen.get_tip_number", m_functor))
                    tip_num = m_functor(map_name.c_str());
                else
                    noTips = true;
            }
            else
            {
                if (xray::engine::Runtime().script_engine->functor("loadscreen.get_mp_tip_number", m_functor))
                    tip_num = m_functor(map_name.c_str());
                else
                    noTips = true;
            }
        }
        if (noTips)
            return;

        xr_sprintf(buff, "%s%d:", StringTable().translate("ls_tip_number").c_str(), tip_num);
        const shared_str tmp = buff;

        if (is_single)
            xr_sprintf(buff, "ls_tip_%d", tip_num);
        else
            xr_sprintf(buff, "ls_mp_tip_%d", tip_num);

        if (m_pLoadingScreen)
        {
            m_pLoadingScreen->SetStageTip(StringTable().translate("ls_header").c_str(), tmp.c_str(),
                                          StringTable().translate(buff).c_str());
        }
    }

    LoadStage();
}

void IGame_Persistent::LoadStage(bool draw /*= true*/)
{
    VERIFY(ll_dwReference.load(std::memory_order_acquire) != 0u);
    if (!load_screen_renderer.IsActive())
    {
        Msg("* phase time: %d ms", phase_timer.GetElapsed_ms());
        Msg("* phase cmem: %d K", Memory.mem_usage() / 1024);
        phase_timer.Start();
    }

    if (GameType() == 1 && !xr_strcmp(m_game_params.m_alife, "alife"))
        max_load_stage = 18;
    else
        max_load_stage = 14;

    const int clamped_stage = (max_load_stage > 0) ? std::min(load_stage, max_load_stage) : load_stage;
    const int progress_pct = (max_load_stage > 0) ? std::clamp((clamped_stage * 100) / max_load_stage, 0, 100) : 100;
    if (m_pLoadingScreen)
    {
        m_pLoadingScreen->Show(true);
        m_pLoadingScreen->Update(clamped_stage, max_load_stage);
    }
    m_last_updated_progress_pct = progress_pct;

    if (draw)
        LoadDrawImpl(false, progress_pct);
    ++load_stage;
}

void IGame_Persistent::LoadDraw() const
{
    LoadDrawImpl(false, m_last_updated_progress_pct);
}

void IGame_Persistent::LoadDrawImpl(bool force, int progress_pct) const
{
    if (loaded)
        return;

    if (!m_load_draw_throttle.ShouldDraw(std::chrono::steady_clock::now(), progress_pct, force))
    {
        ++m_load_stats.load_draw_skipped;
        return;
    }

    const auto draw_start = std::chrono::steady_clock::now();
    xray::engine::GetDevice().dwFrame += 1;

    if (xray::engine::GetDevice().RenderBegin())
    {
        load_draw_internal();
        xray::engine::GetDevice().RenderEnd();
    }

    const double draw_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - draw_start).count();
    m_load_stats.load_draw_ms += draw_ms;
    ++m_load_stats.load_draw_calls;
}

void IGame_Persistent::EnsureFinalLoadingFrameDrawn() const
{
    if (!m_load_draw_throttle.HasDrawnFinal() && m_has_level_load_work && m_pLoadingScreen &&
        m_pLoadingScreen->IsShown())
    {
        m_pLoadingScreen->Update(max_load_stage, max_load_stage);
        m_last_updated_progress_pct = 100;
        LoadDrawImpl(true, 100);
    }
}

void IGame_Persistent::load_draw_internal() const
{
    if (m_pLoadingScreen)
        m_pLoadingScreen->Draw();
}

void IGame_Persistent::ShowLoadingScreen(bool show) const
{
    if (m_pLoadingScreen)
        m_pLoadingScreen->Show(show);
}

void IGame_Persistent::ps_register(CPS_Instance* psi)
{
    std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
    ps_active.insert(psi);
}

void IGame_Persistent::ps_unregister(CPS_Instance* psi)
{
    std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
    auto it = ps_active.find(psi);
    VERIFY(it != ps_active.end());
    ps_active.erase(it);

    [[maybe_unused]] auto it2 = std::find(ps_destroy.begin(), ps_destroy.end(), psi);
    VERIFY(it2 == ps_destroy.end());
}

void IGame_Persistent::ps_schedule_destroy(CPS_Instance* psi)
{
    std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
    ps_destroy.push_back(psi);
}

void IGame_Persistent::ps_schedule_play(CPS_Instance* psi)
{
    std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
    ps_needtoplay.push_back(psi);
}

void IGame_Persistent::OnFrame()
{
    ZoneScoped;

    SpatialSpace.update();
    SpatialSpacePhysic.update();

#ifndef _EDITOR
    if (!xray::engine::GetDevice().Paused() || xray::engine::GetDevice().dwPrecacheFrame)
        Environment().OnFrame();

    xr_vector<CPS_Instance*> need_to_play;
    {
        std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
        stats.Starting = ps_needtoplay.size();
        stats.Active = ps_active.size();
        stats.Destroying = ps_destroy.size();
        need_to_play.swap(ps_needtoplay);
    }
    // Play req particle systems (preserve LIFO pop order outside m_particles_lock)
    for (auto it = need_to_play.rbegin(); it != need_to_play.rend(); ++it)
        (*it)->Play(false);

    // Destroy inactive particle systems outside m_particles_lock so destructors can unregister cleanly
    for (;;)
    {
        CPS_Instance* psi = nullptr;
        bool locked = false;
        {
            std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
            if (ps_destroy.empty())
                break;
            psi = ps_destroy.back();
            VERIFY(psi);
            if (psi->Locked())
                locked = true;
            else
                ps_destroy.pop_back();
        }
        if (locked)
        {
            Log("--locked");
            break;
        }
        psi->PSI_internal_delete();
    }
#endif
}

void IGame_Persistent::destroy_particles(const bool& all_particles)
{
    ZoneScoped;

#ifndef _EDITOR
    {
        std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
        ps_needtoplay.clear();
    }

    for (;;)
    {
        CPS_Instance* psi = nullptr;
        {
            std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
            if (ps_destroy.empty())
                break;
            psi = ps_destroy.back();
            VERIFY(psi);
            VERIFY(!psi->Locked());
            ps_destroy.pop_back();
        }
        psi->PSI_internal_delete();
    }

    // delete active particles
    if (all_particles)
    {
        for (;;)
        {
            CPS_Instance* psi = nullptr;
            {
                std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
                if (ps_active.empty())
                    break;
                psi = *ps_active.begin();
            }
            psi->PSI_internal_delete();
        }
    }
    else
    {
        xr_vector<CPS_Instance*> to_delete;
        {
            std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
            to_delete.reserve(ps_active.size());
            for (CPS_Instance* object : ps_active)
            {
                if (object->destroy_on_game_load())
                    to_delete.push_back(object);
            }
        }
        for (CPS_Instance* object : to_delete)
            object->PSI_internal_delete();
    }

    {
        std::scoped_lock<std::recursive_mutex> lock{m_particles_lock};
        VERIFY(ps_needtoplay.empty() && ps_destroy.empty() && (!all_particles || ps_active.empty()));
    }
#endif
}

// ECO_RENDER add
bool IGame_Persistent::IsMainMenuActive() const
{
    return m_pMainMenu && m_pMainMenu->IsActive();
}

bool IGame_Persistent::MainMenuActiveOrLevelNotExist() const
{
    return !xray::engine::GetGameLevel() || IsMainMenuActive();
}

void IGame_Persistent::OnAssetsChanged()
{
#ifndef _EDITOR
    xray::engine::Runtime().render->OnAssetsChanged();
#endif
}

void IGame_Persistent::DumpStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    // XXX: move to particle engine
    stats.FrameEnd();
    font.OutNext("Particles:");
    font.OutNext("- starting:   %u", stats.Starting);
    font.OutNext("- active:     %u", stats.Active);
    font.OutNext("- destroying: %u", stats.Destroying);
    stats.FrameStart();
}
