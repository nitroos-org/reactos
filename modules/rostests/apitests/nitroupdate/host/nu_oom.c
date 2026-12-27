/*
 * PROJECT:     NitroOS update engine (verification core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Host test: a failed allocation while a saved state is read must come out as "no memory", never as "this state is damaged".
 *              The allocation functions are wrapped by the linker (-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc), and the Nth call fails.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nu_core.h"

static long g_count, g_fail_at;

void *__real_malloc(size_t n);
void *__real_calloc(size_t a, size_t b);
void *__real_realloc(void *p, size_t n);

static int should_fail(void) { return g_fail_at && ++g_count == g_fail_at; }
void *__wrap_malloc(size_t n) { return should_fail() ? NULL : __real_malloc(n); }
void *__wrap_calloc(size_t a, size_t b) { return should_fail() ? NULL : __real_calloc(a, b); }
void *__wrap_realloc(void *p, size_t n) { return should_fail() ? NULL : __real_realloc(p, n); }

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL: " __VA_ARGS__); } } while (0)

int main(void)
{
    static const char good[] = "{\"last_root_version\":3,\"installed_seq\":7,\"channels\":{\"test\":{\"seq\":5,\"signed_at\":\"2026-11-12T10:00:00Z\"},\"beta\":{\"seq\":8}}}";
    static const char junk[] = "{\"last_root_version\":\"three\"}";
    nu_state st;
    long n, nomem = 0, ok = 0;
    int rc;

    for (n = 1; n < 200; n++)
    {
        g_count = 0;
        g_fail_at = n;
        rc = nu_state_parse((const uint8_t *)good, sizeof(good) - 1, &st);
        g_fail_at = 0;
        if (rc == NU_OK)
        {
            ok++;
            CHECK(st.nch == 2 && st.last_root_version == 3 && st.installed_seq == 7, "a state that parsed has its content (failure %ld)\n", n);
            if (g_count < n)
                break;                                  /* no Nth allocation any more: every earlier one has been tried */
        }
        else
        {
            CHECK(rc == NU_E_NOMEM, "allocation %ld failed in the parse of a VALID state: result %d, want NU_E_NOMEM (%d)\n", n, rc, NU_E_NOMEM);
            nomem++;
        }
    }
    printf("valid state: %ld allocation failures tried, %ld gave no-memory, %ld parsed\n", n - 1, nomem, ok);
    CHECK(nomem >= 2, "the parse has at least two allocations that fail visibly (%ld)\n", nomem);
    g_fail_at = 0;
    CHECK(nu_state_parse((const uint8_t *)junk, sizeof(junk) - 1, &st) == NU_E_BAD_JSON, "control: a state with the wrong type of value is damaged\n");
    CHECK(nu_state_parse((const uint8_t *)"garbage", 7, &st) == NU_E_BAD_JSON, "control: garbage is damaged\n");
    printf("%s (%d failure(s))\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail != 0;
}
