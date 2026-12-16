/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Messages whose record differs between a 32-bit and a 64-bit program, or that no layer converts:
 *              WM_DEVICECHANGE (volume, handle, device interface), WM_NOTIFY, WM_POWERBROADCAST with
 *              PBT_POWERSETTINGCHANGE, and a window name over 16 KB. Sent to a window of this thread, of another
 *              thread, of another process of the same program and of the program of the other bitness, with a
 *              pattern in every field.
 */

#include "precomp.h"
#include <dbt.h>

#define MR_CLASS L"MsgRecordsBitnessRecv"
#define MR_GOT   0x1000 /* the receiver got the message and could read lParam */
#define MR_NOMEM 0x2000 /* the receiver got the message, lParam is not readable in its process */
#define MR_NULL  0x4000 /* the receiver got the message with lParam NULL */
#define MR_RAW   0x10000000 /* DBT_USERDEFINED: the receiver answers with the type and size it got */

#ifndef PBT_POWERSETTINGCHANGE
#define PBT_POWERSETTINGCHANGE 0x8013
typedef struct
{
    GUID PowerSetting;
    DWORD DataLength;
    UCHAR Data[1];
} POWERBROADCAST_SETTING;
#endif

/* everything the receiver checks, as it answers when all of it has its pattern */
#define MR_VOLUME    (MR_GOT | 0x8f)
#define MR_HANDLE    (MR_GOT | 0xff)
#define MR_INTERFACE (MR_GOT | 0x8f)
#define MR_NOTIFY    (MR_GOT | 0x1f)
#define MR_POWER     (MR_GOT | 0x07)

static const GUID g_Guid = { 0x11223344, 0x5566, 0x7788, { 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xf0, 0x01 } };
static const WCHAR g_IfName[] = L"\\\\?\\MRBITNESS#Pattern#1";

/* WM_NOTIFY sent without waiting to the other thread: what its window procedure answered */
static volatile LONG g_AsyncNotify;
static volatile LONG g_AsyncPower;   /* what the receiver's procedure answered to a power setting that nobody waited for */
#define MR_APP_POWER_ASK   (WM_APP + 1)  /* the receiver answers with g_AsyncPower */
#define MR_APP_POWER_RESET (WM_APP + 2)  /* the receiver clears g_AsyncPower and g_PowerLParam */
#define MR_APP_POWER_LPARAM (WM_APP + 3) /* the receiver answers with the lParam of the last power message */
static volatile LONG_PTR g_PowerLParam;
static volatile LONG g_CbDone;
static volatile ULONG_PTR g_CbResult;

