/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for NtUserGetControlColor, NtUserGetControlBrush and NtUserFillWindow with windows that are
 *              destroyed in WM_CTLCOLORSTATIC
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "../win32nt.h"

typedef enum { GET_COLOR, GET_COLOR_NOPARENT, GET_BRUSH, FILL_WINDOW, CALL_MAX } CALL;
typedef enum { DESTROY_NOTHING, DESTROY_CONTROL, DESTROY_PARENT, DESTROY_MAX } DESTROY;

static const char *g_CallName[] = { "GetControlColor", "GetControlColor without a parent", "GetControlBrush", "FillWindow" };
static const char *g_DestroyName[] = { "nothing", "the control", "the parent" };

static DESTROY g_Destroy;
static HWND g_hParent, g_hControl;
static HBRUSH g_hAnswer;
static UINT g_cMsg;

static LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_CTLCOLORSTATIC)
    {
        g_cMsg++;
        ok((HWND)lParam == g_hControl, "lParam is %p, not %p\n", (HWND)lParam, g_hControl);
        if (g_Destroy == DESTROY_CONTROL)
            DestroyWindow(g_hControl);
        else if (g_Destroy == DESTROY_PARENT)
            DestroyWindow(g_hParent);
        return (LRESULT)g_hAnswer;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static void Test_One(CALL Call, DESTROY Destroy, HBRUSH hAnswer, HDC hDC)
{
    const char *Name = g_CallName[Call], *Gone = g_DestroyName[Destroy], *Answer = hAnswer ? "a brush" : "0";
    HBRUSH hBrush = NULL, hExpected;
    HINSTANCE hInst = GetModuleHandleW(NULL);

    g_hParent = CreateWindowExW(0, L"ControlColorTest", L"", WS_POPUP, 0, 0, 100, 100, NULL, NULL, hInst, NULL);
    g_hControl = CreateWindowExW(0, L"ControlColorTest", L"", WS_CHILD, 0, 0, 20, 20, g_hParent, NULL, hInst, NULL);
    ok(g_hParent && g_hControl, "%s, %s, %s: no window\n", Name, Gone, Answer);
    if (g_hParent && g_hControl)
    {
        g_cMsg = 0;
        g_hAnswer = hAnswer;
        g_Destroy = Destroy;
        switch (Call)
        {
            case GET_COLOR:
                hBrush = NtUserGetControlColor(g_hParent, g_hControl, hDC, WM_CTLCOLORSTATIC);
                break;
            case GET_COLOR_NOPARENT:
                hBrush = NtUserGetControlColor(NULL, g_hControl, hDC, WM_CTLCOLORSTATIC);
                break;
            case GET_BRUSH:
                hBrush = NtUserGetControlBrush(g_hControl, hDC, WM_CTLCOLORSTATIC);
                break;
            default:
                ok(NtUserFillWindow(g_hParent, g_hControl, hDC, (HBRUSH)CTLCOLOR_STATIC) == TRUE,
                   "%s, %s, %s: failed\n", Name, Gone, Answer);
                break;
        }
        g_Destroy = DESTROY_NOTHING;

        ok(g_cMsg == 1, "%s, %s, %s: %u WM_CTLCOLORSTATIC\n", Name, Gone, Answer, g_cMsg);
        if (Call != FILL_WINDOW)
        {
            hExpected = (hAnswer && Destroy == DESTROY_NOTHING) ? hAnswer : GetSysColorBrush(COLOR_3DFACE);
            ok(hBrush == hExpected, "%s, %s, %s: brush %p, expected %p\n", Name, Gone, Answer, hBrush, hExpected);
        }
        ok(IsWindow(g_hControl) == (Destroy == DESTROY_NOTHING), "%s, %s, %s: IsWindow of the control is %d\n",
           Name, Gone, Answer, IsWindow(g_hControl));
        ok(IsWindow(g_hParent) == (Destroy != DESTROY_PARENT), "%s, %s, %s: IsWindow of the parent is %d\n",
           Name, Gone, Answer, IsWindow(g_hParent));
    }
    if (g_hParent && IsWindow(g_hParent))
        DestroyWindow(g_hParent);
}

START_TEST(NtUserGetControlColor)
{
    WNDCLASSW wc = { 0 };
    HDC hDC = CreateCompatibleDC(NULL);
    HBITMAP hBitmap = CreateBitmap(20, 20, 1, 32, NULL);
    HBRUSH hBrush = CreateSolidBrush(RGB(1, 2, 3));
    HGDIOBJ hOld;
    INT Call, Destroy;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"ControlColorTest";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed, error %lu\n", GetLastError());
    ok(hDC && hBitmap && hBrush, "No DC, bitmap or brush\n");
    hOld = SelectObject(hDC, hBitmap);

    for (Call = 0; Call < CALL_MAX; Call++)
    {
        for (Destroy = 0; Destroy < DESTROY_MAX; Destroy++)
        {
            Test_One(Call, Destroy, NULL, hDC);
            Test_One(Call, Destroy, hBrush, hDC);
        }
    }

    SelectObject(hDC, hOld);
    DeleteObject(hBrush);
    DeleteObject(hBitmap);
    DeleteDC(hDC);
    UnregisterClassW(L"ControlColorTest", GetModuleHandleW(NULL));
}
