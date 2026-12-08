/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     NtCreateNamedPipeFile with an empty name relative to a server end of a pipe: one more instance of
 *              that pipe, without the access check of its descriptor (a NitroOS extension, used by rpcrt4)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * What Windows does with such a call is not measured; the rows here are the rule of this system. Every call that
 * names the pipe, and every other relative call, is unchanged: a client end or another name as the root gives
 * STATUS_OBJECT_NAME_INVALID.
 */

#include "precomp.h"

#define PIPE_NAME L"\\??\\pipe\\npfs_server_end_instance"

static
NTSTATUS
CreatePipe_(PHANDLE Pipe, HANDLE Root, PCWSTR Name, ACCESS_MASK Access, ULONG Disposition, ULONG MaxInstances,
            PSECURITY_DESCRIPTOR Descriptor)
{
    UNICODE_STRING String = { 0, 0, NULL };
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    LARGE_INTEGER Timeout;

    if (Name)
        RtlInitUnicodeString(&String, Name);
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE, Root, Descriptor);
    Timeout.QuadPart = -500000;
    *Pipe = NULL;
    return NtCreateNamedPipeFile(Pipe, Access, &Attributes, &Io, FILE_SHARE_READ | FILE_SHARE_WRITE, Disposition,
                                 FILE_SYNCHRONOUS_IO_NONALERT, FILE_PIPE_MESSAGE_TYPE, FILE_PIPE_MESSAGE_MODE,
                                 FILE_PIPE_QUEUE_OPERATION, MaxInstances, 4096, 4096, &Timeout);
}

static
HANDLE
Connect(VOID)
{
    return CreateFileW(L"\\\\.\\pipe\\npfs_server_end_instance", GENERIC_READ | GENERIC_WRITE, 0, NULL,
                       OPEN_EXISTING, 0, NULL);
}

/* A descriptor that grants Everyone what a client needs and nobody FILE_CREATE_PIPE_INSTANCE */
static
PSECURITY_DESCRIPTOR
ClientOnlyDescriptor(VOID)
{
    static SID_IDENTIFIER_AUTHORITY World = {SECURITY_WORLD_SID_AUTHORITY};
    static UCHAR Buffer[sizeof(SECURITY_DESCRIPTOR) + 256];
    PSECURITY_DESCRIPTOR Sd = (PSECURITY_DESCRIPTOR)Buffer;
    PACL Acl = (PACL)(Buffer + sizeof(SECURITY_DESCRIPTOR));
    UCHAR SidBuffer[SECURITY_MAX_SID_SIZE];
    PSID Sid = (PSID)SidBuffer;

    RtlInitializeSid(Sid, &World, 1);
    *RtlSubAuthoritySid(Sid, 0) = SECURITY_WORLD_RID;
    RtlCreateSecurityDescriptor(Sd, SECURITY_DESCRIPTOR_REVISION);
    RtlCreateAcl(Acl, 256, ACL_REVISION);
    RtlAddAccessAllowedAce(Acl, ACL_REVISION,
                           FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_EA | FILE_WRITE_EA | FILE_READ_ATTRIBUTES |
                           FILE_WRITE_ATTRIBUTES | SYNCHRONIZE | READ_CONTROL, Sid);
    RtlSetDaclSecurityDescriptor(Sd, TRUE, Acl, FALSE);
    return Sd;
}

