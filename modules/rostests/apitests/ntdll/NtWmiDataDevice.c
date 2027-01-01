/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The WMI data device answers the requests it does not serve with an error status:
 *              an unknown device control code and the two trace codes, for the test process and
 *              for a thread with a restricted token. A register request only reads the object
 *              attributes of its caller. Each request reports the length of what it wrote.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winioctl.h>
#include <wmistr.h>
#include <wmiioctl.h>

/* A code of the device's type that no request has */
#define IOCTL_WMI_NOT_A_REQUEST CTL_CODE(FILE_DEVICE_UNKNOWN, 0x7F5, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* The input of a register request, as the device reads it */
typedef struct _REGISTER_GUIDS
{
    POBJECT_ATTRIBUTES ObjectAttributes;
    ULONG Unknown[5];
    WMIREGINFOW RegInfo;    /* followed by its GUID entries */
} REGISTER_GUIDS;

#define REGISTER_GUIDS_SIZE (sizeof(REGISTER_GUIDS) + sizeof(WMIREGGUIDW))

/* The length of the result of a register request */
#define REGISTER_RESULT_LENGTH 24

/* A request the device accepts and ignores */
#define IOCTL_WMI_NO_DATA CTL_CODE(FILE_DEVICE_UNKNOWN, 0x5A, METHOD_BUFFERED, FILE_WRITE_ACCESS)

/* The returned length of the last request */
static ULONG_PTR ReturnedLength;

static HANDLE OpenDataDevice(ACCESS_MASK Access, NTSTATUS *OutStatus)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\WMIDataDevice");
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Device = NULL;

    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    *OutStatus = NtOpenFile(&Device,
                            Access | SYNCHRONIZE,
                            &ObjectAttributes,
                            &Iosb,
                            FILE_SHARE_READ | FILE_SHARE_WRITE,
                            FILE_SYNCHRONOUS_IO_NONALERT);
    return NT_SUCCESS(*OutStatus) ? Device : NULL;
}

static NTSTATUS Control(HANDLE Device, ULONG Code, PVOID In, ULONG InLength, PVOID Out, ULONG OutLength)
{
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    Iosb.Status = 0x55555555;
    Iosb.Information = 0x55555555;
    Status = NtDeviceIoControlFile(Device, NULL, NULL, NULL, &Iosb, Code, In, InLength, Out, OutLength);
    ReturnedLength = Iosb.Information;
    return Status;
}

/* The answer buffer of the length tests: the test fills it with FILL_BYTE before each request */
#define FILL_BYTE 0xA5
#define ANSWER_SIZE 0x200
static UCHAR Answer[ANSWER_SIZE];

static void FillAnswer(void)
{
    RtlFillMemory(Answer, sizeof(Answer), FILL_BYTE);
}

/* The first offset at or behind Offset where the answer buffer no longer holds the test's own fill byte,
   or the size of the buffer */
static ULONG UntouchedFrom(ULONG Offset)
{
    ULONG i;

    for (i = Offset; i < sizeof(Answer); i++)
    {
        if (Answer[i] != FILL_BYTE)
            return i;
    }
    return sizeof(Answer);
}

/* A request reports the length of what it wrote, and the caller's buffer keeps its contents behind that:
   nothing for the requests that return no data, the result alone for a register request */
