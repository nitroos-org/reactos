/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Font files named by a caller are opened with the caller's rights
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "../win32nt.h"
#include <aclapi.h>

typedef BOOL (WINAPI *PFN_GetFontResourceInfoW)(LPCWSTR, LPDWORD, LPVOID, DWORD);

static
INT
CALLBACK
CountFacesProc(const LOGFONTW *lf, const TEXTMETRICW *tm, DWORD type, LPARAM lParam)
{
    (*(INT *)lParam)++;
    return 1;
}

static
INT
CountInstalledFaces(VOID)
{
    LOGFONTW lf;
    INT count = 0;
    HDC hdc = CreateCompatibleDC(NULL);

    ZeroMemory(&lf, sizeof(lf));
    lf.lfCharSet = DEFAULT_CHARSET;
    EnumFontFamiliesExW(hdc, &lf, CountFacesProc, (LPARAM)&count, 0);
    DeleteDC(hdc);
    return count;
}

/* Copies the first TrueType file of the Fonts directory to a temporary file */
/* The directory made by MakeFontCopy(.., TRUE), or empty */
static WCHAR g_szDir[MAX_PATH];

static
BOOL
MakeFontCopy(PWSTR pszCopy, BOOL bInDirectory)
{
    WCHAR szFind[MAX_PATH], szSource[MAX_PATH], szTemp[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE hFind;

    GetWindowsDirectoryW(szFind, ARRAYSIZE(szFind));
    wcscat(szFind, L"\\Fonts\\*.ttf");
    hFind = FindFirstFileW(szFind, &fd);
    if (hFind == INVALID_HANDLE_VALUE)
        return FALSE;
    FindClose(hFind);

    GetWindowsDirectoryW(szSource, ARRAYSIZE(szSource));
    wcscat(szSource, L"\\Fonts\\");
    wcscat(szSource, fd.cFileName);

    GetTempPathW(ARRAYSIZE(szTemp), szTemp);
    g_szDir[0] = UNICODE_NULL;
    wcscpy(pszCopy, szTemp);
    if (bInDirectory)
    {
        /* A directory of its own, so that the file is not reachable through a listing of its parent */
        wcscat(pszCopy, L"fontaccdir");
        RemoveDirectoryW(pszCopy);
        if (!CreateDirectoryW(pszCopy, NULL))
            return FALSE;
        wcscpy(g_szDir, pszCopy);
        wcscat(pszCopy, L"\\");
    }
    wcscat(pszCopy, L"fontacc.ttf");
    DeleteFileW(pszCopy);
    return CopyFileW(szSource, pszCopy, FALSE);
}

/* Sets a DACL that refuses reading to the current user and allows what the cleanup needs */
static
BOOL
DenyReadToCurrentUser(PCWSTR pszFile)
{
    HANDLE hToken;
    BYTE Buffer[256];
    DWORD cb;
    PTOKEN_USER pUser = (PTOKEN_USER)Buffer;
    EXPLICIT_ACCESSW ea[2];
    PACL pAcl = NULL;
    DWORD dwError;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
        return FALSE;
    if (!GetTokenInformation(hToken, TokenUser, Buffer, sizeof(Buffer), &cb))
    {
        CloseHandle(hToken);
        return FALSE;
    }
    CloseHandle(hToken);

    ZeroMemory(ea, sizeof(ea));
    ea[0].grfAccessPermissions = FILE_READ_DATA | FILE_READ_EA | FILE_READ_ATTRIBUTES;
    ea[0].grfAccessMode = DENY_ACCESS;
    ea[0].grfInheritance = NO_INHERITANCE;
    ea[0].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea[0].Trustee.ptstrName = (LPWSTR)pUser->User.Sid;
    ea[1].grfAccessPermissions = DELETE | WRITE_DAC | READ_CONTROL | FILE_WRITE_DATA | SYNCHRONIZE;
    ea[1].grfAccessMode = GRANT_ACCESS;
    ea[1].grfInheritance = NO_INHERITANCE;
    ea[1].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea[1].Trustee.ptstrName = (LPWSTR)pUser->User.Sid;

    if (SetEntriesInAclW(2, ea, NULL, &pAcl) != ERROR_SUCCESS)
        return FALSE;
    dwError = SetNamedSecurityInfoW((LPWSTR)pszFile, SE_FILE_OBJECT,
                                    DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                    NULL, NULL, pAcl, NULL);
    LocalFree(pAcl);
    return dwError == ERROR_SUCCESS;
}

static
VOID
RemoveTestFile(PCWSTR pszFile)
{
    /* Restore an open DACL (directory first), then delete */
    if (g_szDir[0])
        SetNamedSecurityInfoW(g_szDir, SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
                              NULL, NULL, NULL, NULL);
    SetNamedSecurityInfoW((LPWSTR)pszFile, SE_FILE_OBJECT,
                          DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
                          NULL, NULL, NULL, NULL);
    /* A font that is still loaded keeps its file open; it can be removed now that the rights are back */
    RemoveFontResourceExW(pszFile, 0, NULL);
    DeleteFileW(pszFile);
    if (g_szDir[0])
    {
        RemoveDirectoryW(g_szDir);
        g_szDir[0] = UNICODE_NULL;
    }
}

static
VOID
TestReadableFile(VOID)
{
    WCHAR szFont[MAX_PATH];
    PFN_GetFontResourceInfoW pGetFontResourceInfoW;
    DWORD cb;
    BOOL ret;
    INT before, after, added;

    if (!is_reactos())
    {
        skip("Font loading of ReactOS only\n");
        return;
    }

    if (!MakeFontCopy(szFont, FALSE))
    {
        skip("No font file to copy\n");
        return;
    }

    before = CountInstalledFaces();
    /* Not private: only the system's list of fonts is searched for a description */
    added = AddFontResourceExW(szFont, 0, NULL);
    ok(added > 0, "AddFontResourceExW() of a readable file returned %d\n", added);
    after = CountInstalledFaces();
    ok(after >= before, "%d faces before, %d after\n", before, after);

    pGetFontResourceInfoW = (PFN_GetFontResourceInfoW)GetProcAddress(GetModuleHandleW(L"gdi32"), "GetFontResourceInfoW");
    if (pGetFontResourceInfoW)
    {
        /* Ask for the size of the title of the loaded font */
        cb = 0;
        SetLastError(0);
        ret = pGetFontResourceInfoW(szFont, &cb, NULL, 1);
        trace("GetFontResourceInfoW of the readable file: %d, %lu bytes, error %lu\n", ret, cb, GetLastError());
        ok(ret && cb > 0, "GetFontResourceInfoW() gave nothing for a loaded readable file\n");
    }

    if (added > 0)
        ok(RemoveFontResourceExW(szFont, 0, NULL), "RemoveFontResourceExW() failed\n");
    ok(CountInstalledFaces() == before, "faces after removal: %d, expected %d\n", CountInstalledFaces(), before);
    DeleteFileW(szFont);
}

static
VOID
TestDeniedFile(VOID)
{
    WCHAR szFont[MAX_PATH];
    PFN_GetFontResourceInfoW pGetFontResourceInfoW;
    DWORD cb;
    BOOL ret;
    INT before, added;
    HANDLE hFile;

    if (!is_reactos())
    {
        skip("Font loading of ReactOS only\n");
        return;
    }

    szFont[0] = UNICODE_NULL;
    if (!MakeFontCopy(szFont, TRUE))
    {
        skip("No font file to copy\n");
        if (szFont[0])
            RemoveTestFile(szFont);
        return;
    }

    /* The user is refused the file and may not list its directory either */
    if (!DenyReadToCurrentUser(szFont) || !DenyReadToCurrentUser(g_szDir))
    {
        skip("Could not set a deny ACL\n");
        RemoveTestFile(szFont);
        return;
    }

    /* The file must really be refused to this user, or the rows below prove nothing */
    hFile = CreateFileW(szFont, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        CloseHandle(hFile);
        skip("The deny ACL does not stop this user from reading the file\n");
        RemoveTestFile(szFont);
        return;
    }

    before = CountInstalledFaces();

    /* Loading it fails and nothing is added */
    SetLastError(0);
    added = AddFontResourceExW(szFont, FR_PRIVATE, NULL);
    ok(added == 0, "AddFontResourceExW() of a file the user may not read returned %d\n", added);
    if (added > 0)
        RemoveFontResourceExW(szFont, FR_PRIVATE, NULL);
    ok(CountInstalledFaces() == before, "faces: %d, expected %d\n", CountInstalledFaces(), before);

    /* Neither is the file described */
    pGetFontResourceInfoW = (PFN_GetFontResourceInfoW)GetProcAddress(GetModuleHandleW(L"gdi32"), "GetFontResourceInfoW");
    if (pGetFontResourceInfoW)
    {
        cb = 0;
        SetLastError(0);
        ok(!pGetFontResourceInfoW(szFont, &cb, NULL, 1), "GetFontResourceInfoW() succeeded for a file the user may not read\n");
        ok(cb == 0, "A size was given: %lu\n", cb);
    }
    RemoveTestFile(szFont);
    ok(CountInstalledFaces() == before, "faces: %d, expected %d\n", CountInstalledFaces(), before);

    /* A font that was loaded while the file was readable: once the user is
       refused the file, it is not described to that user any more */
    if (!pGetFontResourceInfoW || !MakeFontCopy(szFont, TRUE))
        return;

    added = AddFontResourceExW(szFont, 0, NULL);
    if (added > 0)
    {
        if (DenyReadToCurrentUser(szFont) && DenyReadToCurrentUser(g_szDir))
        {
            hFile = CreateFileW(szFont, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
            if (hFile != INVALID_HANDLE_VALUE)
            {
                CloseHandle(hFile);
                skip("The deny ACL does not stop this user from reading the file\n");
            }
            else
            {
                cb = 0;
                SetLastError(0);
                ret = pGetFontResourceInfoW(szFont, &cb, NULL, 1);
                ok(!ret, "GetFontResourceInfoW() described a file the user may not read\n");
                ok(cb == 0, "A size was given: %lu\n", cb);
            }
        }
        else
        {
            skip("Could not set a deny ACL\n");
        }
        RemoveFontResourceExW(szFont, 0, NULL);
    }
    else
    {
        skip("The font did not load\n");
    }
    RemoveTestFile(szFont);
    ok(CountInstalledFaces() == before, "faces: %d, expected %d\n", CountInstalledFaces(), before);
}

/* Sets a DACL that refuses the rights in dwDeny to the current user and allows every other right */
static
BOOL
DenyRightsToCurrentUser(PCWSTR pszFile, DWORD dwDeny)
{
    HANDLE hToken;
    BYTE Buffer[256];
    DWORD cb;
    PTOKEN_USER pUser = (PTOKEN_USER)Buffer;
    EXPLICIT_ACCESSW ea[2];
    PACL pAcl = NULL;
    DWORD dwError;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
        return FALSE;
    if (!GetTokenInformation(hToken, TokenUser, Buffer, sizeof(Buffer), &cb))
    {
        CloseHandle(hToken);
        return FALSE;
    }
    CloseHandle(hToken);

    ZeroMemory(ea, sizeof(ea));
    ea[0].grfAccessPermissions = dwDeny;
    ea[0].grfAccessMode = DENY_ACCESS;
    ea[0].grfInheritance = NO_INHERITANCE;
    ea[0].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea[0].Trustee.ptstrName = (LPWSTR)pUser->User.Sid;
    ea[1].grfAccessPermissions = FILE_ALL_ACCESS;
    ea[1].grfAccessMode = GRANT_ACCESS;
    ea[1].grfInheritance = NO_INHERITANCE;
    ea[1].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea[1].Trustee.ptstrName = (LPWSTR)pUser->User.Sid;

    if (SetEntriesInAclW(2, ea, NULL, &pAcl) != ERROR_SUCCESS)
        return FALSE;
    dwError = SetNamedSecurityInfoW((LPWSTR)pszFile, SE_FILE_OBJECT,
                                    DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                    NULL, NULL, pAcl, NULL);
    LocalFree(pAcl);
    return dwError == ERROR_SUCCESS;
}

/*
 * The rights a caller needs, as measured on Windows 10 for a file that refuses one kind of access:
 * the data (loads: no), the attributes (loads: yes), writing (loads: yes). A font that is loaded and whose
 * file then refuses reading is not described and cannot be removed by the caller.
 */
static
VOID
TestRightsOfTheCaller(VOID)
{
    static const struct
    {
        PCSTR pszName;
        DWORD dwDeny;
        BOOL bLoads;
    } Cells[] =
    {
        { "READ_DATA", FILE_READ_DATA, FALSE },
        { "READ_ATTRIBUTES", FILE_READ_ATTRIBUTES, TRUE },
        { "write rights", FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | DELETE, TRUE },
    };
    WCHAR szFont[MAX_PATH];
    PFN_GetFontResourceInfoW pGetFontResourceInfoW;
    DWORD cb;
    INT i, before, added, loaded;
    BOOL ret;

    if (!is_reactos())
    {
        skip("Font loading of ReactOS only\n");
        return;
    }
    pGetFontResourceInfoW = (PFN_GetFontResourceInfoW)GetProcAddress(GetModuleHandleW(L"gdi32"), "GetFontResourceInfoW");

    for (i = 0; i < ARRAYSIZE(Cells); i++)
    {
        szFont[0] = UNICODE_NULL;
        if (!MakeFontCopy(szFont, TRUE))
        {
            skip("No font file to copy\n");
            if (szFont[0])
                RemoveTestFile(szFont);
            return;
        }
        if (!DenyRightsToCurrentUser(szFont, Cells[i].dwDeny))
        {
            skip("Could not set a deny ACL\n");
            RemoveTestFile(szFont);
            return;
        }

        before = CountInstalledFaces();
        added = AddFontResourceExW(szFont, 0, NULL);
        if (Cells[i].bLoads)
            ok(added > 0, "a file that refuses %s did not load (%d)\n", Cells[i].pszName, added);
        else
            ok(added == 0, "a file that refuses %s loaded (%d)\n", Cells[i].pszName, added);
        if (added > 0)
        {
            if (pGetFontResourceInfoW)
            {
                cb = 0;
                ret = pGetFontResourceInfoW(szFont, &cb, NULL, 1);
                ok(ret && cb > 0, "GetFontResourceInfoW() gave nothing for a loaded file that refuses %s\n", Cells[i].pszName);
            }
            ok(RemoveFontResourceExW(szFont, 0, NULL), "RemoveFontResourceExW() failed with %s refused\n", Cells[i].pszName);
        }
        RemoveTestFile(szFont);
        ok(CountInstalledFaces() == before, "faces: %d, expected %d\n", CountInstalledFaces(), before);
    }

    /* Loaded while readable, then reading is refused: not described, not removed, still loaded */
    szFont[0] = UNICODE_NULL;
    if (!MakeFontCopy(szFont, TRUE))
    {
        skip("No font file to copy\n");
        return;
    }
    before = CountInstalledFaces();
    added = AddFontResourceExW(szFont, 0, NULL);
    if (added > 0)
    {
        loaded = CountInstalledFaces();
        if (DenyRightsToCurrentUser(szFont, FILE_READ_DATA | FILE_READ_EA))
        {
            if (pGetFontResourceInfoW)
            {
                cb = 0;
                ret = pGetFontResourceInfoW(szFont, &cb, NULL, 1);
                ok(!ret && cb == 0, "a loaded font whose file refuses reading was described (%d, %lu)\n", ret, cb);
            }
            ok(!RemoveFontResourceExW(szFont, 0, NULL), "a font whose file refuses reading was removed\n");
            ok(CountInstalledFaces() == loaded, "faces: %d, expected %d\n", CountInstalledFaces(), loaded);

            /* a thread that impersonates its own user at the identification level does not get round it */
            if (ImpersonateSelf(SecurityIdentification))
            {
                ret = RemoveFontResourceExW(szFont, 0, NULL);
                RevertToSelf();
                ok(!ret, "a font whose file refuses reading was removed by an identification level thread\n");
                ok(CountInstalledFaces() == loaded, "faces: %d, expected %d\n", CountInstalledFaces(), loaded);
            }
            else
            {
                skip("ImpersonateSelf failed with %lu\n", GetLastError());
            }
        }
        else
        {
            skip("Could not set a deny ACL\n");
        }
        /* with the rights back, the font goes */
        SetNamedSecurityInfoW(szFont, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
                              NULL, NULL, NULL, NULL);
        ok(RemoveFontResourceExW(szFont, 0, NULL), "RemoveFontResourceExW() failed once the file is readable again\n");
    }
    else
    {
        skip("The font did not load\n");
    }
    RemoveTestFile(szFont);
    ok(CountInstalledFaces() == before, "faces: %d, expected %d\n", CountInstalledFaces(), before);
}

/* The file is checked against the token of the thread: a thread that impersonates the anonymous user is
   refused a file only its caller may read */
static
VOID
TestThreadToken(VOID)
{
    WCHAR szFont[MAX_PATH];
    INT before, added;

    if (!is_reactos())
    {
        skip("Font loading of ReactOS only\n");
        return;
    }

    szFont[0] = UNICODE_NULL;
    if (!MakeFontCopy(szFont, TRUE))
    {
        skip("No font file to copy\n");
        return;
    }
    before = CountInstalledFaces();

    /* The file is open to its owner only */
    if (!DenyRightsToCurrentUser(szFont, FILE_WRITE_EA))
    {
        skip("Could not set the ACL\n");
        RemoveTestFile(szFont);
        return;
    }

    if (!ImpersonateAnonymousToken(GetCurrentThread()))
    {
        skip("The thread cannot impersonate the anonymous user (%lu)\n", GetLastError());
        RemoveTestFile(szFont);
        return;
    }
    added = AddFontResourceExW(szFont, 0, NULL);
    RevertToSelf();
    ok(added == 0, "the anonymous user loaded a file only its owner may read (%d)\n", added);
    if (added > 0)
        RemoveFontResourceExW(szFont, 0, NULL);

    added = AddFontResourceExW(szFont, 0, NULL);
    ok(added > 0, "the owner could not load its file (%d)\n", added);
    if (added > 0)
        RemoveFontResourceExW(szFont, 0, NULL);
    RemoveTestFile(szFont);
    ok(CountInstalledFaces() == before, "faces: %d, expected %d\n", CountInstalledFaces(), before);
}

static
VOID
TestFontSetAndText(VOID)
{
    HDC hdc, hdcMem;
    HBITMAP hbm, hbmOld;
    HFONT hFont, hFontOld;
    BITMAPINFO bmi;
    DWORD *pBits = NULL;
    DWORD hash = 5381, i, lit = 0;
    static const WCHAR szText[] = L"Font check 0123";
    INT faces;

    faces = CountInstalledFaces();
    ok(faces > 0, "No installed faces\n");
    printf("installed faces: %d\n", faces);

    hdc = GetDC(NULL);
    hdcMem = CreateCompatibleDC(hdc);
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = 160;
    bmi.bmiHeader.biHeight = -32;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (PVOID *)&pBits, NULL, 0);
    ok(hbm != NULL && pBits != NULL, "CreateDIBSection failed\n");
    if (hbm && pBits)
    {
        hbmOld = SelectObject(hdcMem, hbm);
        hFont = CreateFontW(-16, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, L"Tahoma");
        hFontOld = SelectObject(hdcMem, hFont);
        PatBlt(hdcMem, 0, 0, 160, 32, WHITENESS);
        SetBkMode(hdcMem, TRANSPARENT);
        TextOutW(hdcMem, 2, 2, szText, ARRAYSIZE(szText) - 1);
        GdiFlush();
        for (i = 0; i < 160 * 32; i++)
        {
            if ((pBits[i] & 0xFFFFFF) != 0xFFFFFF)
                lit++;
            hash = hash * 33 + pBits[i];
        }
        ok(lit > 0, "Nothing was drawn\n");
        printf("text pixels: %lu hash: %08lx\n", lit, hash);
        SelectObject(hdcMem, hFontOld);
        DeleteObject(hFont);
        SelectObject(hdcMem, hbmOld);
        DeleteObject(hbm);
    }
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdc);
}

START_TEST(NtGdiAddFontResourceAccess)
{
    TestFontSetAndText();
    TestReadableFile();
    TestDeniedFile();
    TestRightsOfTheCaller();
    TestThreadToken();
}
