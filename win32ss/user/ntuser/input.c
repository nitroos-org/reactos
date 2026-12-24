/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          General input functions
 * FILE:             win32ss/user/ntuser/input.c
 * PROGRAMERS:       Casper S. Hornstrup (chorns@users.sourceforge.net)
 *                   Rafal Harabien (rafalh@reactos.org)
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserInput);

/* LastRITEventTickCount update cycle has been adjusted from 60s to 1s since NT6 */
#if (NTDDI_VERSION < NTDDI_VISTA)
#define LAST_RIT_EVENT_UPDATE_INTERVAL 60000UL
#else
#define LAST_RIT_EVENT_UPDATE_INTERVAL 1000UL
#endif

static
VOID NTAPI
RITReadApc(
    _In_ PVOID ApcContext,
    _In_ PIO_STATUS_BLOCK IoStatusBlock,
    _In_ ULONG Reserved);

/* GLOBALS *******************************************************************/

PTHREADINFO ptiRawInput;
PKTIMER MasterTimer = NULL;
PATTACHINFO gpai = NULL;
INT paiCount = 0;
LONG gKeyboardFlags;
PKEVENT gKeyboardUpdatesEvent;
PINPUT_DEVICE_INFO gpInputDeviceInfo = NULL;
static LONG gRawDeviceSerial = 0;
PERESOURCE gpDeviceInfoListMutex = NULL;

static DWORD gNumberOfKeyboards = 0;
static DWORD LastInputTick = 0;
static PKEVENT gDeviceListChangedEvent;

/* FUNCTIONS *****************************************************************/

/*
 * IntLastInputTick
 *
 * Updates or gets last input tick count
 */
static DWORD FASTCALL
IntLastInputTick(BOOL bUpdate)
{
    if (bUpdate)
    {
        LastInputTick = EngGetTickCount32();
        if (gpsi)
        {
            gpsi->dwLastRITEventTickCount = LastInputTick;
            if (gpsi->dwLastRITEventTickCount - gpsi->dwLastSystemRITEventTickCountUpdate >
                LAST_RIT_EVENT_UPDATE_INTERVAL)
            {
                SharedUserData->LastSystemRITEventTickCount = LastInputTick;
                gpsi->dwLastSystemRITEventTickCountUpdate = LastInputTick;
            }
        }
    }
    return LastInputTick;
}

/*
 * DoTheScreenSaver
 *
 * Check if screensaver should be started and sends message to SAS window
 */
VOID FASTCALL
DoTheScreenSaver(VOID)
{
    DWORD Test, TO;

    if (gspv.bScrSaverActive && gspv.iScrSaverTimeout > 0) // Zero means Off.
    {
        Test = EngGetTickCount32();
        Test = Test - LastInputTick;
        TO = 1000 * gspv.iScrSaverTimeout;
        if (Test > TO)
        {
            TRACE("Screensaver Message Start! Tick %lu Timeout %d \n", Test, gspv.iScrSaverTimeout);

            if (ppiScrnSaver) // We are or we are not the screensaver, prevent reentry...
            {
                if (!(ppiScrnSaver->W32PF_flags & W32PF_IDLESCREENSAVER))
                {
                    ppiScrnSaver->W32PF_flags |= W32PF_IDLESCREENSAVER;
                    ERR("Screensaver is Idle\n");
                }
            }
            else
            {
                PUSER_MESSAGE_QUEUE ForegroundQueue = IntGetFocusMessageQueue();
                if (ForegroundQueue && ForegroundQueue->spwndActive)
                    UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_START_SCREENSAVE, 1); // lParam 1 == Secure
                else
                    UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_START_SCREENSAVE, 0);
            }
        }
    }
}

/*
 * CreateInputDevice
 *
 * Create input device structure
 *
 */
static
PINPUT_DEVICE_INFO
CreateInputDevice(
    _In_ UCHAR DeviceType,
    _In_ PUNICODE_STRING DeviceName)
{
    PINPUT_DEVICE_INFO DeviceInfo;

    DeviceInfo = ExAllocatePoolWithTag(PagedPool, sizeof(*DeviceInfo) + DeviceName->Length + sizeof(UNICODE_NULL), USERTAG_PNP);
    if (!DeviceInfo)
    {
        ERR("Failed to allocate memory for INPUT_DEVICE_INFO\n");
        return NULL;
    }

    RtlZeroMemory(DeviceInfo, sizeof(*DeviceInfo));
    DeviceInfo->DeviceType = DeviceType;
    DeviceInfo->hRawDevice = UlongToHandle(0x10000 | ((InterlockedIncrement(&gRawDeviceSerial) & 0x3FFF) << 2) | 3);
    DeviceInfo->DeviceName.Buffer = (PWCH)(DeviceInfo + 1);
    DeviceInfo->DeviceName.MaximumLength = DeviceName->Length + sizeof(UNICODE_NULL);
    RtlCopyUnicodeString(&DeviceInfo->DeviceName, DeviceName);

    AcquireDeviceInfoListMutex();
    DeviceInfo->pNextDeviceInfo = gpInputDeviceInfo;
    gpInputDeviceInfo = DeviceInfo;
    ReleaseDeviceInfoListMutex();

    KeSetEvent(gDeviceListChangedEvent, EVENT_INCREMENT, FALSE);
    return DeviceInfo;
}

/*
 * OpenInputDevice
 *
 * Opens input device for asynchronous access
 */
static
NTSTATUS NTAPI
OpenInputDevice(
    _In_ PINPUT_DEVICE_INFO DeviceInfo)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;
    IO_STATUS_BLOCK Iosb;

    InitializeObjectAttributes(&ObjectAttributes,
                               &DeviceInfo->DeviceName,
                               OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    Status = ZwOpenFile(&DeviceInfo->Handle,
                        FILE_ALL_ACCESS,
                        &ObjectAttributes,
                        &Iosb,
                        0,
                        0);
    if (!NT_SUCCESS(Status))
    {
        ERR("ZwOpenFile('%wZ') failed with status 0x%08x\n", &DeviceInfo->DeviceName, Status);
        return Status;
    }

    if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
    {
        Status = ZwDeviceIoControlFile(DeviceInfo->Handle,
                                       NULL,
                                       NULL,
                                       NULL,
                                       &DeviceInfo->Iosb,
                                       IOCTL_KEYBOARD_QUERY_ATTRIBUTES,
                                       NULL, 0,
                                       &DeviceInfo->Keyboard.Attributes,
                                       sizeof(DeviceInfo->Keyboard.Attributes));
        if (!NT_SUCCESS(Status))
        {
            ERR("ZwDeviceIoControlFile('%wZ', IOCTL_KEYBOARD_QUERY_ATTRIBUTES) failed with status 0x%08x\n", &DeviceInfo->DeviceName, Status);
        }
        UserInitKeyboard(DeviceInfo->Handle);
        InterlockedOr(&gKeyboardFlags, KBD_UPDATE_LEDS | KBD_UPDATE_TYPEMATIC);
        KeSetEvent(gKeyboardUpdatesEvent, IO_NO_INCREMENT, FALSE);
    }
    else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
    {
        Status = ZwDeviceIoControlFile(DeviceInfo->Handle,
                                       NULL,
                                       NULL,
                                       NULL,
                                       &DeviceInfo->Iosb,
                                       IOCTL_MOUSE_QUERY_ATTRIBUTES,
                                       NULL, 0,
                                       &DeviceInfo->Mouse.Attributes,
                                       sizeof(DeviceInfo->Mouse.Attributes));
        if (!NT_SUCCESS(Status))
        {
            ERR("ZwDeviceIoControlFile('%wZ', IOCTL_MOUSE_QUERY_ATTRIBUTES) failed with status 0x%08x\n", &DeviceInfo->DeviceName, Status);
        }
    }

    return STATUS_SUCCESS;
}

static
VOID
CloseInputDevice(
    _In_ PINPUT_DEVICE_INFO DeviceInfo)
{
    ASSERT(DeviceInfo->Handle);
    (void)ZwCancelIoFile(DeviceInfo->Handle, &DeviceInfo->Iosb);
    ObCloseHandle(DeviceInfo->Handle, KernelMode);
}

