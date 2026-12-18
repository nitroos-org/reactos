/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Base64 text for the persisted bytes of a snap-in
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/* Encodes Size bytes; the text has no line breaks */
HRESULT Base64Encode(const BYTE *pData, SIZE_T Size, CAtlStringW &Text);

/*
 * Decodes Text. White space is skipped; any other character that is not part of the alphabet, a misplaced or missing
 * pad, or more than MaxBytes of output is refused (E_INVALIDARG, or HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE)).
 */
HRESULT Base64Decode(PCWSTR pszText, SIZE_T MaxBytes, CByteBuf &Data);
