/*
 * PROJECT:     ReactOS win32 kernel mode subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Font
 * COPYRIGHT:   Copyright (C) James Tabor <james.tabor@reactos.org>
 *              Copyright (C) Timo Kreuzer <timo.kreuzer@reactos.org>
 *              Copyright (C) Katayama Hirofumi MZ <katayama.hirofumi.mz@gmail.com>
 */

/** Includes ******************************************************************/

#include <win32k.h>

#define NDEBUG
#include <debug.h>

#define MAX_TEXT_BUFFER 0x2710000

HFONT APIENTRY
HfontCreate(
    _In_ const ENUMLOGFONTEXDVW *pelfw,
    _In_ ULONG cjElfw,
    _In_ LFTYPE lft,
    _In_ FLONG fl,
    _In_opt_ PVOID pvCliData);

/** Internal ******************************************************************/

HFONT FASTCALL
GreCreateFontIndirectW(_In_ const LOGFONTW *lplf)
{
    if (lplf)
    {
        ENUMLOGFONTEXDVW Logfont;

        RtlCopyMemory( &Logfont.elfEnumLogfontEx.elfLogFont, lplf, sizeof(LOGFONTW));
        RtlZeroMemory( &Logfont.elfEnumLogfontEx.elfFullName,
                       sizeof(Logfont.elfEnumLogfontEx.elfFullName));
        RtlZeroMemory( &Logfont.elfEnumLogfontEx.elfStyle,
                       sizeof(Logfont.elfEnumLogfontEx.elfStyle));
        RtlZeroMemory( &Logfont.elfEnumLogfontEx.elfScript,
                       sizeof(Logfont.elfEnumLogfontEx.elfScript));

        Logfont.elfDesignVector.dvNumAxes = 0;

        RtlZeroMemory( &Logfont.elfDesignVector, sizeof(DESIGNVECTOR));

        return HfontCreate(&Logfont, 0, 0, 0, NULL);
    }
    else return NULL;
}

DWORD
FASTCALL
GreGetKerningPairs(
    _In_ HDC hDC,
    _In_ ULONG NumPairs,
    _Out_writes_(NumPairs) LPKERNINGPAIR krnpair)
{
  PDC dc;
  PDC_ATTR pdcattr;
  PTEXTOBJ TextObj;
  DWORD Count;
  KERNINGPAIR *pKP;

  dc = DC_LockDc(hDC);
  if (!dc)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     return 0;
  }

  pdcattr = dc->pdcattr;
  TextObj = RealizeFontInit(pdcattr->hlfntNew);
  DC_UnlockDc(dc);

  if (!TextObj)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     return 0;
  }

  /* The realization stays locked: the amounts are for its size */
  Count = ftGdiGetKerningPairs(TextObj,0,NULL);

  if ( Count && krnpair )
  {
     if (Count > NumPairs)
     {
        TEXTOBJ_UnlockText(TextObj);
        EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
     }
     pKP = ExAllocatePoolWithTag(PagedPool, Count * sizeof(KERNINGPAIR), GDITAG_TEXT);
     if (!pKP)
     {
        TEXTOBJ_UnlockText(TextObj);
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
     }
     ftGdiGetKerningPairs(TextObj,Count,pKP);

     RtlCopyMemory(krnpair, pKP, Count * sizeof(KERNINGPAIR));

     ExFreePoolWithTag(pKP,GDITAG_TEXT);
  }
  TEXTOBJ_UnlockText(TextObj);
  return Count;
}

/*
  It is recommended that an application use the GetFontLanguageInfo function
  to determine whether the GCP_DIACRITIC, GCP_DBCS, GCP_USEKERNING, GCP_LIGATE,
  GCP_REORDER, GCP_GLYPHSHAPE, and GCP_KASHIDA values are valid for the
  currently selected font. If not valid, GetCharacterPlacement ignores the
  value.

  MS must use a preset "compiled in" support for each language based releases.
  ReactOS uses FreeType, this will need to be supported. ATM this is hard coded
  for GCPCLASS_LATIN!
 */
#if 0
DWORD
FASTCALL
GreGetCharacterPlacementW(
    _In_ HDC hdc,
    _In_reads_(nCount) PCWCH pwsz,
    _In_ INT nCount,
    _In_ INT nMaxExtent,
    _Inout_opt_ LPGCP_RESULTSW pgcpw,
    _In_ DWORD dwFlags)
{
  GCP_RESULTSW gcpwSave;
  UINT i, nSet, cSet;
  INT *tmpDxCaretPos;
  LONG Cx;
  SIZE Size = {0,0};

  DPRINT1("GreGCPW Start\n");

   if (!pgcpw)
   {
      if (GreGetTextExtentW( hdc, pwsz, nCount, &Size, 1))
         return MAKELONG(Size.cx, Size.cy);
      return 0;
   }

  DPRINT1("GreGCPW 1\n");

  RtlCopyMemory(&gcpwSave, pgcpw, sizeof(GCP_RESULTSW));

  cSet = nSet = nCount;

  if ( nCount > gcpwSave.nGlyphs ) cSet = gcpwSave.nGlyphs;

  /* GCP_JUSTIFY may only be used in conjunction with GCP_MAXEXTENT. */
  if ( dwFlags & GCP_JUSTIFY) dwFlags |= GCP_MAXEXTENT;

  if ( !gcpwSave.lpDx && gcpwSave.lpCaretPos )
     tmpDxCaretPos = gcpwSave.lpCaretPos;
  else
     tmpDxCaretPos = gcpwSave.lpDx;

  if ( !GreGetTextExtentExW( hdc,
                             pwsz,
                             cSet,
                             nMaxExtent,
                            ((dwFlags & GCP_MAXEXTENT) ? (PULONG) &cSet : NULL),
                            (PULONG) tmpDxCaretPos,
                             &Size,
                             0) )
  {
     return 0;
  }

  DPRINT1("GreGCPW 2\n");

  nSet = cSet;

  if ( tmpDxCaretPos && nSet > 0)
  {
      for (i = (nSet - 1); i > 0; i--)
      {
          tmpDxCaretPos[i] -= tmpDxCaretPos[i - 1];
      }
  }

  if ( !(dwFlags & GCP_MAXEXTENT) || nSet )
  {
     if ( (dwFlags & GCP_USEKERNING) &&
           ( gcpwSave.lpDx ||
             gcpwSave.lpCaretPos ) &&
           nSet >= 2 )
     {
        DWORD Count;
        LPKERNINGPAIR pKP;

        Count = GreGetKerningPairs( hdc, 0, NULL);
        if (Count)
        {
           pKP = ExAllocatePoolWithTag(PagedPool, Count * sizeof(KERNINGPAIR), GDITAG_TEXT);
           if (pKP)
           {
              if ( GreGetKerningPairs( hdc, Count, pKP) != Count)
              {
                 ExFreePoolWithTag( pKP, GDITAG_TEXT);
                 return 0;
              }

              if ( (ULONG_PTR)(pKP) < ((ULONG_PTR)(pKP) + (ULONG_PTR)(Count * sizeof(KERNINGPAIR))) )
              {
                 DPRINT1("We Need to Do Something HERE!\n");
              }

              ExFreePoolWithTag( pKP, GDITAG_TEXT);

              if ( dwFlags & GCP_MAXEXTENT )
              {
                 if ( Size.cx > nMaxExtent )
                 {
                    for (Cx = Size.cx; nSet > 0; nSet--)
                    {
                        Cx -= tmpDxCaretPos[nSet - 1];
                        Size.cx = Cx;
                        if ( Cx <= nMaxExtent ) break;
                    }
                 }
                 if ( !nSet )
                 {
                    pgcpw->nGlyphs = 0;
                    pgcpw->nMaxFit = 0;
                    return 0;
                 }
              }
           }
        }
     }

     if ( (dwFlags & GCP_JUSTIFY) &&
           ( gcpwSave.lpDx ||
             gcpwSave.lpCaretPos ) &&
           nSet )
     {
         DPRINT1("We Need to Do Something HERE 2!\n");
     }

     if ( gcpwSave.lpDx && gcpwSave.lpCaretPos )
        RtlCopyMemory( gcpwSave.lpCaretPos, gcpwSave.lpDx, nSet * sizeof(LONG));

     if ( gcpwSave.lpCaretPos )
     {
        int pos = 0;
        i = 0;
        if ( nSet > 0 )
        {
           do
           {
              Cx = gcpwSave.lpCaretPos[i];
              gcpwSave.lpCaretPos[i] = pos;
              pos += Cx;
              ++i;
           }
           while ( i < nSet );
        }
     }

     if ( gcpwSave.lpOutString )
        RtlCopyMemory(gcpwSave.lpOutString, pwsz,  nSet * sizeof(WCHAR));

     if ( gcpwSave.lpClass )
        RtlFillMemory(gcpwSave.lpClass, nSet, GCPCLASS_LATIN);

     if ( gcpwSave.lpOrder )
     {
        for (i = 0; i < nSet; i++)
           gcpwSave.lpOrder[i] = i;
     }

     if ( gcpwSave.lpGlyphs )
     {
        if ( GreGetGlyphIndicesW( hdc, pwsz, nSet, gcpwSave.lpGlyphs, 0, 0) == GDI_ERROR )
        {
           nSet = 0;
           Size.cx = 0;
           Size.cy = 0;
        }
     }
     pgcpw->nGlyphs = nSet;
     pgcpw->nMaxFit = nSet;
  }
  DPRINT1("GreGCPW Exit\n");
  return MAKELONG(Size.cx, Size.cy);
}
#endif

