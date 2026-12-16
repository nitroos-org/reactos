/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for CredIsProtected[AW] and the argument checks of CredProtect[AW], CredUnprotect[AW] and
 *              CredFindBestCredentialW
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2: a NULL argument is ERROR_INVALID_PARAMETER. CredIsProtected with valid arguments
 * answers for the text given (type 0 for plain text). Where there are no credential keys, CredIsProtected,
 * CredProtect and CredUnprotect with valid arguments are ERROR_NOT_SUPPORTED and CredIsProtected leaves the type
 * alone. The same executable runs on Windows and on ReactOS.
 */

#include "precomp.h"

typedef BOOL (WINAPI *FN_ISPROTW)(LPWSTR, ULONG *);
typedef BOOL (WINAPI *FN_ISPROTA)(LPSTR, ULONG *);
typedef BOOL (WINAPI *FN_PROTW)(BOOL, LPWSTR, DWORD, LPWSTR, DWORD *, ULONG *);
typedef BOOL (WINAPI *FN_PROTA)(BOOL, LPSTR, DWORD, LPSTR, DWORD *, ULONG *);
typedef BOOL (WINAPI *FN_UNPROTW)(BOOL, LPWSTR, DWORD, LPWSTR, DWORD *);
typedef BOOL (WINAPI *FN_UNPROTA)(BOOL, LPSTR, DWORD, LPSTR, DWORD *);
typedef BOOL (WINAPI *FN_FINDBEST)(LPCWSTR, DWORD, DWORD, PVOID *);

#define PENDING 0xdeadf00d

static FN_ISPROTW pIsProtW;
static FN_ISPROTA pIsProtA;

START_TEST(CredProtect)
{
    HMODULE hAdvapi32 = GetModuleHandleW(L"advapi32.dll");
    FN_PROTW pProtW = (FN_PROTW)GetProcAddress(hAdvapi32, "CredProtectW");
    FN_PROTA pProtA = (FN_PROTA)GetProcAddress(hAdvapi32, "CredProtectA");
    FN_UNPROTW pUnprotW = (FN_UNPROTW)GetProcAddress(hAdvapi32, "CredUnprotectW");
    FN_UNPROTA pUnprotA = (FN_UNPROTA)GetProcAddress(hAdvapi32, "CredUnprotectA");
    FN_FINDBEST pFindBest = (FN_FINDBEST)GetProcAddress(hAdvapi32, "CredFindBestCredentialW");
    WCHAR Buffer[260], Out[260];
    CHAR Ansi[260];
    DWORD Length;
    ULONG Type;
    BOOL Ret;

    pIsProtW = (FN_ISPROTW)GetProcAddress(hAdvapi32, "CredIsProtectedW");
    pIsProtA = (FN_ISPROTA)GetProcAddress(hAdvapi32, "CredIsProtectedA");
    if (!pIsProtW || !pIsProtA || !pProtW || !pProtA || !pUnprotW || !pUnprotA || !pFindBest)
    {
        skip("The credential protection calls are not available\n");
        return;
    }

    /* Arguments of CredIsProtected */
    Type = 77;
    SetLastError(PENDING);
    Ret = pIsProtW(NULL, &Type);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "NULL string: %d, %lu\n", Ret, GetLastError());
    ok(Type == 77, "NULL string: type %lu\n", Type);
    SetLastError(PENDING);
    wcscpy(Buffer, L"plain text");
    Ret = pIsProtW(Buffer, NULL);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "NULL type: %d, %lu\n", Ret, GetLastError());
    SetLastError(PENDING);
    Ret = pIsProtA(NULL, &Type);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "NULL ANSI string: %d, %lu\n", Ret, GetLastError());

    /* Valid arguments: Windows answers for the text, where there are no keys the call is not supported */
    Type = 77;
    SetLastError(PENDING);
    Ret = pIsProtW(Buffer, &Type);
    if (Ret)
        ok(Type == 0, "plain text: type %lu\n", Type);
    else
    {
        ok(GetLastError() == ERROR_NOT_SUPPORTED, "CredIsProtectedW: error %lu\n", GetLastError());
        ok(Type == 77, "CredIsProtectedW failed but changed the type to %lu\n", Type);
    }
    strcpy(Ansi, "plain text");
    Type = 77;
    SetLastError(PENDING);
    Ret = pIsProtA(Ansi, &Type);
    if (Ret)
        ok(Type == 0, "ANSI plain text: type %lu\n", Type);
    else
    {
        ok(GetLastError() == ERROR_NOT_SUPPORTED, "CredIsProtectedA: error %lu\n", GetLastError());
        ok(Type == 77, "CredIsProtectedA failed but changed the type to %lu\n", Type);
    }

    /* Argument checks of the others */
    Length = 100;
    SetLastError(PENDING);
    Ret = pProtW(FALSE, NULL, 9, Out, &Length, &Type);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "CredProtectW NULL string: %d, %lu\n", Ret, GetLastError());
    SetLastError(PENDING);
    wcscpy(Buffer, L"K29secret");
    Ret = pProtW(FALSE, Buffer, 9, Out, NULL, &Type);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "CredProtectW NULL length: %d, %lu\n", Ret, GetLastError());
    SetLastError(PENDING);
    strcpy(Ansi, "K29secret");
    Ret = pProtA(FALSE, NULL, 9, Ansi, &Length, &Type);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "CredProtectA NULL string: %d, %lu\n", Ret, GetLastError());
    SetLastError(PENDING);
    wcscpy(Buffer, L"plain text");
    Ret = pUnprotW(FALSE, NULL, 10, Out, &Length);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "CredUnprotectW NULL string: %d, %lu\n", Ret, GetLastError());
    SetLastError(PENDING);
    Ret = pUnprotA(FALSE, NULL, 10, Ansi, &Length);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "CredUnprotectA NULL string: %d, %lu\n", Ret, GetLastError());
    {
        PVOID Credential = NULL;

        SetLastError(PENDING);
        Ret = pFindBest(NULL, 1, 0, &Credential);
        ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "CredFindBestCredentialW NULL target: %d, %lu\n", Ret, GetLastError());
    }

    /* Valid calls: on Windows they work, where there are no credential keys they are not supported */
    Length = 100;
    SetLastError(PENDING);
    Ret = pProtW(FALSE, Buffer, 9, Out, &Length, &Type);
    ok(Ret || GetLastError() == ERROR_NOT_SUPPORTED || GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "CredProtectW valid: %d, %lu\n", Ret, GetLastError());
}
