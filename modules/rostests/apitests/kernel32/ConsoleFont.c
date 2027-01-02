/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the font calls of the console
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <wingdi.h>
#include <winuser.h>

#ifndef SW_SHOWNOACTIVATE
#define SW_SHOWNOACTIVATE 4
#endif

#define CHILD_TIMEOUT_MS    120000
#define POISON              0x5A
#define NUMBERED_FONT_ERROR 16385

/* Vista and later: the structure and the calls are not in the headers of this build */
typedef struct
{
    ULONG cbSize;
    DWORD nFont;
    COORD dwFontSize;
    UINT FontFamily;
    UINT FontWeight;
    WCHAR FaceName[LF_FACESIZE];
} FONT_INFOEX;
typedef BOOL (WINAPI *PFONTEX_CALL)(HANDLE, BOOL, FONT_INFOEX *);
static PFONTEX_CALL pGetEx, pSetEx;
/* Not in the headers */
static DWORD (WINAPI *pGetNumberOfFonts)(VOID);
static BOOL (WINAPI *pSetFont)(HANDLE, DWORD);

static CHAR Failures[2048];

static
VOID
Fail(
    _In_ PCSTR Format,
    ...)
{
    CHAR Line[200];
    va_list Args;

    va_start(Args, Format);
    StringCbVPrintfA(Line, sizeof(Line), Format, Args);
    va_end(Args);
    StringCbCatA(Failures, sizeof(Failures), "FAIL ");
    StringCbCatA(Failures, sizeof(Failures), Line);
    StringCbCatA(Failures, sizeof(Failures), "\n");
}

#define CHECK(Cond, ...) do { if (!(Cond)) Fail(__VA_ARGS__); } while (0)

/*
 * Nothing in a font request is refused. What is reported afterwards is the font that is drawn: the width and the
 * family are those of the face, the weight is normal or bold, and a request without a height gives 12 pixels.
 */
