#include "pch_script.h"
#include "GamePersistent.h"
#include "xrCore/FMesh.hpp"
#include "xrEngine/XR_IOConsole.h"
#include "materials/GameMtlLib.h"
#include "GameMtlMedia.h"
#include "Include/xrRender/Kinematics.h"
#include "xrEngine/profiler.h"
#include "MainMenu.h"
#include "xrUICore/Cursor/UICursor.h"
#include "game_base_space.h"
#include "Level.h"
#include "ParticlesObject.h"
#include "game_base_space.h"
#include "stalker_animation_data_storage.h"
#include "stalker_velocity_holder.h"

#include "ActorEffector.h"
#include "Actor.h"
#include "Spectator.h"

#include "xrUICore/XML/UITextureMaster.h"

#include "ai_space.h"

#include "holder_custom.h"
#include "game_cl_base.h"
#include "xrServer_Objects_ALife_Monsters.h"
#include "xrServer_Object_Base.h"
#include "ui/UIGameTutorial.h"
#include "xrEngine/GameFont.h"
#include "xrEngine/PerformanceAlert.hpp"
#include "xrEngine/xr_input.h"
#include "ui/UILoadingScreen.h"
#include "xrCore/Compression/rt_compressor.h"
#include "xrCore/Threading/TaskManager.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>

#include "xrPhysics/IPHWorld.h"

#ifndef MASTER_GOLD
#include "CustomMonster.h"
#endif // MASTER_GOLD

#ifndef _EDITOR
#include "ai_debug.h"
#endif // _EDITOR

#include "xrEngine/xr_level_controller.h"

CGamePersistent::CGamePersistent()
{
    ZoneScoped;

    m_game_params.m_e_game_type = eGameIDNoGame;

    ambient_sound_next_time.reserve(32);

    m_intro_event.bind(this, &CGamePersistent::start_logo_intro);

    if ((0 != strstr(Core.Params, "-demomode ")))
    {
        string256 fname;
        cpcstr name = strstr(Core.Params, "-demomode ") + 10;
        sscanf(name, "%s", fname);
        R_ASSERT2(fname[0], "Missing filename for 'demomode'");
        Msg("- playing in demo mode '%s'", fname);
        pDemoFile = FS.r_open(fname);
        xray::engine::GetDevice().seqFrame.Add(this);
        eDemoStart = xray::engine::GetEngine().Event.Handler_Attach("GAME:demo", this);
    }

    eQuickLoad = xray::engine::GetEngine().Event.Handler_Attach("Game:QuickLoad", this);
    if (const Fvector3* DofValue = xray::engine::GetConsole()->GetFVectorPtr("r2_dof"))
        SetBaseDof(*DofValue);
    else
        SetBaseDof(Fvector3().set(-1.25f, 1.4f, 600.f));
}

CGamePersistent::~CGamePersistent()
{
    ZoneScoped;

    WaitPendingSave(false);
    FS.r_close(pDemoFile);
    xray::engine::GetDevice().seqFrame.Remove(this);
    xray::engine::GetEngine().Event.Handler_Detach(eDemoStart, this);
    xray::engine::GetEngine().Event.Handler_Detach(eQuickLoad, this);
}

