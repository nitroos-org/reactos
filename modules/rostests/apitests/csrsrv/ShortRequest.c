/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The subsystem server refuses a request that ends before the CSR header and answers a request that
 *              carries it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <apitest.h>
#include <ndk/ntndk.h>
#include <reactos/subsys/csr/csrmsg.h>
#include <stdio.h>
#include <string.h>

/* the handle of the process's connection to the server: the one port handle that answers a request of an API
   number no server DLL has with STATUS_ILLEGAL_FUNCTION */
static HANDLE FindApiPort(void)
{
    ULONG Handle;

    for (Handle = 4; Handle < 0x4000; Handle += 4)
    {
        BYTE Buffer[512];
        POBJECT_TYPE_INFORMATION Type = (POBJECT_TYPE_INFORMATION)Buffer;
        CSR_API_MESSAGE Message;
        NTSTATUS Status;

        if (!NT_SUCCESS(NtQueryObject((HANDLE)(ULONG_PTR)Handle, ObjectTypeInformation, Buffer, sizeof(Buffer), NULL)))
            continue;
        if (Type->TypeName.Length != 4 * sizeof(WCHAR) || _wcsnicmp(Type->TypeName.Buffer, L"Port", 4))
            continue;

        memset(&Message, 0, sizeof(Message));
        Message.Header.u1.s1.TotalLength = FIELD_OFFSET(CSR_API_MESSAGE, Data);
        Message.Header.u1.s1.DataLength = FIELD_OFFSET(CSR_API_MESSAGE, Data) - sizeof(PORT_MESSAGE);
        Message.ApiNumber = CSR_CREATE_API_NUMBER(0x7f, 0);
        Status = NtRequestWaitReplyPort((HANDLE)(ULONG_PTR)Handle, &Message.Header, &Message.Header);
        if (NT_SUCCESS(Status) && Message.Status == STATUS_ILLEGAL_FUNCTION)
            return (HANDLE)(ULONG_PTR)Handle;
    }
    return NULL;
}

START_TEST(ShortRequest)
{
    HANDLE Port = FindApiPort();
    CSR_API_MESSAGE Message;
    NTSTATUS Status;
    ULONG Short;

    if (!Port)
    {
        skip("the connection to the subsystem server was not found\n");
        return;
    }

    /* requests that end inside the CSR header, from the bare port header to just before the data */
    for (Short = 0; Short < FIELD_OFFSET(CSR_API_MESSAGE, Data) - sizeof(PORT_MESSAGE); Short += 4)
    {
        memset(&Message, 0xCC, sizeof(Message));
        Message.Header.u2.ZeroInit = 0;
        Message.Header.u1.s1.DataLength = (CSHORT)Short;
        Message.Header.u1.s1.TotalLength = (CSHORT)(sizeof(PORT_MESSAGE) + Short);
        Message.ApiNumber = 0;
        Status = NtRequestWaitReplyPort(Port, &Message.Header, &Message.Header);
        ok(NT_SUCCESS(Status), "the request of %lu data bytes returned 0x%lx\n", Short, Status);
        ok(Message.Status == STATUS_INFO_LENGTH_MISMATCH,
           "the request of %lu data bytes was answered with 0x%lx\n", Short, Message.Status);
    }

    /* the server still answers a whole request after them */
    memset(&Message, 0, sizeof(Message));
    Message.Header.u1.s1.TotalLength = FIELD_OFFSET(CSR_API_MESSAGE, Data);
    Message.Header.u1.s1.DataLength = FIELD_OFFSET(CSR_API_MESSAGE, Data) - sizeof(PORT_MESSAGE);
    Message.ApiNumber = CSR_CREATE_API_NUMBER(0x7f, 0);
    Status = NtRequestWaitReplyPort(Port, &Message.Header, &Message.Header);
    ok(NT_SUCCESS(Status) && Message.Status == STATUS_ILLEGAL_FUNCTION,
       "a whole request returned 0x%lx, answered 0x%lx\n", Status, Message.Status);
}