static
VOID
CheckRequests(
    _In_ HANDLE hCon,
    _In_ const FONT_INFOEX *Base)
{
    static const struct
    {
        COORD Size;
        UINT Family, Weight;
        SHORT Height;
        UINT NewWeight;
    } Rows[] =
    {
        { {  0,  16 }, 0x36,    400,  16, 400 }, /* the width and family of this one are those of the next four */
        { { -8,  16 }, 0x36,    400,  16, 400 },
        { {  8,  16 }, 0,       400,  16, 400 },
        { {  8,  16 }, 0x1234,  400,  16, 400 },
        { {  8,  16 }, 0x36,      0,  16, 400 },
        { {  8,  16 }, 0x36,    700,  16, 700 },
        { {  8,  16 }, 0x36,   5000,  16, 700 },
        { {  8,   0 }, 0x36,    400,  12, 400 },
        { {  0,   0 }, 0x36,    400,  12, 400 },
        { {  8, -12 }, 0x36,    400, -12, 400 },
    };
    static const struct
    {
        UINT Weight, NewWeight;
    } Weights[] =
    {
        {  100, 400 }, {  200, 400 }, {  300, 400 }, {  500, 400 }, {  550, 400 },
        {  600, 700 }, {  650, 700 }, {  699, 700 }, {  800, 700 }, {  900, 700 }, { 1000, 700 },
        /* not measured on Windows: as asked */
        {    1,   1 }, {   99,  99 }, {  551, 551 }, {  599, 599 },
    };
    /* The raster face: its family is 0x30 whatever is asked for */
    static const struct
    {
        COORD Size;
        UINT Family, Weight;
        SHORT Height;
        UINT NewWeight;
    } Raster[] =
    {
        { {  8, 12 }, 0x30, 400, 12, 400 },
        { {  0,  0 }, 0x30, 400, 12, 400 },
        { {  8, 12 }, 0x36, 400, 12, 400 },
        { {  8, 12 }, 0,    400, 12, 400 },
        { {  8, 12 }, 0x30,   0, 12, 400 },
        { {  8, 12 }, 0x30, 700, 12, 700 },
        { { 10, 18 }, 0x30, 400, 18, 400 },
        { {  0, 16 }, 0x30, 400, 16, 400 },
        { {  9, 13 }, 0x30, 400, 13, 400 },
    };
    FONT_INFOEX Set, Now, First;
    COORD Size;
    BOOL Ret;
    ULONG i;

    ZeroMemory(&First, sizeof(First));
    for (i = 0; i < _countof(Rows); i++)
    {
        Set = *Base;
        Set.dwFontSize = Rows[i].Size;
        Set.FontFamily = Rows[i].Family;
        Set.FontWeight = Rows[i].Weight;
        SetLastError(0xdeadbeef);
        Ret = pSetEx(hCon, FALSE, &Set);
        CHECK(Ret && GetLastError() == 0xdeadbeef, "request %lu: %d, error %lu", i, Ret, GetLastError());

        memset(&Now, POISON, sizeof(Now));
        Now.cbSize = sizeof(Now);
        Ret = pGetEx(hCon, FALSE, &Now);
        if (i == 0) First = Now;
        CHECK(Ret && Now.dwFontSize.X > 0 && Now.dwFontSize.Y == Rows[i].Height && Now.FontWeight == Rows[i].NewWeight &&
              Now.FontFamily == First.FontFamily && Now.FontFamily != 0 && !(Now.FontFamily & TMPF_FIXED_PITCH),
              "after request %lu: %d, %dx%d family 0x%x weight %u", i, Ret, Now.dwFontSize.X, Now.dwFontSize.Y,
              Now.FontFamily, Now.FontWeight);
        CHECK(i > 4 || Now.dwFontSize.X == First.dwFontSize.X, "after request %lu: width %d, not %d", i,
              Now.dwFontSize.X, First.dwFontSize.X);
        Size = GetConsoleFontSize(hCon, 0);
        CHECK(Size.X == Now.dwFontSize.X && Size.Y == Now.dwFontSize.Y, "font size after request %lu: %dx%d", i,
              Size.X, Size.Y);
    }

    for (i = 0; i < _countof(Weights); i++)
    {
        if (Weights[i].Weight == Weights[i].NewWeight && !is_reactos())
            continue;
        Set = *Base;
        Set.dwFontSize.X = 8;
        Set.dwFontSize.Y = 16;
        Set.FontWeight = Weights[i].Weight;
        Ret = pSetEx(hCon, FALSE, &Set);
        memset(&Now, POISON, sizeof(Now));
        Now.cbSize = sizeof(Now);
        Ret = Ret && pGetEx(hCon, FALSE, &Now);
        CHECK(Ret && Now.FontWeight == Weights[i].NewWeight && Now.dwFontSize.Y == 16, "weight %u: %d, weight %u, height %d",
              Weights[i].Weight, Ret, Now.FontWeight, Now.dwFontSize.Y);
    }

    for (i = 0; i < _countof(Raster); i++)
    {
        /* From 16 pixels each time: a request without a height does not keep them */
        pSetEx(hCon, FALSE, &First);
        Set = *Base;
        wcscpy(Set.FaceName, L"Terminal");
        Set.dwFontSize = Raster[i].Size;
        Set.FontFamily = Raster[i].Family;
        Set.FontWeight = Raster[i].Weight;
        Ret = pSetEx(hCon, FALSE, &Set);
        memset(&Now, POISON, sizeof(Now));
        Now.cbSize = sizeof(Now);
        Ret = Ret && pGetEx(hCon, FALSE, &Now);
        CHECK(Ret && Now.FontFamily == 0x30 && Now.FontWeight == Raster[i].NewWeight && Now.dwFontSize.Y == Raster[i].Height &&
              Now.dwFontSize.X > 0 && !wcscmp(Now.FaceName, L"Terminal"),
              "raster request %lu: %d, %dx%d family 0x%x weight %u '%ls'", i, Ret, Now.dwFontSize.X, Now.dwFontSize.Y,
              Now.FontFamily, Now.FontWeight, Now.FaceName);
    }
}

/* The size that the calls report is for 96 DPI, the cells of the window have it at the DPI of the screen */
static
VOID
CheckDrawnSize(
    _In_ HANDLE hCon,
    _In_ COORD Size)
{
    CONSOLE_SCREEN_BUFFER_INFO Info;
    BOOL (WINAPI *pSetProcessDPIAware)(VOID);
    int Dpi, Rows, Expected;
    RECT Client;
    HDC hDC;

    /* A process that does not know about the DPI may be told 96 */
    pSetProcessDPIAware = (PVOID)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDPIAware");
    if (pSetProcessDPIAware)
        pSetProcessDPIAware();
    hDC = GetDC(NULL);
    Dpi = GetDeviceCaps(hDC, LOGPIXELSY);
    ReleaseDC(NULL, hDC);

    if (!GetConsoleScreenBufferInfo(hCon, &Info) || !GetClientRect(GetConsoleWindow(), &Client))
    {
        Fail("no window or buffer, error %lu", GetLastError());
        return;
    }

    /* A scroll bar at the bottom is less than one row high or outside the client area */
    Rows = Info.srWindow.Bottom - Info.srWindow.Top + 1;
    Expected = Rows * MulDiv(Size.Y, Dpi, 96);
    CHECK(Client.bottom >= Expected - Rows && Client.bottom <= Expected + Rows,
          "%d rows of %d pixels at %d DPI are %ld pixels high", Rows, Size.Y, Dpi, Client.bottom);
}

