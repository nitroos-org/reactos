/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows side of the engine: HTTP(S) transport with an ordered mirror list, the download cache, and the
 *              view of the installed system (file hashes, boot-start drivers)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef NU_WIN_H
#define NU_WIN_H

#include <windef.h>
#include <winbase.h>
#include "nu_core.h"

/* ---- transport ---- */
typedef struct nu_net nu_net;

/* mirrors: base URLs in order of preference. A url the policy refuses (plain http without the root's permission, credentials,
 * other schemes) is never contacted. timeout_ms bounds every connect and receive; every transfer also has an overall deadline. */
nu_net *nu_net_new(const char *const *mirrors, size_t nmirrors, int allow_http, DWORD timeout_ms);
void nu_net_free(nu_net *n);

/* one mirror: NU_OK, NU_E_TOO_BIG, or NU_E_MISSING. *transport_failed is set when the mirror failed (connect, timeout, any 3xx or
 * other HTTP status, no redirect is followed) and is clear for a plain 404/410 "not there". */
int nu_net_fetch_from(nu_net *n, size_t mirror, const char *rel, size_t maxlen, uint8_t **data, size_t *len, int *transport_failed);

/* nu_source callback over all mirrors in order (the first that has the file wins). ctx = nu_net*. */
int nu_net_fetch(void *ctx, const char *rel, size_t maxlen, uint8_t **data, size_t *len);

/* Verify the metadata chain against each mirror in turn; the first mirror whose metadata verifies is used. If none does, the
 * result is the first failure that is not a plain "not there"; log (may be NULL) receives one line per mirror. */
int nu_net_check(nu_net *n, const uint8_t *pinned_root, size_t pinned_len, const nu_state *st, const char *channel, int64_t now,
                 nu_verified *out, size_t *used_mirror, char *log, size_t logcap);

/* ---- download cache ---- */
/* Downloads the blob of f into cache\blobs\<blob_sha256> (size and hash verified before the file gets its final name),
 * trying the mirrors in order; a mirror that serves a wrong size or hash is skipped. A blob already in the cache that
 * verifies is not downloaded again. NU_OK or the code of the last failure. */
int nu_cache_fetch_blob(nu_net *n, const nu_file *f, const WCHAR *cache_dir, char *log, size_t logcap);
/* Full check of a cached blob (blob hash, bounded inflate, file size and hash). */
int nu_cache_verify_blob(const nu_file *f, const WCHAR *cache_dir);

/* ---- installed system ---- */
typedef struct nu_sysview nu_sysview;
nu_sysview *nu_sysview_open(const WCHAR *system_dir);   /* NULL: system_dir of this machine */
void nu_sysview_close(nu_sysview *v);
const nu_host *nu_sysview_host(nu_sysview *v);
/* the boot-start (Start 0 or 1) driver images found in the registry, lower case, relative to the system directory; (size_t)-1 and
 * *list = NULL when the list could not be read completely (the host callbacks then answer "cannot decide", see nu_host) */
size_t nu_sysview_boot_list(nu_sysview *v, const char *const **list);

#ifdef NU_TEST_HOOKS
/* TEST HOOK: read the service list from this HKLM subkey instead of the real Services key. Exists only in nitroupd_win32_test. */
void nu_sysview_test_services_key(nu_sysview *v, const char *hklm_subkey);
#endif

#endif
