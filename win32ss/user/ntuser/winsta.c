/*
 *  COPYRIGHT:        See COPYING in the top level directory
 *  PROJECT:          ReactOS Win32k subsystem
 *  PURPOSE:          Window stations
 *  FILE:             win32ss/user/ntuser/winsta.c
 *  PROGRAMER:        Casper S. Hornstrup (chorns@users.sourceforge.net)
 *  TODO:             The process window station is created on
 *                    the first USER32/GDI32 call not related
 *                    to window station/desktop handling
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserWinsta);

/* GLOBALS *******************************************************************/

/*
 * The currently active window station. This is the
 * only one interactive window station on the system.
 */
PWINSTATION_OBJECT InputWindowStation = NULL;

/* Winlogon SAS window */
HWND hwndSAS = NULL;

/* Full path to WindowStations directory */
UNICODE_STRING gustrWindowStationsDir;
HANDLE ghWinStaDir;

/* INITIALIZATION FUNCTIONS ****************************************************/

CODE_SEG("INIT")
NTSTATUS
NTAPI
InitWindowStationImpl(VOID)
{
    GENERIC_MAPPING IntWindowStationMapping = { WINSTA_READ,
                                                WINSTA_WRITE,
                                                WINSTA_EXECUTE,
                                                WINSTA_ACCESS_ALL};

    /* Set Winsta Object Attributes */
    ExWindowStationObjectType->TypeInfo.DefaultNonPagedPoolCharge = sizeof(WINSTATION_OBJECT);
    ExWindowStationObjectType->TypeInfo.GenericMapping = IntWindowStationMapping;
    ExWindowStationObjectType->TypeInfo.ValidAccessMask = WINSTA_ACCESS_ALL;

    return STATUS_SUCCESS;
}

/*
 * The security of a WindowStations directory (every session's). Measured on Windows Server 2022 (\Windows\WindowStations
 * and \Sessions\1\Windows\WindowStations alike): owner Administrators, group SYSTEM; the world and the restricted
 * code may only traverse it (0x2), Administrators may also query it and create objects in it (0x5), nobody else has
 * a right on it. This list decides who may make a window station with a name (see IntCreateWindowStation). Only the
 * station of a logon, Service-0x<luid>$, which win32k names itself, is put there without asking it.
 *
 * A window station created there without a security descriptor of its own gets full access for the world and the
 * restricted code, and hands the same on to the desktops created on it without one (measured on Windows 10 22H2:
 * D:(A;;0xf037f;;;WD)(A;;0xf037f;;;RC)(A;OIIO;GA;;;WD)(A;OIIO;GA;;;RC) and full access for both on the desktop).
 * It inherits these entries from the directory (see also ObpAssignSecurity). WinSta0 and the window stations of
 * the services are created with descriptors of their own. For one created without a name, and for a descriptor
 * without a DACL, see IntCreateWindowStationSecurity.
 *
 * Returns an absolute descriptor in one pool block (USERTAG_SECURITY), or NULL.
 */
