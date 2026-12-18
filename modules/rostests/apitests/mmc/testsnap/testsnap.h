/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     MMC test snap-in: internal declarations
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

#include <windows.h>
#include <ole2.h>
#include <atlbase.h>
#include <atlstr.h>
#include <mmc.h>
#include <commctrl.h>
#include <mmcsnapin.h>
#include "../tvec.h"
#include "mmctestsnap.h"

extern HINSTANCE g_hInstance;

/* ---- the call log ---------------------------------------------------------------------------------
 * One line per call, tab separated:  seq  dir  Interface::Method  args  result
 *   dir:  H>S  the host called the snap-in      S>H  the snap-in called the host      --  a note
 * Nested calls follow the call that caused them. The file is written whenever the outermost call returns. */

struct LOGENTRY
{
    UINT        seq;
    int         kind;       /* 0 = H>S, 1 = S>H, 2 = note */
    CAtlStringA what;
    CAtlStringA args;
    HRESULT     hr;
    BOOL        hasHr;
};

class CTestLog
{
public:
    CTestLog();
    void Open(const char *pszPath);         /* the file is created new; entries so far are written to it */
    size_t Begin(int kind, const char *what, const CAtlStringA &args);
    void End(size_t idx, HRESULT hr, const CAtlStringA &outArgs);
    void Note(const CAtlStringA &text);
    void Flush();
    int m_depth;

private:
    TVec<LOGENTRY> m_entries;
    CAtlStringA    m_path;
    size_t         m_written;
    UINT           m_seq;
};

extern CTestLog g_Log;

class CLogScope
{
public:
    CLogScope(int kind, const char *what, const CAtlStringA &args)
        : m_idx(g_Log.Begin(kind, what, args)) { g_Log.m_depth++; }
    HRESULT Done(HRESULT hr, const CAtlStringA &out = CAtlStringA(""))
    {
        g_Log.End(m_idx, hr, out);
        g_Log.m_depth--;
        if (g_Log.m_depth == 0)
            g_Log.Flush();
        m_done = TRUE;
        return hr;
    }
    ~CLogScope()
    {
        if (!m_done)
        {
            g_Log.m_depth--;
            if (g_Log.m_depth == 0)
                g_Log.Flush();
        }
    }
private:
    size_t m_idx;
    BOOL   m_done = FALSE;
};

CAtlStringA Fmt(const char *fmt, ...);
CAtlStringA Narrow(LPCWSTR psz);
CAtlStringA DescribeDataObject(IDataObject *pdo);
const char *EventName(MMC_NOTIFY_TYPE event);
BOOL EventFromName(const char *name, MMC_NOTIFY_TYPE *pEvent);

/* ---- the script ------------------------------------------------------------------------------------ */

struct SCRIPTARG
{
    CAtlStringA key;
    CAtlStringW  val;
};

struct SCRIPTACTION
{
    CAtlStringA     verb;
    TVec<SCRIPTARG> args;
    CAtlStringA     outVar;
    UINT            line;
};

struct SCRIPTBLOCK
{
    CAtlStringA          hook;
    CAtlStringA          pos;            /* event name, "scope"/"result", or a command id */
    TVec<SCRIPTARG>      filters;        /* arg=, cookie= */
    TVec<SCRIPTACTION>   actions;
};

class CScript
{
public:
    BOOL Load(const char *pszPath);
    TVec<SCRIPTBLOCK> m_blocks;
    TVec<SCRIPTARG>   m_settings;         /* "set key=value" lines */
    CAtlStringW Setting(const char *key, LPCWSTR pszDefault) const;
    BOOL HasSetting(const char *key) const;
};

/* ---- the snap-in state: one per IComponentData, shared with its components ------------------------- */

struct COOKIEENTRY
{
    MMC_COOKIE cookie;
    int        kind;                 /* 0 root, 1 folder, 2 item */
    CAtlStringW name;
    CAtlStringW cols[4];              /* texts of columns 1..4 for callback items */
};

struct VARENTRY
{
    CAtlStringA name;
    LONG_PTR    value;
};

class CTestSnapState;

/* what a component holds of its host; the script reaches the result pane through it */
struct COMPPTRS
{
    CComPtr<IConsole2>     pConsole;
    CComPtr<IHeaderCtrl2>  pHeader;
    CComPtr<IResultData2>  pResult;
    CComPtr<IConsoleVerb>  pVerb;
    CComPtr<IImageList>    pImages;
};

struct MENUDEF
{
    CAtlStringW name, status;
    LONG       cmd, ip, flags, special;
};

/* what a hook can reach */
struct HOOKCTX
{
    HOOKCTX(CTestSnapState *s, COMPPTRS *c)
        : state(s), comp(c), arg(0), param(0), cookie(0), cmd(0), event(0), pMenuCallback(NULL), pInsertionAllowed(NULL) { }

    CTestSnapState  *state;
    COMPPTRS        *comp;           /* NULL for IComponentData hooks */
    LONG_PTR         arg, param, cookie;
    LONG             cmd;            /* menu command id */
    LONG             event;          /* MMCN_* of a notification */
    /* menu hooks */
    IContextMenuCallback *pMenuCallback;
    const long           *pInsertionAllowed;
    TVec<MENUDEF>         menu;
};

class CTestSnapState
{
public:
    CTestSnapState();
    ~CTestSnapState();

    /* persisted text */
    HRESULT LoadText(const char *pText, UINT cb);       /* "key=value" lines; opens the log and loads the script */
    HRESULT InitNewFromEnvironment();
    CAtlStringA SaveText();

    void RunHook(const char *hook, HOOKCTX &ctx);
    void RunMenuHook(const char *hook, HOOKCTX &ctx);

    COOKIEENTRY *FindCookie(MMC_COOKIE cookie);
    COOKIEENTRY *AddCookie(MMC_COOKIE cookie, int kind, const CAtlStringW &name);
    LONG_PTR GetVar(const char *name);
    void SetVar(const char *name, LONG_PTR v);

    CScript           m_script;
    BOOL              m_bScriptLoaded;
    CAtlStringA       m_scriptPath, m_logPath, m_state;
    CAtlStringW        m_tmp;             /* a string handed out through a display-info call */
    BOOL              m_bDirty;
    TVec<COOKIEENTRY> m_cookies;
    TVec<VARENTRY>    m_vars;

    /* the console of IComponentData::Initialize */
    CComPtr<IConsole2>          m_pConsole;
    CComPtr<IConsoleNameSpace2> m_pNs;
    BOOL              m_bInitialized;
    BOOL              m_bInitHookRun;
    HSCOPEITEM        m_hRoot;
    LONG              m_cRef;

    void MaybeRunInitHook();
    LONG_PTR Num(const CAtlStringW &v);          /* a number, or $variable */

private:
    void ExecAction(const SCRIPTACTION &a, HOOKCTX &ctx);
    BOOL Matches(const SCRIPTBLOCK &b, const char *hook, const HOOKCTX &ctx);
};

/* ---- the COM objects ------------------------------------------------------------------------------- */

HRESULT CreateTestComponentData(IUnknown *pOuter, REFIID riid, void **ppv);
HRESULT CreateTestAbout(IUnknown *pOuter, REFIID riid, void **ppv);
HRESULT CreateTestControl(IUnknown *pOuter, REFIID riid, void **ppv);
void UnregisterControlClass();

void LogConsoleInterfaces(IUnknown *pConsole, const char *who);
IContextMenuCallback *CreateLoggingCallback(IContextMenuCallback *pReal);   /* releases nothing, AddRefs pReal */
