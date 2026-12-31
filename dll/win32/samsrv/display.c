/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         Security Account Manager (SAM) Server
 * FILE:            reactos/dll/win32/samsrv/display.c
 * PURPOSE:         Display information of the accounts of a domain
 *
 * PROGRAMMERS:     Eric Kohl
 */

#include "samsrv.h"

#include <winuser.h>
#include <winnls.h>

/* GLOBALS *****************************************************************/

/* One account of the domain, with the fields of all display classes */
typedef struct _DISPLAY_ENTRY
{
    ULONG Rid;
    ULONG AccountControl;   /* the account control flags of a user, the attributes of a group */
    RPC_UNICODE_STRING AccountName;
    RPC_UNICODE_STRING AdminComment;
    RPC_UNICODE_STRING FullName;
} DISPLAY_ENTRY, *PDISPLAY_ENTRY;

typedef struct _DISPLAY_LIST
{
    PDISPLAY_ENTRY Entries;
    ULONG Count;
    ULONG Capacity;
} DISPLAY_LIST, *PDISPLAY_LIST;


/* FUNCTIONS ***************************************************************/

static
VOID
SampFreeDisplayString(
    _Inout_ PRPC_UNICODE_STRING String)
{
    if (String->Buffer != NULL)
        midl_user_free(String->Buffer);

    String->Buffer = NULL;
    String->Length = 0;
    String->MaximumLength = 0;
}


static
VOID
SampFreeDisplayList(
    _Inout_ PDISPLAY_LIST List)
{
    ULONG i;

    for (i = 0; i < List->Count; i++)
    {
        SampFreeDisplayString(&List->Entries[i].AccountName);
        SampFreeDisplayString(&List->Entries[i].AdminComment);
        SampFreeDisplayString(&List->Entries[i].FullName);
    }

    if (List->Entries != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, List->Entries);

    List->Entries = NULL;
    List->Count = 0;
    List->Capacity = 0;
}


