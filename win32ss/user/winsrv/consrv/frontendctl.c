/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/frontendctl.c
 * PURPOSE:         Terminal Front-Ends Control
 * PROGRAMMERS:     Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *******************************************************************/

#include "consrv.h"

#define NDEBUG
#include <debug.h>

/* PUBLIC SERVER APIS *********************************************************/

/**********************************************************************
 *  HardwareStateProperty
 *
 *  DESCRIPTION
 *      Set/Get the value of the HardwareState and switch
 *      between direct video buffer ouput and GDI windowed
 *      output.
 *  ARGUMENTS
 *      Client hands us a CONSOLE_GETSETHWSTATE object.
 *      We use the same object to Request.
 *  NOTE
 *      ConsoleHwState has the correct size to be compatible
 *      with NT's, but values are not.
 */
#if 0
static NTSTATUS
SetConsoleHardwareState(PCONSRV_CONSOLE Console, ULONG ConsoleHwState)
{
    DPRINT1("Console Hardware State: %d\n", ConsoleHwState);

    if ((CONSOLE_HARDWARE_STATE_GDI_MANAGED == ConsoleHwState)
            ||(CONSOLE_HARDWARE_STATE_DIRECT == ConsoleHwState))
    {
        if (Console->HardwareState != ConsoleHwState)
        {
            /* TODO: implement switching from full screen to windowed mode */
            /* TODO: or back; now simply store the hardware state */
            Console->HardwareState = ConsoleHwState;
        }

        return STATUS_SUCCESS;
    }

    return STATUS_INVALID_PARAMETER_3; /* Client: (handle, set_get, [mode]) */
}
#endif

/* API_NUMBER: ConsolepGetHardwareState */
CON_API(SrvGetConsoleHardwareState,
        CONSOLE_GETSETHWSTATE, HardwareStateRequest)
{
#if 0
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buff;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                   HardwareStateRequest->OutputHandle,
                                   &Buff,
                                   GENERIC_READ,
                                   TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buff->Header.Console);

    HardwareStateRequest->State = Console->HardwareState;

    ConSrvReleaseScreenBuffer(Buff, TRUE);
    return STATUS_SUCCESS;
#else
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
#endif
}

/* API_NUMBER: ConsolepSetHardwareState */
CON_API(SrvSetConsoleHardwareState,
        CONSOLE_GETSETHWSTATE, HardwareStateRequest)
{
#if 0
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buff;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                   HardwareStateRequest->OutputHandle,
                                   &Buff,
                                   GENERIC_WRITE,
                                   TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buff->Header.Console);

    DPRINT("Setting console hardware state.\n");
    Status = SetConsoleHardwareState(Console, HardwareStateRequest->State);

    ConSrvReleaseScreenBuffer(Buff, TRUE);
    return STATUS_SUCCESS;
#else
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
#endif
}

