/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Graphics screen buffers of the forms a DOS box creates, and a new console after a shorter or a 200-character input exe name
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <wingdi.h>
#include <reactos/wincon_undoc.h>

#define CHILD_TIMEOUT_MS 60000

/* The bitmap information of a DOS box graphics mode: 8 bits per pixel, 256 WORD palette indices */
typedef struct
{
    BITMAPINFOHEADER Header;
    WORD Colors[256];
} DOSBOX_BITMAP_INFO;

static HANDLE
CreateGraphics(PVOID Info, DWORD Length, DWORD Usage, PVOID *Bits, PHANDLE Mutex)
{
    CONSOLE_GRAPHICS_BUFFER_INFO Graphics;
    HANDLE hBuffer;

    RtlZeroMemory(&Graphics, sizeof(Graphics));
    Graphics.dwBitMapInfoLength = Length;
    Graphics.lpBitMapInfo = Info;
    Graphics.dwUsage = Usage;
    hBuffer = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        NULL, CONSOLE_GRAPHICS_BUFFER, &Graphics);
    *Bits = Graphics.lpBitMap;
    *Mutex = Graphics.hMutex;
    return hBuffer;
}

static VOID
DosBoxMode(HANDLE hOut, LONG Width, LONG Height, PCSTR What)
{
    DOSBOX_BITMAP_INFO Info;
    HANDLE hBuffer, hMutex = NULL;
    PVOID Bits = NULL;
    UINT i;

    /* As ntvdm fills it */
    RtlZeroMemory(&Info, sizeof(Info));
    Info.Header.biSize = sizeof(Info.Header);
    Info.Header.biWidth = Width;
    Info.Header.biHeight = Height;
    Info.Header.biBitCount = 8;
    Info.Header.biPlanes = 1;
    Info.Header.biCompression = BI_RGB;
    Info.Header.biSizeImage = Width * (Height < 0 ? -Height : Height);
    for (i = 0; i < 256; i++) Info.Colors[i] = (WORD)i;

    hBuffer = CreateGraphics(&Info, sizeof(Info), DIB_PAL_COLORS, &Bits, &hMutex);
    ok(hBuffer != INVALID_HANDLE_VALUE, "%s: CreateConsoleScreenBuffer failed with %lu\n", What, GetLastError());
    if (hBuffer == INVALID_HANDLE_VALUE)
        return;
    ok(Bits != NULL, "%s: no bitmap memory\n", What);
    ok(hMutex != NULL && hMutex != INVALID_HANDLE_VALUE, "%s: no mutex\n", What);

    /* The bitmap memory takes the image the header gives, and the buffer can be shown and left */
    if (Bits)
        FillMemory(Bits, Info.Header.biSizeImage, 0x2A);
    ok(SetConsoleActiveScreenBuffer(hBuffer), "%s: SetConsoleActiveScreenBuffer failed with %lu\n", What, GetLastError());
    Sleep(50);
    ok(SetConsoleActiveScreenBuffer(hOut), "%s: SetConsoleActiveScreenBuffer(text) failed with %lu\n", What, GetLastError());
    CloseHandle(hBuffer);
}

static VOID
RgbHeaderOnly(VOID)
{
    BITMAPINFOHEADER Header;
    HANDLE hBuffer, hMutex = NULL;
    PVOID Bits = NULL;

    RtlZeroMemory(&Header, sizeof(Header));
    Header.biSize = sizeof(Header);
    Header.biWidth = 64;
    Header.biHeight = 32;
    Header.biBitCount = 32;
    Header.biPlanes = 1;
    Header.biCompression = BI_RGB;
    Header.biSizeImage = 64 * 32 * 4;

    hBuffer = CreateGraphics(&Header, sizeof(Header), DIB_RGB_COLORS, &Bits, &hMutex);
    ok(hBuffer != INVALID_HANDLE_VALUE, "32 bpp: CreateConsoleScreenBuffer failed with %lu\n", GetLastError());
    if (hBuffer == INVALID_HANDLE_VALUE)
        return;
    ok(Bits != NULL, "32 bpp: no bitmap memory\n");
    if (Bits)
        FillMemory(Bits, Header.biSizeImage, 0x55);
    CloseHandle(hBuffer);
}

/* In a console of its own: a shorter input exe name, then a new console */
static VOID
RunChild(VOID)
{
    HANDLE hOut;
    DWORD Mode;

    ok(SetConsoleInputExeNameW(L"averylongexename.exe"), "SetConsoleInputExeNameW(long) failed with %lu\n", GetLastError());
    ok(SetConsoleInputExeNameW(L"ab"), "SetConsoleInputExeNameW(short) failed with %lu\n", GetLastError());
    ok(FreeConsole(), "FreeConsole failed with %lu\n", GetLastError());
    ok(AllocConsole(), "AllocConsole after a shorter exe name failed with %lu\n", GetLastError());
    hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
    ok(hOut != INVALID_HANDLE_VALUE && GetConsoleMode(hOut, &Mode), "the new console cannot be opened: %lu\n", GetLastError());
    if (hOut != INVALID_HANDLE_VALUE)
        CloseHandle(hOut);
}

