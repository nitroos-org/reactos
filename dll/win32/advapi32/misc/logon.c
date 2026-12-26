/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS system libraries
 * FILE:        lib/advapi32/misc/logon.c
 * PURPOSE:     Logon functions
 * PROGRAMMER:  Eric Kohl
 */

#include <advapi32.h>
WINE_DEFAULT_DEBUG_CHANNEL(advapi);

/* kernel32 */
BOOL WINAPI CreateProcessInternalA(HANDLE hUserToken, LPCSTR lpApplicationName, LPSTR lpCommandLine,
                                   LPSECURITY_ATTRIBUTES lpProcessAttributes, LPSECURITY_ATTRIBUTES lpThreadAttributes,
                                   BOOL bInheritHandles, DWORD dwCreationFlags, LPVOID lpEnvironment,
                                   LPCSTR lpCurrentDirectory, LPSTARTUPINFOA lpStartupInfo,
                                   LPPROCESS_INFORMATION lpProcessInformation, PHANDLE hNewToken);
BOOL WINAPI CreateProcessInternalW(HANDLE hUserToken, LPCWSTR lpApplicationName, LPWSTR lpCommandLine,
                                   LPSECURITY_ATTRIBUTES lpProcessAttributes, LPSECURITY_ATTRIBUTES lpThreadAttributes,
                                   BOOL bInheritHandles, DWORD dwCreationFlags, LPVOID lpEnvironment,
                                   LPCWSTR lpCurrentDirectory, LPSTARTUPINFOW lpStartupInfo,
                                   LPPROCESS_INFORMATION lpProcessInformation, PHANDLE hNewToken);

/* GLOBALS *****************************************************************/

static const CHAR AdvapiTokenSourceName[] = "Advapi  ";
C_ASSERT(sizeof(AdvapiTokenSourceName) == RTL_FIELD_SIZE(TOKEN_SOURCE, SourceName) + 1);

HANDLE LsaHandle = NULL;
ULONG AuthenticationPackage = 0;

/* FUNCTIONS ***************************************************************/

static
NTSTATUS
OpenLogonLsaHandle(VOID)
{
    LSA_STRING LogonProcessName;
    LSA_STRING PackageName;
    LSA_OPERATIONAL_MODE SecurityMode = 0;
    NTSTATUS Status;

    RtlInitAnsiString((PANSI_STRING)&LogonProcessName,
                      "User32LogonProcess");

    Status = LsaRegisterLogonProcess(&LogonProcessName,
                                     &LsaHandle,
                                     &SecurityMode);
    if (Status == STATUS_PORT_CONNECTION_REFUSED)
    {
        /* A caller without SeTcbPrivilege is no logon process; LogonUser works for it as an untrusted client */
        LsaHandle = NULL;
        Status = LsaConnectUntrusted(&LsaHandle);
    }
    if (!NT_SUCCESS(Status))
    {
        TRACE("LsaRegisterLogonProcess failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString((PANSI_STRING)&PackageName,
                      MSV1_0_PACKAGE_NAME);

    Status = LsaLookupAuthenticationPackage(LsaHandle,
                                            &PackageName,
                                            &AuthenticationPackage);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LsaLookupAuthenticationPackage failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    TRACE("AuthenticationPackage: 0x%08lx\n", AuthenticationPackage);

done:
    if (!NT_SUCCESS(Status))
    {
        if (LsaHandle != NULL)
        {
            Status = LsaDeregisterLogonProcess(LsaHandle);
            if (!NT_SUCCESS(Status))
            {
                TRACE("LsaDeregisterLogonProcess failed (Status 0x%08lx)\n", Status);
            }
        }
    }

    return Status;
}


NTSTATUS
CloseLogonLsaHandle(VOID)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (LsaHandle != NULL)
    {
        Status = LsaDeregisterLogonProcess(LsaHandle);
        if (!NT_SUCCESS(Status))
        {
            TRACE("LsaDeregisterLogonProcess failed (Status 0x%08lx)\n", Status);
        }
    }

    return Status;
}


/**
 * @brief
 * Creates a default security descriptor that is going
 * to be used by both the newly created process and thread
 * by a call to CreateProcessAsUserA/W. This descriptor also
 * serves for the newly duplicated token object that is going
 * to be set for the token which acts as the main user.
 *
 * @param[in] TokenHandle
 * A handle to a token. The function will use this token to
 * query security details such as the owner and primary group
 * associated with the security context of this token. The
 * obtained information will then be assigned to the security
 * descriptor.
 *
 * @param[out] Sd
 * A pointer to an allocated security descriptor that is given
 * to the caller.
 *
 * @return
 * Return TRUE if the security descriptor has been successfully
 * created, FALSE otherwise.
 *
 * @remarks
 * When a process is created on behald of the user's security context
 * this user will be the owner and responsible for that process. Whatever
 * objects created or stuff done within the process space is at the
 * discretion of the user, that is, further objects created are in
 * charge by the user himself as is the owner of the process.
 *
 * !!!NOTE!!! -- On Windows the security descriptor is created by using
 * CreatePrivateObjectSecurity(Ex) API call. Whilst the way the security
 * descriptor is created in our end is not wrong per se, this function
 * serves a placeholder until CreatePrivateObjectSecurity is implemented.
 */
