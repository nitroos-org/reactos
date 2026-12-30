/*
 * PROJECT:         ReactOS Kernel
 * COPYRIGHT:       GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/ex/atom.c
 * PURPOSE:         Executive Atom Functions
 * PROGRAMMERS:     Alex Ionescu (alex@relsoft.net)
 *                  Gunnar Dalsnes
 */

/* INCLUDES *****************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS ****************************************************************/

/*
 * FIXME: this is WRONG! The global atom table should live in the WinSta struct
 * and accessed through a win32k callout (received in PsEstablishWin32Callouts)
 * NOTE: There is a session/win32k global atom table also, but its private to
 * win32k. Its used for RegisterWindowMessage() and for window classes.
 * -Gunnar
 */
PRTL_ATOM_TABLE GlobalAtomTable;

/* win32k: the private table of a job with JOB_OBJECT_UILIMIT_GLOBALATOMS, NULL for everyone else */
PKWIN32_GLOBALATOMTABLE_CALLOUT ExpWin32GlobalAtomTableCallout;

/*
 * The global atom table of a session (Windows keeps one per window station, and a session has at least
 * one: sessions are isolated from each other, measured on Windows Server 2022: a global atom of a service
 * in session 0 is not found from session 1 and the reverse). A process that is in no session (the System
 * process and its threads) keeps GlobalAtomTable. The tables of a session live until its last process is
 * gone (ExpDeleteSessionAtomTable, called by the memory manager at that moment).
 */
typedef struct _EXP_SESSION_ATOM_TABLE
{
    LIST_ENTRY Link;
    ULONG SessionId;
    PRTL_ATOM_TABLE Table;
} EXP_SESSION_ATOM_TABLE, *PEXP_SESSION_ATOM_TABLE;

static LIST_ENTRY ExpSessionAtomTables = { &ExpSessionAtomTables, &ExpSessionAtomTables };
static KSPIN_LOCK ExpSessionAtomTablesLock;

static
PEXP_SESSION_ATOM_TABLE
ExpFindSessionAtomTableEntry(
    _In_ ULONG SessionId)
{
    PLIST_ENTRY Entry;

    for (Entry = ExpSessionAtomTables.Flink; Entry != &ExpSessionAtomTables; Entry = Entry->Flink)
    {
        PEXP_SESSION_ATOM_TABLE Session = CONTAINING_RECORD(Entry, EXP_SESSION_ATOM_TABLE, Link);

        if (Session->SessionId == SessionId)
            return Session;
    }

    return NULL;
}

static
PRTL_ATOM_TABLE
ExpGetSessionAtomTable(
    _In_ ULONG SessionId)
{
    PEXP_SESSION_ATOM_TABLE Session, New;
    PRTL_ATOM_TABLE Table = NULL;
    KIRQL OldIrql;
    NTSTATUS Status;

    KeAcquireSpinLock(&ExpSessionAtomTablesLock, &OldIrql);
    Session = ExpFindSessionAtomTableEntry(SessionId);
    if (Session)
        Table = Session->Table;
    KeReleaseSpinLock(&ExpSessionAtomTablesLock, OldIrql);
    if (Table)
        return Table;

    /* The first atom of the session: make the table outside the lock, and drop it again if another thread was faster */
    New = ExAllocatePoolWithTag(NonPagedPool, sizeof(*New), TAG_ATOM);
    if (!New)
        return NULL;

    New->SessionId = SessionId;
    New->Table = NULL; /* RtlCreateAtomTable leaves a table that is there alone */
    Status = RtlCreateAtomTable(37, &New->Table);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(New, TAG_ATOM);
        return NULL;
    }

    KeAcquireSpinLock(&ExpSessionAtomTablesLock, &OldIrql);
    Session = ExpFindSessionAtomTableEntry(SessionId);
    if (Session)
    {
        Table = Session->Table;
    }
    else
    {
        InsertTailList(&ExpSessionAtomTables, &New->Link);
        Table = New->Table;
        New = NULL;
    }
    KeReleaseSpinLock(&ExpSessionAtomTablesLock, OldIrql);

    if (New)
    {
        RtlDestroyAtomTable(New->Table);
        ExFreePoolWithTag(New, TAG_ATOM);
    }

    return Table;
}

