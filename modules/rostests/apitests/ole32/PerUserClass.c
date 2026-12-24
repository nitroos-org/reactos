/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     COM finds a class registered for the current user
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The classes are registered under HKCU\Software\Classes and removed at the end. Windows 10 (measured) finds them in
 * a process that is not elevated, or elevated with UAC off; a local server with no handler is not created by
 * OleCreate; where the machine has the class too, the user's registration wins. An elevated process under UAC does
 * not see them. A test run above the Medium integrity level checks that the classes are found at its own level and
 * in a copy of itself started at Medium.
 *
 * ReactOS: a thread that impersonates at the anonymous level reads the machine's classes, and so does a process whose
 * HKEY_CURRENT_USER is not the hive of its own user.
 */

#define COBJMACROS
#include <apitest.h>
#include <stdio.h>
#include <objbase.h>
#include <ole2.h>

static const GUID CLSID_PerUser = { 0x5c0b1a7e, 0x4c1d, 0x4a3e, { 0x8d, 0x21, 0x6b, 0x0f, 0x52, 0x9a, 0x77, 0x41 } };
static const GUID CLSID_TreatAs = { 0x5c0b1a7e, 0x4c1d, 0x4a3e, { 0x8d, 0x21, 0x6b, 0x0f, 0x52, 0x9a, 0x77, 0x42 } };
#define CLSID_STRING L"{5C0B1A7E-4C1D-4A3E-8D21-6B0F529A7741}"
#define KEY_PATH L"Software\\Classes\\CLSID\\" CLSID_STRING
/* not declared by our winreg.h */
LONG WINAPI RegOverridePredefKey(HKEY Key, HKEY NewKey);

#define SERVER_DONE L"PerUserClassServerDone"
#define SERVER_GONE L"PerUserClassServerGone"
#define CHILD_RAN L"PerUserClassMediumRan"
#define PROGID_STRING L"ReactOSApiTest.PerUserClass.1"
#define PROGID_PATH L"Software\\Classes\\" PROGID_STRING
#define TREAT_STRING L"{5C0B1A7E-4C1D-4A3E-8D21-6B0F529A7742}"
#define TREAT_PATH L"Software\\Classes\\CLSID\\" TREAT_STRING

static LONG g_Refs;

typedef struct { IPersistStorage IPersistStorage_iface; LONG Ref; } OBJECT;

