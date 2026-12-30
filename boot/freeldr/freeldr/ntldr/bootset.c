/*
 * PROJECT:     NitroOS boot loader
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Boot sets: a complete second copy of the files the system is booted from, chosen by one small file
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * system32\nitro\bootset names the set to boot, "new" or "prev".  When it is not there, nothing in this file has an effect.
 * The files of a set are in system32\nitro\boot\<set>\, each at the place it has below the system directory, and are listed
 * in bootset.lst there.  A set is used as a whole or not at all: every listed file must be there with the listed size, else
 * the system is started from its own files.  A file that is not listed is never taken from the set.
 *
 * No path is taken from the switch file.  The loader cannot see who wrote these files: their directory is writable for
 * administrators and the system only, who can replace the kernel itself as well.
 */

/* INCLUDES *******************************************************************/

#include <freeldr.h>
#include "ntldropts.h"
#include "bootset.h"

#include <debug.h>
DBG_DEFAULT_CHANNEL(WINDOWS);

/* GLOBALS ********************************************************************/

#define BOOT_SET_DIRECTORY  "system32\\nitro\\"
#define BOOT_SET_LIST_MAX   (16 * 1024)
#define BOOT_SET_MAX_FILES  128
#define TAG_BOOT_SET        'teSB'
#define BOOT_SET_ASK_SECONDS    10

/* The switch file. Optional and Reserved are for later writers: this loader ignores them */
typedef struct _BOOT_SET_SWITCH
{
    CHAR Magic[8];          /* "NITROSET" */
    ULONG Version;          /* 1 */
    ULONG Required;         /* A bit this loader does not know (it knows none): the file is refused */
    ULONG Optional;
    CHAR Set[16];           /* "new" or "prev", filled with zeroes */
    UCHAR Reserved[472];
    ULONG Crc32;            /* Of everything before it */
} BOOT_SET_SWITCH, *PBOOT_SET_SWITCH;
C_ASSERT(sizeof(BOOT_SET_SWITCH) == 512);

/* The files without which a set is not one */
static const PCSTR BootSetNeeded[] =
{
    "system32\\ntoskrnl.exe", "system32\\hal.dll", "system32\\ntdll.dll", "system32\\smss.exe"
};

static PSTR BootSetList;                                /* The text of bootset.lst, each name ends with a NUL */
static PCSTR BootSetNames[BOOT_SET_MAX_FILES];
static ULONG BootSetCount;
static CHAR BootSetRoot[MAX_PATH];                      /* The directory of the set, with a separator at the end */
static CHAR BootSetSystemRoot[MAX_PATH];                /* The system directory, the same */

/* FUNCTIONS ******************************************************************/

/* CRC-32 (IEEE 802.3), as RtlComputeCrc32 */
static ULONG
BootSetCrc32(
    _In_reads_bytes_(Length) const UCHAR* Data,
    _In_ ULONG Length)
{
    ULONG Crc = ~0UL, Bit;

    while (Length--)
    {
        Crc ^= *Data++;
        for (Bit = 0; Bit < 8; Bit++)
            Crc = (Crc >> 1) ^ (0xEDB88320UL & (0UL - (Crc & 1)));
    }
    return ~Crc;
}

/* Opens a file and gives its size. A file of 4 GB or more is not one of ours */
static BOOLEAN
BootSetOpen(
    _In_ PCSTR Path,
    _Out_ PULONG FileId,
    _Out_ PULONG Size)
{
    FILEINFORMATION Info;

    if (ArcOpen((PSTR)Path, OpenReadOnly, FileId) != ESUCCESS)
        return FALSE;
    if (ArcGetFileInformation(*FileId, &Info) != ESUCCESS || Info.EndingAddress.HighPart != 0)
    {
        ArcClose(*FileId);
        return FALSE;
    }
    *Size = Info.EndingAddress.LowPart;
    return TRUE;
}

/* A name of the list: below system32 or syswow64, no way out of the set */
static BOOLEAN
BootSetIsValidName(
    _In_ PCSTR Name)
{
    PCSTR p;

    if (_strnicmp(Name, "system32\\", 9) != 0 && _strnicmp(Name, "syswow64\\", 9) != 0)
        return FALSE;
    for (p = Name; *p; ++p)
    {
        if (*p <= ' ' || *p > '~' || *p == '/' || *p == ':')
            return FALSE;
        if (*p == '\\' && (p[1] == '\\' || p[1] == '.' || !p[1]))
            return FALSE;
    }
    return TRUE;
}

static BOOLEAN
BootSetIsListed(
    _In_ PCSTR Name)
{
    ULONG i;

    for (i = 0; i < BootSetCount; ++i)
    {
        if (_stricmp(BootSetNames[i], Name) == 0)
            return TRUE;
    }
    return FALSE;
}

/* Takes the next line out of *Text and ends it with a NUL. NULL: there is no complete line any more */
static PSTR
BootSetNextLine(
    _Inout_ PSTR* Text)
{
    PSTR Line = *Text, End;

    End = strchr(Line, '\n');
    if (!End)
        return NULL;
    *Text = End + 1;
    if (End > Line && End[-1] == '\r')
        --End;
    *End = ANSI_NULL;
    return Line;
}

