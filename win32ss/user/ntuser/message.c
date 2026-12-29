/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Messages
 * PROGRAMER:        Casper S. Hornstrup (chorns@users.sourceforge.net)
 */

#include <win32k.h>

#include <dde.h>

DBG_DEFAULT_CHANNEL(UserMsg);

#define PM_BADMSGFLAGS ~(PM_QS_SENDMESSAGE|PM_QS_PAINT|PM_QS_POSTMESSAGE|PM_QS_INPUT| \
                          (QS_TOUCH_POINTER << 16)|PM_NOYIELD|PM_REMOVE)

#include "xprocmsg.h"

/* 0: let the call go on. Otherwise the call is over: with the last error set, or (XPROC_SILENT) with none, and
   the result to return in *pRet (may be NULL when the caller returns 0 anyway). hWnd belongs to another process and the message is one Windows refuses to carry.
   User-initiated calls only. Not inlined: the send path recurses (nested sends), its frame should not grow. */
static DECLSPEC_NOINLINE DWORD FASTCALL
IntRefuseXprocMessage(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam, UINT Kind, PBOOL pRet)
{
    PWND Window;
    DWORD Error;

    if (pRet)
        *pRet = FALSE;
    if (hWnd == HWND_BROADCAST || hWnd == HWND_TOPMOST)
    {
        /* a broadcast reaches windows of other processes */
        if (IntXprocAddressRefused(NULL, Msg, lParam))
        {
            EngSetLastError(ERROR_ACCESS_DENIED);
            return ERROR_ACCESS_DENIED;
        }
        return 0;
    }
    if (!hWnd)
        return 0;
    Window = UserGetWindowObject(hWnd);
    if (!Window)
        return 0;
    Error = IntXprocMsgRefusal(Window->head.pti, Msg, wParam, lParam, Kind, pRet);
    if (!Error)
        return 0;
    TRACE("Refused message 0x%x (kind %u) to window %p of another process: error 0x%lx\n", Msg, Kind, hWnd, Error);
    if (Error != XPROC_SILENT)
        EngSetLastError(Error);
    return Error;
}

/* FUNCTIONS *****************************************************************/

NTSTATUS FASTCALL
IntInitMessageImpl(VOID)
{
    return STATUS_SUCCESS;
}

NTSTATUS FASTCALL
IntCleanupMessageImpl(VOID)
{
    return STATUS_SUCCESS;
}

/* From wine: */
/* flag for messages that contain pointers */
/* 32 messages per entry, messages 0..31 map to bits 0..31 */

#define SET(msg) (1 << ((msg) & 31))

/* Not in our headers */
#define MSG_WM_DPICHANGED       0x02E0
#define MSG_WM_GETDPISCALEDSIZE 0x02E4
/* TITLEBARINFOEX: cbSize, rcTitleBar, rgstate[6], rgrect[6] (the same on 32-bit and 64-bit) */
#define MSG_TITLEBARINFOEX_SIZE (sizeof(DWORD) + sizeof(RECT) + 6 * sizeof(DWORD) + 6 * sizeof(RECT))

static const unsigned int message_pointer_flags[] =
{
    /* 0x00 - 0x1f */
    SET(WM_CREATE) | SET(WM_SETTEXT) | SET(WM_GETTEXT) |
    SET(WM_WININICHANGE) | SET(WM_DEVMODECHANGE),
    /* 0x20 - 0x3f */
    SET(WM_GETMINMAXINFO) | SET(WM_DRAWITEM) | SET(WM_MEASUREITEM) | SET(WM_DELETEITEM) |
    SET(WM_COMPAREITEM),
    /* 0x40 - 0x5f */
    SET(WM_WINDOWPOSCHANGING) | SET(WM_WINDOWPOSCHANGED) | SET(WM_COPYDATA) | SET(WM_COPYGLOBALDATA) | SET(WM_HELP),
    /* 0x60 - 0x7f */
    SET(WM_STYLECHANGING) | SET(WM_STYLECHANGED),
    /* 0x80 - 0x9f */
    SET(WM_NCCREATE) | SET(WM_NCCALCSIZE) | SET(WM_GETDLGCODE),
    /* 0xa0 - 0xbf */
    SET(EM_GETSEL) | SET(EM_GETRECT) | SET(EM_SETRECT) | SET(EM_SETRECTNP),
    /* 0xc0 - 0xdf */
    SET(EM_REPLACESEL) | SET(EM_GETLINE) | SET(EM_SETTABSTOPS),
    /* 0xe0 - 0xff */
    SET(SBM_GETRANGE) | SET(SBM_SETSCROLLINFO) | SET(SBM_GETSCROLLINFO) | SET(SBM_GETSCROLLBARINFO),
    /* 0x100 - 0x11f */
    0,
    /* 0x120 - 0x13f */
    SET(WM_MENUGETOBJECT),
    /* 0x140 - 0x15f */
    SET(CB_GETEDITSEL) | SET(CB_ADDSTRING) | SET(CB_DIR) | SET(CB_GETLBTEXT) |
    SET(CB_INSERTSTRING) | SET(CB_FINDSTRING) | SET(CB_SELECTSTRING) |
    SET(CB_GETDROPPEDCONTROLRECT) | SET(CB_FINDSTRINGEXACT),
    /* 0x160 - 0x17f */
    SET(CB_GETCOMBOBOXINFO),
    /* 0x180 - 0x19f */
    SET(LB_ADDSTRING) | SET(LB_INSERTSTRING) | SET(LB_GETTEXT) | SET(LB_SELECTSTRING) |
    SET(LB_DIR) | SET(LB_FINDSTRING) |
    SET(LB_GETSELITEMS) | SET(LB_SETTABSTOPS) | SET(LB_ADDFILE) | SET(LB_GETITEMRECT),
    /* 0x1a0 - 0x1bf */
    SET(LB_FINDSTRINGEXACT),
    /* 0x1c0 - 0x1df */
    0,
    /* 0x1e0 - 0x1ff */
    0,
    /* 0x200 - 0x21f */
    SET(WM_NEXTMENU) | SET(WM_SIZING) | SET(WM_MOVING) | SET(WM_DEVICECHANGE),
    /* 0x220 - 0x23f */
    SET(WM_MDICREATE) | SET(WM_MDIGETACTIVE) | SET(WM_DROPOBJECT) |
    SET(WM_QUERYDROPOBJECT) | SET(WM_DRAGLOOP) | SET(WM_DRAGSELECT) | SET(WM_DRAGMOVE),
    /* 0x240 - 0x25f */
    0,
    /* 0x260 - 0x27f */
    0,
    /* 0x280 - 0x29f */
    /* Windows refuses a post of WM_IME_REQUEST also within the process (ERROR_MESSAGE_SYNC_ONLY, measured) */
    SET(WM_IME_REQUEST),
    /* 0x2a0 - 0x2bf */
    0,
    /* 0x2c0 - 0x2df */
    0,
    /* 0x2e0 - 0x2ff */
    SET(MSG_WM_DPICHANGED) | SET(MSG_WM_GETDPISCALEDSIZE),
    /* 0x300 - 0x31f */
    SET(WM_ASKCBFORMATNAME),
    /* 0x320 - 0x33f */
    SET(WM_GETTITLEBARINFOEX)
};

#ifndef SMTO_ERRORONEXIT
#define SMTO_ERRORONEXIT 0x20
#endif

/* check whether a given message type includes pointers */
static inline int is_pointer_message( UINT message, WPARAM wparam )
{
    if (message >= 8*sizeof(message_pointer_flags)) return FALSE;
    if (message == WM_DEVICECHANGE && !(wparam & 0x8000)) return FALSE;
    return (message_pointer_flags[message / 32] & SET(message)) != 0;
}
#undef SET

#ifndef PBT_POWERSETTINGCHANGE
#define PBT_POWERSETTINGCHANGE 0x8013
#endif

/* The record of WM_POWERBROADCAST with PBT_POWERSETTINGCHANGE: the setting, the length of its data, the data. One
   layout for 32-bit and 64-bit programs. */
typedef struct _MSG_POWER_SETTING_HDR
{
    GUID PowerSetting;
    ULONG DataLength;
} MSG_POWER_SETTING_HDR;

/* The copy of the record that an asynchronous send (SendNotifyMessage, SendMessageCallback to a window of another
   thread) queues for the receiver lives until the receiver dispatches it, so the sender decides how much memory a
   receiver holds. It is bounded here: a record with more than MSG_POWER_ASYNC_MAX_DATA bytes of data is not sent
   asynchronously, and a receiver thread holds at most MSG_POWER_ASYNC_MAX_PENDING such copies at a time; both fail
   with ERROR_NOT_ENOUGH_QUOTA (the error of a full message queue). The cap is not Windows' limit (not measured: a
   4 MiB record and fifty 1 MiB ones were queued without a failure); real setting data is a few bytes. The copy is
   paged pool: it is only touched at PASSIVE_LEVEL / APC_LEVEL with the USER lock held (made in PackParam, read by
   co_IntCallWindowProc and the hook sizers, freed by UnpackParam and the queue code of msgqueue.c, all under the
   lock). The process quota is not used: the default process quota block is unlimited and a block of a page or more is
   never charged. */
#define MSG_POWER_ASYNC_MAX_DATA    4096
#define MSG_POWER_ASYNC_MAX_PENDING 64

/* WM_POWERBROADCAST with PBT_POWERSETTINGCHANGE: the one power event whose lParam points to a record. Windows
   (measured, Windows 10) delivers it by SendMessage, SendNotifyMessage and SendMessageCallback as a copy of the
   record (it refuses a PostMessage of it with ERROR_INVALID_MESSAGE, which ours does not yet: user32's
   RegisterPowerSettingNotification posts the first value). The copy is made in IntCaptureUserMsgLParam before the
   message goes anywhere (a send, a notify, a callback, a broadcast). A post queues the caller's lParam as a number
   and nothing in win32k reads it (a broadcast post is dropped). */
static inline int IntIsPowerSettingMessage( UINT message, WPARAM wparam )
{
    return message == WM_POWERBROADCAST && wparam == PBT_POWERSETTINGCHANGE;
}

#define MMS_SIZE_WPARAM      -1
#define MMS_SIZE_WPARAMWCHAR -2
#define MMS_SIZE_LPARAMSZ    -3
#define MMS_SIZE_SPECIAL     -4
#define MMS_FLAG_READ        0x01
#define MMS_FLAG_WRITE       0x02
#define MMS_FLAG_READWRITE   (MMS_FLAG_READ | MMS_FLAG_WRITE)
/* The largest lParam buffer of a message that is copied (and handed to a window procedure): a size from wParam or
   from inside the record above it is refused, never cut down, so that the receiver never gets a count larger than
   its copy */
#define MMS_MAX_COPY         0x10000000
typedef struct tagMSGMEMORY
{
    UINT Message;
    UINT Size;
    INT Flags;
}
MSGMEMORY, *PMSGMEMORY;

static MSGMEMORY g_MsgMemory[] =
{
    { WM_CREATE, MMS_SIZE_SPECIAL, MMS_FLAG_READWRITE },
    { WM_GETMINMAXINFO, sizeof(MINMAXINFO), MMS_FLAG_READWRITE },
    /* READ as well as WRITE: the window procedure writes the text, the rest of the buffer stays as it was (Windows) */
    { WM_GETTEXT, MMS_SIZE_WPARAMWCHAR, MMS_FLAG_READWRITE },
    { WM_NCCALCSIZE, MMS_SIZE_SPECIAL, MMS_FLAG_READWRITE },
    { WM_NCCREATE, MMS_SIZE_SPECIAL, MMS_FLAG_READWRITE },
    { WM_SETTEXT, MMS_SIZE_LPARAMSZ, MMS_FLAG_READ },
    { WM_STYLECHANGED, sizeof(STYLESTRUCT), MMS_FLAG_READ },
    { WM_STYLECHANGING, sizeof(STYLESTRUCT), MMS_FLAG_READWRITE },
    { WM_SETTINGCHANGE, MMS_SIZE_LPARAMSZ, MMS_FLAG_READ },
    { WM_COPYDATA, MMS_SIZE_SPECIAL, MMS_FLAG_READ },
    { WM_COPYGLOBALDATA, MMS_SIZE_WPARAM, MMS_FLAG_READ },
    { WM_WINDOWPOSCHANGED, sizeof(WINDOWPOS), MMS_FLAG_READWRITE },
    { WM_WINDOWPOSCHANGING, sizeof(WINDOWPOS), MMS_FLAG_READWRITE },
    { WM_SIZING, sizeof(RECT), MMS_FLAG_READWRITE },
    { WM_MOVING, sizeof(RECT), MMS_FLAG_READWRITE },
    { WM_MEASUREITEM, sizeof(MEASUREITEMSTRUCT), MMS_FLAG_READWRITE },
    { WM_DRAWITEM, sizeof(DRAWITEMSTRUCT), MMS_FLAG_READWRITE },
    { WM_HELP, sizeof(HELPINFO), MMS_FLAG_READWRITE },
    { WM_NEXTMENU, sizeof(MDINEXTMENU), MMS_FLAG_READWRITE },
    { WM_DEVICECHANGE, MMS_SIZE_SPECIAL, MMS_FLAG_READ },
    /* only with PBT_POWERSETTINGCHANGE; the other events carry a value in lParam */
    { WM_POWERBROADCAST, MMS_SIZE_SPECIAL, MMS_FLAG_READ },
};

static PMSGMEMORY FASTCALL
FindMsgMemory(UINT Msg)
{
    PMSGMEMORY MsgMemoryEntry;

    /* See if this message type is present in the table */
    for (MsgMemoryEntry = g_MsgMemory;
    MsgMemoryEntry < g_MsgMemory + sizeof(g_MsgMemory) / sizeof(MSGMEMORY);
    MsgMemoryEntry++)
    {
        if (Msg == MsgMemoryEntry->Message)
        {
            return MsgMemoryEntry;
        }
    }

    return NULL;
}

/* TRUE when lParam of the message is a pointer to a buffer of the sender (kernel or user memory that dies with
   the sender): such a message must not be queued on for a receiver after its sender is gone */
BOOL FASTCALL
IntMsgLParamIsBufferPointer(UINT Msg, WPARAM wParam)
{
    /* the other power events carry a number */
    if (Msg == WM_POWERBROADCAST)
        return IntIsPowerSettingMessage(Msg, wParam);
    return FindMsgMemory(Msg) != NULL;
}

/* The size of the lParam buffer of a message, 0 when there is none or when it would be larger than MMS_MAX_COPY
   (every size is worked out without overflow). lParam is a kernel buffer here; a buffer of user mode is sized by
   IntCaptureUserMsgLParam. */
static UINT FASTCALL
MsgMemorySize(PMSGMEMORY MsgMemoryEntry, WPARAM wParam, LPARAM lParam)
{
    CREATESTRUCTW *Cs;
    PLARGE_STRING WindowName;
    PUNICODE_STRING ClassName;
    SIZE_T Size = 0;

    _SEH2_TRY
    {
        if (MMS_SIZE_WPARAM == MsgMemoryEntry->Size)
        {
            Size = (wParam <= MMS_MAX_COPY) ? (SIZE_T)wParam : 0;
        }
        else if (MMS_SIZE_WPARAMWCHAR == MsgMemoryEntry->Size)
        {
            Size = (wParam <= MMS_MAX_COPY / sizeof(WCHAR)) ? (SIZE_T)wParam * sizeof(WCHAR) : 0;
        }
        else if (MMS_SIZE_LPARAMSZ == MsgMemoryEntry->Size)
        {
            // WM_SETTEXT and WM_SETTINGCHANGE can be null!
            if (!lParam)
            {
               TRACE("lParam is NULL!\n");
               Size = 0;
            }
            else
            {
               Size = wcsnlen((PWSTR)lParam, MMS_MAX_COPY / sizeof(WCHAR));
               Size = (Size < MMS_MAX_COPY / sizeof(WCHAR)) ? (Size + 1) * sizeof(WCHAR) : 0;
            }
        }
        else if (MMS_SIZE_SPECIAL == MsgMemoryEntry->Size)
        {
            switch(MsgMemoryEntry->Message)
            {
            case WM_CREATE:
            case WM_NCCREATE:
                Cs = (CREATESTRUCTW *) lParam;
                WindowName = (PLARGE_STRING) Cs->lpszName;
                ClassName = (PUNICODE_STRING) Cs->lpszClass;
                if (WindowName->Length > MMS_MAX_COPY || ClassName->Length > MMS_MAX_COPY)
                    break;
                Size = sizeof(CREATESTRUCTW) + WindowName->Length + sizeof(WCHAR);
                if (IS_ATOM(ClassName->Buffer))
                {
                    Size += sizeof(WCHAR) + sizeof(ATOM);
                }
                else
                {
                    Size += sizeof(WCHAR) + ClassName->Length + sizeof(WCHAR);
                }
                break;

            case WM_NCCALCSIZE:
                Size = wParam ? sizeof(NCCALCSIZE_PARAMS) + sizeof(WINDOWPOS) : sizeof(RECT);
                break;

            case WM_COPYDATA:
                {
                COPYDATASTRUCT *cds = (COPYDATASTRUCT *)lParam;
                if (cds->cbData <= MMS_MAX_COPY - sizeof(COPYDATASTRUCT))
                    Size = sizeof(COPYDATASTRUCT) + cds->cbData;
                }
                break;

            case WM_DEVICECHANGE:
                {
                    if ( lParam && (wParam & 0x8000) )
                    {
                        DEV_BROADCAST_HDR *header = (DEV_BROADCAST_HDR *)lParam;
                        if (header->dbch_size >= sizeof(DEV_BROADCAST_HDR) && header->dbch_size <= MMS_MAX_COPY)
                            Size = header->dbch_size;
                    }
                }
                break;

            case WM_POWERBROADCAST:
                {
                    if (lParam && wParam == PBT_POWERSETTINGCHANGE)
                    {
                        MSG_POWER_SETTING_HDR *header = (MSG_POWER_SETTING_HDR *)lParam;
                        ULONG DataLength = header->DataLength;
                        if (DataLength <= MMS_MAX_COPY - sizeof(MSG_POWER_SETTING_HDR))
                            Size = sizeof(MSG_POWER_SETTING_HDR) + DataLength;
                    }
                }
                break;

            default:
                ASSERT(FALSE);
                Size = 0;
                break;
            }
        }
        else
        {
            Size = MsgMemoryEntry->Size;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ERR("Exception caught in MsgMemorySize()! Status: 0x%x\n", _SEH2_GetExceptionCode());
        Size = 0;
    }
    _SEH2_END;
    return (UINT)Size;
}

UINT lParamMemorySize(UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PMSGMEMORY MsgMemoryEntry = FindMsgMemory(Msg);
    /* (a control message from another process: the hooks get the copy too) */
    if(MsgMemoryEntry == NULL) return (UINT)IntMsgMarshalSize(Msg, lParam, NULL);
    return MsgMemorySize(MsgMemoryEntry, wParam, lParam);
}

SIZE_T FASTCALL
IntMsgMarshalSize(UINT Msg, LPARAM lParam, PBOOL pWrite)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PUSER_MSG_MARSHAL Marshal = pti ? pti->pMsgMarshal : NULL;

    /* Only the buffer itself: a value a caller passes is never taken for it */
    if (!Marshal || !lParam || Marshal->Msg != Msg || Marshal->lParam != lParam)
        return 0;
    if (pWrite)
        *pWrite = Marshal->Write;
    return Marshal->Size;
}

