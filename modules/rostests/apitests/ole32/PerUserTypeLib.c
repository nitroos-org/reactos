/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Which registration of a type library and of a file extension is looked up
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The same names are registered for the current user and for the machine, each naming something else, and removed at
 * the end. The test needs to write HKLM, and makes a user account for a while.
 *
 * Measured on Windows 10: QueryPathOfRegTypeLib, LoadRegTypeLib and the type library marshaler read the user's
 * registration in a process that is not elevated, also while its thread impersonates its own user; the elevated half
 * of a split token gets the machine's path. The marshaler there still takes what the user's Interface key says when
 * the machine has the interface too, and answers REGDB_E_IIDNOTREG for an interface that only the user or nobody
 * has. GetClassFile reads the user's extension in both. On another user's thread it reads the machine's in the
 * elevated half and the user's in a process whose token was not split; QueryPathOfRegTypeLib reads the machine's in
 * both. An anonymous thread gets E_FAIL from a split token; from one that was not split it gets E_ACCESSDENIED, and
 * REGDB_E_IIDNOTREG for a stub.
 *
 * The marshaler's factory asks for the Interface key's ProxyStubClsid32 as well as its TypeLib.
 *
 * The marshaler's Interface key: on another user's thread as in the elevated half, and with HKEY_CURRENT_USER
 * overridden as without. What is not measured is asked on ReactOS only or not at all.
 */

#define COBJMACROS
#include <apitest.h>
#include <stdio.h>
#include <objbase.h>
#include <oleauto.h>
#include <rpcproxy.h>
#include <shlwapi.h>
#include <sddl.h>
#include <lm.h>

/* not declared by our winreg.h */
LONG WINAPI RegOverridePredefKey(HKEY Key, HKEY NewKey);

#define LIB_BOTH_STRING L"{7D41C0A0-52B1-4E77-9F3A-1C2B3D4E5F01}"
#define LIB_ITF_STRING  L"{7D41C0A0-52B1-4E77-9F3A-1C2B3D4E5F02}"
#define LIB_NONE_STRING L"{7D41C0A0-52B1-4E77-9F3A-1C2B3D4E5F03}"
#define ITF_STRING      L"{7D41C0A0-52B1-4E77-9F3A-1C2B3D4E5F04}"
#define CLSID_USER_STRING L"{7D41C0A0-52B1-4E77-9F3A-1C2B3D4E5F05}"
#define CLSID_MACH_STRING L"{7D41C0A0-52B1-4E77-9F3A-1C2B3D4E5F06}"
#define ITF_USER_STRING L"{7D41C0A0-52B1-4E77-9F3A-1C2B3D4E5F07}"
#define ITF_VIEW_STRING L"{7D41C0A0-52B1-4E77-9F3A-1C2B3D4E5F09}"
#define ITF_MACH_STRING L"{7D41C0A0-52B1-4E77-9F3A-1C2B3D4E5F0A}"
#define ITF_MGOOD_STRING L"{7D41C0A0-52B1-4E77-9F3A-1C2B3D4E5F0B}"
/* The registry view a program of this kind does not read by itself */
#define OTHER_VIEW (sizeof(void *) == 8 ? KEY_WOW64_32KEY : KEY_WOW64_64KEY)
#define PSOA_STRING L"{00020424-0000-0000-C000-000000000046}"
#define EXTENSION L".rosapitestpul"
#define PROGID_USER L"ReactOSApiTest.PerUserTypeLib.User"
#define PROGID_MACH L"ReactOSApiTest.PerUserTypeLib.Machine"
#define CLASSES L"Software\\Classes\\"

#ifdef _WIN64
#define TLBARCH L"win64"
#define SYSK SYS_WIN64
#else
#define TLBARCH L"win32"
#define SYSK SYS_WIN32
#endif

