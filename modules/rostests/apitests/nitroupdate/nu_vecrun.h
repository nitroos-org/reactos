/*
 * PROJECT:     NitroOS update engine (verification core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test vector runner: runs the verification rules over an in-memory vector (files by path)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * TEST MATERIAL ONLY. Nothing here is used by an installed engine; it reads no root from any place but the
 * pinned-root.json of the vector it is given.
 */
#ifndef NU_VECRUN_H
#define NU_VECRUN_H

#include "nu_core.h"

typedef struct nu_vfile { char *path; uint8_t *data; size_t len; } nu_vfile;
typedef struct nu_vec
{
    char     *name;
    char     *expect;           /* "OK" or "FAIL:<CODE>" */
    nu_vfile *files;
    size_t    nfiles;
} nu_vec;
typedef struct nu_vecset { nu_vec *v; size_t n; } nu_vecset;

/* pack format: "NUVECTORS 1\n" then per vector: "VECTOR <name> <expect>\n", per file "FILE <len> <path>\n<bytes>\n", "END\n" */
int nu_vec_unpack(const uint8_t *buf, size_t len, nu_vecset *set);
void nu_vecset_free(nu_vecset *set);
nu_vfile *nu_vec_add(nu_vec *v, const char *path, const uint8_t *data, size_t len);   /* copies */
const nu_vfile *nu_vec_find(const nu_vec *v, const char *path);

/* Runs one vector: files pinned-root.json, state.json, request.json {channel, now}, origin/..., and (optional)
 * installed.json {dest: sha256hex} for the delta planning rule. Returns the code (NU_OK or a NU_E_*). */
int nu_vec_run(const nu_vec *v);

#endif
