/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for NtCreateLowBoxToken and the AppContainer token information classes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * From the documented contract (CreateAppContainerToken, NtCreateLowBoxToken, TOKEN_INFORMATION_CLASS):
 *  - the new token is a copy of the existing one that belongs to the AppContainer of the package SID:
 *    TokenIsAppContainer 1, TokenAppContainerSid a TOKEN_APPCONTAINER_INFORMATION whose pointer points at a copy of
 *    the package SID that follows it, TokenAppContainerNumber not 0, TokenCapabilities the capabilities with their
 *    attributes, low integrity; the existing token is unchanged.
 *  - a token that is no lowbox token reports 0, a NULL SID, number 0 and no capabilities (measured before, see
 *    NtTokenQueryParity).
 *  - the token keeps the objects of the handles passed with it: a named object whose last handle is closed stays
 *    reachable by name while the token lives.
 * Measured on Windows (a lowbox token made from an elevated administrator's token):
 *  - of the privileges only SeChangeNotifyPrivilege and SeIncreaseWorkingSetPrivilege are left, as far as the source
 *    has them and with its attributes (also a source with few privileges, or with SeChangeNotifyPrivilege disabled
 *    or deleted); the groups, all of them with their attributes, are kept, the integrity level becomes Low and
 *    TokenElevation stays 1.
 *  - a capability is S-1-15-3 and one to fourteen more sub-authorities of any value; S-1-15-3 alone, other
 *    authorities (S-1-5-32-544, S-1-5-21-..., S-1-1-0, S-1-16-4096), S-1-15-1-1, S-1-15-4-1, package SIDs
 *    S-1-15-2-..., the same capability twice (whatever the attributes) and any attribute bit outside 0xE000007F
 *    (so also 0xFFFFFFFF) are STATUS_INVALID_PARAMETER; other attributes are kept as passed.
 *  - an impersonation token at SecurityAnonymous or SecurityIdentification is STATUS_BAD_IMPERSONATION_LEVEL as the
 *    source; the new token is always a primary token.
 *  - a process whose token is a lowbox token gets STATUS_ACCESS_DENIED for NtCreateLowBoxToken on its own token,
 *    on a duplicate of it and on a token that is no lowbox token handed to it, also while it impersonates one, for
 *    its own package and another one, with and without a capability; the package SID, the pointers and the source
 *    handle are checked before, the capabilities after. A lowbox token is no source for any caller, and a thread
 *    that impersonates a lowbox token is refused too.
 * Not measured on Windows, checked as this implementation answers: a SID that is no package SID, more than 64
 * handles and more than 0x1000 capabilities are STATUS_INVALID_PARAMETER, an invalid handle in the array is STATUS_INVALID_HANDLE, the AppContainer
 * number is the same for the same package and differs between packages; a lowbox process (which holds no
 * SeImpersonatePrivilege) that impersonates a token of a higher integrity level gets an identification-level copy;
 * a lowbox process is refused for a child package of its own (once seen accepted on Windows).
 * Runs as a native and as a WoW64 (32-bit) process.
 */

#include "precomp.h"

typedef NTSTATUS (NTAPI *PFN_CreateLowBox)(PHANDLE, HANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PSID, ULONG,
                                           PSID_AND_ATTRIBUTES, ULONG, HANDLE *);

#define TokenIsAppContainer_     ((TOKEN_INFORMATION_CLASS)29)
#define TokenCapabilities_       ((TOKEN_INFORMATION_CLASS)30)
#define TokenAppContainerSid_    ((TOKEN_INFORMATION_CLASS)31)
#define TokenAppContainerNumber_ ((TOKEN_INFORMATION_CLASS)32)

static PFN_CreateLowBox pNtCreateLowBoxToken;

/* S-1-15-2-1-2-3-4-5-6-7 and S-1-15-2-11-12-13-14-15-16-17 (packages), S-1-15-3-1 and S-1-15-3-3 (capabilities) */
static struct { UCHAR Revision, Count, Authority[6]; ULONG Sub[8]; } Package1 =
    { 1, 8, { 0, 0, 0, 0, 0, 15 }, { 2, 1, 2, 3, 4, 5, 6, 7 } };
static struct { UCHAR Revision, Count, Authority[6]; ULONG Sub[8]; } Package2 =
    { 1, 8, { 0, 0, 0, 0, 0, 15 }, { 2, 11, 12, 13, 14, 15, 16, 17 } };
typedef struct { UCHAR Revision, Count, Authority[6]; ULONG Sub[2]; } CAPABILITY_SID;
static CAPABILITY_SID Capability1 =
    { 1, 2, { 0, 0, 0, 0, 0, 15 }, { 3, 1 } };
static struct { UCHAR Revision, Count, Authority[6]; ULONG Sub[2]; } Capability2 =
    { 1, 2, { 0, 0, 0, 0, 0, 15 }, { 3, 3 } };
static struct { UCHAR Revision, Count, Authority[6]; ULONG Sub[1]; } Everyone =
    { 1, 1, { 0, 0, 0, 0, 0, 1 }, { 0 } };

static HANDLE OpenOwnToken(ACCESS_MASK Access)
{
    HANDLE Token = NULL;
    NTSTATUS Status = NtOpenProcessToken(NtCurrentProcess(), Access, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    return Token;
}

static ULONG QueryUlong(HANDLE Token, TOKEN_INFORMATION_CLASS Class)
{
    ULONG Value = 0xDEADBEEF, Length = 0;
    NTSTATUS Status = NtQueryInformationToken(Token, Class, &Value, sizeof(Value), &Length);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Length, sizeof(ULONG));
    return Value;
}

static ULONG QueryIntegrity(HANDLE Token)
{
    UCHAR Buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buffer;
    ULONG Length;
    NTSTATUS Status = NtQueryInformationToken(Token, TokenIntegrityLevel, Buffer, sizeof(Buffer), &Length);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status)) return 0;
    return *RtlSubAuthoritySid(Label->Label.Sid, 0);
}

/* What a token that is not an AppContainer's reports */
static void CheckNotAppContainer(HANDLE Token)
{
    PVOID Pointer = (PVOID)(ULONG_PTR)0xDEADBEEF;
    TOKEN_GROUPS Groups;
    ULONG Length = 0;
    NTSTATUS Status;

    ok_long(QueryUlong(Token, TokenIsAppContainer_), 0);
    ok_long(QueryUlong(Token, TokenAppContainerNumber_), 0);
    Status = NtQueryInformationToken(Token, TokenAppContainerSid_, &Pointer, sizeof(Pointer), &Length);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Length, sizeof(PVOID));
    ok(Pointer == NULL, "AppContainer SID pointer %p\n", Pointer);
    Groups.GroupCount = 0xDEADBEEF;
    Status = NtQueryInformationToken(Token, TokenCapabilities_, &Groups, sizeof(Groups), &Length);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Groups.GroupCount, 0);
}

static NTSTATUS CreateLowBox(HANDLE Existing, PSID Package, ULONG CapabilityCount, PSID_AND_ATTRIBUTES Capabilities,
                             ULONG HandleCount, HANDLE *Handles, PHANDLE Token)
{
    *Token = (HANDLE)(ULONG_PTR)0xDEADBEEF;
    return pNtCreateLowBoxToken(Token, Existing, TOKEN_ALL_ACCESS, NULL, Package, CapabilityCount, Capabilities,
                                HandleCount, Handles);
}