ULONG
FASTCALL
FontGetObject(
    _Inout_ PTEXTOBJ plfont,
    _In_ ULONG cjBuffer,
    _Out_ PVOID pvBuffer)
{
    ULONG cjMaxSize, cjCopy;
    ENUMLOGFONTEXDVW *plf;

    ASSERT(plfont);
    plf = &plfont->logfont;

    if (!(plfont->fl & TEXTOBJECT_INIT))
    {
        NTSTATUS Status;
        DPRINT("FontGetObject font not initialized!\n");

        /* Realized under the font's lock, as every other realization is; the first one to get the lock realizes it */
        KeEnterCriticalRegion();
        ExAcquirePushLockExclusive(&plfont->lock);
        if (!(plfont->fl & TEXTOBJECT_INIT))
        {
            Status = TextIntRealizeFont(plfont->BaseObject.hHmgr, plfont);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("FontGetObject(TextIntRealizeFont) Status = 0x%lx\n", Status);
            }
        }
        ExReleasePushLockExclusive(&plfont->lock);
        KeLeaveCriticalRegion();
    }

    /* If buffer is NULL, only the size is requested */
    if (pvBuffer == NULL) return sizeof(LOGFONTW);

    /* Calculate the maximum size according to number of axes */
    cjMaxSize = FIELD_OFFSET(ENUMLOGFONTEXDVW,
                    elfDesignVector.dvValues[plf->elfDesignVector.dvNumAxes]);

    if (cjBuffer > cjMaxSize) cjBuffer = cjMaxSize;

    /* The number of axes is the one the creator of the font gave: axes past the end of the structure are zeros */
    cjCopy = min(cjBuffer, sizeof(*plf));
    RtlCopyMemory(pvBuffer, plf, cjCopy);
    RtlZeroMemory((PUCHAR)pvBuffer + cjCopy, cjBuffer - cjCopy);

    return cjBuffer;
}

DWORD
FASTCALL
IntGetCharDimensions(
    _In_ HDC hdc,
    _Out_opt_ PTEXTMETRICW ptm,
    _Out_opt_ PDWORD height)
{
  PDC pdc;
  PDC_ATTR pdcattr;
  PTEXTOBJ TextObj;
  SIZE sz;
  TMW_INTERNAL tmwi;
  BOOL Good;

  static const WCHAR alphabet[] = {
        'a','b','c','d','e','f','g','h','i','j','k','l','m','n','o','p','q',
        'r','s','t','u','v','w','x','y','z','A','B','C','D','E','F','G','H',
        'I','J','K','L','M','N','O','P','Q','R','S','T','U','V','W','X','Y','Z',0};

  if(!ftGdiGetTextMetricsW(hdc, &tmwi)) return 0;

  pdc = DC_LockDc(hdc);

  if (!pdc) return 0;

  pdcattr = pdc->pdcattr;

  TextObj = RealizeFontInit(pdcattr->hlfntNew);
  if ( !TextObj )
  {
     DC_UnlockDc(pdc);
     return 0;
  }
  Good = TextIntGetTextExtentPoint(pdc, TextObj, alphabet, 52, 0, NULL, NULL, &sz, 0);
  TEXTOBJ_UnlockText(TextObj);
  DC_UnlockDc(pdc);

  if (!Good) return 0;
  if (ptm) *ptm = tmwi.TextMetric;
  if (height) *height = tmwi.TextMetric.tmHeight;

  return (sz.cx / 26 + 1) / 2;
}


DWORD
FASTCALL
IntGetFontLanguageInfo(_In_ PDC Dc)
{
  PDC_ATTR pdcattr;
  FONTSIGNATURE fontsig;
  static const DWORD GCP_DBCS_MASK=0x003F0000,
		GCP_DIACRITIC_MASK=0x00000000,
		FLI_GLYPHS_MASK=0x00000000,
		GCP_GLYPHSHAPE_MASK=0x00000040,
		GCP_KASHIDA_MASK=0x00000000,
		GCP_LIGATE_MASK=0x00000000,
		GCP_USEKERNING_MASK=0x00000000,
		GCP_REORDER_MASK=0x00000060;

  DWORD result=0;

  ftGdiGetTextCharsetInfo( Dc, &fontsig, 0 );

 /* We detect each flag we return using a bitmask on the Codepage Bitfields */
  if( (fontsig.fsCsb[0]&GCP_DBCS_MASK)!=0 )
		result|=GCP_DBCS;

  if( (fontsig.fsCsb[0]&GCP_DIACRITIC_MASK)!=0 )
		result|=GCP_DIACRITIC;

  if( (fontsig.fsCsb[0]&FLI_GLYPHS_MASK)!=0 )
		result|=FLI_GLYPHS;

  if( (fontsig.fsCsb[0]&GCP_GLYPHSHAPE_MASK)!=0 )
		result|=GCP_GLYPHSHAPE;

  if( (fontsig.fsCsb[0]&GCP_KASHIDA_MASK)!=0 )
		result|=GCP_KASHIDA;

  if( (fontsig.fsCsb[0]&GCP_LIGATE_MASK)!=0 )
		result|=GCP_LIGATE;

  if( (fontsig.fsCsb[0]&GCP_USEKERNING_MASK)!=0 )
		result|=GCP_USEKERNING;

  pdcattr = Dc->pdcattr;

  /* This might need a test for a HEBREW- or ARABIC_CHARSET as well */
  if ( pdcattr->flTextAlign & TA_RTLREADING )
     if( (fontsig.fsCsb[0]&GCP_REORDER_MASK)!=0 )
                    result|=GCP_REORDER;

  return result;
}

