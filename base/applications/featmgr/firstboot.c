/*
 * PROJECT:     ReactOS-Nitro Optional Features / Addon Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     optfeatures /firstboot: after logon, once the network is up, install the default components (the
 *              Default=1 entries of components.ini, in file order: PowerShell 7, Firefox, .NET Framework 4.8, plus the catalog entries with FirstBootDefault=1: the AAC decoder) with the "Installing additional
 *              components" window. Started by a HKLM Run entry. It runs to completion once and records the result;
 *              it never blocks logon (it is its own process), waits quietly and without a window while there is no
 *              network, and comes back at the next logon. A program the user installed at another place is left alone
 *              (its installer would update that copy in place). Switch it off: HKLM\SOFTWARE\ReactOS\Nitro\Featmgr
 *              AutoInstall=0 (DWORD) or delete the Run value "NitroComponents".
 * COPYRIGHT:   Copyright 2026 Tomas Srnka
 */

#include "featmgr.h"
#include <shellapi.h>
#include <strsafe.h>
#include <stdarg.h>
#include <namedobjtrust.h>
#include <tlhelp32.h>

/* kernel32 exports it (Windows Vista and later); the SDK headers of this tree do not declare it */
WINBASEAPI BOOL WINAPI QueryFullProcessImageNameW(HANDLE hProcess, DWORD dwFlags, LPWSTR lpExeName, PDWORD lpdwSize);

static const WCHAR KEY_FB[] = L"SOFTWARE\\ReactOS\\Nitro\\Featmgr";
#define MAX_ATTEMPTS 3

BOOL FmGetLogDir(LPWSTR buf, DWORD cch)
{
    WCHAR root[MAX_PATH];
    if (!FmGetRootDir(root, MAX_PATH)) return FALSE;
    CreateDirectoryW(root, NULL);
    if (FAILED(StringCchPrintfW(buf, cch, L"%s\\Logs", root))) return FALSE;
    return CreateDirectoryW(buf, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

void FmLogLine(LPCWSTR logFile, LPCWSTR fmt, ...)
{
    WCHAR text[1200], line[1300];
    char u8[4000];
    SYSTEMTIME st;
    HANDLE h;
    DWORD w;
    int n;
    va_list ap;

    if (!logFile || !logFile[0]) return;
    va_start(ap, fmt);
    _vsnwprintf(text, ARRAYSIZE(text) - 1, fmt, ap);
    va_end(ap);
    text[ARRAYSIZE(text) - 1] = L'\0';
    GetSystemTime(&st);
    StringCchPrintfW(line, ARRAYSIZE(line), L"%04u-%02u-%02uT%02u:%02u:%02uZ %s\r\n",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, text);
    n = WideCharToMultiByte(CP_UTF8, 0, line, -1, u8, sizeof(u8), NULL, NULL);
    if (n <= 1) return;
    h = CreateFileW(logFile, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    SetFilePointer(h, 0, NULL, FILE_END);
    WriteFile(h, u8, n - 1, &w, NULL);
    CloseHandle(h);
}

static BOOL GetDw(LPCWSTR name, DWORD *v)
{
    HKEY k;
    DWORD cb = sizeof(*v), type;
    BOOL ok = FALSE;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KEY_FB, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return FALSE;
    ok = RegQueryValueExW(k, name, NULL, &type, (LPBYTE)v, &cb) == ERROR_SUCCESS && type == REG_DWORD;
    RegCloseKey(k);
    return ok;
}

static void SetDw(LPCWSTR name, DWORD v)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, KEY_FB, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
    RegCloseKey(k);
}

static void SetSz(LPCWSTR name, LPCWSTR v)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, KEY_FB, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)v, (DWORD)((wcslen(v) + 1) * sizeof(WCHAR)));
    RegCloseKey(k);
}

