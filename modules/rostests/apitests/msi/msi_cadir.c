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
 * Immediate custom action of the LastErrorRecord test, the measured Windows row R-116: a first INSERT_TEMPORARY of a new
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