static const GUID LIB_Both = { 0x7d41c0a0, 0x52b1, 0x4e77, { 0x9f, 0x3a, 0x1c, 0x2b, 0x3d, 0x4e, 0x5f, 0x01 } };
static const GUID LIB_Itf  = { 0x7d41c0a0, 0x52b1, 0x4e77, { 0x9f, 0x3a, 0x1c, 0x2b, 0x3d, 0x4e, 0x5f, 0x02 } };
static const GUID IID_Itf  = { 0x7d41c0a0, 0x52b1, 0x4e77, { 0x9f, 0x3a, 0x1c, 0x2b, 0x3d, 0x4e, 0x5f, 0x04 } };
static const GUID CLSID_User = { 0x7d41c0a0, 0x52b1, 0x4e77, { 0x9f, 0x3a, 0x1c, 0x2b, 0x3d, 0x4e, 0x5f, 0x05 } };
static const GUID CLSID_Mach = { 0x7d41c0a0, 0x52b1, 0x4e77, { 0x9f, 0x3a, 0x1c, 0x2b, 0x3d, 0x4e, 0x5f, 0x06 } };
static const GUID IID_ItfUser = { 0x7d41c0a0, 0x52b1, 0x4e77, { 0x9f, 0x3a, 0x1c, 0x2b, 0x3d, 0x4e, 0x5f, 0x07 } };
static const GUID IID_ItfNobody = { 0x7d41c0a0, 0x52b1, 0x4e77, { 0x9f, 0x3a, 0x1c, 0x2b, 0x3d, 0x4e, 0x5f, 0x08 } };
static const GUID IID_ItfView = { 0x7d41c0a0, 0x52b1, 0x4e77, { 0x9f, 0x3a, 0x1c, 0x2b, 0x3d, 0x4e, 0x5f, 0x09 } };
static const GUID IID_ItfMach = { 0x7d41c0a0, 0x52b1, 0x4e77, { 0x9f, 0x3a, 0x1c, 0x2b, 0x3d, 0x4e, 0x5f, 0x0a } };
static const GUID IID_ItfMachineGood = { 0x7d41c0a0, 0x52b1, 0x4e77, { 0x9f, 0x3a, 0x1c, 0x2b, 0x3d, 0x4e, 0x5f, 0x0b } };
static const GUID CLSID_Automation = { 0x00020424, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };

#define ACCOUNT L"ApiTestPul"
#define ACCOUNT_NOTE L"temporary account of ole32_apitest PerUserTypeLib"
#define PASSWORD L"Pul-7!qzRm2x"

/* Which registration the lookups must answer from */
/* FROM_USER_NOT_YET: Windows answers from the user's, ReactOS does not */
typedef enum { FROM_USER, FROM_MACHINE, REFUSED, NOT_ASKED, FROM_USER_NOT_YET } ANSWER;

/* For an HRESULT that is expected of a stub: not asked */
#define NO_STUB     MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_ITF, 0xfff1)
/* S_OK, as Windows answers; ReactOS does not yet */
#define TODO_ROS_OK MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_ITF, 0xfff2)

static WCHAR g_Dir[MAX_PATH], g_UserTlb[MAX_PATH], g_MachTlb[MAX_PATH], g_ItfTlb[MAX_PATH], g_File[MAX_PATH];

/* The object a stub is made for */
static HRESULT WINAPI Server_QueryInterface(IUnknown *iface, REFIID riid, void **ppv) { *ppv = iface; return S_OK; }
static ULONG WINAPI Server_AddRef(IUnknown *iface) { return 2; }
static ULONG WINAPI Server_Release(IUnknown *iface) { return 1; }
static const IUnknownVtbl ServerVtbl = { Server_QueryInterface, Server_AddRef, Server_Release };
static IUnknown Server = { (IUnknownVtbl *)&ServerVtbl };

static HRESULT AddInterface(ICreateTypeLib2 *Create, const WCHAR *Name, const GUID *Interface)
{
    ICreateTypeInfo *Info;
    ITypeLib *StdOle = NULL;
    ITypeInfo *Unknown = NULL;
    HREFTYPE Ref;
    HRESULT hr;

    hr = LoadTypeLib(L"stdole2.tlb", &StdOle);
    if (SUCCEEDED(hr))
        hr = ITypeLib_GetTypeInfoOfGuid(StdOle, &IID_IUnknown, &Unknown);
    if (SUCCEEDED(hr))
        hr = ICreateTypeLib2_CreateTypeInfo(Create, (LPOLESTR)Name, TKIND_INTERFACE, &Info);
    if (SUCCEEDED(hr))
    {
        ICreateTypeInfo_SetGuid(Info, Interface);
        ICreateTypeInfo_SetTypeFlags(Info, TYPEFLAG_FOLEAUTOMATION);
        hr = ICreateTypeInfo_AddRefTypeInfo(Info, Unknown, &Ref);
        if (SUCCEEDED(hr))
            hr = ICreateTypeInfo_AddImplType(Info, 0, Ref);
        if (SUCCEEDED(hr))
            hr = ICreateTypeInfo_LayOut(Info);
        ICreateTypeInfo_Release(Info);
    }
    if (Unknown)
        ITypeInfo_Release(Unknown);
    if (StdOle)
        ITypeLib_Release(StdOle);
    return hr;
}