static BOOL Readable(const void *p, SIZE_T n)
{
    MEMORY_BASIC_INFORMATION mbi;
    const BYTE *b = p;

    if (!p)
        return FALSE;
    while (n)
    {
        SIZE_T Left;
        if (!VirtualQuery(b, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            return FALSE;
        Left = (const BYTE *)mbi.BaseAddress + mbi.RegionSize - b;
        if (Left >= n)
            break;
        n -= Left;
        b += Left;
    }
    return TRUE;
}

/* What the receiver found, as MR_GOT and one bit per field that has its pattern */
static LRESULT CheckDevice(WPARAM wParam, const DEV_BROADCAST_HDR *Hdr)
{
    LRESULT r = MR_GOT;

    if (!Readable(Hdr, sizeof(*Hdr)))
        return MR_NOMEM;
    if (wParam == DBT_USERDEFINED)
        return MR_RAW | (Hdr->dbch_devicetype & 0xfff) << 16 | (Hdr->dbch_size & 0xffff);
    if (Hdr->dbch_devicetype == DBT_DEVTYP_VOLUME && Readable(Hdr, sizeof(DEV_BROADCAST_VOLUME)))
    {
        const DEV_BROADCAST_VOLUME *v = (const void *)Hdr;
        r |= 0x01;
        if (v->dbcv_size == sizeof(*v)) r |= 0x02;
        if (v->dbcv_unitmask == 0x00a5a5a5) r |= 0x04;
        if (v->dbcv_flags == DBTF_MEDIA) r |= 0x08;
    }
    else if (Hdr->dbch_devicetype == DBT_DEVTYP_HANDLE && Readable(Hdr, sizeof(DEV_BROADCAST_HANDLE)))
    {
        const DEV_BROADCAST_HANDLE *h = (const void *)Hdr;
        r |= 0x01;
        if (h->dbch_size == sizeof(*h)) r |= 0x02;
        if (h->dbch_handle == (HANDLE)(ULONG_PTR)0x1234) r |= 0x04;
        if (h->dbch_hdevnotify == (HDEVNOTIFY)(ULONG_PTR)0x5678) r |= 0x08;
        if (IsEqualGUID(&h->dbch_eventguid, &g_Guid)) r |= 0x10;
        if (h->dbch_nameoffset == -1) r |= 0x20;
        if (h->dbch_data[0] == 0x5a) r |= 0x40;
        /* a name offset into the data: the offset the receiver got, and whether the name is there */
        if (h->dbch_nameoffset > 0 && h->dbch_nameoffset < 0x100)
        {
            r = MR_GOT | 0x100000 | h->dbch_nameoffset;
            if (h->dbch_nameoffset + 2 <= (LONG)h->dbch_size && *((const BYTE *)h + h->dbch_nameoffset) == 'N')
                r |= 0x200000;
            return r;
        }
    }
    else if (Hdr->dbch_devicetype == DBT_DEVTYP_DEVICEINTERFACE &&
             Readable(Hdr, FIELD_OFFSET(DEV_BROADCAST_DEVICEINTERFACE_W, dbcc_name) + sizeof(g_IfName)))
    {
        const DEV_BROADCAST_DEVICEINTERFACE_W *d = (const void *)Hdr;
        r |= 0x01;
        if (d->dbcc_size == FIELD_OFFSET(DEV_BROADCAST_DEVICEINTERFACE_W, dbcc_name) + sizeof(g_IfName)) r |= 0x02;
        if (IsEqualGUID(&d->dbcc_classguid, &g_Guid)) r |= 0x04;
        if (!wcscmp(d->dbcc_name, g_IfName)) r |= 0x08;
    }
    if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_CUSTOMEVENT) r |= 0x80;
    return r;
}

static LRESULT CALLBACK MrWndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    LRESULT r;

    switch (Msg)
    {
    case WM_DEVICECHANGE:
        if (!(wParam & 0x8000))
            break;
        if (!lParam)
            return MR_NULL;
        return CheckDevice(wParam, (const DEV_BROADCAST_HDR *)lParam);
    case WM_NOTIFY:
    {
        const NMHDR *n = (const NMHDR *)lParam;
        if (!lParam)
            return MR_NULL;
        if (!Readable(n, sizeof(*n) + sizeof(DWORD)))
            return MR_NOMEM;
        r = MR_GOT;
        if (n->hwndFrom == (HWND)(ULONG_PTR)0x1234) r |= 0x01;
        if (n->idFrom == 0x5678) r |= 0x02;
        if (n->code == 0xfffff123) r |= 0x04;
        if (*(const DWORD *)(n + 1) == 0x9abcdef0) r |= 0x08;
        if (wParam == 0x5678) r |= 0x10;
        InterlockedExchange(&g_AsyncNotify, (LONG)r);
        return r;
    }
    case WM_POWERBROADCAST:
    {
        const POWERBROADCAST_SETTING *p = (const POWERBROADCAST_SETTING *)lParam;
        if (wParam != PBT_POWERSETTINGCHANGE)
            break;
        g_PowerLParam = (LONG_PTR)lParam;
        if (!lParam)
            return MR_NULL;
        if (!Readable(p, sizeof(*p) + sizeof(DWORD)))
            return MR_NOMEM;
        r = MR_GOT;
        if (IsEqualGUID(&p->PowerSetting, &g_Guid)) r |= 0x01;
        if (p->DataLength == sizeof(DWORD)) r |= 0x02;
        if (*(const DWORD *)p->Data == 0x11223344) r |= 0x04;
        InterlockedExchange(&g_AsyncPower, (LONG)r);
        return r;
    }
    case MR_APP_POWER_ASK:
        return g_AsyncPower;
    case MR_APP_POWER_RESET:
        InterlockedExchange(&g_AsyncPower, 0);
        g_PowerLParam = 0;
        return 0;
    case MR_APP_POWER_LPARAM:
        return g_PowerLParam;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static HWND CreateReceiver(PCWSTR Title)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = MrWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = MR_CLASS;
    RegisterClassW(&wc);
    return CreateWindowExW(0, MR_CLASS, Title, WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
}

static DWORD WINAPI MrThread(LPVOID Param)
{
    HWND *Window = Param;
    MSG Msg;

    *Window = CreateReceiver(L"");
    if (!*Window)
        return 1;
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
    return 0;
}

static BOOL Send(HWND Window, UINT Msg, WPARAM wParam, LPARAM lParam, DWORD_PTR *Result, DWORD *Error)
{
    BOOL Ret;

    *Result = 0xdead;
    SetLastError(0xbeef);
    Ret = SendMessageTimeoutW(Window, Msg, wParam, lParam, SMTO_NORMAL, 5000, Result) != 0;
    *Error = GetLastError();
    return Ret;
}

/* Expect the receiver's full answer */
static void Delivered(const char *Id, const char *Who, BOOL Ret, DWORD_PTR Result, DWORD Error, ULONG Expect)
{
    ok(Ret && (ULONG)Result == Expect, "%s, %s: ret %d result 0x%lx error %lu, expected 0x%lx\n", Id, Who, Ret,
       (ULONG)Result, Error, Expect);
}

/* Records of a type that is not known, or too short (Windows 10, measured): a type that is not known arrives as it
   is, between the bitnesses too; a DEV_BROADCAST_HANDLE too short for its fields is not delivered and the last error
   stays (a 64-bit sender: Windows ends a 32-bit sender's process there, so that row is not sent by one); a record
   shorter than its header fails with ERROR_INVALID_PARAMETER */
static void BadDeviceRows(HWND Window, const char *Who, BOOL ThisThread)
{
    BYTE Raw[64];
    DEV_BROADCAST_HDR *Hdr = (DEV_BROADCAST_HDR *)Raw;
    DWORD_PTR Result;
    DWORD Error;
    BOOL Ret;

    memset(Raw, 0xcc, sizeof(Raw));
    Hdr->dbch_size = sizeof(*Hdr) + 4;
    Hdr->dbch_devicetype = 0x77;
    Hdr->dbch_reserved = 0;
    Ret = Send(Window, WM_DEVICECHANGE, DBT_USERDEFINED, (LPARAM)Raw, &Result, &Error);
    Delivered("WM_DEVICECHANGE type 0x77", Who, Ret, Result, Error, (ULONG)(MR_RAW | 0x77 << 16 | (sizeof(*Hdr) + 4)));
    if (!ThisThread)
        return;

    if (sizeof(void *) == 8)
    {
        memset(Raw, 0xcc, sizeof(Raw));
        Hdr->dbch_size = 20;
        Hdr->dbch_devicetype = DBT_DEVTYP_HANDLE;
        Hdr->dbch_reserved = 0;
        Ret = Send(Window, WM_DEVICECHANGE, DBT_USERDEFINED, (LPARAM)Raw, &Result, &Error);
        ok(!Ret && Error == 0xbeef, "WM_DEVICECHANGE handle of 20 bytes, %s: ret %d result 0x%lx error %lu\n", Who,
           Ret, (ULONG)Result, Error);
        /* Windows 10 (measured): the shortest DEV_BROADCAST_HANDLE that is delivered is sizeof(DEV_BROADCAST_HANDLE)
           (56 bytes); 40 to 55 bytes are not, the last error stays */
        memset(Raw, 0, sizeof(Raw));
        Hdr->dbch_size = sizeof(DEV_BROADCAST_HANDLE) - 1;
        Hdr->dbch_devicetype = DBT_DEVTYP_HANDLE;
        Ret = Send(Window, WM_DEVICECHANGE, DBT_USERDEFINED, (LPARAM)Raw, &Result, &Error);
        ok(!Ret && Error == 0xbeef, "WM_DEVICECHANGE handle of %u bytes, %s: ret %d result 0x%lx error %lu\n",
           (UINT)sizeof(DEV_BROADCAST_HANDLE) - 1, Who, Ret, (ULONG)Result, Error);
        memset(Raw, 0, sizeof(Raw));
        Hdr->dbch_size = sizeof(DEV_BROADCAST_HANDLE);
        Hdr->dbch_devicetype = DBT_DEVTYP_HANDLE;
        Ret = Send(Window, WM_DEVICECHANGE, DBT_USERDEFINED, (LPARAM)Raw, &Result, &Error);
        ok(Ret && Error == 0xbeef, "WM_DEVICECHANGE handle of %u bytes, %s: ret %d result 0x%lx error %lu\n",
           (UINT)sizeof(DEV_BROADCAST_HANDLE), Who, Ret, (ULONG)Result, Error);
    }

    memset(Raw, 0xcc, sizeof(Raw));
    Hdr->dbch_size = 8;
    Hdr->dbch_devicetype = DBT_DEVTYP_VOLUME;
    Hdr->dbch_reserved = 0;
    Ret = Send(Window, WM_DEVICECHANGE, DBT_USERDEFINED, (LPARAM)Raw, &Result, &Error);
    ok(!Ret && Error == ERROR_INVALID_PARAMETER, "WM_DEVICECHANGE record of 8 bytes, %s: ret %d result 0x%lx error %lu\n",
       Who, Ret, (ULONG)Result, Error);
}

/* The answer of the receiver to a callback send arrives at the thread that sent it */
static VOID CALLBACK MrCallback(HWND hWnd, UINT Msg, ULONG_PTR Data, LRESULT Result)
{
    g_CbResult = (ULONG_PTR)Result;
    InterlockedExchange(&g_CbDone, 1);
}

/* WM_POWERBROADCAST PBT_POWERSETTINGCHANGE without waiting for the receiver (Windows 10, measured, 32-bit and
   64-bit senders, a window of this thread, of another thread, of another process and of a process of the other
   bitness): SendNotifyMessage and SendMessageCallback succeed and the receiver gets a copy of the record (the
   callback gets the receiver's answer); PostMessage fails with ERROR_INVALID_MESSAGE and queues nothing. */
static void PowerAsyncRows(HWND Window, const char *Who, BOOL SameProcess)
{
    BOOL Ret;
    DWORD Error, Start;
    DWORD_PTR Result = 0;
    static struct { GUID Setting; DWORD Length; DWORD Data; } s_Power;

    /* the record the caller keeps no copy of: a static one, its address must not matter to the receiver */
    s_Power.Setting = g_Guid;
    s_Power.Length = sizeof(DWORD);
    s_Power.Data = 0x11223344;

    SendMessageTimeoutW(Window, MR_APP_POWER_RESET, 0, 0, SMTO_NORMAL, 5000, &Result);
    SetLastError(0xbeef);
    Ret = SendNotifyMessageW(Window, WM_POWERBROADCAST, PBT_POWERSETTINGCHANGE, (LPARAM)&s_Power);
    Error = GetLastError();
    Result = 0;
    SendMessageTimeoutW(Window, MR_APP_POWER_ASK, 0, 0, SMTO_NORMAL, 5000, &Result);
    ok(Ret && (ULONG)Result == MR_POWER, "SendNotifyMessage PBT_POWERSETTINGCHANGE, %s: ret %d error %lu, receiver 0x%lx\n",
       Who, Ret, Error, (ULONG)Result);
    if (SameProcess)
    {
        /* the receiver reads a copy: its lParam is neither NULL nor the address the caller passed */
        Result = 0;
        SendMessageTimeoutW(Window, MR_APP_POWER_LPARAM, 0, 0, SMTO_NORMAL, 5000, &Result);
        ok(Result != 0 && (ULONG_PTR)Result != (ULONG_PTR)&s_Power,
           "SendNotifyMessage PBT_POWERSETTINGCHANGE, %s: receiver's lParam %p, caller's record %p\n", Who, (PVOID)Result, &s_Power);
    }

    SendMessageTimeoutW(Window, MR_APP_POWER_RESET, 0, 0, SMTO_NORMAL, 5000, &Result);
    InterlockedExchange(&g_CbDone, 0);
    g_CbResult = 0xdead;
    SetLastError(0xbeef);
    Ret = SendMessageCallbackW(Window, WM_POWERBROADCAST, PBT_POWERSETTINGCHANGE, (LPARAM)&s_Power, MrCallback, 0);
    Error = GetLastError();
    for (Start = GetTickCount(); !g_CbDone && GetTickCount() - Start < 5000; )
    {
        MSG Msg;
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(5);
    }
    ok(Ret && g_CbDone && (ULONG)g_CbResult == MR_POWER,
       "SendMessageCallback PBT_POWERSETTINGCHANGE, %s: ret %d error %lu, callback done %ld result 0x%lx\n",
       Who, Ret, Error, g_CbDone, (ULONG)g_CbResult);
    if (SameProcess)
    {
        Result = 0;
        SendMessageTimeoutW(Window, MR_APP_POWER_LPARAM, 0, 0, SMTO_NORMAL, 5000, &Result);
        ok(Result != 0 && (ULONG_PTR)Result != (ULONG_PTR)&s_Power,
           "SendMessageCallback PBT_POWERSETTINGCHANGE, %s: receiver's lParam %p, caller's record %p\n", Who, (PVOID)Result, &s_Power);
    }

    SendMessageTimeoutW(Window, MR_APP_POWER_RESET, 0, 0, SMTO_NORMAL, 5000, &Result);
    SetLastError(0xbeef);
    Ret = PostMessageW(Window, WM_POWERBROADCAST, PBT_POWERSETTINGCHANGE, (LPARAM)&s_Power);
    Error = GetLastError();
    Sleep(50);
    Result = 0xdead;
    SendMessageTimeoutW(Window, MR_APP_POWER_LPARAM, 0, 0, SMTO_NORMAL, 5000, &Result);
    /* Windows fails the post and queues nothing; ReactOS queues it (user32's RegisterPowerSettingNotification
       posts its first value), as a number that win32k never reads */
    todo_ros ok(!Ret && Error == ERROR_INVALID_MESSAGE && Result == 0,
                "PostMessage PBT_POWERSETTINGCHANGE, %s: ret %d error %lu, receiver's lParam 0x%lx\n", Who, Ret, Error,
                (ULONG)Result);
    /* whatever is queued is the caller's own lParam, never another address (a kernel one) */
    ok(Result == 0 || (ULONG)Result == (ULONG)(ULONG_PTR)&s_Power, "PostMessage PBT_POWERSETTINGCHANGE, %s: lParam %p of %p\n",
       Who, (PVOID)Result, &s_Power);
}


/* A power setting record that a thread that does not take its messages is sent without waiting: the copy that
   waits for the receiver is bounded (MSG_POWER_ASYNC_MAX_DATA / _PENDING in win32k): a record with more than 4096
   bytes of data, and the 65th message waiting for the same thread, fail with ERROR_NOT_ENOUGH_QUOTA. Windows' own
   limit is not measured (4 MiB, and fifty 1 MiB records, were queued without a failure); these two rows state
   this system's bound, not Windows'. */
#define MR_LIMIT_PENDING 64
#define MR_LIMIT_DATA    4096
static volatile LONG g_LimitGot;
static HANDLE g_LimitReady, g_LimitGo, g_LimitDone;
static volatile HWND g_LimitWindow;

static LRESULT CALLBACK LimitProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_POWERBROADCAST && wParam == PBT_POWERSETTINGCHANGE && lParam)
        InterlockedIncrement(&g_LimitGot);
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static DWORD WINAPI LimitThread(LPVOID Param)
{
    WNDCLASSW wc = { 0 };
    MSG Msg;
    DWORD Start;

    wc.lpfnWndProc = LimitProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MsgRecordsBitnessLimit";
    RegisterClassW(&wc);
    g_LimitWindow = CreateWindowExW(0, L"MsgRecordsBitnessLimit", L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL,
                                    wc.hInstance, NULL);
    SetEvent(g_LimitReady);
    WaitForSingleObject(g_LimitGo, 30000);   /* the thread takes no message until the main thread says so */
    /* then it takes its messages until the main thread is done (bounded) */
    for (Start = GetTickCount(); WaitForSingleObject(g_LimitDone, 0) == WAIT_TIMEOUT && GetTickCount() - Start < 20000; )
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(5);
    }
    return 0;
}

