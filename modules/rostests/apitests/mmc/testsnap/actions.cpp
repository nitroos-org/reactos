/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     MMC test snap-in: the actions a script can run (format in ../README)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "testsnap.h"
#include <stdlib.h>

class CActArgs
{
public:
    CActArgs(const SCRIPTACTION &a, CTestSnapState *s) : m_a(a), m_s(s) { }

    BOOL Has(const char *key) const { return Find(key) != NULL; }

    CAtlStringW Str(const char *key, LPCWSTR def = L"") const
    {
        const SCRIPTARG *p = Find(key);
        return p ? p->val : CAtlStringW(def);
    }

    LONG_PTR Num(const char *key, LONG_PTR def = 0) const
    {
        const SCRIPTARG *p = Find(key);
        return p ? m_s->Num(p->val) : def;
    }

    /* a word from a list; -1 if the key is absent, -2 if unknown */
    int Word(const char *key, const char *const *words, int count) const
    {
        const SCRIPTARG *p = Find(key);
        if (!p)
            return -1;
        char buf[64];
        WideCharToMultiByte(CP_ACP, 0, p->val, -1, buf, sizeof(buf) - 1, NULL, NULL);
        buf[sizeof(buf) - 1] = '\0';
        for (int i = 0; i < count; i++)
        {
            if (!lstrcmpiA(buf, words[i]))
                return i;
        }
        return -2;
    }

    const SCRIPTACTION &m_a;
    CTestSnapState     *m_s;

private:
    const SCRIPTARG *Find(const char *key) const
    {
        for (size_t i = 0; i < m_a.args.GetCount(); i++)
        {
            if (m_a.args[i].key == key)
                return &m_a.args[i];
        }
        return NULL;
    }
};

static const char *const s_VerbNames[] =
    { "OPEN", "COPY", "PASTE", "DELETE", "PROPERTIES", "RENAME", "REFRESH", "PRINT", "CUT" };
static const char *const s_StateNames[] = { "ENABLED", "CHECKED", "HIDDEN", "INDETERMINATE", "BUTTONPRESSED" };
static const int s_StateValues[] = { ENABLED, CHECKED, HIDDEN, INDETERMINATE, BUTTONPRESSED };

static MMC_CONSOLE_VERB VerbOf(int idx)
{
    return (MMC_CONSOLE_VERB)((int)MMC_VERB_OPEN + idx);
}

static CAtlStringA Dir(const CAtlStringW &s)
{
    return Narrow(s);
}

static LPWSTR Dup(const CAtlStringW &s)
{
    SIZE_T cb = (s.GetLength() + 1) * sizeof(WCHAR);
    LPWSTR p = (LPWSTR)malloc(cb);
    if (p)
        memcpy(p, (LPCWSTR)s, cb);
    return p;
}

/* A data object for the static node, for UpdateAllViews and similar calls. */
static HRESULT RootDataObject(CTestSnapState *s, IDataObject **pp)
{
    MMCDATAOBJECT_INFO info;
    ZeroMemory(&info, sizeof(info));
    info.cookie = 0;
    info.type = CCT_SCOPE;
    info.nodeType = NODETYPE_MmcTestRoot;
    info.snapinClsid = CLSID_MmcTestSnap;
    info.pszDisplayName = L"";
    CMmcDataObject *p;
    HRESULT hr = CMmcDataObject::Create(&info, &p);
    if (SUCCEEDED(hr))
        *pp = p;
    return hr;
}

