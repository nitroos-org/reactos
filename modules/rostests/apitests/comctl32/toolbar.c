/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for toolbar window class v6
 * PROGRAMMERS:     Giannis Adamopoulos
 */

#include "wine/test.h"
#include <stdio.h>
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <undocuser.h>
#include <msgtrace.h>
#include <user32testhelpers.h>
#include <versionhelpers.h>

HANDLE _CreateV5ActCtx(void)
{
    ACTCTXW ActCtx = {sizeof(ACTCTX)};
    WCHAR buffer[MAX_PATH] , *separator;

    ok (GetModuleFileNameW(NULL, buffer, MAX_PATH), "GetModuleFileName failed\n");
    separator = wcsrchr(buffer, L'\\');
    if (separator)
        wcscpy(separator + 1, L"comctl32v5.manifest");

    ActCtx.lpSource = buffer;

    return CreateActCtxW(&ActCtx);;
}


void TestVersionMessage(void)
{
    HWND hwnd;
    int version;

    hwnd = CreateWindowExW(0, TOOLBARCLASSNAMEW, L"Test", 0, 0, 0, 0, 0, 0, 0, 0, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed\n");

    version = SendMessageW(hwnd, CCM_GETVERSION, 0, 0);
    ok(version == 6, "Got %d, expected 6\n", version);

    version = SendMessageW(hwnd, CCM_SETVERSION, 5, 0);
    ok(version == 6, "Got %d, expected 6\n", version);

    version = SendMessageW(hwnd, CCM_GETVERSION, 0, 0);
    ok(version == 6, "Got %d, expected 6\n", version);

    version = SendMessageW(hwnd, CCM_SETVERSION, 7, 0);
    ok(version == 6, "Got %d, expected 6\n", version);

    version = SendMessageW(hwnd, CCM_GETVERSION, 0, 0);
    ok(version == 6, "Got %d, expected 6\n", version);

    version = SendMessageW(hwnd, CCM_SETVERSION, 4, 0);
    ok(version == 6, "Got %d, expected 6\n", version);

    version = SendMessageW(hwnd, CCM_GETVERSION, 0, 0);
    ok(version == 6, "Got %d, expected 6\n", version);

    DestroyWindow(hwnd);
}

void TestSetButtonSize(void)
{
    HWND hwnd;
    LRESULT bsize;

    hwnd = CreateWindowExW(0, TOOLBARCLASSNAMEW, L"Test", 0, 0, 0, 0, 0, 0, 0, 0, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed\n");

    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x160017, "Expected 0x160017 got %lx\n", bsize);

    SendMessageW(hwnd, TB_SETBUTTONSIZE, 0, MAKELONG(0, 0));
    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x160018, "Expected 0x160018 got %lx\n", bsize);

    SendMessageW(hwnd, TB_SETBUTTONSIZE, 0, 0x10001);
    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x160017, "Expected 0x160017 got %lx\n", bsize);

    SendMessageW(hwnd, TB_SETBUTTONSIZE, 0, 0x100001);
    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x160017, "Expected 0x160017 got %lx\n", bsize);

    SendMessageW(hwnd, TB_SETBUTTONSIZE, 0, 0x160017);
    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x160017, "Expected 0x160017 got %lx\n", bsize);

    SendMessageW(hwnd, TB_SETBUTTONSIZE, 0, 0x170017);
    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x170017, "Expected 0x170017 got %lx\n", bsize);

    DestroyWindow(hwnd);
}

