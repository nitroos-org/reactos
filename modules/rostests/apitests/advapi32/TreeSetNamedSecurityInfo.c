/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TreeSetNamedSecurityInfoW on a file tree and a key tree
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The rows are those measured on Windows 10 19045 with the same trees: R\f1 (explicit LS read),
 * R\d1 (explicit NS read, BA and SY inheritable), R\d1\d2, R\d1\d2\f3 (explicit LS read), R\d1\f2,
 * R\d3 (protected), R\d3\f4; keys R\a (explicit LS read), R\a\b, R\c (protected).
 * - Every action: the root gets the DACL as SetNamedSecurityInfoW sets it; every descendant gets
 *   the inheritable ACEs of its parent as inherited ACEs and is no longer protected. TREE_SEC_INFO_RESET
 *   drops the explicit ACEs of the descendants; TREE_SEC_INFO_SET, TREE_SEC_INFO_RESET_KEEP_EXPLICIT
 *   and the values 0 and 4 keep them.
 * - The owner goes to every descendant (their DACLs and protection stay).
 * - ProgressInvokeEveryObject: children before their parent, the root last, Status 0 and SecuritySet
 *   TRUE; a child that is not the first of its parent gets an earlier call with SecuritySet FALSE.
 *   ProgressInvokeNever and ProgressInvokeOnError without an error: no call. A missing root: the error
 *   as result and one call with it.
 * - What the progress function writes to its setting: ProgressCancelOperation ends the walk at once (result 5, no
 *   further call, the objects not yet handled keep their security), ProgressInvokeNever (also the root's call is
 *   left out, result 0, the walk goes on) and ProgressRetryOperation at the call after an object (that object, with
 *   its subtree and the calls for it, is done again; result 0); the next call sees the caller's setting again
 *   (TestProgressActions).
 * - TreeResetNamedSecurityInfoW with KeepExplicit TRUE / FALSE is TREE_SEC_INFO_RESET_KEEP_EXPLICIT /
 *   TREE_SEC_INFO_RESET (TestReset).
 */

#include "precomp.h"
#include <aclapi.h>
#include <sddl.h>

typedef DWORD (WINAPI *FN_TSNIW)(PWSTR, SE_OBJECT_TYPE, SECURITY_INFORMATION, PSID, PSID, PACL, PACL, DWORD,
                                 FN_PROGRESSW, PROG_INVOKE_SETTING, PVOID);

static FN_TSNIW pTree;
static WCHAR TreeRoot[MAX_PATH];
static BOOL IsKey;
static int ArgsMarker;

typedef struct _CALL_RECORD
{
    WCHAR Name[MAX_PATH];
    DWORD Status;
    BOOL Set;
    PROG_INVOKE_SETTING Invoke;
    PVOID Args;
} CALL_RECORD;

static CALL_RECORD Calls[64];
static ULONG CallCount;
/* the setting Progress writes at the call with this index (WriteAt), once; none when WriteAt is ~0 */
static ULONG WriteAt = ~0u;
static PROG_INVOKE_SETTING WriteSetting;

static
VOID
WINAPI
Progress(LPWSTR Name, DWORD Status, PPROG_INVOKE_SETTING Invoke, PVOID Args, BOOL SecuritySet)
{
    if (CallCount < _countof(Calls))
    {
        StringCchCopyW(Calls[CallCount].Name, MAX_PATH, Name ? Name : L"(null)");
        Calls[CallCount].Status = Status;
        Calls[CallCount].Set = SecuritySet;
        Calls[CallCount].Invoke = Invoke ? *Invoke : (PROG_INVOKE_SETTING)0;
        Calls[CallCount].Args = Args;
    }
    if (CallCount == WriteAt && Invoke)
        *Invoke = WriteSetting;
    CallCount++;
}

static
VOID
PathOf(PCWSTR Relative, PWSTR Path)
{
    if (*Relative)
        StringCchPrintfW(Path, MAX_PATH, L"%s\\%s", TreeRoot, Relative);
    else
        StringCchCopyW(Path, MAX_PATH, TreeRoot);
}

static
DWORD
SetSddl(PCWSTR Relative, PCWSTR Sddl, BOOL Protect)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    WCHAR Path[MAX_PATH];
    BOOL Present, Defaulted;
    PACL Dacl = NULL;
    DWORD Ret;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, NULL))
        return GetLastError();
    GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted);
    PathOf(Relative, Path);
    Ret = SetNamedSecurityInfoW(Path, IsKey ? SE_REGISTRY_KEY : SE_FILE_OBJECT,
                                DACL_SECURITY_INFORMATION |
                                (Protect ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION),
                                NULL, NULL, Dacl, NULL);
    LocalFree(Sd);
    return Ret;
}

