#ifndef __WIN32K_DC_H
#define __WIN32K_DC_H

/* Constants ******************************************************************/

/* flFontState */
enum _FONT_STATE
{
    DC_DIRTYFONT_XFORM = 1,
    DC_DIRTYFONT_LFONT = 2,
    DC_UFI_MAPPING     = 4
};

/* fl */
#define DC_FL_PAL_BACK 1

typedef enum _DCFLAGS
{
    DC_DISPLAY           = 0x0001,
    DC_DIRECT            = 0x0002,
    DC_CANCELED          = 0x0004,
    DC_PERMANANT         = 0x0008,
    DC_DIRTY_RAO         = 0x0010,
    DC_ACCUM_WMGR        = 0x0020,
    DC_ACCUM_APP         = 0x0040,
    DC_RESET             = 0x0080,
    DC_SYNCHRONIZEACCESS = 0x0100,
    DC_EPSPRINTINGESCAPE = 0x0200,
    DC_TEMPINFODC        = 0x0400,
    DC_FULLSCREEN        = 0x0800,
    DC_IN_CLONEPDEV      = 0x1000,
    DC_REDIRECTION       = 0x2000,
    DC_SHAREACCESS       = 0x4000,
    DC_REDIR_ATTRDIRTY   = 0x10000, /* NitroOS: the surface changed (GreRedirBindDC); brushes to realize again */
    DC_BLINDED           = 0x20000, /* NitroOS: a primitive is running on a blank surface instead of the screen (DC_vBlindOnScreen) */
    DC_REDIR_MIRROR      = 0x40000, /* NitroOS: a screen DC of a window whose process has a higher integrity level: what it draws is copied into that window's surface too (GreRedirBindLowDC) */
#if DBG
    DC_PREPARED          = 0x8000
#endif
} DCFLAGS;

typedef enum _DCTYPE
{
    DCTYPE_DIRECT = 0,  /* Normal device context */
    DCTYPE_MEMORY = 1,  /* Memory device context */
    DCTYPE_INFO   = 2,  /* Information context   */
} DCTYPE;


/* Type definitions ***********************************************************/

typedef struct _DCLEVEL
{
  HPALETTE          hpal;
  struct _PALETTE  * ppal;
  PVOID             pColorSpace; /* COLORSPACE* */
  LONG              lIcmMode;
  LONG              lSaveDepth;
  DWORD             unk1_00000000;
  HGDIOBJ           hdcSave;
  POINTL            ptlBrushOrigin;
  PBRUSH            pbrFill;
  PBRUSH            pbrLine;
  _Notnull_ struct _LFONT   * plfnt; /* LFONT* (TEXTOBJ*) */
  HGDIOBJ           hPath; /* HPATH */
  FLONG             flPath;
  LINEATTRS         laPath; /* 0x20 bytes */
  PREGION           prgnClip;
  PREGION           prgnMeta;
  COLORADJUSTMENT   ca;
  FLONG             flFontState;
  UNIVERSAL_FONT_ID ufi;
  UNIVERSAL_FONT_ID ufiLoc[4]; /* Local List. */
  UNIVERSAL_FONT_ID *pUFI;
  ULONG             uNumUFIs;
  BOOL              ufiSet;
  FLONG             fl;
  FLONG             flBrush;
  MATRIX            mxWorldToDevice;
  MATRIX            mxDeviceToWorld;
  MATRIX            mxWorldToPage;
  FLOATOBJ          efM11PtoD;
  FLOATOBJ          efM22PtoD;
  FLOATOBJ          efDxPtoD;
  FLOATOBJ          efDyPtoD;
  FLOATOBJ          efM11_TWIPS;
  FLOATOBJ          efM22_TWIPS;
  FLOATOBJ          efPr11;
  FLOATOBJ          efPr22;
  PSURFACE          pSurface;
  SIZE              sizl;
} DCLEVEL, *PDCLEVEL;

/*
 * The DC object structure.
 * See also: https://reactos.org/wiki/Techwiki:Win32k/DC
 */
