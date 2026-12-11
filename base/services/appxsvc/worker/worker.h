/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The package worker's entry for its program and for the tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef WORKER_H
#define WORKER_H

/* Reads the package of the handle PACKAGE (a seekable read handle) and sends its records to PIPE. Returns
 * ERROR_SUCCESS when the whole package was sent, else the status it reported with DONE (or ERROR_BROKEN_PIPE when the
 * pipe failed). */
DWORD appxwork_run(HANDLE package, HANDLE pipe);

#endif
