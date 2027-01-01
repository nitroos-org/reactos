/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NtQueryDirectoryObject: what a walk over an object directory returns.
 *              A directory of the test with five events, walked with one large buffer, entry by
 *              entry, from a given index, with a restart, with a buffer too small for one entry
 *              and with one that holds two entries at a time: the status, the entries, the index
 *              of the next entry and the returned length of each call. Then \BaseNamedObjects is
 *              walked entry by entry and with a buffer for many, and both walks find an event the
 *              test put there.
 */

#include "precomp.h"

#define ENTRIES 5

typedef struct _WALK
{
    ULONG Count;
    WCHAR Names[ENTRIES][16];
} WALK, *PWALK;

static ULONG
EntryLength(PCWSTR Name, PCWSTR TypeName)
{
    return sizeof(OBJECT_DIRECTORY_INFORMATION) +
           (wcslen(Name) + 1) * sizeof(WCHAR) + (wcslen(TypeName) + 1) * sizeof(WCHAR);
}

/* Counts the entries in a returned buffer up to the empty one; checks that they are events with a
   terminated name inside the buffer */
static ULONG
CheckEntries(PVOID Buffer, ULONG BufferLength, PWALK Walk)
{
    POBJECT_DIRECTORY_INFORMATION Info = Buffer;
    ULONG Count = 0;

    while (Info->Name.Buffer != NULL)
    {
        ok((PUCHAR)Info->Name.Buffer > (PUCHAR)Buffer &&
           (PUCHAR)Info->Name.Buffer + Info->Name.MaximumLength <= (PUCHAR)Buffer + BufferLength,
           "Entry %lu: name at %p, buffer %p + %lu\n", Count, Info->Name.Buffer, Buffer, BufferLength);
        ok(Info->Name.MaximumLength == Info->Name.Length + sizeof(WCHAR), "Entry %lu: lengths %u, %u\n",
           Count, Info->Name.Length, Info->Name.MaximumLength);
        ok(Info->Name.Buffer[Info->Name.Length / sizeof(WCHAR)] == UNICODE_NULL, "Entry %lu: name not terminated\n", Count);
        ok(Info->TypeName.Length == 5 * sizeof(WCHAR) && !wcscmp(Info->TypeName.Buffer, L"Event"),
           "Entry %lu: type '%wZ'\n", Count, &Info->TypeName);
        if (Walk != NULL && Walk->Count < ENTRIES)
        {
            wcsncpy(Walk->Names[Walk->Count], Info->Name.Buffer, RTL_NUMBER_OF(Walk->Names[0]) - 1);
            Walk->Names[Walk->Count][RTL_NUMBER_OF(Walk->Names[0]) - 1] = UNICODE_NULL;
            Walk->Count++;
        }
        Count++;
        Info++;
    }
    ok(Info->Name.Length == 0 && Info->TypeName.Buffer == NULL && Info->TypeName.Length == 0,
       "The entry after the last is not empty\n");
    return Count;
}