void CTestSnapState::ExecAction(const SCRIPTACTION &a, HOOKCTX &ctx)
{
    CActArgs A(a, this);
    IConsole2 *pCon = ctx.comp ? (IConsole2 *)ctx.comp->pConsole : (IConsole2 *)m_pConsole;
    const CAtlStringA &v = a.verb;

    auto SetOut = [&](LONG_PTR value)
    {
        if (!a.outVar.IsEmpty())
        {
            CAtlStringA n = a.outVar;
            n.MakeLower();
            SetVar(n, value);
        }
    };

    /* ---- markers ---- */
    if (v == "log")
    {
        g_Log.Note(Fmt("log %s", (const char *)Dir(A.Str("text"))));
        return;
    }

    /* ---- settings that change while running ---- */
    if (v == "state")
    {
        char buf[256];
        WideCharToMultiByte(CP_UTF8, 0, A.Str("text"), -1, buf, sizeof(buf) - 1, NULL, NULL);
        buf[sizeof(buf) - 1] = '\0';
        m_state = buf;
        m_bDirty = TRUE;
        g_Log.Note(Fmt("state is now %s", buf));
        return;
    }

    /* ---- scope pane: IConsoleNameSpace2 ---- */
    if (v.Left(3) == "ns.")
    {
        if (!m_pNs)
        {
            g_Log.Note(Fmt("line %u: %s needs IConsoleNameSpace2 (the snap-in has no scope console)", a.line, (const char *)v));
            return;
        }
        if (v == "ns.insert")
        {
            static const char *const pos[] = { "last", "first", "before", "after" };
            SCOPEDATAITEM sdi;
            ZeroMemory(&sdi, sizeof(sdi));
            CAtlStringW name = A.Str("name", L"item");
            LPWSTR pszName = NULL;
            BOOL bCallback = !lstrcmpiW(name, L"callback");
            sdi.mask = SDI_STR | SDI_PARAM | SDI_CHILDREN;
            if (bCallback)
            {
                sdi.displayname = (LPOLESTR)-1;
            }
            else
            {
                pszName = Dup(name);
                sdi.displayname = pszName;
            }
            sdi.lParam = A.Num("cookie", 0);
            sdi.cChildren = (int)A.Num("children", 0);
            if (A.Has("image"))
            {
                sdi.mask |= SDI_IMAGE;
                sdi.nImage = (int)A.Num("image");
            }
            if (A.Has("open"))
            {
                sdi.mask |= SDI_OPENIMAGE;
                sdi.nOpenImage = (int)A.Num("open");
            }
            int p = A.Word("pos", pos, 4);
            if (p == 1)
                sdi.mask |= SDI_FIRST;
            else if (p == 2)
                sdi.mask |= SDI_PREVIOUS;
            else if (p == 3)
                sdi.mask |= SDI_NEXT;
            sdi.relativeID = (HSCOPEITEM)A.Num("parent", (LONG_PTR)m_hRoot);

            AddCookie(sdi.lParam, 1, bCallback ? A.Str("cbtext", L"folder") : name);
            CLogScope ls(1, "IConsoleNameSpace::InsertItem",
                         Fmt("name=%s cookie=%ld parent=0x%lX mask=0x%lX children=%d", (const char *)Dir(name),
                             (long)sdi.lParam, (long)sdi.relativeID, (long)sdi.mask, sdi.cChildren));
            HRESULT hr = m_pNs->InsertItem(&sdi);
            ls.Done(hr, Fmt("id=0x%lX", (long)sdi.ID));
            free(pszName);
            if (SUCCEEDED(hr))
                SetOut((LONG_PTR)sdi.ID);
        }
        else if (v == "ns.set")
        {
            SCOPEDATAITEM sdi;
            ZeroMemory(&sdi, sizeof(sdi));
            sdi.ID = (HSCOPEITEM)A.Num("item", (LONG_PTR)m_hRoot);
            LPWSTR pszName = NULL;
            if (A.Has("name"))
            {
                sdi.mask |= SDI_STR;
                pszName = Dup(A.Str("name"));
                sdi.displayname = pszName;
            }
            if (A.Has("children"))
            {
                sdi.mask |= SDI_CHILDREN;
                sdi.cChildren = (int)A.Num("children");
            }
            if (A.Has("image"))
            {
                sdi.mask |= SDI_IMAGE;
                sdi.nImage = (int)A.Num("image");
            }
            CLogScope ls(1, "IConsoleNameSpace::SetItem", Fmt("id=0x%lX mask=0x%lX", (long)sdi.ID, (long)sdi.mask));
            ls.Done(m_pNs->SetItem(&sdi));
            free(pszName);
        }
        else if (v == "ns.get")
        {
            SCOPEDATAITEM sdi;
            ZeroMemory(&sdi, sizeof(sdi));
            sdi.ID = (HSCOPEITEM)A.Num("item", (LONG_PTR)m_hRoot);
            sdi.mask = SDI_STR | SDI_PARAM | SDI_CHILDREN | SDI_IMAGE | SDI_OPENIMAGE | SDI_STATE;
            CLogScope ls(1, "IConsoleNameSpace::GetItem", Fmt("id=0x%lX", (long)sdi.ID));
            HRESULT hr = m_pNs->GetItem(&sdi);
            CAtlStringA out;
            if (SUCCEEDED(hr))
                out = Fmt("name=%s cookie=%ld children=%d image=%d open=%d", (const char *)Narrow(sdi.displayname),
                          (long)sdi.lParam, sdi.cChildren, sdi.nImage, sdi.nOpenImage);
            ls.Done(hr, out);
        }
        else if (v == "ns.delete")
        {
            HSCOPEITEM h = (HSCOPEITEM)A.Num("item");
            long thisToo = (long)A.Num("this", 1);
            CLogScope ls(1, "IConsoleNameSpace::DeleteItem", Fmt("id=0x%lX deleteThis=%ld", (long)h, thisToo));
            ls.Done(m_pNs->DeleteItem(h, thisToo));
        }
        else if (v == "ns.child" || v == "ns.next" || v == "ns.parent")
        {
            HSCOPEITEM h = (HSCOPEITEM)A.Num("item", (LONG_PTR)m_hRoot), r = 0;
            MMC_COOKIE cookie = 0;
            const char *what = v == "ns.child" ? "IConsoleNameSpace::GetChildItem"
                             : v == "ns.next" ? "IConsoleNameSpace::GetNextItem" : "IConsoleNameSpace::GetParentItem";
            CLogScope ls(1, what, Fmt("id=0x%lX", (long)h));
            HRESULT hr = v == "ns.child" ? m_pNs->GetChildItem(h, &r, &cookie)
                       : v == "ns.next" ? m_pNs->GetNextItem(h, &r, &cookie) : m_pNs->GetParentItem(h, &r, &cookie);
            ls.Done(hr, Fmt("id=0x%lX cookie=%ld", (long)r, (long)cookie));
            if (SUCCEEDED(hr))
                SetOut((LONG_PTR)r);
        }
        else if (v == "ns.expand")
        {
            HSCOPEITEM h = (HSCOPEITEM)A.Num("item", (LONG_PTR)m_hRoot);
            CLogScope ls(1, "IConsoleNameSpace2::Expand", Fmt("id=0x%lX", (long)h));
            ls.Done(m_pNs->Expand(h));
        }
        else if (v == "ns.addextension")
        {
            CLSID clsid = GUID_NULL;
            CLSIDFromString((LPOLESTR)(LPCWSTR)A.Str("clsid", L"{00000000-0000-0000-0000-000000000000}"), &clsid);
            CLogScope ls(1, "IConsoleNameSpace2::AddExtension", Fmt("id=0x%lX", (long)A.Num("item", (LONG_PTR)m_hRoot)));
            ls.Done(m_pNs->AddExtension((HSCOPEITEM)A.Num("item", (LONG_PTR)m_hRoot), &clsid));
        }
        else
        {
            g_Log.Note(Fmt("line %u: unknown action %s", a.line, (const char *)v));
        }
        return;
    }

    /* ---- IConsole2 ---- */
    if (v.Left(4) == "con.")
    {
        if (!pCon)
        {
            g_Log.Note(Fmt("line %u: %s needs a console", a.line, (const char *)v));
            return;
        }
        if (v == "con.expand")
        {
            HSCOPEITEM h = (HSCOPEITEM)A.Num("item", (LONG_PTR)m_hRoot);
            BOOL bExpand = (BOOL)A.Num("expand", 1);
            CLogScope ls(1, "IConsole2::Expand", Fmt("id=0x%lX expand=%d", (long)h, bExpand));
            ls.Done(pCon->Expand(h, bExpand));
        }
        else if (v == "con.select")
        {
            HSCOPEITEM h = (HSCOPEITEM)A.Num("item", (LONG_PTR)m_hRoot);
            CLogScope ls(1, "IConsole::SelectScopeItem", Fmt("id=0x%lX", (long)h));
            ls.Done(pCon->SelectScopeItem(h));
        }
        else if (v == "con.status")
        {
            LPWSTR psz = Dup(A.Str("text"));
            CLogScope ls(1, "IConsole2::SetStatusText", Fmt("text=%s", (const char *)Dir(A.Str("text"))));
            ls.Done(pCon->SetStatusText(psz));
            free(psz);
        }
        else if (v == "con.update")
        {
            CComPtr<IDataObject> pdo;
            RootDataObject(this, &pdo);
            CLogScope ls(1, "IConsole::UpdateAllViews", Fmt("data=%ld hint=%ld", (long)A.Num("data"), (long)A.Num("hint")));
            ls.Done(pCon->UpdateAllViews(pdo, (LPARAM)A.Num("data"), (LONG_PTR)A.Num("hint")));
        }
        else if (v == "con.msgbox")
        {
            int result = 0;
            CAtlStringW text = A.Str("text", L"test"), title = A.Str("title", L"MMC test snap-in");
            CLogScope ls(1, "IConsole::MessageBox", Fmt("text=%s style=0x%lX", (const char *)Dir(text), (long)A.Num("style")));
            HRESULT hr = pCon->MessageBox(text, title, (UINT)A.Num("style", MB_OK), &result);
            ls.Done(hr, Fmt("result=%d", result));
        }
        else if (v == "con.mainwnd" || v == "con.close")
        {
            HWND hwnd = NULL;
            CLogScope ls(1, "IConsole::GetMainWindow", CAtlStringA(""));
            HRESULT hr = pCon->GetMainWindow(&hwnd);
            ls.Done(hr, Fmt("hwnd=%s isWindow=%d", hwnd ? "nonzero" : "zero", hwnd && IsWindow(hwnd)));
            if (v == "con.close" && SUCCEEDED(hr) && hwnd)
            {
                CLogScope ls2(1, "WM_CLOSE", Fmt("posted to the main window"));
                ls2.Done(PostMessageW(hwnd, WM_CLOSE, 0, 0) ? S_OK : E_FAIL);
            }
        }
        else if (v == "con.closeview")
        {
            /* closes the active MDI window of the console from inside the call, then runs the message loop for pump ms
               (a modal dialog would do the same): what the host destroys while this command runs is tested by this */
            HWND hwnd = NULL;
            if (SUCCEEDED(pCon->GetMainWindow(&hwnd)) && hwnd)
            {
                HWND hMdi = FindWindowExW(hwnd, NULL, L"MDIClient", NULL);
                HWND hView = hMdi ? (HWND)SendMessageW(hMdi, WM_MDIGETACTIVE, 0, 0) : NULL;
                CLogScope ls(1, "WM_CLOSE", Fmt("sent to the active view %s", hView ? "window" : "(none)"));
                if (hView)
                    SendMessageW(hView, WM_CLOSE, 0, 0);
                ls.Done(S_OK);
                DWORD end = GetTickCount() + (DWORD)A.Num("pump", 300);
                while ((LONG)(end - GetTickCount()) > 0)
                {
                    MSG msg;
                    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
                    {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                    Sleep(10);
                }
                g_Log.Note(CAtlStringA("message loop done"));
            }
        }
        else if (v == "con.verb" || v == "con.getverb" || v == "con.defaultverb")
        {
            IConsoleVerb *pVerb = ctx.comp ? (IConsoleVerb *)ctx.comp->pVerb : NULL;
            CComPtr<IConsoleVerb> pQueried;
            if (!pVerb)
            {
                CLogScope ls(1, "IConsole::QueryConsoleVerb", CAtlStringA(""));
                ls.Done(pCon->QueryConsoleVerb(&pQueried));
                pVerb = pQueried;
            }
            if (!pVerb)
            {
                g_Log.Note(Fmt("line %u: no IConsoleVerb in this context", a.line));
                return;
            }
            int vi = A.Word("verb", s_VerbNames, _countof(s_VerbNames));
            if (v == "con.defaultverb")
            {
                CLogScope ls(1, "IConsoleVerb::SetDefaultVerb", Fmt("verb=%d", vi));
                ls.Done(pVerb->SetDefaultVerb(vi >= 0 ? VerbOf(vi) : MMC_VERB_NONE));
                return;
            }
            int si = A.Word("state", s_StateNames, _countof(s_StateNames));
            if (vi < 0 || si < 0)
            {
                g_Log.Note(Fmt("line %u: verb= and state= are required and must be names", a.line));
                return;
            }
            if (v == "con.verb")
            {
                CLogScope ls(1, "IConsoleVerb::SetVerbState", Fmt("verb=%s state=%s value=%ld", s_VerbNames[vi], s_StateNames[si], (long)A.Num("value", 1)));
                ls.Done(pVerb->SetVerbState(VerbOf(vi), (MMC_BUTTON_STATE)s_StateValues[si], (BOOL)A.Num("value", 1)));
            }
            else
            {
                BOOL b = FALSE;
                CLogScope ls(1, "IConsoleVerb::GetVerbState", Fmt("verb=%s state=%s", s_VerbNames[vi], s_StateNames[si]));
                HRESULT hr = pVerb->GetVerbState(VerbOf(vi), (MMC_BUTTON_STATE)s_StateValues[si], &b);
                ls.Done(hr, Fmt("value=%d", b));
            }
        }
        else if (v == "con.images")
        {
            CComPtr<IImageList> pList;
            BOOL bResult = !lstrcmpiW(A.Str("which", L"scope"), L"result");
            CLogScope ls(1, bResult ? "IConsole::QueryResultImageList" : "IConsole::QueryScopeImageList", CAtlStringA(""));
            HRESULT hr = bResult ? pCon->QueryResultImageList(&pList) : pCon->QueryScopeImageList(&pList);
            ls.Done(hr);
            if (SUCCEEDED(hr) && pList && A.Has("icon"))
            {
                HICON hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);        /* a shared system icon: nothing to free */
                CLogScope ls2(1, "IImageList::ImageListSetIcon", Fmt("loc=%ld", (long)A.Num("icon")));
                ls2.Done(pList->ImageListSetIcon((LONG_PTR *)hIcon, (long)A.Num("icon")));
            }
        }
        else
        {
            g_Log.Note(Fmt("line %u: unknown action %s", a.line, (const char *)v));
        }
        return;
    }

    /* ---- result pane ---- */
    if (v.Left(4) == "hdr." || v.Left(4) == "res.")
    {
        if (!ctx.comp)
        {
            g_Log.Note(Fmt("line %u: %s works only in a component hook (no result pane here)", a.line, (const char *)v));
            return;
        }
        IHeaderCtrl2 *pHdr = ctx.comp->pHeader;
        IResultData2 *pRes = ctx.comp->pResult;
        if (v.Left(4) == "hdr." && !pHdr)
        {
            g_Log.Note(Fmt("line %u: the console has no IHeaderCtrl2", a.line));
            return;
        }
        if (v.Left(4) == "res." && !pRes)
        {
            g_Log.Note(Fmt("line %u: the console has no IResultData2", a.line));
            return;
        }

        if (v == "hdr.insert")
        {
            CAtlStringW title = A.Str("title", L"Column");
            CLogScope ls(1, "IHeaderCtrl::InsertColumn", Fmt("col=%ld title=%s format=%ld width=%ld", (long)A.Num("col"),
                         (const char *)Dir(title), (long)A.Num("format", LVCFMT_LEFT), (long)A.Num("width", 100)));
            ls.Done(pHdr->InsertColumn((int)A.Num("col"), title, (int)A.Num("format", LVCFMT_LEFT), (int)A.Num("width", 100)));
        }
        else if (v == "hdr.delete")
        {
            CLogScope ls(1, "IHeaderCtrl::DeleteColumn", Fmt("col=%ld", (long)A.Num("col")));
            ls.Done(pHdr->DeleteColumn((int)A.Num("col")));
        }
        else if (v == "hdr.settext")
        {
            CLogScope ls(1, "IHeaderCtrl::SetColumnText", Fmt("col=%ld", (long)A.Num("col")));
            ls.Done(pHdr->SetColumnText((int)A.Num("col"), A.Str("title")));
        }
        else if (v == "hdr.gettext")
        {
            LPOLESTR psz = NULL;
            CLogScope ls(1, "IHeaderCtrl::GetColumnText", Fmt("col=%ld", (long)A.Num("col")));
            HRESULT hr = pHdr->GetColumnText((int)A.Num("col"), &psz);
            ls.Done(hr, Fmt("title=%s", (const char *)Narrow(psz)));
            CoTaskMemFree(psz);
        }
        else if (v == "hdr.setwidth")
        {
            CLogScope ls(1, "IHeaderCtrl::SetColumnWidth", Fmt("col=%ld width=%ld", (long)A.Num("col"), (long)A.Num("width")));
            ls.Done(pHdr->SetColumnWidth((int)A.Num("col"), (int)A.Num("width")));
        }
        else if (v == "hdr.getwidth")
        {
            int w = 0;
            CLogScope ls(1, "IHeaderCtrl::GetColumnWidth", Fmt("col=%ld", (long)A.Num("col")));
            HRESULT hr = pHdr->GetColumnWidth((int)A.Num("col"), &w);
            ls.Done(hr, Fmt("width=%d", w));
        }
        else if (v == "res.insert")
        {
            RESULTDATAITEM rdi;
            ZeroMemory(&rdi, sizeof(rdi));
            CAtlStringW text = A.Str("text", L"item");
            LPWSTR psz = NULL;
            BOOL bCallback = !lstrcmpiW(text, L"callback");
            rdi.mask = RDI_STR | RDI_PARAM;
            if (bCallback)
            {
                rdi.str = (LPOLESTR)-1;
            }
            else
            {
                psz = Dup(text);
                rdi.str = psz;
            }
            rdi.lParam = A.Num("cookie", 0);
            if (A.Has("image"))
            {
                rdi.mask |= RDI_IMAGE;
                rdi.nImage = (int)A.Num("image");
            }
            if (A.Has("state"))
            {
                rdi.mask |= RDI_STATE;
                rdi.nState = (UINT)A.Num("state");
            }
            COOKIEENTRY *e = AddCookie(rdi.lParam, 2, bCallback ? A.Str("cbtext", L"item") : text);
            e->cols[0] = A.Str("col1");
            e->cols[1] = A.Str("col2");
            e->cols[2] = A.Str("col3");
            e->cols[3] = A.Str("col4");
            CLogScope ls(1, "IResultData::InsertItem", Fmt("text=%s cookie=%ld", (const char *)Dir(text), (long)rdi.lParam));
            HRESULT hr = pRes->InsertItem(&rdi);
            ls.Done(hr, Fmt("id=0x%lX", (long)rdi.itemID));
            free(psz);
            if (SUCCEEDED(hr))
                SetOut((LONG_PTR)rdi.itemID);
        }
        else if (v == "res.delete")
        {
            CLogScope ls(1, "IResultData::DeleteItem", Fmt("id=0x%lX", (long)A.Num("item")));
            ls.Done(pRes->DeleteItem((HRESULTITEM)A.Num("item"), 0));
        }
        else if (v == "res.find")
        {
            HRESULTITEM id = 0;
            CLogScope ls(1, "IResultData::FindItemByLParam", Fmt("lParam=%ld", (long)A.Num("cookie")));
            HRESULT hr = pRes->FindItemByLParam((LPARAM)A.Num("cookie"), &id);
            ls.Done(hr, Fmt("id=0x%lX", (long)id));
            if (SUCCEEDED(hr))
                SetOut((LONG_PTR)id);
        }
        else if (v == "res.clear")
        {
            CLogScope ls(1, "IResultData::DeleteAllRsltItems", CAtlStringA(""));
            ls.Done(pRes->DeleteAllRsltItems());
        }
        else if (v == "res.set")
        {
            RESULTDATAITEM rdi;
            ZeroMemory(&rdi, sizeof(rdi));
            rdi.itemID = (HRESULTITEM)A.Num("item");
            LPWSTR psz = NULL;
            if (A.Has("text"))
            {
                rdi.mask |= RDI_STR;
                psz = Dup(A.Str("text"));
                rdi.str = psz;
            }
            if (A.Has("image"))
            {
                rdi.mask |= RDI_IMAGE;
                rdi.nImage = (int)A.Num("image");
            }
            CLogScope ls(1, "IResultData::SetItem", Fmt("id=0x%lX mask=0x%lX", (long)rdi.itemID, (long)rdi.mask));
            ls.Done(pRes->SetItem(&rdi));
            free(psz);
        }
        else if (v == "res.get")
        {
            RESULTDATAITEM rdi;
            ZeroMemory(&rdi, sizeof(rdi));
            rdi.itemID = (HRESULTITEM)A.Num("item");
            rdi.mask = RDI_STR | RDI_PARAM | RDI_IMAGE | RDI_STATE;
            CLogScope ls(1, "IResultData::GetItem", Fmt("id=0x%lX", (long)rdi.itemID));
            HRESULT hr = pRes->GetItem(&rdi);
            ls.Done(hr, SUCCEEDED(hr) ? Fmt("text=%s cookie=%ld image=%d state=0x%X", (const char *)Narrow(rdi.str),
                                            (long)rdi.lParam, rdi.nImage, rdi.nState) : CAtlStringA(""));
        }
        else if (v == "res.next")
        {
            RESULTDATAITEM rdi;
            ZeroMemory(&rdi, sizeof(rdi));
            rdi.nIndex = (int)A.Num("index", -1);
            if (A.Has("state"))
            {
                rdi.mask = RDI_STATE;
                rdi.nState = (UINT)A.Num("state");
            }
            CLogScope ls(1, "IResultData::GetNextItem", Fmt("index=%d state=0x%X", rdi.nIndex, rdi.nState));
            HRESULT hr = pRes->GetNextItem(&rdi);
            ls.Done(hr, Fmt("index=%d id=0x%lX", rdi.nIndex, (long)rdi.itemID));
            if (SUCCEEDED(hr))
                SetOut((LONG_PTR)rdi.itemID);
        }
        else if (v == "res.state")
        {
            CLogScope ls(1, "IResultData::ModifyItemState", Fmt("id=0x%lX add=0x%lX remove=0x%lX", (long)A.Num("item"), (long)A.Num("add"), (long)A.Num("remove")));
            ls.Done(pRes->ModifyItemState((int)A.Num("index", -1), (HRESULTITEM)A.Num("item"), (UINT)A.Num("add"), (UINT)A.Num("remove")));
        }
        else if (v == "res.viewmode")
        {
            CLogScope ls(1, "IResultData::SetViewMode", Fmt("mode=%ld", (long)A.Num("mode")));
            ls.Done(pRes->SetViewMode((long)A.Num("mode")));
        }
        else if (v == "res.update")
        {
            CLogScope ls(1, "IResultData::UpdateItem", Fmt("id=0x%lX", (long)A.Num("item")));
            ls.Done(pRes->UpdateItem((HRESULTITEM)A.Num("item")));
        }
        else if (v == "res.sort")
        {
            CLogScope ls(1, "IResultData::Sort", Fmt("col=%ld options=0x%lX", (long)A.Num("col"), (long)A.Num("options")));
            ls.Done(pRes->Sort((int)A.Num("col"), (DWORD)A.Num("options"), 0));
        }
        else if (v == "res.desc")
        {
            LPWSTR psz = Dup(A.Str("text"));
            CLogScope ls(1, "IResultData::SetDescBarText", Fmt("text=%s", (const char *)Dir(A.Str("text"))));
            ls.Done(pRes->SetDescBarText(psz));
            free(psz);
        }
        else if (v == "res.count")
        {
            CLogScope ls(1, "IResultData::SetItemCount", Fmt("count=%ld", (long)A.Num("n")));
            ls.Done(pRes->SetItemCount((int)A.Num("n"), 0));
        }
        else if (v == "res.rename")
        {
            CLogScope ls(1, "IResultData2::RenameResultItem", Fmt("id=0x%lX", (long)A.Num("item")));
            ls.Done(pRes->RenameResultItem((HRESULTITEM)A.Num("item")));
        }
        else
        {
            g_Log.Note(Fmt("line %u: unknown action %s", a.line, (const char *)v));
        }
        return;
    }

    /* ---- menu items (collected, then handed to the library adapter at the end of the hook) ---- */
    if (v == "menu.item" || v == "menu.sep" || v == "menu.raw")
    {
        if (!ctx.pMenuCallback)
        {
            g_Log.Note(Fmt("line %u: %s works only in a menu.add hook", a.line, (const char *)v));
            return;
        }
        static const char *const ips[] = { "top", "new", "task", "view" };
        static const LONG ipv[] = { (LONG)CCM_INSERTIONPOINTID_PRIMARY_TOP, (LONG)CCM_INSERTIONPOINTID_PRIMARY_NEW,
                                    (LONG)CCM_INSERTIONPOINTID_PRIMARY_TASK, (LONG)CCM_INSERTIONPOINTID_PRIMARY_VIEW };
        static const char *const sps[] = { "separator", "submenu", "default", "insertionpoint", "testonly" };
        static const LONG spv[] = { CCM_SPECIAL_SEPARATOR, CCM_SPECIAL_SUBMENU, CCM_SPECIAL_DEFAULT_ITEM,
                                    CCM_SPECIAL_INSERTION_POINT, CCM_SPECIAL_TESTONLY };

        MENUDEF m;
        m.name = A.Str("name");
        m.status = A.Str("status");
        m.cmd = (LONG)A.Num("cmd");
        int ip = A.Word("ip", ips, 4);
        m.ip = ip >= 0 ? ipv[ip] : (LONG)A.Num("ip", (LONG)CCM_INSERTIONPOINTID_PRIMARY_TOP);
        m.flags = (LONG)A.Num("flags");
        m.special = 0;
        if (v == "menu.sep")
            m.special |= CCM_SPECIAL_SEPARATOR;
        if (A.Has("special"))
        {
            CAtlStringW list = A.Str("special");
            for (UINT i = 0; i < _countof(sps); i++)
            {
                WCHAR wname[24];
                MultiByteToWideChar(CP_ACP, 0, sps[i], -1, wname, _countof(wname));
                if (list.Find(wname) >= 0)
                    m.special |= spv[i];
            }
            if (list.Find(L"raw:") == 0)
                m.special = (LONG)wcstol((LPCWSTR)list + 4, NULL, 0);
        }

        if (v == "menu.raw")
        {
            /* straight to the host's callback, no allowed-point filtering: for provoking the host's checks */
            CComPtr<IContextMenuCallback> pLog;
            pLog.Attach(CreateLoggingCallback(ctx.pMenuCallback));
            CONTEXTMENUITEM item;
            ZeroMemory(&item, sizeof(item));
            LPWSTR pszName = Dup(m.name), pszStatus = Dup(m.status);
            item.strName = m.name.IsEmpty() ? NULL : pszName;
            item.strStatusBarText = pszStatus;
            item.lCommandID = m.cmd;
            item.lInsertionPointID = m.ip;
            item.fFlags = m.flags;
            item.fSpecialFlags = m.special;
            pLog->AddItem(&item);
            free(pszName);
            free(pszStatus);
        }
        else
        {
            ctx.menu.Add(m);
        }
        return;
    }

    g_Log.Note(Fmt("line %u: unknown action %s", a.line, (const char *)v));
}

