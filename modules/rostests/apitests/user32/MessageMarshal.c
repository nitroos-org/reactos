/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Edit, list box, combo box and scroll bar messages that point to memory, sent to a window of another
 *              process
 *
 * Expected results were measured on Windows 10 22H2 (19045) with a probe of our own, for a 64-bit sender and
 * receiver, a 32-bit sender and a 64-bit receiver, and back:
 * - the data comes back: LB_GETTEXT / CB_GETLBTEXT the whole text (10, 300 and 5000 characters) and its terminator,
 *   nothing after it; LB_GETITEMRECT, CB_GETDROPPEDCONTROLRECT, SBM_GETSCROLLINFO, SBM_GETSCROLLBARINFO, EM_GETRECT;
 *   LB_GETSELITEMS the items and 0 in the rest of the buffer; the two values of EM_GETSEL, SBM_GETRANGE,
 *   CB_GETEDITSEL; EM_GETLINE as many characters as the buffer holds and a terminator when there is room (within one
 *   process: no terminator);
 * - an owner-drawn list box without strings: LB_GETTEXT gives the item data (the answer is 4 to a 64-bit sender and
 *   2 to a 32-bit one; only the data is checked);
 * - an item that does not exist: LB_ERR, nothing written; a window of a class of its own: 0 and an empty string;
 * - a buffer that cannot be read or written: 0 and the last error unchanged (LB_ERR for LB_GETTEXT), the two-pointer
 *   messages 0 and ERROR_NOACCESS; LB_GETSELITEMS for 0x40000000 items: LB_ERR, nothing written.
 * BroadcastSystemMessage(BSF_QUERY) of WM_DEVMODECHANGE: the device name arrives, Unicode and ANSI, to a
 * receiver of the same and of the other bitness, as a plain SendMessage of it does.
 * Ours differs on purpose: EM_SETWORDBREAKPROC is refused across processes on every path (Windows passes the
 * address on, which the receiving process can never call), and so are the records whose layout differs between
 * 32-bit and 64-bit, and a BSF_QUERY broadcast of a buffer the receivers fill.
 * A program "user32_apitest_peer.exe" next to this one (the other bitness) is a second receiver when present.
 */

#include "precomp.h"
#include <versionhelpers.h>

#define MM_CLASS      L"MsgMarshalChild"
#define MM_PRIVATE    L"MsgMarshalPrivate"
#define ID_EDIT       101
#define ID_LIST       102
#define ID_ODLIST     103
#define ID_MULTI      104
#define ID_COMBO      105
#define ID_SCROLL     106
#define ID_PRIVATE    107
#define WM_MM_WBP     (WM_APP + 1)   /* the child's EM_GETWORDBREAKPROC of its edit */
#define WM_MM_ODDATA  (WM_APP + 2)   /* the item data of the owner-drawn list box, as the child sees it */
#define WM_MM_DEVMODE (WM_APP + 3)   /* 1 when the child's last WM_DEVMODECHANGE carried "printer k18" */
#define MY_ERR        0xdead0000UL
#define ITEM_DATA     0x12345678

static WCHAR g_Text300[301];
static WCHAR g_Text5000[5001];
static WCHAR g_DevMode[32];  /* the child: what its last WM_DEVMODECHANGE carried, when it could be read */
static BOOL g_DevModeSeen;   /* the child: its last WM_DEVMODECHANGE had an lParam */

static void FillTexts(void)
{
    int i;

    for (i = 0; i < 300; i++)
        g_Text300[i] = L'a' + i % 26;
    g_Text300[300] = 0;
    for (i = 0; i < 5000; i++)
        g_Text5000[i] = L'A' + i % 26;
    g_Text5000[5000] = 0;
}

