/*
 * PROJECT:         ReactOS Win32k Subsystem
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            win32ss/gdi/ntgdi/metafile.c
 * PURPOSE:         Metafile Implementations, Metafile Clipboard Data Xfers
 * PROGRAMMERS:     ...
 */

/* INCLUDES ******************************************************************/

#include <win32k.h>

#define NDEBUG
#include <debug.h>


// Internal Use Only
typedef struct _METATYPEOBJ
{
    BASEOBJECT  BaseObject;
    DWORD iType;
    DWORD mm;
    DWORD xExt;
    DWORD yExt;
    ULONG cjData;
    SIZE_T cbCharged;       /* what this object holds of the metafile budget */
    PVOID pvClipTag;        /* the window station of the clipboard that holds it, or NULL (only compared) */
    PBYTE pjData[4];
} METATYPEOBJ, *PMETATYPEOBJ;

/* The largest metafile the syscall accepts, and the bytes of all server metafiles together. A metafile is
   freed with its process unless the clipboard took it, so the budget is returned however an object dies. */
/* The size limit is the largest enhanced metafile SetClipboardData accepts, measured on Windows 10. The budget is
   six such metafiles on a 64-bit system; a 32-bit system has at most 256 MB of paged pool, so it is two
   metafiles of the largest size, each with its object header (about a third of that at the most). */
#define METAFILE_MAX_BYTES   ((ULONG)40959952)
#ifdef _WIN64
#define METAFILE_POOL_LIMIT  ((SIZE_T)256 * 1024 * 1024)
#else
#define METAFILE_POOL_LIMIT  ((SIZE_T)2 * (sizeof(METATYPEOBJ) + METAFILE_MAX_BYTES))
#endif

static volatile SIZE_T gcbMetaCharged;

static
BOOLEAN
IntMetaCharge(SIZE_T cb)
{
    SIZE_T cbNew = InterlockedExchangeAddSizeT(&gcbMetaCharged, cb) + cb;

    if (cbNew < cb || cbNew > METAFILE_POOL_LIMIT)
    {
        InterlockedExchangeAddSizeT(&gcbMetaCharged, (SIZE_T)0 - cb);
        return FALSE;
    }
    return TRUE;
}

VOID
NTAPI
METATYPE_vCleanup(PVOID ObjectBody)
{
    PMETATYPEOBJ pmto = ObjectBody;

    if (pmto->cbCharged)
    {
        InterlockedExchangeAddSizeT(&gcbMetaCharged, (SIZE_T)0 - pmto->cbCharged);
        pmto->cbCharged = 0;
    }
}

/* The clipboard of window station pvClipTag takes the metafile: it becomes public (it outlives its creator) and
   is readable by the processes of that window station */
BOOL
NTAPI
GreSetMetaFileClipboard(
    _In_ HGDIOBJ hmo,
    _In_ PVOID pvClipTag)
{
    PMETATYPEOBJ pmto;

    pmto = (PMETATYPEOBJ)GDIOBJ_LockObject(hmo, GDIObjType_META_TYPE);
    if (!pmto)
        return FALSE;

    pmto->pvClipTag = pvClipTag;
    GDIOBJ_vSetObjectOwner(&pmto->BaseObject, GDI_OBJ_HMGR_PUBLIC);
    GDIOBJ_vUnlockObject(&pmto->BaseObject);
    return TRUE;
}


/* System Service Calls ******************************************************/

/*
 * @implemented
 */
HDC
APIENTRY
NtGdiCreateMetafileDC(IN HDC hdc)
{
    //if (hdc)
        /* Call the internal function to create an alternative info DC */
        return GreCreateCompatibleDC(hdc, TRUE);
    // No HDC call NtUser.
    //return UserGetDesktopDC(DCTYPE_INFO, TRUE, FALSE);
}

/*
 * @implemented
 */
