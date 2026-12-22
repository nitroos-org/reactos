/*
 *  ReactOS kernel
 *  Copyright (C) 1998, 1999, 2000, 2001 ReactOS Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
 /*
 * COPYRIGHT:         See COPYING in the top level directory
 * PROJECT:           ReactOS kernel
 * PURPOSE:           GDI Internal Objects
 * FILE:              win32ss/gdi/eng/engobjects.h
 * PROGRAMER:         Jason Filby
 * REVISION HISTORY:
 *                 21/8/1999: Created
 */

#pragma once

/* Structure of internal gdi objects that win32k manages for ddi engine:
   |---------------------------------|
   |         Public part             |
   |      accessed from engine       |
   |---------------------------------|
   |        Private part             |
   |       managed by gdi            |
   |_________________________________|

---------------------------------------------------------------------------*/

typedef struct _RWNDOBJ {
  PVOID   pvConsumer;
  RECTL   rclClient;
  SURFOBJ *psoOwner;
} RWNDOBJ;

/*
 * XCLIPOBJ structure --- EXtended CLip and Window Region Objects.
 * See also: https://reactos.org/wiki/Techwiki:Win32k/XCLIPOBJ
 */
#ifdef __cplusplus
typedef struct _XCLIPOBJ : _CLIPOBJ, _RWNDOBJ
{
#else
typedef struct _XCLIPOBJ
{
  CLIPOBJ;
  RWNDOBJ;
#endif
  struct _REGION *pClipRgn;    /* prgnRao_ or (prgnVis_ if (prgnRao_ == z)) */
  //
  RECTL   rclClipRgn;
  //PVOID   pscanClipRgn; /* Ptr to regions rect buffer based on iDirection. */
  RECTL*  Rects;
  DWORD   cScan;
  DWORD   reserved;
  ULONG   EnumPos;
  LONG    lscnSize;
  ULONG   EnumMax;
  ULONG   iDirection;
  ULONG   iType;
  DWORD   reserved1;
  LONG    lUpDown;
  DWORD   reserved2;
  BOOL    bAll;
  //
  DWORD   RectCount;   /* count/mode based on # of rect in regions scan. */
  PVOID   pDDA;        /* Pointer to a large drawing structure. */
} XCLIPOBJ, *PXCLIPOBJ;

/*
  EngCreateClip allocates XCLIPOBJ and REGION, pco->co.pClipRgn = &pco->ro.
  {
    XCLIPOBJ co;
    REGION   ro;
  }
 */

extern XCLIPOBJ gxcoTrivial;

#ifdef __cplusplus
typedef struct _EWNDOBJ : _XCLIPOBJ
{
#else
typedef struct _EWNDOBJ
{
    XCLIPOBJ;
#endif
    /* Extended WNDOBJ part */
    HWND              Hwnd;
    WNDOBJCHANGEPROC  ChangeProc;
    FLONG             Flags;
    int               PixelFormat;
} EWNDOBJ, *PEWNDOBJ;


/*ei What is this for? */
typedef struct _DRVFUNCTIONSGDI {
  HDEV  hdev;
  DRVFN Functions[INDEX_LAST];
} DRVFUNCTIONSGDI;

typedef struct _FLOATGDI {
  ULONG Dummy;
} FLOATGDI;

typedef struct _SHARED_MEM {
  PVOID         Buffer;
  ULONG         BufferSize;
  BOOL          IsMapping;
  LONG          RefCount;
  HANDLE        FileHandle; /* font file kept open (no write/delete sharing) while its view is in use */
} SHARED_MEM, *PSHARED_MEM;

typedef struct _SHARED_FACE_CACHE {
    UINT OutlineRequiredSize;
    UNICODE_STRING FontFamily;
    UNICODE_STRING FullName;
    UNICODE_STRING StyleName;   /* TT_NAME_ID_FONT_SUBFAMILY */
    UNICODE_STRING UniqueName;  /* TT_NAME_ID_UNIQUE_ID */
} SHARED_FACE_CACHE, *PSHARED_FACE_CACHE;

typedef struct _SHARED_FACE {
  FT_Face       Face;
  LONG          RefCount;
  BOOL          bCreatorRef; //< The reference SharedFace_Create() took, dropped once when the font is removed
  PSHARED_MEM   Memory;
  SHARED_FACE_CACHE EnglishUS;
  SHARED_FACE_CACHE UserLanguage;
} SHARED_FACE, *PSHARED_FACE;

typedef struct _FONTGDI {
  FONTOBJ       FontObj;
  ULONG         iUnique;
  FLONG         flType;

  DHPDEV        dhpdev;
  PSHARED_FACE  SharedFace;
  LONG          RefCount; //< The font entry plus each TEXTOBJ realized to it (FreeType lock)

  LONG          lMaxNegA;
  LONG          lMaxNegC;
  LONG          lMinWidthD;

  LPWSTR        Filename;
  BYTE          OriginalItalic;
  LONG          OriginalWeight;
  BYTE          CharSet;

  /* Precomputed font metrics (supplements FreeType metrics) */
  LONG          tmHeight;
  LONG          tmAscent;
  LONG          tmDescent;
  LONG          tmInternalLeading;
  LONG          Magic;
  LONG          lfHeight;
  LONG          lfWidth;
  ULONG         InstanceId;
  /* Outline text metrics of a scalable face at the enumeration size, made on its first enumeration
     (FreeType lock); EnumOtmEnglish tells which name language they carry */
  struct _OUTLINETEXTMETRICW *EnumOtm;
  UINT          EnumOtmSize;
  BOOL          EnumOtmEnglish;
  BOOLEAN       Removed; //< Set once, under the FreeType lock, when RemoveFontResourceEx removes the private font
} FONTGDI, *PFONTGDI;

/* The initialized 'Magic' value in FONTGDI */
#define FONTGDI_MAGIC   0x20110311

typedef struct _PATHGDI {
  PATHOBJ PathObj;
} PATHGDI;

typedef struct _XFORMGDI {
  ULONG Dummy;
  /* XFORMOBJ has no public members */
} XFORMGDI;

/* As the *OBJ structures are located at the beginning of the *GDI structures
   we can simply typecast the pointer */
#define ObjToGDI(ClipObj, Type) (Type##GDI *)(ClipObj)
#define GDIToObj(ClipGDI, Type) (Type##OBJ *)(ClipGDI)

#if DBG
/* Debug builds only: ExtEscape code that makes one FreeType allocation of the calling thread fail (EngAllocMem with
   the tag of the FreeType font driver, PYTF). Input: a LONG, the number of such allocations to let through first; -1
   disarms. Returns 2 if a failure was injected since the previous call, 1 if not, -1 on bad input. */
#define GDI_DBG_ESCAPE_FAIL_FREETYPE_ALLOC 0x7FFE4654
INT FASTCALL EngDbgArmFreeTypeAllocFailure(_In_reads_bytes_opt_(cjIn) PVOID pvIn, _In_ INT cjIn);
/* Debug builds only: ExtEscape code that makes the next brush realization of the calling thread (EngRealizeBrush: the
   pattern of a hatch or pattern brush for a target format) fail, as when its bitmap cannot be allocated. Input: a LONG,
   0 arms, -1 disarms. Returns 2 if a failure was injected since the previous call, 1 if not, -1 on bad input. */
#define GDI_DBG_ESCAPE_FAIL_BRUSH_REALIZE 0x7FFE4252
INT FASTCALL EngDbgArmBrushRealizeFailure(_In_reads_bytes_opt_(cjIn) PVOID pvIn, _In_ INT cjIn);
#endif
