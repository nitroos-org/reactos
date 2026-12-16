/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     rpcss: a running object table entry is seen by its registrant's user only, its change time is set by its
 *              registrant only, and a plain user's registration for any client is refused
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (kbatch179 H101 group B), entry registered with flags 0 by user A: a different user in the
 * same session gets IsRunning S_FALSE, GetObject MK_E_UNAVAILABLE, NoteChangeTime E_INVALIDARG, GetTimeOfLastChange
 * MK_E_UNAVAILABLE and an enumeration without the entry; ROTFLAGS_ALLOWANYCLIENT from a plain interactive user gives
 * CO_E_WRONG_SERVER_IDENTITY. The rows use the raw irot interface (the client stub built with irpcss_c.c) on their own
 * bindings, so that each binding carries the identity it was made with. The other user is a scratch local account.
 */

#include <apitest.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <lm.h>
#include <rpc.h>
#include <rpcndr.h>
#include <strsafe.h>

#include "irpcss_c.h"

#define OTHER_PASSWORD L"Rot-Per-User-2026!x"

typedef struct
{
    ULONG ulCntData;
    BYTE abData[16];
} RotData;

static handle_t IrotBinding(void)
{
    RPC_WSTR String = NULL;
    handle_t Binding = NULL;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)L"irot", NULL, &String) != RPC_S_OK)
        return NULL;
    if (RpcBindingFromStringBindingW(String, &Binding) != RPC_S_OK)
        Binding = NULL;
    RpcStringFreeW(&String);
    return Binding;
}

static void MakeData(RotData *Data, BYTE Tag)
{
    GUID Unique;
    ULONG i;

    CoCreateGuid(&Unique);
    Data->ulCntData = sizeof(Data->abData);
    memcpy(Data->abData, &Unique, sizeof(Unique));
    for (i = sizeof(Unique); i < sizeof(Data->abData); i++)
        Data->abData[i] = Tag;
}

/* Does the enumeration of Binding's caller list Moniker? */
static BOOL Listed(handle_t Binding, const RotData *Moniker, HRESULT *Result)
{
    PInterfaceList List = NULL;
    BOOL Found = FALSE;
    ULONG i;

    *Result = IrotEnumRunning(Binding, &List);
    if (List)
    {
        for (i = 0; i < List->size; i++)
        {
            if (List->interfaces[i] && List->interfaces[i]->ulCntData == Moniker->ulCntData &&
                !memcmp(List->interfaces[i]->abData, Moniker->abData, Moniker->ulCntData))
                Found = TRUE;
            MIDL_user_free(List->interfaces[i]);
        }
        MIDL_user_free(List);
    }
    return Found;
}

static HANDLE LogonOther(PCWSTR Name)
{
    USER_INFO_1 Info;
    DWORD Error = 0;
    HANDLE Token = NULL;
    NET_API_STATUS Status;

    ZeroMemory(&Info, sizeof(Info));
    Info.usri1_name = (PWSTR)Name;
    Info.usri1_password = (PWSTR)OTHER_PASSWORD;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT;
    Status = NetUserAdd(NULL, 1, (PBYTE)&Info, &Error);
    if (Status != NERR_Success)
    {
        skip("NetUserAdd(%ls): %lu\n", Name, Status);
        return NULL;
    }
    if (!LogonUserW((PWSTR)Name, L".", OTHER_PASSWORD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Token))
    {
        skip("LogonUser(%ls): %lu\n", Name, GetLastError());
        Token = NULL;
    }
    return Token;
}

