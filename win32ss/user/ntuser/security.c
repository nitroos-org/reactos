/*
 * PROJECT:         ReactOS Win32k subsystem
 * LICENSE:         GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:         Security infrastructure of NTUSER component of Win32k
 * COPYRIGHT:       Copyright 2022-2023 George Bișoc <george.bisoc@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserSecurity);

/* FUNCTIONS *****************************************************************/

/**
 * @brief
 * Opens an access token that represents the effective security
 * context of the caller. The purpose of this function is to query
 * the authenticated user that is associated with the security
 * context.
 *
 * @return
 * Returns a handle to an opened access token that represents the
 * security context of the authenticated user, otherwise NULL.
 */
HANDLE
IntGetCurrentAccessToken(VOID)
{
    NTSTATUS Status;
    HANDLE TokenHandle;

    /*
     * Try acquiring the security context by opening
     * the current thread (or so called impersonation)
     * token. Such token represents the effective caller.
     * Otherwise if the current thread does not have a
     * token (hence no impersonation occurs) then open
     * the token of main calling process instead.
     */
    Status = ZwOpenThreadToken(ZwCurrentThread(),
                               TOKEN_QUERY,
                               FALSE,
                               &TokenHandle);
    if (!NT_SUCCESS(Status))
    {
        /*
         * We might likely fail to open the thread
         * token if the process isn't impersonating
         * a client. In scenarios where the server
         * isn't impersonating, open the main process
         * token.
         */
        if (Status == STATUS_NO_TOKEN)
        {
            TRACE("IntGetCurrentAccessToken(): The thread doesn't have a token, trying to open the process one...\n");
            Status = ZwOpenProcessToken(ZwCurrentProcess(),
                                        TOKEN_QUERY,
                                        &TokenHandle);
            if (!NT_SUCCESS(Status))
            {
                /* We failed opening process token as well, bail out... */
                ERR("IntGetCurrentAccessToken(): Failed to capture security context, couldn't open the process token (Status 0x%08lx)\n", Status);
                return NULL;
            }

            /* Return the opened token handle */
            return TokenHandle;
        }

        /* There's a thread token but we couldn't open it so bail out */
        ERR("IntGetCurrentAccessToken(): Failed to capture security context, couldn't open the thread token (Status 0x%08lx)\n", Status);
        return NULL;
    }

    /* Return the opened token handle */
    return TokenHandle;
}

/**
 * @brief
 * Allocates a buffer within UM (user mode) address
 * space area. Such buffer is reserved for security
 * purposes, such as allocating a buffer for a DACL
 * or a security descriptor.
 *
 * @param[in] Length
 * The length of the buffer that has to be allocated,
 * in bytes.
 *
 * @return
 * Returns a pointer to an allocated buffer whose
 * contents are arbitrary. If the function fails,
 * it means no pages are available to reserve for
 * memory allocation for this buffer.
 */
PVOID
IntAllocateSecurityBuffer(
    _In_ SIZE_T Length)
{
    NTSTATUS Status;
    PVOID Buffer = NULL;

    /* Allocate the buffer in UM memory space */
    Status = ZwAllocateVirtualMemory(ZwCurrentProcess(),
                                     &Buffer,
                                     0,
                                     &Length,
                                     MEM_COMMIT,
                                     PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntAllocateSecurityBuffer(): Failed to allocate the buffer (Status 0x%08lx)\n", Status);
        return NULL;
    }

    return Buffer;
}

/**
 * @brief
 * Frees an allocated security buffer from UM
 * memory that is been previously allocated by
 * IntAllocateSecurityBuffer function.
 *
 * @param[in] Buffer
 * A pointer to a buffer whose contents are
 * arbitrary, to be freed from UM memory space.
 *
 * @return
 * Nothing.
 */
VOID
IntFreeSecurityBuffer(
    _In_ PVOID Buffer)
{
    SIZE_T Size = 0;

    ZwFreeVirtualMemory(ZwCurrentProcess(),
                        &Buffer,
                        &Size,
                        MEM_RELEASE);
}

