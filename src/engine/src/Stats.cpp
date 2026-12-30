#include "stdafx.h"
#include "GameFont.h"
#pragma hdrstop

#include "cdb/ISpatial.h"
#include "IGame_Persistent.h"
#include "IGame_Level.h"
#include "Render.h"
#include "xr_object.h"

#include "Include/xrRender/DrawUtils.h" // for CStats::OnRender
#include "xr_input.h"
#include "xrCore/cdecl_cast.hpp"
#include "PerformanceAlert.hpp"
#include "xrCore/Threading/TaskManager.hpp"

namespace
{
// L2 `audio` hands its mixer statistics to L3; L3 owns the font (M3.2 #34).
class FontAudioStatsSink final : public xray::audio::IAudioStatsSink
{
    IGameFont& m_font;

public:
    explicit FontAudioStatsSink(IGameFont& font) : m_font(font) {}

    void OnAudioStats(const xray::audio::AudioStats& stats) override
    {
        m_font.OutNext("*** SOUND:    %2.2fms", stats.update_ms);
        m_font.OutNext("    RENDER:   %2.2fms", stats.render_ms);
        m_font.OutNext("Rendered:     %u", stats.rendered);
        m_font.OutNext("Simulated:    %u", stats.simulated);
        m_font.OutNext("Events:       %u", stats.events);
    }
};
} // namespace

int g_ErrorLineCount = 15;
Flags32 g_stats_flags = {};

CStatTimer gTestTimer0;
CStatTimer gTestTimer1;
CStatTimer gTestTimer2;
CStatTimer gTestTimer3;

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////
bool g_bDisableRedText = false;
int g_bShowRedText = 1;
CStats::CStats()
{
    statsFont = nullptr;
    fpsFont = nullptr;
    xray::engine::GetDevice().seqRender.Add(this, REG_PRIORITY_LOW - 1000);
}

CStats::~CStats()
{
    xray::engine::GetDevice().seqRender.Remove(this);
    xr_delete(statsFont);
    xr_delete(fpsFont);
}

static void DumpTaskManagerStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    size_t allocated{}, pushed{}, finished{};
    TaskScheduler->GetStats(allocated, pushed, finished);

    static size_t allocatedPrev{};
    static size_t pushedPrev{};
    static size_t finishedPrev{};

    font.OutNext("Task scheduler:    ");
    font.OutNext("- threads:       %zu", TaskScheduler->GetWorkersCount());
    font.OutNext("- tasks:           ");
    font.OutNext("  - total:         ");
    font.OutNext("    - allocated: %zu", allocated);
    font.OutNext("    - pushed:    %zu", pushed);
    font.OutNext("    - finished:  %zu", finished);
    font.OutNext("  - this frame:    ");
    font.OutNext("    - allocated: %zu", allocated - allocatedPrev);
    font.OutNext("    - pushed     %zu", pushed - pushedPrev);
    font.OutNext("    - finished:  %zu", finished - finishedPrev);

    allocatedPrev = allocated;
    pushedPrev = pushed;
    finishedPrev = finished;
}

// XXX: move to IGame_Persistent
static void DumpSpatialStatistics(IGameFont& font, IPerformanceAlert* alert, ISpatial_DB& db, float engineTotal)
{
#ifdef DEBUG
    auto& stats = db.Stats;
    stats.FrameEnd();
#define PPP(a) (100.f * float(a) / engineTotal)
    font.OutNext("%s:", db.Name);
    font.OutNext("- query:      %.2fms, %u", stats.Query.result, stats.Query.count);
    font.OutNext("- nodes/obj:  %u/%u", stats.NodeCount, stats.ObjectCount);
    font.OutNext("- insert:     %.2fms, %2.1f%%", stats.Insert.result, PPP(stats.Insert.result));
    font.OutNext("- remove:     %.2fms, %2.1f%%", stats.Remove.result, PPP(stats.Remove.result));
#undef PPP
    stats.FrameStart();
#endif
}