/* API_NUMBER: ConsolepGetDisplayMode */
CON_API(SrvGetConsoleDisplayMode,
        CONSOLE_GETDISPLAYMODE, GetDisplayModeRequest)
{
    GetDisplayModeRequest->DisplayMode = TermGetDisplayMode(Console);
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepSetDisplayMode */
CON_API(SrvSetConsoleDisplayMode,
        CONSOLE_SETDISPLAYMODE, SetDisplayModeRequest)
{
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buff;

    Status = ConSrvGetScreenBuffer(ProcessData,
                                   SetDisplayModeRequest->OutputHandle,
                                   &Buff,
                                   GENERIC_WRITE,
                                   TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buff->Header.Console);

    if (SetDisplayModeRequest->DisplayMode & ~(CONSOLE_FULLSCREEN_MODE | CONSOLE_WINDOWED_MODE))
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else if (!TermSetDisplayMode(Console, SetDisplayModeRequest->DisplayMode))
    {
        if (TermGetConsoleWindowHandle(Console))
        {
            /* The GUI terminal could not wait until the mode was applied */
            Status = STATUS_IO_TIMEOUT;
        }
        else
        {
            /* A console without a window. The caller gets this Win32 error, as on Windows 10 */
            Status = (NTSTATUS)HRESULT_FROM_WIN32(ERROR_CALL_NOT_IMPLEMENTED);
        }
    }
    else
    {
        /*
         * The GUI terminal waits for its window thread with the console
         * unlocked: meanwhile the buffer may be closed, or the process may
         * have moved to another console and reused the handle value. Use it
         * only if it is still a buffer of this console.
         */
        Status = ConSrvGetObjectOfLockedConsole(ProcessData,
                                                SetDisplayModeRequest->OutputHandle,
                                                (PCONSOLE)Console,
                                                (PCONSOLE_IO_OBJECT*)&Buff,
                                                GENERIC_WRITE,
                                                SCREEN_BUFFER);
        if (NT_SUCCESS(Status))
            SetDisplayModeRequest->NewSBDim = Buff->ScreenBufferSize;
    }

    /* Not ConSrvReleaseScreenBuffer: Buff may be gone */
    ConSrvReleaseConsole(Console, TRUE);
    return Status;
}

/* API_NUMBER: ConsolepGetLargestWindowSize */
CON_API(SrvGetLargestConsoleWindowSize,
        CONSOLE_GETLARGESTWINDOWSIZE, GetLargestWindowSizeRequest)
{
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buff;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     GetLargestWindowSizeRequest->OutputHandle,
                                     &Buff,
                                     GENERIC_READ,
                                     TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buff->Header.Console);

    /*
     * Retrieve the largest possible console window size, without
     * taking into account the size of the console screen buffer
     * (thus differs from ConDrvGetConsoleScreenBufferInfo).
     */
    TermGetLargestConsoleWindowSize(Console, &GetLargestWindowSizeRequest->Size);

    ConSrvReleaseScreenBuffer(Buff, TRUE);
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepShowCursor */
CON_API(SrvShowConsoleCursor,
        CONSOLE_SHOWCURSOR, ShowCursorRequest)
{
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buff;

    Status = ConSrvGetScreenBuffer(ProcessData,
                                   ShowCursorRequest->OutputHandle,
                                   &Buff,
                                   GENERIC_WRITE,
                                   TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buff->Header.Console);

    ShowCursorRequest->RefCount = TermShowMouseCursor(Console, ShowCursorRequest->Show);

    ConSrvReleaseScreenBuffer(Buff, TRUE);
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepSetCursor */
CON_API(SrvSetConsoleCursor,
        CONSOLE_SETCURSOR, SetCursorRequest)
{
    NTSTATUS Status;
    BOOL Success;
    PCONSOLE_SCREEN_BUFFER Buff;

    // NOTE: Tests show that this function is used only for graphics screen buffers
    // and otherwise it returns FALSE and sets last error to ERROR_INVALID_HANDLE.
    // I find that behaviour is ridiculous but ok, let's accept it at the moment...
    Status = ConSrvGetGraphicsBuffer(ProcessData,
                                     SetCursorRequest->OutputHandle,
                                     &Buff,
                                     GENERIC_WRITE,
                                     TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buff->Header.Console);

    Success = TermSetMouseCursor(Console, SetCursorRequest->CursorHandle);

    ConSrvReleaseScreenBuffer(Buff, TRUE);
    return (Success ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL);
}

/* API_NUMBER: ConsolepMenuControl */
CON_API(SrvConsoleMenuControl,
        CONSOLE_MENUCONTROL, MenuControlRequest)
{
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buff;

    Status = ConSrvGetScreenBuffer(ProcessData,
                                   MenuControlRequest->OutputHandle,
                                   &Buff,
                                   GENERIC_WRITE,
                                   TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buff->Header.Console);

    MenuControlRequest->MenuHandle = TermMenuControl(Console,
                                                     MenuControlRequest->CmdIdLow,
                                                     MenuControlRequest->CmdIdHigh);

    ConSrvReleaseScreenBuffer(Buff, TRUE);
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepSetMenuClose */
CON_API(SrvSetConsoleMenuClose,
        CONSOLE_SETMENUCLOSE, SetMenuCloseRequest)
{
    return (TermSetMenuClose(Console, SetMenuCloseRequest->Enable)
                ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL);
}

/* Used by USERSRV!SrvGetThreadConsoleDesktop() */
NTSTATUS
NTAPI
GetThreadConsoleDesktop(
    IN ULONG_PTR ThreadId,
    OUT HDESK* ConsoleDesktop)
{
    NTSTATUS Status;
    PCSR_THREAD CsrThread;
    PCONSRV_CONSOLE Console;

    /* No console desktop handle by default */
    *ConsoleDesktop = NULL;

    /* Retrieve and lock the thread */
    Status = CsrLockThreadByClientId(ULongToHandle(ThreadId), &CsrThread);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT(CsrThread->Process);

    /* Retrieve the console to which the process is attached, and unlock the thread */
    Status = ConSrvGetConsole(ConsoleGetPerProcessData(CsrThread->Process),
                              &Console, TRUE);
    CsrUnlockThread(CsrThread);

    if (!NT_SUCCESS(Status))
        return Status;

    /* Retrieve the console desktop handle, and release the console */
    *ConsoleDesktop = TermGetThreadConsoleDesktop(Console);
    ConSrvReleaseConsole(Console, TRUE);

    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepGetConsoleWindow */
CON_API(SrvGetConsoleWindow,
        CONSOLE_GETWINDOW, GetWindowRequest)
{
    GetWindowRequest->WindowHandle = TermGetConsoleWindowHandle(Console);
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepSetIcon */
CON_API(SrvSetConsoleIcon,
        CONSOLE_SETICON, SetIconRequest)
{
    return (TermChangeIcon(Console, SetIconRequest->IconHandle)
                ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL);
}

/* API_NUMBER: ConsolepGetSelectionInfo */
CON_API(SrvGetConsoleSelectionInfo,
        CONSOLE_GETSELECTIONINFO, GetSelectionInfoRequest)
{
    return (TermGetSelectionInfo(Console, &GetSelectionInfoRequest->Info)
                ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL);
}

/*
 * The font of a console: the one its window draws with. A console without a window
 * draws with nothing and gets a fixed answer, with the face name that consoles are
 * created with.
 */
static VOID
ConSrvGetConsoleFont(IN PCONSRV_CONSOLE Console,
                     OUT PTERMINAL_FONT Font)
{
    static const WCHAR DefaultFaceName[] = L"Lucida Console";

    RtlZeroMemory(Font, sizeof(*Font));
    if (TermGetFont(Console, Font))
    {
        Font->FaceName[TERMINAL_FACESIZE - 1] = UNICODE_NULL;
        return;
    }

    Font->Size.X = 0;
    Font->Size.Y = 16;
    Font->Family = 4;
    Font->Weight = 0;
    RtlCopyMemory(Font->FaceName, DefaultFaceName, sizeof(DefaultFaceName));
}

/* API_NUMBER: ConsolepGetNumberOfFonts */
CON_API(SrvGetConsoleNumberOfFonts,
        CONSOLE_GETNUMFONTS, GetNumFontsRequest)
{
    // FIXME!
    // TermGetNumberOfFonts(Console, ...);
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    GetNumFontsRequest->NumFonts = 0;
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepGetFontInfo */
CON_API(SrvGetConsoleFontInfo,
        CONSOLE_GETFONTINFO, GetFontInfoRequest)
{
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buff;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     GetFontInfoRequest->OutputHandle,
                                     &Buff,
                                     GENERIC_READ,
                                     TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buff->Header.Console);

    // FIXME!
    // TermGetFontInfo(Console, ...);
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    GetFontInfoRequest->NumFonts = 0;

    ConSrvReleaseScreenBuffer(Buff, TRUE);
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepGetFontSize */
CON_API(SrvGetConsoleFontSize,
        CONSOLE_GETFONTSIZE, GetFontSizeRequest)
{
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buff;
    TERMINAL_FONT Font;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     GetFontSizeRequest->OutputHandle,
                                     &Buff,
                                     GENERIC_READ,
                                     TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buff->Header.Console);

    /* There is one font, the current one, number 0 */
    if (GetFontSizeRequest->FontIndex != 0)
    {
        ConSrvReleaseScreenBuffer(Buff, TRUE);
        return STATUS_INVALID_PARAMETER;
    }

    ConSrvGetConsoleFont(Console, &Font);
    GetFontSizeRequest->FontSize = Font.Size;

    ConSrvReleaseScreenBuffer(Buff, TRUE);
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepGetCurrentFont */
CON_API(SrvGetConsoleCurrentFont,
        CONSOLE_GETCURRENTFONT, GetCurrentFontRequest)
{
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buff;
    TERMINAL_FONT Font;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     GetCurrentFontRequest->OutputHandle,
                                     &Buff,
                                     GENERIC_READ,
                                     TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buff->Header.Console);

    ConSrvGetConsoleFont(Console, &Font);
    GetCurrentFontRequest->FontIndex  = 0;
    GetCurrentFontRequest->FontSize   = Font.Size;
    if (GetCurrentFontRequest->MaximumWindow)
    {
        /* The size of the largest window, in characters, not of the font */
        TermGetLargestConsoleWindowSize(Console, &GetCurrentFontRequest->FontSize);
    }
    GetCurrentFontRequest->FontFamily = Font.Family;
    GetCurrentFontRequest->FontWeight = Font.Weight;
    RtlCopyMemory(GetCurrentFontRequest->FaceName, Font.FaceName, sizeof(GetCurrentFontRequest->FaceName));

    ConSrvReleaseScreenBuffer(Buff, TRUE);
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepSetFont */
CON_API(SrvSetConsoleFont,
        CONSOLE_SETFONT, SetFontRequest)
{
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buff;
    TERMINAL_FONT Font;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     SetFontRequest->OutputHandle,
                                     &Buff,
                                     GENERIC_WRITE,
                                     TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buff->Header.Console);

    /* The window of the console draws with the font from now on */
    Font.Size   = SetFontRequest->FontSize;
    Font.Family = SetFontRequest->FontFamily;
    Font.Weight = SetFontRequest->FontWeight;
    RtlCopyMemory(Font.FaceName, SetFontRequest->FaceName, sizeof(Font.FaceName));
    Font.FaceName[TERMINAL_FACESIZE - 1] = UNICODE_NULL;
    if (Console->TermIFace.Vtbl->SetFont == NULL)
        Status = STATUS_SUCCESS; /* nothing draws: nothing to change */
    else
        Status = TermSetFont(Console, &Font) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;

    ConSrvReleaseScreenBuffer(Buff, TRUE);
    return Status;
}

/* EOF */
