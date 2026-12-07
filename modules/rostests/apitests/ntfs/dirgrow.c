/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTFS: a directory index that grows in many extents past a full base MFT record
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * Long names fill an index block with a few entries, so the directory's $INDEX_ALLOCATION grows by a block every few
 * names.  Between two names a one-cluster file is written and flushed elsewhere on the volume, so that the next block
 * of the index does not continue the previous run: every growth adds a run to the mapping pairs, until they no longer
 * fit in the directory's base MFT record (which also holds a resident security descriptor).  From there on every growth
 * has to move attributes out of the base record (an attribute list), then continue the allocation in extension records.
 * Then a file gets many hard links with long names in the same directory, so that its own record needs an attribute
 * list as well.  Every name must be created, listed exactly once and opened again, and every name must be deleted.
 */
#define GROW_NAMES 2000
#define GROW_LINKS 120
#define GROW_NAME_LEN 180
#define GROW_FRAG_SIZE 4096
#define GROW_SHARE (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

static VOID GrowName(PWSTR Out, WCHAR Kind, ULONG Index)
{
    ULONG i, Key = (ULONG)((Index * 2654435761u) % 1000003u);

    /* "<kind><key>_<index>_" then letters: the key spreads consecutive names over the whole index. */
    _snwprintf(Out, 16, L"%c%07lu_%05lu_", Kind, Key, Index);
    for (i = (ULONG)wcslen(Out); i < GROW_NAME_LEN; i++)
        Out[i] = L'a' + (WCHAR)((Index + i) % 26);
    Out[GROW_NAME_LEN] = 0;
}