PTEXTOBJ
FASTCALL
RealizeFontInit(_In_ HFONT hFont)
{
  NTSTATUS Status = STATUS_SUCCESS;
  PTEXTOBJ pTextObj;

  pTextObj = TEXTOBJ_LockText(hFont);

  /* A logical font whose private font has been removed since it was realized is realized again: it then maps to the
     fonts that are there now. The removed font stays valid until then: the logical font holds a reference of it.
     Removed is read without the FreeType lock: it is set once, from FALSE to TRUE, under that lock, so a read that
     misses it only leaves the realization for one more call. */
  if (pTextObj && (pTextObj->fl & TEXTOBJECT_INIT) && pTextObj->Font &&
      (ObjToGDI(pTextObj->Font, FONT))->Removed)
  {
     pTextObj->fl &= ~TEXTOBJECT_INIT;
  }

  if ( pTextObj && !(pTextObj->fl & TEXTOBJECT_INIT))
  {
     Status = TextIntRealizeFont(hFont, pTextObj);
     if (!NT_SUCCESS(Status))
     {
        TEXTOBJ_UnlockText(pTextObj);
        return NULL;
     }
  }
  return pTextObj;
}

static BOOL
IntCheckFontPathNames(
    _In_reads_(cwc) PCWCH pwcFiles,
    _In_ ULONG cFiles,
    _In_ ULONG cwc)
{
    ULONG ich, cRealFiles;

    if (pwcFiles[cwc - 1] != UNICODE_NULL)
        return FALSE;

    for (ich = cRealFiles = 0; ich < cwc; ++ich)
    {
        if (!pwcFiles[ich])
            ++cRealFiles;
    }

    return cRealFiles >= cFiles;
}

/** Functions ******************************************************************/

INT
APIENTRY
NtGdiAddFontResourceW(
    _In_reads_(cwc) PCWCH pwcFiles,
    _In_ ULONG cwc,
    _In_ ULONG cFiles,
    _In_ FLONG fl,
    _In_ DWORD dwPidTid,
    _In_opt_ const DESIGNVECTOR *pdv)
{
    UNICODE_STRING SafeFileName;
    INT Ret;

    DBG_UNREFERENCED_PARAMETER(dwPidTid);
    DBG_UNREFERENCED_PARAMETER(pdv);

    DPRINT("NtGdiAddFontResourceW\n");

    /* cwc = Length + trailing zero. */
    if ((cwc <= 1) || (cwc > UNICODE_STRING_MAX_CHARS))
        return 0;

    SafeFileName.Length = (USHORT)((cwc - 1) * sizeof(WCHAR));
    SafeFileName.MaximumLength = SafeFileName.Length + sizeof(UNICODE_NULL);
    SafeFileName.Buffer = ExAllocatePoolWithTag(PagedPool,
                                                SafeFileName.MaximumLength,
                                                TAG_STRING);
    if (!SafeFileName.Buffer)
        return 0;

    /* Copy the whole buffer once (the names and the terminating NUL), then check the copy: user mode can
       change its buffer after a check */
    _SEH2_TRY
    {
        ProbeForRead(pwcFiles, cwc * sizeof(WCHAR), sizeof(WCHAR));
        RtlCopyMemory(SafeFileName.Buffer, pwcFiles, cwc * sizeof(WCHAR));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ExFreePoolWithTag(SafeFileName.Buffer, TAG_STRING);
        _SEH2_YIELD(return 0);
    }
    _SEH2_END;

    if (!IntCheckFontPathNames(SafeFileName.Buffer, cFiles, cwc))
    {
        ExFreePoolWithTag(SafeFileName.Buffer, TAG_STRING);
        return 0;
    }

    /* The files are named by the caller: open them with the caller's rights */
    Ret = IntGdiAddFontResourceEx(&SafeFileName, cFiles, fl, AFRX_CHECK_ACCESS);

    ExFreePoolWithTag(SafeFileName.Buffer, TAG_STRING);
    return Ret;
}

