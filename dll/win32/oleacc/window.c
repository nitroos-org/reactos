/*
 * Copyright 2014 Piotr Caban for CodeWeavers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#define COBJMACROS

#include "oleacc_private.h"
#include "commctrl.h"

#include "wine/debug.h"
#include "wine/heap.h"

WINE_DEFAULT_DEBUG_CHANNEL(oleacc);

typedef struct {
    IAccessible IAccessible_iface;
    IOleWindow IOleWindow_iface;
    IEnumVARIANT IEnumVARIANT_iface;
    IServiceProvider IServiceProvider_iface;

    LONG ref;

    HWND hwnd;
    int part;       /* PART_WINDOW for the window object, else the number of the part */
    ULONG pos;      /* position of the IEnumVARIANT */
} Window;

static const IAccessibleVtbl WindowVtbl;
static const IOleWindowVtbl WindowOleWindowVtbl;
static const IEnumVARIANTVtbl WindowEnumVARIANTVtbl;
static const IServiceProviderVtbl WindowServiceProviderVtbl;

static HRESULT create_object(HWND hwnd, int part, const IID *iid, void **obj);

static inline Window* impl_from_Window(IAccessible *iface)
{
    return CONTAINING_RECORD(iface, Window, IAccessible_iface);
}

static HRESULT WINAPI Window_QueryInterface(IAccessible *iface, REFIID riid, void **ppv)
{
    Window *This = impl_from_Window(iface);

    TRACE("(%p)->(%s %p)\n", This, debugstr_guid(riid), ppv);

    if(IsEqualIID(riid, &IID_IAccessible) ||
            IsEqualIID(riid, &IID_IDispatch) ||
            IsEqualIID(riid, &IID_IUnknown)) {
        *ppv = iface;
    }else if(IsEqualIID(riid, &IID_IOleWindow)) {
        *ppv = &This->IOleWindow_iface;
    }else if(IsEqualIID(riid, &IID_IEnumVARIANT)) {
        *ppv = &This->IEnumVARIANT_iface;
    }else if(IsEqualIID(riid, &IID_IServiceProvider)) {
        *ppv = &This->IServiceProvider_iface;
    }else {
        WARN("no interface: %s\n", debugstr_guid(riid));
        *ppv = NULL;
        return E_NOINTERFACE;
    }

    IAccessible_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI Window_AddRef(IAccessible *iface)
{
    Window *This = impl_from_Window(iface);
    ULONG ref = InterlockedIncrement(&This->ref);

    TRACE("(%p) ref = %lu\n", This, ref);
    return ref;
}

static ULONG WINAPI Window_Release(IAccessible *iface)
{
    Window *This = impl_from_Window(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    TRACE("(%p) ref = %lu\n", This, ref);

    if(!ref)
        heap_free(This);
    return ref;
}

static HRESULT WINAPI Window_GetTypeInfoCount(IAccessible *iface, UINT *pctinfo)
{
    Window *This = impl_from_Window(iface);
    FIXME("(%p)->(%p)\n", This, pctinfo);
    return E_NOTIMPL;
}

static HRESULT WINAPI Window_GetTypeInfo(IAccessible *iface,
        UINT iTInfo, LCID lcid, ITypeInfo **ppTInfo)
{
    Window *This = impl_from_Window(iface);
    FIXME("(%p)->(%u %lx %p)\n", This, iTInfo, lcid, ppTInfo);
    return E_NOTIMPL;
}

static HRESULT WINAPI Window_GetIDsOfNames(IAccessible *iface, REFIID riid,
        LPOLESTR *rgszNames, UINT cNames, LCID lcid, DISPID *rgDispId)
{
    Window *This = impl_from_Window(iface);
    FIXME("(%p)->(%s %p %u %lx %p)\n", This, debugstr_guid(riid),
            rgszNames, cNames, lcid, rgDispId);
    return E_NOTIMPL;
}

static HRESULT WINAPI Window_Invoke(IAccessible *iface, DISPID dispIdMember,
        REFIID riid, LCID lcid, WORD wFlags, DISPPARAMS *pDispParams,
        VARIANT *pVarResult, EXCEPINFO *pExcepInfo, UINT *puArgErr)
{
    Window *This = impl_from_Window(iface);
    FIXME("(%p)->(%lx %s %lx %x %p %p %p %p)\n", This, dispIdMember, debugstr_guid(riid),
            lcid, wFlags, pDispParams, pVarResult, pExcepInfo, puArgErr);
    return E_NOTIMPL;
}

/*
 * The window object (OBJID_WINDOW) and the seven parts that it serves: the system menu, the title bar, the menu bar,
 * the client area, the two scroll bars and the size grip (OBJID_SYSMENU, OBJID_TITLEBAR, OBJID_MENU, OBJID_CLIENT,
 * OBJID_VSCROLL, OBJID_HSCROLL, OBJID_SIZEGRIP). What is here was measured on Windows 10 with the probes wo*.c.
 * The parts are simple objects: their own children (the items of the menus, the buttons of the title bar, the five
 * elements of a scroll bar) are not served.
 */

enum { PART_SYSMENU, PART_TITLEBAR, PART_MENUBAR, PART_CLIENT, PART_VSCROLL, PART_HSCROLL, PART_SIZEGRIP, PART_COUNT };

#define PART_WINDOW (-1)
#define MAX_TITLE_LEN 4096

static const struct
{
    const WCHAR *name;
    const WCHAR *desc;
    const WCHAR *shortcut;      /* when the part is there */
    LONG role;
    BOOL value;                 /* the title of the window (title bar) or the position (scroll bars) */
} part_data[PART_COUNT] =
{
    { L"System",      L"Contains commands to manipulate the window",                           L"Alt+Space", ROLE_SYSTEM_MENUBAR,   FALSE },
    { NULL,           L"Displays the name of the window and contains controls to manipulate it", NULL,      ROLE_SYSTEM_TITLEBAR, TRUE },
    { L"Application", L"Contains commands to manipulate the current view or document",         L"Alt",       ROLE_SYSTEM_MENUBAR,   FALSE },
    { NULL,           NULL,                                                                    NULL,         ROLE_SYSTEM_CLIENT,    FALSE },
    { L"Vertical",    L"Used to change the vertical viewing area",                             NULL,         ROLE_SYSTEM_SCROLLBAR, TRUE },
    { L"Horizontal",  L"Used to change the horizontal viewing area",                           NULL,         ROLE_SYSTEM_SCROLLBAR, TRUE },
    { L"Size box",    L"Can be used to resize a window's width and height",                    NULL,         ROLE_SYSTEM_GRIP,      FALSE },
};

static BOOL is_self(VARIANT id)
{
    return V_VT(&id) == VT_I4 && V_I4(&id) == CHILDID_SELF;
}

static HRESULT get_client_object(HWND hwnd, IAccessible **acc)
{
    return AccessibleObjectFromWindow(hwnd, OBJID_CLIENT, &IID_IAccessible, (void **)acc);
}

static HRESULT dispatch_of(IAccessible *acc, IDispatch **disp)
{
    HRESULT hr = IAccessible_QueryInterface(acc, &IID_IDispatch, (void **)disp);
    IAccessible_Release(acc);
    return hr;
}

static BOOL rect_valid(const RECT *rc)
{
    return rc->right > rc->left && rc->bottom > rc->top;
}

/* Whether the part is there, and where (screen coordinates). A part that is not there has no rectangle. */
static BOOL get_part_rect(HWND hwnd, int part, RECT *rc)
{
    DWORD style = GetWindowLongW(hwnd, GWL_STYLE);
    BOOL caption = (style & WS_CAPTION) == WS_CAPTION;
    RECT wr, client;
    POINT pt;

    SetRectEmpty(rc);
    if (!GetWindowRect(hwnd, &wr))
        return FALSE;

    switch (part)
    {
    case PART_SYSMENU:
    {
        WINDOWINFO wi = { sizeof(wi) };
        MENUBARINFO mbi = { sizeof(mbi) };

        if (!caption || !(style & WS_SYSMENU))
            return FALSE;
        if (GetMenuBarInfo(hwnd, OBJID_SYSMENU, 0, &mbi) && rect_valid(&mbi.rcBar))
        {
            *rc = mbi.rcBar;
            return TRUE;
        }
        if (!GetWindowInfo(hwnd, &wi))
            return FALSE;
        SetRect(rc, wr.left + wi.cxWindowBorders, wr.top + wi.cyWindowBorders,
                wr.left + wi.cxWindowBorders + GetSystemMetrics(SM_CXSMSIZE),
                wr.top + wi.cyWindowBorders + GetSystemMetrics(SM_CYSMSIZE));
        return TRUE;
    }
    case PART_TITLEBAR:
    {
        TITLEBARINFO tbi = { sizeof(tbi) };
        RECT sys;

        if (!caption || !GetTitleBarInfo(hwnd, &tbi) || !rect_valid(&tbi.rcTitleBar))
            return FALSE;
        *rc = tbi.rcTitleBar;
        /* Windows reaches over the icon by 6 pixels, and with a sizing frame up to the thin frame */
        if (get_part_rect(hwnd, PART_SYSMENU, &sys))
            rc->left = sys.right - 6;
        if (style & WS_THICKFRAME)
            rc->top -= GetSystemMetrics(SM_CYSIZEFRAME) - GetSystemMetrics(SM_CYFIXEDFRAME);
        return TRUE;
    }
    case PART_MENUBAR:
    {
        MENUBARINFO mbi = { sizeof(mbi) };

        if ((style & WS_CHILD) || IsIconic(hwnd) || !GetMenu(hwnd))
            return FALSE;
        if (!GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi) || !rect_valid(&mbi.rcBar))
            return FALSE;
        *rc = mbi.rcBar;
        return TRUE;
    }
    case PART_CLIENT:
        if (!GetClientRect(hwnd, &client))
            return FALSE;
        pt.x = client.left; pt.y = client.top;
        ClientToScreen(hwnd, &pt);
        SetRect(rc, pt.x, pt.y, pt.x + client.right - client.left, pt.y + client.bottom - client.top);
        return TRUE;
    case PART_VSCROLL:
    case PART_HSCROLL:
    {
        SCROLLBARINFO sbi = { sizeof(sbi) };

        if (!(style & (part == PART_VSCROLL ? WS_VSCROLL : WS_HSCROLL)))
            return FALSE;
        if (!GetScrollBarInfo(hwnd, part == PART_VSCROLL ? OBJID_VSCROLL : OBJID_HSCROLL, &sbi) ||
                (sbi.rgstate[0] & STATE_SYSTEM_INVISIBLE) || !rect_valid(&sbi.rcScrollBar))
            return FALSE;
        *rc = sbi.rcScrollBar;
        return TRUE;
    }
    case PART_SIZEGRIP:
    {
        RECT v, h;

        if (!get_part_rect(hwnd, PART_VSCROLL, &v) || !get_part_rect(hwnd, PART_HSCROLL, &h))
            return FALSE;
        SetRect(rc, v.left, h.top, v.right, h.bottom);
        return TRUE;
    }
    }
    return FALSE;
}

static BOOL part_there(HWND hwnd, int part)
{
    RECT rc;
    if (part == PART_CLIENT)
        return TRUE;
    return get_part_rect(hwnd, part, &rc);
}

static HRESULT create_part(HWND hwnd, int part, IDispatch **disp)
{
    IAccessible *acc;
    HRESULT hr;

    if (part == PART_CLIENT)
        hr = get_client_object(hwnd, &acc);
    else
        hr = create_object(hwnd, part, &IID_IAccessible, (void **)&acc);
    if (FAILED(hr))
        return hr;
    return dispatch_of(acc, disp);
}

static HRESULT create_sibling(HWND hwnd, IDispatch **disp)
{
    IAccessible *acc;
    HRESULT hr = create_window_object(hwnd, &IID_IAccessible, (void **)&acc);
    if (FAILED(hr))
        return hr;
    return dispatch_of(acc, disp);
}

static HRESULT return_object(IDispatch *disp, VARIANT *v)
{
    V_VT(v) = VT_DISPATCH;
    V_DISPATCH(v) = disp;
    return S_OK;
}

static HRESULT return_bstr(const WCHAR *str, BSTR *out)
{
    *out = NULL;
    if (!str)
        return S_FALSE;
    *out = SysAllocString(str);
    return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT window_text(HWND hwnd, BSTR *out)
{
    WCHAR *buf;
    int len;

    *out = NULL;
    len = GetWindowTextLengthW(hwnd);
    if (len <= 0)
        return S_FALSE;
    if (len > MAX_TITLE_LEN)
        len = MAX_TITLE_LEN;
    buf = heap_alloc((len + 1) * sizeof(WCHAR));
    if (!buf)
        return E_OUTOFMEMORY;
    len = GetWindowTextW(hwnd, buf, len + 1);
    buf[len] = 0;
    if (!len)
    {
        heap_free(buf);
        return S_FALSE;
    }
    *out = SysAllocStringLen(buf, len);
    heap_free(buf);
    return *out ? S_OK : E_OUTOFMEMORY;
}

/* the position of a scroll bar of the window as a percentage, the way the scroll bar controls give it */
static void scroll_position(HWND hwnd, int bar, WCHAR *buf)
{
    SCROLLINFO si = { sizeof(si), SIF_RANGE | SIF_PAGE | SIF_POS };
    unsigned num, denom;
    int pct = 0;

    if (GetScrollInfo(hwnd, bar, &si))
    {
        num = ((unsigned)si.nPos - (unsigned)si.nMin) * 100u;
        denom = (unsigned)si.nMax - (unsigned)si.nMin;
        if (si.nPage)
            denom = denom - si.nPage + 1u;
        if ((int)denom == -1)
            pct = (int)(0u - num);
        else if (denom)
            pct = (int)num / (int)denom;
    }
    wsprintfW(buf, L"%d", pct);
}

/*
 * The elements of the parts: the five buttons of the title bar (IME, minimize, maximize, context help, close), the five
 * elements of a scroll bar (line up, page up, position, page down, line down), the items of the menu bar and the one item
 * of the system menu. They are the children of the part, with the child ids 1 to n. What they report and do was measured
 * on Windows 10. A window can change between two calls, so an id is checked against the count of the moment and
 * nothing about the window is kept in the object.
 */

enum { TB_IME = 1, TB_MIN, TB_MAX, TB_HELP, TB_CLOSE };
enum { SB_LINE_BEFORE = 1, SB_PAGE_BEFORE, SB_THUMB, SB_PAGE_AFTER, SB_LINE_AFTER };

#define MAX_ELEM_TEXT 4096
#define ELEM_STATE_BITS (STATE_SYSTEM_UNAVAILABLE | STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_PRESSED)

struct elem
{
    WCHAR name[MAX_ELEM_TEXT + 1];
    const WCHAR *desc;              /* NULL: S_FALSE */
    WCHAR shortcut[16];             /* empty: S_FALSE */
    const WCHAR *default_action;    /* NULL: DISP_E_MEMBERNOTFOUND */
    HRESULT value_hr;               /* the value is never given: DISP_E_MEMBERNOTFOUND or S_FALSE */
    LONG role;
    LONG state;
    RECT rc;
    BOOL has_rect;
};

static BOOL part_has_elements(int part)
{
    return part == PART_SYSMENU || part == PART_TITLEBAR || part == PART_MENUBAR || part == PART_VSCROLL || part == PART_HSCROLL;
}

/* whether the child id names an element of this part (the range is checked by get_elem) */
static BOOL elem_id(const Window *This, VARIANT v, LONG *id)
{
    if (!part_has_elements(This->part) || V_VT(&v) != VT_I4 || V_I4(&v) <= 0)
        return FALSE;
    *id = V_I4(&v);
    return TRUE;
}

static LONG part_element_count(HWND hwnd, int part)
{
    HMENU menu;
    int n;

    switch (part)
    {
    case PART_TITLEBAR:
    case PART_VSCROLL:
    case PART_HSCROLL:
        return 5;
    case PART_SYSMENU:
        return part_there(hwnd, PART_SYSMENU) ? 1 : 0;
    case PART_MENUBAR:
        if (!part_there(hwnd, PART_MENUBAR) || !(menu = GetMenu(hwnd)))
            return 0;
        n = GetMenuItemCount(menu);
        return n > 0 ? n : 0;
    }
    return 0;
}

/* the states of the five buttons, indexed like the elements; IME is never there */
static void title_button_states(HWND hwnd, LONG st[6])
{
    TITLEBARINFO tbi = { sizeof(tbi) };
    int i;

    for (i = 1; i <= 5; i++)
        st[i] = STATE_SYSTEM_INVISIBLE;
    if (!part_there(hwnd, PART_TITLEBAR) || !GetTitleBarInfo(hwnd, &tbi))
        return;
    st[TB_MIN] = tbi.rgstate[2] & ELEM_STATE_BITS;
    st[TB_MAX] = tbi.rgstate[3] & ELEM_STATE_BITS;
    st[TB_HELP] = tbi.rgstate[4] & ELEM_STATE_BITS;
    st[TB_CLOSE] = tbi.rgstate[5] & ELEM_STATE_BITS;
}

/* the buttons that are there, from the right edge of the title bar: close, help, maximize, minimize */
static void title_button_rects(HWND hwnd, const LONG st[6], RECT rc[6])
{
    static const int order[] = { TB_CLOSE, TB_HELP, TB_MAX, TB_MIN };
    RECT bar;
    LONG right, width;
    int i;

    memset(rc, 0, sizeof(RECT) * 6);
    if (!get_part_rect(hwnd, PART_TITLEBAR, &bar))
        return;
    width = GetSystemMetrics(GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW ? SM_CXSMSIZE : SM_CXSIZE);
    right = bar.right;
    for (i = 0; i < 4; i++)
    {
        if (st[order[i]] & STATE_SYSTEM_INVISIBLE)
            continue;
        SetRect(&rc[order[i]], right - width, bar.top, right, bar.bottom);
        right -= width;
    }
}

/* the states and rectangles of the five elements of a scroll bar */
static void scroll_elements(HWND hwnd, int part, LONG st[6], RECT rc[6])
{
    SCROLLBARINFO sbi = { sizeof(sbi) };
    BOOL vert = part == PART_VSCROLL;
    LONG lo, hi, dxy, thumb_lo, thumb_hi;
    RECT bar;
    int i;

    memset(rc, 0, sizeof(RECT) * 6);
    for (i = 1; i <= 5; i++)
        st[i] = STATE_SYSTEM_INVISIBLE;
    if (!(GetWindowLongW(hwnd, GWL_STYLE) & (vert ? WS_VSCROLL : WS_HSCROLL)) ||
            !GetScrollBarInfo(hwnd, vert ? OBJID_VSCROLL : OBJID_HSCROLL, &sbi) ||
            (sbi.rgstate[0] & STATE_SYSTEM_INVISIBLE) || !rect_valid(&sbi.rcScrollBar))
        return;
    bar = sbi.rcScrollBar;

    for (i = 1; i <= 5; i++)
        st[i] = sbi.rgstate[i] & ELEM_STATE_BITS;
    /* the page elements are as unavailable as the arrow next to them */
    st[SB_PAGE_BEFORE] |= st[SB_LINE_BEFORE] & STATE_SYSTEM_UNAVAILABLE;
    st[SB_PAGE_AFTER] |= st[SB_LINE_AFTER] & STATE_SYSTEM_UNAVAILABLE;
    if ((st[SB_LINE_BEFORE] & st[SB_LINE_AFTER]) & STATE_SYSTEM_UNAVAILABLE)
    {
        /* both arrows disabled: what is between them is neither there nor usable */
        for (i = SB_PAGE_BEFORE; i <= SB_PAGE_AFTER; i++)
            st[i] = STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_UNAVAILABLE;
    }
    else if (sbi.rgstate[0] & STATE_SYSTEM_UNAVAILABLE)
    {
        /* nothing to scroll: nothing is there */
        for (i = 1; i <= 5; i++)
            st[i] = STATE_SYSTEM_INVISIBLE;
        return;
    }

    lo = vert ? bar.top : bar.left;
    hi = vert ? bar.bottom : bar.right;
    dxy = sbi.dxyLineButton;
    if (dxy < 0 || 2 * dxy > hi - lo)
        dxy = (hi - lo) / 2;
    thumb_lo = lo + sbi.xyThumbTop;
    thumb_hi = lo + sbi.xyThumbBottom;
    if (thumb_lo < lo + dxy) thumb_lo = lo + dxy;
    if (thumb_hi > hi - dxy) thumb_hi = hi - dxy;
    if (thumb_hi < thumb_lo) thumb_hi = thumb_lo;

#define SETR(i, a, b) do { if (vert) SetRect(&rc[i], bar.left, a, bar.right, b); else SetRect(&rc[i], a, bar.top, b, bar.bottom); } while (0)
    SETR(SB_LINE_BEFORE, lo, lo + dxy);
    SETR(SB_PAGE_BEFORE, lo + dxy, thumb_lo);
    SETR(SB_THUMB, thumb_lo, thumb_hi);
    SETR(SB_PAGE_AFTER, thumb_hi, hi - dxy);
    SETR(SB_LINE_AFTER, hi - dxy, hi);
#undef SETR
    for (i = 1; i <= 5; i++)
        if (!rect_valid(&rc[i]))
            st[i] |= STATE_SYSTEM_INVISIBLE;
}

/* the name of a menu item without its mnemonic marker, and the mnemonic */
static void menu_text(HMENU menu, UINT pos, WCHAR *name, WCHAR *mnemonic)
{
    WCHAR *raw;
    int len, i, o = 0;

    name[0] = 0;
    *mnemonic = 0;
    len = GetMenuStringW(menu, pos, NULL, 0, MF_BYPOSITION);
    if (len <= 0)
        return;
    if (len > MAX_ELEM_TEXT)
        len = MAX_ELEM_TEXT;
    raw = heap_alloc((len + 1) * sizeof(WCHAR));
    if (!raw)
        return;
    len = GetMenuStringW(menu, pos, raw, len + 1, MF_BYPOSITION);
    for (i = 0; i < len && raw[i] != '\t'; i++)
    {
        if (raw[i] == '&')
        {
            if (raw[i + 1] == '&') { name[o++] = '&'; i++; }
            else if (!*mnemonic && raw[i + 1]) *mnemonic = raw[i + 1];
            continue;
        }
        name[o++] = raw[i];
    }
    name[o] = 0;
    heap_free(raw);
}

/* the element of the part, or E_INVALIDARG when the part has no such element at this moment */
static HRESULT get_elem(Window *This, LONG id, struct elem *e)
{
    HWND hwnd = This->hwnd;
    LONG st[6];
    RECT rc[6];

    memset(e, 0, sizeof(*e));
    e->value_hr = DISP_E_MEMBERNOTFOUND;
    if (id < 1 || id > part_element_count(hwnd, This->part))
        return E_INVALIDARG;

    switch (This->part)
    {
    case PART_TITLEBAR:
    {
        static const WCHAR *const names[] = { NULL, L"IME", L"Minimize", L"Maximize", L"Context help", L"Close" };
        static const WCHAR *const descs[] = { NULL, L"Brings up the keyboard when pressed", L"Moves the window out of the way",
            L"Makes the window full screen", L"Enters or leaves context sensitive help mode", L"Closes the window" };
        const WCHAR *name = names[id], *desc = descs[id];

        title_button_states(hwnd, st);
        title_button_rects(hwnd, st, rc);
        /* the button that restores shows what it does: a minimized window has it in place of minimize, a maximized one in place of maximize */
        if ((id == TB_MIN && IsIconic(hwnd)) || (id == TB_MAX && IsZoomed(hwnd)))
        {
            name = L"Restore";
            desc = L"Puts a minimized or maximized window back to normal";
        }
        lstrcpyW(e->name, name);
        e->desc = desc;
        e->value_hr = S_FALSE;
        e->role = ROLE_SYSTEM_PUSHBUTTON;
        e->default_action = id == TB_IME ? NULL : L"Press";
        e->state = st[id];
        if (!(st[id] & STATE_SYSTEM_INVISIBLE) && rect_valid(&rc[id]))
        {
            e->has_rect = TRUE;
            e->rc = rc[id];
        }
        return S_OK;
    }
    case PART_VSCROLL:
    case PART_HSCROLL:
    {
        static const WCHAR *const vnames[] = { NULL, L"Line up", L"Page up", L"Position", L"Page down", L"Line down" };
        static const WCHAR *const hnames[] = { NULL, L"Column left", L"Page left", L"Position", L"Page right", L"Column right" };
        static const WCHAR *const vdescs[] = { NULL, L"Moves the vertical position up one line", L"Moves the vertical position up a couple of lines",
            L"Indicates the current vertical position, and can be dragged to change it directly",
            L"Moves the vertical position down a couple of lines", L"Moves the vertical position down one line" };
        static const WCHAR *const hdescs[] = { NULL, L"Moves the horizontal position left one column", L"Moves the horizontal position left a couple of columns",
            L"Indicates the current horizontal position, and can be dragged to change it directly",
            L"Moves the horizontal position right a couple of columns", L"Moves the horizontal position right one column" };
        BOOL vert = This->part == PART_VSCROLL;

        scroll_elements(hwnd, This->part, st, rc);
        lstrcpyW(e->name, vert ? vnames[id] : hnames[id]);
        e->desc = vert ? vdescs[id] : hdescs[id];
        e->role = id == SB_THUMB ? ROLE_SYSTEM_INDICATOR : ROLE_SYSTEM_PUSHBUTTON;
        e->default_action = id == SB_THUMB ? NULL : L"Press";
        e->state = st[id];
        if (!(st[id] & STATE_SYSTEM_INVISIBLE))
        {
            e->has_rect = TRUE;
            e->rc = rc[id];
        }
        return S_OK;
    }
    case PART_MENUBAR:
    {
        HMENU menu = GetMenu(hwnd);
        MENUITEMINFOW mii = { sizeof(mii), MIIM_STATE };
        WCHAR mnemonic;

        if (!menu)
            return E_INVALIDARG;
        menu_text(menu, id - 1, e->name, &mnemonic);
        if (mnemonic)
            wsprintfW(e->shortcut, L"Alt+%c", (WCHAR)(mnemonic >= 'A' && mnemonic <= 'Z' ? mnemonic + 32 : mnemonic));
        e->value_hr = S_FALSE;
        e->role = ROLE_SYSTEM_MENUITEM;
        e->state = STATE_SYSTEM_FOCUSABLE;
        if (GetMenuItemInfoW(menu, id - 1, TRUE, &mii) && (mii.fState & (MFS_GRAYED | MFS_DISABLED)))
            e->state |= STATE_SYSTEM_UNAVAILABLE;
        if (GetMenuItemRect(hwnd, menu, id - 1, &e->rc) && rect_valid(&e->rc))
            e->has_rect = TRUE;
        return S_OK;
    }
    case PART_SYSMENU:
        lstrcpyW(e->name, L"System");
        lstrcpyW(e->shortcut, L"Alt+Space");
        e->value_hr = S_FALSE;
        e->role = ROLE_SYSTEM_MENUITEM;
        e->state = STATE_SYSTEM_FOCUSABLE | STATE_SYSTEM_HASPOPUP;
        e->has_rect = get_part_rect(hwnd, PART_SYSMENU, &e->rc);
        return S_OK;
    }
    return E_INVALIDARG;
}

static BOOL elem_visible(Window *This, LONG id)
{
    struct elem e;

    return SUCCEEDED(get_elem(This, id, &e)) && !(e.state & STATE_SYSTEM_INVISIBLE);
}

/* the neighbour element that is visible; when none of the elements is visible, the plain neighbour */
static LONG elem_neighbour(Window *This, LONG from, BOOL next)
{
    LONG count = part_element_count(This->hwnd, This->part), i;
    BOOL any = FALSE;

    for (i = 1; i <= count && !any; i++)
        any = elem_visible(This, i);
    for (i = from + (next ? 1 : -1); i >= 1 && i <= count; i += next ? 1 : -1)
        if (!any || elem_visible(This, i))
            return i;
    return 0;
}

/* id 0: from the part itself (first and last child), else from an element; the result is VT_I4 or empty */
static HRESULT elem_navigate(Window *This, LONG navDir, LONG id, VARIANT *pvarEnd)
{
    LONG count = part_element_count(This->hwnd, This->part), to = 0;
    BOOL horizontal = This->part == PART_TITLEBAR || This->part == PART_HSCROLL || This->part == PART_MENUBAR;
    BOOL vertical = This->part == PART_VSCROLL;

    V_VT(pvarEnd) = VT_EMPTY;
    if (id)
    {
        struct elem e;
        HRESULT hr = get_elem(This, id, &e);

        if (FAILED(hr))
            return hr;
        if (navDir == NAVDIR_NEXT || (navDir == NAVDIR_RIGHT && horizontal) || (navDir == NAVDIR_DOWN && vertical))
            to = elem_neighbour(This, id, TRUE);
        else if (navDir == NAVDIR_PREVIOUS || (navDir == NAVDIR_LEFT && horizontal) || (navDir == NAVDIR_UP && vertical))
            to = elem_neighbour(This, id, FALSE);
    }
    else if (navDir == NAVDIR_FIRSTCHILD || navDir == NAVDIR_LASTCHILD)
    {
        BOOL first = navDir == NAVDIR_FIRSTCHILD;

        if (count)
        {
            /* the first or last visible one; when none is, the first or last of all */
            to = elem_neighbour(This, first ? 0 : count + 1, first);
        }
    }
    if (!to)
        return S_FALSE;
    V_VT(pvarEnd) = VT_I4;
    V_I4(pvarEnd) = to;
    return S_OK;
}

/* the default action of an element: a plain message to the window, what Windows sends for it */
static HRESULT elem_do_default_action(Window *This, LONG id)
{
    struct elem e;
    HRESULT hr = get_elem(This, id, &e);
    WPARAM code;

    if (FAILED(hr))
        return hr;
    if (!e.default_action)
        return DISP_E_MEMBERNOTFOUND;
    if (This->part == PART_TITLEBAR)
    {
        /* a button that is not there does nothing (the context help one is the only one measured that way) */
        if (e.state & STATE_SYSTEM_INVISIBLE)
            return S_FALSE;
        switch (id)
        {
        case TB_MIN: code = IsIconic(This->hwnd) ? SC_RESTORE : SC_MINIMIZE; break;
        case TB_MAX: code = IsZoomed(This->hwnd) ? SC_RESTORE : SC_MAXIMIZE; break;
        case TB_HELP: return S_FALSE;
        default: code = SC_CLOSE; break;
        }
        return PostMessageW(This->hwnd, WM_SYSCOMMAND, code, 0) ? S_OK : E_FAIL;
    }
    if (This->part == PART_VSCROLL || This->part == PART_HSCROLL)
    {
        /* Windows sends the message also when the element is not visible */
        switch (id)
        {
        case SB_LINE_BEFORE: code = SB_LINEUP; break;
        case SB_PAGE_BEFORE: code = SB_PAGEUP; break;
        case SB_PAGE_AFTER: code = SB_PAGEDOWN; break;
        default: code = SB_LINEDOWN; break;
        }
        return PostMessageW(This->hwnd, This->part == PART_HSCROLL ? WM_HSCROLL : WM_VSCROLL, code, 0) ? S_OK : E_FAIL;
    }
    return DISP_E_MEMBERNOTFOUND;
}

/* the visible element at the point, 0 when there is none */
static LONG elem_at(Window *This, POINT pt)
{
    LONG count = part_element_count(This->hwnd, This->part), i;
    struct elem e;

    for (i = 1; i <= count; i++)
        if (SUCCEEDED(get_elem(This, i, &e)) && e.has_rect && PtInRect(&e.rc, pt))
            return i;
    return 0;
}

/* the element that a child id names; FALSE when the id is not one that this part has elements for */
static BOOL elem_lookup(Window *This, VARIANT v, struct elem *e, HRESULT *hr)
{
    LONG id;

    if (!elem_id(This, v, &id))
        return FALSE;
    *hr = IsWindow(This->hwnd) ? get_elem(This, id, e) : E_FAIL;
    return TRUE;
}

static HRESULT WINAPI Window_get_accParent(IAccessible *iface, IDispatch **ppdispParent)
{
    Window *This = impl_from_Window(iface);
    IAccessible *acc;
    HWND parent;
    HRESULT hr;

    TRACE("(%p)->(%p)\n", This, ppdispParent);

    *ppdispParent = NULL;
    if (!IsWindow(This->hwnd))
        return E_FAIL;
    if (This->part != PART_WINDOW)
    {
        hr = create_window_object(This->hwnd, &IID_IAccessible, (void **)&acc);
        return FAILED(hr) ? hr : dispatch_of(acc, ppdispParent);
    }
    parent = GetAncestor(This->hwnd, GA_PARENT);
    if (!parent)
        parent = GetDesktopWindow();
    hr = get_client_object(parent, &acc);
    return FAILED(hr) ? hr : dispatch_of(acc, ppdispParent);
}

static HRESULT WINAPI Window_get_accChildCount(IAccessible *iface, LONG *pcountChildren)
{
    Window *This = impl_from_Window(iface);

    TRACE("(%p)->(%p)\n", This, pcountChildren);

    *pcountChildren = This->part == PART_WINDOW ? PART_COUNT : part_element_count(This->hwnd, This->part);
    return S_OK;
}

static HRESULT WINAPI Window_get_accChild(IAccessible *iface,
        VARIANT varChildID, IDispatch **ppdispChild)
{
    Window *This = impl_from_Window(iface);
    LONG id;

    TRACE("(%p)->(%s %p)\n", This, debugstr_variant(&varChildID), ppdispChild);

    *ppdispChild = NULL;
    if (elem_id(This, varChildID, &id))
    {
        struct elem e;
        HRESULT hr = IsWindow(This->hwnd) ? get_elem(This, id, &e) : E_FAIL;

        if (FAILED(hr))
            return hr;
        /* the elements are no objects; only the one of the system menu has one (its popup), which is not served */
        return This->part == PART_SYSMENU ? E_NOTIMPL : S_FALSE;
    }
    /* the window object gives itself for CHILDID_SELF, the parts only answer with their own children */
    if (This->part == PART_WINDOW && is_self(varChildID))
    {
        IAccessible_AddRef(&This->IAccessible_iface);
        *ppdispChild = (IDispatch *)&This->IAccessible_iface;
        return S_OK;
    }
    return E_INVALIDARG;
}

static HRESULT WINAPI Window_get_accName(IAccessible *iface, VARIANT varID, BSTR *pszName)
{
    Window *This = impl_from_Window(iface);
    IAccessible *client;
    HRESULT hr;

    TRACE("(%p)->(%s %p)\n", This, debugstr_variant(&varID), pszName);

    *pszName = NULL;
    {
        struct elem e;
        HRESULT ehr;

        if (elem_lookup(This, varID, &e, &ehr))
        {
            if (FAILED(ehr))
                return ehr;
            return e.name[0] ? return_bstr(e.name, pszName) : S_FALSE;
        }
    }
    if (!is_self(varID))
        return E_INVALIDARG;
    if (!IsWindow(This->hwnd))
        return E_FAIL;
    if (This->part != PART_WINDOW && This->part != PART_CLIENT)
    {
        if (!part_there(This->hwnd, This->part) && This->part == PART_SIZEGRIP)
            return S_FALSE;
        return return_bstr(part_data[This->part].name, pszName);
    }
    hr = get_client_object(This->hwnd, &client);
    if (FAILED(hr))
        return hr;
    hr = IAccessible_get_accName(client, varID, pszName);
    IAccessible_Release(client);
    return hr;
}

static HRESULT WINAPI Window_get_accValue(IAccessible *iface, VARIANT varID, BSTR *pszValue)
{
    Window *This = impl_from_Window(iface);
    WCHAR buf[16];

    TRACE("(%p)->(%s %p)\n", This, debugstr_variant(&varID), pszValue);

    *pszValue = NULL;
    {
        struct elem e;
        HRESULT ehr;

        if (elem_lookup(This, varID, &e, &ehr))
        {
            if (FAILED(ehr))
                return ehr;
            return e.value_hr;
        }
    }
    if (!is_self(varID))
        return E_INVALIDARG;
    if (This->part == PART_TITLEBAR)
        return window_text(This->hwnd, pszValue);
    if (This->part == PART_VSCROLL || This->part == PART_HSCROLL)
    {
        scroll_position(This->hwnd, This->part == PART_VSCROLL ? SB_VERT : SB_HORZ, buf);
        return return_bstr(buf, pszValue);
    }
    return S_FALSE;
}

static HRESULT WINAPI Window_get_accDescription(IAccessible *iface,
        VARIANT varID, BSTR *pszDescription)
{
    Window *This = impl_from_Window(iface);

    TRACE("(%p)->(%s %p)\n", This, debugstr_variant(&varID), pszDescription);

    *pszDescription = NULL;
    {
        struct elem e;
        HRESULT ehr;

        if (elem_lookup(This, varID, &e, &ehr))
        {
            if (FAILED(ehr))
                return ehr;
            return e.desc ? return_bstr(e.desc, pszDescription) : S_FALSE;
        }
    }
    if (!is_self(varID))
        return E_INVALIDARG;
    if (This->part == PART_WINDOW || This->part == PART_CLIENT)
        return S_FALSE;
    if (This->part == PART_SIZEGRIP && !part_there(This->hwnd, This->part))
        return S_FALSE;
    return return_bstr(part_data[This->part].desc, pszDescription);
}

static HRESULT WINAPI Window_get_accRole(IAccessible *iface, VARIANT varID, VARIANT *pvarRole)
{
    Window *This = impl_from_Window(iface);

    TRACE("(%p)->(%s %p)\n", This, debugstr_variant(&varID), pvarRole);

    V_VT(pvarRole) = VT_EMPTY;
    {
        struct elem e;
        HRESULT ehr;

        if (elem_lookup(This, varID, &e, &ehr))
        {
            if (FAILED(ehr))
                return ehr;
            V_VT(pvarRole) = VT_I4;
            V_I4(pvarRole) = e.role;
            return S_OK;
        }
    }
    if (!is_self(varID))
        return E_INVALIDARG;
    V_VT(pvarRole) = VT_I4;
    V_I4(pvarRole) = This->part == PART_WINDOW ? ROLE_SYSTEM_WINDOW : part_data[This->part].role;
    return S_OK;
}

static LONG window_state(HWND hwnd)
{
    DWORD style = GetWindowLongW(hwnd, GWL_STYLE);
    GUITHREADINFO gti = { sizeof(gti) };
    LONG state = STATE_SYSTEM_FOCUSABLE;

    if (!IsWindowEnabled(hwnd))
        state |= STATE_SYSTEM_UNAVAILABLE;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd))
        state |= STATE_SYSTEM_INVISIBLE;
    if (style & WS_THICKFRAME)
        state |= STATE_SYSTEM_SIZEABLE;
    if ((style & WS_CAPTION) == WS_CAPTION)
        state |= STATE_SYSTEM_MOVEABLE;
    if (GetGUIThreadInfo(0, &gti) && gti.hwndFocus == hwnd)
        state |= STATE_SYSTEM_FOCUSED;
    return state;
}

