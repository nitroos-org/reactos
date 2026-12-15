/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Messages with a record sent to a window of another process: what the receiver sees and what the
 *              sender gets back
 *
 * Expected results were measured on Windows 10 22H2 (19045) with a probe of our own, for a 64-bit sender and
 * receiver, a 32-bit sender and a 64-bit receiver, and back, and two 32-bit processes:
 * - WM_DELETEITEM, WM_COMPAREITEM, WM_GETDLGCODE with a MSG, WM_MENUGETOBJECT and the list box drag messages
 *   WM_DROPOBJECT, WM_QUERYDROPOBJECT, WM_DRAGLOOP, WM_DRAGSELECT, WM_DRAGMOVE arrive with their record, the window
 *   procedure's result comes back; nothing of WM_MENUGETOBJECT comes back;
 * - CB_GETCOMBOBOXINFO: a 64-bit combo box fills the record when cbSize is its own size (a 64-bit sender's), a
 *   32-bit one on a 64-bit system always fills it (cbSize 0 too); a filled record comes back with the sender's
 *   record size in cbSize, one that was not keeps the sender's cbSize (a 32-bit sender of a 64-bit system: its
 *   record size in every case);
 * - WM_IME_CONTROL: the record of IMC_SETCANDIDATEPOS / IMC_SETCOMPOSITIONFONT / IMC_SETCOMPOSITIONWINDOW goes in,
 *   nothing comes back, the result does; IMC_GETCANDIDATEPOS / IMC_GETCOMPOSITIONFONT / IMC_GETCOMPOSITIONWINDOW
 *   give the receiver a buffer of its own, nothing comes back, and the sender 0 (between two 32-bit processes of a
 *   64-bit system Windows gave the receiver's result in one run and 0 in another; ours 0); the other commands go as
 *   they are;
 * - with lParam NULL, WM_DELETEITEM, WM_COMPAREITEM, WM_MENUGETOBJECT, the drag messages and the IMC_ commands of a
 *   record are not delivered (0, the last error unchanged); WM_GETDLGCODE, WM_BEGINDRAG and WM_IME_REQUEST are.
 * A 32-bit process of a 32-bit system (not measured, no such Windows here): CB_GETCOMBOBOXINFO as a 64-bit combo
 * box, IMC_GET* 0.
 * WM_IME_REQUEST posted, sent with SendNotifyMessage or SendMessageCallback, or posted to the thread of another
 * process fails with ERROR_MESSAGE_SYNC_ONLY; posted to a window of the own process (same or another thread) too.
 * Ours differs on purpose: WM_BEGINDRAG with a record is refused across processes on every path (send, post, notify,
 * callback, thread post), and WM_IME_REQUEST with a record sent (Windows hands the sender's address on, which the
 * receiving process cannot use). Within the process they are posted as on Windows.
 * A program "user32_apitest_peer.exe" next to this one (the other bitness) is a second receiver when present.
 */

#include "precomp.h"
#include <imm.h>
#include <versionhelpers.h>

#define MR_CLASS      L"MsgRecordsChild"
#define ID_COMBO      201
#define WM_MR_SEEN    (WM_APP + 20)  /* wParam: index; returns what the child saw, g_Seen[index] */
#define WM_MR_CLEAR   (WM_APP + 21)  /* wParam: the child's WM_IME_CONTROL result; lParam: the sender's record */
#define WM_MR_MARK    (WM_APP + 22)  /* posted: g_Seen[10] = 1, after everything sent or posted before it */
#define SP_CLASS      L"MsgRecordsSame"
#define MY_ERR        0xdead0000UL
#define SEEN_MAX      12
#define IME_PATTERN   0x4b180000
#define IME_ANSWER    0x5150

/* the child: g_Seen[0] = the message, [1] = 1 when lParam was not NULL, then the fields of the record, [10] the mark,
   [11] wParam */
static ULONG_PTR g_Seen[SEEN_MAX];
static ULONG g_SenderLow;   /* low 32 bits of the sender's record address */
static LRESULT g_ImeAnswer;

static BOOL IsWow64(void)
{
    BOOL Wow64 = FALSE;

    return IsWow64Process(GetCurrentProcess(), &Wow64) && Wow64;
}

static void Seen(UINT Msg, WPARAM wParam, LPARAM lParam)
{
    memset(g_Seen, 0, sizeof(g_Seen));
    g_Seen[0] = Msg;
    g_Seen[1] = lParam != 0;
    g_Seen[11] = wParam;
}

static LRESULT CALLBACK ChildProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_MR_SEEN:
            return wParam < SEEN_MAX ? (LRESULT)g_Seen[wParam] : 0;
        case WM_MR_CLEAR:
            memset(g_Seen, 0, sizeof(g_Seen));
            g_ImeAnswer = (LRESULT)wParam;
            g_SenderLow = (ULONG)lParam;
            return 1;
        case WM_MR_MARK:
            g_Seen[10] = 1;
            return 0;
        case WM_DELETEITEM:
        {
            DELETEITEMSTRUCT *d = (DELETEITEMSTRUCT *)lParam;
            Seen(Msg, wParam, lParam);
            if (d)
            {
                g_Seen[2] = d->CtlType;
                g_Seen[3] = d->CtlID;
                g_Seen[4] = d->itemID;
                g_Seen[5] = (ULONG_PTR)d->hwndItem;
                g_Seen[6] = d->itemData;
            }
            return TRUE;
        }
        case WM_COMPAREITEM:
        {
            COMPAREITEMSTRUCT *c = (COMPAREITEMSTRUCT *)lParam;
            Seen(Msg, wParam, lParam);
            if (!c)
                return 0x33;
            g_Seen[2] = c->CtlType;
            g_Seen[3] = c->CtlID;
            g_Seen[4] = (ULONG_PTR)c->hwndItem;
            g_Seen[5] = c->itemID1;
            g_Seen[6] = c->itemData1;
            g_Seen[7] = c->itemID2;
            g_Seen[8] = c->itemData2;
            g_Seen[9] = c->dwLocaleId;
            return c->itemData1 < c->itemData2 ? -1 : c->itemData1 > c->itemData2 ? 1 : 0;
        }
        case WM_GETDLGCODE:
        {
            MSG *m = (MSG *)lParam;
            Seen(Msg, wParam, lParam);
            if (m)
            {
                g_Seen[2] = (ULONG_PTR)m->hwnd;
                g_Seen[3] = m->message;
                g_Seen[4] = m->wParam;
                g_Seen[5] = m->lParam;
                g_Seen[6] = m->time;
                g_Seen[7] = (ULONG_PTR)(LONG_PTR)m->pt.x;
                g_Seen[8] = (ULONG_PTR)(LONG_PTR)m->pt.y;
            }
            return 0x1234;
        }
        case WM_MENUGETOBJECT:
        {
            MENUGETOBJECTINFO *g = (MENUGETOBJECTINFO *)lParam;
            Seen(Msg, wParam, lParam);
            if (g)
            {
                g_Seen[2] = g->dwFlags;
                g_Seen[3] = g->uPos;
                g_Seen[4] = (ULONG_PTR)g->hmenu;
                g_Seen[5] = (ULONG_PTR)g->riid;
                g_Seen[6] = (ULONG_PTR)g->pvObj;
            }
            return 0; /* MNGO_NOINTERFACE */
        }
        case WM_DROPOBJECT:
        case WM_QUERYDROPOBJECT:
        case WM_BEGINDRAG:
        case WM_DRAGLOOP:
        case WM_DRAGSELECT:
        case WM_DRAGMOVE:
        {
            DROPSTRUCT *p = (DROPSTRUCT *)lParam;
            Seen(Msg, wParam, lParam);
            /* the address is checked first: on Windows a WM_BEGINDRAG record is the sender's address */
            if (p && !IsBadReadPtr(p, sizeof(*p)))
            {
                g_Seen[2] = (ULONG_PTR)p->hwndSource;
                g_Seen[3] = (ULONG_PTR)p->hwndSink;
                g_Seen[4] = p->wFmt;
                g_Seen[5] = p->dwData;
                g_Seen[6] = (ULONG_PTR)(LONG_PTR)p->ptDrop.x;
                g_Seen[7] = (ULONG_PTR)(LONG_PTR)p->ptDrop.y;
                g_Seen[8] = p->dwControlData;
            }
            return 0x77;
        }
        case WM_IME_REQUEST:
        case WM_IME_CONTROL:
        {
            /* the sender's record: dword 0 a size, dword i IME_PATTERN + i. [2] = 1: lParam is mapped here, [4] = 1:
             * dword 1 is the sender's, [5] = 1: a copy at another address than the sender's (written: dwords 1..3,
             * WM_IME_CONTROL only), [6] = lParam, [7] = how many dwords of the pattern arrived */
            MEMORY_BASIC_INFORMATION mbi;
            DWORD *p = (DWORD *)lParam;
            ULONG_PTR Avail;
            ULONG i;
            Seen(Msg, wParam, lParam);
            g_Seen[6] = (ULONG_PTR)lParam;
            if (p && (ULONG_PTR)p > 0xffff && VirtualQuery(p, &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT &&
                (mbi.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE)) &&
                !(mbi.Protect & PAGE_GUARD) &&
                (Avail = ((ULONG_PTR)mbi.BaseAddress + mbi.RegionSize - (ULONG_PTR)p) / sizeof(DWORD)) >= 4)
            {
                g_Seen[2] = 1;
                g_Seen[4] = p[1] == IME_PATTERN + 1;
                for (i = 1; i < 64 && i < Avail && p[i] == IME_PATTERN + i; i++)
                    ;
                g_Seen[7] = i;
                if (Msg == WM_IME_CONTROL && (ULONG)lParam != g_SenderLow &&
                    (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
                {
                    g_Seen[5] = 1;
                    p[1] = 0x4b190001;
                    p[2] = 0x4b190002;
                    p[3] = 0x4b190003;
                }
            }
            return Msg == WM_IME_CONTROL ? g_ImeAnswer : IME_ANSWER;
        }
        case WM_DESTROY:
            PostQuitMessage(0);
            break;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void ChildProcess(const char *Title)
{
    WNDCLASSW wc = { 0 };
    WCHAR wTitle[80];
    HINSTANCE hInst = GetModuleHandleW(NULL);
    HWND Top, Wnd;
    MSG Msg;
    int i;

    wc.lpfnWndProc = ChildProc;
    wc.hInstance = hInst;
    wc.lpszClassName = MR_CLASS;
    RegisterClassW(&wc);
    for (i = 0; i < ARRAYSIZE(wTitle) - 1 && Title[i]; i++)
        wTitle[i] = (WCHAR)(unsigned char)Title[i];
    wTitle[i] = 0;

    Top = CreateWindowExW(0, MR_CLASS, L"", WS_OVERLAPPEDWINDOW, 0, 0, 640, 480, NULL, NULL, hInst, NULL);
    if (!Top)
        return;
    Wnd = CreateWindowExW(0, L"COMBOBOX", NULL, WS_CHILD | WS_VISIBLE | CBS_DROPDOWN, 10, 10, 200, 200, Top,
                          (HMENU)ID_COMBO, hInst, NULL);
    SendMessageW(Wnd, CB_ADDSTRING, 0, (LPARAM)L"alpha");

    /* the title last: the parent looks for it, everything is there then */
    SetWindowTextW(Top, wTitle);
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
}

static ULONG_PTR Got(HWND Top, int i)
{
    return (ULONG_PTR)SendMessageW(Top, WM_MR_SEEN, i, 0);
}

static void Clear(HWND Top, LRESULT ImeAnswer, const void *Record)
{
    SendMessageW(Top, WM_MR_CLEAR, (WPARAM)ImeAnswer, (LPARAM)Record);
}

/* a value the child saw, as far as the sender's LRESULT holds it */
#define GOT32(i) ((ULONG)Got(Top, (i)))

static void RecordRows(HWND Top, const char *Who)
{
    HWND Combo = GetDlgItem(Top, ID_COMBO);
    DELETEITEMSTRUCT d = { ODT_LISTBOX, 77, 5, NULL, 0x12345678 };
    COMPAREITEMSTRUCT c = { ODT_LISTBOX, 78, NULL, 1, 0x111, 2, 0x222, 0x409 };
    MSG m = { 0 };
    MENUGETOBJECTINFO g = { MNGOF_BOTTOMGAP, 3, NULL, (PVOID)0x1000, (PVOID)0x2000 };
    LRESULT Ret;

    d.hwndItem = Combo;
    Clear(Top, 0, NULL);
    SetLastError(MY_ERR);
    Ret = SendMessageW(Top, WM_DELETEITEM, 77, (LPARAM)&d);
    ok(Ret == TRUE, "%s: WM_DELETEITEM returned %Id\n", Who, Ret);
    ok(GetLastError() == MY_ERR, "%s: WM_DELETEITEM: the last error is %lu\n", Who, GetLastError());
    ok(Got(Top, 0) == WM_DELETEITEM && Got(Top, 1) && Got(Top, 11) == 77, "%s: WM_DELETEITEM did not arrive with a "
       "record (msg 0x%Ix, wParam %Iu)\n", Who, Got(Top, 0), Got(Top, 11));
    ok(Got(Top, 2) == ODT_LISTBOX && Got(Top, 3) == 77 && Got(Top, 4) == 5 && GOT32(5) == (ULONG)(ULONG_PTR)Combo &&
       Got(Top, 6) == 0x12345678, "%s: WM_DELETEITEM: the child saw %Iu %Iu %Iu %lx %Ix\n", Who, Got(Top, 2),
       Got(Top, 3), Got(Top, 4), GOT32(5), Got(Top, 6));

    c.hwndItem = Combo;
    Clear(Top, 0, NULL);
    SetLastError(MY_ERR);
    Ret = SendMessageW(Top, WM_COMPAREITEM, 78, (LPARAM)&c);
    ok(Ret == -1, "%s: WM_COMPAREITEM returned %Id\n", Who, Ret);
    ok(GetLastError() == MY_ERR, "%s: WM_COMPAREITEM: the last error is %lu\n", Who, GetLastError());
    ok(Got(Top, 0) == WM_COMPAREITEM && Got(Top, 2) == ODT_LISTBOX && Got(Top, 3) == 78 &&
       GOT32(4) == (ULONG)(ULONG_PTR)Combo && Got(Top, 5) == 1 && Got(Top, 6) == 0x111 && Got(Top, 7) == 2 &&
       Got(Top, 8) == 0x222 && Got(Top, 9) == 0x409, "%s: WM_COMPAREITEM: the child saw msg 0x%Ix: %Iu %Iu %lx %Iu "
       "%Ix %Iu %Ix %Ix\n", Who, Got(Top, 0), Got(Top, 2), Got(Top, 3), GOT32(4), Got(Top, 5), Got(Top, 6),
       Got(Top, 7), Got(Top, 8), Got(Top, 9));

    m.hwnd = Combo;
    m.message = WM_KEYDOWN;
    m.wParam = VK_TAB;
    m.lParam = 0x55;
    m.time = 0x1234567;
    m.pt.x = 33;
    m.pt.y = -44;
    Clear(Top, 0, NULL);
    SetLastError(MY_ERR);
    Ret = SendMessageW(Top, WM_GETDLGCODE, VK_TAB, (LPARAM)&m);
    ok(Ret == 0x1234, "%s: WM_GETDLGCODE returned 0x%Ix\n", Who, Ret);
    ok(GetLastError() == MY_ERR, "%s: WM_GETDLGCODE: the last error is %lu\n", Who, GetLastError());
    ok(Got(Top, 0) == WM_GETDLGCODE && Got(Top, 11) == VK_TAB && GOT32(2) == (ULONG)(ULONG_PTR)Combo &&
       Got(Top, 3) == WM_KEYDOWN && Got(Top, 4) == VK_TAB && Got(Top, 5) == 0x55 && Got(Top, 6) == 0x1234567 &&
       (LONG)GOT32(7) == 33 && (LONG)GOT32(8) == -44, "%s: WM_GETDLGCODE: the child saw msg 0x%Ix: %lx 0x%Ix %Iu "
       "0x%Ix 0x%Ix %ld,%ld\n", Who, Got(Top, 0), GOT32(2), Got(Top, 3), Got(Top, 4), Got(Top, 5), Got(Top, 6),
       (LONG)GOT32(7), (LONG)GOT32(8));

    Clear(Top, 0, NULL);
    SetLastError(MY_ERR);
    Ret = SendMessageW(Top, WM_MENUGETOBJECT, 0, (LPARAM)&g);
    ok(Ret == 0, "%s: WM_MENUGETOBJECT returned 0x%Ix\n", Who, Ret);
    ok(GetLastError() == MY_ERR, "%s: WM_MENUGETOBJECT: the last error is %lu\n", Who, GetLastError());
    ok(Got(Top, 0) == WM_MENUGETOBJECT && Got(Top, 2) == MNGOF_BOTTOMGAP && Got(Top, 3) == 3 && Got(Top, 4) == 0 &&
       Got(Top, 5) == 0x1000 && Got(Top, 6) == 0x2000, "%s: WM_MENUGETOBJECT: the child saw msg 0x%Ix: 0x%Ix %Iu "
       "%Ix %Ix %Ix\n", Who, Got(Top, 0), Got(Top, 2), Got(Top, 3), Got(Top, 4), Got(Top, 5), Got(Top, 6));
    ok(g.pvObj == (PVOID)0x2000 && g.riid == (PVOID)0x1000 && g.uPos == 3, "%s: WM_MENUGETOBJECT changed the "
       "sender's record: %p %p %u\n", Who, g.pvObj, g.riid, g.uPos);
}

static void DragRows(HWND Top, const char *Who)
{
    static const UINT Drags[] = { WM_DROPOBJECT, WM_QUERYDROPOBJECT, WM_DRAGLOOP, WM_DRAGSELECT, WM_DRAGMOVE };
    HWND Combo = GetDlgItem(Top, ID_COMBO);
    DROPSTRUCT p = { 0 };
    LRESULT Ret;
    ULONG i;

    p.hwndSource = Combo;
    p.hwndSink = Top;
    p.wFmt = 0x4243;
    p.dwData = 0x1357;
    p.ptDrop.x = 12;
    p.ptDrop.y = 34;
    p.dwControlData = 0x2468;
    for (i = 0; i < ARRAYSIZE(Drags); i++)
    {
        Clear(Top, 0, NULL);
        SetLastError(MY_ERR);
        Ret = SendMessageW(Top, Drags[i], 0x99, (LPARAM)&p);
        ok(Ret == 0x77, "%s: drag 0x%x returned 0x%Ix\n", Who, Drags[i], Ret);
        ok(GetLastError() == MY_ERR, "%s: drag 0x%x: the last error is %lu\n", Who, Drags[i], GetLastError());
        ok(Got(Top, 0) == Drags[i] && Got(Top, 11) == 0x99 && GOT32(2) == (ULONG)(ULONG_PTR)Combo &&
           GOT32(3) == (ULONG)(ULONG_PTR)Top && Got(Top, 4) == 0x4243 && Got(Top, 5) == 0x1357 &&
           (LONG)GOT32(6) == 12 && (LONG)GOT32(7) == 34 && Got(Top, 8) == 0x2468,
           "%s: drag 0x%x: the child saw msg 0x%Ix: %lx %lx 0x%Ix 0x%Ix %ld,%ld 0x%Ix\n", Who, Drags[i], Got(Top, 0),
           GOT32(2), GOT32(3), Got(Top, 4), Got(Top, 5), (LONG)GOT32(6), (LONG)GOT32(7), Got(Top, 8));
    }

    /* WM_BEGINDRAG with a record: ours refuses it (Windows hands the sender's address on) */
    if (!IsReactOS())
    {
        skip("%s: Windows hands the address of a WM_BEGINDRAG record on\n", Who);
        return;
    }
    Clear(Top, 0, NULL);
    SetLastError(MY_ERR);
    Ret = SendMessageW(Top, WM_BEGINDRAG, 0x99, (LPARAM)&p);
    ok(Ret == 0, "%s: WM_BEGINDRAG returned 0x%Ix\n", Who, Ret);
    ok(GetLastError() == ERROR_ACCESS_DENIED, "%s: WM_BEGINDRAG: the last error is %lu\n", Who, GetLastError());
    ok(Got(Top, 0) == 0, "%s: WM_BEGINDRAG arrived (0x%Ix)\n", Who, Got(Top, 0));
}

/* Recv32: the receiver is a 32-bit process; Wow64Recv: one on a 64-bit system */
static void ComboRows(HWND Top, const char *Who, BOOL Wow64Recv)
{
    HWND Combo = GetDlgItem(Top, ID_COMBO);
    COMBOBOXINFO cbi;
    BOOL Fills;
    LRESULT Ret;
    int Size;

    for (Size = sizeof(cbi); Size >= 0; Size -= sizeof(cbi))
    {
        /* a 64-bit combo box takes its own size, a 32-bit one of a 64-bit system any (measured on Windows); a 32-bit
           one of a 32-bit system: its own size */
        Fills = Wow64Recv || (Size == sizeof(cbi) && (sizeof(void *) == 8 || !IsWow64()));
        memset(&cbi, 0xab, sizeof(cbi));
        cbi.cbSize = Size;
        SetLastError(MY_ERR);
        Ret = SendMessageW(Combo, CB_GETCOMBOBOXINFO, 0, (LPARAM)&cbi);
        ok(GetLastError() == MY_ERR, "%s: CB_GETCOMBOBOXINFO, cbSize %d: the last error is %lu\n", Who, Size,
           GetLastError());
        /* a record that was filled has the sender's size in cbSize; a 32-bit sender of a 64-bit system always gets
           its size there */
        ok(cbi.cbSize == ((Fills || IsWow64()) ? sizeof(cbi) : (DWORD)Size), "%s: CB_GETCOMBOBOXINFO, cbSize %d: cbSize "
           "is now %lu\n", Who, Size, cbi.cbSize);
        if (Fills)
        {
            ok(Ret == TRUE, "%s: CB_GETCOMBOBOXINFO, cbSize %d, returned %Id\n", Who, Size, Ret);
            ok(cbi.hwndCombo == Combo && cbi.hwndList != NULL && cbi.hwndList != (HWND)(LONG_PTR)(LONG)0xabababab &&
               cbi.rcButton.right > cbi.rcButton.left, "%s: CB_GETCOMBOBOXINFO, cbSize %d: combo %p (%p) list %p "
               "button %ld-%ld\n", Who, Size, cbi.hwndCombo, Combo, cbi.hwndList, cbi.rcButton.left,
               cbi.rcButton.right);
        }
        else
        {
            ok(Ret == FALSE, "%s: CB_GETCOMBOBOXINFO, cbSize %d, returned %Id\n", Who, Size, Ret);
            ok(cbi.rcItem.left == (LONG)0xabababab && cbi.stateButton == 0xabababab, "%s: CB_GETCOMBOBOXINFO, cbSize "
               "%d: the record changed (state 0x%lx combo %p)\n", Who, Size, cbi.stateButton, cbi.hwndCombo);
        }
        if (!Size)
            break;
    }
}

static void ImeRows(HWND Top, const char *Who, BOOL Wow64Recv)
{
    static const struct { WPARAM wParam; BOOL Set; ULONG Dwords; } Records[] =
    {
        { IMC_GETCANDIDATEPOS, FALSE, 0 },
        { IMC_SETCANDIDATEPOS, TRUE, sizeof(CANDIDATEFORM) / sizeof(DWORD) },
        { IMC_GETCOMPOSITIONFONT, FALSE, 0 },
        { IMC_SETCOMPOSITIONFONT, TRUE, sizeof(LOGFONTW) / sizeof(DWORD) },
        { IMC_GETCOMPOSITIONWINDOW, FALSE, 0 },
        { IMC_SETCOMPOSITIONWINDOW, TRUE, sizeof(COMPOSITIONFORM) / sizeof(DWORD) },
    };
    /* IMC_GETCONVERSIONMODE, IMC_GETOPENSTATUS (not in our imm.h), IMC_GETSTATUSWINDOWPOS */
    static const WPARAM Scalars[] = { 0x0001, 0x0005, IMC_GETSTATUSWINDOWPOS };
    DWORD Buf[64];
    LRESULT Ret;
    ULONG i, k;

    for (i = 0; i < ARRAYSIZE(Records); i++)
    {
        Buf[0] = sizeof(Buf);
        for (k = 1; k < ARRAYSIZE(Buf); k++)
            Buf[k] = IME_PATTERN + k;
        Clear(Top, IME_ANSWER, Buf);
        SetLastError(MY_ERR);
        Ret = SendMessageW(Top, WM_IME_CONTROL, Records[i].wParam, (LPARAM)Buf);
        ok(GetLastError() == MY_ERR, "%s: IMC 0x%Ix: the last error is %lu\n", Who, Records[i].wParam, GetLastError());
        /* IMC_GET*: 0; between two 32-bit processes of a 64-bit system Windows gave the receiver's result in one run
           and 0 in another (ours: 0) */
        if (Records[i].Set)
            ok(Ret == IME_ANSWER, "%s: IMC 0x%Ix returned 0x%Ix\n", Who, Records[i].wParam, Ret);
        else
            ok(Ret == 0 || (!IsReactOS() && IsWow64() && Wow64Recv && Ret == IME_ANSWER),
               "%s: IMC 0x%Ix returned 0x%Ix\n", Who, Records[i].wParam, Ret);
        ok(Got(Top, 0) == WM_IME_CONTROL && Got(Top, 11) == Records[i].wParam && Got(Top, 2) && Got(Top, 5),
           "%s: IMC 0x%Ix did not arrive as a copy (msg 0x%Ix mapped %Iu copy %Iu)\n", Who, Records[i].wParam,
           Got(Top, 0), Got(Top, 2), Got(Top, 5));
        if (Records[i].Set)
            ok(Got(Top, 4) && Got(Top, 7) == Records[i].Dwords, "%s: IMC 0x%Ix: the child saw %Iu dwords of the "
               "record\n", Who, Records[i].wParam, Got(Top, 7));
        else
            ok(!Got(Top, 4), "%s: IMC 0x%Ix: the child saw the sender's record\n", Who, Records[i].wParam);
        for (k = 1; k < ARRAYSIZE(Buf) && Buf[k] == IME_PATTERN + k; k++)
            ;
        ok(k == ARRAYSIZE(Buf), "%s: IMC 0x%Ix: the sender's record changed at dword %lu\n", Who, Records[i].wParam,
           k);
    }
    for (i = 0; i < ARRAYSIZE(Scalars); i++)
    {
        for (k = 0; k < 2; k++)
        {
            Clear(Top, IME_ANSWER, NULL);
            Ret = SendMessageW(Top, WM_IME_CONTROL, Scalars[i], k ? 0x1234 : 0);
            ok(Ret == IME_ANSWER, "%s: IMC 0x%Ix, lParam %lu, returned 0x%Ix\n", Who, Scalars[i], k, Ret);
            ok(Got(Top, 0) == WM_IME_CONTROL && Got(Top, 6) == (k ? 0x1234 : 0), "%s: IMC 0x%Ix, lParam %lu: the "
               "child saw msg 0x%Ix lParam 0x%Ix\n", Who, Scalars[i], k, Got(Top, 0), Got(Top, 6));
        }
    }

    /* WM_IME_REQUEST with a record: ours refuses it (Windows hands the sender's address on) */
    if (!IsReactOS())
    {
        skip("%s: Windows hands the address of a WM_IME_REQUEST record on\n", Who);
        return;
    }
    for (i = IMR_COMPOSITIONWINDOW; i <= IMR_DOCUMENTFEED; i++)
    {
        Buf[0] = sizeof(Buf);
        for (k = 1; k < ARRAYSIZE(Buf); k++)
            Buf[k] = IME_PATTERN + k;
        Clear(Top, IME_ANSWER, Buf);
        SetLastError(MY_ERR);
        Ret = SendMessageW(Top, WM_IME_REQUEST, i, (LPARAM)Buf);
        ok(Ret == 0, "%s: IMR %lu returned 0x%Ix\n", Who, i, Ret);
        ok(GetLastError() == ERROR_ACCESS_DENIED, "%s: IMR %lu: the last error is %lu\n", Who, i, GetLastError());
        ok(Got(Top, 0) == 0, "%s: IMR %lu arrived (0x%Ix)\n", Who, i, Got(Top, 0));
    }
}

/* Waits until the child has handled everything sent or posted to it before; FALSE: it did not in time */
static BOOL Flush(HWND Top)
{
    DWORD Start = GetTickCount();

    if (!PostMessageW(Top, WM_MR_MARK, 0, 0))
        return FALSE;
    while (!Got(Top, 10))
    {
        if (GetTickCount() - Start > 5000)
            return FALSE;
        Sleep(10);
    }
    return TRUE;
}

/* WM_BEGINDRAG and WM_IME_REQUEST with a record to another process on the other paths. WM_IME_REQUEST: Windows
   refuses it there itself (ERROR_MESSAGE_SYNC_ONLY), ours the same. WM_BEGINDRAG: Windows hands the address on, ours
   refuses it (ERROR_ACCESS_DENIED), as a send */
static void AddressRows(HWND Top, const char *Who)
{
    static const struct { UINT Msg; WPARAM wParam; DWORD Error; BOOL OursOnly; } Cases[] =
    {
        { WM_BEGINDRAG, 0x99, ERROR_ACCESS_DENIED, TRUE },
        { WM_IME_REQUEST, IMR_COMPOSITIONWINDOW, ERROR_MESSAGE_SYNC_ONLY, FALSE },
        { WM_IME_REQUEST, IMR_DOCUMENTFEED, ERROR_MESSAGE_SYNC_ONLY, FALSE },
    };
    DWORD Buf[16] = { sizeof(Buf) };
    DWORD Thread = GetWindowThreadProcessId(Top, NULL);
    BOOL Ret;
    ULONG i, Path;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        if (Cases[i].OursOnly && !IsReactOS())
        {
            skip("%s: Windows hands the address of a 0x%x record on, on every path\n", Who, Cases[i].Msg);
            continue;
        }
        /* 0 PostMessage, 1 SendNotifyMessage, 2 SendMessageCallback, 3 PostThreadMessage */
        for (Path = 0; Path < 4; Path++)
        {
            Clear(Top, IME_ANSWER, NULL);
            SetLastError(MY_ERR);
            Ret = Path == 0 ? PostMessageW(Top, Cases[i].Msg, Cases[i].wParam, (LPARAM)Buf) :
                  Path == 1 ? SendNotifyMessageW(Top, Cases[i].Msg, Cases[i].wParam, (LPARAM)Buf) :
                  Path == 2 ? SendMessageCallbackW(Top, Cases[i].Msg, Cases[i].wParam, (LPARAM)Buf, NULL, 0) :
                              PostThreadMessageW(Thread, Cases[i].Msg, Cases[i].wParam, (LPARAM)Buf);
            ok(!Ret, "%s: 0x%x (0x%Ix) with a record, path %lu, worked\n", Who, Cases[i].Msg, Cases[i].wParam, Path);
            ok(GetLastError() == Cases[i].Error, "%s: 0x%x (0x%Ix) with a record, path %lu: the last error is "
               "%lu\n", Who, Cases[i].Msg, Cases[i].wParam, Path, GetLastError());
            ok(Flush(Top), "%s: path %lu: the child did not answer\n", Who, Path);
            ok(Got(Top, 0) == 0, "%s: 0x%x (0x%Ix) with a record, path %lu, arrived\n", Who, Cases[i].Msg,
               Cases[i].wParam, Path);
        }
    }
}

/* the same process: the messages go as before, lParam as it is (Windows: the same) */
static UINT g_SameMsg;
static WPARAM g_SameWParam;
static LPARAM g_SameLParam;
static HANDLE g_SameReady, g_SameDone;
static HWND g_SameOther;

static LRESULT CALLBACK SameProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_BEGINDRAG || Msg == WM_IME_REQUEST)
    {
        g_SameMsg = Msg;
        g_SameWParam = wParam;
        g_SameLParam = lParam;
        if (g_SameDone)
            SetEvent(g_SameDone);
        return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static DWORD WINAPI SameThread(LPVOID Param)
{
    MSG Msg;

    UNREFERENCED_PARAMETER(Param);
    g_SameOther = CreateWindowExW(0, SP_CLASS, L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL,
                                  GetModuleHandleW(NULL), NULL);
    SetEvent(g_SameReady);
    while (g_SameOther && GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
    return 0;
}

/* Path 0: PostMessage, 1: SendNotifyMessage, 2: SendMessageCallback (no callback) */
static BOOL SameSend(HWND Target, ULONG Path, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    return Path == 0 ? PostMessageW(Target, Msg, wParam, lParam) :
           Path == 1 ? SendNotifyMessageW(Target, Msg, wParam, lParam) :
                       SendMessageCallbackW(Target, Msg, wParam, lParam, NULL, 0);
}

static void SameRow(HWND Target, BOOL OtherThread, ULONG Path, UINT Msg, WPARAM wParam, BOOL Delivered)
{
    const char *Where = OtherThread ? "another thread" : "this thread";
    DWORD Buf[16] = { sizeof(Buf) };
    DWORD Error;
    BOOL Ret, Arrived;
    MSG m;

    g_SameMsg = 0;
    if (g_SameDone)
        ResetEvent(g_SameDone);
    SetLastError(MY_ERR);
    Ret = SameSend(Target, Path, Msg, wParam, (LPARAM)Buf);
    Error = GetLastError();
    if (OtherThread)
        Arrived = WaitForSingleObject(g_SameDone, Delivered ? 5000 : 300) == WAIT_OBJECT_0;
    else
    {
        while (PeekMessageW(&m, Target, 0, 0, PM_REMOVE))
            DispatchMessageW(&m);
        Arrived = g_SameMsg != 0;
    }
    trace("%s: 0x%x path %lu: returned %d, last error %lu, arrived %d\n", Where, Msg, Path, Ret, Error, Arrived);
    if (Delivered)
    {
        ok(Ret, "%s: 0x%x path %lu failed with %lu\n", Where, Msg, Path, Error);
        ok(Arrived && g_SameMsg == Msg && g_SameWParam == wParam && g_SameLParam == (LPARAM)Buf,
           "%s: 0x%x path %lu arrived as 0x%x (0x%Ix, %p)\n", Where, Msg, Path, g_SameMsg, g_SameWParam,
           (void *)g_SameLParam);
    }
    else
    {
        ok(!Ret && Error == ERROR_MESSAGE_SYNC_ONLY, "%s: 0x%x path %lu returned %d, the last error %lu\n", Where, Msg,
           Path, Ret, Error);
        ok(!Arrived, "%s: 0x%x path %lu arrived\n", Where, Msg, Path);
    }
}

static void SameProcessRows(void)
{
    /* Delivered[path]: WM_IME_REQUEST, Windows refuses a post of it within the process too */
    static const struct { UINT Msg; WPARAM wParam; BOOL Delivered[3]; } Cases[] =
    {
        { WM_BEGINDRAG, 0x99, { TRUE, TRUE, TRUE } },
        { WM_IME_REQUEST, IMR_COMPOSITIONWINDOW, { FALSE, FALSE, FALSE } },
    };
    WNDCLASSW wc = { 0 };
    HANDLE Thread;
    HWND Own;
    ULONG i, Path;

    wc.lpfnWndProc = SameProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = SP_CLASS;
    RegisterClassW(&wc);
    Own = CreateWindowExW(0, SP_CLASS, L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance, NULL);
    ok(Own != NULL, "the window of this thread was not created\n");
    if (!Own)
        return;

    /* a window of this thread */
    for (i = 0; i < ARRAYSIZE(Cases); i++)
        for (Path = 0; Path < 3; Path++)
            SameRow(Own, FALSE, Path, Cases[i].Msg, Cases[i].wParam, Cases[i].Delivered[Path]);

    /* a window of another thread of this process */
    g_SameReady = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_SameDone = CreateEventW(NULL, FALSE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, SameThread, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (Thread && WaitForSingleObject(g_SameReady, 10000) == WAIT_OBJECT_0 && g_SameOther)
    {
        for (i = 0; i < ARRAYSIZE(Cases); i++)
            for (Path = 0; Path < 3; Path++)
                SameRow(g_SameOther, TRUE, Path, Cases[i].Msg, Cases[i].wParam, Cases[i].Delivered[Path]);
        PostMessageW(g_SameOther, WM_QUIT, 0, 0);
    }
    else
        ok(FALSE, "the window of another thread was not created\n");
    if (Thread)
    {
        WaitForSingleObject(Thread, 10000);
        CloseHandle(Thread);
    }
    CloseHandle(g_SameReady);
    CloseHandle(g_SameDone);
    g_SameDone = NULL;
    DestroyWindow(Own);
}

/* lParam NULL: the message goes as it is, or not at all (measured on Windows) */
static void NullRows(HWND Top, const char *Who)
{
    static const struct { UINT Msg; WPARAM wParam; BOOL Delivered; LRESULT Ret; } Cases[] =
    {
        { WM_DELETEITEM, 77, FALSE, 0 },
        { WM_COMPAREITEM, 78, FALSE, 0 },
        { WM_GETDLGCODE, VK_TAB, TRUE, 0x1234 },
        { WM_MENUGETOBJECT, 0, FALSE, 0 },
        { WM_DROPOBJECT, 0x99, FALSE, 0 },
        { WM_QUERYDROPOBJECT, 0x99, FALSE, 0 },
        { WM_BEGINDRAG, 0x99, TRUE, 0x77 },
        { WM_DRAGLOOP, 0x99, FALSE, 0 },
        { WM_DRAGSELECT, 0x99, FALSE, 0 },
        { WM_DRAGMOVE, 0x99, FALSE, 0 },
        { WM_IME_CONTROL, IMC_GETCANDIDATEPOS, FALSE, 0 },
        { WM_IME_CONTROL, IMC_SETCANDIDATEPOS, FALSE, 0 },
        { WM_IME_CONTROL, IMC_GETCOMPOSITIONFONT, FALSE, 0 },
        { WM_IME_CONTROL, IMC_SETCOMPOSITIONFONT, FALSE, 0 },
        { WM_IME_CONTROL, IMC_GETCOMPOSITIONWINDOW, FALSE, 0 },
        { WM_IME_CONTROL, IMC_SETCOMPOSITIONWINDOW, FALSE, 0 },
        { WM_IME_REQUEST, IMR_COMPOSITIONWINDOW, TRUE, IME_ANSWER },
        { WM_IME_REQUEST, IMR_RECONVERTSTRING, TRUE, IME_ANSWER },
        { WM_IME_REQUEST, IMR_DOCUMENTFEED, TRUE, IME_ANSWER },
    };
    LRESULT Ret;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        Clear(Top, IME_ANSWER, NULL);
        SetLastError(MY_ERR);
        Ret = SendMessageW(Top, Cases[i].Msg, Cases[i].wParam, 0);
        ok(GetLastError() == MY_ERR, "%s: 0x%x with lParam NULL: the last error is %lu\n", Who, Cases[i].Msg,
           GetLastError());
        ok(Ret == Cases[i].Ret, "%s: 0x%x (0x%Ix) with lParam NULL returned 0x%Ix\n", Who, Cases[i].Msg,
           Cases[i].wParam, Ret);
        ok((Got(Top, 0) == Cases[i].Msg && !Got(Top, 1)) == Cases[i].Delivered, "%s: 0x%x (0x%Ix) with lParam NULL: "
           "the child saw msg 0x%Ix lParam %Iu\n", Who, Cases[i].Msg, Cases[i].wParam, Got(Top, 0), Got(Top, 1));
    }
}

static void RunWith(const char *Exe, const char *Who, BOOL Wow64Recv)
{
    CHAR CmdLine[MAX_PATH + 100], Title[64];
    WCHAR wTitle[64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HWND Top = NULL;
    DWORD Start;
    int i;

    sprintf(Title, "MsgRecordsChild_%lu", GetCurrentProcessId());
    sprintf(CmdLine, "\"%s\" MessageMarshalRecords child %s", Exe, Title);
    for (i = 0; Title[i]; i++)
        wTitle[i] = (WCHAR)Title[i];
    wTitle[i] = 0;
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("%s: CreateProcess failed with %lu\n", Who, GetLastError());
        return;
    }
    for (Start = GetTickCount(); !Top && GetTickCount() - Start < 15000; )
    {
        Top = FindWindowW(MR_CLASS, wTitle);
        if (!Top)
            Sleep(20);
    }
    ok(Top != NULL, "%s: the child window was not found\n", Who);
    if (Top)
    {
        RecordRows(Top, Who);
        DragRows(Top, Who);
        ComboRows(Top, Who, Wow64Recv);
        ImeRows(Top, Who, Wow64Recv);
        NullRows(Top, Who);
        AddressRows(Top, Who);
    }
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

START_TEST(MessageMarshalRecords)
{
    CHAR Path[MAX_PATH], *Slash;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        ChildProcess(argv[3]);
        return;
    }
    SameProcessRows();
    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    /* the child of the same program: 32-bit on a 64-bit system when this one is */
    RunWith(Path, "another process", IsWow64());
    Slash = strrchr(Path, '\\');
    if (Slash && (SIZE_T)(Slash - Path) + sizeof("\\user32_apitest_peer.exe") <= sizeof(Path))
    {
        strcpy(Slash + 1, "user32_apitest_peer.exe");
        if (GetFileAttributesA(Path) != INVALID_FILE_ATTRIBUTES)
            RunWith(Path, "a process of the other bitness", sizeof(void *) == 8);
        else
            trace("no %s: one bitness only\n", Path);
    }
}