static void TestReturnedLengths(void)
{
    static WCHAR NameBuffer[] = L"\\WmiGuid\\7e1d4c2a-93b5-4a68-8f0d-6c2e5b1a9d47";
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    ULONG_PTR Storage[(REGISTER_GUIDS_SIZE + sizeof(ULONG_PTR) - 1) / sizeof(ULONG_PTR)];
    REGISTER_GUIDS *Request = (REGISTER_GUIDS *)Storage;
    UCHAR Input[0x20];
    HANDLE GuidObject;
    NTSTATUS Status;
    HANDLE Device;

    Device = OpenDataDevice(FILE_READ_DATA | FILE_WRITE_DATA, &Status);
    ok(Device != NULL, "The device does not open: 0x%lx\n", Status);
    if (!Device)
        return;

    RtlZeroMemory(Input, sizeof(Input));

    /* The requests that return no data */
    FillAnswer();
    Status = Control(Device, IOCTL_WMI_UNREGISTER_GUIDS, Input, sizeof(Input), Answer, sizeof(Answer));
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(ReturnedLength == 0, "Unregister: returned length %lu\n", (ULONG)ReturnedLength);
    ok(UntouchedFrom(0) == sizeof(Answer), "Unregister: the answer buffer changed\n");

    FillAnswer();
    Status = Control(Device, IOCTL_WMI_SET_MARK, Input, sizeof(Input), Answer, sizeof(Answer));
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(ReturnedLength == 0, "Set mark: returned length %lu\n", (ULONG)ReturnedLength);
    ok(UntouchedFrom(0) == sizeof(Answer), "Set mark: the answer buffer changed\n");

    FillAnswer();
    Status = Control(Device, IOCTL_WMI_NO_DATA, Input, sizeof(Input), Answer, sizeof(Answer));
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(ReturnedLength == 0, "Request without data: returned length %lu\n", (ULONG)ReturnedLength);
    ok(UntouchedFrom(0) == sizeof(Answer), "Request without data: the answer buffer changed\n");

    /* A request that fails returns nothing either */
    FillAnswer();
    Status = Control(Device, IOCTL_WMI_NOT_A_REQUEST, Input, sizeof(Input), Answer, sizeof(Answer));
    ok(Status == STATUS_INVALID_DEVICE_REQUEST, "Unknown code: 0x%lx\n", Status);
    ok(UntouchedFrom(0) == sizeof(Answer), "Unknown code: the answer buffer changed\n");

    /* A register request returns its result: the handle of the GUID object in front */
    RtlInitUnicodeString(&Name, NameBuffer);
    InitializeObjectAttributes(&ObjectAttributes, &Name, 0, NULL, NULL);
    RtlZeroMemory(Storage, sizeof(Storage));
    Request->ObjectAttributes = &ObjectAttributes;
    Request->RegInfo.BufferSize = REGISTER_GUIDS_SIZE - FIELD_OFFSET(REGISTER_GUIDS, RegInfo);
    Request->RegInfo.GuidCount = 1;

    FillAnswer();
    Status = Control(Device, IOCTL_WMI_REGISTER_GUIDS, Request, REGISTER_GUIDS_SIZE, Answer, sizeof(Answer));
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok(ReturnedLength == REGISTER_RESULT_LENGTH, "Register: returned length %lu\n", (ULONG)ReturnedLength);
        ok(UntouchedFrom(REGISTER_RESULT_LENGTH) == sizeof(Answer), "Register: the answer buffer changed behind the result\n");
        if (ReturnedLength >= sizeof(HANDLE) && ReturnedLength <= REGISTER_RESULT_LENGTH)
        {
            RtlCopyMemory(&GuidObject, Answer, sizeof(GuidObject));
            ok(GuidObject != NULL, "Register: no handle\n");
            if (GuidObject)
                ok_ntstatus(NtClose(GuidObject), STATUS_SUCCESS);
        }
    }

    /* With room for the handle only, the caller gets the handle only */
    FillAnswer();
    Status = Control(Device, IOCTL_WMI_REGISTER_GUIDS, Request, REGISTER_GUIDS_SIZE, Answer, sizeof(HANDLE));
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok(ReturnedLength == sizeof(HANDLE), "Short register: returned length %lu\n", (ULONG)ReturnedLength);
        ok(UntouchedFrom(sizeof(HANDLE)) == sizeof(Answer), "Short register: the answer buffer changed behind the handle\n");
        if (ReturnedLength == sizeof(HANDLE))
        {
            RtlCopyMemory(&GuidObject, Answer, sizeof(GuidObject));
            ok(GuidObject != NULL, "Short register: no handle\n");
            if (GuidObject)
                ok_ntstatus(NtClose(GuidObject), STATUS_SUCCESS);
        }
    }

    NtClose(Device);
}

/* The requests that are not served: each ends with an error status, and the next request is served */
static void TestUnservedRequests(const char *Who)
{
    UCHAR Buffer[0x80];
    NTSTATUS Status;
    HANDLE Device;

    Device = OpenDataDevice(FILE_READ_DATA | FILE_WRITE_DATA, &Status);
    ok(Device != NULL, "%s: the device does not open: 0x%lx\n", Who, Status);
    if (!Device)
        return;

    RtlZeroMemory(Buffer, sizeof(Buffer));

    Status = Control(Device, IOCTL_WMI_NOT_A_REQUEST, NULL, 0, NULL, 0);
    ok(Status == STATUS_INVALID_DEVICE_REQUEST, "%s: unknown code without buffers: 0x%lx\n", Who, Status);
    Status = Control(Device, IOCTL_WMI_NOT_A_REQUEST, Buffer, sizeof(Buffer), Buffer, sizeof(Buffer));
    ok(Status == STATUS_INVALID_DEVICE_REQUEST, "%s: unknown code with buffers: 0x%lx\n", Who, Status);

    /* The trace codes, with an input shorter and longer than a trace header */
    Status = Control(Device, IOCTL_WMI_TRACE_EVENT, Buffer, 0x10, NULL, 0);
    ok(NT_ERROR(Status), "%s: trace event, short input: 0x%lx\n", Who, Status);
    Status = Control(Device, IOCTL_WMI_TRACE_EVENT, Buffer, sizeof(Buffer), NULL, 0);
    ok(NT_ERROR(Status), "%s: trace event: 0x%lx\n", Who, Status);
    Status = Control(Device, IOCTL_WMI_TRACE_USER_MESSAGE, Buffer, 0x10, NULL, 0);
    ok(NT_ERROR(Status), "%s: trace user message, short input: 0x%lx\n", Who, Status);
    Status = Control(Device, IOCTL_WMI_TRACE_USER_MESSAGE, Buffer, sizeof(Buffer), NULL, 0);
    ok(NT_ERROR(Status), "%s: trace user message: 0x%lx\n", Who, Status);

    /* And the device still answers */
    Status = Control(Device, IOCTL_WMI_NOT_A_REQUEST, NULL, 0, NULL, 0);
    ok(Status == STATUS_INVALID_DEVICE_REQUEST, "%s: unknown code at the end: 0x%lx\n", Who, Status);

    NtClose(Device);
}

