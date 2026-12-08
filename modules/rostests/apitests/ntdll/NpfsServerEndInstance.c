/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     NtCreateNamedPipeFile with an empty name relative to a server end of a pipe, in the process that made
 *              that server end: one more instance of that pipe, without the access check of its descriptor (a NitroOS
 *              extension, used by rpcrt4)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * What Windows does with such a call is not measured; the rows here are the rule of this system. Every call that
 * names the pipe, and every other relative call, is unchanged: a client end or another name as the root gives
 * STATUS_OBJECT_NAME_INVALID.
 */

#include "precomp.h"
#include <stdlib.h>
#include <string.h>

/* NamedPipeState of FILE_PIPE_LOCAL_INFORMATION (ntifs.h) */
#ifndef FILE_PIPE_DISCONNECTED_STATE
#define FILE_PIPE_DISCONNECTED_STATE 0x00000001
#define FILE_PIPE_LISTENING_STATE    0x00000002
#define FILE_PIPE_CONNECTED_STATE    0x00000003
#define FILE_PIPE_CLOSING_STATE      0x00000004
#endif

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

/* The state of an instance, or MAXULONG when it cannot be queried */
static
ULONG
PipeState(HANDLE Pipe)
{
    FILE_PIPE_LOCAL_INFORMATION Info;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;

    Status = NtQueryInformationFile(Pipe, &Io, &Info, sizeof(Info), FilePipeLocalInformation);
    return NT_SUCCESS(Status) ? Info.NamedPipeState : MAXULONG;
}

/* The instances of the pipe of a server end, or MAXULONG when they cannot be queried */
static
ULONG
PipeInstances(HANDLE Pipe)
{
    FILE_PIPE_LOCAL_INFORMATION Info;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;

    Status = NtQueryInformationFile(Pipe, &Io, &Info, sizeof(Info), FilePipeLocalInformation);
    return NT_SUCCESS(Status) ? Info.CurrentInstances : MAXULONG;
}

static const PCSTR RootRights[] = { "all the rights of the server end", "SYNCHRONIZE", "FILE_READ_ATTRIBUTES",
                                    "GENERIC_READ", "no right" };
static const ACCESS_MASK RootMasks[] = { 0, SYNCHRONIZE, FILE_READ_ATTRIBUTES, GENERIC_READ, 0 };

/* The child: server ends of its parent's pipe, inherited with the rights of RootRights; none makes an instance */
static
VOID
Child(int argc, char **argv)
{
    HANDLE Root, Bad;
    NTSTATUS Status;
    int i;

    ok(argc == 3 + _countof(RootRights), "the child got %d arguments\n", argc);
    for (i = 3; i < argc && i - 3 < (int)_countof(RootRights); i++)
    {
        Root = (HANDLE)(ULONG_PTR)strtoul(argv[i], NULL, 16);
        Status = CreatePipe_(&Bad, Root, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, MAXULONG, NULL);
        ok(Status == STATUS_OBJECT_NAME_INVALID, "another process, a server end with %s: 0x%lx\n", RootRights[i - 3],
           Status);
        if (NT_SUCCESS(Status))
            NtClose(Bad);
    }
}

/*
 * Server ends handed to another process (inherited; a duplicate or inheritance is how a server end leaves its process),
 * with all the rights and with fewer: the object manager asks a root handle for no right, so the rule is the process
 * that made the server end. Another process gets what it got before the rule: STATUS_OBJECT_NAME_INVALID.
 */
