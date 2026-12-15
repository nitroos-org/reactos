#pragma once

#define PC_SYS_USED     0x80		/* Palentry is used (both system and logical) */
#define PC_SYS_RESERVED 0x40		/* System palentry is not to be mapped to */
#define PC_SYS_MAPPED   0x10		/* Logical palentry is a direct alias for system palentry */

#define NB_RESERVED_COLORS              20 /* Number of fixed colors in system palette */

typedef struct _COLORSPACE
{
  BASEOBJECT  BaseObject;
  LOGCOLORSPACEW lcsColorSpace;
  DWORD dwFlags;
  LONG cSelect; /* How many DCs (and saved DC states) have it selected: it cannot be deleted while it is not 0 */
} COLORSPACE, *PCOLORSPACE;


#define  COLORSPACEOBJ_AllocCS() ((PCOLORSPACE) GDIOBJ_AllocObj(GDIObjType_ICMLCS_TYPE))
#define  COLORSPACEOBJ_AllocCSWithHandle() ((PCOLORSPACE) GDIOBJ_AllocObjWithHandle(GDI_OBJECT_TYPE_COLORSPACE, sizeof(COLORSPACE)))
#define  COLORSPACEOBJ_LockCS(hCS) ((PCOLORSPACE)GDIOBJ_LockObject((HGDIOBJ)hCS, GDIObjType_ICMLCS_TYPE))
#define  COLORSPACEOBJ_UnlockCS(pCS) GDIOBJ_vUnlockObject((POBJ)pCS)
/* A reference without the exclusive lock: the stock colour space is shared by every process and thread */
#define  COLORSPACEOBJ_ShareLockCS(hCS) ((PCOLORSPACE)GDIOBJ_ShareLockObj((HGDIOBJ)hCS, GDI_OBJECT_TYPE_COLORSPACE))
#define  COLORSPACEOBJ_ShareUnlockCS(pCS) GDIOBJ_vDereferenceObject(&(pCS)->BaseObject)

typedef struct _COLORTRANSFORMOBJ
{
  BASEOBJECT BaseObject;
  HANDLE     hColorTransform;
} GDICLRXFORM, COLORTRANSFORMOBJ, *PCOLORTRANSFORMOBJ;

extern HCOLORSPACE hStockColorSpace;

HCOLORSPACE FASTCALL IntGdiCreateColorSpace(PLOGCOLORSPACEEXW pLogColorSpace);
INT FASTCALL COLORSPACE_GetObject(PCOLORSPACE pcs, INT cbCount, PVOID pvBuffer);

UINT FASTCALL IntGdiRealizePalette (HDC);