static void Stamp(LPCWSTR name)
{
    SYSTEMTIME st;
    WCHAR t[40];
    GetSystemTime(&st);
    StringCchPrintfW(t, ARRAYSIZE(t), L"%04u-%02u-%02uT%02u:%02u:%02uZ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    SetSz(name, t);
}

static BOOL IsAdmin(void)
{
    BOOL is = FALSE;
    PSID sid = NULL;
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &sid))
    {
        if (!CheckTokenMembership(NULL, sid, &is)) is = FALSE;
        FreeSid(sid);
    }
    return is;
}

/* First start: a feature that needs a component setup left out, or that is the installed form of one, is not installed
 * by itself (see FmBlockedByLeftOutComponent) */
static BOOL BlockedByLeftOutComponent(LPCWSTR featureId, LPWSTR comp, DWORD cchComp)
{
    return FmBlockedByLeftOutComponent(featureId, TRUE, comp, cchComp);
}

/* the default components this machine still lacks, as jobs; first URL for the network probe */
static int NeededJobs(FM_JOB *jobs, int max, LPWSTR probeUrl, DWORD cch, LPCWSTR logFile)
{
    FM_COMPONENT *arr;
    FM_FEATURE *feats;
    WCHAR hostProbe[512];
    int n, i, k = 0, nf = FmEnumFeatures(&feats);
    WCHAR leftOut[64], other[MAX_PATH], otherVer[64];
    probeUrl[0] = L'\0';
    hostProbe[0] = L'\0';
    /* catalog entries that ask for it ([Feature] FirstBootDefault=1: the AAC decoder, a hosted pack): first, they are small.
     * Only a never-installed entry: one the user turned off is theirs to turn on again. */
    for (i = 0; i < nf && k < max; i++)
    {
        if (!feats[i].FirstBootDefault) continue;
        if (BlockedByLeftOutComponent(feats[i].Id, leftOut, ARRAYSIZE(leftOut)))
        {
            FmLogLine(logFile, L"%s: the component \"%s\" was left out at setup, skipped", feats[i].Id, leftOut);
            continue;
        }
        if (feats[i].State == FM_STATE_ENABLED) { FmLogLine(logFile, L"%s: already installed", feats[i].Id); continue; }
        if (feats[i].State == FM_STATE_DISABLED) { FmLogLine(logFile, L"%s: turned off by the user, left off", feats[i].Id); continue; }
        if (!feats[i].PayloadAvailable)
        {
            FmLogLine(logFile, L"%s: not available on this system (%s), skipped", feats[i].Id, feats[i].Unavailable[0] ? feats[i].Unavailable : L"payload not staged");
            continue;
        }
        ZeroMemory(&jobs[k], sizeof(jobs[k]));
        StringCchCopyW(jobs[k].id, FM_MAX_ID, feats[i].Id);
        StringCchCopyW(jobs[k].name, FM_MAX_NAME, feats[i].Name);
        jobs[k].action = FM_JOB_INSTALL;
        if (!hostProbe[0]) FmHostedProbeUrl(feats[i].ManifestPath, hostProbe, ARRAYSIZE(hostProbe));
        k++;
    }
    FmFree(feats);
    n = FmCompEnum(&arr);
    for (i = 0; i < n && k < max; i++)
    {
        FM_FEATURE f;
        if (!arr[i].Default || !arr[i].ArchOk) continue;
        if (BlockedByLeftOutComponent(arr[i].Id, leftOut, ARRAYSIZE(leftOut)))
        {
            FmLogLine(logFile, L"%s: the component \"%s\" was left out at setup, skipped", arr[i].Id, leftOut);
            continue;
        }
        if (FmCompDetect(&arr[i])) { FmLogLine(logFile, L"%s: already installed", arr[i].Id); continue; }
        /* a copy the user installed at another place is theirs: the installer of the default would update it in place */
        if (FmFindExistingInstall(arr[i].Name, other, ARRAYSIZE(other), otherVer, ARRAYSIZE(otherVer)))
        {
            FmLogLine(logFile, L"%s: already installed at %s%s%s%s, left alone", arr[i].Id, other,
                      otherVer[0] ? L" (version " : L"", otherVer, otherVer[0] ? L")" : L"");
            continue;
        }
        if (!FmFindFeature(arr[i].Id, &f)) { FmLogLine(logFile, L"%s: no catalog entry, skipped", arr[i].Id); continue; }
        ZeroMemory(&jobs[k], sizeof(jobs[k]));
        StringCchCopyW(jobs[k].id, FM_MAX_ID, arr[i].Id);
        StringCchCopyW(jobs[k].name, FM_MAX_NAME, arr[i].Name);
        jobs[k].action = FM_JOB_INSTALL;
        if (!probeUrl[0]) StringCchCopyW(probeUrl, cch, arr[i].Url);
        k++;
    }
    FmCompFree(arr);
    /* the network probe prefers a component's download address (as before); a pack host only when no component is needed */
    if (!probeUrl[0] && k) StringCchCopyW(probeUrl, cch, hostProbe);
    return k;
}

