/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS system libraries
 * FILE:            dll/win32/kernel32/client/file/move.c
 * PURPOSE:         Directory functions
 * PROGRAMMER:      Ariadne ( ariadne@xs4all.nl)
 *                  Gerhard W. Gruber (sparhawk_at_gmx.at)
 *                  Dmitry Philippov (shedon@mail.ru)
 *                  Pierre Schweitzer (pierre@reactos.org)
 */

/* INCLUDES *****************************************************************/

#include <k32.h>
#include <malloc.h>

#define NDEBUG
#include <debug.h>
DEBUG_CHANNEL(kernel32file);

/* GLOBALS *****************************************************************/

/* DEFINES *****************************************************************/
typedef struct _COPY_PROGRESS_CONTEXT
{
    ULONG Flags;
    LPPROGRESS_ROUTINE UserRoutine;
    LPVOID UserData;
} COPY_PROGRESS_CONTEXT, *PCOPY_PROGRESS_CONTEXT;

/* FUNCTIONS ****************************************************************/

/**
 * @brief
 * Adds an entry in the "PendingFileRenameOperations" registry value, that is
 * parsed at boot-time by SMSS.EXE to check whether there are some files to be
 * renamed/moved or deleted.
 *
 * @param[in]   ExistingPath
 * Full NT path to the file to rename/move or delete.
 *
 * @param[in]   NewPath
 * Full NT path to the moved/renamed file; or an empty string if the file is
 * to be deleted.
 *
 * @param[in]   KeyId
 * Selects an alternate "PendingFileRenameOperationsXXX" registry value.
 *
 * @param[in]   CreateIfNotFound
 * TRUE if the file needs to be created if it does not already exist,
 * FALSE if not.
 *
 * @remark
 * If both ExistingPath and NewPath strings are non-empty, the file is moved,
 * otherwise it is deleted.
 *
 * @note
 * The registry value is a list of NULL-terminated strings, which is itself
 * terminated with an empty NULL-terminated string (single 0-byte).
 * When a new entry is added, if NewPath is empty, then the second entry is
 * simply a single NULL. Otherwise the second file path goes there.
 * Each path is in NT format (e.g. path prepended with \??\) and the second
 * file path gets also a '!' as the first character if MOVEFILE_REPLACE_EXISTING
 * is specified.
 *
 * Examples:
 *
 * \??\D:\test\file1[0]
 * !\??\D:\test\file1_renamed[0]
 * \??\D:\test\delete[0]
 * [0]                        <- file is to be deleted, second string empty
 * \??\D:\test\file2[0]
 * !\??\D:\test\file2_renamed[0]
 * [0]                        <- indicates end of strings
 *
 * or:
 *
 * \??\D:\test\file1[0]
 * !\??\D:\test\file1_renamed[0]
 * \??\D:\test\delete[0]
 * [0]                        <- file is to be deleted, second string empty
 * [0]                        <- indicates end of strings
 *
 * @implemented
 **/
NTSTATUS
WINAPI
BasepMoveFileDelayed(
    _In_ PUNICODE_STRING ExistingPath,
    _In_ PUNICODE_STRING NewPath,
    _In_ INT KeyId,
    _In_ BOOL CreateIfNotFound)
{
#define STRING_LENGTH 0x400
    NTSTATUS Status;
    HANDLE KeyHandle;
    PVOID Buffer, BufferBegin;
    OBJECT_ATTRIBUTES ObjectAttributes;
    PWSTR PendingOperations, BufferWrite;
    ULONG DataSize, BufferLength, StringLength = STRING_LENGTH;
    UNICODE_STRING SessionManagerString, PendingOperationsString;
    /* +6 because a INT shouldn't take more than 6 chars. Especially given the call path */
    WCHAR PendingOperationsBuffer[sizeof(L"PendingFileRenameOperations") / sizeof(WCHAR) + 6];

    RtlInitUnicodeString(&SessionManagerString,
                         L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Session Manager");

    /* Select appropriate key for adding our file */
    if (KeyId == 1)
    {
        PendingOperations = L"PendingFileRenameOperations";
    }
    else
    {
        RtlStringCbPrintfW(PendingOperationsBuffer,
                           sizeof(PendingOperationsBuffer),
                           L"PendingFileRenameOperations%d", KeyId);
        PendingOperations = PendingOperationsBuffer;
    }
    RtlInitUnicodeString(&PendingOperationsString, PendingOperations);

    InitializeObjectAttributes(&ObjectAttributes,
                               &SessionManagerString,
                               OBJ_OPENIF | OBJ_CASE_INSENSITIVE,
                               NULL, NULL);

    /* Open parent key */
    Status = NtCreateKey(&KeyHandle,
                         GENERIC_READ | GENERIC_WRITE,
                         &ObjectAttributes, 0, NULL,
                         REG_OPTION_NON_VOLATILE, NULL);
    if (Status == STATUS_ACCESS_DENIED)
    {
        Status = NtCreateKey(&KeyHandle,
                             GENERIC_READ | GENERIC_WRITE,
                             &ObjectAttributes, 0, NULL,
                             REG_OPTION_BACKUP_RESTORE, NULL);
    }

    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    /* Reserve enough to read previous string + to append ours with required null chars */
    BufferLength = NewPath->Length + ExistingPath->Length + STRING_LENGTH + 3 * sizeof(UNICODE_NULL);

    while (TRUE)
    {
        /* Allocate output buffer */
        Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, BufferLength);
        if (Buffer == NULL)
        {
            NtClose(KeyHandle);
            return STATUS_NO_MEMORY;
        }

        Status = NtQueryValueKey(KeyHandle,
                                 &PendingOperationsString,
                                 KeyValuePartialInformation,
                                 Buffer, StringLength, &DataSize);
        if (Status != STATUS_BUFFER_OVERFLOW)
        {
            break;
        }

        /* If buffer was too small, reallocate one which is big enough */
        StringLength = DataSize;
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
        BufferLength = ExistingPath->Length + StringLength + NewPath->Length + 3 * sizeof(UNICODE_NULL);
        /* Check we didn't overflow */
        if (BufferLength < StringLength)
        {
            NtClose(KeyHandle);
            return STATUS_BUFFER_TOO_SMALL;
        }
    }

    /* Check if it existed; if not, create only IF asked to */
    if (!NT_SUCCESS(Status) && (Status != STATUS_OBJECT_NAME_NOT_FOUND || !CreateIfNotFound))
    {
        NtClose(KeyHandle);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
        return Status;
    }

    if (!NT_SUCCESS(Status))
    {
        /* We didn't find any: we create, so use complete buffer */
        BufferBegin = Buffer;
        BufferWrite = Buffer;
    }
    else
    {
        PKEY_VALUE_PARTIAL_INFORMATION PartialInfo = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;

        /* Get data, the buffer beginning, and where data should be appended
         * (minus NULL char: this is REG_MULTI_SZ, it already includes double
         * termination, but we keep only one). */
        BufferBegin = PartialInfo->Data;
        BufferWrite = (PWSTR)((ULONG_PTR)PartialInfo->Data + PartialInfo->DataLength - sizeof(UNICODE_NULL));
    }

    /* First copy existing */
    RtlCopyMemory(BufferWrite, ExistingPath->Buffer, ExistingPath->Length);
    BufferWrite += ExistingPath->Length / sizeof(WCHAR);
    /* And append null char */
    *BufferWrite = UNICODE_NULL;
    ++BufferWrite;
    /* Append destination */
    RtlCopyMemory(BufferWrite, NewPath->Buffer, NewPath->Length);
    BufferWrite += NewPath->Length / sizeof(WCHAR);
    /* And append two null char (end of string) */
    *BufferWrite = UNICODE_NULL;
    ++BufferWrite;
    *BufferWrite = UNICODE_NULL;

    /* Set new value */
    Status = NtSetValueKey(KeyHandle,
                           &PendingOperationsString,
                           0, REG_MULTI_SZ, BufferBegin,
                           (ULONG_PTR)BufferWrite - (ULONG_PTR)BufferBegin + sizeof(WCHAR));

    NtClose(KeyHandle);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);

    return Status;
}


/*
 * @implemented
 */