static HRESULT WINAPI Window_get_accState(IAccessible *iface, VARIANT varID, VARIANT *pvarState)
{
    Window *This = impl_from_Window(iface);
    IAccessible *client;
    HRESULT hr;
    LONG state;

    TRACE("(%p)->(%s %p)\n", This, debugstr_variant(&varID), pvarState);

    V_VT(pvarState) = VT_EMPTY;
    {
        struct elem e;
        HRESULT ehr;

        if (elem_lookup(This, varID, &e, &ehr))
        {
            if (FAILED(ehr))
                return ehr;
            V_VT(pvarState) = VT_I4;
            V_I4(pvarState) = e.state;
            return S_OK;
        }
    }
    if (!is_self(varID))
        return E_INVALIDARG;
    if (!IsWindow(This->hwnd))
        return E_FAIL;

    switch (This->part)
    {
    case PART_WINDOW:
        state = window_state(This->hwnd);
        break;
    case PART_CLIENT:
        hr = get_client_object(This->hwnd, &client);
        if (FAILED(hr))
            return hr;
        hr = IAccessible_get_accState(client, varID, pvarState);
        IAccessible_Release(client);
        return hr;
    default:
        if (!part_there(This->hwnd, This->part))
            state = STATE_SYSTEM_INVISIBLE | (This->part == PART_SIZEGRIP ? STATE_SYSTEM_UNAVAILABLE : 0);
        else if (This->part == PART_SYSMENU || This->part == PART_TITLEBAR || This->part == PART_MENUBAR)
            state = STATE_SYSTEM_FOCUSABLE;
        else
        {
            SCROLLBARINFO sbi = { sizeof(sbi) };

            /* a scroll bar is unavailable when it is disabled */
            state = 0;
            if (This->part != PART_SIZEGRIP &&
                    GetScrollBarInfo(This->hwnd, This->part == PART_VSCROLL ? OBJID_VSCROLL : OBJID_HSCROLL, &sbi))
                state = sbi.rgstate[0] & STATE_SYSTEM_UNAVAILABLE;
        }
        break;
    }
    V_VT(pvarState) = VT_I4;
    V_I4(pvarState) = state;
    return S_OK;
}

