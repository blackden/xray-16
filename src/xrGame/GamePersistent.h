#ifndef GamePersistentH
#define GamePersistentH
#pragma once

#include "xrEngine/IGame_Persistent.h"
#include "player_hud_tune.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>

class Task;
class CMainMenu;
class CUICursor;
class CParticlesObject;
class CUISequencer;
class UICore;

class CGamePersistent : public IGame_Persistent
{
protected:
    using inherited = IGame_Persistent;

private:
    // ambient particles
    CParticlesObject* ambient_particles{};
    AssociativeVector<size_t, u32> ambient_sound_next_time; // max snd channels
    u32 ambient_effect_next_time{};
    u32 ambient_effect_stop_time{};

    float ambient_effect_wind_start{};
    float ambient_effect_wind_in_time{};
    float ambient_effect_wind_end{};
    float ambient_effect_wind_out_time{};
    bool ambient_effect_wind_on{};

    bool m_bPickableDOF{};

    CUISequencer* m_intro{};
    EVENT eQuickLoad;
    Fvector m_dof[4]; // 0-dest 1-current 2-from 3-original

    fastdelegate::FastDelegate0<> m_intro_event;

    // hud tuner
    CHudTuner m_hudTuner;

    void start_logo_intro();
    void update_logo_intro();

    void game_loaded();
    void update_game_loaded();

    void start_game_intro();
    void update_game_intro();

#ifdef DEBUG
    u32 m_frame_counter{};
    u32 m_last_stats_frame{u32(-2)};
#endif

    void WeathersUpdate();
    void UpdateDof();

    struct SaveOffloadCoordinator
    {
        std::mutex save_mutex;
        std::condition_variable save_cv;
        std::atomic<bool> save_in_flight{false};

        std::mutex cb_mutex;
        xr_vector<std::string> pending_callbacks;
        std::atomic<bool> callbacks_cancelled{false};
        std::atomic<bool> needs_saves_rescan{false};
    };

    SaveOffloadCoordinator m_save_coordinator;
    bool m_game_loaded_triggered{false};

public:
    IReader* pDemoFile{};
    u32 uTime2Change{};
    EVENT eDemoStart{};

    CGamePersistent();
    ~CGamePersistent() override;

    IGame_Level* CreateLevel() override;
    void DestroyLevel(IGame_Level*& lvl) override;

    void PreStart(LPCSTR op) override;
    virtual void Start(LPCSTR op);
    virtual void Disconnect();

    virtual void OnAppActivate();
    virtual void OnAppDeactivate();

    virtual void OnAppStart();
    virtual void OnAppEnd();
    virtual void OnGameStart();
    virtual void OnGameEnd();

    virtual void OnFrame();
    virtual void OnEvent(EVENT E, u64 P1, u64 P2);

    virtual void UpdateGameType();

    virtual void DumpStatistics(class IGameFont& font, class IPerformanceAlert* alert) override;

    virtual bool OnRenderPPUI_query();
    virtual void OnRenderPPUI_main();
    virtual void OnRenderPPUI_PP();

    virtual bool CanBePaused();

    void SetPickableEffectorDOF(bool bSet);
    void SetEffectorDOF(const Fvector& needed_dof);
    void RestoreEffectorDOF();

    virtual void GetCurrentDof(Fvector3& dof);
    virtual void SetBaseDof(const Fvector3& dof);
    virtual void OnSectorChanged(IRender_Sector::sector_id_t sector);
    virtual void OnAssetsChanged();

    // By reference: a dev tool is registered by address and is not copyable (M3.6 #38).
    [[nodiscard]] const CHudTuner& GetHudTuner() const { return m_hudTuner; }

    void EnqueueAsyncSave(xr_vector<u8> snapshot_bytes, u32 source_count, u32 alife_version, std::string vfs_target,
                          std::string os_target, std::string save_fname);
    void WaitPendingSave(bool invoke_callbacks = true);
    void DrainPendingSaveCallbacks();
    void CancelPendingSaveCallbacks();
};

IC CGamePersistent& GamePersistent()
{
    return *((CGamePersistent*)g_pGamePersistent);
}
#endif // GamePersistentH
