/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The share information of NetrShareAdd is described by the Level argument
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The requests are made with the generated client of \pipe\srvsvc, because NetShareAdd refuses most levels itself.
 */

#include <apitest.h>

#include <rpc.h>
#include <srvsvc_c.h>

#define SHARE_NAME L"apitest_levels"

handle_t __RPC_USER SRVSVC_HANDLE_bind(SRVSVC_HANDLE SystemName)
{
    handle_t Binding = NULL;
    WCHAR *String;

    if (RpcStringBindingComposeW(NULL, L"ncacn_np", SystemName, L"\\pipe\\srvsvc", NULL, &String) == RPC_S_OK)
    {
        RpcBindingFromStringBindingW(String, &Binding);
        RpcStringFreeW(&String);
    }
    return Binding;
}

void __RPC_USER SRVSVC_HANDLE_unbind(SRVSVC_HANDLE SystemName, handle_t Binding)
{
    RpcBindingFree(&Binding);
}

/* the result of the call, or 0 and the exception that the RPC runtime raised */
static DWORD ShareAdd(DWORD Level, SHARE_INFO *Info, DWORD *Exception)
{
    DWORD Error = 0, Parameter = 0;

    *Exception = 0;
    RpcTryExcept
    {
        Error = NetrShareAdd(NULL, Level, Info, &Parameter);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        *Exception = RpcExceptionCode();
    }
    RpcEndExcept;
    return Error;
}

static DWORD ShareDel(void)
{
    WCHAR Name[] = SHARE_NAME;
    DWORD Error;

    RpcTryExcept
    {
        Error = NetrShareDel(NULL, Name, 0);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept;
    return Error;
}

static void Test_Level(DWORD Level, SHARE_INFO *Info)
{
    DWORD Error, Exception;

    Error = ShareAdd(Level, Info, &Exception);
    trace("level %lu: error %lu, exception %lu\n", Level, Error, Exception);
    ok(Exception == 0, "level %lu: exception %lu\n", Level, Exception);
    if (Exception == 0 && Error == ERROR_SUCCESS)
    {
        Error = ShareDel();
        ok(Error == ERROR_SUCCESS, "level %lu: the share is not removed, error %lu\n", Level, Error);
    }
}

START_TEST(NetrShareAdd)
{
    WCHAR Name[] = SHARE_NAME, Path[] = L"C:\\", Remark[] = L"apitest";
    SHARE_INFO_2 Level2;
    SHARE_INFO_502_I Level502;
    SHARE_INFO Info;
    DWORD Error, Exception;

    memset(&Level2, 0, sizeof(Level2));
    Level2.shi2_netname = Name;
    Level2.shi2_remark = Remark;
    Level2.shi2_path = Path;
    Level2.shi2_max_uses = 1;
    Info.ShareInfo2 = &Level2;
    Test_Level(2, &Info);

    memset(&Level502, 0, sizeof(Level502));
    Level502.shi502_netname = Name;
    Level502.shi502_remark = Remark;
    Level502.shi502_path = Path;
    Level502.shi502_max_uses = 1;
    Info.ShareInfo502 = &Level502;
    Test_Level(502, &Info);

    /* The union has no such level: the request is refused, and it does not matter by whom */
    Info.ShareInfo2 = &Level2;
    Error = ShareAdd(4711, &Info, &Exception);
    trace("level 4711: error %lu, exception %lu\n", Error, Exception);
    ok(Error != ERROR_SUCCESS || Exception != 0, "a share of an unknown level was added\n");
    if (Error == ERROR_SUCCESS && Exception == 0)
        ShareDel();
}