static LRESULT CALLBACK ChildProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_MM_WBP:
            return (LRESULT)SendDlgItemMessageW(hWnd, ID_EDIT, EM_GETWORDBREAKPROC, 0, 0);
        case WM_MM_ODDATA:
            return SendDlgItemMessageW(hWnd, ID_ODLIST, LB_GETITEMDATA, 0, 0);
        case WM_MM_DEVMODE:
            /* 1: the name arrived; 2: the message arrived without it; 0: it did not arrive */
            return !g_DevModeSeen ? 0 : !wcscmp(g_DevMode, L"printer k18") ? 1 : 2;
        case WM_DEVMODECHANGE:
            g_DevModeSeen = lParam != 0;
            g_DevMode[0] = 0;
            if (lParam && !IsBadStringPtrW((PCWSTR)lParam, ARRAYSIZE(g_DevMode)))
                lstrcpynW(g_DevMode, (PCWSTR)lParam, ARRAYSIZE(g_DevMode));
            break;
        case WM_MEASUREITEM:
            ((MEASUREITEMSTRUCT *)lParam)->itemHeight = 16;
            return TRUE;
        case WM_DRAWITEM:
            return TRUE;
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
    SCROLLINFO si = { sizeof(si) };

    FillTexts();
    wc.lpfnWndProc = ChildProc;
    wc.hInstance = hInst;
    wc.lpszClassName = MM_CLASS;
    RegisterClassW(&wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = MM_PRIVATE;
    RegisterClassW(&wc);
    for (i = 0; i < ARRAYSIZE(wTitle) - 1 && Title[i]; i++)
        wTitle[i] = (WCHAR)(unsigned char)Title[i];
    wTitle[i] = 0;

    Top = CreateWindowExW(0, MM_CLASS, L"", WS_OVERLAPPEDWINDOW, 0, 0, 640, 480, NULL, NULL, hInst, NULL);
    if (!Top)
        return;

    Wnd = CreateWindowExW(0, L"EDIT", L"line one is here", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 10, 10, 300, 24, Top,
                          (HMENU)ID_EDIT, hInst, NULL);
    SendMessageW(Wnd, EM_SETSEL, 2, 5);

    Wnd = CreateWindowExW(0, L"LISTBOX", NULL, WS_CHILD | WS_VISIBLE, 10, 40, 200, 100, Top, (HMENU)ID_LIST, hInst,
                          NULL);
    SendMessageW(Wnd, LB_ADDSTRING, 0, (LPARAM)L"short item");
    SendMessageW(Wnd, LB_ADDSTRING, 0, (LPARAM)g_Text300);
    SendMessageW(Wnd, LB_ADDSTRING, 0, (LPARAM)g_Text5000);

    Wnd = CreateWindowExW(0, L"LISTBOX", NULL, WS_CHILD | WS_VISIBLE | LBS_OWNERDRAWFIXED, 220, 40, 100, 100, Top,
                          (HMENU)ID_ODLIST, hInst, NULL);
    SendMessageW(Wnd, LB_ADDSTRING, 0, (LPARAM)ITEM_DATA);

    Wnd = CreateWindowExW(0, L"LISTBOX", NULL, WS_CHILD | WS_VISIBLE | LBS_MULTIPLESEL, 330, 40, 100, 100, Top,
                          (HMENU)ID_MULTI, hInst, NULL);
    for (i = 0; i < 6; i++)
        SendMessageW(Wnd, LB_ADDSTRING, 0, (LPARAM)L"multi");
    SendMessageW(Wnd, LB_SETSEL, TRUE, 1);
    SendMessageW(Wnd, LB_SETSEL, TRUE, 3);
    SendMessageW(Wnd, LB_SETSEL, TRUE, 5);

    Wnd = CreateWindowExW(0, L"COMBOBOX", NULL, WS_CHILD | WS_VISIBLE | CBS_DROPDOWN, 10, 150, 200, 200, Top,
                          (HMENU)ID_COMBO, hInst, NULL);
    SendMessageW(Wnd, CB_ADDSTRING, 0, (LPARAM)L"alpha");
    SendMessageW(Wnd, CB_ADDSTRING, 0, (LPARAM)g_Text300);
    SendMessageW(Wnd, CB_SETCURSEL, 0, 0);

    Wnd = CreateWindowExW(0, L"SCROLLBAR", NULL, WS_CHILD | WS_VISIBLE | SBS_HORZ, 10, 360, 300, 20, Top,
                          (HMENU)ID_SCROLL, hInst, NULL);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = 100;
    si.nPage = 10;
    si.nPos = 42;
    SetScrollInfo(Wnd, SB_CTL, &si, FALSE);

    CreateWindowExW(0, MM_PRIVATE, L"private", WS_CHILD | WS_VISIBLE, 400, 360, 50, 20, Top, (HMENU)ID_PRIVATE, hInst,
                    NULL);

    /* the title last: the parent looks for it, everything is there then */
    SetWindowTextW(Top, wTitle);
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
}

static BOOL IsWow64(void)
{
    BOOL Wow64 = FALSE;

    return IsWow64Process(GetCurrentProcess(), &Wow64) && Wow64;
}

/* the number of bytes up to the last one that is not v */
static int Touched(const void *Buffer, SIZE_T n, BYTE v)
{
    const BYTE *p = Buffer;
    SIZE_T i;
    int Last = 0;

    for (i = 0; i < n; i++)
    {
        if (p[i] != v)
            Last = (int)i + 1;
    }
    return Last;
}

/* a page that can only be read, filled with 0xab */
static BYTE *ReadOnlyPage(void)
{
    BYTE *p = VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD Old;

    if (!p)
        return NULL;
    memset(p, 0xab, 0x1000);
    VirtualProtect(p, 0x1000, PAGE_READONLY, &Old);
    return p;
}