BOOL
APIENTRY
NtGdiRemoveFontResourceW(
    _In_reads_(cwc) PCWCH pwszFiles,
    _In_ ULONG cwc,
    _In_ ULONG cFiles,
    _In_ ULONG fl,
    _In_ DWORD dwPidTid,
    _In_opt_ const DESIGNVECTOR *pdv)
{
    UNICODE_STRING SafeFileName;
    BOOL Ret;

    DBG_UNREFERENCED_PARAMETER(dwPidTid);
    DBG_UNREFERENCED_PARAMETER(pdv);

    DPRINT("NtGdiRemoveFontResourceW\n");

    /* cwc = Length + trailing zero. */
    if ((cwc <= 1) || (cwc > UNICODE_STRING_MAX_CHARS))
        return FALSE;

    SafeFileName.Length = (USHORT)((cwc - 1) * sizeof(WCHAR));
    SafeFileName.MaximumLength = SafeFileName.Length + sizeof(UNICODE_NULL);
    SafeFileName.Buffer = ExAllocatePoolWithTag(PagedPool,
                                                SafeFileName.MaximumLength,
                                                TAG_STRING);
    if (!SafeFileName.Buffer)
        return FALSE;

    /* Copy the whole buffer once (the names and the terminating NUL), then check the copy: user mode can
       change its buffer after a check */
    _SEH2_TRY
    {
        ProbeForRead(pwszFiles, cwc * sizeof(WCHAR), sizeof(WCHAR));
        RtlCopyMemory(SafeFileName.Buffer, pwszFiles, cwc * sizeof(WCHAR));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ExFreePoolWithTag(SafeFileName.Buffer, TAG_STRING);
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    if (!IntCheckFontPathNames(SafeFileName.Buffer, cFiles, cwc))
    {
        ExFreePoolWithTag(SafeFileName.Buffer, TAG_STRING);
        return FALSE;
    }

    /* The files are named by the caller: the check of their rights is the caller's */
    Ret = IntGdiRemoveFontResource(&SafeFileName, cFiles, fl | AFRX_CHECK_ACCESS);

    ExFreePoolWithTag(SafeFileName.Buffer, TAG_STRING);
    return Ret;
}

HANDLE
APIENTRY
NtGdiAddFontMemResourceEx(
    _In_reads_bytes_(cjBuffer) const VOID *pvBuffer,
    _In_ DWORD cjBuffer,
    _In_reads_bytes_opt_(cjDV) const DESIGNVECTOR *pdv,
    _In_ ULONG cjDV,
    _Out_ PDWORD pNumFonts)
{
    _SEH2_VOLATILE PVOID Buffer = NULL;
    HANDLE Ret;
    DWORD NumFonts = 0;

    DPRINT("NtGdiAddFontMemResourceEx\n");
    DBG_UNREFERENCED_PARAMETER(pdv);
    DBG_UNREFERENCED_PARAMETER(cjDV);

    if (!pvBuffer || !cjBuffer)
        return NULL;

    _SEH2_TRY
    {
        ProbeForRead(pvBuffer, cjBuffer, sizeof(BYTE));
        Buffer = ExAllocatePoolWithQuotaTag(PagedPool, cjBuffer, TAG_FONT);
        RtlCopyMemory(Buffer, pvBuffer, cjBuffer);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        if (Buffer != NULL)
        {
            ExFreePoolWithTag(Buffer, TAG_FONT);
        }
        _SEH2_YIELD(return NULL);
    }
    _SEH2_END;

    Ret = IntGdiAddFontMemResource(Buffer, cjBuffer, &NumFonts);
    ExFreePoolWithTag(Buffer, TAG_FONT);

    _SEH2_TRY
    {
        ProbeForWrite(pNumFonts, sizeof(NumFonts), 1);
        *pNumFonts = NumFonts;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Leak it? */
        _SEH2_YIELD(return NULL);
    }
    _SEH2_END;


    return Ret;
}


BOOL
APIENTRY
NtGdiRemoveFontMemResourceEx(
    _In_ HANDLE hMMFont)
{
    return IntGdiRemoveFontMemResource(hMMFont);
}


 /*
 * @unimplemented
 */
DWORD
APIENTRY
NtGdiGetCharacterPlacementW(
    _In_ HDC hdc,
    _In_reads_(nCount) PCWCH pwsz,
    _In_ INT nCount,
    _In_ INT nMaxExtent,
    _Inout_opt_ LPGCP_RESULTSW pgcpw,
    _In_ DWORD dwFlags)
{
    UNIMPLEMENTED;
    return 0;
#if 0
    return GreGetCharacterPlacementW( hdc,
                                      pwsz,
                                      nCount,
                                      nMaxExtent,
                                      pgcpw,
                                      dwFlags);
#endif
}

DWORD
APIENTRY
NtGdiGetFontData(
    _In_ HDC hDC,
    _In_ DWORD Table,
    _In_ DWORD Offset,
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ DWORD Size)
{
  PDC Dc;
  PDC_ATTR pdcattr;
  HFONT hFont;
  PTEXTOBJ TextObj;
  PFONTGDI FontGdi;
  DWORD Result = GDI_ERROR;

  Dc = DC_LockDc(hDC);
  if (Dc == NULL)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     return GDI_ERROR;
  }
  pdcattr = Dc->pdcattr;

  hFont = pdcattr->hlfntNew;
  TextObj = RealizeFontInit(hFont);
  DC_UnlockDc(Dc);

  if (TextObj == NULL)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     return GDI_ERROR;
  }

  FontGdi = ObjToGDI(TextObj->Font, FONT);

  if (!Buffer || !Size)
  {
     /* Size query */
     Result = ftGdiGetFontData(FontGdi, Table, Offset, NULL, 0);
  }
  else
  {
     DWORD cjTable, cjCopy;
     PVOID pvSafe;

     /* FreeType writes the table into a kernel buffer, while it holds its lock; the caller's buffer is
        written afterwards, under SEH. The kernel buffer needs no more than the table. */
     cjTable = ftGdiGetFontData(FontGdi, Table, Offset, NULL, 0);
     if (cjTable == GDI_ERROR)
     {
        Result = GDI_ERROR;
     }
     else
     {
        cjCopy = min(Size, cjTable);
        pvSafe = cjCopy ? ExAllocatePoolWithTag(PagedPool, cjCopy, GDITAG_TEXT) : NULL;
        if (cjCopy && !pvSafe)
        {
           EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
           Result = GDI_ERROR;
        }
        else
        {
           Result = ftGdiGetFontData(FontGdi, Table, Offset, pvSafe, cjCopy);
           if (Result != GDI_ERROR && Result > cjCopy)
           {
              /* Never more than the kernel buffer holds */
              Result = GDI_ERROR;
           }
           if (Result != GDI_ERROR && Result != 0)
           {
              _SEH2_TRY
              {
                  ProbeForWrite(Buffer, Result, 1);
                  RtlCopyMemory(Buffer, pvSafe, Result);
              }
              _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
              {
                  Result = GDI_ERROR;
              }
              _SEH2_END
           }
           if (pvSafe) ExFreePoolWithTag(pvSafe, GDITAG_TEXT);
        }
     }
  }

  TEXTOBJ_UnlockText(TextObj);

  return Result;
}

/* @implemented */
DWORD
APIENTRY
NtGdiGetFontUnicodeRanges(
    _In_ HDC hdc,
    _Out_opt_ LPGLYPHSET pgs)
{
  PDC pDc;
  PDC_ATTR pdcattr;
  HFONT hFont;
  PTEXTOBJ TextObj;
  PFONTGDI FontGdi;
  DWORD Size = 0;
  PGLYPHSET pgsSafe;
  NTSTATUS Status = STATUS_SUCCESS;

  pDc = DC_LockDc(hdc);
  if (!pDc)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     return 0;
  }

  pdcattr = pDc->pdcattr;

  hFont = pdcattr->hlfntNew;
  TextObj = RealizeFontInit(hFont);

  if ( TextObj == NULL)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     goto Exit;
  }
  FontGdi = ObjToGDI(TextObj->Font, FONT);

  Size = ftGetFontUnicodeRanges( FontGdi, NULL);

  if (Size && pgs)
  {
     pgsSafe = ExAllocatePoolZero(PagedPool, Size, GDITAG_TEXT);
     if (!pgsSafe)
     {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        Size = 0;
        goto Exit;
     }

     Size = ftGetFontUnicodeRanges( FontGdi, pgsSafe);

     if (Size)
     {
        _SEH2_TRY
        {
            ProbeForWrite(pgs, Size, 1);
            RtlCopyMemory(pgs, pgsSafe, Size);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
           Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END

        if (!NT_SUCCESS(Status)) Size = 0;
     }
     ExFreePoolWithTag(pgsSafe, GDITAG_TEXT);
  }
Exit:
  if (TextObj)
     TEXTOBJ_UnlockText(TextObj);
  DC_UnlockDc(pDc);
  return Size;
}

ULONG
APIENTRY
NtGdiGetGlyphOutline(
    _In_ HDC hdc,
    _In_ WCHAR wch,
    _In_ UINT iFormat,
    _Out_ LPGLYPHMETRICS pgm,
    _In_ ULONG cjBuf,
    _Out_writes_bytes_opt_(cjBuf) PVOID UnsafeBuf,
    _In_opt_ const MAT2 *pmat2,
    _In_ BOOL bIgnoreRotation)
{
  ULONG Ret = GDI_ERROR;
  PDC dc;
  PVOID pvBuf = NULL;
  GLYPHMETRICS gm;
  MAT2 mat2Safe;
  NTSTATUS Status = STATUS_SUCCESS;

  /* The matrix is read once, into a kernel copy */
  if (pmat2)
  {
     _SEH2_TRY
     {
         ProbeForRead(pmat2, sizeof(MAT2), 1);
         RtlCopyMemory(&mat2Safe, pmat2, sizeof(MAT2));
     }
     _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
     {
         Status = _SEH2_GetExceptionCode();
     }
     _SEH2_END

     if (!NT_SUCCESS(Status))
     {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return GDI_ERROR;
     }
     pmat2 = &mat2Safe;
  }

  dc = DC_LockDc(hdc);
  if (!dc)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     return GDI_ERROR;
  }

  /* The metrics are given back also when the call fails */
  RtlZeroMemory(&gm, sizeof(gm));

  if (UnsafeBuf && cjBuf)
  {
     pvBuf = ExAllocatePoolZero(PagedPool, cjBuf, GDITAG_TEXT);
     if (!pvBuf)
     {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Exit;
     }
  }

  Ret = ftGdiGetGlyphOutline( dc,
                             wch,
                         iFormat,
                             pgm ? &gm : NULL,
                           cjBuf,
                           pvBuf,
                           pmat2,
                 bIgnoreRotation);

  if (pvBuf)
  {
     _SEH2_TRY
     {
         ProbeForWrite(UnsafeBuf, cjBuf, 1);
         RtlCopyMemory(UnsafeBuf, pvBuf, cjBuf);
     }
     _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
     {
         Status = _SEH2_GetExceptionCode();
     }
     _SEH2_END

     ExFreePoolWithTag(pvBuf, GDITAG_TEXT);
  }

  if (pgm)
  {
     _SEH2_TRY
     {
         ProbeForWrite(pgm, sizeof(GLYPHMETRICS), 1);
         RtlCopyMemory(pgm, &gm, sizeof(GLYPHMETRICS));
     }
     _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
     {
         Status = _SEH2_GetExceptionCode();
     }
     _SEH2_END
  }

  if (! NT_SUCCESS(Status))
  {
     EngSetLastError(ERROR_INVALID_PARAMETER);
     Ret = GDI_ERROR;
  }

