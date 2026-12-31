/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test list for combase
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_ActivationFilter(void);
extern void func_ApartmentEndpoint(void);
extern void func_ApartmentWindowCalls(void);
extern void func_ComAccessDescriptor(void);
extern void func_DcomLaunchPermission(void);
extern void func_InprocLoadFailure(void);
extern void func_LocalServerStartup(void);
extern void func_RoFailFast(void);
extern void func_RotPerUser(void);
extern void func_RpcssRegisterNull(void);
extern void func_RpcssRegisterObject(void);
extern void func_RpcssRevoke(void);
extern void func_StubMethodNumber(void);
extern void func_StubReleaseInCall(void);
extern void func_WireHandles(void);

const struct test winetest_testlist[] =
{
    { "ActivationFilter", func_ActivationFilter },
    { "ApartmentEndpoint", func_ApartmentEndpoint },
    { "ApartmentWindowCalls", func_ApartmentWindowCalls },
    { "ComAccessDescriptor", func_ComAccessDescriptor },
    { "DcomLaunchPermission", func_DcomLaunchPermission },
    { "InprocLoadFailure", func_InprocLoadFailure },
    { "LocalServerStartup", func_LocalServerStartup },
    { "RoFailFast", func_RoFailFast },
    { "RotPerUser", func_RotPerUser },
    { "RpcssRegisterNull", func_RpcssRegisterNull },
    { "RpcssRegisterObject", func_RpcssRegisterObject },
    { "RpcssRevoke", func_RpcssRevoke },
    { "StubMethodNumber", func_StubMethodNumber },
    { "StubReleaseInCall", func_StubReleaseInCall },
    { "WireHandles", func_WireHandles },

    { 0, 0 }
};
