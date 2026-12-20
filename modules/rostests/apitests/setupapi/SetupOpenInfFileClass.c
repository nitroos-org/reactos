/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tests for the class argument of SetupOpenInfFileW
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <stdio.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winuser.h>
#include <setupapi.h>

/* The class is named by the Class line only: no ClassGUID */
static const char ClassNameOnlyInf[] =
    "[Version]\r\n"
    "Signature=\"$Windows NT$\"\r\n"
    "Class=SomeTestClass\r\n"
    "\r\n"
    "[Section]\r\n"
    "Key=Value\r\n";

static const char ClassAndGuidInf[] =
    "[Version]\r\n"
    "Signature=\"$Windows NT$\"\r\n"
    "Class=SomeTestClass\r\n"
    "ClassGuid={12345678-1234-1234-1234-123456789ABC}\r\n"
    "\r\n"
    "[Section]\r\n"
    "Key=Value\r\n";

/* A registered class: its GUID names it, the INF has no Class line */
static const char RegisteredGuidOnlyInf[] =
    "[Version]\r\n"
    "Signature=\"$Windows NT$\"\r\n"
    "ClassGuid={4D36E968-E325-11CE-BFC1-08002BE10318}\r\n"
    "\r\n"
    "[Section]\r\n"
    "Key=Value\r\n";

static BOOL WriteInf(PCWSTR path, const char *data)
{
    DWORD written = 0;
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    if (file == INVALID_HANDLE_VALUE)
    {
        trace("CreateFile(%ls) failed: %lu\n", path, GetLastError());
        return FALSE;
    }
    WriteFile(file, data, (DWORD)strlen(data), &written, NULL);
    CloseHandle(file);
    return written == strlen(data);
}

static void CheckOpenFails(PCWSTR path, PCWSTR class, const char *what)
{
    HINF hinf;

    SetLastError(0xdeadbeef);
    hinf = SetupOpenInfFileW(path, class, INF_STYLE_WIN4, NULL);
    ok(hinf == INVALID_HANDLE_VALUE, "%s: opened\n", what);
    if (hinf != INVALID_HANDLE_VALUE)
        SetupCloseInfFile(hinf);
    else
        ok(GetLastError() == ERROR_CLASS_MISMATCH, "%s: error %lu\n", what, GetLastError());
}

static void CheckOpen(PCWSTR path, PCWSTR class, const char *what)
{
    HINF hinf;

    SetLastError(0xdeadbeef);
    hinf = SetupOpenInfFileW(path, class, INF_STYLE_WIN4, NULL);
    ok(hinf != INVALID_HANDLE_VALUE, "%s: error %lu\n", what, GetLastError());
    if (hinf != INVALID_HANDLE_VALUE)
        SetupCloseInfFile(hinf);
}

START_TEST(SetupOpenInfFileClass)
{
    WCHAR dir[MAX_PATH], pathName[MAX_PATH], pathGuid[MAX_PATH], pathReg[MAX_PATH];
    GUID registered = { 0x4D36E968, 0xE325, 0x11CE, { 0xBF, 0xC1, 0x08, 0x00, 0x2B, 0xE1, 0x03, 0x18 } };
    WCHAR registeredName[MAX_PATH];
    BOOL haveRegistered;

    GetTempPathW(_countof(dir), dir);
    wsprintfW(pathName, L"%sinfclass_name_%lu.inf", dir, GetCurrentProcessId());
    wsprintfW(pathGuid, L"%sinfclass_guid_%lu.inf", dir, GetCurrentProcessId());
    wsprintfW(pathReg, L"%sinfclass_reg_%lu.inf", dir, GetCurrentProcessId());
    if (!WriteInf(pathName, ClassNameOnlyInf) || !WriteInf(pathGuid, ClassAndGuidInf) ||
        !WriteInf(pathReg, RegisteredGuidOnlyInf))
    {
        skip("Could not write the test INF files\n");
        DeleteFileW(pathName);
        DeleteFileW(pathGuid);
        DeleteFileW(pathReg);
        return;
    }

    CheckOpen(pathName, NULL, "Class line only, no class asked");
    CheckOpen(pathName, L"SomeTestClass", "Class line only, its own class asked");
    CheckOpen(pathGuid, NULL, "Class and ClassGuid, no class asked");
    CheckOpen(pathGuid, L"SomeTestClass", "Class and ClassGuid, its own class asked");

    CheckOpenFails(pathName, L"OtherTestClass", "Class line only, another class asked");
    CheckOpenFails(pathGuid, L"OtherTestClass", "Class and ClassGuid, another class asked");

    /* The name of a registered class still comes from its ClassGUID */
    haveRegistered = SetupDiClassNameFromGuidW(&registered, registeredName, _countof(registeredName), NULL);
    if (haveRegistered)
    {
        CheckOpen(pathReg, registeredName, "Registered ClassGuid only, its class name asked");
        CheckOpenFails(pathReg, L"OtherTestClass", "Registered ClassGuid only, another class asked");
    }
    else
    {
        skip("The class of the test ClassGuid is not registered\n");
    }

    DeleteFileW(pathName);
    DeleteFileW(pathGuid);
    DeleteFileW(pathReg);
}
