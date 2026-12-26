/*
 * PROJECT:     ReactOS Virtual DOS Machine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The menu and the palette of the console window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* INCLUDES *******************************************************************/

#include "ntvdm.h"

#include <subsys/csr/csr.h>
#include <subsys/win/conmsg.h>

/* FUNCTIONS ******************************************************************/

/* The calls of kernel32 for these fail, as on Windows 10. The console server has a request of its own for us */

HMENU
VdmConsoleMenuControl(
    _In_ HANDLE ConOutHandle,
    _In_ ULONG CmdIdLow,
    _In_ ULONG CmdIdHigh)
{
    CONSOLE_API_MESSAGE Message;
    PCONSOLE_MENUCONTROL Request = &Message.Data.MenuControlRequest;

    Request->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    Request->OutputHandle = ConOutHandle;
    Request->CmdIdLow = CmdIdLow;
    Request->CmdIdHigh = CmdIdHigh;
    Request->MenuHandle = NULL;
    CsrClientCallServer((PCSR_API_MESSAGE)&Message,
                        NULL,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepVdmMenuControl),
                        sizeof(*Request));
    return NT_SUCCESS(Message.Status) ? Request->MenuHandle : NULL;
}

BOOL
VdmSetConsolePalette(
    _In_ HANDLE ConOutHandle,
    _In_ HPALETTE PaletteHandle,
    _In_ UINT Usage)
{
    CONSOLE_API_MESSAGE Message;
    PCONSOLE_SETPALETTE Request = &Message.Data.SetPaletteRequest;

    Request->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    Request->OutputHandle = ConOutHandle;
    Request->PaletteHandle = PaletteHandle;
    Request->Usage = Usage;
    CsrClientCallServer((PCSR_API_MESSAGE)&Message,
                        NULL,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepVdmSetPalette),
                        sizeof(*Request));
    return NT_SUCCESS(Message.Status);
}

/* EOF */