void CGamePersistent::EnqueueAsyncSave(xr_vector<u8> snapshot_bytes, u32 source_count, u32 alife_version,
                                       std::string vfs_target, std::string os_target, std::string save_fname)
{
    m_save_coordinator.callbacks_cancelled.store(false, std::memory_order_release);

    struct AsyncSaveJob
    {
        xr_vector<u8> snapshot_bytes;
        u32 source_count{};
        u32 alife_version{};
        std::string vfs_target;
        std::string os_target;
        std::string save_fname;
    };

    auto execute_job = [](SaveOffloadCoordinator& coord, AsyncSaveJob* raw_job)
    {
        std::unique_ptr<AsyncSaveJob> job(raw_job);
        const u32 src_count = job->source_count;
        const u32 ver = job->alife_version;
        u32 dest_count = src_count > 0 ? rtc_csize(src_count) : 0u;
        xr_vector<u8> dest_data(dest_count);
        if (src_count > 0)
        {
            dest_count =
                static_cast<u32>(rtc_compress(dest_data.data(), dest_count, job->snapshot_bytes.data(), src_count));
        }

        const std::string os_tmp = job->os_target + ".tmp";
        std::FILE* f = std::fopen(os_tmp.c_str(), "wb");
        bool ok = (f != nullptr);
        if (ok)
        {
            const u32 marker = u32(-1);
            ok = std::fwrite(&marker, sizeof(marker), 1, f) == 1 && std::fwrite(&ver, sizeof(ver), 1, f) == 1 &&
                 std::fwrite(&src_count, sizeof(src_count), 1, f) == 1;
            if (ok && dest_count > 0)
                ok = std::fwrite(dest_data.data(), 1, dest_count, f) == dest_count;
            ok = (std::fflush(f) == 0) && ok;
            ok = (std::fclose(f) == 0) && ok;
        }

        std::error_code ec;
        if (ok)
        {
            std::filesystem::rename(std::filesystem::path(os_tmp), std::filesystem::path(job->os_target), ec);
            ok = !ec;
        }

        if (!ok)
        {
            std::filesystem::remove(std::filesystem::path(os_tmp), ec);
            Msg("! Cannot open savegame file '%s'", job->vfs_target.c_str());
            return;
        }

        coord.needs_saves_rescan.store(true, std::memory_order_release);

#ifdef DEBUG
        Msg("* Game %s is successfully saved to file '%s' (%u bytes compressed to %u)", job->save_fname.c_str(),
            job->vfs_target.c_str(), src_count, dest_count + 4u);
#else
        Msg("* Game %s is successfully saved to file '%s'", job->save_fname.c_str(), job->vfs_target.c_str());
#endif

        if (!coord.callbacks_cancelled.load(std::memory_order_acquire))
        {
            std::lock_guard<std::mutex> lock(coord.cb_mutex);
            if (!coord.callbacks_cancelled.load(std::memory_order_relaxed))
                coord.pending_callbacks.push_back(std::move(job->save_fname));
        }
    };

    auto* job = new AsyncSaveJob{std::move(snapshot_bytes), source_count,         alife_version,
                                 std::move(vfs_target),     std::move(os_target), std::move(save_fname)};

    if (!TaskScheduler)
    {
        execute_job(m_save_coordinator, job);
        return;
    }

    m_save_coordinator.save_in_flight.store(true, std::memory_order_release);
    TaskScheduler->AddTask(
        [this, job, execute_job]()
        {
            struct SaveGuard
            {
                SaveOffloadCoordinator& coord;
                ~SaveGuard()
                {
                    std::lock_guard<std::mutex> lock(coord.save_mutex);
                    coord.save_in_flight.store(false, std::memory_order_release);
                    coord.save_cv.notify_all();
                }
            } guard{m_save_coordinator};

            execute_job(m_save_coordinator, job);
        });
}

void CGamePersistent::WaitPendingSave(bool invoke_callbacks)
{
    while (m_save_coordinator.save_in_flight.load(std::memory_order_acquire))
    {
        if (TaskScheduler && TaskScheduler->ExecuteOneTask())
            continue;

        std::unique_lock<std::mutex> lock(m_save_coordinator.save_mutex);
        if (!m_save_coordinator.save_in_flight.load(std::memory_order_relaxed))
            break;
        m_save_coordinator.save_cv.wait_for(
            lock, std::chrono::milliseconds(1),
            [this] { return !m_save_coordinator.save_in_flight.load(std::memory_order_relaxed); });
    }

    if (m_pMainMenu)
        static_cast<CMainMenu*>(m_pMainMenu)->FlushPendingSaveScreenshot();

    if (xray::engine::Runtime().render)
        xray::engine::Runtime().render->FlushPendingIO();

    if (m_save_coordinator.needs_saves_rescan.exchange(false, std::memory_order_acq_rel) && xr_FS &&
        FS.path_exist("$game_saves$"))
    {
        if (const FS_Path* saves = FS.get_path("$game_saves$"))
            FS.rescan_path(saves->m_Path, false);
    }

    if (invoke_callbacks)
        DrainPendingSaveCallbacks();
    else
        CancelPendingSaveCallbacks();
}

void CGamePersistent::DrainPendingSaveCallbacks()
{
    if (m_save_coordinator.needs_saves_rescan.exchange(false, std::memory_order_acq_rel) && xr_FS &&
        FS.path_exist("$game_saves$"))
    {
        if (const FS_Path* saves = FS.get_path("$game_saves$"))
            FS.rescan_path(saves->m_Path, false);
    }

    xr_vector<std::string> batch;
    {
        std::lock_guard<std::mutex> lock(m_save_coordinator.cb_mutex);
        if (m_save_coordinator.pending_callbacks.empty())
            return;
        batch.swap(m_save_coordinator.pending_callbacks);
    }

    if (m_save_coordinator.callbacks_cancelled.load(std::memory_order_acquire))
        return;

    if (!ai().get_alife() || !xray::engine::Runtime().script_engine || !xray::engine::Runtime().script_engine->lua())
        return;

    for (const std::string& save_fname : batch)
    {
        luabind::functor<void> funct2;
        if (xray::engine::Runtime().script_engine->functor("alife_storage_manager.CALifeStorageManager_save", funct2))
            funct2(save_fname.c_str());
    }
}

