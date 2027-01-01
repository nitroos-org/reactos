/*
 * PROJECT:     ReactOS cmlib regression tests
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     The boot loader loads large SYSTEM hives, and names the right
 *              cause when it cannot. The code under test is the loader's own:
 *              registry.c and wlregistry.c of boot/freeldr/freeldr/ntldr, with
 *              cmlib as it is built for the loader. This file gives them the
 *              loader's memory (pages that run out and are never free again,
 *              and a heap with the largest block of the loader's heap), files
 *              that are buffers, and message boxes it can look at. The hives
 *              are made here with cmlib.
 *
 *              Exit code 0 = PASS.
 */

#include <freeldr.h>

/* registry.c has the loader's CmpAllocate and CmpFree; the shared file has its own */
#define CmpAllocate GlueCmpAllocate
#define CmpFree     GlueCmpFree
#include "CmHostGlue.h"
#undef CmpAllocate
#undef CmpFree

#include <stdarg.h>
#include "winldr.h"
#include "registry.h"
#include <internal/cmboot.h>

/* ---- the memory of the loader ---- */
/* The largest block of a loader heap: 65535 units of 8 bytes, its header included (lib/mm/heap.c) */
#define HEAP_LARGEST_BLOCK (65535 * 8 - 8)

static ULONG g_FreePages;           /* what is left */
static SIZE_T g_LargestTemporary;   /* the largest block of temporary pages given */
static ULONG g_HeapRefused;         /* requests above the largest heap block */
static struct { PVOID Ptr; SIZE_T Size; } g_Pages[64];
static ULONG g_PageBlocks;

PVOID MmAllocateMemoryWithType(SIZE_T MemorySize, TYPE_OF_MEMORY MemoryType)
{
    ULONG Pages = (ULONG)((MemorySize + MM_PAGE_MASK) >> MM_PAGE_SHIFT);
    PVOID Ptr;

    if (Pages == 0 || Pages > g_FreePages || g_PageBlocks == sizeof(g_Pages) / sizeof(g_Pages[0]))
        return NULL;
    if (posix_memalign(&Ptr, MM_PAGE_SIZE, (size_t)Pages * MM_PAGE_SIZE) != 0)
        abort();
    memset(Ptr, 0xA5, (size_t)Pages * MM_PAGE_SIZE);
    g_FreePages -= Pages;
    g_Pages[g_PageBlocks].Ptr = Ptr;
    g_Pages[g_PageBlocks++].Size = (SIZE_T)Pages * MM_PAGE_SIZE;
    if (MemoryType == LoaderFirmwareTemporary && MemorySize > g_LargestTemporary)
        g_LargestTemporary = MemorySize;
    return Ptr;
}

/* As in the loader the pages stay taken. They are overwritten, so that a later use of them shows */
VOID MmFreeMemory(PVOID MemoryPointer)
{
    ULONG i;

    for (i = 0; i < g_PageBlocks; i++)
    {
        if (g_Pages[i].Ptr == MemoryPointer)
        {
            memset(MemoryPointer, 0xDD, g_Pages[i].Size);
            return;
        }
    }
    CHECK(FALSE, "pages freed that were never given");
}

static void ResetMemory(ULONG FreePages)
{
    while (g_PageBlocks)
        free(g_Pages[--g_PageBlocks].Ptr);
    g_FreePages = FreePages;
    g_LargestTemporary = 0;
    g_HeapRefused = 0;
}

PVOID FrLdrHeapAlloc(SIZE_T Size, ULONG Tag)
{
    (void)Tag;
    if (Size > HEAP_LARGEST_BLOCK)
    {
        g_HeapRefused++;
        return NULL;
    }
    return calloc(1, Size);
}

VOID FrLdrHeapFree(PVOID Ptr, ULONG Tag)
{
    (void)Tag;
    free(Ptr);
}

/* ---- the files of the loader: system32\config\SYSTEM and SYSTEM.ALT ---- */
typedef struct { PCSTR Path; PUCHAR Data; ULONG Size; ULONG Opened; } HIVE_FILE;
static HIVE_FILE g_Files[2] = { { "\\ReactOS\\system32\\config\\SYSTEM" }, { "\\ReactOS\\system32\\config\\SYSTEM.ALT" } };

ARC_STATUS ArcOpen(PCSTR Path, OPENMODE Mode, ULONG *FileId)
{
    ULONG i;

    (void)Mode;
    for (i = 0; i < 2; i++)
    {
        if (g_Files[i].Data && !strcmp(Path, g_Files[i].Path))
        {
            g_Files[i].Opened++;
            *FileId = i;
            return ESUCCESS;
        }
    }
    return ENOENT;
}

