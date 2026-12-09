/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test driver that opens a file object by pointer while attached to the system process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * What a driver does to get a handle of its own for a file that a program gave it: reference the file object
 * of the caller's handle, attach to the system process (KeStackAttachProcess), ObOpenObjectByPointer with
 * OBJ_KERNEL_HANDLE, use the handle there, close it and detach.
 */

#include <kmt_test.h>
#include "IoFileAttached.h"

#define NDEBUG
#include <debug.h>

static KMT_MESSAGE_HANDLER TestMessageHandler;

NTSTATUS
TestEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PCUNICODE_STRING RegistryPath,
    _Out_ PCWSTR *DeviceName,
    _Inout_ INT *Flags)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    *DeviceName = L"IoFileAttached";
    *Flags = TESTENTRY_NO_EXCLUSIVE_DEVICE;

    KmtRegisterMessageHandler(0, NULL, TestMessageHandler);

    return STATUS_SUCCESS;
}

VOID
TestUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);
}

static
VOID
OpenAttached(
    _In_ PFILE_OBJECT FileObject,
    _In_ PIOFA_REQUEST Request,
    _Out_ PIOFA_RESULT Result)
{
    KAPC_STATE ApcState;
    HANDLE Handle = NULL;
    IO_STATUS_BLOCK IoStatus;
    FILE_STANDARD_INFORMATION Standard;
    BOOLEAN Attach = !(Request->Flags & IOFA_NO_ATTACH);

    Result->QueryStatus = STATUS_NOT_FOUND;
    Result->CloseStatus = STATUS_NOT_FOUND;
    Result->ReadStatus = STATUS_NOT_FOUND;
    Result->FirstByte = 0;
    Result->EndOfFile = 0;

    if (Request->Flags & IOFA_CRITICAL_REGION)
        KeEnterCriticalRegion();
    if (Attach)
        KeStackAttachProcess((PKPROCESS)PsInitialSystemProcess, &ApcState);

    Result->OpenStatus = ObOpenObjectByPointer(FileObject,
                                               (Request->Flags & IOFA_PROCESS_HANDLE) ? 0 : OBJ_KERNEL_HANDLE,
                                               NULL,
                                               Request->DesiredAccess,
                                               *IoFileObjectType,
                                               (Request->Flags & IOFA_USER_MODE) ? UserMode : KernelMode,
                                               &Handle);
    if (NT_SUCCESS(Result->OpenStatus))
    {
        RtlZeroMemory(&Standard, sizeof(Standard));
        Result->QueryStatus = ZwQueryInformationFile(Handle, &IoStatus, &Standard, sizeof(Standard),
                                                     FileStandardInformation);
        if (NT_SUCCESS(Result->QueryStatus))
            Result->EndOfFile = Standard.EndOfFile.QuadPart;
        if (Request->Flags & IOFA_READ)
        {
            UCHAR Data[16] = { 0 };
            LARGE_INTEGER Offset;

            Offset.QuadPart = 0;
            Result->ReadStatus = ZwReadFile(Handle, NULL, NULL, NULL, &IoStatus, Data, sizeof(Data), &Offset, NULL);
            if (Result->ReadStatus == STATUS_PENDING)
            {
                /* an overlapped file object: its handle is signaled at the end */
                ZwWaitForSingleObject(Handle, FALSE, NULL);
                Result->ReadStatus = IoStatus.Status;
            }
            Result->FirstByte = Data[0];
        }
        Result->CloseStatus = ZwClose(Handle);
    }

    if (Attach)
        KeUnstackDetachProcess(&ApcState);
    if (Request->Flags & IOFA_CRITICAL_REGION)
        KeLeaveCriticalRegion();
}

static
NTSTATUS
TestMessageHandler(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG ControlCode,
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T InLength,
    _Inout_ PSIZE_T OutLength)
{
    IOFA_REQUEST Request;
    IOFA_RESULT Result;
    PFILE_OBJECT FileObject;
    NTSTATUS Status;

    PAGED_CODE();

    UNREFERENCED_PARAMETER(DeviceObject);

    switch (ControlCode)
    {
        case IOCTL_IOFILEATTACHED_OPEN:
            if (!Buffer || InLength < sizeof(Request) || *OutLength < sizeof(Result))
            {
                *OutLength = 0;
                return STATUS_INVALID_PARAMETER;
            }
            RtlCopyMemory(&Request, Buffer, sizeof(Request));
            Status = ObReferenceObjectByHandle((HANDLE)(ULONG_PTR)Request.FileHandle,
                                               0,
                                               *IoFileObjectType,
                                               UserMode,
                                               (PVOID *)&FileObject,
                                               NULL);
            if (!NT_SUCCESS(Status))
            {
                *OutLength = 0;
                return Status;
            }
            OpenAttached(FileObject, &Request, &Result);
            ObDereferenceObject(FileObject);
            RtlCopyMemory(Buffer, &Result, sizeof(Result));
            *OutLength = sizeof(Result);
            return STATUS_SUCCESS;
        default:
            *OutLength = 0;
            return STATUS_NOT_SUPPORTED;
    }
}
