/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Localized (amended) qualifiers: only a class read with WBEM_FLAG_USE_AMENDED_QUALIFIERS has them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Values of Win32_LogicalDisk.DriveType as measured on Windows 10 22H2: seven strings, flavor Translatable.
 * Without the flag the property has no Values qualifier. A ValueMap qualifier is there with or without the flag.
 */

#include <apitest.h>

#define COBJMACROS
#include <initguid.h>
#include <wbemcli.h>

/* flavors as Windows returns them: Values is Translatable and propagated to derived classes, a ValueMap is
 * propagated-origin and propagated to derived classes */
#define TEXT_FLAVOR 0x82
#define MAP_FLAVOR  0x22

static const WCHAR *ExpectedValues[] =
{
    L"Unknown", L"No Root Directory", L"Removable Disk", L"Local Disk", L"Network Drive", L"Compact Disc",
    L"RAM Disk",
};

static
BOOL
HasName(IWbemQualifierSet *Qualifiers, const WCHAR *Name)
{
    SAFEARRAY *Names = NULL;
    LONG Lower, Upper, i;
    BOOL Found = FALSE;
    HRESULT hr;

    hr = IWbemQualifierSet_GetNames(Qualifiers, 0, &Names);
    ok(hr == S_OK, "GetNames failed: 0x%08lx\n", hr);
    if (hr != S_OK || !Names)
        return FALSE;
    SafeArrayGetLBound(Names, 1, &Lower);
    SafeArrayGetUBound(Names, 1, &Upper);
    for (i = Lower; i <= Upper; i++)
    {
        BSTR Item = NULL;
        if (SUCCEEDED(SafeArrayGetElement(Names, &i, &Item)) && Item && !_wcsicmp(Item, Name))
            Found = TRUE;
        SysFreeString(Item);
    }
    SafeArrayDestroy(Names);
    return Found;
}

static
void
CheckDriveType(IWbemClassObject *Class, BOOL Amended, const char *Label)
{
    IWbemQualifierSet *Qualifiers = NULL;
    VARIANT Value;
    LONG Flavor = -1;
    HRESULT hr;
    LONG i, Lower, Upper;

    hr = IWbemClassObject_GetPropertyQualifierSet(Class, L"DriveType", &Qualifiers);
    ok(hr == S_OK, "%s: GetPropertyQualifierSet failed: 0x%08lx\n", Label, hr);
    if (hr != S_OK)
        return;

    ok(HasName(Qualifiers, L"Values") == Amended, "%s: Values in names: %d, expected %d\n",
       Label, !Amended, Amended);

    VariantInit(&Value);
    hr = IWbemQualifierSet_Get(Qualifiers, L"Values", 0, &Value, &Flavor);
    if (!Amended)
    {
        ok(hr == WBEM_E_NOT_FOUND, "%s: Get(Values) returned 0x%08lx\n", Label, hr);
    }
    else
    {
        ok(hr == S_OK, "%s: Get(Values) returned 0x%08lx\n", Label, hr);
        if (hr == S_OK)
        {
            ok(V_VT(&Value) == (VT_BSTR | VT_ARRAY), "%s: type 0x%x\n", Label, V_VT(&Value));
            ok(Flavor & WBEM_FLAVOR_AMENDED, "%s: flavor 0x%lx is not Translatable\n", Label, Flavor);
            if (V_VT(&Value) == (VT_BSTR | VT_ARRAY))
            {
                SafeArrayGetLBound(V_ARRAY(&Value), 1, &Lower);
                SafeArrayGetUBound(V_ARRAY(&Value), 1, &Upper);
                ok(Upper - Lower + 1 == ARRAYSIZE(ExpectedValues), "%s: %ld values\n", Label, Upper - Lower + 1);
                for (i = Lower; i <= Upper && i - Lower < (LONG)ARRAYSIZE(ExpectedValues); i++)
                {
                    BSTR Item = NULL;
                    hr = SafeArrayGetElement(V_ARRAY(&Value), &i, &Item);
                    ok(hr == S_OK && Item && !wcscmp(Item, ExpectedValues[i - Lower]),
                       "%s: value %ld is %ls\n", Label, i, Item ? Item : L"(null)");
                    SysFreeString(Item);
                }
            }
        }
    }
    VariantClear(&Value);

    /* the ordinary qualifiers stay either way */
    hr = IWbemQualifierSet_Get(Qualifiers, L"read", 0, NULL, NULL);
    ok(hr == S_OK, "%s: Get(read) returned 0x%08lx\n", Label, hr);
    IWbemQualifierSet_Release(Qualifiers);
}