ARC_STATUS ArcClose(ULONG FileId)
{
    (void)FileId;
    return ESUCCESS;
}

ARC_STATUS ArcGetFileInformation(ULONG FileId, FILEINFORMATION *Information)
{
    Information->EndingAddress.QuadPart = g_Files[FileId].Size;
    return ESUCCESS;
}

ARC_STATUS ArcRead(ULONG FileId, PVOID Buffer, ULONG Length, ULONG *Count)
{
    *Count = min(Length, g_Files[FileId].Size);
    memcpy(Buffer, g_Files[FileId].Data, *Count);
    return ESUCCESS;
}

PCWSTR FsGetServiceName(ULONG FileId)
{
    (void)FileId;
    return NULL;
}

/* ---- the rest of the loader ---- */
PCWSTR BootFileSystem;
static char g_Message[1024];
static ULONG g_Messages;

VOID UiMessageBox(PCSTR Format, ...)
{
    va_list Args;

    va_start(Args, Format);
    vsnprintf(g_Message, sizeof(g_Message), Format, Args);
    va_end(Args);
    g_Messages++;
}

VOID NtLdrOutputLoadMsg(PCSTR FileName, PCSTR Description)
{
    (void)FileName; (void)Description;
}

/* The one control set of the hives made here */
HCELL_INDEX NTAPI CmpFindControlSet(PHHIVE Hive, HCELL_INDEX RootCell, PCUNICODE_STRING SelectKeyName, PBOOLEAN AutoSelect)
{
    (void)SelectKeyName;
    *AutoSelect = TRUE;
    return Find(Hive, RootCell, L"ControlSet001");
}

/* ---- the hives ---- */
#define VALUE_SIZE 32768

static void ValueName(WCHAR *Name, ULONG Number)
{
    int i;

    Name[0] = 'v';
    for (i = 5; i > 0; i--, Number /= 10)
        Name[i] = (WCHAR)('0' + Number % 10);
    Name[6] = 0;
}

static void FillValue(PULONG Data, ULONG Number)
{
    ULONG i, x = Number * 2654435761u + 1;

    for (i = 0; i < VALUE_SIZE / sizeof(ULONG); i++)
    {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        Data[i] = x;
    }
}

static BOOLEAN AddValue(PHHIVE Hive, HCELL_INDEX Key, ULONG Number)
{
    WCHAR Text[8];
    UNICODE_STRING Name;
    HCELL_INDEX Cell, Data;
    PCM_KEY_VALUE Value;
    PCM_KEY_NODE Node;

    ValueName(Text, Number);
    RtlInitUnicodeString(&Name, Text);
    Data = HvAllocateCell(Hive, VALUE_SIZE, Stable, HCELL_NIL);
    Cell = HvAllocateCell(Hive, FIELD_OFFSET(CM_KEY_VALUE, Name) + CmpNameSize(Hive, &Name), Stable, HCELL_NIL);
    if (Data == HCELL_NIL || Cell == HCELL_NIL)
        return FALSE;
    FillValue((PULONG)HvGetCell(Hive, Data), Number);
    Value = (PCM_KEY_VALUE)HvGetCell(Hive, Cell);
    memset(Value, 0, FIELD_OFFSET(CM_KEY_VALUE, Name));
    Value->Signature = CM_KEY_VALUE_SIGNATURE;
    Value->Type = 3; /* REG_BINARY */
    Value->NameLength = CmpCopyName(Hive, Value->Name, &Name);
    Value->Flags = VALUE_COMP_NAME;
    Value->DataLength = VALUE_SIZE;
    Value->Data = Data;
    Node = (PCM_KEY_NODE)HvGetCell(Hive, Key);
    if (!NT_SUCCESS(CmpAddValueToList(Hive, Cell, Node->ValueList.Count, Stable, &Node->ValueList)))
        return FALSE;
    Node = (PCM_KEY_NODE)HvGetCell(Hive, Key);
    Node->MaxValueNameLen = Name.Length;
    Node->MaxValueDataLen = VALUE_SIZE;
    return TRUE;
}

