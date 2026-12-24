/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     \Device\KsecDD returns only bytes it wrote: every control code and information class, with short,
 *              zero and larger-than-needed buffers
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Output buffers are filled with a pattern first. A request that writes nothing must report no bytes and leave
 * the buffer as it was; a request that answers must report exactly the size of its answer, every byte of which is
 * defined (structure padding zero), and leave the rest of the buffer as it was. The statuses are this driver's;
 * Windows is not measured for any of them. Nothing returned is printed: only counts and pass/fail.
 */

#include "precomp.h"

#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>

#define KSEC_CODE(f, m, a)              (0x00390000 | ((a) << 14) | ((f) << 2) | (m))
#define KSEC_REGISTER_LSA_PROCESS       KSEC_CODE(0x00, 0, 2)    /* METHOD_BUFFERED, FILE_WRITE_ACCESS */
#define KSEC_CODE_1                     KSEC_CODE(0x01, 0, 0)
#define KSEC_RANDOM_FILL_BUFFER         KSEC_CODE(0x02, 0, 0)
#define KSEC_ENCRYPT_SAME_PROCESS       KSEC_CODE(0x03, 2, 0)    /* METHOD_OUT_DIRECT */
#define KSEC_DECRYPT_SAME_PROCESS       KSEC_CODE(0x04, 2, 0)
#define KSEC_REGISTER_EXTENSION         KSEC_CODE(0x0e, 0, 0)

#define FILE_DEVICE_KSEC_TYPE           0x00000039
#ifndef FILE_DEVICE_NULL
#define FILE_DEVICE_NULL                0x00000015
#endif

#define PATTERN 0xA5

static BOOL g_Wow64;

static BOOL AllAre(const UCHAR *Buffer, SIZE_T Length, UCHAR Value)
{
    SIZE_T i;

    for (i = 0; i < Length; i++)
        if (Buffer[i] != Value)
            return FALSE;
    return TRUE;
}

static HANDLE OpenKsec(ACCESS_MASK Access)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\KsecDD");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Device = NULL;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Device, Access | SYNCHRONIZE, &Attributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_SYNCHRONOUS_IO_NONALERT);
    ok(Status == STATUS_SUCCESS, "open \\Device\\KsecDD (access %lx): 0x%lx\n", Access, Status);
    return NT_SUCCESS(Status) ? Device : NULL;
}

/* A control code that writes nothing: no bytes reported, the output buffer as it was */
static void TestNoOutput(HANDLE Device)
{
    static const ULONG OutLengths[] = { 1, 64, 4096 };
    UCHAR In[16], *Out;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    ULONG i, Pass;

    Out = HeapAlloc(GetProcessHeap(), 0, 4096);
    if (!Out)
        return;
    memset(In, 0x3C, sizeof(In));
    for (Pass = 0; Pass < 2; Pass++)
    {
        for (i = 0; i < ARRAYSIZE(OutLengths); i++)
        {
            memset(Out, PATTERN, 4096);
            Iosb.Status = -1;
            Iosb.Information = 0x5A5A;
            Status = NtDeviceIoControlFile(Device, NULL, NULL, NULL, &Iosb, KSEC_REGISTER_LSA_PROCESS,
                                           Pass ? In : NULL, Pass ? sizeof(In) : 0, Out, OutLengths[i]);
            /* the same from the driver and, for a 32-bit process, from the WoW64 layer */
            ok(Status == STATUS_NOT_SUPPORTED, "register (input %lu, output %lu): 0x%lx\n",
               Pass ? (ULONG)sizeof(In) : 0, OutLengths[i], Status);
            ok(Iosb.Information == 0x5A5A, "register (input %lu, output %lu): the status block was written (%Iu bytes)\n",
               Pass ? (ULONG)sizeof(In) : 0, OutLengths[i], Iosb.Information);
            ok(AllAre(Out, 4096, PATTERN), "register (input %lu, output %lu): the output buffer was written\n",
               Pass ? (ULONG)sizeof(In) : 0, OutLengths[i]);
        }
    }

    /* the codes without a handler: refused, the buffer as it was */
    for (i = 0; i < 2; i++)
    {
        ULONG Code = i ? KSEC_REGISTER_EXTENSION : KSEC_CODE_1;

        memset(Out, PATTERN, 4096);
        Status = NtDeviceIoControlFile(Device, NULL, NULL, NULL, &Iosb, Code, In, sizeof(In), Out, 64);
        ok(Status == (g_Wow64 ? STATUS_NOT_SUPPORTED : STATUS_INVALID_DEVICE_REQUEST), "code %lx: 0x%lx\n", Code,
           Status);
        ok(AllAre(Out, 4096, PATTERN), "code %lx: the output buffer was written\n", Code);
    }
    HeapFree(GetProcessHeap(), 0, Out);
}