void TestPadding(void)
{
    HWND hwnd;
    LRESULT bsize;

    hwnd = CreateWindowExW(0, TOOLBARCLASSNAMEW, L"Test", 0, 0, 0, 0, 0, 0, 0, 0, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed\n");

    bsize = SendMessageW(hwnd, TB_GETPADDING, 0, 0);
    ok(bsize == 0x60007, "Expected 0x60007 got %lx\n", bsize);

    SendMessageW(hwnd, TB_SETPADDING, 0, 0x10001);
    SendMessageW(hwnd, TB_SETBITMAPSIZE, 0, 0x10001);
    SendMessageW(hwnd, TB_SETBUTTONSIZE, 0, 0x10001);

    bsize = SendMessageW(hwnd, TB_GETPADDING, 0, 0);
    ok(bsize == 0x10001, "Expected 0x10001 got %lx\n", bsize);

    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x20002 || bsize == 0xe0002, "Expected 0x20002 got %lx\n", bsize);

#if 0 /* Luna specific */
    SetWindowTheme(hwnd, L"TaskBand", NULL);

    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x20002, "Expected 0x20002 got %lx\n", bsize);

    bsize = SendMessageW(hwnd, TB_GETPADDING, 0, 0);
    ok(bsize == 0x10001, "Expected 0x10001 got %lx\n", bsize);

    SendMessageW(hwnd, TB_SETBUTTONSIZE, 0, 0x10001);

    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x160006, "Expected 0x160006 got %lx\n", bsize);

    bsize = SendMessageW(hwnd, TB_GETPADDING, 0, 0);
    ok(bsize == 0x10001, "Expected 0x10001 got %lx\n", bsize);

    SendMessageW(hwnd, TB_SETPADDING, 0, 0x10001);
    SendMessageW(hwnd, TB_SETBITMAPSIZE, 0, 0x10001);
    SendMessageW(hwnd, TB_SETBUTTONSIZE, 0, 0x10001);

    bsize = SendMessageW(hwnd, TB_GETPADDING, 0, 0);
    ok(bsize == 0x10001, "Expected 0x10001 got %lx\n", bsize);

    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x160006, "Expected 0x160006 got %lx\n", bsize);

    SendMessageW(hwnd, TB_SETBITMAPSIZE, 0, 0x10001);
    SendMessageW(hwnd, TB_SETPADDING, 0, 0x20002);
    SendMessageW(hwnd, TB_SETBUTTONSIZE, 0, 0x10001);

    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x170007, "Expected 0x170007 got %lx\n", bsize);

    SendMessageW(hwnd, TB_SETBITMAPSIZE, 0, 0x20002);
    SendMessageW(hwnd, TB_SETPADDING, 0, 0x20002);
    SendMessageW(hwnd, TB_SETBUTTONSIZE, 0, 0x10001);

    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);
    ok(bsize == 0x170008, "Expected 0x170008 got %lx\n", bsize);

    SendMessageW(hwnd, TB_SETBITMAPSIZE, 0, 0x100010);
    SendMessageW(hwnd, TB_SETPADDING, 0, 0x20002);
    SendMessageW(hwnd, TB_SETBUTTONSIZE, 0, 0x10001);

    bsize = SendMessageW(hwnd, TB_GETBUTTONSIZE, 0, 0);

    /* With a big enough image size the button size is bitmap size + pading + theme content margins */
    ok(bsize == 0x1a0016, "Expected 0x1a0016 got %lx\n", bsize);
#endif

    DestroyWindow(hwnd);
}

