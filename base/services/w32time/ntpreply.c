/*
 * PROJECT:     ReactOS W32Time Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Checks that a received datagram is the NTP server's answer to our request
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Kept apart from the socket code so that a test can call it with good and malformed replies.
 */

#include <winsock2.h>
#include "ntp.h"

#define NTP_MODE_SERVER   4
#define NTP_LEAP_UNSYNCED 3
#define NTP_STRATUM_MAX   15

BOOL
NtpIsValidReply(const NTPPACKET *Reply,
                INT Length,
                const struct sockaddr_in *From,
                INT FromLength,
                const struct sockaddr_in *Server,
                const TIMEPACKET *Sent)
{
    if (!Reply || !From || !Server || !Sent)
        return FALSE;

    /* A whole packet; anything shorter would leave fields unset */
    if (Length < (INT)sizeof(NTPPACKET))
        return FALSE;

    /* From the address and port the request went to */
    if (FromLength < (INT)sizeof(struct sockaddr_in) ||
        From->sin_family != AF_INET ||
        From->sin_addr.s_addr != Server->sin_addr.s_addr ||
        From->sin_port != Server->sin_port)
        return FALSE;

    /* A server's answer, from a synchronised server (leap 3 = clock not synchronised, stratum 0 = kiss-o'-death,
     * 16 and more = unsynchronised) */
    if ((Reply->LiVnMode & 0x07) != NTP_MODE_SERVER)
        return FALSE;
    if (((Reply->LiVnMode >> 6) & 0x03) == NTP_LEAP_UNSYNCED)
        return FALSE;
    if (Reply->Stratum < 1 || Reply->Stratum > NTP_STRATUM_MAX)
        return FALSE;

    /* The answer to our request: the server copies our transmit timestamp into the originate timestamp */
    if (Reply->OriginateTimestamp.dwInteger != Sent->dwInteger ||
        Reply->OriginateTimestamp.dwFractional != Sent->dwFractional)
        return FALSE;

    /* And it carries a time */
    if (Reply->TransmitTimestamp.dwInteger == 0)
        return FALSE;

    return TRUE;
}
