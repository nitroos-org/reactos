/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/conoutput.c
 * PURPOSE:         General Console Output Functions
 * PROGRAMMERS:     Jeffrey Morlan
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *******************************************************************/

#include "consrv.h"

#define NDEBUG
#include <debug.h>

/* PUBLIC SERVER APIS *********************************************************/

/*
 * FIXME: This function MUST be moved from condrv/conoutput.c because only
 * consrv knows how to manipulate VDM screenbuffers.
 */
NTSTATUS NTAPI
ConDrvWriteConsoleOutputVDM(IN PCONSOLE Console,
                            IN PTEXTMODE_SCREEN_BUFFER Buffer,
                            IN PCHAR_CELL CharInfo/*Buffer*/,
                            IN COORD CharInfoSize,
                            IN PSMALL_RECT WriteRegion);
NTSTATUS NTAPI
ConDrvInvalidateBitMapRect(IN PCONSOLE Console,
                           IN PCONSOLE_SCREEN_BUFFER Buffer,
                           IN PSMALL_RECT Region);
/* API_NUMBER: ConsolepInvalidateBitMapRect */
CON_API(SrvInvalidateBitMapRect,
        CONSOLE_INVALIDATEDIBITS, InvalidateDIBitsRequest)
{
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buffer;

    Status = ConSrvGetScreenBuffer(ProcessData,
                                   InvalidateDIBitsRequest->OutputHandle,
                                   &Buffer, GENERIC_READ, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    /* In text-mode only, draw the VDM buffer if present */
    if (GetType(Buffer) == TEXTMODE_BUFFER && Console->VDMBuffer)
    {
        PTEXTMODE_SCREEN_BUFFER TextBuffer = (PTEXTMODE_SCREEN_BUFFER)Buffer;
        SMALL_RECT VdmRegion;

        /* Only the cells that are in the VDM buffer are drawn */
        VdmRegion = InvalidateDIBitsRequest->Region;
        VdmRegion.Left   = max(VdmRegion.Left, 0);
        VdmRegion.Top    = max(VdmRegion.Top, 0);
        VdmRegion.Right  = min(VdmRegion.Right, Console->VDMBufferSize.X - 1);
        VdmRegion.Bottom = min(VdmRegion.Bottom, Console->VDMBufferSize.Y - 1);

        if (VdmRegion.Left <= VdmRegion.Right && VdmRegion.Top <= VdmRegion.Bottom)
        {
            /*Status =*/ ConDrvWriteConsoleOutputVDM((PCONSOLE)Console,
                                                     TextBuffer,
                                                     Console->VDMBuffer,
                                                     Console->VDMBufferSize,
                                                     &VdmRegion);
        }
    }

    Status = ConDrvInvalidateBitMapRect((PCONSOLE)Console,
                                        Buffer,
                                        &InvalidateDIBitsRequest->Region);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvSetConsolePalette(IN PCONSOLE Console,
                        // IN PGRAPHICS_SCREEN_BUFFER Buffer,
                        IN PCONSOLE_SCREEN_BUFFER Buffer,
                        IN HPALETTE PaletteHandle,
                        IN UINT PaletteUsage);

/* API_NUMBER: ConsolepVdmSetPalette */
CON_API(SrvVdmSetConsolePalette,
        CONSOLE_SETPALETTE, SetPaletteRequest)
{
    NTSTATUS Status;
    // PGRAPHICS_SCREEN_BUFFER Buffer;
    PCONSOLE_SCREEN_BUFFER Buffer;
    CONSOLE_CLIENT_PALETTE ClientPalette;

    if (!BaseSrvIsDosBoxProcess(CsrGetClientThread()->ClientId.UniqueProcess, ProcessData->ConsoleHandle))
        return STATUS_ACCESS_DENIED;

    // NOTE: Tests show that this function is used only for graphics screen buffers
    // and otherwise it returns FALSE + sets last error to invalid handle.
    // I think it's ridiculous, because if you are in text mode, simulating
    // a change of VGA palette via DAC registers (done by a call to SetConsolePalette)
    // cannot be done... So I allow it in ReactOS !
    /*
    Status = ConSrvGetGraphicsBuffer(ProcessData,
                                     SetPaletteRequest->OutputHandle,
                                     &Buffer, GENERIC_WRITE, TRUE);
    */
    Status = ConSrvGetScreenBuffer(ProcessData,
                                   SetPaletteRequest->OutputHandle,
                                   &Buffer, GENERIC_WRITE, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    /*
     * Make the palette handle public, so that it can be
     * used by other threads calling GDI functions on it.
     * Indeed, the palette handle comes from a console app
     * calling ourselves, running in CSRSS. It must be a palette of that
     * app, or one that this console made public before and that is still a
     * public palette: a DOS box gives the same one again each time it goes
     * back to a graphics mode. A palette that is public for another reason
     * is refused.
     */
    ClientPalette.Palette = SetPaletteRequest->PaletteHandle;
    ClientPalette.ProcessId = CsrGetClientThread()->ClientId.UniqueProcess;
    ClientPalette.AlreadyPublic = ConioIsOwnPublicPalette((PCONSOLE)Console, SetPaletteRequest->PaletteHandle);
    Status = NtUserConsoleControl(ConsoleMakePalettePublic, &ClientPalette, sizeof(ClientPalette));
    if (NT_SUCCESS(Status) && !ClientPalette.AlreadyPublic &&
        !ConioRecordPublicPalette((PCONSOLE)Console, SetPaletteRequest->PaletteHandle))
    {
        /* It is public now, and the console cannot remember it: the request fails */
        Status = STATUS_NO_MEMORY;
    }
    if (!NT_SUCCESS(Status))
    {
        ConSrvReleaseScreenBuffer(Buffer, TRUE);
        return Status;
    }

    Status = ConDrvSetConsolePalette((PCONSOLE)Console,
                                     Buffer,
                                     SetPaletteRequest->PaletteHandle,
                                     SetPaletteRequest->Usage);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvGetConsoleCursorInfo(IN PCONSOLE Console,
                           IN PTEXTMODE_SCREEN_BUFFER Buffer,
                           OUT PCONSOLE_CURSOR_INFO CursorInfo);
/* API_NUMBER: ConsolepGetCursorInfo */
CON_API(SrvGetConsoleCursorInfo,
        CONSOLE_GETSETCURSORINFO, CursorInfoRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     CursorInfoRequest->OutputHandle,
                                     &Buffer, GENERIC_READ, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvGetConsoleCursorInfo((PCONSOLE)Console,
                                        Buffer,
                                        &CursorInfoRequest->Info);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvSetConsoleCursorInfo(IN PCONSOLE Console,
                           IN PTEXTMODE_SCREEN_BUFFER Buffer,
                           IN PCONSOLE_CURSOR_INFO CursorInfo);
/* API_NUMBER: ConsolepSetCursorInfo */
CON_API(SrvSetConsoleCursorInfo,
        CONSOLE_GETSETCURSORINFO, CursorInfoRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     CursorInfoRequest->OutputHandle,
                                     &Buffer, GENERIC_WRITE, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvSetConsoleCursorInfo((PCONSOLE)Console,
                                        Buffer,
                                        &CursorInfoRequest->Info);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvSetConsoleCursorPosition(IN PCONSOLE Console,
                               IN PTEXTMODE_SCREEN_BUFFER Buffer,
                               IN PCOORD Position);
/* API_NUMBER: ConsolepSetCursorPosition */
CON_API(SrvSetConsoleCursorPosition,
        CONSOLE_SETCURSORPOSITION, SetCursorPositionRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     SetCursorPositionRequest->OutputHandle,
                                     &Buffer, GENERIC_WRITE, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvSetConsoleCursorPosition((PCONSOLE)Console,
                                            Buffer,
                                            &SetCursorPositionRequest->Position);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

/* API_NUMBER: ConsolepCreateScreenBuffer */
CON_API(SrvCreateConsoleScreenBuffer,
        CONSOLE_CREATESCREENBUFFER, CreateScreenBufferRequest)
{
    NTSTATUS Status;
    PCSR_PROCESS Process = CsrGetClientThread()->Process;
    // PCONSOLE_PROCESS_DATA ProcessData = ConsoleGetPerProcessData(Process);
    PCONSOLE_SCREEN_BUFFER Buff;

    PVOID ScreenBufferInfo = NULL;
    TEXTMODE_BUFFER_INFO TextModeInfo = {{80, 25},
                                         {80, 25},
                                         DEFAULT_SCREEN_ATTRIB,
                                         DEFAULT_POPUP_ATTRIB,
                                         TRUE,
                                         CSR_DEFAULT_CURSOR_SIZE};
    GRAPHICS_BUFFER_INFO GraphicsInfo;
    GraphicsInfo.Info = CreateScreenBufferRequest->GraphicsBufferInfo; // HACK for MSVC

    if (CreateScreenBufferRequest->ScreenBufferType == CONSOLE_TEXTMODE_BUFFER)
    {
        ScreenBufferInfo = &TextModeInfo;

        /*
         * This is Windows behaviour, as described by MSDN and verified manually:
         *
         * The newly created screen buffer will copy some properties from the
         * active screen buffer at the time that this function is called.
         * The behavior is as follows:
         *     Font - copied from active screen buffer.
         *     Display Window Size - copied from active screen buffer.
         *     Buffer Size - matched to Display Window Size (NOT copied).
         *     Default Attributes (colors) - copied from active screen buffer.
         *     Default Popup Attributes (colors) - the default attributes, too.
         */

        /* If we have an active screen buffer, use its attributes as the new ones */
        if (Console->ActiveBuffer && GetType(Console->ActiveBuffer) == TEXTMODE_BUFFER)
        {
            PTEXTMODE_SCREEN_BUFFER Buffer = (PTEXTMODE_SCREEN_BUFFER)Console->ActiveBuffer;

            TextModeInfo.ScreenAttrib = Buffer->ScreenDefaultAttrib;
            TextModeInfo.PopupAttrib  = Buffer->ScreenDefaultAttrib;

            TextModeInfo.CursorSize      = Buffer->CursorInfo.dwSize;
            TextModeInfo.IsCursorVisible = Buffer->CursorInfo.bVisible;

            /* Use the current view size */
            TextModeInfo.ScreenBufferSize = Buffer->ViewSize;
            TextModeInfo.ViewSize         = Buffer->ViewSize;
        }
        else
        {
            /* Use the current console size */
            TextModeInfo.ScreenBufferSize = Console->ConsoleSize;
            TextModeInfo.ViewSize         = Console->ConsoleSize;
        }

        /* Normalize the screen buffer size if needed */
        if (TextModeInfo.ScreenBufferSize.X == 0) TextModeInfo.ScreenBufferSize.X = 1;
        if (TextModeInfo.ScreenBufferSize.Y == 0) TextModeInfo.ScreenBufferSize.Y = 1;
    }
    else if (CreateScreenBufferRequest->ScreenBufferType == CONSOLE_GRAPHICS_BUFFER)
    {
        /* Get information from the graphics buffer information structure: at least a bitmap header */
        if (CreateScreenBufferRequest->GraphicsBufferInfo.dwBitMapInfoLength < sizeof(BITMAPINFOHEADER) ||
            !CsrValidateMessageBuffer(ApiMessage,
                                      (PVOID*)&CreateScreenBufferRequest->GraphicsBufferInfo.lpBitMapInfo,
                                      CreateScreenBufferRequest->GraphicsBufferInfo.dwBitMapInfoLength,
                                      sizeof(BYTE)))
        {
            return STATUS_INVALID_PARAMETER;
        }

        ScreenBufferInfo = &GraphicsInfo;

        /* Initialize shared variables */
        // CreateScreenBufferRequest->GraphicsBufferInfo.hMutex
        CreateScreenBufferRequest->hMutex   = GraphicsInfo.Info.hMutex   = INVALID_HANDLE_VALUE;
        // CreateScreenBufferRequest->GraphicsBufferInfo.lpBitMap
        CreateScreenBufferRequest->lpBitMap = GraphicsInfo.Info.lpBitMap = NULL;

        /* A graphics screen buffer is never inheritable */
        CreateScreenBufferRequest->InheritHandle = FALSE;
    }
    else
    {
        DPRINT1("Invalid ScreenBuffer type %lu\n", CreateScreenBufferRequest->ScreenBufferType);
        return STATUS_INVALID_PARAMETER;
    }

    Status = ConDrvCreateScreenBuffer(&Buff,
                                      (PCONSOLE)Console,
                                      Process->ProcessHandle,
                                      CreateScreenBufferRequest->ScreenBufferType,
                                      ScreenBufferInfo);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The virtual terminal default colors are those of the console, not the current ones */
    if (GetType(Buff) == TEXTMODE_BUFFER &&
        Console->ActiveBuffer && GetType(Console->ActiveBuffer) == TEXTMODE_BUFFER)
    {
        ((PTEXTMODE_SCREEN_BUFFER)Buff)->Vt.DefaultAttrib =
            ((PTEXTMODE_SCREEN_BUFFER)Console->ActiveBuffer)->Vt.DefaultAttrib;
    }

    /* Insert the new handle inside the process handles table */
    RtlEnterCriticalSection(&ProcessData->HandleTableLock);

    Status = ConSrvInsertObject(ProcessData,
                                &CreateScreenBufferRequest->OutputHandle,
                                &Buff->Header,
                                CreateScreenBufferRequest->DesiredAccess,
                                CreateScreenBufferRequest->InheritHandle,
                                CreateScreenBufferRequest->ShareMode);

    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);

    if (!NT_SUCCESS(Status))
    {
        ConDrvDeleteScreenBuffer(Buff);
        return Status;
    }

    if (CreateScreenBufferRequest->ScreenBufferType == CONSOLE_GRAPHICS_BUFFER)
    {
        PGRAPHICS_SCREEN_BUFFER Buffer = (PGRAPHICS_SCREEN_BUFFER)Buff;
        /*
         * Initialize the graphics buffer information structure
         * and give it back to the client.
         */
        // CreateScreenBufferRequest->GraphicsBufferInfo.hMutex
        CreateScreenBufferRequest->hMutex   = Buffer->ClientMutex;
        // CreateScreenBufferRequest->GraphicsBufferInfo.lpBitMap
        CreateScreenBufferRequest->lpBitMap = Buffer->ClientBitMap;
    }

    return Status;
}

NTSTATUS NTAPI
ConDrvSetConsoleActiveScreenBuffer(IN PCONSOLE Console,
                                   IN PCONSOLE_SCREEN_BUFFER Buffer);
/* API_NUMBER: ConsolepSetActiveScreenBuffer */
CON_API(SrvSetConsoleActiveScreenBuffer,
        CONSOLE_SETACTIVESCREENBUFFER, SetScreenBufferRequest)
{
    NTSTATUS Status;
    PCONSOLE_SCREEN_BUFFER Buffer;

    Status = ConSrvGetScreenBuffer(ProcessData,
                                   SetScreenBufferRequest->OutputHandle,
                                   &Buffer, GENERIC_WRITE, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvSetConsoleActiveScreenBuffer((PCONSOLE)Console, Buffer);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}


/* CSR THREADS FOR WriteConsole ***********************************************/

static NTSTATUS
DoWriteConsole(IN PCSR_API_MESSAGE ApiMessage,
               IN PCSR_THREAD ClientThread,
               IN BOOLEAN CreateWaitBlock OPTIONAL);

// Wait function CSR_WAIT_FUNCTION
static BOOLEAN
NTAPI
WriteConsoleThread(IN PLIST_ENTRY WaitList,
                   IN PCSR_THREAD WaitThread,
                   IN PCSR_API_MESSAGE WaitApiMessage,
                   IN PVOID WaitContext,
                   IN PVOID WaitArgument1,
                   IN PVOID WaitArgument2,
                   IN ULONG WaitFlags)
{
    NTSTATUS Status;

    DPRINT("WriteConsoleThread - WaitContext = 0x%p, WaitArgument1 = 0x%p, WaitArgument2 = 0x%p, WaitFlags = %lu\n", WaitContext, WaitArgument1, WaitArgument2, WaitFlags);

    /*
     * If we are notified of the process termination via a call
     * to CsrNotifyWaitBlock triggered by CsrDestroyProcess or
     * CsrDestroyThread, just return.
     */
    if (WaitFlags & CsrProcessTerminating)
    {
        Status = STATUS_THREAD_IS_TERMINATING;
        goto Quit;
    }

    Status = DoWriteConsole(WaitApiMessage, WaitThread, FALSE);

Quit:
    if (Status != STATUS_PENDING)
    {
        WaitApiMessage->Status = Status;
    }

    return (Status == STATUS_PENDING ? FALSE : TRUE);
}

NTSTATUS NTAPI
ConDrvWriteConsole(IN PCONSOLE Console,
                   IN PTEXTMODE_SCREEN_BUFFER ScreenBuffer,
                   IN BOOLEAN Unicode,
                   IN PVOID StringBuffer,
                   IN ULONG NumCharsToWrite,
                   OUT PULONG NumCharsWritten OPTIONAL);
static NTSTATUS
DoWriteConsole(IN PCSR_API_MESSAGE ApiMessage,
               IN PCSR_THREAD ClientThread,
               IN BOOLEAN CreateWaitBlock OPTIONAL)
{
    NTSTATUS Status;
    PCONSOLE_WRITECONSOLE WriteConsoleRequest = &((PCONSOLE_API_MESSAGE)ApiMessage)->Data.WriteConsoleRequest;
    PTEXTMODE_SCREEN_BUFFER ScreenBuffer;

    PVOID Buffer;
    ULONG NrCharactersWritten = 0;
    ULONG CharSize = (WriteConsoleRequest->Unicode ? sizeof(WCHAR) : sizeof(CHAR));

    Status = ConSrvGetTextModeBuffer(ConsoleGetPerProcessData(ClientThread->Process),
                                     WriteConsoleRequest->OutputHandle,
                                     &ScreenBuffer, GENERIC_WRITE, FALSE);
    if (!NT_SUCCESS(Status)) return Status;

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than eighty
     * bytes are written. Otherwise a new buffer is used.
     * The client-side expects that we know this behaviour.
     */
    if (WriteConsoleRequest->UsingStaticBuffer &&
        WriteConsoleRequest->NumBytes <= sizeof(WriteConsoleRequest->StaticBuffer))
    {
        /*
         * Adjust the internal pointer, because its old value points to
         * the static buffer in the original ApiMessage structure.
         */
        // WriteConsoleRequest->Buffer = WriteConsoleRequest->StaticBuffer;
        Buffer = WriteConsoleRequest->StaticBuffer;
    }
    else
    {
        Buffer = WriteConsoleRequest->Buffer;
    }

    DPRINT("Calling ConDrvWriteConsole\n");
    Status = ConDrvWriteConsole(ScreenBuffer->Header.Console,
                                ScreenBuffer,
                                WriteConsoleRequest->Unicode,
                                Buffer,
                                WriteConsoleRequest->NumBytes / CharSize, // NrCharactersToWrite
                                &NrCharactersWritten);
    DPRINT("ConDrvWriteConsole returned (%d ; Status = 0x%08x)\n",
           NrCharactersWritten, Status);

    if (Status == STATUS_PENDING)
    {
        if (CreateWaitBlock)
        {
            PCONSRV_CONSOLE Console = (PCONSRV_CONSOLE)ScreenBuffer->Header.Console;

            if (!CsrCreateWait(&Console->WriteWaitQueue,
                               WriteConsoleThread,
                               ClientThread,
                               ApiMessage,
                               NULL))
            {
                /* Fail */
                Status = STATUS_NO_MEMORY;
                goto Quit;
            }
        }

        /* Wait until we un-pause the console */
        // Status = STATUS_PENDING;
    }
    else
    {
        /* We read all what we wanted. Set the number of bytes written. */
        WriteConsoleRequest->NumBytes = NrCharactersWritten * CharSize;
    }

Quit:
    ConSrvReleaseScreenBuffer(ScreenBuffer, FALSE);
    return Status;
}


/* TEXT OUTPUT APIS ***********************************************************/

NTSTATUS NTAPI
ConDrvReadConsoleOutput(IN PCONSOLE Console,
                        IN PTEXTMODE_SCREEN_BUFFER Buffer,
                        IN BOOLEAN Unicode,
                        OUT PCHAR_INFO CharInfo/*Buffer*/,
                        IN OUT PSMALL_RECT ReadRegion);
/* API_NUMBER: ConsolepReadConsoleOutput */
CON_API(SrvReadConsoleOutput,
        CONSOLE_READOUTPUT, ReadOutputRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;
    ULONG NumCells;
    ULONGLONG NumCells64;
    PCHAR_INFO CharInfo;

    /* The region is the client's: a product in 32 bits can wrap to "one cell" and pick the static buffer */
    NumCells64 = (ULONGLONG)ConioRectWidth(&ReadOutputRequest->ReadRegion) *
                 (ULONGLONG)ConioRectHeight(&ReadOutputRequest->ReadRegion);
    if (NumCells64 > MAXULONG / sizeof(CHAR_INFO))
        return STATUS_INVALID_PARAMETER;
    NumCells = (ULONG)NumCells64;

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than one
     * cell is read. Otherwise a new buffer is used.
     * The client-side expects that we know this behaviour.
     */
    if (NumCells <= 1)
    {
        /*
         * Adjust the internal pointer, because its old value points to
         * the static buffer in the original ApiMessage structure.
         */
        // ReadOutputRequest->CharInfo = &ReadOutputRequest->StaticBuffer;
        CharInfo = &ReadOutputRequest->StaticBuffer;
    }
    else
    {
        if (!CsrValidateMessageBuffer(ApiMessage,
                                      (PVOID*)&ReadOutputRequest->CharInfo,
                                      NumCells,
                                      sizeof(CHAR_INFO)))
        {
            return STATUS_INVALID_PARAMETER;
        }

        CharInfo = ReadOutputRequest->CharInfo;
    }

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     ReadOutputRequest->OutputHandle,
                                     &Buffer, GENERIC_READ, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvReadConsoleOutput((PCONSOLE)Console,
                                     Buffer,
                                     ReadOutputRequest->Unicode,
                                     CharInfo,
                                     &ReadOutputRequest->ReadRegion);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

/* TRUE for conhost.exe in the system directory, on the console that was made for it */
BOOL
ConSrvIsPseudoConsoleHost(IN PCONSRV_CONSOLE Console,
                          IN PCONSOLE_PROCESS_DATA ProcessData)
{
    struct
    {
        UNICODE_STRING Name;
        WCHAR Buffer[MAX_PATH];
    } Image;
    WCHAR HostPath[MAX_PATH];
    UNICODE_STRING HostName;

    if (ConSrvGetConsoleLeaderProcess(Console) != ProcessData)
        return FALSE;

    /* The name of the file that was mapped, the process cannot change it */
    if (!NT_SUCCESS(NtQueryInformationProcess(ProcessData->Process->ProcessHandle,
                                              ProcessImageFileNameWin32,
                                              &Image, sizeof(Image), NULL)) ||
        FAILED(StringCchPrintfW(HostPath, ARRAYSIZE(HostPath), L"%s\\System32\\conhost.exe",
                                SharedUserData->NtSystemRoot)))
    {
        return FALSE;
    }
    RtlInitUnicodeString(&HostName, HostPath);
    return RtlEqualUnicodeString(&Image.Name, &HostName, TRUE);
}

/*
 * API_NUMBER: ConsolepGetScrollback
 *
 * Rows that scrolled off the top of a text-mode buffer, for a headless console host. With
 * CONSOLE_SCROLLBACK_ENABLE the buffer starts to keep its last CONSOLE_SCROLLBACK_ROWS rows
 * scrolled off (rows are numbered, Total counts them). The call returns Count rows from number
 * First on (rows no longer kept are skipped: First says where the rows start), and tells with
 * CONSOLE_SCROLLBACK_ENABLED whether this buffer keeps them. CONSOLE_SCROLLBACK_SCREEN and
 * CONSOLE_SCROLLBACK_MOVED ask for something else, see conmsg.h.
 *
 * CONSOLE_SCROLLBACK_HOST: the caller is the host of a pseudoconsole, and this console has the
 * size of its terminal from now on, also when it has no window. Only conhost.exe of the system
 * may say so, for the console that was made for it.
 */
CON_API(SrvGetConsoleScrollback,
        CONSOLE_SCROLLBACK, ScrollbackRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;
    ULONG Width, Height, Count = 0;
    ULONGLONG First, Oldest;
    ULONG Asked = ScrollbackRequest->Flags;

    /* One thing at a time, and no rows with the number of moved rows */
    if (ScrollbackRequest->Count > CONSOLE_SCROLLBACK_ROWS ||
        (Asked != 0 && Asked != CONSOLE_SCROLLBACK_ENABLE && Asked != CONSOLE_SCROLLBACK_HOST &&
         Asked != CONSOLE_SCROLLBACK_SCREEN && Asked != CONSOLE_SCROLLBACK_MOVED) ||
        (Asked == CONSOLE_SCROLLBACK_MOVED && ScrollbackRequest->Count != 0))
        return STATUS_INVALID_PARAMETER;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     ScrollbackRequest->OutputHandle,
                                     &Buffer, GENERIC_READ, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    if (Asked == CONSOLE_SCROLLBACK_HOST)
    {
        if (!ConSrvIsPseudoConsoleHost(Console, ProcessData))
        {
            Status = STATUS_ACCESS_DENIED;
            goto Quit;
        }
        Console->FixedSize = FALSE;
        Console->Hosted = TRUE;
        Console->TitlePending = TRUE;
    }

    Width = Buffer->ScreenBufferSize.X;
    if (ScrollbackRequest->Count)
    {
        /* The rows travel in the capture buffer, validated for the width the caller expects */
        if (ScrollbackRequest->Width != Width ||
            !CsrValidateMessageBuffer(ApiMessage,
                                      (PVOID*)&ScrollbackRequest->CharInfo,
                                      ScrollbackRequest->Count * Width,
                                      sizeof(CHAR_INFO)))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Quit;
        }
    }

    if (Asked == CONSOLE_SCROLLBACK_ENABLE && !Buffer->Vt.InAltBuffer &&
        Width <= CONSOLE_SCROLLBACK_MAX_WIDTH &&
        (!Buffer->ScrollRows || Buffer->ScrollWidth != Width))
    {
        /* The memory a console (and the server) may spend on rows and colors is limited */
        if (!ConioEnableScrollback(Buffer, Width))
        {
            Status = STATUS_NO_MEMORY;
            goto Quit;
        }
    }

    ScrollbackRequest->Flags = (Buffer->ScrollRows && Buffer->ScrollWidth == Width) ? CONSOLE_SCROLLBACK_ENABLED : 0;
    if (ConioExtIsUsable(Buffer) || Buffer->ScrollExt)
        ScrollbackRequest->Flags |= CONSOLE_SCROLLBACK_EXTCOLORS;
    ScrollbackRequest->Width = Width;
    ScrollbackRequest->Total = Buffer->ScrollTotal;
    First = ScrollbackRequest->First;
    if (Asked == CONSOLE_SCROLLBACK_MOVED)
    {
        First = Buffer->ScrollMoved;
    }
    else if (Asked == CONSOLE_SCROLLBACK_SCREEN)
    {
        Height = Buffer->ScreenBufferSize.Y;
        while (First < Height && Count < ScrollbackRequest->Count && First + Count < Height)
        {
            RtlCopyMemory(&ScrollbackRequest->CharInfo[(SIZE_T)Count * Width],
                          ConioCoordToPointer(Buffer, 0, (ULONG)First + Count),
                          Width * sizeof(CHAR_INFO));
            ++Count;
        }
    }
    else if (ScrollbackRequest->Flags & CONSOLE_SCROLLBACK_ENABLED)
    {
        Oldest = ConioOldestScrolledRow(Buffer);
        if (First < Oldest) First = Oldest;
        while (Count < ScrollbackRequest->Count && First + Count < Buffer->ScrollTotal)
        {
            RtlCopyMemory(&ScrollbackRequest->CharInfo[(SIZE_T)Count * Width],
                          &Buffer->ScrollRows[(SIZE_T)((ULONG)(First + Count) & (CONSOLE_SCROLLBACK_ROWS - 1)) * Width],
                          Width * sizeof(CHAR_INFO));
            ++Count;
        }
    }
    ScrollbackRequest->First = First;
    ScrollbackRequest->Count = Count;

Quit:
    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

/*
 * API_NUMBER: ConsolepGetExtColors
 *
 * The 256-color and 24-bit colors of Count rows of a text-mode buffer (see conmsg.h), for a
 * headless console host: rows of the screen buffer from row First, or with
 * CONSOLE_EXTCOLORS_SCROLLBACK rows scrolled off the top from number First on (as the rows of
 * ConsolepGetScrollback). Count comes back as the rows that have colors: 0 for a buffer that
 * never received any, and the cells are not touched then.
 */
CON_API(SrvGetConsoleExtColors,
        CONSOLE_EXTCOLORS, ExtColorsRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;
    ULONG Width, Height, Count = 0;
    ULONGLONG First = ExtColorsRequest->First;

    if (ExtColorsRequest->Count > CONSOLE_EXTCOLORS_ROWS_MAX ||
        (ExtColorsRequest->Flags & ~CONSOLE_EXTCOLORS_SCROLLBACK))
        return STATUS_INVALID_PARAMETER;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     ExtColorsRequest->OutputHandle,
                                     &Buffer, GENERIC_READ, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Width  = Buffer->ScreenBufferSize.X;
    Height = Buffer->ScreenBufferSize.Y;
    if (ExtColorsRequest->Count)
    {
        /* The colors travel in the capture buffer, validated for the width the caller expects */
        if (ExtColorsRequest->Width != Width ||
            (ULONGLONG)ExtColorsRequest->Count * Width > CONSOLE_EXTCOLORS_CELLS_MAX ||
            !CsrValidateMessageBuffer(ApiMessage,
                                      (PVOID*)&ExtColorsRequest->Cells,
                                      ExtColorsRequest->Count * Width,
                                      sizeof(CONSOLE_EXT_CELL)))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Quit;
        }
    }

    if (ExtColorsRequest->Flags & CONSOLE_EXTCOLORS_SCROLLBACK)
    {
        if (Buffer->ScrollRows && Buffer->ScrollExt && Buffer->ScrollWidth == Width)
        {
            ULONGLONG Oldest = ConioOldestScrolledRow(Buffer);

            if (First < Oldest) First = Oldest;
            while (Count < ExtColorsRequest->Count && First + Count < Buffer->ScrollTotal)
            {
                RtlCopyMemory(&ExtColorsRequest->Cells[(SIZE_T)Count * Width],
                              &Buffer->ScrollExt[(SIZE_T)((ULONG)(First + Count) & (CONSOLE_SCROLLBACK_ROWS - 1)) * Width],
                              Width * sizeof(CONSOLE_EXT_CELL));
                ++Count;
            }
        }
    }
    else if (ConioExtIsUsable(Buffer) && First < Height)
    {
        while (Count < ExtColorsRequest->Count && First + Count < Height)
        {
            RtlCopyMemory(&ExtColorsRequest->Cells[(SIZE_T)Count * Width],
                          &Buffer->ExtCells[ConioCoordToPointer(Buffer, 0, (ULONG)First + Count) - Buffer->Buffer],
                          Width * sizeof(CONSOLE_EXT_CELL));
            ++Count;
        }
    }
    ExtColorsRequest->First = First;
    ExtColorsRequest->Width = Width;
    ExtColorsRequest->Count = Count;

Quit:
    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvWriteConsoleOutput(IN PCONSOLE Console,
                         IN PTEXTMODE_SCREEN_BUFFER Buffer,
                         IN BOOLEAN Unicode,
                         IN PCHAR_INFO CharInfo/*Buffer*/,
                         IN OUT PSMALL_RECT WriteRegion);
/* API_NUMBER: ConsolepWriteConsoleOutput */
CON_API(SrvWriteConsoleOutput,
        CONSOLE_WRITEOUTPUT, WriteOutputRequest)
{
    NTSTATUS Status;
    PCSR_PROCESS Process = CsrGetClientThread()->Process;
    // PCONSOLE_PROCESS_DATA ProcessData = ConsoleGetPerProcessData(Process);
    PTEXTMODE_SCREEN_BUFFER Buffer;
    ULONG NumCells;
    ULONGLONG NumCells64;
    PCHAR_INFO CharInfo;

    /* The region is the client's: a product in 32 bits can wrap to "one cell" and pick the static buffer */
    NumCells64 = (ULONGLONG)ConioRectWidth(&WriteOutputRequest->WriteRegion) *
                 (ULONGLONG)ConioRectHeight(&WriteOutputRequest->WriteRegion);
    if (NumCells64 > MAXULONG / sizeof(CHAR_INFO))
        return STATUS_INVALID_PARAMETER;
    NumCells = (ULONG)NumCells64;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     WriteOutputRequest->OutputHandle,
                                     &Buffer, GENERIC_WRITE, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    /*
     * Validate the message buffer if we do not use a process' heap buffer
     * (CsrAllocateCaptureBuffer succeeded because we haven't allocated
     * a too large (>= 64 kB, size of the CSR heap) data buffer).
     */
    if (!WriteOutputRequest->UseVirtualMemory)
    {
        /*
         * For optimization purposes, Windows (and hence ReactOS, too, for
         * compatibility reasons) uses a static buffer if no more than one
         * cell is written. Otherwise a new buffer is used.
         * The client-side expects that we know this behaviour.
         */
        if (NumCells <= 1)
        {
            /*
             * Adjust the internal pointer, because its old value points to
             * the static buffer in the original ApiMessage structure.
             */
            // WriteOutputRequest->CharInfo = &WriteOutputRequest->StaticBuffer;
            CharInfo = &WriteOutputRequest->StaticBuffer;
        }
        else
        {
            if (!CsrValidateMessageBuffer(ApiMessage,
                                          (PVOID*)&WriteOutputRequest->CharInfo,
                                          NumCells,
                                          sizeof(CHAR_INFO)))
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Quit;
            }

            CharInfo = WriteOutputRequest->CharInfo;
        }
    }
    else
    {
        /*
         * This was not the case: we use a heap buffer. Retrieve its contents.
         */
        ULONG Size = NumCells * sizeof(CHAR_INFO);

        CharInfo = ConsoleAllocHeap(HEAP_ZERO_MEMORY, Size);
        if (CharInfo == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Quit;
        }

        Status = NtReadVirtualMemory(Process->ProcessHandle,
                                     WriteOutputRequest->CharInfo,
                                     CharInfo,
                                     Size,
                                     NULL);
        if (!NT_SUCCESS(Status))
        {
            ConsoleFreeHeap(CharInfo);
            // Status = STATUS_NO_MEMORY;
            goto Quit;
        }
    }

    Status = ConDrvWriteConsoleOutput((PCONSOLE)Console,
                                      Buffer,
                                      WriteOutputRequest->Unicode,
                                      CharInfo,
                                      &WriteOutputRequest->WriteRegion);

    /* Free the temporary buffer if we used the process' heap buffer */
    if (WriteOutputRequest->UseVirtualMemory && CharInfo)
        ConsoleFreeHeap(CharInfo);

Quit:
    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

/* API_NUMBER: ConsolepWriteConsole */
CON_API(SrvWriteConsole,
        CONSOLE_WRITECONSOLE, WriteConsoleRequest)
{
    NTSTATUS Status;

    DPRINT("SrvWriteConsole\n");

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than eighty
     * bytes are written. Otherwise a new buffer is used.
     * The client-side expects that we know this behaviour.
     */
    if (WriteConsoleRequest->UsingStaticBuffer &&
        WriteConsoleRequest->NumBytes <= sizeof(WriteConsoleRequest->StaticBuffer))
    {
        /*
         * Adjust the internal pointer, because its old value points to
         * the static buffer in the original ApiMessage structure.
         */
        // WriteConsoleRequest->Buffer = WriteConsoleRequest->StaticBuffer;
    }
    else
    {
        if (!CsrValidateMessageBuffer(ApiMessage,
                                      (PVOID)&WriteConsoleRequest->Buffer,
                                      WriteConsoleRequest->NumBytes,
                                      sizeof(BYTE)))
        {
            return STATUS_INVALID_PARAMETER;
        }
    }

    Status = DoWriteConsole(ApiMessage, CsrGetClientThread(), TRUE);

    if (Status == STATUS_PENDING) *ReplyCode = CsrReplyPending;

    return Status;
}

NTSTATUS NTAPI
ConDrvReadConsoleOutputString(IN PCONSOLE Console,
                              IN PTEXTMODE_SCREEN_BUFFER Buffer,
                              IN CODE_TYPE CodeType,
                              OUT PVOID StringBuffer,
                              IN ULONG NumCodesToRead,
                              IN PCOORD ReadCoord,
                              // OUT PCOORD EndCoord,
                              OUT PULONG NumCodesRead OPTIONAL);
/* API_NUMBER: ConsolepReadConsoleOutputString */
CON_API(SrvReadConsoleOutputString,
        CONSOLE_READOUTPUTCODE, ReadOutputCodeRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;
    ULONG CodeSize;
    PVOID pCode;

    switch (ReadOutputCodeRequest->CodeType)
    {
        case CODE_ASCII:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, AsciiChar);
            break;

        case CODE_UNICODE:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, UnicodeChar);
            break;

        case CODE_ATTRIBUTE:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, Attribute);
            break;

        default:
            return STATUS_INVALID_PARAMETER;
    }

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than eighty
     * bytes are read. Otherwise a new buffer is used.
     * The client-side expects that we know this behaviour.
     */
    if ((ULONGLONG)ReadOutputCodeRequest->NumCodes * CodeSize <= sizeof(ReadOutputCodeRequest->CodeStaticBuffer))
    {
        /*
         * Adjust the internal pointer, because its old value points to
         * the static buffer in the original ApiMessage structure.
         */
        // ReadOutputCodeRequest->pCode = ReadOutputCodeRequest->CodeStaticBuffer;
        pCode = ReadOutputCodeRequest->CodeStaticBuffer;
    }
    else
    {
        if (!CsrValidateMessageBuffer(ApiMessage,
                                      (PVOID*)&ReadOutputCodeRequest->pCode,
                                      ReadOutputCodeRequest->NumCodes,
                                      CodeSize))
        {
            return STATUS_INVALID_PARAMETER;
        }

        pCode = ReadOutputCodeRequest->pCode;
    }

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     ReadOutputCodeRequest->OutputHandle,
                                     &Buffer, GENERIC_READ, TRUE);
    if (!NT_SUCCESS(Status))
    {
        ReadOutputCodeRequest->NumCodes = 0;
        return Status;
    }

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvReadConsoleOutputString((PCONSOLE)Console,
                                           Buffer,
                                           ReadOutputCodeRequest->CodeType,
                                           pCode,
                                           ReadOutputCodeRequest->NumCodes,
                                           &ReadOutputCodeRequest->Coord,
                                           // &ReadOutputCodeRequest->EndCoord,
                                           &ReadOutputCodeRequest->NumCodes);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvWriteConsoleOutputString(IN PCONSOLE Console,
                               IN PTEXTMODE_SCREEN_BUFFER Buffer,
                               IN CODE_TYPE CodeType,
                               IN PVOID StringBuffer,
                               IN ULONG NumCodesToWrite,
                               IN PCOORD WriteCoord,
                               OUT PCOORD EndCoord,
                               OUT PULONG NumCodesWritten OPTIONAL);
/* API_NUMBER: ConsolepWriteConsoleOutputString */
CON_API(SrvWriteConsoleOutputString,
        CONSOLE_WRITEOUTPUTCODE, WriteOutputCodeRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;
    ULONG CodeSize;
    PVOID pCode;
    COORD EndCoord;

    switch (WriteOutputCodeRequest->CodeType)
    {
        case CODE_ASCII:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, AsciiChar);
            break;

        case CODE_UNICODE:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, UnicodeChar);
            break;

        case CODE_ATTRIBUTE:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, Attribute);
            break;

        default:
            return STATUS_INVALID_PARAMETER;
    }

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than eighty
     * bytes are written. Otherwise a new buffer is used.
     * The client-side expects that we know this behaviour.
     */
    if ((ULONGLONG)WriteOutputCodeRequest->NumCodes * CodeSize <= sizeof(WriteOutputCodeRequest->CodeStaticBuffer))
    {
        /*
         * Adjust the internal pointer, because its old value points to
         * the static buffer in the original ApiMessage structure.
         */
        // WriteOutputCodeRequest->pCode = WriteOutputCodeRequest->CodeStaticBuffer;
        pCode = WriteOutputCodeRequest->CodeStaticBuffer;
    }
    else
    {
        if (!CsrValidateMessageBuffer(ApiMessage,
                                      (PVOID*)&WriteOutputCodeRequest->pCode,
                                      WriteOutputCodeRequest->NumCodes,
                                      CodeSize))
        {
            return STATUS_INVALID_PARAMETER;
        }

        pCode = WriteOutputCodeRequest->pCode;
    }

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     WriteOutputCodeRequest->OutputHandle,
                                     &Buffer, GENERIC_WRITE, TRUE);
    if (!NT_SUCCESS(Status))
    {
        WriteOutputCodeRequest->NumCodes = 0;
        return Status;
    }

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvWriteConsoleOutputString((PCONSOLE)Console,
                                            Buffer,
                                            WriteOutputCodeRequest->CodeType,
                                            pCode,
                                            WriteOutputCodeRequest->NumCodes,
                                            &WriteOutputCodeRequest->Coord,
                                            &EndCoord,
                                            &WriteOutputCodeRequest->NumCodes);

    /* The reply carries the cell that follows the last one written (the starting point was only for the request) */
    WriteOutputCodeRequest->Coord = EndCoord;

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvFillConsoleOutput(IN PCONSOLE Console,
                        IN PTEXTMODE_SCREEN_BUFFER Buffer,
                        IN CODE_TYPE CodeType,
                        IN CODE_ELEMENT Code,
                        IN ULONG NumCodesToWrite,
                        IN PCOORD WriteCoord,
                        OUT PULONG NumCodesWritten OPTIONAL);
/* API_NUMBER: ConsolepFillConsoleOutput */
CON_API(SrvFillConsoleOutput,
        CONSOLE_FILLOUTPUTCODE, FillOutputRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;
    CODE_TYPE CodeType = FillOutputRequest->CodeType;

    if ( (CodeType != CODE_ASCII    ) &&
         (CodeType != CODE_UNICODE  ) &&
         (CodeType != CODE_ATTRIBUTE) )
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     FillOutputRequest->OutputHandle,
                                     &Buffer, GENERIC_WRITE, TRUE);
    if (!NT_SUCCESS(Status))
    {
        FillOutputRequest->NumCodes = 0;
        return Status;
    }

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvFillConsoleOutput((PCONSOLE)Console,
                                     Buffer,
                                     CodeType,
                                     FillOutputRequest->Code,
                                     FillOutputRequest->NumCodes,
                                     &FillOutputRequest->WriteCoord,
                                     &FillOutputRequest->NumCodes);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvGetConsoleScreenBufferInfo(IN  PCONSOLE Console,
                                 IN  PTEXTMODE_SCREEN_BUFFER Buffer,
                                 OUT PCOORD ScreenBufferSize,
                                 OUT PCOORD CursorPosition,
                                 OUT PCOORD ViewOrigin,
                                 OUT PCOORD ViewSize,
                                 OUT PCOORD MaximumViewSize,
                                 OUT PWORD  Attributes);
/* API_NUMBER: ConsolepGetScreenBufferInfo */
CON_API(SrvGetConsoleScreenBufferInfo,
        CONSOLE_GETSCREENBUFFERINFO, ScreenBufferInfoRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     ScreenBufferInfoRequest->OutputHandle,
                                     &Buffer, GENERIC_READ, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvGetConsoleScreenBufferInfo((PCONSOLE)Console,
                                              Buffer,
                                              &ScreenBufferInfoRequest->ScreenBufferSize,
                                              &ScreenBufferInfoRequest->CursorPosition,
                                              &ScreenBufferInfoRequest->ViewOrigin,
                                              &ScreenBufferInfoRequest->ViewSize,
                                              &ScreenBufferInfoRequest->MaximumViewSize,
                                              &ScreenBufferInfoRequest->Attributes);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvSetConsoleTextAttribute(IN PCONSOLE Console,
                              IN PTEXTMODE_SCREEN_BUFFER Buffer,
                              IN WORD Attributes);
/* API_NUMBER: ConsolepSetTextAttribute */
CON_API(SrvSetConsoleTextAttribute,
        CONSOLE_SETTEXTATTRIB, SetTextAttribRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     SetTextAttribRequest->OutputHandle,
                                     &Buffer, GENERIC_WRITE, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvSetConsoleTextAttribute((PCONSOLE)Console,
                                           Buffer,
                                           SetTextAttribRequest->Attributes);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvSetConsoleScreenBufferSize(IN PCONSOLE Console,
                                 IN PTEXTMODE_SCREEN_BUFFER Buffer,
                                 IN PCOORD Size);
/* API_NUMBER: ConsolepSetScreenBufferSize */
CON_API(SrvSetConsoleScreenBufferSize,
        CONSOLE_SETSCREENBUFFERSIZE, SetScreenBufferSizeRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     SetScreenBufferSizeRequest->OutputHandle,
                                     &Buffer, GENERIC_WRITE, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    /* The buffer of a console without a window keeps its size, also when the size asked for is the one it has */
    if (Console->FixedSize)
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        Status = ConDrvSetConsoleScreenBufferSize((PCONSOLE)Console,
                                                  Buffer,
                                                  &SetScreenBufferSizeRequest->Size);
    }

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvScrollConsoleScreenBuffer(IN PCONSOLE Console,
                                IN PTEXTMODE_SCREEN_BUFFER Buffer,
                                IN BOOLEAN Unicode,
                                IN PSMALL_RECT ScrollRectangle,
                                IN BOOLEAN UseClipRectangle,
                                IN PSMALL_RECT ClipRectangle OPTIONAL,
                                IN PCOORD DestinationOrigin,
                                IN CHAR_INFO FillChar);
/* API_NUMBER: ConsolepScrollScreenBuffer */
CON_API(SrvScrollConsoleScreenBuffer,
        CONSOLE_SCROLLSCREENBUFFER, ScrollScreenBufferRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;

    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     ScrollScreenBufferRequest->OutputHandle,
                                     &Buffer, GENERIC_WRITE, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvScrollConsoleScreenBuffer((PCONSOLE)Console,
                                             Buffer,
                                             ScrollScreenBufferRequest->Unicode,
                                             &ScrollScreenBufferRequest->ScrollRectangle,
                                             ScrollScreenBufferRequest->UseClipRectangle,
                                             &ScrollScreenBufferRequest->ClipRectangle,
                                             &ScrollScreenBufferRequest->DestinationOrigin,
                                             ScrollScreenBufferRequest->Fill);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvSetConsoleWindowInfo(IN PCONSOLE Console,
                           IN PTEXTMODE_SCREEN_BUFFER Buffer,
                           IN BOOLEAN Absolute,
                           IN PSMALL_RECT WindowRect);
/* API_NUMBER: ConsolepSetWindowInfo */
CON_API(SrvSetConsoleWindowInfo,
        CONSOLE_SETWINDOWINFO, SetWindowInfoRequest)
{
    NTSTATUS Status;
    // PCONSOLE_SCREEN_BUFFER Buffer;
    PTEXTMODE_SCREEN_BUFFER Buffer;

    DPRINT("SrvSetConsoleWindowInfo(0x%08x, %d, {L%d, T%d, R%d, B%d}) called\n",
            SetWindowInfoRequest->OutputHandle, SetWindowInfoRequest->Absolute,
            SetWindowInfoRequest->WindowRect.Left ,
            SetWindowInfoRequest->WindowRect.Top  ,
            SetWindowInfoRequest->WindowRect.Right,
            SetWindowInfoRequest->WindowRect.Bottom);

    // ConSrvGetScreenBuffer
    Status = ConSrvGetTextModeBuffer(ProcessData,
                                     SetWindowInfoRequest->OutputHandle,
                                     &Buffer, GENERIC_READ, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvSetConsoleWindowInfo((PCONSOLE)Console,
                                        Buffer,
                                        SetWindowInfoRequest->Absolute,
                                        &SetWindowInfoRequest->WindowRect);

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

/*
 * The buffer for the two requests below. A handle that is good but was not opened for
 * the access they need is denied, unlike with the older requests (Windows 10 measured).
 */
static NTSTATUS
ConSrvGetInfoExBuffer(IN PCONSOLE_PROCESS_DATA ProcessData,
                      IN HANDLE Handle,
                      OUT PTEXTMODE_SCREEN_BUFFER* Buffer,
                      IN ULONG Access)
{
    NTSTATUS Status = ConSrvGetTextModeBuffer(ProcessData, Handle, Buffer, Access, TRUE);

    if (Status == STATUS_INVALID_HANDLE &&
        NT_SUCCESS(ConSrvGetTextModeBuffer(ProcessData, Handle, Buffer, GENERIC_READ | GENERIC_WRITE, TRUE)))
    {
        ConSrvReleaseScreenBuffer(*Buffer, TRUE);
        Status = STATUS_ACCESS_DENIED;
    }
    return Status;
}

/* API_NUMBER: ConsolepGetScreenBufferInfoEx */
CON_API(SrvGetConsoleScreenBufferInfoEx,
        CONSOLE_SCREENBUFFERINFOEX, ScreenBufferInfoExRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;
    COORD ViewOrigin, ViewSize;

    Status = ConSrvGetInfoExBuffer(ProcessData, ScreenBufferInfoExRequest->OutputHandle, &Buffer, GENERIC_READ);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    Status = ConDrvGetConsoleScreenBufferInfo((PCONSOLE)Console,
                                              Buffer,
                                              &ScreenBufferInfoExRequest->ScreenBufferSize,
                                              &ScreenBufferInfoExRequest->CursorPosition,
                                              &ViewOrigin,
                                              &ViewSize,
                                              &ScreenBufferInfoExRequest->MaximumViewSize,
                                              &ScreenBufferInfoExRequest->Attributes);
    if (NT_SUCCESS(Status))
    {
        ScreenBufferInfoExRequest->WindowRect.Left   = ViewOrigin.X;
        ScreenBufferInfoExRequest->WindowRect.Top    = ViewOrigin.Y;
        ScreenBufferInfoExRequest->WindowRect.Right  = ViewOrigin.X + ViewSize.X - 1;
        ScreenBufferInfoExRequest->WindowRect.Bottom = ViewOrigin.Y + ViewSize.Y - 1;
        ScreenBufferInfoExRequest->PopupAttributes   = Buffer->PopupDefaultAttrib;
        RtlCopyMemory(ScreenBufferInfoExRequest->ColorTable, Console->Colors,
                      sizeof(ScreenBufferInfoExRequest->ColorTable));
    }

    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

/* Gives the window another size where it is, or as near as the buffer allows */
static NTSTATUS
ConSrvSetWindowSize(IN PCONSRV_CONSOLE Console,
                    IN PTEXTMODE_SCREEN_BUFFER Buffer,
                    IN SHORT Columns,
                    IN SHORT Rows)
{
    SMALL_RECT Rect;

    if (Columns == Buffer->ViewSize.X && Rows == Buffer->ViewSize.Y)
        return STATUS_SUCCESS;

    Rect.Left   = min(Buffer->ViewOrigin.X, Buffer->ScreenBufferSize.X - Columns);
    Rect.Top    = min(Buffer->ViewOrigin.Y, Buffer->ScreenBufferSize.Y - Rows);
    Rect.Right  = Rect.Left + Columns - 1;
    Rect.Bottom = Rect.Top + Rows - 1;
    return ConDrvSetConsoleWindowInfo((PCONSOLE)Console, Buffer, TRUE, &Rect);
}

/* What stays of attributes: not the two flags for the halves of a wide character, and not 0x2000 (Windows 10 measured) */
#define INFOEX_ATTRIBUTES   ((WORD)~(COMMON_LVB_SBCSDBCS | 0x2000))

/*
 * API_NUMBER: ConsolepSetScreenBufferInfoEx
 *
 * As measured on Windows 10: the window keeps its place and its width, and gets Bottom - Top
 * rows, so with the rectangle that the Get request returned it loses a row. The largest
 * window size is a limit for that. In a pseudoconsole the buffer takes the size of the window.
 * The cursor stays, and the text keeps its attributes. The colors are those of the console,
 * the attributes those of the buffer.
 */
CON_API(SrvSetConsoleScreenBufferInfoEx,
        CONSOLE_SCREENBUFFERINFOEX, ScreenBufferInfoExRequest)
{
    NTSTATUS Status;
    PTEXTMODE_SCREEN_BUFFER Buffer;
    COORD Size = ScreenBufferInfoExRequest->ScreenBufferSize, Largest;
    LONG Columns, Rows;

    Status = ConSrvGetInfoExBuffer(ProcessData, ScreenBufferInfoExRequest->OutputHandle, &Buffer, GENERIC_WRITE);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Buffer->Header.Console);

    if (Size.X <= 0 || Size.Y <= 0 ||
        (Console->FixedSize && (Size.X != Buffer->ScreenBufferSize.X || Size.Y != Buffer->ScreenBufferSize.Y)))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    if (!Console->FixedSize)
    {
        Columns = Buffer->ReportedView.X ? Buffer->ReportedView.X : Buffer->ViewSize.X;
        Rows = (LONG)ScreenBufferInfoExRequest->WindowRect.Bottom - ScreenBufferInfoExRequest->WindowRect.Top;
        Rows = min(Rows, ScreenBufferInfoExRequest->MaximumViewSize.Y);
        /* There is no window without rows: it stays as it is */
        if (Rows <= 0) Rows = Buffer->ReportedView.X ? Buffer->ReportedView.Y : Buffer->ViewSize.Y;
        TermGetLargestConsoleWindowSize(Console, &Largest);
        Columns = min(Columns, Largest.X);
        Rows    = min(Rows, Largest.Y);
        if (Console->Hosted)
        {
            Size.X = (SHORT)Columns;
            Size.Y = (SHORT)Rows;
        }
        Columns = min(Columns, Size.X);
        Rows    = min(Rows, Size.Y);

        /* The window is never larger than the buffer: what gets smaller comes first */
        Status = ConSrvSetWindowSize(Console, Buffer,
                                     (SHORT)min(Columns, Buffer->ViewSize.X), (SHORT)min(Rows, Buffer->ViewSize.Y));
        if (NT_SUCCESS(Status) &&
            (Size.X != Buffer->ScreenBufferSize.X || Size.Y != Buffer->ScreenBufferSize.Y))
        {
            Status = ConDrvSetConsoleScreenBufferSize((PCONSOLE)Console, Buffer, &Size);
        }
        if (NT_SUCCESS(Status))
            Status = ConSrvSetWindowSize(Console, Buffer, (SHORT)Columns, (SHORT)Rows);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    ConDrvSetConsoleTextAttribute((PCONSOLE)Console, Buffer, ScreenBufferInfoExRequest->Attributes & INFOEX_ATTRIBUTES);
    Buffer->PopupDefaultAttrib = ScreenBufferInfoExRequest->PopupAttributes & INFOEX_ATTRIBUTES;

    if (RtlCompareMemory(Console->Colors, ScreenBufferInfoExRequest->ColorTable,
                         sizeof(Console->Colors)) != sizeof(Console->Colors))
    {
        PCONSOLE_SCREEN_BUFFER Active = Console->ActiveBuffer;
        SMALL_RECT Region;

        RtlCopyMemory(Console->Colors, ScreenBufferInfoExRequest->ColorTable, sizeof(Console->Colors));
        if (GetType(Active) == TEXTMODE_BUFFER)
        {
            Region.Left   = Active->ViewOrigin.X;
            Region.Top    = Active->ViewOrigin.Y;
            Region.Right  = Region.Left + Active->ViewSize.X - 1;
            Region.Bottom = Region.Top + Active->ViewSize.Y - 1;
            TermDrawRegion(Console, &Region);
        }
    }

Quit:
    ConSrvReleaseScreenBuffer(Buffer, TRUE);
    return Status;
}

/* EOF */