void CGamePersistent::CancelPendingSaveCallbacks()
{
    m_save_coordinator.callbacks_cancelled.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_save_coordinator.cb_mutex);
    m_save_coordinator.pending_callbacks.clear();
}

IGame_Level* CGamePersistent::CreateLevel()
{
    return xr_new<CLevel>();
}

void CGamePersistent::DestroyLevel(IGame_Level*& lvl)
{
    xr_delete(lvl);
}

void CGamePersistent::PreStart(LPCSTR op)
{
    m_game_loaded_triggered = false;
    if (op && strstr(op, "/new"))
    {
        if (xray::engine::Runtime().render)
        {
            xray::engine::Runtime().render->level_SetNextName("");
            xray::engine::Runtime().render->level_ClearRetainedCache();
        }
    }
    inherited::PreStart(op);
}

extern void clean_game_globals();
extern void init_game_globals();

void CGamePersistent::OnAppStart()
{
    ZoneScoped;

    // load game materials
    GMLib.Load(); // XXX: not ready to be loaded in parallel. Crashes on Linux, rare crashes on Windows and bugs with
                  // water became mercury on Windows.
    GMLibMedia.Load(GMLib); // sounds and wallmarks for material pairs (L0 materials holds only names)

    // init game globals
    init_game_globals();

    xray::engine::Runtime().ui = xr_new<UICore>();
    xray::engine::Runtime().ui->Focus().RegisterDebuggable();
    m_pMainMenu = xr_new<CMainMenu>();
    m_pLoadingScreen = xr_new<UILoadingScreen>();

    inherited::OnAppStart();
}

void CGamePersistent::OnAppEnd()
{
    WaitPendingSave(false);

    if (m_pMainMenu->IsActive())
        m_pMainMenu->Activate(false);

    xr_delete(m_pLoadingScreen);
    xr_delete(m_pMainMenu);

    inherited::OnAppEnd();

    clean_game_globals();

    xr_delete(xray::engine::Runtime().ui);

    GMLibMedia.Unload(); // must release pair media before the pairs themselves
    GMLib.Unload();
}

void CGamePersistent::Start(LPCSTR op)
{
    inherited::Start(op);
}
void CGamePersistent::Disconnect()
{
    ZoneScoped;

    WaitPendingSave(false);
    m_game_loaded_triggered = false;

    // destroy ambient particles
    CParticlesObject::Destroy(ambient_particles);

    inherited::Disconnect();
    // stop all played emitters
    xray::engine::Runtime().sound->stop_emitters();
    m_game_params.m_e_game_type = eGameIDNoGame;
}

void CGamePersistent::OnGameStart()
{
    inherited::OnGameStart();
    UpdateGameType();
}

LPCSTR GameTypeToString(EGameIDs gt, bool bShort)
{
    switch (gt)
    {
    case eGameIDSingle:
        return "single";
    case eGameIDDeathmatch:
        return (bShort) ? "dm" : "deathmatch";
    case eGameIDTeamDeathmatch:
        return (bShort) ? "tdm" : "teamdeathmatch";
    case eGameIDArtefactHunt:
        return (bShort) ? "ah" : "artefacthunt";
    case eGameIDCaptureTheArtefact:
        return (bShort) ? "cta" : "capturetheartefact";
    case eGameIDDominationZone:
        return (bShort) ? "dz" : "dominationzone";
    case eGameIDTeamDominationZone:
        return (bShort) ? "tdz" : "teamdominationzone";
    default:
        return "---";
    }
}

LPCSTR GameTypeToStringEx(u32 gt, bool bShort)
{
    switch (gt)
    {
    case eGameIDTeamDeathmatch_SoC:
        gt = eGameIDTeamDeathmatch;
        break;
    case eGameIDArtefactHunt_SoC:
        gt = eGameIDArtefactHunt;
        break;
    }
    return GameTypeToString(static_cast<EGameIDs>(gt), bShort);
}

void CGamePersistent::UpdateGameType()
{
    inherited::UpdateGameType();

    m_game_params.m_e_game_type = ParseStringToGameType(m_game_params.m_game_type);

    if (m_game_params.m_e_game_type == eGameIDSingle)
        g_current_keygroup = _sp;
    else
        g_current_keygroup = _mp;
}

void CGamePersistent::OnGameEnd()
{
    inherited::OnGameEnd();

    xr_delete(g_stalker_animation_data_storage);
    xr_delete(g_stalker_velocity_holder);
}

