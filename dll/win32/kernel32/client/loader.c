/*
 * COPYRIGHT: See COPYING in the top level directory
 * PROJECT  : ReactOS system libraries
 * MODULE   : kernel32.dll
 * FILE     : reactos/dll/win32/kernel32/misc/ldr.c
 * AUTHOR   : Aleksey Bragin <aleksey@reactos.org>
 */

#include <k32.h>

#define NDEBUG
#include <debug.h>

#ifndef LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE
#define LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE 0x00000040
#endif
#ifndef LOAD_LIBRARY_AS_IMAGE_RESOURCE
#define LOAD_LIBRARY_AS_IMAGE_RESOURCE 0x00000020
#endif

/* The loads that map the file for its contents and never run it */
#define BASEP_LOAD_LIBRARY_NO_EXECUTE (LOAD_LIBRARY_AS_DATAFILE | \
                                       LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | \
                                       LOAD_LIBRARY_AS_IMAGE_RESOURCE)

/* Files kept open (and so locked against writers) for as long as an exclusive data-file module lives */
typedef struct _BASEP_EXCLUSIVE_DATAFILE
{
    struct _BASEP_EXCLUSIVE_DATAFILE *Next;
    PVOID Module;
    HANDLE File;
} BASEP_EXCLUSIVE_DATAFILE, *PBASEP_EXCLUSIVE_DATAFILE;

static RTL_CRITICAL_SECTION BasepExclusiveDatafileLock;
static volatile LONG BasepExclusiveDatafileLockState; /* 0 = not set up, 1 = being set up, 2 = ready */
static PBASEP_EXCLUSIVE_DATAFILE BasepExclusiveDatafileList;

static
VOID
BasepLockExclusiveDatafiles(VOID)
{
    if (BasepExclusiveDatafileLockState != 2)
    {
        if (InterlockedCompareExchange(&BasepExclusiveDatafileLockState, 1, 0) == 0)
        {
            RtlInitializeCriticalSection(&BasepExclusiveDatafileLock);
            InterlockedExchange(&BasepExclusiveDatafileLockState, 2);
        }
        else
        {
            while (BasepExclusiveDatafileLockState != 2) YieldProcessor();
        }
    }
    RtlEnterCriticalSection(&BasepExclusiveDatafileLock);
}

/* Takes ownership of File on success */
static
BOOLEAN
BasepAddExclusiveDatafile(PVOID Module, HANDLE File)
{
    PBASEP_EXCLUSIVE_DATAFILE Entry;

    Entry = RtlAllocateHeap(RtlGetProcessHeap(), 0, sizeof(*Entry));
    if (!Entry) return FALSE;

    Entry->Module = Module;
    Entry->File = File;
    BasepLockExclusiveDatafiles();
    Entry->Next = BasepExclusiveDatafileList;
    BasepExclusiveDatafileList = Entry;
    RtlLeaveCriticalSection(&BasepExclusiveDatafileLock);
    return TRUE;
}

static
VOID
BasepReleaseExclusiveDatafile(PVOID Module)
{
    PBASEP_EXCLUSIVE_DATAFILE *Link, Entry;
    HANDLE File = NULL;

    if (BasepExclusiveDatafileLockState != 2) return;

    BasepLockExclusiveDatafiles();
    for (Link = &BasepExclusiveDatafileList; (Entry = *Link) != NULL; Link = &Entry->Next)
    {
        if (Entry->Module == Module)
        {
            *Link = Entry->Next;
            File = Entry->File;
            RtlFreeHeap(RtlGetProcessHeap(), 0, Entry);
            break;
        }
    }
    RtlLeaveCriticalSection(&BasepExclusiveDatafileLock);

    if (File) CloseHandle(File);
}

/* The view of a data-file module handle: the handle without its tag bits */
#define BASEP_DATAFILE_VIEW(hModule) ((PVOID)((ULONG_PTR)(hModule) & ~(ULONG_PTR)3))

/* FUNCTIONS ****************************************************************/

NTSTATUS
WINAPI
BasepInitializeTermsrvFpns(VOID)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

DWORD
WINAPI
BasepGetModuleHandleExParameterValidation(DWORD dwFlags,
                                          LPCWSTR lpwModuleName,
                                          HMODULE *phModule)
{
    /* Set phModule to 0 if it's not a NULL pointer */
    if (phModule) *phModule = 0;

    /* Check for invalid flags combination */
    if (dwFlags & ~(GET_MODULE_HANDLE_EX_FLAG_PIN |
                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT |
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) ||
        ((dwFlags & GET_MODULE_HANDLE_EX_FLAG_PIN) &&
         (dwFlags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT)) ||
         (!lpwModuleName && (dwFlags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS))
        )
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER_1);
        return BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_ERROR;
    }

    /* Check 2nd parameter */
    if (!phModule)
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER_2);
        return BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_ERROR;
    }

    /* Return what we have according to the module name */
    if (lpwModuleName)
    {
        return BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_CONTINUE;
    }

    /* No name given, so put ImageBaseAddress there */
    *phModule = (HMODULE)NtCurrentPeb()->ImageBaseAddress;

    return BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_SUCCESS;
}

PVOID
WINAPI
BasepMapModuleHandle(HMODULE hModule, BOOLEAN AsDataFile)
{
    /* If no handle is provided - use current image base address */
    if (!hModule) return NtCurrentPeb()->ImageBaseAddress;

    /* Check if it's a normal or a datafile (or image resource) one */
    if (LDR_IS_RESOURCE(hModule) && !AsDataFile)
        return NULL;

    /* It's a normal DLL, just return its handle */
    return hModule;
}

/*
 * @implemented
 */
