/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     GetRequestedRuntimeInfo when no .NET runtime is installed
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values were measured on Windows 10 without .NET 3.5.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>

typedef HRESULT (WINAPI *FN_GetRequestedRuntimeInfo)(LPCWSTR, LPCWSTR, LPCWSTR, DWORD, DWORD,
                                                     LPWSTR, DWORD, DWORD *, LPWSTR, DWORD, DWORD *);

static BOOL
KeyExists(PCWSTR Key)
{
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Key, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

/* The names mscoree looks for below a Mono directory */
static BOOL
HasMonoDll(PCWSTR Directory)
{
    static const PCWSTR Names[] =
    {
#ifdef _M_IX86
        L"\\bin\\libmono-2.0-x86.dll",
#elif defined(_M_AMD64)
        L"\\bin\\libmono-2.0-x86_64.dll",
#endif
        L"\\bin\\mono-2.0.dll",
        L"\\bin\\libmono-2.0.dll"
    };
    WCHAR Path[MAX_PATH * 2];
    UINT i;

    for (i = 0; i < _countof(Names); i++)
    {
        lstrcpyW(Path, Directory);
        lstrcatW(Path, Names[i]);
        if (GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES)
            return TRUE;
    }
    return FALSE;
}

/* The same two places mscoree takes Mono from: %windir%\mono\mono-2.0 and the current user's key */
static BOOL
MonoInstalled(void)
{
    WCHAR Path[MAX_PATH] = { 0 };
    DWORD Size = sizeof(Path) - sizeof(WCHAR), Type;
    HKEY hKey;
    LSTATUS Status;

    GetWindowsDirectoryW(Path, MAX_PATH - 20);
    lstrcatW(Path, L"\\mono\\mono-2.0");
    if (HasMonoDll(Path))
        return TRUE;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Wine\\Mono", 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;
    ZeroMemory(Path, sizeof(Path));
    Status = RegQueryValueExW(hKey, L"RuntimePath", NULL, &Type, (BYTE *)Path, &Size);
    RegCloseKey(hKey);
    return Status == ERROR_SUCCESS && Type == REG_SZ && HasMonoDll(Path);
}

/* A .NET 2.0 to 3.5 runtime, or Mono, would be a right answer to the request */
static BOOL
RuntimeInstalled(void)
{
    return KeyExists(L"SOFTWARE\\Microsoft\\NET Framework Setup\\NDP\\v2.0.50727") ||
           KeyExists(L"SOFTWARE\\Microsoft\\NET Framework Setup\\NDP\\v3.5") ||
           MonoInstalled();
}

START_TEST(RuntimeInfo)
{
    /* upgrade version, do not return the directory, with and without the error dialog */
    static const DWORD Flags[] = { 0x51, 0x11 };
    FN_GetRequestedRuntimeInfo pGetRequestedRuntimeInfo;
    HMODULE hMscoree;
    WCHAR Version[64];
    DWORD Length;
    HRESULT hr;
    INT i;

    if (RuntimeInstalled())
    {
        skip("A .NET 2.0 runtime or Mono is installed\n");
        return;
    }

    hMscoree = LoadLibraryW(L"mscoree.dll");
    ok(hMscoree != NULL, "LoadLibraryW failed: %lu\n", GetLastError());
    if (!hMscoree)
        return;

    pGetRequestedRuntimeInfo = (FN_GetRequestedRuntimeInfo)GetProcAddress(hMscoree, "GetRequestedRuntimeInfo");
    ok(pGetRequestedRuntimeInfo != NULL, "no GetRequestedRuntimeInfo\n");
    if (pGetRequestedRuntimeInfo)
    {
        for (i = 0; i < _countof(Flags); i++)
        {
            Version[0] = 0;
            Length = 0;
            hr = pGetRequestedRuntimeInfo(NULL, L"v2.0.0", NULL, 0, Flags[i], NULL, 0, NULL,
                                          Version, _countof(Version), &Length);
            ok(hr == (HRESULT)0x80131700, "flags 0x%lx: got 0x%08lx\n", Flags[i], hr);
            ok(Version[0] == 0, "flags 0x%lx: version %ls\n", Flags[i], Version);
        }
    }

    FreeLibrary(hMscoree);
}