/* In a console of its own: a 200-character input exe name, then a new console */
static VOID
RunLongNameChild(VOID)
{
    WCHAR Name[201];
    WCHAR Title[512];
    WCHAR ExeName[MAX_PATH];
    HANDLE hOut;
    DWORD Mode, Length;
    UINT i;

    ExeName[0] = UNICODE_NULL;
    for (i = 0; i < 196; ++i)
        Name[i] = L'a' + (i % 26);
    wcscpy(&Name[196], L".exe");
    ok(wcslen(Name) == 200, "name length %u\n", (UINT)wcslen(Name));

    ok(SetConsoleInputExeNameW(Name), "SetConsoleInputExeNameW(200) failed with %lu\n", GetLastError());
    ok(FreeConsole(), "FreeConsole failed with %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(AllocConsole(), "AllocConsole after a 200-character exe name failed with %lu\n", GetLastError());
    hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
    ok(hOut != INVALID_HANDLE_VALUE && GetConsoleMode(hOut, &Mode), "the new console cannot be opened: %lu\n", GetLastError());
    if (hOut != INVALID_HANDLE_VALUE)
        CloseHandle(hOut);

    /* Reported, not compared: what the new console says its title and exe name are */
    Length = GetConsoleTitleW(Title, _countof(Title));
    trace("title length %lu: %ls\n", Length, Length ? Title : L"");
    Length = GetConsoleInputExeNameW(_countof(ExeName), ExeName);
    trace("exe name result %lu, length %u: %ls\n", Length, (UINT)wcslen(ExeName), ExeName);
}

static VOID
RunChildProcess(PCWSTR ChildMode)
{
    WCHAR FileName[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 40];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    HANDLE hRead, hWrite;
    CHAR Output[4096];
    DWORD Wait, Count;

    if (!CreatePipe(&hRead, &hWrite, &Sa, 0x10000))
    {
        skip("CreatePipe failed with %lu\n", GetLastError());
        return;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleGraphicsBuffer %ls", FileName, ChildMode);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    StartupInfo.hStdOutput = hWrite;
    StartupInfo.hStdError = hWrite;
    StartupInfo.hStdInput = INVALID_HANDLE_VALUE;
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, TRUE, CREATE_NEW_CONSOLE, NULL, NULL,
                        &StartupInfo, &ProcessInfo))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        CloseHandle(hWrite);
        CloseHandle(hRead);
        return;
    }
    CloseHandle(hWrite);
    CloseHandle(ProcessInfo.hThread);

    Wait = WaitForSingleObject(ProcessInfo.hProcess, CHILD_TIMEOUT_MS);
    ok(Wait == WAIT_OBJECT_0, "The child process did not exit: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(ProcessInfo.hProcess, 1);
    while (ReadFile(hRead, Output, sizeof(Output) - 1, &Count, NULL) && Count)
    {
        Output[Count] = 0;
        printf("%s", Output);
    }
    CloseHandle(hRead);
    if (Wait == WAIT_OBJECT_0)
        wait_child_process(ProcessInfo.hProcess);
    CloseHandle(ProcessInfo.hProcess);
}

START_TEST(ConsoleGraphicsBuffer)
{
    int argc;
    char **argv;
    HANDLE hOut;
    DWORD Mode;
    BOOL Wow64 = FALSE;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        RunChild();
        return;
    }
    if (argc >= 3 && !strcmp(argv[2], "longname"))
    {
        RunLongNameChild();
        return;
    }

    hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
    if (hOut == INVALID_HANDLE_VALUE || !GetConsoleMode(hOut, &Mode))
    {
        skip("no console\n");
        return;
    }

    /* The 32-bit console requests of WoW64 carry text-mode screen buffers only: the DOS box is i386 only */
    IsWow64Process(GetCurrentProcess(), &Wow64);
    if (Wow64)
    {
        skip("graphics screen buffers are not passed on under WoW64\n");
    }
    else
    {
        /* Mode 13h doubled, a 9-dot text width, a width that is not a multiple of 4, a top-down bitmap */
        DosBoxMode(hOut, 640, 400, "640x400");
        DosBoxMode(hOut, 720, 400, "720x400");
        DosBoxMode(hOut, 721, 350, "721x350");
        DosBoxMode(hOut, 640, -480, "640x-480");
        RgbHeaderOnly();
    }
    CloseHandle(hOut);

    /* A new console after a shorter exe name, and after one longer than the console keeps */
    RunChildProcess(L"child");
    RunChildProcess(L"longname");
}
