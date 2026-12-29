/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for SetupDiSetClassInstallParamsA and SetupDiGetClassInstallParamsA
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winreg.h>
#include <setupapi.h>

static const GUID SystemClass = { 0x4d36e97d, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };

static BOOL TestRoundTrip(HDEVINFO DeviceInfoSet, PSP_DEVINFO_DATA DeviceInfoData, DWORD StateChange)
{
    SP_PROPCHANGE_PARAMS Params = { { sizeof(SP_CLASSINSTALL_HEADER), DIF_PROPERTYCHANGE } };
    SP_PROPCHANGE_PARAMS Read;
    DWORD RequiredSize = 0;
    BOOL Set, Ret;

    Params.StateChange = StateChange;
    Params.Scope = DICS_FLAG_GLOBAL;
    Set = SetupDiSetClassInstallParamsA(DeviceInfoSet, DeviceInfoData, &Params.ClassInstallHeader, sizeof(Params));
    ok(Set, "SetupDiSetClassInstallParamsA failed, 0x%lx\n", GetLastError());

    FillMemory(&Read, sizeof(Read), 0xAA);
    Read.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    Ret = SetupDiGetClassInstallParamsA(DeviceInfoSet, DeviceInfoData, &Read.ClassInstallHeader, sizeof(Read),
                                        &RequiredSize);
    ok(Ret, "SetupDiGetClassInstallParamsA failed, 0x%lx\n", GetLastError());
    ok(RequiredSize == sizeof(Read), "RequiredSize = %lu\n", RequiredSize);
    ok(Read.ClassInstallHeader.InstallFunction == DIF_PROPERTYCHANGE, "InstallFunction = 0x%x\n",
       Read.ClassInstallHeader.InstallFunction);
    ok(Read.StateChange == StateChange, "StateChange = %lu\n", Read.StateChange);
    ok(Read.Scope == DICS_FLAG_GLOBAL, "Scope = %lu\n", Read.Scope);
    ok(Read.HwProfile == 0, "HwProfile = %lu\n", Read.HwProfile);
    return Set;
}

/* The answers to bad input: nothing is stored by any of these */
static void TestSetErrors(HDEVINFO DeviceInfoSet, PSP_DEVINFO_DATA DeviceInfoData)
{
    static const struct
    {
        DWORD HeaderSize, Size, StateChange, Scope, ErrorA, ErrorW;
    } Tests[] =
    {
        { 0, 20, DICS_DISABLE, DICS_FLAG_GLOBAL, ERROR_INVALID_PARAMETER, ERROR_INVALID_USER_BUFFER },
        { 20, 20, DICS_DISABLE, DICS_FLAG_GLOBAL, ERROR_INVALID_PARAMETER, ERROR_INVALID_USER_BUFFER },
        { 8, 0, DICS_DISABLE, DICS_FLAG_GLOBAL, ERROR_INVALID_USER_BUFFER, ERROR_INVALID_USER_BUFFER },
        { 8, 7, DICS_DISABLE, DICS_FLAG_GLOBAL, ERROR_INVALID_USER_BUFFER, ERROR_INVALID_USER_BUFFER },
        { 8, 19, DICS_DISABLE, DICS_FLAG_GLOBAL, ERROR_INVALID_PARAMETER, ERROR_INVALID_PARAMETER },
        { 8, 20, 99, DICS_FLAG_GLOBAL, ERROR_INVALID_PARAMETER, ERROR_INVALID_PARAMETER },
        { 8, 20, DICS_DISABLE, 0, ERROR_INVALID_PARAMETER, ERROR_INVALID_PARAMETER },
        { 8, 20, DICS_START, DICS_FLAG_GLOBAL, ERROR_INVALID_PARAMETER, ERROR_INVALID_PARAMETER },
    };
    SP_PROPCHANGE_PARAMS Params;
    DWORD i, Ansi, Error, Expected;
    BOOL Ret;

    for (i = 0; i < ARRAYSIZE(Tests); i++)
    {
        for (Ansi = 0; Ansi < 2; Ansi++)
        {
            ZeroMemory(&Params, sizeof(Params));
            Params.ClassInstallHeader.cbSize = Tests[i].HeaderSize;
            Params.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
            Params.StateChange = Tests[i].StateChange;
            Params.Scope = Tests[i].Scope;
            SetLastError(0xdeadbeef);
            Ret = (Ansi ? SetupDiSetClassInstallParamsA : SetupDiSetClassInstallParamsW)(
                      DeviceInfoSet, DeviceInfoData, &Params.ClassInstallHeader, Tests[i].Size);
            Error = GetLastError();
            Expected = Ansi ? Tests[i].ErrorA : Tests[i].ErrorW;
            ok(!Ret && Error == Expected, "%lu %s: ret %d, error 0x%lx, expected 0x%lx\n",
               i, Ansi ? "A" : "W", Ret, Error, Expected);
        }
    }
}