static HRESULT MakeTypeLib(const WCHAR *Path, const GUID *Lib, const WCHAR *Doc, const GUID *const *Interfaces,
                           UINT Count)
{
    ICreateTypeLib2 *Create;
    WCHAR Name[32];
    HRESULT hr;
    UINT i;

    hr = CreateTypeLib2(SYSK, Path, &Create);
    if (FAILED(hr))
        return hr;
    ICreateTypeLib2_SetGuid(Create, Lib);
    ICreateTypeLib2_SetVersion(Create, 1, 0);
    /* Language neutral, which is what the lookups ask for; Windows declares 0x409 when nothing is said */
    ICreateTypeLib2_SetLcid(Create, 0);
    ICreateTypeLib2_SetDocString(Create, (LPOLESTR)Doc);
    for (i = 0; SUCCEEDED(hr) && i < Count; i++)
    {
        wsprintfW(Name, L"IPerUserTypeLib%u", i);
        hr = AddInterface(Create, Name, Interfaces[i]);
    }
    if (SUCCEEDED(hr))
        hr = ICreateTypeLib2_SaveAllChanges(Create);
    ICreateTypeLib2_Release(Create);
    return hr;
}

static LONG SetString(HKEY Root, const WCHAR *Path, const WCHAR *Name, const WCHAR *Value)
{
    WCHAR Full[300];
    HKEY Key;
    LONG Error;

    wsprintfW(Full, L"%s%s", CLASSES, Path);
    Error = RegCreateKeyExW(Root, Full, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL);
    if (Error)
        return Error;
    Error = RegSetValueExW(Key, Name, 0, REG_SZ, (const BYTE *)Value, (lstrlenW(Value) + 1) * sizeof(WCHAR));
    RegCloseKey(Key);
    return Error;
}

/* The Interface key of one interface: the automation marshaler, and the library it names */
static LONG SetInterface(HKEY Root, const WCHAR *Interface, const WCHAR *Lib)
{
    WCHAR Path[200];
    LONG Error;

    wsprintfW(Path, L"Interface\\%s\\ProxyStubClsid32", Interface);
    Error = SetString(Root, Path, NULL, PSOA_STRING);
    wsprintfW(Path, L"Interface\\%s\\TypeLib", Interface);
    Error |= SetString(Root, Path, NULL, Lib);
    Error |= SetString(Root, Path, L"Version", L"1.0");
    return Error;
}

static void DeleteTree(HKEY Root, const WCHAR *Path)
{
    WCHAR Full[300];

    wsprintfW(Full, L"%s%s", CLASSES, Path);
    SHDeleteKeyW(Root, Full);
}

/* The machine's Interface key of one interface, in the other view only */
static LONG RegisterOtherView(void)
{
    const WCHAR *Value = LIB_ITF_STRING;
    HKEY Key;
    LONG Error;

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, CLASSES L"Interface\\" ITF_VIEW_STRING L"\\TypeLib", 0, NULL, 0,
                            KEY_SET_VALUE | OTHER_VIEW, NULL, &Key, NULL);
    if (Error)
        return Error;
    Error = RegSetValueExW(Key, NULL, 0, REG_SZ, (const BYTE *)Value, (lstrlenW(Value) + 1) * sizeof(WCHAR));
    if (!Error)
        Error = RegSetValueExW(Key, L"Version", 0, REG_SZ, (const BYTE *)L"1.0", sizeof(L"1.0"));
    RegCloseKey(Key);
    if (Error)
        return Error;
    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, CLASSES L"Interface\\" ITF_VIEW_STRING L"\\ProxyStubClsid32", 0, NULL, 0,
                            KEY_SET_VALUE | OTHER_VIEW, NULL, &Key, NULL);
    if (Error)
        return Error;
    Error = RegSetValueExW(Key, NULL, 0, REG_SZ, (const BYTE *)PSOA_STRING, sizeof(PSOA_STRING));
    RegCloseKey(Key);
    return Error;
}

static void UnregisterOtherView(void)
{
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, CLASSES L"Interface\\" ITF_VIEW_STRING L"\\TypeLib", OTHER_VIEW, 0);
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, CLASSES L"Interface\\" ITF_VIEW_STRING L"\\ProxyStubClsid32", OTHER_VIEW, 0);
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, CLASSES L"Interface\\" ITF_VIEW_STRING, OTHER_VIEW, 0);
}