DWORD
WINAPI
BasepGetComputerNameFromNtPath(IN PUNICODE_STRING NewPath,
                               IN HANDLE NewHandle,
                               OUT PWSTR ComputerName,
                               IN OUT PULONG ComputerNameLength)
{
    BOOL Query = FALSE;
    WCHAR Letter;
    PWSTR AbsolutePath, EndOfName;
    USHORT AbsolutePathLength, NameLength;
    WCHAR TargetDevice[MAX_PATH + 1];
    WCHAR DeviceName[] = {'A', ':', '\0'}; /* Init to something, will be set later */
    UNICODE_STRING UncString = RTL_CONSTANT_STRING(L"\\??\\UNC\\");
    UNICODE_STRING GlobalString = RTL_CONSTANT_STRING(L"\\??\\");

    DPRINT("BasepGetComputerNameFromNtPath(%wZ, %p, %p, %lu)\n",
           NewPath, NewHandle, ComputerName, ComputerNameLength);

    /* If it's an UNC path */
    if (RtlPrefixUnicodeString(&UncString, NewPath, TRUE))
    {
        /* Check for broken caller */
        if (NewPath->Length <= UncString.Length)
        {
            return ERROR_BAD_PATHNAME;
        }

        /* Skip UNC prefix */
        AbsolutePath = &NewPath->Buffer[UncString.Length / sizeof(WCHAR)];
        AbsolutePathLength = NewPath->Length - UncString.Length;

        /* And query DFS */
        Query = TRUE;
    }
    /* Otherwise, we have to be in global (NT path!), with drive letter */
    else if (RtlPrefixUnicodeString(&GlobalString, NewPath, TRUE) && NewPath->Buffer[5] == ':')
    {
        /* Path is like that: \??\C:\Complete Path\To File.ext */
        /* Get the letter and upcase it if required */
        Letter = NewPath->Buffer[4];
        if (Letter >= 'a' && Letter <= 'z')
        {
            Letter -= ('a' - 'A');
        }
        DeviceName[0] = Letter;

        /* Query the associated DOS device */
        if (!QueryDosDeviceW(DeviceName, TargetDevice, ARRAYSIZE(TargetDevice)))
        {
            return GetLastError();
        }

        /* If that's a network share */
        if (TargetDevice == wcsstr(TargetDevice, L"\\Device\\LanmanRedirector\\;"))
        {
            /* Path is like that: \Device\LanmanRedirector\;C:0000000000000000\Complete Path\To File.ext */
            /* Check we have the correct drive letter */
            if (TargetDevice[26] == DeviceName[0] &&
                TargetDevice[27] == ':')
            {
                /* Check for the path begin, computer name is before */
                PWSTR Path = wcschr(&TargetDevice[28], L'\\');
                if (Path == NULL)
                {
                    return ERROR_BAD_PATHNAME;
                }

                AbsolutePath = Path + 1;
                AbsolutePathLength = sizeof(WCHAR) * (ARRAYSIZE(TargetDevice) - (AbsolutePath - TargetDevice));
            }
            else
            {
                return ERROR_BAD_PATHNAME;
            }
        }
        /* If it's a local device */
        else if (TargetDevice == wcsstr(TargetDevice, L"\\Device\\Harddisk")
                 || TargetDevice == wcsstr(TargetDevice, L"\\Device\\CdRom")
                 || TargetDevice == wcsstr(TargetDevice, L"\\Device\\Floppy"))
        {
            /* Just query the computer name */
            if (!GetComputerNameW(ComputerName, ComputerNameLength))
            {
                return GetLastError();
            }

            return ERROR_SUCCESS;
        }
        /* If it's a DFS share */
        else if (TargetDevice == wcsstr(TargetDevice, L"\\Device\\WinDfs\\"))
        {
            /* Obviously, query DFS */
            Query = TRUE;
        }
        else
        {
            return ERROR_BAD_PATHNAME;
        }
    }
    else
    {
        return ERROR_BAD_PATHNAME;
    }

    /* Query DFS, currently not implemented - shouldn't be missing in ReactOS yet ;-) */
    if (Query)
    {
        UNIMPLEMENTED_DBGBREAK("Querying DFS not implemented!\n");
        AbsolutePath = NULL;
        AbsolutePathLength = 0;
    }

    /* Now, properly extract the computer name from the full path */
    EndOfName = AbsolutePath;
    if (AbsolutePathLength)
    {
        for (NameLength = 0; NameLength < AbsolutePathLength; NameLength += sizeof(WCHAR))
        {
            /* Look for the next \, it will be the end of computer name */
            if (EndOfName[0] == L'\\')
            {
                break;
            }
            /* Computer name cannot contain ., if we get to that point, something went wrong... */
            else if (EndOfName[0] == L'.')
            {
                return ERROR_BAD_PATHNAME;
            }

            ++EndOfName;
        }
    }

    NameLength = EndOfName - AbsolutePath;
    /* Check we didn't overflow and that our computer name isn't ill-formed */
    if (NameLength >= AbsolutePathLength || NameLength >= MAX_COMPUTERNAME_LENGTH * sizeof(WCHAR))
    {
        return ERROR_BAD_PATHNAME;
    }

    /* Check we can fit */
    if (NameLength + sizeof(UNICODE_NULL) > *ComputerNameLength * sizeof(WCHAR))
    {
        return ERROR_BUFFER_OVERFLOW;
    }

    /* Write, zero and done! */
    RtlCopyMemory(ComputerName, AbsolutePath, NameLength);
    *ComputerNameLength = NameLength / sizeof(WCHAR);
    ComputerName[NameLength / sizeof(WCHAR)] = UNICODE_NULL;

    return ERROR_SUCCESS;
}


/*
 * @implemented
 */