static
void
TestAmended(IWbemServices *Services)
{
    IWbemClassObject *Class;
    IEnumWbemClassObject *Enum;
    BSTR Name, Super;
    HRESULT hr;
    ULONG Got;
    BOOL Seen = FALSE;

    Name = SysAllocString(L"Win32_LogicalDisk");

    Class = NULL;
    hr = IWbemServices_GetObject(Services, Name, 0, NULL, &Class, NULL);
    ok(hr == S_OK, "GetObject failed: 0x%08lx\n", hr);
    if (Class)
    {
        CheckDriveType(Class, FALSE, "plain");
        IWbemClassObject_Release(Class);
    }

    Class = NULL;
    hr = IWbemServices_GetObject(Services, Name, WBEM_FLAG_USE_AMENDED_QUALIFIERS, NULL, &Class, NULL);
    ok(hr == S_OK, "GetObject(amended) failed: 0x%08lx\n", hr);
    if (Class)
    {
        CheckDriveType(Class, TRUE, "amended");
        IWbemClassObject_Release(Class);
    }

    /* a plain read after an amended one is plain again */
    Class = NULL;
    hr = IWbemServices_GetObject(Services, Name, 0, NULL, &Class, NULL);
    ok(hr == S_OK, "GetObject failed: 0x%08lx\n", hr);
    if (Class)
    {
        CheckDriveType(Class, FALSE, "plain again");
        IWbemClassObject_Release(Class);
    }

    /* the enumeration of classes honours the flag too */
    Super = SysAllocString(L"CIM_LogicalDisk");
    Enum = NULL;
    hr = IWbemServices_CreateClassEnum(Services, Super, WBEM_FLAG_USE_AMENDED_QUALIFIERS | WBEM_FLAG_FORWARD_ONLY,
                                       NULL, &Enum);
    SysFreeString(Super);
    ok(hr == S_OK, "CreateClassEnum failed: 0x%08lx\n", hr);
    while (Enum)
    {
        VARIANT Cls;
        Class = NULL;
        Got = 0;
        if (IEnumWbemClassObject_Next(Enum, WBEM_INFINITE, 1, &Class, &Got) != S_OK || !Got)
            break;
        VariantInit(&Cls);
        if (IWbemClassObject_Get(Class, L"__CLASS", 0, &Cls, NULL, NULL) == S_OK &&
            V_VT(&Cls) == VT_BSTR && !_wcsicmp(V_BSTR(&Cls), L"Win32_LogicalDisk"))
        {
            Seen = TRUE;
            CheckDriveType(Class, TRUE, "enumerated amended");
        }
        VariantClear(&Cls);
        IWbemClassObject_Release(Class);
    }
    ok(Seen, "Win32_LogicalDisk not in the class enumeration\n");
    if (Enum)
        IEnumWbemClassObject_Release(Enum);

    SysFreeString(Name);
}

