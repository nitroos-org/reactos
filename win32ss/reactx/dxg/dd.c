/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * PURPOSE:          Native driver for dxg implementation
 * FILE:             win32ss/reactx/dxg/dd.c
 * PROGRAMER:        Sebastian Gasiorek (sebastian.gasiorek@reactos.org)
 */

#include <dxg_int.h>
#include <pseh/pseh2.h>

/*++
* @name intDdCanCreateSurfaceOrBuffer
* @implemented
*
* The function intDdCanCreateSurfaceOrBuffer is used internally in dxg.sys
* It asks the display driver whether a surface or a Direct3D buffer can be
* created.
*
* @param HANDLE DdHandle
* Handle to DirectDraw object
*
* @param PDD_CANCREATESURFACEDATA SurfaceData
* Caller memory. It is read once; the driver works on a kernel copy of it and
* of the surface description, and only ddRVal is copied back.
*
* @param BOOLEAN bBuffer
* TRUE for a Direct3D buffer, FALSE for a surface
*--*/
DWORD
intDdCanCreateSurfaceOrBuffer(
    HANDLE DdHandle,
    PDD_CANCREATESURFACEDATA SurfaceData,
    BOOLEAN bBuffer)
{
    PEDD_DIRECTDRAW_LOCAL peDdL;
    PEDD_DIRECTDRAW_GLOBAL peDdGl;
    DD_CANCREATESURFACEDATA Data;
    DDSURFACEDESC2 Desc;
    DWORD RetVal = DDHAL_DRIVER_NOTHANDLED;
    BOOLEAN bCalled = FALSE;

    /* Capture the data and the surface description once */
    RtlZeroMemory(&Desc, sizeof(Desc));
    _SEH2_TRY
    {
        ProbeForWrite(SurfaceData, sizeof(*SurfaceData), 1);
        RtlCopyMemory(&Data, SurfaceData, sizeof(Data));

        if (Data.lpDDSurfaceDesc)
        {
            ULONG cjDesc = sizeof(DDSURFACEDESC);

            ProbeForRead(Data.lpDDSurfaceDesc, sizeof(DDSURFACEDESC), 1);
            if (Data.lpDDSurfaceDesc->dwSize == sizeof(DDSURFACEDESC2))
                cjDesc = sizeof(DDSURFACEDESC2);
            ProbeForRead(Data.lpDDSurfaceDesc, cjDesc, 1);
            RtlCopyMemory(&Desc, Data.lpDDSurfaceDesc, cjDesc);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return DDHAL_DRIVER_NOTHANDLED);
    }
    _SEH2_END;

    peDdL = (PEDD_DIRECTDRAW_LOCAL)DdHmgLock(DdHandle, ObjType_DDLOCAL_TYPE, FALSE);
    if (!peDdL)
        return DDHAL_DRIVER_NOTHANDLED;

    peDdGl = peDdL->peDirectDrawGlobal2;
    gpEngFuncs.DxEngLockHdev(peDdGl->hDev);

    /* The driver sees the kernel copies, never the caller's pointers */
    Data.lpDD = (PDD_DIRECTDRAW_GLOBAL)peDdGl;
    Data.CanCreateSurface = NULL;
    Desc.lpSurface = NULL;
    if (Data.lpDDSurfaceDesc)
        Data.lpDDSurfaceDesc = (DDSURFACEDESC *)&Desc;

    if (bBuffer)
    {
        if (peDdGl->d3dBufCallbacks.CanCreateD3DBuffer)
        {
            RetVal = peDdGl->d3dBufCallbacks.CanCreateD3DBuffer(&Data);
            bCalled = TRUE;
        }
    }
    else if (peDdGl->ddCallbacks.dwFlags & DDHAL_CB32_CANCREATESURFACE)
    {
        RetVal = peDdGl->ddCallbacks.CanCreateSurface(&Data);
        bCalled = TRUE;
    }

    gpEngFuncs.DxEngUnlockHdev(peDdGl->hDev);
    DdHmgUnlockObject(peDdL);

    if (bCalled)
    {
        _SEH2_TRY
        {
            SurfaceData->ddRVal = Data.ddRVal;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            RetVal = DDHAL_DRIVER_NOTHANDLED;
        }
        _SEH2_END;
    }

    return RetVal;
}

DWORD
NTAPI
DxDdCanCreateSurface(
    HANDLE DdHandle,
    PDD_CANCREATESURFACEDATA SurfaceData)
{
    return intDdCanCreateSurfaceOrBuffer(DdHandle, SurfaceData, FALSE);
}