static
VOID
DeleteFileTree(VOID)
{
    static PCWSTR Files[] = { L"d1\\d2\\f3", L"d1\\f2", L"d3\\f4", L"f1" };
    static PCWSTR Dirs[] = { L"d1\\d2", L"d1", L"d3", L"" };
    WCHAR Path[MAX_PATH];
    ULONG i;

    for (i = 0; i < _countof(Files); i++)
    {
        PathOf(Files[i], Path);
        SetFileAttributesW(Path, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(Path);
    }
    for (i = 0; i < _countof(Dirs); i++)
    {
        PathOf(Dirs[i], Path);
        RemoveDirectoryW(Path);
    }
}

/* The tree of the measurement, created in name order (the order a FAT directory lists too) */
static
BOOL
MakeFileTree(VOID)
{
    static PCWSTR Dirs[] = { L"", L"d1", L"d1\\d2" };
    static PCWSTR Files[] = { L"d1\\d2\\f3", L"d1\\f2" };
    WCHAR Path[MAX_PATH];
    HANDLE File;
    ULONG i;

    DeleteFileTree();
    for (i = 0; i < _countof(Dirs); i++)
    {
        PathOf(Dirs[i], Path);
        if (!CreateDirectoryW(Path, NULL))
            return FALSE;
    }
    for (i = 0; i < _countof(Files); i++)
    {
        PathOf(Files[i], Path);
        File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (File == INVALID_HANDLE_VALUE)
            return FALSE;
        CloseHandle(File);
    }
    PathOf(L"d3", Path);
    if (!CreateDirectoryW(Path, NULL))
        return FALSE;
    PathOf(L"d3\\f4", Path);
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(File);
    PathOf(L"f1", Path);
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(File);

    return SetSddl(L"f1", L"D:(A;;FA;;;BA)(A;;FA;;;SY)(A;;FR;;;LS)", FALSE) == ERROR_SUCCESS &&
           SetSddl(L"d1", L"D:(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)(A;OICI;FR;;;NS)", FALSE) == ERROR_SUCCESS &&
           SetSddl(L"d1\\d2\\f3", L"D:(A;;FA;;;BA)(A;;FA;;;SY)(A;;FR;;;LS)", FALSE) == ERROR_SUCCESS &&
           SetSddl(L"d3", L"D:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)", TRUE) == ERROR_SUCCESS;
}

static
VOID
DeleteKeyTree(VOID)
{
    static PCWSTR Keys[] = { L"\\a\\b", L"\\a", L"\\c", L"" };
    WCHAR Name[MAX_PATH];
    ULONG i;

    for (i = 0; i < _countof(Keys); i++)
    {
        StringCchPrintfW(Name, MAX_PATH, L"%s%s", TreeRoot + wcslen(L"CURRENT_USER\\"), Keys[i]);
        RegDeleteKeyW(HKEY_CURRENT_USER, Name);
    }
}

static
BOOL
MakeKeyTree(VOID)
{
    static PCWSTR Keys[] = { L"", L"\\a", L"\\a\\b", L"\\c" };
    WCHAR Name[MAX_PATH];
    HKEY Key;
    ULONG i;

    DeleteKeyTree();
    for (i = 0; i < _countof(Keys); i++)
    {
        StringCchPrintfW(Name, MAX_PATH, L"%s%s", TreeRoot + wcslen(L"CURRENT_USER\\"), Keys[i]);
        if (RegCreateKeyExW(HKEY_CURRENT_USER, Name, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL) != ERROR_SUCCESS)
            return FALSE;
        RegCloseKey(Key);
    }
    return SetSddl(L"a", L"D:(A;CI;KA;;;BA)(A;CI;KA;;;SY)(A;CI;KR;;;LS)", FALSE) == ERROR_SUCCESS &&
           SetSddl(L"c", L"D:P(A;CI;KA;;;BA)(A;CI;KA;;;SY)", TRUE) == ERROR_SUCCESS;
}

typedef struct _NODE_STATE
{
    BOOL Read;
    BOOL Protected;
    ULONG Explicit;         /* explicit ACEs */
    BOOL InheritedUsers;    /* an inherited ACE for BUILTIN\Users */
    BOOL ExplicitLs;        /* an explicit ACE for LOCAL SERVICE */
    BOOL ExplicitNs;        /* an explicit ACE for NETWORK SERVICE */
    BOOL OnlyBaSyInherited; /* every inherited ACE is for BA or SY */
    BOOL ExplicitUsers;     /* an explicit access-allowed ACE for BUILTIN\Users */
    BOOL FirstExplicitDeny; /* the first ACE is an explicit access-denied ACE */
    BYTE Owner[SECURITY_MAX_SID_SIZE];
} NODE_STATE;

static
VOID
ReadNode(PCWSTR Relative, NODE_STATE *State)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    BYTE Users[SECURITY_MAX_SID_SIZE], Ls[SECURITY_MAX_SID_SIZE], Ns[SECURITY_MAX_SID_SIZE];
    BYTE Ba[SECURITY_MAX_SID_SIZE], Sy[SECURITY_MAX_SID_SIZE];
    WCHAR Path[MAX_PATH];
    PSID Owner = NULL;
    PACL Dacl = NULL;
    ACCESS_ALLOWED_ACE *Ace;
    DWORD Revision, Size, i;

    ZeroMemory(State, sizeof(*State));
    Size = sizeof(Users); CreateWellKnownSid(WinBuiltinUsersSid, NULL, Users, &Size);
    Size = sizeof(Ls); CreateWellKnownSid(WinLocalServiceSid, NULL, Ls, &Size);
    Size = sizeof(Ns); CreateWellKnownSid(WinNetworkServiceSid, NULL, Ns, &Size);
    Size = sizeof(Ba); CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Ba, &Size);
    Size = sizeof(Sy); CreateWellKnownSid(WinLocalSystemSid, NULL, Sy, &Size);
    PathOf(Relative, Path);
    if (GetNamedSecurityInfoW(Path, IsKey ? SE_REGISTRY_KEY : SE_FILE_OBJECT,
                              OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                              &Owner, NULL, &Dacl, NULL, &Sd) != ERROR_SUCCESS)
        return;
    State->Read = TRUE;
    GetSecurityDescriptorControl(Sd, &Control, &Revision);
    State->Protected = (Control & SE_DACL_PROTECTED) != 0;
    if (Owner)
        CopySid(sizeof(State->Owner), State->Owner, Owner);
    State->OnlyBaSyInherited = TRUE;
    for (i = 0; Dacl && i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            continue;
        if (i == 0 && Ace->Header.AceType == ACCESS_DENIED_ACE_TYPE && !(Ace->Header.AceFlags & INHERITED_ACE))
            State->FirstExplicitDeny = TRUE;
        if (!(Ace->Header.AceFlags & INHERITED_ACE))
        {
            State->Explicit++;
            if (Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && EqualSid((PSID)&Ace->SidStart, Users))
                State->ExplicitUsers = TRUE;
            if (EqualSid((PSID)&Ace->SidStart, Ls))
                State->ExplicitLs = TRUE;
            if (EqualSid((PSID)&Ace->SidStart, Ns))
                State->ExplicitNs = TRUE;
            continue;
        }
        if (EqualSid((PSID)&Ace->SidStart, Users))
            State->InheritedUsers = TRUE;
        if (!EqualSid((PSID)&Ace->SidStart, Ba) && !EqualSid((PSID)&Ace->SidStart, Sy))
            State->OnlyBaSyInherited = FALSE;
    }
    LocalFree(Sd);
}