static HRESULT StubResult(IPSFactoryBuffer *Factory, const GUID *Iid)
{
    IRpcStubBuffer *Stub = NULL;
    HRESULT hr;

    hr = IPSFactoryBuffer_CreateStub(Factory, Iid, &Server, &Stub);
    if (Stub)
    {
        IRpcStubBuffer_Disconnect(Stub);
        IRpcStubBuffer_Release(Stub);
    }
    return hr;
}

static void Unregister(HKEY Root)
{
    DeleteTree(Root, L"TypeLib\\" LIB_BOTH_STRING);
    DeleteTree(Root, L"TypeLib\\" LIB_ITF_STRING);
    DeleteTree(Root, L"Interface\\" ITF_STRING);
    DeleteTree(Root, L"Interface\\" ITF_USER_STRING);
    DeleteTree(Root, L"Interface\\" ITF_MACH_STRING);
    DeleteTree(Root, L"Interface\\" ITF_MGOOD_STRING);
    DeleteTree(Root, EXTENSION);
    DeleteTree(Root, PROGID_USER);
    DeleteTree(Root, PROGID_MACH);
}

static BOOL Register(void)
{
    LONG Error = 0;

    Error |= SetString(HKEY_CURRENT_USER, L"TypeLib\\" LIB_BOTH_STRING L"\\1.0\\0\\" TLBARCH, NULL, g_UserTlb);
    Error |= SetString(HKEY_CURRENT_USER, L"TypeLib\\" LIB_ITF_STRING L"\\1.0\\0\\" TLBARCH, NULL, g_ItfTlb);
    Error |= SetInterface(HKEY_CURRENT_USER, ITF_STRING, LIB_ITF_STRING);
    Error |= SetInterface(HKEY_CURRENT_USER, ITF_USER_STRING, LIB_ITF_STRING);
    Error |= SetString(HKEY_CURRENT_USER, EXTENSION, NULL, PROGID_USER);
    Error |= SetString(HKEY_LOCAL_MACHINE, L"TypeLib\\" LIB_BOTH_STRING L"\\1.0\\0\\" TLBARCH, NULL, g_MachTlb);
    Error |= SetString(HKEY_LOCAL_MACHINE, L"TypeLib\\" LIB_ITF_STRING L"\\1.0\\0\\" TLBARCH, NULL, g_ItfTlb);
    /* The machine's key names a library that is registered nowhere: its own error tells that it was read */
    Error |= SetInterface(HKEY_LOCAL_MACHINE, ITF_STRING, LIB_NONE_STRING);
    /* The machine's alone */
    Error |= SetInterface(HKEY_LOCAL_MACHINE, ITF_MACH_STRING, LIB_ITF_STRING);
    /* The machine's names the library, the user's one that is registered nowhere */
    Error |= SetInterface(HKEY_CURRENT_USER, ITF_MGOOD_STRING, LIB_NONE_STRING);
    Error |= SetInterface(HKEY_LOCAL_MACHINE, ITF_MGOOD_STRING, LIB_ITF_STRING);
    Error |= SetString(HKEY_LOCAL_MACHINE, EXTENSION, NULL, PROGID_MACH);
    /* Both ProgIDs are the machine's, so that only the extension's registration decides */
    Error |= SetString(HKEY_LOCAL_MACHINE, PROGID_USER L"\\CLSID", NULL, CLSID_USER_STRING);
    Error |= SetString(HKEY_LOCAL_MACHINE, PROGID_MACH L"\\CLSID", NULL, CLSID_MACH_STRING);
    return !Error;
}

/* Asked before the thread impersonates anybody: an anonymous thread may not open the process token */
static TOKEN_ELEVATION_TYPE g_ElevationType;

static TOKEN_ELEVATION_TYPE ElevationType(void)
{
    TOKEN_ELEVATION_TYPE Type = TokenElevationTypeDefault;
    HANDLE Token;
    DWORD Size;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return Type;
    GetTokenInformation(Token, TokenElevationType, &Type, sizeof(Type), &Size);
    CloseHandle(Token);
    return Type;
}

static BOOL IsElevatedHalf(void)
{
    return g_ElevationType == TokenElevationTypeFull;
}

static BOOL IsDefaultToken(void)
{
    return g_ElevationType == TokenElevationTypeDefault;
}