static void
TestOwnDirectory(void)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name;
    HANDLE hDirectory, hEvents[ENTRIES];
    WCHAR NameBuffer[16];
    UCHAR Buffer[1024];
    WALK Bulk, Single, Paged;
    NTSTATUS Status;
    ULONG i, j, Context, ReturnLength, Expected, Count, Found;

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = NtCreateDirectoryObject(&hDirectory, DIRECTORY_ALL_ACCESS, &ObjectAttributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    /* An empty directory */
    Context = 77;
    ReturnLength = 77;
    Status = NtQueryDirectoryObject(hDirectory, Buffer, sizeof(Buffer), FALSE, TRUE, &Context, &ReturnLength);
    ok_ntstatus(Status, STATUS_NO_MORE_ENTRIES);
    ok(Context == 77, "Context %lu\n", Context);
    ok(ReturnLength == sizeof(OBJECT_DIRECTORY_INFORMATION), "ReturnLength %lu\n", ReturnLength);

    Expected = sizeof(OBJECT_DIRECTORY_INFORMATION);
    for (i = 0; i < ENTRIES; i++)
    {
        StringCbPrintfW(NameBuffer, sizeof(NameBuffer), L"Entry%lu", i);
        RtlInitUnicodeString(&Name, NameBuffer);
        InitializeObjectAttributes(&ObjectAttributes, &Name, 0, hDirectory, NULL);
        Status = NtCreateEvent(&hEvents[i], EVENT_ALL_ACCESS, &ObjectAttributes, NotificationEvent, FALSE);
        ok_ntstatus(Status, STATUS_SUCCESS);
        Expected += EntryLength(NameBuffer, L"Event");
    }

    /* All entries with one call */
    RtlZeroMemory(&Bulk, sizeof(Bulk));
    RtlFillMemory(Buffer, sizeof(Buffer), 0x55);
    Context = 77;
    ReturnLength = 0;
    Status = NtQueryDirectoryObject(hDirectory, Buffer, sizeof(Buffer), FALSE, TRUE, &Context, &ReturnLength);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(Context == ENTRIES, "Context %lu\n", Context);
    ok(ReturnLength == Expected, "ReturnLength %lu, expected %lu\n", ReturnLength, Expected);
    Count = CheckEntries(Buffer, sizeof(Buffer), &Bulk);
    ok(Count == ENTRIES, "%lu entries\n", Count);

    /* Each name once */
    for (i = 0; i < ENTRIES; i++)
    {
        StringCbPrintfW(NameBuffer, sizeof(NameBuffer), L"Entry%lu", i);
        for (j = 0, Found = 0; j < Bulk.Count; j++)
            if (!wcscmp(Bulk.Names[j], NameBuffer)) Found++;
        ok(Found == 1, "%ls was returned %lu times\n", NameBuffer, Found);
    }

    /* Nothing after the last */
    ReturnLength = 77;
    Status = NtQueryDirectoryObject(hDirectory, Buffer, sizeof(Buffer), FALSE, FALSE, &Context, &ReturnLength);
    ok_ntstatus(Status, STATUS_NO_MORE_ENTRIES);
    ok(Context == ENTRIES, "Context %lu\n", Context);
    ok(ReturnLength == sizeof(OBJECT_DIRECTORY_INFORMATION), "ReturnLength %lu\n", ReturnLength);

    /* Entry by entry: the same entries in the same order */
    RtlZeroMemory(&Single, sizeof(Single));
    Context = 77;
    for (i = 0; i < ENTRIES; i++)
    {
        ReturnLength = 0;
        Status = NtQueryDirectoryObject(hDirectory, Buffer, sizeof(Buffer), TRUE, i == 0, &Context, &ReturnLength);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(Context == i + 1, "Entry %lu: Context %lu\n", i, Context);
        Count = CheckEntries(Buffer, sizeof(Buffer), &Single);
        ok(Count == 1, "Entry %lu: %lu entries\n", i, Count);
        if (Single.Count == i + 1)
        {
            ok(!wcscmp(Single.Names[i], Bulk.Names[i]), "Entry %lu is %ls, was %ls\n", i, Single.Names[i], Bulk.Names[i]);
            ok(ReturnLength == sizeof(OBJECT_DIRECTORY_INFORMATION) + EntryLength(Single.Names[i], L"Event"),
               "Entry %lu: ReturnLength %lu\n", i, ReturnLength);
        }
    }
    Status = NtQueryDirectoryObject(hDirectory, Buffer, sizeof(Buffer), TRUE, FALSE, &Context, NULL);
    ok_ntstatus(Status, STATUS_NO_MORE_ENTRIES);
    ok(Context == ENTRIES, "Context %lu\n", Context);

    /* From a given index; a restart ignores the index */
    Context = 2;
    Status = NtQueryDirectoryObject(hDirectory, Buffer, sizeof(Buffer), TRUE, FALSE, &Context, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(Context == 3, "Context %lu\n", Context);
    ok(!wcscmp(((POBJECT_DIRECTORY_INFORMATION)Buffer)->Name.Buffer, Bulk.Names[2]), "Index 2 gave %wZ\n",
       &((POBJECT_DIRECTORY_INFORMATION)Buffer)->Name);

    Context = 3;
    Status = NtQueryDirectoryObject(hDirectory, Buffer, sizeof(Buffer), TRUE, TRUE, &Context, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(Context == 1, "Context %lu\n", Context);
    ok(!wcscmp(((POBJECT_DIRECTORY_INFORMATION)Buffer)->Name.Buffer, Bulk.Names[0]), "The restart gave %wZ\n",
       &((POBJECT_DIRECTORY_INFORMATION)Buffer)->Name);

    /* A buffer too small for one entry: the length that is needed, nothing else */
    Context = 77;
    ReturnLength = 0;
    Status = NtQueryDirectoryObject(hDirectory, Buffer, sizeof(OBJECT_DIRECTORY_INFORMATION), TRUE, TRUE, &Context, &ReturnLength);
    ok_ntstatus(Status, STATUS_BUFFER_TOO_SMALL);
    ok(Context == 77, "Context %lu\n", Context);
    Expected = sizeof(OBJECT_DIRECTORY_INFORMATION) + EntryLength(Bulk.Names[0], L"Event");
    ok(ReturnLength == Expected, "ReturnLength %lu, expected %lu\n", ReturnLength, Expected);

    Status = NtQueryDirectoryObject(hDirectory, Buffer, Expected, TRUE, TRUE, &Context, &ReturnLength);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(Context == 1, "Context %lu\n", Context);
    ok(ReturnLength == Expected, "ReturnLength %lu, expected %lu\n", ReturnLength, Expected);

    /* A buffer for two entries at a time */
    RtlZeroMemory(&Paged, sizeof(Paged));
    Expected = sizeof(OBJECT_DIRECTORY_INFORMATION) + 2 * EntryLength(L"Entry0", L"Event");
    Context = 77;
    for (i = 0; i < ENTRIES; i += 2)
    {
        ReturnLength = 0;
        Status = NtQueryDirectoryObject(hDirectory, Buffer, Expected, FALSE, i == 0, &Context, &ReturnLength);
        if (i + 2 < ENTRIES)
            ok_ntstatus(Status, STATUS_MORE_ENTRIES);
        else
            ok_ntstatus(Status, STATUS_SUCCESS);
        Count = CheckEntries(Buffer, Expected, &Paged);
        ok(Count == min(2, ENTRIES - i), "From %lu: %lu entries\n", i, Count);
        ok(Context == min(i + 2, ENTRIES), "From %lu: Context %lu\n", i, Context);
        ok(ReturnLength == sizeof(OBJECT_DIRECTORY_INFORMATION) + Count * EntryLength(L"Entry0", L"Event"),
           "From %lu: ReturnLength %lu\n", i, ReturnLength);
    }
    ok(Paged.Count == ENTRIES, "%lu entries in all\n", Paged.Count);
    for (i = 0; i < Paged.Count && i < Bulk.Count; i++)
        ok(!wcscmp(Paged.Names[i], Bulk.Names[i]), "Entry %lu is %ls, was %ls\n", i, Paged.Names[i], Bulk.Names[i]);

    for (i = 0; i < ENTRIES; i++)
        NtClose(hEvents[i]);
    NtClose(hDirectory);
}

/* Walks \BaseNamedObjects; returns the number of entries and whether Wanted is among them */
static ULONG
WalkBaseNamedObjects(HANDLE hDirectory, BOOLEAN Single, PCWSTR Wanted, PULONG pFound)
{
    static UCHAR Buffer[0x4000];
    POBJECT_DIRECTORY_INFORMATION Info;
    NTSTATUS Status;
    ULONG Context = 0, Previous, ReturnLength, Total = 0, Calls = 0;
    BOOLEAN Restart = TRUE;

    *pFound = 0;
    for (;;)
    {
        Previous = Restart ? 0 : Context;
        Status = NtQueryDirectoryObject(hDirectory, Buffer, sizeof(Buffer), Single, Restart, &Context, &ReturnLength);
        Restart = FALSE;
        if (Status == STATUS_NO_MORE_ENTRIES)
            break;
        if (Status != STATUS_SUCCESS && Status != STATUS_MORE_ENTRIES)
        {
            ok(FALSE, "Call %lu: status 0x%08lx\n", Calls, Status);
            break;
        }
        ok(Context > Previous, "Call %lu: Context %lu after %lu\n", Calls, Context, Previous);
        ok(ReturnLength <= sizeof(Buffer), "Call %lu: ReturnLength %lu\n", Calls, ReturnLength);
        for (Info = (PVOID)Buffer; Info->Name.Buffer != NULL; Info++)
        {
            if (!wcscmp(Info->Name.Buffer, Wanted))
                (*pFound)++;
            Total++;
        }
        ok(Total == Context, "Call %lu: %lu entries so far, Context %lu\n", Calls, Total, Context);
        if (++Calls > 100000 || Context <= Previous)
            break;
    }
    return Total;
}

static void
TestBaseNamedObjects(void)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\BaseNamedObjects");
    UNICODE_STRING EventName = RTL_CONSTANT_STRING(L"NtQueryDirectoryObjectApiTest");
    HANDLE hDirectory = NULL, hEvent = NULL;
    NTSTATUS Status;
    ULONG Single, Bulk, Found;

    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenDirectoryObject(&hDirectory, DIRECTORY_QUERY | DIRECTORY_CREATE_OBJECT, &ObjectAttributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        hDirectory = NULL;
    else
    {
        /* An event of the test in this very directory (kernel32 would put it in the directory of the session) */
        InitializeObjectAttributes(&ObjectAttributes, &EventName, 0, hDirectory, NULL);
        Status = NtCreateEvent(&hEvent, EVENT_ALL_ACCESS, &ObjectAttributes, NotificationEvent, FALSE);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
            hEvent = NULL;
    }
    if (NT_SUCCESS(Status))
    {
        Single = WalkBaseNamedObjects(hDirectory, TRUE, L"NtQueryDirectoryObjectApiTest", &Found);
        ok(Found == 1, "The walk entry by entry found the event of the test %lu times\n", Found);
        Bulk = WalkBaseNamedObjects(hDirectory, FALSE, L"NtQueryDirectoryObjectApiTest", &Found);
        ok(Found == 1, "The walk with a large buffer found the event of the test %lu times\n", Found);
        trace("\\BaseNamedObjects: %lu entries entry by entry, %lu with a large buffer\n", Single, Bulk);
    }

    if (hEvent != NULL)
        NtClose(hEvent);
    if (hDirectory != NULL)
        NtClose(hDirectory);
}

START_TEST(NtQueryDirectoryObject)
{
    TestOwnDirectory();
    TestBaseNamedObjects();
}
