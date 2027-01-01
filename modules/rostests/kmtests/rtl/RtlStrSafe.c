/*
 * PROJECT:         ReactOS kernel-mode tests
 * LICENSE:         GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:         Test for ntstrsafe.h functions
 * COPYRIGHT:       Copyright 2018 Hernán Di Pietro <hernan.di.pietro@gmail.com>
 *                  Copyright 2019 Colin Finck <colin@reactos.org>
 */

#define KMT_EMULATE_KERNEL
#include <kmt_test.h>
#include <ntstrsafe.h>
#include <ntdef.h>
#include <ndk/rtlfuncs.h>

#define TESTAPI static void

static const WCHAR FormatStringInts[] = L"%d %d %d";
static const WCHAR FormatStringIntsResult[] = L"1 2 3";
static const WCHAR FormatStringStrs[] = L"%s %s %s";


TESTAPI
Test_RtlUnicodeStringPrintf()
{
    NTSTATUS Status;
    PWSTR pBuffer = NULL;
    USHORT BufferSize;
    size_t EqualBytes;
    UNICODE_STRING UsString;

    KmtStartSeh();

    /* STATUS_SUCCESS test */
    BufferSize = 6 * sizeof(WCHAR);
    pBuffer = KmtAllocateGuarded(BufferSize);
    if (!pBuffer)
        goto Cleanup;

    RtlFillMemory(pBuffer, BufferSize, 0xAA);
    RtlInitEmptyUnicodeString(&UsString, pBuffer, BufferSize);

    Status = RtlUnicodeStringPrintf(&UsString, FormatStringInts, 1, 2, 3);
    EqualBytes = RtlCompareMemory(UsString.Buffer, FormatStringIntsResult, sizeof(FormatStringIntsResult));
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_size(EqualBytes, sizeof(FormatStringIntsResult));
    ok_eq_uint(UsString.Length, sizeof(FormatStringIntsResult) - sizeof(WCHAR));
    ok_eq_uint(UsString.MaximumLength, BufferSize);

    KmtFreeGuarded(pBuffer);
    pBuffer = NULL;

    /* STATUS_BUFFER_OVERFLOW tests */
    BufferSize = 2 * sizeof(WCHAR);
    pBuffer = KmtAllocateGuarded(BufferSize);
    if (!pBuffer)
        goto Cleanup;

    RtlInitEmptyUnicodeString(&UsString, pBuffer, BufferSize);

    Status = RtlUnicodeStringPrintf(&UsString, FormatStringStrs, L"AAA", L"BBB", L"CCC");
    EqualBytes = RtlCompareMemory(UsString.Buffer, L"AA", BufferSize);
    ok_eq_hex(Status, STATUS_BUFFER_OVERFLOW);
    ok_eq_size(EqualBytes, BufferSize);
    ok_eq_uint(UsString.Length, UsString.MaximumLength);

    KmtFreeGuarded(pBuffer);
    pBuffer = NULL;


    BufferSize = 7 * sizeof(WCHAR);
    pBuffer = KmtAllocateGuarded(BufferSize);
    if (!pBuffer)
        goto Cleanup;

    RtlInitEmptyUnicodeString(&UsString, pBuffer, BufferSize);

    Status = RtlUnicodeStringPrintf(&UsString, FormatStringStrs, L"0123", L"4567", L"89AB");
    EqualBytes = RtlCompareMemory(UsString.Buffer, L"0123 45", BufferSize);
    ok_eq_hex(Status, STATUS_BUFFER_OVERFLOW);
    ok_eq_size(EqualBytes, BufferSize);
    ok_eq_uint(UsString.Length, UsString.MaximumLength);

    KmtFreeGuarded(pBuffer);
    pBuffer = NULL;

    // Note: RtlUnicodeStringPrintf returns STATUS_BUFFER_OVERFLOW here while RtlUnicodeStringPrintfEx returns STATUS_INVALID_PARAMETER!
    // Documented on MSDN and verified with the Win10 version of ntstrsafe.h
    RtlInitEmptyUnicodeString(&UsString, NULL, 0);
    Status = RtlUnicodeStringPrintf(&UsString, FormatStringStrs, L"AAA", L"BBB", L"CCC");
    ok_eq_hex(Status, STATUS_BUFFER_OVERFLOW);


Cleanup:
    if (pBuffer)
        KmtFreeGuarded(pBuffer);

    // None of these functions should have crashed.
    KmtEndSeh(STATUS_SUCCESS);
}

