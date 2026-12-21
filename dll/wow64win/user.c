/* ReactOS WoW64 USER structure and selector translation.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "wow64win.h"

static VOID ProbeOutput(ULONG Address, ULONG Size)
{
    volatile BYTE *Bytes=P32(Address);
    ULONG i;
    if (Address > MAXULONG - Size) RtlRaiseStatus(STATUS_ACCESS_VIOLATION);
    for (i=0;i<Size;++i) Bytes[i]=Bytes[i];
}

static VOID String32(UNICODE_STRING *To, const STRING32 *From)
{
    To->Length = From->Length;
    To->MaximumLength = From->MaximumLength;
    To->Buffer = P32(From->Buffer);
}

static PLARGE_STRING LargeString32(LARGE_STRING *To, ULONG Address)
{
    const LARGE_STRING32 *From = P32(Address);
    if (Address < 0x10000) return P32(Address); /* atom, including NULL */
    To->Length = From->Length;
    To->MaximumLength = From->MaximumLength & 0x7fffffff;
    To->bAnsi = From->MaximumLength >> 31;
    To->Buffer = P32(From->Buffer);
    return To;
}

VOID Msg32ToNative(MSG *To, const MSG32 *From)
{
    To->hwnd = H32(From->hwnd); To->message = From->message;
    To->wParam = From->wParam; To->lParam = (LONG)From->lParam;
    if (From->message == WM_TIMER || From->message == 0x118 /* WM_SYSTIMER */)
        To->lParam = (ULONG_PTR)From->lParam;
    To->time = From->time; To->pt = From->pt;
}
VOID MsgNativeTo32(MSG32 *To, const MSG *From)
{
    To->hwnd = HandleToUlong(From->hwnd); To->message = From->message;
    To->wParam = From->wParam; To->lParam = From->lParam;
    To->time = From->time; To->pt = From->pt;
}
VOID Create32ToNative(CREATESTRUCTW *To, const CREATE32 *From)
{
    To->lpCreateParams = P32(From->lpCreateParams); To->hInstance = P32(From->hInstance);
    To->hMenu = H32(From->hMenu); To->hwndParent = H32(From->hwndParent);
    To->cy = From->cy; To->cx = From->cx; To->y = From->y; To->x = From->x;
    To->style = From->style; To->lpszName = P32(From->lpszName);
    To->lpszClass = P32(From->lpszClass); To->dwExStyle = From->dwExStyle;
}
VOID CreateNativeTo32(CREATE32 *To, const CREATESTRUCTW *From)
{
    To->lpCreateParams = PtrToUlong(From->lpCreateParams); To->hInstance = HandleToUlong(From->hInstance);
    To->hMenu = HandleToUlong(From->hMenu); To->hwndParent = HandleToUlong(From->hwndParent);
    To->cy = From->cy; To->cx = From->cx; To->y = From->y; To->x = From->x;
    To->style = From->style; To->lpszName = PtrToUlong(From->lpszName);
    To->lpszClass = PtrToUlong(From->lpszClass); To->dwExStyle = From->dwExStyle;
}
VOID WindowPos32ToNative(WINDOWPOS *To, const WINDOWPOS32 *From)
{
    To->hwnd = H32(From->hwnd); To->hwndInsertAfter = H32(From->hwndInsertAfter);
    To->x = From->x; To->y = From->y; To->cx = From->cx; To->cy = From->cy; To->flags = From->flags;
}
VOID WindowPosNativeTo32(WINDOWPOS32 *To, const WINDOWPOS *From)
{
    To->hwnd = HandleToUlong(From->hwnd); To->hwndInsertAfter = HandleToUlong(From->hwndInsertAfter);
    To->x = From->x; To->y = From->y; To->cx = From->cx; To->cy = From->cy; To->flags = From->flags;
}
/* HELPINFO: a handle (window or menu) and a pointer-sized context. To keeps the
 * high bits of dwContextId unless the 32-bit side changed the low half. */
VOID Help32ToNative(HELPINFO *To, const HELPINFO32 *From)
{
    To->cbSize = From->cbSize == sizeof(HELPINFO32) ? sizeof(HELPINFO) : From->cbSize;
    To->iContextType = From->iContextType; To->iCtrlId = From->iCtrlId;
    To->hItemHandle = H32(From->hItemHandle);
    if (From->dwContextId != (ULONG)To->dwContextId) To->dwContextId = From->dwContextId;
    To->MousePos = From->MousePos;
}
VOID HelpNativeTo32(HELPINFO32 *To, const HELPINFO *From)
{
    To->cbSize = From->cbSize == sizeof(HELPINFO) ? sizeof(HELPINFO32) : From->cbSize;
    To->iContextType = From->iContextType; To->iCtrlId = From->iCtrlId;
    To->hItemHandle = HandleToUlong(From->hItemHandle);
    To->dwContextId = (ULONG)From->dwContextId;
    To->MousePos = From->MousePos;
}
/* MDINEXTMENU: three handles, written back by the receiver (the menu loop reads hmenuNext / hwndNext) */
VOID NextMenu32ToNative(MDINEXTMENU *To, const MDINEXTMENU32 *From)
{
    To->hmenuIn = H32(From->hmenuIn); To->hmenuNext = H32(From->hmenuNext); To->hwndNext = H32(From->hwndNext);
}
VOID NextMenuNativeTo32(MDINEXTMENU32 *To, const MDINEXTMENU *From)
{
    To->hmenuIn = HandleToUlong(From->hmenuIn); To->hmenuNext = HandleToUlong(From->hmenuNext);
    To->hwndNext = HandleToUlong(From->hwndNext);
}

ULONG RecordSize32(UINT Message, ULONG *Native)
{
    ULONG N, G;
    switch (Message)
    {
    case WM_DELETEITEM: N = sizeof(DELETEITEMSTRUCT); G = sizeof(DELETEITEM32); break;
    case WM_COMPAREITEM: N = sizeof(COMPAREITEMSTRUCT); G = sizeof(COMPAREITEM32); break;
    case WM_MENUGETOBJECT: N = sizeof(MENUGETOBJECTINFO); G = sizeof(MENUGETOBJECT32); break;
    /* WM_DROPOBJECT, WM_QUERYDROPOBJECT, WM_DRAGLOOP, WM_DRAGSELECT, WM_DRAGMOVE (not WM_BEGINDRAG: win32k refuses
     * it across processes) */
    case 0x022a: case 0x022b: case 0x022d: case 0x022e: case 0x022f: N = sizeof(DROPSTRUCT); G = sizeof(DROP32); break;
    case 0x0164 /* CB_GETCOMBOBOXINFO */: N = sizeof(COMBOBOXINFO); G = sizeof(COMBOBOXINFO32); break;
    default: return 0;
    }
    if (Native) *Native = N;
    return G;
}

/* Handles are sign-extended, item data and the pointers of WM_MENUGETOBJECT (meaningless in another process)
 * zero-extended. CB_GETCOMBOBOXINFO: cbSize as the guest gave it (a 64-bit combo box then refuses a 32-bit size,
 * as on Windows). */
