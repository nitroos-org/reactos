/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Security access token implementation base support routines
 * COPYRIGHT:   Copyright David Welch <welch@cwcom.net>
 *              Copyright 2021-2023 George Bișoc <george.bisoc@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

POBJECT_TYPE SeTokenObjectType = NULL;

TOKEN_SOURCE SeSystemTokenSource = {"*SYSTEM*", {0}};
LUID SeSystemAuthenticationId = SYSTEM_LUID;
LUID SeAnonymousAuthenticationId = ANONYMOUS_LOGON_LUID;

static GENERIC_MAPPING SepTokenMapping = {
    TOKEN_READ,
    TOKEN_WRITE,
    TOKEN_EXECUTE,
    TOKEN_ALL_ACCESS
};

/*
 * Generic mapping of the Token object type as reported by NT6+ (Vista and
 * later): GENERIC_READ also grants TOKEN_QUERY_SOURCE and TOKEN_DUPLICATE,
 * GENERIC_WRITE also TOKEN_ADJUST_SESSIONID, and GENERIC_EXECUTE grants
 * TOKEN_IMPERSONATE and TOKEN_ASSIGN_PRIMARY.
 */
static GENERIC_MAPPING SepTokenMappingNt6 = {
    STANDARD_RIGHTS_READ | TOKEN_QUERY_SOURCE | TOKEN_QUERY | TOKEN_DUPLICATE,
    STANDARD_RIGHTS_WRITE | TOKEN_ADJUST_SESSIONID | TOKEN_ADJUST_DEFAULT |
        TOKEN_ADJUST_GROUPS | TOKEN_ADJUST_PRIVILEGES,
    STANDARD_RIGHTS_EXECUTE | TOKEN_IMPERSONATE | TOKEN_ASSIGN_PRIMARY,
    TOKEN_ALL_ACCESS
};

/* PRIVATE FUNCTIONS *****************************************************************/

/**
 * @brief
 * Creates a lock for the token.
 *
 * @param[in,out] Token
 * A token which lock has to be created.
 *
 * @return
 * STATUS_SUCCESS if the pool allocation and resource initialisation have
 * completed successfully, otherwise STATUS_INSUFFICIENT_RESOURCES on a
 * pool allocation failure.
 */
