/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS NT User-Mode Library
 * FILE:            dll/ntdll/ldr/ldrutils.c
 * PURPOSE:         Internal Loader Utility Functions
 * PROGRAMMERS:     Alex Ionescu (alex@relsoft.net)
 *                  Aleksey Bragin (aleksey@reactos.org)
 */

/* INCLUDES *****************************************************************/

#include <ntdll.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

PLDR_DATA_TABLE_ENTRY LdrpLoadedDllHandleCache, LdrpGetModuleHandleCache;

BOOLEAN g_ShimsEnabled;
PVOID g_pShimEngineModule;
PVOID g_pfnSE_DllLoaded;
PVOID g_pfnSE_DllUnloaded;
PVOID g_pfnSE_InstallBeforeInit;
PVOID g_pfnSE_InstallAfterInit;
PVOID g_pfnSE_ProcessDying;

/* FUNCTIONS *****************************************************************/

NTSTATUS
NTAPI
LdrpAllocateUnicodeString(IN OUT PUNICODE_STRING StringOut,
                          IN ULONG Length)
{
    /* Sanity checks */
    ASSERT(StringOut);
    ASSERT(Length <= UNICODE_STRING_MAX_BYTES);

    /* Assume failure */
    StringOut->Length = 0;

    /* Make sure it's not mis-aligned */
    if (Length & 1)
    {
        /* Fail */
        StringOut->Buffer = NULL;
        StringOut->MaximumLength = 0;
        return STATUS_INVALID_PARAMETER;
    }

    /* Allocate the string*/
    StringOut->Buffer = RtlAllocateHeap(LdrpHeap,
                                        0,
                                        Length + sizeof(WCHAR));
    if (!StringOut->Buffer)
    {
        /* Fail */
        StringOut->MaximumLength = 0;
        return STATUS_NO_MEMORY;
    }

    /* Null-terminate it */
    StringOut->Buffer[Length / sizeof(WCHAR)] = UNICODE_NULL;

    /* Check if this is a maximum-sized string */
    if (Length != UNICODE_STRING_MAX_BYTES)
    {
        /* It's not, so set the maximum length to be one char more */
        StringOut->MaximumLength = (USHORT)Length + sizeof(UNICODE_NULL);
    }
    else
    {
        /* The length is already the maximum possible */
        StringOut->MaximumLength = UNICODE_STRING_MAX_BYTES;
    }

    /* Return success */
    return STATUS_SUCCESS;
}

VOID
NTAPI
LdrpFreeUnicodeString(IN PUNICODE_STRING StringIn)
{
    ASSERT(StringIn != NULL);

    /* If Buffer is not NULL - free it */
    if (StringIn->Buffer)
    {
        RtlFreeHeap(LdrpHeap, 0, StringIn->Buffer);
    }

    /* Zero it out */
    RtlInitEmptyUnicodeString(StringIn, NULL, 0);
}

BOOLEAN
NTAPI
LdrpCallInitRoutine(IN PDLL_INIT_ROUTINE EntryPoint,
                    IN PVOID BaseAddress,
                    IN ULONG Reason,
                    IN PVOID Context)
{
    /* Call the entry */
    return EntryPoint(BaseAddress, Reason, Context);
}

/* The name of an imported module as LdrpLoadImportModule looks it up: with the default extension when it has none.
   A count of the imports by another name than the one they were loaded by would miss the module */
