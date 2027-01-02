#ifndef __WIN32K_PDEVOBJ_H
#define __WIN32K_PDEVOBJ_H

/* PDEVOBJ flags */
enum _PDEVFLAGS
{
    PDEV_DISPLAY             = 0x00000001, /* Display device */
    PDEV_HARDWARE_POINTER    = 0x00000002, /* Supports hardware cursor */
    PDEV_SOFTWARE_POINTER    = 0x00000004,
    PDEV_GOTFONTS            = 0x00000040, /* Has font driver */
    PDEV_PRINTER             = 0x00000080,
    PDEV_ALLOCATEDBRUSHES    = 0x00000100,
    PDEV_HTPAL_IS_DEVPAL     = 0x00000200,
    PDEV_DISABLED            = 0x00000400,
    PDEV_SYNCHRONIZE_ENABLED = 0x00000800,
    PDEV_FONTDRIVER          = 0x00002000, /* Font device */
    PDEV_GAMMARAMP_TABLE     = 0x00004000,
    PDEV_UMPD                = 0x00008000,
    PDEV_SHARED_DEVLOCK      = 0x00010000,
    PDEV_META_DEVICE         = 0x00020000,
    PDEV_DRIVER_PUNTED_CALL  = 0x00040000, /* Driver calls back to GDI engine */
    PDEV_CLONE_DEVICE        = 0x00080000
};

/* Type definitions ***********************************************************/

typedef struct _GDIPOINTER /* should stay private to ENG? No, part of PDEVOBJ aka HDEV aka PDEV. */
{
  /* Private GDI pointer handling information, required for software emulation */
  BOOL     Enabled;
  SIZEL    Size;
  POINTL   HotSpot;
  SURFACE  *psurfColor;
  SURFACE  *psurfMask;
  SURFACE  *psurfSave;
  SURFACE  *psurfTmp; /* pointer composed over the saved pixels, drawn to the screen in one blit */
  SURFACE  *psurfMove; /* old and new pointer rectangle together, so that a move reaches the screen in one blit */
  ULONG    ulModeGen;  /* the PDEV's mode generation the bitmaps above were made in */
  HBITMAP  hbmSrcMask;  /* the bitmaps GreSetPointerShape was given, to make the pointer again after a mode switch */
  HBITMAP  hbmSrcColor;
  ULONG    ulRebuildGen; /* ulModeGen + 1 of the mode in which making the pointer again was given up, 0 if never */
  ULONG    ulRetryGen;   /* ulModeGen + 1 of the mode in which making it again last failed for want of memory, 0 if not */
  ULONGLONG ulRetryTick; /* EngGetTickCount of that failure */
  BOOL     bShowAfterSwitch; /* the pointer was shown when the last mode switch began; GreRemakePointerAfterModeSwitch shows it */
  FLONG    flags;

  /* Public pointer information */
  RECTL    Exclude; /* Required publicly for SPS_ACCEPT_EXCLUDE */
} GDIPOINTER, *PGDIPOINTER;

typedef struct _DEVMODEINFO
{
    struct _DEVMODEINFO *pdmiNext;
    struct _LDEVOBJ *pldev;
    ULONG cbdevmode;
    DEVMODEW adevmode[1];
} DEVMODEINFO, *PDEVMODEINFO;

typedef struct _DEVMODEENTRY
{
    DWORD dwFlags;
    PDEVMODEW pdm;

} DEVMODEENTRY, *PDEVMODEENTRY;

typedef struct _GRAPHICS_DEVICE
{
    WCHAR            szNtDeviceName[CCHDEVICENAME/2];
    WCHAR            szWinDeviceName[CCHDEVICENAME/2];
    struct _GRAPHICS_DEVICE * pNextGraphicsDevice;
    struct _GRAPHICS_DEVICE * pVgaDevice;
    PDEVICE_OBJECT   DeviceObject;
    PDEVICE_OBJECT   PhysDeviceHandle;
    DWORD            hkClassDriverConfig;
    DWORD            StateFlags;                     /* See DISPLAY_DEVICE_* */
    ULONG            cbdevmodeInfo;
    PDEVMODEINFO     pdevmodeInfo;
    ULONG            cDevModes;
    PDEVMODEENTRY    pDevModeList;
    LPWSTR           pDiplayDrivers;
    LPWSTR           pwszDescription;
    DWORD            dwMonCnt;
    PVIDEO_MONITOR_DEVICE pvMonDev;
    PFILE_OBJECT     FileObject;
    DWORD            ProtocolType;
    BOOLEAN          bFallbackDevice;                /* Used only without another device (NitroFallbackDisplay) */
} GRAPHICS_DEVICE, *PGRAPHICS_DEVICE;