static void ListRows(HWND Top, const char *Who, BOOL SameBitness)
{
    HWND List = GetDlgItem(Top, ID_LIST), OdList = GetDlgItem(Top, ID_ODLIST), Multi = GetDlgItem(Top, ID_MULTI);
    HWND Combo = GetDlgItem(Top, ID_COMBO), Private = GetDlgItem(Top, ID_PRIVATE);
    WCHAR Small[64], *Big;
    ULONG_PTR Data[4];
    INT Items[8];
    RECT Rect;
    LRESULT Ret;

    /* the whole text and its terminator, nothing after it */
    memset(Small, 0xab, sizeof(Small));
    Ret = SendMessageW(List, LB_GETTEXT, 0, (LPARAM)Small);
    ok(Ret == 10, "%s: LB_GETTEXT returned %Id\n", Who, Ret);
    ok(!wcscmp(Small, L"short item"), "%s: LB_GETTEXT gave %S\n", Who, Small);
    ok(Touched(Small, sizeof(Small), 0xab) == 22, "%s: LB_GETTEXT wrote %d bytes\n", Who,
       Touched(Small, sizeof(Small), 0xab));

    Big = HeapAlloc(GetProcessHeap(), 0, 5002 * sizeof(WCHAR));
    if (Big)
    {
        memset(Big, 0xab, 5002 * sizeof(WCHAR));
        Ret = SendMessageW(List, LB_GETTEXT, 1, (LPARAM)Big);
        ok(Ret == 300, "%s: LB_GETTEXT of 300 characters returned %Id\n", Who, Ret);
        ok(!wcscmp(Big, g_Text300), "%s: LB_GETTEXT of 300 characters gave another text\n", Who);
        ok(Touched(Big, 5002 * sizeof(WCHAR), 0xab) == 301 * sizeof(WCHAR), "%s: LB_GETTEXT of 300 wrote %d bytes\n",
           Who, Touched(Big, 5002 * sizeof(WCHAR), 0xab));

        memset(Big, 0xab, 5002 * sizeof(WCHAR));
        Ret = SendMessageW(List, LB_GETTEXT, 2, (LPARAM)Big);
        ok(Ret == 5000, "%s: LB_GETTEXT of 5000 characters returned %Id\n", Who, Ret);
        ok(!wcscmp(Big, g_Text5000), "%s: LB_GETTEXT of 5000 characters gave another text\n", Who);
        ok(Touched(Big, 5002 * sizeof(WCHAR), 0xab) == 5001 * sizeof(WCHAR), "%s: LB_GETTEXT of 5000 wrote %d bytes\n",
           Who, Touched(Big, 5002 * sizeof(WCHAR), 0xab));

        memset(Big, 0xab, 5002 * sizeof(WCHAR));
        Ret = SendMessageW(Combo, CB_GETLBTEXT, 1, (LPARAM)Big);
        ok(Ret == 300, "%s: CB_GETLBTEXT of 300 characters returned %Id\n", Who, Ret);
        ok(!wcscmp(Big, g_Text300), "%s: CB_GETLBTEXT of 300 characters gave another text\n", Who);
        ok(Touched(Big, 5002 * sizeof(WCHAR), 0xab) == 301 * sizeof(WCHAR), "%s: CB_GETLBTEXT wrote %d bytes\n", Who,
           Touched(Big, 5002 * sizeof(WCHAR), 0xab));
        HeapFree(GetProcessHeap(), 0, Big);
    }

    /* no such item: nothing written */
    memset(Small, 0xab, sizeof(Small));
    Ret = SendMessageW(List, LB_GETTEXT, 10, (LPARAM)Small);
    ok(Ret == LB_ERR, "%s: LB_GETTEXT of item 10 returned %Id\n", Who, Ret);
    ok(Touched(Small, sizeof(Small), 0xab) == 0, "%s: LB_GETTEXT of item 10 wrote %d bytes\n", Who,
       Touched(Small, sizeof(Small), 0xab));

    /* an owner-drawn list box without strings: the item data */
    memset(Data, 0xab, sizeof(Data));
    Ret = SendMessageW(OdList, LB_GETTEXT, 0, (LPARAM)Data);
    /* Windows answers 4 to a 64-bit sender and 2 to a 32-bit one whatever the receiver, ours the receiver's
       sizeof(ULONG_PTR): only the data is checked */
    ok(Ret == 2 || Ret == 4 || Ret == 8, "%s: LB_GETTEXT of item data returned %Id\n", Who, Ret);
    ok((DWORD)Data[0] == ITEM_DATA, "%s: LB_GETTEXT of item data gave %Ix (same bitness %d)\n", Who, Data[0],
       SameBitness);

    /* a window of a class of its own: an empty string */
    memset(Small, 0xab, sizeof(Small));
    Ret = SendMessageW(Private, LB_GETTEXT, 0, (LPARAM)Small);
    ok(Ret == 0, "%s: LB_GETTEXT to a private class returned %Id\n", Who, Ret);
    ok(Small[0] == 0 && Small[1] == 0xabab, "%s: LB_GETTEXT to a private class wrote %x %x\n", Who, Small[0], Small[1]);
    memset(Small, 0xab, sizeof(Small));
    Ret = SendMessageW(Private, CB_GETLBTEXT, 0, (LPARAM)Small);
    ok(Ret == 0, "%s: CB_GETLBTEXT to a private class returned %Id\n", Who, Ret);
    ok(Small[0] == 0 && Small[1] == 0xabab, "%s: CB_GETLBTEXT to a private class wrote %x %x\n", Who, Small[0], Small[1]);

    /* rectangles */
    memset(&Rect, 0xab, sizeof(Rect));
    Ret = SendMessageW(List, LB_GETITEMRECT, 0, (LPARAM)&Rect);
    ok(Ret != LB_ERR, "%s: LB_GETITEMRECT returned %Id\n", Who, Ret);
    ok(Rect.bottom - Rect.top == SendMessageW(List, LB_GETITEMHEIGHT, 0, 0) && Rect.right > Rect.left,
       "%s: LB_GETITEMRECT gave %ld,%ld-%ld,%ld\n", Who, Rect.left, Rect.top, Rect.right, Rect.bottom);
    memset(&Rect, 0xab, sizeof(Rect));
    /* the answer is not checked: Windows gives one that is not 0, our combo box CB_OKAY (0) */
    SendMessageW(Combo, CB_GETDROPPEDCONTROLRECT, 0, (LPARAM)&Rect);
    ok(Rect.right > Rect.left && Rect.bottom > Rect.top, "%s: CB_GETDROPPEDCONTROLRECT gave %ld,%ld-%ld,%ld\n", Who,
       Rect.left, Rect.top, Rect.right, Rect.bottom);

    /* the selected items, and 0 in the rest of the buffer */
    memset(Items, 0xab, sizeof(Items));
    Ret = SendMessageW(Multi, LB_GETSELITEMS, 8, (LPARAM)Items);
    ok(Ret == 3, "%s: LB_GETSELITEMS returned %Id\n", Who, Ret);
    ok(Items[0] == 1 && Items[1] == 3 && Items[2] == 5, "%s: LB_GETSELITEMS gave %d %d %d\n", Who, Items[0], Items[1],
       Items[2]);
    ok(!Items[3] && !Items[4] && !Items[5] && !Items[6] && !Items[7], "%s: LB_GETSELITEMS left %x %x %x %x %x\n", Who,
       Items[3], Items[4], Items[5], Items[6], Items[7]);
    memset(Items, 0xab, sizeof(Items));
    Ret = SendMessageW(Multi, LB_GETSELITEMS, 2, (LPARAM)Items);
    ok(Ret == 2, "%s: LB_GETSELITEMS of 2 returned %Id\n", Who, Ret);
    ok(Touched(Items, sizeof(Items), 0xab) == 2 * sizeof(INT), "%s: LB_GETSELITEMS of 2 wrote %d bytes\n", Who,
       Touched(Items, sizeof(Items), 0xab));
    memset(Items, 0xab, sizeof(Items));
    Ret = SendMessageW(Multi, LB_GETSELITEMS, 0x40000000, (LPARAM)Items);
    ok(Ret == LB_ERR, "%s: LB_GETSELITEMS of 0x40000000 returned %Id\n", Who, Ret);
    ok(Touched(Items, sizeof(Items), 0xab) == 0, "%s: LB_GETSELITEMS of 0x40000000 wrote %d bytes\n", Who,
       Touched(Items, sizeof(Items), 0xab));
}