static void CheckGet(BOOL Ansi, HDEVINFO DeviceInfoSet, PSP_DEVINFO_DATA DeviceInfoData,
                     DWORD Size, DWORD Expected, DWORD ExpectedSize, int Line)
{
    BYTE Buffer[64];
    PSP_CLASSINSTALL_HEADER Header = (PSP_CLASSINSTALL_HEADER)Buffer;
    DWORD RequiredSize = 0xdeadbeef, Error;
    BOOL Ret;

    ZeroMemory(Buffer, sizeof(Buffer));
    Header->cbSize = sizeof(*Header);
    SetLastError(0xdeadbeef);
    Ret = (Ansi ? SetupDiGetClassInstallParamsA : SetupDiGetClassInstallParamsW)(
              DeviceInfoSet, DeviceInfoData, Size == MAXDWORD ? NULL : Header,
              Size == MAXDWORD ? 0 : Size, &RequiredSize);
    Error = GetLastError();
    ok_(__FILE__, Line)(!Ret && Error == Expected, "ret %d, error 0x%lx, expected 0x%lx\n",
                        Ret, Error, Expected);
    ok_(__FILE__, Line)(RequiredSize == ExpectedSize, "RequiredSize = 0x%lx\n", RequiredSize);
}

static void TestGetErrors(HDEVINFO DeviceInfoSet, PSP_DEVINFO_DATA DeviceInfoData)
{
    SP_PROPCHANGE_PARAMS Params = { { sizeof(SP_CLASSINSTALL_HEADER), DIF_PROPERTYCHANGE },
                                    DICS_ENABLE, DICS_FLAG_GLOBAL, 0 };
    BOOL Ret;

    Ret = SetupDiSetClassInstallParamsW(DeviceInfoSet, DeviceInfoData, NULL, 0);
    ok(Ret, "Clearing failed, 0x%lx\n", GetLastError());
    CheckGet(TRUE, DeviceInfoSet, DeviceInfoData, 64, ERROR_NO_CLASSINSTALL_PARAMS, 0xdeadbeef, __LINE__);
    CheckGet(FALSE, DeviceInfoSet, DeviceInfoData, 64, ERROR_NO_CLASSINSTALL_PARAMS, 0xdeadbeef, __LINE__);
    CheckGet(TRUE, DeviceInfoSet, DeviceInfoData, 7, ERROR_INVALID_USER_BUFFER, 0xdeadbeef, __LINE__);
    CheckGet(FALSE, DeviceInfoSet, DeviceInfoData, 7, ERROR_NO_CLASSINSTALL_PARAMS, 0xdeadbeef, __LINE__);

    Ret = SetupDiSetClassInstallParamsW(DeviceInfoSet, DeviceInfoData, &Params.ClassInstallHeader,
                                        sizeof(Params));
    ok(Ret, "Setting failed, 0x%lx\n", GetLastError());
    CheckGet(TRUE, DeviceInfoSet, DeviceInfoData, MAXDWORD, ERROR_INSUFFICIENT_BUFFER, sizeof(Params), __LINE__);
    CheckGet(FALSE, DeviceInfoSet, DeviceInfoData, 8, ERROR_INSUFFICIENT_BUFFER, sizeof(Params), __LINE__);
    CheckGet(TRUE, DeviceInfoSet, DeviceInfoData, 19, ERROR_INSUFFICIENT_BUFFER, sizeof(Params), __LINE__);
    CheckGet(FALSE, DeviceInfoSet, DeviceInfoData, 7, ERROR_INVALID_USER_BUFFER, 0xdeadbeef, __LINE__);
}

