#include "stdafx.h"
#include "EventAPI.h"
#include "XR_IOConsole.h"

//---------------------------------------------------------------------
class CEvent
{
    friend class CEventAPI;

private:
    char* Name;
    xr_vector<IEventReceiver*> Handlers;
    u32 dwRefCount;

public:
    CEvent(const char* S);
    ~CEvent();

    pcstr GetFull() { return Name; }
    u32 RefCount() { return dwRefCount; }
    bool Equal(CEvent& E) { return xr_stricmp(Name, E.Name) == 0; }
    void Attach(IEventReceiver* H)
    {
        if (std::find(Handlers.begin(), Handlers.end(), H) == Handlers.end())
            Handlers.push_back(H);
    }
    void Detach(IEventReceiver* H)
    {
        xr_vector<IEventReceiver*>::iterator I = std::find(Handlers.begin(), Handlers.end(), H);
        if (I != Handlers.end())
            Handlers.erase(I);
    }
    void Signal(u64 P1, u64 P2)
    {
        for (u32 I = 0; I < Handlers.size(); I++)
            Handlers[I]->OnEvent(this, P1, P2);
    }
};
//-----------------------------------------
CEvent::CEvent(const char* S)
{
    Name = xr_strdup(S);
    xr_strupr(Name);
    dwRefCount = 1;
}
CEvent::~CEvent()
{
    xr_free(Name);
}
//-----------------------------------------
IC bool ev_sort(CEvent* E1, CEvent* E2)
{
    const pcstr n1 = E1->GetFull();
    const pcstr n2 = E2->GetFull();
    return xr_strcmp(n1 ? n1 : "", n2 ? n2 : "") < 0;
}
void CEventAPI::Dump()
{
    struct DumpEntry
    {
        u32 ref_count;
        xr_string name;
    };
    xr_vector<DumpEntry> snapshot;
    {
        ScopeLock lock{&CS};
        std::sort(Events.begin(), Events.end(), ev_sort);
        snapshot.reserve(Events.size());
        for (u32 i = 0; i < Events.size(); i++)
            snapshot.push_back({Events[i]->RefCount(), Events[i]->GetFull()});
    }
    for (const DumpEntry& entry : snapshot)
        Msg("* [%u] %s", entry.ref_count, entry.name.c_str());
}

EVENT CEventAPI::Create(const char* N)
{
    CS.Enter();
    CEvent E(N);
    for (xr_vector<CEvent*>::iterator I = Events.begin(); I != Events.end(); ++I)
    {
        if ((*I)->Equal(E))
        {
            EVENT F = *I;
            F->dwRefCount++;
            CS.Leave();
            return F;
        }
    }

    EVENT X = xr_new<CEvent>(N);
    Events.push_back(X);
    CS.Leave();
    return X;
}
void CEventAPI::Destroy(EVENT& E)
{
    CS.Enter();
    E->dwRefCount--;
    if (E->dwRefCount == 0)
    {
        xr_vector<CEvent*>::iterator I = std::find(Events.begin(), Events.end(), E);
        R_ASSERT(I != Events.end());
        Events.erase(I);
        xr_delete(E);
    }
    CS.Leave();
}

EVENT CEventAPI::Handler_Attach(const char* N, IEventReceiver* H)
{
    CS.Enter();
    EVENT E = Create(N);
    E->Attach(H);
    CS.Leave();
    return E;
}

void CEventAPI::Handler_Detach(EVENT& E, IEventReceiver* H)
{
    if (0 == E)
        return;
    CS.Enter();
    E->Detach(H);
    Destroy(E);
    E = nullptr;
    CS.Leave();
}
void CEventAPI::Signal(EVENT E, u64 P1, u64 P2)
{
    CS.Enter();
    E->Signal(P1, P2);
    CS.Leave();
}
void CEventAPI::Signal(pcstr N, u64 P1, u64 P2)
{
    CS.Enter();
    EVENT E = Create(N);
    Signal(E, P1, P2);
    Destroy(E);
    CS.Leave();
}
void CEventAPI::Defer(EVENT E, u64 P1, u64 P2)
{
    CS.Enter();
    E->dwRefCount++;
    Events_Deferred.push_back(Deferred());
    Events_Deferred.back().E = E;
    Events_Deferred.back().P1 = P1;
    Events_Deferred.back().P2 = P2;
    CS.Leave();
}
void CEventAPI::Defer(pcstr N, u64 P1, u64 P2)
{
    CS.Enter();
    EVENT E = Create(N);
    Defer(E, P1, P2);
    Destroy(E);
    CS.Leave();
}

void CEventAPI::OnFrame()
{
    ZoneScoped;

    xr_vector<Deferred> batch;
    struct ActiveDeferredGuard
    {
        CEventAPI& api;
        const xr_vector<Deferred>* prev_batch{};
        size_t prev_index{};
        bool active{};

        ActiveDeferredGuard(CEventAPI& owner, xr_vector<Deferred>& current) : api(owner)
        {
            ScopeLock lock{&api.CS};
            if (api.Events_Deferred.empty())
                return;
            current.swap(api.Events_Deferred);
            prev_batch = api.m_active_deferred;
            prev_index = api.m_active_deferred_index;
            api.m_active_deferred = &current;
            api.m_active_deferred_index = 0;
            active = true;
        }
        ~ActiveDeferredGuard()
        {
            if (!active)
                return;
            ScopeLock lock{&api.CS};
            api.m_active_deferred = prev_batch;
            api.m_active_deferred_index = prev_index;
        }
    } active_guard{*this, batch};

    if (!active_guard.active)
        return;

    for (size_t i = 0; i < batch.size(); ++i)
    {
        Deferred& DEF = batch[i];
        Signal(DEF.E, DEF.P1, DEF.P2);
        {
            ScopeLock lock{&CS};
            m_active_deferred_index = i + 1;
        }
        Destroy(DEF.E);
    }
}

bool CEventAPI::Peek(pcstr EName)
{
    ScopeLock lock{&CS};
    if (m_active_deferred)
    {
        for (size_t i = m_active_deferred_index; i < m_active_deferred->size(); ++i)
        {
            const Deferred& DEF = (*m_active_deferred)[i];
            if (DEF.E && xr_stricmp(DEF.E->GetFull(), EName) == 0)
                return true;
        }
    }
    for (u32 I = 0; I < Events_Deferred.size(); I++)
    {
        const Deferred& DEF = Events_Deferred[I];
        if (xr_stricmp(DEF.E->GetFull(), EName) == 0)
            return true;
    }
    return false;
}

void CEventAPI::_destroy()
{
    Dump();
    if (Events.empty())
        Events.clear();
    if (Events_Deferred.empty())
        Events_Deferred.clear();
}