NTSTATUS
WINAPI
BasepNotifyTrackingService(IN OUT PHANDLE ExistingHandle,
                           IN POBJECT_ATTRIBUTES ObjectAttributes,
                           IN HANDLE NewHandle,
                           IN PUNICODE_STRING NewPath)
{
    NTSTATUS Status;
    ULONG ComputerNameLength, FileAttributes;
    WCHAR ComputerName[MAX_COMPUTERNAME_LENGTH + 1];
    OEM_STRING ComputerNameStringA;
    CHAR ComputerNameStringBuffer[MAX_PATH + 1];
    UNICODE_STRING ComputerNameStringW;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_BASIC_INFORMATION FileBasicInfo;
    HANDLE hFullWrite;
    struct
    {
        FILE_TRACKING_INFORMATION;
        CHAR Buffer[(MAX_COMPUTERNAME_LENGTH + 1) * sizeof(WCHAR)];
    } FileTrackingInfo;

    DPRINT("BasepNotifyTrackingService(%p, %p, %p, %wZ)\n",
           *ExistingHandle, ObjectAttributes, NewHandle, NewPath);

    Status = STATUS_SUCCESS;
    ComputerNameLength = ARRAYSIZE(ComputerName);

    /* Attempt to get computer name of target handle */
    if (BasepGetComputerNameFromNtPath(NewPath, NewHandle, ComputerName, &ComputerNameLength))
    {
        /* If we failed to get it, we will just notify with the handle */
        FileTrackingInfo.ObjectInformationLength = 0;
    }
    else
    {
        /* Convert the retrieved computer name to ANSI and attach it to the notification */
        RtlInitEmptyAnsiString(&ComputerNameStringA,
                               ComputerNameStringBuffer,
                               sizeof(ComputerNameStringBuffer));

        RtlInitUnicodeString(&ComputerNameStringW, ComputerName);
        Status = RtlUnicodeStringToOemString(&ComputerNameStringA, &ComputerNameStringW, FALSE);
        if (!NT_SUCCESS(Status))
        {
            return Status;
        }

        RtlCopyMemory(FileTrackingInfo.ObjectInformation, ComputerNameStringA.Buffer, ComputerNameStringA.Length);
        FileTrackingInfo.ObjectInformation[ComputerNameStringA.Length] = ANSI_NULL;
        FileTrackingInfo.ObjectInformationLength = ComputerNameStringA.Length + 1;
    }

    /* Attach the handle we moved */
    FileTrackingInfo.DestinationFile = NewHandle;

    /* Final, notify */
    Status = NtSetInformationFile(*ExistingHandle,
                                  &IoStatusBlock,
                                  &FileTrackingInfo,
                                  sizeof(FileTrackingInfo),
                                  FileTrackingInformation);
    if (Status != STATUS_ACCESS_DENIED)
    {
        return Status;
    }

    /* If we get here, we got access denied error, this comes from a
     * read-only flag. So, close the file, in order to reopen it with enough
     * rights to remove said flag and reattempt notification.
     */
    CloseHandle(*ExistingHandle);

    /* Reopen it, to be able to change the destination file attributes */
    Status = NtOpenFile(ExistingHandle,
                        SYNCHRONIZE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                        ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
    {
        *ExistingHandle = INVALID_HANDLE_VALUE;
        return Status;
    }

    /* Get the file attributes */
    Status = NtQueryInformationFile(*ExistingHandle,
                                    &IoStatusBlock,
                                    &FileBasicInfo,
                                    sizeof(FileBasicInfo),
                                    FileBasicInformation);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    /* Get rid of the read only flag */
    FileAttributes = FileBasicInfo.FileAttributes & ~FILE_ATTRIBUTE_READONLY;
    RtlZeroMemory(&FileBasicInfo, sizeof(FileBasicInfo));
    FileBasicInfo.FileAttributes = FileAttributes;

    /* Attempt... */
    Status = NtSetInformationFile(*ExistingHandle,
                                  &IoStatusBlock,
                                  &FileBasicInfo,
                                  sizeof(FileBasicInfo),
                                  FileBasicInformation);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    /* Now, reopen with maximum accesses to notify */
    Status = NtOpenFile(&hFullWrite,
                        GENERIC_WRITE | SYNCHRONIZE,
                        ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (NT_SUCCESS(Status))
    {
        NtClose(*ExistingHandle);
        *ExistingHandle = hFullWrite;

        /* Full success, notify! */
        Status = NtSetInformationFile(*ExistingHandle,
                                      &IoStatusBlock,
                                      &FileTrackingInfo,
                                      sizeof(FileTrackingInfo),
                                      FileTrackingInformation);
    }

    /* If opening with full access failed or if notify failed, restore read-only */
    if (!NT_SUCCESS(Status))
    {
        FileBasicInfo.FileAttributes |= FILE_ATTRIBUTE_READONLY;

        Status = NtSetInformationFile(*ExistingHandle,
                                      &IoStatusBlock,
                                      &FileBasicInfo,
                                      sizeof(FileBasicInfo),
                                      FileBasicInformation);
    }

    /* We're done */
    return Status;
}


/*
 * @implemented
 */
NTSTATUS
WINAPI
BasepOpenFileForMove(IN LPCWSTR File,
                     OUT PUNICODE_STRING RelativeNtName,
                     OUT LPWSTR * NtName,
                     OUT PHANDLE FileHandle,
                     OUT POBJECT_ATTRIBUTES ObjectAttributes,
                     IN ACCESS_MASK DesiredAccess,
                     IN ULONG ShareAccess,
                     IN ULONG OpenOptions)
{
    RTL_RELATIVE_NAME_U RelativeName;
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_ATTRIBUTE_TAG_INFORMATION TagInfo;
    ULONG IntShareAccess;
    BOOLEAN HasRelative = FALSE;

    _SEH2_TRY
    {
        /* Zero output */
        RtlInitEmptyUnicodeString(RelativeNtName, NULL, 0);
        *NtName = NULL;

        if (!RtlDosPathNameToRelativeNtPathName_U(File, RelativeNtName, NULL, &RelativeName))
        {
            Status = STATUS_OBJECT_PATH_NOT_FOUND;
            _SEH2_LEAVE;
        }

        HasRelative = TRUE;
        *NtName = RelativeNtName->Buffer;

        if (RelativeName.RelativeName.Length)
        {
            RelativeNtName->Length = RelativeName.RelativeName.Length;
            RelativeNtName->MaximumLength = RelativeName.RelativeName.MaximumLength;
            RelativeNtName->Buffer = RelativeName.RelativeName.Buffer;
        }
        else
        {
            RelativeName.ContainingDirectory = NULL;
        }

        InitializeObjectAttributes(ObjectAttributes,
                                   RelativeNtName,
                                   OBJ_CASE_INSENSITIVE,
                                   RelativeName.ContainingDirectory,
                                   NULL);
        /* Force certain flags here, given ops we'll do */
        IntShareAccess = ShareAccess | FILE_SHARE_READ | FILE_SHARE_WRITE;
        OpenOptions |= FILE_OPEN_FOR_BACKUP_INTENT | FILE_SYNCHRONOUS_IO_NONALERT;

        /* We'll try to read reparse tag */
        Status = NtOpenFile(FileHandle,
                            DesiredAccess | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                            ObjectAttributes,
                            &IoStatusBlock,
                            IntShareAccess,
                            OpenOptions | FILE_OPEN_REPARSE_POINT);
        if (NT_SUCCESS(Status))
        {
            /* Attempt the read */
            Status = NtQueryInformationFile(*FileHandle,
                                            &IoStatusBlock,
                                            &TagInfo,
                                            sizeof(TagInfo),
                                            FileAttributeTagInformation);

            /* Return if failure with a status that wouldn't mean the FSD cannot support reparse points */
            if (!NT_SUCCESS(Status) &&
                (Status != STATUS_NOT_IMPLEMENTED && Status != STATUS_INVALID_PARAMETER))
            {
                _SEH2_LEAVE;
            }

            if (NT_SUCCESS(Status))
            {
                /* This cannot happen on mount points */
                if (TagInfo.FileAttributes & FILE_ATTRIBUTE_DEVICE ||
                    IsReparseTagNameSurrogate(TagInfo.ReparseTag))
                {
                    _SEH2_LEAVE;
                }
            }

            NtClose(*FileHandle);
            *FileHandle = INVALID_HANDLE_VALUE;

            IntShareAccess = ShareAccess | FILE_SHARE_READ | FILE_SHARE_DELETE;
        }
        else if (Status == STATUS_INVALID_PARAMETER)
        {
            IntShareAccess = ShareAccess | FILE_SHARE_READ | FILE_SHARE_WRITE;
        }
        else
        {
            _SEH2_LEAVE;
        }

        /* Reattempt to open normally, following reparse point if needed */
        Status = NtOpenFile(FileHandle,
                            DesiredAccess | SYNCHRONIZE,
                            ObjectAttributes,
                            &IoStatusBlock,
                            IntShareAccess,
                            OpenOptions);
    }
    _SEH2_FINALLY
    {
        if (HasRelative)
        {
            RtlReleaseRelativeName(&RelativeName);
        }
    }
    _SEH2_END;

    return Status;
}


/*
 * @implemented
 */
DWORD
WINAPI
BasepMoveFileCopyProgress(IN LARGE_INTEGER TotalFileSize,
                          IN LARGE_INTEGER TotalBytesTransferred,
                          IN LARGE_INTEGER StreamSize,
                          IN LARGE_INTEGER StreamBytesTransferred,
                          IN DWORD dwStreamNumber,
                          IN DWORD dwCallbackReason,
                          IN HANDLE hSourceFile,
                          IN HANDLE hDestinationFile,
                          IN LPVOID lpData OPTIONAL)
{
    DWORD Ret = 0;
    PCOPY_PROGRESS_CONTEXT Context = (PCOPY_PROGRESS_CONTEXT)lpData;

    if (Context->Flags & MOVEFILE_WRITE_THROUGH)
    {
        if (!dwCallbackReason)
        {
            if (StreamBytesTransferred.QuadPart == StreamSize.QuadPart)
            {
                FlushFileBuffers(hDestinationFile);
            }
        }
    }

    if (Context->UserRoutine)
    {
        Ret = Context->UserRoutine(TotalFileSize,
                                   TotalBytesTransferred,
                                   StreamSize,
                                   StreamBytesTransferred,
                                   dwStreamNumber,
                                   dwCallbackReason,
                                   hSourceFile,
                                   hDestinationFile,
                                   Context->UserData);
    }

    return Ret;
}


/*
 * @implemented
 */
BOOL
WINAPI
MoveFileWithProgressW(IN LPCWSTR lpExistingFileName,
                      IN LPCWSTR lpNewFileName,
                      IN LPPROGRESS_ROUTINE lpProgressRoutine,
                      IN LPVOID lpData,
                      IN DWORD dwFlags)
{
    NTSTATUS Status;
    PWSTR NewBuffer;
    IO_STATUS_BLOCK IoStatusBlock;
    COPY_PROGRESS_CONTEXT CopyContext;
    OBJECT_ATTRIBUTES ObjectAttributes;
    PFILE_RENAME_INFORMATION RenameInfo;
    UNICODE_STRING NewPathU, ExistingPathU;
    FILE_ATTRIBUTE_TAG_INFORMATION TagInfo;
    HANDLE SourceHandle = INVALID_HANDLE_VALUE, NewHandle, ExistingHandle;
    BOOL Ret = FALSE, ReplaceIfExists, DelayUntilReboot, AttemptReopenWithoutReparse;

    DPRINT("MoveFileWithProgressW(%S, %S, %p, %p, %x)\n",
           lpExistingFileName, lpNewFileName, lpProgressRoutine, lpData, dwFlags);

    NewPathU.Buffer = NULL;
    ExistingPathU.Buffer = NULL;

    _SEH2_TRY
    {
        /* Don't allow renaming to a disk */
        if (lpNewFileName && RtlIsDosDeviceName_U(lpNewFileName))
        {
            BaseSetLastNTError(STATUS_OBJECT_NAME_COLLISION);
            _SEH2_LEAVE;
        }

        ReplaceIfExists = !!(dwFlags & MOVEFILE_REPLACE_EXISTING);

        /* Get file path */
        if (!RtlDosPathNameToNtPathName_U(lpExistingFileName, &ExistingPathU, NULL, NULL))
        {
            BaseSetLastNTError(STATUS_OBJECT_PATH_NOT_FOUND);
            _SEH2_LEAVE;
        }

        /* Sanitize input */
        DelayUntilReboot = !!(dwFlags & MOVEFILE_DELAY_UNTIL_REBOOT);
        if (DelayUntilReboot && (dwFlags & MOVEFILE_CREATE_HARDLINK))
        {
            BaseSetLastNTError(STATUS_INVALID_PARAMETER);
            _SEH2_LEAVE;
        }

        /* Unless we manage a proper opening, we'll attempt to reopen without reparse support */
        AttemptReopenWithoutReparse = TRUE;
        InitializeObjectAttributes(&ObjectAttributes,
                                   &ExistingPathU,
                                   OBJ_CASE_INSENSITIVE,
                                   NULL,
                                   NULL);
        /* Attempt to open source file: a junction or symbolic link is opened itself, so that the link is renamed and not its target */
        Status = NtOpenFile(&SourceHandle,
                            FILE_READ_ATTRIBUTES | DELETE | SYNCHRONIZE,
                            &ObjectAttributes,
                            &IoStatusBlock,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT | ((dwFlags & MOVEFILE_WRITE_THROUGH) ? FILE_WRITE_THROUGH : 0));
        if (!NT_SUCCESS(Status))
        {
            /* If we failed and the file doesn't exist, don't attempt to reopen without reparse */
            if (DelayUntilReboot &&
                (Status == STATUS_SHARING_VIOLATION || Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND))
            {
                /* Here we don't fail completely, as we postpone the operation to reboot.
                 * File might exist afterwards, and we don't need a handle here. */
                SourceHandle = INVALID_HANDLE_VALUE;
                AttemptReopenWithoutReparse = FALSE;
            }
            /* If we failed for any reason than unsupported reparse, fail completely */
            else if (Status != STATUS_INVALID_PARAMETER)
            {
                BaseSetLastNTError(Status);
                _SEH2_LEAVE;
            }
        }
        else
        {
            /* We managed to open, so query information */
            Status = NtQueryInformationFile(SourceHandle,
                                            &IoStatusBlock,
                                            &TagInfo,
                                            sizeof(TagInfo),
                                            FileAttributeTagInformation);
            if (!NT_SUCCESS(Status))
            {
                /* Do not tolerate any other error than something related to not supported operation */
                if (Status != STATUS_NOT_IMPLEMENTED && Status != STATUS_INVALID_PARAMETER)
                {
                    BaseSetLastNTError(Status);
                    _SEH2_LEAVE;
                }

                /* Not a reparse point, no need to reopen, it's fine */
                AttemptReopenWithoutReparse = FALSE;
            }
            /* Validate the reparse point (do we support it?) */
            else if ((TagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                     (!IsReparseTagNameSurrogate(TagInfo.ReparseTag)))
            {
                NtClose(SourceHandle);
                SourceHandle = INVALID_HANDLE_VALUE;
            }
            else
            {
                /* Mount point, let's rename it */
                AttemptReopenWithoutReparse = FALSE;
            }
        }

        /* Simply reopen if required */
        if (AttemptReopenWithoutReparse)
        {
            Status = NtOpenFile(&SourceHandle,
                                DELETE | SYNCHRONIZE,
                                &ObjectAttributes,
                                &IoStatusBlock,
                                FILE_SHARE_READ | FILE_SHARE_WRITE,
                                ((dwFlags & MOVEFILE_WRITE_THROUGH) ? FILE_WRITE_THROUGH : 0));
            if (!NT_SUCCESS(Status))
            {
                BaseSetLastNTError(Status);
                _SEH2_LEAVE;
            }
        }

        /* Nullify string if we're to use it */
        if (DelayUntilReboot && !lpNewFileName)
        {
            RtlInitUnicodeString(&NewPathU, NULL);
        }
        /* Check whether path exists */
        else if (!RtlDosPathNameToNtPathName_U(lpNewFileName, &NewPathU, NULL, NULL))
        {
            BaseSetLastNTError(STATUS_OBJECT_PATH_NOT_FOUND);
            _SEH2_LEAVE;
        }

        /* Handle postponed renaming */
        if (DelayUntilReboot)
        {
            /* If new file exists and we're allowed to replace, then mark the path with ! */
            if (ReplaceIfExists && NewPathU.Length)
            {
                NewBuffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, NewPathU.Length + sizeof(WCHAR));
                if (NewBuffer == NULL)
                {
                    BaseSetLastNTError(STATUS_NO_MEMORY);
                    _SEH2_LEAVE;
                }

                NewBuffer[0] = L'!';
                RtlCopyMemory(&NewBuffer[1], NewPathU.Buffer, NewPathU.Length);
                NewPathU.Length += sizeof(WCHAR);
                NewPathU.MaximumLength += sizeof(WCHAR);
                RtlFreeHeap(RtlGetProcessHeap(), 0, NewPathU.Buffer);
                NewPathU.Buffer = NewBuffer;
            }

            /* Check whether 'copy' renaming is allowed if required */
            if ((RtlDetermineDosPathNameType_U(lpExistingFileName) == RtlPathTypeUncAbsolute) ||
                (dwFlags & MOVEFILE_COPY_ALLOWED))
            {
                Status = STATUS_INVALID_PARAMETER;
            }
            else
            {
                /* First, probe 2nd key to see whether it exists - if so, it will be appended there */
                Status = BasepMoveFileDelayed(&ExistingPathU, &NewPathU, 2, FALSE);
                if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
                {
                    /* If doesn't exist, append to first key first, creating it if it doesn't exist */
                    Status = BasepMoveFileDelayed(&ExistingPathU, &NewPathU, 1, TRUE);
                    if (Status == STATUS_INSUFFICIENT_RESOURCES)
                    {
                        /* If it failed because it's too big, then create 2nd key and put it there */
                        Status = BasepMoveFileDelayed(&ExistingPathU, &NewPathU, 2, TRUE);
                    }
                }
            }

            /* If we failed at some point, return the error */
            if (!NT_SUCCESS(Status))
            {
                BaseSetLastNTError(Status);
                _SEH2_LEAVE;
            }

            Ret = TRUE;
            _SEH2_LEAVE;
        }

        /* At that point, we MUST have a source handle */
        ASSERT(SourceHandle != INVALID_HANDLE_VALUE);

        /* Allocate renaming buffer and fill it */
        RenameInfo = RtlAllocateHeap(RtlGetProcessHeap(), 0,
                                     NewPathU.Length + sizeof(FILE_RENAME_INFORMATION));
        if (RenameInfo == NULL)
        {
            BaseSetLastNTError(STATUS_NO_MEMORY);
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
                                      ((dwFlags & MOVEFILE_CREATE_HARDLINK)
                                        ? FileLinkInformation : FileRenameInformation));
        RtlFreeHeap(RtlGetProcessHeap(), 0, RenameInfo);
        if (NT_SUCCESS(Status))
        {
            /* If it succeed, all fine, quit */
            Ret = TRUE;
            _SEH2_LEAVE;
        }
        /* If we failed for any other reason than not the same device, fail.
         * If we failed because of different devices, only allow renaming if user allowed copy.
         */
        if (Status != STATUS_NOT_SAME_DEVICE || !(dwFlags & MOVEFILE_COPY_ALLOWED))
        {
            /* ReactOS HACK! To be removed once all FSD have proper renaming support.
             * Just leave status to error and leave. */
            if (Status == STATUS_NOT_IMPLEMENTED)
            {
                DPRINT1("Forcing copy, renaming not supported by FSD\n");
            }
            else
            {
                BaseSetLastNTError(Status);
                _SEH2_LEAVE;
            }
        }

        /* Close source file */
        NtClose(SourceHandle);
        SourceHandle = INVALID_HANDLE_VALUE;

        /* Issue the copy of the file */
        CopyContext.Flags = dwFlags;
        CopyContext.UserRoutine = lpProgressRoutine;
        CopyContext.UserData = lpData;
        NewHandle = INVALID_HANDLE_VALUE;
        ExistingHandle = INVALID_HANDLE_VALUE;

        Ret = BasepCopyFileExW(lpExistingFileName,
                               lpNewFileName,
                               BasepMoveFileCopyProgress,
                               &CopyContext,
                               NULL,
                               (!ReplaceIfExists ? COPY_FILE_FAIL_IF_EXISTS : 0)
                                    | COPY_FILE_OPEN_SOURCE_FOR_WRITE,
                               0,
                               &ExistingHandle,
                               &NewHandle);
        if (!Ret)
        {
            /* If it failed, don't leak any handle */
            if (ExistingHandle != INVALID_HANDLE_VALUE)
            {
                CloseHandle(ExistingHandle);
                ExistingHandle = INVALID_HANDLE_VALUE;
            }
        }
        else if (ExistingHandle != INVALID_HANDLE_VALUE)
        {
            if (NewHandle != INVALID_HANDLE_VALUE)
            {
                /* If copying succeed, notify */
                Status = BasepNotifyTrackingService(&ExistingHandle,
                                                    &ObjectAttributes,
                                                    NewHandle,
                                                    &NewPathU);
                if (!NT_SUCCESS(Status))
                {
                    /* Fail in case it had to succeed */
                    if (dwFlags & MOVEFILE_FAIL_IF_NOT_TRACKABLE)
                    {
                        if (NewHandle != INVALID_HANDLE_VALUE)
                            CloseHandle(NewHandle);
                        NewHandle = INVALID_HANDLE_VALUE;
                        DeleteFileW(lpNewFileName);
                        Ret = FALSE;
                        BaseSetLastNTError(Status);
                    }
                }
            }

            CloseHandle(ExistingHandle);
            ExistingHandle = INVALID_HANDLE_VALUE;
        }

        /* In case copy worked, close file */
        if (NewHandle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(NewHandle);
            NewHandle = INVALID_HANDLE_VALUE;
        }

        /* If it succeed, delete source file */
        if (Ret)
        {
            if (!DeleteFileW(lpExistingFileName))
            {
                /* Reset file attributes if required */
                SetFileAttributesW(lpExistingFileName, FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(lpExistingFileName);
            }
        }
    }
    _SEH2_FINALLY
    {
        if (SourceHandle != INVALID_HANDLE_VALUE)
            NtClose(SourceHandle);

        RtlFreeHeap(RtlGetProcessHeap(), 0, ExistingPathU.Buffer);
        RtlFreeHeap(RtlGetProcessHeap(), 0, NewPathU.Buffer);
    }
    _SEH2_END;

    return Ret;
}

/*
 * @implemented
 */
BOOL
WINAPI
MoveFileW(IN LPCWSTR lpExistingFileName,
          IN LPCWSTR lpNewFileName)
{
    return MoveFileWithProgressW(lpExistingFileName,
                                 lpNewFileName,
                                 NULL,
                                 NULL,
                                 MOVEFILE_COPY_ALLOWED);
}


/*
 * @implemented
 */
BOOL
WINAPI
MoveFileExW(IN LPCWSTR lpExistingFileName,
            IN LPCWSTR lpNewFileName OPTIONAL,
            IN DWORD dwFlags)
{
    return MoveFileWithProgressW(lpExistingFileName,
                                 lpNewFileName,
                                 NULL,
                                 NULL,
                                 dwFlags);
}

/* The security descriptor of a file reduced to the parts asked for, in allocated memory; NULL when it cannot be read */
static PSECURITY_DESCRIPTOR
BasepReadFileSecurity(HANDLE hFile, SECURITY_INFORMATION Info)
{
    PSECURITY_DESCRIPTOR Sd;
    ULONG Needed = 0;
    NTSTATUS Status;

    Status = NtQuerySecurityObject(hFile, Info, NULL, 0, &Needed);
    if (Status != STATUS_BUFFER_TOO_SMALL || !Needed)
        return NULL;
    Sd = RtlAllocateHeap(RtlGetProcessHeap(), 0, Needed);
    if (Sd && !NT_SUCCESS(NtQuerySecurityObject(hFile, Info, Sd, Needed, &Needed)))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Sd);
        Sd = NULL;
    }
    return Sd;
}

/* The descriptor, if it holds entries of its SACL (the label for LABEL_SECURITY_INFORMATION, the audit entries for
   SACL_SECURITY_INFORMATION); otherwise it is freed and NULL is returned */
static PSECURITY_DESCRIPTOR
BasepKeepIfSaclEntries(PSECURITY_DESCRIPTOR Sd)
{
    BOOLEAN Present, Defaulted;
    PACL Sacl;

    if (Sd &&
        (!NT_SUCCESS(RtlGetSaclSecurityDescriptor(Sd, &Present, &Sacl, &Defaulted)) ||
         !Present || Sacl == NULL || Sacl->AceCount == 0))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Sd);
        Sd = NULL;
    }
    return Sd;
}