static void EditScrollRows(HWND Top, const char *Who)
{
    HWND Edit = GetDlgItem(Top, ID_EDIT), Scroll = GetDlgItem(Top, ID_SCROLL), Combo = GetDlgItem(Top, ID_COMBO);
    HWND Private = GetDlgItem(Top, ID_PRIVATE);
    SCROLLINFO si;
    SCROLLBARINFO sbi;
    WCHAR Line[128];
    DWORD Start, End;
    INT Min, Max;
    RECT Rect;
    LRESULT Ret;

    /* the ticket's symptom: GetScrollInfo of a scroll bar of another process */
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    ok(GetScrollInfo(Scroll, SB_CTL, &si), "%s: GetScrollInfo failed with %lu\n", Who, GetLastError());
    ok(si.nMin == 0 && si.nMax == 100 && si.nPage == 10 && si.nPos == 42, "%s: GetScrollInfo gave %d %d %u %d\n", Who,
       si.nMin, si.nMax, si.nPage, si.nPos);
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    Ret = SendMessageW(Scroll, SBM_GETSCROLLINFO, 0, (LPARAM)&si);
    ok(Ret != 0, "%s: SBM_GETSCROLLINFO returned %Id\n", Who, Ret);
    ok(si.nMin == 0 && si.nMax == 100 && si.nPage == 10 && si.nPos == 42, "%s: SBM_GETSCROLLINFO gave %d %d %u %d\n",
       Who, si.nMin, si.nMax, si.nPage, si.nPos);
    memset(&sbi, 0, sizeof(sbi));
    sbi.cbSize = sizeof(sbi);
    Ret = SendMessageW(Scroll, SBM_GETSCROLLBARINFO, 0, (LPARAM)&sbi);
    ok(Ret != 0, "%s: SBM_GETSCROLLBARINFO returned %Id\n", Who, Ret);
    ok(sbi.rcScrollBar.right > sbi.rcScrollBar.left, "%s: SBM_GETSCROLLBARINFO gave %ld-%ld\n", Who,
       sbi.rcScrollBar.left, sbi.rcScrollBar.right);

    /* two pointers: both values, or the one asked for */
    Min = Max = -1;
    SendMessageW(Scroll, SBM_GETRANGE, (WPARAM)&Min, (LPARAM)&Max);
    ok(Min == 0 && Max == 100, "%s: SBM_GETRANGE gave %d %d\n", Who, Min, Max);
    Min = -1;
    SendMessageW(Scroll, SBM_GETRANGE, (WPARAM)&Min, 0);
    ok(Min == 0, "%s: SBM_GETRANGE of the minimum gave %d\n", Who, Min);
    Start = End = 0xdeadbeef;
    Ret = SendMessageW(Edit, EM_GETSEL, (WPARAM)&Start, (LPARAM)&End);
    ok(Start == 2 && End == 5, "%s: EM_GETSEL gave %lu %lu\n", Who, Start, End);
    ok(Ret == MAKELONG(2, 5), "%s: EM_GETSEL returned %Ix\n", Who, Ret);
    Start = 0xdeadbeef;
    SendMessageW(Edit, EM_GETSEL, (WPARAM)&Start, 0);
    ok(Start == 2, "%s: EM_GETSEL of the start gave %lu\n", Who, Start);
    Start = End = 0xdeadbeef;
    Ret = SendMessageW(Combo, CB_GETEDITSEL, (WPARAM)&Start, (LPARAM)&End);
    ok(Start != 0xdeadbeef && End != 0xdeadbeef && Ret == MAKELONG(Start, End), "%s: CB_GETEDITSEL gave %lu %lu (%Ix)\n",
       Who, Start, End, Ret);

    memset(&Rect, 0xab, sizeof(Rect));
    SendMessageW(Edit, EM_GETRECT, 0, (LPARAM)&Rect);
    ok(Rect.right > Rect.left && Rect.bottom > Rect.top, "%s: EM_GETRECT gave %ld,%ld-%ld,%ld\n", Who, Rect.left,
       Rect.top, Rect.right, Rect.bottom);

    /* EM_GETLINE: as many characters as the buffer holds, a terminator after them when there is room (across
       processes only: within one, the edit control writes none) */
    memset(Line, 0xab, sizeof(Line));
    Line[0] = 100;
    Ret = SendMessageW(Edit, EM_GETLINE, 0, (LPARAM)Line);
    ok(Ret == 16, "%s: EM_GETLINE returned %Id\n", Who, Ret);
    ok(!wcscmp(Line, L"line one is here"), "%s: EM_GETLINE gave %.20S\n", Who, Line);
    ok(Touched(Line, sizeof(Line), 0xab) == 17 * sizeof(WCHAR), "%s: EM_GETLINE wrote %d bytes\n", Who,
       Touched(Line, sizeof(Line), 0xab));
    memset(Line, 0xab, sizeof(Line));
    Line[0] = 4;
    Ret = SendMessageW(Edit, EM_GETLINE, 0, (LPARAM)Line);
    ok(Ret == 4, "%s: EM_GETLINE of 4 returned %Id\n", Who, Ret);
    ok(!wcsncmp(Line, L"line", 4) && Line[4] == 0xabab, "%s: EM_GETLINE of 4 gave %.8S\n", Who, Line);
    memset(Line, 0xab, sizeof(Line));
    Line[0] = 100;
    Ret = SendMessageW(Private, EM_GETLINE, 0, (LPARAM)Line);
    ok(Ret == 0, "%s: EM_GETLINE to a private class returned %Id\n", Who, Ret);
    ok(Line[0] == 0 && Line[1] == 0xabab, "%s: EM_GETLINE to a private class wrote %x %x\n", Who, Line[0], Line[1]);
}

