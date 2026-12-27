/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoErrorLogPort test, kernel part: a client of the event log service's error log port
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The event log service accepts only the System process on \ErrorLogPort, so the client runs in a system
 * thread. It connects, closes its port and connects again. The second connection must be accepted: the
 * service has to listen again after its client is gone. (IoErrorLogPort_user.c starts the service anew
 * before the test, so that the kernel's own error logger does not hold the connection.)
 */

#include <kmt_test.h>

/* Exported by the kernel, declared by no driver header */
NTSYSAPI
NTSTATUS
NTAPI
ZwConnectPort(
    _Out_ PHANDLE PortHandle,
    _In_ PUNICODE_STRING PortName,
    _In_ PSECURITY_QUALITY_OF_SERVICE SecurityQos,
    _Inout_opt_ PVOID ClientView,
    _Inout_opt_ PVOID ServerView,
    _Out_opt_ PULONG MaxMessageLength,
    _Inout_opt_ PVOID ConnectionInformation,
    _Inout_opt_ PULONG ConnectionInformationLength);

#define CONNECTIONS 3
#define WAIT_SECONDS 20

/* Static: a thread whose connection request is never answered outlives the test call */
static NTSTATUS ConnectStatus[CONNECTIONS];
static KEVENT Connected[CONNECTIONS];

static
VOID
NTAPI
ClientThreadRoutine(
    _In_ PVOID Context)
{
    UNICODE_STRING PortName = RTL_CONSTANT_STRING(L"\\ErrorLogPort");
    SECURITY_QUALITY_OF_SERVICE Qos;
    HANDLE Port;
    ULONG i;

    UNREFERENCED_PARAMETER(Context);

    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityIdentification;
    Qos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    Qos.EffectiveOnly = TRUE;

    for (i = 0; i < CONNECTIONS; i++)
    {
        ConnectStatus[i] = ZwConnectPort(&Port, &PortName, &Qos, NULL, NULL, NULL, NULL, NULL);
        KeSetEvent(&Connected[i], IO_NO_INCREMENT, FALSE);
        if (!NT_SUCCESS(ConnectStatus[i]))
            break;
        ZwClose(Port);
    }
}

START_TEST(IoErrorLogPort)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    LARGE_INTEGER Timeout;
    HANDLE ClientThread;
    NTSTATUS Status;
    ULONG i;

    for (i = 0; i < CONNECTIONS; i++)
    {
        ConnectStatus[i] = STATUS_PENDING;
        KeInitializeEvent(&Connected[i], NotificationEvent, FALSE);
    }

    InitializeObjectAttributes(&ObjectAttributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&ClientThread, SYNCHRONIZE, &ObjectAttributes, NULL, NULL,
                                  ClientThreadRoutine, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    for (i = 0; i < CONNECTIONS; i++)
    {
        Timeout.QuadPart = -10000LL * 1000 * WAIT_SECONDS;
        Status = KeWaitForSingleObject(&Connected[i], Executive, KernelMode, FALSE, &Timeout);
        ok(Status == STATUS_SUCCESS, "Connection %lu was not answered in %d s\n", i + 1, WAIT_SECONDS);
        if (Status != STATUS_SUCCESS)
            break; /* The user part ends the service, which fails the request and so ends the thread */
        ok(ConnectStatus[i] == STATUS_SUCCESS, "Connection %lu: 0x%08lx\n", i + 1, ConnectStatus[i]);
        if (!NT_SUCCESS(ConnectStatus[i]))
            break;
    }

    if (Status == STATUS_SUCCESS)
    {
        Status = ZwWaitForSingleObject(ClientThread, FALSE, &Timeout);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }
    ZwClose(ClientThread);
}