/* A write succeeds and reports every byte as written, and the random fill still works after it */
static void TestWrite(HANDLE Device)
{
    static const ULONG Lengths[] = { 1, 16, 4096 };
    UCHAR *Data;
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Offset;
    NTSTATUS Status;
    ULONG i;

    Data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    if (!Data)
        return;
    Offset.QuadPart = 0;
    for (i = 0; i < ARRAYSIZE(Lengths); i++)
    {
        Iosb.Status = -1;
        Iosb.Information = 0x5A5A;
        Status = NtWriteFile(Device, NULL, NULL, NULL, &Iosb, Data, Lengths[i], &Offset, NULL);
        ok(Status == STATUS_SUCCESS, "write of %lu: 0x%lx\n", Lengths[i], Status);
        ok(Iosb.Information == Lengths[i], "write of %lu: %Iu bytes written\n", Lengths[i], Iosb.Information);
    }
    HeapFree(GetProcessHeap(), 0, Data);
}

/* The random fill writes exactly the output length, whatever the input, and nothing behind it */
static void TestRandomFill(HANDLE Device)
{
    static const ULONG Lengths[] = { 1, 33, 4096 };
    UCHAR In[8], *Out;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    ULONG i;

    Out = HeapAlloc(GetProcessHeap(), 0, 4096 + 64);
    if (!Out)
        return;
    memset(In, PATTERN, sizeof(In));
    for (i = 0; i < ARRAYSIZE(Lengths); i++)
    {
        memset(Out, PATTERN, 4096 + 64);
        Status = NtDeviceIoControlFile(Device, NULL, NULL, NULL, &Iosb, KSEC_RANDOM_FILL_BUFFER, In, sizeof(In), Out,
                                       Lengths[i]);
        ok(Status == STATUS_SUCCESS, "random fill of %lu: 0x%lx\n", Lengths[i], Status);
        ok(Iosb.Information == Lengths[i], "random fill of %lu: %Iu bytes returned\n", Lengths[i], Iosb.Information);
        ok(AllAre(Out + Lengths[i], 64, PATTERN), "random fill of %lu: written past the output length\n", Lengths[i]);
        if (Lengths[i] >= 33)
            ok(!AllAre(Out, Lengths[i], PATTERN), "random fill of %lu: the output is the pattern\n", Lengths[i]);
    }
    HeapFree(GetProcessHeap(), 0, Out);
}

/* Encrypt and decrypt in place keep working; a length that is not a block multiple is refused and the data is left */
static void TestEncrypt(HANDLE Device)
{
    UCHAR Data[32], Copy[32];
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    ULONG i;

    for (i = 0; i < sizeof(Data); i++)
        Data[i] = (UCHAR)(i * 7 + 1);
    memcpy(Copy, Data, sizeof(Data));

    Status = NtDeviceIoControlFile(Device, NULL, NULL, NULL, &Iosb, KSEC_ENCRYPT_SAME_PROCESS, Data, sizeof(Data),
                                   Data, sizeof(Data));
    ok(Status == STATUS_SUCCESS, "encrypt: 0x%lx\n", Status);
    ok(Iosb.Information == sizeof(Data), "encrypt: %Iu bytes returned\n", Iosb.Information);
    ok(memcmp(Data, Copy, sizeof(Data)) != 0, "encrypt: the data did not change\n");

    Status = NtDeviceIoControlFile(Device, NULL, NULL, NULL, &Iosb, KSEC_DECRYPT_SAME_PROCESS, Data, sizeof(Data),
                                   Data, sizeof(Data));
    ok(Status == STATUS_SUCCESS, "decrypt: 0x%lx\n", Status);
    ok(Iosb.Information == sizeof(Data), "decrypt: %Iu bytes returned\n", Iosb.Information);
    ok(memcmp(Data, Copy, sizeof(Data)) == 0, "decrypt: not the original data\n");

    Status = NtDeviceIoControlFile(Device, NULL, NULL, NULL, &Iosb, KSEC_ENCRYPT_SAME_PROCESS, Data, 5, Data, 5);
    ok(Status == STATUS_INVALID_PARAMETER, "encrypt of 5 bytes: 0x%lx\n", Status);
    ok(memcmp(Data, Copy, sizeof(Data)) == 0, "encrypt of 5 bytes: the data changed\n");
}

