#include "stdafx.h"

#include "xrNetServer/empty/NET_Server.h"
#include "xrNetServer/NET_Common.h"
#include "xrNetServer/NET_Messages.h"

int psNET_ServerUpdate = 30; // FPS

ClientID BroadcastCID(0xffffffff);

IClient::IClient(CTimer* timer) : stats(timer), server(nullptr)
{
    dwTime_LastUpdate = 0;
    flags.bLocal = FALSE;
    flags.bConnected = FALSE;
    flags.bReconnect = FALSE;
    flags.bVerified = TRUE;
}

IClient::~IClient() {}

struct ClientStatisticImpl
{
    u32 mps_receive, mps_receive_base;
    u32 mps_send, mps_send_base;
    u32 dwBaseTime;
    CTimer* device_timer;
};

IClientStatistic::IClientStatistic()
    : m_pimpl(xr_new<ClientStatisticImpl>()), dwTimesBlocked(0), dwBytesSended(0), dwBytesSendedPerSec(0),
      dwBytesReceived(0), dwBytesReceivedPerSec(0)
{
    *m_pimpl = {};
}

IClientStatistic::IClientStatistic(CTimer* timer)
    : m_pimpl(xr_new<ClientStatisticImpl>()), dwTimesBlocked(0), dwBytesSended(0), dwBytesSendedPerSec(0),
      dwBytesReceived(0), dwBytesReceivedPerSec(0)
{
    *m_pimpl = {};
    m_pimpl->device_timer = timer;
    m_pimpl->dwBaseTime = TimeGlobal(m_pimpl->device_timer);
}

IClientStatistic::IClientStatistic(const IClientStatistic& rhs)
    : m_pimpl(xr_new<ClientStatisticImpl>()), dwTimesBlocked(rhs.dwTimesBlocked), dwBytesSended(rhs.dwBytesSended),
      dwBytesSendedPerSec(rhs.dwBytesSendedPerSec), dwBytesReceived(rhs.dwBytesReceived),
      dwBytesReceivedPerSec(rhs.dwBytesReceivedPerSec)
{
    *m_pimpl = *rhs.m_pimpl;
}

IClientStatistic::~IClientStatistic()
{
    xr_delete(m_pimpl);
}

u32 IClientStatistic::getPing() const
{
    return 0;
}
u32 IClientStatistic::getBPS() const
{
    return 0;
}
u32 IClientStatistic::getPeakBPS() const
{
    return 0;
}
u32 IClientStatistic::getDroppedCount() const
{
    return 0;
}
u32 IClientStatistic::getRetriedCount() const
{
    return 0;
}
u32 IClientStatistic::getMPS_Receive() const
{
    return m_pimpl->mps_receive;
}
u32 IClientStatistic::getMPS_Send() const
{
    return m_pimpl->mps_send;
}
u32 IClientStatistic::getReceivedPerSec() const
{
    return dwBytesReceivedPerSec;
}
u32 IClientStatistic::getSendedPerSec() const
{
    return dwBytesSendedPerSec;
}

void IClientStatistic::Clear()
{
    CTimer* const saved_timer = m_pimpl->device_timer;
    *m_pimpl = {};
    m_pimpl->device_timer = saved_timer;
    m_pimpl->dwBaseTime = TimeGlobal(m_pimpl->device_timer);
    dwTimesBlocked = 0;
    dwBytesSended = 0;
    dwBytesSendedPerSec = 0;
    dwBytesReceived = 0;
    dwBytesReceivedPerSec = 0;
}

//------------------------------------------------------------------------------

void IClient::_SendTo_LL(const void* data, u32 size, u32 flags, u32 timeout)
{
    R_ASSERT(server);
    server->IPureServer::SendTo_LL(ID, const_cast<void*>(data), size, flags, timeout);
}

//------------------------------------------------------------------------------
IClient* IPureServer::ID_to_client(ClientID ID, bool /*ScanAll*/)
{
    if (0 == ID.value())
        return nullptr;
    return GetClientByID(ID);
}

void IPureServer::_Recieve(const void* data, u32 data_size, u32 param)
{
    if (data_size >= NET_PacketSizeLimit)
    {
        Msg("! too large packet size[%d] received", data_size);
        return;
    }

    NET_Packet packet;
    ClientID id;

    id.set(param);
    packet.construct(data, data_size);
    csMessage.Enter();
    u32 result = OnMessage(packet, id);
    csMessage.Leave();

    if (result)
        SendBroadcast(id, packet, result);
}

//==============================================================================
#ifdef CONFIG_PROFILE_LOCKS
IPureServer::IPureServer(CTimer* timer, bool Dedicated)
    : csMessage(MUTEX_PROFILE_ID(csMessage)), m_bDedicated(Dedicated)
