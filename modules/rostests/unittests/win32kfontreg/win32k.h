/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     User mode stand-in for win32k.h, for the registry font loader
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

#include <apitest.h>
#include <winreg.h>
#include <shlwapi.h>
#define NTOS_MODE_USER
#include <ndk/cmfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ntstrsafe.h>

#ifndef FASTCALL
#define FASTCALL __fastcall
#endif

#define AFRX_ALTERNATIVE_PATH 0x2
#define AFRX_DOS_DEVICE_PATH 0x4

/* The test points this at a key of its own */
extern UNICODE_STRING g_FontRegPath;

BOOL FASTCALL IntLoadFontsInRegistry(VOID);

/* The test records what the loader asks for */
INT FASTCALL IntGdiAddFontResourceEx(
    _In_ PCUNICODE_STRING FileName,
    _In_ DWORD cFiles,
    _In_ DWORD Characteristics,
    _In_ DWORD dwFlags);
