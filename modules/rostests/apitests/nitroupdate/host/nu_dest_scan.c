/*
 * PROJECT:     NitroOS update engine (verification core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Host tool: runs the destination rules of the core over every file of a release.json and prints how many pass and why the others do not
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nu_core.h"

int main(int argc, char **argv)
{
    FILE *f;
    uint8_t *b;
    long n;
    nu_json_doc *d;
    const nu_jv *files;
    size_t pass = 0, bad_dest = 0, dir_refused = 0, builtin_bc = 0, signed_bc = 0, i;

    if (argc != 2 || !(f = fopen(argv[1], "rb")))
        return 2;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc(n);
    if (fread(b, 1, n, f) != (size_t)n || nu_json_parse(b, n, &d))
        return 2;
    files = nu_jget(nu_json_root(d), "files");
    for (i = 0; files && i < files->count; i++)
    {
        const nu_jv *e = &files->items[i];
        const char *dest = nu_jstr(nu_jget(e, "dest")), *cl = nu_jstr(nu_jget(e, "class"));
        int bc = nu_dest_is_boot_critical_builtin(dest) || (cl && !strcmp(cl, "boot-critical"));

        builtin_bc += nu_dest_is_boot_critical_builtin(dest);
        signed_bc += cl && !strcmp(cl, "boot-critical");
        if (nu_dest_check(dest))
        {
            bad_dest++;
            printf("BAD_DEST %s\n", dest);
        }
        else if (nu_dest_dir_allowed(dest))
        {
            dir_refused++;
            printf("DIR_REFUSED %s\n", dest);
        }
        else
            pass += 1;
        (void)bc;
    }
    printf("files %u: pass the destination and directory rules %u, BAD_DEST %u, DIR_REFUSED %u; signed boot-critical %u, built-in list %u\n",
           (unsigned)(files ? files->count : 0), (unsigned)pass, (unsigned)bad_dest, (unsigned)dir_refused, (unsigned)signed_bc, (unsigned)builtin_bc);
    return 0;
}