typedef struct _DC
{
  /* Header for all gdi objects in the handle table.
     Do not (re)move this. */
  BASEOBJECT  BaseObject;

  DHPDEV      dhpdev;   /* <- PDEVOBJ.hPDev DHPDEV for device. */
  DCTYPE      dctype;
  INT         fs;
  PPDEVOBJ    ppdev;
  PVOID       hsem;   /* PERESOURCE aka HSEMAPHORE */
  FLONG       flGraphicsCaps;
  FLONG       flGraphicsCaps2;
  _Notnull_ PDC_ATTR    pdcattr;
  DCLEVEL     dclevel;
  DC_ATTR     dcattr;
  HDC         hdcNext;
  HDC         hdcPrev;
  RECTL       erclClip;
  POINTL      ptlDCOrig;
  POINTL      ptlDrawShift;   /* arc fills: the DC origin, added where a box is written (IntFillRect), the shape itself is computed without it */
  DWORD       dwLayout;       /* the layout of the attributes as the call that holds the DC found it, see DC_vReadLayout */
  BOOL        bMirrored;      /* x runs from the right side to the left one */
  RECTL       erclWindow;
  RECTL       erclBounds;
  RECTL       erclBoundsApp;
  PREGION     prgnAPI;
  _Notnull_ PREGION     prgnVis; /* Visible region (must never be 0) */
  PREGION     prgnRao;
  PREGION     prgnDraw; /* NULL, or the part of the visible region that can be drawn on (GdiSelectDrawRgn) */
  POINTL      ptlFillOrigin;
  EBRUSHOBJ   eboFill;
  EBRUSHOBJ   eboLine;
  EBRUSHOBJ   eboText;
  EBRUSHOBJ   eboBackground;
  HFONT       hlfntCur;
  FLONG       flSimulationFlags;
  LONG        lEscapement;
  PVOID       prfnt;    /* RFONT* */
  XCLIPOBJ    co;       /* CLIPOBJ */
  PVOID       pPFFList; /* PPFF* */
  PVOID       pClrxFormLnk;
  INT         ipfdDevMax;
  ULONG       ulCopyCount;
  PVOID       pSurfInfo;
  POINTL      ptlDoBanding;
  HWND        hwndGlass;  /* the window of a DC that draws to a glass window (glassblt.c), else NULL */
  RECTL       rclGlass;   /* that window's rectangle on the screen, or the strip of it that is glass */
  BOOLEAN     bGlassStrip; /* rclGlass is a strip over a backdrop of one colour, not a snapshot of the screen */
  PVOID       pvRedir;    /* while fs & (DC_REDIRECTION | DC_REDIR_MIRROR): the redirection record of the window (ntuser/redir.c) */
  RECTL       rclRedirDraw; /* device rectangle of the primitive being drawn into that surface */
  ULONGLONG   ullStylePos; /* the steps of the dash pattern of the pen that the lines since the last MoveTo used */
  POINTL      ptlRedirScreen; /* while fs & (DC_REDIRECTION | DC_REDIR_MIRROR): where the surface's pixel 0, 0 is on the screen */
  RECTL       rclMirrorWant; /* DC_REDIR_MIRROR: where the primitive being drawn meant to draw, before the DC's clip (device rectangle; empty: reads only) */
  RECTL       rclMirrorForeign; /* DC_REDIR_MIRROR: bounds on the screen of the windows over the DC's window that its visible region does not take out (WS_EX_TRANSPARENT): their pixels are on the screen inside the region (empty: none) */
  BOOL        bMirrorExact; /* DC_REDIR_MIRROR: the primitive being drawn gave the exact rectangle it writes */
  ULONGLONG   ullScreenDesk; /* DCTYPE_DIRECT: serial number of the desktop whose screen the program got this DC for (UserDesktopScreenId); 0 = the system's, -1 = got by a thread without a desktop */
  ULONG       cPrepared;  /* DC_vPrepareDCsForBlitEx calls on this DC not yet finished by DC_vFinishBlit (a primitive that runs inside another one prepares it again); changed only while the DC is locked */
} DC;

/*
 * A window DC of a redirected window (ntuser/redir.c) stays DCTYPE_DIRECT but draws
 * into the window's redirection surface instead of the screen: no pointer exclusion, no device lock,
 * no re-selection of the primary surface. DC_IS_SCREEN tells the DCs that really draw on the screen.
 */
#define DC_IS_SCREEN(pdc) ((pdc)->dctype == DCTYPE_DIRECT && !((pdc)->fs & DC_REDIRECTION))

/* After DC_vPrepareDCsForBlitEx: the DC's desktop does not have the input; Windows fails the read or draw (ERROR_INVALID_HANDLE) */
#define DC_IS_BLIND(pdc) (((pdc)->fs & DC_BLINDED) != 0)