START_TEST(NpfsServerEndInstance)
{
    HANDLE Server, Second, Third, Client, Client2, Duplicate, Bad;
    FILE_PIPE_LOCAL_INFORMATION Info;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;

    /* The first instance, by name, with a descriptor that gives nobody FILE_CREATE_PIPE_INSTANCE (not even its
       creator: a second instance by name is refused) */
    Status = CreatePipe_(&Server, NULL, PIPE_NAME, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_CREATE, MAXULONG,
                         ClientOnlyDescriptor());
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = CreatePipe_(&Bad, NULL, PIPE_NAME, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, MAXULONG, NULL);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    if (NT_SUCCESS(Status))
        NtClose(Bad);

    /* Relative to the server end, an empty name: a further instance of the same pipe, a server end */
    Status = CreatePipe_(&Second, Server, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, MAXULONG, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtQueryInformationFile(Second, &Io, &Info, sizeof(Info), FilePipeLocalInformation);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            ok_eq_ulong(Info.NamedPipeEnd, FILE_PIPE_SERVER_END);
            ok_eq_ulong(Info.CurrentInstances, 2UL);
        }
    }
    else
    {
        Second = NULL;
    }

    /* Two clients: one for each instance */
    Client = Connect();
    ok(Client != INVALID_HANDLE_VALUE, "first client: %lu\n", GetLastError());
    Client2 = Connect();
    ok(Client2 != INVALID_HANDLE_VALUE, "second client: %lu\n", GetLastError());

    /* Relative to a client end: refused as before */
    if (Client != INVALID_HANDLE_VALUE)
    {
        Status = CreatePipe_(&Bad, Client, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, MAXULONG, NULL);
        ok_ntstatus(Status, STATUS_OBJECT_NAME_INVALID);
        if (NT_SUCCESS(Status))
            NtClose(Bad);
    }

    /* Relative to the server end with a name: refused as before */
    Status = CreatePipe_(&Bad, Server, L"x", GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, MAXULONG, NULL);
    ok_ntstatus(Status, STATUS_OBJECT_NAME_INVALID);
    if (NT_SUCCESS(Status))
        NtClose(Bad);

    /* Only the rights of a server end: no WRITE_DAC, WRITE_OWNER, DELETE, MAXIMUM_ALLOWED */
    Status = CreatePipe_(&Bad, Server, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE | WRITE_DAC, FILE_OPEN_IF, MAXULONG, NULL);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    if (NT_SUCCESS(Status))
        NtClose(Bad);
    Status = CreatePipe_(&Bad, Server, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE | WRITE_OWNER, FILE_OPEN_IF, MAXULONG, NULL);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    if (NT_SUCCESS(Status))
        NtClose(Bad);
    Status = CreatePipe_(&Bad, Server, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE | DELETE, FILE_OPEN_IF, MAXULONG, NULL);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    if (NT_SUCCESS(Status))
        NtClose(Bad);
    Status = CreatePipe_(&Bad, Server, NULL, MAXIMUM_ALLOWED, FILE_OPEN_IF, MAXULONG, NULL);
    ok(!NT_SUCCESS(Status), "MAXIMUM_ALLOWED: 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
        NtClose(Bad);

    /* FILE_CREATE is refused for an instance of a pipe that exists, as by name */
    Status = CreatePipe_(&Bad, Server, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_CREATE, MAXULONG, NULL);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    if (NT_SUCCESS(Status))
        NtClose(Bad);

    /* A duplicate of the server end is a server end: the server hands the right on with it (intended: whoever the
       server gives its handle to may serve its clients, as it could with the handle itself) */
    ok(DuplicateHandle(GetCurrentProcess(), Server, GetCurrentProcess(), &Duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS),
       "DuplicateHandle failed %lu\n", GetLastError());
    Status = CreatePipe_(&Third, Duplicate, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, MAXULONG, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
        NtClose(Third);
    NtClose(Duplicate);

    if (Client != INVALID_HANDLE_VALUE)
        CloseHandle(Client);
    if (Client2 != INVALID_HANDLE_VALUE)
        CloseHandle(Client2);
    if (Second)
        NtClose(Second);
    NtClose(Server);

    /* The limit of instances holds: a pipe of one instance gets no second one */
    Status = CreatePipe_(&Server, NULL, PIPE_NAME, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_CREATE, 1, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = CreatePipe_(&Bad, Server, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, 1, NULL);
        ok_ntstatus(Status, STATUS_INSTANCE_NOT_AVAILABLE);
        if (NT_SUCCESS(Status))
            NtClose(Bad);
        NtClose(Server);
    }
}