void TestButtonSpacing(void)
{
    HWND hwnd;
    TBMETRICS metrics;
    LRESULT lres;

    hwnd = CreateWindowExW(0, TOOLBARCLASSNAMEW, L"Test", 0, 0, 0, 0, 0, 0, 0, 0, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed\n");

    /* TB_GETMETRICS without a valid structure returns nothing */
    ZeroMemory(&metrics, sizeof(metrics));
    lres = SendMessageW(hwnd, TB_GETMETRICS, 0, (LPARAM)&metrics);
    ok(lres == 0, "Got %lu result\n", lres);
    ok(metrics.dwMask == 0, "Got %lu\n", metrics.dwMask);
    ok(metrics.cxPad == 0, "Got %d\n", metrics.cxPad);
    /* Retry getting just the padding, while metrics.cbSize is invalid */
    metrics.dwMask = TBMF_PAD;
    lres = SendMessageW(hwnd, TB_GETMETRICS, 0, (LPARAM)&metrics);
    ok(lres == 0, "Got %lu result\n", lres);
    ok(metrics.cxPad == 0, "Got %d\n", metrics.cxPad);

    /* TB_GETMETRICS with a valid structure returns meaningful data */
    ZeroMemory(&metrics, sizeof(metrics));
    metrics.cbSize = sizeof(metrics);
    metrics.dwMask = TBMF_PAD | TBMF_BARPAD | TBMF_BUTTONSPACING;
    lres = SendMessageW(hwnd, TB_GETMETRICS, 0, (LPARAM)&metrics);
    ok(lres == 0, "Got %lu result\n", lres);
    ok(metrics.dwMask == (TBMF_PAD | TBMF_BARPAD | TBMF_BUTTONSPACING), "Got %lu\n", metrics.dwMask);
    ok(metrics.cxPad == 7, "Got %d\n", metrics.cxPad);
    ok(metrics.cyPad == 6, "Got %d\n", metrics.cyPad);
    ok(metrics.cxButtonSpacing == 0, "Got %d\n", metrics.cxButtonSpacing);
    ok(metrics.cyButtonSpacing == 0, "Got %d\n", metrics.cyButtonSpacing);

    /* TB_SETMETRICS without a valid structure sets nothing */
    FillMemory(&metrics, sizeof(metrics), 0xDEADBEEF);
    metrics.cbSize = 0; // Ensure the structure is invalidated
    metrics.dwMask = TBMF_PAD | TBMF_BARPAD | TBMF_BUTTONSPACING; // Try setting the metrics
    lres = SendMessageW(hwnd, TB_SETMETRICS, 0, (LPARAM)&metrics);
    ok(lres == 0, "Got %lu result\n", lres);

    /* The previous TB_SETMETRICS call should have not modified anything */
    ZeroMemory(&metrics, sizeof(metrics));
    metrics.cbSize = sizeof(metrics);
    metrics.dwMask = TBMF_PAD | TBMF_BARPAD | TBMF_BUTTONSPACING;
    lres = SendMessageW(hwnd, TB_GETMETRICS, 0, (LPARAM)&metrics);
    ok(lres == 0, "Got %lu result\n", lres);
    ok(metrics.dwMask == (TBMF_PAD | TBMF_BARPAD | TBMF_BUTTONSPACING), "Got %lu\n", metrics.dwMask);
    ok(metrics.cxPad == 7, "Got %d\n", metrics.cxPad);
    ok(metrics.cyPad == 6, "Got %d\n", metrics.cyPad);
    ok(metrics.cxButtonSpacing == 0, "Got %d\n", metrics.cxButtonSpacing);
    ok(metrics.cyButtonSpacing == 0, "Got %d\n", metrics.cyButtonSpacing);

    /* TB_SETMETRICS with a valid structure sets the data */
    ZeroMemory(&metrics, sizeof(metrics));
    metrics.cbSize = sizeof(metrics);
    metrics.dwMask = TBMF_PAD | TBMF_BARPAD | TBMF_BUTTONSPACING;
    metrics.cxPad = metrics.cyPad = 2;
    metrics.cxBarPad = metrics.cyBarPad = 3;
    metrics.cxButtonSpacing = metrics.cyButtonSpacing = 5;
    lres = SendMessageW(hwnd, TB_SETMETRICS, 0, (LPARAM)&metrics);
    ok(lres == 0, "Got %lu result\n", lres);

    /* The previous TB_SETMETRICS call should have modified the metrics */
    ZeroMemory(&metrics, sizeof(metrics));
    metrics.cbSize = sizeof(metrics);
    metrics.dwMask = TBMF_PAD | TBMF_BARPAD | TBMF_BUTTONSPACING;
    lres = SendMessageW(hwnd, TB_GETMETRICS, 0, (LPARAM)&metrics);
    ok(lres == 0, "Got %lu result\n", lres);
    ok(metrics.dwMask == (TBMF_PAD | TBMF_BARPAD | TBMF_BUTTONSPACING), "Got %lu\n", metrics.dwMask);
    ok(metrics.cxPad == 2, "Got %d\n", metrics.cxPad);
    ok(metrics.cyPad == 2, "Got %d\n", metrics.cyPad);
    ok(metrics.cxBarPad == 3, "Got %d\n", metrics.cxBarPad);
    ok(metrics.cyBarPad == 3, "Got %d\n", metrics.cyBarPad);
    ok(metrics.cxButtonSpacing == 5, "Got %d\n", metrics.cxButtonSpacing);
    ok(metrics.cyButtonSpacing == 5, "Got %d\n", metrics.cyButtonSpacing);

    DestroyWindow(hwnd);
}

void TestV5VersionMessage(void)
{
    HWND hwnd;
    int version;

    hwnd = CreateWindowExW(0, TOOLBARCLASSNAMEW, L"Test", 0, 0, 0, 0, 0, 0, 0, 0, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed\n");

    version = SendMessageW(hwnd, CCM_GETVERSION, 0, 0);
    ok(version == 0, "Got %d, expected 0\n", version);

    version = SendMessageW(hwnd, CCM_SETVERSION, 6, 0);
    ok(version == -1, "Got %d, expected -1\n", version);

    version = SendMessageW(hwnd, CCM_SETVERSION, 7, 0);
    ok(version == -1, "Got %d, expected -1\n", version);

    version = SendMessageW(hwnd, CCM_SETVERSION, 5, 0);
    ok(version == 0, "Got %d, expected -1\n", version);

    version = SendMessageW(hwnd, CCM_GETVERSION, 0, 0);
    ok(version == 5, "Got %d, expected 5\n", version);

    version = SendMessageW(hwnd, CCM_SETVERSION, 4, 0);
    ok(version == 5, "Got %d, expected -1\n", version);

    version = SendMessageW(hwnd, CCM_GETVERSION, 0, 0);
    ok(version == 4, "Got %d, expected 5\n", version);

    version = SendMessageW(hwnd, CCM_SETVERSION, 3, 0);
    ok(version == 4, "Got %d, expected -1\n", version);

    version = SendMessageW(hwnd, CCM_GETVERSION, 0, 0);
    ok(version == 3, "Got %d, expected 5\n", version);

    DestroyWindow(hwnd);
}

/* A control hosted inside a toolbar notifies the toolbar, which passes the notification on to its parent */

#define NTF_RESULT 0x12340000

static BOOL g_ntf_ansi_parent;
static int g_ntf_calls;
static const void *g_ntf_ptr;
static NMHDR g_ntf_hdr;
static WPARAM g_ntf_wp;
static INT g_ntf_why;
static CHAR g_ntf_text[64];
static UINT g_ntf_codes[8];
static LRESULT g_ntf_result;
static HWND g_ntf_settext_wnd;

static LRESULT CALLBACK NotifyParentProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NOTIFYFORMAT && lp == NF_QUERY)
        return g_ntf_ansi_parent ? NFR_ANSI : NFR_UNICODE;

    if (msg == WM_NOTIFY)
    {
        NMHDR *hdr = (NMHDR *)lp;

        if (g_ntf_calls < (int)ARRAY_SIZE(g_ntf_codes))
            g_ntf_codes[g_ntf_calls] = hdr->code;
        g_ntf_calls++;
        g_ntf_hdr = *hdr;
        g_ntf_ptr = hdr;
        g_ntf_wp = wp;
        if (hdr->code == CBEN_ENDEDITW)
        {
            NMCBEENDEDITW *ed = (NMCBEENDEDITW *)hdr;
            g_ntf_why = ed->iWhy;
            WideCharToMultiByte(CP_ACP, 0, ed->szText, -1, g_ntf_text, sizeof(g_ntf_text), NULL, NULL);
        }
        else if (hdr->code == CBEN_ENDEDITA)
        {
            NMCBEENDEDITA *ed = (NMCBEENDEDITA *)hdr;
            g_ntf_why = ed->iWhy;
            lstrcpynA(g_ntf_text, ed->szText, sizeof(g_ntf_text));
        }
        if (g_ntf_settext_wnd && hdr->code == CBEN_ENDEDITW)
        {
            COMBOBOXEXITEMW item = {0};

            SetWindowTextW(g_ntf_settext_wnd, L"navigated");
            item.mask = CBEIF_IMAGE | CBEIF_SELECTEDIMAGE;
            item.iItem = -1;
            item.iImage = 1;
            item.iSelectedImage = 1;
            SendMessageW(g_ntf_settext_wnd, CBEM_SETITEMW, 0, (LPARAM)&item);
        }
        return g_ntf_result;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void NotifyReset(void)
{
    g_ntf_calls = 0;
    g_ntf_ptr = NULL;
    memset(&g_ntf_hdr, 0, sizeof(g_ntf_hdr));
    g_ntf_wp = 0;
    g_ntf_why = -1;
    g_ntf_text[0] = 0;
    memset(g_ntf_codes, 0, sizeof(g_ntf_codes));
}

static HWND CreateNotifyParent(BOOL ansi)
{
    static BOOL registered;
    HINSTANCE hinst = GetModuleHandleW(NULL);

    if (!registered)
    {
        WNDCLASSW wc = {0};
        wc.lpfnWndProc = NotifyParentProc;
        wc.hInstance = hinst;
        wc.lpszClassName = L"ToolbarNotifyParent";
        RegisterClassW(&wc);
        registered = TRUE;
    }
    g_ntf_ansi_parent = ansi;
    g_ntf_result = NTF_RESULT;
    return CreateWindowExW(0, L"ToolbarNotifyParent", L"parent", WS_OVERLAPPEDWINDOW, 0, 0, 300, 100,
                           NULL, NULL, hinst, NULL);
}

/* The notification is sent with an idFrom that differs from the control id seen by the toolbar */
static LRESULT SendChildNotify(HWND toolbar, HWND from, UINT code)
{
    NMCBEENDEDITW nm;

    memset(&nm, 0, sizeof(nm));
    nm.hdr.hwndFrom = from;
    nm.hdr.idFrom = 77;
    nm.hdr.code = code;
    nm.iWhy = CBENF_RETURN;
    lstrcpyW(nm.szText, L"abc");
    NotifyReset();
    return SendMessageW(toolbar, WM_NOTIFY, 88, (LPARAM)&nm);
}

static void ExpectForwarded(HWND toolbar, HWND from, UINT code, const char *name)
{
    NMCBEENDEDITW nm;
    LRESULT ret;

    memset(&nm, 0, sizeof(nm));
    nm.hdr.hwndFrom = from;
    nm.hdr.idFrom = 77;
    nm.hdr.code = code;
    nm.iWhy = CBENF_RETURN;
    lstrcpyW(nm.szText, L"abc");
    NotifyReset();
    ret = SendMessageW(toolbar, WM_NOTIFY, 88, (LPARAM)&nm);
    ok(ret == NTF_RESULT, "%s: parent result not returned, got %#lx\n", name, (long)ret);
    ok(g_ntf_calls == 1, "%s: parent got %d notifications\n", name, g_ntf_calls);
    ok(g_ntf_ptr == &nm, "%s: structure was copied\n", name);
    ok(g_ntf_hdr.code == code, "%s: code %d, expected %d\n", name, (int)g_ntf_hdr.code, (int)code);
    ok(g_ntf_hdr.hwndFrom == from, "%s: hwndFrom %p, expected %p\n", name, g_ntf_hdr.hwndFrom, from);
    ok(g_ntf_hdr.idFrom == 77, "%s: idFrom %lu\n", name, (ULONG)g_ntf_hdr.idFrom);
    ok(g_ntf_wp == 77, "%s: wParam %lu, expected the idFrom of the header\n", name, (ULONG)g_ntf_wp);
}

static void TestChildNotifyUnicode(BOOL v6)
{
    static const struct { UINT code; const char *name; } codes[] =
    {
        { CBEN_ENDEDITW, "CBEN_ENDEDITW" }, { CBEN_ENDEDITA, "CBEN_ENDEDITA" },
        { CBEN_BEGINEDIT, "CBEN_BEGINEDIT" }, { CBEN_GETDISPINFOW, "CBEN_GETDISPINFOW" },
        { CBEN_DRAGBEGINW, "CBEN_DRAGBEGINW" }, { NM_CLICK, "NM_CLICK" }, { NM_RETURN, "NM_RETURN" },
        { NM_SETFOCUS, "NM_SETFOCUS" }, { NM_KILLFOCUS, "NM_KILLFOCUS" }, { EN_CHANGE, "EN_CHANGE" },
        { TBN_DROPDOWN, "TBN_DROPDOWN" }, { TBN_GETINFOTIPW, "TBN_GETINFOTIPW" },
        { DTN_DATETIMECHANGE, "DTN_DATETIMECHANGE" }, { TCN_SELCHANGE, "TCN_SELCHANGE" },
        { 5000, "5000" }, { (UINT)-2000, "-2000" },
    };
    HINSTANCE hinst = GetModuleHandleW(NULL);
    HWND parent, parent2, toolbar, child, tooltip;
    LRESULT ret;
    UINT i;

    parent = CreateNotifyParent(FALSE);
    toolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE | TBSTYLE_TOOLTIPS, 0, 0, 200, 30,
                              parent, (HMENU)5, hinst, NULL);
    ok(toolbar != NULL, "CreateWindowEx failed\n");
    child = CreateWindowExW(0, L"STATIC", L"child", WS_CHILD | WS_VISIBLE, 10, 2, 50, 20, toolbar, (HMENU)9, hinst, NULL);
    ok(child != NULL, "CreateWindowEx failed\n");
    ok(SendMessageW(toolbar, TB_GETUNICODEFORMAT, 0, 0) == 1, "toolbar should be Unicode\n");

    for (i = 0; i < ARRAY_SIZE(codes); i++)
        ExpectForwarded(toolbar, child, codes[i].code, codes[i].name);

    /* the notification of the toolbar's own control is forwarded as well */
    ExpectForwarded(toolbar, toolbar, CBEN_ENDEDITW, "from the toolbar itself");

    tooltip = (HWND)SendMessageW(toolbar, TB_GETTOOLTIPS, 0, 0);
    ok(tooltip != NULL, "toolbar has no tooltip control\n");
    if (tooltip)
    {
        ExpectForwarded(toolbar, tooltip, TTN_POP, "tooltip TTN_POP");
        ExpectForwarded(toolbar, tooltip, NM_CUSTOMDRAW, "tooltip NM_CUSTOMDRAW");
        /* TTN_SHOW stays with a version 6 toolbar */
        if (v6)
        {
            ret = SendChildNotify(toolbar, tooltip, TTN_SHOW);
            ok(ret == 0, "TTN_SHOW returned %#lx\n", (long)ret);
            ok(g_ntf_calls == 0, "TTN_SHOW reached the parent\n");
        }
        else
            ExpectForwarded(toolbar, tooltip, TTN_SHOW, "tooltip TTN_SHOW");
    }

    /* the new parent gets them after TB_SETPARENT */
    parent2 = CreateNotifyParent(FALSE);
    ret = SendMessageW(toolbar, TB_SETPARENT, (WPARAM)parent2, 0);
    ok(ret == (LRESULT)parent, "TB_SETPARENT returned %p, expected %p\n", (HWND)ret, parent);
    ExpectForwarded(toolbar, child, NM_CLICK, "after TB_SETPARENT");

    DestroyWindow(parent2);
    DestroyWindow(parent);
}

static void TestChildNotifyAnsiParent(void)
{
    HINSTANCE hinst = GetModuleHandleW(NULL);
    HWND parent, toolbar, child;
    NMCBEENDEDITW nm;
    LRESULT ret;

    parent = CreateNotifyParent(TRUE);
    toolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE, 0, 0, 200, 30, parent, (HMENU)5, hinst, NULL);
    ok(toolbar != NULL, "CreateWindowEx failed\n");
    child = CreateWindowExW(0, L"STATIC", L"child", WS_CHILD | WS_VISIBLE, 10, 2, 50, 20, toolbar, (HMENU)9, hinst, NULL);
    ok(SendMessageW(toolbar, TB_GETUNICODEFORMAT, 0, 0) == 0, "toolbar should be ANSI\n");

    /* the Unicode form of the end of editing is converted for an ANSI parent */
    memset(&nm, 0, sizeof(nm));
    nm.hdr.hwndFrom = child;
    nm.hdr.idFrom = 77;
    nm.hdr.code = CBEN_ENDEDITW;
    nm.iWhy = CBENF_RETURN;
    nm.iNewSelection = 3;
    lstrcpyW(nm.szText, L"abc");
    NotifyReset();
    ret = SendMessageW(toolbar, WM_NOTIFY, 88, (LPARAM)&nm);
    ok(ret == NTF_RESULT, "result %#lx\n", (long)ret);
    ok(g_ntf_calls == 1, "parent got %d notifications\n", g_ntf_calls);
    ok(g_ntf_hdr.code == CBEN_ENDEDITA, "code %d, expected %d\n", (int)g_ntf_hdr.code, CBEN_ENDEDITA);
    ok(g_ntf_ptr != &nm, "structure was not converted\n");
    ok(g_ntf_hdr.hwndFrom == child && g_ntf_hdr.idFrom == 77 && g_ntf_wp == 77, "header %p %lu wParam %lu\n",
       g_ntf_hdr.hwndFrom, (ULONG)g_ntf_hdr.idFrom, (ULONG)g_ntf_wp);
    ok(g_ntf_why == CBENF_RETURN, "iWhy %d\n", g_ntf_why);
    ok(!strcmp(g_ntf_text, "abc"), "text '%s'\n", g_ntf_text);

    /* the ANSI form and the notifications that need no conversion are forwarded as they are */
    ExpectForwarded(toolbar, child, CBEN_ENDEDITA, "CBEN_ENDEDITA");
    ExpectForwarded(toolbar, child, NM_CLICK, "NM_CLICK");
    ExpectForwarded(toolbar, child, 5000, "5000");

    DestroyWindow(parent);
}

