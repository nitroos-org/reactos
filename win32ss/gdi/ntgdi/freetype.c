/*
 * PROJECT:         ReactOS win32 kernel mode subsystem
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         FreeType font engine interface
 * PROGRAMMERS:     Copyright 2001 Huw D M Davies for CodeWeavers.
 *                  Copyright 2006 Dmitry Timoshkov for CodeWeavers.
 *                  Copyright 2016-2026 Katayama Hirofumi MZ.
 */

#include <win32k.h>

#include FT_GLYPH_H
#include FT_TYPE1_TABLES_H
#include FT_TRUETYPE_TABLES_H
#include FT_TRUETYPE_TAGS_H
#include FT_TRIGONOMETRY_H
#include FT_BITMAP_H
#include FT_OUTLINE_H
#include FT_WINFONTS_H
#include FT_SFNT_NAMES_H
#include FT_SYNTHESIS_H
#include FT_TRUETYPE_IDS_H
#include FT_MODULE_H
#include FT_LCD_FILTER_H
#include FT_GASP_H
#include <freetype/internal/ftcalc.h> // INT_TO_FIXED

#include <gdi/eng/floatobj.h>
#include "font.h"
#include "utils.h"

#define NDEBUG
#include <debug.h>
DBG_DEFAULT_CHANNEL(GdiFont);

/* A copy of a LOGFONTW whose face name can be used as a string: all LF_FACESIZE characters of
 * lfFaceName can be in use, the terminator is behind them */
typedef struct _TERMINATED_LOGFONTW
{
    LOGFONTW LogFont;
    WCHAR Terminator;
} TERMINATED_LOGFONTW, *PTERMINATED_LOGFONTW;

C_ASSERT(FIELD_OFFSET(TERMINATED_LOGFONTW, Terminator) ==
         FIELD_OFFSET(TERMINATED_LOGFONTW, LogFont.lfFaceName) + LF_FACESIZE * sizeof(WCHAR));

static inline VOID
IntCopyLogFont(
    _Out_ PTERMINATED_LOGFONTW pCopy,
    _In_ const LOGFONTW *pLogFont)
{
    pCopy->LogFont = *pLogFont;
    pCopy->Terminator = UNICODE_NULL;
}

typedef struct _FONTLINK
{
    LIST_ENTRY ListEntry; //< Entry in the FONTLINK_CHAIN::FontLinkList
    BOOL bIgnore;
    LOGFONTW LogFont;
    PSHARED_FACE SharedFace;
} FONTLINK, *PFONTLINK;

typedef struct _FONTLINK_ENTRY
{
    LIST_ENTRY ListEntry;
    WCHAR lfFaceName[LF_FACESIZE];
    PZZWSTR pszzFontLink;
} FONTLINK_ENTRY, *PFONTLINK_ENTRY;

typedef struct _FONTLINK_CHAIN
{
    LIST_ENTRY FontLinkList; //< List of FONTLINK's
    LOGFONTW LogFont;
    PCZZWSTR pszzFontLink;
    PTEXTOBJ pBaseTextObj;
    FT_Face pDefFace;
} FONTLINK_CHAIN, *PFONTLINK_CHAIN;

#define FONTLINK_DEFAULT_CHAR 0x30FB // U+30FB (KATAKANA MIDDLE DOT)

static RTL_STATIC_LIST_HEAD(g_FontLinkEntries); // The list of FONTLINK_ENTRY
static DWORD s_chFontLinkDefaultChar = FONTLINK_DEFAULT_CHAR;
static WCHAR s_szDefFontLinkFileName[MAX_PATH] = L"";
static WCHAR s_szDefFontLinkFontName[MAX_PATH] = L"";
static BOOL s_fFontLinkUseAnsi = FALSE;
static BOOL s_fFontLinkUseOem = FALSE;
static BOOL s_fFontLinkUseSymbol = FALSE;

static inline NTSTATUS
FontLink_LoadSettings(VOID)
{
    NTSTATUS Status;
    HKEY hKey;
    DWORD cbData, dwValue;

    // Set the default values
    s_chFontLinkDefaultChar = FONTLINK_DEFAULT_CHAR;

    // Open the registry key
    Status = RegOpenKey(
        L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\FontLink",
        &hKey);
    if (!NT_SUCCESS(Status))
        return Status;

    cbData = sizeof(dwValue);
    Status = RegQueryValue(hKey, L"FontLinkDefaultChar", REG_DWORD, &dwValue, &cbData);
    if (NT_SUCCESS(Status) && cbData == sizeof(dwValue))
        s_chFontLinkDefaultChar = dwValue;

    ZwClose(hKey); // Close the registry key
    return STATUS_SUCCESS;
}

static inline NTSTATUS
FontLink_LoadDefaultFonts(VOID)
{
    NTSTATUS Status;
    HKEY hKey;
    DWORD cbData;
    WCHAR szValue[MAX_PATH];

    // Set the default values
    s_szDefFontLinkFileName[0] = s_szDefFontLinkFontName[0] = UNICODE_NULL;

    // Open the registry key
    Status = RegOpenKey(
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\FontAssoc\\Associated DefaultFonts",
        &hKey);
    if (!NT_SUCCESS(Status))
        return Status;

    cbData = sizeof(szValue);
    Status = RegQueryValue(hKey, L"AssocSystemFont", REG_SZ, szValue, &cbData);
    if (NT_SUCCESS(Status))
    {
        szValue[_countof(szValue) - 1] = UNICODE_NULL; // Avoid buffer overrun
        RtlStringCchCopyW(s_szDefFontLinkFileName, _countof(s_szDefFontLinkFileName), szValue);
    }

    cbData = sizeof(szValue);
    Status = RegQueryValue(hKey, L"FontPackage", REG_SZ, szValue, &cbData);
    if (NT_SUCCESS(Status))
    {
        szValue[_countof(szValue) - 1] = UNICODE_NULL; // Avoid buffer overrun
        RtlStringCchCopyW(s_szDefFontLinkFontName, _countof(s_szDefFontLinkFontName), szValue);
    }

    ZwClose(hKey); // Close the registry key
    return STATUS_SUCCESS;
}

static inline NTSTATUS
FontLink_LoadDefaultCharset(VOID)
{
    NTSTATUS Status;
    HKEY hKey;
    DWORD cbData;
    WCHAR szValue[8];

    // Set the default values
    s_fFontLinkUseAnsi = s_fFontLinkUseOem = s_fFontLinkUseSymbol = FALSE;

    // Open the registry key
    Status = RegOpenKey(
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\FontAssoc\\Associated Charset",
        &hKey);
    if (!NT_SUCCESS(Status))
        return Status;

    cbData = sizeof(szValue);
    Status = RegQueryValue(hKey, L"ANSI(00)", REG_SZ, szValue, &cbData);
    if (NT_SUCCESS(Status))
    {
        szValue[_countof(szValue) - 1] = UNICODE_NULL; // Avoid buffer overrun
        s_fFontLinkUseAnsi = !_wcsicmp(szValue, L"YES");
    }

    cbData = sizeof(szValue);
    Status = RegQueryValue(hKey, L"OEM(FF)", REG_SZ, szValue, &cbData);
    if (NT_SUCCESS(Status))
    {
        szValue[_countof(szValue) - 1] = UNICODE_NULL; // Avoid buffer overrun
        s_fFontLinkUseOem = !_wcsicmp(szValue, L"YES");
    }

    cbData = sizeof(szValue);
    Status = RegQueryValue(hKey, L"SYMBOL(02)", REG_SZ, szValue, &cbData);
    if (NT_SUCCESS(Status))
    {
        szValue[_countof(szValue) - 1] = UNICODE_NULL; // Avoid buffer overrun
        s_fFontLinkUseSymbol = !_wcsicmp(szValue, L"YES");
    }

    ZwClose(hKey); // Close the registry key
    return STATUS_SUCCESS;
}

static inline VOID
FontLink_Destroy(_Inout_ PFONTLINK pLink)
{
    ExFreePoolWithTag(pLink, TAG_FONT);
}

static inline BOOL
FontLink_Chain_IsPopulated(const FONTLINK_CHAIN *pChain)
{
    return pChain->LogFont.lfFaceName[0];
}

/* TPMF_FIXED_PITCH is confusing; brain-dead api */
#ifndef _TMPF_VARIABLE_PITCH
    #define _TMPF_VARIABLE_PITCH    TMPF_FIXED_PITCH
#endif

/* Is bold emulation necessary? */
#define EMUBOLD_NEEDED(original, request) \
    (((request) != FW_DONTCARE) && ((request) - (original) >= FW_BOLD - FW_MEDIUM))

/* Simulations a request gets on a face: exactly what the glyph code emboldens / obliques */
#define EMU_BOLD_FLAG   0x1
#define EMU_ITALIC_FLAG 0x2
#define EMU_FLAGS(FontGDI, plf) \
    ((plf) == NULL ? 0 : \
     ((EMUBOLD_NEEDED((FontGDI)->OriginalWeight, (plf)->lfWeight) ? EMU_BOLD_FLAG : 0) | \
      (((plf)->lfItalic && !(FontGDI)->OriginalItalic) ? EMU_ITALIC_FLAG : 0)))

/* How the bold of a font is emulated, see IntGetEmuBoldMode. The outline is made heavier in both ways */
#define EMUBOLD_OUTLINE   1 /* and the width is the one of the heavier outline */
#define EMUBOLD_PIXELS    2 /* and the width is a whole number of pixels, see IntAddEmuBoldAdvance */
#define EMUBOLD_SCALED    3 /* and the width is a pixel of the device more, see IntAddEmuBoldScaledAdvance */

static LONG g_FontInstanceIdCounter = 0;
static LONG g_FontLoadIdCounter = 0;
static const FT_Matrix identityMat = {(1 << 16), 0, 0, (1 << 16)};

FT_Library  g_FreeTypeLibrary;

/* registry */
UNICODE_STRING g_FontRegPath =
    RTL_CONSTANT_STRING(L"\\REGISTRY\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts");
UNICODE_STRING g_FontSubstRegPath =
    RTL_CONSTANT_STRING(L"\\REGISTRY\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\FontSubstitutes");

/* The FreeType library is not thread safe, so we have
   to serialize access to it */
static PFAST_MUTEX      g_FreeTypeLock;

static RTL_STATIC_LIST_HEAD(g_FontListHead);
static BOOL             g_RenderingEnabled = TRUE;

/* Changes (FreeType lock held) whenever a face enters or leaves g_FontListHead; never 0 */
static ULONG            g_FontListGeneration = 1;

/* The face FindBestFontFromList picked for a logical font from the system list, kept while that
   list is unchanged: realizing a font compares the request with every installed face, which takes
   hundreds of microseconds under the FreeType lock, and programs create the same fonts again and
   again. Used only for processes without private fonts. FreeType lock. */
#define REALIZE_CACHE_SIZE 64
typedef struct _REALIZE_CACHE_ENTRY
{
    ULONG Generation; /* 0 = empty */
    ULONG Penalty;
    FONTOBJ *Font;
    LOGFONTW LogFont;
} REALIZE_CACHE_ENTRY, *PREALIZE_CACHE_ENTRY;
static REALIZE_CACHE_ENTRY g_RealizeCache[REALIZE_CACHE_SIZE];

#define ASSERT_FREETYPE_LOCK_HELD() \
    ASSERT(g_FreeTypeLock->Owner == KeGetCurrentThread())

#define ASSERT_FREETYPE_LOCK_NOT_HELD() \
    ASSERT(g_FreeTypeLock->Owner != KeGetCurrentThread())

#define IntLockFreeType() \
do { \
    ASSERT_FREETYPE_LOCK_NOT_HELD(); \
    ExEnterCriticalRegionAndAcquireFastMutexUnsafe(g_FreeTypeLock); \
} while (0)

#define IntUnLockFreeType() \
do { \
    ASSERT_FREETYPE_LOCK_HELD(); \
    ExReleaseFastMutexUnsafeAndLeaveCriticalRegion(g_FreeTypeLock); \
} while(0)

static inline VOID
IntFontListChanged(VOID)
{
    ASSERT_FREETYPE_LOCK_HELD();
    if (++g_FontListGeneration == 0)
        g_FontListGeneration = 1;
}

/* The glyph bitmap cache keeps at most MAX_FONT_CACHE glyphs and MAX_FONT_CACHE_BYTES of them (entries and bitmaps),
 * whichever limit is reached first; the least recently used glyphs go first. With room for 256 glyphs only, a few
 * fonts in a few sizes (four fonts drawing 80 different characters each) did not fit, and every glyph of every call
 * was loaded and rendered again: 80 characters of text took 2 ms instead of 20 us. The byte limit also bounds what
 * large glyphs can hold, which the count alone did not. */
#define MAX_FONT_CACHE 4096
#define MAX_FONT_CACHE_BYTES (4 * 1024 * 1024)

/* A glyph that holds more than a quarter of the byte limit is drawn from a bitmap of its own and not kept: the
 * cache drops the least recently used glyphs until the new one fits, so one big glyph (the size of the text is up to
 * the caller) would push out up to all the others, and it is the one least likely to be asked for again. A quarter
 * is 1 MB, so it takes four such glyphs to push everything out; it is about 570 x 570 pixels of a ClearType glyph
 * (three bytes a pixel) and 1000 x 1000 of a gray one, and a glyph 100 pixels high holds about 10 KB. */
#define MAX_FONT_CACHE_ENTRY_BYTES (MAX_FONT_CACHE_BYTES / 4)

static RTL_STATIC_LIST_HEAD(g_FontCacheListHead);
static UINT g_FontCacheNumEntries;
static SIZE_T g_FontCacheNumBytes;

/* The list above keeps the entries in the order of their last use (the last one is dropped when the cache is
 * full). A lookup that walked it compared every entry in front of the match, and a text that cycles through
 * many glyphs always matched deep in the list, so the entries are also chained by hash. */
#define FONT_CACHE_BUCKETS 1024
static PFONT_CACHE_ENTRY g_FontCacheBuckets[FONT_CACHE_BUCKETS];
#define FONT_CACHE_BUCKET(dwHash) (((dwHash) ^ ((dwHash) >> 8) ^ ((dwHash) >> 16)) % FONT_CACHE_BUCKETS)

/* Advances of glyphs that were measured but never drawn have no bitmap in the cache above, and measuring them
 * loaded (hinted) every glyph again on every call: a text measure of the alphabet by the edit control took a
 * TrueType bytecode run for each uppercase letter of a line that only has lowercase ones. The advances
 * IntLoadGlyphAdvance returned are kept here, by the same key as the glyph cache (direct mapped, the FreeType
 * lock protects it, the entries of a face are dropped with it). */
#define ADVANCE_CACHE_SLOTS 1024
typedef struct _ADVANCE_CACHE_ENTRY
{
    BOOL bValid;
    DWORD dwHash;
    FONT_CACHE_HASHED Hashed;
    FT_Pos AdvanceX;
    FT_Pos AdvanceY;
} ADVANCE_CACHE_ENTRY;
static ADVANCE_CACHE_ENTRY g_AdvanceCache[ADVANCE_CACHE_SLOTS];

/* The glyph index of a character in a face. Looking it up asks FreeType's character map (a binary search of the
 * segments of a format 4 table, after a walk over the face's charmaps for the symbol one), which was more than half
 * of the time of measuring an 80 character string and a fifth to a third of drawing one. The results are kept here
 * by face, active charmap and character (direct mapped; the FreeType lock protects it, the entries of a face are
 * dropped with it in RemoveCacheEntries). 1024 entries of 24 bytes: the table is 24 KB of the module's data. A
 * missing glyph (index 0) is a result too. */
#define CHAR_INDEX_CACHE_SLOTS 1024
typedef struct _CHAR_INDEX_ENTRY
{
    FT_Face Face;       /* NULL: empty */
    FT_CharMap CharMap; /* the face's active charmap when the entry was made */
    UINT Code;
    FT_UInt Index;
} CHAR_INDEX_ENTRY;
static CHAR_INDEX_ENTRY g_CharIndexCache[CHAR_INDEX_CACHE_SLOTS];
#define CHAR_INDEX_SLOT(Face, Code) \
    (((Code) ^ ((Code) >> 10) ^ (UINT)((ULONG_PTR)(Face) >> 5)) % CHAR_INDEX_CACHE_SLOTS)

/* The ABC widths of a glyph at a size, as GetCharABCWidths reports them: each came from a hinted load of the glyph
 * (3 us), and a layout asks for the same glyphs again and again. Direct mapped, the FreeType lock protects it, the
 * entries of a face are dropped with it. */
#define ABC_CACHE_SLOTS 2048
typedef struct _ABC_CACHE_ENTRY
{
    BOOL bValid;
    FT_Face Face;
    UINT GlyphIndex;
    LONG lfHeight;
    LONG lfWidth;
    INT NaturalWidth;
    BYTE BoxMode;
    INT lsb;
    INT bbx;
    INT adv;
} ABC_CACHE_ENTRY;
static ABC_CACHE_ENTRY g_AbcCache[ABC_CACHE_SLOTS];

/* The size request last made of a face. Text output and measuring request the size of their font on every call,
 * and FreeType carries out every request, the same one too: it computes the scaled metrics again and drops the
 * face's hinting state, so that the next glyph load runs the TrueType prep program again. A request that is the
 * one the face had last is skipped (IntRequestFaceSize). Direct mapped by face; the FreeType lock protects it; the
 * entry of a face is dropped with its other caches. */
#define SIZE_REQUEST_CACHE_SLOTS 64
typedef struct _SIZE_REQUEST_ENTRY
{
    FT_Face Face;               /* NULL: empty */
    FT_Size Size;               /* the face's active size object, which holds the result */
    FT_Size_RequestRec Request;
} SIZE_REQUEST_ENTRY;
static SIZE_REQUEST_ENTRY g_SizeRequestCache[SIZE_REQUEST_CACHE_SLOTS];
#define SIZE_REQUEST_SLOT(Face) ((UINT)(((ULONG_PTR)(Face) >> 6) ^ ((ULONG_PTR)(Face) >> 12)) % SIZE_REQUEST_CACHE_SLOTS)

static PWCHAR g_ElfScripts[32] =   /* These are in the order of the fsCsb[0] bits */
{
    L"Western", /* 00 */
    L"Central_European",
    L"Cyrillic",
    L"Greek",
    L"Turkish",
    L"Hebrew",
    L"Arabic",
    L"Baltic",
    L"Vietnamese", /* 08 */
    NULL, NULL, NULL, NULL, NULL, NULL, NULL, /* 15 */
    L"Thai",
    L"Japanese",
    L"CHINESE_GB2312",
    L"Hangul",
    L"CHINESE_BIG5",
    L"Hangul(Johab)",
    NULL, NULL, /* 23 */
    NULL, NULL, NULL, NULL, NULL, NULL, NULL,
    L"Symbol" /* 31 */
};

/*
 *  For TranslateCharsetInfo
 */
#define CP_SYMBOL   42
#define MAXTCIINDEX 32
static const CHARSETINFO g_FontTci[MAXTCIINDEX] =
{
    /* ANSI */
    { ANSI_CHARSET, 1252, {{0,0,0,0},{FS_LATIN1,0}} },
    { EASTEUROPE_CHARSET, 1250, {{0,0,0,0},{FS_LATIN2,0}} },
    { RUSSIAN_CHARSET, 1251, {{0,0,0,0},{FS_CYRILLIC,0}} },
    { GREEK_CHARSET, 1253, {{0,0,0,0},{FS_GREEK,0}} },
    { TURKISH_CHARSET, 1254, {{0,0,0,0},{FS_TURKISH,0}} },
    { HEBREW_CHARSET, 1255, {{0,0,0,0},{FS_HEBREW,0}} },
    { ARABIC_CHARSET, 1256, {{0,0,0,0},{FS_ARABIC,0}} },
    { BALTIC_CHARSET, 1257, {{0,0,0,0},{FS_BALTIC,0}} },
    { VIETNAMESE_CHARSET, 1258, {{0,0,0,0},{FS_VIETNAMESE,0}} },
    /* reserved by ANSI */
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    /* ANSI and OEM */
    { THAI_CHARSET, 874, {{0,0,0,0},{FS_THAI,0}} },
    { SHIFTJIS_CHARSET, 932, {{0,0,0,0},{FS_JISJAPAN,0}} },
    { GB2312_CHARSET, 936, {{0,0,0,0},{FS_CHINESESIMP,0}} },
    { HANGEUL_CHARSET, 949, {{0,0,0,0},{FS_WANSUNG,0}} },
    { CHINESEBIG5_CHARSET, 950, {{0,0,0,0},{FS_CHINESETRAD,0}} },
    { JOHAB_CHARSET, 1361, {{0,0,0,0},{FS_JOHAB,0}} },
    /* Reserved for alternate ANSI and OEM */
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    /* Reserved for system */
    { DEFAULT_CHARSET, 0, {{0,0,0,0},{FS_LATIN1,0}} },
    { SYMBOL_CHARSET, CP_SYMBOL, {{0,0,0,0},{FS_SYMBOL,0}} }
};

#ifndef CP_OEMCP
    #define CP_OEMCP  1
    #define CP_MACCP  2
#endif

/* Get charset from specified codepage.
   g_FontTci is used also in TranslateCharsetInfo. */
BYTE FASTCALL IntCharSetFromCodePage(UINT uCodePage)
{
    UINT i;

    if (uCodePage == CP_OEMCP)
        return OEM_CHARSET;

    if (uCodePage == CP_MACCP)
        return MAC_CHARSET;

    for (i = 0; i < MAXTCIINDEX; ++i)
    {
        if (g_FontTci[i].ciACP == 0)
            continue;

        if (g_FontTci[i].ciACP == uCodePage)
            return g_FontTci[i].ciCharset;
    }

    return DEFAULT_CHARSET;
}

static __inline VOID
FindBestFontFromList(FONTOBJ **FontObj, ULONG *MatchPenalty,
                     const LOGFONTW *LogFont,
                     const PLIST_ENTRY Head,
                     BOOL IsUnknownFace);

static BOOL
MatchFontName(PSHARED_FACE SharedFace, PUNICODE_STRING Name1, FT_UShort NameID, FT_UShort LangID);

static void
SharedFace_AddRef(PSHARED_FACE Ptr);

static BOOL
FontLink_PrepareFontInfo(
    _Inout_ PFONTLINK pFontLink)
{
    FONTOBJ *pFontObj;
    ULONG MatchPenalty;
    UNICODE_STRING FaceName;
    PPROCESSINFO Win32Process;
    PFONTGDI pFontGDI;

    ASSERT_FREETYPE_LOCK_HELD();

    if (pFontLink->bIgnore)
        return FALSE;

    if (pFontLink->SharedFace)
        return TRUE;

    MatchPenalty = MAXULONG;
    pFontObj = NULL;

    // Search private fonts
    Win32Process = PsGetCurrentProcessWin32Process();
    FindBestFontFromList(&pFontObj, &MatchPenalty, &pFontLink->LogFont,
                         &Win32Process->PrivateFontListHead, FALSE);

    // Search system fonts
    FindBestFontFromList(&pFontObj, &MatchPenalty, &pFontLink->LogFont,
                         &g_FontListHead, FALSE);

    if (!pFontObj) // Not found?
    {
        pFontLink->bIgnore = TRUE;
        return FALSE;
    }

    pFontGDI = ObjToGDI(pFontObj, FONT);
    pFontLink->SharedFace = pFontGDI->SharedFace;
    /* Text output drops the FreeType lock while the chain is in use, and a removal
     * of the linked font can run then; FontLink_Chain_Finish() releases this */
    SharedFace_AddRef(pFontLink->SharedFace);

    // FontLink uses family name
    RtlInitUnicodeString(&FaceName, pFontLink->LogFont.lfFaceName);
    if (!MatchFontName(pFontLink->SharedFace, &FaceName, TT_NAME_ID_FONT_FAMILY, LANG_ENGLISH) &&
        !MatchFontName(pFontLink->SharedFace, &FaceName, TT_NAME_ID_FONT_FAMILY, gusLanguageID))
    {
        pFontLink->bIgnore = TRUE;
        return FALSE;
    }

    return TRUE;
}

/* list head */
static RTL_STATIC_LIST_HEAD(g_FontSubstListHead);

static void
SharedMem_AddRef(PSHARED_MEM Ptr)
{
    ASSERT_FREETYPE_LOCK_HELD();

    ++Ptr->RefCount;
}

static void
SharedFaceCache_Init(PSHARED_FACE_CACHE Cache)
{
    Cache->OutlineRequiredSize = 0;
    RtlInitUnicodeString(&Cache->FontFamily, NULL);
    RtlInitUnicodeString(&Cache->FullName, NULL);
    RtlInitUnicodeString(&Cache->StyleName, NULL);
    RtlInitUnicodeString(&Cache->UniqueName, NULL);
}

static PSHARED_FACE
SharedFace_Create(FT_Face Face, PSHARED_MEM Memory)
{
    PSHARED_FACE Ptr;
    Ptr = ExAllocatePoolWithTag(PagedPool, sizeof(SHARED_FACE), TAG_FONT);
    if (Ptr)
    {
        Ptr->Face = Face;
        Ptr->RefCount = 1;
        Ptr->bCreatorRef = TRUE;
        Ptr->Memory = Memory;
        SharedFaceCache_Init(&Ptr->EnglishUS);
        SharedFaceCache_Init(&Ptr->UserLanguage);

        SharedMem_AddRef(Memory);
        DPRINT("Creating SharedFace for %s\n", Face->family_name ? Face->family_name : "<NULL>");
    }
    return Ptr;
}

static PSHARED_MEM
SharedMem_Create(PBYTE Buffer, ULONG BufferSize, BOOL IsMapping)
{
    PSHARED_MEM Ptr;
    Ptr = ExAllocatePoolWithTag(PagedPool, sizeof(SHARED_MEM), TAG_FONT);
    if (Ptr)
    {
        Ptr->Buffer = Buffer;
        Ptr->BufferSize = BufferSize;
        Ptr->RefCount = 1;
        Ptr->IsMapping = IsMapping;
        Ptr->FileHandle = NULL;
        DPRINT("Creating SharedMem for %p (%i, %p)\n", Buffer, IsMapping, Ptr);
    }
    return Ptr;
}

static void
SharedFace_AddRef(PSHARED_FACE Ptr)
{
    ASSERT_FREETYPE_LOCK_HELD();

    ++Ptr->RefCount;
}

/* What an entry of the glyph cache holds: the entry, the glyph and its bitmap */
static SIZE_T
IntGlyphCacheEntryBytes(PFONT_CACHE_ENTRY Entry)
{
    const FT_Bitmap *pBitmap = &Entry->BitmapGlyph->bitmap;

    return sizeof(FONT_CACHE_ENTRY) + sizeof(FT_BitmapGlyphRec) +
           (SIZE_T)pBitmap->rows * (SIZE_T)abs(pBitmap->pitch);
}

static void
RemoveCachedEntry(PFONT_CACHE_ENTRY Entry)
{
    PFONT_CACHE_ENTRY *ppLink;

    ASSERT_FREETYPE_LOCK_HELD();

    ASSERT(g_FontCacheNumBytes >= IntGlyphCacheEntryBytes(Entry));
    g_FontCacheNumBytes -= IntGlyphCacheEntryBytes(Entry);
    FT_Done_Glyph((FT_Glyph)Entry->BitmapGlyph);
    RemoveEntryList(&Entry->ListEntry);
    for (ppLink = &g_FontCacheBuckets[FONT_CACHE_BUCKET(Entry->dwHash)]; *ppLink != NULL;
         ppLink = &(*ppLink)->HashNext)
    {
        if (*ppLink == Entry)
        {
            *ppLink = Entry->HashNext;
            break;
        }
    }
    ExFreePoolWithTag(Entry, TAG_FONT);
    g_FontCacheNumEntries--;
    ASSERT(g_FontCacheNumEntries <= MAX_FONT_CACHE);
}

static void
RemoveCacheEntries(FT_Face Face)
{
    PLIST_ENTRY CurrentEntry, NextEntry;
    PFONT_CACHE_ENTRY FontEntry;
    UINT i;

    ASSERT_FREETYPE_LOCK_HELD();

    for (i = 0; i < ADVANCE_CACHE_SLOTS; i++)
    {
        if (g_AdvanceCache[i].bValid && g_AdvanceCache[i].Hashed.Face == Face)
            g_AdvanceCache[i].bValid = FALSE;
    }

    for (i = 0; i < CHAR_INDEX_CACHE_SLOTS; i++)
    {
        if (g_CharIndexCache[i].Face == Face)
            g_CharIndexCache[i].Face = NULL;
    }

    for (i = 0; i < ABC_CACHE_SLOTS; i++)
    {
        if (g_AbcCache[i].bValid && g_AbcCache[i].Face == Face)
            g_AbcCache[i].bValid = FALSE;
    }

    if (g_SizeRequestCache[SIZE_REQUEST_SLOT(Face)].Face == Face)
        g_SizeRequestCache[SIZE_REQUEST_SLOT(Face)].Face = NULL;

    for (CurrentEntry = g_FontCacheListHead.Flink;
         CurrentEntry != &g_FontCacheListHead;
         CurrentEntry = NextEntry)
    {
        FontEntry = CONTAINING_RECORD(CurrentEntry, FONT_CACHE_ENTRY, ListEntry);
        NextEntry = CurrentEntry->Flink;

        if (FontEntry->Hashed.Face == Face)
        {
            RemoveCachedEntry(FontEntry);
        }
    }
}

static void SharedMem_Release(PSHARED_MEM Ptr)
{
    ASSERT_FREETYPE_LOCK_HELD();
    ASSERT(Ptr->RefCount > 0);

    if (Ptr->RefCount <= 0)
        return;

    --Ptr->RefCount;
    if (Ptr->RefCount == 0)
    {
        DPRINT("Releasing SharedMem for %p (%i, %p)\n", Ptr->Buffer, Ptr->IsMapping, Ptr);
        if (Ptr->IsMapping)
            MmUnmapViewInSystemSpace(Ptr->Buffer);
        else
            ExFreePoolWithTag(Ptr->Buffer, TAG_FONT);
        /* The font file is free to be replaced or deleted from now on */
        if (Ptr->FileHandle)
            ZwClose(Ptr->FileHandle);
        ExFreePoolWithTag(Ptr, TAG_FONT);
    }
}

static void
SharedFaceCache_Release(PSHARED_FACE_CACHE Cache)
{
    RtlFreeUnicodeString(&Cache->FontFamily);
    RtlFreeUnicodeString(&Cache->FullName);
    RtlFreeUnicodeString(&Cache->StyleName);
    RtlFreeUnicodeString(&Cache->UniqueName);
}

static void
SharedFace_Release(PSHARED_FACE Ptr, BOOL bDoLock)
{
    if (bDoLock)
        IntLockFreeType();
    else
        ASSERT_FREETYPE_LOCK_HELD();

    ASSERT(Ptr->RefCount > 0);

    if (Ptr->RefCount <= 0)
        return;

    --Ptr->RefCount;
    if (Ptr->RefCount == 0)
    {
        DPRINT("Releasing SharedFace for %s\n", Ptr->Face->family_name ? Ptr->Face->family_name : "<NULL>");
        RemoveCacheEntries(Ptr->Face);
        FT_Done_Face(Ptr->Face);
        SharedMem_Release(Ptr->Memory);
        SharedFaceCache_Release(&Ptr->EnglishUS);
        SharedFaceCache_Release(&Ptr->UserLanguage);
        ExFreePoolWithTag(Ptr, TAG_FONT);
    }

    if (bDoLock)
        IntUnLockFreeType();
}


/* Free the links of a chain and their face references; the caller holds the FreeType lock */
static VOID
FontLink_Chain_Finish(_Inout_ PFONTLINK_CHAIN pChain)
{
    PLIST_ENTRY Entry;
    PFONTLINK pLink;

    ASSERT_FREETYPE_LOCK_HELD();

    if (!pChain->FontLinkList.Flink)
        return; /* Not populated */

    while (!IsListEmpty(&pChain->FontLinkList))
    {
        Entry = RemoveHeadList(&pChain->FontLinkList);
        pLink = CONTAINING_RECORD(Entry, FONTLINK, ListEntry);
        if (pLink->SharedFace)
            SharedFace_Release(pLink->SharedFace, FALSE);
        FontLink_Destroy(pLink);
    }
}

/* Frees the enumeration metrics of a font; the caller holds the FreeType lock */
static VOID
IntFreeEnumMetrics(PFONTGDI FontGDI)
{
    ASSERT_FREETYPE_LOCK_HELD();
    if (FontGDI->EnumOtm)
    {
        ExFreePoolWithTag(FontGDI->EnumOtm, GDITAG_TEXT);
        FontGDI->EnumOtm = NULL;
        FontGDI->EnumOtmSize = 0;
    }
}

/* Drop one reference of a FONTGDI; the caller holds the FreeType lock. The last one
 * frees it together with its reference of the shared face. */
static VOID
FontGDI_Release(PFONTGDI FontGDI)
{
    PSHARED_FACE SharedFace = FontGDI->SharedFace;

    ASSERT_FREETYPE_LOCK_HELD();
    ASSERT(FontGDI->RefCount > 0);

    if (FontGDI->RefCount <= 0 || --FontGDI->RefCount > 0)
        return;

    IntFreeEnumMetrics(FontGDI);
    if (FontGDI->Filename)
        ExFreePoolWithTag(FontGDI->Filename, GDITAG_PFF);

    EngFreeMem(FontGDI);
    SharedFace_Release(SharedFace, FALSE);
}

/* Clean up a font entry that has been unlinked from its list: the font is removed.
 * Besides the entry reference, drop the reference SharedFace_Create() took, once per
 * face (the entries of the other charsets of a face share it). A logical font that
 * is realized to the removed font keeps its FONTGDI, and so the face, until it is
 * deleted, as on Windows where a removed font stays loaded while it is in use. */
static VOID FASTCALL
CleanupFontEntryEx(PFONT_ENTRY FontEntry, PFONTGDI FontGDI)
{
    PSHARED_FACE SharedFace = FontGDI->SharedFace;
    BOOL DropCreatorRef;

    if (FontEntry->StyleName.Buffer)
        RtlFreeUnicodeString(&FontEntry->StyleName);

    if (FontEntry->FaceName.Buffer)
        RtlFreeUnicodeString(&FontEntry->FaceName);

    ExFreePoolWithTag(FontEntry, TAG_FONT);

    IntLockFreeType();
    /* The font is no longer enumerated */
    IntFreeEnumMetrics(FontGDI);
    DropCreatorRef = SharedFace->bCreatorRef;
    SharedFace->bCreatorRef = FALSE;
    /* With DropCreatorRef the creator reference keeps the face alive here */
    FontGDI_Release(FontGDI);
    if (DropCreatorRef)
        SharedFace_Release(SharedFace, FALSE);
    IntUnLockFreeType();
}

static __inline VOID FASTCALL
CleanupFontEntry(PFONT_ENTRY FontEntry)
{
    CleanupFontEntryEx(FontEntry, FontEntry->Font);
}

/* GDI cleanup of a logical font: drop the reference of the font it was realized to.
 * The last reference of a GDI object can go away while its holder owns the FreeType
 * lock, so take the lock only if this thread does not own it already. */
VOID
NTAPI
LFONT_vCleanup(PVOID ObjectBody)
{
    PLFONT plfnt = (PLFONT)ObjectBody;
    PFONTGDI FontGDI;
    BOOL bLocked;

    if (!plfnt->Font)
        return;

    FontGDI = ObjToGDI(plfnt->Font, FONT);
    plfnt->Font = NULL;

    bLocked = (g_FreeTypeLock->Owner == KeGetCurrentThread());
    if (!bLocked)
        IntLockFreeType();
    FontGDI_Release(FontGDI);
    if (!bLocked)
        IntUnLockFreeType();
}

static __inline void FTVectorToPOINTFX(FT_Vector *vec, POINTFX *pt)
{
    pt->x.value = vec->x >> 6;
    pt->x.fract = (vec->x & 0x3f) << 10;
    pt->x.fract |= ((pt->x.fract >> 6) | (pt->x.fract >> 12));
    pt->y.value = vec->y >> 6;
    pt->y.fract = (vec->y & 0x3f) << 10;
    pt->y.fract |= ((pt->y.fract >> 6) | (pt->y.fract >> 12));
}

/*
   This function builds an FT_Fixed from a FIXED. It simply put f.value
   in the highest 16 bits and f.fract in the lowest 16 bits of the FT_Fixed.
*/
static __inline FT_Fixed FT_FixedFromFIXED(FIXED f)
{
    return (FT_Fixed)((long)f.value << 16 | (unsigned long)f.fract);
}

#if DBG
VOID DumpFontEntry(PFONT_ENTRY FontEntry)
{
    const char *family_name;
    const char *style_name;
    FT_Face Face;
    PFONTGDI FontGDI = FontEntry->Font;

    if (!FontGDI)
    {
        DPRINT("FontGDI NULL\n");
        return;
    }

    Face = (FontGDI->SharedFace ? FontGDI->SharedFace->Face : NULL);
    if (Face)
    {
        family_name = Face->family_name;
        style_name = Face->style_name;
    }
    else
    {
        family_name = "<invalid>";
        style_name = "<invalid>";
    }

    DPRINT("family_name '%s', style_name '%s', FaceName '%wZ', StyleName '%wZ', FontGDI %p, "
           "FontObj %p, iUnique %lu, SharedFace %p, Face %p, CharSet %u, Filename '%S'\n",
           family_name,
           style_name,
           &FontEntry->FaceName,
           &FontEntry->StyleName,
           FontGDI,
           &FontGDI->FontObj,
           FontGDI->iUnique,
           FontGDI->SharedFace,
           Face,
           FontGDI->CharSet,
           FontGDI->Filename);
}

VOID DumpFontList(PLIST_ENTRY Head)
{
    PLIST_ENTRY Entry;
    PFONT_ENTRY CurrentEntry;

    DPRINT("## DumpFontList(%p)\n", Head);

    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        CurrentEntry = CONTAINING_RECORD(Entry, FONT_ENTRY, ListEntry);
        DumpFontEntry(CurrentEntry);
    }
}

VOID DumpFontSubstEntry(PFONTSUBST_ENTRY pSubstEntry)
{
    DPRINT("%wZ,%u -> %wZ,%u\n",
        &pSubstEntry->FontNames[FONTSUBST_FROM],
        pSubstEntry->CharSets[FONTSUBST_FROM],
        &pSubstEntry->FontNames[FONTSUBST_TO],
        pSubstEntry->CharSets[FONTSUBST_TO]);
}

VOID DumpFontSubstList(VOID)
{
    PLIST_ENTRY         pHead = &g_FontSubstListHead;
    PLIST_ENTRY         pListEntry;
    PFONTSUBST_ENTRY    pSubstEntry;

    DPRINT("## DumpFontSubstList\n");

    for (pListEntry = pHead->Flink;
         pListEntry != pHead;
         pListEntry = pListEntry->Flink)
    {
        pSubstEntry = CONTAINING_RECORD(pListEntry, FONTSUBST_ENTRY, ListEntry);
        DumpFontSubstEntry(pSubstEntry);
    }
}

VOID DumpPrivateFontList(BOOL bDoLock)
{
    PPROCESSINFO Win32Process = PsGetCurrentProcessWin32Process();

    if (!Win32Process)
        return;

    if (bDoLock)
    {
        IntLockFreeType();
        IntLockProcessPrivateFonts(Win32Process);
    }
    else
    {
        ASSERT_FREETYPE_LOCK_HELD();
    }

    DumpFontList(&Win32Process->PrivateFontListHead);

    if (bDoLock)
    {
        IntUnLockProcessPrivateFonts(Win32Process);
        IntUnLockFreeType();
    }
}

VOID DumpGlobalFontList(BOOL bDoLock)
{
    if (bDoLock)
        IntLockFreeType();
    else
        ASSERT_FREETYPE_LOCK_HELD();

    DumpFontList(&g_FontListHead);

    if (bDoLock)
        IntUnLockFreeType();
}

VOID DumpFontInfo(BOOL bDoLock)
{
    DumpGlobalFontList(bDoLock);
    DumpPrivateFontList(bDoLock);
    DumpFontSubstList();
}
#endif

static NTSTATUS FontLink_AddEntry(LPCWSTR lfFaceName, PZZWSTR pszzFontLink)
{
    SIZE_T FontLinkSize = SZZ_GetSize(pszzFontLink);
    PZZWSTR pszz = ExAllocatePoolWithTag(PagedPool, FontLinkSize, TAG_FONT);
    if (!pszz)
        return STATUS_NO_MEMORY;
    RtlCopyMemory(pszz, pszzFontLink, FontLinkSize);

    PFONTLINK_ENTRY pEntry = ExAllocatePoolWithTag(PagedPool, sizeof(FONTLINK_ENTRY), TAG_FONT);
    if (!pEntry)
    {
        ExFreePoolWithTag(pszz, TAG_FONT);
        return STATUS_NO_MEMORY;
    }

    pEntry->pszzFontLink = pszz;
    RtlStringCchCopyW(pEntry->lfFaceName, _countof(pEntry->lfFaceName), lfFaceName);
    InsertHeadList(&g_FontLinkEntries, &pEntry->ListEntry);
    return STATUS_SUCCESS;
}

static void FontLink_DeleteEntries(VOID)
{
    PLIST_ENTRY Entry;
    PFONTLINK_ENTRY pEntry;

    for (Entry = g_FontLinkEntries.Flink; Entry != &g_FontLinkEntries; Entry = Entry->Flink)
    {
        pEntry = CONTAINING_RECORD(Entry, FONTLINK_ENTRY, ListEntry);
        ExFreePoolWithTag(pEntry->pszzFontLink, TAG_FONT);
        ExFreePoolWithTag(pEntry, TAG_FONT);
    }
}

static NTSTATUS FontLink_PopulateEntries(VOID)
{
    NTSTATUS Status;
    HKEY hKey;
    DWORD cchName, cbData, dwType;
    WCHAR szName[LF_FACESIZE], szzFontLink[300];

    // Open the registry key
    Status = RegOpenKey(
        L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\FontLink\\SystemLink",
        &hKey);
    if (!NT_SUCCESS(Status))
        return Status;

    for (DWORD dwIndex = 0;; ++dwIndex)
    {
        cchName = _countof(szName);
        cbData = sizeof(szzFontLink);
        Status = RegEnumValueW(hKey, dwIndex, szName, &cchName, &dwType, szzFontLink, &cbData);
        if (!NT_SUCCESS(Status))
            break;
        if (dwType != REG_MULTI_SZ)
            continue;

        // Ensure double-NUL-terminated
        szzFontLink[_countof(szzFontLink) - 1] = UNICODE_NULL;
        szzFontLink[_countof(szzFontLink) - 2] = UNICODE_NULL;

        DPRINT("szName: %S\n", szName);
        DPRINT("szzFontLink: %S\n", szzFontLink);

        FontLink_AddEntry(szName, szzFontLink);
    }

    ZwClose(hKey); // Close the registry key
    return STATUS_SUCCESS;
}

BOOL FASTCALL
InitFontSupport(VOID)
{
    ULONG ulError;

    g_FontCacheNumEntries = 0;
    g_FontCacheNumBytes = 0;
    RtlZeroMemory(g_FontCacheBuckets, sizeof(g_FontCacheBuckets));

    g_FreeTypeLock = ExAllocatePoolWithTag(NonPagedPool, sizeof(FAST_MUTEX), TAG_INTERNAL_SYNC);
    if (g_FreeTypeLock == NULL)
    {
        return FALSE;
    }
    ExInitializeFastMutex(g_FreeTypeLock);

    ulError = FT_Init_FreeType(&g_FreeTypeLibrary);
    if (ulError)
    {
        DPRINT1("FT_Init_FreeType failed with error code 0x%x\n", ulError);
        return FALSE;
    }

    /* Subpixel (LCD) rendering needs the filter to avoid colour fringes; failure leaves the unfiltered default */
    FT_Library_SetLcdFilter(g_FreeTypeLibrary, FT_LCD_FILTER_LIGHT);

    if (!IntLoadFontsInRegistry())
    {
        DPRINT1("Fonts registry is empty.\n");

        /* Load font(s) with writing registry */
        IntLoadSystemFonts();
    }

    IntLoadFontSubstList(&g_FontSubstListHead);

#if 0
    DumpFontInfo(TRUE);
#endif

    FontLink_LoadSettings();
    FontLink_LoadDefaultFonts();
    FontLink_LoadDefaultCharset();
    FontLink_PopulateEntries();

    return TRUE;
}

VOID FASTCALL
FreeFontSupport(VOID)
{
    PLIST_ENTRY pHead, pEntry;
    PFONT_CACHE_ENTRY pFontCache;
    PFONTSUBST_ENTRY pSubstEntry;
    PFONT_ENTRY pFontEntry;

    // Free font cache list
    pHead = &g_FontCacheListHead;
    while (!IsListEmpty(pHead))
    {
        pEntry = RemoveHeadList(pHead);
        pFontCache = CONTAINING_RECORD(pEntry, FONT_CACHE_ENTRY, ListEntry);
        RemoveCachedEntry(pFontCache);
    }

    // Free font subst list
    pHead = &g_FontSubstListHead;
    while (!IsListEmpty(pHead))
    {
        pEntry = RemoveHeadList(pHead);
        pSubstEntry = CONTAINING_RECORD(pEntry, FONTSUBST_ENTRY, ListEntry);
        ExFreePoolWithTag(pSubstEntry, TAG_FONT);
    }

    // Free font list
    pHead = &g_FontListHead;
    while (!IsListEmpty(pHead))
    {
        pEntry = RemoveHeadList(pHead);
        pFontEntry = CONTAINING_RECORD(pEntry, FONT_ENTRY, ListEntry);
        CleanupFontEntry(pFontEntry);
    }

    FontLink_DeleteEntries();

    if (g_FreeTypeLibrary)
    {
        FT_Done_Library(g_FreeTypeLibrary);
        g_FreeTypeLibrary = NULL;
    }

    ExFreePoolWithTag(g_FreeTypeLock, TAG_INTERNAL_SYNC);
    g_FreeTypeLock = NULL;
}

static VOID FASTCALL IntEscapeMatrix(FT_Matrix *pmat, LONG lfEscapement)
{
    FT_Vector vecAngle;
    /* Convert the angle in tenths of degrees into degrees as a 16.16 fixed-point value */
    FT_Angle angle = INT_TO_FIXED(lfEscapement) / 10;
    FT_Vector_Unit(&vecAngle, angle);
    pmat->xx = vecAngle.x;
    pmat->xy = -vecAngle.y;
    pmat->yx = -pmat->xy;
    pmat->yy = pmat->xx;
}

static VOID FASTCALL
IntMatrixFromMx(FT_Matrix *pmat, const MATRIX *pmx)
{
    FLOATOBJ ef;

    /* Create a freetype matrix, by converting to 16.16 fixpoint format */
    ef = pmx->efM11;
    FLOATOBJ_MulLong(&ef, 0x00010000);
    pmat->xx = FLOATOBJ_GetLong(&ef);

    ef = pmx->efM21;
    FLOATOBJ_MulLong(&ef, 0x00010000);
    pmat->xy = -FLOATOBJ_GetLong(&ef); /* (*1) See below */

    ef = pmx->efM12;
    FLOATOBJ_MulLong(&ef, 0x00010000);
    pmat->yx = -FLOATOBJ_GetLong(&ef); /* (*1) See below */

    ef = pmx->efM22;
    FLOATOBJ_MulLong(&ef, 0x00010000);
    pmat->yy = FLOATOBJ_GetLong(&ef);

    // (*1): Y direction is mirrored as follows:
    //
    // [  M11  -M12 ]   [  X ]    [   M11*X + M12*Y  ]
    // [            ] * [    ] == [                  ]
    // [ -M21   M22 ]   [ -Y ]    [ -(M21*X + M22*Y) ].
}

static BOOL
SubstituteFontByList(PLIST_ENTRY        pHead,
                     PUNICODE_STRING    pOutputName,
                     PUNICODE_STRING    pInputName,
                     BYTE               RequestedCharSet,
                     BYTE               CharSetMap[FONTSUBST_FROM_AND_TO])
{
    PLIST_ENTRY         pListEntry;
    PFONTSUBST_ENTRY    pSubstEntry;
    BYTE                CharSets[FONTSUBST_FROM_AND_TO];

    CharSetMap[FONTSUBST_FROM] = DEFAULT_CHARSET;
    CharSetMap[FONTSUBST_TO] = RequestedCharSet;

    /* for each list entry */
    for (pListEntry = pHead->Flink;
         pListEntry != pHead;
         pListEntry = pListEntry->Flink)
    {
        pSubstEntry = CONTAINING_RECORD(pListEntry, FONTSUBST_ENTRY, ListEntry);

        CharSets[FONTSUBST_FROM] = pSubstEntry->CharSets[FONTSUBST_FROM];

        if (CharSets[FONTSUBST_FROM] != DEFAULT_CHARSET &&
            CharSets[FONTSUBST_FROM] != RequestedCharSet)
        {
            continue;   /* not matched */
        }

        /* does charset number exist? (to) */
        if (pSubstEntry->CharSets[FONTSUBST_TO] != DEFAULT_CHARSET)
        {
            CharSets[FONTSUBST_TO] = pSubstEntry->CharSets[FONTSUBST_TO];
        }
        else
        {
            CharSets[FONTSUBST_TO] = RequestedCharSet;
        }

        /* does font name match? */
        if (!RtlEqualUnicodeString(&pSubstEntry->FontNames[FONTSUBST_FROM],
                                   pInputName, TRUE))
        {
            continue;   /* not matched */
        }

        /* update *pOutputName */
        *pOutputName = pSubstEntry->FontNames[FONTSUBST_TO];

        if (CharSetMap[FONTSUBST_FROM] == DEFAULT_CHARSET)
        {
            /* update CharSetMap */
            CharSetMap[FONTSUBST_FROM]  = CharSets[FONTSUBST_FROM];
            CharSetMap[FONTSUBST_TO]    = CharSets[FONTSUBST_TO];
        }
        return TRUE;   /* success */
    }

    return FALSE;
}

static BOOL
SubstituteFontRecurse(PLOGFONTW pLogFont)
{
    UINT            RecurseCount = 5;
    UNICODE_STRING  OutputNameW = { 0 };
    BYTE            CharSetMap[FONTSUBST_FROM_AND_TO];
    BOOL            Found;
    UNICODE_STRING  InputNameW;

    if (pLogFont->lfFaceName[0] == UNICODE_NULL)
        return FALSE;

    RtlInitUnicodeString(&InputNameW, pLogFont->lfFaceName);

    while (RecurseCount-- > 0)
    {
        Found = SubstituteFontByList(&g_FontSubstListHead,
                                     &OutputNameW, &InputNameW,
                                     pLogFont->lfCharSet, CharSetMap);
        if (!Found)
            break;

        IntUnicodeStringToBuffer(pLogFont->lfFaceName, sizeof(pLogFont->lfFaceName), &OutputNameW);
        RtlInitUnicodeString(&InputNameW, pLogFont->lfFaceName);

        if (CharSetMap[FONTSUBST_FROM] == DEFAULT_CHARSET ||
            CharSetMap[FONTSUBST_FROM] == pLogFont->lfCharSet)
        {
            pLogFont->lfCharSet = CharSetMap[FONTSUBST_TO];
        }
    }

    return TRUE;    /* success */
}

// Quickly initialize a FONTLINK_CHAIN
static inline VOID
FontLink_Chain_Init(
    _Out_ PFONTLINK_CHAIN pChain,
    _Inout_ PTEXTOBJ pTextObj,
    _In_ FT_Face face)
{
    RtlZeroMemory(pChain, sizeof(*pChain));
    pChain->pBaseTextObj = pTextObj;
    pChain->pDefFace = face;
    ASSERT(!FontLink_Chain_IsPopulated(pChain));
}

// The default FontLink data
static const WCHAR s_szzDefFontLink[] =
    L"tahoma.ttf,Tahoma\0"
    L"msgothic.ttc,MS UI Gothic\0"
    L"mingliu.ttc,PMingLiU\0"
    L"simsun.ttc,SimSun\0"
    L"gulim.ttc,Gulim\0"
    L"\0";
// The default fixed-pitch FontLink data
static const WCHAR s_szzDefFixedFontLink[] =
    L"cour.ttf,Courier New\0"
    L"msgothic.ttc,MS Gothic\0"
    L"mingliu.ttc,MingLiU\0"
    L"simsun.ttc,NSimSun\0"
    L"gulim.ttc,GulimChe\0"
    L"\0";

static inline PFONTLINK
FontLink_Chain_FindLink(
    PFONTLINK_CHAIN pChain,
    PLOGFONTW plf)
{
    PLIST_ENTRY Entry, Head = &pChain->FontLinkList;
    PFONTLINK pLink;

    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        pLink = CONTAINING_RECORD(Entry, FONTLINK, ListEntry);
        if (RtlEqualMemory(&pLink->LogFont, plf, sizeof(*plf)))
            return pLink;
    }

    return NULL;
}

static inline PFONTLINK
FontLink_Create(
    _Inout_ PFONTLINK_CHAIN pChain,
    _In_ const LOGFONTW *plfBase,
    _In_ LPCWSTR pszLink)
{
    LPWSTR pch0, pch1;
    LOGFONTW lf;
    PFONTLINK pLink;

    lf = *plfBase;

    // pszLink: "<FontFileName>,<FaceName>[,...]"
    pch0 = wcschr(pszLink, L',');
    if (!pch0)
    {
        DPRINT1("%S\n", pszLink);
        return NULL; // Invalid FontLink data
    }
    ++pch0;

    pch1 = wcschr(pch0, L',');
    if (pch1)
        RtlStringCchCopyNW(lf.lfFaceName, _countof(lf.lfFaceName), pch0, pch1 - pch0);
    else
        RtlStringCchCopyW(lf.lfFaceName, _countof(lf.lfFaceName), pch0);

    SubstituteFontRecurse(&lf);
    DPRINT("lfFaceName: %S\n", lf.lfFaceName);

    /* A linked font is chosen by its face name alone. The base font's pitch and family must not
     * be inherited: GetFontPenalty() charges 15000 (FIXED_PITCH) + 9000 (family) against a
     * proportional candidate, which is more than the 10000 for a wrong face name, so for a
     * fixed-pitch base (Notepad's Lucida Console, Courier New) every proportional link such as
     * Noto Sans SC / Noto Sans KR resolved to some other fixed-pitch font, failed the family
     * name check in FontLink_PrepareFontInfo() and was dropped from the chain. */
    lf.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;

    if (!_wcsicmp(plfBase->lfFaceName, lf.lfFaceName) || FontLink_Chain_FindLink(pChain, &lf))
        return NULL; // Already exists

    pLink = ExAllocatePoolZero(PagedPool, sizeof(FONTLINK), TAG_FONT);
    if (!pLink)
        return NULL; // Out of memory

    pLink->LogFont = lf;
    return pLink;
}

static PFONTLINK_ENTRY
FontLink_FindEntryByName(PCWSTR pszFaceName)
{
    PLIST_ENTRY Entry;
    PFONTLINK_ENTRY pEntry;

    for (Entry = g_FontLinkEntries.Flink; Entry != &g_FontLinkEntries; Entry = Entry->Flink)
    {
        pEntry = CONTAINING_RECORD(Entry, FONTLINK_ENTRY, ListEntry);
        if (!_wcsicmp(pEntry->lfFaceName, pszFaceName))
            return pEntry;
    }

    return NULL;
}

static PFONTLINK_ENTRY
FontLink_FindEntry(const LOGFONTW *pLogFont)
{
    TERMINATED_LOGFONTW Copy;

    IntCopyLogFont(&Copy, pLogFont);
    SubstituteFontRecurse(&Copy.LogFont);
    return FontLink_FindEntryByName(Copy.LogFont.lfFaceName);
}

static NTSTATUS
FontLink_Chain_FindEntry(
    _Inout_ PFONTLINK_CHAIN pChain,
    _Inout_ PLOGFONTW pLF)
{
    PFONTLINK_ENTRY pEntry = FontLink_FindEntry(pLF);
    if (!pEntry)
    {
        /* A face without a SystemLink entry (Consolas, ...) is linked like the system's default
         * proportional / fixed-pitch face, so the CJK fonts in the registry chain are used and
         * not the file names of the stock Windows fonts below, which are not installed here. */
        pEntry = FontLink_FindEntryByName((pLF->lfPitchAndFamily & FIXED_PITCH) ? L"Courier New" : L"Tahoma");
    }
    if (!pEntry)
    {
        if (!(pLF->lfPitchAndFamily & FIXED_PITCH))
            pChain->pszzFontLink = s_szzDefFontLink;
        else
            pChain->pszzFontLink = s_szzDefFixedFontLink;
        return STATUS_SUCCESS;
    }

    pChain->pszzFontLink = pEntry->pszzFontLink;
    return STATUS_SUCCESS;
}

static NTSTATUS
FontLink_Chain_Populate(
    _Inout_ PFONTLINK_CHAIN pChain)
{
    NTSTATUS Status;
    PFONTLINK pLink;
    TERMINATED_LOGFONTW Base;
    LOGFONTW *plfBase = &Base.LogFont;
    PTEXTOBJ pTextObj = pChain->pBaseTextObj;
    PFONTGDI pFontGDI;
    PCWSTR pszLink;
    WCHAR szEntry[MAX_PATH];
    BOOL bFixCharSet;

    InitializeListHead(&pChain->FontLinkList);

    IntCopyLogFont(&Base, &pTextObj->logfont.elfEnumLogfontEx.elfLogFont);
    pFontGDI = ObjToGDI(pTextObj->Font, FONT);
    plfBase->lfHeight = pFontGDI->lfHeight;
    plfBase->lfWidth = pFontGDI->lfWidth;

    // Use pTextObj->TextFace if lfFaceName was empty
    if (!plfBase->lfFaceName[0])
    {
        ASSERT(pTextObj->TextFace[0]);
        RtlStringCchCopyW(plfBase->lfFaceName, _countof(plfBase->lfFaceName), pTextObj->TextFace);
    }

    // Fix lfCharSet
    switch (plfBase->lfCharSet)
    {
        case ANSI_CHARSET:   bFixCharSet = !s_fFontLinkUseAnsi;    break;
        case OEM_CHARSET:    bFixCharSet = !s_fFontLinkUseOem;     break;
        case SYMBOL_CHARSET: bFixCharSet = !s_fFontLinkUseSymbol;  break;
        default:             bFixCharSet = TRUE;                   break;
    }
    if (bFixCharSet)
        plfBase->lfCharSet = DEFAULT_CHARSET;

    pChain->LogFont = *plfBase;

    // Load FontLink entry
    Status = FontLink_Chain_FindEntry(pChain, &pChain->LogFont);
    if (!NT_SUCCESS(Status))
        return Status;

    pszLink = pChain->pszzFontLink;
    while (*pszLink)
    {
        DPRINT("pszLink: '%S'\n", pszLink);
        pLink = FontLink_Create(pChain, plfBase, pszLink);
        if (pLink)
            InsertTailList(&pChain->FontLinkList, &pLink->ListEntry);
        pszLink += wcslen(pszLink) + 1;
    }

    // Use default settings (if any)
    if (s_szDefFontLinkFileName[0] && s_szDefFontLinkFontName[0])
    {
        RtlStringCchCopyW(szEntry, _countof(szEntry), s_szDefFontLinkFileName);
        RtlStringCchCatW(szEntry, _countof(szEntry), L",");
        RtlStringCchCatW(szEntry, _countof(szEntry), s_szDefFontLinkFontName);
        DPRINT("szEntry: '%S'\n", szEntry);
        pLink = FontLink_Create(pChain, plfBase, szEntry);
        if (pLink)
            InsertTailList(&pChain->FontLinkList, &pLink->ListEntry);
    }

    ASSERT(FontLink_Chain_IsPopulated(pChain));
    return Status;
}

/*
 * IntLoadSystemFonts
 *
 * Search the system font directory and adds each font found.
 */
VOID FASTCALL
IntLoadSystemFonts(VOID)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Directory, FileName, TempString;
    IO_STATUS_BLOCK Iosb;
    HANDLE hDirectory;
    BYTE *DirInfoBuffer;
    PFILE_DIRECTORY_INFORMATION DirInfo;
    BOOLEAN bRestartScan = TRUE;
    NTSTATUS Status;
    INT i;
    static UNICODE_STRING SearchPatterns[] =
    {
        RTL_CONSTANT_STRING(L"*.ttf"),
        RTL_CONSTANT_STRING(L"*.ttc"),
        RTL_CONSTANT_STRING(L"*.otf"),
        RTL_CONSTANT_STRING(L"*.otc"),
        RTL_CONSTANT_STRING(L"*.fon"),
        RTL_CONSTANT_STRING(L"*.fnt")
    };
    static UNICODE_STRING IgnoreFiles[] =
    {
        RTL_CONSTANT_STRING(L"."),
        RTL_CONSTANT_STRING(L".."),
    };

    RtlInitUnicodeString(&Directory, L"\\SystemRoot\\Fonts\\");

    InitializeObjectAttributes(
        &ObjectAttributes,
        &Directory,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
        NULL,
        NULL);

    Status = ZwOpenFile(
                 &hDirectory,
                 SYNCHRONIZE | FILE_LIST_DIRECTORY,
                 &ObjectAttributes,
                 &Iosb,
                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_DIRECTORY_FILE);

    if (NT_SUCCESS(Status))
    {
        for (i = 0; i < _countof(SearchPatterns); ++i)
        {
            DirInfoBuffer = ExAllocatePoolWithTag(PagedPool, 0x4000, TAG_FONT);
            if (DirInfoBuffer == NULL)
            {
                ZwClose(hDirectory);
                return;
            }

            FileName.Buffer = ExAllocatePoolWithTag(PagedPool, MAX_PATH * sizeof(WCHAR), TAG_FONT);
            if (FileName.Buffer == NULL)
            {
                ExFreePoolWithTag(DirInfoBuffer, TAG_FONT);
                ZwClose(hDirectory);
                return;
            }
            FileName.Length = 0;
            FileName.MaximumLength = MAX_PATH * sizeof(WCHAR);

            while (1)
            {
                Status = ZwQueryDirectoryFile(
                             hDirectory,
                             NULL,
                             NULL,
                             NULL,
                             &Iosb,
                             DirInfoBuffer,
                             0x4000,
                             FileDirectoryInformation,
                             FALSE,
                             &SearchPatterns[i],
                             bRestartScan);

                if (!NT_SUCCESS(Status) || Status == STATUS_NO_MORE_FILES)
                {
                    break;
                }

                DirInfo = (PFILE_DIRECTORY_INFORMATION)DirInfoBuffer;
                while (1)
                {
                    SIZE_T ign;

                    TempString.Buffer = DirInfo->FileName;
                    TempString.Length = TempString.MaximumLength = DirInfo->FileNameLength;

                    /* Should we ignore this file? */
                    for (ign = 0; ign < _countof(IgnoreFiles); ++ign)
                    {
                        /* Yes.. */
                        if (RtlEqualUnicodeString(IgnoreFiles + ign, &TempString, FALSE))
                            break;
                    }

                    /* If we tried all Ignore patterns and there was no match, try to create a font */
                    if (ign == _countof(IgnoreFiles))
                    {
                        RtlCopyUnicodeString(&FileName, &Directory);
                        RtlAppendUnicodeStringToString(&FileName, &TempString);
                        if (!IntGdiAddFontResourceEx(&FileName, 1, 0, AFRX_WRITE_REGISTRY))
                            DPRINT1("ERR: Failed to load %wZ\n", &FileName);
                    }

                    if (DirInfo->NextEntryOffset == 0)
                        break;

                    DirInfo = (PFILE_DIRECTORY_INFORMATION)((ULONG_PTR)DirInfo + DirInfo->NextEntryOffset);
                }

                bRestartScan = FALSE;
            }

            ExFreePoolWithTag(FileName.Buffer, TAG_FONT);
            ExFreePoolWithTag(DirInfoBuffer, TAG_FONT);
        }
        ZwClose(hDirectory);
    }
}

/* NOTE: If nIndex < 0 then return the number of charsets. */
UINT FASTCALL IntGetCharSet(INT nIndex, FT_ULong CodePageRange1)
{
    UINT BitIndex, CharSet;
    UINT nCount = 0;

    if (CodePageRange1 == 0)
        return (nIndex < 0) ? 1 : DEFAULT_CHARSET;

    for (BitIndex = 0; BitIndex < MAXTCIINDEX; ++BitIndex)
    {
        if (CodePageRange1 & (1 << BitIndex))
        {
            CharSet = g_FontTci[BitIndex].ciCharset;
            if ((nIndex >= 0) && (nCount == (UINT)nIndex))
            {
                return CharSet;
            }
            ++nCount;
        }
    }

    return (nIndex < 0) ? nCount : ANSI_CHARSET;
}

/* Sample ideographs of the CJK code pages, ones that are not among the commonest: a CJK face that claims a
 * code page in its OS/2 table but lacks them covers a part of it only. The Hangul face claims JIS X 0208 and
 * GB 2312 as well (it holds about 87 % of the first and about 60 % of the second), and as the first
 * face enumerated with those charsets it was picked for Shift-JIS and GB2312 requests; the face that holds
 * them all is the one such a request should reach. */
static const WCHAR g_JisProbe[] =
    { 0x5516, 0x59F6, 0x7A50, 0x9BF5, 0x5727, 0x88B7, 0x663F, 0x9F63, 0 };
static const WCHAR g_Gb2312Probe[] =
    { 0x54CE, 0x6D51, 0x9E4F, 0x9A8C, 0x5DEF, 0x6120, 0x89D1, 0x75E8, 0 };

/* Does the face hold the sample of the charset's code page? Charsets without a sample always pass. */
static BOOL
IntFaceCoversCharSet(_In_ FT_Face Face, _In_ UINT CharSet)
{
    const WCHAR *Probe;
    FT_CharMap Saved, Unicode = NULL;
    BOOL Ret = TRUE;
    INT i;

    switch (CharSet)
    {
        case SHIFTJIS_CHARSET: Probe = g_JisProbe; break;
        case GB2312_CHARSET:   Probe = g_Gb2312Probe; break;
        default:               return TRUE;
    }

    ASSERT_FREETYPE_LOCK_HELD();

    for (i = 0; i < Face->num_charmaps; ++i)
    {
        if (Face->charmaps[i]->encoding == FT_ENCODING_UNICODE)
        {
            Unicode = Face->charmaps[i];
            break;
        }
    }
    if (!Unicode)
        return TRUE; /* no Unicode map to ask: believe the face */

    Saved = Face->charmap;
    if (FT_Set_Charmap(Face, Unicode) != FT_Err_Ok)
        return TRUE;
    /* A face without the commonest ideographs is no CJK font that is short of some: a symbol or test
     * font that claims a code page in its OS/2 table keeps the claim */
    if (!FT_Get_Char_Index(Face, 0x65E5) || !FT_Get_Char_Index(Face, 0x672C))
    {
        if (Saved)
            FT_Set_Charmap(Face, Saved);
        return TRUE;
    }
    for (; *Probe; ++Probe)
    {
        if (!FT_Get_Char_Index(Face, *Probe))
        {
            Ret = FALSE;
            break;
        }
    }
    if (Saved)
        FT_Set_Charmap(Face, Saved);
    return Ret;
}

/* Borrowed and adapted from Wine */
static BOOL select_charmap(FT_Face ft_face, FT_Encoding encoding)
{
    FT_Error ft_err = FT_Err_Invalid_CharMap_Handle;
    FT_CharMap cmap0, cmap1, cmap2, cmap3, cmap_def;
    FT_Int i;

    cmap0 = cmap1 = cmap2 = cmap3 = cmap_def = NULL;

    for (i = 0; i < ft_face->num_charmaps; i++)
    {
        if (ft_face->charmaps[i]->encoding == encoding)
        {
            TRACE("found cmap with platform_id %u, encoding_id %u\n",
                   ft_face->charmaps[i]->platform_id, ft_face->charmaps[i]->encoding_id);

            switch (ft_face->charmaps[i]->platform_id)
            {
                default:
                    cmap_def = ft_face->charmaps[i];
                    break;
                case TT_PLATFORM_APPLE_UNICODE: // 0: /* Apple Unicode */
                    cmap0 = ft_face->charmaps[i];
                    break;
                case TT_PLATFORM_MACINTOSH:     // 1: /* Macintosh */
                    cmap1 = ft_face->charmaps[i];
                    break;
                case TT_PLATFORM_ISO:           // 2: /* ISO */
                    cmap2 = ft_face->charmaps[i];
                    break;
                case TT_PLATFORM_MICROSOFT:     // 3: /* Microsoft */
                    cmap3 = ft_face->charmaps[i];
                    break;
            }
        }
#ifdef __REACTOS__
// Wine bug: for each loop iteration, a FT_Set_Charmap() call is made.
// ReactOS fix: Instead, loop until we retrieve all the cmap pointers
// of interest, then do one single FT_Set_Charmap() call using the
// preferred cmap.
    }{
#endif

        if (cmap3) /* prefer Microsoft cmap table */
            ft_err = FT_Set_Charmap(ft_face, cmap3);
        else if (cmap1)
            ft_err = FT_Set_Charmap(ft_face, cmap1);
        else if (cmap2)
            ft_err = FT_Set_Charmap(ft_face, cmap2);
        else if (cmap0)
            ft_err = FT_Set_Charmap(ft_face, cmap0);
        else if (cmap_def)
            ft_err = FT_Set_Charmap(ft_face, cmap_def);
    }

    return ft_err == FT_Err_Ok;
}

/* Borrowed from Wine */
static FT_Encoding pick_charmap( FT_Face face, int charset )
{
    static const FT_Encoding regular_order[] = { FT_ENCODING_UNICODE, FT_ENCODING_APPLE_ROMAN, FT_ENCODING_MS_SYMBOL, 0 };
    static const FT_Encoding symbol_order[]  = { FT_ENCODING_MS_SYMBOL, FT_ENCODING_UNICODE, FT_ENCODING_APPLE_ROMAN, 0 };
    const FT_Encoding *encs = regular_order;

    if (charset == SYMBOL_CHARSET) encs = symbol_order;

    while (*encs != 0)
    {
        if (select_charmap( face, *encs )) break;
        encs++;
    }

    if (!face->charmap && face->num_charmaps)
    {
        if (!FT_Set_Charmap(face, face->charmaps[0]))
            return face->charmap->encoding;
    }

    return *encs;
}

#if DBG
/* Debug builds only, for the tests (gdi32_apitest FontNameAllocFailure): the registry value name of a font loaded
   from a file whose name ends in GdiDbgFailFontName.ttf cannot be allocated, as when the paged pool is short */
static BOOLEAN
IntDbgFailFontValueName(PUNICODE_STRING pFileName)
{
    static const UNICODE_STRING Suffix = RTL_CONSTANT_STRING(L"GdiDbgFailFontName.ttf");
    UNICODE_STRING Tail;

    if (!pFileName || !pFileName->Buffer || pFileName->Length < Suffix.Length)
        return FALSE;

    Tail.Buffer = (PWCH)((PUCHAR)pFileName->Buffer + pFileName->Length - Suffix.Length);
    Tail.Length = Tail.MaximumLength = Suffix.Length;
    if (!RtlEqualUnicodeString(&Tail, &Suffix, TRUE))
        return FALSE;

    ERR("Injected font value name allocation failure\n");
    return TRUE;
}
#define INT_DBG_FAIL_FONT_VALUE_NAME(pFileName) IntDbgFailFontValueName(pFileName)

/* Debug builds only, for the tests (gdi32_apitest FontFileMemFailure): the bookkeeping of the mapping of a font file
   whose name ends in GdiDbgFailFontMem.ttf (SharedMem_Create) cannot be allocated, as when the paged pool is short */
static BOOLEAN
IntDbgFailFontMem(PUNICODE_STRING pFileName)
{
    static const UNICODE_STRING Suffix = RTL_CONSTANT_STRING(L"GdiDbgFailFontMem.ttf");
    UNICODE_STRING Tail;

    if (!pFileName || !pFileName->Buffer || pFileName->Length < Suffix.Length)
        return FALSE;

    Tail.Buffer = (PWCH)((PUCHAR)pFileName->Buffer + pFileName->Length - Suffix.Length);
    Tail.Length = Tail.MaximumLength = Suffix.Length;
    if (!RtlEqualUnicodeString(&Tail, &Suffix, TRUE))
        return FALSE;

    ERR("Injected font file mapping bookkeeping failure\n");
    return TRUE;
}
#define INT_DBG_FAIL_FONT_MEM(pFileName) IntDbgFailFontMem(pFileName)
#else
#define INT_DBG_FAIL_FONT_VALUE_NAME(pFileName) FALSE
#define INT_DBG_FAIL_FONT_MEM(pFileName) FALSE
#endif

/* The entries of the further charsets of a face (CharSetIndex > 0) share the instance id of its first entry,
 * FaceInstanceId: they are one font that is realized for different charsets. */
static INT FASTCALL
IntGdiLoadFontsFromMemory(PGDI_LOAD_FONT pLoadFont,
                          PSHARED_FACE SharedFace, FT_Long FontIndex, INT CharSetIndex, ULONG FaceInstanceId)
{
    FT_Error            Error;
    PFONT_ENTRY         Entry;
    FONT_ENTRY_MEM*     PrivateEntry = NULL;
    FONTGDI *           FontGDI;
    NTSTATUS            Status;
    FT_Face             Face;
    ANSI_STRING         AnsiString;
    FT_WinFNT_HeaderRec WinFNT;
    INT                 FaceCount = 0, CharSetCount = 0;
    PUNICODE_STRING     pFileName       = pLoadFont->pFileName;
    DWORD               Characteristics = pLoadFont->Characteristics;
    PUNICODE_STRING     pValueName = &pLoadFont->RegValueName;
    TT_OS2 *            pOS2;
    INT                 BitIndex;
    FT_UShort           os2_version;
    FT_ULong            os2_ulCodePageRange1;
    FT_UShort           os2_usWeightClass;

    ASSERT(SharedFace != NULL);
    ASSERT(FontIndex != -1);

    IntLockFreeType();
    Face = SharedFace->Face;
    SharedFace_AddRef(SharedFace);
    IntUnLockFreeType();

    /* allocate a FONT_ENTRY */
    Entry = ExAllocatePoolWithTag(PagedPool, sizeof(FONT_ENTRY), TAG_FONT);
    if (!Entry)
    {
        SharedFace_Release(SharedFace, TRUE);
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0; /* failure */
    }

    /* allocate a FONTGDI */
    FontGDI = EngAllocMem(FL_ZERO_MEMORY, sizeof(FONTGDI), GDITAG_RFONT);
    if (!FontGDI)
    {
        ExFreePoolWithTag(Entry, TAG_FONT);
        SharedFace_Release(SharedFace, TRUE);
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0; /* failure */
    }

    /* set file name */
    if (pFileName)
    {
        FontGDI->Filename = ExAllocatePoolWithTag(PagedPool,
                                                  pFileName->Length + sizeof(UNICODE_NULL),
                                                  GDITAG_PFF);
        if (FontGDI->Filename == NULL)
        {
            EngFreeMem(FontGDI);
            ExFreePoolWithTag(Entry, TAG_FONT);
            SharedFace_Release(SharedFace, TRUE);
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return 0; /* failure */
        }

        RtlCopyMemory(FontGDI->Filename, pFileName->Buffer, pFileName->Length);
        FontGDI->Filename[pFileName->Length / sizeof(WCHAR)] = UNICODE_NULL;
    }
    else
    {
        FontGDI->Filename = NULL;

        PrivateEntry = ExAllocatePoolWithTag(PagedPool, sizeof(FONT_ENTRY_MEM), TAG_FONT);
        if (!PrivateEntry)
        {
            if (FontGDI->Filename)
                ExFreePoolWithTag(FontGDI->Filename, GDITAG_PFF);
            EngFreeMem(FontGDI);
            ExFreePoolWithTag(Entry, TAG_FONT);
            SharedFace_Release(SharedFace, TRUE);
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return 0; /* failure */
        }

        PrivateEntry->Entry = Entry;
        if (pLoadFont->PrivateEntry)
        {
            InsertTailList(&pLoadFont->PrivateEntry->ListEntry, &PrivateEntry->ListEntry);
        }
        else
        {
            InitializeListHead(&PrivateEntry->ListEntry);
            pLoadFont->PrivateEntry = PrivateEntry;
        }
    }

    /* set face */
    FontGDI->SharedFace = SharedFace;
    FontGDI->RefCount = 1; /* The font entry */
    if (CharSetIndex > 0 && FaceInstanceId != 0)
        FontGDI->InstanceId = FaceInstanceId;
    else
        FontGDI->InstanceId = (ULONG)InterlockedIncrement(&g_FontInstanceIdCounter);
    FaceInstanceId = FontGDI->InstanceId;
    FontGDI->CharSet = ANSI_CHARSET;
    FontGDI->OriginalItalic = FALSE;
    FontGDI->OriginalWeight = FW_DONTCARE;

    IntLockFreeType();
    pOS2 = (TT_OS2 *)FT_Get_Sfnt_Table(Face, FT_SFNT_OS2);
    if (pOS2)
    {
        FontGDI->OriginalItalic = !!(pOS2->fsSelection & 0x1);
        FontGDI->OriginalWeight = pOS2->usWeightClass;
    }
    else
    {
        Error = FT_Get_WinFNT_Header(Face, &WinFNT);
        if (!Error)
        {
            FontGDI->OriginalItalic = !!WinFNT.italic;
            FontGDI->OriginalWeight = WinFNT.weight;
        }
    }

    os2_version = 0;
    if (pOS2)
    {
        os2_version = pOS2->version;
        os2_ulCodePageRange1 = pOS2->ulCodePageRange1;
        os2_usWeightClass = pOS2->usWeightClass;

        /* A code page the face claims but only partly holds does not get a charset of its own */
        for (BitIndex = 0; BitIndex < MAXTCIINDEX; ++BitIndex)
        {
            if ((os2_ulCodePageRange1 & (1 << BitIndex)) &&
                !IntFaceCoversCharSet(Face, g_FontTci[BitIndex].ciCharset))
            {
                os2_ulCodePageRange1 &= ~(1 << BitIndex);
            }
        }
    }
    IntUnLockFreeType();

    if (pOS2 && os2_version >= 1)
    {
        /* get charset and weight from OS/2 header */

        /* Make sure we do not use this pointer anymore */
        pOS2 = NULL;

        for (BitIndex = 0; BitIndex < MAXTCIINDEX; ++BitIndex)
        {
            if (os2_ulCodePageRange1 & (1 << BitIndex))
            {
                if (g_FontTci[BitIndex].ciCharset == DEFAULT_CHARSET)
                    continue;

                if ((CharSetIndex == -1 && CharSetCount == 0) ||
                    CharSetIndex == CharSetCount)
                {
                    FontGDI->CharSet = g_FontTci[BitIndex].ciCharset;
                }

                ++CharSetCount;
            }
        }

        /* set actual weight */
        FontGDI->OriginalWeight = os2_usWeightClass;
    }
    else
    {
        /* get charset from WinFNT header */
        IntLockFreeType();
        Error = FT_Get_WinFNT_Header(Face, &WinFNT);
        if (!Error)
        {
            FontGDI->CharSet = WinFNT.charset;
        }
        IntUnLockFreeType();
    }

    /*
     * If this is the first time the font face is loaded, activate a charmap in it.
     *
     * Note from FreeType documentation:
     * https://freetype.org/freetype2/docs/reference/ft2-character_mapping.html#ft_charmap
     *
     * When a new face is created (either through FT_New_Face or
     * FT_Open_Face), the library looks for a Unicode charmap within
     * the list and automatically activates it. If there is no
     * Unicode charmap, FreeType doesn't set an 'active' charmap.
     */
    if (CharSetIndex == -1)
    {
        IntLockFreeType();
        pick_charmap(Face, FontGDI->CharSet);
        IntUnLockFreeType();
        if (!Face->charmap)
        {
            /* Fail font creation */
            ERR("Could not find desired charmap!\n");
            Error = FT_Err_Invalid_CharMap_Handle;
            goto CleanupAndFail;
        }
    }

    RtlInitAnsiString(&AnsiString, Face->family_name);
    Status = RtlAnsiStringToUnicodeString(&Entry->FaceName, &AnsiString, TRUE);
    if (NT_SUCCESS(Status))
    {
        if (Face->style_name && Face->style_name[0] &&
            strcmp(Face->style_name, "Regular") != 0)
        {
            RtlInitAnsiString(&AnsiString, Face->style_name);
            Status = RtlAnsiStringToUnicodeString(&Entry->StyleName, &AnsiString, TRUE);
            if (!NT_SUCCESS(Status))
                RtlFreeUnicodeString(&Entry->FaceName);
        }
        else
        {
            RtlInitUnicodeString(&Entry->StyleName, NULL);
        }
    }
    if (!NT_SUCCESS(Status))
        goto CleanupAndFail;

    ++FaceCount;
    DPRINT("Font loaded: %s (%s)\n",
           Face->family_name ? Face->family_name : "<NULL>",
           Face->style_name ? Face->style_name : "<NULL>");
    DPRINT("Num glyphs: %d\n", Face->num_glyphs);
    DPRINT("CharSet: %d\n", FontGDI->CharSet);

    if (CharSetIndex == -1)
    {
        USHORT NameLength = Entry->FaceName.Length;

        if (Entry->StyleName.Length)
            NameLength += Entry->StyleName.Length + sizeof(WCHAR);

        if (pLoadFont->RegValueName.Length == 0)
        {
            pValueName->Length = 0;
            pValueName->MaximumLength = NameLength + sizeof(WCHAR);
            pValueName->Buffer = INT_DBG_FAIL_FONT_VALUE_NAME(pFileName) ? NULL :
                                 ExAllocatePoolWithTag(PagedPool,
                                                       pValueName->MaximumLength,
                                                       TAG_USTR);
            if (!pValueName->Buffer)
            {
                pValueName->MaximumLength = 0;
                goto FreeNamesAndFail;
            }
            pValueName->Buffer[0] = UNICODE_NULL;
            RtlAppendUnicodeStringToString(pValueName, &Entry->FaceName);
        }
        else
        {
            UNICODE_STRING NewString;
            USHORT Length = pValueName->Length + 3 * sizeof(WCHAR) + NameLength;
            NewString.Length = 0;
            NewString.MaximumLength = Length + sizeof(WCHAR);
            NewString.Buffer = ExAllocatePoolWithTag(PagedPool,
                                                     NewString.MaximumLength,
                                                     TAG_USTR);
            /* The name built so far stays with the caller, who frees it */
            if (!NewString.Buffer)
                goto FreeNamesAndFail;
            NewString.Buffer[0] = UNICODE_NULL;

            RtlAppendUnicodeStringToString(&NewString, pValueName);
            RtlAppendUnicodeToString(&NewString, L" & ");
            RtlAppendUnicodeStringToString(&NewString, &Entry->FaceName);

            RtlFreeUnicodeString(pValueName);
            *pValueName = NewString;
        }
        if (Entry->StyleName.Length)
        {
            RtlAppendUnicodeToString(pValueName, L" ");
            RtlAppendUnicodeStringToString(pValueName, &Entry->StyleName);
        }
    }

    /* Publish the entry last: from here on a removal can free it */
    Entry->Font = FontGDI;
    Entry->NotEnum = (Characteristics & FR_NOT_ENUM);
    Entry->LoadId = pLoadFont->LoadId;

    IntLockFreeType();
    if (Characteristics & FR_PRIVATE)
    {
        /* private font */
        PPROCESSINFO Win32Process = PsGetCurrentProcessWin32Process();
        IntLockProcessPrivateFonts(Win32Process);
        InsertTailList(&Win32Process->PrivateFontListHead, &Entry->ListEntry);
        IntUnLockProcessPrivateFonts(Win32Process);
    }
    else
    {
        /* global font */
        InsertTailList(&g_FontListHead, &Entry->ListEntry);
        IntFontListChanged();
    }
    IntUnLockFreeType();

    if (CharSetIndex == -1)
    {
        INT i;

        for (i = 1; i < CharSetCount; ++i)
        {
            /* Do not count charsets as loaded 'faces' */
            IntGdiLoadFontsFromMemory(pLoadFont, SharedFace, FontIndex, i, FaceInstanceId);
        }
    }

    return FaceCount; /* Number of loaded faces */

FreeNamesAndFail:
    /* The registry value name could not be allocated: the face is not published, its names go with it */
    RtlFreeUnicodeString(&Entry->FaceName);
    RtlFreeUnicodeString(&Entry->StyleName);

CleanupAndFail:
    if (PrivateEntry)
    {
        if (pLoadFont->PrivateEntry == PrivateEntry)
            pLoadFont->PrivateEntry = NULL;
        else
            RemoveEntryList(&PrivateEntry->ListEntry);
        ExFreePoolWithTag(PrivateEntry, TAG_FONT);
    }
    if (FontGDI)
    {
        if (FontGDI->Filename)
            ExFreePoolWithTag(FontGDI->Filename, GDITAG_PFF);
        EngFreeMem(FontGDI);
    }
    ExFreePoolWithTag(Entry, TAG_FONT);
    SharedFace_Release(SharedFace, TRUE);
    return 0;
}

/* FreeType reads the face number from bits 0-15 of a face index and the number of
 * a named instance of a variation font from bits 16-30: only faces are loaded here */
#define MAX_FACE_INDEX 0xFFFF

/* Every font, from a file or from memory, reaches FreeType through this function */
static INT FASTCALL
IntGdiLoadFontByIndexFromMemory(PGDI_LOAD_FONT pLoadFont, FT_Long FontIndex)
{
    FT_Error Error;
    FT_Face Face;
    FT_Long iFace, num_faces;
    PSHARED_FACE SharedFace;
    INT FaceCount = 0, FacesLoaded;

    if (FontIndex < -1 || FontIndex > MAX_FACE_INDEX)
    {
        DPRINT1("Invalid face index %ld\n", FontIndex);
        return 0; /* Failure */
    }

    IntLockFreeType();

    /* Load a face from memory */
    Error = FT_New_Memory_Face(g_FreeTypeLibrary,
                               pLoadFont->Memory->Buffer, pLoadFont->Memory->BufferSize,
                               ((FontIndex == -1) ? 0 : FontIndex), &Face);
    if (Error)
    {
        IntUnLockFreeType();
        if (Error == FT_Err_Unknown_File_Format)
            DPRINT1("Unknown font file format\n");
        else
            DPRINT1("Error reading font (error code: %d)\n", Error);
        return 0; /* Failure */
    }

    /*
     * When CharSetIndex == -1 in IntGdiLoadFontsFromMemory(),
     * we will always activate a charmap in the font face.
     *
     * Note from FreeType documentation:
     * https://freetype.org/freetype2/docs/reference/ft2-character_mapping.html#ft_charmap
     *
     * When a new face is created (either through FT_New_Face or
     * FT_Open_Face), the library looks for a Unicode charmap within
     * the list and automatically activates it. If there is no
     * Unicode charmap, FreeType doesn't set an 'active' charmap.
     */
    pick_charmap(Face, DEFAULT_CHARSET);
    if (!Face->charmap)
    {
        /* Fail font creation */
        FT_Done_Face(Face);
        IntUnLockFreeType();
        WARN("Could not find default charmap!\n");
        // Error = FT_Err_Invalid_CharMap_Handle;
        return 0; /* Failure */
    }

    pLoadFont->IsTrueType = FT_IS_SFNT(Face);
    num_faces = min(Face->num_faces, MAX_FACE_INDEX + 1);
    SharedFace = SharedFace_Create(Face, pLoadFont->Memory);
    /* The loader's own reference: once an entry is published, a removal can drop
     * the entry and the creator references while the charset entries are added */
    if (SharedFace)
        SharedFace_AddRef(SharedFace);

    IntUnLockFreeType();

    if (!SharedFace)
    {
        DPRINT1("SharedFace_Create failed\n");
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0; /* Failure */
    }

    if (FontIndex == -1)
    {
        for (iFace = 1; iFace < num_faces; ++iFace)
        {
            FaceCount += IntGdiLoadFontByIndexFromMemory(pLoadFont, iFace);
        }
        FontIndex = 0;
    }

    FacesLoaded = IntGdiLoadFontsFromMemory(pLoadFont, SharedFace, FontIndex, -1, 0);
    FaceCount += FacesLoaded;

    /* If no entry adopted this face it is orphaned (no list entry for a removal
     * cleanup to find), so release the creator reference now to free the face and
     * its buffer/view. This is a failure path only; nothing can be using it. */
    if (FacesLoaded == 0)
        SharedFace_Release(SharedFace, TRUE);
    SharedFace_Release(SharedFace, TRUE);

    return FaceCount;
}

static const UNICODE_STRING DosPathPrefix = RTL_CONSTANT_STRING(L"\\??\\");

/* Adds the font resource from the specified file to the system */
static INT FASTCALL
IntGdiAddFontResourceSingle(
    _In_ PCUNICODE_STRING FileName,
    _In_ DWORD Characteristics,
    _In_ DWORD dwFlags)
{
    NTSTATUS Status;
    HANDLE FileHandle;
    PVOID Buffer = NULL;
    IO_STATUS_BLOCK Iosb;
    PVOID SectionObject;
    SIZE_T ViewSize = 0, Length;
    LARGE_INTEGER SectionSize;
    OBJECT_ATTRIBUTES ObjectAttributes;
    GDI_LOAD_FONT LoadFont;
    INT FontCount;
    HANDLE KeyHandle;
    UNICODE_STRING PathName;
    LPWSTR pszBuffer;
    PFILE_OBJECT FileObject;
    static const UNICODE_STRING TrueTypePostfix = RTL_CONSTANT_STRING(L" (TrueType)");

    /* Build PathName */
    if (dwFlags & AFRX_DOS_DEVICE_PATH)
    {
        Length = DosPathPrefix.Length + FileName->Length + sizeof(UNICODE_NULL);
        pszBuffer = ExAllocatePoolWithTag(PagedPool, Length, TAG_USTR);
        if (!pszBuffer)
            return 0;   /* failure */

        RtlInitEmptyUnicodeString(&PathName, pszBuffer, Length);
        RtlAppendUnicodeStringToString(&PathName, &DosPathPrefix);
        RtlAppendUnicodeStringToString(&PathName, FileName);
    }
    else
    {
        Status = IntDuplicateUnicodeString(FileName, &PathName);
        if (!NT_SUCCESS(Status))
            return 0;   /* failure */
    }

    /* Open the font file; a file named by a caller is opened with the rights of the calling thread */
    InitializeObjectAttributes(&ObjectAttributes, &PathName,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE |
                               ((dwFlags & AFRX_CHECK_ACCESS) ? OBJ_FORCE_ACCESS_CHECK : 0),
                               NULL, NULL);
    /* A caller needs the right to read the data of the file and nothing else (measured on Windows 10: a file
       that refuses only its attributes loads, one that refuses its data does not) */
    Status = ZwOpenFile(
                 &FileHandle,
                 ((dwFlags & AFRX_CHECK_ACCESS) ? FILE_READ_DATA : FILE_GENERIC_READ) | SYNCHRONIZE,
                 &ObjectAttributes,
                 &Iosb,
                 FILE_SHARE_READ,
                 FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Could not load font file: %wZ\n", &PathName);
        RtlFreeUnicodeString(&PathName);
        return 0;
    }

    Status = ObReferenceObjectByHandle(FileHandle, FILE_READ_DATA, NULL,
                                       KernelMode, (PVOID*)&FileObject, NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("ObReferenceObjectByHandle failed.\n");
        ZwClose(FileHandle);
        RtlFreeUnicodeString(&PathName);
        return 0;
    }

    SectionSize.QuadPart = 0LL;
    Status = MmCreateSection(&SectionObject,
                             STANDARD_RIGHTS_REQUIRED | SECTION_QUERY | SECTION_MAP_READ,
                             NULL, &SectionSize, PAGE_READONLY,
                             SEC_COMMIT, FileHandle, FileObject);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Could not map file: %wZ\n", &PathName);
        ZwClose(FileHandle);
        ObDereferenceObject(FileObject);
        RtlFreeUnicodeString(&PathName);
        return 0;
    }

    /* The handle stays open as long as the font is loaded (SharedMem owns it). It was opened
     * without FILE_SHARE_WRITE and FILE_SHARE_DELETE, so, as on Windows, the file of a loaded
     * font cannot be overwritten or deleted (installers then schedule the replacement for the
     * next boot) while the font data is mapped here. */
    Status = MmMapViewInSystemSpace(SectionObject, &Buffer, &ViewSize);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Could not map file: %wZ\n", &PathName);
        ZwClose(FileHandle);
        ObDereferenceObject(SectionObject);
        ObDereferenceObject(FileObject);
        RtlFreeUnicodeString(&PathName);
        return 0;
    }

    RtlZeroMemory(&LoadFont, sizeof(LoadFont));
    LoadFont.pFileName          = &PathName;
    LoadFont.Memory             = INT_DBG_FAIL_FONT_MEM(&PathName) ? NULL : SharedMem_Create(Buffer, ViewSize, TRUE);
    if (!LoadFont.Memory)
    {
        /* Nothing keeps the mapping: the font is not loaded, the view, the section and the file go */
        DPRINT1("Could not keep the mapping of %wZ\n", &PathName);
        MmUnmapViewInSystemSpace(Buffer);
        ZwClose(FileHandle);
        ObDereferenceObject(SectionObject);
        ObDereferenceObject(FileObject);
        RtlFreeUnicodeString(&PathName);
        return 0;
    }
    LoadFont.Memory->FileHandle = FileHandle;
    LoadFont.Characteristics    = Characteristics;
    LoadFont.LoadId             = (ULONG)InterlockedIncrement(&g_FontLoadIdCounter);
    RtlInitUnicodeString(&LoadFont.RegValueName, NULL);
    LoadFont.CharSet            = DEFAULT_CHARSET;
    FontCount = IntGdiLoadFontByIndexFromMemory(&LoadFont, -1);

    /* Release our copy */
    IntLockFreeType();
    SharedMem_Release(LoadFont.Memory);
    IntUnLockFreeType();

    ObDereferenceObject(SectionObject);

    ObDereferenceObject(FileObject);

    /* Save the loaded font name into the registry */
    if (FontCount > 0 && (dwFlags & AFRX_WRITE_REGISTRY))
    {
        UNICODE_STRING NewString;
        SIZE_T Length;
        PWCHAR pszBuffer;
        LPCWSTR CharSetName;
        if (LoadFont.IsTrueType)
        {
            /* Append " (TrueType)" */
            Length = LoadFont.RegValueName.Length + TrueTypePostfix.Length + sizeof(UNICODE_NULL);
            pszBuffer = ExAllocatePoolWithTag(PagedPool, Length, TAG_USTR);
            if (pszBuffer)
            {
                RtlInitEmptyUnicodeString(&NewString, pszBuffer, Length);
                NewString.Buffer[0] = UNICODE_NULL;
                RtlAppendUnicodeStringToString(&NewString, &LoadFont.RegValueName);
                RtlAppendUnicodeStringToString(&NewString, &TrueTypePostfix);
                RtlFreeUnicodeString(&LoadFont.RegValueName);
                LoadFont.RegValueName = NewString;
            }
            else
            {
                // FIXME!
            }
        }
        else if (LoadFont.CharSet != DEFAULT_CHARSET)
        {
            /* Append " (CharSetName)" */
            CharSetName = IntNameFromCharSet(LoadFont.CharSet);
            Length = LoadFont.RegValueName.Length +
                     (wcslen(CharSetName) + 3) * sizeof(WCHAR) +
                     sizeof(UNICODE_NULL);

            pszBuffer = ExAllocatePoolWithTag(PagedPool, Length, TAG_USTR);
            if (pszBuffer)
            {
                RtlInitEmptyUnicodeString(&NewString, pszBuffer, Length);
                NewString.Buffer[0] = UNICODE_NULL;
                RtlAppendUnicodeStringToString(&NewString, &LoadFont.RegValueName);
                RtlAppendUnicodeToString(&NewString, L" (");
                RtlAppendUnicodeToString(&NewString, CharSetName);
                RtlAppendUnicodeToString(&NewString, L")");
                RtlFreeUnicodeString(&LoadFont.RegValueName);
                LoadFont.RegValueName = NewString;
            }
            else
            {
                // FIXME!
            }
        }

        InitializeObjectAttributes(&ObjectAttributes, &g_FontRegPath,
                                   OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                                   NULL, NULL);
        Status = ZwOpenKey(&KeyHandle, KEY_WRITE, &ObjectAttributes);
        if (NT_SUCCESS(Status))
        {
            SIZE_T DataSize;
            LPWSTR pFileName;

            if (dwFlags & AFRX_ALTERNATIVE_PATH)
            {
                pFileName = PathName.Buffer;
            }
            else
            {
                pFileName = wcsrchr(PathName.Buffer, L'\\');
            }

            if (pFileName)
            {
                if (!(dwFlags & AFRX_ALTERNATIVE_PATH))
                {
                    pFileName++;
                }
                DataSize = (wcslen(pFileName) + 1) * sizeof(WCHAR);
                ZwSetValueKey(KeyHandle, &LoadFont.RegValueName, 0, REG_SZ,
                              pFileName, DataSize);
            }
            ZwClose(KeyHandle);
        }
    }
    RtlFreeUnicodeString(&LoadFont.RegValueName);

    RtlFreeUnicodeString(&PathName);
    return FontCount;
}

INT FASTCALL
IntGdiAddFontResourceEx(
    _In_ PCUNICODE_STRING FileName,
    _In_ DWORD cFiles,
    _In_ DWORD Characteristics,
    _In_ DWORD dwFlags)
{
    PWSTR pchFile = FileName->Buffer;
    SIZE_T cchFile;
    INT ret = 0;

    while (cFiles--)
    {
        _SEH2_TRY
        {
            cchFile = wcslen(pchFile);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return FALSE);
        }
        _SEH2_END;

        UNICODE_STRING ustrPathName;
        ustrPathName.Length = (USHORT)(cchFile * sizeof(WCHAR));
        ustrPathName.MaximumLength = ustrPathName.Length + sizeof(WCHAR);
        ustrPathName.Buffer = pchFile;

        INT count = IntGdiAddFontResourceSingle(&ustrPathName, Characteristics, dwFlags);
        if (!count)
            return 0;
        ret += count;

        pchFile += cchFile + 1;
    }

    return ret;
}

/* Delete registry font entries */
VOID IntDeleteRegFontEntries(_In_ PCWSTR pszFileName, _In_ DWORD dwFlags)
{
    NTSTATUS Status;
    HKEY hKey;
    WCHAR szName[MAX_PATH], szValue[MAX_PATH];
    ULONG dwIndex, NameLength, ValueSize, dwType;

    Status = RegOpenKey(g_FontRegPath.Buffer, &hKey);
    if (!NT_SUCCESS(Status))
        return;

    for (dwIndex = 0;;)
    {
        NameLength = RTL_NUMBER_OF(szName);
        ValueSize = sizeof(szValue);
        Status = RegEnumValueW(hKey, dwIndex, szName, &NameLength, &dwType, szValue, &ValueSize);
        if (!NT_SUCCESS(Status))
            break;

        if (dwType != REG_SZ || _wcsicmp(szValue, pszFileName) != 0)
        {
            ++dwIndex;
            continue;
        }

        /* Delete the found value */
        Status = RegDeleteValueW(hKey, szName);
        if (!NT_SUCCESS(Status))
            break;
    }

    ZwClose(hKey);
}

static BOOL FASTCALL
IntGdiRemoveFontResourceSingle(
    _In_ PCUNICODE_STRING FileName,
    _In_ DWORD dwFlags)
{
    BOOL ret = FALSE;
    UNICODE_STRING PathName;
    PLIST_ENTRY CurrentEntry, NextEntry, Head;
    LIST_ENTRY RemovedHead;
    PFONT_ENTRY FontEntry;
    PFONTGDI FontGDI;
    PPROCESSINFO Win32Process = NULL;
    ULONG LoadId = 0;
    PWSTR pszBuffer, pszFileTitle;
    SIZE_T Length;
    NTSTATUS Status;

    /* Build PathName */
    if (dwFlags & AFRX_DOS_DEVICE_PATH)
    {
        Length = DosPathPrefix.Length + FileName->Length + sizeof(UNICODE_NULL);
        pszBuffer = ExAllocatePoolWithTag(PagedPool, Length, TAG_USTR);
        if (!pszBuffer)
            return FALSE; /* Failure */

        RtlInitEmptyUnicodeString(&PathName, pszBuffer, Length);
        RtlAppendUnicodeStringToString(&PathName, &DosPathPrefix);
        RtlAppendUnicodeStringToString(&PathName, FileName);
    }
    else
    {
        Status = IntDuplicateUnicodeString(FileName, &PathName);
        if (!NT_SUCCESS(Status))
            return FALSE; /* Failure */
    }

    pszFileTitle = PathName.Buffer;
    if (!(dwFlags & AFRX_ALTERNATIVE_PATH))
        pszFileTitle = PathFindFileNameW(PathName.Buffer);

    if (!pszFileTitle || !*pszFileTitle)
    {
        RtlFreeUnicodeString(&PathName);
        return FALSE; /* Failure */
    }

    /* A font whose file the calling thread may not read is not removed by it (measured on Windows 10). A font
       whose file is gone (deleted, moved, delete pending) is removed by its name. Any other failure to open the
       file, including a thread token too weak to be used for the check, refuses the removal. */
    if (dwFlags & AFRX_CHECK_ACCESS)
    {
        OBJECT_ATTRIBUTES ObjectAttributes;
        IO_STATUS_BLOCK Iosb;
        HANDLE FileHandle;

        InitializeObjectAttributes(&ObjectAttributes, &PathName,
                                   OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK, NULL, NULL);
        Status = ZwOpenFile(&FileHandle, FILE_READ_DATA | SYNCHRONIZE, &ObjectAttributes, &Iosb,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            FILE_SYNCHRONOUS_IO_NONALERT);
        if (NT_SUCCESS(Status))
        {
            ZwClose(FileHandle);
        }
        else if (Status != STATUS_OBJECT_NAME_NOT_FOUND &&
                 Status != STATUS_OBJECT_PATH_NOT_FOUND &&
                 Status != STATUS_NO_SUCH_FILE &&
                 Status != STATUS_DELETE_PENDING)
        {
            RtlFreeUnicodeString(&PathName);
            return FALSE;
        }
    }

    /* Unlink the font entries of the file. A private font is removed only with
     * FR_PRIVATE and a public one only without it (the flags of AddFontResourceEx).
     * Memory fonts, which have no file name, are never found here. */
    InitializeListHead(&RemovedHead);
    IntLockFreeType();
    if (dwFlags & FR_PRIVATE)
    {
        Win32Process = PsGetCurrentProcessWin32Process();
        if (!Win32Process)
        {
            IntUnLockFreeType();
            RtlFreeUnicodeString(&PathName);
            return FALSE;
        }
        Head = &Win32Process->PrivateFontListHead;
        IntLockProcessPrivateFonts(Win32Process);
    }
    else
    {
        Head = &g_FontListHead;
    }
    for (CurrentEntry = Head->Flink; CurrentEntry != Head; CurrentEntry = NextEntry)
    {
        FontEntry = CONTAINING_RECORD(CurrentEntry, FONT_ENTRY, ListEntry);
        NextEntry = CurrentEntry->Flink;

        FontGDI = FontEntry->Font;
        ASSERT(FontGDI);
        /* The loader keeps the path it opened, which is what the caller passes here.
         * Like Windows, which counts the loads of a file, undo one load per call:
         * the entries (faces and charsets) the first matching load created. */
        if (FontGDI->Filename && !FontEntry->NotEnum == !(dwFlags & FR_NOT_ENUM) &&
            (LoadId == 0 || FontEntry->LoadId == LoadId) &&
            _wcsicmp(FontGDI->Filename, PathName.Buffer) == 0)
        {
            LoadId = FontEntry->LoadId;
            /* A logical font realized to a removed private font is realized again when it is next used */
            if (Win32Process)
                FontGDI->Removed = TRUE;
            RemoveEntryList(&FontEntry->ListEntry);
            InsertTailList(&RemovedHead, &FontEntry->ListEntry);
            if (Head == &g_FontListHead)
                IntFontListChanged();
        }
    }
    if (Win32Process)
        IntUnLockProcessPrivateFonts(Win32Process);
    IntUnLockFreeType();

    /* CleanupFontEntry() takes the FreeType lock itself */
    while (!IsListEmpty(&RemovedHead))
    {
        CurrentEntry = RemoveHeadList(&RemovedHead);
        CleanupFontEntry(CONTAINING_RECORD(CurrentEntry, FONT_ENTRY, ListEntry));
        ret = TRUE;
    }
    if (ret && (dwFlags & AFRX_WRITE_REGISTRY))
        IntDeleteRegFontEntries(pszFileTitle, dwFlags);

    RtlFreeUnicodeString(&PathName);
    return ret;
}

BOOL FASTCALL
IntGdiRemoveFontResource(
    _In_ PCUNICODE_STRING FileName,
    _In_ DWORD cFiles,
    _In_ DWORD dwFlags)
{
    PWSTR pchFile = FileName->Buffer;
    SIZE_T cchFile;

    while (cFiles--)
    {
        _SEH2_TRY
        {
            cchFile = wcslen(pchFile);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return FALSE);
        }
        _SEH2_END;

        UNICODE_STRING ustrPathName;
        ustrPathName.Length = (USHORT)(cchFile * sizeof(WCHAR));
        ustrPathName.MaximumLength = ustrPathName.Length + sizeof(WCHAR);
        ustrPathName.Buffer = pchFile;

        BOOL ret = IntGdiRemoveFontResourceSingle(&ustrPathName, dwFlags);
        if (!ret)
            return FALSE;

        pchFile += cchFile + 1;
    }

    return TRUE;
}

HANDLE FASTCALL
IntGdiAddFontMemResource(PVOID Buffer, DWORD dwSize, PDWORD pNumAdded)
{
    HANDLE Ret = NULL;
    GDI_LOAD_FONT LoadFont;
    PFONT_ENTRY_COLL_MEM EntryCollection;
    INT FaceCount;

    PVOID BufferCopy = ExAllocatePoolWithTag(PagedPool, dwSize, TAG_FONT);
    if (!BufferCopy)
    {
        *pNumAdded = 0;
        return NULL;
    }
    RtlCopyMemory(BufferCopy, Buffer, dwSize);

    RtlZeroMemory(&LoadFont, sizeof(LoadFont));
    LoadFont.Memory             = SharedMem_Create(BufferCopy, dwSize, FALSE);
    LoadFont.Characteristics    = FR_PRIVATE | FR_NOT_ENUM;
    RtlInitUnicodeString(&LoadFont.RegValueName, NULL);
    FaceCount = IntGdiLoadFontByIndexFromMemory(&LoadFont, -1);

    RtlFreeUnicodeString(&LoadFont.RegValueName);

    /* Release our copy */
    IntLockFreeType();
    SharedMem_Release(LoadFont.Memory);
    IntUnLockFreeType();

    if (FaceCount > 0)
    {
        EntryCollection = ExAllocatePoolWithTag(PagedPool, sizeof(FONT_ENTRY_COLL_MEM), TAG_FONT);
        if (EntryCollection)
        {
            PPROCESSINFO Win32Process = PsGetCurrentProcessWin32Process();
            EntryCollection->Entry = LoadFont.PrivateEntry;
            IntLockFreeType();
            IntLockProcessPrivateFonts(Win32Process);
            EntryCollection->Handle = ULongToHandle(++Win32Process->PrivateMemFontHandleCount);
            InsertTailList(&Win32Process->PrivateMemFontListHead, &EntryCollection->ListEntry);
            IntUnLockProcessPrivateFonts(Win32Process);
            IntUnLockFreeType();
            Ret = EntryCollection->Handle;
        }
    }
    *pNumAdded = FaceCount;

    return Ret;
}

VOID FASTCALL
IntGdiCleanupMemEntry(PFONT_ENTRY_MEM Head)
{
    PLIST_ENTRY Entry;
    PFONT_ENTRY_MEM FontEntry;

    while (!IsListEmpty(&Head->ListEntry))
    {
        Entry = RemoveHeadList(&Head->ListEntry);
        FontEntry = CONTAINING_RECORD(Entry, FONT_ENTRY_MEM, ListEntry);

        CleanupFontEntry(FontEntry->Entry);
        ExFreePoolWithTag(FontEntry, TAG_FONT);
    }

    CleanupFontEntry(Head->Entry);
    ExFreePoolWithTag(Head, TAG_FONT);
}

static VOID FASTCALL
UnlinkFontMemCollection(PFONT_ENTRY_COLL_MEM Collection)
{
    PFONT_ENTRY_MEM FontMemEntry = Collection->Entry;
    PLIST_ENTRY ListEntry;
    RemoveEntryList(&Collection->ListEntry);

    do {
        /* Also unlink the FONT_ENTRY stuff from the PrivateFontListHead */
        RemoveEntryList(&FontMemEntry->Entry->ListEntry);

        ListEntry = FontMemEntry->ListEntry.Flink;
        FontMemEntry = CONTAINING_RECORD(ListEntry, FONT_ENTRY_MEM, ListEntry);

    } while (FontMemEntry != Collection->Entry);
}

BOOL FASTCALL
IntGdiRemoveFontMemResource(HANDLE hMMFont)
{
    PLIST_ENTRY Entry;
    PFONT_ENTRY_COLL_MEM CurrentEntry;
    PFONT_ENTRY_COLL_MEM EntryCollection = NULL;
    PPROCESSINFO Win32Process = PsGetCurrentProcessWin32Process();

    IntLockFreeType();
    IntLockProcessPrivateFonts(Win32Process);
    for (Entry = Win32Process->PrivateMemFontListHead.Flink;
         Entry != &Win32Process->PrivateMemFontListHead;
         Entry = Entry->Flink)
    {
        CurrentEntry = CONTAINING_RECORD(Entry, FONT_ENTRY_COLL_MEM, ListEntry);

        if (CurrentEntry->Handle == hMMFont)
        {
            EntryCollection = CurrentEntry;
            UnlinkFontMemCollection(CurrentEntry);
            break;
        }
    }
    IntUnLockProcessPrivateFonts(Win32Process);
    IntUnLockFreeType();

    if (EntryCollection)
    {
        IntGdiCleanupMemEntry(EntryCollection->Entry);
        ExFreePoolWithTag(EntryCollection, TAG_FONT);
        return TRUE;
    }
    return FALSE;
}


VOID FASTCALL
IntGdiCleanupPrivateFontsForProcess(VOID)
{
    PPROCESSINFO Win32Process = PsGetCurrentProcessWin32Process();
    PLIST_ENTRY Entry;
    PFONT_ENTRY_COLL_MEM EntryCollection;

    DPRINT("IntGdiCleanupPrivateFontsForProcess()\n");
    do {
        Entry = NULL;
        EntryCollection = NULL;

        IntLockFreeType();
        IntLockProcessPrivateFonts(Win32Process);
        if (!IsListEmpty(&Win32Process->PrivateMemFontListHead))
        {
            Entry = Win32Process->PrivateMemFontListHead.Flink;
            EntryCollection = CONTAINING_RECORD(Entry, FONT_ENTRY_COLL_MEM, ListEntry);
            UnlinkFontMemCollection(EntryCollection);
        }
        IntUnLockProcessPrivateFonts(Win32Process);
        IntUnLockFreeType();

        if (EntryCollection)
        {
            IntGdiCleanupMemEntry(EntryCollection->Entry);
            ExFreePoolWithTag(EntryCollection, TAG_FONT);
        }
        else
        {
            /* No Mem fonts anymore, see if we have any other private fonts left */
            Entry = NULL;
            IntLockFreeType();
            IntLockProcessPrivateFonts(Win32Process);
            if (!IsListEmpty(&Win32Process->PrivateFontListHead))
            {
                Entry = RemoveHeadList(&Win32Process->PrivateFontListHead);
            }
            IntUnLockProcessPrivateFonts(Win32Process);
            IntUnLockFreeType();

            if (Entry)
            {
                CleanupFontEntry(CONTAINING_RECORD(Entry, FONT_ENTRY, ListEntry));
            }
        }

    } while (Entry);
}

BOOL FASTCALL
IntIsFontRenderingEnabled(VOID)
{
    return (gpsi->BitsPixel > 8) && g_RenderingEnabled;
}

VOID FASTCALL
IntEnableFontRendering(BOOL Enable)
{
    g_RenderingEnabled = Enable;
}

FT_Render_Mode FASTCALL
IntGetFontRenderMode(LOGFONTW *logfont)
{
    switch (logfont->lfQuality)
    {
    case NONANTIALIASED_QUALITY:
        return FT_RENDER_MODE_MONO;
    case ANTIALIASED_QUALITY:
        return FT_RENDER_MODE_NORMAL;
    case CLEARTYPE_QUALITY:
        /* Asked for explicitly, so it does not depend on the system-wide setting */
        return FT_RENDER_MODE_LCD;
    default:
        /* DEFAULT_QUALITY and the rest follow the user's font smoothing settings */
        if (!gspv.bFontSmoothing)
            return FT_RENDER_MODE_MONO;
        if (gspv.uiFontSmoothingType == FE_FONTSMOOTHINGCLEARTYPE)
            return FT_RENDER_MODE_LCD;
        return FT_RENDER_MODE_NORMAL;
    }
}

/* CLEARTYPE_NATURAL_QUALITY gives the glyphs other widths than all other qualities: the exact ones, rounded, whatever
 * the hints or a bitmap of the font make of them. Every function that measures or draws agrees on them. The smoothing
 * that the user has set does not matter, nor does an emulated slant; an emulated weight makes a glyph wider.
 * Turned text, text of another width than that of its font, and text for a bitmap with less than 16 bits per pixel keep
 * the widths of the other qualities, and so does an information DC. A memory DC has a bitmap with 1 bit per pixel until
 * another one is selected. The screen has the natural widths also with 8 bits per pixel, a bitmap compatible with it has
 * not (Windows 10). The transform of the DC does not matter: it scales the natural widths. */
#define NATURAL_WIDTH_NONE      0
#define NATURAL_WIDTH_PLAIN     1
#define NATURAL_WIDTH_EMU_BOLD  2
#define NATURAL_WIDTH_EMU_BOLD_IN_PIXELS 3 /* the same in a DC whose units are pixels */
/* The other qualities give the exact widths, rounded once, to a font without glyph programs: the hinter of FreeType, which
 * fits its outlines, would make other ones. That holds in a DC whose units are pixels, for a font that asks for no other
 * width than its own and is not turned or by a multiple of 90 degrees. */
#define NATURAL_WIDTH_NO_PROGRAMS 4

/* The table 'maxp' has version 1.0 in a font with TrueType outlines, and 0.5 in one with CFF outlines */
static BOOL
IntHasTrueTypeOutlines(
    _In_ FT_Face Face)
{
    TT_MaxProfile *pMaxp = FT_Get_Sfnt_Table(Face, FT_SFNT_MAXP);

    return pMaxp && pMaxp->version == 0x10000;
}

/* Whether a font with TrueType outlines has programs that fit them to the pixels */
static BOOL
IntHasGlyphPrograms(_In_ FT_Face Face)
{
    TT_MaxProfile *pMaxp = FT_Get_Sfnt_Table(Face, FT_SFNT_MAXP);
    FT_ULong Length = 0;

    if (pMaxp && pMaxp->maxSizeOfInstructions != 0)
        return TRUE;
    if (FT_Load_Sfnt_Table(Face, FT_MAKE_TAG('f', 'p', 'g', 'm'), 0, NULL, &Length) == FT_Err_Ok && Length != 0)
        return TRUE;
    Length = 0;
    return FT_Load_Sfnt_Table(Face, FT_MAKE_TAG('p', 'r', 'e', 'p'), 0, NULL, &Length) == FT_Err_Ok && Length != 0;
}

/* Emulated bold is the glyph of a smaller font made wider: the em is one pixel smaller above 50 pixels, two above 100 and
 * so on, the glyph wider by as many pixels and one. In a font made of bitmaps it is one pixel wider at any size, and so it
 * is in a font without glyph programs, but not with the widths of CLEARTYPE_NATURAL_QUALITY. */
#define EMUBOLD_EM_STEP 50

static INT
IntGetEmuBoldShrink(
    _In_ FT_Face Face,
    _In_ BOOL bNatural)
{
    INT Shrink = FT_IS_SCALABLE(Face) ? ((INT)Face->size->metrics.y_ppem - 1) / EMUBOLD_EM_STEP : 0;

    return (Shrink != 0 && !bNatural && !IntHasGlyphPrograms(Face)) ? 0 : Shrink;
}

/* Whether the widths of a font are the exact ones at every quality. A font that has bitmaps too has the widths of those */
static BOOL
IntHasExactWidths(_In_ FT_Face Face)
{
    return FT_IS_SCALABLE(Face) && !FT_HAS_FIXED_SIZES(Face) &&
           IntHasTrueTypeOutlines(Face) && !IntHasGlyphPrograms(Face);
}

/* A stroke that lies between the centres of the pixels keeps a line of them. In a font without glyph programs nothing asks
 * for that, and FreeType leaves such a stroke out. */
static VOID
IntKeepThinStrokes(_Inout_ FT_GlyphSlot Glyph)
{
    if (Glyph->format == FT_GLYPH_FORMAT_OUTLINE)
        Glyph->outline.flags &= ~FT_OUTLINE_IGNORE_DROPOUTS;
}

/* Whether the units of the DC are pixels: no scale, no turn. Moving does not matter */
static BOOL
IntIsDcInPixels(_In_ PDC dc)
{
    FT_Matrix mat;

    IntMatrixFromMx(&mat, DC_pmxWorldToDevice(dc));
    return memcmp(&mat, &identityMat, sizeof(identityMat)) == 0;
}

static INT
IntGetNaturalWidthMode(
    _In_ PDC dc,
    _In_ PFONTGDI FontGDI,
    _In_ LOGFONTW *plf)
{
    /* The bitmap of a memory DC stays while the DC is locked. There is none before the first one is selected: that is
     * the default bitmap, with 1 bit per pixel. */
    PSURFACE psurf = dc->dclevel.pSurface;

    if (plf->lfQuality != CLEARTYPE_NATURAL_QUALITY || !FT_IS_SCALABLE(FontGDI->SharedFace->Face) ||
        plf->lfWidth != 0 || plf->lfEscapement != 0 || plf->lfOrientation != 0 ||
        dc->dctype == DCTYPE_INFO ||
        (dc->dctype == DCTYPE_MEMORY && (!psurf || BitsPerFormat(psurf->SurfObj.iBitmapFormat) < 16)))
    {
        if (plf->lfWidth == 0 && plf->lfEscapement == plf->lfOrientation && plf->lfEscapement % 900 == 0 &&
            !EMUBOLD_NEEDED(FontGDI->OriginalWeight, plf->lfWeight) &&
            IntIsDcInPixels(dc) && IntHasExactWidths(FontGDI->SharedFace->Face))
        {
            return NATURAL_WIDTH_NO_PROGRAMS;
        }
        return NATURAL_WIDTH_NONE;
    }

    if (!EMUBOLD_NEEDED(FontGDI->OriginalWeight, plf->lfWeight))
        return NATURAL_WIDTH_PLAIN;
    return (IntIsDcInPixels(dc) && IntHasTrueTypeOutlines(FontGDI->SharedFace->Face)) ?
           NATURAL_WIDTH_EMU_BOLD_IN_PIXELS : NATURAL_WIDTH_EMU_BOLD;
}

/* The natural advance (26.6) of the glyph that the last FT_Load_Glyph loaded with FT_LOAD_LINEAR_DESIGN: the exact
 * one is rounded to 1/64 pixel, that to 1/16 pixel, and that to a whole pixel, halves up each time. In a font with
 * CFF outlines the exact one is rounded to a whole pixel at once. For NATURAL_WIDTH_NO_PROGRAMS it is rounded to 1/64
 * pixel and that to a whole pixel. */
static FT_Pos
IntGetNaturalAdvance(
    _In_ FT_Face Face,
    _In_ INT NaturalWidth)
{
    TT_MaxProfile *pMaxp;
    LONGLONG Advance;
    FT_Long Em;

    ASSERT_FREETYPE_LOCK_HELD();

    if (Face->units_per_EM == 0)
        return 0;

    /* From the design units, as the scale of the face is rounded itself */
    Em = FT_MulFix(Face->units_per_EM, Face->size->metrics.x_scale);
    /* IntGetEmuBoldShrink is a small part of the em, which stays positive */
    if (NaturalWidth == NATURAL_WIDTH_EMU_BOLD_IN_PIXELS)
        Em -= IntGetEmuBoldShrink(Face, TRUE) * 64;
    Advance = (LONGLONG)Face->glyph->linearHoriAdvance * Em;

    /* A font with CFF outlines has a table 'maxp' of version 0.5 */
    pMaxp = FT_Get_Sfnt_Table(Face, FT_SFNT_MAXP);
    if (pMaxp && pMaxp->version == 0x5000)
    {
        Advance = (Advance + 32 * Face->units_per_EM) / (64 * Face->units_per_EM);
    }
    else if (NaturalWidth == NATURAL_WIDTH_NO_PROGRAMS)
    {
        Advance = (Advance + Face->units_per_EM / 2) / Face->units_per_EM;
        Advance = (Advance + 32) >> 6;
    }
    else
    {
        Advance = (Advance + Face->units_per_EM / 2) / Face->units_per_EM;
        Advance = (Advance + 2) >> 2;
        Advance = (Advance + 8) >> 4;
    }

    /* A glyph without a width, such as a combining mark, stays without one */
    if ((NaturalWidth == NATURAL_WIDTH_EMU_BOLD || NaturalWidth == NATURAL_WIDTH_EMU_BOLD_IN_PIXELS) && Advance != 0)
        Advance++;

    /* The advance comes from a font file that a program can supply. FreeType makes no glyph of a wider one. */
    Advance = max(min(Advance, 0x7FFF), -0x7FFF);
    return (FT_Pos)Advance * 64;
}

NTSTATUS FASTCALL
TextIntCreateFontIndirect(CONST LPLOGFONTW lf, HFONT *NewFont)
{
    PLFONT plfont;
    LOGFONTW *plf;

    ASSERT(lf);
    plfont = LFONT_AllocFontWithHandle();
    if (!plfont)
    {
        return STATUS_NO_MEMORY;
    }

    ExInitializePushLock(&plfont->lock);
    *NewFont = plfont->BaseObject.hHmgr;
    plf = &plfont->logfont.elfEnumLogfontEx.elfLogFont;
    RtlCopyMemory(plf, lf, sizeof(LOGFONTW));
    if (lf->lfEscapement != lf->lfOrientation)
    {
        /* This should really depend on whether GM_ADVANCED is set */
        plf->lfOrientation = plf->lfEscapement;
    }
    LFONT_UnlockFont(plfont);

    return STATUS_SUCCESS;
}

/*************************************************************************
 * TranslateCharsetInfo
 *
 * Fills a CHARSETINFO structure for a character set, code page, or
 * font. This allows making the correspondance between different labelings
 * (character set, Windows, ANSI, and OEM codepages, and Unicode ranges)
 * of the same encoding.
 *
 * Only one codepage will be set in Cs->fs. If TCI_SRCFONTSIG is used,
 * only one codepage should be set in *Src.
 *
 * RETURNS
 *   TRUE on success, FALSE on failure.
 *
 */
static BOOLEAN
IntTranslateCharsetInfo(PDWORD Src, /* [in]
                         if flags == TCI_SRCFONTSIG: pointer to fsCsb of a FONTSIGNATURE
                         if flags == TCI_SRCCHARSET: a character set value
                         if flags == TCI_SRCCODEPAGE: a code page value */
                        LPCHARSETINFO Cs, /* [out] structure to receive charset information */
                        DWORD Flags /* [in] determines interpretation of lpSrc */)
{
    int Index = 0;

    switch (Flags)
    {
    case TCI_SRCFONTSIG:
        while (Index < MAXTCIINDEX && 0 == (*Src >> Index & 0x0001))
        {
            Index++;
        }
        break;
    case TCI_SRCCODEPAGE:
        while (Index < MAXTCIINDEX && *Src != g_FontTci[Index].ciACP)
        {
            Index++;
        }
        break;
    case TCI_SRCCHARSET:
        while (Index < MAXTCIINDEX && *Src != g_FontTci[Index].ciCharset)
        {
            Index++;
        }
        break;
    case TCI_SRCLOCALE:
        UNIMPLEMENTED;
        return FALSE;
    default:
        return FALSE;
    }

    if (Index >= MAXTCIINDEX || DEFAULT_CHARSET == g_FontTci[Index].ciCharset)
    {
        return FALSE;
    }

    RtlCopyMemory(Cs, &g_FontTci[Index], sizeof(CHARSETINFO));

    return TRUE;
}

static BOOL face_has_symbol_charmap(FT_Face ft_face)
{
    int i;

    for(i = 0; i < ft_face->num_charmaps; i++)
    {
        if (ft_face->charmaps[i]->platform_id == TT_PLATFORM_MICROSOFT &&
            ft_face->charmaps[i]->encoding == FT_ENCODING_MS_SYMBOL)
        {
            return TRUE;
        }
    }
    return FALSE;
}

/*
 * The style a realization reports: the face's own weight and italic flag, what the request
 * simulates (bold and italic, decided exactly as the glyph code decides to embolden/oblique),
 * and the request's underline/strike-out. On Windows these belong to the realization (RFONT),
 * not to the face: every LOGFONT realized with a face shares its FONTGDI, so nothing
 * request-specific may be stored there. plf == NULL describes the face itself (enumeration,
 * font matching).
 */
static VOID
IntFillTMStyle(TEXTMETRICW *TM, PFONTGDI FontGDI, const LOGFONTW *plf)
{
    ULONG Emu = EMU_FLAGS(FontGDI, plf);

    /* Measured on Windows 10: a real face reports its own weight (Arial at 500 gives 400, at 800
     * the Bold face's 700); emulated bold reports FW_BOLD; the style bytes are 0 or 0xFF. */
    if (Emu & EMU_BOLD_FLAG)
        TM->tmWeight = FW_BOLD;
    else if (FontGDI->OriginalWeight != FW_DONTCARE)
        TM->tmWeight = FontGDI->OriginalWeight;
    else
        TM->tmWeight = FW_NORMAL;
    TM->tmItalic = (FontGDI->OriginalItalic || (Emu & EMU_ITALIC_FLAG)) ? 0xFF : 0;
    TM->tmUnderlined = (plf && plf->lfUnderline) ? 0xFF : 0;
    TM->tmStruckOut = (plf && plf->lfStrikeOut) ? 0xFF : 0;
}

static void FASTCALL
FillTM(TEXTMETRICW *TM, PFONTGDI FontGDI,
       TT_OS2 *pOS2, TT_HoriHeader *pHori,
       FT_WinFNT_HeaderRec *pFNT, const LOGFONTW *plf)
{
    FT_Fixed XScale, YScale;
    FT_Pos MaxWidth;
    int Ascent, Descent;
    FT_Face Face = FontGDI->SharedFace->Face;

    ASSERT_FREETYPE_LOCK_HELD();

    XScale = Face->size->metrics.x_scale;
    YScale = Face->size->metrics.y_scale;

    if (pFNT)
    {
        TM->tmHeight           = pFNT->pixel_height;
        TM->tmAscent           = pFNT->ascent;
        TM->tmDescent          = TM->tmHeight - TM->tmAscent;
        TM->tmInternalLeading  = pFNT->internal_leading;
        TM->tmExternalLeading  = pFNT->external_leading;
        TM->tmAveCharWidth     = pFNT->avg_width;
        TM->tmMaxCharWidth     = pFNT->max_width;
        TM->tmOverhang         = 0;
        TM->tmDigitizedAspectX = pFNT->horizontal_resolution;
        TM->tmDigitizedAspectY = pFNT->vertical_resolution;
        TM->tmFirstChar        = pFNT->first_char;
        TM->tmLastChar         = pFNT->last_char;
        TM->tmDefaultChar      = pFNT->default_char + pFNT->first_char;
        TM->tmBreakChar        = pFNT->break_char + pFNT->first_char;
        TM->tmPitchAndFamily   = pFNT->pitch_and_family;
        IntFillTMStyle(TM, FontGDI, plf);
        TM->tmCharSet      = FontGDI->CharSet;
        return;
    }

    ASSERT(pOS2);
    if (!pOS2)
        return;

    if ((FT_Short)pOS2->usWinAscent + (FT_Short)pOS2->usWinDescent == 0)
    {
        Ascent = pHori->Ascender;
        Descent = -pHori->Descender;
    }
    else
    {
        Ascent = (FT_Short)pOS2->usWinAscent;
        Descent = (FT_Short)pOS2->usWinDescent;
    }

    TM->tmAscent = FontGDI->tmAscent;
    TM->tmDescent = FontGDI->tmDescent;
    TM->tmHeight = TM->tmAscent + TM->tmDescent;
    TM->tmInternalLeading = FontGDI->tmInternalLeading;

    /* MSDN says:
     *  el = MAX(0, LineGap - ((WinAscent + WinDescent) - (Ascender - Descender)))
     */
    TM->tmExternalLeading = max(0, (FT_MulFix(pHori->Line_Gap
                                    - ((Ascent + Descent)
                                       - (pHori->Ascender - pHori->Descender)),
                                    YScale) + 32) >> 6);
    if (FontGDI->lfWidth != 0)
        TM->tmAveCharWidth = FontGDI->lfWidth;
    else
        TM->tmAveCharWidth = (FT_MulFix(pOS2->xAvgCharWidth, XScale) + 32) >> 6;

    if (TM->tmAveCharWidth == 0)
        TM->tmAveCharWidth = 1;

    /* With TrueType outlines the width of the font's bounding box, otherwise the widest advance (Windows 10). A font can
     * have an empty or an inverted box: then the widest advance too. It is at least one pixel, as window layouts are
     * computed from it. */
    MaxWidth = IntHasTrueTypeOutlines(Face) ? Face->bbox.xMax - Face->bbox.xMin : 0;
    if (MaxWidth <= 0)
        MaxWidth = Face->max_advance_width;
    TM->tmMaxCharWidth = max((FT_MulFix(MaxWidth, XScale) + 32) >> 6, 1);

    /* Emulated bold is one pixel wider (Windows 10: tmAveCharWidth and tmMaxCharWidth + 1) */
    if (EMU_FLAGS(FontGDI, plf) & EMU_BOLD_FLAG)
    {
        TM->tmAveCharWidth++;
        TM->tmMaxCharWidth++;
    }

    IntFillTMStyle(TM, FontGDI, plf);

    TM->tmOverhang = 0;
    TM->tmDigitizedAspectX = 96;
    TM->tmDigitizedAspectY = 96;
    if (face_has_symbol_charmap(Face) ||
        (pOS2->usFirstCharIndex >= 0xf000 && pOS2->usFirstCharIndex < 0xf100))
    {
        USHORT cpOEM, cpAnsi;

        EngGetCurrentCodePage(&cpOEM, &cpAnsi);
        TM->tmFirstChar = 0;
        switch(cpAnsi)
        {
        case 1257: /* Baltic */
            TM->tmLastChar = 0xf8fd;
            break;
        default:
            TM->tmLastChar = 0xf0ff;
        }
        TM->tmBreakChar = 0x20;
        TM->tmDefaultChar = 0x1f;
    }
    else
    {
        TM->tmFirstChar = pOS2->usFirstCharIndex; /* Should be the first char in the cmap */
        TM->tmLastChar = pOS2->usLastCharIndex;   /* Should be min(cmap_last, os2_last) */

        if(pOS2->usFirstCharIndex <= 1)
            TM->tmBreakChar = pOS2->usFirstCharIndex + 2;
        else if (pOS2->usFirstCharIndex > 0xff)
            TM->tmBreakChar = 0x20;
        else
            TM->tmBreakChar = pOS2->usFirstCharIndex;
        TM->tmDefaultChar = TM->tmBreakChar - 1;
    }

    if (!FT_IS_FIXED_WIDTH(Face))
    {
        switch (pOS2->panose[PAN_PROPORTION_INDEX])
        {
            case PAN_PROP_MONOSPACED:
                TM->tmPitchAndFamily = 0;
                break;
            default:
                TM->tmPitchAndFamily = _TMPF_VARIABLE_PITCH;
                break;
        }
    }
    else
    {
        TM->tmPitchAndFamily = 0;
    }

    switch (pOS2->panose[PAN_FAMILYTYPE_INDEX])
    {
    case PAN_FAMILY_SCRIPT:
        TM->tmPitchAndFamily |= FF_SCRIPT;
        break;
    case PAN_FAMILY_DECORATIVE:
        TM->tmPitchAndFamily |= FF_DECORATIVE;
        break;

    case PAN_ANY:
    case PAN_NO_FIT:
    case PAN_FAMILY_TEXT_DISPLAY:
    case PAN_FAMILY_PICTORIAL: /* Symbol fonts get treated as if they were text */
                               /* Which is clearly not what the panose spec says. */
        if (TM->tmPitchAndFamily == 0) /* Fixed */
        {
            TM->tmPitchAndFamily = FF_MODERN;
        }
        else
        {
            switch (pOS2->panose[PAN_SERIFSTYLE_INDEX])
            {
            case PAN_ANY:
            case PAN_NO_FIT:
            default:
                TM->tmPitchAndFamily |= FF_DONTCARE;
                break;

            case PAN_SERIF_COVE:
            case PAN_SERIF_OBTUSE_COVE:
            case PAN_SERIF_SQUARE_COVE:
            case PAN_SERIF_OBTUSE_SQUARE_COVE:
            case PAN_SERIF_SQUARE:
            case PAN_SERIF_THIN:
            case PAN_SERIF_BONE:
            case PAN_SERIF_EXAGGERATED:
            case PAN_SERIF_TRIANGLE:
                TM->tmPitchAndFamily |= FF_ROMAN;
                break;

            case PAN_SERIF_NORMAL_SANS:
            case PAN_SERIF_OBTUSE_SANS:
            case PAN_SERIF_PERP_SANS:
            case PAN_SERIF_FLARED:
            case PAN_SERIF_ROUNDED:
                TM->tmPitchAndFamily |= FF_SWISS;
                break;
            }
        }
        break;
    default:
        TM->tmPitchAndFamily |= FF_DONTCARE;
    }

    if (FT_IS_SCALABLE(Face))
    {
        TM->tmPitchAndFamily |= TMPF_VECTOR;
    }
    if (FT_IS_SFNT(Face))
    {
        TM->tmPitchAndFamily |= TMPF_TRUETYPE;
    }

    TM->tmCharSet = FontGDI->CharSet;
}

static NTSTATUS
IntGetFontLocalizedName(PUNICODE_STRING pNameW, PSHARED_FACE SharedFace,
                        FT_UShort NameID, FT_UShort LangID);

typedef struct FONT_NAMES
{
    UNICODE_STRING FamilyNameW;     /* family name (TT_NAME_ID_FONT_FAMILY) */
    UNICODE_STRING FaceNameW;       /* face name (TT_NAME_ID_FULL_NAME) */
    UNICODE_STRING StyleNameW;      /* style name (TT_NAME_ID_FONT_SUBFAMILY) */
    UNICODE_STRING FullNameW;       /* unique name (TT_NAME_ID_UNIQUE_ID) */
    ULONG OtmSize;                  /* size of OUTLINETEXTMETRICW with extra data */
} FONT_NAMES, *LPFONT_NAMES;

static __inline void FASTCALL
IntInitFontNames(FONT_NAMES *Names, PSHARED_FACE SharedFace)
{
    ULONG OtmSize;

    RtlInitUnicodeString(&Names->FamilyNameW, NULL);
    RtlInitUnicodeString(&Names->FaceNameW, NULL);
    RtlInitUnicodeString(&Names->StyleNameW, NULL);
    RtlInitUnicodeString(&Names->FullNameW, NULL);

    /* family name */
    IntGetFontLocalizedName(&Names->FamilyNameW, SharedFace, TT_NAME_ID_FONT_FAMILY, gusLanguageID);
    /* face name */
    IntGetFontLocalizedName(&Names->FaceNameW, SharedFace, TT_NAME_ID_FULL_NAME, gusLanguageID);
    /* style name */
    IntGetFontLocalizedName(&Names->StyleNameW, SharedFace, TT_NAME_ID_FONT_SUBFAMILY, gusLanguageID);
    /* unique name (full name) */
    IntGetFontLocalizedName(&Names->FullNameW, SharedFace, TT_NAME_ID_UNIQUE_ID, gusLanguageID);

    /* Calculate the size of OUTLINETEXTMETRICW with extra data */
    OtmSize = sizeof(OUTLINETEXTMETRICW) +
              Names->FamilyNameW.Length + sizeof(UNICODE_NULL) +
              Names->FaceNameW.Length + sizeof(UNICODE_NULL) +
              Names->StyleNameW.Length + sizeof(UNICODE_NULL) +
              Names->FullNameW.Length + sizeof(UNICODE_NULL);
    Names->OtmSize = OtmSize;
}

static inline SIZE_T FASTCALL
IntStoreName(_In_ const UNICODE_STRING *pName, _Out_ PBYTE pb)
{
    RtlCopyMemory(pb, pName->Buffer, pName->Length);
    *(WCHAR*)&pb[pName->Length] = UNICODE_NULL;
    return pName->Length + sizeof(UNICODE_NULL);
}

PBYTE FASTCALL
IntStoreFontNames(_In_ const FONT_NAMES *Names, _Out_ OUTLINETEXTMETRICW *Otm)
{
    PBYTE pb = (PBYTE)Otm + sizeof(OUTLINETEXTMETRICW);

    /* family name */
    Otm->otmpFamilyName = (LPSTR)(pb - (BYTE*) Otm);
    pb += IntStoreName(&Names->FamilyNameW, pb);

    /* face name */
    Otm->otmpFaceName = (LPSTR)(pb - (BYTE*) Otm);
    pb += IntStoreName(&Names->FaceNameW, pb);

    /* style name */
    Otm->otmpStyleName = (LPSTR)(pb - (BYTE*) Otm);
    pb += IntStoreName(&Names->StyleNameW, pb);

    /* unique name (full name) */
    Otm->otmpFullName = (LPSTR)(pb - (BYTE*) Otm);
    pb += IntStoreName(&Names->FullNameW, pb);

    return pb;
}

static __inline void FASTCALL
IntFreeFontNames(FONT_NAMES *Names)
{
    RtlFreeUnicodeString(&Names->FamilyNameW);
    RtlFreeUnicodeString(&Names->FaceNameW);
    RtlFreeUnicodeString(&Names->StyleNameW);
    RtlFreeUnicodeString(&Names->FullNameW);
}

/*************************************************************
 * IntGetOutlineTextMetrics
 *
 */
INT FASTCALL
IntGetOutlineTextMetrics(PFONTGDI FontGDI,
                         UINT Size,
                         OUTLINETEXTMETRICW *Otm,
                         BOOL bLocked,
                         const LOGFONTW *plf)
{
    TT_OS2 *pOS2;
    TT_HoriHeader *pHori;
    TT_Postscript *pPost;
    TT_Header *pHead;
    FT_Fixed XScale, YScale;
    FT_WinFNT_HeaderRec WinFNT;
    FT_Error Error;
    BYTE *pb;
    FONT_NAMES FontNames;
    PSHARED_FACE SharedFace = FontGDI->SharedFace;
    PSHARED_FACE_CACHE Cache;
    FT_Face Face = SharedFace->Face;

    if (bLocked)
        ASSERT_FREETYPE_LOCK_HELD();
    else
        ASSERT_FREETYPE_LOCK_NOT_HELD();

    if (PRIMARYLANGID(gusLanguageID) == LANG_ENGLISH)
    {
        Cache = &SharedFace->EnglishUS;
    }
    else
    {
        Cache = &SharedFace->UserLanguage;
    }

    if (Size == 0 && Cache->OutlineRequiredSize > 0)
    {
        ASSERT(Otm == NULL);
        return Cache->OutlineRequiredSize;
    }

    if (!bLocked)
        IntLockFreeType();

    IntInitFontNames(&FontNames, SharedFace);
    Cache->OutlineRequiredSize = FontNames.OtmSize;

    if (Size == 0)
    {
        ASSERT(Otm == NULL);
        IntFreeFontNames(&FontNames);
        if (!bLocked)
            IntUnLockFreeType();
        return Cache->OutlineRequiredSize;
    }

    ASSERT(Otm != NULL);

    if (Size < Cache->OutlineRequiredSize)
    {
        DPRINT1("Size %u < OutlineRequiredSize %u\n", Size,
                Cache->OutlineRequiredSize);
        IntFreeFontNames(&FontNames);
        if (!bLocked)
            IntUnLockFreeType();
        return 0;   /* failure */
    }

    XScale = Face->size->metrics.x_scale;
    YScale = Face->size->metrics.y_scale;

    pOS2 = FT_Get_Sfnt_Table(Face, FT_SFNT_OS2);
    pHori = FT_Get_Sfnt_Table(Face, FT_SFNT_HHEA);
    pPost = FT_Get_Sfnt_Table(Face, FT_SFNT_POST); /* We can live with this failing */
    pHead = FT_Get_Sfnt_Table(Face, FT_SFNT_HEAD); /* and with this */
    Error = FT_Get_WinFNT_Header(Face, &WinFNT);

    if (pOS2 == NULL && Error)
    {
        if (!bLocked)
            IntUnLockFreeType();
        DPRINT1("Can't find OS/2 table - not TT font?\n");
        IntFreeFontNames(&FontNames);
        return 0;
    }

    if (pHori == NULL && Error)
    {
        if (!bLocked)
            IntUnLockFreeType();
        DPRINT1("Can't find HHEA table - not TT font?\n");
        IntFreeFontNames(&FontNames);
        return 0;
    }

    Otm->otmSize = Cache->OutlineRequiredSize;

    FillTM(&Otm->otmTextMetrics, FontGDI, pOS2, pHori, (Error ? NULL : &WinFNT), plf);

    if (!pOS2)
        goto skip_os2;

    Otm->otmFiller = 0;
    RtlCopyMemory(&Otm->otmPanoseNumber, pOS2->panose, PANOSE_COUNT);
    Otm->otmfsSelection = pOS2->fsSelection;
    {
        /* Windows 10 reports the realization's emulated styles here too (not underline/strike-out) */
        ULONG Emu = EMU_FLAGS(FontGDI, plf);
        if (Emu & EMU_ITALIC_FLAG)
            Otm->otmfsSelection = (Otm->otmfsSelection | 0x1) & ~0x40;
        if (Emu & EMU_BOLD_FLAG)
            Otm->otmfsSelection = (Otm->otmfsSelection | 0x20) & ~0x40;
    }
    Otm->otmfsType = pOS2->fsType;
    Otm->otmsCharSlopeRise = pHori->caret_Slope_Rise;
    Otm->otmsCharSlopeRun = pHori->caret_Slope_Run;
    Otm->otmItalicAngle = 0; /* POST table */
    Otm->otmEMSquare = Face->units_per_EM;

#define SCALE_X(value)  ((FT_MulFix((value), XScale) + 32) >> 6)
#define SCALE_Y(value)  ((FT_MulFix((value), YScale) + 32) >> 6)

    Otm->otmAscent = SCALE_Y(pOS2->sTypoAscender);
    Otm->otmDescent = -SCALE_Y(-pOS2->sTypoDescender); /* below the baseline, a half rounds away from it */
    Otm->otmLineGap = SCALE_Y(pOS2->sTypoLineGap);
    /* With TrueType outlines, Windows 10 answers a half and a quarter of the em, whatever the OS/2 table says */
    if (IntHasTrueTypeOutlines(Face))
    {
        Otm->otmsCapEmHeight = SCALE_Y(Face->units_per_EM / 2);
        Otm->otmsXHeight = SCALE_Y(Face->units_per_EM / 4);
    }
    else
    {
        Otm->otmsCapEmHeight = SCALE_Y(pOS2->sCapHeight);
        Otm->otmsXHeight = SCALE_Y(pOS2->sxHeight);
    }
    Otm->otmrcFontBox.left = SCALE_X(Face->bbox.xMin);
    Otm->otmrcFontBox.right = SCALE_X(Face->bbox.xMax);
    Otm->otmrcFontBox.top = SCALE_Y(Face->bbox.yMax);
    Otm->otmrcFontBox.bottom = SCALE_Y(Face->bbox.yMin);
    Otm->otmMacAscent = Otm->otmTextMetrics.tmAscent;
    Otm->otmMacDescent = -Otm->otmTextMetrics.tmDescent;
    Otm->otmMacLineGap = pHori ? max(SCALE_Y(pHori->Line_Gap), 0) : 0;
    Otm->otmusMinimumPPEM = pHead ? pHead->Lowest_Rec_PPEM : 0;
    Otm->otmptSubscriptSize.x = SCALE_X(pOS2->ySubscriptXSize);
    Otm->otmptSubscriptSize.y = SCALE_Y(pOS2->ySubscriptYSize);
    Otm->otmptSubscriptOffset.x = SCALE_X(pOS2->ySubscriptXOffset);
    Otm->otmptSubscriptOffset.y = SCALE_Y(pOS2->ySubscriptYOffset);
    Otm->otmptSuperscriptSize.x = SCALE_X(pOS2->ySuperscriptXSize);
    Otm->otmptSuperscriptSize.y = SCALE_Y(pOS2->ySuperscriptYSize);
    Otm->otmptSuperscriptOffset.x = SCALE_X(pOS2->ySuperscriptXOffset);
    Otm->otmptSuperscriptOffset.y = SCALE_Y(pOS2->ySuperscriptYOffset);
    Otm->otmsStrikeoutSize = SCALE_Y(pOS2->yStrikeoutSize);
    Otm->otmsStrikeoutPosition = SCALE_Y(pOS2->yStrikeoutPosition);

    if (!pPost)
    {
        Otm->otmsUnderscoreSize = 0;
        Otm->otmsUnderscorePosition = 0;
    }
    else
    {
        Otm->otmsUnderscoreSize = SCALE_Y(pPost->underlineThickness);
        Otm->otmsUnderscorePosition = SCALE_Y(pPost->underlinePosition);
    }

#undef SCALE_X
#undef SCALE_Y

skip_os2:
    if (!bLocked)
        IntUnLockFreeType();

    pb = IntStoreFontNames(&FontNames, Otm);
    ASSERT(pb - (BYTE*)Otm == Cache->OutlineRequiredSize);

    IntFreeFontNames(&FontNames);

    return Cache->OutlineRequiredSize;
}

static NTSTATUS
IntGetFontLocalizedName(PUNICODE_STRING pNameW, PSHARED_FACE SharedFace,
                        FT_UShort NameID, FT_UShort LangID)
{
    FT_SfntName Name;
    INT i, Count, BestIndex, Score, BestScore;
    FT_Error Error;
    NTSTATUS Status = STATUS_NOT_FOUND;
    ANSI_STRING AnsiName;
    PSHARED_FACE_CACHE Cache;
    FT_Face Face = SharedFace->Face;

    RtlFreeUnicodeString(pNameW);

    /* select cache */
    if (PRIMARYLANGID(LangID) == LANG_ENGLISH)
        Cache = &SharedFace->EnglishUS;
    else
        Cache = &SharedFace->UserLanguage;

    /* use cache if available */
    if (NameID == TT_NAME_ID_FONT_FAMILY && Cache->FontFamily.Buffer)
        return IntDuplicateUnicodeString(&Cache->FontFamily, pNameW);
    if (NameID == TT_NAME_ID_FULL_NAME && Cache->FullName.Buffer)
        return IntDuplicateUnicodeString(&Cache->FullName, pNameW);
    if (NameID == TT_NAME_ID_FONT_SUBFAMILY && Cache->StyleName.Buffer)
        return IntDuplicateUnicodeString(&Cache->StyleName, pNameW);
    if (NameID == TT_NAME_ID_UNIQUE_ID && Cache->UniqueName.Buffer)
        return IntDuplicateUnicodeString(&Cache->UniqueName, pNameW);

    BestIndex = -1;
    BestScore = 0;

    Count = FT_Get_Sfnt_Name_Count(Face);
    for (i = 0; i < Count; ++i)
    {
        Error = FT_Get_Sfnt_Name(Face, i, &Name);
        if (Error)
            continue;   /* failure */

        if (Name.name_id != NameID)
            continue;   /* mismatched */

        if (Name.platform_id != TT_PLATFORM_MICROSOFT ||
            (Name.encoding_id != TT_MS_ID_UNICODE_CS &&
             Name.encoding_id != TT_MS_ID_SYMBOL_CS))
        {
            continue;   /* not Microsoft Unicode name */
        }

        if (Name.string == NULL || Name.string_len == 0 ||
            (Name.string[0] == 0 && Name.string[1] == 0))
        {
            continue;   /* invalid string */
        }

        if (Name.language_id == LangID)
        {
            Score = 30;
            BestIndex = i;
            break;      /* best match */
        }
        else if (PRIMARYLANGID(Name.language_id) == PRIMARYLANGID(LangID))
        {
            Score = 20;
        }
        else if (PRIMARYLANGID(Name.language_id) == LANG_ENGLISH)
        {
            Score = 10;
        }
        else
        {
            Score = 0;
        }

        if (Score > BestScore)
        {
            BestScore = Score;
            BestIndex = i;
        }
    }

    if (BestIndex >= 0)
    {
        /* store the best name */
        Error = (Score == 30) ? 0 : FT_Get_Sfnt_Name(Face, BestIndex, &Name);
        if (!Error)
        {
            /* NOTE: Name.string is not null-terminated */
            UNICODE_STRING Tmp;
            Tmp.Buffer = (PWCH)Name.string;
            Tmp.Length = Tmp.MaximumLength = Name.string_len;

            pNameW->Length = 0;
            pNameW->MaximumLength = Name.string_len + sizeof(WCHAR);
            pNameW->Buffer = ExAllocatePoolWithTag(PagedPool, pNameW->MaximumLength, TAG_USTR);

            if (pNameW->Buffer)
            {
                Status = RtlAppendUnicodeStringToString(pNameW, &Tmp);
                if (Status == STATUS_SUCCESS)
                {
                    /* Convert UTF-16 big endian to little endian */
                    IntSwapEndian(pNameW->Buffer, pNameW->Length);
                }
            }
            else
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
            }
        }
    }

    if (!NT_SUCCESS(Status))
    {
        /* defaulted */
        if (NameID == TT_NAME_ID_FONT_SUBFAMILY)
        {
            RtlInitAnsiString(&AnsiName, Face->style_name);
            Status = RtlAnsiStringToUnicodeString(pNameW, &AnsiName, TRUE);
        }
        else
        {
            RtlInitAnsiString(&AnsiName, Face->family_name);
            Status = RtlAnsiStringToUnicodeString(pNameW, &AnsiName, TRUE);
        }
    }

    if (NT_SUCCESS(Status))
    {
        /* make cache */
        if (NameID == TT_NAME_ID_FONT_FAMILY)
        {
            ASSERT_FREETYPE_LOCK_HELD();
            if (!Cache->FontFamily.Buffer)
                IntDuplicateUnicodeString(pNameW, &Cache->FontFamily);
        }
        else if (NameID == TT_NAME_ID_FULL_NAME)
        {
            ASSERT_FREETYPE_LOCK_HELD();
            if (!Cache->FullName.Buffer)
                IntDuplicateUnicodeString(pNameW, &Cache->FullName);
        }
        else if (NameID == TT_NAME_ID_FONT_SUBFAMILY)
        {
            ASSERT_FREETYPE_LOCK_HELD();
            if (!Cache->StyleName.Buffer)
                IntDuplicateUnicodeString(pNameW, &Cache->StyleName);
        }
        else if (NameID == TT_NAME_ID_UNIQUE_ID)
        {
            ASSERT_FREETYPE_LOCK_HELD();
            if (!Cache->UniqueName.Buffer)
                IntDuplicateUnicodeString(pNameW, &Cache->UniqueName);
        }
    }

    return Status;
}

static FT_Error
IntRequestFontSize(
    _Inout_ PFONTGDI FontGDI,
    _In_ LONG lfWidth,
    _In_ LONG lfHeight);

/*
 * The outline text metrics of a face for its enumeration entry. A scalable face is measured at an em height of
 * 32 pixels, whatever size it was last used at. The face stays at that size: every user of a face requests its own
 * size under the FreeType lock before it reads glyphs or metrics. The size fields of the font are set back.
 * The metrics depend only on the font and the name language, so the first measurement is kept with the font and
 * copied for every later entry; it is freed when the font is removed or freed.
 * The caller holds the FreeType lock.
 */
static UINT
IntGetEnumOutlineTextMetricsSize(PFONTGDI FontGDI)
{
    ASSERT_FREETYPE_LOCK_HELD();
    if (FontGDI->EnumOtm && FontGDI->EnumOtmEnglish == (PRIMARYLANGID(gusLanguageID) == LANG_ENGLISH))
        return FontGDI->EnumOtmSize;
    return IntGetOutlineTextMetrics(FontGDI, 0, NULL, TRUE, NULL);
}

static UINT
IntGetOutlineTextMetricsAtEnumSize(PFONTGDI FontGDI, UINT Size, OUTLINETEXTMETRICW *Otm)
{
    FT_Face Face = FontGDI->SharedFace->Face;
    LONG tmHeight, tmAscent, tmDescent, tmInternalLeading, lfHeight, lfWidth, Magic;
    BOOL English = (PRIMARYLANGID(gusLanguageID) == LANG_ENGLISH);
    UINT Ret;

    ASSERT_FREETYPE_LOCK_HELD();
    if (!FT_IS_SCALABLE(Face))
        return IntGetOutlineTextMetrics(FontGDI, Size, Otm, TRUE, NULL);

    if (FontGDI->EnumOtm && FontGDI->EnumOtmEnglish == English)
    {
        if (Size < FontGDI->EnumOtmSize)
            return 0;
        RtlCopyMemory(Otm, FontGDI->EnumOtm, FontGDI->EnumOtmSize);
        return FontGDI->EnumOtmSize;
    }
    IntFreeEnumMetrics(FontGDI);

    tmHeight = FontGDI->tmHeight;
    tmAscent = FontGDI->tmAscent;
    tmDescent = FontGDI->tmDescent;
    tmInternalLeading = FontGDI->tmInternalLeading;
    lfHeight = FontGDI->lfHeight;
    lfWidth = FontGDI->lfWidth;
    Magic = FontGDI->Magic;

    if (IntRequestFontSize(FontGDI, 0, -32) != FT_Err_Ok)
        return 0;
    Ret = IntGetOutlineTextMetrics(FontGDI, Size, Otm, TRUE, NULL);

    FontGDI->tmHeight = tmHeight;
    FontGDI->tmAscent = tmAscent;
    FontGDI->tmDescent = tmDescent;
    FontGDI->tmInternalLeading = tmInternalLeading;
    FontGDI->lfHeight = lfHeight;
    FontGDI->lfWidth = lfWidth;
    FontGDI->Magic = Magic;

    /* Kept for the next entries; without memory for it, the next entry measures again */
    if (Ret)
    {
        FontGDI->EnumOtm = ExAllocatePoolWithTag(PagedPool, Ret, GDITAG_TEXT);
        if (FontGDI->EnumOtm)
        {
            RtlCopyMemory(FontGDI->EnumOtm, Otm, Ret);
            FontGDI->EnumOtmSize = Ret;
            FontGDI->EnumOtmEnglish = English;
        }
    }
    return Ret;
}

static void FASTCALL
FontFamilyFillInfo(PFONTFAMILYINFO Info, LPCWSTR FaceName,
                   LPCWSTR FullName, PFONTGDI FontGDI)
{
    ANSI_STRING StyleA;
    UNICODE_STRING StyleW;
    TT_OS2 *pOS2;
    FONTSIGNATURE fs;
    CHARSETINFO CharSetInfo;
    unsigned i, Size;
    OUTLINETEXTMETRICW *Otm;
    LOGFONTW *Lf;
    TEXTMETRICW *TM;
    NEWTEXTMETRICW *Ntm;
    DWORD fs0;
    NTSTATUS status;
    PSHARED_FACE SharedFace = FontGDI->SharedFace;
    FT_Face Face = SharedFace->Face;
    UNICODE_STRING NameW;

    RtlInitUnicodeString(&NameW, NULL);
    RtlZeroMemory(Info, sizeof(FONTFAMILYINFO));
    ASSERT_FREETYPE_LOCK_HELD();
    Size = IntGetEnumOutlineTextMetricsSize(FontGDI);
    if (!Size)
        return;
    Otm = ExAllocatePoolWithTag(PagedPool, Size, GDITAG_TEXT);
    if (!Otm)
        return;
    ASSERT_FREETYPE_LOCK_HELD();
    Size = IntGetOutlineTextMetricsAtEnumSize(FontGDI, Size, Otm);
    if (!Size)
    {
        ExFreePoolWithTag(Otm, GDITAG_TEXT);
        return;
    }

    Lf = &Info->EnumLogFontEx.elfLogFont;
    TM = &Otm->otmTextMetrics;

    /*
     * Enumeration describes the face itself (NULL request above): its own weight and italic
     * flag, never underlined or struck out, however the face was realized before. Windows
     * enumerates the same entries however the fonts were used (GDI+ GdipCreateFontFamilyFromName
     * failed for "Arial" in GraphPad Prism 11 when the last request leaked in here).
     */

    Lf->lfHeight = TM->tmHeight;
    Lf->lfWidth = TM->tmAveCharWidth;
    Lf->lfWeight = TM->tmWeight;
    Lf->lfItalic = TM->tmItalic;
    Lf->lfPitchAndFamily = (TM->tmPitchAndFamily & 0xf1) + 1;
    Lf->lfCharSet = TM->tmCharSet;
    Lf->lfOutPrecision = OUT_OUTLINE_PRECIS;
    Lf->lfClipPrecision = CLIP_DEFAULT_PRECIS;
    Lf->lfQuality = PROOF_QUALITY;

    Ntm = &Info->NewTextMetricEx.ntmTm;
    Ntm->tmHeight = TM->tmHeight;
    Ntm->tmAscent = TM->tmAscent;
    Ntm->tmDescent = TM->tmDescent;
    Ntm->tmInternalLeading = TM->tmInternalLeading;
    Ntm->tmExternalLeading = TM->tmExternalLeading;
    Ntm->tmAveCharWidth = TM->tmAveCharWidth;
    Ntm->tmMaxCharWidth = TM->tmMaxCharWidth;
    Ntm->tmWeight = TM->tmWeight;
    Ntm->tmOverhang = TM->tmOverhang;
    Ntm->tmDigitizedAspectX = TM->tmDigitizedAspectX;
    Ntm->tmDigitizedAspectY = TM->tmDigitizedAspectY;
    Ntm->tmFirstChar = TM->tmFirstChar;
    Ntm->tmLastChar = TM->tmLastChar;
    Ntm->tmDefaultChar = TM->tmDefaultChar;
    Ntm->tmBreakChar = TM->tmBreakChar;
    Ntm->tmItalic = TM->tmItalic;
    Ntm->tmUnderlined = TM->tmUnderlined;
    Ntm->tmStruckOut = TM->tmStruckOut;
    Ntm->tmPitchAndFamily = TM->tmPitchAndFamily;
    Ntm->tmCharSet = TM->tmCharSet;
    Ntm->ntmFlags = TM->tmItalic ? NTM_ITALIC : 0;

    if (550 < TM->tmWeight) Ntm->ntmFlags |= NTM_BOLD;

    if (0 == Ntm->ntmFlags) Ntm->ntmFlags = NTM_REGULAR;

    Info->FontType = (0 != (TM->tmPitchAndFamily & TMPF_TRUETYPE)
                      ? TRUETYPE_FONTTYPE : 0);

    if (0 == (TM->tmPitchAndFamily & TMPF_VECTOR))
        Info->FontType |= RASTER_FONTTYPE;


    /* face name */
    if (!FaceName)
        FaceName = (WCHAR*)((ULONG_PTR)Otm + (ULONG_PTR)Otm->otmpFamilyName);

    RtlStringCbCopyW(Lf->lfFaceName, sizeof(Lf->lfFaceName), FaceName);

    /* full name */
    if (!FullName)
        FullName = (WCHAR*)((ULONG_PTR) Otm + (ULONG_PTR)Otm->otmpFaceName);

    RtlStringCbCopyW(Info->EnumLogFontEx.elfFullName,
                     sizeof(Info->EnumLogFontEx.elfFullName),
                     FullName);

    RtlInitAnsiString(&StyleA, Face->style_name);
    StyleW.Buffer = Info->EnumLogFontEx.elfStyle;
    StyleW.MaximumLength = sizeof(Info->EnumLogFontEx.elfStyle);
    status = RtlAnsiStringToUnicodeString(&StyleW, &StyleA, FALSE);
    if (!NT_SUCCESS(status))
    {
        ExFreePoolWithTag(Otm, GDITAG_TEXT);
        return;
    }
    Info->EnumLogFontEx.elfScript[0] = UNICODE_NULL;

    pOS2 = FT_Get_Sfnt_Table(Face, ft_sfnt_os2);

    if (!pOS2)
    {
        ExFreePoolWithTag(Otm, GDITAG_TEXT);
        return;
    }

    Ntm->ntmSizeEM = Otm->otmEMSquare;
    Ntm->ntmCellHeight = (FT_Short)pOS2->usWinAscent + (FT_Short)pOS2->usWinDescent;
    Ntm->ntmAvgWidth = 0;

    ExFreePoolWithTag(Otm, GDITAG_TEXT);

    fs.fsCsb[0] = pOS2->ulCodePageRange1;
    fs.fsCsb[1] = pOS2->ulCodePageRange2;
    fs.fsUsb[0] = pOS2->ulUnicodeRange1;
    fs.fsUsb[1] = pOS2->ulUnicodeRange2;
    fs.fsUsb[2] = pOS2->ulUnicodeRange3;
    fs.fsUsb[3] = pOS2->ulUnicodeRange4;

    if (0 == pOS2->version)
    {
        FT_UInt Dummy;

        if (FT_Get_First_Char(Face, &Dummy) < 0x100)
            fs.fsCsb[0] |= FS_LATIN1;
        else
            fs.fsCsb[0] |= FS_SYMBOL;
    }

    if (fs.fsCsb[0] == 0)
    {
        /* Let's see if we can find any interesting cmaps */
        for (i = 0; i < (UINT)Face->num_charmaps; i++)
        {
            switch (Face->charmaps[i]->encoding)
            {
            case FT_ENCODING_UNICODE:
            case FT_ENCODING_APPLE_ROMAN:
                fs.fsCsb[0] |= FS_LATIN1;
                break;
            case FT_ENCODING_MS_SYMBOL:
                fs.fsCsb[0] |= FS_SYMBOL;
                break;
            default:
                break;
            }
        }
    }

    for (i = 0; i < MAXTCIINDEX; i++)
    {
        fs0 = 1L << i;
        if (fs.fsCsb[0] & fs0)
        {
            if (!IntTranslateCharsetInfo(&fs0, &CharSetInfo, TCI_SRCFONTSIG))
            {
                CharSetInfo.ciCharset = DEFAULT_CHARSET;
            }
            if (DEFAULT_CHARSET != CharSetInfo.ciCharset)
            {
                if (g_ElfScripts[i])
                    wcscpy(Info->EnumLogFontEx.elfScript, g_ElfScripts[i]);
                else
                {
                    DPRINT1("Unknown elfscript for bit %u\n", i);
                }
            }
        }
    }
    Info->NewTextMetricEx.ntmFontSig = fs;
}

static BOOLEAN FASTCALL
GetFontFamilyInfoForList(const LOGFONTW *LogFont,
                         PFONTFAMILYINFO Info,
                         LPCWSTR NominalName,
                         LONG *pCount,
                         LONG MaxCount,
                         PLIST_ENTRY Head)
{
    PLIST_ENTRY Entry;
    PFONT_ENTRY CurrentEntry;
    FONTGDI *FontGDI;
    FONTFAMILYINFO InfoEntry;
    LONG Count = *pCount;

    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        CurrentEntry = CONTAINING_RECORD(Entry, FONT_ENTRY, ListEntry);
        FontGDI = CurrentEntry->Font;
        ASSERT(FontGDI);

        if (LogFont->lfCharSet != DEFAULT_CHARSET &&
            LogFont->lfCharSet != FontGDI->CharSet)
        {
            continue;   /* charset mismatch */
        }

        /* get one info entry */
        FontFamilyFillInfo(&InfoEntry, NULL, NULL, FontGDI);

        if (LogFont->lfFaceName[0] != UNICODE_NULL)
        {
            /* check name */
            if (_wcsnicmp(LogFont->lfFaceName,
                          InfoEntry.EnumLogFontEx.elfLogFont.lfFaceName,
                          RTL_NUMBER_OF(LogFont->lfFaceName) - 1) != 0 &&
                _wcsnicmp(LogFont->lfFaceName,
                          InfoEntry.EnumLogFontEx.elfFullName,
                          RTL_NUMBER_OF(LogFont->lfFaceName) - 1) != 0)
            {
                continue;
            }
        }

        if (NominalName)
        {
            /* store the nominal name */
            RtlStringCbCopyW(InfoEntry.EnumLogFontEx.elfLogFont.lfFaceName,
                             sizeof(InfoEntry.EnumLogFontEx.elfLogFont.lfFaceName),
                             NominalName);
        }

        /* store one entry to Info */
        if (0 <= Count && Count < MaxCount)
        {
            RtlCopyMemory(&Info[Count], &InfoEntry, sizeof(InfoEntry));
        }
        Count++;
    }

    *pCount = Count;

    return TRUE;
}

/* Legacy aliases a full enumeration leaves out on Windows: they only exist for lookups by name. The other
 * substitutes (the metric substitutes for Segoe UI, Calibri, Cambria, the East Asian names ...) are listed. */
static const PCWSTR g_HiddenFromFullEnum[] =
{
    L"Helv", L"Helvetica", L"MS Shell Dlg", L"MS Shell Dlg 2", L"Times", L"Tms Rmn"
};

static BOOL
IsHiddenFromFullEnum(_In_ PCUNICODE_STRING pName)
{
    UINT i;
    for (i = 0; i < RTL_NUMBER_OF(g_HiddenFromFullEnum); ++i)
    {
        if (_wcsicmp(pName->Buffer, g_HiddenFromFullEnum[i]) == 0)
            return TRUE;
    }
    return FALSE;
}

static BOOLEAN FASTCALL
GetFontFamilyInfoForSubstitutes(const LOGFONTW *LogFont,
                                PFONTFAMILYINFO Info,
                                LONG *pCount,
                                LONG MaxCount)
{
    PLIST_ENTRY pEntry, pHead = &g_FontSubstListHead;
    PFONTSUBST_ENTRY pCurrentEntry;
    PUNICODE_STRING pFromW, pToW;
    LOGFONTW lf = *LogFont;
    PPROCESSINFO Win32Process = PsGetCurrentProcessWin32Process();

    for (pEntry = pHead->Flink; pEntry != pHead; pEntry = pEntry->Flink)
    {
        pCurrentEntry = CONTAINING_RECORD(pEntry, FONTSUBST_ENTRY, ListEntry);

        pFromW = &pCurrentEntry->FontNames[FONTSUBST_FROM];
        if (LogFont->lfFaceName[0] != UNICODE_NULL)
        {
            /* check name */
            if (_wcsicmp(LogFont->lfFaceName, pFromW->Buffer) != 0)
                continue;   /* mismatch */
        }
        else if (IsHiddenFromFullEnum(pFromW))
        {
            continue;   /* a full enumeration does not list it */
        }

        pToW = &pCurrentEntry->FontNames[FONTSUBST_TO];
        if (RtlEqualUnicodeString(pFromW, pToW, TRUE) &&
            pCurrentEntry->CharSets[FONTSUBST_FROM] ==
            pCurrentEntry->CharSets[FONTSUBST_TO])
        {
            /* identical mapping */
            continue;
        }

        /* substitute and get the real name */
        IntUnicodeStringToBuffer(lf.lfFaceName, sizeof(lf.lfFaceName), pFromW);
        SubstituteFontRecurse(&lf);
        if (LogFont->lfCharSet != DEFAULT_CHARSET && LogFont->lfCharSet != lf.lfCharSet)
            continue;

        /* search in global fonts */
        IntLockFreeType();
        GetFontFamilyInfoForList(&lf, Info, pFromW->Buffer, pCount, MaxCount, &g_FontListHead);

        /* search in private fonts */
        IntLockProcessPrivateFonts(Win32Process);
        GetFontFamilyInfoForList(&lf, Info, pFromW->Buffer, pCount, MaxCount,
                                 &Win32Process->PrivateFontListHead);
        IntUnLockProcessPrivateFonts(Win32Process);
        IntUnLockFreeType();

        if (LogFont->lfFaceName[0] != UNICODE_NULL)
        {
            /* it's already matched to the exact name and charset if the name
               was specified at here, then so don't scan more for another name */
            break;
        }
    }

    return TRUE;
}

BOOL FASTCALL
ftGdiGetRasterizerCaps(LPRASTERIZER_STATUS lprs)
{
    if ( lprs )
    {
        lprs->nSize = sizeof(RASTERIZER_STATUS);
        lprs->wFlags = TT_AVAILABLE | TT_ENABLED;
        lprs->nLanguageID = gusLanguageID;
        return TRUE;
    }
    EngSetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

static DWORD
IntGetHash(IN LPCVOID pv, IN DWORD cdw)
{
    DWORD dwHash = cdw;
    const DWORD *pdw = pv;

    while (cdw-- > 0)
    {
        dwHash *= 3;
        dwHash ^= *pdw++;
    }

    return dwHash;
}

static FT_BitmapGlyph
IntFindGlyphCache(IN const FONT_CACHE_ENTRY *pCache)
{
    PFONT_CACHE_ENTRY FontEntry;
    DWORD dwHash = pCache->dwHash;

    ASSERT_FREETYPE_LOCK_HELD();

    for (FontEntry = g_FontCacheBuckets[FONT_CACHE_BUCKET(dwHash)]; FontEntry != NULL;
         FontEntry = FontEntry->HashNext)
    {
        if (FontEntry->dwHash == dwHash &&
            FontEntry->Hashed.GlyphIndex == pCache->Hashed.GlyphIndex &&
            FontEntry->Hashed.Face == pCache->Hashed.Face &&
            FontEntry->Hashed.lfHeight == pCache->Hashed.lfHeight &&
            FontEntry->Hashed.lfWidth == pCache->Hashed.lfWidth &&
            FontEntry->Hashed.AspectValue == pCache->Hashed.AspectValue &&
            memcmp(&FontEntry->Hashed.matTransform, &pCache->Hashed.matTransform,
                   sizeof(FT_Matrix)) == 0)
        {
            break;
        }
    }

    if (FontEntry == NULL)
    {
        return NULL;
    }

    /* Most recently used first, so that the entry dropped when the cache is full is the least recently used */
    RemoveEntryList(&FontEntry->ListEntry);
    InsertHeadList(&g_FontCacheListHead, &FontEntry->ListEntry);
    return FontEntry->BitmapGlyph;
}

/* Windows 7 grayscale smoothing draws visibly lighter than a straight coverage blend: the ink of its glyphs
 * matches coverage ^ 2.15 (fitted over 20 font and size rows, mean deviation 1.2 percent). */
static const BYTE g_GrayCoverageLut[256] =
{
      0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   1,
      1,   1,   1,   1,   1,   1,   1,   1,   2,   2,   2,   2,   2,   2,   3,   3,
      3,   3,   3,   4,   4,   4,   4,   5,   5,   5,   5,   6,   6,   6,   6,   7,
      7,   7,   8,   8,   8,   9,   9,   9,  10,  10,  11,  11,  11,  12,  12,  13,
     13,  13,  14,  14,  15,  15,  16,  16,  17,  17,  18,  18,  19,  19,  20,  21,
     21,  22,  22,  23,  23,  24,  25,  25,  26,  27,  27,  28,  28,  29,  30,  31,
     31,  32,  33,  33,  34,  35,  36,  36,  37,  38,  39,  39,  40,  41,  42,  43,
     43,  44,  45,  46,  47,  48,  49,  50,  50,  51,  52,  53,  54,  55,  56,  57,
     58,  59,  60,  61,  62,  63,  64,  65,  66,  67,  68,  69,  70,  71,  72,  74,
     75,  76,  77,  78,  79,  80,  81,  83,  84,  85,  86,  87,  89,  90,  91,  92,
     94,  95,  96,  97,  99, 100, 101, 103, 104, 105, 107, 108, 109, 111, 112, 114,
    115, 116, 118, 119, 121, 122, 123, 125, 126, 128, 129, 131, 132, 134, 135, 137,
    139, 140, 142, 143, 145, 146, 148, 150, 151, 153, 155, 156, 158, 159, 161, 163,
    165, 166, 168, 170, 171, 173, 175, 177, 178, 180, 182, 184, 186, 187, 189, 191,
    193, 195, 197, 199, 200, 202, 204, 206, 208, 210, 212, 214, 216, 218, 220, 222,
    224, 226, 228, 230, 232, 234, 236, 238, 240, 242, 244, 246, 249, 251, 253, 255,
};

/* *pbOwned tells whether the glyph that comes back is the caller's own, to free with FT_Done_Glyph (a glyph too big for
 * the cache is not kept in it), or the cache's */
static FT_BitmapGlyph
IntGetBitmapGlyphWithCache(
    IN OUT PFONT_CACHE_ENTRY Cache,
    IN FT_GlyphSlot GlyphSlot,
    IN FT_Render_Mode RenderMode,
    OUT PBOOL pbOwned)
{
    FT_Glyph GlyphCopy;
    INT error;
    PFONT_CACHE_ENTRY NewEntry;
    FT_Bitmap AlignedBitmap;
    FT_BitmapGlyph BitmapGlyph;

    ASSERT_FREETYPE_LOCK_HELD();

    *pbOwned = FALSE;

    error = FT_Get_Glyph(GlyphSlot, &GlyphCopy);
    if (error)
    {
        DPRINT1("Failure caching glyph.\n");
        return NULL;
    };

    error = FT_Glyph_To_Bitmap(&GlyphCopy, RenderMode, 0, 1);
    if (error)
    {
        FT_Done_Glyph(GlyphCopy);
        DPRINT1("Failure rendering glyph.\n");
        return NULL;
    };

    NewEntry = ExAllocatePoolWithTag(PagedPool, sizeof(FONT_CACHE_ENTRY), TAG_FONT);
    if (!NewEntry)
    {
        DPRINT1("Alloc failure caching glyph.\n");
        FT_Done_Glyph(GlyphCopy);
        return NULL;
    }

    BitmapGlyph = (FT_BitmapGlyph)GlyphCopy;

    /* An LCD bitmap is already one byte per colour channel, three per pixel; the blitter takes it as is */
    if (BitmapGlyph->bitmap.pixel_mode != FT_PIXEL_MODE_LCD)
    {
        FT_Bitmap_New(&AlignedBitmap);
        if (FT_Bitmap_Convert_ReactOS_Hack(GlyphSlot->library, &BitmapGlyph->bitmap,
                                           &AlignedBitmap, 4, TRUE))
        {
            DPRINT1("Conversion failed\n");
            ExFreePoolWithTag(NewEntry, TAG_FONT);
            FT_Bitmap_Done(GlyphSlot->library, &AlignedBitmap);
            FT_Done_Glyph((FT_Glyph)BitmapGlyph);
            return NULL;
        }

        FT_Bitmap_Done(GlyphSlot->library, &BitmapGlyph->bitmap);
        BitmapGlyph->bitmap = AlignedBitmap;

        if (RenderMode == FT_RENDER_MODE_NORMAL || RenderMode == FT_RENDER_MODE_LIGHT)
        {
            UINT Row, Col;
            for (Row = 0; Row < BitmapGlyph->bitmap.rows; Row++)
            {
                PBYTE Pixels = BitmapGlyph->bitmap.buffer + Row * BitmapGlyph->bitmap.pitch;
                for (Col = 0; Col < BitmapGlyph->bitmap.width; Col++)
                    Pixels[Col] = g_GrayCoverageLut[Pixels[Col]];
            }
        }
    }

    NewEntry->BitmapGlyph = BitmapGlyph;

    /* Too big to keep: the caller draws it and frees it */
    if (IntGlyphCacheEntryBytes(NewEntry) > MAX_FONT_CACHE_ENTRY_BYTES)
    {
        ExFreePoolWithTag(NewEntry, TAG_FONT);
        *pbOwned = TRUE;
        return BitmapGlyph;
    }

    NewEntry->dwHash = Cache->dwHash;
    NewEntry->Hashed = Cache->Hashed;

    InsertHeadList(&g_FontCacheListHead, &NewEntry->ListEntry);
    NewEntry->HashNext = g_FontCacheBuckets[FONT_CACHE_BUCKET(NewEntry->dwHash)];
    g_FontCacheBuckets[FONT_CACHE_BUCKET(NewEntry->dwHash)] = NewEntry;
    g_FontCacheNumEntries++;
    g_FontCacheNumBytes += IntGlyphCacheEntryBytes(NewEntry);

    /* Drop the least recently used glyphs while over a limit; never the new one, which the caller is given */
    while ((g_FontCacheNumEntries > MAX_FONT_CACHE || g_FontCacheNumBytes > MAX_FONT_CACHE_BYTES) &&
           g_FontCacheListHead.Blink != &NewEntry->ListEntry)
    {
        RemoveCachedEntry(CONTAINING_RECORD(g_FontCacheListHead.Blink, FONT_CACHE_ENTRY, ListEntry));
    }

    return BitmapGlyph;
}


static unsigned int get_native_glyph_outline(FT_Outline *outline, unsigned int buflen, char *buf)
{
    TTPOLYGONHEADER *pph;
    TTPOLYCURVE *ppc;
    int needed = 0, point = 0, contour, first_pt;
    unsigned int pph_start, cpfx;
    DWORD type;

    for (contour = 0; contour < outline->n_contours; contour++)
    {
        /* Ignore contours containing one point */
        if (point == outline->contours[contour])
        {
            point++;
            continue;
        }

        pph_start = needed;
        pph = (TTPOLYGONHEADER *)(buf + needed);
        first_pt = point;
        if (buf)
        {
            pph->dwType = TT_POLYGON_TYPE;
            FTVectorToPOINTFX(&outline->points[point], &pph->pfxStart);
        }
        needed += sizeof(*pph);
        point++;
        while (point <= outline->contours[contour])
        {
            ppc = (TTPOLYCURVE *)(buf + needed);
            type = (outline->tags[point] & FT_Curve_Tag_On) ?
                TT_PRIM_LINE : TT_PRIM_QSPLINE;
            cpfx = 0;
            do
            {
                if (buf)
                    FTVectorToPOINTFX(&outline->points[point], &ppc->apfx[cpfx]);
                cpfx++;
                point++;
            } while (point <= outline->contours[contour] &&
                    (outline->tags[point] & FT_Curve_Tag_On) ==
                    (outline->tags[point-1] & FT_Curve_Tag_On));
            /* At the end of a contour Windows adds the start point, but
               only for Beziers */
            if (point > outline->contours[contour] &&
               !(outline->tags[point-1] & FT_Curve_Tag_On))
            {
                if (buf)
                    FTVectorToPOINTFX(&outline->points[first_pt], &ppc->apfx[cpfx]);
                cpfx++;
            }
            else if (point <= outline->contours[contour] &&
                      outline->tags[point] & FT_Curve_Tag_On)
            {
                /* add closing pt for bezier */
                if (buf)
                    FTVectorToPOINTFX(&outline->points[point], &ppc->apfx[cpfx]);
                cpfx++;
                point++;
            }
            if (buf)
            {
                ppc->wType = type;
                ppc->cpfx = cpfx;
            }
            needed += sizeof(*ppc) + (cpfx - 1) * sizeof(POINTFX);
        }
        if (buf)
            pph->cb = needed - pph_start;
    }
    return needed;
}

static unsigned int get_bezier_glyph_outline(FT_Outline *outline, unsigned int buflen, char *buf)
{
    /* Convert the quadratic Beziers to cubic Beziers.
       The parametric eqn for a cubic Bezier is, from PLRM:
       r(t) = at^3 + bt^2 + ct + r0
       with the control points:
       r1 = r0 + c/3
       r2 = r1 + (c + b)/3
       r3 = r0 + c + b + a

       A quadratic Bezier has the form:
       p(t) = (1-t)^2 p0 + 2(1-t)t p1 + t^2 p2

       So equating powers of t leads to:
       r1 = 2/3 p1 + 1/3 p0
       r2 = 2/3 p1 + 1/3 p2
       and of course r0 = p0, r3 = p2
    */
    int contour, point = 0, first_pt;
    TTPOLYGONHEADER *pph;
    TTPOLYCURVE *ppc;
    DWORD pph_start, cpfx, type;
    FT_Vector cubic_control[4];
    unsigned int needed = 0;

    for (contour = 0; contour < outline->n_contours; contour++)
    {
        pph_start = needed;
        pph = (TTPOLYGONHEADER *)(buf + needed);
        first_pt = point;
        if (buf)
        {
            pph->dwType = TT_POLYGON_TYPE;
            FTVectorToPOINTFX(&outline->points[point], &pph->pfxStart);
        }
        needed += sizeof(*pph);
        point++;
        while (point <= outline->contours[contour])
        {
            ppc = (TTPOLYCURVE *)(buf + needed);
            type = (outline->tags[point] & FT_Curve_Tag_On) ?
                TT_PRIM_LINE : TT_PRIM_CSPLINE;
            cpfx = 0;
            do
            {
                if (type == TT_PRIM_LINE)
                {
                    if (buf)
                        FTVectorToPOINTFX(&outline->points[point], &ppc->apfx[cpfx]);
                    cpfx++;
                    point++;
                }
                else
                {
                    /* Unlike QSPLINEs, CSPLINEs always have their endpoint
                       so cpfx = 3n */

                    /* FIXME: Possible optimization in endpoint calculation
                       if there are two consecutive curves */
                    cubic_control[0] = outline->points[point-1];
                    if (!(outline->tags[point-1] & FT_Curve_Tag_On))
                    {
                        cubic_control[0].x += outline->points[point].x + 1;
                        cubic_control[0].y += outline->points[point].y + 1;
                        cubic_control[0].x >>= 1;
                        cubic_control[0].y >>= 1;
                    }
                    if (point+1 > outline->contours[contour])
                        cubic_control[3] = outline->points[first_pt];
                    else
                    {
                        cubic_control[3] = outline->points[point+1];
                        if (!(outline->tags[point+1] & FT_Curve_Tag_On))
                        {
                            cubic_control[3].x += outline->points[point].x + 1;
                            cubic_control[3].y += outline->points[point].y + 1;
                            cubic_control[3].x >>= 1;
                            cubic_control[3].y >>= 1;
                        }
                    }
                    /* r1 = 1/3 p0 + 2/3 p1
                       r2 = 1/3 p2 + 2/3 p1 */
                    cubic_control[1].x = (2 * outline->points[point].x + 1) / 3;
                    cubic_control[1].y = (2 * outline->points[point].y + 1) / 3;
                    cubic_control[2] = cubic_control[1];
                    cubic_control[1].x += (cubic_control[0].x + 1) / 3;
                    cubic_control[1].y += (cubic_control[0].y + 1) / 3;
                    cubic_control[2].x += (cubic_control[3].x + 1) / 3;
                    cubic_control[2].y += (cubic_control[3].y + 1) / 3;
                    if (buf)
                    {
                        FTVectorToPOINTFX(&cubic_control[1], &ppc->apfx[cpfx]);
                        FTVectorToPOINTFX(&cubic_control[2], &ppc->apfx[cpfx+1]);
                        FTVectorToPOINTFX(&cubic_control[3], &ppc->apfx[cpfx+2]);
                    }
                    cpfx += 3;
                    point++;
                }
            } while (point <= outline->contours[contour] &&
                    (outline->tags[point] & FT_Curve_Tag_On) ==
                    (outline->tags[point-1] & FT_Curve_Tag_On));
            /* At the end of a contour Windows adds the start point,
               but only for Beziers and we've already done that.
            */
            if (point <= outline->contours[contour] &&
               outline->tags[point] & FT_Curve_Tag_On)
            {
                /* This is the closing pt of a bezier, but we've already
                   added it, so just inc point and carry on */
                point++;
            }
            if (buf)
            {
                ppc->wType = type;
                ppc->cpfx = cpfx;
            }
            needed += sizeof(*ppc) + (cpfx - 1) * sizeof(POINTFX);
        }
        if (buf)
            pph->cb = needed - pph_start;
    }
    return needed;
}

/* FT_Request_Size, skipped when the request is the one the face had last (see g_SizeRequestCache) */
static FT_Error
IntRequestFaceSize(
    _In_ FT_Face face,
    _In_ FT_Size_Request req)
{
    SIZE_REQUEST_ENTRY *pEntry = &g_SizeRequestCache[SIZE_REQUEST_SLOT(face)];
    FT_Error error;

    ASSERT_FREETYPE_LOCK_HELD();

    if (pEntry->Face == face && pEntry->Size == face->size &&
        pEntry->Request.type == req->type &&
        pEntry->Request.width == req->width &&
        pEntry->Request.height == req->height &&
        pEntry->Request.horiResolution == req->horiResolution &&
        pEntry->Request.vertResolution == req->vertResolution)
    {
        return FT_Err_Ok;
    }

    error = FT_Request_Size(face, req);
    if (error)
    {
        if (pEntry->Face == face)
            pEntry->Face = NULL;
        return error;
    }

    pEntry->Face = face;
    pEntry->Size = face->size;
    pEntry->Request = *req;
    return FT_Err_Ok;
}

static FT_Error
IntRequestFontSizeEx(
    _In_ FT_Face face,
    _In_ LONG lfWidth,
    _In_ LONG lfHeight,
    _Out_opt_ PLONG ptmHeight,
    _Out_opt_ PLONG ptmAscent,
    _Out_opt_ PLONG ptmDescent,
    _Out_opt_ PLONG ptmInternalLeading,
    _Out_opt_ PLONG plfHeight,
    _Out_opt_ PLONG plfWidth)
{
    FT_Error error;
    FT_Size_RequestRec req;
    TT_OS2 *pOS2;
    TT_HoriHeader *pHori;
    FT_WinFNT_HeaderRec WinFNT;
    LONG Ascent, Descent, Sum, EmHeight;
    LONG tmHeight, tmAscent, tmDescent, tmInternalLeading;

    lfWidth = abs(lfWidth);
    if (lfHeight == 0)
    {
        if (lfWidth == 0)
        {
            DPRINT("lfHeight and lfWidth are zero.\n");
            lfHeight = -16;
        }
        else
        {
            lfHeight = lfWidth;
        }
    }

    if (lfHeight == -1)
        lfHeight = -2;

    ASSERT_FREETYPE_LOCK_HELD();
    pOS2 = (TT_OS2 *)FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
    pHori = (TT_HoriHeader *)FT_Get_Sfnt_Table(face, FT_SFNT_HHEA);

    if (!pOS2 || !pHori)
    {
        error = FT_Get_WinFNT_Header(face, &WinFNT);
        if (error)
        {
            ERR("%s: Failed to request font size.\n", face->family_name);
            return error;
        }

        tmHeight = WinFNT.pixel_height;
        tmAscent = WinFNT.ascent;
        if (ptmHeight)
            *ptmHeight = tmHeight;
        if (ptmAscent)
            *ptmAscent = tmAscent;
        if (ptmDescent)
            *ptmDescent = tmHeight - tmAscent;
        if (ptmInternalLeading)
            *ptmInternalLeading = WinFNT.internal_leading;
        if (plfHeight)
            *plfHeight = lfHeight;
        if (plfWidth)
            *plfWidth = lfWidth;
        return FT_Err_Ok;
    }

    /*
     * NOTE: We cast TT_OS2.usWinAscent and TT_OS2.usWinDescent to signed FT_Short.
     * Why? See: https://learn.microsoft.com/en-us/typography/opentype/spec/os2#uswindescent
     *
     * > usWinDescent is "usually" a positive value ...
     *
     * We can read it as "not always". See CORE-14994.
     * See also: https://learn.microsoft.com/en-us/typography/opentype/spec/os2#fsselection
     */
#define FM_SEL_USE_TYPO_METRICS 0x80
    if (lfHeight > 0)
    {
        /* case (A): lfHeight is positive */
        Sum = (FT_Short)pOS2->usWinAscent + (FT_Short)pOS2->usWinDescent;
        if (Sum == 0 || (pOS2->fsSelection & FM_SEL_USE_TYPO_METRICS))
        {
            Ascent = pHori->Ascender;
            Descent = -pHori->Descender;
            Sum = Ascent + Descent;
        }
        else
        {
            Ascent = (FT_Short)pOS2->usWinAscent;
            Descent = (FT_Short)pOS2->usWinDescent;
        }

        tmAscent = FT_MulDiv(lfHeight, Ascent, Sum);
        tmDescent = FT_MulDiv(lfHeight, Descent, Sum);
        tmHeight = tmAscent + tmDescent;
        tmInternalLeading = tmHeight - FT_MulDiv(lfHeight, face->units_per_EM, Sum);
    }
    else if (lfHeight < 0)
    {
        /* case (B): lfHeight is negative */
        if (pOS2->fsSelection & FM_SEL_USE_TYPO_METRICS)
        {
            tmAscent = FT_MulDiv(-lfHeight, pHori->Ascender, face->units_per_EM);
            tmDescent = FT_MulDiv(-lfHeight, -pHori->Descender, face->units_per_EM);
        }
        else
        {
            tmAscent = FT_MulDiv(-lfHeight, (FT_Short)pOS2->usWinAscent, face->units_per_EM);
            tmDescent = FT_MulDiv(-lfHeight, (FT_Short)pOS2->usWinDescent, face->units_per_EM);
        }
        tmHeight = tmAscent + tmDescent;
        tmInternalLeading = tmHeight + lfHeight;
    }
#undef FM_SEL_USE_TYPO_METRICS

    EmHeight = tmHeight - tmInternalLeading;
    EmHeight = max(EmHeight, 1);
    EmHeight = min(EmHeight, USHORT_MAX);

#if 1
    /* I think this is wrong implementation but its test result is better. */
    if (lfWidth != 0)
        req.width = FT_MulDiv(lfWidth, face->units_per_EM, pOS2->xAvgCharWidth) << 6;
#else
    /* I think this is correct implementation but it is mismatching
     * to the other metric functions. The test result is bad. */
    if (lfWidth != 0)
        req.width = (FT_MulDiv(lfWidth, 96 * 5, 72 * 3) << 6); /* ??? FIXME */
#endif
    else
        req.width = 0;

    /* HACK: We do not handle small widths well, so just use zero for these. See CORE-19870. */
    if (lfWidth < 10)
        req.width = 0;

    req.type           = FT_SIZE_REQUEST_TYPE_NOMINAL;
    req.height         = (EmHeight << 6);
    req.horiResolution = 0;
    req.vertResolution = 0;
    error = IntRequestFaceSize(face, &req);
    if (error)
    {
        ERR("%s: Failed to request font size.\n", face->family_name);
        return error;
    }

    if (ptmHeight)
        *ptmHeight = tmHeight;
    if (ptmAscent)
        *ptmAscent = tmAscent;
    if (ptmDescent)
        *ptmDescent = tmDescent;
    if (ptmInternalLeading)
        *ptmInternalLeading = tmInternalLeading;
    if (plfHeight)
        *plfHeight = lfHeight;
    if (plfWidth)
        *plfWidth = lfWidth;
    return FT_Err_Ok;
}

static FT_Error
IntRequestFontSize(
    _Inout_ PFONTGDI FontGDI,
    _In_ LONG lfWidth,
    _In_ LONG lfHeight)
{
    FT_Error Error;
    Error = IntRequestFontSizeEx(FontGDI->SharedFace->Face, lfWidth, lfHeight,
                                 &FontGDI->tmHeight, &FontGDI->tmAscent,
                                 &FontGDI->tmDescent, &FontGDI->tmInternalLeading,
                                 &FontGDI->lfHeight, &FontGDI->lfWidth);
    if (Error == FT_Err_Ok)
        FontGDI->Magic = FONTGDI_MAGIC;
    return Error;
}

BOOL
FASTCALL
TextIntUpdateSize(
    _In_ PTEXTOBJ TextObj,
    _In_ PFONTGDI FontGDI,
    _In_ BOOL bDoLock)
{
    PLOGFONTW plf = &TextObj->logfont.elfEnumLogfontEx.elfLogFont;
    FT_Face face = FontGDI->SharedFace->Face;
    FT_Error error;

    ASSERT(face->charmap);

    if (bDoLock)
        IntLockFreeType();
    else
        ASSERT_FREETYPE_LOCK_HELD();

    error = IntRequestFontSize(FontGDI, plf->lfWidth, plf->lfHeight);

    if (bDoLock)
        IntUnLockFreeType();

    if (error != FT_Err_Ok)
        DPRINT1("Error in setting pixel sizes: %d\n", error);
    return (error == FT_Err_Ok);
}

/* The outline text metrics of the realized font's request: the size is set and the metrics are read
 * under one hold of the FreeType lock. A face is shared by every DC with a font of it, so a size set
 * under an earlier hold can be another thread's by the time it is read. */
INT FASTCALL
TextIntGetOutlineTextMetrics(
    _In_ PTEXTOBJ TextObj,
    _In_ PFONTGDI FontGDI,
    _In_ UINT Size,
    _Out_opt_ OUTLINETEXTMETRICW *Otm,
    _In_opt_ const LOGFONTW *plfStyle)
{
    INT Ret;

    IntLockFreeType();
    if (!TextIntUpdateSize(TextObj, FontGDI, FALSE))
    {
        IntUnLockFreeType();
        return 0;
    }
    Ret = IntGetOutlineTextMetrics(FontGDI, Size, Otm, TRUE, plfStyle);
    IntUnLockFreeType();
    return Ret;
}

static inline FT_UInt FASTCALL
get_glyph_index_symbol(FT_Face ft_face, UINT glyph)
{
    FT_UInt ret;

    if (glyph < 0x100) glyph += 0xf000;
    /* there are a number of old pre-Unicode "broken" TTFs, which
       do have symbols at U+00XX instead of U+f0XX */
    if (!(ret = FT_Get_Char_Index(ft_face, glyph)))
        ret = FT_Get_Char_Index(ft_face, glyph - 0xf000);

    return ret;
}

static inline FT_UInt FASTCALL
get_glyph_index(FT_Face ft_face, UINT glyph)
{
    FT_UInt ret;

    if (face_has_symbol_charmap(ft_face))
    {
        ret = get_glyph_index_symbol(ft_face, glyph);
        if (ret != 0)
            return ret;
    }

    return FT_Get_Char_Index(ft_face, glyph);
}

static inline FT_UInt FASTCALL
get_glyph_index_flagged(FT_Face face, FT_ULong code, BOOL fCodeAsIndex)
{
    return (fCodeAsIndex ? code : get_glyph_index(face, code));
}

/* get_glyph_index through g_CharIndexCache; the FreeType lock is held (the callers load glyphs or set sizes too) */
static FT_UInt FASTCALL
get_glyph_index_cached(FT_Face face, UINT code)
{
    CHAR_INDEX_ENTRY *pEntry = &g_CharIndexCache[CHAR_INDEX_SLOT(face, code)];

    ASSERT_FREETYPE_LOCK_HELD();

    if (pEntry->Face == face && pEntry->Code == code && pEntry->CharMap == face->charmap)
        return pEntry->Index;

    pEntry->Index = get_glyph_index(face, code);
    pEntry->Face = face;
    pEntry->CharMap = face->charmap;
    pEntry->Code = code;
    return pEntry->Index;
}

static inline FT_UInt FASTCALL
get_glyph_index_flagged_cached(FT_Face face, UINT code, BOOL fCodeAsIndex)
{
    return (fCodeAsIndex ? code : get_glyph_index_cached(face, code));
}

static inline VOID
FontLink_Chain_Dump(
    _In_ PFONTLINK_CHAIN pChain)
{
#if 0
    PLIST_ENTRY Entry, Head;
    PFONTLINK pFontLink;
    INT iLink = 0;

    DPRINT1("%.32S, %p, %p\n", pChain->LogFont.lfFaceName, pChain->pBaseTextObj, pChain->pDefFace);

    Head = &pChain->FontLinkList;
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        pFontLink = CONTAINING_RECORD(Entry, FONTLINK, ListEntry);
        DPRINT1("FontLink #%d: %p, %d, %S, %p, %p\n",
                iLink, pFontLink, pFontLink->bIgnore, pFontLink->LogFont.lfFaceName,
                pFontLink->pFontGDI, pFontLink->SharedFace);
        ++iLink;
    }
#endif
}

static BOOL
IntNeedRequestFontSize(PFONTLINK_CHAIN pChain, FT_Face face, PLIST_ENTRY TargetEntry)
{
    PLIST_ENTRY Entry, Head = &pChain->FontLinkList;
    PFONTLINK pFontLink;

    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        pFontLink = CONTAINING_RECORD(Entry, FONTLINK, ListEntry);
        if (!FontLink_PrepareFontInfo(pFontLink))
            continue; // This link is not useful, check the next one

        if (pFontLink->SharedFace->Face == face || Entry == TargetEntry)
            return FALSE;
    }

    return TRUE;
}

/// Search the target glyph and update the current font info.
/// @return The glyph index
static UINT
FontLink_Chain_FindGlyph(
    _Inout_ PFONTLINK_CHAIN pChain,
    _Out_ PFONT_CACHE_ENTRY pCache,
    _Inout_ FT_Face *pFace,
    _In_ UINT code,
    _In_ BOOL fCodeAsIndex)
{
    PFONTLINK pFontLink;
    PLIST_ENTRY Entry, Head;
    UINT index;
    FT_Face face;

    // Try the default font at first
    index = get_glyph_index_flagged_cached(pChain->pDefFace, code, fCodeAsIndex);
    if (index)
    {
        DPRINT("code: 0x%08X, index: 0x%08X, fCodeAsIndex:%d\n", code, index, fCodeAsIndex);
        pCache->Hashed.Face = *pFace = pChain->pDefFace;
        return index; // The glyph is found on the default font
    }

    if (!FontLink_Chain_IsPopulated(pChain)) // The chain is not populated yet
    {
        FontLink_Chain_Populate(pChain);
        FontLink_Chain_Dump(pChain);
    }

    // Now the chain is populated. Looking for the target glyph...
    Head = &pChain->FontLinkList;
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        pFontLink = CONTAINING_RECORD(Entry, FONTLINK, ListEntry);
        if (!FontLink_PrepareFontInfo(pFontLink))
            continue; // This link is not useful, check the next one

        face = pFontLink->SharedFace->Face;
        index = get_glyph_index_cached(face, code);
        if (!index)
            continue; // The glyph does not exist, continue searching

        // The target glyph is found in the chain
        DPRINT("code: 0x%08X, index: 0x%08X\n", code, index);
        pCache->Hashed.Face = *pFace = face;
        if (IntNeedRequestFontSize(pChain, face, Entry))
        {
            IntRequestFontSizeEx(face,
                                 pChain->LogFont.lfWidth,
                                 pChain->LogFont.lfHeight,
                                 NULL, NULL, NULL, NULL, NULL, NULL);
        }
        FT_Set_Transform(face, &pCache->Hashed.matTransform, NULL);
        return index;
    }

    // No target glyph found in the chain: use default glyph
    // The glyph is drawn with the default face (below), so its index is the one of that face: *pFace still
    // holds the face of the previous character, which may be a linked font with other glyph numbers.
    code = s_chFontLinkDefaultChar;
    index = get_glyph_index_cached(pChain->pDefFace, code);
    DPRINT("code: 0x%08X, index: 0x%08X\n", code, index);
    pCache->Hashed.Face = *pFace = pChain->pDefFace;
    return index;
}

/* How the bold of this font is emulated, 0 when it is not. The size of the face has to be the one of the font.
   The width is a whole number of pixels in a DC whose units are pixels, when the font asks for no other width than its
   own and when the text is not turned or by a multiple of 90 degrees. Text of an outline font that is turned by another
   angle, or that the DC scales or turns, is wider by a pixel of the device. Neither holds for a font with CFF outlines. */
static BYTE
IntGetEmuBoldMode(
    _In_ PFONTGDI FontGDI,
    _In_ const LOGFONTW *plf,
    _In_ BOOL bInPixels)
{
    FT_Face Face = FontGDI->SharedFace->Face;

    ASSERT_FREETYPE_LOCK_HELD();

    if (!EMUBOLD_NEEDED(FontGDI->OriginalWeight, plf->lfWeight))
        return 0;

    if (plf->lfWidth != 0 || plf->lfEscapement != plf->lfOrientation ||
        ((!bInPixels || plf->lfEscapement != 0) && !FT_IS_SCALABLE(Face)) ||
        (!bInPixels && plf->lfEscapement != 0) ||
        (FT_IS_SCALABLE(Face) && !IntHasTrueTypeOutlines(Face)))
    {
        return EMUBOLD_OUTLINE;
    }
    return (bInPixels && plf->lfEscapement % 900 == 0) ? EMUBOLD_PIXELS : EMUBOLD_SCALED;
}

/* EMUBOLD_SCALED: the part of the regular advance (16.16) that is left when the em of the face, Scale times as large on
   the device, is made smaller as in IntGetEmuBoldShrink */
static FT_Fixed
IntGetEmuBoldScaledPart(
    _In_ FT_Face Face,
    _In_ FT_Fixed Scale)
{
    FT_Pos Em = FT_MulFix(Face->size->metrics.y_ppem * 64, Scale);
    FT_Pos Shrink = (Em > 0) ? (Em - 1) / 64 / EMUBOLD_EM_STEP : 0;

    return (Shrink > 0 && IntHasGlyphPrograms(Face)) ? FT_DivFix(Em - Shrink * 64, Em) : 0x10000;
}

/* EMUBOLD_SCALED: the advance of a glyph from the regular one, which is transformed already. A glyph without a width,
   such as a combining mark, stays without one. */
static VOID
IntAddEmuBoldScaledAdvance(
    _In_ FT_Face Face,
    _In_ const FT_Matrix *pmatTransform,
    _Inout_ FT_Vector *pAdvance)
{
    FT_Vector Along = { pmatTransform->xx, pmatTransform->yx }, Up = { pmatTransform->xy, pmatTransform->yy };
    FT_Fixed Length = FT_Vector_Length(&Along), Part;

    if ((pAdvance->x == 0 && pAdvance->y == 0) || Length <= 0)
        return;

    Part = IntGetEmuBoldScaledPart(Face, FT_Vector_Length(&Up));
    pAdvance->x = FT_MulFix(pAdvance->x, Part) + FT_MulDiv(64, Along.x, Length);
    pAdvance->y = FT_MulFix(pAdvance->y, Part) + FT_MulDiv(64, Along.y, Length);
}

/* By how much a DC scales text along the line and across it. FALSE when the extents do not follow the DC: in the
   compatible graphics mode with two different factors. */
static BOOL
IntGetTextScale(
    _In_ PDC dc,
    _Out_ FT_Fixed *pAlong,
    _Out_ FT_Fixed *pAcross)
{
    FT_Matrix mat;

    IntMatrixFromMx(&mat, DC_pmxWorldToDevice(dc));
    if (dc->pdcattr->iGraphicsMode == GM_ADVANCED)
    {
        FT_Vector Along = { mat.xx, mat.yx }, Up = { mat.xy, mat.yy };

        *pAlong = FT_Vector_Length(&Along);
        *pAcross = FT_Vector_Length(&Up);
    }
    else
    {
        *pAlong = labs(max(mat.xx, -MAXLONG));
        *pAcross = labs(max(mat.yy, -MAXLONG));
        if (*pAlong != *pAcross)
            return FALSE;
    }
    return *pAlong > 0 && *pAcross > 0;
}

/* EMUBOLD_PIXELS: the advance of a glyph that was loaded with FT_LOAD_LINEAR_DESIGN, from the regular one, which is
   transformed already. A glyph without a width, such as a combining mark, stays without one. In a font without glyph
   programs it is the exact advance, rounded, and one pixel, whatever a bitmap of the font or the hinter of FreeType makes
   of the regular one. */
static VOID
IntAddEmuBoldAdvance(
    _In_ FT_Face Face,
    _In_ const FT_Matrix *pmatTransform,
    _Inout_ FT_Vector *pAdvance)
{
    INT Shrink = IntGetEmuBoldShrink(Face, FALSE);
    FT_Vector vec;

    if (pAdvance->x == 0 && pAdvance->y == 0)
        return;

    vec.x = 64;
    vec.y = 0;
    if (Face->units_per_EM == 0 || !FT_IS_SCALABLE(Face) || (Shrink == 0 && IntHasGlyphPrograms(Face)))
    {
        FT_Vector_Transform(&vec, pmatTransform);
        pAdvance->x += vec.x;
        pAdvance->y += vec.y;
    }
    else
    {
        LONGLONG Advance = FT_MulFix(Face->units_per_EM, Face->size->metrics.x_scale) - Shrink * 64;

        Advance = (Advance * Face->glyph->linearHoriAdvance + Face->units_per_EM / 2) / Face->units_per_EM;
        /* It comes from a font file that a program can supply */
        vec.x += (FT_Pos)max(min((Advance + 32) >> 6, 0x7FFF), -0x7FFF) * 64;
        FT_Vector_Transform(&vec, pmatTransform);
        *pAdvance = vec;
    }
}

/* Whether the caller's MAT2 leaves a glyph as it is (a missing one is the identity) */
static BOOL
IntIsIdentityMat2(_In_opt_ const MAT2 *pmat2)
{
    if (!pmat2)
        return TRUE;
    return pmat2->eM11.value == 1 && pmat2->eM11.fract == 0 &&
           pmat2->eM22.value == 1 && pmat2->eM22.fract == 0 &&
           pmat2->eM12.value == 0 && pmat2->eM12.fract == 0 &&
           pmat2->eM21.value == 0 && pmat2->eM21.fract == 0;
}

/*
 * Based on WineEngGetGlyphOutline
 */
ULONG
FASTCALL
ftGdiGetGlyphOutline(
    PDC dc,
    WCHAR wch,
    UINT iFormat,
    LPGLYPHMETRICS pgm,
    ULONG cjBuf,
    PVOID pvBuf,
    const MAT2 *pmat2,
    BOOL bIgnoreRotation)
{
    PDC_ATTR pdcattr;
    PTEXTOBJ TextObj;
    PFONTGDI FontGDI;
    HFONT hFont = 0;
    GLYPHMETRICS gm;
    ULONG Size;
    FT_Face ft_face;
    FT_UInt glyph_index;
    DWORD width, height, pitch, needed = 0;
    FT_Bitmap ft_bitmap;
    FT_Error error;
    INT left, right, top = 0, bottom = 0;
    FT_Int load_flags = FT_LOAD_DEFAULT | FT_LOAD_IGNORE_GLOBAL_ADVANCE_WIDTH;
    FLOATOBJ eM11, widthRatio, eTemp;
    FT_Matrix mat, transMat = identityMat;
    BOOL needsTransform = FALSE;
    INT orientation;
    LONG aveWidth;
    INT adv, lsb, bbx; /* These three hold to widths of the unrotated chars */
    BOOL bEmuBold;
    BOOL bTextAdvance = FALSE; /* TextAdvance holds the advance the text functions measure with */
    INT NaturalWidth;
    FT_Pos TextAdvance = 0;
    OUTLINETEXTMETRICW *potm;
    XFORMOBJ xo;
    XFORML xform;
    LOGFONTW *plf;

    DPRINT("%u, %08x, %p, %08lx, %p, %p\n", wch, iFormat, pgm,
           cjBuf, pvBuf, pmat2);

    pdcattr = dc->pdcattr;

    XFORMOBJ_vInit(&xo, &dc->pdcattr->mxWorldToDevice);
    XFORMOBJ_iGetXform(&xo, &xform);
    FLOATOBJ_SetFloat(&eM11, xform.eM11);

    hFont = pdcattr->hlfntNew;
    TextObj = RealizeFontInit(hFont);

    if (!TextObj)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return GDI_ERROR;
    }
    FontGDI = ObjToGDI(TextObj->Font, FONT);
    ft_face = FontGDI->SharedFace->Face;

    plf = &TextObj->logfont.elfEnumLogfontEx.elfLogFont;
    aveWidth = FT_IS_SCALABLE(ft_face) ? abs(plf->lfWidth) : 0;
    orientation = FT_IS_SCALABLE(ft_face) ? plf->lfOrientation : 0;
    NaturalWidth = IntGetNaturalWidthMode(dc, FontGDI, plf);

    ASSERT_FREETYPE_LOCK_NOT_HELD();
    /* Only the face's metrics are used here (width ratio): no request style. They are taken at
     * this request's size, with the size set and read under one hold of the FreeType lock */
    Size = TextIntGetOutlineTextMetrics(TextObj, FontGDI, 0, NULL, NULL);
    if (!Size)
    {
        TEXTOBJ_UnlockText(TextObj);
        EngSetLastError(ERROR_GEN_FAILURE);
        return GDI_ERROR;
    }
    potm = ExAllocatePoolWithTag(PagedPool, Size, GDITAG_TEXT);
    if (!potm)
    {
        TEXTOBJ_UnlockText(TextObj);
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return GDI_ERROR;
    }
    ASSERT_FREETYPE_LOCK_NOT_HELD();
    Size = TextIntGetOutlineTextMetrics(TextObj, FontGDI, Size, potm, NULL);
    if (!Size)
    {
        ExFreePoolWithTag(potm, GDITAG_TEXT);
        TEXTOBJ_UnlockText(TextObj);
        EngSetLastError(ERROR_GEN_FAILURE);
        return GDI_ERROR;
    }

    IntLockFreeType();
    if (!TextIntUpdateSize(TextObj, FontGDI, FALSE))
    {
        IntUnLockFreeType();
        ExFreePoolWithTag(potm, GDITAG_TEXT);
        TEXTOBJ_UnlockText(TextObj);
        EngSetLastError(ERROR_GEN_FAILURE);
        return GDI_ERROR;
    }
    IntMatrixFromMx(&mat, DC_pmxWorldToDevice(dc));
    FT_Set_Transform(ft_face, &mat, NULL);

    /* The cell of a request for a turned, scaled or unhinted glyph is that of the regular font */
    bEmuBold = !orientation && !(iFormat & GGO_UNHINTED) && IntIsIdentityMat2(pmat2) &&
               IntGetEmuBoldMode(FontGDI, plf, IntIsDcInPixels(dc)) == EMUBOLD_PIXELS;

    TEXTOBJ_UnlockText(TextObj);

    glyph_index = get_glyph_index_flagged(ft_face, wch, (iFormat & GGO_GLYPH_INDEX));
    iFormat &= ~GGO_GLYPH_INDEX;

    if (orientation || (iFormat != GGO_METRICS && iFormat != GGO_BITMAP) || aveWidth || pmat2)
        load_flags |= FT_LOAD_NO_BITMAP;

    /* The text functions measure with the advance of the hinted load, which for a scalable face that has embedded
     * strikes is the strike's at the sizes the strikes cover (the outline can be hinted wider). The cell increment
     * of a request that does not transform the glyph is that same advance. The load has to come first: it
     * replaces the glyph slot that the request is answered from. */
    if ((FT_HAS_FIXED_SIZES(ft_face) || NaturalWidth || bEmuBold) && FT_IS_SCALABLE(ft_face) &&
        !orientation && !aveWidth && !(iFormat & GGO_UNHINTED) && IntIsIdentityMat2(pmat2) &&
        memcmp(&mat, &identityMat, sizeof(identityMat)) == 0 &&
        FT_Load_Glyph(ft_face, glyph_index, FT_LOAD_DEFAULT | FT_LOAD_LINEAR_DESIGN) == FT_Err_Ok)
    {
        if (bEmuBold)
            IntAddEmuBoldAdvance(ft_face, &identityMat, &ft_face->glyph->advance);
        if (NaturalWidth)
            TextAdvance = IntGetNaturalAdvance(ft_face, NaturalWidth);
        else
            TextAdvance = ft_face->glyph->advance.x;
        bTextAdvance = TRUE;
    }

    if (iFormat & GGO_UNHINTED)
    {
        load_flags |= FT_LOAD_NO_HINTING;
        iFormat &= ~GGO_UNHINTED;
    }

    error = FT_Load_Glyph(ft_face, glyph_index, load_flags);

    /* The lock stays held from the size request to the last read of the glyph's metrics: the
     * face has one current size and one glyph slot, and another thread's request would change both */
    if (error)
    {
        IntUnLockFreeType();
        DPRINT1("WARNING: Failed to load and render glyph! [index: %u]\n", glyph_index);
        ExFreePoolWithTag(potm, GDITAG_TEXT);
        return GDI_ERROR;
    }

    FLOATOBJ_Set1(&widthRatio);
    if (aveWidth && potm)
    {
        // widthRatio = aveWidth * eM11 / potm->otmTextMetrics.tmAveCharWidth
        FLOATOBJ_SetLong(&widthRatio, aveWidth);
        FLOATOBJ_Mul(&widthRatio, &eM11);
        FLOATOBJ_DivLong(&widthRatio, potm->otmTextMetrics.tmAveCharWidth);
    }

    //left = (INT)(ft_face->glyph->metrics.horiBearingX * widthRatio) & -64;
    FLOATOBJ_SetLong(&eTemp, ft_face->glyph->metrics.horiBearingX);
    FLOATOBJ_Mul(&eTemp, &widthRatio);
    left = FLOATOBJ_GetLong(&eTemp) & -64;

    //right = (INT)((ft_face->glyph->metrics.horiBearingX +
    //               ft_face->glyph->metrics.width) * widthRatio + 63) & -64;
    FLOATOBJ_SetLong(&eTemp, ft_face->glyph->metrics.horiBearingX * ft_face->glyph->metrics.width);
    FLOATOBJ_Mul(&eTemp, &widthRatio);
    FLOATOBJ_AddLong(&eTemp, 63);
    right = FLOATOBJ_GetLong(&eTemp) & -64;

    //adv = (INT)((ft_face->glyph->metrics.horiAdvance * widthRatio) + 63) >> 6;
    FLOATOBJ_SetLong(&eTemp, ft_face->glyph->metrics.horiAdvance);
    FLOATOBJ_Mul(&eTemp, &widthRatio);
    FLOATOBJ_AddLong(&eTemp, 63);
    adv = FLOATOBJ_GetLong(&eTemp) >> 6;

    lsb = left >> 6;
    bbx = (right - left) >> 6;

    DPRINT("Advance = %d, lsb = %d, bbx = %d\n",adv, lsb, bbx);

    /* Width scaling transform */
    if (!FLOATOBJ_Equal1(&widthRatio))
    {
        FT_Matrix scaleMat;

        eTemp = widthRatio;
        FLOATOBJ_MulLong(&eTemp, 1 << 16);

        scaleMat.xx = FLOATOBJ_GetLong(&eTemp);
        scaleMat.xy = 0;
        scaleMat.yx = 0;
        scaleMat.yy = INT_TO_FIXED(1);
        FT_Matrix_Multiply(&scaleMat, &transMat);
        needsTransform = TRUE;
    }

    /* World transform */
    {
        FT_Matrix ftmatrix;
        PMATRIX pmx = DC_pmxWorldToDevice(dc);

        /* Create a freetype matrix, by converting to 16.16 fixpoint format */
        IntMatrixFromMx(&ftmatrix, pmx);

        if (memcmp(&ftmatrix, &identityMat, sizeof(identityMat)) != 0)
        {
            FT_Matrix_Multiply(&ftmatrix, &transMat);
            needsTransform = TRUE;
        }
    }

    /* Rotation transform */
    if (orientation)
    {
        FT_Matrix rotationMat;
        DPRINT("Rotation Trans!\n");
        IntEscapeMatrix(&rotationMat, orientation);
        FT_Matrix_Multiply(&rotationMat, &transMat);
        needsTransform = TRUE;
    }

    /* Extra transformation specified by caller */
    if (pmat2)
    {
        FT_Matrix extraMat;
        DPRINT("MAT2 Matrix Trans!\n");
        extraMat.xx = FT_FixedFromFIXED(pmat2->eM11);
        extraMat.xy = FT_FixedFromFIXED(pmat2->eM21);
        extraMat.yx = FT_FixedFromFIXED(pmat2->eM12);
        extraMat.yy = FT_FixedFromFIXED(pmat2->eM22);
        FT_Matrix_Multiply(&extraMat, &transMat);
        needsTransform = TRUE;
    }

    if (potm) ExFreePoolWithTag(potm, GDITAG_TEXT); /* It looks like we are finished with potm ATM. */

    if (!needsTransform)
    {
        DPRINT("No Need to be Transformed!\n");
        top = (ft_face->glyph->metrics.horiBearingY + 63) & -64;
        bottom = (ft_face->glyph->metrics.horiBearingY -
                  ft_face->glyph->metrics.height) & -64;
        gm.gmCellIncX = adv;
        gm.gmCellIncY = 0;
    }
    else
    {
        INT xc, yc;
        FT_Vector vec;
        for (xc = 0; xc < 2; xc++)
        {
            for (yc = 0; yc < 2; yc++)
            {
                vec.x = (ft_face->glyph->metrics.horiBearingX +
                         xc * ft_face->glyph->metrics.width);
                vec.y = ft_face->glyph->metrics.horiBearingY -
                        yc * ft_face->glyph->metrics.height;
                DPRINT("Vec %ld,%ld\n", vec.x, vec.y);
                FT_Vector_Transform(&vec, &transMat);
                if (xc == 0 && yc == 0)
                {
                    left = right = vec.x;
                    top = bottom = vec.y;
                }
                else
                {
                    if (vec.x < left) left = vec.x;
                    else if (vec.x > right) right = vec.x;
                    if (vec.y < bottom) bottom = vec.y;
                    else if (vec.y > top) top = vec.y;
                }
            }
        }
        left = left & -64;
        right = (right + 63) & -64;
        bottom = bottom & -64;
        top = (top + 63) & -64;

        DPRINT("Transformed box: (%d,%d - %d,%d)\n", left, top, right, bottom);
        vec.x = ft_face->glyph->metrics.horiAdvance;
        vec.y = 0;
        FT_Vector_Transform(&vec, &transMat);
        gm.gmCellIncX = (vec.x+63) >> 6;
        gm.gmCellIncY = -((vec.y+63) >> 6);
    }
    if (bTextAdvance)
        gm.gmCellIncX = (TextAdvance + 32) >> 6;

    gm.gmBlackBoxX = (right - left) >> 6;
    gm.gmBlackBoxY = (top - bottom) >> 6;
    gm.gmptGlyphOrigin.x = left >> 6;
    gm.gmptGlyphOrigin.y = top >> 6;

    DPRINT("CX %d CY %d BBX %u BBY %u GOX %d GOY %d\n",
           gm.gmCellIncX, gm.gmCellIncY,
           gm.gmBlackBoxX, gm.gmBlackBoxY,
           gm.gmptGlyphOrigin.x, gm.gmptGlyphOrigin.y);

    /* Still locked: the format handling below reads and transforms the glyph slot, which any
     * other thread's request would overwrite. Every path leaves through Done, which unlocks */
    if (iFormat == GGO_METRICS)
    {
        DPRINT("GGO_METRICS Exit!\n");
        *pgm = gm;
        needed = 1; /* FIXME */
        goto Done;
    }

    if (ft_face->glyph->format != ft_glyph_format_outline && iFormat != GGO_BITMAP)
    {
        DPRINT1("Loaded a bitmap\n");
        goto Fail;
    }

    switch (iFormat)
    {
    case GGO_BITMAP:
    {
        width = gm.gmBlackBoxX;
        height = gm.gmBlackBoxY;
        if (width > MAXULONG - 31)
            goto Fail;
        pitch = ((width + 31) >> 5) << 2;
        if (!NT_SUCCESS(RtlULongMult(pitch, height, &needed)))
            goto Fail;

        if (!pvBuf || !cjBuf) break;
        if (!needed) goto Fail;  /* empty glyph */
        if (needed > cjBuf)
            goto Fail;

        switch (ft_face->glyph->format)
        {
        case ft_glyph_format_bitmap:
        {
            BYTE *src = ft_face->glyph->bitmap.buffer, *dst = pvBuf;
            INT w = min( pitch, (ft_face->glyph->bitmap.width + 7) >> 3 );
            INT h = min( height, ft_face->glyph->bitmap.rows );
            while (h--)
            {
                RtlCopyMemory(dst, src, w);
                src += ft_face->glyph->bitmap.pitch;
                dst += pitch;
            }
            break;
        }

        case ft_glyph_format_outline:
        {
            ft_bitmap.width = width;
            ft_bitmap.rows = height;
            ft_bitmap.pitch = pitch;
            ft_bitmap.pixel_mode = FT_PIXEL_MODE_MONO;
            ft_bitmap.buffer = pvBuf;

            if (needsTransform)
            {
                FT_Outline_Transform(&ft_face->glyph->outline, &transMat);
            }
            FT_Outline_Translate(&ft_face->glyph->outline, -left, -bottom );
            /* Note: FreeType will only set 'black' bits for us. */
            RtlZeroMemory(pvBuf, needed);
            FT_Outline_Get_Bitmap(g_FreeTypeLibrary, &ft_face->glyph->outline, &ft_bitmap);
            break;
        }

        default:
            DPRINT1("Loaded glyph format %x\n", ft_face->glyph->format);
            goto Fail;
        }

        break;
    }

    case GGO_GRAY2_BITMAP:
    case GGO_GRAY4_BITMAP:
    case GGO_GRAY8_BITMAP:
    {
        unsigned int mult, row, col;
        BYTE *start, *ptr;

        width = gm.gmBlackBoxX;
        height = gm.gmBlackBoxY;
        if (width > MAXULONG - 3)
            goto Fail;
        pitch = (width + 3) / 4 * 4;
        if (!NT_SUCCESS(RtlULongMult(pitch, height, &needed)))
            goto Fail;

        if (!pvBuf || !cjBuf) break;
        if (!needed) goto Fail;  /* empty glyph */
        if (needed > cjBuf)
            goto Fail;

        switch (ft_face->glyph->format)
        {
        case ft_glyph_format_bitmap:
        {
            BYTE *src = ft_face->glyph->bitmap.buffer, *dst = pvBuf;
            INT h = min( height, ft_face->glyph->bitmap.rows );
            INT x;
            while (h--)
            {
                for (x = 0; (UINT)x < pitch; x++)
                {
                    if (x < ft_face->glyph->bitmap.width)
                        dst[x] = (src[x / 8] & (1 << ( (7 - (x % 8))))) ? 0xff : 0;
                    else
                        dst[x] = 0;
                }
                src += ft_face->glyph->bitmap.pitch;
                dst += pitch;
            }
            break;
        }
        case ft_glyph_format_outline:
        {
            ft_bitmap.width = width;
            ft_bitmap.rows = height;
            ft_bitmap.pitch = pitch;
            ft_bitmap.pixel_mode = FT_PIXEL_MODE_GRAY;
            ft_bitmap.buffer = pvBuf;

            if (needsTransform)
            {
                FT_Outline_Transform(&ft_face->glyph->outline, &transMat);
            }
            FT_Outline_Translate(&ft_face->glyph->outline, -left, -bottom );
            RtlZeroMemory(ft_bitmap.buffer, cjBuf);
            FT_Outline_Get_Bitmap(g_FreeTypeLibrary, &ft_face->glyph->outline, &ft_bitmap);

            if (iFormat == GGO_GRAY2_BITMAP)
                mult = 4;
            else if (iFormat == GGO_GRAY4_BITMAP)
                mult = 16;
            else if (iFormat == GGO_GRAY8_BITMAP)
                mult = 64;
            else
            {
                goto Fail;
            }

            start = pvBuf;
            for (row = 0; row < height; row++)
            {
                ptr = start;
                for (col = 0; col < width; col++, ptr++)
                {
                    *ptr = (((int)*ptr) * mult + 128) / 256;
                }
                start += pitch;
            }

            break;
        }
        default:
            DPRINT1("Loaded glyph format %x\n", ft_face->glyph->format);
            goto Fail;
        }

        break;
    }

    case GGO_NATIVE:
    {
        FT_Outline *outline = &ft_face->glyph->outline;

        if (cjBuf == 0) pvBuf = NULL; /* This is okay, need cjBuf to allocate. */

        if (needsTransform && pvBuf) FT_Outline_Transform(outline, &transMat);

        needed = get_native_glyph_outline(outline, cjBuf, NULL);

        if (!pvBuf || !cjBuf)
        {
            break;
        }
        if (needed > cjBuf)
        {
            goto Fail;
        }
        get_native_glyph_outline(outline, cjBuf, pvBuf);
        break;
    }

    case GGO_BEZIER:
    {
        FT_Outline *outline = &ft_face->glyph->outline;
        if (cjBuf == 0) pvBuf = NULL;

        if (needsTransform && pvBuf)
        {
            FT_Outline_Transform(outline, &transMat);
        }
        needed = get_bezier_glyph_outline(outline, cjBuf, NULL);

        if (!pvBuf || !cjBuf)
            break;
        if (needed > cjBuf)
            goto Fail;

        get_bezier_glyph_outline(outline, cjBuf, pvBuf);
        break;
    }

    default:
        DPRINT1("Unsupported format %u\n", iFormat);
        goto Fail;
    }

    DPRINT("ftGdiGetGlyphOutline END and needed %lu\n", needed);

    if (gm.gmBlackBoxX == 0)
        gm.gmBlackBoxX = 1;
    if (gm.gmBlackBoxY == 0)
        gm.gmBlackBoxY = 1;

    *pgm = gm;
    goto Done;

Fail:
    needed = GDI_ERROR;

Done:
    IntUnLockFreeType();
    return needed;
}

/* Windows draws grayscale text bilevel at sizes where the font's gasp table does not ask for smoothing */
static BOOL
IntFaceWantsGrayAt(FT_Face Face)
{
    FT_UInt ppem;
    FT_Int Flags;

    if (!FT_IS_SCALABLE(Face) || !Face->size)
        return TRUE;

    ppem = Face->size->metrics.y_ppem;
    Flags = FT_Get_Gasp(Face, ppem);
    if (Flags == FT_GASP_NO_TABLE)
        return TRUE;

    return (Flags & FT_GASP_DO_GRAY) != 0;
}

/* The caller of the text output chooses the factor by which a transformed glyph is larger than the size the face was
   asked for. This is the widest and the tallest outline that is rendered then: the width FreeType's smooth renderer
   accepts for an outline with overlaps, whose 4 samples per pixel have to fit its 16-bit spans. */
#define MAX_TRANSFORMED_GLYPH_PIXELS (0x7FFF / 4)

static BOOL
IntIsGlyphTransformed(IN const FONT_CACHE_ENTRY *Cache)
{
    return memcmp(&Cache->Hashed.matTransform, &identityMat, sizeof(identityMat)) != 0;
}

/* How GetCharABCWidths finds the box of a glyph: from the hinted outline, from it and a pixel, the whole width of the
   glyph, or, any other value, from the glyph drawn with that many samples per pixel in each direction, for emulated bold
   the smaller one and the pixels by which it is made wider */
#define ABCBOX_OUTLINE      0
#define ABCBOX_CELL         0xFE
#define ABCBOX_OUTLINE_BOLD 0xFF

/* The largest em in pixels whose glyphs are drawn to find their boxes: a larger one costs too much time */
#define MAX_SAMPLED_EM 300

static BYTE
IntGetSampledBoxMode(
    _In_ PFONTGDI FontGDI,
    _In_ LOGFONTW *plf)
{
    if (plf->lfItalic && !FontGDI->OriginalItalic)
        return ABCBOX_OUTLINE_BOLD;
    if (!FT_IS_SCALABLE(FontGDI->SharedFace->Face))
        return ABCBOX_CELL;

    switch (IntGetFontRenderMode(plf))
    {
        case FT_RENDER_MODE_MONO:
            return 1;
        case FT_RENDER_MODE_LCD:
            return 5;
        default:
        {
            FT_Face Face = FontGDI->SharedFace->Face;
            FT_UInt Em = Face->size->metrics.y_ppem;

            /* Without a table 'gasp' the boxes of these sizes are those of text without smoothing */
            if (IntHasTrueTypeOutlines(Face) && FT_Get_Gasp(Face, Em) == FT_GASP_NO_TABLE && Em >= 9 && Em <= 17)
                return 1;
            return 4;
        }
    }
}

/* The columns of pixels that the glyph covers in a font whose em is Shrink pixels smaller, when each pixel has
   Samples x Samples samples. A thin edge that no sample meets does not count, unlike in the box of the outline. It uses
   up the glyph in the slot of the face. */
static BOOL
IntGetSampledColumns(
    _In_ FT_Face Face,
    _In_ INT Shrink,
    _In_ INT Samples,
    _Out_ PINT pLeft,
    _Out_ PINT pRight)
{
    FT_GlyphSlot glyph = Face->glyph;
    FT_Matrix mat = { Samples << 16, 0, 0, Samples << 16 };
    FT_BBox bbox;
    INT First = MAXLONG, Last = -1, Row, x;

    if (glyph->format != FT_GLYPH_FORMAT_OUTLINE || glyph->outline.n_points == 0 ||
        Face->size->metrics.y_ppem > MAX_SAMPLED_EM)
    {
        return FALSE;
    }

    if (Shrink)
        mat.xx = mat.yy = FT_MulDiv(Samples << 16, Face->size->metrics.y_ppem - Shrink, Face->size->metrics.y_ppem);

    /* A font can place its points anywhere: only a glyph of an ordinary size is worth a bitmap */
    FT_Outline_Get_CBox(&glyph->outline, &bbox);
    if (bbox.xMin < -(512 << 6) || bbox.xMax > (512 << 6) || bbox.yMin < -(512 << 6) || bbox.yMax > (512 << 6))
        return FALSE;

    FT_Outline_Transform(&glyph->outline, &mat);
    if (FT_Render_Glyph(glyph, FT_RENDER_MODE_MONO) != FT_Err_Ok || !glyph->bitmap.buffer)
        return FALSE;

    for (Row = 0; Row < (INT)glyph->bitmap.rows; Row++)
    {
        const BYTE *pLine = glyph->bitmap.buffer + Row * glyph->bitmap.pitch;

        for (x = 0; x < min(First, (INT)glyph->bitmap.width); x++)
        {
            if (pLine[x >> 3] & (0x80 >> (x & 7)))
                First = x;
        }
        for (x = (INT)glyph->bitmap.width - 1; x > Last; x--)
        {
            if (pLine[x >> 3] & (0x80 >> (x & 7)))
                Last = x;
        }
    }
    if (Last < 0)
        return FALSE;

    /* Whole pixels: down on the left, up on the right, also left of the origin */
    First += glyph->bitmap_left;
    Last += glyph->bitmap_left + 1;
    *pLeft = (First >= 0) ? First / Samples : -((-First + Samples - 1) / Samples);
    *pRight = (Last > 0) ? (Last + Samples - 1) / Samples : -(-Last / Samples);
    return TRUE;
}

/* The final advance of a glyph, read from a hinted load alone: layout must not depend on a bitmap being built.
   Simulated bold is included, as FreeType widens a strike by whole pixels and an outline by a fraction. */
static FT_Error
IntLoadGlyphAdvance(
    IN PFONT_CACHE_ENTRY Cache,
    OUT FT_Pos *pAdvanceX,
    OUT FT_Pos *pAdvanceY)
{
    FT_Face Face = Cache->Hashed.Face;
    FT_Int32 LoadFlags = FT_LOAD_DEFAULT | FT_LOAD_LINEAR_DESIGN; /* what IntGetNaturalAdvance reads */
    FT_Error error;

    ASSERT_FREETYPE_LOCK_HELD();

    /* An embedded strike is not transformed while its advance is: a transformed glyph is made from the outline */
    if (FT_IS_SCALABLE(Face) && IntIsGlyphTransformed(Cache))
        LoadFlags |= FT_LOAD_NO_BITMAP;

    error = FT_Load_Glyph(Face, Cache->Hashed.GlyphIndex, LoadFlags);
    if (error && (LoadFlags & FT_LOAD_NO_BITMAP))
        error = FT_Load_Glyph(Face, Cache->Hashed.GlyphIndex, LoadFlags & ~FT_LOAD_NO_BITMAP);
    if (error)
        return error;

    if (Cache->Hashed.Aspect.Emu.Bold == EMUBOLD_PIXELS)
        IntAddEmuBoldAdvance(Face, &Cache->Hashed.matTransform, &Face->glyph->advance);
    else if (Cache->Hashed.Aspect.Emu.Bold == EMUBOLD_SCALED)
        IntAddEmuBoldScaledAdvance(Face, &Cache->Hashed.matTransform, &Face->glyph->advance);
    else if (Cache->Hashed.Aspect.Emu.Bold)
        FT_GlyphSlot_Embolden(Face->glyph);

    *pAdvanceX = Face->glyph->advance.x;
    *pAdvanceY = Face->glyph->advance.y;
    /* The glyph can be one of a linked font, which has its own programs */
    if (Cache->Hashed.Aspect.NaturalWidth && FT_IS_SCALABLE(Face) &&
        (Cache->Hashed.Aspect.NaturalWidth != NATURAL_WIDTH_NO_PROGRAMS || IntHasExactWidths(Face)))
    {
        FT_Vector vec;

        vec.x = IntGetNaturalAdvance(Face, Cache->Hashed.Aspect.NaturalWidth);
        vec.y = 0;
        FT_Vector_Transform(&vec, &Cache->Hashed.matTransform);
        *pAdvanceX = vec.x;
        *pAdvanceY = vec.y;
    }
    return FT_Err_Ok;
}

/* A glyph's advance for measuring: the cached bitmap's when it exists, else a load. Never builds a bitmap. */
static FT_Error
IntGetGlyphAdvance(
    IN OUT PFONT_CACHE_ENTRY Cache,
    OUT FT_Pos *pAdvanceX,
    OUT FT_Pos *pAdvanceY)
{
    FT_BitmapGlyph realglyph;

    ASSERT_FREETYPE_LOCK_HELD();

    Cache->dwHash = IntGetHash(&Cache->Hashed, sizeof(Cache->Hashed) / sizeof(DWORD));

    realglyph = IntFindGlyphCache(Cache);
    if (realglyph)
    {
        *pAdvanceX = realglyph->root.advance.x >> 10;
        *pAdvanceY = realglyph->root.advance.y >> 10;
        return FT_Err_Ok;
    }

    {
        ADVANCE_CACHE_ENTRY *pEntry = &g_AdvanceCache[Cache->dwHash % ADVANCE_CACHE_SLOTS];
        FT_Error error;

        if (pEntry->bValid &&
            pEntry->dwHash == Cache->dwHash &&
            pEntry->Hashed.GlyphIndex == Cache->Hashed.GlyphIndex &&
            pEntry->Hashed.Face == Cache->Hashed.Face &&
            pEntry->Hashed.lfHeight == Cache->Hashed.lfHeight &&
            pEntry->Hashed.lfWidth == Cache->Hashed.lfWidth &&
            pEntry->Hashed.AspectValue == Cache->Hashed.AspectValue &&
            memcmp(&pEntry->Hashed.matTransform, &Cache->Hashed.matTransform, sizeof(FT_Matrix)) == 0)
        {
            *pAdvanceX = pEntry->AdvanceX;
            *pAdvanceY = pEntry->AdvanceY;
            return FT_Err_Ok;
        }

        error = IntLoadGlyphAdvance(Cache, pAdvanceX, pAdvanceY);
        if (error == FT_Err_Ok)
        {
            pEntry->bValid = TRUE;
            pEntry->dwHash = Cache->dwHash;
            pEntry->Hashed = Cache->Hashed;
            pEntry->AdvanceX = *pAdvanceX;
            pEntry->AdvanceY = *pAdvanceY;
        }
        return error;
    }
}

/* A failed measurement sets the error the caller reads: memory for a pool failure, a general failure otherwise */
static VOID
IntSetAdvanceError(IN FT_Error error)
{
    EngSetLastError(error == FT_Err_Out_Of_Memory ? ERROR_NOT_ENOUGH_MEMORY : ERROR_GEN_FAILURE);
}

/* *pbOwned: the glyph is the caller's own and to be freed with FT_Done_Glyph (see IntGetBitmapGlyphWithCache) */
static FT_BitmapGlyph
IntGetRealGlyph(
    IN OUT PFONT_CACHE_ENTRY Cache,
    OUT PBOOL pbOwned)
{
    INT error;
    FT_GlyphSlot glyph;
    FT_BitmapGlyph realglyph;
    FT_Render_Mode RenderMode = (FT_Render_Mode)Cache->Hashed.Aspect.RenderMode;
    FT_Int32 LoadFlags = FT_LOAD_DEFAULT;
    FT_Pos AdvanceX = 0, AdvanceY = 0, InkRight = 0;
    BOOL bKeepAdvance = FALSE;

    ASSERT_FREETYPE_LOCK_HELD();

    *pbOwned = FALSE;
    Cache->dwHash = IntGetHash(&Cache->Hashed, sizeof(Cache->Hashed) / sizeof(DWORD));

    realglyph = IntFindGlyphCache(Cache);
    if (realglyph)
        return realglyph;

    if (RenderMode == FT_RENDER_MODE_NORMAL || RenderMode == FT_RENDER_MODE_LIGHT)
    {
        if (!IntFaceWantsGrayAt(Cache->Hashed.Face))
            RenderMode = FT_RENDER_MODE_MONO;
    }

    if (!FT_IS_SCALABLE(Cache->Hashed.Face))
    {
        NOTHING; /* bitmap fonts keep their strikes */
    }
    else if (RenderMode != FT_RENDER_MODE_MONO || Cache->Hashed.Aspect.NaturalWidth)
    {
        /* Layout must not depend on how the glyph is drawn: take the advance from the regular hinted load, which
           for a font with embedded strikes can differ from the outline's */
        bKeepAdvance = (IntLoadGlyphAdvance(Cache, &AdvanceX, &AdvanceY) == FT_Err_Ok);
        if (bKeepAdvance && !Cache->Hashed.Aspect.NaturalWidth &&
            Cache->Hashed.Face->glyph->format == FT_GLYPH_FORMAT_BITMAP)
        {
            /* Right edge of the strike's ink, the extent the layout was made for */
            InkRight = (FT_Pos)(Cache->Hashed.Face->glyph->bitmap_left +
                                (FT_Int)Cache->Hashed.Face->glyph->bitmap.width) * 64;
        }

        /* Embedded bitmaps are bilevel; smoothed text uses the outlines. So does transformed text, as a strike would
           be drawn at its own size on transformed advances. */
        if (RenderMode == FT_RENDER_MODE_LCD)
            LoadFlags = FT_LOAD_TARGET_LCD | FT_LOAD_NO_BITMAP;
        else if (RenderMode != FT_RENDER_MODE_MONO || IntIsGlyphTransformed(Cache))
            LoadFlags = FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP;
    }
    else if (IntIsGlyphTransformed(Cache))
    {
        /* A strike would be drawn at its own size on transformed advances */
        LoadFlags = FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP;
    }

    /* Text without smoothing is drawn from the outlines of a font without glyph programs as they are */
    if (RenderMode == FT_RENDER_MODE_MONO && Cache->Hashed.Aspect.NaturalWidth == NATURAL_WIDTH_NO_PROGRAMS &&
        IntHasExactWidths(Cache->Hashed.Face))
    {
        LoadFlags |= FT_LOAD_NO_AUTOHINT;
    }

    /* IntAddEmuBoldAdvance reads the linear advance */
    error = FT_Load_Glyph(Cache->Hashed.Face, Cache->Hashed.GlyphIndex, LoadFlags | FT_LOAD_LINEAR_DESIGN);
    if (error && (LoadFlags & FT_LOAD_NO_BITMAP))
    {
        /* Bitmap-only face: fall back to its strikes, drawn as bilevel */
        RenderMode = FT_RENDER_MODE_MONO;
        if (!Cache->Hashed.Aspect.NaturalWidth)
            bKeepAdvance = FALSE;
        error = FT_Load_Glyph(Cache->Hashed.Face, Cache->Hashed.GlyphIndex, FT_LOAD_DEFAULT | FT_LOAD_LINEAR_DESIGN);
    }
    if (error)
    {
        DPRINT1("WARNING: Failed to load and render glyph! [index: %d]\n", Cache->Hashed.GlyphIndex);
        return NULL;
    }

    glyph = Cache->Hashed.Face->glyph;
    if (LoadFlags & FT_LOAD_NO_AUTOHINT)
        IntKeepThinStrokes(glyph);

    /* The outline can be hinted wider than the embedded strike the advance came from (Tahoma's "m" at 11 ppem:
       9 px against 8). The ink then runs into the cell of the next glyph, and a following narrow glyph such as the
       dot merges with it. Bring the ink of such an outline inside the ink extent of the strike: move it left as far
       as its left bearing allows, then narrow what is still outside. */
    if (bKeepAdvance && InkRight > 0 && !Cache->Hashed.Aspect.Emu.Bold && !Cache->Hashed.Aspect.Emu.Italic &&
        glyph->format == FT_GLYPH_FORMAT_OUTLINE && glyph->advance.x > AdvanceX &&
        memcmp(&Cache->Hashed.matTransform, &identityMat, sizeof(identityMat)) == 0)
    {
        FT_BBox bbox;
        FT_Outline_Get_CBox(&glyph->outline, &bbox);
        if (bbox.xMax > InkRight)
        {
            FT_Pos shift = min(max(bbox.xMin, 0), bbox.xMax - InkRight);

            if (shift)
            {
                FT_Outline_Translate(&glyph->outline, -shift, 0);
                bbox.xMin -= shift;
                bbox.xMax -= shift;
            }
            if (bbox.xMax > InkRight)
            {
                FT_Matrix mat = identityMat;
                mat.xx = FT_DivFix(InkRight, bbox.xMax);
                FT_Outline_Transform(&glyph->outline, &mat);
            }
        }
    }

    if (Cache->Hashed.Aspect.Emu.Bold)
    {
        FT_Vector Advance = glyph->advance;

        FT_GlyphSlot_Embolden(glyph); /* Emulate Bold */

        /* The ink grows with the size, the width does not */
        if (Cache->Hashed.Aspect.Emu.Bold == EMUBOLD_PIXELS)
        {
            IntAddEmuBoldAdvance(Cache->Hashed.Face, &Cache->Hashed.matTransform, &Advance);
            glyph->advance = Advance;
        }
        else if (Cache->Hashed.Aspect.Emu.Bold == EMUBOLD_SCALED)
        {
            IntAddEmuBoldScaledAdvance(Cache->Hashed.Face, &Cache->Hashed.matTransform, &Advance);
            glyph->advance = Advance;
        }
    }

    if (Cache->Hashed.Aspect.Emu.Italic)
        FT_GlyphSlot_Oblique(glyph); /* Emulate Italic */

    /* The simulation changed the advance of this glyph; layout keeps the one of the regular load */
    if (bKeepAdvance)
    {
        glyph->advance.x = AdvanceX;
        glyph->advance.y = AdvanceY;
    }

    if (glyph->format == FT_GLYPH_FORMAT_OUTLINE && IntIsGlyphTransformed(Cache))
    {
        FT_BBox bbox;

        FT_Outline_Get_CBox(&glyph->outline, &bbox);
        if ((LONGLONG)bbox.xMax - bbox.xMin > (MAX_TRANSFORMED_GLYPH_PIXELS << 6) ||
            (LONGLONG)bbox.yMax - bbox.yMin > (MAX_TRANSFORMED_GLYPH_PIXELS << 6))
        {
            return NULL;
        }
    }

    realglyph = IntGetBitmapGlyphWithCache(Cache, glyph, RenderMode, pbOwned);

    if (!realglyph)
        DPRINT1("Failed to render glyph! [index: %d]\n", Cache->Hashed.GlyphIndex);

    return realglyph;
}

/* bLocked: the caller holds the FreeType lock, which then stays held (text output measuring a
 * space in the middle of its own run must not let another thread change the face's size) */
static BOOL
TextIntGetTextExtentPointEx(
    _In_ BOOL bLocked,
    _In_ PDC dc,
    _In_ PTEXTOBJ TextObj,
    _In_reads_(Count) PCWCH String,
    _In_ INT Count,
    _In_ ULONG MaxExtent,
    _Out_ PINT Fit,
    _Out_writes_to_opt_(Count, *Fit) PINT Dx,
    _Out_ PSIZE Size,
    _In_ FLONG fl)
{
    PFONTGDI FontGDI;
    FT_Pos AdvanceX = 0, AdvanceY = 0;
    FT_Error error;
    INT glyph_index, i, iUnit, cUnits, nTenthsOfDegrees;
    FT_UInt previous = 0;
    FT_Face PreviousFace = NULL;
    ULONGLONG TotalWidth64 = 0;
    LOGFONTW *plf;
    BOOL bVerticalWriting;
    LONG ascender, descender;
    FONT_CACHE_ENTRY Cache;
    DWORD ch0;
    FONTLINK_CHAIN Chain;
    BOOL bEmuBoldScaled = FALSE;
    FT_Fixed ScaleAlong = 0, ScaleAcross = 0;

    FontGDI = ObjToGDI(TextObj->Font, FONT);

    Cache.Hashed.Face = FontGDI->SharedFace->Face;
    if (NULL != Fit)
    {
        *Fit = 0;
    }

    plf = &TextObj->logfont.elfEnumLogfontEx.elfLogFont;
    Cache.Hashed.lfHeight = plf->lfHeight;
    Cache.Hashed.lfWidth = plf->lfWidth;
    Cache.Hashed.Aspect.Emu.Italic = (plf->lfItalic && !FontGDI->OriginalItalic);
    Cache.Hashed.Aspect.NaturalWidth = (BYTE)IntGetNaturalWidthMode(dc, FontGDI, plf);

    // Check vertical writing (tategaki)
    nTenthsOfDegrees = IntNormalizeAngle(plf->lfEscapement - plf->lfOrientation);
    bVerticalWriting = ((nTenthsOfDegrees == 90 * 10) || (nTenthsOfDegrees == 270 * 10));

    if (IntIsFontRenderingEnabled())
        Cache.Hashed.Aspect.RenderMode = (BYTE)IntGetFontRenderMode(plf);
    else
        Cache.Hashed.Aspect.RenderMode = (BYTE)FT_RENDER_MODE_MONO;

    // NOTE: GetTextExtentPoint32 simply ignores lfEscapement and XFORM.
    if (!bLocked)
        IntLockFreeType();
    else
        ASSERT_FREETYPE_LOCK_HELD();
    if (!TextIntUpdateSize(TextObj, FontGDI, FALSE))
    {
        if (!bLocked)
            IntUnLockFreeType();
        return FALSE;
    }
    Cache.Hashed.Aspect.Emu.Bold = IntGetEmuBoldMode(FontGDI, plf, IntIsDcInPixels(dc));
    if (Cache.Hashed.Aspect.Emu.Bold == EMUBOLD_SCALED)
    {
        /* The regular widths are measured, and the pixel of the device, whose size depends on the DC, is added below */
        bEmuBoldScaled = (Cache.Hashed.Aspect.NaturalWidth == NATURAL_WIDTH_NONE &&
                          IntGetTextScale(dc, &ScaleAlong, &ScaleAcross));
        Cache.Hashed.Aspect.Emu.Bold = bEmuBoldScaled ? 0 : EMUBOLD_OUTLINE;
    }
    Cache.Hashed.matTransform = identityMat;
    FT_Set_Transform(Cache.Hashed.Face, NULL, NULL);

    FontLink_Chain_Init(&Chain, TextObj, Cache.Hashed.Face);

    for (i = 0; i < Count; i += cUnits)
    {
        /* A surrogate pair is one glyph; a lone surrogate stays a code unit of its own, as it does on Windows */
        ch0 = String[i];
        cUnits = 1;
        if (IS_HIGH_SURROGATE(ch0) && i + 1 < Count && IS_LOW_SURROGATE(String[i + 1]) && !(fl & GTEF_INDICES))
        {
            ch0 = Utf32FromSurrogatePair(ch0, String[i + 1]);
            cUnits = 2;
        }

        glyph_index = FontLink_Chain_FindGlyph(&Chain, &Cache, &Cache.Hashed.Face, ch0,
                                               (fl & GTEF_INDICES));
        Cache.Hashed.GlyphIndex = glyph_index;

        /* A glyph without an advance fails the call; a partial total would pass for the width */
        error = IntGetGlyphAdvance(&Cache, &AdvanceX, &AdvanceY);
        if (error != FT_Err_Ok)
        {
            FontLink_Chain_Finish(&Chain);
            if (!bLocked)
                IntUnLockFreeType();
            IntSetAdvanceError(error);
            return FALSE;
        }
        if (bEmuBoldScaled && AdvanceX != 0)
        {
            AdvanceX = FT_MulFix(AdvanceX, IntGetEmuBoldScaledPart(Cache.Hashed.Face, ScaleAcross)) +
                       FT_DivFix(64, ScaleAlong);
        }

        /* Only GetCharacterPlacement kerns, and only between two glyphs of the same face */
        if ((fl & GTEF_KERNPAIRS) && previous && glyph_index && PreviousFace == Cache.Hashed.Face &&
            FT_HAS_KERNING(Cache.Hashed.Face))
        {
            FT_Vector delta;
            if (FT_Get_Kerning(Cache.Hashed.Face, previous, glyph_index, FT_KERNING_DEFAULT, &delta) == FT_Err_Ok)
            {
                /* The total is unsigned: a kerning that would go back past the start stops there */
                if (delta.x < 0 && (ULONGLONG)-delta.x > TotalWidth64)
                    TotalWidth64 = 0;
                else
                    TotalWidth64 += delta.x;
            }
        }
        previous = glyph_index;
        PreviousFace = Cache.Hashed.Face;

        TotalWidth64 += AdvanceX;

        if (((TotalWidth64 + 32) >> 6) <= MaxExtent && NULL != Fit)
        {
            *Fit = i + cUnits;
        }
        /* Every code unit gets an entry: both halves of a pair carry the width after the glyph */
        if (NULL != Dx)
        {
            for (iUnit = 0; iUnit < cUnits; iUnit++)
                Dx[i + iUnit] = (TotalWidth64 + 32) >> 6;
        }
    }
    ASSERT(FontGDI->Magic == FONTGDI_MAGIC);
    ascender = FontGDI->tmAscent; /* Units above baseline */
    descender = FontGDI->tmDescent; /* Units below baseline */
    FontLink_Chain_Finish(&Chain);
    if (!bLocked)
        IntUnLockFreeType();

    if (bVerticalWriting)
    {
        Size->cx = ascender + descender;
        Size->cy = (TotalWidth64 + 32) >> 6;
    }
    else
    {
        Size->cx = (TotalWidth64 + 32) >> 6;
        Size->cy = ascender + descender;
    }

    return TRUE;
}

BOOL
FASTCALL
TextIntGetTextExtentPoint(
    _In_ PDC dc,
    _In_ PTEXTOBJ TextObj,
    _In_reads_(Count) PCWCH String,
    _In_ INT Count,
    _In_ ULONG MaxExtent,
    _Out_ PINT Fit,
    _Out_writes_to_opt_(Count, *Fit) PINT Dx,
    _Out_ PSIZE Size,
    _In_ FLONG fl)
{
    return TextIntGetTextExtentPointEx(FALSE, dc, TextObj, String, Count, MaxExtent, Fit, Dx, Size, fl);
}

INT
FASTCALL
ftGdiGetTextCharsetInfo(
    PDC Dc,
    LPFONTSIGNATURE lpSig,
    DWORD dwFlags)
{
    PDC_ATTR pdcattr;
    INT i;
    HFONT hFont;
    PTEXTOBJ TextObj;
    PFONTGDI FontGdi;
    FONTSIGNATURE fs;
    TT_OS2 *pOS2;
    FT_Face Face;
    CHARSETINFO csi;
    DWORD cs;

    pdcattr = Dc->pdcattr;
    hFont = pdcattr->hlfntNew;
    TextObj = RealizeFontInit(hFont);

    if (!TextObj)
    {
        /* The caller takes the charset from the high word */
        EngSetLastError(ERROR_INVALID_HANDLE);
        return MAKELONG(0, DEFAULT_CHARSET);
    }
    /* The realization stays locked until the end: it holds the font whose face is read */
    FontGdi = ObjToGDI(TextObj->Font, FONT);
    Face = FontGdi->SharedFace->Face;

    memset(&fs, 0, sizeof(FONTSIGNATURE));
    RtlZeroMemory(&csi, sizeof(csi));
    IntLockFreeType();
    pOS2 = FT_Get_Sfnt_Table(Face, ft_sfnt_os2);
    if (NULL != pOS2)
    {
        fs.fsCsb[0] = pOS2->ulCodePageRange1;
        fs.fsCsb[1] = pOS2->ulCodePageRange2;
        fs.fsUsb[0] = pOS2->ulUnicodeRange1;
        fs.fsUsb[1] = pOS2->ulUnicodeRange2;
        fs.fsUsb[2] = pOS2->ulUnicodeRange3;
        fs.fsUsb[3] = pOS2->ulUnicodeRange4;
        if (pOS2->version == 0)
        {
            FT_UInt dummy;

            if (FT_Get_First_Char( Face, &dummy ) < 0x100)
                fs.fsCsb[0] |= FS_LATIN1;
            else
                fs.fsCsb[0] |= FS_SYMBOL;
        }
    }
    pOS2 = NULL;
    IntUnLockFreeType();
    DPRINT("Csb 1=%x  0=%x\n", fs.fsCsb[1],fs.fsCsb[0]);
    if (fs.fsCsb[0] == 0)
    { /* Let's see if we can find any interesting cmaps */
        for (i = 0; i < Face->num_charmaps; i++)
        {
            switch (Face->charmaps[i]->encoding)
            {
            case FT_ENCODING_UNICODE:
            case FT_ENCODING_APPLE_ROMAN:
                fs.fsCsb[0] |= FS_LATIN1;
                break;
            case FT_ENCODING_MS_SYMBOL:
                fs.fsCsb[0] |= FS_SYMBOL;
                break;
            default:
                break;
            }
        }
    }
    if (lpSig)
    {
        RtlCopyMemory(lpSig, &fs, sizeof(FONTSIGNATURE));
    }

    /* The charset is the one the font is realized for: the requested one when the face has it */
    cs = FontGdi->CharSet;
    if (!IntTranslateCharsetInfo(&cs, &csi, TCI_SRCCHARSET))
        csi.ciCharset = FontGdi->CharSet;

    TEXTOBJ_UnlockText(TextObj);
    DPRINT("CharSet %u CodePage %u\n", csi.ciCharset, csi.ciACP);
    return (MAKELONG(csi.ciACP, csi.ciCharset));
}


DWORD
FASTCALL
ftGetFontUnicodeRanges(PFONTGDI Font, PGLYPHSET glyphset)
{
    DWORD size = 0;
    DWORD num_ranges = 0;
    FT_Face face = Font->SharedFace->Face;

    if (face->charmap == NULL)
    {
        DPRINT1("FIXME: No charmap selected! This is a BUG!\n");
        return 0;
    }

    /* Lock FreeType for face lookup */
    IntLockFreeType();

    if (face->charmap->encoding == FT_ENCODING_UNICODE)
    {
        FT_UInt glyph_code = 0;
        FT_ULong char_code, char_code_prev;

        char_code_prev = char_code = FT_Get_First_Char(face, &glyph_code);

        DPRINT("Face encoding FT_ENCODING_UNICODE, number of glyphs %ld, first glyph %u, first char %04lx\n",
               face->num_glyphs, glyph_code, char_code);

        if (!glyph_code)
            goto Quit;

        if (glyphset)
        {
            glyphset->ranges[0].wcLow = (USHORT)char_code;
            glyphset->ranges[0].cGlyphs = 0;
            glyphset->cGlyphsSupported = 0;
        }

        num_ranges = 1;
        while (glyph_code)
        {
            if (char_code < char_code_prev)
            {
                DPRINT1("Expected increasing char code from FT_Get_Next_Char\n");
                goto Quit;
            }
            if (char_code - char_code_prev > 1)
            {
                num_ranges++;
                if (glyphset)
                {
                    glyphset->ranges[num_ranges - 1].wcLow = (USHORT)char_code;
                    glyphset->ranges[num_ranges - 1].cGlyphs = 1;
                    glyphset->cGlyphsSupported++;
                }
            }
            else if (glyphset)
            {
                glyphset->ranges[num_ranges - 1].cGlyphs++;
                glyphset->cGlyphsSupported++;
            }
            char_code_prev = char_code;
            char_code = FT_Get_Next_Char(face, char_code, &glyph_code);
        }
    }
    else
        DPRINT1("Encoding %i not supported\n", face->charmap->encoding);

    size = sizeof(GLYPHSET) + sizeof(WCRANGE) * (num_ranges - 1);
    if (glyphset)
    {
        glyphset->cbThis = size;
        glyphset->cRanges = num_ranges;
        glyphset->flAccel = 0;
    }

Quit:
    /* Unlock FreeType */
    IntUnLockFreeType();

    return size;
}


BOOL
FASTCALL
ftGdiGetTextMetricsW(
    HDC hDC,
    PTMW_INTERNAL ptmwi)
{
    PDC dc;
    PDC_ATTR pdcattr;
    PTEXTOBJ TextObj;
    TT_OS2 *pOS2;
    TT_HoriHeader *pHori;
    FT_WinFNT_HeaderRec Win;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!ptmwi)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    RtlZeroMemory(ptmwi, sizeof(TMW_INTERNAL));

    if (!(dc = DC_LockDc(hDC)))
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    pdcattr = dc->pdcattr;
    TextObj = RealizeFontInit(pdcattr->hlfntNew);
    if (NULL != TextObj)
    {
        PFONTGDI FontGDI = ObjToGDI(TextObj->Font, FONT);

        // NOTE: GetTextMetrics simply ignores lfEscapement and XFORM.
        IntLockFreeType();
        if (!TextIntUpdateSize(TextObj, FontGDI, FALSE))
        {
            Status = STATUS_UNSUCCESSFUL;
        }
        else
        {
            FT_Face Face = FontGDI->SharedFace->Face;
            FT_Error Error;

            Status = STATUS_SUCCESS;

            FT_Set_Transform(Face, NULL, NULL);

            Error = FT_Get_WinFNT_Header(Face, &Win);
            pOS2 = FT_Get_Sfnt_Table(Face, ft_sfnt_os2);
            pHori = FT_Get_Sfnt_Table(Face, ft_sfnt_hhea);

            if (!pOS2 && Error)
            {
                DPRINT1("Can't find OS/2 table - not TT font?\n");
                Status = STATUS_INTERNAL_ERROR;
            }
            if (!pHori && Error)
            {
                DPRINT1("Can't find HHEA table - not TT font?\n");
                Status = STATUS_INTERNAL_ERROR;
            }
            if (NT_SUCCESS(Status))
            {
                FillTM(&ptmwi->TextMetric, FontGDI, pOS2, pHori, (Error ? NULL : &Win),
                       &TextObj->logfont.elfEnumLogfontEx.elfLogFont);
                /* FIXME: Fill Diff member */
            }
        }
        IntUnLockFreeType();
        TEXTOBJ_UnlockText(TextObj);
    }
    else
    {
        Status = STATUS_INVALID_HANDLE;
    }
    DC_UnlockDc(dc);

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }
    return TRUE;
}

DWORD
FASTCALL
ftGdiGetFontData(
    PFONTGDI FontGdi,
    DWORD Table,
    DWORD Offset,
    PVOID Buffer,
    DWORD Size)
{
    DWORD Result = GDI_ERROR;
    FT_Face Face = FontGdi->SharedFace->Face;

    IntLockFreeType();

    if (FT_IS_SFNT(Face))
    {
        if (Table)
            Table = Table >> 24 | Table << 24 | (Table >> 8 & 0xFF00) |
                    (Table << 8 & 0xFF0000);

        if (!Buffer) Size = 0;

        if (Buffer && Size)
        {
            FT_Error Error;
            FT_ULong Needed = 0;

            Error = FT_Load_Sfnt_Table(Face, Table, Offset, NULL, &Needed);

            if ( !Error && Needed < Size) Size = Needed;
        }
        if (!FT_Load_Sfnt_Table(Face, Table, Offset, Buffer, &Size))
            Result = Size;
    }

    IntUnLockFreeType();

    return Result;
}

/*
 * The face that is preferred when no font has the requested name and several fonts fit the request equally well
 * (Windows 10), or NULL for the first font that fits. IntIsUnknownFaceRequest decides which weights, slants and output
 * precisions get here; the answers below are known for those only.
 */
static PCWSTR
IntGetPreferredFaceName(_In_ const LOGFONTW *LogFont)
{
    const BYTE Pitch = LogFont->lfPitchAndFamily & 0x0F;
    const BYTE Family = LogFont->lfPitchAndFamily & 0xF0;

    switch (LogFont->lfCharSet)
    {
        case ANSI_CHARSET: case DEFAULT_CHARSET:
            /* Without a weight, Windows has a bitmap font for the roman family */
            if (Family == FF_ROMAN && LogFont->lfWeight != FW_DONTCARE)
                return L"Times New Roman";
            /* A fixed pitch of any family but roman */
            if ((Pitch == FIXED_PITCH && Family != FF_ROMAN) || (Pitch == DEFAULT_PITCH && Family == FF_MODERN))
                return L"Courier New";
            return NULL;

        case ARABIC_CHARSET: case BALTIC_CHARSET: case RUSSIAN_CHARSET:
            /* What Windows prefers for bold, italic or an output precision is not known for these */
            if (LogFont->lfWeight == FW_BOLD || LogFont->lfItalic || LogFont->lfOutPrecision != OUT_DEFAULT_PRECIS)
                return NULL;
            /* fall through */
        case GREEK_CHARSET: case TURKISH_CHARSET: case HEBREW_CHARSET: case EASTEUROPE_CHARSET:
        case OEM_CHARSET: case VIETNAMESE_CHARSET:
            if (Family == FF_ROMAN)
                return L"Times New Roman";
            if (Family == FF_MODERN)
                return L"Courier New";
            return NULL;

        default:
            return NULL;
    }
}

#define GOT_PENALTY(name, value) Penalty += (value)

// NOTE: See Table 1. of https://learn.microsoft.com/en-us/previous-versions/ms969909(v=msdn.10)
static UINT
GetFontPenalty(const LOGFONTW *               LogFont,
               const OUTLINETEXTMETRICW *     Otm,
               const char *             style_name,
               BOOL                     IsUnknownFace)
{
    ULONG   Penalty = 0;
    BYTE    Byte;
    LONG    Long;
    BOOL    fNeedScaling = FALSE;
    const BYTE UserCharSet = IntCharSetFromLangID(gusLanguageID);
    const TEXTMETRICW * TM = &Otm->otmTextMetrics;
    WCHAR* ActualNameW;
    PCWSTR PreferredName;

    ASSERT(Otm);
    ASSERT(LogFont);

    /* FIXME: IntSizeSynth Penalty 20 */
    /* FIXME: SmallPenalty Penalty 1 */
    /* FIXME: FaceNameSubst Penalty 500 */

    Byte = LogFont->lfCharSet;

    if (Byte != TM->tmCharSet)
    {
        if (Byte != DEFAULT_CHARSET && Byte != ANSI_CHARSET)
        {
            /* CharSet Penalty 65000 */
            /* Requested charset does not match the candidate's. */
            GOT_PENALTY("CharSet", 65000);
        }
        else
        {
            if (UserCharSet != TM->tmCharSet)
            {
                /* UNDOCUMENTED: Not user language */
                GOT_PENALTY("UNDOCUMENTED:NotUserLanguage", 100);

                if (ANSI_CHARSET != TM->tmCharSet)
                {
                    /* UNDOCUMENTED: Not ANSI charset */
                    GOT_PENALTY("UNDOCUMENTED:NotAnsiCharSet", 100);
                }
            }
        }
    }

    Byte = LogFont->lfOutPrecision;
    switch (Byte)
    {
        case OUT_DEFAULT_PRECIS:
            /* nothing to do */
            break;
        case OUT_DEVICE_PRECIS:
            if (!(TM->tmPitchAndFamily & TMPF_DEVICE) ||
                !(TM->tmPitchAndFamily & (TMPF_VECTOR | TMPF_TRUETYPE)))
            {
                /* OutputPrecision Penalty 19000 */
                /* Requested OUT_STROKE_PRECIS, but the device can't do it
                   or the candidate is not a vector font. */
                GOT_PENALTY("OutputPrecision", 19000);
            }
            break;
        default:
            if (TM->tmPitchAndFamily & (TMPF_VECTOR | TMPF_TRUETYPE))
            {
                /* OutputPrecision Penalty 19000 */
                /* Or OUT_STROKE_PRECIS not requested, and the candidate
                   is a vector font that requires GDI support. */
                GOT_PENALTY("OutputPrecision", 19000);
            }
            break;
    }

    Byte = (LogFont->lfPitchAndFamily & 0x0F);
    if (Byte == DEFAULT_PITCH)
        Byte = VARIABLE_PITCH;
    if (Byte == FIXED_PITCH)
    {
        if (TM->tmPitchAndFamily & _TMPF_VARIABLE_PITCH)
        {
            /* FixedPitch Penalty 15000 */
            /* Requested a fixed pitch font, but the candidate is a
               variable pitch font. */
            GOT_PENALTY("FixedPitch", 15000);
        }
    }
    if (Byte == VARIABLE_PITCH)
    {
        if (!(TM->tmPitchAndFamily & _TMPF_VARIABLE_PITCH))
        {
            /* PitchVariable Penalty 350 */
            /* Requested a variable pitch font, but the candidate is not a
               variable pitch font. */
            GOT_PENALTY("PitchVariable", 350);
        }
    }

    Byte = (LogFont->lfPitchAndFamily & 0x0F);
    if (Byte == DEFAULT_PITCH)
    {
        if (!(TM->tmPitchAndFamily & _TMPF_VARIABLE_PITCH))
        {
            /* DefaultPitchFixed Penalty 1 */
            /* Requested DEFAULT_PITCH, but the candidate is fixed pitch. */
            GOT_PENALTY("DefaultPitchFixed", 1);
        }
    }

    ActualNameW = (WCHAR*)((ULONG_PTR)Otm + (ULONG_PTR)Otm->otmpFamilyName);

    if (LogFont->lfFaceName[0] != UNICODE_NULL)
    {
        BOOL Found = FALSE;

        /* Only the first LF_FACESIZE - 1 characters are compared: a font with a longer name is found by the
           beginning of it, and the first one in the list wins (Windows 10) */
        /* localized family name */
        if (!Found)
        {
            Found = (_wcsnicmp(LogFont->lfFaceName, ActualNameW, LF_FACESIZE - 1) == 0);
        }
        /* localized full name */
        if (!Found)
        {
            ActualNameW = (WCHAR*)((ULONG_PTR)Otm + (ULONG_PTR)Otm->otmpFaceName);
            Found = (_wcsnicmp(LogFont->lfFaceName, ActualNameW, LF_FACESIZE - 1) == 0);
        }
        if (!Found)
        {
            /* FaceName Penalty 10000 */
            /* Requested a face name, but the candidate's face name
               does not match. */
            GOT_PENALTY("FaceName", 10000);
        }
    }

    if (IsUnknownFace)
    {
        PreferredName = IntGetPreferredFaceName(LogFont);
        if (PreferredName &&
            _wcsicmp(PreferredName, (WCHAR*)((ULONG_PTR)Otm + (ULONG_PTR)Otm->otmpFamilyName)) != 0)
        {
            /* UNDOCUMENTED: Decides between candidates that are equal otherwise */
            GOT_PENALTY("UNDOCUMENTED:NotPreferredFace", 1);
        }
    }

    Byte = (LogFont->lfPitchAndFamily & 0xF0);
    if (Byte != FF_DONTCARE &&
        !(IsUnknownFace && LogFont->lfCharSet == SYMBOL_CHARSET && (TM->tmPitchAndFamily & 0xF0) == FF_DONTCARE))
    {
        /* For an unknown face name, a symbol font without a family gets the lower FamilyUnknown penalty only
           (Windows 10) */
        if (Byte != (TM->tmPitchAndFamily & 0xF0))
        {
            /* Family Penalty 9000 */
            /* Requested a family, but the candidate's family is different. */
            GOT_PENALTY("Family", 9000);
        }
    }

    if ((TM->tmPitchAndFamily & 0xF0) == FF_DONTCARE)
    {
        /* FamilyUnknown Penalty 8000 */
        /* Requested a family, but the candidate has no family. */
        GOT_PENALTY("FamilyUnknown", 8000);
    }

    /* Is the candidate a non-vector font? */
    if (!(TM->tmPitchAndFamily & (TMPF_TRUETYPE | TMPF_VECTOR)))
    {
        /* Is lfHeight specified? */
        if (LogFont->lfHeight != 0)
        {
            if (labs(LogFont->lfHeight) < TM->tmHeight)
            {
                /* HeightBigger Penalty 600 */
                /* The candidate is a nonvector font and is bigger than the
                   requested height. */
                GOT_PENALTY("HeightBigger", 600);
                /* HeightBiggerDifference Penalty 150 */
                /* The candidate is a raster font and is larger than the
                   requested height. Penalty * height difference */
                GOT_PENALTY("HeightBiggerDifference", 150 * labs(TM->tmHeight - labs(LogFont->lfHeight)));

                fNeedScaling = TRUE;
            }
            if (TM->tmHeight < labs(LogFont->lfHeight))
            {
                /* HeightSmaller Penalty 150 */
                /* The candidate is a raster font and is smaller than the
                   requested height. Penalty * height difference */
                GOT_PENALTY("HeightSmaller", 150 * labs(TM->tmHeight - labs(LogFont->lfHeight)));

                fNeedScaling = TRUE;
            }
        }
    }

    switch (LogFont->lfPitchAndFamily & 0xF0)
    {
        case FF_ROMAN: case FF_MODERN: case FF_SWISS:
            switch (TM->tmPitchAndFamily & 0xF0)
            {
                case FF_DECORATIVE: case FF_SCRIPT:
                    /* FamilyUnlikely Penalty 50 */
                    /* Requested a roman/modern/swiss family, but the
                       candidate is decorative/script. */
                    GOT_PENALTY("FamilyUnlikely", 50);
                    break;
                default:
                    break;
            }
            break;
        case FF_DECORATIVE: case FF_SCRIPT:
            switch (TM->tmPitchAndFamily & 0xF0)
            {
                case FF_ROMAN: case FF_MODERN: case FF_SWISS:
                    /* FamilyUnlikely Penalty 50 */
                    /* Or requested decorative/script, and the candidate is
                       roman/modern/swiss. */
                    GOT_PENALTY("FamilyUnlikely", 50);
                    break;
                default:
                    break;
            }
        default:
            break;
    }

    if (LogFont->lfWidth != 0)
    {
        if (LogFont->lfWidth != TM->tmAveCharWidth)
        {
            /* Width Penalty 50 */
            /* Requested a nonzero width, but the candidate's width
               doesn't match. Penalty * width difference */
            GOT_PENALTY("Width", 50 * labs(LogFont->lfWidth - TM->tmAveCharWidth));

            if (!(TM->tmPitchAndFamily & (TMPF_TRUETYPE | TMPF_VECTOR)))
                fNeedScaling = TRUE;
        }
    }

    if (fNeedScaling)
    {
        /* SizeSynth Penalty 50 */
        /* The candidate is a raster font that needs scaling by GDI. */
        GOT_PENALTY("SizeSynth", 50);
    }

    if (!LogFont->lfItalic && TM->tmItalic)
    {
        /* Italic Penalty 4 */
        /* Requested font and candidate font do not agree on italic status,
           and the desired result cannot be simulated. */
        /* Adjusted to 40 to satisfy (Oblique Penalty > Book Penalty). */
        GOT_PENALTY("Italic", 40);
    }
    else if (LogFont->lfItalic && !TM->tmItalic)
    {
        /* ItalicSim Penalty 1 */
        /* Requested italic font but the candidate is not italic,
           although italics can be simulated. */
        GOT_PENALTY("ItalicSim", 1);
    }

    if (LogFont->lfOutPrecision == OUT_TT_PRECIS)
    {
        if (!(TM->tmPitchAndFamily & TMPF_TRUETYPE))
        {
            /* NotTrueType Penalty 4 */
            /* Requested OUT_TT_PRECIS, but the candidate is not a
               TrueType font. */
            GOT_PENALTY("NotTrueType", 4);
        }
    }

    Long = LogFont->lfWeight;
    if (LogFont->lfWeight == FW_DONTCARE)
        Long = FW_NORMAL;
    if (Long != TM->tmWeight)
    {
        /* Weight Penalty 3 */
        /* The candidate's weight does not match the requested weight.
           Penalty * (weight difference/10) */
        GOT_PENALTY("Weight", 3 * (labs(Long - TM->tmWeight) / 10));
    }

    if (!LogFont->lfUnderline && TM->tmUnderlined)
    {
        /* Underline Penalty 3 */
        /* Requested font has no underline, but the candidate is
           underlined. */
        GOT_PENALTY("Underline", 3);
    }

    if (!LogFont->lfStrikeOut && TM->tmStruckOut)
    {
        /* StrikeOut Penalty 3 */
        /* Requested font has no strike-out, but the candidate is
           struck out. */
        GOT_PENALTY("StrikeOut", 3);
    }

    /* Is the candidate a non-vector font? */
    if (!(TM->tmPitchAndFamily & (TMPF_TRUETYPE | TMPF_VECTOR)))
    {
        if (LogFont->lfHeight != 0 && TM->tmHeight < LogFont->lfHeight)
        {
            /* VectorHeightSmaller Penalty 2 */
            /* Candidate is a vector font that is smaller than the
               requested height. Penalty * height difference */
            GOT_PENALTY("VectorHeightSmaller", 2 * labs(TM->tmHeight - LogFont->lfHeight));
        }
        if (LogFont->lfHeight != 0 && TM->tmHeight > LogFont->lfHeight)
        {
            /* VectorHeightBigger Penalty 1 */
            /* Candidate is a vector font that is bigger than the
               requested height. Penalty * height difference */
            GOT_PENALTY("VectorHeightBigger", 1 * labs(TM->tmHeight - LogFont->lfHeight));
        }
    }

    if (!(TM->tmPitchAndFamily & TMPF_DEVICE))
    {
        /* DeviceFavor Penalty 2 */
        /* Extra penalty for all nondevice fonts. */
        GOT_PENALTY("DeviceFavor", 2);
    }

    if (TM->tmAveCharWidth >= 5 && TM->tmHeight >= 5)
    {
        if (TM->tmAveCharWidth / TM->tmHeight >= 3)
        {
            /* Aspect Penalty 30 */
            /* The aspect rate is >= 3. It seems like a bad font. */
            GOT_PENALTY("Aspect", ((TM->tmAveCharWidth / TM->tmHeight) - 2) * 30);
        }
        else if (TM->tmHeight / TM->tmAveCharWidth >= 3)
        {
            /* Aspect Penalty 30 */
            /* The aspect rate is >= 3. It seems like a bad font. */
            GOT_PENALTY("Aspect", ((TM->tmHeight / TM->tmAveCharWidth) - 2) * 30);
        }
    }

    if (Penalty < 200)
    {
        DPRINT("WARNING: Penalty:%ld < 200: RequestedNameW:%ls, "
            "ActualNameW:%ls, lfCharSet:%d, lfWeight:%ld, "
            "tmCharSet:%d, tmWeight:%ld\n",
            Penalty, LogFont->lfFaceName, ActualNameW,
            LogFont->lfCharSet, LogFont->lfWeight,
            TM->tmCharSet, TM->tmWeight);
    }

    return Penalty;     /* success */
}

#undef GOT_PENALTY

static __inline VOID
FindBestFontFromList(FONTOBJ **FontObj, ULONG *MatchPenalty,
                     const LOGFONTW *LogFont,
                     const PLIST_ENTRY Head,
                     BOOL IsUnknownFace)
{
    ULONG Penalty;
    PLIST_ENTRY Entry;
    PFONT_ENTRY CurrentEntry;
    FONTGDI *FontGDI;
    OUTLINETEXTMETRICW *Otm = NULL;
    UINT OtmSize, OldOtmSize = 0;
    FT_Face Face;

    ASSERT(FontObj);
    ASSERT(MatchPenalty);
    ASSERT(LogFont);
    ASSERT(Head);

    /* Start with a pretty big buffer */
    OldOtmSize = 0x200;
    Otm = ExAllocatePoolWithTag(PagedPool, OldOtmSize, GDITAG_TEXT);

    /* get the FontObj of lowest penalty */
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        CurrentEntry = CONTAINING_RECORD(Entry, FONT_ENTRY, ListEntry);

        FontGDI = CurrentEntry->Font;
        ASSERT(FontGDI);
        Face = FontGDI->SharedFace->Face;

        /* get text metrics */
        ASSERT_FREETYPE_LOCK_HELD();
        OtmSize = IntGetOutlineTextMetrics(FontGDI, 0, NULL, TRUE, NULL);
        if (OtmSize > OldOtmSize)
        {
            if (Otm)
                ExFreePoolWithTag(Otm, GDITAG_TEXT);
            Otm = ExAllocatePoolWithTag(PagedPool, OtmSize, GDITAG_TEXT);
        }

        /* update FontObj if lowest penalty */
        if (Otm)
        {
            ASSERT_FREETYPE_LOCK_HELD();
            IntRequestFontSize(FontGDI, LogFont->lfWidth, LogFont->lfHeight);

            ASSERT_FREETYPE_LOCK_HELD();
            OtmSize = IntGetOutlineTextMetrics(FontGDI, OtmSize, Otm, TRUE, NULL);
            if (!OtmSize)
                continue;

            OldOtmSize = OtmSize;

            Penalty = GetFontPenalty(LogFont, Otm, Face->style_name, IsUnknownFace);
            if (*MatchPenalty == MAXULONG || Penalty < *MatchPenalty)
            {
                *FontObj = GDIToObj(FontGDI, FONT);
                *MatchPenalty = Penalty;
            }
        }
    }

    if (Otm)
        ExFreePoolWithTag(Otm, GDITAG_TEXT);
}

static
VOID
FASTCALL
IntFontType(PFONTGDI Font)
{
    PS_FontInfoRec psfInfo;
    FT_ULong tmp_size = 0;
    FT_Face Face = Font->SharedFace->Face;

    ASSERT_FREETYPE_LOCK_NOT_HELD();

    if (FT_HAS_MULTIPLE_MASTERS(Face))
        Font->FontObj.flFontType |= FO_MULTIPLEMASTER;
    if (FT_HAS_VERTICAL(Face))
        Font->FontObj.flFontType |= FO_VERT_FACE;
    if (!FT_IS_SCALABLE(Face))
        Font->FontObj.flFontType |= FO_TYPE_RASTER;
    if (FT_IS_SFNT(Face))
    {
        Font->FontObj.flFontType |= FO_TYPE_TRUETYPE;
        if (FT_Get_Sfnt_Table(Face, ft_sfnt_post))
            Font->FontObj.flFontType |= FO_POSTSCRIPT;
    }
    if (!FT_Get_PS_Font_Info(Face, &psfInfo ))
    {
        Font->FontObj.flFontType |= FO_POSTSCRIPT;
    }
    /* Check for the presence of the 'CFF ' table to check if the font is Type1 */
    if (!FT_Load_Sfnt_Table(Face, TTAG_CFF, 0, NULL, &tmp_size))
    {
        Font->FontObj.flFontType |= (FO_CFF|FO_POSTSCRIPT);
    }
}

static BOOL
MatchFontName(PSHARED_FACE SharedFace, PUNICODE_STRING Name1, FT_UShort NameID, FT_UShort LangID)
{
    NTSTATUS Status;
    UNICODE_STRING Name2;

    RtlInitUnicodeString(&Name2, NULL);
    Status = IntGetFontLocalizedName(&Name2, SharedFace, NameID, LangID);

    if (NT_SUCCESS(Status))
    {
        if (RtlCompareUnicodeString(Name1, &Name2, TRUE) == 0)
        {
            RtlFreeUnicodeString(&Name2);
            return TRUE;
        }

        RtlFreeUnicodeString(&Name2);
    }

    return FALSE;
}

static BOOL
MatchFontNames(PSHARED_FACE SharedFace, LPCWSTR lfFaceName)
{
    UNICODE_STRING Name1;

    if (lfFaceName[0] == UNICODE_NULL)
        return FALSE;

    RtlInitUnicodeString(&Name1, lfFaceName);

    if (MatchFontName(SharedFace, &Name1, TT_NAME_ID_FONT_FAMILY, LANG_ENGLISH) ||
        MatchFontName(SharedFace, &Name1, TT_NAME_ID_FULL_NAME, LANG_ENGLISH))
    {
        return TRUE;
    }
    if (PRIMARYLANGID(gusLanguageID) != LANG_ENGLISH)
    {
        if (MatchFontName(SharedFace, &Name1, TT_NAME_ID_FONT_FAMILY, gusLanguageID) ||
            MatchFontName(SharedFace, &Name1, TT_NAME_ID_FULL_NAME, gusLanguageID))
        {
            return TRUE;
        }
    }
    return FALSE;
}

/* Is the name of the font longer than the LF_FACESIZE - 1 characters of lfFaceName, and does it begin with them? */
static BOOL
IsLongerFontName(PSHARED_FACE SharedFace, LPCWSTR lfFaceName, FT_UShort NameID)
{
    const FT_UShort LangIDs[] = { LANG_ENGLISH, gusLanguageID };
    UNICODE_STRING Name1, Name2;
    BOOL Found = FALSE;
    ULONG i;

    RtlInitUnicodeString(&Name1, lfFaceName);
    if (Name1.Length != (LF_FACESIZE - 1) * sizeof(WCHAR))
        return FALSE;

    for (i = 0; i < _countof(LangIDs) && !Found; ++i)
    {
        RtlInitUnicodeString(&Name2, NULL);
        if (NT_SUCCESS(IntGetFontLocalizedName(&Name2, SharedFace, NameID, LangIDs[i])))
        {
            Found = Name2.Length > Name1.Length && RtlPrefixUnicodeString(&Name1, &Name2, TRUE);
            RtlFreeUnicodeString(&Name2);
        }
    }
    return Found;
}

/*
 * Is FaceName, of which at most LF_FACESIZE - 1 characters count, the family name or the full name of the font?
 * The names are compared where they are kept, without a copy: this is asked for every font of a list.
 */
static BOOL
IntIsNameOfFace(_In_ PSHARED_FACE SharedFace, _In_ PCUNICODE_STRING FaceName)
{
    const BOOL IsEnglish = (PRIMARYLANGID(gusLanguageID) == LANG_ENGLISH);
    PSHARED_FACE_CACHE Cache;
    PUNICODE_STRING Kept;
    UNICODE_STRING Copy;
    ULONG i;

    ASSERT_FREETYPE_LOCK_HELD();

    /* The family name and the full name in English, then in the language of the user */
    for (i = 0; i < (IsEnglish ? 2 : 4); ++i)
    {
        Cache = (i < 2) ? &SharedFace->EnglishUS : &SharedFace->UserLanguage;
        Kept = (i & 1) ? &Cache->FullName : &Cache->FontFamily;
        if (!Kept->Buffer)
        {
            /* Not asked for yet: this keeps it */
            RtlInitUnicodeString(&Copy, NULL);
            IntGetFontLocalizedName(&Copy, SharedFace, (i & 1) ? TT_NAME_ID_FULL_NAME : TT_NAME_ID_FONT_FAMILY,
                                    (i < 2) ? LANG_ENGLISH : gusLanguageID);
            RtlFreeUnicodeString(&Copy);
            if (!Kept->Buffer)
                continue;
        }

        if (RtlEqualUnicodeString(FaceName, Kept, TRUE) ||
            (FaceName->Length == (LF_FACESIZE - 1) * sizeof(WCHAR) && RtlPrefixUnicodeString(FaceName, Kept, TRUE)))
        {
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL
IntIsFaceNameInList(_In_ LPCWSTR lfFaceName, _In_ const LIST_ENTRY *Head)
{
    const LIST_ENTRY *Entry;
    UNICODE_STRING FaceName;

    ASSERT_FREETYPE_LOCK_HELD();

    RtlInitUnicodeString(&FaceName, lfFaceName);
    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        if (IntIsNameOfFace(CONTAINING_RECORD(Entry, FONT_ENTRY, ListEntry)->Font->SharedFace, &FaceName))
            return TRUE;
    }
    return FALSE;
}

/*
 * TRUE if the rules for an unknown face name decide about the request: it has a name, no font of the system and none of
 * PrivateHead (optional, locked by the caller) has that name, and it is one of the kinds of requests below. Windows 10
 * answers other weights, a width and other output precisions in another way. An empty name and the name of a font that
 * does not fit are not unknown.
 */
static BOOL
IntIsUnknownFaceRequest(_In_ const LOGFONTW *LogFont, _In_opt_ const LIST_ENTRY *PrivateHead)
{
    if (LogFont->lfFaceName[0] == UNICODE_NULL || LogFont->lfWidth != 0)
        return FALSE;

    switch (LogFont->lfOutPrecision)
    {
        case OUT_DEFAULT_PRECIS:
            if (LogFont->lfWeight != FW_DONTCARE && LogFont->lfWeight != FW_NORMAL &&
                (LogFont->lfWeight != FW_BOLD || LogFont->lfItalic))
            {
                return FALSE;
            }
            break;
        case OUT_TT_PRECIS:
            if (LogFont->lfWeight != FW_DONTCARE || LogFont->lfItalic)
                return FALSE;
            break;
        default:
            return FALSE;
    }

    /* Many requests are not concerned: the lists do not have to be read. The rule for symbol fonts is not for bold */
    if (LogFont->lfCharSet == SYMBOL_CHARSET)
    {
        if ((LogFont->lfPitchAndFamily & 0xF0) == FF_DONTCARE || LogFont->lfWeight == FW_BOLD)
            return FALSE;
    }
    else if (!IntGetPreferredFaceName(LogFont))
    {
        return FALSE;
    }

    return !(PrivateHead && IntIsFaceNameInList(LogFont->lfFaceName, PrivateHead)) &&
           !IntIsFaceNameInList(LogFont->lfFaceName, &g_FontListHead);
}

static
BOOL
FASTCALL
IntGetFullFileName(
    POBJECT_NAME_INFORMATION NameInfo,
    ULONG Size,
    PUNICODE_STRING FileName,
    BOOLEAN bAsCaller)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE hFile;
    IO_STATUS_BLOCK IoStatusBlock;
    ULONG Desired;

    /* A name given by the caller is resolved with the rights of the calling thread. The names of the fonts
       that are already loaded were recorded by the system and are only compared. */
    InitializeObjectAttributes(&ObjectAttributes,
                               FileName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE |
                               (bAsCaller ? OBJ_FORCE_ACCESS_CHECK : 0),
                               NULL,
                               NULL);

    Status = ZwOpenFile(
                 &hFile,
                 bAsCaller ? FILE_READ_DATA : 0, /* the right to read the file, not only its attributes */
                 &ObjectAttributes,
                 &IoStatusBlock,
                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                 0);

    if (!NT_SUCCESS(Status))
    {
        DPRINT("ZwOpenFile() failed (Status = 0x%lx)\n", Status);
        return FALSE;
    }

    Status = ZwQueryObject(hFile, ObjectNameInformation, NameInfo, Size, &Desired);
    ZwClose(hFile);
    if (!NT_SUCCESS(Status))
    {
        DPRINT("ZwQueryObject() failed (Status = %lx)\n", Status);
        return FALSE;
    }

    return TRUE;
}

static BOOL
EqualFamilyInfo(const FONTFAMILYINFO *pInfo1, const FONTFAMILYINFO *pInfo2)
{
    const ENUMLOGFONTEXW *pLog1 = &pInfo1->EnumLogFontEx;
    const ENUMLOGFONTEXW *pLog2 = &pInfo2->EnumLogFontEx;
    const LOGFONTW *plf1 = &pLog1->elfLogFont;
    const LOGFONTW *plf2 = &pLog2->elfLogFont;

    if (_wcsicmp(plf1->lfFaceName, plf2->lfFaceName) != 0)
    {
        return FALSE;
    }

    if (_wcsicmp(pLog1->elfStyle, pLog2->elfStyle) != 0)
    {
        return FALSE;
    }

    return TRUE;
}

static VOID
IntAddNameFromFamInfo(LPWSTR psz, FONTFAMILYINFO *FamInfo)
{
    wcscat(psz, FamInfo->EnumLogFontEx.elfLogFont.lfFaceName);
    if (FamInfo->EnumLogFontEx.elfStyle[0] &&
        _wcsicmp(FamInfo->EnumLogFontEx.elfStyle, L"Regular") != 0)
    {
        wcscat(psz, L" ");
        wcscat(psz, FamInfo->EnumLogFontEx.elfStyle);
    }
}

/* The whole family name of the font of a realized text object, which the caller has locked. The caller frees the name. */
NTSTATUS
FASTCALL
TextIntGetFamilyName(_In_ PTEXTOBJ TextObj, _Out_ PUNICODE_STRING Name)
{
    NTSTATUS Status;

    RtlInitUnicodeString(Name, NULL);
    IntLockFreeType();
    Status = IntGetFontLocalizedName(Name, (ObjToGDI(TextObj->Font, FONT))->SharedFace, TT_NAME_ID_FONT_FAMILY,
                                     gusLanguageID);
    IntUnLockFreeType();
    return Status;
}

NTSTATUS
FASTCALL
TextIntRealizeFont(HFONT FontHandle, PTEXTOBJ pTextObj)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PTEXTOBJ TextObj;
    PPROCESSINFO Win32Process;
    ULONG MatchPenalty;
    LOGFONTW *pLogFont;
    TERMINATED_LOGFONTW Substituted;
    LOGFONTW *pSubstitutedLogFont = &Substituted.LogFont;
    LOGFONTW Key;
    PREALIZE_CACHE_ENTRY CacheEntry = NULL;
    BOOLEAN Cacheable, Hit = FALSE;
    BOOL IsUnknownFace = FALSE;

    ASSERT_FREETYPE_LOCK_NOT_HELD();

    if (!pTextObj)
    {
        TextObj = TEXTOBJ_LockText(FontHandle);
        if (NULL == TextObj)
        {
            return STATUS_INVALID_HANDLE;
        }

        if (TextObj->fl & TEXTOBJECT_INIT)
        {
            TEXTOBJ_UnlockText(TextObj);
            return STATUS_SUCCESS;
        }
    }
    else
    {
        TextObj = pTextObj;
    }

    pLogFont = &TextObj->logfont.elfEnumLogfontEx.elfLogFont;

    /* substitute */
    IntCopyLogFont(&Substituted, pLogFont);
    SubstituteFontRecurse(pSubstitutedLogFont);
    /* The names of the fonts are compared with the first LF_FACESIZE - 1 characters (Windows 10) */
    pSubstitutedLogFont->lfFaceName[LF_FACESIZE - 1] = UNICODE_NULL;
    DPRINT("Font '%.32S,%u' is substituted by '%S,%u'.\n",
           pLogFont->lfFaceName, pLogFont->lfCharSet,
           pSubstitutedLogFont->lfFaceName, pSubstitutedLogFont->lfCharSet);

    MatchPenalty = 0xFFFFFFFF;

    Win32Process = PsGetCurrentProcessWin32Process();

    /* Search private fonts */
    IntLockFreeType();
    if (TextObj->Font)
    {
        /* Realized again because the private font it was realized to has been removed */
        FontGDI_Release(ObjToGDI(TextObj->Font, FONT));
        TextObj->Font = NULL;
    }
    IntLockProcessPrivateFonts(Win32Process);
    Cacheable = IsListEmpty(&Win32Process->PrivateFontListHead);
    if (!Cacheable)
    {
        IsUnknownFace = IntIsUnknownFaceRequest(pSubstitutedLogFont, &Win32Process->PrivateFontListHead);
        FindBestFontFromList(&TextObj->Font, &MatchPenalty, pSubstitutedLogFont,
                             &Win32Process->PrivateFontListHead, IsUnknownFace);
    }
    IntUnLockProcessPrivateFonts(Win32Process);

    /* Search system fonts, unless the same request was answered from the same list before */
    if (Cacheable)
    {
        PCHAR p;
        ULONG Hash = 2166136261u;
        SIZE_T Len = wcsnlen(pSubstitutedLogFont->lfFaceName, LF_FACESIZE);

        /* The key: the request up to the end of the face name, nothing after the name's terminator */
        RtlCopyMemory(&Key, pSubstitutedLogFont, sizeof(Key));
        if (Len < LF_FACESIZE)
            RtlZeroMemory(&Key.lfFaceName[Len], (LF_FACESIZE - Len) * sizeof(WCHAR));
        for (p = (PCHAR)&Key; p < (PCHAR)(&Key + 1); ++p)
            Hash = (Hash ^ (UCHAR)*p) * 16777619u;
        CacheEntry = &g_RealizeCache[Hash % REALIZE_CACHE_SIZE];

        /* No private font was searched (the list is empty), so the system list alone decides */
        if (CacheEntry->Generation == g_FontListGeneration &&
            RtlEqualMemory(&CacheEntry->LogFont, &Key, sizeof(Key)))
        {
            TextObj->Font = CacheEntry->Font;
            MatchPenalty = CacheEntry->Penalty;
            Hit = TRUE;
        }
    }
    if (!Hit)
    {
        if (Cacheable)
            IsUnknownFace = IntIsUnknownFaceRequest(pSubstitutedLogFont, NULL);
        FindBestFontFromList(&TextObj->Font, &MatchPenalty, pSubstitutedLogFont,
                             &g_FontListHead, IsUnknownFace);
        if (Cacheable && TextObj->Font)
        {
            CacheEntry->Generation = g_FontListGeneration;
            CacheEntry->Penalty = MatchPenalty;
            CacheEntry->Font = TextObj->Font;
            CacheEntry->LogFont = Key;
        }
    }

    /* The logical font keeps the font it is realized to until LFONT_vCleanup(),
     * even if the font is removed meanwhile */
    if (TextObj->Font)
        ++(ObjToGDI(TextObj->Font, FONT))->RefCount;
    IntUnLockFreeType();

    if (NULL == TextObj->Font)
    {
        DPRINT1("Request font %.32S not found, no fonts loaded at all\n",
                pLogFont->lfFaceName);
        Status = STATUS_NOT_FOUND;
    }
    else
    {
        UNICODE_STRING Name;
        PFONTGDI FontGdi = ObjToGDI(TextObj->Font, FONT);
        PSHARED_FACE SharedFace = FontGdi->SharedFace;

        TextObj->TextFace[0] = UNICODE_NULL;
        IntLockFreeType();
        if (MatchFontNames(SharedFace, pSubstitutedLogFont->lfFaceName))
        {
            IntUnLockFreeType();
            /* The part of the name that was compared: at most LF_FACESIZE - 1 characters */
            RtlStringCchCopyW(TextObj->TextFace, LF_FACESIZE, pLogFont->lfFaceName);
        }
        else if (IsLongerFontName(SharedFace, pSubstitutedLogFont->lfFaceName, TT_NAME_ID_FULL_NAME) &&
                 !IsLongerFontName(SharedFace, pSubstitutedLogFont->lfFaceName, TT_NAME_ID_FONT_FAMILY))
        {
            IntUnLockFreeType();
            /* Found by a longer full name: the name asked for, which can use all LF_FACESIZE characters */
            RtlStringCchCopyNW(TextObj->TextFace, _countof(TextObj->TextFace), pLogFont->lfFaceName, LF_FACESIZE);
        }
        else
        {
            RtlInitUnicodeString(&Name, NULL);
            Status = IntGetFontLocalizedName(&Name, SharedFace, TT_NAME_ID_FONT_FAMILY, gusLanguageID);
            IntUnLockFreeType();
            if (NT_SUCCESS(Status))
            {
                /* truncated copy */
                IntUnicodeStringToBuffer(TextObj->TextFace, sizeof(TextObj->TextFace), &Name);
                RtlFreeUnicodeString(&Name);
            }
        }

        // Need hdev, when freetype is loaded need to create DEVOBJ for
        // Consumer and Producer.
        TextObj->Font->iUniq = 1; // Now it can be cached.
        IntFontType(FontGdi);
        FontGdi->flType = TextObj->Font->flFontType;
        /* The requested style stays in TextObj->logfont: FillTM reads it from there per realization */

        TextObj->fl |= TEXTOBJECT_INIT;
        Status = STATUS_SUCCESS;
    }

    if (!pTextObj) TEXTOBJ_UnlockText(TextObj);

    ASSERT((NT_SUCCESS(Status) ^ (NULL == TextObj->Font)) != 0);

    return Status;
}

BOOL
FASTCALL
IntGdiGetFontResourceInfo(
    PUNICODE_STRING FileName,
    PVOID pBuffer,
    DWORD *pdwBytes,
    DWORD dwType)
{
    UNICODE_STRING EntryFileName;
    POBJECT_NAME_INFORMATION NameInfo1 = NULL, NameInfo2 = NULL;
    PLIST_ENTRY ListEntry;
    PFONT_ENTRY FontEntry;
    ULONG Size, i, Count;
    LPBYTE pbBuffer;
    BOOL IsEqual;
    FONTFAMILYINFO *FamInfo = NULL;
    const ULONG MaxFamInfo = 64;
    const ULONG MAX_FAM_INFO_BYTES = sizeof(FONTFAMILYINFO) * MaxFamInfo;
    BOOL bSuccess;
    const ULONG NAMEINFO_SIZE = sizeof(OBJECT_NAME_INFORMATION) + MAX_PATH * sizeof(WCHAR);

    DPRINT("IntGdiGetFontResourceInfo: dwType == %lu\n", dwType);

    do
    {
        /* Create buffer for full path name */
        NameInfo1 = ExAllocatePoolWithTag(PagedPool, NAMEINFO_SIZE, TAG_FINF);
        if (!NameInfo1)
            break;

        /* Get the full path name */
        if (!IntGetFullFileName(NameInfo1, NAMEINFO_SIZE, FileName, TRUE))
            break;

        /* Create a buffer for the entries' names */
        NameInfo2 = ExAllocatePoolWithTag(PagedPool, NAMEINFO_SIZE, TAG_FINF);
        if (!NameInfo2)
            break;

        FamInfo = ExAllocatePoolWithTag(PagedPool, MAX_FAM_INFO_BYTES, TAG_FINF);
    } while (0);

    if (!NameInfo1 || !NameInfo2 || !FamInfo)
    {
        if (NameInfo2)
            ExFreePoolWithTag(NameInfo2, TAG_FINF);

        if (NameInfo1)
            ExFreePoolWithTag(NameInfo1, TAG_FINF);

        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    Count = 0;

    /* Try to find the pathname in the global font list */
    IntLockFreeType();
    for (ListEntry = g_FontListHead.Flink; ListEntry != &g_FontListHead;
         ListEntry = ListEntry->Flink)
    {
        FontEntry = CONTAINING_RECORD(ListEntry, FONT_ENTRY, ListEntry);
        if (FontEntry->Font->Filename == NULL)
            continue;

        RtlInitUnicodeString(&EntryFileName , FontEntry->Font->Filename);
        if (!IntGetFullFileName(NameInfo2, NAMEINFO_SIZE, &EntryFileName, FALSE))
            continue;

        if (!RtlEqualUnicodeString(&NameInfo1->Name, &NameInfo2->Name, FALSE))
            continue;

        IsEqual = FALSE;
        FontFamilyFillInfo(&FamInfo[Count], FontEntry->FaceName.Buffer,
                           NULL, FontEntry->Font);
        for (i = 0; i < Count; ++i)
        {
            if (EqualFamilyInfo(&FamInfo[i], &FamInfo[Count]))
            {
                IsEqual = TRUE;
                break;
            }
        }
        if (!IsEqual)
        {
            /* Found */
            ++Count;
            if (Count >= MaxFamInfo)
                break;
        }
    }
    IntUnLockFreeType();

    /* Free the buffers */
    ExFreePoolWithTag(NameInfo1, TAG_FINF);
    ExFreePoolWithTag(NameInfo2, TAG_FINF);

    if (Count == 0 && dwType != 5)
    {
        /* Font could not be found in system table
           dwType == 5 will still handle this */
        ExFreePoolWithTag(FamInfo, TAG_FINF);
        return FALSE;
    }

    bSuccess = FALSE;
    switch (dwType)
    {
    case 0: /* FIXME: Returns 1 or 2, don't know what this is atm */
        Size = sizeof(DWORD);
        if (*pdwBytes == 0)
        {
            *pdwBytes = Size;
            bSuccess = TRUE;
        }
        else if (pBuffer)
        {
            if (*pdwBytes >= Size)
            {
                *(DWORD*)pBuffer = Count;
            }
            *pdwBytes = Size;
            bSuccess = TRUE;
        }
        break;

    case 1: /* copy the font title */
        /* calculate the required size */
        Size = 0;
        for (i = 0; i < Count; ++i)
        {
            if (i > 0)
                Size += 3;  /* " & " */
            Size += wcslen(FamInfo[i].EnumLogFontEx.elfLogFont.lfFaceName);
            if (FamInfo[i].EnumLogFontEx.elfStyle[0] &&
                _wcsicmp(FamInfo[i].EnumLogFontEx.elfStyle, L"Regular") != 0)
            {
                Size += 1 + wcslen(FamInfo[i].EnumLogFontEx.elfStyle);
            }
        }
        Size += 2;  /* "\0\0" */
        Size *= sizeof(WCHAR);

        if (*pdwBytes == 0)
        {
            *pdwBytes = Size;
            bSuccess = TRUE;
        }
        else if (pBuffer)
        {
            if (*pdwBytes >= Size)
            {
                /* store font title to buffer */
                WCHAR *psz = pBuffer;
                *psz = 0;
                for (i = 0; i < Count; ++i)
                {
                    if (i > 0)
                        wcscat(psz, L" & ");
                    IntAddNameFromFamInfo(psz, &FamInfo[i]);
                }
                psz[wcslen(psz) + 1] = UNICODE_NULL;
                *pdwBytes = Size;
                bSuccess = TRUE;
            }
            else
            {
                *pdwBytes = 1024;       /* this is confirmed value */
            }
        }
        break;

    case 2: /* Copy an array of LOGFONTW */
        Size = Count * sizeof(LOGFONTW);
        if (*pdwBytes == 0)
        {
            *pdwBytes = Size;
            bSuccess = TRUE;
        }
        else if (pBuffer)
        {
            if (*pdwBytes >= Size)
            {
                pbBuffer = (LPBYTE)pBuffer;
                for (i = 0; i < Count; ++i)
                {
                    FamInfo[i].EnumLogFontEx.elfLogFont.lfWidth = 0;
                    RtlCopyMemory(pbBuffer, &FamInfo[i].EnumLogFontEx.elfLogFont, sizeof(LOGFONTW));
                    pbBuffer += sizeof(LOGFONTW);
                }
            }
            *pdwBytes = Size;
            bSuccess = TRUE;
        }
        else
        {
            *pdwBytes = 1024;       /* this is confirmed value */
        }
        break;

    case 3:
        Size = sizeof(DWORD);
        if (*pdwBytes == 0)
        {
            *pdwBytes = Size;
            bSuccess = TRUE;
        }
        else if (pBuffer)
        {
            if (*pdwBytes >= Size)
            {
                /* FIXME: What exactly is copied here? */
                *(DWORD*)pBuffer = 1;
            }
            *pdwBytes = Size;
            bSuccess = TRUE;
        }
        break;

    case 4:     /* full file path */
        if (FileName->Length >= 4 * sizeof(WCHAR))
        {
            /* The beginning of FileName is \??\ */
            LPWSTR pch = FileName->Buffer + 4;
            DWORD Length = FileName->Length - 4 * sizeof(WCHAR);

            Size = Length + sizeof(WCHAR);
            if (*pdwBytes == 0)
            {
                *pdwBytes = Size;
                bSuccess = TRUE;
            }
            else if (pBuffer)
            {
                if (*pdwBytes >= Size)
                {
                    RtlCopyMemory(pBuffer, pch, Size);
                }
                *pdwBytes = Size;
                bSuccess = TRUE;
            }
        }
        break;

    case 5: /* Looks like a BOOL that is copied, TRUE, if the font was not found */
        Size = sizeof(BOOL);
        if (*pdwBytes == 0)
        {
            *pdwBytes = Size;
            bSuccess = TRUE;
        }
        else if (pBuffer)
        {
            if (*pdwBytes >= Size)
            {
                *(BOOL*)pBuffer = Count == 0;
            }
            *pdwBytes = Size;
            bSuccess = TRUE;
        }
        break;
    }
    ExFreePoolWithTag(FamInfo, TAG_FINF);

    return bSuccess;
}


BOOL
FASTCALL
ftGdiRealizationInfo(PFONTGDI Font, PREALIZATION_INFO Info)
{
    FT_Face Face = Font->SharedFace->Face;

    /* A face with outlines is scalable even when it also carries strikes */
    if (FT_IS_SCALABLE(Face))
        Info->iTechnology = RI_TECH_SCALABLE;
    else if (FT_HAS_FIXED_SIZES(Face))
        Info->iTechnology = RI_TECH_BITMAP;
    else
        Info->iTechnology = RI_TECH_FIXED;
    /* Bit 0x100 is set for every font, as Windows does */
    Info->iTechnology |= 0x100;
    Info->iUniq = Font->FontObj.iUniq;
    Info->dwUnknown = Font->InstanceId;
    return TRUE;
}

/*
 * Realization ids, reported by GdiRealizationInfo and GetFontRealizationInfo (cache_num), which applications use as the
 * key of their own caches of font data and metrics. One id per realization: the face (its instance id), the size and
 * style asked for in the LOGFONT, and the world-to-device scaling of the DC. Two logical fonts with the same LOGFONT in
 * the same DC state share an id; another size or scaling gets another one; the id of a realization stays the same while
 * its entry lives.
 *
 * Each process has a table of its own, made on first use and freed when the process ends; ids are unique within the
 * process. The table holds REALIZATION_ID_SLOTS entries. An entry dies when the table is full and a realization that is not in
 * it is asked for: the entry used least recently is given to the new one, and the old realization gets a new id if it
 * is asked for again. Ids come from a counter: never 0, never one that an entry holds, nothing derived from an address.
 * Everything here runs under the FreeType lock.
 */
#define REALIZATION_ID_SLOTS 256

typedef struct _REALIZATION_KEY
{
    ULONG InstanceId;
    LONG lfHeight;
    LONG lfWidth;
    LONG lfEscapement;
    LONG lfOrientation;
    LONG lfWeight;
    ULONG lfItalic;
    FLOATOBJ efM11;
    FLOATOBJ efM12;
    FLOATOBJ efM21;
    FLOATOBJ efM22;
} REALIZATION_KEY;

typedef struct _REALIZATION_SLOT
{
    REALIZATION_KEY Key;
    ULONG Id;           /* 0: free */
    ULONG LastUse;
} REALIZATION_SLOT;

typedef struct _REALIZATION_TABLE
{
    REALIZATION_SLOT Slots[REALIZATION_ID_SLOTS];
    ULONG LastId;
    ULONG Use;
} REALIZATION_TABLE;

static BOOL
IntRealizationIdInUse(_In_ const REALIZATION_TABLE *Table, _In_ ULONG Id)
{
    ULONG i;

    for (i = 0; i < REALIZATION_ID_SLOTS; ++i)
    {
        if (Table->Slots[i].Id == Id)
            return TRUE;
    }
    return FALSE;
}

/* Frees the realization ids of a process that is ending */
VOID
FASTCALL
IntGdiCleanupRealizationIdsForProcess(_Inout_ PPROCESSINFO Win32Process)
{
    REALIZATION_TABLE *Table;

    IntLockFreeType();
    Table = Win32Process->pRealizationTable;
    Win32Process->pRealizationTable = NULL;
    IntUnLockFreeType();

    if (Table)
        ExFreePoolWithTag(Table, GDITAG_RFONT);
}

/* The id of a realization in the table of the calling process; 0 if the process has no table and none can be made */
static ULONG
IntGetRealizationId(
    _In_ const FONTGDI *FontGDI,
    _In_ const LOGFONTW *LogFont,
    _In_ const MATRIX *pmx)
{
    PPROCESSINFO Win32Process = PsGetCurrentProcessWin32Process();
    REALIZATION_TABLE *Table;
    REALIZATION_KEY Key;
    REALIZATION_SLOT *Slot, *Victim = NULL;
    ULONG i, Id;

    ASSERT_FREETYPE_LOCK_HELD();

    if (!Win32Process)
        return 0;
    Table = Win32Process->pRealizationTable;
    if (!Table)
    {
        Table = ExAllocatePoolZero(PagedPool, sizeof(*Table), GDITAG_RFONT);
        if (!Table)
            return 0;
        Win32Process->pRealizationTable = Table;
    }

    /* Zeroed first: keys are compared byte for byte */
    RtlZeroMemory(&Key, sizeof(Key));
    Key.InstanceId = FontGDI->InstanceId;
    Key.lfHeight = LogFont->lfHeight;
    Key.lfWidth = LogFont->lfWidth;
    Key.lfEscapement = LogFont->lfEscapement;
    Key.lfOrientation = LogFont->lfOrientation;
    Key.lfWeight = LogFont->lfWeight;
    Key.lfItalic = LogFont->lfItalic;
    Key.efM11 = pmx->efM11;
    Key.efM12 = pmx->efM12;
    Key.efM21 = pmx->efM21;
    Key.efM22 = pmx->efM22;

    ++Table->Use;
    for (i = 0; i < REALIZATION_ID_SLOTS; ++i)
    {
        Slot = &Table->Slots[i];
        if (Slot->Id == 0)
        {
            if (!Victim || Victim->Id != 0)
                Victim = Slot;
            continue;
        }
        if (RtlEqualMemory(&Slot->Key, &Key, sizeof(Key)))
        {
            Slot->LastUse = Table->Use;
            return Slot->Id;
        }
        /* The least recently used entry, unless a free one was found */
        if (!Victim ||
            (Victim->Id != 0 && Table->Use - Slot->LastUse > Table->Use - Victim->LastUse))
        {
            Victim = Slot;
        }
    }

    Victim->Id = 0;
    do
    {
        Id = ++Table->LastId;
    } while (Id == 0 || IntRealizationIdInUse(Table, Id));
    Victim->Key = Key;
    Victim->Id = Id;
    Victim->LastUse = Table->Use;
    return Id;
}

/* The realization info of a font that the caller holds through its locked logical font. The logical font holds a
   reference of the font, so the font stays even when it is removed meanwhile; it is read under the FreeType lock. */
BOOL
FASTCALL
ftGdiGetRealizationInfo(
    _In_ PFONTGDI FontGDI,
    _In_ const LOGFONTW *LogFont,
    _In_ const MATRIX *pmx,
    _Out_ PREALIZATION_INFO Info)
{
    ULONG Id;

    if (!FontGDI)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    IntLockFreeType();
    Id = IntGetRealizationId(FontGDI, LogFont, pmx);
    if (Id == 0)
    {
        IntUnLockFreeType();
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    ftGdiRealizationInfo(FontGDI, Info);
    Info->iUniq = Id;
    IntUnLockFreeType();
    return TRUE;
}

/* The caller holds the FreeType lock */
static PFONTGDI
IntFindFontByInstanceIdInList(_In_ PLIST_ENTRY ListHead, _In_ ULONG InstanceId)
{
    PLIST_ENTRY Entry;

    for (Entry = ListHead->Flink; Entry != ListHead; Entry = Entry->Flink)
    {
        PFONT_ENTRY FontEntry = CONTAINING_RECORD(Entry, FONT_ENTRY, ListEntry);
        if (FontEntry->Font && FontEntry->Font->InstanceId == InstanceId)
            return FontEntry->Font;
    }
    return NULL;
}

/* The caller holds the FreeType lock; private fonts of the calling process come first */
static PFONTGDI
IntFindFontByInstanceId(_In_ ULONG InstanceId)
{
    PPROCESSINFO Win32Process = PsGetCurrentProcessWin32Process();
    PFONTGDI FontGDI = NULL;

    ASSERT_FREETYPE_LOCK_HELD();

    if (InstanceId == 0)
        return NULL;

    if (Win32Process)
    {
        IntLockProcessPrivateFonts(Win32Process);
        FontGDI = IntFindFontByInstanceIdInList(&Win32Process->PrivateFontListHead, InstanceId);
        IntUnLockProcessPrivateFonts(Win32Process);
    }
    if (!FontGDI)
        FontGDI = IntFindFontByInstanceIdInList(&g_FontListHead, InstanceId);
    return FontGDI;
}

/* The caller holds the FreeType lock. Removing a font unlinks it under that lock before freeing it. */
static BOOLEAN
IntIsFontLinked(_In_ PFONTGDI FontGDI)
{
    PPROCESSINFO Win32Process = PsGetCurrentProcessWin32Process();
    PLIST_ENTRY Entry;
    BOOLEAN Found = FALSE;

    ASSERT_FREETYPE_LOCK_HELD();

    for (Entry = g_FontListHead.Flink; Entry != &g_FontListHead && !Found; Entry = Entry->Flink)
        Found = (CONTAINING_RECORD(Entry, FONT_ENTRY, ListEntry)->Font == FontGDI);

    if (!Found && Win32Process)
    {
        IntLockProcessPrivateFonts(Win32Process);
        for (Entry = Win32Process->PrivateFontListHead.Flink;
             Entry != &Win32Process->PrivateFontListHead && !Found;
             Entry = Entry->Flink)
        {
            Found = (CONTAINING_RECORD(Entry, FONT_ENTRY, ListEntry)->Font == FontGDI);
        }
        IntUnLockProcessPrivateFonts(Win32Process);
    }
    return Found;
}

static const WCHAR g_SystemRootPrefix[] = L"\\SystemRoot\\";
static const WCHAR g_DosDevicePrefix[] = L"\\??\\";
static const WCHAR g_DosDeviceUncPrefix[] = L"\\??\\UNC\\";

static BOOLEAN
IntHasFontPathPrefix(_In_ PCWSTR Path, _In_ PCWSTR Prefix)
{
    SIZE_T Length = wcslen(Prefix);
    return _wcsnicmp(Path, Prefix, Length) == 0;
}

/* The loader keeps NT names; user mode needs a Win32 path it can open */
static PWSTR
IntDuplicateFontFileNameAsWin32(_In_ PCWSTR NtName)
{
    UNICODE_STRING Root, Rest;
    SIZE_T Chars, UncChars = 0;
    PWSTR Result, Cursor;

    RtlInitUnicodeString(&Root, NULL);
    if (IntHasFontPathPrefix(NtName, g_DosDeviceUncPrefix))
    {
        RtlInitUnicodeString(&Rest, NtName + _countof(g_DosDeviceUncPrefix) - 1);
        UncChars = 2;
    }
    else if (IntHasFontPathPrefix(NtName, g_DosDevicePrefix))
    {
        RtlInitUnicodeString(&Rest, NtName + _countof(g_DosDevicePrefix) - 1);
    }
    else if (IntHasFontPathPrefix(NtName, g_SystemRootPrefix))
    {
        RtlInitUnicodeString(&Root, SharedUserData->NtSystemRoot);
        RtlInitUnicodeString(&Rest, NtName + _countof(g_SystemRootPrefix) - 2);
    }
    else
    {
        RtlInitUnicodeString(&Rest, NtName);
    }

    Chars = UncChars + Root.Length / sizeof(WCHAR) + Rest.Length / sizeof(WCHAR);
    Result = ExAllocatePoolWithTag(PagedPool, (Chars + 1) * sizeof(WCHAR), TAG_USTR);
    if (!Result)
        return NULL;

    Cursor = Result;
    if (UncChars)
    {
        *Cursor++ = L'\\';
        *Cursor++ = L'\\';
    }
    RtlCopyMemory(Cursor, Root.Buffer, Root.Length);
    Cursor += Root.Length / sizeof(WCHAR);
    RtlCopyMemory(Cursor, Rest.Buffer, Rest.Length);
    Cursor += Rest.Length / sizeof(WCHAR);
    *Cursor = UNICODE_NULL;
    return Result;
}

static VOID
IntQueryFontFileWriteTime(_In_ PCWSTR NtName, _Out_ PFILETIME WriteTime)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    FILE_BASIC_INFORMATION BasicInfo;
    HANDLE FileHandle;
    NTSTATUS Status;

    WriteTime->dwLowDateTime = 0;
    WriteTime->dwHighDateTime = 0;

    RtlInitUnicodeString(&Name, NtName);
    /* Only reached from a system call: the time is given if the calling thread may read the file's attributes */
    InitializeObjectAttributes(&ObjectAttributes, &Name,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK, NULL, NULL);
    Status = ZwOpenFile(&FileHandle, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &ObjectAttributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        return;

    Status = ZwQueryInformationFile(FileHandle, &Iosb, &BasicInfo, sizeof(BasicInfo), FileBasicInformation);
    if (NT_SUCCESS(Status))
    {
        WriteTime->dwLowDateTime = BasicInfo.LastWriteTime.LowPart;
        WriteTime->dwHighDateTime = BasicInfo.LastWriteTime.HighPart;
    }
    ZwClose(FileHandle);
}

/*
 * Describes the file of a font instance for NtGdiGetFontFileInfo. A font that was loaded from memory has an
 * empty path. On success the caller owns *ppInfo (TAG_FONT pool) and *pcbInfo is its size in bytes.
 */
BOOL
FASTCALL
ftGdiGetFontFileInfo(
    _In_ ULONG InstanceId,
    _In_ ULONG FileIndex,
    _Outptr_ PFONT_FILE_INFO *ppInfo,
    _Out_ PSIZE_T pcbInfo)
{
    PFONTGDI FontGDI;
    PWSTR NtName = NULL, Win32Name;
    PFONT_FILE_INFO Info;
    ULONG FileSize;
    SIZE_T Length, cbInfo;
    BOOLEAN FromFile;

    *ppInfo = NULL;
    *pcbInfo = 0;

    IntLockFreeType();
    FontGDI = IntFindFontByInstanceId(InstanceId);
    if (!FontGDI || FileIndex != 0)
    {
        IntUnLockFreeType();
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    FileSize = FontGDI->SharedFace->Memory->BufferSize;
    FromFile = (FontGDI->Filename != NULL);
    if (FromFile)
    {
        Length = (wcslen(FontGDI->Filename) + 1) * sizeof(WCHAR);
        NtName = ExAllocatePoolWithTag(PagedPool, Length, TAG_USTR);
        if (NtName)
            RtlCopyMemory(NtName, FontGDI->Filename, Length);
    }
    IntUnLockFreeType();

    if (FromFile && !NtName)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    if (NtName)
    {
        Win32Name = IntDuplicateFontFileNameAsWin32(NtName);
        if (!Win32Name)
        {
            ExFreePoolWithTag(NtName, TAG_USTR);
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
    }
    else
    {
        Win32Name = NULL;
    }

    Length = Win32Name ? wcslen(Win32Name) : 0;
    cbInfo = FIELD_OFFSET(FONT_FILE_INFO, path) + (Length + 1) * sizeof(WCHAR);
    Info = ExAllocatePoolWithTag(PagedPool, cbInfo, TAG_FONT);
    if (!Info)
    {
        if (NtName)
            ExFreePoolWithTag(NtName, TAG_USTR);
        if (Win32Name)
            ExFreePoolWithTag(Win32Name, TAG_USTR);
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    RtlZeroMemory(Info, cbInfo);
    Info->size.QuadPart = FileSize;
    if (NtName)
    {
        IntQueryFontFileWriteTime(NtName, &Info->writetime);
        RtlCopyMemory(Info->path, Win32Name, Length * sizeof(WCHAR));
        ExFreePoolWithTag(NtName, TAG_USTR);
        ExFreePoolWithTag(Win32Name, TAG_USTR);
    }

    *ppInfo = Info;
    *pcbInfo = cbInfo;
    return TRUE;
}

/* Copies bytes of the font file of an instance into a user mode buffer that the caller has probed */
BOOL
FASTCALL
ftGdiGetFontFileData(
    _In_ ULONG InstanceId,
    _In_ ULONG FileIndex,
    _In_ ULONGLONG Offset,
    _Out_writes_bytes_(cjBuf) PVOID pvBuf,
    _In_ SIZE_T cjBuf)
{
    PFONTGDI FontGDI;
    PSHARED_FACE SharedFace;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Size;

    IntLockFreeType();
    FontGDI = IntFindFontByInstanceId(InstanceId);
    if (!FontGDI || FileIndex != 0)
    {
        IntUnLockFreeType();
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    SharedFace = FontGDI->SharedFace;
    Size = SharedFace->Memory->BufferSize;
    if (cjBuf > Size || Offset > Size - cjBuf)
    {
        IntUnLockFreeType();
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (cjBuf == 0)
    {
        IntUnLockFreeType();
        EngSetLastError(ERROR_NOACCESS);
        return FALSE;
    }

    /* The reference keeps the data mapped while the lock is not held */
    SharedFace_AddRef(SharedFace);
    IntUnLockFreeType();

    _SEH2_TRY
    {
        RtlCopyMemory(pvBuf, (PUCHAR)SharedFace->Memory->Buffer + (SIZE_T)Offset, cjBuf);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    SharedFace_Release(SharedFace, TRUE);

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }
    return TRUE;
}

/* Tells how a font instance differs from the face it was made from, for NtGdiGetFontRealizationInfo */
BOOL
FASTCALL
ftGdiGetFontRealization(
    _In_ PFONTGDI FontGDI,
    _In_ const LOGFONTW *LogFont,
    _In_ const MATRIX *pmx,
    _Out_ PFONT_REALIZATION_INFO Info)
{
    REALIZATION_INFO ri;

    /* The logical font holds a counted reference of the font it is realized to, so the font stays valid even after
       it is removed. A font that is no longer linked (removed since it was realized) is refused all the same: that
       is a choice of what the call reports, not a guard of the font's lifetime. Checked under the lock. */
    IntLockFreeType();
    if (!FontGDI || !IntIsFontLinked(FontGDI))
    {
        IntUnLockFreeType();
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    Info->cache_num = IntGetRealizationId(FontGDI, LogFont, pmx);
    if (Info->cache_num == 0)
    {
        IntUnLockFreeType();
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    ftGdiRealizationInfo(FontGDI, &ri);
    Info->flags = ri.iTechnology;
    Info->instance_id = FontGDI->InstanceId;
    Info->file_count = 1;
    Info->face_index = (WORD)(FontGDI->SharedFace->Face->face_index & 0xFFFF);
    Info->simulations = 0;
    if (EMUBOLD_NEEDED(FontGDI->OriginalWeight, LogFont->lfWeight))
        Info->simulations |= 0x1;
    if (LogFont->lfItalic && !FontGDI->OriginalItalic)
        Info->simulations |= 0x2;
    IntUnLockFreeType();
    return TRUE;
}


DWORD
FASTCALL
ftGdiGetKerningPairs( PTEXTOBJ TextObj,
                      DWORD cPairs,
                      LPKERNINGPAIR pKerningPair)
{
    DWORD Count = 0;
    INT i = 0;
    PFONTGDI Font = ObjToGDI(TextObj->Font, FONT);
    FT_Face face = Font->SharedFace->Face;

    IntLockFreeType();
    /* The amounts are scaled to the realized font's size */
    if (FT_HAS_KERNING(face) && face->charmap && face->charmap->encoding == FT_ENCODING_UNICODE &&
        TextIntUpdateSize(TextObj, Font, FALSE))
    {
        FT_UInt previous_index = 0, glyph_index = 0;
        FT_ULong char_code, char_previous;
        FT_Vector delta;

        char_previous = char_code = FT_Get_First_Char(face, &glyph_index);

        while (glyph_index)
        {
            if (previous_index && glyph_index)
            {
                FT_Get_Kerning(face, previous_index, glyph_index, FT_KERNING_DEFAULT, &delta);

                if (pKerningPair && cPairs)
                {
                    pKerningPair[i].wFirst      = char_previous;
                    pKerningPair[i].wSecond     = char_code;
                    pKerningPair[i].iKernAmount = delta.x;
                    i++;
                    if (i == cPairs) break;
                }
                Count++;
            }
            previous_index = glyph_index;
            char_previous = char_code;
            char_code = FT_Get_Next_Char(face, char_code, &glyph_index);
        }
    }
    IntUnLockFreeType();
    return Count;
}


///////////////////////////////////////////////////////////////////////////
//
// Functions needing sorting.
//
///////////////////////////////////////////////////////////////////////////

LONG FASTCALL
IntGetFontFamilyInfo(HDC Dc,
                     const LOGFONTW *SafeLogFont,
                     PFONTFAMILYINFO SafeInfo,
                     LONG InfoCount)
{
    LONG AvailCount = 0;
    PPROCESSINFO Win32Process;

    /* Enumerate font families in the global list */
    IntLockFreeType();
    if (!GetFontFamilyInfoForList(SafeLogFont, SafeInfo, NULL, &AvailCount,
                                  InfoCount, &g_FontListHead))
    {
        IntUnLockFreeType();
        return -1;
    }

    /* Enumerate font families in the process local list */
    Win32Process = PsGetCurrentProcessWin32Process();
    IntLockProcessPrivateFonts(Win32Process);
    if (!GetFontFamilyInfoForList(SafeLogFont, SafeInfo, NULL, &AvailCount, InfoCount,
                                  &Win32Process->PrivateFontListHead))
    {
        IntUnLockProcessPrivateFonts(Win32Process);
        IntUnLockFreeType();
        return -1;
    }
    IntUnLockProcessPrivateFonts(Win32Process);
    IntUnLockFreeType();

    /* Enumerate font families in the registry */
    if (!GetFontFamilyInfoForSubstitutes(SafeLogFont, SafeInfo, &AvailCount, InfoCount))
    {
        return -1;
    }

    return AvailCount;
}

LONG NTAPI
NtGdiGetFontFamilyInfo(
    _In_ HDC Dc,
    _In_ const LOGFONTW *UnsafeLogFont,
    _Out_ PFONTFAMILYINFO UnsafeInfo,
    _Inout_ PLONG UnsafeInfoCount)
{
    NTSTATUS Status;
    TERMINATED_LOGFONTW SafeLogFont;
    PFONTFAMILYINFO Info;
    LONG GotCount, AvailCount, SafeInfoCount;
    ULONG DataSize;

    if (UnsafeLogFont == NULL || UnsafeInfo == NULL || UnsafeInfoCount == NULL)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return -1;
    }

    Status = MmCopyFromCaller(&SafeInfoCount, UnsafeInfoCount, sizeof(SafeInfoCount));
    if (!NT_SUCCESS(Status))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return -1;
    }
    GotCount = 0;
    Status = MmCopyToCaller(UnsafeInfoCount, &GotCount, sizeof(*UnsafeInfoCount));
    if (!NT_SUCCESS(Status))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return -1;
    }
    Status = MmCopyFromCaller(&SafeLogFont.LogFont, UnsafeLogFont, sizeof(LOGFONTW));
    if (!NT_SUCCESS(Status))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return -1;
    }
    SafeLogFont.Terminator = UNICODE_NULL;
    if (SafeInfoCount <= 0)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return -1;
    }

    /* Allocate space for a safe copy */
    Status = RtlULongMult(SafeInfoCount, sizeof(FONTFAMILYINFO), &DataSize);
    if (!NT_SUCCESS(Status) || DataSize > LONG_MAX)
    {
        DPRINT1("Overflowed.\n");
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return -1;
    }
    Info = ExAllocatePoolWithTag(PagedPool, DataSize, GDITAG_TEXT);
    if (Info == NULL)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return -1;
    }

    /* Retrieve the information */
    AvailCount = IntGetFontFamilyInfo(Dc, &SafeLogFont.LogFont, Info, SafeInfoCount);
    GotCount = min(AvailCount, SafeInfoCount);
    SafeInfoCount = AvailCount;

    /* Return data to caller */
    if (GotCount > 0)
    {
        Status = RtlULongMult(GotCount, sizeof(FONTFAMILYINFO), &DataSize);
        if (!NT_SUCCESS(Status) || DataSize > LONG_MAX)
        {
            DPRINT1("Overflowed.\n");
            ExFreePoolWithTag(Info, GDITAG_TEXT);
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return -1;
        }
        Status = MmCopyToCaller(UnsafeInfo, Info, DataSize);
        if (!NT_SUCCESS(Status))
        {
            ExFreePoolWithTag(Info, GDITAG_TEXT);
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return -1;
        }
        Status = MmCopyToCaller(UnsafeInfoCount, &SafeInfoCount, sizeof(*UnsafeInfoCount));
        if (!NT_SUCCESS(Status))
        {
            ExFreePoolWithTag(Info, GDITAG_TEXT);
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return -1;
        }
    }

    ExFreePoolWithTag(Info, GDITAG_TEXT);

    return GotCount;
}


/*
 * Calculate X and Y disposition of the text.
 * NOTE: The disposition can be negative.
 */
static BOOL
IntGetTextDisposition(
    _Out_ LONGLONG *pX64,
    _Out_ LONGLONG *pY64,
    _In_reads_(Count) PCWCH String,
    _In_ INT Count,
    _In_opt_ const INT *Dx,
    _In_ FT_Fixed DxScale,
    _Inout_ PFONT_CACHE_ENTRY Cache,
    _In_ UINT fuOptions,
    _In_ BOOL bNoTransform,
    _Inout_ PFONTLINK_CHAIN pChain)
{
    LONGLONG X64 = 0, Y64 = 0;
    INT i, glyph_index;
    FT_Pos AdvanceX = 0, AdvanceY = 0;
    FT_Face face = Cache->Hashed.Face;
    FT_Vector vec;
    DWORD ch0;
    INT cUnits, iDx;

    ASSERT_FREETYPE_LOCK_HELD();

    for (i = 0; i < Count; i += cUnits)
    {
        /* As in TextIntGetTextExtentPoint: a lone surrogate is a code unit of its own */
        ch0 = String[i];
        cUnits = 1;
        if (IS_HIGH_SURROGATE(ch0) && i + 1 < Count && IS_LOW_SURROGATE(String[i + 1]) &&
            !(fuOptions & ETO_GLYPH_INDEX))
        {
            ch0 = Utf32FromSurrogatePair(ch0, String[i + 1]);
            cUnits = 2;
        }
        iDx = i + cUnits - 1;

        glyph_index = FontLink_Chain_FindGlyph(pChain, Cache, &face, ch0,
                                               (fuOptions & ETO_GLYPH_INDEX));
        Cache->Hashed.GlyphIndex = glyph_index;

        /* Only a width taken from the glyphs needs their advances */
        if (NULL == Dx)
        {
            FT_Error error = IntGetGlyphAdvance(Cache, &AdvanceX, &AdvanceY);
            if (error != FT_Err_Ok)
            {
                IntSetAdvanceError(error);
                return FALSE;
            }
        }

        if (NULL == Dx)
        {
            X64 += AdvanceX;
            Y64 -= AdvanceY;
        }
        else if (fuOptions & ETO_PDY)
        {
            vec.x = FT_MulFix(Dx[2 * iDx + 0] << 6, DxScale);
            vec.y = (Dx[2 * iDx + 1] << 6);
            if (!bNoTransform)
                FT_Vector_Transform(&vec, &Cache->Hashed.matTransform);
            X64 += vec.x;
            Y64 -= vec.y;
        }
        else
        {
            vec.x = FT_MulFix(Dx[iDx] << 6, DxScale);
            vec.y = 0;
            if (!bNoTransform)
                FT_Vector_Transform(&vec, &Cache->Hashed.matTransform);
            X64 += vec.x;
            Y64 -= vec.y;
        }
    }

    *pX64 = X64;
    *pY64 = Y64;
    return TRUE;
}

/* An axis-aligned underline or strike-out, cut to pClip (ETO_CLIPPED) if given */
static VOID
IntFillTextBox(PDC dc, INT X, INT Y, INT Width, INT Height, const RECTL *pClip, BRUSHOBJ *BrushObj)
{
    if (pClip)
    {
        /* The far corner in 64 bits: the caller's positions and distances can be anything */
        LONGLONG X2 = (LONGLONG)X + Width, Y2 = (LONGLONG)Y + Height;
        LONGLONG Left = max(min((LONGLONG)X, X2), (LONGLONG)pClip->left);
        LONGLONG Right = min(max((LONGLONG)X, X2), (LONGLONG)pClip->right);
        LONGLONG Top = max(min((LONGLONG)Y, Y2), (LONGLONG)pClip->top);
        LONGLONG Bottom = min(max((LONGLONG)Y, Y2), (LONGLONG)pClip->bottom);

        if (Left >= Right || Top >= Bottom)
            return;

        X = (INT)Left;
        Y = (INT)Top;
        Width = (INT)(Right - Left);
        Height = (INT)(Bottom - Top);
    }

    IntEngFillBox(dc, X, Y, Width, Height, BrushObj);
}

/* A rotated underline or strike-out: the parallelogram from (X, Y) with the sides (DX, DY) and (SideX, SideY),
 * cut to pClip by each of its four edges in turn. A parallelogram gains at most one corner per edge; the
 * room for them is checked at every write all the same, as the input is the caller's. */
static VOID
IntFillTextQuad(PDC dc, LONGLONG X, LONGLONG Y, LONGLONG DX, LONGLONG DY, LONG SideX, LONG SideY,
                const RECTL *pClip, BRUSHOBJ *BrushObj)
{
    const LONGLONG QuadX[4] = { X, X + DX, X + SideX + DX, X + SideX };
    const LONGLONG QuadY[4] = { Y, Y + DY, Y + SideY + DY, Y + SideY };
    POINTL Buffer[2][8];
    UINT Count = 4, NewCount, i, Edge;
    POINTL *In = Buffer[0], *Out = Buffer[1], *Swap;

    /* Keep to the 28-bit coordinate space, so that the products below fit */
    for (i = 0; i < 4; i++)
    {
        In[i].x = pClip ? INTERNAL_lClampCoord(QuadX[i]) : (LONG)QuadX[i];
        In[i].y = pClip ? INTERNAL_lClampCoord(QuadY[i]) : (LONG)QuadY[i];
    }

    /* Clamping can bend it: what is no parallelogram any more draws nothing */
    if (pClip && ((LONGLONG)In[0].x + In[2].x != (LONGLONG)In[1].x + In[3].x ||
                  (LONGLONG)In[0].y + In[2].y != (LONGLONG)In[1].y + In[3].y))
    {
        return;
    }

    for (Edge = 0; pClip && Edge < 4; Edge++)
    {
        BOOL bVertical = (Edge < 2); /* left and right, then top and bottom */
        LONG Limit = (Edge == 0) ? pClip->left : (Edge == 1) ? pClip->right :
                     (Edge == 2) ? pClip->top : pClip->bottom;
        LONG Sign = (Edge & 1) ? -1 : 1;

        NewCount = 0;
        for (i = 0; i < Count; i++)
        {
            POINTL A = In[i], B = In[(i + 1) % Count];
            LONGLONG DistA = (LONGLONG)Sign * ((bVertical ? A.x : A.y) - (LONGLONG)Limit);
            LONGLONG DistB = (LONGLONG)Sign * ((bVertical ? B.x : B.y) - (LONGLONG)Limit);

            if (DistA >= 0)
            {
                if (NewCount >= ARRAYSIZE(Buffer[0]))
                    return;
                Out[NewCount++] = A;
            }

            if ((DistA < 0 && DistB > 0) || (DistA > 0 && DistB < 0))
            {
                POINTL Cut;

                if (bVertical)
                {
                    Cut.x = Limit;
                    Cut.y = A.y + (LONG)(((LONGLONG)B.y - A.y) * DistA / (DistA - DistB));
                }
                else
                {
                    Cut.x = A.x + (LONG)(((LONGLONG)B.x - A.x) * DistA / (DistA - DistB));
                    Cut.y = Limit;
                }
                if (NewCount >= ARRAYSIZE(Buffer[0]))
                    return;
                Out[NewCount++] = Cut;
            }
        }

        ASSERT(NewCount <= ARRAYSIZE(Buffer[0]));
        Count = NewCount;
        if (Count < 3)
            return;

        Swap = In;
        In = Out;
        Out = Swap;
    }

    IntEngFillPolygon(dc, In, Count, BrushObj);
}

BOOL
APIENTRY
IntExtTextOutW(
    _In_ PDC dc,
    _In_ INT XStart,
    _In_ INT YStart,
    _In_ UINT fuOptions,
    _In_opt_ PRECTL lprc,
    _In_reads_opt_(Count) PCWCH String,
    _In_ INT Count,
    _In_opt_ const INT *Dx,
    _In_ DWORD dwCodePage)
{
    /*
     * FIXME:
     * Call EngTextOut, which does the real work (calling DrvTextOut where
     * appropriate)
     */

    PDC_ATTR pdcattr;
    SURFOBJ *psoDest, *psoGlyph = NULL;
    SURFACE *psurf;
    INT glyph_index, i, cUnits, iDx;
    FT_Face face;
    FT_BitmapGlyph realglyph, ownedglyph = NULL;
    BOOL bOwned;
    LONGLONG X64, Y64, RealXStart64, RealYStart64, DeltaX64, DeltaY64;
    RECTL DestRect, MaskRect, BlitRect, ClipRect = { 0, 0, 0, 0 };
    HBITMAP hbmGlyph = NULL;
    SIZEL glyphSize;
    FONTOBJ *FontObj;
    PFONTGDI FontGDI;
    PTEXTOBJ TextObj = NULL;
    EXLATEOBJ exloRGB2Dst, exloDst2RGB;
    POINT Start;
    PMATRIX pmxWorldToDevice;
    FT_Vector vecAscent64, vecDescent64, vec;
    LOGFONTW *plf;
    BOOL bResult, bLcdGlyph, bDraw;
    FONT_CACHE_ENTRY Cache;
    FT_Matrix mat;
    FT_Fixed DxScale = 1 << 16;
    BOOL bNoTransform, bTurned, bLevel, bPenOnLine;
    DWORD ch0;
    const DWORD del = 0x7f, nbsp = 0xa0; // DEL is ASCII DELETE and nbsp is a non-breaking space
    FONTLINK_CHAIN Chain;
    SIZE spaceWidth;
    RECTL rclOuter;

    /* Check if String is valid */
    if (Count > 0xFFFF || (Count > 0 && String == NULL))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (PATH_IsPathOpen(dc->dclevel))
    {
        return PATH_ExtTextOut(dc,
                               XStart, YStart,
                               fuOptions,
                               lprc,
                               String, Count,
                               Dx);
    }

    /* A redirected window presents what the string draws (DC_vRedirAddDrawn below), not the whole clip */
    rclOuter = dc->rclRedirDraw;
    DC_vPrepareDCsForBlitEx(dc, NULL, NULL, NULL, DCPREP_ACCUM_DEST);

    if (!dc->dclevel.pSurface)
    {
        /* Memory DC with no surface selected */
        bResult = TRUE;
        goto Cleanup;
    }

    pdcattr = dc->pdcattr;
    if (pdcattr->flTextAlign & TA_UPDATECP)
    {
        Start.x = pdcattr->ptlCurrent.x;
        Start.y = pdcattr->ptlCurrent.y;
    }
    else
    {
        Start.x = XStart;
        Start.y = YStart;
    }

    IntLPtoDP(dc, &Start, 1);
    RealXStart64 = ((LONGLONG)Start.x + dc->ptlDCOrig.x) << 6;
    RealYStart64 = ((LONGLONG)Start.y + dc->ptlDCOrig.y) << 6;

    MaskRect.left = 0;
    MaskRect.top = 0;

    psurf = dc->dclevel.pSurface;
    psoDest = &psurf->SurfObj;

    pmxWorldToDevice = DC_pmxWorldToDevice(dc);

    if (pdcattr->ulDirty_ & DIRTY_BACKGROUND)
        DC_vUpdateBackgroundBrush(dc);

    if (lprc && (fuOptions & (ETO_CLIPPED | ETO_OPAQUE)))
    {
        /* Nothing is drawn outside the 28-bit coordinate space, and clamping
           to it keeps the offset and the extents below from overflowing for a
           rectangle reaching INT_MAX (DrawText, WinForms TextRenderer) */
        if (DC_bMirrored(dc))
        {
            /* One whose left side is the greater one covers the pixels between its sides (measured on Windows 10) */
            BOOL bReversed = lprc->left > lprc->right;

            IntLPtoDPBox(dc, lprc);
            RECTL_vMakeWellOrdered(lprc);
            if (bReversed && lprc->right != LONG_MIN)
                lprc->right--;
        }
        else
        {
            IntLPtoDP(dc, (POINT*)lprc, 2);
        }
        lprc->left   = INTERNAL_lClampCoord((LONGLONG)lprc->left + dc->ptlDCOrig.x);
        lprc->top    = INTERNAL_lClampCoord((LONGLONG)lprc->top + dc->ptlDCOrig.y);
        lprc->right  = INTERNAL_lClampCoord((LONGLONG)lprc->right + dc->ptlDCOrig.x);
        lprc->bottom = INTERNAL_lClampCoord((LONGLONG)lprc->bottom + dc->ptlDCOrig.y);

        /* Clipped to an empty rectangle (e.g. one entirely beyond the coordinate
           space, clamped to its edge), the text draws nothing */
        if ((fuOptions & ETO_CLIPPED) && !(pdcattr->flTextAlign & TA_UPDATECP) &&
            (lprc->left == lprc->right || lprc->top == lprc->bottom))
        {
            bResult = TRUE;
            goto Cleanup;
        }
    }

    if (lprc && (fuOptions & ETO_CLIPPED))
    {
        /* in device units, ordered: a mirrored DC or a flipped mapping mode swaps the edges */
        ClipRect = *(const RECTL *)lprc;
        RECTL_vMakeWellOrdered(&ClipRect);
    }

    if (lprc && (fuOptions & ETO_OPAQUE))
    {
        IntEngFillBox(dc,
                      lprc->left, lprc->top,
                      lprc->right - lprc->left, lprc->bottom - lprc->top,
                      &dc->eboBackground.BrushObject);
        fuOptions &= ~ETO_OPAQUE;
    }
    else
    {
        if (pdcattr->jBkMode == OPAQUE)
        {
            fuOptions |= ETO_OPAQUE;
        }
    }

    TextObj = RealizeFontInit(pdcattr->hlfntNew);
    if (TextObj == NULL)
    {
        bResult = FALSE;
        goto Cleanup;
    }

    FontObj = TextObj->Font;
    ASSERT(FontObj);
    FontGDI = ObjToGDI(FontObj, FONT);
    ASSERT(FontGDI);

    IntLockFreeType();
    Cache.Hashed.Face = face = FontGDI->SharedFace->Face;

    plf = &TextObj->logfont.elfEnumLogfontEx.elfLogFont;
    Cache.Hashed.lfHeight = plf->lfHeight;
    Cache.Hashed.lfWidth = plf->lfWidth;
    Cache.Hashed.Aspect.Emu.Italic = (plf->lfItalic && !FontGDI->OriginalItalic);
    Cache.Hashed.Aspect.NaturalWidth = (BYTE)IntGetNaturalWidthMode(dc, FontGDI, plf);

    if (IntIsFontRenderingEnabled())
        Cache.Hashed.Aspect.RenderMode = (BYTE)IntGetFontRenderMode(plf);
    else
        Cache.Hashed.Aspect.RenderMode = (BYTE)FT_RENDER_MODE_MONO;

    /* A 1 bpp surface has no gray levels: smoothed glyphs would be thresholded away, leaving
       next to nothing. The glyphs are made bilevel for it, whatever the quality asked for. The
       advances are those of the bilevel load at every quality, as the measuring functions say for it. */
    if (psoDest->iBitmapFormat == BMF_1BPP)
        Cache.Hashed.Aspect.RenderMode = (BYTE)FT_RENDER_MODE_MONO;

    if (!TextIntUpdateSize(TextObj, FontGDI, FALSE))
    {
        IntUnLockFreeType();
        bResult = FALSE;
        goto Cleanup;
    }
    Cache.Hashed.Aspect.Emu.Bold = IntGetEmuBoldMode(FontGDI, plf, IntIsDcInPixels(dc));

    FontLink_Chain_Init(&Chain, TextObj, face);

    /* Apply lfEscapement */
    if (FT_IS_SCALABLE(face) && plf->lfEscapement != 0)
        IntEscapeMatrix(&Cache.Hashed.matTransform, plf->lfEscapement);
    else
        Cache.Hashed.matTransform = identityMat;

    /* Apply the world transformation */
    IntMatrixFromMx(&mat, pmxWorldToDevice);
    /* Is the line of the text turned in the page, and does it run along x of a page that is neither turned nor flipped? */
    bTurned = (Cache.Hashed.matTransform.yx != 0 || Cache.Hashed.matTransform.xx <= 0);
    bLevel = (!bTurned && mat.xy == 0 && mat.yx == 0 && mat.xx > 0 && mat.yy > 0);
    /*
     * FIXME: the pen leaves the line of the text in these cases, and the current position keeps to the last glyph:
     * a layout from right to left mirrors the page of a memory DC only, a flipped page does not turn the line the other
     * way in the compatible graphics mode, and Dx runs along x of the page instead of along a turned line (see
     * bNoTransform).
     */
    bPenOnLine = (!(pdcattr->dwLayout & LAYOUT_RTL) || DC_bMirrored(dc)) &&
                 !(bTurned && pdcattr->iGraphicsMode != GM_ADVANCED && (mat.xx < 0 || mat.yy < 0));
    if (pdcattr->iGraphicsMode != GM_ADVANCED)
    {
        if (!FT_IS_SCALABLE(face))
        {
            /* A bitmap font keeps its size: a transform would move its advances and leave its glyphs */
            mat = identityMat;
        }
        else
        {
            /*
             * In the compatible graphics mode the page to device transform only scales the text: the glyphs stay
             * upright and read from left to right whatever it flips. The height follows the vertical factor, and so
             * does the width, unless the font asks for one: that width and the distances in Dx are logical units
             * along the line and follow the horizontal factor. An element that saturated has no positive
             * counterpart.
             */
            FT_Fixed ScaleX = labs(max(mat.xx, -MAXLONG)), ScaleY = labs(max(mat.yy, -MAXLONG));

            mat.xx = (plf->lfWidth != 0 && plf->lfEscapement == 0) ? ScaleX : ScaleY;
            mat.yy = ScaleY;
            mat.xy = mat.yx = 0;
            if (mat.xx != 0)
                DxScale = FT_DivFix(ScaleX, mat.xx);
        }
    }
    FT_Matrix_Multiply(&mat, &Cache.Hashed.matTransform);
    FT_Set_Transform(face, &Cache.Hashed.matTransform, NULL);

    /* Is there no transformation? */
    bNoTransform = ((mat.xy == 0) && (mat.yx == 0) &&
                    (mat.xx == (1 << 16)) && (mat.yy == (1 << 16)));
    if (bTurned && Dx && bNoTransform)
        bPenOnLine = FALSE;
    /* FIXME: left-aligned text in reading order has other widths on a page with a scale, which nothing here knows */
    if (((fuOptions & ETO_RTLREADING) || (pdcattr->flTextAlign & TA_RTLREADING)) &&
        !(pdcattr->flTextAlign & (TA_CENTER | TA_RIGHT)) && !DC_bMirrored(dc))
    {
        bPenOnLine = FALSE;
    }
    /* FIXME: emulated bold of a font with CFF outlines is wider here than it should be, see IntGetEmuBoldMode */
    if (Cache.Hashed.Aspect.Emu.Bold && FT_IS_SCALABLE(face) && !IntHasTrueTypeOutlines(face))
        bPenOnLine = FALSE;

    /* Colour stripes only line up with an upright glyph, so rotated and mirrored text is smoothed in gray. A scale
       without either, of a mapping mode or a world transform, keeps ClearType, except on the page of a printer
       (a memory DC with data of gdi32 at pvLDC): there only unscaled text has it. */
    if (Cache.Hashed.Aspect.RenderMode == FT_RENDER_MODE_LCD &&
        !(Cache.Hashed.matTransform.xy == 0 && Cache.Hashed.matTransform.yx == 0 &&
          Cache.Hashed.matTransform.xx > 0 && Cache.Hashed.matTransform.yy > 0 &&
          (dc->dctype != DCTYPE_MEMORY || !pdcattr->pvLDC ||
           (Cache.Hashed.matTransform.xx == (1 << 16) && Cache.Hashed.matTransform.yy == (1 << 16)))))
    {
        Cache.Hashed.Aspect.RenderMode = FT_RENDER_MODE_NORMAL;
    }

    /* Calculate the ascent point and the descent point */
    vecAscent64.x = 0;
    vecAscent64.y = (FontGDI->tmAscent << 6);
    FT_Vector_Transform(&vecAscent64, &Cache.Hashed.matTransform);
    vecDescent64.x = 0;
    vecDescent64.y = -(FontGDI->tmDescent << 6);
    FT_Vector_Transform(&vecDescent64, &Cache.Hashed.matTransform);

    /* Process the vertical alignment and fix the real starting point. */
#define VALIGN_MASK  (TA_TOP | TA_BASELINE | TA_BOTTOM)
    if ((pdcattr->flTextAlign & VALIGN_MASK) == TA_BASELINE)
    {
        NOTHING;
    }
    else if ((pdcattr->flTextAlign & VALIGN_MASK) == TA_BOTTOM)
    {
        RealXStart64 -= vecDescent64.x;
        RealYStart64 += vecDescent64.y;
    }
    else /* TA_TOP */
    {
        RealXStart64 -= vecAscent64.x;
        RealYStart64 += vecAscent64.y;
    }
#undef VALIGN_MASK

    /* Calculate the text width if necessary */
    if ((fuOptions & ETO_OPAQUE) || (pdcattr->flTextAlign & (TA_CENTER | TA_RIGHT)))
    {
        if (!IntGetTextDisposition(&DeltaX64, &DeltaY64, String, Count, Dx, DxScale, &Cache,
                                   fuOptions, bNoTransform, &Chain))
        {
            FontLink_Chain_Finish(&Chain);
            IntUnLockFreeType();
            bResult = FALSE;
            goto Cleanup;
        }

        /* Adjust the horizontal position by horizontal alignment */
        if ((pdcattr->flTextAlign & TA_CENTER) == TA_CENTER)
        {
            RealXStart64 -= DeltaX64 / 2;
            RealYStart64 -= DeltaY64 / 2;
        }
        else if ((pdcattr->flTextAlign & TA_RIGHT) == TA_RIGHT)
        {
            RealXStart64 -= DeltaX64;
            RealYStart64 -= DeltaY64;
        }

        /* Fill background */
        if (fuOptions & ETO_OPAQUE)
        {
            INT X0 = (RealXStart64 + vecAscent64.x + 32) >> 6;
            INT Y0 = (RealYStart64 - vecAscent64.y + 32) >> 6;
            INT DX = (DeltaX64 >> 6);
            if (Cache.Hashed.matTransform.xy == 0 && Cache.Hashed.matTransform.yx == 0)
            {
                INT CY = (vecAscent64.y - vecDescent64.y + 32) >> 6;
                IntEngFillBox(dc, X0, Y0, DX, CY, &dc->eboBackground.BrushObject);
            }
            else
            {
                INT DY = (DeltaY64 >> 6);
                INT X1 = ((RealXStart64 + vecDescent64.x + 32) >> 6);
                INT Y1 = ((RealYStart64 - vecDescent64.y + 32) >> 6);
                POINT Points[4] =
                {
                    { X0,       Y0      },
                    { X0 + DX,  Y0 + DY },
                    { X1 + DX,  Y1 + DY },
                    { X1,       Y1      },
                };
                IntEngFillPolygon(dc, Points, 4, &dc->eboBackground.BrushObject);
            }
        }
    }

    EXLATEOBJ_vInitialize(&exloRGB2Dst, &gpalRGB, psurf->ppal, 0, 0, 0);
    EXLATEOBJ_vInitialize(&exloDst2RGB, psurf->ppal, &gpalRGB, 0, 0, 0);

    if (pdcattr->ulDirty_ & DIRTY_TEXT)
        DC_vUpdateTextBrush(dc);

    /*
     * The main rendering loop.
     */
    X64 = RealXStart64;
    Y64 = RealYStart64;
    bResult = TRUE; /* Assume success */
    for (i = 0; i < Count; i += cUnits)
    {
        /* The same walk as the measuring and the width code: a lone surrogate is a code unit of its own */
        ch0 = String[i];
        cUnits = 1;
        if (IS_HIGH_SURROGATE(ch0) && i + 1 < Count && IS_LOW_SURROGATE(String[i + 1]) &&
            !(fuOptions & ETO_GLYPH_INDEX))
        {
            ch0 = Utf32FromSurrogatePair(ch0, String[i + 1]);
            cUnits = 2;
        }
        iDx = i + cUnits - 1;

        glyph_index = FontLink_Chain_FindGlyph(&Chain, &Cache, &face, ch0,
                                               (fuOptions & ETO_GLYPH_INDEX));
        Cache.Hashed.GlyphIndex = glyph_index;

        /* The glyph of the step before, if it was too big for the cache, is done with */
        if (ownedglyph != NULL)
        {
            FT_Done_Glyph((FT_Glyph)ownedglyph);
            ownedglyph = NULL;
        }

        realglyph = IntGetRealGlyph(&Cache, &bOwned);
        if (!realglyph)
        {
            bResult = FALSE;
            break;
        }
        if (bOwned)
            ownedglyph = realglyph;

        DPRINT("X64, Y64: %I64d, %I64d\n", X64, Y64);
        DPRINT("Advance: %d, %d\n", realglyph->root.advance.x, realglyph->root.advance.y);

        bLcdGlyph = (realglyph->bitmap.pixel_mode == FT_PIXEL_MODE_LCD);
        /* An LCD bitmap carries three colour samples per pixel */
        glyphSize.cx = bLcdGlyph ? realglyph->bitmap.width / 3 : realglyph->bitmap.width;
        glyphSize.cy = realglyph->bitmap.rows;

        /* Do chars > space & not DEL & not nbsp have a glyphSize.cx of zero? */
        if (ch0 > L' ' && ch0 != del && ch0 != nbsp && glyphSize.cx == 0)
        {
            DPRINT1("WARNING: family_name '%s' WChar 0x%04x has a glyphSize.cx of zero\n",
                    face->family_name, ch0);
        }

        /* Don't ignore spaces or non-breaking spaces when computing offset.
         * This completes the fix of CORE-11787. */
        if ((pdcattr->flTextAlign & TA_UPDATECP) && !bPenOnLine && glyphSize.cx == 0 &&
            (ch0 == L' ' || ch0 == nbsp)) // Space chars needing x-dim widths
        {
            /* Get the width of the space character; the lock stays held, and the measuring reset
             * the face's transform, which the rest of the run needs back */
            TextIntGetTextExtentPointEx(TRUE, dc, TextObj, L" ", 1, 0, NULL, NULL, &spaceWidth, 0);
            FT_Set_Transform(FontGDI->SharedFace->Face, &Cache.Hashed.matTransform, NULL);
            glyphSize.cx = spaceWidth.cx;
            realglyph->left = 0;
        }

        MaskRect.right = glyphSize.cx;
        MaskRect.bottom = realglyph->bitmap.rows;

        DestRect.left   = ((X64 + 32) >> 6) + realglyph->left;
        DestRect.right  = DestRect.left + glyphSize.cx;
        DestRect.top    = ((Y64 + 32) >> 6) - realglyph->top;
        DestRect.bottom = DestRect.top + glyphSize.cy;

        /* Check if the bitmap has any pixels */
        if ((glyphSize.cx != 0) && (glyphSize.cy != 0))
        {
            /*
             * We should create the bitmap out of the loop at the biggest possible
             * glyph size. Then use memset with 0 to clear it and sourcerect to
             * limit the work of the transbitblt.
             */
            /* One surface serves all the glyphs of the string; a new one is only needed when the format changes
             * (a surface and its handle per glyph cost more than the blit of a small glyph) */
            if (psoGlyph != NULL &&
                psoGlyph->iBitmapFormat == (bLcdGlyph ? BMF_24BPP : BMF_8BPP))
            {
                SURFACE_vSetCallerBits(psoGlyph, glyphSize.cx, glyphSize.cy,
                                       realglyph->bitmap.pitch, realglyph->bitmap.buffer);
            }
            else
            {
                if (psoGlyph != NULL)
                {
                    EngUnlockSurface(psoGlyph);
                    EngDeleteSurface((HSURF)hbmGlyph);
                    psoGlyph = NULL;
                    hbmGlyph = NULL;
                }

                hbmGlyph = EngCreateBitmap(glyphSize, realglyph->bitmap.pitch,
                                           bLcdGlyph ? BMF_24BPP : BMF_8BPP, BMF_TOPDOWN,
                                           realglyph->bitmap.buffer);
                if (!hbmGlyph)
                {
                    DPRINT1("WARNING: EngCreateBitmap() failed!\n");
                    bResult = FALSE;
                    break;
                }

                psoGlyph = EngLockSurface((HSURF)hbmGlyph);
                if (!psoGlyph)
                {
                    EngDeleteSurface((HSURF)hbmGlyph);
                    hbmGlyph = NULL;
                    DPRINT1("WARNING: EngLockSurface() failed!\n");
                    bResult = FALSE;
                    break;
                }
            }

            /*
             * Use the font data as a mask to paint onto the DCs surface using a
             * brush.
             */
            /*
             * ETO_CLIPPED cuts each glyph to the rectangle on all four sides. No glyph ends the string:
             * with a rotated font or with Dx a later one can be inside again.
             */
            BlitRect = DestRect;
            bDraw = TRUE;
            if (lprc && (fuOptions & ETO_CLIPPED))
                bDraw = RECTL_bIntersectRect(&BlitRect, &DestRect, &ClipRect);

            if (bDraw)
            {
                MaskRect.left = BlitRect.left - DestRect.left;
                MaskRect.top = BlitRect.top - DestRect.top;

                DC_vRedirAddDrawn(dc, &BlitRect);
                if (!IntEngMaskBlt(psoDest,
                                   psoGlyph,
                                   (CLIPOBJ *)&dc->co,
                                   &exloRGB2Dst.xlo,
                                   &exloDst2RGB.xlo,
                                   &BlitRect,
                                   (PPOINTL)&MaskRect,
                                   &dc->eboText.BrushObject,
                                   &g_PointZero))
                {
                    DPRINT1("Failed to MaskBlt a glyph!\n");
                }
            }

        }

        if (NULL == Dx)
        {
            X64 += realglyph->root.advance.x >> 10;
            Y64 -= realglyph->root.advance.y >> 10;
        }
        else if (fuOptions & ETO_PDY)
        {
            vec.x = FT_MulFix(Dx[2 * iDx + 0] << 6, DxScale);
            vec.y = (Dx[2 * iDx + 1] << 6);
            if (!bNoTransform)
                FT_Vector_Transform(&vec, &Cache.Hashed.matTransform);
            X64 += vec.x;
            Y64 -= vec.y;
        }
        else
        {
            vec.x = FT_MulFix(Dx[iDx] << 6, DxScale);
            vec.y = 0;
            if (!bNoTransform)
                FT_Vector_Transform(&vec, &Cache.Hashed.matTransform);
            X64 += vec.x;
            Y64 -= vec.y;
        }

        DPRINT("New X64, New Y64: %I64d, %I64d\n", X64, Y64);
    }
    if (psoGlyph != NULL)
    {
        EngUnlockSurface(psoGlyph);
        EngDeleteSurface((HSURF)hbmGlyph);
        psoGlyph = NULL;
        hbmGlyph = NULL;
    }
    /* The mask surface above only pointed at the bits of the glyph, which can go now */
    if (ownedglyph != NULL)
    {
        FT_Done_Glyph((FT_Glyph)ownedglyph);
        ownedglyph = NULL;
    }

    /* Don't update position if String == NULL. Fixes CORE-19721. A call that failed may have no last glyph. */
    if ((pdcattr->flTextAlign & TA_UPDATECP) && String && Count && bResult && !bPenOnLine)
    {
        /* The right edge of the last glyph's bitmap */
        POINT ptEnd = { DestRect.right - dc->ptlDCOrig.x, Start.y };

        IntDPtoLP(dc, &ptEnd, 1);
        pdcattr->ptlCurrent.x = ptEnd.x;
    }
    else if ((pdcattr->flTextAlign & TA_UPDATECP) && String && Count && bResult)
    {
        /* The text is in device coordinates, the current position in logical ones */
        POINT aptMove[2];
        /* The way of the pen: from the first character to where the next one after the last would begin */
        LONGLONG MoveX64 = X64 - RealXStart64, MoveY64 = Y64 - RealYStart64;

        /* The position moves to the side of the text away from it: by the way of the pen for text that starts at
         * the position, back by it for text that ends there, and not at all for centred text. The steps that Dx
         * gives across a level line keep their sign with every alignment. */
        if ((pdcattr->flTextAlign & TA_CENTER) == TA_CENTER)
        {
            MoveX64 = 0;
            if (!bLevel)
                MoveY64 = 0;
        }
        else if (pdcattr->flTextAlign & TA_RIGHT)
        {
            MoveX64 = -MoveX64;
            if (!bLevel)
                MoveY64 = -MoveY64;
        }

        /* Rounded down to a pixel, a negative way too: the shift of a signed number keeps its sign. The steps of turned
         * text are rounded, a sum may miss a whole pixel by a little. */
        MoveX64 = (MoveX64 + 2) >> 6;
        MoveY64 = (MoveY64 + 2) >> 6;
        aptMove[0] = Start;
        aptMove[1].x = (LONG)max(min(Start.x + MoveX64, LONG_MAX), LONG_MIN);
        aptMove[1].y = (LONG)max(min(Start.y + MoveY64, LONG_MAX), LONG_MIN);

        /* A coordinate the text does not move keeps its value, also where the way to the device and back rounds it */
        if (IntDPtoLP(dc, aptMove, 2))
        {
            if (aptMove[1].x != aptMove[0].x)
                pdcattr->ptlCurrent.x = aptMove[1].x;
            if (aptMove[1].y != aptMove[0].y)
                pdcattr->ptlCurrent.y = aptMove[1].y;
        }
    }

    if (plf->lfUnderline || plf->lfStrikeOut) /* Underline or strike-out? */
    {
        /* Calculate the position and the thickness */
        INT underline_position, thickness;
        FT_Vector vecA64, vecB64;
        const RECTL *pTextClip;

        /* ETO_CLIPPED cuts the lines to the rectangle, like the glyphs */
        pTextClip = (lprc && (fuOptions & ETO_CLIPPED)) ? &ClipRect : NULL;

        DeltaX64 = X64 - RealXStart64;
        DeltaY64 = Y64 - RealYStart64;

        if (!face->units_per_EM)
        {
            underline_position = 0;
            thickness = 1;
        }
        else
        {
            underline_position =
                face->underline_position * face->size->metrics.y_ppem / face->units_per_EM;
            thickness =
                face->underline_thickness * face->size->metrics.y_ppem / face->units_per_EM;
            if (thickness <= 0)
                thickness = 1;
        }

        if (plf->lfUnderline) /* Draw underline */
        {
            vecA64.x = 0;
            vecA64.y = (-underline_position - thickness / 2) << 6;
            vecB64.x = 0;
            vecB64.y = vecA64.y + (thickness << 6);
            FT_Vector_Transform(&vecA64, &Cache.Hashed.matTransform);
            FT_Vector_Transform(&vecB64, &Cache.Hashed.matTransform);
            {
                INT X0 = (RealXStart64 - vecA64.x + 32) >> 6;
                INT Y0 = (RealYStart64 + vecA64.y + 32) >> 6;
                INT DX = (DeltaX64 >> 6);
                if (Cache.Hashed.matTransform.xy == 0 && Cache.Hashed.matTransform.yx == 0)
                {
                    INT CY = (vecB64.y - vecA64.y + 32) >> 6;
                    IntFillTextBox(dc, X0, Y0, DX, CY, pTextClip, &dc->eboText.BrushObject);
                }
                else
                {
                    IntFillTextQuad(dc,
                                    (RealXStart64 - vecA64.x + 32) >> 6, (RealYStart64 + vecA64.y + 32) >> 6,
                                    DeltaX64 >> 6, DeltaY64 >> 6,
                                    (vecA64.x - vecB64.x + 32) >> 6, (vecB64.y - vecA64.y + 32) >> 6,
                                    pTextClip, &dc->eboText.BrushObject);
                }
            }
        }

        if (plf->lfStrikeOut) /* Draw strike-out */
        {
            vecA64.x = 0;
            vecA64.y = -(FontGDI->tmAscent << 6) / 3;
            vecB64.x = 0;
            vecB64.y = vecA64.y + (thickness << 6);
            FT_Vector_Transform(&vecA64, &Cache.Hashed.matTransform);
            FT_Vector_Transform(&vecB64, &Cache.Hashed.matTransform);
            {
                INT X0 = (RealXStart64 - vecA64.x + 32) >> 6;
                INT Y0 = (RealYStart64 + vecA64.y + 32) >> 6;
                INT DX = (DeltaX64 >> 6);
                if (Cache.Hashed.matTransform.xy == 0 && Cache.Hashed.matTransform.yx == 0)
                {
                    INT CY = (vecB64.y - vecA64.y + 32) >> 6;
                    IntFillTextBox(dc, X0, Y0, DX, CY, pTextClip, &dc->eboText.BrushObject);
                }
                else
                {
                    IntFillTextQuad(dc,
                                    (RealXStart64 - vecA64.x + 32) >> 6, (RealYStart64 + vecA64.y + 32) >> 6,
                                    DeltaX64 >> 6, DeltaY64 >> 6,
                                    (vecA64.x - vecB64.x + 32) >> 6, (vecB64.y - vecA64.y + 32) >> 6,
                                    pTextClip, &dc->eboText.BrushObject);
                }
            }
        }
    }

    FontLink_Chain_Finish(&Chain);
    IntUnLockFreeType();

    EXLATEOBJ_vCleanup(&exloRGB2Dst);
    EXLATEOBJ_vCleanup(&exloDst2RGB);

Cleanup:
    DC_vFinishBlit(dc, NULL);
    DC_vRedirKeepOuter(dc, &rclOuter);

    if (TextObj != NULL)
        TEXTOBJ_UnlockText(TextObj);

    return bResult;
}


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
    _In_ DWORD dwCodePage)
{
    BOOL bResult;
    DC *dc;

    // TODO: Write test-cases to exactly match real Windows in different
    // bad parameters (e.g. does Windows check the DC or the RECT first?).
    dc = DC_LockDc(hDC);
    if (!dc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    bResult = IntExtTextOutW( dc,
                              XStart,
                              YStart,
                              fuOptions,
                              lprc,
                              String,
                              Count,
                              Dx,
                              dwCodePage );

    DC_UnlockDc(dc);

    return bResult;
}

#define STACK_TEXT_BUFFER_SIZE 512

/* The option bits Windows 10 accepts: ETO_OPAQUE, ETO_CLIPPED, ETO_GLYPH_INDEX, ETO_RTLREADING, ETO_NUMERICSLOCAL,
   ETO_NUMERICSLATIN, ETO_IGNORELANGUAGE and ETO_PDY */
#define NT_ETO_VALID_MASK (ETO_OPAQUE | ETO_CLIPPED | ETO_GLYPH_INDEX | ETO_RTLREADING | \
                           ETO_NUMERICSLOCAL | ETO_NUMERICSLATIN | ETO_IGNORELANGUAGE | ETO_PDY)

BOOL
APIENTRY
NtGdiExtTextOutW(
    _In_ HDC hDC,
    _In_ INT XStart,
    _In_ INT YStart,
    _In_ UINT fuOptions,
    _In_opt_ LPCRECT UnsafeRect,
    _In_reads_opt_(Count) PCWCH UnsafeString,
    _In_range_(0, 0xFFFF) UINT Count,
    _In_reads_opt_(_Inexpressible_(cwc)) const INT *UnsafeDx,
    _In_ DWORD dwCodePage)
{
    BOOL Result = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;
    RECTL SafeRect;
    BYTE LocalBuffer[STACK_TEXT_BUFFER_SIZE];
    PVOID Buffer = LocalBuffer;
    LPCWSTR SafeString = NULL;
    PINT SafeDx = NULL;
    ULONG BufSize, StringSize, DxSize = 0;

    /* A NULL DC is refused without a last error (Windows 10) */
    if (hDC == NULL)
        return FALSE;

    /* Option bits Windows 10 does not know are refused without a last error */
    if (fuOptions & ~NT_ETO_VALID_MASK)
        return FALSE;

    /* ETO_PDY needs the Dx array (Windows 10) */
    if ((fuOptions & ETO_PDY) && UnsafeDx == NULL)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Check if String is valid: a missing string with a count is refused without a last error (Windows 10) */
    if ((Count > 0xFFFF) || (Count > 0 && UnsafeString == NULL))
    {
        return FALSE;
    }

    if (Count > 0)
    {
        /* Calculate buffer size for string and Dx values */
        BufSize = StringSize = Count * sizeof(WCHAR);
        if (UnsafeDx)
        {
            /* If ETO_PDY is specified, we have pairs of INTs */
            DxSize = (Count * sizeof(INT)) * ((fuOptions & ETO_PDY) ? 2 : 1);
            BufSize += DxSize;
        }

        /* Check if our local buffer is large enough */
        if (BufSize > sizeof(LocalBuffer))
        {
            /* It's not, allocate a temp buffer */
            Buffer = ExAllocatePoolWithTag(PagedPool, BufSize, GDITAG_TEXT);
            if (!Buffer)
            {
                return FALSE;
            }
        }

        /* Probe and copy user mode data to the buffer */
        _SEH2_TRY
        {
            /* Put the Dx before the String to assure alignment of 4 */
            SafeString = (LPCWSTR)(((ULONG_PTR)Buffer) + DxSize);

            /* Probe and copy the string */
            ProbeForRead(UnsafeString, StringSize, 1);
            RtlCopyMemory((PVOID)SafeString, UnsafeString, StringSize);

            /* If we have Dx values... */
            if (UnsafeDx)
            {
                /* ... probe and copy them */
                SafeDx = Buffer;
                ProbeForRead(UnsafeDx, DxSize, 1);
                RtlCopyMemory(SafeDx, UnsafeDx, DxSize);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END
        if (!NT_SUCCESS(Status))
        {
            goto cleanup;
        }
    }

    /* If we have a rect, copy it */
    if (UnsafeRect)
    {
        _SEH2_TRY
        {
            ProbeForRead(UnsafeRect, sizeof(RECT), 1);
            SafeRect = *UnsafeRect;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END
        if (!NT_SUCCESS(Status))
        {
            goto cleanup;
        }
    }

    /* Finally call the internal routine: without a rectangle there is none to pass (SafeRect was not set) */
    Result = GreExtTextOutW(hDC,
                            XStart,
                            YStart,
                            fuOptions,
                            UnsafeRect ? &SafeRect : NULL,
                            SafeString,
                            Count,
                            SafeDx,
                            dwCodePage);

cleanup:
    /* If we allocated a buffer, free it */
    if (Buffer != LocalBuffer)
    {
        ExFreePoolWithTag(Buffer, GDITAG_TEXT);
    }

    return Result;
}

/*
 * @implemented
 */
BOOL APIENTRY
GreGetCharABCWidthsW(
    _In_ HDC hDC,
    _In_ UINT FirstChar,
    _In_ UINT Count,
    _In_reads_opt_(Count) PCWCH Safepwch,
    _In_ FLONG fl,
    _Out_writes_bytes_(Count * sizeof(ABC)) PVOID SafeBuffer)
{
    PABC SafeBuffI;
    PABCFLOAT SafeBuffF;
    PDC dc;
    PDC_ATTR pdcattr;
    PTEXTOBJ TextObj;
    PFONTGDI FontGDI;
    FT_Face face;
    UINT i, glyph_index;
    LONG lfHeight, lfWidth;
    INT NaturalWidth = NATURAL_WIDTH_NONE;
    BOOL bInPixels;
    BYTE BoxMode = ABCBOX_OUTLINE;
    BOOL bEmuBold;
    FT_Int32 LoadFlags = FT_LOAD_DEFAULT | FT_LOAD_LINEAR_DESIGN;
    HFONT hFont = NULL;

    dc = DC_LockDc(hDC);
    if (dc == NULL)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    pdcattr = dc->pdcattr;
    hFont = pdcattr->hlfntNew;
    TextObj = RealizeFontInit(hFont);
    if (TextObj)
    {
        NaturalWidth = IntGetNaturalWidthMode(dc, ObjToGDI(TextObj->Font, FONT),
                                              &TextObj->logfont.elfEnumLogfontEx.elfLogFont);
    }
    bInPixels = IntIsDcInPixels(dc);

    DC_UnlockDc(dc);

    if (TextObj == NULL)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    FontGDI = ObjToGDI(TextObj->Font, FONT);

    // NOTE: GetCharABCWidths simply ignores lfEscapement and XFORM.
    IntLockFreeType();
    if (!TextIntUpdateSize(TextObj, FontGDI, FALSE))
    {
        IntUnLockFreeType();
        TEXTOBJ_UnlockText(TextObj);
        EngSetLastError(ERROR_GEN_FAILURE);
        return FALSE;
    }

    face = FontGDI->SharedFace->Face;
    FT_Set_Transform(face, NULL, NULL);
    lfHeight = TextObj->logfont.elfEnumLogfontEx.elfLogFont.lfHeight;
    lfWidth = TextObj->logfont.elfEnumLogfontEx.elfLogFont.lfWidth;
    bEmuBold = IntGetEmuBoldMode(FontGDI, &TextObj->logfont.elfEnumLogfontEx.elfLogFont, bInPixels) == EMUBOLD_PIXELS;
    if (bEmuBold || (NaturalWidth == NATURAL_WIDTH_NO_PROGRAMS &&
                     (!TextObj->logfont.elfEnumLogfontEx.elfLogFont.lfItalic || FontGDI->OriginalItalic)))
    {
        BoxMode = IntGetSampledBoxMode(FontGDI, &TextObj->logfont.elfEnumLogfontEx.elfLogFont);
    }
    /* The box of a font without glyph programs is that of its outlines as they are */
    if (BoxMode != ABCBOX_OUTLINE && BoxMode < ABCBOX_CELL && face->size->metrics.y_ppem <= MAX_SAMPLED_EM &&
        IntHasExactWidths(face))
    {
        LoadFlags |= FT_LOAD_NO_AUTOHINT;
    }

    if (!fl)
        SafeBuffF = SafeBuffer;
    else
        SafeBuffI = SafeBuffer;

    for (i = FirstChar; i < FirstChar+Count; i++)
    {
        int adv, lsb, bbx, left, right;
        ABC_CACHE_ENTRY *pAbc;

        if (Safepwch)
            glyph_index = get_glyph_index_flagged(face, Safepwch[i - FirstChar], (fl & GCABCW_INDICES));
        else
            glyph_index = get_glyph_index_flagged(face, i, (fl & GCABCW_INDICES));

        pAbc = &g_AbcCache[(((ULONG_PTR)face >> 4) ^ (glyph_index * 2654435761U) ^ (lfHeight * 40503U) ^
                            (lfWidth * 9973U)) % ABC_CACHE_SLOTS];
        if (pAbc->bValid && pAbc->Face == face && pAbc->GlyphIndex == glyph_index &&
            pAbc->lfHeight == lfHeight && pAbc->lfWidth == lfWidth && pAbc->NaturalWidth == NaturalWidth &&
            pAbc->BoxMode == BoxMode)
        {
            lsb = pAbc->lsb;
            bbx = pAbc->bbx;
            adv = pAbc->adv;
        }
        else
        {
            FT_Error error = FT_Load_Glyph(face, glyph_index, LoadFlags);

            if (error == FT_Err_Ok)
            {
                left = (INT)face->glyph->metrics.horiBearingX  & -64;
                right = (INT)((face->glyph->metrics.horiBearingX + face->glyph->metrics.width) + 63) & -64;
                if (bEmuBold)
                    IntAddEmuBoldAdvance(face, &identityMat, &face->glyph->advance);
                if (NaturalWidth)
                    adv = IntGetNaturalAdvance(face, NaturalWidth) >> 6;
                else
                    adv = (face->glyph->advance.x + 32) >> 6;

                lsb = left >> 6;
                bbx = (right - left) >> 6;

                if (LoadFlags & FT_LOAD_NO_AUTOHINT)
                    IntKeepThinStrokes(face->glyph);

                /* A glyph without an outline, such as a space, has a box of one pixel at its origin */
                if (face->glyph->format == FT_GLYPH_FORMAT_OUTLINE && face->glyph->outline.n_points == 0)
                {
                    lsb = 0;
                    bbx = 1;
                }
                else if (BoxMode == ABCBOX_CELL)
                {
                    lsb = 0;
                    bbx = max(adv, 0);
                }
                else if (BoxMode == ABCBOX_OUTLINE_BOLD)
                {
                    /* The box grows with the width */
                    if (face->glyph->advance.x != 0)
                        bbx++;
                }
                else if (BoxMode != ABCBOX_OUTLINE)
                {
                    INT Shrink = bEmuBold ? IntGetEmuBoldShrink(face, NaturalWidth != NATURAL_WIDTH_NONE) : 0;

                    if (IntGetSampledColumns(face, Shrink, BoxMode, &left, &right))
                    {
                        lsb = left;
                        bbx = right - left + Shrink;
                    }
                    /* Every box of emulated bold with ink grows, also the one of a glyph without a width */
                    if (bEmuBold)
                        bbx++;
                }

                pAbc->bValid = TRUE;
                pAbc->Face = face;
                pAbc->GlyphIndex = glyph_index;
                pAbc->lfHeight = lfHeight;
                pAbc->lfWidth = lfWidth;
                pAbc->NaturalWidth = NaturalWidth;
                pAbc->BoxMode = BoxMode;
                pAbc->lsb = lsb;
                pAbc->bbx = bbx;
                pAbc->adv = adv;
            }
            else
            {
                /* A glyph that did not load (an index beyond the face) has no widths: it used to report those of the
                 * glyph that was loaded before it, so that the answer depended on the call before */
                lsb = bbx = adv = 0;
            }
        }
        if (!fl)
        {
            SafeBuffF[i - FirstChar].abcfA = (FLOAT) lsb;
            SafeBuffF[i - FirstChar].abcfB = (FLOAT) bbx;
            SafeBuffF[i - FirstChar].abcfC = (FLOAT) (adv - lsb - bbx);
        }
        else
        {
            SafeBuffI[i - FirstChar].abcA = lsb;
            SafeBuffI[i - FirstChar].abcB = bbx;
            SafeBuffI[i - FirstChar].abcC = adv - lsb - bbx;
        }
    }

    IntUnLockFreeType();
    TEXTOBJ_UnlockText(TextObj);

    return TRUE;
}

/*
 * The smallest left and right side bearing of the font, in pixels, from the
 * 'hhea' table of a scalable font (zero for any other font), as the undocumented
 * GetCharWidthInfo reports them. The edit control derives the margins it uses for
 * CJK fonts from them.
 */
BOOL APIENTRY
GreGetCharWidthInfo(
    _In_ HDC hDC,
    _Out_ PCHWIDTHINFO pInfo)
{
    PDC dc;
    PTEXTOBJ TextObj;
    PFONTGDI FontGDI;
    FT_Face face;
    TT_HoriHeader *pHori;
    LONG lMinA = 0, lMinC = 0;

    dc = DC_LockDc(hDC);
    if (dc == NULL)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    TextObj = RealizeFontInit(dc->pdcattr->hlfntNew);
    DC_UnlockDc(dc);

    if (TextObj == NULL)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    FontGDI = ObjToGDI(TextObj->Font, FONT);

    IntLockFreeType();
    if (!TextIntUpdateSize(TextObj, FontGDI, FALSE))
    {
        IntUnLockFreeType();
        TEXTOBJ_UnlockText(TextObj);
        EngSetLastError(ERROR_GEN_FAILURE);
        return FALSE;
    }

    face = FontGDI->SharedFace->Face;
    if (FT_IS_SCALABLE(face) && face->size && face->units_per_EM &&
        (pHori = FT_Get_Sfnt_Table(face, FT_SFNT_HHEA)) != NULL)
    {
        FT_Fixed em_scale = FT_MulDiv(face->size->metrics.y_ppem, 1 << 16, face->units_per_EM);
        lMinA = (SHORT)FT_MulFix(pHori->min_Left_Side_Bearing, em_scale);
        lMinC = (SHORT)FT_MulFix(pHori->min_Right_Side_Bearing, em_scale);
    }
    IntUnLockFreeType();
    TEXTOBJ_UnlockText(TextObj);

    pInfo->lMinA = lMinA;
    pInfo->lMinC = lMinC;
    pInfo->lMinD = 0;
    return TRUE;
}

/*
* @implemented
*/
BOOL APIENTRY
GreGetCharWidthW(
    _In_ HDC hDC,
    _In_ UINT FirstChar,
    _In_ UINT Count,
    _In_reads_opt_(Count) PCWCH Safepwc,
    _In_ FLONG fl,
    _Out_writes_bytes_(Count * sizeof(INT)) PVOID Buffer)
{
    PDC dc;
    PDC_ATTR pdcattr;
    PTEXTOBJ TextObj;
    PFONTGDI FontGDI;
    FT_Face face;
    UINT i, glyph_index;
    HFONT hFont = NULL;
    PINT SafeBuffI;
    PFLOAT SafeBuffF;
    INT NaturalWidth = NATURAL_WIDTH_NONE;
    BOOL bEmuBold, bInPixels;
    FT_Error error;
    INT adv;

    dc = DC_LockDc(hDC);
    if (dc == NULL)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    pdcattr = dc->pdcattr;
    hFont = pdcattr->hlfntNew;
    TextObj = RealizeFontInit(hFont);
    if (TextObj)
    {
        NaturalWidth = IntGetNaturalWidthMode(dc, ObjToGDI(TextObj->Font, FONT),
                                              &TextObj->logfont.elfEnumLogfontEx.elfLogFont);
    }
    bInPixels = IntIsDcInPixels(dc);
    DC_UnlockDc(dc);

    if (TextObj == NULL)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    FontGDI = ObjToGDI(TextObj->Font, FONT);

    // NOTE: GetCharWidth simply ignores lfEscapement and XFORM.
    IntLockFreeType();
    if (!TextIntUpdateSize(TextObj, FontGDI, FALSE))
    {
        IntUnLockFreeType();
        TEXTOBJ_UnlockText(TextObj);
        EngSetLastError(ERROR_GEN_FAILURE);
        return FALSE;
    }

    face = FontGDI->SharedFace->Face;
    FT_Set_Transform(face, NULL, NULL);
    bEmuBold = IntGetEmuBoldMode(FontGDI, &TextObj->logfont.elfEnumLogfontEx.elfLogFont, bInPixels) == EMUBOLD_PIXELS;

    if (!fl)
        SafeBuffF = (PFLOAT)Buffer;
    else
        SafeBuffI = (PINT)Buffer;

    for (i = FirstChar; i < FirstChar+Count; i++)
    {
        if (Safepwc)
            glyph_index = get_glyph_index_flagged(face, Safepwc[i - FirstChar], (fl & GCW_INDICES));
        else
            glyph_index = get_glyph_index_flagged(face, i, (fl & GCW_INDICES));

        error = FT_Load_Glyph(face, glyph_index, FT_LOAD_DEFAULT | FT_LOAD_LINEAR_DESIGN);
        if (bEmuBold && error == FT_Err_Ok)
            IntAddEmuBoldAdvance(face, &identityMat, &face->glyph->advance);
        if (NaturalWidth && error == FT_Err_Ok)
            adv = IntGetNaturalAdvance(face, NaturalWidth) >> 6;
        else
            adv = (face->glyph->advance.x + 32) >> 6;

        /* GetCharWidthFloat reports the width in 1/16 of the integer one, as Windows does (mintty sizes its
         * cells as (int)(width * 16)) */
        if (!fl)
            SafeBuffF[i - FirstChar] = (FLOAT) adv / 16.0f;
        else
            SafeBuffI[i - FirstChar] = adv;
    }

    IntUnLockFreeType();
    TEXTOBJ_UnlockText(TextObj);

    return TRUE;
}

static BOOL IntGetFontDefaultChar(_In_ FT_Face Face, _Out_ PWCHAR pDefChar)
{
    TT_OS2 *pOS2;
    FT_WinFNT_HeaderRec WinFNT;
    FT_Error error;

    ASSERT_FREETYPE_LOCK_NOT_HELD();

    if (FT_IS_SFNT(Face)) // TrueType / OpenType
    {
        IntLockFreeType();
        pOS2 = FT_Get_Sfnt_Table(Face, FT_SFNT_OS2);
        if (pOS2)
            *pDefChar = pOS2->usDefaultChar;
        IntUnLockFreeType();
        return !!pOS2;
    }

    if (!FT_IS_SCALABLE(Face)) // *.fon / *.fnt
    {
        IntLockFreeType();
        error = FT_Get_WinFNT_Header(Face, &WinFNT);
        IntUnLockFreeType();
        if (!error)
            *pDefChar = WinFNT.default_char;
        return !error;
    }

    *pDefChar = 0; // .notdef
    return TRUE;
}

DWORD APIENTRY
GreGetGlyphIndicesW(
    _In_ HDC hdc,
    _In_reads_opt_(cwc) PCWCH pwc,
    _In_ INT cwc,
    _Out_writes_opt_(cwc) PWORD pgi,
    _In_ DWORD iMode,
    _In_ BOOL bSubset)
{
    // FIXME: bSubset
    PDC dc = DC_LockDc(hdc);
    if (!dc)
        return GDI_ERROR;

    PDC_ATTR pdcattr = dc->pdcattr;
    HFONT hFont = pdcattr->hlfntNew;
    PTEXTOBJ TextObj = RealizeFontInit(hFont);
    DC_UnlockDc(dc);

    if (!TextObj)
    {
        DPRINT1("!TextObj\n");
        return GDI_ERROR;
    }

    /* The text object stays locked while its face is used: its font, and so the face, are kept */
    PFONTGDI FontGDI = ObjToGDI(TextObj->Font, FONT);
    FT_Face Face = FontGDI->SharedFace->Face;

    if (cwc == 0)
    {
        DWORD Ret = GDI_ERROR;

        // Only the exceptional query case (pwc == NULL && pgi == NULL && iMode == 0)
        // should return the number of glyphs. All other cwc == 0 cases must fail.
        if (!pwc && !pgi && !iMode)
            Ret = Face->num_glyphs; // Returns number of glyphs

        TEXTOBJ_UnlockText(TextObj);
        return Ret;
    }

    // Get default character
    WCHAR DefChar = 0xFFFF;
    if (!(iMode & GGI_MARK_NONEXISTING_GLYPHS) && IntGetFontDefaultChar(Face, &DefChar))
    {
        IntLockFreeType();
        DefChar = get_glyph_index(Face, DefChar); // Convert to glyph index
        IntUnLockFreeType();
    }

    // Get glyph indices
    // NOTE: Windows GetGlyphIndices doesn't support Surrogate Pairs.
    IntLockFreeType();
    for (INT i = 0; i < cwc; i++)
    {
        pgi[i] = get_glyph_index(Face, pwc[i]);
        if (pgi[i] == 0)
            pgi[i] = DefChar;
    }
    IntUnLockFreeType();
    TEXTOBJ_UnlockText(TextObj);

    return cwc;
}