static
BOOL
GetSettledClientRect(
    _Out_ PRECT Client)
{
    RECT Now;
    int i, Same = 0;

    /* The window takes its new size some time after the call */
    if (!GetClientRect(GetConsoleWindow(), Client))
        return FALSE;
    for (i = 0; i < 50 && Same < 5; i++)
    {
        Sleep(100);
        if (!GetClientRect(GetConsoleWindow(), &Now))
            return FALSE;
        Same = EqualRect(&Now, Client) ? Same + 1 : 0;
        *Client = Now;
    }
    return TRUE;
}

/*
 * Without the name of a face the console looks for one, and the font has the width of the
 * face that was found. Another code page makes the font again from what was kept: the size
 * that is reported and the one that is drawn must stay.
 */
static
VOID
CheckFoundFace(
    _In_ HANDLE hCon,
    _In_ const FONT_INFOEX *FontEx,
    _In_ PCWSTR FaceName)
{
    FONT_INFOEX Set = *FontEx, Before, After;
    RECT ClientBefore, ClientAfter;
    UINT CodePage = GetConsoleOutputCP();
    UINT OtherPage = (CodePage == 850) ? 437 : 850;

    /* Twice as wide as a face of this height is */
    wcscpy(Set.FaceName, FaceName);
    Set.dwFontSize.X = 16;
    Set.dwFontSize.Y = 16;
    Set.FontFamily = FF_MODERN;
    if (!pSetEx(hCon, FALSE, &Set))
    {
        Fail("face '%ls': set failed, error %lu", FaceName, GetLastError());
        return;
    }

    memset(&Before, POISON, sizeof(Before));
    Before.cbSize = sizeof(Before);
    memset(&After, POISON, sizeof(After));
    After.cbSize = sizeof(After);
    if (!pGetEx(hCon, FALSE, &Before) || !GetSettledClientRect(&ClientBefore) ||
        !SetConsoleOutputCP(OtherPage) ||
        !pGetEx(hCon, FALSE, &After) || !GetSettledClientRect(&ClientAfter))
    {
        Fail("face '%ls': no font, window or code page %u, error %lu", FaceName, OtherPage, GetLastError());
    }
    else
    {
        CHECK(After.dwFontSize.X == Before.dwFontSize.X && After.dwFontSize.Y == Before.dwFontSize.Y,
              "face '%ls': '%ls' %dx%d, with code page %u '%ls' %dx%d", FaceName,
              Before.FaceName, Before.dwFontSize.X, Before.dwFontSize.Y, OtherPage,
              After.FaceName, After.dwFontSize.X, After.dwFontSize.Y);
        CHECK(ClientAfter.right == ClientBefore.right && ClientAfter.bottom == ClientBefore.bottom,
              "face '%ls': window %ldx%ld, with code page %u %ldx%ld", FaceName,
              ClientBefore.right, ClientBefore.bottom, OtherPage, ClientAfter.right, ClientAfter.bottom);
    }
    SetConsoleOutputCP(CodePage);
}

/*
 * The child has a console of its own, with a shown window ("shown") or without
 * one ("hidden"). It checks the font calls and writes what failed to its output.
 */