NTSTATUS
SepCreateTokenLock(
    _Inout_ PTOKEN Token)
{
    PAGED_CODE();

    Token->TokenLock = ExAllocatePoolWithTag(NonPagedPool,
                                             sizeof(ERESOURCE),
                                             TAG_SE_TOKEN_LOCK);
    if (Token->TokenLock == NULL)
    {
        DPRINT1("SepCreateTokenLock(): Failed to allocate memory!\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    ExInitializeResourceLite(Token->TokenLock);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Deletes a lock of a token.
 *
 * @param[in,out] Token
 * A token which contains the lock.
 *
 * @return
 * Nothing.
 */
VOID
SepDeleteTokenLock(
    _Inout_ PTOKEN Token)
{
    PAGED_CODE();

    ExDeleteResourceLite(Token->TokenLock);
    ExFreePoolWithTag(Token->TokenLock, TAG_SE_TOKEN_LOCK);
}

/**
 * @brief
 * Compares the elements of SID arrays provided by tokens.
 * The elements that are being compared for equality are
 * the SIDs and their attributes.
 *
 * @param[in] SidArrayToken1
 * SID array from the first token.
 *
 * @param[in] CountSidArray1
 * SID count array from the first token.
 *
 * @param[in] SidArrayToken2
 * SID array from the second token.
 *
 * @param[in] CountSidArray2
 * SID count array from the second token.
 *
 * @return
 * Returns TRUE if the elements match from either arrays,
 * FALSE otherwise.
 */
static
BOOLEAN
SepCompareSidAndAttributesFromTokens(
    _In_ PSID_AND_ATTRIBUTES SidArrayToken1,
    _In_ ULONG CountSidArray1,
    _In_ PSID_AND_ATTRIBUTES SidArrayToken2,
    _In_ ULONG CountSidArray2)
{
    ULONG FirstCount, SecondCount;
    PSID_AND_ATTRIBUTES FirstSidArray, SecondSidArray;
    PAGED_CODE();

    /* Bail out if index counters provided are not equal */
    if (CountSidArray1 != CountSidArray2)
    {
        DPRINT("SepCompareSidAndAttributesFromTokens(): Index counters are not the same!\n");
        return FALSE;
    }

    /* Loop over the SID arrays and compare them */
    for (FirstCount = 0; FirstCount < CountSidArray1; FirstCount++)
    {
        for (SecondCount = 0; SecondCount < CountSidArray2; SecondCount++)
        {
            FirstSidArray = &SidArrayToken1[FirstCount];
            SecondSidArray = &SidArrayToken2[SecondCount];

            if (RtlEqualSid(FirstSidArray->Sid, SecondSidArray->Sid) &&
                FirstSidArray->Attributes == SecondSidArray->Attributes)
            {
                break;
            }
        }

        /* We've exhausted the array of the second token without finding this one */
        if (SecondCount == CountSidArray2)
        {
            DPRINT("SepCompareSidAndAttributesFromTokens(): No matching elements could be found in either token!\n");
            return FALSE;
        }
    }

    return TRUE;
}

/**
 * @brief
 * Compares the elements of privilege arrays provided by tokens.
 * The elements that are being compared for equality are
 * the privileges and their attributes.
 *
 * @param[in] PrivArrayToken1
 * Privilege array from the first token.
 *
 * @param[in] CountPrivArray1
 * Privilege count array from the first token.
 *
 * @param[in] PrivArrayToken2
 * Privilege array from the second token.
 *
 * @param[in] CountPrivArray2
 * Privilege count array from the second token.
 *
 * @return
 * Returns TRUE if the elements match from either arrays,
 * FALSE otherwise.
 */
static
BOOLEAN
SepComparePrivilegeAndAttributesFromTokens(
    _In_ PLUID_AND_ATTRIBUTES PrivArrayToken1,
    _In_ ULONG CountPrivArray1,
    _In_ PLUID_AND_ATTRIBUTES PrivArrayToken2,
    _In_ ULONG CountPrivArray2)
{
    ULONG FirstCount, SecondCount;
    PLUID_AND_ATTRIBUTES FirstPrivArray, SecondPrivArray;
    PAGED_CODE();

    /* Bail out if index counters provided are not equal */
    if (CountPrivArray1 != CountPrivArray2)
    {
        DPRINT("SepComparePrivilegeAndAttributesFromTokens(): Index counters are not the same!\n");
        return FALSE;
    }

    /* Loop over the privilege arrays and compare them */
    for (FirstCount = 0; FirstCount < CountPrivArray1; FirstCount++)
    {
        for (SecondCount = 0; SecondCount < CountPrivArray2; SecondCount++)
        {
            FirstPrivArray = &PrivArrayToken1[FirstCount];
            SecondPrivArray = &PrivArrayToken2[SecondCount];

            if (RtlEqualLuid(&FirstPrivArray->Luid, &SecondPrivArray->Luid) &&
                FirstPrivArray->Attributes == SecondPrivArray->Attributes)
            {
                break;
            }
        }

        /* We've exhausted the array of the second token without finding this one */
        if (SecondCount == CountPrivArray2)
        {
            DPRINT("SepComparePrivilegeAndAttributesFromTokens(): No matching elements could be found in either token!\n");
            return FALSE;
        }
    }

    return TRUE;
}

/**
 * @brief
 * Compares tokens if they're equal based on all the following properties. If all
 * of the said conditions are met then the tokens are deemed as equal.
 *
 * - Every SID that is present in either token is also present in the other one.
 * - Both or none of the tokens are restricted.
 * - If both tokens are restricted, every SID that is restricted in either token is
 *   also restricted in the other one.
 * - Every privilege present in either token is also present in the other one.
 *
 * @param[in] FirstToken
 * The first token.
 *
 * @param[in] SecondToken
 * The second token.
 *
 * @param[out] Equal
 * The retrieved value which determines if the tokens are
 * equal or not.
 *
 * @return
 * Returns STATUS_SUCCESS.
 */
static
NTSTATUS
SepCompareTokens(
    _In_ PTOKEN FirstToken,
    _In_ PTOKEN SecondToken,
    _Out_ PBOOLEAN Equal)
{
    BOOLEAN Restricted, IsEqual = FALSE;
    PAGED_CODE();

    ASSERT(FirstToken != SecondToken);

    /* Lock the tokens */
    SepAcquireTokenLockShared(FirstToken);
    SepAcquireTokenLockShared(SecondToken);

    /* Tokens at different integrity levels are not equal */
    if (FirstToken->IntegrityLevel != SecondToken->IntegrityLevel)
        goto Quit;

    /* Check if every SID that is present in either token is also present in the other one */
    if (!SepCompareSidAndAttributesFromTokens(FirstToken->UserAndGroups,
                                              FirstToken->UserAndGroupCount,
                                              SecondToken->UserAndGroups,
                                              SecondToken->UserAndGroupCount))
    {
        goto Quit;
    }

    /* Is one token restricted but the other isn't? */
    Restricted = SeTokenIsRestricted(FirstToken);
    if (Restricted != SeTokenIsRestricted(SecondToken))
    {
        /* If that's the case then bail out */
        goto Quit;
    }

    /*
     * If both tokens are restricted check if every SID
     * that is restricted in either token is also restricted
     * in the other one.
     */
    if (Restricted)
    {
        if (!SepCompareSidAndAttributesFromTokens(FirstToken->RestrictedSids,
                                                  FirstToken->RestrictedSidCount,
                                                  SecondToken->RestrictedSids,
                                                  SecondToken->RestrictedSidCount))
        {
            goto Quit;
        }
    }

    /* Check if every privilege present in either token is also present in the other one */
    if (!SepComparePrivilegeAndAttributesFromTokens(FirstToken->Privileges,
                                                    FirstToken->PrivilegeCount,
                                                    SecondToken->Privileges,
                                                    SecondToken->PrivilegeCount))
    {
        goto Quit;
    }

    /* If we're here then the tokens are equal */
    IsEqual = TRUE;
    DPRINT("SepCompareTokens(): Tokens are equal!\n");

Quit:
    /* Unlock the tokens */
    SepReleaseTokenLock(SecondToken);
    SepReleaseTokenLock(FirstToken);

    *Equal = IsEqual;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Private function that impersonates the system's anonymous logon token.
 * The major bulk of the impersonation procedure is done here.
 *
 * @param[in] Thread
 * The executive thread object that is to impersonate the client.
 *
 * @param[in] PreviousMode
 * The access processor mode, indicating if the call is executed
 * in kernel or user mode.
 *
 * @return
 * Returns STATUS_SUCCESS if the impersonation has succeeded.
 * STATUS_UNSUCCESSFUL is returned if the primary token couldn't be
 * obtained from the current process to perform additional tasks.
 * STATUS_ACCESS_DENIED is returned if the process' primary token is
 * restricted, which for this matter we cannot impersonate onto a
 * restricted process. Otherwise a failure NTSTATUS code is returned.
 */
static
NTSTATUS
SepImpersonateAnonymousToken(
    _In_ PETHREAD Thread,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    NTSTATUS Status;
    PTOKEN TokenToImpersonate, ProcessToken;
    ULONG IncludeEveryoneValueData;
    PAGED_CODE();

    /*
     * We must check first which kind of token
     * shall we assign for the thread to impersonate,
     * the one with Everyone Group SID or the other
     * without. Invoke the registry helper to
     * return the data value for us.
     */
    Status = SepRegQueryHelper(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Lsa",
                               L"EveryoneIncludesAnonymous",
                               REG_DWORD,
                               sizeof(IncludeEveryoneValueData),
                               &IncludeEveryoneValueData);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SepRegQueryHelper(): Failed to query the registry value (Status 0x%lx)\n", Status);
        return Status;
    }

    if (IncludeEveryoneValueData == 0)
    {
        DPRINT("SepImpersonateAnonymousToken(): Assigning the token not including the Everyone Group SID...\n");
        TokenToImpersonate = SeAnonymousLogonTokenNoEveryone;
    }
    else
    {
        DPRINT("SepImpersonateAnonymousToken(): Assigning the token including the Everyone Group SID...\n");
        TokenToImpersonate = SeAnonymousLogonToken;
    }

    /*
     * Tell the object manager that we're going to use this token
     * object now by incrementing the reference count.
    */
    Status = ObReferenceObjectByPointer(TokenToImpersonate,
                                        TOKEN_IMPERSONATE,
                                        SeTokenObjectType,
                                        PreviousMode);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SepImpersonateAnonymousToken(): Couldn't be able to use the token, bail out...\n");
        return Status;
    }

    /*
     * Reference the primary token of the current process that the anonymous
     * logon token impersonation procedure is being performed. We'll be going
     * to use the process' token to figure out if the process is actually
     * restricted or not.
     */
    ProcessToken = PsReferencePrimaryToken(PsGetCurrentProcess());
    if (!ProcessToken)
    {
        DPRINT1("SepImpersonateAnonymousToken(): Couldn't be able to get the process' primary token, bail out...\n");
        ObDereferenceObject(TokenToImpersonate);
        return STATUS_UNSUCCESSFUL;
    }

    /* Now, is the token from the current process restricted? */
    if (SeTokenIsRestricted(ProcessToken))
    {
        DPRINT1("SepImpersonateAnonymousToken(): The process is restricted, can't do anything. Bail out...\n");
        PsDereferencePrimaryToken(ProcessToken);
        ObDereferenceObject(TokenToImpersonate);
        return STATUS_ACCESS_DENIED;
    }

    /*
     * Finally it's time to impersonate! But first, fast dereference the
     * process' primary token as we no longer need it.
     */
    ObFastDereferenceObject(&PsGetCurrentProcess()->Token, ProcessToken);
    Status = PsImpersonateClient(Thread, TokenToImpersonate, TRUE, FALSE, SecurityImpersonation);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SepImpersonateAnonymousToken(): Failed to impersonate, bail out...\n");
        ObDereferenceObject(TokenToImpersonate);
        return Status;
    }

    return Status;
}

/**
 * @brief
 * Updates the token's flags based upon the privilege that the token
 * has been granted. The flag can either be taken out or given to the token
 * if the attributes of the specified privilege is enabled or not.
 *
 * @param[in,out] Token
 * The token where the flags are to be changed.
 *
 * @param[in] Index
 * The index count which represents the total sum of privileges. The count in question
 * MUST NOT exceed the expected privileges count of the token.
 *
 * @return
 * Nothing.
 */
VOID
SepUpdateSinglePrivilegeFlagToken(
    _Inout_ PTOKEN Token,
    _In_ ULONG Index)
{
    ULONG TokenFlag;
    ASSERT(Index < Token->PrivilegeCount);

    /* The high part of all values we are interested in is 0 */
    if (Token->Privileges[Index].Luid.HighPart != 0)
    {
        return;
    }

    /* Check for certain privileges to update flags */
    if (Token->Privileges[Index].Luid.LowPart == SE_CHANGE_NOTIFY_PRIVILEGE)
    {
        TokenFlag = TOKEN_HAS_TRAVERSE_PRIVILEGE;
    }
    else if (Token->Privileges[Index].Luid.LowPart == SE_BACKUP_PRIVILEGE)
    {
        TokenFlag = TOKEN_HAS_BACKUP_PRIVILEGE;
    }
    else if (Token->Privileges[Index].Luid.LowPart == SE_RESTORE_PRIVILEGE)
    {
        TokenFlag = TOKEN_HAS_RESTORE_PRIVILEGE;
    }
    else if (Token->Privileges[Index].Luid.LowPart == SE_IMPERSONATE_PRIVILEGE)
    {
        TokenFlag = TOKEN_HAS_IMPERSONATE_PRIVILEGE;
    }
    else
    {
        /* Nothing to do */
        return;
    }

    /* Check if the specified privilege is enabled */
    if (Token->Privileges[Index].Attributes & SE_PRIVILEGE_ENABLED)
    {
        /* It is enabled, so set the flag */
        Token->TokenFlags |= TokenFlag;
    }
    else
    {
        /* Is is disabled, so remove the flag */
        Token->TokenFlags &= ~TokenFlag;
    }
}

/**
 * @brief
 * Checks if a token belongs to the main user, being the owner.
 *
 * @param[in] _Token
 * A valid token object.
 *
 * @param[in] SecurityDescriptor
 * A security descriptor where the owner is to be found.
 *
 * @param[in] TokenLocked
 * If set to TRUE, the token has been already locked and there's
 * no need to lock it again. Otherwise the function will acquire
 * the lock.
 *
 * @return
 * Returns TRUE if the token belongs to a owner, FALSE otherwise
 * (also when the descriptor has no owner).
 */
BOOLEAN
NTAPI
SepTokenIsOwner(
    _In_ PACCESS_TOKEN _Token,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _In_ BOOLEAN TokenLocked)
{
    PSID Sid;
    BOOLEAN Result;
    PTOKEN Token = _Token;

    /* Get the owner SID */
    Sid = SepGetOwnerFromDescriptor(SecurityDescriptor);

    /* A descriptor without an owner has no owner the token could be */
    if (Sid == NULL)
        return FALSE;

    /* Lock the token if needed */
    if (!TokenLocked) SepAcquireTokenLockShared(Token);

    /* Check if the owner SID is found, handling restricted case as well */
    Result = SepSidInToken(Token, Sid);
    if ((Result) && (Token->TokenFlags & TOKEN_IS_RESTRICTED) &&
        (Token->RestrictedSidCount != 0 || !(Token->TokenFlags & SEP_TOKEN_WRITE_RESTRICTED)))
    {
        /* (a write restricted token without restricting SIDs is the owner as any token, as on Windows) */
        Result = SepSidInTokenEx(Token, NULL, Sid, FALSE, TRUE);
    }

    /* Release the lock if we had acquired it */
    if (!TokenLocked) SepReleaseTokenLock(Token);

    /* Return the result */
    return Result;
}

/**
 * @brief
 * Updates the token's flags based upon the privilege that the token
 * has been granted. The function uses the private helper, SepUpdateSinglePrivilegeFlagToken,
 * in order to update the flags of a token.
 *
 * @param[in,out] Token
 * The token where the flags are to be changed.
 *
 * @return
 * Nothing.
 */
VOID
SepUpdatePrivilegeFlagsToken(
    _Inout_ PTOKEN Token)
{
    ULONG i;

    /* Loop all privileges */
    for (i = 0; i < Token->PrivilegeCount; i++)
    {
        /* Updates the flags for this privilege */
        SepUpdateSinglePrivilegeFlagToken(Token, i);
    }
}

/**
 * @brief
 * Whether a privilege of a token may be enabled at the token's integrity
 * level.
 *
 * @remarks
 * Measured on Windows Server 2022 (V1, V8, V17): a token lowered to Low or
 * Untrusted keeps its privileges, disabled, and AdjustTokenPrivileges does
 * not enable them again (ERROR_NOT_ALL_ASSIGNED, the state stays disabled;
 * SeImpersonatePrivilege, SeBackupPrivilege, SeRestorePrivilege,
 * SeDebugPrivilege and SeShutdownPrivilege measured).
 * SeChangeNotifyPrivilege (traverse checking, on which every path lookup of
 * a sandboxed process relies) is not measured and stays usable.
 *
 * Measured on Windows 10 (19045): the token of an elevated administrator
 * lowered to Medium loses exactly the seven privileges below in the same
 * way; each other privilege it has can be enabled. A token that was not
 * lowered to Medium (SEP_TOKEN_LOWERED_TO_MEDIUM) is not restricted there,
 * and above Medium no token is.
 *
 * @param[in] Token
 * The token, locked by the caller.
 *
 * @param[in] Index
 * Index of the privilege in the token.
 *
 * @return
 * TRUE if the privilege may be enabled.
 */
BOOLEAN
SepPrivilegeUsableAtIntegrity(
    _In_ PTOKEN Token,
    _In_ ULONG Index)
{
    static const LUID* const NotAfterLowering[] =
    {
        &SeTakeOwnershipPrivilege,
        &SeLoadDriverPrivilege,
        &SeBackupPrivilege,
        &SeRestorePrivilege,
        &SeDebugPrivilege,
        &SeImpersonatePrivilege,
        &SeDelegateSessionUserImpersonatePrivilege
    };
    ULONG i;

    ASSERT(Index < Token->PrivilegeCount);

    if (Token->IntegrityLevel < SECURITY_MANDATORY_MEDIUM_RID)
        return RtlEqualLuid(&Token->Privileges[Index].Luid, &SeChangeNotifyPrivilege);

    if (Token->IntegrityLevel < SEP_MANDATORY_MEDIUM_PLUS_RID &&
        (Token->TokenFlags & SEP_TOKEN_LOWERED_TO_MEDIUM))
    {
        for (i = 0; i < RTL_NUMBER_OF(NotAfterLowering); i++)
        {
            if (RtlEqualLuid(&Token->Privileges[Index].Luid, NotAfterLowering[i]))
                return FALSE;
        }
    }

    return TRUE;
}

/**
 * @brief
 * Disables the privileges a token may not use at its integrity level (see
 * SepPrivilegeUsableAtIntegrity), enabled by default included: measured,
 * SeImpersonatePrivilege attributes 0x3 before lowering a token to Low or
 * Untrusted, 0x0 after.
 *
 * @param[in,out] Token
 * The token, locked exclusively by the caller.
 */
VOID
SepDisablePrivilegesForIntegrity(
    _Inout_ PTOKEN Token)
{
    ULONG i;

    for (i = 0; i < Token->PrivilegeCount; i++)
    {
        if (SepPrivilegeUsableAtIntegrity(Token, i))
            continue;

        Token->Privileges[i].Attributes &= ~(SE_PRIVILEGE_ENABLED | SE_PRIVILEGE_ENABLED_BY_DEFAULT);
        SepUpdateSinglePrivilegeFlagToken(Token, i);
    }
}

/**
 * @brief
 * Removes a privilege from the token.
 *
 * @param[in,out] Token
 * The token where the privilege is to be removed.
 *
 * @param[in] Index
 * The index count which represents the number position of the privilege
 * we want to remove.
 *
 * @return
 * Nothing.
 */
VOID
SepRemovePrivilegeToken(
    _Inout_ PTOKEN Token,
    _In_ ULONG Index)
{
    ULONG MoveCount;
    ASSERT(Index < Token->PrivilegeCount);

    /* Calculate the number of trailing privileges */
    MoveCount = Token->PrivilegeCount - Index - 1;
    if (MoveCount != 0)
    {
        /* Move them one location ahead */
        RtlMoveMemory(&Token->Privileges[Index],
                      &Token->Privileges[Index + 1],
                      MoveCount * sizeof(LUID_AND_ATTRIBUTES));
    }

    /* Update privilege count */
    Token->PrivilegeCount--;
}

/**
 * @brief
 * Removes a group from the token.
 *
 * @param[in,out] Token
 * The token where the group is to be removed.
 *
 * @param[in] Index
 * The index count which represents the number position of the group
 * we want to remove.
 *
 * @return
 * Nothing.
 */
VOID
SepRemoveUserGroupToken(
    _Inout_ PTOKEN Token,
    _In_ ULONG Index)
{
    ULONG MoveCount;
    ASSERT(Index < Token->UserAndGroupCount);

    /* Calculate the number of trailing groups */
    MoveCount = Token->UserAndGroupCount - Index - 1;
    if (MoveCount != 0)
    {
        /* Time to remove the group by moving one location ahead */
        RtlMoveMemory(&Token->UserAndGroups[Index],
                      &Token->UserAndGroups[Index + 1],
                      MoveCount * sizeof(SID_AND_ATTRIBUTES));
    }

    /* Remove one group count */
    Token->UserAndGroupCount--;
}

/**
 * @brief
 * Computes the exact available dynamic area of an access
 * token whilst querying token statistics.
 *
 * @param[in] DynamicCharged
 * The current charged dynamic area of an access token.
 * This must not be 0!
 *
 * @param[in] PrimaryGroup
 * A pointer to a primary group SID.
 *
 * @param[in] DefaultDacl
 * If provided, this pointer points to a default DACL of an
 * access token.
 *
 * @return
 * Returns the calculated available dynamic area.
 */
ULONG
SepComputeAvailableDynamicSpace(
    _In_ ULONG DynamicCharged,
    _In_ PSID PrimaryGroup,
    _In_opt_ PACL DefaultDacl)
{
    ULONG DynamicAvailable;

    PAGED_CODE();

    /* A token's dynamic area is always charged */
    ASSERT(DynamicCharged != 0);

    /*
     * Take into account the default DACL if
     * the token has one. Otherwise the occupied
     * space is just the present primary group.
     */
    DynamicAvailable = DynamicCharged - RtlLengthSid(PrimaryGroup);
    if (DefaultDacl)
    {
        DynamicAvailable -= DefaultDacl->AclSize;
    }

    return DynamicAvailable;
}

/**
 * @brief
 * Re-builds the dynamic part area of an access token
 * during an a default DACL or primary group replacement
 * within the said token if the said dynamic area can't
 * hold the new security content.
 *
 * @param[in] AccessToken
 * A pointer to an access token where its dynamic part
 * is to be re-built and expanded based upon the new
 * dynamic part size provided by the caller. Dynamic
 * part expansion is not always guaranteed. See Remarks
 * for further information.
 *
 * @param[in] NewDynamicPartSize
 * The new dynamic part size.
 *
 * @return
 * Returns STATUS_SUCCESS if the function has completed its
 * operations successfully. STATUS_INSUFFICIENT_RESOURCES
 * is returned if the new dynamic part could not be allocated.
 *
 * @remarks
 * STATUS_SUCCESS does not indicate if the function has re-built
 * the dynamic part of a token. If the current dynamic area size
 * suffices the new dynamic area length provided by the caller
 * then the dynamic area can hold the new security content buffer
 * so dynamic part expansion is not necessary.
 */
NTSTATUS
SepRebuildDynamicPartOfToken(
    _Inout_ PTOKEN AccessToken,
    _In_ ULONG NewDynamicPartSize)
{
    PVOID NewDynamicPart;
    PVOID PreviousDynamicPart;
    ULONG CurrentDynamicLength;

    PAGED_CODE();

    /* Sanity checks */
    ASSERT(AccessToken);
    ASSERT(NewDynamicPartSize != 0);

    /*
     * Compute the exact length of the available
     * dynamic part of the access token.
     */
    CurrentDynamicLength = AccessToken->DynamicAvailable + RtlLengthSid(AccessToken->PrimaryGroup);
    if (AccessToken->DefaultDacl)
    {
        CurrentDynamicLength += AccessToken->DefaultDacl->AclSize;
    }

    /*
     * Figure out if the current dynamic part is too small
     * to fit new contents inside the said dynamic part.
     * Rebuild the dynamic area and expand it if necessary.
     */
    if (CurrentDynamicLength < NewDynamicPartSize)
    {
        NewDynamicPart = ExAllocatePoolWithTag(PagedPool,
                                               NewDynamicPartSize,
                                               TAG_TOKEN_DYNAMIC);
        if (NewDynamicPart == NULL)
        {
            DPRINT1("SepRebuildDynamicPartOfToken(): Insufficient resources to allocate new dynamic part!\n");
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        /* Copy the existing dynamic part */
        PreviousDynamicPart = AccessToken->DynamicPart;
        RtlCopyMemory(NewDynamicPart, PreviousDynamicPart, CurrentDynamicLength);

        /* Update the available dynamic area and assign new dynamic */
        AccessToken->DynamicAvailable += NewDynamicPartSize - CurrentDynamicLength;
        AccessToken->DynamicPart = NewDynamicPart;

        /* Move the contents (primary group and default DACL) addresses as well */
        AccessToken->PrimaryGroup = (PSID)((ULONG_PTR)AccessToken->DynamicPart +
                                    ((ULONG_PTR)AccessToken->PrimaryGroup - (ULONG_PTR)PreviousDynamicPart));
        if (AccessToken->DefaultDacl != NULL)
        {
            AccessToken->DefaultDacl = (PACL)((ULONG_PTR)AccessToken->DynamicPart +
                                       ((ULONG_PTR)AccessToken->DefaultDacl - (ULONG_PTR)PreviousDynamicPart));
        }

        /* And discard the previous dynamic part */
        DPRINT("SepRebuildDynamicPartOfToken(): The dynamic part has been re-built with success!\n");
        ExFreePoolWithTag(PreviousDynamicPart, TAG_TOKEN_DYNAMIC);
    }

    return STATUS_SUCCESS;
}

/**
 * @unimplemented
 * @brief
 * Frees (de-allocates) the proxy data memory block of a token.
 *
 * @param[in,out] ProxyData
 * The proxy data to be freed.
 *
 * @return
 * Nothing.
 */
VOID
NTAPI
SepFreeProxyData(
    _Inout_ PVOID ProxyData)
{
    UNIMPLEMENTED;
}

/**
 * @unimplemented
 * @brief
 * Copies the proxy data from the source into the destination of a token.
 *
 * @param[out] Dest
 * The destination path where the proxy data is to be copied to.
 *
 * @param[in] Src
 * The source path where the proxy data is be copied from.
 *
 * @return
 * To be added...
 */
NTSTATUS
NTAPI
SepCopyProxyData(
    _Out_ PVOID* Dest,
    _In_ PVOID Src)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

/**
 * @brief
 * Replaces the old access token of a process (pointed by the EPROCESS kernel structure) with a
 * new access token. The new access token must be a primary token for use.
 *
 * @param[in] Process
 * The process instance where its access token is about to be replaced.
 *
 * @param[in] NewAccessToken
 * The new token that it's going to replace the old one.
 *
 * @param[out] OldAccessToken
 * The returned old token that's been replaced, which the caller can do anything.
 *
 * @return
 * Returns STATUS_SUCCESS if the exchange operation between tokens has completed successfully.
 * STATUS_BAD_TOKEN_TYPE is returned if the new token is not a primary one so that we cannot
 * exchange it with the old one from the process. STATUS_TOKEN_ALREADY_IN_USE is returned if
 * both tokens aren't equal which means one of them has different properties (groups, privileges, etc.)
 * and as such one of them is currently in use. A failure NTSTATUS code is returned otherwise.
 */
NTSTATUS
NTAPI
SeExchangePrimaryToken(
    _In_ PEPROCESS Process,
    _In_ PACCESS_TOKEN NewAccessToken,
    _Out_ PACCESS_TOKEN* OldAccessToken)
{
    PTOKEN OldToken;
    PTOKEN NewToken = (PTOKEN)NewAccessToken;

    PAGED_CODE();

    if (NewToken->TokenType != TokenPrimary)
        return STATUS_BAD_TOKEN_TYPE;

    /* Lock the new token: whether it is in use is decided and marked under the lock */
    SepAcquireTokenLockExclusive(NewToken);

    if (NewToken->TokenInUse)
    {
        SepReleaseTokenLock(NewToken);

        /* Maybe we're trying to set the same token */
        OldToken = PsReferencePrimaryToken(Process);
        if (OldToken == NewToken)
        {
            /* So it's a nop. */
            *OldAccessToken = OldToken;
            return STATUS_SUCCESS;
        }

        /*
         * The token of another process, even one equal to this process' own (the token of
         * the caller given to its own suspended child, measured on Windows Server 2022)
         */
        PsDereferencePrimaryToken(OldToken);
        *OldAccessToken = NULL;
        return STATUS_TOKEN_ALREADY_IN_USE;
    }

    /* Mark new token in use */
    NewToken->TokenInUse = TRUE;

    /* Set the session ID for the new token */
    NewToken->SessionId = MmGetSessionId(Process);

    /* Unlock the new token */
    SepReleaseTokenLock(NewToken);

    /* Reference the new token */
    ObReferenceObject(NewToken);

    /* Replace the old with the new */
    OldToken = ObFastReplaceObject(&Process->Token, NewToken);

    /* Lock the old token */
    SepAcquireTokenLockExclusive(OldToken);

    /* Mark the old token as free */
    OldToken->TokenInUse = FALSE;

    /* Unlock the old token */
    SepReleaseTokenLock(OldToken);

    *OldAccessToken = (PACCESS_TOKEN)OldToken;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Removes the primary token of a process.
 *
 * @param[in,out] Process
 * The process instance with the access token to be removed.
 *
 * @return
 * Nothing.
 */
VOID
NTAPI
SeDeassignPrimaryToken(
    _Inout_ PEPROCESS Process)
{
    PTOKEN OldToken;

    /* Remove the Token */
    OldToken = ObFastReplaceObject(&Process->Token, NULL);

    /* Mark the Old Token as free */
    OldToken->TokenInUse = FALSE;

    /* Dereference the Token */
    ObDereferenceObject(OldToken);
}

/**
 * @brief
 * Computes the length size of a SID.
 *
 * @param[in] Count
 * Total count of entries that have SIDs in them (that being PSID_AND_ATTRIBUTES in this context).
 *
 * @param[in] Src
 * Source that points to the attributes and SID entry structure.
 *
 * @return
 * Returns the total length of a SID size.
 */
ULONG
RtlLengthSidAndAttributes(
    _In_ ULONG Count,
    _In_ PSID_AND_ATTRIBUTES Src)
{
    ULONG i;
    ULONG uLength;

    PAGED_CODE();

    uLength = Count * sizeof(SID_AND_ATTRIBUTES);
    for (i = 0; i < Count; i++)
        uLength += RtlLengthSid(Src[i].Sid);

    return uLength;
}

/**
 * @brief
 * Finds the primary group and default owner entity based on the submitted primary group instance
 * and an access token.
 *
 * @param[in] Token
 * Access token to begin the search query of primary group and default owner.
 *
 * @param[in] PrimaryGroup
 * A primary group SID to be used for search query, determining if user & groups of a token
 * and the submitted primary group do match.
 *
 * @param[in] DefaultOwner
 * The default owner. If specified, it's used to determine if the token belongs to the actual user,
 * that is, being the owner himself.
 *
 * @param[out] PrimaryGroupIndex
 * Returns the primary group index.
 *
 * @param[out] DefaultOwnerIndex
 * Returns the default owner index.
 *
 * @return
 * Returns STATUS_SUCCESS if the find query operation has completed successfully and that at least one
 * search result is requested by the caller. STATUS_INVALID_PARAMETER is returned if the caller hasn't requested
 * any search result. STATUS_INVALID_OWNER is returned if the specified default user owner does not match with the other
 * user from the token. STATUS_INVALID_PRIMARY_GROUP is returned if the specified default primary group does not match with the
 * other group from the token.
 */
NTSTATUS
SepFindPrimaryGroupAndDefaultOwner(
    _In_ PTOKEN Token,
    _In_ PSID PrimaryGroup,
    _In_opt_ PSID DefaultOwner,
    _Out_opt_ PULONG PrimaryGroupIndex,
    _Out_opt_ PULONG DefaultOwnerIndex)
{
    ULONG i;

    /* We should return at least a search result */
    if (!PrimaryGroupIndex && !DefaultOwnerIndex)
        return STATUS_INVALID_PARAMETER;

    if (PrimaryGroupIndex)
    {
        /* Initialize with an invalid index */
        // Token->PrimaryGroup = NULL;
        *PrimaryGroupIndex = Token->UserAndGroupCount;
    }

    if (DefaultOwnerIndex)
    {
        if (DefaultOwner)
        {
            /* An owner is specified: check whether this is actually the user */
            if (RtlEqualSid(Token->UserAndGroups[0].Sid, DefaultOwner))
            {
                /*
                 * It's the user (first element in array): set it
                 * as the owner and stop the search for it.
                 */
                *DefaultOwnerIndex = 0;
                DefaultOwnerIndex = NULL;
            }
            else
            {
                /* An owner is specified: initialize with an invalid index */
                *DefaultOwnerIndex = Token->UserAndGroupCount;
            }
        }
        else
        {
            /*
             * No owner specified: set the user (first element in array)
             * as the owner and stop the search for it.
             */
            *DefaultOwnerIndex = 0;
            DefaultOwnerIndex = NULL;
        }
    }

    /* Validate and set the primary group and default owner indices */
    for (i = 0; i < Token->UserAndGroupCount; i++)
    {
        /* Stop the search if we have found what we searched for */
        if (!PrimaryGroupIndex && !DefaultOwnerIndex)
            break;

        if (DefaultOwnerIndex && DefaultOwner &&
            RtlEqualSid(Token->UserAndGroups[i].Sid, DefaultOwner) &&
            (Token->UserAndGroups[i].Attributes & SE_GROUP_OWNER))
        {
            /* Owner is found, stop the search for it */
            *DefaultOwnerIndex = i;
            DefaultOwnerIndex = NULL;
        }

        if (PrimaryGroupIndex &&
            RtlEqualSid(Token->UserAndGroups[i].Sid, PrimaryGroup))
        {
            /* Primary group is found, stop the search for it */
            // Token->PrimaryGroup = Token->UserAndGroups[i].Sid;
            *PrimaryGroupIndex = i;
            PrimaryGroupIndex = NULL;
        }
    }

    if (DefaultOwnerIndex)
    {
        if (*DefaultOwnerIndex == Token->UserAndGroupCount)
            return STATUS_INVALID_OWNER;
    }

    if (PrimaryGroupIndex)
    {
        if (*PrimaryGroupIndex == Token->UserAndGroupCount)
        // if (Token->PrimaryGroup == NULL)
            return STATUS_INVALID_PRIMARY_GROUP;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Internal private function that returns an opened handle
 * of an access token associated with a thread.
 *
 * @param[in] Thread
 * A pointer to a Executive thread. This parameter is used to
 * validate that the newly obtained thread in this function
 * hasn't diverged. This could potentially lead to a scenario
 * that we might get an access token from a different token
 * which is not what we want. The validation is performed
 * if the token has to copied and can't be opened directly.
 *
 * @param[in] ThreadHandle
 * A handle to a thread, of which an access token is to be opened
 * and given from that thread.
 *
 * @param[in] ThreadToken
 * A pointer to an access token associated with the specific thread.
 * The function assumes that the token is an impersonation one
 * prior the calling of this function.
 *
 * @param[in] DesiredAccess
 * The desired access rights for the access token.
 *
 * @param[in] HandleAttributes
 * Handle attributes of which they are used for the newly creation
 * of the opened thread token. The function assumes that they have
 * been validated prior the calling of this function.
 *
 * @param[in] EffectiveOnly
 * If set to TRUE, the function will copy a new access token with
 * privileges and groups that are effectively enabled. Any disabled
 * privilege or group is removed from the copied token. Otherwise
 * if set to FALSE, the function retains all the enabled and disabled
 * privielges and groups.
 *
 * @param[in] CopyOnOpen
 * If set to TRUE, it tells the function that the access token cannot
 * be directly opened due to the security impersonation info of the
 * associated thread being enforced. In this case the function will
 * make a copy of the said token by duplicating it. Otherwise if set
 * to FALSE, the function will just open the access token directly.
 *
 * @param[in] ImpersonationLevel
 * The security impersonation level, at which it is allowed to
 * access the token.
 *
 * @param[in] PreviousMode
 * The processor request level mode.
 *
 * @param[out] OpenedTokenHandle
 * A pointer to an opened access token handle associated with the
 * specific thread, returned to the caller. Initially this parameter
 * is set to NULL and if the function fails to open the thread's token,
 * it will stay NULL.
 *
 * @return
 * Returns STATUS_SUCCESS if the function has successfully opened the thread's
 * token. STATUS_OBJECT_TYPE_MISMATCH is returned if the obtained thread object
 * no longer matches with the other thread that has been obtained previously.
 * STATUS_NO_TOKEN is returned if the associated thread's process has no
 * primary access token. A failure NTSTATUS code is returned otherwise.
 */
static
NTSTATUS
SepOpenThreadToken(
    _In_ PETHREAD Thread,
    _In_ HANDLE ThreadHandle,
    _In_ PTOKEN ThreadToken,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG HandleAttributes,
    _In_ BOOLEAN EffectiveOnly,
    _In_ BOOLEAN CopyOnOpen,
    _In_ SECURITY_IMPERSONATION_LEVEL ImpersonationLevel,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PHANDLE OpenedTokenHandle)
{
    NTSTATUS Status;
    HANDLE TokenHandle;
    PETHREAD Thread2;
    OBJECT_ATTRIBUTES ObjectAttributes;
    PTOKEN NewToken, PrimaryToken;
    SECURITY_DESCRIPTOR SecurityDescriptor;
    PACL Dacl;

    PAGED_CODE();

    /* Assume no opened token handle at first */
    *OpenedTokenHandle = NULL;

    /* Check if we have to do a copy of the token on open or not */
    if (!CopyOnOpen)
    {
        /* Just open the thread's token directly */
        Status = ObOpenObjectByPointer(ThreadToken,
                                       HandleAttributes,
                                       NULL,
                                       DesiredAccess,
                                       SeTokenObjectType,
                                       PreviousMode,
                                       &TokenHandle);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Failed to open the thread's token object (Status 0x%lx)\n", Status);
            return Status;
        }

        /* Give it to caller */
        *OpenedTokenHandle = TokenHandle;
        return STATUS_SUCCESS;
    }

    /*
     * The caller asks to do a copy of that token whilst it's opened.
     * Obtain a thread object again but this time we have to obtain
     * it in our side, kernel mode, and request all the access needed
     * to do a copy of the token because the original thread only has
     * query access needed for access token validation.
     */
    Status = ObReferenceObjectByHandle(ThreadHandle,
                                       THREAD_ALL_ACCESS,
                                       PsThreadType,
                                       KernelMode,
                                       (PVOID*)&Thread2,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to reference the object thread (Status 0x%lx)\n", Status);
        return Status;
    }

    /* Check that one of the threads hasn't diverged */
    if (Thread != Thread2)
    {
        DPRINT1("One of the threads aren't the same (original thread 0x%p, thread 0x%p)\n", Thread, Thread2);
        ObDereferenceObject(Thread2);
        return STATUS_OBJECT_TYPE_MISMATCH;
    }

    /* Reference the primary token of the process' thread */
    PrimaryToken = PsReferencePrimaryToken(Thread2->ThreadsProcess);
    if (!PrimaryToken)
    {
        DPRINT1("Failed to reference the primary token of thread\n");
        ObDereferenceObject(Thread2);
        return STATUS_NO_TOKEN;
    }

    /* Create an impersonation DACL from the tokens we got */
    Status = SepCreateImpersonationTokenDacl(ThreadToken, PrimaryToken, &Dacl);
    ObFastDereferenceObject(&Thread2->ThreadsProcess->Token, PrimaryToken);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to create an impersonation token DACL (Status 0x%lx)\n", Status);
        ObDereferenceObject(Thread2);
        return Status;
    }

    /* Create a security descriptor with the DACL we got */
    Status = RtlCreateSecurityDescriptor(&SecurityDescriptor,
                                         SECURITY_DESCRIPTOR_REVISION);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to create a security descriptor (Status 0x%lx)\n", Status);
        ExFreePoolWithTag(Dacl, TAG_ACL);
        ObDereferenceObject(Thread2);
        return Status;
    }

    /* Attach the DACL to that security descriptor */
    Status = RtlSetDaclSecurityDescriptor(&SecurityDescriptor,
                                          TRUE,
                                          Dacl,
                                          FALSE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to set the DACL to the security descriptor (Status 0x%lx)\n", Status);
        ExFreePoolWithTag(Dacl, TAG_ACL);
        ObDereferenceObject(Thread2);
        return Status;
    }

    /*
     * Initialize the object attributes for the token we
     * are going to duplicate.
     */
    InitializeObjectAttributes(&ObjectAttributes,
                               NULL,
                               HandleAttributes,
                               NULL,
                               &SecurityDescriptor);

    /* Duplicate (copy) it now */
    Status = SepDuplicateToken(ThreadToken,
                               &ObjectAttributes,
                               EffectiveOnly,
                               TokenImpersonation,
                               ImpersonationLevel,
                               KernelMode,
                               &NewToken);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to duplicate the token (Status 0x%lx)\n", Status);
        ExFreePoolWithTag(Dacl, TAG_ACL);
        ObDereferenceObject(Thread2);
        return Status;
    }

    /* Insert that copied token into the handle now */
    ObReferenceObject(NewToken);
    Status = ObInsertObject(NewToken,
                            NULL,
                            DesiredAccess,
                            0,
                            NULL,
                            &TokenHandle);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to insert the token object (Status 0x%lx)\n", Status);
        ExFreePoolWithTag(Dacl, TAG_ACL);
        ObDereferenceObject(NewToken);
        ObDereferenceObject(Thread2);
        return Status;
    }

    /* We're almost done, free the DACL if we got one */
    ExFreePoolWithTag(Dacl, TAG_ACL);

    /* Impersonate the client finally */
    Status = PsImpersonateClient(Thread, NewToken, FALSE, EffectiveOnly, ImpersonationLevel);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to impersonate the client (Status 0x%lx)\n", Status);
        ObCloseHandle(TokenHandle, PreviousMode);
        ObDereferenceObject(NewToken);
        ObDereferenceObject(Thread2);
        return Status;
    }

    /* Give the newly opened token handle to caller */
    *OpenedTokenHandle = TokenHandle;
    ObDereferenceObject(NewToken);
    ObDereferenceObject(Thread2);
    return Status;
}