static void TestParameters(void)
{
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), QueryOnly = OpenOwnToken(TOKEN_QUERY), Token;
    HANDLE Many[65], Bad = (HANDLE)(ULONG_PTR)0x7FFC;
    SID_AND_ATTRIBUTES Capability, *Capabilities;
    CAPABILITY_SID *ManySids;
    UCHAR BadSid[sizeof(Package1)];
    NTSTATUS Status;
    ULONG i;

    /* No package SID, or a SID that is no package SID */
    Status = CreateLowBox(Existing, NULL, 0, NULL, 0, NULL, &Token);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CreateLowBox(Existing, &Everyone, 0, NULL, 0, NULL, &Token);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CreateLowBox(Existing, &Capability1, 0, NULL, 0, NULL, &Token);
    ok_hex(Status, STATUS_INVALID_PARAMETER);

    /* A malformed SID: revision 2 */
    memcpy(BadSid, &Package1, sizeof(BadSid));
    BadSid[0] = 2;
    Status = CreateLowBox(Existing, BadSid, 0, NULL, 0, NULL, &Token);
    ok_hex(Status, STATUS_INVALID_SID);

    /* Bad pointers */
    Status = CreateLowBox(Existing, (PSID)(ULONG_PTR)0x10, 0, NULL, 0, NULL, &Token);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);
    Status = pNtCreateLowBoxToken((PHANDLE)(ULONG_PTR)0x10, Existing, TOKEN_ALL_ACCESS, NULL, &Package1, 0, NULL, 0, NULL);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);
    Status = CreateLowBox(Existing, &Package1, 1, (PSID_AND_ATTRIBUTES)(ULONG_PTR)0x10, 0, NULL, &Token);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);
    Capability.Sid = (PSID)(ULONG_PTR)0x10;
    Capability.Attributes = SE_GROUP_ENABLED;
    Status = CreateLowBox(Existing, &Package1, 1, &Capability, 0, NULL, &Token);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);
    Status = CreateLowBox(Existing, &Package1, 0, NULL, 1, (HANDLE *)(ULONG_PTR)0x10, &Token);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);

    /* A malformed capability */
    Capability.Sid = BadSid;
    Status = CreateLowBox(Existing, &Package1, 1, &Capability, 0, NULL, &Token);
    ok_hex(Status, STATUS_INVALID_SID);

    /* Capability count: SE_MAXIMUM_GROUP_LIMIT (0x1000) is accepted, one more is not. The array is real in both
       cases, so that the WoW64 thunk, which reads it before the kernel sees the count, treats them alike. The
       capabilities differ from each other (S-1-15-3-1 to S-1-15-3-0x1001): the same one twice is refused. */
    Capabilities = HeapAlloc(GetProcessHeap(), 0, 0x1001 * sizeof(*Capabilities));
    ManySids = HeapAlloc(GetProcessHeap(), 0, 0x1001 * sizeof(*ManySids));
    ok(Capabilities != NULL && ManySids != NULL, "HeapAlloc failed\n");
    if (Capabilities && ManySids)
    {
        for (i = 0; i < 0x1001; i++)
        {
            ManySids[i] = Capability1;
            ManySids[i].Sub[1] = i + 1;
            Capabilities[i].Sid = &ManySids[i];
            Capabilities[i].Attributes = SE_GROUP_ENABLED;
        }
        Status = CreateLowBox(Existing, &Package1, 0x1001, Capabilities, 0, NULL, &Token);
        ok_hex(Status, STATUS_INVALID_PARAMETER);
        if (NT_SUCCESS(Status)) NtClose(Token);
        Status = CreateLowBox(Existing, &Package1, 0x1000, Capabilities, 0, NULL, &Token);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            ok_long(QueryUlong(Token, TokenIsAppContainer_), 1);
            NtClose(Token);
        }
    }
    if (Capabilities) HeapFree(GetProcessHeap(), 0, Capabilities);
    if (ManySids) HeapFree(GetProcessHeap(), 0, ManySids);

    /* The existing token: invalid, no token, no TOKEN_DUPLICATE */
    Status = CreateLowBox(NULL, &Package1, 0, NULL, 0, NULL, &Token);
    ok_hex(Status, STATUS_INVALID_HANDLE);
    Status = CreateLowBox(NtCurrentProcess(), &Package1, 0, NULL, 0, NULL, &Token);
    ok_hex(Status, STATUS_OBJECT_TYPE_MISMATCH);
    Status = CreateLowBox(QueryOnly, &Package1, 0, NULL, 0, NULL, &Token);
    ok_hex(Status, STATUS_ACCESS_DENIED);

    /* Handles: too many, an invalid one */
    for (i = 0; i < RTL_NUMBER_OF(Many); i++) Many[i] = Existing;
    Status = CreateLowBox(Existing, &Package1, 0, NULL, RTL_NUMBER_OF(Many), Many, &Token);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CreateLowBox(Existing, &Package1, 0, NULL, 1, &Bad, &Token);
    ok_hex(Status, STATUS_INVALID_HANDLE);

    /* 64 handles are accepted */
    Status = CreateLowBox(Existing, &Package1, 0, NULL, 64, Many, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status)) NtClose(Token);

    NtClose(QueryOnly);
    NtClose(Existing);
}

static void TestRoundTrip(void)
{
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), Token, Token2, Token3, Duplicate;
    SID_AND_ATTRIBUTES Capabilities[2];
    UCHAR Buffer[512];
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)Buffer;
    struct { PSID TokenAppContainer; } *AcInfo = (PVOID)Buffer; /* TOKEN_APPCONTAINER_INFORMATION */
    OBJECT_ATTRIBUTES Attributes;
    TOKEN_TYPE Type;
    ULONG Length, Number, Expected;
    NTSTATUS Status;

    Capabilities[0].Sid = &Capability1;
    Capabilities[0].Attributes = SE_GROUP_ENABLED;
    Capabilities[1].Sid = &Capability2;
    Capabilities[1].Attributes = SE_GROUP_ENABLED;

    Status = CreateLowBox(Existing, &Package1, 2, Capabilities, 0, NULL, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        NtClose(Existing);
        return;
    }

    /* The AppContainer classes */
    ok_long(QueryUlong(Token, TokenIsAppContainer_), 1);
    Number = QueryUlong(Token, TokenAppContainerNumber_);
    ok(Number != 0, "AppContainer number 0\n");

    Expected = sizeof(PVOID) + RtlLengthSid(&Package1);
    Length = 0;
    Status = NtQueryInformationToken(Token, TokenAppContainerSid_, Buffer, sizeof(PVOID), &Length);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);
    ok_long(Length, Expected);
    memset(Buffer, 0xCC, sizeof(Buffer));
    Status = NtQueryInformationToken(Token, TokenAppContainerSid_, Buffer, sizeof(Buffer), &Length);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Length, Expected);
    ok(AcInfo->TokenAppContainer == (PSID)(Buffer + sizeof(PVOID)), "SID at %p, buffer %p\n", AcInfo->TokenAppContainer, Buffer);
    ok(RtlEqualSid(AcInfo->TokenAppContainer, &Package1), "not the package SID\n");

    Expected = FIELD_OFFSET(TOKEN_GROUPS, Groups) + 2 * sizeof(SID_AND_ATTRIBUTES) +
               RtlLengthSid(&Capability1) + RtlLengthSid(&Capability2);
    Status = NtQueryInformationToken(Token, TokenCapabilities_, Buffer, sizeof(ULONG), &Length);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);
    ok_long(Length, Expected);
    memset(Buffer, 0xCC, sizeof(Buffer));
    Status = NtQueryInformationToken(Token, TokenCapabilities_, Buffer, sizeof(Buffer), &Length);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Length, Expected);
    ok_long(Groups->GroupCount, 2);
    if (Groups->GroupCount == 2)
    {
        ok(RtlEqualSid(Groups->Groups[0].Sid, &Capability1), "capability 0\n");
        ok(RtlEqualSid(Groups->Groups[1].Sid, &Capability2), "capability 1\n");
        ok_long(Groups->Groups[0].Attributes, SE_GROUP_ENABLED);
        ok_long(Groups->Groups[1].Attributes, SE_GROUP_ENABLED);
        ok((PUCHAR)Groups->Groups[0].Sid > Buffer && (PUCHAR)Groups->Groups[1].Sid < Buffer + Length,
           "capability SIDs outside the buffer\n");
    }

    /* Low integrity, same type; the existing token is unchanged */
    ok_long(QueryIntegrity(Token), SECURITY_MANDATORY_LOW_RID);
    Status = NtQueryInformationToken(Token, TokenType, &Type, sizeof(Type), &Length);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Type, TokenPrimary);
    CheckNotAppContainer(Existing);
    ok(QueryIntegrity(Existing) > SECURITY_MANDATORY_LOW_RID, "existing token lowered\n");

    /* Same package: same number; another package: another number */
    Status = CreateLowBox(Existing, &Package1, 0, NULL, 0, NULL, &Token2);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_long(QueryUlong(Token2, TokenAppContainerNumber_), Number);
        Status = NtQueryInformationToken(Token2, TokenCapabilities_, Buffer, sizeof(Buffer), &Length);
        ok_hex(Status, STATUS_SUCCESS);
        ok_long(Groups->GroupCount, 0);
        NtClose(Token2);
    }
    Status = CreateLowBox(Existing, &Package2, 0, NULL, 0, NULL, &Token2);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ULONG Other = QueryUlong(Token2, TokenAppContainerNumber_);
        ok(Other != 0 && Other != Number, "numbers %lu and %lu\n", Number, Other);

        /* A lowbox token is not the source of another one */
        Status = CreateLowBox(Token2, &Package1, 0, NULL, 0, NULL, &Token3);
        ok_hex(Status, STATUS_ACCESS_DENIED);
        if (NT_SUCCESS(Status))
            NtClose(Token3);
        NtClose(Token2);
    }

    /* A copy of a lowbox token is one too */
    InitializeObjectAttributes(&Attributes, NULL, 0, NULL, NULL);
    Status = NtDuplicateToken(Token, TOKEN_QUERY, &Attributes, FALSE, TokenPrimary, &Duplicate);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_long(QueryUlong(Duplicate, TokenIsAppContainer_), 1);
        ok_long(QueryUlong(Duplicate, TokenAppContainerNumber_), Number);
        Status = NtQueryInformationToken(Duplicate, TokenCapabilities_, Buffer, sizeof(Buffer), &Length);
        ok_hex(Status, STATUS_SUCCESS);
        ok_long(Groups->GroupCount, 2);
        NtClose(Duplicate);
    }

    /* A restricted copy as well */
    Status = NtFilterToken(Token, 0, NULL, NULL, NULL, &Duplicate);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_long(QueryUlong(Duplicate, TokenIsAppContainer_), 1);
        ok_long(QueryUlong(Duplicate, TokenAppContainerNumber_), Number);
        NtClose(Duplicate);
    }

    NtClose(Token);
    NtClose(Existing);
}