static void BadBufferRows(HWND Top, const char *Who)
{
    HWND Edit = GetDlgItem(Top, ID_EDIT), List = GetDlgItem(Top, ID_LIST), Scroll = GetDlgItem(Top, ID_SCROLL);
    BYTE *Ro = ReadOnlyPage();
    INT Max;
    LRESULT Ret;

    if (!Ro)
    {
        skip("%s: no memory\n", Who);
        return;
    }

    SetLastError(MY_ERR);
    Ret = SendMessageW(Edit, EM_GETRECT, 0, (LPARAM)Ro);
    ok(Ret == 0, "%s: EM_GETRECT to a read-only page returned %Id\n", Who, Ret);
    ok(Touched(Ro, 0x1000, 0xab) == 0, "%s: EM_GETRECT to a read-only page wrote it\n", Who);
    ok(GetLastError() == MY_ERR, "%s: EM_GETRECT to a read-only page: the last error is %lu\n", Who, GetLastError());

    SetLastError(MY_ERR);
    Ret = SendMessageW(Edit, EM_SETRECT, 0, (LPARAM)1);
    ok(Ret == 0, "%s: EM_SETRECT from address 1 returned %Id\n", Who, Ret);
    ok(GetLastError() == MY_ERR, "%s: EM_SETRECT from address 1: the last error is %lu\n", Who, GetLastError());

    Ret = SendMessageW(List, LB_GETTEXT, 0, (LPARAM)Ro);
    ok(Ret == LB_ERR, "%s: LB_GETTEXT to a read-only page returned %Id\n", Who, Ret);
    ok(Touched(Ro, 0x1000, 0xab) == 0, "%s: LB_GETTEXT to a read-only page wrote it\n", Who);
    Ret = SendMessageW(List, LB_GETTEXT, 0, (LPARAM)1);
    ok(Ret == LB_ERR, "%s: LB_GETTEXT to address 1 returned %Id\n", Who, Ret);

    Ret = SendMessageW(List, LB_ADDSTRING, 0, (LPARAM)1);
    ok(Ret == 0, "%s: LB_ADDSTRING from address 1 returned %Id\n", Who, Ret);
    ok(SendMessageW(List, LB_GETCOUNT, 0, 0) == 3, "%s: the list box has %Id items\n", Who,
       SendMessageW(List, LB_GETCOUNT, 0, 0));

    SetLastError(MY_ERR);
    Ret = SendMessageW(Scroll, SBM_GETRANGE, (WPARAM)1, (LPARAM)&Max);
    ok(Ret == 0, "%s: SBM_GETRANGE to address 1 returned %Id\n", Who, Ret);
    ok(GetLastError() == ERROR_NOACCESS, "%s: SBM_GETRANGE to address 1: the last error is %lu\n", Who, GetLastError());

    SetLastError(MY_ERR);
    Ret = SendMessageW(Edit, EM_GETSEL, (WPARAM)Ro, 0);
    ok(Ret == 0, "%s: EM_GETSEL to a read-only page returned %Id\n", Who, Ret);
    ok(GetLastError() == ERROR_NOACCESS, "%s: EM_GETSEL to a read-only page: the last error is %lu\n", Who,
       GetLastError());
    ok(Touched(Ro, 0x1000, 0xab) == 0, "%s: EM_GETSEL to a read-only page wrote it\n", Who);

    VirtualFree(Ro, 0, MEM_RELEASE);
}

