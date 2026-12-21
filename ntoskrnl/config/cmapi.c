/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/config/cmapi.c
 * PURPOSE:         Configuration Manager - Internal Registry APIs
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 *                  Eric Kohl
 *                  Aleksandar Andrejevic <theflash AT sdf DOT lonestar DOT org>
 */

/* INCLUDES ******************************************************************/

#include "ntoskrnl.h"
#define NDEBUG
#include "debug.h"

/* FUNCTIONS *****************************************************************/

BOOLEAN
NTAPI
CmpIsHiveAlreadyLoaded(IN HANDLE KeyHandle,
                       IN POBJECT_ATTRIBUTES SourceFile,
                       OUT PCMHIVE *CmHive)
{
    NTSTATUS Status;
    PCM_KEY_BODY KeyBody;
    PCMHIVE Hive;
    BOOLEAN Loaded = FALSE;
    PAGED_CODE();

    /* Sanity check */
    CMP_ASSERT_EXCLUSIVE_REGISTRY_LOCK();

    /* Reference the handle */
    Status = ObReferenceObjectByHandle(KeyHandle,
                                       0,
                                       CmpKeyObjectType,
                                       KernelMode,
                                       (PVOID)&KeyBody,
                                       NULL);
    if (!NT_SUCCESS(Status)) return Loaded;

    /* Don't touch deleted KCBs */
    if (KeyBody->KeyControlBlock->Delete)
    {
        ObDereferenceObject(KeyBody);
        return Loaded;
    }

    Hive = CONTAINING_RECORD(KeyBody->KeyControlBlock->KeyHive, CMHIVE, Hive);

    /* Must be the root key */
    if (!(KeyBody->KeyControlBlock->Flags & KEY_HIVE_ENTRY) ||
        !(Hive->FileUserName.Buffer))
    {
        /* It isn't */
        ObDereferenceObject(KeyBody);
        return Loaded;
    }

    /* Now compare the name of the file */
    if (!RtlCompareUnicodeString(&Hive->FileUserName,
                                 SourceFile->ObjectName,
                                 TRUE))
    {
        /* Same file found */
        Loaded = TRUE;
        *CmHive = Hive;

        /* If the hive is frozen, not sure what to do */
        if (Hive->Frozen)
        {
            /* FIXME: TODO */
            UNIMPLEMENTED_DBGBREAK("ERROR: Hive is frozen\n");
        }
     }

     /* Dereference and return result */
     ObDereferenceObject(KeyBody);
     return Loaded;
 }

BOOLEAN
NTAPI
CmpDoFlushAll(IN BOOLEAN ForceFlush)
{
    PLIST_ENTRY NextEntry;
    PCMHIVE Hive;
    BOOLEAN Result = TRUE;

    /* Make sure that the registry isn't read-only now */
    if (CmpNoWrite) return TRUE;

    /* Otherwise, acquire the hive list lock and disable force flush */
    CmpForceForceFlush = FALSE;
    ExAcquirePushLockShared(&CmpHiveListHeadLock);

    /* Loop the hive list */
    NextEntry = CmpHiveListHead.Flink;
    while (NextEntry != &CmpHiveListHead)
    {
        /* Get the hive */
        Hive = CONTAINING_RECORD(NextEntry, CMHIVE, HiveList);
        if (!(Hive->Hive.HiveFlags & HIVE_NOLAZYFLUSH))
        {
            /* Acquire the flusher lock */
            CmpLockHiveFlusherExclusive(Hive);

            /* Check for illegal state */
            if (ForceFlush && Hive->UseCount)
            {
                /* Registry needs to be locked down */
                CMP_ASSERT_EXCLUSIVE_REGISTRY_LOCK();
                UNIMPLEMENTED_DBGBREAK("FIXME: Hive is damaged and needs fixup\n");
            }

            /* Only sync if we are forced to or if it won't cause a hive shrink */
            if (ForceFlush || !HvHiveWillShrink(&Hive->Hive))
            {
                /* Do the sync. If something failed - set the flag and continue looping */
                if (!HvSyncHive(&Hive->Hive))
                    Result = FALSE;
            }
            else
            {
                /* We won't flush if the hive might shrink */
                Result = FALSE;
                CmpForceForceFlush = TRUE;
            }

            /* Release the flusher lock */
            CmpUnlockHiveFlusher(Hive);
        }

        /* Try the next entry */
        NextEntry = NextEntry->Flink;
    }

    /* Release lock and return */
    ExReleasePushLock(&CmpHiveListHeadLock);
    return Result;
}

#if DBG
/*
 * The check of a live hive in Debug builds, with the hive's security lock: a
 * key created meanwhile links its 'sk' cell into the ring, and the check
 * resets the descriptor of a key whose cell it finds half linked.
 */
static
CM_CHECK_REGISTRY_STATUS
CmpCheckLiveHive(
    _In_ PCMHIVE Hive)
{
    CM_CHECK_REGISTRY_STATUS Status;
    BOOLEAN Acquired;

    Acquired = CmpAcquireHiveSecurityLock(&Hive->Hive);
    Status = CmCheckRegistry(Hive, CM_CHECK_REGISTRY_DONT_PURGE_VOLATILES | CM_CHECK_REGISTRY_VALIDATE_HIVE |
                                   CM_CHECK_REGISTRY_LIVE_HIVE);
    CmpReleaseHiveSecurityLock(&Hive->Hive, Acquired);
    return Status;
}
#endif

