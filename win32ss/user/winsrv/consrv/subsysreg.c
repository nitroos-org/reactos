/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/subsysreg.c
 * PURPOSE:         Registration APIs for VDM, OS2 and IME subsystems
 * PROGRAMMERS:     Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *******************************************************************/

#include "consrv.h"

#define NDEBUG
#include <debug.h>

/* PUBLIC SERVER APIS *********************************************************/

/*
 * VDM Subsystem
 */

/*
 * The cells of a VDM buffer are limited to what a screen buffer of the
 * console can hold.
 */
#define CONSRV_VDM_CELLS_MAX    (CONIO_BUFFER_MAX_BYTES / sizeof(CHAR_INFO))

/*
 * Release the VDM registration of a console completely: the client view, our
 * view, the section and the reference to the client process.
 */
VOID
ConSrvReleaseVDM(IN PCONSRV_CONSOLE Console)
{
    if (Console->VDMBuffer)
    {
        /*
         * Uninitialize the graphics screen buffer
         * in the reverse way we initialized it.
         */
        if (Console->VDMClientProcess)
            NtUnmapViewOfSection(Console->VDMClientProcess, Console->ClientVDMBuffer);
        NtUnmapViewOfSection(NtCurrentProcess(), Console->VDMBuffer);
        NtClose(Console->VDMBufferSection);
    }
    if (Console->VDMClientProcess)
        NtClose(Console->VDMClientProcess);

    Console->VDMClientProcess = NULL;
    Console->VDMBufferSection = NULL;
    Console->VDMBuffer = Console->ClientVDMBuffer = NULL;
    Console->VDMBufferSize.X = Console->VDMBufferSize.Y = 0;
}

/* API_NUMBER: ConsolepRegisterVDM */
CON_API(SrvRegisterConsoleVDM,
        CONSOLE_REGISTERVDM, RegisterVDMRequest)
{
    NTSTATUS Status;

    DPRINT1("SrvRegisterConsoleVDM(%d)\n", RegisterVDMRequest->RegisterFlags);

    if (RegisterVDMRequest->RegisterFlags != 0)
    {
        COORD BufferSize = RegisterVDMRequest->VDMBufferSize;
        LARGE_INTEGER SectionSize;
        SIZE_T ViewSize = 0;
        HANDLE ClientProcess = NULL, Section = NULL;
        PVOID View = NULL, ClientView = NULL;

        /*
         * The size is in cells: a positive size, with no more cells than
         * a screen buffer of the console can hold.
         */
        if (BufferSize.X <= 0 || BufferSize.Y <= 0 ||
            (ULONGLONG)BufferSize.X * BufferSize.Y > CONSRV_VDM_CELLS_MAX)
        {
            return STATUS_INVALID_PARAMETER;
        }

        /* A registration that is still there is released completely first */
        ConSrvReleaseVDM(Console);

        /*
         * Keep our own reference to the client process, to unmap the view
         * correctly when the client releases the VDM buffer (the process
         * handle of the CSR process lives only as long as the process).
         */
        Status = NtDuplicateObject(NtCurrentProcess(),
                                   CsrGetClientThread()->Process->ProcessHandle,
                                   NtCurrentProcess(),
                                   &ClientProcess,
                                   PROCESS_VM_OPERATION,
                                   0, 0);
        if (!NT_SUCCESS(Status))
            return Status;

        /*
         * Create a memory section for the VDM buffer, to share with the client.
         */
        SectionSize.QuadPart = (ULONGLONG)BufferSize.X * BufferSize.Y * sizeof(CHAR_CELL);
        Status = NtCreateSection(&Section,
                                 SECTION_ALL_ACCESS,
                                 NULL,
                                 &SectionSize,
                                 PAGE_READWRITE,
                                 SEC_COMMIT,
                                 NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Error: Impossible to create a shared section, Status = 0x%08lx\n", Status);
            NtClose(ClientProcess);
            return Status;
        }

        /*
         * Create a view for our needs.
         */
        Status = NtMapViewOfSection(Section,
                                    NtCurrentProcess(),
                                    &View,
                                    0,
                                    0,
                                    NULL,
                                    &ViewSize,
                                    ViewUnmap,
                                    0,
                                    PAGE_READWRITE);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Error: Impossible to map the shared section, Status = 0x%08lx\n", Status);
            NtClose(Section);
            NtClose(ClientProcess);
            return Status;
        }

        /*
         * Create a view for the client. We must keep a trace of it so that
         * we can unmap it when the client releases the VDM buffer.
         */
        ViewSize = 0;
        Status = NtMapViewOfSection(Section,
                                    ClientProcess,
                                    &ClientView,
                                    0,
                                    0,
                                    NULL,
                                    &ViewSize,
                                    ViewUnmap,
                                    0,
                                    PAGE_READWRITE);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Error: Impossible to map the shared section, Status = 0x%08lx\n", Status);
            NtUnmapViewOfSection(NtCurrentProcess(), View);
            NtClose(Section);
            NtClose(ClientProcess);
            return Status;
        }

        // TODO: Duplicate the event handles.

        Console->VDMClientProcess = ClientProcess;
        Console->VDMBufferSection = Section;
        Console->VDMBuffer = View;
        Console->ClientVDMBuffer = ClientView;
        Console->VDMBufferSize = BufferSize;

        RegisterVDMRequest->VDMBuffer = ClientView;

        return STATUS_SUCCESS;
    }
    else
    {
        /* RegisterFlags == 0 means we are unregistering the VDM */

        // TODO: Close the duplicated handles.

        ConSrvReleaseVDM(Console);

        return STATUS_SUCCESS;
    }
}

/* API_NUMBER: ConsolepVDMOperation */
CSR_API(SrvVDMConsoleOperation)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}


/*
 * OS/2 Subsystem
 */

/* API_NUMBER: ConsolepRegisterOS2 */
CSR_API(SrvRegisterConsoleOS2)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}

/* API_NUMBER: ConsolepSetOS2OemFormat */
CSR_API(SrvSetConsoleOS2OemFormat)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}


/*
 * IME Subsystem
 */

/* API_NUMBER: ConsolepRegisterConsoleIME */
CSR_API(SrvRegisterConsoleIME)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}

/* API_NUMBER: ConsolepUnregisterConsoleIME */
CSR_API(SrvUnregisterConsoleIME)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}

/* EOF */