void CGamePersistent::WeathersUpdate()
{
    ZoneScoped;

    if (xray::engine::GetGameLevel())
    {
        CActor* actor = smart_cast<CActor*>(Level().CurrentViewEntity());
        BOOL bIndoor = TRUE;
        if (actor)
            bIndoor = actor->renderable_ROS()->get_luminocity_hemi() < 0.05f;

        if (CEnvAmbient* env_amb = Environment().CurrentEnv.env_ambient)
        {
            CEnvAmbient::SSndChannelVec& vec = env_amb->get_snd_channels();

            auto I = vec.cbegin();
            const auto E = vec.cend();

            for (size_t idx = 0; I != E; ++I, ++idx)
            {
                CEnvAmbient::SSndChannel& ch = **I;

                if (ambient_sound_next_time[idx] == 0) // first
                {
                    ambient_sound_next_time[idx] =
                        xray::engine::GetDevice().dwTimeGlobal + ch.get_rnd_sound_first_time();
                }
                else if (xray::engine::GetDevice().dwTimeGlobal > ambient_sound_next_time[idx])
                {
                    ref_sound& snd = ch.get_rnd_sound();

                    Fvector pos;
                    const float angle = ::Random.randF(PI_MUL_2);
                    pos.x = _cos(angle);
                    pos.y = 0;
                    pos.z = _sin(angle);
                    pos.normalize().mul(ch.get_rnd_sound_dist()).add(xray::engine::GetDevice().vCameraPosition);
                    pos.y += 10.f;
                    snd.play_at_pos(nullptr, pos);

#ifdef DEBUG
                    if (!snd._handle() && !xray::engine::GetEngine().Sound.IsSoundEnabled())
                        continue;
#endif // DEBUG

                    VERIFY(snd._handle());
                    const u32 _length_ms = iFloor(snd.get_length_sec() * 1000.0f);
                    ambient_sound_next_time[idx] =
                        xray::engine::GetDevice().dwTimeGlobal + _length_ms + ch.get_rnd_sound_time();
                    // Msg("- Playing ambient sound channel [%s] file[%s]", ch.m_load_section.c_str(),
                    // snd._handle()->file_name());
                }
            }

            // start effect
            if ((FALSE == bIndoor) && (0 == ambient_particles) &&
                xray::engine::GetDevice().dwTimeGlobal > ambient_effect_next_time)
            {
                if (CEnvAmbient::SEffect* eff = env_amb->get_rnd_effect(); eff)
                {
                    Environment().wind_gust_factor = eff->wind_gust_factor;
                    ambient_effect_next_time = xray::engine::GetDevice().dwTimeGlobal + env_amb->get_rnd_effect_time();
                    ambient_effect_stop_time = xray::engine::GetDevice().dwTimeGlobal + eff->life_time;
                    ambient_effect_wind_start = xray::engine::GetDevice().fTimeGlobal;
                    ambient_effect_wind_in_time = xray::engine::GetDevice().fTimeGlobal + eff->wind_blast_in_time;
                    ambient_effect_wind_end = xray::engine::GetDevice().fTimeGlobal + eff->life_time / 1000.f;
                    ambient_effect_wind_out_time =
                        xray::engine::GetDevice().fTimeGlobal + eff->life_time / 1000.f + eff->wind_blast_out_time;
                    ambient_effect_wind_on = true;

                    ambient_particles = CParticlesObject::Create(eff->particles.c_str(), FALSE, false);
                    Fvector pos;
                    pos.add(xray::engine::GetDevice().vCameraPosition, eff->offset);
                    ambient_particles->play_at_pos(pos);
                    if (eff->sound._handle())
                        eff->sound.play_at_pos(0, pos);

                    Environment().wind_blast_strength_start_value = Environment().wind_strength_factor;
                    Environment().wind_blast_strength_stop_value = eff->wind_blast_strength;

                    if (Environment().wind_blast_strength_start_value == 0.f)
                    {
                        Environment().wind_blast_start_time.set(
                            0.f, eff->wind_blast_direction.x, eff->wind_blast_direction.y, eff->wind_blast_direction.z);
                    }
                    else
                    {
                        Environment().wind_blast_start_time.set(0.f, Environment().wind_blast_direction.x,
                                                                Environment().wind_blast_direction.y,
                                                                Environment().wind_blast_direction.z);
                    }
                    Environment().wind_blast_stop_time.set(0.f, eff->wind_blast_direction.x,
                                                           eff->wind_blast_direction.y, eff->wind_blast_direction.z);
                }
            }
        }
        if (xray::engine::GetDevice().fTimeGlobal >= ambient_effect_wind_start &&
            xray::engine::GetDevice().fTimeGlobal <= ambient_effect_wind_in_time && ambient_effect_wind_on)
        {
            const float delta = ambient_effect_wind_in_time - ambient_effect_wind_start;
            float t;
            if (delta != 0.f)
            {
                const float cur_in = xray::engine::GetDevice().fTimeGlobal - ambient_effect_wind_start;
                t = cur_in / delta;
            }
            else
            {
                t = 0.f;
            }
            Environment().wind_blast_current.slerp(Environment().wind_blast_start_time,
                                                   Environment().wind_blast_stop_time, t);

            Environment().wind_blast_direction.set(Environment().wind_blast_current.x,
                                                   Environment().wind_blast_current.y,
                                                   Environment().wind_blast_current.z);
            Environment().wind_strength_factor =
                Environment().wind_blast_strength_start_value +
                t * (Environment().wind_blast_strength_stop_value - Environment().wind_blast_strength_start_value);
        }

        // stop if time exceed or indoor
        if (bIndoor || xray::engine::GetDevice().dwTimeGlobal >= ambient_effect_stop_time)
        {
            if (ambient_particles)
                ambient_particles->Stop();

            Environment().wind_gust_factor = 0.f;
        }

        if (xray::engine::GetDevice().fTimeGlobal >= ambient_effect_wind_end && ambient_effect_wind_on)
        {
            Environment().wind_blast_strength_start_value = Environment().wind_strength_factor;
            Environment().wind_blast_strength_stop_value = 0.f;

            ambient_effect_wind_on = false;
        }

        if (xray::engine::GetDevice().fTimeGlobal >= ambient_effect_wind_end &&
            xray::engine::GetDevice().fTimeGlobal <= ambient_effect_wind_out_time)
        {
            const float delta = ambient_effect_wind_out_time - ambient_effect_wind_end;
            float t;
            if (delta != 0.f)
            {
                const float cur_in = xray::engine::GetDevice().fTimeGlobal - ambient_effect_wind_end;
                t = cur_in / delta;
            }
            else
            {
                t = 0.f;
            }
            Environment().wind_strength_factor =
                Environment().wind_blast_strength_start_value +
                t * (Environment().wind_blast_strength_stop_value - Environment().wind_blast_strength_start_value);
        }
        if (xray::engine::GetDevice().fTimeGlobal > ambient_effect_wind_out_time && ambient_effect_wind_out_time != 0.f)
        {
            Environment().wind_strength_factor = 0.0;
        }

        // if particles not playing - destroy
        if (ambient_particles && !ambient_particles->IsPlaying())
            CParticlesObject::Destroy(ambient_particles);
    }
}