/* The patent notice of a first-boot default add-on, once, on the desktop after the install: informational (nothing was
 * waiting for a click), and it stays reachable in Optional Features (turning the entry on again shows it) and in the
 * licence texts the add-on installs. NoticeShown.<id> records that it was shown, so a retry or a later boot stays quiet. */
static void ShowFirstBootNotices(LPCWSTR logFile)
{
    FM_FEATURE *feats;
    int nf = FmEnumFeatures(&feats), i;
    DWORD acked = 0;
    /* NoticesAcknowledged=1: an unattended setup whose answer file says [Unattend] AcknowledgeAddonNotices = yes
     * (written by syssetup). The administrator accepted on the users' behalf: no box, but the entry counts as shown. */
    GetDw(L"NoticesAcknowledged", &acked);
    for (i = 0; i < nf; i++)
    {
        WCHAR val[96], msg[1100];
        DWORD shown = 0;
        if (!feats[i].FirstBootDefault || !feats[i].Notice[0] || feats[i].State != FM_STATE_ENABLED) continue;
        StringCchPrintfW(val, ARRAYSIZE(val), L"NoticeShown.%s", feats[i].Id);
        if (GetDw(val, &shown) && shown) continue;
        SetDw(val, 1);                                   /* before the box: it stays up until somebody closes it */
        if (acked)
        {
            FmLogLine(logFile, L"first boot: the notice of %s was acknowledged by the answer file, not shown", feats[i].Id);
            continue;
        }
        FmLogLine(logFile, L"first boot: showing the notice of %s", feats[i].Id);
        StringCchPrintfW(msg, ARRAYSIZE(msg), L"%s\n\nThis was turned on for you at first boot. You can turn it off any time in Optional Features (Start menu).",
                         feats[i].Notice);
        MessageBoxW(NULL, msg, feats[i].Name, MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST);
    }
    FmFree(feats);
}

