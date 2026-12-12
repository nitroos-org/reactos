/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Stage and Add: a verified package, from the worker's records to its package directory, its record and
 *              (Add) the caller's registration (DESIGN 2.2 steps 6-8, 2.4)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The functions here are what the service's staging pipeline calls once the package file is copied and verified
 * (signature, signer rule, policy): appx_add_table from its table step (the worker's manifest summary and file table,
 * already checked by the records reader), appx_add_file_begin / appx_add_data / appx_add_file_end for the bytes, then
 * appx_add_finish when the reader has returned. The journal entry of the operation is written (and flushed) when the
 * package's full name is known and before the first thing is made; its steps are the ones appx_recover understands:
 *    1 begun (staging may hold the writer's directory)     2 renaming into the root     3 the package record is committed
 * An Add goes on to register the caller, inside the same journal entry; if that fails, and nobody else uses the package,
 * the package this operation staged is removed again. The signer, the digest and the policy are the caller's: this code
 * takes the digest and the signer's thumbprint and subject as given.
 */

#include <windows.h>
#include <winerror.h>
#include <wincrypt.h>
#include <stdio.h>
#include "appxcore.h"
#include "appxdeploy.h"
#include "appxint.h"
#include "appxpkg.h"
#include "appxsvc_s.h"

#define MAX_FULL_NAME   200

/* ---- the names ---- */

/* The publisher id of a package family: SHA-256 over the UTF-16 publisher string, the first 8 bytes as 13 groups of 5 bits
 * (the last padded with a zero bit) in the alphabet 0-9 and a-z without i, l, o and u (Crockford) (measured: ten PackageFamilyNameFromId
 * vectors of the oracle reproduce, row P23). OUT: 13 letters and a NUL. */
DWORD appx_publisher_id(const WCHAR *publisher, WCHAR out[14])
{
    static const WCHAR alphabet[] = L"0123456789abcdefghjkmnpqrstvwxyz";
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    BYTE digest[32];
    DWORD size = sizeof(digest), error = ERROR_SUCCESS, i;
    ULONGLONG v = 0;

    if (!publisher) return ERROR_INVALID_PARAMETER;
    if (!CryptAcquireContextW(&prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) return GetLastError();
    if (!CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) error = GetLastError();
    if (!error && !CryptHashData(hash, (const BYTE *)publisher, (DWORD)(wcslen(publisher) * sizeof(WCHAR)), 0)) error = GetLastError();
    if (!error && (!CryptGetHashParam(hash, HP_HASHVAL, digest, &size, 0) || size != 32)) error = GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
    if (hash) CryptDestroyHash(hash);
    CryptReleaseContext(prov, 0);
    if (error) return error;
    for (i = 0; i < 8; i++) v = (v << 8) | digest[i];
    for (i = 0; i < 13; i++)
    {
        int shift = 64 - 5 * (int)(i + 1);

        out[i] = alphabet[shift >= 0 ? (DWORD)((v >> shift) & 31) : (DWORD)((v << -shift) & 31)];
    }
    out[13] = 0;
    return ERROR_SUCCESS;
}

/* <Name>_<a.b.c.d>_<arch>_<ResourceId>_<PublisherId> and <Name>_<PublisherId> from the manifest summary */
DWORD appx_package_names(const struct appxrec_package *pkg, WCHAR *full, DWORD full_units, WCHAR *family, DWORD family_units)
{
    static const WCHAR *const archs[] = { L"neutral", L"x86", L"x64" };
    WCHAR pubid[14];
    DWORD error;
    int n;

    if (!pkg || !pkg->name || !pkg->publisher || pkg->architecture >= _countof(archs)) return ERROR_INSTALL_INVALID_PACKAGE;
    error = appx_publisher_id(pkg->publisher, pubid);
    if (error) return error;
    n = _snwprintf(full, full_units, L"%ls_%u.%u.%u.%u_%ls_%ls_%ls", pkg->name, pkg->version[0], pkg->version[1], pkg->version[2],
                   pkg->version[3], archs[pkg->architecture], pkg->resource_id ? pkg->resource_id : L"", pubid);
    if (n < 0 || (DWORD)n >= full_units) return ERROR_INSTALL_INVALID_PACKAGE;
    n = _snwprintf(family, family_units, L"%ls_%ls", pkg->name, pubid);
    if (n < 0 || (DWORD)n >= family_units) return ERROR_INSTALL_INVALID_PACKAGE;
    /* the names become a directory and key names: the character rule once more (it also bounds the length) */
    if (!appx_valid_name(full) || !appx_valid_name(family)) return ERROR_INSTALL_INVALID_PACKAGE;
    return ERROR_SUCCESS;
}

/* ---- the operation ---- */

struct appx_add
{
    struct appx_env env;
    GUID op;
    struct appx_add_input input;
    WCHAR sid[200];
    BYTE *digest;
    WCHAR thumbprint[128], subject[1024];
    const struct appxrec_package *package;
    struct appxrec_package derived;     /* the summary made from the signed manifest, when appx_add_manifest was called */
    BOOL has_derived;
    ULONGLONG staged_bytes;     /* the sum of the file sizes of the table: the charge of a staged package */
    WCHAR full[MAX_FULL_NAME + 1], family[MAX_FULL_NAME + 1];
    struct appx_writer *writer;
    BOOL begun;                 /* the journal entry is written */
    BOOL reuse;                 /* the package is staged already with this digest: nothing is written */
    BOOL staged_here;           /* this operation made the directory and the record */
    BOOL finished;
};

DWORD appx_add_begin(const struct appx_env *env, const GUID *op, const struct appx_add_input *input, struct appx_add **out)
{
    struct appx_add *a;

    *out = NULL;
    if (!env || !op || !input || !appx_valid_sid(input->sid) || !input->digest || !input->digest_length || input->digest_length > 4096 ||
        !input->signer_thumbprint || !input->signer_subject || wcslen(input->signer_thumbprint) >= 128 || wcslen(input->signer_subject) >= 1024 ||
        (input->kind != APPXSVC_OP_ADD && input->kind != APPXSVC_OP_STAGE))
        return ERROR_INVALID_PARAMETER;
    a = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*a));
    if (!a) return ERROR_OUTOFMEMORY;
    a->digest = HeapAlloc(GetProcessHeap(), 0, input->digest_length);
    if (!a->digest) { HeapFree(GetProcessHeap(), 0, a); return ERROR_OUTOFMEMORY; }
    memcpy(a->digest, input->digest, input->digest_length);
    a->env = *env;
    a->op = *op;
    a->input = *input;
    a->input.digest = a->digest;
    wcscpy(a->sid, input->sid);
    a->input.sid = a->sid;
    wcscpy(a->thumbprint, input->signer_thumbprint);
    wcscpy(a->subject, input->signer_subject);
    a->input.signer_thumbprint = a->thumbprint;
    a->input.signer_subject = a->subject;
    *out = a;
    return ERROR_SUCCESS;
}