static
VOID
StartReadInputDevice(
    _In_ PINPUT_DEVICE_INFO DeviceInfo)
{
    PVOID Buffer;
    SIZE_T BufferSize;
    LARGE_INTEGER ByteOffset;

    ByteOffset.QuadPart = (LONGLONG)0;

    if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
    {
        Buffer = &DeviceInfo->Keyboard.Data,
        BufferSize = sizeof(DeviceInfo->Keyboard.Data);
    }
    else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
    {
        Buffer = &DeviceInfo->Mouse.Data,
        BufferSize = sizeof(DeviceInfo->Mouse.Data);
    }
    else
        return;

    /* Closed (at shutdown): no new read; the device info may be freed once no completion routine is left to run */
    if (!DeviceInfo->Handle)
        return;

    DeviceInfo->Status = ZwReadFile(
        DeviceInfo->Handle,
        NULL,
        RITReadApc,
        DeviceInfo,
        &DeviceInfo->Iosb,
        Buffer,
        BufferSize,
        &ByteOffset,
        NULL);
    /* Unless the request failed at once, its completion queues RITReadApc to this thread, also when it is cancelled */
    DeviceInfo->ReadPending = !NT_ERROR(DeviceInfo->Status);
}

static
VOID NTAPI
RITReadApc(
    _In_ PVOID ApcContext,
    _In_ PIO_STATUS_BLOCK IoStatusBlock,
    _In_ ULONG Reserved)
{
    PINPUT_DEVICE_INFO DeviceInfo = ApcContext;

    DeviceInfo->ReadPending = FALSE;

    if (DeviceInfo->Handle && NT_SUCCESS(IoStatusBlock->Status))
    {
        if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
        {
            TRACE("KeyboardEvent: %s %04x\n",
                  (DeviceInfo->Keyboard.Data.Flags & KEY_BREAK) ? "up" : "down",
                  DeviceInfo->Keyboard.Data.MakeCode);

            /* Set LastInputTick */
            IntLastInputTick(TRUE);

            /* Process data */
            UserEnterExclusive();
            UserProcessKeyboardInput(DeviceInfo, &DeviceInfo->Keyboard.Data);
            UserLeave();
        }
        else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
        {
            TRACE("MouseEvent\n");

            /* Set LastInputTick */
            IntLastInputTick(TRUE);

            /* Process data */
            UserEnterExclusive();
            UserProcessMouseInput(DeviceInfo, &DeviceInfo->Mouse.Data);
            UserLeave();
        }
    }

    StartReadInputDevice(DeviceInfo);
}

static
VOID
ProcessDeviceChanges(
    VOID)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    NTSTATUS Status;
    DWORD PreviousNumberOfKeyboards = gNumberOfKeyboards;
    DWORD NumberOfKeyboards = 0;
    DWORD NumberOfMice = 0;
    DWORD MaxNumberOfButtons = 0;
    BOOL HasMouseWheel = FALSE;
#if (_WIN32_WINNT >= 0x0600)
    BOOL HasHorizontalMouseWheel = FALSE;
#endif
    DWORD MaxFunctionKeys = 0;

    AcquireDeviceInfoListMutex();
    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
    {
        /* A session without the console reads no keyboard or mouse */
        if (!DeviceInfo->Handle && !gbHeadlessSession)
        {
            Status = OpenInputDevice(DeviceInfo);
            if (NT_SUCCESS(Status))
            {
                if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
                {
                    TRACE("Keyboard connected!\n");
                }
                else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
                {
                    TRACE("Mouse connected!\n");
                }
                StartReadInputDevice(DeviceInfo);
            }
        }

        if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
        {
            NumberOfKeyboards++;

            if (DeviceInfo->Keyboard.Attributes.KeyboardIdentifier.Type == 4 /* Enhanced 101- or 102-key keyboard */ ||
                DeviceInfo->Keyboard.Attributes.KeyboardIdentifier.Type == 7 /* Japanese keyboard */ ||
                DeviceInfo->Keyboard.Attributes.KeyboardIdentifier.Type == 8 /* Korean keyboard */)
            {
                DWORD FunctionKeys = DeviceInfo->Keyboard.Attributes.NumberOfFunctionKeys;
                /* Keep current keyboard description */
                gKeyboardInfo = DeviceInfo->Keyboard.Attributes;
                if (FunctionKeys > MaxFunctionKeys)
                    MaxFunctionKeys = FunctionKeys;
            }
        }
        else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
        {
            DWORD MouseIdentifier = DeviceInfo->Mouse.Attributes.MouseIdentifier & ~HORIZONTAL_WHEEL_PRESENT;
            DWORD NumberOfButtons = DeviceInfo->Mouse.Attributes.NumberOfButtons;

            NumberOfMice++;
            if (NumberOfButtons > MaxNumberOfButtons)
                MaxNumberOfButtons = NumberOfButtons;
            HasMouseWheel |= MouseIdentifier == WHEELMOUSE_I8042_HARDWARE
                          || MouseIdentifier == WHEELMOUSE_SERIAL_HARDWARE
                          || MouseIdentifier == WHEELMOUSE_HID_HARDWARE;
#if (_WIN32_WINNT >= 0x0600)
            HasHorizontalMouseWheel |= DeviceInfo->Mouse.Attributes.MouseIdentifier & HORIZONTAL_WHEEL_PRESENT;
#endif
        }
    }
    ReleaseDeviceInfoListMutex();

    /* Update metrics */
    gpsi->aiSysMet[SM_MOUSEPRESENT] = NumberOfMice > 0 ? 1 : 0;
    gpsi->aiSysMet[SM_CMOUSEBUTTONS] = MaxNumberOfButtons;
    gpsi->aiSysMet[SM_MOUSEWHEELPRESENT] = HasMouseWheel ? 1 : 0;
#if (_WIN32_WINNT >= 0x0600)
    gpsi->aiSysMet[SM_MOUSEHORIZONTALWHEELPRESENT] = HasHorizontalMouseWheel ? 1 : 0;
#endif
    /* FIXME: show/hide cursor depending of mouse presence */
    TRACE("Mouse present %u, buttons %u, wheel %u\n",
          gpsi->aiSysMet[SM_MOUSEPRESENT],
          gpsi->aiSysMet[SM_CMOUSEBUTTONS],
          gpsi->aiSysMet[SM_MOUSEWHEELPRESENT]);

    /* A session without the console opens no keyboard: no system hotkeys there */
    if (PreviousNumberOfKeyboards == 0 && NumberOfKeyboards > 0 && !gbHeadlessSession)
    {
        UserEnterExclusive();
        // Register the Window hotkey.
        UserRegisterHotKey(PWND_BOTTOM, IDHK_WINKEY, MOD_WIN, 0);
        // Register the Window Snap hotkey.
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_LEFT, MOD_WIN, VK_LEFT);
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_RIGHT, MOD_WIN, VK_RIGHT);
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_UP, MOD_WIN, VK_UP);
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_DOWN, MOD_WIN, VK_DOWN);
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_VMAX, MOD_WIN | MOD_SHIFT, VK_UP);
        // Register the debug hotkeys.
        SetDebugHotKeys();
        UserLeave();
    }
    else if (PreviousNumberOfKeyboards > 0 && NumberOfKeyboards == 0)
    {
        UserEnterExclusive();
        // Unregister the Window hotkey.
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_WINKEY);
        // Unregister the Window Snap hotkey.
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_LEFT);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_RIGHT);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_UP);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_DOWN);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_VMAX);
        // Unregister the debug hotkeys.
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_F12);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SHIFTF12);
        UserLeave();
    }
    gNumberOfKeyboards = NumberOfKeyboards;
    gKeyboardInfo.NumberOfFunctionKeys = MaxFunctionKeys;
    TRACE("Keyboard type %u, subtype %u and number of func keys %u\n",
          gKeyboardInfo.KeyboardIdentifier.Type,
          gKeyboardInfo.KeyboardIdentifier.Subtype,
          gKeyboardInfo.NumberOfFunctionKeys);
}

