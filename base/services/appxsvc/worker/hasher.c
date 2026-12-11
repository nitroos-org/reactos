/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The block hashes of the package worker, without the CryptoAPI
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The CryptoAPI provider needs crypt32, which needs user32, which cannot start in a process whose token is restricted
 * as the worker's is. SymCrypt is a static library: no provider, no registry, no window system.
 */

#include <windows.h>
#include <wincrypt.h>
#include <string.h>
#include <symcrypt.h>
#include "appxpkg.h"

SYMCRYPT_ENVIRONMENT_DEFS( WindowsUsermodeWin8_1nLater );

struct state
{
    ALG_ID alg;
    union
    {
        SYMCRYPT_SHA256_STATE s256;
        SYMCRYPT_SHA384_STATE s384;
        SYMCRYPT_SHA512_STATE s512;
    } u;
};

static volatile LONG g_initialized;

BOOL appxpkg_hasher_start(struct hasher *h, ALG_ID alg)
{
    struct state *s;

    h->prov = 0;
    h->hash = 0;
    if (alg != CALG_SHA_256 && alg != CALG_SHA_384 && alg != CALG_SHA_512)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!g_initialized)
    {
        SymCryptInit();
        g_initialized = 1;
    }
    s = HeapAlloc(GetProcessHeap(), 0, sizeof(*s));
    if (!s) return FALSE;
    s->alg = alg;
    if (alg == CALG_SHA_256) SymCryptSha256Init(&s->u.s256);
    else if (alg == CALG_SHA_384) SymCryptSha384Init(&s->u.s384);
    else SymCryptSha512Init(&s->u.s512);
    h->hash = (HCRYPTHASH)(ULONG_PTR)s;
    return TRUE;
}

BOOL appxpkg_hasher_add(struct hasher *h, const BYTE *data, DWORD len)
{
    struct state *s = (struct state *)(ULONG_PTR)h->hash;

    if (!len) return TRUE;
    if (s->alg == CALG_SHA_256) SymCryptSha256Append(&s->u.s256, data, len);
    else if (s->alg == CALG_SHA_384) SymCryptSha384Append(&s->u.s384, data, len);
    else SymCryptSha512Append(&s->u.s512, data, len);
    return TRUE;
}

BOOL appxpkg_hasher_finish(struct hasher *h, BYTE *out, DWORD len)
{
    struct state *s = (struct state *)(ULONG_PTR)h->hash;
    BYTE hash[SYMCRYPT_SHA512_RESULT_SIZE];
    DWORD size = s->alg == CALG_SHA_256 ? SYMCRYPT_SHA256_RESULT_SIZE : s->alg == CALG_SHA_384 ? SYMCRYPT_SHA384_RESULT_SIZE :
                 SYMCRYPT_SHA512_RESULT_SIZE;

    if (s->alg == CALG_SHA_256) SymCryptSha256Result(&s->u.s256, hash);
    else if (s->alg == CALG_SHA_384) SymCryptSha384Result(&s->u.s384, hash);
    else SymCryptSha512Result(&s->u.s512, hash);
    HeapFree(GetProcessHeap(), 0, s);
    h->hash = 0;
    if (size != len) return FALSE;
    memcpy(out, hash, len);
    return TRUE;
}

void appxpkg_hasher_abort(struct hasher *h)
{
    if (h->hash) HeapFree(GetProcessHeap(), 0, (PVOID)(ULONG_PTR)h->hash);
    h->hash = 0;
}