static
VOID
OtherProcess(HANDLE Server)
{
    HANDLE Handles[_countof(RootRights)];
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    CHAR Exe[MAX_PATH], CommandLine[MAX_PATH + 160];
    ULONG Instances, i;
    BOOL Made = TRUE;

    GetModuleFileNameA(NULL, Exe, sizeof(Exe));
    sprintf(CommandLine, "\"%s\" NpfsServerEndInstance child", Exe);
    for (i = 0; i < _countof(RootRights); i++)
    {
        Handles[i] = NULL;
        if (!DuplicateHandle(GetCurrentProcess(), Server, GetCurrentProcess(), &Handles[i], RootMasks[i], TRUE,
                             i == 0 ? DUPLICATE_SAME_ACCESS : 0))
        {
            ok(0, "DuplicateHandle (%s) failed %lu\n", RootRights[i], GetLastError());
            Made = FALSE;
        }
        sprintf(CommandLine + strlen(CommandLine), " %lx", (ULONG)(ULONG_PTR)Handles[i]);
    }

    /* The same process: a duplicate with fewer rights is no boundary, the process holds the server end itself */
    if (Made)
    {
        HANDLE Bad;
        NTSTATUS Status;

        Status = CreatePipe_(&Bad, Handles[1], NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, MAXULONG,
                             NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
            NtClose(Bad);
    }

    Instances = PipeInstances(Server);
    if (Made && CreateProcessA(Exe, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &Si, &Pi))
    {
        winetest_wait_child_process(Pi.hProcess);
        CloseHandle(Pi.hThread);
        CloseHandle(Pi.hProcess);
        ok_eq_ulong(PipeInstances(Server), Instances);
    }
    else if (Made)
    {
        ok(0, "CreateProcess failed %lu\n", GetLastError());
    }
    for (i = 0; i < _countof(RootRights); i++)
    {
        if (Handles[i])
            CloseHandle(Handles[i]);
    }
}

/*
 * The process that made the server end, its thread impersonating a restricted token (restricting SID Everyone, no
 * privileges: what a sandbox has): by name no instance, through the server end one (the process is the right, not the
 * token).
 */
static
VOID
RestrictedThread(HANDLE Server)
{
    static SID_IDENTIFIER_AUTHORITY World = {SECURITY_WORLD_SID_AUTHORITY};
    UCHAR SidBuffer[SECURITY_MAX_SID_SIZE];
    PSID Sid = (PSID)SidBuffer;
    TOKEN_GROUPS Restrict;
    SECURITY_QUALITY_OF_SERVICE Qos;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Token, Restricted = NULL, Impersonation = NULL, None = NULL, Pipe;
    NTSTATUS Status;

    Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Token);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    RtlInitializeSid(Sid, &World, 1);
    *RtlSubAuthoritySid(Sid, 0) = SECURITY_WORLD_RID;
    Restrict.GroupCount = 1;
    Restrict.Groups[0].Sid = Sid;
    Restrict.Groups[0].Attributes = 0;
    Status = NtFilterToken(Token, 0x1 /* DISABLE_MAX_PRIVILEGE */, NULL, NULL, &Restrict, &Restricted);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Qos.Length = sizeof(Qos);
        Qos.ImpersonationLevel = SecurityImpersonation;
        Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
        Qos.EffectiveOnly = FALSE;
        InitializeObjectAttributes(&Attributes, NULL, 0, NULL, NULL);
        Attributes.SecurityQualityOfService = &Qos;
        Status = NtDuplicateToken(Restricted, TOKEN_IMPERSONATE | TOKEN_QUERY, &Attributes, FALSE, TokenImpersonation,
                                  &Impersonation);
        ok_ntstatus(Status, STATUS_SUCCESS);
    }
    if (Impersonation)
    {
        Status = NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken, &Impersonation,
                                        sizeof(Impersonation));
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            Status = CreatePipe_(&Pipe, NULL, PIPE_NAME, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF,
                                 MAXULONG, NULL);
            ok_ntstatus(Status, STATUS_ACCESS_DENIED);
            if (NT_SUCCESS(Status))
                NtClose(Pipe);
            Status = CreatePipe_(&Pipe, Server, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF,
                                 MAXULONG, NULL);
            ok_ntstatus(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
                NtClose(Pipe);
            NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken, &None, sizeof(None));
        }
        NtClose(Impersonation);
    }
    if (Restricted)
        NtClose(Restricted);
    NtClose(Token);
}