static
VOID
ProcessKeyboardUpdates(
    VOID)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    KEYBOARD_TYPEMATIC_PARAMETERS GlobalTypematic, LocalTypematic;
    IO_STATUS_BLOCK Iosb;
    DWORD Updates;

    Updates = InterlockedExchange(&gKeyboardFlags, 0);
    if (!Updates)
        return;

    RtlZeroMemory(&LocalTypematic, sizeof(LocalTypematic));
    RtlZeroMemory(&GlobalTypematic, sizeof(GlobalTypematic));
    /* The settings are the indices of SPI_SETKEYBOARDSPEED (0..31: about 2.5 to 30 repeats per
     * second) and SPI_SETKEYBOARDDELAY (0..3: 250 to 1000 ms); the keyboard drivers take repeats
     * per second and milliseconds. */
    GlobalTypematic.Rate = (USHORT)(2 + (min(gspv.dwKbdSpeed, 31) * 28 + 15) / 31);
    GlobalTypematic.Delay = (USHORT)(250 * (max(min(gspv.iKbdDelay, 3), 0) + 1));

    AcquireDeviceInfoListMutex();
    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
    {
        if (!DeviceInfo->Handle || DeviceInfo->DeviceType != RIM_TYPEKEYBOARD)
            continue;

        if (Updates & KBD_UPDATE_LEDS)
        {
            /* Update the lights on the hardware */
            ZwDeviceIoControlFile(DeviceInfo->Handle,
                                  NULL,
                                  NULL,
                                  NULL,
                                  &Iosb,
                                  IOCTL_KEYBOARD_SET_INDICATORS,
                                  &gIndicators, sizeof(gIndicators),
                                  NULL, 0);
        }

        if (Updates & KBD_UPDATE_TYPEMATIC)
        {
            /* Update typematic */
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
            LocalTypematic.Rate = CLAMP(GlobalTypematic.Rate,
                                        DeviceInfo->Keyboard.Attributes.KeyRepeatMinimum.Rate,
                                        DeviceInfo->Keyboard.Attributes.KeyRepeatMaximum.Rate);
            LocalTypematic.Delay = CLAMP(GlobalTypematic.Delay,
                                         DeviceInfo->Keyboard.Attributes.KeyRepeatMinimum.Delay,
                                         DeviceInfo->Keyboard.Attributes.KeyRepeatMaximum.Delay);
            ZwDeviceIoControlFile(DeviceInfo->Handle,
                                  NULL,
                                  NULL,
                                  NULL,
                                  &Iosb,
                                  IOCTL_KEYBOARD_SET_TYPEMATIC,
                                  &LocalTypematic, sizeof(LocalTypematic),
                                  NULL, 0);
        }
    }
    ReleaseDeviceInfoListMutex();
}

/*
 * RawInputThreadMain
 *
 * Reads data from input devices and supports win32 timers
 */
VOID NTAPI
RawInputThreadMain(VOID)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    NTSTATUS Status;
    //LARGE_INTEGER WaitTimeout;
    PVOID WaitObjects[7], pSignaledObject = NULL;
    ULONG cWaitObjects;
    KWAIT_BLOCK WaitBlockArray[RTL_NUMBER_OF(WaitObjects)];
    PVOID ShutdownEvent;
    HWINSTA hWinSta;
    PINPUT_DEVICE_INFO Mouse;
    PINPUT_DEVICE_INFO Keyboard;
    BOOLEAN bTerminating = FALSE;
    UNICODE_STRING LegacyMouseName = RTL_CONSTANT_STRING(L"\\Device\\PointerClass0");
    UNICODE_STRING LegacyKeyboardName = RTL_CONSTANT_STRING(L"\\Device\\KeyboardClass0");

    gDeviceListChangedEvent = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gDeviceListChangedEvent), USERTAG_PNP);
    ASSERT(gDeviceListChangedEvent);
    KeInitializeEvent(gDeviceListChangedEvent, SynchronizationEvent, FALSE);

    gKeyboardUpdatesEvent = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gKeyboardUpdatesEvent), USERTAG_PNP);
    ASSERT(gKeyboardUpdatesEvent);
    KeInitializeEvent(gKeyboardUpdatesEvent, SynchronizationEvent, FALSE);

    //WaitTimeout.QuadPart = (LONGLONG)(-10000000);

    ptiRawInput = GetW32ThreadInfo();
    ptiRawInput->TIF_flags |= TIF_SYSTEMTHREAD;
    ptiRawInput->pClientInfo->dwTIFlags = ptiRawInput->TIF_flags;

    TRACE("Raw Input Thread %p\n", ptiRawInput);

    KeSetPriorityThread(&PsGetCurrentThread()->Tcb,
                        LOW_REALTIME_PRIORITY + 3);

    Status = ObOpenObjectByPointer(InputWindowStation,
                                   0,
                                   NULL,
                                   MAXIMUM_ALLOWED,
                                   ExWindowStationObjectType,
                                   UserMode,
                                   (PHANDLE)&hWinSta);
    if (NT_SUCCESS(Status))
    {
        UserSetProcessWindowStation(hWinSta);
    }
    else
    {
        ASSERT(FALSE);
        /* Failed to open the interactive winsta! What now? */
    }

    gpDeviceInfoListMutex = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gpDeviceInfoListMutex), USERTAG_SYSTEM);
    ASSERT(gpDeviceInfoListMutex);
    Status = ExInitializeResourceLite(gpDeviceInfoListMutex);
    ASSERT(NT_SUCCESS(Status));

    Mouse = CreateInputDevice(RIM_TYPEMOUSE, &LegacyMouseName);
    ASSERT(Mouse);
    Keyboard = CreateInputDevice(RIM_TYPEKEYBOARD, &LegacyKeyboardName);
    ASSERT(Keyboard);

    UserEnterExclusive();
    StartTheTimers();
    UserLeave();

    PoRequestShutdownEvent(&ShutdownEvent);
    for (;;)
    {
        /* Reset WaitHandles array */
        WaitObjects[0] = ShutdownEvent;
        WaitObjects[1] = MasterTimer;
        WaitObjects[2] = gDeviceListChangedEvent;
        WaitObjects[3] = gKeyboardUpdatesEvent;
        cWaitObjects = 4;
        /* Redirected windows (redir.c): presents of DCs that stay in use */
        if (gRedirTimer)
        {
            WaitObjects[cWaitObjects++] = gRedirTimer;
            /* The tail of a burst of scrolls (redir.c) */
            if (gRedirTailTimer)
                WaitObjects[cWaitObjects++] = gRedirTailTimer;
        }
        /* Display drivers that batch their copies to the screen (pdevobj.c) */
        if (gDisplaySyncTimer)
            WaitObjects[cWaitObjects++] = gDisplaySyncTimer;

        Status = KeWaitForMultipleObjects(cWaitObjects,
                                          WaitObjects,
                                          WaitAny,
                                          UserRequest,
                                          KernelMode,
                                          TRUE,
                                          NULL,//&WaitTimeout,
                                          WaitBlockArray);

        /*
         * This thread runs in CSRSS and never returns to user mode, where the
         * exit APC of a terminated thread runs. Termination alerts it (the
         * kernel-mode alertable wait returns STATUS_ALERTED): leave then, or the
         * process never exits. That is how the CSRSS of a session other than 0
         * ends with its session; session 0's is a critical process.
         */
        if (PsIsThreadTerminating(PsGetCurrentThread()))
        {
            bTerminating = TRUE;
            break;
        }

        if ((Status >= STATUS_WAIT_0) &&
            (Status < (STATUS_WAIT_0 + cWaitObjects)))
        {
            /* Some device has finished reading */
            pSignaledObject = WaitObjects[Status - STATUS_WAIT_0];

            if (pSignaledObject == gDeviceListChangedEvent)
            {
                ProcessDeviceChanges();
            }
            else if (pSignaledObject == gKeyboardUpdatesEvent)
            {
                ProcessKeyboardUpdates();
            }
            else if (pSignaledObject == MasterTimer)
            {
                ProcessTimers();
            }
            else if (gRedirTimer && pSignaledObject == gRedirTimer)
            {
                UserRedirPresentPending();
            }
            else if (gRedirTailTimer && pSignaledObject == gRedirTailTimer)
            {
                UserRedirPresentTail();
            }
            else if (gDisplaySyncTimer && pSignaledObject == gDisplaySyncTimer)
            {
                PDEVOBJ_vDisplaySyncTimer();
            }
            else if (pSignaledObject == ShutdownEvent)
            {
                break;
            }
            else ASSERT(FALSE);
        }
    }

    /*
     * Termination: the other processes of the session may still use the device
     * list and its lock (raw input calls), and the timers still point to
     * MasterTimer. Leave them allocated (the session is ending), only close the
     * devices this thread opened.
     */
    if (bTerminating)
    {
        AcquireDeviceInfoListMutex();
        for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
        {
            if (DeviceInfo->Handle)
            {
                CloseInputDevice(DeviceInfo);
                DeviceInfo->Handle = NULL;
            }
        }
        ReleaseDeviceInfoListMutex();
        TRACE("Raw Input Thread Exit (thread terminated)\n");
        return;
    }

    /*
     * Close every device first.  A cancelled read completes with its routine (RITReadApc) queued to this thread, and that
     * runs as soon as the device list lock is released (the lock holds back kernel APCs): the device infos must still exist
     * then.  Their handles are NULL from here on, so the routine starts no new read.
     */
    AcquireDeviceInfoListMutex();
    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
    {
        /* A device is not opened in a session without the console */
        if (DeviceInfo->Handle)
        {
            CloseInputDevice(DeviceInfo);
            DeviceInfo->Handle = NULL;
        }
    }
    ReleaseDeviceInfoListMutex();

    /*
     * The completion routines run now; wait (at most 2 s) for one that comes late.  Only this thread changes the list and
     * the ReadPending flags, so they are read without the lock, which would hold the routines back.
     */
    {
        LARGE_INTEGER Delay;
        ULONG Waits;
        BOOLEAN Pending = TRUE;

        Delay.QuadPart = -10 * 1000 * 10;
        for (Waits = 0; Pending && Waits < 200; Waits++)
        {
            Pending = FALSE;
            for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
                Pending = Pending || DeviceInfo->ReadPending;
            if (Pending)
                KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        }
    }

    AcquireDeviceInfoListMutex();
    while (gpInputDeviceInfo)
    {
        DeviceInfo = gpInputDeviceInfo;
        gpInputDeviceInfo = DeviceInfo->pNextDeviceInfo;
        /* A read whose completion routine has still not run keeps its device info (the system is going down) */
        if (DeviceInfo->ReadPending)
            ERR("Raw Input Thread: a read of '%wZ' has not completed, its device info is not freed\n", &DeviceInfo->DeviceName);
        else
            ExFreePoolWithTag(DeviceInfo, USERTAG_PNP);
    }
    gpInputDeviceInfo = NULL;
    ReleaseDeviceInfoListMutex();

    ExDeleteResourceLite(gpDeviceInfoListMutex);
    ExFreePoolWithTag(gpDeviceInfoListMutex, USERTAG_SYSTEM);
    ExFreePoolWithTag(gDeviceListChangedEvent, USERTAG_PNP);
    ExFreePoolWithTag(gKeyboardUpdatesEvent, USERTAG_PNP);

    ERR("Raw Input Thread Exit!\n");
}

