/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the service does with a verified package: write it to disk, register it for a user, remove it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * These functions run in the LocalSystem service. Their input is a package a user chose (names, sizes, bytes) and
 * strings a caller gave: every path component is checked before it is used, a reparse point is never followed, an
 * object is created with its final security (no create-then-restrict window), and nothing here parses package bytes.
 */

#ifndef APPXDEPLOY_H
#define APPXDEPLOY_H

#include "appxhost.h"

/* Where things live. The service passes its own; the tests pass directories of their own. */
struct appx_env
{
    const WCHAR *root;          /* the package root, an absolute DOS path (%ProgramFiles%\WindowsApps); exists, prepared */
    const WCHAR *staging;       /* the staging directory, a directory directly below ROOT that only SYSTEM can write */
    const WCHAR *store;         /* the registry store below HKLM (appx_store_open); NULL: APPX_STORE_ROOT */
    BOOL test;                  /* a test (it runs as an administrator): administrators get what SYSTEM has, so that
                                 * the test can delete what it made; every other rule is the service's */
};

/* ---- the writer: a verified package, file by file, into the package directory ----
 *
 * One writer is one package. appx_writer_begin creates the directory <STAGING>\{operation-guid}.dir with the package
 * directory's final owner and DACL (DESIGN 2.3.1: owner SYSTEM, protected, SYSTEM full, Administrators, Users and
 * ALL APPLICATION PACKAGES read and execute, inherited by everything below). The sink functions take what the
 * worker's reader gives (struct appxhost_sink: file_begin, data, file_end) and write the files in table order, each
 * created relative to an open handle of its parent with FILE_CREATE and FILE_OPEN_REPARSE_POINT; a name that meets
 * an existing reparse point, or is not what the table says, ends the writer. appx_writer_commit renames the finished
 * directory (no replace, same volume) to <ROOT>\FULL_NAME. appx_writer_abort deletes whatever the writer made.
 *
 * TABLE (and every path in it) must stay valid until commit or abort. FULL_NAME is the package full name the SERVICE
 * computed; the writer refuses anything that is not a single file name of the characters a full name has.
 * [Content_Types].xml is not written (Windows does not keep it); every other footprint part is. The empty directory
 * microsoft.system.package.metadata is created at commit (Windows' own folder; P02).
 *
 * Errors, in *ERROR_CODE of the sinks and as the return value of the others: ERROR_INSTALL_OUT_OF_DISK_SPACE (the disk
 * is full), ERROR_INSTALL_INVALID_PACKAGE (a name the rules refuse), ERROR_INSTALL_FAILED (out of order, more or fewer
 * bytes than the table says, a reparse point met, another system error), ERROR_ALREADY_EXISTS (commit: the package
 * directory is there; the caller decides, DESIGN 2.4), ERROR_CANCELLED never (the caller cancels by calling abort).
 */
struct appx_writer;

DWORD appx_writer_begin(const struct appx_env *env, const GUID *operation, const WCHAR *full_name,
                        const struct appxrec_table *table, struct appx_writer **writer);
BOOL appx_writer_file_begin(void *writer, DWORD index, DWORD *error_code);
BOOL appx_writer_data(void *writer, DWORD index, const BYTE *data, DWORD length, DWORD *error_code);
BOOL appx_writer_file_end(void *writer, DWORD index, DWORD *error_code);
DWORD appx_writer_commit(struct appx_writer *writer);
void appx_writer_abort(struct appx_writer *writer);
/* the name of the staging directory ("{guid}.dir"), for the journal and the tests */
const WCHAR *appx_writer_name(const struct appx_writer *writer);

/* The Win32 error a system call's NTSTATUS becomes in this service's answers (the disk-full ones become
 * ERROR_INSTALL_OUT_OF_DISK_SPACE). */
DWORD appx_error_from_status(LONG status);

/* ---- deleting ---- */

/* Deletes the directory (or file) NAME directly below the directory PARENT (an absolute DOS path) and everything below
 * it, depth first. A reparse point is deleted as itself and never entered. ERROR_SUCCESS also when it is not there. */
DWORD appx_delete_tree(const WCHAR *parent, const WCHAR *name);
/* Deletes everything in the staging directory (start-up recovery, DESIGN 2.4.5) and leaves the directory */
DWORD appx_staging_clean(const struct appx_env *env);

#endif
