/*
 * PROJECT:     NitroOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Precompiled header of the console driver tests
 */

#pragma once

#define WIN32_NO_STATUS
#include <apitest.h>

#define NTOS_MODE_USER
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/psfuncs.h>

#include <condrv/condrvio.h>

/* A fake server: the test plays the console server itself */
typedef struct _TEST_SERVER
{
    HANDLE Server;
    HANDLE Reference;
    HANDLE InputEvent;
} TEST_SERVER, *PTEST_SERVER;

/* What READ_IO handed to the server */
typedef struct _TEST_MESSAGE
{
    CD_IO_DESCRIPTOR Descriptor;
    UCHAR Data[512];
} TEST_MESSAGE, *PTEST_MESSAGE;

/* A client operation run on its own thread (it waits for the server) */
typedef struct _TEST_ASYNC
{
    HANDLE Thread;
    NTSTATUS (*Routine)(struct _TEST_ASYNC *Async);
    HANDLE Root;
    HANDLE Handle;
    PVOID Buffer;
    ULONG Length;
    ULONG_PTR Information;
    NTSTATUS Status;
} TEST_ASYNC, *PTEST_ASYNC;

/* utils.c */
NTSTATUS CdtOpen(_In_ PCWSTR Name, _In_opt_ HANDLE Root, _In_ ACCESS_MASK Access, _In_ ULONG Options,
                 _In_opt_ PVOID Ea, _In_ ULONG EaLength, _Out_ PHANDLE Handle);
PVOID CdtMakeEa(_In_ PCSTR Name, _In_reads_bytes_(Length) const VOID *Value, _In_ USHORT Length,
                _Out_ PULONG EaLength);
NTSTATUS CdtStartServer(_Out_ PTEST_SERVER Server);
VOID CdtStopServer(_Inout_ PTEST_SERVER Server);
NTSTATUS CdtReadIo(_In_ HANDLE Server, _In_opt_ PCD_IO_COMPLETE Reply, _Out_ PTEST_MESSAGE Message,
                   _In_ ULONG MessageSize, _In_ ULONG TimeoutMs, _Out_opt_ PULONG_PTR Information);
NTSTATUS CdtIoctl(_In_ HANDLE Handle, _In_ ULONG Code, _In_opt_ PVOID Input, _In_ ULONG InputLength,
                  _Out_opt_ PVOID Output, _In_ ULONG OutputLength, _Out_opt_ PULONG_PTR Information);
NTSTATUS CdtComplete(_In_ HANDLE Server, _In_ PLUID Identifier, _In_ NTSTATUS Status,
                     _In_ ULONG_PTR Information, _In_opt_ PVOID Data, _In_ ULONG Size, _In_ ULONG Offset);
NTSTATUS CdtTransfer(_In_ HANDLE Server, _In_ ULONG Code, _In_ PLUID Identifier,
                     _In_opt_ PVOID Data, _In_ ULONG Size, _In_ ULONG Offset);
VOID CdtStartAsync(_Inout_ PTEST_ASYNC Async);
NTSTATUS CdtWaitAsync(_Inout_ PTEST_ASYNC Async, _In_ ULONG TimeoutMs);
NTSTATUS CdtConnectRoutine(_Inout_ PTEST_ASYNC Async);
NTSTATUS CdtWriteRoutine(_Inout_ PTEST_ASYNC Async);
NTSTATUS CdtReadRoutine(_Inout_ PTEST_ASYNC Async);
NTSTATUS CdtCurrentOutRoutine(_Inout_ PTEST_ASYNC Async);
NTSTATUS CdtCurrentInRoutine(_Inout_ PTEST_ASYNC Async);
NTSTATUS CdtConnect(_In_ PTEST_SERVER Server, _In_ HANDLE Root, _In_ ULONG_PTR Process,
                    _In_ ULONG_PTR Input, _In_ ULONG_PTR Output, _Out_ PHANDLE Connection);

#define CDT_TIMEOUT 5000

/* One byte more than the driver takes in the "server" attribute */
#define CD_MAX_SERVER_MSG_TEST 0x2001

/* An aligned user address with nothing mapped */
#define CDT_BAD_POINTER ((PVOID)(ULONG_PTR)0x1000)

/* EOF */