static HRESULT WINAPI Object_QueryInterface(IPersistStorage *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IPersist) || IsEqualIID(riid, &IID_IPersistStorage))
    {
        *ppv = iface;
        IPersistStorage_AddRef(iface);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI Object_AddRef(IPersistStorage *iface) { return InterlockedIncrement(&((OBJECT *)iface)->Ref); }
static ULONG WINAPI Object_Release(IPersistStorage *iface)
{
    ULONG Ref = InterlockedDecrement(&((OBJECT *)iface)->Ref);

    if (!Ref)
    {
        CoTaskMemFree(iface);
        InterlockedDecrement(&g_Refs);
    }
    return Ref;
}
static HRESULT WINAPI Object_GetClassID(IPersistStorage *iface, CLSID *Clsid) { *Clsid = CLSID_PerUser; return S_OK; }
static HRESULT WINAPI Object_IsDirty(IPersistStorage *iface) { return S_FALSE; }
static HRESULT WINAPI Object_InitNew(IPersistStorage *iface, IStorage *Storage) { return S_OK; }
static HRESULT WINAPI Object_Load(IPersistStorage *iface, IStorage *Storage) { return S_OK; }
static HRESULT WINAPI Object_Save(IPersistStorage *iface, IStorage *Storage, BOOL Same) { return S_OK; }
static HRESULT WINAPI Object_SaveCompleted(IPersistStorage *iface, IStorage *Storage) { return S_OK; }
static HRESULT WINAPI Object_HandsOff(IPersistStorage *iface) { return S_OK; }

static IPersistStorageVtbl g_ObjectVtbl =
{
    Object_QueryInterface, Object_AddRef, Object_Release, Object_GetClassID, Object_IsDirty,
    Object_InitNew, Object_Load, Object_Save, Object_SaveCompleted, Object_HandsOff
};

static HRESULT WINAPI Factory_QueryInterface(IClassFactory *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory))
    {
        *ppv = iface;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI Factory_AddRef(IClassFactory *iface) { return 2; }
static ULONG WINAPI Factory_Release(IClassFactory *iface) { return 1; }
static HRESULT WINAPI Factory_CreateInstance(IClassFactory *iface, IUnknown *Outer, REFIID riid, void **ppv)
{
    OBJECT *Object;
    HRESULT hr;

    if (Outer)
        return CLASS_E_NOAGGREGATION;
    Object = CoTaskMemAlloc(sizeof(*Object));
    if (!Object)
        return E_OUTOFMEMORY;
    Object->IPersistStorage_iface.lpVtbl = &g_ObjectVtbl;
    Object->Ref = 1;
    InterlockedIncrement(&g_Refs);
    hr = Object_QueryInterface(&Object->IPersistStorage_iface, riid, ppv);
    Object_Release(&Object->IPersistStorage_iface);
    return hr;
}
static HRESULT WINAPI Factory_LockServer(IClassFactory *iface, BOOL Lock) { return S_OK; }
static IClassFactoryVtbl g_FactoryVtbl =
{
    Factory_QueryInterface, Factory_AddRef, Factory_Release, Factory_CreateInstance, Factory_LockServer
};
static IClassFactory g_Factory = { &g_FactoryVtbl };

/* The program started by COM: serves the class until the client says it is done, or 60 seconds */
static void RunServer(void)
{
    HANDLE Done = CreateEventW(NULL, TRUE, FALSE, SERVER_DONE);
    HANDLE Gone = CreateEventW(NULL, TRUE, FALSE, SERVER_GONE);
    DWORD Cookie, Start = GetTickCount();
    MSG Msg;

    if (FAILED(CoInitialize(NULL)))
        return;
    if (FAILED(CoRegisterClassObject(&CLSID_PerUser, (IUnknown *)&g_Factory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE,
                                     &Cookie)))
        return;
    while (GetTickCount() - Start < 60000)
    {
        if (MsgWaitForMultipleObjects(1, &Done, FALSE, 1000, QS_ALLINPUT) == WAIT_OBJECT_0)
            break;
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
    }
    CoRevokeClassObject(Cookie);
    CoUninitialize();
    SetEvent(Gone);
}

static BOOL IsSplitElevated(void)
{
    TOKEN_ELEVATION_TYPE Type = TokenElevationTypeDefault;
    HANDLE Token;
    DWORD Size;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    GetTokenInformation(Token, TokenElevationType, &Type, sizeof(Type), &Size);
    CloseHandle(Token);
    return Type == TokenElevationTypeFull;
}

static BOOL IsAboveMedium(void)
{
    union { TOKEN_MANDATORY_LABEL Label; BYTE Buffer[128]; } Integrity;
    HANDLE Token;
    DWORD Size;
    BOOL Ret;
    PSID Sid;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    Ret = GetTokenInformation(Token, TokenIntegrityLevel, &Integrity, sizeof(Integrity), &Size);
    CloseHandle(Token);
    if (!Ret)
        return FALSE;
    Sid = Integrity.Label.Label.Sid;
    return *GetSidSubAuthority(Sid, *GetSidSubAuthorityCount(Sid) - 1) > SECURITY_MANDATORY_MEDIUM_RID;
}

static LONG SetString(HKEY Root, const WCHAR *Path, const WCHAR *Value)
{
    HKEY Key;
    LONG Error;

    Error = RegCreateKeyExW(Root, Path, 0, NULL, 0, KEY_WRITE, NULL, &Key, NULL);
    if (Error)
        return Error;
    Error = RegSetValueExW(Key, NULL, 0, REG_SZ, (const BYTE *)Value, (lstrlenW(Value) + 1) * sizeof(WCHAR));
    RegCloseKey(Key);
    return Error;
}

static void Unregister(HKEY Root)
{
    RegDeleteKeyW(Root, KEY_PATH L"\\LocalServer32");
    RegDeleteKeyW(Root, KEY_PATH L"\\InprocHandler32");
    RegDeleteKeyW(Root, KEY_PATH L"\\InprocServer32");
    RegDeleteKeyW(Root, KEY_PATH L"\\ProgID");
    RegDeleteKeyW(Root, KEY_PATH);
    RegDeleteKeyW(Root, TREAT_PATH L"\\TreatAs");
    RegDeleteKeyW(Root, TREAT_PATH);
    RegDeleteKeyW(Root, PROGID_PATH L"\\CLSID");
    RegDeleteKeyW(Root, PROGID_PATH);
}

static HRESULT CreateLocal(IUnknown **Object)
{
    *Object = NULL;
    return CoCreateInstance(&CLSID_PerUser, NULL, CLSCTX_LOCAL_SERVER, &IID_IPersist, (void **)Object);
}

static HRESULT OleCreateOne(void)
{
    IStorage *Storage = NULL;
    IUnknown *Object = NULL;
    HRESULT hr;

    hr = StgCreateDocfile(NULL, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE | STGM_DELETEONRELEASE, 0, &Storage);
    ok(hr == S_OK, "StgCreateDocfile returned %lx\n", hr);
    if (hr != S_OK)
        return hr;
    hr = OleCreate(&CLSID_PerUser, &IID_IUnknown, OLERENDER_NONE, NULL, NULL, Storage, (void **)&Object);
    if (hr == S_OK)
        IUnknown_Release(Object);
    IStorage_Release(Storage);
    return hr;
}

static void CheckClassID(IUnknown *Object, const char *What)
{
    IPersist *Persist;
    CLSID Clsid = { 0 };
    HRESULT hr;

    hr = IUnknown_QueryInterface(Object, &IID_IPersist, (void **)&Persist);
    ok(hr == S_OK, "%s: QueryInterface returned %lx\n", What, hr);
    if (hr != S_OK)
        return;
    hr = IPersist_GetClassID(Persist, &Clsid);
    ok(hr == S_OK && IsEqualCLSID(&Clsid, &CLSID_PerUser), "%s: GetClassID returned %lx\n", What, hr);
    IPersist_Release(Persist);
}

static void TestSplitElevated(void)
{
    IUnknown *Object;
    CLSID Clsid;
    HRESULT hr;

    hr = CLSIDFromProgID(PROGID_STRING, &Clsid);
    ok(hr == CO_E_CLASSSTRING, "CLSIDFromProgID returned %lx\n", hr);
    hr = CreateLocal(&Object);
    ok(hr == REGDB_E_CLASSNOTREG, "CoCreateInstance returned %lx\n", hr);
}

#define OTHER_PROGID_STRING L"ReactOSApiTest.OtherHive"
#define OTHER_PROGID_PATH L".DEFAULT\\Software\\Classes\\" OTHER_PROGID_STRING

static void RemoveOtherHiveProgID(void)
{
    RegDeleteKeyW(HKEY_USERS, OTHER_PROGID_PATH L"\\CLSID");
    RegDeleteKeyW(HKEY_USERS, OTHER_PROGID_PATH);
}

/*
 * The process's HKEY_CURRENT_USER is another account's hive (the default one), as it is in a service that first used
 * it while impersonating: no user's classes are read then. RegOverridePredefKey() makes that state; the classes are
 * names only, nothing of the other hive is loaded.
 */
static void TestOtherCurrentUser(void)
{
    CLSID Clsid;
    HKEY Key;
    HRESULT hr;

    RemoveOtherHiveProgID();
    if (SetString(HKEY_USERS, OTHER_PROGID_PATH L"\\CLSID", CLSID_STRING) != ERROR_SUCCESS ||
        RegOpenKeyExW(HKEY_USERS, L".DEFAULT", 0, KEY_READ, &Key) != ERROR_SUCCESS)
    {
        skip("cannot write the default hive\n");
        RemoveOtherHiveProgID();
        return;
    }
    ok(RegOverridePredefKey(HKEY_CURRENT_USER, Key) == ERROR_SUCCESS, "RegOverridePredefKey failed\n");
    hr = CLSIDFromProgID(OTHER_PROGID_STRING, &Clsid);
    ok(hr == CO_E_CLASSSTRING, "a ProgID of the other hive: CLSIDFromProgID returned %lx\n", hr);
    hr = CLSIDFromProgID(PROGID_STRING, &Clsid);
    ok(hr == CO_E_CLASSSTRING, "a ProgID of the process's user: CLSIDFromProgID returned %lx\n", hr);
    RegOverridePredefKey(HKEY_CURRENT_USER, NULL);
    hr = CLSIDFromProgID(PROGID_STRING, &Clsid);
    ok(hr == S_OK, "after putting it back: CLSIDFromProgID returned %lx\n", hr);
    RegCloseKey(Key);
    RemoveOtherHiveProgID();
}

/* While a thread impersonates at the anonymous level, the user's classes are not read */
static void TestAnonymousThread(void)
{
    CLSID Clsid;
    HRESULT hr;

    if (!ImpersonateAnonymousToken(GetCurrentThread()))
    {
        skip("cannot impersonate\n");
        return;
    }
    hr = CLSIDFromProgID(PROGID_STRING, &Clsid);
    RevertToSelf();
    ok(hr == CO_E_CLASSSTRING, "anonymous thread: CLSIDFromProgID returned %lx\n", hr);
    hr = CLSIDFromProgID(PROGID_STRING, &Clsid);
    ok(hr == S_OK, "after reverting: CLSIDFromProgID returned %lx\n", hr);
}

static void TestUserClass(const WCHAR *Command)
{
    IClassFactory *Factory = NULL;
    IUnknown *Object;
    LPOLESTR ProgId = NULL;
    CLSID Clsid;
    HRESULT hr;

    hr = CLSIDFromProgID(PROGID_STRING, &Clsid);
    ok(hr == S_OK && IsEqualCLSID(&Clsid, &CLSID_PerUser), "CLSIDFromProgID returned %lx\n", hr);
    hr = ProgIDFromCLSID(&CLSID_PerUser, &ProgId);
    ok(hr == S_OK, "ProgIDFromCLSID returned %lx\n", hr);
    if (hr == S_OK)
    {
        ok(!lstrcmpiW(ProgId, PROGID_STRING), "ProgID %S\n", ProgId);
        CoTaskMemFree(ProgId);
    }

    hr = CoGetClassObject(&CLSID_PerUser, CLSCTX_LOCAL_SERVER, NULL, &IID_IClassFactory, (void **)&Factory);
    ok(hr == S_OK, "CoGetClassObject returned %lx\n", hr);
    if (hr == S_OK)
        IClassFactory_Release(Factory);
    hr = CreateLocal(&Object);
    ok(hr == S_OK, "CoCreateInstance returned %lx\n", hr);
    if (hr == S_OK)
    {
        CheckClassID(Object, "CoCreateInstance");
        IUnknown_Release(Object);
    }

    /* A local server and no handler: not an object OleCreate can make */
    hr = OleCreateOne();
    ok(hr == REGDB_E_CLASSNOTREG, "OleCreate without a handler returned %lx\n", hr);
    ok(SetString(HKEY_CURRENT_USER, KEY_PATH L"\\InprocHandler32", L"ole32.dll") == ERROR_SUCCESS, "cannot register\n");
    hr = OleCreateOne();
    ok(hr == S_OK, "OleCreate with the default handler returned %lx\n", hr);
    RegDeleteKeyW(HKEY_CURRENT_USER, KEY_PATH L"\\InprocHandler32");

    hr = CoGetTreatAsClass(&CLSID_TreatAs, &Clsid);
    ok(hr == S_OK && IsEqualCLSID(&Clsid, &CLSID_PerUser), "CoGetTreatAsClass returned %lx\n", hr);

    /* The DLL has no such class: it was found and asked */
    ok(SetString(HKEY_CURRENT_USER, KEY_PATH L"\\InprocServer32", L"ole32.dll") == ERROR_SUCCESS, "cannot register\n");
    hr = CoGetClassObject(&CLSID_PerUser, CLSCTX_INPROC_SERVER, NULL, &IID_IClassFactory, (void **)&Factory);
    ok(hr == CLASS_E_CLASSNOTAVAILABLE, "in-process CoGetClassObject returned %lx\n", hr);
    RegDeleteKeyW(HKEY_CURRENT_USER, KEY_PATH L"\\InprocServer32");

    /* The machine has the class too, with a server that is not there: the user's one is used */
    if (SetString(HKEY_LOCAL_MACHINE, KEY_PATH L"\\LocalServer32", L"C:\\NoSuchServer\\none.exe") != ERROR_SUCCESS)
    {
        skip("cannot write the machine's classes\n");
        return;
    }
    hr = CreateLocal(&Object);
    ok(hr == S_OK, "CoCreateInstance of a class of both returned %lx\n", hr);
    if (hr == S_OK)
        IUnknown_Release(Object);
    Unregister(HKEY_LOCAL_MACHINE);
}

#define IFACE_PATH L"Software\\Classes\\Interface\\{5C0B1A7E-4C1D-4A3E-8D21-6B0F529A7743}"

/* A lookup that finds an interface's key without the value it wants closes every key it opened */
static void TestLookupHandles(void)
{
#ifdef _WIN64
    static const IID IID_NoProxy = { 0x5c0b1a7e, 0x4c1d, 0x4a3e, { 0x8d, 0x21, 0x6b, 0x0f, 0x52, 0x9a, 0x77, 0x43 } };
    DWORD Before = 0, After = 0, i;
    CLSID Clsid;
    HKEY Key;
    HRESULT hr;

    ok(RegCreateKeyExW(HKEY_CURRENT_USER, IFACE_PATH L"\\ProxyStubClsid32", 0, NULL, 0, KEY_WRITE, NULL, &Key,
                       NULL) == ERROR_SUCCESS, "cannot register\n");
    RegCloseKey(Key);
    /* the first call opens what stays open */
    hr = CoGetPSClsid(&IID_NoProxy, &Clsid);
    ok(hr == REGDB_E_IIDNOTREG, "CoGetPSClsid returned %lx\n", hr);
    GetProcessHandleCount(GetCurrentProcess(), &Before);
    for (i = 0; i < 100; i++)
        CoGetPSClsid(&IID_NoProxy, &Clsid);
    GetProcessHandleCount(GetCurrentProcess(), &After);
    ok(After < Before + 50, "%lu handles before 100 lookups, %lu after\n", Before, After);
    RegDeleteKeyW(HKEY_CURRENT_USER, IFACE_PATH L"\\ProxyStubClsid32");
    RegDeleteKeyW(HKEY_CURRENT_USER, IFACE_PATH);
#else
    /* a 32-bit process under WoW64 opens the 64-bit view's root for every such lookup */
    skip("64-bit only\n");
#endif
}

/* Runs this program again with the current token lowered to the Medium integrity level */
static void TestAtMedium(const WCHAR *Path)
{
    SID_IDENTIFIER_AUTHORITY Authority = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    TOKEN_MANDATORY_LABEL Label = { { 0 } };
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    WCHAR Command[MAX_PATH + 64];
    HANDLE Token, Medium = NULL;
    PSID Sid = NULL;
    BOOL Ret;
    HANDLE Ran = CreateEventW(NULL, TRUE, FALSE, CHILD_RAN);

    ok(Ran != NULL, "CreateEventW failed (%lu)\n", GetLastError());
    ResetEvent(Ran);
    wsprintfW(Command, L"\"%s\" PerUserClass medium", Path);
    Ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Token);
    if (Ret)
    {
        Ret = DuplicateTokenEx(Token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &Medium);
        CloseHandle(Token);
    }
    if (Ret)
        Ret = AllocateAndInitializeSid(&Authority, 1, SECURITY_MANDATORY_MEDIUM_RID, 0, 0, 0, 0, 0, 0, 0, &Sid);
    if (Ret)
    {
        Label.Label.Sid = Sid;
        Label.Label.Attributes = SE_GROUP_INTEGRITY;
        Ret = SetTokenInformation(Medium, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(Sid)) &&
              CreateProcessAsUserW(Medium, NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info);
    }
    if (!Ret)
        skip("cannot start a program at the Medium level (%lu)\n", GetLastError());
    else
    {
        winetest_wait_child_process(Info.hProcess);
        CloseHandle(Info.hThread);
        CloseHandle(Info.hProcess);
        ok(WaitForSingleObject(Ran, 0) == WAIT_OBJECT_0, "the program at the Medium level did not run its checks\n");
    }
    CloseHandle(Ran);
    if (Sid)
        FreeSid(Sid);
    if (Medium)
        CloseHandle(Medium);
}