static HRESULT WINAPI Window_get_accHelp(IAccessible *iface, VARIANT varID, BSTR *pszHelp)
{
    Window *This = impl_from_Window(iface);

    TRACE("(%p)->(%s %p)\n", This, debugstr_variant(&varID), pszHelp);

    *pszHelp = NULL;
    {
        struct elem e;
        HRESULT ehr;

        if (elem_lookup(This, varID, &e, &ehr))
        {
            if (FAILED(ehr))
                return ehr;
            return S_FALSE;
        }
    }
    if (!is_self(varID))
        return E_INVALIDARG;
    return This->part == PART_WINDOW ? DISP_E_MEMBERNOTFOUND : S_FALSE;
}

static HRESULT WINAPI Window_get_accHelpTopic(IAccessible *iface,
        BSTR *pszHelpFile, VARIANT varID, LONG *pidTopic)
{
    Window *This = impl_from_Window(iface);

    TRACE("(%p)->(%p %s %p)\n", This, pszHelpFile, debugstr_variant(&varID), pidTopic);

    *pszHelpFile = NULL;
    *pidTopic = 0;
    return S_FALSE;
}

static HRESULT WINAPI Window_get_accKeyboardShortcut(IAccessible *iface,
        VARIANT varID, BSTR *pszKeyboardShortcut)
{
    Window *This = impl_from_Window(iface);
    IAccessible *client;
    HRESULT hr;

    TRACE("(%p)->(%s %p)\n", This, debugstr_variant(&varID), pszKeyboardShortcut);

    *pszKeyboardShortcut = NULL;
    {
        struct elem e;
        HRESULT ehr;

        if (elem_lookup(This, varID, &e, &ehr))
        {
            if (FAILED(ehr))
                return ehr;
            return e.shortcut[0] ? return_bstr(e.shortcut, pszKeyboardShortcut) : S_FALSE;
        }
    }
    if (!is_self(varID))
        return E_INVALIDARG;
    if (This->part == PART_WINDOW)
    {
        hr = get_client_object(This->hwnd, &client);
        if (FAILED(hr))
            return hr;
        hr = IAccessible_get_accKeyboardShortcut(client, varID, pszKeyboardShortcut);
        IAccessible_Release(client);
        return hr;
    }
    if (This->part == PART_CLIENT || !part_there(This->hwnd, This->part))
        return S_FALSE;
    return return_bstr(part_data[This->part].shortcut, pszKeyboardShortcut);
}