BOOL
WINAPI
DisableThreadLibraryCalls(
    IN HMODULE hLibModule)
{
    NTSTATUS Status;

    /* Disable thread library calls */
    Status = LdrDisableThreadCalloutsForDll((PVOID)hLibModule);

    /* If it wasn't success - set last error and return failure */
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return FALSE;
    }

    /* Return success */
    return TRUE;
}


/*
 * @implemented
 */
HINSTANCE
WINAPI
DECLSPEC_HOTPATCH
LoadLibraryA(LPCSTR lpLibFileName)
{
    static const CHAR TwainDllName[] = "twain_32.dll";
    LPSTR PathBuffer;
    UINT Len;
    HINSTANCE Result;

    /* Treat twain_32.dll in a special way (what a surprise...) */
    if (lpLibFileName && !_strcmpi(lpLibFileName, TwainDllName))
    {
        /* Allocate space for the buffer */
        PathBuffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, MAX_PATH + sizeof(ANSI_NULL));
        if (PathBuffer)
        {
            /* Get windows dir in this buffer */
            Len = GetWindowsDirectoryA(PathBuffer, MAX_PATH);
            if ((Len != 0) && (Len < (MAX_PATH - sizeof(TwainDllName) - sizeof('\\'))))
            {
                /* We successfully got windows directory. Concatenate twain_32.dll to it */
                PathBuffer[Len] = '\\';
                strcpy(&PathBuffer[Len + 1], TwainDllName);

                /* And recursively call ourselves with a new string */
                Result = LoadLibraryA(PathBuffer);

                /* If it was successful -  free memory and return result */
                if (Result)
                {
                    RtlFreeHeap(RtlGetProcessHeap(), 0, PathBuffer);
                    return Result;
                }
            }

            /* Free allocated buffer */
            RtlFreeHeap(RtlGetProcessHeap(), 0, PathBuffer);
        }
    }

    /* Call the Ex version of the API */
    return LoadLibraryExA(lpLibFileName, NULL, 0);
}

/*
 * @implemented
 */
HINSTANCE
WINAPI
DECLSPEC_HOTPATCH
LoadLibraryExA(LPCSTR lpLibFileName,
               HANDLE hFile,
               DWORD dwFlags)
{
    PUNICODE_STRING FileNameW;

    /* Convert file name to unicode */
    if (!(FileNameW = Basep8BitStringToStaticUnicodeString(lpLibFileName)))
        return NULL;

    /* And call W version of the API */
    return LoadLibraryExW(FileNameW->Buffer, hFile, dwFlags);
}

/*
 * @implemented
 */
HINSTANCE
WINAPI
DECLSPEC_HOTPATCH
LoadLibraryW(LPCWSTR lpLibFileName)
{
    /* Call Ex version of the API */
    return LoadLibraryExW(lpLibFileName, NULL, 0);
}