/* redirgdi.c (surfaces are used by pointer: their handles have no owner a process can match) */
#define REDIRBIND_OK    0   /* bound as asked */
#define REDIRBIND_BUSY  1   /* the DC is locked by another process for now: binding unchanged */
#define REDIRBIND_GONE  2   /* the DC handle is no longer valid (or not a window DC) */
/* The DC draws on the screen as ever (it reads the screen); what it draws is copied into the record's surface too (redir.c UserRedirMirrorDrawn) */
#define DC_REDIR_TRACKS(pdc) (((pdc)->fs & (DC_REDIRECTION | DC_REDIR_MIRROR)) && (pdc)->pvRedir)
ULONG NTAPI GreRedirBindLowDC(_In_ HDC hdc, _In_opt_ PVOID pvRedir, _In_ LONG x, _In_ LONG y);
VOID NTAPI GreRedirSetMirrorForeign(_In_ HDC hdc, _In_ const RECTL *prcl);
VOID NTAPI GreRedirMirrorDrawn(_In_ PDC pdc);
BOOL NTAPI GreRedirSetDCOrg(_In_ HDC hdc, _In_ LONG x, _In_ LONG y, _In_opt_ PRECTL prcl);
VOID NTAPI GreRedirSetScreenOrg(_In_ HDC hdc, _In_ LONG x, _In_ LONG y);
ULONG NTAPI GreRedirBindDC(_In_ HDC hdc, _In_opt_ PVOID pvRedir, _In_opt_ struct _SURFACE *psurf, _Out_ PVOID *ppvOld);
struct _SURFACE *NTAPI GreRedirAllocSurface(_In_ LONG cx, _In_ LONG cy, _In_ ULONG fjBitmap);
struct _SURFACE *NTAPI GreRedirCreateSurface(_In_ LONG cx, _In_ LONG cy, _In_opt_ struct _SURFACE *psurfOld);
VOID NTAPI GreRedirDeleteSurface(_In_ struct _SURFACE *psurf);
BOOL NTAPI GreRedirPresent(_In_ struct _SURFACE *psurf, _In_ struct _REGION *prgnScreen, _In_ LONG xWnd, _In_ LONG yWnd);
VOID NTAPI GreClearScreen(VOID);
BOOL NTAPI GreRedirSeedFromScreen(_In_ struct _SURFACE *psurf, _In_ struct _REGION *prgnScreen, _In_ LONG xWnd, _In_ LONG yWnd);
BOOL NTAPI GreRedirCopyToDC(_In_ struct _SURFACE *psurf, _In_ HDC hdcDest, _In_ LONG xSrc, _In_ LONG ySrc, _In_ LONG cx, _In_ LONG cy);

/* Composition of translucent windows (level 2, not the behaviour yet: redir.c): one window's surface drawn into the frame buffer of a compose pass */
#define REDIRMODE_COPY      0       /* opaque */
#define REDIRMODE_ALPHA     1       /* constant alpha over what is below; the surface's own alpha is not used */
#define REDIRMODE_PREMUL    2       /* premultiplied per-pixel alpha, times the constant alpha (UpdateLayeredWindow) */
#define REDIRMODE_GLASS     3       /* premultiplied per-pixel alpha; a pixel with alpha 0 and a colour is opaque (GDI drawing) */
#define REDIRMODE_MASK      0xFF
#define REDIRMODE_KEY       0x100   /* pixels of the colour key are not drawn */
typedef struct _REDIR_LAYER
{
    struct _SURFACE *psurf; /* 32 bpp */
    LONG x, y;              /* screen position of the surface's pixel 0, 0 */
    ULONG Mode;             /* REDIRMODE_* */
    BYTE Alpha;             /* constant alpha */
    ULONG Key;              /* colour key, as a surface pixel (0x00RRGGBB) */
} REDIR_LAYER, *PREDIR_LAYER;
BOOL NTAPI GreRedirComposeLayer(_In_ struct _SURFACE *psurfFB, _In_ LONG xFB, _In_ LONG yFB, _In_ const REDIR_LAYER *pl, _In_ struct _REGION *prgnScreen);
BOOL NTAPI GreRedirClearRect(_In_ struct _SURFACE *psurf, _In_ LONG cx, _In_ LONG cy);
BOOL NTAPI GreRedirLoadFromDC(_In_ struct _SURFACE *psurfDst, _In_ HDC hdcSrc, _In_ LONG xSrc, _In_ LONG ySrc, _In_ const RECTL *prclDst, _Out_ PBOOL pbAlpha, _Out_ PBOOL pbCopied);
/* ntuser/redir.c */
VOID FASTCALL UserRedirMarkDirty(_In_ PVOID pvRedir, _In_opt_ const RECTL *prcl);
/* The surface of a mirror DC's window (a reference for the caller, UserRedirMirrorEnd); FALSE: the window has none now */
BOOL FASTCALL UserRedirMirrorBegin(_In_ PVOID pvRedir, _Out_ struct _SURFACE **ppsurf);
VOID FASTCALL UserRedirMirrorEnd(_In_ struct _SURFACE *psurf);
/* What a mirror DC drew in prcSurface (surface coordinates) was copied into the surface */
VOID FASTCALL UserRedirMirrorCopied(_In_ PVOID pvRedir, _In_ const RECTL *prcSurface);
/* A lower-level thread drew here (screen coordinates) where the window's visible region does not reach, or where the surface was not copied */
VOID FASTCALL UserRedirMirrorUncertain(_In_ PVOID pvRedir, _In_ const RECTL *prcSurface);
/* ntuser/desktop.c: the desktop is not the one that has the input (so its screen is not what the monitor shows) */
BOOL FASTCALL UserDesktopLacksInput(_In_ ULONGLONG ullDesk);
ULONGLONG FASTCALL UserDesktopScreenId(_In_opt_ struct _DESKTOP *pdesk);
BOOL FASTCALL UserCurrentThreadLacksInput(VOID);
BOOL FASTCALL UserCallerLacksInput(VOID);
// typedef struct _DC *PDC;