static
PSECURITY_DESCRIPTOR
IntBuildWinStaDirSecurity(VOID)
{
    static const struct
    {
        UCHAR Flags;
        ACCESS_MASK Mask;
        ULONG Sid; /* 0 world, 1 restricted, 2 Administrators */
    } Entries[] =
    {
        { 0, DIRECTORY_TRAVERSE, 0 },
        { 0, DIRECTORY_TRAVERSE, 1 },
        { 0, DIRECTORY_QUERY | DIRECTORY_CREATE_OBJECT, 2 },
        /* for the window station itself */
        { CONTAINER_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE | INHERIT_ONLY_ACE, GENERIC_ALL, 0 },
        { CONTAINER_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE | INHERIT_ONLY_ACE, GENERIC_ALL, 1 },
        /* for its desktops */
        { OBJECT_INHERIT_ACE | INHERIT_ONLY_ACE, GENERIC_ALL, 0 },
        { OBJECT_INHERIT_ACE | INHERIT_ONLY_ACE, GENERIC_ALL, 1 },
    };
    PSID Sids[3];
    PSECURITY_DESCRIPTOR Sd;
    PACL Dacl;
    ULONG AclLength = sizeof(ACL), i;
    PACCESS_ALLOWED_ACE Ace;
    NTSTATUS Status;

    Sids[0] = SeExports->SeWorldSid;
    Sids[1] = SeExports->SeRestrictedSid;
    Sids[2] = SeExports->SeAliasAdminsSid;
    for (i = 0; i < RTL_NUMBER_OF(Entries); i++)
        AclLength += FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(Sids[Entries[i].Sid]);

    Sd = ExAllocatePoolWithTag(PagedPool, sizeof(SECURITY_DESCRIPTOR) + AclLength, USERTAG_SECURITY);
    if (!Sd)
        return NULL;
    Dacl = (PACL)((PUCHAR)Sd + sizeof(SECURITY_DESCRIPTOR));
    Status = RtlCreateSecurityDescriptor(Sd, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlCreateAcl(Dacl, AclLength, ACL_REVISION);
    for (i = 0; NT_SUCCESS(Status) && i < RTL_NUMBER_OF(Entries); i++)
    {
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, Entries[i].Mask, Sids[Entries[i].Sid]);
        if (NT_SUCCESS(Status) && NT_SUCCESS(RtlGetAce(Dacl, i, (PVOID*)&Ace)))
            Ace->Header.AceFlags = Entries[i].Flags;
    }
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(Sd, TRUE, Dacl, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetOwnerSecurityDescriptor(Sd, SeExports->SeAliasAdminsSid, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetGroupSecurityDescriptor(Sd, SeExports->SeLocalSystemSid, FALSE);
    if (!NT_SUCCESS(Status))
    {
        ERR("Cannot build the security of the WindowStations directory, Status 0x%08lx\n", Status);
        ExFreePoolWithTag(Sd, USERTAG_SECURITY);
        return NULL;
    }
    return Sd;
}

NTSTATUS
NTAPI
UserCreateWinstaDirectory(VOID)
{
    NTSTATUS Status;
    ULONG SessionId;
    OBJECT_ATTRIBUTES ObjectAttributes;
    WCHAR wstrWindowStationsDir[MAX_PATH];
    PSECURITY_DESCRIPTOR SessionSd;

    /* Create the WindowStations directory and cache its path for later use */
    SessionId = PsGetCurrentProcessSessionId(); // gSessionId
    if (SessionId == 0)
    {
        if (!RtlCreateUnicodeString(&gustrWindowStationsDir, WINSTA_OBJ_DIR))
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    else
    {
        Status = RtlStringCbPrintfW(wstrWindowStationsDir,
                                    sizeof(wstrWindowStationsDir),
                                    L"%ws\\%lu%ws",
                                    SESSION_DIR,
                                    SessionId,
                                    WINSTA_OBJ_DIR);
        if (!NT_SUCCESS(Status))
            return Status;

        if (!RtlCreateUnicodeString(&gustrWindowStationsDir, wstrWindowStationsDir))
            return STATUS_INSUFFICIENT_RESOURCES;
    }

    /*
     * Every session's directory gets the security measured on Windows (see IntBuildWinStaDirSecurity). Before,
     * session 0's inherited it from \Windows and another session's was a copy of that: the world could create
     * any object in it.
     */
    SessionSd = IntBuildWinStaDirSecurity();
    if (!SessionSd)
        return STATUS_INSUFFICIENT_RESOURCES;

    InitializeObjectAttributes(&ObjectAttributes,
                               &gustrWindowStationsDir,
                               OBJ_KERNEL_HANDLE,
                               NULL,
                               SessionSd);
    Status = ZwCreateDirectoryObject(&ghWinStaDir, DIRECTORY_CREATE_OBJECT, &ObjectAttributes);
    ExFreePoolWithTag(SessionSd, USERTAG_SECURITY);
    if (!NT_SUCCESS(Status))
        ERR("Could not create %wZ directory (Status 0x%X)\n", &gustrWindowStationsDir, Status);
    else
        TRACE("Created directory %wZ for session %lu\n", &gustrWindowStationsDir, SessionId);

    return Status;
}

/* OBJECT CALLBACKS ***********************************************************/

NTSTATUS
NTAPI
IntWinStaObjectDelete(
    _In_ PVOID Parameters)
{
    PWIN32_DELETEMETHOD_PARAMETERS DeleteParameters = Parameters;
    PWINSTATION_OBJECT WinSta = (PWINSTATION_OBJECT)DeleteParameters->Object;

    TRACE("Deleting window station 0x%p\n", WinSta);

    WinSta->Flags |= WSS_DYING;

    /* Under the USER lock from here: the test for CSRSS exiting and the handle close
       it guards must not interleave with CSRSS's own exit, whose process callout takes
       the lock before its handle table goes */
    UserEnterExclusive();

    if (WinSta == InputWindowStation)
    {
        ERR("WARNING: Deleting the interactive window station '%wZ'!\n",
            &(OBJECT_HEADER_TO_NAME_INFO(OBJECT_TO_OBJECT_HEADER(InputWindowStation))->Name));

        /* The window station must NOT be tagged as non-interactive */
        ASSERT(!(WinSta->Flags & WSS_NOIO));

        /*
         * Only Winlogon can close and delete the interactive window station. A session without the
         * console has no Winlogon: its csrss or TCB creator made the station (see IntCreateWindowStation),
         * and whoever holds the last handle may close it.
         */
        ASSERT(gbHeadlessSession || (gpidLogon == PsGetCurrentProcessId()));

        InputWindowStation = NULL;

        /* Signal and cleanup the global desktop-switch event */
        if (gpDesktopSwitchEvent)
        {
            KAPC_STATE ApcState;

            KeSetEvent(gpDesktopSwitchEvent, EVENT_INCREMENT, FALSE);
            ObDereferenceObject(gpDesktopSwitchEvent);
            gpDesktopSwitchEvent = NULL;

            /* Close the handle in the CSRSS process. Once CSRSS exits (the CSRSS of a
               session other than 0 does when the session ends) its handle table closes
               the handle, or already did and is gone */
            ASSERT(gpepCSRSS);
            if (!PsGetProcessExitProcessCalled(gpepCSRSS))
            {
                KeStackAttachProcess(&gpepCSRSS->Pcb, &ApcState);
                ObCloseHandle(ghDesktopSwitchEvent, UserMode);
                KeUnstackDetachProcess(&ApcState);
            }
            ghDesktopSwitchEvent = NULL;
        }
    }

    /* The desktops of the window station reference it, so none is the input desktop
       any more; make sure nothing keeps a pointer */
    WinSta->ActiveDesktop = NULL;

    /* This runs when the last reference goes, from ObKillProcess for one: the
       clipboard and the assignment locks need the USER lock */
    if (gpdeskInputDesktop && gpdeskInputDesktop->rpwinstaParent == WinSta)
        gpdeskInputDesktop = NULL;
    UserEmptyClipboardData(WinSta);
    UserClipboardFreeListeners(WinSta);
    UserAssignmentUnlock((PVOID*)&WinSta->spklList);
    UserLeave();

    /* A window station whose creation failed before its atom table was made has none */
    if (WinSta->AtomTable)
        RtlDestroyAtomTable(WinSta->AtomTable);

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IntWinStaObjectParse(
    _In_ PVOID Parameters)
{
    PWIN32_PARSEMETHOD_PARAMETERS ParseParameters = Parameters;
    PUNICODE_STRING RemainingName = ParseParameters->RemainingName;

    /* Assume we don't find anything */
    *ParseParameters->Object = NULL;

    /* Check for an empty name */
    if (!RemainingName->Length)
    {
        /* Make sure this is a window station, can't parse a desktop now */
        if (ParseParameters->ObjectType != ExWindowStationObjectType)
        {
            /* Fail */
            return STATUS_OBJECT_TYPE_MISMATCH;
        }

        /* Reference the window station and return */
        ObReferenceObject(ParseParameters->ParseObject);
        *ParseParameters->Object = ParseParameters->ParseObject;
        return STATUS_SUCCESS;
    }

    /* Check for leading slash */
    if (RemainingName->Buffer[0] == OBJ_NAME_PATH_SEPARATOR)
    {
        /* Skip it */
        RemainingName->Buffer++;
        RemainingName->Length -= sizeof(WCHAR);
        RemainingName->MaximumLength -= sizeof(WCHAR);
    }

    /* Check if there is still a slash */
    if (wcschr(RemainingName->Buffer, OBJ_NAME_PATH_SEPARATOR))
    {
        /* In this case, fail */
        return STATUS_OBJECT_PATH_INVALID;
    }

    /*
     * Check if we are parsing a desktop.
     */
    if (ParseParameters->ObjectType == ExDesktopObjectType)
    {
        /* Then call the desktop parse routine */
        return IntDesktopObjectParse(ParseParameters->ParseObject,
                                     ParseParameters->ObjectType,
                                     ParseParameters->AccessState,
                                     ParseParameters->AccessMode,
                                     ParseParameters->Attributes,
                                     ParseParameters->CompleteName,
                                     RemainingName,
                                     ParseParameters->Context,
                                     ParseParameters->SecurityQos,
                                     ParseParameters->Object);
    }

    /* Should hopefully never get here */
    return STATUS_OBJECT_TYPE_MISMATCH;
}

NTSTATUS
NTAPI
IntWinStaOkToClose(
    _In_ PVOID Parameters)
{
    PWIN32_OKAYTOCLOSEMETHOD_PARAMETERS OkToCloseParameters = Parameters;
    PPROCESSINFO ppi;

    /* The process whose handle it is, not the one the callout runs in (it can be attached to another) */
    if (OkToCloseParameters->Process)
        ppi = PsGetProcessWin32Process(OkToCloseParameters->Process);
    else
        ppi = PsGetCurrentProcessWin32Process();

    if (ppi && (OkToCloseParameters->Handle == ppi->hwinsta))
    {
        return STATUS_ACCESS_DENIED;
    }

    return STATUS_SUCCESS;
}

/* PRIVATE FUNCTIONS **********************************************************/

/*
 * IntValidateWindowStationHandle
 *
 * Validates the window station handle.
 *
 * Remarks
 *    If the function succeeds, the handle remains referenced.
 *    If the function fails, last error is set.
 */
NTSTATUS FASTCALL
IntValidateWindowStationHandle(
    HWINSTA WindowStation,
    KPROCESSOR_MODE AccessMode,
    ACCESS_MASK DesiredAccess,
    PWINSTATION_OBJECT *Object,
    POBJECT_HANDLE_INFORMATION pObjectHandleInfo)
{
    NTSTATUS Status;

    if (WindowStation == NULL)
    {
        ERR("Invalid window station handle\n");
        SetLastNtError(STATUS_INVALID_HANDLE);
        return STATUS_INVALID_HANDLE;
    }

    Status = ObReferenceObjectByHandle(WindowStation,
                                       DesiredAccess,
                                       ExWindowStationObjectType,
                                       AccessMode,
                                       (PVOID*)Object,
                                       pObjectHandleInfo);

    /* Only a window station of the caller's session (its data is that session's) */
    if (NT_SUCCESS(Status) && ((*Object)->dwSessionId != PsGetCurrentProcessSessionId()))
    {
        ERR("Window station of session %lu used from session %lu\n",
            (*Object)->dwSessionId, PsGetCurrentProcessSessionId());
        ObDereferenceObject(*Object);
        *Object = NULL;
        Status = STATUS_ACCESS_DENIED;
    }

    if (!NT_SUCCESS(Status))
        SetLastNtError(Status);

    return Status;
}

BOOL FASTCALL
co_IntInitializeDesktopGraphics(VOID)
{
    TEXTMETRICW tmw;
    UNICODE_STRING DriverName = RTL_CONSTANT_STRING(L"DISPLAY");
    PDESKTOP pdesk;
    LONG lRet;

    lRet = PDEVOBJ_lChangeDisplaySettings(NULL, NULL, NULL, &gpmdev, TRUE);
    if (lRet != DISP_CHANGE_SUCCESSFUL && !gbBaseVideo)
    {
        ERR("Failed to initialize graphics, switching to base video\n");
        gbBaseVideo = TRUE;
        EngpUpdateGraphicsDeviceList();
        lRet = PDEVOBJ_lChangeDisplaySettings(NULL, NULL, NULL, &gpmdev, TRUE);
        gbBaseVideo = FALSE;
        EngpUpdateGraphicsDeviceList();
    }
    if (lRet != DISP_CHANGE_SUCCESSFUL)
    {
        ERR("PDEVOBJ_lChangeDisplaySettings() failed.\n");
        return FALSE;
    }

    ScreenDeviceContext = IntGdiCreateDC(&DriverName, NULL, NULL, NULL, FALSE);
    if (NULL == ScreenDeviceContext)
    {
        IntDestroyPrimarySurface();
        return FALSE;
    }
    GreSetDCOwner(ScreenDeviceContext, GDI_OBJ_HMGR_PUBLIC);

    if (!IntCreatePrimarySurface())
    {
        return FALSE;
    }

    hSystemBM = NtGdiCreateCompatibleDC(ScreenDeviceContext);

    NtGdiSelectFont(hSystemBM, NtGdiGetStockObject(SYSTEM_FONT));
    GreSetDCOwner(hSystemBM, GDI_OBJ_HMGR_PUBLIC);

    /* Update the system metrics */
    InitMetrics();

    /* Set new size of the monitor */
    UserUpdateMonitorSize((HDEV)gpmdev->ppdevGlobal);

    /* Update the SERVERINFO */
    gpsi->aiSysMet[SM_CXSCREEN] = gpmdev->ppdevGlobal->gdiinfo.ulHorzRes;
    gpsi->aiSysMet[SM_CYSCREEN] = gpmdev->ppdevGlobal->gdiinfo.ulVertRes;
    gpsi->Planes        = NtGdiGetDeviceCaps(ScreenDeviceContext, PLANES);
    gpsi->BitsPixel     = NtGdiGetDeviceCaps(ScreenDeviceContext, BITSPIXEL);
    gpsi->BitCount      = gpsi->Planes * gpsi->BitsPixel;
    gpsi->dmLogPixels   = NtGdiGetDeviceCaps(ScreenDeviceContext, LOGPIXELSY);
    if (NtGdiGetDeviceCaps(ScreenDeviceContext, RASTERCAPS) & RC_PALETTE)
    {
        gpsi->PUSIFlags |= PUSIF_PALETTEDISPLAY;
    }
    else
    {
        gpsi->PUSIFlags &= ~PUSIF_PALETTEDISPLAY;
    }
    // Font is realized and this dc was previously set to internal DC_ATTR.
    RtlZeroMemory(&tmw, sizeof(tmw));
    gpsi->cxSysFontChar = IntGetCharDimensions(hSystemBM, &tmw, (DWORD*)&gpsi->cySysFontChar);
    gpsi->tmSysFont     = tmw;

    /* Put the pointer in the center of the screen */
    gpsi->ptCursor.x = gpsi->aiSysMet[SM_CXSCREEN] / 2;
    gpsi->ptCursor.y = gpsi->aiSysMet[SM_CYSCREEN] / 2;

    /* Attach monitor */
    UserAttachMonitor((HDEV)gpmdev->ppdevGlobal);

    /* Setup the cursor */
    co_IntLoadDefaultCursors();

    /* Setup the icons */
    co_IntSetWndIcons();

    /* Setup Menu */
    MenuInit();

    /*
     * Show the desktop. The first program to need a display can come before Winlogon has switched to its
     * first desktop (the surface does not depend on one): then no desktop has the input yet, there is
     * nothing to show, and NtUserSwitchDesktop shows the desktop it switches to once the surface exists.
     */
    pdesk = IntGetActiveDesktop();
    if (pdesk)
    {
        co_IntShowDesktop(pdesk, gpsi->aiSysMet[SM_CXSCREEN], gpsi->aiSysMet[SM_CYSCREEN], TRUE);
        IntPaintSecondaryDisplays();
    }

    return TRUE;
}

/* HACK: display wallpaper on all secondary displays */
VOID FASTCALL
IntPaintSecondaryDisplays(VOID)
{
    PGRAPHICS_DEVICE pGraphicsDevice;
    UNICODE_STRING DriverName = RTL_CONSTANT_STRING(L"DISPLAY");
    UNICODE_STRING DisplayName;
    HDC hdc;
    ULONG iDevNum;

    for (iDevNum = 1; (pGraphicsDevice = EngpFindGraphicsDevice(NULL, iDevNum)) != NULL; iDevNum++)
    {
        RtlInitUnicodeString(&DisplayName, pGraphicsDevice->szWinDeviceName);
        hdc = IntGdiCreateDC(&DriverName, &DisplayName, NULL, NULL, FALSE);
        IntPaintDesktop(hdc);
    }
}

VOID FASTCALL
IntEndDesktopGraphics(VOID)
{
    PDESKTOP pdesk;

    if (NULL != ScreenDeviceContext)
    {  // No need to allocate a new dcattr.
        GreSetDCOwner(ScreenDeviceContext, GDI_OBJ_HMGR_POWNED);
        GreDeleteObject(ScreenDeviceContext);
        ScreenDeviceContext = NULL;
    }

    /* The last program with a display can end after the input desktop is gone (it was deleted and the
       window station has no "Default" to give the input back to, or the window station is going away) */
    pdesk = IntGetActiveDesktop();
    if (pdesk)
        IntHideDesktop(pdesk);
    IntDestroyPrimarySurface();
}

HDC FASTCALL
IntGetScreenDC(VOID)
{
    return ScreenDeviceContext;
}

BOOL FASTCALL
CheckWinstaAttributeAccess(ACCESS_MASK DesiredAccess)
{
    PPROCESSINFO ppi = PsGetCurrentProcessWin32Process();
    if ( gpidLogon != PsGetCurrentProcessId() )
    {
        if (!(ppi->W32PF_flags & W32PF_IOWINSTA))
        {
            ERR("Requires Interactive Window Station\n");
            EngSetLastError(ERROR_REQUIRES_INTERACTIVE_WINDOWSTATION);
            return FALSE;
        }
        if (!RtlAreAllAccessesGranted(ppi->amwinsta, DesiredAccess))
        {
            ERR("Access Denied\n");
            EngSetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }
    }
    return TRUE;
}

/*
 * Returns the window station of the current process, referenced (the caller
 * dereferences it), or NULL.
 */
PWINSTATION_OBJECT FASTCALL
IntGetProcessWindowStation(HWINSTA *phWinSta OPTIONAL)
{
    PWINSTATION_OBJECT pWinSta = NULL;
    PPROCESSINFO ppi = GetW32ProcessInfo();
    HWINSTA hWinSta = ppi->hwinsta;
    if (phWinSta)
        *phWinSta = hWinSta;
    if (!NT_SUCCESS(IntValidateWindowStationHandle(hWinSta, UserMode, 0, &pWinSta, 0)))
        pWinSta = NULL;
    return pWinSta;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief
 * Creates the global per-session `\BaseNamedObjects\WinSta0_DesktopSwitch` event.
 **/
static NTSTATUS
IntCreateDesktopSwitchEvent(VOID)
{
    NTSTATUS Status;
    ULONG SessionId;
    HANDLE BnoHandle, EventHandle;
    OBJECT_ATTRIBUTES ObjectAttributes;
    SECURITY_DESCRIPTOR EventSd;
    UNICODE_STRING Name;
    WCHAR BnoBuffer[50];

    /* We must not be called more than once */
    NT_VERIFY(!gpDesktopSwitchEvent);
    if (gpDesktopSwitchEvent)
        return STATUS_OBJECT_NAME_COLLISION;

    /* Open the per-session BaseNamedObjects directory */
    SessionId = PsGetCurrentProcessSessionId(); // gSessionId
    if (SessionId)
    {
        RtlStringCbPrintfW(BnoBuffer, sizeof(BnoBuffer),
                           L"\\Sessions\\%lu\\BaseNamedObjects",
                           /*SESSION_DIR,*/ SessionId);
        RtlInitUnicodeString(&Name, BnoBuffer);
    }
    else
    {
        RtlInitUnicodeString(&Name, L"\\BaseNamedObjects");
    }
    InitializeObjectAttributes(&ObjectAttributes,
                               &Name,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);
    Status = ZwOpenDirectoryObject(&BnoHandle,
                                   DIRECTORY_CREATE_OBJECT,
                                   &ObjectAttributes);
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to open '%wZ', Status 0x%08lx\n", &Name, Status);
        return Status;
    }

    /* Build a security descriptor for SYNCHRONIZE world-access for the event */
    // TODO: Modularize together with some functions in security.c
    {
    PACL Dacl;
    ULONG DaclSize;

    /* Initialize the absolute security descriptor */
    Status = RtlCreateSecurityDescriptor(&EventSd, SECURITY_DESCRIPTOR_REVISION);
    if (!NT_VERIFY(NT_SUCCESS(Status)))
    {
        ERR("Failed to initialize absolute SD, Status 0x%08lx\n", Status);
        goto Quit;
    }

    DaclSize = sizeof(ACL) +
               FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(SeExports->SeWorldSid);

    /* Allocate memory for the DACL */
    Dacl = ExAllocatePoolWithTag(/*PagedPoolSession*/ PagedPool, DaclSize, USERTAG_SECURITY);
    if (!Dacl)
    {
        ERR("Failed to allocate memory for service DACL!\n");
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    /* Now create the DACL */
    Status = RtlCreateAcl(Dacl, DaclSize, ACL_REVISION);
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to create service DACL, Status 0x%08lx\n", Status);
        ExFreePoolWithTag(Dacl, USERTAG_SECURITY);
        goto Quit;
    }

    /* Everyone has the right to synchronize with the desktop switch event */
    Status = RtlAddAccessAllowedAceEx(Dacl, ACL_REVISION, 0,
                                      SYNCHRONIZE, SeExports->SeWorldSid);
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to set up window station ACE for authenticated user, Status 0x%08lx\n", Status);
        ExFreePoolWithTag(Dacl, USERTAG_SECURITY);
        goto Quit;
    }

    /* Set the DACL for the absolute SD */
    Status = RtlSetDaclSecurityDescriptor(&EventSd, TRUE, Dacl, FALSE);
    if (!NT_VERIFY(NT_SUCCESS(Status)))
    {
        ERR("Failed to set up DACL for absolute SD, Status 0x%08lx\n", Status);
        ExFreePoolWithTag(Dacl, USERTAG_SECURITY);
        goto Quit;
    }

    /* No need for a SACL */
    Status = RtlSetSaclSecurityDescriptor(&EventSd, FALSE, NULL, FALSE);
    NT_VERIFY(NT_SUCCESS(Status));

    /* This descriptor is ownerless */
    Status = RtlSetOwnerSecurityDescriptor(&EventSd, NULL, FALSE);
    NT_VERIFY(NT_SUCCESS(Status));

    /* This descriptor has no primary group */
    Status = RtlSetGroupSecurityDescriptor(&EventSd, NULL, FALSE);
    NT_VERIFY(NT_SUCCESS(Status));
    }

    /* Create or open the named event in the BNO directory */
    RtlInitUnicodeString(&Name, L"WinSta0_DesktopSwitch");

    /*
     * Create and obtain a user-mode handle to the switch event in the CSRSS
     * process, so as to make it its owner and ensure the event name persists.
     * Then, retrieve a pointer to the underlying event object.
     *
     * (*ALTERNATIVELY*, we could instead:
     * create and obtain a kernel-mode handle to the event, and retrieve a
     * pointer to the underlying event object. Only then, duplicate the handle
     * into the CSRSS process to ensure the event name persists.)
     */
    {
    KAPC_STATE ApcState;

    ASSERT(gpepCSRSS);
    KeStackAttachProcess(&gpepCSRSS->Pcb, &ApcState);
    InitializeObjectAttributes(&ObjectAttributes,
                               &Name,
                               /* No OBJ_KERNEL_HANDLE: directly create a user-mode handle */
                               OBJ_OPENIF,
                               BnoHandle,
                               &EventSd);
    Status = ZwCreateEvent(&EventHandle,
                           EVENT_ALL_ACCESS,
                           &ObjectAttributes,
                           NotificationEvent,
                           FALSE);
    if (!NT_SUCCESS(Status))
    {
        ERR("Event '%wZ' creation failed, Status 0x%08lx\n", &Name, Status);
    }
    else
    {
        /* Reference the object and keep it global */
        Status = ObReferenceObjectByHandle(EventHandle,
                                           EVENT_ALL_ACCESS,
                                           *ExEventObjectType,
                                           UserMode, // We use a user-mode handle
                                           (PVOID*)&gpDesktopSwitchEvent,
                                           NULL);
        if (NT_SUCCESS(Status))
        {
            /* We succeeded, keep the handle around to ensure the object name persists */
            ghDesktopSwitchEvent = EventHandle;
            /*
             * *ALTERNATIVELY*, we would duplicate the handle in the CSRSS process:
             *
             * KAPC_STATE ApcState;
             * KeStackAttachProcess(&gpepCSRSS->Pcb, &ApcState);
             * Status = ObOpenObjectByPointer(gpDesktopSwitchEvent,
             *                                0,
             *                                NULL,
             *                                EVENT_ALL_ACCESS,
             *                                NULL,
             *                                KernelMode,
             *                                &ghDesktopSwitchEvent);
             * KeUnstackDetachProcess(&ApcState);
             *
             * then close the original kernel handle:
             * ObCloseHandle(EventHandle, KernelMode);
             */
        }
        else
        {
            /* We failed, close the handle */
            ERR("Failed to reference the event object, Status 0x%08lx\n", Status);
            ObCloseHandle(EventHandle, UserMode);
        }
    }
    KeUnstackDetachProcess(&ApcState);
    }

    /* We are done with the SD DACL */
    ExFreePoolWithTag(EventSd.Dacl, USERTAG_SECURITY);
Quit:
    /* We don't need the BNO handle anymore */
    ObCloseHandle(BnoHandle, KernelMode);

    return Status;
}

/*
 * NtUserCreateWindowStation
 *
 * Creates a new window station.
 *
 * Parameters
 *    lpszWindowStationName
 *       Pointer to a null-terminated string specifying the name of the
 *       window station to be created. Window station names are
 *       case-insensitive and cannot contain backslash characters (\).
 *       Only members of the Administrators group are allowed to specify a
 *       name.
 *
 *    dwDesiredAccess
 *       Requested type of access
 *
 *    lpSecurity
 *       Security descriptor
 *
 *    Unknown3, Unknown4, Unknown5, Unknown6
 *       Unused
 *
 * Return Value
 *    If the function succeeds, the return value is a handle to the newly
 *    created window station. If the specified window station already
 *    exists, the function succeeds and returns a handle to the existing
 *    window station. If the function fails, the return value is NULL.
 *
 * Status
 *    @implemented
 */
/*
 * A new window station goes only into this session's WindowStations directory. An explicit path (or a
 * directory handle) could name another session's directory, whose objects this session's win32k would never
 * be allowed to use (and whose names it must not squat). Checked on the name and root directory the object
 * manager captured, before the object is inserted.
 */
static
NTSTATUS
IntCheckWindowStationDirectory(
    _In_ PWINSTATION_OBJECT WindowStation,
    _In_ KPROCESSOR_MODE AccessMode)
{
    POBJECT_HEADER Header = OBJECT_TO_OBJECT_HEADER(WindowStation);
    POBJECT_HEADER_NAME_INFO NameInfo = OBJECT_HEADER_TO_NAME_INFO(Header);
    HANDLE Root = Header->ObjectCreateInfo ? Header->ObjectCreateInfo->RootDirectory : NULL;
    UNICODE_STRING Name, Dir;
    PVOID RootObject, OwnDirectory;
    NTSTATUS Status;

    /* Unnamed: not inserted in any directory */
    if (!NameInfo || !NameInfo->Name.Length) return STATUS_SUCCESS;
    Name = NameInfo->Name;

    if (Root)
    {
        /* The root is our directory (a deeper name fails in the object manager, as before) */
        if (!ghWinStaDir) return STATUS_ACCESS_DENIED;
        Status = ObReferenceObjectByHandle(Root, 0, NULL, AccessMode, &RootObject, NULL);
        if (!NT_SUCCESS(Status)) return Status;
        Status = ObReferenceObjectByHandle(ghWinStaDir, 0, NULL, KernelMode, &OwnDirectory, NULL);
        if (NT_SUCCESS(Status))
        {
            if (RootObject != OwnDirectory) Status = STATUS_ACCESS_DENIED;
            ObDereferenceObject(OwnDirectory);
        }
        ObDereferenceObject(RootObject);
        return Status;
    }

    /* A full path: our directory, a separator and a leaf name */
    Dir = gustrWindowStationsDir;
    if ((Name.Length <= Dir.Length + sizeof(WCHAR)) ||
        (Name.Buffer[Dir.Length / sizeof(WCHAR)] != OBJ_NAME_PATH_SEPARATOR))
    {
        return STATUS_ACCESS_DENIED;
    }
    Name.Length = Dir.Length;
    if (!RtlEqualUnicodeString(&Name, &Dir, TRUE)) return STATUS_ACCESS_DENIED;
    return STATUS_SUCCESS;
}

/*
 * The early check above looks at the request. A symbolic link in this session's directory that points into
 * another session's, or a root directory handle that is replaced between the check and the insert, still gets the
 * object into the wrong directory. So once the object is inserted, look at where it really is: the directory the
 * object manager recorded for its name must be this session's WindowStations directory.
 */
static
NTSTATUS
IntCheckWindowStationLanded(
    _In_ HWINSTA hWinSta)
{
    PVOID Object, OwnDirectory;
    POBJECT_HEADER_NAME_INFO NameInfo;
    NTSTATUS Status;

    Status = ObReferenceObjectByHandle(hWinSta, 0, ExWindowStationObjectType, KernelMode, &Object, NULL);
    if (!NT_SUCCESS(Status)) return Status;

    /* Unnamed: not in any directory */
    NameInfo = OBJECT_HEADER_TO_NAME_INFO(OBJECT_TO_OBJECT_HEADER(Object));
    if (!NameInfo || !NameInfo->Name.Length)
    {
        ObDereferenceObject(Object);
        return STATUS_SUCCESS;
    }

    if (!ghWinStaDir) Status = STATUS_ACCESS_DENIED;
    else Status = ObReferenceObjectByHandle(ghWinStaDir, 0, NULL, KernelMode, &OwnDirectory, NULL);
    if (NT_SUCCESS(Status))
    {
        if (NameInfo->Directory != OwnDirectory) Status = STATUS_ACCESS_DENIED;
        ObDereferenceObject(OwnDirectory);
    }
    ObDereferenceObject(Object);
    return Status;
}

#if DBG
/* Debug builds only, for the tests (user32_apitest WindowStationAtomFailure): a new window station whose name ends in
   WinStaDbgFailAtoms gets no atom table, as when the pool is short */
static
BOOLEAN
IntDbgFailWinStaAtoms(
    _In_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_ KPROCESSOR_MODE AccessMode)
{
    static const WCHAR Suffix[] = L"WinStaDbgFailAtoms";
    const USHORT SuffixLength = sizeof(Suffix) - sizeof(WCHAR);
    UNICODE_STRING Name;
    PUNICODE_STRING pName;
    BOOLEAN Fail = FALSE;

    _SEH2_TRY
    {
        if (AccessMode != KernelMode)
            ProbeForRead(ObjectAttributes, sizeof(OBJECT_ATTRIBUTES), sizeof(ULONG));
        pName = ObjectAttributes->ObjectName;
        if (pName)
        {
            if (AccessMode != KernelMode)
                ProbeForRead(pName, sizeof(UNICODE_STRING), sizeof(ULONG));
            Name = *pName;
            if (Name.Buffer && Name.Length >= SuffixLength)
            {
                PWCH Tail = (PWCH)((PUCHAR)Name.Buffer + Name.Length - SuffixLength);
                if (AccessMode != KernelMode)
                    ProbeForRead(Tail, SuffixLength, sizeof(WCHAR));
                Fail = (_wcsnicmp(Tail, Suffix, SuffixLength / sizeof(WCHAR)) == 0);
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Fail = FALSE;
    }
    _SEH2_END;

    if (Fail)
        ERR("Injected window station atom table failure\n");
    return Fail;
}
#endif

/*
 * Tells whether a new window station, not inserted yet, has the name of the station of this logon. The name tested is
 * the object manager's own copy, the one the station is inserted with: the attributes the name was read from can be
 * in memory of the process, which can change them at any time.
 */
static BOOLEAN
IntIsServiceWindowStationName(
    _In_ PWINSTATION_OBJECT WindowStation,
    _In_ PLUID ServiceLuid)
{
    POBJECT_HEADER_NAME_INFO NameInfo = OBJECT_HEADER_TO_NAME_INFO(OBJECT_TO_OBJECT_HEADER(WindowStation));
    WCHAR Leaf[sizeof("\\Service-0x00000000-00000000$")];
    UNICODE_STRING Name, LeafName;

    if (!NameInfo || !NT_SUCCESS(RtlStringCbPrintfW(Leaf, sizeof(Leaf), L"\\Service-0x%x-%x$",
                                                    ServiceLuid->HighPart, ServiceLuid->LowPart)))
    {
        return FALSE;
    }
    RtlInitUnicodeString(&LeafName, Leaf);

    /* The directory of this session, then the leaf */
    Name = NameInfo->Name;
    if (Name.Length != gustrWindowStationsDir.Length + LeafName.Length)
        return FALSE;
    Name.Length = gustrWindowStationsDir.Length;
    if (!RtlEqualUnicodeString(&Name, &gustrWindowStationsDir, TRUE))
        return FALSE;
    Name.Buffer += gustrWindowStationsDir.Length / sizeof(WCHAR);
    Name.Length = Name.MaximumLength = LeafName.Length;
    return RtlEqualUnicodeString(&Name, &LeafName, TRUE);
}

/*
 * Tells whether the caller (its thread's token, if it has one) has the right to create objects in this session's
 * WindowStations directory, by the directory's own security.
 */
static NTSTATUS
IntCheckWindowStationCreateRight(VOID)
{
    static const GENERIC_MAPPING DirectoryMapping =
    {
        STANDARD_RIGHTS_READ | DIRECTORY_QUERY | DIRECTORY_TRAVERSE,
        STANDARD_RIGHTS_WRITE | DIRECTORY_CREATE_OBJECT | DIRECTORY_CREATE_SUBDIRECTORY,
        STANDARD_RIGHTS_EXECUTE | DIRECTORY_QUERY | DIRECTORY_TRAVERSE,
        DIRECTORY_ALL_ACCESS
    };
    SECURITY_SUBJECT_CONTEXT SubjectContext;
    PSECURITY_DESCRIPTOR Sd = NULL;
    PPRIVILEGE_SET Privileges = NULL;
    ACCESS_MASK GrantedAccess = 0;
    BOOLEAN SdAllocated = FALSE;
    PVOID Directory;
    NTSTATUS Status, AccessStatus = STATUS_ACCESS_DENIED;

    if (!ghWinStaDir)
        return STATUS_ACCESS_DENIED;
    Status = ObReferenceObjectByHandle(ghWinStaDir, 0, NULL, KernelMode, &Directory, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ObGetObjectSecurity(Directory, &Sd, &SdAllocated);
    if (NT_SUCCESS(Status) && !Sd)
        Status = STATUS_ACCESS_DENIED; /* It is always made with one */
    if (NT_SUCCESS(Status))
    {
        SeCaptureSubjectContext(&SubjectContext);
        SeLockSubjectContext(&SubjectContext);
        if (!SeAccessCheck(Sd,
                           &SubjectContext,
                           TRUE,
                           DIRECTORY_CREATE_OBJECT,
                           0,
                           &Privileges,
                           (PGENERIC_MAPPING)&DirectoryMapping,
                           UserMode,
                           &GrantedAccess,
                           &AccessStatus))
        {
            Status = NT_SUCCESS(AccessStatus) ? STATUS_ACCESS_DENIED : AccessStatus;
        }
        SeUnlockSubjectContext(&SubjectContext);
        SeReleaseSubjectContext(&SubjectContext);
        if (Privileges)
            SeFreePrivileges(Privileges);
        ObReleaseObjectSecurity(Sd, SdAllocated);
    }

    ObDereferenceObject(Directory);
    return Status;
}

/*
 * Opens the window station of this name, or makes it.
 *
 * With a name the caller needs the right to create objects in this session's WindowStations directory
 * (DIRECTORY_CREATE_OBJECT, see IntBuildWinStaDirSecurity). It is asked first, also when the station exists; that one
 * is then opened as far as its own security lets the caller.
 * ServiceLuid: a logon whose own station, Service-0x<luid>$, is opened or made without that right; NULL if there is
 * none.
 * CreateOnly: an existing station is not opened, the call fails with STATUS_OBJECT_NAME_COLLISION.
 */
NTSTATUS
FASTCALL
IntCreateWindowStation(
    OUT HWINSTA* phWinSta,
    IN POBJECT_ATTRIBUTES ObjectAttributes,
    IN KPROCESSOR_MODE AccessMode,
    IN PLUID ServiceLuid OPTIONAL,
    IN BOOLEAN CreateOnly,
    IN ACCESS_MASK dwDesiredAccess,
    DWORD Unknown2,
    DWORD Unknown3,
    DWORD Unknown4,
    DWORD Unknown5,
    DWORD Unknown6)
{
    NTSTATUS Status;
    HWINSTA hWinSta;
    PWINSTATION_OBJECT WindowStation;
    BOOLEAN Interactive = FALSE;
    BOOLEAN Existing;
    NTSTATUS OpenStatus;

    TRACE("IntCreateWindowStation called\n");

    ASSERT(phWinSta);
    *phWinSta = NULL;

    if (!ServiceLuid)
    {
        Status = IntCheckWindowStationCreateRight();
        if (!NT_SUCCESS(Status))
        {
            WARN("The caller may not create window stations, Status 0x%08lx\n", Status);
            SetLastNtError(Status);
            return Status;
        }
    }

    if (CreateOnly)
    {
        /* The insert below finds out whether the name is free */
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
    }
    else
    {
        Status = ObOpenObjectByName(ObjectAttributes,
                                    ExWindowStationObjectType,
                                    AccessMode,
                                    NULL,
                                    dwDesiredAccess,
                                    NULL,
                                    (PVOID*)&hWinSta);
    }
    OpenStatus = Status;
    if (NT_SUCCESS(Status))
    {
        TRACE("IntCreateWindowStation opened window station\n");
        *phWinSta = hWinSta;
        return Status;
    }

    /*
     * No existing window station found, try to create a new one.
     */

    /*
     * Create the window station object for the requestor (AccessMode): its attributes and security descriptor are
     * captured and assigned as for any object a program creates (OBJ_KERNEL_HANDLE and OBJ_KERNEL_EXCLUSIVE are not
     * honoured). Only the lookup of the directory for the station of a logon is made in kernel mode (set on the header
     * below, after the checks that the name is a leaf of this session's directory).
     */
    Status = ObCreateObject(AccessMode,
                            ExWindowStationObjectType,
                            ObjectAttributes,
                            AccessMode,
                            NULL,
                            sizeof(WINSTATION_OBJECT),
                            0,
                            0,
                            (PVOID*)&WindowStation);
    if (!NT_SUCCESS(Status))
    {
        ERR("ObCreateObject failed for window station, Status 0x%08lx\n", Status);
        SetLastNtError(Status);
        return Status;
    }
    RtlZeroMemory(WindowStation, sizeof(WINSTATION_OBJECT));

    /* Assign the session ID to the window station */
    WindowStation->dwSessionId = PsGetCurrentProcessSessionId(); // gSessionId

    /* Initialize the window station */
    InitializeListHead(&WindowStation->DesktopListHead);
    Status = RtlCreateAtomTable(37, &WindowStation->AtomTable);
#if DBG
    if (NT_SUCCESS(Status) && IntDbgFailWinStaAtoms(ObjectAttributes, AccessMode))
    {
        RtlDestroyAtomTable(WindowStation->AtomTable);
        WindowStation->AtomTable = NULL;
        Status = STATUS_NO_MEMORY;
    }
#endif
    if (!NT_SUCCESS(Status))
    {
        ERR("RtlCreateAtomTable failed for window station, Status 0x%08lx\n", Status);
        ObDereferenceObject(WindowStation);
        SetLastNtError(Status);
        return Status;
    }

    /* Only in this session's WindowStations directory (checked once the object can be deleted cleanly) */
    Status = IntCheckWindowStationDirectory(WindowStation, AccessMode);
    if (!NT_SUCCESS(Status))
    {
        ERR("Window station refused outside the session's directory, Status 0x%08lx\n", Status);
        ObDereferenceObject(WindowStation);
        SetLastNtError(Status);
        return Status;
    }

    /*
     * ObInsertObject checks the requestor's right to create objects in the directory, unless this flag is set (it is
     * all the flag does there). The station a logon gets from the system needs no such right.
     */
    if (ServiceLuid && IntIsServiceWindowStationName(WindowStation, ServiceLuid))
        OBJECT_TO_OBJECT_HEADER(WindowStation)->Flags |= OB_FLAG_KERNEL_MODE;
    else
        OBJECT_TO_OBJECT_HEADER(WindowStation)->Flags &= ~OB_FLAG_KERNEL_MODE;

    if (InputWindowStation == NULL)
    {
        /*
         * The first window station of a session is the interactive one, and its creation starts the
         * desktop and raw input threads that every desktop of the session needs. Only Winlogon creates
         * it. A session without the console has no Winlogon yet: there only its csrss or
         * a caller with SeTcbPrivilege enabled may, and the logon process registration does not count
         * (any process of the session can register itself while there is no Winlogon).
         * Anyone else is refused until it exists.
         */
        BOOLEAN Allowed;

        if (gbHeadlessSession)
            Allowed = (PsGetCurrentProcess() == gpepCSRSS) ||
                      SeSinglePrivilegeCheck(SeExports->SeTcbPrivilege, UserMode);
        else
            Allowed = (gpidLogon == PsGetCurrentProcessId());
        if (!Allowed)
        {
            ERR("Process %p may not create the interactive window station\n", PsGetCurrentProcessId());
            ObDereferenceObject(WindowStation);
            SetLastNtError(STATUS_ACCESS_DENIED);
            return STATUS_ACCESS_DENIED;
        }

        /* It becomes the interactive one once it is inserted (a failed insert must not leave it behind) */
        Interactive = TRUE;
        WindowStation->Flags &= ~WSS_NOIO;
    }
    else
    {
        WindowStation->Flags |= WSS_NOIO;
    }

    Status = ObInsertObject(WindowStation,
                            NULL,
                            dwDesiredAccess,
                            0,
                            NULL,
                            (PVOID*)&hWinSta);
    if (!NT_SUCCESS(Status))
    {
        ERR("ObInsertObject failed for window station, Status 0x%08lx\n", Status);
        /* WindowStation is dereferenced on ObInsertObject() failure */
        SetLastNtError(Status);
        return Status;
    }

    /*
     * With OBJ_OPENIF (user mode can set it) the name may exist by now, e.g. when the open above was refused for
     * another reason than "not found", or a second session created it meanwhile. ObInsertObject then frees the new
     * object and returns a handle to the existing one with this success status: WindowStation is gone and must not
     * be touched again.
     */
    Existing = (Status == STATUS_OBJECT_NAME_EXISTS);

    /* A symbolic link or a swapped root handle can still have put it into another session's directory */
    Status = IntCheckWindowStationLanded(hWinSta);
    if (!NT_SUCCESS(Status))
    {
        ERR("Window station landed outside the session's directory (or cannot be checked), Status 0x%08lx\n",
            Status);
        ZwClose(hWinSta); /* The last handle: the object and its name go */
        SetLastNtError(Status);
        return Status;
    }

    if (Existing && CreateOnly)
    {
        /* The attributes the object manager captured had OBJ_OPENIF after all */
        ZwClose(hWinSta);
        SetLastNtError(STATUS_OBJECT_NAME_COLLISION);
        return STATUS_OBJECT_NAME_COLLISION;
    }

    if (Existing)
    {
        /* The open above was refused for a reason other than "not found" (access denied...): keep that answer,
           do not hand out the handle the insert gave */
        if ((OpenStatus != STATUS_OBJECT_NAME_NOT_FOUND) && (OpenStatus != STATUS_OBJECT_PATH_NOT_FOUND))
        {
            ZwClose(hWinSta);
            SetLastNtError(OpenStatus);
            return OpenStatus;
        }

        /* Opened an existing window station, as the open above would have: nothing of a new one to set up */
        TRACE("IntCreateWindowStation opened existing window station handle 0x%p\n", hWinSta);
        *phWinSta = hWinSta;
        SetLastNtError(STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }

    // FIXME! TODO: Add this new window station to a linked list

    /*
     * Create the global WinSta0_DesktopSwitch event only when creating the interactive WinSta0, and only now:
     * after a failed insert the session must stay able to get an interactive station later.
     */
    if (Interactive)
    {
        Status = IntCreateDesktopSwitchEvent();
        if (!NT_SUCCESS(Status))
        {
            /* The station is not interactive yet (InputWindowStation is set below), so closing it is plain */
            ZwClose(hWinSta);
            SetLastNtError(Status);
            return Status;
        }
    }

    if (Interactive)
    {
        InputWindowStation = WindowStation;
        ERR("Initializing input window station\n");

        InitCursorImpl();

        UserCreateSystemThread(ST_DESKTOP_THREAD);
        UserCreateSystemThread(ST_RIT);

        /* Desktop functions require the desktop thread running so wait for it to initialize */
        UserLeaveCo();
        KeWaitForSingleObject(gpDesktopThreadStartedEvent,
                              UserRequest,
                              UserMode,
                              FALSE,
                              NULL);
        UserEnterCo();
    }

    TRACE("IntCreateWindowStation created window station object 0x%p handle 0x%p\n",
          WindowStation, hWinSta);

    *phWinSta = hWinSta;
    SetLastNtError(STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

static VOID
FreeUserModeWindowStationName(
    IN OUT PUNICODE_STRING WindowStationName,
    IN PUNICODE_STRING TebStaticUnicodeString,
    IN OUT POBJECT_ATTRIBUTES UserModeObjectAttributes OPTIONAL,
    IN POBJECT_ATTRIBUTES LocalObjectAttributes OPTIONAL)
{
    SIZE_T MemSize = 0;

    /* Try to restore the user's UserModeObjectAttributes */
    if (UserModeObjectAttributes && LocalObjectAttributes)
    {
        _SEH2_TRY
        {
            ProbeForWrite(UserModeObjectAttributes, sizeof(OBJECT_ATTRIBUTES), sizeof(ULONG));
            /* The two members BuildUserModeWindowStationName sets */
            UserModeObjectAttributes->ObjectName = LocalObjectAttributes->ObjectName;
            UserModeObjectAttributes->RootDirectory = LocalObjectAttributes->RootDirectory;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            NOTHING;
        }
        _SEH2_END;
    }

    /* Free the user-mode memory */
    if (WindowStationName && (WindowStationName != TebStaticUnicodeString))
    {
        ZwFreeVirtualMemory(ZwCurrentProcess(),
                            (PVOID*)&WindowStationName,
                            &MemSize,
                            MEM_RELEASE);
    }
}

/*
 * Captures the name header of a caller's object name once, and tells whether the name is empty
 * (no buffer, no length or a first character of 0). The tests that follow are made on the copy.
 * Must be called inside an exception frame: the name is in user memory.
 */
static BOOLEAN
IntCaptureUserObjectName(
    _In_opt_ PUNICODE_STRING UserName,
    _Out_ PUNICODE_STRING CapturedName)
{
    RtlZeroMemory(CapturedName, sizeof(*CapturedName));
    if (UserName == NULL)
        return TRUE;

    ProbeForRead(UserName, sizeof(UNICODE_STRING), sizeof(ULONG));
    *CapturedName = *UserName;
    if (CapturedName->Buffer == NULL || CapturedName->Length == 0)
        return TRUE;

    ProbeForRead(CapturedName->Buffer, CapturedName->Length, sizeof(UCHAR));
    return (CapturedName->Buffer[0] == UNICODE_NULL);
}

static NTSTATUS
BuildUserModeWindowStationName(
    IN OUT POBJECT_ATTRIBUTES UserModeObjectAttributes,
    IN OUT POBJECT_ATTRIBUTES LocalObjectAttributes,
    OUT PUNICODE_STRING* WindowStationName,
    OUT PUNICODE_STRING* TebStaticUnicodeString,
    IN PLUID ServiceLuid OPTIONAL)
{
    NTSTATUS Status;
    SIZE_T MemSize;

    LUID CallerLuid;
    PTEB Teb;
    USHORT StrSize;
    PWCHAR NameBuffer;
    USHORT NameMaxLength;

    *WindowStationName = NULL;
    *TebStaticUnicodeString = NULL;

    /* The logon given by the caller, or that of the thread or else the process */
    if (ServiceLuid)
    {
        CallerLuid = *ServiceLuid;
        Status = STATUS_SUCCESS;
    }
    else
    {
        Status = GetProcessLuid(NULL, NULL, &CallerLuid);
    }
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to retrieve the caller LUID, Status 0x%08lx\n", Status);
        return Status;
    }

    /* Compute the needed string size */
    MemSize = _scwprintf(L"%wZ\\Service-0x%x-%x$",
                         &gustrWindowStationsDir,
                         CallerLuid.HighPart,
                         CallerLuid.LowPart);
    MemSize = MemSize * sizeof(WCHAR) + sizeof(UNICODE_NULL);
    if (MemSize > MAXUSHORT)
    {
        ERR("Window station name length is too long.\n");
        return STATUS_NAME_TOO_LONG;
    }
    StrSize = (USHORT)MemSize;

    /*
     * Check whether it's short enough so that we can use the static buffer
     * in the TEB. Otherwise continue with virtual memory allocation.
     */
    Teb = NtCurrentTeb();
    if (Teb && (StrSize <= sizeof(Teb->StaticUnicodeBuffer)))
    {
        /*
         * We can use the TEB's static unicode string. The buffer and its size are those of the TEB's
         * static buffer: the string in the TEB is written by the process and is not to be believed.
         */
        NameBuffer = Teb->StaticUnicodeBuffer;
        NameMaxLength = sizeof(Teb->StaticUnicodeBuffer);

        /* Remember the TEB's static unicode string address for later */
        *TebStaticUnicodeString = &Teb->StaticUnicodeString;

        *WindowStationName = *TebStaticUnicodeString;
    }
    else
    {
        /* The TEB's static unicode string is too small, allocate some user-mode virtual memory */
        MemSize += ALIGN_UP(sizeof(UNICODE_STRING), sizeof(PVOID));

        /* Allocate the memory in user-mode */
        Status = ZwAllocateVirtualMemory(ZwCurrentProcess(),
                                         (PVOID*)WindowStationName,
                                         0,
                                         &MemSize,
                                         MEM_COMMIT,
                                         PAGE_READWRITE);
        if (!NT_SUCCESS(Status))
        {
            ERR("ZwAllocateVirtualMemory() failed, Status 0x%08lx\n", Status);
            return Status;
        }

        NameBuffer = (PWCHAR)((ULONG_PTR)*WindowStationName +
                              ALIGN_UP(sizeof(UNICODE_STRING), sizeof(PVOID)));
        NameMaxLength = StrSize;
    }

    /* Build a valid window station name from the LUID, in the buffer the kernel chose above.
       Both the string and the buffer are memory of the process */
    _SEH2_TRY
    {
        RtlInitEmptyUnicodeString(*WindowStationName, NameBuffer, NameMaxLength);
        Status = RtlStringCbPrintfW(NameBuffer,
                                    NameMaxLength,
                                    L"%wZ\\Service-0x%x-%x$",
                                    &gustrWindowStationsDir,
                                    CallerLuid.HighPart,
                                    CallerLuid.LowPart);
        if (NT_SUCCESS(Status))
            (*WindowStationName)->Length = (USHORT)(StrSize - sizeof(UNICODE_NULL));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
    {
        ERR("Impossible to build a valid window station name, Status 0x%08lx\n", Status);
        goto Quit;
    }

    /* Try to update the user's UserModeObjectAttributes */
    _SEH2_TRY
    {
        ProbeForWrite(UserModeObjectAttributes, sizeof(OBJECT_ATTRIBUTES), sizeof(ULONG));
        *LocalObjectAttributes = *UserModeObjectAttributes;

        UserModeObjectAttributes->ObjectName = *WindowStationName;
        UserModeObjectAttributes->RootDirectory = NULL;

        Status = STATUS_SUCCESS;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

Quit:
    if (!NT_SUCCESS(Status))
    {
        /* Release the window station name */
        FreeUserModeWindowStationName(*WindowStationName,
                                      *TebStaticUnicodeString,
                                      NULL, NULL);
    }

    return Status;
}

/*
 * The logon of the calling thread's token, or else of the process token. A thread token below SecurityImpersonation is
 * refused: it is good for asking who somebody is, not for making or opening an object. The level and the logon are
 * those of one token.
 */
static NTSTATUS
IntQueryCallerLogon(
    _Out_ PLUID Luid)
{
    SECURITY_SUBJECT_CONTEXT SubjectContext;
    NTSTATUS Status;

    SeCaptureSubjectContext(&SubjectContext);
    if (SubjectContext.ClientToken && SubjectContext.ImpersonationLevel < SecurityImpersonation)
        Status = STATUS_BAD_IMPERSONATION_LEVEL;
    else
        Status = SeQueryAuthenticationIdToken(SeQuerySubjectContextToken(&SubjectContext), Luid);
    SeReleaseSubjectContext(&SubjectContext);
    return Status;
}

HWINSTA
APIENTRY
NtUserCreateWindowStation(
    IN POBJECT_ATTRIBUTES ObjectAttributes,
    IN ACCESS_MASK dwDesiredAccess,
    DWORD Unknown2,
    DWORD Unknown3,
    DWORD Unknown4,
    DWORD Unknown5,
    DWORD Unknown6)
{
    NTSTATUS Status = STATUS_SUCCESS;
    HWINSTA hWinSta = NULL;
    POBJECT_ATTRIBUTES NewAttributes = NULL;
    OBJECT_ATTRIBUTES LocalObjectAttributes;
    UNICODE_STRING CapturedName;
    PUNICODE_STRING WindowStationName = NULL;
    PUNICODE_STRING TebStaticUnicodeString = NULL;
    LUID ServiceLuid;
    BOOLEAN NoName = FALSE;

    TRACE("NtUserCreateWindowStation called\n");

    /* Capture the object attributes and the window station name */
    _SEH2_TRY
    {
        ProbeForRead(ObjectAttributes, sizeof(OBJECT_ATTRIBUTES), sizeof(ULONG));
        LocalObjectAttributes = *ObjectAttributes;
        if (LocalObjectAttributes.Length != sizeof(OBJECT_ATTRIBUTES))
        {
            ERR("Invalid ObjectAttributes length!\n");
            Status = STATUS_INVALID_PARAMETER;
            _SEH2_LEAVE;
        }

        /*
         * Check whether the caller provided a window station name together
         * with a RootDirectory handle.
         *
         * If the caller did not provide a window station name, build a new one
         * based on the logon session identifier for the calling process.
         * The new name is allocated in user-mode, as the rest of ObjectAttributes
         * already is, so that the validation performed by the Object Manager
         * can be done adequately.
         */
        if (IntCaptureUserObjectName(LocalObjectAttributes.ObjectName, &CapturedName)
            /* &&
            LocalObjectAttributes.RootDirectory == NULL */)
        {
            /* The station may have to be made: refused here as the open of an existing one is */
            Status = IntQueryCallerLogon(&ServiceLuid);
            if (!NT_SUCCESS(Status))
                _SEH2_LEAVE;

            /* No, build the new window station name */
            Status = BuildUserModeWindowStationName(ObjectAttributes,
                                                    &LocalObjectAttributes,
                                                    &WindowStationName,
                                                    &TebStaticUnicodeString,
                                                    &ServiceLuid);
            if (!NT_SUCCESS(Status))
            {
                ERR("BuildUserModeWindowStationName() failed, Status 0x%08lx\n", Status);
                _SEH2_LEAVE;
            }
            NoName = TRUE;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status =_SEH2_GetExceptionCode();
        ERR("ObjectAttributes capture failed, Status 0x%08lx\n", Status);
    }
    _SEH2_END;

    if (NT_SUCCESS(Status))
    {
        Status = IntCreateWindowStationSecurity(WindowStationName != NULL, ObjectAttributes, &NewAttributes);
        if (!NT_SUCCESS(Status))
        {
            FreeUserModeWindowStationName(WindowStationName,
                                          TebStaticUnicodeString,
                                          (WindowStationName ? ObjectAttributes : NULL),
                                          &LocalObjectAttributes);
        }
    }

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return NULL;
    }

    UserEnterExclusive();

    /*
     * Create the window station. With a name the caller needs the right to create objects in the session's
     * WindowStations directory; without one it gets the station of its logon. Only window stations go into
     * that directory, and only through here, which accepts nothing but a leaf name in it
     * (IntCheckWindowStationDirectory, IntCheckWindowStationLanded). Opening an existing one is checked
     * against its own security; without OBJ_OPENIF it is not opened.
     */
    Status = IntCreateWindowStation(&hWinSta,
                                    (NewAttributes ? NewAttributes : ObjectAttributes),
                                    UserMode,
                                    NoName ? &ServiceLuid : NULL,
                                    !(LocalObjectAttributes.Attributes & OBJ_OPENIF),
                                    dwDesiredAccess,
                                    Unknown2,
                                    Unknown3,
                                    Unknown4,
                                    Unknown5,
                                    Unknown6);
    UserLeave();

    if (NT_SUCCESS(Status))
    {
        TRACE("NtUserCreateWindowStation created window station with handle 0x%p\n", hWinSta);
    }
    else
    {
        ASSERT(hWinSta == NULL);
        ERR("NtUserCreateWindowStation failed to create window station, Status 0x%08lx\n", Status);
    }

    /* Try to restore the user's ObjectAttributes and release the window station name */
    FreeUserModeWindowStationName(WindowStationName,
                                  TebStaticUnicodeString,
                                  (NoName ? ObjectAttributes : NULL),
                                  &LocalObjectAttributes);
    if (NewAttributes)
        IntFreeSecurityBuffer(NewAttributes);

    if (!NT_SUCCESS(Status))
    {
        ASSERT(hWinSta == NULL);
        SetLastNtError(Status);
    }

    return hWinSta;
}

/*
 * NtUserOpenWindowStation
 *
 * Opens an existing window station.
 *
 * Parameters
 *    lpszWindowStationName
 *       Name of the existing window station.
 *
 *    dwDesiredAccess
 *       Requested type of access.
 *
 * Return Value
 *    If the function succeeds, the return value is the handle to the
 *    specified window station. If the function fails, the return value
 *    is NULL.
 *
 * Remarks
 *    The returned handle can be closed with NtUserCloseWindowStation.
 *
 * Status
 *    @implemented
 */
HWINSTA
APIENTRY
NtUserOpenWindowStation(
    IN POBJECT_ATTRIBUTES ObjectAttributes,
    IN ACCESS_MASK dwDesiredAccess)
{
    NTSTATUS Status = STATUS_SUCCESS;
    HWINSTA hWinSta = NULL;
    OBJECT_ATTRIBUTES LocalObjectAttributes;
    UNICODE_STRING CapturedName;
    PUNICODE_STRING WindowStationName = NULL;
    PUNICODE_STRING TebStaticUnicodeString = NULL;
    KPROCESSOR_MODE OwnerMode = UserMode;

    TRACE("NtUserOpenWindowStation called\n");

    /* Capture the object attributes and the window station name */
    _SEH2_TRY
    {
        ProbeForRead(ObjectAttributes, sizeof(OBJECT_ATTRIBUTES), sizeof(ULONG));
        LocalObjectAttributes = *ObjectAttributes;
        if (LocalObjectAttributes.Length != sizeof(OBJECT_ATTRIBUTES))
        {
            ERR("Invalid ObjectAttributes length!\n");
            Status = STATUS_INVALID_PARAMETER;
            _SEH2_LEAVE;
        }

        /*
         * Check whether the caller did not provide a window station name,
         * or provided the special "Service-0x00000000-00000000$" name.
         *
         * NOTE: On Windows, the special "Service-0x00000000-00000000$" string
         * is used instead of an empty name (observed when API-monitoring
         * OpenWindowStation() called with an empty window station name).
         */
        if (IntCaptureUserObjectName(LocalObjectAttributes.ObjectName, &CapturedName)
            /* &&
            LocalObjectAttributes.RootDirectory == NULL */)
        {
            /* No, remember that for later */
            LocalObjectAttributes.ObjectName = NULL;
        }
        if (LocalObjectAttributes.ObjectName &&
            CapturedName.Length ==
                sizeof(L"Service-0x00000000-00000000$") - sizeof(UNICODE_NULL) &&
            _wcsnicmp(CapturedName.Buffer,
                      L"Service-0x00000000-00000000$",
                      CapturedName.Length / sizeof(WCHAR)) == 0)
        {
            /* No, remember that for later */
            LocalObjectAttributes.ObjectName = NULL;
        }

        /*
         * If the caller did not provide a window station name, build a new one
         * based on the logon session identifier for the calling process.
         * The new name is allocated in user-mode, as the rest of ObjectAttributes
         * already is, so that the validation performed by the Object Manager
         * can be done adequately.
         */
        if (!LocalObjectAttributes.ObjectName)
        {
            /* No, build the new window station name */
            Status = BuildUserModeWindowStationName(ObjectAttributes,
                                                    &LocalObjectAttributes,
                                                    &WindowStationName,
                                                    &TebStaticUnicodeString,
                                                    NULL);
            if (!NT_SUCCESS(Status))
            {
                ERR("BuildUserModeWindowStationName() failed, Status 0x%08lx\n", Status);
                _SEH2_LEAVE;
            }
            OwnerMode = KernelMode;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status =_SEH2_GetExceptionCode();
        ERR("ObjectAttributes capture failed, Status 0x%08lx\n", Status);
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return NULL;
    }

    /* Open the window station */
    Status = ObOpenObjectByName(ObjectAttributes,
                                ExWindowStationObjectType,
                                UserMode,
                                NULL,
                                dwDesiredAccess,
                                NULL,
                                (PVOID*)&hWinSta);
    if (NT_SUCCESS(Status))
    {
        TRACE("NtUserOpenWindowStation opened window station with handle 0x%p\n", hWinSta);
    }
    else
    {
        ASSERT(hWinSta == NULL);
        ERR("NtUserOpenWindowStation failed to open window station, Status 0x%08lx\n", Status);
    }

    /* Try to restore the user's ObjectAttributes and release the window station name */
    FreeUserModeWindowStationName(WindowStationName,
                                  TebStaticUnicodeString,
                                  (OwnerMode == KernelMode ? ObjectAttributes : NULL),
                                  &LocalObjectAttributes);

    if (!NT_SUCCESS(Status))
    {
        ASSERT(hWinSta == NULL);
        SetLastNtError(Status);
    }

    return hWinSta;
}

/*
 * NtUserCloseWindowStation
 *
 * Closes a window station handle.
 *
 * Parameters
 *    hWinSta
 *       Handle to the window station.
 *
 * Return Value
 *    Status
 *
 * Remarks
 *    The window station handle can be created with NtUserCreateWindowStation
 *    or NtUserOpenWindowStation. Attempts to close a handle to the window
 *    station assigned to the calling process will fail.
 *
 * Status
 *    @implemented
 */
BOOL
APIENTRY
NtUserCloseWindowStation(
    HWINSTA hWinSta)
{
    PWINSTATION_OBJECT Object;
    NTSTATUS Status;

    TRACE("NtUserCloseWindowStation called (%p)\n", hWinSta);

    if (hWinSta == UserGetProcessWindowStation())
    {
        ERR("Attempted to close process window station\n");
        return FALSE;
    }

    Status = IntValidateWindowStationHandle(hWinSta,
                                            UserMode,
                                            0,
                                            &Object,
                                            NULL);
    if (!NT_SUCCESS(Status))
    {
        ERR("Validation of window station handle (%p) failed\n", hWinSta);
        return FALSE;
    }

    ObDereferenceObject(Object);

    TRACE("Closing window station handle (%p)\n", hWinSta);

    Status = ObCloseHandle(hWinSta, UserMode);
    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    return TRUE;
}

/*
 * NtUserGetObjectInformation
 *
 * The NtUserGetObjectInformation function retrieves information about a
 * window station or desktop object.
 *
 * Parameters
 *    hObj
 *       Handle to the window station or desktop object for which to
 *       return information. This can be a handle of type HDESK or HWINSTA
 *       (for example, a handle returned by NtUserCreateWindowStation,
 *       NtUserOpenWindowStation, NtUserCreateDesktop, or NtUserOpenDesktop).
 *
 *    nIndex
 *       Specifies the object information to be retrieved.
 *
 *    pvInfo
 *       Pointer to a buffer to receive the object information.
 *
 *    nLength
 *       Specifies the size, in bytes, of the buffer pointed to by the
 *       pvInfo parameter.
 *
 *    lpnLengthNeeded
 *       Pointer to a variable receiving the number of bytes required to
 *       store the requested information. If this variable's value is
 *       greater than the value of the nLength parameter when the function
 *       returns, the function returns FALSE, and none of the information
 *       is copied to the pvInfo buffer. If the value of the variable pointed
 *       to by lpnLengthNeeded is less than or equal to the value of nLength,
 *       the entire information block is copied.
 *
 * Return Value
 *    If the function succeeds, the return value is nonzero. If the function
 *    fails, the return value is zero.
 *
 * Status
 *    @unimplemented
 */
BOOL APIENTRY
NtUserGetObjectInformation(
    HANDLE hObject,
    DWORD nIndex,
    PVOID pvInformation,
    DWORD nLength,
    PDWORD nLengthNeeded)
{
    NTSTATUS Status;
    PWINSTATION_OBJECT WinStaObject = NULL;
    PDESKTOP DesktopObject = NULL;
    POBJECT_HEADER ObjectHeader;
    POBJECT_HEADER_NAME_INFO NameInfo;
    OBJECT_HANDLE_INFORMATION HandleInfo = {0};
    USEROBJECTFLAGS ObjectFlags;
    PUNICODE_STRING pStrNameU = NULL;
    PVOID pvData = NULL;
    SIZE_T nDataSize = 0;

    _SEH2_TRY
    {
        if (nLengthNeeded)
            ProbeForWrite(nLengthNeeded, sizeof(*nLengthNeeded), 1);
        ProbeForWrite(pvInformation, nLength, 1);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        return FALSE;
    }
    _SEH2_END;

    /* Try window station */
    TRACE("Trying to open window station 0x%p\n", hObject);
    Status = ObReferenceObjectByHandle(hObject,
                                       0,
                                       ExWindowStationObjectType,
                                       UserMode,
                                       (PVOID*)&WinStaObject,
                                       &HandleInfo);

    if (Status == STATUS_OBJECT_TYPE_MISMATCH)
    {
        /* Try desktop */
        TRACE("Trying to open desktop %p\n", hObject);
        WinStaObject = NULL;
        Status = IntValidateDesktopHandle(hObject,
                                          UserMode,
                                          0,
                                          &DesktopObject);
    }

    if (!NT_SUCCESS(Status))
    {
        ERR("Failed: 0x%x\n", Status);
        goto Exit;
    }

    TRACE("WinSta or Desktop opened!\n");

    /* Get data */
    switch (nIndex)
    {
        case UOI_FLAGS:
        {
            ObjectFlags.fReserved = FALSE;
            ObjectFlags.fInherit = !!(HandleInfo.HandleAttributes & OBJ_INHERIT);

            ObjectFlags.dwFlags = 0;
            if (WinStaObject != NULL)
            {
                if (!(WinStaObject->Flags & WSS_NOIO))
                    ObjectFlags.dwFlags |= WSF_VISIBLE;
            }
            else if (DesktopObject != NULL)
            {
                FIXME("Setting DF_ALLOWOTHERACCOUNTHOOK is unimplemented.\n");
            }
            else
            {
                ERR("No associated WinStaObject nor DesktopObject!\n");
            }

            pvData = &ObjectFlags;
            nDataSize = sizeof(ObjectFlags);
            Status = STATUS_SUCCESS;
            break;
        }

        case UOI_NAME:
        {
            if (WinStaObject != NULL)
            {
                ObjectHeader = OBJECT_TO_OBJECT_HEADER(WinStaObject);
                NameInfo = OBJECT_HEADER_TO_NAME_INFO(ObjectHeader);

                if (NameInfo && (NameInfo->Name.Length > 0))
                {
                    /* Named window station */
                    pStrNameU = &NameInfo->Name;
                    nDataSize = pStrNameU->Length + sizeof(UNICODE_NULL);
                }
                else
                {
                    /* Unnamed window station (should never happen!) */
                    ASSERT(FALSE);
                    pStrNameU = NULL;
                    nDataSize = sizeof(UNICODE_NULL);
                }
                Status = STATUS_SUCCESS;
            }
            else if (DesktopObject != NULL)
            {
                pvData = DesktopObject->pDeskInfo->szDesktopName;
                nDataSize = (wcslen(DesktopObject->pDeskInfo->szDesktopName) + 1) * sizeof(WCHAR);
                Status = STATUS_SUCCESS;
            }
            else
            {
                Status = STATUS_INVALID_PARAMETER;
            }
            break;
        }

        case UOI_TYPE:
        {
            if (WinStaObject != NULL)
            {
                ObjectHeader = OBJECT_TO_OBJECT_HEADER(WinStaObject);
                pStrNameU = &ObjectHeader->Type->Name;
                nDataSize = pStrNameU->Length + sizeof(UNICODE_NULL);
                Status = STATUS_SUCCESS;
            }
            else if (DesktopObject != NULL)
            {
                ObjectHeader = OBJECT_TO_OBJECT_HEADER(DesktopObject);
                pStrNameU = &ObjectHeader->Type->Name;
                nDataSize = pStrNameU->Length + sizeof(UNICODE_NULL);
                Status = STATUS_SUCCESS;
            }
            else
            {
                Status = STATUS_INVALID_PARAMETER;
            }
            break;
        }

        case UOI_USER_SID:
            Status = STATUS_NOT_IMPLEMENTED;
            ERR("UOI_USER_SID unimplemented!\n");
            break;

        default:
            Status = STATUS_INVALID_PARAMETER;
            break;
    }

Exit:
    if ((Status == STATUS_SUCCESS) && (nLength < nDataSize))
        Status = STATUS_BUFFER_TOO_SMALL;

    _SEH2_TRY
    {
        if (nLengthNeeded)
            *nLengthNeeded = nDataSize;

        /* Try to copy data to caller */
        if (Status == STATUS_SUCCESS && (nDataSize > 0))
        {
            TRACE("Trying to copy data to caller (len = %lu, len needed = %lu)\n", nLength, nDataSize);
            if (pvData)
            {
                /* Copy the data */
                RtlCopyMemory(pvInformation, pvData, nDataSize);
            }
            else if (pStrNameU)
            {
                /* Copy and NULL-terminate the string */
                RtlCopyMemory(pvInformation, pStrNameU->Buffer, pStrNameU->Length);
                ((PWCHAR)pvInformation)[pStrNameU->Length / sizeof(WCHAR)] = UNICODE_NULL;
            }
            else
            {
                /* Zero the memory */
                RtlZeroMemory(pvInformation, nDataSize);
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    /* Release objects */
    if (DesktopObject != NULL)
        ObDereferenceObject(DesktopObject);
    if (WinStaObject != NULL)
        ObDereferenceObject(WinStaObject);

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    return TRUE;
}

/*
 * NtUserSetObjectInformation
 *
 * The NtUserSetObjectInformation function sets information about a
 * window station or desktop object.
 *
 * Parameters
 *    hObj
 *       Handle to the window station or desktop object for which to set
 *       object information. This value can be a handle of type HDESK or
 *       HWINSTA.
 *
 *    nIndex
 *       Specifies the object information to be set.
 *
 *    pvInfo
 *       Pointer to a buffer containing the object information.
 *
 *    nLength
 *       Specifies the size, in bytes, of the information contained in the
 *       buffer pointed to by pvInfo.
 *
 * Return Value
 *    If the function succeeds, the return value is nonzero. If the function
 *    fails the return value is zero.
 *
 * Status
 *    @unimplemented
 */
BOOL
APIENTRY
NtUserSetObjectInformation(
    HANDLE hObject,
    DWORD nIndex,
    PVOID pvInformation,
    DWORD nLength)
{
    /* FIXME: ZwQueryObject */
    /* FIXME: ZwSetInformationObject */
    SetLastNtError(STATUS_UNSUCCESSFUL);
    return FALSE;
}


HWINSTA FASTCALL
UserGetProcessWindowStation(VOID)
{
    PPROCESSINFO ppi = PsGetCurrentProcessWin32Process();

    /* No PROCESSINFO while the last reference to a desktop of an exiting process is dropped */
    return ppi ? ppi->hwinsta : NULL;
}


/*
 * NtUserGetProcessWindowStation
 *
 * Returns a handle to the current process window station.
 *
 * Return Value
 *    If the function succeeds, the return value is handle to the window
 *    station assigned to the current process. If the function fails, the
 *    return value is NULL.
 *
 * Status
 *    @implemented
 */
HWINSTA APIENTRY
NtUserGetProcessWindowStation(VOID)
{
    return UserGetProcessWindowStation();
}

BOOL FASTCALL
UserSetProcessWindowStation(HWINSTA hWindowStation)
{
    NTSTATUS Status;
    PPROCESSINFO ppi;
    OBJECT_HANDLE_INFORMATION ObjectHandleInfo;
    PWINSTATION_OBJECT NewWinSta = NULL, OldWinSta;
    HWINSTA hCacheWinSta;

    ppi = PsGetCurrentProcessWin32Process();

    /* Reference the new window station */
    if (hWindowStation != NULL)
    {
        Status = IntValidateWindowStationHandle(hWindowStation,
                                                UserMode,
                                                0,
                                                &NewWinSta,
                                                &ObjectHandleInfo);
        if (!NT_SUCCESS(Status))
        {
            TRACE("Validation of window station handle 0x%p failed\n", hWindowStation);
            SetLastNtError(Status);
            return FALSE;
        }
    }

    OldWinSta = ppi->prpwinsta;
    hCacheWinSta = PsGetProcessWin32WindowStation(ppi->peProcess);

    /* Dereference the previous window station */
    if (OldWinSta != NULL)
    {
        ObDereferenceObject(OldWinSta);
    }

    /*
     * FIXME: Don't allow changing the window station if there are threads that are attached to desktops and own GUI objects?
     */

    /* Close the cached EPROCESS window station handle if needed */
    if (hCacheWinSta != NULL)
    {
        /* Reference the window station */
        Status = ObReferenceObjectByHandle(hCacheWinSta,
                                           0,
                                           ExWindowStationObjectType,
                                           UserMode,
                                           (PVOID*)&OldWinSta,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            ERR("Failed to reference the inherited window station, Status 0x%08lx\n", Status);
            /* We failed, reset the cache */
            hCacheWinSta = NULL;
            PsSetProcessWindowStation(ppi->peProcess, hCacheWinSta);
        }
        else
        {
            /*
             * Close the old handle and reset the cache only
             * if we are setting a different window station.
             */
            if (NewWinSta != OldWinSta)
            {
                ObCloseHandle(hCacheWinSta, UserMode);
                hCacheWinSta = NULL;
                PsSetProcessWindowStation(ppi->peProcess, hCacheWinSta);
            }

            /* Dereference the window station */
            ObDereferenceObject(OldWinSta);
        }
    }

    /* Duplicate and save a new cached EPROCESS window station handle */
    if ((hCacheWinSta == NULL) && (hWindowStation != NULL))
    {
        Status = ZwDuplicateObject(ZwCurrentProcess(),
                                   hWindowStation,
                                   ZwCurrentProcess(),
                                   (PHANDLE)&hCacheWinSta,
                                   0,
                                   0,
                                   DUPLICATE_SAME_ACCESS);
        if (!NT_SUCCESS(Status))
        {
            ERR("UserSetProcessWindowStation: Failed to duplicate the window station handle, Status 0x%08lx\n", Status);
        }
        else
        {
            PsSetProcessWindowStation(ppi->peProcess, hCacheWinSta);
        }
    }

    ppi->prpwinsta = NewWinSta;
    ppi->hwinsta = hWindowStation;
    ppi->amwinsta = hWindowStation != NULL ? ObjectHandleInfo.GrantedAccess : 0;
    TRACE("WS : Granted Access 0x%08lx\n",ppi->amwinsta);

    if (RtlAreAllAccessesGranted(ppi->amwinsta, WINSTA_READSCREEN))
    {
        ppi->W32PF_flags |= W32PF_READSCREENACCESSGRANTED;
    }
    else
    {
        ppi->W32PF_flags &= ~W32PF_READSCREENACCESSGRANTED;
    }

    if (NewWinSta && !(NewWinSta->Flags & WSS_NOIO))
    {
        ppi->W32PF_flags |= W32PF_IOWINSTA;
    }
    else /* Might be closed if the handle is NULL */
    {
        ppi->W32PF_flags &= ~W32PF_IOWINSTA;
    }
    return TRUE;
}

/*
 * NtUserSetProcessWindowStation
 *
 * Assigns a window station to the current process.
 *
 * Parameters
 *    hWinSta
 *       Handle to the window station.
 *
 * Return Value
 *    Status
 *
 * Status
 *    @implemented
 */
BOOL APIENTRY
NtUserSetProcessWindowStation(HWINSTA hWindowStation)
{
    BOOL ret;

    UserEnterExclusive();

    ret = UserSetProcessWindowStation(hWindowStation);

    UserLeave();

    return ret;
}

/*
 * NtUserLockWindowStation
 *
 * Locks switching desktops. Only the logon application is allowed to call this function.
 *
 * Status
 *    @implemented
 */
BOOL APIENTRY
NtUserLockWindowStation(HWINSTA hWindowStation)
{
    PWINSTATION_OBJECT Object;
    NTSTATUS Status;

    TRACE("About to set process window station with handle (%p)\n",
          hWindowStation);

    if (gpidLogon != PsGetCurrentProcessId())
    {
        ERR("Unauthorized process attempted to lock the window station!\n");
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    Status = IntValidateWindowStationHandle(hWindowStation,
                                            UserMode,
                                            0,
                                            &Object,
                                            NULL);
    if (!NT_SUCCESS(Status))
    {
        TRACE("Validation of window station handle (%p) failed\n",
              hWindowStation);
        SetLastNtError(Status);
        return FALSE;
    }

    Object->Flags |= WSS_LOCKED;

    ObDereferenceObject(Object);
    return TRUE;
}

/*
 * NtUserUnlockWindowStation
 *
 * Unlocks switching desktops. Only the logon application is allowed to call this function.
 *
 * Status
 *    @implemented
 */
BOOL APIENTRY
NtUserUnlockWindowStation(HWINSTA hWindowStation)
{
    PWINSTATION_OBJECT Object;
    NTSTATUS Status;
    BOOL Ret;

    TRACE("About to set process window station with handle (%p)\n",
          hWindowStation);

    if (gpidLogon != PsGetCurrentProcessId())
    {
        ERR("Unauthorized process attempted to unlock the window station!\n");
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    Status = IntValidateWindowStationHandle(hWindowStation,
                                            UserMode,
                                            0,
                                            &Object,
                                            NULL);
    if (!NT_SUCCESS(Status))
    {
        TRACE("Validation of window station handle (%p) failed\n",
              hWindowStation);
        SetLastNtError(Status);
        return FALSE;
    }

    Ret = (Object->Flags & WSS_LOCKED) == WSS_LOCKED;
    Object->Flags &= ~WSS_LOCKED;

    ObDereferenceObject(Object);
    return Ret;
}

static NTSTATUS FASTCALL
BuildWindowStationNameList(
    ULONG dwSize,
    PVOID lpBuffer,
    PULONG pRequiredSize)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;
    HANDLE DirectoryHandle;
    char InitialBuffer[256], *Buffer;
    ULONG Context, ReturnLength, BufferSize;
    DWORD EntryCount;
    POBJECT_DIRECTORY_INFORMATION DirEntry;
    WCHAR NullWchar;

    //
    // FIXME: Fully wrong! Since, by calling NtUserCreateWindowStation
    // with judicious parameters one can create window stations elsewhere
    // than in Windows\WindowStations directory, Win32k definitely MUST
    // maintain a list of window stations it has created, and not rely
    // on the enumeration of Windows\WindowStations !!!
    //

    /*
     * Try to open the directory.
     */
    InitializeObjectAttributes(&ObjectAttributes,
                               &gustrWindowStationsDir,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    Status = ZwOpenDirectoryObject(&DirectoryHandle,
                                   DIRECTORY_QUERY,
                                   &ObjectAttributes);

    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    /* First try to query the directory using a fixed-size buffer */
    Context = 0;
    Buffer = NULL;
    Status = ZwQueryDirectoryObject(DirectoryHandle,
                                    InitialBuffer,
                                    sizeof(InitialBuffer),
                                    FALSE,
                                    TRUE,
                                    &Context,
                                    &ReturnLength);
    if (NT_SUCCESS(Status))
    {
        if (STATUS_NO_MORE_ENTRIES == ZwQueryDirectoryObject(DirectoryHandle, NULL, 0, FALSE,
                                                             FALSE, &Context, NULL))
        {
            /* Our fixed-size buffer is large enough */
            Buffer = InitialBuffer;
        }
    }

    if (NULL == Buffer)
    {
        /* Need a larger buffer, check how large exactly */
        Status = ZwQueryDirectoryObject(DirectoryHandle, NULL, 0, FALSE, TRUE, &Context,
                                        &ReturnLength);
        if (!NT_SUCCESS(Status))
        {
            ERR("ZwQueryDirectoryObject failed\n");
            ZwClose(DirectoryHandle);
            return Status;
        }

        BufferSize = ReturnLength;
        Buffer = ExAllocatePoolWithTag(PagedPool, BufferSize, TAG_WINSTA);
        if (NULL == Buffer)
        {
            ZwClose(DirectoryHandle);
            return STATUS_NO_MEMORY;
        }

        /* We should have a sufficiently large buffer now */
        Context = 0;
        Status = ZwQueryDirectoryObject(DirectoryHandle, Buffer, BufferSize,
                                        FALSE, TRUE, &Context, &ReturnLength);
        if (! NT_SUCCESS(Status) ||
              STATUS_NO_MORE_ENTRIES != ZwQueryDirectoryObject(DirectoryHandle, NULL, 0, FALSE,
                                                               FALSE, &Context, NULL))
        {
            /* Something went wrong, maybe someone added a directory entry? Just give up. */
            ExFreePoolWithTag(Buffer, TAG_WINSTA);
            ZwClose(DirectoryHandle);
            return NT_SUCCESS(Status) ? STATUS_INTERNAL_ERROR : Status;
        }
    }

    ZwClose(DirectoryHandle);

    /*
     * Count the required size of buffer.
     */
    ReturnLength = sizeof(DWORD);
    EntryCount = 0;
    for (DirEntry = (POBJECT_DIRECTORY_INFORMATION) Buffer;
         0 != DirEntry->Name.Length;
         DirEntry++)
    {
        ReturnLength += DirEntry->Name.Length + sizeof(WCHAR);
        EntryCount++;
    }
    TRACE("Required size: %lu Entry count: %lu\n", ReturnLength, EntryCount);
    if (NULL != pRequiredSize)
    {
        Status = MmCopyToCaller(pRequiredSize, &ReturnLength, sizeof(ULONG));
        if (! NT_SUCCESS(Status))
        {
            if (Buffer != InitialBuffer)
            {
                ExFreePoolWithTag(Buffer, TAG_WINSTA);
            }
            return STATUS_BUFFER_TOO_SMALL;
        }
    }

    /*
     * Check if the supplied buffer is large enough.
     */
    if (dwSize < ReturnLength)
    {
        if (Buffer != InitialBuffer)
        {
            ExFreePoolWithTag(Buffer, TAG_WINSTA);
        }
        return STATUS_BUFFER_TOO_SMALL;
    }

    /*
     * Generate the resulting buffer contents.
     */
    Status = MmCopyToCaller(lpBuffer, &EntryCount, sizeof(DWORD));
    if (! NT_SUCCESS(Status))
    {
        if (Buffer != InitialBuffer)
        {
            ExFreePoolWithTag(Buffer, TAG_WINSTA);
        }
        return Status;
    }
    lpBuffer = (PVOID) ((PCHAR) lpBuffer + sizeof(DWORD));

    NullWchar = L'\0';
    for (DirEntry = (POBJECT_DIRECTORY_INFORMATION) Buffer;
         0 != DirEntry->Name.Length;
         DirEntry++)
    {
        Status = MmCopyToCaller(lpBuffer, DirEntry->Name.Buffer, DirEntry->Name.Length);
        if (! NT_SUCCESS(Status))
        {
            if (Buffer != InitialBuffer)
            {
                ExFreePoolWithTag(Buffer, TAG_WINSTA);
            }
            return Status;
        }
        lpBuffer = (PVOID) ((PCHAR) lpBuffer + DirEntry->Name.Length);
        Status = MmCopyToCaller(lpBuffer, &NullWchar, sizeof(WCHAR));
        if (! NT_SUCCESS(Status))
        {
            if (Buffer != InitialBuffer)
            {
                ExFreePoolWithTag(Buffer, TAG_WINSTA);
            }
            return Status;
        }
        lpBuffer = (PVOID) ((PCHAR) lpBuffer + sizeof(WCHAR));
    }

    /*
     * Clean up
     */
    if (Buffer != InitialBuffer)
    {
        ExFreePoolWithTag(Buffer, TAG_WINSTA);
    }

    return STATUS_SUCCESS;
}

static NTSTATUS FASTCALL
BuildDesktopNameList(
    HWINSTA hWindowStation,
    ULONG dwSize,
    PVOID lpBuffer,
    PULONG pRequiredSize)
{
    NTSTATUS Status;
    PWINSTATION_OBJECT WindowStation;
    PLIST_ENTRY DesktopEntry;
    PDESKTOP DesktopObject;
    DWORD EntryCount;
    ULONG ReturnLength;
    WCHAR NullWchar;
    UNICODE_STRING DesktopName;
    PVOID Snapshot = NULL;

    /* The names of the desktops are given only through a handle with the right to enumerate them */
    Status = IntValidateWindowStationHandle(hWindowStation,
                                            UserMode,
                                            WINSTA_ENUMDESKTOPS,
                                            &WindowStation,
                                            NULL);
    if (! NT_SUCCESS(Status))
    {
        return Status;
    }

    /*
     * The list of the desktops is changed under the USER lock (NtUserCreateDesktop links a desktop, the
     * delete procedure of the desktop object unlinks it): count, and copy the names into a buffer of ours
     * in one hold, so that the count and the names agree. Nothing is copied to the caller under the lock:
     * a fault in the caller's buffer (a page being read in, a guard page) must not hold up every USER call.
     */
    UserEnterExclusive();

    /*
     * Count the required size of buffer.
     */
    ReturnLength = sizeof(DWORD);
    EntryCount = 0;
    for (DesktopEntry = WindowStation->DesktopListHead.Flink;
         DesktopEntry != &WindowStation->DesktopListHead;
         DesktopEntry = DesktopEntry->Flink)
    {
        DesktopObject = CONTAINING_RECORD(DesktopEntry, DESKTOP, ListEntry);
        /* A desktop that failed to get its DESKTOPINFO stays linked until its deferred delete runs */
        if (DesktopObject->pDeskInfo == NULL)
            continue;
        RtlInitUnicodeString(&DesktopName, DesktopObject->pDeskInfo->szDesktopName);
        ReturnLength += DesktopName.Length + sizeof(WCHAR);
        EntryCount++;
    }
    TRACE("Required size: %lu Entry count: %lu\n", ReturnLength, EntryCount);

    /* Only a buffer that is large enough gets the names */
    if (dwSize >= ReturnLength)
    {
        Snapshot = ExAllocatePoolWithTag(PagedPool, ReturnLength, TAG_WINSTA);
        if (Snapshot != NULL)
        {
            PCHAR Cursor = (PCHAR)Snapshot;

            RtlCopyMemory(Cursor, &EntryCount, sizeof(DWORD));
            Cursor += sizeof(DWORD);

            NullWchar = L'\0';
            for (DesktopEntry = WindowStation->DesktopListHead.Flink;
                 DesktopEntry != &WindowStation->DesktopListHead;
                 DesktopEntry = DesktopEntry->Flink)
            {
                DesktopObject = CONTAINING_RECORD(DesktopEntry, DESKTOP, ListEntry);
                if (DesktopObject->pDeskInfo == NULL)
                    continue;
                RtlInitUnicodeString(&DesktopName, DesktopObject->pDeskInfo->szDesktopName);
                RtlCopyMemory(Cursor, DesktopName.Buffer, DesktopName.Length);
                Cursor += DesktopName.Length;
                RtlCopyMemory(Cursor, &NullWchar, sizeof(WCHAR));
                Cursor += sizeof(WCHAR);
            }
            ASSERT(Cursor == (PCHAR)Snapshot + ReturnLength);
        }
    }

    UserLeave();

    if (NULL != pRequiredSize)
    {
        Status = MmCopyToCaller(pRequiredSize, &ReturnLength, sizeof(ULONG));
        if (! NT_SUCCESS(Status))
        {
            if (Snapshot != NULL)
                ExFreePoolWithTag(Snapshot, TAG_WINSTA);
            ObDereferenceObject(WindowStation);
            return STATUS_BUFFER_TOO_SMALL;
        }
    }

    /*
     * Check if the supplied buffer is large enough.
     */
    if (dwSize < ReturnLength)
    {
        ObDereferenceObject(WindowStation);
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (Snapshot == NULL)
    {
        ObDereferenceObject(WindowStation);
        return STATUS_NO_MEMORY;
    }

    /*
     * Generate the resulting buffer contents.
     */
    Status = MmCopyToCaller(lpBuffer, Snapshot, ReturnLength);
    ExFreePoolWithTag(Snapshot, TAG_WINSTA);

    /*
     * Clean up and return
     */
    ObDereferenceObject(WindowStation);
    return Status;
}

/*
 * NtUserBuildNameList
 *
 * Function used for enumeration of desktops or window stations.
 *
 * Parameters
 *    hWinSta
 *       For enumeration of window stations this parameter must be set to
 *       zero. Otherwise it's handle for window station.
 *
 *    dwSize
 *       Size of buffer passed by caller.
 *
 *    lpBuffer
 *       Buffer passed by caller. If the function succeeds, the buffer is
 *       filled with window station/desktop count (in first DWORD) and
 *       NULL-terminated window station/desktop names.
 *
 *    pRequiredSize
 *       If the function succeeds, this is the number of bytes copied.
 *       Otherwise it's size of buffer needed for function to succeed.
 *
 * Status
 *    @implemented
 */
NTSTATUS APIENTRY
NtUserBuildNameList(
    HWINSTA hWindowStation,
    ULONG dwSize,
    PVOID lpBuffer,
    PULONG pRequiredSize)
{
    /* The WindowStation name list and desktop name list are build in completely
       different ways. Call the appropriate function */
    return NULL == hWindowStation ? BuildWindowStationNameList(dwSize, lpBuffer, pRequiredSize) :
           BuildDesktopNameList(hWindowStation, dwSize, lpBuffer, pRequiredSize);
}

/*
 * @implemented
 */
BOOL APIENTRY
NtUserSetLogonNotifyWindow(HWND hWnd)
{
    BOOL Ret = FALSE;

    UserEnterExclusive();

    if (!IntIsWindow(hWnd))
        goto Leave;

    if (gpidLogon != PsGetCurrentProcessId())
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Leave;
    }

    hwndSAS = hWnd;
    Ret = TRUE;

Leave:
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserLockWorkStation(VOID)
{
    BOOL ret;
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PDESKTOP pdeskActive;

    UserEnterExclusive();

    pdeskActive = IntGetActiveDesktop();

    /* The caller is on the desktop that has the input, or a screen saver runs on its own desktop (which has
     * the input) and the caller is on the same window station: Windows locks in both cases. The empty screen
     * saver (a secure setting without a saver file: winlogon shows the screen saver desktop and no process
     * runs on it) is the same case; Windows runs no saver then, and LockWorkStation locks (measured: TRUE) */
    if (pti->rpdesk == pdeskActive ||
        (pdeskActive != NULL && ppiScrnSaver != NULL && ppiScrnSaver->rpdeskStartup == pdeskActive &&
         pti->rpdesk != NULL && pti->rpdesk->rpwinstaParent == pdeskActive->rpwinstaParent) ||
        (pdeskActive != NULL && pdeskActive->pDeskInfo != NULL &&
         _wcsicmp(pdeskActive->pDeskInfo->szDesktopName, L"Screen-Saver") == 0 &&
         pti->rpdesk != NULL && pti->rpdesk->rpwinstaParent == pdeskActive->rpwinstaParent))
    {
        ret = UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_LOCK_WORKSTATION, 0);
    }
    else
    {
        ret = FALSE;
    }

    UserLeave();

    return ret;
}

BOOL
NTAPI
NtUserSetWindowStationUser(
    IN HWINSTA hWindowStation,
    IN PLUID pluid,
    IN PSID psid OPTIONAL,
    IN DWORD size)
{
    BOOL Ret = FALSE;
    NTSTATUS Status;
    PWINSTATION_OBJECT WindowStation = NULL;
    LUID luidUser;

    UserEnterExclusive();

    if (gpidLogon != PsGetCurrentProcessId())
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Leave;
    }

    /* Validate the window station */
    Status = IntValidateWindowStationHandle(hWindowStation,
                                            UserMode,
                                            0,
                                            &WindowStation,
                                            NULL);
    if (!NT_SUCCESS(Status))
    {
        goto Leave;
    }

    /* Capture the user LUID */
    _SEH2_TRY
    {
        ProbeForRead(pluid, sizeof(LUID), 1);
        luidUser = *pluid;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        _SEH2_YIELD(goto Leave);
    }
    _SEH2_END;

    /* Reset the window station user LUID */
    RtlZeroMemory(&WindowStation->luidUser, sizeof(LUID));

    /* Reset the window station user SID */
    if (WindowStation->psidUser)
    {
        ExFreePoolWithTag(WindowStation->psidUser, USERTAG_SECURITY);
        WindowStation->psidUser = NULL;
    }

    /* Copy the new user SID if one has been provided */
    if (psid)
    {
        WindowStation->psidUser = ExAllocatePoolWithTag(PagedPool, size, USERTAG_SECURITY);
        if (WindowStation->psidUser == NULL)
        {
            EngSetLastError(ERROR_OUTOFMEMORY);
            goto Leave;
        }

        Status = STATUS_SUCCESS;
        _SEH2_TRY
        {
            ProbeForRead(psid, size, 1);
            RtlCopyMemory(WindowStation->psidUser, psid, size);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
        {
            ExFreePoolWithTag(WindowStation->psidUser, USERTAG_SECURITY);
            WindowStation->psidUser = NULL;
            goto Leave;
        }
    }

    /* Copy the new user LUID */
    WindowStation->luidUser = luidUser;

    Ret = TRUE;

Leave:
    if (WindowStation)
        ObDereferenceObject(WindowStation);

    UserLeave();
    return Ret;
}

/* EOF */