#else
IPureServer::IPureServer(CTimer* timer, bool Dedicated) : m_bDedicated(Dedicated)
#endif
{
    device_timer = timer;
    stats.clear();
    stats.dwSendTime = TimeGlobal(device_timer);
    SV_Client = nullptr;
#ifdef DEBUG
    sender_functor_invoked = false;
#endif
}

IPureServer::~IPureServer()
{
    SV_Client = nullptr;
    psNET_direct_connect = false;
}

IPureServer::EConnect IPureServer::Connect(pcstr options, GameDescriptionData& /*game_descr*/)
{
    connect_options = options;

    // Only the in-process single-player loopback session is supported.
    psNET_direct_connect = strstr(options, "/single") != nullptr;
    if (!psNET_direct_connect)
    {
        Msg("! IPureServer: only local '/single' sessions are supported");
        return ErrConnect;
    }

    return ErrNoError;
}

void IPureServer::Disconnect() {}

HRESULT IPureServer::net_Handler(u32 /*dwMessageType*/, PVOID /*pMessage*/)
{
    return S_OK;
}

void IPureServer::Flush_Clients_Buffers()
{
    struct LocalSenderFunctor
    {
        static void FlushBuffer(IClient* client) { client->FlushSendBuffer(0); }
    };

    net_players.ForEachClientDo(LocalSenderFunctor::FlushBuffer);
}

void IPureServer::SendTo_Buf(ClientID id, void* data, u32 size, u32 dwFlags, u32 dwTimeout)
{
    IClient* tmp_client = net_players.GetFoundClient(ClientIdSearchPredicate(id));
    VERIFY(tmp_client);
    tmp_client->SendPacket(data, size, dwFlags, dwTimeout);
}

// There is no transport: xrServer::SendTo_LL overrides this and delivers local traffic directly to the level.
void IPureServer::SendTo_LL(ClientID /*ID*/, void* /*data*/, u32 /*size*/, u32 /*dwFlags*/, u32 /*dwTimeout*/) {}

void IPureServer::SendTo(ClientID ID, NET_Packet& P, u32 dwFlags, u32 dwTimeout)
{
    SendTo_LL(ID, P.B.data, P.B.count, dwFlags, dwTimeout);
}

void IPureServer::SendBroadcast_LL(ClientID exclude, void* data, u32 size, u32 dwFlags)
{
    struct ClientExcluderPredicate
    {
        ClientID id_to_exclude;
        ClientExcluderPredicate(ClientID exclude) : id_to_exclude(exclude) {}

        bool operator()(IClient* client)
        {
            if (client->ID == id_to_exclude)
                return false;
            if (!client->flags.bConnected)
                return false;
            return true;
        }
    };

    struct ClientSenderFunctor
    {
        IPureServer* m_owner;
        void* m_data;
        u32 m_size;
        u32 m_dwFlags;

        ClientSenderFunctor(IPureServer* owner, void* data, u32 size, u32 dwFlags)
            : m_owner(owner), m_data(data), m_size(size), m_dwFlags(dwFlags)
        {
        }

        void operator()(IClient* client) { m_owner->SendTo_LL(client->ID, m_data, m_size, m_dwFlags); }
    };

    ClientSenderFunctor temp_functor(this, data, size, dwFlags);
    net_players.ForFoundClientsDo(ClientExcluderPredicate(exclude), temp_functor);
}

void IPureServer::SendBroadcast(ClientID exclude, NET_Packet& P, u32 dwFlags)
{
    SendBroadcast_LL(exclude, P.B.data, P.B.count, dwFlags);
}

u32 IPureServer::OnMessage(NET_Packet& /*P*/, ClientID /*sender*/)
{
    return 0;
}

void IPureServer::OnCL_Connected(IClient* CL)
{
    Msg("* Player 0x%08x connected.\n", CL->ID.value());
}
void IPureServer::OnCL_Disconnected(IClient* CL)
{
    Msg("* Player 0x%08x disconnected.\n", CL->ID.value());
}

bool IPureServer::HasBandwidth(IClient* C)
{
    // Loopback has unlimited bandwidth: every update may be sent.
    UpdateClientStatistic(C);
    C->dwTime_LastUpdate = TimeGlobal(device_timer);
    return true;
}

void IPureServer::UpdateClientStatistic(IClient* /*C*/) {}

void IPureServer::ClearStatistic()
{
    stats.clear();
    struct StatsClearFunctor
    {
        static void Clear(IClient* client) { client->stats.Clear(); }
    };
    net_players.ForEachClientDo(StatsClearFunctor::Clear);
}

bool IPureServer::DisconnectClient(IClient* C, pcstr /*Reason*/)
{
    return C != nullptr;
}
