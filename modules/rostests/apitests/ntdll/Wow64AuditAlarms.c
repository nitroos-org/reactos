/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The audit alarm services of an object access and the device wake up services from a 32-bit and from
 *              a 64-bit build of this test: the same calls give the same statuses (each is traced as
 *              "SVC <name> <case> <status>" so that the output of both builds can be compared); hostile arguments
 *              (unusable pointers, bad handles) raise no exception
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define BAD ((PVOID)(ULONG_PTR)0x10)

#define SVC(Name, Case, Status) \
    do { NTSTATUS _s = (Status); trace("SVC %s %s %08lx\n", Name, Case, (ULONG)_s); } while (0)

START_TEST(Wow64AuditAlarms)
{
    NTSTATUS Status;
    HANDLE Token = NULL;
    UNICODE_STRING Subsystem, Type, Object;
    struct { ULONG Count; ULONG Control; LUID_AND_ATTRIBUTES Privilege[1]; } Privileges;
    BOOLEAN GenerateOnClose;
    SECURITY_DESCRIPTOR Descriptor;
    PVOID HandleId = (PVOID)(ULONG_PTR)0x1234;

    RtlInitUnicodeString(&Subsystem, L"Test");
    RtlInitUnicodeString(&Type, L"File");
    RtlInitUnicodeString(&Object, L"C:\\test.txt");
    RtlZeroMemory(&Privileges, sizeof(Privileges));
    Privileges.Count = 1;
    Privileges.Privilege[0].Luid.LowPart = SE_SHUTDOWN_PRIVILEGE;
    RtlCreateSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION);

    Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &Token);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* device wake up: a handle that is no device */
    SVC("NtRequestDeviceWakeup", "process", NtRequestDeviceWakeup(NtCurrentProcess()));
    SVC("NtRequestDeviceWakeup", "badhandle", NtRequestDeviceWakeup((HANDLE)(LONG_PTR)-1234));
    SVC("NtCancelDeviceWakeupRequest", "process", NtCancelDeviceWakeupRequest(NtCurrentProcess()));
    SVC("NtCancelDeviceWakeupRequest", "badhandle", NtCancelDeviceWakeupRequest((HANDLE)(LONG_PTR)-1234));
    SVC("NtRequestWakeupLatency", "zero", NtRequestWakeupLatency(0));

    /* NtOpenObjectAuditAlarm */
    GenerateOnClose = 0x55;
    Status = NtOpenObjectAuditAlarm(&Subsystem, HandleId, &Type, &Object, &Descriptor, Token, FILE_READ_DATA,
                                    FILE_READ_DATA, (PPRIVILEGE_SET)&Privileges, FALSE, TRUE, &GenerateOnClose);
    SVC("NtOpenObjectAuditAlarm", "valid", Status);
    trace("SVC NtOpenObjectAuditAlarm generate %02x\n", GenerateOnClose);
    SVC("NtOpenObjectAuditAlarm", "badsubsystem", NtOpenObjectAuditAlarm(BAD, HandleId, &Type, &Object, &Descriptor, Token,
        FILE_READ_DATA, FILE_READ_DATA, NULL, FALSE, TRUE, &GenerateOnClose));
    SVC("NtOpenObjectAuditAlarm", "badtype", NtOpenObjectAuditAlarm(&Subsystem, HandleId, BAD, &Object, &Descriptor, Token,
        FILE_READ_DATA, FILE_READ_DATA, NULL, FALSE, TRUE, &GenerateOnClose));
    SVC("NtOpenObjectAuditAlarm", "badobject", NtOpenObjectAuditAlarm(&Subsystem, HandleId, &Type, BAD, &Descriptor, Token,
        FILE_READ_DATA, FILE_READ_DATA, NULL, FALSE, TRUE, &GenerateOnClose));
    SVC("NtOpenObjectAuditAlarm", "baddescriptor", NtOpenObjectAuditAlarm(&Subsystem, HandleId, &Type, &Object, BAD, Token,
        FILE_READ_DATA, FILE_READ_DATA, NULL, FALSE, TRUE, &GenerateOnClose));
    SVC("NtOpenObjectAuditAlarm", "badtoken", NtOpenObjectAuditAlarm(&Subsystem, HandleId, &Type, &Object, &Descriptor,
        (HANDLE)(LONG_PTR)-1234, FILE_READ_DATA, FILE_READ_DATA, NULL, FALSE, TRUE, &GenerateOnClose));
    SVC("NtOpenObjectAuditAlarm", "badprivileges", NtOpenObjectAuditAlarm(&Subsystem, HandleId, &Type, &Object, &Descriptor,
        Token, FILE_READ_DATA, FILE_READ_DATA, BAD, FALSE, TRUE, &GenerateOnClose));
    SVC("NtOpenObjectAuditAlarm", "badoutput", NtOpenObjectAuditAlarm(&Subsystem, HandleId, &Type, &Object, &Descriptor,
        Token, FILE_READ_DATA, FILE_READ_DATA, NULL, FALSE, TRUE, BAD));

    /* NtPrivilegedServiceAuditAlarm */
    SVC("NtPrivilegedServiceAuditAlarm", "valid", NtPrivilegedServiceAuditAlarm(&Subsystem, &Object, Token,
        (PPRIVILEGE_SET)&Privileges, TRUE));
    SVC("NtPrivilegedServiceAuditAlarm", "badsubsystem", NtPrivilegedServiceAuditAlarm(BAD, &Object, Token,
        (PPRIVILEGE_SET)&Privileges, TRUE));
    SVC("NtPrivilegedServiceAuditAlarm", "badservice", NtPrivilegedServiceAuditAlarm(&Subsystem, BAD, Token,
        (PPRIVILEGE_SET)&Privileges, TRUE));
    SVC("NtPrivilegedServiceAuditAlarm", "badprivileges", NtPrivilegedServiceAuditAlarm(&Subsystem, &Object, Token,
        BAD, TRUE));
    SVC("NtPrivilegedServiceAuditAlarm", "badtoken", NtPrivilegedServiceAuditAlarm(&Subsystem, &Object,
        (HANDLE)(LONG_PTR)-1234, (PPRIVILEGE_SET)&Privileges, TRUE));

    /* NtPrivilegeObjectAuditAlarm */
    SVC("NtPrivilegeObjectAuditAlarm", "valid", NtPrivilegeObjectAuditAlarm(&Subsystem, HandleId, Token, FILE_READ_DATA,
        (PPRIVILEGE_SET)&Privileges, TRUE));
    SVC("NtPrivilegeObjectAuditAlarm", "badsubsystem", NtPrivilegeObjectAuditAlarm(BAD, HandleId, Token, FILE_READ_DATA,
        (PPRIVILEGE_SET)&Privileges, TRUE));
    SVC("NtPrivilegeObjectAuditAlarm", "badprivileges", NtPrivilegeObjectAuditAlarm(&Subsystem, HandleId, Token,
        FILE_READ_DATA, BAD, TRUE));
    SVC("NtPrivilegeObjectAuditAlarm", "badtoken", NtPrivilegeObjectAuditAlarm(&Subsystem, HandleId,
        (HANDLE)(LONG_PTR)-1234, FILE_READ_DATA, (PPRIVILEGE_SET)&Privileges, TRUE));

    if (Token)
        NtClose(Token);
}