static
VOID
RunChild(
    _In_ BOOL Shown)
{
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE), hCon;
    CONSOLE_FONT_INFO Font;
    FONT_INFOEX FontEx, Now, Bad;
    COORD Size;
    DWORD Written, Error;
    BOOL Ret;

    pGetEx = (PFONTEX_CALL)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetCurrentConsoleFontEx");
    pSetEx = (PFONTEX_CALL)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetCurrentConsoleFontEx");
    pGetNumberOfFonts = (PVOID)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetNumberOfConsoleFonts");
    pSetFont = (PVOID)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetConsoleFont");
    if (!pGetEx || !pSetEx || !pGetNumberOfFonts || !pSetFont)
    {
        Fail("the font calls are not exported");
        goto Done;
    }
    hCon = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
    if (hCon == INVALID_HANDLE_VALUE)
    {
        Fail("no console");
        goto Done;
    }

    /* Nothing of the caller's memory comes back: every member is set */
    memset(&Font, POISON, sizeof(Font));
    SetLastError(0);
    Ret = GetCurrentConsoleFont(hCon, FALSE, &Font);
    CHECK(Ret, "GetCurrentConsoleFont failed %lu", GetLastError());
    CHECK(Font.nFont == 0, "font number %lu", Font.nFont);
    CHECK(Font.dwFontSize.Y > 0 && Font.dwFontSize.Y < 200 && Font.dwFontSize.X >= 0 && Font.dwFontSize.X < 200,
          "font size %dx%d", Font.dwFontSize.X, Font.dwFontSize.Y);

    SetLastError(0);
    Size = GetConsoleFontSize(hCon, Font.nFont);
    CHECK(Size.X == Font.dwFontSize.X && Size.Y == Font.dwFontSize.Y && GetLastError() == 0,
          "GetConsoleFontSize %dx%d, error %lu, against %dx%d", Size.X, Size.Y, GetLastError(),
          Font.dwFontSize.X, Font.dwFontSize.Y);

    memset(&FontEx, POISON, sizeof(FontEx));
    FontEx.cbSize = sizeof(FontEx);
    SetLastError(0);
    Ret = pGetEx(hCon, FALSE, &FontEx);
    CHECK(Ret, "GetCurrentConsoleFontEx failed %lu", GetLastError());
    CHECK(FontEx.nFont == 0 && FontEx.dwFontSize.X == Font.dwFontSize.X && FontEx.dwFontSize.Y == Font.dwFontSize.Y,
          "extended font %lu, %dx%d against %dx%d", FontEx.nFont, FontEx.dwFontSize.X, FontEx.dwFontSize.Y,
          Font.dwFontSize.X, Font.dwFontSize.Y);
    CHECK(FontEx.FaceName[0] != 0 && FontEx.FaceName[LF_FACESIZE - 1] == 0, "face name '%ls'", FontEx.FaceName);
    CHECK(FontEx.FontWeight <= 1000, "font weight %u", FontEx.FontWeight);
    CHECK(FontEx.FontFamily < 0x100, "font family 0x%x", FontEx.FontFamily);
    if (!Shown)
    {
        /* A console without a window answers the same everywhere */
        CHECK(FontEx.dwFontSize.X == 0 && FontEx.dwFontSize.Y == 16 && FontEx.FontFamily == 4 && FontEx.FontWeight == 0,
              "hidden console font %dx%d family 0x%x weight %u", FontEx.dwFontSize.X, FontEx.dwFontSize.Y,
              FontEx.FontFamily, FontEx.FontWeight);
    }

    else
    {
        CheckDrawnSize(hCon, FontEx.dwFontSize);
    }

    /* The calls by number have nothing to count or select */
    SetLastError(0);
    Ret = (pGetNumberOfFonts() != 0);
    Error = GetLastError();
    CHECK(!Ret && Error == NUMBERED_FONT_ERROR, "GetNumberOfConsoleFonts: %d, error %lu", Ret, Error);
    SetLastError(0);
    Ret = pSetFont(hCon, 0);
    Error = GetLastError();
    CHECK(!Ret && Error == NUMBERED_FONT_ERROR, "SetConsoleFont: %d, error %lu", Ret, Error);

    /* A structure of another size is refused */
    memset(&Bad, POISON, sizeof(Bad));
    Bad.cbSize = sizeof(Bad) - 4;
    SetLastError(0);
    Ret = pGetEx(hCon, FALSE, &Bad);
    Error = GetLastError();
    CHECK(!Ret && Error == ERROR_INVALID_PARAMETER, "get with a small cbSize: %d, error %lu", Ret, Error);
    CHECK(Bad.nFont == 0x5A5A5A5A, "get with a small cbSize wrote the structure");
    Bad = FontEx;
    Bad.cbSize = sizeof(Bad) + 4;
    SetLastError(0);
    Ret = pSetEx(hCon, FALSE, &Bad);
    Error = GetLastError();
    CHECK(!Ret && Error == ERROR_INVALID_PARAMETER, "set with a large cbSize: %d, error %lu", Ret, Error);

    if (Shown)
    {
        /* The window draws with another size from now on, and the calls report the one it draws with */
        Bad = FontEx;
        Bad.dwFontSize.X = 0;
        Bad.dwFontSize.Y = FontEx.dwFontSize.Y + 6;
        SetLastError(0);
        Ret = pSetEx(hCon, FALSE, &Bad);
        CHECK(Ret, "SetCurrentConsoleFontEx failed %lu", GetLastError());
        if (Ret)
        {
            memset(&Now, POISON, sizeof(Now));
            Now.cbSize = sizeof(Now);
            Ret = pGetEx(hCon, FALSE, &Now);
            CHECK(Ret, "GetCurrentConsoleFontEx after the set failed %lu", GetLastError());
            CHECK(Now.dwFontSize.Y > FontEx.dwFontSize.Y, "height after the set %d, before %d", Now.dwFontSize.Y,
                  FontEx.dwFontSize.Y);
            Size = GetConsoleFontSize(hCon, 0);
            CHECK(Size.X == Now.dwFontSize.X && Size.Y == Now.dwFontSize.Y, "GetConsoleFontSize after the set %dx%d against %dx%d",
                  Size.X, Size.Y, Now.dwFontSize.X, Now.dwFontSize.Y);
            /* The largest window is reported in characters, not as a font size */
            Size = GetLargestConsoleWindowSize(hCon);
            memset(&Bad, POISON, sizeof(Bad));
            Bad.cbSize = sizeof(Bad);
            Ret = pGetEx(hCon, TRUE, &Bad);
            CHECK(Ret && Bad.dwFontSize.X == Size.X && Bad.dwFontSize.Y == Size.Y && Size.X >= 40 && Size.Y >= 20,
                  "maximum window %d: %dx%d against %dx%d", Ret, Bad.dwFontSize.X, Bad.dwFontSize.Y, Size.X, Size.Y);
            memset(&Font, POISON, sizeof(Font));
            Ret = GetCurrentConsoleFont(hCon, FALSE, &Font);
            CHECK(Ret && Font.dwFontSize.X == Now.dwFontSize.X && Font.dwFontSize.Y == Now.dwFontSize.Y,
                  "GetCurrentConsoleFont after the set %dx%d against %dx%d", Font.dwFontSize.X, Font.dwFontSize.Y,
                  Now.dwFontSize.X, Now.dwFontSize.Y);
        }

        /* A face that is not installed is replaced by one that is */
        Bad = FontEx;
        wcscpy(Bad.FaceName, L"NoSuchFontFace");
        SetLastError(0xdeadbeef);
        Ret = pSetEx(hCon, FALSE, &Bad);
        CHECK(Ret && GetLastError() == 0xdeadbeef, "set with an unknown face: %d, error %lu", Ret, GetLastError());
        memset(&Now, POISON, sizeof(Now));
        Now.cbSize = sizeof(Now);
        Ret = pGetEx(hCon, FALSE, &Now);
        CHECK(Ret && Now.FaceName[0] != 0 && wcscmp(Now.FaceName, L"NoSuchFontFace") && Now.dwFontSize.Y > 0,
              "get after the unknown face: %d, %dx%d '%ls'", Ret, Now.dwFontSize.X, Now.dwFontSize.Y, Now.FaceName);

        /* Any raster face, any TrueType face */
        CheckFoundFace(hCon, &FontEx, L"");
        CheckFoundFace(hCon, &FontEx, L"__DefaultTTFont__");

        /* A size of 0x0 is accepted */
        Bad = FontEx;
        Bad.dwFontSize.X = Bad.dwFontSize.Y = 0;
        SetLastError(0xdeadbeef);
        Ret = pSetEx(hCon, FALSE, &Bad);
        CHECK(Ret && GetLastError() == 0xdeadbeef, "set with size 0x0: %d, error %lu", Ret, GetLastError());
        Ret = pGetEx(hCon, FALSE, &Now);
        CHECK(Ret && Now.dwFontSize.Y > 0, "get after size 0x0: %d, %dx%d", Ret, Now.dwFontSize.X, Now.dwFontSize.Y);

        CheckRequests(hCon, &FontEx);
    }
    else
    {
        /* There is no font to change: every set succeeds and the next read is unchanged */
        static const WCHAR Faces[][LF_FACESIZE] = { L"Lucida Console", L"NoSuchFontFace" };
        ULONG i;

        for (i = 0; i < _countof(Faces) + 2; i++)
        {
            Bad = FontEx;
            if (i < _countof(Faces))
            {
                wcscpy(Bad.FaceName, Faces[i]);
                Bad.dwFontSize.X = 8;
                Bad.dwFontSize.Y = 12;
            }
            else
            {
                Bad.dwFontSize.X = Bad.dwFontSize.Y = 0;
            }
            SetLastError(0xdeadbeef);
            Ret = pSetEx(hCon, i == _countof(Faces) + 1, &Bad);
            CHECK(Ret && GetLastError() == 0xdeadbeef, "set %lu without a window: %d, error %lu", i, Ret, GetLastError());
            memset(&Now, POISON, sizeof(Now));
            Now.cbSize = sizeof(Now);
            Ret = pGetEx(hCon, FALSE, &Now);
            CHECK(Ret && Now.dwFontSize.Y == 16 && Now.dwFontSize.X == 0 && Now.FontFamily == 4 &&
                  !wcscmp(Now.FaceName, FontEx.FaceName),
                  "get after set %lu without a window: %d, %dx%d family 0x%x '%ls'", i, Ret,
                  Now.dwFontSize.X, Now.dwFontSize.Y, Now.FontFamily, Now.FaceName);
        }
    }
    CloseHandle(hCon);

