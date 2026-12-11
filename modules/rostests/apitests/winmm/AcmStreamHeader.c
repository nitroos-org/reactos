/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ACM stream conversion: the header of the caller is not written past its size, and a codec converts
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The same source runs as a 64-bit program and as a 32-bit (WoW64) program. The ACM functions write their own
 * bookkeeping into the dwReservedDriver array of the header; on 64 bit that bookkeeping was 16 bytes larger than
 * the array, so the bytes after the header of the caller changed. The first test puts a guard behind the header.
 * The second converts with a codec (G.711 A-law, a public standard table) and is skipped without that driver.
 */

#include <apitest.h>

#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <msacm.h>

typedef MMRESULT (WINAPI *ACMSTREAMOPEN)(PHACMSTREAM, HACMDRIVER, PWAVEFORMATEX, PWAVEFORMATEX, PWAVEFILTER,
                                         DWORD_PTR, DWORD_PTR, DWORD);
typedef MMRESULT (WINAPI *ACMSTREAMHDR)(HACMSTREAM, PACMSTREAMHEADER, DWORD);
typedef MMRESULT (WINAPI *ACMSTREAMCLOSE)(HACMSTREAM, DWORD);

static ACMSTREAMOPEN pAcmStreamOpen;
static ACMSTREAMHDR pAcmStreamPrepareHeader, pAcmStreamUnprepareHeader, pAcmStreamConvert;
static ACMSTREAMCLOSE pAcmStreamClose;

#define GUARD_BYTES 64

struct boxed_header
{
    ACMSTREAMHEADER Header;
    BYTE Guard[GUARD_BYTES];
};

static void Convert(PWAVEFORMATEX Src, PWAVEFORMATEX Dst, const BYTE *In, ULONG InLength, BYTE *Out, ULONG OutLength,
                    ULONG ExpectedOut, const BYTE *Expected, const char *Name)
{
    struct boxed_header Box;
    HACMSTREAM Stream;
    MMRESULT Result;
    ULONG i;

    Result = pAcmStreamOpen(&Stream, NULL, Src, Dst, NULL, 0, 0, 0);
    if (Result != MMSYSERR_NOERROR)
    {
        skip("%s: no converter (acmStreamOpen returned 0x%x)\n", Name, Result);
        return;
    }

    memset(&Box, 0, sizeof(Box));
    memset(Box.Guard, 0xA5, sizeof(Box.Guard));
    Box.Header.cbStruct = sizeof(Box.Header);
    Box.Header.pbSrc = (BYTE *)In;
    Box.Header.cbSrcLength = InLength;
    Box.Header.pbDst = Out;
    Box.Header.cbDstLength = OutLength;
    memset(Out, 0, OutLength);

    Result = pAcmStreamPrepareHeader(Stream, &Box.Header, 0);
    ok(Result == MMSYSERR_NOERROR, "%s: prepare returned 0x%x\n", Name, Result);
    ok(Box.Header.fdwStatus == ACMSTREAMHEADER_STATUSF_PREPARED, "%s: status after prepare 0x%x\n", Name, Box.Header.fdwStatus);

    Result = pAcmStreamConvert(Stream, &Box.Header, ACM_STREAMCONVERTF_BLOCKALIGN);
    ok(Result == MMSYSERR_NOERROR, "%s: convert returned 0x%x\n", Name, Result);
    ok(Box.Header.fdwStatus & ACMSTREAMHEADER_STATUSF_DONE, "%s: status after convert 0x%x\n", Name, Box.Header.fdwStatus);
    ok(Box.Header.cbSrcLengthUsed == InLength, "%s: %lu bytes of %lu used\n", Name, Box.Header.cbSrcLengthUsed, InLength);
    ok(Box.Header.cbDstLengthUsed == ExpectedOut, "%s: %lu bytes made, expected %lu\n", Name, Box.Header.cbDstLengthUsed, ExpectedOut);
    if (Expected && Box.Header.cbDstLengthUsed == ExpectedOut)
        ok(!memcmp(Out, Expected, ExpectedOut), "%s: the converted bytes differ from the expected ones\n", Name);

    Result = pAcmStreamUnprepareHeader(Stream, &Box.Header, 0);
    ok(Result == MMSYSERR_NOERROR, "%s: unprepare returned 0x%x\n", Name, Result);
    ok(Box.Header.fdwStatus == ACMSTREAMHEADER_STATUSF_DONE, "%s: status after unprepare 0x%x\n", Name, Box.Header.fdwStatus);

    for (i = 0; i < sizeof(Box.Guard); i++)
    {
        if (Box.Guard[i] != 0xA5)
        {
            ok(FALSE, "%s: byte %lu behind the header was changed to 0x%02x\n", Name, i, Box.Guard[i]);
            break;
        }
    }
    ok(i == sizeof(Box.Guard), "%s: the bytes behind the header are intact\n", Name);

    Result = pAcmStreamClose(Stream, 0);
    ok(Result == MMSYSERR_NOERROR, "%s: close returned 0x%x\n", Name, Result);
}