static void PowerLimitRows(void)
{
    struct { GUID Setting; DWORD Length; BYTE Data[MR_LIMIT_DATA + 8]; } *Rec;
    HANDLE Thread;
    BOOL Ret;
    DWORD Error;
    int i, Sent = 0;

    Rec = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Rec));
    g_LimitReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_LimitGo = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_LimitDone = CreateEventW(NULL, TRUE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, LimitThread, NULL, 0, NULL);
    if (!Rec || !g_LimitReady || !g_LimitGo || !g_LimitDone || !Thread)
    {
        skip("no resources for the limit rows\n");
        return;
    }
    WaitForSingleObject(g_LimitReady, 10000);
    Rec->Setting = g_Guid;

    /* more data than the bound: refused */
    Rec->Length = MR_LIMIT_DATA + 1;
    SetLastError(0xbeef);
    Ret = SendNotifyMessageW(g_LimitWindow, WM_POWERBROADCAST, PBT_POWERSETTINGCHANGE, (LPARAM)Rec);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_NOT_ENOUGH_QUOTA, "SendNotifyMessage of a record with %d bytes of data: ret %d error %lu\n",
       MR_LIMIT_DATA + 1, Ret, Error);
    InterlockedExchange(&g_LimitGot, 0);

    /* exactly the bound, and a small record, up to 64 waiting: accepted; the next one is refused */
    for (i = 0; i < MR_LIMIT_PENDING + 1; i++)
    {
        Rec->Length = i == 0 ? MR_LIMIT_DATA : sizeof(DWORD);
        SetLastError(0xbeef);
        Ret = SendNotifyMessageW(g_LimitWindow, WM_POWERBROADCAST, PBT_POWERSETTINGCHANGE, (LPARAM)Rec);
        Error = GetLastError();
        if (Ret)
            Sent++;
        else
            break;
    }
    ok(Sent == MR_LIMIT_PENDING && i == MR_LIMIT_PENDING && !Ret && Error == ERROR_NOT_ENOUGH_QUOTA,
       "SendNotifyMessage to a thread that takes no messages: %d accepted, message %d ret %d error %lu\n", Sent, i + 1, Ret, Error);

    /* the thread takes its messages: all accepted ones arrive, and a new one is accepted again */
    SetEvent(g_LimitGo);
    for (i = 0; g_LimitGot < Sent && i < 1000; i++)   /* the 64 accepted records are all delivered (bounded: 5 s) */
        Sleep(5);
    Rec->Length = sizeof(DWORD);
    SetLastError(0xbeef);
    Ret = SendNotifyMessageW(g_LimitWindow, WM_POWERBROADCAST, PBT_POWERSETTINGCHANGE, (LPARAM)Rec);
    Error = GetLastError();
    ok(Ret, "SendNotifyMessage after the thread took its messages: ret %d error %lu\n", Ret, Error);
    if (Ret)
        Sent++;
    for (i = 0; g_LimitGot < Sent && i < 1000; i++)
        Sleep(5);
    SetEvent(g_LimitDone);
    WaitForSingleObject(Thread, 10000);
    ok(g_LimitGot == Sent, "the thread got %ld of the %d accepted records\n", g_LimitGot, Sent);
    CloseHandle(Thread);
    HeapFree(GetProcessHeap(), 0, Rec);
    CloseHandle(g_LimitReady);
    CloseHandle(g_LimitGo);
    CloseHandle(g_LimitDone);
}