static
DWORD
CallTree(PCWSTR Relative, SECURITY_INFORMATION Info, PCWSTR Sddl, PSID Owner, DWORD Action, BOOL WithProgress,
         PROG_INVOKE_SETTING Invoke)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    WCHAR Path[MAX_PATH];
    BOOL Present, Defaulted;
    PACL Dacl = NULL;
    DWORD Ret;

    if (Sddl)
    {
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, NULL))
            return GetLastError();
        GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted);
    }
    PathOf(Relative, Path);
    CallCount = 0;
    Ret = pTree(Path, IsKey ? SE_REGISTRY_KEY : SE_FILE_OBJECT, Info, Owner, NULL, Dacl, NULL, Action,
                WithProgress ? Progress : NULL, Invoke, &ArgsMarker);
    LocalFree(Sd);
    return Ret;
}

/* The calls as "name set" lines relative to the root ("" is the root), checked against Expected */
static
VOID
CheckCalls(PCSTR Row, PCWSTR const *Expected, ULONG Count)
{
    WCHAR Path[MAX_PATH], Want[MAX_PATH];
    ULONG i;

    ok(CallCount == Count, "%s: %lu progress calls, expected %lu\n", Row, CallCount, Count);
    for (i = 0; i < Count && i < CallCount && i < _countof(Calls); i++)
    {
        /* Expected[i]: "T relative" or "F relative" */
        PathOf(Expected[i] + 2, Path);
        StringCchCopyW(Want, MAX_PATH, Path);
        ok(!_wcsicmp(Calls[i].Name, Want), "%s: call %lu named %ls, expected %ls\n", Row, i, Calls[i].Name, Want);
        ok(Calls[i].Set == (Expected[i][0] == L'T'), "%s: call %lu (%ls) SecuritySet %d\n", Row, i, Calls[i].Name, Calls[i].Set);
        ok(Calls[i].Status == ERROR_SUCCESS, "%s: call %lu Status %lu\n", Row, i, Calls[i].Status);
        ok(Calls[i].Invoke == ProgressInvokeEveryObject, "%s: call %lu setting %d\n", Row, i, Calls[i].Invoke);
        ok(Calls[i].Args == &ArgsMarker, "%s: call %lu Args %p\n", Row, i, Calls[i].Args);
    }
}