NTSTATUS
NTAPI
CmpSetValueKeyNew(IN PHHIVE Hive,
                  IN PCM_KEY_NODE Parent,
                  IN PUNICODE_STRING ValueName,
                  IN ULONG Index,
                  IN ULONG Type,
                  IN PVOID Data,
                  IN ULONG DataSize,
                  IN ULONG StorageType,
                  IN ULONG SmallData)
{
    PCELL_DATA CellData;
    HCELL_INDEX ValueCell;
    NTSTATUS Status;

    /* Check if we already have a value list */
    if (Parent->ValueList.Count)
    {
        /* Then make sure it's valid and dirty it */
        ASSERT(Parent->ValueList.List != HCELL_NIL);
        if (!HvMarkCellDirty(Hive, Parent->ValueList.List, FALSE))
        {
            /* Fail if we're out of space for log changes */
            return STATUS_NO_LOG_SPACE;
        }
    }

    /* Allocate a value cell */
    ValueCell = HvAllocateCell(Hive,
                               FIELD_OFFSET(CM_KEY_VALUE, Name) +
                               CmpNameSize(Hive, ValueName),
                               StorageType,
                               HCELL_NIL);
    if (ValueCell == HCELL_NIL) return STATUS_INSUFFICIENT_RESOURCES;

    /* Get the actual data for it */
    CellData = HvGetCell(Hive, ValueCell);
    ASSERT(CellData);

    /* Now we can release it, make sure it's also dirty */
    HvReleaseCell(Hive, ValueCell);
    ASSERT(HvIsCellDirty(Hive, ValueCell));

    /* Set it up and copy the name */
    CellData->u.KeyValue.Signature = CM_KEY_VALUE_SIGNATURE;
    _SEH2_TRY
    {
        /* This can crash since the name is coming from user-mode */
        CellData->u.KeyValue.NameLength = CmpCopyName(Hive,
                                                      CellData->u.KeyValue.Name,
                                                      ValueName);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Fail */
        DPRINT1("Invalid user data!\n");
        HvFreeCell(Hive, ValueCell);
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /* Check for compressed name */
    if (CellData->u.KeyValue.NameLength < ValueName->Length)
    {
        /* This is a compressed name */
        CellData->u.KeyValue.Flags = VALUE_COMP_NAME;
    }
    else
    {
        /* No flags to set */
        CellData->u.KeyValue.Flags = 0;
    }

    /* Check if this is a normal key */
    if (DataSize > CM_KEY_VALUE_SMALL)
    {
        /* Build a data cell for it */
        Status = CmpSetValueDataNew(Hive,
                                    Data,
                                    DataSize,
                                    StorageType,
                                    ValueCell,
                                    &CellData->u.KeyValue.Data);
        if (!NT_SUCCESS(Status))
        {
            /* We failed, free the cell */
            HvFreeCell(Hive, ValueCell);
            return Status;
        }

        /* Otherwise, set the data length, and make sure the data is dirty */
        CellData->u.KeyValue.DataLength = DataSize;
        ASSERT(HvIsCellDirty(Hive, CellData->u.KeyValue.Data));
    }
    else
    {
        /* This is a small key, set the data directly inside */
        CellData->u.KeyValue.DataLength = DataSize + CM_KEY_VALUE_SPECIAL_SIZE;
        CellData->u.KeyValue.Data = SmallData;
    }

    /* Set the type now */
    CellData->u.KeyValue.Type = Type;

    /* Add this value cell to the child list */
    Status = CmpAddValueToList(Hive,
                               ValueCell,
                               Index,
                               StorageType,
                               &Parent->ValueList);

    /* If we failed, free the entire cell, including the data */
    if (!NT_SUCCESS(Status))
    {
        /* Overwrite the status with a known one */
        CmpFreeValue(Hive, ValueCell);
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Return Status */
    return Status;
}

NTSTATUS
NTAPI
CmpSetValueKeyExisting(IN PHHIVE Hive,
                       IN HCELL_INDEX OldChild,
                       IN PCM_KEY_VALUE Value,
                       IN ULONG Type,
                       IN PVOID Data,
                       IN ULONG DataSize,
                       IN ULONG StorageType,
                       IN ULONG TempData)
{
    /* Registry writes must be blocked */
    CMP_ASSERT_FLUSH_LOCK(Hive);

    /* Mark the old child cell dirty */
    if (!HvMarkCellDirty(Hive, OldChild, FALSE)) return STATUS_NO_LOG_SPACE;

    /* The data itself (cmlib: small, one cell, or big data in a 1.4+ hive) */
    return CmpReplaceValueData(Hive,
                               Value,
                               Type,
                               Data,
                               DataSize,
                               (HSTORAGE_TYPE)StorageType,
                               TempData);
}

NTSTATUS
NTAPI
CmpQueryKeyData(IN PHHIVE Hive,
                IN PCM_KEY_NODE Node,
                IN KEY_INFORMATION_CLASS KeyInformationClass,
                IN OUT PVOID KeyInformation,
                IN ULONG Length,
                IN OUT PULONG ResultLength)
{
    NTSTATUS Status;
    ULONG Size, SizeLeft, MinimumSize, Offset;
    PKEY_INFORMATION Info = (PKEY_INFORMATION)KeyInformation;
    USHORT NameLength;
    PVOID ClassData;

    /* Check if the value is compressed */
    if (Node->Flags & KEY_COMP_NAME)
    {
        /* Get the compressed name size */
        NameLength = CmpCompressedNameSize(Node->Name, Node->NameLength);
    }
    else
    {
        /* Get the real size */
        NameLength = Node->NameLength;
    }

    /* Check what kind of information is being requested */
    switch (KeyInformationClass)
    {
        /* Basic information */
        case KeyBasicInformation:

            /* This is the size we need */
            Size = FIELD_OFFSET(KEY_BASIC_INFORMATION, Name) + NameLength;

            /* And this is the minimum we can work with */
            MinimumSize = FIELD_OFFSET(KEY_BASIC_INFORMATION, Name);

            /* Let the caller know and assume success */
            *ResultLength = Size;
            Status = STATUS_SUCCESS;

            /* Check if the bufer we got is too small */
            if (Length < MinimumSize)
            {
                /* Let the caller know and fail */
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            /* Copy the basic information */
            Info->KeyBasicInformation.LastWriteTime = Node->LastWriteTime;
            Info->KeyBasicInformation.TitleIndex = 0;
            Info->KeyBasicInformation.NameLength = NameLength;

            /* Only the name is left */
            SizeLeft = Length - MinimumSize;
            Size = NameLength;

            /* Check if we don't have enough space for the name */
            if (SizeLeft < Size)
            {
                /* Truncate the name we'll return, and tell the caller */
                Size = SizeLeft;
                Status = STATUS_BUFFER_OVERFLOW;
            }

            /* Check if this is a compressed key */
            if (Node->Flags & KEY_COMP_NAME)
            {
                /* Copy the compressed name */
                CmpCopyCompressedName(Info->KeyBasicInformation.Name,
                                      SizeLeft,
                                      Node->Name,
                                      Node->NameLength);
            }
            else
            {
                /* Otherwise, copy the raw name */
                RtlCopyMemory(Info->KeyBasicInformation.Name,
                              Node->Name,
                              Size);
            }
            break;

        /* Node information */
        case KeyNodeInformation:

            /* Calculate the size we need */
            Size = FIELD_OFFSET(KEY_NODE_INFORMATION, Name) +
                   NameLength +
                   Node->ClassLength;

            /* And the minimum size we can support */
            MinimumSize = FIELD_OFFSET(KEY_NODE_INFORMATION, Name);

            /* Return the size to the caller and assume succes */
            *ResultLength = Size;
            Status = STATUS_SUCCESS;

            /* Check if the caller's buffer is too small */
            if (Length < MinimumSize)
            {
                /* Let them know, and fail */
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            /* Copy the basic information */
            Info->KeyNodeInformation.LastWriteTime = Node->LastWriteTime;
            Info->KeyNodeInformation.TitleIndex = 0;
            Info->KeyNodeInformation.ClassLength = Node->ClassLength;
            Info->KeyNodeInformation.NameLength = NameLength;

            /* Now the name is left */
            SizeLeft = Length - MinimumSize;
            Size = NameLength;

            /* Check if the name can fit entirely */
            if (SizeLeft < Size)
            {
                /* It can't, we'll have to truncate. Tell the caller */
                Size = SizeLeft;
                Status = STATUS_BUFFER_OVERFLOW;
            }

            /* Check if the key node name is compressed */
            if (Node->Flags & KEY_COMP_NAME)
            {
                /* Copy the compressed name */
                CmpCopyCompressedName(Info->KeyNodeInformation.Name,
                                      SizeLeft,
                                      Node->Name,
                                      Node->NameLength);
            }
            else
            {
                /* It isn't, so copy the raw name */
                RtlCopyMemory(Info->KeyNodeInformation.Name,
                              Node->Name,
                              Size);
            }

            /* Check if the node has a class */
            if (Node->ClassLength > 0)
            {
                /* Set the class offset */
                Offset = FIELD_OFFSET(KEY_NODE_INFORMATION, Name) + NameLength;
                Offset = ALIGN_UP_BY(Offset, sizeof(ULONG));
                Info->KeyNodeInformation.ClassOffset = Offset;

                /* Get the class data */
                ClassData = HvGetCell(Hive, Node->Class);
                if (ClassData == NULL)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    break;
                }

                /* Check if we can copy anything */
                if (Length > Offset)
                {
                    /* Copy the class data */
                    RtlCopyMemory((PUCHAR)Info + Offset,
                                  ClassData,
                                  min(Node->ClassLength, Length - Offset));
                }

                /* Check if the buffer was large enough */
                if (Length < Offset + Node->ClassLength)
                {
                    Status = STATUS_BUFFER_OVERFLOW;
                }

                /* Release the class cell */
                HvReleaseCell(Hive, Node->Class);
            }
            else
            {
                /* It doesn't, so set offset to -1, not 0! */
                Info->KeyNodeInformation.ClassOffset = 0xFFFFFFFF;
            }
            break;

        /* Full information requsted */
        case KeyFullInformation:

            /* This is the size we need */
            Size = FIELD_OFFSET(KEY_FULL_INFORMATION, Class) +
                   Node->ClassLength;

            /* This is what we can work with */
            MinimumSize = FIELD_OFFSET(KEY_FULL_INFORMATION, Class);

            /* Return it to caller and assume success */
            *ResultLength = Size;
            Status = STATUS_SUCCESS;

            /* Check if the caller's buffer is to small */
            if (Length < MinimumSize)
            {
                /* Let them know and fail */
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            /* Now copy all the basic information */
            Info->KeyFullInformation.LastWriteTime = Node->LastWriteTime;
            Info->KeyFullInformation.TitleIndex = 0;
            Info->KeyFullInformation.ClassLength = Node->ClassLength;
            Info->KeyFullInformation.SubKeys = Node->SubKeyCounts[Stable] +
                                               Node->SubKeyCounts[Volatile];
            Info->KeyFullInformation.Values = Node->ValueList.Count;
            Info->KeyFullInformation.MaxNameLen = Node->MaxNameLen;
            Info->KeyFullInformation.MaxClassLen = Node->MaxClassLen;
            Info->KeyFullInformation.MaxValueNameLen = Node->MaxValueNameLen;
            Info->KeyFullInformation.MaxValueDataLen = Node->MaxValueDataLen;

            /* Check if we have a class */
            if (Node->ClassLength > 0)
            {
                /* Set the class offset */
                Offset = FIELD_OFFSET(KEY_FULL_INFORMATION, Class);
                Info->KeyFullInformation.ClassOffset = Offset;

                /* Get the class data */
                ClassData = HvGetCell(Hive, Node->Class);
                if (ClassData == NULL)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    break;
                }

                /* Copy the class data */
                ASSERT(Length >= Offset);
                RtlCopyMemory(Info->KeyFullInformation.Class,
                              ClassData,
                              min(Node->ClassLength, Length - Offset));

                /* Check if the buffer was large enough */
                if (Length < Offset + Node->ClassLength)
                {
                    Status = STATUS_BUFFER_OVERFLOW;
                }

                /* Release the class cell */
                HvReleaseCell(Hive, Node->Class);
            }
            else
            {
                /* We don't have a class, so set offset to -1, not 0! */
                Info->KeyFullInformation.ClassOffset = 0xFFFFFFFF;
            }
            break;

        /* Any other class that got sent here is invalid! */
        default:

            /* Set failure code */
            Status = STATUS_INVALID_PARAMETER;
            break;
    }

    /* Return status */
    return Status;
}

NTSTATUS
NTAPI
CmSetValueKey(IN PCM_KEY_CONTROL_BLOCK Kcb,
              IN PUNICODE_STRING ValueName,
              IN ULONG Type,
              IN PVOID Data,
              IN ULONG DataLength)
{
    PHHIVE Hive = NULL;
    PCM_KEY_NODE Parent;
    PCM_KEY_VALUE Value = NULL;
    HCELL_INDEX CurrentChild, Cell;
    NTSTATUS Status;
    BOOLEAN Found, Result;
    ULONG Count, ChildIndex, SmallData, Storage;
    VALUE_SEARCH_RETURN_TYPE SearchResult;
    BOOLEAN FirstTry = TRUE, FlusherLocked = FALSE;
    HCELL_INDEX ParentCell = HCELL_NIL, ChildCell = HCELL_NIL;

    /* Acquire hive and KCB lock */
    CmpLockRegistry();
    CmpAcquireKcbLockShared(Kcb);

    /* Sanity check */
    ASSERT(sizeof(ULONG) == CM_KEY_VALUE_SMALL);

    /* Don't touch deleted KCBs */
DoAgain:
    if (Kcb->Delete)
    {
        /* Fail */
        Status = STATUS_KEY_DELETED;
        goto Quickie;
    }

    /* Don't let anyone mess with symlinks */
    if ((Kcb->Flags & KEY_SYM_LINK) &&
        ((Type != REG_LINK) ||
         !(ValueName) ||
         !(RtlEqualUnicodeString(&CmSymbolicLinkValueName, ValueName, TRUE))))
    {
        /* Invalid modification of a symlink key */
        Status = STATUS_ACCESS_DENIED;
        goto Quickie;
    }

    /* Check if this is the first attempt */
    if (FirstTry)
    {
        /* Search for the value in the cache */
        SearchResult = CmpCompareNewValueDataAgainstKCBCache(Kcb,
                                                             ValueName,
                                                             Type,
                                                             Data,
                                                             DataLength);
        if (SearchResult == SearchNeedExclusiveLock)
        {
            /* Try again with the exclusive lock */
            CmpConvertKcbSharedToExclusive(Kcb);
            goto DoAgain;
        }
        else if (SearchResult == SearchSuccess)
        {
            /* We don't actually need to do anything! */
            Status = STATUS_SUCCESS;
            goto Quickie;
        }

        /* We need the exclusive KCB lock now */
        if (!CmpIsKcbLockedExclusive(Kcb) &&
            !CmpTryToConvertKcbSharedToExclusive(Kcb))
        {
            /* Acquire exclusive lock */
            CmpConvertKcbSharedToExclusive(Kcb);
        }

        /* Cache lookup failed, so don't try it next time */
        FirstTry = FALSE;

        /* Now grab the flush lock since the key will be modified */
        ASSERT(FlusherLocked == FALSE);
        CmpLockHiveFlusherShared((PCMHIVE)Kcb->KeyHive);
        FlusherLocked = TRUE;
        goto DoAgain;
    }
    else
    {
        /* Get pointer to key cell */
        Hive = Kcb->KeyHive;
        Cell = Kcb->KeyCell;

        /* Get the parent */
        Parent = (PCM_KEY_NODE)HvGetCell(Hive, Cell);
        ASSERT(Parent);
        ParentCell = Cell;

        /* Prepare to scan the key node */
        Count = Parent->ValueList.Count;
        Found = FALSE;
        if (Count > 0)
        {
            /* Try to find the existing name, through the KCB's table of the names when it has one */
            if (Kcb->ValueIndex &&
                (Kcb->ValueCache.Count == Count) &&
                (Kcb->ValueCache.ValueList == Parent->ValueList.List) &&
                CmpFindNameInKcbValueList(Kcb, ValueName, &ChildIndex, &CurrentChild))
            {
                Result = TRUE;
            }
            else
            {
                Result = CmpFindNameInList(Hive,
                                           &Parent->ValueList,
                                           ValueName,
                                           &ChildIndex,
                                           &CurrentChild);
            }
            if (!Result)
            {
                /* Fail */
                Status = STATUS_INSUFFICIENT_RESOURCES;
                goto Quickie;
            }

            /* Check if we found something */
            if (CurrentChild != HCELL_NIL)
            {
                /* Release existing child */
                if (ChildCell != HCELL_NIL)
                {
                    HvReleaseCell(Hive, ChildCell);
                    ChildCell = HCELL_NIL;
                }

                /* Get its value */
                Value = (PCM_KEY_VALUE)HvGetCell(Hive, CurrentChild);
                if (!Value)
                {
                    /* Fail */
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    goto Quickie;
                }

                /* Remember that we found it */
                ChildCell = CurrentChild;
                Found = TRUE;
            }
        }
        else
        {
            /* No child list, we'll need to add it */
            ChildIndex = 0;
        }
    }

    /* Should only get here on the second pass */
    ASSERT(FirstTry == FALSE);

    /* The KCB must be locked exclusive at this point */
    CMP_ASSERT_KCB_LOCK(Kcb);

    /* Mark the cell dirty */
    if (!HvMarkCellDirty(Hive, Cell, FALSE))
    {
        /* Not enough log space, fail */
        Status = STATUS_NO_LOG_SPACE;
        goto Quickie;
    }

    /* Get the storage type */
    Storage = HvGetCellType(Cell);

    /* Check if this is small data */
    SmallData = 0;
    if ((DataLength <= CM_KEY_VALUE_SMALL) && (DataLength > 0))
    {
        /* Need SEH because user data may be invalid */
        _SEH2_TRY
        {
            /* Copy it */
            RtlCopyMemory(&SmallData, Data, DataLength);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return failure code */
            Status = _SEH2_GetExceptionCode();
            _SEH2_YIELD(goto Quickie);
        }
        _SEH2_END;
    }

    /* Check if we didn't find a matching key */
    if (!Found)
    {
        /* Call the internal routine */
        Status = CmpSetValueKeyNew(Hive,
                                   Parent,
                                   ValueName,
                                   ChildIndex,
                                   Type,
                                   Data,
                                   DataLength,
                                   Storage,
                                   SmallData);
    }
    else
    {
        /* Call the internal routine */
        Status = CmpSetValueKeyExisting(Hive,
                                        CurrentChild,
                                        Value,
                                        Type,
                                        Data,
                                        DataLength,
                                        Storage,
                                        SmallData);
    }

    /* Check for success */
    if (NT_SUCCESS(Status))
    {
        /* Check if the maximum value name length changed */
        ASSERT(Parent->MaxValueNameLen == Kcb->KcbMaxValueNameLen);
        if (Parent->MaxValueNameLen < ValueName->Length)
        {
            /* Set the new values */
            Parent->MaxValueNameLen = ValueName->Length;
            Kcb->KcbMaxValueNameLen = ValueName->Length;
        }

        /* Check if the maximum data length changed */
        ASSERT(Parent->MaxValueDataLen == Kcb->KcbMaxValueDataLen);
        if (Parent->MaxValueDataLen < DataLength)
        {
            /* Update it */
            Parent->MaxValueDataLen = DataLength;
            Kcb->KcbMaxValueDataLen = Parent->MaxValueDataLen;
        }

        /* Save the write time */
        KeQuerySystemTime(&Parent->LastWriteTime);
        Kcb->KcbLastWriteTime = Parent->LastWriteTime;

        /* Check if the cell is cached */
        if (Found && CMP_IS_CELL_CACHED(Kcb->ValueCache.ValueList))
        {
            /* Shouldn't happen */
            ASSERT(FALSE);
        }
        else
        {
            /* Cleanup the value cache */
            CmpCleanUpKcbValueCache(Kcb);

            /* Sanity checks */
            ASSERT(!CMP_IS_CELL_CACHED(Kcb->ValueCache.ValueList));
            ASSERT(!(Kcb->ExtFlags & CM_KCB_SYM_LINK_FOUND));

            /* Set the value cache */
            Kcb->ValueCache.Count = Parent->ValueList.Count;
            Kcb->ValueCache.ValueList = Parent->ValueList.List;

            /* A new value went to the end of the list; the table of the names (if any) takes it in */
            if (!Found) CmpAppendKcbValueIndex(Kcb, ValueName, ChildIndex);
        }

        /* Notify registered callbacks */
        CmpReportNotify(Kcb,
                        Hive,
                        Kcb->KeyCell,
                        REG_NOTIFY_CHANGE_LAST_SET);
    }

    /* Release the cells */
Quickie:
    if ((ParentCell != HCELL_NIL) && Hive) HvReleaseCell(Hive, ParentCell);
    if ((ChildCell != HCELL_NIL) && Hive) HvReleaseCell(Hive, ChildCell);

    /* Release the locks */
    if (FlusherLocked) CmpUnlockHiveFlusher((PCMHIVE)Hive);
    CmpReleaseKcbLock(Kcb);
    CmpUnlockRegistry();
    return Status;
}

NTSTATUS
NTAPI
CmDeleteValueKey(IN PCM_KEY_CONTROL_BLOCK Kcb,
                 IN UNICODE_STRING ValueName)
{
    NTSTATUS Status = STATUS_OBJECT_NAME_NOT_FOUND;
    PHHIVE Hive;
    PCM_KEY_NODE Parent;
    HCELL_INDEX ChildCell, Cell;
    PCHILD_LIST ChildList;
    PCM_KEY_VALUE Value = NULL;
    ULONG ChildIndex;
    BOOLEAN Result;

    /* Acquire hive lock */
    CmpLockRegistry();

    /* Lock KCB exclusively */
    CmpAcquireKcbLockExclusive(Kcb);

    /* Don't touch deleted keys */
    if (Kcb->Delete)
    {
        /* Undo everything */
        CmpReleaseKcbLock(Kcb);
        CmpUnlockRegistry();
        return STATUS_KEY_DELETED;
    }

    /* Get the hive and the cell index */
    Hive = Kcb->KeyHive;
    Cell = Kcb->KeyCell;

    /* Lock flushes */
    CmpLockHiveFlusherShared((PCMHIVE)Hive);

    /* Get the parent key node */
    Parent = (PCM_KEY_NODE)HvGetCell(Hive, Cell);
    ASSERT(Parent);

    /* Get the value list and check if it has any entries */
    ChildList = &Parent->ValueList;
    if (ChildList->Count)
    {
        /* Try to find this value */
        Result = CmpFindNameInList(Hive,
                                   ChildList,
                                   &ValueName,
                                   &ChildIndex,
                                   &ChildCell);
        if (!Result)
        {
            /* Fail */
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quickie;
        }

        /* Value not found, return error */
        if (ChildCell == HCELL_NIL) goto Quickie;

        /* We found the value, mark all relevant cells dirty */
        if (!(HvMarkCellDirty(Hive, Cell, FALSE) &&
              HvMarkCellDirty(Hive, Parent->ValueList.List, FALSE) &&
              HvMarkCellDirty(Hive, ChildCell, FALSE)))
        {
            /* Not enough log space, fail */
            Status = STATUS_NO_LOG_SPACE;
            goto Quickie;
        }

        /* Get the key value */
        Value = (PCM_KEY_VALUE)HvGetCell(Hive, ChildCell);
        ASSERT(Value);

        /* Mark it and all related data as dirty */
        if (!CmpMarkValueDataDirty(Hive, Value))
        {
            /* Not enough log space, fail */
            Status = STATUS_NO_LOG_SPACE;
            goto Quickie;
        }

        /* Sanity checks */
        ASSERT(HvIsCellDirty(Hive, Parent->ValueList.List));
        ASSERT(HvIsCellDirty(Hive, ChildCell));

        /* The places in the list change: drop the table of the names */
        CmpFreeKcbValueIndex(Kcb);

        /* Remove the value from the child list */
        Status = CmpRemoveValueFromList(Hive, ChildIndex, ChildList);
        if (!NT_SUCCESS(Status))
        {
            /* Set known error */
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quickie;
        }

        /* Remove the value and its data itself */
        if (!CmpFreeValue(Hive, ChildCell))
        {
            /* Failed to free the value, fail */
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quickie;
        }

        /* Set the last write time */
        KeQuerySystemTime(&Parent->LastWriteTime);
        Kcb->KcbLastWriteTime = Parent->LastWriteTime;

        /* Sanity check */
        ASSERT(Parent->MaxValueNameLen == Kcb->KcbMaxValueNameLen);
        ASSERT(Parent->MaxValueDataLen == Kcb->KcbMaxValueDataLen);
        ASSERT(HvIsCellDirty(Hive, Cell));

        /* Check if the value list is empty now */
        if (!Parent->ValueList.Count)
        {
            /* Then clear key node data */
            Parent->MaxValueNameLen = 0;
            Parent->MaxValueDataLen = 0;
            Kcb->KcbMaxValueNameLen = 0;
            Kcb->KcbMaxValueDataLen = 0;
        }

        /* Cleanup the value cache */
        CmpCleanUpKcbValueCache(Kcb);

        /* Sanity checks */
        ASSERT(!CMP_IS_CELL_CACHED(Kcb->ValueCache.ValueList));
        ASSERT(!(Kcb->ExtFlags & CM_KCB_SYM_LINK_FOUND));

        /* Set the value cache */
        Kcb->ValueCache.Count = ChildList->Count;
        Kcb->ValueCache.ValueList = ChildList->List;

        /* Notify registered callbacks */
        CmpReportNotify(Kcb, Hive, Cell, REG_NOTIFY_CHANGE_LAST_SET);

        /* Change default Status to success */
        Status = STATUS_SUCCESS;
    }

Quickie:
    /* Release the parent cell, if any */
    if (Parent) HvReleaseCell(Hive, Cell);

    /* Check if we had a value */
    if (Value)
    {
        /* Release the child cell */
        ASSERT(ChildCell != HCELL_NIL);
        HvReleaseCell(Hive, ChildCell);
    }

    /* Release locks */
    CmpUnlockHiveFlusher((PCMHIVE)Hive);
    CmpReleaseKcbLock(Kcb);
    CmpUnlockRegistry();
    return Status;
}

NTSTATUS
NTAPI
CmQueryValueKey(IN PCM_KEY_CONTROL_BLOCK Kcb,
                IN UNICODE_STRING ValueName,
                IN KEY_VALUE_INFORMATION_CLASS KeyValueInformationClass,
                IN PVOID KeyValueInformation,
                IN ULONG Length,
                IN PULONG ResultLength)
{
    NTSTATUS Status;
    PCM_KEY_VALUE ValueData;
    ULONG Index;
    BOOLEAN ValueCached = FALSE;
    PCM_CACHED_VALUE *CachedValue;
    HCELL_INDEX CellToRelease;
    VALUE_SEARCH_RETURN_TYPE Result;
    PHHIVE Hive;
    PAGED_CODE();

    /* Acquire hive lock */
    CmpLockRegistry();

    /* Lock the KCB shared */
    CmpAcquireKcbLockShared(Kcb);

    /* Don't touch deleted keys */
DoAgain:
    if (Kcb->Delete)
    {
        /* Undo everything */
        CmpReleaseKcbLock(Kcb);
        CmpUnlockRegistry();
        return STATUS_KEY_DELETED;
    }

    /* We don't deal with this yet */
    if (Kcb->ExtFlags & CM_KCB_SYM_LINK_FOUND)
    {
        /* Shouldn't happen */
        ASSERT(FALSE);
    }

    /* Get the hive */
    Hive = Kcb->KeyHive;

    /* Find the key value */
    Result = CmpFindValueByNameFromCache(Kcb,
                                         &ValueName,
                                         &CachedValue,
                                         &Index,
                                         &ValueData,
                                         &ValueCached,
                                         &CellToRelease);
    if (Result == SearchNeedExclusiveLock)
    {
        /* Check if we need an exclusive lock */
        ASSERT(CellToRelease == HCELL_NIL);
        ASSERT(ValueData == NULL);

        /* Try with exclusive KCB lock */
        CmpConvertKcbSharedToExclusive(Kcb);
        goto DoAgain;
    }

    if (Result == SearchSuccess)
    {
        /* Sanity check */
        ASSERT(ValueData != NULL);

        /* User data, protect against exceptions */
        _SEH2_TRY
        {
            /* Query the information requested */
            Result = CmpQueryKeyValueData(Kcb,
                                          CachedValue,
                                          ValueData,
                                          ValueCached,
                                          KeyValueInformationClass,
                                          KeyValueInformation,
                                          Length,
                                          ResultLength,
                                          &Status);
            if (Result == SearchNeedExclusiveLock)
            {
                /* Release the value cell */
                if (CellToRelease != HCELL_NIL)
                {
                    HvReleaseCell(Hive, CellToRelease);
                    CellToRelease = HCELL_NIL;
                }

                /* Try with exclusive KCB lock */
                CmpConvertKcbSharedToExclusive(Kcb);
                _SEH2_YIELD(goto DoAgain);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    else
    {
        /* Failed to find the value */
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
    }

    /* If we have a cell to release, do so */
    if (CellToRelease != HCELL_NIL) HvReleaseCell(Hive, CellToRelease);

    /* Release locks */
    CmpReleaseKcbLock(Kcb);
    CmpUnlockRegistry();
    return Status;
}

NTSTATUS
NTAPI
CmEnumerateValueKey(IN PCM_KEY_CONTROL_BLOCK Kcb,
                    IN ULONG Index,
                    IN KEY_VALUE_INFORMATION_CLASS KeyValueInformationClass,
                    IN PVOID KeyValueInformation,
                    IN ULONG Length,
                    IN PULONG ResultLength)
{
    NTSTATUS Status;
    PHHIVE Hive;
    PCM_KEY_NODE Parent;
    HCELL_INDEX CellToRelease = HCELL_NIL, CellToRelease2 = HCELL_NIL;
    VALUE_SEARCH_RETURN_TYPE Result;
    BOOLEAN IndexIsCached, ValueIsCached = FALSE;
    PCELL_DATA CellData;
    PCM_CACHED_VALUE *CachedValue;
    PCM_KEY_VALUE ValueData = NULL;
    PAGED_CODE();

    /* Acquire hive lock */
    CmpLockRegistry();

    /* Lock the KCB shared */
    CmpAcquireKcbLockShared(Kcb);

    /* Don't touch deleted keys */
DoAgain:
    if (Kcb->Delete)
    {
        /* Undo everything */
        CmpReleaseKcbLock(Kcb);
        CmpUnlockRegistry();
        return STATUS_KEY_DELETED;
    }

    /* Get the hive and parent */
    Hive = Kcb->KeyHive;
    Parent = (PCM_KEY_NODE)HvGetCell(Hive, Kcb->KeyCell);
    ASSERT(Parent);

    /* FIXME: Lack of cache? */
    if (Kcb->ValueCache.Count != Parent->ValueList.Count)
    {
        DPRINT1("HACK: Overriding value cache count\n");
        Kcb->ValueCache.Count = Parent->ValueList.Count;
    }

    /* Make sure the index is valid */
    if (Index >= Kcb->ValueCache.Count)
    {
        /* Release the cell and fail */
        HvReleaseCell(Hive, Kcb->KeyCell);
        Status = STATUS_NO_MORE_ENTRIES;
        goto Quickie;
    }

    /* We don't deal with this yet */
    if (Kcb->ExtFlags & CM_KCB_SYM_LINK_FOUND)
    {
        /* Shouldn't happen */
        ASSERT(FALSE);
    }

    /* Find the value list */
    Result = CmpGetValueListFromCache(Kcb,
                                      &CellData,
                                      &IndexIsCached,
                                      &CellToRelease);
    if (Result == SearchNeedExclusiveLock)
    {
        /* Check if we need an exclusive lock */
        ASSERT(CellToRelease == HCELL_NIL);
        HvReleaseCell(Hive, Kcb->KeyCell);

        /* Try with exclusive KCB lock */
        CmpConvertKcbSharedToExclusive(Kcb);
        goto DoAgain;
    }
    else if (Result != SearchSuccess)
    {
        /* Sanity check */
        ASSERT(CellData == NULL);

        /* Release the cell and fail */
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quickie;
    }

    /* Now get the key value */
    Result = CmpGetValueKeyFromCache(Kcb,
                                     CellData,
                                     Index,
                                     &CachedValue,
                                     &ValueData,
                                     IndexIsCached,
                                     &ValueIsCached,
                                     &CellToRelease2);
    if (Result == SearchNeedExclusiveLock)
    {
        /* Cleanup state */
        ASSERT(CellToRelease2 == HCELL_NIL);
        if (CellToRelease)
        {
            HvReleaseCell(Hive, CellToRelease);
            CellToRelease = HCELL_NIL;
        }
        HvReleaseCell(Hive, Kcb->KeyCell);

        /* Try with exclusive KCB lock */
        CmpConvertKcbSharedToExclusive(Kcb);
        goto DoAgain;
    }
    else if (Result != SearchSuccess)
    {
        /* Sanity check */
        ASSERT(ValueData == NULL);

        /* Release the cells and fail */
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quickie;
    }

    /* User data, need SEH */
    _SEH2_TRY
    {
        /* Query the information requested */
        Result = CmpQueryKeyValueData(Kcb,
                                      CachedValue,
                                      ValueData,
                                      ValueIsCached,
                                      KeyValueInformationClass,
                                      KeyValueInformation,
                                      Length,
                                      ResultLength,
                                      &Status);
        if (Result == SearchNeedExclusiveLock)
        {
            /* Cleanup state */
            if (CellToRelease2) HvReleaseCell(Hive, CellToRelease2);
            HvReleaseCell(Hive, Kcb->KeyCell);
            if (CellToRelease) HvReleaseCell(Hive, CellToRelease);

            /* Try with exclusive KCB lock */
            CmpConvertKcbSharedToExclusive(Kcb);
            _SEH2_YIELD(goto DoAgain);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Get exception code */
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

Quickie:
    /* If we have a cell to release, do so */
    if (CellToRelease != HCELL_NIL) HvReleaseCell(Hive, CellToRelease);

    /* Release the parent cell */
    HvReleaseCell(Hive, Kcb->KeyCell);

    /* If we have a cell to release, do so */
    if (CellToRelease2 != HCELL_NIL) HvReleaseCell(Hive, CellToRelease2);

    /* Release locks */
    CmpReleaseKcbLock(Kcb);
    CmpUnlockRegistry();
    return Status;
}

static
NTSTATUS
CmpQueryKeyDataFromCache(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _Out_ PKEY_CACHED_INFORMATION KeyCachedInfo,
    _In_ ULONG Length,
    _Out_ PULONG ResultLength)
{
    PCM_KEY_NODE Node;
    PHHIVE KeyHive;
    HCELL_INDEX KeyCell;
    USHORT NameLength;
    PAGED_CODE();

    /* Get the hive and cell index */
    KeyHive = Kcb->KeyHash.KeyHive;
    KeyCell = Kcb->KeyHash.KeyCell;

#if DBG
    /* Get the cell node */
    Node = (PCM_KEY_NODE)HvGetCell(KeyHive, KeyCell);
    if (Node != NULL)
    {
        ULONG SubKeyCount;
        ASSERT(Node->ValueList.Count == Kcb->ValueCache.Count);

        if (!(Kcb->ExtFlags & CM_KCB_INVALID_CACHED_INFO))
        {
            SubKeyCount = Node->SubKeyCounts[0] + Node->SubKeyCounts[1];
            if (Kcb->ExtFlags & CM_KCB_NO_SUBKEY)
            {
                ASSERT(SubKeyCount == 0);
            }
            else if (Kcb->ExtFlags & CM_KCB_SUBKEY_ONE)
            {
                ASSERT(SubKeyCount == 1);
            }
            else if (Kcb->ExtFlags & CM_KCB_SUBKEY_HINT)
            {
                ASSERT(SubKeyCount == Kcb->IndexHint->Count);
            }
            else
            {
                ASSERT(SubKeyCount == Kcb->SubKeyCount);
            }
        }

        ASSERT(Node->LastWriteTime.QuadPart == Kcb->KcbLastWriteTime.QuadPart);
        ASSERT(Node->MaxNameLen == Kcb->KcbMaxNameLen);
        ASSERT(Node->MaxValueNameLen == Kcb->KcbMaxValueNameLen);
        ASSERT(Node->MaxValueDataLen == Kcb->KcbMaxValueDataLen);

        /* Release the cell */
        HvReleaseCell(KeyHive, KeyCell);
    }
#endif // DBG

    /* Make sure we have a name block */
    if (Kcb->NameBlock == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Check for compressed name */
    if (Kcb->NameBlock->Compressed)
    {
        /* Calculate the name size */
        NameLength = CmpCompressedNameSize(Kcb->NameBlock->NameHash.Name,
                                           Kcb->NameBlock->NameHash.NameLength);
    }
    else
    {
        /* Use the stored name size */
        NameLength = Kcb->NameBlock->NameHash.NameLength;
    }

    /* Validate buffer length (we do not copy the name!) */
    *ResultLength = sizeof(*KeyCachedInfo);
    if (Length < *ResultLength)
    {
        return STATUS_BUFFER_TOO_SMALL;
    }

    /* Fill the structure */
    KeyCachedInfo->LastWriteTime = Kcb->KcbLastWriteTime;
    KeyCachedInfo->TitleIndex = 0;
    KeyCachedInfo->NameLength = NameLength;
    KeyCachedInfo->Values = Kcb->ValueCache.Count;
    KeyCachedInfo->MaxNameLen = Kcb->KcbMaxNameLen;
    KeyCachedInfo->MaxValueNameLen = Kcb->KcbMaxValueNameLen;
    KeyCachedInfo->MaxValueDataLen = Kcb->KcbMaxValueDataLen;

    /* Check the ExtFlags for what we have */
    if (Kcb->ExtFlags & CM_KCB_INVALID_CACHED_INFO)
    {
        /* Cache is not valid, do a full lookup */
        DPRINT1("Kcb cache incoherency detected, kcb = %p\n", Kcb);

        /* Get the cell node */
        Node = (PCM_KEY_NODE)HvGetCell(KeyHive, KeyCell);
        if (Node == NULL)
        {
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        /* Calculate number of subkeys */
        KeyCachedInfo->SubKeys = Node->SubKeyCounts[0] + Node->SubKeyCounts[1];

        /* Release the cell */
        HvReleaseCell(KeyHive, KeyCell);
    }
    else if (Kcb->ExtFlags & CM_KCB_NO_SUBKEY)
    {
        /* There are no subkeys */
        KeyCachedInfo->SubKeys = 0;
    }
    else if (Kcb->ExtFlags & CM_KCB_SUBKEY_ONE)
    {
        /* There is exactly one subley */
        KeyCachedInfo->SubKeys = 1;
    }
    else if (Kcb->ExtFlags & CM_KCB_SUBKEY_HINT)
    {
        /* Get the number of subkeys from the subkey hint */
        KeyCachedInfo->SubKeys = Kcb->IndexHint->Count;
    }
    else
    {
        /* No subkey hint, use the key count field */
        KeyCachedInfo->SubKeys = Kcb->SubKeyCount;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
CmpQueryFlagsInformation(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _Out_ PKEY_USER_FLAGS_INFORMATION KeyFlagsInfo,
    _In_ ULONG Length,
    _In_ PULONG ResultLength)
{
    /* Validate the buffer size */
    *ResultLength = sizeof(*KeyFlagsInfo);
    if (Length < *ResultLength)
    {
        return STATUS_BUFFER_TOO_SMALL;
    }

    /* Copy the user flags */
    KeyFlagsInfo->UserFlags = Kcb->KcbUserFlags;

    return STATUS_SUCCESS;
}

static
NTSTATUS
CmpQueryNameInformation(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _Out_opt_ PKEY_NAME_INFORMATION KeyNameInfo,
    _In_ ULONG Length,
    _Out_ PULONG ResultLength)
{
    ULONG NeededLength;
    PCM_KEY_CONTROL_BLOCK CurrentKcb;

    NeededLength = 0;
    CurrentKcb = Kcb;

    /* Count the needed buffer size */
    while (CurrentKcb)
    {
        if (CurrentKcb->NameBlock->Compressed)
            NeededLength += CmpCompressedNameSize(CurrentKcb->NameBlock->Name, CurrentKcb->NameBlock->NameLength);
        else
            NeededLength += CurrentKcb->NameBlock->NameLength;

        NeededLength += sizeof(OBJ_NAME_PATH_SEPARATOR);

        CurrentKcb = CurrentKcb->ParentKcb;
    }

    _SEH2_TRY
    {
        *ResultLength = FIELD_OFFSET(KEY_NAME_INFORMATION, Name) + NeededLength;
        if (Length < RTL_SIZEOF_THROUGH_FIELD(KEY_NAME_INFORMATION, NameLength))
            _SEH2_YIELD(return STATUS_BUFFER_TOO_SMALL);
        if (Length < *ResultLength)
        {
            KeyNameInfo->NameLength = NeededLength;
            _SEH2_YIELD(return STATUS_BUFFER_OVERFLOW);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /* Do the real copy */
    KeyNameInfo->NameLength = 0;
    CurrentKcb = Kcb;

    _SEH2_TRY
    {
        while (CurrentKcb)
        {
            ULONG NameLength;

            if (CurrentKcb->NameBlock->Compressed)
                NameLength = CmpCompressedNameSize(CurrentKcb->NameBlock->Name, CurrentKcb->NameBlock->NameLength);
            else
                NameLength = CurrentKcb->NameBlock->NameLength;

            /* The name cache is uppercased: copy the stored spelling from the key node */
            if (!CmpCopyKcbComponentName(CurrentKcb,
                                         !CurrentKcb->Delete,
                                         NameLength,
                                         &KeyNameInfo->Name[(NeededLength - NameLength)/sizeof(WCHAR)]))
            {
                _SEH2_YIELD(return STATUS_INSUFFICIENT_RESOURCES);
            }

            NeededLength -= NameLength;
            NeededLength -= sizeof(OBJ_NAME_PATH_SEPARATOR);
            /* Add path separator */
            KeyNameInfo->Name[NeededLength/sizeof(WCHAR)] = OBJ_NAME_PATH_SEPARATOR;
            KeyNameInfo->NameLength += NameLength + sizeof(OBJ_NAME_PATH_SEPARATOR);

            CurrentKcb = CurrentKcb->ParentKcb;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /* Make sure we copied everything */
    ASSERT(NeededLength == 0);
    ASSERT(KeyNameInfo->Name[0] == OBJ_NAME_PATH_SEPARATOR);

    /* We're done */
    return STATUS_SUCCESS;
}


/*
 * NtSetInformationKey, after the caller's buffer has been captured and its
 * length checked. KeySetInformation is a kernel-mode copy.
 *
 * What is stored:
 *  - KeyWriteTimeInformation: the key's last write time, in the hive (it is
 *    what NtQueryKey and RegQueryInfoKey return and what the hive keeps).
 *  - Windows also moves the key's last write time to "now" when one of
 *    KeyWow64FlagsInformation, KeyControlFlagsInformation,
 *    KeySetVirtualizationInformation or KeySetDebugInformation is set, even
 *    with the value the key has (measured: after a run of those calls with
 *    unchanged values the key's write time was the time of the run; which of
 *    the four does it was not isolated, so all four do here).
 *  - KeyWow64FlagsInformation: the key's user flags (4 bits), kept in the
 *    key control block, where KeyFlagsInformation reads them. They are not
 *    written to the hive: they last while the key is open, and a hive that
 *    is saved and loaded again does not carry them.
 *  - KeyControlFlagsInformation: the virtualization control flags (4 bits),
 *    kept in the key control block. There is no registry virtualization, so
 *    nothing acts on them.
 *  - KeySetVirtualizationInformation: accepted, nothing is stored; there is
 *    no registry virtualization to mark the key for.
 *  - KeySetDebugInformation: the 8 debug bits, kept in the key control
 *    block; nothing reads them (no debug filters).
 *  - KeySetHandleTagsInformation: the tags of this handle (the key body).
 */
NTSTATUS
NTAPI
CmSetKeyInformation(
    _In_ PCM_KEY_BODY KeyBody,
    _In_ KEY_SET_INFORMATION_CLASS KeySetInformationClass,
    _In_ PVOID KeySetInformation)
{
    PCM_KEY_CONTROL_BLOCK Kcb = KeyBody->KeyControlBlock;
    NTSTATUS Status = STATUS_SUCCESS;
    PCM_KEY_NODE Node;
    PHHIVE Hive;
    ULONG Value;

    PAGED_CODE();

    /* The handle tags belong to the handle, not to the key */
    if (KeySetInformationClass == KeySetHandleTagsInformation)
    {
        InterlockedExchange((PLONG)&KeyBody->HandleTags,
                            (LONG)*(PULONG)KeySetInformation);
        return STATUS_SUCCESS;
    }

    /* Validate the values before taking any lock */
    Value = *(PULONG)KeySetInformation;
    switch (KeySetInformationClass)
    {
        case KeyWriteTimeInformation:
            Value = 0;
            break;

        case KeyWow64FlagsInformation:
            /* KcbUserFlags is 4 bits wide */
            if (Value & ~0xFUL) return STATUS_INVALID_PARAMETER;
            break;

        case KeyControlFlagsInformation:
            /* REG_KEY_DONT_VIRTUALIZE, REG_KEY_DONT_SILENT_FAIL, REG_KEY_RECURSE_FLAG */
            if (Value & ~0xEUL) return STATUS_INVALID_PARAMETER;
            break;

        case KeySetVirtualizationInformation:
            /* VirtualTarget, VirtualStore, VirtualSource; Reserved must be 0 */
            if (Value & ~0x7UL) return STATUS_INVALID_PARAMETER;
            break;

        case KeySetDebugInformation:
            if (Value & ~0xFFUL) return STATUS_INVALID_PARAMETER;
            break;

        default:
            return STATUS_INVALID_INFO_CLASS;
    }

    /* Acquire the registry and the KCB, exclusive: the KCB is modified */
    CmpLockRegistry();
    CmpAcquireKcbLockExclusive(Kcb);

    /* Don't touch deleted keys */
    if (Kcb->Delete)
    {
        Status = STATUS_KEY_DELETED;
        goto Quickie;
    }

    /* Lock flushes, then change the key node in the hive: every class here
     * moves the key's write time */
    Hive = Kcb->KeyHive;
    CmpLockHiveFlusherShared((PCMHIVE)Hive);

    Node = (PCM_KEY_NODE)HvGetCell(Hive, Kcb->KeyCell);
    ASSERT(Node);
    if (!HvMarkCellDirty(Hive, Kcb->KeyCell, FALSE))
    {
        Status = STATUS_NO_LOG_SPACE;
    }
    else
    {
        if (KeySetInformationClass == KeyWriteTimeInformation)
            Node->LastWriteTime = *(PLARGE_INTEGER)KeySetInformation;
        else
            KeQuerySystemTime(&Node->LastWriteTime);
        Kcb->KcbLastWriteTime = Node->LastWriteTime;

        switch (KeySetInformationClass)
        {
            case KeyWow64FlagsInformation:
                Kcb->KcbUserFlags = Value;
                break;

            case KeyControlFlagsInformation:
                Kcb->KcbVirtControlFlags = Value;
                break;

            case KeySetDebugInformation:
                Kcb->KcbDebug = Value;
                break;

            default:
                /* KeyWriteTimeInformation (done), and
                 * KeySetVirtualizationInformation: no registry
                 * virtualization here, nothing to mark */
                break;
        }
    }
    HvReleaseCell(Hive, Kcb->KeyCell);
    CmpUnlockHiveFlusher((PCMHIVE)Hive);

Quickie:
    CmpReleaseKcbLock(Kcb);
    CmpUnlockRegistry();
    return Status;
}

NTSTATUS
NTAPI
CmQueryKey(_In_ PCM_KEY_CONTROL_BLOCK Kcb,
           _In_ KEY_INFORMATION_CLASS KeyInformationClass,
           _Out_opt_ PVOID KeyInformation,
           _In_ ULONG Length,
           _Out_ PULONG ResultLength)
{
    NTSTATUS Status;
    PHHIVE Hive;
    PCM_KEY_NODE Parent;
    HV_TRACK_CELL_REF CellReferences = {0};

    /* Acquire hive lock */
    CmpLockRegistry();

    /* Lock KCB shared */
    CmpAcquireKcbLockShared(Kcb);

    /* Don't touch deleted keys */
    if (Kcb->Delete)
    {
        /* Fail */
        Status = STATUS_KEY_DELETED;
        goto Quickie;
    }

    /* Data can be user-mode, use SEH */
    _SEH2_TRY
    {
        /* Check what class we got */
        switch (KeyInformationClass)
        {
            /* Typical information */
            case KeyFullInformation:
            case KeyBasicInformation:
            case KeyNodeInformation:
            {
                /* Get the hive and parent */
                Hive = Kcb->KeyHive;
                Parent = (PCM_KEY_NODE)HvGetCell(Hive, Kcb->KeyCell);
                ASSERT(Parent);

                /* Track cell references */
                if (!HvTrackCellRef(&CellReferences, Hive, Kcb->KeyCell))
                {
                    /* Not enough memory to track references */
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                }
                else
                {
                    /* Call the internal API */
                    Status = CmpQueryKeyData(Hive,
                                             Parent,
                                             KeyInformationClass,
                                             KeyInformation,
                                             Length,
                                             ResultLength);
                }
                break;
            }

            case KeyCachedInformation:
            {
                /* Call the internal API */
                Status = CmpQueryKeyDataFromCache(Kcb,
                                                  KeyInformation,
                                                  Length,
                                                  ResultLength);
                break;
            }

            case KeyFlagsInformation:
            {
                /* Call the internal API */
                Status = CmpQueryFlagsInformation(Kcb,
                                                  KeyInformation,
                                                  Length,
                                                  ResultLength);
                break;
            }

            case KeyNameInformation:
            {
                /* Call the internal API */
                Status = CmpQueryNameInformation(Kcb,
                                                 KeyInformation,
                                                 Length,
                                                 ResultLength);
                break;
            }

            /* Illegal classes */
            default:
            {
                /* Print message and fail */
                DPRINT1("Unsupported class: %d!\n", KeyInformationClass);
                Status = STATUS_INVALID_INFO_CLASS;
                break;
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Fail with exception code */
        Status = _SEH2_GetExceptionCode();
        _SEH2_YIELD(goto Quickie);
    }
    _SEH2_END;

Quickie:
    /* Release references */
    HvReleaseFreeCellRefArray(&CellReferences);

    /* Release locks */
    CmpReleaseKcbLock(Kcb);
    CmpUnlockRegistry();
    return Status;
}

NTSTATUS
NTAPI
CmEnumerateKey(IN PCM_KEY_CONTROL_BLOCK Kcb,
               IN ULONG Index,
               IN KEY_INFORMATION_CLASS KeyInformationClass,
               IN PVOID KeyInformation,
               IN ULONG Length,
               IN PULONG ResultLength)
{
    NTSTATUS Status;
    PHHIVE Hive;
    PCM_KEY_NODE Parent, Child;
    HCELL_INDEX ChildCell;
    HV_TRACK_CELL_REF CellReferences = {0};

    /* Acquire hive lock */
    CmpLockRegistry();

    /* Lock the KCB shared */
    CmpAcquireKcbLockShared(Kcb);

    /* Don't touch deleted keys */
    if (Kcb->Delete)
    {
        /* Undo everything */
        Status = STATUS_KEY_DELETED;
        goto Quickie;
    }

    /* Get the hive and parent */
    Hive = Kcb->KeyHive;
    Parent = (PCM_KEY_NODE)HvGetCell(Hive, Kcb->KeyCell);
    ASSERT(Parent);

    /* Get the child cell */
    ChildCell = CmpFindSubKeyByNumber(Hive, Parent, Index);

    /* Release the parent cell */
    HvReleaseCell(Hive, Kcb->KeyCell);

    /* Check if we found the child */
    if (ChildCell == HCELL_NIL)
    {
        /* We didn't, fail */
        Status = STATUS_NO_MORE_ENTRIES;
        goto Quickie;
    }

    /* Now get the actual child node */
    Child = (PCM_KEY_NODE)HvGetCell(Hive, ChildCell);
    ASSERT(Child);

    /* Track references */
    if (!HvTrackCellRef(&CellReferences, Hive, ChildCell))
    {
        /* Can't allocate memory for tracking */
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quickie;
    }

    /* Data can be user-mode, use SEH */
    _SEH2_TRY
    {
        /* Query the data requested */
        Status = CmpQueryKeyData(Hive,
                                 Child,
                                 KeyInformationClass,
                                 KeyInformation,
                                 Length,
                                 ResultLength);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Fail with exception code */
        Status = _SEH2_GetExceptionCode();
        _SEH2_YIELD(goto Quickie);
    }
    _SEH2_END;

Quickie:
    /* Release references */
    HvReleaseFreeCellRefArray(&CellReferences);

    /* Release locks */
    CmpReleaseKcbLock(Kcb);
    CmpUnlockRegistry();
    return Status;
}

NTSTATUS
NTAPI
CmDeleteKey(IN PCM_KEY_BODY KeyBody)
{
    NTSTATUS Status;
    PHHIVE Hive;
    PCM_KEY_NODE Node, Parent;
    HCELL_INDEX Cell, ParentCell;
    PCM_KEY_CONTROL_BLOCK Kcb;

    /* Acquire hive lock */
    CmpLockRegistry();

    /* Get the kcb */
    Kcb = KeyBody->KeyControlBlock;

    /* Don't allow deleting the root */
    if (!Kcb->ParentKcb)
    {
        /* Fail */
        CmpUnlockRegistry();
        return STATUS_CANNOT_DELETE;
    }

    /* Lock parent and child */
    CmpAcquireTwoKcbLocksExclusiveByKey(Kcb->ConvKey, Kcb->ParentKcb->ConvKey);

    /* Check if we're already being deleted */
    if (Kcb->Delete)
    {
        /* Don't do it twice */
        Status = STATUS_SUCCESS;
        goto Quickie;
    }

    /* Get the hive and node */
    Hive = Kcb->KeyHive;
    Cell = Kcb->KeyCell;

    /* Lock flushes */
    CmpLockHiveFlusherShared((PCMHIVE)Hive);

    /* Get the key node */
    Node = (PCM_KEY_NODE)HvGetCell(Hive, Cell);
    ASSERT(Node);

    /* Sanity check */
    ASSERT(Node->Flags == Kcb->Flags);

    /* Check if we don't have any children */
    if (!(Node->SubKeyCounts[Stable] + Node->SubKeyCounts[Volatile]) &&
        !(Node->Flags & KEY_NO_DELETE))
    {
        /* Send notification to registered callbacks */
        CmpReportNotify(Kcb, Hive, Cell, REG_NOTIFY_CHANGE_NAME);

        /* Get the parent and free the cell */
        ParentCell = Node->Parent;
        Status = CmpFreeKeyByCell(Hive, Cell, TRUE);
        if (NT_SUCCESS(Status))
        {
            /* Flush any notifications */
            CmpFlushNotifiesOnKeyBodyList(Kcb, FALSE);

            /* Clean up information we have on the subkey */
            CmpCleanUpSubKeyInfo(Kcb->ParentKcb);

            /* Get the parent node */
            Parent = (PCM_KEY_NODE)HvGetCell(Hive, ParentCell);
            if (Parent)
            {
                /* Update the maximum name length */
                Kcb->ParentKcb->KcbMaxNameLen = (USHORT)Parent->MaxNameLen;

                /* Make sure we're dirty */
                ASSERT(HvIsCellDirty(Hive, ParentCell));

                /* Update the write time */
                KeQuerySystemTime(&Parent->LastWriteTime);
                Kcb->ParentKcb->KcbLastWriteTime = Parent->LastWriteTime;

                /* Release the cell */
                HvReleaseCell(Hive, ParentCell);
            }

            /* Set the KCB in delete mode and remove it */
            Kcb->Delete = TRUE;
            CmpRemoveKeyControlBlock(Kcb);

            /* Clear the cell */
            Kcb->KeyCell = HCELL_NIL;
        }
    }
    else
    {
        /* Fail */
        Status = STATUS_CANNOT_DELETE;
    }

    /* Release the cell */
    HvReleaseCell(Hive, Cell);

    /* Release flush lock */
    CmpUnlockHiveFlusher((PCMHIVE)Hive);

    /* Release the KCB locks */
Quickie:
    CmpReleaseTwoKcbLockByKey(Kcb->ConvKey, Kcb->ParentKcb->ConvKey);

    /* Release hive lock */
    CmpUnlockRegistry();
    return Status;
}

/*
 * Collect the cells of every child of Node, checking that each one is
 * readable and points back at Parent, and mark them dirty: the rename rewrites
 * their Parent. It runs before anything is changed, so any failure is clean.
 */
static
NTSTATUS
CmpRenameCollectChildren(
    _In_ PHHIVE Hive,
    _In_ PCM_KEY_NODE Node,
    _In_ HCELL_INDEX Parent,
    _Out_ PHCELL_INDEX *Children,
    _Out_ PULONG ChildCount)
{
    PHCELL_INDEX List = NULL;
    PCM_KEY_NODE ChildNode;
    HCELL_INDEX ChildCell;
    ULONG i, Count;

    *Children = NULL;
    Count = Node->SubKeyCounts[Stable] + Node->SubKeyCounts[Volatile];
    *ChildCount = Count;
    if (!Count)
        return STATUS_SUCCESS;

    if (Count > MAXULONG / sizeof(HCELL_INDEX))
        return STATUS_REGISTRY_CORRUPT;
    List = CmpAllocate(Count * sizeof(HCELL_INDEX), TRUE, TAG_CM);
    if (!List)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (i = 0; i < Count; i++)
    {
        /* The counts and the index have to agree: no child may be missing */
        ChildCell = CmpFindSubKeyByNumber(Hive, Node, i);
        if (ChildCell == HCELL_NIL)
            goto Corrupt;
        ChildNode = (PCM_KEY_NODE)HvGetCell(Hive, ChildCell);
        if (!ChildNode)
            goto Corrupt;
        if (ChildNode->Parent != Parent)
        {
            HvReleaseCell(Hive, ChildCell);
            goto Corrupt;
        }
        HvReleaseCell(Hive, ChildCell);
        if (!HvMarkCellDirty(Hive, ChildCell, FALSE))
        {
            CmpFree(List, 0);
            return STATUS_NO_LOG_SPACE;
        }
        List[i] = ChildCell;
    }

    *Children = List;
    return STATUS_SUCCESS;

Corrupt:
    CmpFree(List, 0);
    return STATUS_REGISTRY_CORRUPT;
}

/*
 * Renaming a key (NtRenameKey). The key keeps its values, class, security,
 * subkeys and open handles; only its name changes, as on Windows.
 *
 * Hive: the key node is copied into a new cell that carries the new name. The
 * new cell is linked into the parent's subkey index (which stays sorted by
 * name, whatever its lf/lh/li/ri form) before the old one is unlinked, so a
 * failure leaves the key as it was (CmpAddSubKey fails cleanly when the index
 * cannot grow, and the children are checked and dirtied before it runs);
 * then the children point at the new cell and the old one is freed. Every cell written is marked dirty while the
 * registry is locked exclusively, and the flushers need the registry lock
 * too, so a flush writes the whole change through the log or none of it.
 *
 * Cache: the KCB moves to the new cell and name block, and it and the cached
 * KCBs below it are rehashed (CmpPrepareKcbRename); the open handles of the
 * key and of its subkeys keep working, and report the new path.
 */
NTSTATUS
NTAPI
CmRenameKey(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _In_ PCUNICODE_STRING NewName)
{
    NTSTATUS Status;
    PHHIVE Hive;
    PCM_KEY_CONTROL_BLOCK ParentKcb;
    PCM_KEY_NODE OldNode, NewNode = NULL, ParentNode, ChildNode;
    HCELL_INDEX OldCell, NewCell = HCELL_NIL, ParentCell, ChildCell;
    PHCELL_INDEX Children = NULL;
    CM_KCB_RENAME_CONTEXT Context;
    LARGE_INTEGER TimeStamp;
    ULONG i, ChildCount = 0, BadChildren = 0;
    BOOLEAN Prepared = FALSE, Linked = FALSE;

    /* Renaming moves cells and rehashes KCBs: nobody may look meanwhile */
    CmpLockRegistryExclusive();

    if (Kcb->Delete)
    {
        CmpUnlockRegistry();
        return STATUS_KEY_DELETED;
    }

    /*
     * The root of a hive is linked from another hive and the direct children
     * of the master hive (\REGISTRY\MACHINE, \REGISTRY\USER, ...) hold the
     * hives up: neither can be renamed. Windows denies the root of a hive with
     * ACCESS_DENIED. The keys below those (\REGISTRY\MACHINE\HARDWARE and
     * on) are ordinary volatile keys.
     */
    Hive = Kcb->KeyHive;
    ParentKcb = Kcb->ParentKcb;
    if (!ParentKcb ||
        (ParentKcb->KeyHive != Hive) ||
        ((Hive == &CmiVolatileHive->Hive) && !ParentKcb->ParentKcb) ||
        (Kcb->Flags & (KEY_HIVE_ENTRY | KEY_HIVE_EXIT | KEY_NO_DELETE)) ||
        (Kcb->ExtFlags & CM_KCB_KEY_NON_EXIST))
    {
        CmpUnlockRegistry();
        return STATUS_ACCESS_DENIED;
    }

    CmpLockHiveFlusherShared((PCMHIVE)Hive);

    OldCell = Kcb->KeyCell;
    ParentCell = ParentKcb->KeyCell;

    /* The new name must not be taken: by the key itself or any sibling,
     * stable or volatile, in any case */
    ParentNode = (PCM_KEY_NODE)HvGetCell(Hive, ParentCell);
    if (!ParentNode)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quickie;
    }
    ChildCell = CmpFindSubKeyByName(Hive, ParentNode, NewName);
    HvReleaseCell(Hive, ParentCell);
    if (ChildCell != HCELL_NIL)
    {
        Status = STATUS_CANNOT_DELETE;
        goto Quickie;
    }

    /* Get everything that can fail before the hive is touched */
    Status = CmpPrepareKcbRename(Kcb, NewName, &Context);
    if (!NT_SUCCESS(Status))
        goto Quickie;
    Prepared = TRUE;

    NewCell = HvAllocateCell(Hive,
                             FIELD_OFFSET(CM_KEY_NODE, Name) + CmpNameSize(Hive, NewName),
                             HvGetCellType(OldCell),
                             HCELL_NIL);
    if (NewCell == HCELL_NIL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quickie;
    }

    NewNode = (PCM_KEY_NODE)HvGetCell(Hive, NewCell);
    OldNode = (PCM_KEY_NODE)HvGetCell(Hive, OldCell);
    if (!NewNode || !OldNode)
    {
        if (OldNode) HvReleaseCell(Hive, OldCell);
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quickie;
    }
    ASSERT(OldNode->Flags == Kcb->Flags);

    /* Dirty what is rewritten: the old node, the parent and its index */
    if (!HvMarkCellDirty(Hive, NewCell, FALSE) ||
        !HvMarkCellDirty(Hive, OldCell, FALSE) ||
        !HvMarkCellDirty(Hive, ParentCell, FALSE) ||
        !CmpMarkIndexDirty(Hive, ParentCell, OldCell))
    {
        HvReleaseCell(Hive, OldCell);
        Status = STATUS_NO_LOG_SPACE;
        goto Quickie;
    }

    /* Check and dirty every child while the hive is untouched */
    Status = CmpRenameCollectChildren(Hive, OldNode, OldCell, &Children, &ChildCount);
    if (!NT_SUCCESS(Status))
    {
        HvReleaseCell(Hive, OldCell);
        goto Quickie;
    }

    /* The new node: everything of the old one but the name. Neither the key's
     * own write time nor the security cell's reference count changes. */
    RtlCopyMemory(NewNode, OldNode, FIELD_OFFSET(CM_KEY_NODE, Name));
    NewNode->Flags &= ~KEY_COMP_NAME;
    NewNode->NameLength = CmpCopyName(Hive, NewNode->Name, NewName);
    if (NewNode->NameLength < NewName->Length)
        NewNode->Flags |= KEY_COMP_NAME;
    HvReleaseCell(Hive, OldCell);

    /* Link the new node first; on failure the old one is still in place */
    if (!CmpAddSubKey(Hive, ParentCell, NewCell))
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quickie;
    }
    Linked = TRUE;
    if (!CmpRemoveSubKey(Hive, ParentCell, OldCell))
    {
        Status = STATUS_REGISTRY_CORRUPT;
        goto Quickie;
    }
    Linked = FALSE;

    /* The children now hang off the new node. They were read and dirtied
     * above, so none can be missing; count them rather than skip one */
    for (i = 0; i < ChildCount; i++)
    {
        ChildNode = (PCM_KEY_NODE)HvGetCell(Hive, Children[i]);
        if (!ChildNode)
        {
            BadChildren++;
            continue;
        }
        ASSERT(ChildNode->Parent == OldCell);
        ChildNode->Parent = NewCell;
        HvReleaseCell(Hive, Children[i]);
    }
    ASSERT(BadChildren == 0);

    /* The old node is gone; what it pointed to belongs to the new one. A
     * child that could not be repointed (cannot happen) still names it as its
     * parent: keep the cell then, a leak is safer than a dangling Parent. */
    if (!BadChildren)
        HvFreeCell(Hive, OldCell);

    /* The parent: its name list changed */
    ParentNode = (PCM_KEY_NODE)HvGetCell(Hive, ParentCell);
    if (ParentNode)
    {
        if (ParentNode->MaxNameLen < NewName->Length)
        {
            ParentNode->MaxNameLen = NewName->Length;
            ParentKcb->KcbMaxNameLen = NewName->Length;
        }
        KeQuerySystemTime(&TimeStamp);
        ParentNode->LastWriteTime = TimeStamp;
        ParentKcb->KcbLastWriteTime = TimeStamp;
        HvReleaseCell(Hive, ParentCell);
    }
    CmpCleanUpSubKeyInfo(ParentKcb);

    /* The KCB follows the node, and the KCBs below it the new path */
    Kcb->Flags = NewNode->Flags;
    CmpCommitKcbRename(Kcb, NewCell, &Context);
    Prepared = FALSE;

    HvReleaseCell(Hive, NewCell);
    NewNode = NULL;
    NewCell = HCELL_NIL;

    /* As on Windows: the parent (and a watched tree above) sees a name
     * change, and whatever waits on the key itself completes */
    CmpReportNotifyRename(Kcb);
    Status = BadChildren ? STATUS_REGISTRY_CORRUPT : STATUS_SUCCESS;

Quickie:
    if (NewNode)
        HvReleaseCell(Hive, NewCell);
    if (Linked)
    {
        /* Take the new node out of the index again */
        CmpRemoveSubKey(Hive, ParentCell, NewCell);
    }
    if (NewCell != HCELL_NIL)
        HvFreeCell(Hive, NewCell);
    if (Prepared)
        CmpAbortKcbRename(&Context);
    if (Children)
        CmpFree(Children, 0);
    CmpUnlockHiveFlusher((PCMHIVE)Hive);
    CmpUnlockRegistry();
    return Status;
}

NTSTATUS
NTAPI
CmFlushKey(IN PCM_KEY_CONTROL_BLOCK Kcb,
           IN BOOLEAN ExclusiveLock)
{
    PCMHIVE CmHive;
#if DBG
    CM_CHECK_REGISTRY_STATUS CheckStatus;
#endif
    NTSTATUS Status = STATUS_SUCCESS;
    PHHIVE Hive;

    /* Ignore flushes until we're ready */
    if (CmpNoWrite) return STATUS_SUCCESS;

    /* Get the hives */
    Hive = Kcb->KeyHive;
    CmHive = (PCMHIVE)Hive;

    /* Check if this is the master hive */
    if (CmHive == CmiVolatileHive)
    {
        /* Flush all the hives instead */
        if (!CmpDoFlushAll(FALSE))
        {
            /* Fail */
            Status = STATUS_REGISTRY_IO_FAILED;
        }
    }
    else
    {
        /* Don't touch the hive */
        CmpLockHiveFlusherExclusive(CmHive);

#if DBG
        /*
         * Make sure the registry hive we're going to flush is OK. Writers of
         * other keys hold the flusher lock shared, so check only once it is
         * held exclusively: the check repairs what it takes for damage.
         */
        CheckStatus = CmpCheckLiveHive(CmHive);
        /* No memory for the check's cell map says nothing about the hive: the flush goes on without the check */
        ASSERT(CM_CHECK_REGISTRY_SUCCESS(CheckStatus) ||
               CheckStatus == CM_CHECK_REGISTRY_ALLOCATE_MEM_STACK_FAIL);
#endif

        ASSERT(CmHive->ViewLock);
        KeAcquireGuardedMutex(CmHive->ViewLock);
        CmHive->ViewLockOwner = KeGetCurrentThread();

        /* Will the hive shrink? */
        if (HvHiveWillShrink(Hive))
        {
            /* I don't believe the current Hv does shrinking */
            ASSERT(FALSE);
            // CMP_ASSERT_EXCLUSIVE_REGISTRY_LOCK_OR_LOADING(CmHive);
        }
        else
        {
            /* Now we can release views */
            ASSERT(CmHive->ViewLock);
            // CMP_ASSERT_VIEW_LOCK_OWNED(CmHive);
            ASSERT((CmpSpecialBootCondition == TRUE) ||
                   (CmHive->HiveIsLoading == TRUE) ||
                   (CmHive->ViewLockOwner == KeGetCurrentThread()) ||
                   (CmpTestRegistryLockExclusive() == TRUE));
            CmHive->ViewLockOwner = NULL;
            KeReleaseGuardedMutex(CmHive->ViewLock);
        }

        /* Flush only this hive */
        if (!HvSyncHive(Hive))
        {
            /* Fail */
            Status = STATUS_REGISTRY_IO_FAILED;
        }

        /* Release the flush lock */
        CmpUnlockHiveFlusher(CmHive);
    }

    /* Return the status */
    return Status;
}

/* Is the caller (its thread's token, impersonated or not) LocalSystem */
static
BOOLEAN
CmpCallerIsSystem(VOID)
{
    SECURITY_SUBJECT_CONTEXT SubjectContext;
    PTOKEN_USER User = NULL;
    BOOLEAN Result = FALSE;

    SeCaptureSubjectContext(&SubjectContext);
    if (NT_SUCCESS(SeQueryInformationToken(SeQuerySubjectContextToken(&SubjectContext),
                                           TokenUser,
                                           (PVOID*)&User)))
    {
        Result = RtlEqualSid(User->User.Sid, SeLocalSystemSid);
        ExFreePool(User);
    }
    SeReleaseSubjectContext(&SubjectContext);
    return Result;
}

NTSTATUS
NTAPI
CmLoadKey(IN POBJECT_ATTRIBUTES TargetKey,
          IN POBJECT_ATTRIBUTES SourceFile,
          IN ULONG Flags,
          IN PCM_KEY_BODY KeyBody,
          OUT PCMHIVE *PinnedHive OPTIONAL)
{
    SECURITY_QUALITY_OF_SERVICE ServiceQos;
    SECURITY_CLIENT_CONTEXT ClientSecurityContext;
    HANDLE KeyHandle;
    BOOLEAN Allocate = TRUE;
    PCMHIVE CmHive, LoadedHive;
    NTSTATUS Status;
    CM_PARSE_CONTEXT ParseContext = {0};

    if (PinnedHive) *PinnedHive = NULL;

    /* Check if we have a trust key */
    if (KeyBody)
    {
        /* Fail */
        DPRINT("Trusted classes not yet supported\n");
    }

    /* Build a service QoS for a security context */
    ServiceQos.Length = sizeof(SECURITY_QUALITY_OF_SERVICE);
    ServiceQos.ImpersonationLevel = SecurityImpersonation;
    ServiceQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    ServiceQos.EffectiveOnly = TRUE;
    Status = SeCreateClientSecurity(PsGetCurrentThread(),
                                    &ServiceQos,
                                    FALSE,
                                    &ClientSecurityContext);
    if (!NT_SUCCESS(Status))
    {
        /* Fail */
        DPRINT1("Security context failed\n");
        return Status;
    }

    /* Open the target key */
    RtlZeroMemory(&ParseContext, sizeof(ParseContext));
    ParseContext.CreateOperation = FALSE;
    Status = ObOpenObjectByName(TargetKey,
                                CmpKeyObjectType,
                                KernelMode,
                                NULL,
                                KEY_READ,
                                &ParseContext,
                                &KeyHandle);
    if (!NT_SUCCESS(Status)) KeyHandle = NULL;

    /* Open the hive */
    Status = CmpCmdHiveOpen(SourceFile,
                            &ClientSecurityContext,
                            &Allocate,
                            &CmHive,
                            CM_CHECK_REGISTRY_PURGE_VOLATILES);

    /* Get rid of the security context */
    SeDeleteClientSecurity(&ClientSecurityContext);

    /* See if we failed */
    if (!NT_SUCCESS(Status))
    {
        /* See if the target already existed */
        if (KeyHandle)
        {
            /* Lock the registry */
            CmpLockRegistryExclusive();

            /* Check if we are already loaded */
            if (CmpIsHiveAlreadyLoaded(KeyHandle, SourceFile, &LoadedHive))
            {
                /* That's okay then */
                ASSERT(LoadedHive);
                Status = STATUS_SUCCESS;

                if (LoadedHive->Flags & CMHIVE_FLAG_APP_HIVE)
                {
                    if (PinnedHive)
                    {
                        /* An application hive that is shared is held for the caller, who opens its root next */
                        InterlockedIncrement(&LoadedHive->AppBodies);
                        *PinnedHive = LoadedHive;
                    }
                    else
                    {
                        /* An application hive is loaded as one, whatever way (a root directory) led to it */
                        Status = STATUS_ACCESS_DENIED;
                    }
                }
            }

            /* Release the registry */
            CmpUnlockRegistry();
        }

        /* Close the key handle if we had one */
        if (KeyHandle) ZwClose(KeyHandle);
        return Status;
    }

    /* Lock the registry shared */
    CmpLockRegistry();

    /* Lock loading */
    ExAcquirePushLockExclusive(&CmpLoadHiveLock);

    /* Lock the hive to this thread */
    CmHive->Hive.HiveFlags |= HIVE_IS_UNLOADING;
    CmHive->CreatorOwner = KeGetCurrentThread();

    /* Set flag */
    if (Flags & REG_NO_LAZY_FLUSH) CmHive->Hive.HiveFlags |= HIVE_NOLAZYFLUSH;

    /* An application hive is marked before it is linked: its key bodies are counted from the first one */
    if (Flags & REG_APP_HIVE) CmHive->Flags |= CMHIVE_FLAG_APP_HIVE;

    /*
     * The root of a hive is stamped with the descriptor of the place it is
     * linked at, and the file keeps it. Only the system's loads (the profile
     * service, the boot hive list) do that: an administrator who loads a
     * user's hive under another name would give the file that name's
     * descriptor.
     */
    if (!CmpCallerIsSystem())
        CmHive->Flags |= CMHIVE_FLAG_NO_ROOT_STAMP;

    /* Link the hive */
    Status = CmpLinkHiveToMaster(TargetKey->ObjectName,
                                 TargetKey->RootDirectory,
                                 CmHive,
                                 Allocate,
                                 TargetKey->SecurityDescriptor);
    if (NT_SUCCESS(Status))
    {
        /* Add to HiveList key (an application hive is not listed there) */
        if (!(CmHive->Flags & CMHIVE_FLAG_APP_HIVE))
        {
            CmpAddToHiveFileList(CmHive);
        }
        else if (SourceFile->ObjectName && SourceFile->ObjectName->Length != 0)
        {
            /* An application hive remembers the file name it was loaded from: a load of the same file shares it */
            CmHive->FileUserName.Buffer = ExAllocatePoolWithTag(PagedPool,
                                                                SourceFile->ObjectName->Length + sizeof(WCHAR),
                                                                TAG_CM);
            if (CmHive->FileUserName.Buffer)
            {
                RtlCopyMemory(CmHive->FileUserName.Buffer,
                              SourceFile->ObjectName->Buffer,
                              SourceFile->ObjectName->Length);
                CmHive->FileUserName.Buffer[SourceFile->ObjectName->Length / sizeof(WCHAR)] = UNICODE_NULL;
                CmHive->FileUserName.Length = SourceFile->ObjectName->Length;
                CmHive->FileUserName.MaximumLength = SourceFile->ObjectName->Length + sizeof(WCHAR);
            }
        }

        /* Sync the hive if necessary */
        if (Allocate)
        {
            /* Sync it under the flusher lock */
            CmpLockHiveFlusherExclusive(CmHive);
            HvSyncHive(&CmHive->Hive);
            CmpUnlockHiveFlusher(CmHive);
        }

        /*
         * A user hive's descriptors that another account may have planted while
         * key access was not enforced are checked now, while the hive is still
         * reachable by this thread only (HIVE_IS_UNLOADING, CreatorOwner)
         */
        if (CmHive->RootKeyBody)
            CmpAclCheckUserHive(CmHive, ((PCM_KEY_BODY)CmHive->RootKeyBody)->KeyControlBlock);

        /*
         * An application hive is held for the caller, who opens its root next: it is not unloaded for
         * having no key body of its own open in between (the caller gives the hold back)
         */
        if (PinnedHive && (CmHive->Flags & CMHIVE_FLAG_APP_HIVE))
        {
            InterlockedIncrement(&CmHive->AppBodies);
            *PinnedHive = CmHive;
        }

        /* Release the hive */
        CmHive->Hive.HiveFlags &= ~HIVE_IS_UNLOADING;
        CmHive->CreatorOwner = NULL;
    }
    else
    {
        DPRINT1("CmpLinkHiveToMaster failed, Status %lx\n", Status);

        /* We're touching this hive, set the loading flag */
        CmHive->HiveIsLoading = TRUE;

        /* Close associated file handles */
        CmpCloseHiveFiles(CmHive);

        /* Cleanup its resources */
        CmpDestroyHive(CmHive);
    }

    /* Allow loads */
    ExReleasePushLock(&CmpLoadHiveLock);

    /* Is this first profile load? */
    if (!CmpProfileLoaded && !CmpWasSetupBoot)
    {
        /* User is now logged on, set quotas */
        CmpProfileLoaded = TRUE;
        CmpSetGlobalQuotaAllowed();
    }

    /* Unlock the registry */
    CmpUnlockRegistry();

    /* Close handle and return */
    if (KeyHandle) ZwClose(KeyHandle);
    return Status;
}

/*
 * A new key body, and a handle to it, for the root key of an application hive that the caller holds a
 * pin on (CmLoadKey): made from the root key control block of that very hive. The body is counted by the
 * hive from its first moment, so the hive is not unloaded while the handle is open.
 */
NTSTATUS
NTAPI
CmOpenAppHiveRoot(
    _In_ PCMHIVE CmHive,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG HandleAttributes,
    _Out_ PHANDLE Handle)
{
    PCM_KEY_BODY RootBody, KeyBody;
    PCM_KEY_CONTROL_BLOCK Kcb;
    PVOID Object;
    NTSTATUS Status;
    PAGED_CODE();

    *Handle = NULL;

    CmpLockRegistry();

    RootBody = CmHive->RootKeyBody;
    Kcb = RootBody ? RootBody->KeyControlBlock : NULL;
    if (!Kcb || Kcb->Delete || (CmHive->Hive.HiveFlags & HIVE_IS_UNLOADING))
    {
        CmpUnlockRegistry();
        return STATUS_KEY_DELETED;
    }

    Status = ObCreateObject(KernelMode,
                            CmpKeyObjectType,
                            NULL,
                            KernelMode,
                            NULL,
                            sizeof(CM_KEY_BODY),
                            0,
                            0,
                            &Object);
    if (!NT_SUCCESS(Status))
    {
        CmpUnlockRegistry();
        return Status;
    }

    KeyBody = Object;
    RtlZeroMemory(KeyBody, sizeof(*KeyBody));
    KeyBody->Type = CM_KEY_BODY_TYPE;
    KeyBody->ProcessID = PsGetCurrentProcessId();

    /* The key control block is the one the hive's own root key body holds: it is referenced for this body */
    CmpAcquireKcbLockExclusive(Kcb);
    if (!CmpReferenceKeyControlBlock(Kcb))
    {
        CmpReleaseKcbLock(Kcb);
        CmpUnlockRegistry();
        ObDereferenceObject(KeyBody);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KeyBody->KeyControlBlock = Kcb;
    EnlistKeyBodyWithKCB(KeyBody, CMP_ENLIST_KCB_LOCKED_EXCLUSIVE);
    CmpReleaseKcbLock(Kcb);

    CmpUnlockRegistry();

    /*
     * The handle is made for the kernel: the caller of the load holds the restore privilege, which this
     * load needs, so the root's descriptor does not decide. The body is not inserted (that would assign a
     * descriptor to it, and for a key that is stored in the hive): a handle to an existing key never
     * assigns one. The handle holds its own reference; ours is given back, which deletes the body when the
     * handle could not be made. ObCreateObject keeps the create information of the object in its header, which
     * ObInsertObject would free and the open by pointer does not: it is freed here, before the handle is made
     * (the quota charge of the open then takes the place of the pointer).
     */
    ObDeleteCapturedInsertInfo(KeyBody);
    Status = ObOpenObjectByPointer(KeyBody,
                                   HandleAttributes,
                                   NULL,
                                   DesiredAccess,
                                   CmpKeyObjectType,
                                   KernelMode,
                                   Handle);
    ObDereferenceObject(KeyBody);
    return Status;
}

static
BOOLEAN
NTAPI
CmpUnlinkHiveFromMaster(IN PCMHIVE CmHive,
                        IN HCELL_INDEX Cell)
{
    PCELL_DATA CellData;
    HCELL_INDEX LinkCell;
    NTSTATUS Status;

    DPRINT("CmpUnlinkHiveFromMaster()\n");

    /* Get the cell data */
    CellData = HvGetCell(&CmHive->Hive, Cell);
    if (CellData == NULL)
        return FALSE;

    /* Get the link cell and release the current cell */
    LinkCell = CellData->u.KeyNode.Parent;
    HvReleaseCell(&CmHive->Hive, Cell);

    /* Remove the link cell from the master hive */
    CmpLockHiveFlusherExclusive(CmiVolatileHive);
    Status = CmpFreeKeyByCell((PHHIVE)CmiVolatileHive,
                              LinkCell,
                              TRUE);
    CmpUnlockHiveFlusher(CmiVolatileHive);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("CmpFreeKeyByCell() failed (Status 0x%08lx)\n", Status);
        return FALSE;
    }

    /* Remove the hive from the list */
    ExAcquirePushLockExclusive(&CmpHiveListHeadLock);
    RemoveEntryList(&CmHive->HiveList);
    ExReleasePushLock(&CmpHiveListHeadLock);

    return TRUE;
}

/* The number of key bodies of the key that have a handle open: a body whose last handle is closed stays on the
 * lists of the KCB until the object is deleted, which can be a moment later */
static
ULONG
CmpCountOpenKeyHandles(IN PCM_KEY_CONTROL_BLOCK Kcb)
{
    PLIST_ENTRY Entry;
    ULONG Count = 0, i;

    for (i = 0; i < RTL_NUMBER_OF(Kcb->KeyBodyArray); i++)
    {
        if (Kcb->KeyBodyArray[i] != NULL &&
            OBJECT_TO_OBJECT_HEADER((PCM_KEY_BODY)Kcb->KeyBodyArray[i])->HandleCount != 0)
            Count++;
    }
    for (Entry = Kcb->KeyBodyListHead.Flink; Entry != &Kcb->KeyBodyListHead; Entry = Entry->Flink)
    {
        PCM_KEY_BODY KeyBody = CONTAINING_RECORD(Entry, CM_KEY_BODY, KeyBodyList);

        if (OBJECT_TO_OBJECT_HEADER(KeyBody)->HandleCount != 0)
            Count++;
    }
    return Count;
}

NTSTATUS
NTAPI
CmUnloadKey(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _In_ ULONG Flags)
{
    PHHIVE Hive;
    PCMHIVE CmHive;
    HCELL_INDEX Cell;
    PVOID UnloadNote;

    DPRINT("CmUnloadKey(%p, %lx)\n", Kcb, Flags);

    /* Ensure the registry is locked exclusively for the calling thread */
    CMP_ASSERT_EXCLUSIVE_REGISTRY_LOCK();

    /* Get the hive */
    Hive = Kcb->KeyHive;
    Cell = Kcb->KeyCell;
    CmHive = (PCMHIVE)Hive;

    /* Fail if the key is not a hive root key */
    if (Cell != Hive->BaseBlock->RootCell)
    {
        DPRINT1("Key is not a hive root key!\n");
        return STATUS_INVALID_PARAMETER;
    }

    /* Fail if we try to unload the master hive */
    if (CmHive == CmiVolatileHive)
    {
        DPRINT1("Do not try to unload the master hive!\n");
        return STATUS_INVALID_PARAMETER;
    }

    /* A volatile hive made by a whole hive restore is not unloaded (ACCESS_DENIED, as measured on Windows) */
    if (Hive->HiveFlags & HIVE_VOLATILE)
    {
        DPRINT1("Do not try to unload a volatile hive!\n");
        return STATUS_ACCESS_DENIED;
    }

    /* Mark this hive as being unloaded */
    Hive->HiveFlags |= HIVE_IS_UNLOADING;

    /* Search for any opened keys in this hive, and take an appropriate action */
    if (Kcb->RefCount > 1)
    {
        if (Flags != REG_FORCE_UNLOAD)
        {
            if (CmpEnumerateOpenSubKeys(Kcb, TRUE, FALSE) != 0)
            {
                /* There are open subkeys but we don't force hive unloading, fail */
                Hive->HiveFlags &= ~HIVE_IS_UNLOADING;
                return STATUS_CANNOT_DELETE;
            }
        }
        else
        {
            if (CmpEnumerateOpenSubKeys(Kcb, TRUE, TRUE) != 0)
            {
                /* There are open subkeys that we cannot force to unload, fail */
                Hive->HiveFlags &= ~HIVE_IS_UNLOADING;
                return STATUS_CANNOT_DELETE;
            }
        }
    }

    /*
     * A handle that is open on the hive root itself also keeps the hive loaded (STATUS_CANNOT_DELETE, as
     * measured on Windows Server 2022); the key body that keeps the linked hive alive has no handle and is
     * not one. A forced unload takes the handles with the hive.
     */
    if (Flags != REG_FORCE_UNLOAD && CmpCountOpenKeyHandles(Kcb) != 0)
    {
        Hive->HiveFlags &= ~HIVE_IS_UNLOADING;
        return STATUS_CANNOT_DELETE;
    }

    /* Set the loading flag */
    CmHive->HiveIsLoading = TRUE;

    /* Flush the hive */
    CmFlushKey(Kcb, TRUE);

    /* A checked user hive: its record takes the time stamp the file ends with (applied below, unlocked) */
    UnloadNote = CmpAclUserHiveUnloading(CmHive, Kcb);

    /* Unlink the hive from the master hive */
    if (!CmpUnlinkHiveFromMaster(CmHive, Cell))
    {
        DPRINT("CmpUnlinkHiveFromMaster() failed!\n");

        /* Remove the unloading flag */
        Hive->HiveFlags &= ~HIVE_IS_UNLOADING;

        /* Reset the loading flag */
        CmHive->HiveIsLoading = FALSE;

        /* Not unloaded: the record stays as it is */
        CmpAclUserHiveUnloaded(UnloadNote, FALSE);

        /* Return failure */
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Flush any notifications if we force hive unloading */
    if (Flags == REG_FORCE_UNLOAD)
        CmpFlushNotifiesOnKeyBodyList(Kcb, TRUE); // Lock is already held

    /* The parent's node forgets its longest subkey name once its last subkey is gone: so does its KCB */
    if (Kcb->ParentKcb)
    {
        PCM_KEY_NODE ParentNode = (PCM_KEY_NODE)HvGetCell(Kcb->ParentKcb->KeyHive, Kcb->ParentKcb->KeyCell);

        if (ParentNode)
        {
            Kcb->ParentKcb->KcbMaxNameLen = (USHORT)ParentNode->MaxNameLen;
            HvReleaseCell(Kcb->ParentKcb->KeyHive, Kcb->ParentKcb->KeyCell);
        }
    }

    /* Clean up information we have on the subkey */
    CmpCleanUpSubKeyInfo(Kcb->ParentKcb);

    /* Set the KCB in delete mode and remove it */
    Kcb->Delete = TRUE;
    CmpRemoveKeyControlBlock(Kcb);

    /* Release the hive loading lock */
    ExReleasePushLockExclusive(&CmpLoadHiveLock);

    /* Release hive lock */
    CmpUnlockRegistry();

    /* The record of a checked user hive (registry operations: no registry lock held any more) */
    CmpAclUserHiveUnloaded(UnloadNote, TRUE);

    /* Drop the reference that CmpLinkHiveToMaster() keeps on the root key, which frees the key body and the (deleted) KCB */
    if (CmHive->RootKeyBody)
    {
        ObDereferenceObject(CmHive->RootKeyBody);
        CmHive->RootKeyBody = NULL;
    }

    /* Remove the hive from the hive file list */
    CmpRemoveFromHiveFileList(CmHive);

    /* Close file handles */
    CmpCloseHiveFiles(CmHive);

/**
 ** NOTE:
 ** The following code is mostly equivalent to what we "call" CmpDestroyHive()
 **/
    /* Destroy the security descriptor cache */
    CmpDestroySecurityCache(CmHive);

    /* Destroy the view list */
    CmpDestroyHiveViewList(CmHive);

    /* Delete the flusher lock */
    ExDeleteResourceLite(CmHive->FlusherLock);
    ExFreePoolWithTag(CmHive->FlusherLock, TAG_CMHIVE);

    /* Delete the view lock */
    ExFreePoolWithTag(CmHive->ViewLock, TAG_CMHIVE);

    /* Free the duplicated hive file name */
    if (CmHive->FileFullPath.Buffer)
        ExFreePoolWithTag(CmHive->FileFullPath.Buffer, TAG_CM);

    /* Free the name an application hive was loaded by */
    if (CmHive->FileUserName.Buffer)
        ExFreePoolWithTag(CmHive->FileUserName.Buffer, TAG_CM);

    /* Free the hive storage */
    HvFree(Hive);

    /* Free the hive */
    CmpFree(CmHive, TAG_CM);

    return STATUS_SUCCESS;
}

ULONG
NTAPI
CmpEnumerateOpenSubKeys(
    _In_ PCM_KEY_CONTROL_BLOCK RootKcb,
    _In_ BOOLEAN RemoveEmptyCacheEntries,
    _In_ BOOLEAN DereferenceOpenedEntries)
{
    PCM_KEY_HASH Entry;
    PCM_KEY_CONTROL_BLOCK CachedKcb;
    PCM_KEY_CONTROL_BLOCK ParentKcb;
    ULONG ParentKeyCount;
    ULONG i, j;
    ULONG SubKeys;
    BOOLEAN RemovedEmpty;

    DPRINT("CmpEnumerateOpenSubKeys() called\n");

    /* Ensure the registry is locked exclusively for the calling thread */
    CMP_ASSERT_EXCLUSIVE_REGISTRY_LOCK();

    /* A key whose last reference was released while the registry was not locked exclusively keeps
     * it until a timer drops it (5 s later). Such a key is not open: drop those references now. */
    CmpFlushDelayDerefKCBs();

    /* The root key is the only referenced key. There are no referenced sub keys. */
    if (RootKcb->RefCount == 1)
    {
        DPRINT("Open sub keys: 0\n");
        return 0;
    }

Rescan:
    SubKeys = 0;
    RemovedEmpty = FALSE;

    /* Enumerate all hash lists */
    for (i = 0; i < CmpHashTableSize; i++)
    {
        /* Get the first cache entry */
        Entry = CmpCacheTable[i].Entry;

        /* Enumerate all cache entries */
        while (Entry)
        {
            /* Get the KCB of the current cache entry */
            CachedKcb = CONTAINING_RECORD(Entry, CM_KEY_CONTROL_BLOCK, KeyHash);

            /* Check keys only that are subkeys to our root key */
            if (CachedKcb->TotalLevels > RootKcb->TotalLevels)
            {
                /* Calculate the number of parent keys to the root key */
                ParentKeyCount = CachedKcb->TotalLevels - RootKcb->TotalLevels;

                /* Find a parent key that could be the root key */
                ParentKcb = CachedKcb;
                for (j = 0; j < ParentKeyCount; j++)
                {
                    ParentKcb = ParentKcb->ParentKcb;
                }

                /* Check whether the parent is the root key */
                if (ParentKcb == RootKcb)
                {
                    DPRINT("Found a sub key, RefCount = %u\n", CachedKcb->RefCount);

                    if (CachedKcb->RefCount > 0)
                    {
                        DPRINT("Found a sub key pointing to '%.*s', RefCount = %u\n",
                               CachedKcb->NameBlock->NameLength, CachedKcb->NameBlock->Name,
                               CachedKcb->RefCount);

                        /* If we dereference opened KCBs, don't touch read-only keys */
                        if (DereferenceOpenedEntries &&
                            !(CachedKcb->ExtFlags & CM_KCB_READ_ONLY_KEY))
                        {
                            /* Flush any notifications */
                            CmpFlushNotifiesOnKeyBodyList(CachedKcb, TRUE); // Lock is already held

                            /* Clean up information we have on the subkey */
                            CmpCleanUpSubKeyInfo(CachedKcb->ParentKcb);

                            /* Get and cache the next cache entry */
                            // Entry = Entry->NextHash;
                            Entry = CachedKcb->NextHash;

                            /* Set the KCB in delete mode and remove it */
                            CachedKcb->Delete = TRUE;
                            CmpRemoveKeyControlBlock(CachedKcb);

                            /* Clear the cell */
                            CachedKcb->KeyCell = HCELL_NIL;

                            /* Restart with the next cache entry */
                            continue;
                        }
                        /* Else, the key cannot be dereferenced, and we count it as in use */

                        /* Count the current hash entry if it is in use */
                        SubKeys++;
                    }
                    else if ((CachedKcb->RefCount == 0) && RemoveEmptyCacheEntries)
                    {
                        /* Remove the current key from the delayed close list */
                        CmpRemoveFromDelayedClose(CachedKcb);

                        /* Remove the current cache entry */
                        CmpCleanUpKcbCacheWithLock(CachedKcb, TRUE);
                        RemovedEmpty = TRUE;

                        /* Restart, because the hash list has changed */
                        Entry = CmpCacheTable[i].Entry;
                        continue;
                    }
                }
            }

            /* Get the next cache entry */
            Entry = Entry->NextHash;
        }
    }

    /* Removing a cached key without handles releases its reference on its parent. A parent that
     * the scan counted before it reached that child (a different hash bucket) is no longer
     * referenced then, only by its delayed close: count again until a scan removes nothing. */
    if ((SubKeys > 0) && RemovedEmpty)
        goto Rescan;

    if (SubKeys > 0)
        DPRINT1("Open sub keys: %u\n", SubKeys);

    return SubKeys;
}

/* An open key that is a sub key of the root key, as the snapshot below collects them */
typedef struct _CMP_OPEN_SUBKEY
{
    HANDLE ProcessId;
    PUNICODE_STRING Name;
} CMP_OPEN_SUBKEY, *PCMP_OPEN_SUBKEY;

/* Visit the key bodies of the sub keys of RootKcb. With Out == NULL the bodies are counted; otherwise
 * at most Max of them are recorded (process and a newly allocated full name; a body whose key is
 * deleted, or whose name cannot be built, is left out). Returns the number counted or recorded.
 * The registry is locked exclusively, so no key is opened or closed meanwhile. */
static
ULONG
CmpWalkOpenSubKeyBodies(
    _In_ PCM_KEY_CONTROL_BLOCK RootKcb,
    _Out_writes_opt_(Max) PCMP_OPEN_SUBKEY Out,
    _In_ ULONG Max)
{
    PCM_KEY_HASH Entry;
    PCM_KEY_CONTROL_BLOCK Kcb, ParentKcb;
    PCM_KEY_BODY Body;
    PLIST_ENTRY ListEntry = NULL;
    ULONG i, j, k, Found = 0;

    CMP_ASSERT_EXCLUSIVE_REGISTRY_LOCK();

    for (i = 0; i < CmpHashTableSize; i++)
    {
        for (Entry = CmpCacheTable[i].Entry; Entry; Entry = Entry->NextHash)
        {
            Kcb = CONTAINING_RECORD(Entry, CM_KEY_CONTROL_BLOCK, KeyHash);

            /* Only keys below the root key; the root itself is not a sub key */
            if (Kcb->TotalLevels <= RootKcb->TotalLevels)
                continue;
            ParentKcb = Kcb;
            for (j = 0; j < Kcb->TotalLevels - RootKcb->TotalLevels; j++)
                ParentKcb = ParentKcb->ParentKcb;
            if (ParentKcb != RootKcb)
                continue;

            /* Deleted keys and cache entries nobody holds have no name to give */
            if (Kcb->Delete || (Kcb->KeyCell == HCELL_NIL) || (Kcb->RefCount == 0))
                continue;

            /* The first bodies are in the array, the rest in the list */
            for (k = 0; ; k++)
            {
                if (k < RTL_NUMBER_OF(Kcb->KeyBodyArray))
                {
                    Body = Kcb->KeyBodyArray[k];
                    if (!Body)
                        continue;
                }
                else
                {
                    if (k == RTL_NUMBER_OF(Kcb->KeyBodyArray))
                        ListEntry = Kcb->KeyBodyListHead.Flink;
                    if (ListEntry == &Kcb->KeyBodyListHead)
                        break;
                    Body = CONTAINING_RECORD(ListEntry, CM_KEY_BODY, KeyBodyList);
                    ListEntry = ListEntry->Flink;
                }

                if (!Out)
                {
                    Found++;
                    continue;
                }
                if (Found >= Max)
                    return Found;
                Out[Found].Name = CmpConstructName(Kcb);
                if (!Out[Found].Name)
                    continue;
                Out[Found].ProcessId = Body->ProcessID;
                Found++;
            }
        }
    }
    return Found;
}

/* Build a snapshot of the keys that are open below the hive root RootKcb, in the layout of
 * CM_OPEN_SUBKEYS_INFO. The name pointers of the entries hold the offset of the name inside the
 * snapshot; the caller turns them into addresses of the buffer it copies the snapshot to. The
 * registry must be locked exclusively. The caller frees the snapshot with TAG_CM. */
NTSTATUS
NTAPI
CmpSnapshotOpenSubKeys(
    _In_ PCM_KEY_CONTROL_BLOCK RootKcb,
    _Out_ PCM_OPEN_SUBKEYS_INFO *Snapshot,
    _Out_ PULONG SnapshotSize)
{
    PCMP_OPEN_SUBKEY Open = NULL;
    PCM_OPEN_SUBKEYS_INFO Info;
    ULONG Count, Found, i, Offset;
    ULONG64 Size;

    *Snapshot = NULL;
    *SnapshotSize = 0;

    Count = CmpWalkOpenSubKeyBodies(RootKcb, NULL, 0);
    if (Count)
    {
        Open = ExAllocatePoolWithTag(PagedPool, (SIZE_T)Count * sizeof(*Open), TAG_CM);
        if (!Open)
            return STATUS_INSUFFICIENT_RESOURCES;
        RtlZeroMemory(Open, (SIZE_T)Count * sizeof(*Open));
    }
    Found = Count ? CmpWalkOpenSubKeyBodies(RootKcb, Open, Count) : 0;

    Size = FIELD_OFFSET(CM_OPEN_SUBKEYS_INFO, KeyArray) + (ULONG64)Found * sizeof(CM_OPEN_SUBKEY_PID);
    for (i = 0; i < Found; i++)
        Size += Open[i].Name->Length;
    if (Size > MAXLONG)
        Info = NULL;
    else
        Info = ExAllocatePoolWithTag(PagedPool, (SIZE_T)Size, TAG_CM);
    if (Info)
    {
        RtlZeroMemory(Info, (SIZE_T)Size);
        Info->Count = Found;
        Offset = FIELD_OFFSET(CM_OPEN_SUBKEYS_INFO, KeyArray) + Found * sizeof(CM_OPEN_SUBKEY_PID);
        for (i = 0; i < Found; i++)
        {
            Info->KeyArray[i].ProcessId = Open[i].ProcessId;
            Info->KeyArray[i].KeyName.Length = Open[i].Name->Length;
            Info->KeyArray[i].KeyName.MaximumLength = Open[i].Name->Length;
            Info->KeyArray[i].KeyName.Buffer = (PWSTR)(ULONG_PTR)Offset;
            RtlCopyMemory((PUCHAR)Info + Offset, Open[i].Name->Buffer, Open[i].Name->Length);
            Offset += Open[i].Name->Length;
        }
    }

    for (i = 0; i < Found; i++)
        ExFreePoolWithTag(Open[i].Name, TAG_CM);
    if (Open)
        ExFreePoolWithTag(Open, TAG_CM);
    if (!Info)
        return STATUS_INSUFFICIENT_RESOURCES;

    *Snapshot = Info;
    *SnapshotSize = (ULONG)Size;
    return STATUS_SUCCESS;
}

static VOID CmpRestoreFreeDetached(IN PHHIVE Hive, IN HCELL_INDEX Cell);

/* Copies one key without its subkeys (its node, class, descriptor and values); the copy has no subkeys yet */
static
NTSTATUS
CmpCopyKeyNode(IN PHHIVE SourceHive,
               IN HCELL_INDEX SrcKeyCell,
               IN PHHIVE DestinationHive,
               IN HCELL_INDEX Parent,
               IN HSTORAGE_TYPE StorageType,
               OUT PHCELL_INDEX DestKeyCell)
{
    NTSTATUS Status;
    PCM_KEY_NODE SrcNode;
    PCM_KEY_NODE DestNode = NULL;
    HCELL_INDEX NewKeyCell = HCELL_NIL;
    HCELL_INDEX NewClassCell = HCELL_NIL, NewSecCell = HCELL_NIL;

    PAGED_CODE();

    DPRINT("CmpCopyKeyNode(0x%08X, 0x%08X, 0x%08X, 0x%08X, 0x%08X)\n",
           SourceHive,
           SrcKeyCell,
           DestinationHive,
           Parent,
           StorageType);

    /* Get the source cell node */
    SrcNode = (PCM_KEY_NODE)HvGetCell(SourceHive, SrcKeyCell);
    ASSERT(SrcNode);

    /* Sanity check */
    ASSERT(SrcNode->Signature == CM_KEY_NODE_SIGNATURE);

    /* Create a simple copy of the source key */
    NewKeyCell = CmpCopyCell(SourceHive,
                             SrcKeyCell,
                             DestinationHive,
                             StorageType);
    if (NewKeyCell == HCELL_NIL)
    {
        /* Not enough storage space */
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    /* Get the destination cell node */
    DestNode = (PCM_KEY_NODE)HvGetCell(DestinationHive, NewKeyCell);
    ASSERT(DestNode);

    /* Set the parent and copy the flags */
    DestNode->Parent = Parent;
    DestNode->Flags  = (SrcNode->Flags & (KEY_COMP_NAME | KEY_SYM_LINK)); // Keep only the permanent flags (a link stays a link)
    if (Parent == HCELL_NIL)
    {
        /* This is the new root node */
        DestNode->Flags |= KEY_HIVE_ENTRY | KEY_NO_DELETE;
    }

    /* Copy the class cell */
    if (SrcNode->ClassLength > 0)
    {
        NewClassCell = CmpCopyCell(SourceHive,
                                   SrcNode->Class,
                                   DestinationHive,
                                   StorageType);
        if (NewClassCell == HCELL_NIL)
        {
            /* Not enough storage space */
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Cleanup;
        }

        DestNode->Class = NewClassCell;
        DestNode->ClassLength = SrcNode->ClassLength;
    }
    else
    {
        DestNode->Class = HCELL_NIL;
        DestNode->ClassLength = 0;
    }

    /*
     * The descriptor: a reference to an 'sk' cell of the destination hive with
     * the same bytes, shared with the keys copied before that have it (one
     * cell per distinct descriptor, ReferenceCount = the keys that name it,
     * linked in the destination's ring). A source cell that is not sound is
     * not copied: the key then has no stored descriptor.
     */
    if (SrcNode->Security != HCELL_NIL)
    {
        Status = CmpCopyKeySecurityCell(SourceHive,
                                        SrcNode->Security,
                                        DestinationHive,
                                        StorageType,
                                        &NewSecCell);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }
    DestNode->Security = NewSecCell;

    /* Copy the value list */
    Status = CmpCopyKeyValueList(SourceHive,
                                 &SrcNode->ValueList,
                                 DestinationHive,
                                 &DestNode->ValueList,
                                 StorageType);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    /* Clear the invalid subkey index: the subkeys are linked as they are copied */
    DestNode->SubKeyCounts[Stable] = DestNode->SubKeyCounts[Volatile] = 0;
    DestNode->SubKeyLists[Stable] = DestNode->SubKeyLists[Volatile] = HCELL_NIL;

    /* Set success */
    Status = STATUS_SUCCESS;

Cleanup:

    /* Release the cells */
    if (DestNode) HvReleaseCell(DestinationHive, NewKeyCell);
    if (SrcNode) HvReleaseCell(SourceHive, SrcKeyCell);

    /* Cleanup allocated cells in case of failure */
    if (!NT_SUCCESS(Status))
    {
        if (NewSecCell != HCELL_NIL)
            CmpReleaseSecurityCell(DestinationHive, NewSecCell);

        if (NewClassCell != HCELL_NIL)
            HvFreeCell(DestinationHive, NewClassCell);

        if (NewKeyCell != HCELL_NIL)
            HvFreeCell(DestinationHive, NewKeyCell);

        NewKeyCell = HCELL_NIL;
    }

    /* Set the cell index if requested and return status */
    if (DestKeyCell) *DestKeyCell = NewKeyCell;
    return Status;
}

/* One level of a tree copy: a source key, its copy, and the next of its subkeys to copy */
typedef struct _CMP_COPY_LEVEL
{
    HCELL_INDEX SrcCell;
    HCELL_INDEX DestCell;
    ULONG Index;
    ULONG Count;
} CMP_COPY_LEVEL, *PCMP_COPY_LEVEL;

/* The subkeys of a source key that are copied (the stable ones come first in the index order) */
static
BOOLEAN
CmpCopyLevelInit(IN PHHIVE SourceHive,
                 IN HCELL_INDEX SrcCell,
                 IN HCELL_INDEX DestCell,
                 IN BOOLEAN SkipVolatile,
                 OUT PCMP_COPY_LEVEL Level)
{
    PCM_KEY_NODE SrcNode = (PCM_KEY_NODE)HvGetCell(SourceHive, SrcCell);

    if (!SrcNode)
        return FALSE;
    Level->SrcCell = SrcCell;
    Level->DestCell = DestCell;
    Level->Index = 0;
    Level->Count = SrcNode->SubKeyCounts[Stable] + (SkipVolatile ? 0 : SrcNode->SubKeyCounts[Volatile]);
    HvReleaseCell(SourceHive, SrcCell);
    return TRUE;
}

/*
 * Copies a key and the tree below it. The tree is walked with a stack of levels in pool, not by recursion: a hive
 * file may hold a tree as deep as the hive check allows (512 levels) and a live tree may be deeper, far more than
 * the kernel stack has room for frames of a recursive copy (an amd64 frame took 176 bytes of the 24 KB stack).
 * Each copied subkey is linked to the copy of its parent at once; on a failure the whole copy, which is not linked
 * to Parent yet, is freed again.
 */
static
NTSTATUS
CmpDeepCopyKeyInternal(IN PHHIVE SourceHive,
                       IN HCELL_INDEX SrcKeyCell,
                       IN PHHIVE DestinationHive,
                       IN HCELL_INDEX Parent,
                       IN HSTORAGE_TYPE StorageType,
                       IN BOOLEAN SkipVolatile,
                       OUT PHCELL_INDEX DestKeyCell OPTIONAL)
{
    NTSTATUS Status;
    HCELL_INDEX NewKeyCell = HCELL_NIL, SubKey, NewSubKey;
    PCMP_COPY_LEVEL Levels = NULL, Bigger;
    PCM_KEY_NODE SrcNode;
    ULONG Depth = 0, MaxDepth = 16;

    PAGED_CODE();

    Status = CmpCopyKeyNode(SourceHive, SrcKeyCell, DestinationHive, Parent, StorageType, &NewKeyCell);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Levels = ExAllocatePoolWithTag(PagedPool, MaxDepth * sizeof(CMP_COPY_LEVEL), TAG_CM);
    if (!Levels)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }
    if (!CmpCopyLevelInit(SourceHive, SrcKeyCell, NewKeyCell, SkipVolatile, &Levels[0]))
    {
        Status = STATUS_REGISTRY_CORRUPT;
        goto Quit;
    }
    Depth = 1;

    while (Depth)
    {
        PCMP_COPY_LEVEL Level = &Levels[Depth - 1];

        /* All the subkeys of this level are copied: back to its parent */
        if (Level->Index >= Level->Count)
        {
            Depth--;
            continue;
        }

        SrcNode = (PCM_KEY_NODE)HvGetCell(SourceHive, Level->SrcCell);
        if (!SrcNode)
        {
            Status = STATUS_REGISTRY_CORRUPT;
            break;
        }
        SubKey = CmpFindSubKeyByNumber(SourceHive, SrcNode, Level->Index);
        HvReleaseCell(SourceHive, Level->SrcCell);
        if (SubKey == HCELL_NIL)
        {
            Status = STATUS_REGISTRY_CORRUPT;
            break;
        }
        Level->Index++;

        /* The subkey itself, linked to the copy of its parent */
        Status = CmpCopyKeyNode(SourceHive, SubKey, DestinationHive, Level->DestCell, StorageType, &NewSubKey);
        if (!NT_SUCCESS(Status))
            break;
        if (!CmpAddSubKey(DestinationHive, Level->DestCell, NewSubKey))
        {
            /* It has no subkeys yet */
            CmpFreeKeyByCell(DestinationHive, NewSubKey, FALSE);
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        /* Then its own subkeys, one level down */
        if (Depth == MaxDepth)
        {
            Bigger = ExAllocatePoolWithTag(PagedPool, 2 * MaxDepth * sizeof(CMP_COPY_LEVEL), TAG_CM);
            if (!Bigger)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            RtlCopyMemory(Bigger, Levels, MaxDepth * sizeof(CMP_COPY_LEVEL));
            ExFreePoolWithTag(Levels, TAG_CM);
            Levels = Bigger;
            MaxDepth *= 2;
        }
        if (!CmpCopyLevelInit(SourceHive, SubKey, NewSubKey, SkipVolatile, &Levels[Depth]))
        {
            Status = STATUS_REGISTRY_CORRUPT;
            break;
        }
        Depth++;
    }

Quit:
    if (Levels)
        ExFreePoolWithTag(Levels, TAG_CM);
    if (!NT_SUCCESS(Status) && (NewKeyCell != HCELL_NIL))
    {
        /* The copy is not linked to Parent: all of it goes */
        CmpRestoreFreeDetached(DestinationHive, NewKeyCell);
        NewKeyCell = HCELL_NIL;
    }
    if (DestKeyCell) *DestKeyCell = NewKeyCell;
    return Status;
}

NTSTATUS
NTAPI
CmpDeepCopyKey(IN PHHIVE SourceHive,
               IN HCELL_INDEX SrcKeyCell,
               IN PHHIVE DestinationHive,
               IN HSTORAGE_TYPE StorageType,
               OUT PHCELL_INDEX DestKeyCell OPTIONAL)
{
    /* Call the internal function */
    return CmpDeepCopyKeyInternal(SourceHive,
                                  SrcKeyCell,
                                  DestinationHive,
                                  HCELL_NIL,
                                  StorageType,
                                  FALSE,
                                  DestKeyCell);
}

NTSTATUS
NTAPI
CmSaveKey(IN PCM_KEY_CONTROL_BLOCK Kcb,
          IN HANDLE FileHandle,
          IN ULONG Flags)
{
#if DBG
    CM_CHECK_REGISTRY_STATUS CheckStatus;
    PCMHIVE HiveToValidate = NULL;
#endif
    NTSTATUS Status = STATUS_SUCCESS;
    PCMHIVE KeyHive = NULL;
    PAGED_CODE();

    DPRINT("CmSaveKey(0x%08X, 0x%08X, %lu)\n", Kcb, FileHandle, Flags);

    /* Lock the registry and KCB */
    CmpLockRegistry();
    CmpAcquireKcbLockShared(Kcb);

#if DBG
    /* Get the hive for validation */
    HiveToValidate = (PCMHIVE)Kcb->KeyHive;
#endif

    if (Kcb->Delete)
    {
        /* The source key has been deleted, do nothing */
        Status = STATUS_KEY_DELETED;
        goto Cleanup;
    }

    if (Kcb->KeyHive == &CmiVolatileHive->Hive)
    {
        /* Keys that are directly in the master hive can't be saved */
        Status = STATUS_ACCESS_DENIED;
        goto Cleanup;
    }

    /* Create a new hive that will hold the key */
    Status = CmpInitializeHive(&KeyHive,
                               HINIT_CREATE,
                               HIVE_VOLATILE,
                               HFILE_TYPE_PRIMARY,
                               NULL,
                               NULL,
                               NULL,
                               NULL,
                               NULL,
                               NULL,
                               CM_CHECK_REGISTRY_DONT_PURGE_VOLATILES);
    if (!NT_SUCCESS(Status)) goto Cleanup;

    /* REG_LATEST_FORMAT: a hive of format 1.5 (big data, hash leaves), as Windows writes it; the standard format stays 1.3 */
    if (Flags == REG_LATEST_FORMAT)
    {
        KeyHive->Hive.Version = HSYS_WHISTLER;
        KeyHive->Hive.BaseBlock->Minor = HSYS_WHISTLER;
    }

    /*
     * The copy reads every key and value below this one without their KCB
     * locks, and a writer of any of them holds only its own KCB lock and the
     * flusher lock of the hive shared: hold that lock exclusively while the
     * hive is read (as NtFlushKey does), so that no value is read while it
     * changes (a data length and a data cell of two different writes, a big
     * data chain being freed).
     */
    CmpLockHiveFlusherExclusive((PCMHIVE)Kcb->KeyHive);

#if DBG
    /* Make sure this control block has a sane hive */
    CheckStatus = CmpCheckLiveHive(HiveToValidate);
    ASSERT(CM_CHECK_REGISTRY_SUCCESS(CheckStatus));
#endif

    /*
     * Copy the key recursively into the new hive: the stable subkeys only,
     * a saved hive is what a hive file holds and a volatile key (such as the
     * CurrentControlSet link of the SYSTEM hive) is not stored in one.
     */
    Status = CmpDeepCopyKeyInternal(Kcb->KeyHive,
                                    Kcb->KeyCell,
                                    &KeyHive->Hive,
                                    HCELL_NIL,
                                    Stable,
                                    TRUE,
                                    &KeyHive->Hive.BaseBlock->RootCell);
    CmpUnlockHiveFlusher((PCMHIVE)Kcb->KeyHive);
    if (!NT_SUCCESS(Status)) goto Cleanup;

    /* Set the primary handle of the hive */
    KeyHive->FileHandles[HFILE_TYPE_PRIMARY] = FileHandle;

    /* Dump the hive into the file */
    if (!HvWriteHive(&KeyHive->Hive))
    {
        Status = STATUS_REGISTRY_IO_FAILED;
    }

Cleanup:

    /* Free the hive */
    if (KeyHive) CmpDestroyHive(KeyHive);

#if DBG
    if (NT_SUCCESS(Status))
    {
        /* Before we say goodbye, make sure the hive is still OK */
        CmpLockHiveFlusherExclusive(HiveToValidate);
        CheckStatus = CmpCheckLiveHive(HiveToValidate);
        CmpUnlockHiveFlusher(HiveToValidate);
        ASSERT(CM_CHECK_REGISTRY_SUCCESS(CheckStatus));
    }
#endif

    /* Release the locks */
    CmpReleaseKcbLock(Kcb);
    CmpUnlockRegistry();

    return Status;
}

/* The name of a key or value cell as a counted Unicode string (compressed names are widened). Free with CmpFree. */
static
NTSTATUS
CmpMergeCellName(IN BOOLEAN Compressed,
                 IN PVOID Name,
                 IN ULONG Length,
                 OUT PUNICODE_STRING Result)
{
    ULONG Chars = Compressed ? Length : Length / sizeof(WCHAR);
    PWCHAR Buffer = CmpAllocate((Chars ? Chars : 1) * sizeof(WCHAR), TRUE, TAG_CM);

    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Compressed)
        CmpCopyCompressedName(Buffer, Chars * sizeof(WCHAR), Name, Length);
    else
        RtlCopyMemory(Buffer, Name, Chars * sizeof(WCHAR));

    Result->Buffer = Buffer;
    Result->Length = Result->MaximumLength = (USHORT)(Chars * sizeof(WCHAR));
    return STATUS_SUCCESS;
}

/*
 * Adds the values of a source key to a destination key: a value of a name the destination already has (compared
 * without case) stays as it is, any other value is appended in the source's order.
 */
static
NTSTATUS
CmpMergeKeyValues(IN PHHIVE SourceHive,
                  IN PCM_KEY_NODE SrcNode,
                  IN PHHIVE DestinationHive,
                  IN PCM_KEY_NODE DestNode,
                  IN HSTORAGE_TYPE StorageType)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PCELL_DATA SrcList;
    PCM_KEY_VALUE SrcValue;
    UNICODE_STRING Name;
    HCELL_INDEX OldValue, NewValue;
    ULONG Index, Position;

    if (SrcNode->ValueList.Count == 0)
        return STATUS_SUCCESS;

    SrcList = HvGetCell(SourceHive, SrcNode->ValueList.List);
    ASSERT(SrcList);

    for (Index = 0; Index < SrcNode->ValueList.Count; Index++)
    {
        SrcValue = (PCM_KEY_VALUE)HvGetCell(SourceHive, SrcList->u.KeyList[Index]);
        ASSERT(SrcValue);
        Status = CmpMergeCellName((SrcValue->Flags & VALUE_COMP_NAME) != 0,
                                  SrcValue->Name,
                                  SrcValue->NameLength,
                                  &Name);
        HvReleaseCell(SourceHive, SrcList->u.KeyList[Index]);
        if (!NT_SUCCESS(Status))
            break;

        OldValue = HCELL_NIL;
        Position = 0;
        if (!CmpFindNameInList(DestinationHive, &DestNode->ValueList, &Name, &Position, &OldValue))
            Status = STATUS_INSUFFICIENT_RESOURCES;
        CmpFree(Name.Buffer, TAG_CM);
        if (!NT_SUCCESS(Status))
            break;

        /* The destination's value wins */
        if (OldValue != HCELL_NIL)
            continue;

        NewValue = CmpCopyValue(SourceHive, SrcList->u.KeyList[Index], DestinationHive, StorageType);
        if (NewValue == HCELL_NIL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        Status = CmpAddValueToList(DestinationHive,
                                   NewValue,
                                   DestNode->ValueList.Count,
                                   StorageType,
                                   &DestNode->ValueList);
        if (!NT_SUCCESS(Status))
        {
            if (!CmpFreeValue(DestinationHive, NewValue))
                HvFreeCell(DestinationHive, NewValue);
            break;
        }
    }

    HvReleaseCell(SourceHive, SrcNode->ValueList.List);
    return Status;
}

/*
 * Merges the source key into the destination key that is already in DestinationHive: the destination's values
 * stay (the source adds the values of other names), subkeys of the same name are merged recursively, the others
 * are copied. Volatile subkeys of the source are left out, as they are in the result on Windows.
 */
static
NTSTATUS
CmpMergeKeyInternal(IN PHHIVE SourceHive,
                    IN HCELL_INDEX SrcKeyCell,
                    IN PHHIVE DestinationHive,
                    IN HCELL_INDEX DestKeyCell,
                    IN HSTORAGE_TYPE StorageType)
{
    NTSTATUS Status;
    PCM_KEY_NODE SrcNode, DestNode, SubNode;
    HCELL_INDEX SubKey, DestSubKey, NewSubKey;
    UNICODE_STRING Name;
    ULONG Index, SubKeyCount;

    PAGED_CODE();

    SrcNode = (PCM_KEY_NODE)HvGetCell(SourceHive, SrcKeyCell);
    ASSERT(SrcNode);
    DestNode = (PCM_KEY_NODE)HvGetCell(DestinationHive, DestKeyCell);
    ASSERT(DestNode);

    Status = CmpMergeKeyValues(SourceHive, SrcNode, DestinationHive, DestNode, StorageType);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    SubKeyCount = SrcNode->SubKeyCounts[Stable];
    for (Index = 0; Index < SubKeyCount; Index++)
    {
        SubKey = CmpFindSubKeyByNumber(SourceHive, SrcNode, Index);
        ASSERT(SubKey != HCELL_NIL);

        SubNode = (PCM_KEY_NODE)HvGetCell(SourceHive, SubKey);
        ASSERT(SubNode);
        Status = CmpMergeCellName((SubNode->Flags & KEY_COMP_NAME) != 0,
                                  SubNode->Name,
                                  SubNode->NameLength,
                                  &Name);
        HvReleaseCell(SourceHive, SubKey);
        if (!NT_SUCCESS(Status))
            goto Cleanup;

        DestSubKey = CmpFindSubKeyByName(DestinationHive, DestNode, &Name);
        CmpFree(Name.Buffer, TAG_CM);

        if (DestSubKey != HCELL_NIL)
        {
            /* FIXME: Danger!! Kernel stack exhaustion, as in CmpDeepCopyKeyInternal */
            Status = CmpMergeKeyInternal(SourceHive, SubKey, DestinationHive, DestSubKey, StorageType);
        }
        else
        {
            Status = CmpDeepCopyKeyInternal(SourceHive, SubKey, DestinationHive, DestKeyCell, StorageType, TRUE, &NewSubKey);
            if (NT_SUCCESS(Status) && !CmpAddSubKey(DestinationHive, DestKeyCell, NewSubKey))
            {
                HvFreeCell(DestinationHive, NewSubKey);
                Status = STATUS_INSUFFICIENT_RESOURCES;
            }
        }
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }

Cleanup:
    HvReleaseCell(DestinationHive, DestKeyCell);
    HvReleaseCell(SourceHive, SrcKeyCell);
    return Status;
}

NTSTATUS
NTAPI
CmSaveMergedKeys(IN PCM_KEY_CONTROL_BLOCK HighKcb,
                 IN PCM_KEY_CONTROL_BLOCK LowKcb,
                 IN HANDLE FileHandle)
{
#if DBG
    CM_CHECK_REGISTRY_STATUS CheckStatus;
    PCMHIVE LowHiveToValidate = NULL;
    PCMHIVE HighHiveToValidate = NULL;
#endif
    PCMHIVE KeyHive = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    DPRINT("CmSaveKey(%p, %p, %p)\n", HighKcb, LowKcb, FileHandle);

    /* Lock the registry and the KCBs */
    CmpLockRegistry();
    CmpAcquireTwoKcbLocksSharedByKey(HighKcb->ConvKey, LowKcb->ConvKey);

#if DBG
    /* Get the high and low hives for validation */
    HighHiveToValidate = (PCMHIVE)HighKcb->KeyHive;
    LowHiveToValidate = (PCMHIVE)LowKcb->KeyHive;
#endif

    if (LowKcb->Delete || HighKcb->Delete)
    {
        /* The source key has been deleted, do nothing */
        Status = STATUS_KEY_DELETED;
        goto done;
    }

    /* Windows refuses two keys of one hive (measured on Windows 10 22H2: siblings, ancestor and descendant in a user
     * hive, and two keys of the SOFTWARE hive, all STATUS_INVALID_PARAMETER) */
    if (HighKcb->KeyHive == LowKcb->KeyHive)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto done;
    }

#if DBG
    /* Make sure that both the high and low precedence hives are OK (each read with no writer in it, see below) */
    CmpLockHiveFlusherExclusive(HighHiveToValidate);
    CheckStatus = CmpCheckLiveHive(HighHiveToValidate);
    CmpUnlockHiveFlusher(HighHiveToValidate);
    ASSERT(CM_CHECK_REGISTRY_SUCCESS(CheckStatus));
    CmpLockHiveFlusherExclusive(LowHiveToValidate);
    CheckStatus = CmpCheckLiveHive(LowHiveToValidate);
    CmpUnlockHiveFlusher(LowHiveToValidate);
    ASSERT(CM_CHECK_REGISTRY_SUCCESS(CheckStatus));
#endif

    /* Create a new hive that will hold the key */
    Status = CmpInitializeHive(&KeyHive,
                               HINIT_CREATE,
                               HIVE_VOLATILE,
                               HFILE_TYPE_PRIMARY,
                               NULL,
                               NULL,
                               NULL,
                               NULL,
                               NULL,
                               NULL,
                               CM_CHECK_REGISTRY_DONT_PURGE_VOLATILES);
    if (!NT_SUCCESS(Status))
        goto done;

    /* Copy the high precedence key into the new hive without its volatile subkeys. Its values come first in the
     * result, in its order. The subtree is read without the KCB locks of its keys: the flusher lock of its hive,
     * which every writer of the hive holds shared, is held exclusively meanwhile (one hive at a time) */
    CmpLockHiveFlusherExclusive((PCMHIVE)HighKcb->KeyHive);
    Status = CmpDeepCopyKeyInternal(HighKcb->KeyHive,
                                    HighKcb->KeyCell,
                                    &KeyHive->Hive,
                                    HCELL_NIL,
                                    Stable,
                                    TRUE,
                                    &KeyHive->Hive.BaseBlock->RootCell);
    CmpUnlockHiveFlusher((PCMHIVE)HighKcb->KeyHive);
    if (!NT_SUCCESS(Status))
        goto done;

    /* Merge the low precedence key into the copy: it adds the values of other names (compared without case, the
     * high key's spelling stays) after those, and the subkeys the copy does not have; subkeys of both are merged */
    CmpLockHiveFlusherExclusive((PCMHIVE)LowKcb->KeyHive);
    Status = CmpMergeKeyInternal(LowKcb->KeyHive,
                                 LowKcb->KeyCell,
                                 &KeyHive->Hive,
                                 KeyHive->Hive.BaseBlock->RootCell,
                                 Stable);
    CmpUnlockHiveFlusher((PCMHIVE)LowKcb->KeyHive);
    if (!NT_SUCCESS(Status))
        goto done;

    /* Set the primary handle of the hive */
    KeyHive->FileHandles[HFILE_TYPE_PRIMARY] = FileHandle;

    /* Dump the hive into the file */
    if (!HvWriteHive(&KeyHive->Hive))
    {
        Status = STATUS_REGISTRY_IO_FAILED;
    }

done:
    /* Free the hive */
    if (KeyHive)
        CmpDestroyHive(KeyHive);

#if DBG
    if (NT_SUCCESS(Status))
    {
        /* Check those hives again before we say goodbye */
        CmpLockHiveFlusherExclusive(HighHiveToValidate);
        CheckStatus = CmpCheckLiveHive(HighHiveToValidate);
        CmpUnlockHiveFlusher(HighHiveToValidate);
        ASSERT(CM_CHECK_REGISTRY_SUCCESS(CheckStatus));
        CmpLockHiveFlusherExclusive(LowHiveToValidate);
        CheckStatus = CmpCheckLiveHive(LowHiveToValidate);
        CmpUnlockHiveFlusher(LowHiveToValidate);
        ASSERT(CM_CHECK_REGISTRY_SUCCESS(CheckStatus));
    }
#endif

    /* Release the locks */
    CmpReleaseTwoKcbLocksSharedByKey(HighKcb->ConvKey, LowKcb->ConvKey);
    CmpUnlockRegistry();

    return Status;
}

/*
 * Restoring a key from a hive file (NtRestoreKey), and replacing the file of a
 * hive (NtReplaceKey).
 *
 * The behaviour is that of Windows Server 2022 as measured on a scratch key and
 * scratch hives: the restore replaces everything of the target key (its values, its class, its
 * descriptor and all its subkeys) by what the root of the saved hive holds, and a restore with an
 * open handle below or on the key is refused with STATUS_CANNOT_DELETE unless REG_FORCE_RESTORE
 * is given (the handles are then dead, as after a delete).
 */

/* Loads the hive file of KmFile as a temporary, never written hive (it only has to be read) */
static
NTSTATUS
CmpOpenRestoreSource(IN HANDLE KmFile,
                     OUT PCMHIVE *SourceHive)
{
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_STANDARD_INFORMATION Info;
    NTSTATUS Status;

    *SourceHive = NULL;

    /* An empty file or a directory is not a hive file that can be read */
    Status = ZwQueryInformationFile(KmFile, &IoStatusBlock, &Info, sizeof(Info), FileStandardInformation);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Info.Directory || Info.EndOfFile.QuadPart == 0)
        return STATUS_REGISTRY_IO_FAILED;

    /* What has no 'regf' signature is not a registry file; one that has it but is shorter than a base block
     * and a first bin is a corrupt hive (as measured on Windows) */
    {
        UCHAR Signature[4];
        LARGE_INTEGER Offset;

        Offset.QuadPart = 0;
        Status = ZwReadFile(KmFile, NULL, NULL, NULL, &IoStatusBlock, Signature, sizeof(Signature), &Offset, NULL);
        if (!NT_SUCCESS(Status) || (IoStatusBlock.Information != sizeof(Signature)) ||
            (Signature[0] != 'r') || (Signature[1] != 'e') || (Signature[2] != 'g') || (Signature[3] != 'f'))
            return STATUS_NOT_REGISTRY_FILE;
        if (Info.EndOfFile.QuadPart < HBLOCK_SIZE + HBLOCK_SIZE)
            return STATUS_REGISTRY_CORRUPT;
    }

    return CmpInitializeHive(SourceHive,
                             HINIT_FILE,
                             HIVE_NOLAZYFLUSH,
                             HFILE_TYPE_PRIMARY,
                             NULL,
                             KmFile,
                             NULL,
                             NULL,
                             NULL,
                             NULL,
                             CM_CHECK_REGISTRY_PURGE_VOLATILES);
}

/* Frees the temporary hive again; the file handle is the caller's */
static
VOID
CmpCloseRestoreSource(IN PCMHIVE SourceHive)
{
    CmpDestroyHive(SourceHive);
}

/* Frees all the subkeys of Cell (not Cell itself), deepest first. */
static
NTSTATUS
CmpRestoreFreeSubKeys(IN PHHIVE Hive,
                      IN HCELL_INDEX Cell)
{
    HCELL_INDEX Current, Child;
    PCM_KEY_NODE Node;
    NTSTATUS Status;

    for (;;)
    {
        Current = Cell;
        for (;;)
        {
            Node = (PCM_KEY_NODE)HvGetCell(Hive, Current);
            if (!Node)
                return STATUS_REGISTRY_CORRUPT;
            if (!(Node->SubKeyCounts[Stable] + Node->SubKeyCounts[Volatile]))
            {
                HvReleaseCell(Hive, Current);
                break;
            }
            Child = CmpFindSubKeyByNumber(Hive, Node, 0);
            HvReleaseCell(Hive, Current);
            if (Child == HCELL_NIL)
                return STATUS_REGISTRY_CORRUPT;
            Current = Child;
        }

        /* Cell has no subkeys left */
        if (Current == Cell)
            return STATUS_SUCCESS;

        Status = CmpFreeKeyByCell(Hive, Current, TRUE);
        if (!NT_SUCCESS(Status))
            return Status;
    }
}

/* Frees a copied subtree that was never linked into a parent */
static
VOID
CmpRestoreFreeDetached(IN PHHIVE Hive,
                       IN HCELL_INDEX Cell)
{
    if (NT_SUCCESS(CmpRestoreFreeSubKeys(Hive, Cell)))
        CmpFreeKeyByCell(Hive, Cell, FALSE);
}

/* The number of open key bodies of the key itself */
static
ULONG
CmpCountKeyBodies(IN PCM_KEY_CONTROL_BLOCK Kcb)
{
    PLIST_ENTRY Entry;
    ULONG Count = 0, i;

    /* The first bodies are in the array, the rest in the list */
    for (i = 0; i < RTL_NUMBER_OF(Kcb->KeyBodyArray); i++)
    {
        if (Kcb->KeyBodyArray[i])
            Count++;
    }
    for (Entry = Kcb->KeyBodyListHead.Flink; Entry != &Kcb->KeyBodyListHead; Entry = Entry->Flink)
        Count++;
    return Count;
}

/*
 * A restore of a hive file as a new volatile hive linked below \REGISTRY\MACHINE or \REGISTRY\USER, named
 * as the root key of the saved hive. As measured: the values of the saved root are not part of the new
 * hive (its subkeys, class and descriptor are), a name that is already there is refused with
 * STATUS_ACCESS_DENIED.
 */
static
NTSTATUS
CmpRestoreVolatileHive(IN PCMHIVE SourceHive,
                       IN HANDLE KmKeyHandle)
{
    NTSTATUS Status;
    PCMHIVE NewHive = NULL;
    PCM_KEY_NODE SrcRoot, NewRoot;
    UNICODE_STRING Name = {0, 0, NULL};
    HCELL_INDEX SrcRootCell = SourceHive->Hive.BaseBlock->RootCell;
    BOOLEAN Linked = FALSE;

    SrcRoot = (PCM_KEY_NODE)HvGetCell(&SourceHive->Hive, SrcRootCell);
    if (!SrcRoot)
        return STATUS_REGISTRY_CORRUPT;
    Status = CmpMergeCellName((SrcRoot->Flags & KEY_COMP_NAME) != 0,
                              SrcRoot->Name,
                              SrcRoot->NameLength,
                              &Name);
    HvReleaseCell(&SourceHive->Hive, SrcRootCell);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Name.Length)
    {
        CmpFree(Name.Buffer, TAG_CM);
        return STATUS_INVALID_PARAMETER;
    }

    Status = CmpInitializeHive(&NewHive,
                               HINIT_CREATE,
                               HIVE_VOLATILE,
                               HFILE_TYPE_PRIMARY,
                               NULL, NULL, NULL, NULL, NULL, NULL,
                               CM_CHECK_REGISTRY_DONT_PURGE_VOLATILES);
    if (!NT_SUCCESS(Status))
    {
        CmpFree(Name.Buffer, TAG_CM);
        return Status;
    }

    /* The saved root with its subkeys (the volatile ones of a saved hive are none) ... */
    Status = CmpDeepCopyKey(&SourceHive->Hive,
                            SrcRootCell,
                            &NewHive->Hive,
                            Stable,
                            &NewHive->Hive.BaseBlock->RootCell);
    if (NT_SUCCESS(Status))
    {
        /* ... without its values */
        NewRoot = (PCM_KEY_NODE)HvGetCell(&NewHive->Hive, NewHive->Hive.BaseBlock->RootCell);
        if (!NewRoot)
        {
            Status = STATUS_REGISTRY_CORRUPT;
        }
        else
        {
            if (NewRoot->ValueList.Count)
            {
                PCELL_DATA List = HvGetCell(&NewHive->Hive, NewRoot->ValueList.List);
                ULONG i;
                if (List)
                {
                    for (i = 0; i < NewRoot->ValueList.Count; i++)
                        CmpFreeValue(&NewHive->Hive, List->u.KeyList[i]);
                    HvReleaseCell(&NewHive->Hive, NewRoot->ValueList.List);
                }
                HvFreeCell(&NewHive->Hive, NewRoot->ValueList.List);
            }
            NewRoot->ValueList.Count = 0;
            NewRoot->ValueList.List = HCELL_NIL;
            NewRoot->MaxValueNameLen = 0;
            NewRoot->MaxValueDataLen = 0;
            HvReleaseCell(&NewHive->Hive, NewHive->Hive.BaseBlock->RootCell);
        }
    }
    if (!NT_SUCCESS(Status))
        goto Fail;

    /* Link it below the key, as a load does */
    CmpLockRegistry();
    ExAcquirePushLockExclusive(&CmpLoadHiveLock);
    NewHive->Hive.HiveFlags |= HIVE_IS_UNLOADING;
    NewHive->CreatorOwner = KeGetCurrentThread();

    Status = CmpLinkHiveToMaster(&Name, KmKeyHandle, NewHive, FALSE, NULL);
    if (NT_SUCCESS(Status))
    {
        NewHive->Hive.HiveFlags &= ~HIVE_IS_UNLOADING;
        NewHive->CreatorOwner = NULL;
        Linked = TRUE;
    }
    else if ((Status == STATUS_OBJECT_NAME_COLLISION) || (Status == STATUS_OBJECT_NAME_EXISTS))
    {
        Status = STATUS_ACCESS_DENIED;
    }
    ExReleasePushLock(&CmpLoadHiveLock);
    CmpUnlockRegistry();

    if (Linked)
    {
        CmpFree(Name.Buffer, TAG_CM);
        return STATUS_SUCCESS;
    }

Fail:
    NewHive->HiveIsLoading = TRUE;
    CmpDestroyHive(NewHive);
    CmpFree(Name.Buffer, TAG_CM);
    return Status;
}

NTSTATUS
NTAPI
CmRestoreKey(IN PCM_KEY_CONTROL_BLOCK Kcb,
             IN HANDLE KmKeyHandle,
             IN HANDLE KmFile,
             IN ULONG Flags)
{
    NTSTATUS Status;
    PCMHIVE SourceHive = NULL;
    PHHIVE Hive, SrcHive;
    PCM_KEY_NODE Node, SrcNode;
    HCELL_INDEX Cell, SrcCell, OldSec;
    HSTORAGE_TYPE Storage;
    CHILD_LIST NewList = {0, HCELL_NIL};
    HCELL_INDEX NewClass = HCELL_NIL, NewSec = HCELL_NIL;
    PHCELL_INDEX NewChildren = NULL;
    ULONG ChildCount = 0, i;
    BOOLEAN Acquired;

    Status = CmpOpenRestoreSource(KmFile, &SourceHive);
    if (!NT_SUCCESS(Status))
        return Status;
    SrcHive = &SourceHive->Hive;
    SrcCell = SrcHive->BaseBlock->RootCell;

    if (Flags & REG_WHOLE_HIVE_VOLATILE)
    {
        /* The key is \REGISTRY\MACHINE or \REGISTRY\USER, checked by the caller */
        Status = CmpRestoreVolatileHive(SourceHive, KmKeyHandle);
        CmpCloseRestoreSource(SourceHive);
        return Status;
    }

    CmpLockRegistryExclusive();

    Hive = Kcb->KeyHive;
    Cell = Kcb->KeyCell;

    /* A deleted key (even with REG_FORCE_RESTORE) cannot be restored; neither can what holds the hives up */
    if (Kcb->Delete || (Cell == HCELL_NIL) || (Kcb->ExtFlags & CM_KCB_KEY_NON_EXIST))
    {
        Status = STATUS_CANNOT_DELETE;
        goto Quit;
    }
    if (!Kcb->ParentKcb ||
        ((Hive == &CmiVolatileHive->Hive) && !Kcb->ParentKcb->ParentKcb))
    {
        Status = STATUS_ACCESS_DENIED;
        goto Quit;
    }

    /*
     * Open handles: the caller's own is the one handle the key may have. A hive root has one more (the
     * body that keeps the linked hive alive), so a root needs REG_FORCE_RESTORE as measured.
     */
    if (CmpCountKeyBodies(Kcb) > 1)
    {
        if (!(Flags & REG_FORCE_RESTORE))
        {
            Status = STATUS_CANNOT_DELETE;
            goto Quit;
        }
    }
    /* Only counted here: a forced restore kills the handles below the key once nothing before the swap can fail */
    if ((Kcb->RefCount > 1) && !(Flags & REG_FORCE_RESTORE))
    {
        if (CmpEnumerateOpenSubKeys(Kcb, TRUE, FALSE) != 0)
        {
            Status = STATUS_CANNOT_DELETE;
            goto Quit;
        }
    }

    CmpLockHiveFlusherShared((PCMHIVE)Hive);

    Node = (PCM_KEY_NODE)HvGetCell(Hive, Cell);
    SrcNode = (PCM_KEY_NODE)HvGetCell(SrcHive, SrcCell);
    if (!Node || !SrcNode)
    {
        if (Node) HvReleaseCell(Hive, Cell);
        if (SrcNode) HvReleaseCell(SrcHive, SrcCell);
        Status = STATUS_REGISTRY_CORRUPT;
        goto Unlock;
    }
    Storage = HvGetCellType(Cell);

    if (!HvMarkCellDirty(Hive, Cell, FALSE))
    {
        Status = STATUS_NO_LOG_SPACE;
        goto Release;
    }

    /* What can fail is made first, in cells that belong to nobody yet: the key is untouched on failure */
    Status = CmpCopyKeyValueList(SrcHive, &SrcNode->ValueList, Hive, &NewList, Storage);
    if (!NT_SUCCESS(Status))
        goto Release;

    if (SrcNode->ClassLength)
    {
        NewClass = CmpCopyCell(SrcHive, SrcNode->Class, Hive, Storage);
        if (NewClass == HCELL_NIL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Release;
        }
    }

    if ((SrcNode->Security != HCELL_NIL) && CmpStoreExplicitKeySecurity())
    {
        Status = CmpCopyKeySecurityCell(SrcHive, SrcNode->Security, Hive, Storage, &NewSec);
        if (!NT_SUCCESS(Status))
            goto Release;
    }

    ChildCount = SrcNode->SubKeyCounts[Stable] + SrcNode->SubKeyCounts[Volatile];
    if (ChildCount)
    {
        NewChildren = ExAllocatePoolWithTag(PagedPool, ChildCount * sizeof(HCELL_INDEX), TAG_CM);
        if (!NewChildren)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Release;
        }
        for (i = 0; i < ChildCount; i++)
            NewChildren[i] = HCELL_NIL;
        for (i = 0; i < ChildCount; i++)
        {
            HCELL_INDEX SubKey = CmpFindSubKeyByNumber(SrcHive, SrcNode, i);
            if (SubKey == HCELL_NIL)
            {
                Status = STATUS_REGISTRY_CORRUPT;
                break;
            }
            Status = CmpDeepCopyKeyInternal(SrcHive, SubKey, Hive, Cell, Storage, FALSE, &NewChildren[i]);
            if (!NT_SUCCESS(Status))
                break;
        }
        if (!NT_SUCCESS(Status))
            goto Release;
    }

    /* A forced restore: the handles below the key die now (a failed copy above left them alive) */
    if ((Flags & REG_FORCE_RESTORE) && (Kcb->RefCount > 1))
    {
        if (CmpEnumerateOpenSubKeys(Kcb, TRUE, TRUE) != 0)
        {
            Status = STATUS_CANNOT_DELETE;
            goto Release;
        }
    }

    /* The old content goes ... */
    Status = CmpRestoreFreeSubKeys(Hive, Cell);
    if (!NT_SUCCESS(Status))
        goto Release;

    if (Node->ValueList.Count)
    {
        PCELL_DATA List = HvGetCell(Hive, Node->ValueList.List);
        if (List)
        {
            for (i = 0; i < Node->ValueList.Count; i++)
                CmpFreeValue(Hive, List->u.KeyList[i]);
            HvReleaseCell(Hive, Node->ValueList.List);
        }
        HvFreeCell(Hive, Node->ValueList.List);
    }
    if (Node->ClassLength)
        HvFreeCell(Hive, Node->Class);

    /* ... and the new content takes its place */
    Node->ValueList = NewList;
    NewList.Count = 0;
    NewList.List = HCELL_NIL;
    Node->Class = NewClass;
    Node->ClassLength = NewClass != HCELL_NIL ? SrcNode->ClassLength : 0;
    NewClass = HCELL_NIL;
    Node->MaxNameLen = SrcNode->MaxNameLen;
    Node->MaxClassLen = SrcNode->MaxClassLen;
    Node->MaxValueNameLen = SrcNode->MaxValueNameLen;
    Node->MaxValueDataLen = SrcNode->MaxValueDataLen;
    Node->LastWriteTime = SrcNode->LastWriteTime;

    if (NewSec != HCELL_NIL)
    {
        Acquired = CmpAcquireHiveSecurityLock(Hive);
        OldSec = Node->Security;
        Node->Security = NewSec;
        if (OldSec != HCELL_NIL)
            CmpReleaseSecurityCell(Hive, OldSec);
        CmpReleaseHiveSecurityLock(Hive, Acquired);
        NewSec = HCELL_NIL;
    }

    Status = STATUS_SUCCESS;
    for (i = 0; i < ChildCount; i++)
    {
        if (!CmpAddSubKey(Hive, Cell, NewChildren[i]))
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        NewChildren[i] = HCELL_NIL;
    }

    /* The KCB follows the node */
    Kcb->KcbMaxNameLen = (USHORT)Node->MaxNameLen;
    Kcb->KcbMaxValueNameLen = (USHORT)Node->MaxValueNameLen;
    Kcb->KcbMaxValueDataLen = Node->MaxValueDataLen;
    Kcb->KcbLastWriteTime = Node->LastWriteTime;
    CmpCleanUpKcbValueCache(Kcb);
    CmpFreeKcbValueIndex(Kcb);
    Kcb->ValueCache.Count = Node->ValueList.Count;
    Kcb->ValueCache.ValueList = Node->ValueList.List;
    CmpCleanUpSubKeyInfo(Kcb);

Release:
    /* What was copied and not used (a failure before the swap, or a link that did not fit) */
    if (NewChildren)
    {
        for (i = 0; i < ChildCount; i++)
        {
            if (NewChildren[i] != HCELL_NIL)
                CmpRestoreFreeDetached(Hive, NewChildren[i]);
        }
        ExFreePoolWithTag(NewChildren, TAG_CM);
    }
    if (NewSec != HCELL_NIL)
        CmpReleaseSecurityCell(Hive, NewSec);
    if (NewClass != HCELL_NIL)
        HvFreeCell(Hive, NewClass);
    if (NewList.Count)
    {
        PCELL_DATA List = HvGetCell(Hive, NewList.List);
        if (List)
        {
            for (i = 0; i < NewList.Count; i++)
                CmpFreeValue(Hive, List->u.KeyList[i]);
            HvReleaseCell(Hive, NewList.List);
        }
        HvFreeCell(Hive, NewList.List);
    }
    HvReleaseCell(SrcHive, SrcCell);
    HvReleaseCell(Hive, Cell);
Unlock:
    CmpUnlockHiveFlusher((PCMHIVE)Hive);
Quit:
    CmpUnlockRegistry();
    CmpCloseRestoreSource(SourceHive);
    return Status;
}

/* Renames the file of an open handle (the handle needs DELETE access) to the NT path Name */
static
NTSTATUS
CmpRenameFileHandle(IN HANDLE File,
                    IN PCUNICODE_STRING Name)
{
    IO_STATUS_BLOCK IoStatusBlock;
    PFILE_RENAME_INFORMATION Info;
    ULONG Size = FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + Name->Length;
    NTSTATUS Status;

    Info = ExAllocatePoolWithTag(PagedPool, Size, TAG_CM);
    if (!Info)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Info, Size);
    Info->ReplaceIfExists = FALSE;
    Info->RootDirectory = NULL;
    Info->FileNameLength = Name->Length;
    RtlCopyMemory(Info->FileName, Name->Buffer, Name->Length);
    Status = ZwSetInformationFile(File, &IoStatusBlock, Info, Size, FileRenameInformation);
    ExFreePoolWithTag(Info, TAG_CM);
    return Status;
}

/* The key is alive and its hive has a file of its own (the registry is locked) */
static
BOOLEAN
CmpReplaceKeyHasFile(IN PCM_KEY_CONTROL_BLOCK Kcb)
{
    PCMHIVE CmHive = (PCMHIVE)Kcb->KeyHive;

    return !Kcb->Delete &&
           (CmHive != CmiVolatileHive) &&
           !(CmHive->Hive.HiveFlags & HIVE_VOLATILE) &&
           CmHive->FileHandles[HFILE_TYPE_PRIMARY] &&
           CmHive->FileFullPath.Length;
}

/*
 * The file of the hive of the key becomes the new file and the file it had is kept under the backup name. As
 * measured on Windows both renames happen at once on disk; the hive in memory goes on with its (renamed)
 * old file until it is unloaded or the system restarts, which loads the new file at the path of the hive.
 */
NTSTATUS
NTAPI
CmReplaceKey(IN PCM_KEY_CONTROL_BLOCK Kcb,
             IN HANDLE KmNewFile,
             IN PCUNICODE_STRING BackupName)
{
    NTSTATUS Status;
    PCMHIVE CmHive, Check = NULL;
    UNICODE_STRING HivePath;
    PWCHAR PathBuffer;
    BOOLEAN HasFile;

    /* The key is checked first (the measured order of the statuses) ... */
    CmpLockRegistry();
    HasFile = CmpReplaceKeyHasFile(Kcb);
    CmpUnlockRegistry();
    if (!HasFile)
        return STATUS_INVALID_HANDLE;

    /* ... then the new file must be a hive. It is read with the registry unlocked: loading a whole hive file does not
     * hold up every other registry caller, and nobody can write the file meanwhile (it is open without write share). */
    Status = CmpOpenRestoreSource(KmNewFile, &Check);
    if (!NT_SUCCESS(Status))
        return Status;
    CmpCloseRestoreSource(Check);

    /* The key may have gone meanwhile */
    CmpLockRegistryExclusive();
    if (!CmpReplaceKeyHasFile(Kcb))
    {
        CmpUnlockRegistry();
        return STATUS_INVALID_HANDLE;
    }
    CmHive = (PCMHIVE)Kcb->KeyHive;

    /* The path the hive has now (it is still what a next load will open) */
    PathBuffer = ExAllocatePoolWithTag(PagedPool, CmHive->FileFullPath.Length, TAG_CM);
    if (!PathBuffer)
    {
        CmpUnlockRegistry();
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(PathBuffer, CmHive->FileFullPath.Buffer, CmHive->FileFullPath.Length);
    HivePath.Buffer = PathBuffer;
    HivePath.Length = HivePath.MaximumLength = CmHive->FileFullPath.Length;

    /* The old file out of the way first: a taken or impossible backup name leaves everything as it was */
    Status = CmpRenameFileHandle(CmHive->FileHandles[HFILE_TYPE_PRIMARY], BackupName);
    if (NT_SUCCESS(Status))
    {
        Status = CmpRenameFileHandle(KmNewFile, &HivePath);
        if (!NT_SUCCESS(Status))
        {
            /* Put the old file back */
            CmpRenameFileHandle(CmHive->FileHandles[HFILE_TYPE_PRIMARY], &HivePath);
        }
    }

    ExFreePoolWithTag(PathBuffer, TAG_CM);
    CmpUnlockRegistry();
    return Status;
}