static
BOOL
CreateDefaultProcessSecurityCommon(
    _In_ HANDLE TokenHandle,
    _Out_ PSECURITY_DESCRIPTOR *Sd)
{
    NTSTATUS Status;
    BOOL Success;
    PACL Dacl = NULL, ObjectDacl;
    PTOKEN_OWNER OwnerOfToken;
    PTOKEN_PRIMARY_GROUP PrimaryGroupOfToken = NULL;
    PTOKEN_DEFAULT_DACL DefaultDaclOfToken = NULL;
    SECURITY_DESCRIPTOR AbsoluteSd;
    ULONG DaclSize, TokenOwnerSize, PrimaryGroupSize, DefaultDaclSize, RelativeSDSize = 0;
    PSID OwnerSid = NULL, SystemSid = NULL, PrimaryGroupSid = NULL;
    PSECURITY_DESCRIPTOR RelativeSD = NULL;
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};

    /*
     * Since we do not know how much space
     * is needed to allocate the buffer to
     * hold the token owner, first we must
     * query the exact size.
     */
    Status = NtQueryInformationToken(TokenHandle,
                                     TokenOwner,
                                     NULL,
                                     0,
                                     &TokenOwnerSize);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Unexpected status code returned, must be STATUS_BUFFER_TOO_SMALL (Status 0x%08lx)\n", Status);
        return FALSE;
    }

    /* We have the required space size, allocate the buffer now */
    OwnerOfToken = RtlAllocateHeap(RtlGetProcessHeap(),
                                   HEAP_ZERO_MEMORY,
                                   TokenOwnerSize);
    if (OwnerOfToken == NULL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to allocate buffer for token owner\n");
        return FALSE;
    }

    /* Now query the token owner */
    Status = NtQueryInformationToken(TokenHandle,
                                     TokenOwner,
                                     OwnerOfToken,
                                     TokenOwnerSize,
                                     &TokenOwnerSize);
    if (!NT_SUCCESS(Status))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to query the token owner (Status 0x%08lx)\n", Status);
        Success = FALSE;
        goto Quit;
    }

    /* Do the same process but for the primary group now */
    Status = NtQueryInformationToken(TokenHandle,
                                     TokenPrimaryGroup,
                                     NULL,
                                     0,
                                     &PrimaryGroupSize);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Unexpected status code returned, must be STATUS_BUFFER_TOO_SMALL (Status 0x%08lx)\n", Status);
        Success = FALSE;
        goto Quit;
    }

    /* Allocate the buffer */
    PrimaryGroupOfToken = RtlAllocateHeap(RtlGetProcessHeap(),
                                          HEAP_ZERO_MEMORY,
                                          PrimaryGroupSize);
    if (PrimaryGroupOfToken == NULL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to allocate buffer for primary group token\n");
        Success = FALSE;
        goto Quit;
    }

    /* Query the primary group now */
    Status = NtQueryInformationToken(TokenHandle,
                                     TokenPrimaryGroup,
                                     PrimaryGroupOfToken,
                                     PrimaryGroupSize,
                                     &PrimaryGroupSize);
    if (!NT_SUCCESS(Status))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to query the token owner (Status 0x%08lx)\n", Status);
        Success = FALSE;
        goto Quit;
    }

    /*
     * And the default DACL. The process and the thread get its entries: next to
     * the owner and SYSTEM, the logon session of the token has read and execute
     * access to them (measured on Windows 10).
     */
    Status = NtQueryInformationToken(TokenHandle,
                                     TokenDefaultDacl,
                                     NULL,
                                     0,
                                     &DefaultDaclSize);
    if (Status == STATUS_BUFFER_TOO_SMALL)
    {
        DefaultDaclOfToken = RtlAllocateHeap(RtlGetProcessHeap(),
                                             HEAP_ZERO_MEMORY,
                                             DefaultDaclSize);
        if (DefaultDaclOfToken == NULL)
        {
            ERR("CreateDefaultProcessSecurityCommon(): Failed to allocate buffer for the default DACL\n");
            Success = FALSE;
            goto Quit;
        }

        Status = NtQueryInformationToken(TokenHandle,
                                         TokenDefaultDacl,
                                         DefaultDaclOfToken,
                                         DefaultDaclSize,
                                         &DefaultDaclSize);
    }
    if (!NT_SUCCESS(Status))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to query the default DACL (Status 0x%08lx)\n", Status);
        Success = FALSE;
        goto Quit;
    }

    /* Create the SYSTEM SID */
    if (!AllocateAndInitializeSid(&NtAuthority,
                                  1,
                                  SECURITY_LOCAL_SYSTEM_RID,
                                  0, 0, 0, 0, 0, 0, 0,
                                  &SystemSid))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to create Local System SID (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Cache the token owner and primary group SID */
    OwnerSid = OwnerOfToken->Owner;
    PrimaryGroupSid = PrimaryGroupOfToken->PrimaryGroup;

    /* Set up the DACL size */
    DaclSize = sizeof(ACL) +
               sizeof(ACCESS_ALLOWED_ACE) + GetLengthSid(OwnerSid) +
               sizeof(ACCESS_ALLOWED_ACE) + GetLengthSid(SystemSid);

    /* Allocate buffer for the DACL */
    Dacl = RtlAllocateHeap(RtlGetProcessHeap(),
                           HEAP_ZERO_MEMORY,
                           DaclSize);
    if (Dacl == NULL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to allocate buffer for DACL\n");
        Success = FALSE;
        goto Quit;
    }

    /* Initialize the DACL */
    if (!InitializeAcl(Dacl, DaclSize, ACL_REVISION))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to initialize DACL (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Give full powers to the owner */
    if (!AddAccessAllowedAce(Dacl,
                             ACL_REVISION,
                             GENERIC_ALL,
                             OwnerSid))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to set up ACE for owner (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Give full powers to SYSTEM as well */
    if (!AddAccessAllowedAce(Dacl,
                             ACL_REVISION,
                             GENERIC_ALL,
                             SystemSid))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to set up ACE for SYSTEM (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Initialize the descriptor in absolute format */
    if (!InitializeSecurityDescriptor(&AbsoluteSd, SECURITY_DESCRIPTOR_REVISION))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to initialize absolute security descriptor (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* A token without a default DACL leaves the owner and SYSTEM */
    ObjectDacl = Dacl;
    if (DefaultDaclOfToken != NULL && DefaultDaclOfToken->DefaultDacl != NULL)
        ObjectDacl = DefaultDaclOfToken->DefaultDacl;

    /* Set the DACL to the security descriptor */
    if (!SetSecurityDescriptorDacl(&AbsoluteSd, TRUE, ObjectDacl, FALSE))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to set up DACL to absolute security descriptor (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Set the owner for this descriptor */
    if (!SetSecurityDescriptorOwner(&AbsoluteSd, OwnerSid, FALSE))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to set up owner to absolute security descriptor (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Set the primary group for this descriptor */
    if (!SetSecurityDescriptorGroup(&AbsoluteSd, PrimaryGroupSid, FALSE))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to set up group to absolute security descriptor (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /*
     * Determine the exact size space of the absolute
     * descriptor so that we can allocate a buffer
     * to hold the descriptor in a converted self
     * relative format.
     */
    if (MakeSelfRelativeSD(&AbsoluteSd, NULL, &RelativeSDSize) ||
        (GetLastError() != ERROR_INSUFFICIENT_BUFFER))
    {
        ERR("CreateDefaultProcessSecurityCommon(): error %lu, expected ERROR_INSUFFICIENT_BUFFER\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Allocate the buffer */
    RelativeSD = RtlAllocateHeap(RtlGetProcessHeap(),
                                 HEAP_ZERO_MEMORY,
                                 RelativeSDSize);
    if (RelativeSD == NULL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to allocate relative SD\n");
        Success = FALSE;
        goto Quit;
    }

    /* Convert to a self relative format now */
    if (!MakeSelfRelativeSD(&AbsoluteSd, RelativeSD, &RelativeSDSize))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to allocate relative SD (error %lu)\n", GetLastError());
        RtlFreeHeap(RtlGetProcessHeap(), 0, RelativeSD);
        Success = FALSE;
        goto Quit;
    }

    /* Success, give the descriptor to the caller */
    *Sd = RelativeSD;
    Success = TRUE;

Quit:
    /* Free all the stuff we have allocated */
    if (OwnerOfToken != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, OwnerOfToken);

    if (PrimaryGroupOfToken != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, PrimaryGroupOfToken);

    if (DefaultDaclOfToken != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, DefaultDaclOfToken);

    if (SystemSid != NULL)
        FreeSid(SystemSid);

    if (Dacl != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Dacl);

    return Success;
}


/**
 * @brief
 * Changes the object security information of a process
 * and thread that belongs to the process with new security
 * data, basically by replacing the previous security descriptor
 * with a new one.
 *
 * @param[in] ProcessHandle
 * A handle to a valid process of which security information is
 * to be changed by setting up a new security descriptor.
 *
 * @param[in] ThreadHandle
 * A handle to a valid thread of which security information is
 * to be changed by setting up a new security descriptor.
 *
 * @param[in] ProcessSecurity
 * A pointer to a security descriptor that is for the process.
 *
 * @param[in] ThreadSecurity
 * A pointer to a security descriptor that is for the thread.
 *
 * @return
 * Return TRUE if new security information has been set, FALSE
 * otherwise.
 */
static
BOOL
SetNewProcessObjectSecurity(
    _In_ HANDLE Handle,
    _In_ PSECURITY_DESCRIPTOR Security)
{
    const SECURITY_INFORMATION All = DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION;
    BOOLEAN WasEnabled, OnThread = TRUE;
    NTSTATUS Status;
    BOOL Success;

    if (SetKernelObjectSecurity(Handle, All, Security))
        return TRUE;
    if (GetLastError() != ERROR_INVALID_OWNER)
        return FALSE;

    /*
     * The owner is the new token's, which the caller may not assign as its own: the kernel accepts it with
     * SeRestorePrivilege enabled (in the token the check uses: the thread's when it impersonates). A caller
     * without the privilege leaves the owner the kernel gave the objects (its own) and sets the rest.
     */
    Status = RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, TRUE, &WasEnabled);
    if (Status == STATUS_NO_TOKEN)
    {
        OnThread = FALSE;
        Status = RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &WasEnabled);
    }
    Success = NT_SUCCESS(Status) && SetKernelObjectSecurity(Handle, All, Security);
    if (NT_SUCCESS(Status) && !WasEnabled)
        RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, FALSE, OnThread, &WasEnabled);
    if (!Success)
        Success = SetKernelObjectSecurity(Handle, DACL_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION, Security);
    return Success;
}

static
BOOL
InsertProcessSecurityCommon(
    _In_ HANDLE ProcessHandle,
    _In_ HANDLE ThreadHandle,
    _In_ PSECURITY_DESCRIPTOR ProcessSecurity,
    _In_ PSECURITY_DESCRIPTOR ThreadSecurity)
{
    /* Set new security data for the process */
    if (!SetNewProcessObjectSecurity(ProcessHandle, ProcessSecurity))
    {
        ERR("InsertProcessSecurityCommon(): Failed to set security for process (error %lu)\n", GetLastError());
        return FALSE;
    }

    /* Set new security data for the thread */
    if (!SetNewProcessObjectSecurity(ThreadHandle, ThreadSecurity))
    {
        ERR("InsertProcessSecurityCommon(): Failed to set security for thread (error %lu)\n", GetLastError());
        return FALSE;
    }

    return TRUE;
}


/**
 * @brief
 * Sets a primary token to the newly created process.
 * The primary token that gets assigned to is a token
 * whose security context is associated with the logged
 * in user. For futher documentation information, see
 * Remarks.
 *
 * @param[in] ImpersonateAsSelf
 * If set to TRUE, the function will act on behalf of
 * the calling process by impersonating its security context.
 * Generally the caller will disable impersonation and attempt
 * to act on behalf of the said main process as a first tentative
 * to acquire the needed privilege in order to assign a token
 * to the process. If set to FALSE, the function won't act on behalf
 * of the calling process.
 *
 * @param[in] ProcessHandle
 * A handle to the newly created process. The function will use it
 * as a mean to assign the primary token to this process.
 *
 * @param[in] ThreadHandle
 * A handle to the newly and primary created thread associated with
 * the process.
 *
 * @param[in] DuplicatedTokenHandle
 * A handle to a duplicated access token. This token represents as a primary
 * one, initially duplicated in form as a primary type from an impersonation
 * type.
 *
 * @return
 * STATUS_SUCCESS is returned if token assignment to process succeeded, otherwise
 * a failure NTSTATUS code is returned. A potential failure status code is
 * STATUS_ACCESS_DENIED which means the caller doesn't have enough rights
 * to grant access for primary token assignment to process.
 *
 * @remarks
 * This function acts like an internal helper for CreateProcessAsUserCommon (and as
 * such for CreateProcessAsUserW/A as well) as once a process is created, the
 * function is tasked to assign the security context of the logged in user to
 * that process. However, the rate of success of inserting the token into the
 * process ultimately depends on the caller.
 *
 * The caller will either succeed or fail at acquiring SE_ASSIGNPRIMARYTOKEN_PRIVILEGE
 * privilege depending on the security context of the user. If it's allowed, the caller
 * would generally acquire such privilege immediately but if not, the caller will attempt
 * to do a second try.
 */
static
NTSTATUS
InsertTokenToProcessCommon(
    _In_ BOOL ImpersonateAsSelf,
    _In_ HANDLE ProcessHandle,
    _In_ HANDLE ThreadHandle,
    _In_ HANDLE DuplicatedTokenHandle,
    _In_ BOOL KernelCopy)
{
    NTSTATUS Status;
    PROCESS_ACCESS_TOKEN AccessToken;
    BOOLEAN PrivilegeSet;
    BOOLEAN HavePrivilege;

    /*
     * Assume the SE_ASSIGNPRIMARYTOKEN_PRIVILEGE
     * privilege hasn't been set.
     */
    PrivilegeSet = FALSE;

    /*
     * The caller asked that we must impersonate as
     * ourselves, that is, we'll be going to impersonate
     * the security context of the calling process. If
     * self impersonation fails then the caller has
     * to do a "rinse and repeat" approach.
     */
    if (ImpersonateAsSelf)
    {
        Status = RtlImpersonateSelf(SecurityImpersonation);
        if (!NT_SUCCESS(Status))
        {
            ERR("RtlImpersonateSelf(SecurityImpersonation) failed, Status 0x%08x\n", Status);
            return Status;
        }
    }

    /*
     * Attempt to acquire the process primary token assignment privilege
     * in case we actually need it.
     * The call will either succeed or fail when the caller has (or has not)
     * enough rights.
     * The last situation may not be dramatic for us. Indeed it may happen
     * that the user-provided token is a restricted version of the caller's
     * primary token (aka. a "child" token), or both tokens inherit (i.e. are
     * children, and are together "siblings") from a common parent token.
     * In this case the NT kernel allows us to assign the token to the child
     * process without the need for the assignment privilege, which is fine.
     * On the contrary, if the user-provided token is completely arbitrary,
     * then the NT kernel will enforce the presence of the assignment privilege:
     * because we failed (by assumption) to assign the privilege, the process
     * token assignment will fail as required. It is then the job of the
     * caller to manually acquire the necessary privileges.
     */
    Status = RtlAdjustPrivilege(SE_ASSIGNPRIMARYTOKEN_PRIVILEGE,
                                TRUE, TRUE, &PrivilegeSet);
    HavePrivilege = NT_SUCCESS(Status);
    if (!HavePrivilege)
    {
        ERR("RtlAdjustPrivilege(SE_ASSIGNPRIMARYTOKEN_PRIVILEGE) failed, Status 0x%08lx, "
            "attempting to continue without it...\n", Status);
    }

    /*
     * Assign the duplicated token and thread
     * handle to the structure so that we'll
     * use it to assign the primary token
     * to process.
     */
    AccessToken.Token = DuplicatedTokenHandle;
    AccessToken.Thread = ThreadHandle;

    /*
     * Set the new process token: our own duplicate itself, or (KernelCopy) a primary copy the
     * kernel makes of the caller's token, as process creation with a token does on Windows
     */
    Status = NtSetInformationProcess(ProcessHandle,
                                     KernelCopy ? ProcessRosAccessTokenCopy : ProcessAccessToken,
                                     (PVOID)&AccessToken,
                                     sizeof(AccessToken));

    /* Restore the privilege */
    if (HavePrivilege)
    {
        RtlAdjustPrivilege(SE_ASSIGNPRIMARYTOKEN_PRIVILEGE,
                           PrivilegeSet, TRUE, &PrivilegeSet);
    }

    /*
     * Check again if the caller wanted to impersonate
     * as self. If that is the case we must revert this
     * impersonation back.
     */
    if (ImpersonateAsSelf)
    {
        RevertToSelf();
    }

    /*
     * Finally, check if we actually succeeded on assigning
     * a primary token to the process. If we failed, oh well,
     * asta la vista baby e arrivederci. The caller has to do
     * a rinse and repeat approach.
     */
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to assign primary token to the process (Status 0x%08lx)\n", Status);
        return Status;
    }

    return STATUS_SUCCESS;
}

/*
 * The caller's descriptor decides; an owner, group or DACL it leaves out
 * comes from the default descriptor, as creation would have defaulted it.
 * Returns the descriptor to apply: the caller's own when it is complete.
 */
static PSECURITY_DESCRIPTOR
MergeProcessSecurity(
    _In_ PSECURITY_DESCRIPTOR Explicit,
    _In_ PSECURITY_DESCRIPTOR Default,
    _Out_ PSECURITY_DESCRIPTOR Merged)
{
    const SECURITY_DESCRIPTOR_CONTROL DaclBits = SE_DACL_AUTO_INHERIT_REQ |
                                                 SE_DACL_AUTO_INHERITED |
                                                 SE_DACL_PROTECTED;
    PSECURITY_DESCRIPTOR DaclSource = Explicit;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    PSID Owner = NULL, Group = NULL;
    PACL Dacl = NULL;
    BOOL Present = FALSE, Defaulted;
    DWORD Revision;

    if (!GetSecurityDescriptorOwner(Explicit, &Owner, &Defaulted)) Owner = NULL;
    if (!GetSecurityDescriptorGroup(Explicit, &Group, &Defaulted)) Group = NULL;
    if (!GetSecurityDescriptorDacl(Explicit, &Present, &Dacl, &Defaulted)) Present = FALSE;
    if (Owner && Group && Present) return Explicit;

    if (!Owner) GetSecurityDescriptorOwner(Default, &Owner, &Defaulted);
    if (!Group) GetSecurityDescriptorGroup(Default, &Group, &Defaulted);
    if (!Present)
    {
        DaclSource = Default;
        GetSecurityDescriptorDacl(Default, &Present, &Dacl, &Defaulted);
    }
    InitializeSecurityDescriptor(Merged, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorOwner(Merged, Owner, FALSE);
    SetSecurityDescriptorGroup(Merged, Group, FALSE);
    SetSecurityDescriptorDacl(Merged, Present, Dacl, FALSE);
    if (GetSecurityDescriptorControl(DaclSource, &Control, &Revision))
        SetSecurityDescriptorControl(Merged, DaclBits, Control & DaclBits);
    return Merged;
}

/*
 * ntdll exports RtlAddMandatoryAce only from NT 6 on, so an NT 5 export
 * version cannot import it. The label ACE has the layout of an access ACE
 * with the policy bits as its mask; build it directly there.
 */
static NTSTATUS
AddProcessLabelAce(
    PACL Acl,
    PSID LabelSid,
    ULONG Policy)
{
#if (DLL_EXPORT_VERSION >= _WIN32_WINNT_VISTA)
    return RtlAddMandatoryAce(Acl, ACL_REVISION, 0, LabelSid,
                              SYSTEM_MANDATORY_LABEL_ACE_TYPE, Policy);
#else
    ULONG AceBuffer[(sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE + sizeof(ULONG) - 1) / sizeof(ULONG)];
    PACCESS_ALLOWED_ACE Ace = (PVOID)AceBuffer;
    DWORD SidLength = GetLengthSid(LabelSid);

    if (Policy & ~SYSTEM_MANDATORY_LABEL_VALID_MASK)
        return STATUS_INVALID_PARAMETER;
    if (SidLength > SECURITY_MAX_SID_SIZE)
        return STATUS_INVALID_PARAMETER;

    Ace->Header.AceType = SYSTEM_MANDATORY_LABEL_ACE_TYPE;
    Ace->Header.AceFlags = 0;
    Ace->Header.AceSize = (WORD)(FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + SidLength);
    Ace->Mask = Policy;
    CopySid(SidLength, (PSID)&Ace->SidStart, LabelSid);

    if (!AddAce(Acl, ACL_REVISION, MAXDWORD, Ace, Ace->Header.AceSize))
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
#endif
}

/*
 * The NT 5 creation path installs the primary token after creating both
 * objects. Complete their NT 6 labels before releasing the suspended thread.
 * Native ProcessAccessToken assignment alone does not relabel objects.
 * Token gives the level (TOKEN_QUERY). The ceiling is the assigned token: Token is
 * impersonated, or, when NewThread is given (the caller's handle may lack the rights
 * to impersonate with), the new thread, whose token is the one assigned.
 */
static BOOL
SetProcessTokenLabel(
    HANDLE Object,
    HANDLE Token,
    HANDLE NewThread,
    PSECURITY_DESCRIPTOR ExplicitDescriptor)
{
    ULONG TokenBuffer[(sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE + sizeof(ULONG) - 1) / sizeof(ULONG)];
    PTOKEN_MANDATORY_LABEL Label = (PVOID)TokenBuffer;
    ULONG AclBuffer[16], Length, Index;
    SECURITY_DESCRIPTOR Descriptor;
    PSECURITY_DESCRIPTOR Existing = NULL;
    PACE_HEADER Ace;
    PACL Sacl = NULL;
    BOOLEAN HasLabel = FALSE;
    BOOL Present, Defaulted, Ret;
    DWORD Error;
    NTSTATUS Status;

    if (!GetTokenInformation(Token, TokenIntegrityLevel, TokenBuffer, sizeof(TokenBuffer), &Length))
        return FALSE;

    if (ExplicitDescriptor &&
        GetSecurityDescriptorSacl(ExplicitDescriptor, &Present, &Sacl, &Defaulted) &&
        Present && Sacl)
    {
        for (Index = 0; Index < Sacl->AceCount; ++Index)
        {
            if (!GetAce(Sacl, Index, (PVOID *)&Ace)) return FALSE;
            if (Ace->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE) HasLabel = TRUE;
        }
    }

    if (HasLabel)
    {
        /* Creation has already validated the explicit label and added its minimum policy. */
        Error = GetSecurityInfo(Object, SE_KERNEL_OBJECT, LABEL_SECURITY_INFORMATION,
                                NULL, NULL, NULL, &Sacl, &Existing);
        if (Error != ERROR_SUCCESS)
        {
            SetLastError(Error);
            return FALSE;
        }
    }
    else
    {
        Sacl = (PACL)AclBuffer;
        InitializeAcl(Sacl, sizeof(AclBuffer), ACL_REVISION);
        Status = AddProcessLabelAce(Sacl, Label->Label.Sid,
                                    SYSTEM_MANDATORY_LABEL_NO_WRITE_UP | SYSTEM_MANDATORY_LABEL_NO_READ_UP);
        if (!NT_SUCCESS(Status))
        {
            SetLastError(RtlNtStatusToDosError(Status));
            return FALSE;
        }
    }

    InitializeSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorSacl(&Descriptor, TRUE, Sacl, FALSE);

    /* Use the assigned token for the label ceiling, just as during NT 6 creation. */
    if (NewThread)
    {
        SECURITY_QUALITY_OF_SERVICE Sqos;

        Sqos.Length = sizeof(Sqos);
        Sqos.ImpersonationLevel = SecurityImpersonation;
        Sqos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
        Sqos.EffectiveOnly = FALSE;
        Status = NtImpersonateThread(NtCurrentThread(), NewThread, &Sqos);
        Ret = NT_SUCCESS(Status);
        if (!Ret) SetLastError(RtlNtStatusToDosError(Status));
    }
    else
    {
        Ret = ImpersonateLoggedOnUser(Token);
    }
    if (Ret)
    {
        Ret = SetKernelObjectSecurity(Object, LABEL_SECURITY_INFORMATION, &Descriptor);
        Error = GetLastError();
        if (!RevertToSelf())
        {
            Error = GetLastError();
            Ret = FALSE;
        }
        /* Creation reports a missing relabel privilege, unlike a later label update. */
        if (!Ret && Error == ERROR_INVALID_LABEL) Error = ERROR_PRIVILEGE_NOT_HELD;
    }
    else
    {
        Error = GetLastError();
    }
    if (Existing) LocalFree(Existing);
    if (!Ret) SetLastError(Error);
    return Ret;
}

/**
 * @brief
 * Internal function that serves as a helper for
 * CreateProcessAsUserW/A routines on creating
 * a process within the context of the logged in
 * user.
 *
 * @param[in] hToken
 * A handle to an access token that is associated
 * with the logged in user. If the caller does not
 * submit a token, the helper will immediately quit
 * and return success, and the newly created process
 * will be created upon using the default security
 * context.
 *
 * @param[in] dwCreationFlags
 * Bit masks containing the creation process flags.
 * The function uses this parameter to determine
 * if the process wasn't created in a suspended way
 * and if not the function will resume the main thread.
 *
 * @param[in] lpProcessAttributes
 * A pointer to process attributes. This function uses
 * this parameter to gather the security descriptor,
 * if ever present. If it is, this descriptor takes
 * precedence over the default one when setting
 * new security information to the process.
 *
 * @param[in] lpThreadAttributes
 * A pointer to thread attributes. This function uses
 * this parameter to gather the security descriptor,
 * if ever present. If it is, this descriptor takes
 * precedence over the default one when setting
 * new security information to the thread.
 *
 * @param[in,out] lpProcessInformation
 * A pointer to a structure that contains process creation
 * information data. Such pointer contains the process
 * and thread handles and whatnot.
 *
 * @return
 * Returns TRUE if the helper has successfully assigned
 * the newly created process the user's security context
 * to that process, otherwise FALSE is returned.
 *
 * @remarks
 * In order for the helper function to assign the primary
 * token to the process, it has to do a "rinse and repeat"
 * approach. That is, the helper will stop the impersonation
 * and attempt to assign the token to process by acting
 * on behalf of the main process' security context. If that
 * fails, the function will do a second attempt by doing this
 * but with impersonation enabled instead.
 */
static
BOOL
CreateProcessAsUserCommon(
    _In_opt_ HANDLE hToken,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _Inout_ LPPROCESS_INFORMATION lpProcessInformation)
{
    NTSTATUS Status = STATUS_SUCCESS, StatusOnExit;
    DWORD SecurityError = ERROR_SUCCESS;
    BOOL Success;
    TOKEN_TYPE Type;
    ULONG ReturnLength;
    PSECURITY_DESCRIPTOR DefaultSd = NULL, ProcessSd, ThreadSd;
    SECURITY_DESCRIPTOR MergedProcessSd, MergedThreadSd;
    HANDLE hTokenDup = NULL, AssignToken = NULL;
    BOOL NoQuery = FALSE, KernelCopy = FALSE;
    OBJECT_BASIC_INFORMATION HandleInfo;
    HANDLE OriginalImpersonationToken = NULL;
    HANDLE NullToken = NULL;

    if (hToken != NULL)
    {
        /*
         * The order of the failures, measured on Windows Server 2022 for every combination of
         * TOKEN_QUERY, TOKEN_DUPLICATE and TOKEN_ASSIGN_PRIMARY: a handle without
         * TOKEN_ASSIGN_PRIMARY fails with ERROR_ACCESS_DENIED whatever the token; then the level
         * (ERROR_BAD_IMPERSONATION_LEVEL) and the privilege (ERROR_PRIVILEGE_NOT_HELD), which
         * the kernel decides; only then a handle without TOKEN_QUERY fails with
         * ERROR_ACCESS_DENIED. TOKEN_DUPLICATE is not needed.
         */
        Status = NtQueryInformationToken(hToken,
                                         TokenType,
                                         &Type,
                                         sizeof(Type),
                                         &ReturnLength);
        if (Status == STATUS_ACCESS_DENIED)
        {
            NoQuery = TRUE;
        }
        else if (!NT_SUCCESS(Status))
        {
            ERR("NtQueryInformationToken() failed, Status 0x%08x\n", Status);
            Success = FALSE;
            goto Quit;
        }

        /*
         * Windows takes an impersonation token as well (the token a logon with
         * LOGON32_LOGON_NETWORK_CLEARTEXT returns, as OpenSSH's sshd passes it) when its level
         * is impersonation or above, and makes the primary token of the process from it. A
         * lower level fails below, in the duplication or the kernel's copy.
         */
        if (!NoQuery && Type != TokenPrimary && Type != TokenImpersonation)
        {
            ERR("Wrong token type for token 0x%p, expected a primary or impersonation token, got %ld\n", hToken, Type);
            Status = STATUS_BAD_TOKEN_TYPE;
            Success = FALSE;
            goto Quit;
        }

        /* TOKEN_ASSIGN_PRIMARY first; the kernel checks it again where it takes the token */
        if (NT_SUCCESS(NtQueryObject(hToken, ObjectBasicInformation, &HandleInfo, sizeof(HandleInfo), NULL)) &&
            !(HandleInfo.GrantedAccess & TOKEN_ASSIGN_PRIMARY))
        {
            Status = STATUS_ACCESS_DENIED;
            Success = FALSE;
            goto Quit;
        }

        /*
         * Open the original token of the calling thread
         * and halt the impersonation for the moment
         * being. The opened thread token will be cached
         * so that we will restore it back when we're done.
         */
        Status = NtOpenThreadToken(NtCurrentThread(),
                                   TOKEN_QUERY | TOKEN_IMPERSONATE,
                                   TRUE,
                                   &OriginalImpersonationToken);
        if (!NT_SUCCESS(Status))
        {
            /* We failed? Does this thread have a token at least? */
            OriginalImpersonationToken = NULL;
            if (Status != STATUS_NO_TOKEN)
            {
                /*
                 * OK so this thread has a token but we
                 * could not open it for whatever reason.
                 * Bail out then.
                 */
                ERR("Failed to open thread token with 0x%08lx\n", Status);
                Success = FALSE;
                goto Quit;
            }
        }
        else
        {
            /* We succeeded, stop the impersonation for now */
            Status = NtSetInformationThread(NtCurrentThread(),
                                            ThreadImpersonationToken,
                                            &NullToken,
                                            sizeof(NullToken));
            if (!NT_SUCCESS(Status))
            {
                ERR("Failed to stop impersonation with 0x%08lx\n", Status);
                Success = FALSE;
                goto Quit;
            }
        }

        /*
         * Without TOKEN_QUERY nothing below can be done, but the level and the privilege come
         * first: the kernel decides them while it gives the process a copy of the token, and
         * the call then fails for the missing right (the process is ended at Quit).
         */
        if (NoQuery)
        {
            Status = InsertTokenToProcessCommon(TRUE,
                                                lpProcessInformation->hProcess,
                                                lpProcessInformation->hThread,
                                                hToken,
                                                TRUE);
            if (!NT_SUCCESS(Status))
            {
                /*
                 * The second try of the path below, without impersonating ourselves: a restricted
                 * caller cannot open its own token for that, and the kernel's answer (the privilege)
                 * is the one to report
                 */
                Status = NtSetInformationThread(NtCurrentThread(),
                                                ThreadImpersonationToken,
                                                &OriginalImpersonationToken,
                                                sizeof(OriginalImpersonationToken));
                if (NT_SUCCESS(Status))
                {
                    Status = InsertTokenToProcessCommon(FALSE,
                                                        lpProcessInformation->hProcess,
                                                        lpProcessInformation->hThread,
                                                        hToken,
                                                        TRUE);
                    NtSetInformationThread(NtCurrentThread(),
                                           ThreadImpersonationToken,
                                           &NullToken,
                                           sizeof(NullToken));
                }
            }
            if (NT_SUCCESS(Status))
                Status = STATUS_ACCESS_DENIED;
            Success = FALSE;
            goto Quit;
        }

        /*
         * Create a security descriptor that will be common for the
         * newly created process on behalf of the context user.
         */
        if (!CreateDefaultProcessSecurityCommon(hToken, &DefaultSd))
        {
            ERR("Failed to create common security descriptor for the token for new process\n");
            SecurityError = GetLastError();
            Status = STATUS_UNSUCCESSFUL;
            Success = FALSE;
            goto Quit;
        }

        /*
         * The process is given a primary copy that the kernel makes from the caller's own handle,
         * whether the handle has TOKEN_DUPLICATE or not: Windows takes a handle with
         * TOKEN_ASSIGN_PRIMARY (measured on Windows Server 2022, primary and impersonation
         * tokens alike), and the kernel checks TOKEN_ASSIGN_PRIMARY, the level, the privilege or
         * the child-of-own-token rule. The descriptor of the copy comes from the token itself
         * (owner, primary group, default DACL and the query right of the Administrators), as the
         * first process of a secondary logon has it on Windows; a duplicate made here with a
         * descriptor of our own gave only the owner and SYSTEM access. The label steps below
         * impersonate the new thread instead of a token handle of ours.
         */
        hTokenDup = NULL;
        AssignToken = hToken;
        KernelCopy = TRUE;
        Status = STATUS_SUCCESS;

        /*
         * Now it's time to set the primary token into
         * the process. On the first try, do it by
         * impersonating the security context of the
         * calling process (impersonate as self).
         */
        Status = InsertTokenToProcessCommon(TRUE,
                                            lpProcessInformation->hProcess,
                                            lpProcessInformation->hThread,
                                            AssignToken,
                                            KernelCopy);
        if (!NT_SUCCESS(Status))
        {
            /*
             * OK, we failed. Our second (and last try) is to not
             * impersonate as self but instead we will try by setting
             * the original impersonation (thread) token and set the
             * primary token to the process through this way. This is
             * what we call -- the "rinse and repeat" approach.
             */
            Status = NtSetInformationThread(NtCurrentThread(),
                                            ThreadImpersonationToken,
                                            &OriginalImpersonationToken,
                                            sizeof(OriginalImpersonationToken));
            if (!NT_SUCCESS(Status))
            {
                ERR("Failed to restore impersonation token for setting process token, Status 0x%08lx\n", Status);
                Success = FALSE;
                goto Quit;
            }

            /* Retry again */
            Status = InsertTokenToProcessCommon(FALSE,
                                                lpProcessInformation->hProcess,
                                                lpProcessInformation->hThread,
                                                AssignToken,
                                                KernelCopy);
            if (!NT_SUCCESS(Status))
            {
                /* Even the second try failed, bail out... */
                ERR("Failed to insert the primary token into process, Status 0x%08lx\n", Status);
                Success = FALSE;
                goto Quit;
            }

            /* All good, now stop impersonation */
            Status = NtSetInformationThread(NtCurrentThread(),
                                            ThreadImpersonationToken,
                                            &NullToken,
                                            sizeof(NullToken));
            if (!NT_SUCCESS(Status))
            {
                ERR("Failed to unset impersonationg token after setting process token, Status 0x%08lx\n", Status);
                Success = FALSE;
                goto Quit;
            }
        }

        /*
         * FIXME: As we have successfully set up a primary token to
         * the newly created process, we must set up as well a definite
         * limit of quota charges for this process on the context of
         * this user.
         */

        /*
         * As we have successfully set the token into the process now
         * it is time that we set up new security information for both
         * the process and its thread as well, that is, these securable
         * objects will grant a security descriptor. The security descriptors
         * provided by the caller take precedence so we should use theirs
         * if possible in this case. Otherwise both the process and thread
         * will receive the default security descriptor that we have created
         * ourselves.
         *
         * BEAR IN MIND!!! AT THE MOMENT when these securable objects get new
         * security information, the process (and the thread) can't be opened
         * by the creator anymore as the new owner will take in charge of
         * the process and future objects that are going to be created within
         * the process. For further information in regard of the documentation
         * see https://docs.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessasuserw.
         */
        if (lpProcessAttributes && lpProcessAttributes->lpSecurityDescriptor)
        {
            ProcessSd = MergeProcessSecurity(lpProcessAttributes->lpSecurityDescriptor,
                                             DefaultSd, &MergedProcessSd);
        }
        else
        {
            ProcessSd = DefaultSd;
        }

        if (lpThreadAttributes && lpThreadAttributes->lpSecurityDescriptor)
        {
            ThreadSd = MergeProcessSecurity(lpThreadAttributes->lpSecurityDescriptor,
                                            DefaultSd, &MergedThreadSd);
        }
        else
        {
            ThreadSd = DefaultSd;
        }

        /* Without a duplicate of ours the label steps use the caller's handle (for the level) and the new thread */
        if (!SetProcessTokenLabel(lpProcessInformation->hProcess, AssignToken,
                                   hTokenDup ? NULL : lpProcessInformation->hThread,
                                   lpProcessAttributes ? lpProcessAttributes->lpSecurityDescriptor : NULL) ||
            !SetProcessTokenLabel(lpProcessInformation->hThread, AssignToken,
                                   hTokenDup ? NULL : lpProcessInformation->hThread,
                                   lpThreadAttributes ? lpThreadAttributes->lpSecurityDescriptor : NULL))
        {
            SecurityError = GetLastError();
            Status = STATUS_UNSUCCESSFUL;
            Success = FALSE;
            goto Quit;
        }

        /* Set new security info to the process and thread now */
        if (!InsertProcessSecurityCommon(lpProcessInformation->hProcess,
                                         lpProcessInformation->hThread,
                                         ProcessSd,
                                         ThreadSd))
        {
            ERR("Failed to set new security information for process and thread\n");
            SecurityError = GetLastError();
            Status = STATUS_UNSUCCESSFUL;
            Success = FALSE;
            goto Quit;
        }

        Success = TRUE;
    }

    /*
     * If the caller did not supply a token then just declare
     * ourselves as job done. The newly created process will use
     * the default security context at this point anyway.
     */
    TRACE("No token supplied, the process will use default security context\n");
    Success = TRUE;

Quit:
    /* Our duplicate, if one was made; the caller's handle stays the caller's */
    if (hTokenDup != NULL)
    {
        NtClose(hTokenDup);
    }

    /*
     * If we successfully opened the thread token before
     * and stopped the impersonation then we have to assign
     * its original token back and close that token we have
     * referenced it.
     */
    if (OriginalImpersonationToken != NULL)
    {
        StatusOnExit = NtSetInformationThread(NtCurrentThread(),
                                              ThreadImpersonationToken,
                                              &OriginalImpersonationToken,
                                              sizeof(OriginalImpersonationToken));

        /*
         * We really must assert ourselves that we successfully
         * set the original token back, otherwise if we fail
         * then something is seriously going wrong....
         * The status code is cached in a separate status
         * variable because we would not want to tamper
         * with the original status code that could have been
         * returned by someone else above in this function code.
         */
        ASSERT(NT_SUCCESS(StatusOnExit));

        /* De-reference it */
        NtClose(OriginalImpersonationToken);
    }

    /*
     * On any failure the process goes: it is terminated, and its handles are closed rather than left to a
     * caller that is told the call failed (and may be in another session). Then the last
     * error is set, after the closes, which could change it.
     */
    if (!Success)
    {
        if (NT_SUCCESS(Status)) Status = STATUS_UNSUCCESSFUL;
        /*
         * The handle was created with full access, so this does not fail in practice. If it ever did, the
         * process (still suspended) would be left behind with nobody holding a handle: there is nothing
         * more the caller could do with it, so the result is not used.
         */
        TerminateProcess(lpProcessInformation->hProcess, Status);
        CloseHandle(lpProcessInformation->hThread);
        CloseHandle(lpProcessInformation->hProcess);
        ZeroMemory(lpProcessInformation, sizeof(*lpProcessInformation));
        SetLastError(SecurityError ? SecurityError : RtlNtStatusToDosError(Status));
    }
    else if (!(dwCreationFlags & CREATE_SUSPENDED))
    {
        /* Resume the main thread only after completing its security. */
        ResumeThread(lpProcessInformation->hThread);
    }

    /* Free the security descriptor from memory */
    if (DefaultSd != NULL)
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, DefaultSd);
    }

    return Success;
}


/*
 * The token that CreateProcessAsUser hands to kernel32 when it creates the process. kernel32 uses it only to place
 * the process in the token's session. A token of the caller's own session is not passed: with a token present
 * kernel32 leaves the caller's process and thread descriptors out of the creation (the creation of a process with a
 * user token takes its security from the token), but CreateProcessAsUserCommon relies on the creation having
 * validated an explicit descriptor (a label above the caller fails creation). So the process is created as without a
 * token, and the helper below gives it the token and the descriptors.
 */
static
HANDLE
GetCreationToken(
    _In_opt_ HANDLE hToken)
{
    ULONG TokenSession, Length;

    if (hToken != NULL &&
        NT_SUCCESS(NtQueryInformationToken(hToken, TokenSessionId, &TokenSession, sizeof(TokenSession), &Length)) &&
        TokenSession != NtCurrentPeb()->SessionId)
        return hToken;

    return NULL;
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
CreateProcessAsUserA(
    _In_opt_ HANDLE hToken,
    _In_opt_ LPCSTR lpApplicationName,
    _Inout_opt_ LPSTR lpCommandLine,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ BOOL bInheritHandles,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPVOID lpEnvironment,
    _In_opt_ LPCSTR lpCurrentDirectory,
    _In_ LPSTARTUPINFOA lpStartupInfo,
    _Out_ LPPROCESS_INFORMATION lpProcessInformation)
{
    TRACE("%p %s %s %p %p %d 0x%08x %p %s %p %p\n", hToken, debugstr_a(lpApplicationName),
        debugstr_a(lpCommandLine), lpProcessAttributes, lpThreadAttributes, bInheritHandles,
        dwCreationFlags, lpEnvironment, debugstr_a(lpCurrentDirectory), lpStartupInfo, lpProcessInformation);

    /* Create the process with a suspended main thread, in the token's session (see CreateProcessAsUserW) */
    if (!CreateProcessInternalA(GetCreationToken(hToken),
                                lpApplicationName,
                                lpCommandLine,
                                lpProcessAttributes,
                                lpThreadAttributes,
                                bInheritHandles,
                                dwCreationFlags | CREATE_SUSPENDED,
                                lpEnvironment,
                                lpCurrentDirectory,
                                lpStartupInfo,
                                lpProcessInformation,
                                NULL))
    {
        ERR("CreateProcessInternalA failed, last error: %d\n", GetLastError());
        return FALSE;
    }

    /* Call the helper function */
    return CreateProcessAsUserCommon(hToken,
                                     dwCreationFlags,
                                     lpProcessAttributes,
                                     lpThreadAttributes,
                                     lpProcessInformation);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
CreateProcessAsUserW(
    _In_opt_ HANDLE hToken,
    _In_opt_ LPCWSTR lpApplicationName,
    _Inout_opt_ LPWSTR lpCommandLine,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ BOOL bInheritHandles,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPVOID lpEnvironment,
    _In_opt_ LPCWSTR lpCurrentDirectory,
    _In_ LPSTARTUPINFOW lpStartupInfo,
    _Out_ LPPROCESS_INFORMATION lpProcessInformation)
{
    TRACE("%p %s %s %p %p %d 0x%08x %p %s %p %p\n", hToken, debugstr_w(lpApplicationName),
        debugstr_w(lpCommandLine), lpProcessAttributes, lpThreadAttributes, bInheritHandles,
        dwCreationFlags, lpEnvironment, debugstr_w(lpCurrentDirectory), lpStartupInfo, lpProcessInformation);

    /*
     * Create the process with a suspended main thread. The token goes to kernel32 so that the process is
     * created in the token's session; it is given the token below.
     */
    if (!CreateProcessInternalW(GetCreationToken(hToken),
                                lpApplicationName,
                                lpCommandLine,
                                lpProcessAttributes,
                                lpThreadAttributes,
                                bInheritHandles,
                                dwCreationFlags | CREATE_SUSPENDED,
                                lpEnvironment,
                                lpCurrentDirectory,
                                lpStartupInfo,
                                lpProcessInformation,
                                NULL))
    {
        ERR("CreateProcessInternalW failed, last error: %d\n", GetLastError());
        return FALSE;
    }

    /* Call the helper function */
    return CreateProcessAsUserCommon(hToken,
                                     dwCreationFlags,
                                     lpProcessAttributes,
                                     lpThreadAttributes,
                                     lpProcessInformation);
}


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserA(
    _In_ LPSTR lpszUsername,
    _In_opt_ LPSTR lpszDomain,
    _In_opt_ LPSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken)
{
    return LogonUserExA(lpszUsername,
                        lpszDomain,
                        lpszPassword,
                        dwLogonType,
                        dwLogonProvider,
                        phToken,
                        NULL,
                        NULL,
                        NULL,
                        NULL);
}


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserExA(
    _In_ LPSTR lpszUsername,
    _In_opt_ LPSTR lpszDomain,
    _In_opt_ LPSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    UNICODE_STRING UserName;
    UNICODE_STRING Domain;
    UNICODE_STRING Password;
    BOOL ret = FALSE;

    UserName.Buffer = NULL;
    Domain.Buffer = NULL;
    Password.Buffer = NULL;

    if (!RtlCreateUnicodeStringFromAsciiz(&UserName, lpszUsername))
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto UsernameDone;
    }

    if (!RtlCreateUnicodeStringFromAsciiz(&Domain, lpszDomain))
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto DomainDone;
    }

    if (!RtlCreateUnicodeStringFromAsciiz(&Password, lpszPassword))
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto PasswordDone;
    }

    ret = LogonUserExW(UserName.Buffer,
                       Domain.Buffer,
                       Password.Buffer,
                       dwLogonType,
                       dwLogonProvider,
                       phToken,
                       ppLogonSid,
                       ppProfileBuffer,
                       pdwProfileLength,
                       pQuotaLimits);

    if (Password.Buffer != NULL)
        RtlFreeUnicodeString(&Password);

PasswordDone:
    if (Domain.Buffer != NULL)
        RtlFreeUnicodeString(&Domain);

DomainDone:
    if (UserName.Buffer != NULL)
        RtlFreeUnicodeString(&UserName);

UsernameDone:
    return ret;
}


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken)
{
    return LogonUserExW(lpszUsername,
                        lpszDomain,
                        lpszPassword,
                        dwLogonType,
                        dwLogonProvider,
                        phToken,
                        NULL,
                        NULL,
                        NULL,
                        NULL);
}


BOOL
WINAPI
LogonUserExExW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _In_opt_ PTOKEN_GROUPS pTokenGroups,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits);


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserExW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    return LogonUserExExW(lpszUsername,
                          lpszDomain,
                          lpszPassword,
                          dwLogonType,
                          dwLogonProvider,
                          NULL,
                          phToken,
                          ppLogonSid,
                          ppProfileBuffer,
                          pdwProfileLength,
                          pQuotaLimits);
}


