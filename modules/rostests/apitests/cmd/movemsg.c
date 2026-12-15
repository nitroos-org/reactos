/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the result lines and the failure texts of the cmd.exe command move
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10, the same with cmd /c. MOVE prints no "from => to" line: it says
 * "        1 file(s) moved." (or "dir(s)") on the output when it is done, with the number of the files that
 * were moved, also "        0 file(s) moved." when the move failed. The reason of a failure is the system text on
 * the error stream, and the exit code is 1. With a wildcard in the source every file that is moved is listed with
 * its full path first. A wrong command line (no name, three names, a name with a comma, a semicolon or an equal
 * sign in it, another switch than /Y and /-Y, /Y with /-Y) is "The syntax of the command is incorrect.", a
 * wildcard in the destination is "The filename, directory name, or volume label syntax is incorrect.", several
 * files to one file is "Cannot move multiple files to a single file.", a destination drive that is not there
 * is "The system cannot find the drive specified." alone, a directory moved into itself is "The process cannot
 * access the file because it is being used by another process." alone. With /-Y the question is answered
 * by the line that is read from the input; with an input that ends the answer is no.
 *
 * To another volume a directory is not moved: the failure text is "Access is denied.", the exit code 1, and the
 * directory and the destination are as they were. A file that is there is kept with /-Y ("The file exists."). That
 * needs two volumes, so it is not tried here. A drive made with subst is the volume it points into on Windows 10,
 * so a move to it is a move on one volume: that is tried with such a drive when subst works.
 */

#include "precomp.h"
#include <strsafe.h>

#define SYNTAX  "The syntax of the command is incorrect.\r\n"
#define NAMEBAD "The filename, directory name, or volume label syntax is incorrect.\r\n"
#define MANY    "Cannot move multiple files to a single file.\r\n"
#define DRIVE   "The system cannot find the drive specified.\r\n"
#define PATH    "The system cannot find the path specified.\r\n"
#define FILEN   "The system cannot find the file specified.\r\n"
#define SHARING "The process cannot access the file because it is being used by another process.\r\n"
#define DENIED  "Access is denied.\r\n"
#define ONE     "        1 file(s) moved.\r\n"
#define NONE    "        0 file(s) moved.\r\n"
#define ONEDIR  "        1 dir(s) moved.\r\n"
#define NODIR   "        0 dir(s) moved.\r\n"
#define PROMPT  "Overwrite %D\\ex.txt? (Yes/No/All): "

static const struct
{
    PCSTR pszCommand;   /* '%' is the drive that is not there, '$' a drive made with subst that leads into the test directory */
    DWORD dwExit;
    PCSTR pszWantOut;   /* %D is the directory of the test */
    PCSTR pszWantErr;
} s_Cases[] =
{
    { "move a.txt n.txt", 0, ONE, "" },
    { "move a.txt sub", 0, ONE, "" },
    { "move a.txt sub\\", 0, ONE, "" },
    { "move a.txt", 0, ONE, "" },
    { "move a.txt a.txt", 0, ONE, "" },
    { "move a.txt nodir", 0, ONE, "" },
    { "move d1 d3", 0, ONEDIR, "" },
    { "move d1 sub\\d1", 0, ONEDIR, "" },
    { "move /y a.txt ex.txt", 0, ONE, "" },
    { "move *.txt sub", 0, "%D\\a.txt\r\n%D\\b.txt\r\n%D\\c.txt\r\n%D\\ex.txt\r\n%D\\ro.txt\r\n        5 file(s) moved.\r\n", "" },
    { "move /y *.txt sub", 0, "%D\\a.txt\r\n%D\\b.txt\r\n%D\\c.txt\r\n%D\\ex.txt\r\n%D\\ro.txt\r\n        5 file(s) moved.\r\n", "" },
    { "move /y a.txt ro.txt", 1, NONE, DENIED },
    { "move a.txt nodir\\x.txt", 1, NONE, PATH },
    { "move a.txt nodir\\", 1, NONE, PATH },
    { "move d1 d1x\\", 1, NODIR, PATH },
    { "move . emptydir", 1, "", SHARING },
    { "move d1 d1", 1, "", SHARING },
    { "move a.txt %:\\x.txt", 1, "", DRIVE },
    { "move", 1, "", SYNTAX },
    { "move a.txt b.txt c.txt", 1, "", SYNTAX },
    { "move a.txt,b.txt sub", 1, "", SYNTAX },
    { "move a.txt;b.txt sub", 1, "", SYNTAX },
    { "move a.txt=b.txt sub", 1, "", SYNTAX },
    { "move /z a.txt n.txt", 1, "", SYNTAX },
    { "move /y /-y a.txt n.txt", 1, "", SYNTAX },
    { "move a.txt *.bak", 1, "", NAMEBAD },
    { "move *.txt *.bak", 1, "", NAMEBAD },
    { "move *.txt ex.txt", 1, "", MANY },
    { "move nofile.txt sub", 1, "", FILEN },
    /* a drive made with subst is the volume it points into, so these are moves on one volume (Windows 10) */
    { "move d1 $:\\w\\d3", 0, ONEDIR, "" },
    { "move a.txt $:\\w\\n.txt", 0, ONE, "" },
    { "move /y a.txt $:\\w\\ex.txt", 0, ONE, "" },
    { "move d1 $:\\w\\d1", 1, "", SHARING },
    /* the question: the answer is the line of the input, and the end of the input is no */
    { "move /-y a.txt ex.txt < ..\\no.txt", 0, PROMPT "n\r\n" NONE, "" },
    { "move /-y a.txt ex.txt < ..\\yes.txt", 0, PROMPT "y\r\n" ONE, "" },
    { "move /-y a.txt ex.txt < nul", 0, PROMPT "\r\n" NONE, "" },
    { "move /-y a.txt ex.txt < ..\\all.txt", 0, PROMPT "a\r\n" ONE, "" },
};