TESTAPI
Test_RtlUnicodeStringPrintfEx()
{
    NTSTATUS Status;
    PWSTR pBuffer = NULL;
    USHORT BufferSize;
    size_t EqualBytes;
    UNICODE_STRING RemString;
    UNICODE_STRING UsString;
    WCHAR FillResult[10];

    RtlFillMemory(FillResult, sizeof(FillResult), 0xAA);

    KmtStartSeh();

    /* STATUS_SUCCESS test, fill behind flag: low-byte as fill character */
    BufferSize = sizeof(FormatStringIntsResult) - sizeof(UNICODE_NULL) + sizeof(FillResult);
    pBuffer = KmtAllocateGuarded(BufferSize);
    if (!pBuffer)
        goto Cleanup;

    RtlInitEmptyUnicodeString(&UsString, pBuffer, BufferSize);
    RtlInitEmptyUnicodeString(&RemString, NULL, 0);

    Status = RtlUnicodeStringPrintfEx(&UsString, &RemString, STRSAFE_FILL_BEHIND | 0xAA, FormatStringInts, 1, 2, 3);
    EqualBytes = RtlCompareMemory(UsString.Buffer, FormatStringIntsResult, sizeof(FormatStringIntsResult) - sizeof(WCHAR));
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_size(EqualBytes, sizeof(FormatStringIntsResult) - sizeof(WCHAR));
    ok_eq_uint(UsString.Length, sizeof(FormatStringIntsResult) - sizeof(WCHAR));
    ok_eq_uint(UsString.MaximumLength, BufferSize);

    ok_eq_pointer(RemString.Buffer, &UsString.Buffer[UsString.Length / sizeof(WCHAR)]);
    ok_eq_uint(RemString.Length, 0);
    ok_eq_uint(RemString.MaximumLength, UsString.MaximumLength - UsString.Length);

    EqualBytes = RtlCompareMemory(RemString.Buffer, FillResult, RemString.MaximumLength);
    ok_eq_size(EqualBytes, sizeof(FillResult));

    KmtFreeGuarded(pBuffer);
    pBuffer = NULL;


    /* STATUS_BUFFER_OVERFLOW test  */
    BufferSize = 8 * sizeof(WCHAR);
    pBuffer = KmtAllocateGuarded(BufferSize);
    if (!pBuffer)
        goto Cleanup;

    RtlInitEmptyUnicodeString(&UsString, pBuffer, BufferSize);
    RtlInitEmptyUnicodeString(&RemString, NULL, 0);

    Status = RtlUnicodeStringPrintfEx(&UsString, &RemString, 0, FormatStringStrs, L"AAA", L"BBB", L"CCC");
    EqualBytes = RtlCompareMemory(UsString.Buffer, L"AAA BBB ", UsString.Length);
    ok_eq_hex(Status, STATUS_BUFFER_OVERFLOW);
    ok_eq_size(EqualBytes, UsString.Length);
    ok_eq_uint(UsString.Length, UsString.MaximumLength);

    ok_eq_pointer(RemString.Buffer, &UsString.Buffer[UsString.Length / sizeof(WCHAR)]);
    ok_eq_uint(RemString.Length, 0);
    ok_eq_uint(RemString.MaximumLength, 0);

    KmtFreeGuarded(pBuffer);
    pBuffer = NULL;


    // Note: RtlUnicodeStringPrintf returns STATUS_BUFFER_OVERFLOW here while RtlUnicodeStringPrintfEx returns STATUS_INVALID_PARAMETER!
    // Documented on MSDN and verified with the Win10 version of ntstrsafe.h
    RtlInitEmptyUnicodeString(&UsString, NULL, 0);
    Status = RtlUnicodeStringPrintfEx(&UsString, NULL, 0, FormatStringStrs, L"AAA", L"BBB", L"CCC");
    ok_eq_hex(Status, STATUS_INVALID_PARAMETER);


Cleanup:
    if (pBuffer)
        KmtFreeGuarded(pBuffer);

    // None of these functions should have crashed.
    KmtEndSeh(STATUS_SUCCESS);
}