Exit:
  DC_UnlockDc(dc);
  return Ret;
}

DWORD
APIENTRY
NtGdiGetKerningPairs(
    _In_ HDC  hDC,
    _In_ ULONG NumPairs,
    _Out_writes_(NumPairs) LPKERNINGPAIR krnpair)
{
  PDC dc;
  PDC_ATTR pdcattr;
  PTEXTOBJ TextObj;
  DWORD Count;
  KERNINGPAIR *pKP;
  NTSTATUS Status = STATUS_SUCCESS;

  dc = DC_LockDc(hDC);
  if (!dc)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     return 0;
  }

  pdcattr = dc->pdcattr;
  TextObj = RealizeFontInit(pdcattr->hlfntNew);
  DC_UnlockDc(dc);

  if (!TextObj)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     return 0;
  }

  /* The realization stays locked: the amounts are for its size */
  Count = ftGdiGetKerningPairs(TextObj,0,NULL);

  if ( Count && krnpair )
  {
     if (Count > NumPairs)
     {
        TEXTOBJ_UnlockText(TextObj);
        EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
     }
     pKP = ExAllocatePoolZero(PagedPool, Count * sizeof(KERNINGPAIR), GDITAG_TEXT);
     if (!pKP)
     {
        TEXTOBJ_UnlockText(TextObj);
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
     }
     ftGdiGetKerningPairs(TextObj,Count,pKP);
     _SEH2_TRY
     {
        ProbeForWrite(krnpair, Count * sizeof(KERNINGPAIR), 1);
        RtlCopyMemory(krnpair, pKP, Count * sizeof(KERNINGPAIR));
     }
     _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
     {
        Status = _SEH2_GetExceptionCode();
     }
     _SEH2_END
     if (!NT_SUCCESS(Status))
     {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        Count = 0;
     }
     ExFreePoolWithTag(pKP,GDITAG_TEXT);
  }
  TEXTOBJ_UnlockText(TextObj);
  return Count;
}

/*
 From "Undocumented Windows 2000 Secrets" Appendix B, Table B-2, page
 472, this is NtGdiGetOutlineTextMetricsInternalW.
 */
ULONG
APIENTRY
NtGdiGetOutlineTextMetricsInternalW(
    _In_ HDC hDC,
    _In_ ULONG Data,
    _Out_opt_ POUTLINETEXTMETRICW otm,
    _In_ PTMDIFF Tmd)
{
  PDC dc;
  PDC_ATTR pdcattr;
  PTEXTOBJ TextObj;
  PFONTGDI FontGDI;
  HFONT hFont = 0;
  ULONG Size;
  OUTLINETEXTMETRICW *potm;
  LOGFONTW lf;
  NTSTATUS Status = STATUS_SUCCESS;

  dc = DC_LockDc(hDC);
  if (!dc)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     return 0;
  }
  pdcattr = dc->pdcattr;
  hFont = pdcattr->hlfntNew;
  TextObj = RealizeFontInit(hFont);
  DC_UnlockDc(dc);
  if (!TextObj)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     return 0;
  }
  FontGDI = ObjToGDI(TextObj->Font, FONT);
  if (!(FontGDI->flType & FO_TYPE_TRUETYPE))
  {
     TEXTOBJ_UnlockText(TextObj);
     return 0;
  }
  /* This realization's request: its style is reported, not the last one realized with the face.
   * The size is requested and the metrics read under one hold of the FreeType lock, and the
   * realization stays locked meanwhile. */
  lf = TextObj->logfont.elfEnumLogfontEx.elfLogFont;
  Size = TextIntGetOutlineTextMetrics(TextObj, FontGDI, 0, NULL, &lf);
  if (!otm)
  {
      TEXTOBJ_UnlockText(TextObj);
      return Size;
  }
  if (Size > Data)
  {
      TEXTOBJ_UnlockText(TextObj);
      EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
      return 0;
  }
  potm = ExAllocatePoolWithTag(PagedPool, Size, GDITAG_TEXT);
  if (!potm)
  {
      TEXTOBJ_UnlockText(TextObj);
      EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
      return 0;
  }
  RtlZeroMemory(potm, Size);
  TextIntGetOutlineTextMetrics(TextObj, FontGDI, Size, potm, &lf);
  TEXTOBJ_UnlockText(TextObj);

  _SEH2_TRY
  {
      ProbeForWrite(otm, Size, 1);
      RtlCopyMemory(otm, potm, Size);
  }
  _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
  {
      Status = _SEH2_GetExceptionCode();
  }
  _SEH2_END

  if (!NT_SUCCESS(Status))
  {
     EngSetLastError(ERROR_INVALID_PARAMETER);
     Size = 0;
  }

  ExFreePoolWithTag(potm,GDITAG_TEXT);
  return Size;
}