static NTSTATUS GrowOpen(HANDLE Dir, PCWSTR Name, ACCESS_MASK Access, ULONG Disposition, ULONG Options, PHANDLE Out)
{
    UNICODE_STRING U;
    OBJECT_ATTRIBUTES Oa;
    IO_STATUS_BLOCK Iosb;
    HANDLE H = NULL;
    NTSTATUS Status;

    RtlInitUnicodeString(&U, Name);
    InitializeObjectAttributes(&Oa, &U, OBJ_CASE_INSENSITIVE, Dir, NULL);
    Status = NtCreateFile(&H, Access | SYNCHRONIZE, &Oa, &Iosb, NULL, FILE_ATTRIBUTE_NORMAL, GROW_SHARE, Disposition,
                          Options | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (NT_SUCCESS(Status))
    {
        if (Out)
            *Out = H;
        else
            NtClose(H);
    }
    return Status;
}

/* A file of one cluster, written and flushed now, so that its cluster is taken before the index grows again. */
static NTSTATUS GrowFragment(HANDLE Dir, ULONG Index, PUCHAR Buffer)
{
    WCHAR Name[16];
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Offset;
    HANDLE H;
    NTSTATUS Status;

    _snwprintf(Name, RTL_NUMBER_OF(Name), L"f%05lu", Index);
    Status = GrowOpen(Dir, Name, GENERIC_WRITE, FILE_CREATE, FILE_NON_DIRECTORY_FILE, &H);
    if (!NT_SUCCESS(Status))
        return Status;
    memset(Buffer, (int)(Index & 0xff), GROW_FRAG_SIZE);
    Offset.QuadPart = 0;
    Status = NtWriteFile(H, NULL, NULL, NULL, &Iosb, Buffer, GROW_FRAG_SIZE, &Offset, NULL);
    if (NT_SUCCESS(Status))
        Status = NtFlushBuffersFile(H, &Iosb);
    NtClose(H);
    return Status;
}

static NTSTATUS GrowDelete(HANDLE Dir, PCWSTR Name)
{
    return GrowOpen(Dir, Name, DELETE, FILE_OPEN, FILE_DELETE_ON_CLOSE | FILE_OPEN_REPARSE_POINT, NULL);
}

/* Lists the directory once: every name must be one of ours, created, and listed once. */
static VOID GrowList(HANDLE Dir, ULONG Names, ULONG Links, PCSTR When)
{
    PUCHAR Buffer, Seen;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    BOOLEAN First = TRUE;
    ULONG i, Listed = 0, Twice = 0, Foreign = 0, Missing = 0;

    Buffer = HeapAlloc(GetProcessHeap(), 0, 65536);
    Seen = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, GROW_NAMES + GROW_LINKS);
    if (!Buffer || !Seen)
    {
        skip("Out of memory\n");
        goto out;
    }
    for (;;)
    {
        PFILE_DIRECTORY_INFORMATION E = (PFILE_DIRECTORY_INFORMATION)Buffer;
        Status = NtQueryDirectoryFile(Dir, NULL, NULL, NULL, &Iosb, Buffer, 65536, FileDirectoryInformation, FALSE, NULL, First);
        First = FALSE;
        if (Status == STATUS_NO_MORE_FILES)
            break;
        ok(NT_SUCCESS(Status), "%s: listing the directory: 0x%08lx\n", When, Status);
        if (!NT_SUCCESS(Status))
            break;
        for (;;)
        {
            ULONG n = E->FileNameLength / sizeof(WCHAR), Index = 0, Slot = MAXULONG;
            WCHAR Expected[GROW_NAME_LEN + 1];

            if (!(n == 1 && E->FileName[0] == L'.') && !(n == 2 && E->FileName[0] == L'.' && E->FileName[1] == L'.'))
            {
                Listed++;
                if (n == GROW_NAME_LEN && (E->FileName[0] == L'n' || E->FileName[0] == L'l'))
                {
                    for (i = 9; i < 14; i++)
                        Index = Index * 10 + (E->FileName[i] - L'0');
                    GrowName(Expected, E->FileName[0], Index);
                    if (!memcmp(Expected, E->FileName, GROW_NAME_LEN * sizeof(WCHAR)))
                    {
                        if (E->FileName[0] == L'n' && Index < Names)
                            Slot = Index;
                        else if (E->FileName[0] == L'l' && Index < Links)
                            Slot = GROW_NAMES + Index;
                    }
                }
                if (Slot == MAXULONG)
                    Foreign++;
                else if (Seen[Slot]++)
                    Twice++;
            }
            if (!E->NextEntryOffset)
                break;
            E = (PFILE_DIRECTORY_INFORMATION)((PUCHAR)E + E->NextEntryOffset);
        }
    }
    for (i = 0; i < Names; i++)
        Missing += !Seen[i];
    for (i = 0; i < Links; i++)
        Missing += !Seen[GROW_NAMES + i];
    ok(Listed == Names + Links, "%s: %lu names listed, expected %lu\n", When, Listed, Names + Links);
    ok(!Missing, "%s: %lu names not listed\n", When, Missing);
    ok(!Twice, "%s: %lu names listed twice\n", When, Twice);
    ok(!Foreign, "%s: %lu names that were not created\n", When, Foreign);
out:
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
    if (Seen)
        HeapFree(GetProcessHeap(), 0, Seen);
}