bool allow_intro()
{
    if ((0 != strstr(Core.Params, "-nointro")))
        return false;

    return true;
}

bool allow_game_intro()
{
    // `-nogameintro` also matches the `-nogame` check in xr_3da, so autotests pass `-nointro` instead.
    return !strstr(Core.Params, "-nogameintro") && !strstr(Core.Params, "-nointro");
}

void CGamePersistent::start_logo_intro()
{
    const bool notLoadingLevel =
        xr_strlen(m_game_params.m_game_or_spawn) == 0 && xray::engine::GetGameLevel() == nullptr;
    if (!allow_intro())
    {
        m_intro_event = nullptr;
        if (notLoadingLevel)
            m_pMainMenu->Activate(true);
        return;
    }

    if (xray::engine::GetDevice().dwPrecacheFrame == 0)
    {
        m_intro_event = nullptr;
        if (notLoadingLevel)
        {
            VERIFY(NULL == m_intro);
            m_intro = xr_new<CUISequencer>();
            m_intro->m_on_destroy_event.bind(this, &CGamePersistent::update_logo_intro);
            m_intro->Start("intro_logo");
        }
    }
}

void CGamePersistent::update_logo_intro()
{
    xr_delete(m_intro);
    m_pMainMenu->Activate(true);
}

extern int g_keypress_on_start;
void CGamePersistent::game_loaded()
{
    if (xray::engine::GetDevice().dwPrecacheFrame == 0)
    {
        m_intro_event = nullptr;
        if (xray::engine::GetGameLevel() && xray::engine::GetGameLevel()->bReady && g_keypress_on_start &&
            load_screen_renderer.NeedsUserInput() && m_game_params.m_e_game_type == eGameIDSingle)
        {
            VERIFY(NULL == m_intro);
            m_intro = xr_new<CUISequencer>();
            m_intro->m_on_destroy_event.bind(this, &CGamePersistent::update_game_loaded);
            if (!m_intro->Start("game_loaded"))
                m_intro->Destroy();
        }
    }
}

void CGamePersistent::update_game_loaded()
{
    xr_delete(m_intro);
    if (xray::engine::GetDevice().dwPrecacheFrame == 0)
        load_screen_renderer.Stop();
    start_game_intro();
}

void CGamePersistent::start_game_intro()
{
    if (!allow_game_intro())
    {
        return;
    }

    if (xray::engine::GetGameLevel() && xray::engine::GetGameLevel()->bReady &&
        xray::engine::GetDevice().dwPrecacheFrame == 0)
    {
        if (0 == xr_stricmp(m_game_params.m_new_or_load, "new"))
        {
            VERIFY(NULL == m_intro);
            Log("intro_start intro_game");
            m_intro = xr_new<CUISequencer>();
            m_intro->m_on_destroy_event.bind(this, &CGamePersistent::update_game_intro);
            m_intro->Start("intro_game");
        }
    }
}

