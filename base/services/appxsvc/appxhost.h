/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service's side of the package worker: its token, job and pipe, and the reading of its records
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef APPXHOST_H
#define APPXHOST_H

#include "appxproto.h"

/* What the worker says about the package, after the service has checked it. Every string is NUL-terminated UTF-16
 * and at most APPXW_MAX_STRING units; every path has passed appxpkg_check_path. All of it belongs to the reader
 * and lives until appxrec_free_package. */
struct appxrec_application
{
    WCHAR *id, *executable, *display_name;
    DWORD file;                 /* index of the executable in the table; always a payload file */
    DWORD kind;                 /* APPXPKG_APP_*: a UWP application is kept without a launch record */
    BOOL unlisted;              /* VisualElements AppListEntry="none": no Start menu link, not in the applications folder */
};

struct appxrec_extension
{
    DWORD application, kind;    /* APPXPKG_EXTENSION_* */
    WCHAR *category, *name, *value;
    DWORD flags;                /* APPXPKG_SVC_* / APPXPKG_FW_* / APPXPKG_EXT_ENABLED; checked for the kind */
    DWORD port_min, port_max;   /* a firewall rule: the local ports; 0 and 0 otherwise */
    DWORD remote_min, remote_max;   /* a firewall rule: the remote ports; 0 and 0 otherwise */
};

struct appxrec_package
{
    WCHAR *name, *publisher, *resource_id, *display_name, *publisher_display_name, *logo;
    WORD version[4], min_version[4];
    DWORD architecture, full_trust_capability, capabilities;
    DWORD capability_set;       /* APPXPKG_CAP_*, only the known bits */
    BOOL needs_elevation;       /* worked out by the service from the extensions and the capability set, never sent */
    struct appxrec_application *applications;
    DWORD application_count;
    struct appxrec_extension *extensions;
    DWORD extension_count;
};

struct appxrec_file
{
    DWORD kind;                 /* APPXW_KIND_* */
    ULONGLONG size;
    WCHAR *path;
    DWORD path_len;
};

struct appxrec_table
{
    struct appxrec_file *files;
    DWORD count;
    ULONGLONG total;            /* the sum of the sizes */
};

/* The service's answers to what it reads. A FALSE return stops the operation: the reader then returns
 * *ERROR_CODE (default ERROR_INSTALL_FAILED), and the worker is killed by the caller. */
struct appxhost_sink
{
    /* the manifest summary and the file table, checked; the table is complete and the package is not yet written */
    BOOL (*table)(void *context, const struct appxrec_package *package, const struct appxrec_table *table,
                  DWORD *error_code);
    BOOL (*file_begin)(void *context, DWORD index, DWORD *error_code);
    BOOL (*data)(void *context, DWORD index, const BYTE *data, DWORD length, DWORD *error_code);
    BOOL (*file_end)(void *context, DWORD index, DWORD *error_code);
};

/* How the reader gets bytes: exactly LENGTH of them, or FALSE with *ERROR_CODE (ERROR_TIMEOUT, ERROR_BROKEN_PIPE) */
struct appxrec_io
{
    BOOL (*read)(void *context, void *buffer, DWORD length, DWORD *error_code);
    void *context;
};

/* Reads the records of one worker run (all of them, to DONE) and gives what is checked to SINK. Returns ERROR_SUCCESS
 * when the worker reported success and everything it sent was in order; else the class of the failure:
 * ERROR_INSTALL_INVALID_PACKAGE (the worker refused the package: *EXTENDED the reader's code), ERROR_INSTALL_FAILED
 * (a malformed, oversized, out-of-order or truncated record, a name that fails the rules again, data beyond the
 * table's size; or the sink's answer), ERROR_TIMEOUT (the io timed out), or the io's error. PACKAGE and TABLE are
 * the reader's own copies, valid until appxrec_free. */
struct appxrec_state;
struct appxpkg_manifest;
/* ---- the service's own summary of the signed manifest ----
 *
 * The manifest the service parses itself (manifesttie.c) gives the same summary the worker sends. appx_package_from_manifest builds it in the
 * records' form and with the checks the reader applies to the worker's (ERROR_INSTALL_INVALID_PACKAGE when the manifest fails them; the
 * Executable of an application is the file of the manifest's table whose ENTRY is its index in the worker's table). appx_package_same compares
 * two summaries in every field. appx_package_matches_manifest is both. What reaches SYSTEM is recorded from the derived summary, never from
 * the worker's. */
DWORD appx_package_from_manifest(const struct appxpkg_manifest *manifest, struct appxrec_package *package);
BOOL appx_package_same(const struct appxrec_package *a, const struct appxrec_package *b);
BOOL appx_package_matches_manifest(const struct appxrec_package *package, const struct appxpkg_manifest *manifest);
void appxrec_free_package(struct appxrec_package *package);
DWORD appxrec_run(const struct appxrec_io *io, const struct appxhost_sink *sink, void *context, DWORD *extended,
                  struct appxrec_state **state);
const struct appxrec_package *appxrec_get_package(const struct appxrec_state *state);
const struct appxrec_table *appxrec_get_table(const struct appxrec_state *state);
void appxrec_free(struct appxrec_state *state);

/* ---- the worker process ---- */

struct appxhost_options
{
    const WCHAR *worker;        /* the program to start (the service's: system32\appxwork.exe) */
    DWORD idle_ms;              /* no record for this long: the worker is killed (120000) */
    DWORD total_ms;             /* the whole run (2 h) */
    SIZE_T memory_limit;        /* of the worker process (512 MB) */
};

#define APPXHOST_IDLE_MS        120000
#define APPXHOST_TOTAL_MS       (2 * 60 * 60 * 1000)
#define APPXHOST_MEMORY_LIMIT   ((SIZE_T)512 * 1024 * 1024)

/* A primary token for the worker made from SOURCE, a token of the user the package is installed for (the service
 * passes a copy of the caller's; a process may pass its own, which needs no privilege): every group and the user
 * deny-only except Everyone and Users, restricting SIDs Everyone, Users and RESTRICTED, no privileges, low
 * integrity. The worker can then open nothing but what it is given. */
BOOL appxhost_make_token(HANDLE source, HANDLE *worker_token);
/* FALSE for a token with the Administrators group enabled or with SYSTEM as its user */
BOOL appxhost_token_is_safe(HANDLE worker_token);

/* Starts the worker on WORKER_TOKEN with the handle PACKAGE (a read handle of the copy, which the caller keeps
 * deny-write) and a pipe, in a job that allows one process and OPTIONS->memory_limit, and reads its records into SINK.
 * The worker is dead when this returns. Returns what appxrec_run returns, or the error of starting it. */
DWORD appxhost_run(HANDLE worker_token, HANDLE package, const struct appxhost_options *options,
                   const struct appxhost_sink *sink, void *context, DWORD *extended, struct appxrec_state **state);

#endif