/* The 7-Zip File Manager address bar: a ComboBoxEx hosted in a toolbar, Enter in its edit control */
static void TestComboBoxExInToolbar(BOOL ansi)
{
    HINSTANCE hinst = GetModuleHandleW(NULL);
    HWND parent, toolbar, combo, edit;

    parent = CreateNotifyParent(ansi);
    toolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE, 0, 0, 250, 30, parent, (HMENU)5, hinst, NULL);
    combo = CreateWindowExW(0, WC_COMBOBOXEXW, NULL, WS_CHILD | WS_VISIBLE | CBS_DROPDOWN, 0, 0, 200, 200,
                            toolbar, (HMENU)7, hinst, NULL);
    ok(combo != NULL, "CreateWindowEx failed\n");
    edit = (HWND)SendMessageW(combo, CBEM_GETEDITCONTROL, 0, 0);
    ok(edit != NULL, "ComboBoxEx has no edit control\n");
    if (!edit)
        goto done;

    SetWindowTextW(edit, L"typed");
    NotifyReset();
    SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
    ok(g_ntf_calls >= 1, "Enter did not reach the toolbar's parent\n");
    if (g_ntf_calls >= 1)
    {
        UINT expected = ansi ? CBEN_ENDEDITA : CBEN_ENDEDITW;
        ok(g_ntf_codes[0] == expected, "first notification %d, expected %d\n", (int)g_ntf_codes[0], (int)expected);
    }

    NotifyReset();
    g_ntf_result = 0;
    SendMessageW(edit, WM_KEYDOWN, VK_ESCAPE, 0);
    ok(g_ntf_calls >= 1, "Escape did not reach the toolbar's parent\n");
    ok(g_ntf_why == CBENF_ESCAPE, "Escape: iWhy %d, expected %d\n", g_ntf_why, CBENF_ESCAPE);