/*
 * InitInputImpl
 *
 * Inits input implementation
 */
CODE_SEG("INIT")
NTSTATUS
NTAPI
InitInputImpl(VOID)
{
    MasterTimer = ExAllocatePoolWithTag(NonPagedPool, sizeof(KTIMER), USERTAG_SYSTEM);
    if (!MasterTimer)
    {
        ERR("Failed to allocate memory\n");
        ASSERT(FALSE);
        return STATUS_UNSUCCESSFUL;
    }
    KeInitializeTimer(MasterTimer);

    return STATUS_SUCCESS;
}

BOOL FASTCALL
IntBlockInput(PTHREADINFO pti, BOOL BlockIt)
{
    PTHREADINFO OldBlock;
    ASSERT(pti);

    if(!pti->rpdesk || ((pti->TIF_flags & TIF_INCLEANUP) && BlockIt))
    {
        /*
         * Fail blocking if exiting the thread
         */

        return FALSE;
    }

    /*
     * FIXME: Check access rights of the window station
     *        e.g. services running in the service window station cannot block input
     */
    if(!ThreadHasInputAccess(pti) ||
       !IntIsActiveDesktop(pti->rpdesk))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    ASSERT(pti->rpdesk);
    OldBlock = pti->rpdesk->BlockInputThread;
    if(OldBlock)
    {
        if(OldBlock != pti)
        {
            EngSetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }
        pti->rpdesk->BlockInputThread = (BlockIt ? pti : NULL);
        return OldBlock == NULL;
    }

    pti->rpdesk->BlockInputThread = (BlockIt ? pti : NULL);
    return OldBlock == NULL;
}

BOOL
APIENTRY
NtUserBlockInput(
    BOOL BlockIt)
{
    BOOL ret;

    TRACE("Enter NtUserBlockInput\n");
    UserEnterExclusive();

    ret = IntBlockInput(PsGetCurrentThreadWin32Thread(), BlockIt);

    UserLeave();
    TRACE("Leave NtUserBlockInput, ret=%i\n", ret);

    return ret;
}

BOOL
FASTCALL
IsRemoveAttachThread(PTHREADINFO pti)
{
    NTSTATUS Status;
    PATTACHINFO pai;
    BOOL Ret = TRUE;
    PTHREADINFO ptiFrom = NULL, ptiTo = NULL;

    do
    {
       if (!gpai) return TRUE;

       pai = gpai; // Bottom of the list.

       do
       {
          if (pai->pti2 == pti)
          {
             ptiFrom = pai->pti1;
             ptiTo = pti;
             break;
          }
          if (pai->pti1 == pti)
          {
             ptiFrom = pti;
             ptiTo = pai->pti2;
             break;
          }
          pai = pai->paiNext;

       } while (pai);

       if (!pai && !ptiFrom && !ptiTo) break;

       /* The thread is going away: all attaches of the pair end with it */
       if (pai) pai->cAttach = 1;

       Status = UserAttachThreadInput(ptiFrom, ptiTo, FALSE);
       if (!NT_SUCCESS(Status))
       {
          /* The detach was refused (the other thread is dying too, or is on another desktop now).
             The entry must still go: it names this thread, which is about to be freed, and the next
             IsRemoveAttachThread of the other thread would read the freed THREADINFO. */
          PATTACHINFO *ppai;

          Ret = FALSE;
          for (ppai = &gpai; *ppai; ppai = &(*ppai)->paiNext)
          {
             if (*ppai == pai)
             {
                *ppai = pai->paiNext;
                ExFreePoolWithTag(pai, USERTAG_ATTACHINFO);
                paiCount--;
                Ret = TRUE; /* keep going with the other entries of this thread */
                break;
             }
          }
       }

    } while (Ret);

    return Ret;
}

/*
 * The window a queue keeps as a plain pointer, if it is a window of pti; NULL otherwise. A queue shared by
 * attached threads may only keep windows of the threads still on it: when a window is destroyed, only the
 * queue of its own thread is cleaned (co_UserDestroyWindow, co_UserFreeWindow).
 */
static PWND FASTCALL
IntQueueWindowOfThread(_In_opt_ PWND pWnd, _In_ PTHREADINFO pti)
{
    return (pWnd && pWnd->head.pti == pti) ? pWnd : NULL;
}

/* A live thread other than ptiLeaving that uses Queue. Threads share a queue only through attachments; the
   one that leaves can be a thread whose THREADINFO is being freed, long after it left its desktop and the
   attachment list: every thread of every process is looked at (a few hundred list nodes, only when a
   shared queue loses a thread) */
static PTHREADINFO FASTCALL
IntQueueOtherThread(_In_ PUSER_MESSAGE_QUEUE Queue, _In_ PTHREADINFO ptiLeaving)
{
    PPROCESSINFO ppi;
    PTHREADINFO pti, ptiEnding = NULL;

    for (ppi = gppiList; ppi; ppi = ppi->ppiNext)
    {
        for (pti = ppi->ptiList; pti; pti = pti->ptiSibling)
        {
            if (pti == ptiLeaving || pti->MessageQueue != Queue)
                continue;
            if (!(pti->TIF_flags & TIF_INCLEANUP))
                return pti;
            /* Still listed, so not freed; it hands the queue on in turn when it leaves it */
            ptiEnding = pti;
        }
    }
    return ptiEnding;
}