static
NTSTATUS
BasepLoadLibraryAsDatafile(PWSTR Path, LPCWSTR Name, DWORD Flags, HMODULE *hModule)
{
    WCHAR FilenameW[MAX_PATH];
    HANDLE hFile = INVALID_HANDLE_VALUE;
    HANDLE hMapping;
    NTSTATUS Status;
    PVOID lpBaseAddress = NULL;
    SIZE_T ViewSize = 0;
    BOOLEAN AsImage = (Flags & LOAD_LIBRARY_AS_IMAGE_RESOURCE) != 0;
    BOOLEAN Exclusive = !AsImage && (Flags & LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE) != 0;
    PIMAGE_NT_HEADERS NtHeaders;
    //PUNICODE_STRING OriginalName;
    //UNICODE_STRING dotDLL = RTL_CONSTANT_STRING(L".DLL");

    /* Zero out handle value */
    *hModule = 0;

    DPRINT("BasepLoadLibraryAsDatafile(%S %S %p)\n", Path, Name, hModule);

    /*Status = RtlDosApplyFileIsolationRedirection_Ustr(TRUE,
                                                      Name,
                                                      &dotDLL,
                                                      RedirName,
                                                      RedirName2,
                                                      &OriginalName2,
                                                      NULL,
                                                      NULL,
                                                      NULL);*/

    /* Try to search for it */
    if (!SearchPathW(Path,
                     Name,
                     L".DLL",
                     sizeof(FilenameW) / sizeof(FilenameW[0]),
                     FilenameW,
                     NULL))
    {
        /* Return last status value directly */
        return NtCurrentTeb()->LastStatusValue;
    }

    /* Open this file we found */
    hFile = CreateFileW(FilenameW,
                        GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_DELETE,
                        NULL,
                        OPEN_EXISTING,
                        0,
                        0);

    /* If opening failed - return last status value */
    if (hFile == INVALID_HANDLE_VALUE) return NtCurrentTeb()->LastStatusValue;

    /* Create file mapping: an image mapping is never executed, it only gives the resources their RVAs */
    hMapping = CreateFileMappingW(hFile, NULL, PAGE_READONLY | (AsImage ? SEC_IMAGE : 0), 0, 0, NULL);

    /* Close the file handle, unless the file stays locked for the life of the module */
    if (!Exclusive) CloseHandle(hFile);

    /* If creating file mapping failed - return last status value */
    if (!hMapping)
    {
        Status = NtCurrentTeb()->LastStatusValue;
        if (Exclusive) CloseHandle(hFile);
        return Status;
    }

    /* Map view of section */
    Status = NtMapViewOfSection(hMapping,
                                NtCurrentProcess(),
                                &lpBaseAddress,
                                0,
                                0,
                                0,
                                &ViewSize,
                                ViewShare,
                                0,
                                PAGE_READONLY);

    /* Close handle to the section */
    CloseHandle(hMapping);

    /* If mapping view of section failed - return last status value */
    if (!NT_SUCCESS(Status))
    {
        if (Exclusive) CloseHandle(hFile);
        return Status;
    }

    /* Make sure it's a valid PE file, whose NT headers lie inside the view */
    if (!NT_SUCCESS(RtlImageNtHeaderEx(0, lpBaseAddress, ViewSize, &NtHeaders)))
    {
        /* Unmap the view and return failure status */
        UnmapViewOfFile(lpBaseAddress);
        if (Exclusive) CloseHandle(hFile);
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    /* The file stays open while the exclusive module exists */
    if (Exclusive && !BasepAddExclusiveDatafile(lpBaseAddress, hFile))
    {
        UnmapViewOfFile(lpBaseAddress);
        CloseHandle(hFile);
        return STATUS_NO_MEMORY;
    }

    /* Set the tag bit of the handle: bit 0 is a data-file module, bit 1 an image-resource module */
    *hModule = (HMODULE)((ULONG_PTR)lpBaseAddress | (AsImage ? 2 : 1));

    /* Load alternate resource module */
    //LdrLoadAlternateResourceModule(*hModule, FilenameW);

    return STATUS_SUCCESS;
}

/*
 * @implemented
 */
HINSTANCE
WINAPI
DECLSPEC_HOTPATCH
LoadLibraryExW(LPCWSTR lpLibFileName,
               HANDLE hFile,
               DWORD dwFlags)
{
    UNICODE_STRING DllName;
    HINSTANCE hInst;
    NTSTATUS Status;
    PWSTR SearchPath = NULL;
    ULONG DllCharacteristics = 0, SearchFlags;
    BOOL FreeString = FALSE;

    /* The flags above bit 15 do not exist (measured on Windows) */
    if (dwFlags & ~BASEP_LOAD_LIBRARY_VALID_FLAGS)
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return NULL;
    }

    /* An exclusive data file is a data file by itself: the two flags do not go together (Windows) */
    if ((dwFlags & LOAD_LIBRARY_AS_DATAFILE) && (dwFlags & LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE))
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return NULL;
    }

    /* Check for any flags LdrLoadDll might be interested in */
    if (dwFlags & DONT_RESOLVE_DLL_REFERENCES)
    {
        /* Tell LDR to treat it as an EXE */
        DllCharacteristics = IMAGE_FILE_EXECUTABLE_IMAGE;
    }

    /* Build up a unicode dll name from null-terminated string */
    RtlInitUnicodeString(&DllName, (LPWSTR)lpLibFileName);

    /* Lazy-initialize BasepExeLdrEntry */
    if (!BasepExeLdrEntry)
        LdrEnumerateLoadedModules(0, BasepLocateExeLdrEntry, NtCurrentPeb()->ImageBaseAddress);

    /* Check if that module is our exe*/
    if (BasepExeLdrEntry && !(dwFlags & BASEP_LOAD_LIBRARY_NO_EXECUTE) &&
        DllName.Length == BasepExeLdrEntry->FullDllName.Length)
    {
        /* Lengths match and it's not a datafile, so perform name comparison */
        if (RtlEqualUnicodeString(&DllName, &BasepExeLdrEntry->FullDllName, TRUE))
        {
            /* That's us! */
            return BasepExeLdrEntry->DllBase;
        }
    }

    /* Check for trailing spaces and remove them if necessary */
    if (DllName.Buffer[DllName.Length/sizeof(WCHAR) - 1] == L' ')
    {
        RtlCreateUnicodeString(&DllName, (LPWSTR)lpLibFileName);
        while (DllName.Length > sizeof(WCHAR) &&
            DllName.Buffer[DllName.Length/sizeof(WCHAR) - 1] == L' ')
        {
            DllName.Length -= sizeof(WCHAR);
        }
        DllName.Buffer[DllName.Length/sizeof(WCHAR)] = UNICODE_NULL;
        FreeString = TRUE;
    }

    /* Compute the load path: from the search flags of the call, those of SetDefaultDllDirectories or the usual order */
    SearchFlags = BasepGetDllSearchFlags(dwFlags);
    if (SearchFlags && (dwFlags & LOAD_WITH_ALTERED_SEARCH_PATH) &&
        !(dwFlags & (BASEP_LOAD_LIBRARY_SEARCH_MASK | BASEP_LOAD_LIBRARY_SEARCH_SYSTEM32_NO_FORWARDER)) &&
        BasepIsFullPathName(DllName.Buffer))
    {
        /* The default directories of the process do not take the altered search path of a full path away */
        SearchFlags = 0;
    }

    if (SearchFlags)
    {
        /* The search flags are a search of their own, the altered search path is another order */
        if (dwFlags & LOAD_WITH_ALTERED_SEARCH_PATH)
            Status = STATUS_INVALID_PARAMETER;
        else
            SearchPath = BasepComputeDllSearchFlagsPath(SearchFlags, DllName.Buffer, &Status);
        if (!SearchPath)
        {
            BaseSetLastNTError(Status);
            if (FreeString) RtlFreeUnicodeString(&DllName);
            return NULL;
        }
    }
    else
    {
        /* The current directory is not searched when the call says it is only safe in the safe load list: none is kept */
        SearchPath = ((dwFlags & BASEP_LOAD_LIBRARY_SAFE_CURRENT_DIRS) ? BaseComputeProcessDllPathNoCurrent : BaseComputeProcessDllPath)(
                                               (dwFlags & LOAD_WITH_ALTERED_SEARCH_PATH) ? DllName.Buffer : NULL,
                                               NULL);
        if (!SearchPath)
        {
            /* Getting DLL path failed, so set last error, free mem and return */
            BaseSetLastNTError(STATUS_NO_MEMORY);
            if (FreeString) RtlFreeUnicodeString(&DllName);
            return NULL;
        }
    }

    if (!(dwFlags & BASEP_LOAD_LIBRARY_NO_EXECUTE) && (SharedUserData->NtMajorVersion >= 10))
    {
        /* Windows 10 kernel32 has no exception frame around the loader call (VERBUMP B5) */
        Status = LdrLoadDll(SearchPath,
                            &DllCharacteristics,
                            &DllName,
                            (PVOID*)&hInst);
        goto done;
    }

    _SEH2_TRY
    {
        if (dwFlags & BASEP_LOAD_LIBRARY_NO_EXECUTE)
        {
            /* If the image is loaded as a datafile, try to get its handle */
            Status = LdrGetDllHandleEx(0, SearchPath, NULL, &DllName, (PVOID*)&hInst);
            if (!NT_SUCCESS(Status))
            {
                /* It's not loaded yet - so map it for its contents, without running anything */
                Status = BasepLoadLibraryAsDatafile(SearchPath, DllName.Buffer, dwFlags, &hInst);
            }
            _SEH2_YIELD(goto done;)
        }

        /* Call the API Properly */
        Status = LdrLoadDll(SearchPath,
                            &DllCharacteristics,
                            &DllName,
                            (PVOID*)&hInst);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    } _SEH2_END;


