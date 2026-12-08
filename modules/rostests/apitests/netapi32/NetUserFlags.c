/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NetUserSetInfo with flags that name no account type keeps the type of the account
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10: level 1008 with UF_SCRIPT | UF_DONT_EXPIRE_PASSWD (0x10001) reads back as 0x10201 and with
 * flags 0 as 0x201: the normal account type stays and UF_SCRIPT is always set.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <lmaccess.h>
#include <lmerr.h>
#include <lmapibuf.h>

#define TEST_USER  L"NetUserFlagsTest"
#define TEST_PW    L"Pw#Flags1x"

static DWORD GetFlags(void)
{
    LPUSER_INFO_1 Info = NULL;
    DWORD Flags = 0xFFFFFFFF;

    if (NetUserGetInfo(NULL, TEST_USER, 1, (LPBYTE *)&Info) == NERR_Success)
    {
        Flags = Info->usri1_flags;
        NetApiBufferFree(Info);
    }
    return Flags;
}

static void SetFlags1008(DWORD Flags, NET_API_STATUS Expected, const char *What)
{
    USER_INFO_1008 Info = { Flags };
    DWORD ParmErr = 0;
    NET_API_STATUS Status;

    Status = NetUserSetInfo(NULL, TEST_USER, 1008, (LPBYTE)&Info, &ParmErr);
    ok(Status == Expected, "%s: NetUserSetInfo returned %lu\n", What, Status);
}

START_TEST(NetUserFlags)
{
    USER_INFO_1 Info = { 0 };
    NET_API_STATUS Status;
    DWORD ParmErr = 0, Flags;

    NetUserDel(NULL, TEST_USER);
    Info.usri1_name = TEST_USER;
    Info.usri1_password = TEST_PW;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT;
    Status = NetUserAdd(NULL, 1, (LPBYTE)&Info, &ParmErr);
    ok(Status == NERR_Success, "NetUserAdd returned %lu\n", Status);
    if (Status != NERR_Success)
        return;

    Flags = GetFlags();
    ok(Flags == (UF_SCRIPT | UF_NORMAL_ACCOUNT), "added: 0x%lx\n", Flags);

    SetFlags1008(UF_SCRIPT | UF_DONT_EXPIRE_PASSWD, NERR_Success, "no type, never expires");
    Flags = GetFlags();
    ok(Flags == (UF_SCRIPT | UF_DONT_EXPIRE_PASSWD | UF_NORMAL_ACCOUNT), "no type, never expires: 0x%lx\n", Flags);

    SetFlags1008(0, NERR_Success, "flags 0");
    Flags = GetFlags();
    ok(Flags == (UF_SCRIPT | UF_NORMAL_ACCOUNT), "flags 0: 0x%lx\n", Flags);

    SetFlags1008(UF_SCRIPT | UF_NORMAL_ACCOUNT | UF_DONT_EXPIRE_PASSWD, NERR_Success, "type named");
    Flags = GetFlags();
    ok(Flags == (UF_SCRIPT | UF_DONT_EXPIRE_PASSWD | UF_NORMAL_ACCOUNT), "type named: 0x%lx\n", Flags);

    NetUserDel(NULL, TEST_USER);
}