static void CheckStub(const char *Who, IPSFactoryBuffer *Factory, const char *Interface, const GUID *Iid,
                      HRESULT Expected)
{
    IRpcStubBuffer *Stub = NULL;
    HRESULT hr;

    if (!Factory)
        return;
    hr = IPSFactoryBuffer_CreateStub(Factory, Iid, &Server, &Stub);
    if (Expected == NO_STUB)
        /* nothing measured to hold it against */
        trace("%s: CreateStub for %s returned %lx\n", Who, Interface, hr);
    else if (Expected == TODO_ROS_OK)
        todo_ros ok(hr == S_OK, "%s: CreateStub for %s returned %lx\n", Who, Interface, hr);
    else
        ok(hr == Expected, "%s: CreateStub for %s returned %lx\n", Who, Interface, hr);
    if (Stub)
    {
        IRpcStubBuffer_Disconnect(Stub);
        IRpcStubBuffer_Release(Stub);
    }
}

/*
 * The stubs of the interfaces whose Interface keys are: Both, the user's (a good library) and the machine's (none);
 * UserOnly, the user's; MachineOnly, the machine's; MachineGood, the user's (none) and the machine's (good).
 * Windows takes the machine's for the last.
 */
static void Check(const char *Who, IPSFactoryBuffer *Factory, ANSWER TypeLib, ANSWER Extension, HRESULT Both,
                  HRESULT UserOnly, HRESULT MachineOnly, HRESULT MachineGood)
{
    ITypeLib *Lib = NULL;
    BSTR Doc = NULL, Path = NULL;
    const WCHAR *Expected = TypeLib == FROM_USER ? g_UserTlb : g_MachTlb;
    CLSID Clsid;
    HRESULT hr, Refusal = IsDefaultToken() ? E_ACCESSDENIED : E_FAIL;

    if (TypeLib != NOT_ASKED)
    {
        hr = QueryPathOfRegTypeLib(&LIB_Both, 1, 0, 0, &Path);
        ok(hr == (TypeLib == REFUSED ? Refusal : S_OK), "%s: QueryPathOfRegTypeLib returned %lx\n", Who, hr);
        if (SUCCEEDED(hr))
        {
            ok(!_wcsnicmp(Path, Expected, lstrlenW(Expected)), "%s: path %ls\n", Who, Path);
            SysFreeString(Path);
        }

        hr = LoadRegTypeLib(&LIB_Both, 1, 0, 0, &Lib);
        ok(hr == (TypeLib == REFUSED ? Refusal : S_OK), "%s: LoadRegTypeLib returned %lx\n", Who, hr);
        if (SUCCEEDED(hr))
        {
            ITypeLib_GetDocumentation(Lib, -1, NULL, &Doc, NULL, NULL);
            ok(Doc && !wcscmp(Doc, TypeLib == FROM_USER ? L"user" : L"machine"), "%s: loaded %ls\n", Who, Doc);
            SysFreeString(Doc);
            ITypeLib_Release(Lib);
        }
    }

    /* The machine's Interface key of the first names no registered library: a stub says that the user's was read */
    CheckStub(Who, Factory, "the interface of both", &IID_Itf, Both);
    CheckStub(Who, Factory, "the user's interface", &IID_ItfUser, UserOnly);
    CheckStub(Who, Factory, "the machine's interface", &IID_ItfMach, MachineOnly);
    CheckStub(Who, Factory, "the interface of the machine's library", &IID_ItfMachineGood, MachineGood);
    CheckStub(Who, Factory, "nobody's interface", &IID_ItfNobody,
              TypeLib != REFUSED ? REGDB_E_IIDNOTREG : Both);

    if (Extension != NOT_ASKED)
    {
        ZeroMemory(&Clsid, sizeof(Clsid));
        hr = GetClassFile(g_File, &Clsid);
        ok(hr == S_OK, "%s: GetClassFile returned %lx\n", Who, hr);
        if (Extension == FROM_USER_NOT_YET)
            todo_ros ok(IsEqualGUID(&Clsid, &CLSID_User), "%s: the class of the other registration\n", Who);
        else
            ok(IsEqualGUID(&Clsid, Extension == FROM_USER ? &CLSID_User : &CLSID_Mach),
               "%s: the class of the other registration\n", Who);
    }
}

/* An object with one interface, to be marshaled */
typedef struct
{
    IUnknown IUnknown_iface;
    LONG Refs;
    const GUID *Iid;
} MARSHALED;