/* The last process of the session is gone: nothing can reach its tables any more */
VOID
NTAPI
ExpDeleteSessionAtomTable(
    _In_ ULONG SessionId)
{
    PEXP_SESSION_ATOM_TABLE Session;
    KIRQL OldIrql;

    KeAcquireSpinLock(&ExpSessionAtomTablesLock, &OldIrql);
    Session = ExpFindSessionAtomTableEntry(SessionId);
    if (Session)
        RemoveEntryList(&Session->Link);
    KeReleaseSpinLock(&ExpSessionAtomTablesLock, OldIrql);

    if (Session)
    {
        RtlDestroyAtomTable(Session->Table);
        ExFreePoolWithTag(Session, TAG_ATOM);
    }
}

/* PRIVATE FUNCTIONS *********************************************************/

/*++
 * @name ExpGetGlobalAtomTable
 *
 * Gets pointer to a global atom table, creates it if not already created
 *
 * @return Pointer to the RTL_ATOM_TABLE, or NULL if it's impossible
 *         to create atom table
 *
 * @remarks Internal function
 *
 *--*/
PRTL_ATOM_TABLE
NTAPI
ExpGetGlobalAtomTable(VOID)
{
    NTSTATUS Status;
    ULONG SessionId;
    PKWIN32_GLOBALATOMTABLE_CALLOUT Callout = ExpWin32GlobalAtomTableCallout;

    /* A process in a job with UI limits on global atoms has the job's own table (MSDN:
       JOBOBJECT_BASIC_UI_RESTRICTIONS). It lives as long as the job, which the process keeps. */
    /* win32k as a session image is reachable only from a process of a session that has it loaded: a system
       thread (no session) has no job with UI limits and uses the global table */
    if (Callout && (!MmIsWin32kASessionImage() || MmIsWin32kLoadedInCurrentSession()))
    {
        PRTL_ATOM_TABLE JobTable = Callout();
        if (JobTable) return JobTable;
    }

    /* A process of a session has the table of the session; one that is in no session has the system table */
    SessionId = MmGetSessionIdEx(PsGetCurrentProcess());
    if (SessionId != (ULONG)-1)
        return ExpGetSessionAtomTable(SessionId);

    /* Return it if we have one */
    if (GlobalAtomTable) return GlobalAtomTable;

    /* Create it */
    Status = RtlCreateAtomTable(37, &GlobalAtomTable);

    /* If we couldn't create it, return NULL */
    if (!NT_SUCCESS(Status)) return NULL;

    /* Return the newly created one */
    return GlobalAtomTable;
}

/* FUNCTIONS ****************************************************************/

/*++
 * @name NtAddAtom
 * @implemented
 *
 * Function NtAddAtom creates new Atom in Global Atom Table. If Atom
 * with the same name already exist, internal Atom counter is incremented.
 * See: http://undocumented.ntinternals.net/UserMode/Undocumented%20Functions/Atoms/NtAddAtom.html
 *
 * @param AtomName
 *        Atom name in Unicode
 *
 * @param AtomNameLength
 *        Length of the atom name
 *
 * @param Atom
 *        Pointer to RTL_ATOM
 *
 * @return STATUS_SUCCESS in case of success, proper error code
 *         otherwise.
 *
 * @remarks None
 *
 *--*/