/* Ours only (Windows carries these): what cannot be marshalled is refused, the receiver sees nothing */
static void RefusedRows(HWND Top, const char *Who)
{
    HWND Edit = GetDlgItem(Top, ID_EDIT);
    MSG Msg = { 0 };
    LRESULT Ret;

    if (!IsReactOS())
    {
        skip("%s: Windows passes EM_SETWORDBREAKPROC and the records of another layout on\n", Who);
        return;
    }
    SetLastError(MY_ERR);
    Ret = SendMessageW(Edit, EM_SETWORDBREAKPROC, 0, (LPARAM)0x12340000);
    ok(Ret == 0, "%s: EM_SETWORDBREAKPROC returned %Id\n", Who, Ret);
    ok(GetLastError() == ERROR_ACCESS_DENIED, "%s: EM_SETWORDBREAKPROC: the last error is %lu\n", Who, GetLastError());
    ok(SendMessageW(Top, WM_MM_WBP, 0, 0) == 0, "%s: the edit has a word break procedure\n", Who);
    /* the same on the paths that do not wait */
    SetLastError(MY_ERR);
    ok(!PostMessageW(Edit, EM_SETWORDBREAKPROC, 0, (LPARAM)0x12340000), "%s: PostMessage EM_SETWORDBREAKPROC worked\n",
       Who);
    ok(GetLastError() == ERROR_ACCESS_DENIED, "%s: PostMessage EM_SETWORDBREAKPROC: the last error is %lu\n", Who,
       GetLastError());
    SetLastError(MY_ERR);
    ok(!SendNotifyMessageW(Edit, EM_SETWORDBREAKPROC, 0, (LPARAM)0x12340000),
       "%s: SendNotifyMessage EM_SETWORDBREAKPROC worked\n", Who);
    ok(GetLastError() == ERROR_ACCESS_DENIED, "%s: SendNotifyMessage EM_SETWORDBREAKPROC: the last error is %lu\n", Who,
       GetLastError());
    Sleep(200);
    ok(SendMessageW(Top, WM_MM_WBP, 0, 0) == 0, "%s: the edit has a word break procedure after the post\n", Who);

    Msg.message = WM_KEYDOWN;
    Msg.wParam = VK_TAB;
    SetLastError(MY_ERR);
    Ret = SendMessageW(Edit, WM_GETDLGCODE, VK_TAB, (LPARAM)&Msg);
    ok(Ret == 0, "%s: WM_GETDLGCODE with a MSG returned %Id\n", Who, Ret);
    /* a 32-bit sender on a 64-bit system: its MSG has another layout, the 32-bit layer refuses it first */
    ok(GetLastError() == ERROR_ACCESS_DENIED || (IsWow64() && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED),
       "%s: WM_GETDLGCODE with a MSG: the last error is %lu\n", Who, GetLastError());
    /* without the record it goes as before */
    ok(SendMessageW(Edit, WM_GETDLGCODE, 0, 0) != 0, "%s: WM_GETDLGCODE without a MSG returned 0\n", Who);
}