typedef struct _PDEVOBJ
{
    BASEOBJECT                BaseObject;

    struct _PDEVOBJ *         ppdevNext;
    LONG                      cPdevRefs;
    LONG                      cPdevOpenRefs;
    struct _PDEVOBJ *         ppdevParent;
    FLONG                     flFlags;  // flags
//  FLONG                     flAccelerated;
    HSEMAPHORE                hsemDevLock;    /* Device lock. */
//  HSEMAPHORE                hsemPointer;
    POINTL                    ptlPointer;
//  SIZEL                     szlPointer;
//  SPRITESTATE               SpriteState;
//  HFONT                     hlfntDefault;
//  HFONT                     hlfntAnsiVariable;
//  HFONT                     hlfntAnsiFixed;
    HSURF                     ahsurf[HS_DDI_MAX];
    PWSTR                     pusPrtDataFileName; // DRIVER_INFO_2->pDataFile
//  PVOID                     pDevHTInfo;
//  RFONT *                   prfntActive;
//  RFONT *                   prfntInactive;
//  ULONG                     cInactive;
//  BYTE                      ajbo[0x5C];
    ULONG                     cDirectDrawDisableLocks;
//  PVOID                     TypeOneInfo;
    PVOID                     pvGammaRamp;    /* Gamma ramp pointer. */
    PVOID                     RemoteTypeOne;
    SIZEL                     szlMetaRes;     /* if PDEV_META_DEVICE */
   // ULONG                     ulHorzRes;
   // ULONG                     ulVertRes;
//  PFN_DrvSetPointerShape    pfnDrvSetPointerShape;
//  PFN_DrvMovePointer        pfnDrvMovePointer;
    PFN_DrvMovePointer        pfnMovePointer;
//  PFN_DrvSynchronize        pfnDrvSynchronize;
//  PFN_DrvSynchronizeSurface pfnDrvSynchronizeSurface;
//  PFN_DrvSetPalette         pfnDrvSetPalette;
//  PFN_DrvNotify             pfnDrvNotify;
//  ULONG                     TagSig;
    struct _LDEVOBJ *         pldev;
    DHPDEV                    dhpdev;         /* DHPDEV for device. */
    struct _PALETTE*          ppalSurf;       /* PEPALOBJ/PPALETTE for this device. */
    DEVINFO                   devinfo;
    GDIINFO                   gdiinfo;
    PSURFACE                  pSurface;       /* SURFACE for this device. */
    HANDLE                    hSpooler;       /* Handle to spooler, if spooler dev driver, DeviceObject if graphics device */
//  PVOID                     pDesktopId;
    PGRAPHICS_DEVICE          pGraphicsDevice;
    POINTL                    ptlOrigion;
    PDEVMODEW                 pdmwDev;        /* Ptr->DEVMODEW.dmSize + dmDriverExtra == alloc size. */
//  DWORD                     Unknown3;
    FLONG                     DxDd_Flags;     /* DxDD active status flags set by CapabilityOverride Registry Key while Create Info DC type */
    DWORD                     dwAccelerationLevel; /* Set by Accelerations.Level (0 - 5) Registry Key while Create Info DC type */
//  PVOID                     WatchDogContext;
//  ULONG                     WatchDogs;
    union
    {
      DRIVER_FUNCTIONS        DriverFunctions;
      DRIVER_FUNCTIONS        pfn;
      PVOID                   apfn[INDEX_LAST];         // B8C 0x0598
    };

    /* ros specific */
    ULONG         ulModeGen;    /* counts display mode switches */
    GDIPOINTER    Pointer;
    /* Stuff to keep track of software cursors; win32k gdi part */
    UINT SafetyRemoveLevel; /* at what level was the cursor removed?
                              0 for not removed */
    UINT SafetyRemoveCount;
    struct _EDD_DIRECTDRAW_GLOBAL * pEDDgpl;
} PDEVOBJ, *PPDEVOBJ;

/* Function prototypes ********************************************************/

BOOL
NTAPI
PDEVOBJ_bIsDisplayPrimarySurface(
    _In_ struct _SURFACE *psurf);

BOOL
NTAPI
EngpIsSystemDpiIgnored(VOID);

ULONG
NTAPI
EngpGetSystemDpi(VOID);

PPDEVOBJ
NTAPI
EngpGetPDEV(
    _In_opt_ PUNICODE_STRING pustrDevice);

PPDEVOBJ
NTAPI
EngpGetPDEVOfGraphicsDevice(
    _In_opt_ PUNICODE_STRING pustrDeviceName,
    _In_ PGRAPHICS_DEVICE pGraphicsDevice);

