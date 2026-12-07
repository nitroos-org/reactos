/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test registry opens that the key's descriptor denies
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A volatile key whose DACL grants everybody KEY_READ only. Several threads open it for KEY_SET_VALUE
 * (denied: STATUS_ACCESS_DENIED every time) and for KEY_READ (granted) in turns; the key stays usable
 * and can be deleted afterwards. A denied open makes a key body and frees it again inside the kernel: the
 * body must not be written after that (a kernel that poisons freed pool blocks stops otherwise).
 */

#include "precomp.h"

#define KEY_NAME   L"NtOpenKeyDeniedTest"
#define THREADS    4
#define ROUNDS     500

static HANDLE RootKey;
static LONG Denied, Granted, Other;
static NTSTATUS OtherStatus;

static
NTSTATUS
OpenTestKey(
    _Out_ PHANDLE Key,
    _In_ ACCESS_MASK Access)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(KEY_NAME);
    OBJECT_ATTRIBUTES Attributes;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, RootKey, NULL);
    return NtOpenKey(Key, Access, &Attributes);
}

static
DWORD
WINAPI
DeniedOpenThread(
    _In_ PVOID Parameter)
{
    ULONG i;
    HANDLE Key;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Parameter);

    for (i = 0; i < ROUNDS; i++)
    {
        Status = OpenTestKey(&Key, KEY_SET_VALUE);
        if (Status == STATUS_ACCESS_DENIED)
            InterlockedIncrement(&Denied);
        else
        {
            InterlockedIncrement(&Other);
            OtherStatus = Status;
            if (NT_SUCCESS(Status))
                NtClose(Key);
        }

        Status = OpenTestKey(&Key, KEY_READ);
        if (NT_SUCCESS(Status))
        {
            InterlockedIncrement(&Granted);
            NtClose(Key);
        }
        else
        {
            InterlockedIncrement(&Other);
            OtherStatus = Status;
        }
    }
    return 0;
}

START_TEST(NtOpenKeyDenied)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(KEY_NAME);
    OBJECT_ATTRIBUTES Attributes;
    SID_IDENTIFIER_AUTHORITY WorldAuthority = { SECURITY_WORLD_SID_AUTHORITY };
    ULONG SidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    ULONG AclBuffer[64];
    PSID World = (PSID)SidBuffer;
    PACL Dacl = (PACL)AclBuffer;
    SECURITY_DESCRIPTOR Sd, OpenSd;
    HANDLE Key, Threads[THREADS];
    KEY_BASIC_INFORMATION Info[4];
    ULONG Length, i;
    NTSTATUS Status;

    Status = RtlOpenCurrentUser(KEY_ALL_ACCESS, &RootKey);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    /* Everybody: KEY_READ, nothing else */
    RtlInitializeSid(World, &WorldAuthority, 1);
    *RtlSubAuthoritySid(World, 0) = SECURITY_WORLD_RID;
    ok_ntstatus(RtlCreateAcl(Dacl, sizeof(AclBuffer), ACL_REVISION), STATUS_SUCCESS);
    ok_ntstatus(RtlAddAccessAllowedAce(Dacl, ACL_REVISION, KEY_READ, World), STATUS_SUCCESS);
    ok_ntstatus(RtlCreateSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION), STATUS_SUCCESS);
    ok_ntstatus(RtlSetDaclSecurityDescriptor(&Sd, TRUE, Dacl, FALSE), STATUS_SUCCESS);

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, RootKey, &Sd);
    Status = NtCreateKey(&Key, KEY_READ, &Attributes, 0, NULL, REG_OPTION_VOLATILE, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        NtClose(RootKey);
        return;
    }
    NtClose(Key);

    /* One denied open, one granted open */
    Status = OpenTestKey(&Key, KEY_SET_VALUE);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    if (NT_SUCCESS(Status))
        NtClose(Key);
    Status = OpenTestKey(&Key, KEY_READ);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
        NtClose(Key);

    /* Many of both from several threads at once */
    Denied = Granted = Other = 0;
    for (i = 0; i < THREADS; i++)
    {
        Threads[i] = CreateThread(NULL, 0, DeniedOpenThread, NULL, 0, NULL);
        ok(Threads[i] != NULL, "CreateThread failed: %lu\n", GetLastError());
    }
    for (i = 0; i < THREADS; i++)
    {
        if (!Threads[i])
            continue;
        ok(WaitForSingleObject(Threads[i], 120000) == WAIT_OBJECT_0, "thread %lu did not finish\n", i);
        CloseHandle(Threads[i]);
    }
    ok(Denied == THREADS * ROUNDS, "denied opens: %ld of %d\n", Denied, THREADS * ROUNDS);
    ok(Granted == THREADS * ROUNDS, "granted opens: %ld of %d\n", Granted, THREADS * ROUNDS);
    ok(Other == 0, "other results: %ld (last 0x%lx)\n", Other, OtherStatus);

    /* The key is still there and usable */
    Status = OpenTestKey(&Key, KEY_READ);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtQueryKey(Key, KeyBasicInformation, Info, sizeof(Info), &Length);
        ok_ntstatus(Status, STATUS_SUCCESS);
        NtClose(Key);
    }

    /* Owner: may change the DACL; then delete the key */
    Status = OpenTestKey(&Key, WRITE_DAC);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        RtlCreateSecurityDescriptor(&OpenSd, SECURITY_DESCRIPTOR_REVISION);
        RtlSetDaclSecurityDescriptor(&OpenSd, TRUE, NULL, FALSE);
        ok_ntstatus(NtSetSecurityObject(Key, DACL_SECURITY_INFORMATION, &OpenSd), STATUS_SUCCESS);
        NtClose(Key);
    }
    Status = OpenTestKey(&Key, DELETE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_ntstatus(NtDeleteKey(Key), STATUS_SUCCESS);
        NtClose(Key);
    }
    NtClose(RootKey);
}