static NTSTATUS
PackParam(LPARAM *lParamPacked, UINT Msg, WPARAM wParam, LPARAM lParam, BOOL NonPagedPoolNeeded)
{
    NCCALCSIZE_PARAMS *UnpackedNcCalcsize;
    NCCALCSIZE_PARAMS *PackedNcCalcsize;
    CREATESTRUCTW *UnpackedCs;
    CREATESTRUCTW *PackedCs;
    PLARGE_STRING WindowName;
    PUNICODE_STRING ClassName;
    POOL_TYPE PoolType;
    UINT Size;
    PCHAR CsData;

    *lParamPacked = lParam;

    if (NonPagedPoolNeeded)
        PoolType = NonPagedPool;
    else
        PoolType = PagedPool;

    if (WM_NCCALCSIZE == Msg && wParam)
    {

        UnpackedNcCalcsize = (NCCALCSIZE_PARAMS *) lParam;
        PackedNcCalcsize = ExAllocatePoolWithTag(PoolType,
        sizeof(NCCALCSIZE_PARAMS) + sizeof(WINDOWPOS),
        TAG_MSG);

        if (NULL == PackedNcCalcsize)
        {
            ERR("Not enough memory to pack lParam\n");
            return STATUS_NO_MEMORY;
        }
        /* SECURITY: lParam may be a raw user pointer on the same-thread send
           path; guard every dereference and free the block on a bad pointer. */
        _SEH2_TRY
        {
            RtlCopyMemory(PackedNcCalcsize, UnpackedNcCalcsize, sizeof(NCCALCSIZE_PARAMS));
            PackedNcCalcsize->lppos = (PWINDOWPOS) (PackedNcCalcsize + 1);
            RtlCopyMemory(PackedNcCalcsize->lppos, UnpackedNcCalcsize->lppos, sizeof(WINDOWPOS));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ERR("PackParam: bad lParam for WM_NCCALCSIZE\n");
            ExFreePoolWithTag(PackedNcCalcsize, TAG_MSG);
            _SEH2_YIELD(return STATUS_ACCESS_VIOLATION);
        }
        _SEH2_END;
        *lParamPacked = (LPARAM) PackedNcCalcsize;
    }
    else if (IntIsPowerSettingMessage(Msg, wParam) && lParam)
    {
        /* the record of the kernel copy (NtUserMessageCall made it): the message keeps its own copy, which goes with
           it to the receiver (an async notify or callback outlives the call) or is freed by UnpackParam */
        MSG_POWER_SETTING_HDR *Hdr = (MSG_POWER_SETTING_HDR *)lParam;
        SIZE_T RecSize;
        PVOID Rec;

        if (Hdr->DataLength > MMS_MAX_COPY - sizeof(MSG_POWER_SETTING_HDR))
            return STATUS_INVALID_BUFFER_SIZE;
        RecSize = sizeof(MSG_POWER_SETTING_HDR) + Hdr->DataLength;
        Rec = ExAllocatePoolWithTag(PagedPool, RecSize, TAG_MSG);
        if (!Rec)
            return STATUS_NO_MEMORY;
        RtlCopyMemory(Rec, Hdr, RecSize);
        *lParamPacked = (LPARAM)Rec;
    }
    else if (WM_CREATE == Msg || WM_NCCREATE == Msg)
    {
        UINT NameLength;
        UINT ClassLength = 0;
        PVOID NameBuffer;
        PVOID ClassBuffer = NULL;
        BOOL ClassIsAtom;

        UnpackedCs = (CREATESTRUCTW *) lParam;

        /* SECURITY: capture the attacker-controllable lengths and buffer
           pointers exactly once. The previous code read WindowName->Length /
           ClassName->Length a second time when copying (and MsgMemorySize read
           them yet again when sizing): a concurrent change to Length between
           the sizing read and the copy read sized the pool block from the old
           value and then copied from the new, larger one, overflowing PackedCs.
           Everything is captured under SEH because lParam can be a raw user
           pointer on the same-thread send path. */
        _SEH2_TRY
        {
            WindowName = (PLARGE_STRING) UnpackedCs->lpszName;
            ClassName = (PUNICODE_STRING) UnpackedCs->lpszClass;
            NameLength = WindowName->Length;
            NameBuffer = WindowName->Buffer;
            ClassBuffer = ClassName->Buffer;
            ClassIsAtom = IS_ATOM(ClassBuffer);
            if (!ClassIsAtom)
                ClassLength = ClassName->Length;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ERR("PackParam: bad CREATESTRUCT for WM_(NC)CREATE\n");
            _SEH2_YIELD(return STATUS_ACCESS_VIOLATION);
        }
        _SEH2_END;

        Size = sizeof(CREATESTRUCTW) + NameLength + sizeof(WCHAR);
        if (ClassIsAtom)
        {
            Size += sizeof(WCHAR) + sizeof(ATOM);
        }
        else
        {
            Size += sizeof(WCHAR) + ClassLength + sizeof(WCHAR);
        }
        PackedCs = ExAllocatePoolWithTag(PoolType, Size, TAG_MSG);
        if (NULL == PackedCs)
        {
            ERR("Not enough memory to pack lParam\n");
            return STATUS_NO_MEMORY;
        }
        /* Size and copy use the same captured NameLength / ClassLength, so the
           copy can never exceed the block that was just allocated. */
        _SEH2_TRY
        {
            RtlCopyMemory(PackedCs, UnpackedCs, sizeof(CREATESTRUCTW));
            CsData = (PCHAR) (PackedCs + 1);
            PackedCs->lpszName = (LPCWSTR) (CsData - (PCHAR) PackedCs);
            RtlCopyMemory(CsData, NameBuffer, NameLength);
            CsData += NameLength;
            *((WCHAR *) CsData) = L'\0';
            CsData += sizeof(WCHAR);
            PackedCs->lpszClass = (LPCWSTR) (CsData - (PCHAR) PackedCs);
            if (ClassIsAtom)
            {
                *((WCHAR *) CsData) = L'A';
                CsData += sizeof(WCHAR);
                *((ATOM *) CsData) = (ATOM)(DWORD_PTR) ClassBuffer;
                CsData += sizeof(ATOM);
            }
            else
            {
                NT_ASSERT(ClassBuffer != NULL);
                *((WCHAR *) CsData) = L'S';
                CsData += sizeof(WCHAR);
                RtlCopyMemory(CsData, ClassBuffer, ClassLength);
                CsData += ClassLength;
                *((WCHAR *) CsData) = L'\0';
                CsData += sizeof(WCHAR);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ERR("PackParam: bad CREATESTRUCT buffer for WM_(NC)CREATE\n");
            ExFreePoolWithTag(PackedCs, TAG_MSG);
            _SEH2_YIELD(return STATUS_ACCESS_VIOLATION);
        }
        _SEH2_END;
        ASSERT(CsData == (PCHAR) PackedCs + Size);
        *lParamPacked = (LPARAM) PackedCs;
    }
    else if (PoolType == NonPagedPool)
    {
        PMSGMEMORY MsgMemoryEntry;
        PVOID PackedData;
        SIZE_T size;

        /* a number in lParam (a power event other than the setting record): nothing to copy */
        if (!IntMsgLParamIsBufferPointer(Msg, wParam))
            return STATUS_SUCCESS;

        MsgMemoryEntry = FindMsgMemory(Msg);

        if (!MsgMemoryEntry)
        {
            /* Keep previous behavior */
            return STATUS_SUCCESS;
        }
        size = MsgMemorySize(MsgMemoryEntry, wParam, lParam);
        if (!size)
        {
           ERR("No size for lParamPacked\n");
           return STATUS_SUCCESS;
        }
        PackedData = ExAllocatePoolWithTag(NonPagedPool, size, TAG_MSG);
        if (PackedData == NULL)
        {
            ERR("Not enough memory to pack lParam\n");
            return STATUS_NO_MEMORY;
        }
        /* SECURITY: copy using the size captured above instead of calling
           MsgMemorySize() a second time - re-deriving the size from the user
           buffer is a TOCTOU that could size the copy past the pool block - and
           guard the copy from a bad user lParam with SEH. */
        _SEH2_TRY
        {
            RtlCopyMemory(PackedData, (PVOID)lParam, size);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ERR("PackParam: bad lParam buffer for message 0x%x\n", Msg);
            ExFreePoolWithTag(PackedData, TAG_MSG);
            _SEH2_YIELD(return STATUS_ACCESS_VIOLATION);
        }
        _SEH2_END;
        *lParamPacked = (LPARAM)PackedData;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
UnpackParam(LPARAM lParamPacked, UINT Msg, WPARAM wParam, LPARAM lParam, BOOL NonPagedPoolUsed)
{
    NCCALCSIZE_PARAMS *UnpackedParams;
    NCCALCSIZE_PARAMS *PackedParams;
    PWINDOWPOS UnpackedWindowPos;

    if (lParamPacked == lParam)
    {
        return STATUS_SUCCESS;
    }

    if (WM_NCCALCSIZE == Msg && wParam)
    {
        PackedParams = (NCCALCSIZE_PARAMS *) lParamPacked;
        UnpackedParams = (NCCALCSIZE_PARAMS *) lParam;
        UnpackedWindowPos = UnpackedParams->lppos;
        RtlCopyMemory(UnpackedParams, PackedParams, sizeof(NCCALCSIZE_PARAMS));
        UnpackedParams->lppos = UnpackedWindowPos;
        RtlCopyMemory(UnpackedWindowPos, PackedParams + 1, sizeof(WINDOWPOS));
        ExFreePool((PVOID) lParamPacked);

        return STATUS_SUCCESS;
    }
    else if (WM_CREATE == Msg || WM_NCCREATE == Msg || IntIsPowerSettingMessage(Msg, wParam))
    {
        ExFreePool((PVOID) lParamPacked);

        return STATUS_SUCCESS;
    }
    else if (NonPagedPoolUsed)
    {
        PMSGMEMORY MsgMemoryEntry;
        MsgMemoryEntry = FindMsgMemory(Msg);
        ASSERT(MsgMemoryEntry);

        if (MsgMemoryEntry->Flags == MMS_FLAG_READWRITE)
        {
            //RtlCopyMemory((PVOID)lParam, (PVOID)lParamPacked, MsgMemoryEntry->Size);
        }
        ExFreePool((PVOID) lParamPacked);
        return STATUS_SUCCESS;
    }

    ASSERT(FALSE);

    return STATUS_INVALID_PARAMETER;
}

#if DBG
INT
FASTCALL
IntDbgArmSentLParamCopyFailure(
    _In_reads_bytes_opt_(cjIn) PVOID pvIn,
    _In_ INT cjIn)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    LONG lAllowed;
    INT iRet;

    if (!pti || !pvIn || cjIn != sizeof(LONG))
        return -1;

    _SEH2_TRY
    {
        ProbeForRead(pvIn, sizeof(LONG), 1);
        lAllowed = *(LONG *)pvIn;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return -1);
    }
    _SEH2_END;

    /* Returns 2 when a failure was injected since the previous arming, else 1 */
    iRet = pti->bDbgMsgCopyFailFired ? 2 : 1;
    pti->bDbgMsgCopyFailFired = FALSE;
    pti->bDbgMsgCopyFailArmed = (lAllowed >= 0);
    pti->lDbgMsgCopyFailCountdown = lAllowed;
    return iRet;
}

static
BOOL
IntDbgFailSentLParamCopy(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (!pti || !pti->bDbgMsgCopyFailArmed)
        return FALSE;

    if (pti->lDbgMsgCopyFailCountdown > 0)
    {
        pti->lDbgMsgCopyFailCountdown--;
        return FALSE;
    }

    /* One failure per arming */
    pti->bDbgMsgCopyFailArmed = FALSE;
    pti->bDbgMsgCopyFailFired = TRUE;
    ERR("Injected sent message lParam copy failure\n");
    return TRUE;
}
#define INT_DBG_FAIL_SENT_LPARAM_COPY() IntDbgFailSentLParamCopy()
#else
#define INT_DBG_FAIL_SENT_LPARAM_COPY() FALSE
#endif

/* lParam of a message that another thread sends is a kernel buffer of the sender: its stack for a send from
   win32k code (WM_GETMINMAXINFO, WM_NCCALCSIZE, WM_WINDOWPOSCHANGING of a SetWindowPos), the copy of
   NtUserMessageCall otherwise. The sender can leave while the window procedure runs (its thread ends, or its
   timeout expires), and the write-back after the procedure must not go to that buffer then. The receiver
   works on a copy of its own (*pCopy, 0 when no copy is needed) and hands the result back only to a sender
   that still waits. FALSE: a copy is needed and could not be made (short of memory, or the sender's buffer
   cannot be read); the window procedure must not get the sender's buffer then. The receiver holds the copy
   across the window procedure and frees it after IntReturnSentMessageLParam (UserHoldPoolCo / UserFreePoolCo). */
BOOL FASTCALL
IntCopySentMessageLParam(UINT Msg, WPARAM wParam, LPARAM lParam, LPARAM *pCopy)
{
    PMSGMEMORY MsgMemoryEntry = FindMsgMemory(Msg);
    NCCALCSIZE_PARAMS *Params;
    PVOID Copy;
    UINT Size;

    *pCopy = 0;
    if (!lParam || (ULONG_PTR)lParam < (ULONG_PTR)MmSystemRangeStart ||
        !MsgMemoryEntry || !(MsgMemoryEntry->Flags & MMS_FLAG_WRITE) ||
        Msg == WM_CREATE || Msg == WM_NCCREATE)
    {
        return TRUE;
    }

    Size = MsgMemorySize(MsgMemoryEntry, wParam, lParam);
    if (!Size)
        return TRUE;

    Copy = INT_DBG_FAIL_SENT_LPARAM_COPY() ? NULL : ExAllocatePoolWithTag(PagedPool, Size, TAG_MSG);
    if (!Copy)
        return FALSE;

    _SEH2_TRY
    {
        if (Msg == WM_NCCALCSIZE && wParam)
        {
            Params = Copy;
            RtlCopyMemory(Params, (PVOID)lParam, sizeof(NCCALCSIZE_PARAMS));
            Params->lppos = (PWINDOWPOS)(Params + 1);
            RtlCopyMemory(Params->lppos, ((NCCALCSIZE_PARAMS *)lParam)->lppos, sizeof(WINDOWPOS));
        }
        else
        {
            RtlCopyMemory(Copy, (PVOID)lParam, Size);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ExFreePoolWithTag(Copy, TAG_MSG);
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    *pCopy = (LPARAM)Copy;
    return TRUE;
}

VOID FASTCALL
IntReturnSentMessageLParam(UINT Msg, WPARAM wParam, LPARAM lParam, LPARAM Copy, BOOL SenderWaits)
{
    PMSGMEMORY MsgMemoryEntry = FindMsgMemory(Msg);
    NCCALCSIZE_PARAMS *Params;
    PWINDOWPOS WindowPos;

    if (SenderWaits && MsgMemoryEntry)
    {
        _SEH2_TRY
        {
            if (Msg == WM_NCCALCSIZE && wParam)
            {
                Params = (NCCALCSIZE_PARAMS *)lParam;
                WindowPos = Params->lppos;
                RtlCopyMemory(Params, (PVOID)Copy, sizeof(NCCALCSIZE_PARAMS));
                Params->lppos = WindowPos;
                RtlCopyMemory(WindowPos, (NCCALCSIZE_PARAMS *)Copy + 1, sizeof(WINDOWPOS));
            }
            else
            {
                RtlCopyMemory((PVOID)lParam, (PVOID)Copy, MsgMemorySize(MsgMemoryEntry, wParam, Copy));
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ERR("Bad lParam of the sender, message 0x%x\n", Msg);
        }
        _SEH2_END;
    }
}

/* The lParam of a message of the table above that a caller in user mode passes to NtUserMessageCall, as a kernel
   copy: everything below the syscall (the send to this thread or to another one, a hook, a window procedure of
   win32k) works on the copy only, and the copy goes back to the caller after the call for a message whose buffer
   the window procedure fills */
typedef struct _USER_MSG_COPY
{
    PVOID Kernel;                   /* the copy, NULL when there is none */
    SIZE_T Size;                    /* its size */
    BOOL WriteBack;                 /* copied back to the caller after the call */
    PWINDOWPOS UserPos;             /* WM_NCCALCSIZE with wParam: the caller's WINDOWPOS */
    USER_HELD_POOL_ENTRY Held;      /* a copy in pool is held across the call (callbacks to user mode) */
    /* A small copy (WM_NCCALCSIZE, WM_WINDOWPOSCHANGING, WM_GETMINMAXINFO, which DefWindowProc of user32 passes
       to win32k all the time) stays on the stack of the call */
    ULONG_PTR Inline[16];
} USER_MSG_COPY, *PUSER_MSG_COPY;

/* For a hook (CallNextHookEx): the record as it is (a CREATESTRUCT keeps its pointers), never written back */
#define USER_MSG_COPY_HOOK 0x1

/* The size of a string of user mode with its terminating null; 0 when it has no null within MaxSize bytes (the
   terminating null included).
   Raises on an address that is not one of user mode or cannot be read. */
static SIZE_T
IntUserStringSizeMax(_In_ PCWSTR String, _In_ SIZE_T MaxSize)
{
    SIZE_T Length;

    /* The scan starts in user mode and stops at the end of it: no address of user mode is followed by one of
       the kernel without unmapped memory in between */
    ProbeForRead(String, sizeof(WCHAR), 1);
    if (MaxSize < sizeof(WCHAR))
        return 0;
    Length = wcsnlen(String, MaxSize / sizeof(WCHAR));
    if (Length >= MaxSize / sizeof(WCHAR))
        return 0;
    Length = (Length + 1) * sizeof(WCHAR);
    ProbeForRead(String, Length, 1);
    return Length;
}

/* The size of a string of user mode with its terminating null; 0 when it has no null within MMS_MAX_COPY bytes. */
static SIZE_T
IntUserStringSize(_In_ PCWSTR String)
{
    return IntUserStringSizeMax(String, MMS_MAX_COPY);
}

/* WM_CREATE / WM_NCCREATE from user mode carry a CREATESTRUCTW with plain strings; win32k's copy of the message
   has the window name as a LARGE_STRING and the class as a UNICODE_STRING (or an atom). The copy is one block:
   the record, the two string headers, the two strings. Nothing goes back to the caller. */
static NTSTATUS
IntCaptureUserCreateStruct(_In_ LPARAM lParam, _Out_ PUSER_MSG_COPY Copy)
{
    CREATESTRUCTW Cs;
    SIZE_T NameSize = 0, ClassSize = 0, Size;
    BOOL NameIsString, ClassIsAtom;
    PCHAR Block;
    PLARGE_STRING Name;
    PUNICODE_STRING Class;
    PWCHAR Text;
    NTSTATUS Status = STATUS_SUCCESS;

    _SEH2_TRY
    {
        ProbeForRead((PVOID)lParam, sizeof(CREATESTRUCTW), 1);
        RtlCopyMemory(&Cs, (PVOID)lParam, sizeof(Cs));
        NameIsString = Cs.lpszName && !IS_INTRESOURCE(Cs.lpszName);
        ClassIsAtom = IS_ATOM(Cs.lpszClass);
        if (NameIsString)
            NameSize = IntUserStringSize(Cs.lpszName);
        if (!ClassIsAtom)
            ClassSize = IntUserStringSize(Cs.lpszClass);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        return Status;
    /* (a name given by number has no string: the copy has an empty name) */
    if ((NameIsString && !NameSize) || (!ClassIsAtom && (!ClassSize || ClassSize > MAXUSHORT)))
        return STATUS_INVALID_BUFFER_SIZE;

    Size = sizeof(CREATESTRUCTW) + sizeof(LARGE_STRING) + sizeof(UNICODE_STRING) + NameSize + ClassSize;
    Block = ExAllocatePoolWithTag(PagedPool, Size, TAG_MSG);
    if (!Block)
        return STATUS_NO_MEMORY;
    Name = (PLARGE_STRING)(Block + sizeof(CREATESTRUCTW));
    Class = (PUNICODE_STRING)(Name + 1);
    Text = (PWCHAR)(Class + 1);

    Name->Length = NameSize ? (ULONG)(NameSize - sizeof(WCHAR)) : 0;
    Name->MaximumLength = (ULONG)NameSize;
    Name->bAnsi = FALSE;
    Name->Buffer = NameSize ? Text : NULL;
    if (ClassIsAtom)
    {
        Class->Length = Class->MaximumLength = 0;
        Class->Buffer = (PWSTR)Cs.lpszClass;
    }
    else
    {
        Class->Length = (USHORT)(ClassSize - sizeof(WCHAR));
        Class->MaximumLength = (USHORT)ClassSize;
        Class->Buffer = (PWCHAR)((PCHAR)Text + NameSize);
    }

    /* The strings are read again: the sizes found above bound the copies, and the nulls are put in here */
    _SEH2_TRY
    {
        if (NameSize)
            RtlCopyMemory(Name->Buffer, Cs.lpszName, NameSize - sizeof(WCHAR));
        if (ClassSize)
            RtlCopyMemory(Class->Buffer, Cs.lpszClass, ClassSize - sizeof(WCHAR));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Block, TAG_MSG);
        return Status;
    }
    if (NameSize)
        ((PWCHAR)Name->Buffer)[NameSize / sizeof(WCHAR) - 1] = UNICODE_NULL;
    if (ClassSize)
        Class->Buffer[ClassSize / sizeof(WCHAR) - 1] = UNICODE_NULL;

    Cs.lpszName = (LPCWSTR)Name;
    Cs.lpszClass = (LPCWSTR)Class;
    RtlCopyMemory(Block, &Cs, sizeof(Cs));

    Copy->Kernel = Block;
    Copy->Size = Size;
    UserHoldPoolCo(Block, TAG_MSG, &Copy->Held);
    return STATUS_SUCCESS;
}

/* *plParam: the lParam of user mode on entry, its kernel copy on return (0 for a buffer of size 0; unchanged for
   a message that has no buffer). A failure means that the buffer is not one of user mode, cannot be read (or
   written, when the window procedure fills it), or is larger than MMS_MAX_COPY: the message must not be sent. */
static NTSTATUS
IntCaptureUserMsgLParam(_In_ UINT Msg, _In_ WPARAM wParam, _Inout_ LPARAM *plParam, _In_ ULONG Flags,
                        _Out_ PUSER_MSG_COPY Copy)
{
    PMSGMEMORY Entry = FindMsgMemory(Msg);
    LPARAM lParam = *plParam;
    SIZE_T Size = 0;
    ULONG Count;
    DEV_BROADCAST_HDR DevHdr = { 0 };   /* WM_DEVICECHANGE: the header as read once from the caller */
    BOOL WriteBack;
    PVOID Kernel;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(Copy, sizeof(*Copy));
    if (!Entry || !lParam)
        return STATUS_SUCCESS;
    /* lParam of the other WM_DEVICECHANGE events is a number */
    if (Msg == WM_DEVICECHANGE && !(wParam & 0x8000))
        return STATUS_SUCCESS;
    /* lParam of the other power events is a number */
    if (Msg == WM_POWERBROADCAST && wParam != PBT_POWERSETTINGCHANGE)
        return STATUS_SUCCESS;
    if ((Msg == WM_CREATE || Msg == WM_NCCREATE) && !(Flags & USER_MSG_COPY_HOOK))
    {
        Status = IntCaptureUserCreateStruct(lParam, Copy);
        if (NT_SUCCESS(Status))
            *plParam = (LPARAM)Copy->Kernel;
        return Status;
    }
    WriteBack = (Entry->Flags & MMS_FLAG_WRITE) && !(Flags & USER_MSG_COPY_HOOK) &&
                Msg != WM_CREATE && Msg != WM_NCCREATE;

    _SEH2_TRY
    {
        switch ((INT)Entry->Size)
        {
        case MMS_SIZE_WPARAM:
            if (wParam > MMS_MAX_COPY)
                Status = STATUS_INVALID_BUFFER_SIZE;
            else
                Size = wParam;
            break;

        case MMS_SIZE_WPARAMWCHAR:
            if (wParam > MMS_MAX_COPY / sizeof(WCHAR))
                Status = STATUS_INVALID_BUFFER_SIZE;
            else
                Size = wParam * sizeof(WCHAR);
            break;

        case MMS_SIZE_LPARAMSZ:
            Size = IntUserStringSize((PCWSTR)lParam);
            if (!Size)
                Status = STATUS_INVALID_BUFFER_SIZE;
            break;

        case MMS_SIZE_SPECIAL:
            switch (Msg)
            {
            case WM_CREATE:
            case WM_NCCREATE:
                Size = sizeof(CREATESTRUCTW);
                break;

            case WM_NCCALCSIZE:
                if (wParam)
                {
                    ProbeForRead((PVOID)lParam, sizeof(NCCALCSIZE_PARAMS), 1);
                    Copy->UserPos = ((NCCALCSIZE_PARAMS *)lParam)->lppos;
                    ProbeForRead(Copy->UserPos, sizeof(WINDOWPOS), 1);
                    if (WriteBack)
                        ProbeForWrite(Copy->UserPos, sizeof(WINDOWPOS), 1);
                    Size = sizeof(NCCALCSIZE_PARAMS) + sizeof(WINDOWPOS);
                }
                else
                {
                    Size = sizeof(RECT);
                }
                break;

            case WM_COPYDATA:
                ProbeForRead((PVOID)lParam, sizeof(COPYDATASTRUCT), 1);
                Count = ((COPYDATASTRUCT *)lParam)->cbData;
                if (Count > MMS_MAX_COPY - sizeof(COPYDATASTRUCT))
                    Status = STATUS_INVALID_BUFFER_SIZE;
                else
                    Size = sizeof(COPYDATASTRUCT) + Count;
                break;

            case WM_DEVICECHANGE:
                /* Windows 10 (measured): a record shorter than its header fails with ERROR_INVALID_PARAMETER
                   (STATUS_INVALID_PARAMETER here, see the caller); a DEV_BROADCAST_HANDLE shorter than
                   sizeof(DEV_BROADCAST_HANDLE) is not sent, the last error stays (measured on 64-bit: 20 to 55
                   bytes are not sent, 56 is; a 32-bit sender of such a record is ended there instead) */
                {
                    /* read the caller's header once; every decision below uses this copy */
                    ProbeForRead((PVOID)lParam, sizeof(DEV_BROADCAST_HDR), 1);
                    DevHdr = *(DEV_BROADCAST_HDR *)lParam;
                    Count = DevHdr.dbch_size;
                    if (Count < sizeof(DEV_BROADCAST_HDR))
                        Status = STATUS_INVALID_PARAMETER;
                    else if (Count > MMS_MAX_COPY ||
                             (DevHdr.dbch_devicetype == DBT_DEVTYP_HANDLE &&
                              Count < sizeof(DEV_BROADCAST_HANDLE)))
                        Status = STATUS_INVALID_BUFFER_SIZE;
                    else
                        Size = Count;
                }
                break;

            case WM_POWERBROADCAST:
                {
                    MSG_POWER_SETTING_HDR PowerHdr;

                    /* the caller's header is read once; the record is the header and DataLength bytes */
                    ProbeForRead((PVOID)lParam, sizeof(MSG_POWER_SETTING_HDR), 1);
                    PowerHdr = *(MSG_POWER_SETTING_HDR *)lParam;
                    if (PowerHdr.DataLength > MMS_MAX_COPY - sizeof(MSG_POWER_SETTING_HDR))
                        Status = STATUS_INVALID_BUFFER_SIZE;
                    else
                        Size = sizeof(MSG_POWER_SETTING_HDR) + PowerHdr.DataLength;
                }
                break;

            default:
                ASSERT(FALSE);
                break;
            }
            break;

        default:
            Size = Entry->Size;
            break;
        }

        if (NT_SUCCESS(Status) && Size)
        {
            if (!Copy->UserPos)
            {
                ProbeForRead((PVOID)lParam, Size, 1);
                if (WriteBack)
                    ProbeForWrite((PVOID)lParam, Size, 1);
            }
            else if (WriteBack)
            {
                /* WM_NCCALCSIZE: only the rectangles go back to the caller's record, its lppos stays */
                ProbeForWrite((PVOID)lParam, RTL_FIELD_SIZE(NCCALCSIZE_PARAMS, rgrc), 1);
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Size)
    {
        *plParam = 0;
        return STATUS_SUCCESS;
    }

    Kernel = (Size <= sizeof(Copy->Inline)) ? Copy->Inline : ExAllocatePoolWithTag(PagedPool, Size, TAG_MSG);
    if (!Kernel)
        return STATUS_NO_MEMORY;

    _SEH2_TRY
    {
        if (Copy->UserPos)
        {
            NCCALCSIZE_PARAMS *Params = Kernel;

            RtlCopyMemory(Params, (PVOID)lParam, sizeof(NCCALCSIZE_PARAMS));
            RtlCopyMemory(Params + 1, Copy->UserPos, sizeof(WINDOWPOS));
            Params->lppos = (PWINDOWPOS)(Params + 1);
        }
        else
        {
            RtlCopyMemory(Kernel, (PVOID)lParam, Size);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
    {
        if (Kernel != Copy->Inline)
            ExFreePoolWithTag(Kernel, TAG_MSG);
        return Status;
    }

    /* The counts inside the copy are the ones it was sized with (the caller can change its record meanwhile) */
    if (Msg == WM_COPYDATA)
        ((COPYDATASTRUCT *)Kernel)->cbData = (DWORD)(Size - sizeof(COPYDATASTRUCT));
    else if (Msg == WM_DEVICECHANGE)
    {
        /* the copy was made after the header was read: its size and type are the ones that were checked */
        ((DEV_BROADCAST_HDR *)Kernel)->dbch_size = (DWORD)Size;
        ((DEV_BROADCAST_HDR *)Kernel)->dbch_devicetype = DevHdr.dbch_devicetype;
    }
    else if ((INT)Entry->Size == MMS_SIZE_LPARAMSZ)
        ((PWCHAR)Kernel)[Size / sizeof(WCHAR) - 1] = UNICODE_NULL;
    /* (the length of the data of a power-setting record is the one the copy was sized with) */
    if (Msg == WM_POWERBROADCAST)
        ((MSG_POWER_SETTING_HDR *)Kernel)->DataLength = (ULONG)(Size - sizeof(MSG_POWER_SETTING_HDR));

    Copy->Kernel = Kernel;
    Copy->Size = Size;
    Copy->WriteBack = WriteBack;
    if (Kernel != Copy->Inline)
        UserHoldPoolCo(Kernel, TAG_MSG, &Copy->Held);
    *plParam = (LPARAM)Kernel;
    return STATUS_SUCCESS;
}

/* After the call: the copy goes back to the caller's buffer (when the window procedure fills it) and is freed */
static VOID
IntReturnUserMsgLParam(_In_ UINT Msg, _In_ LPARAM lParamUser, _Inout_ PUSER_MSG_COPY Copy)
{
    if (!Copy->Kernel)
        return;

    if (Copy->WriteBack)
    {
        _SEH2_TRY
        {
            if (Copy->UserPos)
            {
                NCCALCSIZE_PARAMS *Params = Copy->Kernel;

                ProbeForWrite((PVOID)lParamUser, sizeof(Params->rgrc), 1);
                RtlCopyMemory(((NCCALCSIZE_PARAMS *)lParamUser)->rgrc, Params->rgrc, sizeof(Params->rgrc));
                ProbeForWrite(Copy->UserPos, sizeof(WINDOWPOS), 1);
                RtlCopyMemory(Copy->UserPos, Params + 1, sizeof(WINDOWPOS));
            }
            else
            {
                ProbeForWrite((PVOID)lParamUser, Copy->Size, 1);
                RtlCopyMemory((PVOID)lParamUser, Copy->Kernel, Copy->Size);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ERR("The caller's buffer of message 0x%x cannot be written any more\n", Msg);
        }
        _SEH2_END;
    }

    if (Copy->Kernel != Copy->Inline)
        UserFreePoolCo(&Copy->Held);
    Copy->Kernel = NULL;
}

//
// Wakeup any thread/process waiting on idle input.
//
// The queue of the calling thread has nothing for it: reset the spin count and release the
// threads waiting in WaitForInputIdle. No hook runs here.
//
VOID FASTCALL
IdleSignal(VOID)
{
   PPROCESSINFO ppi = PsGetCurrentProcessWin32Process();
   PTHREADINFO pti;

   pti = PsGetCurrentThreadWin32Thread();

   if ( pti )
   {
      CLIENT_ACCESS(pti->pClientInfo->cSpins = 0); // Reset spins.
   }

   TRACE("IdleSignal ppi %p\n", ppi);
   if ( ppi && ppi->InputIdleEvent )
   {
      TRACE("InputIdleEvent\n");
      KeSetEvent( ppi->InputIdleEvent, IO_NO_INCREMENT, FALSE);
   }
}

//
// The thread is about to wait for input (GetMessage, WaitMessage, MsgWaitForMultipleObjects*):
// the WH_FOREGROUNDIDLE hook of the foreground thread runs, then IdleSignal.
// PeekMessage does not call it: it does not wait, and an application that posts a message to itself
// from the hook (SWT does, every time it ran asynchronous work) would find that message in its next
// PeekMessage and never get to sleep.
//
VOID FASTCALL
IdlePing(VOID)
{
   PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

   if ( pti && pti->pDeskInfo && pti == gptiForeground )
   {
      if ( pti->fsHooks & HOOKID_TO_FLAG(WH_FOREGROUNDIDLE) ||
           pti->pDeskInfo->fsHooks & HOOKID_TO_FLAG(WH_FOREGROUNDIDLE) )
      {
         co_HOOK_CallHooks(WH_FOREGROUNDIDLE,HC_ACTION,0,0);
      }
   }

   IdleSignal();
}

VOID FASTCALL
IdlePong(VOID)
{
   PPROCESSINFO ppi = PsGetCurrentProcessWin32Process();

   TRACE("IdlePong ppi %p\n", ppi);
   if ( ppi && ppi->InputIdleEvent )
   {
      KeClearEvent(ppi->InputIdleEvent);
   }
}

static BOOL is_message_broadcastable(UINT msg)
{
    return msg < WM_USER || msg >= 0xc000;
}

UINT FASTCALL
GetWakeMask(UINT first, UINT last )
{
    UINT mask = QS_POSTMESSAGE | QS_SENDMESSAGE;  /* Always selected */

    if (first || last)
    {
        if ((first <= WM_KEYLAST) && (last >= WM_KEYFIRST)) mask |= QS_KEY;
        if ( ((first <= WM_MOUSELAST) && (last >= WM_MOUSEFIRST)) ||
             ((first <= WM_NCMOUSELAST) && (last >= WM_NCMOUSEFIRST)) ) mask |= QS_MOUSE;
        if ((first <= WM_TIMER) && (last >= WM_TIMER)) mask |= QS_TIMER;
        if ((first <= WM_SYSTIMER) && (last >= WM_SYSTIMER)) mask |= QS_TIMER;
        if ((first <= WM_PAINT) && (last >= WM_PAINT)) mask |= QS_PAINT;
    }
    else mask = QS_ALLINPUT;

    return mask;
}

//
// Pass Strings to User Heap Space for Message Hook Callbacks.
//

/* The copy of a window name for a creation hook: a block of the calling process (charged to it), not of the global USER
   heap. A 32-bit process gets the address as a 32-bit value. The block is zeroed, so the name ends with a terminator.
   NULL: the block cannot be had */
static PVOID
IntHookStringAlloc(SIZE_T Size)
{
    PVOID Block = NULL;

    if (!NT_SUCCESS(ZwAllocateVirtualMemory(NtCurrentProcess(), &Block, Win32kUserViewZeroBits(PsGetCurrentProcess()),
                                            &Size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)))
        return NULL;
    return Block;
}

VOID
FASTCALL
IntHookStringFree(_In_ PVOID Block)
{
    SIZE_T Size = 0;

    /* The block belongs to the process: it is released by the thread that made it, or when the thread ends inside the hook */
    ZwFreeVirtualMemory(NtCurrentProcess(), &Block, &Size, MEM_RELEASE);
}

/* The form of the strings that the creation data of a hook of the kind HookId is first made in: the form of the first hook of the
   thread, else the form of the creator. Windows 10, measured with the window made by the wide and by the ANSI function, with
   WH_CBT, WH_CALLWNDPROC and WH_CALLWNDPROCRET hooks installed with SetWindowsHookExW and SetWindowsHookExA, alone and in chains
   of two (thread hooks in both orders, a thread hook and a global hook, a global hook alone): every hook gets the class name and
   the window name in the form of its own SetWindowsHookEx call, and an atom as it was given. A hook of another form than this one
   gets its own copy (IntCreateHookOwnStrings) */
static BOOL
IntCreateDataIsAnsi(PWND Window, INT HookId)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (pti && ISITHOOKED(HookId))
    {
        PLIST_ENTRY pHead = &pti->aphkStart[HOOKID_TO_INDEX(HookId)];

        if (!IsListEmpty(pHead))
            return CONTAINING_RECORD(pHead->Flink, HOOK, Chain)->Ansi;
    }
    return (Window->state & WNDS_ANSICREATOR) != 0;
}

#define IntCreateClassIsAnsi IntCreateDataIsAnsi

/* The strings of the creation data in the form Ansi, as a block of the calling process: the text of Buffer (cb bytes, even) converted
   from wide characters or copied. FALSE: the block cannot be had or the copy failed (nothing is left allocated) */
static BOOL
IntHookStringMake(_In_ PWCHAR Buffer, _In_ ULONG cb, _In_ BOOL Ansi, _Out_ PVOID *ppBlock)
{
    PVOID Block;
    BOOL Copied = FALSE;

    *ppBlock = NULL;
    if (Ansi)
    {
        ULONG cbAnsi = 0;
        ULONG cbWritten = 0;

        RtlUnicodeToMultiByteSize(&cbAnsi, Buffer, cb);
        Block = IntHookStringAlloc((SIZE_T)cbAnsi + sizeof(CHAR));
        if (!Block)
        {
            ERR("IntHookStringAlloc() failed!\n");
            return FALSE;
        }
        /* the block is zeroed by the system; the process can change or free its own memory: a fault is a failure */
        _SEH2_TRY
        {
            RtlUnicodeToMultiByteN((PCHAR)Block, cbAnsi, &cbWritten, Buffer, cb);
            Copied = TRUE;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
        }
        _SEH2_END;
    }
    else
    {
        Block = IntHookStringAlloc((SIZE_T)cb + sizeof(UNICODE_NULL));
        if (!Block)
        {
            ERR("IntHookStringAlloc() failed!\n");
            return FALSE;
        }
        _SEH2_TRY
        {
            RtlCopyMemory(Block, Buffer, cb);
            Copied = TRUE;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
        }
        _SEH2_END;
    }
    if (!Copied)
    {
        IntHookStringFree(Block);
        return FALSE;
    }
    *ppBlock = Block;
    return TRUE;
}

/* A window handle as the frames keep and compare it. The handle a hook callback carries comes through a 32-bit field of the message
   (it is zero-extended), the handle the kernel builds for a window can have bit 31 set (a window made after many others) and is
   sign-extended in a pointer-wide value. Only the low 32 bits of a handle mean anything: they are the same value everywhere, so the
   frames are stored and found by them, never by the full-width pointer */
static
inline
HWND
IntCreateHookHandleKey(_In_opt_ HWND hwnd)
{
    return (HWND)(ULONG_PTR)(ULONG)(ULONG_PTR)hwnd;
}

/* The frames of the creation data that a thread is passing to its hooks: the kernel's own class name and window name, kept while the
   hooks run so that every hook of the chain gets them in its own form, whatever form the ones before it got. The frames are on the
   kernel stack of the thread and are chained from its THREADINFO, innermost first (a thread that ends inside a hook leaves them
   behind, and nobody else looks at them) */
VOID
FASTCALL
IntCreateHookFrameEnter(
    _Out_ PCREATEHOOKFRAME Frame,
    _In_ PWND Window,
    _In_ INT HookId,
    _In_ UINT Event,
    _In_ CREATESTRUCTW *Cs)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    Frame->Event = Event;
    Frame->Budget = CREATE_HOOK_CAPTURE_MAX_CHARS;
    Frame->Dead = FALSE;
    Frame->hwnd = IntCreateHookHandleKey(UserHMGetHandle(Window));
    Frame->HookId = HookId;
    Frame->Class = (PUNICODE_STRING)Cs->lpszClass;
    Frame->Name = (PLARGE_STRING)Cs->lpszName;
    Frame->PrimaryAnsi = IntCreateDataIsAnsi(Window, HookId);
    Frame->CurAnsi = Frame->PrimaryAnsi;
    Frame->Called = FALSE;
    Frame->Next = pti->pCreateHookFrames;
    pti->pCreateHookFrames = Frame;
}

VOID
FASTCALL
IntCreateHookFrameLeave(_In_ PCREATEHOOKFRAME Frame)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    /* The frame is on top of the chain: every Enter has its Leave on every path. If it is not, the frames above it belong to
       calls nested in this one that have returned, and are gone with their stack: nothing above this frame is read, the chain
       goes on from the frame beneath it */
    if (pti->pCreateHookFrames == Frame)
    {
        pti->pCreateHookFrames = Frame->Next;
        return;
    }
    if (!pti->pCreateHookFrames)
    {
        ERR("The creation hook frame %p is not in the chain\n", Frame);
        return;
    }
    ERR("The creation hook frame %p is not on top of the chain\n", Frame);
    pti->pCreateHookFrames = Frame->Next;
}

/* TRUE when the creation event of the hook has its frame: the creation data of a window the thread is making is always in one while
   its hooks run */
BOOL
FASTCALL
IntCreateHookFrameExists(_In_ INT HookId, _In_ HWND hwnd)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PCREATEHOOKFRAME Frame;

    for (Frame = pti->pCreateHookFrames; Frame; Frame = Frame->Next)
        if (Frame->hwnd == IntCreateHookHandleKey(hwnd) && Frame->HookId == HookId)
            return TRUE;
    return FALSE;
}

#define CREATE_HOOK_NAME_MAX_CHARS 65535


/* A string that a hook left in the creation data (a pointer of the process, in the form Ansi when SrcAnsi, else wide), captured ONCE
   into a block of the kernel as wide characters: at most MaxChars characters and a terminator, read inside SEH one character at a
   time up to the end of user space, so that nothing about the string is read twice. *pcb is the length in bytes, without the terminator.
   EVERY character that is read is charged to *pBudget (the characters of the creation event that may still be read), whatever the result:
   a string that is read to its end, one that faults after a long readable part and one that has no terminator within the bound all
   cost what they read. Nothing is read when the budget is 0. Nothing is left allocated unless HOOKCAP_OK */
#define HOOKCAP_OK 0
#define HOOKCAP_UNREADABLE 1   /* the pointer faults */
#define HOOKCAP_NOMEMORY 2
#define HOOKCAP_SPENT 3        /* the string has no terminator within what the budget (or the bound of a string) allows: it is not known */

static INT
IntHookStringCapture(_In_ const VOID * Src, _In_ BOOL SrcAnsi, _In_ ULONG MaxChars, _Inout_ PULONG pBudget, _Out_ PWCHAR *ppBuf, _Out_ PULONG pcb)
{
    PVOID volatile Tmp = NULL;   /* freed after an exception of the read: kept in memory */
    PWCHAR Wide = NULL;
    ULONG volatile cch = 0;      /* read after an exception of the read: kept in memory */
    ULONG cbWide = 0, Cap = 0, Charge;
    BOOL Ok = FALSE;
    BOOL volatile NoMem = FALSE, Over = FALSE;
    SIZE_T cbChar = SrcAnsi ? sizeof(CHAR) : sizeof(WCHAR);

    *ppBuf = NULL;
    *pcb = 0;
    if (MaxChars > CREATE_HOOK_CAPTURE_MAX_CHARS)
        MaxChars = CREATE_HOOK_CAPTURE_MAX_CHARS;
    /* What one creation may read in all, however many hooks there are: the time under the lock of the USER stays bounded */
    if (!*pBudget)
        return HOOKCAP_SPENT;
    if (MaxChars >= *pBudget)
        MaxChars = *pBudget - 1;

    _SEH2_TRY
    {
        UINT_PTR Addr = (UINT_PTR)Src;

        for (;;)
        {
            if (cch >= Cap)
            {
                /* the capture grows with the string (a copy of the part read so far, never a second read of the caller's memory) */
                ULONG NewCap = Cap ? Cap * 2 : 256;
                PVOID New;

                if (NewCap > MaxChars + 1)
                    NewCap = MaxChars + 1;
                if (cch >= NewCap)
                {
                    Over = TRUE;
                    ExRaiseAccessViolation();
                }
                New = ExAllocatePoolWithTag(PagedPool, (SIZE_T)NewCap * cbChar, TAG_HOOK);
                if (!New)
                {
                    NoMem = TRUE;
                    ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
                }
                if (Tmp)
                {
                    RtlCopyMemory(New, Tmp, (SIZE_T)cch * cbChar);
                    ExFreePoolWithTag(Tmp, TAG_HOOK);
                }
                Tmp = New;
                Cap = NewCap;
            }
            if (Addr + cbChar < Addr || Addr + cbChar > (UINT_PTR)MmUserProbeAddress)
                ExRaiseAccessViolation();
            if (SrcAnsi)
            {
                UCHAR ch = *(volatile UCHAR *)Addr;
                ((PUCHAR)Tmp)[cch] = ch;
                if (!ch) break;
            }
            else
            {
                WCHAR ch = *(volatile WCHAR *)Addr;
                ((PWCHAR)Tmp)[cch] = ch;
                if (!ch) break;
            }
            cch++;
            Addr += cbChar;
            if (cch > MaxChars)
            {
                Over = TRUE;
                ExRaiseAccessViolation();
            }
        }
        Ok = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Ok = FALSE;
    }
    _SEH2_END;

    if (Ok)
    {
        if (SrcAnsi)
        {
            RtlMultiByteToUnicodeSize(&cbWide, Tmp, cch);
            Wide = ExAllocatePoolWithTag(PagedPool, (SIZE_T)cbWide + sizeof(WCHAR), TAG_HOOK);
            if (Wide)
            {
                ULONG cbDone = 0;

                RtlMultiByteToUnicodeN(Wide, cbWide, &cbDone, Tmp, cch);
                cbWide = cbDone;
                Wide[cbWide / sizeof(WCHAR)] = UNICODE_NULL;
            }
        }
        else
        {
            cbWide = cch * sizeof(WCHAR);
            Wide = Tmp;
            Tmp = NULL;
        }
    }
    if (Tmp)
        ExFreePoolWithTag(Tmp, TAG_HOOK);
    /* what was read is charged to the creation, on every way out */
    Charge = (cch + 1 <= *pBudget) ? cch + 1 : *pBudget;
    if (Over)
        Charge = *pBudget;   /* a string that is too long for what is left: the creation has read all it may */
    *pBudget -= Charge;
    if (!Wide)
    {
        if (Over)
            return HOOKCAP_SPENT;
        return (Ok || NoMem) ? HOOKCAP_NOMEMORY : HOOKCAP_UNREADABLE;
    }
    *ppBuf = Wide;
    *pcb = cbWide;
    return HOOKCAP_OK;
}

/* A hook after the first of a creation message is called only when what the hook before it left in the creation data can be read (Windows 10,
   measured: a class name or window name pointer that faults, left by the first hook, ends the chain: the next hook is not called, the
   window is not changed). The first hook of the frame gets the kernel's own copy and is always called. Each pointer is read once, inside
   SEH, into a block that is dropped at once (IntHookStringCapture). FALSE: do not call the hook */
BOOL
FASTCALL
IntCreateHookDataReadable(_In_ INT HookId, _In_ HWND hwnd, _In_ BOOL Ansi, _In_opt_ const VOID * InClass, _In_opt_ const VOID * InName)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PCREATEHOOKFRAME Frame;
    PWCHAR Cap;
    ULONG cb;
    INT Res;

    for (Frame = pti->pCreateHookFrames; Frame; Frame = Frame->Next)
        if (Frame->hwnd == IntCreateHookHandleKey(hwnd) && Frame->HookId == HookId)
            break;
    if (!Frame)
        return TRUE;
    if (!Frame->Called)
    {
        Frame->Called = TRUE;
        return TRUE;
    }
    /* a string of this frame faulted: nothing is read, no hook after it is called */
    if (Frame->Dead)
        return FALSE;
    /* A hook of another form than the strings are in gets its copy made by IntCreateHookOwnStrings, which reads them (once) and tells
       when it cannot: they are not read twice here */
    if (Frame->CurAnsi != (Ansi != FALSE))
        return TRUE;
    /* A hook of the form the strings are in gets the pointer as it is. Its check reads the string; when the budget of the creation is
       used up the hook is still called (nothing is read to check it: only a hook that needs a copy in another form cannot be served) */
    if (InClass && !IS_ATOM(InClass))
    {
        Res = IntHookStringCapture(InClass, Frame->CurAnsi, CREATE_HOOK_CAPTURE_MAX_CHARS, &Frame->Budget, &Cap, &cb);
        if (Res == HOOKCAP_UNREADABLE)
        {
            Frame->Dead = TRUE;
            return FALSE;
        }
        if (Res == HOOKCAP_OK)
            ExFreePoolWithTag(Cap, TAG_HOOK);
        else if (Res == HOOKCAP_SPENT)
            return TRUE;
    }
    if (InName)
    {
        Res = IntHookStringCapture(InName, Frame->CurAnsi, CREATE_HOOK_CAPTURE_MAX_CHARS, &Frame->Budget, &Cap, &cb);
        if (Res == HOOKCAP_UNREADABLE)
        {
            Frame->Dead = TRUE;
            return FALSE;
        }
        if (Res == HOOKCAP_OK)
            ExFreePoolWithTag(Cap, TAG_HOOK);
    }
    return TRUE;
}

/* The class name and window name for the hook of the form Ansi that is called for the window hwnd with the creation data of the
   kind HookId: TRUE and two blocks (either can be NULL: an atom, or no name) when the form differs from the one of the strings the
   hook before it left (the caller puts them into its copy and frees them), FALSE when what is in the data is right as it is.
   InClass and InName are what the hook before left in its copy of the creation data (Windows 10, measured: the next hook gets what the
   hook before it left, a pointer it swapped in or the text it changed in place, in the form of its own SetWindowsHookEx call). They are
   pointers of the process: each is captured once (IntHookStringCapture) and the hook gets its own block made from the capture. A
   pointer that faults (the frame is then dead: no later hook of it reads anything): *pbSkip, the hook is not called. No memory for the
   capture, a string without a terminator within what the creation may still read, or a creation that has had its budget of characters
   read: *pbFailed, the hook gets the strings as the hook before got them and nothing more is read */
BOOL
FASTCALL
IntCreateHookOwnStrings(
    _In_ INT HookId,
    _In_ HWND hwnd,
    _In_ BOOL Ansi,
    _In_opt_ const VOID * InClass,
    _In_opt_ const VOID * InName,
    _Out_ PVOID *ppClass,
    _Out_ PVOID *ppName,
    _Out_ PBOOL pbFailed,
    _Out_ PBOOL pbSkip)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PCREATEHOOKFRAME Frame;
    PVOID pszClass = NULL, pszName = NULL;
    PWCHAR Cap = NULL;
    ULONG cbCap = 0;
    INT Res;

    *ppClass = NULL;
    *ppName = NULL;
    *pbFailed = FALSE;
    *pbSkip = FALSE;
    for (Frame = pti->pCreateHookFrames; Frame; Frame = Frame->Next)
        if (Frame->hwnd == IntCreateHookHandleKey(hwnd) && Frame->HookId == HookId)
            break;
    if (!Frame || Frame->CurAnsi == (Ansi != FALSE))
        return FALSE;
    if (Frame->Dead)
    {
        *pbSkip = TRUE;   /* nothing is read after a string that faulted */
        return FALSE;
    }

    /* The class name: an atom or no name stays as it is in the copy */
    if (InClass && !IS_ATOM(InClass))
    {
        Res = IntHookStringCapture(InClass, Frame->CurAnsi, CREATE_HOOK_CAPTURE_MAX_CHARS, &Frame->Budget, &Cap, &cbCap);
        if (Res == HOOKCAP_OK)
        {
            BOOL Made = IntHookStringMake(Cap, cbCap, Ansi, &pszClass);

            ExFreePoolWithTag(Cap, TAG_HOOK);
            if (!Made)
            {
                *pbFailed = TRUE;
                return FALSE;
            }
        }
        else
        {
            /* unreadable (a fault): the hook is not called; no memory, or what the creation may read is used up: the hook
               gets the strings as the hook before got them and the chain goes on */
            if (Res == HOOKCAP_UNREADABLE)
            {
                Frame->Dead = TRUE;
                *pbSkip = TRUE;
            }
            else
                *pbFailed = TRUE;
            return FALSE;
        }
    }
    if (InName)
    {
        Res = IntHookStringCapture(InName, Frame->CurAnsi, CREATE_HOOK_CAPTURE_MAX_CHARS, &Frame->Budget, &Cap, &cbCap);
        if (Res == HOOKCAP_OK)
        {
            BOOL Made = IntHookStringMake(Cap, cbCap, Ansi, &pszName);

            ExFreePoolWithTag(Cap, TAG_HOOK);
            if (!Made)
            {
                if (pszClass)
                    IntHookStringFree(pszClass);
                *pbFailed = TRUE;
                return FALSE;
            }
        }
        else
        {
            if (pszClass)
                IntHookStringFree(pszClass);
            if (Res == HOOKCAP_UNREADABLE)
            {
                Frame->Dead = TRUE;
                *pbSkip = TRUE;
            }
            else
                *pbFailed = TRUE;
            return FALSE;
        }
    }
    Frame->CurAnsi = (Ansi != FALSE);
    *ppClass = pszClass;
    *ppName = pszName;
    return TRUE;
}

/* After the hooks of a creation message: a window name that the first hook changed in place, in the text it was given, is the window's
   (WH_CBT and WH_CALLWNDPROC hooks of the wide form, the wide creator; a WH_CALLWNDPROCRET hook does not change the window.
   The ANSI creator with a hook of the ANSI form is not handled here: the window keeps the name the ANSI creator passed). The block is
   the one the first hook was given
   (pszName, still held by the caller): its text is read once, inside SEH, up to the length of the name the window has, and only the
   window's own name takes it (never longer than it was; a terminator inside it ends the name). Nothing else is written: the name that the
   creator passed in (Frame->Name, a capture of the caller, or a constant of the system for the windows that win32k makes itself) is only read.
   Only the creation of the window: the window that gets a WM_CREATE/WM_NCCREATE sent by a program later is not renamed */
PVOID
FASTCALL
IntCreateHookNameBack(
    _In_ PWND Window,
    _In_ PCREATEHOOKFRAME Frame,
    _In_opt_ PVOID pszName,
    _Out_opt_ PLARGE_STRING pEdited)
{
    ULONG cbName, cch, i;
    PWCHAR Cap;
    PVOID Block = NULL;
    BOOL Ok = FALSE;

    if (!pszName || Frame->PrimaryAnsi || !Frame->Name ||
        (Window->state & (WNDS_ANSICREATOR | WNDS_DESTROYED)) ||
        (Window->state2 & WNDS2_WMCREATEMSGPROCESSED))
        return NULL;
    cbName = Frame->Name->Length & ~(ULONG)(sizeof(WCHAR) - 1);
    if (!cbName || cbName > CREATE_HOOK_NAME_MAX_CHARS * sizeof(WCHAR) ||
        !Window->strName.Buffer || Window->strName.Length != cbName ||
        Window->strName.MaximumLength < cbName + sizeof(WCHAR))
        return NULL;
    Cap = ExAllocatePoolWithTag(PagedPool, cbName + sizeof(WCHAR), TAG_HOOK);
    if (!Cap)
        return NULL;

    _SEH2_TRY
    {
        UINT_PTR Addr = (UINT_PTR)pszName;

        if (Addr + cbName < Addr || Addr + cbName > (UINT_PTR)MmUserProbeAddress)
            ExRaiseAccessViolation();
        for (i = 0; i < cbName / sizeof(WCHAR); i++)
            Cap[i] = ((volatile WCHAR *)Addr)[i];
        Ok = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Ok = FALSE;
    }
    _SEH2_END;

    if (Ok)
    {
        for (cch = 0; cch < cbName / sizeof(WCHAR) && Cap[cch]; cch++)
            ;
        if (cch * sizeof(WCHAR) != Window->strName.Length ||
            RtlCompareMemory(Cap, Window->strName.Buffer, cch * sizeof(WCHAR)) != cch * sizeof(WCHAR))
        {
            RtlCopyMemory(Window->strName.Buffer, Cap, cch * sizeof(WCHAR));
            Window->strName.Buffer[cch] = UNICODE_NULL;   /* the buffer of the window has room for the terminator (checked above) */
            Window->strName.Length = (USHORT)(cch * sizeof(WCHAR));
            if (pEdited)
            {
                /* The messages that follow in the creation (WM_NCCREATE sets the text of the window from the name of the creation data)
                   get the name the window has: a block of this call, which the caller holds and frees, never the caller's string */
                Cap[cch] = UNICODE_NULL;
                pEdited->Length = cch * sizeof(WCHAR);
                pEdited->MaximumLength = (cch + 1) * sizeof(WCHAR);
                pEdited->bAnsi = FALSE;
                pEdited->Buffer = Cap;
                Block = Cap;
                Cap = NULL;
            }
        }
    }
    if (Cap)
        ExFreePoolWithTag(Cap, TAG_HOOK);
    return Block;
}

/* A hook that is calling CallNextHookEx hands the strings it has on: they are in ITS form, whatever the hook before it did and however
   many times it calls the next one. The creation frame (the innermost of this kind of hook) takes that form */
VOID
FASTCALL
IntCreateHookFrameNoteForm(_In_ INT HookId, _In_ BOOL Ansi, _In_ UINT Event, _In_opt_ HWND hwnd)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PCREATEHOOKFRAME Frame;

    if (!hwnd)
        return;   /* a window that is not one: no frame is meant */

    /* The frame of the creation event the hook is handling: a hook that is called for another event while the creation runs (a message
       it sends, a window it makes) is not passing the creation data on */
    for (Frame = pti->pCreateHookFrames; Frame; Frame = Frame->Next)
    {
        if (hwnd && Frame->HookId == HookId && Frame->Event == Event && Frame->hwnd == IntCreateHookHandleKey(hwnd))
        {
            Frame->CurAnsi = (Ansi != FALSE);
            return;
        }
    }
}

static BOOL
IntMsgCreateStructHook(
    PWND Window,
    CREATESTRUCTW *pCsw,
    CREATESTRUCTW *Cs,
    PVOID *ppszClass,
    PVOID *ppszName,
    INT HookId )
{
    PLARGE_STRING WindowName;
    PUNICODE_STRING ClassName;
    PVOID pszClass = NULL, pszName = NULL;
    BOOL bAnsi = IntCreateDataIsAnsi(Window, HookId);

    /* Fill the new CREATESTRUCTW */
    RtlCopyMemory(pCsw, Cs, sizeof(CREATESTRUCTW));
    pCsw->style = Window->style; /* HCBT_CREATEWND needs the real window style */

    WindowName = (PLARGE_STRING)   Cs->lpszName;
    ClassName  = (PUNICODE_STRING) Cs->lpszClass;

    // Based on the assumption this is from "unicode source" user32, ReactOS, answer is yes.
    if (!IS_ATOM(ClassName->Buffer))
    {
        if (ClassName->Length)
        {
            /* An even number of bytes, 32 bit sizes, a block that is zeroed first: the class name ends with a
               terminator, and the converter never sees an odd length (that stops a checked kernel). The copy is
               a block of the calling process (charged to it), not of the global USER heap that every process
               shares; the source is the kernel's own copy of the name, the destination the process's memory: a
               fault while copying, or a block that cannot be had, is a failure of the call */
            ULONG cbClass = ClassName->Length & ~(ULONG)(sizeof(WCHAR) - 1);

            if (!IntHookStringMake(ClassName->Buffer, cbClass, bAnsi, &pszClass))
                return FALSE;
            *ppszClass = pszClass;
            pCsw->lpszClass = pszClass;
        }
        else
        {
            pCsw->lpszClass = NULL;
        }
    }
    else
    {
        pCsw->lpszClass = ClassName->Buffer;
    }
    if (WindowName->Length)
    {
        /* The hook gets the whole name (Windows 10, measured: a name of 40000, 65535, 65536 and 500000 characters is
           seen whole by the WH_CBT hook), as an even number of bytes, in a block that ends with a terminator. The sizes
           are 32 bit: the name is a LARGE_STRING. Nothing bounds the name but the memory of the process: the copy is not
           put into the global USER heap (4 MB, shared by every process, with the handle table) but into a block of the
           calling process, charged to it. A block that cannot be had is a failure of the call: no hook is called */
        ULONG cbName = WindowName->Length & ~(ULONG)(sizeof(WCHAR) - 1);

        if (cbName >= MAXULONG - sizeof(UNICODE_NULL))
            return FALSE;

        if (!IntHookStringMake(WindowName->Buffer, cbName, bAnsi, &pszName))
            return FALSE;
        *ppszName = pszName;
        pCsw->lpszName = pszName;
    }
    else
    {
        pCsw->lpszName = NULL;
    }

    return TRUE;
}

BOOL
FASTCALL
IntMsgCreateStructW(
    PWND Window,
    CREATESTRUCTW *pCsw,
    CREATESTRUCTW *Cs,
    PVOID *ppszClass,
    PVOID *ppszName )
{
    return IntMsgCreateStructHook(Window, pCsw, Cs, ppszClass, ppszName, WH_CBT);
}

static VOID FASTCALL
IntCallWndProc( PWND Window, HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam )
{
    BOOL SameThread = FALSE;
    CWPSTRUCT CWP;
    PVOID pszClass = NULL, pszName = NULL;
    CREATESTRUCTW Csw;
    CREATEHOOKFRAME Frame;
    BOOL bFrame = FALSE;
    USER_HELD_POOL_ENTRY HeldClass, HeldName;

    //// Check for a hook to eliminate overhead. ////
    if ( !ISITHOOKED(WH_CALLWNDPROC) && !(Window->head.rpdesk->pDeskInfo->fsHooks & HOOKID_TO_FLAG(WH_CALLWNDPROC)) )
        return;

    if (Window->head.pti == ((PTHREADINFO)PsGetCurrentThreadWin32Thread()))
        SameThread = TRUE;

    if ( Msg == WM_CREATE || Msg == WM_NCCREATE )
    {   //
        // String pointers are blocks of the process, like WH_CBT HCBT_CREATEWND.
        //
        if (!IntMsgCreateStructHook( Window, &Csw, (CREATESTRUCTW *)lParam, &pszClass, &pszName, WH_CALLWNDPROC ))
        {
            if (pszClass) IntHookStringFree(pszClass);
            return;
        }
        IntCreateHookFrameEnter(&Frame, Window, WH_CALLWNDPROC, Msg, (CREATESTRUCTW *)lParam);
        bFrame = TRUE;
        lParam = (LPARAM)&Csw;
    }

    RtlZeroMemory(&CWP, sizeof(CWP));
    CWP.hwnd    = hWnd;
    CWP.message = Msg;
    CWP.wParam  = wParam;
    CWP.lParam  = lParam;
    /* The names are blocks of the process: held across the hook procedures, which the thread can end in */
    if (pszClass) UserHoldPoolCo(pszClass, USER_HELD_HOOK_STRING, &HeldClass);
    if (pszName)  UserHoldPoolCo(pszName, USER_HELD_HOOK_STRING, &HeldName);
    co_HOOK_CallHooks( WH_CALLWNDPROC, HC_ACTION, SameThread, (LPARAM)&CWP );

    if (bFrame)
    {
        IntCreateHookNameBack(Window, &Frame, pszName, NULL);
        IntCreateHookFrameLeave(&Frame);
    }
    if (pszName)  UserFreePoolCo(&HeldName);
    if (pszClass) UserFreePoolCo(&HeldClass);
}

static VOID FASTCALL
IntCallWndProcRet( PWND Window, HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam, LRESULT *uResult )
{
    BOOL SameThread = FALSE;
    CWPRETSTRUCT CWPR;
    PVOID pszClass = NULL, pszName = NULL;
    CREATESTRUCTW Csw;
    CREATEHOOKFRAME Frame;
    BOOL bFrame = FALSE;
    USER_HELD_POOL_ENTRY HeldClass, HeldName;

    if ( !ISITHOOKED(WH_CALLWNDPROCRET) && !(Window->head.rpdesk->pDeskInfo->fsHooks & HOOKID_TO_FLAG(WH_CALLWNDPROCRET)) )
        return;

    if (Window->head.pti == ((PTHREADINFO)PsGetCurrentThreadWin32Thread()))
        SameThread = TRUE;

    if ( Msg == WM_CREATE || Msg == WM_NCCREATE )
    {
        if (!IntMsgCreateStructHook( Window, &Csw, (CREATESTRUCTW *)lParam, &pszClass, &pszName, WH_CALLWNDPROCRET ))
        {
            if (pszClass) IntHookStringFree(pszClass);
            return;
        }
        IntCreateHookFrameEnter(&Frame, Window, WH_CALLWNDPROCRET, Msg, (CREATESTRUCTW *)lParam);
        bFrame = TRUE;
        lParam = (LPARAM)&Csw;
    }

    RtlZeroMemory(&CWPR, sizeof(CWPR));
    CWPR.hwnd    = hWnd;
    CWPR.message = Msg;
    CWPR.wParam  = wParam;
    CWPR.lParam  = lParam;
    CWPR.lResult = uResult ? (*uResult) : 0;
    /* As in IntCallWndProc: the names are held across the hook procedures */
    if (pszClass) UserHoldPoolCo(pszClass, USER_HELD_HOOK_STRING, &HeldClass);
    if (pszName)  UserHoldPoolCo(pszName, USER_HELD_HOOK_STRING, &HeldName);
    co_HOOK_CallHooks( WH_CALLWNDPROCRET, HC_ACTION, SameThread, (LPARAM)&CWPR );

    if (bFrame) IntCreateHookFrameLeave(&Frame);
    if (pszName)  UserFreePoolCo(&HeldName);
    if (pszClass) UserFreePoolCo(&HeldClass);
}

static LRESULT handle_internal_message( PWND pWnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    LRESULT lRes;
//    USER_REFERENCE_ENTRY Ref;
//    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (!pWnd || UserIsDesktopWindow(pWnd) || UserIsMessageWindow(pWnd))
       return 0;

    TRACE("Internal Event Msg 0x%x hWnd 0x%p\n", msg, UserHMGetHandle(pWnd));

    switch(msg)
    {
       case WM_ASYNC_SHOWWINDOW:
          return co_WinPosShowWindow( pWnd, wparam );
       case WM_ASYNC_SETWINDOWPOS:
       {
          PWINDOWPOS winpos = (PWINDOWPOS)lparam;
          if (!winpos) return 0;
          lRes = co_WinPosSetWindowPos( pWnd,
                                        winpos->hwndInsertAfter,
                                        winpos->x,
                                        winpos->y,
                                        winpos->cx,
                                        winpos->cy,
                                        winpos->flags);
          ExFreePoolWithTag(winpos, USERTAG_SWP);
          return lRes;
       }
       case WM_ASYNC_DESTROYWINDOW:
       {
          TRACE("WM_ASYNC_DESTROYWINDOW\n");
          if (pWnd->style & WS_CHILD)
             return co_UserFreeWindow(pWnd, PsGetCurrentProcessWin32Process(), PsGetCurrentThreadWin32Thread(), TRUE);
          else
             co_UserDestroyWindow(pWnd);
          break;
       }
       case WM_ASYNC_PRINTWINDOW:
          /* Sent by PrintWindow; wParam is the request id */
          return IntHandlePrintWindowRequest(pWnd, (ULONG)wparam);
       case WM_ASYNC_WINARROWSNAP:
          /* Win+Arrow, queued by the hotkey code: runs in the thread of the foreground window */
          co_IntWinArrowSnap(pWnd, (UINT)wparam, (BOOL)lparam);
          return 0;
    }
    return 0;
}

static LRESULT handle_internal_events( PTHREADINFO pti, PWND pWnd, DWORD dwQEvent, LONG_PTR ExtraInfo, PMSG pMsg)
{
    LRESULT Result = 0;

    switch(dwQEvent)
    {
       case POSTEVENT_NWE:
       {
          co_EVENT_CallEvents( pMsg->message, pMsg->hwnd, pMsg->wParam, ExtraInfo);
       }
       break;
       case POSTEVENT_SAW:
       {
          PWND pwndActivate = (PWND)pMsg->wParam;

          //ERR("HIE : SAW : pti 0x%p hWnd 0x%p\n",pti,pMsg->hwnd);
          /* The event carries the window pointer (wParam) and its handle (hwnd), taken when it was
             posted. Use the pointer only while the handle still names that window: it is not held
             by the event. */
          if (pwndActivate && ValidateHwndNoErr(pMsg->hwnd) != pwndActivate)
             break;
          IntActivateWindow(pwndActivate, pti, (HANDLE)pMsg->lParam, (DWORD)ExtraInfo);
       }
       break;
       case POSTEVENT_DAW:
       {
          //ERR("HIE : DAW : pti 0x%p tid 0x%p hWndPrev 0x%p\n",pti,ExtraInfo,pMsg->hwnd);
          IntDeactivateWindow(pti, (HANDLE)ExtraInfo);
       }
       break;
       case POSTEVENT_REFIT:
       {
          /* A display mode or work area change: the window is placed in its own thread, when it reads its queue.
             The event names the window by its handle; it holds nothing. */
          PWND pwndRefit = ValidateHwndNoErr(pMsg->hwnd);

          if (pwndRefit == NULL || pwndRefit->head.pti != pti)
             break;
          if (pMsg->message == WM_ASYNC_REFITMAXIMIZED)
             co_WinPosRefitMaximizedWindow(pwndRefit);
          else if (pMsg->message == WM_ASYNC_REFITNORMAL)
             co_WinPosRefitNormalWindow(pwndRefit);
       }
       break;
    }
    return Result;
}

LRESULT FASTCALL
IntDispatchMessage(PMSG pMsg)
{
    LONG Time;
    LRESULT retval = 0;
    PTHREADINFO pti;
    PWND Window = NULL;
    BOOL DoCallBack = TRUE;
    USER_REFERENCE_ENTRY Ref;

    if (pMsg->hwnd)
    {
        Window = UserGetWindowObject(pMsg->hwnd);
        if (!Window) return 0;
    }

    pti = PsGetCurrentThreadWin32Thread();

    if ( Window && Window->head.pti != pti)
    {
       EngSetLastError( ERROR_MESSAGE_SYNC_ONLY );
       return 0;
    }

    if (((pMsg->message == WM_SYSTIMER) ||
         (pMsg->message == WM_TIMER)) &&
         (pMsg->lParam) )
    {
        if (pMsg->message == WM_TIMER)
        {
            if (ValidateTimerCallback(pti,pMsg->lParam))
            {
                Time = EngGetTickCount32();
                retval = co_IntCallWindowProc((WNDPROC)pMsg->lParam,
                                              TRUE,
                                              pMsg->hwnd,
                                              WM_TIMER,
                                              pMsg->wParam,
                                              (LPARAM)Time,
                                              -1);
            }
            return retval;
        }
        else
        {
            PTIMER pTimer = FindSystemTimer(pMsg);
            if (pTimer && pTimer->pfn)
            {
                Time = EngGetTickCount32();
                pTimer->pfn(pMsg->hwnd, WM_SYSTIMER, (UINT)pMsg->wParam, Time);
            }
            return 0;
        }
    }
    // Need a window!
    if ( !Window ) return 0;

    /* The window procedure runs with the lock released: the window is kept (not freed) until the end of the
       paint check below */
    UserRefObjectCo(Window, &Ref);

    if (pMsg->message == WM_PAINT) Window->state |= WNDS_PAINTNOTPROCESSED;

    if ( Window->state & WNDS_SERVERSIDEWINDOWPROC )
    {
       if (is_pointer_message(pMsg->message, pMsg->wParam)) /* lParam would be the caller's address */
       {
           UserDerefObjectCo(Window);
           return 0;
       }
       TRACE("Dispatch: Server Side Window Procedure\n");
       switch(Window->fnid)
       {
          case FNID_DESKTOP:
            DoCallBack = !DesktopWindowProc( Window,
                                             pMsg->message,
                                             pMsg->wParam,
                                             pMsg->lParam,
                                            &retval);
            break;
          case FNID_MESSAGEWND:
            DoCallBack = !UserMessageWindowProc( Window,
                                                 pMsg->message,
                                                 pMsg->wParam,
                                                 pMsg->lParam,
                                                &retval);
            break;
          case FNID_MENU:
            DoCallBack = !PopupMenuWndProc( Window,
                                            pMsg->message,
                                            pMsg->wParam,
                                            pMsg->lParam,
                                           &retval);
            break;
       }
    }

    /* Since we are doing a callback on the same thread right away, there is
       no need to copy the lparam to kernel mode and then back to usermode.
       We just pretend it isn't a pointer */

    if (DoCallBack)
    retval = co_IntCallWindowProc( Window->lpfnWndProc,
                                   !Window->Unicode,
                                   pMsg->hwnd,
                                   pMsg->message,
                                   pMsg->wParam,
                                   pMsg->lParam,
                                   -1);

    if ( pMsg->message == WM_PAINT &&
         VerifyWnd(Window) &&
         Window->state & WNDS_PAINTNOTPROCESSED ) // <--- Cleared, paint was already processed!
    {
        Window->state2 &= ~WNDS2_WMPAINTSENT;
        /* send a WM_ERASEBKGND if the non-client area is still invalid */
        ERR("Message WM_PAINT count %d Internal Paint Set? %s\n",Window->head.pti->cPaintsReady, Window->state & WNDS_INTERNALPAINT ? "TRUE" : "FALSE");
        IntPaintWindow( Window );
    }

    UserDerefObjectCo(Window);
    return retval;
}

/*
 * Internal version of PeekMessage() doing all the work
 *
 * MSDN:
 *   Sent messages
 *   Posted messages
 *   Input (hardware) messages and system internal events
 *   Sent messages (again)
 *   WM_PAINT messages
 *   WM_TIMER messages
 */

/* The window a get/peek is limited to, once a callout (window procedure, hook, wait) destroyed it */
static BOOL FASTCALL
IntFilterWindowGone(PWND Window)
{
    /* (a window in its destroy still takes messages, until its handle is gone: WNDS_DESTROYED, as for the lookup) */
    return Window && Window != PWND_BOTTOM && (Window->state & WNDS_DESTROYED);
}

BOOL APIENTRY
co_IntPeekMessage( PMSG Msg,
                   PWND Window,
                   UINT MsgFilterMin,
                   UINT MsgFilterMax,
                   UINT RemoveMsg,
                   LONG_PTR *ExtraInfo,
                   BOOL bGMSG )
{
    PTHREADINFO pti;
    BOOL RemoveMessages;
    UINT ProcessMask;
    BOOL Hit = FALSE;
    BOOL ReadsInput;

    pti = PsGetCurrentThreadWin32Thread();

    RemoveMessages = RemoveMsg & PM_REMOVE;
    ProcessMask = HIWORD(RemoveMsg);

    /* A filter that leaves out the keyboard or the mouse does not count as reading the queue */
    ReadsInput = (GetWakeMask(MsgFilterMin, MsgFilterMax) & (ProcessMask ? ProcessMask : QS_ALLINPUT) &
                  (QS_KEY | QS_MOUSE)) == (QS_KEY | QS_MOUSE);

 /* Hint, "If wMsgFilterMin and wMsgFilterMax are both zero, PeekMessage returns
    all available messages (that is, no range filtering is performed)".        */
    if (!ProcessMask) ProcessMask = (QS_ALLPOSTMESSAGE|QS_ALLINPUT);

    IdlePong();

    do
    {
        /* Update the last message-queue access time */
        if (ReadsInput)
            pti->pcti->timeLastRead = EngGetTickCount32();

        // Post mouse moves while looping through peek messages.
        if (pti->MessageQueue->QF_flags & QF_MOUSEMOVED)
        {
           IntCoalesceMouseMove(pti);
        }

        /* Dispatch sent messages here. */
        while ( co_MsqDispatchOneSentMessage(pti) )
        {
           /* if some PM_QS* flags were specified, only handle sent messages from now on */
           if (HIWORD(RemoveMsg) && !bGMSG) Hit = TRUE; // wine does this; ProcessMask = QS_SENDMESSAGE;
        }
        if (IntFilterWindowGone(Window))
        {
           EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
           return FALSE;
        }
        if (Hit) return FALSE;

        /* Clear changed bits so we can wait on them if we don't find a message */
        if (ProcessMask & QS_POSTMESSAGE)
        {
           pti->pcti->fsChangeBits &= ~(QS_POSTMESSAGE | QS_HOTKEY | QS_TIMER);
           if (MsgFilterMin == 0 && MsgFilterMax == 0) // Wine hack does this; ~0U)
           {
              pti->pcti->fsChangeBits &= ~QS_ALLPOSTMESSAGE;
           }
        }

        if (ProcessMask & QS_INPUT)
        {
           pti->pcti->fsChangeBits &= ~QS_INPUT;
        }

        /* Now check for normal messages. */
        if (( (ProcessMask & QS_POSTMESSAGE) ||
              (ProcessMask & QS_HOTKEY) ) &&
            MsqPeekMessage( pti,
                            RemoveMessages,
                            Window,
                            MsgFilterMin,
                            MsgFilterMax,
                            ProcessMask,
                            ExtraInfo,
                            0,
                            Msg ))
        {
            goto GotMessage;
        }

        /* Only check for quit messages if not posted messages pending. */
        if (ProcessMask & QS_POSTMESSAGE && pti->QuitPosted)
        {
            /* According to the PSDK, WM_QUIT messages are always returned, regardless
               of the filter specified */
            RtlZeroMemory(Msg, sizeof(*Msg));
            Msg->message = WM_QUIT;
            Msg->wParam = pti->exitCode;
            Msg->lParam = 0;
            if (RemoveMessages)
            {
                pti->QuitPosted = FALSE;
                ClearMsgBitsMask(pti, QS_POSTMESSAGE);
                pti->pcti->fsWakeBits &= ~QS_ALLPOSTMESSAGE;
                pti->pcti->fsChangeBits &= ~QS_ALLPOSTMESSAGE;
            }
            goto GotMessage;
        }

        /* Check for hardware events. */
        if ((ProcessMask & QS_INPUT || ProcessMask & QS_RAWINPUT) &&
            co_MsqPeekHardwareMessage( pti,
                                       RemoveMessages,
                                       Window,
                                       MsgFilterMin,
                                       MsgFilterMax,
                                       ProcessMask,
                                       Msg))
        {
            goto GotMessage;
        }

        /* Now check for System Event messages. */
        {
           LONG_PTR eExtraInfo;
           MSG eMsg;
           DWORD dwQEvent;
           if (MsqPeekMessage( pti,
                               TRUE,
                               Window,
                               0,
                               0,
                               QS_EVENT,
                              &eExtraInfo,
                              &dwQEvent,
                              &eMsg ))
           {
              handle_internal_events( pti, Window, dwQEvent, eExtraInfo, &eMsg);
              if (IntFilterWindowGone(Window))
              {
                 EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
                 return FALSE;
              }
              continue;
           }
        }

        /* Check for sent messages again. */
        while ( co_MsqDispatchOneSentMessage(pti) )
        {
           if (HIWORD(RemoveMsg) && !bGMSG) Hit = TRUE;
        }
        if (IntFilterWindowGone(Window))
        {
           EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
           return FALSE;
        }
        if (Hit) return FALSE;

        /* Check for paint messages. */
        if ((ProcessMask & QS_PAINT) &&
            pti->cPaintsReady &&
            IntGetPaintMessage( Window,
                                MsgFilterMin,
                                MsgFilterMax,
                                pti,
                                Msg,
                                RemoveMessages))
        {
            goto GotMessage;
        }

       /* This is correct, check for the current threads timers waiting to be
          posted to this threads message queue. If any we loop again.
        */
        if ((ProcessMask & QS_TIMER) &&
            PostTimerMessages(Window))
        {
            continue;
        }

        return FALSE;
    }
    while (TRUE);

GotMessage:
    /* Update the last message-queue access time */
    if (ReadsInput)
        pti->pcti->timeLastRead = EngGetTickCount32();
    if (RemoveMessages)
        UserUpdatePrevRawInput(pti, Msg);
    return TRUE;
}

BOOL FASTCALL
co_IntWaitMessage( PWND Window,
                   UINT MsgFilterMin,
                   UINT MsgFilterMax )
{
    PTHREADINFO pti;
    NTSTATUS Status = STATUS_SUCCESS;
    MSG Msg;
    LONG_PTR ExtraInfo = 0;
    UINT WakeMask = GetWakeMask( MsgFilterMin, MsgFilterMax);

    pti = PsGetCurrentThreadWin32Thread();

    do
    {
        if (IntFilterWindowGone(Window))
        {
            EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
            return FALSE;
        }

        if ( co_IntPeekMessage( &Msg,       // Dont reenter!
                                 Window,
                                 MsgFilterMin,
                                 MsgFilterMax,
                                 MAKELONG( PM_NOREMOVE, WakeMask & ~QS_TIMER),
                                 &ExtraInfo,
                                 TRUE ) )   // act like GetMessage.
        {
            return TRUE;
        }

        /* An expired timer ends the wait and stays a timer: its message is made by the call that reads it,
           so that KillTimer between the wait and the read takes it away. A program that waits on a timer,
           kills it and then looks for messages would find one each time and never count as idle. The change
           bit, which the look above cleared, says that it is still unread. */
        if ((WakeMask & QS_TIMER) && IntIsTimerReady(pti, Window))
        {
            pti->pcti->fsChangeBits |= QS_TIMER;
            return TRUE;
        }

        /* Nothing found. Wait for new messages. */
        Status = co_MsqWaitForNewMessages( pti,
                                           Window,
                                           MsgFilterMin,
                                           MsgFilterMax);
        if (!NT_SUCCESS(Status))
        {
            SetLastNtError(Status);
            ERR("Exit co_IntWaitMessage on error!\n");
            return FALSE;
        }
        if (Status == STATUS_USER_APC || Status == STATUS_TIMEOUT)
        {
           return FALSE;
        }
    }
    while ( TRUE );

    return FALSE;
}

BOOL APIENTRY
co_IntGetPeekMessage( PMSG pMsg,
                      HWND hWnd,
                      UINT MsgFilterMin,
                      UINT MsgFilterMax,
                      UINT RemoveMsg,
                      BOOL bGMSG )
{
    PWND Window;
    PTHREADINFO pti;
    BOOL Present = FALSE;
    NTSTATUS Status;
    LONG_PTR ExtraInfo = 0;
    USER_REFERENCE_ENTRY Ref;
    BOOL Referenced = FALSE;

    if ( hWnd == HWND_TOPMOST || hWnd == HWND_BROADCAST )
        hWnd = HWND_BOTTOM;

    /* Validate input */
    if (hWnd && hWnd != HWND_BOTTOM)
    {
        if (!(Window = UserGetWindowObject(hWnd)))
        {
            if (bGMSG)
                return -1;
            else
                return FALSE;
        }
        /* The sent messages, the get hook and the wait below run with the lock released: the filter window is
           kept (not freed) for the whole call, and looked at again after each of them */
        UserRefObjectCo(Window, &Ref);
        Referenced = TRUE;
    }
    else
    {
        Window = (PWND)hWnd;
    }

    if (MsgFilterMax < MsgFilterMin)
    {
        MsgFilterMin = 0;
        MsgFilterMax = 0;
    }

    if (bGMSG)
    {
       RemoveMsg |= ((GetWakeMask( MsgFilterMin, MsgFilterMax ))<< 16);
    }

    pti = PsGetCurrentThreadWin32Thread();
    CLIENT_ACCESS(pti->pClientInfo->cSpins++); // Bump up the spin count.

    do
    {
        for (;;)
        {
            Present = co_IntPeekMessage( pMsg,
                                         Window,
                                         MsgFilterMin,
                                         MsgFilterMax,
                                         RemoveMsg,
                                         &ExtraInfo,
                                         bGMSG );
            /* Only when nothing was returned: a message that was taken out of the queue (its DDE data is
               unpacked below) is always handed on, so that the exit cannot drop one */
            if (!Present && IntFilterWindowGone(Window))
            {
                EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
                Present = bGMSG ? -1 : FALSE;
                goto Exit;
            }
            /* The state of the non-client rendering of a window is worked out when the application takes the
               notification (posted at its creation, or by dwmapi after a policy change): a notification that
               says nothing new is dropped */
            if (Present && (RemoveMsg & PM_REMOVE) && pMsg->message == WM_DWMNCRENDERINGCHANGED &&
                (pMsg->lParam == DWMNC_PENDING || pMsg->lParam == DWMNC_POLICY))
            {
                PWND NcWindow = UserGetWindowObject(pMsg->hwnd);
                if (!NcWindow || !IntDwmNcResolve(NcWindow, pMsg))
                    continue;
            }
            break;
        }
        if (Present)
        {
           /* (a post of PBT_POWERSETTINGCHANGE carries an address of the posting process: it is let through) */
           if ( pMsg->message != WM_POWERBROADCAST &&
                (pMsg->message != WM_DEVICECHANGE || (pMsg->wParam & 0x8000)) )
           {
               /* GetMessage or PostMessage must never get messages that contain pointers */
               ASSERT(FindMsgMemory(pMsg->message) == NULL);
           }

           /* The get hook unpacks the data the post attached to a DDE message for the receiving process, once: at the
              first look at the message. A removal runs it (the data left the queue with the message); the first
              PM_NOREMOVE peek takes the data out of the queued message, unpacks it, and leaves the unpacked lParam in
              the message, so that every later look and the removal return the same lParam. A message whose data
              cannot be unpacked is not returned, at a peek as at the removal: it leaves the queue, a PeekMessage
              returns no message for this call, and a GetMessage goes on */
           if ( pMsg->message >= WM_DDE_FIRST && pMsg->message <= WM_DDE_LAST && (RemoveMsg & PM_REMOVE) )
           {
              if (!IntDdeGetMessageHook(pMsg, ExtraInfo))
              {
                 TRACE("DDE Get return ERROR\n");
                 Present = FALSE;
                 continue;
              }
           }
           else if ( pMsg->message >= WM_DDE_FIRST && pMsg->message <= WM_DDE_LAST && pMsg->message != WM_DDE_TERMINATE &&
                     ExtraInfo && MsqDdeTakeData(pti, ExtraInfo) )
           {
              /* the hook frees the data in every case */
              if (!IntDdeGetMessageHook(pMsg, ExtraInfo))
              {
                 TRACE("DDE Get return ERROR\n");
                 MsqDdeDropUnpacking(pti, ExtraInfo);
                 Present = FALSE;
                 continue;
              }
              MsqDdeSetUnpacked(pti, ExtraInfo, pMsg->lParam);
           }

           if (pMsg->message != WM_PAINT && pMsg->message != WM_QUIT)
           {
              if (!RtlEqualMemory(&pti->ptLast, &pMsg->pt, sizeof(POINT)))
              {
                 pti->TIF_flags |= TIF_MSGPOSCHANGED;
              }
              pti->timeLast = pMsg->time;
              pti->ptLast   = pMsg->pt;
           }

           // The WH_GETMESSAGE hook enables an application to monitor messages about to
           // be returned by the GetMessage or PeekMessage function.

           co_HOOK_CallHooks( WH_GETMESSAGE, HC_ACTION, RemoveMsg & PM_REMOVE, (LPARAM)pMsg);

           if ( bGMSG || pMsg->message == WM_PAINT) break;
        }

        if ( bGMSG )
        {
            Status = co_MsqWaitForNewMessages( pti,
                                               Window,
                                               MsgFilterMin,
                                               MsgFilterMax);
           if ( !NT_SUCCESS(Status) ||
                Status == STATUS_USER_APC ||
                Status == STATUS_TIMEOUT )
           {
              Present = -1;
              break;
           }
           if (IntFilterWindowGone(Window))
           {
              EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
              Present = -1;
              goto Exit;
           }
        }
        else
        {
           if (!(RemoveMsg & PM_NOYIELD))
           {
              /* The yield of PeekMessage releases the threads waiting for this
                 one to go idle (WaitForInputIdle); it does not give the
                 processor away: NtYieldExecution queued the thread behind a
                 CPU-bound thread of lower priority for that one's quantum (a
                 menu loop polls with PeekMessage).
                 Not Windows behaviour: Windows 10 hands the processor to a
                 ready lower-priority thread on the same CPU after an
                 empty-queue PeekMessage, even with PM_NOYIELD (probably its
                 spin detection, cSpins below); measured on a Windows 10
                 22H2 machine, not implemented here */
              IdleSignal();
              // Fall through to exit.
              IdlePong();
           }
           break;
        }
    }
    while( bGMSG && !Present );

Exit:
    // Been spinning, time to swap vinyl...
    // Clear the spin cycle to fix the mix.
    CLIENT_ACCESS(if (pti->pClientInfo->cSpins >= 100) pti->pClientInfo->cSpins = 0);
    //if (!(pti->TIF_flags & TIF_SPINNING)) // FIXME: Need to swap vinyl...
    if (Referenced)
       UserDerefObjectCo(Window);
    return Present;
}

BOOL FASTCALL
UserPostThreadMessage( PTHREADINFO pti,
                       UINT Msg,
                       WPARAM wParam,
                       LPARAM lParam )
{
    MSG Message;

    if (is_pointer_message(Msg, wParam))
    {
        EngSetLastError(ERROR_MESSAGE_SYNC_ONLY );
        return FALSE;
    }
    Message.hwnd = NULL;
    Message.message = Msg;
    Message.wParam = wParam;
    Message.lParam = lParam;
    Message.pt = gpsi->ptCursor;
    Message.time = EngGetTickCount32();
    return MsqPostMessage(pti, &Message, FALSE, QS_POSTMESSAGE, 0, 0);
}

PTHREADINFO FASTCALL
IntSendTo(PWND Window, PTHREADINFO ptiCur, UINT Msg)
{
   if ( ptiCur )
   {
      if (!Window ||
           Window->head.pti == ptiCur )
      {
         return NULL;
      }
   }
   return Window ? Window->head.pti : NULL;
}

BOOL FASTCALL
UserPostMessage( HWND Wnd,
                 UINT Msg,
                 WPARAM wParam,
                 LPARAM lParam )
{
    PTHREADINFO pti;
    MSG Message;
    LONG_PTR ExtraInfo = 0;
    HGDIOBJ DdeObject = NULL;

    Message.hwnd = Wnd;
    Message.message = Msg;
    Message.wParam = wParam;
    Message.lParam = lParam;
    Message.pt = gpsi->ptCursor;
    Message.time = EngGetTickCount32();

    if (is_pointer_message(Message.message, Message.wParam))
    {
        EngSetLastError(ERROR_MESSAGE_SYNC_ONLY );
        return FALSE;
    }

    if (Wnd == HWND_BROADCAST || Wnd == HWND_TOPMOST)
    {
        HWND *List;
        PWND DesktopWindow;
        ULONG i;

        if (!is_message_broadcastable(Msg)) return TRUE;

        DesktopWindow = UserGetThreadDesktopWindow();
        List = IntWinListChildren(DesktopWindow);

        if (List != NULL)
        {
            UserPostMessage(UserHMGetHandle(DesktopWindow), Msg, wParam, lParam);
            for (i = 0; List[i]; i++)
            {
                PWND pwnd = UserGetWindowObject(List[i]);
                if (!pwnd) continue;

                if ( pwnd->fnid == FNID_MENU || // Also need pwnd->pcls->atomClassName == gaOleMainThreadWndClass
                     pwnd->pcls->atomClassName == gpsi->atomSysClass[ICLS_SWITCH] )
                   continue;

                UserPostMessage(List[i], Msg, wParam, lParam);
            }
            ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
        }
    }
    else
    {
        PWND Window;

        if (!Wnd)
        {
           return UserPostThreadMessage( gptiCurrent,
                                         Msg,
                                         wParam,
                                         lParam);
        }

        Window = UserGetWindowObject(Wnd);
        if ( !Window )
        {
            ERR("UserPostMessage: Invalid handle 0x%p Msg 0x%x!\n", Wnd, Msg);
            return FALSE;
        }

        pti = Window->head.pti;

        if ( pti->TIF_flags & TIF_INCLEANUP )
        {
            ERR("Attempted to post message to window %p when the thread is in cleanup!\n", Wnd);
            return FALSE;
        }

        if ( Window->state & WNDS_DESTROYED )
        {
            ERR("Attempted to post message to window %p that is being destroyed!\n", Wnd);
            EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
            return FALSE;
        }

        if ( Msg >= WM_DDE_FIRST && Msg <= WM_DDE_LAST )
        {
           USER_REFERENCE_ENTRY Ref;
           BOOL Posted;

           /* The hook may call back into this process with the lock released: the window is held across it, and the
              window and its thread are checked again afterwards; the thread is taken from the window again */
           UserRefObjectCo(Window, &Ref);
           Posted = IntDdePostMessageHook(Window, Msg, wParam, &lParam, &ExtraInfo, &DdeObject);
           if (Posted && ((Window->state & WNDS_DESTROYED) || (Window->head.pti->TIF_flags & TIF_INCLEANUP)))
           {
              IntDdeFreePostData(ExtraInfo);
              ExtraInfo = 0;
              Posted = FALSE;
           }
           if (Posted)
              pti = Window->head.pti;
           UserDerefObjectCo(Window);
           if (!Posted)
           {
              TRACE("Posting Exit DDE 0x%x\n",Msg);
              return FALSE;
           }
           Message.lParam = lParam;
        }

        if (!MsqPostMessage(pti, &Message, FALSE, QS_POSTMESSAGE, 0, ExtraInfo))
        {
            /* The queue refused the message (its thread ends, its post limit is reached, no memory): the data the
               DDE post hook made for it goes */
            IntDdeFreePostData(ExtraInfo);
            return FALSE;
        }
        /* A GDI object named in posted DDE data goes to the receiving process, once the message is queued, and only
           from its owner: the handle comes from the poster's data, and an object of another owner, a public or a
           stock object keeps its owner */
        if (DdeObject && GreGetObjectOwner(DdeObject) == GDI_OBJ_HMGR_POWNED &&
            !GreSetObjectOwner(DdeObject, pti->ppi->W32Pid))
        {
            /* A bitmap with bits of the poster (a DIB section) is not handed over: it stays the poster's, and the
               receiver gets a handle it cannot use */
            TRACE("DDE object %p stays with its owner\n", DdeObject);
        }
        return TRUE;
    }
    return TRUE;
}

LRESULT FASTCALL
co_IntSendMessage( HWND hWnd,
                   UINT Msg,
                   WPARAM wParam,
                   LPARAM lParam )
{
    ULONG_PTR Result = 0;

    if (co_IntSendMessageTimeout(hWnd, Msg, wParam, lParam, SMTO_NORMAL, 0, &Result))
    {
        return (LRESULT)Result;
    }
    return 0;
}

static LRESULT FASTCALL
co_IntSendMessageTimeoutSingle( HWND hWnd,
                                UINT Msg,
                                WPARAM wParam,
                                LPARAM lParam,
                                UINT uFlags,
                                UINT uTimeout,
                                ULONG_PTR *uResult )
{
    NTSTATUS Status = STATUS_SUCCESS;
    PWND Window;
    PMSGMEMORY MsgMemoryEntry;
    INT lParamBufferSize;
    LPARAM lParamPacked;
    PTHREADINFO Win32Thread, ptiSendTo = NULL;
    ULONG_PTR Result = 0;
    LRESULT Ret = FALSE;
    USER_REFERENCE_ENTRY Ref;
    BOOL DoCallBack = TRUE;

    if (!(Window = UserGetWindowObject(hWnd)))
    {
        TRACE("SendMessageTimeoutSingle: Invalid handle 0x%p!\n",hWnd);
        return FALSE;
    }

    UserRefObjectCo(Window, &Ref);

    Win32Thread = PsGetCurrentThreadWin32Thread();

    ptiSendTo = IntSendTo(Window, Win32Thread, Msg);

    if ( Msg >= WM_DDE_FIRST && Msg <= WM_DDE_LAST )
    {
       if (!IntDdeSendMessageHook(Window, Msg, wParam, lParam))
       {
          ERR("Sending Exit DDE 0x%x\n",Msg);
          goto Cleanup; // Return FALSE
       }
    }

    if ( !ptiSendTo )
    {
        if (Win32Thread->TIF_flags & TIF_INCLEANUP)
        {
            /* Never send messages to exiting threads */
            goto Cleanup; // Return FALSE
        }

        if (Msg & 0x80000000)
        {
           TRACE("SMTS: Internal Message!\n");
           Result = (ULONG_PTR)handle_internal_message( Window, Msg, wParam, lParam );
           if (uResult) *uResult = Result;
           Ret = TRUE;
           goto Cleanup;
        }

        // Only happens when calling the client!
        IntCallWndProc( Window, hWnd, Msg, wParam, lParam);

        /* The hook procedure can have destroyed the window: its procedure is not called */
        if ( Window->state & WNDS_DESTROYED )
        {
           goto Cleanup; // Return FALSE
        }

        if ( Window->state & WNDS_SERVERSIDEWINDOWPROC )
        {
           TRACE("SMT: Server Side Window Procedure\n");
           // Handle it here. Safeguard against excessive recursions.
           if (IoGetRemainingStackSize() < PAGE_SIZE)
           {
              ERR("Server Callback Exceeded Stack!\n");
              goto Cleanup; // Return FALSE
           }
           /* Return after server side call, IntCallWndProcRet will not be called. */
           switch(Window->fnid)
           {
              case FNID_DESKTOP:
                DoCallBack = !DesktopWindowProc(Window, Msg, wParam, lParam,(LRESULT*)&Result);
                break;
              case FNID_MESSAGEWND:
                DoCallBack = !UserMessageWindowProc(Window, Msg, wParam, lParam,(LRESULT*)&Result);
                break;
              case FNID_MENU:
                DoCallBack = !PopupMenuWndProc( Window, Msg, wParam, lParam,(LRESULT*)&Result);
                break;
           }
           if (!DoCallBack)
           {
              if (uResult) *uResult = Result;
              Ret = TRUE;
              goto Cleanup;
           }
        }
        /* See if this message type is present in the table */
        MsgMemoryEntry = FindMsgMemory(Msg);
        if (NULL == MsgMemoryEntry)
        {
           /* A control message from another process: the window procedure gets the whole copy */
           lParamBufferSize = (INT)IntMsgMarshalSize(Msg, lParam, NULL);
           if (!lParamBufferSize) lParamBufferSize = -1;
        }
        else
        {
           lParamBufferSize = MsgMemorySize(MsgMemoryEntry, wParam, lParam);
           // If zero, do not allow callback on client side to allocate a buffer!!!!! See CORE-7695.
           if (!lParamBufferSize) lParamBufferSize = -1;
        }

        if (! NT_SUCCESS(PackParam(&lParamPacked, Msg, wParam, lParam, FALSE)))
        {
           ERR("Failed to pack message parameters\n");
           goto Cleanup; // Return FALSE
        }

        Result = (ULONG_PTR)co_IntCallWindowProc( Window->lpfnWndProc,
                                                  !Window->Unicode,
                                                  hWnd,
                                                  Msg,
                                                  wParam,
                                                  lParamPacked,
                                                  lParamBufferSize );
        if (uResult)
        {
            *uResult = Result;
        }

        if (! NT_SUCCESS(UnpackParam(lParamPacked, Msg, wParam, lParam, FALSE)))
        {
            ERR("Failed to unpack message parameters\n");
            Ret = TRUE;
            goto Cleanup;
        }

        // Only happens when calling the client!
        IntCallWndProcRet( Window, hWnd, Msg, wParam, lParam, (LRESULT *)uResult);

        Ret = TRUE;
        goto Cleanup;
    }

    if (Window->state & WNDS_DESTROYED)
    {
        /* FIXME: Last error? */
        ERR("Attempted to send message to window %p that is being destroyed!\n", hWnd);
        goto Cleanup; // Return FALSE
    }

    if ((uFlags & SMTO_ABORTIFHUNG) && MsqIsHungForSend(ptiSendTo, MSQ_HUNG))
    {
        // FIXME: Set window hung and add to a list.
        /* FIXME: Set a LastError? */
        ERR("Window %p (%p) (pti %p) is hung!\n", hWnd, Window, ptiSendTo);
        goto Cleanup; // Return FALSE
    }

    do
    {
        Status = co_MsqSendMessage( ptiSendTo,
                                    hWnd,
                                    Msg,
                                    wParam,
                                    lParam,
                                    uTimeout,
                                    (uFlags & SMTO_BLOCK),
                                    MSQ_NORMAL,
                                    uResult );
    }
    while ((Status == STATUS_TIMEOUT) &&
           (uFlags & SMTO_NOTIMEOUTIFNOTHUNG) &&
           !MsqIsHungForSend(ptiSendTo, MSQ_HUNG)); // FIXME: Set window hung and add to a list.

    if ((uFlags & SMTO_ERRORONEXIT) &&
        Status == ((uFlags & SMTO_BLOCK) ? STATUS_WAIT_1 : STATUS_WAIT_2))
    {
        /* The receiving thread exited during the call */
        EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
        goto Cleanup; // Return FALSE
    }

    if (Status == STATUS_TIMEOUT)
    {
        if (0 && MsqIsHung(ptiSendTo, MSQ_HUNG))
        {
            TRACE("Let's go Ghost!\n");
            IntMakeHungWindowGhosted(hWnd);
        }
/*
 *  MSDN says:
 *  Microsoft Windows 2000: If GetLastError returns zero, then the function
 *  timed out.
 *  XP+ : If the function fails or times out, the return value is zero.
 *  To get extended error information, call GetLastError. If GetLastError
 *  returns ERROR_TIMEOUT, then the function timed out.
 */
        EngSetLastError(ERROR_TIMEOUT);
        goto Cleanup; // Return FALSE
    }
    else if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        goto Cleanup; // Return FALSE
    }

    Ret = TRUE;

Cleanup:
    UserDerefObjectCo(Window);
    return Ret;
}

LRESULT FASTCALL
co_IntSendMessageTimeout( HWND hWnd,
                          UINT Msg,
                          WPARAM wParam,
                          LPARAM lParam,
                          UINT uFlags,
                          UINT uTimeout,
                          ULONG_PTR *uResult )
{
    PWND DesktopWindow;
    HWND *Children;
    HWND *Child;
    USER_HELD_POOL_ENTRY HeldChildren;

    if (hWnd != HWND_BROADCAST && hWnd != HWND_TOPMOST)
    {
        return co_IntSendMessageTimeoutSingle(hWnd, Msg, wParam, lParam, uFlags, uTimeout, uResult);
    }

    if (!is_message_broadcastable(Msg)) return TRUE;

    DesktopWindow = UserGetThreadDesktopWindow();
    if (NULL == DesktopWindow)
    {
       EngSetLastError(ERROR_INTERNAL_ERROR);
       return 0;
    }

    if (hWnd != HWND_TOPMOST)
    {
       /* Send message to the desktop window too! */
       co_IntSendMessageTimeoutSingle(UserHMGetHandle(DesktopWindow), Msg, wParam, lParam, uFlags, uTimeout, uResult);
    }

    Children = IntWinListChildren(DesktopWindow);
    if (NULL == Children)
    {
        return 0;
    }

    /* A broadcast calls this thread's own windows too: the list goes with the thread if it ends in one */
    UserHoldPoolCo(Children, USERTAG_WINDOWLIST, &HeldChildren);
    for (Child = Children; NULL != *Child; Child++)
    {
        PWND pwnd = UserGetWindowObject(*Child);
        if (!pwnd) continue;

        if ( pwnd->fnid == FNID_MENU ||
             pwnd->pcls->atomClassName == gpsi->atomSysClass[ICLS_SWITCH] )
           continue;

        co_IntSendMessageTimeoutSingle(*Child, Msg, wParam, lParam, uFlags, uTimeout, uResult);
    }

    UserFreePoolCo(&HeldChildren);

    return (LRESULT) TRUE;
}

LRESULT FASTCALL
co_IntSendMessageNoWait(HWND hWnd,
                        UINT Msg,
                        WPARAM wParam,
                        LPARAM lParam)
{
    ULONG_PTR Result = 0;
    return co_IntSendMessageWithCallBack(hWnd,
                                         Msg,
                                         wParam,
                                         lParam,
                                         NULL,
                                         0,
                                         &Result);
}
/* MSDN:
   If you send a message in the range below WM_USER to the asynchronous message
   functions (PostMessage, SendNotifyMessage, and SendMessageCallback), its
   message parameters cannot include pointers. Otherwise, the operation will fail.
   The functions will return before the receiving thread has had a chance to
   process the message and the sender will free the memory before it is used.
*/
LRESULT FASTCALL
co_IntSendMessageWithCallBack(HWND hWnd,
                              UINT Msg,
                              WPARAM wParam,
                              LPARAM lParam,
                              SENDASYNCPROC CompletionCallback,
                              ULONG_PTR CompletionCallbackContext,
                              ULONG_PTR *uResult)
{
    ULONG_PTR Result;
    PWND Window;
    PMSGMEMORY MsgMemoryEntry;
    INT lParamBufferSize;
    LPARAM lParamPacked;
    PTHREADINFO Win32Thread, ptiSendTo = NULL;
    LRESULT Ret = FALSE;
    USER_REFERENCE_ENTRY Ref;
    PUSER_SENT_MESSAGE Message;
    BOOL DoCallBack = TRUE;

    if (!(Window = UserGetWindowObject(hWnd)))
    {
        TRACE("SendMessageWithCallBack: Invalid handle 0x%p\n",hWnd);
        return FALSE;
    }

    UserRefObjectCo(Window, &Ref);

    if (Window->state & WNDS_DESTROYED)
    {
        /* FIXME: last error? */
        ERR("Attempted to send message to window %p that is being destroyed\n", hWnd);
        goto Cleanup; // Return FALSE
    }

    Win32Thread = PsGetCurrentThreadWin32Thread();

    if (Win32Thread == NULL || Win32Thread->TIF_flags & TIF_INCLEANUP)
        goto Cleanup; // Return FALSE

    ptiSendTo = IntSendTo(Window, Win32Thread, Msg);

    if (Msg & 0x80000000 &&
        !ptiSendTo)
    {
        if (Win32Thread->TIF_flags & TIF_INCLEANUP)
            goto Cleanup; // Return FALSE

        TRACE("SMWCB: Internal Message\n");
        Result = (ULONG_PTR)handle_internal_message(Window, Msg, wParam, lParam);
        if (uResult) *uResult = Result;
        Ret = TRUE;
        goto Cleanup;
    }

    /* See if this message type is present in the table */
    MsgMemoryEntry = FindMsgMemory(Msg);
    if (NULL == MsgMemoryEntry)
    {
        lParamBufferSize = -1;
    }
    else
    {
        lParamBufferSize = MsgMemorySize(MsgMemoryEntry, wParam, lParam);
        if (!lParamBufferSize) lParamBufferSize = -1;
    }

    /* The copy of the setting record that a message for another thread keeps until that thread dispatches it is
       bounded (MSG_POWER_ASYNC_MAX_DATA, MSG_POWER_ASYNC_MAX_PENDING above); lParam is the kernel copy here */
    if (ptiSendTo && lParam && IntIsPowerSettingMessage(Msg, wParam))
    {
        ULONG Pending = 0;
        PLIST_ENTRY Entry;

        if (((MSG_POWER_SETTING_HDR *)lParam)->DataLength > MSG_POWER_ASYNC_MAX_DATA)
        {
            EngSetLastError(ERROR_NOT_ENOUGH_QUOTA);
            goto Cleanup; // Return FALSE
        }
        for (Entry = ptiSendTo->SentMessagesListHead.Flink;
             Entry != &ptiSendTo->SentMessagesListHead;
             Entry = Entry->Flink)
        {
            PUSER_SENT_MESSAGE Held = CONTAINING_RECORD(Entry, USER_SENT_MESSAGE, ListEntry);

            if (Held->HasPackedLParam &&
                IntIsPowerSettingMessage(Held->Msg.message, Held->Msg.wParam) &&
                ++Pending >= MSG_POWER_ASYNC_MAX_PENDING)
            {
                EngSetLastError(ERROR_NOT_ENOUGH_QUOTA);
                goto Cleanup; // Return FALSE
            }
        }
    }

    if (!NT_SUCCESS(PackParam(&lParamPacked, Msg, wParam, lParam, !!ptiSendTo)))
    {
        ERR("Failed to pack message parameters\n");
        goto Cleanup; // Return FALSE
    }

    /* If it can be sent now, then send it. */
    if (!ptiSendTo)
    {
        if (Win32Thread->TIF_flags & TIF_INCLEANUP)
        {
            UnpackParam(lParamPacked, Msg, wParam, lParam, FALSE);
            /* Never send messages to exiting threads */
            goto Cleanup; // Return FALSE
        }

        IntCallWndProc(Window, hWnd, Msg, wParam, lParam);

        /* The hook procedure can have destroyed the window: its procedure is not called */
        if (Window->state & WNDS_DESTROYED)
        {
            UnpackParam(lParamPacked, Msg, wParam, lParam, FALSE);
            goto Cleanup; // Return FALSE
        }

        if (Window->state & WNDS_SERVERSIDEWINDOWPROC)
        {
           TRACE("SMWCB: Server Side Window Procedure\n");
           switch(Window->fnid)
           {
              case FNID_DESKTOP:
                DoCallBack = !DesktopWindowProc(Window, Msg, wParam, lParamPacked, (LRESULT*)&Result);
                break;
              case FNID_MESSAGEWND:
                DoCallBack = !UserMessageWindowProc(Window, Msg, wParam, lParam, (LRESULT*)&Result);
                break;
              case FNID_MENU:
                DoCallBack = !PopupMenuWndProc(Window, Msg, wParam, lParam, (LRESULT*)&Result);
                break;
           }
        }

        if (DoCallBack)
        Result = (ULONG_PTR)co_IntCallWindowProc(Window->lpfnWndProc,
                                                 !Window->Unicode,
                                                 hWnd,
                                                 Msg,
                                                 wParam,
                                                 lParamPacked,
                                                 lParamBufferSize);
        if(uResult)
        {
            *uResult = Result;
        }

        IntCallWndProcRet(Window, hWnd, Msg, wParam, lParam, (LRESULT *)uResult);

        if (CompletionCallback)
        {
            co_IntCallSentMessageCallback(CompletionCallback,
                                          hWnd,
                                          Msg,
                                          CompletionCallbackContext,
                                          Result);
        }
    }

    if (!ptiSendTo)
    {
        if (!NT_SUCCESS(UnpackParam(lParamPacked, Msg, wParam, lParam, FALSE)))
        {
            ERR("Failed to unpack message parameters\n");
        }
        Ret = TRUE;
        goto Cleanup;
    }

    if(!(Message = AllocateUserMessage(FALSE)))
    {
        ERR("Failed to allocate message\n");
        /* The packed copy of lParam goes with the message that could not be made */
        if (lParamPacked != lParam)
            ExFreePool((PVOID)lParamPacked);
        goto Cleanup; // Return FALSE
    }

    Message->Msg.hwnd = hWnd;
    Message->Msg.message = Msg;
    Message->Msg.wParam = wParam;
    Message->Msg.lParam = lParamPacked;
    Message->pkCompletionEvent = NULL; // No event needed.
    Message->lResult = 0;
    Message->QS_Flags = 0;
    Message->ptiReceiver = ptiSendTo;
    Message->ptiSender = NULL;
    Message->ptiCallBackSender = Win32Thread;
    Message->CompletionCallback = CompletionCallback;
    Message->CompletionCallbackContext = CompletionCallbackContext;
    Message->HookMessage = MSQ_NORMAL;
    Message->HasPackedLParam = (lParamBufferSize > 0);
    Message->QS_Flags = QS_SENDMESSAGE;
    Message->flags = SMF_RECEIVERFREE;

    if (Msg & 0x80000000) // Higher priority event message!
        InsertHeadList(&ptiSendTo->SentMessagesListHead, &Message->ListEntry);
    else
        InsertTailList(&ptiSendTo->SentMessagesListHead, &Message->ListEntry);
    MsqWakeQueue(ptiSendTo, QS_SENDMESSAGE, TRUE);

    Ret = TRUE;

Cleanup:
    UserDerefObjectCo(Window);
    return Ret;
}

#if 0
/*
  This HACK function posts a message if the destination's message queue belongs to
  another thread, otherwise it sends the message. It does not support broadcast
  messages!
*/
LRESULT FASTCALL
co_IntPostOrSendMessage( HWND hWnd,
                         UINT Msg,
                         WPARAM wParam,
                         LPARAM lParam )
{
    ULONG_PTR Result;
    PTHREADINFO pti;
    PWND Window;

    if ( hWnd == HWND_BROADCAST )
    {
        return 0;
    }

    if(!(Window = UserGetWindowObject(hWnd)))
    {
        TRACE("PostOrSendMessage: Invalid handle 0x%p!\n",hWnd);
        return 0;
    }

    pti = PsGetCurrentThreadWin32Thread();

    if ( IntSendTo(Window, pti, Msg) &&
         FindMsgMemory(Msg) == 0 )
    {
        Result = UserPostMessage(hWnd, Msg, wParam, lParam);
    }
    else
    {
        if ( !co_IntSendMessageTimeoutSingle(hWnd, Msg, wParam, lParam, SMTO_NORMAL, 0, &Result) )
        {
            Result = 0;
        }
    }

    return (LRESULT)Result;
}
#endif

/* Messages whose wParam or lParam points to memory, besides those of g_MsgMemory: the standard controls (edit, list
   box, combo box, scroll bar) and a few WM_* messages. Sent within one process the pointer goes on as it is (one
   address space). Sent to a window of another process (SendMessage, SendMessageTimeout) the memory goes as a kernel
   copy (co_IntSendMarshalledMessage): read from the sender, handed to the receiver as its buffer, and what the
   window procedure writes goes back to the sender, bounded by the sender's buffer, while the sender still waits.
   The records are in the layout of this kernel; the 32-bit layer converts those whose layout differs for a 32-bit
   sender or receiver. What is not carried (MMK_REFUSE) is refused across processes when the pointer is not NULL
   (the receiver could not use the sender's address anyway).
   The results of a failure were measured on Windows 10 22H2: an unreadable or unwritable buffer fails the message
   with 0 and the last error unchanged, LB_GETTEXT / CB_GETLBTEXT / LB_GETSELITEMS with LB_ERR, and the two-pointer
   messages with 0 and ERROR_NOACCESS. */
#define MMK_FIXED    0   /* Size bytes */
#define MMK_STRING   1   /* in: a string and its terminator */
#define MMK_LBSTRING 2   /* in: a string if the list box / combo box has strings, else item data (a value) */
#define MMK_INTS     3   /* wParam INTs */
#define MMK_WCHARS   4   /* wParam characters */
#define MMK_GETLINE  5   /* EM_GETLINE: as many characters as the first WORD of the buffer says */
#define MMK_ITEMTEXT 6   /* LB_GETTEXT / CB_GETLBTEXT: the length is asked of the receiver first */
#define MMK_TWO      7   /* EM_GETSEL / SBM_GETRANGE / CB_GETEDITSEL: a DWORD at wParam and one at lParam */
#define MMK_REFUSE   8   /* an address the receiving process cannot use */
#define MMK_IMECONTROL 9 /* WM_IME_CONTROL: a record by wParam (IntImeControlSize), or none */
#define MMK_MDICREATE 10 /* WM_MDICREATE: an MDICREATESTRUCTW and its two strings (see IntMdiCreateOffset) */

#define MMF_LBERR    0x10 /* a failure gives LB_ERR (CB_ERR) */
#define MMF_KEEPSIZE 0x20 /* the record begins with its cbSize: it goes back as the record's size when the receiver
                             answered nonzero, else as the sender gave it (never as the receiver left it); the fields
                             after it go back (measured on Windows: CB_GETCOMBOBOXINFO) */
#define MMF_NULLDROP 0x40 /* with lParam NULL not delivered, 0 (measured on Windows) */

/* LB_GETTEXT / CB_GETLBTEXT: the longest item text that is copied, in characters (with its terminator) */
#define MMS_MAX_ITEMTEXT 0x8000

typedef struct _MSG_MARSHAL_ENTRY
{
    UINT Message;
    UCHAR Kind;
    UCHAR Flags;    /* MMS_FLAG_READ / MMS_FLAG_WRITE, MMF_LBERR */
    USHORT Size;    /* MMK_FIXED */
} MSG_MARSHAL_ENTRY, *PMSG_MARSHAL_ENTRY;

static const MSG_MARSHAL_ENTRY g_MsgMarshal[] =
{
    { WM_DEVMODECHANGE, MMK_STRING, MMS_FLAG_READ, 0 },
    { WM_DELETEITEM, MMK_FIXED, MMS_FLAG_READ | MMF_NULLDROP, sizeof(DELETEITEMSTRUCT) },
    { WM_COMPAREITEM, MMK_FIXED, MMS_FLAG_READ | MMF_NULLDROP, sizeof(COMPAREITEMSTRUCT) },
    { WM_GETDLGCODE, MMK_FIXED, MMS_FLAG_READ, sizeof(MSG) },
    { EM_GETSEL, MMK_TWO, MMS_FLAG_READWRITE, 0 },
    { EM_GETRECT, MMK_FIXED, MMS_FLAG_READWRITE, sizeof(RECT) },
    { EM_SETRECT, MMK_FIXED, MMS_FLAG_READ, sizeof(RECT) },
    { EM_SETRECTNP, MMK_FIXED, MMS_FLAG_READ, sizeof(RECT) },
    { EM_REPLACESEL, MMK_STRING, MMS_FLAG_READ, 0 },
    { EM_GETLINE, MMK_GETLINE, MMS_FLAG_READWRITE, 0 },
    { EM_SETTABSTOPS, MMK_INTS, MMS_FLAG_READ, 0 },
    /* EM_SETWORDBREAKPROC (a code address): IntXprocAddressRefused decides it on every path */
    { SBM_GETRANGE, MMK_TWO, MMS_FLAG_READWRITE, 0 },
    { SBM_SETSCROLLINFO, MMK_FIXED, MMS_FLAG_READ, sizeof(SCROLLINFO) },
    { SBM_GETSCROLLINFO, MMK_FIXED, MMS_FLAG_READWRITE, sizeof(SCROLLINFO) },
    { SBM_GETSCROLLBARINFO, MMK_FIXED, MMS_FLAG_READWRITE, sizeof(SCROLLBARINFO) },
    { WM_MENUGETOBJECT, MMK_FIXED, MMS_FLAG_READ | MMF_NULLDROP, sizeof(MENUGETOBJECTINFO) },
    { CB_GETEDITSEL, MMK_TWO, MMS_FLAG_READWRITE, 0 },
    { CB_ADDSTRING, MMK_LBSTRING, MMS_FLAG_READ, 0 },
    { CB_DIR, MMK_STRING, MMS_FLAG_READ, 0 },
    { CB_GETLBTEXT, MMK_ITEMTEXT, MMS_FLAG_WRITE | MMF_LBERR, 0 },
    { CB_INSERTSTRING, MMK_LBSTRING, MMS_FLAG_READ, 0 },
    { CB_FINDSTRING, MMK_LBSTRING, MMS_FLAG_READ, 0 },
    { CB_SELECTSTRING, MMK_LBSTRING, MMS_FLAG_READ, 0 },
    { CB_GETDROPPEDCONTROLRECT, MMK_FIXED, MMS_FLAG_READWRITE, sizeof(RECT) },
    { CB_FINDSTRINGEXACT, MMK_LBSTRING, MMS_FLAG_READ, 0 },
    { CB_GETCOMBOBOXINFO, MMK_FIXED, MMS_FLAG_READWRITE | MMF_KEEPSIZE, sizeof(COMBOBOXINFO) },
    { LB_ADDSTRING, MMK_LBSTRING, MMS_FLAG_READ, 0 },
    { LB_INSERTSTRING, MMK_LBSTRING, MMS_FLAG_READ, 0 },
    { LB_GETTEXT, MMK_ITEMTEXT, MMS_FLAG_WRITE | MMF_LBERR, 0 },
    { LB_SELECTSTRING, MMK_LBSTRING, MMS_FLAG_READ, 0 },
    { LB_DIR, MMK_STRING, MMS_FLAG_READ, 0 },
    { LB_FINDSTRING, MMK_LBSTRING, MMS_FLAG_READ, 0 },
    { LB_GETSELITEMS, MMK_INTS, MMS_FLAG_WRITE | MMF_LBERR, 0 },
    { LB_SETTABSTOPS, MMK_INTS, MMS_FLAG_READ, 0 },
    { LB_ADDFILE, MMK_STRING, MMS_FLAG_READ, 0 },
    { LB_GETITEMRECT, MMK_FIXED, MMS_FLAG_READWRITE, sizeof(RECT) },
    { LB_FINDSTRINGEXACT, MMK_LBSTRING, MMS_FLAG_READ, 0 },
    /* a program of the same bitness only (measured on Windows 10); the other bitness gets 0 and no error */
    { WM_MDICREATE, MMK_MDICREATE, MMS_FLAG_READ | MMF_NULLDROP, 0 },
    { WM_MDIGETACTIVE, MMK_FIXED, MMS_FLAG_READWRITE, sizeof(BOOL) },
    { WM_DROPOBJECT, MMK_FIXED, MMS_FLAG_READ | MMF_NULLDROP, sizeof(DROPSTRUCT) },
    { WM_QUERYDROPOBJECT, MMK_FIXED, MMS_FLAG_READ | MMF_NULLDROP, sizeof(DROPSTRUCT) },
    /* Windows hands the sender's address on (measured); IntXprocAddressRefused refuses it on every path */
    { WM_BEGINDRAG, MMK_REFUSE, 0, 0 },
    { WM_DRAGLOOP, MMK_FIXED, MMS_FLAG_READ | MMF_NULLDROP, sizeof(DROPSTRUCT) },
    { WM_DRAGSELECT, MMK_FIXED, MMS_FLAG_READ | MMF_NULLDROP, sizeof(DROPSTRUCT) },
    { WM_DRAGMOVE, MMK_FIXED, MMS_FLAG_READ | MMF_NULLDROP, sizeof(DROPSTRUCT) },
    { MSG_WM_DPICHANGED, MMK_FIXED, MMS_FLAG_READ, sizeof(RECT) },
    { MSG_WM_GETDPISCALEDSIZE, MMK_FIXED, MMS_FLAG_READWRITE, sizeof(SIZE) },
    { WM_ASKCBFORMATNAME, MMK_WCHARS, MMS_FLAG_READWRITE, 0 },
    { WM_GETTITLEBARINFOEX, MMK_FIXED, MMS_FLAG_READWRITE, MSG_TITLEBARINFOEX_SIZE },
    { WM_IME_CONTROL, MMK_IMECONTROL, MMS_FLAG_READ | MMF_NULLDROP, 0 },
    /* Windows hands the sender's address on, nothing comes back (measured, every IMR_ command);
       IntXprocAddressRefused refuses it on every path */
    { WM_IME_REQUEST, MMK_REFUSE, 0, 0 },
};

/* WM_IME_CONTROL to a window of another process, as measured on Windows 10 22H2 (all four bitness pairs): the
   record of an IMC_SET* command goes in (no write-back, the result as the receiver gave it); an IMC_GET* command
   gives the receiver a buffer of its own and the sender 0 (nothing comes back); either with lParam NULL is not
   delivered (0, the last error unchanged). The other commands take no memory. The records have one layout for
   32-bit and 64-bit; IMC_*COMPOSITIONFONT carries a LOGFONTW (on Windows user32 converts the LOGFONTA of an ANSI
   sender, ours does not yet). 0: no record. */
static SIZE_T
IntImeControlSize(WPARAM wParam)
{
    switch (wParam)
    {
    case IMC_GETCANDIDATEPOS:
    case IMC_SETCANDIDATEPOS:
        return sizeof(CANDIDATEFORM);
    case IMC_GETCOMPOSITIONFONT:
    case IMC_SETCOMPOSITIONFONT:
        return sizeof(LOGFONTW);
    case IMC_GETCOMPOSITIONWINDOW:
    case IMC_SETCOMPOSITIONWINDOW:
        return sizeof(COMPOSITIONFORM);
    }
    return 0;
}

static const MSG_MARSHAL_ENTRY *
IntFindMsgMarshal(UINT Msg)
{
    ULONG i;

    for (i = 0; i < ARRAYSIZE(g_MsgMarshal); i++)
    {
        if (g_MsgMarshal[i].Message == Msg)
            return &g_MsgMarshal[i];
    }
    return NULL;
}

/* TRUE when the message carries memory to marshal: a pointer that is not NULL (a list box / combo box without
   strings takes item data, a value, in the string messages) */
static BOOL
IntMsgMarshalHasPointer(const MSG_MARSHAL_ENTRY *Entry, PWND Window, WPARAM wParam, LPARAM lParam)
{
    switch (Entry->Kind)
    {
    case MMK_TWO:
        return wParam || lParam;
    case MMK_IMECONTROL:
        /* to one window also with lParam NULL: that is not delivered (MMF_NULLDROP) */
        return IntImeControlSize(wParam) && (lParam || Window);
    case MMK_LBSTRING:
        if (!lParam)
            return FALSE;
        if (!Window)
            return TRUE;
        if (Entry->Message >= CB_GETEDITSEL && Entry->Message <= CB_MSGMAX)
            return !(Window->style & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) || (Window->style & CBS_HASSTRINGS);
        return !(Window->style & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE)) || (Window->style & LBS_HASSTRINGS);
    default:
        /* to one window also with lParam NULL when that is not delivered (MMF_NULLDROP) */
        return lParam != 0 || (Window && (Entry->Flags & MMF_NULLDROP));
    }
}