/* The text has 5 characters. Exact is 6 characters of buffer, the others have one less, one more and so on. */
static const struct
{
    size_t Count;
    NTSTATUS Status;
    size_t Length;
} PrintTests[] =
{
    { 0, STATUS_BUFFER_OVERFLOW, 0 },
    { 1, STATUS_BUFFER_OVERFLOW, 0 },
    { 2, STATUS_BUFFER_OVERFLOW, 1 },
    { 4, STATUS_BUFFER_OVERFLOW, 3 },
    { 5, STATUS_BUFFER_OVERFLOW, 4 },
    { 6, STATUS_SUCCESS, 5 },
    { 7, STATUS_SUCCESS, 5 },
    { 10, STATUS_SUCCESS, 5 },
};

#define TEST_PRINT_EX(Type, Prefix, Suffix)                                                                                     \
TESTAPI                                                                                                                         \
Test_RtlStringPrintfEx##Suffix(VOID)                                                                                            \
{                                                                                                                               \
    Type Buffer[12], *End;                                                                                                      \
    size_t Remaining, Count, Length, Extra;                                                                                     \
    NTSTATUS Status;                                                                                                            \
    ULONG i, j;                                                                                                                 \
                                                                                                                                \
    for (i = 0; i < RTL_NUMBER_OF(PrintTests); i++)                                                                             \
    {                                                                                                                           \
        Count = PrintTests[i].Count;                                                                                            \
        Length = PrintTests[i].Length;                                                                                          \
        /* By characters, by bytes, by bytes with the rest of a character, and with the rest of the buffer filled */            \
        for (j = 0; j < 4; j++)                                                                                                 \
        {                                                                                                                       \
            trace("%s, %lu characters, way %lu\n", #Suffix, (ULONG)Count, j);                                                   \
            RtlFillMemory(Buffer, sizeof(Buffer), 0xAA);                                                                        \
            End = NULL;                                                                                                         \
            Remaining = 99;                                                                                                     \
            Extra = (j == 2) ? sizeof(Type) - 1 : 0;                                                                            \
            if (j == 0)                                                                                                         \
                Status = RtlStringCchPrintfEx##Suffix(Buffer, Count, &End, &Remaining, 0, Prefix##"%d %d %d", 1, 2, 3);         \
            else if (j == 3)                                                                                                    \
                Status = RtlStringCchPrintfEx##Suffix(Buffer, Count, &End, &Remaining, STRSAFE_FILL_BEHIND_NULL | 0x55,         \
                                                      Prefix##"%d %d %d", 1, 2, 3);                                             \
            else                                                                                                                \
                Status = RtlStringCbPrintfEx##Suffix(Buffer, Count * sizeof(Type) + Extra, &End, &Remaining, 0,                 \
                                                     Prefix##"%d %d %d", 1, 2, 3);                                              \
            ok_eq_hex(Status, PrintTests[i].Status);                                                                            \
            ok_eq_pointer(End, Buffer + Length);                                                                                \
            if (j == 0 || j == 3)                                                                                               \
                ok_eq_size(Remaining, Count - Length);                                                                          \
            else                                                                                                                \
                ok_eq_size(Remaining, (Count - Length) * sizeof(Type) + Extra);                                                 \
            ok_eq_size(RtlCompareMemory(Buffer, Prefix##"1 2 3", Length * sizeof(Type)), Length * sizeof(Type));                \
            if (Count)                                                                                                          \
                ok_eq_uint(Buffer[Length], 0);                                                                                  \
            if (j == 3 && Status == STATUS_SUCCESS && Length + 1 < Count)                                                       \
                ok_eq_uint(*(PUCHAR)&Buffer[Length + 1], 0x55);                                                                 \
            /* Nothing is written behind the buffer */                                                                          \
            ok_eq_uint(*(PUCHAR)&Buffer[Count], 0xAA);                                                                          \
        }                                                                                                                       \
    }                                                                                                                           \
}

TEST_PRINT_EX(CHAR, , A)
TEST_PRINT_EX(WCHAR, L, W)

START_TEST(RtlStrSafe)
{
    Test_RtlUnicodeStringPrintf();
    Test_RtlUnicodeStringPrintfEx();
    Test_RtlStringPrintfExA();
    Test_RtlStringPrintfExW();
}
