/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     appxwork.exe: the sandboxed package worker
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Command line: the program name, then two inherited handles in hexadecimal: the package (read) and the pipe
 * (write). The program links no user32.
 */

#include <windows.h>
#include <wincrypt.h>
#include "appxpkg.h"
#include "../appxproto.h"
#include "worker.h"

static ULONG_PTR parse_handle(PCWSTR *text)
{
    ULONG_PTR value = 0;
    PCWSTR p = *text;

    while (*p == L' ') p++;
    for (;; p++)
    {
        if (*p >= L'0' && *p <= L'9') value = (value << 4) | (*p - L'0');
        else if (*p >= L'a' && *p <= L'f') value = (value << 4) | (*p - L'a' + 10);
        else if (*p >= L'A' && *p <= L'F') value = (value << 4) | (*p - L'A' + 10);
        else break;
    }
    *text = p;
    return value;
}

int main(void)
{
    PCWSTR text = GetCommandLineW();
    HANDLE package, pipe;

    if (*text == L'"')
    {
        text++;
        while (*text && *text != L'"') text++;
        if (*text) text++;
    }
    else
        while (*text && *text != L' ') text++;
    package = (HANDLE)parse_handle(&text);
    pipe = (HANDLE)parse_handle(&text);
    if (!package || !pipe) return 2;
    return appxwork_run(package, pipe) == ERROR_SUCCESS ? 0 : 1;
}