/**
 * @brief
 * Queries the authenticated user security identifier
 * (SID) that is associated with the security context
 * of the access token that is being opened.
 *
 * @param[out] User
 * A pointer to the token user that contains the security
 * identifier of the authenticated user.
 *
 * @return
 * Returns STATUS_SUCCESS if the function has successfully
 * queried the token user. STATUS_UNSUCCESSFUL is returned
 * if the effective token of the caller couldn't be opened.
 * STATUS_NO_MEMORY is returned if memory allocation for
 * token user buffer has failed because of lack of necessary
 * pages reserved for such allocation. A failure NTSTATUS
 * code is returned otherwise.
 *
 * @remarks
 * !!!WARNING!!! -- THE CALLER WHO QUERIES THE TOKEN USER IS
 * RESPONSIBLE TO FREE THE ALLOCATED TOKEN USER BUFFER THAT IS
 * BEING GIVEN.
 */
NTSTATUS
IntQueryUserSecurityIdentification(
    _Out_ PTOKEN_USER *User)
{
    NTSTATUS Status;
    PTOKEN_USER UserToken = NULL;
    HANDLE Token;
    ULONG BufferLength;

    /* Initialize the parameter */
    *User = NULL;

    /* Open the current token of the caller */
    Token = IntGetCurrentAccessToken();
    if (!Token)
    {
        ERR("IntQueryUserSecurityIdentification(): Couldn't capture the token!\n");
        return STATUS_UNSUCCESSFUL;
    }

    /*
     * Since we do not know what the length
     * of the buffer size should be exactly to
     * hold the user data, let the function
     * tell us the size.
     */
    Status = ZwQueryInformationToken(Token,
                                     TokenUser,
                                     NULL,
                                     0,
                                     &BufferLength);
    if (Status == STATUS_BUFFER_TOO_SMALL)
    {
        /*
         * Allocate some memory for the buffer
         * based on the size that the function
         * gave us.
         */
        UserToken = IntAllocateSecurityBuffer(BufferLength);
        if (!UserToken)
        {
            /* Bail out if we failed */
            ERR("IntQueryUserSecurityIdentification(): Couldn't allocate memory for the token user!\n");
            ZwClose(Token);
            return STATUS_NO_MEMORY;
        }
    }
    else if (!NT_SUCCESS(Status))
    {
        ERR("IntQueryUserSecurityIdentification(): Failed to query the necessary length for the buffer (Status 0x%08lx)!\n", Status);
        ZwClose(Token);
        return Status;
    }

    /* Query the user now as we have plenty of space to hold it */
    Status = ZwQueryInformationToken(Token,
                                     TokenUser,
                                     UserToken,
                                     BufferLength,
                                     &BufferLength);
    if (!NT_SUCCESS(Status))
    {
        /* We failed, bail out */
        ERR("IntQueryUserSecurityIdentification(): Failed to query token user (Status 0x%08lx)\n", Status);
        IntFreeSecurityBuffer(UserToken);
        ZwClose(Token);
        return Status;
    }

    /* All good, give the buffer to the caller and close the captured token */
    *User = UserToken;
    ZwClose(Token);

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Assigns a security descriptor to the desktop
 * object during a desktop object parse procedure.
 *
 * @param[in] WinSta
 * A pointer to a window station object, of which
 * such object contains its own security descriptor
 * that will be captured.
 *
 * @param[in] Desktop
 * A pointer to a desktop object that is created
 * during a parse procedure.
 *
 * @param[in] AccessState
 * A pointer to an access state structure that
 * describes the progress state of an access in
 * action.
 *
 * @return
 * Returns STATUS_SUCCESS if the function has successfully
 * assigned new security descriptor to the desktop object.
 * A NTSTATUS failure code is returned otherwise.
 */
NTSTATUS
NTAPI
IntAssignDesktopSecurityOnParse(
    _In_ PWINSTATION_OBJECT WinSta,
    _In_ PDESKTOP Desktop,
    _In_ PACCESS_STATE AccessState)
{
    NTSTATUS Status;
    PSECURITY_DESCRIPTOR CapturedDescriptor;
    BOOLEAN MemoryAllocated;

    /*
     * Capture the security descriptor from
     * the window station. The window station
     * in question has a descriptor that is
     * inheritable and contains desktop access
     * rights as well.
     */
    Status = ObGetObjectSecurity(WinSta,
                                 &CapturedDescriptor,
                                 &MemoryAllocated);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntAssignDesktopSecurityOnParse(): Failed to capture the security descriptor from window station (Status 0x%08lx)\n", Status);
        return Status;
    }

    /* Assign new security to the desktop */
    Status = ObAssignSecurity(AccessState,
                              CapturedDescriptor,
                              Desktop,
                              ExDesktopObjectType);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntAssignDesktopSecurityOnParse(): Failed to assign security information to the desktop object (Status 0x%08lx)\n", Status);
    }

    /* Release the descriptor that we have captured */
    ObReleaseObjectSecurity(CapturedDescriptor, MemoryAllocated);
    return Status;
}

