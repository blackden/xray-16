#pragma once
#ifndef IGame_PersistentH
#define IGame_PersistentH

#include "GameTypeIds.h"
#include "LoadStats.hpp"

#include "xrCommon/xr_set.h"
#include "xrCommon/xr_vector.h"

#include "xrCore/xr_trims.h"

#include "cdb/ISpatial.h"

#include "pure.h"
#ifndef _EDITOR
#include "Environment.h"
#include "EngineAPI.h"
#include "IGame_ObjectPool.h"
#endif
#include "ShadersExternalData.h" //--#SM+#--

#include <atomic>
#include <chrono>
#include <mutex>

class IGame_Level;
class IRenderVisual;
class ILoadingScreen;
class IMainMenu;
class CPS_Instance;
//-----------------------------------------------------------------------------------------------------------
class IGame_Persistent : public pureFrame, public pureAppActivate, public pureAppDeactivate, public IEventReceiver
{
public:
    struct ParticleStatistics
    {
        u32 Starting{};
        u32 Active{};
        u32 Destroying{};

        ParticleStatistics() { FrameStart(); }
        void FrameStart()
        {
            Starting = 0;
            Active = 0;
            Destroying = 0;
        }

        void FrameEnd() {}
    };
    union params
    {
        struct
        {
            string256 m_game_or_spawn;
            string256 m_game_type;
            string256 m_alife;
            string256 m_new_or_load;
            EGameIDs m_e_game_type;
        };
        string256 m_params[4];
        params() { reset(); }
        void reset()
        {
            for (int i = 0; i < 4; ++i)
                xr_strcpy(m_params[i], "");
        }
        void parse_cmd_line(pcstr cmd_line)
        {
            reset();
            int n = _min(4, _GetItemCount(cmd_line, '/'));
            for (int i = 0; i < n; ++i)
            {
                _GetItem(cmd_line, i, m_params[i], '/');
                xr_strlwr(m_params[i]);
            }
        }
    };
    params m_game_params;

public:
    mutable std::recursive_mutex m_particles_lock;
    xr_set<CPS_Instance*> ps_active;
    xr_vector<CPS_Instance*> ps_destroy;
    xr_vector<CPS_Instance*> ps_needtoplay;

public:
    void ps_register(CPS_Instance* psi);
    void ps_unregister(CPS_Instance* psi);
    void ps_schedule_destroy(CPS_Instance* psi);
    void ps_schedule_play(CPS_Instance* psi);
    void destroy_particles(const bool& all_particles);

private:
    EVENT eStart{};
    EVENT eStartLoad{};
    EVENT eDisconnect{};
    EVENT eStartMPDemo{};

    std::atomic<u32> ll_dwReference{0u};
    int load_stage{};
    int max_load_stage{};
    CTimer phase_timer;

    bool loaded{};

    mutable xray::engine::LoadStatsSnapshot m_load_stats{};
    mutable xray::engine::LoadDrawThrottle m_load_draw_throttle{};
    std::chrono::steady_clock::time_point m_load_wall_start{};
    bool m_load_stats_pending{false};
    bool m_has_level_load_work{false};
    mutable int m_last_updated_progress_pct{0};

    void LoadDrawImpl(bool force, int progress_pct) const;
    void EnsureFinalLoadingFrameDrawn() const;

    // Levels
    struct sLevelInfo
    {
        char* folder{};
        char* name{};
    };

    xr_vector<sLevelInfo> Levels;
    u32 Level_Current{u32(-1)};

    void Level_Append(pcstr lname);

public:
    bool IsLoaded() const { return loaded; }
    void Level_Scan();
    int Level_ID(pcstr name, pcstr ver, bool bSet);
    void Level_Set(u32 id);
    static CInifile* GetArchiveHeader(pcstr name, pcstr ver);

public:
    virtual IGame_Level* CreateLevel() { return nullptr; }
    virtual void DestroyLevel(IGame_Level*& lvl) { VERIFY(lvl == nullptr); }

    virtual void PreStart(pcstr op);
    virtual void Start(pcstr op);
    virtual void Disconnect();

    ISpatial_DB SpatialSpace{"Spatial obj"};
    ISpatial_DB SpatialSpacePhysic{"Spatial phys"};

#ifndef _EDITOR
    IGame_ObjectPool ObjectPool;
    CEnvironment* pEnvironment{};
    CEnvironment& Environment() { return *pEnvironment; };
    void Prefetch();
#endif
    ILoadingScreen* m_pLoadingScreen{};
    ISoundScene* m_pSound{};
    IMainMenu* m_pMainMenu{};

    bool IsMainMenuActive() const;
    bool MainMenuActiveOrLevelNotExist() const;

    ParticleStatistics stats;

    ShadersExternalData* m_pGShaderConstants{}; //--#SM+#--

    const ParticleStatistics& GetStats() { return stats; }
    virtual bool OnRenderPPUI_query() { return false; }; // should return true if we want to have second function called
    virtual void OnRenderPPUI_main() {};
    virtual void OnRenderPPUI_PP() {};

    void OnEvent(EVENT E, u64 P1, u64 P2) override;

    virtual void OnAppStart();
    virtual void OnAppEnd();
    virtual void OnAppActivate();
    virtual void OnAppDeactivate();
    virtual void OnFrame();

    // вызывается только когда изменяется тип игры
    virtual void OnGameStart();
    virtual void OnGameEnd();

    virtual void UpdateGameType() {};
    virtual void GetCurrentDof(Fvector3& dof) { dof.set(-1.4f, 0.0f, 250.f); };
    virtual void SetBaseDof(const Fvector3& /*dof*/) {};
    virtual void OnSectorChanged(IRender_Sector::sector_id_t /*sector*/){};
    virtual void OnAssetsChanged();

    IGame_Persistent();
    virtual ~IGame_Persistent();

    // Loading
    void LoadBegin();
    void LoadEnd();
    void LoadTitle(pcstr ls_title = nullptr, bool change_tip = false, shared_str map_name = nullptr);
    void LoadStage(bool draw = true);
    void LoadDraw() const;

    void BeginGameLoadSession() noexcept;
    [[nodiscard]] bool IsLevelLoadSessionActive() const noexcept;
    void RecordLoadPhase(xray::engine::LoadPhaseKind phase, double ms) noexcept;
    [[nodiscard]] double GetLoadDrawMs() const noexcept { return m_load_stats.load_draw_ms; }
    [[nodiscard]] double GetLoadLuaMs() const noexcept { return m_load_stats.lua_ms; }
    [[nodiscard]] int CurrentProgressPct() const noexcept;
    [[nodiscard]] int CurrentDisplayedProgressPct() const noexcept { return m_last_updated_progress_pct; }
    void MarkFinalLoadingFrameDrawn() noexcept;
    void EmitLoadStatsIfPending();
    [[nodiscard]] const xray::engine::LoadStatsSnapshot& GetLoadStatsSnapshot() const noexcept { return m_load_stats; }

    void load_draw_internal() const;
    void ShowLoadingScreen(bool show) const;

    ICF u32 GameType() { return m_game_params.m_e_game_type; };
    virtual void DumpStatistics(class IGameFont& font, class IPerformanceAlert* alert);
    virtual bool CanBePaused() { return true; }
};

class IMainMenu
{
public:
    virtual ~IMainMenu() {};
    virtual void Activate(bool bActive) = 0;
    virtual bool IsActive() const = 0;
    virtual bool CanSkipSceneRendering() = 0;
    virtual void DestroyInternal(bool bForce) = 0;
};

extern IGame_Persistent* g_pGamePersistent;
#endif // IGame_PersistentH