/* pti leaves Queue, which other threads keep (MsqDestroyMessageQueue: pti attaches elsewhere, or ends while
   still attached): Queue forgets the windows of pti, and pti as the thread that gets its keyboard and mouse
   input (ptiKeyboard / ptiMouse, the thread that created the queue): nothing else changes them, and pti's
   THREADINFO is freed when pti ends while Queue lives on */
VOID FASTCALL
IntQueueForgetThreadWindows(_In_ PUSER_MESSAGE_QUEUE Queue, _In_ PTHREADINFO pti)
{
    if (Queue->ptiKeyboard == pti || Queue->ptiMouse == pti)
    {
        PTHREADINFO ptiOther = IntQueueOtherThread(Queue, pti);

        if (Queue->ptiKeyboard == pti)
            Queue->ptiKeyboard = ptiOther;
        if (Queue->ptiMouse == pti)
            Queue->ptiMouse = ptiOther;
    }

    if (IntQueueWindowOfThread(Queue->spwndActive, pti))
        Queue->spwndActive = NULL;
    if (IntQueueWindowOfThread(Queue->spwndFocus, pti))
        Queue->spwndFocus = NULL;
    if (IntQueueWindowOfThread(Queue->spwndActivePrev, pti))
        Queue->spwndActivePrev = NULL;
    if (IntQueueWindowOfThread(Queue->spwndCapture, pti))
    {
        Queue->spwndCapture = NULL;
        Queue->QF_flags &= ~QF_CAPTURELOCKED;
    }
    if (Queue->CaretInfo.hWnd)
    {
        PWND pwndCaret = ValidateHwndNoErr(Queue->CaretInfo.hWnd);
        if (!pwndCaret || pwndCaret->head.pti == pti)
            RtlZeroMemory(&Queue->CaretInfo, sizeof(Queue->CaretInfo));
    }
}

/*
 * The threads that move together when the queue of pti changes. Threads share a queue only through attach
 * pairs (gpai), and a pair joins the whole groups its two threads belong to: when a thread is attached to
 * another thread's queue, the threads attached to it go along, and when a pair ends, the group falls apart
 * along the pairs that are left.
 *
 * A set of threads is a list with a hash table over it (one allocation), and a union-find over the list for
 * the groups: finding a group takes one pass over the pairs, whatever the number of threads.
 */
#define ATTACHSET_NONE  ((ULONG)-1)

typedef struct _ATTACHSET
{
    PTHREADINFO *pList;     /* the threads in the order they were found */
    ULONG *pParent;         /* union-find over pList */
    ULONG *pTmp;            /* the group of each entry */
    PTHREADINFO *pTab;      /* hash table over pList */
    ULONG *pIdx;            /* the index in pList of the thread in a slot of pTab */
    ULONG cList, cCap, cTab;
    PVOID pBlock;
} ATTACHSET, *PATTACHSET;

/* A set for at most cCap threads; FALSE without memory */
static BOOL FASTCALL
IntAttachSetCreate(_Out_ PATTACHSET Set, _In_ ULONG cCap)
{
    SIZE_T cb;
    PUCHAR p;

    RtlZeroMemory(Set, sizeof(*Set));
    Set->cCap = cCap;
    Set->cTab = 4;
    while (Set->cTab < 2 * cCap)
        Set->cTab <<= 1;
    cb = (SIZE_T)cCap * (sizeof(PTHREADINFO) + 2 * sizeof(ULONG)) +
         (SIZE_T)Set->cTab * (sizeof(PTHREADINFO) + sizeof(ULONG));
    Set->pBlock = ExAllocatePoolWithTag(PagedPool, cb, USERTAG_ATTACHINFO);
    if (!Set->pBlock)
        return FALSE;
    RtlZeroMemory(Set->pBlock, cb);
    p = Set->pBlock;
    Set->pList = (PTHREADINFO *)p;   p += (SIZE_T)cCap * sizeof(PTHREADINFO);
    Set->pTab = (PTHREADINFO *)p;    p += (SIZE_T)Set->cTab * sizeof(PTHREADINFO);
    Set->pParent = (ULONG *)p;       p += (SIZE_T)cCap * sizeof(ULONG);
    Set->pTmp = (ULONG *)p;          p += (SIZE_T)cCap * sizeof(ULONG);
    Set->pIdx = (ULONG *)p;
    return TRUE;
}

static VOID FASTCALL
IntAttachSetFree(_In_ PATTACHSET Set)
{
    if (Set->pBlock)
        ExFreePoolWithTag(Set->pBlock, USERTAG_ATTACHINFO);
    Set->pBlock = NULL;
}

static ULONG FASTCALL
IntAttachSetSlot(_In_ PATTACHSET Set, _In_ PTHREADINFO pti)
{
    ULONG i = (ULONG)(((ULONG_PTR)pti >> 4) * 2654435761u) & (Set->cTab - 1);

    while (Set->pTab[i] && Set->pTab[i] != pti)
        i = (i + 1) & (Set->cTab - 1);
    return i;
}

/* The index of pti in the set, ATTACHSET_NONE if it is not in it */
static ULONG FASTCALL
IntAttachSetFind(_In_ PATTACHSET Set, _In_opt_ PTHREADINFO pti)
{
    ULONG i;

    if (!pti)
        return ATTACHSET_NONE;
    i = IntAttachSetSlot(Set, pti);
    return Set->pTab[i] ? Set->pIdx[i] : ATTACHSET_NONE;
}

static BOOL FASTCALL
IntAttachSetHas(_In_ PATTACHSET Set, _In_opt_ PTHREADINFO pti)
{
    return IntAttachSetFind(Set, pti) != ATTACHSET_NONE;
}

/* pti is put into the set if it is not in it; its index, ATTACHSET_NONE if the set is full */
static ULONG FASTCALL
IntAttachSetAdd(_In_ PATTACHSET Set, _In_ PTHREADINFO pti)
{
    ULONG i = IntAttachSetSlot(Set, pti);

    if (Set->pTab[i])
        return Set->pIdx[i];
    if (Set->cList >= Set->cCap)
        return ATTACHSET_NONE;
    Set->pTab[i] = pti;
    Set->pIdx[i] = Set->cList;
    Set->pList[Set->cList] = pti;
    Set->pParent[Set->cList] = Set->cList;
    return Set->cList++;
}

static ULONG FASTCALL
IntAttachSetRoot(_In_ PATTACHSET Set, _In_ ULONG i)
{
    while (Set->pParent[i] != i)
    {
        Set->pParent[i] = Set->pParent[Set->pParent[i]];
        i = Set->pParent[i];
    }
    return i;
}

/* Does pti move with ptiFrom? (Set NULL: the group could not be listed, ptiFrom moves alone) */
static BOOL FASTCALL
IntAttachMoves(_In_opt_ PATTACHSET Set, _In_ PTHREADINFO ptiFrom, _In_ PTHREADINFO pti)
{
    return Set ? IntAttachSetHas(Set, pti) : (pti == ptiFrom);
}

/* pWnd if it is a window of a thread that moves with ptiFrom, NULL otherwise */
static PWND FASTCALL
IntAttachWindowOfMovers(_In_opt_ PWND pWnd, _In_opt_ PATTACHSET Set, _In_ PTHREADINFO ptiFrom)
{
    return (pWnd && IntAttachMoves(Set, ptiFrom, pWnd->head.pti)) ? pWnd : NULL;
}

/* ptiFirst (always the first entry) and every thread that is on its queue through attach pairs */
static BOOL FASTCALL
IntAttachGroupOfQueue(_Out_ PATTACHSET Set, _In_ PTHREADINFO ptiFirst)
{
    PATTACHINFO pai;

    if (!IntAttachSetCreate(Set, ptiFirst->MessageQueue->cThreads + 1))
        return FALSE;
    IntAttachSetAdd(Set, ptiFirst);
    for (pai = gpai; pai; pai = pai->paiNext)
    {
        if (pai->pti1->MessageQueue == ptiFirst->MessageQueue)
            IntAttachSetAdd(Set, pai->pti1);
        if (pai->pti2->MessageQueue == ptiFirst->MessageQueue)
            IntAttachSetAdd(Set, pai->pti2);
    }
    return TRUE;
}

