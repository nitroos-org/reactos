/*
 * PROJECT:     ReactOS Setup Library
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     File support functions.
 * COPYRIGHT:   Casper S. Hornstrup (chorns@users.sourceforge.net)
 *              Copyright 2017-2018 Hermes Belusca-Maito
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"
#include "filesup.h"
#include "setuplib.h" // SetupLogFormat
#include <pseh/pseh2.h>
#include <ndk/umfuncs.h> // Ldr* functions

#define NDEBUG
#include <debug.h>

/* FUNCTIONS ****************************************************************/

static
NTSTATUS
SetupCreateSingleDirectory(
    _In_ PCUNICODE_STRING DirectoryName,
    _In_opt_ PSECURITY_DESCRIPTOR SecurityDescriptor)
{
    NTSTATUS Status;
    UNICODE_STRING PathName = *DirectoryName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE DirectoryHandle;

    /* Remove the trailing separator if needed */
    if (PathName.Length >= 2 * sizeof(WCHAR) &&
        PathName.Buffer[PathName.Length / sizeof(WCHAR) - 1] == OBJ_NAME_PATH_SEPARATOR)
    {
        PathName.Length -= sizeof(WCHAR);
    }

    InitializeObjectAttributes(&ObjectAttributes,
                               &PathName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               SecurityDescriptor);

    Status = NtCreateFile(&DirectoryHandle,
                          FILE_LIST_DIRECTORY | SYNCHRONIZE,
                          &ObjectAttributes,
                          &IoStatusBlock,
                          NULL,
                          FILE_ATTRIBUTE_DIRECTORY,
                          FILE_SHARE_READ | FILE_SHARE_WRITE,
                          FILE_OPEN_IF,
                          FILE_OPEN_FOR_BACKUP_INTENT | FILE_DIRECTORY_FILE,
                          NULL,
                          0);
    if (NT_SUCCESS(Status))
        NtClose(DirectoryHandle);

    return Status;
}

/**
 * @brief
 * Create a new directory, specified by the given path.
 * Any intermediate non-existing directory is created as well.
 *
 * @param[in]   PathName
 * The path of the directory to be created.
 *
 * @return  An NTSTATUS code indicating success or failure.
 **/
static
NTSTATUS
SetupCreateDirectoryWithSd(
    _In_ PCWSTR PathName,
    _In_opt_ PSECURITY_DESCRIPTOR SecurityDescriptor)
{
    NTSTATUS Status = STATUS_SUCCESS;
    UNICODE_STRING PathNameU;
    PCWSTR Buffer;
    PCWCH Ptr, End;

    RtlInitUnicodeString(&PathNameU, PathName);
    Buffer = PathNameU.Buffer;
    End = Buffer + (PathNameU.Length / sizeof(WCHAR));

    /* Find the deepest existing sub-directory: start from the
     * end and go back, verifying each sub-directory in turn */
    for (Ptr = End; Ptr > Buffer;)
    {
        BOOLEAN bExists;

        /* If we are on a separator, truncate at the next character.
         * The trailing separator is kept for the existence check. */
        if ((Ptr < End) && (*Ptr == OBJ_NAME_PATH_SEPARATOR))
            PathNameU.Length = (ULONG_PTR)(Ptr+1) - (ULONG_PTR)Buffer;

        /* Check if the sub-directory exists and stop
         * if so: this is the deepest existing one */
        DPRINT("PathName: %wZ\n", &PathNameU);
        bExists = DoesPathExist_UStr(NULL, &PathNameU, TRUE);
        if (bExists)
            break;

        /* Skip back any consecutive path separators */
        while ((Ptr > Buffer) && (*Ptr == OBJ_NAME_PATH_SEPARATOR))
            --Ptr;
        /* Go to the beginning of the path component, stop at the separator */
        while ((Ptr > Buffer) && (*Ptr != OBJ_NAME_PATH_SEPARATOR))
            --Ptr;
    }

    /* Skip any consecutive path separators */
    while ((Ptr < End) && (*Ptr == OBJ_NAME_PATH_SEPARATOR))
        ++Ptr;

    /* Create all the remaining sub-directories */
    for (; Ptr < End; ++Ptr)
    {
        /* Go to the end of the current path component, stop at
         * the separator or terminating NUL and truncate it */
        while ((Ptr < End) && (*Ptr != OBJ_NAME_PATH_SEPARATOR))
            ++Ptr;
        PathNameU.Length = (ULONG_PTR)Ptr - (ULONG_PTR)Buffer;

        DPRINT("Create: %wZ\n", &PathNameU);
        /* The descriptor is for the directory that was asked for, not for the ones made on the way to it */
        Status = SetupCreateSingleDirectory(&PathNameU, (Ptr >= End) ? SecurityDescriptor : NULL);
        if (!NT_SUCCESS(Status))
            break;
    }

    DPRINT("Done.\n");
    return Status;
}

NTSTATUS
SetupCreateDirectory(
    _In_ PCWSTR PathName)
{
    return SetupCreateDirectoryWithSd(PathName, NULL);
}

/*
 * The descriptors Windows gives the system directory and the root of the system volume, as userenv gives them when it
 * repairs an install that was made without (SystemAces and RootAces of dll/win32/userenv/profacl.c: keep them equal).
 * A new install is made with them, so that the first start of winlogon has nothing to repair and what Setup copies below
 * the system directory is born with the entries it inherits.
 */
typedef struct _SETUP_SD_SID
{
    UCHAR Authority;
    UCHAR SubCount;
    ULONG Sub[2];
} SETUP_SD_SID;

#define SETUP_SID_SY    0
#define SETUP_SID_BA    1
#define SETUP_SID_BU    2
#define SETUP_SID_CO    3
#define SETUP_SID_AU    4
#define SETUP_SID_AC    5
#define SETUP_SID_LPAC  6

static const SETUP_SD_SID SetupSdSids[] =
{
    { 5, 1, { 18 } },           /* SY, S-1-5-18 */
    { 5, 2, { 32, 544 } },      /* BA, S-1-5-32-544 */
    { 5, 2, { 32, 545 } },      /* BU, S-1-5-32-545 */
    { 3, 1, { 0 } },            /* CO, S-1-3-0 */
    { 5, 1, { 11 } },           /* AU, S-1-5-11 */
    { 15, 2, { 2, 1 } },        /* All Application Packages, S-1-15-2-1 */
    { 15, 2, { 2, 2 } },        /* All Restricted Application Packages, S-1-15-2-2 */
};

typedef struct _SETUP_SD_ACE
{
    UCHAR Sid;
    UCHAR Flags;
    ACCESS_MASK Mask;
} SETUP_SD_ACE;

#define SETUP_OI_CI     (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)
#define SETUP_OI_CI_IO  (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE)
#define SETUP_ALL       0x001F01FF                  /* FILE_ALL_ACCESS */
#define SETUP_RX        0x001200A9                  /* FILE_GENERIC_READ | FILE_GENERIC_EXECUTE */
#define SETUP_MODIFY    0x001301BF
#define SETUP_GRGX      (GENERIC_READ | GENERIC_EXECUTE)

/* Windows, Program Files: SYSTEM and Administrators full, Users and the application packages read and run, CREATOR OWNER full */
static const SETUP_SD_ACE SetupSystemDirAces[] =
{
    { SETUP_SID_SY, SETUP_OI_CI, SETUP_ALL },
    { SETUP_SID_BA, SETUP_OI_CI, SETUP_ALL },
    { SETUP_SID_BU, 0, SETUP_RX },
    { SETUP_SID_BU, SETUP_OI_CI_IO, SETUP_GRGX },
    { SETUP_SID_CO, SETUP_OI_CI_IO, SETUP_ALL },
    { SETUP_SID_AC, 0, SETUP_RX },
    { SETUP_SID_AC, SETUP_OI_CI_IO, SETUP_GRGX },
    { SETUP_SID_LPAC, 0, SETUP_RX },
    { SETUP_SID_LPAC, SETUP_OI_CI_IO, SETUP_GRGX },
};

/*
 * The directory of the update service, from which the boot loader may take the kernel: the same descriptor as the one the
 * update service gives it (sd_engine in base/system/nitro-update/nu_fs_win32.c). The two must stay the same.
 */
static const SETUP_SD_ACE SetupClosedDirAces[] =
{
    { SETUP_SID_SY, SETUP_OI_CI, SETUP_ALL },
    { SETUP_SID_BA, SETUP_OI_CI, SETUP_ALL },
};

/* The root of the system volume: Authenticated Users create directories there, not files */
static const SETUP_SD_ACE SetupSystemRootAces[] =
{
    { SETUP_SID_BA, SETUP_OI_CI, SETUP_ALL },
    { SETUP_SID_SY, SETUP_OI_CI, SETUP_ALL },
    { SETUP_SID_BU, SETUP_OI_CI, SETUP_RX },
    { SETUP_SID_AU, SETUP_OI_CI_IO, SETUP_MODIFY },
    { SETUP_SID_AU, 0, FILE_ADD_SUBDIRECTORY },
};