START_TEST(PerUserClass)
{
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 64];
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    HANDLE Done, Gone, Ran;
    HRESULT hr;

    if (argc >= 3 && (!_stricmp(argv[argc - 1], "-Embedding") || !_stricmp(argv[argc - 1], "/Embedding")))
    {
        RunServer();
        return;
    }

    if (argc >= 3 && !strcmp(argv[argc - 1], "medium"))
    {
        /* the classes are registered, and removed, by the program that started this one */
        ok(!IsAboveMedium(), "the program is not at the Medium level\n");
        GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
        wsprintfW(Command, L"\"%s\" PerUserClass", Path);
        Done = CreateEventW(NULL, TRUE, FALSE, SERVER_DONE);
        ResetEvent(Done);
        Gone = CreateEventW(NULL, TRUE, FALSE, SERVER_GONE);
        ok(Done && Gone, "CreateEventW failed (%lu)\n", GetLastError());
        ResetEvent(Gone);
        hr = OleInitialize(NULL);
        ok(hr == S_OK, "OleInitialize returned %lx\n", hr);
        TestUserClass(Command);
        SetEvent(Done);
        /* its server must not serve the program that started this one */
        ok(WaitForSingleObject(Gone, 5000) == WAIT_OBJECT_0, "the server did not end\n");
        OleUninitialize();
        /* tell the program that started this one that the checks ran */
        Ran = CreateEventW(NULL, TRUE, FALSE, CHILD_RAN);
        ok(Ran != NULL, "CreateEventW failed (%lu)\n", GetLastError());
        SetEvent(Ran);
        CloseHandle(Ran);
        CloseHandle(Gone);
        CloseHandle(Done);
        return;
    }

    /* also the machine's entry a run that did not finish may have left */
    Unregister(HKEY_LOCAL_MACHINE);
    Done = CreateEventW(NULL, TRUE, FALSE, SERVER_DONE);
    ResetEvent(Done);
    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    wsprintfW(Command, L"\"%s\" PerUserClass", Path);
    Unregister(HKEY_CURRENT_USER);
    ok(SetString(HKEY_CURRENT_USER, KEY_PATH L"\\LocalServer32", Command) == ERROR_SUCCESS &&
       SetString(HKEY_CURRENT_USER, KEY_PATH L"\\ProgID", PROGID_STRING) == ERROR_SUCCESS &&
       SetString(HKEY_CURRENT_USER, PROGID_PATH L"\\CLSID", CLSID_STRING) == ERROR_SUCCESS &&
       SetString(HKEY_CURRENT_USER, TREAT_PATH L"\\TreatAs", CLSID_STRING) == ERROR_SUCCESS, "cannot register\n");

    hr = OleInitialize(NULL);
    ok(hr == S_OK, "OleInitialize returned %lx\n", hr);

    if (IsSplitElevated())
        TestSplitElevated();
    else
    {
        /* before this program starts a server of its own */
        if (IsAboveMedium())
        {
            TestAtMedium(Path);
            ResetEvent(Done);
        }
        TestUserClass(Command);
        TestAnonymousThread();
        TestOtherCurrentUser();
        TestLookupHandles();
    }

    Unregister(HKEY_CURRENT_USER);
    SetEvent(Done);
    OleUninitialize();
    CloseHandle(Done);
}