static void free_add(struct appx_add *a)
{
    if (a->writer) appx_writer_abort(a->writer);
    if (a->has_derived) appxrec_free_package(&a->derived);
    HeapFree(GetProcessHeap(), 0, a->digest);
    HeapFree(GetProcessHeap(), 0, a);
}

/* ends an operation that did not finish: what it made is deleted, the journal entry too */
void appx_add_abort(struct appx_add *a)
{
    if (!a) return;
    if (a->begun && !a->finished) appx_journal_end(a->env.store, &a->op);
    free_add(a);
}

/* The worker's word never decides what runs as SYSTEM: the service parsed the signed manifest itself (the pipeline tied the bytes the
 * writer gets to the signature, and WinVerifyTrust succeeded on the service's deny-write copy before this operation began), and a
 * worker summary that differs from it in any field is refused. */
DWORD appx_add_manifest(struct appx_add *a, const struct appxpkg_manifest *manifest, const struct appxrec_package *package)
{
    if (a->has_derived || a->package) return ERROR_INVALID_PARAMETER;
    if (appx_package_from_manifest(manifest, &a->derived)) return ERROR_INSTALL_INVALID_PACKAGE;
    if (!appx_package_same(package, &a->derived))
    {
        appxrec_free_package(&a->derived);
        return ERROR_INSTALL_INVALID_PACKAGE;
    }
    a->has_derived = TRUE;
    return ERROR_SUCCESS;
}