/**
 * @brief
 * Subtracts a token in exchange of duplicating a new one.
 *
 * @param[in] ParentToken
 * The parent access token for duplication.
 *
 * @param[out] Token
 * The new duplicated token.
 *
 * @param[in] InUse
 * Set this to TRUE if the token is about to be used immediately after the call execution
 * of this function, FALSE otherwise.
 *
 * @param[in] SessionId
 * Session ID for the token to be assigned.
 *
 * @return
 * Returns STATUS_SUCCESS if token subtracting and duplication have completed successfully.
 * A failure NTSTATUS code is returned otherwise.
 */
NTSTATUS
NTAPI
SeSubProcessToken(
    _In_ PTOKEN ParentToken,
    _Out_ PTOKEN *Token,
    _In_ BOOLEAN InUse,
    _In_ ULONG SessionId)
{
    PTOKEN NewToken;
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;

    /* Initialize the attributes and duplicate it */
    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = SepDuplicateToken(ParentToken,
                               &ObjectAttributes,
                               FALSE,
                               TokenPrimary,
                               ParentToken->ImpersonationLevel,
                               KernelMode,
                               &NewToken);
    if (NT_SUCCESS(Status))
    {
        /* Insert it */
        Status = ObInsertObject(NewToken,
                                NULL,
                                0,
                                0,
                                NULL,
                                NULL);
        if (NT_SUCCESS(Status))
        {
            /* Set the session ID */
            NewToken->SessionId = SessionId;
            NewToken->TokenInUse = InUse;

            /* Return the token */
            *Token = NewToken;
        }
    }

    /* Return status */
    return Status;
}