static void TestOtherFunctions(HDEVINFO DeviceInfoSet, PSP_DEVINFO_DATA DeviceInfoData)
{
    SP_REMOVEDEVICE_PARAMS Remove = { { sizeof(SP_CLASSINSTALL_HEADER), DIF_REMOVE },
                                      DI_REMOVEDEVICE_GLOBAL, 0 };
    SP_ADDPROPERTYPAGE_DATA Pages = { { sizeof(SP_CLASSINSTALL_HEADER), DIF_ADDPROPERTYPAGE_ADVANCED } };
    SP_SELECTDEVICE_PARAMS_A SelectA = { { sizeof(SP_CLASSINSTALL_HEADER), DIF_SELECTDEVICE } };
    SP_SELECTDEVICE_PARAMS_W SelectW = { { sizeof(SP_CLASSINSTALL_HEADER), DIF_SELECTDEVICE } };
    SP_REMOVEDEVICE_PARAMS ReadRemove = { { sizeof(SP_CLASSINSTALL_HEADER) } };
    DWORD RequiredSize;
    BOOL Ret;

    Ret = SetupDiSetClassInstallParamsA(DeviceInfoSet, DeviceInfoData, &Remove.ClassInstallHeader,
                                        sizeof(Remove));
    ok(Ret, "DIF_REMOVE failed, 0x%lx\n", GetLastError());
    Ret = SetupDiGetClassInstallParamsA(DeviceInfoSet, DeviceInfoData, &ReadRemove.ClassInstallHeader,
                                        sizeof(ReadRemove), NULL);
    ok(Ret && ReadRemove.ClassInstallHeader.InstallFunction == DIF_REMOVE &&
       ReadRemove.Scope == DI_REMOVEDEVICE_GLOBAL, "ret %d, function 0x%x, scope %lu\n",
       Ret, ReadRemove.ClassInstallHeader.InstallFunction, ReadRemove.Scope);

    Ret = SetupDiSetClassInstallParamsA(DeviceInfoSet, DeviceInfoData, &Pages.ClassInstallHeader,
                                        sizeof(Pages));
    ok(Ret, "DIF_ADDPROPERTYPAGE_ADVANCED failed, 0x%lx\n", GetLastError());
    CheckGet(TRUE, DeviceInfoSet, DeviceInfoData, 64, ERROR_INSUFFICIENT_BUFFER, sizeof(Pages), __LINE__);

    lstrcpyA(SelectA.Title, "Title");
    lstrcpyA(SelectA.SubTitle, "Subtitle");
    Ret = SetupDiSetClassInstallParamsA(DeviceInfoSet, DeviceInfoData, &SelectA.ClassInstallHeader,
                                        sizeof(SelectA));
    ok(Ret, "DIF_SELECTDEVICE A failed, 0x%lx\n", GetLastError());
    RequiredSize = 0;
    Ret = SetupDiGetClassInstallParamsW(DeviceInfoSet, DeviceInfoData, &SelectW.ClassInstallHeader,
                                        sizeof(SelectW), &RequiredSize);
    ok(Ret && RequiredSize == sizeof(SelectW), "ret %d, RequiredSize %lu\n", Ret, RequiredSize);
    ok(!lstrcmpW(SelectW.Title, L"Title"), "Title = %s\n", wine_dbgstr_w(SelectW.Title));
    ok(!lstrcmpW(SelectW.SubTitle, L"Subtitle"), "SubTitle = %s\n", wine_dbgstr_w(SelectW.SubTitle));

    lstrcpyW(SelectW.Title, L"Wide");
    Ret = SetupDiSetClassInstallParamsW(DeviceInfoSet, DeviceInfoData, &SelectW.ClassInstallHeader,
                                        sizeof(SelectW));
    ok(Ret, "DIF_SELECTDEVICE W failed, 0x%lx\n", GetLastError());
    FillMemory(&SelectA, sizeof(SelectA), 0xAA);
    SelectA.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    RequiredSize = 0;
    Ret = SetupDiGetClassInstallParamsA(DeviceInfoSet, DeviceInfoData, &SelectA.ClassInstallHeader,
                                        sizeof(SelectA), &RequiredSize);
    ok(Ret && RequiredSize == sizeof(SelectA), "ret %d, RequiredSize %lu\n", Ret, RequiredSize);
    if (Ret)
    {
        ok(!strcmp(SelectA.Title, "Wide"), "Title = %s\n", SelectA.Title);
        ok(!strcmp(SelectA.SubTitle, "Subtitle"), "SubTitle = %s\n", SelectA.SubTitle);
    }
}

/*
 * With nothing stored, Get has no parameters to return, also after the caller has tried to turn
 * DI_CLASSINSTALLPARAMS on. Whether that attempt succeeds is not checked.
 */