/*
 * Builds the descriptor (a DACL only, with the given control bits) of a list of entries in Sd, with the memory
 * for the DACL in *Dacl and the SIDs in Sids (the caller frees them with SetupFreeSd).
 */
static NTSTATUS
SetupBuildSd(
    _In_ const SETUP_SD_ACE *Aces,
    _In_ ULONG AceCount,
    _In_ SECURITY_DESCRIPTOR_CONTROL Control,
    _Out_ PSECURITY_DESCRIPTOR Sd,
    _Out_ PACL *Dacl,
    _Out_writes_(AceCount) PSID *Sids)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG i, DaclSize = sizeof(ACL);

    *Dacl = NULL;
    RtlZeroMemory(Sids, AceCount * sizeof(PSID));

    for (i = 0; i < AceCount; i++)
    {
        const SETUP_SD_SID *Def = &SetupSdSids[Aces[i].Sid];
        SID_IDENTIFIER_AUTHORITY Authority = {{0, 0, 0, 0, 0, Def->Authority}};

        Status = RtlAllocateAndInitializeSid(&Authority,
                                             Def->SubCount,
                                             Def->Sub[0], Def->Sub[1], 0, 0, 0, 0, 0, 0,
                                             &Sids[i]);
        if (!NT_SUCCESS(Status))
            return Status;
        DaclSize += FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(Sids[i]);
    }

    *Dacl = RtlAllocateHeap(RtlGetProcessHeap(), 0, DaclSize);
    if (!*Dacl)
        return STATUS_NO_MEMORY;

    Status = RtlCreateAcl(*Dacl, DaclSize, ACL_REVISION);
    for (i = 0; NT_SUCCESS(Status) && i < AceCount; i++)
    {
        Status = RtlAddAccessAllowedAceEx(*Dacl, ACL_REVISION, Aces[i].Flags, Aces[i].Mask, Sids[i]);
    }
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RtlCreateSecurityDescriptor(Sd, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(Sd, TRUE, *Dacl, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetControlSecurityDescriptor(Sd, SE_DACL_PROTECTED | SE_DACL_AUTO_INHERITED, Control);
    return Status;
}

static VOID
SetupFreeSd(
    _In_opt_ PACL Dacl,
    _In_ ULONG SidCount,
    _In_reads_(SidCount) PSID *Sids)
{
    ULONG i;

    for (i = 0; i < SidCount; i++)
    {
        if (Sids[i])
            RtlFreeSid(Sids[i]);
    }
    if (Dacl)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Dacl);
}

/*
 * Creates a directory (and the ones on the way to it, without a descriptor of their own) with the descriptor of the
 * Windows directory. On a volume without access control lists (FAT) the descriptor is ignored.
 */
NTSTATUS
SetupCreateSystemDirectory(
    _In_ PCWSTR PathName)
{
    SECURITY_DESCRIPTOR Sd;
    PACL Dacl;
    PSID Sids[ARRAYSIZE(SetupSystemDirAces)];
    NTSTATUS Status;

    Status = SetupBuildSd(SetupSystemDirAces, ARRAYSIZE(SetupSystemDirAces), SE_DACL_PROTECTED | SE_DACL_AUTO_INHERITED, &Sd, &Dacl, Sids);
    if (NT_SUCCESS(Status))
        Status = SetupCreateDirectoryWithSd(PathName, &Sd);
    else
        Status = SetupCreateDirectory(PathName);
    SetupFreeSd(Dacl, ARRAYSIZE(Sids), Sids);
    return Status;
}

/*
 * Opens a directory that is there already, not one that a junction or link of this name points to. It then belongs to the
 * administrators, and only they and the system have access to it: when that cannot be set, it is not opened. On a volume
 * without access control lists it is only opened.
 */
NTSTATUS
SetupOpenClosedDirectory(
    _In_ PCWSTR PathName,
    _Out_ PHANDLE Directory)
{
    SECURITY_DESCRIPTOR Sd;
    PACL Dacl;
    PSID Sids[ARRAYSIZE(SetupClosedDirAces)];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_BASIC_INFORMATION Basic;
    union
    {
        FILE_FS_ATTRIBUTE_INFORMATION Info;
        UCHAR Space[FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName) + 32 * sizeof(WCHAR)];
    } Volume;
    HANDLE SecurityHandle;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, PathName);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(Directory,
                        FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtQueryInformationFile(*Directory, &IoStatusBlock, &Basic, sizeof(Basic), FileBasicInformation);
    if (NT_SUCCESS(Status) && (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        Status = STATUS_NOT_A_DIRECTORY;
    if (NT_SUCCESS(Status))
    {
        Status = NtQueryVolumeInformationFile(*Directory, &IoStatusBlock, &Volume, sizeof(Volume), FileFsAttributeInformation);
        if (Status == STATUS_BUFFER_OVERFLOW)
            Status = STATUS_SUCCESS; /* the name of the file system is cut */
    }
    if (!NT_SUCCESS(Status))
    {
        NtClose(*Directory);
        *Directory = NULL;
        return Status;
    }
    if (!(Volume.Info.FileSystemAttributes & FILE_PERSISTENT_ACLS))
        return STATUS_SUCCESS;

    Status = SetupBuildSd(SetupClosedDirAces, ARRAYSIZE(SetupClosedDirAces), SE_DACL_PROTECTED, &Sd, &Dacl, Sids);
    if (NT_SUCCESS(Status))
        Status = RtlSetOwnerSecurityDescriptor(&Sd, Sids[1], FALSE); /* SETUP_SID_BA of the list */
    if (NT_SUCCESS(Status))
    {
        Status = NtOpenFile(&SecurityHandle,
                            WRITE_DAC | WRITE_OWNER | SYNCHRONIZE,
                            &ObjectAttributes,
                            &IoStatusBlock,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            FILE_DIRECTORY_FILE | FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT);
        /* To the caller these say that there is no such directory, but it was opened above */
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND || Status == STATUS_NOT_A_DIRECTORY)
            Status = STATUS_FILE_INVALID;
    }
    if (NT_SUCCESS(Status))
    {
        Status = NtSetSecurityObject(SecurityHandle,
                                     OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                     &Sd);
        NtClose(SecurityHandle);
    }
    SetupFreeSd(Dacl, ARRAYSIZE(Sids), Sids);
    if (!NT_SUCCESS(Status))
    {
        NtClose(*Directory);
        *Directory = NULL;
    }
    return Status;
}

/*
 * Gives the root of a volume the descriptor of the root of a system volume (the formatter writes the one of a data
 * volume). Only meant for the volume that is being installed to, before anything is copied. Nothing happens on a volume
 * without access control lists; a failure is only reported, the first start of winlogon repairs a root that the old
 * formatter wrote and leaves one alone that is not like that.
 */
NTSTATUS
SetupSecureSystemVolumeRoot(
    _In_ PCWSTR RootPath)
{
    SECURITY_DESCRIPTOR Sd;
    PACL Dacl;
    PSID Sids[ARRAYSIZE(SetupSystemRootAces)];
    UNICODE_STRING PathName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE RootHandle;
    NTSTATUS Status;

    /* Protected and auto-inherited, as the root of Windows Server 2022 (D:PAI): what is made below it carries the
       auto-inherited mark too */
    Status = SetupBuildSd(SetupSystemRootAces, ARRAYSIZE(SetupSystemRootAces), SE_DACL_PROTECTED | SE_DACL_AUTO_INHERITED, &Sd, &Dacl, Sids);
    if (!NT_SUCCESS(Status))
        goto Done;

    RtlInitUnicodeString(&PathName, RootPath);
    InitializeObjectAttributes(&ObjectAttributes, &PathName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&RootHandle,
                        WRITE_DAC | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_DIRECTORY_FILE | FILE_OPEN_FOR_BACKUP_INTENT);
    if (NT_SUCCESS(Status))
    {
        Status = NtSetSecurityObject(RootHandle, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, &Sd);
        NtClose(RootHandle);
    }

Done:
    if (!NT_SUCCESS(Status))
        DPRINT1("The root descriptor of '%S' was not set: Status = 0x%08lx\n", RootPath, Status);
    SetupFreeSd(Dacl, ARRAYSIZE(Sids), Sids);
    return Status;
}

NTSTATUS
SetupDeleteFile(
    IN PCWSTR FileName,
    IN BOOLEAN ForceDelete) // ForceDelete can be used to delete read-only files
{
    NTSTATUS Status;
    UNICODE_STRING NtPathU;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE FileHandle;
    FILE_DISPOSITION_INFORMATION FileDispInfo;
    BOOLEAN RetryOnce = FALSE;

    /* Open the directory name that was passed in */
    RtlInitUnicodeString(&NtPathU, FileName);
    InitializeObjectAttributes(&ObjectAttributes,
                               &NtPathU,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);

Retry: // We go back there once if RetryOnce == TRUE
    Status = NtOpenFile(&FileHandle,
                        DELETE | FILE_READ_ATTRIBUTES |
                        (RetryOnce ? FILE_WRITE_ATTRIBUTES : 0),
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_NON_DIRECTORY_FILE | FILE_OPEN_FOR_BACKUP_INTENT);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtOpenFile failed with Status 0x%08lx\n", Status);
        return Status;
    }

    if (RetryOnce)
    {
        FILE_BASIC_INFORMATION FileInformation;

        Status = NtQueryInformationFile(FileHandle,
                                        &IoStatusBlock,
                                        &FileInformation,
                                        sizeof(FILE_BASIC_INFORMATION),
                                        FileBasicInformation);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("NtQueryInformationFile failed with Status 0x%08lx\n", Status);
            NtClose(FileHandle);
            return Status;
        }

        FileInformation.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        Status = NtSetInformationFile(FileHandle,
                                      &IoStatusBlock,
                                      &FileInformation,
                                      sizeof(FILE_BASIC_INFORMATION),
                                      FileBasicInformation);
        NtClose(FileHandle);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("NtSetInformationFile failed with Status 0x%08lx\n", Status);
            return Status;
        }
    }

    /* Ask for the file to be deleted */
    FileDispInfo.DeleteFile = TRUE;
    Status = NtSetInformationFile(FileHandle,
                                  &IoStatusBlock,
                                  &FileDispInfo,
                                  sizeof(FILE_DISPOSITION_INFORMATION),
                                  FileDispositionInformation);
    NtClose(FileHandle);

    if (!NT_SUCCESS(Status))
        DPRINT1("Deletion of file '%S' failed, Status 0x%08lx\n", FileName, Status);

    // FIXME: Check the precise value of Status!
    if (!NT_SUCCESS(Status) && ForceDelete && !RetryOnce)
    {
        /* Retry once */
        RetryOnce = TRUE;
        goto Retry;
    }

    /* Return result to the caller */
    return Status;
}