/* The file of a hive: ROOT\ControlSet001\Test with Values values of 32 KB */
static PUCHAR MakeHive(ULONG Values, ULONG *Size)
{
    static CMHIVE Cm;
    PHHIVE Hive = &Cm.Hive;
    HCELL_INDEX Root, Set, Test;
    PUCHAR File;
    ULONG i;

    if (!NT_SUCCESS(OpenHive(&Cm, HINIT_CREATE)))
        abort();
    Root = NewKey(Hive, L"ROOT", HCELL_NIL);
    ((PCM_KEY_NODE)HvGetCell(Hive, Root))->Flags |= KEY_HIVE_ENTRY | KEY_NO_DELETE;
    Hive->BaseBlock->RootCell = Root;
    Set = NewKey(Hive, L"ControlSet001", Root);
    CHECK(CmpAddSubKey(Hive, Root, Set), "add the control set");
    Test = NewKey(Hive, L"Test", Set);
    CHECK(CmpAddSubKey(Hive, Set, Test), "add the key");
    for (i = 0; i < Values; i++)
        CHECK(AddValue(Hive, Test, i), "add value %lu", (unsigned long)i);
    /* The whole file at once: grown block by block it would be copied for each of them */
    CHECK(FileSetSize(Hive, HFILE_TYPE_PRIMARY, (Hive->Storage[Stable].Length + 1) * HBLOCK_SIZE, g_FileSize), "file");
    CHECK(HvWriteHive(Hive), "write the hive");
    CHECK(g_FileSize == HBLOCK_SIZE + ((PHBASE_BLOCK)g_File)->Length, "file of %lu bytes", (unsigned long)g_FileSize);
    HvFree(Hive);
    File = malloc(g_FileSize);
    memcpy(File, g_File, g_FileSize);
    *Size = g_FileSize;
    return File;
}

/* A copy whose last bin starts with a cell larger than the bin; the base block is right */
static PUCHAR DamagedCopy(PUCHAR File, ULONG Size)
{
    PUCHAR Copy = malloc(Size);
    ULONG Offset = HBLOCK_SIZE, Last = Offset;
    LONG Bad = -0x7FFFFFF8;

    memcpy(Copy, File, Size);
    for (; Offset < Size; Offset += ((PHBIN)(Copy + Offset))->Size)
        Last = Offset;
    memcpy(Copy + Last + sizeof(HBIN), &Bad, sizeof(Bad));
    return Copy;
}

/* A copy whose last write did not complete */
static PUCHAR DirtyCopy(PUCHAR File, ULONG Size)
{
    PUCHAR Copy = malloc(Size);

    memcpy(Copy, File, Size);
    ((PHBASE_BLOCK)Copy)->Sequence1++;
    ((PHBASE_BLOCK)Copy)->CheckSum = HvpHiveHeaderChecksum((PHBASE_BLOCK)Copy);
    return Copy;
}

/* ---- one start ---- */
static LOADER_PARAMETER_BLOCK g_LoaderBlock;

static BOOLEAN Start(PUCHAR Primary, PUCHAR Alternate, ULONG Size, ULONG FreePages)
{
    BOOLEAN Success;

    ResetMemory(FreePages);
    g_Files[0].Data = Primary;
    g_Files[1].Data = Alternate;
    g_Files[0].Size = g_Files[1].Size = Size;
    g_Files[0].Opened = g_Files[1].Opened = 0;
    g_Messages = 0;
    g_Message[0] = 0;
    memset(&g_LoaderBlock, 0, sizeof(g_LoaderBlock));
    Success = WinLdrInitSystemHive(&g_LoaderBlock, "\\ReactOS\\", FALSE);
    CHECK(g_HeapRefused == 0, "a block too large for the loader's heap was asked from it");
    CHECK(g_Messages == (Success ? 0 : 1), "%lu messages, result %d", (unsigned long)g_Messages, Success);
    return Success;
}