done:
    DestroyWindow(parent);
}

/* The program navigates in response to the end of editing and puts the new path into the control */
static void TestComboBoxExAbortEndEdit(void)
{
    static const struct
    {
        BOOL visible;   /* the window is shown and painted */
        BOOL repaint;   /* painted again after the text was typed */
        BOOL settext;   /* the handler sets another text */
        LRESULT result; /* returned from the handler */
        const WCHAR *expected;
    } tests[] =
    {
        { FALSE, FALSE, TRUE,  0, L"navigated" },
        { FALSE, FALSE, TRUE,  1, L"navigated" },
        { TRUE,  TRUE,  TRUE,  0, L"navigated" },
        { TRUE,  TRUE,  TRUE,  1, L"navigated" },
        { TRUE,  TRUE,  FALSE, 0, L"typed" },
        { TRUE,  TRUE,  FALSE, 1, L"typed" },
        { TRUE,  FALSE, FALSE, 0, L"typed" },
        { TRUE,  FALSE, FALSE, 1, L"typed" },
        { TRUE,  FALSE, TRUE,  1, L"navigated" },
    };
    HINSTANCE hinst = GetModuleHandleW(NULL);
    WCHAR text[32];
    UINT i;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        HWND parent = CreateNotifyParent(FALSE);
        HWND toolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE, 0, 0, 250, 30, parent, (HMENU)5, hinst, NULL);
        HWND combo = CreateWindowExW(0, WC_COMBOBOXEXW, NULL, WS_CHILD | WS_VISIBLE | CBS_DROPDOWN, 0, 0, 200, 200,
                                     toolbar, (HMENU)7, hinst, NULL);
        HWND edit = (HWND)SendMessageW(combo, CBEM_GETEDITCONTROL, 0, 0);

        ok(edit != NULL, "ComboBoxEx has no edit control\n");
        if (edit)
        {
            SetWindowTextW(combo, L"before");
            if (tests[i].visible)
            {
                ShowWindow(parent, SW_SHOW);
                RedrawWindow(parent, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            }
            SetWindowTextW(edit, L"typed");
            if (tests[i].repaint)
                RedrawWindow(parent, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);

            NotifyReset();
            g_ntf_settext_wnd = tests[i].settext ? combo : NULL;
            g_ntf_result = tests[i].result;
            SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
            g_ntf_settext_wnd = NULL;

            ok(g_ntf_calls >= 1 && g_ntf_codes[0] == CBEN_ENDEDITW, "test %u: end of editing was not notified\n", i);
            ok(g_ntf_why == CBENF_RETURN, "test %u: reason %d\n", i, g_ntf_why);

            GetWindowTextW(edit, text, ARRAY_SIZE(text));
            trace("test %u: edit text after Enter is '%ls'\n", i, text);
            ok(!wcscmp(text, tests[i].expected), "test %u: edit text '%ls', expected '%ls'\n", i, text, tests[i].expected);
        }
        DestroyWindow(parent);
    }
    g_ntf_result = NTF_RESULT;
}