static
NTSTATUS
LdrpImportNameToUnicode(
    _Inout_ PUNICODE_STRING Name,
    _In_ PANSI_STRING ImportName)
{
    const WCHAR *p;
    NTSTATUS Status;

    Status = RtlAnsiStringToUnicodeString(Name, ImportName, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    for (p = Name->Buffer + Name->Length / sizeof(WCHAR); p > Name->Buffer && p[-1] != L'\\'; p--)
    {
        if (p[-1] == L'.')
            return STATUS_SUCCESS;
    }

    if (Name->Length + LdrApiDefaultExtension.Length + sizeof(UNICODE_NULL) > Name->MaximumLength)
        return STATUS_NAME_TOO_LONG;
    return RtlAppendUnicodeStringToString(Name, &LdrApiDefaultExtension);
}

/* NOTE: This function is broken */
VOID
NTAPI
LdrpUpdateLoadCount3(IN PLDR_DATA_TABLE_ENTRY LdrEntry,
                     IN ULONG Flags,
                     OUT PUNICODE_STRING UpdateString)
{
    PIMAGE_BOUND_FORWARDER_REF NewImportForwarder;
    PIMAGE_BOUND_IMPORT_DESCRIPTOR FirstEntry;
    PIMAGE_BOUND_IMPORT_DESCRIPTOR BoundEntry;
    PIMAGE_IMPORT_DESCRIPTOR ImportEntry;
    PIMAGE_THUNK_DATA FirstThunk;
    PLDR_DATA_TABLE_ENTRY Entry;
    PUNICODE_STRING ImportNameUnic, RedirectedImportName;
    ANSI_STRING ImportNameAnsi;
    LPSTR ImportName;
    ULONG ImportSize;
    NTSTATUS Status;
    ULONG i;
    BOOLEAN RedirectedDll;
    RTL_CALLER_ALLOCATED_ACTIVATION_CONTEXT_STACK_FRAME_EXTENDED ActCtx;

    /* Set up the Act Ctx */
    ActCtx.Size = sizeof(ActCtx);
    ActCtx.Format = RTL_CALLER_ALLOCATED_ACTIVATION_CONTEXT_STACK_FRAME_FORMAT_WHISTLER;
    RtlZeroMemory(&ActCtx.Frame, sizeof(RTL_ACTIVATION_CONTEXT_STACK_FRAME));

    /* Activate the ActCtx */
    RtlActivateActivationContextUnsafeFast(&ActCtx,
                                           LdrEntry->EntryPointActivationContext);

    /* Check the action we need to perform */
    if ((Flags == LDRP_UPDATE_REFCOUNT) || (Flags == LDRP_UPDATE_PIN))
    {
        /* Make sure entry is not being loaded already */
        if (LdrEntry->Flags & LDRP_LOAD_IN_PROGRESS)
            goto done;

        LdrEntry->Flags |= LDRP_LOAD_IN_PROGRESS;
    }
    else if (Flags == LDRP_UPDATE_DEREFCOUNT)
    {
        /* Make sure the entry is not being unloaded already */
        if (LdrEntry->Flags & LDRP_UNLOAD_IN_PROGRESS)
            goto done;

        LdrEntry->Flags |= LDRP_UNLOAD_IN_PROGRESS;
    }

    /*
     * The import directory is image data: a malformed one (a name out of
     * the image, as LdrpWalkImportDescriptor may have failed on) must not
     * raise out of here, past the activation context frame on this stack.
     * The walk for the reference and the one for the dereference stop at
     * the same place
     */
    _SEH2_TRY
    {
        /* Go through all bound DLLs and dereference them */
        ImportNameUnic = &NtCurrentTeb()->StaticUnicodeString;

        /* Try to get the new import entry */
        FirstEntry = RtlImageDirectoryEntryToData(LdrEntry->DllBase,
                                                  TRUE,
                                                  IMAGE_DIRECTORY_ENTRY_BOUND_IMPORT,
                                                  &ImportSize);

        if (FirstEntry)
        {
            /* Set entry flags if refing/derefing */
            if (Flags == LDRP_UPDATE_REFCOUNT)
                LdrEntry->Flags |= LDRP_LOAD_IN_PROGRESS;
            else if (Flags == LDRP_UPDATE_DEREFCOUNT)
                LdrEntry->Flags |= LDRP_UNLOAD_IN_PROGRESS;

            BoundEntry = FirstEntry;
            while (BoundEntry->OffsetModuleName)
            {
                /* Get pointer to the current import name */
                ImportName = (LPSTR)FirstEntry + BoundEntry->OffsetModuleName;

                RtlInitAnsiString(&ImportNameAnsi, ImportName);
                Status = LdrpImportNameToUnicode(ImportNameUnic, &ImportNameAnsi);

                if (NT_SUCCESS(Status))
                {
                    RedirectedDll = FALSE;
                    RedirectedImportName = ImportNameUnic;

                    /* Check if the SxS Assemblies specify another file */
                    Status = LdrpApplyFileNameRedirection(
                        ImportNameUnic, &LdrApiDefaultExtension, UpdateString, NULL, &RedirectedImportName,
                        &RedirectedDll);

                    /* Check success */
                    if (NT_SUCCESS(Status) && RedirectedDll)
                    {
                        if (ShowSnaps)
                        {
                            DPRINT1("LDR: %Z got redirected to %wZ\n", &ImportNameAnsi, RedirectedImportName);
                        }
                    }

                    if (NT_SUCCESS(Status))
                    {
                        if (LdrpCheckForLoadedDll(NULL,
                                                  RedirectedImportName,
                                                  TRUE,
                                                  RedirectedDll,
                                                  &Entry))
                        {
                            if (Entry->LoadCount != 0xFFFF)
                            {
                                /* Perform the required action */
                                switch (Flags)
                                {
                                case LDRP_UPDATE_REFCOUNT:
                                    Entry->LoadCount++;
                                    break;
                                case LDRP_UPDATE_DEREFCOUNT:
                                    Entry->LoadCount--;
                                    break;
                                case LDRP_UPDATE_PIN:
                                    Entry->LoadCount = 0xFFFF;
                                    break;
                                }

                                /* Show snaps */
                                if (ShowSnaps)
                                {
                                    DPRINT1("LDR: Flags %lu  %wZ (%lx)\n", Flags, RedirectedImportName, Entry->LoadCount);
                                }
                            }

                            /* Recurse into this entry */
                            LdrpUpdateLoadCount3(Entry, Flags, UpdateString);
                        }
                        else if (RedirectedDll)
                        {
                            DPRINT1("LDR: LdrpCheckForLoadedDll failed for redirected dll %wZ\n", RedirectedImportName);
                        }
                    }
                    else
                    {
                        /* Unrecoverable SxS failure */
                        DPRINT1("LDR: LdrpApplyFileNameRedirection failed with status %x for dll %wZ\n", Status, ImportNameUnic);
                    }

                }

                /* Go through forwarders */
                NewImportForwarder = (PIMAGE_BOUND_FORWARDER_REF)(BoundEntry + 1);
                for (i = 0; i < BoundEntry->NumberOfModuleForwarderRefs; i++)
                {
                    ImportName = (LPSTR)FirstEntry + NewImportForwarder->OffsetModuleName;

                    RtlInitAnsiString(&ImportNameAnsi, ImportName);
                    Status = LdrpImportNameToUnicode(ImportNameUnic, &ImportNameAnsi);
                    if (NT_SUCCESS(Status))
                    {
                        RedirectedDll = FALSE;
                        RedirectedImportName = ImportNameUnic;

                        /* Check if the SxS Assemblies specify another file */
                        Status = LdrpApplyFileNameRedirection(
                            ImportNameUnic, &LdrApiDefaultExtension, UpdateString, NULL, &RedirectedImportName,
                            &RedirectedDll);

                        /* Check success */
                        if (NT_SUCCESS(Status) && RedirectedDll)
                        {
                            if (ShowSnaps)
                            {
                                DPRINT1("LDR: %Z got redirected to %wZ\n", &ImportNameAnsi, RedirectedImportName);
                            }
                        }

                        if (NT_SUCCESS(Status))
                        {
                            if (LdrpCheckForLoadedDll(NULL,
                                                      RedirectedImportName,
                                                      TRUE,
                                                      RedirectedDll,
                                                      &Entry))
                            {
                                if (Entry->LoadCount != 0xFFFF)
                                {
                                    /* Perform the required action */
                                    switch (Flags)
                                    {
                                    case LDRP_UPDATE_REFCOUNT:
                                        Entry->LoadCount++;
                                        break;
                                    case LDRP_UPDATE_DEREFCOUNT:
                                        Entry->LoadCount--;
                                        break;
                                    case LDRP_UPDATE_PIN:
                                        Entry->LoadCount = 0xFFFF;
                                        break;
                                    }

                                    /* Show snaps */
                                    if (ShowSnaps)
                                    {
                                        DPRINT1("LDR: Flags %lu  %wZ (%lx)\n", Flags, RedirectedImportName, Entry->LoadCount);
                                    }
                                }

                                /* Recurse into this entry */
                                LdrpUpdateLoadCount3(Entry, Flags, UpdateString);
                            }
                            else if (RedirectedDll)
                            {
                                DPRINT1("LDR: LdrpCheckForLoadedDll failed with status %x for redirected dll %wZ\n", Status, RedirectedImportName);
                            }
                        }
                        else
                        {
                            /* Unrecoverable SxS failure */
                            DPRINT1("LDR: LdrpApplyFileNameRedirection failed  with status %x for dll %wZ\n", Status, ImportNameUnic);
                        }

                    }

                    NewImportForwarder++;
                }

                BoundEntry = (PIMAGE_BOUND_IMPORT_DESCRIPTOR)NewImportForwarder;
            }

            /* We're done */
            _SEH2_LEAVE;
        }

        /* Check oldstyle import descriptor */
        ImportEntry = (PIMAGE_IMPORT_DESCRIPTOR)RtlImageDirectoryEntryToData(LdrEntry->DllBase,
                                                                             TRUE,
                                                                             IMAGE_DIRECTORY_ENTRY_IMPORT,
                                                                             &ImportSize);
        if (ImportEntry)
        {
            /* There is old one, so go through its entries */
            while (ImportEntry->Name && ImportEntry->FirstThunk)
            {
                FirstThunk = (PIMAGE_THUNK_DATA)((ULONG_PTR)LdrEntry->DllBase + ImportEntry->FirstThunk);

                /* Skip this entry if needed */
                if (!FirstThunk->u1.Function)
                {
                    ImportEntry++;
                    continue;
                }

                ImportName = (PSZ)((ULONG_PTR)LdrEntry->DllBase + ImportEntry->Name);

                RtlInitAnsiString(&ImportNameAnsi, ImportName);
                Status = LdrpImportNameToUnicode(ImportNameUnic, &ImportNameAnsi);
                if (NT_SUCCESS(Status))
                {
                    RedirectedDll = FALSE;
                    RedirectedImportName = ImportNameUnic;

                    /* Check if the SxS Assemblies specify another file */
                    Status = LdrpApplyFileNameRedirection(
                        ImportNameUnic, &LdrApiDefaultExtension, UpdateString, NULL, &RedirectedImportName, &RedirectedDll);

                    /* Check success */
                    if (NT_SUCCESS(Status) && RedirectedDll)
                    {
                        if (ShowSnaps)
                        {
                            DPRINT1("LDR: %Z got redirected to %wZ\n", &ImportNameAnsi, RedirectedImportName);
                        }
                    }

                    if (NT_SUCCESS(Status))
                    {
                        if (LdrpCheckForLoadedDll(NULL,
                                                  RedirectedImportName,
                                                  TRUE,
                                                  RedirectedDll,
                                                  &Entry))
                        {
                            if (Entry->LoadCount != 0xFFFF)
                            {
                                /* Perform the required action */
                                switch (Flags)
                                {
                                case LDRP_UPDATE_REFCOUNT:
                                    Entry->LoadCount++;
                                    break;
                                case LDRP_UPDATE_DEREFCOUNT:
                                    Entry->LoadCount--;
                                    break;
                                case LDRP_UPDATE_PIN:
                                    Entry->LoadCount = 0xFFFF;
                                    break;
                                }

                                /* Show snaps */
                                if (ShowSnaps)
                                {
                                    DPRINT1("LDR: Flags %lu  %wZ (%lx)\n", Flags, RedirectedImportName, Entry->LoadCount);
                                }
                            }

                            /* Recurse */
                            LdrpUpdateLoadCount3(Entry, Flags, UpdateString);
                        }
                        else if (RedirectedDll)
                        {
                            DPRINT1("LDR: LdrpCheckForLoadedDll failed for redirected dll %wZ\n", RedirectedImportName);
                        }

                    }
                    else
                    {
                        /* Unrecoverable SxS failure */
                        DPRINT1("LDR: LdrpApplyFileNameRedirection failed for dll %wZ\n", ImportNameUnic);
                    }
                }

                /* Go to the next entry */
                ImportEntry++;
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        DPRINT1("LDR: Exception 0x%lx updating the load count of the imports of %wZ\n",
                _SEH2_GetExceptionCode(), &LdrEntry->BaseDllName);
    }
    _SEH2_END;

done:
    /* Release the context */
    RtlDeactivateActivationContextUnsafeFast(&ActCtx);
}

VOID
NTAPI
LdrpUpdateLoadCount2(IN PLDR_DATA_TABLE_ENTRY LdrEntry,
                     IN ULONG Flags)
{
    WCHAR Buffer[MAX_PATH];
    UNICODE_STRING UpdateString;

    /* Setup the string and call the extended API */
    RtlInitEmptyUnicodeString(&UpdateString, Buffer, sizeof(Buffer));
    LdrpUpdateLoadCount3(LdrEntry, Flags, &UpdateString);
}

VOID
NTAPI
LdrpCallTlsInitializers(IN PLDR_DATA_TABLE_ENTRY LdrEntry,
                        IN ULONG Reason)
{
    PIMAGE_TLS_DIRECTORY TlsDirectory;
    PIMAGE_TLS_CALLBACK *Array, Callback;
    ULONG Size;

    /* Get the TLS Directory */
    TlsDirectory = RtlImageDirectoryEntryToData(LdrEntry->DllBase,
                                                TRUE,
                                                IMAGE_DIRECTORY_ENTRY_TLS,
                                                &Size);

    /* Protect against invalid pointers */
    _SEH2_TRY
    {
        /* Make sure it's valid */
        if (TlsDirectory)
        {
            /* Get the array */
            Array = (PIMAGE_TLS_CALLBACK *)TlsDirectory->AddressOfCallBacks;
            if (Array)
            {
                /* Display debug */
                if (ShowSnaps)
                {
                    DPRINT1("LDR: Tls Callbacks Found. Imagebase %p Tls %p CallBacks %p\n",
                            LdrEntry->DllBase, TlsDirectory, Array);
                }

                /* Loop the array */
                while (*Array)
                {
                    /* Get the TLS Entrypoint */
                    Callback = *Array++;

                    /* Display debug */
                    if (ShowSnaps)
                    {
                        DPRINT1("LDR: Calling Tls Callback Imagebase %p Function %p\n",
                                LdrEntry->DllBase, Callback);
                    }

                    /* Call it */
                    LdrpCallInitRoutine((PDLL_INIT_ROUTINE)Callback,
                                        LdrEntry->DllBase,
                                        Reason,
                                        NULL);
                }
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        DPRINT1("LDR: Exception 0x%x during Tls Callback(%u) for %wZ\n",
                _SEH2_GetExceptionCode(), Reason, &LdrEntry->BaseDllName);
    }
    _SEH2_END;
}

NTSTATUS
NTAPI
LdrpCodeAuthzCheckDllAllowed(IN PUNICODE_STRING FullName,
                             IN HANDLE DllHandle)
{
    /* Not implemented */
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
LdrpCreateDllSection(IN PUNICODE_STRING FullName,
                     IN HANDLE DllHandle,
                     IN PULONG DllCharacteristics OPTIONAL,
                     OUT PHANDLE SectionHandle)
{
    HANDLE FileHandle;
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    ULONG_PTR HardErrorParameters[1];
    ULONG Response;
    SECTION_IMAGE_INFORMATION SectionImageInfo;

    /* Check if we don't already have a handle */
    if (!DllHandle)
    {
        /* Create the object attributes */
        InitializeObjectAttributes(&ObjectAttributes,
                                   FullName,
                                   OBJ_CASE_INSENSITIVE,
                                   NULL,
                                   NULL);

        /* Open the DLL */
        Status = NtOpenFile(&FileHandle,
                            SYNCHRONIZE | FILE_EXECUTE | FILE_READ_DATA,
                            &ObjectAttributes,
                            &IoStatusBlock,
                            FILE_SHARE_READ | FILE_SHARE_DELETE,
                            FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);

        /* Check if we failed */
        if (!NT_SUCCESS(Status))
        {
            /* Attempt to open for execute only */
            Status = NtOpenFile(&FileHandle,
                                SYNCHRONIZE | FILE_EXECUTE,
                                &ObjectAttributes,
                                &IoStatusBlock,
                                FILE_SHARE_READ | FILE_SHARE_DELETE,
                                FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);

            /* Check if this failed too */
            if (!NT_SUCCESS(Status))
            {
                /* Show debug message */
                if (ShowSnaps)
                {
                    DPRINT1("LDR: LdrpCreateDllSection - NtOpenFile failed; status = %x\n",
                            Status);
                }

                /* Make sure to return an expected status code */
                if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
                {
                    /* Callers expect this instead */
                    Status = STATUS_DLL_NOT_FOUND;
                }

                /* Return an empty section handle */
                *SectionHandle = NULL;
                return Status;
            }
        }
    }
    else
    {
        /* Use the handle we already have */
        FileHandle = DllHandle;
    }

    /* Create a section for the DLL */
    Status = NtCreateSection(SectionHandle,
                             SECTION_MAP_READ | SECTION_MAP_EXECUTE |
                             SECTION_MAP_WRITE | SECTION_QUERY,
                             NULL,
                             NULL,
                             PAGE_EXECUTE,
                             SEC_IMAGE,
                             FileHandle);

    /* If mapping failed, raise a hard error */
    if (!NT_SUCCESS(Status))
    {
        /* Forget the handle */
        *SectionHandle = NULL;

        /* Give the DLL name */
        HardErrorParameters[0] = (ULONG_PTR)FullName;

        /* Raise the error */
        ZwRaiseHardError(STATUS_INVALID_IMAGE_FORMAT,
                         1,
                         1,
                         HardErrorParameters,
                         OptionOk,
                         &Response);

        /* Increment the error count */
        if (LdrpInLdrInit) LdrpFatalHardErrorCount++;

        goto Exit;
    }

    /* Check for Safer restrictions */
    if (!DllCharacteristics ||
        !(*DllCharacteristics & IMAGE_FILE_SYSTEM))
    {
        /* Make sure it's executable */
        Status = ZwQuerySection(*SectionHandle,
                                SectionImageInformation,
                                &SectionImageInfo,
                                sizeof(SECTION_IMAGE_INFORMATION),
                                NULL);
        if (NT_SUCCESS(Status))
        {
            /* Bypass the check for .NET images */
            if (!(SectionImageInfo.LoaderFlags & IMAGE_LOADER_FLAGS_COMPLUS))
            {
                /* Check with Safer */
                Status = LdrpCodeAuthzCheckDllAllowed(FullName, DllHandle);
                if (!NT_SUCCESS(Status) && (Status != STATUS_NOT_FOUND))
                {
                    /* Show debug message */
                    if (ShowSnaps)
                    {
                        DPRINT1("LDR: Loading of (%wZ) blocked by Winsafer\n",
                                &FullName);
                    }

                    /* Failure case, close section handle */
                    NtClose(*SectionHandle);
                    *SectionHandle = NULL;
                }
            }
        }
        else
        {
            /* Failure case, close section handle */
            NtClose(*SectionHandle);
            *SectionHandle = NULL;
        }
    }

Exit:
    /* Close the file handle, we don't need it */
    NtClose(FileHandle);

    /* Return status */
    return Status;
}

/* NOTE: This function is totally b0rked and doesn't handle the parameters/functionality it should */
BOOLEAN
NTAPI
LdrpResolveDllName(PWSTR DllPath,
                   PWSTR DllName,
                   PUNICODE_STRING FullDllName,
                   PUNICODE_STRING BaseDllName)
{
    PWCHAR NameBuffer, p1, p2 = 0;
    ULONG Length;
    ULONG BufSize = 500;

    /* Allocate space for full DLL name */
    FullDllName->Buffer = RtlAllocateHeap(LdrpHeap, 0, BufSize + sizeof(UNICODE_NULL));
    if (!FullDllName->Buffer) return FALSE;

    Length = RtlDosSearchPath_U(DllPath ? DllPath : LdrpDefaultPath.Buffer,
                                DllName,
                                NULL,
                                BufSize,
                                FullDllName->Buffer,
                                &BaseDllName->Buffer);

    if (!Length || Length > BufSize)
    {
        if (ShowSnaps)
        {
            DPRINT1("LDR: LdrResolveDllName - Unable to find ");
            DPRINT1("%ws from %ws\n", DllName, DllPath ? DllPath : LdrpDefaultPath.Buffer);
        }

        LdrpFreeUnicodeString(FullDllName);
        return FALSE;
    }

    /* Construct full DLL name */
    FullDllName->Length = Length;
    FullDllName->MaximumLength = FullDllName->Length + sizeof(UNICODE_NULL);

    /* Allocate a new buffer */
    NameBuffer = RtlAllocateHeap(LdrpHeap, 0, FullDllName->MaximumLength);
    if (!NameBuffer)
    {
        RtlFreeHeap(LdrpHeap, 0, FullDllName->Buffer);
        return FALSE;
    }

    /* Copy over the contents from the previous one and free it */
    RtlCopyMemory(NameBuffer, FullDllName->Buffer, FullDllName->MaximumLength);
    RtlFreeHeap(LdrpHeap, 0, FullDllName->Buffer);
    FullDllName->Buffer = NameBuffer;

    /* Find last backslash */
    p1 = FullDllName->Buffer;
    while (*p1)
    {
        if (*p1++ == L'\\')
        {
            p2 = p1;
        }
    }

    /* If found, set p1 to it, otherwise p1 points to the beginning of DllName */
    if (p2)
        p1 = p2;
    else
        p1 = DllName;

    p2 = p1;

    /* Calculate remaining length */
    while (*p1) ++p1;

    /* Construct base DLL name */
    BaseDllName->Length = (ULONG_PTR)p1 - (ULONG_PTR)p2;
    BaseDllName->MaximumLength = BaseDllName->Length + sizeof(UNICODE_NULL);
    BaseDllName->Buffer = RtlAllocateHeap(LdrpHeap, 0, BaseDllName->MaximumLength);

    if (!BaseDllName->Buffer)
    {
        RtlFreeHeap(LdrpHeap, 0, NameBuffer);
        return FALSE;
    }

    /* Copy base dll name to the new buffer */
    RtlMoveMemory(BaseDllName->Buffer,
                  p2,
                  BaseDllName->Length);

    /* Null-terminate the string */
    BaseDllName->Buffer[BaseDllName->Length / sizeof(WCHAR)] = 0;

    return TRUE;
}

PVOID
NTAPI
LdrpFetchAddressOfEntryPoint(IN PVOID ImageBase)
{
    PIMAGE_NT_HEADERS NtHeaders;
    ULONG_PTR EntryPoint = 0;

    /* Get entry point offset from NT headers */
    NtHeaders = RtlImageNtHeader(ImageBase);
    if (NtHeaders)
    {
        /* Add image base */
        EntryPoint = NtHeaders->OptionalHeader.AddressOfEntryPoint;
        if (EntryPoint) EntryPoint += (ULONG_PTR)ImageBase;
    }

    /* Return calculated pointer (or zero in case of failure) */
    return (PVOID)EntryPoint;
}

/* NOTE: This function is partially missing SxS */
NTSTATUS
NTAPI
LdrpCheckForKnownDll(PWSTR DllName,
                     PUNICODE_STRING FullDllName,
                     PUNICODE_STRING BaseDllName,
                     HANDLE *SectionHandle)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Section = NULL;
    UNICODE_STRING DllNameUnic;
    NTSTATUS Status;
    PCHAR p1;
    PWCHAR p2;

    /* Zero initialize provided parameters */
    if (SectionHandle) *SectionHandle = 0;

    if (FullDllName)
    {
        FullDllName->Length = 0;
        FullDllName->MaximumLength = 0;
        FullDllName->Buffer = NULL;
    }

    if (BaseDllName)
    {
        BaseDllName->Length = 0;
        BaseDllName->MaximumLength = 0;
        BaseDllName->Buffer = NULL;
    }

    /* If any of these three params are missing then fail */
    if (!SectionHandle || !FullDllName || !BaseDllName)
        return STATUS_INVALID_PARAMETER;

    /* Check the Loader Lock */
    LdrpEnsureLoaderLockIsHeld();

    /* Upgrade DllName to a unicode string */
    RtlInitUnicodeString(&DllNameUnic, DllName);

    /* FIXME: Missing RtlComputePrivatizedDllName_U related functionality */

    /* Get the activation context */
    Status = RtlFindActivationContextSectionString(0,
                                                   NULL,
                                                   ACTIVATION_CONTEXT_SECTION_DLL_REDIRECTION,
                                                   &DllNameUnic,
                                                   NULL);

    /* Check if it's a SxS or not */
    if (Status == STATUS_SXS_SECTION_NOT_FOUND ||
        Status == STATUS_SXS_KEY_NOT_FOUND)
    {
        /* NOTE: Here it's beneficial to allocate one big unicode string
                 using LdrpAllocateUnicodeString instead of fragmenting the heap
                 with two allocations as it's done now. */

        /* Set up BaseDllName */
        BaseDllName->Length = DllNameUnic.Length;
        BaseDllName->MaximumLength = DllNameUnic.MaximumLength;
        BaseDllName->Buffer = RtlAllocateHeap(LdrpHeap,
                                              0,
                                              DllNameUnic.MaximumLength);
        if (!BaseDllName->Buffer)
        {
            Status = STATUS_NO_MEMORY;
            goto Failure;
        }

        /* Copy the contents there */
        RtlMoveMemory(BaseDllName->Buffer, DllNameUnic.Buffer, DllNameUnic.MaximumLength);

        /* Set up FullDllName */
        FullDllName->Length = LdrpKnownDllPath.Length + BaseDllName->Length + sizeof(WCHAR);
        FullDllName->MaximumLength = FullDllName->Length + sizeof(UNICODE_NULL);
        FullDllName->Buffer = RtlAllocateHeap(LdrpHeap, 0, FullDllName->MaximumLength);
        if (!FullDllName->Buffer)
        {
            Status = STATUS_NO_MEMORY;
            goto Failure;
        }

        RtlMoveMemory(FullDllName->Buffer, LdrpKnownDllPath.Buffer, LdrpKnownDllPath.Length);

        /* Put a slash there */
        p1 = (PCHAR)FullDllName->Buffer + LdrpKnownDllPath.Length;
        p2 = (PWCHAR)p1;
        *p2++ = (WCHAR)'\\';
        p1 = (PCHAR)p2;

        /* Set up DllNameUnic for a relative path */
        DllNameUnic.Buffer = (PWSTR)p1;
        DllNameUnic.Length = BaseDllName->Length;
        DllNameUnic.MaximumLength = DllNameUnic.Length + sizeof(UNICODE_NULL);

        /* Copy the contents */
        RtlMoveMemory(p1, BaseDllName->Buffer, BaseDllName->MaximumLength);

        /* There are all names, init attributes and open the section */
        InitializeObjectAttributes(&ObjectAttributes,
                                   &DllNameUnic,
                                   OBJ_CASE_INSENSITIVE,
                                   LdrpKnownDllObjectDirectory,
                                   NULL);

        /*
         * An image view is copy-on-write: mapping it needs no write access to
         * the section (LdrpMapDll maps a known DLL PAGE_EXECUTE_WRITECOPY). The
         * KnownDlls sections are SYSTEM's and carry no label (Medium): a process
         * below Medium is refused SECTION_MAP_WRITE on them by the label, and
         * would load no known DLL at all.
         */
        Status = NtOpenSection(&Section,
                               SECTION_MAP_READ | SECTION_MAP_EXECUTE,
                               &ObjectAttributes);
        if (!NT_SUCCESS(Status))
        {
            /* Clear status in case it was just not found */
            if (Status == STATUS_OBJECT_NAME_NOT_FOUND) Status = STATUS_SUCCESS;
            goto Failure;
        }

        /* Pass section handle to the caller and return success */
        *SectionHandle = Section;
        return STATUS_SUCCESS;
    }

Failure:
    /* Close section object if it was opened */
    if (Section) NtClose(Section);

    /* Free string resources */
    if (BaseDllName->Buffer) RtlFreeHeap(LdrpHeap, 0, BaseDllName->Buffer);
    if (FullDllName->Buffer) RtlFreeHeap(LdrpHeap, 0, FullDllName->Buffer);

    /* Return status */
    return Status;
}

NTSTATUS
NTAPI
LdrpSetProtection(PVOID ViewBase,
                  BOOLEAN Restore)
{
    PIMAGE_NT_HEADERS NtHeaders;
    PIMAGE_SECTION_HEADER Section;
    NTSTATUS Status;
    PVOID SectionBase;
    SIZE_T SectionSize;
    ULONG NewProtection, OldProtection, Characteristics, i;

    /* Get the NT headers */
    NtHeaders = RtlImageNtHeader(ViewBase);
    if (!NtHeaders) return STATUS_INVALID_IMAGE_FORMAT;

    /* Compute address of the first section header */
    Section = IMAGE_FIRST_SECTION(NtHeaders);

    /* Go through all sections */
    for (i = 0; i < NtHeaders->FileHeader.NumberOfSections; i++)
    {
        /*
         * Check for read-only non-zero section. A read-only *shared* section
         * (IMAGE_SCN_MEM_SHARED without IMAGE_SCN_MEM_WRITE, as Qt6Core emits
         * for .qtmimed) is not mapped copy-on-write, so its protection cannot
         * be raised (STATUS_SECTION_PROTECTION), and a read-only section holds
         * no fixups anyway: leave it alone, or the relocation of the whole
         * image fails.
         */
        Characteristics = Section->Characteristics;
        if (!(Characteristics & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE)))
        {
            /* No explicit protection: the same defaults as the section mapper (Mm) */
            if (Characteristics & IMAGE_SCN_CNT_CODE)
                Characteristics |= IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;
            if (Characteristics & (IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_CNT_UNINITIALIZED_DATA))
                Characteristics |= IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE;
        }

        if ((Section->SizeOfRawData) &&
            !(Characteristics & (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_SHARED)))
        {
            /* Check if we are setting or restoring protection */
            if (Restore)
            {
                /*
                 * Back to what the section declares, as Windows does:
                 * execute+read is PAGE_EXECUTE_READ (a code page of a relocated
                 * image must not turn into the execute-only PAGE_EXECUTE, which
                 * hooking and JIT code reject), execute alone PAGE_EXECUTE,
                 * and anything else PAGE_READONLY.
                 */
                if (Characteristics & IMAGE_SCN_MEM_EXECUTE)
                {
                    NewProtection = (Characteristics & IMAGE_SCN_MEM_READ) ?
                                    PAGE_EXECUTE_READ : PAGE_EXECUTE;
                }
                else
                {
                    NewProtection = PAGE_READONLY;
                }

                /*
                 * No PAGE_NOCACHE for a section with IMAGE_SCN_MEM_NOT_CACHED: a protection change of an image view
                 * refuses the caching modifiers (Windows 10, measured: ERROR_INVALID_PARAMETER for PAGE_READONLY |
                 * PAGE_NOCACHE on an image page), and the image would fail to load. Whether Windows honours
                 * IMAGE_SCN_MEM_NOT_CACHED for a user image in another way is not measured (VERIFY ON ORACLE).
                 */
            }
            else
            {
                /* Enable write access */
                NewProtection = PAGE_READWRITE;
            }

            /* Get the section VA */
            SectionBase = (PVOID)((ULONG_PTR)ViewBase + Section->VirtualAddress);
            SectionSize = Section->SizeOfRawData;
            if (SectionSize)
            {
                /* Set protection */
                Status = ZwProtectVirtualMemory(NtCurrentProcess(),
                                                &SectionBase,
                                                &SectionSize,
                                                NewProtection,
                                                &OldProtection);
                if (!NT_SUCCESS(Status)) return Status;
            }
        }

        /* Move to the next section */
        Section++;
    }

    /* Flush instruction cache if necessary */
    if (Restore) ZwFlushInstructionCache(NtCurrentProcess(), NULL, 0);
    return STATUS_SUCCESS;
}

#ifdef _WIN64
/*
 * An IL-only .NET assembly built for any CPU is a PE32 file. A 64-bit runtime (CoreCLR) loads it with LoadLibraryEx
 * and reads it as data, and Windows serves that: the loader rewrites the mapped headers to PE32+ (the machine stays
 * i386), and it neither relocates the image, nor snaps its imports (mscoree.dll), nor calls its x86 entry stub.
 * The same goes for such an executable, which Windows starts as a 64-bit process (LdrpInitializeProcess).
 * Returns TRUE when the image was such an assembly and its headers are now PE32+.
 */
BOOLEAN
LdrpCorFixupIlOnlyImage(
    _In_ PVOID ViewBase,
    _In_ PIMAGE_NT_HEADERS NtHeaders)
{
    PIMAGE_NT_HEADERS32 Nt32 = (PIMAGE_NT_HEADERS32)NtHeaders;
    PIMAGE_NT_HEADERS64 Nt64 = (PIMAGE_NT_HEADERS64)NtHeaders;
    IMAGE_OPTIONAL_HEADER32 Opt32;
    IMAGE_OPTIONAL_HEADER64 Opt64;
    PIMAGE_SECTION_HEADER Sections;
    PIMAGE_COR20_HEADER Cor;
    ULONG Directories, CorRva, CorSize, CorFlags, i;
    ULONG_PTR HeaderEnd;
    PVOID ProtectBase;
    SIZE_T ProtectSize;
    ULONG OldProtect;
    NTSTATUS Status;

    if (Nt32->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        Nt32->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
    {
        return FALSE;
    }

    /* The COM descriptor must be there and say IL-only, not 32-bit only */
    Directories = min(Nt32->OptionalHeader.NumberOfRvaAndSizes, IMAGE_NUMBEROF_DIRECTORY_ENTRIES);
    if (Directories <= IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR ||
        Nt32->FileHeader.SizeOfOptionalHeader <
            FIELD_OFFSET(IMAGE_OPTIONAL_HEADER32, DataDirectory) + Directories * sizeof(IMAGE_DATA_DIRECTORY))
    {
        return FALSE;
    }
    CorRva = Nt32->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR].VirtualAddress;
    CorSize = Nt32->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR].Size;
    if (!CorRva || CorSize < sizeof(IMAGE_COR20_HEADER) ||
        Nt32->OptionalHeader.SizeOfImage < sizeof(IMAGE_COR20_HEADER) ||
        CorRva > Nt32->OptionalHeader.SizeOfImage - sizeof(IMAGE_COR20_HEADER))
    {
        return FALSE;
    }
    /* The descriptor can lie in a part of the image that is not mapped */
    Cor = (PIMAGE_COR20_HEADER)((ULONG_PTR)ViewBase + CorRva);
    _SEH2_TRY
    {
        CorFlags = Cor->Flags;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        CorFlags = 0;
    }
    _SEH2_END;

    /* Windows loads it in a 64-bit process only if it does not require 32 bits, whether or not it prefers them */
    if (!(CorFlags & COMIMAGE_FLAGS_ILONLY) || (CorFlags & COMIMAGE_FLAGS_32BITREQUIRED))
        return FALSE;

    /* A PE32 TLS directory is not converted, and the image does not start: Windows ends the process with
       STATUS_INVALID_IMAGE_FORMAT before the loader's breakpoint, with or without callbacks */
    if (Directories > IMAGE_DIRECTORY_ENTRY_TLS &&
        Nt32->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS].VirtualAddress &&
        Nt32->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS].Size)
    {
        return FALSE;
    }

    /* The wider headers must still fit in the header page, below the first section */
    Sections = IMAGE_FIRST_SECTION(Nt32);
    HeaderEnd = (ULONG_PTR)Nt64 + FIELD_OFFSET(IMAGE_NT_HEADERS64, OptionalHeader) + sizeof(IMAGE_OPTIONAL_HEADER64) +
                Nt32->FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER) - (ULONG_PTR)ViewBase;
    if (HeaderEnd > PAGE_SIZE)
        return FALSE;
    for (i = 0; i < Nt32->FileHeader.NumberOfSections; i++)
    {
        if (Sections[i].VirtualAddress < HeaderEnd)
            return FALSE;
    }

    Opt32 = Nt32->OptionalHeader;
    RtlZeroMemory(&Opt64, sizeof(Opt64));
    Opt64.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    Opt64.MajorLinkerVersion = Opt32.MajorLinkerVersion;
    Opt64.MinorLinkerVersion = Opt32.MinorLinkerVersion;
    Opt64.SizeOfCode = Opt32.SizeOfCode;
    Opt64.SizeOfInitializedData = Opt32.SizeOfInitializedData;
    Opt64.SizeOfUninitializedData = Opt32.SizeOfUninitializedData;
    Opt64.AddressOfEntryPoint = Opt32.AddressOfEntryPoint;
    Opt64.BaseOfCode = Opt32.BaseOfCode;
    Opt64.ImageBase = Opt32.ImageBase;
    Opt64.SectionAlignment = Opt32.SectionAlignment;
    Opt64.FileAlignment = Opt32.FileAlignment;
    Opt64.MajorOperatingSystemVersion = Opt32.MajorOperatingSystemVersion;
    Opt64.MinorOperatingSystemVersion = Opt32.MinorOperatingSystemVersion;
    Opt64.MajorImageVersion = Opt32.MajorImageVersion;
    Opt64.MinorImageVersion = Opt32.MinorImageVersion;
    Opt64.MajorSubsystemVersion = Opt32.MajorSubsystemVersion;
    Opt64.MinorSubsystemVersion = Opt32.MinorSubsystemVersion;
    Opt64.Win32VersionValue = Opt32.Win32VersionValue;
    Opt64.SizeOfImage = Opt32.SizeOfImage;
    Opt64.SizeOfHeaders = Opt32.SizeOfHeaders;
    Opt64.CheckSum = Opt32.CheckSum;
    Opt64.Subsystem = Opt32.Subsystem;
    Opt64.DllCharacteristics = Opt32.DllCharacteristics;
    Opt64.SizeOfStackReserve = Opt32.SizeOfStackReserve;
    Opt64.SizeOfStackCommit = Opt32.SizeOfStackCommit;
    Opt64.SizeOfHeapReserve = Opt32.SizeOfHeapReserve;
    Opt64.SizeOfHeapCommit = Opt32.SizeOfHeapCommit;
    Opt64.LoaderFlags = Opt32.LoaderFlags;
    Opt64.NumberOfRvaAndSizes = Directories;
    for (i = 0; i < Directories; i++)
        Opt64.DataDirectory[i] = Opt32.DataDirectory[i];
    /* The directories are copied as they are. Measured on Windows 10 22H2: the LOAD_CONFIG directory of such an image
       stays as the file has it, and an image with a TLS directory does not start (see the check above). */

    /* The header page of an image view is read-only; the write makes it a private copy */
    ProtectBase = ViewBase;
    ProtectSize = PAGE_SIZE;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &ProtectBase, &ProtectSize, PAGE_READWRITE, &OldProtect);
    if (!NT_SUCCESS(Status))
        return FALSE;

    /* The section table moves up behind the wider optional header */
    RtlMoveMemory(&Nt64->OptionalHeader + 1,
                  Sections,
                  Nt32->FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER));
    Nt64->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    Nt64->OptionalHeader = Opt64;

    ProtectBase = ViewBase;
    ProtectSize = PAGE_SIZE;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &ProtectBase, &ProtectSize, OldProtect, &OldProtect);
    if (!NT_SUCCESS(Status))
    {
        /* The headers are PE32+ now and the page is a private copy of this process: go on, but say so */
        DPRINT1("LDR: cannot restore the protection of the converted headers at %p (%08lx)\n", ViewBase, Status);
    }
    return TRUE;
}
#endif