int FmFirstBootMain(HINSTANCE hInst, LPCWSTR cmd)
{
    WCHAR log[MAX_PATH], url[512], sysdir[MAX_PATH], root[4];
    FM_JOB jobs[8];
    FM_UIRESULT res;
    HANDLE mutex;
    DWORD v = 0, waitMin = 30, attempts = 0, t0;
    BOOL force = cmd && wcsstr(cmd, L"/force");
    int n, rc;
    LPCWSTR wp = cmd ? wcsstr(cmd, L"/waitmin:") : NULL;

    (void)hInst;
    if (wp) waitMin = (DWORD)_wtoi(wp + 9);
    log[0] = L'\0';
    if (FmGetLogDir(log, ARRAYSIZE(log))) StringCchCatW(log, ARRAYSIZE(log), L"\\firstboot.log");

    mutex = CreateMutexW(NULL, FALSE, L"Global\\NitroFeatmgrFirstBoot");
    /* another logon already runs it; a mutex of that name that a less trusted process made (a Low one, another
       user) does not stop the first boot */
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS && NamedObjectIsTrusted(mutex, TRUE)) return 0;

    if (GetDw(L"AutoInstall", &v) && v == 0 && !force)
    {
        FmLogLine(log, L"first boot: switched off (AutoInstall=0)");
        return 0;
    }
    if (GetSystemDirectoryW(sysdir, MAX_PATH) && sysdir[1] == L':')
    {
        UINT dt;
        root[0] = sysdir[0]; root[1] = L':'; root[2] = L'\\'; root[3] = L'\0';
        dt = GetDriveTypeW(root);
        if ((dt == DRIVE_CDROM || dt == DRIVE_RAMDISK) && !force)
        {
            FmLogLine(log, L"first boot: running from a CD or RAM disk, nothing to install");
            return 0;
        }
    }
    if (!force && GetDw(L"Done", &v) && v == 1) return 0;                /* quiet: the common case on every later logon */
    if (!IsAdmin())
    {
        FmLogLine(log, L"first boot: this user is not an administrator, will try at the next logon");
        return 0;
    }
    GetDw(L"Attempts", &attempts);
    FmLogLine(log, L"first boot: started (attempt %lu)", attempts + 1);

    n = NeededJobs(jobs, ARRAYSIZE(jobs), url, ARRAYSIZE(url), log);
    /* whatever is installed already (the preinstalled pwsh, offline first boot included) is on the desktop and in Start now,
     * before any wait for the network or download */
    FmShellDefaults(0, NULL);
    if (!n)
    {
        FmLogLine(log, L"first boot: every default component is already installed, no window");
        SetDw(L"Done", 1);
        SetSz(L"Result", L"AlreadyInstalled");
        Stamp(L"CompletedUtc");
        return 0;
    }

    /* wait for the network without a window; the next logon tries again when it never comes up */
    t0 = GetTickCount();
    for (;;)
    {
        if (FmNetProbe(url, 10000)) break;
        if (GetTickCount() - t0 >= waitMin * 60000u)
        {
            FmLogLine(log, L"first boot: no network after %lu minutes, will try again at the next logon", waitMin);
            Stamp(L"LastTryUtc");
            SetSz(L"Result", L"WaitingForNetwork");
            return 0;
        }
        Sleep(15000);
    }
    FmLogLine(log, L"first boot: network is up (%lu s), %d component(s) to install", (GetTickCount() - t0) / 1000, n);
    n = NeededJobs(jobs, ARRAYSIZE(jobs), url, ARRAYSIZE(url), log);     /* somebody may have installed it meanwhile */
    if (!n)
    {
        SetDw(L"Done", 1);
        SetSz(L"Result", L"AlreadyInstalled");
        Stamp(L"CompletedUtc");
        return 0;
    }

    ZeroMemory(&res, sizeof(res));
    rc = FmRunJobsUI(NULL, jobs, n, FM_UI_AUTOCLOSE, log, &res);
    Stamp(L"LastTryUtc");
    if (rc == 0)
    {
        SetDw(L"Done", 1);
        SetSz(L"Result", L"Installed");
        Stamp(L"CompletedUtc");
        FmLogLine(log, L"first boot: finished, %d component(s) installed", res.ok);
    }
    else if (rc == 2)
    {
        /* the user said no: do not ask again at every logon; Turn features on or off installs it later */
        SetDw(L"Done", 1);
        SetSz(L"Result", L"Cancelled");
        Stamp(L"CompletedUtc");
        FmLogLine(log, L"first boot: cancelled by the user, will not run again");
    }
    else
    {
        attempts++;
        SetDw(L"Attempts", attempts);
        SetSz(L"LastError", res.firstError);
        SetSz(L"Result", L"Failed");
        FmLogLine(log, L"first boot: failed (attempt %lu of %d): %s", attempts, MAX_ATTEMPTS, res.firstError);
        if (attempts >= MAX_ATTEMPTS)
        {
            SetDw(L"Done", 1);
            FmLogLine(log, L"first boot: giving up; Turn NitroOS features on or off installs it on demand");
        }
    }
    /* last: the result is recorded already, so the box (it stays up until somebody closes it) holds nothing back */
    ShowFirstBootNotices(log);
    return rc;
}

/* The program that started this process: "<file description> (<file name>)", or the file name when the program has no
 * description. FALSE when the parent is gone or is not older than this process (its process id was used again). */
