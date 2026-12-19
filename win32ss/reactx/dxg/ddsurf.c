/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * PURPOSE:          Native driver for dxg implementation
 * FILE:             win32ss/reactx/dxg/ddsurf.c
 * PROGRAMER:        Sebastian Gasiorek (sebastian.gasiorek@reactos.org)
 */

#include <dxg_int.h>
#include <pseh/pseh2.h>

/*++
* @name DxDdLock
* @implemented
*
* The function DxDdLock locks the surface and calls
* MapMemory driver function to assign surface memory.
* Surface memory is returned in mapMemoryData.fpProcess variable
*
* @param HANDLE hSurface
* Handle to DirectDraw surface
*
* @param PDD_LOCKDATA puLockData
* Structure with lock details
*
* @param HDC hdcClip
* Reserved
*
* @return
* Returns DDHAL_DRIVER_HANDLED or DDHAL_DRIVER_NOTHANDLED. 
*
* @remarks.
* Missing lock data. The only field written to the caller is ddRVal.
*--*/
DWORD
NTAPI
DxDdLock(HANDLE hSurface,
         PDD_LOCKDATA puLockData,
         HDC hdcClip)
{
    PEDD_SURFACE pSurface;
    PEDD_DIRECTDRAW_LOCAL peDdL;
    PEDD_DIRECTDRAW_GLOBAL peDdGl;
    DD_MAPMEMORYDATA mapMemoryData;
    DWORD RetVal = DDHAL_DRIVER_NOTHANDLED;

    /* The result goes to caller memory: check it before anything is changed */
    _SEH2_TRY
    {
        ProbeForWrite(&puLockData->ddRVal, sizeof(puLockData->ddRVal), 1);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return DDHAL_DRIVER_NOTHANDLED);
    }
    _SEH2_END;

    pSurface = (PEDD_SURFACE)DdHmgLock(hSurface, ObjType_DDSURFACE_TYPE, FALSE);
    if (!pSurface)
        return DDHAL_DRIVER_NOTHANDLED;

    peDdL = pSurface->peDirectDrawLocal;
    peDdGl = peDdL ? peDdL->peDirectDrawGlobal2 : NULL;
    if (!peDdGl)
    {
        DdHmgUnlockObject(pSurface);
        return DDHAL_DRIVER_NOTHANDLED;
    }

    // Map memory if it's not already mapped and driver function is provided
    if (!peDdL->isMemoryMapped &&
        (peDdGl->ddCallbacks.dwFlags & DDHAL_CB32_MAPMEMORY) &&
        peDdGl->ddCallbacks.MapMemory)
    {
        mapMemoryData.bMap = 1;
        mapMemoryData.hProcess = (HANDLE)-1;
        mapMemoryData.fpProcess = 0;
        mapMemoryData.lpDD = (PDD_DIRECTDRAW_GLOBAL)peDdGl;

        peDdGl->ddCallbacks.MapMemory(&mapMemoryData);

        if (!mapMemoryData.ddRVal)
        {
            peDdL->isMemoryMapped = 1;
            peDdL->fpProcess2 = mapMemoryData.fpProcess;
        }
    }

    DdHmgUnlockObject(pSurface);

    _SEH2_TRY
    {
        puLockData->ddRVal = DD_OK;
        RetVal = DDHAL_DRIVER_HANDLED;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        RetVal = DDHAL_DRIVER_NOTHANDLED;
    }
    _SEH2_END;

    return RetVal;
}

/*++
* @name DxDdUnlock
* @unimplemented
*
* The function DxDdUnlock releases the lock from specified surface
*
* @param HANDLE hSurface
* Handle to DirectDraw surface
*
* @param PDD_UNLOCKDATA puUnlockData
* Structure with lock details
*
* @return
* Returns DDHAL_DRIVER_HANDLED or DDHAL_DRIVER_NOTHANDLED. 
*
* @remarks.
* Stub. It checks the handle and writes ddRVal, nothing else.
*--*/
DWORD
NTAPI
DxDdUnlock(HANDLE hSurface,
           PDD_UNLOCKDATA puUnlockData)
{
    PEDD_SURFACE pSurface;
    DWORD RetVal = DDHAL_DRIVER_NOTHANDLED;

    pSurface = (PEDD_SURFACE)DdHmgLock(hSurface, ObjType_DDSURFACE_TYPE, FALSE);
    if (!pSurface)
        return DDHAL_DRIVER_NOTHANDLED;

    _SEH2_TRY
    {
        ProbeForWrite(&puUnlockData->ddRVal, sizeof(puUnlockData->ddRVal), 1);
        puUnlockData->ddRVal = DD_OK;
        RetVal = DDHAL_DRIVER_HANDLED;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        RetVal = DDHAL_DRIVER_NOTHANDLED;
    }
    _SEH2_END;

    DdHmgUnlockObject(pSurface);

    return RetVal;
}