static void TestToolbarChildNotify(BOOL v6)
{
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES | ICC_USEREX_CLASSES };

    InitCommonControlsEx(&icc);
    TestChildNotifyUnicode(v6);
    TestChildNotifyAnsiParent();
    TestComboBoxExInToolbar(FALSE);
    TestComboBoxExInToolbar(TRUE);
    TestComboBoxExAbortEndEdit();
}


/*
 * MFC's CToolBar changes a button with TB_GETBUTTON, TB_DELETEBUTTON and TB_INSERTBUTTON of the TBBUTTON it got;
 * WinMerge's menu bar (text buttons added with pointers) then showed garbage labels, because TB_GETBUTTON hands out
 * the pointer of the button's own text and TB_DELETEBUTTON frees that text.
 *
 * Windows 10 19045 (row R-42, cells W1-W3, probe m4tb.c; confirmed by R-43), the sequence below: seven text buttons
 * added with TB_ADDBUTTONSW, TB_GETBUTTON of all seven, seven times TB_DELETEBUTTON of index 0, then
 * TB_INSERTBUTTON at index i of the saved TBBUTTON i:
 *  - W1 (v5 and v6): iString of TB_GETBUTTON is a pointer (high bits set).
 *  - W2 TB_INSERTBUTTONW, v5: the text reads back as the original, 7 of 7.
 *  - W2 TB_INSERTBUTTONW, v6: 5 of 7 (the others empty or another button's text): Windows reads freed memory,
 *    the result is not stable. Not asserted on Windows.
 *  - W3 TB_INSERTBUTTONA, v5 and v6: the text reads back as ONE character, a space (length 1), 7 of 7.
 * That the wide insert on v6 gives the original text is OUR guarantee (the freed text is kept for the insert that
 * follows); it is only tested on ReactOS.
 */