static
VOID
TestFiles(VOID)
{
    static PCWSTR Order[] = { L"T d1\\d2\\f3", L"T d1\\d2", L"F d1\\f2", L"T d1\\f2", L"T d1", L"F d3", L"T d3\\f4",
                              L"T d3", L"F f1", L"T f1", L"T " };
    static const DWORD Actions[] = { TREE_SEC_INFO_SET, TREE_SEC_INFO_RESET, TREE_SEC_INFO_RESET_KEEP_EXPLICIT, 0, 4 };
    static PCWSTR Nodes[] = { L"d1", L"d1\\d2", L"d1\\d2\\f3", L"d1\\f2", L"d3", L"d3\\f4", L"f1" };
    PCWSTR NewDacl = L"D:(A;OICI;FR;;;BU)(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)";
    NODE_STATE F1, D1, F3, D3, State, Before;
    BYTE OwnerBuffer[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)];
    PTOKEN_USER User = (PTOKEN_USER)OwnerBuffer;
    PSID NewOwner;
    BYTE Ba[SECURITY_MAX_SID_SIZE];
    HANDLE Token;
    CHAR Row[64];
    DWORD Ret, Size;
    ULONG a, i;
    BOOL Keep;

    IsKey = FALSE;
    for (a = 0; a < _countof(Actions); a++)
    {
        StringCbPrintfA(Row, sizeof(Row), "files, action %lu", Actions[a]);
        if (!MakeFileTree())
        {
            skip("%s: could not make the tree: %lu\n", Row, GetLastError());
            DeleteFileTree();
            return;
        }
        Ret = CallTree(L"", DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NewDacl, NULL,
                       Actions[a], TRUE, ProgressInvokeEveryObject);
        ok(Ret == ERROR_SUCCESS, "%s: result %lu\n", Row, Ret);
        CheckCalls(Row, Order, _countof(Order));

        Keep = Actions[a] != TREE_SEC_INFO_RESET;
        for (i = 0; i < _countof(Nodes); i++)
        {
            ReadNode(Nodes[i], &State);
            ok(State.Read && State.InheritedUsers, "%s: %ls has no inherited Users ACE\n", Row, Nodes[i]);
            ok(!State.Protected, "%s: %ls is protected\n", Row, Nodes[i]);
        }
        ReadNode(L"f1", &F1);
        ReadNode(L"d1", &D1);
        ReadNode(L"d1\\d2\\f3", &F3);
        ReadNode(L"d3", &D3);
        if (Keep)
        {
            ok(F1.ExplicitLs, "%s: f1 lost its explicit ACE\n", Row);
            ok(D1.ExplicitNs, "%s: d1 lost its explicit ACE\n", Row);
            ok(F3.ExplicitLs, "%s: f3 lost its explicit ACE\n", Row);
            ok(D3.Explicit != 0, "%s: d3 lost its explicit ACEs\n", Row);
        }
        else
        {
            ok(F1.Explicit == 0, "%s: f1 kept %lu explicit ACEs\n", Row, F1.Explicit);
            ok(D1.Explicit == 0, "%s: d1 kept %lu explicit ACEs\n", Row, D1.Explicit);
            ok(F3.Explicit == 0, "%s: f3 kept %lu explicit ACEs\n", Row, F3.Explicit);
            ok(D3.Explicit == 0, "%s: d3 kept %lu explicit ACEs\n", Row, D3.Explicit);
        }
        ReadNode(L"", &State);
        ok(!State.Protected && State.Explicit != 0, "%s: the root is protected (%d) or has no explicit ACE\n", Row, State.Protected);
    }

    /* A protected root: the descendants inherit only what it passes on; no call with ProgressInvokeNever */
    if (MakeFileTree())
    {
        Ret = CallTree(L"", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                       L"D:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)", NULL, TREE_SEC_INFO_SET, TRUE, ProgressInvokeNever);
        ok(Ret == ERROR_SUCCESS, "protected root: result %lu\n", Ret);
        ok(CallCount == 0, "protected root, ProgressInvokeNever: %lu calls\n", CallCount);
        ReadNode(L"", &State);
        ok(State.Protected, "protected root: the root is not protected\n");
        ReadNode(L"f1", &F1);
        ok(F1.ExplicitLs && F1.OnlyBaSyInherited, "protected root: f1 explicit LS %d, inherited only BA/SY %d\n",
           F1.ExplicitLs, F1.OnlyBaSyInherited);
        ReadNode(L"d3", &D3);
        ok(!D3.Protected && D3.Explicit != 0, "protected root: d3 protected %d, explicit %lu\n", D3.Protected, D3.Explicit);
    }

    /* No progress function, ProgressInvokeEveryObject; ProgressInvokeOnError without an error */
    if (MakeFileTree())
    {
        ok(CallTree(L"", DACL_SECURITY_INFORMATION, NewDacl, NULL, TREE_SEC_INFO_SET, FALSE, ProgressInvokeEveryObject) ==
           ERROR_SUCCESS, "no progress function: failed\n");
        ok(CallTree(L"", DACL_SECURITY_INFORMATION, NewDacl, NULL, TREE_SEC_INFO_SET, TRUE, ProgressInvokeOnError) ==
           ERROR_SUCCESS, "ProgressInvokeOnError: failed\n");
        ok(CallCount == 0, "ProgressInvokeOnError without an error: %lu calls\n", CallCount);
    }

    /* The owner goes to every descendant; DACLs and protection stay */
    if (MakeFileTree() && OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        ok(GetTokenInformation(Token, TokenUser, User, sizeof(OwnerBuffer), &Size), "GetTokenInformation failed\n");
        CloseHandle(Token);
        Size = sizeof(Ba);
        CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Ba, &Size);
        ReadNode(L"d1", &Before);
        NewOwner = EqualSid((PSID)Before.Owner, User->User.Sid) ? (PSID)Ba : User->User.Sid;
        Ret = CallTree(L"", OWNER_SECURITY_INFORMATION, NULL, NewOwner, TREE_SEC_INFO_SET, TRUE, ProgressInvokeEveryObject);
        ok(Ret == ERROR_SUCCESS, "owner: result %lu\n", Ret);
        CheckCalls("owner", Order, _countof(Order));
        for (i = 0; i < _countof(Nodes); i++)
        {
            ReadNode(Nodes[i], &State);
            ok(State.Read && EqualSid((PSID)State.Owner, NewOwner), "owner: %ls has another owner\n", Nodes[i]);
        }
        ReadNode(L"d3", &D3);
        ok(D3.Protected, "owner: d3 is no longer protected\n");
        ReadNode(L"d1", &D1);
        ok(D1.ExplicitNs && D1.Explicit == Before.Explicit && D1.InheritedUsers == Before.InheritedUsers &&
           D1.OnlyBaSyInherited == Before.OnlyBaSyInherited, "owner: the DACL of d1 changed\n");
    }

    /* A root that does not exist */
    DeleteFileTree();
    Ret = CallTree(L"", DACL_SECURITY_INFORMATION, NewDacl, NULL, TREE_SEC_INFO_SET, TRUE, ProgressInvokeEveryObject);
    ok(Ret == ERROR_FILE_NOT_FOUND, "missing root: result %lu\n", Ret);
    ok(CallCount == 1, "missing root: %lu calls\n", CallCount);
    if (CallCount >= 1)
    {
        ok(!_wcsicmp(Calls[0].Name, TreeRoot) && Calls[0].Status == ERROR_FILE_NOT_FOUND && !Calls[0].Set,
           "missing root: call %ls, status %lu, set %d\n", Calls[0].Name, Calls[0].Status, Calls[0].Set);
    }
}