/* ptiFirst (always the first entry) and every thread of its queue that is joined to it by the pairs of gpai,
   directly or through other threads. The pair (ptiFirst, ptiEnded) does not join: it is the one a detach is
   ending (counted more than once, it is still in gpai). *pbJoinsEnded: ptiEnded is among them. One pass over
   the pairs. FALSE without memory (or when the queue has more threads in pairs than it counts) */
static BOOL FASTCALL
IntAttachGroupConnected(_Out_ PATTACHSET Set, _In_ PTHREADINFO ptiFirst, _In_ PTHREADINFO ptiEnded,
                        _Out_ PBOOL pbJoinsEnded)
{
    PUSER_MESSAGE_QUEUE Queue = ptiFirst->MessageQueue;
    PATTACHINFO pai;
    ULONG i, iFirst, iEnded, rootFirst, c;

    if (!IntAttachSetCreate(Set, Queue->cThreads + 1))
        return FALSE;
    iFirst = IntAttachSetAdd(Set, ptiFirst);
    iEnded = IntAttachSetAdd(Set, ptiEnded);
    for (pai = gpai; pai; pai = pai->paiNext)
    {
        ULONG i1, i2, r1, r2;

        if (pai->pti1->MessageQueue != Queue || pai->pti2->MessageQueue != Queue)
            continue;
        if (pai->pti1 == ptiFirst && pai->pti2 == ptiEnded)
            continue;
        i1 = IntAttachSetAdd(Set, pai->pti1);
        i2 = IntAttachSetAdd(Set, pai->pti2);
        if (i1 == ATTACHSET_NONE || i2 == ATTACHSET_NONE)
        {
            IntAttachSetFree(Set);
            return FALSE;
        }
        r1 = IntAttachSetRoot(Set, i1);
        r2 = IntAttachSetRoot(Set, i2);
        if (r1 != r2)
            Set->pParent[r2] = r1;
    }
    rootFirst = IntAttachSetRoot(Set, iFirst);
    *pbJoinsEnded = (IntAttachSetRoot(Set, iEnded) == rootFirst);

    /* Only the threads of the group stay in the set (ptiFirst stays the first) */
    for (i = 0; i < Set->cList; i++)
        Set->pTmp[i] = (IntAttachSetRoot(Set, i) == rootFirst);
    RtlZeroMemory(Set->pTab, (SIZE_T)Set->cTab * sizeof(PTHREADINFO));
    for (i = 0, c = Set->cList, Set->cList = 0; i < c; i++)
    {
        if (Set->pTmp[i])
            IntAttachSetAdd(Set, Set->pList[i]);
    }
    return TRUE;
}