START_TEST(NtfsDirGrowFullRecord)
{
    WCHAR GrowPath[MAX_PATH], FragPath[MAX_PATH], Name[GROW_NAME_LEN + 1];
    NT_ACE Aces[2];
    HANDLE Grow = NULL, Frag = NULL, Target = NULL;
    PUCHAR Buffer = NULL;
    PFILE_LINK_INFORMATION Link = NULL;
    IO_STATUS_BLOCK Iosb;
    FILE_INTERNAL_INFORMATION Id, LinkId;
    FILE_STANDARD_INFORMATION Std;
    NTSTATUS Status;
    ULONG i, Names = 0, Links = 0, Bad;

    if (!NtInit("NtfsDirGrowFullRecord"))
        return;
    Buffer = HeapAlloc(GetProcessHeap(), 0, GROW_FRAG_SIZE);
    Link = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(FILE_LINK_INFORMATION) + GROW_NAME_LEN * sizeof(WCHAR));
    if (!Buffer || !Link)
    {
        skip("Out of memory\n");
        goto cleanup;
    }
    /* An explicit descriptor: it stays resident in the directory's base record and takes its room. */
    Aces[0].Sid = SidAdmins; Aces[0].Mask = FILE_ALL_ACCESS; Aces[0].Flags = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE; Aces[0].Deny = FALSE;
    Aces[1].Sid = SidSystem; Aces[1].Mask = FILE_ALL_ACCESS; Aces[1].Flags = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE; Aces[1].Deny = FALSE;
    NtPath(GrowPath, L"grow");
    NtPath(FragPath, L"frag");
    Status = NtMakeDir(GrowPath, Aces, 2, TRUE);
    ok(Status == STATUS_SUCCESS, "Creating %ls: 0x%08lx\n", GrowPath, Status);
    Status = NtMakeDir(FragPath, Aces, 2, TRUE);
    ok(Status == STATUS_SUCCESS, "Creating %ls: 0x%08lx\n", FragPath, Status);
    Status = NtOpen(GrowPath, FILE_LIST_DIRECTORY | FILE_ADD_FILE | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, GROW_SHARE,
                    FILE_OPEN, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, &Grow);
    ok(Status == STATUS_SUCCESS, "Opening %ls: 0x%08lx\n", GrowPath, Status);
    if (!NT_SUCCESS(Status))
        goto cleanup;
    Status = NtOpen(FragPath, FILE_LIST_DIRECTORY | FILE_ADD_FILE | FILE_TRAVERSE | SYNCHRONIZE, GROW_SHARE,
                    FILE_OPEN, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, &Frag);
    ok(Status == STATUS_SUCCESS, "Opening %ls: 0x%08lx\n", FragPath, Status);
    if (!NT_SUCCESS(Status))
        goto cleanup;

    /* The names, each followed by a fragment elsewhere on the volume. */
    for (i = 0; i < GROW_NAMES; i++)
    {
        GrowName(Name, L'n', i);
        Status = GrowOpen(Grow, Name, GENERIC_READ, FILE_CREATE, FILE_NON_DIRECTORY_FILE, NULL);
        if (!NT_SUCCESS(Status))
        {
            ok(0, "Creating name %lu of %u in the growing directory failed: 0x%08lx\n", i, GROW_NAMES, Status);
            break;
        }
        Names++;
        Status = GrowFragment(Frag, i, Buffer);
        if (!NT_SUCCESS(Status))
        {
            ok(0, "Writing fragment %lu failed: 0x%08lx\n", i, Status);
            break;
        }
    }
    ok(Names == GROW_NAMES, "%lu of %u names created\n", Names, GROW_NAMES);

    /* A file whose hard links (long names, in the same directory) need an attribute list of its own. */
    Status = GrowOpen(Frag, L"target", GENERIC_READ | GENERIC_WRITE, FILE_CREATE, FILE_NON_DIRECTORY_FILE, &Target);
    ok(Status == STATUS_SUCCESS, "Creating the link target: 0x%08lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        Status = NtQueryInformationFile(Target, &Iosb, &Id, sizeof(Id), FileInternalInformation);
        ok(Status == STATUS_SUCCESS, "Querying the target's id: 0x%08lx\n", Status);
        for (i = 0; i < GROW_LINKS; i++)
        {
            GrowName(Name, L'l', i);
            Link->ReplaceIfExists = FALSE;
            Link->RootDirectory = Grow;
            Link->FileNameLength = GROW_NAME_LEN * sizeof(WCHAR);
            memcpy(Link->FileName, Name, GROW_NAME_LEN * sizeof(WCHAR));
            Status = NtSetInformationFile(Target, &Iosb, Link, sizeof(FILE_LINK_INFORMATION) + GROW_NAME_LEN * sizeof(WCHAR),
                                          FileLinkInformation);
            if (!NT_SUCCESS(Status))
            {
                ok(0, "Hard link %lu of %u failed: 0x%08lx\n", i, GROW_LINKS, Status);
                break;
            }
            Links++;
            Status = GrowFragment(Frag, GROW_NAMES + i, Buffer);
            ok(NT_SUCCESS(Status), "Writing fragment %lu failed: 0x%08lx\n", GROW_NAMES + i, Status);
        }
        ok(Links == GROW_LINKS, "%lu of %u hard links created\n", Links, GROW_LINKS);
        Status = NtQueryInformationFile(Target, &Iosb, &Std, sizeof(Std), FileStandardInformation);
        ok(Status == STATUS_SUCCESS, "Querying the target: 0x%08lx\n", Status);
        if (NT_SUCCESS(Status))
            ok(Std.NumberOfLinks == Links + 1, "The target has %lu links, expected %lu\n", Std.NumberOfLinks, Links + 1);
        NtClose(Target);
        Target = NULL;
    }
    Status = NtQueryInformationFile(Grow, &Iosb, &Std, sizeof(Std), FileStandardInformation);
    if (NT_SUCCESS(Status))
        trace("The directory's index: %I64u bytes allocated\n", Std.AllocationSize.QuadPart);

    GrowList(Grow, Names, Links, "after the creates");

    /* Every name opens again, and every link is the target. */
    for (i = 0, Bad = 0; i < Names; i++)
    {
        GrowName(Name, L'n', i);
        Status = GrowOpen(Grow, Name, FILE_READ_ATTRIBUTES, FILE_OPEN, FILE_NON_DIRECTORY_FILE, NULL);
        if (!NT_SUCCESS(Status) && Bad++ < 5)
            ok(0, "Opening name %lu again: 0x%08lx\n", i, Status);
    }
    ok(!Bad, "%lu names do not open again\n", Bad);
    for (i = 0, Bad = 0; i < Links; i++)
    {
        HANDLE H;
        GrowName(Name, L'l', i);
        Status = GrowOpen(Grow, Name, FILE_READ_ATTRIBUTES, FILE_OPEN, FILE_NON_DIRECTORY_FILE, &H);
        if (NT_SUCCESS(Status))
        {
            Status = NtQueryInformationFile(H, &Iosb, &LinkId, sizeof(LinkId), FileInternalInformation);
            if (NT_SUCCESS(Status) && LinkId.IndexNumber.QuadPart != Id.IndexNumber.QuadPart)
                Status = STATUS_OBJECT_NAME_COLLISION;
            NtClose(H);
        }
        if (!NT_SUCCESS(Status) && Bad++ < 5)
            ok(0, "Link %lu is not the target: 0x%08lx\n", i, Status);
    }
    ok(!Bad, "%lu links do not open as the target\n", Bad);

    /* NTFS_APITEST_KEEP leaves the directories on the volume, to be examined offline. */
    if (GetEnvironmentVariableW(L"NTFS_APITEST_KEEP", NULL, 0))
    {
        trace("Kept %ls and %ls\n", GrowPath, FragPath);
        NtClose(Grow);
        NtClose(Frag);
        HeapFree(GetProcessHeap(), 0, Buffer);
        HeapFree(GetProcessHeap(), 0, Link);
        return;
    }

    /* Every name, link and fragment is deleted again: the index shrinks through the same extents. */
    for (i = 0, Bad = 0; i < Links; i++)
    {
        GrowName(Name, L'l', i);
        Status = GrowDelete(Grow, Name);
        if (!NT_SUCCESS(Status) && Bad++ < 5)
            ok(0, "Deleting link %lu: 0x%08lx\n", i, Status);
    }
    for (i = 0; i < Names; i++)
    {
        GrowName(Name, L'n', i);
        Status = GrowDelete(Grow, Name);
        if (!NT_SUCCESS(Status) && Bad++ < 5)
            ok(0, "Deleting name %lu: 0x%08lx\n", i, Status);
    }
    ok(!Bad, "%lu names could not be deleted\n", Bad);
    GrowList(Grow, 0, 0, "after the deletes");
    for (i = 0; i < GROW_NAMES + GROW_LINKS; i++)
    {
        _snwprintf(Name, 16, L"f%05lu", i);
        GrowDelete(Frag, Name);
    }
    GrowDelete(Frag, L"target");

cleanup:
    if (Grow)
        NtClose(Grow);
    if (Frag)
        NtClose(Frag);
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
    if (Link)
        HeapFree(GetProcessHeap(), 0, Link);
    NtCleanup();
}