/**
 * @brief
 * Copies object attributes and a security descriptor for them
 * to memory of the process, where the object manager reads
 * them.
 *
 * @param[in] ObjectAttributes
 * The object attributes, in memory of the process.
 *
 * @param[in] Sd
 * The self-relative security descriptor, in kernel memory.
 *
 * @param[out] NewAttributes
 * The copy, to be freed with IntFreeSecurityBuffer.
 *
 * @return
 * Returns STATUS_SUCCESS, or STATUS_NO_MEMORY if there is
 * no memory for the copy. A failure NTSTATUS code is
 * returned otherwise.
 */
static NTSTATUS
IntCopyAttributesWithSecurity(
    _In_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_ PSECURITY_DESCRIPTOR Sd,
    _Out_ POBJECT_ATTRIBUTES *NewAttributes)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG SdLength = RtlLengthSecurityDescriptor(Sd);
    POBJECT_ATTRIBUTES UserCopy;

    UserCopy = IntAllocateSecurityBuffer(sizeof(*UserCopy) + SdLength);
    if (!UserCopy)
        return STATUS_NO_MEMORY;

    _SEH2_TRY
    {
        RtlCopyMemory(UserCopy + 1, Sd, SdLength);
        *UserCopy = *ObjectAttributes;
        UserCopy->SecurityDescriptor = UserCopy + 1;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (NT_SUCCESS(Status))
        *NewAttributes = UserCopy;
    else
        IntFreeSecurityBuffer(UserCopy);
    return Status;
}

/**
 * @brief
 * Gives a new window station, made by a program, an access
 * list where the program gives none and the entries which
 * the WindowStations directory hands down are not right.
 *
 * @param[in] NoName
 * The call has no name: the window station is the one of
 * the logon of the caller.
 *
 * @param[in] ObjectAttributes
 * The object attributes of the call, in memory of the
 * process.
 *
 * @param[out] NewAttributes
 * A copy of them with a security descriptor that has an
 * access list: the captured one of the call if that has a
 * list, or the one made here. To be freed with
 * IntFreeSecurityBuffer; it is in memory of the process too.
 * NULL for a name without a descriptor: ObjectAttributes is
 * to be used as it is.
 *
 * @return
 * Returns STATUS_SUCCESS, or STATUS_NO_MEMORY if there is
 * no memory for the descriptor. A failure NTSTATUS code is
 * returned otherwise, also if the descriptor of the call
 * cannot be captured.
 *
 * @remarks
 * Without a name the logon group of the caller has full
 * access, and there is no entry for everyone. Measured on
 * Windows 10 build 19045, which also has entries for
 * application packages and for accounts of its window and
 * font drivers; these do not exist here. A service gets the
 * list measured for the window station of a service.
 * A thread that acts for another logon, and a call that has
 * a name and a descriptor without an access list, give
 * everyone read, write and execute access, and the desktops
 * inherit nothing.
 * A name without a descriptor takes what the directory
 * hands down (see IntBuildWinStaDirSecurity).
 */
