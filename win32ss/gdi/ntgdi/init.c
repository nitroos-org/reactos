/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Initialization of GDI
 * FILE:             win32ss/gdi/ntgdi/init.c
 * PROGRAMER:
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserMisc);

USHORT gusLanguageID;

BOOL NTAPI GDI_CleanupForProcess(struct _EPROCESS *Process);

NTSTATUS
GdiProcessCreate(PEPROCESS Process)
{
    PPROCESSINFO ppiCurrent = PsGetProcessWin32Process(Process);
    PVOID GdiHandleTable;
    NTSTATUS Status = STATUS_SUCCESS;
    ASSERT(ppiCurrent);

    InitializeListHead(&ppiCurrent->PrivateFontListHead);
    InitializeListHead(&ppiCurrent->PrivateMemFontListHead);
    ppiCurrent->PrivateMemFontHandleCount = 0;
    ExInitializeFastMutex(&ppiCurrent->PrivateFontListLock);

    InitializeListHead(&ppiCurrent->GDIBrushAttrFreeList);
    InitializeListHead(&ppiCurrent->GDIDcAttrFreeList);

    /* Map the GDI handle table to user land */
    GdiHandleTable = GDI_MapHandleTable(Process);
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    if (Win32kUserViewZeroBits(Process) && !GdiHandleTable)
        return STATUS_NO_MEMORY;
#endif
    /* The PEB is memory of the process: a process whose PEB cannot be written does not connect */
    _SEH2_TRY
    {
        Process->Peb->GdiSharedHandleTable = GdiHandleTable;
        Process->Peb->GdiDCAttributeList = GDI_BATCH_LIMIT;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        return Status;

    /* Create pools for GDI object attributes */
    ppiCurrent->pPoolDcAttr = GdiPoolCreate(sizeof(DC_ATTR), 'acdG');
    ppiCurrent->pPoolBrushAttr = GdiPoolCreate(sizeof(BRUSH_ATTR), 'arbG');
    ppiCurrent->pPoolRgnAttr = GdiPoolCreate(sizeof(RGN_ATTR), 'agrG');

    /* The pools are made in the address space of the process, which may have none left to give */
    if (!ppiCurrent->pPoolDcAttr || !ppiCurrent->pPoolBrushAttr || !ppiCurrent->pPoolRgnAttr)
    {
        if (ppiCurrent->pPoolDcAttr)
            GdiPoolDestroy(ppiCurrent->pPoolDcAttr);
        if (ppiCurrent->pPoolBrushAttr)
            GdiPoolDestroy(ppiCurrent->pPoolBrushAttr);
        if (ppiCurrent->pPoolRgnAttr)
            GdiPoolDestroy(ppiCurrent->pPoolRgnAttr);
        ppiCurrent->pPoolDcAttr = NULL;
        ppiCurrent->pPoolBrushAttr = NULL;
        ppiCurrent->pPoolRgnAttr = NULL;
        return STATUS_NO_MEMORY;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
GdiProcessDestroy(PEPROCESS Process)
{
    PPROCESSINFO ppiCurrent = PsGetProcessWin32Process(Process);
    ASSERT(ppiCurrent);
    ASSERT(ppiCurrent->peProcess == Process);

    IntGdiCleanupPrivateFontsForProcess();
    IntGdiCleanupRealizationIdsForProcess(ppiCurrent);

    /* And GDI ones too */
    GDI_CleanupForProcess(Process);

    /* So we can now free the pools (a process that did not get them has none) */
    if (ppiCurrent->pPoolDcAttr)
        GdiPoolDestroy(ppiCurrent->pPoolDcAttr);
    if (ppiCurrent->pPoolBrushAttr)
        GdiPoolDestroy(ppiCurrent->pPoolBrushAttr);
    if (ppiCurrent->pPoolRgnAttr)
        GdiPoolDestroy(ppiCurrent->pPoolRgnAttr);

    return STATUS_SUCCESS;
}


NTSTATUS
GdiThreadCreate(PETHREAD Thread)
{
    return STATUS_SUCCESS;
}

NTSTATUS
GdiThreadDestroy(PETHREAD Thread)
{
    return STATUS_SUCCESS;
}

BOOL
InitializeGreCSRSS(VOID)
{
    /* Initialize Dxgkrnl interfaces and run startup routine */
    DxStartupDxgkInt();

    /* Initialize Legacy DirectX graphics driver */
    if (DxDdStartupDxGraphics(0, NULL, 0, NULL, NULL, gpepCSRSS) != STATUS_SUCCESS)
    {
        ERR("Unable to initialize DirectX graphics\n");
        return FALSE;
    }

    /* Get global language ID */
    gusLanguageID = UserGetLanguageID();

    /* Initialize FreeType library */
    if (!InitFontSupport())
    {
        ERR("Unable to initialize font support\n");
        return FALSE;
    }

    return TRUE;
}

/*
 * @implemented
 */
BOOL
APIENTRY
NtGdiInit(VOID)
{
    return TRUE;
}

/* EOF */
