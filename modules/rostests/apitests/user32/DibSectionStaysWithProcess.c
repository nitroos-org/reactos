/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Icons, cursors, the clipboard and DDE with bitmaps that are DIB sections
 *
 * One child process per row ("<this program> DibSectionStaysWithProcess child <row>"); the parent reads the exit
 * code: 0 is a pass, a line number is the check that failed. Nothing here asserts how Windows answers beyond
 * what a program can rely on: an icon is made from copies of DIB sections, a bitmap put on the clipboard can be
 * read by another process after the setter deleted its own, and a bitmap posted by DDE reaches the receiver.
 */

#include "precomp.h"
#include <dde.h>

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

typedef struct
{
    const char *Name;
    int (*Fn)(void);
} ROW;

static HBITMAP MakeDib(HDC hdc, int cx, int cy, int bpp, PVOID *ppvBits)
{
    struct
    {
        BITMAPINFOHEADER bmiHeader;
        RGBQUAD bmiColors[2];
    } bmi;

    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = cx;
    bmi.bmiHeader.biHeight = cy;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = bpp;
    bmi.bmiHeader.biCompression = BI_RGB;
    if (bpp == 1)
    {
        bmi.bmiColors[1].rgbRed = bmi.bmiColors[1].rgbGreen = bmi.bmiColors[1].rgbBlue = 255;
        bmi.bmiHeader.biClrUsed = 2;
    }
    return CreateDIBSection(hdc, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, ppvBits, NULL, 0);
}

static void FillGreen(PULONG pBits, int Count)
{
    int i;

    for (i = 0; i < Count; i++)
        pBits[i] = 0xFF00C81E; /* opaque, R = 0x1E, G = 0xC8, B = 0x00 */
}

/* An icon or cursor made from DIB sections draws after the DIB sections are gone */
static int RowIconFromDibSections(void)
{
    HDC hdc = GetDC(NULL), hdcMem;
    PVOID pvColor, pvMask;
    HBITMAP hbmColor, hbmMask, hbmDst, hbmOld;
    ICONINFO ii, back;
    HICON hIcon;
    COLORREF Before, After;

    CHECK(hdc != NULL);
    hbmColor = MakeDib(hdc, 32, 32, 32, &pvColor);
    hbmMask = MakeDib(hdc, 32, 32, 1, &pvMask);
    CHECK(hbmColor && hbmMask);
    FillGreen(pvColor, 32 * 32);
    memset(pvMask, 0, 32 * 4);

    memset(&ii, 0, sizeof(ii));
    ii.fIcon = TRUE;
    ii.hbmMask = hbmMask;
    ii.hbmColor = hbmColor;
    hIcon = CreateIconIndirect(&ii);
    CHECK(hIcon != NULL);

    /* The DIB sections go, with their memory */
    CHECK(DeleteObject(hbmColor));
    CHECK(DeleteObject(hbmMask));

    CHECK(GetIconInfo(hIcon, &back));
    DeleteObject(back.hbmColor);
    DeleteObject(back.hbmMask);

    hdcMem = CreateCompatibleDC(hdc);
    hbmDst = CreateCompatibleBitmap(hdc, 32, 32);
    CHECK(hdcMem && hbmDst);
    hbmOld = SelectObject(hdcMem, hbmDst);
    PatBlt(hdcMem, 0, 0, 32, 32, WHITENESS);
    Before = GetPixel(hdcMem, 16, 16);
    CHECK(DrawIconEx(hdcMem, 0, 0, hIcon, 32, 32, 0, NULL, DI_NORMAL));
    After = GetPixel(hdcMem, 16, 16);
    CHECK(After != Before);

    SelectObject(hdcMem, hbmOld);
    DeleteObject(hbmDst);
    DeleteDC(hdcMem);
    CHECK(DestroyIcon(hIcon));
    ReleaseDC(NULL, hdc);
    return 0;
}

static int RowCursorFromDibSections(void)
{
    HDC hdc = GetDC(NULL);
    PVOID pvColor, pvMask, pvAnd;
    HBITMAP hbmColor, hbmMask, hbmAnd;
    ICONINFO ii;
    HCURSOR hCur, hOld;
    BYTE Xor[32 * 4];

    CHECK(hdc != NULL);
    hbmColor = MakeDib(hdc, 32, 32, 32, &pvColor);
    hbmMask = MakeDib(hdc, 32, 32, 1, &pvMask);
    CHECK(hbmColor && hbmMask);
    FillGreen(pvColor, 32 * 32);
    memset(pvMask, 0, 32 * 4);

    memset(&ii, 0, sizeof(ii));
    ii.fIcon = FALSE;
    ii.xHotspot = 3;
    ii.yHotspot = 4;
    ii.hbmMask = hbmMask;
    ii.hbmColor = hbmColor;
    hCur = CreateIconIndirect(&ii);
    CHECK(hCur != NULL);
    CHECK(DeleteObject(hbmColor));
    CHECK(DeleteObject(hbmMask));

    hOld = SetCursor(hCur);
    SetCursor(hOld);
    CHECK(DestroyCursor(hCur));

    /* CreateCursor with the bits of a DIB section, which goes right after */
    hbmAnd = MakeDib(hdc, 32, 32, 1, &pvAnd);
    CHECK(hbmAnd != NULL);
    memset(pvAnd, 0xFF, 32 * 4);
    memset(Xor, 0, sizeof(Xor));
    hCur = CreateCursor(GetModuleHandleW(NULL), 1, 1, 32, 32, pvAnd, Xor);
    CHECK(hCur != NULL);
    CHECK(DeleteObject(hbmAnd));
    hOld = SetCursor(hCur);
    SetCursor(hOld);
    CHECK(DestroyCursor(hCur));
    ReleaseDC(NULL, hdc);
    return 0;
}

