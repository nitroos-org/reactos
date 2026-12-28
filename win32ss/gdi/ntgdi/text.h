#pragma once

#define TAG_FINF        'FNIF'
//
// EXSTROBJ flags.
//
#define TO_MEM_ALLOCATED    0x0001
#define TO_ALL_PTRS_VALID   0x0002
#define TO_VALID            0x0004
#define TO_ESC_NOT_ORIENT   0x0008
#define TO_PWSZ_ALLOCATED   0x0010
#define TSIM_UNDERLINE1     0x0020
#define TSIM_UNDERLINE2     0x0040
#define TSIM_STRIKEOUT      0x0080
#define TO_HIGHRESTEXT      0x0100
#define TO_BITMAPS          0x0200
#define TO_PARTITION_INIT   0x0400
#define TO_ALLOC_FACENAME   0x0800
#define TO_SYS_PARTITION    0x1000
//
// Extended STROBJ
//
typedef struct _STRGDI
{
  STROBJ    StrObj; // Text string object header.
  FLONG     flTO;
  INT       cgposCopied;
  INT       cgposPositionsEnumerated;
  PVOID     prfo;  // PRFONT -> PFONTGDI
  PGLYPHPOS pgpos;
  POINTFIX  ptfxRef;
  POINTFIX  ptfxUpdate;
  POINTFIX  ptfxEscapement;
  RECTFX    rcfx;
  FIX       fxExtent;
  FIX       fxExtra;
  FIX       fxBreakExtra;
  DWORD     dwCodePage;
  INT       cExtraRects;
  RECTL     arclExtra[3];
  RECTL     rclBackGroundSave;
  PWCHAR    pwcPartition;
  PLONG     plPartition;
  PLONG     plNext;
  PGLYPHPOS pgpNext;
  PLONG     plCurrentFont;
  POINTL    ptlBaseLineAdjust;
  INT       cTTSysGlyphs;
  INT       cSysGlyphs;
  INT       cDefGlyphs;
  INT       cNumFaceNameGlyphs;
  PVOID     pacFaceNameGlyphs;
  ULONG     acFaceNameGlyphs[8];
} STRGDI, *PSTRGDI;

#define TEXTOBJECT_INIT 0x00010000

/* GDI logical font object */
typedef struct _LFONT
{
  /* Header for all gdi objects in the handle table.
     Do not (re)move this. */
   BASEOBJECT    BaseObject;
   LFTYPE        lft;
   FLONG         fl;
   FONTOBJ      *Font;
   WCHAR         TextFace[LF_FULLFACESIZE + 1]; /* All of it in use: a family name that can be longer, see TextIntGetFamilyName */
   DWORD         dwOffsetEndArray;
// Fixed:
   ENUMLOGFONTEXDVW logfont;
   EX_PUSH_LOCK lock;
   LONG lSelected;      /* How many DCs and saved DC states have the font selected, and the flags below. Interlocked. */
} TEXTOBJ, *PTEXTOBJ, LFONT, *PLFONT;

/* The process has deleted the font while it was selected: it goes with the last DC that lets go of it */
#define LFONT_DELETE_PENDING    0x40000000
/* The thread that sets this flag deletes the font. No DC can select it any more. */
#define LFONT_DELETED           0x20000000
#define LFONT_SELECTED_MASK     0x1FFFFFFF

/*  Internal interface  */

#define LFONT_AllocFontWithHandle() ((PLFONT)GDIOBJ_AllocObjWithHandle(GDI_OBJECT_TYPE_FONT, sizeof(TEXTOBJ)))
#define LFONT_ShareLockFont(hfont) (PLFONT)GDIOBJ_ReferenceObjectByHandle(hfont, GDIObjType_LFONT_TYPE)
#define LFONT_ShareUnlockFont(plfnt) GDIOBJ_vDereferenceObject((POBJ)plfnt)
#define LFONT_UnlockFont(plfnt) GDIOBJ_vUnlockObject((POBJ)plfnt)

FORCEINLINE
PTEXTOBJ
TEXTOBJ_LockText(HFONT hfont)
{
    PLFONT plfnt = LFONT_ShareLockFont(hfont);
    if (plfnt != 0)
    {
        KeEnterCriticalRegion();
        ExAcquirePushLockExclusive(&plfnt->lock);
    }
    return plfnt;
}

FORCEINLINE
VOID
TEXTOBJ_UnlockText(PLFONT plfnt)
{
    ExReleasePushLockExclusive(&plfnt->lock);
    KeLeaveCriticalRegion();
    LFONT_ShareUnlockFont(plfnt);
}