static
NTSTATUS
SampAppendDisplayEntry(
    _Inout_ PDISPLAY_LIST List,
    _Out_ PDISPLAY_ENTRY *Entry)
{
    PDISPLAY_ENTRY NewEntries;
    ULONG NewCapacity;

    if (List->Count == List->Capacity)
    {
        NewCapacity = (List->Capacity == 0) ? 16 : List->Capacity * 2;
        NewEntries = RtlAllocateHeap(RtlGetProcessHeap(),
                                     HEAP_ZERO_MEMORY,
                                     NewCapacity * sizeof(DISPLAY_ENTRY));
        if (NewEntries == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        if (List->Entries != NULL)
        {
            RtlCopyMemory(NewEntries, List->Entries, List->Count * sizeof(DISPLAY_ENTRY));
            RtlFreeHeap(RtlGetProcessHeap(), 0, List->Entries);
        }

        List->Entries = NewEntries;
        List->Capacity = NewCapacity;
    }

    *Entry = &List->Entries[List->Count];
    RtlZeroMemory(*Entry, sizeof(DISPLAY_ENTRY));
    List->Count++;

    return STATUS_SUCCESS;
}


/* Reads the accounts of the users (Class is DomainDisplayUser or DomainDisplayMachine) or the groups of the domain */
static
NTSTATUS
SampReadDisplayList(
    _In_ PSAM_DB_OBJECT DomainObject,
    _In_ DOMAIN_DISPLAY_INFORMATION Class,
    _Inout_ PDISPLAY_LIST List)
{
    HANDLE ContainerKeyHandle = NULL;
    WCHAR KeyName[64];
    PSAM_DB_OBJECT Object;
    SAM_USER_FIXED_DATA FixedUserData;
    SAM_GROUP_FIXED_DATA FixedGroupData;
    PDISPLAY_ENTRY Entry;
    ULONG EnumIndex, Rid, Size, DataType;
    BOOLEAN IsGroup = (Class == DomainDisplayGroup);
    BOOLEAN Wanted;
    NTSTATUS Status;

    Status = SampRegOpenKey(DomainObject->KeyHandle,
                            IsGroup ? L"Groups" : L"Users",
                            KEY_READ,
                            &ContainerKeyHandle);
    if (!NT_SUCCESS(Status))
        return Status;

    for (EnumIndex = 0; ; EnumIndex++)
    {
        Status = SampRegEnumerateSubKey(ContainerKeyHandle,
                                        EnumIndex,
                                        ARRAYSIZE(KeyName),
                                        KeyName);
        if (!NT_SUCCESS(Status))
        {
            if (Status == STATUS_NO_MORE_ENTRIES)
                Status = STATUS_SUCCESS;
            break;
        }

        /* The container also holds the "Names" key, which is no account */
        Rid = wcstoul(KeyName, NULL, 16);
        if (Rid == 0 || Rid == ULONG_MAX)
            continue;

        Status = SampOpenDbObject(DomainObject,
                                  IsGroup ? L"Groups" : L"Users",
                                  KeyName,
                                  Rid,
                                  IsGroup ? SamDbGroupObject : SamDbUserObject,
                                  0,
                                  &Object);
        if (!NT_SUCCESS(Status))
        {
            Status = STATUS_SUCCESS;
            continue;
        }

        Entry = NULL;
        Wanted = FALSE;

        if (IsGroup)
        {
            Size = sizeof(FixedGroupData);
            if (NT_SUCCESS(SampGetObjectAttribute(Object, L"F", &DataType, &FixedGroupData, &Size)))
            {
                Wanted = TRUE;
            }
        }
        else
        {
            Size = sizeof(FixedUserData);
            if (NT_SUCCESS(SampGetObjectAttribute(Object, L"F", &DataType, &FixedUserData, &Size)))
            {
                /* The users list holds the normal accounts, the machine list the workstation and server accounts */
                if (Class == DomainDisplayUser)
                    Wanted = (FixedUserData.UserAccountControl & USER_NORMAL_ACCOUNT) != 0;
                else
                    Wanted = (FixedUserData.UserAccountControl &
                              (USER_WORKSTATION_TRUST_ACCOUNT | USER_SERVER_TRUST_ACCOUNT)) != 0;
            }
        }

        if (Wanted)
        {
            Status = SampAppendDisplayEntry(List, &Entry);
            if (NT_SUCCESS(Status))
            {
                Entry->Rid = Rid;
                Entry->AccountControl = IsGroup ? FixedGroupData.Attributes : FixedUserData.UserAccountControl;

                Status = SampGetObjectAttributeString(Object, L"Name", &Entry->AccountName);
                /* An account without one of the optional strings is still listed */
                if (NT_SUCCESS(Status))
                {
                    NTSTATUS StringStatus;

                    StringStatus = SampGetObjectAttributeString(Object, L"AdminComment", &Entry->AdminComment);
                    if (!NT_SUCCESS(StringStatus) && StringStatus != STATUS_OBJECT_NAME_NOT_FOUND)
                        Status = StringStatus;

                    if (NT_SUCCESS(Status) && Class == DomainDisplayUser)
                    {
                        StringStatus = SampGetObjectAttributeString(Object, L"FullName", &Entry->FullName);
                        if (!NT_SUCCESS(StringStatus) && StringStatus != STATUS_OBJECT_NAME_NOT_FOUND)
                            Status = StringStatus;
                    }
                }
            }
        }

        SampCloseDbObject(Object);

        if (!NT_SUCCESS(Status))
            break;
    }

    SampRegCloseKey(&ContainerKeyHandle);

    return Status;
}


/*
 * The names of a display list are ordered by the linguistic collation, without regard to case, as Windows orders them
 * (measured: '_', '~' and the digits sort before the letters, so "orm4_alpha" comes before "orm4std").
 */
static
LONG
SampCompareDisplayNames(
    _In_ PCUNICODE_STRING A,
    _In_ PCUNICODE_STRING B)
{
    int Result;

    Result = CompareStringW(LOCALE_INVARIANT,
                            NORM_IGNORECASE,
                            A->Buffer,
                            A->Length / sizeof(WCHAR),
                            B->Buffer,
                            B->Length / sizeof(WCHAR));
    if (Result == 0)
        return RtlCompareUnicodeString(A, B, TRUE);

    return Result - CSTR_EQUAL;
}


static
int
__cdecl
SampCompareDisplayEntries(
    const void *Left,
    const void *Right)
{
    const DISPLAY_ENTRY *A = Left, *B = Right;
    UNICODE_STRING NameA, NameB;
    LONG Result;

    NameA.Length = A->AccountName.Length;
    NameA.MaximumLength = A->AccountName.MaximumLength;
    NameA.Buffer = A->AccountName.Buffer;
    NameB.Length = B->AccountName.Length;
    NameB.MaximumLength = B->AccountName.MaximumLength;
    NameB.Buffer = B->AccountName.Buffer;

    Result = SampCompareDisplayNames(&NameA, &NameB);
    if (Result != 0)
        return Result;

    /* Same name: keep the order stable */
    return (A->Rid > B->Rid) - (A->Rid < B->Rid);
}


static
NTSTATUS
SampCopyDisplayString(
    _Out_ PRPC_UNICODE_STRING Target,
    _In_ PRPC_UNICODE_STRING Source)
{
    Target->Length = Source->Length;
    Target->MaximumLength = Source->Length;
    Target->Buffer = NULL;

    if (Source->Length == 0 || Source->Buffer == NULL)
    {
        Target->Length = 0;
        Target->MaximumLength = 0;
        return STATUS_SUCCESS;
    }

    Target->Buffer = midl_user_allocate(Source->Length);
    if (Target->Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Target->Buffer, Source->Buffer, Source->Length);
    return STATUS_SUCCESS;
}


/* Size that the entry takes on the client side: the structure and the strings */
static
ULONG
SampDisplayEntrySize(
    _In_ DOMAIN_DISPLAY_INFORMATION Class,
    _In_ PDISPLAY_ENTRY Entry)
{
    ULONG Size;

    switch (Class)
    {
        case DomainDisplayUser:
            Size = sizeof(SAMPR_DOMAIN_DISPLAY_USER) + Entry->FullName.Length;
            break;
        case DomainDisplayMachine:
            Size = sizeof(SAMPR_DOMAIN_DISPLAY_MACHINE);
            break;
        default:
            Size = sizeof(SAMPR_DOMAIN_DISPLAY_GROUP);
            break;
    }

    return Size + Entry->AccountName.Length + Entry->AdminComment.Length;
}


/*
 * Returns the entries of the users, the machines or the groups of the domain in the order of their names.
 * Index is the position of the first entry; at most EntryCount entries are returned, and not more than
 * PreferredMaximumLength bytes (MAXULONG: no limit; at least one entry is returned when there is one).
 * STATUS_MORE_ENTRIES tells that more entries follow.
 */
NTSTATUS
SampQueryDisplayInformation(
    _In_ PSAM_DB_OBJECT DomainObject,
    _In_ DOMAIN_DISPLAY_INFORMATION Class,
    _In_ ULONG Index,
    _In_ ULONG EntryCount,
    _In_ ULONG PreferredMaximumLength,
    _Out_ PULONG TotalAvailable,
    _Out_ PULONG TotalReturned,
    _Out_ PSAMPR_DISPLAY_INFO_BUFFER Buffer)
{
    DISPLAY_LIST List = {NULL, 0, 0};
    PDISPLAY_ENTRY Entry;
    ULONG First, Count, Bytes, Size, Remaining, i;
    PVOID Array = NULL;
    NTSTATUS Status;

    *TotalAvailable = 0;
    *TotalReturned = 0;
    RtlZeroMemory(Buffer, sizeof(*Buffer));

    if (Class != DomainDisplayUser &&
        Class != DomainDisplayMachine &&
        Class != DomainDisplayGroup)
        return STATUS_INVALID_INFO_CLASS;

    Status = SampReadDisplayList(DomainObject, Class, &List);
    if (!NT_SUCCESS(Status))
        goto done;

    if (List.Count > 1)
        qsort(List.Entries, List.Count, sizeof(DISPLAY_ENTRY), SampCompareDisplayEntries);

    /* The size of everything from the first entry on */
    First = (Index < List.Count) ? Index : List.Count;
    for (i = First; i < List.Count; i++)
        *TotalAvailable += SampDisplayEntrySize(Class, &List.Entries[i]);

    /* Choose the entries: the count asked for, the byte limit, but one at least */
    Count = 0;
    Bytes = 0;
    for (i = First; i < List.Count && Count < EntryCount; i++)
    {
        Size = SampDisplayEntrySize(Class, &List.Entries[i]);
        if (Count != 0 && PreferredMaximumLength != MAXULONG && Bytes + Size > PreferredMaximumLength)
            break;

        Bytes += Size;
        Count++;
    }

    /* A request for no entries is answered with none and without "more": nothing was asked that is left out */
    Remaining = (EntryCount == 0) ? 0 : List.Count - First - Count;

    if (Count != 0)
    {
        switch (Class)
        {
            case DomainDisplayUser:
                Array = midl_user_allocate(Count * sizeof(SAMPR_DOMAIN_DISPLAY_USER));
                break;
            case DomainDisplayMachine:
                Array = midl_user_allocate(Count * sizeof(SAMPR_DOMAIN_DISPLAY_MACHINE));
                break;
            default:
                Array = midl_user_allocate(Count * sizeof(SAMPR_DOMAIN_DISPLAY_GROUP));
                break;
        }

        if (Array == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto done;
        }

        RtlZeroMemory(Array, Count * ((Class == DomainDisplayUser) ? sizeof(SAMPR_DOMAIN_DISPLAY_USER) :
                                      (Class == DomainDisplayMachine) ? sizeof(SAMPR_DOMAIN_DISPLAY_MACHINE) :
                                                                        sizeof(SAMPR_DOMAIN_DISPLAY_GROUP)));
    }

    /* Hand the strings to the buffer, which then owns them */
    switch (Class)
    {
        case DomainDisplayUser:
            Buffer->UserInformation.EntriesRead = Count;
            Buffer->UserInformation.Buffer = Array;
            break;
        case DomainDisplayMachine:
            Buffer->MachineInformation.EntriesRead = Count;
            Buffer->MachineInformation.Buffer = Array;
            break;
        default:
            Buffer->GroupInformation.EntriesRead = Count;
            Buffer->GroupInformation.Buffer = Array;
            break;
    }

    for (i = 0; i < Count; i++)
    {
        Entry = &List.Entries[First + i];

        switch (Class)
        {
            case DomainDisplayUser:
            {
                PSAMPR_DOMAIN_DISPLAY_USER User = &((PSAMPR_DOMAIN_DISPLAY_USER)Array)[i];

                User->Index = First + i;
                User->Rid = Entry->Rid;
                User->AccountControl = Entry->AccountControl;
                Status = SampCopyDisplayString(&User->AccountName, &Entry->AccountName);
                if (NT_SUCCESS(Status))
                    Status = SampCopyDisplayString(&User->AdminComment, &Entry->AdminComment);
                if (NT_SUCCESS(Status))
                    Status = SampCopyDisplayString(&User->FullName, &Entry->FullName);
                break;
            }

            case DomainDisplayMachine:
            {
                PSAMPR_DOMAIN_DISPLAY_MACHINE Machine = &((PSAMPR_DOMAIN_DISPLAY_MACHINE)Array)[i];

                Machine->Index = First + i;
                Machine->Rid = Entry->Rid;
                Machine->AccountControl = Entry->AccountControl;
                Status = SampCopyDisplayString(&Machine->AccountName, &Entry->AccountName);
                if (NT_SUCCESS(Status))
                    Status = SampCopyDisplayString(&Machine->AdminComment, &Entry->AdminComment);
                break;
            }

            default:
            {
                PSAMPR_DOMAIN_DISPLAY_GROUP Group = &((PSAMPR_DOMAIN_DISPLAY_GROUP)Array)[i];

                Group->Index = First + i;
                Group->Rid = Entry->Rid;
                Group->Attributes = Entry->AccountControl;
                Status = SampCopyDisplayString(&Group->AccountName, &Entry->AccountName);
                if (NT_SUCCESS(Status))
                    Status = SampCopyDisplayString(&Group->AdminComment, &Entry->AdminComment);
                break;
            }
        }

        if (!NT_SUCCESS(Status))
            goto done;
    }

    *TotalReturned = Bytes;
    Status = (Remaining != 0) ? STATUS_MORE_ENTRIES : STATUS_SUCCESS;

done:
    if (!NT_SUCCESS(Status))
    {
        /* The entries that were handed to the buffer are freed with it (the strings that are not set are NULL) */
        if (Array != NULL)
        {
            SamIFree_SAMPR_DISPLAY_INFO_BUFFER(Buffer, Class);
            RtlZeroMemory(Buffer, sizeof(*Buffer));
        }

        *TotalAvailable = 0;
        *TotalReturned = 0;
    }

    SampFreeDisplayList(&List);

    return Status;
}


/*
 * Returns the index (in the order of the names) of the first entry of the class whose name is not before the
 * prefix, in the collation of the list, without regard to case; STATUS_NO_MORE_ENTRIES when every entry is before
 * it (or there are none, as for the machine accounts of a computer that has none).
 */
NTSTATUS
SampGetDisplayEnumerationIndex(
    _In_ PSAM_DB_OBJECT DomainObject,
    _In_ DOMAIN_DISPLAY_INFORMATION Class,
    _In_ PRPC_UNICODE_STRING Prefix,
    _Out_ PULONG Index)
{
    DISPLAY_LIST List = {NULL, 0, 0};
    UNICODE_STRING PrefixString, Name;
    ULONG i;
    NTSTATUS Status;

    *Index = 0;

    if (Class != DomainDisplayUser &&
        Class != DomainDisplayMachine &&
        Class != DomainDisplayGroup)
        return STATUS_INVALID_INFO_CLASS;

    Status = SampReadDisplayList(DomainObject, Class, &List);
    if (!NT_SUCCESS(Status))
        goto done;

    if (List.Count > 1)
        qsort(List.Entries, List.Count, sizeof(DISPLAY_ENTRY), SampCompareDisplayEntries);

    PrefixString.Length = Prefix->Length;
    PrefixString.MaximumLength = Prefix->MaximumLength;
    PrefixString.Buffer = Prefix->Buffer;

    Status = STATUS_NO_MORE_ENTRIES;
    for (i = 0; i < List.Count; i++)
    {
        Name.Length = List.Entries[i].AccountName.Length;
        Name.MaximumLength = List.Entries[i].AccountName.MaximumLength;
        Name.Buffer = List.Entries[i].AccountName.Buffer;

        if (SampCompareDisplayNames(&Name, &PrefixString) >= 0)
        {
            *Index = i;
            Status = STATUS_SUCCESS;
            break;
        }
    }

done:
    SampFreeDisplayList(&List);

    return Status;
}


NTSTATUS
SampInitializeDisplayCache(VOID)
{
    TRACE("SampInitializeDisplayCache()\n");
    return STATUS_SUCCESS;
}


NTSTATUS
SampShutdownDisplayCache(VOID)
{
    TRACE("SampShutdownDisplayCache()\n");
    return STATUS_SUCCESS;
}

/* EOF */