static
VOID
TestKeys(VOID)
{
    static PCWSTR Order[] = { L"T a\\b", L"T a", L"F c", L"T c", L"T " };
    PCWSTR NewDacl = L"D:(A;CI;KR;;;BU)(A;CI;KA;;;BA)(A;CI;KA;;;SY)";
    NODE_STATE A, B, C;
    DWORD Ret;

    IsKey = TRUE;
    if (!MakeKeyTree())
    {
        skip("Could not make the key tree\n");
        DeleteKeyTree();
        return;
    }
    Ret = CallTree(L"", DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NewDacl, NULL,
                   TREE_SEC_INFO_SET, TRUE, ProgressInvokeEveryObject);
    ok(Ret == ERROR_SUCCESS, "keys, SET: result %lu\n", Ret);
    CheckCalls("keys, SET", Order, _countof(Order));
    ReadNode(L"a", &A);
    ReadNode(L"a\\b", &B);
    ReadNode(L"c", &C);
    ok(A.ExplicitLs && A.InheritedUsers, "keys, SET: a explicit LS %d, inherited Users %d\n", A.ExplicitLs, A.InheritedUsers);
    ok(B.InheritedUsers, "keys, SET: a\\b has no inherited Users ACE\n");
    ok(!C.Protected && C.InheritedUsers && C.Explicit != 0, "keys, SET: c protected %d, inherited Users %d, explicit %lu\n",
       C.Protected, C.InheritedUsers, C.Explicit);

    if (MakeKeyTree())
    {
        Ret = CallTree(L"", DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NewDacl, NULL,
                       TREE_SEC_INFO_RESET, TRUE, ProgressInvokeEveryObject);
        ok(Ret == ERROR_SUCCESS, "keys, RESET: result %lu\n", Ret);
        CheckCalls("keys, RESET", Order, _countof(Order));
        ReadNode(L"a", &A);
        ReadNode(L"c", &C);
        ok(A.Explicit == 0 && A.InheritedUsers, "keys, RESET: a explicit %lu, inherited Users %d\n", A.Explicit, A.InheritedUsers);
        ok(!C.Protected && C.Explicit == 0, "keys, RESET: c protected %d, explicit %lu\n", C.Protected, C.Explicit);
    }
    DeleteKeyTree();
}