/* A DC holds its font with LFONT_SelectFont or LFONT_vAddSelection, and lets go of it with LFONT_vDeselect */
PLFONT FASTCALL LFONT_SelectFont(_In_ HFONT hfont);
VOID FASTCALL LFONT_vAddSelection(_Inout_ PLFONT plfnt);
VOID FASTCALL LFONT_vDeselect(_Inout_ PLFONT plfnt);
BOOL FASTCALL LFONT_bDeleteFont(_In_ HFONT hfont);

/* dwFlags for IntGdiAddFontResourceEx */
#define AFRX_WRITE_REGISTRY 0x1
#define AFRX_ALTERNATIVE_PATH 0x2
#define AFRX_DOS_DEVICE_PATH 0x4
/* The file is opened with the access rights of the calling thread, not the system's */
#define AFRX_CHECK_ACCESS 0x8

PTEXTOBJ FASTCALL RealizeFontInit(HFONT);
NTSTATUS FASTCALL TextIntRealizeFont(HFONT,PTEXTOBJ);
NTSTATUS FASTCALL TextIntGetFamilyName(_In_ PTEXTOBJ TextObj, _Out_ PUNICODE_STRING Name);
VOID NTAPI LFONT_vCleanup(PVOID ObjectBody);
NTSTATUS FASTCALL TextIntCreateFontIndirect(CONST LPLOGFONTW lf, HFONT *NewFont);
BYTE FASTCALL IntCharSetFromCodePage(UINT uCodePage);
BOOL FASTCALL InitFontSupport(VOID);
VOID FASTCALL FreeFontSupport(VOID);
BOOL FASTCALL IntIsFontRenderingEnabled(VOID);
BOOL FASTCALL IntIsFontRenderingEnabled(VOID);
VOID FASTCALL IntEnableFontRendering(BOOL Enable);
ULONG FASTCALL FontGetObject(PTEXTOBJ TextObj, ULONG Count, PVOID Buffer);
VOID FASTCALL IntLoadSystemFonts(VOID);
extern UNICODE_STRING g_FontRegPath;
BOOL PathIsRelativeW(_In_ LPCWSTR lpszPath);
BOOL FASTCALL IntLoadFontsInRegistry(VOID);
extern UNICODE_STRING g_FontSubstRegPath;
BOOL FASTCALL IntLoadFontSubstList(PLIST_ENTRY pHead);
VOID FASTCALL IntGdiCleanupPrivateFontsForProcess(VOID);
VOID FASTCALL IntGdiCleanupRealizationIdsForProcess(PPROCESSINFO Win32Process);
INT FASTCALL IntGdiAddFontResourceEx(
    _In_ PCUNICODE_STRING FileName,
    _In_ DWORD cFiles,
    _In_ DWORD Characteristics,
    _In_ DWORD dwFlags);
BOOL FASTCALL IntGdiRemoveFontResource(
    _In_ PCUNICODE_STRING FileName,
    _In_ DWORD cFiles,
    _In_ DWORD dwFlags);
HANDLE FASTCALL IntGdiAddFontMemResource(PVOID Buffer, DWORD dwSize, PDWORD pNumAdded);
BOOL FASTCALL IntGdiRemoveFontMemResource(HANDLE hMMFont);
ULONG FASTCALL ftGdiGetGlyphOutline(PDC, WCHAR, UINT, LPGLYPHMETRICS, ULONG, PVOID, const MAT2*, BOOL);
INT FASTCALL IntGetOutlineTextMetrics(PFONTGDI, UINT, OUTLINETEXTMETRICW*, BOOL, const LOGFONTW*);

BOOL
FASTCALL
TextIntUpdateSize(
    _In_ PTEXTOBJ TextObj,
    _In_ PFONTGDI FontGDI,
    _In_ BOOL bDoLock);

INT FASTCALL
TextIntGetOutlineTextMetrics(
    _In_ PTEXTOBJ TextObj,
    _In_ PFONTGDI FontGDI,
    _In_ UINT Size,
    _Out_opt_ OUTLINETEXTMETRICW *Otm,
    _In_opt_ const LOGFONTW *plfStyle);