NTSTATUS
NTAPI
IntCreateWindowStationSecurity(
    _In_ BOOLEAN NoName,
    _In_ POBJECT_ATTRIBUTES ObjectAttributes,
    _Outptr_result_maybenull_ POBJECT_ATTRIBUTES *NewAttributes)
{
    enum { User, Owner, Logon, Restricted, Admins, LocalSystem, World, SidCount };
    typedef struct
    {
        UCHAR Flags;
        ACCESS_MASK Mask;
        ULONG Sid;
    } ENTRY;
    static const ENTRY LogonEntries[] =
    {
#define DESKTOP_ENTRY         (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE)
#define SERVICE_DESKTOP_ENTRY (OBJECT_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE | INHERIT_ONLY_ACE)
#define GENERIC_RIGHTS        (GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | GENERIC_ALL)
        { NO_PROPAGATE_INHERIT_ACE, WINSTA_ACCESSCLIPBOARD | WINSTA_ACCESSGLOBALATOMS, User },
        { DESKTOP_ENTRY, GENERIC_RIGHTS, Logon },
        { NO_PROPAGATE_INHERIT_ACE, WINSTA_ACCESS_ALL, Logon },
        { DESKTOP_ENTRY, GENERIC_RIGHTS, Restricted },
        { NO_PROPAGATE_INHERIT_ACE, WINSTA_ACCESS_ALL, Restricted },
        { DESKTOP_ENTRY, GENERIC_EXECUTE | DESKTOP_READOBJECTS | DESKTOP_CREATEWINDOW | DESKTOP_CREATEMENU |
                         DESKTOP_ENUMERATE | DESKTOP_WRITEOBJECTS, Admins },
        { NO_PROPAGATE_INHERIT_ACE, READ_CONTROL | WINSTA_READATTRIBUTES | WINSTA_ACCESSCLIPBOARD |
                                    WINSTA_ACCESSGLOBALATOMS | WINSTA_EXITWINDOWS | WINSTA_ENUMERATE, Admins },
        { DESKTOP_ENTRY, GENERIC_RIGHTS, LocalSystem },
        { NO_PROPAGATE_INHERIT_ACE, WINSTA_ACCESS_ALL, LocalSystem },
#undef GENERIC_RIGHTS
#undef DESKTOP_ENTRY
    };
    static const ENTRY ServiceEntries[] =
    {
        { 0, STANDARD_RIGHTS_REQUIRED | WINSTA_READATTRIBUTES | WINSTA_ACCESSCLIPBOARD | WINSTA_CREATEDESKTOP |
             WINSTA_ACCESSGLOBALATOMS | WINSTA_EXITWINDOWS, User },
        { SERVICE_DESKTOP_ENTRY, STANDARD_RIGHTS_REQUIRED | DESKTOP_READOBJECTS | DESKTOP_CREATEWINDOW |
                                 DESKTOP_CREATEMENU | DESKTOP_HOOKCONTROL | DESKTOP_ENUMERATE |
                                 DESKTOP_WRITEOBJECTS, User },
        { 0, WINSTA_ENUMERATE, Admins },
        { SERVICE_DESKTOP_ENTRY, DESKTOP_READOBJECTS | DESKTOP_ENUMERATE | DESKTOP_WRITEOBJECTS, Admins },
    };
#undef SERVICE_DESKTOP_ENTRY
    static const ENTRY PlainEntries[] =
    {
        { 0, WINSTA_READ | WINSTA_WRITE | WINSTA_EXECUTE, World },
        { 0, WINSTA_READ | WINSTA_WRITE | WINSTA_EXECUTE, Restricted },
        { 0, WINSTA_ACCESS_ALL, Admins },
        { 0, WINSTA_ACCESS_ALL, Owner },
    };
    static SID ServiceSid = { SID_REVISION, 1, { SECURITY_NT_AUTHORITY }, { SECURITY_SERVICE_RID } };
    NTSTATUS Status;
    SECURITY_SUBJECT_CONTEXT SubjectContext;
    PACCESS_TOKEN Token;
    LUID TokenLuid, ProcessLuid;
    PTOKEN_USER TokenUserInfo = NULL;
    PTOKEN_OWNER TokenOwnerInfo = NULL;
    PTOKEN_GROUPS Groups = NULL;
    PSID Sids[SidCount] = { NULL };
    const ENTRY *Entries;
    ULONG Count, AclLength, SdLength, i;
    BOOLEAN Service = FALSE;
    PSID OwnerSid = NULL; /* NULL: the default owner of the token */
    SECURITY_DESCRIPTOR AbsSd;
    PACCESS_ALLOWED_ACE Ace;
    PACL Dacl = NULL;
    PSECURITY_DESCRIPTOR Sd = NULL, CallerSd = NULL;
    PSID CallerOwner = NULL, CallerGroup = NULL;
    PACL Sacl;
    BOOLEAN Present, Defaulted;

    *NewAttributes = NULL;

    /* An access list of the caller is the whole list */
    _SEH2_TRY
    {
        CallerSd = ObjectAttributes->SecurityDescriptor;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    if (CallerSd)
    {
        Status = SeCaptureSecurityDescriptor(CallerSd, UserMode, PagedPool, TRUE, &CallerSd);
        if (!NT_SUCCESS(Status))
            return Status;
        if (((PISECURITY_DESCRIPTOR)CallerSd)->Control & SE_DACL_PRESENT)
        {
            Status = IntCopyAttributesWithSecurity(ObjectAttributes, CallerSd, NewAttributes);
            SeReleaseSecurityDescriptor(CallerSd, UserMode, TRUE);
            return Status;
        }
    }
    else if (!NoName)
    {
        return STATUS_SUCCESS;
    }

    SeCaptureSubjectContext(&SubjectContext);
    Token = SeQuerySubjectContextToken(&SubjectContext);
    Status = SeQueryAuthenticationIdToken(Token, &TokenLuid);
    if (NT_SUCCESS(Status))
        Status = SeQueryAuthenticationIdToken(SubjectContext.PrimaryToken, &ProcessLuid);
    if (NT_SUCCESS(Status))
        Status = SeQueryInformationToken(Token, TokenUser, (PVOID*)&TokenUserInfo);
    if (NT_SUCCESS(Status))
        Status = SeQueryInformationToken(Token, TokenOwner, (PVOID*)&TokenOwnerInfo);
    if (NT_SUCCESS(Status))
        Status = SeQueryInformationToken(Token, TokenGroups, (PVOID*)&Groups);
    SeReleaseSubjectContext(&SubjectContext);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Sids[User] = TokenUserInfo->User.Sid;
    Sids[Owner] = TokenOwnerInfo->Owner;
    if (CallerSd)
    {
        Status = RtlGetOwnerSecurityDescriptor(CallerSd, &CallerOwner, &Defaulted);
        if (!NT_SUCCESS(Status))
            goto Quit;
        if (CallerOwner)
            Sids[Owner] = CallerOwner;
    }
    Sids[Restricted] = SeExports->SeRestrictedSid;
    Sids[Admins] = SeExports->SeAliasAdminsSid;
    Sids[LocalSystem] = SeExports->SeLocalSystemSid;
    Sids[World] = SeExports->SeWorldSid;
    for (i = 0; i < Groups->GroupCount; i++)
    {
        if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
            Sids[Logon] = Groups->Groups[i].Sid;
        else if (RtlEqualSid(Groups->Groups[i].Sid, &ServiceSid))
            Service = TRUE;
    }

    if (!NoName || !RtlEqualLuid(&TokenLuid, &ProcessLuid))
    {
        Entries = PlainEntries;
        Count = RTL_NUMBER_OF(PlainEntries);
    }
    else if (Service || !Sids[Logon])
    {
        /* The window station of this name is the one the services of the logon use. LocalSystem has no logon group */
        Entries = ServiceEntries;
        Count = RTL_NUMBER_OF(ServiceEntries);
        if (RtlEqualSid(Sids[User], SeExports->SeLocalSystemSid))
            OwnerSid = Sids[User]; /* not the group of administrators, its default owner */
    }
    else
    {
        Entries = LogonEntries;
        Count = RTL_NUMBER_OF(LogonEntries);
    }

    AclLength = sizeof(ACL);
    for (i = 0; i < Count; i++)
        AclLength += FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(Sids[Entries[i].Sid]);
    Dacl = ExAllocatePoolWithTag(PagedPool, AclLength, USERTAG_SECURITY);
    if (!Dacl)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }
    Status = RtlCreateAcl(Dacl, AclLength, ACL_REVISION);
    for (i = 0; NT_SUCCESS(Status) && i < Count; i++)
    {
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, Entries[i].Mask, Sids[Entries[i].Sid]);
        if (NT_SUCCESS(Status))
            Status = RtlGetAce(Dacl, i, (PVOID*)&Ace);
        if (NT_SUCCESS(Status))
            Ace->Header.AceFlags = Entries[i].Flags;
    }

    /* The rest of the descriptor is that of the caller */
    if (NT_SUCCESS(Status))
        Status = RtlCreateSecurityDescriptor(&AbsSd, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status) && CallerSd)
    {
        AbsSd.Control = ((PISECURITY_DESCRIPTOR)CallerSd)->Control & ~SE_SELF_RELATIVE;
        if (CallerOwner)
            OwnerSid = CallerOwner;
        Status = RtlGetGroupSecurityDescriptor(CallerSd, &CallerGroup, &Defaulted);
        if (NT_SUCCESS(Status) && CallerGroup)
            Status = RtlSetGroupSecurityDescriptor(&AbsSd, CallerGroup, Defaulted);
        if (NT_SUCCESS(Status))
            Status = RtlGetSaclSecurityDescriptor(CallerSd, &Present, &Sacl, &Defaulted);
        if (NT_SUCCESS(Status) && Present)
            Status = RtlSetSaclSecurityDescriptor(&AbsSd, TRUE, Sacl, Defaulted);
    }
    if (NT_SUCCESS(Status) && OwnerSid)
        Status = RtlSetOwnerSecurityDescriptor(&AbsSd, OwnerSid, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&AbsSd, TRUE, Dacl, FALSE);
    if (!NT_SUCCESS(Status))
        goto Quit;

    SdLength = 0;
    Status = RtlAbsoluteToSelfRelativeSD(&AbsSd, NULL, &SdLength);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        if (NT_SUCCESS(Status))
            Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }
    Sd = ExAllocatePoolWithTag(PagedPool, SdLength, USERTAG_SECURITY);
    if (!Sd)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }
    Status = RtlAbsoluteToSelfRelativeSD(&AbsSd, Sd, &SdLength);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = IntCopyAttributesWithSecurity(ObjectAttributes, Sd, NewAttributes);