/* Reads bootset.lst and checks that every file it names is there with its size */
static BOOLEAN
BootSetReadList(VOID)
{
    CHAR Path[MAX_PATH];
    ULONG FileId, Size, Count, i;
    PSTR Text, Line;

    if (!NT_SUCCESS(RtlStringCbPrintfA(Path, sizeof(Path), "%sbootset.lst", BootSetRoot)) ||
        !BootSetOpen(Path, &FileId, &Size))
    {
        return FALSE;
    }
    if (Size == 0 || Size > BOOT_SET_LIST_MAX ||
        !(BootSetList = FrLdrTempAlloc(Size + 1, TAG_BOOT_SET)))
    {
        ArcClose(FileId);
        return FALSE;
    }
    i = ArcRead(FileId, BootSetList, Size, &Count);
    ArcClose(FileId);
    if (i != ESUCCESS || Count != Size)
        return FALSE;
    BootSetList[Size] = ANSI_NULL;

    Text = BootSetList;
    Line = BootSetNextLine(&Text);
    if (!Line || strcmp(Line, "NITROSET 1") != 0)
        return FALSE;

    while ((Line = BootSetNextLine(&Text)) && strcmp(Line, "END") != 0)
    {
        ULONG Listed = 0;
        PSTR p;

        /* "<size> <name>" */
        for (p = Line; *p >= '0' && *p <= '9' && p - Line < 9; ++p)
            Listed = Listed * 10 + (*p - '0');
        if (p == Line || *p++ != ' ' || !BootSetIsValidName(p) || BootSetCount == BOOT_SET_MAX_FILES)
            return FALSE;
        if (!NT_SUCCESS(RtlStringCbPrintfA(Path, sizeof(Path), "%s%s", BootSetRoot, p)) ||
            !BootSetOpen(Path, &FileId, &Size))
        {
            ERR("Boot set: '%s' is missing\n", p);
            return FALSE;
        }
        ArcClose(FileId);
        if (Size != Listed)
        {
            ERR("Boot set: '%s' has %lu bytes, not %lu\n", p, Size, Listed);
            return FALSE;
        }
        BootSetNames[BootSetCount++] = p;
    }
    if (!Line)
        return FALSE;       /* No "END": the list was cut short */

    for (i = 0; i < RTL_NUMBER_OF(BootSetNeeded); ++i)
    {
        if (!BootSetIsListed(BootSetNeeded[i]))
            return FALSE;
    }
    return TRUE;
}

/* The place in the set of a listed file, else the path as it is */
static PCSTR
NTAPI
BootSetImagePath(
    _In_ PCSTR FilePath)
{
    static CHAR Path[MAX_PATH];
    SIZE_T RootLength = strlen(BootSetSystemRoot);
    PCSTR Name;

    if (_strnicmp(FilePath, BootSetSystemRoot, RootLength) != 0)
        return FilePath;
    Name = FilePath + RootLength;
    while (*Name == '\\')
        ++Name;
    if (!BootSetIsListed(Name) ||
        !NT_SUCCESS(RtlStringCbPrintfA(Path, sizeof(Path), "%s%s", BootSetRoot, Name)))
    {
        return FilePath;
    }
    return Path;
}

static VOID
BootSetFreeList(VOID)
{
    BootSetCount = 0;
    if (BootSetList)
        FrLdrTempFree(BootSetList, TAG_BOOT_SET);
    BootSetList = NULL;
}

/* Makes the set the one that images are loaded from, when it is complete */
static BOOLEAN
BootSetUse(
    _In_ PCSTR BootPath,
    _In_ PCSTR Set)
{
    BootSetFreeList();
    if (NT_SUCCESS(RtlStringCbCopyA(BootSetSystemRoot, sizeof(BootSetSystemRoot), BootPath)) &&
        NT_SUCCESS(RtlStringCbPrintfA(BootSetRoot, sizeof(BootSetRoot),
                                      "%s" BOOT_SET_DIRECTORY "boot\\%s\\", BootPath, Set)) &&
        BootSetReadList())
    {
        PeLdrImagePathCallback = BootSetImagePath;
        return TRUE;
    }

    BootSetFreeList();
    return FALSE;
}

/*
 * Reads the switch file. FALSE: there is none. Otherwise *Set is one of the two names this loader knows, or NULL when the
 * file is not one this loader can act on.
 */