/* 64 callback results that this thread has not read yet hold no copy of the record: a record sent to this thread by
   another thread is accepted (the copy that waits for the receiver is freed when the result is handed back, not
   when the sender reads it) */
static volatile LONG g_HoldCb, g_HoldRecv, g_HoldStop;
static volatile HWND g_HoldWindow;
static HANDLE g_HoldReady;
static HWND g_HoldMain;
static volatile LONG g_HoldRet, g_HoldErr;

static LRESULT CALLBACK HoldProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_POWERBROADCAST && wParam == PBT_POWERSETTINGCHANGE && lParam)
        InterlockedIncrement(&g_HoldRecv);
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static VOID CALLBACK HoldCallback(HWND hWnd, UINT Msg, ULONG_PTR Data, LRESULT Result)
{
    InterlockedIncrement(&g_HoldCb);
}

static DWORD WINAPI HoldReceiver(LPVOID Param)
{
    WNDCLASSW wc = { 0 };
    MSG Msg;
    DWORD Start;

    wc.lpfnWndProc = HoldProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MsgRecordsBitnessHold";
    RegisterClassW(&wc);
    g_HoldWindow = CreateWindowExW(0, L"MsgRecordsBitnessHold", L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL,
                                   wc.hInstance, NULL);
    SetEvent(g_HoldReady);
    for (Start = GetTickCount(); !g_HoldStop && GetTickCount() - Start < 30000; )
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(1);
    }
    return 0;
}

