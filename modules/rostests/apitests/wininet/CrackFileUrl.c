/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the path that InternetCrackUrl returns for a file: URL
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windows.h>
#include <wininet.h>

typedef BOOL (WINAPI *FN_CrackUrlA)(LPCSTR, DWORD, DWORD, URL_COMPONENTSA *);
typedef BOOL (WINAPI *FN_CrackUrlW)(LPCWSTR, DWORD, DWORD, URL_COMPONENTSW *);

static FN_CrackUrlA pCrackUrlA;
static FN_CrackUrlW pCrackUrlW;

static WCHAR UrlW[2100], ExpectedW[2100], PathW[2100];
static char UrlA[2100], ExpectedA[2100], PathA[2100];

/* A path of Length characters in the drive-letter form */
static void TestPath(LPCWSTR Prefix, ULONG Length)
{
    URL_COMPONENTSW PartsW;
    URL_COMPONENTSA PartsA;
    WCHAR Host[64];
    ULONG i, Offset = lstrlenW(Prefix);
    BOOL Ret;

    lstrcpyW(UrlW, Prefix);
    lstrcpyW(UrlW + Offset, L"C:/");
    lstrcpyW(ExpectedW, L"C:\\");
    for (i = 3; i < Length; i++)
        UrlW[Offset + i] = ExpectedW[i] = L'a' + i % 26;
    UrlW[Offset + Length] = ExpectedW[Length] = 0;
    for (i = 0; i <= Offset + Length; i++)
        UrlA[i] = (char)UrlW[i];
    for (i = 0; i <= Length; i++)
        ExpectedA[i] = (char)ExpectedW[i];

    memset(&PartsW, 0, sizeof(PartsW));
    PartsW.dwStructSize = sizeof(PartsW);
    PartsW.lpszHostName = Host;
    PartsW.dwHostNameLength = _countof(Host);
    PartsW.lpszUrlPath = PathW;
    PartsW.dwUrlPathLength = _countof(PathW);
    PathW[0] = 0;
    SetLastError(0xdeadbeef);
    Ret = pCrackUrlW(UrlW, 0, 0, &PartsW);
    ok(Ret, "%ls, %lu: error %lu\n", Prefix, Length, GetLastError());
    ok(PartsW.nScheme == INTERNET_SCHEME_FILE, "%ls, %lu: scheme %d\n", Prefix, Length, PartsW.nScheme);
    ok(PartsW.dwUrlPathLength == Length, "%ls, %lu: length %lu\n", Prefix, Length, PartsW.dwUrlPathLength);
    ok(!lstrcmpW(PathW, ExpectedW), "%ls, %lu: wrong path\n", Prefix, Length);

    memset(&PartsA, 0, sizeof(PartsA));
    PartsA.dwStructSize = sizeof(PartsA);
    PartsA.lpszUrlPath = PathA;
    PartsA.dwUrlPathLength = _countof(PathA);
    PathA[0] = 0;
    SetLastError(0xdeadbeef);
    Ret = pCrackUrlA(UrlA, 0, 0, &PartsA);
    ok(Ret, "%ls, %lu, A: error %lu\n", Prefix, Length, GetLastError());
    ok(PartsA.dwUrlPathLength == Length, "%ls, %lu, A: length %lu\n", Prefix, Length, PartsA.dwUrlPathLength);
    ok(!lstrcmpA(PathA, ExpectedA), "%ls, %lu, A: wrong path\n", Prefix, Length);

    /* one character too small for the path and its terminator */
    memset(&PartsW, 0, sizeof(PartsW));
    PartsW.dwStructSize = sizeof(PartsW);
    PartsW.lpszUrlPath = PathW;
    PartsW.dwUrlPathLength = Length;
    SetLastError(0xdeadbeef);
    Ret = pCrackUrlW(UrlW, 0, 0, &PartsW);
    ok(!Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "%ls, %lu, small buffer: %d, error %lu\n",
       Prefix, Length, Ret, GetLastError());
}

START_TEST(CrackFileUrl)
{
    static const ULONG Lengths[] = { 10, 200, MAX_PATH - 2, MAX_PATH - 1, MAX_PATH, MAX_PATH + 1, 1000, 2000 };
    HMODULE Module = LoadLibraryW(L"wininet.dll");
    URL_COMPONENTSW Parts;
    ULONG i;
    BOOL Ret;

    pCrackUrlA = (FN_CrackUrlA)GetProcAddress(Module, "InternetCrackUrlA");
    pCrackUrlW = (FN_CrackUrlW)GetProcAddress(Module, "InternetCrackUrlW");
    if (!pCrackUrlA || !pCrackUrlW)
    {
        ok(FALSE, "No InternetCrackUrl\n");
        return;
    }

    for (i = 0; i < _countof(Lengths); i++)
    {
        TestPath(L"file://", Lengths[i]);
        TestPath(L"file:///", Lengths[i]);
    }

    /* No path at all */
    memset(&Parts, 0, sizeof(Parts));
    Parts.dwStructSize = sizeof(Parts);
    Parts.lpszUrlPath = PathW;
    Parts.dwUrlPathLength = _countof(PathW);
    SetLastError(0xdeadbeef);
    Ret = pCrackUrlW(L"file://", 0, 0, &Parts);
    ok(!Ret, "No path: success\n");
    ok(GetLastError() == ERROR_INTERNET_UNRECOGNIZED_SCHEME, "No path: error %lu\n", GetLastError());
    ok(Parts.dwUrlPathLength == _countof(PathW), "No path: length %lu\n", Parts.dwUrlPathLength);
}