BOOL FASTCALL ftGdiGetRasterizerCaps(LPRASTERIZER_STATUS);
BOOL FASTCALL TextIntGetTextExtentPoint(PDC, PTEXTOBJ, PCWCH, INT, ULONG, PINT, PINT, PSIZE, FLONG);
BOOL FASTCALL ftGdiGetTextMetricsW(HDC,PTMW_INTERNAL);
DWORD FASTCALL IntGetFontLanguageInfo(PDC);
INT FASTCALL ftGdiGetTextCharsetInfo(PDC,PFONTSIGNATURE,DWORD);
DWORD FASTCALL ftGetFontUnicodeRanges(PFONTGDI, PGLYPHSET);
DWORD FASTCALL ftGdiGetFontData(PFONTGDI,DWORD,DWORD,PVOID,DWORD);
BOOL FASTCALL IntGdiGetFontResourceInfo(PUNICODE_STRING,PVOID,DWORD*,DWORD);
BOOL FASTCALL ftGdiRealizationInfo(PFONTGDI,PREALIZATION_INFO);
BOOL FASTCALL ftGdiGetRealizationInfo(PFONTGDI FontGDI, const LOGFONTW *LogFont, const MATRIX *pmx, PREALIZATION_INFO Info);
BOOL FASTCALL ftGdiGetFontFileInfo(ULONG InstanceId, ULONG FileIndex, PFONT_FILE_INFO *ppInfo, PSIZE_T pcbInfo);
BOOL FASTCALL ftGdiGetFontFileData(ULONG InstanceId, ULONG FileIndex, ULONGLONG Offset, PVOID pvBuf, SIZE_T cjBuf);
BOOL FASTCALL ftGdiGetFontRealization(PFONTGDI FontGDI, const LOGFONTW *LogFont, const MATRIX *pmx, PFONT_REALIZATION_INFO Info);
DWORD FASTCALL ftGdiGetKerningPairs(PTEXTOBJ,DWORD,LPKERNINGPAIR);
BOOL
APIENTRY
GreExtTextOutW(
    _In_ HDC hDC,
    _In_ INT XStart,
    _In_ INT YStart,
    _In_ UINT fuOptions,
    _In_opt_ PRECTL lprc,
    _In_reads_opt_(Count) PCWCH String,
    _In_ INT Count,
    _In_opt_ const INT *Dx,
    _In_ DWORD dwCodePage);
DWORD FASTCALL IntGetCharDimensions(HDC, PTEXTMETRICW, PDWORD);
BOOL FASTCALL GreGetTextExtentW(HDC, PCWCH, INT, PSIZE, UINT);
BOOL FASTCALL GreGetTextExtentExW(HDC, PCWCH, ULONG, ULONG, PULONG, PULONG, PSIZE, FLONG);
BOOL FASTCALL GreTextOutW(HDC, INT, INT, PCWCH, INT);
HFONT FASTCALL GreCreateFontIndirectW(_In_ const LOGFONTW *lplf);
BOOL WINAPI GreGetTextMetricsW( _In_  HDC hdc, _Out_ LPTEXTMETRICW lptm);

#define IntLockProcessPrivateFonts(W32Process) \
  ExEnterCriticalRegionAndAcquireFastMutexUnsafe(&W32Process->PrivateFontListLock)

#define IntUnLockProcessPrivateFonts(W32Process) \
  ExReleaseFastMutexUnsafeAndLeaveCriticalRegion(&W32Process->PrivateFontListLock)

BOOL APIENTRY
GreGetCharWidthW(
    _In_ HDC hDC,
    _In_ UINT FirstChar,
    _In_ UINT Count,
    _In_reads_opt_(Count) PCWCH Safepwc,
    _In_ FLONG fl,
    _Out_writes_bytes_(Count * sizeof(INT)) PVOID pTmpBuffer);

BOOL APIENTRY
GreGetCharABCWidthsW(
    _In_ HDC hDC,
    _In_ UINT FirstChar,
    _In_ UINT Count,
    _In_reads_opt_(Count) PCWCH Safepwch,
    _In_ FLONG fl,
    _Out_writes_bytes_(Count * sizeof(ABC)) PVOID SafeBuffer);

BOOL APIENTRY
GreGetCharWidthInfo(
    _In_ HDC hDC,
    _Out_ PCHWIDTHINFO pInfo);

DWORD APIENTRY
GreGetGlyphIndicesW(
    _In_ HDC hdc,
    _In_reads_opt_(cwc) PCWCH pwc,
    _In_ INT cwc,
    _Out_writes_opt_(cwc) PWORD pgi,
    _In_ DWORD iMode,
    _In_ BOOL bSubset);