done:
    /* Free SearchPath buffer */
    RtlFreeHeap(RtlGetProcessHeap(), 0, SearchPath);

    /* Free DllName string if it was dynamically allocated */
    if (FreeString) RtlFreeUnicodeString(&DllName);

    /* Set last error in failure case */
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("LoadLibraryExW(%ls) failing with status %lx\n", lpLibFileName, Status);
        BaseSetLastNTError(Status);
        return NULL;
    }

    /* Return loaded module handle */
    return hInst;
}


/*
 * @implemented
 */
FARPROC
WINAPI
GetProcAddress(HMODULE hModule, LPCSTR lpProcName)
{
    ANSI_STRING ProcedureName, *ProcNamePtr = NULL;
    FARPROC fnExp = NULL;
    NTSTATUS Status;
    PVOID hMapped;
    ULONG Ordinal = 0;

    if ((ULONG_PTR)lpProcName > MAXUSHORT)
    {
        /* Look up by name */
        RtlInitAnsiString(&ProcedureName, (LPSTR)lpProcName);
        ProcNamePtr = &ProcedureName;
    }
    else
    {
        /* Look up by ordinal */
        Ordinal = PtrToUlong(lpProcName);
    }

    /* Map provided handle */
    hMapped = BasepMapModuleHandle(hModule, FALSE);

    /* Get the proc address */
    Status = LdrGetProcedureAddress(hMapped,
                                    ProcNamePtr,
                                    Ordinal,
                                    (PVOID*)&fnExp);

    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return NULL;
    }

    /* Check for a special case when returned pointer is
       the same as image's base address */
    if (fnExp == hMapped)
    {
        /* Set correct error code */
        if (HIWORD(lpProcName) != 0)
            BaseSetLastNTError(STATUS_ENTRYPOINT_NOT_FOUND);
        else
            BaseSetLastNTError(STATUS_ORDINAL_NOT_FOUND);

        return NULL;
    }

    /* All good, return procedure pointer */
    return fnExp;
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
FreeLibrary(HINSTANCE hLibModule)
{
    NTSTATUS Status;
    PIMAGE_NT_HEADERS NtHeaders;

    if (LDR_IS_RESOURCE(hLibModule))
    {
        /* This is a data-file or image-resource module, check if it's a valid one */
        NtHeaders = RtlImageNtHeader(BASEP_DATAFILE_VIEW(hLibModule));

        if (NtHeaders)
        {
            /* Unmap view */
            Status = NtUnmapViewOfSection(NtCurrentProcess(), BASEP_DATAFILE_VIEW(hLibModule));

            /* Unload alternate resource module */
            LdrUnloadAlternateResourceModule(hLibModule);

            /* An exclusive data file is unlocked with its last view */
            if (NT_SUCCESS(Status)) BasepReleaseExclusiveDatafile(BASEP_DATAFILE_VIEW(hLibModule));
        }
        else
            Status = STATUS_INVALID_IMAGE_FORMAT;
    }
    else
    {
        /* Just unload it */
        Status = LdrUnloadDll((PVOID)hLibModule);
    }

    /* Check what kind of status we got */
    if (!NT_SUCCESS(Status))
    {
        /* Set last error */
        BaseSetLastNTError(Status);

        /* Return failure */
        return FALSE;
    }

    /* Return success */
    return TRUE;
}


/*
 * @implemented
 */
VOID
WINAPI
FreeLibraryAndExitThread(HMODULE hLibModule,
                         DWORD dwExitCode)
{

    if (LDR_IS_RESOURCE(hLibModule))
    {
        /* This is a data-file or image-resource module */
        if (RtlImageNtHeader(BASEP_DATAFILE_VIEW(hLibModule)))
        {
            /* Unmap view */
            NtUnmapViewOfSection(NtCurrentProcess(), BASEP_DATAFILE_VIEW(hLibModule));

            /* Unload alternate resource module */
            LdrUnloadAlternateResourceModule(hLibModule);

            /* An exclusive data file is unlocked with its last view */
            BasepReleaseExclusiveDatafile(BASEP_DATAFILE_VIEW(hLibModule));
        }
    }
    else
    {
        /* Just unload it */
        LdrUnloadDll((PVOID)hLibModule);
    }

    /* Exit thread */
    ExitThread(dwExitCode);
}