/* The state of the root does not matter: listening, disconnected (rpcrt4's anchor), connected, closing */
static
VOID
RootStates(VOID)
{
    HANDLE Server, Second, Third, Client;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;

    Status = CreatePipe_(&Server, NULL, PIPE_NAME, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_CREATE, MAXULONG,
                         NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = NtFsControlFile(Server, NULL, NULL, NULL, &Io, FSCTL_PIPE_DISCONNECT, NULL, 0, NULL, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(PipeState(Server), (ULONG)FILE_PIPE_DISCONNECTED_STATE);

    /* Only a disconnected instance: a client finds none free (as for a busy pipe) and is not put through to it */
    Client = Connect();
    ok(Client == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY,
       "a client of a disconnected instance only: %p, %lu\n", Client, GetLastError());
    if (Client != INVALID_HANDLE_VALUE)
        CloseHandle(Client);

    /* Through the disconnected root; the client gets the new instance, the root stays disconnected */
    Status = CreatePipe_(&Second, Server, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, MAXULONG, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        NtClose(Server);
        return;
    }
    Client = Connect();
    ok(Client != INVALID_HANDLE_VALUE, "a client of the instance made through a disconnected root: %lu\n",
       GetLastError());
    ok_eq_ulong(PipeState(Server), (ULONG)FILE_PIPE_DISCONNECTED_STATE);
    ok_eq_ulong(PipeState(Second), (ULONG)FILE_PIPE_CONNECTED_STATE);

    /* Through a connected root */
    Status = CreatePipe_(&Third, Second, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, MAXULONG, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
        NtClose(Third);

    /* Through a closing root (its client is gone) */
    if (Client != INVALID_HANDLE_VALUE)
    {
        CloseHandle(Client);
        ok_eq_ulong(PipeState(Second), (ULONG)FILE_PIPE_CLOSING_STATE);
        Status = CreatePipe_(&Third, Second, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, MAXULONG,
                             NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
            NtClose(Third);
    }
    NtClose(Second);
    NtClose(Server);
}

/* The limit of instances counts the instances made through a server end, also for an instance made by name */
static
VOID
InstanceLimit(VOID)
{
    HANDLE Server, Second, Bad;
    NTSTATUS Status;

    Status = CreatePipe_(&Server, NULL, PIPE_NAME, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_CREATE, 2, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = CreatePipe_(&Second, Server, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, 2, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = CreatePipe_(&Bad, Server, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, 2, NULL);
    ok_ntstatus(Status, STATUS_INSTANCE_NOT_AVAILABLE);
    if (NT_SUCCESS(Status))
        NtClose(Bad);
    Status = CreatePipe_(&Bad, NULL, PIPE_NAME, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, 2, NULL);
    ok_ntstatus(Status, STATUS_INSTANCE_NOT_AVAILABLE);
    if (NT_SUCCESS(Status))
        NtClose(Bad);

    /* A closed instance frees its place */
    if (Second)
    {
        NtClose(Second);
        Status = CreatePipe_(&Second, Server, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, 2, NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
            NtClose(Second);
    }
    NtClose(Server);
}

START_TEST(NpfsServerEndInstance)
{
    HANDLE Server, Second, Third, Client, Client2, Duplicate, Bad;
    FILE_PIPE_LOCAL_INFORMATION Info;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    int argc;
    char **argv;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        Child(argc, argv);
        return;
    }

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

    /* A duplicate of the server end in the process that made it is a server end of that process */
    ok(DuplicateHandle(GetCurrentProcess(), Server, GetCurrentProcess(), &Duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS),
       "DuplicateHandle failed %lu\n", GetLastError());
    Status = CreatePipe_(&Third, Duplicate, NULL, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_OPEN_IF, MAXULONG, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
        NtClose(Third);
    NtClose(Duplicate);

    /* Handed to another process, with all or fewer rights: no instance there */
    OtherProcess(Server);

    /* The same process with a restricted token */
    RestrictedThread(Server);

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

    InstanceLimit();
    RootStates();
}