/* The token keeps the objects of the handles: a named event stays reachable while the token exists */
static void TestHandles(void)
{
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), Token, Event, Again;
    WCHAR Name[64];
    NTSTATUS Status;

    StringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"Local\\LowBoxTokenTest%lu", GetCurrentProcessId());
    Event = CreateEventW(NULL, TRUE, FALSE, Name);
    ok(Event != NULL, "CreateEventW failed: %lu\n", GetLastError());
    if (!Event)
    {
        NtClose(Existing);
        return;
    }

    Status = CreateLowBox(Existing, &Package1, 0, NULL, 1, &Event, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    CloseHandle(Event);
    if (!NT_SUCCESS(Status))
    {
        NtClose(Existing);
        return;
    }

    Again = OpenEventW(SYNCHRONIZE, FALSE, Name);
    ok(Again != NULL, "event gone while the token holds it: %lu\n", GetLastError());
    if (Again) CloseHandle(Again);

    NtClose(Token);
    Again = OpenEventW(SYNCHRONIZE, FALSE, Name);
    ok(Again == NULL, "event still there after the token was closed\n");
    ok_long(GetLastError(), ERROR_FILE_NOT_FOUND);
    if (Again) CloseHandle(Again);
    NtClose(Existing);
}

/* A valid handle followed by an invalid one: the call fails and must not keep the first object alive */
static void TestHalfwayFailure(void)
{
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), Token, Event, Again, Handles[2];
    WCHAR Name[64];
    NTSTATUS Status;

    StringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"Local\\LowBoxHalfway%lu", GetCurrentProcessId());
    Event = CreateEventW(NULL, TRUE, FALSE, Name);
    ok(Event != NULL, "CreateEventW failed: %lu\n", GetLastError());
    if (!Event)
    {
        NtClose(Existing);
        return;
    }

    Handles[0] = Event;
    Handles[1] = (HANDLE)(ULONG_PTR)0x7FFC;
    Status = CreateLowBox(Existing, &Package1, 0, NULL, 2, Handles, &Token);
    ok_hex(Status, STATUS_INVALID_HANDLE);
    if (NT_SUCCESS(Status)) NtClose(Token);
    CloseHandle(Event);

    /* the failed call took no kernel handle that still holds the name */
    Again = OpenEventW(SYNCHRONIZE, FALSE, Name);
    ok(Again == NULL, "event still reachable after the failed call leaked a handle\n");
    ok_long(GetLastError(), ERROR_FILE_NOT_FOUND);
    if (Again) CloseHandle(Again);
    NtClose(Existing);
}

/* A copy of the token shares the kept handles: the name stays until the last token goes */
static void TestDuplicateKeepsName(void)
{
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), Token, Duplicate, Event, Again;
    OBJECT_ATTRIBUTES Attributes;
    WCHAR Name[64];
    NTSTATUS Status;

    StringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"Local\\LowBoxDuplicate%lu", GetCurrentProcessId());
    Event = CreateEventW(NULL, TRUE, FALSE, Name);
    ok(Event != NULL, "CreateEventW failed: %lu\n", GetLastError());
    if (!Event)
    {
        NtClose(Existing);
        return;
    }

    Status = CreateLowBox(Existing, &Package1, 0, NULL, 1, &Event, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    CloseHandle(Event);
    NtClose(Existing);
    if (!NT_SUCCESS(Status)) return;

    InitializeObjectAttributes(&Attributes, NULL, 0, NULL, NULL);
    Status = NtDuplicateToken(Token, TOKEN_QUERY, &Attributes, FALSE, TokenPrimary, &Duplicate);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        NtClose(Token);
        return;
    }

    /* The original goes away; the duplicate still keeps the object by name */
    NtClose(Token);
    Again = OpenEventW(SYNCHRONIZE, FALSE, Name);
    ok(Again != NULL, "event gone after the original token was closed: %lu\n", GetLastError());
    if (Again) CloseHandle(Again);

    NtClose(Duplicate);
    Again = OpenEventW(SYNCHRONIZE, FALSE, Name);
    ok(Again == NULL, "event still there after the last token was closed\n");
    ok_long(GetLastError(), ERROR_FILE_NOT_FOUND);
    if (Again) CloseHandle(Again);
}

/* Not every token class of a lowbox token: the access information carries the number, package and capabilities */
static void TestAccessInformation(void)
{
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), Token;
    SID_AND_ATTRIBUTES Capability;
    PUCHAR Buffer;
    ULONG Length = 0, Number;
    NTSTATUS Status;
    /* The header of TOKEN_ACCESS_INFORMATION up to TrustLevelSid (Windows 8 and later) */
    struct
    {
        PSID_AND_ATTRIBUTES_HASH SidHash, RestrictedSidHash;
        PTOKEN_PRIVILEGES Privileges;
        LUID AuthenticationId;
        TOKEN_TYPE TokenType;
        SECURITY_IMPERSONATION_LEVEL ImpersonationLevel;
        TOKEN_MANDATORY_POLICY MandatoryPolicy;
        ULONG Flags, AppContainerNumber;
        PSID PackageSid;
        PSID_AND_ATTRIBUTES_HASH CapabilitiesHash;
    } *Info;

    Capability.Sid = &Capability1;
    Capability.Attributes = SE_GROUP_ENABLED;
    Status = CreateLowBox(Existing, &Package1, 1, &Capability, 0, NULL, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    NtClose(Existing);
    if (!NT_SUCCESS(Status)) return;

    Number = QueryUlong(Token, TokenAppContainerNumber_);
    Status = NtQueryInformationToken(Token, TokenAccessInformation, NULL, 0, &Length);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);
    Buffer = HeapAlloc(GetProcessHeap(), 0, Length);
    if (Buffer)
    {
        Status = NtQueryInformationToken(Token, TokenAccessInformation, Buffer, Length, &Length);
        ok_hex(Status, STATUS_SUCCESS);
        Info = (PVOID)Buffer;
        if (NT_SUCCESS(Status))
        {
            ok_long(Info->AppContainerNumber, Number);
            ok(Info->PackageSid && RtlEqualSid(Info->PackageSid, &Package1), "package SID\n");
            ok(Info->CapabilitiesHash != NULL, "no capability hash\n");
            if (Info->CapabilitiesHash)
            {
                ok_long(Info->CapabilitiesHash->SidCount, 1);
                if (Info->CapabilitiesHash->SidCount == 1)
                {
                    ok(RtlEqualSid(Info->CapabilitiesHash->SidAttr[0].Sid, &Capability1), "capability\n");
                    ok_long(Info->CapabilitiesHash->SidAttr[0].Attributes, SE_GROUP_ENABLED);
                }
            }
            ok((Info->Flags & 0x4000) != 0, "TOKEN_LOWBOX not in flags 0x%lx\n", Info->Flags);
            ok((Info->Flags & 0x2000) == 0, "TOKEN_NOT_LOW in flags 0x%lx\n", Info->Flags);
        }
        HeapFree(GetProcessHeap(), 0, Buffer);
    }
    NtClose(Token);
}

/* A token information class in a buffer from the process heap */
static PVOID QueryAlloc(HANDLE Token, TOKEN_INFORMATION_CLASS Class)
{
    PVOID Buffer;
    ULONG Length = 0;
    NTSTATUS Status = NtQueryInformationToken(Token, Class, NULL, 0, &Length);

    ok(Status == STATUS_BUFFER_TOO_SMALL, "class %d: size query 0x%lx\n", Class, Status);
    if (Length == 0)
        return NULL;
    Buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Length);
    if (!Buffer)
        return NULL;
    Status = NtQueryInformationToken(Token, Class, Buffer, Length, &Length);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        HeapFree(GetProcessHeap(), 0, Buffer);
        return NULL;
    }
    return Buffer;
}

/* The attributes of a privilege in a token's list, or -1 when it is not there */
static LONG PrivilegeAttributes(PTOKEN_PRIVILEGES Privileges, ULONG Privilege)
{
    ULONG i;

    for (i = 0; i < Privileges->PrivilegeCount; i++)
    {
        if (Privileges->Privileges[i].Luid.HighPart == 0 && Privileges->Privileges[i].Luid.LowPart == Privilege)
            return (LONG)Privileges->Privileges[i].Attributes;
    }
    return -1;
}

/*
 * A lowbox token keeps of its source's privileges SeChangeNotifyPrivilege and SeIncreaseWorkingSetPrivilege, with
 * the attributes the source has, and no other; a privilege the source lacks is not added.
 */
static void CheckLowboxPrivileges(HANDLE Source, HANDLE Lowbox, const char *What)
{
    static const ULONG Kept[] = { SE_CHANGE_NOTIFY_PRIVILEGE, SE_INC_WORKING_SET_PRIVILEGE };
    PTOKEN_PRIVILEGES From = QueryAlloc(Source, TokenPrivileges), To = QueryAlloc(Lowbox, TokenPrivileges);
    ULONG i, Expected = 0;

    ok(From != NULL && To != NULL, "%s: privileges not queried\n", What);
    if (From && To)
    {
        for (i = 0; i < RTL_NUMBER_OF(Kept); i++)
        {
            LONG Have = PrivilegeAttributes(From, Kept[i]);
            if (Have != -1)
                Expected++;
            ok(PrivilegeAttributes(To, Kept[i]) == Have, "%s: privilege %lu has 0x%lx in the lowbox token, 0x%lx in the source\n",
               What, Kept[i], PrivilegeAttributes(To, Kept[i]), Have);
        }
        ok(To->PrivilegeCount == Expected, "%s: %lu privileges in the lowbox token (source %lu), expected %lu\n",
           What, To->PrivilegeCount, From->PrivilegeCount, Expected);
        for (i = 0; i < To->PrivilegeCount; i++)
        {
            ok(To->Privileges[i].Luid.HighPart == 0 &&
               (To->Privileges[i].Luid.LowPart == SE_CHANGE_NOTIFY_PRIVILEGE ||
                To->Privileges[i].Luid.LowPart == SE_INC_WORKING_SET_PRIVILEGE),
               "%s: the lowbox token keeps privilege %lu (attributes 0x%lx)\n",
               What, To->Privileges[i].Luid.LowPart, To->Privileges[i].Attributes);
        }
    }
    if (From) HeapFree(GetProcessHeap(), 0, From);
    if (To) HeapFree(GetProcessHeap(), 0, To);
}

