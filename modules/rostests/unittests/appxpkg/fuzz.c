/*
 * PROJECT:     NitroOS unit tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A fuzz loop over the package reader (sdk/lib/appxpkg): own mutator, bounded time and memory per case
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Not a post-land row: named on the command line ("appxpkg_unittest fuzz") it runs 100,000 cases, in a run of every
 * test 1,000 (APPXPKG_FUZZ_CASES and APPXPKG_FUZZ_SEED override both). Each case
 * mutates one of four packages built here (stored, deflated, zip64 end records, zip64 entries) and gives the result to
 * everything a deployment reads (open with small caller limits, every part, file table, manifest). A case passes when
 * the process survives it, it takes at most 2 seconds, no part gives more bytes than its limit, and the process's
 * private memory stays under a fixed bound; after the loop the memory must be back near where it started (no leak).
 */

#include <apitest.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <wincrypt.h>
#include <psapi.h>
#include "appxpkg.h"
#include "container.h"

#define ARRAY(a) (sizeof(a) / sizeof((a)[0]))

static ULONGLONG rng_state;

static DWORD rnd(void)
{
    /* xorshift64* */
    rng_state ^= rng_state >> 12;
    rng_state ^= rng_state << 25;
    rng_state ^= rng_state >> 27;
    return (DWORD)((rng_state * 2685821657736338717ULL) >> 32);
}

static DWORD below(DWORD n)
{
    return n ? rnd() % n : 0;
}

static SIZE_T private_bytes(void)
{
    PROCESS_MEMORY_COUNTERS_EX pmc;

    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc))) return 0;
    return pmc.PrivateUsage;
}

struct seed
{
    struct container cp;
};

/* a place where a header field is: the start of a record plus a few bytes, or anywhere */
static DWORD field_at(const struct container *cp, DWORD size)
{
    DWORD base;

    switch (below(6))
    {
    case 0: base = cp->local[below(cp->count)]; break;
    case 1: base = cp->dirent[below(cp->count)]; break;
    case 2: base = cp->end; break;
    case 3: base = cp->end64 ? cp->end64 : cp->end; break;
    case 4: base = cp->locator ? cp->locator : cp->end; break;
    default: return below(size);
    }
    return base + below(56);
}

static const ULONGLONG boundary[] =
{
    0, 1, 2, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xfffe, 0xffff, 0x10000, 0x7fffffff, 0x80000000, 0xfffffffe,
    0xffffffff, 0x100000000ULL, 0x7fffffffffffffffULL, 0x8000000000000000ULL, 0xffffffffffffffffULL,
    (ULONGLONG)1 << 40, ((ULONGLONG)1 << 40) + 1, 1000000, 65536, 65535
};

/* one mutation of BUF (its size *SIZE, room CAP) */
static void mutate(BYTE *buf, DWORD *size, DWORD cap, const struct container *cp)
{
    DWORD n = *size, at, len, i;

    switch (below(9))
    {
    case 0: /* a bit */
        if (n) buf[below(n)] ^= (BYTE)(1 << below(8));
        break;
    case 1: /* a byte */
        if (n) buf[below(n)] = (BYTE)rnd();
        break;
    case 2: /* a boundary value in a header field, 2, 4 or 8 bytes */
    {
        ULONGLONG v = boundary[below(ARRAY(boundary))];
        DWORD w = 2u << below(3);

        if (below(4) == 0) v = n + (LONG)below(9) - 4;   /* near the file's size */
        at = field_at(cp, n);
        if (at + w > n) break;
        for (i = 0; i < w; i++) buf[at + i] = (BYTE)(v >> (8 * i));
        break;
    }
    case 3: /* truncated */
        if (n) *size = below(n);
        break;
    case 4: /* bytes appended */
        len = below(64);
        if (n + len > cap) len = cap - n;
        for (i = 0; i < len; i++) buf[n + i] = (BYTE)rnd();
        *size = n + len;
        break;
    case 5: /* a span removed */
        if (n < 2) break;
        at = below(n);
        len = below(min(n - at, 64)) + 1;
        memmove(buf + at, buf + at + len, n - at - len);
        *size = n - len;
        break;
    case 6: /* a span inserted */
        len = below(64) + 1;
        if (n + len > cap) break;
        at = below(n + 1);
        memmove(buf + at + len, buf + at, n - at);
        for (i = 0; i < len; i++) buf[at + i] = (BYTE)rnd();
        *size = n + len;
        break;
    case 7: /* a span copied over another (a record repeated) */
        if (n < 8) break;
        len = below(min(n, 128)) + 1;
        at = below(n - len + 1);
        i = below(n - len + 1);
        memmove(buf + i, buf + at, len);
        break;
    default: /* a run of one byte value */
        if (!n) break;
        at = below(n);
        len = below(min(n - at, 32)) + 1;
        memset(buf + at, below(2) ? 0xff : 0, len);
        break;
    }
}