/*
 * Second measurement: g1 has an explicit ACE equal to one the new DACL passes on, g2 an explicit deny ACE.
 * TREE_SEC_INFO_SET, TREE_SEC_INFO_RESET_KEEP_EXPLICIT and TreeResetNamedSecurityInfoW(KeepExplicit TRUE) give the same:
 * the explicit ACEs stay in front (the deny first), the equal inherited ACE is added behind them (not merged);
 * TREE_SEC_INFO_RESET and TreeResetNamedSecurityInfoW(KeepExplicit FALSE): no explicit ACE is left.
 */
typedef DWORD (WINAPI *FN_TRNSIW)(PWSTR, SE_OBJECT_TYPE, SECURITY_INFORMATION, PSID, PSID, PACL, PACL, BOOL,
                                  FN_PROGRESSW, PROG_INVOKE_SETTING, PVOID);

static
VOID
DeleteResetTree(VOID)
{
    WCHAR Path[MAX_PATH];

    PathOf(L"g1", Path);
    DeleteFileW(Path);
    PathOf(L"g2", Path);
    DeleteFileW(Path);
    PathOf(L"", Path);
    RemoveDirectoryW(Path);
}

static
BOOL
MakeResetTree(VOID)
{
    WCHAR Path[MAX_PATH];
    HANDLE File;

    DeleteResetTree();
    PathOf(L"", Path);
    if (!CreateDirectoryW(Path, NULL))
        return FALSE;
    PathOf(L"g1", Path);
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(File);
    PathOf(L"g2", Path);
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(File);
    return SetSddl(L"g1", L"D:(A;;FR;;;BU)(A;;FA;;;BA)(A;;FA;;;SY)", FALSE) == ERROR_SUCCESS &&
           SetSddl(L"g2", L"D:(D;;FW;;;BU)(A;;FA;;;BA)(A;;FA;;;SY)", FALSE) == ERROR_SUCCESS;
}

