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

START_TEST(SetupDiClassInstallParams)
{
    SP_DEVINFO_DATA DeviceInfoData = { sizeof(DeviceInfoData) };
    SP_DEVINSTALL_PARAMS_W InstallParams;
    HDEVINFO DeviceInfoSet;
    BOOL Ret;

    /* A set of the test's own with a present device; nothing is created and no installer is called */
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
    }

    /* The same parameters belong to the set as a whole when no device is named */
    TestRoundTrip(DeviceInfoSet, NULL, DICS_DISABLE);
    TestGetErrors(DeviceInfoSet, NULL);
    TestOtherFunctions(DeviceInfoSet, NULL);

    SetupDiDestroyDeviceInfoList(DeviceInfoSet);
}