static HRESULT WINAPI Window_get_accFocus(IAccessible *iface, VARIANT *pvarID)
{
    Window *This = impl_from_Window(iface);
    GUITHREADINFO gti = { sizeof(gti) };
    IAccessible *client;
    IDispatch *disp;
    HRESULT hr;

    TRACE("(%p)->(%p)\n", This, pvarID);

    V_VT(pvarID) = VT_EMPTY;
    if (This->part != PART_WINDOW || !GetGUIThreadInfo(0, &gti) || !gti.hwndFocus)
        return S_FALSE;
    /* the window itself or a window inside it has the focus: its client object is what has it */
    if (gti.hwndFocus != This->hwnd && !IsChild(This->hwnd, gti.hwndFocus))
        return S_FALSE;
    hr = get_client_object(This->hwnd, &client);
    if (FAILED(hr))
        return hr;
    hr = dispatch_of(client, &disp);
    return FAILED(hr) ? hr : return_object(disp, pvarID);
}

static HRESULT WINAPI Window_get_accSelection(IAccessible *iface, VARIANT *pvarID)
{
    Window *This = impl_from_Window(iface);

    TRACE("(%p)->(%p)\n", This, pvarID);

    V_VT(pvarID) = VT_EMPTY;
    return S_FALSE;
}