/* Write the parts of a descriptor that Info names; the protection of the access list or audit list comes with it */
static VOID
BasepWriteFileSecurity(HANDLE hFile, PSECURITY_DESCRIPTOR Sd, SECURITY_INFORMATION Info)
{
    SECURITY_DESCRIPTOR_CONTROL Control;
    ULONG Revision;

    if (NT_SUCCESS(RtlGetControlSecurityDescriptor(Sd, &Control, &Revision)))
    {
        if (Info & DACL_SECURITY_INFORMATION)
            Info |= (Control & SE_DACL_PROTECTED) ? PROTECTED_DACL_SECURITY_INFORMATION
                                                  : UNPROTECTED_DACL_SECURITY_INFORMATION;
        if (Info & SACL_SECURITY_INFORMATION)
            Info |= (Control & SE_SACL_PROTECTED) ? PROTECTED_SACL_SECURITY_INFORMATION
                                                  : UNPROTECTED_SACL_SECURITY_INFORMATION;
    }
    NtSetSecurityObject(hFile, Info, Sd);
}

/*
 * Tells whether a backup name is another name of the file a handle holds (a second hard link of it).
 *
 * The backup name is opened as the backup move sees it, without following a link: a symbolic link
 * there is a file of its own and is never the replacement, so the answer is FALSE. Two files are the
 * same when the volume serial number and the file index of the two handles agree (names are not used
 * for that). Only then are the names compared: the name the handle of the replacement was opened by and
 * the name of the backup handle, without regard to the case. The same name (the backup is the
 * replacement itself, in whatever case) stays FALSE: the replacement stays held and the call fails
 * as measured on Windows 10. A different name of the same file gives TRUE if the file has more than
 * one name (hard link); a file with one name has no other name, whatever the names say.
 * A backup name that cannot be opened (absent, access denied, sharing) gives FALSE and the caller
 * goes on as without this check.
 */