FORCEINLINE
VOID
PDEVOBJ_vReference(
    _In_ PPDEVOBJ ppdev)
{
    ASSERT(ppdev);

    /* Fail if the PDEV is being destroyed */
    if (ppdev->cPdevRefs == 0)
    {
        ASSERT(FALSE);
        return;
    }
    ASSERT(ppdev->cPdevRefs > 0);

    InterlockedIncrement(&ppdev->cPdevRefs);
}

VOID
NTAPI
PDEVOBJ_vRelease(
    _Inout_ PPDEVOBJ ppdev);

PSURFACE
NTAPI
PDEVOBJ_pSurface(
    _In_ PPDEVOBJ ppdev);

VOID
NTAPI
PDEVOBJ_vGetDeviceCaps(
    _In_ PPDEVOBJ ppdev,
    _Out_ PDEVCAPS pDevCaps);

CODE_SEG("INIT")
NTSTATUS
NTAPI
InitPDEVImpl(VOID);

extern PKTIMER gDisplaySyncTimer;

VOID
NTAPI
PDEVOBJ_vArmDisplaySync(
    _In_ PPDEVOBJ ppdev);

_Requires_lock_held_(*ppdev->hsemDevLock)
VOID
NTAPI
PDEVOBJ_vSyncDisplayNow(
    _In_ PPDEVOBJ ppdev,
    _In_ FLONG fl);

VOID
NTAPI
PDEVOBJ_vDisplaySyncTimer(VOID);

PSIZEL
FASTCALL
PDEVOBJ_sizl(
    _In_ PPDEVOBJ ppdev,
    _Out_ PSIZEL psizl);

BOOL
NTAPI
PDEVOBJ_bSwitchMode(
    PPDEVOBJ ppdev,
    PDEVMODEW pdm);

BOOL
NTAPI
PDEVOBJ_bDynamicModeChange(
    _Inout_ PPDEVOBJ ppdev,
    _Inout_ PPDEVOBJ ppdev2);

VOID
PDEVOBJ_vEnableDisplay(
    _Inout_ PPDEVOBJ ppdev);

BOOL
PDEVOBJ_bDisableDisplay(
    _Inout_ PPDEVOBJ ppdev);

PPDEVOBJ
PDEVOBJ_Create(
    _In_opt_ PGRAPHICS_DEVICE pGraphicsDevice,
    _In_opt_ PDEVMODEW pdm,
    _In_ ULONG dwAccelerationLevel,
    _In_ ULONG ldevtype);

/* Change display settings:
 * - pustrDeviceName: name of the device to change settings. Can be NULL to specify whole display surface
 * - RequestedMode: new parameters for device. Ignored if pstrDeviceName is NULL
 * - pmdevOld: old MDEVOBJ. Can be NULL if we are creating the first one
 * - ppdevNew: MDEVOBJ created by this function, with the new settings
 * - bSearchClosestMode: do we need to search exact requested mode, or a mostly similar one
 * Return value: a DISP_CHANGE_* value
 */
LONG
PDEVOBJ_lChangeDisplaySettings(
    _In_opt_ PUNICODE_STRING pustrDeviceName,
    _In_opt_ PDEVMODEW RequestedMode,
    _In_opt_ PMDEVOBJ pmdevOld,
    _Out_ PMDEVOBJ *ppmdevNew,
    _In_ BOOL bSearchClosestMode);

#if DBG
/* Debug builds only: ExtEscape code that makes the allocation of the DirectDraw global of the next PDEV that the calling
   thread creates (a display mode change) fail. Input: a LONG, 0 arms, -1 disarms. Returns 2 if a failure was injected
   since the previous call, 1 if not, -1 on bad input. */
#define GDI_DBG_ESCAPE_FAIL_PDEV_DDGLOBAL 0x7FFE4444
INT FASTCALL PDEVOBJ_iDbgArmDdGlobalFailure(_In_reads_bytes_opt_(cjIn) PVOID pvIn, _In_ INT cjIn);

/* Debug builds only: ExtEscape code that makes enabling DirectDraw on the next PDEV that the calling thread creates
   (a display mode change) fail, after the driver has enabled the PDEV and its surface. Same input and result as
   GDI_DBG_ESCAPE_FAIL_PDEV_DDGLOBAL. */
#define GDI_DBG_ESCAPE_FAIL_PDEV_DDENABLE 0x7FFE4445
INT FASTCALL PDEVOBJ_iDbgArmDdEnableFailure(_In_reads_bytes_opt_(cjIn) PVOID pvIn, _In_ INT cjIn);
#endif

#endif /* !__WIN32K_PDEVOBJ_H */
