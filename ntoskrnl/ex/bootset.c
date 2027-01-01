/*
 * PROJECT:     NitroOS kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Opens the images of the boot set that the boot loader started the system from
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

static const UNICODE_STRING ExpSystemRootPrefix = RTL_CONSTANT_STRING(L"\\SystemRoot\\");
static const UNICODE_STRING ExpNewBootSet = RTL_CONSTANT_STRING(L"\\SystemRoot\\System32\\nitro\\boot\\new\\");
static const UNICODE_STRING ExpPreviousBootSet = RTL_CONSTANT_STRING(L"\\SystemRoot\\System32\\nitro\\boot\\prev\\");

/* The directory of the boot set, NULL when the system was started from its own files */
static const UNICODE_STRING *ExpBootSetRoot;

/* FUNCTIONS ******************************************************************/

/*
 * Reads the option that the boot loader adds at the end when it takes the images from a boot set (it removes one that comes
 * from elsewhere). Only a whole option counts, not another one whose name ends with the same characters. Options is in upper
 * case.
 */
CODE_SEG("INIT")
VOID
NTAPI
ExInitializeBootSet(
    _In_ PCSTR Options)
{
    PCSTR Option = NULL, Found;
    SIZE_T Length;

    for (Found = strstr(Options, "BOOTSET="); Found; Found = strstr(Found + 1, "BOOTSET="))
    {
        if (Found == Options || Found[-1] == ' ' || Found[-1] == '\t' || Found[-1] == '/')
            Option = Found;
    }
    if (!Option)
        return;

    Option += sizeof("BOOTSET=") - 1;
    Length = strcspn(Option, " \t/");
    if (Length == 3 && !strncmp(Option, "NEW", 3))
        ExpBootSetRoot = &ExpNewBootSet;
    else if (Length == 4 && !strncmp(Option, "PREV", 4))
        ExpBootSetRoot = &ExpPreviousBootSet;

    /* Not the path itself: it is too early for the conversion of Unicode strings */
    DbgPrint("EX: boot set: %s\n",
             ExpBootSetRoot == &ExpNewBootSet ? "new" : ExpBootSetRoot ? "prev" : "none, the system's own files");
}

/*
 * The path that a file below \SystemRoot\ has in the boot set. STATUS_NOT_FOUND when there is no boot set or the file is
 * somewhere else. The caller frees Path->Buffer (TAG_LDR_WSTR). The path ends with a null character.
 */
static
NTSTATUS
ExpGetBootSetPath(
    _In_ PCUNICODE_STRING FileName,
    _Out_ PUNICODE_STRING Path)
{
    UNICODE_STRING Rest;
    ULONG Length;

    if (!ExpBootSetRoot || !RtlPrefixUnicodeString(&ExpSystemRootPrefix, FileName, TRUE))
        return STATUS_NOT_FOUND;

    Rest.Buffer = FileName->Buffer + ExpSystemRootPrefix.Length / sizeof(WCHAR);
    Rest.Length = Rest.MaximumLength = FileName->Length - ExpSystemRootPrefix.Length;
    Length = ExpBootSetRoot->Length + Rest.Length + sizeof(UNICODE_NULL);
    if (Length > UNICODE_STRING_MAX_BYTES)
        return STATUS_NAME_TOO_LONG;

    Path->Buffer = ExAllocatePoolWithTag(PagedPool, Length, TAG_LDR_WSTR);
    if (!Path->Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    Path->Length = 0;
    Path->MaximumLength = (USHORT)Length;
    RtlAppendUnicodeStringToString(Path, ExpBootSetRoot);
    RtlAppendUnicodeStringToString(Path, &Rest);
    Path->Buffer[Path->Length / sizeof(WCHAR)] = UNICODE_NULL;
    return STATUS_SUCCESS;
}

/*
 * ZwOpenFile for an image that belongs to the system. When the system was started from a boot set and the set has the file,
 * the file of the set is opened. The name in ObjectAttributes stays the name of the image for everyone.
 */
NTSTATUS
NTAPI
ExOpenSystemImage(
    _Out_ PHANDLE FileHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ POBJECT_ATTRIBUTES ObjectAttributes,
    _Out_ PIO_STATUS_BLOCK IoStatusBlock,
    _In_ ULONG ShareAccess,
    _In_ ULONG OpenOptions)
{
    OBJECT_ATTRIBUTES SetAttributes;
    UNICODE_STRING Path;
    NTSTATUS Status;

    PAGED_CODE();

    Status = STATUS_NOT_FOUND;
    if (!ObjectAttributes->RootDirectory)
        Status = ExpGetBootSetPath(ObjectAttributes->ObjectName, &Path);
    if (NT_SUCCESS(Status))
    {
        SetAttributes = *ObjectAttributes;
        SetAttributes.ObjectName = &Path;
        Status = ZwOpenFile(FileHandle, DesiredAccess, &SetAttributes, IoStatusBlock, ShareAccess, OpenOptions);
        ExFreePoolWithTag(Path.Buffer, TAG_LDR_WSTR);
    }

    /* Only a file that the set does not have is taken from its usual place: an error must not mix the two */
    if (Status != STATUS_NOT_FOUND && Status != STATUS_OBJECT_NAME_NOT_FOUND && Status != STATUS_OBJECT_PATH_NOT_FOUND)
        return Status;

    return ZwOpenFile(FileHandle, DesiredAccess, ObjectAttributes, IoStatusBlock, ShareAccess, OpenOptions);
}

/*
 * Puts the path of the Session Manager in the boot set into Buffer. The boot loader uses no set without it. A path that the
 * registry names instead of the usual one is left alone.
 */
CODE_SEG("INIT")
VOID
NTAPI
ExSelectBootSetInitialProcess(
    _Inout_updates_z_(Count) PWSTR Buffer,
    _In_ SIZE_T Count)
{
    UNICODE_STRING Name, Path;

    if (_wcsicmp(Buffer, L"\\SystemRoot\\System32\\smss.exe") != 0)
        return;

    RtlInitUnicodeString(&Name, Buffer);
    if (!NT_SUCCESS(ExpGetBootSetPath(&Name, &Path)))
        return;
    if (Path.Length / sizeof(WCHAR) < Count)
        RtlCopyMemory(Buffer, Path.Buffer, Path.Length + sizeof(UNICODE_NULL));
    ExFreePoolWithTag(Path.Buffer, TAG_LDR_WSTR);
}