static
VOID
TestReset(VOID)
{
    FN_TRNSIW pReset = (FN_TRNSIW)GetProcAddress(GetModuleHandleW(L"advapi32.dll"), "TreeResetNamedSecurityInfoW");
    PCWSTR NewDacl = L"D:(A;OICI;FR;;;BU)(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)";
    PSECURITY_DESCRIPTOR Sd = NULL;
    BOOL Present, Defaulted, Keep;
    PACL Dacl = NULL;
    NODE_STATE G1, G2;
    CHAR Row[64];
    DWORD Ret;
    ULONG Mode;

    IsKey = FALSE;
    ok(pReset != NULL, "TreeResetNamedSecurityInfoW is not exported\n");
    if (!pReset || !ConvertStringSecurityDescriptorToSecurityDescriptorW(NewDacl, SDDL_REVISION_1, &Sd, NULL))
        return;
    GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted);

    /* 0, 1, 2: TreeSet SET, RESET_KEEP_EXPLICIT, RESET; 3, 4: TreeReset KeepExplicit TRUE, FALSE */
    for (Mode = 0; Mode < 5; Mode++)
    {
        StringCbPrintfA(Row, sizeof(Row), "reset rows, mode %lu", Mode);
        if (!MakeResetTree())
        {
            skip("%s: could not make the tree: %lu\n", Row, GetLastError());
            break;
        }
        if (Mode < 3)
        {
            static const DWORD Actions[] = { TREE_SEC_INFO_SET, TREE_SEC_INFO_RESET_KEEP_EXPLICIT, TREE_SEC_INFO_RESET };
            Ret = pTree(TreeRoot, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL,
                        Dacl, NULL, Actions[Mode], NULL, ProgressInvokeNever, NULL);
            Keep = Mode != 2;
        }
        else
        {
            Ret = pReset(TreeRoot, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL,
                         Dacl, NULL, Mode == 3, NULL, ProgressInvokeNever, NULL);
            Keep = Mode == 3;
        }
        ok(Ret == ERROR_SUCCESS, "%s: result %lu\n", Row, Ret);
        ReadNode(L"g1", &G1);
        ReadNode(L"g2", &G2);
        ok(G1.InheritedUsers && G2.InheritedUsers, "%s: inherited Users ACE g1 %d g2 %d\n", Row, G1.InheritedUsers, G2.InheritedUsers);
        if (Keep)
        {
            ok(G1.ExplicitUsers, "%s: g1 lost its explicit Users ACE (it must stay next to the equal inherited one)\n", Row);
            ok(G2.FirstExplicitDeny, "%s: the explicit deny ACE of g2 is not first\n", Row);
        }
        else
        {
            ok(G1.Explicit == 0 && G2.Explicit == 0, "%s: explicit ACEs left: g1 %lu, g2 %lu\n", Row, G1.Explicit, G2.Explicit);
        }
    }
    DeleteResetTree();
    LocalFree(Sd);
}

