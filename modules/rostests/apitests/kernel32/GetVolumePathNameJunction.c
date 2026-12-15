/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GetVolumePathNameW for paths below a junction to a directory of the same volume
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 with a junction (mklink /j) and a directory symbolic link made in the temporary
 * folder: every path through them, existing or not, a wildcard or a relative path, gives the drive root of
 * the path ("C:\"). It succeeds and leaves GetLastError() at 234 (also on Windows, so that is not tested).
 *
 * A junction or directory symbolic link to a directory of ANOTHER volume gives the root of that volume ("R:\", also
 * for a name that starts with \\?\ and for a relative path from a directory inside the link); a volume mount point
 * folder gives the folder with a trailing backslash (the \\?\ prefix stays). A buffer for three characters gets the
 * drive root without its backslash ("C:"); one or two characters, or too few for any longer result, fail with
 * ERROR_FILENAME_EXCED_RANGE and an empty buffer, no characters at all with ERROR_INVALID_PARAMETER. Nothing is
 * written beyond the buffer.
 */

#include "precomp.h"
#include <strsafe.h>

static void RunHidden(PCWSTR pszCmd)
{
    WCHAR szCmd[1024];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    StringCchCopyW(szCmd, _countof(szCmd), pszCmd);
    if (CreateProcessW(NULL, szCmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        WaitForSingleObject(pi.hProcess, 30000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}

static BOOL IsLink(PCWSTR pszPath)
{
    DWORD dwAttr = GetFileAttributesW(pszPath);

    return dwAttr != INVALID_FILE_ATTRIBUTES && (dwAttr & FILE_ATTRIBUTE_REPARSE_POINT);
}

static void Check(PCWSTR pszRoot, PCWSTR pszLabel, PCWSTR pszPath)
{
    WCHAR szOut[MAX_PATH] = L"#";
    BOOL bRet = GetVolumePathNameW(pszPath, szOut, _countof(szOut));

    ok(bRet, "%ls: failed, error %lu\n", pszLabel, GetLastError());
    ok(!lstrcmpiW(szOut, pszRoot), "%ls: '%ls', expected '%ls'\n", pszLabel, szOut, pszRoot);
}

/* The result and the last error for a buffer of cch characters; chars after the buffer must stay untouched */
static void CheckSmall(PCWSTR pszPath, DWORD cch, BOOL bExpect, PCWSTR pszExpect, DWORD dwError)
{
    WCHAR szOut[16];
    BOOL bRet;
    DWORD dwErr;
    UINT i;

    for (i = 0; i < _countof(szOut); i++)
        szOut[i] = L'#';
    SetLastError(0xdeadbeef);
    bRet = GetVolumePathNameW(pszPath, szOut, cch);
    dwErr = GetLastError();
    ok(bRet == bExpect, "%ls with %lu characters: returned %d, error %lu\n", pszPath, cch, bRet, dwErr);
    if (!bExpect)
    {
        ok(dwErr == dwError, "%ls with %lu characters: error %lu, expected %lu\n", pszPath, cch, dwErr, dwError);
        ok(cch == 0 ? szOut[0] == L'#' : szOut[0] == 0, "%ls with %lu characters: first character 0x%x\n", pszPath, cch, szOut[0]);
    }
    else
        ok(!lstrcmpiW(szOut, pszExpect), "%ls with %lu characters: '%ls', expected '%ls'\n", pszPath, cch, szOut, pszExpect);
    for (i = cch; i < _countof(szOut); i++)
        ok(szOut[i] == L'#', "%ls with %lu characters: character %u written\n", pszPath, cch, i);
}

static void TestSmallBuffer(PCWSTR pszRoot)
{
    WCHAR szPath[MAX_PATH], szPrefixed[MAX_PATH], szNoSlash[4];
    DWORD cch;

    StringCchPrintfW(szPath, _countof(szPath), L"%sgvpn_small\\x", pszRoot);
    StringCchPrintfW(szPrefixed, _countof(szPrefixed), L"\\\\?\\%sgvpn_small\\x", pszRoot);
    szNoSlash[0] = pszRoot[0]; szNoSlash[1] = L':'; szNoSlash[2] = 0;
    for (cch = 0; cch <= 6; cch++)
    {
        if (cch == 0)
            CheckSmall(szPath, cch, FALSE, NULL, ERROR_INVALID_PARAMETER);
        else if (cch < 3)
            CheckSmall(szPath, cch, FALSE, NULL, ERROR_FILENAME_EXCED_RANGE);
        else if (cch == 3)
            CheckSmall(szPath, cch, TRUE, szNoSlash, 0);
        else
            CheckSmall(szPath, cch, TRUE, pszRoot, 0);
        /* \\?\X:\ needs 7 characters; nothing shorter is a drive root */
        if (cch == 0)
            CheckSmall(szPrefixed, cch, FALSE, NULL, ERROR_INVALID_PARAMETER);
        else if (cch < 7)
            CheckSmall(szPrefixed, cch, FALSE, NULL, ERROR_FILENAME_EXCED_RANGE);
    }
    CheckSmall(szPath, 3, TRUE, szNoSlash, 0);
}

/* A fixed drive other than the one the test directory is on, where a directory can be made */
static WCHAR FindOtherDrive(WCHAR chTemp, PWSTR pszDir)
{
    WCHAR ch, szRoot[4];

    for (ch = L'A'; ch <= L'Z'; ch++)
    {
        if (ch == (WCHAR)(chTemp & ~0x20))
            continue;
        szRoot[0] = ch; szRoot[1] = L':'; szRoot[2] = L'\\'; szRoot[3] = 0;
        if (GetDriveTypeW(szRoot) != DRIVE_FIXED)
            continue;
        StringCchPrintfW(pszDir, MAX_PATH, L"%sgvpnother%lu", szRoot, GetCurrentProcessId());
        if (CreateDirectoryW(pszDir, NULL))
            return ch;
    }
    return 0;
}

/* Does the link at pszLink lead to a directory of another volume, as a junction (pszKind "/j") or a symbolic link */
static void TestOtherVolume(PCWSTR pszBase, PCWSTR pszKind, PCWSTR pszName, PCWSTR pszTarget, PCWSTR pszRoot)
{
    WCHAR szCmd[1024], szPath[MAX_PATH], szOld[MAX_PATH], szLabel[64];
    static const PCWSTR s_Tails[] = { L"", L"\\f.txt", L"\\nomatch", L"\\nomatch*.zzz", L"\\sub\\x" };
    UINT i;

    StringCchPrintfW(szCmd, _countof(szCmd), L"cmd.exe /c mklink %s \"%s\\%s\" \"%s\" >NUL", pszKind, pszBase, pszName, pszTarget);
    RunHidden(szCmd);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", pszBase, pszName);
    if (!IsLink(szPath))
    {
        skip("cannot create %ls %ls\n", pszKind, pszName);
        return;
    }
    for (i = 0; i < _countof(s_Tails); i++)
    {
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s%s", pszBase, pszName, s_Tails[i]);
        StringCchPrintfW(szLabel, _countof(szLabel), L"%s %s%s", pszKind, pszName, s_Tails[i]);
        Check(pszRoot, szLabel, szPath);
        StringCchPrintfW(szPath, _countof(szPath), L"\\\\?\\%s\\%s%s", pszBase, pszName, s_Tails[i]);
        StringCchPrintfW(szLabel, _countof(szLabel), L"%s \\?\\...%s%s", pszKind, pszName, s_Tails[i]);
        Check(pszRoot, szLabel, szPath);
    }
    GetCurrentDirectoryW(_countof(szOld), szOld);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", pszBase, pszName);
    if (SetCurrentDirectoryW(szPath))
    {
        Check(pszRoot, L"'.' in the link", L".");
        Check(pszRoot, L"'f.txt' in the link", L"f.txt");
        SetCurrentDirectoryW(szOld);
    }
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", pszBase, pszName);
    RemoveDirectoryW(szPath);
}

/* A volume mount point folder: the folder, with a trailing backslash */
static void TestMountFolder(PCWSTR pszBase, WCHAR chOther)
{
    WCHAR szCmd[1024], szPath[MAX_PATH], szWant[MAX_PATH], szVol[64], szRoot[4], szOld[MAX_PATH];
    static const PCWSTR s_Tails[] = { L"", L"\\", L"\\nomatch", L"\\sub\\x" };
    UINT i;

    szRoot[0] = chOther; szRoot[1] = L':'; szRoot[2] = L'\\'; szRoot[3] = 0;
    if (!GetVolumeNameForVolumeMountPointW(szRoot, szVol, _countof(szVol)))
    {
        skip("no volume name for %ls\n", szRoot);
        return;
    }
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\mnt", pszBase);
    CreateDirectoryW(szPath, NULL);
    StringCchPrintfW(szCmd, _countof(szCmd), L"cmd.exe /c mountvol \"%s\" %s >NUL", szPath, szVol);
    RunHidden(szCmd);
    if (!IsLink(szPath))
    {
        skip("cannot mount a volume on a folder\n");
        RemoveDirectoryW(szPath);
        return;
    }
    StringCchPrintfW(szWant, _countof(szWant), L"%s\\mnt\\", pszBase);
    for (i = 0; i < _countof(s_Tails); i++)
    {
        WCHAR szLabel[64];

        StringCchPrintfW(szPath, _countof(szPath), L"%s\\mnt%s", pszBase, s_Tails[i]);
        StringCchPrintfW(szLabel, _countof(szLabel), L"mount folder%s", s_Tails[i]);
        Check(szWant, szLabel, szPath);
    }
    StringCchPrintfW(szPath, _countof(szPath), L"\\\\?\\%s\\mnt\\nomatch", pszBase);
    StringCchPrintfW(szWant, _countof(szWant), L"\\\\?\\%s\\mnt\\", pszBase);
    Check(szWant, L"\\\\?\\ mount folder nomatch", szPath);
    GetCurrentDirectoryW(_countof(szOld), szOld);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\mnt", pszBase);
    StringCchPrintfW(szWant, _countof(szWant), L"%s\\mnt\\", pszBase);
    if (SetCurrentDirectoryW(szPath))
    {
        Check(szWant, L"'.' in the mount folder", L".");
        Check(szWant, L"'x' in the mount folder", L"x");
        SetCurrentDirectoryW(szOld);
    }
    StringCchPrintfW(szCmd, _countof(szCmd), L"cmd.exe /c mountvol \"%s\" /d >NUL", szPath);
    RunHidden(szCmd);
    RemoveDirectoryW(szPath);
}

START_TEST(GetVolumePathNameJunction)
{
    WCHAR szTemp[MAX_PATH], szBase[MAX_PATH], szPath[MAX_PATH], szCmd[1024], szRoot[4], szOld[MAX_PATH];
    static const PCWSTR s_Tails[] =
    {
        L"\\real\\f.txt", L"\\jn", L"\\jn\\f.txt", L"\\jn\\nomatch", L"\\jn\\nomatch*.zzz", L"\\jn\\sub\\x"
    };
    UINT i;
    WCHAR chOther, szOther[MAX_PATH];
    DWORD cch = GetTempPathW(_countof(szTemp), szTemp);

    if (!cch || cch >= _countof(szTemp) - 40 || szTemp[1] != L':')
    {
        skip("the temporary folder is not on a drive letter: %ls\n", szTemp);
        return;
    }
    szRoot[0] = szTemp[0]; szRoot[1] = L':'; szRoot[2] = L'\\'; szRoot[3] = 0;
    StringCchPrintfW(szBase, _countof(szBase), L"%sgvpnjunction%lu", szTemp, GetCurrentProcessId());
    GetCurrentDirectoryW(_countof(szOld), szOld);

    TestSmallBuffer(szRoot);

    StringCchPrintfW(szPath, _countof(szPath), L"%s", szBase);
    if (!CreateDirectoryW(szPath, NULL))
    {
        skip("cannot create %ls\n", szPath);
        return;
    }
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\real", szBase);
    CreateDirectoryW(szPath, NULL);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\real\\f.txt", szBase);
    CloseHandle(CreateFileW(szPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    StringCchPrintfW(szCmd, _countof(szCmd), L"cmd.exe /c mklink /j \"%s\\jn\" \"%s\\real\" >NUL", szBase, szBase);
    RunHidden(szCmd);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\jn", szBase);
    if (!IsLink(szPath))
    {
        skip("cannot create a junction\n");
        goto done;
    }

    for (i = 0; i < _countof(s_Tails); i++)
    {
        StringCchPrintfW(szPath, _countof(szPath), L"%s%s", szBase, s_Tails[i]);
        Check(szRoot, s_Tails[i], szPath);
    }

    StringCchPrintfW(szPath, _countof(szPath), L"%s\\jn", szBase);
    if (SetCurrentDirectoryW(szPath))
    {
        Check(szRoot, L"'.' in the junction", L".");
        Check(szRoot, L"'f.txt' in the junction", L"f.txt");
        SetCurrentDirectoryW(szOld);
    }

    /* The directory symbolic link, when this account may make one */
    StringCchPrintfW(szCmd, _countof(szCmd), L"cmd.exe /c mklink /d \"%s\\sl\" \"%s\\real\" >NUL", szBase, szBase);
    RunHidden(szCmd);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\sl\\nomatch", szBase);
    StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\sl", szBase);
    if (IsLink(szCmd))
    {
        Check(szRoot, L"symlink \\sl\\nomatch", szPath);
        RemoveDirectoryW(szCmd);
    }
    else
        skip("cannot create a directory symbolic link\n");

    /* Links to a directory of another volume, and a mount point folder */
    chOther = FindOtherDrive(szTemp[0], szOther);
    if (chOther)
    {
        WCHAR szOtherRoot[4], szTarget[MAX_PATH];

        szOtherRoot[0] = chOther; szOtherRoot[1] = L':'; szOtherRoot[2] = L'\\'; szOtherRoot[3] = 0;
        StringCchPrintfW(szTarget, _countof(szTarget), L"%s\\real", szOther);
        CreateDirectoryW(szTarget, NULL);
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\real\\f.txt", szOther);
        CloseHandle(CreateFileW(szPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
        TestOtherVolume(szBase, L"/j", L"jo", szTarget, szOtherRoot);
        TestOtherVolume(szBase, L"/d", L"so", szTarget, szOtherRoot);
        TestMountFolder(szBase, chOther);
        DeleteFileW(szPath);
        RemoveDirectoryW(szTarget);
        RemoveDirectoryW(szOther);
    }
    else
        skip("there is no second fixed volume\n");

done:
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\jn", szBase);
    RemoveDirectoryW(szPath);   /* the link itself, not its target */
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\real\\f.txt", szBase);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\real", szBase);
    RemoveDirectoryW(szPath);
    RemoveDirectoryW(szBase);
}