/*
 * @implemented
 *
 * Like Windows (XP and later): when the name does not fit, it is truncated to
 * nSize - 1 characters plus a terminating zero, the return value is nSize and
 * the last error is ERROR_INSUFFICIENT_BUFFER. A success clears the last error.
 */
DWORD
WINAPI
GetModuleFileNameA(HINSTANCE hModule,
                   LPSTR lpFilename,
                   DWORD nSize)
{
    UNICODE_STRING FilenameW;
    ANSI_STRING FilenameA;
    NTSTATUS Status;
    DWORD Length, LengthW, LastError, BufferChars;
    BOOLEAN Truncated;

    if (nSize == 0)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }

    /* A module path never needs more than 32K characters */
    BufferChars = min(nSize, 0x8000);

    /* Allocate a unicode buffer */
    FilenameW.Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, BufferChars * sizeof(WCHAR));
    if (!FilenameW.Buffer)
    {
        BaseSetLastNTError(STATUS_NO_MEMORY);
        return 0;
    }

    /* Call unicode API */
    LengthW = GetModuleFileNameW(hModule, FilenameW.Buffer, BufferChars);
    LastError = GetLastError();
    if (LengthW == 0)
    {
        /* Failure: the last error is already set */
        RtlFreeHeap(RtlGetProcessHeap(), 0, FilenameW.Buffer);
        return 0;
    }

    /* A truncated string is zero terminated and counted with the zero */
    Truncated = (LastError == ERROR_INSUFFICIENT_BUFFER);
    if (Truncated) LengthW--;
    FilenameW.Length = (USHORT)(LengthW * sizeof(WCHAR));
    FilenameW.MaximumLength = FilenameW.Length + sizeof(WCHAR);

    /* Convert to ansi string */
    Status = BasepUnicodeStringTo8BitString(&FilenameA, &FilenameW, TRUE);
    RtlFreeHeap(RtlGetProcessHeap(), 0, FilenameW.Buffer);
    if (!NT_SUCCESS(Status))
    {
        /* Set last error and return failure */
        BaseSetLastNTError(Status);
        return 0;
    }

    if (!Truncated && FilenameA.Length < nSize)
    {
        /* Copy with the terminating zero */
        Length = FilenameA.Length;
        RtlMoveMemory(lpFilename, FilenameA.Buffer, Length);
        lpFilename[Length] = ANSI_NULL;
        SetLastError(ERROR_SUCCESS);
    }
    else
    {
        /* Truncate, keep the terminating zero */
        Length = nSize;
        RtlMoveMemory(lpFilename, FilenameA.Buffer, min(FilenameA.Length, nSize - 1));
        lpFilename[min(FilenameA.Length, nSize - 1)] = ANSI_NULL;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
    }

    /* Free ansi filename */
    RtlFreeAnsiString(&FilenameA);

    /* Return length copied */
    return Length;
}

/*
 * @implemented
 */