/* The source with all its privileges, with few, and with SeChangeNotifyPrivilege disabled or deleted */
static void TestPrivileges(void)
{
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), Source, Token;
    PTOKEN_PRIVILEGES Have, Delete;
    TOKEN_PRIVILEGES One;
    OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;
    ULONG i, Other = 0;

    /* Many privileges: the test runs as an administrator */
    Have = QueryAlloc(Existing, TokenPrivileges);
    ok(Have != NULL && Have->PrivilegeCount > 2, "the test's token has %lu privileges, more than 2 needed\n",
       Have ? Have->PrivilegeCount : 0);
    if (!Have)
    {
        NtClose(Existing);
        return;
    }
    Status = CreateLowBox(Existing, &Package1, 0, NULL, 0, NULL, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        CheckLowboxPrivileges(Existing, Token, "own token");

        /* A privilege that is gone cannot be enabled again */
        One.PrivilegeCount = 1;
        One.Privileges[0].Luid.LowPart = SE_DEBUG_PRIVILEGE;
        One.Privileges[0].Luid.HighPart = 0;
        One.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        Status = NtAdjustPrivilegesToken(Token, FALSE, &One, 0, NULL, NULL);
        ok_hex(Status, STATUS_NOT_ALL_ASSIGNED);
        One.Privileges[0].Luid.LowPart = SE_BACKUP_PRIVILEGE;
        Status = NtAdjustPrivilegesToken(Token, FALSE, &One, 0, NULL, NULL);
        ok_hex(Status, STATUS_NOT_ALL_ASSIGNED);
        NtClose(Token);
    }

    /* Few privileges: SeChangeNotifyPrivilege and one that is not kept */
    for (i = 0; i < Have->PrivilegeCount; i++)
    {
        if (Have->Privileges[i].Luid.LowPart != SE_CHANGE_NOTIFY_PRIVILEGE &&
            Have->Privileges[i].Luid.LowPart != SE_INC_WORKING_SET_PRIVILEGE)
        {
            Other = Have->Privileges[i].Luid.LowPart;
            break;
        }
    }
    Delete = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, FIELD_OFFSET(TOKEN_PRIVILEGES, Privileges[Have->PrivilegeCount]));
    if (Delete)
    {
        for (i = 0; i < Have->PrivilegeCount; i++)
        {
            if (Have->Privileges[i].Luid.LowPart == SE_CHANGE_NOTIFY_PRIVILEGE || Have->Privileges[i].Luid.LowPart == Other)
                continue;
            Delete->Privileges[Delete->PrivilegeCount].Luid = Have->Privileges[i].Luid;
            Delete->PrivilegeCount++;
        }
        Status = NtFilterToken(Existing, 0, NULL, Delete, NULL, &Source);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            Status = CreateLowBox(Source, &Package1, 0, NULL, 0, NULL, &Token);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                CheckLowboxPrivileges(Source, Token, "few privileges");
                NtClose(Token);
            }
            NtClose(Source);
        }
        HeapFree(GetProcessHeap(), 0, Delete);
    }

    /* Only SeChangeNotifyPrivilege: SeIncreaseWorkingSetPrivilege is not added */
    Status = NtFilterToken(Existing, DISABLE_MAX_PRIVILEGE, NULL, NULL, NULL, &Source);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = CreateLowBox(Source, &Package1, 0, NULL, 0, NULL, &Token);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            CheckLowboxPrivileges(Source, Token, "only SeChangeNotifyPrivilege");
            NtClose(Token);
        }
        NtClose(Source);
    }

    /* SeChangeNotifyPrivilege deleted */
    One.PrivilegeCount = 1;
    One.Privileges[0].Luid.LowPart = SE_CHANGE_NOTIFY_PRIVILEGE;
    One.Privileges[0].Luid.HighPart = 0;
    One.Privileges[0].Attributes = 0;
    Status = NtFilterToken(Existing, 0, NULL, &One, NULL, &Source);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = CreateLowBox(Source, &Package1, 0, NULL, 0, NULL, &Token);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            CheckLowboxPrivileges(Source, Token, "SeChangeNotifyPrivilege deleted");
            NtClose(Token);
        }
        NtClose(Source);
    }

    /* SeChangeNotifyPrivilege disabled: it stays disabled */
    InitializeObjectAttributes(&Attributes, NULL, 0, NULL, NULL);
    Status = NtDuplicateToken(Existing, TOKEN_ALL_ACCESS, &Attributes, FALSE, TokenPrimary, &Source);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        One.Privileges[0].Attributes = 0;
        Status = NtAdjustPrivilegesToken(Source, FALSE, &One, 0, NULL, NULL);
        ok_hex(Status, STATUS_SUCCESS);
        Status = CreateLowBox(Source, &Package1, 0, NULL, 0, NULL, &Token);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            CheckLowboxPrivileges(Source, Token, "SeChangeNotifyPrivilege disabled");
            NtClose(Token);
        }
        NtClose(Source);
    }

    HeapFree(GetProcessHeap(), 0, Have);
    NtClose(Existing);
}

/* A SID of up to 15 sub-authorities (SID_MAX_SUB_AUTHORITIES) */
typedef struct { UCHAR Revision, Count, Authority[6]; ULONG Sub[15]; } TEST_SID;

static TEST_SID MakeSid(UCHAR Authority, UCHAR Count, const ULONG *Sub)
{
    TEST_SID Sid = { 1, Count, { 0, 0, 0, 0, 0, Authority } };
    memcpy(Sid.Sub, Sub, Count * sizeof(ULONG));
    return Sid;
}