VOID Record32ToNative(UINT Message, PVOID To, const VOID *From)
{
    switch (Message)
    {
    case WM_DELETEITEM:
    {
        DELETEITEMSTRUCT *n = To; const DELETEITEM32 *g = From;
        n->CtlType = g->CtlType; n->CtlID = g->CtlID; n->itemID = g->itemID; n->hwndItem = H32(g->hwndItem);
        n->itemData = g->itemData;
        break;
    }
    case WM_COMPAREITEM:
    {
        COMPAREITEMSTRUCT *n = To; const COMPAREITEM32 *g = From;
        n->CtlType = g->CtlType; n->CtlID = g->CtlID; n->hwndItem = H32(g->hwndItem);
        n->itemID1 = g->itemID1; n->itemData1 = g->itemData1; n->itemID2 = g->itemID2; n->itemData2 = g->itemData2;
        n->dwLocaleId = g->dwLocaleId;
        break;
    }
    case WM_MENUGETOBJECT:
    {
        MENUGETOBJECTINFO *n = To; const MENUGETOBJECT32 *g = From;
        n->dwFlags = g->dwFlags; n->uPos = g->uPos; n->hmenu = H32(g->hmenu); n->riid = P32(g->riid);
        n->pvObj = P32(g->pvObj);
        break;
    }
    case 0x022a: case 0x022b: case 0x022d: case 0x022e: case 0x022f:
    {
        DROPSTRUCT *n = To; const DROP32 *g = From;
        n->hwndSource = H32(g->hwndSource); n->hwndSink = H32(g->hwndSink); n->wFmt = g->wFmt;
        n->dwData = g->dwData; n->ptDrop = g->ptDrop; n->dwControlData = g->dwControlData;
        break;
    }
    case 0x0164:
    {
        COMBOBOXINFO *n = To; const COMBOBOXINFO32 *g = From;
        n->cbSize = g->cbSize; n->rcItem = g->rcItem; n->rcButton = g->rcButton; n->stateButton = g->stateButton;
        n->hwndCombo = H32(g->hwndCombo); n->hwndItem = H32(g->hwndItem); n->hwndList = H32(g->hwndList);
        break;
    }
    }
}

/* CB_GETCOMBOBOXINFO: cbSize is the guest's own size (a 32-bit window procedure checks it against that) */
VOID RecordNativeTo32(UINT Message, PVOID To, const VOID *From)
{
    switch (Message)
    {
    case WM_DELETEITEM:
    {
        DELETEITEM32 *g = To; const DELETEITEMSTRUCT *n = From;
        g->CtlType = n->CtlType; g->CtlID = n->CtlID; g->itemID = n->itemID; g->hwndItem = HandleToUlong(n->hwndItem);
        g->itemData = (ULONG)n->itemData;
        break;
    }
    case WM_COMPAREITEM:
    {
        COMPAREITEM32 *g = To; const COMPAREITEMSTRUCT *n = From;
        g->CtlType = n->CtlType; g->CtlID = n->CtlID; g->hwndItem = HandleToUlong(n->hwndItem);
        g->itemID1 = n->itemID1; g->itemData1 = (ULONG)n->itemData1; g->itemID2 = n->itemID2;
        g->itemData2 = (ULONG)n->itemData2; g->dwLocaleId = n->dwLocaleId;
        break;
    }
    case WM_MENUGETOBJECT:
    {
        MENUGETOBJECT32 *g = To; const MENUGETOBJECTINFO *n = From;
        g->dwFlags = n->dwFlags; g->uPos = n->uPos; g->hmenu = HandleToUlong(n->hmenu);
        g->riid = PtrToUlong(n->riid); g->pvObj = PtrToUlong(n->pvObj);
        break;
    }
    case 0x022a: case 0x022b: case 0x022d: case 0x022e: case 0x022f:
    {
        DROP32 *g = To; const DROPSTRUCT *n = From;
        g->hwndSource = HandleToUlong(n->hwndSource); g->hwndSink = HandleToUlong(n->hwndSink); g->wFmt = n->wFmt;
        g->dwData = (ULONG)n->dwData; g->ptDrop = n->ptDrop; g->dwControlData = n->dwControlData;
        break;
    }
    case 0x0164:
    {
        COMBOBOXINFO32 *g = To; const COMBOBOXINFO *n = From;
        g->cbSize = sizeof(COMBOBOXINFO32); g->rcItem = n->rcItem; g->rcButton = n->rcButton;
        g->stateButton = n->stateButton; g->hwndCombo = HandleToUlong(n->hwndCombo);
        g->hwndItem = HandleToUlong(n->hwndItem); g->hwndList = HandleToUlong(n->hwndList);
        break;
    }
    }
}

/* lParam of a record message (RecordSize32) for a window of another process: win32k carries the record in its own
 * layout, so the guest's record is converted (a window of this process gets the guest pointer, see below) */