W32KAPI
BOOL
APIENTRY
NtGdiGetFontResourceInfoInternalW(
    _In_reads_(cwc) PCWCH pwszFiles,
    _In_ ULONG cwc,
    _In_ ULONG cFiles,
    _In_ UINT cjIn,
    _Inout_ PDWORD pdwBytes,
    _Out_writes_bytes_(*pdwBytes) PVOID pvBuf,
    _In_ DWORD dwType)
{
    NTSTATUS Status = STATUS_SUCCESS;
    DWORD dwBytes, dwBytesRequested;
    UNICODE_STRING SafeFileNames;
    BOOL bRet = FALSE;
    ULONG cbStringSize;
    LPVOID Buffer = NULL;

    /* FIXME: Handle cFiles > 0 */

    /* Check for valid dwType values */
    if (dwType > 5)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* The string must at least have a terminator (we subtract it below), and
       its size must fit into a UNICODE_STRING (also rules out ULONG overflow
       of cwc * sizeof(WCHAR)) */
    if ((cwc == 0) || (cwc > (MAXUSHORT / sizeof(WCHAR))))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Allocate a safe unicode string buffer */
    cbStringSize = cwc * sizeof(WCHAR);
    SafeFileNames.Length = (USHORT)(cbStringSize - sizeof(WCHAR));
    SafeFileNames.MaximumLength = (USHORT)cbStringSize;
    SafeFileNames.Buffer = ExAllocatePoolWithTag(PagedPool,
                                                 cbStringSize,
                                                 TAG_USTR);
    if (!SafeFileNames.Buffer)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    RtlZeroMemory(SafeFileNames.Buffer, cbStringSize);

    /* Check buffers and copy pwszFiles to safe unicode string */
    _SEH2_TRY
    {
        ProbeForRead(pwszFiles, cbStringSize, 1);
        ProbeForWrite(pdwBytes, sizeof(DWORD), 1);

        /* Capture the size once. It is used for the probe, the allocation
           and the copy back, and may never exceed the caller's buffer size. */
        dwBytes = *pdwBytes;
        if (pvBuf)
        {
            dwBytes = min(dwBytes, cjIn);
            ProbeForWrite(pvBuf, dwBytes, 1);
        }
        dwBytesRequested = dwBytes;

        RtlCopyMemory(SafeFileNames.Buffer, pwszFiles, cbStringSize);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END

    if(!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        /* Free the string buffer for the safe filename */
        ExFreePoolWithTag(SafeFileNames.Buffer, TAG_USTR);
        return FALSE;
    }

    /* A buffer that is too small for the answer is copied back all the same */
    Buffer = ExAllocatePoolZero(PagedPool,
                                (dwBytes > 0) ? dwBytes : sizeof(DWORD),
                                TAG_FINF);
    if (!Buffer)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        ExFreePoolWithTag(SafeFileNames.Buffer, TAG_USTR);
        return FALSE;
    }

    /* Do the actual call */
    bRet = IntGdiGetFontResourceInfo(&SafeFileNames,
                                     (pvBuf ? Buffer : NULL),
                                     &dwBytes, dwType);

    /* Check if succeeded */
    if (bRet)
    {
        /* Copy the data back to caller */
        _SEH2_TRY
        {
            /* Buffers are already probed, with the same size we copy here */
            if (pvBuf && dwBytesRequested > 0)
                RtlCopyMemory(pvBuf, Buffer, min(dwBytesRequested, dwBytes));
            *pdwBytes = dwBytes;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END

        if(!NT_SUCCESS(Status))
        {
            SetLastNtError(Status);
            bRet = FALSE;
        }
    }

    ExFreePoolWithTag(Buffer, TAG_FINF);
    /* Free the string for the safe filenames */
    ExFreePoolWithTag(SafeFileNames.Buffer, TAG_USTR);

    return bRet;
}

/* @unimplemented */
BOOL
APIENTRY
NtGdiGetRealizationInfo(
    _In_ HDC hdc,
    _Out_ PREALIZATION_INFO pri,
    _In_ HFONT hf)
{
  PDC pDc;
  PTEXTOBJ pTextObj;
  PFONTGDI pFontGdi;
  PDC_ATTR pdcattr;
  BOOL Ret = FALSE;
  REALIZATION_INFO ri;
  MATRIX mxWorldToDevice;

  pDc = DC_LockDc(hdc);
  if (!pDc)
  {
     EngSetLastError(ERROR_INVALID_HANDLE);
     return 0;
  }
  pdcattr = pDc->pdcattr;
  mxWorldToDevice = *DC_pmxWorldToDevice(pDc);
  pTextObj = RealizeFontInit(pdcattr->hlfntNew);
  DC_UnlockDc(pDc);
  if (pTextObj == NULL)
  {
     /* hlfntNew is in the user-writable DC_ATTR: it may name nothing */
     EngSetLastError(ERROR_INVALID_HANDLE);
     return FALSE;
  }

  /* The realization stays locked, and with it the font it holds, while the font is read */
  pFontGdi = ObjToGDI(pTextObj->Font, FONT);
  Ret = ftGdiGetRealizationInfo(pFontGdi, &pTextObj->logfont.elfEnumLogfontEx.elfLogFont, &mxWorldToDevice, &ri);
  TEXTOBJ_UnlockText(pTextObj);
  if (Ret)
  {
     if (pri)
     {
        NTSTATUS Status = STATUS_SUCCESS;
        _SEH2_TRY
        {
            ProbeForWrite(pri, sizeof(REALIZATION_INFO), 1);
            RtlCopyMemory(pri, &ri, sizeof(REALIZATION_INFO));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END

        if(!NT_SUCCESS(Status))
        {
            SetLastNtError(Status);
            return FALSE;
        }
     }
     /* hf is not used: no shared font cache entry takes the realization of the DC's font, which may be another
        font than hf */
     UNREFERENCED_PARAMETER(hf);
  }
  return Ret;
}

DWORD
APIENTRY
NtGdiGetFontFileData(
    _In_ UINT uFileCollectionID,
    _In_ UINT uFileIndex,
    _In_ PULONGLONG pullFileOffset,
    _Out_writes_bytes_(cjBuf) PVOID pvBuf,
    _In_ SIZE_T cjBuf)
{
    ULONGLONG Offset = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    _SEH2_TRY
    {
        ProbeForRead(pullFileOffset, sizeof(*pullFileOffset), 1);
        Offset = *pullFileOffset;
        ProbeForWrite(pvBuf, cjBuf, 1);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    return ftGdiGetFontFileData(uFileCollectionID, uFileIndex, Offset, pvBuf, cjBuf);
}

DWORD
APIENTRY
NtGdiGetFontFileInfo(
    _In_ UINT uFileCollectionID,
    _In_ UINT uFileIndex,
    _Out_writes_bytes_(cjSize) PFONT_FILE_INFO pffi,
    _In_ SIZE_T cjSize,
    _Out_opt_ PSIZE_T pcjActualSize)
{
    PFONT_FILE_INFO Info;
    SIZE_T cbInfo;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOL Ret = FALSE;

    _SEH2_TRY
    {
        if (pcjActualSize)
            ProbeForWrite(pcjActualSize, sizeof(*pcjActualSize), 1);
        ProbeForWrite(pffi, cjSize, 1);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    if (!ftGdiGetFontFileInfo(uFileCollectionID, uFileIndex, &Info, &cbInfo))
        return FALSE;

    _SEH2_TRY
    {
        if (pcjActualSize)
            *pcjActualSize = cbInfo;

        if (cbInfo <= cjSize)
        {
            RtlCopyMemory(pffi, Info, cbInfo);
            Ret = TRUE;
        }
        else
        {
            EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    ExFreePoolWithTag(Info, TAG_FONT);
    return Ret;
}

BOOL
APIENTRY
NtGdiGetFontRealizationInfo(
    _In_ HDC hdc,
    _Out_ FONT_REALIZATION_INFO* info)
{
    PDC pDc;
    PTEXTOBJ pTextObj;
    PFONTGDI pFontGdi;
    LOGFONTW LogFont;
    MATRIX mxWorldToDevice;
    FONT_REALIZATION_INFO Fri;
    DWORD cbInfo = 0;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOL Ret;

    _SEH2_TRY
    {
        ProbeForRead(info, sizeof(DWORD), 1);
        cbInfo = info->size;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    /* Only the two layouts of the structure exist: up to instance_id, and up to face_index and simulations */
    if (cbInfo != FIELD_OFFSET(FONT_REALIZATION_INFO, file_count) &&
        cbInfo != sizeof(FONT_REALIZATION_INFO))
        return FALSE;

    pDc = DC_LockDc(hdc);
    if (!pDc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    mxWorldToDevice = *DC_pmxWorldToDevice(pDc);
    pTextObj = RealizeFontInit(pDc->pdcattr->hlfntNew);
    DC_UnlockDc(pDc);
    if (!pTextObj)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    /* The text object does not pin the font: the font is validated and read under the FreeType lock */
    pFontGdi = ObjToGDI(pTextObj->Font, FONT);
    LogFont = pTextObj->logfont.elfEnumLogfontEx.elfLogFont;
    RtlZeroMemory(&Fri, sizeof(Fri));
    Ret = ftGdiGetFontRealization(pFontGdi, &LogFont, &mxWorldToDevice, &Fri);
    TEXTOBJ_UnlockText(pTextObj);
    if (!Ret)
        return FALSE;
    Fri.size = cbInfo;

    _SEH2_TRY
    {
        ProbeForWrite(info, cbInfo, 1);
        RtlCopyMemory(info, &Fri, cbInfo);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    return TRUE;
}

/* References the font for a DC that selects it. A font that its process has deleted cannot be selected any more, also not
   while another DC still has it (Windows 10). */
PLFONT
FASTCALL
LFONT_SelectFont(
    _In_ HFONT hfont)
{
    PLFONT plfnt = LFONT_ShareLockFont(hfont);
    LONG lOld, lSelected;

    if (!plfnt)
        return NULL;

    lSelected = plfnt->lSelected;
    do
    {
        lOld = lSelected;
        if (lOld & (LFONT_DELETE_PENDING | LFONT_DELETED))
        {
            LFONT_ShareUnlockFont(plfnt);
            return NULL;
        }
        lSelected = InterlockedCompareExchange(&plfnt->lSelected, lOld + 1, lOld);
    }
    while (lSelected != lOld);

    return plfnt;
}

/* One more DC state has the font of a DC state that keeps it: a saved or restored state. The font may be deleted. */
VOID
FASTCALL
LFONT_vAddSelection(
    _Inout_ PLFONT plfnt)
{
    GDIOBJ_vReferenceObjectByPointer(&plfnt->BaseObject);
    InterlockedIncrement(&plfnt->lSelected);
}

/* A DC lets go of its font, and drops its reference. The last one deletes a font whose deletion was asked for. */
VOID
FASTCALL
LFONT_vDeselect(
    _Inout_ PLFONT plfnt)
{
    ASSERT((plfnt->lSelected & LFONT_SELECTED_MASK) != 0);

    /* The handle is charged to its process, so only that process can delete the font. If another one lets go last, the
       font waits for the next DeleteObject or for the end of its process. */
    if (InterlockedDecrement(&plfnt->lSelected) == LFONT_DELETE_PENDING &&
        GreGetObjectOwner(plfnt->BaseObject.hHmgr) == GDI_OBJ_HMGR_POWNED &&
        InterlockedCompareExchange(&plfnt->lSelected,
                                   LFONT_DELETE_PENDING | LFONT_DELETED,
                                   LFONT_DELETE_PENDING) == LFONT_DELETE_PENDING)
    {
        /* This drops the reference, too */
        GDIOBJ_vDeleteObject(&plfnt->BaseObject);
        return;
    }

    LFONT_ShareUnlockFont(plfnt);
}

/* DeleteObject for a font of the calling process: a font that a DC or a saved DC state has selected stays as it is until
   the last of them lets go of it, and deleting it again succeeds (Windows 10) */
BOOL
FASTCALL
LFONT_bDeleteFont(
    _In_ HFONT hfont)
{
    PLFONT plfnt = LFONT_ShareLockFont(hfont);
    LONG lOld, lNew, lSelected;

    if (!plfnt)
        return FALSE;

    /* Checked again now that the reference is held: a font that win32k makes public (for captions and menus) is not the
       process's any more */
    if (GreGetObjectOwner(hfont) != GDI_OBJ_HMGR_POWNED)
    {
        LFONT_ShareUnlockFont(plfnt);
        return FALSE;
    }

    lSelected = plfnt->lSelected;
    do
    {
        lOld = lSelected;
        if (lOld & LFONT_DELETED)
        {
            /* Another thread is deleting it */
            LFONT_ShareUnlockFont(plfnt);
            return FALSE;
        }
        lNew = lOld | ((lOld & LFONT_SELECTED_MASK) ? LFONT_DELETE_PENDING : LFONT_DELETED);
        lSelected = InterlockedCompareExchange(&plfnt->lSelected, lNew, lOld);
    }
    while (lSelected != lOld);

    if (lNew & LFONT_DELETED)
    {
        /* This drops the reference, too */
        GDIOBJ_vDeleteObject(&plfnt->BaseObject);
        return TRUE;
    }

    /* gdi32 looks at this flag before it selects a font. Our reference keeps the entry from being used again. */
    GDIOBJ_vSetEntryFlags(&plfnt->BaseObject, GDI_ENTRY_DELETING);
    LFONT_ShareUnlockFont(plfnt);
    return TRUE;
}

HFONT
APIENTRY
HfontCreate(
    const ENUMLOGFONTEXDVW *pelfw,
    _In_ ULONG cjElfw,
    _In_ LFTYPE lft,
    _In_ FLONG  fl,
    _In_opt_ PVOID pvCliData)
{
  HFONT hNewFont;
  PLFONT plfont;

  if (!pelfw)
  {
      return NULL;
  }

  plfont = LFONT_AllocFontWithHandle();
  if (!plfont)
  {
      return NULL;
  }
  hNewFont = plfont->BaseObject.hHmgr;

  plfont->lft = lft;
  plfont->fl  = fl;
  RtlCopyMemory (&plfont->logfont, pelfw, sizeof(ENUMLOGFONTEXDVW));
  ExInitializePushLock(&plfont->lock);

  if (pelfw->elfEnumLogfontEx.elfLogFont.lfEscapement !=
      pelfw->elfEnumLogfontEx.elfLogFont.lfOrientation)
  {
    /* This should really depend on whether GM_ADVANCED is set */
    plfont->logfont.elfEnumLogfontEx.elfLogFont.lfOrientation =
    plfont->logfont.elfEnumLogfontEx.elfLogFont.lfEscapement;
  }
  LFONT_UnlockFont(plfont);

  if (pvCliData && hNewFont)
  {
    // FIXME: Use GDIOBJ_InsertUserData
    KeEnterCriticalRegion();
    {
       INT Index = GDI_HANDLE_GET_INDEX((HGDIOBJ)hNewFont);
       PGDI_TABLE_ENTRY Entry = &GdiHandleTable->Entries[Index];
       Entry->UserData = pvCliData;
    }
    KeLeaveCriticalRegion();
  }

  return hNewFont;
}


HFONT
APIENTRY
NtGdiHfontCreate(
    _In_reads_bytes_(cjElfw) const ENUMLOGFONTEXDVW *pelfw,
    _In_ ULONG cjElfw,
    _In_ LFTYPE lft,
    _In_ FLONG  fl,
    _In_opt_ PVOID pvCliData)
{
  ENUMLOGFONTEXDVW SafeLogfont;
  NTSTATUS Status = STATUS_SUCCESS;

  /* Silence GCC warnings */
  SafeLogfont.elfEnumLogfontEx.elfLogFont.lfEscapement = 0;
  SafeLogfont.elfEnumLogfontEx.elfLogFont.lfOrientation = 0;

  if (!pelfw)
  {
      return NULL;
  }

  _SEH2_TRY
  {
      ProbeForRead(pelfw, sizeof(ENUMLOGFONTEXDVW), 1);
      RtlCopyMemory(&SafeLogfont, pelfw, sizeof(ENUMLOGFONTEXDVW));
  }
  _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
  {
      Status = _SEH2_GetExceptionCode();
  }
  _SEH2_END

  if (!NT_SUCCESS(Status))
  {
      return NULL;
  }

  return HfontCreate(&SafeLogfont, cjElfw, lft, fl, pvCliData);
}


/* This function is called from GetCharWidthA/W/I, GetCharWidth32A/W, and GetCharWidthFloatA/W. */
BOOL NTAPI
NtGdiGetCharWidthW(
    _In_ HDC hDC,
    _In_ UINT FirstChar,
    _In_ UINT Count,
    _In_reads_opt_(Count) PCWCH UnSafepwc,
    _In_ FLONG fl,
    _Out_writes_bytes_(Count * sizeof(INT)) PVOID Buffer)
{
    BOOL ret = FALSE;
    PVOID pTmpBuffer = NULL;
    PWCHAR pSafePwc = NULL;
    NTSTATUS Status;
    WCHAR StackPwc[40];
    INT StackBuffer[40];

    if (!Count || Count > MAX_TEXT_BUFFER / sizeof(INT))
        return FALSE;

    if (UnSafepwc)
    {
        if (Count <= _countof(StackPwc))
            pSafePwc = StackPwc;
        else
            pSafePwc = ExAllocatePoolWithTag(PagedPool, Count * sizeof(WCHAR), GDITAG_TEXT);

        if (!pSafePwc)
            return FALSE;

        Status = MmCopyFromCaller(pSafePwc, UnSafepwc, Count * sizeof(WCHAR));
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }

    if (Count <= _countof(StackBuffer))
        pTmpBuffer = StackBuffer;
    else
        pTmpBuffer = ExAllocatePoolWithTag(PagedPool, Count * sizeof(INT), GDITAG_TEXT);

    if (!pTmpBuffer)
        goto Cleanup;

    RtlZeroMemory(pTmpBuffer, Count * sizeof(INT));
    ret = GreGetCharWidthW(hDC, FirstChar, Count, pSafePwc, fl, pTmpBuffer);
    if (ret)
    {
        Status = MmCopyToCaller(Buffer, pTmpBuffer, Count * sizeof(INT));
        ret = NT_SUCCESS(Status);
    }

Cleanup:
    if (pTmpBuffer && pTmpBuffer != StackBuffer)
        ExFreePoolWithTag(pTmpBuffer, GDITAG_TEXT);
    if (pSafePwc && pSafePwc != StackPwc)
        ExFreePoolWithTag(pSafePwc, GDITAG_TEXT);
    return ret;
}

/* This function is called from GetCharABCWidthsA/W/I and GetCharABCWidthsFloatA/W. */
BOOL NTAPI
NtGdiGetCharABCWidthsW(
    _In_ HDC hDC,
    _In_ UINT FirstChar,
    _In_ UINT Count,
    _In_reads_opt_(Count) PCWCH UnSafepwch,
    _In_ FLONG fl,
    _Out_writes_bytes_(Count * sizeof(ABC)) PVOID Buffer)
{
    BOOL ret = FALSE;
    PVOID SafeBuff = NULL;
    PWCHAR Safepwch = NULL;
    ULONG cbABCs;
    NTSTATUS Status;
    WCHAR Stackpwch[28];
    ABC StackABCs[28];

    if (!Buffer || (UnSafepwch && !Count) || Count > MAX_TEXT_BUFFER / sizeof(ABC))
        return FALSE;

    if (UnSafepwch)
    {
        UINT pwchSize = Count * sizeof(WCHAR);
        if (Count <= _countof(Stackpwch))
            Safepwch = Stackpwch;
        else
            Safepwch = ExAllocatePoolWithTag(PagedPool, pwchSize, GDITAG_TEXT);

        if (!Safepwch)
            return FALSE;

        Status = MmCopyFromCaller(Safepwch, UnSafepwch, pwchSize);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }

    cbABCs = Count * sizeof(ABC);
    if (Count <= _countof(StackABCs))
        SafeBuff = StackABCs;
    else
        SafeBuff = ExAllocatePoolWithTag(PagedPool, cbABCs, GDITAG_TEXT);

    if (!SafeBuff)
        goto Cleanup;

    RtlZeroMemory(SafeBuff, cbABCs);
    ret = GreGetCharABCWidthsW(hDC, FirstChar, Count, Safepwch, fl, SafeBuff);
    if (ret)
    {
        Status = MmCopyToCaller(Buffer, SafeBuff, cbABCs);
        ret = NT_SUCCESS(Status);
    }

Cleanup:
    if (SafeBuff && SafeBuff != StackABCs)
        ExFreePoolWithTag(SafeBuff, GDITAG_TEXT);
    if (Safepwch && Safepwch != Stackpwch)
        ExFreePoolWithTag(Safepwch, GDITAG_TEXT);
    return ret;
}

/* This function is called from the undocumented GetCharWidthInfo (the edit control uses it for the margins of CJK fonts) */
__kernel_entry
W32KAPI
BOOL
APIENTRY
NtGdiGetCharWidthInfo(
    _In_ HDC hdc,
    _Out_ PCHWIDTHINFO pChWidthInfo)
{
    CHWIDTHINFO Info;

    if (!pChWidthInfo || !GreGetCharWidthInfo(hdc, &Info))
        return FALSE;

    return NT_SUCCESS(MmCopyToCaller(pChWidthInfo, &Info, sizeof(Info)));
}

/* This function is called from GetGlyphIndicesA/W */
__kernel_entry
W32KAPI
DWORD
APIENTRY
NtGdiGetGlyphIndicesW(
    _In_ HDC hdc,
    _In_reads_opt_(cwc) PCWCH pwc,
    _In_ INT cwc,
    _Out_writes_opt_(cwc) PWORD pgi,
    _In_ DWORD iMode)
{
    return NtGdiGetGlyphIndicesWInternal(hdc, pwc, cwc, pgi, iMode, FALSE);
}

__kernel_entry
W32KAPI
DWORD
APIENTRY
NtGdiGetGlyphIndicesWInternal(
    _In_ HDC hdc,
    _In_reads_opt_(cwc) PCWCH pwc,
    _In_ INT cwc,
    _Out_writes_opt_(cwc) PWORD pgi,
    _In_ DWORD iMode,
    _In_ BOOL bSubset)
{
    if (cwc < 0)
        return GDI_ERROR;

    if (!cwc && !pwc && !pgi && !iMode)
        return GreGetGlyphIndicesW(hdc, NULL, 0, NULL, 0, bSubset);

    if (cwc == 0)
        return GDI_ERROR;

    const SIZE_T elemSize = sizeof(WORD) + sizeof(WCHAR);
    if ((SIZE_T)cwc > (MAX_TEXT_BUFFER / elemSize))
        return GDI_ERROR;

    // Allocate a working buffer (for pgi and pwc)
    WORD stackBuf[80];
    PWORD workBuf = NULL;
    if ((SIZE_T)cwc <= (sizeof(stackBuf) / elemSize))
    {
        workBuf = stackBuf;
    }
    else
    {
        SIZE_T workBufSize = cwc * elemSize;
        workBuf = ExAllocatePoolWithTag(PagedPool, workBufSize, GDITAG_TEXT);
        if (!workBuf)
            return GDI_ERROR;
    }

    DWORD ret = GDI_ERROR;
    PWCHAR safePwc = (PWCHAR)&workBuf[cwc];
    NTSTATUS Status = MmCopyFromCaller(safePwc, pwc, cwc * sizeof(WCHAR));
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    ret = GreGetGlyphIndicesW(hdc, safePwc, cwc, workBuf, iMode, bSubset);
    if (ret == GDI_ERROR)
        goto Cleanup;

    Status = MmCopyToCaller(pgi, workBuf, cwc * sizeof(WORD));
    if (!NT_SUCCESS(Status))
        ret = GDI_ERROR;

Cleanup:
    if (workBuf != stackBuf)
        ExFreePoolWithTag(workBuf, GDITAG_TEXT);

    return ret;
}