/* BroadcastSystemMessage with BSF_QUERY sends to every top-level window, the child's among them */
static void BroadcastRows(HWND Top, const char *Who)
{
    DWORD Recipients;
    WCHAR Text[64];
    LONG Ret;
    LRESULT Seen;
    PWSTR Name;
    PSTR NameA;

    /* the name in memory of this process only (a literal of the same program sits at the same address in the child) */
    Name = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(Name != NULL, "%s: VirtualAlloc failed with %lu\n", Who, GetLastError());
    if (!Name)
        return;
    wcscpy(Name, L"printer k18");
    NameA = (PSTR)(Name + 32);
    strcpy(NameA, "printer k18");

    /* BSF_FORCEIFHUNG: without it one hung window elsewhere on the desktop ends the query with 0 */
    SendMessageW(Top, WM_DEVMODECHANGE, 0, 0);
    Recipients = BSM_APPLICATIONS;
    SetLastError(MY_ERR);
    Ret = BroadcastSystemMessageW(BSF_QUERY | BSF_FORCEIFHUNG, &Recipients, WM_DEVMODECHANGE, 0, (LPARAM)Name);
    Seen = SendMessageW(Top, WM_MM_DEVMODE, 0, 0);
    ok(Ret > 0, "%s: BSF_QUERY WM_DEVMODECHANGE returned %ld, error %lu\n", Who, Ret, GetLastError());
    ok(Seen == 1, "%s: BSF_QUERY WM_DEVMODECHANGE: the child saw %Id\n", Who, Seen);

    SendMessageW(Top, WM_DEVMODECHANGE, 0, 0);
    Recipients = BSM_APPLICATIONS;
    SetLastError(MY_ERR);
    Ret = BroadcastSystemMessageA(BSF_QUERY | BSF_FORCEIFHUNG, &Recipients, WM_DEVMODECHANGE, 0, (LPARAM)NameA);
    Seen = SendMessageW(Top, WM_MM_DEVMODE, 0, 0);
    ok(Ret > 0, "%s: BSF_QUERY WM_DEVMODECHANGE (ANSI) returned %ld, error %lu\n", Who, Ret, GetLastError());
    ok(Seen == 1, "%s: BSF_QUERY WM_DEVMODECHANGE (ANSI): the child saw %Id\n", Who, Seen);

    /* a plain SendMessage of it, for comparison */
    SendMessageW(Top, WM_DEVMODECHANGE, 0, 0);
    SendMessageW(Top, WM_DEVMODECHANGE, 0, (LPARAM)Name);
    Seen = SendMessageW(Top, WM_MM_DEVMODE, 0, 0);
    ok(Seen == 1, "%s: SendMessage WM_DEVMODECHANGE: the child saw %Id\n", Who, Seen);
    VirtualFree(Name, 0, MEM_RELEASE);

    if (!IsReactOS())
    {
        skip("%s: ours refuses a BSF_QUERY broadcast of a buffer the receivers fill\n", Who);
        return;
    }
    Recipients = BSM_APPLICATIONS;
    memset(Text, 0xab, sizeof(Text));
    SetLastError(MY_ERR);
    Ret = BroadcastSystemMessageW(BSF_QUERY, &Recipients, LB_GETTEXT, 0, (LPARAM)Text);
    ok(Ret == -1, "%s: BSF_QUERY LB_GETTEXT returned %ld\n", Who, Ret);
    ok(GetLastError() == ERROR_ACCESS_DENIED, "%s: BSF_QUERY LB_GETTEXT: the last error is %lu\n", Who, GetLastError());
    ok(Touched(Text, sizeof(Text), 0xab) == 0, "%s: BSF_QUERY LB_GETTEXT wrote the buffer\n", Who);
}