START_TEST(AcmStreamHeader)
{
    HMODULE Msacm = LoadLibraryA("msacm32.dll");
    WAVEFORMATEX Src, Dst;
    BYTE Out[512];
    /* 8-bit PCM is unsigned, 16-bit is signed: byte b becomes the 16-bit value (b - 128) * 256 (as the expected
       output #4 of the msacm32 conversion test) */
    static const BYTE Pcm8[8] = { 0x80, 0x81, 0x82, 0x83, 0x90, 0xA0, 0xB0, 0xFF };
    static const BYTE Pcm16[16] = { 0x00, 0x00, 0x00, 0x01, 0x00, 0x02, 0x00, 0x03, 0x00, 0x10, 0x00, 0x20, 0x00, 0x30, 0x00, 0x7F };
    /* G.711 A-law: 0xD5 is +8, 0x55 is -8, 0xAA is +32256, 0x2A is -32256 (the table of the standard, 16-bit scale) */
    static const BYTE Alaw[4] = { 0xD5, 0x55, 0xAA, 0x2A };
    static const BYTE AlawPcm[8] = { 0x08, 0x00, 0xF8, 0xFF, 0x00, 0x7E, 0x00, 0x82 };

    if (!Msacm)
    {
        skip("msacm32 is not there\n");
        return;
    }
    pAcmStreamOpen = (ACMSTREAMOPEN)GetProcAddress(Msacm, "acmStreamOpen");
    pAcmStreamPrepareHeader = (ACMSTREAMHDR)GetProcAddress(Msacm, "acmStreamPrepareHeader");
    pAcmStreamUnprepareHeader = (ACMSTREAMHDR)GetProcAddress(Msacm, "acmStreamUnprepareHeader");
    pAcmStreamConvert = (ACMSTREAMHDR)GetProcAddress(Msacm, "acmStreamConvert");
    pAcmStreamClose = (ACMSTREAMCLOSE)GetProcAddress(Msacm, "acmStreamClose");
    if (!pAcmStreamOpen || !pAcmStreamPrepareHeader || !pAcmStreamUnprepareHeader || !pAcmStreamConvert || !pAcmStreamClose)
    {
        skip("msacm32 has no stream functions\n");
        return;
    }

    /* PCM to PCM: the converter that is part of msacm32 */
    memset(&Src, 0, sizeof(Src));
    Src.wFormatTag = WAVE_FORMAT_PCM; Src.nChannels = 1; Src.nSamplesPerSec = 8000; Src.nAvgBytesPerSec = 8000;
    Src.nBlockAlign = 1; Src.wBitsPerSample = 8;
    Dst = Src;
    Dst.nAvgBytesPerSec = 16000; Dst.nBlockAlign = 2; Dst.wBitsPerSample = 16;
    Convert(&Src, &Dst, Pcm8, sizeof(Pcm8), Out, sizeof(Out), sizeof(Pcm16), Pcm16, "PCM 8 to 16 bit");

    /* A-law to PCM: a codec driver */
    memset(&Src, 0, sizeof(Src));
    Src.wFormatTag = WAVE_FORMAT_ALAW; Src.nChannels = 1; Src.nSamplesPerSec = 8000; Src.nAvgBytesPerSec = 8000;
    Src.nBlockAlign = 1; Src.wBitsPerSample = 8;
    memset(&Dst, 0, sizeof(Dst));
    Dst.wFormatTag = WAVE_FORMAT_PCM; Dst.nChannels = 1; Dst.nSamplesPerSec = 8000; Dst.nAvgBytesPerSec = 16000;
    Dst.nBlockAlign = 2; Dst.wBitsPerSample = 16;
    Convert(&Src, &Dst, Alaw, sizeof(Alaw), Out, sizeof(Out), sizeof(AlawPcm), AlawPcm, "A-law to PCM");
}