/* An entry of a directory as NtQueryDirectoryFile gives it */
typedef union _SETUP_DIRECTORY_ENTRY
{
    FILE_DIRECTORY_INFORMATION Info;
    UCHAR Space[FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName) + 256 * sizeof(WCHAR)];
} SETUP_DIRECTORY_ENTRY, *PSETUP_DIRECTORY_ENTRY;

/* The next entry of a directory but . and .., with its name in Entry */
static NTSTATUS
SetupNextEntry(
    _In_ HANDLE Directory,
    _In_ BOOLEAN First,
    _Out_ PSETUP_DIRECTORY_ENTRY Entry,
    _Out_ PUNICODE_STRING Name)
{
    IO_STATUS_BLOCK IoStatusBlock;
    NTSTATUS Status;

    for (;; First = FALSE)
    {
        Status = NtQueryDirectoryFile(Directory, NULL, NULL, NULL, &IoStatusBlock, Entry, sizeof(*Entry),
                                      FileDirectoryInformation, TRUE, NULL, First);
        if (!NT_SUCCESS(Status))
            return Status;
        Name->Buffer = Entry->Info.FileName;
        Name->Length = Name->MaximumLength = (USHORT)Entry->Info.FileNameLength;
        if (Name->Buffer[0] != L'.' ||
            (Name->Length != sizeof(WCHAR) && (Name->Length != 2 * sizeof(WCHAR) || Name->Buffer[1] != L'.')))
        {
            return Status;
        }
    }
}

/* Opens an entry of a directory itself, never what a junction or symbolic link points to, and reads what it is */
static NTSTATUS
SetupOpenEntry(
    _In_ HANDLE Directory,
    _In_ PUNICODE_STRING Name,
    _In_ ACCESS_MASK Access,
    _Out_ PHANDLE Handle,
    _Out_ PFILE_BASIC_INFORMATION Basic,
    _Out_ PFILE_STANDARD_INFORMATION Standard)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, Name, OBJ_CASE_INSENSITIVE, Directory, NULL);
    Status = NtOpenFile(Handle,
                        Access | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtQueryInformationFile(*Handle, &IoStatusBlock, Basic, sizeof(*Basic), FileBasicInformation);
    if (NT_SUCCESS(Status))
        Status = NtQueryInformationFile(*Handle, &IoStatusBlock, Standard, sizeof(*Standard), FileStandardInformation);
    if (!NT_SUCCESS(Status))
        NtClose(*Handle);
    return Status;
}

/*
 * What is nested deeper than this moves to the top of the directory that is emptied and goes from there, so that neither the
 * open handles nor the stack depend on the depth of a tree. The second limit is for a damaged volume with a directory in itself.
 */
#define SETUP_EMPTY_LEVELS  16
#define SETUP_EMPTY_MOVES   100000

/* Failures that go into the log one by one; it has no room for the entries of a large tree */
#define SETUP_EMPTY_LINES   20

typedef struct _SETUP_EMPTY_CONTEXT
{
    HANDLE Directory;
    const PCWSTR *KeepNames;    /* entries at the top that stay */
    ULONG KeepCount;
    ULONG NextName;     /* for SetupMoveAside */
    ULONG Deleted;
    ULONG Links;        /* of them: reparse points and files with another name */
    ULONG Moved;
    ULONG Failures;
} SETUP_EMPTY_CONTEXT, *PSETUP_EMPTY_CONTEXT;

static VOID
SetupEmptyFailure(
    _Inout_ PSETUP_EMPTY_CONTEXT Context,
    _In_ PUNICODE_STRING Name,
    _In_ NTSTATUS Status)
{
    if (++Context->Failures <= SETUP_EMPTY_LINES)
        SetupLogFormat("%.*S cannot be removed (0x%08lx)", (int)(Name->Length / sizeof(WCHAR)), Name->Buffer, Status);
}

/* Gives an open entry a new name (at most 31 characters) at the top of a directory */
static NTSTATUS
SetupRenameEntry(
    _In_ HANDLE Handle,
    _In_ HANDLE Directory,
    _In_ PCWSTR NewName,
    _In_ BOOLEAN Replace)
{
    union
    {
        FILE_RENAME_INFORMATION Info;
        UCHAR Space[FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + 32 * sizeof(WCHAR)];
    } Rename;
    IO_STATUS_BLOCK IoStatusBlock;
    NTSTATUS Status;

    RtlZeroMemory(&Rename, sizeof(Rename));
    Status = RtlStringCchCopyW(Rename.Info.FileName, 32, NewName);
    if (!NT_SUCCESS(Status))
        return Status;
    Rename.Info.ReplaceIfExists = Replace;
    Rename.Info.RootDirectory = Directory;
    Rename.Info.FileNameLength = (ULONG)(wcslen(NewName) * sizeof(WCHAR));
    return NtSetInformationFile(Handle, &IoStatusBlock, &Rename, sizeof(Rename), FileRenameInformation);
}

/* Gives an open entry a new name at the top of the directory that is emptied: SETUP_REMOVED_NAME and a number */
static NTSTATUS
SetupMoveAside(
    _Inout_ PSETUP_EMPTY_CONTEXT Context,
    _In_ HANDLE Handle)
{
    WCHAR Name[32];
    NTSTATUS Status;

    do
    {
        Status = RtlStringCchPrintfW(Name, ARRAYSIZE(Name), SETUP_REMOVED_NAME L"%lu", Context->NextName++);
        if (!NT_SUCCESS(Status))
            return Status;
        Status = SetupRenameEntry(Handle, Context->Directory, Name, FALSE);
    } while (Status == STATUS_OBJECT_NAME_COLLISION && Context->NextName != 0);
    return Status;
}

/*
 * Deletes an entry of a directory with everything in it, also when it is read-only. A junction or link is deleted itself, and a
 * file that has other names loses this one: it keeps the others, its data and its attributes.
 */