static HRESULT WINAPI Window_get_accDefaultAction(IAccessible *iface,
        VARIANT varID, BSTR *pszDefaultAction)
{
    Window *This = impl_from_Window(iface);

    TRACE("(%p)->(%s %p)\n", This, debugstr_variant(&varID), pszDefaultAction);

    *pszDefaultAction = NULL;
    {
        struct elem e;
        HRESULT ehr;

        if (elem_lookup(This, varID, &e, &ehr))
        {
            if (FAILED(ehr))
                return ehr;
            return e.default_action ? return_bstr(e.default_action, pszDefaultAction) : DISP_E_MEMBERNOTFOUND;
        }
    }
    if (!is_self(varID))
        return E_INVALIDARG;
    if (This->part == PART_WINDOW || This->part == PART_CLIENT || This->part == PART_SIZEGRIP)
        return S_FALSE;
    return DISP_E_MEMBERNOTFOUND;
}

static HRESULT WINAPI Window_accSelect(IAccessible *iface, LONG flagsSelect, VARIANT varID)
{
    Window *This = impl_from_Window(iface);

    TRACE("(%p)->(%lx %s)\n", This, flagsSelect, debugstr_variant(&varID));

    if (!is_self(varID))
        return E_INVALIDARG;
    if (flagsSelect != SELFLAG_TAKEFOCUS)
        return DISP_E_MEMBERNOTFOUND;
    if (!IsWindow(This->hwnd))
        return E_FAIL;
    SetFocus(This->hwnd);
    return S_OK;
}