void CStats::Show()
{
    if (!statsFont)
        return;

    gTestTimer0.FrameEnd();
    gTestTimer1.FrameEnd();
    gTestTimer2.FrameEnd();
    gTestTimer3.FrameEnd();

    auto& font = *statsFont;
    auto engineTotal = xray::engine::GetDevice().GetStats().EngineTotal.result;
    PerformanceAlert alertInstance(font.GetHeight(), {300, 300});
    auto alertPtr = g_bDisableRedText ? nullptr : &alertInstance;

    // Show them
    if (psDeviceFlags.test(rsStatistic))
    {
        font.SetColor(0xFFFFFFFF);
        font.OutSet(0, 0);
#if defined(FS_DEBUG)
        font.OutNext("Mapped:       %d", g_file_mapped_memory);
#endif
        xray::engine::GetDevice().DumpStatistics(font, alertPtr);
        if (xray::engine::GetGameLevel())
            xray::engine::GetGameLevel()->DumpStatistics(font, alertPtr);
        xray::engine::GetEngine().Sheduler.DumpStatistics(font, alertPtr);
        DumpTaskManagerStatistics(font, alertPtr);
        if (g_pGamePersistent)
        {
            g_pGamePersistent->DumpStatistics(font, alertPtr);
            DumpSpatialStatistics(font, alertPtr, g_pGamePersistent->SpatialSpace, engineTotal);
            DumpSpatialStatistics(font, alertPtr, g_pGamePersistent->SpatialSpacePhysic, engineTotal);
        }
        font.OutSet(200, 0);
        xray::engine::Runtime().render->DumpStatistics(font, alertPtr);
        font.OutSkip();
        if (xray::audio::IAudio* audio = xray::engine::GetEngine().Sound.GetAudio())
        {
            FontAudioStatsSink sink(font);
            audio->DumpStatistics(sink);
        }
        font.OutSkip();
        xray::engine::GetInput()->DumpStatistics(font, alertPtr);
        font.OutSkip();
        font.OutNext("TEST 0:      %2.2fms, %d", gTestTimer0.result, gTestTimer0.count);
        font.OutNext("TEST 1:      %2.2fms, %d", gTestTimer1.result, gTestTimer1.count);
        font.OutNext("TEST 2:      %2.2fms, %d", gTestTimer2.result, gTestTimer2.count);
        font.OutNext("TEST 3:      %2.2fms, %d", gTestTimer3.result, gTestTimer3.count);
        font.OutSkip();
        font.OutNext("QPC: %u", CPU::qpc_counter.exchange(0u, std::memory_order_relaxed));
    }
    if (psDeviceFlags.test(rsCameraPos))
    {
        float refHeight = font.GetHeight();
        font.SetHeightI(0.02f);
        font.SetColor(0xffffffff);
        font.Out(10, 600, "CAMERA POSITION:  [%3.2f,%3.2f,%3.2f]", VPUSH(xray::engine::GetDevice().vCameraPosition));
        font.SetHeight(refHeight);
    }
#ifdef DEBUG
    if (!g_bDisableRedText && g_bShowRedText && g_ErrorLineCount > 0)
    {
        xr_vector<shared_str> errorsSnapshot;
        {
            std::lock_guard<std::mutex> guard(m_errors_lock);
            if (!errors.empty())
            {
                const size_t count = errors.size();
                const size_t maxLines = static_cast<size_t>(g_ErrorLineCount);
                const size_t start = count > maxLines ? (count - maxLines) : 0;
                errorsSnapshot.assign(errors.begin() + start, errors.end());
            }
        }
        if (!errorsSnapshot.empty())
        {
            font.SetColor(color_rgba(255, 16, 16, 191));
            font.OutSet(400, 0);

            for (const shared_str& err : errorsSnapshot)
                font.OutNext("%s", err.c_str());
        }
    }
#endif
    font.OnRender();

    if (psDeviceFlags.test(rsShowFPS))
    {
        const auto& dev = xray::engine::GetDevice();
        const auto fps = u32(dev.GetStats().fFPS);
        const float fps_x = dev.dwWidth > 16 ? static_cast<float>(dev.dwWidth - 16) : 0.0f;
        fpsFont->SetHeightI(0.025f);
        fpsFont->SetAligment(CGameFont::alRight);
        fpsFont->Out(fps_x, 8.0f, "%u", fps);
        fpsFont->OnRender();
    }
    if (psDeviceFlags.test(rsShowFPSGraph))
    {
        const auto& dev = xray::engine::GetDevice();
        const auto fps = dev.GetStats().fFPS;
        const auto fpsMidThr = 30;
        const auto fpsMaxThr = 60;
        fpsGraph->SetRect(static_cast<int>(dev.dwWidth) - 390, 10 - static_cast<int>(dev.dwHeight), 300, 68,
                          color_xrgb(255, 255, 255), color_xrgb(50, 50, 50));
        fpsGraph->AppendItem(fps, color_xrgb(fps < fpsMaxThr ? 255 : 0, fps >= fpsMidThr ? 255 : 0, 0));
        fpsGraph->OnRender();
    }
    gTestTimer0.FrameStart();
    gTestTimer1.FrameStart();
    gTestTimer2.FrameStart();
    gTestTimer3.FrameStart();
}