static NTSTATUS
SetupDeleteEntry(
    _Inout_ PSETUP_EMPTY_CONTEXT Context,
    _In_ HANDLE Parent,
    _In_ PUNICODE_STRING Name,
    _In_ ULONG Levels)
{
    SETUP_DIRECTORY_ENTRY Entry;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_BASIC_INFORMATION Basic, NewBasic = {{{0}}};
    FILE_STANDARD_INFORMATION Standard;
    FILE_DISPOSITION_INFORMATION Disposition;
    UNICODE_STRING Child;
    HANDLE Handle;
    NTSTATUS Status;
    BOOLEAN IsDirectory, IsLink, Deleted, First;
    ULONG Scan;

    Status = SetupOpenEntry(Parent, Name, DELETE | FILE_LIST_DIRECTORY | FILE_WRITE_ATTRIBUTES, &Handle, &Basic, &Standard);
    if (!NT_SUCCESS(Status))
    {
        /* To list a directory is to read a file, which an encrypted one refuses */
        Status = SetupOpenEntry(Parent, Name, DELETE | FILE_WRITE_ATTRIBUTES, &Handle, &Basic, &Standard);
    }
    if (!NT_SUCCESS(Status))
    {
        SetupEmptyFailure(Context, Name, Status);
        return Status;
    }

    IsDirectory = (Basic.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY;
    IsLink = !IsDirectory && ((Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || Standard.NumberOfLinks > 1);

    if (Basic.FileAttributes & FILE_ATTRIBUTE_READONLY)
    {
        NewBasic.FileAttributes = Basic.FileAttributes & ~FILE_ATTRIBUTE_READONLY;
        if (!NewBasic.FileAttributes)
            NewBasic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        NtSetInformationFile(Handle, &IoStatusBlock, &NewBasic, sizeof(NewBasic), FileBasicInformation);
    }

    if (IsDirectory && Levels == 0)
    {
        Status = STATUS_DIRECTORY_NOT_EMPTY;
        if (Context->Moved < SETUP_EMPTY_MOVES)
            Status = SetupMoveAside(Context, Handle);
        if (NT_SUCCESS(Status))
            ++Context->Moved;
        else
            SetupEmptyFailure(Context, Name, Status);
        NtClose(Handle);
        return Status;
    }

    if (IsDirectory)
    {
        /* A scan can miss entries when others are deleted meanwhile: scan until nothing more is deleted. The limit is for a
           file system that reports a deletion and keeps the entry */
        for (Deleted = TRUE, Scan = 0; Deleted && Scan < 32; ++Scan)
        {
            Deleted = FALSE;
            for (First = TRUE; NT_SUCCESS(SetupNextEntry(Handle, First, &Entry, &Child)); First = FALSE)
            {
                if (NT_SUCCESS(SetupDeleteEntry(Context, Handle, &Child, Levels - 1)))
                    Deleted = TRUE;
            }
        }
    }

    Disposition.DeleteFile = TRUE;
    Status = NtSetInformationFile(Handle, &IoStatusBlock, &Disposition, sizeof(Disposition), FileDispositionInformation);
    if (IsLink && (Basic.FileAttributes & FILE_ATTRIBUTE_READONLY))
    {
        /* The attribute belongs to the file, which the other names still have */
        NewBasic.FileAttributes = Basic.FileAttributes;
        NtSetInformationFile(Handle, &IoStatusBlock, &NewBasic, sizeof(NewBasic), FileBasicInformation);
    }
    NtClose(Handle);

    /* Name is not in use below this entry: it is still the one of the caller's scan */
    if (!NT_SUCCESS(Status))
    {
        SetupEmptyFailure(Context, Name, Status);
        return Status;
    }
    ++Context->Deleted;
    if (IsLink)
        ++Context->Links;
    return Status;
}

static BOOLEAN
SetupIsKept(
    _In_ PSETUP_EMPTY_CONTEXT Context,
    _In_ PUNICODE_STRING Name)
{
    UNICODE_STRING KeepName;
    ULONG i;

    for (i = 0; i < Context->KeepCount; ++i)
    {
        RtlInitUnicodeString(&KeepName, Context->KeepNames[i]);
        if (RtlEqualUnicodeString(&KeepName, Name, TRUE))
            return TRUE;
    }
    return FALSE;
}

/* One pass over the top of the directory that is emptied. Returns whether an entry was deleted */
static BOOLEAN
SetupEmptyPass(
    _Inout_ PSETUP_EMPTY_CONTEXT Context)
{
    SETUP_DIRECTORY_ENTRY Entry;
    UNICODE_STRING Name;
    BOOLEAN First, Deleted = FALSE;

    for (First = TRUE; NT_SUCCESS(SetupNextEntry(Context->Directory, First, &Entry, &Name)); First = FALSE)
    {
        if (!SetupIsKept(Context, &Name) &&
            NT_SUCCESS(SetupDeleteEntry(Context, Context->Directory, &Name, SETUP_EMPTY_LEVELS)))
        {
            Deleted = TRUE;
        }
    }
    return Deleted;
}

static BOOLEAN
SetupIsMovedAside(
    _In_ PUNICODE_STRING Name)
{
    static const UNICODE_STRING Removed = RTL_CONSTANT_STRING(SETUP_REMOVED_NAME);

    return RtlPrefixUnicodeString(&Removed, Name, TRUE);
}

/* Gives an entry at the top of the directory that is emptied another name, when it cannot be deleted */
static NTSTATUS
SetupMoveEntryAside(
    _Inout_ PSETUP_EMPTY_CONTEXT Context,
    _In_ PUNICODE_STRING Name)
{
    FILE_BASIC_INFORMATION Basic;
    FILE_STANDARD_INFORMATION Standard;
    HANDLE Handle;
    NTSTATUS Status;

    Status = SetupOpenEntry(Context->Directory, Name, DELETE, &Handle, &Basic, &Standard);
    if (NT_SUCCESS(Status))
    {
        Status = SetupMoveAside(Context, Handle);
        NtClose(Handle);
    }
    return Status;
}

/*
 * Deletes everything in a directory that SetupOpenClosedDirectory has opened, but the entries of KeepNames. Nothing outside it is
 * deleted or changed. An entry that cannot be deleted gets another name, SETUP_REMOVED_NAME and a number. What the directory holds
 * afterwards is read from it again: the result is a failure when an entry still has a name of its own, with this name in Left, or
 * when the directory cannot be read to its end.
 */
NTSTATUS
SetupEmptyDirectory(
    _In_ HANDLE Directory,
    _In_reads_(FirstCount) const PCWSTR *FirstNames,
    _In_ ULONG FirstCount,
    _In_reads_(KeepCount) const PCWSTR *KeepNames,
    _In_ ULONG KeepCount,
    _Out_writes_(LeftSize) PWSTR Left,
    _In_ SIZE_T LeftSize)
{
    SETUP_EMPTY_CONTEXT Context;
    SETUP_DIRECTORY_ENTRY Entry;
    FILE_BASIC_INFORMATION Basic;
    FILE_STANDARD_INFORMATION Standard;
    UNICODE_STRING Name;
    HANDLE Handle;
    NTSTATUS Status;
    BOOLEAN Deleted, First;
    ULONG i, Scan, Moved, Aside = 0;

    *Left = UNICODE_NULL;
    RtlZeroMemory(&Context, sizeof(Context));
    Context.Directory = Directory;
    Context.KeepNames = KeepNames;
    Context.KeepCount = KeepCount;

    /* These go before the others */
    for (i = 0; i < FirstCount; ++i)
    {
        RtlInitUnicodeString(&Name, FirstNames[i]);
        Status = SetupOpenEntry(Directory, &Name, 0, &Handle, &Basic, &Standard);
        if (!NT_SUCCESS(Status))
            continue;
        NtClose(Handle);
        SetupDeleteEntry(&Context, Directory, &Name, SETUP_EMPTY_LEVELS);
    }

    /* As in SetupDeleteEntry; what was moved here begins the count again */
    for (Deleted = TRUE, Scan = 0; Deleted && Scan < 32; ++Scan)
    {
        Moved = Context.Moved;
        Deleted = SetupEmptyPass(&Context);
        if (Context.Moved != Moved)
        {
            Deleted = TRUE;
            Scan = 0;
        }
    }

    for (First = TRUE; NT_SUCCESS(SetupNextEntry(Directory, First, &Entry, &Name)); First = FALSE)
    {
        if (!SetupIsMovedAside(&Name) && !SetupIsKept(&Context, &Name))
            SetupMoveEntryAside(&Context, &Name);
    }

    for (First = TRUE; NT_SUCCESS(Status = SetupNextEntry(Directory, First, &Entry, &Name)); First = FALSE)
    {
        if (SetupIsKept(&Context, &Name))
            continue;
        if (!SetupIsMovedAside(&Name))
        {
            /* Once more, for the reason of this entry */
            RtlStringCchCopyNW(Left, LeftSize, Name.Buffer, Name.Length / sizeof(WCHAR));
            Status = SetupMoveEntryAside(&Context, &Name);
            if (NT_SUCCESS(Status))
                Status = STATUS_CANNOT_DELETE;
            break;
        }
        ++Aside;
    }
    if (Status == STATUS_NO_MORE_FILES || Status == STATUS_NO_SUCH_FILE)
        Status = STATUS_SUCCESS;

    if (Context.Deleted || Context.Moved || Context.Failures || Aside)
    {
        SetupLogFormat("%lu entries removed (%lu of them links), %lu attempts failed, %lu entries left as " SETUP_REMOVED_TEXT "*",
                       Context.Deleted, Context.Links, Context.Failures, Aside);
    }
    return Status;
}

/* Whether a directory has a file of this name: no junction or link, and no second name of a file */
BOOLEAN
SetupHasPlainFile(
    _In_ HANDLE Directory,
    _In_ PCWSTR FileName)
{
    FILE_BASIC_INFORMATION Basic;
    FILE_STANDARD_INFORMATION Standard;
    UNICODE_STRING Name;
    HANDLE Handle;

    RtlInitUnicodeString(&Name, FileName);
    if (!NT_SUCCESS(SetupOpenEntry(Directory, &Name, 0, &Handle, &Basic, &Standard)))
        return FALSE;
    NtClose(Handle);
    return !(Basic.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) && Standard.NumberOfLinks == 1;
}

/*
 * Makes a file in an open directory. It belongs to the administrators and has the entries it inherits. What has this name already
 * is deleted, or gets another name as in SetupEmptyDirectory. Without success there is no file of this name, or it is not whole.
 */
NTSTATUS
SetupCreateClosedFile(
    _In_ HANDLE Directory,
    _In_ PCWSTR FileName,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    SECURITY_DESCRIPTOR Sd;
    PACL Dacl;
    PSID Sids[ARRAYSIZE(SetupClosedDirAces)];
    SETUP_EMPTY_CONTEXT Context;
    FILE_BASIC_INFORMATION Basic;
    FILE_STANDARD_INFORMATION Standard;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE Handle;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, FileName);
    Status = SetupOpenEntry(Directory, &Name, 0, &Handle, &Basic, &Standard);
    if (NT_SUCCESS(Status))
    {
        NtClose(Handle);
        RtlZeroMemory(&Context, sizeof(Context));
        Context.Directory = Directory;
        if (!NT_SUCCESS(SetupDeleteEntry(&Context, Directory, &Name, SETUP_EMPTY_LEVELS)))
            SetupMoveEntryAside(&Context, &Name);
    }

    /* Only for the SIDs: a descriptor without a DACL takes the one of the directory */
    Status = SetupBuildSd(SetupClosedDirAces, ARRAYSIZE(SetupClosedDirAces), SE_DACL_PROTECTED, &Sd, &Dacl, Sids);
    if (NT_SUCCESS(Status))
        Status = RtlCreateSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlSetOwnerSecurityDescriptor(&Sd, Sids[1], FALSE); /* SETUP_SID_BA of the list */
    if (NT_SUCCESS(Status))
    {
        InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, Directory, &Sd);
        Status = NtCreateFile(&Handle,
                              FILE_WRITE_DATA | SYNCHRONIZE,
                              &ObjectAttributes,
                              &IoStatusBlock,
                              NULL,
                              FILE_ATTRIBUTE_NORMAL,
                              0,
                              FILE_CREATE,
                              FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT |
                                  FILE_OPEN_REPARSE_POINT,
                              NULL,
                              0);
    }
    if (NT_SUCCESS(Status))
    {
        Status = NtWriteFile(Handle, NULL, NULL, NULL, &IoStatusBlock, (PVOID)Data, Length, NULL, NULL);
        if (NT_SUCCESS(Status) && IoStatusBlock.Information != Length)
            Status = STATUS_DISK_FULL;
        if (NT_SUCCESS(Status))
            Status = NtFlushBuffersFile(Handle, &IoStatusBlock);
        NtClose(Handle);
    }
    SetupFreeSd(Dacl, ARRAYSIZE(Sids), Sids);
    return Status;
}