static
BOOLEAN
BasepIsOtherNameOfFile(HANDLE hFile, LPCWSTR lpName)
{
    UNICODE_STRING NtName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_INTERNAL_INFORMATION Index1, Index2;
    struct { FILE_FS_VOLUME_INFORMATION Info; WCHAR Label[MAX_PATH]; } Volume1, Volume2;
    FILE_STANDARD_INFORMATION Standard;
    PFILE_NAME_INFORMATION Name1, Name2;
    ULONG NameSize = sizeof(FILE_NAME_INFORMATION) + 0xFFFE;
    UNICODE_STRING String1, String2;
    HANDLE hBackup;
    NTSTATUS Status;
    BOOLEAN Other = FALSE;

    if (!RtlDosPathNameToNtPathName_U(lpName, &NtName, NULL, NULL))
        return FALSE;
    InitializeObjectAttributes(&ObjectAttributes, &NtName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&hBackup,
                        FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT);
    RtlFreeHeap(RtlGetProcessHeap(), 0, NtName.Buffer);
    if (!NT_SUCCESS(Status))
        return FALSE;

    /* names of any length the file system has (up to 32767 characters) */
    Name1 = RtlAllocateHeap(RtlGetProcessHeap(), 0, NameSize);
    Name2 = RtlAllocateHeap(RtlGetProcessHeap(), 0, NameSize);
    if (!Name1 || !Name2)
    {
        if (Name1)
            RtlFreeHeap(RtlGetProcessHeap(), 0, Name1);
        if (Name2)
            RtlFreeHeap(RtlGetProcessHeap(), 0, Name2);
        NtClose(hBackup);
        return FALSE;
    }

    if (NT_SUCCESS(NtQueryInformationFile(hFile, &IoStatusBlock, &Index1, sizeof(Index1), FileInternalInformation)) &&
        NT_SUCCESS(NtQueryInformationFile(hBackup, &IoStatusBlock, &Index2, sizeof(Index2), FileInternalInformation)) &&
        Index1.IndexNumber.QuadPart == Index2.IndexNumber.QuadPart &&
        NT_SUCCESS(NtQueryVolumeInformationFile(hFile, &IoStatusBlock, &Volume1, sizeof(Volume1), FileFsVolumeInformation)) &&
        NT_SUCCESS(NtQueryVolumeInformationFile(hBackup, &IoStatusBlock, &Volume2, sizeof(Volume2), FileFsVolumeInformation)) &&
        Volume1.Info.VolumeSerialNumber == Volume2.Info.VolumeSerialNumber &&
        NT_SUCCESS(NtQueryInformationFile(hFile, &IoStatusBlock, &Standard, sizeof(Standard), FileStandardInformation)) &&
        NT_SUCCESS(NtQueryInformationFile(hFile, &IoStatusBlock, Name1, NameSize, FileNameInformation)) &&
        NT_SUCCESS(NtQueryInformationFile(hBackup, &IoStatusBlock, Name2, NameSize, FileNameInformation)))
    {
        String1.Buffer = Name1->FileName;
        String1.Length = String1.MaximumLength = (USHORT)Name1->FileNameLength;
        String2.Buffer = Name2->FileName;
        String2.Length = String2.MaximumLength = (USHORT)Name2->FileNameLength;
        Other = Standard.NumberOfLinks > 1 && !RtlEqualUnicodeString(&String1, &String2, TRUE);
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, Name1);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Name2);
    NtClose(hBackup);
    return Other;
}