static HRESULT WINAPI Marshaled_QueryInterface(IUnknown *iface, REFIID riid, void **ppv)
{
    MARSHALED *This = CONTAINING_RECORD(iface, MARSHALED, IUnknown_iface);

    *ppv = NULL;
    if (!IsEqualGUID(riid, &IID_IUnknown) && !IsEqualGUID(riid, This->Iid))
        return E_NOINTERFACE;
    *ppv = iface;
    IUnknown_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI Marshaled_AddRef(IUnknown *iface)
{
    return InterlockedIncrement(&CONTAINING_RECORD(iface, MARSHALED, IUnknown_iface)->Refs);
}

static ULONG WINAPI Marshaled_Release(IUnknown *iface)
{
    return InterlockedDecrement(&CONTAINING_RECORD(iface, MARSHALED, IUnknown_iface)->Refs);
}

static const IUnknownVtbl MarshaledVtbl = { Marshaled_QueryInterface, Marshaled_AddRef, Marshaled_Release };

typedef struct
{
    IStream *Stream;
    const GUID *Iid;
    HRESULT Result;
} UNMARSHAL;

/* Another apartment, so that a proxy is made */
static DWORD WINAPI UnmarshalThread(void *Parameter)
{
    UNMARSHAL *Unmarshal = Parameter;
    IUnknown *Proxy = NULL;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    Unmarshal->Result = CoUnmarshalInterface(Unmarshal->Stream, Unmarshal->Iid, (void **)&Proxy);
    if (Proxy)
        IUnknown_Release(Proxy);
    CoUninitialize();
    return 0;
}

/*
 * Marshaling makes a stub, unmarshaling a proxy. Where the user's Interface key names a library that is registered
 * nowhere, Windows makes the stub with the library of the machine's key, but no proxy.
 */
static void TestProxy(const char *Interface, const GUID *Iid, HRESULT Expected)
{
    MARSHALED Object = { { (IUnknownVtbl *)&MarshaledVtbl }, 1, Iid };
    UNMARSHAL Unmarshal = { NULL, Iid, E_UNEXPECTED };
    LARGE_INTEGER Start = { { 0 } };
    HANDLE Thread;
    HRESULT hr;

    hr = CreateStreamOnHGlobal(NULL, TRUE, &Unmarshal.Stream);
    ok(hr == S_OK, "no stream: %lx\n", hr);
    if (hr != S_OK)
        return;
    hr = CoMarshalInterface(Unmarshal.Stream, Iid, &Object.IUnknown_iface, MSHCTX_INPROC, NULL, MSHLFLAGS_NORMAL);
    ok(hr == S_OK, "marshaling %s returned %lx\n", Interface, hr);
    if (hr == S_OK)
    {
        IStream_Seek(Unmarshal.Stream, Start, STREAM_SEEK_SET, NULL);
        Thread = CreateThread(NULL, 0, UnmarshalThread, &Unmarshal, 0, NULL);
        ok(Thread != NULL, "no thread\n");
        if (Thread)
        {
            ok(WaitForSingleObject(Thread, 30000) == WAIT_OBJECT_0, "unmarshaling %s does not end\n", Interface);
            CloseHandle(Thread);
            ok(Unmarshal.Result == Expected, "unmarshaling %s returned %lx, expected %lx\n", Interface,
               Unmarshal.Result, Expected);
        }
        CoDisconnectObject(&Object.IUnknown_iface, 0);
    }
    IStream_Release(Unmarshal.Stream);
}

/* Only an account that carries this test's comment is deleted */
static void DeleteAccount(void)
{
    USER_INFO_1 *Info = NULL;

    if (NetUserGetInfo(NULL, ACCOUNT, 1, (LPBYTE *)&Info))
        return;
    if (Info->usri1_comment && !wcscmp(Info->usri1_comment, ACCOUNT_NOTE))
        ok(NetUserDel(NULL, ACCOUNT) == NERR_Success, "the account was not deleted\n");
    NetApiBufferFree(Info);
}

/*
 * A lookup keeps no key open. The interface that nobody has and the library that is registered nowhere are looked for
 * in both registry views. The other view stays usable: an interface registered only there gives the same answer after
 * the lookups as before them.
 */
static void TestLookupHandles(IPSFactoryBuffer *Factory)
{
    IRpcStubBuffer *Stub;
    IUnknown *Object = NULL;
    DWORD Before = 0, After = 0, Round, i;
    BSTR Path;
    HRESULT hr, OtherView;

    if (!Factory)
        return;
    OtherView = StubResult(Factory, &IID_ItfView);
    ok(OtherView == S_OK, "the interface of the other view: %lx\n", OtherView);
    /* The first round fills whatever a process keeps once */
    for (Round = 0; Round < 2; Round++)
    {
        GetProcessHandleCount(GetCurrentProcess(), &Before);
        for (i = 0; i < (Round ? 500 : 5); i++)
        {
            Stub = NULL;
            hr = IPSFactoryBuffer_CreateStub(Factory, &IID_ItfNobody, &Server, &Stub);
            if (SUCCEEDED(hr))
                IRpcStubBuffer_Release(Stub);
            Path = NULL;
            hr = QueryPathOfRegTypeLib(&IID_ItfNobody, 1, 0, 0, &Path);
            SysFreeString(Path);
            Stub = NULL;
            hr = IPSFactoryBuffer_CreateStub(Factory, &IID_Itf, &Server, &Stub);
            if (SUCCEEDED(hr))
            {
                IRpcStubBuffer_Disconnect(Stub);
                IRpcStubBuffer_Release(Stub);
            }
            /* found in the other registry view by a 32-bit program */
            StubResult(Factory, &IID_ItfView);
        }
        GetProcessHandleCount(GetCurrentProcess(), &After);
    }
    ok(After < Before + 50, "%lu handles before 500 lookups, %lu after\n", Before, After);

    hr = StubResult(Factory, &IID_ItfView);
    ok(hr == OtherView, "the interface of the other view: %lx before the lookups, %lx after\n", OtherView, hr);
    hr = CoGetClassObject(&CLSID_Automation, CLSCTX_INPROC_SERVER, NULL, &IID_IUnknown, (void **)&Object);
    ok(hr == S_OK, "a class lookup after them returned %lx\n", hr);
    if (hr == S_OK)
        IUnknown_Release(Object);
}

static void TestOtherUser(IPSFactoryBuffer *Factory)
{
    USER_INFO_1 Info = { 0 };
    HANDLE Token;

    DeleteAccount();
    Info.usri1_name = (LPWSTR)ACCOUNT;
    Info.usri1_password = (LPWSTR)PASSWORD;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_comment = (LPWSTR)ACCOUNT_NOTE;
    Info.usri1_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT;
    if (NetUserAdd(NULL, 1, (LPBYTE)&Info, NULL) != NERR_Success)
    {
        skip("cannot make a user account\n");
        return;
    }
    if (LogonUserW(ACCOUNT, L".", PASSWORD, LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, &Token))
    {
        if (ImpersonateLoggedOnUser(Token))
        {
            /*
             * The process user's Interface key counts when the machine has the interface too. ReactOS does not
             * read it here: the thread may not open it. The interface of the machine's library is asked only of a
             * token that was not split.
             */
            Check("another user's thread", Factory, FROM_MACHINE,
                  IsElevatedHalf() ? FROM_MACHINE : FROM_USER_NOT_YET,
                  IsElevatedHalf() ? NO_STUB : TODO_ROS_OK, REGDB_E_IIDNOTREG, S_OK,
                  IsDefaultToken() ? TODO_ROS_OK : NO_STUB);
            RevertToSelf();
        }
        else
            skip("cannot impersonate the account\n");
        CloseHandle(Token);
    }
    else
        skip("cannot log the account on, error %lu\n", GetLastError());
    DeleteAccount();
}

/* The files are read by the other account too */
static BOOL MakeDirectory(void)
{
    SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes), NULL, FALSE };
    BOOL Ret;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;GA;;;BA)(A;OICI;GA;;;SY)(A;OICI;GA;;;CO)"
            L"(A;OICI;GRGX;;;WD)", SDDL_REVISION_1, &Attributes.lpSecurityDescriptor, NULL))
        return FALSE;
    Ret = CreateDirectoryW(g_Dir, &Attributes) || GetLastError() == ERROR_ALREADY_EXISTS;
    LocalFree(Attributes.lpSecurityDescriptor);
    return Ret;
}