extern PDC defaultDCstate;

/* glassblt.c */
VOID NTAPI GlassBackdropInit(VOID);
VOID NTAPI GlassBackdropDrop(HWND hwnd);
VOID NTAPI GlassBackdropHide(HWND hwnd);
VOID NTAPI GlassDecorDrop(HWND hwnd);
BOOL NTAPI GlassDecorSet(HWND hwnd, HBITMAP hbm, LONG cxMax, LONG cyMax);
VOID NTAPI GlassGetDcRect(PDC pdc, RECTL *prcOut);
BOOL NTAPI GlassBlendSource(PDC pdc, struct _SURFACE *psurfDest, struct _SURFACE *psurfSrc, const RECTL *prcDest, const RECTL *prcSrc, struct _SURFACE **ppsurfOut);
VOID NTAPI GlassBlendDone(struct _SURFACE *psurf);
BOOL NTAPI GlassBackdropFill(PDC pdc, struct _SURFACE *psurfDest, const RECTL *prcDest, struct _SURFACE **ppsurfOut);
BOOL NTAPI GlassBackdropPrepare(HWND hwnd, const RECTL *prcWnd);
VOID NTAPI GlassBackdropMove(HWND hwnd, const RECTL *prcWnd);
BOOL NTAPI GlassBackdropCompose(HWND hwnd, const RECTL *prcWnd, struct _SURFACE *psurfFB, LONG xFB, LONG yFB, struct _REGION *Rgn);
BOOL NTAPI GlassBackdropHas(HWND hwnd, const RECTL *prcWnd);
BOOL NTAPI GlassBackdropRefresh(HWND hwnd, const RECTL *prcWnd, struct _SURFACE *psurf, LONG xSurf, LONG ySurf, struct _REGION *Rgn, RECTL *prcChanged);
BOOL NTAPI GlassBackdropCopyTo(HWND hwnd, const RECTL *prcWnd, struct _SURFACE *psurfDst);

/* Internal functions *********************************************************/

/* dcobjs.c */

VOID FASTCALL DC_vUpdateFillBrush(PDC pdc);
VOID FASTCALL DC_vUpdateLineBrush(PDC pdc);
VOID FASTCALL DC_vUpdateTextBrush(PDC pdc);
VOID FASTCALL DC_vUpdateBackgroundBrush(PDC pdc);

HFONT
NTAPI
DC_hSelectFont(
    _In_ PDC pdc,
    _In_ HFONT hlfntNew);

HPALETTE
NTAPI
GdiSelectPalette(
    _In_ HDC hDC,
    _In_ HPALETTE hpal,
    _In_ BOOL ForceBackground);

/* dcutil.c */

COLORREF
FASTCALL
IntGdiSetBkColor(
    _In_ HDC hDC,
    _In_ COLORREF Color);

INT FASTCALL IntGdiSetBkMode(HDC  hDC, INT  backgroundMode);
COLORREF FASTCALL  IntGdiSetTextColor(HDC hDC, COLORREF color);
UINT FASTCALL IntGdiSetTextAlign(HDC  hDC, UINT  Mode);
VOID FASTCALL DCU_SetDcUndeletable(HDC);
BOOL FASTCALL IntSetDefaultRegion(PDC);
ULONG TranslateCOLORREF(PDC pdc, COLORREF crColor);
ULONG TranslateCOLORREFForSetPixel(PDC pdc, COLORREF crColor);
int FASTCALL GreSetStretchBltMode(HDC hdc, int iStretchMode);
int FASTCALL GreGetBkMode(HDC);
int FASTCALL GreGetMapMode(HDC);
COLORREF FASTCALL GreGetTextColor(HDC);
COLORREF FASTCALL GreGetBkColor(HDC);
COLORREF FASTCALL IntSetDCBrushColor(HDC,COLORREF);
COLORREF FASTCALL IntSetDCPenColor(HDC,COLORREF);
int FASTCALL GreGetGraphicsMode(HDC);
BOOL FASTCALL GreSetBrushOrg(HDC,INT,INT,LPPOINT);