static void CheckNothingStored(HDEVINFO DeviceInfoSet, PSP_DEVINFO_DATA DeviceInfoData)
{
    SP_DEVINSTALL_PARAMS_W InstallParams;
    BOOL Ret;

    InstallParams.cbSize = sizeof(InstallParams);
    Ret = SetupDiGetDeviceInstallParamsW(DeviceInfoSet, DeviceInfoData, &InstallParams);
    ok(Ret, "SetupDiGetDeviceInstallParamsW failed, 0x%lx\n", GetLastError());
    InstallParams.Flags |= DI_CLASSINSTALLPARAMS;
    SetupDiSetDeviceInstallParamsW(DeviceInfoSet, DeviceInfoData, &InstallParams);

    CheckGet(TRUE, DeviceInfoSet, DeviceInfoData, 64, ERROR_NO_CLASSINSTALL_PARAMS, 0xdeadbeef, __LINE__);
    CheckGet(FALSE, DeviceInfoSet, DeviceInfoData, 64, ERROR_NO_CLASSINSTALL_PARAMS, 0xdeadbeef, __LINE__);
}

/* A bad set, a bad element, and nothing stored */
static void TestBadArguments(HDEVINFO DeviceInfoSet, PSP_DEVINFO_DATA DeviceInfoData)
{
    static const HDEVINFO BadSets[] = { NULL, INVALID_HANDLE_VALUE };
    SP_PROPCHANGE_PARAMS Params = { { sizeof(SP_CLASSINSTALL_HEADER), DIF_PROPERTYCHANGE },
                                    DICS_ENABLE, DICS_FLAG_GLOBAL, 0 };
    SP_DEVINFO_DATA Bad = *DeviceInfoData, Other = { sizeof(Other) };
    HDEVINFO OtherSet;
    DWORD i;
    BOOL Ret, Ansi;

    OtherSet = SetupDiGetClassDevsW(&SystemClass, NULL, NULL, DIGCF_PRESENT);
    Ret = OtherSet != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInfo(OtherSet, 0, &Other);
    ok(Ret, "cannot make a second set, 0x%lx\n", GetLastError());
    if (!Ret)
        return;

    Bad.cbSize = 0;
    for (Ansi = FALSE; Ansi <= TRUE; Ansi++)
    {
        for (i = 0; i < ARRAYSIZE(BadSets); i++)
        {
            CheckGet(Ansi, BadSets[i], NULL, 64, ERROR_INVALID_HANDLE, 0xdeadbeef, __LINE__);
            CheckGet(Ansi, BadSets[i], NULL, 7, ERROR_INVALID_HANDLE, 0xdeadbeef, __LINE__);
            CheckGet(Ansi, BadSets[i], NULL, MAXDWORD, ERROR_INVALID_HANDLE, 0xdeadbeef, __LINE__);

            Params.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
            SetLastError(0xdeadbeef);
            Ret = (Ansi ? SetupDiSetClassInstallParamsA : SetupDiSetClassInstallParamsW)(
                      BadSets[i], NULL, &Params.ClassInstallHeader, sizeof(Params));
            ok(!Ret && GetLastError() == ERROR_INVALID_HANDLE, "%d: ret %d, error 0x%lx\n",
               Ansi, Ret, GetLastError());

            /* A clear only where the call above saw the bad set: an A function that reads the
               parameters first would fault on NULL */
            if (!Ret && GetLastError() == ERROR_INVALID_HANDLE)
            {
                SetLastError(0xdeadbeef);
                Ret = (Ansi ? SetupDiSetClassInstallParamsA : SetupDiSetClassInstallParamsW)(
                          BadSets[i], NULL, NULL, 0);
                ok(!Ret && GetLastError() == ERROR_INVALID_HANDLE, "%d: clear: ret %d, error 0x%lx\n",
                   Ansi, Ret, GetLastError());
            }

            /* The A function looks at the header first */
            Params.ClassInstallHeader.cbSize = 0;
            SetLastError(0xdeadbeef);
            Ret = (Ansi ? SetupDiSetClassInstallParamsA : SetupDiSetClassInstallParamsW)(
                      BadSets[i], NULL, &Params.ClassInstallHeader, sizeof(Params));
            ok(!Ret && GetLastError() == (Ansi ? ERROR_INVALID_PARAMETER : ERROR_INVALID_HANDLE),
               "%d: cbSize 0: ret %d, error 0x%lx\n", Ansi, Ret, GetLastError());
        }
        CheckGet(Ansi, DeviceInfoSet, &Bad, 64, ERROR_INVALID_PARAMETER, 0xdeadbeef, __LINE__);
        CheckGet(Ansi, DeviceInfoSet, &Bad, 7, ERROR_INVALID_PARAMETER, 0xdeadbeef, __LINE__);
        CheckGet(Ansi, DeviceInfoSet, &Other, 64, ERROR_INVALID_PARAMETER, 0xdeadbeef, __LINE__);
        CheckGet(Ansi, DeviceInfoSet, &Other, 7, ERROR_INVALID_PARAMETER, 0xdeadbeef, __LINE__);
    }

    /* Nothing was ever stored in the second set or its element */
    CheckNothingStored(OtherSet, &Other);
    CheckNothingStored(OtherSet, NULL);

    /* Cleared parameters stay cleared */
    Params.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    Ret = SetupDiSetClassInstallParamsW(DeviceInfoSet, DeviceInfoData, &Params.ClassInstallHeader,
                                        sizeof(Params));
    ok(Ret, "Setting failed, 0x%lx\n", GetLastError());
    Ret = SetupDiSetClassInstallParamsW(DeviceInfoSet, DeviceInfoData, NULL, 0);
    ok(Ret, "Clearing failed, 0x%lx\n", GetLastError());
    CheckNothingStored(DeviceInfoSet, DeviceInfoData);

    SetupDiDestroyDeviceInfoList(OtherSet);
}

