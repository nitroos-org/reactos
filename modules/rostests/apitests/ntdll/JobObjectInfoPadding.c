/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The information classes of a job object that carry structures: documented length, no bytes of the system in the padding
 *
 * The buffer is filled with a pattern before each query. The call has to report the length of the structure and the
 * bytes between the members (alignment holes) must be zero. Nothing here asserts how Windows answers beyond that.
 */

#include "precomp.h"

#define PATTERN 0xA5

/* The bytes of [From, To) of a buffer that the query left alone or filled with something that is not zero */
static
BOOL
RangeIsZero(const UCHAR *Buffer, SIZE_T From, SIZE_T To)
{
    SIZE_T i;

    for (i = From; i < To; i++)
    {
        if (Buffer[i] != 0)
            return FALSE;
    }
    return TRUE;
}

#define END_OF(Type, Member) (FIELD_OFFSET(Type, Member) + sizeof(((Type *)0)->Member))

static
void
QueryClass(HANDLE Job, JOBOBJECTINFOCLASS Class, SIZE_T Size, UCHAR *Buffer, PCSTR Name)
{
    NTSTATUS Status;
    ULONG ReturnLength = 0xDEADBEEF;

    memset(Buffer, PATTERN, Size + 16);
    Status = NtQueryInformationJobObject(Job, Class, Buffer, (ULONG)Size, &ReturnLength);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(ReturnLength == Size, "%s: ReturnLength = %lu, expected %lu\n", Name, ReturnLength, (ULONG)Size);
    ok(Buffer[Size] == PATTERN && Buffer[Size + 15] == PATTERN,
       "%s: bytes after the structure were written\n", Name);
}

START_TEST(JobObjectInfoPadding)
{
    NTSTATUS Status;
    HANDLE Job;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UCHAR Buffer[512];
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Ext;
    ULONG Length;
    ULONG Round, PadFlags = 0;

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = NtCreateJobObject(&Job, JOB_OBJECT_ALL_ACCESS, &ObjectAttributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        skip("NtCreateJobObject failed\n");
        return;
    }

    /* Basic limits: a limit is set so that the members are not all zero by themselves */
    memset(&Ext, 0, sizeof(Ext));
    Ext.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    Ext.BasicLimitInformation.ActiveProcessLimit = 7;
    Status = NtSetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Ext, sizeof(Ext));
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* The padding is whatever was on the kernel stack: query many times, with other system calls in between */
    for (Round = 0; Round < 64; Round++)
    {
        SYSTEM_BASIC_INFORMATION Sbi;
        SYSTEM_TIMEOFDAY_INFORMATION Stod;
        PROCESS_BASIC_INFORMATION Pbi;
        VM_COUNTERS Vm;
        IO_COUNTERS Io;
        KERNEL_USER_TIMES Kut;

        NtQuerySystemInformation(SystemBasicInformation, &Sbi, sizeof(Sbi), NULL);
        NtQuerySystemInformation(SystemTimeOfDayInformation, &Stod, sizeof(Stod), NULL);
        NtQueryInformationProcess(NtCurrentProcess(), ProcessBasicInformation, &Pbi, sizeof(Pbi), NULL);
        NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &Vm, sizeof(Vm), NULL);
        NtQueryInformationProcess(NtCurrentProcess(), ProcessIoCounters, &Io, sizeof(Io), NULL);
        NtQueryInformationProcess(NtCurrentProcess(), ProcessTimes, &Kut, sizeof(Kut), NULL);

        QueryClass(Job, JobObjectBasicLimitInformation, sizeof(JOBOBJECT_BASIC_LIMIT_INFORMATION), Buffer, "basic limit");
        if (!RangeIsZero(Buffer, END_OF(JOBOBJECT_BASIC_LIMIT_INFORMATION, LimitFlags),
                         FIELD_OFFSET(JOBOBJECT_BASIC_LIMIT_INFORMATION, MinimumWorkingSetSize)))
            PadFlags |= 1;
        if (!RangeIsZero(Buffer, END_OF(JOBOBJECT_BASIC_LIMIT_INFORMATION, ActiveProcessLimit),
                         FIELD_OFFSET(JOBOBJECT_BASIC_LIMIT_INFORMATION, Affinity)))
            PadFlags |= 2;
        if (((PJOBOBJECT_BASIC_LIMIT_INFORMATION)Buffer)->ActiveProcessLimit != 7)
            PadFlags |= 4;

        QueryClass(Job, JobObjectExtendedLimitInformation, sizeof(JOBOBJECT_EXTENDED_LIMIT_INFORMATION), Buffer, "extended limit");
        if (!RangeIsZero(Buffer, END_OF(JOBOBJECT_BASIC_LIMIT_INFORMATION, LimitFlags),
                         FIELD_OFFSET(JOBOBJECT_BASIC_LIMIT_INFORMATION, MinimumWorkingSetSize)))
            PadFlags |= 8;
        if (!RangeIsZero(Buffer, END_OF(JOBOBJECT_BASIC_LIMIT_INFORMATION, ActiveProcessLimit),
                         FIELD_OFFSET(JOBOBJECT_BASIC_LIMIT_INFORMATION, Affinity)))
            PadFlags |= 16;
        if (!RangeIsZero(Buffer, FIELD_OFFSET(JOBOBJECT_EXTENDED_LIMIT_INFORMATION, IoInfo),
                         FIELD_OFFSET(JOBOBJECT_EXTENDED_LIMIT_INFORMATION, ProcessMemoryLimit)))
            PadFlags |= 32;
    }
    ok((PadFlags & 1) == 0, "basic limit: padding after LimitFlags is not zero\n");
    ok((PadFlags & 2) == 0, "basic limit: padding after ActiveProcessLimit is not zero\n");
    ok((PadFlags & 4) == 0, "basic limit: ActiveProcessLimit is not 7\n");
    ok((PadFlags & 8) == 0, "extended limit: padding after LimitFlags is not zero\n");
    ok((PadFlags & 16) == 0, "extended limit: padding after ActiveProcessLimit is not zero\n");
    ok((PadFlags & 32) == 0, "extended limit: the I/O information is not zero\n");

    QueryClass(Job, JobObjectBasicAccountingInformation, sizeof(JOBOBJECT_BASIC_ACCOUNTING_INFORMATION), Buffer, "basic accounting");
    QueryClass(Job, JobObjectBasicAndIoAccountingInformation, sizeof(JOBOBJECT_BASIC_AND_IO_ACCOUNTING_INFORMATION), Buffer, "basic and I/O accounting");
    QueryClass(Job, JobObjectBasicUIRestrictions, sizeof(JOBOBJECT_BASIC_UI_RESTRICTIONS), Buffer, "UI restrictions");

    /* The length of a class is exact: a longer buffer is a mismatch, not a longer copy */
    Length = 0xDEADBEEF;
    Status = NtQueryInformationJobObject(Job, JobObjectBasicLimitInformation, Buffer,
                                         sizeof(JOBOBJECT_BASIC_LIMIT_INFORMATION) + 8, &Length);
    ok_ntstatus(Status, STATUS_INFO_LENGTH_MISMATCH);

    NtClose(Job);
}
