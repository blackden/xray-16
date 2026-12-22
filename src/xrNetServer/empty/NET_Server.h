#pragma once

#include "../NET_Common.h"
#include "../NET_PlayersMonitor.h"
#include "../NET_Shared.h"

// In-memory loopback server for single-player A-Life: the client (CLevel) and the server (xrServer)
// live in one process and exchange packets directly (xrServer::SendTo_LL -> CLevel::OnMessage).
// No sockets, ports, bans or IP filtering.

struct SClientConnectData
{
    ClientID clientID;
    string64 name;
    string64 pass;
    u32 process_id;

    SClientConnectData()
    {
        name[0] = pass[0] = 0;
        process_id = 0;
    }
};

// -----------------------------------------------------

class IPureServer;

class XRNETSERVER_API IClient : public MultipacketSender
{
public:
    struct Flags
    {
        u32 bLocal : 1;
        u32 bConnected : 1;
        u32 bReconnect : 1;
        u32 bVerified : 1;
    };

    IClient(CTimer* timer);
    virtual ~IClient();

    IClientStatistic stats;

    ClientID ID;
    string128 m_guid;
    shared_str name;
    shared_str pass;

    Flags flags; // local/host/normal
    u32 dwTime_LastUpdate;

    u32 process_id;

    IPureServer* server;

    using MultipacketSender::FlushSendBuffer;
    using MultipacketSender::SendPacket;

private:
    void _SendTo_LL(const void* data, u32 size, u32 flags, u32 timeout) override;
};

IC bool operator==(IClient const* pClient, ClientID const& ID)
{
    return pClient->ID == ID;
}

class XRNETSERVER_API IServerStatistic
{
public:
    void clear()
    {
        bytes_out = bytes_out_real = 0;
        bytes_in = bytes_in_real = 0;

        dwBytesSended = 0;
        dwSendTime = 0;
        dwBytesPerSec = 0;
    }

    u32 bytes_out, bytes_out_real;
    u32 bytes_in, bytes_in_real;

    u32 dwBytesSended;
    u32 dwSendTime;
    u32 dwBytesPerSec;
};

//==============================================================================

struct ClientIdSearchPredicate
{
    ClientID clientId;
    ClientIdSearchPredicate(ClientID clientIdToSearch) : clientId(clientIdToSearch) {}
    bool operator()(IClient* client) const { return client->ID == clientId; }
};

class CSE_Abstract;
class CServerInfo;
class IServerGameState;

class XRNETSERVER_API IPureServer : private MultipacketReciever
{
public:
    enum EConnect
    {
        ErrConnect,
        ErrMax,
        ErrNoError = ErrMax,
    };

protected:
    shared_str connect_options;

    PlayersMonitor net_players;
    IClient* SV_Client;

    Lock csMessage;

    void client_link_aborted(ClientID ID);
    void client_link_aborted(IClient* C);

    // Statistic
    IServerStatistic stats;
    CTimer* device_timer;
    bool m_bDedicated;

    IClient* ID_to_client(ClientID ID, bool ScanAll = false);

    virtual IClient* new_client(SClientConnectData* cl_data) = 0;

public:
    IPureServer(CTimer* timer, bool Dedicated = false);
    virtual ~IPureServer();
    HRESULT net_Handler(u32 dwMessageType, PVOID pMessage);

    virtual EConnect Connect(pcstr session_name, GameDescriptionData& game_descr);
    virtual void Disconnect();

    // send
    virtual void SendTo_LL(ClientID ID, void* data, u32 size, u32 dwFlags = 0x0008 /*DPNSEND_GUARANTEED*/,
                           u32 dwTimeout = 0);
    virtual void SendTo_Buf(ClientID ID, void* data, u32 size, u32 dwFlags = 0x0008 /*DPNSEND_GUARANTEED*/,
                            u32 dwTimeout = 0);
    virtual void Flush_Clients_Buffers();

    void SendTo(ClientID ID, NET_Packet& P, u32 dwFlags = 0x0008 /*DPNSEND_GUARANTEED*/, u32 dwTimeout = 0);
    void SendBroadcast_LL(ClientID exclude, void* data, u32 size, u32 dwFlags = 0x0008 /*DPNSEND_GUARANTEED*/);
    virtual void SendBroadcast(ClientID exclude, NET_Packet& P, u32 dwFlags = 0x0008 /*DPNSEND_GUARANTEED*/);

    // statistic
    const IServerStatistic* GetStatistic() const { return &stats; }
    void ClearStatistic();
    void UpdateClientStatistic(IClient* C);

    // extended functionality
    virtual u32 OnMessage(NET_Packet& P, ClientID sender); // Non-Zero means broadcasting with "flags" as returned
    virtual void OnCL_Connected(IClient* C);
    virtual void OnCL_Disconnected(IClient* C);
    virtual bool OnCL_QueryHost() { return true; }
    virtual IClient* client_Create() = 0;        // create client info
    virtual void client_Replicate() = 0;         // replicate current state to client
    virtual void client_Destroy(IClient* C) = 0; // destroy client info

    bool HasBandwidth(IClient* C);

    virtual bool DisconnectClient(IClient* C, pcstr Reason);

    virtual bool Check_ServerAccess(IClient* CL, string512& reason) { return true; }
    virtual void Assign_ServerType(string512& res) {}
    virtual void GetServerInfo(CServerInfo* si) {}

    u32 GetClientsCount() { return net_players.ClientsCount(); }
    IClient* GetServerClient() const { return SV_Client; }

    template <typename SearchPredicate> IClient* FindClient(SearchPredicate const& predicate)
    {
        return net_players.GetFoundClient(predicate);
    }

    template <typename ActionFunctor> void ForEachClientDo(ActionFunctor& action)
    {
        net_players.ForEachClientDo(action);
    }

    template <typename SenderFunctor> void ForEachClientDoSender(SenderFunctor& action)
    {
        csMessage.Enter();
#ifdef DEBUG
        sender_functor_invoked = true;
#endif
        net_players.ForEachClientDo(action);
#ifdef DEBUG
        sender_functor_invoked = false;
#endif
        csMessage.Leave();
    }

#ifdef DEBUG
    bool IsPlayersMonitorLockedByMe() const
    {
        return net_players.IsCurrentThreadIteratingOnClients() && !sender_functor_invoked;
    };
#endif

    IClient* GetClientByID(ClientID clientId) { return net_players.GetFoundClient(ClientIdSearchPredicate(clientId)); }

    const shared_str& GetConnectOptions() const { return connect_options; }
    virtual IServerGameState* GetGameState() = 0;
    virtual u16 PerformIDgen(u16 ID) = 0;
    virtual void FreeID(u16 ID, u32 time) = 0;

    virtual CSE_Abstract* entity_Create(pcstr name) = 0;
    virtual void entity_Destroy(CSE_Abstract*& entity) = 0;

    virtual void Perform_destroy(CSE_Abstract* entity, u32 mode) = 0;
    virtual CSE_Abstract* Process_spawn(NET_Packet& packet, ClientID sender, bool mainEntityAsParent = false,
                                        CSE_Abstract* currentEntity = nullptr) = 0;

private:
#ifdef DEBUG
    bool sender_functor_invoked;
#endif

    void _Recieve(const void* data, u32 data_size, u32 param) override;
};