/* NOTE: Not yet reviewed */
NTSTATUS
NTAPI
LdrpMapDll(IN PWSTR SearchPath OPTIONAL,
           IN PWSTR DllPath2,
           IN PWSTR DllName OPTIONAL,
           IN PULONG DllCharacteristics,
           IN BOOLEAN Static,
           IN BOOLEAN Redirect,
           OUT PLDR_DATA_TABLE_ENTRY *DataTableEntry)
{
    PTEB Teb = NtCurrentTeb();
    PPEB Peb = NtCurrentPeb();
    PWCHAR p1 = DllName;
    WCHAR TempChar;
    BOOLEAN KnownDll = FALSE;
    UNICODE_STRING FullDllName, BaseDllName;
    HANDLE SectionHandle = NULL, DllHandle = 0;
    UNICODE_STRING NtPathDllName;
    ULONG_PTR HardErrorParameters[2];
    UNICODE_STRING HardErrorDllName, HardErrorDllPath;
    ULONG Response;
    SIZE_T ViewSize = 0;
    PVOID ViewBase = NULL;
    PVOID ArbitraryUserPointer;
    PIMAGE_NT_HEADERS NtHeaders;
    NTSTATUS HardErrorStatus, Status;
    BOOLEAN OverlapDllFound = FALSE;
    ULONG_PTR ImageBase, ImageEnd;
    PLIST_ENTRY ListHead, NextEntry;
    PLDR_DATA_TABLE_ENTRY CandidateEntry, LdrEntry;
    ULONG_PTR CandidateBase, CandidateEnd;
    UNICODE_STRING OverlapDll;
    BOOLEAN RelocatableDll = TRUE;
    UNICODE_STRING IllegalDll;
    PVOID RelocData;
    ULONG RelocDataSize = 0;
    BOOLEAN CorIlOnly = FALSE;

    // FIXME: AppCompat stuff is missing

    if (ShowSnaps)
    {
        DPRINT1("LDR: LdrpMapDll: Image Name %ws, Search Path %ws\n",
                DllName,
                SearchPath ? SearchPath : L"");
    }

    /* Check if we have a known dll directory */
    if (LdrpKnownDllObjectDirectory && Redirect == FALSE)
    {
        /* Check if the path is full */
        while (*p1)
        {
            TempChar = *p1++;
            if (TempChar == '\\' || TempChar == '/' )
            {
                /* Complete path, don't do Known Dll lookup */
                goto SkipCheck;
            }
        }

        /* Try to find a Known DLL */
        Status = LdrpCheckForKnownDll(DllName,
                                      &FullDllName,
                                      &BaseDllName,
                                      &SectionHandle);

        if (!NT_SUCCESS(Status) && (Status != STATUS_DLL_NOT_FOUND))
        {
            /* Failure */
            DbgPrintEx(DPFLTR_LDR_ID,
                       DPFLTR_ERROR_LEVEL,
                       "LDR: %s - call to LdrpCheckForKnownDll(\"%ws\", ...) failed with status %x\n",
                        __FUNCTION__,
                        DllName,
                        Status);

            return Status;
        }
    }

SkipCheck:

    /* Check if the Known DLL Check returned something */
    if (!SectionHandle)
    {
        /* It didn't, so try to resolve the name now */
        if (LdrpResolveDllName(SearchPath,
                               DllName,
                               &FullDllName,
                               &BaseDllName))
        {
            /* Got a name, display a message */
            if (ShowSnaps)
            {
                DPRINT1("LDR: Loading (%s) %wZ\n",
                        Static ? "STATIC" : "DYNAMIC",
                        &FullDllName);
            }

            /* Convert to NT Name */
            if (!RtlDosPathNameToNtPathName_U(FullDllName.Buffer,
                                              &NtPathDllName,
                                              NULL,
                                              NULL))
            {
                /* Path was invalid */
                return STATUS_OBJECT_PATH_SYNTAX_BAD;
            }

            /* Create a section for this dLL */
            Status = LdrpCreateDllSection(&NtPathDllName,
                                          DllHandle,
                                          DllCharacteristics,
                                          &SectionHandle);

            /* Free the NT Name */
            RtlFreeHeap(RtlGetProcessHeap(), 0, NtPathDllName.Buffer);

            /* If we failed */
            if (!NT_SUCCESS(Status))
            {
                /* Free the name strings and return */
                LdrpFreeUnicodeString(&FullDllName);
                LdrpFreeUnicodeString(&BaseDllName);
                return Status;
            }
        }
        else
        {
            /*
             * We couldn't resolve the name, is this a static load?
             *
             * Only a missing import of the process itself is fatal, so only
             * then is the "Unable To Locate Component" error raised. Windows
             * does not raise it when a DLL is loaded later (LoadLibrary) and
             * one of its imports is missing: the load fails with
             * STATUS_DLL_NOT_FOUND and the caller gets ERROR_MOD_NOT_FOUND.
             * The error would block the loading thread until somebody
             * closes the message box.
             */
            if (Static && LdrpInLdrInit)
            {
                /*
                 * This is BAD! Static loads are CRITICAL. Bugcheck!
                 * Initialize the strings for the error
                 */
                RtlInitUnicodeString(&HardErrorDllName, DllName);
                RtlInitUnicodeString(&HardErrorDllPath,
                                     DllPath2 ? DllPath2 : LdrpDefaultPath.Buffer);

                /* Set them as error parameters */
                HardErrorParameters[0] = (ULONG_PTR)&HardErrorDllName;
                HardErrorParameters[1] = (ULONG_PTR)&HardErrorDllPath;

                /* Raise the hard error */
                NtRaiseHardError(STATUS_DLL_NOT_FOUND,
                                 2,
                                 0x00000003,
                                 HardErrorParameters,
                                 OptionOk,
                                 &Response);

                /* We're back, where we initializing? */
                if (LdrpInLdrInit) LdrpFatalHardErrorCount++;
            }

            /* Return failure */
            return STATUS_DLL_NOT_FOUND;
        }
    }
    else
    {
        /* We have a section handle, so this is a known dll */
        KnownDll = TRUE;
    }

    /* Stuff the image name in the TIB, for the debugger */
    ArbitraryUserPointer = Teb->NtTib.ArbitraryUserPointer;
    Teb->NtTib.ArbitraryUserPointer = FullDllName.Buffer;

    /*
     * Map the DLL. The protection of an image view comes from its sections;
     * the one given here only decides the access the section handle needs:
     * a known DLL's handle has read and execute access only
     */
    ViewBase = NULL;
    ViewSize = 0;
    Status = NtMapViewOfSection(SectionHandle,
                                NtCurrentProcess(),
                                &ViewBase,
                                0,
                                0,
                                NULL,
                                &ViewSize,
                                ViewShare,
                                0,
                                KnownDll ? PAGE_EXECUTE_WRITECOPY : PAGE_READWRITE);

    /* Restore */
    Teb->NtTib.ArbitraryUserPointer = ArbitraryUserPointer;

    /* Fail if we couldn't map it */
    if (!NT_SUCCESS(Status))
    {
        /* Close and return */
        NtClose(SectionHandle);
        return Status;
    }

    /* Get the NT Header */
    if (!(NtHeaders = RtlImageNtHeader(ViewBase)))
    {
        /* Invalid image, unmap, close handle and fail */
        NtUnmapViewOfSection(NtCurrentProcess(), ViewBase);
        NtClose(SectionHandle);
        return STATUS_INVALID_IMAGE_FORMAT;
    }

#ifdef _M_IX86
    /* A 32-bit process runs code of the i386 machine only. Under WoW64 the kernel maps an image of another machine
       (a 64-bit DLL) as if it were a relocatable one and says STATUS_IMAGE_NOT_AT_BASE, so the loader has to look at
       the machine itself: such a DLL is not loaded and its entry point is never called */
    if (NtHeaders->FileHeader.Machine != IMAGE_FILE_MACHINE_I386)
    {
        NtUnmapViewOfSection(NtCurrentProcess(), ViewBase);
        NtClose(SectionHandle);
        return STATUS_INVALID_IMAGE_FORMAT;
    }
#endif

#ifdef _WIN64
    /* An IL-only assembly for any CPU is loaded as data for the runtime. The kernel says the machine is not ours
       when the image has code, and it is not relocated either way. An import is no such load: Windows fails the
       image there, and its import tables are PE32 anyway */
    if (!Static &&
        (Status == STATUS_IMAGE_MACHINE_TYPE_MISMATCH || Status == STATUS_IMAGE_NOT_AT_BASE || Status == STATUS_SUCCESS) &&
        LdrpCorFixupIlOnlyImage(ViewBase, NtHeaders))
    {
        if (ShowSnaps)
        {
            DPRINT1("LDR: %wZ is an IL-only PE32 image, its headers are now PE32+\n", &FullDllName);
        }
        CorIlOnly = TRUE;
        Status = STATUS_SUCCESS;
    }
#endif

    /* Allocate an entry */
    if (!(LdrEntry = LdrpAllocateDataTableEntry(ViewBase)))
    {
        /* Invalid image, unmap, close handle and fail */
        NtUnmapViewOfSection(NtCurrentProcess(), ViewBase);
        NtClose(SectionHandle);
        return STATUS_NO_MEMORY;
    }

    /* Setup the entry */
    LdrEntry->Flags = Static ? LDRP_STATIC_LINK : 0;
    if (Redirect) LdrEntry->Flags |= LDRP_REDIRECTED;
    LdrEntry->LoadCount = 0;
    LdrEntry->FullDllName = FullDllName;
    LdrEntry->BaseDllName = BaseDllName;
    LdrEntry->EntryPoint = LdrpFetchAddressOfEntryPoint(LdrEntry->DllBase);

    /* Show debug message */
    if (ShowSnaps)
    {
        DPRINT1("LDR: LdrpMapDll: Full Name %wZ, Base Name %wZ\n",
                &FullDllName,
                &BaseDllName);
    }

    /* Insert this entry */
    LdrpInsertMemoryTableEntry(LdrEntry);

    /* Check for invalid CPU Image */
    if (Status == STATUS_IMAGE_MACHINE_TYPE_MISMATCH)
    {
        /* Load our header */
        PIMAGE_NT_HEADERS ImageNtHeader = RtlImageNtHeader(Peb->ImageBaseAddress);

        /* Assume defaults if we don't have to run the Hard Error path */
        HardErrorStatus = STATUS_SUCCESS;
        Response = ResponseCancel;

        /* Are we an NT 3.0 image? [Do these still exist? LOL -- IAI] */
        if (ImageNtHeader->OptionalHeader.MajorSubsystemVersion <= 3)
        {
            /* Reset the entrypoint, save our Dll Name */
            LdrEntry->EntryPoint = 0;
            HardErrorParameters[0] = (ULONG_PTR)&FullDllName;

            /* Raise the error */
            HardErrorStatus = ZwRaiseHardError(STATUS_IMAGE_MACHINE_TYPE_MISMATCH,
                                               1,
                                               1,
                                               HardErrorParameters,
                                               OptionOkCancel,
                                               &Response);
        }

        /* Check if the user pressed cancel */
        if (NT_SUCCESS(HardErrorStatus) && Response == ResponseCancel)
        {
            /* Remove the DLL from the lists */
            LdrpRemoveMemoryTableEntry(LdrEntry);

            /* Remove the LDR Entry */
            RtlFreeHeap(LdrpHeap, 0, LdrEntry );
            LdrpFreeUnicodeString(&FullDllName);
            LdrpFreeUnicodeString(&BaseDllName);

            /* Unmap and close section */
            NtUnmapViewOfSection(NtCurrentProcess(), ViewBase);
            NtClose(SectionHandle);

            /* Did we do a hard error? */
            if (ImageNtHeader->OptionalHeader.MajorSubsystemVersion <= 3)
            {
                /* Yup, so increase fatal error count if we are initializing */
                if (LdrpInLdrInit) LdrpFatalHardErrorCount++;
            }

            /* Return failure */
            return STATUS_INVALID_IMAGE_FORMAT;
        }
    }
    else
    {
        /* The image was valid. Is it a DLL? */
        if (NtHeaders->FileHeader.Characteristics & IMAGE_FILE_DLL)
        {
            /* Set the DLL Flag */
            LdrEntry->Flags |= LDRP_IMAGE_DLL;
        }

        /* If we're not a DLL, clear the entrypoint */
        if (!(LdrEntry->Flags & LDRP_IMAGE_DLL))
        {
            LdrEntry->EntryPoint = 0;
        }
    }

    /* Its x86 entry stub never runs and its imports stay unsnapped */
    if (CorIlOnly)
    {
        LdrEntry->Flags |= LDRP_COR_IMAGE;
        LdrEntry->EntryPoint = 0;
    }

#if (_WIN32_WINNT >= _WIN32_WINNT_VISTA) || (DLL_EXPORT_VERSION >= _WIN32_WINNT_VISTA)
    /* Only an image that stays loaded is announced */
    LdrpSendDllNotifications(LdrEntry, LDR_DLL_NOTIFICATION_REASON_LOADED);
#if (_WIN32_WINNT >= _WIN32_WINNT_WIN8)
    LdrEntry->Flags |= LDRP_LOAD_NOTIFICATIONS_SENT; /* LdrEntry->LoadNotificationsSent = TRUE; */
#endif
#endif

    /* Return it for the caller */
    *DataTableEntry = LdrEntry;

    /* Check if we loaded somewhere else */
    if (Status == STATUS_IMAGE_NOT_AT_BASE)
    {
        /* Write the flag */
        LdrEntry->Flags |= LDRP_IMAGE_NOT_AT_BASE;

        /* Find our region */
        ImageBase = (ULONG_PTR)NtHeaders->OptionalHeader.ImageBase;
        ImageEnd = ImageBase + ViewSize;

        DPRINT("LDR: LdrpMapDll Relocating Image Name %ws (%p-%p -> %p)\n", DllName, (PVOID)ImageBase, (PVOID)ImageEnd, ViewBase);

        /* Scan all the modules */
        ListHead = &Peb->Ldr->InLoadOrderModuleList;
        NextEntry = ListHead->Flink;
        while (NextEntry != ListHead)
        {
            /* Get the entry */
            CandidateEntry = CONTAINING_RECORD(NextEntry,
                                               LDR_DATA_TABLE_ENTRY,
                                               InLoadOrderLinks);
            NextEntry = NextEntry->Flink;

            /* Get the entry's bounds */
            CandidateBase = (ULONG_PTR)CandidateEntry->DllBase;
            CandidateEnd = CandidateBase + CandidateEntry->SizeOfImage;

            /* Make sure this entry isn't unloading */
            if (!CandidateEntry->InMemoryOrderLinks.Flink) continue;

            /* Check if our regions are colliding */
            if ((ImageBase >= CandidateBase && ImageBase <= CandidateEnd) ||
                (ImageEnd >= CandidateBase && ImageEnd <= CandidateEnd) ||
                (CandidateBase >= ImageBase && CandidateBase <= ImageEnd))
            {
                /* Found who is overlapping */
                OverlapDllFound = TRUE;
                OverlapDll = CandidateEntry->FullDllName;
                break;
            }
        }

        /* Check if we found the DLL overlapping with us */
        if (!OverlapDllFound)
        {
            /* It's not another DLL, it's memory already here */
            RtlInitUnicodeString(&OverlapDll, L"Dynamically Allocated Memory");
        }

        DPRINT("Overlapping DLL: %wZ\n", &OverlapDll);

        /* Are we dealing with a DLL? */
        if (LdrEntry->Flags & LDRP_IMAGE_DLL)
        {
            /* Check if relocs were stripped */
            if (!(NtHeaders->FileHeader.Characteristics & IMAGE_FILE_RELOCS_STRIPPED))
            {
                /* Get the relocation data */
                RelocData = RtlImageDirectoryEntryToData(ViewBase,
                                                         TRUE,
                                                         IMAGE_DIRECTORY_ENTRY_BASERELOC,
                                                         &RelocDataSize);

                /* Does the DLL not have any? */
                if (!RelocData && !RelocDataSize)
                {
                    /* We'll allow this and simply continue */
                    goto NoRelocNeeded;
                }
            }

            /* See if this is an Illegal DLL - IE: user32 and kernel32 */
            RtlInitUnicodeString(&IllegalDll,L"user32.dll");
            if (RtlEqualUnicodeString(&BaseDllName, &IllegalDll, TRUE))
            {
                /* Can't relocate user32 */
                RelocatableDll = FALSE;
            }
            else
            {
                RtlInitUnicodeString(&IllegalDll, L"kernel32.dll");
                if (RtlEqualUnicodeString(&BaseDllName, &IllegalDll, TRUE))
                {
                    /* Can't relocate kernel32 */
                    RelocatableDll = FALSE;
                }
            }

            /* Known DLLs are not allowed to be relocated */
            if (KnownDll && !RelocatableDll)
            {
                /* Setup for hard error */
                HardErrorParameters[0] = (ULONG_PTR)&IllegalDll;
                HardErrorParameters[1] = (ULONG_PTR)&OverlapDll;

                DPRINT1("Illegal DLL relocation! %wZ overlaps %wZ\n", &OverlapDll, &IllegalDll);

                /* Raise the error */
                ZwRaiseHardError(STATUS_ILLEGAL_DLL_RELOCATION,
                                 2,
                                 3,
                                 HardErrorParameters,
                                 OptionOk,
                                 &Response);

                /* If initializing, increase the error count */
                if (LdrpInLdrInit) LdrpFatalHardErrorCount++;

                /* Don't do relocation */
                Status = STATUS_CONFLICTING_ADDRESSES;
                goto FailRelocate;
            }

            /* Change the protection to prepare for relocation */
            Status = LdrpSetProtection(ViewBase, FALSE);

            /* Make sure we changed the protection */
            if (NT_SUCCESS(Status))
            {
                /* Do the relocation */
                Status = LdrRelocateImageWithBias(ViewBase, 0LL, NULL, STATUS_SUCCESS,
                    STATUS_CONFLICTING_ADDRESSES, STATUS_INVALID_IMAGE_FORMAT);

                if (NT_SUCCESS(Status))
                {
                    /* Stuff the image name in the TIB, for the debugger */
                    ArbitraryUserPointer = Teb->NtTib.ArbitraryUserPointer;
                    Teb->NtTib.ArbitraryUserPointer = FullDllName.Buffer;
#if 0
                    /* Map the DLL */
                    Status = NtMapViewOfSection(SectionHandle,
                                                NtCurrentProcess(),
                                                &ViewBase,
                                                0,
                                                0,
                                                NULL,
                                                &ViewSize,
                                                ViewShare,
                                                0,
                                                PAGE_READWRITE);
#endif
                    /* Restore */
                    Teb->NtTib.ArbitraryUserPointer = ArbitraryUserPointer;

                    /* Return the protection */
                    Status = LdrpSetProtection(ViewBase, TRUE);
                }
            }
FailRelocate:
            /* Handle any kind of failure */
            if (!NT_SUCCESS(Status))
            {
                /* Remove it from the lists */
                LdrpRemoveMemoryTableEntry(LdrEntry);

                /* Unmap it, clear the entry */
                NtUnmapViewOfSection(NtCurrentProcess(), ViewBase);
                LdrEntry = NULL;
            }

            /* Show debug message */
            if (ShowSnaps)
            {
                DPRINT1("LDR: Fixups %successfully re-applied @ %p\n",
                        NT_SUCCESS(Status) ? "s" : "uns", ViewBase);
            }
        }
        else
        {
NoRelocNeeded:
            /* Not a DLL, or no relocation needed */
            Status = STATUS_SUCCESS;

            /* Stuff the image name in the TIB, for the debugger */
            ArbitraryUserPointer = Teb->NtTib.ArbitraryUserPointer;
            Teb->NtTib.ArbitraryUserPointer = FullDllName.Buffer;
#if 0
            /* Map the DLL */
            Status = NtMapViewOfSection(SectionHandle,
                                        NtCurrentProcess(),
                                        &ViewBase,
                                        0,
                                        0,
                                        NULL,
                                        &ViewSize,
                                        ViewShare,
                                        0,
                                        PAGE_READWRITE);
#endif
            /* Restore */
            Teb->NtTib.ArbitraryUserPointer = ArbitraryUserPointer;

            /* Show debug message */
            if (ShowSnaps)
            {
                DPRINT1("LDR: Fixups won't be re-applied to non-Dll @ %p\n", ViewBase);
            }
        }
    }

    // FIXME: LdrpCheckCorImage() is missing

    /* Check if this is an SMP Machine and a DLL */
    if ((LdrpNumberOfProcessors > 1) &&
        (LdrEntry && (LdrEntry->Flags & LDRP_IMAGE_DLL)))
    {
        /* Validate the image for MP */
        LdrpValidateImageForMp(LdrEntry);
    }

    // FIXME: LdrpCorUnloadImage() is missing

    /* Close section and return status */
    NtClose(SectionHandle);
    return Status;
}