/*
 * Gives a file in an open directory the name of another one there, which it replaces, also when that is read-only. On NTFS and
 * btrfs this is one step. FAT removes the old entry first: a power cut then can leave the file with its first name only.
 */
NTSTATUS
SetupReplaceFile(
    _In_ HANDLE Directory,
    _In_ PCWSTR FileName,
    _In_ PCWSTR ReplacedName)
{
    FILE_BASIC_INFORMATION Basic, NewBasic = {{{0}}};
    FILE_STANDARD_INFORMATION Standard;
    IO_STATUS_BLOCK IoStatusBlock;
    UNICODE_STRING Name;
    HANDLE Handle;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, ReplacedName);
    if (NT_SUCCESS(SetupOpenEntry(Directory, &Name, FILE_WRITE_ATTRIBUTES, &Handle, &Basic, &Standard)))
    {
        if ((Basic.FileAttributes & FILE_ATTRIBUTE_READONLY) && Standard.NumberOfLinks == 1)
        {
            NewBasic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
            NtSetInformationFile(Handle, &IoStatusBlock, &NewBasic, sizeof(NewBasic), FileBasicInformation);
        }
        NtClose(Handle);
    }

    RtlInitUnicodeString(&Name, FileName);
    Status = SetupOpenEntry(Directory, &Name, DELETE, &Handle, &Basic, &Standard);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = SetupRenameEntry(Handle, Directory, ReplacedName, TRUE);
    NtClose(Handle);
    return Status;
}

NTSTATUS
SetupCopyFile(
    IN PCWSTR SourceFileName,
    IN PCWSTR DestinationFileName,
    IN BOOLEAN FailIfExists)
{
    NTSTATUS Status;
    UNICODE_STRING FileName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE FileHandleSource;
    HANDLE FileHandleDest;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_STANDARD_INFORMATION FileStandard;
    FILE_BASIC_INFORMATION FileBasic;
    ULONG RegionSize;
    HANDLE SourceFileSection;
    PVOID SourceFileMap = NULL;
    SIZE_T SourceSectionSize = 0;
    LARGE_INTEGER ByteOffset;

    RtlInitUnicodeString(&FileName, SourceFileName);
    InitializeObjectAttributes(&ObjectAttributes,
                               &FileName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);

    Status = NtOpenFile(&FileHandleSource,
                        GENERIC_READ,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ,
                        FILE_SEQUENTIAL_ONLY);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtOpenFile failed: %x, %wZ\n", Status, &FileName);
        goto done;
    }

    Status = NtQueryInformationFile(FileHandleSource,
                                    &IoStatusBlock,
                                    &FileStandard,
                                    sizeof(FILE_STANDARD_INFORMATION),
                                    FileStandardInformation);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtQueryInformationFile failed: %x\n", Status);
        goto closesrc;
    }

    Status = NtQueryInformationFile(FileHandleSource,
                                    &IoStatusBlock,
                                    &FileBasic,
                                    sizeof(FILE_BASIC_INFORMATION),
                                    FileBasicInformation);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtQueryInformationFile failed: %x\n", Status);
        goto closesrc;
    }

    Status = NtCreateSection(&SourceFileSection,
                             SECTION_MAP_READ,
                             NULL,
                             NULL,
                             PAGE_READONLY,
                             SEC_COMMIT,
                             FileHandleSource);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtCreateSection failed: %x, %S\n", Status, SourceFileName);
        goto closesrc;
    }

    Status = NtMapViewOfSection(SourceFileSection,
                                NtCurrentProcess(),
                                &SourceFileMap,
                                0,
                                0,
                                NULL,
                                &SourceSectionSize,
                                ViewUnmap,
                                0,
                                PAGE_READONLY);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtMapViewOfSection failed: %x, %S\n", Status, SourceFileName);
        goto closesrcsec;
    }

    RtlInitUnicodeString(&FileName, DestinationFileName);
    InitializeObjectAttributes(&ObjectAttributes,
                               &FileName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);

    Status = NtCreateFile(&FileHandleDest,
                          GENERIC_WRITE | SYNCHRONIZE,
                          &ObjectAttributes,
                          &IoStatusBlock,
                          NULL,
                          FileBasic.FileAttributes, // FILE_ATTRIBUTE_NORMAL,
                          0,
                          FailIfExists ? FILE_CREATE : FILE_OVERWRITE_IF,
                          FILE_NO_INTERMEDIATE_BUFFERING |
                          FILE_SEQUENTIAL_ONLY |
                          FILE_SYNCHRONOUS_IO_NONALERT,
                          NULL,
                          0);
    if (!NT_SUCCESS(Status))
    {
        /*
         * Open may have failed because the file to overwrite
         * is in readonly mode.
         */
        if (Status == STATUS_ACCESS_DENIED)
        {
            FILE_BASIC_INFORMATION FileBasicInfo;
            FILE_BASIC_INFORMATION OldBasicInfo = {0};

            /* Reattempt to open it with limited access */
            Status = NtCreateFile(&FileHandleDest,
                                  FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE,
                                  &ObjectAttributes,
                                  &IoStatusBlock,
                                  NULL,
                                  FILE_ATTRIBUTE_NORMAL,
                                  0,
                                  FILE_OPEN,
                                  FILE_NON_DIRECTORY_FILE |
                                  FILE_NO_INTERMEDIATE_BUFFERING |
                                  FILE_SEQUENTIAL_ONLY |
                                  FILE_SYNCHRONOUS_IO_NONALERT,
                                  NULL,
                                  0);
            /* Fail for real if we cannot open it that way */
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("NtCreateFile failed: %x, %wZ\n", Status, &FileName);
                goto unmapsrcsec;
            }

            NtQueryInformationFile(FileHandleDest, &IoStatusBlock, &OldBasicInfo,
                                   sizeof(OldBasicInfo), FileBasicInformation);

            /* Zero our basic info, just to set attributes */
            RtlZeroMemory(&FileBasicInfo, sizeof(FileBasicInfo));
            /* Reset attributes to normal, no read-only */
            FileBasicInfo.FileAttributes = FILE_ATTRIBUTE_NORMAL;
            /*
             * We basically don't care about whether it succeed:
             * if it didn't, later open will fail.
             */
            NtSetInformationFile(FileHandleDest, &IoStatusBlock, &FileBasicInfo,
                                 sizeof(FileBasicInfo), FileBasicInformation);

            /* Close file */
            NtClose(FileHandleDest);

            /* And re-attempt overwrite */
            Status = NtCreateFile(&FileHandleDest,
                                  GENERIC_WRITE | SYNCHRONIZE,
                                  &ObjectAttributes,
                                  &IoStatusBlock,
                                  NULL,
                                  FILE_ATTRIBUTE_NORMAL,
                                  0,
                                  FILE_OVERWRITE_IF,
                                  FILE_NO_INTERMEDIATE_BUFFERING |
                                  FILE_SEQUENTIAL_ONLY |
                                  FILE_SYNCHRONOUS_IO_NONALERT,
                                  NULL,
                                  0);

            /* The file stays: give it its attributes back */
            if (!NT_SUCCESS(Status) && OldBasicInfo.FileAttributes)
            {
                HANDLE OldFile;
                IO_STATUS_BLOCK OldIosb;

                if (NT_SUCCESS(NtOpenFile(&OldFile, FILE_WRITE_ATTRIBUTES | SYNCHRONIZE,
                                          &ObjectAttributes, &OldIosb,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE,
                                          FILE_SYNCHRONOUS_IO_NONALERT)))
                {
                    NtSetInformationFile(OldFile, &OldIosb, &OldBasicInfo, sizeof(OldBasicInfo),
                                         FileBasicInformation);
                    NtClose(OldFile);
                }
            }
        }

        /* We failed */
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("NtCreateFile failed: %x, %wZ\n", Status, &FileName);
            goto unmapsrcsec;
        }
    }

    RegionSize = (ULONG)PAGE_ROUND_UP(FileStandard.EndOfFile.u.LowPart);
    IoStatusBlock.Status = 0;
    ByteOffset.QuadPart = 0ULL;
    Status = NtWriteFile(FileHandleDest,
                         NULL,
                         NULL,
                         NULL,
                         &IoStatusBlock,
                         SourceFileMap,
                         RegionSize,
                         &ByteOffset,
                         NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtWriteFile failed: %x:%x, iosb: %p src: %p, size: %x\n",
                Status, IoStatusBlock.Status, &IoStatusBlock, SourceFileMap, RegionSize);
        goto closedest;
    }

    /* Copy file date/time from source file */
    Status = NtSetInformationFile(FileHandleDest,
                                  &IoStatusBlock,
                                  &FileBasic,
                                  sizeof(FILE_BASIC_INFORMATION),
                                  FileBasicInformation);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtSetInformationFile failed: %x\n", Status);
        goto closedest;
    }

    /* Shorten the file back to its real size after completing the write */
    Status = NtSetInformationFile(FileHandleDest,
                                  &IoStatusBlock,
                                  &FileStandard.EndOfFile,
                                  sizeof(FILE_END_OF_FILE_INFORMATION),
                                  FileEndOfFileInformation);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtSetInformationFile failed: %x\n", Status);
    }

