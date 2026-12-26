/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The ANSI names of WM_NCCREATE and WM_CREATE, read as UTF-16
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * A window procedure of an ANSI class that passes its messages to DefWindowProcW hands it ANSI names, which are then
 * read as UTF-16. That read has to end. How the two names lie in memory is ReactOS's own, so where it ends is checked
 * on ReactOS only; the windows are created on both.
 */

#define CLASS_NAME "CreateWindowAnsiNameClass"

static unsigned g_Messages;

/* Whether a UTF-16 string that starts at Start has ended by Limit */
static BOOL EndsBy(const char *Start, const char *Limit)
{
    BOOL Ends = FALSE;
    const char *p;

    _SEH2_TRY
    {
        for (p = Start; p + 1 < Limit; p += 2)
        {
            if (!p[0] && !p[1])
            {
                Ends = TRUE;
                break;
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Ends = FALSE;
    }
    _SEH2_END;

    return Ends;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    if (Message == WM_NCCREATE || Message == WM_CREATE)
    {
        const CREATESTRUCTA *cs = (const CREATESTRUCTA *)lParam;

        g_Messages++;
        if (is_reactos())
        {
            /* The name is followed by the class name; three zero bytes may follow that */
            const char *Limit = cs->lpszClass + strlen(cs->lpszClass) + 3;

            ok(EndsBy(cs->lpszName, Limit), "message %#x, name of %u: the name does not end\n",
               Message, (unsigned)strlen(cs->lpszName));
            ok(EndsBy(cs->lpszClass, Limit), "message %#x, name of %u: the class name does not end\n",
               Message, (unsigned)strlen(cs->lpszName));
        }
    }
    return DefWindowProcW(hwnd, Message, wParam, lParam);
}

START_TEST(CreateWindowAnsiName)
{
    WNDCLASSA wc = { 0 };
    char Name[41];
    unsigned Length, Round, Created = 0;
    HWND hwnd;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = CLASS_NAME;
    ok(RegisterClassA(&wc) != 0, "RegisterClassA failed, error %lu\n", GetLastError());

    /* Every length, so that both alignments and several block sizes occur */
    for (Length = 1; Length < sizeof(Name); Length++)
    {
        memset(Name, 'x', Length);
        Name[Length] = 0;
        for (Round = 0; Round < 4; Round++)
        {
            hwnd = CreateWindowExA(0, CLASS_NAME, Name, WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
            if (hwnd)
            {
                Created++;
                DestroyWindow(hwnd);
            }
        }
    }
    ok(Created == 4 * (sizeof(Name) - 1), "%u windows created\n", Created);
    ok(g_Messages == 2 * Created, "%u messages for %u windows\n", g_Messages, Created);

    UnregisterClassA(CLASS_NAME, wc.hInstance);
}