void CGamePersistent::update_game_intro()
{
    xr_delete(m_intro);
}

extern CUISequencer* g_tutorial;
extern CUISequencer* g_tutorial2;

void CGamePersistent::OnFrame()
{
    ZoneScoped;

    const u32 precache_frame = xray::engine::GetDevice().dwPrecacheFrame;
    if (precache_frame == 0 && m_intro_event.empty() && !load_screen_renderer.IsActive())
        m_game_loaded_triggered = false;

    if (precache_frame > 0 && precache_frame <= 2 && m_intro_event.empty() && !m_game_loaded_triggered)
    {
        m_game_loaded_triggered = true;
        LoadTitle();
        m_intro_event.bind(this, &CGamePersistent::game_loaded);
    }

    if (g_tutorial2)
    {
        g_tutorial2->Destroy();
        xr_delete(g_tutorial2);
    }

    if (g_tutorial && !g_tutorial->IsActive())
    {
        xr_delete(g_tutorial);
    }
    if (0 == xray::engine::GetDevice().dwFrame % 200)
        CUITextureMaster::FreeCachedShaders();

#ifdef DEBUG
    ++m_frame_counter;
#endif
    if (!m_intro_event.empty())
        m_intro_event();
    if (m_intro_event.empty() && !m_intro)
    {
        if (xray::engine::GetDevice().dwPrecacheFrame == 0)
            load_screen_renderer.Stop();
    }
    if (!m_pMainMenu->IsActive())
        m_pMainMenu->DestroyInternal(false);

    if (!xray::engine::GetGameLevel())
        return;
    if (!xray::engine::GetGameLevel()->bReady)
        return;

    xray::engine::GetGameLevel()->WorldRendered(false);

    if (xray::engine::GetDevice().Paused())
    {
        if (Level().IsDemoPlay())
        {
            CSpectator* tmp_spectr = smart_cast<CSpectator*>(Level().CurrentControlEntity());
            if (tmp_spectr)
            {
                tmp_spectr->UpdateCL(); // updating spectator in pause (pause ability of demo play)
            }
        }
#ifndef MASTER_GOLD
        if (Level().CurrentViewEntity() && IsGameTypeSingle())
        {
            if (!g_actor || (g_actor->ID() != Level().CurrentViewEntity()->ID()))
            {
                CCustomMonster* custom_monster = smart_cast<CCustomMonster*>(Level().CurrentViewEntity());
                if (custom_monster) // can be spectator in multiplayer
                    custom_monster->UpdateCamera();
            }
            else
            {
                CCameraBase* C = NULL;
                if (g_actor)
                {
                    if (!Actor()->Holder())
                        C = Actor()->cam_Active();
                    else
                        C = Actor()->Holder()->Camera();

                    Actor()->Cameras().UpdateFromCamera(C);
                    Actor()->Cameras().ApplyDevice();

                    if (psActorFlags.test(AF_NO_CLIP))
                    {
#ifdef DEBUG
                        Actor()->SetDbgUpdateFrame(0);
                        Actor()->GetSchedulerData().dbg_update_shedule = 0;
#endif
                        xray::engine::GetDevice().dwTimeDelta = 0;
                        xray::engine::GetDevice().fTimeDelta = 0.01f;
                        Actor()->UpdateCL();
                        Actor()->shedule_Update(0);
#ifdef DEBUG
                        Actor()->SetDbgUpdateFrame(0);
                        Actor()->GetSchedulerData().dbg_update_shedule = 0;
#endif

                        CSE_Abstract* e = Level().Server->ID_to_entity(Actor()->ID());
                        VERIFY(e);
                        CSE_ALifeCreatureActor* s_actor = smart_cast<CSE_ALifeCreatureActor*>(e);
                        VERIFY(s_actor);
                        xr_vector<u16>::iterator it = s_actor->children.begin();
                        for (; it != s_actor->children.end(); ++it)
                        {
                            IGameObject* obj = Level().Objects.net_Find(*it);
                            if (obj && xray::engine::GetEngine().Sheduler.Registered(obj))
                            {
#ifdef DEBUG
                                obj->GetSchedulerData().dbg_update_shedule = 0;
                                obj->SetDbgUpdateFrame(0);
#endif
                                obj->shedule_Update(0);
                                obj->UpdateCL();
#ifdef DEBUG
                                obj->GetSchedulerData().dbg_update_shedule = 0;
                                obj->SetDbgUpdateFrame(0);
#endif
                            }
                        }
                    }
                }
            }
        }
#else  // MASTER_GOLD
        if (g_actor && IsGameTypeSingle())
        {
            CCameraBase* C = NULL;
            if (!Actor()->Holder())
                C = Actor()->cam_Active();
            else
                C = Actor()->Holder()->Camera();

            Actor()->Cameras().UpdateFromCamera(C);
            Actor()->Cameras().ApplyDevice();
        }
#endif // MASTER_GOLD
    }
    inherited::OnFrame();

    if (!xray::engine::GetDevice().Paused())
    {
        xray::engine::GetEngine().Sheduler.Update();
    }

    // update weathers ambient
    if (!xray::engine::GetDevice().Paused())
        WeathersUpdate();

    if (0 != pDemoFile)
    {
        if (xray::engine::GetDevice().dwTimeGlobal > uTime2Change)
        {
            // Change level + play demo
            if (pDemoFile->elapsed() < 3)
                pDemoFile->seek(0); // cycle

            // Read params
            string512 params;
            pDemoFile->r_string(params, sizeof(params));
            string256 o_server, o_client, o_demo;
            u32 o_time;
            sscanf(params, "%[^,],%[^,],%[^,],%d", o_server, o_client, o_demo, &o_time);

            // Start _new level + demo
            xray::engine::GetEngine().Event.Defer("KERNEL:disconnect");
            xray::engine::GetEngine().Event.Defer("KERNEL:start", size_t(xr_strdup(_Trim(o_server))),
                                                  size_t(xr_strdup(_Trim(o_client))));
            xray::engine::GetEngine().Event.Defer("GAME:demo", size_t(xr_strdup(_Trim(o_demo))), u64(o_time));
            uTime2Change = 0xffffffff; // Block changer until Event received
        }
    }

#ifdef DEBUG
    if ((m_last_stats_frame + 1) < m_frame_counter)
        profiler().clear();
#endif
    UpdateDof();
}