closedest:
    NtClose(FileHandleDest);

unmapsrcsec:
    NtUnmapViewOfSection(NtCurrentProcess(), SourceFileMap);

closesrcsec:
    NtClose(SourceFileSection);

closesrc:
    NtClose(FileHandleSource);

done:
    return Status;
}

/*
 * Synchronized with its kernel32 counterpart, but we don't manage reparse points here.
 */
NTSTATUS
SetupMoveFile(
    IN PCWSTR ExistingFileName,
    IN PCWSTR NewFileName,
    IN ULONG Flags)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;
    OBJECT_ATTRIBUTES ObjectAttributes;
    PFILE_RENAME_INFORMATION RenameInfo;
    UNICODE_STRING NewPathU, ExistingPathU;
    HANDLE SourceHandle = NULL;
    BOOLEAN ReplaceIfExists;

    RtlInitUnicodeString(&ExistingPathU, ExistingFileName);
    RtlInitUnicodeString(&NewPathU, NewFileName);

    _SEH2_TRY
    {
        ReplaceIfExists = !!(Flags & MOVEFILE_REPLACE_EXISTING);

        /* Unless we manage a proper opening, we'll attempt to reopen without reparse support */
        InitializeObjectAttributes(&ObjectAttributes,
                                   &ExistingPathU,
                                   OBJ_CASE_INSENSITIVE,
                                   NULL,
                                   NULL);
        /* Attempt to open source file */
        Status = NtOpenFile(&SourceHandle,
                            FILE_READ_ATTRIBUTES | DELETE | SYNCHRONIZE,
                            &ObjectAttributes,
                            &IoStatusBlock,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            FILE_OPEN_FOR_BACKUP_INTENT | ((Flags & MOVEFILE_WRITE_THROUGH) ? FILE_WRITE_THROUGH : 0));
        if (!NT_SUCCESS(Status))
        {
            if (Status != STATUS_INVALID_PARAMETER)
            {
                _SEH2_LEAVE;
            }
        }

        /* At that point, we MUST have a source handle */
        ASSERT(SourceHandle);

        /* Allocate renaming buffer and fill it */
        RenameInfo = RtlAllocateHeap(RtlGetProcessHeap(), 0, NewPathU.Length + sizeof(FILE_RENAME_INFORMATION));
        if (RenameInfo == NULL)
        {
            Status = STATUS_NO_MEMORY;
            _SEH2_LEAVE;
        }

        RtlCopyMemory(&RenameInfo->FileName, NewPathU.Buffer, NewPathU.Length);
        RenameInfo->ReplaceIfExists = ReplaceIfExists;
        RenameInfo->RootDirectory = NULL;
        RenameInfo->FileNameLength = NewPathU.Length;

        /* Attempt to rename the file */
        Status = NtSetInformationFile(SourceHandle,
                                      &IoStatusBlock,
                                      RenameInfo,
                                      NewPathU.Length + sizeof(FILE_RENAME_INFORMATION),
                                      FileRenameInformation);
        RtlFreeHeap(RtlGetProcessHeap(), 0, RenameInfo);
        if (NT_SUCCESS(Status))
        {
            /* If it succeeded, all fine, quit */
            _SEH2_LEAVE;
        }
        /*
         * If we failed for any other reason than not the same device, fail.
         * If we failed because of different devices, only allow renaming
         * if user allowed copy.
         */
        if (Status != STATUS_NOT_SAME_DEVICE || !(Flags & MOVEFILE_COPY_ALLOWED))
        {
            /* ReactOS hack! To be removed once all FSD have proper renaming support
             * Just leave status to error and leave
             */
            if (Status == STATUS_NOT_IMPLEMENTED)
            {
                DPRINT1("Forcing copy, renaming not supported by FSD\n");
            }
            else
            {
                _SEH2_LEAVE;
            }
        }

        /* Close the source file */
        NtClose(SourceHandle);
        SourceHandle = NULL;

        /* Perform the file copy */
        Status = SetupCopyFile(ExistingFileName,
                               NewFileName,
                               !ReplaceIfExists);

        /* If it succeeded, delete the source file */
        if (NT_SUCCESS(Status))
        {
            /* Force-delete files even if read-only */
            SetupDeleteFile(ExistingFileName, TRUE);
        }
    }
    _SEH2_FINALLY
    {
        if (SourceHandle)
            NtClose(SourceHandle);
    }
    _SEH2_END;

    return Status;
}