static const WCHAR *ReinsertNames[] = { L" &A ", L" &B ", L" &C ", L" &D ", L" &E ", L" &F ", L" &G " };
#define REINSERT_COUNT RTL_NUMBER_OF(ReinsertNames)

static HWND CreateReinsertToolbar(void)
{
    UINT i;
    HWND Toolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, WS_CHILD | TBSTYLE_LIST | CCS_NORESIZE,
                                   0, 0, 500, 24, GetDesktopWindow(), NULL, GetModuleHandleW(NULL), NULL);

    ok(Toolbar != NULL, "no toolbar\n");
    if (!Toolbar)
        return NULL;
    SendMessageW(Toolbar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    for (i = 0; i < REINSERT_COUNT; i++)
    {
        WCHAR Text[32];
        TBBUTTON Button = { 0 };

        wcscpy(Text, ReinsertNames[i]);
        Button.idCommand = 100 + i;
        Button.fsState = TBSTATE_ENABLED;
        Button.fsStyle = BTNS_BUTTON | BTNS_AUTOSIZE;
        Button.iString = (INT_PTR)Text;
        SendMessageW(Toolbar, TB_ADDBUTTONSW, 1, (LPARAM)&Button);
        memset(Text, 0xAA, sizeof(Text));
    }
    return Toolbar;
}