BOOL appx_add_table(void *context, const struct appxrec_package *package, const struct appxrec_table *table, DWORD *error_code)
{
    struct appx_add *a = context;
    DWORD error, state;
    ULONGLONG version;
    BOOL same;

    *error_code = ERROR_INSTALL_FAILED;
    if (a->package) return FALSE;                       /* one table per operation */
    if (a->has_derived)
    {
        /* from here on the package is the one made from the signed manifest (the compare is repeated: this is the one place that matters) */
        if (!appx_package_same(package, &a->derived)) { *error_code = ERROR_INSTALL_INVALID_PACKAGE; return FALSE; }
        package = &a->derived;
    }
    /* a service, firewall rules or the service capabilities: only an elevated administrator's install, before anything is
     * written (measured S1/S3: 0x80073D19). The flag is the caller's, from the queue; nothing of the package sets it. */
    if (package->needs_elevation && !a->input.caller_administrator)
    {
        *error_code = APPX_E_ELEVATION_REQUIRED;
        return FALSE;
    }
    /* services, rules and the service capabilities rest on the signed manifest the service parsed itself: when it could not be read, a
     * package that has any of them is refused (a package larger than 1 MB with a service or firewall rules is not installed) */
    if (!a->has_derived)
    {
        DWORD k;

        if (package->capability_set & (APPXPKG_CAP_LOCAL_SYSTEM_SERVICES | APPXPKG_CAP_PACKAGED_SERVICES))
        {
            *error_code = ERROR_INSTALL_INVALID_PACKAGE;
            return FALSE;
        }
        for (k = 0; k < package->extension_count; k++)
            if (package->extensions[k].kind == APPXPKG_EXTENSION_SERVICE || package->extensions[k].kind == APPXPKG_EXTENSION_FIREWALL_RULE)
            {
                *error_code = ERROR_INSTALL_INVALID_PACKAGE;
                return FALSE;
            }
    }
    error = appx_package_names(package, a->full, _countof(a->full), a->family, _countof(a->family));
    if (error) { *error_code = ERROR_INSTALL_INVALID_PACKAGE; return FALSE; }
    version = ((ULONGLONG)package->version[0] << 48) | ((ULONGLONG)package->version[1] << 32) | ((ULONGLONG)package->version[2] << 16) | package->version[3];
    /* the same full name: the same bytes of the signed package are reused, others are refused (DESIGN 2.4) */
    error = appx_pkg_query(&a->env, a->full, &state, NULL, NULL, 0);
    if (error == ERROR_SUCCESS)
    {
        if (state != APPX_PKG_STAGED) { *error_code = ERROR_PACKAGES_IN_USE; return FALSE; }
        error = appx_pkg_same_digest(&a->env, a->full, a->input.digest, a->input.digest_length, &same);
        if (error) { *error_code = error; return FALSE; }
        if (!same) { *error_code = ERROR_PACKAGE_ALREADY_EXISTS; return FALSE; }
        a->reuse = TRUE;
    }
    else if (error != ERROR_FILE_NOT_FOUND) { *error_code = error; return FALSE; }
    else
    {
        error = appx_pkg_check_family(&a->env, a->family, version, a->full);
        if (error) { *error_code = error; return FALSE; }
        /* a service name that exists on the system fails the install, before anything is written */
        error = appx_extras_precheck(&a->env, package);
        if (error) { *error_code = error; return FALSE; }
        /* a standard user keeps a bounded number of staged packages that nobody registered; an elevated administrator is not bounded. After the
         * elevation refusal (the more specific reason first) and before the journal (a refusal writes nothing) */
        if (a->input.kind == APPXSVC_OP_STAGE && !a->input.caller_administrator)
        {
            error = appx_quota_check(&a->env, a->sid, table->total);
            if (error) { *error_code = error; return FALSE; }
        }
    }
    a->staged_bytes = table->total;
    a->package = package;
    error = appx_journal_begin(a->env.store, &a->op, a->input.kind, a->full, a->sid);
    if (error) { *error_code = error; return FALSE; }
    a->begun = TRUE;
    error = appx_hook(&a->env, "add-journal-begun");
    if (error) { *error_code = error; return FALSE; }
    if (!a->reuse)
    {
        error = appx_writer_begin(&a->env, &a->op, a->full, table, &a->writer);
        if (error) { *error_code = error; return FALSE; }
    }
    return TRUE;
}

BOOL appx_add_file_begin(void *context, DWORD index, DWORD *error_code)
{
    struct appx_add *a = context;

    return a->reuse ? TRUE : appx_writer_file_begin(a->writer, index, error_code);
}

BOOL appx_add_data(void *context, DWORD index, const BYTE *data, DWORD length, DWORD *error_code)
{
    struct appx_add *a = context;

    return a->reuse ? TRUE : appx_writer_data(a->writer, index, data, length, error_code);
}

BOOL appx_add_file_end(void *context, DWORD index, DWORD *error_code)
{
    struct appx_add *a = context;

    return a->reuse ? TRUE : appx_writer_file_end(a->writer, index, error_code);
}

const WCHAR *appx_add_full_name(const struct appx_add *a)
{
    return a->package ? a->full : NULL;
}

const WCHAR *appx_add_family_name(const struct appx_add *a)
{
    return a->package ? a->family : NULL;
}

/* the operation ends where a step hook said the service died: nothing is cleaned */
static DWORD add_crashed(struct appx_add *a, DWORD error)
{
    a->finished = TRUE;
    appx_writer_abandon(a->writer);
    a->writer = NULL;
    free_add(a);
    return error;
}