/* What the progress function writes to its setting (measured on Windows 10 19045 with a tree of the same shape) */
static
VOID
TestProgressActions(VOID)
{
    static PCWSTR Order[] = { L"T d1\\d2\\f3", L"T d1\\d2", L"F d1\\f2", L"T d1\\f2", L"T d1", L"F d3", L"T d3\\f4",
                              L"T d3", L"F f1", L"T f1", L"T " };
    static PCWSTR Retried[] = { L"T d1\\d2\\f3", L"T d1\\d2", L"T d1\\d2\\f3", L"T d1\\d2", L"F d1\\f2", L"T d1\\f2",
                                L"T d1", L"F d3", L"T d3\\f4", L"T d3", L"F f1", L"T f1", L"T " };
    PCWSTR NewDacl = L"D:(A;OICI;FR;;;BU)(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)";
    NODE_STATE State;
    DWORD Ret;

    IsKey = FALSE;

    /* Cancel at the third call (before d1\f2 is handled): the objects handled so far stay changed, the rest not */
    if (MakeFileTree())
    {
        WriteAt = 2;
        WriteSetting = ProgressCancelOperation;
        Ret = CallTree(L"", DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NewDacl, NULL,
                       TREE_SEC_INFO_SET, TRUE, ProgressInvokeEveryObject);
        WriteAt = ~0u;
        ok(Ret == ERROR_ACCESS_DENIED, "cancel: result %lu\n", Ret);
        ok(CallCount == 3, "cancel: %lu calls\n", CallCount);
        ReadNode(L"d1", &State);
        ok(State.InheritedUsers, "cancel: d1 (set before its subtree) has no inherited Users ACE\n");
        ReadNode(L"d1\\d2\\f3", &State);
        ok(State.InheritedUsers, "cancel: f3 has no inherited Users ACE\n");
        /* On Windows the objects not yet handled keep their security; here the set of the root has gone down the
           whole tree already (SetNamedSecurityInfoW propagates by itself), so nothing is asserted about them. */
    }

    /* ProgressInvokeNever at the second call: no more calls, not the root's either; the walk goes on */
    if (MakeFileTree())
    {
        WriteAt = 1;
        WriteSetting = ProgressInvokeNever;
        Ret = CallTree(L"", DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NewDacl, NULL,
                       TREE_SEC_INFO_SET, TRUE, ProgressInvokeEveryObject);
        WriteAt = ~0u;
        ok(Ret == ERROR_SUCCESS, "never: result %lu\n", Ret);
        ok(CallCount == 2, "never: %lu calls\n", CallCount);
        ReadNode(L"d1\\f2", &State);
        ok(State.InheritedUsers, "never: f2 not changed\n");
        ReadNode(L"f1", &State);
        ok(State.InheritedUsers, "never: f1 not changed\n");
    }

    /* ProgressRetryOperation once at the second call: d1\d2 is done again with its subtree */
    if (MakeFileTree())
    {
        WriteAt = 1;
        WriteSetting = ProgressRetryOperation;
        Ret = CallTree(L"", DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NewDacl, NULL,
                       TREE_SEC_INFO_SET, TRUE, ProgressInvokeEveryObject);
        WriteAt = ~0u;
        ok(Ret == ERROR_SUCCESS, "retry: result %lu\n", Ret);
        CheckCalls("retry", Retried, _countof(Retried));
        ReadNode(L"f1", &State);
        ok(State.InheritedUsers, "retry: f1 not changed\n");
    }

    /* An object that cannot be opened for the change gets one call, with the error and SecuritySet FALSE (measured
       with a file that denies WRITE_DAC to everyone and has OWNER RIGHTS without it; there is no call before it, and the walk goes on) */
    if (MakeFileTree())
    {
        SetSddl(L"f1", L"D:(D;;WD;;;WD)(A;;0x1200a9;;;OW)(A;;0x1200a9;;;BA)(A;;FA;;;SY)", FALSE);
        Ret = CallTree(L"", DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NewDacl, NULL,
                       TREE_SEC_INFO_SET, TRUE, ProgressInvokeEveryObject);
        ok(Ret == ERROR_SUCCESS, "denied: result %lu\n", Ret);
        ok(CallCount == _countof(Order) - 1, "denied: %lu calls\n", CallCount);
        if (CallCount == _countof(Order) - 1)
        {
            WCHAR Path[MAX_PATH];

            PathOf(L"f1", Path);
            ok(!_wcsicmp(Calls[CallCount - 2].Name, Path) && Calls[CallCount - 2].Status == ERROR_ACCESS_DENIED &&
               !Calls[CallCount - 2].Set, "denied: call %ls status %lu set %d\n", Calls[CallCount - 2].Name,
               Calls[CallCount - 2].Status, Calls[CallCount - 2].Set);
            ok(_wcsicmp(Calls[CallCount - 3].Name, Path) != 0, "denied: a call before the one with the error\n");
        }
        ReadNode(L"d3", &State);
        ok(State.InheritedUsers, "denied: d3 not changed\n");
    }

    /* The same without writing anything */
    if (MakeFileTree())
    {
        Ret = CallTree(L"", DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NewDacl, NULL,
                       TREE_SEC_INFO_SET, TRUE, ProgressInvokeEveryObject);
        ok(Ret == ERROR_SUCCESS, "plain: result %lu\n", Ret);
        CheckCalls("plain", Order, _countof(Order));
    }
    DeleteFileTree();
}

START_TEST(TreeSetNamedSecurityInfo)
{
    WCHAR Temp[MAX_PATH];

    pTree = (FN_TSNIW)GetProcAddress(GetModuleHandleW(L"advapi32.dll"), "TreeSetNamedSecurityInfoW");
    ok(pTree != NULL, "TreeSetNamedSecurityInfoW is not exported\n");
    if (!pTree)
        return;

    GetTempPathW(_countof(Temp), Temp);
    StringCchPrintfW(TreeRoot, _countof(TreeRoot), L"%sTreeSetNsi.%lu", Temp, GetCurrentProcessId());
    TestFiles();
    DeleteFileTree();
    TestProgressActions();
    TestReset();

    StringCchPrintfW(TreeRoot, _countof(TreeRoot), L"CURRENT_USER\\Software\\TreeSetNsi.%lu", GetCurrentProcessId());
    TestKeys();
}
