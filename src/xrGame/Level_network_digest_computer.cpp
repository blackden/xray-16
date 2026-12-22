#include "StdAfx.h"
#include "Level.h"
#include "xrNetServer/NET_Messages.h"

void CLevel::SendClientDigestToServer()
{
    // The digest used to be an MD5 of the CD key; there is no CD key anymore, so it is always empty.
    NET_Packet P;
    P.w_begin(M_SV_DIGEST);
    m_client_digest = "";
    P.w_stringZ(m_client_digest);
    SecureSend(P, net_flags(TRUE, TRUE, TRUE, TRUE));
}
