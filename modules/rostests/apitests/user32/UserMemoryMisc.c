/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Menu bar information without leftovers in the padding, GetMessage, SetSysColors and a caption text
 *
 * One child process per row (see usermemoryrow.h). The checks are "the call fails, or succeeds with consistent
 * data, and the system stays up". Nothing here asserts how Windows answers.
 */

#include "precomp.h"
#include "../include/usermemoryrow.h"
#define CHECK UM_CHECK
#define ROW_PASS UM_ROW_PASS


#ifdef _WIN64
#define BAD_KERNEL_PTR ((PVOID)(ULONG_PTR)0xFFFF800000001000ULL)
#else
#define BAD_KERNEL_PTR NULL /* a 32-bit process has no address that win32k would take for a kernel one */
#endif

static PVOID MapNoAccess(void)
{
    return VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS);
}

static int RowMenuBarInfoPadding(void)
{
    MENUBARINFO mbi;
    HWND hWnd;
    HMENU hMenu;
    PBYTE p = (PBYTE)&mbi;
    size_t i, From, FlagsAt;
    DWORD Flags;

    hMenu = CreateMenu();
    CHECK(hMenu && AppendMenuW(hMenu, MF_STRING, 1, L"x"));
    hWnd = CreateWindowExW(0, L"STATIC", L"w", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, NULL, hMenu, NULL, NULL);
    CHECK(hWnd != NULL);

    memset(&mbi, 0xCC, sizeof(mbi));
    mbi.cbSize = sizeof(mbi);
    CHECK(GetMenuBarInfo(hWnd, OBJID_MENU, 0, &mbi));

    /* the gaps between the members, and the bits of the flags that no member uses */
    From = FIELD_OFFSET(MENUBARINFO, rcBar) + sizeof(mbi.rcBar);
    for (i = From; i < FIELD_OFFSET(MENUBARINFO, hMenu); i++)
        CHECK(p[i] == 0);
    FlagsAt = FIELD_OFFSET(MENUBARINFO, hwndMenu) + sizeof(mbi.hwndMenu);
    for (i = FlagsAt + sizeof(DWORD); i < sizeof(mbi); i++)
        CHECK(p[i] == 0);
    memcpy(&Flags, p + FlagsAt, sizeof(Flags));
    CHECK((Flags & ~3u) == 0);

    DestroyWindow(hWnd);
    return ROW_PASS;
}

/* A message of the queue comes with the result of the call that matches it, a quit message gives 0 */
static int RowGetMessageQuit(void)
{
    MSG msg;
    BOOL Ret;
    PVOID Bad;

    PostThreadMessageW(GetCurrentThreadId(), WM_APP, 1, 2);
    Ret = GetMessageW(&msg, NULL, WM_APP, WM_APP);
    CHECK(Ret == TRUE && msg.message == WM_APP && msg.wParam == 1 && msg.lParam == 2);

    PostQuitMessage(7);
    Ret = GetMessageW(&msg, NULL, 0, 0);
    CHECK(Ret == FALSE && msg.message == WM_QUIT && msg.wParam == 7);

    /* a buffer that cannot take the message: the call fails */
    Bad = MapNoAccess();
    CHECK(Bad != NULL);
    PostThreadMessageW(GetCurrentThreadId(), WM_APP, 0, 0);
    SetLastError(0);
    Ret = GetMessageW(Bad, NULL, WM_APP, WM_APP);
    CHECK(Ret != TRUE);
    return ROW_PASS;
}

/* Colours: kernel or unusable arrays fail, an index outside the table is skipped, values stay as they were */
static int RowSetSysColors(void)
{
    INT Index = COLOR_BTNFACE;
    COLORREF Cur = GetSysColor(COLOR_BTNFACE), Same = Cur;
    PVOID Bad = MapNoAccess();
    INT Both[2] = { 0x7FFFFFF0, COLOR_BTNFACE };
    COLORREF Vals[2];

    CHECK(Bad != NULL);
    CHECK(!SetSysColors(1, (INT *)Bad, &Same));
    CHECK(!SetSysColors(1, &Index, (COLORREF *)Bad));
    if (BAD_KERNEL_PTR)
    {
        CHECK(!SetSysColors(1, (INT *)BAD_KERNEL_PTR, &Same));
        CHECK(!SetSysColors(1, &Index, (COLORREF *)BAD_KERNEL_PTR));
    }
    /* an index that is not one of the colours does nothing, the colour after it is set */
    Vals[0] = 0x123456;
    Vals[1] = Same;
    CHECK(SetSysColors(2, Both, Vals));
    CHECK(GetSysColor(COLOR_BTNFACE) == Cur);
    return ROW_PASS;
}

/* A caption drawn with a text that is usable */
static int RowDrawCaptionText(void)
{
    HWND hWnd;
    HDC hDC;
    RECT rc = { 0, 0, 200, 24 };
    BOOL (WINAPI *pDrawCaptionTempW)(HWND, HDC, const RECT *, HFONT, HICON, PCWSTR, UINT);

    pDrawCaptionTempW = (PVOID)GetProcAddress(GetModuleHandleW(L"user32.dll"), "DrawCaptionTempW");
    if (!pDrawCaptionTempW)
        return ROW_PASS; /* not there: nothing to draw with */
    hWnd = CreateWindowExW(0, L"STATIC", L"w", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, NULL, NULL, NULL, NULL);
    CHECK(hWnd != NULL);
    hDC = GetDC(hWnd);
    CHECK(hDC != NULL);
    CHECK(pDrawCaptionTempW(NULL, hDC, &rc, NULL, NULL, L"Caption text", DC_TEXT | DC_ACTIVE));
    ReleaseDC(hWnd, hDC);
    DestroyWindow(hWnd);
    return ROW_PASS;
}

static const USERMEMORY_ROW g_Rows[] =
{
    { "menubarinfo_padding", RowMenuBarInfoPadding },
    { "getmessage_quit", RowGetMessageQuit },
    { "setsyscolors", RowSetSysColors },
    { "drawcaption_text", RowDrawCaptionText },
};

USERMEMORY_MAIN(UserMemoryMisc)
