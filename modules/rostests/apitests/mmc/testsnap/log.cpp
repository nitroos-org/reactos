/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     MMC test snap-in: the call log and small formatting helpers
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "testsnap.h"
#include <stdio.h>
#include <stdarg.h>

CTestLog g_Log;

CAtlStringA Fmt(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    buf[sizeof(buf) - 1] = '\0';
    return CAtlStringA(buf);
}

CAtlStringA Narrow(LPCWSTR psz)
{
    if (!psz)
        return CAtlStringA("(null)");
    if (psz == (LPCWSTR)-1)
        return CAtlStringA("MMC_CALLBACK");
    char buf[512];
    int n = WideCharToMultiByte(CP_UTF8, 0, psz, -1, buf, sizeof(buf) - 1, NULL, NULL);
    if (n <= 0)
        buf[0] = '\0';
    else
        buf[sizeof(buf) - 1] = '\0';
    return Fmt("'%s'", buf);
}

/* ---- the notification names -------------------------------------------------------------------- */

static const struct { const char *name; MMC_NOTIFY_TYPE event; } s_Events[] =
{
    { "MMCN_ACTIVATE", MMCN_ACTIVATE }, { "MMCN_ADD_IMAGES", MMCN_ADD_IMAGES }, { "MMCN_BTN_CLICK", MMCN_BTN_CLICK },
    { "MMCN_CLICK", MMCN_CLICK }, { "MMCN_COLUMN_CLICK", MMCN_COLUMN_CLICK }, { "MMCN_CONTEXTMENU", MMCN_CONTEXTMENU },
    { "MMCN_CUTORMOVE", MMCN_CUTORMOVE }, { "MMCN_DBLCLICK", MMCN_DBLCLICK }, { "MMCN_DELETE", MMCN_DELETE },
    { "MMCN_DESELECT_ALL", MMCN_DESELECT_ALL }, { "MMCN_EXPAND", MMCN_EXPAND }, { "MMCN_HELP", MMCN_HELP },
    { "MMCN_MENU_BTNCLICK", MMCN_MENU_BTNCLICK }, { "MMCN_MINIMIZED", MMCN_MINIMIZED }, { "MMCN_PASTE", MMCN_PASTE },
    { "MMCN_PROPERTY_CHANGE", MMCN_PROPERTY_CHANGE }, { "MMCN_QUERY_PASTE", MMCN_QUERY_PASTE },
    { "MMCN_REFRESH", MMCN_REFRESH }, { "MMCN_REMOVE_CHILDREN", MMCN_REMOVE_CHILDREN }, { "MMCN_RENAME", MMCN_RENAME },
    { "MMCN_SELECT", MMCN_SELECT }, { "MMCN_SHOW", MMCN_SHOW }, { "MMCN_VIEW_CHANGE", MMCN_VIEW_CHANGE },
    { "MMCN_SNAPINHELP", MMCN_SNAPINHELP }, { "MMCN_CONTEXTHELP", MMCN_CONTEXTHELP }, { "MMCN_INITOCX", MMCN_INITOCX },
    { "MMCN_FILTER_CHANGE", MMCN_FILTER_CHANGE }, { "MMCN_FILTERBTN_CLICK", MMCN_FILTERBTN_CLICK },
    { "MMCN_RESTORE_VIEW", MMCN_RESTORE_VIEW }, { "MMCN_PRINT", MMCN_PRINT }, { "MMCN_PRELOAD", MMCN_PRELOAD },
    { "MMCN_LISTPAD", MMCN_LISTPAD }, { "MMCN_EXPANDSYNC", MMCN_EXPANDSYNC }, { "MMCN_COLUMNS_CHANGED", MMCN_COLUMNS_CHANGED },
    { "MMCN_CANPASTE_OUTOFPROC", MMCN_CANPASTE_OUTOFPROC },
};