static LONG InstallerCalls;

__declspec(dllexport)
DWORD
CALLBACK
CountingCoInstaller(DI_FUNCTION InstallFunction, HDEVINFO DeviceInfoSet, PSP_DEVINFO_DATA DeviceInfoData,
                    PCOINSTALLER_CONTEXT_DATA Context)
{
    InstallerCalls++;
    return NO_ERROR;
}

/*
 * Asking for property sheets calls no installer, with parameters stored or without. The counting
 * co-installer belongs to a class of the test's own; SetupDiCallClassInstaller takes the class from
 * the caller's element structure.
 */
static void TestPropertySheets(HDEVINFO DeviceInfoSet, PSP_DEVINFO_DATA DeviceInfoData)
{
    static const WCHAR KeyName[] = L"System\\CurrentControlSet\\Control\\CoDeviceInstallers";
    static const WCHAR ValueName[] = L"{5b0f9a41-3d0c-4a6e-9f57-1c2b7e8d4a90}";
    static const GUID TestClass = { 0x5b0f9a41, 0x3d0c, 0x4a6e, { 0x9f, 0x57, 0x1c, 0x2b, 0x7e, 0x8d, 0x4a, 0x90 } };
    static const CHAR *const Names[] = { "CountingCoInstaller", "CountingCoInstaller@16",
                                         "_CountingCoInstaller@16" };
    SP_PROPCHANGE_PARAMS Params = { { sizeof(SP_CLASSINSTALL_HEADER), DIF_PROPERTYCHANGE },
                                    DICS_DISABLE, DICS_FLAG_GLOBAL, 0 };
    SP_PROPCHANGE_PARAMS Read = { { sizeof(SP_CLASSINSTALL_HEADER) } };
    SP_DEVINFO_DATA Element = *DeviceInfoData;
    HPROPSHEETPAGE Pages[32];
    PROPSHEETHEADERW Header;
    WCHAR Value[MAX_PATH + 40];
    DWORD Length, Required, i, Stored;
    HKEY Key;
    LONG Error;
    BOOL Ret;

    for (i = 0; i < ARRAYSIZE(Names); i++)
    {
        if (GetProcAddress(GetModuleHandleW(NULL), Names[i]))
            break;
    }
    ok(i < ARRAYSIZE(Names), "the co-installer is not exported\n");
    if (i == ARRAYSIZE(Names))
        return;

    Length = GetModuleFileNameW(NULL, Value, MAX_PATH);
    Length += wsprintfW(Value + Length, L",%S", Names[i]) + 1;
    Value[Length++] = 0;

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL);
    if (Error != ERROR_SUCCESS)
    {
        skip("cannot open the co-installer key, error %ld\n", Error);
        return;
    }
    Error = RegSetValueExW(Key, ValueName, 0, REG_MULTI_SZ, (const BYTE *)Value, Length * sizeof(WCHAR));
    if (Error != ERROR_SUCCESS)
    {
        skip("cannot register the co-installer, error %ld\n", Error);
        RegCloseKey(Key);
        return;
    }

    Element.ClassGuid = TestClass;
    InstallerCalls = 0;
    SetupDiCallClassInstaller(DIF_ADDPROPERTYPAGE_ADVANCED, DeviceInfoSet, &Element);
    if (InstallerCalls != 1)
    {
        skip("the co-installer is not reached, %ld calls\n", InstallerCalls);
        goto done;
    }

    for (Stored = 0; Stored < 2; Stored++)
    {
        Ret = SetupDiSetClassInstallParamsW(DeviceInfoSet, &Element,
                                            Stored ? &Params.ClassInstallHeader : NULL,
                                            Stored ? sizeof(Params) : 0);
        ok(Ret, "%lu: Setting failed, 0x%lx\n", Stored, GetLastError());

        ZeroMemory(&Header, sizeof(Header));
        Header.dwSize = sizeof(Header);
        Header.phpage = Pages;
        Required = 0;
        InstallerCalls = 0;
        Ret = SetupDiGetClassDevPropertySheetsW(DeviceInfoSet, &Element, &Header, ARRAYSIZE(Pages),
                                                &Required, DIGCDP_FLAG_ADVANCED);
        ok(Ret, "%lu: SetupDiGetClassDevPropertySheetsW failed, 0x%lx\n", Stored, GetLastError());
        ok(InstallerCalls == 0, "%lu: the installer was called %ld times\n", Stored, InstallerCalls);
        for (i = 0; i < Header.nPages; i++)
            DestroyPropertySheetPage(Pages[i]);
    }

    Ret = SetupDiGetClassInstallParamsW(DeviceInfoSet, &Element, &Read.ClassInstallHeader, sizeof(Read), NULL);
    ok(Ret && !memcmp(&Read, &Params, sizeof(Read)), "the stored parameters changed, ret %d\n", Ret);