static DWORD WINAPI HoldSender(LPVOID Param)
{
    struct { GUID Setting; DWORD Length; DWORD Data; } Rec = { { 0 }, sizeof(DWORD), 1 };

    Rec.Setting = g_Guid;
    SetLastError(0xbeef);
    g_HoldRet = SendNotifyMessageW(g_HoldMain, WM_POWERBROADCAST, PBT_POWERSETTINGCHANGE, (LPARAM)&Rec);
    g_HoldErr = GetLastError();
    return 0;
}

static void PowerCallbackHoldRows(void)
{
    struct { GUID Setting; DWORD Length; DWORD Data; } Rec = { { 0 }, sizeof(DWORD), 1 };
    HANDLE Receiver, Sender;
    int i, Sent = 0;
    DWORD Start, Deadline;

    Rec.Setting = g_Guid;
    g_HoldReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_HoldMain = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    Receiver = CreateThread(NULL, 0, HoldReceiver, NULL, 0, NULL);
    if (!g_HoldReady || !g_HoldMain || !Receiver)
    {
        skip("no resources for the callback result rows\n");
        return;
    }
    WaitForSingleObject(g_HoldReady, 10000);
    if (!g_HoldWindow)
    {
        skip("the receiver window of the callback result rows was not created\n");
        InterlockedExchange(&g_HoldStop, 1);
        WaitForSingleObject(Receiver, 10000);
        CloseHandle(Receiver);
        DestroyWindow(g_HoldMain);
        CloseHandle(g_HoldReady);
        return;
    }
    InterlockedExchange(&g_HoldCb, 0);
    InterlockedExchange(&g_HoldRecv, 0);
    InterlockedExchange(&g_HoldStop, 0);
    g_HoldRet = 0xbeef;

    /* this thread sends 64 callbacks and takes none of the results; the receiver takes its messages */
    Deadline = GetTickCount();
    for (i = 0; i < MR_LIMIT_PENDING && GetTickCount() - Deadline < 10000; i++)   /* one deadline for all 64 sends */
    {
        while (GetTickCount() - Deadline < 10000)
        {
            if (SendMessageCallbackW(g_HoldWindow, WM_POWERBROADCAST, PBT_POWERSETTINGCHANGE, (LPARAM)&Rec, HoldCallback, 0))
            {
                Sent++;
                break;
            }
            Sleep(1);
        }
    }
    for (Start = GetTickCount(); g_HoldRecv < Sent && GetTickCount() - Start < 10000; )
        Sleep(5);
    ok(Sent == MR_LIMIT_PENDING && g_HoldRecv == Sent, "SendMessageCallback of 64 records: %d accepted, the receiver got %ld\n", Sent, g_HoldRecv);

    /* the 64 results wait on this thread: a record from another thread to this thread is accepted */
    Sender = CreateThread(NULL, 0, HoldSender, NULL, 0, NULL);
    if (Sender)
    {
        WaitForSingleObject(Sender, 10000);
        CloseHandle(Sender);
        ok(g_HoldRet && g_HoldRet != 0xbeef, "SendNotifyMessage to a thread with 64 unread callback results: ret %ld error %ld\n", g_HoldRet, g_HoldErr);
    }

    /* now this thread reads: the callbacks run */
    for (Start = GetTickCount(); g_HoldCb < Sent && GetTickCount() - Start < 10000; )
    {
        MSG Msg;
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(5);
    }
    ok(g_HoldCb == Sent, "the callbacks ran %ld times of %d\n", g_HoldCb, Sent);
    InterlockedExchange(&g_HoldStop, 1);
    WaitForSingleObject(Receiver, 10000);
    CloseHandle(Receiver);
    DestroyWindow(g_HoldMain);
    CloseHandle(g_HoldReady);
}

