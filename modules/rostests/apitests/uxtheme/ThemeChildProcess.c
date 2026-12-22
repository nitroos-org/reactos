/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     A process started while a visual style is active knows it before it creates a window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <stdio.h>
#include <windows.h>
#include <uxtheme.h>
#include <uxundoc.h>
#include <shlwapi.h>

/* What the child reports in its exit code */
#define CHILD_APPTHEMED     0x01
#define CHILD_THEMEACTIVE   0x02
#define CHILD_NAME_OK       0x04    /* GetCurrentThemeName succeeded */
#define CHILD_NAME_MATCH    0x08    /* ... and named the file the parent passed */
#define CHILD_DONE          0x40

/* The child: the uxtheme calls come first, before the process creates a window or calls anything else of user32 */
static int Child(const char *Expected)
{
    WCHAR szFile[MAX_PATH], szColor[MAX_PATH], szSize[MAX_PATH], szExpected[MAX_PATH];
    int Result = CHILD_DONE;

    if (IsAppThemed())
        Result |= CHILD_APPTHEMED;
    if (IsThemeActive())
        Result |= CHILD_THEMEACTIVE;
    szFile[0] = 0;
    if (GetCurrentThemeName(szFile, _countof(szFile), szColor, _countof(szColor), szSize, _countof(szSize)) == S_OK)
    {
        Result |= CHILD_NAME_OK;
        MultiByteToWideChar(CP_ACP, 0, Expected, -1, szExpected, _countof(szExpected));
        if (!lstrcmpiW(szFile, szExpected))
            Result |= CHILD_NAME_MATCH;
    }
    return Result;
}

static DWORD RunChild(const char *Exe, const char *Expected)
{
    char szCmd[MAX_PATH * 3];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD Code = 0;

    sprintf(szCmd, "\"%s\" ThemeChildProcess child \"%s\"", Exe, Expected);
    if (!CreateProcessA(NULL, szCmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess failed: %lu\n", GetLastError());
        return 0;
    }
    ok(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0, "the child did not end in 30 s\n");
    GetExitCodeProcess(pi.hProcess, &Code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return Code;
}

START_TEST(ThemeChildProcess)
{
    WCHAR szLautus[MAX_PATH], szOldFile[MAX_PATH], szOldColor[MAX_PATH], szOldSize[MAX_PATH];
    char **argv, szLautusA[MAX_PATH];
    HRESULT hr;
    BOOL wasActive;
    DWORD Code;
    HWND hwnd;
    MSG msg;
    int argc, i;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
        ExitProcess(Child(argv[3]));

    GetWindowsDirectoryW(szLautus, _countof(szLautus));
    PathAppendW(szLautus, L"Resources\\Themes\\Lautus\\lautus.msstyles");
    if (GetFileAttributesW(szLautus) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S is not installed\n", szLautus);
        return;
    }
    WideCharToMultiByte(CP_ACP, 0, szLautus, -1, szLautusA, sizeof(szLautusA), NULL, NULL);

    /* This process switches the style: it needs the theme hooks itself (they come with its first window) */
    hwnd = CreateWindowExA(0, "static", "", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed\n");
    for (i = 0; i < 50; i++)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(20);
    }

    wasActive = IsThemeActive();
    szOldFile[0] = szOldColor[0] = szOldSize[0] = 0;
    if (wasActive)
        GetCurrentThemeName(szOldFile, _countof(szOldFile), szOldColor, _countof(szOldColor), szOldSize, _countof(szOldSize));

    /* A style is active: a new process is themed and names the style from its first uxtheme call on */
    hr = SetSystemVisualStyle(szLautus, NULL, NULL, 0);
    ok(hr == S_OK, "SetSystemVisualStyle(lautus) returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        Code = RunChild(argv[0], szLautusA);
        ok(Code & CHILD_DONE, "the child reported 0x%lx\n", Code);
        ok(Code & CHILD_APPTHEMED, "style active: IsAppThemed is FALSE in a new process (0x%lx)\n", Code);
        ok(Code & CHILD_THEMEACTIVE, "style active: IsThemeActive is FALSE in a new process (0x%lx)\n", Code);
        ok(Code & CHILD_NAME_OK, "style active: GetCurrentThemeName failed in a new process (0x%lx)\n", Code);
        ok(Code & CHILD_NAME_MATCH, "style active: GetCurrentThemeName named another file in a new process (0x%lx)\n", Code);
    }

    /* No style: a new process is not themed and has no style name */
    hr = SetSystemVisualStyle(NULL, NULL, NULL, 0);
    ok(hr == S_OK, "SetSystemVisualStyle(NULL) returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        Code = RunChild(argv[0], szLautusA);
        ok(Code & CHILD_DONE, "the child reported 0x%lx\n", Code);
        ok(!(Code & CHILD_APPTHEMED), "no style: IsAppThemed is TRUE in a new process (0x%lx)\n", Code);
        ok(!(Code & CHILD_THEMEACTIVE), "no style: IsThemeActive is TRUE in a new process (0x%lx)\n", Code);
        ok(!(Code & CHILD_NAME_OK), "no style: GetCurrentThemeName succeeded in a new process (0x%lx)\n", Code);
    }

    /* Restore what was active before */
    if (wasActive && szOldFile[0])
        SetSystemVisualStyle(szOldFile, szOldColor, szOldSize, 0);

    if (hwnd)
        DestroyWindow(hwnd);
}
