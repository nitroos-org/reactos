/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reading console files: an XML parser that refuses DTDs and external entities
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/*
 * A console file is a document from anywhere. The parser gets: no DTD at all (ProhibitDTD), no external entities
 * and no resolving of external references, no validation, synchronous loading. If the parser does not accept the
 * ProhibitDTD property the document is not created (fail closed).
 */
HRESULT CreateHardenedDom(IXMLDOMDocument **ppDocument);

/* The file is larger than MMC_MAX_FILE_BYTES */
HRESULT CheckConsoleFileSize(PCWSTR pszFileName);

/* Size check, hardened document, load. A document with a DTD fails to load. */
/* Loads the file into pDocument from the bytes read from one open handle (size limit checked on that handle) */
HRESULT LoadDomFromFile(IXMLDOMDocument *pDocument, PCWSTR pszFileName, VARIANT_BOOL *pSuccess);
HRESULT LoadHardenedDom(PCWSTR pszFileName, IXMLDOMDocument **ppDocument);