DWORD
WINAPI
GetModuleFileNameW(HINSTANCE hModule,
                   LPWSTR lpFilename,
                   DWORD nSize)
{
    PLIST_ENTRY ModuleListHead, Entry;
    PLDR_DATA_TABLE_ENTRY Module;
    ULONG Length = 0, NameChars;
    ULONG_PTR Cookie = 0;
    BOOLEAN Locked = FALSE;
    DWORD LastError = ERROR_MOD_NOT_FOUND;
    PPEB Peb;

    hModule = BasepMapModuleHandle(hModule, FALSE);

    _SEH2_TRY
    {
        /* We don't use per-thread cur dir now */
        //PRTL_PERTHREAD_CURDIR PerThreadCurdir = (PRTL_PERTHREAD_CURDIR)teb->NtTib.SubSystemTib;

        Peb = NtCurrentPeb ();

        /* Acquire a loader lock */
        LdrLockLoaderLock(LDR_LOCK_LOADER_LOCK_FLAG_RAISE_ON_ERRORS, NULL, &Cookie);
        Locked = TRUE;

        /* Traverse the module list */
        ModuleListHead = &Peb->Ldr->InLoadOrderModuleList;
        Entry = ModuleListHead->Flink;
        while (Entry != ModuleListHead)
        {
            Module = CONTAINING_RECORD(Entry, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);

            /* Check if this is the requested module */
            if (Module->DllBase == (PVOID)hModule)
            {
                NameChars = Module->FullDllName.Length / sizeof(WCHAR);

                if (nSize == 0)
                {
                    /* Nothing can be written */
                    Length = 0;
                    LastError = ERROR_INSUFFICIENT_BUFFER;
                }
                else if (nSize > NameChars)
                {
                    /* It fits, with the terminating zero */
                    RtlMoveMemory(lpFilename, Module->FullDllName.Buffer, NameChars * sizeof(WCHAR));
                    lpFilename[NameChars] = UNICODE_NULL;
                    Length = NameChars;
                    LastError = ERROR_SUCCESS;
                }
                else
                {
                    /* Truncate to nSize - 1 characters and a zero, return nSize */
                    RtlMoveMemory(lpFilename, Module->FullDllName.Buffer, (nSize - 1) * sizeof(WCHAR));
                    lpFilename[nSize - 1] = UNICODE_NULL;
                    Length = nSize;
                    LastError = ERROR_INSUFFICIENT_BUFFER;
                }

                /* Break out of the loop */
                break;
            }

            /* Advance to the next entry */
            Entry = Entry->Flink;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        LastError = RtlNtStatusToDosError(_SEH2_GetExceptionCode());
        Length = 0;
    } _SEH2_END

    /* Release the loader lock */
    if (Locked) LdrUnlockLoaderLock(LDR_UNLOCK_LOADER_LOCK_FLAG_RAISE_ON_ERRORS, Cookie);

    SetLastError(LastError);
    return Length;
}

/* LdrFlags: LDR_GET_DLL_HANDLE_EX_UNCHANGED_REFCOUNT, or 0 / LDR_GET_DLL_HANDLE_EX_PIN to take a reference on the module
   found in the same step (a module cannot go away between the lookup and the reference) */
static
HMODULE
GetModuleHandleForUnicodeString(PUNICODE_STRING ModuleName, ULONG LdrFlags)
{
    NTSTATUS Status;
    PVOID Module;
    LPWSTR DllPath;

    /* Try to get a handle with a magic value of 1 for DllPath */
    Status = LdrGetDllHandleEx(LdrFlags, (LPWSTR)1, NULL, ModuleName, &Module);

    /* If that succeeded - we're done */
    if (NT_SUCCESS(Status)) return Module;

    /* If not, then the path should be computed */
    DllPath = BaseComputeProcessDllPath(NULL, NULL);
    if (!DllPath)
    {
        Status = STATUS_NO_MEMORY;
    }
    else
    {
        _SEH2_TRY
        {
            Status = LdrGetDllHandleEx(LdrFlags, DllPath, NULL, ModuleName, &Module);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Fail with the SEH error */
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    /* Free the DllPath */
    RtlFreeHeap(RtlGetProcessHeap(), 0, DllPath);

    /* In case of error set last win32 error and return NULL */
    if (!NT_SUCCESS(Status))
    {
        DPRINT("Failure acquiring DLL module '%wZ' handle, Status 0x%08X\n", ModuleName, Status);
        BaseSetLastNTError(Status);
        Module = 0;
    }

    /* Return module */
    return (HMODULE)Module;
}

/*
 * A counted reference to the module that contains Address, found at *Module by RtlPcToFileHeader without a lock. The
 * lookup and the reference are two steps: the module found can be unloaded, and another one loaded at its base, in
 * between. Once the reference is taken the module at that base stays loaded, so the answer holds when that module
 * still contains the address. Otherwise the reference is given back and both steps are done again under the loader
 * lock, which keeps every module where it is. A pin cannot be given back: it is always taken under the loader lock.
 */
static
NTSTATUS
BasepAddRefModuleByAddress(DWORD dwPublicFlags, PVOID Address, PVOID *Module)
{
    NTSTATUS Status, Status2;
    ULONG_PTR Cookie;
    PVOID Base;

    if (!(dwPublicFlags & GET_MODULE_HANDLE_EX_FLAG_PIN))
    {
        Status = LdrAddRefDll(0, *Module);
        if (NT_SUCCESS(Status))
        {
            if (RtlPcToFileHeader(Address, &Base) == *Module)
                return Status;
            LdrUnloadDll(*Module);
        }
    }

    Status = LdrLockLoaderLock(0, NULL, &Cookie);
    if (!NT_SUCCESS(Status))
        return Status;
    *Module = RtlPcToFileHeader(Address, &Base);
    if (*Module)
        Status = LdrAddRefDll((dwPublicFlags & GET_MODULE_HANDLE_EX_FLAG_PIN) ? LDR_ADDREF_DLL_PIN : 0, *Module);
    else
        Status = STATUS_DLL_NOT_FOUND;
    Status2 = LdrUnlockLoaderLock(0, Cookie);
    ASSERT(NT_SUCCESS(Status2));
    return Status;
}

/*
 * No loader lock here: a lookup by name takes its reference in ntdll in the same step as the lookup
 * (LdrGetDllHandleEx), a lookup by address takes it with LdrAddRefDll, and both wait for the loader lock only when
 * the load count of the module changes (a pinned module is answered at once, as on Windows).
 */
BOOLEAN
WINAPI
BasepGetModuleHandleExW(DWORD dwPublicFlags, LPCWSTR lpwModuleName, HMODULE *phModule)
{
    NTSTATUS Status = STATUS_SUCCESS;
    HANDLE hModule = NULL;
    UNICODE_STRING ModuleNameU;
    DWORD dwValid;
    ULONG LdrFlags;
    BOOLEAN Redirected = FALSE; // FIXME

    /* Validate parameters */
    dwValid = BasepGetModuleHandleExParameterValidation(dwPublicFlags, lpwModuleName, phModule);
    ASSERT(dwValid == BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_CONTINUE);

    if (dwPublicFlags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT)
        LdrFlags = LDR_GET_DLL_HANDLE_EX_UNCHANGED_REFCOUNT;
    else if (dwPublicFlags & GET_MODULE_HANDLE_EX_FLAG_PIN)
        LdrFlags = LDR_GET_DLL_HANDLE_EX_PIN;
    else
        LdrFlags = 0;

    if (!(dwPublicFlags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS))
    {
        /* Create a unicode string out of module name */
        RtlInitUnicodeString(&ModuleNameU, lpwModuleName);

        // FIXME: Do some redirected DLL stuff?
        if (Redirected)
        {
            UNIMPLEMENTED;
        }

        if (!hModule)
        {
            /* The reference (or the pin) is taken with the lookup */
            hModule = GetModuleHandleForUnicodeString(&ModuleNameU, LdrFlags);
            if (!hModule)
            {
                /* Last error is already set, so just return failure by setting status */
                Status = STATUS_DLL_NOT_FOUND;
                goto quickie;
            }
        }
    }
    else
    {
        /* Perform Pc to file header to get module instance */
        hModule = (HMODULE)RtlPcToFileHeader((PVOID)lpwModuleName,
                                             (PVOID*)&hModule);

        /* Check if it succeeded */
        if (!hModule)
        {
            /* Set "dll not found" status and quit */
            Status = STATUS_DLL_NOT_FOUND;
            goto quickie;
        }

        /* Check if changing reference is not forbidden */
        if (!(dwPublicFlags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT))
        {
            /* Add reference to the DLL that contains the address */
            Status = BasepAddRefModuleByAddress(dwPublicFlags, (PVOID)lpwModuleName, (PVOID*)&hModule);
        }
    }

quickie:
    /* Set last error in case of failure */
    if (!NT_SUCCESS(Status))
        BaseSetLastNTError(Status);

    /* Set the module handle to the caller */
    if (phModule) *phModule = hModule;

    /* Return TRUE on success and FALSE otherwise */
    return NT_SUCCESS(Status);
}

/*
 * @implemented
 */
HMODULE
WINAPI
DECLSPEC_HOTPATCH
GetModuleHandleA(LPCSTR lpModuleName)
{
    PUNICODE_STRING ModuleNameW;
    PTEB pTeb = NtCurrentTeb();

    /* Check if we have no name to convert */
    if (!lpModuleName)
        return ((HMODULE)pTeb->ProcessEnvironmentBlock->ImageBaseAddress);

    /* Convert module name to unicode */
    ModuleNameW = Basep8BitStringToStaticUnicodeString(lpModuleName);

    /* Call W version if conversion was successful */
    if (ModuleNameW)
        return GetModuleHandleW(ModuleNameW->Buffer);

    /* Return failure */
    return 0;
}


/*
 * @implemented
 */
HMODULE
WINAPI
GetModuleHandleW(LPCWSTR lpModuleName)
{
    HMODULE hModule;
    BOOLEAN Success;

    /* If current module is requested - return it right away */
    if (!lpModuleName)
        return ((HMODULE)NtCurrentPeb()->ImageBaseAddress);

    /* Use common helper routine */
    Success = BasepGetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                      lpModuleName,
                                      &hModule);

    /* If it wasn't successful - return NULL */
    if (!Success) hModule = NULL;

    /* Return the handle */
    return hModule;
}


/*
 * @implemented
 */
BOOL
WINAPI
GetModuleHandleExW(IN DWORD dwFlags,
                   IN LPCWSTR lpwModuleName  OPTIONAL,
                   OUT HMODULE* phModule)
{
    DWORD dwValid;
    BOOL Ret;

    /* Validate parameters */
    dwValid = BasepGetModuleHandleExParameterValidation(dwFlags, lpwModuleName, phModule);

    /* If result is invalid parameter - return failure */
    if (dwValid == BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_ERROR) return FALSE;

    /* If result is 2, there is no need to do anything - return success. */
    if (dwValid == BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_SUCCESS) return TRUE;

    /*
     * A lookup that leaves the reference count alone needs no loader lock: the address ranges of the loaded
     * modules answer lock-free (RtlPcToFileHeader), and a lookup by name holds only the loader's module list
     * lock (LdrGetDllHandle). Nor does a counted lookup of a pinned module (the executable, the DLLs it imports):
     * its count does not change. Windows returns at once while another thread holds the loader lock; waiting for
     * it here deadlocks a program that calls this while it holds one of its own locks, against a thread that
     * loads or unloads a DLL and needs that lock from a DLL entry point (Firefox at shutdown, NSPR with its
     * thread detach). A counted lookup of a module that is not pinned still waits for the loader lock in ntdll.
     */
    Ret = BasepGetModuleHandleExW(dwFlags,
                                  lpwModuleName,
                                  phModule);

    return Ret;
}

/*
 * @implemented
 */
BOOL
WINAPI
GetModuleHandleExA(IN DWORD dwFlags,
                   IN LPCSTR lpModuleName OPTIONAL,
                   OUT HMODULE* phModule)
{
    PUNICODE_STRING lpModuleNameW;
    DWORD dwValid;
    BOOL Ret;

    /* Validate parameters */
    dwValid = BasepGetModuleHandleExParameterValidation(dwFlags, (LPCWSTR)lpModuleName, phModule);

    /* If result is invalid parameter - return failure */
    if (dwValid == BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_ERROR) return FALSE;

    /* If result is 2, there is no need to do anything - return success. */
    if (dwValid == BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_SUCCESS) return TRUE;

    /* Check if we don't need to convert the name */
    if (dwFlags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS)
    {
        /* Call the extended version of the API without conversion (no loader lock when the count stays: see GetModuleHandleExW) */
        Ret = BasepGetModuleHandleExW(dwFlags,
                                      (LPCWSTR)lpModuleName,
                                      phModule);
    }
    else
    {
        /* Convert module name to unicode */
        lpModuleNameW = Basep8BitStringToStaticUnicodeString(lpModuleName);

        /* Return FALSE if conversion failed */
        if (!lpModuleNameW) return FALSE;

        /* Call the extended version of the API (no loader lock when the count stays: see GetModuleHandleExW) */
        Ret = BasepGetModuleHandleExW(dwFlags,
                                      lpModuleNameW->Buffer,
                                      phModule);
    }

    /* Return result */
    return Ret;
}


/*
 * @implemented
 */
DWORD
WINAPI
LoadModule(LPCSTR lpModuleName,
           LPVOID lpParameterBlock)
{
    STARTUPINFOA StartupInfo;
    PROCESS_INFORMATION ProcessInformation;
    LOADPARMS32 *LoadParams;
    char FileName[MAX_PATH];
    LPSTR CommandLine;
    DWORD Length, Error;
    BOOL ProcessStatus;
    ANSI_STRING AnsiStr;
    UNICODE_STRING UnicStr;
    RTL_PATH_TYPE PathType;
    HANDLE Handle;

    LoadParams = (LOADPARMS32*)lpParameterBlock;

    /* Check load parameters */
    if (LoadParams->dwReserved || LoadParams->wMagicValue != 2)
    {
        /* Fail with invalid param error */
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return 0;
    }

    /* Search path */
    Length = SearchPathA(NULL, lpModuleName, ".exe", MAX_PATH, FileName, NULL);

    /* Check if path was found */
    if (Length && Length < MAX_PATH)
    {
        /* Build StartupInfo */
        RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));

        StartupInfo.cb = sizeof(STARTUPINFOA);
        StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
        StartupInfo.wShowWindow = LoadParams->wCmdShow;

        /* Allocate command line buffer */
        CommandLine = RtlAllocateHeap(RtlGetProcessHeap(),
                                      HEAP_ZERO_MEMORY,
                                      (ULONG)LoadParams->lpCmdLine[0] + Length + 2);

        /* Put module name there, then a space, and then copy provided command line,
           and null-terminate it */
        RtlCopyMemory(CommandLine, FileName, Length);
        CommandLine[Length] = ' ';
        RtlCopyMemory(&CommandLine[Length + 1], &LoadParams->lpCmdLine[1], (ULONG)LoadParams->lpCmdLine[0]);
        CommandLine[Length + 1 + (ULONG)LoadParams->lpCmdLine[0]] = 0;

        /* Create the process */
        ProcessStatus = CreateProcessA(FileName,
                                       CommandLine,
                                       NULL,
                                       NULL,
                                       FALSE,
                                       0,
                                       LoadParams->lpEnvAddress,
                                       NULL,
                                       &StartupInfo,
                                       &ProcessInformation);

        /* Free the command line buffer */
        RtlFreeHeap(RtlGetProcessHeap(), 0, CommandLine);

        if (!ProcessStatus)
        {
            /* Creating process failed, return right error code */
            Error = GetLastError();
            switch(Error)
            {
            case ERROR_BAD_EXE_FORMAT:
               return ERROR_BAD_FORMAT;

            case ERROR_FILE_NOT_FOUND:
            case ERROR_PATH_NOT_FOUND:
                return Error;
            }

            /* Return 0 otherwise */
            return 0;
        }

        /* Wait up to 30 seconds for the process to become idle */
        if (UserWaitForInputIdleRoutine)
        {
            UserWaitForInputIdleRoutine(ProcessInformation.hProcess, 30000);
        }

        /* Close handles */
        NtClose(ProcessInformation.hThread);
        NtClose(ProcessInformation.hProcess);

        /* Return magic success value (33) */
        return 33;
    }

    /* The path was not found, create an ansi string from
        the module name and convert it to unicode */
    RtlInitAnsiString(&AnsiStr, lpModuleName);
    if (!NT_SUCCESS(RtlAnsiStringToUnicodeString(&UnicStr,&AnsiStr,TRUE)))
        return ERROR_FILE_NOT_FOUND;

    /* Determine path type */
    PathType = RtlDetermineDosPathNameType_U(UnicStr.Buffer);

    /* Free the unicode module name */
    RtlFreeUnicodeString(&UnicStr);

    /* If it's a relative path, return file not found */
    if (PathType == RtlPathTypeRelative)
        return ERROR_FILE_NOT_FOUND;

    /* If not, try to open it */
    Handle = CreateFile(lpModuleName,
                        GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL,
                        OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL,
                        NULL);

    if (Handle != INVALID_HANDLE_VALUE)
    {
        /* Opening file succeeded for some reason, close the handle and return file not found anyway */
        CloseHandle(Handle);
        return ERROR_FILE_NOT_FOUND;
    }

    /* Return last error which CreateFile set during an attempt to open it */
    return GetLastError();
}

