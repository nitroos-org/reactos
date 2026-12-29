/*
 * PROJECT:     NitroOS update engine (verification core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Host mutation fuzzer for the parsers of the core (build with host/build.sh TREE OUT san).
 *              nu_fuzz SECONDS SEED FILE...   FILEs are seed inputs (json, pem, signature files, vector packs).
 *              Every mutated input goes to: the JSON parser, the root and release structure parsers, the signature record
 *              parser, PEM/base64/DER key loading, the time stamp, path and URL checks, the state file and the vector pack parser.
 *              Under AddressSanitizer + UndefinedBehaviorSanitizer any finding aborts the run.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "nu_verify.c"
#include "nu_vecrun.h"

static uint64_t rs;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 11); }

static uint8_t *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb");
    uint8_t *b;
    long l;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); l = ftell(f); fseek(f, 0, SEEK_SET);
    b = malloc(l ? l : 1);
    if (fread(b, 1, l, f) != (size_t)l) { fclose(f); free(b); return NULL; }
    fclose(f); *n = l; return b;
}

static const char *const interesting[] =
{
    "0", "-1", "9223372036854775807", "9223372036854775808", "\"", "\\", "\\u0000", "\\ud800", "[[[[[[[[[[[[[[[[[[[[[[[[[[", "{\"a\":", "null", "true",
    "1e999", "-0", "\xff\xfe", "\xc0\x80", "../", "\"keys\":{}", "\"files\":[", ",", "{}", "[]", "\"seq\":", "3072", "AAAA", "====", "-----BEGIN PUBLIC KEY-----",
};

static size_t mutate(uint8_t *b, size_t n, size_t cap, uint8_t **seeds, size_t *lens, size_t ns)
{
    int rounds = 1 + rnd() % 4;
    while (rounds--)
    {
        size_t pos = n ? rnd() % n : 0;
        switch (rnd() % 8)
        {
            case 0: if (n) b[pos] ^= 1 << (rnd() % 8); break;
            case 1: if (n) b[pos] = (uint8_t)rnd(); break;
            case 2: if (n > 1) { size_t l = 1 + rnd() % (n - pos > 64 ? 64 : n - pos); memmove(b + pos, b + pos + l, n - pos - l); n -= l; } break;
            case 3: { const char *s = interesting[rnd() % (sizeof(interesting) / sizeof(interesting[0]))]; size_t l = strlen(s);
                      if (n + l < cap) { memmove(b + pos + l, b + pos, n - pos); memcpy(b + pos, s, l); n += l; } } break;
            case 4: if (n > 4 && n + 32 < cap) { size_t l = 1 + rnd() % 32; if (pos + l > n) l = n - pos; memmove(b + pos + l, b + pos, n - pos); n += l; } break;
            case 5: { size_t s = rnd() % ns, sp = lens[s] ? rnd() % lens[s] : 0, l = 1 + rnd() % 48;
                      if (sp + l > lens[s]) l = lens[s] - sp;
                      if (n + l < cap) { memmove(b + pos + l, b + pos, n - pos); memcpy(b + pos, seeds[s] + sp, l); n += l; } } break;
            case 6: if (n) n = pos + 1 > n ? n : pos + (rnd() % (n - pos)) ; break;
            case 7: if (n) b[pos] = "\"{}[],:\\0 -"[rnd() % 11]; break;
        }
    }
    return n;
}

static void one(const uint8_t *in, size_t n)
{
    nu_json_doc *d = NULL;
    nu_root *r = NULL;
    nu_release *rel = NULL;
    nu_state st;
    nu_vecset set;
    char *z = malloc(n + 1);
    uint8_t *der = NULL, tmp[1024];
    size_t dl = 0, ol = 0;
    nu_rsa_key *k = NULL;
    int64_t e;

    if (!nu_json_parse(in, n, &d)) nu_json_free(d);
    if (!root_parse(in, n, &r)) { root_keys(r); root_free(r); }
    { const char *ids[2] = { "0123456789abcdef", "fedcba9876543210" }; (void)nu_root_allows_http(in, n, ids, 2); }
    if (!nu_release_parse(in, n, &rel)) nu_release_free(rel);
    nu_state_parse(in, n, &st);
    memcpy(z, in, n); z[n] = 0;
    nu_parse_ts(z, &e);
    nu_dest_check(z);
    nu_url_check(z, 0); nu_url_check(z, 1);
    nu_b64_decode(z, n, tmp, sizeof(tmp), &ol);
    if (nu_pem_to_der(z, n, &der, &dl)) { if (!nu_rsa_key_load(der, dl, &k)) nu_rsa_key_free(k); free(der); }
    if (!nu_rsa_key_load(in, n, &k)) nu_rsa_key_free(k);     /* raw DER */
    if (nu_vec_unpack(in, n, &set)) nu_vecset_free(&set);
    free(z);
}

int main(int argc, char **argv)
{
    int secs = atoi(argv[1]);
    uint8_t *seeds[256], *buf;
    size_t lens[256], ns = 0, cap = 1 << 18;
    time_t end = time(NULL) + secs;
    unsigned long long iters = 0;

    rs = strtoull(argv[2], NULL, 10) * 2654435761u + 88172645463325252ull;
    for (int i = 3; i < argc && ns < 256; i++)
        { seeds[ns] = slurp(argv[i], &lens[ns]); if (seeds[ns] && lens[ns] < cap / 2) ns++; else free(seeds[ns]); }
    if (!ns) return 2;
    buf = malloc(cap);
    for (size_t i = 0; i < ns; i++) one(seeds[i], lens[i]);
    while (time(NULL) < end)
    {
        for (int k = 0; k < 2000; k++)
        {
            size_t s = rnd() % ns, n = lens[s];
            memcpy(buf, seeds[s], n);
            n = mutate(buf, n, cap, seeds, lens, ns);
            one(buf, n);
            iters++;
        }
    }
    free(buf);
    for (size_t i = 0; i < ns; i++) free(seeds[i]);
    printf("nu_fuzz: %llu inputs from %zu seeds in %d s, no sanitizer finding\n", iters, ns, secs);
    return 0;
}