/* Capability SIDs: which are accepted and which are STATUS_INVALID_PARAMETER */
static void TestCapabilityClasses(void)
{
    static const ULONG Admins[] = { 32, 544 }, User[] = { 21, 111, 222, 333, 1001 }, World[] = { 0 },
        PackageLike[] = { 2, 1, 2, 3, 4, 5, 6, 7 }, Known1[] = { 3, 1 }, Known2[] = { 3, 2 }, Known12[] = { 3, 12 },
        Named[] = { 3, 1024, 1, 2, 3, 4, 5, 6, 7, 8 }, Bare[] = { 3 }, Three[] = { 3, 1, 2 }, Five[] = { 3, 1, 2, 3, 4 },
        TenNot1024[] = { 3, 1, 2, 3, 4, 5, 6, 7, 8, 9 }, Nine[] = { 3, 1024, 1, 2, 3, 4, 5, 6, 7 },
        Eleven[] = { 3, 1024, 1, 2, 3, 4, 5, 6, 7, 8, 9 }, AllPackages[] = { 2, 1 }, Low[] = { 4096 },
        Only1024[] = { 3, 1024 }, Fifteen[] = { 3, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14 },
        RegistryAcl[] = { 3, 4214768333UL, 1334025770UL, 122408079UL, 3919188833UL }, Zero[] = { 3, 0 },
        Max[] = { 3, 0xFFFFFFFFUL }, Authority1[] = { 1, 1 }, Authority4[] = { 4, 1 };
    static const struct { UCHAR Authority, Count; const ULONG *Sub; const char *Name; } Refused[] =
    {
        { 5, 2, Admins, "S-1-5-32-544" },
        { 5, 5, User, "S-1-5-21-111-222-333-1001" },
        { 1, 1, World, "S-1-1-0" },
        { 15, 8, PackageLike, "S-1-15-2-1-2-3-4-5-6-7" },
        { 15, 1, Bare, "S-1-15-3" },
        { 15, 2, AllPackages, "S-1-15-2-1" },
        { 15, 2, Authority1, "S-1-15-1-1" },
        { 15, 2, Authority4, "S-1-15-4-1" },
        { 16, 1, Low, "S-1-16-4096" },
    };
    /* The first three are taken together below */
    static const struct { UCHAR Authority, Count; const ULONG *Sub; const char *Name; } Accepted[] =
    {
        { 15, 2, Known1, "S-1-15-3-1" },
        { 15, 10, Named, "S-1-15-3-1024-1-2-3-4-5-6-7-8" },
        { 15, 5, RegistryAcl, "S-1-15-3-4214768333-1334025770-122408079-3919188833" },
        { 15, 2, Known12, "S-1-15-3-12" },
        { 15, 2, Only1024, "S-1-15-3-1024" },
        { 15, 2, Zero, "S-1-15-3-0" },
        { 15, 2, Max, "S-1-15-3-4294967295" },
        { 15, 3, Three, "S-1-15-3-1-2" },
        { 15, 5, Five, "S-1-15-3-1-2-3-4" },
        { 15, 9, Nine, "S-1-15-3-1024 and 7 more" },
        { 15, 10, TenNot1024, "S-1-15-3-1 and 8 more" },
        { 15, 11, Eleven, "S-1-15-3-1024 and 9 more" },
        { 15, 15, Fifteen, "S-1-15-3-1 and 13 more" },
    };
    /* Kept as passed; 0xFFFFFFFF is refused */
    static const ULONG KeptAttributes[] = { 0, 1, 2, 4, 6, 7, 8, 0x10, 0x20, 0x40000000, 0x80000000 };
    static const ULONG RefusedAttributes[] = { 0x80, 0x100, 0x8000, 0x10000, 0x1000000, 0x10000000, 0x7FFFFF80,
                                               0x1FFFFFFF, 0x7FFFFFFF, 0xFFFFFF7F, 0xFFFFFFFE };
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), Token;
    SID_AND_ATTRIBUTES Caps[3];
    TEST_SID Sids[3];
    UCHAR Buffer[512];
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)Buffer;
    ULONG i, Length;
    NTSTATUS Status;

    for (i = 0; i < RTL_NUMBER_OF(Refused); i++)
    {
        Sids[0] = MakeSid(Refused[i].Authority, Refused[i].Count, Refused[i].Sub);
        Caps[0].Sid = &Sids[0];
        Caps[0].Attributes = SE_GROUP_ENABLED;
        Status = CreateLowBox(Existing, &Package1, 1, Caps, 0, NULL, &Token);
        ok(Status == STATUS_INVALID_PARAMETER, "capability %s: status 0x%lx\n", Refused[i].Name, Status);
        if (NT_SUCCESS(Status)) NtClose(Token);

        /* also after a capability that is accepted */
        Sids[1] = Sids[0];
        Sids[0] = MakeSid(15, 2, Known1);
        Caps[1].Sid = &Sids[1];
        Caps[1].Attributes = SE_GROUP_ENABLED;
        Status = CreateLowBox(Existing, &Package1, 2, Caps, 0, NULL, &Token);
        ok(Status == STATUS_INVALID_PARAMETER, "S-1-15-3-1 then %s: status 0x%lx\n", Refused[i].Name, Status);
        if (NT_SUCCESS(Status)) NtClose(Token);
    }

    /* The same capability twice (measured), also apart and with other attributes (ours) */
    Sids[0] = MakeSid(15, 2, Known1);
    Sids[1] = MakeSid(15, 2, Known1);
    Caps[0].Sid = &Sids[0];
    Caps[0].Attributes = SE_GROUP_ENABLED;
    Caps[1].Sid = &Sids[1];
    Caps[1].Attributes = SE_GROUP_ENABLED;
    Status = CreateLowBox(Existing, &Package1, 2, Caps, 0, NULL, &Token);
    ok(Status == STATUS_INVALID_PARAMETER, "S-1-15-3-1 twice: status 0x%lx\n", Status);
    if (NT_SUCCESS(Status)) NtClose(Token);
    Sids[1] = MakeSid(15, 2, Known2);
    Sids[2] = MakeSid(15, 2, Known1);
    Caps[2].Sid = &Sids[2];
    Caps[2].Attributes = 0;
    Status = CreateLowBox(Existing, &Package1, 3, Caps, 0, NULL, &Token);
    ok(Status == STATUS_INVALID_PARAMETER, "S-1-15-3-1, S-1-15-3-2, S-1-15-3-1 (ours): status 0x%lx\n", Status);
    if (NT_SUCCESS(Status)) NtClose(Token);
    Sids[1] = MakeSid(15, 10, Named);
    Sids[2] = MakeSid(15, 10, Named);
    Caps[2].Attributes = SE_GROUP_ENABLED;
    Caps[0].Sid = &Sids[1];
    Caps[1].Sid = &Sids[0];
    Status = CreateLowBox(Existing, &Package1, 3, Caps, 0, NULL, &Token);
    ok(Status == STATUS_INVALID_PARAMETER, "S-1-15-3-1024-... twice (ours): status 0x%lx\n", Status);
    if (NT_SUCCESS(Status)) NtClose(Token);
    Sids[0] = MakeSid(15, 5, RegistryAcl);
    Sids[1] = MakeSid(15, 2, Known1);
    Sids[2] = MakeSid(15, 5, RegistryAcl);
    Caps[0].Sid = &Sids[0];
    Caps[1].Sid = &Sids[1];
    Caps[2].Sid = &Sids[2];
    Status = CreateLowBox(Existing, &Package1, 3, Caps, 0, NULL, &Token);
    ok(Status == STATUS_INVALID_PARAMETER, "S-1-15-3-4214768333-... twice (ours): status 0x%lx\n", Status);
    if (NT_SUCCESS(Status)) NtClose(Token);

    /* Accepted, one at a time and all together */
    for (i = 0; i < RTL_NUMBER_OF(Accepted); i++)
    {
        Sids[0] = MakeSid(Accepted[i].Authority, Accepted[i].Count, Accepted[i].Sub);
        Caps[0].Sid = &Sids[0];
        Caps[0].Attributes = SE_GROUP_ENABLED;
        Status = CreateLowBox(Existing, &Package1, 1, Caps, 0, NULL, &Token);
        ok(Status == STATUS_SUCCESS, "capability %s: status 0x%lx\n", Accepted[i].Name, Status);
        if (NT_SUCCESS(Status))
        {
            Status = NtQueryInformationToken(Token, TokenCapabilities_, Buffer, sizeof(Buffer), &Length);
            ok_hex(Status, STATUS_SUCCESS);
            ok(NT_SUCCESS(Status) && Groups->GroupCount == 1 && RtlEqualSid(Groups->Groups[0].Sid, &Sids[0]),
               "capability %s not in the token\n", Accepted[i].Name);
            NtClose(Token);
        }
    }
    for (i = 0; i < 3; i++)
    {
        Sids[i] = MakeSid(Accepted[i].Authority, Accepted[i].Count, Accepted[i].Sub);
        Caps[i].Sid = &Sids[i];
        Caps[i].Attributes = SE_GROUP_ENABLED;
    }
    Status = CreateLowBox(Existing, &Package1, 3, Caps, 0, NULL, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtQueryInformationToken(Token, TokenCapabilities_, Buffer, sizeof(Buffer), &Length);
        ok_hex(Status, STATUS_SUCCESS);
        ok(NT_SUCCESS(Status) && Groups->GroupCount == 3, "%lu capabilities\n", Groups->GroupCount);
        NtClose(Token);
    }

    /* The attributes of a capability are kept as passed, except 0xFFFFFFFF */
    Sids[0] = MakeSid(15, 2, Known1);
    Caps[0].Sid = &Sids[0];
    for (i = 0; i < RTL_NUMBER_OF(KeptAttributes); i++)
    {
        Caps[0].Attributes = KeptAttributes[i];
        Status = CreateLowBox(Existing, &Package1, 1, Caps, 0, NULL, &Token);
        ok(Status == STATUS_SUCCESS, "attributes 0x%lx: status 0x%lx\n", KeptAttributes[i], Status);
        if (NT_SUCCESS(Status))
        {
            Status = NtQueryInformationToken(Token, TokenCapabilities_, Buffer, sizeof(Buffer), &Length);
            ok(NT_SUCCESS(Status) && Groups->GroupCount == 1 && Groups->Groups[0].Attributes == KeptAttributes[i],
               "attributes 0x%lx: stored 0x%lx (status 0x%lx)\n", KeptAttributes[i],
               NT_SUCCESS(Status) ? Groups->Groups[0].Attributes : 0, Status);
            NtClose(Token);
        }
    }
    Caps[0].Attributes = 0xFFFFFFFF;
    Status = CreateLowBox(Existing, &Package1, 1, Caps, 0, NULL, &Token);
    ok(Status == STATUS_INVALID_PARAMETER, "attributes 0xFFFFFFFF: status 0x%lx\n", Status);
    if (NT_SUCCESS(Status)) NtClose(Token);

    /* Only the bits of 0xE000007F are accepted; any other bit is STATUS_INVALID_PARAMETER */
    for (i = 0; i < RTL_NUMBER_OF(RefusedAttributes); i++)
    {
        Caps[0].Attributes = RefusedAttributes[i];
        Status = CreateLowBox(Existing, &Package1, 1, Caps, 0, NULL, &Token);
        ok(Status == STATUS_INVALID_PARAMETER, "attributes 0x%lx: status 0x%lx\n", RefusedAttributes[i], Status);
        if (NT_SUCCESS(Status)) NtClose(Token);
    }
    Caps[0].Attributes = 0xE000007F;
    Status = CreateLowBox(Existing, &Package1, 1, Caps, 0, NULL, &Token);
    ok(Status == STATUS_SUCCESS, "attributes 0xE000007F: status 0x%lx\n", Status);
    if (NT_SUCCESS(Status)) NtClose(Token);

    NtClose(Existing);
}