static BOOLEAN
BootSetReadSwitch(
    _In_ PCSTR BootPath,
    _Out_ PCSTR* Set)
{
    static const PCSTR Known[] = { "new", "prev" };
    CHAR Path[MAX_PATH], Name[RTL_FIELD_SIZE(BOOT_SET_SWITCH, Set)];
    BOOT_SET_SWITCH Switch;
    ULONG FileId, Size, Count, i;
    ARC_STATUS Status;

    *Set = NULL;
    if (!NT_SUCCESS(RtlStringCbPrintfA(Path, sizeof(Path), "%s" BOOT_SET_DIRECTORY "bootset", BootPath)) ||
        !BootSetOpen(Path, &FileId, &Size))
    {
        return FALSE;
    }
    if (Size != sizeof(Switch))
    {
        ArcClose(FileId);
        return TRUE;
    }
    Status = ArcRead(FileId, &Switch, sizeof(Switch), &Count);
    ArcClose(FileId);
    if (Status != ESUCCESS || Count != sizeof(Switch) ||
        !RtlEqualMemory(Switch.Magic, "NITROSET", sizeof(Switch.Magic)) ||
        Switch.Version != 1 || Switch.Required != 0 ||
        Switch.Crc32 != BootSetCrc32((const UCHAR*)&Switch, FIELD_OFFSET(BOOT_SET_SWITCH, Crc32)))
    {
        return TRUE;
    }

    for (i = 0; i < RTL_NUMBER_OF(Known); ++i)
    {
        RtlZeroMemory(Name, sizeof(Name));
        RtlCopyMemory(Name, Known[i], strlen(Known[i]));
        if (RtlEqualMemory(Switch.Set, Name, sizeof(Name)))
            *Set = Known[i];
    }
    return TRUE;
}

/*
 * The switch file names the new set for as long as no start from it has got far enough to put its files in place and to
 * delete the switch file. So every start that finds it may be the one after a start that failed, and the user is asked, with
 * a time limit: a machine whose list of systems is hidden has no other moment to press a key. The limit stays whatever key is
 * pressed, so a stuck key does not stop a machine that nobody watches. TRUE: not the new set.
 */
static BOOLEAN
BootSetAskPrevious(
    _In_ PCSTR BootOptions)
{
    PCSTR Items[] =
    {
        "Start the updated system",
        "Previous Version (if the updated system does not start)"
    };
    ULONG Selected = 0;

    UiDrawBackdrop(UiGetScreenHeight());
    UiMenuKeepTimeOut = TRUE;
    UiDisplayMenu("System files were updated. Please select what to start:", NULL, Items, RTL_NUMBER_OF(Items),
                  0, BOOT_SET_ASK_SECONDS, &Selected, FALSE, NULL, NULL);
    UiMenuKeepTimeOut = FALSE;

    UiDrawBackdrop(UiGetScreenHeight());
    UiDrawStatusText("Loading...");
    if (!NtLdrGetOption(BootOptions, "SOS"))
        UiDrawProgressBarCenter("Loading NT...");
    return Selected == 1;
}

VOID
WinLdrForgetBootSet(
    _Inout_updates_z_(BootOptionsSize) PSTR BootOptions,
    _In_ ULONG BootOptionsSize)
{
    PCSTR OptionsToRemove[] = {"BOOTSET=", NULL};

    PeLdrImagePathCallback = NULL;
    if (NtLdrGetOption(BootOptions, "BOOTSET="))
        NtLdrUpdateOptions(BootOptions, BootOptionsSize, TRUE, NULL, OptionsToRemove);
}

VOID
WinLdrSelectBootSet(
    _In_ PCSTR BootPath,
    _Inout_updates_z_(BootOptionsSize) PSTR BootOptions,
    _In_ ULONG BootOptionsSize)
{
    PCSTR Set;
    BOOLEAN Present, Usable, Previous;

    /* Only this function gives the option: the kernel relies on it */
    WinLdrForgetBootSet(BootOptions, BootOptionsSize);

    /* Another kernel or HAL than the one of the set would run with the drivers of the set */
    Usable = !NtLdrGetOption(BootOptions, "KERNEL=") && !NtLdrGetOption(BootOptions, "HAL=") &&
             !NtLdrGetOption(BootOptions, "PAE");

    Present = BootSetReadSwitch(BootPath, &Set);
    if (Set && !(Usable && BootSetUse(BootPath, Set)))
        Set = NULL;

    /* The choice of the user, in the F8 menu or here, comes before the switch file */
    Previous = (BootFlags & BOOT_PREVIOUS_VERSION) != 0;
    if (Previous || (Set && *Set == 'n' && BootSetAskPrevious(BootOptions)))
    {
        PeLdrImagePathCallback = NULL;
        Set = NULL;
        if (Usable && BootSetUse(BootPath, "prev"))
        {
            Present = TRUE;
            Set = "prev";
        }
        else if (Previous)
        {
            UiMessageBox("There is no complete previous version on this computer.\n"
                         "The installed version will be started.");
        }
    }
    if (!Present)
        return;
    if (Set)
    {
        Set = (*Set == 'n') ? "BOOTSET=NEW" : "BOOTSET=PREV";
    }
    else
    {
        ERR("Boot set: no set is used, starting the system from its own files\n");
        Set = "BOOTSET=NONE";
    }

    NtLdrAddOptions(BootOptions, BootOptionsSize, TRUE, Set);
    if (PeLdrImagePathCallback && !NtLdrGetOption(BootOptions, Set))
    {
        /* No room to tell the kernel, which would take its files from the other place */
        PeLdrImagePathCallback = NULL;
    }
}