Quit:
    if (!NT_SUCCESS(Status))
        ERR("IntCreateWindowStationSecurity(): Failed to make the descriptor (Status 0x%08lx)\n", Status);
    if (CallerSd)
        SeReleaseSecurityDescriptor(CallerSd, UserMode, TRUE);
    if (Sd)
        ExFreePoolWithTag(Sd, USERTAG_SECURITY);
    if (Dacl)
        ExFreePoolWithTag(Dacl, USERTAG_SECURITY);
    if (Groups)
        ExFreePool(Groups);
    if (TokenOwnerInfo)
        ExFreePool(TokenOwnerInfo);
    if (TokenUserInfo)
        ExFreePool(TokenUserInfo);
    return Status;
}

/**
 * @brief
 * Creates a security descriptor for the service.
 *
 * @param[out] ServiceSd
 * A pointer to a newly allocated and created security
 * descriptor for the service.
 *
 * @return
 * Returns STATUS_SUCCESS if the function has successfully
 * queried created the security descriptor. STATUS_NO_MEMORY
 * is returned if memory allocation for security buffers because
 * of a lack of needed pages to reserve for such allocation. A
 * failure NTSTATUS code is returned otherwise.
 */
NTSTATUS
NTAPI
IntCreateServiceSecurity(
    _Out_ PSECURITY_DESCRIPTOR *ServiceSd)
{
    NTSTATUS Status;
    PACL ServiceDacl;
    ULONG DaclSize;
    ULONG RelSDSize;
    SECURITY_DESCRIPTOR AbsSD;
    PSECURITY_DESCRIPTOR RelSD;
    PTOKEN_USER TokenUser;

    /* Initialize our local variables */
    RelSDSize = 0;
    TokenUser = NULL;
    RelSD = NULL;
    ServiceDacl = NULL;

    /* Query the logged in user of the current security context (aka token) */
    Status = IntQueryUserSecurityIdentification(&TokenUser);
    if (!TokenUser)
    {
        ERR("IntCreateServiceSecurity(): Failed to query the token user (Status 0x%08lx)\n", Status);
        return Status;
    }

    /* Initialize the absolute security descriptor */
    Status = RtlCreateSecurityDescriptor(&AbsSD, SECURITY_DESCRIPTOR_REVISION);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateServiceSecurity(): Failed to initialize absolute SD (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /*
     * Build up the size of access control
     * list (the DACL) necessary to initialize
     * our ACL. The first two entry members
     * of ACL field are the authenticated user
     * that is associated with the security
     * context of the token. Then here come
     * the last two entries which are admins.
     * Why the ACL contains two ACEs of the
     * same SID is because of service access
     * rights and ACE inheritance.
     *
     * A service is composed of a default
     * desktop and window station upon
     * booting the system. On Windows connection
     * to such service is being made if no
     * default window station and desktop handles
     * were created before. The desktop and winsta
     * objects grant access on a separate type basis.
     * The user is granted the rights a service needs on
     * the window station first and then on the desktop.
     * After that admins are granted specific rights
     * separately, just like the user. Ultimately the
     * ACEs that handle desktop rights management are
     * inherited to the default desktop object so
     * that there's no need to have a separate security
     * descriptor for the desktop object alone.
     */
    DaclSize = sizeof(ACL) +
               sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(TokenUser->User.Sid) +
               sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(TokenUser->User.Sid) +
               sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(SeExports->SeAliasAdminsSid) +
               sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(SeExports->SeAliasAdminsSid);

    /* Allocate memory for service DACL */
    ServiceDacl = IntAllocateSecurityBuffer(DaclSize);
    if (!ServiceDacl)
    {
        ERR("IntCreateServiceSecurity(): Failed to allocate memory for service DACL!\n");
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    /* Now create the DACL */
    Status = RtlCreateAcl(ServiceDacl,
                          DaclSize,
                          ACL_REVISION);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateServiceSecurity(): Failed to create service DACL (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /*
     * The authenticated user works with the created (or opened)
     * window station. The list does not grant everything: a service
     * does not get to list the desktops, to change the attributes,
     * to be enumerated or to read the screen.
     */
    Status = RtlAddAccessAllowedAceEx(ServiceDacl,
                                      ACL_REVISION,
                                      0,
                                      SERVICE_WINSTA_USER_ACCESS,
                                      TokenUser->User.Sid);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateServiceSecurity(): Failed to set up window station ACE for authenticated user (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /*
     * The authenticated user works with the desktop object
     * as well, without the journal and the switch rights.
     * This ACE cannot be propagated but inherited. See the
     * comment above regarding ACL size for further explanation.
     */
    Status = RtlAddAccessAllowedAceEx(ServiceDacl,
                                      ACL_REVISION,
                                      INHERIT_ONLY_ACE | NO_PROPAGATE_INHERIT_ACE | OBJECT_INHERIT_ACE,
                                      SERVICE_DESKTOP_USER_ACCESS,
                                      TokenUser->User.Sid);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateServiceSecurity(): Failed to set up desktop ACE for authenticated user (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /*
     * Administrators can only enumerate window
     * stations within a desktop.
     */
    Status = RtlAddAccessAllowedAceEx(ServiceDacl,
                                      ACL_REVISION,
                                      0,
                                      WINSTA_ENUMERATE,
                                      SeExports->SeAliasAdminsSid);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateServiceSecurity(): Failed to set up window station ACE for admins (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /*
     * Administrators have some share of power over
     * the desktop object. They can enumerate desktops,
     * write and read upon the object itself.
     */
    Status = RtlAddAccessAllowedAceEx(ServiceDacl,
                                      ACL_REVISION,
                                      INHERIT_ONLY_ACE | NO_PROPAGATE_INHERIT_ACE | OBJECT_INHERIT_ACE,
                                      DESKTOP_ENUMERATE | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS,
                                      SeExports->SeAliasAdminsSid);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateServiceSecurity(): Failed to set up desktop ACE for admins (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /* Set the DACL to absolute SD */
    Status = RtlSetDaclSecurityDescriptor(&AbsSD,
                                          TRUE,
                                          ServiceDacl,
                                          FALSE);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateServiceSecurity(): Failed to set up service DACL to absolute SD (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /*
     * LocalSystem owns its window station. This is said here because
     * the default owner of its token is the group of administrators.
     * For another user the default owner of the token is taken.
     */
    Status = RtlSetOwnerSecurityDescriptor(&AbsSD,
                                           RtlEqualSid(TokenUser->User.Sid, SeExports->SeLocalSystemSid) ?
                                               TokenUser->User.Sid : NULL,
                                           FALSE);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateServiceSecurity(): Failed to set the owner of the absolute SD (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /* This descriptor has no primary group */
    Status = RtlSetGroupSecurityDescriptor(&AbsSD,
                                           NULL,
                                           FALSE);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateServiceSecurity(): Failed to make the absolute SD as having no primary group (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /*
     * Determine how much size is needed to allocate
     * memory space for our relative security descriptor.
     */
    Status = RtlAbsoluteToSelfRelativeSD(&AbsSD,
                                         NULL,
                                         &RelSDSize);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        ERR("IntCreateServiceSecurity(): Unexpected status code, must be STATUS_BUFFER_TOO_SMALL (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /* Allocate memory for this */
    RelSD = IntAllocateSecurityBuffer(RelSDSize);
    if (!RelSD)
    {
        ERR("IntCreateServiceSecurity(): Failed to allocate memory pool for relative SD!\n");
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    /* Convert the absolute SD into a relative one now */
    Status = RtlAbsoluteToSelfRelativeSD(&AbsSD,
                                         RelSD,
                                         &RelSDSize);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateServiceSecurity(): Failed to convert absolute SD to a relative one (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /* All good, give the SD to the caller */
    *ServiceSd = RelSD;

Quit:
    if (ServiceDacl)
    {
        IntFreeSecurityBuffer(ServiceDacl);
    }

    if (TokenUser)
    {
        IntFreeSecurityBuffer(TokenUser);
    }

    if (!NT_SUCCESS(Status))
    {
        if (RelSD)
        {
            IntFreeSecurityBuffer(RelSD);
        }
    }

    return Status;
}

/**
 * @brief
 * Creates a security descriptor that says who owns a new
 * object, and nothing else: the access list of the object
 * comes from its container, as if it had no descriptor.
 *
 * @param[out] OwnerSd
 * A pointer to a newly allocated and created security
 * descriptor with LocalSystem as the owner, if that is the
 * user of the current token: the default owner of its token
 * is the group of administrators. NULL for another user, for
 * whom the default owner of the token is taken.
 *
 * @return
 * Returns STATUS_SUCCESS if the function has successfully
 * created the security descriptor. STATUS_NO_MEMORY is
 * returned if it could not be allocated. A failure NTSTATUS
 * code is returned otherwise.
 */
NTSTATUS
NTAPI
IntCreateOwnerSecurity(
    _Out_ PSECURITY_DESCRIPTOR *OwnerSd)
{
    NTSTATUS Status;
    ULONG RelSDSize = 0;
    SECURITY_DESCRIPTOR AbsSD;
    PSECURITY_DESCRIPTOR RelSD = NULL;
    PTOKEN_USER TokenUser = NULL;

    *OwnerSd = NULL;

    Status = IntQueryUserSecurityIdentification(&TokenUser);
    if (!TokenUser)
    {
        ERR("IntCreateOwnerSecurity(): Failed to query the token user (Status 0x%08lx)\n", Status);
        return Status;
    }
    if (!RtlEqualSid(TokenUser->User.Sid, SeExports->SeLocalSystemSid))
        goto Quit;

    Status = RtlCreateSecurityDescriptor(&AbsSD, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlSetOwnerSecurityDescriptor(&AbsSD, TokenUser->User.Sid, FALSE);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = RtlAbsoluteToSelfRelativeSD(&AbsSD, NULL, &RelSDSize);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        ERR("IntCreateOwnerSecurity(): Unexpected status code, must be STATUS_BUFFER_TOO_SMALL (Status 0x%08lx)\n", Status);
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    RelSD = IntAllocateSecurityBuffer(RelSDSize);
    if (!RelSD)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    Status = RtlAbsoluteToSelfRelativeSD(&AbsSD, RelSD, &RelSDSize);
    if (!NT_SUCCESS(Status))
    {
        ERR("IntCreateOwnerSecurity(): Failed to convert absolute SD to a relative one (Status 0x%08lx)\n", Status);
        IntFreeSecurityBuffer(RelSD);
        goto Quit;
    }

    *OwnerSd = RelSD;

Quit:
    IntFreeSecurityBuffer(TokenUser);
    return Status;
}

/* EOF */