/*
 * @implemented
 *
 * LOGON32_LOGON_NETWORK_CLEARTEXT (used by OpenSSH for password logons) is an
 * interactive-format logon that yields an impersonation token. The groups of
 * pTokenGroups are added to the token with the attributes the caller gives them.
 */
BOOL
WINAPI
LogonUserExExW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _In_opt_ PTOKEN_GROUPS pTokenGroups,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    SID_IDENTIFIER_AUTHORITY LocalAuthority = {SECURITY_LOCAL_SID_AUTHORITY};
    SID_IDENTIFIER_AUTHORITY SystemAuthority = {SECURITY_NT_AUTHORITY};
    PSID LogonSid = NULL;
    PSID LocalSid = NULL;
    LSA_STRING OriginName;
    UNICODE_STRING DomainName;
    UNICODE_STRING UserName;
    UNICODE_STRING Password;
    PMSV1_0_INTERACTIVE_LOGON AuthInfo = NULL;
    ULONG AuthInfoLength;
    ULONG_PTR Ptr;
    TOKEN_SOURCE TokenSource;
    PTOKEN_GROUPS TokenGroups = NULL;
    PMSV1_0_INTERACTIVE_PROFILE ProfileBuffer = NULL;
    ULONG ProfileBufferLength = 0;
    LUID Luid = {0, 0};
    LUID LogonId = {0, 0};
    HANDLE TokenHandle = NULL;
    QUOTA_LIMITS QuotaLimits;
    SECURITY_LOGON_TYPE LogonType;
    NTSTATUS SubStatus = STATUS_SUCCESS;
    NTSTATUS Status;

    if ((ppProfileBuffer != NULL && pdwProfileLength == NULL) ||
        (ppProfileBuffer == NULL && pdwProfileLength != NULL))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (ppProfileBuffer != NULL && pdwProfileLength != NULL)
    {
        *ppProfileBuffer = NULL;
        *pdwProfileLength = 0;
    }

    if (phToken != NULL)
        *phToken = NULL;

    switch (dwLogonType)
    {
        case LOGON32_LOGON_INTERACTIVE:
            LogonType = Interactive;
            break;

        case LOGON32_LOGON_NETWORK:
            LogonType = Network;
            break;

        case LOGON32_LOGON_BATCH:
            LogonType = Batch;
            break;

        case LOGON32_LOGON_SERVICE:
            LogonType = Service;
            break;

        case LOGON32_LOGON_NETWORK_CLEARTEXT:
            LogonType = NetworkCleartext;
            break;

        case LOGON32_LOGON_UNLOCK:
            LogonType = Unlock;
            break;

        case LOGON32_LOGON_NEW_CREDENTIALS:
            LogonType = NewCredentials;
            break;

       default:
            ERR("Invalid logon type: %ul\n", dwLogonType);
            Status = STATUS_INVALID_PARAMETER;
            goto done;
    }

    if (LsaHandle == NULL)
    {
        Status = OpenLogonLsaHandle();
        if (!NT_SUCCESS(Status))
            goto done;
    }

    RtlInitAnsiString((PANSI_STRING)&OriginName,
                      "Advapi32 Logon");

    RtlInitUnicodeString(&DomainName,
                         lpszDomain);

    RtlInitUnicodeString(&UserName,
                         lpszUsername);

    RtlInitUnicodeString(&Password,
                         lpszPassword);

    AuthInfoLength = sizeof(MSV1_0_INTERACTIVE_LOGON)+
                     DomainName.MaximumLength +
                     UserName.MaximumLength +
                     Password.MaximumLength;

    AuthInfo = RtlAllocateHeap(RtlGetProcessHeap(),
                               HEAP_ZERO_MEMORY,
                               AuthInfoLength);
    if (AuthInfo == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }

    AuthInfo->MessageType = MsV1_0InteractiveLogon;

    Ptr = (ULONG_PTR)AuthInfo + sizeof(MSV1_0_INTERACTIVE_LOGON);

    AuthInfo->LogonDomainName.Length = DomainName.Length;
    AuthInfo->LogonDomainName.MaximumLength = DomainName.MaximumLength;
    AuthInfo->LogonDomainName.Buffer = (DomainName.Buffer == NULL) ? NULL : (PWCHAR)Ptr;
    if (DomainName.MaximumLength > 0)
    {
        RtlCopyMemory(AuthInfo->LogonDomainName.Buffer,
                      DomainName.Buffer,
                      DomainName.MaximumLength);

        Ptr += DomainName.MaximumLength;
    }

    AuthInfo->UserName.Length = UserName.Length;
    AuthInfo->UserName.MaximumLength = UserName.MaximumLength;
    AuthInfo->UserName.Buffer = (PWCHAR)Ptr;
    if (UserName.MaximumLength > 0)
        RtlCopyMemory(AuthInfo->UserName.Buffer,
                      UserName.Buffer,
                      UserName.MaximumLength);

    Ptr += UserName.MaximumLength;

    AuthInfo->Password.Length = Password.Length;
    AuthInfo->Password.MaximumLength = Password.MaximumLength;
    AuthInfo->Password.Buffer = (PWCHAR)Ptr;
    if (Password.MaximumLength > 0)
        RtlCopyMemory(AuthInfo->Password.Buffer,
                      Password.Buffer,
                      Password.MaximumLength);

    /* Create the Logon SID */
    AllocateLocallyUniqueId(&LogonId);
    Status = RtlAllocateAndInitializeSid(&SystemAuthority,
                                         SECURITY_LOGON_IDS_RID_COUNT,
                                         SECURITY_LOGON_IDS_RID,
                                         LogonId.HighPart,
                                         LogonId.LowPart,
                                         SECURITY_NULL_RID,
                                         SECURITY_NULL_RID,
                                         SECURITY_NULL_RID,
                                         SECURITY_NULL_RID,
                                         SECURITY_NULL_RID,
                                         &LogonSid);
    if (!NT_SUCCESS(Status))
        goto done;

    /* Create the Local SID */
    Status = RtlAllocateAndInitializeSid(&LocalAuthority,
                                         1,
                                         SECURITY_LOCAL_RID,
                                         SECURITY_NULL_RID,
                                         SECURITY_NULL_RID,
                                         SECURITY_NULL_RID,
                                         SECURITY_NULL_RID,
                                         SECURITY_NULL_RID,
                                         SECURITY_NULL_RID,
                                         SECURITY_NULL_RID,
                                         &LocalSid);
    if (!NT_SUCCESS(Status))
        goto done;

    /* The caller's groups (pTokenGroups) are added after the logon and local SIDs; the LSA
     * accepts them as local groups of the logon (the caller needs SeTcbPrivilege to have the
     * LSA handle at all). The SIDs stay the caller's: they are only referenced here. */
    if (pTokenGroups != NULL && pTokenGroups->GroupCount > 64)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto done;
    }

    /* Allocate and set the token groups */
    TokenGroups = RtlAllocateHeap(RtlGetProcessHeap(),
                                  HEAP_ZERO_MEMORY,
                                  sizeof(TOKEN_GROUPS) +
                                  ((2 + (pTokenGroups ? pTokenGroups->GroupCount : 0) - ANYSIZE_ARRAY) *
                                   sizeof(SID_AND_ATTRIBUTES)));
    if (TokenGroups == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }

    TokenGroups->GroupCount = 2;
    TokenGroups->Groups[0].Sid = LogonSid;
    TokenGroups->Groups[0].Attributes = SE_GROUP_MANDATORY | SE_GROUP_ENABLED |
                                        SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_LOGON_ID;
    TokenGroups->Groups[1].Sid = LocalSid;
    TokenGroups->Groups[1].Attributes = SE_GROUP_MANDATORY | SE_GROUP_ENABLED |
                                        SE_GROUP_ENABLED_BY_DEFAULT;
    if (pTokenGroups != NULL)
    {
        ULONG i;
        BOOLEAN GivenLogonSid = FALSE;

        for (i = 0; i < pTokenGroups->GroupCount; i++)
        {
            if (pTokenGroups->Groups[i].Sid == NULL || !RtlValidSid(pTokenGroups->Groups[i].Sid))
            {
                Status = STATUS_INVALID_PARAMETER;
                goto done;
            }
            /* A logon SID of the caller (a service controller makes its own, with the attributes of a service
             * token) takes the place of the one made here: a token has one. A caller without SeTcbPrivilege
             * gets the LSA's own check of it (the value is replaced, other attributes are refused). */
            if (!GivenLogonSid && (pTokenGroups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
            {
                GivenLogonSid = TRUE;
                TokenGroups->Groups[0].Sid = pTokenGroups->Groups[i].Sid;
                TokenGroups->Groups[0].Attributes = pTokenGroups->Groups[i].Attributes;
                continue;
            }
            TokenGroups->Groups[TokenGroups->GroupCount].Sid = pTokenGroups->Groups[i].Sid;
            TokenGroups->Groups[TokenGroups->GroupCount].Attributes = pTokenGroups->Groups[i].Attributes;
            TokenGroups->GroupCount++;
        }
    }

    /* Set the token source */
    RtlCopyMemory(TokenSource.SourceName,
                  AdvapiTokenSourceName,
                  sizeof(TokenSource.SourceName));
    AllocateLocallyUniqueId(&TokenSource.SourceIdentifier);

    Status = LsaLogonUser(LsaHandle,
                          &OriginName,
                          LogonType,
                          AuthenticationPackage,
                          (PVOID)AuthInfo,
                          AuthInfoLength,
                          TokenGroups,
                          &TokenSource,
                          (PVOID*)&ProfileBuffer,
                          &ProfileBufferLength,
                          &Luid,
                          &TokenHandle,
                          &QuotaLimits,
                          &SubStatus);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsaLogonUser failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    if (ProfileBuffer != NULL)
    {
        TRACE("ProfileBuffer: %p\n", ProfileBuffer);
        TRACE("MessageType: %u\n", ProfileBuffer->MessageType);

        TRACE("FullName: %p\n", ProfileBuffer->FullName.Buffer);
        TRACE("FullName: %S\n", ProfileBuffer->FullName.Buffer);

        TRACE("LogonServer: %p\n", ProfileBuffer->LogonServer.Buffer);
        TRACE("LogonServer: %S\n", ProfileBuffer->LogonServer.Buffer);
    }

    TRACE("Luid: 0x%08lx%08lx\n", Luid.HighPart, Luid.LowPart);

    if (TokenHandle != NULL)
    {
        TRACE("TokenHandle: %p\n", TokenHandle);
    }

    if (phToken != NULL)
        *phToken = TokenHandle;

    /* FIXME: return ppLogonSid and pQuotaLimits */

done:
    if (ProfileBuffer != NULL)
        LsaFreeReturnBuffer(ProfileBuffer);

    if (!NT_SUCCESS(Status))
    {
        if (TokenHandle != NULL)
            CloseHandle(TokenHandle);
    }

    if (TokenGroups != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, TokenGroups);

    if (LocalSid != NULL)
        RtlFreeSid(LocalSid);

    if (LogonSid != NULL)
        RtlFreeSid(LogonSid);

    if (AuthInfo != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, AuthInfo);

    if (!NT_SUCCESS(Status))
    {
        /* A logon refused for a restriction of the account says which one in the substatus (disabled, expired,
           "must change the password at the next logon", locked out, ...); Windows returns that error */
        if (Status == STATUS_ACCOUNT_RESTRICTION && !NT_SUCCESS(SubStatus))
            Status = SubStatus;
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}

/* EOF */