static void MessageRows(HWND Window, const char *Who, BOOL SameProcess, BOOL OtherThread)
{
    union
    {
        DEV_BROADCAST_VOLUME Volume;
        DEV_BROADCAST_HANDLE Handle;
        BYTE Interface[FIELD_OFFSET(DEV_BROADCAST_DEVICEINTERFACE_W, dbcc_name) + sizeof(g_IfName)];
    } Dev;
    struct { NMHDR Hdr; DWORD Extra; } Notify;
    struct { GUID Setting; DWORD Length; DWORD Data; } Power;
    DEV_BROADCAST_DEVICEINTERFACE_W *If = (DEV_BROADCAST_DEVICEINTERFACE_W *)Dev.Interface;
    DWORD_PTR Result;
    DWORD Error;
    BOOL Ret;

    memset(&Dev, 0xcc, sizeof(Dev));
    Dev.Volume.dbcv_size = sizeof(Dev.Volume);
    Dev.Volume.dbcv_devicetype = DBT_DEVTYP_VOLUME;
    Dev.Volume.dbcv_reserved = 0;
    Dev.Volume.dbcv_unitmask = 0x00a5a5a5;
    Dev.Volume.dbcv_flags = DBTF_MEDIA;
    Ret = Send(Window, WM_DEVICECHANGE, DBT_DEVICEARRIVAL, (LPARAM)&Dev, &Result, &Error);
    Delivered("WM_DEVICECHANGE volume", Who, Ret, Result, Error, MR_VOLUME);

    memset(&Dev, 0xcc, sizeof(Dev));
    Dev.Handle.dbch_size = sizeof(Dev.Handle);
    Dev.Handle.dbch_devicetype = DBT_DEVTYP_HANDLE;
    Dev.Handle.dbch_reserved = 0;
    Dev.Handle.dbch_handle = (HANDLE)(ULONG_PTR)0x1234;
    Dev.Handle.dbch_hdevnotify = (HDEVNOTIFY)(ULONG_PTR)0x5678;
    Dev.Handle.dbch_eventguid = g_Guid;
    Dev.Handle.dbch_nameoffset = -1;
    Dev.Handle.dbch_data[0] = 0x5a;
    Ret = Send(Window, WM_DEVICECHANGE, DBT_CUSTOMEVENT, (LPARAM)&Dev, &Result, &Error);
    Delivered("WM_DEVICECHANGE handle", Who, Ret, Result, Error, MR_HANDLE);

    memset(&Dev, 0xcc, sizeof(Dev));
    If->dbcc_size = sizeof(Dev.Interface);
    If->dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    If->dbcc_reserved = 0;
    If->dbcc_classguid = g_Guid;
    memcpy(If->dbcc_name, g_IfName, sizeof(g_IfName));
    Ret = Send(Window, WM_DEVICECHANGE, DBT_DEVICEARRIVAL, (LPARAM)&Dev, &Result, &Error);
    Delivered("WM_DEVICECHANGE interface", Who, Ret, Result, Error, MR_INTERFACE);

    BadDeviceRows(Window, Who, !OtherThread && SameProcess);

    /* WM_NOTIFY: within the process the receiver reads the sender's record; Windows does not carry it to another
       process (ERROR_ACCESS_DENIED) */
    Notify.Hdr.hwndFrom = (HWND)(ULONG_PTR)0x1234;
    Notify.Hdr.idFrom = 0x5678;
    Notify.Hdr.code = 0xfffff123;
    Notify.Extra = 0x9abcdef0;
    Ret = Send(Window, WM_NOTIFY, 0x5678, (LPARAM)&Notify, &Result, &Error);
    if (SameProcess)
        Delivered("WM_NOTIFY", Who, Ret, Result, Error, MR_NOTIFY);
    else
        ok(!Ret && Error == ERROR_ACCESS_DENIED, "WM_NOTIFY, %s: ret %d result 0x%lx error %lu\n", Who, Ret,
           (ULONG)Result, Error);
    if (OtherThread)
    {
        /* without waiting: the record must outlive the call */
        static struct { NMHDR Hdr; DWORD Extra; } s_Notify;

        s_Notify.Hdr = Notify.Hdr;
        s_Notify.Extra = Notify.Extra;
        InterlockedExchange(&g_AsyncNotify, 0);
        SetLastError(0xbeef);
        Ret = SendNotifyMessageW(Window, WM_NOTIFY, 0x5678, (LPARAM)&s_Notify);
        Error = GetLastError();
        SendMessageTimeoutW(Window, WM_NULL, 0, 0, SMTO_NORMAL, 5000, NULL);
        ok(Ret && g_AsyncNotify == MR_NOTIFY, "SendNotifyMessage WM_NOTIFY, %s: ret %d error %lu, receiver 0x%lx\n",
           Who, Ret, Error, g_AsyncNotify);
    }

    /* WM_POWERBROADCAST PBT_POWERSETTINGCHANGE: Windows carries the record to another process too */
    Power.Setting = g_Guid;
    Power.Length = sizeof(DWORD);
    Power.Data = 0x11223344;
    Ret = Send(Window, WM_POWERBROADCAST, PBT_POWERSETTINGCHANGE, (LPARAM)&Power, &Result, &Error);
    Delivered("WM_POWERBROADCAST PBT_POWERSETTINGCHANGE", Who, Ret, Result, Error, MR_POWER);
    PowerAsyncRows(Window, Who, SameProcess);
}

