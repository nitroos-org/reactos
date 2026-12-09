/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test that opening and closing folder windows does not leak GDI/USER objects in the shell
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * ShellExecute "open" and "explore" on a folder open a folder window in the shell process, on a thread of
 * its own. On Windows 10 22H2 the shell's GDI and USER object counts stay flat over 50 such windows opened
 * and closed.
 *
 * The private bytes of the shell must not grow with the number of windows either: the pidls of the address
 * bar, the data of the menu toolbars and the parameters of a window that was opened by another explorer.exe
 * stayed allocated, 2 to 3 KB per window. The private bytes of the shell move by some 100 KB from one window to
 * the next without any leak (heap growth and trimming), so the end of a run is not compared with its start:
 * the private bytes are sampled after every window and the SLOPE of the samples is judged, the median of the
 * slopes of all pairs of samples (Theil-Sen), which one jump of the heap does not move. The bound is for
 * ReactOS; the value on Windows is not measured here.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <shellapi.h>
#include <strsafe.h>
#include <psapi.h>

#define WINDOWS 20
/* Windows caches objects for the first few windows, then flattens out. Measured on Windows 10 22H2 over 50
 * windows: GDI flat with transients up to +9, USER drifting by +4/+5. The leak this test is about is 8 GDI and
 * 10 USER objects per window, i.e. +160 and +200 over WINDOWS windows, far above these bounds. */
#define WARMUP_WINDOWS 4
#define MAX_GDI_DRIFT 8
#define MAX_USER_DRIFT 6
/* The leak of the pidls and menu data measured 3 to 5 KB per window; the slope of a clean run stays below 1 KB
 * (20 runs: 0 to 819 bytes), the private bytes grow in steps of 4 KB pages */
#define MAX_PRIVATE_SLOPE 2048
/* How long a folder window is left open before it is closed */
#define SETTLE_MS 500

static DWORD g_HostPid;
static HWND g_Known[64];
static int g_KnownCount;

static BOOL IsFolderWindow(HWND hwnd)
{
    WCHAR szClass[64];

    if (!IsWindowVisible(hwnd))
        return FALSE;
    if (!GetClassNameW(hwnd, szClass, _countof(szClass)))
        return FALSE;
    return !wcscmp(szClass, L"CabinetWClass") || !wcscmp(szClass, L"ExploreWClass");
}

static BOOL CALLBACK CollectProc(HWND hwnd, LPARAM lParam)
{
    if (IsFolderWindow(hwnd) && g_KnownCount < _countof(g_Known))
        g_Known[g_KnownCount++] = hwnd;
    return TRUE;
}

static BOOL CALLBACK FindNewProc(HWND hwnd, LPARAM lParam)
{
    int i;

    if (!IsFolderWindow(hwnd))
        return TRUE;
    for (i = 0; i < g_KnownCount; i++)
    {
        if (g_Known[i] == hwnd)
            return TRUE;
    }
    *(HWND *)lParam = hwnd;
    return FALSE;
}

/* Closes a folder window; posts WM_CLOSE again once if the window is still there after 5 s */
static BOOL CloseFolderWindow(HWND hwnd)
{
    int attempt, i;

    for (attempt = 0; attempt < 2; attempt++)
    {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        for (i = 0; i < 50 && IsWindow(hwnd); i++)
            Sleep(100);
        if (!IsWindow(hwnd))
            return TRUE;
    }
    return FALSE;
}

/* Opens a folder window with a verb and closes it again; returns the process that hosted it, 0 on failure */
static DWORD OpenAndCloseFolder(PCWSTR pszVerb, PCWSTR pszDir)
{
    HINSTANCE hInst;
    HWND hwnd = NULL;
    DWORD pid = 0;
    int i;

    g_KnownCount = 0;
    EnumWindows(CollectProc, 0);

    hInst = ShellExecuteW(NULL, pszVerb, pszDir, NULL, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)hInst <= 32)
        return 0;

    for (i = 0; i < 150 && !hwnd; i++)
    {
        Sleep(100);
        EnumWindows(FindNewProc, (LPARAM)&hwnd);
    }
    if (!hwnd)
        return 0;
    GetWindowThreadProcessId(hwnd, &pid);

    Sleep(SETTLE_MS);
    return CloseFolderWindow(hwnd) ? pid : 0;
}

static SIZE_T GetPrivateBytes(HANDLE hProcess)
{
    typedef BOOL (WINAPI *PGETPROCESSMEMORYINFO)(HANDLE, PPROCESS_MEMORY_COUNTERS, DWORD);
    static PGETPROCESSMEMORYINFO pGetProcessMemoryInfo;
    PROCESS_MEMORY_COUNTERS_EX counters = { sizeof(counters) };

    if (!pGetProcessMemoryInfo)
    {
        HMODULE hPsapi = LoadLibraryW(L"psapi.dll");
        pGetProcessMemoryInfo = hPsapi ? (PGETPROCESSMEMORYINFO)GetProcAddress(hPsapi, "GetProcessMemoryInfo") : NULL;
        if (!pGetProcessMemoryInfo)
            return 0;
    }
    if (!pGetProcessMemoryInfo(hProcess, (PPROCESS_MEMORY_COUNTERS)&counters, sizeof(counters)))
        return 0;
    return counters.PrivateUsage;
}

