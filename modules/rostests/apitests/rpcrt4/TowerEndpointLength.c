/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TowerExplode: the endpoint and address floors of ncalrpc and ncacn_np towers carry at least their
 *              terminating NUL; a floor with an empty right-hand side is refused
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The towers are built with TowerConstruct (empty endpoint and address, so every such floor ends the tower or is
 * followed only by another such floor), then one floor's right-hand side is cut to nothing. The rows run in the
 * test process only. What Windows answers for such a tower is not recorded (VERIFY ON ORACLE); a floor of length 0
 * holds no string at all.
 */

#include <apitest.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <rpc.h>
#include <rpcndr.h>

typedef struct
{
    ULONG tower_length;
    BYTE tower_octet_string[1];
} TOWER;

RPC_STATUS WINAPI TowerExplode(const TOWER *tower, RPC_SYNTAX_IDENTIFIER *object, RPC_SYNTAX_IDENTIFIER *syntax,
                               char **protseq, char **endpoint, char **address);
RPC_STATUS WINAPI TowerConstruct(const RPC_SYNTAX_IDENTIFIER *object, const RPC_SYNTAX_IDENTIFIER *syntax,
                                 const char *protseq, const char *endpoint, const char *address, TOWER **tower);

/* a floor header: count_lhs (2), protid (1), count_rhs (2), packed */
#define FLOOR_HEADER 5

static const RPC_SYNTAX_IDENTIFIER Iface = { {0x12345678, 0x1234, 0x5678, {1, 2, 3, 4, 5, 6, 7, 8}}, {1, 0} };
static const RPC_SYNTAX_IDENTIFIER Ndr = { {0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}}, {2, 0} };

/* A copy of Tower with the floor whose header starts at Floor (an offset into the octets) cut to an empty
   right-hand side: its one NUL byte, right after the header, is removed */
static TOWER *CutFloor(const TOWER *Tower, ULONG Floor)
{
    ULONG Length = Tower->tower_length;
    TOWER *Copy;
    BYTE *p;

    Copy = HeapAlloc(GetProcessHeap(), 0, FIELD_OFFSET(TOWER, tower_octet_string[Length]));
    if (!Copy)
        return NULL;
    p = Copy->tower_octet_string;
    memcpy(p, Tower->tower_octet_string, Floor + FLOOR_HEADER);
    memcpy(p + Floor + FLOOR_HEADER, Tower->tower_octet_string + Floor + FLOOR_HEADER + 1,
           Length - Floor - FLOOR_HEADER - 1);
    p[Floor + 3] = 0;
    p[Floor + 4] = 0;
    Copy->tower_length = Length - 1;
    return Copy;
}

static void Explode(const TOWER *Tower, RPC_STATUS Expected, const char *What)
{
    char *Protseq = NULL, *Endpoint = NULL, *Address = NULL;
    RPC_SYNTAX_IDENTIFIER Object, Syntax;
    RPC_STATUS Status;

    Status = TowerExplode(Tower, &Object, &Syntax, &Protseq, &Endpoint, &Address);
    ok(Status == Expected, "%s: TowerExplode %ld, expected %ld\n", What, Status, Expected);
    if (Status == RPC_S_OK && Expected == RPC_S_OK)
    {
        ok(Endpoint && Endpoint[0] == 0, "%s: endpoint is not empty\n", What);
        ok(!memcmp(&Object, &Iface, sizeof(Iface)), "%s: interface differs\n", What);
    }
    /* only freed: a string of a refused floor is not read */
    if (Protseq) I_RpcFree(Protseq);
    if (Endpoint) I_RpcFree(Endpoint);
    if (Address) I_RpcFree(Address);
}

START_TEST(TowerEndpointLength)
{
    TOWER *Tower = NULL, *Cut;
    RPC_STATUS Status;
    ULONG Length;

    /* ncalrpc: ..., pipe floor (header + "\0") at the end */
    Status = TowerConstruct(&Iface, &Ndr, "ncalrpc", "", NULL, &Tower);
    ok(Status == RPC_S_OK && Tower, "TowerConstruct(ncalrpc): %ld\n", Status);
    if (Status == RPC_S_OK && Tower)
    {
        Length = Tower->tower_length;
        Explode(Tower, RPC_S_OK, "ncalrpc, endpoint \"\"");
        Cut = CutFloor(Tower, Length - FLOOR_HEADER - 1);
        if (Cut)
        {
            Explode(Cut, EPT_S_NOT_REGISTERED, "ncalrpc, empty pipe floor");
            HeapFree(GetProcessHeap(), 0, Cut);
        }
        I_RpcFree(Tower);
        Tower = NULL;
    }

    /* ncacn_np: ..., smb floor (header + "\0"), netbios floor (header + "\0") at the end */
    Status = TowerConstruct(&Iface, &Ndr, "ncacn_np", "", "", &Tower);
    ok(Status == RPC_S_OK && Tower, "TowerConstruct(ncacn_np): %ld\n", Status);
    if (Status == RPC_S_OK && Tower)
    {
        Length = Tower->tower_length;
        Explode(Tower, RPC_S_OK, "ncacn_np, endpoint and address \"\"");
        Cut = CutFloor(Tower, Length - FLOOR_HEADER - 1);
        if (Cut)
        {
            Explode(Cut, EPT_S_NOT_REGISTERED, "ncacn_np, empty netbios floor");
            HeapFree(GetProcessHeap(), 0, Cut);
        }
        Cut = CutFloor(Tower, Length - 2 * (FLOOR_HEADER + 1));
        if (Cut)
        {
            Explode(Cut, EPT_S_NOT_REGISTERED, "ncacn_np, empty smb floor");
            HeapFree(GetProcessHeap(), 0, Cut);
        }
        I_RpcFree(Tower);
    }
}