static HRESULT WINAPI Window_accLocation(IAccessible *iface, LONG *pxLeft,
        LONG *pyTop, LONG *pcxWidth, LONG *pcyHeight, VARIANT varID)
{
    Window *This = impl_from_Window(iface);
    RECT rc;
    BOOL there;

    TRACE("(%p)->(%p %p %p %p %s)\n", This, pxLeft, pyTop, pcxWidth, pcyHeight, debugstr_variant(&varID));

    *pxLeft = *pyTop = *pcxWidth = *pcyHeight = 0;
    {
        struct elem e;
        HRESULT ehr;

        if (elem_lookup(This, varID, &e, &ehr))
        {
            if (FAILED(ehr))
                return ehr;
            if (!e.has_rect)
                return S_FALSE;
            *pxLeft = e.rc.left;
            *pyTop = e.rc.top;
            *pcxWidth = e.rc.right - e.rc.left;
            *pcyHeight = e.rc.bottom - e.rc.top;
            return S_OK;
        }
    }
    if (!is_self(varID))
        return E_INVALIDARG;
    if (!IsWindow(This->hwnd))
        return E_FAIL;
    if (This->part == PART_WINDOW)
        there = GetWindowRect(This->hwnd, &rc);
    else
        there = get_part_rect(This->hwnd, This->part, &rc);
    if (!there)
        return S_FALSE;
    *pxLeft = rc.left;
    *pyTop = rc.top;
    *pcxWidth = rc.right - rc.left;
    *pcyHeight = rc.bottom - rc.top;
    return S_OK;
}

/* the sibling window that a client sees next: the one below in the z-order (a new child window goes to the
   bottom, so that is the one created after); a window that is hidden is passed over */
static HWND sibling_window(HWND hwnd, BOOL next)
{
    UINT dir = next ? GW_HWNDNEXT : GW_HWNDPREV;
    HWND other = hwnd;

    while ((other = GetWindow(other, dir)))
        if (GetWindowLongW(other, GWL_STYLE) & WS_VISIBLE)
            break;
    return other;
}

static HRESULT nav_result(HRESULT hr, IDispatch *disp, VARIANT *pvarEnd)
{
    if (FAILED(hr))
        return hr;
    return return_object(disp, pvarEnd);
}