CODE_SEG("INIT") NTSTATUS NTAPI InitDcImpl(VOID);
PPDEVOBJ FASTCALL IntEnumHDev(VOID);
PDC NTAPI DC_AllocDcWithHandle(GDILOOBJTYPE eDcObjType);
BOOL NTAPI DC_bAllocDcAttr(PDC pdc);
VOID NTAPI DC_vCleanup(PVOID ObjectBody);
BOOL FASTCALL IntGdiDeleteDC(HDC, BOOL);

BOOL FASTCALL DC_InvertXform(const XFORM *xformSrc, XFORM *xformDest);
VOID FASTCALL DC_vUpdateViewportExt(PDC pdc);
VOID FASTCALL DC_vCopyState(PDC pdcSrc, PDC pdcDst, BOOL To);
VOID FASTCALL DC_vFinishBlit(PDC pdc1, PDC pdc2);
/* The last unlock of a DC that is still prepared: finishes it down to 0 (see DC_UnlockDc) */
VOID FASTCALL DC_vFinishLeakedPrepares(PDC pdc);
VOID FASTCALL DC_vPrepareDCsForBlit(PDC pdcDest, const RECT* rcDest, PDC pdcSrc, const RECT* rcSrc);
/* DC_vPrepareDCsForBlitEx flags: the caller removes the pointer itself around the part of the blit that reaches it;
 * the destination only reaches what lies inside the DC clip object (it draws through pdc->co), as the engine call in
 * question treats the clip object (CLIPLIM_*, see DC_vGetClipLimit) */
#define DCPREP_SPLIT_DEST      0x01
#define DCPREP_CLIP_BITBLT     0x02
#define DCPREP_CLIP_ALPHA      0x04
#define DCPREP_CLIP_NOTRIVIAL  0x08
#define DCPREP_CLIP_MASK       0x0E
/* rcDest is exactly what the primitive writes (blits, fills of rectangles and regions, DIB copies, icons): a
   redirected window presents only that; without it (or DCPREP_ACCUM_DEST) the DC's clip bounds count as drawn (a
   flood fill). DCPREP_READ_ONLY: the destination is only read. */
#define DCPREP_EXACT_DEST      0x10
#define DCPREP_READ_ONLY       0x20
/* DCPREP_ACCUM_DEST: the primitive adds what it writes itself (DC_vRedirAddDrawn) as it draws; nothing counts as
   drawn before, and DC_vFinishBlit marks what was added (text: its boxes and glyph cells, arcs and
   ellipses: their spans, paths: their region and lines; not the clip bounds) */
#define DCPREP_ACCUM_DEST      0x40
VOID FASTCALL DC_vPrepareDCsForBlitEx(PDC pdcDest, const RECT* rcDest, PDC pdcSrc, const RECT* rcSrc, FLONG fl);
typedef enum _CLIPLIMIT
{
    CLIPLIM_BITBLT,    /* IntEngBitBlt: always clips to the bounds */
    CLIPLIM_ALPHA,     /* IntEngAlphaBlend: empty bounds draw nothing, a DC_TRIVIAL clip with other bounds is not clipped */
    CLIPLIM_NOTRIVIAL  /* IntEngTransparentBlt, IntEngStretchBlt: the bounds of a DC_TRIVIAL clip are ignored */
} CLIPLIMIT;
VOID FASTCALL DC_vGetClipLimit(PDC pdc, CLIPLIMIT kind, RECTL *prcl);

VOID NTAPI DC_vRestoreDC(IN PDC pdc, INT iSaveLevel);
BOOL FASTCALL DC_bSurfaceInSavedState(_In_ PDC pdc, _In_ PSURFACE psurf);
VOID FASTCALL DC_vReleaseSurface(_In_ PDC pdc, _In_opt_ PSURFACE psurf);

VOID NTAPI DC_vFreeDcAttr(PDC pdc);
VOID NTAPI DC_vInitDc(PDC pdc, DCTYPE dctype, PPDEVOBJ ppdev);