/* A window name over 16 KB: what WM_NCCREATE / WM_CREATE see */
static LONG g_NcCreateLen = -1, g_CreateLen = -1;

static LRESULT CALLBACK BigWndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    const CREATESTRUCTW *Cs = (const CREATESTRUCTW *)lParam;

    if (Msg == WM_NCCREATE && Cs && Cs->lpszName && !IS_INTRESOURCE(Cs->lpszName))
        g_NcCreateLen = (LONG)wcslen(Cs->lpszName);
    else if (Msg == WM_CREATE && Cs && Cs->lpszName && !IS_INTRESOURCE(Cs->lpszName))
        g_CreateLen = (LONG)wcslen(Cs->lpszName);
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static BOOL IsNativeI386(void)
{
    BOOL Wow64 = FALSE;

    return sizeof(void *) == 4 && (!IsWow64Process(GetCurrentProcess(), &Wow64) || !Wow64);
}

static void BigNameRows(void)
{
    static const SIZE_T Lengths[] = { 8000, 16000, 20000 };
    WNDCLASSW wc = { 0 };
    PWSTR Name;
    HWND Window;
    SIZE_T i, k;

    wc.lpfnWndProc = BigWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MsgRecordsBitnessBig";
    RegisterClassW(&wc);
    Name = HeapAlloc(GetProcessHeap(), 0, (20000 + 1) * sizeof(WCHAR));
    if (!Name)
    {
        skip("no memory\n");
        return;
    }
    for (k = 0; k < ARRAYSIZE(Lengths); k++)
    {
        SIZE_T n = Lengths[k];

        for (i = 0; i < n; i++)
            Name[i] = L'A' + (WCHAR)(i % 26);
        Name[n] = 0;
        g_NcCreateLen = g_CreateLen = -1;
        Window = CreateWindowExW(0, L"MsgRecordsBitnessBig", Name, WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL,
                                 GetModuleHandleW(NULL), NULL);
        /* the i386 system fails a name of 8000 characters (known, ticketed) */
        todo_ros_if(n == 8000 && IsNativeI386())
            ok(Window && g_NcCreateLen == (LONG)n && g_CreateLen == (LONG)n && GetWindowTextLengthW(Window) == (int)n,
               "CreateWindowEx, name of %lu characters: window %p, WM_NCCREATE %ld, WM_CREATE %ld, text %d\n",
               (ULONG)n, Window, g_NcCreateLen, g_CreateLen, Window ? GetWindowTextLengthW(Window) : -1);
        if (Window)
            DestroyWindow(Window);
    }
    HeapFree(GetProcessHeap(), 0, Name);
}

