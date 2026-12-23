#pragma once
#pragma pack(push, 1)

#define DPNSEND_IMMEDIATELLY 0x0100

IC u32 net_flags(bool bReliable = false, bool bSequental = true, bool bHighPriority = false,
                 bool bSendImmediatelly = false)
{
    return 0;
}

struct MSYS_CONFIG
{
    u32 sign1; // 0x12071980;
    u32 sign2; // 0x26111975;
};

struct MSYS_PING
{
    u32 sign1; // 0x12071980;
    u32 sign2; // 0x26111975;
    u32 dwTime_ClientSend;
    u32 dwTime_Server;
    u32 dwTime_ClientReceive;
};

#pragma pack(pop)