HANDLE
APIENTRY
NtGdiCreateServerMetaFile(
    IN DWORD iType,
    IN ULONG cjData,
    IN PBYTE pjData,
    IN DWORD mm,
    IN DWORD xExt,
    IN DWORD yExt
)
{
    BOOL Pass = TRUE;
    PMETATYPEOBJ pmto;
    ULONG cjObject;

    if ( ( iType == GDITAG_TYPE_EMF || iType == GDITAG_TYPE_MFP ) &&
        cjData &&
        cjData <= METAFILE_MAX_BYTES &&
        pjData &&
        /* The object size is a ULONG: it has to hold the header and all of the data */
        NT_SUCCESS(RtlULongAdd(sizeof(METATYPEOBJ), cjData, &cjObject)) )
    {
        pmto = (PMETATYPEOBJ)GDIOBJ_AllocObjWithHandle(GDILoObjType_LO_META_TYPE, cjObject);
        if ( pmto && !IntMetaCharge(cjObject) )
        {
            GDIOBJ_vDeleteObject(&pmto->BaseObject);
            pmto = NULL;
        }
        if ( pmto )
        {
            pmto->cbCharged = cjObject;
            pmto->iType  = iType;
            pmto->mm     = mm;
            pmto->xExt   = xExt;
            pmto->yExt   = yExt;
            pmto->cjData = cjData;

            _SEH2_TRY
            {
                ProbeForRead( pjData, cjData, 1 );
                RtlCopyMemory( pmto->pjData, pjData, cjData) ;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Pass = FALSE;
            }
            _SEH2_END;

            if (Pass)
            {
               /* The creator owns it, and it is freed with the creator, until a clipboard takes it */
               HANDLE hmo = pmto->BaseObject.hHmgr;
               GDIOBJ_vUnlockObject(&pmto->BaseObject);
               return hmo;
            }
            else
            {
               GDIOBJ_vDeleteObject(&pmto->BaseObject);
            }
        }
    }
    return NULL;
}

/*
 * @implemented
 */
ULONG
APIENTRY
NtGdiGetServerMetaFileBits(
    IN HANDLE hmo,
    IN ULONG cjData,
    OUT OPTIONAL PBYTE pjData,
    OUT PDWORD piType,
    OUT PDWORD pmm,
    OUT PDWORD pxExt,
    OUT PDWORD pyExt
)
{
    ULONG cjRet = 0;
    PMETATYPEOBJ pmto;

    pmto = (PMETATYPEOBJ) GDIOBJ_LockObject( hmo, GDIObjType_META_TYPE);

    if (!pmto)
        return 0;

    /* The handle table lets only the owning process reach an object that is owned. A public one is on a
       clipboard: it is read by the processes of the window station of that clipboard */
    if (GreGetObjectOwner(hmo) == GDI_OBJ_HMGR_PUBLIC)
    {
        PPROCESSINFO ppi = PsGetCurrentProcessWin32Process();

        if (!ppi || !pmto->pvClipTag || ppi->prpwinsta != pmto->pvClipTag)
        {
            GDIOBJ_vUnlockObject(&pmto->BaseObject);
            return 0;
        }
    }

    if ( pmto->iType == GDITAG_TYPE_EMF || pmto->iType == GDITAG_TYPE_MFP )
    {
        cjRet = pmto->cjData;

        if ( cjData )
        {
            if (cjData == pmto->cjData)
            {
                _SEH2_TRY
                {
                    ProbeForWrite( piType, sizeof(DWORD), 1);
                    *piType = pmto->iType;

                    ProbeForWrite( pmm, sizeof(DWORD), 1);
                    *pmm = pmto->mm;

                    ProbeForWrite( pxExt, sizeof(DWORD), 1);
                    *pxExt = pmto->xExt;

                    ProbeForWrite( pyExt, sizeof(DWORD), 1);
                    *pyExt = pmto->yExt;

                    ProbeForWrite( pjData, cjData, 1 );
                    RtlCopyMemory( pjData, pmto->pjData, cjData) ;
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    cjRet = 0;
                }
                _SEH2_END;
            }
            else
            {
                cjRet = 0;
            }
        }
    }

    GDIOBJ_vUnlockObject(&pmto->BaseObject);
    return cjRet;
}

/*
 * @unimplemented
 */
LONG
APIENTRY
NtGdiConvertMetafileRect(IN HDC hDC,
                         IN OUT PRECTL pRect)
{
    UNIMPLEMENTED;
    return 0;
}

/* EOF */