/**
 * @brief
 * Makes the primary token of a process created with a token (CreateProcessAsUser,
 * through the ReactOS-private ProcessRosAccessTokenCopy).
 *
 * @param[in] Token
 * The token, primary or impersonation (then of level SecurityImpersonation or above),
 * referenced by the caller, who has done every check of the assignment on it.
 *
 * @param[out] PrimaryToken
 * The primary copy, with one reference for the caller. It is what NtDuplicateToken
 * would make of the token for TokenPrimary without EffectiveOnly: the same user,
 * groups, privileges, restricting SIDs, default DACL, logon session, originating
 * logon session, parent token id and integrity level, a new token id; not in use.
 *
 * @return
 * STATUS_SUCCESS, or the failure of the copy.
 *
 * @remarks
 * The copy's own descriptor is made from the token itself: its owner, primary group
 * and default DACL, as Windows Server 2022 gives the token of a process created with
 * a token (measured: O:<owner>G:<primary group>D:<the default DACL>, then the query
 * entry of the Administrators when the default DACL has no entry for them, as for the
 * first process of a secondary logon). It does not depend on the caller, who therefore
 * gets no access to the copy that the token does not grant it.
 */
NTSTATUS
NTAPI
SeCopyTokenForNewProcess(
    _In_ PACCESS_TOKEN Token,
    _Out_ PACCESS_TOKEN *PrimaryToken)
{
    PTOKEN Source = (PTOKEN)Token;
    PTOKEN NewToken;
    OBJECT_ATTRIBUTES ObjectAttributes;
    SECURITY_SUBJECT_CONTEXT SubjectContext;
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    NTSTATUS Status;

    PAGED_CODE();

    *PrimaryToken = NULL;
    ASSERT(Source->TokenType == TokenPrimary || Source->ImpersonationLevel >= SecurityImpersonation);

    /* The descriptor of the copy, from the token as the subject */
    RtlZeroMemory(&SubjectContext, sizeof(SubjectContext));
    SubjectContext.PrimaryToken = Source;
    SubjectContext.ImpersonationLevel = SecurityAnonymous;
    Status = SeAssignSecurity(NULL,
                              NULL,
                              &Descriptor,
                              FALSE,
                              &SubjectContext,
                              &SeTokenObjectType->TypeInfo.GenericMapping,
                              PagedPool);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The descriptor of a token made from a default DACL also lets the Administrators query it (as ObAssignSecurity gives it) */
    Status = SeAssignTokenAdminQuery(&Descriptor, &SeTokenObjectType->TypeInfo.GenericMapping);
    if (!NT_SUCCESS(Status))
    {
        SeDeassignSecurity(&Descriptor);
        return Status;
    }

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, Descriptor);
    Status = SepDuplicateToken(Source,
                               &ObjectAttributes,
                               FALSE,
                               TokenPrimary,
                               SecurityAnonymous,   /* a primary token has no impersonation level */
                               KernelMode,
                               &NewToken);
    SeDeassignSecurity(&Descriptor);
    if (!NT_SUCCESS(Status))
        return Status;

    /* No handle: the reference of the creation is the caller's; on failure the object is gone */
    Status = ObInsertObject(NewToken, NULL, 0, 0, NULL, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    *PrimaryToken = NewToken;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Checks if the token is a child of the other token
 * of the current process that the calling thread is invoking this function.
 *
 * @param[in] Token
 * An access token to determine if it's a child or not.
 *
 * @param[out] IsChild
 * The returned boolean result.
 *
 * @return
 * Returns STATUS_SUCCESS when the function finishes its operation. STATUS_UNSUCCESSFUL is
 * returned if primary token of the current calling process couldn't be referenced otherwise.
 */
NTSTATUS
NTAPI
SeIsTokenChild(
    _In_ PTOKEN Token,
    _Out_ PBOOLEAN IsChild)
{
    PTOKEN ProcessToken;
    LUID ProcessTokenId, CallerParentId;

    /* Assume failure */
    *IsChild = FALSE;

    /* Reference the process token */
    ProcessToken = PsReferencePrimaryToken(PsGetCurrentProcess());
    if (!ProcessToken)
        return STATUS_UNSUCCESSFUL;

    /* Get its token ID */
    ProcessTokenId = ProcessToken->TokenId;

    /* Dereference the token */
    ObFastDereferenceObject(&PsGetCurrentProcess()->Token, ProcessToken);

    /* Get our parent token ID */
    CallerParentId = Token->ParentTokenId;

    /* Compare the token IDs */
    if (RtlEqualLuid(&CallerParentId, &ProcessTokenId))
        *IsChild = TRUE;

    /* Return success */
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Checks if the token is a sibling of the other token of
 * the current process that the calling thread is invoking this function.
 *
 * @param[in] Token
 * An access token to determine if it's a sibling or not.
 *
 * @param[out] IsSibling
 * The returned boolean result.
 *
 * @return
 * Returns STATUS_SUCCESS when the function finishes its operation. STATUS_UNSUCCESSFUL is
 * returned if primary token of the current calling process couldn't be referenced otherwise.
 */
NTSTATUS
NTAPI
SeIsTokenSibling(
    _In_ PTOKEN Token,
    _Out_ PBOOLEAN IsSibling)
{
    PTOKEN ProcessToken;
    LUID ProcessParentId, ProcessAuthId;
    LUID CallerParentId, CallerAuthId;

    /* Assume failure */
    *IsSibling = FALSE;

    /* Reference the process token */
    ProcessToken = PsReferencePrimaryToken(PsGetCurrentProcess());
    if (!ProcessToken)
        return STATUS_UNSUCCESSFUL;

    /* Get its parent and authentication IDs */
    ProcessParentId = ProcessToken->ParentTokenId;
    ProcessAuthId = ProcessToken->AuthenticationId;

    /* Dereference the token */
    ObFastDereferenceObject(&PsGetCurrentProcess()->Token, ProcessToken);

    /* Get our parent and authentication IDs */
    CallerParentId = Token->ParentTokenId;
    CallerAuthId = Token->AuthenticationId;

    /* Compare the token IDs */
    if (RtlEqualLuid(&CallerParentId, &ProcessParentId) &&
        RtlEqualLuid(&CallerAuthId, &ProcessAuthId))
    {
        *IsSibling = TRUE;
    }

    /* Return success */
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Returns the integrity level of the primary token of a process; FALSE (and the
 * level of an untrusted process) when the process has no primary token. The
 * process lock is taken to get the token: not to be called with it held.
 */
BOOLEAN
NTAPI
SeQueryProcessIntegrityLevel(
    _In_ PEPROCESS Process,
    _Out_ PULONG Level)
{
    PTOKEN ProcessToken;

    ProcessToken = PsReferencePrimaryToken(Process);
    if (!ProcessToken)
    {
        *Level = SECURITY_MANDATORY_UNTRUSTED_RID;
        return FALSE;
    }

    SepAcquireTokenLockShared(ProcessToken);
    *Level = ProcessToken->IntegrityLevel;
    SepReleaseTokenLock(ProcessToken);
    ObFastDereferenceObject(&Process->Token, ProcessToken);

    return TRUE;
}

ULONG
NTAPI
SeGetProcessIntegrityLevel(
    _In_ PEPROCESS Process)
{
    ULONG Level;

    /* A process without a token is untrusted */
    SeQueryProcessIntegrityLevel(Process, &Level);
    return Level;
}

/**
 * @brief
 * Returns the integrity level of the primary token of the current process.
 */
ULONG
NTAPI
SeGetCurrentProcessIntegrityLevel(VOID)
{
    return SeGetProcessIntegrityLevel(PsGetCurrentProcess());
}

/**
 * @brief
 * Returns the integrity level of the effective token of the current thread: the
 * impersonation token while the thread impersonates, the primary token of the
 * process otherwise; never above the level of the primary token.
 *
 * @remarks
 * Windows 10 22H2, measured: the module list (SystemModuleInformation) is refused
 * to a thread that impersonates a Low token inside a High process, so the
 * decision follows the impersonation token and not only the primary token.
 * The level of an impersonation token is bounded by the primary token: a process
 * that gets a token of a higher level (a pipe or RPC client, LogonUser) can only
 * impersonate it at Identification level here, and that copy keeps the higher
 * level, so taking it as it is would let a Low process raise itself. Not measured
 * on Windows: what a Low process impersonating a Medium token at Identification
 * level gets; this function answers the lower of the two levels, the safer answer.
 * Every measured cell (High, Medium, Low, High without privileges, High process
 * with a Low thread) gives the same level as the primary or impersonation token.
 */
ULONG
NTAPI
SeGetCurrentEffectiveIntegrityLevel(VOID)
{
    PTOKEN Token;
    TOKEN_TYPE TokenType;
    BOOLEAN EffectiveOnly;
    SECURITY_IMPERSONATION_LEVEL ImpersonationLevel;
    PEPROCESS Process = PsGetCurrentThread()->ThreadsProcess;
    ULONG Level;

    PAGED_CODE();

    Token = PsReferenceEffectiveToken(PsGetCurrentThread(),
                                      &TokenType,
                                      &EffectiveOnly,
                                      &ImpersonationLevel);
    if (!Token)
        return SECURITY_MANDATORY_UNTRUSTED_RID;

    SepAcquireTokenLockShared(Token);
    Level = Token->IntegrityLevel;
    SepReleaseTokenLock(Token);
    if (TokenType == TokenPrimary)
        ObFastDereferenceObject(&Process->Token, Token);
    else
        ObDereferenceObject(Token);

    /* An impersonation token never raises the level above that of the process */
    if (TokenType != TokenPrimary)
        Level = min(Level, SeGetProcessIntegrityLevel(Process));

    return Level;
}

/**
 * @brief
 * Whether a token has an enabled privilege other than SeChangeNotifyPrivilege,
 * that is one that a process below Medium integrity could not enable itself
 * (see SepPrivilegeUsableAtIntegrity).
 *
 * @remarks
 * Windows Server 2022, measured: this is what decides whether a process of
 * Low or Untrusted integrity can get a duplicate of a token that it can change
 * (NtDuplicateToken). A High token with SeImpersonatePrivilege,
 * SeCreateGlobalPrivilege, SeDebugPrivilege or SeTimeZonePrivilege enabled
 * (each of them alone) is limited, the same token with those privileges
 * disabled or deleted is not, and neither are a token that holds only
 * SeChangeNotifyPrivilege nor a Medium token of a standard user.
 *
 * @param[in] Token
 * The token to look at; it is locked here.
 */
BOOLEAN
NTAPI
SeTokenHasEnabledPrivilegeBeyondChangeNotify(
    _In_ PTOKEN Token)
{
    BOOLEAN Found = FALSE;
    ULONG i;

    PAGED_CODE();

    SepAcquireTokenLockShared(Token);
    for (i = 0; i < Token->PrivilegeCount; i++)
    {
        if ((Token->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) &&
            !RtlEqualLuid(&Token->Privileges[i].Luid, &SeChangeNotifyPrivilege))
        {
            Found = TRUE;
            break;
        }
    }
    SepReleaseTokenLock(Token);

    return Found;
}

/**
 * @brief
 * Whether a token has a higher integrity level than the primary token of
 * the current process.
 *
 * @remarks
 * A child or a sibling of the caller's token may be assigned as a primary
 * token without SeAssignPrimaryTokenPrivilege, but not one of a higher
 * level: measured on Windows Server 2022, a Low or Untrusted process that
 * duplicates the token of its High or Medium parent (a sibling of its own)
 * gets ERROR_PRIVILEGE_NOT_HELD from CreateProcessAsUser, while a duplicate
 * lowered to its own level starts. A token at the caller's level or below
 * stays assignable.
 *
 * @param[in] Token
 * The token to compare.
 *
 * @return
 * TRUE if the token's integrity level is above the process token's.
 */
BOOLEAN
NTAPI
SeIsTokenAboveProcessIntegrity(
    _In_ PTOKEN Token)
{
    PTOKEN ProcessToken;
    ULONG ProcessLevel, TokenLevel;

    ProcessToken = PsReferencePrimaryToken(PsGetCurrentProcess());
    if (!ProcessToken)
        return TRUE;

    SepAcquireTokenLockShared(ProcessToken);
    ProcessLevel = ProcessToken->IntegrityLevel;
    SepReleaseTokenLock(ProcessToken);
    ObFastDereferenceObject(&PsGetCurrentProcess()->Token, ProcessToken);

    SepAcquireTokenLockShared(Token);
    TokenLevel = Token->IntegrityLevel;
    SepReleaseTokenLock(Token);

    return TokenLevel > ProcessLevel;
}

/**
 * @brief
 * Copies an existing access token (technically duplicating a new one).
 *
 * @param[in] Token
 * Token to copy.
 *
 * @param[in] Level
 * Impersonation security level to assign to the newly copied token.
 *
 * @param[in] PreviousMode
 * Processor request level mode.
 *
 * @param[out] NewToken
 * The newly copied token.
 *
 * @return
 * Returns STATUS_SUCCESS when token copying has finished successfully. A failure
 * NTSTATUS code is returned otherwise.
 */
NTSTATUS
NTAPI
SeCopyClientToken(
    _In_ PACCESS_TOKEN Token,
    _In_ SECURITY_IMPERSONATION_LEVEL Level,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PACCESS_TOKEN* NewToken)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;

    PAGED_CODE();

    InitializeObjectAttributes(&ObjectAttributes,
                               NULL,
                               0,
                               NULL,
                               NULL);

    Status = SepDuplicateToken(Token,
                               &ObjectAttributes,
                               FALSE,
                               TokenImpersonation,
                               Level,
                               PreviousMode,
                               (PTOKEN*)NewToken);

    return Status;
}

/**
 * @brief
 * Determines if a token is a sandbox inert token or not,
 * based upon the token flags.
 *
 * @param[in] Token
 * A valid access token to determine if such token is inert.
 *
 * @return
 * Returns TRUE if the token is inert, FALSE otherwise.
 */
BOOLEAN
NTAPI
SeTokenIsInert(
    _In_ PTOKEN Token)
{
    PAGED_CODE();

    return (((PTOKEN)Token)->TokenFlags & TOKEN_SANDBOX_INERT) != 0;
}

/**
 * @brief
 * Internal function that deals with access token object destruction and deletion.
 * The function is used solely by the object manager mechanism that handles the life
 * management of a token object.
 *
 * @param[in] ObjectBody
 * The object body that represents an access token object.
 *
 * @return
 * Nothing.
 */
VOID
NTAPI
SepDeleteToken(
    _In_ PVOID ObjectBody)
{
    NTSTATUS Status;
    PTOKEN AccessToken = (PTOKEN)ObjectBody;

    DPRINT("SepDeleteToken()\n");

    /* Drop the lowbox data of an AppContainer token */
    if (AccessToken->Lowbox)
        SepDereferenceLowbox(AccessToken->Lowbox);

    /* Remove the referenced logon session from token */
    if (AccessToken->LogonSession)
    {
        Status = SepRmRemoveLogonSessionFromToken(AccessToken);
        if (!NT_SUCCESS(Status))
        {
            /* Something seriously went wrong */
            DPRINT1("SepDeleteToken(): Failed to remove the logon session from token (Status: 0x%lx)\n", Status);
            return;
        }
    }

    /* Dereference the logon session */
    if ((AccessToken->TokenFlags & TOKEN_SESSION_NOT_REFERENCED) == 0)
        SepRmDereferenceLogonSession(&AccessToken->AuthenticationId);

    /* Delete the token lock */
    if (AccessToken->TokenLock)
        SepDeleteTokenLock(AccessToken);

    /* Delete the dynamic information area */
    if (AccessToken->DynamicPart)
        ExFreePoolWithTag(AccessToken->DynamicPart, TAG_TOKEN_DYNAMIC);
}

/* MANDATORY LABEL ***********************************************************/

/*
 * Tokens carry a mandatory integrity level, and token objects a mandatory
 * label, as on NT 6. The level and the label are stored and reported
 * (TokenIntegrityLevel, LABEL_SECURITY_INFORMATION); access checks do not
 * enforce mandatory integrity policy yet. The level is Token->IntegrityLevel;
 * an integrity group in the token, when the creator gave one, is kept at the
 * same level.
 */

static SID_IDENTIFIER_AUTHORITY SepMandatoryLabelAuthority = {SECURITY_MANDATORY_LABEL_AUTHORITY};

/* Whether a SID is a mandatory label SID (S-1-16-RID); returns its RID */
BOOLEAN
NTAPI
SepIsMandatoryLabelSid(
    _In_ PSID Sid,
    _Out_opt_ PULONG Rid)
{
    PISID LabelSid = Sid;

    if (LabelSid->Revision != SID_REVISION ||
        LabelSid->SubAuthorityCount != 1 ||
        RtlCompareMemory(&LabelSid->IdentifierAuthority,
                         &SepMandatoryLabelAuthority,
                         sizeof(SID_IDENTIFIER_AUTHORITY)) != sizeof(SID_IDENTIFIER_AUTHORITY))
    {
        return FALSE;
    }

    if (Rid)
        *Rid = LabelSid->SubAuthority[0];
    return TRUE;
}

/* Writes the mandatory label SID S-1-16-Rid into a buffer of SEP_MANDATORY_LABEL_SID_LENGTH bytes */
VOID
NTAPI
SepInitializeMandatoryLabelSid(
    _Out_writes_bytes_(SEP_MANDATORY_LABEL_SID_LENGTH) PSID Sid,
    _In_ ULONG Rid)
{
    RtlInitializeSid(Sid, &SepMandatoryLabelAuthority, 1);
    *RtlSubAuthoritySid(Sid, 0) = Rid;
}

/*
 * The level of a new token: an integrity group given by the creator, else
 * what an NT 6 system without UAC gives: system for the service accounts,
 * untrusted for anonymous, high for administrators, medium for others.
 */
ULONG
NTAPI
SepComputeIntegrityLevel(
    _In_ PTOKEN Token)
{
    PSID User = Token->UserAndGroups[0].Sid;
    ULONG Rid;
    ULONG i;

    for (i = 1; i < Token->UserAndGroupCount; i++)
    {
        if ((Token->UserAndGroups[i].Attributes & SE_GROUP_INTEGRITY) &&
            SepIsMandatoryLabelSid(Token->UserAndGroups[i].Sid, &Rid))
        {
            return Rid;
        }
    }

    if (RtlEqualSid(User, SeLocalSystemSid) ||
        RtlEqualSid(User, SeLocalServiceSid) ||
        RtlEqualSid(User, SeNetworkServiceSid))
    {
        return SECURITY_MANDATORY_SYSTEM_RID;
    }

    if (RtlEqualSid(User, SeAnonymousLogonSid))
        return SECURITY_MANDATORY_UNTRUSTED_RID;

    /*
     * A token is High integrity only if the Administrators group is present
     * AND effective (enabled and not deny-only). TOKEN_HAS_ADMIN_GROUP must
     * not be used here: it is set whenever the Administrators SID is merely
     * present at token creation, even when the group is disabled or deny-only
     * (as a filtered or UAC-limited token has it). Honouring the actual group
     * attributes keeps such a token at Medium integrity instead of wrongly
     * granting it High. (T125)
     */
    for (i = 1; i < Token->UserAndGroupCount; i++)
    {
        if ((Token->UserAndGroups[i].Attributes & SE_GROUP_ENABLED) &&
            !(Token->UserAndGroups[i].Attributes & SE_GROUP_USE_FOR_DENY_ONLY) &&
            RtlEqualSid(Token->UserAndGroups[i].Sid, SeAliasAdminsSid))
        {
            return SECURITY_MANDATORY_HIGH_RID;
        }
    }

    return SECURITY_MANDATORY_MEDIUM_RID;
}

/*
 * Checks a mandatory label ACE before anything reads or copies its SID.
 * An ACE that cannot hold its SID, or whose size breaks ACL alignment, is
 * STATUS_INVALID_ACL. A whole ACE whose SID is not a mandatory label, or
 * whose mask has bits beyond the label policies, is STATUS_INVALID_PARAMETER,
 * as NT 6 reports for such a label at process and thread creation.
 */
NTSTATUS
NTAPI
SepValidateLabelAce(
    _In_ PACE_HEADER Header,
    _Out_opt_ PULONG Rid)
{
    PSYSTEM_MANDATORY_LABEL_ACE Ace = (PSYSTEM_MANDATORY_LABEL_ACE)Header;
    PISID Sid = (PISID)&Ace->SidStart;

    ASSERT(Header->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE);
    if ((Header->AceSize % sizeof(ULONG)) ||
        Header->AceSize < FIELD_OFFSET(SYSTEM_MANDATORY_LABEL_ACE, SidStart) +
                          FIELD_OFFSET(SID, SubAuthority) ||
        Sid->Revision != SID_REVISION ||
        Sid->SubAuthorityCount > SID_MAX_SUB_AUTHORITIES ||
        Header->AceSize < FIELD_OFFSET(SYSTEM_MANDATORY_LABEL_ACE, SidStart) +
                          RtlLengthRequiredSid(Sid->SubAuthorityCount))
    {
        return STATUS_INVALID_ACL;
    }

    if (!SepIsMandatoryLabelSid((PSID)Sid, Rid) ||
        (Ace->Mask & ~SYSTEM_MANDATORY_LABEL_VALID_MASK))
    {
        return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

/*
 * The labels of a descriptor: whether its SACL holds mandatory label ACEs,
 * and the highest level and its policy among them. A SACL may hold several
 * (Windows keeps them all); one that is malformed makes the descriptor
 * invalid.
 */
NTSTATUS
NTAPI
SepGetDescriptorLabel(
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _Out_ PBOOLEAN HasLabel,
    _Out_opt_ PULONG LabelLevel,
    _Out_opt_ PACCESS_MASK LabelPolicy)
{
    PSYSTEM_MANDATORY_LABEL_ACE Ace;
    BOOLEAN Present, Defaulted;
    PACE_HEADER Entry;
    PACL Sacl = NULL;
    ULONG Rid, MaxRid = 0, i;
    ACCESS_MASK Policy = 0;
    SEP_ACE_CURSOR Cursor;

    *HasLabel = FALSE;
    if (!NT_SUCCESS(RtlGetSaclSecurityDescriptor(SecurityDescriptor, &Present, &Sacl, &Defaulted)) ||
        !Present || !Sacl)
    {
        return STATUS_SUCCESS;
    }

    SepInitAceCursor(&Cursor, Sacl);
    for (i = 0; i < Sacl->AceCount; i++)
    {
        if (!SepNextAce(&Cursor, (PVOID*)&Entry))
            return STATUS_INVALID_ACL;
        if (Entry->AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
            continue;

        Ace = (PSYSTEM_MANDATORY_LABEL_ACE)Entry;
        if (!NT_SUCCESS(SepValidateLabelAce(Entry, &Rid)))
            return STATUS_INVALID_ACL;
        if (!*HasLabel || Rid > MaxRid)
        {
            MaxRid = Rid;
            Policy = Ace->Mask;
        }
        *HasLabel = TRUE;
    }

    if (*HasLabel)
    {
        if (LabelLevel)
            *LabelLevel = MaxRid;
        if (LabelPolicy)
            *LabelPolicy = Policy;
    }
    return STATUS_SUCCESS;
}

/*
 * Whether a descriptor holds a label of the object itself (not inherit-only)
 * above Level. The caller has validated the labels (SepGetDescriptorLabel).
 */
BOOLEAN
NTAPI
SepDescriptorHasObjectLabelAbove(
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _In_ ULONG Level)
{
    BOOLEAN Present, Defaulted;
    PACE_HEADER Entry;
    PACL Sacl = NULL;
    ULONG Rid, i;
    SEP_ACE_CURSOR Cursor;

    if (!NT_SUCCESS(RtlGetSaclSecurityDescriptor(SecurityDescriptor, &Present, &Sacl, &Defaulted)) ||
        !Present || !Sacl)
    {
        return FALSE;
    }

    SepInitAceCursor(&Cursor, Sacl);
    for (i = 0; i < Sacl->AceCount; i++)
    {
        if (!SepNextAce(&Cursor, (PVOID*)&Entry))
            break;
        if (Entry->AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE || (Entry->AceFlags & INHERIT_ONLY_ACE))
            continue;
        if (NT_SUCCESS(SepValidateLabelAce(Entry, &Rid)) && Rid > Level)
            return TRUE;
    }
    return FALSE;
}

/*
 * A caller may set a mandatory label up to its own level; above that it
 * needs SeRelabelPrivilege, as on NT 6. Checked for every label in a
 * descriptor that is about to be set with LABEL_SECURITY_INFORMATION (the
 * highest one decides).
 */
NTSTATUS
NTAPI
SeCheckLabelChange(
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _In_ KPROCESSOR_MODE AccessMode)
{
    SECURITY_SUBJECT_CONTEXT SubjectContext;
    PTOKEN CallerToken;
    ULONG Rid, CallerLevel;
    BOOLEAN HasLabel;
    NTSTATUS Status;

    PAGED_CODE();

    Status = SepGetDescriptorLabel(SecurityDescriptor, &HasLabel, &Rid, NULL);
    if (!NT_SUCCESS(Status) || !HasLabel || AccessMode == KernelMode)
        return Status;

    SeCaptureSubjectContext(&SubjectContext);
    CallerToken = SeQuerySubjectContextToken(&SubjectContext);
    SepAcquireTokenLockShared(CallerToken);
    CallerLevel = CallerToken->IntegrityLevel;
    SepReleaseTokenLock(CallerToken);
    SeReleaseSubjectContext(&SubjectContext);

    if (Rid > CallerLevel && !SeSinglePrivilegeCheck(SeRelabelPrivilege, AccessMode))
        return STATUS_INVALID_LABEL;
    return STATUS_SUCCESS;
}

static
NTSTATUS
SepAssignObjectLabelLevel(
    _In_ ULONG Level,
    _In_ ACCESS_MASK Policy,
    _Inout_ PSECURITY_DESCRIPTOR *SecurityDescriptor,
    _In_ PGENERIC_MAPPING GenericMapping);

/*
 * Add a default mandatory label from the supplied token unless the descriptor
 * already supplies one. Token objects use NO_WRITE_UP; process and thread
 * objects also use NO_READ_UP. The ordinary descriptor query/set path owns
 * the label after assignment.
 */
NTSTATUS
NTAPI
SeAssignObjectLabel(
    _In_ PTOKEN Token,
    _In_ ACCESS_MASK Policy,
    _Inout_ PSECURITY_DESCRIPTOR *SecurityDescriptor,
    _In_ PGENERIC_MAPPING GenericMapping)
{
    ULONG Level;

    PAGED_CODE();

    SepAcquireTokenLockShared(Token);
    Level = Token->IntegrityLevel;
    SepReleaseTokenLock(Token);
    return SepAssignObjectLabelLevel(Level, Policy, SecurityDescriptor, GenericMapping);
}

/*
 * The descriptor of a token whose DACL the kernel derived from the default DACL of the creating
 * token gets one more entry at the end, (A;;TOKEN_QUERY;;;BA), unless an entry (of any type) for
 * the Administrators is there already. Measured on Windows Server 2022 with default DACLs of a
 * token changed in turn (a descendant of an administrator's, a standard user's and a service's
 * process): SY and the owner or account entries are mapped as they are, BA TOKEN_QUERY follows
 * when the default DACL has no BA entry (a deny, RC only, read and TOKEN_QUERY entries all keep
 * it away); a descriptor given by the caller is not touched.
 */
NTSTATUS
NTAPI
SeAssignTokenAdminQuery(
    _Inout_ PSECURITY_DESCRIPTOR *SecurityDescriptor,
    _In_ PGENERIC_MAPPING GenericMapping)
{
    SECURITY_INFORMATION Information = DACL_SECURITY_INFORMATION;
    PSECURITY_DESCRIPTOR NewDescriptor = *SecurityDescriptor;
    SECURITY_DESCRIPTOR Modification;
    BOOLEAN Present, Defaulted;
    SEP_ACE_CURSOR Cursor;
    PACE_HEADER Header;
    PACL Dacl, NewDacl;
    ULONG i, AceBytes = 0, Size;
    NTSTATUS Status;

    PAGED_CODE();

    Status = RtlGetDaclSecurityDescriptor(NewDescriptor, &Present, &Dacl, &Defaulted);
    if (!NT_SUCCESS(Status))
        return Status;
    /* No DACL, or a NULL one: everybody has every right already */
    if (!Present || Dacl == NULL)
        return STATUS_SUCCESS;

    SepInitAceCursor(&Cursor, Dacl);
    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!SepNextAce(&Cursor, (PVOID *)&Header))
            return STATUS_SUCCESS;
        AceBytes += Header->AceSize;
        if ((Header->AceType == ACCESS_ALLOWED_ACE_TYPE || Header->AceType == ACCESS_DENIED_ACE_TYPE) &&
            RtlEqualSid((PSID)&((PACCESS_ALLOWED_ACE)Header)->SidStart, SeAliasAdminsSid))
        {
            return STATUS_SUCCESS;
        }
    }

    Size = sizeof(ACL) + AceBytes + FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(SeAliasAdminsSid);
    Size = ALIGN_UP(Size, ULONG);
    NewDacl = ExAllocatePoolWithTag(PagedPool, Size, TAG_ACL);
    if (!NewDacl)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = RtlCreateAcl(NewDacl, Size, ACL_REVISION);
    if (NT_SUCCESS(Status) && AceBytes != 0)
        Status = RtlAddAce(NewDacl, ACL_REVISION, MAXULONG, Dacl + 1, AceBytes);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(NewDacl, ACL_REVISION, TOKEN_QUERY, SeAliasAdminsSid);
    if (NT_SUCCESS(Status))
        Status = RtlCreateSecurityDescriptor(&Modification, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&Modification, TRUE, NewDacl, FALSE);
    if (NT_SUCCESS(Status))
        Status = SeSetSecurityDescriptorInfoEx(NULL, &Information, &Modification, &NewDescriptor, 0, PagedPool, GenericMapping);
    ExFreePoolWithTag(NewDacl, TAG_ACL);
    if (!NT_SUCCESS(Status))
        return Status;

    SeDeassignSecurity(SecurityDescriptor);
    *SecurityDescriptor = NewDescriptor;
    return STATUS_SUCCESS;
}

static
NTSTATUS
SepAssignObjectLabelLevel(
    _In_ ULONG Level,
    _In_ ACCESS_MASK Policy,
    _Inout_ PSECURITY_DESCRIPTOR *SecurityDescriptor,
    _In_ PGENERIC_MAPPING GenericMapping)
{
    ULONG AclBuffer[(sizeof(ACL) + SEP_LABEL_ACE_SIZE + sizeof(ULONG) - 1) / sizeof(ULONG)];
    SECURITY_INFORMATION Information = LABEL_SECURITY_INFORMATION;
    PSECURITY_DESCRIPTOR NewDescriptor = *SecurityDescriptor;
    SECURITY_DESCRIPTOR Label;
    PSYSTEM_MANDATORY_LABEL_ACE Ace;
    PACL Sacl = (PACL)AclBuffer;
    BOOLEAN HasLabel;
    NTSTATUS Status;

    PAGED_CODE();

    Status = SepGetDescriptorLabel(NewDescriptor, &HasLabel, NULL, NULL);
    if (!NT_SUCCESS(Status) || HasLabel)
        return Status;

    RtlZeroMemory(AclBuffer, sizeof(AclBuffer));
    Status = RtlCreateAcl(Sacl, sizeof(AclBuffer), ACL_REVISION);
    if (!NT_SUCCESS(Status))
        return Status;
    Ace = (PSYSTEM_MANDATORY_LABEL_ACE)(Sacl + 1);
    Ace->Header.AceType = SYSTEM_MANDATORY_LABEL_ACE_TYPE;
    Ace->Header.AceFlags = 0;
    Ace->Header.AceSize = SEP_LABEL_ACE_SIZE;
    Ace->Mask = Policy;
    SepInitializeMandatoryLabelSid((PSID)&Ace->SidStart, Level);
    Sacl->AceCount = 1;

    RtlCreateSecurityDescriptor(&Label, SECURITY_DESCRIPTOR_REVISION);
    RtlSetSaclSecurityDescriptor(&Label, TRUE, Sacl, FALSE);

    /* A new descriptor with the label merged into the SACL replaces the one given */
    Status = SeSetSecurityDescriptorInfoEx(NULL, &Information, &Label, &NewDescriptor, 0, PagedPool, GenericMapping);
    if (!NT_SUCCESS(Status))
        return Status;

    SeDeassignSecurity(SecurityDescriptor);
    *SecurityDescriptor = NewDescriptor;
    return STATUS_SUCCESS;
}

/*
 * Process and thread creation imposes both policies, also on explicit labels.
 * The owner token is the new process's own token or the owning process's
 * primary token of a new thread; the creator token is the creator's primary
 * token. An explicit label may not exceed the creator's level without
 * SeRelabelPrivilege; the default label takes the lower of the two levels,
 * as Server 2008 R2 does for a thread created in another process.
 */
NTSTATUS
NTAPI
SeAssignProcessObjectLabel(
    _In_ PTOKEN OwnerToken,
    _In_ PTOKEN CreatorToken,
    _Inout_ PSECURITY_DESCRIPTOR *SecurityDescriptor,
    _In_ PGENERIC_MAPPING GenericMapping)
{
    const ACCESS_MASK Policy = SYSTEM_MANDATORY_LABEL_NO_WRITE_UP |
                               SYSTEM_MANDATORY_LABEL_NO_READ_UP;
    BOOLEAN HasLabel, Present, Defaulted;
    ULONG Level, OwnerLevel, CreatorLevel, Index;
    PACL Sacl;
    PACE_HEADER Header;
    NTSTATUS Status;
    SEP_ACE_CURSOR Cursor;
    BOOLEAN Found;

    PAGED_CODE();

    SepAcquireTokenLockShared(OwnerToken);
    OwnerLevel = OwnerToken->IntegrityLevel;
    SepReleaseTokenLock(OwnerToken);
    SepAcquireTokenLockShared(CreatorToken);
    CreatorLevel = CreatorToken->IntegrityLevel;
    SepReleaseTokenLock(CreatorToken);

    Status = SepGetDescriptorLabel(*SecurityDescriptor, &HasLabel, &Level, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    if (HasLabel && Level > CreatorLevel &&
        !SeSinglePrivilegeCheck(SeRelabelPrivilege, ExGetPreviousMode()))
    {
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    Status = SepAssignObjectLabelLevel(min(OwnerLevel, CreatorLevel), Policy,
                                       SecurityDescriptor, GenericMapping);
    if (!NT_SUCCESS(Status)) return Status;

    RtlGetSaclSecurityDescriptor(*SecurityDescriptor, &Present, &Sacl, &Defaulted);
    ASSERT(Present && Sacl);
    SepInitAceCursor(&Cursor, Sacl);
    for (Index = 0; Index < Sacl->AceCount; ++Index)
    {
        Found = SepNextAce(&Cursor, (PVOID *)&Header);
        ASSERT(Found);
        if (!Found)
            break;
        if (Header->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
            ((PSYSTEM_MANDATORY_LABEL_ACE)Header)->Mask |= Policy;
    }
    ((PISECURITY_DESCRIPTOR)*SecurityDescriptor)->Control |= SE_SACL_AUTO_INHERITED;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Internal function that initializes critical kernel data for access
 * token implementation in SRM.
 *
 * @return
 * Nothing.
 */
CODE_SEG("INIT")
VOID
NTAPI
SepInitializeTokenImplementation(VOID)
{
    UNICODE_STRING Name;
    OBJECT_TYPE_INITIALIZER ObjectTypeInitializer;

    DPRINT("Creating Token Object Type\n");

    /* Initialize the Token type */
    RtlZeroMemory(&ObjectTypeInitializer, sizeof(ObjectTypeInitializer));
    RtlInitUnicodeString(&Name, L"Token");
    ObjectTypeInitializer.Length = sizeof(ObjectTypeInitializer);
    ObjectTypeInitializer.InvalidAttributes = OBJ_OPENLINK;
    ObjectTypeInitializer.SecurityRequired = TRUE;
    ObjectTypeInitializer.DefaultPagedPoolCharge = sizeof(TOKEN);
    ObjectTypeInitializer.GenericMapping = (NtMajorVersion >= 6) ? SepTokenMappingNt6 :
                                                                   SepTokenMapping;
    ObjectTypeInitializer.PoolType = PagedPool;
    ObjectTypeInitializer.ValidAccessMask = TOKEN_ALL_ACCESS;
    ObjectTypeInitializer.UseDefaultObject = TRUE;
    ObjectTypeInitializer.DeleteProcedure = SepDeleteToken;
    ObCreateObjectType(&Name, &ObjectTypeInitializer, NULL, &SeTokenObjectType);
}

/**
 * @brief
 * Assigns a primary access token to a given process.
 *
 * @param[in] Process
 * Process where the token is about to be assigned.
 *
 * @param[in] Token
 * The token to be assigned.
 *
 * @return
 * Nothing.
 */
VOID
NTAPI
SeAssignPrimaryToken(
    _In_ PEPROCESS Process,
    _In_ PTOKEN Token)
{
    PAGED_CODE();

    /* Sanity checks */
    ASSERT(Token->TokenType == TokenPrimary);
    ASSERT(!Token->TokenInUse);

    /* Clean any previous token */
    if (Process->Token.Object) SeDeassignPrimaryToken(Process);

    /* Set the new token */
    ObReferenceObject(Token);
    Token->TokenInUse = TRUE;
    ObInitializeFastReference(&Process->Token, Token);
}

/**
 * @brief
 * Retrieves token control information.
 *
 * @param[in] _Token
 * A valid token object.
 *
 * @param[out] SecurityDescriptor
 * The returned token control information.
 *
 * @return
 * Nothing.
 */
VOID
NTAPI
SeGetTokenControlInformation(
    _In_ PACCESS_TOKEN _Token,
    _Out_ PTOKEN_CONTROL TokenControl)
{
    PTOKEN Token = _Token;
    PAGED_CODE();

    /* Capture the main fields */
    TokenControl->AuthenticationId = Token->AuthenticationId;
    TokenControl->TokenId = Token->TokenId;
    TokenControl->TokenSource = Token->TokenSource;

    /* Lock the token */
    SepAcquireTokenLockShared(Token);

    /* Capture the modified ID */
    TokenControl->ModifiedId = Token->ModifiedId;

    /* Unlock it */
    SepReleaseTokenLock(Token);
}

/**
 * @brief
 * Creates the system process token.
 *
 * @return
 * Returns the system process token if the operations have
 * completed successfully.
 */
CODE_SEG("INIT")
PTOKEN
NTAPI
SepCreateSystemProcessToken(VOID)
{
    ULONG GroupAttributes, OwnerAttributes;
    LARGE_INTEGER Expiration;
    SID_AND_ATTRIBUTES UserSid;
    ULONG GroupsLength;
    PSID PrimaryGroup;
    OBJECT_ATTRIBUTES ObjectAttributes;
    PSID Owner;
    PTOKEN Token;
    NTSTATUS Status;

    /* Don't ever expire */
    Expiration.QuadPart = -1;

    /* All groups mandatory and enabled */
    GroupAttributes = SE_GROUP_ENABLED | SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT;
    OwnerAttributes = SE_GROUP_ENABLED | SE_GROUP_OWNER | SE_GROUP_ENABLED_BY_DEFAULT;

    /* User is Local System */
    UserSid.Sid = SeLocalSystemSid;
    UserSid.Attributes = 0;

    /* Primary group is Local System */
    PrimaryGroup = SeLocalSystemSid;

    /* Owner is Administrators */
    Owner = SeAliasAdminsSid;

    /* Groups are Administrators, World, and Authenticated Users */
    SID_AND_ATTRIBUTES Groups[] =
    {
        {SeAliasAdminsSid, OwnerAttributes},
        {SeWorldSid, GroupAttributes},
        {SeAuthenticatedUsersSid, GroupAttributes},
        {SeLocalSid, SE_GROUP_ENABLED} // HACK: Temporarily add the local group. See CORE-18250.
    };
    GroupsLength = sizeof(SID_AND_ATTRIBUTES) +
                   SeLengthSid(Groups[0].Sid) +
                   SeLengthSid(Groups[1].Sid) +
                   SeLengthSid(Groups[2].Sid) +
                   SeLengthSid(Groups[3].Sid); // HACK
    ASSERT(GroupsLength <= (sizeof(Groups) * sizeof(ULONG)));

    /* Setup the privileges */
    LUID_AND_ATTRIBUTES Privileges[] =
    {
        {SeTcbPrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeCreateTokenPrivilege, 0},
        {SeTakeOwnershipPrivilege, 0},
        {SeCreatePagefilePrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeLockMemoryPrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeAssignPrimaryTokenPrivilege, 0},
        {SeIncreaseQuotaPrivilege, 0},
        {SeIncreaseBasePriorityPrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeCreatePermanentPrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeDebugPrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeAuditPrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeSecurityPrivilege, 0},
        {SeSystemEnvironmentPrivilege, 0},
        {SeChangeNotifyPrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeBackupPrivilege, 0},
        {SeRestorePrivilege, 0},
        {SeShutdownPrivilege, 0},
        {SeLoadDriverPrivilege, 0},
        {SeProfileSingleProcessPrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeSystemtimePrivilege, 0},
        {SeUndockPrivilege, 0},
        {SeManageVolumePrivilege, 0},
        {SeImpersonatePrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeCreateGlobalPrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeTimeZonePrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        /* The token of LocalSystem holds these two on Windows Server 2022 (measured), enabled */
        {SeIncreaseWorkingSetPrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        {SeDelegateSessionUserImpersonatePrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
        /* Services and installers that run as Local System create symbolic links (Office, MSI, ...) */
        {SeCreateSymbolicLinkPrivilege, SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED},
    };

    /*
     * The descriptor of the token object of the System process: only the local
     * system is granted anything. Windows Server 2022, measured: the System
     * process's token (and the Registry process's) is
     * O:BAG:SYD:(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;SY)S:AI(ML;;NW;;;SI), without
     * the Administrators ACE (A;;CCDCLCSWRPRC;;;BA) of the tokens of the other
     * system processes (smss, csrss, wininit, winlogon, services, lsass), so an
     * elevated administrator gets READ_CONTROL on it and nothing else: the
     * owner's implicit right (the owner is Administrators) and the System
     * label that denies the write rights. The label is added with the token.
     */
    {
        UCHAR AclBuffer[sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + 16];
        SECURITY_DESCRIPTOR SystemSd;
        PACL SystemAcl = (PACL)AclBuffer;

        Status = RtlCreateAcl(SystemAcl, sizeof(AclBuffer), ACL_REVISION);
        ASSERT(NT_SUCCESS(Status));
        Status = RtlAddAccessAllowedAce(SystemAcl, ACL_REVISION, GENERIC_ALL, SeLocalSystemSid);
        ASSERT(NT_SUCCESS(Status));
        Status = RtlCreateSecurityDescriptor(&SystemSd, SECURITY_DESCRIPTOR_REVISION);
        ASSERT(NT_SUCCESS(Status));
        Status = RtlSetDaclSecurityDescriptor(&SystemSd, TRUE, SystemAcl, FALSE);
        ASSERT(NT_SUCCESS(Status));

        /* Setup the object attributes */
        InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, &SystemSd);
        ASSERT(SeSystemDefaultDacl != NULL);

        /* Create the token */
        Status = SepCreateToken((PHANDLE)&Token,
                                KernelMode,
                                0,
                                &ObjectAttributes,
                                TokenPrimary,
                                SecurityAnonymous,
                                &SeSystemAuthenticationId,
                                &Expiration,
                                &UserSid,
                                RTL_NUMBER_OF(Groups),
                                Groups,
                                GroupsLength,
                                RTL_NUMBER_OF(Privileges),
                                Privileges,
                                Owner,
                                PrimaryGroup,
                                SeSystemDefaultDacl,
                                &SeSystemTokenSource,
                                TRUE);
        ASSERT(Status == STATUS_SUCCESS);
    }

    /* Return the token */
    return Token;
}

/**
 * @brief
 * Creates the anonymous logon token for the system. The difference between this
 * token and the other one is the inclusion of everyone SID group (being SeWorldSid).
 * The other token lacks such group.
 *
 * @return
 * Returns the system's anonymous logon token if the operations have
 * completed successfully.
 */
CODE_SEG("INIT")
PTOKEN
SepCreateSystemAnonymousLogonToken(VOID)
{
    SID_AND_ATTRIBUTES UserSid;
    PSID PrimaryGroup;
    PTOKEN Token;
    ULONG GroupsLength;
    ULONG LabelSid[SEP_MANDATORY_LABEL_SID_LENGTH / sizeof(ULONG)];
    LARGE_INTEGER Expiration;
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;

    /* The token never expires */
    Expiration.QuadPart = -1;

    /* The user is the anonymous logon */
    UserSid.Sid = SeAnonymousLogonSid;
    UserSid.Attributes = 0;

    /* The primary group is also the anonymous logon */
    PrimaryGroup = SeAnonymousLogonSid;

    /*
     * The groups are the World and the integrity level: the anonymous logon
     * token that includes Everyone (EveryoneIncludesAnonymous set) runs at Low
     * integrity, measured on Windows Server 2022 (the one without Everyone at
     * Untrusted)
     */
    SepInitializeMandatoryLabelSid((PSID)LabelSid, SECURITY_MANDATORY_LOW_RID);
    SID_AND_ATTRIBUTES Groups[] =
    {
        {SeWorldSid, SE_GROUP_ENABLED | SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT},
        {(PSID)LabelSid, SE_GROUP_INTEGRITY | SE_GROUP_INTEGRITY_ENABLED}
    };
    GroupsLength = 2 * sizeof(SID_AND_ATTRIBUTES) +
                   SeLengthSid(Groups[0].Sid) +
                   SeLengthSid(Groups[1].Sid);

    /* Initialise the object attributes for the token */
    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    ASSERT(SeSystemAnonymousLogonDacl != NULL);

    /* Create token */
    Status = SepCreateToken((PHANDLE)&Token,
                            KernelMode,
                            0,
                            &ObjectAttributes,
                            TokenPrimary,
                            SecurityAnonymous,
                            &SeAnonymousAuthenticationId,
                            &Expiration,
                            &UserSid,
                            RTL_NUMBER_OF(Groups),
                            Groups,
                            GroupsLength,
                            0,
                            NULL,
                            NULL,
                            PrimaryGroup,
                            SeSystemAnonymousLogonDacl,
                            &SeSystemTokenSource,
                            TRUE);
    ASSERT(Status == STATUS_SUCCESS);

    /* Return the anonymous logon token */
    return Token;
}

/**
 * @brief
 * Creates the anonymous logon token for the system. This kind of token
 * doesn't include the everyone SID group (being SeWorldSid).
 *
 * @return
 * Returns the system's anonymous logon token if the operations have
 * completed successfully.
 */
CODE_SEG("INIT")
PTOKEN
SepCreateSystemAnonymousLogonTokenNoEveryone(VOID)
{
    SID_AND_ATTRIBUTES UserSid;
    PSID PrimaryGroup;
    PTOKEN Token;
    ULONG LabelSid[SEP_MANDATORY_LABEL_SID_LENGTH / sizeof(ULONG)];
    LARGE_INTEGER Expiration;
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;

    /* The token never expires */
    Expiration.QuadPart = -1;

    /* The user is the anonymous logon */
    UserSid.Sid = SeAnonymousLogonSid;
    UserSid.Attributes = 0;

    /* The primary group is also the anonymous logon */
    PrimaryGroup = SeAnonymousLogonSid;

    /* The only group is the integrity level, Untrusted (measured on Windows Server 2022) */
    SepInitializeMandatoryLabelSid((PSID)LabelSid, SECURITY_MANDATORY_UNTRUSTED_RID);
    SID_AND_ATTRIBUTES Groups[] =
    {
        {(PSID)LabelSid, SE_GROUP_INTEGRITY | SE_GROUP_INTEGRITY_ENABLED}
    };

    /* Initialise the object attributes for the token */
    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    ASSERT(SeSystemAnonymousLogonDacl != NULL);

    /* Create token */
    Status = SepCreateToken((PHANDLE)&Token,
                            KernelMode,
                            0,
                            &ObjectAttributes,
                            TokenPrimary,
                            SecurityAnonymous,
                            &SeAnonymousAuthenticationId,
                            &Expiration,
                            &UserSid,
                            RTL_NUMBER_OF(Groups),
                            Groups,
                            sizeof(SID_AND_ATTRIBUTES) + SeLengthSid(Groups[0].Sid),
                            0,
                            NULL,
                            NULL,
                            PrimaryGroup,
                            SeSystemAnonymousLogonDacl,
                            &SeSystemTokenSource,
                            TRUE);
    ASSERT(Status == STATUS_SUCCESS);

    /* Return the anonymous (not including everyone) logon token */
    return Token;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief
 * Queries the session ID of an access token.
 *
 * @param[in] Token
 * A valid access token where the session ID has to be gathered.
 *
 * @param[out] pSessionId
 * The returned pointer to a session ID to the caller.
 *
 * @return
 * Returns STATUS_SUCCESS.
 */
NTSTATUS
NTAPI
SeQuerySessionIdToken(
    _In_ PACCESS_TOKEN Token,
    _Out_ PULONG pSessionId)
{
    PAGED_CODE();

    /* Lock the token */
    SepAcquireTokenLockShared(Token);

    *pSessionId = ((PTOKEN)Token)->SessionId;

    /* Unlock the token */
    SepReleaseTokenLock(Token);

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Queries the authentication ID of an access token.
 *
 * @param[in] Token
 * A valid access token where the authentication ID has to be gathered.
 *
 * @param[out] pSessionId
 * The returned pointer to an authentication ID to the caller.
 *
 * @return
 * Returns STATUS_SUCCESS.
 */
NTSTATUS
NTAPI
SeQueryAuthenticationIdToken(
    _In_ PACCESS_TOKEN Token,
    _Out_ PLUID LogonId)
{
    PAGED_CODE();

    *LogonId = ((PTOKEN)Token)->AuthenticationId;

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Gathers the security impersonation level of an access token.
 *
 * @param[in] Token
 * A valid access token where the impersonation level has to be gathered.
 *
 * @return
 * Returns the security impersonation level from a valid token.
 */
SECURITY_IMPERSONATION_LEVEL
NTAPI
SeTokenImpersonationLevel(
    _In_ PACCESS_TOKEN Token)
{
    PAGED_CODE();

    return ((PTOKEN)Token)->ImpersonationLevel;
}

/**
 * @brief
 * Gathers the token type of an access token. A token ca be either
 * a primary token or impersonation token.
 *
 * @param[in] Token
 * A valid access token where the token type has to be gathered.
 *
 * @return
 * Returns the token type from a valid token.
 */
TOKEN_TYPE
NTAPI
SeTokenType(
    _In_ PACCESS_TOKEN Token)
{
    PAGED_CODE();

    return ((PTOKEN)Token)->TokenType;
}

/**
 * @brief
 * References a token by handle for the services that only read it, and
 * accepts the Windows 8+ token pseudo handles.
 *
 * @param[in] TokenHandle
 * A handle to a token, or one of the pseudo handles NtCurrentProcessToken()
 * (-4, the primary token of the current process), NtCurrentThreadToken()
 * (-5, the impersonation token of the current thread) and
 * NtCurrentEffectiveToken() (-6, the impersonation token of the current
 * thread, or the primary token of the process when it is not impersonating).
 *
 * @param[in] DesiredAccess
 * The access the caller needs. A pseudo handle only stands for TOKEN_QUERY
 * and TOKEN_QUERY_SOURCE; a request for any other right is not resolved
 * and fails like any invalid handle (STATUS_INVALID_HANDLE), as on
 * Windows 10, where e.g. NtDuplicateToken or NtPrivilegeCheck reject them.
 *
 * @param[in] PreviousMode
 * The processor access mode of the caller.
 *
 * @param[out] Token
 * The referenced token, to be released with ObDereferenceObject.
 *
 * @param[out] IsPseudoHandle
 * Optional. Set to TRUE if TokenHandle was resolved as a pseudo handle.
 *
 * @return
 * STATUS_SUCCESS, STATUS_NO_TOKEN if NtCurrentThreadToken() is used while the
 * thread is not impersonating, or the failure of ObReferenceObjectByHandle.
 */
NTSTATUS
NTAPI
SepReferenceTokenHandle(
    _In_ HANDLE TokenHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PTOKEN *Token,
    _Out_opt_ PBOOLEAN IsPseudoHandle)
{
    PACCESS_TOKEN ResolvedToken;
    BOOLEAN CopyOnOpen, EffectiveOnly;
    SECURITY_IMPERSONATION_LEVEL ImpersonationLevel;

    PAGED_CODE();

    *Token = NULL;
    if (IsPseudoHandle)
        *IsPseudoHandle = FALSE;

    if ((TokenHandle != NtCurrentProcessToken()) &&
        (TokenHandle != NtCurrentThreadToken()) &&
        (TokenHandle != NtCurrentEffectiveToken()))
    {
        goto ByHandle;
    }

    /* The pseudo handles stand for TOKEN_QUERY | TOKEN_QUERY_SOURCE and nothing more */
    if (DesiredAccess & ~(TOKEN_QUERY | TOKEN_QUERY_SOURCE))
        goto ByHandle;

    ResolvedToken = NULL;
    if (TokenHandle != NtCurrentProcessToken())
    {
        ResolvedToken = PsReferenceImpersonationToken(PsGetCurrentThread(),
                                                      &CopyOnOpen,
                                                      &EffectiveOnly,
                                                      &ImpersonationLevel);
        if (ResolvedToken == NULL && TokenHandle == NtCurrentThreadToken())
            return STATUS_NO_TOKEN;
    }

    /* The process token, or the effective token of a thread that is not impersonating */
    if (ResolvedToken == NULL)
        ResolvedToken = PsReferencePrimaryToken(PsGetCurrentProcess());

    *Token = (PTOKEN)ResolvedToken;
    if (IsPseudoHandle)
        *IsPseudoHandle = TRUE;
    return STATUS_SUCCESS;

ByHandle:
    return ObReferenceObjectByHandle(TokenHandle,
                                     DesiredAccess,
                                     SeTokenObjectType,
                                     PreviousMode,
                                     (PVOID*)Token,
                                     NULL);
}

/**
 * @brief
 * Determines if a token is either an admin token or not. Such
 * condition is checked based upon TOKEN_HAS_ADMIN_GROUP flag,
 * which means if the respective access token belongs to an
 * administrator group or not.
 *
 * @param[in] Token
 * A valid access token to determine if such token is admin or not.
 *
 * @return
 * Returns TRUE if the token is an admin one, FALSE otherwise.
 */
BOOLEAN
NTAPI
SeTokenIsAdmin(
    _In_ PACCESS_TOKEN Token)
{
    PAGED_CODE();

    // NOTE: Win7+ instead really checks the list of groups in the token
    // (since TOKEN_HAS_ADMIN_GROUP == TOKEN_WRITE_RESTRICTED ...)
    return (((PTOKEN)Token)->TokenFlags & TOKEN_HAS_ADMIN_GROUP) != 0;
}

/**
 * @brief
 * Determines if a token is restricted or not, based upon the token
 * flags.
 *
 * @param[in] Token
 * A valid access token to determine if such token is restricted.
 *
 * @return
 * Returns TRUE if the token is restricted, FALSE otherwise.
 */
BOOLEAN
NTAPI
SeTokenIsRestricted(
    _In_ PACCESS_TOKEN Token)
{
    PAGED_CODE();

    return (((PTOKEN)Token)->TokenFlags & TOKEN_IS_RESTRICTED) != 0;
}

/**
 * @brief
 * Determines if a token is write restricted, that is, nobody can write anything
 * to it.
 *
 * @param[in] Token
 * A valid access token to determine if such token is write restricted.
 *
 * @return
 * Returns TRUE if the token is write restricted, FALSE otherwise.
 *
 * @remarks
 * First introduced in NT 5.1 SP2 x86 (5.1.2600.2622), absent in NT 5.2,
 * then finally re-introduced in Vista+.
 */
BOOLEAN
NTAPI
SeTokenIsWriteRestricted(
    _In_ PACCESS_TOKEN Token)
{
    PAGED_CODE();

    // NOTE: TOKEN_WRITE_RESTRICTED (0x8) is the flag of TOKEN_HAS_ADMIN_GROUP
    // in this kernel, so a write restricted token carries a flag of its own.
    return (((PTOKEN)Token)->TokenFlags & SEP_TOKEN_WRITE_RESTRICTED) != 0;
}

/**
 * @brief
 * Determines whether the server is allowed to impersonate on behalf
 * of a client or not. For further details, see Remarks.
 *
 * @param[in] ProcessToken
 * A pointer to the primary access token of the server process
 * that requests impersonation of the client target.
 *
 * @param[in] TokenToImpersonate
 * A pointer to an access token that represents a client that is to
 * be impersonated.
 *
 * @param[in] ImpersonationLevel
 * The requested impersonation level.
 *
 * @return
 * Returns TRUE if the conditions checked are met for token impersonation,
 * FALSE otherwise.
 *
 * @remarks
 * The server has to meet the following criteria in order to impersonate
 * a client, that is:
 *
 * - The server must not impersonate a client beyond the level that
 *   the client imposed on itself.
 *
 * - The server must be authenticated on the same logon session of
 *   the target client.
 *
 * - IF NOT then the server's user ID has to match to that of the
 *   target client.
 *
 * - The server must not be restricted in order to impersonate a
 *   client that is not restricted.
 *
 * If the associated access token that represents the security properties
 * of the server is granted the SeImpersonatePrivilege privilege the server
 * is given immediate impersonation, regardless of the conditions above.
 * If the client in question is associated with an anonymous token then
 * the server is given immediate impersonation. Or if the server simply
 * doesn't ask for impersonation but instead it wants to get the security
 * identification of a client, the server is given immediate impersonation.
 */
BOOLEAN
NTAPI
SeTokenCanImpersonate(
    _In_ PTOKEN ProcessToken,
    _In_ PTOKEN TokenToImpersonate,
    _In_ SECURITY_IMPERSONATION_LEVEL ImpersonationLevel)
{
    BOOLEAN CanImpersonate;
    PAGED_CODE();

    /*
     * The server may want to obtain identification details of a client
     * instead of impersonating so just give the server a pass.
     */
    if (ImpersonationLevel < SecurityIdentification)
    {
        DPRINT("The server doesn't ask for impersonation\n");
        return TRUE;
    }

    /* Time to lock our tokens */
    SepAcquireTokenLockShared(ProcessToken);
    SepAcquireTokenLockShared(TokenToImpersonate);

    /*
     * As the name implies, an anonymous token has invisible security
     * identification details. By the general rule these tokens do not
     * pose a danger in terms of power escalation so give the server a pass.
     */
    if (RtlEqualLuid(&TokenToImpersonate->AuthenticationId,
                     &SeAnonymousAuthenticationId))
    {
        DPRINT("The token to impersonate has an anonymous authentication ID, allow impersonation either way\n");
        CanImpersonate = TRUE;
        goto Quit;
    }

    /*
     * A process may not impersonate a token of a higher integrity level than
     * its own: "Windows Integrity Mechanism Design" (How Windows assigns a
     * mandatory label to objects): the labels of process, thread, token and
     * job objects keep processes of the same user at lower integrity levels
     * from "impersonating a higher-level access token". A token object's
     * label only refuses the write rights, and TOKEN_DUPLICATE is not one of
     * them: the level is compared here, and the caller (PsImpersonateClient)
     * then gets an identification-level copy of the token instead.
     *
     * A process that holds SeImpersonatePrivilege (enabled: a token below Medium cannot enable
     * it) is not subject to this: measured on Windows Server 2022, a High integrity
     * administrator impersonates the SYSTEM token of winlogon.exe at the impersonation level
     * and opens HKLM\SECURITY\Policy under it.
     */
    if ((ProcessToken->TokenFlags & TOKEN_HAS_IMPERSONATE_PRIVILEGE) == 0 &&
        TokenToImpersonate->IntegrityLevel > ProcessToken->IntegrityLevel)
    {
        DPRINT1("Cannot impersonate a token of a higher integrity level (0x%lx > 0x%lx)\n",
                TokenToImpersonate->IntegrityLevel, ProcessToken->IntegrityLevel);
        CanImpersonate = FALSE;
        goto Quit;
    }

    /* Allow impersonation for the process server if it's granted the impersonation privilege */
    if ((ProcessToken->TokenFlags & TOKEN_HAS_IMPERSONATE_PRIVILEGE) != 0)
    {
        DPRINT("The process is granted the impersonation privilege, allow impersonation\n");
        CanImpersonate = TRUE;
        goto Quit;
    }

    /*
     * Deny impersonation for the server if it wants to impersonate a client
     * beyond what the impersonation level originally permits.
     */
    if (ImpersonationLevel > TokenToImpersonate->ImpersonationLevel)
    {
        DPRINT1("Cannot impersonate a client above the permitted impersonation level!\n");
        CanImpersonate = FALSE;
        goto Quit;
    }

    /* Is the server authenticated on the same client originating session? */
    if (!RtlEqualLuid(&ProcessToken->AuthenticationId,
                      &TokenToImpersonate->OriginatingLogonSession))
    {
        /* It's not, check that at least both the server and client are the same user */
        if (!RtlEqualSid(ProcessToken->UserAndGroups[0].Sid,
                         TokenToImpersonate->UserAndGroups[0].Sid))
        {
            DPRINT1("Server and client aren't the same user!\n");
            CanImpersonate = FALSE;
            goto Quit;
        }

        /*
         * A restricted server must not impersonate a client that is not
         * restricted: that would be a way out of its restrictions. A process
         * that is not restricted may impersonate a restricted token of the
         * same user, which is how a sandboxed child gets its initial token set
         * before it runs. That token may grant more than the process token
         * (a filtered token with deny-only groups and no privileges): having a
         * handle to it with TOKEN_IMPERSONATE is what allows that, as for a
         * token that is not restricted. Measured on Windows 10 22H2: both are
         * impersonated at the impersonation level, also when the token enables
         * Administrators or a privilege the process token lacks.
         */
        if (SeTokenIsRestricted(ProcessToken) &&
            !SeTokenIsRestricted(TokenToImpersonate))
        {
            DPRINT1("Attempting to impersonate a less restricted client token, bail out!\n");
            CanImpersonate = FALSE;
            goto Quit;
        }
    }

    /* If we've reached that far then we can impersonate! */
    DPRINT("We can impersonate\n");
    CanImpersonate = TRUE;

Quit:
    SepReleaseTokenLock(TokenToImpersonate);
    SepReleaseTokenLock(ProcessToken);
    return CanImpersonate;
}

/* SYSTEM CALLS ***************************************************************/

/**
 * @brief
 * Opens a token that is tied to a thread handle.
 *
 * @param[out] ThreadHandle
 * Thread handle where the token is about to be opened.
 *
 * @param[in] DesiredAccess
 * The request access right for the token.
 *
 * @param[in] OpenAsSelf
 * If set to TRUE, the access check will be made with the security context
 * of the process of the calling thread (opening as self). Otherwise the access
 * check will be made with the security context of the calling thread instead.
 *
 * @param[in] HandleAttributes
 * Handle attributes for the opened thread token handle.
 *
 * @param[out] TokenHandle
 * The opened token handle returned to the caller for use.
 *
 * @return
 * Returns STATUS_SUCCESS if the function has successfully opened the thread
 * token. STATUS_CANT_OPEN_ANONYMOUS is returned if a token has SecurityAnonymous
 * as impersonation level and we cannot open it. A failure NTSTATUS code is returned
 * otherwise.
 */
NTSTATUS
NTAPI
NtOpenThreadTokenEx(
    _In_ HANDLE ThreadHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ BOOLEAN OpenAsSelf,
    _In_ ULONG HandleAttributes,
    _Out_ PHANDLE TokenHandle)
{
    PETHREAD Thread;
    HANDLE hToken;
    PTOKEN Token;
    BOOLEAN CopyOnOpen, EffectiveOnly;
    SECURITY_IMPERSONATION_LEVEL ImpersonationLevel;
    SE_IMPERSONATION_STATE ImpersonationState;
    KPROCESSOR_MODE PreviousMode;
    NTSTATUS Status;
    BOOLEAN RestoreImpersonation = FALSE;

    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();

    /* Ensure that we can give the handle to the caller */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWriteHandle(TokenHandle);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Validate object attributes */
    HandleAttributes = ObpValidateAttributes(HandleAttributes, PreviousMode);

    /*
     * At first open the thread token for information access and verify
     * that the token associated with the thread is valid.
     */
    Status = ObReferenceObjectByHandle(ThreadHandle, THREAD_QUERY_INFORMATION,
                                       PsThreadType, PreviousMode, (PVOID*)&Thread,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to reference the object thread (Status 0x%lx)\n", Status);
        return Status;
    }

    /* Reference the token from the thread */
    Token = PsReferenceImpersonationToken(Thread, &CopyOnOpen, &EffectiveOnly,
                                          &ImpersonationLevel);
    if (Token == NULL)
    {
        DPRINT("Failed to reference the thread's impersonation token, thread has no token\n");
        ObDereferenceObject(Thread);
        return STATUS_NO_TOKEN;
    }

    /* Ensure the token has no anonymous security */
    if (ImpersonationLevel == SecurityAnonymous)
    {
        DPRINT1("The thread token has anonymous security, can't open it\n");
        PsDereferenceImpersonationToken(Token);
        ObDereferenceObject(Thread);
        return STATUS_CANT_OPEN_ANONYMOUS;
    }

    /*
     * Without OpenAsSelf the token is opened as the client the calling thread impersonates, and an
     * identification-level client cannot be used for an access check (Windows Server 2022: a thread whose
     * impersonation came out at the identification level gets ERROR_BAD_IMPERSONATION_LEVEL).
     */
    if (!OpenAsSelf)
    {
        PTOKEN CallerToken;
        BOOLEAN CallerCopyOnOpen, CallerEffectiveOnly;
        SECURITY_IMPERSONATION_LEVEL CallerLevel;

        CallerToken = PsReferenceImpersonationToken(PsGetCurrentThread(),
                                                    &CallerCopyOnOpen,
                                                    &CallerEffectiveOnly,
                                                    &CallerLevel);
        if (CallerToken != NULL)
        {
            PsDereferenceImpersonationToken(CallerToken);
            if (CallerLevel < SecurityImpersonation)
            {
                PsDereferenceImpersonationToken(Token);
                ObDereferenceObject(Thread);
                return STATUS_BAD_IMPERSONATION_LEVEL;
            }
        }
    }

    /* Revert to self if OpenAsSelf is specified */
    if (OpenAsSelf)
    {
        RestoreImpersonation = PsDisableImpersonation(PsGetCurrentThread(),
                                                      &ImpersonationState);
    }

    /* Call the private function to do the job */
    Status = SepOpenThreadToken(Thread,
                                ThreadHandle,
                                Token,
                                DesiredAccess,
                                HandleAttributes,
                                EffectiveOnly,
                                CopyOnOpen,
                                ImpersonationLevel,
                                PreviousMode,
                                &hToken);

    /* Restore the impersonation back if needed */
    if (RestoreImpersonation)
    {
        PsRestoreImpersonation(PsGetCurrentThread(), &ImpersonationState);
    }

    /* Dereference the access token and the associated thread */
    ObDereferenceObject(Token);
    ObDereferenceObject(Thread);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to open the thread's token (Status 0x%lx)\n", Status);
        return Status;
    }

    /* Give the opened token handle to the caller */
    _SEH2_TRY
    {
        *TokenHandle = hToken;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/**
 * @brief
 * Opens a token that is tied to a thread handle.
 *
 * @param[out] ThreadHandle
 * Thread handle where the token is about to be opened.
 *
 * @param[in] DesiredAccess
 * The request access right for the token.
 *
 * @param[in] OpenAsSelf
 * If set to TRUE, the access check will be made with the security context
 * of the process of the calling thread (opening as self). Otherwise the access
 * check will be made with the security context of the calling thread instead.
 *
 * @param[out] TokenHandle
 * The opened token handle returned to the caller for use.
 *
 * @return
 * See NtOpenThreadTokenEx.
 */
NTSTATUS
NTAPI
NtOpenThreadToken(
    _In_ HANDLE ThreadHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ BOOLEAN OpenAsSelf,
    _Out_ PHANDLE TokenHandle)
{
    return NtOpenThreadTokenEx(ThreadHandle, DesiredAccess, OpenAsSelf, 0,
                               TokenHandle);
}

/**
 * @brief
 * Compares tokens if they're equal or not.
 *
 * @param[in] FirstToken
 * The first token.
 *
 * @param[in] SecondToken
 * The second token.
 *
 * @param[out] Equal
 * The retrieved value which determines if the tokens are
 * equal or not.
 *
 * @return
 * Returns STATUS_SUCCESS, otherwise it returns a failure NTSTATUS code.
 */
NTSTATUS
NTAPI
NtCompareTokens(
    _In_ HANDLE FirstTokenHandle,
    _In_ HANDLE SecondTokenHandle,
    _Out_ PBOOLEAN Equal)
{
    KPROCESSOR_MODE PreviousMode;
    PTOKEN FirstToken, SecondToken;
    BOOLEAN IsEqual;
    NTSTATUS Status;

    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWriteBoolean(Equal);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    Status = ObReferenceObjectByHandle(FirstTokenHandle,
                                       TOKEN_QUERY,
                                       SeTokenObjectType,
                                       PreviousMode,
                                       (PVOID*)&FirstToken,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("ObReferenceObjectByHandle() failed (Status 0x%lx)\n", Status);
        return Status;
    }

    Status = ObReferenceObjectByHandle(SecondTokenHandle,
                                       TOKEN_QUERY,
                                       SeTokenObjectType,
                                       PreviousMode,
                                       (PVOID*)&SecondToken,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("ObReferenceObjectByHandle() failed (Status 0x%lx)\n", Status);
        ObDereferenceObject(FirstToken);
        return Status;
    }

    if (FirstToken != SecondToken)
    {
        Status = SepCompareTokens(FirstToken,
                                  SecondToken,
                                  &IsEqual);
    }
    else
    {
        IsEqual = TRUE;
    }

    ObDereferenceObject(SecondToken);
    ObDereferenceObject(FirstToken);

    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            *Equal = IsEqual;
        }
        _SEH2_EXCEPT(ExSystemExceptionFilter())
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    return Status;
}

/**
 * @brief
 * Allows the calling thread to impersonate the system's anonymous
 * logon token.
 *
 * @param[in] ThreadHandle
 * A handle to the thread to start the procedure of logon token
 * impersonation. The thread must have the THREAD_IMPERSONATE
 * access right.
 *
 * @return
 * Returns STATUS_SUCCESS if the thread has successfully impersonated the
 * anonymous logon token, otherwise a failure NTSTATUS code is returned.
 *
 * @remarks
 * By default the system gives the opportunity to the caller to impersonate
 * the anonymous logon token without including the Everyone Group SID.
 * In cases where the caller wants to impersonate the token including such
 * group, the EveryoneIncludesAnonymous registry value setting has to be set
 * to 1, from HKEY_LOCAL_MACHINE\SYSTEM\CurrentControlSet\Control\Lsa registry
 * path. The calling thread must invoke PsRevertToSelf when impersonation
 * is no longer needed or RevertToSelf if the calling execution is done
 * in user mode.
 */
NTSTATUS
NTAPI
NtImpersonateAnonymousToken(
    _In_ HANDLE ThreadHandle)
{
    PETHREAD Thread;
    KPROCESSOR_MODE PreviousMode;
    NTSTATUS Status;
    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();

    /* Obtain the thread object from the handle */
    Status = ObReferenceObjectByHandle(ThreadHandle,
                                       THREAD_IMPERSONATE,
                                       PsThreadType,
                                       PreviousMode,
                                       (PVOID*)&Thread,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtImpersonateAnonymousToken(): Failed to reference the object (Status 0x%lx)\n", Status);
        return Status;
    }

    /* Call the private routine to impersonate the token */
    Status = SepImpersonateAnonymousToken(Thread, PreviousMode);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtImpersonateAnonymousToken(): Failed to impersonate the token (Status 0x%lx)\n", Status);
    }

    ObDereferenceObject(Thread);
    return Status;
}

/* EOF */