/* The receiver in another process: a window with the title given, until the parent ends the process */
static void Child(const char *Title)
{
    WCHAR wTitle[64];
    HWND Window;
    MSG Msg;
    int i;

    for (i = 0; Title[i] && i < 63; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    Window = CreateReceiver(wTitle);
    while (Window && GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
}

static void OtherProcess(const char *Exe, const char *Who)
{
    CHAR CmdLine[MAX_PATH + 100], Title[64];
    WCHAR wTitle[64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HWND Window = NULL;
    DWORD Start;
    int i;

    sprintf(Title, "MsgRecordsBitnessChild_%lu", GetCurrentProcessId());
    sprintf(CmdLine, "\"%s\" MessageRecordsBitness child %s", Exe, Title);
    for (i = 0; Title[i]; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("%s: CreateProcess failed with %lu\n", Who, GetLastError());
        return;
    }
    for (Start = GetTickCount(); !Window && GetTickCount() - Start < 15000; )
    {
        Window = FindWindowW(MR_CLASS, wTitle);
        if (!Window)
            Sleep(20);
    }
    ok(Window != NULL, "%s: the child window was not found\n", Who);
    if (Window)
        MessageRows(Window, Who, FALSE, FALSE);
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

START_TEST(MessageRecordsBitness)
{
    CHAR Path[MAX_PATH], *Slash;
    volatile HWND Window = NULL;
    HWND Own;
    HANDLE Thread;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        Child(argv[3]);
        return;
    }
    trace("program bitness %d\n", (int)sizeof(void *) * 8);
    Own = CreateReceiver(L"");
    ok(Own != NULL, "the window of this thread was not created\n");
    if (Own)
    {
        MessageRows(Own, "this thread", TRUE, FALSE);
        DestroyWindow(Own);
    }
    BigNameRows();
    PowerLimitRows();
    PowerCallbackHoldRows();

    Thread = CreateThread(NULL, 0, MrThread, (LPVOID)&Window, 0, NULL);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (Thread)
    {
        while (!Window && WaitForSingleObject(Thread, 10) == WAIT_TIMEOUT)
            ;
        ok(Window != NULL, "the window of the other thread was not created\n");
        if (Window)
        {
            MessageRows(Window, "another thread", TRUE, TRUE);
            PostMessageW(Window, WM_QUIT, 0, 0);
        }
        ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "the other thread did not end\n");
        CloseHandle(Thread);
    }

    /* another process of the same program, and the program of the other bitness next to it */
    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    OtherProcess(Path, "another process");
    Slash = strrchr(Path, '\\');
    if (Slash && (SIZE_T)(Slash - Path) + sizeof("\\user32_apitest_peer.exe") <= sizeof(Path))
    {
        strcpy(Slash + 1, "user32_apitest_peer.exe");
        if (GetFileAttributesA(Path) != INVALID_FILE_ATTRIBUTES)
            OtherProcess(Path, "a process of the other bitness");
        else
            skip("no %s: one bitness only\n", Path);
    }
}