static void TestButtonReinsert(BOOL v6)
{
    UINT Round, i;
    const char *Version = v6 ? "v6" : "v5";

    for (Round = 0; Round < 2; Round++)
    {
        BOOL Wide = Round == 0;
        TBBUTTON Saved[REINSERT_COUNT];
        HWND Toolbar = CreateReinsertToolbar();

        if (!Toolbar)
            return;

        for (i = 0; i < REINSERT_COUNT; i++)
        {
            memset(&Saved[i], 0, sizeof(Saved[i]));
            SendMessageW(Toolbar, TB_GETBUTTON, i, (LPARAM)&Saved[i]);
            /* R-42 W1, v5 and v6 */
            ok(!IS_INTRESOURCE(Saved[i].iString), "%s: TB_GETBUTTON %u: iString 0x%Ix is not a pointer\n",
               Version, i, (ULONG_PTR)Saved[i].iString);
        }
        for (i = 0; i < REINSERT_COUNT; i++)
            SendMessageW(Toolbar, TB_DELETEBUTTON, 0, 0);
        for (i = 0; i < REINSERT_COUNT; i++)
            SendMessageW(Toolbar, Wide ? TB_INSERTBUTTONW : TB_INSERTBUTTONA, i, (LPARAM)&Saved[i]);

        for (i = 0; i < REINSERT_COUNT; i++)
        {
            WCHAR Text[100] = { 0 };
            LRESULT Length = SendMessageW(Toolbar, TB_GETBUTTONTEXTW, 100 + i, (LPARAM)Text);

            if (!Wide)
            {
                /* R-42 W3, v5 and v6: one space, length 1, 7 of 7 */
                ok(Length == 1 && !wcscmp(Text, L" "), "%s ANSI insert, button %u: length %Id \"%ls\", expected one space\n",
                   Version, i, Length, Text);
            }
            else if (!v6)
            {
                /* R-42 W2, v5: the original text, 7 of 7 */
                ok(!wcscmp(Text, ReinsertNames[i]), "%s wide insert, button %u: \"%ls\", expected \"%ls\"\n",
                   Version, i, Text, ReinsertNames[i]);
            }
            else if (IsReactOS())
            {
                /* our own guarantee, Windows reads freed memory here (R-42 W2, v6) */
                ok(!wcscmp(Text, ReinsertNames[i]), "%s wide insert, button %u: \"%ls\", expected \"%ls\"\n",
                   Version, i, Text, ReinsertNames[i]);
            }
            else
            {
                skip("v6 wide insert of a deleted button's text: Windows reads freed memory (R-42 W2)\n");
            }
        }
        DestroyWindow(Toolbar);
    }
}

START_TEST(toolbarv6)
{
    HANDLE hV5ActCtx;

    LoadLibraryW(L"comctl32.dll");

    TestButtonReinsert(TRUE);
    TestVersionMessage();
    TestSetButtonSize();
    TestPadding();
    TestButtonSpacing();
    TestToolbarChildNotify(TRUE);

    hV5ActCtx = _CreateV5ActCtx();
    ok (hV5ActCtx != INVALID_HANDLE_VALUE, "CreateActCtxW failed\n");
    if (hV5ActCtx)
    {
        ULONG_PTR cookie;
        BOOL bActivated = ActivateActCtx(hV5ActCtx, &cookie);
        if (bActivated)
        {
            TestV5VersionMessage();
            TestButtonReinsert(FALSE);
            TestToolbarChildNotify(FALSE);
            DeactivateActCtx(0, cookie);
        }
    }
}
