/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     MMC test snap-in: the script parser and the interpreter (format in ../README)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "testsnap.h"
#include <stdlib.h>

/* ------------------------------------------------------------------------------------------------
 * parsing
 * --------------------------------------------------------------------------------------------- */

static CAtlStringW Widen(const char *p, int cb = -1)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, p, cb, NULL, 0);
    if (n <= 0)
        return CAtlStringW();
    WCHAR *w = (WCHAR *)malloc((n + 1) * sizeof(WCHAR));
    if (!w)
        return CAtlStringW();
    MultiByteToWideChar(CP_UTF8, 0, p, cb, w, n);
    w[n] = L'\0';
    CAtlStringW s(w);
    free(w);
    return s;
}

/* Splits a line into tokens. A token is a run of non-blank characters; a double quote starts a quoted
 * part (blanks allowed) that ends at the next double quote, and the quotes are removed. */
static void Tokenize(const char *line, TVec<CAtlStringA> &tokens)
{
    const char *p = line;
    while (*p)
    {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            break;
        CAtlStringA tok;
        while (*p && *p != ' ' && *p != '\t')
        {
            if (*p == '"')
            {
                p++;
                while (*p && *p != '"')
                    tok += *p++;
                if (*p == '"')
                    p++;
            }
            else
            {
                tok += *p++;
            }
        }
        tokens.Add(tok);
    }
}

static BOOL SplitKeyValue(const CAtlStringA &tok, CAtlStringA &key, CAtlStringW &val)
{
    int eq = tok.Find('=');
    if (eq <= 0)
        return FALSE;
    key = tok.Left(eq);
    key.MakeLower();
    val = Widen((const char *)tok + eq + 1);
    return TRUE;
}