#include "game_sv_single.h"
#include "xrServer.h"
#include "UIGameCustom.h"
#include "ui/UIMainIngameWnd.h"
#include "ui/UIPdaWnd.h"

void CGamePersistent::OnEvent(EVENT E, u64 P1, u64 P2)
{
    ZoneScoped;

    if (E == eQuickLoad)
    {
        WaitPendingSave(false);
        m_game_loaded_triggered = false;

        if (xray::engine::GetDevice().Paused())
            xray::engine::GetDevice().Pause(FALSE, TRUE, TRUE, "eQuickLoad");

        if (CurrentGameUI())
        {
            CurrentGameUI()->HideShownDialogs();
            CurrentGameUI()->UIMainIngameWnd->reset_ui();
            CurrentGameUI()->GetPdaMenu().Reset();
        }

        if (g_tutorial)
            g_tutorial->Stop();

        if (g_tutorial2)
            g_tutorial2->Stop();

        pstr saved_name = (pstr)(P1);

        Level().remove_objects();
        game_sv_Single* game = smart_cast<game_sv_Single*>(Level().Server->GetGameState());
        R_ASSERT(game);
        game->restart_simulator(saved_name);
        if (xray::engine::Runtime().render)
            xray::engine::Runtime().render->level_SetNextName("");
        xr_free(saved_name);
        return;
    }
    if (E == eDemoStart)
    {
        string256 cmd;
        pstr demo = pstr(P1);
        xr_sprintf(cmd, "demo_play %s", demo);
        xray::engine::GetConsole()->Execute(cmd);
        xr_free(demo);
        uTime2Change = xray::engine::GetDevice().TimerAsync() + u32(P2) * 1000;
        return;
    }
    inherited::OnEvent(E, P1, P2);
}

void CGamePersistent::DumpStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    IGame_Persistent::DumpStatistics(font, alert);
    if (IPHWorld* world = physics_world())
    {
        // M3.5 #37: physics reports timings, L4 prints them (no IGameFont in L2 `physics`).
        const IPHWorld::PHWorldStatistics& stats = world->GetStats();
        const float engineTotal = xray::engine::GetDevice().GetStats().EngineTotal.result;
        const float percentage = 100.0f * stats.MovCollision.result / engineTotal;
        font.OutNext("Physics:      %2.2fms, %2.1f%%", stats.MovCollision.result, percentage);
        font.OutNext("- collider:   %2.2fms", stats.Collision.result);
        font.OutNext("- solver:     %2.2fms, %d", stats.Core.result, stats.Core.count);
        if (alert && stats.MovCollision.result > 5.0f)
            alert->Print(font, "Physics   > 5ms:  %3.1f", stats.MovCollision.result);
    }

#ifdef DEBUG
#ifndef _EDITOR
    const Fvector2 prev = font.GetPosition();
    font.OutSet(400, 120);
    m_last_stats_frame = m_frame_counter;
    profiler().show_stats(font, psAI_Flags.test(aiStats));
    font.OutSet(prev.x, prev.y);
#endif
#endif
}