Done:
    WriteFile(hOut, "END\n", 4, &Written, NULL);
    WriteFile(hOut, Failures, (DWORD)strlen(Failures), &Written, NULL);
}

static
VOID
TestChild(
    _In_ PCWSTR FileName,
    _In_ BOOL Shown)
{
    WCHAR CommandLine[MAX_PATH + 60];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    HANDLE hRead, hWrite;
    CHAR Output[2300], *Line, *Next;
    DWORD Wait, Count, Used = 0;
    BOOL Success;

    if (!CreatePipe(&hRead, &hWrite, &Sa, 0))
    {
        skip("CreatePipe failed with %lu\n", GetLastError());
        return;
    }
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleFont %hs", FileName, Shown ? "shown" : "hidden");

    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    if (Shown)
    {
        StartupInfo.dwFlags |= STARTF_USESHOWWINDOW;
        StartupInfo.wShowWindow = SW_SHOWNOACTIVATE;
    }
    StartupInfo.hStdOutput = hWrite;
    StartupInfo.hStdError = hWrite;
    StartupInfo.hStdInput = INVALID_HANDLE_VALUE;

    Success = CreateProcessW(FileName, CommandLine, NULL, NULL, TRUE,
                             Shown ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW,
                             NULL, NULL, &StartupInfo, &ProcessInfo);
    CloseHandle(hWrite);
    if (!Success)
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        CloseHandle(hRead);
        return;
    }
    CloseHandle(ProcessInfo.hThread);

    Wait = WaitForSingleObject(ProcessInfo.hProcess, CHILD_TIMEOUT_MS);
    ok(Wait == WAIT_OBJECT_0, "The child process did not exit: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(ProcessInfo.hProcess, 1);
    CloseHandle(ProcessInfo.hProcess);
    if (Wait == WAIT_OBJECT_0 && ReadFile(hRead, Output, sizeof(Output) - 1, &Count, NULL))
        Used = Count;
    CloseHandle(hRead);
    Output[Used] = 0;
    if (Wait != WAIT_OBJECT_0)
        return;

    Line = strstr(Output, "END\n");
    ok(Line != NULL, "The child ended without its report ('%s')\n", Output);
    if (!Line)
        return;
    for (Line += 4; *Line; Line = Next)
    {
        Next = strchr(Line, '\n');
        if (Next) *Next++ = 0; else Next = Line + strlen(Line);
        if (!strncmp(Line, "FAIL ", 5))
            ok(0, "%s console: %s\n", Shown ? "Shown" : "Hidden", Line + 5);
    }
}

START_TEST(ConsoleFont)
{
    int argc;
    char **argv;
    WCHAR FileName[MAX_PATH];

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "shown"))
    {
        RunChild(TRUE);
        return;
    }
    if (argc >= 3 && !strcmp(argv[2], "hidden"))
    {
        RunChild(FALSE);
        return;
    }

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    TestChild(FileName, TRUE);
    TestChild(FileName, FALSE);
}