/* Characters a program's own text must not bring into our box or log: control characters (C0, DEL, C1, line breaks
 * included), the line and paragraph separators, and the marks that reorder the text around them */
static BOOL IsUnsafeChar(WCHAR c)
{
    return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x061C || c == 0x200E || c == 0x200F ||
           c == 0x2028 || c == 0x2029 || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069);
}

#define FM_MAX_PROGRAM_DESC 64

static BOOL GetRequestingProgram(LPWSTR out, DWORD cch)
{
    PROCESSENTRY32W pe;
    HANDLE snap, proc;
    DWORD self = GetCurrentProcessId(), parent = 0, len, size, dummy, *lang;
    FILETIME ownCreate, parentCreate, t1, t2, t3;
    WCHAR path[MAX_PATH], sub[64], *desc = NULL, shown[FM_MAX_PROGRAM_DESC + 4];
    LPCWSTR file;
    BYTE *ver = NULL;
    UINT vlen, n;
    BOOL ok = FALSE;

    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return FALSE;
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe))
    {
        do
        {
            if (pe.th32ProcessID == self) { parent = pe.th32ParentProcessID; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    if (!parent) return FALSE;

    proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent);
    if (!proc) return FALSE;
    len = ARRAYSIZE(path);
    if (GetProcessTimes(proc, &parentCreate, &t1, &t2, &t3) &&
        GetProcessTimes(GetCurrentProcess(), &ownCreate, &t1, &t2, &t3) &&
        CompareFileTime(&parentCreate, &ownCreate) <= 0 &&
        QueryFullProcessImageNameW(proc, 0, path, &len))
    {
        ok = TRUE;
    }
    CloseHandle(proc);
    if (!ok) return FALSE;

    file = wcsrchr(path, L'\\');
    file = file ? file + 1 : path;

    size = GetFileVersionInfoSizeW(path, &dummy);
    if (size && (ver = HeapAlloc(GetProcessHeap(), 0, size)) != NULL && GetFileVersionInfoW(path, 0, size, ver) &&
        VerQueryValueW(ver, L"\\VarFileInfo\\Translation", (void **)&lang, &vlen) && vlen >= sizeof(DWORD))
    {
        StringCchPrintfW(sub, ARRAYSIZE(sub), L"\\StringFileInfo\\%04x%04x\\FileDescription", LOWORD(*lang), HIWORD(*lang));
        if (!VerQueryValueW(ver, sub, (void **)&desc, &vlen) || vlen <= 1 || !desc[0])
            desc = NULL;
    }
    if (desc)
    {
        /* At most the characters the version resource holds, and at most FM_MAX_PROGRAM_DESC of them */
        for (n = 0; n < vlen && n < FM_MAX_PROGRAM_DESC && desc[n]; ++n)
            shown[n] = IsUnsafeChar(desc[n]) ? L' ' : desc[n];
        shown[n] = UNICODE_NULL;
        if (n == FM_MAX_PROGRAM_DESC && n < vlen && desc[n])
            StringCchCatW(shown, ARRAYSIZE(shown), L"...");
        StringCchPrintfW(out, cch, L"\"%s\" (%s)", shown, file);
    }
    else
        StringCchPrintfW(out, cch, L"%s", file);
    for (n = 0; out[n]; ++n)
    {
        if (IsUnsafeChar(out[n]))
            out[n] = L' ';
    }
    if (ver) HeapFree(GetProcessHeap(), 0, ver);
    return TRUE;
}

/* What the program cannot do while the feature is missing (the box of optfeatures /need) */
static void AppendWithoutText(LPWSTR text, size_t cch, LPCWSTR id)
{
    if (!_wcsicmp(id, L"wine-gecko"))
        StringCchCatW(text, cch, L"Without it the program cannot show web content: the parts of its windows that show "
                                 L"web pages, help or licence texts stay empty.\n\n");
    else
        StringCchCatW(text, cch, L"Without it the parts of the program that use this feature do not work.\n\n");
}

/* optfeatures /need:<id>: a program asked for an optional feature that is not installed (today: mshtml and Wine Gecko, when a
 * program embeds the browser control). Ask once, with the size of the download; on Yes the "Installing additional components"
 * window installs it and the program carries on when this process ends. Exit code 0: installed (or already there),
 * 1: the install failed, 2: the user said no or cancelled, 3: this user cannot install (not an administrator), 4: unknown feature. */
int FmNeedMain(HINSTANCE hInst, LPCWSTR cmd)
{
    WCHAR id[FM_MAX_ID], text[1400], log[MAX_PATH], prog[400], who[460];
    FM_FEATURE f;
    FM_COMPONENT c;
    FM_JOB job;
    FM_UIRESULT res;
    LPCWSTR p = cmd ? wcsstr(cmd, L"/need:") : NULL;
    size_t n;
    int rc;

    (void)hInst;
    if (!p) return 4;
    p += 6;
    n = wcscspn(p, L" \t\"");
    if (!n || n >= ARRAYSIZE(id)) return 4;
    wcsncpy(id, p, n);
    id[n] = L'\0';
    log[0] = L'\0';
    if (FmGetLogDir(log, ARRAYSIZE(log))) StringCchCatW(log, ARRAYSIZE(log), L"\\need.log");

    if (!FmFindFeature(id, &f))
    {
        FmLogLine(log, L"need %s: no such feature", id);
        return 4;
    }
    if (f.State == FM_STATE_ENABLED)
    {
        FmLogLine(log, L"need %s: already installed", id);
        return 0;
    }
    /* name the program that asks, and what it cannot do without the feature */
    if (GetRequestingProgram(prog, ARRAYSIZE(prog)))
        StringCchPrintfW(who, ARRAYSIZE(who), L"The program %s", prog);
    else
        StringCchCopyW(who, ARRAYSIZE(who), L"A program");
    FmLogLine(log, L"need %s: asked by %s", id, who);

    if (!IsAdmin())
    {
        StringCchPrintfW(text, ARRAYSIZE(text),
            L"%s needs the optional feature \"%s\", which is not installed.\n\n", who, f.Name);
        AppendWithoutText(text, ARRAYSIZE(text), f.Id);
        StringCchCatW(text, ARRAYSIZE(text),
            L"Only an administrator can install it (Turn NitroOS features on or off).");
        MessageBoxW(NULL, text, L"Optional feature needed", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
        FmLogLine(log, L"need %s: this user is not an administrator", id);
        return 3;
    }

    StringCchPrintfW(text, ARRAYSIZE(text), L"%s needs the optional feature \"%s\", which is not installed.\n\n", who, f.Name);
    AppendWithoutText(text, ARRAYSIZE(text), f.Id);
    if (!_wcsicmp(f.Provider, L"component") && FmCompLoad(f.Id, &c) && c.Size)
    {
        WCHAR tmp[120];
        StringCchPrintfW(tmp, ARRAYSIZE(tmp), L"Installing it downloads about %I64u MB from the internet.\n\n",
                         (FmCompTotalSize(&c) + (1u << 20) - 1) >> 20);
        StringCchCatW(text, ARRAYSIZE(text), tmp);
    }
    StringCchCatW(text, ARRAYSIZE(text), L"Install it now? If you choose No, you can install it later in Turn NitroOS features on or off.");
    if (MessageBoxW(NULL, text, L"Optional feature needed", MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND) != IDYES)
    {
        FmLogLine(log, L"need %s: declined", id);
        return 2;
    }

    ZeroMemory(&job, sizeof(job));
    StringCchCopyW(job.id, FM_MAX_ID, f.Id);
    StringCchCopyW(job.name, FM_MAX_NAME, f.Name);
    job.action = FM_JOB_INSTALL;
    ZeroMemory(&res, sizeof(res));
    rc = FmRunJobsUI(NULL, &job, 1, FM_UI_AUTOCLOSE, log, &res);
    FmLogLine(log, L"need %s: result %d (%s)", id, rc, res.firstError);
    return rc == 0 ? 0 : (rc == 2 ? 2 : 1);
}
