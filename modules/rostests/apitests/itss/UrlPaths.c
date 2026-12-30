/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     URLs into a CHM file with "." and ".." in their paths
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define COBJMACROS
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <urlmon.h>

#define PAGE 4096
#define NO_VALUE 0xFFFFFFFF

static const CLSID TEST_ITSProtocol = { 0x9d148291, 0xb9c8, 0x11d0, { 0xa4, 0xcc, 0x00, 0x00, 0xf8, 0x01, 0x49, 0xf6 } };

/* What the protocol reports: the last part of the path, the size of the file, and the result */
static WCHAR s_Name[64];
static ULONG s_Size;
static HRESULT s_Result;

static HRESULT WINAPI Sink_QueryInterface(IInternetProtocolSink *This, REFIID Iid, void **Out)
{
    *Out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Sink_AddRef(IInternetProtocolSink *This) { return 2; }
static ULONG WINAPI Sink_Release(IInternetProtocolSink *This) { return 1; }
static HRESULT WINAPI Sink_Switch(IInternetProtocolSink *This, PROTOCOLDATA *Data) { return E_NOTIMPL; }

static HRESULT WINAPI Sink_ReportProgress(IInternetProtocolSink *This, ULONG Status, LPCWSTR Text)
{
    if (Status == BINDSTATUS_SENDINGREQUEST)
        lstrcpynW(s_Name, Text, _countof(s_Name));
    return S_OK;
}

static HRESULT WINAPI Sink_ReportData(IInternetProtocolSink *This, DWORD Flags, ULONG Progress, ULONG ProgressMax)
{
    s_Size = ProgressMax;
    return S_OK;
}

static HRESULT WINAPI Sink_ReportResult(IInternetProtocolSink *This, HRESULT Result, DWORD Error, LPCWSTR Text)
{
    s_Result = Result;
    return S_OK;
}

static IInternetProtocolSinkVtbl s_SinkVtbl =
{
    Sink_QueryInterface, Sink_AddRef, Sink_Release, Sink_Switch, Sink_ReportProgress, Sink_ReportData, Sink_ReportResult
};
static IInternetProtocolSink s_Sink = { &s_SinkVtbl };

static HRESULT WINAPI Bind_QueryInterface(IInternetBindInfo *This, REFIID Iid, void **Out)
{
    *Out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Bind_AddRef(IInternetBindInfo *This) { return 2; }
static ULONG WINAPI Bind_Release(IInternetBindInfo *This) { return 1; }
static HRESULT WINAPI Bind_GetBindInfo(IInternetBindInfo *This, DWORD *Flags, BINDINFO *Info) { *Flags = 0; return S_OK; }
static HRESULT WINAPI Bind_GetBindString(IInternetBindInfo *This, ULONG Type, LPOLESTR *Text, ULONG Count, ULONG *Fetched) { return E_NOTIMPL; }

static IInternetBindInfoVtbl s_BindVtbl = { Bind_QueryInterface, Bind_AddRef, Bind_Release, Bind_GetBindInfo, Bind_GetBindString };
static IInternetBindInfo s_Bind = { &s_BindVtbl };

static PUCHAR Put(PUCHAR Out, ULONGLONG Value, UINT Bytes)
{
    while (Bytes--)
    {
        *Out++ = (UCHAR)Value;
        Value >>= 8;
    }
    return Out;
}

static PUCHAR PutEntry(PUCHAR Out, const char *Name, UINT Start, UINT Length)
{
    *Out++ = strlen(Name);
    memcpy(Out, Name, strlen(Name));
    Out += strlen(Name);
    *Out++ = 0;
    *Out++ = Start;
    *Out++ = Length;
    return Out;
}

/* A help file without compressed contents: /p.htm has 11 bytes, /d/p.htm 12, /d/e/p.htm 13 */
static void WriteHelpFile(const WCHAR *FileName)
{
    enum { DIRECTORY = 0x78, PAGES = DIRECTORY + 0x54, DATA = PAGES + PAGE };
    static UCHAR File[DATA + 64];
    PUCHAR Out;
    HANDLE Handle;
    DWORD Written;

    memcpy(File, "ITSF", 4);
    Out = Put(File + 4, 3, 4);
    Out = Put(Out, 0x60, 4);
    Put(Out, 1, 4);
    Out = Put(File + 0x38, 0x60, 8);
    Out = Put(Out, 0x18, 8);
    Out = Put(Out, DIRECTORY, 8);
    Out = Put(Out, 0x54 + PAGE, 8);
    Put(Out, DATA, 8);
    memcpy(File + DIRECTORY, "ITSP", 4);
    Out = Put(File + DIRECTORY + 4, 1, 4);
    Out = Put(Out, 0x54, 4);
    Out = Put(Out, 10, 4);
    Out = Put(Out, PAGE, 4);
    Out = Put(Out, 2, 4);
    Out = Put(Out, 1, 4);
    Out = Put(Out, NO_VALUE, 4);
    Out = Put(Out, 0, 8);
    Put(Out, NO_VALUE, 4);
    memcpy(File + PAGES, "PMGL", 4);
    Put(File + PAGES + 12, NO_VALUE, 4);
    Put(File + PAGES + 16, NO_VALUE, 4);
    Out = PutEntry(File + PAGES + 20, "/", 0, 0);
    Out = PutEntry(Out, "/d/", 0, 0);
    Out = PutEntry(Out, "/d/e/", 0, 0);
    Out = PutEntry(Out, "/d/e/p.htm", 0, 13);
    Out = PutEntry(Out, "/d/p.htm", 0, 12);
    Out = PutEntry(Out, "/p.htm", 0, 11);
    Put(File + PAGES + 4, File + DATA - Out, 4);
    memset(File + DATA, 'p', 64);

    Handle = CreateFileW(FileName, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(Handle != INVALID_HANDLE_VALUE, "CreateFileW failed %lu\n", GetLastError());
    ok(WriteFile(Handle, File, sizeof(File), &Written, NULL) && Written == sizeof(File), "WriteFile failed %lu\n", GetLastError());
    CloseHandle(Handle);
}

/* The protocol works on a copy of the URL. Let the heap have text behind it, not zeros */
static void FillHeap(UINT Bytes)
{
    PVOID Blocks[32];
    UINT i, k;

    for (i = 0; i < _countof(Blocks); i++)
    {
        Blocks[i] = HeapAlloc(GetProcessHeap(), 0, Bytes);
        for (k = 0; k + 1 < Bytes; k += 2)
            *(PWCHAR)((PUCHAR)Blocks[i] + k) = L'x';
    }
    for (i = 0; i < _countof(Blocks); i++)
        HeapFree(GetProcessHeap(), 0, Blocks[i]);
}

START_TEST(UrlPaths)
{
    static const struct { PCWSTR Path; BOOL Found; PCWSTR Name; ULONG Size; } Tests[] =
    {
        { L"/p.htm", TRUE, L"p.htm", 11 },
        { L"/d/p.htm", TRUE, L"p.htm", 12 },
        { L"/d/../p.htm", TRUE, L"p.htm", 11 },
        { L"/d/./p.htm", TRUE, L"p.htm", 12 },
        { L"/d/e/../../p.htm", TRUE, L"p.htm", 11 },
        { L"/d/e/../p.htm", TRUE, L"p.htm", 12 },
        { L"/../p.htm", TRUE, L"p.htm", 11 },
        { L"/../../../p.htm", TRUE, L"p.htm", 11 },
        { L"/d/..p.htm", FALSE },
        /* These end with the dots */
        { L"/..", TRUE, L"", 0 },
        { L"/../", TRUE, L"", 0 },
        { L"..", TRUE, L"", 0 },
        { L"/../..", TRUE, L"", 0 },
        { L"/d/..", TRUE, L"", 0 },
        { L"/d/../", TRUE, L"", 0 },
        { L"/d/e/..", TRUE, L"", 0 },
        { L"/d/e/../..", TRUE, L"", 0 },
        { L"/d/e/../../..", TRUE, L"", 0 },
        { L"\\d\\e\\..", TRUE, L"", 0 },
        { L"/d/.", TRUE, L"", 0 },
        { L"/no/thing/..", FALSE },
        { L"/d/...", FALSE },
    };
    WCHAR FileName[MAX_PATH], Path[MAX_PATH], Url[2 * MAX_PATH];
    IInternetProtocol *Protocol;
    HRESULT hr;
    UINT i;

    hr = OleInitialize(NULL);
    ok(SUCCEEDED(hr), "OleInitialize returned 0x%lx\n", hr);
    GetTempPathW(_countof(Path), Path);
    wsprintfW(FileName, L"%sup%lu.chm", Path, GetCurrentProcessId());
    WriteHelpFile(FileName);

    for (i = 0; i < _countof(Tests); i++)
    {
        winetest_push_context("%S", Tests[i].Path);
        hr = CoCreateInstance(&TEST_ITSProtocol, NULL, CLSCTX_INPROC_SERVER, &IID_IInternetProtocol, (void **)&Protocol);
        ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
        if (hr == S_OK)
        {
            wsprintfW(Url, L"its:%s::%s", FileName, Tests[i].Path);
            FillHeap((wcslen(Url) - 4 + 3) * sizeof(WCHAR));
            wcscpy(s_Name, L"?");
            s_Size = NO_VALUE;
            s_Result = E_UNEXPECTED;
            hr = IInternetProtocol_Start(Protocol, Url, &s_Sink, &s_Bind, 0, 0);
            ok(hr == s_Result, "Start returned 0x%lx, reported 0x%lx\n", hr, s_Result);
            if (Tests[i].Found)
            {
                ok(hr == S_OK, "Start returned 0x%lx\n", hr);
                ok(!wcscmp(s_Name, Tests[i].Name), "name %S\n", s_Name);
                ok(s_Size == Tests[i].Size, "%lu bytes\n", s_Size);
            }
            else
            {
                ok(hr == STG_E_FILENOTFOUND, "Start returned 0x%lx\n", hr);
            }
            IInternetProtocol_Release(Protocol);
        }
        winetest_pop_context();
    }

    ok(DeleteFileW(FileName), "DeleteFileW failed %lu\n", GetLastError());
    OleUninitialize();
}