/* The strings of a WM_MDICREATE record go behind it in the copy; szClass and szTitle of the copy are the offset
   of the string from the start of the copy with this bit set (a class given as an atom, and a NULL title, stay as
   they are). The receiver's user32 turns the offsets into addresses of its own copy. */
#define MDICREATE_OFFSET_FLAG 0x40000000
#define MDICREATE_MAX_CLASS   (256 * sizeof(WCHAR))
/* the whole copy stays within what a callback carries on the stack of the receiver (no offsets in a larger block are turned into
   addresses) */
#define MDICREATE_MAX_COPY    16384

/* TRUE when the window belongs to a program of the other bitness than the caller (a 32-bit program of a 64-bit system
   and a 64-bit one never share a record layout) */
static BOOL
IntOtherBitness(HWND hWnd)
{
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    PWND Receiver = ValidateHwndNoErr(hWnd);

    return Receiver && Receiver->head.pti && Receiver->head.pti->ppi->peProcess &&
           (Receiver->head.pti->ppi->peProcess->Wow64Process != NULL) != (PsGetCurrentProcess()->Wow64Process != NULL);
#else
    return FALSE;
#endif
}

/* A message of g_MsgMarshal with memory, from the caller of NtUserMessageCall to a window of another process, or a
   broadcast of one whose memory is only read. lParam / wParam are the caller's addresses. */