done:
    RegDeleteValueW(Key, ValueName);
    RegCloseKey(Key);
}

START_TEST(SetupDiClassInstallParams)
{
    SP_DEVINFO_DATA DeviceInfoData = { sizeof(DeviceInfoData) };
    SP_DEVINSTALL_PARAMS_W InstallParams;
    HDEVINFO DeviceInfoSet;
    BOOL Ret;

    /* A set of the test's own with a present device; no device is created or changed */
    DeviceInfoSet = SetupDiGetClassDevsW(&SystemClass, NULL, NULL, DIGCF_PRESENT);
    ok(DeviceInfoSet != INVALID_HANDLE_VALUE, "SetupDiGetClassDevsW failed, 0x%lx\n", GetLastError());
    if (DeviceInfoSet == INVALID_HANDLE_VALUE)
        return;

    InstallParams.cbSize = sizeof(InstallParams);
    Ret = SetupDiGetDeviceInstallParamsW(DeviceInfoSet, NULL, &InstallParams);
    ok(Ret && !(InstallParams.Flags & DI_CLASSINSTALLPARAMS), "ret %d, Flags 0x%lx\n", Ret, InstallParams.Flags);

    Ret = SetupDiEnumDeviceInfo(DeviceInfoSet, 0, &DeviceInfoData);
    ok(Ret, "SetupDiEnumDeviceInfo failed, 0x%lx\n", GetLastError());
    if (Ret)
    {
        TestRoundTrip(DeviceInfoSet, &DeviceInfoData, DICS_DISABLE);
        if (TestRoundTrip(DeviceInfoSet, &DeviceInfoData, DICS_ENABLE))
        {
            Ret = SetupDiSetClassInstallParamsA(DeviceInfoSet, &DeviceInfoData, NULL, 0);
            ok(Ret, "Clearing failed, 0x%lx\n", GetLastError());
        }

        TestSetErrors(DeviceInfoSet, &DeviceInfoData);
        TestGetErrors(DeviceInfoSet, &DeviceInfoData);
        TestOtherFunctions(DeviceInfoSet, &DeviceInfoData);
        TestBadArguments(DeviceInfoSet, &DeviceInfoData);
        TestPropertySheets(DeviceInfoSet, &DeviceInfoData);
    }

    /* The same parameters belong to the set as a whole when no device is named */
    TestRoundTrip(DeviceInfoSet, NULL, DICS_DISABLE);
    TestGetErrors(DeviceInfoSet, NULL);
    TestOtherFunctions(DeviceInfoSet, NULL);

    SetupDiDestroyDeviceInfoList(DeviceInfoSet);
}