/* a qualifier of a class (Member NULL) or of a property: its string, or its string array, and its flavor */
static
void
CheckQualifier(IWbemClassObject *Class, const WCHAR *Member, const WCHAR *Name, LONG ExpectedFlavor,
               const WCHAR *Text, const WCHAR *const *Items, ULONG Count, BOOL Amended)
{
    IWbemQualifierSet *Qualifiers = NULL;
    VARIANT Value;
    LONG Flavor = -1;
    HRESULT hr;

    if (Member)
        hr = IWbemClassObject_GetPropertyQualifierSet(Class, Member, &Qualifiers);
    else
        hr = IWbemClassObject_GetQualifierSet(Class, &Qualifiers);
    ok(hr == S_OK, "%ls.%ls: qualifier set: 0x%08lx\n", Member ? Member : L"(class)", Name, hr);
    if (hr != S_OK)
        return;

    VariantInit(&Value);
    hr = IWbemQualifierSet_Get(Qualifiers, Name, 0, &Value, &Flavor);
    if (!Amended && ExpectedFlavor == TEXT_FLAVOR)
    {
        /* Description and Values are absent without the flag; a ValueMap is returned to a plain read as well
         * (measured on Windows 10 22H2) */
        ok(hr == WBEM_E_NOT_FOUND, "%ls.%ls plain: Get returned 0x%08lx\n", Member ? Member : L"(class)", Name, hr);
        ok(!HasName(Qualifiers, Name), "%ls.%ls plain: in the names\n", Member ? Member : L"(class)", Name);
        if (hr == S_OK) VariantClear(&Value);
    }
    else
    {
        ok(hr == S_OK, "%ls.%ls: Get returned 0x%08lx\n", Member ? Member : L"(class)", Name, hr);
        ok(HasName(Qualifiers, Name), "%ls.%ls: not in the names\n", Member ? Member : L"(class)", Name);
        if (hr == S_OK)
        {
            ok(Flavor == ExpectedFlavor, "%ls.%ls: flavor 0x%lx, expected 0x%lx\n",
               Member ? Member : L"(class)", Name, Flavor, ExpectedFlavor);
            if (Text)
            {
                ok(V_VT(&Value) == VT_BSTR && !wcscmp(V_BSTR(&Value), Text), "%ls.%ls: text %ls\n",
                   Member ? Member : L"(class)", Name, V_VT(&Value) == VT_BSTR ? V_BSTR(&Value) : L"(not a string)");
            }
            else if (V_VT(&Value) == (VT_BSTR | VT_ARRAY))
            {
                LONG Lower, Upper, i;

                SafeArrayGetLBound(V_ARRAY(&Value), 1, &Lower);
                SafeArrayGetUBound(V_ARRAY(&Value), 1, &Upper);
                ok((ULONG)(Upper - Lower + 1) == Count, "%ls.%ls: %ld items, expected %lu\n",
                   Member ? Member : L"(class)", Name, Upper - Lower + 1, Count);
                for (i = Lower; i <= Upper && (ULONG)(i - Lower) < Count; i++)
                {
                    BSTR Item = NULL;
                    hr = SafeArrayGetElement(V_ARRAY(&Value), &i, &Item);
                    ok(hr == S_OK && Item && !wcscmp(Item, Items[i - Lower]), "%ls.%ls: item %ld is %ls\n",
                       Member ? Member : L"(class)", Name, i, Item ? Item : L"(null)");
                    SysFreeString(Item);
                }
            }
            else
                ok(0, "%ls.%ls: type 0x%x\n", Member ? Member : L"(class)", Name, V_VT(&Value));
        }
    }
    VariantClear(&Value);
    IWbemQualifierSet_Release(Qualifiers);
}

/* Windows returns a descriptive text as the Description qualifier of an amended class and property; this
 * provider has none on purpose, so the qualifier is not found, amended read or not */
static
void
CheckNoDescription(IWbemClassObject *Class, const WCHAR *Member)
{
    IWbemQualifierSet *Qualifiers = NULL;
    HRESULT hr;

    if (Member)
        hr = IWbemClassObject_GetPropertyQualifierSet(Class, Member, &Qualifiers);
    else
        hr = IWbemClassObject_GetQualifierSet(Class, &Qualifiers);
    ok(hr == S_OK, "%ls: qualifier set: 0x%08lx\n", Member ? Member : L"(class)", hr);
    if (hr != S_OK)
        return;
    hr = IWbemQualifierSet_Get(Qualifiers, L"Description", 0, NULL, NULL);
    ok(hr == WBEM_E_NOT_FOUND, "%ls: Get(Description) returned 0x%08lx\n", Member ? Member : L"(class)", hr);
    ok(!HasName(Qualifiers, L"Description"), "%ls: Description in the names\n", Member ? Member : L"(class)");
    IWbemQualifierSet_Release(Qualifiers);
}

static const WCHAR *const ServiceStartMode[] = { L"Boot", L"System", L"Auto", L"Manual", L"Disabled" };
static const WCHAR *const ServiceState[] =
{
    L"Stopped", L"Start Pending", L"Stop Pending", L"Running", L"Continue Pending", L"Pause Pending", L"Paused",
    L"Unknown",
};
static const WCHAR *const ServiceStatus[] =
{
    L"OK", L"Error", L"Degraded", L"Unknown", L"Pred Fail", L"Starting", L"Stopping", L"Service", L"Stressed",
    L"NonRecover", L"No Contact", L"Lost Comm",
};
static const WCHAR *const ProcessExecutionState[] =
{
    L"Unknown", L"Other", L"Ready", L"Running", L"Blocked", L"Suspended Blocked", L"Suspended Ready",
    L"Terminated", L"Stopped", L"Growing",
};
static const WCHAR *const DiskAccess[] = { L"Unknown", L"Readable", L"Writeable", L"Read/Write Supported", L"Write Once" };
static const WCHAR *const DiskStatusInfoMap[] = { L"1", L"2", L"3", L"4", L"5" };

