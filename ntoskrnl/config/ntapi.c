/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/config/ntapi.c
 * PURPOSE:         Configuration Manager - Internal Registry APIs
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 *                  Eric Kohl
 */

/* INCLUDES ******************************************************************/

#include "ntoskrnl.h"
#define NDEBUG
#include "debug.h"

#ifdef BUILD_WOW64_ENABLED
#include <wow64reg.h>
#endif

BOOLEAN CmBootAcceptFirstTime = TRUE;
BOOLEAN CmFirstTime = TRUE;

#ifdef BUILD_WOW64_ENABLED
/*
 * Registry view requested through the access mask of an open or create.
 * A process running under WoW64 always has its view selectors applied (its
 * 32-bit code reaches the kernel through the translator, which chooses the
 * default view). For a native caller the selectors are ignored, as on
 * Windows, unless advapi32 marked the request: the registry API chooses the
 * view there. Both selectors at once are invalid for every caller.
 * The selectors and the marker are not access rights and are removed.
 */
static
NTSTATUS
CmpGetWow64View(
    _Inout_ PACCESS_MASK DesiredAccess,
    _Out_ PULONG Wow64Flags)
{
    ULONG Flags = *DesiredAccess & KEY_WOW64_RES;
    BOOLEAN Marked = (*DesiredAccess & CM_WOW64_VIEW_REQUEST) != 0;

    *DesiredAccess &= ~(KEY_WOW64_RES | CM_WOW64_VIEW_REQUEST);
    *Wow64Flags = 0;
    if (Flags == KEY_WOW64_RES) return STATUS_INVALID_PARAMETER;
    if (Marked || PsGetCurrentProcess()->Wow64Process) *Wow64Flags = Flags;
    return STATUS_SUCCESS;
}
#endif


/* PRIVATE FUNCTIONS *********************************************************/

/*
 * Adapted from ntoskrnl/include/internal/ob_x.h:ObpReleaseObjectCreateInformation()
 */
VOID
ReleaseCapturedObjectAttributes(
    _In_ POBJECT_ATTRIBUTES CapturedObjectAttributes,
    _In_ KPROCESSOR_MODE AccessMode)
{
    /* Check if we have a security descriptor */
    if (CapturedObjectAttributes->SecurityDescriptor)
    {
        /* Release it */
        SeReleaseSecurityDescriptor(CapturedObjectAttributes->SecurityDescriptor,
                                    AccessMode,
                                    TRUE);
        CapturedObjectAttributes->SecurityDescriptor = NULL;
    }

    /* Check if we have an object name */
    if (CapturedObjectAttributes->ObjectName)
    {
        /* Release it */
        ReleaseCapturedUnicodeString(CapturedObjectAttributes->ObjectName, AccessMode);
    }
}

/*
 * Adapted from ntoskrnl/ob/oblife.c:ObpCaptureObjectCreateInformation()
 */
NTSTATUS
ProbeAndCaptureObjectAttributes(
    _Out_ POBJECT_ATTRIBUTES CapturedObjectAttributes,
    _Out_ PUNICODE_STRING ObjectName,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_ BOOLEAN CaptureSecurity)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PSECURITY_DESCRIPTOR SecurityDescriptor;
    // PSECURITY_QUALITY_OF_SERVICE SecurityQos;
    PUNICODE_STRING LocalObjectName = NULL;

    /* Zero out the Capture Data */
    RtlZeroMemory(CapturedObjectAttributes, sizeof(*CapturedObjectAttributes));

    /* SEH everything here for protection */
    _SEH2_TRY
    {
        /* Check if we got attributes */
        if (ObjectAttributes)
        {
            /* Check if we're in user mode */
            if (AccessMode != KernelMode)
            {
                /* Probe the attributes */
                ProbeForRead(ObjectAttributes,
                             sizeof(OBJECT_ATTRIBUTES),
                             sizeof(ULONG));
            }

            /* Validate the Size and Attributes */
            if ((ObjectAttributes->Length != sizeof(OBJECT_ATTRIBUTES)) ||
                (ObjectAttributes->Attributes & ~OBJ_VALID_KERNEL_ATTRIBUTES))  // Understood as all the possible valid attributes
            {
                /* Invalid combination, fail */
                _SEH2_YIELD(return STATUS_INVALID_PARAMETER);
            }

            /* Set some Create Info and do not allow user-mode kernel handles */
            CapturedObjectAttributes->Length = sizeof(OBJECT_ATTRIBUTES);
            CapturedObjectAttributes->RootDirectory = ObjectAttributes->RootDirectory;
            CapturedObjectAttributes->Attributes = ObpValidateAttributes(ObjectAttributes->Attributes, AccessMode);
            LocalObjectName = ObjectAttributes->ObjectName;
            SecurityDescriptor = ObjectAttributes->SecurityDescriptor;
            // SecurityQos = ObjectAttributes->SecurityQualityOfService;

            /* Check if we have a security descriptor */
            if (CaptureSecurity && SecurityDescriptor)
            {
                /*
                 * Capture it.
                 * Note: This has an implicit memory barrier due
                 * to the function call, so cleanup is safe here.
                 */
                Status = SeCaptureSecurityDescriptor(SecurityDescriptor,
                                                     AccessMode,
                                                     NonPagedPool,
                                                     TRUE,
                                                     &CapturedObjectAttributes->
                                                        SecurityDescriptor);
                if (!NT_SUCCESS(Status))
                {
                    /* Capture failed, quit */
                    CapturedObjectAttributes->SecurityDescriptor = NULL;
                    _SEH2_YIELD(return Status);
                }
            }
            else
            {
                CapturedObjectAttributes->SecurityDescriptor = NULL;
            }

#if 0
// We don't use the QoS!

            /* Check if we have QoS */
            if (SecurityQos)
            {
                /* Check if we came from user mode */
                if (AccessMode != KernelMode)
                {
                    /* Validate the QoS */
                    ProbeForRead(SecurityQos,
                                 sizeof(SECURITY_QUALITY_OF_SERVICE),
                                 sizeof(ULONG));
                }

                /* Save Info */
                CapturedObjectAttributes->SecurityQualityOfService = *SecurityQos;
                CapturedObjectAttributes->SecurityQos =
                    &CapturedObjectAttributes->SecurityQualityOfService;
            }
#else
            CapturedObjectAttributes->SecurityQualityOfService = NULL;
#endif
        }
        else
        {
            /* We don't have a name */
            LocalObjectName = NULL;
        }
    }
    _SEH2_EXCEPT(ExSystemExceptionFilter())
    {
        /* Cleanup and return the exception code */
        ReleaseCapturedObjectAttributes(CapturedObjectAttributes, AccessMode);
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /* Now check if the Object Attributes had an Object Name */
    if (LocalObjectName)
    {
        Status = ProbeAndCaptureUnicodeString(ObjectName, AccessMode, LocalObjectName);
    }
    else
    {
        /* Clear the string */
        RtlInitEmptyUnicodeString(ObjectName, NULL, 0);

        /* It cannot have specified a Root Directory */
        if (CapturedObjectAttributes->RootDirectory)
        {
            Status = STATUS_OBJECT_NAME_INVALID;
        }
    }

    /* Set the caputured object attributes name pointer to the one the user gave to us */
    CapturedObjectAttributes->ObjectName = ObjectName;

    /* Cleanup if we failed */
    if (!NT_SUCCESS(Status))
    {
        ReleaseCapturedObjectAttributes(CapturedObjectAttributes, AccessMode);
    }

    /* Return status to caller */
    return Status;
}

