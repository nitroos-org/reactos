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
#include "nu_txn.h"

/* ---- transport ---- */
typedef struct nu_net nu_net;

/* mirrors: base URLs in order of preference. A url the policy refuses (plain http without the root's permission, credentials,
 * other schemes) is never contacted. timeout_ms bounds every connect and receive; every transfer also has an overall deadline. */
nu_net *nu_net_new(const char *const *mirrors, size_t nmirrors, int allow_http, DWORD timeout_ms);
void nu_net_free(nu_net *n);

/* one mirror: NU_OK, NU_E_TOO_BIG, NU_E_MISSING for a plain 404/410 "not there", or NU_E_UNREACHABLE when the mirror failed (connect,
 * timeout, any 3xx or other HTTP status, no redirect is followed); *transport_failed is set in the last case. */
int nu_net_fetch_from(nu_net *n, size_t mirror, const char *rel, size_t maxlen, uint8_t **data, size_t *len, int *transport_failed);

#ifdef NU_TEST_HOOKS
int nu_net_test_proxy(nu_net *n, const char *proxy);    /* "host:port": use this proxy instead of the account's */
#endif

/* Verify the metadata chain against each mirror in turn; the first mirror whose metadata verifies is used. If none does, the
 * result is the first failure that is not a plain "not there" (one that did not
 * verify before one that did not answer); log (may be NULL) receives one line per mirror. */
int nu_net_check(nu_net *n, const uint8_t *pinned_root, size_t pinned_len, const nu_state *st, const char *channel, int64_t now,
                 nu_verified *out, size_t *used_mirror, char *log, size_t logcap);

/* The persisted root chain (see nu_rootcache in nu_core.h): set before nu_net_check; the walk asks it only for what the mirror does not have. After a
 * successful check nu_net_rootchain is what the walk read below root/ (to be saved), and *used_cache says that the walk could not do without the
 * persisted chain. */
void nu_net_set_rootcache(nu_net *n, const nu_rootcache *c);
const nu_rootcache *nu_net_rootchain(const nu_net *n, int *used_cache);

/* ---- download cache ---- */
/* The cache is a directory of the file system backend (nu_fs), below the system directory for the installed engine: the backend creates every
 * file in it exclusively with the protected system/administrators list, opens nothing through a reparse point, and answers whether only
 * administrators can write in the directory. A cache directory that others can write in is refused (NU_E_DIR_REFUSED) and nothing is read from
 * it or written to it. cache_rel is the directory ("" = the root of the backend). */
#define NU_CACHE_REL "system32/nitro/cache"

/* Downloads the blob of f into <cache>/blobs/<blob_sha256> (size and hash verified before the file gets its final name),
 * trying the mirrors in order; a mirror that serves a wrong size or hash is skipped. A blob already in the cache that
 * verifies is not downloaded again. NU_OK or the code of the last failure. */
int nu_cache_fetch_blob(nu_net *n, const nu_file *f, nu_fs *fs, const char *cache_rel, char *log, size_t logcap);
/* Reads the cached blob into memory and verifies THAT copy (blob hash, bounded inflate, file size and hash): what the caller then uses is exactly
 * what was verified, not a file that can change after the check. The data is malloc'ed. */
int nu_cache_read_blob(const nu_file *f, nu_fs *fs, const char *cache_rel, uint8_t **data, size_t *len);
/* Full check of a cached blob (the same as reading it and discarding the bytes). */
int nu_cache_verify_blob(const nu_file *f, nu_fs *fs, const char *cache_rel);

/* used by the transport to place a blob */
int nu_cache_path(char *out, size_t cap, const char *cache_rel, const char *what, const nu_file *f, const char *suffix);
int nu_cache_prepare(nu_fs *fs, const char *cache_rel);

/* ---- installed system ---- */
typedef struct nu_sysview nu_sysview;
nu_sysview *nu_sysview_open(const WCHAR *system_dir);   /* NULL: system_dir of this machine */
void nu_sysview_close(nu_sysview *v);
const nu_host *nu_sysview_host(nu_sysview *v);
/* the boot-start (Start 0 or 1) driver images found in the registry, lower case, relative to the system directory; (size_t)-1 and
 * *list = NULL when the list could not be read completely (the host callbacks then answer "cannot decide", see nu_host) */
size_t nu_sysview_boot_list(nu_sysview *v, const char *const **list);
/* The host's is_boot_critical also answers 1 for the file of every loaded kernel image; the list is read at the first question. This forgets it,
 * so that the next question reads it again. */
void nu_sysview_refresh(nu_sysview *v);

#ifdef NU_TEST_HOOKS
/* TEST HOOK: read the service list from this HKLM subkey instead of the real Services key. Exists only in nitroupd_win32_test. */
void nu_sysview_test_services_key(nu_sysview *v, const char *hklm_subkey);
#endif

#endif
