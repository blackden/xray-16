#pragma once
#ifndef _INCDEF_NETCOMMON_H_
#define _INCDEF_NETCOMMON_H_
#include "xrCore/net_utils.h"
#include "xrNetServer/NET_Shared.h"

// fwd. decl.
class Lock;

struct GameDescriptionData
{
    string128 map_name;
    string128 map_version;
    string512 download_url;
};

#define NET_TAG_MERGED 0xE1
#define NET_TAG_NONMERGED 0xE0

//==============================================================================

class XRNETSERVER_API MultipacketSender
{
public:
    MultipacketSender();
    virtual ~MultipacketSender();

protected:
    void SendPacket(const void* packet_data, u32 packet_sz, u32 flags, u32 timeout);
    void FlushSendBuffer(u32 timeout);
    virtual void _SendTo_LL(const void* data, u32 size, u32 flags, u32 timeout) = 0;

private:
    struct Buffer;

    void _FlushSendBuffer(u32 timeout, Buffer* buf);

    struct Buffer
    {
        Buffer() : last_flags(0) { buffer.B.count = 0; }
        NET_Packet buffer;
        u32 last_flags;
    };

    Buffer _buf;
    Buffer _gbuf;
    Lock* _buf_cs;
};

//==============================================================================

class XRNETSERVER_API MultipacketReciever
{
public:
    virtual ~MultipacketReciever() {}

protected:
    void RecievePacket(const void* packet_data, u32 packet_sz, u32 param = 0);
    virtual void _Recieve(const void* data, u32 data_size, u32 param) = 0;
};

//==============================================================================
#endif // _INCDEF_NETCOMMON_H_