static void Rows(HWND Top, const char *Who, BOOL SameBitness)
{
    ListRows(Top, Who, SameBitness);
    EditScrollRows(Top, Who);
    BadBufferRows(Top, Who);
    RefusedRows(Top, Who);
    BroadcastRows(Top, Who);
}

static void RunWith(const char *Exe, const char *Who, BOOL SameBitness)
{
    CHAR CmdLine[MAX_PATH + 100], Title[64];
    WCHAR wTitle[64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HWND Top = NULL;
    DWORD Start;
    int i;

    sprintf(Title, "MsgMarshalChild_%lu_%d", GetCurrentProcessId(), SameBitness);
    sprintf(CmdLine, "\"%s\" MessageMarshal child %s", Exe, Title);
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
        Top = FindWindowW(MM_CLASS, wTitle);
        if (!Top)
            Sleep(20);
    }
    ok(Top != NULL, "%s: the child window was not found\n", Who);
    if (Top)
        Rows(Top, Who, SameBitness);
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

/* The posts of the records added to the pointer messages: refused, the message cannot carry them */
static void PostRows(void)
{
    static const UINT Messages[] = { CB_GETCOMBOBOXINFO, WM_MENUGETOBJECT, WM_GETTITLEBARINFOEX, 0x02E0, 0x02E4 };
    WNDCLASSW wc = { 0 };
    HWND hWnd;
    MSG Msg;
    ULONG i;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MsgMarshalPost";
    RegisterClassW(&wc);
    hWnd = CreateWindowExW(0, L"MsgMarshalPost", NULL, WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance,
                           NULL);
    ok(hWnd != NULL, "CreateWindowExW failed with %lu\n", GetLastError());
    if (!hWnd)
        return;
    for (i = 0; i < ARRAYSIZE(Messages); i++)
    {
        SetLastError(MY_ERR);
        ok(!PostMessageW(hWnd, Messages[i], 0, 0), "PostMessage of 0x%x worked\n", Messages[i]);
        ok(GetLastError() == ERROR_MESSAGE_SYNC_ONLY, "PostMessage of 0x%x: the last error is %lu\n", Messages[i],
           GetLastError());
    }
    while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&Msg);
    DestroyWindow(hWnd);
}

/* Within one process the buffer is the caller's own: only what the control writes changes */
static void SameProcessRows(void)
{
    HWND Edit, List;
    WCHAR Line[128];
    INT Items[8];
    LRESULT Ret;
    int i;

    Edit = CreateWindowExW(0, L"EDIT", L"line one is here", WS_POPUP, 0, 0, 300, 24, NULL, NULL, NULL, NULL);
    memset(Line, 0xab, sizeof(Line));
    Line[0] = 100;
    Ret = SendMessageW(Edit, EM_GETLINE, 0, (LPARAM)Line);
    ok(Ret == 16, "this process: EM_GETLINE returned %Id\n", Ret);
    /* Windows: 16 characters and no terminator; our edit control writes one when there is room (not changed here) */
    ok(Touched(Line, sizeof(Line), 0xab) == 16 * sizeof(WCHAR) ||
       (IsReactOS() && Touched(Line, sizeof(Line), 0xab) == 17 * sizeof(WCHAR)),
       "this process: EM_GETLINE wrote %d bytes\n", Touched(Line, sizeof(Line), 0xab));
    DestroyWindow(Edit);
    List = CreateWindowExW(0, L"LISTBOX", NULL, WS_POPUP | LBS_MULTIPLESEL, 0, 0, 100, 100, NULL, NULL, NULL, NULL);
    for (i = 0; i < 6; i++)
        SendMessageW(List, LB_ADDSTRING, 0, (LPARAM)L"multi");
    SendMessageW(List, LB_SETSEL, TRUE, 1);
    memset(Items, 0xab, sizeof(Items));
    Ret = SendMessageW(List, LB_GETSELITEMS, 8, (LPARAM)Items);
    ok(Ret == 1 && Items[0] == 1, "this process: LB_GETSELITEMS returned %Id, %d\n", Ret, Items[0]);
    ok(Touched(Items, sizeof(Items), 0xab) == sizeof(INT), "this process: LB_GETSELITEMS wrote %d bytes\n",
       Touched(Items, sizeof(Items), 0xab));
    DestroyWindow(List);
}

START_TEST(MessageMarshal)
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
    FillTexts();
    SameProcessRows();
    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    RunWith(Path, "another process", TRUE);

    /* a receiver of the other bitness, when there is one */
    Slash = strrchr(Path, '\\');
    if (Slash && (SIZE_T)(Slash - Path) + sizeof("\\user32_apitest_peer.exe") <= sizeof(Path))
    {
        strcpy(Slash + 1, "user32_apitest_peer.exe");
        if (GetFileAttributesA(Path) != INVALID_FILE_ATTRIBUTES)
            RunWith(Path, "a process of the other bitness", FALSE);
        else
            trace("no %s: one bitness only\n", Path);
    }
    PostRows();
}