/* The miter limit goes in and out as the bits of a FLOAT: a FLOATL is an integer type on x86, an assignment
   would convert the value and drop its fraction */
FORCEINLINE
VOID
DC_vSetMiterLimit(PDC pdc, ULONG ulBits)
{
    C_ASSERT(sizeof(pdc->dclevel.laPath.eMiterLimit) == sizeof(ulBits));
    RtlCopyMemory(&pdc->dclevel.laPath.eMiterLimit, &ulBits, sizeof(ulBits));
}

FORCEINLINE
ULONG
DC_ulGetMiterLimit(PDC pdc)
{
    ULONG ulBits;

    RtlCopyMemory(&ulBits, &pdc->dclevel.laPath.eMiterLimit, sizeof(ulBits));
    return ulBits;
}

HDC FASTCALL IntGdiCreateDisplayDC(HDEV hDev, ULONG DcType, BOOL EmptyDC);
BOOL FASTCALL IntGdiCleanDC(HDC hDC);
VOID FASTCALL IntvGetDeviceCaps(PPDEVOBJ, PDEVCAPS);
VOID FASTCALL IntUpdateBoundsRect(PDC,PRECTL);

/*
 * A redirected window DC (DC_REDIRECTION) presents what its primitives wrote: prcl (device coordinates, may be
 * unordered) is added to what the current primitive drew, clipped to the DC's clip bounds. A no-op otherwise.
 */
FORCEINLINE
VOID
DC_vRedirAddDrawn(PDC pdc, const RECTL *prcl)
{
    RECTL rc;

    if (!DC_REDIR_TRACKS(pdc))
        return;
    rc = *prcl;
    RECTL_vMakeWellOrdered(&rc);
    if (!RECTL_bIntersectRect(&rc, &rc, &pdc->erclClip))
        return;
    if (RECTL_bIsEmptyRect(&pdc->rclRedirDraw))
        pdc->rclRedirDraw = rc;
    else
        RECTL_bUnionRect(&pdc->rclRedirDraw, &pdc->rclRedirDraw, &rc);
}

/*
 * The same for a rectangle whose right and bottom edges are drawn too (inclusive bounds of points, a rectangle with
 * its pen), with lInflate pixels around it; computed in 64 bits and clamped, so extreme coordinates still give a
 * rectangle that contains what was drawn.
 */
FORCEINLINE
VOID
DC_vRedirAddInclusive(PDC pdc, const RECTL *prcl, LONG lInflate)
{
    RECTL rc;
    LONGLONG l, t, r, b;

    if (!DC_REDIR_TRACKS(pdc))
        return;
    rc = *prcl;
    RECTL_vMakeWellOrdered(&rc);
    l =(LONGLONG)rc.left - lInflate;
    t = (LONGLONG)rc.top - lInflate;
    r = (LONGLONG)rc.right + lInflate + 1;
    b = (LONGLONG)rc.bottom + lInflate + 1;
    rc.left = (LONG)max(l, -(LONGLONG)0x80000000);
    rc.top = (LONG)max(t, -(LONGLONG)0x80000000);
    rc.right = (LONG)min(r, (LONGLONG)0x7FFFFFFF);
    rc.bottom = (LONG)min(b, (LONGLONG)0x7FFFFFFF);
    DC_vRedirAddDrawn(pdc, &rc);
}

/*
 * A primitive that prepares the DC itself with DCPREP_ACCUM_DEST can run inside another one (a path stroked as
 * polylines, PolyPolyline): prclOuter, what the outer one counted as drawn before (saved before the inner prepare),
 * is added back after the inner DC_vFinishBlit, so the outer DC_vFinishBlit still marks it. A prepare inside
 * another one on the same DC keeps what is counted already (DC_vPrepareDCsForBlitEx adds to it), so this only
 * makes sure of it. Outside of another primitive the value is never marked: the first prepare sets rclRedirDraw anew.
 */
FORCEINLINE
VOID
DC_vRedirKeepOuter(PDC pdc, const RECTL *prclOuter)
{
    if (RECTL_bIsEmptyRect(prclOuter))
        return;
    if (RECTL_bIsEmptyRect(&pdc->rclRedirDraw))
        pdc->rclRedirDraw = *prclOuter;
    else
        RECTL_bUnionRect(&pdc->rclRedirDraw, &pdc->rclRedirDraw, prclOuter);
}

