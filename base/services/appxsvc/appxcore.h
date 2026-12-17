/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service's own state: who is calling, the queue of operations, the store and its journal
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef APPXCORE_H
#define APPXCORE_H

#include <rpc.h>
#include <rpcndr.h>

/* ---- the caller ---- */

struct appx_caller
{
    HANDLE token;               /* an identification-level copy of the caller token, TOKEN_QUERY only: for questions, never to act as the caller */
    PSID user;                  /* its user (a copy) */
    BOOL administrator;         /* an elevated administrator: BUILTIN\Administrators is enabled in the token */
    BOOL admin_account;         /* BUILTIN\Administrators is in the token, enabled or not (a limited administrator too):
                                 * Windows gives these callers the specific error codes and the others a generic one */
};

/* Classifies the caller whose token is TOKEN (a primary or an impersonation token of that caller). ERROR_ACCESS_DENIED for
 * an anonymous caller, one that only identifies itself, a restricted token, a token of an app container. */
DWORD appx_caller_from_token(HANDLE token, struct appx_caller *caller);
/* The caller of the RPC call of BINDING: impersonates it, takes the thread's token, reverts. */
DWORD appx_caller_from_rpc(RPC_BINDING_HANDLE binding, struct appx_caller *caller);
void appx_caller_free(struct appx_caller *caller);
/* Operations that change what other users get need an elevated administrator (DESIGN 2.3.2) */
BOOL appx_caller_may(const struct appx_caller *caller, DWORD kind);

/* ---- the queue ---- */

#define APPX_MAX_PENDING_PER_USER   4       /* one running and three queued */
#define APPX_MAX_PENDING_GLOBAL     32      /* pending operations of all users together: the users take turns but cannot fill the queue */
#define APPX_MAX_WAITS_PER_USER     8       /* calls of one user waiting at once (each holds an RPC thread for up to a minute) */
#define APPX_MAX_KEPT_PER_USER      16      /* ended operations whose result is kept; the oldest goes first */
#define APPX_RESULT_KEEP_MS         (10 * 60 * 1000)

struct appx_operation;
/* Runs one operation to its end; returns ERROR_SUCCESS or an error (ERROR_INSTALL_CANCEL: the operation was cancelled);
 * *EXTENDED receives the underlying code. It reports progress through appx_operation_progress and looks at
 * appx_operation_canceled between steps. */
typedef DWORD (*appx_runner)(struct appx_operation *operation, DWORD *extended);

struct appx_status
{
    DWORD state, percent, error, extended;
};

const GUID *appx_operation_id(const struct appx_operation *operation);
DWORD appx_operation_kind(const struct appx_operation *operation);
DWORD appx_operation_options(const struct appx_operation *operation);
const WCHAR *appx_operation_target(const struct appx_operation *operation);
const struct appx_caller *appx_operation_caller(const struct appx_operation *operation);
void appx_operation_progress(struct appx_operation *operation, DWORD percent);
BOOL appx_operation_canceled(const struct appx_operation *operation);

DWORD appx_queue_start(appx_runner runner);
/* Stops taking calls: queued operations end canceled, the running one is asked to stop, every Wait returns at once and
 * later calls get ERROR_SERVICE_NOT_ACTIVE. Nothing is freed; the service then waits for its RPC calls to end. */
void appx_queue_quiesce(void);
/* appx_queue_quiesce, then waits for the runner and frees everything */
void appx_queue_stop(void);
/* the number of operations of the caller's user that the queue holds, running, queued or ended (the tests ask) */
DWORD appx_queue_held(const struct appx_caller *caller);
/* queues an operation; the queue keeps a copy of CALLER and TARGET */
DWORD appx_queue_begin(const struct appx_caller *caller, DWORD kind, DWORD options, const WCHAR *target, GUID *id,
                       DWORD *extended);
DWORD appx_queue_wait(const struct appx_caller *caller, const GUID *id, DWORD timeout_ms, struct appx_status *status);
DWORD appx_queue_cancel(const struct appx_caller *caller, const GUID *id);
/* the number of operations that are queued or running (the idle timer of the service asks) */
DWORD appx_queue_pending(void);
/* runs FN(CONTEXT) under the lock the operations run under (waits for the running one); ERROR_SERVICE_NOT_ACTIVE when the queue
 * is not started or stops */
DWORD appx_queue_exclusive(DWORD (*fn)(void *context), void *context);

/* ---- the store ---- */

#define APPX_STORE_VERSION          1
#define APPX_STORE_ROOT             L"SOFTWARE\\ReactOS\\Nitro\\Appx"

/* Creates the store (HKLM\SOFTWARE\ReactOS\Nitro\Appx and its subkeys) with its security, and sets the DACL of what
 * exists: SYSTEM full, administrators read, users read on Packages and Provisioned. ERROR_PACKAGE_REPOSITORY_CORRUPTED
 * (15614) when the store has a version this service does not know: nothing is changed then. ROOT: another key below
 * HKLM to build the store in (the tests); NULL: APPX_STORE_ROOT. */
DWORD appx_store_open(const WCHAR *root);

/* The journal: an entry is written (and flushed) before an operation's first effect and deleted after its last. */
DWORD appx_journal_begin(const WCHAR *root, const GUID *id, DWORD kind, const WCHAR *target, const WCHAR *user_sid);
DWORD appx_journal_step(const WCHAR *root, const GUID *id, DWORD step);
DWORD appx_journal_end(const WCHAR *root, const GUID *id);
/* Calls HANDLER once for every journal entry that is still there (an operation that did not end), then deletes the entry
 * if HANDLER returns TRUE. TARGET and USER_SID are whole ("" when missing). KIND is 0 for an entry a crash cut before it
 * was complete (a value missing): nothing of that operation was done, as the entry is flushed before the first effect. */
typedef BOOL (*appx_journal_handler)(void *context, const GUID *id, DWORD kind, DWORD step, const WCHAR *target,
                                     const WCHAR *user_sid);
DWORD appx_journal_recover(const WCHAR *root, appx_journal_handler handler, void *context);

#endif
