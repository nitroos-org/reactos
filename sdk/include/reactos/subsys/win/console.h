/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            include/reactos/subsys/win/console.h
 * PURPOSE:         Public definitions for Console API Clients
 * PROGRAMMERS:     Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#ifndef _CONSOLE_H
#define _CONSOLE_H

#pragma once

#define IsConsoleHandle(h)  \
    (((ULONG_PTR)(h) & 0x10000003) == 0x3)

/*
 * The real handle in the process behind a console handle: the console server
 * makes the value of a console handle from a handle to the object a wait on
 * the console handle waits for, with the two low bits set. The kernel ignores
 * those bits, so a wait made below kernel32 reaches this handle.
 */
#define ConsoleHandleWaitObject(h)  \
    ((HANDLE)((ULONG_PTR)(h) & ~(ULONG_PTR)0x3))

/* Console-reserved device "file" names */
#define CONSOLE_FILE_NAME           L"CON"
#define CONSOLE_INPUT_FILE_NAME     L"CONIN$"
#define CONSOLE_OUTPUT_FILE_NAME    L"CONOUT$"

#endif // _CONSOLE_H

/* EOF */