static LRESULT FASTCALL
co_IntSendMarshalledMessage(HWND hWnd,
                            const MSG_MARSHAL_ENTRY *Entry,
                            UINT Msg,
                            WPARAM wParam,
                            LPARAM lParam,
                            PDOSENDMESSAGE dsm)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    LRESULT Failed = (Entry->Flags & MMF_LBERR) ? LB_ERR : 0;
    PVOID User = (PVOID)lParam;
    PVOID Buffer = NULL;
    SIZE_T Size = 0, Back = 0;
    ULONG_PTR Result = 0, Length = 0;
    WORD Capacity = 0;
    BOOL Sent = FALSE, Write = !!(Entry->Flags & MMS_FLAG_WRITE), ImeSet = FALSE, ImeGetResult = TRUE;
    NTSTATUS Status = STATUS_SUCCESS;
    USER_HELD_POOL_ENTRY Held;
    USER_MSG_MARSHAL Marshal;
    PMSG_TWO_DWORDS Two;
    MDICREATESTRUCTW MdiCs = { 0 };
    SIZE_T MdiClassSize = 0, MdiTitleSize = 0;

    if (Entry->Kind == MMK_REFUSE)
    {
        /* As Windows does with the records it does not carry across processes (WM_NOTIFY, WM_CREATE) */
        TRACE("Message 0x%x with a record refused for a window of another process\n", Msg);
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Fail;
    }
    if (Entry->Kind == MMK_MDICREATE && IntOtherBitness(hWnd))
    {
        /* 0 and the last error as it was (measured on Windows 10) */
        TRACE("WM_MDICREATE to a program of the other bitness not sent\n");
        goto Fail;
    }
    if ((Entry->Flags & MMF_NULLDROP) && !lParam)
    {
        /* not delivered, 0 */
        Sent = TRUE;
        goto Done;
    }
    if (Entry->Kind == MMK_IMECONTROL)
    {
        ImeSet = (wParam == IMC_SETCANDIDATEPOS || wParam == IMC_SETCOMPOSITIONFONT ||
                  wParam == IMC_SETCOMPOSITIONWINDOW);
        /* IMC_GET*: the sender gets 0 (measured on Windows; between two 32-bit processes of a 64-bit system Windows
           passes the receiver's result on, not reproduced) */
        ImeGetResult = ImeSet;
    }

    if (Entry->Kind == MMK_ITEMTEXT)
    {
        /* The receiver says how long the text is (LB_ERR: no such item, nothing is copied) */
        UINT LengthMsg = (Msg == LB_GETTEXT) ? LB_GETTEXTLEN : CB_GETLBTEXTLEN;

        if (!co_IntSendMessageTimeout(hWnd, LengthMsg, wParam, 0, dsm ? dsm->uFlags : SMTO_NORMAL,
                                      dsm ? dsm->uTimeout : 0, &Length))
        {
            goto Fail;
        }
        if ((LRESULT)Length < 0)
        {
            Result = Length;
            Sent = TRUE;
            goto Done;
        }
        if (Length >= MMS_MAX_ITEMTEXT)
            goto Fail;
        Size = (Length + 1) * sizeof(WCHAR);
    }

    _SEH2_TRY
    {
        switch (Entry->Kind)
        {
        case MMK_FIXED:
            Size = Entry->Size;
            ProbeForRead(User, Size, 1);
            if (Write)
                ProbeForWrite(User, Size, 1);
            break;
        case MMK_STRING:
        case MMK_LBSTRING:
            Size = IntUserStringSize(User);
            if (!Size)
                Status = STATUS_INVALID_BUFFER_SIZE;
            break;
        case MMK_INTS:
        case MMK_WCHARS:
        {
            SIZE_T Unit = (Entry->Kind == MMK_INTS) ? sizeof(INT) : sizeof(WCHAR);
            if (wParam > MMS_MAX_COPY / Unit)
            {
                Status = STATUS_INVALID_BUFFER_SIZE;
                break;
            }
            Size = wParam * Unit;
            if (Entry->Flags & MMS_FLAG_READ)
                ProbeForRead(User, Size, 1);
            if (Write)
                ProbeForWrite(User, Size, 1);
            break;
        }
        case MMK_GETLINE:
            ProbeForRead(User, sizeof(WORD), 1);
            Capacity = *(PWORD)User;
            Size = max(Capacity, 1) * sizeof(WCHAR);
            ProbeForWrite(User, Size, 1);
            break;
        case MMK_ITEMTEXT:
            ProbeForWrite(User, Size, 1);
            break;
        case MMK_IMECONTROL:
            /* an IMC_GET* buffer is not read: the receiver gets a zeroed one */
            Size = IntImeControlSize(wParam);
            if (ImeSet)
                ProbeForRead(User, Size, 1);
            break;
        case MMK_MDICREATE:
            /* the record and each string are read once here; the copy below uses these values */
            ProbeForRead(User, sizeof(MDICREATESTRUCTW), 1);
            RtlCopyMemory(&MdiCs, User, sizeof(MdiCs));
            if (!IS_INTRESOURCE(MdiCs.szClass))
            {
                /* each string is measured against what is left of the copy: no scan runs past the cap, and a string
                   that does not fit fails (it is not cut) */
                MdiClassSize = IntUserStringSizeMax(MdiCs.szClass, MDICREATE_MAX_CLASS);
                if (!MdiClassSize)
                    Status = STATUS_INVALID_BUFFER_SIZE;
            }
            if (NT_SUCCESS(Status) && MdiCs.szTitle)
            {
                MdiTitleSize = IntUserStringSizeMax(MdiCs.szTitle,
                                                    MDICREATE_MAX_COPY - sizeof(MDICREATESTRUCTW) - MdiClassSize);
                if (!MdiTitleSize)
                    Status = STATUS_INVALID_BUFFER_SIZE;
            }
            Size = sizeof(MDICREATESTRUCTW) + MdiClassSize + MdiTitleSize;
            if (NT_SUCCESS(Status) && Size > MDICREATE_MAX_COPY)
                Status = STATUS_INVALID_BUFFER_SIZE;
            break;
        case MMK_TWO:
            Size = sizeof(MSG_TWO_DWORDS);
            if (wParam)
                ProbeForWrite((PVOID)wParam, sizeof(DWORD), 1);
            if (lParam)
                ProbeForWrite(User, sizeof(DWORD), 1);
            break;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (NT_SUCCESS(Status) && !Size && (Entry->Kind == MMK_INTS || Entry->Kind == MMK_WCHARS))
    {
        /* A count of 0 (EM_SETTABSTOPS with the default tab stops): nothing to carry */
        Sent = co_IntSendMessageTimeout(hWnd, Msg, wParam, 0, dsm ? dsm->uFlags : SMTO_NORMAL,
                                        dsm ? dsm->uTimeout : 0, &Result);
        goto Done;
    }
    if (!NT_SUCCESS(Status) || !Size)
    {
        TRACE("Message 0x%x for a window of another process not sent: its buffer cannot be copied (0x%lx)\n",
              Msg, Status);
        if (Entry->Kind == MMK_TWO)
            EngSetLastError(ERROR_NOACCESS);
        goto Fail;
    }

    /* (zeroed: a buffer the receiver only fills goes back only as far as its result says) */
    Buffer = ExAllocatePoolZero(PagedPool, Size, TAG_MSG);
    if (!Buffer)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Fail;
    }
    /* Held across the send: the thread can end while it waits */
    UserHoldPoolCo(Buffer, TAG_MSG, &Held);

    _SEH2_TRY
    {
        switch (Entry->Kind)
        {
        case MMK_TWO:
            Two = Buffer;
            if (wParam)
            {
                Two->First = *(PDWORD)wParam;
                Two->Present |= MSG_TWO_FIRST;
            }
            if (lParam)
            {
                Two->Second = *(PDWORD)User;
                Two->Present |= MSG_TWO_SECOND;
            }
            break;
        case MMK_ITEMTEXT:
            break;
        case MMK_MDICREATE:
        {
            PUCHAR Tail = (PUCHAR)Buffer + sizeof(MDICREATESTRUCTW);

            RtlCopyMemory(Buffer, &MdiCs, sizeof(MdiCs));
            if (MdiClassSize)
            {
                RtlCopyMemory(Tail, MdiCs.szClass, MdiClassSize);
                ((PWCHAR)Tail)[MdiClassSize / sizeof(WCHAR) - 1] = UNICODE_NULL;
                ((MDICREATESTRUCTW *)Buffer)->szClass = (LPCWSTR)(ULONG_PTR)(MDICREATE_OFFSET_FLAG | (Tail - (PUCHAR)Buffer));
                Tail += MdiClassSize;
            }
            if (MdiTitleSize)
            {
                RtlCopyMemory(Tail, MdiCs.szTitle, MdiTitleSize);
                ((PWCHAR)Tail)[MdiTitleSize / sizeof(WCHAR) - 1] = UNICODE_NULL;
                ((MDICREATESTRUCTW *)Buffer)->szTitle = (LPCWSTR)(ULONG_PTR)(MDICREATE_OFFSET_FLAG | (Tail - (PUCHAR)Buffer));
            }
            break;
        }
        case MMK_IMECONTROL:
            if (ImeSet)
                RtlCopyMemory(Buffer, User, Size);
            break;
        case MMK_INTS:
            if (Entry->Flags & MMS_FLAG_READ)
                RtlCopyMemory(Buffer, User, Size);
            break;
        default:
            RtlCopyMemory(Buffer, User, Size);
            break;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
    {
        if (Entry->Kind == MMK_TWO)
            EngSetLastError(ERROR_NOACCESS);
        UserFreePoolCo(&Held);
        goto Fail;
    }

    /* What the caller can change under us is set again in the copy */
    if (Entry->Kind == MMK_STRING || Entry->Kind == MMK_LBSTRING)
        ((PWCHAR)Buffer)[Size / sizeof(WCHAR) - 1] = UNICODE_NULL;
    else if (Entry->Kind == MMK_GETLINE)
        *(PWORD)Buffer = Capacity;

    Marshal.pPrevious = pti->pMsgMarshal;
    Marshal.Msg = Msg;
    Marshal.lParam = (LPARAM)Buffer;
    Marshal.Size = Size;
    Marshal.Write = Write;
    pti->pMsgMarshal = &Marshal;
    /* The two-pointer messages: the receiver's user32 points wParam and lParam into the record */
    Sent = co_IntSendMessageTimeout(hWnd, Msg, (Entry->Kind == MMK_TWO) ? 0 : wParam, (LPARAM)Buffer,
                                    dsm ? dsm->uFlags : SMTO_NORMAL, dsm ? dsm->uTimeout : 0, &Result);
    pti->pMsgMarshal = Marshal.pPrevious;
    if (!ImeGetResult)
        Result = 0;

    /* Back to the caller: what the window procedure wrote, never more than the caller's buffer */
    if (Sent && Write)
    {
        switch (Entry->Kind)
        {
        case MMK_INTS:
            /* the whole buffer, zero after the items the receiver wrote (measured on Windows: LB_GETSELITEMS
               of 8 with 3 selected changes all 8 to 1, 3, 5, 0, 0, 0, 0, 0) */
            if ((LRESULT)Result >= 0)
                Back = Size;
            break;
        case MMK_GETLINE:
            /* the characters copied, and a terminator after them when the buffer has room for it (measured on
               Windows across processes; the edit control itself writes no terminator) */
            if ((LRESULT)Result >= 0)
            {
                SIZE_T Chars = min((SIZE_T)Result, (SIZE_T)Capacity);

                if (Chars < Capacity)
                    ((PWCHAR)Buffer)[Chars++] = UNICODE_NULL;
                Back = Chars * sizeof(WCHAR);
            }
            break;
        case MMK_ITEMTEXT:
            /* the text and its terminator, as Windows copies (the result counts characters) */
            if ((LRESULT)Result >= 0)
                Back = min((SIZE_T)Result + 1, (SIZE_T)Length + 1) * sizeof(WCHAR);
            break;
        default:
            Back = Size;
            break;
        }

        _SEH2_TRY
        {
            if (Entry->Kind == MMK_TWO)
            {
                Two = Buffer;
                if (wParam)
                {
                    ProbeForWrite((PVOID)wParam, sizeof(DWORD), 1);
                    *(PDWORD)wParam = Two->First;
                }
                if (lParam)
                {
                    ProbeForWrite(User, sizeof(DWORD), 1);
                    *(PDWORD)User = Two->Second;
                }
            }
            else if ((Entry->Flags & MMF_KEEPSIZE) && Back > sizeof(DWORD))
            {
                /* the fields after cbSize, and cbSize as the record's size when the receiver answered */
                ProbeForWrite(User, Back, 1);
                RtlCopyMemory((PUCHAR)User + sizeof(DWORD), (PUCHAR)Buffer + sizeof(DWORD), Back - sizeof(DWORD));
                if (Result)
                    *(PDWORD)User = (DWORD)Size;
            }
            else if (Back && !(Entry->Flags & MMF_KEEPSIZE))
            {
                ProbeForWrite(User, Back, 1);
                RtlCopyMemory(User, Buffer, Back);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ERR("The buffer of message 0x%x cannot take the result any more\n", Msg);
        }
        _SEH2_END;
    }
    UserFreePoolCo(&Held);

Done:
    if (dsm)
    {
        dsm->Result = Result;
        return Sent;
    }
    return Sent ? (LRESULT)Result : 0;

Fail:
    if (dsm)
    {
        dsm->Result = Failed;
        return Failed;
    }
    return Failed;
}

/* A message of g_MsgMarshal that the kernel itself sends with the caller's record (GetComboBoxInfo of a combo box
   that is not the system's: CB_GETCOMBOBOXINFO), to a window of this process or of another: always as a kernel copy,
   so that the window procedure gets the record in its own layout (the 32-bit layer converts it for a 32-bit window
   procedure) and never the caller's address. lParam is the caller's address. */
LRESULT FASTCALL
co_IntSendMessageWithRecord(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    const MSG_MARSHAL_ENTRY *Entry = IntFindMsgMarshal(Msg);

    ASSERT(Entry && Entry->Kind == MMK_FIXED);
    if (!Entry)
        return 0;
    return co_IntSendMarshalledMessage(hWnd, Entry, Msg, wParam, lParam, NULL);
}

/* The query loop of BroadcastSystemMessage sends to each window itself: a message of g_MsgMarshal with memory goes
   to all of them as one kernel copy when the memory is only read (MMK_FIXED, MMK_STRING), as a HWND_BROADCAST send
   does, and is refused otherwise. Ansi: the string is the caller's ANSI string; the receivers get it in Unicode.
   On success *Copy is the lParam to send and the descriptor is set on this thread until IntMsgMarshalBroadcastEnd. */
static BOOL
IntMsgMarshalBroadcastBegin(_In_ const MSG_MARSHAL_ENTRY *Entry,
                            _In_ UINT Msg,
                            _In_ LPARAM lParam,
                            _In_ BOOL Ansi,
                            _Out_ PUSER_MSG_MARSHAL Marshal,
                            _Out_ PUSER_HELD_POOL_ENTRY Held,
                            _Out_ LPARAM *Copy)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PVOID User = (PVOID)lParam, Buffer;
    SIZE_T Size = 0, Bytes = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    if ((Entry->Kind != MMK_FIXED && Entry->Kind != MMK_STRING) || (Entry->Flags & MMS_FLAG_WRITE))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    _SEH2_TRY
    {
        if (Entry->Kind == MMK_FIXED)
        {
            Size = Entry->Size;
            ProbeForRead(User, Size, 1);
        }
        else if (Ansi)
        {
            /* as IntUserStringSize: the scan stops at the end of user mode */
            ProbeForRead(User, 1, 1);
            Bytes = strnlen(User, MMS_MAX_COPY / sizeof(WCHAR));
            if (Bytes < MMS_MAX_COPY / sizeof(WCHAR))
            {
                ProbeForRead(User, Bytes + 1, 1);
                Size = (Bytes + 1) * sizeof(WCHAR);
            }
        }
        else
        {
            Size = IntUserStringSize(User);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status) || !Size)
        return FALSE;

    Buffer = ExAllocatePoolZero(PagedPool, Size, TAG_MSG);
    if (!Buffer)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    UserHoldPoolCo(Buffer, TAG_MSG, Held);
    _SEH2_TRY
    {
        if (Entry->Kind == MMK_STRING && Ansi)
            Status = RtlMultiByteToUnicodeN(Buffer, (ULONG)(Size - sizeof(WCHAR)), NULL, User, (ULONG)Bytes);
        else
            RtlCopyMemory(Buffer, User, Size);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
    {
        UserFreePoolCo(Held);
        return FALSE;
    }
    /* what the caller can change under us is set again in the copy */
    if (Entry->Kind == MMK_STRING)
        ((PWCHAR)Buffer)[Size / sizeof(WCHAR) - 1] = UNICODE_NULL;

    Marshal->pPrevious = pti->pMsgMarshal;
    Marshal->Msg = Msg;
    Marshal->lParam = (LPARAM)Buffer;
    Marshal->Size = Size;
    Marshal->Write = FALSE;
    pti->pMsgMarshal = Marshal;
    *Copy = (LPARAM)Buffer;
    return TRUE;
}

static VOID
IntMsgMarshalBroadcastEnd(_In_ PUSER_MSG_MARSHAL Marshal, _Inout_ PUSER_HELD_POOL_ENTRY Held)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    pti->pMsgMarshal = Marshal->pPrevious;
    UserFreePoolCo(Held);
}

static LRESULT FASTCALL
co_IntDoSendMessage( HWND hWnd,
                     UINT Msg,
                     WPARAM wParam,
                     LPARAM lParam,
                     PDOSENDMESSAGE dsm)
{
    LRESULT Result = TRUE;
    PWND Window = NULL;
    const MSG_MARSHAL_ENTRY *Marshal = IntFindMsgMarshal(Msg);

    /* lParam of a message with a buffer is a kernel buffer here: NtUserMessageCall copied the caller's
       (IntCaptureUserMsgLParam) and holds the copy across the send */
    if (hWnd != HWND_BROADCAST && hWnd != HWND_TOPMOST)
    {
        Window = UserGetWindowObject(hWnd);
        if ( !Window )
        {
            return 0;
        }
        if (IntRefuseXprocMessage(hWnd, Msg, wParam, lParam, XPROC_SEND, NULL))
        {
            return 0;
        }
        /* A control message with memory for a window of another process: a kernel copy goes, never the
           caller's address */
        if (Marshal && Window->head.pti->ppi != PsGetCurrentProcessWin32Process() &&
            IntMsgMarshalHasPointer(Marshal, Window, wParam, lParam))
        {
            return co_IntSendMarshalledMessage(hWnd, Marshal, Msg, wParam, lParam, dsm);
        }
    }
    else if (IntRefuseXprocMessage(hWnd, Msg, wParam, lParam, XPROC_SEND, NULL))
    {
        if (dsm)
            dsm->Result = 0;
        return 0;
    }
    else if (Marshal && IntMsgMarshalHasPointer(Marshal, NULL, wParam, lParam))
    {
        /* A broadcast reaches windows of other processes: a buffer that is only read goes to all of them as one
           kernel copy; one that the receivers fill or that needs a receiver's answer first cannot */
        if ((Marshal->Kind == MMK_FIXED || Marshal->Kind == MMK_STRING) && !(Marshal->Flags & MMS_FLAG_WRITE))
            return co_IntSendMarshalledMessage(hWnd, Marshal, Msg, wParam, lParam, dsm);
        EngSetLastError(ERROR_ACCESS_DENIED);
        if (dsm)
            dsm->Result = 0;
        return 0;
    }

    /* Check for an exiting window. */
    if (Window && Window->state & WNDS_DESTROYED)
    {
        ERR("co_IntDoSendMessage Window Exiting!\n");
    }

    if (!dsm)
    {
       Result = co_IntSendMessage(hWnd, Msg, wParam, lParam);
    }
    else
    {
       Result = co_IntSendMessageTimeout(hWnd, Msg, wParam, lParam, dsm->uFlags, dsm->uTimeout, &dsm->Result);
    }

    return (LRESULT)Result;
}

BOOL FASTCALL
UserSendNotifyMessage( HWND hWnd,
                       UINT Msg,
                       WPARAM wParam,
                       LPARAM lParam )
{
    BOOL Ret = TRUE;

    if (is_pointer_message(Msg, wParam))
    {
        EngSetLastError(ERROR_MESSAGE_SYNC_ONLY );
        return FALSE;
    }

    // Basicly the same as IntPostOrSendMessage
    if (hWnd == HWND_BROADCAST) // Handle Broadcast
    {
        HWND *List;
        PWND DesktopWindow;
        ULONG i;

        DesktopWindow = UserGetThreadDesktopWindow();
        List = IntWinListChildren(DesktopWindow);

        if (List != NULL)
        {
            USER_HELD_POOL_ENTRY HeldList;

            /* A window of this thread gets the message at once (a callback): the list goes with the thread
               if it ends there */
            UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);
            UserSendNotifyMessage(UserHMGetHandle(DesktopWindow), Msg, wParam, lParam);
            for (i = 0; List[i]; i++)
            {
               PWND pwnd = UserGetWindowObject(List[i]);
               if (!pwnd) continue;

               if ( pwnd->fnid == FNID_MENU ||
                    pwnd->pcls->atomClassName == gpsi->atomSysClass[ICLS_SWITCH] )
                  continue;

               Ret = UserSendNotifyMessage(List[i], Msg, wParam, lParam);
            }
            UserFreePoolCo(&HeldList);
        }
    }
    else
    {
        Ret = co_IntSendMessageNoWait( hWnd, Msg, wParam, lParam);
    }
    return Ret;
}


DWORD APIENTRY
IntGetQueueStatus(DWORD Changes)
{
    PTHREADINFO pti;
    DWORD Result;

    pti = PsGetCurrentThreadWin32Thread();
// wine:
    Changes &= (QS_ALLINPUT|QS_ALLPOSTMESSAGE|QS_SMRESULT);

    /* High word, types of messages currently in the queue.
       Low  word, types of messages that have been added to the queue and that
                  are still in the queue
     */
    Result = MAKELONG(pti->pcti->fsChangeBits & Changes, pti->pcti->fsWakeBits & Changes);

    pti->pcti->fsChangeBits &= ~Changes;

    return Result;
}

BOOL APIENTRY
IntInitMessagePumpHook(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (pti->pcti)
    {
        pti->pcti->dwcPumpHook++;
        return TRUE;
    }
    return FALSE;
}

BOOL APIENTRY
IntUninitMessagePumpHook(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (pti->pcti)
    {
        if (pti->pcti->dwcPumpHook <= 0)
        {
            return FALSE;
        }
        pti->pcti->dwcPumpHook--;
        return TRUE;
    }
    return FALSE;
}

BOOL FASTCALL
IntCallMsgFilter(LPMSG lpmsg, INT code)
{
    BOOL Ret;

    Ret = co_HOOK_CallHooks(WH_SYSMSGFILTER, code, 0, (LPARAM)lpmsg);
    if (!Ret)
        Ret = co_HOOK_CallHooks(WH_MSGFILTER, code, 0, (LPARAM)lpmsg);

    return Ret;
}

/** Functions ******************************************************************/

BOOL
APIENTRY
NtUserDragDetect(
   HWND hWnd,
   POINT pt) // Just like the User call.
{
    MSG msg;
    RECT rect;
    ULONG wDragWidth, wDragHeight;
    BOOL Ret = FALSE;

    TRACE("Enter NtUserDragDetect(%p)\n", hWnd);
    UserEnterExclusive();

    /* The drag is followed while the left button is down; with the button up there is nothing to follow.
       The button counts as down when the input has it down (a button that was just pressed is not in this
       thread's queue yet) or when this thread's queue has not yet processed its release. */
    if (!(UserGetKeyState(VK_LBUTTON) & 0x8000) &&
        !(IntIsThreadOnInputDesktop(PsGetCurrentThreadWin32Thread()) &&
          IS_KEY_DOWN(gafAsyncKeyState, VK_LBUTTON)))
        goto Exit; // Return FALSE

    wDragWidth = UserGetSystemMetrics(SM_CXDRAG);
    wDragHeight= UserGetSystemMetrics(SM_CYDRAG);

    rect.left = pt.x - wDragWidth;
    rect.right = pt.x + wDragWidth;

    rect.top = pt.y - wDragHeight;
    rect.bottom = pt.y + wDragHeight;

    co_UserSetCapture(hWnd);

    for (;;)
    {
        while (co_IntGetPeekMessage( &msg, 0, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE, FALSE ) ||
               co_IntGetPeekMessage( &msg, 0, WM_QUEUESYNC,  WM_QUEUESYNC, PM_REMOVE, FALSE ) ||
               co_IntGetPeekMessage( &msg, 0, WM_KEYFIRST,   WM_KEYLAST,   PM_REMOVE, FALSE ) )
        {
            if ( msg.message == WM_LBUTTONUP )
            {
                co_UserSetCapture(NULL);
                goto Exit; // Return FALSE
            }
            if ( msg.message == WM_MOUSEMOVE )
            {
                POINT tmp;
                tmp.x = (short)LOWORD(msg.lParam);
                tmp.y = (short)HIWORD(msg.lParam);
                if( !RECTL_bPointInRect( &rect, tmp.x, tmp.y ) )
                {
                    co_UserSetCapture(NULL);
                    Ret = TRUE;
                    goto Exit;
                }
            }
            if ( msg.message == WM_KEYDOWN )
            {
                if ( msg.wParam == VK_ESCAPE )
                {
                   co_UserSetCapture(NULL);
                   Ret = TRUE;
                   goto Exit;
                }
            }
            if ( msg.message == WM_QUEUESYNC )
            {
                co_HOOK_CallHooks( WH_CBT, HCBT_QS, 0, 0 );
            }
        }
        /* Wait for something new. co_IntWaitMessage returns at once while any message is in the queue,
           and this loop takes only mouse, key and WM_QUEUESYNC messages: with anything else queued (the
           window's first WM_PAINT, a posted message) the thread went round without ever waiting, holding
           the USER lock, so that no other thread got it and the thread could not even be terminated. */
        co_MsqWaitForNewMessages(PsGetCurrentThreadWin32Thread(), NULL, WM_KEYFIRST, WM_MOUSELAST);
    }

Exit:
   TRACE("Leave NtUserDragDetect, ret=%i\n", Ret);
   UserLeave();
   return Ret;
}

BOOL APIENTRY
NtUserPostMessage(HWND hWnd,
                  UINT Msg,
                  WPARAM wParam,
                  LPARAM lParam)
{
    BOOL ret;

    UserEnterExclusive();

    /* SECURITY: reject the kernel-only WM_ASYNC_* (0x80000000+) range from
       user mode; these messages are kernel-originated only (see NtUserMessageCall). */
    if (Msg & 0x80000000)
    {
        WARN("NtUserPostMessage: rejected kernel-internal message 0x%x from user mode\n", Msg);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        UserLeave();
        return FALSE;
    }

    if (IntRefuseXprocMessage(hWnd, Msg, wParam, lParam, XPROC_POST, &ret))
    {
        UserLeave();
        return ret;
    }

    ret = UserPostMessage(hWnd, Msg, wParam, lParam);

    UserLeave();

    return ret;
}

BOOL APIENTRY
NtUserPostThreadMessage(DWORD idThread,
                        UINT Msg,
                        WPARAM wParam,
                        LPARAM lParam)
{
    BOOL ret = FALSE;
    PETHREAD peThread;
    PTHREADINFO pThread;
    NTSTATUS Status;
    DWORD Error;

    UserEnterExclusive();

    /* SECURITY: reject the kernel-only WM_ASYNC_* (0x80000000+) range from
       user mode; these messages are kernel-originated only (see NtUserMessageCall). */
    if (Msg & 0x80000000)
    {
        WARN("NtUserPostThreadMessage: rejected kernel-internal message 0x%x from user mode\n", Msg);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        UserLeave();
        return FALSE;
    }

    Status = PsLookupThreadByThreadId(UlongToHandle(idThread), &peThread);

    if ( Status == STATUS_SUCCESS )
    {
        pThread = (PTHREADINFO)peThread->Tcb.Win32Thread;
        if( !pThread ||
            !pThread->MessageQueue ||
            (pThread->TIF_flags & TIF_INCLEANUP))
        {
            ObDereferenceObject( peThread );
            goto exit;
        }
        Error = IntXprocMsgRefusal(pThread, Msg, wParam, lParam, XPROC_THREAD, &ret);
        if (Error)
        {
            if (Error != XPROC_SILENT)
                EngSetLastError(Error);
            ObDereferenceObject( peThread );
            goto exit;
        }
        ret = UserPostThreadMessage( pThread, Msg, wParam, lParam);
        ObDereferenceObject( peThread );
    }
    else
    {
        SetLastNtError( Status );
    }
exit:
    UserLeave();
    return ret;
}

BOOL APIENTRY
NtUserWaitMessage(VOID)
{
    BOOL ret;

    UserEnterExclusive();
    TRACE("NtUserWaitMessage Enter\n");
    ret = co_IntWaitMessage(NULL, 0, 0);
    TRACE("NtUserWaitMessage Leave\n");
    UserLeave();

    return ret;
}

BOOL APIENTRY
NtUserGetMessage(PMSG pMsg,
                  HWND hWnd,
                  UINT MsgFilterMin,
                  UINT MsgFilterMax )
{
    MSG Msg;
    BOOL Ret;

    if ( (MsgFilterMin|MsgFilterMax) & ~WM_MAXIMUM )
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    UserEnterExclusive();

    RtlZeroMemory(&Msg, sizeof(MSG));

    Ret = co_IntGetPeekMessage(&Msg, hWnd, MsgFilterMin, MsgFilterMax, PM_REMOVE, TRUE);

    UserLeave();

    if (Ret)
    {
        _SEH2_TRY
        {
            ProbeForWrite(pMsg, sizeof(MSG), 1);
            RtlCopyMemory(pMsg, &Msg, sizeof(MSG));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastNtError(_SEH2_GetExceptionCode());
            Ret = FALSE;
        }
        _SEH2_END;
    }

    if ((INT)Ret != -1)
       Ret = Ret ? (WM_QUIT != Msg.message) : FALSE;

    return Ret;
}

BOOL APIENTRY
NtUserPeekMessage( PMSG pMsg,
                  HWND hWnd,
                  UINT MsgFilterMin,
                  UINT MsgFilterMax,
                  UINT RemoveMsg)
{
    MSG Msg;
    BOOL Ret;

    if ( RemoveMsg & PM_BADMSGFLAGS )
    {
        EngSetLastError(ERROR_INVALID_FLAGS);
        return FALSE;
    }

    UserEnterExclusive();

    RtlZeroMemory(&Msg, sizeof(MSG));

    Ret = co_IntGetPeekMessage(&Msg, hWnd, MsgFilterMin, MsgFilterMax, RemoveMsg, FALSE);

    UserLeave();

    if (Ret)
    {
        _SEH2_TRY
        {
            ProbeForWrite(pMsg, sizeof(MSG), 1);
            RtlCopyMemory(pMsg, &Msg, sizeof(MSG));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastNtError(_SEH2_GetExceptionCode());
            Ret = FALSE;
        }
        _SEH2_END;
    }

    return Ret;
}

BOOL APIENTRY
NtUserCallMsgFilter( LPMSG lpmsg, INT code)
{
    BOOL Ret = FALSE;
    MSG Msg;

    _SEH2_TRY
    {
        ProbeForRead(lpmsg, sizeof(MSG), 1);
        RtlCopyMemory( &Msg, lpmsg, sizeof(MSG));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    UserEnterExclusive();
    Ret = IntCallMsgFilter(&Msg, code);
    UserLeave();

    _SEH2_TRY
    {
        ProbeForWrite(lpmsg, sizeof(MSG), 1);
        RtlCopyMemory(lpmsg, &Msg, sizeof(MSG));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Ret = FALSE;
    }
    _SEH2_END;

    return Ret;
}

LRESULT APIENTRY
NtUserDispatchMessage(PMSG UnsafeMsgInfo)
{
    LRESULT Res = 0;
    MSG SafeMsg;

    _SEH2_TRY
    {
        ProbeForRead(UnsafeMsgInfo, sizeof(MSG), 1);
        RtlCopyMemory(&SafeMsg, UnsafeMsgInfo, sizeof(MSG));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    UserEnterExclusive();

    Res = IntDispatchMessage(&SafeMsg);

    UserLeave();
    return Res;
}

BOOL APIENTRY
NtUserTranslateMessage(LPMSG lpMsg, UINT flags)
{
    MSG SafeMsg;
    BOOL Ret;
    PWND pWnd;

    _SEH2_TRY
    {
        ProbeForRead(lpMsg, sizeof(MSG), 1);
        RtlCopyMemory(&SafeMsg, lpMsg, sizeof(MSG));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    UserEnterExclusive();
    pWnd = UserGetWindowObject(SafeMsg.hwnd);
    if (pWnd) // Must have a window!
    {
       Ret = IntTranslateKbdMessage(&SafeMsg, flags);
    }
    else
    {
        TRACE("No Window for Translate. hwnd 0x%p Msg %u\n", SafeMsg.hwnd, SafeMsg.message);
        Ret = FALSE;
    }
    UserLeave();

    return Ret;
}

LRESULT APIENTRY ScrollBarWndProc(HWND Wnd, UINT Msg, WPARAM wParam, LPARAM lParam);

/*
 * SECURITY (ASTRA8-FU): forge-proof gate for the NtUserMessageCall server-side
 * window-procedure dispatch hatch (dwType == FNID_DESKTOP/FNID_MENU/
 * FNID_MESSAGEWND). Those procedures (DesktopWindowProc / PopupMenuWndProc /
 * UserMessageWindowProc) treat the target window as a genuine kernel system
 * window and read/write class-specific state in its extra bytes. A user-mode
 * caller chooses BOTH the target hWnd AND dwType, so without a gate it could run
 * a server procedure on a mismatched-class window -> type-confusion / OOB write.
 *
 * Every previously-attempted discriminator was user-forgeable (see the
 * ASTRA8-FU ticket): the instance fnid (accepted here regardless), the class
 * fnid (NtUserRegisterClassExWOW stored a caller fnID), CSF_SERVERSIDEPROC
 * (auto-granted when lpfnWndProc matched the public client-proc table, e.g.
 * DefWindowProcW), and the class atom (a user RegisterClass can collide with a
 * system class name/atom). The only non-forgeable marker is CSF_SYSTEMCLASS,
 * set exclusively by UserRegisterSystemClasses; NtUserRegisterClassExWOW masks
 * user Flags to CSF_ANSIPROC and never lets it through. Require it, plus that the
 * class's fnid matches dwType (so one system class cannot be driven through a
 * different server procedure). The legitimate menu-creation path passes: the
 * menu window IS the WC_MENU system class (pcls->fnid == FNID_MENU,
 * CSF_SYSTEMCLASS set) even while its instance fnid is still 0 at WM_NCCREATE.
 */
static BOOL FASTCALL
IntServerSideWindowProcAllowed(PWND Window, DWORD dwType)
{
    if (Window == NULL || Window->pcls == NULL)
        return FALSE;

    if (!(Window->pcls->CSF_flags & CSF_SYSTEMCLASS))
        return FALSE;

    return (Window->pcls->fnid == dwType);
}

/* The result of a message that NtUserMessageCall does not send (its buffer cannot be copied): 0 */
static VOID
IntMsgCallNotSentResult(_In_ DWORD dwType, _In_ ULONG_PTR ResultInfo)
{
    LRESULT Zero = 0;

    if (!ResultInfo)
        return;
    _SEH2_TRY
    {
        switch (dwType)
        {
        case FNID_SENDMESSAGE:
        case FNID_DEFWINDOWPROC:
        case FNID_CALLWNDPROC:
        case FNID_CALLWNDPROCRET:
        case FNID_SCROLLBAR:
        case FNID_DESKTOP:
        case FNID_MENU:
            ProbeForWrite((PVOID)ResultInfo, sizeof(LRESULT), 1);
            *(LRESULT *)ResultInfo = Zero;
            break;
        case FNID_SENDMESSAGEFF:
        case FNID_SENDMESSAGEWTOOPTION:
            ProbeForWrite((PVOID)ResultInfo, sizeof(DOSENDMESSAGE), 1);
            ((PDOSENDMESSAGE)ResultInfo)->Result = 0;
            break;
        default:
            break;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        (void)0;
    }
    _SEH2_END;
}

BOOL APIENTRY
NtUserMessageCall( HWND hWnd,
                   UINT Msg,
                   WPARAM wParam,
                   LPARAM lParam,
                   ULONG_PTR ResultInfo,
                   DWORD dwType, // fnID?
                   BOOL Ansi)
{
    LRESULT lResult = 0;
    BOOL Ret = FALSE;
    PWND Window = NULL;
    USER_REFERENCE_ENTRY Ref;
    USER_MSG_COPY MsgCopy;
    LPARAM lParamUser = lParam;
    NTSTATUS Status;

    UserEnterExclusive();

    /* SECURITY: the 0x80000000+ message range (WM_ASYNC_*, see enum
       internal_event_message in msgqueue.h) is strictly kernel-originated.
       Its handlers (handle_internal_message) treat lParam as a kernel-built
       object - e.g. WM_ASYNC_SETWINDOWPOS dereferences and ExFreePoolWithTag()s
       a kernel PWINDOWPOS - and act cross-thread/cross-process with no sender
       check. A user-mode caller must never be able to route one, so reject any
       message with bit 31 set that crosses the user/kernel boundary. Legitimate
       internal dispatch uses co_IntSendMessage / co_IntSendMessageNoWait directly
       from kernel code and never passes through this syscall. */
    if (Msg & 0x80000000)
    {
        WARN("NtUserMessageCall: rejected kernel-internal message 0x%x from user mode\n", Msg);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        UserLeave();
        return FALSE;
    }

    /* A message with a buffer (WM_GETTEXT, WM_WINDOWPOSCHANGING, WM_COPYDATA, ...) goes on with a kernel copy of
       the caller's buffer, whatever the window, the thread or the procedure: below this point lParam is never an
       address the caller chose. The notify and callback sends refuse such a message (is_pointer_message), except the
       record of PBT_POWERSETTINGCHANGE, which they carry as a copy like a send does. */
    RtlZeroMemory(&MsgCopy, sizeof(MsgCopy));
    if ((dwType != FNID_SENDNOTIFYMESSAGE && dwType != FNID_SENDMESSAGECALLBACK) ||
        IntIsPowerSettingMessage(Msg, wParam))
    {
        Status = IntCaptureUserMsgLParam(Msg, wParam, &lParam,
                                         (dwType == FNID_CALLWNDPROC || dwType == FNID_CALLWNDPROCRET) ?
                                         USER_MSG_COPY_HOOK : 0,
                                         &MsgCopy);
        if (!NT_SUCCESS(Status))
        {
            /* As Windows: the message is not sent, its result is 0, the last error stays (set to 0 for a text
               buffer whose size in bytes does not fit in a LONG; ERROR_INVALID_PARAMETER for a WM_DEVICECHANGE
               record shorter than its header) */
            TRACE("NtUserMessageCall: message 0x%x not sent, its buffer cannot be copied (0x%lx)\n", Msg, Status);
            if (Msg == WM_GETTEXT && wParam > MAXLONG / sizeof(WCHAR))
                EngSetLastError(ERROR_SUCCESS);
            else if (Msg == WM_DEVICECHANGE && Status == STATUS_INVALID_PARAMETER)
                EngSetLastError(ERROR_INVALID_PARAMETER);
            IntMsgCallNotSentResult(dwType, ResultInfo);
            UserLeave();
            return FALSE;
        }
    }

    switch(dwType)
    {
    case FNID_SCROLLBAR:
        {
           lResult = ScrollBarWndProc(hWnd, Msg, wParam, lParam);
           break;
        }
    case FNID_DESKTOP:
        {
           Window = UserGetWindowObject(hWnd);
           /* SECURITY (ASTRA8-FU): forge-proof system-class gate, see
              IntServerSideWindowProcAllowed. */
           if (Window && IntServerSideWindowProcAllowed(Window, dwType))
           {
              /* Hold a reference across the server-side callback: the procedure
                 can re-enter user mode and the window must not be freed under it.
                 (The FNID_DEFWINDOWPROC case below already does this.) */
              UserRefObjectCo(Window, &Ref);
              //ERR("FNID_DESKTOP IN\n");
              /* (WM_WINDOWPOSCHANGING, which DesktopWindowProc reads as a WINDOWPOS: lParam is the kernel copy of
                 the caller's record made at the top) */
              Ret = DesktopWindowProc(Window, Msg, wParam, lParam, &lResult);
              //ERR("FNID_DESKTOP OUT\n");
              UserDerefObjectCo(Window);
           }
           else
           {
              WARN("NtUserMessageCall(FNID_DESKTOP): rejected non-system-class window %p\n", hWnd);
              EngSetLastError(ERROR_INVALID_PARAMETER);
           }
           break;
        }
   case FNID_MENU:
       {
          Window = UserGetWindowObject(hWnd);
          /* SECURITY (ASTRA8-FU): forge-proof system-class gate. */
          if (Window && IntServerSideWindowProcAllowed(Window, dwType))
          {
              UserRefObjectCo(Window, &Ref);
              Ret = PopupMenuWndProc( Window, Msg, wParam, lParam, &lResult);
              UserDerefObjectCo(Window);
          }
          else
          {
              WARN("NtUserMessageCall(FNID_MENU): rejected non-system-class window %p\n", hWnd);
              EngSetLastError(ERROR_INVALID_PARAMETER);
          }
          break;
       }
   case FNID_MESSAGEWND:
       {
           Window = UserGetWindowObject(hWnd);
           /* SECURITY (ASTRA8-FU): forge-proof system-class gate. */
           if (Window && IntServerSideWindowProcAllowed(Window, dwType))
           {
                UserRefObjectCo(Window, &Ref);
                Ret = !UserMessageWindowProc(Window, Msg, wParam, lParam, &lResult);
                UserDerefObjectCo(Window);
           }
           else
           {
                WARN("NtUserMessageCall(FNID_MESSAGEWND): rejected non-system-class window %p\n", hWnd);
                EngSetLastError(ERROR_INVALID_PARAMETER);
           }
           break;
       }
    case FNID_DEFWINDOWPROC:
        /* A NULL window or one that is gone: the result is 0, ERROR_INVALID_WINDOW_HANDLE (as the default window
           procedure of a NULL window, Windows 10, measured) */
        Window = UserGetWindowObject(hWnd);
        if (!Window)
            break;
        UserRefObjectCo(Window, &Ref);
        lResult = IntDefWindowProc(Window, Msg, wParam, lParam, Ansi);
        Ret = TRUE;
        UserDerefObjectCo(Window);
        break;
    case FNID_SENDNOTIFYMESSAGE:
        if (IntRefuseXprocMessage(hWnd, Msg, wParam, lParam, XPROC_NOTIFY, &Ret))
            break;
        Ret = UserSendNotifyMessage(hWnd, Msg, wParam, lParam);
        break;
    case FNID_BROADCASTSYSTEMMESSAGE:
        {
            BROADCASTPARM parm, *retparam;
            DWORD_PTR RetVal = 0;
            USER_MSG_MARSHAL BsmMarshal;
            USER_HELD_POOL_ENTRY BsmHeld;
            BOOL BsmMarshalled = FALSE;

            if (ResultInfo)
            {
                _SEH2_TRY
                {
                    ProbeForWrite((PVOID)ResultInfo, sizeof(BROADCASTPARM), 1);
                    RtlCopyMemory(&parm, (PVOID)ResultInfo, sizeof(BROADCASTPARM));
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    _SEH2_YIELD(break);
                }
                _SEH2_END;
            }
            else
                break;

            /* Every loop below reaches windows of other processes */
            if (IntXprocAddressRefused(NULL, Msg, lParam))
            {
                EngSetLastError(ERROR_ACCESS_DENIED);
                Ret = -1;
                break;
            }
            /* A broadcast post of the power-setting record is dropped: the loops below would queue lParam, which here
               is the kernel copy made at the top of this call (a direct PostMessage queues the caller's own number;
               a broadcast must never queue the address of the copy). Nothing is queued. Windows 10 (measured, 32-bit
               and 64-bit senders, windows of the same and of other threads and processes) returns 1 with the last
               error ERROR_INVALID_MESSAGE and delivers nothing; so does this. */
            if ((parm.flags & BSF_POSTMESSAGE) && !(parm.flags & BSF_QUERY) && IntIsPowerSettingMessage(Msg, wParam))
            {
                EngSetLastError(ERROR_INVALID_MESSAGE);
                Ret = TRUE;
                break;
            }
            /* The query sends: memory of a message of g_MsgMarshal goes as one kernel copy, or the broadcast is
               refused (the post and notify loops refuse these messages already, is_pointer_message) */
            if (parm.flags & BSF_QUERY)
            {
                const MSG_MARSHAL_ENTRY *Entry = IntFindMsgMarshal(Msg);

                if (Entry && IntMsgMarshalHasPointer(Entry, NULL, wParam, lParam))
                {
                    if (!IntMsgMarshalBroadcastBegin(Entry, Msg, lParam, Ansi, &BsmMarshal, &BsmHeld, &lParam))
                    {
                        Ret = -1;
                        break;
                    }
                    BsmMarshalled = TRUE;
                }
            }

            if ( parm.recipients & BSM_ALLDESKTOPS ||
                 parm.recipients == BSM_ALLCOMPONENTS )
            {
               PLIST_ENTRY DesktopEntry;
               PDESKTOP rpdesk, Visited[64];
               HWND *List, hwndDenied = NULL, hwndDesk;
               HDESK hDesk = NULL;
               PWND pwnd, pwndDesk;
               ULONG i, cVisited = 0;
               UINT fuFlags;
               USER_HELD_POOL_ENTRY HeldList;

               /* The USER lock is released while the windows of a desktop get the message, and a desktop
                  can leave the list and be freed meanwhile (IntDesktopObjectDelete, also one whose last
                  reference went before the walk and that waits for the lock): no desktop, list entry or
                  desktop window is kept across the sends. The walk starts again at the head of the list
                  for each desktop and takes the first one not visited yet (pointers compared only) */
               for (;;)
               {
                  rpdesk = NULL;
                  for (DesktopEntry = InputWindowStation->DesktopListHead.Flink;
                       DesktopEntry != &InputWindowStation->DesktopListHead;
                       DesktopEntry = DesktopEntry->Flink)
                  {
                     PDESKTOP pdeskTry = CONTAINING_RECORD(DesktopEntry, DESKTOP, ListEntry);

                     for (i = 0; i < cVisited && Visited[i] != pdeskTry; i++)
                        ;
                     if (i == cVisited)
                     {
                        rpdesk = pdeskTry;
                        break;
                     }
                  }
                  if (!rpdesk)
                     break;
                  if (cVisited == ARRAYSIZE(Visited))
                  {
                     ERR("BroadcastSystemMessage: more than %u desktops, the others are not sent the message\n",
                         (unsigned)ARRAYSIZE(Visited));
                     break;
                  }
                  Visited[cVisited++] = rpdesk;

                  /* A desktop that failed to get its DESKTOPINFO is linked until its deferred delete runs */
                  if (!rpdesk->pDeskInfo)
                      continue;
                  pwndDesk = rpdesk->pDeskInfo->spwnd;
                  if (!pwndDesk) /* CSRSS has exited (IntDesktopThreadProcessExit) */
                      continue;
                  hwndDesk = UserHMGetHandle(pwndDesk);
                  List = IntWinListChildren(pwndDesk);
                  /* Each window is sent the message (a callback): the list goes with the thread if it ends
                     there (every branch below frees it with UserFreePoolCo) */
                  if (List)
                     UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);

                  if (parm.flags & BSF_QUERY)
                  {
                     if (List != NULL)
                     {
                        if (parm.flags & BSF_FORCEIFHUNG || parm.flags & BSF_NOHANG)
                        {
                           fuFlags = SMTO_ABORTIFHUNG;
                        }
                        else if (parm.flags & BSF_NOTIMEOUTIFNOTHUNG)
                        {
                           fuFlags = SMTO_NOTIMEOUTIFNOTHUNG;
                        }
                        else
                        {
                           fuFlags = SMTO_NORMAL;
                        }
                        co_IntSendMessageTimeout( UserHMGetHandle(pwndDesk),
                                                  Msg,
                                                  wParam,
                                                  lParam,
                                                  fuFlags,
                                                  2000,
                                                 &RetVal);
                        Ret = TRUE;
                        for (i = 0; List[i]; i++)
                        {
                           pwnd = UserGetWindowObject(List[i]);
                           if (!pwnd) continue;

                           if ( pwnd->fnid == FNID_MENU ||
                                pwnd->pcls->atomClassName == gpsi->atomSysClass[ICLS_SWITCH] )
                              continue;

                           if ( parm.flags & BSF_IGNORECURRENTTASK )
                           {
                              if ( pwnd->head.pti == gptiCurrent )
                                 continue;
                           }
                           co_IntSendMessageTimeout( List[i],
                                                     Msg,
                                                     wParam,
                                                     lParam,
                                                     fuFlags,
                                                     2000,
                                                    &RetVal);

                           if (!RetVal && EngGetLastError() == ERROR_TIMEOUT)
                           {
                              if (!(parm.flags & BSF_FORCEIFHUNG))
                                 Ret = FALSE;
                           }
                           if (RetVal == BROADCAST_QUERY_DENY)
                           {
                              hwndDenied = List[i];
                              /* after the sends: the handle taken before them (pwndDesk can be gone) */
                              hDesk = (HDESK)hwndDesk;
                              Ret = FALSE;
                           }
                        }
                        UserFreePoolCo(&HeldList);
                        _SEH2_TRY
                        {
                           retparam = (PBROADCASTPARM) ResultInfo;
                           retparam->hDesk = hDesk;
                           retparam->hWnd = hwndDenied;
                        }
                        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                        {
                           _SEH2_YIELD(break);
                        }
                        _SEH2_END;
                        if (!Ret) break; // Have a hit! Let everyone know!
                     }
                  }
                  else if (parm.flags & BSF_POSTMESSAGE)
                  {
                     if (List != NULL)
                     {
                        UserPostMessage(UserHMGetHandle(pwndDesk), Msg, wParam, lParam);

                        for (i = 0; List[i]; i++)
                        {
                           pwnd = UserGetWindowObject(List[i]);
                           if (!pwnd) continue;

                           if ( pwnd->fnid == FNID_MENU ||
                                pwnd->pcls->atomClassName == gpsi->atomSysClass[ICLS_SWITCH] )
                              continue;

                           if ( parm.flags & BSF_IGNORECURRENTTASK )
                           {
                              if ( pwnd->head.pti == gptiCurrent )
                                 continue;
                           }
                           UserPostMessage(List[i], Msg, wParam, lParam);
                        }
                        UserFreePoolCo(&HeldList);
                     }
                     Ret = TRUE;
                  }
                  else
                  {
                     if (List != NULL)
                     {
                        UserSendNotifyMessage(UserHMGetHandle(pwndDesk), Msg, wParam, lParam);

                        for (i = 0; List[i]; i++)
                        {
                           pwnd = UserGetWindowObject(List[i]);
                           if (!pwnd) continue;

                           if ( pwnd->fnid == FNID_MENU ||
                                pwnd->pcls->atomClassName == gpsi->atomSysClass[ICLS_SWITCH] )
                              continue;

                           if ( parm.flags & BSF_IGNORECURRENTTASK )
                           {
                              if ( pwnd->head.pti == gptiCurrent )
                                 continue;
                           }
                           UserSendNotifyMessage(List[i], Msg, wParam, lParam);
                        }
                        UserFreePoolCo(&HeldList);
                     }
                     /* (a string only for WM_SETTINGCHANGE, whose lParam is the kernel copy here) */
                     if (Msg == WM_SETTINGCHANGE && lParam && !wParam && _wcsicmp((WCHAR*)lParam, L"Environment") == 0)
                     {
                         /* Handle Broadcast of WM_SETTINGCHAGE for Environment */
                         co_IntDoSendMessage(HWND_BROADCAST, WM_SETTINGCHANGE,
                                             0, (LPARAM)L"Environment", 0);
                     }
                     Ret = TRUE;
                  }
               }
            }
            else if (parm.recipients & BSM_APPLICATIONS)
            {
               HWND *List, hwndDenied = NULL, hwndDesk;
               HDESK hDesk = NULL;
               PWND pwnd, pwndDesk;
               ULONG i;
               UINT fuFlags;
               USER_HELD_POOL_ENTRY HeldList;

               pwndDesk = UserGetThreadDesktopWindow();
               hwndDesk = pwndDesk ? UserHMGetHandle(pwndDesk) : NULL;
               List = IntWinListChildren(pwndDesk);
               /* As for every desktop above */
               if (List)
                  UserHoldPoolCo(List, USERTAG_WINDOWLIST, &HeldList);

               if (parm.flags & BSF_QUERY)
               {
                  if (List != NULL)
                  {
                     if (parm.flags & BSF_FORCEIFHUNG || parm.flags & BSF_NOHANG)
                     {
                        fuFlags = SMTO_ABORTIFHUNG;
                     }
                     else if (parm.flags & BSF_NOTIMEOUTIFNOTHUNG)
                     {
                        fuFlags = SMTO_NOTIMEOUTIFNOTHUNG;
                     }
                     else
                     {
                        fuFlags = SMTO_NORMAL;
                     }
                     co_IntSendMessageTimeout( UserHMGetHandle(pwndDesk),
                                               Msg,
                                               wParam,
                                               lParam,
                                               fuFlags,
                                               2000,
                                              &RetVal);
                     Ret = TRUE;
                     for (i = 0; List[i]; i++)
                     {
                        pwnd = UserGetWindowObject(List[i]);
                        if (!pwnd) continue;

                        if ( pwnd->fnid == FNID_MENU ||
                             pwnd->pcls->atomClassName == gpsi->atomSysClass[ICLS_SWITCH] )
                           continue;

                        if ( parm.flags & BSF_IGNORECURRENTTASK )
                        {
                           if ( pwnd->head.pti == gptiCurrent )
                              continue;
                        }
                        co_IntSendMessageTimeout( List[i],
                                                  Msg,
                                                  wParam,
                                                  lParam,
                                                  fuFlags,
                                                  2000,
                                                 &RetVal);

                        if (!RetVal && EngGetLastError() == ERROR_TIMEOUT)
                        {
                           if (!(parm.flags & BSF_FORCEIFHUNG))
                              Ret = FALSE;
                        }
                        if (RetVal == BROADCAST_QUERY_DENY)
                        {
                           hwndDenied = List[i];
                           hDesk = (HDESK)hwndDesk; // pwndDesk is not referenced: the sends above run window procedures
                           Ret = FALSE;
                        }
                     }
                     UserFreePoolCo(&HeldList);
                     _SEH2_TRY
                     {
                        retparam = (PBROADCASTPARM) ResultInfo;
                        retparam->hDesk = hDesk;
                        retparam->hWnd = hwndDenied;
                     }
                     _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                     {
                        /* nothing more is done after this either way (the kernel copy is freed below) */
                        NOTHING;
                     }
                     _SEH2_END;
                  }
               }
               else if (parm.flags & BSF_POSTMESSAGE)
               {
                  if (List != NULL)
                  {
                     UserPostMessage(UserHMGetHandle(pwndDesk), Msg, wParam, lParam);

                     for (i = 0; List[i]; i++)
                     {
                        pwnd = UserGetWindowObject(List[i]);
                        if (!pwnd) continue;

                        if ( pwnd->fnid == FNID_MENU ||
                             pwnd->pcls->atomClassName == gpsi->atomSysClass[ICLS_SWITCH] )
                           continue;

                        if ( parm.flags & BSF_IGNORECURRENTTASK )
                        {
                           if ( pwnd->head.pti == gptiCurrent )
                              continue;
                        }
                        UserPostMessage(List[i], Msg, wParam, lParam);
                     }
                     UserFreePoolCo(&HeldList);
                  }
                  Ret = TRUE;
               }
               else
               {
                  if (List != NULL)
                  {
                     UserSendNotifyMessage(UserHMGetHandle(pwndDesk), Msg, wParam, lParam);

                     for (i = 0; List[i]; i++)
                     {
                        pwnd = UserGetWindowObject(List[i]);
                        if (!pwnd) continue;

                        if ( pwnd->fnid == FNID_MENU ||
                             pwnd->pcls->atomClassName == gpsi->atomSysClass[ICLS_SWITCH] )
                           continue;

                        if ( parm.flags & BSF_IGNORECURRENTTASK )
                        {
                           if ( pwnd->head.pti == gptiCurrent )
                              continue;
                        }
                        UserSendNotifyMessage(List[i], Msg, wParam, lParam);
                     }
                     UserFreePoolCo(&HeldList);
                  }
                  Ret = TRUE;
               }
            }
            if (BsmMarshalled)
                IntMsgMarshalBroadcastEnd(&BsmMarshal, &BsmHeld);
        }
        break;
    case FNID_SENDMESSAGECALLBACK:
        {
            CALL_BACK_INFO CallBackInfo;
            ULONG_PTR uResult;

            _SEH2_TRY
            {
                ProbeForRead((PVOID)ResultInfo, sizeof(CALL_BACK_INFO), 1);
                RtlCopyMemory(&CallBackInfo, (PVOID)ResultInfo, sizeof(CALL_BACK_INFO));
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                _SEH2_YIELD(break);
            }
            _SEH2_END;

            if (IntRefuseXprocMessage(hWnd, Msg, wParam, lParam, XPROC_CALLBACK, &Ret))
               break;

            if (is_pointer_message(Msg, wParam))
            {
               EngSetLastError(ERROR_MESSAGE_SYNC_ONLY );
               break;
            }

            if (!(Ret = co_IntSendMessageWithCallBack(hWnd, Msg, wParam, lParam,
                        CallBackInfo.CallBack, CallBackInfo.Context, &uResult)))
            {
                ERR("Callback failure!\n");
            }
        }
        break;
    case FNID_SENDMESSAGE:
        {
            lResult = co_IntDoSendMessage(hWnd, Msg, wParam, lParam, 0);
            Ret = TRUE;

            if (ResultInfo)
            {
                _SEH2_TRY
                {
                    ProbeForWrite((PVOID)ResultInfo, sizeof(ULONG_PTR), 1);
                    RtlCopyMemory((PVOID)ResultInfo, &lResult, sizeof(ULONG_PTR));
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    Ret = FALSE;
                    _SEH2_YIELD(break);
                }
                _SEH2_END;
            }
            break;
        }
    case FNID_SENDMESSAGEFF:
    case FNID_SENDMESSAGEWTOOPTION:
        {
            DOSENDMESSAGE dsm, *pdsm = (PDOSENDMESSAGE)ResultInfo;
            if (ResultInfo)
            {
                _SEH2_TRY
                {
                    ProbeForRead(pdsm, sizeof(DOSENDMESSAGE), 1);
                    RtlCopyMemory(&dsm, pdsm, sizeof(DOSENDMESSAGE));
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    _SEH2_YIELD(break);
                }
                _SEH2_END;
            }

            Ret = co_IntDoSendMessage( hWnd, Msg, wParam, lParam, pdsm ? &dsm : NULL );

            if (pdsm)
            {
                _SEH2_TRY
                {
                    ProbeForWrite(pdsm, sizeof(DOSENDMESSAGE), 1);
                    RtlCopyMemory(pdsm, &dsm, sizeof(DOSENDMESSAGE));
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    Ret = FALSE;
                    _SEH2_YIELD(break);
                }
                _SEH2_END;
            }
            break;
        }
        // CallNextHook bypass.
    case FNID_CALLWNDPROC:
    case FNID_CALLWNDPROCRET:
        {
            PTHREADINFO pti;
            PCLIENTINFO ClientInfo;
            PHOOK NextObj, Hook;
            USER_REFERENCE_ENTRY HookRef, NextRef;

            pti = GetW32ThreadInfo();

            Hook = pti->sphkCurrent;

            if (!Hook) break;

            /* The hook passes on the strings of a creation message in its own form, as when it calls CallNextHookEx */
            IntCreateHookFrameNoteForm(Hook->HookId, Hook->Ansi, Msg, hWnd);

            /* SECURITY (ASTRA-hook-nexthook-uaf): derive the next hook with
             * IntGetNextHookToCall() -- the live chain if Hook is still linked,
             * else the phkNext snapshot -- so a Hook that was unhooked mid-walk
             * (self or cross-thread) is not followed through stale Chain links.
             * Hold a co_ reference on Hook and on the next hook across the
             * user-mode callback so neither can be freed under us. */
            UserRefObjectCo(Hook, &HookRef);
            NextObj = IntGetNextHookToCall(Hook);
            ClientInfo = pti->pClientInfo;
            _SEH2_TRY
            {
                ClientInfo->phkCurrent = NextObj;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                ClientInfo = NULL;
            }
            _SEH2_END;

            /* The hooks after this one run in turn: each is the current hook while its procedure runs, and the
             * WH_DEBUG hooks see each, as for the first. A hook they block is skipped for the one after it. */
            while (ClientInfo && NextObj)
            {
                CWPSTRUCT CWP;
                CWPRETSTRUCT CWPR;
                WPARAM CurThread = 0;
                PHOOK Following = NULL, NextNext, SavePhkNext;
                USER_REFERENCE_ENTRY NextNextRef;
                BOOL Blocked;

                /* Both this and dwHookData below are only handed on to the hook procedure */
                CLIENT_ACCESS(CurThread = (ClientInfo->CI_flags & CI_CURTHPRHOOK) ? 1 : 0);

                /* The hook after NextObj is the one a CallNextHookEx from NextObj's procedure goes on with, also
                   after that procedure unhooked NextObj: both stay held until the call is done. The same hook can
                   be running further out (its procedure caused this call): its successor snapshot is that call's
                   own, it is put back afterwards */
                SavePhkNext = NextObj->phkNext;
                NextObj->phkNext = IntGetNextHook(NextObj);
                NextNext = NextObj->phkNext;
                UserRefObjectCo(NextObj, &NextRef);
                if (NextNext)
                    UserRefObjectCo(NextNext, &NextNextRef);

                pti->sphkCurrent = NextObj;
                _SEH2_TRY
                {
                    ClientInfo->phkCurrent = NextObj;
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    ClientInfo = NULL;
                }
                _SEH2_END;

                if (Hook->HookId == WH_CALLWNDPROC)
                {
                    RtlZeroMemory(&CWP, sizeof(CWP));
                    CWP.hwnd    = hWnd;
                    CWP.message = Msg;
                    CWP.wParam  = wParam;
                    CWP.lParam  = lParam;
                    TRACE("WH_CALLWNDPROC: Hook %p NextHook %p\n", Hook, NextObj);
                }
                else
                {
                    RtlZeroMemory(&CWPR, sizeof(CWPR));
                    CWPR.hwnd    = hWnd;
                    CWPR.message = Msg;
                    CWPR.wParam  = wParam;
                    CWPR.lParam  = lParam;
                    CWPR.lResult = 0;
                    if (ClientInfo)
                    {
                        CLIENT_ACCESS(CWPR.lResult = ClientInfo->dwHookData);
                    }
                }

                /* A hook that must not run in this process (set by one of a lower level, ...) is skipped, and so is a
                   hook of a module that has no module name (IntHookModuleGone) */
                Blocked = !IntHookMayRunIn(NextObj, pti) ||
                          (pti->rpdesk && pti->rpdesk->pDeskInfo &&
                           co_HOOK_DebugBlocks(pti, pti->rpdesk, NextObj, NextObj->HookId, HC_ACTION, CurThread,
                                               Hook->HookId == WH_CALLWNDPROC ? (LPARAM)&CWP : (LPARAM)&CWPR)) ||
                          IntHookModuleGone(NextObj);
                if (Blocked)
                    lResult = 0;
                else
                    lResult = co_IntCallHookProc( NextObj->HookId,
                                                  HC_ACTION,
                                                  CurThread,
                                                  Hook->HookId == WH_CALLWNDPROC ? (LPARAM)&CWP : (LPARAM)&CWPR,
                                                  NextObj->Proc,
                                                  NextObj->ihmod,
                                                  NextObj->offPfn,
                                                  NextObj->Ansi,
                                                  &NextObj->ModuleName);

                /* Under the user lock until the release: Following cannot be freed meanwhile */
                if (Blocked)
                    Following = IntGetNextHookToCall(NextObj);

                /* The snapshot is good only while NextNext is held: what was there before goes back */
                NextObj->phkNext = SavePhkNext;

                /* Release in reverse order of acquisition (UserDerefObjectCo is LIFO). */
                if (NextNext)
                    UserDerefObjectCo(NextNext);
                UserDerefObjectCo(NextObj);
                NextObj = Following;
                if (!Blocked)
                    break;
            }

            /* This hook is the current one again, as the procedure that called us expects */
            pti->sphkCurrent = Hook;
            if (ClientInfo)
            {
                _SEH2_TRY
                {
                    ClientInfo->phkCurrent = Hook;
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    (void)0;
                }
                _SEH2_END;
            }
            UserDerefObjectCo(Hook);
        }
        break;
    }

    /* What the window procedure put in the copy goes back to the caller's buffer */
    IntReturnUserMsgLParam(Msg, lParamUser, &MsgCopy);

    switch(dwType)
    {
    case FNID_DEFWINDOWPROC:
    case FNID_CALLWNDPROC:
    case FNID_CALLWNDPROCRET:
    case FNID_SCROLLBAR:
    case FNID_DESKTOP:
    case FNID_MENU:
        if (ResultInfo)
        {
            _SEH2_TRY
            {
                ProbeForWrite((PVOID)ResultInfo, sizeof(LRESULT), 1);
                RtlCopyMemory((PVOID)ResultInfo, &lResult, sizeof(LRESULT));
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Ret = FALSE;
            }
            _SEH2_END;
        }
        break;
    default:
        break;
    }

    UserLeave();

    return Ret;
}

#define INFINITE 0xFFFFFFFF
#define WAIT_FAILED ((DWORD)0xFFFFFFFF)

/*
 * The results of WaitForInputIdle in the cells where the target is not (yet) a connected GUI process, as measured on
 * Windows 10 where measured: a GUI image that becomes idle late returns 0 once it is idle, one that never becomes
 * idle returns WAIT_TIMEOUT, a console image returns WAIT_FAILED with ERROR_NOT_GUI_PROCESS, a GUI image that has
 * exited before it connected returns 0 (idle) at once.
 */
#define WFII_RESULT_CONSOLE_TARGET          WAIT_FAILED     /* measured: cmd.exe, a console image still running */
#define WFII_ERROR_CONSOLE_TARGET           ERROR_NOT_GUI_PROCESS
#define WFII_RESULT_EXITED_BEFORE_CONNECT   0               /* measured: a GUI image that has already exited */
#define WFII_ERROR_EXITED_BEFORE_CONNECT    0
#define WFII_RESULT_TIMEOUT_BEFORE_CONNECT  WAIT_TIMEOUT    /* measured: a GUI image that never becomes idle */
#define WFII_CONNECT_POLL_MS                50

/*
 * Waits (USER lock held exclusive on entry and on return) until PROCESS, a GUI image csrss announced, reaches the
 * win32k process callout, exits, or the time until DEADLINE (KeQueryInterruptTime units; 0: no limit) has passed.
 * Messages sent to the waiting thread are handled meanwhile, as in the wait for the idle event. The caller holds a
 * reference on PROCESS throughout. Returns the PROCESSINFO the process got, or NULL with *Result set.
 */
static PPROCESSINFO
IntWaitForProcessConnect(PEPROCESS Process, PTHREADINFO pti, ULONGLONG Deadline, PDWORD Result, PDWORD Error)
{
    PVOID Objects[2];
    LARGE_INTEGER Timeout;
    ULONGLONG Now;
    NTSTATUS Status;
    BOOLEAN IsGui;

    for (;;)
    {
        PPROCESSINFO W32Process = (PPROCESSINFO)Process->Win32Process;

        if (W32Process)
            return W32Process;
        if (PsGetProcessExitProcessCalled(Process))
        {
            /* it exited without connecting (also while this waited) */
            *Result = WFII_RESULT_EXITED_BEFORE_CONNECT;
            *Error = WFII_ERROR_EXITED_BEFORE_CONNECT;
            return NULL;
        }
        if (!UserGetStartingProcess(Process, &IsGui))
        {
            /* its process callout ran and failed */
            *Result = WAIT_FAILED;
            *Error = ERROR_INVALID_PARAMETER;
            return NULL;
        }
        Now = KeQueryInterruptTime();
        if (Deadline && Now >= Deadline)
        {
            *Result = WFII_RESULT_TIMEOUT_BEFORE_CONNECT;
            *Error = 0;
            return NULL;
        }
        Timeout.QuadPart = -(LONGLONG)WFII_CONNECT_POLL_MS * 10000;
        if (Deadline && (LONGLONG)(Deadline - Now) < -Timeout.QuadPart)
            Timeout.QuadPart = -(LONGLONG)(Deadline - Now);

        Objects[0] = Process;
        Objects[1] = pti->pEventQueueServer;
        UserLeave();
        Status = KeWaitForMultipleObjects(2, Objects, WaitAny, UserRequest, UserMode, FALSE, &Timeout, NULL);
        UserEnterExclusive();
        if (Status == STATUS_WAIT_1)
        {
            MSG Msg;
            co_IntGetPeekMessage(&Msg, 0, 0, 0, PM_REMOVE | PM_QS_SENDMESSAGE, FALSE);
        }
        else if (!NT_SUCCESS(Status))
        {
            *Result = WAIT_FAILED;
            *Error = RtlNtStatusToDosError(Status);
            return NULL;
        }
        /* STATUS_WAIT_0 (exited) and STATUS_TIMEOUT are decided at the top */
    }
}

DWORD
APIENTRY
NtUserWaitForInputIdle( IN HANDLE hProcess,
                        IN DWORD dwMilliseconds,
                        IN BOOL bSharedWow)
{
    PEPROCESS Process;
    PPROCESSINFO W32Process;
    PTHREADINFO pti;
    NTSTATUS Status;
    HANDLE Handles[3];
    LARGE_INTEGER Timeout;
    KAPC_STATE ApcState;
    ULONGLONG Deadline = 0;
    BOOLEAN IsGui = FALSE, Announced = FALSE;

    UserEnterExclusive();

    Status = ObReferenceObjectByHandle(hProcess,
                                       PROCESS_QUERY_INFORMATION,
                                       *PsProcessType,
                                       UserMode,
                                       (PVOID*)&Process,
                                       NULL);

    if (!NT_SUCCESS(Status))
    {
        UserLeave();
        SetLastNtError(Status);
        return WAIT_FAILED;
    }

    pti = PsGetCurrentThreadWin32Thread();

    if (dwMilliseconds != INFINITE)
        Deadline = KeQueryInterruptTime() + (ULONGLONG)dwMilliseconds * 10000;

    W32Process = (PPROCESSINFO)Process->Win32Process;

    /* A process that csrss created has no PROCESSINFO until its first call into win32k; the list keeps it a while
       after it exits */
    if (!W32Process)
        Announced = UserGetStartingProcess(Process, &IsGui);

    /* A GUI image that has not connected yet: wait for it (one that has exited is answered at once) */
    if (!W32Process && Announced && IsGui)
    {
        DWORD Result = 0, Error = 0;

        W32Process = IntWaitForProcessConnect(Process, pti, Deadline ? Deadline : 0, &Result, &Error);
        if (!W32Process)
        {
            ObDereferenceObject(Process);
            UserLeave();
            if (Error)
                EngSetLastError(Error);
            return Result;
        }
    }
    else if (!W32Process && !Announced)
    {
        /* Not connected and not on csrss's list (it was created without csrss, the list was full, or it exited a
           while ago): ERROR_INVALID_PARAMETER */
        ObDereferenceObject(Process);
        UserLeave();
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return WAIT_FAILED;
    }
    if (!W32Process || (W32Process->W32PF_flags & W32PF_CONSOLEAPPLICATION))
    {
        /* a console image that csrss created, connected or not (this is checked before the caller's own process: a
           console process asking about itself gets this answer too) */
        ObDereferenceObject(Process);
        UserLeave();
        EngSetLastError(WFII_ERROR_CONSOLE_TARGET);
        return WFII_RESULT_CONSOLE_TARGET;
    }

    if ( PsGetProcessExitProcessCalled(Process) ||
         pti->ppi == W32Process)
    {
        ObDereferenceObject(Process);
        UserLeave();
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return WAIT_FAILED;
    }

    Handles[0] = Process;
    Handles[1] = W32Process->InputIdleEvent;
    Handles[2] = pti->pEventQueueServer; // IntMsqSetWakeMask returns hEventQueueClient

    if (!Handles[1])
    {
        ObDereferenceObject(Process);
        UserLeave();
        return STATUS_SUCCESS;  /* no event to wait on */
    }

    /* what is left of the caller's time after the wait for the process to connect */
    if (dwMilliseconds != INFINITE)
    {
        ULONGLONG Now = KeQueryInterruptTime();
        Timeout.QuadPart = -(LONGLONG)(Deadline > Now ? Deadline - Now : 0);
    }

    KeStackAttachProcess(&Process->Pcb, &ApcState);
    W32Process->W32PF_flags |= W32PF_WAITFORINPUTIDLE;
    for (pti = W32Process->ptiList; pti; pti = pti->ptiSibling)
    {
       pti->TIF_flags |= TIF_WAITFORINPUTIDLE;
       IntSetClientTIFlags(pti);
    }
    KeUnstackDetachProcess(&ApcState);

    TRACE("WFII: ppi %p\n", W32Process);
    TRACE("WFII: waiting for %p\n", Handles[1] );

    /*
     * We must add a refcount to our current PROCESSINFO,
     * because anything could happen (including process death) we're leaving win32k
     */
    IntReferenceProcessInfo(W32Process);

    do
    {
        UserLeave();
        Status = KeWaitForMultipleObjects( 3,
                                           Handles,
                                           WaitAny,
                                           UserRequest,
                                           UserMode,
                                           FALSE,
                                           dwMilliseconds == INFINITE ? NULL : &Timeout,
                                           NULL);
        UserEnterExclusive();

        if (!NT_SUCCESS(Status))
        {
            SetLastNtError(Status);
            Status = WAIT_FAILED;
            goto WaitExit;
        }

        switch (Status)
        {
        case STATUS_WAIT_0:
            goto WaitExit;

        case STATUS_WAIT_2:
            {
               MSG Msg;
               co_IntGetPeekMessage( &Msg, 0, 0, 0, PM_REMOVE | PM_QS_SENDMESSAGE, FALSE);
               ERR("WFII: WAIT 2\n");
            }
            break;

        case STATUS_TIMEOUT:
            ERR("WFII: timeout\n");
        case WAIT_FAILED:
            goto WaitExit;

        default:
            ERR("WFII: finished\n");
            Status = STATUS_SUCCESS;
            goto WaitExit;
        }
    }
    while (TRUE);

WaitExit:
    KeStackAttachProcess(&Process->Pcb, &ApcState);
    for (pti = W32Process->ptiList; pti; pti = pti->ptiSibling)
    {
       pti->TIF_flags &= ~TIF_WAITFORINPUTIDLE;
       IntSetClientTIFlags(pti);
    }
    W32Process->W32PF_flags &= ~W32PF_WAITFORINPUTIDLE;
    KeUnstackDetachProcess(&ApcState);

    IntDereferenceProcessInfo(W32Process);
    ObDereferenceObject(Process);
    UserLeave();
    return Status;
}

/* EOF */