PLDR_DATA_TABLE_ENTRY
NTAPI
LdrpAllocateDataTableEntry(IN PVOID BaseAddress)
{
    PLDR_DATA_TABLE_ENTRY LdrEntry = NULL;
    PIMAGE_NT_HEADERS NtHeader;

    /* Make sure the header is valid */
    NtHeader = RtlImageNtHeader(BaseAddress);
    DPRINT("LdrpAllocateDataTableEntry(%p), NtHeader %p\n", BaseAddress, NtHeader);

    if (NtHeader)
    {
        /* Allocate an entry */
        LdrEntry = RtlAllocateHeap(LdrpHeap,
                                   HEAP_ZERO_MEMORY,
                                   sizeof(LDR_DATA_TABLE_ENTRY));

        /* Make sure we got one */
        if (LdrEntry)
        {
            /* Set it up */
            LdrEntry->DllBase = BaseAddress;
            LdrEntry->SizeOfImage = NtHeader->OptionalHeader.SizeOfImage;
            LdrEntry->TimeDateStamp = NtHeader->FileHeader.TimeDateStamp;
            LdrEntry->PatchInformation = NULL;
        }
    }

    /* Return the entry */
    return LdrEntry;
}

/*
 * The address range of every module on the loader lists, sorted by base, for RtlPcToFileHeader. The exception
 * dispatcher looks up the module of every frame it walks; the loader list needs the loader lock and a walk of every
 * entry, also for code that is in no module at all (JIT code), so threads that take exceptions waited for each other
 * and for any thread loading a module. This copy is searched without a lock: a reader retries when the sequence
 * changed under it. The loader changes it together with the lists. A module that does not fit (more than
 * LDRP_IMAGE_RANGE_MAX at once) is counted in Dropped, and as long as there is one a miss is looked up on the list;
 * unloading the dropped modules brings the table back to the whole list.
 */
#define LDRP_IMAGE_RANGE_MAX 512

typedef struct _LDRP_IMAGE_RANGE
{
    ULONG_PTR Base;
    ULONG_PTR End;
} LDRP_IMAGE_RANGE;

static struct
{
    volatile LONG Sequence; /* Odd while the table changes */
    ULONG Count;
    ULONG Dropped;          /* Modules on the list that have no entry in Ranges */
    LDRP_IMAGE_RANGE Ranges[LDRP_IMAGE_RANGE_MAX];
} LdrpImageRanges;

/* Writers are serialized by the loader lock already; this only guards against a caller that is not */
static RTL_SRWLOCK LdrpImageRangesLock = RTL_SRWLOCK_INIT;

static
VOID
LdrpInsertImageRange(
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    ULONG_PTR Base = (ULONG_PTR)LdrEntry->DllBase;
    ULONG i;

    RtlAcquireSRWLockExclusive(&LdrpImageRangesLock);
    InterlockedIncrement(&LdrpImageRanges.Sequence);

    if (LdrpImageRanges.Count < LDRP_IMAGE_RANGE_MAX)
    {
        for (i = LdrpImageRanges.Count; (i > 0) && (LdrpImageRanges.Ranges[i - 1].Base > Base); i--)
            LdrpImageRanges.Ranges[i] = LdrpImageRanges.Ranges[i - 1];
        LdrpImageRanges.Ranges[i].Base = Base;
        LdrpImageRanges.Ranges[i].End = Base + LdrEntry->SizeOfImage;
        LdrpImageRanges.Count++;
    }
    else
    {
        LdrpImageRanges.Dropped++;
    }

    InterlockedIncrement(&LdrpImageRanges.Sequence);
    RtlReleaseSRWLockExclusive(&LdrpImageRangesLock);
}

/*!
 * \brief Removes a module from the address ranges; call it where the module leaves InLoadOrderModuleList
 */
VOID
NTAPI
LdrpRemoveImageRange(
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    ULONG_PTR Base = (ULONG_PTR)LdrEntry->DllBase;
    BOOLEAN Found = FALSE;
    ULONG i;

    RtlAcquireSRWLockExclusive(&LdrpImageRangesLock);
    InterlockedIncrement(&LdrpImageRanges.Sequence);

    for (i = 0; i < LdrpImageRanges.Count; i++)
    {
        if ((LdrpImageRanges.Ranges[i].Base == Base) &&
            (LdrpImageRanges.Ranges[i].End == Base + LdrEntry->SizeOfImage))
        {
            Found = TRUE;
            LdrpImageRanges.Count--;
            for (; i < LdrpImageRanges.Count; i++)
                LdrpImageRanges.Ranges[i] = LdrpImageRanges.Ranges[i + 1];
            break;
        }
    }

    /* A module that is on the list and has no range is one that was dropped */
    if (!Found && (LdrpImageRanges.Dropped > 0))
        LdrpImageRanges.Dropped--;

    InterlockedIncrement(&LdrpImageRanges.Sequence);
    RtlReleaseSRWLockExclusive(&LdrpImageRangesLock);
}

/*!
 * \brief Finds the module that contains an address, without a lock
 *
 * \return TRUE when the answer is known: *ImageBase is the base of the module, or NULL for an address in no module.
 *         FALSE when the caller has to search the loader list (the table overflowed, or a writer is slow).
 */
BOOLEAN
NTAPI
LdrpLookupImageRange(
    _In_ PVOID Address,
    _Out_ PVOID *ImageBase)
{
    ULONG_PTR Pc = (ULONG_PTR)Address, Found;
    ULONG Low, High, Middle, Spins = 0;
    BOOLEAN Incomplete;
    LONG Sequence;

    for (;;)
    {
        Sequence = LdrpImageRanges.Sequence;
        if (Sequence & 1)
        {
            /* A writer that does not finish soon (suspended) holds the loader lock: wait for it there */
            if (++Spins > 1000)
                return FALSE;
            YieldProcessor();
            continue;
        }
        MemoryBarrier();

        Found = 0;
        Low = 0;
        High = min(LdrpImageRanges.Count, LDRP_IMAGE_RANGE_MAX);
        while (Low < High)
        {
            Middle = (Low + High) / 2;
            if (Pc < LdrpImageRanges.Ranges[Middle].Base)
            {
                High = Middle;
            }
            else if (Pc >= LdrpImageRanges.Ranges[Middle].End)
            {
                Low = Middle + 1;
            }
            else
            {
                Found = LdrpImageRanges.Ranges[Middle].Base;
                break;
            }
        }
        Incomplete = (LdrpImageRanges.Dropped != 0);

        MemoryBarrier();
        if (LdrpImageRanges.Sequence == Sequence)
            break;
    }

    if (!Found && Incomplete)
        return FALSE;

    *ImageBase = (PVOID)Found;
    return TRUE;
}

/*
 * The module lists (load order, memory order) and the hash table change under the loader lock, and also under this
 * lock, held exclusively for the change itself only (no call out, no wait). A lookup by name that leaves the load
 * counts alone (GetModuleHandle) holds it shared instead of the loader lock: Windows answers such a lookup at once
 * while another thread holds the loader lock (a program that calls it with a lock of its own held deadlocks
 * otherwise against a DLL entry point that needs that lock). An entry leaves these lists under the exclusive lock
 * before it is freed (and before its names are), so a shared holder never reaches freed memory; the name buffers and
 * the base of an entry do not change while it is on the lists. Order: loader lock, then this lock.
 *
 * The lock is sharded: a reader takes the shard its thread maps to, a writer takes every shard (in index order). Lookups
 * of many threads at once (GetProcAddress, GetModuleHandle, counted lookups of pinned modules) then do not all change
 * one lock word; the changes of the lists are rare (a module is loaded or unloaded). A thread maps to the same shard
 * for its acquire and its release. Each shard has a cache line of its own.
 */
#define LDRP_MODULE_LIST_SHARDS 16

typedef struct _LDRP_MODULE_LIST_SHARD
{
    RTL_SRWLOCK Lock;
    UCHAR Padding[64 - sizeof(RTL_SRWLOCK)];
} LDRP_MODULE_LIST_SHARD;

static LDRP_MODULE_LIST_SHARD LdrpModuleListShards[LDRP_MODULE_LIST_SHARDS];

