/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     w32time: which received datagrams count as the NTP server's answer to our request
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Calls the reply check of the service (base/services/w32time/ntpreply.c, built into this test) with a good answer
 * and with answers that differ from it in one point each. No network.
 */

#include <winsock2.h>
#include <apitest.h>
#include <string.h>
#include "ntp.h"

static struct sockaddr_in Server;
static TIMEPACKET Sent;

static void Good(NTPPACKET *Reply, struct sockaddr_in *From)
{
    ZeroMemory(Reply, sizeof(*Reply));
    Reply->LiVnMode = (0 << 6) | (3 << 3) | 4;          /* no leap warning, version 3, server */
    Reply->Stratum = 2;
    Reply->OriginateTimestamp = Sent;
    Reply->ReceiveTimestamp.dwInteger = htonl(0xED000000);
    Reply->TransmitTimestamp.dwInteger = htonl(0xED000001);
    *From = Server;
}

#define CHECK(expect, reply, len, from, fromlen, what) \
    ok(NtpIsValidReply(reply, len, from, fromlen, &Server, &Sent) == (expect), "%s: expected %s\n", what, (expect) ? "accepted" : "refused")

START_TEST(NtpReply)
{
    NTPPACKET Reply;
    struct sockaddr_in From;
    int i;

    ok(sizeof(NTPPACKET) == 48, "NTPPACKET is %u bytes\n", (unsigned)sizeof(NTPPACKET));

    ZeroMemory(&Server, sizeof(Server));
    Server.sin_family = AF_INET;
    Server.sin_port = htons(NTPPORT);
    Server.sin_addr.s_addr = htonl(0xC0000201);           /* 192.0.2.1 */
    Sent.dwInteger = htonl(0xED000000);
    Sent.dwFractional = 0x5A17C3E9;

    Good(&Reply, &From);
    CHECK(TRUE, &Reply, sizeof(Reply), &From, sizeof(From), "the server's answer");
    for (i = 0; i < 3; i++)
    {
        Good(&Reply, &From);
        Reply.LiVnMode = (BYTE)((i << 6) | (4 << 3) | 4);
        CHECK(TRUE, &Reply, sizeof(Reply), &From, sizeof(From), "leap 0-2, version 4");
    }
    Good(&Reply, &From);
    Reply.Stratum = 15;
    CHECK(TRUE, &Reply, sizeof(Reply), &From, sizeof(From), "stratum 15");

    /* length */
    Good(&Reply, &From);
    CHECK(FALSE, &Reply, sizeof(Reply) - 1, &From, sizeof(From), "47 bytes");
    CHECK(FALSE, &Reply, 0, &From, sizeof(From), "0 bytes");
    CHECK(FALSE, &Reply, -1, &From, sizeof(From), "error length");

    /* sender */
    Good(&Reply, &From);
    From.sin_addr.s_addr = htonl(0xC0000202);
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "another address");
    Good(&Reply, &From);
    From.sin_port = htons(124);
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "another port");
    Good(&Reply, &From);
    From.sin_family = AF_INET6;
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "another family");
    Good(&Reply, &From);
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From) - 1, "short address");

    /* mode, leap, stratum */
    for (i = 0; i < 8; i++)
    {
        if (i == 4)
            continue;
        Good(&Reply, &From);
        Reply.LiVnMode = (BYTE)((3 << 3) | i);
        CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "not server mode");
    }
    Good(&Reply, &From);
    Reply.LiVnMode = (3 << 6) | (3 << 3) | 4;
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "leap 3 (not synchronised)");
    Good(&Reply, &From);
    Reply.Stratum = 0;
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "stratum 0 (kiss-o'-death)");
    Good(&Reply, &From);
    Reply.Stratum = 16;
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "stratum 16");
    Good(&Reply, &From);
    Reply.Stratum = 255;
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "stratum 255");

    /* our request */
    Good(&Reply, &From);
    Reply.OriginateTimestamp.dwFractional ^= 1;
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "another fraction");
    Good(&Reply, &From);
    Reply.OriginateTimestamp.dwInteger ^= htonl(1);
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "another second");
    Good(&Reply, &From);
    ZeroMemory(&Reply.OriginateTimestamp, sizeof(Reply.OriginateTimestamp));
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "zero originate");

    /* a time */
    Good(&Reply, &From);
    Reply.TransmitTimestamp.dwInteger = 0;
    CHECK(FALSE, &Reply, sizeof(Reply), &From, sizeof(From), "zero transmit time");

    /* nothing */
    Good(&Reply, &From);
    ok(!NtpIsValidReply(NULL, sizeof(Reply), &From, sizeof(From), &Server, &Sent), "NULL reply accepted\n");
    ok(!NtpIsValidReply(&Reply, sizeof(Reply), NULL, sizeof(From), &Server, &Sent), "NULL sender accepted\n");
}