static HRESULT WINAPI Window_accNavigate(IAccessible *iface,
        LONG navDir, VARIANT varStart, VARIANT *pvarEnd)
{
    Window *This = impl_from_Window(iface);
    IDispatch *disp;
    HRESULT hr;
    HWND other;
    LONG id;
    int i;

    TRACE("(%p)->(%ld %s %p)\n", This, navDir, debugstr_variant(&varStart), pvarEnd);

    V_VT(pvarEnd) = VT_EMPTY;
    if (navDir < NAVDIR_MIN || navDir > NAVDIR_LASTCHILD || (!is_self(varStart) && !elem_id(This, varStart, &id)))
        return E_INVALIDARG;
    if (!IsWindow(This->hwnd))
        return E_FAIL;
    if (!is_self(varStart))
        return elem_navigate(This, navDir, id, pvarEnd);

    if (This->part == PART_WINDOW)
    {
        switch (navDir)
        {
        case NAVDIR_FIRSTCHILD:
        case NAVDIR_LASTCHILD:
            /* the first and the last part that is there; the client is always there */
            for (i = navDir == NAVDIR_FIRSTCHILD ? 0 : PART_COUNT - 1; i >= 0 && i < PART_COUNT;
                    i += navDir == NAVDIR_FIRSTCHILD ? 1 : -1)
                if (part_there(This->hwnd, i))
                    break;
            hr = create_part(This->hwnd, i, &disp);
            return nav_result(hr, disp, pvarEnd);
        case NAVDIR_NEXT:
        case NAVDIR_PREVIOUS:
            other = sibling_window(This->hwnd, navDir == NAVDIR_NEXT);
            if (!other)
                return S_FALSE;
            hr = create_sibling(other, &disp);
            return nav_result(hr, disp, pvarEnd);
        }
        /* up, down, left and right: the nearest sibling in that direction, not served */
        return S_FALSE;
    }

    switch (navDir)
    {
    case NAVDIR_NEXT:
    case NAVDIR_PREVIOUS:
        /* the next or previous part that is there; a part that is not there is passed over, but still has neighbours */
        for (i = This->part + (navDir == NAVDIR_NEXT ? 1 : -1); i >= 0 && i < PART_COUNT;
                i += navDir == NAVDIR_NEXT ? 1 : -1)
            if (part_there(This->hwnd, i))
                break;
        if (i < 0 || i >= PART_COUNT)
            return S_FALSE;
        hr = create_part(This->hwnd, i, &disp);
        return nav_result(hr, disp, pvarEnd);
    case NAVDIR_FIRSTCHILD:
    case NAVDIR_LASTCHILD:
        if (This->part == PART_CLIENT)
        {
            /* the child windows in z-order: the first is the one that was created first; hidden ones are passed over */
            other = GetWindow(This->hwnd, GW_CHILD);
            if (other && navDir == NAVDIR_LASTCHILD)
                other = GetWindow(other, GW_HWNDLAST);
            while (other && !(GetWindowLongW(other, GWL_STYLE) & WS_VISIBLE))
                other = GetWindow(other, navDir == NAVDIR_FIRSTCHILD ? GW_HWNDNEXT : GW_HWNDPREV);
            if (!other)
                return S_FALSE;
            hr = create_sibling(other, &disp);
            return nav_result(hr, disp, pvarEnd);
        }
        /* the popup of the system menu is the one child that is not served */
        if (This->part != PART_SYSMENU && part_has_elements(This->part))
            return elem_navigate(This, navDir, 0, pvarEnd);
        break;
    }
    return S_FALSE;
}

static HRESULT WINAPI Window_accHitTest(IAccessible *iface, LONG x, LONG y, VARIANT *v)
{
    Window *This = impl_from_Window(iface);
    static const int order[] = { PART_SYSMENU, PART_TITLEBAR, PART_MENUBAR, PART_VSCROLL, PART_HSCROLL,
                                 PART_SIZEGRIP, PART_CLIENT };
    IDispatch *disp;
    POINT pt = { x, y };
    RECT rc;
    HRESULT hr;
    int i;

    TRACE("(%p)->(%ld %ld %p)\n", This, x, y, v);

    V_VT(v) = VT_EMPTY;
    if (!IsWindow(This->hwnd))
        return E_FAIL;
    if (This->part != PART_WINDOW)
    {
        if (!get_part_rect(This->hwnd, This->part, &rc) || !PtInRect(&rc, pt))
            return S_FALSE;
        V_VT(v) = VT_I4;
        V_I4(v) = CHILDID_SELF;
        /* an element of the part under the point is what is hit; the popup of the system menu is not served */
        if (This->part != PART_SYSMENU && part_has_elements(This->part) && (i = elem_at(This, pt)))
            V_I4(v) = i;
        return S_OK;
    }
    if (!GetWindowRect(This->hwnd, &rc) || !PtInRect(&rc, pt))
        return S_FALSE;
    for (i = 0; i < PART_COUNT; i++)
    {
        if (get_part_rect(This->hwnd, order[i], &rc) && PtInRect(&rc, pt))
        {
            hr = create_part(This->hwnd, order[i], &disp);
            return FAILED(hr) ? hr : return_object(disp, v);
        }
    }
    /* inside the window, outside of every part: the window itself */
    V_VT(v) = VT_I4;
    V_I4(v) = CHILDID_SELF;
    return S_OK;
}

static HRESULT WINAPI Window_accDoDefaultAction(IAccessible *iface, VARIANT varID)
{
    Window *This = impl_from_Window(iface);
    LONG id;

    TRACE("(%p)->(%s)\n", This, debugstr_variant(&varID));

    if (elem_id(This, varID, &id))
        return IsWindow(This->hwnd) ? elem_do_default_action(This, id) : E_FAIL;
    if (!is_self(varID))
        return E_INVALIDARG;
    if (This->part == PART_WINDOW || This->part == PART_CLIENT || This->part == PART_SIZEGRIP)
        return S_FALSE;
    return DISP_E_MEMBERNOTFOUND;
}

static HRESULT WINAPI Window_put_accName(IAccessible *iface, VARIANT varID, BSTR pszName)
{
    Window *This = impl_from_Window(iface);

    TRACE("(%p)->(%s %s)\n", This, debugstr_variant(&varID), debugstr_w(pszName));

    return S_FALSE;
}

static HRESULT WINAPI Window_put_accValue(IAccessible *iface, VARIANT varID, BSTR pszValue)
{
    Window *This = impl_from_Window(iface);

    TRACE("(%p)->(%s %s)\n", This, debugstr_variant(&varID), debugstr_w(pszValue));

    /* the position of a scroll bar takes a number, a text is a type mismatch; a number is not measured */
    if (This->part == PART_VSCROLL || This->part == PART_HSCROLL)
        return DISP_E_TYPEMISMATCH;
    return S_FALSE;
}

static const IAccessibleVtbl WindowVtbl = {
    Window_QueryInterface,
    Window_AddRef,
    Window_Release,
    Window_GetTypeInfoCount,
    Window_GetTypeInfo,
    Window_GetIDsOfNames,
    Window_Invoke,
    Window_get_accParent,
    Window_get_accChildCount,
    Window_get_accChild,
    Window_get_accName,
    Window_get_accValue,
    Window_get_accDescription,
    Window_get_accRole,
    Window_get_accState,
    Window_get_accHelp,
    Window_get_accHelpTopic,
    Window_get_accKeyboardShortcut,
    Window_get_accFocus,
    Window_get_accSelection,
    Window_get_accDefaultAction,
    Window_accSelect,
    Window_accLocation,
    Window_accNavigate,
    Window_accHitTest,
    Window_accDoDefaultAction,
    Window_put_accName,
    Window_put_accValue
};

static inline Window* impl_from_Window_OleWindow(IOleWindow *iface)
{
    return CONTAINING_RECORD(iface, Window, IOleWindow_iface);
}

static HRESULT WINAPI Window_OleWindow_QueryInterface(IOleWindow *iface, REFIID riid, void **ppv)
{
    Window *This = impl_from_Window_OleWindow(iface);
    return IAccessible_QueryInterface(&This->IAccessible_iface, riid, ppv);
}

static ULONG WINAPI Window_OleWindow_AddRef(IOleWindow *iface)
{
    Window *This = impl_from_Window_OleWindow(iface);
    return IAccessible_AddRef(&This->IAccessible_iface);
}

static ULONG WINAPI Window_OleWindow_Release(IOleWindow *iface)
{
    Window *This = impl_from_Window_OleWindow(iface);
    return IAccessible_Release(&This->IAccessible_iface);
}

static HRESULT WINAPI Window_OleWindow_GetWindow(IOleWindow *iface, HWND *hwnd)
{
    Window *This = impl_from_Window_OleWindow(iface);

    TRACE("(%p)->(%p)\n", This, hwnd);

    *hwnd = This->hwnd;
    return S_OK;
}

static HRESULT WINAPI Window_OleWindow_ContextSensitiveHelp(IOleWindow *iface, BOOL fEnterMode)
{
    Window *This = impl_from_Window_OleWindow(iface);
    FIXME("(%p)->(%x)\n", This, fEnterMode);
    return E_NOTIMPL;
}