/* The source token: an impersonation token below SecurityImpersonation is refused, the result is a primary token */
static void TestSourceToken(void)
{
    static const struct { SECURITY_IMPERSONATION_LEVEL Level; NTSTATUS Status; } Rows[] =
    {
        { SecurityAnonymous, STATUS_BAD_IMPERSONATION_LEVEL },
        { SecurityIdentification, STATUS_BAD_IMPERSONATION_LEVEL },
        { SecurityImpersonation, STATUS_SUCCESS },
        { SecurityDelegation, STATUS_SUCCESS },
    };
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), Source, Token;
    OBJECT_ATTRIBUTES Oa;
    SECURITY_QUALITY_OF_SERVICE Qos;
    TOKEN_TYPE Type;
    ULONG Length, i;
    NTSTATUS Status;

    for (i = 0; i < RTL_NUMBER_OF(Rows); i++)
    {
        Qos.Length = sizeof(Qos);
        Qos.ImpersonationLevel = Rows[i].Level;
        Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
        Qos.EffectiveOnly = FALSE;
        InitializeObjectAttributes(&Oa, NULL, 0, NULL, NULL);
        Oa.SecurityQualityOfService = &Qos;
        Source = NULL;
        Status = NtDuplicateToken(Existing, TOKEN_ALL_ACCESS, &Oa, FALSE, TokenImpersonation, &Source);
        ok(Status == STATUS_SUCCESS, "level %d: duplicate 0x%lx\n", (int)Rows[i].Level, Status);
        if (!NT_SUCCESS(Status))
            continue;

        Status = CreateLowBox(Source, &Package1, 0, NULL, 0, NULL, &Token);
        ok(Status == Rows[i].Status, "source at level %d: status 0x%lx, expected 0x%lx\n",
           (int)Rows[i].Level, Status, Rows[i].Status);
        if (NT_SUCCESS(Status))
        {
            Type = 0;
            Status = NtQueryInformationToken(Token, TokenType, &Type, sizeof(Type), &Length);
            ok(NT_SUCCESS(Status) && Type == TokenPrimary, "source at level %d: type %d (status 0x%lx)\n",
               (int)Rows[i].Level, (int)Type, Status);
            NtClose(Token);
        }
        NtClose(Source);
    }
    NtClose(Existing);
}

/* What the lowbox token keeps: user, groups (the integrity SID lowered), owner, primary group, default DACL, elevation */
static void TestKeptState(void)
{
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), Token;
    PTOKEN_GROUPS GroupsFrom, GroupsTo;
    PTOKEN_OWNER OwnerFrom, OwnerTo;
    PTOKEN_PRIMARY_GROUP PrimaryFrom, PrimaryTo;
    PTOKEN_USER UserFrom, UserTo;
    PTOKEN_DEFAULT_DACL DaclFrom, DaclTo;
    PACCESS_ALLOWED_ACE Ace;
    ULONG i;
    NTSTATUS Status;

    Status = CreateLowBox(Existing, &Package1, 0, NULL, 0, NULL, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        NtClose(Existing);
        return;
    }

    GroupsFrom = QueryAlloc(Existing, TokenGroups);
    GroupsTo = QueryAlloc(Token, TokenGroups);
    ok(GroupsFrom && GroupsTo, "groups not queried\n");
    if (GroupsFrom && GroupsTo)
    {
        ok(GroupsTo->GroupCount == GroupsFrom->GroupCount, "%lu groups, the source has %lu\n",
           GroupsTo->GroupCount, GroupsFrom->GroupCount);
        for (i = 0; i < min(GroupsTo->GroupCount, GroupsFrom->GroupCount); i++)
        {
            ok(GroupsTo->Groups[i].Attributes == GroupsFrom->Groups[i].Attributes, "group %lu: attributes 0x%lx, source 0x%lx\n",
               i, GroupsTo->Groups[i].Attributes, GroupsFrom->Groups[i].Attributes);
            if (GroupsFrom->Groups[i].Attributes & SE_GROUP_INTEGRITY)
                ok(*RtlSubAuthorityCountSid(GroupsTo->Groups[i].Sid) == 1 &&
                   *RtlSubAuthoritySid(GroupsTo->Groups[i].Sid, 0) == SECURITY_MANDATORY_LOW_RID,
                   "group %lu: the integrity group is not Low\n", i);
            else
                ok(RtlEqualSid(GroupsTo->Groups[i].Sid, GroupsFrom->Groups[i].Sid), "group %lu: another SID\n", i);
        }
    }

    UserFrom = QueryAlloc(Existing, TokenUser);
    UserTo = QueryAlloc(Token, TokenUser);
    ok(UserFrom && UserTo && RtlEqualSid(UserFrom->User.Sid, UserTo->User.Sid), "the user differs\n");
    OwnerFrom = QueryAlloc(Existing, TokenOwner);
    OwnerTo = QueryAlloc(Token, TokenOwner);
    ok(OwnerFrom && OwnerTo && RtlEqualSid(OwnerFrom->Owner, OwnerTo->Owner), "the owner differs (ours)\n");
    PrimaryFrom = QueryAlloc(Existing, TokenPrimaryGroup);
    PrimaryTo = QueryAlloc(Token, TokenPrimaryGroup);
    ok(PrimaryFrom && PrimaryTo && RtlEqualSid(PrimaryFrom->PrimaryGroup, PrimaryTo->PrimaryGroup),
       "the primary group differs (ours)\n");

    /* The default DACL: the source's entries, then the package with GENERIC_ALL */
    DaclFrom = QueryAlloc(Existing, TokenDefaultDacl);
    DaclTo = QueryAlloc(Token, TokenDefaultDacl);
    ok(DaclFrom && DaclTo && DaclFrom->DefaultDacl && DaclTo->DefaultDacl, "no default DACL\n");
    if (DaclFrom && DaclTo && DaclFrom->DefaultDacl && DaclTo->DefaultDacl)
    {
        ok(DaclTo->DefaultDacl->AceCount == DaclFrom->DefaultDacl->AceCount + 1, "%u entries, the source has %u\n",
           DaclTo->DefaultDacl->AceCount, DaclFrom->DefaultDacl->AceCount);
        if (NT_SUCCESS(RtlGetAce(DaclTo->DefaultDacl, DaclTo->DefaultDacl->AceCount - 1, (PVOID *)&Ace)))
        {
            ok(Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && Ace->Mask == GENERIC_ALL &&
               RtlEqualSid((PSID)&Ace->SidStart, &Package1), "the last entry is not the package's\n");
        }
    }

    ok_long(QueryIntegrity(Token), SECURITY_MANDATORY_LOW_RID);
    ok_long(QueryUlong(Token, TokenElevation), QueryUlong(Existing, TokenElevation));

    if (GroupsFrom) HeapFree(GetProcessHeap(), 0, GroupsFrom);
    if (GroupsTo) HeapFree(GetProcessHeap(), 0, GroupsTo);
    if (UserFrom) HeapFree(GetProcessHeap(), 0, UserFrom);
    if (UserTo) HeapFree(GetProcessHeap(), 0, UserTo);
    if (OwnerFrom) HeapFree(GetProcessHeap(), 0, OwnerFrom);
    if (OwnerTo) HeapFree(GetProcessHeap(), 0, OwnerTo);
    if (PrimaryFrom) HeapFree(GetProcessHeap(), 0, PrimaryFrom);
    if (PrimaryTo) HeapFree(GetProcessHeap(), 0, PrimaryTo);
    if (DaclFrom) HeapFree(GetProcessHeap(), 0, DaclFrom);
    if (DaclTo) HeapFree(GetProcessHeap(), 0, DaclTo);
    NtClose(Token);
    NtClose(Existing);
}

/* S-1-15-2-1-2-3-4-5-6-7-1-2-3-4: a child package of Package1 */
static struct { UCHAR Revision, Count, Authority[6]; ULONG Sub[12]; } ChildPackage1 =
    { 1, 12, { 0, 0, 0, 0, 0, 15 }, { 2, 1, 2, 3, 4, 5, 6, 7, 1, 2, 3, 4 } };

static NTSTATUS DuplicateAs(HANDLE Token, TOKEN_TYPE Type, ULONG Attributes, PHANDLE Result)
{
    SECURITY_QUALITY_OF_SERVICE Qos = { sizeof(Qos), SecurityImpersonation, SECURITY_STATIC_TRACKING, FALSE };
    OBJECT_ATTRIBUTES Oa;

    InitializeObjectAttributes(&Oa, NULL, Attributes, NULL, NULL);
    if (Type == TokenImpersonation)
        Oa.SecurityQualityOfService = &Qos;
    return NtDuplicateToken(Token, TOKEN_ALL_ACCESS, &Oa, FALSE, Type, Result);
}