/* The menu hooks run the matching blocks, then the collected items go through the library adapter. */
void CTestSnapState::RunMenuHook(const char *hook, HOOKCTX &ctx)
{
    RunHook(hook, ctx);
    if (!ctx.menu.GetCount() || !ctx.pMenuCallback)
        return;

    TVec<MMCMENUENTRY> entries;
    for (size_t i = 0; i < ctx.menu.GetCount(); i++)
    {
        MENUDEF &m = ctx.menu[i];
        MMCMENUENTRY e;
        ZeroMemory(&e, sizeof(e));
        e.pszName = m.name;
        e.pszStatus = m.status;
        e.lCommandID = m.cmd;
        e.lInsertionPointID = m.ip;
        e.fFlags = m.flags;
        e.fSpecialFlags = m.special;
        entries.Add(e);
    }

    CComPtr<IContextMenuCallback> pLog;
    pLog.Attach(CreateLoggingCallback(ctx.pMenuCallback));
    UINT cAdded = 0;
    long allowed = ctx.pInsertionAllowed ? *ctx.pInsertionAllowed : 0;
    CLogScope ls(1, "MmcAddMenuEntries", Fmt("items=%u allowed=0x%lX", (unsigned)entries.GetCount(), allowed));
    HRESULT hr = MmcAddMenuEntries(g_hInstance, pLog, entries.GetData(), (UINT)entries.GetCount(),
                                   ctx.pInsertionAllowed, &cAdded);
    ls.Done(hr, Fmt("added=%u", cAdded));
}
