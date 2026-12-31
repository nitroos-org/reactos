/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for AddForm/SetForm/DeleteForm/GetForm/EnumForms: the strings of a form and who may change it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "SpoolerTest.h"

#define SCRATCH_FORM    L"Forms apitest form"
#define SCRATCH_PRINTER L"Forms apitest printer"

static const WCHAR wszMuiDll[] = L"formstest1.dll";
static const WCHAR wszDisplayName[] = L"Display name one";
static const WCHAR wszMuiDll2[] = L"another-forms-test-name.dll";
static const WCHAR wszDisplayName2[] = L"Two";

static void
FillForm(PFORM_INFO_2W pForm, PCWSTR pwszName, LONG cx, PWSTR pwszMuiDll, PWSTR pwszDisplayName)
{
    ZeroMemory(pForm, sizeof(*pForm));
    pForm->Flags = FORM_USER;
    pForm->pName = (PWSTR)pwszName;
    pForm->Size.cx = cx;
    pForm->Size.cy = 200000;
    pForm->ImageableArea.right = cx;
    pForm->ImageableArea.bottom = 200000;
    pForm->StringType = STRING_LANGPAIR;
    pForm->pMuiDll = pwszMuiDll;
    pForm->dwResourceId = 77;
    pForm->pDisplayName = pwszDisplayName;
    pForm->wLangId = 0x409;
}

static void
CheckForm(const FORM_INFO_2W* pForm, LONG cx, PCWSTR pwszMuiDll, PCWSTR pwszDisplayName, int Line)
{
    ok_(__FILE__, Line)(!lstrcmpW(pForm->pName, SCRATCH_FORM), "Name %ls\n", pForm->pName);
    ok_(__FILE__, Line)(pForm->Size.cx == cx, "Width %ld\n", pForm->Size.cx);
    ok_(__FILE__, Line)(pForm->pMuiDll && !lstrcmpW(pForm->pMuiDll, pwszMuiDll), "MUI DLL %ls\n", pForm->pMuiDll);
    ok_(__FILE__, Line)(pForm->pDisplayName && !lstrcmpW(pForm->pDisplayName, pwszDisplayName),
                        "Display name %ls\n", pForm->pDisplayName);
    ok_(__FILE__, Line)(pForm->dwResourceId == 77, "Resource %lu\n", pForm->dwResourceId);
    ok_(__FILE__, Line)(pForm->wLangId == 0x409, "Language %x\n", pForm->wLangId);
}

/* Reads the form of the test with GetForm and finds it in EnumForms */
static void
CheckStoredForm(HANDLE hPrinter, LONG cx, PCWSTR pwszMuiDll, PCWSTR pwszDisplayName, int Line)
{
    DWORD cbNeeded = 0, cFound = 0, cReturned = 0, i;
    PFORM_INFO_2W pForms;

    GetFormW(hPrinter, (PWSTR)SCRATCH_FORM, 2, NULL, 0, &cbNeeded);
    pForms = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbNeeded + 1);
    if (pForms && GetFormW(hPrinter, (PWSTR)SCRATCH_FORM, 2, (PBYTE)pForms, cbNeeded, &cbNeeded))
        CheckForm(pForms, cx, pwszMuiDll, pwszDisplayName, Line);
    else
        ok_(__FILE__, Line)(FALSE, "GetFormW failed with error %lu\n", GetLastError());
    HeapFree(GetProcessHeap(), 0, pForms);

    cbNeeded = 0;
    EnumFormsW(hPrinter, 2, NULL, 0, &cbNeeded, &cReturned);
    pForms = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbNeeded + 1);
    if (pForms && EnumFormsW(hPrinter, 2, (PBYTE)pForms, cbNeeded, &cbNeeded, &cReturned))
    {
        for (i = 0; i < cReturned; i++)
        {
            if (lstrcmpW(pForms[i].pName, SCRATCH_FORM))
                continue;
            CheckForm(&pForms[i], cx, pwszMuiDll, pwszDisplayName, Line);
            cFound++;
        }
        ok_(__FILE__, Line)(cReturned > 1, "%lu forms\n", cReturned);
    }
    else
    {
        ok_(__FILE__, Line)(FALSE, "EnumFormsW failed with error %lu\n", GetLastError());
    }
    HeapFree(GetProcessHeap(), 0, pForms);
    ok_(__FILE__, Line)(cFound == 1, "The form is listed %lu times\n", cFound);
}