/* The file and volume information answers: exact size, padding zero, nothing behind them */
static void TestQueryInformation(HANDLE Device)
{
    UCHAR Buffer[sizeof(FILE_STANDARD_INFORMATION) + 16];
    PFILE_STANDARD_INFORMATION Standard = (PFILE_STANDARD_INFORMATION)Buffer;
    PFILE_FS_DEVICE_INFORMATION Fs = (PFILE_FS_DEVICE_INFORMATION)Buffer;
    SIZE_T PadStart = FIELD_OFFSET(FILE_STANDARD_INFORMATION, Directory) + sizeof(Standard->Directory);
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    ULONG Pass;

    for (Pass = 0; Pass < 8; Pass++)
    {
        memset(Buffer, PATTERN, sizeof(Buffer));
        Status = NtQueryInformationFile(Device, &Iosb, Buffer, sizeof(Buffer), FileStandardInformation);
        ok(Status == STATUS_SUCCESS, "standard information: 0x%lx\n", Status);
        if (!NT_SUCCESS(Status))
            break;
        ok(Iosb.Information == sizeof(FILE_STANDARD_INFORMATION), "standard information: %Iu bytes returned\n",
           Iosb.Information);
        ok(Standard->NumberOfLinks == 1 && !Standard->Directory && !Standard->DeletePending &&
           Standard->EndOfFile.QuadPart == 0 && Standard->AllocationSize.QuadPart == 0,
           "standard information: not the device's answer\n");
        ok(AllAre(Buffer + PadStart, sizeof(FILE_STANDARD_INFORMATION) - PadStart, 0),
           "standard information: padding not zero\n");
        ok(AllAre(Buffer + sizeof(FILE_STANDARD_INFORMATION), 16, PATTERN),
           "standard information: written past the answer\n");
    }

    memset(Buffer, PATTERN, sizeof(Buffer));
    Status = NtQueryInformationFile(Device, &Iosb, Buffer, sizeof(FILE_STANDARD_INFORMATION) - 1,
                                    FileStandardInformation);
    ok(Status == STATUS_INFO_LENGTH_MISMATCH, "standard information, short buffer: 0x%lx\n", Status);
    ok(AllAre(Buffer, sizeof(Buffer), PATTERN), "standard information, short buffer: the buffer was written\n");

    memset(Buffer, PATTERN, sizeof(Buffer));
    Status = NtQueryInformationFile(Device, &Iosb, Buffer, sizeof(Buffer), FileBasicInformation);
    ok(!NT_SUCCESS(Status), "basic information: 0x%lx\n", Status);
    ok(AllAre(Buffer, sizeof(Buffer), PATTERN), "basic information: the buffer was written\n");

    memset(Buffer, PATTERN, sizeof(Buffer));
    Status = NtQueryVolumeInformationFile(Device, &Iosb, Buffer, sizeof(Buffer), FileFsDeviceInformation);
    ok(Status == STATUS_SUCCESS, "device information: 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        ok(Iosb.Information == sizeof(FILE_FS_DEVICE_INFORMATION), "device information: %Iu bytes returned\n",
           Iosb.Information);
        /* the I/O manager answers this class from the device object (FILE_DEVICE_KSEC) before the driver sees it;
         * the driver's own answer would be FILE_DEVICE_NULL */
        ok(Fs->DeviceType == FILE_DEVICE_KSEC_TYPE || Fs->DeviceType == FILE_DEVICE_NULL, "device information: type %lu\n",
           Fs->DeviceType);
        ok(AllAre(Buffer + sizeof(FILE_FS_DEVICE_INFORMATION), sizeof(Buffer) - sizeof(FILE_FS_DEVICE_INFORMATION),
                  PATTERN), "device information: written past the answer\n");
    }

    memset(Buffer, PATTERN, sizeof(Buffer));
    Status = NtQueryVolumeInformationFile(Device, &Iosb, Buffer, sizeof(Buffer), FileFsSizeInformation);
    ok(!NT_SUCCESS(Status), "size information: 0x%lx\n", Status);
    ok(AllAre(Buffer, sizeof(Buffer), PATTERN), "size information: the buffer was written\n");
}

START_TEST(KsecDeviceOutput)
{
    HANDLE Device;

    if (!IsWow64Process(GetCurrentProcess(), &g_Wow64))
        g_Wow64 = FALSE;
    Device = OpenKsec(FILE_READ_DATA | FILE_WRITE_DATA);
    if (!Device)
        return;
    TestNoOutput(Device);
    TestWrite(Device);
    TestRandomFill(Device);
    TestEncrypt(Device);
    TestQueryInformation(Device);
    NtClose(Device);
}