static
void
TestClasses(IWbemServices *Services, BOOL Amended)
{
    IWbemClassObject *Class = NULL;
    BSTR Name;
    HRESULT hr;

    Name = SysAllocString(L"Win32_LogicalDisk");
    hr = IWbemServices_GetObject(Services, Name, Amended ? WBEM_FLAG_USE_AMENDED_QUALIFIERS : 0, NULL, &Class, NULL);
    SysFreeString(Name);
    ok(hr == S_OK, "GetObject(Win32_LogicalDisk) failed: 0x%08lx\n", hr);
    if (Class)
    {
        CheckNoDescription(Class, NULL);
        CheckNoDescription(Class, L"DriveType");
        CheckNoDescription(Class, L"FileSystem");
        CheckQualifier(Class, L"Access", L"Values", TEXT_FLAVOR, NULL, DiskAccess, ARRAY_SIZE(DiskAccess), Amended);
        CheckQualifier(Class, L"StatusInfo", L"ValueMap", MAP_FLAVOR, NULL, DiskStatusInfoMap,
                       ARRAY_SIZE(DiskStatusInfoMap), Amended);
        CheckQualifier(Class, L"Status", L"ValueMap", MAP_FLAVOR, NULL, ServiceStatus, ARRAY_SIZE(ServiceStatus),
                       Amended);
        IWbemClassObject_Release(Class);
    }

    Class = NULL;
    Name = SysAllocString(L"Win32_Service");
    hr = IWbemServices_GetObject(Services, Name, Amended ? WBEM_FLAG_USE_AMENDED_QUALIFIERS : 0, NULL, &Class, NULL);
    SysFreeString(Name);
    ok(hr == S_OK, "GetObject(Win32_Service) failed: 0x%08lx\n", hr);
    if (Class)
    {
        CheckQualifier(Class, L"StartMode", L"Values", TEXT_FLAVOR, NULL, ServiceStartMode, ARRAY_SIZE(ServiceStartMode),
                       Amended);
        CheckQualifier(Class, L"StartMode", L"ValueMap", MAP_FLAVOR, NULL, ServiceStartMode,
                       ARRAY_SIZE(ServiceStartMode), Amended);
        CheckQualifier(Class, L"State", L"Values", TEXT_FLAVOR, NULL, ServiceState, ARRAY_SIZE(ServiceState), Amended);
        CheckQualifier(Class, L"State", L"ValueMap", MAP_FLAVOR, NULL, ServiceState, ARRAY_SIZE(ServiceState), Amended);
        CheckQualifier(Class, L"Status", L"ValueMap", MAP_FLAVOR, NULL, ServiceStatus, ARRAY_SIZE(ServiceStatus),
                       Amended);
        CheckNoDescription(Class, L"State");
        IWbemClassObject_Release(Class);
    }

    Class = NULL;
    Name = SysAllocString(L"Win32_Process");
    hr = IWbemServices_GetObject(Services, Name, Amended ? WBEM_FLAG_USE_AMENDED_QUALIFIERS : 0, NULL, &Class, NULL);
    SysFreeString(Name);
    ok(hr == S_OK, "GetObject(Win32_Process) failed: 0x%08lx\n", hr);
    if (Class)
    {
        CheckQualifier(Class, L"ExecutionState", L"Values", TEXT_FLAVOR, NULL, ProcessExecutionState,
                       ARRAY_SIZE(ProcessExecutionState), Amended);
        CheckQualifier(Class, L"Status", L"ValueMap", MAP_FLAVOR, NULL, ServiceStatus, ARRAY_SIZE(ServiceStatus),
                       Amended);
        CheckNoDescription(Class, L"ProcessId");
        IWbemClassObject_Release(Class);
    }
}

START_TEST(AmendedQualifiers)
{
    IWbemLocator *Locator = NULL;
    IWbemServices *Services = NULL;
    BSTR Namespace;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(hr == S_OK, "CoInitializeEx failed: 0x%08lx\n", hr);
    CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE,
                         NULL, EOAC_NONE, NULL);

    hr = CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void **)&Locator);
    if (hr != S_OK)
    {
        skip("WbemLocator not available: 0x%08lx\n", hr);
        CoUninitialize();
        return;
    }
    Namespace = SysAllocString(L"ROOT\\CIMV2");
    hr = IWbemLocator_ConnectServer(Locator, Namespace, NULL, NULL, NULL, 0, NULL, NULL, &Services);
    SysFreeString(Namespace);
    ok(hr == S_OK, "ConnectServer failed: 0x%08lx\n", hr);
    if (hr == S_OK)
    {
        TestAmended(Services);
        TestClasses(Services, FALSE);
        TestClasses(Services, TRUE);
        IWbemServices_Release(Services);
    }
    IWbemLocator_Release(Locator);
    CoUninitialize();
}