/* A thread that impersonates a lowbox token creates none */
static void TestNestingImpersonating(void)
{
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), Plain, Lowbox, Duplicate, Token, Thread, None = NULL;
    SID_AND_ATTRIBUTES Capability = { &Capability1, SE_GROUP_ENABLED };
    NTSTATUS Status;

    Status = DuplicateAs(Existing, TokenImpersonation, 0, &Plain);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        NtClose(Existing);
        return;
    }
    Status = CreateLowBox(Plain, &Package1, 0, NULL, 0, NULL, &Lowbox);
    ok_hex(Status, STATUS_SUCCESS);
    NtClose(Plain);
    if (!NT_SUCCESS(Status))
    {
        NtClose(Existing);
        return;
    }
    Status = DuplicateAs(Lowbox, TokenImpersonation, 0, &Duplicate);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        Duplicate = NULL;

    /* the lowbox token is a primary token; the thread impersonates its duplicate */
    Status = NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken, &Duplicate, sizeof(Duplicate));
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        /* the impersonation is in effect */
        Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, &Thread);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            ok_long(QueryUlong(Thread, TokenIsAppContainer_), 1);
            NtClose(Thread);
        }

        Status = CreateLowBox(Existing, &Package2, 0, NULL, 0, NULL, &Token);
        ok(Status == STATUS_ACCESS_DENIED, "impersonating: other package: 0x%lx\n", Status);
        if (NT_SUCCESS(Status)) NtClose(Token);
        Status = CreateLowBox(Existing, &Package1, 0, NULL, 0, NULL, &Token);
        ok(Status == STATUS_ACCESS_DENIED, "impersonating: same package: 0x%lx\n", Status);
        if (NT_SUCCESS(Status)) NtClose(Token);
        Status = CreateLowBox(Existing, &Package2, 1, &Capability, 0, NULL, &Token);
        ok(Status == STATUS_ACCESS_DENIED, "impersonating: other package with a capability: 0x%lx\n", Status);
        if (NT_SUCCESS(Status)) NtClose(Token);
        Status = CreateLowBox(Existing, &ChildPackage1, 0, NULL, 0, NULL, &Token);
        ok(Status == STATUS_ACCESS_DENIED, "impersonating: child package: 0x%lx\n", Status);
        if (NT_SUCCESS(Status)) NtClose(Token);
        if (Duplicate)
        {
            Status = CreateLowBox(Duplicate, &Package2, 0, NULL, 0, NULL, &Token);
            ok(Status == STATUS_ACCESS_DENIED, "impersonating: a duplicate of the lowbox token: 0x%lx\n", Status);
            if (NT_SUCCESS(Status)) NtClose(Token);
        }

        Status = NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken, &None, sizeof(None));
        ok_hex(Status, STATUS_SUCCESS);
    }

    /* not impersonating any more: a token that is no lowbox token is a source again */
    Status = CreateLowBox(Existing, &Package2, 0, NULL, 0, NULL, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status)) NtClose(Token);

    if (Duplicate) NtClose(Duplicate);
    NtClose(Lowbox);
    NtClose(Existing);
}

/* The exit code of the child that runs in an AppContainer: a bit for every row that holds */
#define CHILD_MARK          0x4C420000
#define CHILD_IS_LOWBOX     0x0001  /* its own token is an AppContainer's */
#define CHILD_OPENED        0x0002  /* it opens its own token */
#define CHILD_OTHER         0x0004  /* own token, another package: refused */
#define CHILD_SAME          0x0008  /* own token, its own package: refused */
#define CHILD_CAPABILITY    0x0010  /* own token, another package and a capability: refused */
#define CHILD_DUPLICATE     0x0020  /* a duplicate of its own token: refused */
#define CHILD_CHILD_PACKAGE 0x0040  /* own token, a child package of its own: refused */
#define CHILD_PLAIN         0x0080  /* a token that is no lowbox token, handed down: refused */
#define CHILD_IMPERSONATING 0x0100  /* that token while it impersonates a copy of it: refused */
#define CHILD_IMPERSONATED  0x0200  /* information: the impersonation took */
#define CHILD_LEVEL_LIMITED 0x0400  /* that impersonation is below SecurityImpersonation (the token is above its level) */
#define CHILD_ARGUMENTS     0x0800  /* bad arguments, pointers and source handle are refused before the AppContainer */
#define CHILD_CAPS_AFTER    0x1000  /* bad capabilities are refused after it: STATUS_ACCESS_DENIED */
#define CHILD_ALL           (0x01FF | CHILD_LEVEL_LIMITED | CHILD_ARGUMENTS | CHILD_CAPS_AFTER)

static BOOLEAN ChildRowIs(const char *What, NTSTATUS Status, PHANDLE Token, NTSTATUS Expected)
{
    printf("lowbox child: %s: 0x%lx\n", What, Status);
    if (NT_SUCCESS(Status))
        NtClose(*Token);
    return Status == Expected;
}

static ULONG ChildRow(const char *What, NTSTATUS Status, PHANDLE Token, ULONG Bit)
{
    return ChildRowIs(What, Status, Token, STATUS_ACCESS_DENIED) ? Bit : 0;
}

/*
 * The order of the checks for a caller in an AppContainer (measured on Windows): the package SID, the pointers and
 * the source handle come before the refusal, the capabilities after it.
 */
static ULONG ChildOrder(HANDLE Own)
{
    static struct { UCHAR Revision, Count, Authority[6]; ULONG Sub[2]; } Admins = { 1, 2, { 0, 0, 0, 0, 0, 5 }, { 32, 544 } };
    SID_AND_ATTRIBUTES Caps[2] = { { &Capability1, SE_GROUP_ENABLED }, { &Capability1, SE_GROUP_ENABLED } };
    ULONG Result = 0;
    HANDLE Token = NULL;
    BOOLEAN Ok;

    Ok = ChildRowIs("NULL package SID", CreateLowBox(Own, NULL, 0, NULL, 0, NULL, &Token), &Token, STATUS_INVALID_PARAMETER);
    Ok &= ChildRowIs("bad token pointer",
                     pNtCreateLowBoxToken((PHANDLE)(ULONG_PTR)0x10, Own, TOKEN_ALL_ACCESS, NULL, &Package2, 0, NULL, 0, NULL),
                     &Token, STATUS_ACCESS_VIOLATION);
    Ok &= ChildRowIs("bad package SID pointer", CreateLowBox(Own, (PSID)(ULONG_PTR)0x10, 0, NULL, 0, NULL, &Token), &Token,
                     STATUS_ACCESS_VIOLATION);
    Ok &= ChildRowIs("invalid source handle", CreateLowBox(NULL, &Package2, 0, NULL, 0, NULL, &Token), &Token,
                     STATUS_INVALID_HANDLE);
    if (Ok)
        Result |= CHILD_ARGUMENTS;

    Caps[0].Sid = &Admins;
    Ok = ChildRowIs("capability S-1-5-32-544", CreateLowBox(Own, &Package2, 1, Caps, 0, NULL, &Token), &Token,
                    STATUS_ACCESS_DENIED);
    Caps[0].Sid = &Capability1;
    Ok &= ChildRowIs("S-1-15-3-1 twice", CreateLowBox(Own, &Package2, 2, Caps, 0, NULL, &Token), &Token,
                     STATUS_ACCESS_DENIED);
    Caps[0].Attributes = 0xFFFFFFFF;
    Ok &= ChildRowIs("attributes 0xFFFFFFFF", CreateLowBox(Own, &Package2, 1, Caps, 0, NULL, &Token), &Token,
                     STATUS_ACCESS_DENIED);
    if (Ok)
        Result |= CHILD_CAPS_AFTER;
    return Result;
}

/*
 * The level at which the thread impersonates the plain token handed down. That token is above the child's integrity
 * level and the child's token holds no SeImpersonatePrivilege (it is gone from a lowbox token), so the thread gets
 * no more than an identification-level copy: it may not act as that token.
 */
static ULONG ChildImpersonationLevel(void)
{
    SECURITY_IMPERSONATION_LEVEL Level = SecurityDelegation;
    HANDLE Thread;
    ULONG Length;
    NTSTATUS Status;

    Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, &Thread);
    printf("lowbox child: open the thread token: 0x%lx\n", Status);
    if (!NT_SUCCESS(Status))
        return 0;
    Status = NtQueryInformationToken(Thread, TokenImpersonationLevel, &Level, sizeof(Level), &Length);
    NtClose(Thread);
    printf("lowbox child: impersonation level: 0x%lx, %d\n", Status, (int)Level);
    return (NT_SUCCESS(Status) && Level < SecurityImpersonation) ? CHILD_LEVEL_LIMITED : 0;
}

static ULONG RunChild(HANDLE PlainPrimary, HANDLE PlainImpersonation)
{
    SID_AND_ATTRIBUTES Capability = { &Capability1, SE_GROUP_ENABLED };
    ULONG Result = CHILD_MARK;
    HANDLE Own, Duplicate, Token;
    NTSTATUS Status;

    Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Own);
    printf("lowbox child: open own token: 0x%lx\n", Status);
    if (!NT_SUCCESS(Status))
        return Result;
    Result |= CHILD_OPENED;
    {
        ULONG Value = 0, Length;
        if (NT_SUCCESS(NtQueryInformationToken(Own, TokenIsAppContainer_, &Value, sizeof(Value), &Length)) && Value == 1)
            Result |= CHILD_IS_LOWBOX;
    }

    Result |= ChildRow("own token, other package", CreateLowBox(Own, &Package2, 0, NULL, 0, NULL, &Token), &Token, CHILD_OTHER);
    Result |= ChildRow("own token, same package", CreateLowBox(Own, &Package1, 0, NULL, 0, NULL, &Token), &Token, CHILD_SAME);
    Result |= ChildRow("own token, other package, S-1-15-3-1",
                       CreateLowBox(Own, &Package2, 1, &Capability, 0, NULL, &Token), &Token, CHILD_CAPABILITY);
    Result |= ChildRow("own token, child package",
                       CreateLowBox(Own, &ChildPackage1, 0, NULL, 0, NULL, &Token), &Token, CHILD_CHILD_PACKAGE);
    Status = DuplicateAs(Own, TokenPrimary, 0, &Duplicate);
    printf("lowbox child: duplicate own token: 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        Result |= ChildRow("duplicate of own token, other package",
                           CreateLowBox(Duplicate, &Package2, 0, NULL, 0, NULL, &Token), &Token, CHILD_DUPLICATE);
        NtClose(Duplicate);
    }
    Result |= ChildRow("plain token handed down, other package",
                       CreateLowBox(PlainPrimary, &Package2, 0, NULL, 0, NULL, &Token), &Token, CHILD_PLAIN);
    Result |= ChildOrder(Own);

    Status = NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken, &PlainImpersonation, sizeof(HANDLE));
    printf("lowbox child: impersonate the plain token: 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
        Result |= CHILD_IMPERSONATED | ChildImpersonationLevel();
    else
        Result |= CHILD_LEVEL_LIMITED; /* not impersonated at all: not at its level either */
    Result |= ChildRow("impersonating, plain token, other package",
                       CreateLowBox(PlainPrimary, &Package2, 0, NULL, 0, NULL, &Token), &Token, CHILD_IMPERSONATING);
    Token = NULL;
    NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken, &Token, sizeof(Token));

    NtClose(Own);
    return Result;
}