BOOL CScript::Load(const char *pszPath)
{
    HANDLE h = CreateFileA(pszPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    DWORD cb = GetFileSize(h, NULL);
    if (cb == INVALID_FILE_SIZE || cb > 1024 * 1024)
    {
        CloseHandle(h);
        return FALSE;
    }
    char *buf = (char *)malloc(cb + 1);
    DWORD cbRead = 0;
    if (!buf || !ReadFile(h, buf, cb, &cbRead, NULL))
    {
        CloseHandle(h);
        free(buf);
        return FALSE;
    }
    CloseHandle(h);
    buf[cbRead] = '\0';

    SCRIPTBLOCK *pBlock = NULL;
    UINT lineNo = 0;
    char *p = buf;
    while (*p)
    {
        char *eol = p;
        while (*eol && *eol != '\n')
            eol++;
        char saved = *eol;
        *eol = '\0';
        lineNo++;
        if (eol > p && eol[-1] == '\r')
            eol[-1] = '\0';

        const char *line = p;
        while (*line == ' ' || *line == '\t')
            line++;

        if (*line && *line != '#')
        {
            TVec<CAtlStringA> tokens;
            Tokenize(line, tokens);
            if (tokens.GetCount())
            {
                CAtlStringA first = tokens[0];
                first.MakeLower();
                if (first == "set")
                {
                    for (size_t i = 1; i < tokens.GetCount(); i++)
                    {
                        SCRIPTARG a;
                        if (SplitKeyValue(tokens[i], a.key, a.val))
                            m_settings.Add(a);
                    }
                }
                else if (first == "on")
                {
                    size_t i = m_blocks.AddEmpty();
                    pBlock = &m_blocks[i];
                    if (tokens.GetCount() > 1)
                    {
                        pBlock->hook = tokens[1];
                        pBlock->hook.MakeLower();
                    }
                    for (size_t t = 2; t < tokens.GetCount(); t++)
                    {
                        SCRIPTARG a;
                        if (SplitKeyValue(tokens[t], a.key, a.val))
                            pBlock->filters.Add(a);
                        else
                            pBlock->pos = tokens[t];
                    }
                }
                else if (pBlock)
                {
                    size_t i = pBlock->actions.AddEmpty();
                    SCRIPTACTION &act = pBlock->actions[i];
                    act.verb = tokens[0];
                    act.verb.MakeLower();
                    act.line = lineNo;
                    for (size_t t = 1; t < tokens.GetCount(); t++)
                    {
                        if (tokens[t] == "->" && t + 1 < tokens.GetCount())
                        {
                            act.outVar = tokens[t + 1];
                            if (act.outVar.GetLength() && act.outVar[0] == '$')
                                act.outVar = act.outVar.Mid(1);
                            t++;
                            continue;
                        }
                        if (tokens[t].Left(3) == "->$")
                        {
                            act.outVar = tokens[t].Mid(3);
                            continue;
                        }
                        SCRIPTARG a;
                        if (SplitKeyValue(tokens[t], a.key, a.val))
                            act.args.Add(a);
                    }
                }
                else
                {
                    g_Log.Note(Fmt("script line %u: action outside an 'on' block ignored", lineNo));
                }
            }
        }

        *eol = saved;
        p = saved ? eol + 1 : eol;
    }
    free(buf);
    return TRUE;
}

CAtlStringW CScript::Setting(const char *key, LPCWSTR pszDefault) const
{
    for (size_t i = m_settings.GetCount(); i > 0; i--)
    {
        if (m_settings[i - 1].key == key)
            return m_settings[i - 1].val;
    }
    return CAtlStringW(pszDefault);
}

BOOL CScript::HasSetting(const char *key) const
{
    for (size_t i = 0; i < m_settings.GetCount(); i++)
    {
        if (m_settings[i].key == key)
            return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------------------------------------
 * state, persisted text
 * --------------------------------------------------------------------------------------------- */

CTestSnapState::CTestSnapState()
    : m_bScriptLoaded(FALSE), m_bDirty(FALSE), m_bInitialized(FALSE), m_bInitHookRun(FALSE), m_hRoot(0), m_cRef(1)
{
}

CTestSnapState::~CTestSnapState()
{
}

HRESULT CTestSnapState::LoadText(const char *pText, UINT cb)
{
    CAtlStringA text(pText, cb);
    int pos = 0;
    m_scriptPath.Empty();
    m_logPath.Empty();
    m_state.Empty();
    for (;;)
    {
        CAtlStringA line = text.Tokenize("\n", pos);
        if (pos < 0)
            break;
        line.TrimRight("\r ");
        int eq = line.Find('=');
        if (eq <= 0)
            continue;
        CAtlStringA key = line.Left(eq), val = line.Mid(eq + 1);
        key.MakeLower();
        if (key == "script")
            m_scriptPath = val;
        else if (key == "log")
            m_logPath = val;
        else if (key == "state")
            m_state = val;
    }

    if (!m_logPath.IsEmpty())
        g_Log.Open(m_logPath);
    if (!m_scriptPath.IsEmpty())
    {
        m_bScriptLoaded = m_script.Load(m_scriptPath);
        if (!m_bScriptLoaded)
            g_Log.Note(Fmt("script %s could not be read", (const char *)m_scriptPath));
        else
        {
            CAtlStringW st = m_script.Setting("state", NULL);
            if (!st.IsEmpty() && m_state.IsEmpty())
            {
                char buf[256];
                WideCharToMultiByte(CP_UTF8, 0, st, -1, buf, sizeof(buf) - 1, NULL, NULL);
                buf[sizeof(buf) - 1] = '\0';
                m_state = buf;
            }
        }
    }
    g_Log.Note(Fmt("persist.loaded script=%s state=%s", (const char *)m_scriptPath, (const char *)m_state));
    MaybeRunInitHook();
    return S_OK;
}

HRESULT CTestSnapState::InitNewFromEnvironment()
{
    char script[MAX_PATH], log[MAX_PATH];
    DWORD ns = GetEnvironmentVariableA("MMCTESTSNAP_SCRIPT", script, sizeof(script));
    DWORD nl = GetEnvironmentVariableA("MMCTESTSNAP_LOG", log, sizeof(log));
    char text[2 * MAX_PATH + 32];
    UINT n = MmcTestSnapMakeState(text, sizeof(text), (ns && ns < sizeof(script)) ? script : NULL,
                                  (nl && nl < sizeof(log)) ? log : NULL, NULL);
    return LoadText(text, n);
}

CAtlStringA CTestSnapState::SaveText()
{
    char buf[3 * MAX_PATH + 64];
    UINT n = MmcTestSnapMakeState(buf, sizeof(buf), m_scriptPath.IsEmpty() ? NULL : (const char *)m_scriptPath,
                                  m_logPath.IsEmpty() ? NULL : (const char *)m_logPath,
                                  m_state.IsEmpty() ? NULL : (const char *)m_state);
    return CAtlStringA(buf, n);
}

void CTestSnapState::MaybeRunInitHook()
{
    if (m_bInitialized && m_bScriptLoaded && !m_bInitHookRun)
    {
        m_bInitHookRun = TRUE;
        HOOKCTX ctx(this, NULL);
        RunHook("cd.initialize", ctx);
    }
}

COOKIEENTRY *CTestSnapState::FindCookie(MMC_COOKIE cookie)
{
    for (size_t i = 0; i < m_cookies.GetCount(); i++)
    {
        if (m_cookies[i].cookie == cookie)
            return &m_cookies[i];
    }
    return NULL;
}

COOKIEENTRY *CTestSnapState::AddCookie(MMC_COOKIE cookie, int kind, const CAtlStringW &name)
{
    COOKIEENTRY *e = FindCookie(cookie);
    if (!e)
    {
        size_t i = m_cookies.AddEmpty();
        e = &m_cookies[i];
        e->cookie = cookie;
    }
    e->kind = kind;
    e->name = name;
    return e;
}

LONG_PTR CTestSnapState::GetVar(const char *name)
{
    for (size_t i = 0; i < m_vars.GetCount(); i++)
    {
        if (m_vars[i].name == name)
            return m_vars[i].value;
    }
    return 0;
}

void CTestSnapState::SetVar(const char *name, LONG_PTR v)
{
    for (size_t i = 0; i < m_vars.GetCount(); i++)
    {
        if (m_vars[i].name == name)
        {
            m_vars[i].value = v;
            return;
        }
    }
    size_t i = m_vars.AddEmpty();
    m_vars[i].name = name;
    m_vars[i].value = v;
}

LONG_PTR CTestSnapState::Num(const CAtlStringW &v)
{
    if (v.IsEmpty())
        return 0;
    if (v[0] == L'$')
    {
        char name[64];
        WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)v + 1, -1, name, sizeof(name) - 1, NULL, NULL);
        name[sizeof(name) - 1] = '\0';
        CAtlStringA n(name);
        n.MakeLower();
        return GetVar(n);
    }
    return (LONG_PTR)wcstol(v, NULL, 0);
}

/* ------------------------------------------------------------------------------------------------
 * running hooks
 * --------------------------------------------------------------------------------------------- */

BOOL CTestSnapState::Matches(const SCRIPTBLOCK &b, const char *hook, const HOOKCTX &ctx)
{
    if (b.hook != hook)
        return FALSE;
    if (!b.pos.IsEmpty())
    {
        BOOL bOk = FALSE;
        if (!lstrcmpiA(hook, "menu.command"))
            bOk = atol(b.pos) == ctx.cmd;
        else if (!lstrcmpiA(hook, "menu.add"))
            bOk = !lstrcmpiA(b.pos, ctx.comp ? "result" : "scope");
        else
            bOk = !lstrcmpiA(b.pos, EventName((MMC_NOTIFY_TYPE)ctx.event));
        if (!bOk)
            return FALSE;
    }
    for (size_t i = 0; i < b.filters.GetCount(); i++)
    {
        const SCRIPTARG &f = b.filters[i];
        LONG_PTR want = wcstol(f.val, NULL, 0);
        if (f.key == "arg" && want != ctx.arg)
            return FALSE;
        if (f.key == "cookie" && want != ctx.cookie)
            return FALSE;
    }
    return TRUE;
}

void CTestSnapState::RunHook(const char *hook, HOOKCTX &ctx)
{
    if (!m_bScriptLoaded)
        return;
    SetVar("arg", ctx.arg);
    SetVar("param", ctx.param);
    SetVar("cookie", ctx.cookie);
    SetVar("cmd", ctx.cmd);
    if (m_hRoot)
        SetVar("root", (LONG_PTR)m_hRoot);

    /* the block list can only grow while we run (never), the indices stay valid */
    for (size_t b = 0; b < m_script.m_blocks.GetCount(); b++)
    {
        if (!Matches(m_script.m_blocks[b], hook, ctx))
            continue;
        const SCRIPTBLOCK &blk = m_script.m_blocks[b];
        for (size_t a = 0; a < blk.actions.GetCount(); a++)
            ExecAction(blk.actions[a], ctx);
    }
}

/* ---- actions ------------------------------------------------------------------------------------- */