START_TEST(PerUserTypeLib)
{
    IPSFactoryBuffer *Factory = NULL;
    const WCHAR *Public = _wgetenv(L"PUBLIC");
    ANSWER Own;
    HRESULT OwnUserOnly;
    HRESULT OwnGoodUser;
    HANDLE File;
    HKEY Key;
    static const GUID *const Interfaces[] = { &IID_Itf, &IID_ItfUser, &IID_ItfView, &IID_ItfMach,
                                              &IID_ItfMachineGood };
    HRESULT hr;

    g_ElevationType = ElevationType();
    Own = IsElevatedHalf() ? FROM_MACHINE : FROM_USER;
    OwnUserOnly = IsElevatedHalf() ? REGDB_E_IIDNOTREG : S_OK;
    /* The user's key names a library that is registered nowhere: the machine's is taken */
    OwnGoodUser = IsDefaultToken() ? S_OK : NO_STUB;

    wsprintfW(g_Dir, L"%s\\PerUserTypeLib", Public ? Public : L"C:\\Users\\Public");
    wsprintfW(g_UserTlb, L"%s\\user.tlb", g_Dir);
    wsprintfW(g_MachTlb, L"%s\\machine.tlb", g_Dir);
    wsprintfW(g_ItfTlb, L"%s\\itf.tlb", g_Dir);
    wsprintfW(g_File, L"%s\\file%s", g_Dir, EXTENSION);
    ok(MakeDirectory(), "no directory, error %lu\n", GetLastError());

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(hr == S_OK, "CoInitializeEx returned %lx\n", hr);
    Unregister(HKEY_CURRENT_USER);
    Unregister(HKEY_LOCAL_MACHINE);
    UnregisterOtherView();
    trace("token elevation type %d (1 default, 2 full, 3 limited)\n", g_ElevationType);

    ok(MakeTypeLib(g_UserTlb, &LIB_Both, L"user", NULL, 0) == S_OK, "no user library\n");
    ok(MakeTypeLib(g_MachTlb, &LIB_Both, L"machine", NULL, 0) == S_OK, "no machine library\n");
    ok(MakeTypeLib(g_ItfTlb, &LIB_Itf, L"itf", Interfaces, ARRAYSIZE(Interfaces)) == S_OK, "no interface library\n");
    File = CreateFileW(g_File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "no file\n");
    CloseHandle(File);

    if (!Register() || RegisterOtherView())
    {
        skip("cannot register for the machine\n");
        goto Cleanup;
    }

    hr = CoGetClassObject(&CLSID_Automation, CLSCTX_INPROC_SERVER, NULL, &IID_IPSFactoryBuffer, (void **)&Factory);
    ok(hr == S_OK, "no proxy/stub factory: %lx\n", hr);

    Check("own thread", Factory, Own, FROM_USER, S_OK, OwnUserOnly, S_OK, OwnGoodUser);
    TestLookupHandles(Factory);
    if (IsDefaultToken())
    {
        /* The proxy of a registered library is not measured */
        if (is_reactos())
            TestProxy("the interface of both", &IID_Itf, S_OK);
        TestProxy("the interface of the machine's library", &IID_ItfMachineGood, TYPE_E_LIBNOTREGISTERED);
    }

    if (ImpersonateSelf(SecurityImpersonation))
    {
        Check("impersonating its own user", Factory, Own, FROM_USER, S_OK, OwnUserOnly, S_OK, OwnGoodUser);
        RevertToSelf();
    }
    else
        skip("cannot impersonate\n");

    if (ImpersonateAnonymousToken(GetCurrentThread()))
    {
        /* Windows cannot open the file for this thread, so GetClassFile does not get to the extension */
        HRESULT Stubs = IsDefaultToken() ? REGDB_E_IIDNOTREG : E_FAIL;

        Check("anonymous thread", Factory, REFUSED, NOT_ASKED, Stubs, Stubs, Stubs, Stubs);
        RevertToSelf();
    }
    else
        skip("cannot impersonate the anonymous account\n");

    TestOtherUser(Factory);

    /*
     * RegOverridePredefKey() of HKEY_CURRENT_USER does not change whose Interface key is read. Which type library
     * registration is looked up then is asked on ReactOS only.
     */
    if (RegOpenKeyExW(HKEY_USERS, L".DEFAULT", 0, KEY_READ, &Key) == ERROR_SUCCESS)
    {
        ok(RegOverridePredefKey(HKEY_CURRENT_USER, Key) == ERROR_SUCCESS, "RegOverridePredefKey failed\n");
        Check("another current user", Factory, is_reactos() ? FROM_MACHINE : NOT_ASKED, NOT_ASKED, S_OK, OwnUserOnly,
              S_OK, OwnGoodUser);
        RegOverridePredefKey(HKEY_CURRENT_USER, NULL);
        RegCloseKey(Key);
    }

    Check("at the end", Factory, Own, FROM_USER, S_OK, OwnUserOnly, S_OK, OwnGoodUser);

Cleanup:
    if (Factory)
        IPSFactoryBuffer_Release(Factory);
    Unregister(HKEY_CURRENT_USER);
    Unregister(HKEY_LOCAL_MACHINE);
    UnregisterOtherView();
    DeleteFileW(g_UserTlb);
    DeleteFileW(g_MachTlb);
    DeleteFileW(g_ItfTlb);
    DeleteFileW(g_File);
    RemoveDirectoryW(g_Dir);
    CoUninitialize();
}