NTSTATUS
ConcatPathsV(
    IN OUT PWSTR PathBuffer,
    IN SIZE_T cchPathSize,
    IN ULONG NumberOfPathComponents,
    IN va_list PathComponentsList)
{
    NTSTATUS Status = STATUS_SUCCESS;
    SIZE_T cchPathLen;
    PCWSTR PathComponent;

    if (cchPathSize < 1)
        return STATUS_SUCCESS;

    while (NumberOfPathComponents--)
    {
        PathComponent = va_arg(PathComponentsList, PCWSTR);
        if (!PathComponent)
            continue;

        cchPathLen = min(cchPathSize, wcslen(PathBuffer));
        if (cchPathLen >= cchPathSize)
            return STATUS_BUFFER_OVERFLOW;

        if (PathComponent[0] != OBJ_NAME_PATH_SEPARATOR &&
            cchPathLen > 0 && PathBuffer[cchPathLen-1] != OBJ_NAME_PATH_SEPARATOR)
        {
            /* PathComponent does not start with '\' and PathBuffer does not end with '\' */
            Status = RtlStringCchCatW(PathBuffer, cchPathSize, L"\\");
            if (!NT_SUCCESS(Status))
                return Status;
        }
        else if (PathComponent[0] == OBJ_NAME_PATH_SEPARATOR &&
                 cchPathLen > 0 && PathBuffer[cchPathLen-1] == OBJ_NAME_PATH_SEPARATOR)
        {
            /* PathComponent starts with '\' and PathBuffer ends with '\' */
            while (*PathComponent == OBJ_NAME_PATH_SEPARATOR)
                ++PathComponent; // Skip any backslash
        }
        Status = RtlStringCchCatW(PathBuffer, cchPathSize, PathComponent);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return Status;
}

NTSTATUS
CombinePathsV(
    OUT PWSTR PathBuffer,
    IN SIZE_T cchPathSize,
    IN ULONG NumberOfPathComponents,
    IN va_list PathComponentsList)
{
    if (cchPathSize < 1)
        return STATUS_SUCCESS;

    *PathBuffer = UNICODE_NULL;
    return ConcatPathsV(PathBuffer, cchPathSize,
                        NumberOfPathComponents,
                        PathComponentsList);
}

NTSTATUS
ConcatPaths(
    IN OUT PWSTR PathBuffer,
    IN SIZE_T cchPathSize,
    IN ULONG NumberOfPathComponents,
    IN /* PCWSTR */ ...)
{
    NTSTATUS Status;
    va_list PathComponentsList;

    if (cchPathSize < 1)
        return STATUS_SUCCESS;

    va_start(PathComponentsList, NumberOfPathComponents);
    Status = ConcatPathsV(PathBuffer, cchPathSize,
                          NumberOfPathComponents,
                          PathComponentsList);
    va_end(PathComponentsList);

    return Status;
}

NTSTATUS
CombinePaths(
    OUT PWSTR PathBuffer,
    IN SIZE_T cchPathSize,
    IN ULONG NumberOfPathComponents,
    IN /* PCWSTR */ ...)
{
    NTSTATUS Status;
    va_list PathComponentsList;

    if (cchPathSize < 1)
        return STATUS_SUCCESS;

    *PathBuffer = UNICODE_NULL;

    va_start(PathComponentsList, NumberOfPathComponents);
    Status = CombinePathsV(PathBuffer, cchPathSize,
                           NumberOfPathComponents,
                           PathComponentsList);
    va_end(PathComponentsList);

    return Status;
}

BOOLEAN
DoesPathExist_UStr(
    _In_opt_ HANDLE RootDirectory,
    _In_ PCUNICODE_STRING PathName,
    _In_ BOOLEAN IsDirectory)
{
    NTSTATUS Status;
    HANDLE FileHandle;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;

    InitializeObjectAttributes(&ObjectAttributes,
                               (PUNICODE_STRING)PathName,
                               OBJ_CASE_INSENSITIVE,
                               RootDirectory,
                               NULL);

    Status = NtOpenFile(&FileHandle,
                        IsDirectory ? (FILE_LIST_DIRECTORY | SYNCHRONIZE)
                                    :  FILE_GENERIC_READ, // Contains SYNCHRONIZE
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT |
                            (IsDirectory ? FILE_DIRECTORY_FILE
                                         : FILE_NON_DIRECTORY_FILE));
    if (NT_SUCCESS(Status))
    {
        NtClose(FileHandle);
    }
    else
    {
        DPRINT("Failed to open %s '%wZ', Status 0x%08lx\n",
               IsDirectory ? "directory" : "file",
               PathName, Status);
    }

    return NT_SUCCESS(Status);
}

BOOLEAN
DoesPathExist(
    _In_opt_ HANDLE RootDirectory,
    _In_ PCWSTR PathName,
    _In_ BOOLEAN IsDirectory)
{
    UNICODE_STRING PathNameU;
    RtlInitUnicodeString(&PathNameU, PathName);
    return DoesPathExist_UStr(RootDirectory, &PathNameU, IsDirectory);
}

// FIXME: DEPRECATED! HACKish function that needs to be deprecated!
BOOLEAN
DoesFileExist_2(
    IN PCWSTR PathName OPTIONAL,
    IN PCWSTR FileName)
{
    WCHAR FullName[MAX_PATH];
    CombinePaths(FullName, ARRAYSIZE(FullName), 2, PathName, FileName);
    return DoesFileExist(NULL, FullName);
}

/*
 * The format of NtPath should be:
 *    \Device\HarddiskXXX\PartitionYYY[\path] ,
 * where XXX and YYY respectively represent the hard disk and partition numbers,
 * and [\path] represent an optional path (separated by '\\').
 *
 * If a NT path of such a form is correctly parsed, the function returns respectively:
 * - in pDiskNumber: the hard disk number XXX,
 * - in pPartNumber: the partition number YYY,
 * - in PathComponent: pointer value (inside NtPath) to the beginning of \path.
 *
 * NOTE: The function does not accept leading whitespace.
 */
BOOLEAN
NtPathToDiskPartComponents(
    IN PCWSTR NtPath,
    OUT PULONG pDiskNumber,
    OUT PULONG pPartNumber,
    OUT PCWSTR* PathComponent OPTIONAL)
{
    ULONG DiskNumber, PartNumber;
    PCWSTR Path;

    *pDiskNumber = 0;
    *pPartNumber = 0;
    if (PathComponent) *PathComponent = NULL;

    Path = NtPath;

    if (_wcsnicmp(Path, L"\\Device\\Harddisk", 16) != 0)
    {
        /* The NT path doesn't start with the prefix string, thus it cannot be a hard disk device path */
        DPRINT1("'%S' : Not a possible hard disk device.\n", NtPath);
        return FALSE;
    }

    Path += 16;

    /* A number must be present now */
    if (!iswdigit(*Path))
    {
        DPRINT1("'%S' : expected a number! Not a regular hard disk device.\n", Path);
        return FALSE;
    }
    DiskNumber = wcstoul(Path, (PWSTR*)&Path, 10);

    /* Either NULL termination, or a path separator must be present now */
    if (*Path && *Path != OBJ_NAME_PATH_SEPARATOR)
    {
        DPRINT1("'%S' : expected a path separator!\n", Path);
        return FALSE;
    }

    if (!*Path)
    {
        DPRINT1("The path only specified a hard disk (and nothing else, like a partition...), so we stop there.\n");
        goto Quit;
    }

    /* Here, *Path == L'\\' */

    if (_wcsnicmp(Path, L"\\Partition", 10) != 0)
    {
        /* Actually, \Partition is optional so, if we don't have it, we still return success. Or should we? */
        DPRINT1("'%S' : unexpected format!\n", NtPath);
        goto Quit;
    }

    Path += 10;

    /* A number must be present now */
    if (!iswdigit(*Path))
    {
        /* If we don't have a number it means this part of path is actually not a partition specifier, so we shouldn't fail either. Or should we? */
        DPRINT1("'%S' : expected a number!\n", Path);
        goto Quit;
    }
    PartNumber = wcstoul(Path, (PWSTR*)&Path, 10);

    /* Either NULL termination, or a path separator must be present now */
    if (*Path && *Path != OBJ_NAME_PATH_SEPARATOR)
    {
        /* We shouldn't fail here because it just means this part of path is actually not a partition specifier. Or should we? */
        DPRINT1("'%S' : expected a path separator!\n", Path);
        goto Quit;
    }

    /* OK, here we really have a partition specifier: return its number */
    *pPartNumber = PartNumber;

Quit:
    /* Return the disk number */
    *pDiskNumber = DiskNumber;

    /* Return the path component also, if the user wants it */
    if (PathComponent) *PathComponent = Path;

    return TRUE;
}

/**
 * @brief
 * Opens and maps a file in memory.
 *
 * @param[in]   RootDirectory
 * @param[in]   PathNameToFile
 * Path to the file, either in absolute form, or relative to the opened
 * root directory given by the RootDirectory handle.
 *
 * @param[out]  FileHandle
 * An optional pointer to a variable receiving a handle to the opened file.
 * If NULL, the underlying file handle is closed.
 *
 * @param[out]  FileSize
 * An optional pointer to a variable receiving the size of the opened file.
 *
 * @param[out]  SectionHandle
 * A pointer to a variable receiving a handle to a section mapping the file.
 *
 * @param[out]  BaseAddress
 * A pointer to a variable receiving the address where the file is mapped.
 *
 * @param[in]   ReadWriteAccess
 * A boolean variable specifying whether to map the file for read and write
 * access (TRUE), or read-only access (FALSE).
 *
 * @return
 * STATUS_SUCCESS in case of success, or a status code in case of error.
 **/
NTSTATUS
OpenAndMapFile(
    _In_opt_ HANDLE RootDirectory,
    _In_ PCWSTR PathNameToFile,
    _Out_opt_ PHANDLE FileHandle,
    _Out_opt_ PULONG FileSize,
    _Out_ PHANDLE SectionHandle,
    _Out_ PVOID* BaseAddress,
    _In_ BOOLEAN ReadWriteAccess)
{
    NTSTATUS Status;
    UNICODE_STRING FileName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE LocalFileHandle;

    /* Open the file */
    RtlInitUnicodeString(&FileName, PathNameToFile);
    InitializeObjectAttributes(&ObjectAttributes,
                               &FileName,
                               OBJ_CASE_INSENSITIVE,
                               RootDirectory,
                               NULL);

    if (FileHandle) *FileHandle = NULL;
    Status = NtOpenFile(&LocalFileHandle,
                        FILE_GENERIC_READ | // Contains SYNCHRONIZE
                            (ReadWriteAccess ? FILE_GENERIC_WRITE : 0),
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to open file '%wZ' (Status 0x%08lx)\n", &FileName, Status);
        return Status;
    }

    if (FileSize)
    {
        /* Query the file size */
        FILE_STANDARD_INFORMATION FileInfo;
        Status = NtQueryInformationFile(LocalFileHandle,
                                        &IoStatusBlock,
                                        &FileInfo,
                                        sizeof(FileInfo),
                                        FileStandardInformation);
        if (!NT_SUCCESS(Status))
        {
            DPRINT("NtQueryInformationFile() failed (Status 0x%08lx)\n", Status);
            goto Quit;
        }

        if (FileInfo.EndOfFile.HighPart != 0)
            DPRINT1("WARNING!! The file '%wZ' is too large!\n", &FileName);

        *FileSize = FileInfo.EndOfFile.LowPart;
        DPRINT("File size: %lu\n", *FileSize);
    }

    /* Map the whole file into memory */
    Status = MapFile(LocalFileHandle,
                     SectionHandle,
                     BaseAddress,
                     ReadWriteAccess);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to map file '%wZ' (Status 0x%08lx)\n", &FileName, Status);
        goto Quit;
    }

Quit:
    /* If we succeeded, return the opened file handle if needed.
     * If we failed or the caller does not need the handle, close it now. */
    if (NT_SUCCESS(Status) && FileHandle)
        *FileHandle = LocalFileHandle;
    else
        NtClose(LocalFileHandle);

    return Status;
}

