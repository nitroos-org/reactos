/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     DLL custom action of the CustomActionDir test: reports its current directory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <sddl.h>
#include <msi.h>
#include <msiquery.h>
#include <stdio.h>

/*
 * Deferred custom action of the NoImpersonateAction test: writes the SID of the user of its process token to the file
 * named by CustomActionData ("S-1-5-18" when the action runs as LocalSystem).
 */
UINT WINAPI ReportIdentity(MSIHANDLE hInstall)
{
    WCHAR szFile[MAX_PATH], szSid[128];
    DWORD cch = ARRAYSIZE(szFile), cb, cbWritten;
    BYTE buf[256];
    HANDLE hToken, hFile;
    LPWSTR pszSid = NULL;

    szFile[0] = UNICODE_NULL;
    MsiGetPropertyW(hInstall, L"CustomActionData", szFile, &cch);
    szSid[0] = UNICODE_NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
    {
        if (GetTokenInformation(hToken, TokenUser, buf, sizeof(buf), &cb) &&
            ConvertSidToStringSidW(((PTOKEN_USER)buf)->User.Sid, &pszSid))
        {
            lstrcpynW(szSid, pszSid, ARRAYSIZE(szSid));
            LocalFree(pszSid);
        }
        CloseHandle(hToken);
    }
    hFile = CreateFileW(szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return ERROR_INSTALL_FAILURE;
    WriteFile(hFile, szSid, lstrlenW(szSid) * sizeof(WCHAR), &cbWritten, NULL);
    CloseHandle(hFile);
    return ERROR_SUCCESS;
}

UINT WINAPI CheckDir(MSIHANDLE hInstall)
{
    WCHAR szDir[MAX_PATH], szCmd[] = L"/c exit 7", szResult[32];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD dwExit = 0;

    GetCurrentDirectoryW(ARRAYSIZE(szDir), szDir);
    MsiSetPropertyW(hInstall, L"CA_CWD", szDir);

    /* The application name has no path: it is looked for in the current directory only */
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (CreateProcessW(L"cmd.exe", szCmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        WaitForSingleObject(pi.hProcess, 30000);
        GetExitCodeProcess(pi.hProcess, &dwExit);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        swprintf(szResult, ARRAYSIZE(szResult), L"%lu", dwExit);
    }
    else
    {
        swprintf(szResult, ARRAYSIZE(szResult), L"error %lu", GetLastError());
    }
    MsiSetPropertyW(hInstall, L"CA_CMD", szResult);
    return ERROR_SUCCESS;
}

/*
 * Deferred custom action of the RemoteRefusal test. Its own call to the installation (MsiGetProperty on its package
 * handle goes through the installation's RPC interface) must work: it reads CustomActionData, the path stem of two
 * files. It writes "<installer process id> <result>" to <stem>.ready and waits for <stem>.done, so that the test
 * can call the interface from another process meanwhile. The installer process id is what its custom action server
 * got on its command line ("-Embedding <pid>").
 */
UINT WINAPI WaitForRefusal(MSIHANDLE hInstall)
{
    WCHAR szStem[MAX_PATH], szReady[MAX_PATH + 8], szDone[MAX_PATH + 8], szText[64];
    DWORD cch = ARRAYSIZE(szStem), cbWritten, i;
    PCWSTR pszCmd;
    HANDLE hFile;
    UINT r;

    szStem[0] = UNICODE_NULL;
    r = MsiGetPropertyW(hInstall, L"CustomActionData", szStem, &cch);
    if (r != ERROR_SUCCESS || !szStem[0])
        return ERROR_INSTALL_FAILURE;

    pszCmd = wcsstr(GetCommandLineW(), L"-Embedding ");
    swprintf(szText, ARRAYSIZE(szText), L"%lu %u", pszCmd ? wcstoul(pszCmd + 11, NULL, 10) : 0, r);
    swprintf(szReady, ARRAYSIZE(szReady), L"%s.ready", szStem);
    swprintf(szDone, ARRAYSIZE(szDone), L"%s.done", szStem);
    hFile = CreateFileW(szReady, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return ERROR_INSTALL_FAILURE;
    WriteFile(hFile, szText, lstrlenW(szText) * sizeof(WCHAR), &cbWritten, NULL);
    CloseHandle(hFile);

    for (i = 0; i < 600 && GetFileAttributesW(szDone) == INVALID_FILE_ATTRIBUTES; i++)
        Sleep(100);
    return ERROR_SUCCESS;
}

/*
 * Immediate custom action of the LastErrorRecord test: a duplicate key in MsiViewModify, then MsiGetLastErrorRecord
 * twice. The results are reported through properties of the package: CA_MODIFY (the result of MsiViewModify),
 * CA_REC1 ("1" when the first call returned a record), CA_CODE (field 1 of that record), CA_FIELDS (its field
 * count) and CA_REC2 ("1" when a second call returned a record again).
 */
UINT WINAPI LastError(MSIHANDLE hInstall)
{
    MSIHANDLE hDatabase, hView = 0, hRecord, hError;
    WCHAR szText[32];
    UINT r;

    {   /* a call of this process's own (a missing file is opened locally): the record is this process's */
        MSIHANDLE hBad = 0, hErr;
        MsiOpenDatabaseW(L"C:\\nonexistent-dir\\none.msi", (LPCWSTR)MSIDBOPEN_READONLY, &hBad);
        hErr = MsiGetLastErrorRecord();
        MsiSetPropertyW(hInstall, L"CA_LOCAL1", hErr ? L"1" : L"0");
        if (hErr)
        {
            swprintf(szText, ARRAYSIZE(szText), L"%u", MsiRecordGetInteger(hErr, 1));
            MsiSetPropertyW(hInstall, L"CA_LOCALCODE", szText);
            MsiCloseHandle(hErr);
        }
        hErr = MsiGetLastErrorRecord();
        MsiSetPropertyW(hInstall, L"CA_LOCAL2", hErr ? L"1" : L"0");
        if (hErr) MsiCloseHandle(hErr);
        if (hBad) MsiCloseHandle(hBad);
    }

    hDatabase = MsiGetActiveDatabase(hInstall);
    if (!hDatabase)
        return ERROR_INSTALL_FAILURE;

    r = MsiDatabaseOpenViewW(hDatabase, L"SELECT `Property`, `Value` FROM `Property`", &hView);
    if (r == ERROR_SUCCESS)
        r = MsiViewExecute(hView, 0);
    if (r != ERROR_SUCCESS)
    {
        MsiCloseHandle(hView);
        MsiCloseHandle(hDatabase);
        return ERROR_INSTALL_FAILURE;
    }

    hRecord = MsiCreateRecord(2);
    MsiRecordSetStringW(hRecord, 1, L"ProductCode");
    MsiRecordSetStringW(hRecord, 2, L"duplicate");
    r = MsiViewModify(hView, MSIMODIFY_INSERT, hRecord);
    swprintf(szText, ARRAYSIZE(szText), L"%u", r);
    MsiSetPropertyW(hInstall, L"CA_MODIFY", szText);
    MsiCloseHandle(hRecord);

    hError = MsiGetLastErrorRecord();
    MsiSetPropertyW(hInstall, L"CA_REC1", hError ? L"1" : L"0");
    if (hError)
    {
        swprintf(szText, ARRAYSIZE(szText), L"%u", MsiRecordGetInteger(hError, 1));
        MsiSetPropertyW(hInstall, L"CA_CODE", szText);
        swprintf(szText, ARRAYSIZE(szText), L"%u", MsiRecordGetFieldCount(hError));
        MsiSetPropertyW(hInstall, L"CA_FIELDS", szText);
        MsiCloseHandle(hError);
    }
    hError = MsiGetLastErrorRecord();
    MsiSetPropertyW(hInstall, L"CA_REC2", hError ? L"1" : L"0");
    if (hError)
        MsiCloseHandle(hError);

    MsiCloseHandle(hView);
    MsiCloseHandle(hDatabase);
    return ERROR_SUCCESS;
}

/* Immediate custom action of the LastErrorRecord test: only successful database calls (through the installer process) */
UINT WINAPI LastErrorOk(MSIHANDLE hInstall)
{
    MSIHANDLE hDatabase, hView = 0;
    UINT r;

    hDatabase = MsiGetActiveDatabase(hInstall);
    if (!hDatabase)
        return ERROR_INSTALL_FAILURE;
    r = MsiDatabaseOpenViewW(hDatabase, L"SELECT `Property`, `Value` FROM `Property`", &hView);
    if (r == ERROR_SUCCESS)
        r = MsiViewExecute(hView, 0);
    MsiCloseHandle(hView);
    MsiCloseHandle(hDatabase);
    return r == ERROR_SUCCESS ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
}

/*
 * Immediate custom action of the LastErrorRecord test, the row measured on Windows: a first INSERT_TEMPORARY of a new
 * key, then the same key again (1627), MsiGetLastErrorRecord twice. Results in properties CA_D1, CA_DREC0, CA_D2,
 * CA_DREC1, CA_DFC, CA_DF1, CA_DNULL, CA_DREC2.
 */
UINT WINAPI LastErrorDup(MSIHANDLE hInstall)
{
    MSIHANDLE hDatabase, hView = 0, hRecord, hError;
    WCHAR szText[32];
    UINT r;

    hDatabase = MsiGetActiveDatabase(hInstall);
    if (!hDatabase)
        return ERROR_INSTALL_FAILURE;
    r = MsiDatabaseOpenViewW(hDatabase, L"SELECT `Property`, `Value` FROM `Property`", &hView);
    if (r == ERROR_SUCCESS)
        r = MsiViewExecute(hView, 0);
    if (r != ERROR_SUCCESS)
    {
        MsiCloseHandle(hView);
        MsiCloseHandle(hDatabase);
        return ERROR_INSTALL_FAILURE;
    }

    hRecord = MsiCreateRecord(2);
    MsiRecordSetStringW(hRecord, 1, L"DupKey");
    MsiRecordSetStringW(hRecord, 2, L"value");
    r = MsiViewModify(hView, MSIMODIFY_INSERT_TEMPORARY, hRecord);
    swprintf(szText, ARRAYSIZE(szText), L"%u", r);
    MsiSetPropertyW(hInstall, L"CA_D1", szText);
    hError = MsiGetLastErrorRecord();
    MsiSetPropertyW(hInstall, L"CA_DREC0", hError ? L"1" : L"0");
    if (hError) MsiCloseHandle(hError);

    r = MsiViewModify(hView, MSIMODIFY_INSERT_TEMPORARY, hRecord);
    swprintf(szText, ARRAYSIZE(szText), L"%u", r);
    MsiSetPropertyW(hInstall, L"CA_D2", szText);
    hError = MsiGetLastErrorRecord();
    MsiSetPropertyW(hInstall, L"CA_DREC1", hError ? L"1" : L"0");
    if (hError)
    {
        swprintf(szText, ARRAYSIZE(szText), L"%u", MsiRecordGetFieldCount(hError));
        MsiSetPropertyW(hInstall, L"CA_DFC", szText);
        swprintf(szText, ARRAYSIZE(szText), L"%d", MsiRecordGetInteger(hError, 1));
        MsiSetPropertyW(hInstall, L"CA_DF1", szText);
        MsiSetPropertyW(hInstall, L"CA_DNULL",
                        MsiRecordIsNull(hError, 2) && MsiRecordIsNull(hError, 3) && MsiRecordIsNull(hError, 4) ? L"1" : L"0");
        MsiCloseHandle(hError);
    }
    hError = MsiGetLastErrorRecord();
    MsiSetPropertyW(hInstall, L"CA_DREC2", hError ? L"1" : L"0");
    if (hError) MsiCloseHandle(hError);

    MsiCloseHandle(hRecord);
    MsiCloseHandle(hView);
    MsiCloseHandle(hDatabase);
    return ERROR_SUCCESS;
}

/*
 * Actions of the CustomActionServer test. Mark appends the text of the property MARK (immediate action) or the part
 * of CustomActionData after the bar (deferred action; the part before it is the file) to the file of the property
 * MARKFILE. The others end the process that runs them, or leave it as it is.
 */
UINT WINAPI Mark(MSIHANDLE hInstall)
{
    WCHAR szFile[MAX_PATH], szMark[64], szData[MAX_PATH + 64];
    DWORD cch = ARRAYSIZE(szData), cb;
    WCHAR *pBar;
    char szLine[80];
    HANDLE hFile;

    szData[0] = UNICODE_NULL;
    MsiGetPropertyW(hInstall, L"CustomActionData", szData, &cch);
    pBar = wcschr(szData, L'|');
    if (pBar)
    {
        *pBar = UNICODE_NULL;
        lstrcpynW(szFile, szData, ARRAYSIZE(szFile));
        lstrcpynW(szMark, pBar + 1, ARRAYSIZE(szMark));
    }
    else
    {
        szFile[0] = szMark[0] = UNICODE_NULL;
        cch = ARRAYSIZE(szFile);
        MsiGetPropertyW(hInstall, L"MARKFILE", szFile, &cch);
        cch = ARRAYSIZE(szMark);
        MsiGetPropertyW(hInstall, L"MARK", szMark, &cch);
    }
    hFile = CreateFileW(szFile, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return ERROR_INSTALL_FAILURE;
    sprintf(szLine, "%ls %lu\r\n", szMark, GetCurrentProcessId());
    WriteFile(hFile, szLine, lstrlenA(szLine), &cb, NULL);
    CloseHandle(hFile);
    return ERROR_SUCCESS;
}

UINT WINAPI EndByExitProcess(MSIHANDLE hInstall)
{
    ExitProcess(0);
    return ERROR_SUCCESS;
}

UINT WINAPI EndByTerminateProcess(MSIHANDLE hInstall)
{
    TerminateProcess(GetCurrentProcess(), 3);
    return ERROR_SUCCESS;
}

UINT WINAPI EndByDivideByZero(MSIHANDLE hInstall)
{
    volatile int zero = (int)GetCurrentProcessId() - (int)GetCurrentProcessId();

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    return (UINT)(1 / zero);
}

/* Ends the thread of the action, not the process: the server goes on, the thread has no result of the action */
UINT WINAPI EndByExitThread(MSIHANDLE hInstall)
{
    ExitThread(ERROR_INSTALL_FAILURE);
    return ERROR_SUCCESS;
}

UINT WINAPI EndByAccessViolation(MSIHANDLE hInstall)
{
    /* no crash dialog: nobody is there to close it */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    *(volatile int *)0 = 1;
    return ERROR_SUCCESS;
}

/* Runs after this DLL is unloaded: the server frees the DLL when the action returns, so the code after the Sleep is gone */
static volatile LONG g_ThreadRuns;

static DWORD WINAPI SleepThread(void *arg)
{
    InterlockedExchange(&g_ThreadRuns, 1);
    Sleep(1000);
    return 0;
}

UINT WINAPI LeaveThread(MSIHANDLE hInstall)
{
    HANDLE hThread = CreateThread(NULL, 0, SleepThread, NULL, 0, NULL);
    DWORD i;

    if (hThread)
        CloseHandle(hThread);
    /* the thread has started (a thread that has not would crash the server on its first instruction, while the
     * action is still on its way out) */
    for (i = 0; i < 100 && !g_ThreadRuns; i++)
        Sleep(50);
    return ERROR_SUCCESS;
}

UINT WINAPI Pause(MSIHANDLE hInstall)
{
    WCHAR szSeconds[16];
    DWORD cch = ARRAYSIZE(szSeconds);

    szSeconds[0] = UNICODE_NULL;
    MsiGetPropertyW(hInstall, L"PAUSE", szSeconds, &cch);
    Sleep(1000 * wcstoul(szSeconds, NULL, 10));
    return ERROR_SUCCESS;
}

/*
 * Deferred custom action of the SxsBeforeDeferred test: builds an activation context from the manifest named by
 * CustomActionData, which depends on the side-by-side assembly the same package installs. It fails the action
 * (ERROR_INSTALL_FAILURE) when that assembly cannot be found, and writes the result ("ok" or the error number) to the
 * manifest's path with ".result" appended.
 */
UINT WINAPI CheckSxsDependency(MSIHANDLE hInstall)
{
    WCHAR szManifest[MAX_PATH], szResult[MAX_PATH + 8];
    char szText[32];
    DWORD cch = ARRAYSIZE(szManifest), dwError = ERROR_SUCCESS, cbWritten;
    ACTCTXW ActCtx = { sizeof(ActCtx) };
    HANDLE hActCtx, hFile;

    szManifest[0] = UNICODE_NULL;
    MsiGetPropertyW(hInstall, L"CustomActionData", szManifest, &cch);
    ActCtx.lpSource = szManifest;
    hActCtx = CreateActCtxW(&ActCtx);
    if (hActCtx == INVALID_HANDLE_VALUE)
        dwError = GetLastError();
    else
        ReleaseActCtx(hActCtx);

    lstrcpyW(szResult, szManifest);
    lstrcatW(szResult, L".result");
    if (dwError == ERROR_SUCCESS)
        lstrcpyA(szText, "ok");
    else
        sprintf(szText, "%lu", dwError);
    hFile = CreateFileW(szResult, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        WriteFile(hFile, szText, lstrlenA(szText), &cbWritten, NULL);
        CloseHandle(hFile);
    }
    return dwError == ERROR_SUCCESS ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
}

/* Custom action of the SxsRollback tests: fails, so that the installation (or the removal) is rolled back */
UINT WINAPI FailInstall(MSIHANDLE hInstall)
{
    return ERROR_INSTALL_FAILURE;
}

/*
 * Deferred custom action of the MsiReinstall tests: another product writes a value (named Os2OtherProduct) into a key
 * of HKLM while the install runs; CustomActionData is the path of the key (the 64-bit view).
 */
UINT WINAPI AddOtherValue(MSIHANDLE hInstall)
{
    WCHAR szKey[512];
    DWORD cch = ARRAYSIZE(szKey);
    HKEY hKey;
    LONG res;

    if (MsiGetPropertyW(hInstall, L"CustomActionData", szKey, &cch) != ERROR_SUCCESS)
        return ERROR_INSTALL_FAILURE;
    res = RegCreateKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &hKey, NULL);
    if (res != ERROR_SUCCESS)
        return ERROR_INSTALL_FAILURE;
    res = RegSetValueExW(hKey, L"Os2OtherProduct", 0, REG_SZ, (const BYTE *)L"x", 2 * sizeof(WCHAR));
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
}

/*
 * Immediate custom action of the MsiReinstall tests: puts another package over the file the install was started with
 * (the property CA_PLANT is the file to copy, CA_SOURCE the file it replaces) while the install is running.
 */
UINT WINAPI ReplaceSource(MSIHANDLE hInstall)
{
    WCHAR szPlant[MAX_PATH], szSource[MAX_PATH];
    DWORD cchPlant = ARRAYSIZE(szPlant), cchSource = ARRAYSIZE(szSource);

    if (MsiGetPropertyW(hInstall, L"CA_PLANT", szPlant, &cchPlant) != ERROR_SUCCESS ||
        MsiGetPropertyW(hInstall, L"CA_SOURCE", szSource, &cchSource) != ERROR_SUCCESS)
        return ERROR_INSTALL_FAILURE;
    return CopyFileW(szPlant, szSource, FALSE) ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
}

/*
 * Immediate custom action of the TemporaryInsertTime test: ITERATIONS (property TI_ITER) times OpenView on the table of
 * property TI_TABLE, Execute, two MsiViewModify(INSERT_TEMPORARY) of new keys, close. Results in properties TI_FAIL
 * (failed calls), TI_TOTAL_US (the whole loop), TI_MOD_US (the average of one MsiViewModify) and TI_MOD_MAX_US.
 */
UINT WINAPI TimeTempInserts(MSIHANDLE hInstall)
{
    WCHAR szTable[64], szQuery[128], szText[32], szKey[32];
    DWORD cch;
    LARGE_INTEGER Freq, Start, End, t0, t1;
    LONGLONG ModTotal = 0, ModMax = 0;
    MSIHANDLE hDatabase, hView, hRecord;
    UINT Iterations, i, j, Fail = 0;

    cch = ARRAYSIZE(szText);
    if (MsiGetPropertyW(hInstall, L"TI_ITER", szText, &cch) != ERROR_SUCCESS || !(Iterations = _wtoi(szText)))
        Iterations = 448;
    cch = ARRAYSIZE(szTable);
    if (MsiGetPropertyW(hInstall, L"TI_TABLE", szTable, &cch) != ERROR_SUCCESS || !szTable[0])
        return ERROR_INSTALL_FAILURE;
    swprintf(szQuery, ARRAYSIZE(szQuery), L"SELECT `Key`, `Value` FROM `%s`", szTable);
    hDatabase = MsiGetActiveDatabase(hInstall);
    if (!hDatabase)
        return ERROR_INSTALL_FAILURE;
    hRecord = MsiCreateRecord(2);
    QueryPerformanceFrequency(&Freq);
    QueryPerformanceCounter(&Start);
    for (i = 0; i < Iterations; i++)
    {
        hView = 0;
        if (MsiDatabaseOpenViewW(hDatabase, szQuery, &hView) != ERROR_SUCCESS || MsiViewExecute(hView, 0) != ERROR_SUCCESS)
        {
            Fail++;
            MsiCloseHandle(hView);
            continue;
        }
        for (j = 0; j < 2; j++)
        {
            swprintf(szKey, ARRAYSIZE(szKey), L"ti%u_%u", i, j);
            MsiRecordSetStringW(hRecord, 1, szKey);
            MsiRecordSetStringW(hRecord, 2, L"value");
            QueryPerformanceCounter(&t0);
            if (MsiViewModify(hView, MSIMODIFY_INSERT_TEMPORARY, hRecord) != ERROR_SUCCESS)
                Fail++;
            QueryPerformanceCounter(&t1);
            ModTotal += t1.QuadPart - t0.QuadPart;
            if (t1.QuadPart - t0.QuadPart > ModMax)
                ModMax = t1.QuadPart - t0.QuadPart;
        }
        MsiCloseHandle(hView);
    }
    QueryPerformanceCounter(&End);
    swprintf(szText, ARRAYSIZE(szText), L"%u", Fail);
    MsiSetPropertyW(hInstall, L"TI_FAIL", szText);
    swprintf(szText, ARRAYSIZE(szText), L"%I64d", (End.QuadPart - Start.QuadPart) * 1000000 / Freq.QuadPart);
    MsiSetPropertyW(hInstall, L"TI_TOTAL_US", szText);
    swprintf(szText, ARRAYSIZE(szText), L"%I64d", ModTotal * 1000000 / Freq.QuadPart / (2 * Iterations));
    MsiSetPropertyW(hInstall, L"TI_MOD_US", szText);
    swprintf(szText, ARRAYSIZE(szText), L"%I64d", ModMax * 1000000 / Freq.QuadPart);
    MsiSetPropertyW(hInstall, L"TI_MOD_MAX_US", szText);
    MsiCloseHandle(hRecord);
    MsiCloseHandle(hDatabase);
    return ERROR_SUCCESS;
}
