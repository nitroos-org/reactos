/*
 * PROJECT:     NitroOS update engine (verification core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Host (Linux) runner: nu_host_vectors DIR_OF_VECTORS... | PACK.nuv ; prints "PASS|MISMATCH name got expect"
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "nu_vecrun.h"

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

static void walk(nu_vec *v, const char *root, const char *rel)
{
    char dir[1024];
    DIR *d;
    struct dirent *e;
    snprintf(dir, sizeof(dir), "%s%s%s", root, *rel ? "/" : "", rel);
    d = opendir(dir);
    if (!d) return;
    while ((e = readdir(d)))
    {
        char r[1024], full[2200];
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(r, sizeof(r), "%s%s%s", rel, *rel ? "/" : "", e->d_name);
        snprintf(full, sizeof(full), "%s/%s", root, r);
        stat(full, &st);
        if (S_ISDIR(st.st_mode)) walk(v, root, r);
        else { size_t n; uint8_t *b = slurp(full, &n); if (b) { nu_vec_add(v, r, b, n); free(b); } }
    }
    closedir(d);
}

static int cmp(const void *a, const void *b) { return strcmp(((const nu_vec *)a)->name, ((const nu_vec *)b)->name); }

int main(int argc, char **argv)
{
    nu_vecset set = { 0 };
    int bad = 0, n = 0;
    if (argc != 2) { fprintf(stderr, "usage: %s VECTORS_DIR | PACK.nuv\n", argv[0]); return 2; }
    {
        struct stat st;
        stat(argv[1], &st);
        if (S_ISDIR(st.st_mode))
        {
            DIR *d = opendir(argv[1]);
            struct dirent *e;
            while ((e = readdir(d)))
            {
                char full[1024];
                nu_vec *nv;
                if (e->d_name[0] == '.') continue;
                snprintf(full, sizeof(full), "%s/%s", argv[1], e->d_name);
                set.v = realloc(set.v, (set.n + 1) * sizeof(nu_vec));
                nv = &set.v[set.n++];
                memset(nv, 0, sizeof(*nv));
                nv->name = strdup(e->d_name);
                walk(nv, full, "");
                {
                    const nu_vfile *x = nu_vec_find(nv, "expect.txt");
                    size_t l = x ? x->len : 0;
                    nv->expect = strndup(x ? (char *)x->data : "", l);
                    while (l && (nv->expect[l - 1] == '\n' || nv->expect[l - 1] == '\r')) nv->expect[--l] = 0;
                }
            }
            closedir(d);
        }
        else
        {
            size_t l; uint8_t *b = slurp(argv[1], &l);
            if (!b || !nu_vec_unpack(b, l, &set)) { fprintf(stderr, "bad pack\n"); return 2; }
        }
    }
    qsort(set.v, set.n, sizeof(nu_vec), cmp);
    for (size_t i = 0; i < set.n; i++)
    {
        int rc = nu_vec_run(&set.v[i]);
        char got[64];
        if (rc) snprintf(got, sizeof(got), "FAIL:%s", nu_code_name(rc)); else strcpy(got, "OK");
        n++;
        if (!strcmp(got, set.v[i].expect)) printf("PASS %s %s\n", set.v[i].name, got);
        else { bad++; printf("MISMATCH %s got=%s expect=%s\n", set.v[i].name, got, set.v[i].expect); }
    }
    printf("native verifier: %d vectors, %d mismatches\n", n, bad);
    nu_vecset_free(&set);
    return bad != 0;
}