static BOOL RecordForOtherProcess(const ULONG *a)
{
    ULONG_PTR Process;
    if (!a[3] || !RecordSize32(a[1], NULL)) return FALSE;
    if (!a[0] || a[0] == 0xffff || a[0] == MAXULONG) return FALSE;
    Process = NtUserQueryWindow(H(0), QUERY_WINDOW_UNIQUE_PROCESS_ID);
    return Process && Process != (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess;
}
static VOID Class32ToNative(WNDCLASSEXW *To, const CLASS32 *From)
{
    To->cbSize = sizeof(*To); To->style = From->style;
    To->lpfnWndProc = P32(From->lpfnWndProc); To->cbClsExtra = From->cbClsExtra; To->cbWndExtra = From->cbWndExtra;
    To->hInstance = P32(From->hInstance); To->hIcon = H32(From->hIcon); To->hCursor = H32(From->hCursor);
    To->hbrBackground = P32(From->hbrBackground); To->lpszMenuName = P32(From->lpszMenuName);
    To->lpszClassName = P32(From->lpszClassName); To->hIconSm = H32(From->hIconSm);
}
static VOID ClassNativeTo32(CLASS32 *To, const WNDCLASSEXW *From)
{
    To->cbSize = sizeof(*To); To->style = From->style;
    To->lpfnWndProc = PtrToUlong(From->lpfnWndProc); To->cbClsExtra = From->cbClsExtra; To->cbWndExtra = From->cbWndExtra;
    To->hInstance = HandleToUlong(From->hInstance); To->hIcon = HandleToUlong(From->hIcon); To->hCursor = HandleToUlong(From->hCursor);
    To->hbrBackground = HandleToUlong(From->hbrBackground); To->lpszMenuName = PtrToUlong(From->lpszMenuName);
    To->lpszClassName = PtrToUlong(From->lpszClassName); To->hIconSm = HandleToUlong(From->hIconSm);
}
static VOID Paint32ToNative(PAINTSTRUCT *To, const PAINT32 *From)
{
    To->hdc = P32(From->hdc); To->fErase = From->fErase; To->rcPaint = From->rcPaint;
    To->fRestore = From->fRestore; To->fIncUpdate = From->fIncUpdate;
    RtlCopyMemory(To->rgbReserved, From->rgbReserved, sizeof(To->rgbReserved));
}
static VOID PaintNativeTo32(PAINT32 *To, const PAINTSTRUCT *From)
{
    To->hdc = HandleToUlong(From->hdc); To->fErase = From->fErase; To->rcPaint = From->rcPaint;
    To->fRestore = From->fRestore; To->fIncUpdate = From->fIncUpdate;
    RtlCopyMemory(To->rgbReserved, From->rgbReserved, sizeof(To->rgbReserved));
}

/* Messages whose lParam points to a record that win32k never reads (it hands the pointer to the window
 * procedure as it is, the kernel's message table has no size for them): the pointer travels as the guest
 * pointer, zero-extended, and the window procedure reads the guest layout. That holds while the receiver
 * runs in this process, and only for a send that waits for it (not SendNotifyMessage or a callback send). */
static BOOL IsGuestPointerMessage(UINT Message, ULONG Wparam)
{
    switch (Message)
    {
    case WM_DELETEITEM: case WM_COMPAREITEM: case WM_MDICREATE: case WM_MENUGETOBJECT: case 0x0164 /* CB_GETCOMBOBOXINFO */:
        return TRUE;
    /* The Win16-era list box drag messages: lParam is a DROPSTRUCT that win32k does not read or capture
     * (WM_DROPOBJECT, WM_QUERYDROPOBJECT, WM_BEGINDRAG, WM_DRAGLOOP, WM_DRAGSELECT, WM_DRAGMOVE) */
    case 0x022a: case 0x022b: case 0x022c: case 0x022d: case 0x022e: case 0x022f:
        return TRUE;
    /* WM_IME_REQUEST: every command has a COMPOSITIONFORM / CANDIDATEFORM / LOGFONT / RECONVERTSTRING /
     * IMECHARPOSITION record (flat, no pointers) or none */
    case 0x0288:
        return TRUE;
    /* WM_IME_CONTROL: IMC_GET/SETCANDIDATEPOS, IMC_GET/SETCOMPOSITIONFONT, IMC_GET/SETCOMPOSITIONWINDOW carry a
     * record; the others (conversion/sentence/open status, status window position packed as x,y) are scalars */
    case 0x0283:
        return Wparam >= 0x07 && Wparam <= 0x0c;
    }
    return FALSE;
}

/* TRUE: send the guest pointer on. Otherwise the last error is set. Async: the message is not in win32k's table of
 * pointer messages (WM_IME_CONTROL, WM_BEGINDRAG), which refuses an unwaited send for them; the record is
 * then only as valid as it is on i386, where the pointer travels raw too. Windows delivers SendNotifyMessage and
 * SendMessageCallback of WM_BEGINDRAG within the process (measured). */
static BOOL GuestPointerAllowed(const ULONG *a, BOOL Async)
{
    ULONG_PTR Thread, Process;
    BOOL Waits = TRUE;
    /* WM_BEGINDRAG and WM_IME_REQUEST with a record to a window of another process or to a broadcast: win32k
     * refuses them on every send path (as a post), so the caller gets win32k's answer */
    if ((a[1] == 0x022c || a[1] == 0x0288) &&
        (a[5] == FNID_SENDMESSAGE || a[5] == FNID_SENDMESSAGEFF || a[5] == FNID_SENDMESSAGEWTOOPTION ||
         a[5] == FNID_SENDNOTIFYMESSAGE || a[5] == FNID_SENDMESSAGECALLBACK))
    {
        if (a[0] == 0xffff || a[0] == MAXULONG)
            return TRUE;
        Process = a[0] ? NtUserQueryWindow(H(0), QUERY_WINDOW_UNIQUE_PROCESS_ID) : 0;
        if (Process && Process != (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess)
            return TRUE;
    }
    switch (a[5])
    {
    case FNID_DEFWINDOWPROC: case FNID_SCROLLBAR: case FNID_DESKTOP: case FNID_MENU:
    case FNID_SENDMESSAGE: case FNID_SENDMESSAGEFF: case FNID_SENDMESSAGEWTOOPTION:
    case FNID_CALLWNDPROC: case FNID_CALLWNDPROCRET:
        break;
    case FNID_SENDNOTIFYMESSAGE: case FNID_SENDMESSAGECALLBACK:
        if (!Async)
        {
            /* the sender would not wait for the receiver: like win32k does for the messages in its table */
            RtlSetLastWin32Error(ERROR_MESSAGE_SYNC_ONLY);
            return FALSE;
        }
        Waits = FALSE;
        break;
    default:
        RtlSetLastWin32Error(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }
    /* no window or a broadcast: nothing that can be checked */
    if (!a[0] || a[0] == 0xffff || a[0] == MAXULONG)
    {
        RtlSetLastWin32Error(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }
    Thread = NtUserQueryWindow(H(0), QUERY_WINDOW_UNIQUE_THREAD_ID);
    /* not a window: win32k fails the call without looking at lParam */
    if (!Thread || Thread == (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread) return TRUE;
    /* another thread of this process: the pointer is valid there. A send that waits has the sender wait for the
     * receiver (a send with a timeout can return first, leaving the receiver a record on a stack that is gone,
     * as it does on i386). A window of another process cannot read the guest's memory at all. */
    if (NtUserQueryWindow(H(0), QUERY_WINDOW_UNIQUE_PROCESS_ID) == (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess &&
        (!Waits || a[5] == FNID_SENDMESSAGE || a[5] == FNID_SENDMESSAGEFF || a[5] == FNID_SENDMESSAGEWTOOPTION))
        return TRUE;
    /* A send to a window of another process: win32k carries a WM_IME_CONTROL record itself (one layout for 32-bit
     * and 64-bit); it reads the guest's record at the guest address */
    if (a[1] == 0x0283 /* WM_IME_CONTROL */ &&
        (a[5] == FNID_SENDMESSAGE || a[5] == FNID_SENDMESSAGEFF || a[5] == FNID_SENDMESSAGEWTOOPTION))
        return TRUE;
    /* WM_MDICREATE to a window of another process: win32k decides on the bitness of the receiver and refuses the send
     * without reading the record, so the guest pointer travels on. That holds for the three sends only: the other
     * function ids do not go through the send of win32k. */
    if (a[1] == WM_MDICREATE &&
        (a[5] == FNID_SENDMESSAGE || a[5] == FNID_SENDMESSAGEFF || a[5] == FNID_SENDMESSAGEWTOOPTION))
        return TRUE;
    RtlSetLastWin32Error(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

#ifndef PBT_POWERSETTINGCHANGE
#define PBT_POWERSETTINGCHANGE 0x8013
#endif

/* System pointer messages without a reviewed translation (generate.py, from the message catalogue): a guest
 * layout must not reach win32k for them */
static BOOL BlockedMessage(UINT Message)
{
    static const USHORT Blocked[] =
    {
#include "messages-unsupported.inc"
        0
    };
    ULONG i;
    for (i = 0; Blocked[i]; i++)
        if (Blocked[i] == Message) return TRUE;
    return FALSE;
}

/* The DEV_BROADCAST_* records of WM_DEVICECHANGE: all but DEV_BROADCAST_HANDLE (a handle and an HDEVNOTIFY, 44 bytes
 * for i386 and 56 for amd64 up to the data) have one layout for both */
typedef struct
{
    DWORD dbch_size, dbch_devicetype, dbch_reserved;
    ULONG dbch_handle, dbch_hdevnotify;
    GUID dbch_eventguid;
    LONG dbch_nameoffset;
} DEVHANDLE32;
C_ASSERT(sizeof(DEVHANDLE32) == 40);
C_ASSERT(FIELD_OFFSET(DEV_BROADCAST_HANDLE, dbch_data) == 52);

/* The size in the other layout of a WM_DEVICECHANGE record of Size bytes (dbch_size) of DeviceType, written by
 * a program of the bitness Guest says; 0 when the record is shorter than its header or a DEV_BROADCAST_HANDLE too
 * short for its fields. A type that is not known goes as it is (Windows 10 delivers it unchanged between the
 * bitnesses, measured). */
ULONG DeviceChangeOtherSize(DWORD DeviceType, ULONG Size, BOOL Guest)
{
    ULONG Fixed = Guest ? sizeof(DEVHANDLE32) : FIELD_OFFSET(DEV_BROADCAST_HANDLE, dbch_data);
    if (Size < sizeof(DEV_BROADCAST_HDR)) return 0;
    if (DeviceType != DBT_DEVTYP_HANDLE) return Size;
    if (Size < Fixed) return 0;
    return Guest ? Size - sizeof(DEVHANDLE32) + FIELD_OFFSET(DEV_BROADCAST_HANDLE, dbch_data)
                 : Size - FIELD_OFFSET(DEV_BROADCAST_HANDLE, dbch_data) + sizeof(DEVHANDLE32);
}

/* A WM_DEVICECHANGE record of DeviceType and Size bytes from one layout into the other (OtherSize bytes, from
 * DeviceChangeOtherSize for that type and size: the record is not read for them again, its owner can change it
 * meanwhile); the data behind a DEV_BROADCAST_HANDLE moves with it, dbch_size is the new size */
VOID DeviceChangeConvert(PVOID To, const VOID *From, DWORD DeviceType, ULONG Size, ULONG OtherSize, BOOL FromGuest)
{
    if (DeviceType != DBT_DEVTYP_HANDLE)
    {
        RtlCopyMemory(To, From, Size);
    }
    else if (FromGuest)
    {
        const DEVHANDLE32 *g = From;
        DEV_BROADCAST_HANDLE *n = To;
        RtlZeroMemory(n, FIELD_OFFSET(DEV_BROADCAST_HANDLE, dbch_data));
        n->dbch_devicetype = DeviceType; n->dbch_reserved = g->dbch_reserved;
        n->dbch_handle = H32(g->dbch_handle); n->dbch_hdevnotify = (HDEVNOTIFY)H32(g->dbch_hdevnotify);
        n->dbch_eventguid = g->dbch_eventguid; n->dbch_nameoffset = g->dbch_nameoffset;
        RtlCopyMemory(n->dbch_data, g + 1, Size - sizeof(*g));
    }
    else
    {
        const DEV_BROADCAST_HANDLE *n = From;
        DEVHANDLE32 *g = To;
        g->dbch_devicetype = DeviceType; g->dbch_reserved = n->dbch_reserved;
        g->dbch_handle = HandleToUlong(n->dbch_handle); g->dbch_hdevnotify = HandleToUlong(n->dbch_hdevnotify);
        g->dbch_eventguid = n->dbch_eventguid; g->dbch_nameoffset = n->dbch_nameoffset;
        RtlCopyMemory(g + 1, n->dbch_data, Size - FIELD_OFFSET(DEV_BROADCAST_HANDLE, dbch_data));
    }
    ((DEV_BROADCAST_HDR *)To)->dbch_size = OtherSize;
}

static ULONG_PTR MessageCallNative(ULONG *a)
{
    LRESULT Result = 0;
    BOOL Ret;
    LPARAM Param = S(3);
    union
    {
        CREATESTRUCTW Create; WINDOWPOS Pos; struct { NCCALCSIZE_PARAMS Params; WINDOWPOS Pos; } Nc;
        MEASUREITEMSTRUCT Measure; DRAWITEMSTRUCT Draw; HELPINFO Help; MDINEXTMENU NextMenu; MSG Msg;
        DELETEITEMSTRUCT Delete; COMPAREITEMSTRUCT Compare; MENUGETOBJECTINFO GetObject;
        DROPSTRUCT Drop; COMBOBOXINFO ComboInfo; MDICREATESTRUCTW Mdi;
    } Buffer;
    BOOL Record = FALSE;
    DOSENDMESSAGE Timeout;
    CALL_BACK_INFO Callback;
    BROADCASTPARM Broadcast;
    ULONG_PTR ResultInfo = a[4] ? (ULONG_PTR)&Result : 0;
    COPYDATASTRUCT *Copy = NULL;
    PVOID Device = NULL;
    /* WM_NOTIFY is an application-defined record beginning with NMHDR. The kernel does not read or carry it: a
     * window of this process (any thread, every send path) gets the guest pointer and reads the guest layout, as
     * on i386; a window of another process is refused by win32k (ERROR_ACCESS_DENIED, as Windows 10 answers a
     * 32-bit sender, measured). */
    if (a[1] == WM_NOTIFY)
    {
        Param = (LPARAM)P(3);
    }
    else if (RecordForOtherProcess(a))
    {
        /* win32k copies the record in its own layout to the other process (and back for CB_GETCOMBOBOXINFO) */
        RtlZeroMemory(&Buffer, sizeof(Buffer));
        Record32ToNative(a[1], &Buffer, P(3));
        Param = (LPARAM)&Buffer;
        Record = TRUE;
    }
    else if (a[1] == WM_MDICREATE && a[3] && a[0] && a[0] != 0xffff && a[0] != MAXULONG &&
             NtUserQueryWindow(H(0), QUERY_WINDOW_UNIQUE_PROCESS_ID) != (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess &&
             NtUserQueryWindow(H(0), QUERY_WINDOW_UNIQUE_THREAD_ID))
    {
        /* A window of another process: win32k copies the record and the two strings in its own layout (and refuses the
         * other bitness itself). The strings are read where the guest has them. */
        const MDICREATE32 *g = P(3);

        if (!GuestPointerAllowed(a, FALSE)) return FALSE;
        RtlZeroMemory(&Buffer, sizeof(Buffer));
        Buffer.Mdi.szClass = P32(g->szClass); Buffer.Mdi.szTitle = P32(g->szTitle); Buffer.Mdi.hOwner = P32(g->hOwner);
        Buffer.Mdi.x = g->x; Buffer.Mdi.y = g->y; Buffer.Mdi.cx = g->cx; Buffer.Mdi.cy = g->cy;
        Buffer.Mdi.style = g->style; Buffer.Mdi.lParam = (LPARAM)g->lParam;
        Param = (LPARAM)&Buffer.Mdi;
        Record = TRUE;
    }
    else if (a[1] == WM_GETDLGCODE)
    {
        /* lParam is NULL or the MSG the dialog manager is about to handle. The
         * kernel does not inspect it and the window procedure reads the guest
         * layout, so on the calling thread it travels as the guest pointer
         * (zero-extended: a pointer above 2 GB is not a negative number). A
         * window of another process gets win32k's copy of the MSG in its own
         * layout (the 32-bit layer converts it for a 32-bit receiver). */
        if (a[3])
        {
            if (NtUserQueryWindow(H(0), QUERY_WINDOW_UNIQUE_THREAD_ID) ==
                (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread)
                Param = (LPARAM)P(3);
            else if (a[0] && a[0] != 0xffff && a[0] != MAXULONG &&
                     NtUserQueryWindow(H(0), QUERY_WINDOW_UNIQUE_PROCESS_ID) !=
                     (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess)
            {
                Msg32ToNative(&Buffer.Msg, P(3));
                Param = (LPARAM)&Buffer.Msg;
            }
            else
            {
                RtlSetLastWin32Error(ERROR_CALL_NOT_IMPLEMENTED);
                return FALSE;
            }
        }
    }
    else if (IsGuestPointerMessage(a[1], a[2]))
    {
        if (a[3])
        {
            if (!GuestPointerAllowed(a, a[1] == 0x0283 || a[1] == 0x022c)) return FALSE;
            Param = (LPARAM)P(3);
        }
    }
    /* A NULL lParam has no guest layout to translate: the message travels as it is (the 32-bit user32 sends such a
     * message to DefWindowProc and to the SCROLLBAR window procedure, e.g. WM_HELP or WM_MDICREATE with nothing
     * attached). */
    else if (a[3] && BlockedMessage(a[1]))
    {
        RtlSetLastWin32Error(ERROR_CALL_NOT_IMPLEMENTED); return FALSE;
    }
    if (a[4]) ProbeOutput(a[4], sizeof(ULONG));
    switch (a[5])
    {
    case FNID_DEFWINDOWPROC: case FNID_SCROLLBAR: case FNID_DESKTOP: case FNID_MENU:
    case FNID_SENDMESSAGE: case FNID_SENDNOTIFYMESSAGE:
    case FNID_CALLWNDPROC: case FNID_CALLWNDPROCRET: break;
    case FNID_SENDMESSAGECALLBACK:
        if (!a[4]) return FALSE;
        Callback.CallBack = P32(((ULONG *)P(4))[0]); Callback.Context = ((ULONG *)P(4))[1];
        ResultInfo = (ULONG_PTR)&Callback; break;
    case FNID_SENDMESSAGEFF: case FNID_SENDMESSAGEWTOOPTION:
        if (!a[4]) return FALSE;
        ProbeOutput(a[4],3*sizeof(ULONG));
        Timeout.uFlags = ((ULONG *)P(4))[0]; Timeout.uTimeout = ((ULONG *)P(4))[1]; Timeout.Result = 0;
        ResultInfo = (ULONG_PTR)&Timeout; break;
    case FNID_BROADCASTSYSTEMMESSAGE:
    {
        /* the guest's BROADCASTPARM: win32k reads it and writes hDesk / hWnd of a denying window back */
        const BROADCASTPARM32 *From = P(4);
        if (!a[4]) return FALSE;
        ProbeOutput(a[4], sizeof(BROADCASTPARM32));
        Broadcast.flags = From->flags; Broadcast.recipients = From->recipients;
        Broadcast.hDesk = H32(From->hDesk); Broadcast.hWnd = H32(From->hWnd); Broadcast.luid = From->luid;
        ResultInfo = (ULONG_PTR)&Broadcast; break;
    }
    default:
        RtlSetLastWin32Error(ERROR_CALL_NOT_IMPLEMENTED); return FALSE;
    }
    /* Pointer-bearing messages used during creation and resizing. Plain
     * integer LPARAMs retain signed transport; flat buffers retain their address. */
    if (a[3]) switch (a[1])
    {
    case WM_CREATE: case WM_NCCREATE:
        Create32ToNative(&Buffer.Create, P(3)); Param = (LPARAM)&Buffer.Create; break;
    case WM_WINDOWPOSCHANGING: case WM_WINDOWPOSCHANGED:
        WindowPos32ToNative(&Buffer.Pos, P(3)); Param = (LPARAM)&Buffer.Pos; break;
    case WM_NCCALCSIZE:
        if (a[2])
        {
            const NCCALCSIZE32 *From = P(3);
            RtlCopyMemory(Buffer.Nc.Params.rgrc, From->rgrc, sizeof(From->rgrc));
            WindowPos32ToNative(&Buffer.Nc.Pos, P32(From->lppos));
            Buffer.Nc.Params.lppos = &Buffer.Nc.Pos; Param = (LPARAM)&Buffer.Nc.Params;
        }
        else Param = (LPARAM)P(3);
        break;
    case WM_MEASUREITEM:
    {
        const MEASUREITEM32 *From = P(3);
        RtlZeroMemory(&Buffer.Measure, sizeof(Buffer.Measure));
        Buffer.Measure.CtlType = From->CtlType; Buffer.Measure.CtlID = From->CtlID;
        Buffer.Measure.itemID = From->itemID; Buffer.Measure.itemWidth = From->itemWidth;
        Buffer.Measure.itemHeight = From->itemHeight; Buffer.Measure.itemData = From->itemData;
        Param = (LPARAM)&Buffer.Measure; break;
    }
    case WM_DRAWITEM:
    {
        /* hwndItem is the HMENU for ODT_MENU */
        const DRAWITEM32 *From = P(3);
        RtlZeroMemory(&Buffer.Draw, sizeof(Buffer.Draw));
        Buffer.Draw.CtlType = From->CtlType; Buffer.Draw.CtlID = From->CtlID;
        Buffer.Draw.itemID = From->itemID; Buffer.Draw.itemAction = From->itemAction;
        Buffer.Draw.itemState = From->itemState; Buffer.Draw.hwndItem = H32(From->hwndItem);
        Buffer.Draw.hDC = (HDC)(ULONG_PTR)From->hDC; Buffer.Draw.rcItem = From->rcItem;
        Buffer.Draw.itemData = From->itemData;
        Param = (LPARAM)&Buffer.Draw; break;
    }
    case WM_NEXTMENU:
        /* win32k copies sizeof(MDINEXTMENU) to and from the receiver */
        RtlZeroMemory(&Buffer.NextMenu, sizeof(Buffer.NextMenu));
        NextMenu32ToNative(&Buffer.NextMenu, P(3)); Param = (LPARAM)&Buffer.NextMenu; break;
    case WM_HELP:
        /* win32k copies sizeof(HELPINFO) to and from the receiver */
        RtlZeroMemory(&Buffer.Help, sizeof(Buffer.Help));
        Help32ToNative(&Buffer.Help, P(3)); Param = (LPARAM)&Buffer.Help; break;
    case WM_COPYDATA:
    {
        /* user32 packed the record and its data into one guest block. The
         * kernel copies sizeof(COPYDATASTRUCT) + cbData bytes from lParam,
         * ignoring lpData, so take the data from behind the guest record and
         * put it right behind the native one. */
        const COPYDATA32 *From = P(3);
        ULONG Bytes = From->cbData;
        if (Bytes > MAXLONG - sizeof(COPYDATASTRUCT))
        {
            RtlSetLastWin32Error(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        Copy = RtlAllocateHeap(RtlGetProcessHeap(), 0, sizeof(*Copy) + Bytes);
        if (!Copy)
        {
            RtlSetLastWin32Error(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
        _SEH2_TRY
        {
            Copy->dwData = From->dwData;
            Copy->cbData = Bytes;
            Copy->lpData = Copy + 1;
            RtlCopyMemory(Copy + 1, From + 1, Bytes);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            RtlFreeHeap(RtlGetProcessHeap(), 0, Copy);
            Copy = NULL;
        }
        _SEH2_END;
        if (!Copy)
        {
            RtlSetLastWin32Error(ERROR_NOACCESS);
            return FALSE;
        }
        Param = (LPARAM)Copy;
        break;
    }
    case WM_DEVICECHANGE:
    {
        /* With the 0x8000 bit in wParam lParam is a DEV_BROADCAST_* record, which win32k copies by its dbch_size (to
         * this thread's window too): converted into the native layout (only DEV_BROADCAST_HANDLE differs). Windows
         * 10 (measured): a record shorter than its header fails with ERROR_INVALID_PARAMETER; a DEV_BROADCAST_HANDLE
         * too short for its fields is not delivered, the last error unchanged (a 64-bit sender; Windows ends a
         * 32-bit sender's process there, which this layer does not do). */
        const DEV_BROADCAST_HDR *From = P(3);
        DEV_BROADCAST_HDR Header;
        ULONG Size = 0;
        BOOL Read = TRUE;
        if (!(a[2] & 0x8000)) break;
        _SEH2_TRY
        {
            Header = *From;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Read = FALSE;
        }
        _SEH2_END;
        if (!Read)
        {
            RtlSetLastWin32Error(ERROR_NOACCESS);
            return FALSE;
        }
        /* win32k does not copy more than 256 MB either */
        if (Header.dbch_size < sizeof(DEV_BROADCAST_HDR) || Header.dbch_size > 0x10000000)
        {
            RtlSetLastWin32Error(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        Size = DeviceChangeOtherSize(Header.dbch_devicetype, Header.dbch_size, TRUE);
        if (!Size) return FALSE;
        Device = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
        if (!Device)
        {
            RtlSetLastWin32Error(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
        _SEH2_TRY
        {
            DeviceChangeConvert(Device, From, Header.dbch_devicetype, Header.dbch_size, Size, TRUE);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Read = FALSE;
        }
        _SEH2_END;
        if (!Read)
        {
            RtlFreeHeap(RtlGetProcessHeap(), 0, Device);
            RtlSetLastWin32Error(ERROR_NOACCESS);
            return FALSE;
        }
        Param = (LPARAM)Device;
        break;
    }
    case WM_POWERBROADCAST:
        /* PBT_POWERSETTINGCHANGE: a POWERBROADCAST_SETTING (GUID, length, bytes), one layout for both, which win32k
         * neither reads nor carries; another wParam has a value in lParam */
        if (a[2] == PBT_POWERSETTINGCHANGE) Param = (LPARAM)P(3);
        break;
    case WM_SETTEXT: case WM_GETTEXT: case WM_SETTINGCHANGE: case WM_GETMINMAXINFO: case WM_STYLECHANGING:
    case WM_STYLECHANGED: case WM_SIZING: case WM_MOVING:
    case EM_GETRECT: case EM_SETRECT: case EM_SETRECTNP: case EM_REPLACESEL: case EM_GETLINE:
    case LB_ADDSTRING: case LB_INSERTSTRING: case LB_FINDSTRING: case LB_FINDSTRINGEXACT:
    case LB_SELECTSTRING: case LB_GETTEXT: case LB_GETITEMRECT:
    case CB_ADDSTRING: case CB_INSERTSTRING: case CB_FINDSTRING: case CB_FINDSTRINGEXACT:
    case CB_SELECTSTRING: case CB_GETLBTEXT: case CB_GETDROPPEDCONTROLRECT: case WM_ASKCBFORMATNAME:
    /* The other messages whose lParam is a buffer with the same layout for both (win32k copies it for a window
     * of another process): an address above 2 GB is not a negative number */
    case EM_GETSEL: case EM_SETTABSTOPS: case SBM_GETRANGE: case SBM_SETSCROLLINFO: case SBM_GETSCROLLINFO:
    case SBM_GETSCROLLBARINFO: case CB_GETEDITSEL: case CB_DIR: case LB_DIR: case LB_ADDFILE: case LB_GETSELITEMS:
    case LB_SETTABSTOPS: case WM_DEVMODECHANGE: case WM_MDIGETACTIVE: case WM_GETTITLEBARINFOEX:
    case 0x02E0 /* WM_DPICHANGED */: case 0x02E4 /* WM_GETDPISCALEDSIZE */:
    /* WM_COPYGLOBALDATA: wParam bytes at lParam in the guest, which win32k copies (READ); the receiver's
     * user32 turns the copy into a new global block */
    case WM_COPYGLOBALDATA:
        Param = (LPARAM)P(3); break;
    /* DDE: lParam is a packed pair of words or a global handle of the sender (an HGLOBAL, zero-extended); the
     * kernel only tracks the conversation (WM_DDE_ACK across processes) */
    case WM_DDE_ACK: case WM_DDE_ADVISE: case WM_DDE_DATA: case WM_DDE_POKE: case WM_DDE_EXECUTE:
        Param = (LPARAM)P(3); break;
    }
    Ret = NtUserMessageCall(H(0), a[1], a[2], Param, ResultInfo, a[5], a[6]);
    if (Copy) RtlFreeHeap(RtlGetProcessHeap(), 0, Copy);
    if (Device) RtlFreeHeap(RtlGetProcessHeap(), 0, Device);
    if (Record && a[1] == 0x0164 /* CB_GETCOMBOBOXINFO */)
    {
        /* the fields of the record, cbSize the guest record's size whether the receiver filled it or not (measured on
         * Windows for a 32-bit sender); written only when something changed (the record may be in read-only
         * memory) */
        COMBOBOXINFO32 Back, *To = P(3);
        RecordNativeTo32(a[1], &Back, &Buffer.ComboInfo);
        Back.cbSize = sizeof(COMBOBOXINFO32);
        if (RtlCompareMemory(&Back, To, sizeof(Back)) != sizeof(Back)) *To = Back;
    }
    if (a[3]) switch (a[1])
    {
    case WM_WINDOWPOSCHANGING: WindowPosNativeTo32(P(3), &Buffer.Pos); break;
    case WM_MEASUREITEM:
    {
        MEASUREITEM32 *To = P(3);
        To->CtlType = Buffer.Measure.CtlType; To->CtlID = Buffer.Measure.CtlID;
        To->itemID = Buffer.Measure.itemID; To->itemWidth = Buffer.Measure.itemWidth;
        To->itemHeight = Buffer.Measure.itemHeight; To->itemData = (ULONG)Buffer.Measure.itemData;
        break;
    }
    case WM_HELP:
    {
        /* write only what changed: the record may be in read-only memory */
        HELPINFO32 Back, *To = P(3);
        HelpNativeTo32(&Back, &Buffer.Help);
        if (RtlCompareMemory(&Back, To, sizeof(Back)) != sizeof(Back)) *To = Back;
        break;
    }
    case WM_NEXTMENU:
    {
        MDINEXTMENU32 Back, *To = P(3);
        NextMenuNativeTo32(&Back, &Buffer.NextMenu);
        if (RtlCompareMemory(&Back, To, sizeof(Back)) != sizeof(Back)) *To = Back;
        break;
    }
    case WM_NCCALCSIZE:
        if (a[2])
        {
            NCCALCSIZE32 *To = P(3);
            RtlCopyMemory(To->rgrc, Buffer.Nc.Params.rgrc, sizeof(To->rgrc));
            WindowPosNativeTo32(P32(To->lppos), &Buffer.Nc.Pos);
        }
        break;
    }
    if (a[4])
    {
        if (a[5] == FNID_SENDMESSAGEFF || a[5] == FNID_SENDMESSAGEWTOOPTION)
            ((ULONG *)P(4))[2] = Timeout.Result;
        else if (a[5] == FNID_BROADCASTSYSTEMMESSAGE)
        {
            BROADCASTPARM32 *To = P(4);
            To->hDesk = HandleToUlong(Broadcast.hDesk); To->hWnd = HandleToUlong(Broadcast.hWnd);
        }
        else if (a[5] != FNID_SENDMESSAGECALLBACK) *(ULONG *)P(4) = Result;
    }
    return Ret;
}

/* The result the caller reads when the call does not complete (an early refusal here or in win32k) is 0, not what its
 * variable held before: it is written first for the calls that return one, and written again when the call completes. */
static ULONG_PTR MessageCall(ULONG *a)
{
    switch (a[5])
    {
    case FNID_SENDMESSAGEFF: case FNID_SENDMESSAGEWTOOPTION: case FNID_SENDMESSAGECALLBACK:
    case FNID_BROADCASTSYSTEMMESSAGE:
        break;
    default:
        if (a[4])
        {
            _SEH2_TRY
            {
                *(ULONG *)P(4) = 0;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
            }
            _SEH2_END;
        }
    }
    return MessageCallNative(a);
}

ULONG_PTR Wow64WinUserService(ULONG Number, ULONG *a)
{
    switch (Number)
    {
    case W64_NtGdiOpenDCW:
    {
        UNICODE_STRING Device, Log; PVOID Driver = NULL; HDC Dc;
        if (a[0]) String32(&Device,P(0));
        if (a[2]) String32(&Log,P(2));
        if (a[6]) ProbeOutput(a[6],sizeof(ULONG));
        Dc = NtGdiOpenDCW(a[0] ? &Device : NULL,P(1),a[2] ? &Log : NULL,a[3],a[4],H(5),a[6] ? &Driver : NULL);
        if (Dc && a[6]) *(ULONG *)P(6) = PtrToUlong(Driver);
        return (ULONG_PTR)Dc;
    }
    case W64_NtUserFindExistingCursorIcon:
    {
        UNICODE_STRING Module, Resource;
        if (a[0]) String32(&Module,P(0));
        if (a[1]) String32(&Resource,P(1));
        return (ULONG_PTR)NtUserFindExistingCursorIcon(a[0] ? &Module : NULL,a[1] ? &Resource : NULL,P(2));
    }
    case W64_NtUserDefSetText:
    { LARGE_STRING Text; return NtUserDefSetText(H(0),LargeString32(&Text,a[1])); }
    case W64_NtUserQueryWindow: return NtUserQueryWindow(H(0),a[1]);
    case W64_NtUserSetClipboardData:
    {
        SETCLIPBDATA Data = *(PSETCLIPBDATA)P(2);
        /* Converted global data uses a USER TYPE_CLIPDATA handle. Bitmap,
         * palette and opaque data retain unsigned GDI/address transport. */
        return (ULONG_PTR)NtUserSetClipboardData(a[0],Data.fGlobalHandle ? H(1) : G(1),&Data);
    }
    case W64_NtUserProcessConnect:
    {
        USERCONNECT Connect;
        NTSTATUS Status;
        if (!a[1] || a[2] != sizeof(Connect)) return STATUS_UNSUCCESSFUL;
        if (a[1] & (sizeof(ULONG) - 1)) RtlRaiseStatus(STATUS_DATATYPE_MISALIGNMENT);
        ProbeOutput(a[1], sizeof(Connect));
        /* Wide guest fields retain their native layout, but i386 callers
         * only promise four-byte alignment, including on a replaced stack. */
        RtlCopyMemory(&Connect, P(1), sizeof(Connect));
        Status = NtUserProcessConnect(H(0), &Connect, sizeof(Connect));
        if (NT_SUCCESS(Status)) RtlCopyMemory(P(1), &Connect, sizeof(Connect));
        return Status;
    }
    case W64_NtUserInitializeClientPfnArrays: return NtUserInitializeClientPfnArrays(P(0), P(1), P(2), P(3));
    case W64_NtUserRegisterClassExWOW:
    {
        WNDCLASSEXW Class;
        UNICODE_STRING Name, Version, MenuString;
        CLSMENUNAME Menu;
        const ULONG *Menu32 = P(3);
        if (((CLASS32 *)P(0))->cbSize != sizeof(CLASS32)) { RtlSetLastWin32Error(ERROR_INVALID_PARAMETER); return 0; }
        Class32ToNative(&Class, P(0)); String32(&Name, P(1)); String32(&Version, P(2));
        if (Menu32)
        {
            Menu.pszClientAnsiMenuName = P32(Menu32[0]); Menu.pwszClientUnicodeMenuName = P32(Menu32[1]);
            Menu.pusMenuName = NULL;
            if (Menu32[2]) { String32(&MenuString, P32(Menu32[2])); Menu.pusMenuName = &MenuString; }
        }
        return NtUserRegisterClassExWOW(&Class, &Name, &Version, Menu32 ? &Menu : NULL, a[4], a[5], P(6));
    }
    case W64_NtUserUnregisterClass:
    {
        UNICODE_STRING Name; CLSMENUNAME Menu = {0}; BOOL Ret;
        String32(&Name,P(0));
        Ret = NtUserUnregisterClass(&Name,P(1),a[2] ? &Menu : NULL);
        if (Ret && a[2])
        {
            ULONG *To=P(2);
            To[0]=PtrToUlong(Menu.pszClientAnsiMenuName);
            To[1]=PtrToUlong(Menu.pwszClientUnicodeMenuName);
            To[2]=PtrToUlong(Menu.pusMenuName);
        }
        return Ret;
    }
    case W64_NtUserGetClassInfo:
    {
        WNDCLASSEXW Class = {0}; UNICODE_STRING Name; LPWSTR Menu = NULL; BOOL Ret;
        ULONG GuestSize;
        ProbeOutput(a[2],sizeof(CLASS32));
        if (a[3]) ProbeOutput(a[3],sizeof(ULONG));
        String32(&Name, P(1)); Class32ToNative(&Class, P(2));
        GuestSize = ((CLASS32 *)P(2))->cbSize;
        Ret = NtUserGetClassInfo(P(0), &Name, &Class, a[3] ? &Menu : NULL, a[4]);
        if (Ret)
        {
            ClassNativeTo32(P(2), &Class);
            ((CLASS32 *)P(2))->cbSize = GuestSize;
            if (a[3]) *(ULONG *)P(3) = PtrToUlong(Menu);
        }
        return Ret;
    }
    case W64_NtUserCreateWindowEx:
    {
        LARGE_STRING Class, Version, Title;
        PLARGE_STRING pc = LargeString32(&Class,a[1]), pv = LargeString32(&Version,a[2]), pt = LargeString32(&Title,a[3]);
        return (ULONG_PTR)NtUserCreateWindowEx(a[0],pc,pv,pt,a[4],a[5],a[6],a[7],a[8],H(9),H(10),P(11),P(12),a[13],P(14));
    }
    case W64_NtUserGetMessage: case W64_NtUserPeekMessage:
    {
        MSG Msg = {0}; BOOL Ret;
        ProbeOutput(a[0],sizeof(MSG32));
        Ret = Number == W64_NtUserGetMessage ? NtUserGetMessage(&Msg,H(1),a[2],a[3]) : NtUserPeekMessage(&Msg,H(1),a[2],a[3],a[4]);
        if (Number == W64_NtUserGetMessage ? Ret != -1 : Ret) MsgNativeTo32(P(0), &Msg);
        return Ret;
    }
    case W64_NtUserDispatchMessage: case W64_NtUserTranslateMessage:
    {
        MSG Msg; Msg32ToNative(&Msg,P(0));
        return Number == W64_NtUserDispatchMessage ? NtUserDispatchMessage(&Msg) : NtUserTranslateMessage(&Msg,a[1]);
    }
    case W64_NtUserBeginPaint:
    {
        PAINTSTRUCT Paint = {0}; HDC Dc;
        ProbeOutput(a[1],sizeof(PAINT32));
        Dc = NtUserBeginPaint(H(0), &Paint);
        if (Dc) PaintNativeTo32(P(1), &Paint);
        return (ULONG_PTR)Dc;
    }
    case W64_NtUserEndPaint:
    {
        PAINTSTRUCT Paint; Paint32ToNative(&Paint,P(1)); return NtUserEndPaint(H(0), &Paint);
    }
    case W64_NtUserMessageCall: return MessageCall(a);
    case W64_NtUserCallNoParam: return NtUserCallNoParam(a[0]);
    case W64_NtUserCallHwnd: return NtUserCallHwnd(H(0),a[1]);
    case W64_NtUserCallHwndLock: return NtUserCallHwndLock(H(0),a[1]);
    case W64_NtUserCallHwndOpt: return (ULONG_PTR)NtUserCallHwndOpt(H(0),a[1]);
    case W64_NtUserGetThreadState: return NtUserGetThreadState(a[0]);
    case W64_NtUserCallOneParam:
    {
        ULONG_PTR Param = a[0];
        if (a[1] == ONEPARAM_ROUTINE_GETDESKTOPMAPPING)
        {
            PCLIENTINFO ci = (PCLIENTINFO)NtCurrentTeb()->Win32ClientInfo;
            if (!ci->pDeskInfo) return 0;
            Param |= (ULONG_PTR)ci->pDeskInfo->pvDesktopBase & ~((ULONG_PTR)MAXULONG);
        }
        else if (a[1] == ONEPARAM_ROUTINE_REPLYMESSAGE || a[1] == ONEPARAM_ROUTINE_SETMESSAGEEXTRAINFO)
            Param = S(0);
        return NtUserCallOneParam(Param,a[1]);
    }
    case W64_NtUserCallTwoParam:
    {
        ULONG_PTR p1 = a[0], p2 = a[1];
        switch (a[2])
        {
        case TWOPARAM_ROUTINE_ENABLEWINDOW: case TWOPARAM_ROUTINE_REDRAWTITLE:
        case TWOPARAM_ROUTINE_SHOWOWNEDPOPUPS: case TWOPARAM_ROUTINE_SWITCHTOTHISWINDOW:
        case TWOPARAM_ROUTINE_SETMENUBARHEIGHT: case TWOPARAM_ROUTINE_ROS_UPDATEUISTATE: p1 = S(0); break;
        case TWOPARAM_ROUTINE_SETGUITHRDHANDLE: p2 = S(1); break;
        }
        return NtUserCallTwoParam(p1,p2,a[2]);
    }
    case W64_NtUserCallHwndParam: return NtUserCallHwndParam(H(0),a[1],a[2]);
    case W64_NtUserCallHwndParamLock: return NtUserCallHwndParamLock(H(0),a[1],a[2]);
    case W64_NtUserGetObjectInformation: return NtUserGetObjectInformation(H(0),a[1],P(2),a[3],P(4));
    case W64_NtUserSetWindowLong:
        switch ((LONG)a[1])
        {
        case GWL_WNDPROC: case GWL_HINSTANCE: return NtUserSetWindowLongPtr(H(0),a[1],a[2],a[3]);
        case GWL_HWNDPARENT: return NtUserSetWindowLongPtr(H(0),a[1],S(2),a[3]);
        default: return NtUserSetWindowLong(H(0),a[1],a[2],a[3]);
        }
    case W64_NtUserSetClassLong:
        if ((LONG)a[1] >= 0) return NtUserSetClassLong(H(0),a[1],a[2],a[3]);
        if ((LONG)a[1] == GCL_MENUNAME || (LONG)a[1] == GCW_ATOM)
        {
            UNICODE_STRING Name;
            if (!a[2]) return NtUserSetClassLongPtr(H(0),a[1],0,a[3]);
            String32(&Name,P(2));
            return NtUserSetClassLongPtr(H(0),a[1],(ULONG_PTR)&Name,a[3]);
        }
        return NtUserSetClassLongPtr(H(0),a[1],
               ((LONG)a[1] == GCL_HICON || (LONG)a[1] == GCL_HICONSM || (LONG)a[1] == GCL_HCURSOR) ? S(2) : a[2],a[3]);
    case W64_NtUserMonitorFromPoint:
    { POINT Pt = {a[0],a[1]}; return (ULONG_PTR)NtUserMonitorFromPoint(Pt,a[2]); }
    case W64_NtUserDragDetect:
    { POINT Pt = {a[1],a[2]}; return NtUserDragDetect(H(0),Pt); }
    case W64_NtUserWindowFromPoint: return (ULONG_PTR)NtUserWindowFromPoint(a[0],a[1]);
    default:
        return Wow64WinExtraService(Number, a);
    }
}