DWORD appx_add_finish(struct appx_add *a, DWORD reader_result)
{
    DWORD error = ERROR_SUCCESS, user_state;
    struct appx_pkg_commit_info info;

    if (reader_result == ERROR_PROCESS_ABORTED)
    {
        /* a "crash" of the step hook: nothing is cleaned */
        a->finished = TRUE;
        appx_writer_abandon(a->writer);
        a->writer = NULL;
        free_add(a);
        return reader_result;
    }
    if (reader_result != ERROR_SUCCESS || !a->package || !a->begun)
    {
        appx_add_abort(a);
        return reader_result ? reader_result : ERROR_INSTALL_FAILED;
    }
    if (!a->reuse)
    {
        error = appx_journal_step(a->env.store, &a->op, 2);
        if (!error) error = appx_hook(&a->env, "add-renaming");
        if (error == ERROR_PROCESS_ABORTED) return add_crashed(a, error);
        if (!error) error = appx_writer_commit(a->writer);
        if (error == ERROR_ALREADY_EXISTS) error = ERROR_PACKAGE_ALREADY_EXISTS;    /* a directory with that name that no record names */
        if (error) goto fail;
        a->staged_here = TRUE;
        error = appx_hook(&a->env, "add-renamed");
        if (error) return add_crashed(a, error);
        memset(&info, 0, sizeof(info));
        info.full_name = a->full;
        info.family_name = a->family;
        info.package = a->package;
        info.manifest_derived = a->has_derived;
        info.digest = a->input.digest;
        info.digest_length = a->input.digest_length;
        info.signer_thumbprint = a->input.signer_thumbprint;
        info.signer_subject = a->input.signer_subject;
        info.staged_by = a->sid;
        info.staged_bytes = a->staged_bytes;
        error = appx_pkg_commit(&a->env, &info);
        if (error) goto fail;
        error = appx_hook(&a->env, "add-record-committed");
        if (error) return add_crashed(a, error);
        /* the machine-wide parts of the package: its services and firewall rules (an elevated caller's only) */
        error = appx_extras_install(&a->env, a->full);
        if (error == ERROR_PROCESS_ABORTED) return add_crashed(a, error);
        if (error) goto fail;
        error = appx_hook(&a->env, "add-extras-installed");
        if (error) return add_crashed(a, error);
        error = appx_journal_step(a->env.store, &a->op, 3);
        if (error) goto fail;
    }
    else if (!a->has_derived)
    {
        /* a package staged before whose manifest the service could not read: a record with services or rules cannot be checked, so no add */
        if (appx_extras_present(&a->env, a->full)) { error = ERROR_INSTALL_INVALID_PACKAGE; goto fail; }
    }
    else
    {
        /* a package staged before: its record is brought to what the signed manifest gives, never trusted as it is */
        error = appx_extras_reconcile(&a->env, a->full, a->package, a->input.caller_administrator, &a->op);
        if (error == ERROR_PROCESS_ABORTED) return add_crashed(a, error);
        if (error) goto fail;
    }
    if (a->input.kind == APPXSVC_OP_ADD)
    {
        error = appx_user_get(&a->env, a->sid, a->full, &user_state, NULL, NULL);
        if (error == ERROR_FILE_NOT_FOUND || (!error && user_state != APPX_USER_REGISTERED && user_state != APPX_USER_PENDING_REG))
            error = appx_user_set(&a->env, a->sid, a->full, APPX_USER_PENDING_REG, NULL, 0);
        if (error == ERROR_PROCESS_ABORTED) return add_crashed(a, error);
        if (error) goto fail;
        error = appx_hook(&a->env, "add-registered");
        if (error) return add_crashed(a, error);
    }
    a->finished = TRUE;
    appx_journal_end(a->env.store, &a->op);
    /* after the journal end: the start of a service never holds an unfinished operation */
    if (a->input.kind == APPXSVC_OP_ADD) appx_extras_start(&a->env, a->full);
    free_add(a);
    return ERROR_SUCCESS;

fail:
    /* what this operation staged goes again unless somebody else has the package */
    if (a->staged_here)
    {
        BOOL in_use = FALSE;

        if (appx_pkg_in_use(&a->env, a->full, a->family, &in_use) == ERROR_SUCCESS && !in_use)
        {
            if (appx_pkg_query(&a->env, a->full, NULL, NULL, NULL, 0) == ERROR_SUCCESS) appx_pkg_remove_files(&a->env, a->full);
            else appx_delete_tree(a->env.root, a->full);
        }
    }
    appx_add_abort(a);
    return error;
}
