/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Helpers for the RestrictedTokenStart test
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * GUI subsystem (no console to set up), built twice:
 * - user32_apitest_rtku.exe (RTK_USER32) imports user32: it exits 0 once it runs, so a start that
 *   fails in the initialisation of user32 ends the process with the status of that failure;
 * - user32_apitest_rtkk.exe imports kernel32 only and does one step, given as the command line:
 *   "u" LoadLibrary user32, "c" LoadLibrary crypt32, "a" CryptAcquireContextW(PROV_RSA_FULL,
 *   CRYPT_VERIFYCONTEXT) through LoadLibrary advapi32. Exit code 0, or the error of the step.
 */

#include <windef.h>
#include <winbase.h>
#ifdef RTK_USER32
#include <winuser.h>
#endif
#include <wincrypt.h>

typedef BOOL (WINAPI *ACQUIRE)(HCRYPTPROV *, LPCWSTR, LPCWSTR, DWORD, DWORD);
typedef BOOL (WINAPI *RELEASE)(HCRYPTPROV, DWORD);

int WINAPI
wWinMain(HINSTANCE Instance, HINSTANCE Previous, LPWSTR CmdLine, int Show)
{
#ifdef RTK_USER32
    return GetProcessWindowStation() ? 0 : 1;
#else
    HMODULE Module;
    ACQUIRE Acquire;
    RELEASE Release;
    HCRYPTPROV Prov;

    while (*CmdLine == L' ')
        CmdLine++;
    switch (*CmdLine)
    {
        case L'u':
            return LoadLibraryW(L"user32.dll") ? 0 : (int)GetLastError();
        case L'c':
            return LoadLibraryW(L"crypt32.dll") ? 0 : (int)GetLastError();
        case L'a':
            Module = LoadLibraryW(L"advapi32.dll");
            if (!Module)
                return (int)GetLastError();
            Acquire = (ACQUIRE)GetProcAddress(Module, "CryptAcquireContextW");
            Release = (RELEASE)GetProcAddress(Module, "CryptReleaseContext");
            if (!Acquire || !Release)
                return 0x7f;
            if (!Acquire(&Prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT))
                return (int)GetLastError();
            Release(Prov, 0);
            return 0;
    }
    return 0x57;
#endif
}