/* The reader of the clipboard bitmap: a second process */
static int RowClipboardReader(void)
{
    HBITMAP hbm;
    BITMAP bm;
    HDC hdc, hdcMem;
    HBITMAP hbmOld;
    COLORREF Pixel;
    int i;

    for (i = 0; i < 50; i++)
    {
        if (OpenClipboard(NULL))
            break;
        Sleep(100);
    }
    CHECK(i < 50);
    hbm = GetClipboardData(CF_BITMAP);
    CHECK(hbm != NULL);
    CHECK(GetObjectW(hbm, sizeof(bm), &bm) == sizeof(bm));
    CHECK(bm.bmWidth == 16 && bm.bmHeight == 16);

    hdc = GetDC(NULL);
    hdcMem = CreateCompatibleDC(hdc);
    CHECK(hdcMem != NULL);
    hbmOld = SelectObject(hdcMem, hbm);
    CHECK(hbmOld != NULL);
    Pixel = GetPixel(hdcMem, 5, 5);
    SelectObject(hdcMem, hbmOld);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdc);
    CloseClipboard();
    CHECK(Pixel == RGB(0x00, 0xC8, 0x1E));
    return 0;
}

static int StartRow(const char *Row, DWORD *pCode)
{
    char Exe[MAX_PATH], Cmd[MAX_PATH + 120];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    GetModuleFileNameA(NULL, Exe, ARRAYSIZE(Exe));
    snprintf(Cmd, sizeof(Cmd), "\"%s\" DibSectionStaysWithProcess child %s", Exe, Row);
    if (!CreateProcessA(NULL, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return 0;
    if (WaitForSingleObject(pi.hProcess, 40000) != WAIT_OBJECT_0)
    {
        TerminateProcess(pi.hProcess, 0xFFFFFFFD);
        WaitForSingleObject(pi.hProcess, 5000);
        *pCode = 0xFFFFFFFD;
    }
    else
        GetExitCodeProcess(pi.hProcess, pCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}

/* The setter puts a DIB section on the clipboard and deletes it; another process reads the bitmap */
static int RowClipboardDibSection(void)
{
    HDC hdc = GetDC(NULL);
    PVOID pvBits;
    HBITMAP hbm;
    HWND hwnd;
    DWORD Code = 0xFFFFFFFF;

    CHECK(hdc != NULL);
    hbm = MakeDib(hdc, 16, 16, 32, &pvBits);
    CHECK(hbm != NULL);
    FillGreen(pvBits, 16 * 16);
    hwnd = CreateWindowExW(0, L"STATIC", L"clip", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    CHECK(hwnd != NULL);

    CHECK(OpenClipboard(hwnd));
    CHECK(EmptyClipboard());
    CHECK(SetClipboardData(CF_BITMAP, hbm) == hbm);
    CHECK(CloseClipboard());
    /* The DIB section is the setter's: it is deleted, with its memory */
    CHECK(DeleteObject(hbm));

    CHECK(StartRow("clipboard_reader", &Code));
    if (Code != 0)
        return 10000 + (int)Code; /* the line of the check of the reader that failed, plus 10000 */

    CHECK(OpenClipboard(hwnd));
    EmptyClipboard();
    CloseClipboard();
    DestroyWindow(hwnd);
    ReleaseDC(NULL, hdc);
    return 0;
}

/* A bitmap of the screen format posted by DDE reaches the receiver (a second process) */
static HWND g_hwndRecv;
static volatile LONG g_Arrived, g_Valid;

static LRESULT CALLBACK RecvProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    UINT_PTR Lo, Hi;

    if (Msg == WM_DDE_DATA)
    {
        if (UnpackDDElParam(WM_DDE_DATA, lParam, &Lo, &Hi) && Lo)
        {
            DDEDATA *Data = GlobalLock((HGLOBAL)Lo);

            if (Data && Data->cfFormat == CF_BITMAP)
            {
                HBITMAP hbm;
                BITMAP bm;

                memcpy(&hbm, Data->Value, sizeof(hbm));
                if (GetObjectW(hbm, sizeof(bm), &bm) == sizeof(bm) && bm.bmWidth == 16 && bm.bmHeight == 16)
                    InterlockedIncrement(&g_Valid);
                DeleteObject(hbm);
            }
            if (Data)
                GlobalUnlock((HGLOBAL)Lo);
            GlobalFree((HGLOBAL)Lo);
        }
        FreeDDElParam(WM_DDE_DATA, lParam);
        InterlockedIncrement(&g_Arrived);
        return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static int RowDdeBitmapReceiver(void)
{
    WNDCLASSW wc = { 0 };
    MSG msg;
    DWORD End;

    wc.lpfnWndProc = RecvProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DibStaysDdeRecv";
    CHECK(RegisterClassW(&wc));
    g_hwndRecv = CreateWindowExW(0, wc.lpszClassName, L"recv", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    CHECK(g_hwndRecv != NULL);

    End = GetTickCount() + 20000;
    while (!g_Arrived && (LONG)(End - GetTickCount()) > 0)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    }
    CHECK(g_Arrived == 1);
    CHECK(g_Valid == 1);
    return 0;
}

static int RowDdeBitmap(void)
{
    char Exe[MAX_PATH], Cmd[MAX_PATH + 120];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HWND hwndRecv = NULL, hwndSelf;
    HDC hdc = GetDC(NULL);
    HBITMAP hbm;
    HGLOBAL hData;
    DDEDATA *Data;
    ATOM Item;
    DWORD Code = 0xFFFFFFFF, End;

    GetModuleFileNameA(NULL, Exe, ARRAYSIZE(Exe));
    snprintf(Cmd, sizeof(Cmd), "\"%s\" DibSectionStaysWithProcess child dde_bitmap_receiver", Exe);
    CHECK(CreateProcessA(NULL, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi));
    End = GetTickCount() + 15000;
    while (!hwndRecv && (LONG)(End - GetTickCount()) > 0)
    {
        hwndRecv = FindWindowW(L"DibStaysDdeRecv", NULL);
        if (!hwndRecv)
            Sleep(50);
    }
    CHECK(hwndRecv != NULL);
    hwndSelf = CreateWindowExW(0, L"STATIC", L"poster", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    CHECK(hwndSelf != NULL);

    hbm = CreateCompatibleBitmap(hdc, 16, 16);
    CHECK(hbm != NULL);
    Item = GlobalAddAtomW(L"DibStaysDdeItem");
    hData = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, sizeof(DDEDATA) + sizeof(HBITMAP));
    Data = hData ? GlobalLock(hData) : NULL;
    CHECK(Data != NULL);
    memset(Data, 0, sizeof(DDEDATA));
    Data->fRelease = TRUE;
    Data->cfFormat = CF_BITMAP;
    memcpy(Data->Value, &hbm, sizeof(hbm));
    GlobalUnlock(hData);
    CHECK(PostMessageW(hwndRecv, WM_DDE_DATA, (WPARAM)hwndSelf,
                       PackDDElParam(WM_DDE_DATA, (UINT_PTR)hData, Item)));

    CHECK(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0);
    GetExitCodeProcess(pi.hProcess, &Code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    GlobalDeleteAtom(Item);
    DestroyWindow(hwndSelf);
    ReleaseDC(NULL, hdc);
    if (Code != 0)
        return 10000 + (int)Code; /* the line of the check of the receiver that failed, plus 10000 */
    return 0;
}

static const ROW g_Rows[] =
{
    { "icon_from_dib_sections", RowIconFromDibSections },
    { "cursor_from_dib_sections", RowCursorFromDibSections },
    { "clipboard_dib_section", RowClipboardDibSection },
    { "dde_bitmap", RowDdeBitmap },
};

START_TEST(DibSectionStaysWithProcess)
{
    char **argv;
    int argc, i;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        if (!strcmp(argv[3], "clipboard_reader"))
            ExitProcess(RowClipboardReader());
        if (!strcmp(argv[3], "dde_bitmap_receiver"))
            ExitProcess(RowDdeBitmapReceiver());
        for (i = 0; i < (int)ARRAYSIZE(g_Rows); i++)
        {
            if (!strcmp(argv[3], g_Rows[i].Name))
                ExitProcess(g_Rows[i].Fn());
        }
        ExitProcess(0xFFFFFFFC);
    }

    for (i = 0; i < (int)ARRAYSIZE(g_Rows); i++)
    {
        DWORD Code = 0xFFFFFFFE;

        StartRow(g_Rows[i].Name, &Code);
        ok(Code == 0, "row %s: exit code 0x%lx (a line number is the check that failed)\n", g_Rows[i].Name, Code);
    }
}