void CStats::OnDeviceCreate()
{
    g_bDisableRedText = !!strstr(Core.Params, "-xclsx");

    statsFont = xr_new<CGameFont>("stat_font", CGameFont::fsDeviceIndependent);
    fpsFont = xr_new<CGameFont>("hud_font_di", CGameFont::fsDeviceIndependent);
    fpsFont->SetHeightI(0.025f);
    fpsFont->SetAligment(CGameFont::alRight);
    fpsFont->SetColor(color_rgba(250, 250, 15, 180));

    fpsGraph = xr_make_unique<CStatGraph>(false);
    fpsGraph->SetStyle(CStatGraph::EStyle::stBarLine);
    const auto& dev = xray::engine::GetDevice();
    fpsGraph->SetRect(static_cast<int>(dev.dwWidth) - 390, 10 - static_cast<int>(dev.dwHeight), 300, 68,
                      color_xrgb(255, 255, 255), color_xrgb(50, 50, 50));
    fpsGraph->AddMarker(CStatGraph::EStyle::stHor, 60, color_xrgb(128, 128, 128)); // Max
    fpsGraph->AddMarker(CStatGraph::EStyle::stHor, 30, color_xrgb(70, 70, 70));    // Mid
    fpsGraph->SetMinMax(0.0f, 100.0f, 500);

#ifdef DEBUG
    if (!g_bDisableRedText)
    {
        auto cb = [](void* ctx, const char* s)
        {
            auto& stats = *static_cast<CStats*>(ctx);
            stats.FilteredLog(s);
        };
        SetLogCB(LogCallback(cdecl_cast(cb), this));
    }
#endif
}

void CStats::OnDeviceDestroy()
{
    SetLogCB(nullptr);
    xr_delete(statsFont);
    xr_delete(fpsFont);
    if (fpsGraph)
        fpsGraph->OnDeviceDestroy();
    fpsGraph = nullptr;
}

void CStats::FilteredLog(const char* s)
{
    if (s && s[0] == '!' && s[1] == ' ')
    {
        shared_str entry(s);
        std::lock_guard<std::mutex> guard(m_errors_lock);
        errors.push_back(std::move(entry));
    }
}

void CStats::OnRender()
{
// XXX: move to xrSound
#ifdef DEBUG
    if (g_stats_flags.is(st_sound))
    {
        CSound_stats_ext snd_stat_ext;
        xray::engine::Runtime().sound->statistic(0, &snd_stat_ext);
        auto _I = snd_stat_ext.items.begin();
        auto _E = snd_stat_ext.items.end();
        for (; _I != _E; ++_I)
        {
            const CSound_stats_ext::SItem& item = *_I;
            if (item._3D)
            {
                xray::engine::Runtime().draw_utils->DrawCross(item.params.position, 0.5f, 0xFF0000FF, true);
                if (g_stats_flags.is(st_sound_min_dist))
                    xray::engine::Runtime().draw_utils->DrawSphere(
                        Fidentity, item.params.position, item.params.min_distance, 0x400000FF, 0xFF0000FF, true, true);
                if (g_stats_flags.is(st_sound_max_dist))
                    xray::engine::Runtime().draw_utils->DrawSphere(
                        Fidentity, item.params.position, item.params.max_distance, 0x4000FF00, 0xFF008000, true, true);

                xr_string out_txt = (item.name.size() && g_stats_flags.is(st_sound_info_name)) ? item.name.c_str() : "";

                if (item.game_object)
                {
                    if (g_stats_flags.is(st_sound_ai_dist))
                        xray::engine::Runtime().draw_utils->DrawSphere(Fidentity, item.params.position,
                                                                       item.params.max_ai_distance, 0x80FF0000,
                                                                       0xFF800000, true, true);
                    if (g_stats_flags.is(st_sound_info_object))
                    {
                        out_txt += " (";
                        out_txt += item.game_object->cNameSect().c_str();
                        out_txt += ")";
                    }
                }
                if (g_stats_flags.is_any(st_sound_info_name | st_sound_info_object) && item.name.size())
                    xray::engine::Runtime().draw_utils->OutText(item.params.position, out_txt.c_str(), 0xFFFFFFFF,
                                                                0xFF000000);
            }
        }
    }
#endif
}