/* A user without administrator rights reads the forms and changes none */
static void
TestStandardUser(void)
{
    BOOL bResult;
    FORM_INFO_2W Form;
    HANDLE hPrinter;

    ok(!IsAdministrator(), "The part runs as an administrator\n");
    if (!OpenPrinterW((PWSTR)SCRATCH_PRINTER, &hPrinter, NULL))
    {
        ok(FALSE, "OpenPrinterW failed with error %lu\n", GetLastError());
        return;
    }

    CheckStoredForm(hPrinter, 100000, wszMuiDll, wszDisplayName, __LINE__);

    FillForm(&Form, SCRATCH_FORM L" 2", 150000, NULL, NULL);
    SetLastError(0xDEADBEEF);
    bResult = AddFormW(hPrinter, 2, (PBYTE)&Form);
    ok(!bResult, "AddFormW succeeded\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "AddFormW: error %lu\n", GetLastError());

    Form.pName = (PWSTR)SCRATCH_FORM;
    SetLastError(0xDEADBEEF);
    bResult = SetFormW(hPrinter, (PWSTR)SCRATCH_FORM, 1, (PBYTE)&Form);
    ok(!bResult, "SetFormW succeeded\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "SetFormW: error %lu\n", GetLastError());

    SetLastError(0xDEADBEEF);
    bResult = DeleteFormW(hPrinter, (PWSTR)SCRATCH_FORM);
    ok(!bResult, "DeleteFormW succeeded\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "DeleteFormW: error %lu\n", GetLastError());

    CheckStoredForm(hPrinter, 100000, wszMuiDll, wszDisplayName, __LINE__);
    ClosePrinter(hPrinter);
}

static void
TestForm(HANDLE hPrinter)
{
    BOOL bResult;
    BYTE Buffer[1024];
    DWORD cbNeeded;
    FORM_INFO_2W Form;
    WCHAR wszFirst[64], wszSecond[64];

    /* One that an ended run left behind */
    DeleteFormW(hPrinter, (PWSTR)SCRATCH_FORM);

    StringCchCopyW(wszFirst, _countof(wszFirst), wszMuiDll);
    StringCchCopyW(wszSecond, _countof(wszSecond), wszDisplayName);
    FillForm(&Form, SCRATCH_FORM, 100000, wszFirst, wszSecond);
    SetLastError(0xDEADBEEF);
    bResult = AddFormW(hPrinter, 2, (PBYTE)&Form);
    ok(bResult, "AddFormW failed with error %lu\n", GetLastError());
    if (!bResult)
        return;
    CheckStoredForm(hPrinter, 100000, wszMuiDll, wszDisplayName, __LINE__);

    SetLastError(0xDEADBEEF);
    bResult = AddFormW(hPrinter, 2, (PBYTE)&Form);
    ok(!bResult, "The form was added twice\n");
    ok(GetLastError() == ERROR_FILE_EXISTS, "AddFormW of an existing form: error %lu\n", GetLastError());

    RunAsStandardUser("Forms", "standard", "-");

    /* Other strings replace the first ones */
    StringCchCopyW(wszFirst, _countof(wszFirst), wszMuiDll2);
    StringCchCopyW(wszSecond, _countof(wszSecond), wszDisplayName2);
    Form.Size.cx = 120000;
    SetLastError(0xDEADBEEF);
    bResult = SetFormW(hPrinter, (PWSTR)SCRATCH_FORM, 2, (PBYTE)&Form);
    ok(bResult, "SetFormW failed with error %lu\n", GetLastError());
    CheckStoredForm(hPrinter, 120000, wszMuiDll2, wszDisplayName2, __LINE__);

    /* Level 1 has no strings and leaves them */
    Form.Size.cx = 130000;
    SetLastError(0xDEADBEEF);
    bResult = SetFormW(hPrinter, (PWSTR)SCRATCH_FORM, 1, (PBYTE)&Form);
    ok(bResult, "SetFormW failed with error %lu\n", GetLastError());
    CheckStoredForm(hPrinter, 130000, wszMuiDll2, wszDisplayName2, __LINE__);

    SetLastError(0xDEADBEEF);
    bResult = DeleteFormW(hPrinter, (PWSTR)SCRATCH_FORM);
    ok(bResult, "DeleteFormW failed with error %lu\n", GetLastError());

    SetLastError(0xDEADBEEF);
    bResult = GetFormW(hPrinter, (PWSTR)SCRATCH_FORM, 1, Buffer, sizeof(Buffer), &cbNeeded);
    ok(!bResult, "The deleted form was read\n");

    SetLastError(0xDEADBEEF);
    bResult = DeleteFormW(hPrinter, (PWSTR)SCRATCH_FORM);
    ok(!bResult, "The form was deleted twice\n");
}

START_TEST(Forms)
{
    HANDLE hPrinter;
    PCSTR pszArgument;

    if (GetTestPart(&pszArgument))
    {
        TestStandardUser();
        return;
    }

    if (!IsAdministrator())
    {
        skip("The test needs administrator rights\n");
        return;
    }

    hPrinter = AddScratchPrinter(SCRATCH_PRINTER, L"FILE:");
    if (!hPrinter)
        return;

    TestForm(hPrinter);
    DeleteScratchPrinter(hPrinter);
}