START_TEST(fuzz)
{
    static const BYTE tool_exe[] = "MZ this is not a program";
    static BYTE big[70000];
    struct cpart parts[] =
    {
        { "app/Tool.exe", "app\\Tool.exe", tool_exe, sizeof(tool_exe) },
        { "Assets/Logo.png", "Assets\\Logo.png", (const BYTE *)"png", 3 },
        { "data/big.bin", "data\\big.bin", big, sizeof(big) },
    };
    struct seed seeds[4];
    struct appxpkg_limits limits;
    DWORD cases = 100000, i, s, slow = 0, max_ms = 0, opened = 0, taken = 0, over_count = 0, cap;
    ULONGLONG seed = 0x6e3166733321ULL;
    SIZE_T start_mem, peak_mem = 0, now_mem;
    char env[64];
    BYTE *buf;

    /* the whole loop only when asked for by name ("appxpkg_unittest fuzz"); a run of every test makes 1,000 cases */
    if (!strstr(GetCommandLineA(), "fuzz")) cases = 1000;
    if (GetEnvironmentVariableA("APPXPKG_FUZZ_CASES", env, sizeof(env)) && atoi(env) > 0) cases = atoi(env);
    if (GetEnvironmentVariableA("APPXPKG_FUZZ_SEED", env, sizeof(env))) seed = _strtoui64(env, NULL, 0);
    rng_state = seed ? seed : 1;
    for (i = 0; i < sizeof(big); i++) big[i] = (BYTE)(i * 7 + (i >> 9));

    /* the seeds: every one of them is taken whole before it is mutated */
    for (s = 0; s < ARRAY(seeds); s++)
    {
        struct cpart p[ARRAY(parts)];
        BOOL over;
        DWORD status;

        memcpy(p, parts, sizeof(p));
        if (s == 3) { p[0].zip64 = TRUE; p[2].deflate = TRUE; }
        if (s == 1) p[2].deflate = TRUE;
        if (!container_build(p, ARRAY(p), s == 1 ? CB_DEFLATE : s >= 2 ? CB_ZIP64_END : 0, &seeds[s].cp))
        {
            ok(0, "seed %lu: build failed\n", s);
            return;
        }
        status = container_read_all(seeds[s].cp.data.d, seeds[s].cp.data.n, NULL, 4 << 20, 4 << 20, &over);
        ok(status == 0, "seed %lu: status %lu\n", s, status);
    }

    memset(&limits, 0, sizeof(limits));
    limits.max_directory_size = 1 << 20;
    limits.max_entries = 10000;
    limits.max_block_map_size = 1 << 20;
    limits.max_manifest_size = 1 << 20;
    limits.max_table_size = 16 << 20;

    cap = 0;
    for (s = 0; s < ARRAY(seeds); s++) cap = max(cap, seeds[s].cp.data.n);
    cap += 8192;
    buf = malloc(cap);
    if (!buf) { skip("no memory\n"); return; }
    start_mem = private_bytes();

    for (i = 0; i < cases; i++)
    {
        const struct container *cp = &seeds[below(ARRAY(seeds))].cp;
        DWORD size = cp->data.n, m, k, status, t0, ms;
        BYTE *copy;
        BOOL over;

        memcpy(buf, cp->data.d, size);
        m = below(4) + 1;
        for (k = 0; k < m; k++) mutate(buf, &size, cap, cp);
        /* a copy of exactly SIZE bytes: the reader may not look past it */
        copy = malloc(size ? size : 1);
        if (!copy) continue;
        memcpy(copy, buf, size);
        t0 = GetTickCount();
        status = container_read_all(copy, size, &limits, 4 << 20, 4 << 20, &over);
        ms = GetTickCount() - t0;
        free(copy);
        if (status != 1) opened++;
        if (!status) taken++;
        if (over) over_count++;
        if (ms > max_ms) max_ms = ms;
        if (ms > 2000) slow++;
        if (!(i % 1000))
        {
            now_mem = private_bytes();
            if (now_mem > peak_mem) peak_mem = now_mem;
        }
    }
    now_mem = private_bytes();
    if (now_mem > peak_mem) peak_mem = now_mem;

    ok(slow == 0, "%lu cases took more than 2 s (longest %lu ms)\n", slow, max_ms);
    ok(over_count == 0, "%lu cases gave more than a part's limit\n", over_count);
    ok(peak_mem < start_mem + (256 << 20), "private memory peaked at %Iu bytes (start %Iu)\n", peak_mem, start_mem);
    ok(now_mem < start_mem + (16 << 20), "private memory after the loop %Iu bytes (start %Iu): a leak\n", now_mem,
       start_mem);
    trace("fuzz: seed 0x%I64x, %lu cases: %lu opened, %lu taken whole, longest %lu ms, private memory start %Iu "
          "peak %Iu end %Iu\n", seed, cases, opened, taken, max_ms, start_mem, peak_mem, now_mem);
    free(buf);
    for (s = 0; s < ARRAY(seeds); s++) container_free(&seeds[s].cp);
}