const char *EventName(MMC_NOTIFY_TYPE event)
{
    for (UINT i = 0; i < _countof(s_Events); i++)
    {
        if (s_Events[i].event == event)
            return s_Events[i].name;
    }
    return "MMCN_?";
}

BOOL EventFromName(const char *name, MMC_NOTIFY_TYPE *pEvent)
{
    for (UINT i = 0; i < _countof(s_Events); i++)
    {
        if (!lstrcmpiA(s_Events[i].name, name))
        {
            *pEvent = s_Events[i].event;
            return TRUE;
        }
    }
    return FALSE;
}

CAtlStringA DescribeDataObject(IDataObject *pdo)
{
    if (!pdo)
        return CAtlStringA("NULL");
    if (IS_SPECIAL_DATAOBJECT(pdo))
        return Fmt("special(%ld)", (long)(LONG_PTR)pdo);
    CMmcDataObject *p = CMmcDataObject::FromDataObject(pdo);
    if (!p)
        return CAtlStringA("foreign");
    return Fmt("cookie:%ld,type:%s", (long)p->Cookie(), p->Type() == CCT_SCOPE ? "SCOPE" : p->Type() == CCT_RESULT ? "RESULT" : "OTHER");
}

/* ---- the log ----------------------------------------------------------------------------------- */

CTestLog::CTestLog()
    : m_depth(0), m_written(0), m_seq(1)
{
}

void CTestLog::Open(const char *pszPath)
{
    BOOL bFirst = m_path.IsEmpty();
    Flush();
    m_path = pszPath;

    /* the first log takes everything so far; a later one starts with the calls that have not returned yet */
    m_written = 0;
    if (!bFirst)
    {
        m_written = m_entries.GetCount();
        for (size_t i = 0; i < m_entries.GetCount(); i++)
        {
            if (!m_entries[i].hasHr && m_entries[i].kind != 2)
            {
                m_written = i;
                break;
            }
        }
    }
    if (!m_path.IsEmpty())
    {
        HANDLE h = CreateFileA(m_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
}

size_t CTestLog::Begin(int kind, const char *what, const CAtlStringA &args)
{
    size_t i = m_entries.AddEmpty();
    LOGENTRY &e = m_entries[i];
    e.seq = m_seq++;
    e.kind = kind;
    e.what = what;
    e.args = args;
    e.hr = S_OK;
    e.hasHr = FALSE;
    return i;
}

void CTestLog::End(size_t idx, HRESULT hr, const CAtlStringA &outArgs)
{
    if (idx >= m_entries.GetCount())
        return;
    LOGENTRY &e = m_entries[idx];
    e.hr = hr;
    e.hasHr = TRUE;
    if (!outArgs.IsEmpty())
    {
        if (!e.args.IsEmpty())
            e.args += " ";
        e.args += "out: ";
        e.args += outArgs;
    }
}

void CTestLog::Note(const CAtlStringA &text)
{
    Begin(2, "note", text);
    if (m_depth == 0)
        Flush();
}

void CTestLog::Flush()
{
    if (m_path.IsEmpty() || m_written >= m_entries.GetCount())
        return;
    HANDLE h = CreateFileA(m_path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return;
    SetFilePointer(h, 0, NULL, FILE_END);
    for (; m_written < m_entries.GetCount(); m_written++)
    {
        const LOGENTRY &e = m_entries[m_written];
        char hr[24];
        if (e.hasHr)
            sprintf(hr, "0x%08lX", (unsigned long)e.hr);
        else
            strcpy(hr, "-");
        CAtlStringA line = Fmt("%u\t%s\t%s\t%s\t%s\r\n", e.seq, e.kind == 0 ? "H>S" : e.kind == 1 ? "S>H" : "--",
                               (const char *)e.what, (const char *)e.args, hr);
        DWORD cb;
        WriteFile(h, (const char *)line, line.GetLength(), &cb, NULL);
    }
    CloseHandle(h);
}
