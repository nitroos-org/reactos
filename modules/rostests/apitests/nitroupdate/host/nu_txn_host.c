/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Host (Linux) runner of the transaction tests: nu_txn_host [quick]
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdarg.h>
static unsigned n_checks, n_fail;
static void nut_report(int ok, const char *fmt, ...)
{
    va_list ap;
    n_checks++;
    if (!ok)
    {
        n_fail++;
        printf("FAIL: ");
        va_start(ap, fmt);
        vprintf(fmt, ap);
        va_end(ap);
    }
}
#define NUT_CHECK(cond, ...) nut_report(!!(cond), __VA_ARGS__)
#include "../nu_txn_tests.h"
int main(int argc, char **argv)
{
    nut_run(argc > 1 && !strcmp(argv[1], "quick"));
    printf("transaction tests: %u checks, %u failures\n", n_checks, n_fail);
    return n_fail != 0;
}