NTSTATUS FASTCALL
UserAttachThreadInput(PTHREADINFO ptiFrom, PTHREADINFO ptiTo, BOOL fAttach)
{
    MSG msg;
    PATTACHINFO pai;
    PCURICON_OBJECT CurIcon;

    /* Can not be the same thread. */
    if (ptiFrom == ptiTo) return STATUS_INVALID_PARAMETER;

    /* Do not attach to system threads or between different desktops. */
    if (ptiFrom->TIF_flags & TIF_DONTATTACHQUEUE ||
        ptiTo->TIF_flags & TIF_DONTATTACHQUEUE ||
        ptiFrom->rpdesk != ptiTo->rpdesk)
        return STATUS_ACCESS_DENIED;

    /* MSDN Note:
       Keyboard and mouse events received by both threads are processed by the thread specified by the idAttachTo.
     */

    /* If Attach set, allocate and link. */
    if (fAttach)
    {
        /* A pair that is attached already is counted, not stored a second time */
        for (pai = gpai; pai; pai = pai->paiNext)
        {
            if (pai->pti1 == ptiFrom && pai->pti2 == ptiTo)
                break;
        }
        if (pai)
        {
            if (pai->cAttach == MAXULONG) return STATUS_INVALID_PARAMETER;
            pai->cAttach++;
        }
        else
        {
            pai = ExAllocatePoolWithTag(PagedPool, sizeof(ATTACHINFO), USERTAG_ATTACHINFO);
            if (!pai) return STATUS_NO_MEMORY;

            pai->paiNext = gpai;
            pai->pti1 = ptiFrom;
            pai->pti2 = ptiTo;
            pai->cAttach = 1;
            gpai = pai;
            paiCount++;
            ERR("Attach Allocated! ptiFrom 0x%p  ptiTo 0x%p paiCount %d\n",ptiFrom,ptiTo,paiCount);
        }

        if (ptiTo->MessageQueue != ptiFrom->MessageQueue)
        {
           /* The threads attached to ptiFrom (directly or through others) are on its queue, and the queue
              goes to ptiTo with all of them: the whole queue is joined to the one of ptiTo. Threads that
              could not be listed (no memory) stay on the queue left: it keeps their windows, and only the
              windows of ptiFrom go with ptiFrom (the other threads' windows must not be named by the
              queue of ptiTo, and the queue left must not name ptiFrom's windows: neither queue would be
              cleaned when such a window is destroyed) */
           PUSER_MESSAGE_QUEUE pumqFrom = ptiFrom->MessageQueue;
           PTHREADINFO ptiSolo = ptiFrom;
           ATTACHSET Group;
           BOOL bGroup = IntAttachGroupOfQueue(&Group, ptiFrom);
           PATTACHSET pGroup = bGroup ? &Group : NULL;
           PTHREADINFO *ppiSet = bGroup ? Group.pList : &ptiSolo;
           ULONG cSet = bGroup ? Group.cList : 1, iSet;
           BOOL bShared = (pumqFrom->cThreads > cSet);

           for (iSet = 0; iSet < cSet; iSet++)
              ptiTo->MessageQueue->iCursorLevel -= ppiSet[iSet]->iCursorLevel;

           /* The queue of ptiFrom is the foreground queue of its desktop (of the input desktop: the global
              foreground; of a desktop switched away from: the one it gets back) */
           if (ptiFrom->MessageQueue == gpqForeground || ptiFrom->MessageQueue->Desktop)
           {
              PDESKTOP pdeskFg = ptiFrom->MessageQueue->Desktop;
              ERR("ptiFrom is Foreground\n");
              if (!bShared)
              {
                 ptiTo->MessageQueue->spwndActive  = pumqFrom->spwndActive;
                 ptiTo->MessageQueue->spwndFocus   = pumqFrom->spwndFocus;
                 ptiTo->MessageQueue->spwndCapture = pumqFrom->spwndCapture;
              }
              else
              {
                 ptiTo->MessageQueue->spwndActive  = IntAttachWindowOfMovers(pumqFrom->spwndActive, pGroup, ptiFrom);
                 ptiTo->MessageQueue->spwndFocus   = IntAttachWindowOfMovers(pumqFrom->spwndFocus, pGroup, ptiFrom);
                 ptiTo->MessageQueue->spwndCapture = IntAttachWindowOfMovers(pumqFrom->spwndCapture, pGroup, ptiFrom);
              }
              ptiTo->MessageQueue->QF_flags    ^= ((ptiTo->MessageQueue->QF_flags ^ ptiFrom->MessageQueue->QF_flags) & QF_CAPTURELOCKED);
              if (bShared && !ptiTo->MessageQueue->spwndCapture)
                 ptiTo->MessageQueue->QF_flags &= ~QF_CAPTURELOCKED;
              RtlCopyMemory(&ptiTo->MessageQueue->CaretInfo,
                            &ptiFrom->MessageQueue->CaretInfo,
                            sizeof(ptiTo->MessageQueue->CaretInfo));
              if (bShared && ptiTo->MessageQueue->CaretInfo.hWnd)
              {
                 PWND pwndCaret = ValidateHwndNoErr(ptiTo->MessageQueue->CaretInfo.hWnd);
                 if (!pwndCaret || !IntAttachMoves(pGroup, ptiFrom, pwndCaret->head.pti))
                    RtlZeroMemory(&ptiTo->MessageQueue->CaretInfo, sizeof(ptiTo->MessageQueue->CaretInfo));
              }
              if (ptiFrom->MessageQueue == gpqForeground)
              {
                 /* The foreground queue is the one of the input desktop, both threads are on it */
                 IntSetFocusMessageQueue(NULL);
                 IntSetFocusMessageQueue(ptiTo);
                 gptiForeground = ptiTo;
              }
              else
              {
                 /* Only that desktop's own foreground moves to the shared queue */
                 IntRemoveFocusMessageQueue(ptiFrom->MessageQueue);
                 IntSetDesktopFocusMessageQueue(pdeskFg, ptiTo);
              }
           }
           else
           {
              ERR("ptiFrom NOT Foreground\n");
              if ( ptiTo->MessageQueue->spwndActive == 0 )
                  ptiTo->MessageQueue->spwndActive = bShared ? IntAttachWindowOfMovers(pumqFrom->spwndActive, pGroup, ptiFrom)
                                                             : pumqFrom->spwndActive;
              if ( ptiTo->MessageQueue->spwndFocus == 0 )
                  ptiTo->MessageQueue->spwndFocus  = bShared ? IntAttachWindowOfMovers(pumqFrom->spwndFocus, pGroup, ptiFrom)
                                                             : pumqFrom->spwndFocus;
           }

           /* (A shared queue forgets ptiFrom's windows in MsqDestroyMessageQueue) */
           /* The cursor of the queue: the queue holds a reference on it, which MsqCleanupMessageQueue gives back
              when the queue goes away. It is held here before that (a cursor its owner destroyed lives on that
              reference only), and handed to ptiTo's queue or given back below. A queue other threads stay on
              keeps its cursor and its reference. */
           CurIcon = bShared ? NULL : pumqFrom->CursorObject;
           if (CurIcon)
           {
              // Could be global. Keep it above the water line!
              UserReferenceObject(CurIcon);
           }

           /* The queue of ptiFrom goes away with its raw input, and the wake bit with it. ptiFrom leaves
              last: the queue is destroyed with the last thread */
           if (!bShared)
           {
              /* The queue goes away: the input that waits in it goes to the queue of ptiTo (the raw input of
                 the threads is purged first, which is counted for the thread it was posted to) */
              for (iSet = 0; iSet < cSet; iSet++)
                 MsqPurgeRawInputOfThread(ppiSet[iSet]);
              MsqMoveHardwareMessages(pumqFrom, ptiTo->MessageQueue);
           }

           for (iSet = cSet; iSet-- > 0;)
           {
              PTHREADINFO ptiMove = ppiSet[iSet];

              MsqPurgeRawInputOfThread(ptiMove);

              MsqDestroyMessageQueue(ptiMove);

              ptiMove->MessageQueue = ptiTo->MessageQueue;
              ptiMove->MessageQueue->cThreads++;
              IntReferenceMessageQueue(ptiTo->MessageQueue);
           }
           ERR("ptiTo S Share count %u\n", ptiTo->MessageQueue->cThreads);

           if (bGroup)
              IntAttachSetFree(&Group);

           if (CurIcon && UserObjectInDestroy(UserHMGetHandle(CurIcon)))
           {
              UserDereferenceObject(CurIcon);
              CurIcon = NULL;
           }

           // Pass cursor From if To is null. Pass test_SetCursor parent_id == current pti ID.
           if (CurIcon && ptiTo->MessageQueue->CursorObject == NULL)
           {
              ERR("ptiTo receiving ptiFrom Cursor\n");
              ptiTo->MessageQueue->CursorObject = CurIcon;
           }
           else if (CurIcon)
           {
              /* ptiTo's queue has its own cursor: the reference taken above goes (it was kept for good) */
              UserDereferenceObject(CurIcon);
           }

        }
        else
        {
           ERR("Attach Threads are already associated!\n");
        }
    }
    else /* If clear, unlink and free it. */
    {
        PATTACHINFO *ppai;
        PUSER_MESSAGE_QUEUE pumqShared = NULL, pumqNew = NULL;
        PWND spwndActive = NULL, spwndFocus = NULL;
        ATTACHSET Group;
        BOOL bGroup = FALSE, bSplit = FALSE, bJoins = FALSE;
        ULONG cSet = 0, iSet;

        /* Search the list: the pair must be there */
        for (ppai = &gpai; *ppai; ppai = &(*ppai)->paiNext)
        {
           if ((*ppai)->pti2 == ptiTo && (*ppai)->pti1 == ptiFrom)
              break;
        }
        if (!*ppai) return STATUS_INVALID_PARAMETER;

        if ((*ppai)->cAttach > 1)
        {
           /* Attached more than once (Windows 10, measured: the two threads stay joined after one detach of a pair
              that was attached twice): this detach ends one of them, nothing separates */
           (*ppai)->cAttach--;
           return STATUS_SUCCESS;
        }

        if (ptiTo->MessageQueue == ptiFrom->MessageQueue)
        {
           /* The threads that stay joined to ptiFrom by the pairs that are left leave the queue with it. When
              ptiTo is among them (a second pair, or others, still join the two) nothing separates. What the
              split needs is allocated before the pair is touched: without memory nothing has changed. */
           pumqShared = ptiTo->MessageQueue;
           bGroup = IntAttachGroupConnected(&Group, ptiFrom, ptiTo, &bJoins);
           if (!bGroup)
              return STATUS_NO_MEMORY;
           if (!bJoins)
           {
              /* ptiFrom gets its own queue */
              pumqNew = MsqCreateMessageQueue(ptiFrom);
              if (!pumqNew)
              {
                 IntAttachSetFree(&Group);
                 return STATUS_NO_MEMORY;
              }
              bSplit = TRUE;
              cSet = Group.cList;
              spwndActive = pumqShared->spwndActive;
              spwndFocus  = pumqShared->spwndFocus;
           }
           else
           {
              IntAttachSetFree(&Group);
              bGroup = FALSE;
           }
        }

        /* Remove it from the list */
        pai = *ppai;
        *ppai = pai->paiNext;
        ExFreePoolWithTag(pai, USERTAG_ATTACHINFO);
        paiCount--;

        ERR("Attach Free! ptiFrom 0x%p  ptiTo 0x%p paiCount %d\n",ptiFrom,ptiTo,paiCount);

        if (bSplit)
        {
           if (IntAttachSetHas(&Group, gptiForeground))
           {
              ERR("ptiTo is now pti FG.\n");
              // MessageQueue foreground is set so switch threads.
              gptiForeground = ptiTo;
           }

           /* The new queue came with the reference and the thread count of ptiFrom */
           for (iSet = 0; iSet < cSet; iSet++)
           {
              PTHREADINFO ptiMove = Group.pList[iSet];

              pumqShared->cThreads--;
              ASSERT(pumqShared->cThreads >= 1);
              IntDereferenceMessageQueue(pumqShared);

              /* Raw input posted to a thread that leaves stays behind in the shared queue */
              MsqPurgeRawInputOfThread(ptiMove);

              if (ptiMove != ptiFrom)
              {
                 ptiMove->MessageQueue = pumqNew;
                 pumqNew->cThreads++;
                 IntReferenceMessageQueue(pumqNew);
              }
           }
           ERR("ptiTo E Share count %u\n", pumqShared->cThreads);

           /* ptiFrom may be the thread that created the shared queue, which names it as the thread of its
              keyboard and mouse input: ptiTo, which keeps the queue, takes over (the THREADINFO of a thread
              that leaves is freed when it ends, the queue lives on) */
           if (IntAttachSetHas(&Group, pumqShared->ptiKeyboard))
              pumqShared->ptiKeyboard = ptiTo;
           if (IntAttachSetHas(&Group, pumqShared->ptiMouse))
              pumqShared->ptiMouse = ptiTo;

           ptiFrom->MessageQueue = pumqNew;

           /* What waits in the shared queue for the windows of the threads that leave goes with them */
           MsqMoveHardwareMessagesOfThreads(pumqShared, pumqNew, Group.pList, cSet, ptiTo);

           if (spwndActive)
           {
              if (IntAttachSetHas(&Group, spwndActive->head.pti))
              {
                 PDESKTOP pdeskFg = pumqShared->Desktop;

                 pumqNew->spwndActive = spwndActive;
                 pumqShared->spwndActive = 0;

                 /* The shared queue was the foreground queue of its desktop and its active window goes with
                    the detached thread: the foreground goes with it too. Left with the other thread, whose
                    queue has no active window now, the desktop would have no foreground window at all after
                    the usual "attach to the foreground thread, SetForegroundWindow, detach" sequence (the
                    Wine user32 winstation test expects the window to stay the foreground window) */
                 if (pdeskFg && ptiFrom->rpdesk == pdeskFg)
                 {
                    BOOL bInput = (pumqShared == gpqForeground);

                    IntRemoveFocusMessageQueue(pumqShared);
                    if (IntSetDesktopFocusMessageQueue(pdeskFg, ptiFrom) && bInput)
                    {
                       gptiForeground = ptiFrom;
                       IntSetForegroundProcess(ptiFrom);
                    }
                 }
              }
           }
           if (spwndFocus)
           {
              if (IntAttachSetHas(&Group, spwndFocus->head.pti))
              {
                 pumqNew->spwndFocus = spwndFocus;
                 pumqShared->spwndFocus = 0;
              }
           }
           /* The capture, the previous active window and the caret go with their window too. The
              shared queue holds them as plain pointers and only the queue of a window's own thread is
              cleaned when it is destroyed: left behind, a child of another process that had the
              capture (SetParent attaches the queues) stays the capture window of the other thread's
              queue after its process is killed, and mouse input dereferences the freed window.
              Windows keeps the capture with the thread of the window (user32 winetest win.c
              test_thread_exit_destroy: GetCapture() is still the child after the parent's thread exited). */
           if (pumqShared->spwndCapture &&
               IntAttachSetHas(&Group, pumqShared->spwndCapture->head.pti))
           {
              pumqNew->spwndCapture = pumqShared->spwndCapture;
              pumqShared->spwndCapture = NULL;
              pumqShared->QF_flags &= ~QF_CAPTURELOCKED;
           }
           if (pumqShared->spwndActivePrev &&
               IntAttachSetHas(&Group, pumqShared->spwndActivePrev->head.pti))
           {
              pumqNew->spwndActivePrev = pumqShared->spwndActivePrev;
              pumqShared->spwndActivePrev = NULL;
           }
           if (pumqShared->CaretInfo.hWnd)
           {
              PWND pwndCaret = ValidateHwndNoErr(pumqShared->CaretInfo.hWnd);
              if (pwndCaret && IntAttachSetHas(&Group, pwndCaret->head.pti))
              {
                 RtlCopyMemory(&pumqNew->CaretInfo,
                               &pumqShared->CaretInfo,
                               sizeof(pumqNew->CaretInfo));
                 RtlZeroMemory(&pumqShared->CaretInfo, sizeof(pumqShared->CaretInfo));
              }
           }
           for (iSet = 0; iSet < cSet; iSet++)
              pumqShared->iCursorLevel -= Group.pList[iSet]->iCursorLevel;

           IntAttachSetFree(&Group);
        }
        else if (pumqShared == NULL)
        {
           ERR("Detaching Threads are not associated!\n");
        }
    }
    /* Note that key state, which can be ascertained by calls to the GetKeyState
       or GetKeyboardState function, is reset after a call to AttachThreadInput.
       ATM which one?
       Not the keys typed on another desktop: both threads are on the same one (checked above).
     */
    UserCopyAsyncKeyState(ptiTo->MessageQueue->afKeyState, IntIsThreadOnInputDesktop(ptiTo));

    ptiTo->MessageQueue->msgDblClk.message = 0;

    /* Generate mouse move message */
    msg.message = WM_MOUSEMOVE;
    msg.wParam = UserGetMouseButtonsState();
    msg.lParam = MAKELPARAM(gpsi->ptCursor.x, gpsi->ptCursor.y);
    msg.pt = gpsi->ptCursor;
    /* A move the system makes up: no low-level hook sees it (it is not input) */
    co_MsqInsertMouseMessage(&msg, 0, 0, FALSE);

    return STATUS_SUCCESS;
}