static
PRTL_SRWLOCK
LdrpModuleListShardOfThread(VOID)
{
    ULONG_PTR Thread = (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueThread;

    return &LdrpModuleListShards[(Thread >> 2) & (LDRP_MODULE_LIST_SHARDS - 1)].Lock;
}

VOID
NTAPI
LdrpAcquireModuleListShared(VOID)
{
    RtlAcquireSRWLockShared(LdrpModuleListShardOfThread());
}

VOID
NTAPI
LdrpReleaseModuleListShared(VOID)
{
    RtlReleaseSRWLockShared(LdrpModuleListShardOfThread());
}

VOID
NTAPI
LdrpAcquireModuleListExclusive(VOID)
{
    ULONG i;

    for (i = 0; i < LDRP_MODULE_LIST_SHARDS; i++)
        RtlAcquireSRWLockExclusive(&LdrpModuleListShards[i].Lock);
}

VOID
NTAPI
LdrpReleaseModuleListExclusive(VOID)
{
    ULONG i;

    for (i = LDRP_MODULE_LIST_SHARDS; i-- > 0;)
        RtlReleaseSRWLockExclusive(&LdrpModuleListShards[i].Lock);
}

VOID
NTAPI
LdrpInsertMemoryTableEntry(IN PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    PPEB_LDR_DATA PebData = NtCurrentPeb()->Ldr;
    ULONG i;

    LdrpAcquireModuleListExclusive();

    /* Insert into hash table */
    i = LDR_GET_HASH_ENTRY(LdrEntry->BaseDllName.Buffer[0]);
    InsertTailList(&LdrpHashTable[i], &LdrEntry->HashLinks);

    /* Insert into other lists */
    InsertTailList(&PebData->InLoadOrderModuleList, &LdrEntry->InLoadOrderLinks);
    InsertTailList(&PebData->InMemoryOrderModuleList, &LdrEntry->InMemoryOrderLinks);
    LdrpInsertImageRange(LdrEntry);

    LdrpReleaseModuleListExclusive();
}

/*!
 * \brief Takes a module off the load order, memory order and hash lists (the module list lock above)
 */
VOID
NTAPI
LdrpRemoveMemoryTableEntry(
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    LdrpAcquireModuleListExclusive();
    RemoveEntryList(&LdrEntry->InLoadOrderLinks);
    LdrpRemoveImageRange(LdrEntry);
    RemoveEntryList(&LdrEntry->InMemoryOrderLinks);
    RemoveEntryList(&LdrEntry->HashLinks);
    LdrpReleaseModuleListExclusive();
}

VOID
NTAPI
LdrpFinalizeAndDeallocateDataTableEntry(IN PLDR_DATA_TABLE_ENTRY Entry)
{
    /* Sanity check */
    ASSERT(Entry != NULL);

    /* Release the activation context if it exists and wasn't already released */
    if ((Entry->EntryPointActivationContext) &&
        (Entry->EntryPointActivationContext != INVALID_HANDLE_VALUE))
    {
        /* Mark it as invalid */
        RtlReleaseActivationContext(Entry->EntryPointActivationContext);
        Entry->EntryPointActivationContext = INVALID_HANDLE_VALUE;
    }

    /* Release the base dll name string, a copy of its own made when the DLL was mapped */
    if (Entry->BaseDllName.Buffer && Entry->BaseDllName.Buffer != Entry->FullDllName.Buffer)
        LdrpFreeUnicodeString(&Entry->BaseDllName);

    /* Release the full dll name string */
    if (Entry->FullDllName.Buffer) LdrpFreeUnicodeString(&Entry->FullDllName);

    /* Finally free the entry's memory */
    RtlFreeHeap(LdrpHeap, 0, Entry);
}

BOOLEAN
NTAPI
LdrpCheckForLoadedDllHandle(IN PVOID Base,
                            OUT PLDR_DATA_TABLE_ENTRY *LdrEntry)
{
    PLDR_DATA_TABLE_ENTRY Current;
    PLIST_ENTRY ListHead, Next;

    /* Check the cache first */
    if ((LdrpLoadedDllHandleCache) &&
        (LdrpLoadedDllHandleCache->DllBase == Base))
    {
        /* We got lucky, return the cached entry */
        *LdrEntry = LdrpLoadedDllHandleCache;
        return TRUE;
    }

    /* Time for a lookup */
    ListHead = &NtCurrentPeb()->Ldr->InLoadOrderModuleList;
    Next = ListHead->Flink;
    while (Next != ListHead)
    {
        /* Get the current entry */
        Current = CONTAINING_RECORD(Next,
                                    LDR_DATA_TABLE_ENTRY,
                                    InLoadOrderLinks);

        /* Make sure it's not unloading and check for a match */
        if ((Current->InMemoryOrderLinks.Flink) && (Base == Current->DllBase))
        {
            /* Save in cache */
            LdrpLoadedDllHandleCache = Current;

            /* Return it */
            *LdrEntry = Current;
            return TRUE;
        }

        /* Move to the next one */
        Next = Next->Flink;
    }

    /* Nothing found */
    return FALSE;
}

NTSTATUS
NTAPI
LdrpResolveFullName(IN PUNICODE_STRING OriginalName,
                    IN PUNICODE_STRING PathName,
                    IN PUNICODE_STRING FullPathName,
                    IN PUNICODE_STRING *ExpandedName)
{
    NTSTATUS Status = STATUS_SUCCESS;
//    RTL_PATH_TYPE PathType;
//    BOOLEAN InvalidName;
    ULONG Length;

    /* Display debug output if snaps are on */
    if (ShowSnaps)
    {
        DbgPrintEx(DPFLTR_LDR_ID,
                   DPFLTR_ERROR_LEVEL,
                   "LDR: %s - Expanding full name of %wZ\n",
                   __FUNCTION__,
                   OriginalName);
    }

    /* FIXME: Lock the PEB */
    //RtlEnterCriticalSection(&FastPebLock);
#if 0
    /* Get the path name */
    Length = RtlGetFullPathName_Ustr(OriginalName,
                                     PathName->Length,
                                     PathName->Buffer,
                                     NULL,
                                     &InvalidName,
                                     &PathType);
#else
    Length = 0;
#endif
    if (!(Length) || (Length > UNICODE_STRING_MAX_BYTES))
    {
        /* Fail */
        Status = STATUS_NAME_TOO_LONG;
        goto Quickie;
    }

    /* Check if the length hasn't changed */
    if (Length <= PathName->Length)
    {
        /* Return the same thing */
        *ExpandedName = PathName;
        PathName->Length = (USHORT)Length;
        goto Quickie;
    }

    /* Sanity check */
    ASSERT(Length >= sizeof(WCHAR));

    /* Allocate a string */
    Status = LdrpAllocateUnicodeString(FullPathName, Length - sizeof(WCHAR));
    if (!NT_SUCCESS(Status)) goto Quickie;

    /* Now get the full path again */
#if 0
    Length = RtlGetFullPathName_Ustr(OriginalName,
                                     FullPathName->Length,
                                     FullPathName->Buffer,
                                     NULL,
                                     &InvalidName,
                                     &PathType);
#else
    Length = 0;
#endif
    if (!(Length) || (Length > FullPathName->Length))
    {
        /* Fail */
        LdrpFreeUnicodeString(FullPathName);
        Status = STATUS_NAME_TOO_LONG;
    }
    else
    {
        /* Return the expanded name */
        *ExpandedName = FullPathName;
        FullPathName->Length = (USHORT)Length;
    }

Quickie:
    /* FIXME: Unlock the PEB */
    //RtlLeaveCriticalSection(&FastPebLock);

    /* Display debug output if snaps are on */
    if (ShowSnaps)
    {
        /* Check which output to use -- failure or success */
        if (NT_SUCCESS(Status))
        {
            DbgPrintEx(DPFLTR_LDR_ID,
                       DPFLTR_ERROR_LEVEL,
                       "LDR: %s - Expanded to %wZ\n",
                       __FUNCTION__,
                       *ExpandedName);
        }
        else
        {
            DbgPrintEx(DPFLTR_LDR_ID,
                       DPFLTR_ERROR_LEVEL,
                       "LDR: %s - Failed to expand %wZ; 0x%08x\n",
                       __FUNCTION__,
                       OriginalName,
                       Status);
        }
    }

    /* If we failed, return NULL */
    if (!NT_SUCCESS(Status)) *ExpandedName = NULL;

    /* Return status */
    return Status;
}

NTSTATUS
NTAPI
LdrpSearchPath(IN PWCHAR *SearchPath,
               IN PWCHAR DllName,
               IN PUNICODE_STRING PathName,
               IN PUNICODE_STRING FullPathName,
               IN PUNICODE_STRING *ExpandedName)
{
    BOOLEAN TryAgain = FALSE;
    PWCHAR ActualSearchPath = *SearchPath;
    UNICODE_STRING TestName;
    NTSTATUS Status;
    PWCHAR Buffer, BufEnd = NULL;
    ULONG Length = 0;
    WCHAR p;
    //PWCHAR pp;

    /* Check if we don't have a search path */
    if (!ActualSearchPath) *SearchPath = LdrpDefaultPath.Buffer;

    /* Display debug output if snaps are on */
    if (ShowSnaps)
    {
        DbgPrintEx(DPFLTR_LDR_ID,
                   DPFLTR_ERROR_LEVEL,
                   "LDR: %s - Looking for %ws in %ws\n",
                   __FUNCTION__,
                   DllName,
                   *SearchPath);
    }

    /* Check if we're dealing with a relative path */
    if (RtlDetermineDosPathNameType_U(DllName) != RtlPathTypeRelative)
    {
        /* Good, we're not. Create the name string */
        Status = RtlInitUnicodeStringEx(&TestName, DllName);
        if (!NT_SUCCESS(Status)) goto Quickie;

        /* Make sure it exists */
        #if 0
        if (!RtlDoesFileExists_UstrEx(&TestName, TRUE))
        {
            /* It doesn't, fail */
            Status = STATUS_DLL_NOT_FOUND;
            goto Quickie;
        }
        #endif

        /* Resolve the full name */
        Status = LdrpResolveFullName(&TestName,
                                     PathName,
                                     FullPathName,
                                     ExpandedName);
        goto Quickie;
    }

    /* FIXME: Handle relative case semicolon-lookup here */

    /* Calculate length */
    Length += (ULONG)wcslen(DllName) + 1;
    if (Length > UNICODE_STRING_MAX_CHARS)
    {
        /* Too long, fail */
        Status = STATUS_NAME_TOO_LONG;
        goto Quickie;
    }

    /* Allocate buffer */
    Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length * sizeof(WCHAR));
    if (!Buffer)
    {
        /* Fail */
        Status = STATUS_NO_MEMORY;
        goto Quickie;
    }

    /* FIXME: Setup TestName here */
    Status = STATUS_NOT_FOUND;
    BufEnd = Buffer;

    /* Start loop */
    do
    {
        /* Get character */
        p = *ActualSearchPath;
        if (!(p) || (p == ';'))
        {
            /* FIXME: We don't have a character, or is a semicolon.*/

            /* Display debug output if snaps are on */
            if (ShowSnaps)
            {
                DbgPrintEx(DPFLTR_LDR_ID,
                           DPFLTR_ERROR_LEVEL,
                           "LDR: %s - Looking for %ws\n",
                           __FUNCTION__,
                           Buffer);
            }

            /* Sanity check */
            TestName.Length = (USHORT)ALIGN_DOWN((BufEnd - Buffer), WCHAR);
#if 0
            ASSERT(TestName.Length < TestName.MaximumLength);
#endif

            /* Check if the file exists */
            #if 0
            if (RtlDoesFileExists_UstrEx(&TestName, FALSE))
            #endif
            {
                /* It does. Reallocate the buffer */
                TestName.MaximumLength = (USHORT)ALIGN_DOWN((BufEnd - Buffer), WCHAR) + sizeof(WCHAR);
                TestName.Buffer = RtlReAllocateHeap(RtlGetProcessHeap(),
                                                    0,
                                                    Buffer,
                                                    TestName.MaximumLength);
                if (!TestName.Buffer)
                {
                    /* Keep the old one */
                    TestName.Buffer = Buffer;
                }
                else
                {
                    /* Update buffer */
                    Buffer = TestName.Buffer;
                }

                /* Make sure we have a buffer at least */
                ASSERT(TestName.Buffer);

                /* Resolve the name */
                *SearchPath = ActualSearchPath++;
                Status = LdrpResolveFullName(&TestName,
                                             PathName,
                                             FullPathName,
                                             ExpandedName);
                break;
            }

            /* Update buffer end */
            BufEnd = Buffer;

            /* Update string position */
            //pp = ActualSearchPath++;
        }
        else
        {
            /* Otherwise, write the character */
            *BufEnd = p;
            BufEnd++;
        }

        /* Check if the string is empty, meaning we're done */
        if (!(*ActualSearchPath)) TryAgain = TRUE;

        /* Advance in the string */
        ActualSearchPath++;
    } while (!TryAgain);

    /* Check if we had a buffer and free it */
    if (Buffer) RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);

Quickie:
    /* Check if we got here through failure */
    if (!NT_SUCCESS(Status)) *ExpandedName = NULL;

    /* Display debug output if snaps are on */
    if (ShowSnaps)
    {
        /* Check which output to use -- failure or success */
        if (NT_SUCCESS(Status))
        {
            DbgPrintEx(DPFLTR_LDR_ID,
                       DPFLTR_ERROR_LEVEL,
                       "LDR: %s - Returning %wZ\n",
                       __FUNCTION__,
                       *ExpandedName);
        }
        else
        {
            DbgPrintEx(DPFLTR_LDR_ID,
                       DPFLTR_ERROR_LEVEL,
                       "LDR: %s -  Unable to locate %ws in %ws: 0x%08x\n",
                       __FUNCTION__,
                       DllName,
                       ActualSearchPath,
                       Status);
        }
    }

    /* Return status */
    return Status;
}


/*
 * Look a module up by its full DOS path in the loaded module list, without touching the file system.
 * Only an absolute drive or UNC path that names a file with an extension is handled here; everything else
 * (base names, relative paths, names that need the default extension) is left to the caller's normal path.
 * The caller owns the loader lock.
 */
BOOLEAN
NTAPI
LdrpFindLoadedDllByFullPath(IN PUNICODE_STRING DllName,
                            OUT PLDR_DATA_TABLE_ENTRY *LdrEntry)
{
    WCHAR InBuf[MAX_PATH * 2], NameBuf[MAX_PATH * 2];
    UNICODE_STRING FullDllName;
    RTL_PATH_TYPE PathType;
    PLIST_ENTRY ListHead, ListEntry;
    PLDR_DATA_TABLE_ENTRY CurEntry;
    PWCHAR p, End, Ext = NULL;
    ULONG Length;

    if (!DllName->Buffer || DllName->Length < 4 * sizeof(WCHAR) ||
        DllName->Length >= sizeof(InBuf) - sizeof(UNICODE_NULL))
    {
        return FALSE;
    }

    /* The name is a counted string: the path functions need a terminated copy */
    RtlCopyMemory(InBuf, DllName->Buffer, DllName->Length);
    InBuf[DllName->Length / sizeof(WCHAR)] = UNICODE_NULL;

    PathType = RtlDetermineDosPathNameType_U(InBuf);
    if (PathType != RtlPathTypeDriveAbsolute && PathType != RtlPathTypeUncAbsolute)
        return FALSE;

    /* The default extension and the trailing period are the caller's business */
    End = InBuf + DllName->Length / sizeof(WCHAR);
    for (p = InBuf; p != End; p++)
    {
        if (*p == L'\\' || *p == L'/')
            Ext = NULL;
        else if (*p == L'.')
            Ext = p;
    }
    if (!Ext || Ext + 1 == End)
        return FALSE;

    Length = RtlGetFullPathName_U(InBuf,
                                  sizeof(NameBuf) - sizeof(UNICODE_NULL),
                                  NameBuf,
                                  NULL);
    if (!Length || Length > sizeof(NameBuf) - sizeof(UNICODE_NULL))
        return FALSE;

    FullDllName.Buffer = NameBuf;
    FullDllName.Length = (USHORT)Length;
    FullDllName.MaximumLength = (USHORT)(Length + sizeof(UNICODE_NULL));

    ListHead = &NtCurrentPeb()->Ldr->InLoadOrderModuleList;
    for (ListEntry = ListHead->Flink; ListEntry != ListHead; ListEntry = ListEntry->Flink)
    {
        CurEntry = CONTAINING_RECORD(ListEntry, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);

        /* Skip a module that is being unloaded */
        if (!CurEntry->InMemoryOrderLinks.Flink) continue;

        if (RtlEqualUnicodeString(&FullDllName, &CurEntry->FullDllName, TRUE))
        {
            *LdrEntry = CurEntry;
            return TRUE;
        }
    }

    return FALSE;
}