static const IOleWindowVtbl WindowOleWindowVtbl = {
    Window_OleWindow_QueryInterface,
    Window_OleWindow_AddRef,
    Window_OleWindow_Release,
    Window_OleWindow_GetWindow,
    Window_OleWindow_ContextSensitiveHelp
};

static inline Window* impl_from_Window_EnumVARIANT(IEnumVARIANT *iface)
{
    return CONTAINING_RECORD(iface, Window, IEnumVARIANT_iface);
}

static HRESULT WINAPI Window_EnumVARIANT_QueryInterface(IEnumVARIANT *iface, REFIID riid, void **ppv)
{
    Window *This = impl_from_Window_EnumVARIANT(iface);
    return IAccessible_QueryInterface(&This->IAccessible_iface, riid, ppv);
}

static ULONG WINAPI Window_EnumVARIANT_AddRef(IEnumVARIANT *iface)
{
    Window *This = impl_from_Window_EnumVARIANT(iface);
    return IAccessible_AddRef(&This->IAccessible_iface);
}

static ULONG WINAPI Window_EnumVARIANT_Release(IEnumVARIANT *iface)
{
    Window *This = impl_from_Window_EnumVARIANT(iface);
    return IAccessible_Release(&This->IAccessible_iface);
}

static ULONG enum_count(const Window *This)
{
    return This->part == PART_WINDOW ? PART_COUNT : 0;
}

static HRESULT WINAPI Window_EnumVARIANT_Next(IEnumVARIANT *iface,
        ULONG celt, VARIANT *rgVar, ULONG *pCeltFetched)
{
    Window *This = impl_from_Window_EnumVARIANT(iface);
    ULONG fetched = 0;
    IDispatch *disp;
    HRESULT hr;

    TRACE("(%p)->(%lu %p %p)\n", This, celt, rgVar, pCeltFetched);

    if (!rgVar || (!pCeltFetched && celt != 1))
        return E_INVALIDARG;
    while (fetched < celt && This->pos < enum_count(This))
    {
        hr = create_part(This->hwnd, This->pos, &disp);
        if (FAILED(hr))
        {
            while (fetched)
                VariantClear(&rgVar[--fetched]);
            if (pCeltFetched)
                *pCeltFetched = 0;
            return hr;
        }
        V_VT(&rgVar[fetched]) = VT_DISPATCH;
        V_DISPATCH(&rgVar[fetched]) = disp;
        fetched++;
        This->pos++;
    }
    if (pCeltFetched)
        *pCeltFetched = fetched;
    return fetched == celt ? S_OK : S_FALSE;
}

static HRESULT WINAPI Window_EnumVARIANT_Skip(IEnumVARIANT *iface, ULONG celt)
{
    Window *This = impl_from_Window_EnumVARIANT(iface);

    TRACE("(%p)->(%lu)\n", This, celt);

    if (celt > enum_count(This) - This->pos)
    {
        This->pos = enum_count(This);
        return S_FALSE;
    }
    This->pos += celt;
    return S_OK;
}

static HRESULT WINAPI Window_EnumVARIANT_Reset(IEnumVARIANT *iface)
{
    Window *This = impl_from_Window_EnumVARIANT(iface);

    TRACE("(%p)\n", This);

    This->pos = 0;
    return S_OK;
}

static HRESULT WINAPI Window_EnumVARIANT_Clone(IEnumVARIANT *iface, IEnumVARIANT **ppEnum)
{
    Window *This = impl_from_Window_EnumVARIANT(iface);
    Window *clone;

    TRACE("(%p)->(%p)\n", This, ppEnum);

    *ppEnum = NULL;
    clone = heap_alloc_zero(sizeof(Window));
    if (!clone)
        return E_OUTOFMEMORY;
    *clone = *This;
    clone->ref = 1;
    clone->IAccessible_iface.lpVtbl = &WindowVtbl;
    clone->IOleWindow_iface.lpVtbl = &WindowOleWindowVtbl;
    clone->IEnumVARIANT_iface.lpVtbl = &WindowEnumVARIANTVtbl;
    clone->IServiceProvider_iface.lpVtbl = &WindowServiceProviderVtbl;
    *ppEnum = &clone->IEnumVARIANT_iface;
    return S_OK;
}

static const IEnumVARIANTVtbl WindowEnumVARIANTVtbl = {
    Window_EnumVARIANT_QueryInterface,
    Window_EnumVARIANT_AddRef,
    Window_EnumVARIANT_Release,
    Window_EnumVARIANT_Next,
    Window_EnumVARIANT_Skip,
    Window_EnumVARIANT_Reset,
    Window_EnumVARIANT_Clone
};

static inline Window* impl_from_Window_ServiceProvider(IServiceProvider *iface)
{
    return CONTAINING_RECORD(iface, Window, IServiceProvider_iface);
}

static HRESULT WINAPI Window_ServiceProvider_QueryInterface(IServiceProvider *iface, REFIID riid, void **ppv)
{
    Window *This = impl_from_Window_ServiceProvider(iface);
    return IAccessible_QueryInterface(&This->IAccessible_iface, riid, ppv);
}

static ULONG WINAPI Window_ServiceProvider_AddRef(IServiceProvider *iface)
{
    Window *This = impl_from_Window_ServiceProvider(iface);
    return IAccessible_AddRef(&This->IAccessible_iface);
}

static ULONG WINAPI Window_ServiceProvider_Release(IServiceProvider *iface)
{
    Window *This = impl_from_Window_ServiceProvider(iface);
    return IAccessible_Release(&This->IAccessible_iface);
}

static HRESULT WINAPI Window_ServiceProvider_QueryService(IServiceProvider *iface, REFGUID guid_service,
        REFIID riid, void **ppv)
{
    Window *This = impl_from_Window_ServiceProvider(iface);

    TRACE("(%p)->(%s %s %p)\n", This, debugstr_guid(guid_service), debugstr_guid(riid), ppv);

    *ppv = NULL;
    if (IsEqualIID(guid_service, &IIS_IsOleaccProxy))
        return IAccessible_QueryInterface(&This->IAccessible_iface, riid, ppv);

    return E_INVALIDARG;
}

static const IServiceProviderVtbl WindowServiceProviderVtbl = {
    Window_ServiceProvider_QueryInterface,
    Window_ServiceProvider_AddRef,
    Window_ServiceProvider_Release,
    Window_ServiceProvider_QueryService
};

static const struct win_class_data classes[] = {
    {WC_LISTBOXW,           0x10000, TRUE},
    {L"#32768",             0x10001, TRUE}, /* menu */
    {NULL}
};

static HRESULT create_object(HWND hwnd, int part, const IID *iid, void **obj)
{
    Window *window;
    HRESULT hres;

    if(!IsWindow(hwnd))
        return E_FAIL;

    window = heap_alloc_zero(sizeof(Window));
    if(!window)
        return E_OUTOFMEMORY;

    if(part == PART_WINDOW)
        find_class_data(hwnd, classes);

    window->IAccessible_iface.lpVtbl = &WindowVtbl;
    window->IOleWindow_iface.lpVtbl = &WindowOleWindowVtbl;
    window->IEnumVARIANT_iface.lpVtbl = &WindowEnumVARIANTVtbl;
    window->IServiceProvider_iface.lpVtbl = &WindowServiceProviderVtbl;
    window->ref = 1;
    window->hwnd = hwnd;
    window->part = part;

    hres = IAccessible_QueryInterface(&window->IAccessible_iface, iid, obj);
    IAccessible_Release(&window->IAccessible_iface);
    return hres;
}

HRESULT create_window_object(HWND hwnd, const IID *iid, void **obj)
{
    return create_object(hwnd, PART_WINDOW, iid, obj);
}

HRESULT create_window_part_object(HWND hwnd, LONG idObject, const IID *iid, void **obj)
{
    switch (idObject)
    {
    case OBJID_SYSMENU:  return create_object(hwnd, PART_SYSMENU, iid, obj);
    case OBJID_TITLEBAR: return create_object(hwnd, PART_TITLEBAR, iid, obj);
    case OBJID_MENU:     return create_object(hwnd, PART_MENUBAR, iid, obj);
    case OBJID_VSCROLL:  return create_object(hwnd, PART_VSCROLL, iid, obj);
    case OBJID_HSCROLL:  return create_object(hwnd, PART_HSCROLL, iid, obj);
    case OBJID_SIZEGRIP: return create_object(hwnd, PART_SIZEGRIP, iid, obj);
    }
    return E_INVALIDARG;
}