static DWORD ReadAll(PCWSTR pszPath, PCHAR pBuf, DWORD cbBuf)
{
    DWORD cb = 0;
    HANDLE h = CreateFileW(pszPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return (DWORD)-1;
    if (!ReadFile(h, pBuf, cbBuf - 1, &cb, NULL))
        cb = 0;
    CloseHandle(h);
    pBuf[cb] = 0;
    return cb;
}

/* Runs "cmd.exe /d /c <command>" in pszDir; returns the exit code, which is the one of the command */
static DWORD RunCmd(PCWSTR pszComSpec, PCWSTR pszDir, PCWSTR pszCommand)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR szCmd[2048];
    DWORD dwExit = (DWORD)-1;

    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c %s", pszComSpec, pszCommand);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, pszDir, &si, &pi))
    {
        ok(0, "CreateProcess failed, error %lu\n", GetLastError());
        return dwExit;
    }
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 99);
    GetExitCodeProcess(pi.hProcess, &dwExit);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return dwExit;
}

static BOOL WriteText(PCWSTR pszPath, PCSTR pszText)
{
    DWORD dwWritten;
    HANDLE h = CreateFileW(pszPath, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(h, pszText, (DWORD)strlen(pszText), &dwWritten, NULL);
    CloseHandle(h);
    return TRUE;
}

/* Puts the same files in the directory pszWork before each case */
static void Prepare(PCWSTR pszComSpec, PCWSTR pszBase, PCWSTR pszWork)
{
    static const PCSTR Files[] = { "a.txt", "b.txt", "c.txt", "ex.txt", "ro.txt", "sub\\s.txt", "d1\\f1.txt" };
    static const PCSTR Dirs[] = { "sub", "d1", "d2", "emptydir" };
    WCHAR szPath[MAX_PATH], szCmd[MAX_PATH * 2];
    UINT i;

    StringCchPrintfW(szCmd, _countof(szCmd), L"attrib -r \"%s\\ro.txt\" 2>nul & rd /s /q \"%s\" 2>nul", pszWork, pszWork);
    RunCmd(pszComSpec, pszBase, szCmd);
    CreateDirectoryW(pszWork, NULL);
    for (i = 0; i < _countof(Dirs); i++)
    {
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%S", pszWork, Dirs[i]);
        CreateDirectoryW(szPath, NULL);
    }
    for (i = 0; i < _countof(Files); i++)
    {
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%S", pszWork, Files[i]);
        WriteText(szPath, "x\r\n");
    }
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\ro.txt", pszWork);
    SetFileAttributesW(szPath, FILE_ATTRIBUTE_READONLY);
}

/* The wanted text with the directory in it */
static void Expand(PCSTR pszWant, PCSTR pszDir, PCHAR pszOut, SIZE_T cchOut)
{
    SIZE_T cch = 0;

    while (*pszWant && cch + 1 < cchOut)
    {
        if (pszWant[0] == '%' && pszWant[1] == 'D')
        {
            SIZE_T cchDir = strlen(pszDir);

            if (cch + cchDir + 1 >= cchOut)
                break;
            memcpy(pszOut + cch, pszDir, cchDir);
            cch += cchDir;
            pszWant += 2;
        }
        else
        {
            pszOut[cch++] = *pszWant++;
        }
    }
    pszOut[cch] = 0;
}

START_TEST(movemsg)
{
    WCHAR szBase[MAX_PATH], szWork[MAX_PATH], szFile[MAX_PATH], szComSpec[MAX_PATH], szCmd[1024], szCommand[256];
    CHAR *pOut, *pErr, szCommandA[256], szWantOut[2048], szWorkA[MAX_PATH];
    DWORD cch, cbOut, cbErr, dwExit, i;
    WCHAR szRoot[4] = L"?:\\";
    WCHAR wcMissing = 0, wcSubst = 0, wc;

    cch = GetEnvironmentVariableW(L"ComSpec", szComSpec, _countof(szComSpec));
    if (!cch || cch >= _countof(szComSpec))
    {
        skip("no ComSpec\n");
        return;
    }
    for (wc = L'Z'; wc >= L'D'; wc--)
    {
        szRoot[0] = wc;
        if (GetDriveTypeW(szRoot) == DRIVE_NO_ROOT_DIR)
        {
            if (!wcMissing)
            {
                wcMissing = wc;
            }
            else
            {
                wcSubst = wc;
                break;
            }
        }
    }
    cch = GetTempPathW(_countof(szBase), szBase);
    if (!cch || cch >= _countof(szBase) - 40)
    {
        skip("no temp directory\n");
        return;
    }
    StringCchPrintfW(szBase + cch, _countof(szBase) - cch, L"movemsg%lu", GetCurrentProcessId());
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    pErr = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    if (!pOut || !pErr || !CreateDirectoryW(szBase, NULL))
    {
        skip("cannot prepare the test directory\n");
        return;
    }
    StringCchPrintfW(szWork, _countof(szWork), L"%s\\w", szBase);
    StringCchPrintfA(szWorkA, sizeof(szWorkA), "%S", szWork);

    StringCchPrintfW(szFile, _countof(szFile), L"%s\\no.txt", szBase);
    WriteText(szFile, "n\r\n");
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\yes.txt", szBase);
    WriteText(szFile, "y\r\n");
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\all.txt", szBase);
    WriteText(szFile, "a\r\n");

    if (wcSubst)
    {
        /* The drive leads into the directory of the test, not into the one of a case, which is made new for each case */
        StringCchPrintfW(szCmd, _countof(szCmd), L"subst %c: \"%s\"", wcSubst, szBase);
        RunCmd(szComSpec, szBase, szCmd);
        szRoot[0] = wcSubst;
        if (GetDriveTypeW(szRoot) == DRIVE_NO_ROOT_DIR)
            wcSubst = 0;
    }

    for (i = 0; i < _countof(s_Cases); i++)
    {
        PCSTR pDrive = strchr(s_Cases[i].pszCommand, '%');
        PCSTR pSubst = strchr(s_Cases[i].pszCommand, '$');

        if (pSubst)
        {
            if (!wcSubst)
            {
                skip("no drive for subst\n");
                continue;
            }
            StringCchPrintfA(szCommandA, sizeof(szCommandA), "%.*s%c%s", (int)(pSubst - s_Cases[i].pszCommand),
                             s_Cases[i].pszCommand, (char)wcSubst, pSubst + 1);
        }
        else if (pDrive)
        {
            if (!wcMissing)
            {
                skip("every drive letter is in use\n");
                continue;
            }
            StringCchPrintfA(szCommandA, sizeof(szCommandA), "%.*s%c%s", (int)(pDrive - s_Cases[i].pszCommand),
                             s_Cases[i].pszCommand, (char)wcMissing, pDrive + 1);
        }
        else
        {
            StringCchCopyA(szCommandA, sizeof(szCommandA), s_Cases[i].pszCommand);
        }
        Prepare(szComSpec, szBase, szWork);
        StringCchPrintfW(szCommand, _countof(szCommand), L"%S", szCommandA);
        StringCchPrintfW(szCmd, _countof(szCmd), L"%s > ..\\so.bin 2> ..\\se.bin", szCommand);
        dwExit = RunCmd(szComSpec, szWork, szCmd);

        StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
        cbOut = ReadAll(szFile, pOut, 4096);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\se.bin", szBase);
        cbErr = ReadAll(szFile, pErr, 4096);
        Expand(s_Cases[i].pszWantOut, szWorkA, szWantOut, sizeof(szWantOut));

        ok(dwExit == s_Cases[i].dwExit, "%s: exit code %lu, wanted %lu\n", szCommandA, dwExit, s_Cases[i].dwExit);
        ok(cbOut == strlen(szWantOut) && memcmp(pOut, szWantOut, cbOut) == 0,
           "%s: output has %lu bytes \"%.100s\", wanted \"%.100s\"\n", szCommandA, cbOut, pOut, szWantOut);
        ok(cbErr == strlen(s_Cases[i].pszWantErr) && memcmp(pErr, s_Cases[i].pszWantErr, cbErr) == 0,
           "%s: error stream has %lu bytes \"%.80s\", wanted \"%.80s\"\n", szCommandA, cbErr, pErr, s_Cases[i].pszWantErr);
    }

    /* A volume that is mounted in a folder is the volume that it is, not the one around it: the move is decided by the
       volume that the path of the target is on. The volume of the test mounted in a folder of itself is the same volume
       (the question is asked and a "y" moves the file); a different volume (the target exists there) is refused without
       a question, which needs a second volume: it is checked by the script run by hand. */
    {
        WCHAR szMnt[MAX_PATH], szVol[MAX_PATH], szVolName[MAX_PATH], szMntPath[MAX_PATH];
        BOOL bMounted = FALSE;

        StringCchPrintfW(szMnt, _countof(szMnt), L"%s\\mnt\\", szBase);
        if (CreateDirectoryW(szMnt, NULL) &&
            GetVolumePathNameW(szBase, szVol, _countof(szVol)) &&
            GetVolumeNameForVolumeMountPointW(szVol, szVolName, _countof(szVolName)) &&
            SetVolumeMountPointW(szMnt, szVolName))
            bMounted = TRUE;
        if (!bMounted)
        {
            skip("cannot mount a volume in a folder\n");
        }
        else
        {
            /* the work directory as seen through the mount point */
            StringCchPrintfW(szMntPath, _countof(szMntPath), L"%s%s", szMnt, szWork + wcslen(szVol));
            Prepare(szComSpec, szBase, szWork);
            StringCchPrintfW(szCmd, _countof(szCmd), L"move /-y a.txt \"%s\\ex.txt\" < ..\\yes.txt > ..\\so.bin 2> ..\\se.bin", szMntPath);
            dwExit = RunCmd(szComSpec, szWork, szCmd);
            StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
            cbOut = ReadAll(szFile, pOut, 4096);
            ok(dwExit == 0, "move through a mount point of the same volume: exit code %lu\n", dwExit);
            ok(cbOut != (DWORD)-1 && strstr(pOut, "Overwrite ") != NULL && strstr(pOut, ONE) != NULL,
               "move through a mount point of the same volume: output \"%.100s\"\n", pOut);
            DeleteVolumeMountPointW(szMnt);
        }
    }

    /* The same under another cmd /c: nothing changes */
    Prepare(szComSpec, szBase, szWork);
    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c move nofile.txt n.txt > ..\\so.bin 2> ..\\se.bin", szComSpec);
    dwExit = RunCmd(szComSpec, szWork, szCmd);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\se.bin", szBase);
    cbErr = ReadAll(szFile, pErr, 4096);
    ok(dwExit == 1, "nested cmd /c: exit code %lu, wanted 1\n", dwExit);
    ok(cbErr == strlen(FILEN) && memcmp(pErr, FILEN, cbErr) == 0, "nested cmd /c: error stream has %lu bytes\n", cbErr);

    /* The usage text has no /N: since the switch is a syntax error, it is not in the text either */
    Prepare(szComSpec, szBase, szWork);
    StringCchPrintfW(szCmd, _countof(szCmd), L"move /? > ..\\so.bin 2> ..\\se.bin");
    dwExit = RunCmd(szComSpec, szWork, szCmd);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
    cbOut = ReadAll(szFile, pOut, 4096);
    /* NAME /? of a built-in ends with exit code 1, as on Windows 10 */
    ok(dwExit == 1, "move /?: exit code %lu\n", dwExit);
    ok(cbOut != (DWORD)-1 && cbOut && strstr(pOut, "/Y") != NULL && strstr(pOut, "/N") == NULL,
       "move /?: the text has %lu bytes and %s /N\n", cbOut, (cbOut != (DWORD)-1 && strstr(pOut, "/N")) ? "mentions" : "does not mention");

    /* Clean up what the test made */
    if (wcSubst)
    {
        StringCchPrintfW(szCmd, _countof(szCmd), L"subst %c: /d", wcSubst);
        RunCmd(szComSpec, szBase, szCmd);
    }
    StringCchPrintfW(szCmd, _countof(szCmd), L"attrib -r \"%s\\ro.txt\" 2>nul & rd /s /q \"%s\" 2>nul", szWork, szBase);
    RunCmd(szComSpec, NULL, szCmd);
    HeapFree(GetProcessHeap(), 0, pOut);
    HeapFree(GetProcessHeap(), 0, pErr);
}
