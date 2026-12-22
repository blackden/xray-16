#include "stdafx.h"

#include "NET_Client.h"
#include "NET_Common.h"
#include "NET_Messages.h"
#include "xrCore/Threading/Lock.hpp"

#ifdef CONFIG_PROFILE_LOCKS
INetQueue::INetQueue() : pcs(xr_new<Lock>(MUTEX_PROFILE_ID(INetQueue)))
#else
INetQueue::INetQueue() : pcs(xr_new<Lock>())
#endif
{
    unused.reserve(128);
    for (int i = 0; i < 16; i++)
        unused.push_back(xr_new<NET_Packet>());
}

INetQueue::~INetQueue()
{
    pcs->Enter();
    for (NET_Packet* packet : unused)
        xr_delete(packet);
    for (NET_Packet* packet : ready)
        xr_delete(packet);
    pcs->Leave();
    xr_delete(pcs);
}

// Expected to be called between LockQ()/UnlockQ().
NET_Packet* INetQueue::Create()
{
    if (unused.empty())
    {
        ready.push_back(xr_new<NET_Packet>());
    }
    else
    {
        ready.push_back(unused.back());
        unused.pop_back();
    }
    return ready.back();
}

NET_Packet* INetQueue::Create(const NET_Packet& _other)
{
    pcs->Enter();
    NET_Packet* P = Create();
    CopyMemory(P, &_other, sizeof(NET_Packet));
    pcs->Leave();
    return P;
}

NET_Packet* INetQueue::Retreive()
{
    return ready.empty() ? nullptr : ready.front();
}

void INetQueue::Release()
{
    VERIFY(!ready.empty());
    NET_Packet* P = ready.front();
    P->B.count = 0;
    ready.pop_front();
    unused.push_back(P); // recycle: Create() reuses it instead of leaking one packet per message
}

void INetQueue::LockQ()
{
    pcs->Enter();
}

void INetQueue::UnlockQ()
{
    pcs->Leave();
}

const u32 syncQueueSize = 512;

class syncQueue
{
    u32 table[syncQueueSize];
    u32 write;
    u32 count;

public:
    syncQueue() { clear(); }

    void push(u32 value)
    {
        table[write++] = value;
        if (write == syncQueueSize)
            write = 0;

        if (count <= syncQueueSize)
            count++;
    }

    u32* begin() { return table; }
    u32* end() { return table + count; }
    u32 size() const { return count; }

    void clear()
    {
        write = 0;
        count = 0;
    }
} net_DeltaArray;

//-------
XRNETSERVER_API Flags32 psNET_Flags = {0};
XRNETSERVER_API int psNET_ClientUpdate = 30; // FPS
XRNETSERVER_API bool psNET_direct_connect = false;

//------------------------------------------------------------------------------

void IPureClient::_SendTo_LL(const void* data, u32 size, u32 flags, u32 timeout)
{
    IPureClient::SendTo_LL(const_cast<void*>(data), size, flags, timeout);
}

//------------------------------------------------------------------------------

void IPureClient::_Recieve(const void* data, u32 data_size, u32 /*param*/)
{
    MSYS_PING* cfg = (MSYS_PING*)data;
    net_Statistic.dwBytesReceived += data_size;

    if ((data_size >= 2 * sizeof(u32)) && (cfg->sign1 == 0x12071980) && (cfg->sign2 == 0x26111975))
    {
        // Internal system message
        if (data_size == sizeof(MSYS_PING))
        {
            // It is reverted(server) ping
            u32 time = TimerAsync(device_timer);
            u32 ping = time - (cfg->dwTime_ClientSend);
            u32 delta = cfg->dwTime_Server + ping / 2 - time;

            net_DeltaArray.push(delta);
            Sync_Average();
            return;
        }

        if (data_size == sizeof(MSYS_CONFIG))
        {
            net_Connected = EnmConnectionCompleted;
            return;
        }
        Msg("! Unknown system message");
    }
    if (net_Connected == EnmConnectionCompleted)
        OnMessage(const_cast<void*>(data), data_size);
}

//==============================================================================
IPureClient::IPureClient(CTimer* timer) : net_Statistic(timer)
{
    device_timer = timer;
    net_Connected = EnmConnectionWait;
    net_Syncronised = false;
    net_Disconnected = false;
    net_TimeDelta_User = 0;
    net_Time_LastUpdate = 0;
    net_TimeDelta = 0;
    net_TimeDelta_Calculated = 0;
}

IPureClient::~IPureClient()
{
    psNET_direct_connect = false;
}

bool IPureClient::Connect(pcstr options)
{
    R_ASSERT(options);
    net_Disconnected = false;

    // Only the in-process single-player loopback session is supported:
    // psNET_direct_connect is raised by IPureServer::Connect() for '/single' sessions.
    if (!psNET_direct_connect)
    {
        Msg("! IPureClient: only local '/single' sessions are supported");
        return false;
    }

    net_TimeDelta = 0;
    return true;
}

void IPureClient::Disconnect()
{
    net_Connected = EnmConnectionWait;
    net_Syncronised = false;
}

HRESULT IPureClient::net_Handler(u32 /*dwMessageType*/, PVOID /*pMessage*/)
{
    return S_OK;
}

void IPureClient::OnMessage(void* data, u32 size)
{
    net_Queue.LockQ();
    NET_Packet* P = net_Queue.Create();

    P->construct(data, size);
    P->timeReceive = timeServer_Async();

    u16 m_type;
    P->r_begin(m_type);
    net_Queue.UnlockQ();
}

void IPureClient::timeServer_Correct(u32 sv_time, u32 cl_time)
{
    u32 ping = net_Statistic.getPing();
    u32 delta = sv_time + ping / 2 - cl_time;
    net_DeltaArray.push(delta);
    Sync_Average();
}

// There is no transport: CLevel::Send delivers loopback traffic directly to the in-process server.
void IPureClient::SendTo_LL(void* /*data*/, u32 size, u32 /*dwFlags*/, u32 /*dwTimeout*/)
{
    if (net_Disconnected)
        return;

    net_Statistic.dwBytesSended += size;
}

void IPureClient::Send(NET_Packet& packet, u32 dwFlags, u32 dwTimeout)
{
    SendPacket(packet.B.data, packet.B.count, dwFlags, dwTimeout);
}

void IPureClient::Flush_Send_Buffer()
{
    FlushSendBuffer(0);
}

bool IPureClient::net_HasBandwidth()
{
    if (net_Disconnected || 0 == psNET_ClientUpdate)
        return false;

    const u32 dwTime = TimeGlobal(device_timer);
    u32 dwInterval = 1000 / psNET_ClientUpdate;
    if (psNET_Flags.test(NETFLAG_MINIMIZEUPDATES))
        dwInterval = 1000; // approx 3 times per second

    if ((dwTime - net_Time_LastUpdate) > dwInterval)
    {
        net_Time_LastUpdate = dwTime;
        return true;
    }
    return false;
}

void IPureClient::UpdateStatistic() {}

void IPureClient::Sync_Thread() {}

void IPureClient::Sync_Average() {}

void IPureClient::net_Syncronize()
{
    net_Syncronised = false;
    net_DeltaArray.clear();
    Threading::SpawnThread("network-time-sync", [this] { Sync_Thread(); });
}

bool IPureClient::net_isDisconnected() const
{
    return net_Disconnected;
}

void IPureClient::ClearStatistic()
{
    net_Statistic.Clear();
}
bool IPureClient::net_IsSyncronised()
{
    return net_Syncronised;
}
