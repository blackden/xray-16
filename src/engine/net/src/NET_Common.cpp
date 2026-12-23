#include "stdafx.h"

#include "xrNetServer/NET_Common.h"
#include "xrNetServer/NET_Messages.h"
#include "xrCore/Threading/Lock.hpp"

//==============================================================================

#pragma pack(push, 1)
struct MultipacketHeader
{
    u8 tag;
    u16 unpacked_size;
};
#pragma pack(pop)

//==============================================================================

static const unsigned MaxMultipacketSize = 32768;

//------------------------------------------------------------------------------

#ifdef CONFIG_PROFILE_LOCKS
MultipacketSender::MultipacketSender() : _buf_cs(xr_new<Lock>(MUTEX_PROFILE_ID(MultipacketSender))) {}
#else
MultipacketSender::MultipacketSender() : _buf_cs(xr_new<Lock>()) {}
#endif

MultipacketSender::~MultipacketSender()
{
    xr_delete(_buf_cs);
}

// Loopback traffic never goes through the multipacket buffers (xrServer::SendTo_LL and CLevel::Send
// deliver packets in-process), so there is nothing to buffer here.
void MultipacketSender::SendPacket(const void* /*packet_data*/, u32 /*packet_sz*/, u32 /*flags*/, u32 /*timeout*/)
{
    _buf_cs->Enter();
    _buf_cs->Leave();
}

//------------------------------------------------------------------------------

void MultipacketSender::FlushSendBuffer(u32 timeout)
{
    _buf_cs->Enter();

    _FlushSendBuffer(timeout, &_buf);
    _FlushSendBuffer(timeout, &_gbuf);

    _buf_cs->Leave();
}

//------------------------------------------------------------------------------

void MultipacketSender::_FlushSendBuffer(u32 timeout, Buffer* buf)
{
    // expected to be called between '_buf_cs' enter/leave
    if (!buf->buffer.B.count)
        return;

    u8 packet_data[MaxMultipacketSize];
    MultipacketHeader* header = (MultipacketHeader*)packet_data;

    const u32 data_size = buf->buffer.B.count;
    R_ASSERT(data_size < sizeof(packet_data) - sizeof(MultipacketHeader));

    CopyMemory(packet_data + sizeof(MultipacketHeader), buf->buffer.B.data, data_size);
    header->tag = NET_TAG_MERGED;
    header->unpacked_size = (u16)data_size;

    _SendTo_LL(packet_data, data_size + sizeof(MultipacketHeader), buf->last_flags, timeout);
    buf->buffer.B.count = 0;
}

//------------------------------------------------------------------------------

void MultipacketReciever::RecievePacket(const void* packet_data, u32 packet_sz, u32 param)
{
    const MultipacketHeader* header = (const MultipacketHeader*)packet_data;

    if (header->tag != NET_TAG_MERGED && header->tag != NET_TAG_NONMERGED)
        return;

    R_ASSERT(packet_sz >= sizeof(MultipacketHeader));
    R_ASSERT(header->unpacked_size <= packet_sz - sizeof(MultipacketHeader));

    const bool is_multi_packet = header->tag == NET_TAG_MERGED;
    const u8* dat = (const u8*)packet_data + sizeof(MultipacketHeader);
    u32 processed_sz = 0;

    while (processed_sz < header->unpacked_size)
    {
        u32 size = is_multi_packet ? u32(*(const u16*)dat) : header->unpacked_size;

        if (is_multi_packet)
            dat += sizeof(u16);

        _Recieve(dat, size, param);

        dat += size;
        processed_sz += size + ((is_multi_packet) ? sizeof(u16) : 0);
    }
}