static BOOL bRestorePause = FALSE;
static BOOL bEntryFlag = TRUE;

void CGamePersistent::OnAppActivate()
{
    if (psDeviceFlags.test(rsAlwaysActive))
        return;

    bool bIsMP = (xray::engine::GetGameLevel() && Level().game && GameID() != eGameIDSingle);
    bIsMP &= !xray::engine::GetDevice().Paused();

    if (!bIsMP)
        xray::engine::GetDevice().Pause(FALSE, !bRestorePause, TRUE, "CGP::OnAppActivate");
    else
        xray::engine::GetDevice().Pause(FALSE, TRUE, TRUE, "CGP::OnAppActivate MP");

    bEntryFlag = TRUE;
}

void CGamePersistent::OnAppDeactivate()
{
    if (!bEntryFlag || psDeviceFlags.test(rsAlwaysActive))
        return;

    bool bIsMP = (xray::engine::GetGameLevel() && Level().game && GameID() != eGameIDSingle);

    bRestorePause = FALSE;

    if (!bIsMP)
    {
        bRestorePause = xray::engine::GetDevice().Paused();
        xray::engine::GetDevice().Pause(TRUE, TRUE, TRUE, "CGP::OnAppDeactivate");
    }
    else
    {
        xray::engine::GetDevice().Pause(TRUE, FALSE, TRUE, "CGP::OnAppDeactivate MP");
    }
    bEntryFlag = FALSE;
}

bool CGamePersistent::OnRenderPPUI_query()
{
    return MainMenu()->OnRenderPPUI_query();
    // enable PP or not
}

void CGamePersistent::OnRenderPPUI_main()
{
    // always
    MainMenu()->OnRenderPPUI_main();
}

void CGamePersistent::OnRenderPPUI_PP()
{
    MainMenu()->OnRenderPPUI_PP();
}

bool CGamePersistent::CanBePaused()
{
    return IsGameTypeSingle() || (xray::engine::GetGameLevel() && Level().IsDemoPlay());
}
void CGamePersistent::SetPickableEffectorDOF(bool bSet)
{
    m_bPickableDOF = bSet;
    if (!bSet)
        RestoreEffectorDOF();
}

void CGamePersistent::GetCurrentDof(Fvector3& dof)
{
    dof = m_dof[1];
}
void CGamePersistent::SetBaseDof(const Fvector3& dof)
{
    m_dof[0] = m_dof[1] = m_dof[2] = m_dof[3] = dof;
}
void CGamePersistent::SetEffectorDOF(const Fvector& needed_dof)
{
    if (m_bPickableDOF)
        return;
    m_dof[0] = needed_dof;
    m_dof[2] = m_dof[1]; // current
}

void CGamePersistent::RestoreEffectorDOF()
{
    SetEffectorDOF(m_dof[3]);
}
#include "HUDManager.h"

//	m_dof		[4];	// 0-dest 1-current 2-from 3-original
void CGamePersistent::UpdateDof()
{
    if (m_bPickableDOF)
    {
        static float diff_far = pSettings->read_if_exists<float>("zone_pick_dof", "far", 70.0f);
        static float diff_near = pSettings->read_if_exists<float>("zone_pick_dof", "near", -70.0f);

        Fvector pick_dof;
        pick_dof.y = HUD().GetCurrentRayQuery().range;
        pick_dof.x = pick_dof.y + diff_near;
        pick_dof.z = pick_dof.y + diff_far;
        m_dof[0] = pick_dof;
        m_dof[2] = m_dof[1]; // current
    }
    if (m_dof[1].similar(m_dof[0]))
        return;

    float td = xray::engine::GetDevice().fTimeDelta;
    Fvector diff;
    diff.sub(m_dof[0], m_dof[2]);
    diff.mul(td / 0.2f); // 0.2 sec
    m_dof[1].add(diff);
    (m_dof[0].x < m_dof[2].x) ? clamp(m_dof[1].x, m_dof[0].x, m_dof[2].x) : clamp(m_dof[1].x, m_dof[2].x, m_dof[0].x);
    (m_dof[0].y < m_dof[2].y) ? clamp(m_dof[1].y, m_dof[0].y, m_dof[2].y) : clamp(m_dof[1].y, m_dof[2].y, m_dof[0].y);
    (m_dof[0].z < m_dof[2].z) ? clamp(m_dof[1].z, m_dof[0].z, m_dof[2].z) : clamp(m_dof[1].z, m_dof[2].z, m_dof[0].z);
}

void CGamePersistent::OnSectorChanged(IRender_Sector::sector_id_t sector)
{
    if (CurrentGameUI())
        CurrentGameUI()->UIMainIngameWnd->OnSectorChanged(sector);
}

void CGamePersistent::OnAssetsChanged()
{
    IGame_Persistent::OnAssetsChanged();
    StringTable().rescan();
}