static
NTSTATUS
CmpConvertHandleToKernelHandle(
    _In_ HANDLE SourceHandle,
    _In_opt_ POBJECT_TYPE ObjectType,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ KPROCESSOR_MODE AccessMode,
    _Out_ PHANDLE KernelHandle)
{
    NTSTATUS Status;
    PVOID Object;

    *KernelHandle = NULL;

    /* NULL handle is valid */
    if (SourceHandle == NULL)
        return STATUS_SUCCESS;

    /* Get the object pointer */
    Status = ObReferenceObjectByHandle(SourceHandle,
                                       DesiredAccess,
                                       ObjectType,
                                       AccessMode,
                                       &Object,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Create a kernel handle from the pointer */
    Status = ObOpenObjectByPointer(Object,
                                   OBJ_KERNEL_HANDLE,
                                   NULL,
                                   DesiredAccess,
                                   ObjectType,
                                   KernelMode,
                                   KernelHandle);

    /* Dereference the object */
    ObDereferenceObject(Object);
    return Status;
}

/*
 * Gets a referenced key object from the caller's OBJECT_ATTRIBUTES, for a service that
 * needs the object only for its own use. The attributes are captured once, and the
 * temporary handle lives in the kernel handle table, so that no other thread of the
 * caller can close or replace it. The caller's access rights are still checked.
 */
static
NTSTATUS
CmpReferenceKeyByAttributes(
    _In_ POBJECT_ATTRIBUTES TargetKey,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PCM_KEY_BODY *KeyBody)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES Captured;
    UNICODE_STRING Name;
    HANDLE KmRootDir = NULL, Handle;

    *KeyBody = NULL;

    Status = ProbeAndCaptureObjectAttributes(&Captured, &Name, PreviousMode, TargetKey, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    /* A root directory is only used to resolve the name: no access to it is required */
    Status = CmpConvertHandleToKernelHandle(Captured.RootDirectory,
                                            NULL,
                                            0,
                                            PreviousMode,
                                            &KmRootDir);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    Captured.RootDirectory = KmRootDir;
    Captured.Attributes |= OBJ_KERNEL_HANDLE;
    if (PreviousMode != KernelMode)
        Captured.Attributes |= OBJ_FORCE_ACCESS_CHECK;

    Status = ObOpenObjectByName(&Captured,
                                CmpKeyObjectType,
                                KernelMode,
                                NULL,
                                DesiredAccess,
                                NULL,
                                &Handle);
    if (NT_SUCCESS(Status))
    {
        Status = ObReferenceObjectByHandle(Handle,
                                           DesiredAccess,
                                           CmpKeyObjectType,
                                           KernelMode,
                                           (PVOID*)KeyBody,
                                           NULL);
        ObCloseHandle(Handle, KernelMode);
    }

Cleanup:
    if (KmRootDir)
        ObCloseHandle(KmRootDir, KernelMode);
    ReleaseCapturedObjectAttributes(&Captured, PreviousMode);
    return Status;
}


/* FUNCTIONS *****************************************************************/

NTSTATUS
NTAPI
NtCreateKey(OUT PHANDLE KeyHandle,
            IN ACCESS_MASK DesiredAccess,
            IN POBJECT_ATTRIBUTES ObjectAttributes,
            IN ULONG TitleIndex,
            IN PUNICODE_STRING Class OPTIONAL,
            IN ULONG CreateOptions,
            OUT PULONG Disposition OPTIONAL)
{
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    CM_PARSE_CONTEXT ParseContext = {0};
    HANDLE Handle;
    PAGED_CODE();

    DPRINT("NtCreateKey(Path: %wZ, Root %x, Access: %x, CreateOptions %x)\n",
            ObjectAttributes->ObjectName, ObjectAttributes->RootDirectory,
            DesiredAccess, CreateOptions);

    /* View selectors are not access rights. Native i386 ignores them. */
#ifdef BUILD_WOW64_ENABLED
    Status = CmpGetWow64View(&DesiredAccess, &ParseContext.Wow64Flags);
    if (!NT_SUCCESS(Status)) return Status;
#else
    DesiredAccess &= ~KEY_WOW64_RES;
#endif

    /* Check for user-mode caller */
    if (PreviousMode != KernelMode)
    {
        /* Prepare to probe parameters */
        _SEH2_TRY
        {
            /* Probe the key handle */
            ProbeForWriteHandle(KeyHandle);
            *KeyHandle = NULL;

            /* Probe object attributes */
            ProbeForRead(ObjectAttributes,
                         sizeof(OBJECT_ATTRIBUTES),
                         sizeof(ULONG));

            /* The probe does not touch the memory: a NULL pointer must fault (STATUS_ACCESS_VIOLATION on Windows) */
            (VOID)*(volatile ULONG *)ObjectAttributes;

            if (Disposition)
                ProbeForWriteUlong(Disposition);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;

        /*
         * Capture the class: it is copied into the hive while the key is
         * created, long after the probe, and must not be read from the
         * caller's memory then.
         */
        if (Class)
        {
            Status = ProbeAndCaptureUnicodeString(&ParseContext.Class, PreviousMode, Class);
            if (!NT_SUCCESS(Status))
                return Status;
        }
    }
    else
    {
        /* Save the class directly */
        if (Class) ParseContext.Class = *Class;
    }

    /* Setup the parse context */
    ParseContext.CreateOperation = TRUE;
    ParseContext.CreateOptions = CreateOptions;

    /* Do the create */
    Status = ObOpenObjectByName(ObjectAttributes,
                                CmpKeyObjectType,
                                PreviousMode,
                                NULL,
                                DesiredAccess,
                                &ParseContext,
                                &Handle);

    /* Free the captured class */
    if (Class && PreviousMode != KernelMode)
        ReleaseCapturedUnicodeString(&ParseContext.Class, PreviousMode);

    _SEH2_TRY
    {
        /* Return data to user */
        if (NT_SUCCESS(Status)) *KeyHandle = Handle;
        if (Disposition) *Disposition = ParseContext.Disposition;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Get the status */
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    DPRINT("Returning handle %x, Status %x.\n", Handle, Status);

    /* Return status */
    return Status;
}

/*
 * The Perflib language keys. Windows answers an open of
 * HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Perflib\009 and \CurrentLanguage with STATUS_PREDEFINED_HANDLE
 * (the handle is a plain one, advapi32 returns HKEY_PERFORMANCE_TEXT / HKEY_PERFORMANCE_NLSTEXT in its place) and
 * every registry call that reads or changes such a handle fails with STATUS_INVALID_HANDLE (the winetest
 * advapi32 registry test_perflib_key, which passes on Windows Server 2022; measured there too: the open answers
 * STATUS_PREDEFINED_HANDLE with every option, REG_OPTION_DONT_VIRTUALIZE included). The code that reads the counter
 * texts for the text performance keys needs the values themselves: it opens the key with this system's own open
 * option bit below, which no Windows program uses, and gets an ordinary handle.
 */
#define CMP_OPEN_PLAIN_PERFLIB 0x40000000

#define CmpRejectPerflibText(KeyObject)                 \
    if ((KeyObject)->PerflibText)                       \
    {                                                   \
        ObDereferenceObject(KeyObject);                 \
        return STATUS_INVALID_HANDLE;                   \
    }

/* Is the last name of the key (the KCB's name block: a compressed name has a byte per character) @Name? */
static
BOOLEAN
CmpKcbNameIs(IN PCM_KEY_CONTROL_BLOCK Kcb,
             IN PCWSTR Name)
{
    PCM_NAME_CONTROL_BLOCK NameBlock = Kcb ? Kcb->NameBlock : NULL;
    USHORT i, Chars = (USHORT)wcslen(Name);

    if (!NameBlock) return FALSE;
    if (NameBlock->Compressed)
    {
        if (NameBlock->NameLength != Chars) return FALSE;
        for (i = 0; i < Chars; i++)
        {
            if (RtlUpcaseUnicodeChar(((PUCHAR)NameBlock->Name)[i]) != RtlUpcaseUnicodeChar(Name[i])) return FALSE;
        }
        return TRUE;
    }
    if (NameBlock->NameLength != Chars * sizeof(WCHAR)) return FALSE;
    for (i = 0; i < Chars; i++)
    {
        if (RtlUpcaseUnicodeChar(NameBlock->Name[i]) != RtlUpcaseUnicodeChar(Name[i])) return FALSE;
    }
    return TRUE;
}

BOOLEAN
CmpIsPerflibTextKey(IN PCM_KEY_CONTROL_BLOCK Kcb)
{
    static const PCWSTR Path[] = { L"Perflib", L"CurrentVersion", L"Windows NT", L"Microsoft", L"SOFTWARE", L"MACHINE" };
    ULONG i;

    if (!CmpKcbNameIs(Kcb, L"009") && !CmpKcbNameIs(Kcb, L"CurrentLanguage")) return FALSE;
    for (i = 0; i < RTL_NUMBER_OF(Path); i++)
    {
        Kcb = Kcb->ParentKcb;
        if (!Kcb || !CmpKcbNameIs(Kcb, Path[i])) return FALSE;
    }
    return TRUE;
}

/*
 * Legal OpenOptions bits accepted by NtOpenKeyEx. REG_OPTION_OPEN_LINK is
 * honored (open the symbolic-link key itself rather than its target).
 * REG_OPTION_BACKUP_RESTORE and REG_OPTION_DONT_VIRTUALIZE (0x10, Win7+)
 * are accepted for application compatibility but have no effect: ReactOS
 * performs neither backup-intent opens nor registry virtualization. The
 * registry ACL audit (cmacl.c) reads REG_OPTION_BACKUP_RESTORE to model the
 * Windows decision; it does not change the open.
 */
#define CMP_OPEN_LEGAL_OPTIONS \
    (REG_OPTION_OPEN_LINK | REG_OPTION_BACKUP_RESTORE | 0x00000010 | CMP_OPEN_PLAIN_PERFLIB)

/*
 * Shared open path for NtOpenKey / NtOpenKeyEx. With OpenOptions == 0 this
 * is byte-for-byte equivalent to the historical NtOpenKey behavior.
 */
static
NTSTATUS
CmpOpenKeyInternal(OUT PHANDLE KeyHandle,
                   IN ACCESS_MASK DesiredAccess,
                   IN POBJECT_ATTRIBUTES ObjectAttributes,
                   IN ULONG OpenOptions)
{
    CM_PARSE_CONTEXT ParseContext = {0};
    HANDLE Handle;
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PAGED_CODE();
    DPRINT("CmpOpenKeyInternal(Path: %wZ, Root %x, Access: %x, Options: %x)\n",
            ObjectAttributes->ObjectName, ObjectAttributes->RootDirectory,
            DesiredAccess, OpenOptions);

    /* Reject options we don't recognize, matching Windows validation */
    if (OpenOptions & ~CMP_OPEN_LEGAL_OPTIONS) return STATUS_INVALID_PARAMETER;

    /* View selectors are not access rights. Native i386 ignores them. */
#ifdef BUILD_WOW64_ENABLED
    Status = CmpGetWow64View(&DesiredAccess, &ParseContext.Wow64Flags);
    if (!NT_SUCCESS(Status)) return Status;
#else
    DesiredAccess &= ~KEY_WOW64_RES;
#endif

    /*
     * REG_OPTION_OPEN_LINK is legal but does nothing here: Windows opens the target of a symbolic link
     * unless the OBJ_OPENLINK object attribute is set (measured on Windows Server 2022: ntdll_winetest
     * reg test_symlinks, NtOpenKeyEx with REG_OPTION_OPEN_LINK and no OBJ_OPENLINK). The advapi32
     * RegOpenKeyEx turns the option into OBJ_OPENLINK itself.
     * REG_OPTION_BACKUP_RESTORE rides along for the registry ACL audit only.
     */
    ParseContext.CreateOptions = OpenOptions & REG_OPTION_BACKUP_RESTORE;

    /* A user-mode open of a Perflib language key is flagged in the parse routine, on the key it found */
    ParseContext.CheckPerflibText = (PreviousMode != KernelMode && !(OpenOptions & CMP_OPEN_PLAIN_PERFLIB));

    /* Check for user-mode caller */
    if (PreviousMode != KernelMode)
    {
        /* Prepare to probe parameters */
        _SEH2_TRY
        {
            /* Probe the key handle */
            ProbeForWriteHandle(KeyHandle);
            *KeyHandle = NULL;

            /* Probe object attributes */
            ProbeForRead(ObjectAttributes,
                         sizeof(OBJECT_ATTRIBUTES),
                         sizeof(ULONG));

            /* The probe does not touch the memory: a NULL pointer must fault (STATUS_ACCESS_VIOLATION on Windows) */
            (VOID)*(volatile ULONG *)ObjectAttributes;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Just let the object manager handle this */
    Status = ObOpenObjectByName(ObjectAttributes,
                                CmpKeyObjectType,
                                PreviousMode,
                                NULL,
                                DesiredAccess,
                                &ParseContext,
                                &Handle);

    /* Only do this if we succeeded */
    if (NT_SUCCESS(Status))
    {
        /* A Perflib language key was flagged by the parse routine: answer STATUS_PREDEFINED_HANDLE (see CmpRejectPerflibText) */
        if (Status == STATUS_SUCCESS && ParseContext.PerflibText)
            Status = STATUS_PREDEFINED_HANDLE;

        _SEH2_TRY
        {
            /* Return the handle to caller */
            *KeyHandle = Handle;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Get the status */
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    DPRINT("Returning handle %x, Status %x.\n", Handle, Status);

    /* Return status */
    return Status;
}

NTSTATUS
NTAPI
NtOpenKey(OUT PHANDLE KeyHandle,
          IN ACCESS_MASK DesiredAccess,
          IN POBJECT_ATTRIBUTES ObjectAttributes)
{
    /* Identical to NtOpenKeyEx with no open options */
    return CmpOpenKeyInternal(KeyHandle, DesiredAccess, ObjectAttributes, 0);
}

NTSTATUS
NTAPI
NtOpenKeyEx(OUT PHANDLE KeyHandle,
            IN ACCESS_MASK DesiredAccess,
            IN POBJECT_ATTRIBUTES ObjectAttributes,
            IN ULONG OpenOptions)
{
    return CmpOpenKeyInternal(KeyHandle,
                              DesiredAccess,
                              ObjectAttributes,
                              OpenOptions);
}

/*
 * Transacted registry access. There is no kernel transaction manager here, so no
 * transaction object can exist: like Windows (measured, Windows 10 22H2) the
 * transaction handle is validated before anything else is looked at, a handle
 * that is NULL, invalid or closed is STATUS_INVALID_HANDLE, and a handle to any
 * other kind of object (event, process, ...) is STATUS_OBJECT_TYPE_MISMATCH.
 */
static
NTSTATUS
CmpCheckTransactionHandle(IN HANDLE TransactionHandle)
{
    PVOID Object;
    NTSTATUS Status;

    Status = ObReferenceObjectByHandle(TransactionHandle,
                                       0,
                                       NULL,
                                       ExGetPreviousMode(),
                                       &Object,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    ObDereferenceObject(Object);
    return STATUS_OBJECT_TYPE_MISMATCH;
}

NTSTATUS
NTAPI
NtOpenKeyTransacted(OUT PHANDLE KeyHandle,
                    IN ACCESS_MASK DesiredAccess,
                    IN POBJECT_ATTRIBUTES ObjectAttributes,
                    IN HANDLE TransactionHandle)
{
    PAGED_CODE();
    return CmpCheckTransactionHandle(TransactionHandle);
}

NTSTATUS
NTAPI
NtOpenKeyTransactedEx(OUT PHANDLE KeyHandle,
                      IN ACCESS_MASK DesiredAccess,
                      IN POBJECT_ATTRIBUTES ObjectAttributes,
                      IN ULONG OpenOptions,
                      IN HANDLE TransactionHandle)
{
    PAGED_CODE();
    return CmpCheckTransactionHandle(TransactionHandle);
}

NTSTATUS
NTAPI
NtCreateKeyTransacted(OUT PHANDLE KeyHandle,
                      IN ACCESS_MASK DesiredAccess,
                      IN POBJECT_ATTRIBUTES ObjectAttributes,
                      IN ULONG TitleIndex,
                      IN PUNICODE_STRING Class OPTIONAL,
                      IN ULONG CreateOptions,
                      IN HANDLE TransactionHandle,
                      OUT PULONG Disposition OPTIONAL)
{
    PAGED_CODE();
    return CmpCheckTransactionHandle(TransactionHandle);
}


NTSTATUS
NTAPI
NtDeleteKey(IN HANDLE KeyHandle)
{
    PCM_KEY_BODY KeyObject;
    NTSTATUS Status;
    REG_DELETE_KEY_INFORMATION DeleteKeyInfo;
    REG_POST_OPERATION_INFORMATION PostOperationInfo;
    PAGED_CODE();
    DPRINT("NtDeleteKey(KH 0x%p)\n", KeyHandle);

    /* Verify that the handle is valid and is a registry key */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       DELETE,
                                       CmpKeyObjectType,
                                       ExGetPreviousMode(),
                                       (PVOID*)&KeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;
    CmpRejectPerflibText(KeyObject);

    /* Setup the callback */
    PostOperationInfo.Object = (PVOID)KeyObject;
    DeleteKeyInfo.Object = (PVOID)KeyObject;
    Status = CmiCallRegisteredCallbacks(RegNtPreDeleteKey, &DeleteKeyInfo);
    if (NT_SUCCESS(Status))
    {
        /* Check if we are read-only */
        if ((KeyObject->KeyControlBlock->ExtFlags & CM_KCB_READ_ONLY_KEY) ||
            (KeyObject->KeyControlBlock->ParentKcb->ExtFlags & CM_KCB_READ_ONLY_KEY))
        {
            /* Fail */
            Status = STATUS_ACCESS_DENIED;
        }
        else
        {
            /* Call the internal API */
            Status = CmDeleteKey(KeyObject);
        }

        /* Do post callback */
        PostOperationInfo.Status = Status;
        CmiCallRegisteredCallbacks(RegNtPostDeleteKey, &PostOperationInfo);
    }

    /* Dereference and return status */
    ObDereferenceObject(KeyObject);
    return Status;
}

NTSTATUS
NTAPI
NtEnumerateKey(IN HANDLE KeyHandle,
               IN ULONG Index,
               IN KEY_INFORMATION_CLASS KeyInformationClass,
               OUT PVOID KeyInformation,
               IN ULONG Length,
               OUT PULONG ResultLength)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    NTSTATUS Status;
    PCM_KEY_BODY KeyObject;
    REG_ENUMERATE_KEY_INFORMATION EnumerateKeyInfo;
    REG_POST_OPERATION_INFORMATION PostOperationInfo;
    PAGED_CODE();
    DPRINT("NtEnumerateKey() KH 0x%p, Index 0x%x, KIC %d, Length %lu\n",
           KeyHandle, Index, KeyInformationClass, Length);

    /* Reject classes we don't know about */
    if ((KeyInformationClass != KeyBasicInformation) &&
        (KeyInformationClass != KeyNodeInformation)  &&
        (KeyInformationClass != KeyFullInformation))
    {
        /* Fail */
        return STATUS_INVALID_PARAMETER;
    }

    /* Verify that the handle is valid and is a registry key */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       KEY_ENUMERATE_SUB_KEYS,
                                       CmpKeyObjectType,
                                       PreviousMode,
                                       (PVOID*)&KeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;
    CmpRejectPerflibText(KeyObject);

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWriteUlong(ResultLength);
            ProbeForWrite(KeyInformation,
                          Length,
                          sizeof(ULONG));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Dereference and return status */
            ObDereferenceObject(KeyObject);
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Setup the callback */
    PostOperationInfo.Object = (PVOID)KeyObject;
    EnumerateKeyInfo.Object = (PVOID)KeyObject;
    EnumerateKeyInfo.Index = Index;
    EnumerateKeyInfo.KeyInformationClass = KeyInformationClass;
    EnumerateKeyInfo.Length = Length;
    EnumerateKeyInfo.ResultLength = ResultLength;

    /* Do the callback */
    Status = CmiCallRegisteredCallbacks(RegNtPreEnumerateKey, &EnumerateKeyInfo);
    if (NT_SUCCESS(Status))
    {
        /* Call the internal API */
        Status = CmEnumerateKey(KeyObject->KeyControlBlock,
                                Index,
                                KeyInformationClass,
                                KeyInformation,
                                Length,
                                ResultLength);

        /* Do the post callback */
        PostOperationInfo.Status = Status;
        CmiCallRegisteredCallbacks(RegNtPostEnumerateKey, &PostOperationInfo);
    }

    /* Dereference and return status */
    ObDereferenceObject(KeyObject);
    DPRINT("Returning status %x.\n", Status);
    return Status;
}

NTSTATUS
NTAPI
NtEnumerateValueKey(IN HANDLE KeyHandle,
                    IN ULONG Index,
                    IN KEY_VALUE_INFORMATION_CLASS KeyValueInformationClass,
                    OUT PVOID KeyValueInformation,
                    IN ULONG Length,
                    OUT PULONG ResultLength)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    NTSTATUS Status;
    PCM_KEY_BODY KeyObject;
    REG_ENUMERATE_VALUE_KEY_INFORMATION EnumerateValueKeyInfo;
    REG_POST_OPERATION_INFORMATION PostOperationInfo;

    PAGED_CODE();

    DPRINT("NtEnumerateValueKey() KH 0x%p, Index 0x%x, KVIC %d, Length %lu\n",
           KeyHandle, Index, KeyValueInformationClass, Length);

    /* Reject classes we don't know about */
    if ((KeyValueInformationClass != KeyValueBasicInformation)       &&
        (KeyValueInformationClass != KeyValueFullInformation)        &&
        (KeyValueInformationClass != KeyValuePartialInformation)     &&
        (KeyValueInformationClass != KeyValueFullInformationAlign64) &&
        (KeyValueInformationClass != KeyValuePartialInformationAlign64))
    {
        /* Fail */
        return STATUS_INVALID_PARAMETER;
    }

    /* Verify that the handle is valid and is a registry key */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       KEY_QUERY_VALUE,
                                       CmpKeyObjectType,
                                       PreviousMode,
                                       (PVOID*)&KeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;
    CmpRejectPerflibText(KeyObject);

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWriteUlong(ResultLength);
            ProbeForWrite(KeyValueInformation,
                          Length,
                          sizeof(ULONG));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Dereference and return status */
            ObDereferenceObject(KeyObject);
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Setup the callback */
    PostOperationInfo.Object = (PVOID)KeyObject;
    EnumerateValueKeyInfo.Object = (PVOID)KeyObject;
    EnumerateValueKeyInfo.Index = Index;
    EnumerateValueKeyInfo.KeyValueInformationClass = KeyValueInformationClass;
    EnumerateValueKeyInfo.KeyValueInformation = KeyValueInformation;
    EnumerateValueKeyInfo.Length = Length;
    EnumerateValueKeyInfo.ResultLength = ResultLength;

    /* Do the callback */
    Status = CmiCallRegisteredCallbacks(RegNtPreEnumerateValueKey,
                                        &EnumerateValueKeyInfo);
    if (NT_SUCCESS(Status))
    {
        /* Call the internal API */
        Status = CmEnumerateValueKey(KeyObject->KeyControlBlock,
                                     Index,
                                     KeyValueInformationClass,
                                     KeyValueInformation,
                                     Length,
                                     ResultLength);

        /* Do the post callback */
        PostOperationInfo.Status = Status;
        CmiCallRegisteredCallbacks(RegNtPostEnumerateValueKey, &PostOperationInfo);
    }

    /* Dereference and return status */
    ObDereferenceObject(KeyObject);
    return Status;
}

NTSTATUS
NTAPI
NtQueryKey(IN HANDLE KeyHandle,
           IN KEY_INFORMATION_CLASS KeyInformationClass,
           OUT PVOID KeyInformation,
           IN ULONG Length,
           OUT PULONG ResultLength)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    NTSTATUS Status;
    PCM_KEY_BODY KeyObject;
    REG_QUERY_KEY_INFORMATION QueryKeyInfo;
    REG_POST_OPERATION_INFORMATION PostOperationInfo;
    OBJECT_HANDLE_INFORMATION HandleInfo;
    PAGED_CODE();
    DPRINT("NtQueryKey() KH 0x%p, KIC %d, Length %lu\n",
           KeyHandle, KeyInformationClass, Length);

    /* Reject invalid classes */
    if ((KeyInformationClass != KeyBasicInformation) &&
        (KeyInformationClass != KeyNodeInformation)  &&
        (KeyInformationClass != KeyFullInformation)  &&
        (KeyInformationClass != KeyNameInformation) &&
        (KeyInformationClass != KeyCachedInformation) &&
        (KeyInformationClass != KeyFlagsInformation))
    {
        /* Fail */
        return STATUS_INVALID_PARAMETER;
    }

    /* Check if just the name is required */
    if (KeyInformationClass == KeyNameInformation)
    {
        /* Ignore access level */
        Status = ObReferenceObjectByHandle(KeyHandle,
                                           0,
                                           CmpKeyObjectType,
                                           PreviousMode,
                                           (PVOID*)&KeyObject,
                                           &HandleInfo);
        if (NT_SUCCESS(Status))
        {
            /* At least a single bit of access is required */
            if (!HandleInfo.GrantedAccess)
            {
                /* No such luck */
                ObDereferenceObject(KeyObject);
                Status = STATUS_ACCESS_DENIED;
            }
        }
    }
    else
    {
        /* Get a reference */
        Status = ObReferenceObjectByHandle(KeyHandle,
                                           KEY_QUERY_VALUE,
                                           CmpKeyObjectType,
                                           PreviousMode,
                                           (PVOID*)&KeyObject,
                                           NULL);
    }

    /* Quit on failure */
    if (!NT_SUCCESS(Status)) return Status;
    CmpRejectPerflibText(KeyObject);

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWriteUlong(ResultLength);
            ProbeForWrite(KeyInformation,
                          Length,
                          sizeof(ULONG));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Dereference and return status */
            ObDereferenceObject(KeyObject);
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Setup the callback */
    PostOperationInfo.Object = (PVOID)KeyObject;
    QueryKeyInfo.Object = (PVOID)KeyObject;
    QueryKeyInfo.KeyInformationClass = KeyInformationClass;
    QueryKeyInfo.KeyInformation = KeyInformation;
    QueryKeyInfo.Length = Length;
    QueryKeyInfo.ResultLength = ResultLength;

    /* Do the callback */
    Status = CmiCallRegisteredCallbacks(RegNtPreQueryKey, &QueryKeyInfo);
    if (NT_SUCCESS(Status))
    {
        /* Call the internal API */
        Status = CmQueryKey(KeyObject->KeyControlBlock,
                            KeyInformationClass,
                            KeyInformation,
                            Length,
                            ResultLength);

        /* Do the post callback */
        PostOperationInfo.Status = Status;
        CmiCallRegisteredCallbacks(RegNtPostQueryKey, &PostOperationInfo);
    }

    /* Dereference and return status */
    ObDereferenceObject(KeyObject);
    return Status;
}

NTSTATUS
NTAPI
NtQueryValueKey(IN HANDLE KeyHandle,
                IN PUNICODE_STRING ValueName,
                IN KEY_VALUE_INFORMATION_CLASS KeyValueInformationClass,
                OUT PVOID KeyValueInformation,
                IN ULONG Length,
                OUT PULONG ResultLength)
{
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PCM_KEY_BODY KeyObject;
    REG_QUERY_VALUE_KEY_INFORMATION QueryValueKeyInfo;
    REG_POST_OPERATION_INFORMATION PostOperationInfo;
    UNICODE_STRING ValueNameCopy;

    PAGED_CODE();

    DPRINT("NtQueryValueKey() KH 0x%p, VN '%wZ', KVIC %d, Length %lu\n",
        KeyHandle, ValueName, KeyValueInformationClass, Length);

    /* Reject classes we don't know about */
    if ((KeyValueInformationClass != KeyValueBasicInformation)       &&
        (KeyValueInformationClass != KeyValueFullInformation)        &&
        (KeyValueInformationClass != KeyValuePartialInformation)     &&
        (KeyValueInformationClass != KeyValueFullInformationAlign64) &&
        (KeyValueInformationClass != KeyValuePartialInformationAlign64))
    {
        /* Fail */
        return STATUS_INVALID_PARAMETER;
    }

    /* Verify that the handle is valid and is a registry key */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       KEY_QUERY_VALUE,
                                       CmpKeyObjectType,
                                       PreviousMode,
                                       (PVOID*)&KeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;
    CmpRejectPerflibText(KeyObject);

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWriteUlong(ResultLength);
            ProbeForWrite(KeyValueInformation,
                          Length,
                          sizeof(ULONG));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Dereference and return status */
            ObDereferenceObject(KeyObject);
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Capture the string */
    Status = ProbeAndCaptureUnicodeString(&ValueNameCopy, PreviousMode, ValueName);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Make sure the name is aligned properly */
    if (ValueNameCopy.Length & (sizeof(WCHAR) - 1))
    {
        /* It isn't, so we'll fail */
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    /* Ignore any null characters at the end */
    while (ValueNameCopy.Length &&
           !(ValueNameCopy.Buffer[ValueNameCopy.Length / sizeof(WCHAR) - 1]))
    {
        /* Skip it */
        ValueNameCopy.Length -= sizeof(WCHAR);
    }

    /* Setup the callback */
    PostOperationInfo.Object = (PVOID)KeyObject;
    QueryValueKeyInfo.Object = (PVOID)KeyObject;
    QueryValueKeyInfo.ValueName = &ValueNameCopy;
    QueryValueKeyInfo.KeyValueInformationClass = KeyValueInformationClass;
    QueryValueKeyInfo.Length = Length;
    QueryValueKeyInfo.ResultLength = ResultLength;

    /* Do the callback */
    Status = CmiCallRegisteredCallbacks(RegNtPreQueryValueKey, &QueryValueKeyInfo);
    if (NT_SUCCESS(Status))
    {
        /* Call the internal API */
        Status = CmQueryValueKey(KeyObject->KeyControlBlock,
                                 ValueNameCopy,
                                 KeyValueInformationClass,
                                 KeyValueInformation,
                                 Length,
                                 ResultLength);

        /* Do the post callback */
        PostOperationInfo.Status = Status;
        CmiCallRegisteredCallbacks(RegNtPostQueryValueKey, &PostOperationInfo);
    }

Quit:
    if (ValueNameCopy.Buffer)
        ReleaseCapturedUnicodeString(&ValueNameCopy, PreviousMode);

    /* Dereference and return status */
    ObDereferenceObject(KeyObject);
    return Status;
}

NTSTATUS
NTAPI
NtSetValueKey(IN HANDLE KeyHandle,
              IN PUNICODE_STRING ValueName,
              IN ULONG TitleIndex,
              IN ULONG Type,
              IN PVOID Data,
              IN ULONG DataSize)
{
    NTSTATUS Status = STATUS_SUCCESS;
    KPROCESSOR_MODE PreviousMode;
    PCM_KEY_BODY KeyObject;
    REG_SET_VALUE_KEY_INFORMATION SetValueKeyInfo;
    REG_POST_OPERATION_INFORMATION PostOperationInfo;
    UNICODE_STRING ValueNameCopy;

    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();

    /* Verify that the handle is valid and is a registry key */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       KEY_SET_VALUE,
                                       CmpKeyObjectType,
                                       PreviousMode,
                                       (PVOID*)&KeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;
    CmpRejectPerflibText(KeyObject);

    if (!DataSize)
        Data = NULL;

    /* Probe and copy the data */
    if ((PreviousMode != KernelMode) && (DataSize != 0))
    {
        PVOID DataCopy = NULL;

        _SEH2_TRY
        {
            ProbeForRead(Data, DataSize, 1);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
        {
            /* Dereference and return status */
            ObDereferenceObject(KeyObject);
            return Status;
        }

        DataCopy = ExAllocatePoolWithTag(PagedPool, DataSize, TAG_CM);
        if (!DataCopy)
        {
            /* Dereference and return status */
            ObDereferenceObject(KeyObject);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        _SEH2_TRY
        {
            RtlCopyMemory(DataCopy, Data, DataSize);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
        {
            /* Dereference and return status */
            ExFreePoolWithTag(DataCopy, TAG_CM);
            ObDereferenceObject(KeyObject);
            return Status;
        }

        Data = DataCopy;
    }

    /* Capture the string */
    Status = ProbeAndCaptureUnicodeString(&ValueNameCopy, PreviousMode, ValueName);
    if (!NT_SUCCESS(Status))
        goto Quit;

    DPRINT("NtSetValueKey() KH 0x%p, VN '%wZ', TI %x, T %lu, DS %lu\n",
        KeyHandle, &ValueNameCopy, TitleIndex, Type, DataSize);

    /* Make sure the name is aligned, not too long, and the data under 4GB */
    if ((ValueNameCopy.Length > 32767) ||
        (ValueNameCopy.Length & (sizeof(WCHAR) - 1)) ||
        (DataSize > 0x80000000))
    {
        /* Fail */
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    /* Ignore any null characters at the end */
    while (ValueNameCopy.Length &&
           !(ValueNameCopy.Buffer[ValueNameCopy.Length / sizeof(WCHAR) - 1]))
    {
        /* Skip it */
        ValueNameCopy.Length -= sizeof(WCHAR);
    }

    /* Don't touch read-only keys */
    if (KeyObject->KeyControlBlock->ExtFlags & CM_KCB_READ_ONLY_KEY)
    {
        /* Fail */
        Status = STATUS_ACCESS_DENIED;
        goto Quit;
    }

    /* Setup callback */
    PostOperationInfo.Object = (PVOID)KeyObject;
    SetValueKeyInfo.Object = (PVOID)KeyObject;
    SetValueKeyInfo.ValueName = &ValueNameCopy;
    SetValueKeyInfo.TitleIndex = TitleIndex;
    SetValueKeyInfo.Type = Type;
    SetValueKeyInfo.Data = Data;
    SetValueKeyInfo.DataSize = DataSize;

    /* Do the callback */
    Status = CmiCallRegisteredCallbacks(RegNtPreSetValueKey, &SetValueKeyInfo);
    if (NT_SUCCESS(Status))
    {
        /* Call the internal API */
        Status = CmSetValueKey(KeyObject->KeyControlBlock,
                               &ValueNameCopy,
                               Type,
                               Data,
                               DataSize);

        /* Do the post-callback */
        PostOperationInfo.Status = Status;
        CmiCallRegisteredCallbacks(RegNtPostSetValueKey, &PostOperationInfo);
    }

Quit:
    if (ValueNameCopy.Buffer)
        ReleaseCapturedUnicodeString(&ValueNameCopy, PreviousMode);

    if ((PreviousMode != KernelMode) && Data)
        ExFreePoolWithTag(Data, TAG_CM);

    /* Dereference and return status */
    ObDereferenceObject(KeyObject);
    return Status;
}

NTSTATUS
NTAPI
NtDeleteValueKey(IN HANDLE KeyHandle,
                 IN PUNICODE_STRING ValueName)
{
    NTSTATUS Status;
    PCM_KEY_BODY KeyObject;
    REG_DELETE_VALUE_KEY_INFORMATION DeleteValueKeyInfo;
    REG_POST_OPERATION_INFORMATION PostOperationInfo;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    UNICODE_STRING ValueNameCopy;

    PAGED_CODE();

    /* Verify that the handle is valid and is a registry key */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       KEY_SET_VALUE,
                                       CmpKeyObjectType,
                                       PreviousMode,
                                       (PVOID*)&KeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;
    CmpRejectPerflibText(KeyObject);

    /* Capture the string */
    Status = ProbeAndCaptureUnicodeString(&ValueNameCopy, PreviousMode, ValueName);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Make sure the name is aligned properly */
    if (ValueNameCopy.Length & (sizeof(WCHAR) - 1))
    {
        /* It isn't, so we'll fail */
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    /* Don't touch read-only keys */
    if (KeyObject->KeyControlBlock->ExtFlags & CM_KCB_READ_ONLY_KEY)
    {
        /* Fail */
        Status = STATUS_ACCESS_DENIED;
        goto Quit;
    }

    /* Do the callback */
    DeleteValueKeyInfo.Object = (PVOID)KeyObject;
    DeleteValueKeyInfo.ValueName = &ValueNameCopy;
    Status = CmiCallRegisteredCallbacks(RegNtPreDeleteValueKey,
                                        &DeleteValueKeyInfo);
    if (NT_SUCCESS(Status))
    {
        /* Call the internal API */
        Status = CmDeleteValueKey(KeyObject->KeyControlBlock, ValueNameCopy);

        /* Do the post callback */
        PostOperationInfo.Object = (PVOID)KeyObject;
        PostOperationInfo.Status = Status;
        CmiCallRegisteredCallbacks(RegNtPostDeleteValueKey,
                                   &PostOperationInfo);
    }

Quit:
    if (ValueNameCopy.Buffer)
        ReleaseCapturedUnicodeString(&ValueNameCopy, PreviousMode);

    /* Dereference and return status */
    ObDereferenceObject(KeyObject);
    return Status;
}

NTSTATUS
NTAPI
NtFlushKey(IN HANDLE KeyHandle)
{
    NTSTATUS Status;
    PCM_KEY_BODY KeyObject;
    PAGED_CODE();

    /* Get the key object */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       0,
                                       CmpKeyObjectType,
                                       ExGetPreviousMode(),
                                       (PVOID*)&KeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;

    /* Lock the registry */
    CmpLockRegistry();

    /* Lock the KCB */
    CmpAcquireKcbLockShared(KeyObject->KeyControlBlock);

    /* Make sure KCB isn't deleted */
    if (KeyObject->KeyControlBlock->Delete)
    {
        /* Fail */
        Status = STATUS_KEY_DELETED;
    }
    else
    {
        /* Call the internal API */
        Status = CmFlushKey(KeyObject->KeyControlBlock, FALSE);
    }

    /* Release the locks */
    CmpReleaseKcbLock(KeyObject->KeyControlBlock);
    CmpUnlockRegistry();

    /* Dereference the object and return status */
    ObDereferenceObject(KeyObject);
    return Status;
}

NTSTATUS
NTAPI
NtLoadKey(IN POBJECT_ATTRIBUTES KeyObjectAttributes,
          IN POBJECT_ATTRIBUTES FileObjectAttributes)
{
    /* Call the newer API */
    return NtLoadKeyEx(KeyObjectAttributes, FileObjectAttributes, 0, NULL, NULL, 0, NULL, NULL);
}

NTSTATUS
NTAPI
NtLoadKey2(IN POBJECT_ATTRIBUTES KeyObjectAttributes,
           IN POBJECT_ATTRIBUTES FileObjectAttributes,
           IN ULONG Flags)
{
    /* Call the newer API */
    return NtLoadKeyEx(KeyObjectAttributes, FileObjectAttributes, Flags, NULL, NULL, 0, NULL, NULL);
}

NTSTATUS
NTAPI
NtLoadKeyEx(IN POBJECT_ATTRIBUTES TargetKey,
            IN POBJECT_ATTRIBUTES SourceFile,
            IN ULONG Flags,
            IN HANDLE TrustClassKey OPTIONAL,
            IN HANDLE Event OPTIONAL,
            IN ACCESS_MASK DesiredAccess,
            OUT PHANDLE RootHandle OPTIONAL,
            OUT PIO_STATUS_BLOCK IoStatus OPTIONAL)
{
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    BOOLEAN AppHive = !!(Flags & REG_APP_HIVE);
    BOOLEAN Privileged;
    HANDLE NewRootHandle = NULL;
    PCMHIVE PinnedHive = NULL;
    OBJECT_ATTRIBUTES CapturedTargetKey;
    OBJECT_ATTRIBUTES CapturedSourceFile;
    UNICODE_STRING TargetKeyName, SourceFileName;
    HANDLE KmTargetKeyRootDir = NULL, KmSourceFileRootDir = NULL;
    PCM_KEY_BODY KeyBody = NULL;
    ULONG RootHandleAttributes = 0;

    PAGED_CODE();

    UNREFERENCED_PARAMETER(IoStatus);

    /* Validate privilege. A caller without it is judged as before: only REG_NO_LAZY_FLUSH is a flag for it */
    Privileged = SeSinglePrivilegeCheck(SeRestorePrivilege, PreviousMode);

    /* Validate flags */
    if (Flags & ~(REG_NO_LAZY_FLUSH | (Privileged ? REG_APP_HIVE : 0)))
        return STATUS_INVALID_PARAMETER;

    if (!Privileged)
    {
        DPRINT1("Restore Privilege missing!\n");
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    /* The root handle is the way to an application hive, and only an application hive has one */
    if ((RootHandle != NULL) != AppHive)
        return STATUS_INVALID_PARAMETER_7;
    if (AppHive && Event != NULL)
        return STATUS_INVALID_PARAMETER_5;

    /* Block APCs */
    KeEnterCriticalRegion();

    /* Check for user-mode caller */
    if (PreviousMode != KernelMode)
    {
        /* Prepare to probe parameters */
        _SEH2_TRY
        {
            /* Probe target key */
            ProbeForRead(TargetKey,
                         sizeof(OBJECT_ATTRIBUTES),
                         sizeof(ULONG));

            /* Probe source file */
            ProbeForRead(SourceFile,
                         sizeof(OBJECT_ATTRIBUTES),
                         sizeof(ULONG));

            /* The root handle is written after the load: a bad pointer must fail before it */
            if (RootHandle)
            {
                ProbeForWrite(RootHandle, sizeof(HANDLE), sizeof(HANDLE));
                *RootHandle = NULL;
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            Status = _SEH2_GetExceptionCode();
            _SEH2_YIELD(goto Quit);
        }
        _SEH2_END;
    }

    /* Probe and capture the target key attributes, including the security */
    Status = ProbeAndCaptureObjectAttributes(&CapturedTargetKey,
                                             &TargetKeyName,
                                             PreviousMode,
                                             TargetKey,
                                             TRUE);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /*
     * The handle to the root of an application hive carries the attributes the caller asked for: inheritable
     * or not, and a kernel handle only for a caller that is the kernel (the flag means nothing to user mode)
     */
    RootHandleAttributes = CapturedTargetKey.Attributes & OBJ_INHERIT;
    if (PreviousMode == KernelMode)
        RootHandleAttributes |= CapturedTargetKey.Attributes & OBJ_KERNEL_HANDLE;

    /*
     * Probe and capture the source file attributes, but not the security.
     * A proper security context is built by CmLoadKey().
     */
    Status = ProbeAndCaptureObjectAttributes(&CapturedSourceFile,
                                             &SourceFileName,
                                             PreviousMode,
                                             SourceFile,
                                             FALSE);
    if (!NT_SUCCESS(Status))
    {
        ReleaseCapturedObjectAttributes(&CapturedTargetKey, PreviousMode);
        goto Quit;
    }

    /*
     * An application hive is loaded at an absolute \REGISTRY\A\<name>, one component, and nothing else
     * is loaded at or below \REGISTRY\A (the parser refuses a link node in the wrong place as well).
     */
    {
        static const UNICODE_STRING AppRoot = RTL_CONSTANT_STRING(L"\\REGISTRY\\" CMP_APP_HIVE_ROOT_NAME);
        UNICODE_STRING Head = TargetKeyName;
        ULONG RootChars = AppRoot.Length / sizeof(WCHAR), Chars = TargetKeyName.Length / sizeof(WCHAR), i;
        BOOLEAN UnderApp = FALSE, OneName = FALSE;

        if (!CapturedTargetKey.RootDirectory && Chars >= RootChars)
        {
            Head.Length = AppRoot.Length;
            if (RtlEqualUnicodeString(&Head, &AppRoot, TRUE) &&
                (Chars == RootChars || TargetKeyName.Buffer[RootChars] == OBJ_NAME_PATH_SEPARATOR))
            {
                UnderApp = TRUE;
                OneName = Chars > RootChars + 1 && TargetKeyName.Buffer[Chars - 1] != OBJ_NAME_PATH_SEPARATOR;
                for (i = RootChars + 1; i < Chars && OneName; i++)
                    if (TargetKeyName.Buffer[i] == OBJ_NAME_PATH_SEPARATOR)
                        OneName = FALSE;
            }
        }
        if (AppHive ? !(UnderApp && OneName) : UnderApp)
        {
            Status = STATUS_ACCESS_DENIED;
            goto Cleanup;
        }
    }

    /* Make sure the target key root directory handle is a kernel handle */
    Status = CmpConvertHandleToKernelHandle(CapturedTargetKey.RootDirectory,
                                            CmpKeyObjectType,
                                            KEY_READ,
                                            PreviousMode,
                                            &KmTargetKeyRootDir);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    CapturedTargetKey.RootDirectory = KmTargetKeyRootDir;
    CapturedTargetKey.Attributes |= OBJ_KERNEL_HANDLE;

    /* Make sure the source file root directory handle is a kernel handle */
    Status = CmpConvertHandleToKernelHandle(CapturedSourceFile.RootDirectory,
                                            IoFileObjectType,
                                            FILE_TRAVERSE,
                                            PreviousMode,
                                            &KmSourceFileRootDir);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    CapturedSourceFile.RootDirectory = KmSourceFileRootDir;
    CapturedSourceFile.Attributes |= OBJ_KERNEL_HANDLE;

    /* Check if we have a trust class */
    if (TrustClassKey)
    {
        /* Reference it */
        Status = ObReferenceObjectByHandle(TrustClassKey,
                                           0,
                                           CmpKeyObjectType,
                                           PreviousMode,
                                           (PVOID*)&KeyBody,
                                           NULL);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }

    /* Call the internal API */
    Status = CmLoadKey(&CapturedTargetKey,
                       &CapturedSourceFile,
                       Flags,
                       KeyBody,
                       AppHive ? &PinnedHive : NULL);

    /* Dereference the trust key, if any */
    if (KeyBody) ObDereferenceObject(KeyBody);

    /*
     * The root handle of an application hive: a new key body of the root key control block of the hive that
     * was just loaded (or shared), not a second look-up of the name, which could find another hive. The
     * hive is pinned until the handle exists, and the handle keeps it loaded: it is unloaded when the last
     * key body of it is gone, so a failure here unloads it again.
     */
    if (NT_SUCCESS(Status) && AppHive)
    {
        Status = CmOpenAppHiveRoot(PinnedHive, DesiredAccess, RootHandleAttributes, &NewRootHandle);
        if (NT_SUCCESS(Status))
        {
            _SEH2_TRY
            {
                *RootHandle = NewRootHandle;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
                ObCloseHandle(NewRootHandle, PreviousMode);
            }
            _SEH2_END;
        }
    }

    /* The hold on the hive is given back: the root handle (if any) keeps it loaded now, or nothing does */
    if (PinnedHive && InterlockedDecrement(&PinnedHive->AppBodies) <= 1)
        CmpAppHiveQueueUnload();

Cleanup:
    /* Close the local kernel handles */
    if (KmSourceFileRootDir)
        ObCloseHandle(KmSourceFileRootDir, KernelMode);
    if (KmTargetKeyRootDir)
        ObCloseHandle(KmTargetKeyRootDir, KernelMode);

    /* Release the captured object attributes */
    ReleaseCapturedObjectAttributes(&CapturedSourceFile, PreviousMode);
    ReleaseCapturedObjectAttributes(&CapturedTargetKey, PreviousMode);

Quit:
    /* Bring back APCs */
    KeLeaveCriticalRegion();

    /* Return status */
    return Status;
}

NTSTATUS
NTAPI
NtNotifyChangeKey(IN HANDLE KeyHandle,
                  IN HANDLE Event,
                  IN PIO_APC_ROUTINE ApcRoutine OPTIONAL,
                  IN PVOID ApcContext OPTIONAL,
                  OUT PIO_STATUS_BLOCK IoStatusBlock,
                  IN ULONG CompletionFilter,
                  IN BOOLEAN WatchTree,
                  OUT PVOID Buffer,
                  IN ULONG Length,
                  IN BOOLEAN Asynchronous)
{
    /* Call the newer API */
    return NtNotifyChangeMultipleKeys(KeyHandle,
                                      0,
                                      NULL,
                                      Event,
                                      ApcRoutine,
                                      ApcContext,
                                      IoStatusBlock,
                                      CompletionFilter,
                                      WatchTree,
                                      Buffer,
                                      Length,
                                      Asynchronous);
}

NTSTATUS
NTAPI
NtInitializeRegistry(IN USHORT Flag)
{
    BOOLEAN SetupBoot;
    NTSTATUS Status = STATUS_SUCCESS;
    PAGED_CODE();

    /* Always do this as kernel mode */
    if (KeGetPreviousMode() == UserMode)
        return ZwInitializeRegistry(Flag);

    /* Enough of the system has booted by now */
    Ki386PerfEnd();

    /* Validate flag */
    if (Flag > CM_BOOT_FLAG_MAX) return STATUS_INVALID_PARAMETER;

    /* Check if boot was accepted */
    if ((Flag >= CM_BOOT_FLAG_ACCEPTED) && (Flag <= CM_BOOT_FLAG_MAX))
    {
        /* Only allow once */
        if (!CmBootAcceptFirstTime) return STATUS_ACCESS_DENIED;
        CmBootAcceptFirstTime = FALSE;

        /* Get the control set accepted */
        Flag -= CM_BOOT_FLAG_ACCEPTED;
        if (Flag)
        {
            /* Save the last known good boot */
            Status = CmpSaveBootControlSet(Flag);

            /* Notify HAL */
            HalEndOfBoot();

            /* Enable lazy flush */
            CmpHoldLazyFlush = FALSE;
            CmpLazyFlush();
            return Status;
        }

        /* Otherwise, invalid boot */
        return STATUS_INVALID_PARAMETER;
    }

    /* Check if this was a setup boot */
    SetupBoot = (Flag == CM_BOOT_FLAG_SETUP ? TRUE : FALSE);

    /* Make sure we're only called once */
    if (!CmFirstTime) return STATUS_ACCESS_DENIED;
    CmFirstTime = FALSE;

    /* Lock the registry exclusively */
    CmpLockRegistryExclusive();

    /* Initialize the hives and lazy flusher */
    CmpCmdInit(SetupBoot);

    /* Save version data */
    CmpSetVersionData();

    /* Release the registry lock */
    CmpUnlockRegistry();

    /* Registry key security: the checks that need every machine hive (and the file system) */
    CmpAclBootHivesLoaded(SetupBoot);
    return STATUS_SUCCESS;
}

/* The most keys one NtCompactKeys call takes */
#define CMP_MAX_COMPACT_KEYS    0x10000

NTSTATUS
NTAPI
NtCompactKeys(IN ULONG Count,
              IN PHANDLE KeyArray)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PCM_KEY_BODY KeyBody;
    HANDLE Handle;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG i;

    PAGED_CODE();

    /* Compacting a hive rewrites it: the same privilege as saving one */
    if (!SeSinglePrivilegeCheck(SeBackupPrivilege, PreviousMode))
        return STATUS_PRIVILEGE_NOT_HELD;

    /* The array of handles is not unbounded */
    if (Count > CMP_MAX_COMPACT_KEYS)
        return STATUS_INVALID_PARAMETER;

    /* Every handle must name a key. Each is fetched once from the caller's array. */
    for (i = 0; i < Count; i++)
    {
        _SEH2_TRY
        {
            if (PreviousMode != KernelMode)
                ProbeForRead(&KeyArray[i], sizeof(HANDLE), sizeof(HANDLE));
            Handle = ((volatile HANDLE *)KeyArray)[i];
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;

        Status = ObReferenceObjectByHandle(Handle,
                                           0,
                                           CmpKeyObjectType,
                                           PreviousMode,
                                           (PVOID*)&KeyBody,
                                           NULL);
        if (!NT_SUCCESS(Status))
            return Status;
        ObDereferenceObject(KeyBody);
    }

    /* The hives of this registry are kept as they are; compacting them is only a space
     * optimisation that nothing can observe, so there is nothing more to do. */
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtCompressKey(IN HANDLE Key)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

// FIXME: different for different windows versions!
#define PRODUCT_ACTIVATION_VERSION 7749

NTSTATUS
NTAPI
NtLockProductActivationKeys(IN PULONG pPrivateVer,
                            IN PULONG pSafeMode)
{
    KPROCESSOR_MODE PreviousMode;

    PreviousMode = ExGetPreviousMode();
    _SEH2_TRY
    {
        /* Check if the caller asked for the version */
        if (pPrivateVer != NULL)
        {
            /* For user mode, probe it */
            if (PreviousMode != KernelMode)
            {
                ProbeForWriteUlong(pPrivateVer);
            }

            /* Return the expected version */
            *pPrivateVer = PRODUCT_ACTIVATION_VERSION;
        }

        /* Check if the caller asked for safe mode mode state */
        if (pSafeMode != NULL)
        {
            /* For user mode, probe it */
            if (PreviousMode != KernelMode)
            {
                ProbeForWriteUlong(pSafeMode);
            }

            /* Return the safe boot mode state */
            *pSafeMode = InitSafeBootMode;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtLockRegistryKey(IN HANDLE KeyHandle)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtNotifyChangeMultipleKeys(IN HANDLE MasterKeyHandle,
                           IN ULONG Count,
                           IN POBJECT_ATTRIBUTES SlaveObjects,
                           IN HANDLE Event,
                           IN PIO_APC_ROUTINE ApcRoutine OPTIONAL,
                           IN PVOID ApcContext OPTIONAL,
                           OUT PIO_STATUS_BLOCK IoStatusBlock,
                           IN ULONG CompletionFilter,
                           IN BOOLEAN WatchTree,
                           OUT PVOID Buffer,
                           IN ULONG Length,
                           IN BOOLEAN Asynchronous)
{
    /* Watching several keys at once (slave objects) is not supported yet */
    if (Count != 0)
    {
        UNIMPLEMENTED_ONCE;
        return STATUS_NOT_IMPLEMENTED;
    }

    /* The change data buffer is not used by the registry */
    return CmpNotifyChangeKey(MasterKeyHandle,
                              Event,
                              ApcRoutine,
                              ApcContext,
                              IoStatusBlock,
                              CompletionFilter,
                              WatchTree,
                              Asynchronous);
}

/* The most values one NtQueryMultipleValueKey call takes */
#define CMP_MAX_MULTIPLE_VALUES 0x10000

typedef struct _CMP_MULTIPLE_VALUE_RESULT
{
    ULONG Type;
    ULONG DataLength;
    ULONG DataOffset;
} CMP_MULTIPLE_VALUE_RESULT, *PCMP_MULTIPLE_VALUE_RESULT;

NTSTATUS
NTAPI
NtQueryMultipleValueKey(IN HANDLE KeyHandle,
                        IN OUT PKEY_VALUE_ENTRY ValueList,
                        IN ULONG NumberOfValues,
                        OUT PVOID Buffer,
                        IN OUT PULONG Length,
                        OUT PULONG ReturnLength)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PCM_KEY_BODY KeyObject;
    PCMP_MULTIPLE_VALUE_RESULT Results = NULL;
    UNICODE_STRING ValueName;
    PUNICODE_STRING UserName;
    KEY_VALUE_PARTIAL_INFORMATION Header;
    PKEY_VALUE_PARTIAL_INFORMATION Full;
    ULONG BufferLength = 0, HeaderLength, FullLength, i, Offset, Required = 0;
    ULONG64 End;
    BOOLEAN Overflow = FALSE;
    NTSTATUS Status;

    PAGED_CODE();

    /* The key must be open for reading its values */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       KEY_QUERY_VALUE,
                                       CmpKeyObjectType,
                                       PreviousMode,
                                       (PVOID*)&KeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (NumberOfValues > CMP_MAX_MULTIPLE_VALUES)
    {
        ObDereferenceObject(KeyObject);
        return STATUS_INVALID_PARAMETER;
    }

    /* Probe, and fetch the buffer length once: every later decision uses this copy */
    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
        {
            ProbeForWriteUlong(Length);
            if (ReturnLength)
                ProbeForWriteUlong(ReturnLength);
        }
        BufferLength = *(volatile ULONG *)Length;
        if (PreviousMode != KernelMode)
        {
            ProbeForWrite(Buffer, BufferLength, 1);
            if (NumberOfValues)
                ProbeForWrite(ValueList, NumberOfValues * sizeof(*ValueList), sizeof(ULONG));
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ObDereferenceObject(KeyObject);
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (NumberOfValues)
    {
        Results = ExAllocatePoolWithTag(PagedPool, NumberOfValues * sizeof(*Results), TAG_CM);
        if (!Results)
        {
            ObDereferenceObject(KeyObject);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    HeaderLength = FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data);
    Offset = 0;
    for (i = 0; i < NumberOfValues; i++)
    {
        /* The name: fetch the pointer once, then capture the string it names */
        _SEH2_TRY
        {
            UserName = ((volatile KEY_VALUE_ENTRY *)ValueList)[i].ValueName;
            Status = STATUS_SUCCESS;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        if (!NT_SUCCESS(Status))
            goto Quit;

        Status = ProbeAndCaptureUnicodeString(&ValueName, PreviousMode, UserName);
        if (!NT_SUCCESS(Status))
            goto Quit;

        if (ValueName.Length & (sizeof(WCHAR) - 1))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto ReleaseName;
        }

        /* Ignore any null characters at the end, as NtQueryValueKey does */
        while (ValueName.Length &&
               !(ValueName.Buffer[ValueName.Length / sizeof(WCHAR) - 1]))
        {
            ValueName.Length -= sizeof(WCHAR);
        }

        /* How big the value is, and its type; a value with data is "too big" for the header alone */
        Status = CmQueryValueKey(KeyObject->KeyControlBlock,
                                 ValueName,
                                 KeyValuePartialInformation,
                                 &Header,
                                 HeaderLength,
                                 &FullLength);
        if (Status != STATUS_SUCCESS && Status != STATUS_BUFFER_OVERFLOW)
            goto ReleaseName;
        Status = STATUS_SUCCESS;

        /* The value goes at the next 4-byte boundary after the previous one */
        Offset = ALIGN_UP_BY(Offset, sizeof(ULONG));
        End = (ULONG64)Offset + Header.DataLength;
        if (End > MAXLONG)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto ReleaseName;
        }
        Results[i].Type = Header.Type;
        Results[i].DataLength = Header.DataLength;
        Results[i].DataOffset = Offset;

        if (!Overflow && (End <= BufferLength))
        {
            if (Header.DataLength)
            {
                /* Read the data into the kernel, then copy it to the caller */
                Full = ExAllocatePoolWithTag(PagedPool, HeaderLength + Header.DataLength, TAG_CM);
                if (!Full)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    goto ReleaseName;
                }
                Status = CmQueryValueKey(KeyObject->KeyControlBlock,
                                         ValueName,
                                         KeyValuePartialInformation,
                                         Full,
                                         HeaderLength + Header.DataLength,
                                         &FullLength);
                if (NT_SUCCESS(Status))
                {
                    /* The value may have been replaced meanwhile by a shorter one, never a longer */
                    Results[i].Type = Full->Type;
                    Results[i].DataLength = Full->DataLength;
                    _SEH2_TRY
                    {
                        RtlCopyMemory((PUCHAR)Buffer + Offset, Full->Data, Full->DataLength);
                    }
                    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                    {
                        Status = _SEH2_GetExceptionCode();
                    }
                    _SEH2_END;
                }
                else if (Status == STATUS_BUFFER_OVERFLOW)
                {
                    /* Replaced by a longer one: report the buffer as too small */
                    Overflow = TRUE;
                    Status = STATUS_SUCCESS;
                }
                ExFreePoolWithTag(Full, TAG_CM);
                if (!NT_SUCCESS(Status))
                    goto ReleaseName;
                End = (ULONG64)Offset + Results[i].DataLength;
            }
        }
        else
        {
            Overflow = TRUE;
        }

        Offset = (ULONG)End;
        if (ValueName.Buffer) ReleaseCapturedUnicodeString(&ValueName, PreviousMode);
        continue;

ReleaseName:
        if (ValueName.Buffer) ReleaseCapturedUnicodeString(&ValueName, PreviousMode);
        goto Quit;
    }
    Required = Offset;

    /* Hand the results back, for a buffer that is too small as well (the sizes and offsets are the
     * ones the data would have) */
    _SEH2_TRY
    {
        for (i = 0; i < NumberOfValues; i++)
        {
            ((volatile KEY_VALUE_ENTRY *)ValueList)[i].DataLength = Results[i].DataLength;
            ((volatile KEY_VALUE_ENTRY *)ValueList)[i].DataOffset = Results[i].DataOffset;
            ((volatile KEY_VALUE_ENTRY *)ValueList)[i].Type = Results[i].Type;
        }
        if (ReturnLength)
            *(volatile ULONG *)ReturnLength = Required;
        if (!Overflow)
            *(volatile ULONG *)Length = Required;
        Status = Overflow ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

Quit:
    if (Results)
        ExFreePoolWithTag(Results, TAG_CM);
    ObDereferenceObject(KeyObject);
    return Status;
}

NTSTATUS
NTAPI
NtQueryOpenSubKeys(IN POBJECT_ATTRIBUTES TargetKey,
                   OUT PULONG HandleCount)
{
    KPROCESSOR_MODE PreviousMode;
    PCM_KEY_BODY KeyBody = NULL;
    NTSTATUS Status;
    ULONG SubKeys;

    DPRINT("NtQueryOpenSubKeys()\n");

    PAGED_CODE();

    /* Get the processor mode */
    PreviousMode = KeGetPreviousMode();

    /* Check for user-mode caller */
    if (PreviousMode != KernelMode)
    {
        /* Prepare to probe parameters */
        _SEH2_TRY
        {
            /* Probe target key */
            ProbeForRead(TargetKey,
                         sizeof(OBJECT_ATTRIBUTES),
                         sizeof(ULONG));

            /* Probe handle count */
            ProbeForWriteUlong(HandleCount);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Get the key object, without a handle in the caller's handle table */
    Status = CmpReferenceKeyByAttributes(TargetKey, KEY_READ, PreviousMode, &KeyBody);

    /* Fail, if the key object could not be referenced */
    if (!NT_SUCCESS(Status))
        return Status;

    /* Lock the registry exclusively */
    CmpLockRegistryExclusive();

    /* Fail, if we did not open a hive root key */
    if (KeyBody->KeyControlBlock->KeyCell !=
        KeyBody->KeyControlBlock->KeyHive->BaseBlock->RootCell)
    {
        DPRINT("Error: Key is not a hive root key!\n");
        CmpUnlockRegistry();
        ObDereferenceObject(KeyBody);
        return STATUS_INVALID_PARAMETER;
    }

    /* Call the internal API */
    SubKeys = CmpEnumerateOpenSubKeys(KeyBody->KeyControlBlock,
                                      FALSE, FALSE);

    /* Unlock the registry */
    CmpUnlockRegistry();

    /* Dereference the key object */
    ObDereferenceObject(KeyBody);

    /* Write back the result */
    _SEH2_TRY
    {
        *HandleCount = SubKeys;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    DPRINT("Done.\n");

    return Status;
}

NTSTATUS
NTAPI
NtQueryOpenSubKeysEx(IN POBJECT_ATTRIBUTES TargetKey,
                     IN ULONG BufferLength,
                     IN PVOID Buffer,
                     IN PULONG RequiredSize)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PCM_KEY_BODY KeyBody = NULL;
    PCM_OPEN_SUBKEYS_INFO Snapshot = NULL;
    NTSTATUS Status;
    ULONG SnapshotSize = 0, i;
    PUCHAR UserBuffer = Buffer;

    PAGED_CODE();

    /* Who holds which key open is of interest to the one who loads and restores hives */
    if (!SeSinglePrivilegeCheck(SeRestorePrivilege, PreviousMode))
        return STATUS_PRIVILEGE_NOT_HELD;

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(TargetKey, sizeof(OBJECT_ATTRIBUTES), sizeof(ULONG));
            if (RequiredSize)
                ProbeForWriteUlong(RequiredSize);
            ProbeForWrite(Buffer, BufferLength, 1);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Get the key object, without a handle in the caller's handle table */
    Status = CmpReferenceKeyByAttributes(TargetKey, KEY_READ, PreviousMode, &KeyBody);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Collect the open keys while no key is opened or closed, and let go of the lock before
     * anything of the caller's is touched */
    CmpLockRegistryExclusive();
    if (KeyBody->KeyControlBlock->KeyCell !=
        KeyBody->KeyControlBlock->KeyHive->BaseBlock->RootCell)
    {
        /* Only a hive root has the open sub keys of a hive */
        CmpUnlockRegistry();
        ObDereferenceObject(KeyBody);
        return STATUS_INVALID_PARAMETER;
    }
    Status = CmpSnapshotOpenSubKeys(KeyBody->KeyControlBlock, &Snapshot, &SnapshotSize);
    CmpUnlockRegistry();
    ObDereferenceObject(KeyBody);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The caller's buffer: the snapshot, with the name pointers made to point into the buffer
     * as it was passed in. A buffer that is too small gets the size that is needed. */
    _SEH2_TRY
    {
        if (RequiredSize)
            *(volatile ULONG *)RequiredSize = SnapshotSize;
        if (BufferLength < SnapshotSize)
        {
            Status = STATUS_BUFFER_TOO_SMALL;
        }
        else
        {
            for (i = 0; i < Snapshot->Count; i++)
            {
                Snapshot->KeyArray[i].KeyName.Buffer =
                    (PWSTR)(UserBuffer + (ULONG_PTR)Snapshot->KeyArray[i].KeyName.Buffer);
            }
            RtlCopyMemory(Buffer, Snapshot, SnapshotSize);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    ExFreePoolWithTag(Snapshot, TAG_CM);
    return Status;
}

/* The longest name a key may be renamed to (Windows: 256 characters) */
#define CMP_MAX_RENAME_NAME_LENGTH  (256 * sizeof(WCHAR))

NTSTATUS
NTAPI
NtRenameKey(IN HANDLE KeyHandle,
            IN PUNICODE_STRING ReplacementName)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PCM_KEY_BODY KeyObject;
    REG_RENAME_KEY_INFORMATION RenameKeyInfo;
    REG_POST_OPERATION_INFORMATION PostOperationInfo;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    UNICODE_STRING NewName = {0, 0, NULL};
    PWCHAR CapturedBuffer = NULL;
    ULONG i;
    PAGED_CODE();
    DPRINT("NtRenameKey(KH 0x%p)\n", KeyHandle);

    /* Capture the name: one non-empty key name of whole characters. As on
     * Windows, it is checked before the handle. */
    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            NewName = ProbeForReadUnicodeString(ReplacementName);
        else
            NewName = *ReplacementName;

        if (!NewName.Length ||
            (NewName.Length & (sizeof(WCHAR) - 1)) ||
            (NewName.Length > CMP_MAX_RENAME_NAME_LENGTH))
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        else if (PreviousMode != KernelMode)
        {
            ProbeForRead(NewName.Buffer, NewName.Length, sizeof(WCHAR));
            CapturedBuffer = ExAllocatePoolWithTag(PagedPool, NewName.Length, TAG_CM);
            if (!CapturedBuffer)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
            }
            else
            {
                RtlCopyMemory(CapturedBuffer, NewName.Buffer, NewName.Length);
                NewName.Buffer = CapturedBuffer;
                NewName.MaximumLength = NewName.Length;
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status)) goto Quit;

    /* No path separators: the key stays where it is */
    for (i = 0; i < NewName.Length / sizeof(WCHAR); i++)
    {
        if (NewName.Buffer[i] == OBJ_NAME_PATH_SEPARATOR)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Quit;
        }
    }

    /* Windows asks for all of KEY_WRITE on the key being renamed */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       KEY_WRITE,
                                       CmpKeyObjectType,
                                       PreviousMode,
                                       (PVOID*)&KeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status)) goto Quit;

    /* Do the callback */
    RenameKeyInfo.Object = (PVOID)KeyObject;
    RenameKeyInfo.NewName = &NewName;
    Status = CmiCallRegisteredCallbacks(RegNtPreRenameKey, &RenameKeyInfo);
    if (NT_SUCCESS(Status))
    {
        /* Don't touch read-only keys */
        if ((KeyObject->KeyControlBlock->ExtFlags & CM_KCB_READ_ONLY_KEY) ||
            (KeyObject->KeyControlBlock->ParentKcb &&
             (KeyObject->KeyControlBlock->ParentKcb->ExtFlags & CM_KCB_READ_ONLY_KEY)))
        {
            Status = STATUS_ACCESS_DENIED;
        }
        else
        {
            /* Call the internal API */
            Status = CmRenameKey(KeyObject->KeyControlBlock, &NewName);
        }

        /* Do the post callback */
        PostOperationInfo.Object = (PVOID)KeyObject;
        PostOperationInfo.Status = Status;
        CmiCallRegisteredCallbacks(RegNtPostRenameKey, &PostOperationInfo);
    }

    ObDereferenceObject(KeyObject);

Quit:
    if (CapturedBuffer) ExFreePoolWithTag(CapturedBuffer, TAG_CM);
    return Status;
}

NTSTATUS
NTAPI
NtReplaceKey(IN POBJECT_ATTRIBUTES ObjectAttributes,
             IN HANDLE Key,
             IN POBJECT_ATTRIBUTES ReplacedObjectAttributes)
{
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    OBJECT_ATTRIBUTES CapturedNew, CapturedOld;
    UNICODE_STRING NewName, OldName;
    PCM_KEY_BODY KeyBody = NULL;
    HANDLE NewFile = NULL;
    IO_STATUS_BLOCK IoStatusBlock;
    BOOLEAN CapturedNewOk = FALSE, CapturedOldOk = FALSE;

    PAGED_CODE();

    /* Validate privilege */
    if (!SeSinglePrivilegeCheck(SeRestorePrivilege, PreviousMode))
        return STATUS_PRIVILEGE_NOT_HELD;

    KeEnterCriticalRegion();

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(ObjectAttributes, sizeof(OBJECT_ATTRIBUTES), sizeof(ULONG));
            ProbeForRead(ReplacedObjectAttributes, sizeof(OBJECT_ATTRIBUTES), sizeof(ULONG));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            _SEH2_YIELD(goto Quit);
        }
        _SEH2_END;
    }

    Status = ProbeAndCaptureObjectAttributes(&CapturedNew, &NewName, PreviousMode, ObjectAttributes, FALSE);
    if (!NT_SUCCESS(Status))
        goto Quit;
    CapturedNewOk = TRUE;
    Status = ProbeAndCaptureObjectAttributes(&CapturedOld, &OldName, PreviousMode, ReplacedObjectAttributes, FALSE);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    CapturedOldOk = TRUE;

    /* Both files are named by absolute paths */
    if (CapturedNew.RootDirectory || CapturedOld.RootDirectory ||
        !CapturedOld.ObjectName || !CapturedOld.ObjectName->Length)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = ObReferenceObjectByHandle(Key, 0, CmpKeyObjectType, PreviousMode, (PVOID*)&KeyBody, NULL);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    /* The new file: read (to check it), renamed (DELETE), nobody may write it meanwhile */
    CapturedNew.Attributes |= OBJ_KERNEL_HANDLE;
    Status = ZwOpenFile(&NewFile,
                        FILE_READ_DATA | DELETE | SYNCHRONIZE,
                        &CapturedNew,
                        &IoStatusBlock,
                        FILE_SHARE_READ,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Status = CmReplaceKey(KeyBody->KeyControlBlock, NewFile, CapturedOld.ObjectName);

Cleanup:
    if (NewFile) ObCloseHandle(NewFile, KernelMode);
    if (KeyBody) ObDereferenceObject(KeyBody);
    if (CapturedOldOk) ReleaseCapturedObjectAttributes(&CapturedOld, PreviousMode);
    if (CapturedNewOk) ReleaseCapturedObjectAttributes(&CapturedNew, PreviousMode);

Quit:
    KeLeaveCriticalRegion();
    return Status;
}

NTSTATUS
NTAPI
NtRestoreKey(IN HANDLE KeyHandle,
             IN HANDLE FileHandle,
             IN ULONG RestoreFlags)
{
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    HANDLE KmFile = NULL, KmKey = NULL;
    PCM_KEY_BODY KeyBody = NULL;
    PCM_KEY_CONTROL_BLOCK Kcb;

    PAGED_CODE();

    /* Validate privilege */
    if (!SeSinglePrivilegeCheck(SeRestorePrivilege, PreviousMode))
        return STATUS_PRIVILEGE_NOT_HELD;

    /* REG_REFRESH_HIVE is not a restore flag */
    if (RestoreFlags & REG_REFRESH_HIVE)
        return STATUS_INVALID_PARAMETER;

    /* The file is read, it must allow that. A NULL handle is not a file. */
    if (!FileHandle)
        return STATUS_INVALID_HANDLE;
    Status = CmpConvertHandleToKernelHandle(FileHandle, IoFileObjectType, FILE_READ_DATA, PreviousMode, &KmFile);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The key: no access is asked of the handle (the privilege is what counts) */
    if (!KeyHandle)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }
    Status = ObReferenceObjectByHandle(KeyHandle, 0, CmpKeyObjectType, PreviousMode, (PVOID*)&KeyBody, NULL);
    if (!NT_SUCCESS(Status))
        goto Quit;
    Kcb = KeyBody->KeyControlBlock;

    if (RestoreFlags & REG_WHOLE_HIVE_VOLATILE)
    {
        /* Only \REGISTRY\MACHINE and \REGISTRY\USER can hold a volatile hive */
        static const UNICODE_STRING Machine = RTL_CONSTANT_STRING(L"\\REGISTRY\\MACHINE");
        static const UNICODE_STRING User = RTL_CONSTANT_STRING(L"\\REGISTRY\\USER");
        PUNICODE_STRING Path;
        BOOLEAN Ok = FALSE;

        CmpLockRegistry();
        Path = (!Kcb->Delete && (Kcb->KeyHive == &CmiVolatileHive->Hive)) ? CmpConstructName(Kcb) : NULL;
        CmpUnlockRegistry();
        if (Path)
        {
            Ok = RtlEqualUnicodeString(Path, &Machine, TRUE) || RtlEqualUnicodeString(Path, &User, TRUE);
            ExFreePoolWithTag(Path, TAG_CM);
        }
        if (!Ok)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Quit;
        }

        /* The link is made through a handle of the key that nothing is asked of */
        Status = CmpConvertHandleToKernelHandle(KeyHandle, CmpKeyObjectType, 0, PreviousMode, &KmKey);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    Status = CmRestoreKey(Kcb, KmKey, KmFile, RestoreFlags);

Quit:
    if (KeyBody) ObDereferenceObject(KeyBody);
    if (KmKey) ObCloseHandle(KmKey, KernelMode);
    if (KmFile) ObCloseHandle(KmFile, KernelMode);
    return Status;
}

NTSTATUS
NTAPI
NtSaveKey(IN HANDLE KeyHandle,
          IN HANDLE FileHandle)
{
    /* Call the extended API */
    return NtSaveKeyEx(KeyHandle, FileHandle, REG_STANDARD_FORMAT);
}

NTSTATUS
NTAPI
NtSaveKeyEx(IN HANDLE KeyHandle,
            IN HANDLE FileHandle,
            IN ULONG Flags)
{
    NTSTATUS Status;
    HANDLE KmFileHandle = NULL;
    PCM_KEY_BODY KeyObject;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();

    PAGED_CODE();

    DPRINT("NtSaveKeyEx(0x%p, 0x%p, %lu)\n", KeyHandle, FileHandle, Flags);

    /* Verify the flags */
    /* Windows Server 2022: 1 and 2 only; 0, 3, 4 (REG_NO_COMPRESSION alone), 5, 6, 7, 8 are invalid parameters */
    if ((Flags != REG_STANDARD_FORMAT)
        && (Flags != REG_LATEST_FORMAT))
    {
        /* Only one of these values can be specified */
        return STATUS_INVALID_PARAMETER;
    }

    /* Validate privilege */
    if (!SeSinglePrivilegeCheck(SeBackupPrivilege, PreviousMode))
    {
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    /* Make sure the target file handle is a kernel handle */
    Status = CmpConvertHandleToKernelHandle(FileHandle,
                                            IoFileObjectType,
                                            FILE_WRITE_DATA,
                                            PreviousMode,
                                            &KmFileHandle);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Verify that the handle is valid and is a registry key */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       KEY_READ,
                                       CmpKeyObjectType,
                                       PreviousMode,
                                       (PVOID*)&KeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Call the internal API */
    Status = CmSaveKey(KeyObject->KeyControlBlock, KmFileHandle, Flags);

    /* Dereference the registry key */
    ObDereferenceObject(KeyObject);

Quit:
    /* Close the local kernel handle */
    if (KmFileHandle)
        ObCloseHandle(KmFileHandle, KernelMode);

    return Status;
}

NTSTATUS
NTAPI
NtSaveMergedKeys(IN HANDLE HighPrecedenceKeyHandle,
                 IN HANDLE LowPrecedenceKeyHandle,
                 IN HANDLE FileHandle)
{
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode;
    HANDLE KmFileHandle = NULL;
    PCM_KEY_BODY HighPrecedenceKeyObject = NULL;
    PCM_KEY_BODY LowPrecedenceKeyObject = NULL;

    PAGED_CODE();

    DPRINT("NtSaveMergedKeys(0x%p, 0x%p, 0x%p)\n",
           HighPrecedenceKeyHandle, LowPrecedenceKeyHandle, FileHandle);

    PreviousMode = ExGetPreviousMode();

    /* Validate privilege */
    if (!SeSinglePrivilegeCheck(SeBackupPrivilege, PreviousMode))
    {
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    /* Make sure the target file handle is a kernel handle */
    Status = CmpConvertHandleToKernelHandle(FileHandle,
                                            IoFileObjectType,
                                            FILE_WRITE_DATA,
                                            PreviousMode,
                                            &KmFileHandle);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Verify that the handles are valid and are registry keys */
    Status = ObReferenceObjectByHandle(HighPrecedenceKeyHandle,
                                       KEY_READ,
                                       CmpKeyObjectType,
                                       PreviousMode,
                                       (PVOID*)&HighPrecedenceKeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = ObReferenceObjectByHandle(LowPrecedenceKeyHandle,
                                       KEY_READ,
                                       CmpKeyObjectType,
                                       PreviousMode,
                                       (PVOID*)&LowPrecedenceKeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Call the internal API */
    Status = CmSaveMergedKeys(HighPrecedenceKeyObject->KeyControlBlock,
                              LowPrecedenceKeyObject->KeyControlBlock,
                              KmFileHandle);

Quit:
    /* Dereference the opened key objects */
    if (LowPrecedenceKeyObject)
        ObDereferenceObject(LowPrecedenceKeyObject);
    if (HighPrecedenceKeyObject)
        ObDereferenceObject(HighPrecedenceKeyObject);

    /* Close the local kernel handle */
    if (KmFileHandle)
        ObCloseHandle(KmFileHandle, KernelMode);

    return Status;
}

NTSTATUS
NTAPI
NtSetInformationKey(IN HANDLE KeyHandle,
                    IN KEY_SET_INFORMATION_CLASS KeyInformationClass,
                    IN PVOID KeyInformation,
                    IN ULONG KeyInformationLength)
{
    KPROCESSOR_MODE PreviousMode;
    PCM_KEY_BODY KeyObject;
    ULONG ExpectedLength;
    union
    {
        LARGE_INTEGER WriteTime;
        ULONG Flags;
    } Captured;
    NTSTATUS Status;

    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();

    /* The class and the length decide what is read from the buffer */
    switch ((ULONG)KeyInformationClass)
    {
        case KeyWriteTimeInformation:
            ExpectedLength = sizeof(KEY_WRITE_TIME_INFORMATION);
            break;
        case KeyWow64FlagsInformation:
        case KeyControlFlagsInformation:
        case KeySetVirtualizationInformation:
        case KeySetDebugInformation:
        case KeySetHandleTagsInformation:
            ExpectedLength = sizeof(ULONG);
            break;
        default:
            return STATUS_INVALID_INFO_CLASS;
    }
    if (KeyInformationLength != ExpectedLength)
        return STATUS_INFO_LENGTH_MISMATCH;

    /* Verify that the handle is valid and is a registry key. The handle tags
     * belong to the handle: Windows takes them on a handle with no write
     * access (measured); every other class needs KEY_SET_VALUE (measured) */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       (KeyInformationClass == KeySetHandleTagsInformation) ?
                                           0 : KEY_SET_VALUE,
                                       CmpKeyObjectType,
                                       PreviousMode,
                                       (PVOID*)&KeyObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Capture the buffer: it is the caller's memory. Windows takes a
     * misaligned buffer (measured), so the probe has no alignment */
    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForRead(KeyInformation, ExpectedLength, 1);
        RtlCopyMemory(&Captured, KeyInformation, ExpectedLength);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (NT_SUCCESS(Status))
        Status = CmSetKeyInformation(KeyObject, KeyInformationClass, &Captured);

    ObDereferenceObject(KeyObject);
    return Status;
}

NTSTATUS
NTAPI
NtUnloadKey(IN POBJECT_ATTRIBUTES KeyObjectAttributes)
{
    return NtUnloadKey2(KeyObjectAttributes, 0);
}

/* A hive of the boot hive list (CmpMachineHiveList): the system's own, never unloaded */
static
BOOLEAN
CmpIsBootListHive(
    _In_ PHHIVE Hive)
{
    ULONG i;

    for (i = 0; CmpMachineHiveList[i].Name; i++)
    {
        if (Hive == (PHHIVE)CmpMachineHiveList[i].CmHive || Hive == (PHHIVE)CmpMachineHiveList[i].CmHive2)
            return TRUE;
    }
    return FALSE;
}

NTSTATUS
NTAPI
NtUnloadKey2(IN POBJECT_ATTRIBUTES TargetKey,
             IN ULONG Flags)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES CapturedTargetKey;
    UNICODE_STRING ObjectName;
    HANDLE KmTargetKeyRootDir = NULL;
    CM_PARSE_CONTEXT ParseContext = {0};
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PCM_KEY_BODY KeyBody = NULL;
    HANDLE Handle;

    PAGED_CODE();

    /* Validate privilege */
    if (!SeSinglePrivilegeCheck(SeRestorePrivilege, PreviousMode))
    {
        DPRINT1("Restore Privilege missing!\n");
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    /* The attributes are required */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(TargetKey, sizeof(OBJECT_ATTRIBUTES), sizeof(ULONG));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /*
     * Capture the attributes, the name and the security descriptor once: the
     * caller's buffers are never read again after this point, so another
     * thread of the caller cannot change or unmap them under the kernel.
     */
    Status = ProbeAndCaptureObjectAttributes(&CapturedTargetKey,
                                             &ObjectName,
                                             PreviousMode,
                                             TargetKey,
                                             TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Make sure the target key root directory handle is a kernel handle */
    Status = CmpConvertHandleToKernelHandle(CapturedTargetKey.RootDirectory,
                                            CmpKeyObjectType,
                                            KEY_WRITE,
                                            PreviousMode,
                                            &KmTargetKeyRootDir);
    if (!NT_SUCCESS(Status))
    {
        ReleaseCapturedObjectAttributes(&CapturedTargetKey, PreviousMode);
        return Status;
    }
    CapturedTargetKey.RootDirectory = KmTargetKeyRootDir;
    CapturedTargetKey.Attributes |= OBJ_KERNEL_HANDLE;

    /* Setup the parse context */
    ParseContext.CreateOperation = TRUE;
    ParseContext.CreateOptions = REG_OPTION_BACKUP_RESTORE;

    /* Do the create */
    /* Open a local handle to the key */
    Status = ObOpenObjectByName(&CapturedTargetKey,
                                CmpKeyObjectType,
                                KernelMode,
                                NULL,
                                KEY_WRITE,
                                &ParseContext,
                                &Handle);
    if (NT_SUCCESS(Status))
    {
        /* Reference the key object */
        Status = ObReferenceObjectByHandle(Handle,
                                           KEY_WRITE,
                                           CmpKeyObjectType,
                                           KernelMode,
                                           (PVOID*)&KeyBody,
                                           NULL);

        /* Close the handle */
        ObCloseHandle(Handle, KernelMode);
    }

    /* Close the local kernel handle */
    if (KmTargetKeyRootDir)
        ObCloseHandle(KmTargetKeyRootDir, KernelMode);

    /* The captured attributes are not needed any more */
    ReleaseCapturedObjectAttributes(&CapturedTargetKey, PreviousMode);

    /* Return if a failure was encountered */
    if (!NT_SUCCESS(Status))
        return Status;

    /*
     * Lock down the entire registry when we unload a hive.
     *
     * NOTE: We might block other threads of other processes that do
     * operations with unrelated keys of other hives when we lock
     * the registry for exclusive use by the calling thread that does
     * the unloading. If this turns out to cause a major overhead we
     * have to rethink the locking mechanism here (prior commit - f1d2a44).
     */
    CmpLockRegistryExclusive();
    ExAcquirePushLockExclusive(&CmpLoadHiveLock);

    /*
     * An application hive is unloaded when the last key body of it is gone, and only then: nothing else
     * unloads it, forced or not. The key body knows (the key control block of a hive that is gone must
     * not be read for it).
     */
    if (KeyBody->AppHive)
    {
        Status = STATUS_ACCESS_DENIED;
        goto Quit;
    }

    /* Check if it's being deleted already */
    if (KeyBody->KeyControlBlock->Delete)
    {
        /* Return appropriate status */
        Status = STATUS_KEY_DELETED;
        goto Quit;
    }

    /* Check if it's a read-only key */
    if (KeyBody->KeyControlBlock->ExtFlags & CM_KCB_READ_ONLY_KEY)
    {
        /* Return appropriate status */
        Status = STATUS_ACCESS_DENIED;
        goto Quit;
    }

    /*
     * The hives of the boot hive list (SYSTEM, SOFTWARE, SAM, SECURITY, the
     * default user's) belong to the system: Windows refuses to unload them,
     * even for a caller with the restore privilege (advapi32 winetest
     * registry: NtUnloadKey of \REGISTRY\User\.Default and
     * RegUnLoadKey(HKEY_USERS, ".Default") fail with access denied). Here the
     * default user's hive was unloaded, and HKEY_USERS\.DEFAULT stayed gone
     * until the next boot. A key below a hive root is no hive to unload: CmUnloadKey answers
     * STATUS_INVALID_PARAMETER for it, as before (ntdll_apitest NtUnloadKeyBuffer).
     */
    if (KeyBody->KeyControlBlock->KeyCell == KeyBody->KeyControlBlock->KeyHive->BaseBlock->RootCell &&
        CmpIsBootListHive(KeyBody->KeyControlBlock->KeyHive))
    {
        Status = STATUS_ACCESS_DENIED;
        goto Quit;
    }

    /* Call the internal API. Note that CmUnloadKey() unlocks the registry only on success. */
    Status = CmUnloadKey(KeyBody->KeyControlBlock, Flags);

Quit:
    /* If CmUnloadKey() failed we need to unlock registry ourselves */
    if (!NT_SUCCESS(Status))
    {
        /* Unlock the hive loading and registry locks */
        ExReleasePushLockExclusive(&CmpLoadHiveLock);
        CmpUnlockRegistry();
    }

    /* Dereference the key */
    ObDereferenceObject(KeyBody);

    /* Return status */
    return Status;
}

NTSTATUS
NTAPI
NtUnloadKeyEx(IN POBJECT_ATTRIBUTES TargetKey,
              IN HANDLE Event)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

/* EOF */