/*
 * Tells whether a backup name is the short (8.3) name of the entry the replacement name is: the two names, which
 * are not spelled alike, give the same short path, so they are two names of one directory entry. A backup that
 * is another link of the file, or a name that cannot be turned into a short path (it does not exist), is not.
 */
static
BOOLEAN
BasepIsShortNameOfReplacement(LPCWSTR lpReplacement, LPCWSTR lpBackup)
{
    PWSTR Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, 4 * 32768 * sizeof(WCHAR));
    PWSTR Full1, Full2, Short1, Short2;
    BOOLEAN Result = FALSE;
    DWORD Length;

    if (!Buffer)
        return FALSE;
    Full1 = Buffer;
    Full2 = Buffer + 32768;
    Short1 = Buffer + 2 * 32768;
    Short2 = Buffer + 3 * 32768;

    Length = GetFullPathNameW(lpReplacement, 32768, Full1, NULL);
    if (Length == 0 || Length >= 32768)
        goto Done;
    Length = GetFullPathNameW(lpBackup, 32768, Full2, NULL);
    if (Length == 0 || Length >= 32768)
        goto Done;
    /* the same spelling is the replacement itself: the call fails later, as measured */
    if (!_wcsicmp(Full1, Full2))
        goto Done;
    Length = GetShortPathNameW(Full1, Short1, 32768);
    if (Length == 0 || Length >= 32768)
        goto Done;
    Length = GetShortPathNameW(Full2, Short2, 32768);
    if (Length == 0 || Length >= 32768)
        goto Done;
    Result = !_wcsicmp(Short1, Short2);
Done:
    RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    return Result;
}

/*
 * Tells whether two open files are on different volumes (different volume serial numbers).
 * A failed query gives FALSE.
 */
static
BOOLEAN
BasepAreOnDifferentVolumes(HANDLE hFile1, HANDLE hFile2)
{
    IO_STATUS_BLOCK IoStatusBlock;
    struct { FILE_FS_VOLUME_INFORMATION Info; WCHAR Label[MAX_PATH]; } Volume1, Volume2;

    return NT_SUCCESS(NtQueryVolumeInformationFile(hFile1, &IoStatusBlock, &Volume1, sizeof(Volume1), FileFsVolumeInformation)) &&
           NT_SUCCESS(NtQueryVolumeInformationFile(hFile2, &IoStatusBlock, &Volume2, sizeof(Volume2), FileFsVolumeInformation)) &&
           Volume1.Info.VolumeSerialNumber != Volume2.Info.VolumeSerialNumber;
}

/*
 * Tells whether a name is a symbolic link (the tag of the name itself, not of what it points to) and,
 * if so, whether the link itself is on another volume than the open file hRef.
 * A name that cannot be opened, or whose tag cannot be queried, is taken as not a symbolic link: the call
 * then goes the way of a plain file (the replacement is renamed through its handle).
 */