/* The same for points drawn with a one-pixel pen (cosmetic lines): their bounds and one pixel around */
FORCEINLINE
VOID
DC_vRedirAddPoints(PDC pdc, const POINTL *ppt, ULONG cpt)
{
    RECTL rc;
    ULONG i;

    if (!DC_REDIR_TRACKS(pdc) || !cpt)
        return;
    rc.left = rc.right = ppt[0].x;
    rc.top = rc.bottom = ppt[0].y;
    for (i = 1; i < cpt; i++)
    {
        rc.left = min(rc.left, ppt[i].x);
        rc.right = max(rc.right, ppt[i].x);
        rc.top = min(rc.top, ppt[i].y);
        rc.bottom = max(rc.bottom, ppt[i].y);
    }
    DC_vRedirAddInclusive(pdc, &rc, 1);
}

BOOL NTAPI GreSetDCOwner(HDC hdc, ULONG ulOwner);
HDC APIENTRY GreCreateCompatibleDC(HDC hdc, BOOL bAltDc);

VOID
NTAPI
DC_vSetBrushOrigin(PDC pdc, LONG x, LONG y);

/*
 * GreRedirBindDC changes the surface of a window DC from any process (and from the frame timer), where
 * the DC's attributes (pdcattr: user-mode memory of the process that owns the DC) must not be touched.
 * It leaves DC_REDIR_ATTRDIRTY; the brushes are marked for realizing again here, where the DC is locked
 * by its owner (or is public, with its attributes in the kernel).
 */
#define DIRTY_DEFAULT (DIRTY_CHARSET | DIRTY_BACKGROUND | DIRTY_TEXT | DIRTY_LINE | DIRTY_FILL)

FORCEINLINE
VOID
DC_vApplyRedirAttrDirty(PDC pdc)
{
    if (pdc->fs & DC_REDIR_ATTRDIRTY)
    {
        /* The lock checks the owner before it waits: the DC may belong to another process by now
         * (GreSetDCOwner while this thread waited). Its owner applies the mark then. */
        if (pdc->pdcattr != &pdc->dcattr && GreGetObjectOwner(pdc->BaseObject.hHmgr) != GDI_OBJ_HMGR_POWNED)
            return;
        pdc->fs &= ~DC_REDIR_ATTRDIRTY;
        /* As DC_vUpdateDC did for a surface change */
        pdc->pdcattr->ulDirty_ |= DIRTY_DEFAULT;
    }
}

/* The layout that counts for the call that holds the DC. Only a memory DC is mirrored, and not one that stands for a page
   of a printer (gdi32 keeps its data for the page at pvLDC). */
FORCEINLINE
VOID
DC_vUseLayout(PDC pdc, DWORD dwLayout)
{
    pdc->dwLayout = dwLayout;
    pdc->bMirrored = (dwLayout & LAYOUT_RTL) && pdc->dctype == DCTYPE_MEMORY && pdc->pdcattr->pvLDC == NULL;
}

/* User mode can write the attributes at any time, so the layout is read once, when a call gets the DC */
FORCEINLINE
VOID
DC_vReadLayout(PDC pdc)
{
    DC_vUseLayout(pdc, *(volatile DWORD *)&pdc->pdcattr->dwLayout);
}

/* The same for DCs that were locked together: one that the caller held before keeps what was read then */
FORCEINLINE
VOID
DC_vReadLayouts(PGDIOBJ *apObj, ULONG cObj)
{
    ULONG i, j, cLocks;

    for (i = 0; i < cObj; i++)
    {
        PDC pdc = (PDC)apObj[i];

        if (!pdc)
            continue;
        for (j = 0, cLocks = 0; j < cObj; j++)
            cLocks += (apObj[j] == apObj[i]);
        if (pdc->BaseObject.cExclusiveLock == cLocks)
            DC_vReadLayout(pdc);
    }
}

FORCEINLINE
PDC
DC_LockDc(HDC hdc)
{
    PDC pdc;

    pdc = (PDC)GDIOBJ_LockObject(hdc, GDIObjType_DC_TYPE);
    if (pdc)
    {
        ASSERT((GDI_HANDLE_GET_TYPE(pdc->BaseObject.hHmgr) == GDILoObjType_LO_DC_TYPE) ||
               (GDI_HANDLE_GET_TYPE(pdc->BaseObject.hHmgr) == GDILoObjType_LO_ALTDC_TYPE));
        ASSERT(pdc->dclevel.plfnt != NULL);
        ASSERT(GDI_HANDLE_GET_TYPE(((POBJ)pdc->dclevel.plfnt)->hHmgr) == GDILoObjType_LO_FONT_TYPE);
        DC_vApplyRedirAttrDirty(pdc);
        if (pdc->BaseObject.cExclusiveLock == 1)
            DC_vReadLayout(pdc);
    }

    return pdc;
}

