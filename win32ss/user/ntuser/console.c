/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Console support functions for CONSRV
 * FILE:             win32ss/user/ntuser/console.c
 * PROGRAMMER:       Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserMisc);

/* The input level of each console window: the level of the process the console was made for, read when the console server first names that process
   (NtUserConsoleControl, NitroConsoleWindowCreator) and kept here, not in the window, so that no program can change it. It does not change when the console's
   leader changes later. Used under the USER lock. */
typedef struct _CONSOLE_LEVEL_RECORD
{
    LIST_ENTRY Link;
    HWND hWnd;
    ULONG Level;
} CONSOLE_LEVEL_RECORD, *PCONSOLE_LEVEL_RECORD;

#define TAG_CONLEVEL 'vLCU'

static LIST_ENTRY gConsoleLevels = { &gConsoleLevels, &gConsoleLevels };

static PCONSOLE_LEVEL_RECORD
IntConsoleLevelRecord(HWND hWnd)
{
    PLIST_ENTRY Entry;

    for (Entry = gConsoleLevels.Flink; Entry != &gConsoleLevels; Entry = Entry->Flink)
    {
        PCONSOLE_LEVEL_RECORD Record = CONTAINING_RECORD(Entry, CONSOLE_LEVEL_RECORD, Link);

        if (Record->hWnd == hWnd)
            return Record;
    }
    return NULL;
}

/* The level of the process that the console of Window was made for, or 0 if the console server has not named one */
ULONG
FASTCALL
IntConsoleWindowLevel(PWND Window)
{
    PCONSOLE_LEVEL_RECORD Record = IntConsoleLevelRecord(UserHMGetHandle(Window));

    return Record ? Record->Level : 0;
}

VOID
FASTCALL
IntConsoleWindowLevelForget(HWND hWnd)
{
    PCONSOLE_LEVEL_RECORD Record = IntConsoleLevelRecord(hWnd);

    if (!Record)
        return;
    RemoveEntryList(&Record->Link);
    ExFreePoolWithTag(Record, TAG_CONLEVEL);
}

