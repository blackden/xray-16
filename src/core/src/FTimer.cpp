#include "stdafx.h"
#include "xrCommon/xr_vector.h"

bool g_bEnableStatGather = false;

void CStatTimer::FrameStart()
{
    accum = Duration();
    count = 0;
}

void CStatTimer::FrameEnd()
{
    const float time = GetElapsed_sec() * 1000.0f;
    if (time > result)
        result = time;
    else
        result = 0.99f * result + 0.01f * time;
}

pauseMngr& g_pauseMngr()
{
    static pauseMngr manager;
    return manager;
}

pauseMngr::pauseMngr() : m_pausing(false), paused(false)
{
    m_timers.reserve(3);
}
void pauseMngr::Pause(const bool b)
{
    xr_vector<CTimer_paused*> snapshot;
    {
        std::unique_lock<std::mutex> guard(m_lock);
        m_pause_cv.wait(guard, [this] { return !m_pausing; });
        if (paused.load(std::memory_order_relaxed) == b)
            return;
        m_pausing = true;
        snapshot = m_timers;
    }

    for (auto* timer : snapshot)
    {
        timer->Pause(b);
    }

    {
        std::lock_guard<std::mutex> guard(m_lock);
        paused.store(b, std::memory_order_release);
        m_pausing = false;
    }
    m_pause_cv.notify_all();
}

void pauseMngr::Register(CTimer_paused& t)
{
    std::lock_guard<std::mutex> guard(m_lock);
    m_timers.push_back(&t);
}

void pauseMngr::UnRegister(CTimer_paused& t)
{
    std::unique_lock<std::mutex> guard(m_lock);
    m_pause_cv.wait(guard, [this] { return !m_pausing; });
    const auto it = std::find(m_timers.cbegin(), m_timers.cend(), &t);
    if (it != m_timers.end())
        m_timers.erase(it);
}