/*
 * @unimplemented
 */
FARPROC WINAPI DelayLoadFailureHook(LPCSTR pszDllName, LPCSTR pszProcName)
{
    STUB;
    return NULL;
}

/*
 * @unimplemented
 */
BOOL WINAPI UTRegister( HMODULE hModule, LPSTR lpsz16BITDLL,
                        LPSTR lpszInitName, LPSTR lpszProcName,
                        FARPROC *ppfn32Thunk, FARPROC pfnUT32CallBack,
                        LPVOID lpBuff )
{
    STUB;
    return 0;
}

/*
 * @unimplemented
 */
VOID WINAPI UTUnRegister( HMODULE hModule )
{
    STUB;
}

/*
 * @unimplemented
 */
BOOL
WINAPI
BaseQueryModuleData(IN LPSTR ModuleName,
                    IN LPSTR Unknown,
                    IN PVOID Unknown2,
                    IN PVOID Unknown3,
                    IN PVOID Unknown4)
{
    DPRINT1("BaseQueryModuleData called: %s %s %p %p %p\n",
            ModuleName,
            Unknown,
            Unknown2,
            Unknown3,
            Unknown4);
    return FALSE;
}

/*
 * @implemented
 */
NTSTATUS
WINAPI
BaseProcessInitPostImport(VOID)
{
    DPRINT("Post-init called\n");

    /* Check if this is a terminal server */
    if (SharedUserData->SuiteMask & VER_SUITE_TERMINAL)
    {
        /* Initialize TS pointers */
        return BasepInitializeTermsrvFpns();
    }

    /* FIXME: Initialize TS pointers */
    return STATUS_SUCCESS;
}

/* EOF */