NTSTATUS
APIENTRY
NtUserConsoleControl(
    IN CONSOLECONTROL ConsoleCtrl,
    IN PVOID ConsoleCtrlInfo,
    IN ULONG ConsoleCtrlInfoLength)
{
    NTSTATUS Status = STATUS_SUCCESS;

    /* Allow only the Console Server to perform this operation (via CSRSS) */
    if (PsGetCurrentProcess() != gpepCSRSS)
        return STATUS_ACCESS_DENIED;

    UserEnterExclusive();

    switch (ConsoleCtrl)
    {
        case ConsoleCtrlDesktopConsoleThread:
        {
            DESKTOP_CONSOLE_THREAD DesktopConsoleThreadInfo;
            PDESKTOP Desktop = NULL;
            ULONG_PTR OldThreadId;

            if (ConsoleCtrlInfoLength != sizeof(DesktopConsoleThreadInfo))
            {
                Status = STATUS_INFO_LENGTH_MISMATCH;
                break;
            }

            _SEH2_TRY
            {
                ProbeForWrite(ConsoleCtrlInfo, ConsoleCtrlInfoLength, sizeof(USHORT));
                DesktopConsoleThreadInfo = *(PDESKTOP_CONSOLE_THREAD)ConsoleCtrlInfo;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
                _SEH2_YIELD(break);
            }
            _SEH2_END;

            /* Reference the desktop */
            Status = ObReferenceObjectByHandle(DesktopConsoleThreadInfo.DesktopHandle,
                                               0,
                                               ExDesktopObjectType,
                                               UserMode,
                                               (PVOID*)&Desktop,
                                               NULL);
            if (!NT_SUCCESS(Status)) break;

            /* Save the old thread ID, it is always returned to the caller */
            OldThreadId = Desktop->dwConsoleThreadId;

            /* Set the new console input thread ID for this desktop if required */
            if (DesktopConsoleThreadInfo.ThreadId != (ULONG_PTR)INVALID_HANDLE_VALUE)
            {
                Desktop->dwConsoleThreadId = DesktopConsoleThreadInfo.ThreadId;
            }

            /* Always return the old thread ID */
            DesktopConsoleThreadInfo.ThreadId = OldThreadId;

            /* Dereference the desktop */
            ObDereferenceObject(Desktop);

            /* Return the information back to the caller */
            _SEH2_TRY
            {
                *(PDESKTOP_CONSOLE_THREAD)ConsoleCtrlInfo = DesktopConsoleThreadInfo;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            break;
        }

        case GuiConsoleWndClassAtom:
        {
            if (ConsoleCtrlInfoLength != sizeof(ATOM))
            {
                Status = STATUS_INFO_LENGTH_MISMATCH;
                break;
            }

            _SEH2_TRY
            {
                ProbeForRead(ConsoleCtrlInfo, ConsoleCtrlInfoLength, sizeof(USHORT));
                gaGuiConsoleWndClass = *(ATOM*)ConsoleCtrlInfo;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            break;
        }

        case NitroConsoleWindowCreator:
        {
            CONSOLE_WINDOW_CREATOR Info;
            PWND Window;
            PEPROCESS Process;
            PCONSOLE_LEVEL_RECORD Record;
            ULONG Level;

            if (ConsoleCtrlInfoLength != sizeof(Info))
            {
                Status = STATUS_INFO_LENGTH_MISMATCH;
                break;
            }

            _SEH2_TRY
            {
                ProbeForRead(ConsoleCtrlInfo, ConsoleCtrlInfoLength, sizeof(USHORT));
                Info = *(PCONSOLE_WINDOW_CREATOR)ConsoleCtrlInfo;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
                _SEH2_YIELD(break);
            }
            _SEH2_END;

            /* only a console window of the console server */
            Window = UserGetWindowObject(Info.hWnd);
            if (!Window || !(Window->head.pti->TIF_flags & TIF_CSRSSTHREAD) || Window->pcls->atomClassName != gaGuiConsoleWndClass)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            /* the first process named for the window decides; later names change nothing */
            if (IntConsoleLevelRecord(Info.hWnd))
                break;
            if (!Info.ProcessId)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Status = PsLookupProcessByProcessId(Info.ProcessId, &Process);
            if (!NT_SUCCESS(Status))
                break;
            Level = IntHookProcessLevel(Process);
            ObDereferenceObject(Process);
            if (!Level)
            {
                Status = STATUS_UNSUCCESSFUL;
                break;
            }
            Record = ExAllocatePoolWithTag(PagedPool, sizeof(*Record), TAG_CONLEVEL);
            if (!Record)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            Record->hWnd = Info.hWnd;
            Record->Level = Level;
            InsertTailList(&gConsoleLevels, &Record->Link);
            break;
        }

        case ConsoleMakePalettePublic:
        {
            CONSOLE_CLIENT_PALETTE ClientPalette;

            if (ConsoleCtrlInfoLength != sizeof(ClientPalette))
            {
                Status = STATUS_INFO_LENGTH_MISMATCH;
                break;
            }

            _SEH2_TRY
            {
                ProbeForRead(ConsoleCtrlInfo, ConsoleCtrlInfoLength, sizeof(USHORT));
                ClientPalette = *(PCONSOLE_CLIENT_PALETTE)ConsoleCtrlInfo;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
                _SEH2_YIELD(break);
            }
            _SEH2_END;

            /* Make the palette handle public, if the client may give it away */
            if (!GreMakePalettePublic(ClientPalette.Palette, ClientPalette.ProcessId, ClientPalette.AlreadyPublic))
                Status = STATUS_ACCESS_DENIED;
            break;
        }

        case ConsoleAcquireDisplayOwnership:
        {
            ERR("NtUserConsoleControl - ConsoleAcquireDisplayOwnership is UNIMPLEMENTED\n");
            Status = STATUS_NOT_IMPLEMENTED;
            break;
        }

        default:
            ERR("Calling invalid control %d in NtUserConsoleControl\n", ConsoleCtrl);
            Status = STATUS_INVALID_INFO_CLASS;
            break;
    }

    UserLeave();

    return Status;
}

/* EOF */