/* A descriptor that lets everybody and every AppContainer in: the child's image and directory */
static PSECURITY_DESCRIPTOR MakeOpenDescriptor(void)
{
    static SID_IDENTIFIER_AUTHORITY World = { SECURITY_WORLD_SID_AUTHORITY };
    static SID_IDENTIFIER_AUTHORITY Packages = { SECURITY_APP_PACKAGE_AUTHORITY };
    struct { SECURITY_DESCRIPTOR Sd; ACL Acl; UCHAR Aces[128]; } *Block;
    UCHAR Everyone[SECURITY_MAX_SID_SIZE], AllPackages[SECURITY_MAX_SID_SIZE];

    Block = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Block));
    if (!Block)
        return NULL;
    RtlInitializeSid((PSID)Everyone, &World, 1);
    *RtlSubAuthoritySid((PSID)Everyone, 0) = SECURITY_WORLD_RID;
    RtlInitializeSid((PSID)AllPackages, &Packages, 2);
    *RtlSubAuthoritySid((PSID)AllPackages, 0) = SECURITY_APP_PACKAGE_BASE_RID;
    *RtlSubAuthoritySid((PSID)AllPackages, 1) = SECURITY_BUILTIN_PACKAGE_ANY_PACKAGE;
    if (!NT_SUCCESS(RtlCreateAcl(&Block->Acl, sizeof(ACL) + sizeof(Block->Aces), ACL_REVISION)) ||
        !NT_SUCCESS(RtlAddAccessAllowedAceEx(&Block->Acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                                             GENERIC_ALL, (PSID)Everyone)) ||
        !NT_SUCCESS(RtlAddAccessAllowedAceEx(&Block->Acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                                             GENERIC_ALL, (PSID)AllPackages)) ||
        !NT_SUCCESS(RtlCreateSecurityDescriptor(&Block->Sd, SECURITY_DESCRIPTOR_REVISION)) ||
        !NT_SUCCESS(RtlSetDaclSecurityDescriptor(&Block->Sd, TRUE, &Block->Acl, FALSE)))
    {
        HeapFree(GetProcessHeap(), 0, Block);
        return NULL;
    }
    return &Block->Sd;
}

typedef BOOL (WINAPI *PFN_CreateProcessAsUserW)(HANDLE, LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES,
                                                BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION);

/* A process whose token is a lowbox token creates none: the rows run in a child started with such a token */
static void TestNestingProcess(void)
{
    PFN_CreateProcessAsUserW pCreateProcessAsUserW =
        (PFN_CreateProcessAsUserW)GetProcAddress(LoadLibraryW(L"advapi32.dll"), "CreateProcessAsUserW");
    SID_AND_ATTRIBUTES Capability = { &Capability1, SE_GROUP_ENABLED };
    HANDLE Existing = OpenOwnToken(TOKEN_ALL_ACCESS), Lowbox = NULL, PlainPrimary = NULL, PlainImpersonation = NULL, File;
    WCHAR Self[MAX_PATH], Dir[MAX_PATH] = L"", Exe[MAX_PATH] = L"", Command[MAX_PATH * 2];
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    PSECURITY_DESCRIPTOR Sd;
    DWORD Code = 0, Wait;
    NTSTATUS Status;
    ULONG i;

    ok(pCreateProcessAsUserW != NULL, "no CreateProcessAsUserW\n");
    Sd = MakeOpenDescriptor();
    ok(Sd != NULL, "no descriptor\n");
    if (!pCreateProcessAsUserW || !Sd)
        goto Done;

    /* A copy of this program in a directory an AppContainer may read */
    GetModuleFileNameW(NULL, Self, RTL_NUMBER_OF(Self));
    GetSystemWindowsDirectoryW(Dir, RTL_NUMBER_OF(Dir));
    StringCchPrintfW(Dir + 3, RTL_NUMBER_OF(Dir) - 3, L"LowBoxNest%lu", GetCurrentProcessId());
    StringCchPrintfW(Exe, RTL_NUMBER_OF(Exe), L"%ls\\child.exe", Dir);
    Sa.lpSecurityDescriptor = Sd;
    ok(CreateDirectoryW(Dir, &Sa), "CreateDirectory %ls: %lu\n", Dir, GetLastError());
    ok(CopyFileW(Self, Exe, FALSE), "CopyFile: %lu\n", GetLastError());
    File = CreateFileW(Exe, WRITE_DAC, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "open the copy: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        goto Done;
    Status = NtSetSecurityObject(File, DACL_SECURITY_INFORMATION, Sd);
    ok_hex(Status, STATUS_SUCCESS);
    CloseHandle(File);

    Status = CreateLowBox(Existing, &Package1, 1, &Capability, 0, NULL, &Lowbox);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        Lowbox = NULL;
        goto Done;
    }
    Status = DuplicateAs(Existing, TokenPrimary, OBJ_INHERIT, &PlainPrimary);
    ok_hex(Status, STATUS_SUCCESS);
    Status = DuplicateAs(Existing, TokenImpersonation, OBJ_INHERIT, &PlainImpersonation);
    ok_hex(Status, STATUS_SUCCESS);

    StringCchPrintfW(Command, RTL_NUMBER_OF(Command), L"\"%ls\" NtCreateLowBoxToken child %lu %lu", Exe,
                     (ULONG)(ULONG_PTR)PlainPrimary, (ULONG)(ULONG_PTR)PlainImpersonation);
    if (!pCreateProcessAsUserW(Lowbox, Exe, Command, NULL, NULL, TRUE, 0, NULL, Dir, &Startup, &Info))
    {
        ok(0, "CreateProcessAsUser with the lowbox token: %lu\n", GetLastError());
        goto Done;
    }
    Wait = WaitForSingleObject(Info.hProcess, 60000);
    ok(Wait == WAIT_OBJECT_0, "the child did not end: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateProcess(Info.hProcess, 1);
        WaitForSingleObject(Info.hProcess, 10000);
    }
    GetExitCodeProcess(Info.hProcess, &Code);
    CloseHandle(Info.hThread);
    CloseHandle(Info.hProcess);
    ok((Code & ~(CHILD_ALL | CHILD_IMPERSONATED)) == CHILD_MARK && (Code & CHILD_ALL) == CHILD_ALL,
       "the child in the AppContainer: exit code 0x%lx, expected 0x%x (rows that do not hold: 0x%lx)\n",
       Code, CHILD_MARK | CHILD_ALL, ~Code & CHILD_ALL);
    trace("the child's impersonation of a plain token %s\n", (Code & CHILD_IMPERSONATED) ? "took" : "did not take");

Done:
    if (PlainImpersonation) NtClose(PlainImpersonation);
    if (PlainPrimary) NtClose(PlainPrimary);
    if (Lowbox) NtClose(Lowbox);
    NtClose(Existing);
    if (Exe[0])
    {
        for (i = 0; i < 50 && !DeleteFileW(Exe) && GetLastError() != ERROR_FILE_NOT_FOUND; i++)
            Sleep(100);
        RemoveDirectoryW(Dir);
    }
    if (Sd)
        HeapFree(GetProcessHeap(), 0, Sd);
}

START_TEST(NtCreateLowBoxToken)
{
    HANDLE Token;
    char **argv;
    int argc;

    pNtCreateLowBoxToken = (PFN_CreateLowBox)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateLowBoxToken");

    argc = winetest_get_mainargs(&argv);
    if (argc >= 5 && !strcmp(argv[2], "child"))
    {
        ExitProcess(pNtCreateLowBoxToken ? RunChild((HANDLE)(ULONG_PTR)strtoul(argv[3], NULL, 10),
                                                    (HANDLE)(ULONG_PTR)strtoul(argv[4], NULL, 10)) : 0);
        return;
    }

    /* A missing export is a failure, not a skip: a dropped export must not look green */
    ok(pNtCreateLowBoxToken != NULL, "NtCreateLowBoxToken is not exported by ntdll\n");
    if (!pNtCreateLowBoxToken)
        return;

    Token = OpenOwnToken(TOKEN_QUERY);
    CheckNotAppContainer(Token);
    NtClose(Token);

    TestParameters();
    TestRoundTrip();
    TestHandles();
    TestHalfwayFailure();
    TestDuplicateKeepsName();
    TestAccessInformation();
    TestPrivileges();
    TestCapabilityClasses();
    TestSourceToken();
    TestKeptState();
    TestNestingImpersonating();
    TestNestingProcess();
}