NTSTATUS
NTAPI
NtAddAtom(IN PWSTR AtomName,
          IN ULONG AtomNameLength,
          OUT PRTL_ATOM Atom)
{
    PRTL_ATOM_TABLE AtomTable = ExpGetGlobalAtomTable();
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    LPWSTR CapturedName;
    ULONG CapturedSize;
    RTL_ATOM SafeAtom;
    PAGED_CODE();

    /* Check for the table */
    if (AtomTable == NULL) return STATUS_ACCESS_DENIED;

    /* Check for valid name */
    if (AtomNameLength > (RTL_MAXIMUM_ATOM_LENGTH * sizeof(WCHAR)))
    {
        /* Fail */
        DPRINT1("Atom name too long\n");
        return STATUS_INVALID_PARAMETER;
    }

    /* Check if we're called from user-mode or kernel-mode */
    if (PreviousMode == KernelMode)
    {
        /* Re-use the given name if kernel mode */
        CapturedName = AtomName;
    }
    else
    {
        /* Check if we have a name */
        if (AtomName)
        {
            /* Allocate an aligned buffer + the null char */
            CapturedSize = ((AtomNameLength + sizeof(WCHAR)) &
                            ~(sizeof(WCHAR) -1));
            CapturedName = ExAllocatePoolWithTag(PagedPool,
                                                 CapturedSize,
                                                 TAG_ATOM);

            if (!CapturedName)
            {
                /* Fail the call */
                return STATUS_INSUFFICIENT_RESOURCES;
            }

            /* Enter SEH */
            _SEH2_TRY
            {
                /* Probe the atom */
                ProbeForRead(AtomName, AtomNameLength, sizeof(WCHAR));

                /* Copy the name and null-terminate it */
                RtlCopyMemory(CapturedName, AtomName, AtomNameLength);
                CapturedName[AtomNameLength / sizeof(WCHAR)] = UNICODE_NULL;

                /* Probe the atom too */
                if (Atom) ProbeForWriteUshort(Atom);
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                /* Return the exception code */
                _SEH2_YIELD(return _SEH2_GetExceptionCode());
            }
            _SEH2_END;
        }
        else
        {
            /* No name */
            CapturedName = NULL;
        }
    }

    /* Call the runtime function */
    Status = RtlAddAtomToAtomTable(AtomTable, CapturedName, &SafeAtom);
    if (NT_SUCCESS(Status) && (Atom))
    {
        /* Success and caller wants the atom back.. .enter SEH */
        _SEH2_TRY
        {
            /* Return the atom */
            *Atom = SafeAtom;
        }
        _SEH2_EXCEPT(ExSystemExceptionFilter())
        {
            /* Get the exception code */
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    /* If we captured anything, free it */
    if ((CapturedName != NULL) && (CapturedName != AtomName))
        ExFreePoolWithTag(CapturedName, TAG_ATOM);

    /* Return to caller */
    return Status;
}

/*++
 * @name NtDeleteAtom
 * @implemented
 *
 * Removes Atom from Global Atom Table. If Atom's reference counter
 * is greater then 1, function decrements this counter, but Atom
 * stayed in Global Atom Table.
 * See: http://undocumented.ntinternals.net/UserMode/Undocumented%20Functions/Atoms/NtDeleteAtom.html
 *
 * @param Atom
 *        Atom identifier
 *
 * @return STATUS_SUCCESS in case of success, proper error code
 *         otherwise.
 *
 * @remarks None
 *
 *--*/
NTSTATUS
NTAPI
NtDeleteAtom(IN RTL_ATOM Atom)
{
    PRTL_ATOM_TABLE AtomTable = ExpGetGlobalAtomTable();
    PAGED_CODE();

    /* Check for valid table */
    if (AtomTable == NULL) return STATUS_ACCESS_DENIED;

    /* Call worker function */
    return RtlDeleteAtomFromAtomTable(AtomTable, Atom);
}

/*++
 * @name NtFindAtom
 * @implemented
 *
 * Retrieves existing Atom's identifier without incrementing Atom's
 * internal counter
 * See: http://undocumented.ntinternals.net/UserMode/Undocumented%20Functions/Atoms/NtFindAtom.html
 *
 * @param AtomName
 *        Atom name in Unicode
 *
 * @param AtomNameLength
 *        Length of the atom name
 *
 * @param Atom
 *        Pointer to RTL_ATOM
 *
 * @return STATUS_SUCCESS in case of success, proper error code
 *         otherwise.
 *
 * @remarks None
 *
 *--*/
NTSTATUS
NTAPI
NtFindAtom(IN PWSTR AtomName,
           IN ULONG AtomNameLength,
           OUT PRTL_ATOM Atom)
{
    PRTL_ATOM_TABLE AtomTable = ExpGetGlobalAtomTable();
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    _SEH2_VOLATILE LPWSTR CapturedName;
    ULONG CapturedSize;
    RTL_ATOM SafeAtom;
    PAGED_CODE();

    /* Check for the table */
    if (AtomTable == NULL) return STATUS_ACCESS_DENIED;

    /* Check for valid name */
    if (AtomNameLength > (RTL_MAXIMUM_ATOM_LENGTH * sizeof(WCHAR)))
    {
        /* Fail */
        DPRINT1("Atom name too long\n");
        return STATUS_INVALID_PARAMETER;
    }

    /* Re-use the given name if kernel mode or no atom name */
    CapturedName = AtomName;

    /* Check if we're called from user-mode*/
    if (PreviousMode != KernelMode)
    {
        /* Enter SEH */
        _SEH2_TRY
        {
            /* Check if we have a name */
            if (AtomName)
            {
                /* Probe the atom */
                ProbeForRead(AtomName, AtomNameLength, sizeof(WCHAR));

                /* Allocate an aligned buffer + the null char */
                CapturedSize = ((AtomNameLength + sizeof(WCHAR)) &~
                                (sizeof(WCHAR) -1));
                CapturedName = ExAllocatePoolWithQuotaTag(PagedPool,
                                                          CapturedSize,
                                                          TAG_ATOM);
                /* Copy the name and null-terminate it */
                RtlCopyMemory(CapturedName, AtomName, AtomNameLength);
                CapturedName[AtomNameLength / sizeof(WCHAR)] = UNICODE_NULL;

                /* Probe the atom too */
                if (Atom) ProbeForWriteUshort(Atom);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            if (CapturedName != AtomName)
            {
                ExFreePoolWithTag(CapturedName, TAG_ATOM);
            }

            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Call the runtime function */
    Status = RtlLookupAtomInAtomTable(AtomTable, CapturedName, &SafeAtom);
    if (NT_SUCCESS(Status) && (Atom))
    {
        /* Success and caller wants the atom back... enter SEH */
        _SEH2_TRY
        {
            /* Return the atom */
            *Atom = SafeAtom;
        }
        _SEH2_EXCEPT(ExSystemExceptionFilter())
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    /* If we captured anything, free it */
    if ((CapturedName) && (CapturedName != AtomName))
        ExFreePoolWithTag(CapturedName, TAG_ATOM);

    /* Return to caller */
    return Status;
}

/*++
 * @name NtQueryInformationAtom
 * @implemented
 *
 * Gets single Atom properties or reads Global Atom Table
 * See: http://undocumented.ntinternals.net/UserMode/Undocumented%20Functions/Atoms/NtQueryInformationAtom.html
 *
 * @param Atom
 *        Atom to query. If AtomInformationClass parameter is
 *        AtomTableInformation, Atom parameter is not used.
 *
 * @param AtomInformationClass
 *        See ATOM_INFORMATION_CLASS enumeration type for details
 *
 * @param AtomInformation
 *        Result of call - pointer to user's allocated buffer for data
 *
 * @param AtomInformationLength
 *        Size of AtomInformation buffer, in bytes
 *
 * @param ReturnLength
 *        Pointer to ULONG value containing required AtomInformation
 *        buffer size
 *
 * @return STATUS_SUCCESS in case of success, proper error code
 *         otherwise.
 *
 * @remarks None
 *
 *--*/
NTSTATUS
NTAPI
NtQueryInformationAtom(RTL_ATOM Atom,
                       ATOM_INFORMATION_CLASS AtomInformationClass,
                       PVOID AtomInformation,
                       ULONG AtomInformationLength,
                       PULONG ReturnLength)
{
    PRTL_ATOM_TABLE AtomTable = ExpGetGlobalAtomTable();
    PATOM_BASIC_INFORMATION BasicInformation = AtomInformation;
    PATOM_TABLE_INFORMATION TableInformation = AtomInformation;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Flags, UsageCount, NameLength, RequiredLength = 0;
    ULONG AtomCount, MaxAtomCount;
    WCHAR Name[RTL_MAXIMUM_ATOM_LENGTH + 1];
    PRTL_ATOM AtomList = NULL;
    KPROCESSOR_MODE PreviousMode;

    PAGED_CODE();

    /* Check for valid table */
    if (AtomTable == NULL) return STATUS_ACCESS_DENIED;

    PreviousMode = ExGetPreviousMode();

    _SEH2_TRY
    {
        /* Probe the parameters */
        if (PreviousMode != KernelMode)
        {
            ProbeForWrite(AtomInformation,
                          AtomInformationLength,
                          sizeof(ULONG));

            if (ReturnLength != NULL)
            {
                ProbeForWriteUlong(ReturnLength);
            }
        }

        /* Choose class */
        switch (AtomInformationClass)
        {
            /* Caller requested info about an atom */
            case AtomBasicInformation:

                /* Size check */
                RequiredLength = FIELD_OFFSET(ATOM_BASIC_INFORMATION, Name);
                if (RequiredLength > AtomInformationLength)
                {
                    /* Fail */
                    DPRINT1("Buffer too small\n");
                    Status = STATUS_INFO_LENGTH_MISMATCH;
                    _SEH2_LEAVE;
                }

                /* Prepare query */
                UsageCount = 0;
                NameLength = AtomInformationLength - RequiredLength;
                if (NameLength >= sizeof(WCHAR))
                    BasicInformation->Name[0] = UNICODE_NULL;
                NameLength = min(NameLength, sizeof(Name));

                /* A cut name of an odd length does not fill the characters that are copied below */
                RtlZeroMemory(Name, sizeof(Name));

                /* Query the data. The table is locked meanwhile, so nothing of the caller is touched there */
                Status = RtlQueryAtomInAtomTable(AtomTable,
                                                 Atom,
                                                 &UsageCount,
                                                 &Flags,
                                                 Name,
                                                 &NameLength);
                if (NT_SUCCESS(Status))
                {
                    RtlCopyMemory(BasicInformation->Name, Name, NameLength + sizeof(WCHAR));

                    /* Return data */
                    BasicInformation->UsageCount = (USHORT)UsageCount;
                    BasicInformation->Flags = (USHORT)Flags;
                    BasicInformation->NameLength = (USHORT)NameLength;
                    RequiredLength += NameLength + sizeof(WCHAR);
                }
                break;

            /* Caller requested info about an Atom Table */
            case AtomTableInformation:

                /* Size check */
                RequiredLength = FIELD_OFFSET(ATOM_TABLE_INFORMATION, Atoms);
                if (RequiredLength > AtomInformationLength)
                {
                    /* Fail */
                    DPRINT1("Buffer too small\n");
                    Status = STATUS_INFO_LENGTH_MISMATCH;
                    _SEH2_LEAVE;
                }

                /* A table has no more atoms than there are numbers from 0xC000 on */
                MaxAtomCount = (AtomInformationLength - RequiredLength) / sizeof(RTL_ATOM);
                MaxAtomCount = min(MaxAtomCount, 0x10000 - 0xC000);
                if (MaxAtomCount != 0)
                {
                    AtomList = ExAllocatePoolWithTag(PagedPool, MaxAtomCount * sizeof(RTL_ATOM), TAG_ATOM);
                    if (AtomList == NULL)
                    {
                        Status = STATUS_INSUFFICIENT_RESOURCES;
                        _SEH2_LEAVE;
                    }
                }

                /* Query the data. The table is locked meanwhile, so nothing of the caller is touched there */
                Status = RtlQueryAtomListInAtomTable(AtomTable, MaxAtomCount, &AtomCount, AtomList);

                /* The count is the one of the table also when the list does not fit */
                TableInformation->NumberOfAtoms = AtomCount;
                RtlCopyMemory(TableInformation->Atoms, AtomList, min(AtomCount, MaxAtomCount) * sizeof(RTL_ATOM));
                if (NT_SUCCESS(Status))
                {
                    /* Update the return length */
                    RequiredLength += AtomCount * sizeof(RTL_ATOM);
                }
                break;

            /* Caller was on crack */
            default:

                /* Unrecognized class */
                Status = STATUS_INVALID_INFO_CLASS;
                break;
        }

        /* Return the required size */
        if (ReturnLength != NULL)
        {
            *ReturnLength = RequiredLength;
        }
    }
    _SEH2_EXCEPT(ExSystemExceptionFilter())
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (AtomList != NULL)
        ExFreePoolWithTag(AtomList, TAG_ATOM);

    /* Return to caller */
    return Status;
}

/* EOF */