/* NOTE: This function is b0rked and in the process of being slowly unf*cked */
BOOLEAN
NTAPI
LdrpCheckForLoadedDll(IN PWSTR DllPath,
                      IN PUNICODE_STRING DllName,
                      IN BOOLEAN Flag,
                      IN BOOLEAN RedirectedDll,
                      OUT PLDR_DATA_TABLE_ENTRY *LdrEntry)
{
    ULONG HashIndex;
    PLIST_ENTRY ListHead, ListEntry;
    PLDR_DATA_TABLE_ENTRY CurEntry;
    BOOLEAN FullPath = FALSE;
    PWCHAR wc;
    WCHAR NameBuf[266];
    UNICODE_STRING FullDllName, NtPathName;
    ULONG Length;
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;
    HANDLE FileHandle, SectionHandle;
    IO_STATUS_BLOCK Iosb;
    PVOID ViewBase = NULL;
    SIZE_T ViewSize = 0;
    PIMAGE_NT_HEADERS NtHeader, NtHeader2;
    DPRINT("LdrpCheckForLoadedDll('%S' '%wZ' %u %u %p)\n", DllPath ? ((ULONG_PTR)DllPath == 1 ? L"" : DllPath) : L"", DllName, Flag, RedirectedDll, LdrEntry);

    /* Check if a dll name was provided */
    if (!(DllName->Buffer) || !(DllName->Buffer[0])) return FALSE;

    /* FIXME: Warning, "Flag" is used as magic instead of "Static" */
    /* FIXME: Warning, code does not support redirection at all */

    /* Look in the hash table if flag was set */
lookinhash:
    if (Flag  /* the second check is a hack */ && !RedirectedDll)
    {
        /* FIXME: if we get redirected dll it means that we also get a full path so we need to find its filename for the hash lookup */

        /* An import may name its DLL by a full path: the module loaded from there is the one it means. The hash
           table knows base names only */
        if (LdrpFindLoadedDllByFullPath(DllName, LdrEntry))
            return TRUE;

        /* Get hash index */
        HashIndex = LDR_GET_HASH_ENTRY(DllName->Buffer[0]);

        /* Traverse that list */
        ListHead = &LdrpHashTable[HashIndex];
        ListEntry = ListHead->Flink;
        while (ListEntry != ListHead)
        {
            /* Get the current entry */
            CurEntry = CONTAINING_RECORD(ListEntry, LDR_DATA_TABLE_ENTRY, HashLinks);

            /* Check base name of that module */
            if (RtlEqualUnicodeString(DllName, &CurEntry->BaseDllName, TRUE))
            {
                /* It matches, return it */
                *LdrEntry = CurEntry;
                return TRUE;
            }

            /* Advance to the next entry */
            ListEntry = ListEntry->Flink;
        }

        /* Module was not found, return failure */
        return FALSE;
    }

    /* Check if this is a redirected DLL */
    if (RedirectedDll)
    {
        /* Redirected dlls already have a full path */
        FullPath = TRUE;
        FullDllName = *DllName;
    }
    else
    {
        /* Check if there is a full path in this DLL */
        wc = DllName->Buffer;
        while (*wc)
        {
            /* Check for a slash in the current position*/
            if ((*wc == L'\\') || (*wc == L'/'))
            {
                /* Found the slash, so dll name contains path */
                FullPath = TRUE;

                /* Setup full dll name string */
                FullDllName.Buffer = NameBuf;

                /* An absolute path names its file already: normalize it without asking the file system, the
                   loaded list is checked first and a missing file fails at the open below */
                if (RtlDetermineDosPathNameType_U(DllName->Buffer) != RtlPathTypeRelative)
                {
                    Length = RtlGetFullPathName_U(DllName->Buffer,
                                                  sizeof(NameBuf) - sizeof(UNICODE_NULL),
                                                  FullDllName.Buffer,
                                                  NULL);
                }
                else
                {
                    /* FIXME: This is from the Windows 2000 loader, not XP/2003, we should call LdrpSearchPath */
                    Length = RtlDosSearchPath_U(DllPath ? DllPath : LdrpDefaultPath.Buffer,
                                                DllName->Buffer,
                                                NULL,
                                                sizeof(NameBuf) - sizeof(UNICODE_NULL),
                                                FullDllName.Buffer,
                                                NULL);
                }

                /* Check if that was successful */
                if (!(Length) || (Length > (sizeof(NameBuf) - sizeof(UNICODE_NULL))))
                {
                    if (ShowSnaps)
                    {
                        DPRINT1("LDR: LdrpCheckForLoadedDll - Unable To Locate %wZ: 0x%08x\n",
                            DllName, Length);
                    }

                    /* There is no full name to compare or to open */
                    return FALSE;
                }

                /* Full dll name is found */
                FullDllName.Length = Length;
                FullDllName.MaximumLength = FullDllName.Length + sizeof(UNICODE_NULL);
                break;
            }

            wc++;
        }
    }

    /* Go check the hash table */
    if (!FullPath)
    {
        Flag = TRUE;
        goto lookinhash;
    }

    /* FIXME: Warning, activation context missing */
    DPRINT("Warning, activation context missing\n");

    /* NOTE: From here on down, everything looks good */

    /* Loop the module list */
    ListHead = &NtCurrentPeb()->Ldr->InLoadOrderModuleList;
    ListEntry = ListHead->Flink;
    while (ListEntry != ListHead)
    {
        /* Get the current entry and advance to the next one */
        CurEntry = CONTAINING_RECORD(ListEntry,
                                     LDR_DATA_TABLE_ENTRY,
                                     InLoadOrderLinks);
        ListEntry = ListEntry->Flink;

        /* Check if it's being unloaded */
        if (!CurEntry->InMemoryOrderLinks.Flink) continue;

        /* Check if name matches */
        if (RtlEqualUnicodeString(&FullDllName,
                                  &CurEntry->FullDllName,
                                  TRUE))
        {
            /* Found it */
            *LdrEntry = CurEntry;
            return TRUE;
        }
    }

    /* Convert given path to NT path */
    if (!RtlDosPathNameToNtPathName_U(FullDllName.Buffer,
                                      &NtPathName,
                                      NULL,
                                      NULL))
    {
        /* Fail if conversion failed */
        return FALSE;
    }

    /* Initialize object attributes and open it */
    InitializeObjectAttributes(&ObjectAttributes,
                               &NtPathName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);
    Status = NtOpenFile(&FileHandle,
                        SYNCHRONIZE | FILE_EXECUTE,
                        &ObjectAttributes,
                        &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_DELETE,
                        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);

    /* Free NT path name */
    RtlFreeHeap(RtlGetProcessHeap(), 0, NtPathName.Buffer);

    /* If opening the file failed - return failure */
    if (!NT_SUCCESS(Status)) return FALSE;

    /* Create a section for this file */
    Status = NtCreateSection(&SectionHandle,
                             SECTION_MAP_READ |
                             SECTION_MAP_EXECUTE |
                             SECTION_MAP_WRITE,
                             NULL,
                             NULL,
                             PAGE_EXECUTE,
                             SEC_COMMIT,
                             FileHandle);

    /* Close file handle */
    NtClose(FileHandle);

    /* If creating section failed - return failure */
    if (!NT_SUCCESS(Status)) return FALSE;

    /* Map view of this section */
    Status = ZwMapViewOfSection(SectionHandle,
                                NtCurrentProcess(),
                                &ViewBase,
                                0,
                                0,
                                NULL,
                                &ViewSize,
                                ViewShare,
                                0,
                                PAGE_EXECUTE);

    /* Close section handle */
    NtClose(SectionHandle);

    /* If section mapping failed - return failure */
    if (!NT_SUCCESS(Status)) return FALSE;

    /* Get pointer to the NT header of this section */
    Status = RtlImageNtHeaderEx(0, ViewBase, ViewSize, &NtHeader);
    if (!(NT_SUCCESS(Status)) || !(NtHeader))
    {
        /* Unmap the section and fail */
        NtUnmapViewOfSection(NtCurrentProcess(), ViewBase);
        return FALSE;
    }

    /* Go through the list of modules again */
    ListHead = &NtCurrentPeb()->Ldr->InLoadOrderModuleList;
    ListEntry = ListHead->Flink;
    while (ListEntry != ListHead)
    {
        /* Get the current entry and advance to the next one */
        CurEntry = CONTAINING_RECORD(ListEntry,
                                     LDR_DATA_TABLE_ENTRY,
                                     InLoadOrderLinks);
        ListEntry = ListEntry->Flink;

        /* Check if it's in the process of being unloaded */
        if (!CurEntry->InMemoryOrderLinks.Flink) continue;

        /* The header is untrusted, use SEH */
        _SEH2_TRY
        {
            /* Check if timedate stamp and sizes match */
            if ((CurEntry->TimeDateStamp == NtHeader->FileHeader.TimeDateStamp) &&
                (CurEntry->SizeOfImage == NtHeader->OptionalHeader.SizeOfImage))
            {
                /* Time, date and size match. Let's compare their headers */
                NtHeader2 = RtlImageNtHeader(CurEntry->DllBase);
                if (RtlCompareMemory(NtHeader2, NtHeader, sizeof(IMAGE_NT_HEADERS)))
                {
                    /* Headers match too! Finally ask the kernel to compare mapped files */
                    Status = ZwAreMappedFilesTheSame(CurEntry->DllBase, ViewBase);
                    if (NT_SUCCESS(Status))
                    {
                        /* This is our entry!, unmap and return success */
                        *LdrEntry = CurEntry;
                        NtUnmapViewOfSection(NtCurrentProcess(), ViewBase);
                        _SEH2_YIELD(return TRUE;)
                    }
                }
            }
        }
        _SEH2_EXCEPT (EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(break;)
        }
        _SEH2_END;
    }

    /* Unmap the section and fail */
    NtUnmapViewOfSection(NtCurrentProcess(), ViewBase);
    return FALSE;
}

/* The export Name (or Ordinal) of the image at DllBase, as LdrpSnapThunk finds it (a name is tried at hint 0 first):
   STATUS_SUCCESS and its address, STATUS_REPARSE and the forwarder string with the bytes of the export directory
   from it on, or the status of an export that does not exist. A damaged table raises */
static
NTSTATUS
LdrpFindExportUnlocked(
    _In_ PVOID DllBase,
    _In_opt_ PSTR Name,
    _In_ ULONG Ordinal,
    _Out_ PULONG_PTR Function,
    _Out_ PSTR *Forwarder,
    _Out_ PULONG ForwarderLimit)
{
    PIMAGE_EXPORT_DIRECTORY ExportDir;
    PULONG NameTable, AddressOfFunctions;
    PUSHORT OrdinalTable;
    ULONG ExportDirSize;
    USHORT Index;

    ExportDir = RtlImageDirectoryEntryToData(DllBase, TRUE, IMAGE_DIRECTORY_ENTRY_EXPORT, &ExportDirSize);
    if (!ExportDir)
        return STATUS_PROCEDURE_NOT_FOUND;

    if (Name)
    {
        NameTable = (PULONG)((ULONG_PTR)DllBase + ExportDir->AddressOfNames);
        OrdinalTable = (PUSHORT)((ULONG_PTR)DllBase + ExportDir->AddressOfNameOrdinals);
        if (ExportDir->NumberOfNames && !strcmp(Name, (PSTR)((ULONG_PTR)DllBase + NameTable[0])))
            Index = OrdinalTable[0];
        else
            Index = LdrpNameToOrdinal(Name, ExportDir->NumberOfNames, DllBase, NameTable, OrdinalTable);
    }
    else
    {
        Index = (USHORT)(IMAGE_ORDINAL(Ordinal) - ExportDir->Base);
    }

    AddressOfFunctions = (PULONG)((ULONG_PTR)DllBase + ExportDir->AddressOfFunctions);
    if (((ULONG)Index >= ExportDir->NumberOfFunctions) || !AddressOfFunctions[Index])
        return Name ? STATUS_ENTRYPOINT_NOT_FOUND : STATUS_ORDINAL_NOT_FOUND;

    /* A forwarder: its string lies inside the export directory */
    *Function = (ULONG_PTR)DllBase + AddressOfFunctions[Index];
    if ((*Function > (ULONG_PTR)ExportDir) && (*Function < (ULONG_PTR)ExportDir + ExportDirSize))
    {
        *Forwarder = (PSTR)*Function;
        *ForwarderLimit = (ULONG)((ULONG_PTR)ExportDir + ExportDirSize - *Function);
        return STATUS_REPARSE;
    }
    return STATUS_SUCCESS;
}

/* A module on the lists that is neither loading nor unloading and whose entry point is processed */
static
BOOLEAN
LdrpIsEntryPresentUnlocked(
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    ULONG Flags = *(volatile ULONG *)&LdrEntry->Flags;

    return LdrEntry->InMemoryOrderLinks.Flink &&
           *(volatile USHORT *)&LdrEntry->LoadCount &&
           !(Flags & (LDRP_LOAD_IN_PROGRESS | LDRP_UNLOAD_IN_PROGRESS)) &&
           (Flags & LDRP_ENTRY_PROCESSED);
}

/* A present module whose code may run: the executable, a DLL whose DLL_PROCESS_ATTACH has returned, and a DLL without
   an entry point that is pinned (one loaded later is marked processed before the entry points of the modules it
   imports have run) */
static
BOOLEAN
LdrpIsEntryInitialisedUnlocked(
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    ULONG Flags = *(volatile ULONG *)&LdrEntry->Flags;

    if (!LdrpIsEntryPresentUnlocked(LdrEntry))
        return FALSE;
    if (!(Flags & LDRP_IMAGE_DLL))
        return TRUE;
    if (LdrEntry->EntryPoint)
        return (Flags & LDRP_PROCESS_ATTACH_CALLED) != 0;
    return *(volatile USHORT *)&LdrEntry->LoadCount == 0xFFFF;
}

/* A counted reference (LdrAddRefDll, LdrGetDllHandleEx without LDR_GET_DLL_HANDLE_EX_UNCHANGED_REFCOUNT) to a module
   that is pinned changes nothing, so it is answered under the module list lock (held shared by the caller) instead of
   the loader lock. A pin is only set under the loader lock and never taken back: the answer cannot go stale. */
BOOLEAN
NTAPI
LdrpIsEntryPinnedUnlocked(
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    return LdrpIsEntryInitialisedUnlocked(LdrEntry) &&
           *(volatile USHORT *)&LdrEntry->LoadCount == 0xFFFF;
}

