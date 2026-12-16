/*
 * PROJECT:     ReactOS W32Time Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     NTP packet layout and the checks of a reply
 * COPYRIGHT:   Copyright 2006 Ged Murphy <gedmurphy@gmail.com>
 *              Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _W32TIME_NTP_H
#define _W32TIME_NTP_H

/* Needs the basic Windows types (windef.h) first */

#define NTPPORT 123

// NTP timestamp
typedef struct _TIMEPACKET
{
  DWORD dwInteger;
  DWORD dwFractional;
} TIMEPACKET, *PTIMEPACKET;

// NTP packet
typedef struct _NTPPACKET
{
  BYTE LiVnMode;
  BYTE Stratum;
  char Poll;
  char Precision;
  long RootDelay;
  long RootDispersion;
  char ReferenceID[4];
  TIMEPACKET ReferenceTimestamp;
  TIMEPACKET OriginateTimestamp;
  TIMEPACKET ReceiveTimestamp;
  TIMEPACKET TransmitTimestamp;
}NTPPACKET, *PNTPPACKET;

struct sockaddr_in;

/* Is Reply (Length bytes, from From) the answer of Server to the request whose transmit timestamp was Sent? */
BOOL
NtpIsValidReply(const NTPPACKET *Reply,
                INT Length,
                const struct sockaddr_in *From,
                INT FromLength,
                const struct sockaddr_in *Server,
                const TIMEPACKET *Sent);

#endif /* _W32TIME_NTP_H */