/* Every value through the loader's own registry functions */
static void CheckValues(ULONG Values)
{
    static ULONG Want[VALUE_SIZE / sizeof(ULONG)], Got[VALUE_SIZE / sizeof(ULONG)];
    WCHAR Name[8];
    ULONG i, Type, Size;
    HKEY Key;

    if (RegOpenKey(NULL, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Test", &Key) != ERROR_SUCCESS)
    {
        CHECK(FALSE, "the key is not there");
        return;
    }
    for (i = 0; i < Values; i++)
    {
        ValueName(Name, i);
        FillValue(Want, i);
        Size = sizeof(Got);
        CHECK(RegQueryValue(Key, Name, &Type, (PUCHAR)Got, &Size) == ERROR_SUCCESS && Size == VALUE_SIZE &&
              !memcmp(Want, Got, VALUE_SIZE), "value %lu", (unsigned long)i);
    }
}

#define SAYS(Text)          (strstr(g_Message, Text) != NULL)
#define SHORT_ONLY          "Not enough memory to load the SYSTEM hive!"
#define NOT_DAMAGED         "does not mean that the hive is damaged"
#define PRIMARY_BAD         "The SYSTEM hive is missing, damaged or incomplete"
#define ALTERNATE_NO_ROOM   "not enough memory to load SYSTEM.ALT"

static void CheckMemoryOnly(void)
{
    CHECK(SAYS(SHORT_ONLY) && SAYS(NOT_DAMAGED) && !SAYS(PRIMARY_BAD), "says: %s", g_Message);
    CHECK(g_Files[1].Opened == 0, "the alternate hive was tried");
}

static void CheckBadAndMemory(void)
{
    CHECK(SAYS(PRIMARY_BAD) && SAYS(ALTERNATE_NO_ROOM) && !SAYS(NOT_DAMAGED), "says: %s", g_Message);
}

/* Values * 32 KB of data; the cell map of the hive must be (or not be) above the largest heap block */
static void TestHive(ULONG Values, BOOLEAN AboveHeap)
{
    ULONG Size, HivePages, MapPages, WalkPages;
    PUCHAR Good = MakeHive(Values, &Size), Bad = DamagedCopy(Good, Size), Dirty = DirtyCopy(Good, Size);

    HivePages = Size / MM_PAGE_SIZE;
    printf("-- a hive of %lu bytes\n", (unsigned long)Size);

    if (!Start(Good, NULL, Size, 0x40000))
    {
        CHECK(FALSE, "does not load: %s", g_Message);
        goto Quit;
    }
    CHECK((g_LargestTemporary > HEAP_LARGEST_BLOCK) == AboveHeap, "cell map of %lu bytes", (unsigned long)g_LargestTemporary);
    CHECK(((PHBASE_BLOCK)g_LoaderBlock.RegistryBase)->BootRecover == HBOOT_NO_BOOT_RECOVER, "no recovery");
    CheckValues(Values);
    MapPages = (ULONG)((g_LargestTemporary + MM_PAGE_MASK) >> MM_PAGE_SHIFT);
    WalkPages = 0x40000 - g_FreePages - HivePages - MapPages;

    printf("   the least memory that is enough, and a page less\n");
    CHECK(Start(Good, Good, Size, HivePages + MapPages + WalkPages), "loads");
    CHECK(!Start(Good, Good, Size, HivePages + MapPages + WalkPages - 1), "no memory for the walk");
    CheckMemoryOnly();

    printf("   no memory for the cell map, and none for the hive\n");
    CHECK(!Start(Good, Good, Size, HivePages), "no memory for the cell map");
    CheckMemoryOnly();
    CHECK(!Start(Good, Good, Size, HivePages - 1), "no memory for the hive");
    CheckMemoryOnly();

    printf("   damaged, memory for both hives: the alternate one starts\n");
    if (Start(Bad, Good, Size, 2 * (HivePages + MapPages) + WalkPages))
    {
        CHECK(((PHBASE_BLOCK)g_LoaderBlock.RegistryBase)->BootRecover == HBOOT_BOOT_RECOVERED_BY_ALTERNATE_HIVE, "the alternate one");
        CheckValues(Values);
    }
    else
    {
        CHECK(FALSE, "does not load: %s", g_Message);
    }

    printf("   damaged, memory for one hive, or for two without the second check\n");
    CHECK(!Start(Bad, Good, Size, HivePages + MapPages + WalkPages), "no memory for the alternate hive");
    CheckBadAndMemory();
    CHECK(!Start(Bad, Good, Size, 2 * HivePages + MapPages), "no memory for the second cell map");
    CheckBadAndMemory();

    printf("   missing or not completely written, memory for one hive or less\n");
    CHECK(!Start(NULL, Good, Size, HivePages - 1), "no memory for the alternate hive");
    CheckBadAndMemory();
    CHECK(!Start(Dirty, Good, Size, HivePages + MapPages), "no memory for the alternate hive");
    CheckBadAndMemory();

    printf("   both damaged: nothing about memory\n");
    CHECK(!Start(Bad, Bad, Size, 0x40000), "refused");
    CHECK(SAYS("SYSTEM.ALT is corrupt") && !SAYS("memory"), "says: %s", g_Message);

Quit:
    ResetMemory(0);
    free(Good);
    free(Bad);
    free(Dirty);
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    TestHive(40, FALSE);        /* 1.3 MB */
    TestHive(430, TRUE);        /* above 15 MB */
    TestHive(2100, TRUE);       /* above 73 MB */
    printf("%lu failures\nRESULT: %s\n", (unsigned long)g_Errors, g_Errors ? "FAIL" : "PASS");
    return g_Errors ? 1 : 0;
}
