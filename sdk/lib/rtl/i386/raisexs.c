/*
 * PROJECT:     ReactOS Runtime Library (RTL)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Where RtlRaiseException finds no extended processor state to dispatch with
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* INCLUDES *****************************************************************/

#include <rtl.h>

/* FUNCTIONS ****************************************************************/

/*
 * RtlRaiseException (except_asm.s) calls this with the context it captured before it dispatches the exception.
 * User-mode ntdll links its own version (dll/ntdll/rtl/xcontext.c), which dispatches with the extended processor
 * state where the system enables it. This one, which this file alone provides so that a module defining its own
 * is not given a second one, serves the modules that have no such state to carry: the kernel and the static RTL
 * tests. It returns, and RtlRaiseException goes on with its context.
 */
VOID
NTAPI
RtlpRaiseExceptionExtended(
    _In_ PEXCEPTION_RECORD ExceptionRecord,
    _In_ PCONTEXT Context)
{
    UNREFERENCED_PARAMETER(ExceptionRecord);
    UNREFERENCED_PARAMETER(Context);
}

/* EOF */