/**
 * @brief
 * Maps an opened file in memory.
 *
 * @param[in]   FileHandle
 * A handle to an opened file to map.
 *
 * @param[out]  SectionHandle
 * A pointer to a variable receiving a handle to a section mapping the file.
 *
 * @param[out]  BaseAddress
 * A pointer to a variable receiving the address where the file is mapped.
 *
 * @param[in]   ReadWriteAccess
 * A boolean variable specifying whether to map the file for read and write
 * access (TRUE), or read-only access (FALSE).
 *
 * @return
 * STATUS_SUCCESS in case of success, or a status code in case of error.
 **/
NTSTATUS
MapFile(
    _In_ HANDLE FileHandle,
    _Out_ PHANDLE SectionHandle,
    _Out_ PVOID* BaseAddress,
    _In_ BOOLEAN ReadWriteAccess)
{
    NTSTATUS Status;
    ULONG SectionPageProtection;
    SIZE_T ViewSize;
    PVOID ViewBase;

    SectionPageProtection = (ReadWriteAccess ? PAGE_READWRITE : PAGE_READONLY);

    /* Create the section */
    *SectionHandle = NULL;
    Status = NtCreateSection(SectionHandle,
                             STANDARD_RIGHTS_REQUIRED | SECTION_QUERY |
                             SECTION_MAP_READ |
                                (ReadWriteAccess ? SECTION_MAP_WRITE : 0),
                             NULL,
                             NULL,
                             SectionPageProtection,
                             SEC_COMMIT /* | SEC_IMAGE (_NO_EXECUTE) */,
                             FileHandle);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to create a memory section for file 0x%p (Status 0x%08lx)\n",
                FileHandle, Status);
        return Status;
    }

    /* Map the section */
    ViewSize = 0;
    ViewBase = NULL;
    Status = NtMapViewOfSection(*SectionHandle,
                                NtCurrentProcess(),
                                &ViewBase,
                                0, 0,
                                NULL,
                                &ViewSize,
                                ViewShare,
                                0,
                                SectionPageProtection);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to map a view for file 0x%p (Status 0x%08lx)\n",
                FileHandle, Status);
        NtClose(*SectionHandle);
        *SectionHandle = NULL;
        return Status;
    }

    *BaseAddress = ViewBase;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Unmaps a mapped file by section.
 *
 * @param[in]   SectionHandle
 * The handle to the section mapping the file.
 *
 * @param[in]   BaseAddress
 * The base address where the file is mapped.
 *
 * @return
 * TRUE if the file was successfully unmapped; FALSE if an error occurred.
 **/
BOOLEAN
UnMapFile(
    _In_ HANDLE SectionHandle,
    _In_ PVOID BaseAddress)
{
    NTSTATUS Status;
    BOOLEAN Success = TRUE;

    Status = NtUnmapViewOfSection(NtCurrentProcess(), BaseAddress);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtUnmapViewOfSection(0x%p) failed (Status 0x%08lx)\n",
                BaseAddress, Status);
        Success = FALSE;
    }
    Status = NtClose(SectionHandle);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtClose(0x%p) failed (Status 0x%08lx)\n",
                SectionHandle, Status);
        Success = FALSE;
    }

    return Success;
}

static UCHAR
GetWin32DriveTypeOfDriveNumber(
    _In_ USHORT DriveNumber)
{
    PROCESS_DEVICEMAP_INFORMATION DeviceMap;
    NTSTATUS Status;

    Status = NtQueryInformationProcess(NtCurrentProcess(),
                                       ProcessDeviceMap,
                                       &DeviceMap.Query,
                                       sizeof(DeviceMap.Query),
                                       NULL);
    if (NT_SUCCESS(Status) && (DeviceMap.Query.DriveMap & (1 << DriveNumber)) != 0)
    {
        UCHAR Type = DeviceMap.Query.DriveType[DriveNumber];
        if (Type <= DRIVE_RAMDISK)
            return Type;
    }
    return DRIVE_UNKNOWN;
}

UCHAR
GetNtDevicePathOfDriveNumber(
    _In_ USHORT DriveNumber,
    _Out_ PUNICODE_STRING DevicePath)
{
    WCHAR szDosDevPath[] = {'\\','?','?','\\', 'A'+DriveNumber,':', UNICODE_NULL};
    UCHAR Type;
    ULONG (WINAPI *pfnQueryDosDeviceW)(PCWSTR, PWSTR, ULONG) = NULL;
    HANDLE hKernel32;
    HANDLE DeviceHandle;
    UNICODE_STRING String;
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;

    /* Retrieve the drive type; if we fail, bail out early */
    Type = GetWin32DriveTypeOfDriveNumber(DriveNumber);
    if (Type <= DRIVE_NO_ROOT_DIR)
        return Type;

    /* Lookup the drive. Use Win32 directly if available so we match UAC, etc. */
    RtlInitUnicodeString(&String, L"kernel32");
    Status = LdrGetDllHandle(NULL, NULL, &String, &hKernel32);
    if (NT_SUCCESS(Status))
    {
        ANSI_STRING AnsiString = RTL_CONSTANT_STRING("QueryDosDeviceW");
        Status = LdrGetProcedureAddress(hKernel32, &AnsiString, 0, (PVOID*)&pfnQueryDosDeviceW);
    }
    if (NT_SUCCESS(Status))
    {
        /* "+ 4" to start at the drive letter itself */
        ULONG cch = pfnQueryDosDeviceW(szDosDevPath + 4, DevicePath->Buffer,
                                       DevicePath->MaximumLength / sizeof(WCHAR));
        if (cch)
        {
            DevicePath->Length = (cch - 1) * sizeof(WCHAR);
            return Type;
        }
    }

    /* Retrieve the DOS device symlink target */
    RtlInitUnicodeString(&String, szDosDevPath);
    InitializeObjectAttributes(&ObjectAttributes, &String, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenSymbolicLinkObject(&DeviceHandle, SYMBOLIC_LINK_QUERY, &ObjectAttributes);
    if (NT_SUCCESS(Status))
    {
        ULONG ReturnLength;
        Status = NtQuerySymbolicLinkObject(DeviceHandle, DevicePath, &ReturnLength);
        NtClose(DeviceHandle);
    }

    /* Return the drive type if success, or unknown if failure */
    return (NT_SUCCESS(Status) ? Type : DRIVE_UNKNOWN);
}

NTSTATUS
SetupSetFileAttributes(
    _In_ PCWSTR Path,
    _In_ ULONG FileAttributes)
{
    UNICODE_STRING FileName;
    FILE_BASIC_INFORMATION FileBasicInfo;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE FileHandle;
    NTSTATUS Status;

    RtlInitUnicodeString(&FileName, Path);
    InitializeObjectAttributes(&ObjectAttributes, &FileName,
                               OBJ_CASE_INSENSITIVE, NULL, NULL);

    Status = NtOpenFile(&FileHandle,
                        FILE_WRITE_ATTRIBUTES | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ,
                        FILE_NO_INTERMEDIATE_BUFFERING | FILE_SEQUENTIAL_ONLY |
                            FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&FileBasicInfo, sizeof(FileBasicInfo));
    FileBasicInfo.FileAttributes = FileAttributes;

    Status = NtSetInformationFile(FileHandle, &IoStatusBlock, &FileBasicInfo,
                                  sizeof(FileBasicInfo), FileBasicInformation);

    NtClose(FileHandle);
    return Status;
}

/* EOF */