START_TEST(RotPerUser)
{
    WCHAR Other[32];
    handle_t Mine, Theirs = NULL;
    RotData Moniker, Object, AnyMoniker;
    PInterfaceData Got = NULL;
    FILETIME Time, Changed;
    IrotCookie Cookie = 0, AnyCookie = 0, GotCookie = 0;
    IrotContextHandle Ctxt = NULL, AnyCtxt = NULL;
    PInterfaceData RevObj = NULL, RevMk = NULL;
    HANDLE Token;
    HRESULT hr, hrList;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    Mine = IrotBinding();
    if (!Mine)
    {
        skip("no binding to irot\n");
        CoUninitialize();
        return;
    }

    MakeData(&Moniker, 'm');
    MakeData(&Object, 'o');
    MakeData(&AnyMoniker, 'a');
    GetSystemTimeAsFileTime(&Time);

    /* a plain user (not a service identity) may not register for any client */
    hr = IrotRegister(Mine, (MonikerComparisonData *)&AnyMoniker, (InterfaceData *)&Object, (InterfaceData *)&AnyMoniker,
                      &Time, ROTFLAGS_ALLOWANYCLIENT, &AnyCookie, &AnyCtxt);
    ok(hr == CO_E_WRONG_SERVER_IDENTITY, "register for any client: 0x%08lx\n", hr);
    ok(IrotIsRunning(Mine, (MonikerComparisonData *)&AnyMoniker) == S_FALSE, "the refused registration is running\n");
    if (AnyCtxt)
        IrotRevoke(Mine, AnyCookie, &AnyCtxt, &RevObj, &RevMk);

    /* the registrant sees its entry */
    hr = IrotRegister(Mine, (MonikerComparisonData *)&Moniker, (InterfaceData *)&Object, (InterfaceData *)&Moniker,
                      &Time, 0, &Cookie, &Ctxt);
    ok(hr == S_OK && Ctxt != NULL, "register: 0x%08lx, handle %p\n", hr, Ctxt);
    if (hr != S_OK || !Ctxt)
        goto done;
    ok(IrotIsRunning(Mine, (MonikerComparisonData *)&Moniker) == S_OK, "the registrant: not running\n");
    hr = IrotGetObject(Mine, (MonikerComparisonData *)&Moniker, &Got, &GotCookie);
    ok(hr == S_OK && Got != NULL && GotCookie == Cookie, "the registrant: GetObject 0x%08lx, cookie %lu\n", hr, GotCookie);
    if (Got)
        MIDL_user_free(Got);
    Got = NULL;
    GetSystemTimeAsFileTime(&Changed);
    ok(IrotNoteChangeTime(Mine, Cookie, &Changed) == S_OK, "the registrant: NoteChangeTime refused\n");
    ok(IrotGetTimeOfLastChange(Mine, (MonikerComparisonData *)&Moniker, &Time) == S_OK,
       "the registrant: GetTimeOfLastChange refused\n");
    ok(Listed(Mine, &Moniker, &hrList) && hrList == S_OK, "the registrant: not listed (0x%08lx)\n", hrList);

    /* a different user in the same session does not */
    StringCchPrintfW(Other, _countof(Other), L"k18rot%lu", GetCurrentProcessId());
    Token = LogonOther(Other);
    if (Token)
    {
        if (ImpersonateLoggedOnUser(Token))
        {
            Theirs = IrotBinding();
            ok(Theirs != NULL, "no binding to irot as the other user\n");
            if (Theirs)
            {
                hr = IrotIsRunning(Theirs, (MonikerComparisonData *)&Moniker);
                ok(hr == S_FALSE, "other user: IsRunning 0x%08lx\n", hr);
                hr = IrotGetObject(Theirs, (MonikerComparisonData *)&Moniker, &Got, &GotCookie);
                ok(hr == MK_E_UNAVAILABLE && Got == NULL, "other user: GetObject 0x%08lx\n", hr);
                if (Got)
                    MIDL_user_free(Got);
                hr = IrotNoteChangeTime(Theirs, Cookie, &Changed);
                ok(hr == E_INVALIDARG, "other user: NoteChangeTime 0x%08lx\n", hr);
                hr = IrotGetTimeOfLastChange(Theirs, (MonikerComparisonData *)&Moniker, &Time);
                ok(hr == MK_E_UNAVAILABLE, "other user: GetTimeOfLastChange 0x%08lx\n", hr);
                ok(!Listed(Theirs, &Moniker, &hrList) && hrList == S_OK, "other user: listed (0x%08lx)\n", hrList);
                RpcBindingFree(&Theirs);
            }
            RevertToSelf();
        }
        else
        {
            ok(0, "ImpersonateLoggedOnUser: %lu\n", GetLastError());
        }
        CloseHandle(Token);
    }
    NetUserDel(NULL, Other);

    /* still the registrant's, and revoked by it */
    ok(IrotIsRunning(Mine, (MonikerComparisonData *)&Moniker) == S_OK, "the registrant: not running at the end\n");
    hr = IrotRevoke(Mine, Cookie, &Ctxt, &RevObj, &RevMk);
    ok(hr == S_OK, "revoke: 0x%08lx\n", hr);
    if (RevObj) MIDL_user_free(RevObj);
    if (RevMk) MIDL_user_free(RevMk);

done:
    RpcBindingFree(&Mine);
    CoUninitialize();
}