/* Lock a DC whatever process owns it. Only for the window manager's own
 * bookkeeping of the DCs it hands out: a DC that is in use by another process
 * is owned by that process, and DC_LockDc cannot reach it. Such a DC is not
 * waited for (see GDIOBJ_LockObjectEx): the result is NULL if it stays locked.
 * The layout is not read: the attributes can belong to another process. */
FORCEINLINE
PDC
DC_LockDcAnyOwner(HDC hdc)
{
    PDC pdc;

    pdc = (PDC)GDIOBJ_LockObjectEx(hdc, GDIObjType_DC_TYPE, GDIOBJFLAG_IGNOREPID);
    if (pdc)
    {
        ASSERT((GDI_HANDLE_GET_TYPE(pdc->BaseObject.hHmgr) == GDILoObjType_LO_DC_TYPE) ||
               (GDI_HANDLE_GET_TYPE(pdc->BaseObject.hHmgr) == GDILoObjType_LO_ALTDC_TYPE));
        ASSERT(pdc->dclevel.plfnt != NULL);
        ASSERT(GDI_HANDLE_GET_TYPE(((POBJ)pdc->dclevel.plfnt)->hHmgr) == GDILoObjType_LO_FONT_TYPE);
    }

    return pdc;
}

FORCEINLINE
VOID
DC_UnlockDc(PDC pdc)
{
    ASSERT(pdc->dclevel.plfnt != NULL);
    ASSERT(GDI_HANDLE_GET_TYPE(((POBJ)pdc->dclevel.plfnt)->hHmgr) == GDILoObjType_LO_FONT_TYPE);
    /* Every primitive finishes the DC before the last lock of it goes */
    ASSERT(pdc->BaseObject.cExclusiveLock > 1 || pdc->cPrepared == 0);

    /* One that did not would leave the DC prepared for every later primitive on it, which would then take neither
       the device lock nor the blind decision: finish it here, in every build */
    if (pdc->BaseObject.cExclusiveLock == 1 && pdc->cPrepared != 0)
        DC_vFinishLeakedPrepares(pdc);

    GDIOBJ_vUnlockObject(&pdc->BaseObject);
}

FORCEINLINE
VOID
DC_vSelectSurface(PDC pdc, PSURFACE psurfNew)
{
    PSURFACE psurfOld = pdc->dclevel.pSurface;
    /* The mark of the surface (hdc) is not touched here, see DC_vReleaseSurface */
    if (psurfOld)
        SURFACE_ShareUnlockSurface(psurfOld);
    if (psurfNew)
        GDIOBJ_vReferenceObjectByPointer((POBJ)psurfNew);
    pdc->dclevel.pSurface = psurfNew;
}

FORCEINLINE
VOID
DC_vSelectFillBrush(PDC pdc, PBRUSH pbrFill)
{
    PBRUSH pbrFillOld = pdc->dclevel.pbrFill;
    if (pbrFillOld)
        BRUSH_ShareUnlockBrush(pbrFillOld);
    if (pbrFill)
        GDIOBJ_vReferenceObjectByPointer((POBJ)pbrFill);
    pdc->dclevel.pbrFill = pbrFill;
}

FORCEINLINE
VOID
DC_vSelectLineBrush(PDC pdc, PBRUSH pbrLine)
{
    PBRUSH pbrLineOld = pdc->dclevel.pbrLine;
    if (pbrLineOld)
        BRUSH_ShareUnlockBrush(pbrLineOld);
    if (pbrLine)
        GDIOBJ_vReferenceObjectByPointer((POBJ)pbrLine);
    pdc->dclevel.pbrLine = pbrLine;
}

FORCEINLINE
VOID
DC_vSelectPalette(PDC pdc, PPALETTE ppal)
{
    PPALETTE ppalOld = pdc->dclevel.ppal;
    if (ppalOld)
        PALETTE_ShareUnlockPalette(ppalOld);
    if (ppal)
        GDIOBJ_vReferenceObjectByPointer((POBJ)ppal);
    pdc->dclevel.ppal = ppal;
}

VOID FASTCALL DC_vRefreshBrushPalettes(PDC pdc);
VOID FASTCALL DC_vSelectColorSpace(PDC pdc, struct _COLORSPACE *pcs);

extern _Notnull_ PBRUSH pbrDefaultBrush;
extern _Notnull_ PSURFACE psurfDefaultBitmap;

#define ASSERT_DC_PREPARED(pdc) NT_ASSERT((pdc)->fs & DC_PREPARED)

#endif /* not __WIN32K_DC_H */