/* The module at BaseAddress is pinned (see LdrpIsEntryPinnedUnlocked); takes the module list lock shared */
BOOLEAN
NTAPI
LdrpIsModulePinnedUnlocked(
    _In_ PVOID BaseAddress)
{
    PLDR_DATA_TABLE_ENTRY Current;
    PLIST_ENTRY ListHead, Next;
    BOOLEAN Pinned = FALSE;

    LdrpAcquireModuleListShared();
    ListHead = &NtCurrentPeb()->Ldr->InLoadOrderModuleList;
    for (Next = ListHead->Flink; Next != ListHead; Next = Next->Flink)
    {
        Current = CONTAINING_RECORD(Next, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
        if (Current->DllBase == BaseAddress && LdrpIsEntryPinnedUnlocked(Current))
        {
            Pinned = TRUE;
            break;
        }
    }
    LdrpReleaseModuleListShared();
    return Pinned;
}

static
BOOLEAN
LdrpHasForwarderReference(
    _In_ PVOID Owner,
    _In_ PVOID Target);

/*
 * The loaded module that the locked path finds for the module part of a forwarder (Module, Length characters), or
 * FALSE when it would have to look further. The locked path (LdrpSnapThunk) converts the name, applies
 * LdrpApplyFileNameRedirection to it (an API set name becomes the full path of its host, an SxS redirection a full
 * path), and LdrpLoadDll adds the default extension to a name without one and asks LdrpCheckForLoadedDll: the hash
 * table by base name for a name without a path, the load order list by full name for a redirected one. These are the
 * same steps on the same lists. A name with a path, a redirected name that no loaded module has as its full name
 * (LdrpCheckForLoadedDll would open and map the file to compare it), and a name not loaded at all (LdrpMapDll) are
 * left to the locked path. Module list lock held shared.
 */
static
BOOLEAN
LdrpFindForwarderTargetUnlocked(
    _In_ PCSTR Module,
    _In_ USHORT Length,
    _Out_ PLDR_DATA_TABLE_ENTRY *Target)
{
    WCHAR NameBuffer[MAX_PATH], StaticBuffer[MAX_PATH], RawBuffer[MAX_PATH + 6];
    ANSI_STRING AnsiName;
    UNICODE_STRING Name, StaticString, RawDllName, *Redirected = NULL;
    BOOLEAN IsRedirected = FALSE, GotExtension = FALSE;
    PLIST_ENTRY ListHead, Next;
    PLDR_DATA_TABLE_ENTRY Current;
    const WCHAR *p;
    NTSTATUS Status;

    AnsiName.Buffer = (PCHAR)Module;
    AnsiName.Length = AnsiName.MaximumLength = Length;
    RtlInitEmptyUnicodeString(&Name, NameBuffer, sizeof(NameBuffer));
    if (!Length || !NT_SUCCESS(RtlAnsiStringToUnicodeString(&Name, &AnsiName, FALSE)))
        return FALSE;

    RtlInitEmptyUnicodeString(&StaticString, StaticBuffer, sizeof(StaticBuffer));
    Status = LdrpApplyFileNameRedirection(&Name, &LdrApiDefaultExtension, &StaticString, NULL, &Redirected, &IsRedirected);
    if (!NT_SUCCESS(Status))
        return FALSE;
    if (!IsRedirected)
        Redirected = &Name;

    /* LdrpLoadDll: the default extension when the file name has none */
    if (Redirected->Length >= sizeof(RawBuffer))
        return FALSE;
    RtlInitEmptyUnicodeString(&RawDllName, RawBuffer, sizeof(RawBuffer));
    RtlCopyUnicodeString(&RawDllName, Redirected);
    for (p = Redirected->Buffer + Redirected->Length / sizeof(WCHAR); p > Redirected->Buffer; )
    {
        p--;
        if (*p == L'.')
        {
            GotExtension = TRUE;
            break;
        }
        if (*p == L'\\')
            break;
    }
    if (!GotExtension)
    {
        if (Redirected->Length + LdrApiDefaultExtension.Length + sizeof(UNICODE_NULL) >= sizeof(RawBuffer))
            return FALSE;
        RtlAppendUnicodeStringToString(&RawDllName, &LdrApiDefaultExtension);
    }
    RawDllName.Buffer[RawDllName.Length / sizeof(WCHAR)] = UNICODE_NULL;
    if (!RawDllName.Buffer[0])
        return FALSE;

    /* LdrpCheckForLoadedDll */
    if (IsRedirected)
    {
        ListHead = &NtCurrentPeb()->Ldr->InLoadOrderModuleList;
        for (Next = ListHead->Flink; Next != ListHead; Next = Next->Flink)
        {
            Current = CONTAINING_RECORD(Next, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
            if (Current->InMemoryOrderLinks.Flink &&
                RtlEqualUnicodeString(&RawDllName, &Current->FullDllName, TRUE))
            {
                *Target = Current;
                return TRUE;
            }
        }
        return FALSE;
    }
    for (p = RawDllName.Buffer; *p; p++)
    {
        if ((*p == L'\\') || (*p == L'/'))
            return FALSE;
    }
    ListHead = &LdrpHashTable[LDR_GET_HASH_ENTRY(RawDllName.Buffer[0])];
    for (Next = ListHead->Flink; Next != ListHead; Next = Next->Flink)
    {
        Current = CONTAINING_RECORD(Next, LDR_DATA_TABLE_ENTRY, HashLinks);
        if (RtlEqualUnicodeString(&RawDllName, &Current->BaseDllName, TRUE))
        {
            *Target = Current;
            return TRUE;
        }
    }
    return FALSE;
}

#define LDRP_UNLOCKED_FORWARDER_STEPS 8

/* The target of a forwarder "NTDLL.Name" or "NTDLL.#Ordinal" (any case); FALSE for any other forwarder, or when the
   target is not a plain export of ntdll */
static
BOOLEAN
LdrpResolveNtdllForwarderUnlocked(
    _In_ PSTR Forwarder,
    _In_ ULONG ForwarderLimit,
    _Out_ PULONG_PTR Function)
{
    static const CHAR NtdllName[] = "ntdll";
    PSTR Target, Unused;
    ULONG Length = sizeof(NtdllName) - sizeof(CHAR), i, TargetOrdinal, UnusedLimit;

    if (!LdrpNtDllDataTableEntry || (ForwarderLimit <= Length + 1) || (Forwarder[Length] != '.'))
        return FALSE;
    for (i = 0; i < Length; i++)
    {
        if ((Forwarder[i] | 0x20) != NtdllName[i])
            return FALSE;
    }
    Target = Forwarder + Length + 1;
    if (!memchr(Target, ANSI_NULL, ForwarderLimit - Length - 1))
        return FALSE;

    if ((Target[0] == '#') && Target[1])
    {
        if (!NT_SUCCESS(RtlCharToInteger(Target + 1, 0, &TargetOrdinal)))
            return FALSE;
        return LdrpFindExportUnlocked(LdrpNtDllDataTableEntry->DllBase, NULL, TargetOrdinal,
                                      Function, &Unused, &UnusedLimit) == STATUS_SUCCESS;
    }
    return LdrpFindExportUnlocked(LdrpNtDllDataTableEntry->DllBase, Target, 0,
                                  Function, &Unused, &UnusedLimit) == STATUS_SUCCESS;
}

/* The module part of a forwarder (Length characters) is "ntdll", in any case. ntdll is the first module of the
   process and is never unloaded; no API set name names it, so its name needs no lookup */
static
BOOLEAN
LdrpIsNtdllForwarder(
    _In_ PCSTR Module,
    _In_ ULONG Length)
{
    static const CHAR NtdllName[] = "ntdll";
    ULONG i;

    if (!LdrpNtDllDataTableEntry || (Length != sizeof(NtdllName) - sizeof(CHAR)))
        return FALSE;
    for (i = 0; i < Length; i++)
    {
        if ((Module[i] | 0x20) != NtdllName[i])
            return FALSE;
    }
    return TRUE;
}

/*
 * Follows the forwarder Forwarder of Owner to the export it names, through a chain of forwarders, as LdrpSnapThunk
 * does under the loader lock, but only where that needs no load and no new reference: every step's target is found
 * by LdrpFindForwarderTargetUnlocked, is present, and is kept loaded for the module that forwards to it already (it
 * is pinned, it is that module itself, or the module holds the reference of an earlier forwarder to it:
 * LdrpAddForwarderReference keeps one per pair and gives back the reference of any later one, so the locked path
 * leaves every load count as it was in that case too). A step's target that forwards further must have run its entry
 * point (a DLL without one needs nothing); the export at the end must be in an initialised module. Anything else
 * (a target to load or still loading, initialising or unloading, a first forwarder of a module to a target that is
 * not pinned, a missing export, a malformed forwarder) returns FALSE and is left to the locked path. A step to ntdll
 * goes to ntdll's entry without a lookup by name. Module list lock held shared.
 */
static
BOOLEAN
LdrpResolveForwarderUnlocked(
    _In_ PLDR_DATA_TABLE_ENTRY Owner,
    _In_ PSTR Forwarder,
    _In_ ULONG ForwarderLimit,
    _Out_ PULONG_PTR Function)
{
    PLDR_DATA_TABLE_ENTRY Target;
    PSTR Dot, Export;
    ULONG Step, ExportOrdinal, Flags;
    NTSTATUS Found;

    for (Step = 0; Step < LDRP_UNLOCKED_FORWARDER_STEPS; Step++)
    {
        /* "Module.Name" or "Module.#Ordinal", terminated inside the export directory (LdrpSnapThunk) */
        Dot = memchr(Forwarder, '.', ForwarderLimit);
        if (!Dot || ((ULONG)(Dot - Forwarder) >= MAX_PATH) ||
            !memchr(Dot, ANSI_NULL, ForwarderLimit - (ULONG)(Dot - Forwarder)))
        {
            return FALSE;
        }
        if (LdrpIsNtdllForwarder(Forwarder, (ULONG)(Dot - Forwarder)))
            Target = LdrpNtDllDataTableEntry;
        else if (!LdrpFindForwarderTargetUnlocked(Forwarder, (USHORT)(Dot - Forwarder), &Target))
            return FALSE;
        if (!LdrpIsEntryPresentUnlocked(Target))
            return FALSE;
        if ((Target != Owner) &&
            (*(volatile USHORT *)&Target->LoadCount != 0xFFFF) &&
            !LdrpHasForwarderReference(Owner->DllBase, Target->DllBase))
        {
            return FALSE;
        }

        /* GetProcAddress of the target: the name fits an ANSI_STRING */
        Export = Dot + 1;
        if (!memchr(Export, ANSI_NULL, min(ForwarderLimit - (ULONG)(Export - Forwarder), MAXUSHORT / 2)))
            return FALSE;
        if ((Export[0] == '#') && Export[1])
        {
            if (!NT_SUCCESS(RtlCharToInteger(Export + 1, 0, &ExportOrdinal)) || !ExportOrdinal)
                return FALSE;
            Found = LdrpFindExportUnlocked(Target->DllBase, NULL, ExportOrdinal, Function, &Forwarder, &ForwarderLimit);
        }
        else
        {
            Found = LdrpFindExportUnlocked(Target->DllBase, Export, 0, Function, &Forwarder, &ForwarderLimit);
        }

        if (Found == STATUS_SUCCESS)
            return LdrpIsEntryInitialisedUnlocked(Target);
        if (Found != STATUS_REPARSE)
            return FALSE;

        /* The target forwards further */
        Flags = *(volatile ULONG *)&Target->Flags;
        if ((Flags & LDRP_IMAGE_DLL) && Target->EntryPoint && !(Flags & LDRP_PROCESS_ATTACH_CALLED))
            return FALSE;
        Owner = Target;
    }

    return FALSE;
}

/*
 * GetProcAddress of a module that is loaded and initialised, without the loader lock. A program may call
 * GetProcAddress with a lock of its own held while another thread holds the loader lock and waits for that lock in
 * code of the program that the loader calls (a DLL entry point, a load notification, a hook of the section mapping):
 * waiting for the loader lock here deadlocks the two threads. The module is looked up and its export table is read
 * under the module list lock held shared: a module leaves the load order list under that lock held exclusively,
 * after its DLL_PROCESS_DETACH and before it is unmapped, so its image stays mapped while the lock is held.
 *
 * Answered only for a module that is on the load order list, neither loading nor unloading (its load count is not 0)
 * and initialised (LdrpIsEntryInitialisedUnlocked), and a module in any other state is waited for: FALSE leaves those
 * to the caller, which takes the loader lock as before. A forwarder is followed by LdrpResolveForwarderUnlocked where
 * that needs no load and no new reference; the address it gives lies in its last target, so a DLL without an entry
 * point that is not pinned (kernelbase.dll) may forward without being initialised itself. A thread that holds the
 * loader lock resolves forwarders the old way, except one to an export of ntdll: it may be inside a load, whose
 * pending entry points the old way runs first and whose nesting of forwarders it counts, and the lock costs it no
 * wait.
 */
static
BOOLEAN
LdrpGetProcedureAddressUnlocked(
    _In_ PVOID BaseAddress,
    _In_opt_ PSTR Name,
    _In_ ULONG Ordinal,
    _Out_ PVOID *ProcedureAddress,
    _Out_ PNTSTATUS Status)
{
    PLDR_DATA_TABLE_ENTRY LdrEntry = NULL, Current;
    PLIST_ENTRY ListHead, Next;
    PSTR Forwarder;
    ULONG Flags, ForwarderLimit;
    ULONG_PTR Function;
    NTSTATUS Found;
    BOOLEAN Answered = FALSE, Initialised;

    LdrpAcquireModuleListShared();

    _SEH2_TRY
    {
        ListHead = &NtCurrentPeb()->Ldr->InLoadOrderModuleList;
        for (Next = ListHead->Flink; Next != ListHead; Next = Next->Flink)
        {
            Current = CONTAINING_RECORD(Next, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
            if (Current->DllBase == BaseAddress)
            {
                LdrEntry = Current;
                break;
            }
        }
        if (!LdrEntry)
            _SEH2_LEAVE;

        /* Loaded completely, not unloading */
        if (!LdrpIsEntryPresentUnlocked(LdrEntry))
            _SEH2_LEAVE;
        Initialised = LdrpIsEntryInitialisedUnlocked(LdrEntry);
        Flags = *(volatile ULONG *)&LdrEntry->Flags;
        if (!Initialised && (!(Flags & LDRP_IMAGE_DLL) || LdrEntry->EntryPoint))
            _SEH2_LEAVE;

        Found = LdrpFindExportUnlocked(LdrEntry->DllBase, Name, Ordinal, &Function, &Forwarder, &ForwarderLimit);
        if (Found == STATUS_REPARSE)
        {
            /* A forwarder to ntdll is answered as it is (also for a thread that holds the loader lock); any other one
               where it needs no load and no new reference */
            if (!LdrpResolveNtdllForwarderUnlocked(Forwarder, ForwarderLimit, &Function) &&
                (RtlIsCriticalSectionLockedByThread(&LdrpLoaderLock) ||
                 !LdrpResolveForwarderUnlocked(LdrEntry, Forwarder, ForwarderLimit, &Function)))
            {
                _SEH2_LEAVE;
            }
            Found = STATUS_SUCCESS;
        }
        else if (!Initialised)
        {
            /* A DLL without an entry point that is not pinned: only its forwarders are answered here */
            _SEH2_LEAVE;
        }
        if (NT_SUCCESS(Found))
            *ProcedureAddress = (PVOID)Function;
        *Status = Found;
        Answered = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* A damaged export table: the caller's lookup reports it */
        Answered = FALSE;
    }
    _SEH2_END;

    LdrpReleaseModuleListShared();
    return Answered;
}

NTSTATUS
NTAPI
LdrpGetProcedureAddress(
    _In_ PVOID BaseAddress,
    _In_opt_ _When_(Ordinal == 0, _Notnull_) PANSI_STRING Name,
    _In_opt_ _When_(Name == NULL, _In_range_(>, 0)) ULONG Ordinal,
    _Out_ PVOID *ProcedureAddress,
    _In_ BOOLEAN ExecuteInit)
{
    NTSTATUS Status = STATUS_SUCCESS;
    UCHAR ImportBuffer[64]; // 128 since NT6.2
    PLDR_DATA_TABLE_ENTRY LdrEntry;
    IMAGE_THUNK_DATA Thunk;
    PVOID ImageBase;
    PIMAGE_IMPORT_BY_NAME ImportName = NULL;
    PIMAGE_EXPORT_DIRECTORY ExportDir;
    ULONG ExportDirSize, Length;
    PLIST_ENTRY Entry;

    /* Show debug message */
    if (ShowSnaps) DPRINT1("LDR: LdrGetProcedureAddress by ");

    /* Check if we got a name */
    if (Name)
    {
        /* Show debug message */
        if (ShowSnaps) DbgPrint("NAME - %s\n", Name->Buffer);

        /* Make sure it's not too long */
        Length = Name->Length +
                 sizeof(CHAR) +
                 FIELD_OFFSET(IMAGE_IMPORT_BY_NAME, Name);
        if (Length > UNICODE_STRING_MAX_BYTES)
        {
            /* Won't have enough space to add the hint */
            return STATUS_NAME_TOO_LONG;
        }

        /* Check if our buffer is large enough */
        if (Length > sizeof(ImportBuffer))
        {
            /* Allocate from heap, plus 2 bytes for the Hint */
            ImportName = RtlAllocateHeap(RtlGetProcessHeap(),
                                         0,
                                         Length);
            if (!ImportName)
            {
                /* Return STATUS_INSUFFICIENT_RESOURCES since NT6.2 */
                return STATUS_INVALID_PARAMETER;
            }
        }
        else
        {
            /* Use our internal buffer */
            ImportName = (PIMAGE_IMPORT_BY_NAME)ImportBuffer;
        }

        /* Clear the hint */
        ImportName->Hint = 0;

        /* Copy the name and null-terminate it */
        RtlCopyMemory(ImportName->Name, Name->Buffer, Name->Length);
        ImportName->Name[Name->Length] = ANSI_NULL;

        /* Clear the high bit */
        ImageBase = ImportName;
        Thunk.u1.AddressOfData = 0;
    }
    else
    {
        /* Do it by ordinal */
        ImageBase = NULL;

        /* Show debug message */
        if (ShowSnaps) DbgPrint("ORDINAL - %lx\n", Ordinal);

        /* Make sure an ordinal was given */
        if (!Ordinal)
        {
            /* No ordinal */
            DPRINT1("No ordinal and no name\n");
            return STATUS_INVALID_PARAMETER;
        }

        /* Set the original flag in the thunk */
        Thunk.u1.Ordinal = Ordinal | IMAGE_ORDINAL_FLAG;
    }

    /* A loaded, initialised module answers without the loader lock */
    if (!LdrpInLdrInit &&
        LdrpGetProcedureAddressUnlocked(BaseAddress,
                                        Name ? (PSTR)ImportName->Name : NULL,
                                        Ordinal,
                                        ProcedureAddress,
                                        &Status))
    {
        if (ImportName && (ImportName != (PIMAGE_IMPORT_BY_NAME)ImportBuffer))
            RtlFreeHeap(RtlGetProcessHeap(), 0, ImportName);
        return Status;
    }

    /* Acquire lock unless we are initting */
    if (!LdrpInLdrInit) RtlEnterCriticalSection(&LdrpLoaderLock);

    _SEH2_TRY
    {
        /* Try to find the loaded DLL */
        if (!LdrpCheckForLoadedDllHandle(BaseAddress, &LdrEntry))
        {
            /* Invalid base */
            DPRINT1("Invalid base address %p\n", BaseAddress);
            Status = STATUS_DLL_NOT_FOUND;
            _SEH2_YIELD(goto Quickie;)
        }

        /* Get the pointer to the export directory */
        ExportDir = RtlImageDirectoryEntryToData(LdrEntry->DllBase,
                                                 TRUE,
                                                 IMAGE_DIRECTORY_ENTRY_EXPORT,
                                                 &ExportDirSize);

        if (!ExportDir)
        {
            DPRINT1("Image %wZ has no exports, but were trying to get procedure %Z. BaseAddress asked 0x%p, got entry BA 0x%p\n",
                    &LdrEntry->BaseDllName, Name, BaseAddress, LdrEntry->DllBase);
            Status = STATUS_PROCEDURE_NOT_FOUND;
            _SEH2_YIELD(goto Quickie;)
        }

        /* Now get the thunk */
        Status = LdrpSnapThunk(LdrEntry->DllBase,
                               ImageBase,
                               &Thunk,
                               &Thunk,
                               ExportDir,
                               ExportDirSize,
                               FALSE,
                               NULL);

        /* A module that a running pass of init routines has not reached yet is initialized first, as by
           LoadLibrary (Windows does so for GetProcAddress too) */
        if ((NT_SUCCESS(Status)) && (ExecuteInit) && (LdrEntry->Flags & LDRP_IMAGE_DLL))
        {
            Status = LdrpInitializePendingEntry(LdrEntry);
        }

        /* Finally, see if we're supposed to run the init routines */
        if ((NT_SUCCESS(Status)) && (ExecuteInit))
        {
            /*
            * It's possible a forwarded entry had us load the DLL. In that case,
            * then we will call its DllMain. Use the last loaded DLL for this.
            */
            Entry = NtCurrentPeb()->Ldr->InInitializationOrderModuleList.Blink;
            LdrEntry = CONTAINING_RECORD(Entry,
                                         LDR_DATA_TABLE_ENTRY,
                                         InInitializationOrderLinks);

            /* Make sure we didn't process it yet*/
            if (!(LdrEntry->Flags & LDRP_ENTRY_PROCESSED))
            {
                /* Call the init routine */
                _SEH2_TRY
                {
                    Status = LdrpRunInitializeRoutines(NULL);
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    /* Get the exception code */
                    Status = _SEH2_GetExceptionCode();
                }
                _SEH2_END;

                /* Check if it succeeded */
                if (!NT_SUCCESS(Status))
                {
                    /* Failed, unload the entry */
                    DPRINT1("Initialization routine failed with 0x%08x\n", Status);
                    LdrUnloadDll(LdrEntry->DllBase);
                    LdrEntry = NULL;
                }
            }
        }

        /* Make sure we're OK till here */
        if (NT_SUCCESS(Status))
        {
            /* Return the address */
            *ProcedureAddress = (PVOID)Thunk.u1.Function;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Just ignore exceptions */
    }
    _SEH2_END;

Quickie:
    /* Cleanup */
    if (ImportName && (ImportName != (PIMAGE_IMPORT_BY_NAME)ImportBuffer))
    {
        /* We allocated from heap, free it */
        RtlFreeHeap(RtlGetProcessHeap(), 0, ImportName);
    }

    /* Release the CS if we entered it */
    if (!LdrpInLdrInit) RtlLeaveCriticalSection(&LdrpLoaderLock);

    /* We're done */
    return Status;
}

NTSTATUS
NTAPI
LdrpLoadDll(IN BOOLEAN Redirected,
            IN PWSTR DllPath OPTIONAL,
            IN PULONG DllCharacteristics OPTIONAL,
            IN PUNICODE_STRING DllName,
            OUT PVOID *BaseAddress,
            IN BOOLEAN CallInit)
{
    PPEB Peb = NtCurrentPeb();
    NTSTATUS Status = STATUS_SUCCESS;
    const WCHAR *p;
    BOOLEAN GotExtension;
    WCHAR c;
    WCHAR NameBuffer[MAX_PATH + 6];
    UNICODE_STRING RawDllName;
    PLDR_DATA_TABLE_ENTRY LdrEntry;
    BOOLEAN InInit = LdrpInLdrInit;

    /* Save the Raw DLL Name */
    if (DllName->Length >= sizeof(NameBuffer)) return STATUS_NAME_TOO_LONG;
    RtlInitEmptyUnicodeString(&RawDllName, NameBuffer, sizeof(NameBuffer));
    RtlCopyUnicodeString(&RawDllName, DllName);

    /* Find the extension, if present */
    /* NOTE: Access violation is expected here in some cases (Buffer[-1]) */
    p = DllName->Buffer + DllName->Length / sizeof(WCHAR) - 1;
    GotExtension = FALSE;
    while (p >= DllName->Buffer)
    {
        c = *p--;
        if (c == L'.')
        {
            GotExtension = TRUE;
            break;
        }
        else if (c == L'\\')
        {
            break;
        }
    }

    /* If no extension was found, add the default extension */
    if (!GotExtension)
    {
        /* Check that we have space to add one */
        if ((DllName->Length + LdrApiDefaultExtension.Length + sizeof(UNICODE_NULL)) >=
            sizeof(NameBuffer))
        {
            /* No space to add the extension */
            DbgPrintEx(DPFLTR_LDR_ID,
                       DPFLTR_ERROR_LEVEL,
                       "LDR: %s - Dll name missing extension; with extension "
                       "added the name is too long\n"
                       "   DllName: (@ %p) \"%wZ\"\n"
                       "   DllName->Length: %u\n",
                       __FUNCTION__,
                       DllName,
                       DllName,
                       DllName->Length);
            return STATUS_NAME_TOO_LONG;
        }

        /* Add it. Needs to be null terminated, thus the length check above */
        (VOID)RtlAppendUnicodeStringToString(&RawDllName,
                                             &LdrApiDefaultExtension);
    }

    /* Check for init flag and acquire lock */
    if (!InInit) RtlEnterCriticalSection(&LdrpLoaderLock);

    _SEH2_TRY
    {
        /* Show debug message */
        if (ShowSnaps)
        {
            DPRINT1("LDR: LdrLoadDll, loading %wZ from %ws\n",
                     &RawDllName,
                     DllPath ? DllPath : L"");
        }

        /* Check if the DLL is already loaded */
        if (!LdrpCheckForLoadedDll(DllPath,
                                   &RawDllName,
                                   FALSE,
                                   Redirected,
                                   &LdrEntry))
        {
            /* Map it */
            Status = LdrpMapDll(DllPath,
                                DllPath,
                                NameBuffer,
                                DllCharacteristics,
                                FALSE,
                                Redirected,
                                &LdrEntry);
            if (!NT_SUCCESS(Status))
                _SEH2_LEAVE;

            /* FIXME: Need to mark the DLL range for the stack DB */
            //RtlpStkMarkDllRange(LdrEntry);

            /* Check if IMAGE_FILE_EXECUTABLE_IMAGE was provided */
            if ((DllCharacteristics) &&
                (*DllCharacteristics & IMAGE_FILE_EXECUTABLE_IMAGE))
            {
                /* This is not a DLL, so remove such data */
                LdrEntry->EntryPoint = NULL;
                LdrEntry->Flags &= ~LDRP_IMAGE_DLL;
            }

            /* Make sure it's a DLL */
            if (LdrEntry->Flags & LDRP_IMAGE_DLL)
            {
                /* Check if this is a .NET Image */
                if (!(LdrEntry->Flags & LDRP_COR_IMAGE))
                {
                    /* Walk the Import Descriptor */
                    Status = LdrpWalkImportDescriptor(DllPath, LdrEntry);
                }

                /* Update load count, unless it's locked */
                if (LdrEntry->LoadCount != 0xFFFF) LdrEntry->LoadCount++;
                LdrpUpdateLoadCount2(LdrEntry, LDRP_UPDATE_REFCOUNT);

                /* Check if we failed */
                if (!NT_SUCCESS(Status))
                {
                    /* Clear entrypoint, and insert into list */
                    LdrEntry->EntryPoint = NULL;
                    InsertTailList(&Peb->Ldr->InInitializationOrderModuleList,
                                   &LdrEntry->InInitializationOrderLinks);

                    /* Cancel the load */
                    LdrpClearLoadInProgress();

                    if (LdrpImportWalkDepth)
                    {
                        /*
                         * This load is nested in an import walk (it is the
                         * target of a forwarder). LdrUnloadDll would also
                         * unmap the modules the outer load has mapped and
                         * not referenced yet, while they are in use. Give
                         * back the reference only: this module stays in the
                         * lists with a load count of 0 and the outer load,
                         * which fails too, unmaps it with its own modules.
                         */
                        if (ShowSnaps)
                        {
                            DbgPrint("LDR: Releasing %wZ (nested load) due to "
                                     "error %x walking import descriptors\n",
                                     DllName,
                                     Status);
                        }
                        LdrpDereferenceNestedLoad(LdrEntry);
                        _SEH2_LEAVE;
                    }

                    /* Unload the DLL */
                    if (ShowSnaps)
                    {
                        DbgPrint("LDR: Unloading %wZ due to error %x walking "
                                 "import descriptors\n",
                                 DllName,
                                 Status);
                    }
                    LdrUnloadDll(LdrEntry->DllBase);

                    /* Return the error */
                    _SEH2_LEAVE;
                }
            }
            else if (LdrEntry->LoadCount != 0xFFFF)
            {
                /* Increase load count */
                LdrEntry->LoadCount++;
            }

            /* Insert it into the list */
            InsertTailList(&Peb->Ldr->InInitializationOrderModuleList,
                           &LdrEntry->InInitializationOrderLinks);

            /* If we have to run the entrypoint, make sure the DB is ready */
            if (CallInit && LdrpLdrDatabaseIsSetup)
            {
                /* Notify Shim Engine */
                if (g_ShimsEnabled)
                {
                    VOID (NTAPI* SE_DllLoaded)(PLDR_DATA_TABLE_ENTRY) = RtlDecodeSystemPointer(g_pfnSE_DllLoaded);
                    SE_DllLoaded(LdrEntry);
                }

                /* Run the init routine */
                Status = LdrpRunInitializeRoutines(NULL);
                if (!NT_SUCCESS(Status))
                {
                    /* Failed, unload the DLL */
                    if (ShowSnaps)
                    {
                        DbgPrint("LDR: Unloading %wZ because either its init "
                                 "routine or one of its static imports failed; "
                                 "status = 0x%08lx\n",
                                 DllName,
                                 Status);
                    }
                    LdrUnloadDll(LdrEntry->DllBase);
                }
            }
            else
            {
                /* The DB isn't ready, which means we were loaded because of a forwarder */
                Status = STATUS_SUCCESS;
            }
        }
        else
        {
            /* We were already loaded. Are we a DLL? */
            if ((LdrEntry->Flags & LDRP_IMAGE_DLL) && (LdrEntry->LoadCount != 0xFFFF))
            {
                /* Increase load count */
                LdrEntry->LoadCount++;
                LdrpUpdateLoadCount2(LdrEntry, LDRP_UPDATE_REFCOUNT);

                /* Clear the load in progress */
                LdrpClearLoadInProgress();
            }
            else
            {
                /* Not a DLL, just increase the load count */
                if (LdrEntry->LoadCount != 0xFFFF) LdrEntry->LoadCount++;
            }

            /* Mapped by a run of init routines that has not reached it yet (a static import of the image, pinned
               or not): initialize it now, so that the caller gets a module that is ready to use */
            if (LdrEntry->Flags & LDRP_IMAGE_DLL)
            {
                Status = LdrpInitializePendingEntry(LdrEntry);
                if (!NT_SUCCESS(Status))
                {
                    LdrpDereferenceNestedLoad(LdrEntry);
                    _SEH2_LEAVE;
                }
            }
        }

    }
    _SEH2_FINALLY
    {
        /* Release the lock */
        if (!InInit) RtlLeaveCriticalSection(&LdrpLoaderLock);
    }
    _SEH2_END;

    /* Check for success */
    if (NT_SUCCESS(Status))
    {
        /* Return the base address */
        *BaseAddress = LdrEntry->DllBase;
    }
    else
    {
        /* Nothing found */
        *BaseAddress = NULL;
    }

    /* Return status */
    return Status;
}

/*
 * Give back a reference that LdrpLoadDll took while an import walk was in
 * progress (the target of a forwarder), without the unload sweep of
 * LdrUnloadDll. A module whose load count drops to 0 stays mapped and listed;
 * it is not initialized, and the cleanup of the failed outer load (or the
 * next LdrUnloadDll) unmaps it.
 */
VOID
NTAPI
LdrpDereferenceNestedLoad(IN PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    PLIST_ENTRY ListHead, Entry;

    /* A pinned module keeps its count */
    if (LdrEntry->LoadCount == 0xFFFF) return;

    ASSERT(LdrEntry->LoadCount != 0);
    if (LdrEntry->LoadCount) LdrEntry->LoadCount--;

    /* LdrpLoadDll referenced the imports of a DLL too */
    if (!(LdrEntry->Flags & LDRP_IMAGE_DLL)) return;
    LdrpUpdateLoadCount2(LdrEntry, LDRP_UPDATE_DEREFCOUNT);

    /* Clear the marks of that walk, as LdrUnloadDll does */
    ListHead = &NtCurrentPeb()->Ldr->InInitializationOrderModuleList;
    for (Entry = ListHead->Flink; Entry != ListHead; Entry = Entry->Flink)
    {
        CONTAINING_RECORD(Entry,
                          LDR_DATA_TABLE_ENTRY,
                          InInitializationOrderLinks)->Flags &= ~LDRP_UNLOAD_IN_PROGRESS;
    }
}

/*
 * Forwarder targets. A DLL that exports a forwarder keeps the target of the
 * forwarder loaded for as long as the DLL is mapped (Windows frees the target
 * with the DLL: nothing stays loaded after FreeLibrary, or after a LoadLibrary
 * that fails). The reference that loading the target took, when a forwarder
 * was resolved, belongs to the DLL: one list of (DLL, target) pairs, guarded
 * by the loader lock, one reference per pair; a change of the list also holds
 * the module list lock exclusively, so that GetProcAddress can read it under
 * that lock held shared (LdrpHasForwarderReference). The pairs of a DLL are
 * given back when the DLL is unmapped (LdrUnloadDll).
 */
typedef struct _LDRP_FORWARDER_REF
{
    LIST_ENTRY Link;
    PVOID Owner;
    PVOID Target;
} LDRP_FORWARDER_REF, *PLDRP_FORWARDER_REF;

static LIST_ENTRY LdrpForwarderRefs = { &LdrpForwarderRefs, &LdrpForwarderRefs };

/* Give back one reference to a module (no unload sweep: see LdrpDereferenceNestedLoad) */
static
VOID
LdrpGiveBackReference(IN PVOID Base)
{
    PLDR_DATA_TABLE_ENTRY Entry;

    if (LdrpCheckForLoadedDllHandle(Base, &Entry) && (Entry->LoadCount != 0) && (Entry->LoadCount != 0xFFFF))
        LdrpDereferenceNestedLoad(Entry);
}

/*
 * The caller holds a reference to Target that loading it took, for the
 * forwarder it has resolved in the exports of Owner. Called with the loader
 * lock held (or while the process starts)
 */
VOID
NTAPI
LdrpAddForwarderReference(IN PVOID Owner,
                          IN PVOID Target)
{
    PLIST_ENTRY Entry;
    PLDRP_FORWARDER_REF Ref;

    /* A DLL that forwards to itself keeps no reference to itself */
    if (Owner != Target)
    {
        for (Entry = LdrpForwarderRefs.Flink; Entry != &LdrpForwarderRefs; Entry = Entry->Flink)
        {
            Ref = CONTAINING_RECORD(Entry, LDRP_FORWARDER_REF, Link);
            if ((Ref->Owner == Owner) && (Ref->Target == Target))
            {
                /* The DLL has the reference of its first forwarder to the target already */
                LdrpGiveBackReference(Target);
                return;
            }
        }

        Ref = RtlAllocateHeap(LdrpHeap, 0, sizeof(*Ref));
        if (Ref)
        {
            Ref->Owner = Owner;
            Ref->Target = Target;
            LdrpAcquireModuleListExclusive();
            InsertTailList(&LdrpForwarderRefs, &Ref->Link);
            LdrpReleaseModuleListExclusive();
            return;
        }

        /* No memory for the pair: the reference stays with the target, as it did before */
        return;
    }

    LdrpGiveBackReference(Target);
}

/*
 * The DLL at Owner is being unmapped: give back the references it holds to
 * the targets of its forwarders. TRUE when there were any (a target whose
 * count drops to 0 is to be unmapped with the DLL). Loader lock held
 */
BOOLEAN
NTAPI
LdrpReleaseForwarderReferences(IN PVOID Owner)
{
    PLIST_ENTRY Entry, Next;
    PLDRP_FORWARDER_REF Ref;
    BOOLEAN Released = FALSE;

    for (Entry = LdrpForwarderRefs.Flink; Entry != &LdrpForwarderRefs; Entry = Next)
    {
        Next = Entry->Flink;
        Ref = CONTAINING_RECORD(Entry, LDRP_FORWARDER_REF, Link);
        if (Ref->Owner != Owner)
            continue;

        LdrpAcquireModuleListExclusive();
        RemoveEntryList(&Ref->Link);
        LdrpReleaseModuleListExclusive();
        LdrpGiveBackReference(Ref->Target);
        RtlFreeHeap(LdrpHeap, 0, Ref);
        Released = TRUE;
    }

    return Released;
}

/*
 * TRUE when Owner holds the reference of a forwarder to Target. For GetProcAddress without the loader lock: the
 * caller holds the module list lock shared, and a pair is inserted and removed under that lock held exclusively (and
 * the loader lock), so the list does not change under the caller. A pair is removed when Owner's load count dropped
 * to 0, before Owner leaves the load order list, and Target keeps the pair's reference until then: Target is not
 * unloaded while Owner is loaded and the pair is listed.
 */
static
BOOLEAN
LdrpHasForwarderReference(
    _In_ PVOID Owner,
    _In_ PVOID Target)
{
    PLIST_ENTRY Entry;
    PLDRP_FORWARDER_REF Ref;

    for (Entry = LdrpForwarderRefs.Flink; Entry != &LdrpForwarderRefs; Entry = Entry->Flink)
    {
        Ref = CONTAINING_RECORD(Entry, LDRP_FORWARDER_REF, Link);
        if ((Ref->Owner == Owner) && (Ref->Target == Target))
            return TRUE;
    }
    return FALSE;
}

ULONG
NTAPI
LdrpClearLoadInProgress(VOID)
{
    PLIST_ENTRY ListHead, Entry;
    PLDR_DATA_TABLE_ENTRY LdrEntry;
    ULONG ModulesCount = 0;

    /* Traverse the init list */
    ListHead = &NtCurrentPeb()->Ldr->InInitializationOrderModuleList;
    Entry = ListHead->Flink;
    while (Entry != ListHead)
    {
        /* Get the loader entry */
        LdrEntry = CONTAINING_RECORD(Entry,
                                     LDR_DATA_TABLE_ENTRY,
                                     InInitializationOrderLinks);

        /* Clear load in progress flag */
        LdrEntry->Flags &= ~LDRP_LOAD_IN_PROGRESS;

        /* Check for modules with entry point count but not processed yet */
        if ((LdrEntry->EntryPoint) &&
            !(LdrEntry->Flags & LDRP_ENTRY_PROCESSED))
        {
            /* Increase counter */
            ModulesCount++;
        }

        /* Advance to the next entry */
        Entry = Entry->Flink;
    }

    /* Return final count */
    return ModulesCount;
}

PVOID LdrpGetShimEngineFunction(PCSZ FunctionName)
{
    ANSI_STRING Function;
    NTSTATUS Status;
    PVOID Address;
    RtlInitAnsiString(&Function, FunctionName);
    /* Skip Dll init */
    Status = LdrpGetProcedureAddress(g_pShimEngineModule, &Function, 0, &Address, FALSE);
    return NT_SUCCESS(Status) ? Address : NULL;
}

VOID
NTAPI
LdrpGetShimEngineInterface()
{
    PVOID SE_DllLoaded = LdrpGetShimEngineFunction("SE_DllLoaded");
    PVOID SE_DllUnloaded = LdrpGetShimEngineFunction("SE_DllUnloaded");
    PVOID SE_InstallBeforeInit = LdrpGetShimEngineFunction("SE_InstallBeforeInit");
    PVOID SE_InstallAfterInit = LdrpGetShimEngineFunction("SE_InstallAfterInit");
    PVOID SE_ProcessDying = LdrpGetShimEngineFunction("SE_ProcessDying");

    if (SE_DllLoaded && SE_DllUnloaded && SE_InstallBeforeInit && SE_InstallAfterInit && SE_ProcessDying)
    {
        g_pfnSE_DllLoaded = RtlEncodeSystemPointer(SE_DllLoaded);
        g_pfnSE_DllUnloaded = RtlEncodeSystemPointer(SE_DllUnloaded);
        g_pfnSE_InstallBeforeInit = RtlEncodeSystemPointer(SE_InstallBeforeInit);
        g_pfnSE_InstallAfterInit = RtlEncodeSystemPointer(SE_InstallAfterInit);
        g_pfnSE_ProcessDying = RtlEncodeSystemPointer(SE_ProcessDying);
        g_ShimsEnabled = TRUE;
    }
    else
    {
        LdrpUnloadShimEngine();
    }
}

VOID
NTAPI
LdrpRunShimEngineInitRoutine(IN ULONG Reason)
{
    PLIST_ENTRY ListHead, Next;
    PLDR_DATA_TABLE_ENTRY LdrEntry;

    ListHead = &NtCurrentPeb()->Ldr->InLoadOrderModuleList;
    Next = ListHead->Flink;
    while (Next != ListHead)
    {
        LdrEntry = CONTAINING_RECORD(Next, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);

        if (g_pShimEngineModule == LdrEntry->DllBase)
        {
            if (LdrEntry->EntryPoint)
            {
                _SEH2_TRY
                {
                    LdrpCallInitRoutine(LdrEntry->EntryPoint, LdrEntry->DllBase, Reason, NULL);
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    DPRINT1("WARNING: Exception 0x%x during LdrpRunShimEngineInitRoutine(%u)\n",
                            _SEH2_GetExceptionCode(), Reason);
                }
                _SEH2_END;
            }
            return;
        }

        Next = Next->Flink;
    }
}

VOID
NTAPI
LdrpLoadShimEngine(IN PWSTR ImageName, IN PUNICODE_STRING ProcessImage, IN PVOID pShimData)
{
    UNICODE_STRING ShimLibraryName;
    PVOID ShimLibrary;
    NTSTATUS Status;
    RtlInitUnicodeString(&ShimLibraryName, ImageName);
    /* We should NOT pass CallInit = TRUE!
       If we do this, other init routines will be called before we get a chance to shim stuff.. */
    Status = LdrpLoadDll(FALSE, NULL, NULL, &ShimLibraryName, &ShimLibrary, FALSE);
    if (NT_SUCCESS(Status))
    {
        g_pShimEngineModule = ShimLibrary;
        LdrpRunShimEngineInitRoutine(DLL_PROCESS_ATTACH);
        LdrpGetShimEngineInterface();
        if (g_ShimsEnabled)
        {
            VOID(NTAPI *SE_InstallBeforeInit)(PUNICODE_STRING, PVOID);
            SE_InstallBeforeInit = RtlDecodeSystemPointer(g_pfnSE_InstallBeforeInit);
            SE_InstallBeforeInit(ProcessImage, pShimData);
        }
    }
}

VOID
NTAPI
LdrpUnloadShimEngine()
{
    /* Make sure we do not call into the shim engine anymore */
    g_ShimsEnabled = FALSE;
    LdrpRunShimEngineInitRoutine(DLL_PROCESS_DETACH);
    LdrUnloadDll(g_pShimEngineModule);
    g_pShimEngineModule = NULL;
}

/* EOF */