BOOL
APIENTRY
NtUserAttachThreadInput(
    IN DWORD idAttach,
    IN DWORD idAttachTo,
    IN BOOL fAttach)
{
  NTSTATUS Status;
  PTHREADINFO pti, ptiTo;
  BOOL Ret = FALSE;

  UserEnterExclusive();
  TRACE("Enter NtUserAttachThreadInput %s\n",(fAttach ? "TRUE" : "FALSE" ));

  pti = IntTID2PTI(UlongToHandle(idAttach));
  ptiTo = IntTID2PTI(UlongToHandle(idAttachTo));

  if ( !pti || !ptiTo )
  {
     TRACE("AttachThreadInput pti or ptiTo NULL.\n");
     EngSetLastError(ERROR_INVALID_PARAMETER);
     goto Exit;
  }

  Status = UserAttachThreadInput( pti, ptiTo, fAttach);
  if (!NT_SUCCESS(Status))
  {
     TRACE("AttachThreadInput Error Status 0x%x. \n",Status);
     EngSetLastError(RtlNtStatusToDosError(Status));
  }
  else Ret = TRUE;

Exit:
  TRACE("Leave NtUserAttachThreadInput, ret=%d\n",Ret);
  UserLeave();
  return Ret;
}

/*
 * NtUserSendInput
 *
 * Generates input events from software
 */
UINT
APIENTRY
NtUserSendInput(
    UINT nInputs,
    LPINPUT pInput,
    INT cbSize)
{
    PTHREADINFO pti;
    UINT uRet = 0;

    TRACE("Enter NtUserSendInput\n");
    UserEnterExclusive();

    pti = PsGetCurrentThreadWin32Thread();
    ASSERT(pti);

    if (!pti->rpdesk)
    {
        goto cleanup;
    }

    if (!nInputs || !pInput || cbSize != sizeof(INPUT))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto cleanup;
    }

    /*
     * FIXME: Check access rights of the window station
     *        e.g. services running in the service window station cannot block input
     */
    if (!ThreadHasInputAccess(pti) ||
        !IntIsActiveDesktop(pti->rpdesk))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto cleanup;
    }

    while (nInputs--)
    {
        INPUT SafeInput;
        NTSTATUS Status;

        /* The low-level hooks of an input run with the lock released: the access and the desktop that has the
           input are those of this input, not of the first one */
        if (!pti->rpdesk ||
            !ThreadHasInputAccess(pti) ||
            !IntIsActiveDesktop(pti->rpdesk))
        {
            EngSetLastError(ERROR_ACCESS_DENIED);
            goto cleanup;
        }

        Status = MmCopyFromCaller(&SafeInput, pInput++, sizeof(INPUT));
        if (!NT_SUCCESS(Status))
        {
            SetLastNtError(Status);
            goto cleanup;
        }

        switch (SafeInput.type)
        {
            case INPUT_MOUSE:
                if (UserSendMouseInput(&SafeInput.mi, TRUE))
                {
                    /* Windows counts injected input as last input (GetLastInputInfo, screen saver, idle) */
                    IntLastInputTick(TRUE);
                    uRet++;
                }
                break;
            case INPUT_KEYBOARD:
                if (UserSendKeyboardInput(&SafeInput.ki, TRUE))
                {
                    IntLastInputTick(TRUE);
                    uRet++;
                }
                break;
            case INPUT_HARDWARE:
                /* Not a message of ours to log: the caller supplies as many of these as it likes,
                   each one would be a line on the debug port while the USER lock is held */
                TRACE("INPUT_HARDWARE not supported!\n");
                break;
            default:
                TRACE("SendInput(): Invalid input type: 0x%x\n", SafeInput.type);
                break;
        }
    }

cleanup:
    TRACE("Leave NtUserSendInput, ret=%u\n", uRet);
    UserLeave();
    return uRet;
}

/* EOF */
