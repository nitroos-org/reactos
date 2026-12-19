/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * PURPOSE:          Native driver for dxg implementation
 * FILE:             win32ss/reactx/dxg/d3d.c
 * PROGRAMER:        Sebastian Gasiorek (sebastian.gasiorek@reactos.org)
 */

#include <string.h>
#include <dxg_int.h>
#include <pseh/pseh2.h>

DWORD
NTAPI
DxDdCanCreateD3DBuffer(
    HANDLE DdHandle,
    PDD_CANCREATESURFACEDATA SurfaceData)
{
    return intDdCanCreateSurfaceOrBuffer(DdHandle, SurfaceData, TRUE);
}

static
VOID
intDdSetCreateSurfaceResult(DD_CREATESURFACEDATA *pDdCreateSurfaceData, HRESULT hr)
{
    _SEH2_TRY
    {
        pDdCreateSurfaceData->ddRVal = hr;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        NOTHING;
    }
    _SEH2_END;
}

/* More surfaces than this in one call are refused */
#define DD_MAX_CREATE_SURFACE_COUNT 1024

DWORD
FASTCALL
intDdCreateSurfaceOrBuffer(HANDLE hDirectDrawLocal, 
                           PEDD_SURFACE pDdSurfList, DDSURFACEDESC2 *a3, 
                           DD_SURFACE_GLOBAL *pDdSurfGlob, 
                           DD_SURFACE_LOCAL *pDdSurfLoc, 
                           DD_SURFACE_MORE *pDdSurfMore, 
                           DD_CREATESURFACEDATA *pDdCreateSurfaceData, 
                           PVOID Address)
{
  PEDD_DIRECTDRAW_LOCAL peDdL = NULL;
  PEDD_DIRECTDRAW_GLOBAL peDdGl = NULL;
  ULONG SurfaceCount;
  DWORD SurfaceCaps;

  if (!pDdCreateSurfaceData)
      return FALSE;

  /* The create data and the surface local data are caller memory */
  _SEH2_TRY
  {
      ProbeForWrite(pDdCreateSurfaceData, sizeof(*pDdCreateSurfaceData), 1);
      SurfaceCount = pDdCreateSurfaceData->dwSCnt;
  }
  _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
  {
      _SEH2_YIELD(return FALSE);
  }
  _SEH2_END;

  if (!SurfaceCount || SurfaceCount > DD_MAX_CREATE_SURFACE_COUNT)
  {
      intDdSetCreateSurfaceResult(pDdCreateSurfaceData, E_FAIL);
      return FALSE;
  }

  _SEH2_TRY
  {
      ProbeForRead(pDdSurfLoc, sizeof(*pDdSurfLoc), 1);
      SurfaceCaps = pDdSurfLoc->ddsCaps.dwCaps;
  }
  _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
  {
      _SEH2_YIELD(return FALSE);
  }
  _SEH2_END;

  peDdL = (PEDD_DIRECTDRAW_LOCAL)DdHmgLock(hDirectDrawLocal, ObjType_DDLOCAL_TYPE, FALSE);
  if (!peDdL)
      return FALSE;

  peDdGl = peDdL->peDirectDrawGlobal2;

  if (!(SurfaceCaps & DDSCAPS_VISIBLE) && !(peDdGl->ddCallbacks.dwFlags & DDHAL_CB32_CREATESURFACE))
  {
      DdHmgUnlockObject(peDdL);
      intDdSetCreateSurfaceResult(pDdCreateSurfaceData, E_FAIL);
      return FALSE;
  }

  /*
   * This call creates no kernel surface objects: it never hands a handle
   * back to the caller, and nothing could release them. The objects the
   * caller uses come from DxDdCreateSurfaceObject.
   */
  DdHmgUnlockObject(peDdL);

  return DDHAL_DRIVER_HANDLED;
}

DWORD
NTAPI
DxDdCreateD3DBuffer(
    HANDLE hDirectDrawLocal,
    PEDD_SURFACE pDdSurfList,
    DDSURFACEDESC2 *a3,
    DD_SURFACE_GLOBAL *pDdSurfGlob,
    DD_SURFACE_LOCAL *pDdSurfLoc,
    DD_SURFACE_MORE *pDdSurfMore,
    DD_CREATESURFACEDATA *pDdCreateSurfaceData,
    PVOID Address)
{
    return intDdCreateSurfaceOrBuffer(hDirectDrawLocal, pDdSurfList, a3, pDdSurfGlob, pDdSurfLoc, pDdSurfMore, pDdCreateSurfaceData, Address);
}