static void TestRestricted(void)
{
    HANDLE Token = NULL, Restricted = NULL, Impersonation = NULL;
    UCHAR WorldBuffer[SECURITY_MAX_SID_SIZE];
    SID_AND_ATTRIBUTES Restricting;
    DWORD Cb = sizeof(WorldBuffer);

    /* A token restricted to Everyone, without privileges */
    Restricting.Sid = (PSID)WorldBuffer;
    Restricting.Attributes = 0;
    if (!CreateWellKnownSid(WinWorldSid, NULL, Restricting.Sid, &Cb) ||
        !OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &Token) ||
        !CreateRestrictedToken(Token, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 1, &Restricting, &Restricted) ||
        !DuplicateToken(Restricted, SecurityImpersonation, &Impersonation) ||
        !SetThreadToken(NULL, Impersonation))
    {
        skip("No restricted token (%lu)\n", GetLastError());
    }
    else
    {
        TestUnservedRequests("restricted token");
        ok(RevertToSelf(), "RevertToSelf failed (%lu)\n", GetLastError());
    }

    if (Impersonation) CloseHandle(Impersonation);
    if (Restricted) CloseHandle(Restricted);
    if (Token) CloseHandle(Token);
}

/* A register request names its GUID object through an object attributes block: the block is the caller's and
   stays as it is, whatever the request answers */
static void TestRegisterKeepsAttributes(void)
{
    static WCHAR NameBuffer[] = L"\\WmiGuid\\5a3c1b6e-7d42-4f0a-9c1e-2b8d6f4a7e93";
    UNICODE_STRING Name, NameBefore;
    OBJECT_ATTRIBUTES ObjectAttributes, Before;
    ULONG_PTR Storage[(REGISTER_GUIDS_SIZE + sizeof(ULONG_PTR) - 1) / sizeof(ULONG_PTR)];
    REGISTER_GUIDS *Request = (REGISTER_GUIDS *)Storage;
    NTSTATUS Status;
    HANDLE Device;

    Device = OpenDataDevice(FILE_READ_DATA | FILE_WRITE_DATA, &Status);
    ok(Device != NULL, "The device does not open: 0x%lx\n", Status);
    if (!Device)
        return;

    RtlInitUnicodeString(&Name, NameBuffer);
    ok(Name.Length == 45 * sizeof(WCHAR), "Name length %u\n", Name.Length);
    InitializeObjectAttributes(&ObjectAttributes, &Name, 0, NULL, NULL);
    Before = ObjectAttributes;
    NameBefore = Name;

    RtlZeroMemory(Storage, sizeof(Storage));
    Request->ObjectAttributes = &ObjectAttributes;
    Request->RegInfo.BufferSize = REGISTER_GUIDS_SIZE - FIELD_OFFSET(REGISTER_GUIDS, RegInfo);
    Request->RegInfo.GuidCount = 1;

    Status = Control(Device, IOCTL_WMI_REGISTER_GUIDS, Request, REGISTER_GUIDS_SIZE, Request, REGISTER_GUIDS_SIZE);
    trace("Register request: 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        /* The answer starts with the handle of the GUID object */
        HANDLE GuidObject = *(HANDLE *)Storage;
        ok(GuidObject != NULL, "No handle\n");
        if (GuidObject)
            ok_ntstatus(NtClose(GuidObject), STATUS_SUCCESS);
    }

    ok(RtlEqualMemory(&ObjectAttributes, &Before, sizeof(Before)), "The caller's object attributes changed\n");
    ok(ObjectAttributes.ObjectName == &Name, "The caller's name pointer changed\n");
    ok(RtlEqualMemory(&Name, &NameBefore, sizeof(Name)), "The caller's name changed\n");

    NtClose(Device);
}

START_TEST(NtWmiDataDevice)
{
    TestUnservedRequests("test process");
    TestRestricted();
    TestRegisterKeepsAttributes();
    TestReturnedLengths();
}