static
BOOLEAN
BasepIsSymbolicLinkName(LPCWSTR lpName, HANDLE hRef, PBOOLEAN OtherVolume)
{
    UNICODE_STRING NtName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_ATTRIBUTE_TAG_INFORMATION TagInfo;
    HANDLE hLink;
    NTSTATUS Status;
    BOOLEAN IsLink = FALSE;

    *OtherVolume = FALSE;
    if (!RtlDosPathNameToNtPathName_U(lpName, &NtName, NULL, NULL))
        return FALSE;
    InitializeObjectAttributes(&ObjectAttributes, &NtName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&hLink,
                        FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT);
    RtlFreeHeap(RtlGetProcessHeap(), 0, NtName.Buffer);
    if (!NT_SUCCESS(Status))
        return FALSE;
    if (NT_SUCCESS(NtQueryInformationFile(hLink, &IoStatusBlock, &TagInfo, sizeof(TagInfo), FileAttributeTagInformation)) &&
        (TagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        TagInfo.ReparseTag == IO_REPARSE_TAG_SYMLINK)
    {
        IsLink = TRUE;
        *OtherVolume = BasepAreOnDifferentVolumes(hRef, hLink);
    }
    NtClose(hLink);
    return IsLink;
}

/*
 * @unimplemented
 */
BOOL
WINAPI
ReplaceFileW(
    LPCWSTR lpReplacedFileName,
    LPCWSTR lpReplacementFileName,
    LPCWSTR lpBackupFileName,
    DWORD   dwReplaceFlags,
    LPVOID  lpExclude,
    LPVOID  lpReserved
    )
{
    HANDLE hReplaced = NULL, hReplacement = NULL;
    UNICODE_STRING NtName = { 0, 0, NULL };
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;
    OBJECT_ATTRIBUTES ObjectAttributes;
    FILE_BASIC_INFORMATION OldBasic;
    PSECURITY_DESCRIPTOR OldSd = NULL, OldSacl = NULL;
    SECURITY_INFORMATION SaclInfo;
    BOOLEAN AuditAllowed = FALSE;
    BOOL Result = FALSE, Moved;
    BOOLEAN LinkOnOtherVolume = FALSE, MoveByName = FALSE, ReplacementIsLink = FALSE;
    WCHAR TempFile[MAX_PATH];

    /* REPLACEFILE_IGNORE_ACL_ERRORS (4) is not in the headers of this tree */
    if (dwReplaceFlags & ~(REPLACEFILE_WRITE_THROUGH | REPLACEFILE_IGNORE_MERGE_ERRORS | 0x4))
        FIXME("Ignoring flags %x\n", dwReplaceFlags);

    /* First two arguments are mandatory */
    if (!lpReplacedFileName || !lpReplacementFileName)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* The replaced file must exist and must not be read-only. It may be open or be a running image:
       it is renamed out of the way below, never written (Windows Server 2022). It is opened to take
       its attributes and its access control list over to the replacement. */
    if (!RtlDosPathNameToNtPathName_U(lpReplacedFileName, &NtName, NULL, NULL))
    {
        SetLastError(ERROR_PATH_NOT_FOUND);
        return FALSE;
    }
    InitializeObjectAttributes(&ObjectAttributes, &NtName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    /* A replaced name that is a symbolic link is refused, as on Windows (10, measured) with a backup name or
       without, whether or not the file it points to is open: nothing is changed. Other kinds of reparse point
       are followed as before. */
    Status = NtOpenFile(&hReplaced,
                        FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT);
    if (NT_SUCCESS(Status))
    {
        FILE_ATTRIBUTE_TAG_INFORMATION TagInfo;

        Status = NtQueryInformationFile(hReplaced, &IoStatusBlock, &TagInfo, sizeof(TagInfo), FileAttributeTagInformation);
        NtClose(hReplaced);
        hReplaced = NULL;
        if (NT_SUCCESS(Status) &&
            (TagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
            TagInfo.ReparseTag == IO_REPARSE_TAG_SYMLINK)
        {
            RtlFreeHeap(RtlGetProcessHeap(), 0, NtName.Buffer);
            SetLastError(ERROR_SYMLINK_NOT_SUPPORTED);
            return FALSE;
        }
    }
    /* The audit list can be read only with ACCESS_SYSTEM_SECURITY, which needs SeSecurityPrivilege switched
       on: without it the replaced file is opened as before and its audit list is not carried over */
    Status = NtOpenFile(&hReplaced,
                        FILE_READ_ATTRIBUTES | READ_CONTROL | ACCESS_SYSTEM_SECURITY | DELETE | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    if (Status == STATUS_PRIVILEGE_NOT_HELD)
    {
        Status = NtOpenFile(&hReplaced,
                            FILE_READ_ATTRIBUTES | READ_CONTROL | DELETE | SYNCHRONIZE,
                            &ObjectAttributes,
                            &IoStatusBlock,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    }
    else if (NT_SUCCESS(Status))
    {
        AuditAllowed = TRUE;
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, NtName.Buffer);
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return FALSE;
    }
    Status = NtQueryInformationFile(hReplaced, &IoStatusBlock, &OldBasic, sizeof(OldBasic), FileBasicInformation);
    if (NT_SUCCESS(Status) && (OldBasic.FileAttributes & FILE_ATTRIBUTE_READONLY))
        Status = STATUS_ACCESS_DENIED;
    if (!NT_SUCCESS(Status))
    {
        NtClose(hReplaced);
        BaseSetLastNTError(Status);
        return FALSE;
    }
    OldSd = BasepReadFileSecurity(hReplaced, DACL_SECURITY_INFORMATION);
    /* The mandatory label and, when it could be opened, the audit list: Windows leaves the replacement with the
       whole SACL of the replaced file (measured), not with its own; a replaced file without any such entry leaves
       the replacement as it is. Without the privilege the label alone is carried. */
    SaclInfo = LABEL_SECURITY_INFORMATION | (AuditAllowed ? SACL_SECURITY_INFORMATION : 0);
    OldSacl = BasepKeepIfSaclEntries(BasepReadFileSecurity(hReplaced, SaclInfo));
    /* hReplaced stays open until the replacement is open: two names of one file, or one name given twice, then
       fail on the replacement's exclusive open with a sharing violation, as on Windows (measured) */

    /* Open the replacement exclusively with the access that moving it into place and giving it the
       old attributes and access control list needs: another open handle makes this fail with a
       sharing violation, a read-only replacement with access denied. */
    if (!RtlDosPathNameToNtPathName_U(lpReplacementFileName, &NtName, NULL, NULL))
    {
        SetLastError(ERROR_PATH_NOT_FOUND);
        goto Done;
    }
    InitializeObjectAttributes(&ObjectAttributes, &NtName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = STATUS_ACCESS_DENIED;
    if (OldSacl)
    {
        /* The label is written with WRITE_OWNER and the audit list with ACCESS_SYSTEM_SECURITY; a caller
           that cannot have them gets the replacement with its own label and audit list, as before */
        Status = NtOpenFile(&hReplacement,
                            GENERIC_READ | GENERIC_WRITE | DELETE | WRITE_DAC | SYNCHRONIZE | WRITE_OWNER |
                            ((SaclInfo & SACL_SECURITY_INFORMATION) ? ACCESS_SYSTEM_SECURITY : 0),
                            &ObjectAttributes,
                            &IoStatusBlock,
                            0,
                            FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
        if (!NT_SUCCESS(Status))
        {
            RtlFreeHeap(RtlGetProcessHeap(), 0, OldSacl);
            OldSacl = NULL;
        }
    }
    if (!NT_SUCCESS(Status) && Status != STATUS_SHARING_VIOLATION)
    {
        Status = NtOpenFile(&hReplacement,
                            GENERIC_READ | GENERIC_WRITE | DELETE | WRITE_DAC | SYNCHRONIZE,
                            &ObjectAttributes,
                            &IoStatusBlock,
                            0,
                            FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, NtName.Buffer);
    if (NT_SUCCESS(Status))
        ReplacementIsLink = BasepIsSymbolicLinkName(lpReplacementFileName, hReplaced, &LinkOnOtherVolume);
    if (ReplacementIsLink)
    {
        /* A replacement that is a symbolic link to a file on another volume than the replaced file cannot be
           moved into place: the call fails with ERROR_UNABLE_TO_MOVE_REPLACEMENT and nothing is changed
           (measured on Windows 10), before the replaced file is touched. A link on another volume whose
           target is on the replaced file's volume is renamed through the handle like any other link: the
           target is put in place of the replaced file and the link stays (measured on Windows 10). A link on
           another volume whose target is on any volume other than the replaced file's is not measured: it
           is moved by name below, as without the handle. */
        if (BasepAreOnDifferentVolumes(hReplaced, hReplacement))
        {
            if (!LinkOnOtherVolume)
            {
                NtClose(hReplaced);
                hReplaced = NULL;
                SetLastError(ERROR_UNABLE_TO_MOVE_REPLACEMENT);
                goto Done;
            }
            MoveByName = TRUE;
        }
    }
    NtClose(hReplaced);
    hReplaced = NULL;
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        goto Done;
    }

    /* The result keeps the attributes and the access control list of the replaced file; those of
       the replacement are dropped. Failing to set them does not stop the replacement. */
    {
        FILE_BASIC_INFORMATION NewBasic;

        RtlZeroMemory(&NewBasic, sizeof(NewBasic));
        /* Windows Server 2022: a file that was hidden or system stays so, and the result is archived
           also when the replaced file was not */
        NewBasic.FileAttributes = (OldBasic.FileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM |
                                   FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | FILE_ATTRIBUTE_TEMPORARY)) |
                                  FILE_ATTRIBUTE_ARCHIVE;
        NtSetInformationFile(hReplacement, &IoStatusBlock, &NewBasic, sizeof(NewBasic), FileBasicInformation);
    }
    if (OldSd)
        BasepWriteFileSecurity(hReplacement, OldSd, DACL_SECURITY_INFORMATION);
    if (OldSacl)
        BasepWriteFileSecurity(hReplacement, OldSacl, SaclInfo);

    /* Move the replaced file out of the way: to the backup name if there is one, else to a
       temporary name next to it, which is deleted afterwards. */
    TempFile[0] = UNICODE_NULL;
    if (MoveByName)
    {
        /* The replacement is moved by name, as without the handle */
        NtClose(hReplacement);
        hReplacement = NULL;
    }
    if (lpBackupFileName && !ReplacementIsLink && BasepIsShortNameOfReplacement(lpReplacementFileName, lpBackupFileName))
    {
        /* A backup that is the short name of the replacement's own entry cannot be made: the backup would take
           the place of the replacement. The call fails with the replaced file where it was, the replacement
           under its names and the parts written to the replacement, as for the replacement's own name
           (Windows 10, measured, with one and with two links). A replacement that is a symbolic link is left
           out: that case is not measured and keeps the answer of the code below. */
        SetLastError(ERROR_UNABLE_TO_REMOVE_REPLACED);
        goto Done;
    }
    if (lpBackupFileName)
    {
        /* A backup name that is a second name of the replacement's own file: the replacement cannot stay held
           (the file system refuses to replace a name of a file that is open), and the call succeeds on
           Windows 10 (measured). It is then closed here and put in place by name, as without the handle.
           The same name as the replacement's own is not this case. */
        if (hReplacement && BasepIsOtherNameOfFile(hReplacement, lpBackupFileName))
        {
            NtClose(hReplacement);
            hReplacement = NULL;
        }
        if (!MoveFileExW(lpReplacedFileName, lpBackupFileName, MOVEFILE_REPLACE_EXISTING))
        {
            /* the replaced file stays where it is; what was written to the replacement stays */
            SetLastError(ERROR_UNABLE_TO_REMOVE_REPLACED);
            goto Done;
        }
    }
    else
    {
        /* The name is the old one with "~RFxxxx.TMP" appended, as on Windows Server 2022, where a
           running image (it cannot be deleted) stays under this name with its old content. */
        ULONG Try, Seed = GetTickCount() ^ GetCurrentProcessId();
        SIZE_T Length = wcslen(lpReplacedFileName);

        if (Length + 12 >= MAX_PATH)
        {
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
            goto Done;
        }
        for (Try = 0; ; Try++)
        {
            static const WCHAR Hex[] = L"0123456789abcdef";
            ULONG Value = (Seed + Try * 0x9e37) & 0xffff;

            wcscpy(TempFile, lpReplacedFileName);
            wcscpy(TempFile + Length, L"~RF0000.TMP");
            TempFile[Length + 3] = Hex[(Value >> 12) & 15];
            TempFile[Length + 4] = Hex[(Value >> 8) & 15];
            TempFile[Length + 5] = Hex[(Value >> 4) & 15];
            TempFile[Length + 6] = Hex[Value & 15];
            if (MoveFileExW(lpReplacedFileName, TempFile, 0))
                break;
            if (Try >= 32 || (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS))
            {
                TempFile[0] = UNICODE_NULL;
                goto Done;
            }
        }
    }

    /* Put the replacement in the place of the replaced file: the file that was given the parts (the file a link
       points to, when the replacement is a link, as on Windows) is renamed through its handle, so that no other
       file can take its place in between */
    Moved = FALSE;
    Status = STATUS_NO_MEMORY;
    if (!hReplacement)
    {
        /* the handle was given up before the backup move */
        Status = STATUS_NOT_IMPLEMENTED;
    }
    else if (RtlDosPathNameToNtPathName_U(lpReplacedFileName, &NtName, NULL, NULL))
    {
        PFILE_RENAME_INFORMATION RenameInfo = RtlAllocateHeap(RtlGetProcessHeap(), 0, NtName.Length + sizeof(FILE_RENAME_INFORMATION));

        if (RenameInfo)
        {
            RenameInfo->ReplaceIfExists = FALSE;
            RenameInfo->RootDirectory = NULL;
            RenameInfo->FileNameLength = NtName.Length;
            RtlCopyMemory(RenameInfo->FileName, NtName.Buffer, NtName.Length);
            Status = NtSetInformationFile(hReplacement, &IoStatusBlock, RenameInfo,
                                          NtName.Length + sizeof(FILE_RENAME_INFORMATION), FileRenameInformation);
            RtlFreeHeap(RtlGetProcessHeap(), 0, RenameInfo);
            if (NT_SUCCESS(Status))
                Moved = TRUE;
        }
        RtlFreeHeap(RtlGetProcessHeap(), 0, NtName.Buffer);
    }
    if (!Moved && Status == STATUS_NOT_IMPLEMENTED)
    {
        /* The file system cannot rename through a handle, or the handle is not held: by name, as the move does */
        if (hReplacement)
            NtClose(hReplacement);
        hReplacement = NULL;
        Moved = MoveFileExW(lpReplacementFileName, lpReplacedFileName, 0);
    }
    if (!Moved)
    {
        /* Without a backup the replaced file goes back, so that a failure leaves everything as it was */
        if (!lpBackupFileName)
        {
            MoveFileExW(TempFile, lpReplacedFileName, 0);
            SetLastError(ERROR_UNABLE_TO_MOVE_REPLACEMENT);
        }
        else
            SetLastError(ERROR_UNABLE_TO_MOVE_REPLACEMENT_2);
        goto Done;
    }

    if (TempFile[0])
        DeleteFileW(TempFile);
    Result = TRUE;

Done:
    if (hReplaced) NtClose(hReplaced);
    if (hReplacement) NtClose(hReplacement);
    if (OldSd) RtlFreeHeap(RtlGetProcessHeap(), 0, OldSd);
    if (OldSacl) RtlFreeHeap(RtlGetProcessHeap(), 0, OldSacl);
    return Result;
}


/*
 * @implemented
 */
BOOL
WINAPI
PrivMoveFileIdentityW(IN LPCWSTR lpSource, IN LPCWSTR lpDestination, IN DWORD dwFlags)
{
    ACCESS_MASK SourceAccess;
    UNICODE_STRING NtSource, NtDestination;
    LPWSTR RelativeSource, RelativeDestination;
    HANDLE SourceHandle, DestinationHandle;
    OBJECT_ATTRIBUTES ObjectAttributesSource, ObjectAttributesDestination;
    NTSTATUS Status, OldStatus = STATUS_SUCCESS;
    ACCESS_MASK DestAccess;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_BASIC_INFORMATION SourceInformation, DestinationInformation;
    FILE_DISPOSITION_INFORMATION FileDispositionInfo;

    DPRINT("PrivMoveFileIdentityW(%S, %S, %x)\n", lpSource, lpDestination, dwFlags);

    SourceHandle = INVALID_HANDLE_VALUE;
    RtlInitEmptyUnicodeString(&NtSource, NULL, 0);
    RelativeSource = NULL;
    DestinationHandle = INVALID_HANDLE_VALUE;
    RtlInitEmptyUnicodeString(&NtDestination, NULL, 0);
    RelativeDestination = NULL;

    /* FILE_WRITE_DATA is required for later on notification */
    SourceAccess = FILE_READ_ATTRIBUTES | FILE_WRITE_DATA;
    if (dwFlags & PRIV_DELETE_ON_SUCCESS)
    {
        SourceAccess |= DELETE;
    }

    _SEH2_TRY
    {
        /* We will loop twice:
         * First we attempt to open with FILE_WRITE_DATA for notification.
         * If it fails and we have flag for non-trackable files, we retry
         * without FILE_WRITE_DATA.
         * If that one fails, then, we quit for real.
         */
        while (TRUE)
        {
            Status = BasepOpenFileForMove(lpSource,
                                          &NtSource,
                                          &RelativeSource,
                                          &SourceHandle,
                                          &ObjectAttributesSource,
                                          SourceAccess,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          FILE_OPEN_NO_RECALL);
            if (NT_SUCCESS(Status))
            {
                break;
            }

            /* If we already attempted the opening without FILE_WRITE_DATA
             * or if we cannot move on non-trackable files, fail.
             */
            if (!(SourceAccess & FILE_WRITE_DATA) || !(dwFlags & PRIV_ALLOW_NON_TRACKABLE))
            {
                _SEH2_LEAVE;
            }

            if (RelativeSource)
            {
                RtlFreeHeap(RtlGetProcessHeap(), 0, RelativeSource);
                RelativeSource = NULL;
            }

            if (SourceHandle != INVALID_HANDLE_VALUE)
            {
                NtClose(SourceHandle);
                SourceHandle = INVALID_HANDLE_VALUE;
            }

            SourceAccess &= ~FILE_WRITE_DATA;

            /* Remember fist failure in the path */
            if (NT_SUCCESS(OldStatus))
            {
                OldStatus = Status;
            }
        }

        DestAccess = FILE_WRITE_ATTRIBUTES;
        /* If we could preserve FILE_WRITE_DATA for source, attempt to
         * get it for destination, still for notification purposes. */
        if (SourceAccess & FILE_WRITE_DATA)
        {
            DestAccess |= FILE_WRITE_DATA;
        }

        /* cf comment for first loop */
        while (TRUE)
        {
            Status = BasepOpenFileForMove(lpDestination,
                                          &NtDestination,
                                          &RelativeDestination,
                                          &DestinationHandle,
                                          &ObjectAttributesDestination,
                                          DestAccess,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          FILE_OPEN_NO_RECALL);
            if (NT_SUCCESS(Status))
            {
                break;
            }

            /* If we already attempted the opening without FILE_WRITE_DATA
             * or if we cannot move on non-trackable files, fail.
             */
            if (!(DestAccess & FILE_WRITE_DATA) || !(dwFlags & PRIV_ALLOW_NON_TRACKABLE))
            {
                _SEH2_LEAVE;
            }

            if (RelativeDestination)
            {
                RtlFreeHeap(RtlGetProcessHeap(), 0, RelativeDestination);
                RelativeDestination = NULL;
            }

            if (DestinationHandle != INVALID_HANDLE_VALUE)
            {
                NtClose(DestinationHandle);
                DestinationHandle = INVALID_HANDLE_VALUE;
            }

            DestAccess &= ~FILE_WRITE_DATA;

            /* Remember fist failure in the path */
            if (NT_SUCCESS(OldStatus))
            {
                OldStatus = Status;
            }
        }

        /* Get the creation time from source */
        Status = NtQueryInformationFile(SourceHandle,
                                        &IoStatusBlock,
                                        &SourceInformation,
                                        sizeof(SourceInformation),
                                        FileBasicInformation);
        if (NT_SUCCESS(Status))
        {
            /* Then, prepare to set it for destination */
            RtlZeroMemory(&DestinationInformation, sizeof(DestinationInformation));
            DestinationInformation.CreationTime.QuadPart = SourceInformation.CreationTime.QuadPart;

            /* And set it, that's all folks! */
            Status = NtSetInformationFile(DestinationHandle,
                                          &IoStatusBlock,
                                          &DestinationInformation,
                                          sizeof(DestinationInformation),
                                          FileBasicInformation);
        }

        if (!NT_SUCCESS(Status))
        {
            if (!(dwFlags & PRIV_ALLOW_NON_TRACKABLE))
            {
                _SEH2_LEAVE;
            }

            /* Remember the failure for later notification */
            if (NT_SUCCESS(OldStatus))
            {
                OldStatus = Status;
            }
        }

        /* If we could open with FILE_WRITE_DATA both source and destination,
         * then, notify
         */
        if (DestAccess & FILE_WRITE_DATA && SourceAccess & FILE_WRITE_DATA)
        {
            Status = BasepNotifyTrackingService(&SourceHandle,
                                                &ObjectAttributesSource,
                                                DestinationHandle,
                                                &NtDestination);
            if (!NT_SUCCESS(Status))
            {
                if (dwFlags & PRIV_ALLOW_NON_TRACKABLE)
                {
                    if (NT_SUCCESS(OldStatus))
                        OldStatus = Status;

                    /* Reset status, we allow non trackable files */
                    Status = STATUS_SUCCESS;
                }
            }
        }
    }
    _SEH2_FINALLY
    {
        if (RelativeSource)
            RtlFreeHeap(RtlGetProcessHeap(), 0, RelativeSource);

        if (RelativeDestination)
            RtlFreeHeap(RtlGetProcessHeap(), 0, RelativeDestination);
    }
    _SEH2_END;

    /* If caller asked for source deletion, if everything succeed, proceed */
    if (NT_SUCCESS(Status) && dwFlags & PRIV_DELETE_ON_SUCCESS)
    {
        FileDispositionInfo.DeleteFile = TRUE;

        Status = NtSetInformationFile(SourceHandle,
                                      &IoStatusBlock,
                                      &FileDispositionInfo,
                                      sizeof(FileDispositionInfo),
                                      FileDispositionInformation);
    }

    /* Cleanup/close portion */
    if (DestinationHandle != INVALID_HANDLE_VALUE)
    {
        NtClose(DestinationHandle);
    }

    if (SourceHandle != INVALID_HANDLE_VALUE)
    {
        NtClose(SourceHandle);
    }

    /* Set last error if any, and quit */
    if (NT_SUCCESS(Status))
    {
        if (!NT_SUCCESS(OldStatus))
        {
            BaseSetLastNTError(OldStatus);
        }
    }
    else
    {
        BaseSetLastNTError(Status);
    }

    return NT_SUCCESS(Status);
}

/* EOF */