static int CompareLong(const void *a, const void *b)
{
    LONG x = *(const LONG *)a, y = *(const LONG *)b;

    return (x > y) - (x < y);
}

/* The median of the slopes (bytes per window) of all pairs of samples */
static LONG PrivateBytesSlope(const SIZE_T *samples, int count)
{
    LONG slopes[WINDOWS * (WINDOWS - 1) / 2];
    int i, j, n = 0;

    for (i = 0; i < count; i++)
    {
        for (j = i + 1; j < count; j++)
            slopes[n++] = ((LONG)samples[j] - (LONG)samples[i]) / (j - i);
    }
    qsort(slopes, n, sizeof(slopes[0]), CompareLong);
    return slopes[n / 2];
}

static void TestFolderWindows(PCWSTR pszVerb, PCWSTR pszDir)
{
    DWORD gdi0, user0, gdi1, user1;
    HANDLE hHost;
    SIZE_T bytes[WINDOWS];
    LONG slope;
    int i, failed = 0;

    /* The first windows load the shell extensions and make the shared image lists */
    g_HostPid = OpenAndCloseFolder(pszVerb, pszDir);
    if (!g_HostPid)
    {
        skip("ShellExecute(%ls) did not open and close a folder window\n", pszVerb);
        return;
    }
    if (g_HostPid == GetCurrentProcessId())
    {
        skip("ShellExecute(%ls) opened the folder window in this process\n", pszVerb);
        return;
    }
    hHost = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, g_HostPid);
    if (!hHost)
    {
        skip("Cannot open the folder window process: %lu\n", GetLastError());
        return;
    }
    if (GetGuiResources(hHost, GR_USEROBJECTS) == 0)
    {
        /* Not on the interactive window station */
        skip("GetGuiResources returns 0 for the folder window process\n");
        CloseHandle(hHost);
        return;
    }

    for (i = 1; i < WARMUP_WINDOWS; i++)
        OpenAndCloseFolder(pszVerb, pszDir);

    gdi0 = GetGuiResources(hHost, GR_GDIOBJECTS);
    user0 = GetGuiResources(hHost, GR_USEROBJECTS);
    for (i = 0; i < WINDOWS; i++)
    {
        if (OpenAndCloseFolder(pszVerb, pszDir) != g_HostPid)
            failed++;
        bytes[i] = GetPrivateBytes(hHost);
    }
    gdi1 = GetGuiResources(hHost, GR_GDIOBJECTS);
    user1 = GetGuiResources(hHost, GR_USEROBJECTS);

    ok(failed == 0, "%ls: %d of %d folder windows did not open and close in process %lu\n",
       pszVerb, failed, WINDOWS, g_HostPid);
    ok((LONG)(gdi1 - gdi0) <= MAX_GDI_DRIFT, "%ls: %d folder windows changed the shell's GDI object count from %lu to %lu\n",
       pszVerb, WINDOWS, gdi0, gdi1);
    ok((LONG)(user1 - user0) <= MAX_USER_DRIFT, "%ls: %d folder windows changed the shell's USER object count from %lu to %lu\n",
       pszVerb, WINDOWS, user0, user1);

    if (!is_reactos())
    {
        skip("The bound on the private bytes is that of ReactOS\n");
    }
    else if (!bytes[0] || !bytes[WINDOWS - 1])
    {
        skip("Cannot read the private bytes of process %lu\n", g_HostPid);
    }
    else
    {
        slope = PrivateBytesSlope(bytes, WINDOWS);
        trace("%ls: private bytes %Iu -> %Iu, slope %ld bytes per window\n",
              pszVerb, bytes[0], bytes[WINDOWS - 1], slope);
        ok(slope <= MAX_PRIVATE_SLOPE, "%ls: the private bytes of the shell grow by %ld bytes per folder window (from %Iu to %Iu over %d windows)\n",
           pszVerb, slope, bytes[0], bytes[WINDOWS - 1], WINDOWS);
    }
    CloseHandle(hHost);
}

START_TEST(FolderWindowResources)
{
    WCHAR szDir[MAX_PATH], szFile[MAX_PATH];
    HANDLE hFile;

    if (!GetShellWindow())
    {
        skip("No shell window\n");
        return;
    }

    GetTempPathW(_countof(szDir), szDir);
    StringCchPrintfW(szDir + wcslen(szDir), _countof(szDir) - wcslen(szDir), L"FolderWindowResources%lu", GetCurrentProcessId());
    ok(CreateDirectoryW(szDir, NULL), "CreateDirectoryW failed: %lu\n", GetLastError());
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\file.txt", szDir);
    hFile = CreateFileW(szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
        CloseHandle(hFile);

    TestFolderWindows(L"explore", szDir);
    TestFolderWindows(L"open", szDir);

    DeleteFileW(szFile);
    RemoveDirectoryW(szDir);
}
