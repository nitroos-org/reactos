/*
 * PROJECT:     ReactOS Appx deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Ties the manifest the writer gets to the signature (review 3c M2, manifest_verified)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _APPXSVC_MANIFESTTIE_H
#define _APPXSVC_MANIFESTTIE_H

#include "appxhost.h"

/* The signature (WinVerifyTrust on the service's deny-write copy of the package) covers every local file record of the zip, so the
 * inflated AppxManifest.xml of that copy is the signed manifest. The service reads it itself (the zip reader is the one the
 * signature check already runs in this process) and compares every byte the untrusted worker streams for the manifest with it: what
 * the registration then acts on is the signed manifest, never something the worker made up. */
struct manifest_tie;

/* Reads the signed manifest from COPY (a handle of the verified file, read from offset 0). FALSE: it cannot be read (too large,
 * damaged, no manifest): the caller must not set manifest_verified. */
BOOL appx_tie_load(HANDLE copy, struct manifest_tie **tie);
/* The table the worker sent: exactly one File is AppxManifest.xml, of the signed size. FALSE: refuse the package. */
BOOL appx_tie_table(struct manifest_tie *tie, const struct appxrec_table *table);
/* Data of file INDEX: for the manifest, a byte that is not the signed one (or one beyond its end) is FALSE. */
BOOL appx_tie_data(struct manifest_tie *tie, DWORD index, const BYTE *data, DWORD length);
/* End of file INDEX: for the manifest, FALSE when fewer bytes than the signed manifest came. */
BOOL appx_tie_end(struct manifest_tie *tie, DWORD index);
void appx_tie_free(struct manifest_tie *tie);

#endif
