/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for NtQuerySecurityAttributesToken
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

START_TEST(NtQuerySecurityAttributesToken)
{
    NTSTATUS Status;
    HANDLE Token, Event;
    ULONG ReturnLength;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"TSA://NoSuchAttributeForTest");
    UCHAR Buffer[1024];

    Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &Token);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    /* Inconsistent arguments */
    ReturnLength = 0x55;
    Status = NtQuerySecurityAttributesToken(Token, &Name, 0, Buffer, sizeof(Buffer), &ReturnLength);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = NtQuerySecurityAttributesToken(Token, NULL, 1, Buffer, sizeof(Buffer), &ReturnLength);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = NtQuerySecurityAttributesToken(Token, NULL, 0, Buffer, 0, &ReturnLength);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* An attribute the token does not have */
    ReturnLength = 0x55;
    Status = NtQuerySecurityAttributesToken(Token, &Name, 1, Buffer, sizeof(Buffer), &ReturnLength);
    ok_ntstatus(Status, STATUS_NOT_FOUND);
    ok_dec(ReturnLength, 0);

    /* The return length is required */
    Status = NtQuerySecurityAttributesToken(Token, &Name, 1, Buffer, sizeof(Buffer), NULL);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);

    /* Handles */
    Status = NtQuerySecurityAttributesToken(NULL, &Name, 1, Buffer, sizeof(Buffer), &ReturnLength);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);
    Status = NtCreateEvent(&Event, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtQuerySecurityAttributesToken(Event, &Name, 1, Buffer, sizeof(Buffer), &ReturnLength);
        ok_ntstatus(Status, STATUS_OBJECT_TYPE_MISMATCH);
        NtClose(Event);
    }
    NtClose(Token);
}
