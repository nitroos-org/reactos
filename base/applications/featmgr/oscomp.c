/*
 * PROJECT:     ReactOS-Nitro Optional Features / Addon Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Operating system components that setup left out (the record under
 *              HKLM\SOFTWARE\ReactOS\Nitro\Components): list them as features and add them
 *              later from the installation medium (a drive or a folder, "/source:").
 *
 *              What a component is comes from components.inf of the medium (the same file setup
 *              used): its file patterns, what it needs, the registry lines it owns. The files come
 *              out of the cabinet of the medium, the registry lines out of registry.inf, the Start
 *              menu entries from shortcuts.inf. A file that belongs to a component that is still
 *              left out (SysWOW64\calc.exe: wow64 and accessories) is not copied, as at setup.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka
 */

#define COBJMACROS
#include "featmgr.h"
#include <setupapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <strsafe.h>
#ifdef FEATMGR_WOW64REG
#include "../../../dll/win32/syssetup/wow64reg.h"
#endif

#define COMPONENTS_KEY  L"SOFTWARE\\ReactOS\\Nitro\\Components"
#define LOGF(log, ...) do { if (log) { fwprintf((log), __VA_ARGS__); fflush(log); } } while (0)

#ifdef _WIN64
#define MEDIUM_ARCH_DIR L"amd64"
#else
#define MEDIUM_ARCH_DIR L"i386"
#endif

static WCHAR g_source[MAX_PATH];

void FmOsCompSetSource(LPCWSTR source)
{
    g_source[0] = L'\0';
    if (source && source[0])
        StringCchCopyW(g_source, ARRAYSIZE(g_source), source);
}

/* /force: add from a medium that is not the one the system was installed from (see CheckMedium) */
static BOOL g_force;

void FmOsCompSetForce(BOOL force)
{
    g_force = force;
}

/* A path from the medium (the cabinet inf of a disc or folder that anybody can have made), brought to the one form that every
 * check and every file operation here uses: '\' between the elements, no '.' or ' ' at the end of an element (the system drops
 * them when it opens the file). FALSE when it is not the path of a file inside the system folder: rooted, an empty element (so
 * also a "." or ".." one), a separator at the end, a character that no file name holds (a drive or stream colon, a wildcard, a
 * control character), an element that names a device (NUL, COM1.txt), or too long for out. */
static BOOL RelPathForm(LPCWSTR in, LPWSTR out, size_t cch)
{
    LPCWSTR p = in;
    size_t o = 0;

    for (;;)
    {
        LPCWSTR e = p, end;

        for (; *e && *e != L'\\' && *e != L'/'; e++)
            if (*e < L' ' || wcschr(L":*?\"<>|", *e)) return FALSE;
        for (end = e; end > p && (end[-1] == L'.' || end[-1] == L' '); end--) ;
        if (end == p) return FALSE;
        if (o + (size_t)(end - p) + 2 > cch) return FALSE;
        if (o) out[o++] = L'\\';
        while (p < end) out[o++] = *p++;
        if (!*e) break;
        p = e + 1;
    }
    out[o] = L'\0';
    return !FmHasDeviceName(out);
}

/* The same path with the names that the disk has for the elements that exist: an 8.3 name becomes the long name of its file. Only
 * a path with a '~' or a character outside ASCII can be another name of something; every other path is left as it is. FALSE when
 * a name cannot be looked up, or when the path does not fit below the Windows folder (cut off, it would name another file). */
static BOOL RelPathOnDisk(LPCWSTR win, LPWSTR rel, size_t cch)
{
    WCHAR full[MAX_PATH], out[MAX_PATH];
    WIN32_FIND_DATAW fd;
    LPCWSTR p;
    WCHAR *q, *next;
    HANDLE h;
    DWORD e;

    if (FAILED(StringCchPrintfW(full, ARRAYSIZE(full), L"%s\\%s", win, rel))) return FALSE;
    for (p = rel; *p && *p != L'~' && *p < 0x80; p++) ;
    if (!*p) return TRUE;

    out[0] = L'\0';
    StringCchCopyW(full, ARRAYSIZE(full), win);
    for (q = rel; q; q = next)
    {
        next = wcschr(q, L'\\');
        if (next) *next++ = L'\0';
        if (FAILED(StringCchCatW(full, ARRAYSIZE(full), L"\\")) || FAILED(StringCchCatW(full, ARRAYSIZE(full), q))) return FALSE;
        h = FindFirstFileW(full, &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            FindClose(h);
            q = fd.cFileName;
            PathRemoveFileSpecW(full);
            if (FAILED(StringCchCatW(full, ARRAYSIZE(full), L"\\")) || FAILED(StringCchCatW(full, ARRAYSIZE(full), q))) return FALSE;
        }
        else
        {
            e = GetLastError();
            if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND && e != ERROR_NO_MORE_FILES) return FALSE;
        }
        if ((out[0] && FAILED(StringCchCatW(out, ARRAYSIZE(out), L"\\"))) || FAILED(StringCchCatW(out, ARRAYSIZE(out), q))) return FALSE;
    }
    return SUCCEEDED(StringCchCopyW(rel, cch, out));
}

/* ---- the record ---------------------------------------------------------- */

static BOOL IdOk(LPCWSTR id)
{
    size_t n = wcslen(id), i;
    if (!n || n >= 32) return FALSE;
    for (i = 0; i < n; i++)
        if (!(iswalnum(id[i]) || id[i] == L'-' || id[i] == L'_')) return FALSE;
    return TRUE;
}

/* TRUE when setup recorded the component; installed / name from the record */
static BOOL RecordGet(LPCWSTR id, DWORD *installed, LPWSTR name, DWORD cchName)
{
    WCHAR key[160];
    HKEY hk;
    DWORD cb, type, v = 1;

    if (!IdOk(id)) return FALSE;
    StringCchPrintfW(key, ARRAYSIZE(key), COMPONENTS_KEY L"\\%s", id);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_QUERY_VALUE, &hk) != ERROR_SUCCESS) return FALSE;
    cb = sizeof(v);
    if (RegQueryValueExW(hk, L"Installed", NULL, &type, (LPBYTE)&v, &cb) != ERROR_SUCCESS || type != REG_DWORD) v = 1;
    if (installed) *installed = v;
    if (name && cchName)
    {
        cb = (cchName - 1) * sizeof(WCHAR);
        name[0] = L'\0';
        if (RegQueryValueExW(hk, L"Name", NULL, &type, (LPBYTE)name, &cb) != ERROR_SUCCESS || type != REG_SZ) name[0] = L'\0';
        else name[cb / sizeof(WCHAR)] = L'\0';
    }
    RegCloseKey(hk);
    return TRUE;
}

BOOL FmOsCompIsComponent(LPCWSTR id)
{
    return RecordGet(id, NULL, NULL, 0);
}

static BOOL PendingActive(LPCWSTR id, BOOL *realName);

/* A removal was started and did not end (the record is changed last, so "Installed" is still 1 then, with some of the files
 * gone). Two marks, both made before the first file is touched and cleared when the removal or a later add ends: "Removing" in
 * the record of the component, and the file <windir>\Featmgr\Removing-<id>.txt, which is flushed to the disk (FlushFileBuffers):
 * the hive is written lazily, and a guest that is killed in the middle must not find the files gone and no mark. */
static BOOL RemovingFile(LPCWSTR id, LPWSTR path, size_t cch)
{
    WCHAR win[MAX_PATH];

    if (!IdOk(id) || !GetWindowsDirectoryW(win, ARRAYSIZE(win))) return FALSE;
    return SUCCEEDED(StringCchPrintfW(path, cch, L"%s\\Featmgr\\Removing-%s.txt", win, id));
}

static BOOL IsRemoving(LPCWSTR id)
{
    WCHAR key[160], file[MAX_PATH];
    HKEY hk;
    DWORD v = 0, cb = sizeof(v), type;

    if (!IdOk(id)) return FALSE;
    if (RemovingFile(id, file, ARRAYSIZE(file)) && GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES) return TRUE;
    StringCchPrintfW(key, ARRAYSIZE(key), COMPONENTS_KEY L"\\%s", id);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_QUERY_VALUE, &hk) != ERROR_SUCCESS) return FALSE;
    if (RegQueryValueExW(hk, L"Removing", NULL, &type, (LPBYTE)&v, &cb) != ERROR_SUCCESS || type != REG_DWORD) v = 0;
    RegCloseKey(hk);
    return v != 0;
}

static void SetRemoving(LPCWSTR id, BOOL on)
{
    WCHAR key[160], file[MAX_PATH];
    HKEY hk;
    DWORD v = 1, got;

    if (!IdOk(id)) return;
    if (RemovingFile(id, file, ARRAYSIZE(file)))
    {
        if (on)
        {
            HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

            if (h != INVALID_HANDLE_VALUE)
            {
                WriteFile(h, "removing\r\n", 10, &got, NULL);
                FlushFileBuffers(h);
                CloseHandle(h);
            }
        }
        else
            DeleteFileW(file);
    }
    StringCchPrintfW(key, ARRAYSIZE(key), COMPONENTS_KEY L"\\%s", id);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_SET_VALUE, &hk) != ERROR_SUCCESS) return;
    if (on) RegSetValueExW(hk, L"Removing", 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
    else RegDeleteValueW(hk, L"Removing");
    RegFlushKey(hk);
    RegCloseKey(hk);
}

static void FillFeature(LPCWSTR id, FM_FEATURE *f)
{
    DWORD installed = 1;
    WCHAR name[FM_MAX_NAME];
    BOOL interrupted = IsRemoving(id);

    ZeroMemory(f, sizeof(*f));
    RecordGet(id, &installed, name, ARRAYSIZE(name));
    f->PendingReboot = PendingActive(id, NULL);
    StringCchCopyW(f->Id, ARRAYSIZE(f->Id), id);
    StringCchCopyW(f->Name, ARRAYSIZE(f->Name), name[0] ? name : id);
    f->Tier = FM_TIER_OS;
    f->Removable = FALSE;
    f->PayloadAvailable = TRUE;
    f->BuiltIn = installed != 0 && !interrupted;
    f->State = interrupted ? FM_STATE_DISABLED : (installed ? FM_STATE_ENABLED : FM_STATE_NOT_INSTALLED);
    StringCchCopyW(f->Group, ARRAYSIZE(f->Group), L"Components");
    if (interrupted)
        StringCchCopyW(f->Description, ARRAYSIZE(f->Description),
                       L"Its removal was interrupted: some files may be missing. Run \"featmgr /disable\" to finish the "
                       L"removal, or \"featmgr /enable\" (with the installation medium) to put it back.");
    else if (installed)
        StringCchCopyW(f->Description, ARRAYSIZE(f->Description),
                       L"An operating system component that is part of this installation.");
    else
        StringCchCopyW(f->Description, ARRAYSIZE(f->Description),
                       L"Left out when this system was installed. Turning it on copies it from the installation "
                       L"medium (the disc, or a folder given with /source:).");
}

BOOL FmOsCompFind(LPCWSTR id, FM_FEATURE *out)
{
    if (!FmOsCompIsComponent(id)) return FALSE;
    FillFeature(id, out);
    return TRUE;
}

int FmOsCompList(FM_FEATURE *out, int max)
{
    HKEY hk;
    int n = 0;
    DWORD i;
    WCHAR id[64];

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, COMPONENTS_KEY, 0, KEY_READ, &hk) != ERROR_SUCCESS) return 0;
    for (i = 0; n < max; i++)
    {
        DWORD cch = ARRAYSIZE(id);
        if (RegEnumKeyExW(hk, i, id, &cch, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        if (!IdOk(id)) continue;
        FillFeature(id, &out[n++]);
    }
    RegCloseKey(hk);
    return n;
}

/* ---- patterns ----------------------------------------------------------- */

/* Case-insensitive wildcard match: '*' = any run (also '\'), '?' = one character. The same rule as setup's
 * ComponentGlobMatch (base/setup/lib/components.c): a path is the same component file at setup and here. */
static BOOL Glob(LPCWSTR pat, LPCWSTR s)
{
    LPCWSTR sp = NULL, ss = NULL;

    while (*s)
    {
        if (*pat == L'*') { sp = ++pat; ss = s; }
        else if (*pat == L'?' || (*pat && towupper(*pat) == towupper(*s))) { pat++; s++; }
        else if (sp) { pat = sp; s = ++ss; }
        else return FALSE;
    }
    while (*pat == L'*') pat++;
    return *pat == L'\0';
}

typedef struct _PATLIST
{
    WCHAR **p;
    int n, cap;
    BOOL bad;               /* an entry is missing (no memory): the list must not be used to choose or refuse anything */
} PATLIST;

static void PatAdd(PATLIST *l, LPCWSTR s)
{
    if (l->n == l->cap)
    {
        int nc = l->cap ? l->cap * 2 : 32;
        WCHAR **np = l->p ? HeapReAlloc(GetProcessHeap(), 0, l->p, nc * sizeof(WCHAR *)) : HeapAlloc(GetProcessHeap(), 0, nc * sizeof(WCHAR *));
        if (!np) { l->bad = TRUE; return; }
        l->p = np; l->cap = nc;
    }
    l->p[l->n] = StrDupW(s);
    if (l->p[l->n]) l->n++;
    else l->bad = TRUE;
}

static void PatFree(PATLIST *l)
{
    int i;
    for (i = 0; i < l->n; i++) LocalFree(l->p[i]);
    if (l->p) HeapFree(GetProcessHeap(), 0, l->p);
    ZeroMemory(l, sizeof(*l));
}

static BOOL PatAny(const PATLIST *l, LPCWSTR s)
{
    int i;
    for (i = 0; i < l->n; i++)
        if (Glob(l->p[i], s)) return TRUE;
    return FALSE;
}

/* every value (field 1 on) of Key in Section of the components.inf of the medium (the [Strings] tokens are expanded) */
static void ReadFields(HINF inf, LPCWSTR section, LPCWSTR key, PATLIST *out)
{
    INFCONTEXT c;
    DWORD i, n;
    WCHAR v[512];

    if (!SetupFindFirstLineW(inf, section, key, &c)) return;
    n = SetupGetFieldCount(&c);
    for (i = 1; i <= n; i++)
        if (SetupGetStringFieldW(&c, i, v, ARRAYSIZE(v), NULL) && v[0])
            PatAdd(out, v);
}

/* ---- what an entry of components.inf may name ------------------------------------------------------------------ */

/* How an entry becomes a path: it does not. A "Files" entry is a pattern that is matched (Glob) against the destination paths
 * that the cabinet's own file lists give (folder of [Directories] + name, relative to the installation directory, BuildMap); an
 * entry only chooses among those paths, and a path that leaves the installation directory (RelPathForm) is dropped. An entry can
 * therefore not name a file that the medium's cabinet does not list under the installation directory. Even so an entry that
 * cannot mean "files of this component" is refused before anything is changed, because components.inf of a medium is data that
 * anybody can have made: a drive or stream colon, a rooted path, a '.' or '..' element, an empty element, a trailing
 * separator, and a pattern that starts with a wildcard (it would choose the files of every folder). */
static LPCWSTR FilesPatternProblem(LPCWSTR p)
{
    LPCWSTR q = p;
    size_t len = wcslen(p);

    if (!len) return L"is empty";
    if (wcschr(p, L':')) return L"names a drive or a stream (colon)";
    if (*p == L'\\' || *p == L'/') return L"is an absolute path";
    if (*p == L'*' || *p == L'?') return L"starts with a wildcard";
    if (p[len - 1] == L'\\' || p[len - 1] == L'/') return L"ends with a separator";
    while (*q)
    {
        LPCWSTR e = q;
        size_t n;

        while (*e && *e != L'\\' && *e != L'/') e++;
        n = (size_t)(e - q);
        if (!n) return L"has an empty element";
        if (n == 1 && q[0] == L'.') return L"has a '.' element";
        if (n == 2 && q[0] == L'.' && q[1] == L'.') return L"has a '..' element";
        q = *e ? e + 1 : e;
    }
    return NULL;
}

/* A "Registry" entry: Root\Key[\...] or Root\Key|Value, with the same wildcards. The root must be one setup uses, and below HKLM
 * the first two key elements must be spelled out (HKLM\SOFTWARE\* would own every line of the software hive). */
static LPCWSTR RegPatternProblem(LPCWSTR p)
{
    BOOL hklm = !_wcsnicmp(p, L"HKLM\\", 5);
    LPCWSTR q;
    int elem;

    if (!hklm && _wcsnicmp(p, L"HKCR\\", 5) && _wcsnicmp(p, L"HKCU\\", 5)) return L"does not start with HKLM\\, HKCR\\ or HKCU\\";
    q = p + 5;
    if (!*q) return L"names only a root";
    if (*q == L'*' || *q == L'?')
    {
        if (hklm || !q[1]) return L"starts with a wildcard below the root";
    }
    for (elem = 0; hklm && elem < 2; elem++)
    {
        LPCWSTR e = q;

        while (*e && *e != L'\\' && *e != L'|') e++;
        if (e == q || (*e != L'\\' && *e != L'|')) return L"HKLM entry without two literal key elements";
        for (; q < e; q++)
            if (*q == L'*' || *q == L'?') return L"HKLM entry with a wildcard in its first two key elements";
        q = e + 1;
    }
    return NULL;
}

/* TRUE when key is prefix or lies below it; belowOnly: only below it */
static BOOL KeyIn(LPCWSTR key, LPCWSTR prefix, BOOL belowOnly)
{
    size_t n = wcslen(prefix);

    if (_wcsnicmp(key, prefix, n)) return FALSE;
    return key[n] == L'\\' || (!key[n] && !belowOnly);
}

/* What a registry line of a medium may write or delete, whichever file of the medium it stands in (registry.inf, chosen by a
 * "Registry" entry, or a [<id>.Off] section of components.inf). RegPatternProblem looks at the shape of an entry; this is the list
 * of places the components of components.inf own: a line for any other place is refused, with the component it belongs to, before
 * anything is changed. A new component whose lines go somewhere else needs its place here. NULL root names are refused by RootOf. */
static BOOL RegTargetOk(WCHAR **f, int n)     /* the fields of the line, n >= 2: root, key, value name, flags, data... */
{
    LPCWSTR root = f[0], key = f[1];
    static const LPCWSTR software[] = {       /* below HKLM\SOFTWARE and HKLM\SOFTWARE\Wow6432Node */
        L"Classes\\Applications",
        L"Microsoft\\Windows\\CurrentVersion\\App Paths",
        L"Microsoft\\Windows NT\\CurrentVersion\\OpenGLDrivers",
        L"Microsoft\\WindowsRuntime"
    };
    static const LPCWSTR classes[] = {        /* HKCR: the file types of the accessories */
        L".rtf", L"rtffile", L"clpfile", L"fonfile", L"fntfile", L"ttffile", L"ttcfile", L"otffile", L"otcfile", L"SoundRec",
        L"MIDFile", L"CDAFile", L"AVIFile", L"jpegfile", L"bmpfile", L"pngfile", L"TIFImage.Document"
    };
    static const LPCWSTR services[] = { L"tcpsvcs", L"telnetd" };     /* only how they start: the DWORD automatic, on demand or disabled */
    static const WCHAR svcRoot[] = L"SYSTEM\\CurrentControlSet\\Services\\";
    LPCWSTR p;
    size_t i;

    /* one spelling of a key name: no empty element, no separator at the ends */
    if (!key[0]) return FALSE;
    for (p = key; *p; p++)
        if (*p < L' ' || (*p == L'\\' && (p == key || p[-1] == L'\\' || !p[1]))) return FALSE;

    if (!_wcsicmp(root, L"HKLM"))
    {
        if (!_wcsnicmp(key, svcRoot, ARRAYSIZE(svcRoot) - 1))
        {
            DWORD start;

            if (n < 5 || _wcsicmp(f[2], L"Start") || wcstoul(f[3], NULL, 0) != 0x00010001) return FALSE;
            start = wcstoul(f[4], NULL, 0);
            if (start < SERVICE_AUTO_START || start > SERVICE_DISABLED) return FALSE;
            for (i = 0; i < ARRAYSIZE(services); i++)
                if (!_wcsicmp(key + ARRAYSIZE(svcRoot) - 1, services[i])) return TRUE;
            return FALSE;
        }
        if (KeyIn(key, L"SOFTWARE\\Wow6432Node", TRUE)) p = key + 21;
        else if (KeyIn(key, L"SOFTWARE", TRUE)) p = key + 9;
        else return FALSE;
        for (i = 0; i < ARRAYSIZE(software); i++)
            if (KeyIn(p, software[i], TRUE)) return TRUE;
        return FALSE;
    }
    if (!_wcsicmp(root, L"HKCR"))
    {
        if (KeyIn(key, L"*\\OpenWithList", TRUE) || KeyIn(key, L"SystemFileAssociations", TRUE)) return TRUE;
        for (i = 0; i < ARRAYSIZE(classes); i++)
            if (KeyIn(key, classes[i], FALSE)) return TRUE;
    }
    return FALSE;
}

/* Files that a component entry must never be able to remove or replace: what the system needs to start and to log on, and the
 * feature manager itself. components.inf says in its own header that such files are not a component; this is the check that
 * holds even when an entry does choose one. Only the native system folder: SysWOW64 holds the 32-bit copies by design. rel is in
 * the form that BuildMap makes (RelPathForm, RelPathOnDisk): one spelling for each file. */
static BOOL ProtectedRel(LPCWSTR rel)
{
    static const LPCWSTR names[] = {
        L"system32\\ntoskrnl.exe", L"system32\\ntkrnlmp.exe", L"system32\\hal.dll", L"system32\\ntdll.dll", L"system32\\kernel32.dll",
        L"system32\\kernelbase.dll", L"system32\\smss.exe", L"system32\\csrss.exe", L"system32\\winlogon.exe", L"system32\\lsass.exe",
        L"system32\\services.exe", L"system32\\win32k.sys", L"system32\\user32.dll", L"system32\\gdi32.dll", L"system32\\advapi32.dll",
        L"system32\\featmgr.exe", L"system32\\optfeatures.exe", L"system32\\cmd.exe", L"system32\\userinit.exe", L"system32\\explorer.exe",
        L"explorer.exe", L"freeldr.sys", L"freeldr.ini", L"ntldr", L"bootmgr"
    };
    size_t i;

    for (i = 0; i < ARRAYSIZE(names); i++)
        if (!_wcsicmp(rel, names[i])) return TRUE;
    /* the folders themselves: a file of the component cannot have their names */
    if (!_wcsicmp(rel, L"system32") || !_wcsicmp(rel, L"system32\\config") || !_wcsicmp(rel, L"system32\\drivers")) return TRUE;
    if (!_wcsnicmp(rel, L"system32\\config\\", 16)) return TRUE;
    if (!_wcsnicmp(rel, L"system32\\drivers\\", 17) && _wcsnicmp(rel, L"system32\\drivers\\etc\\", 21)) return TRUE;
    return FALSE;
}

/* ---- the medium ---------------------------------------------------------- */

static BOOL FileThere(LPCWSTR dir, LPCWSTR name)
{
    WCHAR p[MAX_PATH];
    StringCchPrintfW(p, ARRAYSIZE(p), L"%s\\%s", dir, name);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

static BOOL IsMediumDir(LPCWSTR dir)
{
    return FileThere(dir, L"components.inf") && FileThere(dir, L"txtsetup.sif") && FileThere(dir, L"reactos.inf");
}

/* The folder of the medium that holds components.inf: the given path itself or its amd64/i386 folder; else the
 * root of every CD-ROM drive. */
static BOOL FindMedium(LPWSTR dir, DWORD cch, FILE *log, BOOL quiet)
{
    WCHAR cand[MAX_PATH], drives[256], *d;
    LPCWSTR given = g_source;

    if (given[0])
    {
        StringCchCopyW(cand, ARRAYSIZE(cand), given);
        PathRemoveBackslashW(cand);
        if (IsMediumDir(cand)) { StringCchCopyW(dir, cch, cand); return TRUE; }
        StringCchPrintfW(cand, ARRAYSIZE(cand), L"%s\\" MEDIUM_ARCH_DIR, given);
        if (IsMediumDir(cand)) { StringCchCopyW(dir, cch, cand); return TRUE; }
        if (quiet) return FALSE;
        LOGF(log, L"error: %s is not an installation medium (no components.inf, txtsetup.sif and reactos.inf there or in its " MEDIUM_ARCH_DIR L" folder)\n", given);
        FmSetLastMessage(L"%s is not an installation medium for this system. Give the folder or drive that holds the " MEDIUM_ARCH_DIR L" folder of the installation disc.", given);
        return FALSE;
    }
    if (GetLogicalDriveStringsW(ARRAYSIZE(drives) - 1, drives))
    {
        for (d = drives; *d; d += wcslen(d) + 1)
        {
            if (GetDriveTypeW(d) != DRIVE_CDROM) continue;
            StringCchPrintfW(cand, ARRAYSIZE(cand), L"%s" MEDIUM_ARCH_DIR, d);
            if (IsMediumDir(cand)) { StringCchCopyW(dir, cch, cand); return TRUE; }
        }
    }
    if (quiet) return FALSE;
    LOGF(log, L"error: no installation disc with this system's files was found in a CD/DVD drive; use /source:<folder or drive>\n");
    FmSetLastMessage(L"The installation disc was not found. Put the disc this system was installed from in the drive, or run: featmgr /enable <component> /source:<folder or drive>");
    return FALSE;
}

/* Identity of a medium: size, number of files and set id of its reactos.cab (CFHEADER), as setup recorded it (MediumId of the record) */
static BOOL MediumIdOf(LPCWSTR medium, LPWSTR id, size_t cch)
{
    WCHAR p[MAX_PATH];
    BYTE h[36];
    DWORD got = 0;
    HANDLE f;
    BOOL ok;

    StringCchPrintfW(p, ARRAYSIZE(p), L"%s\\reactos.cab", medium);
    f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    ok = ReadFile(f, h, sizeof(h), &got, NULL) && got == sizeof(h) && h[0] == 'M' && h[1] == 'S' && h[2] == 'C' && h[3] == 'F';
    CloseHandle(f);
    if (!ok) return FALSE;
    StringCchPrintfW(id, cch, L"%08lx-%04x-%04x", *(DWORD *)&h[8], (unsigned)*(WORD *)&h[28], (unsigned)*(WORD *)&h[32]);
    return TRUE;
}

/* Is this the medium the system was installed from? A record without MediumId (an older setup) is not checked. */
static BOOL CheckMedium(LPCWSTR medium, FILE *log)
{
    HKEY hk;
    WCHAR rec[40], have[40] = L"";
    DWORD cb = sizeof(rec) - sizeof(WCHAR), type;
    BOOL has = FALSE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, COMPONENTS_KEY, 0, KEY_QUERY_VALUE, &hk) == ERROR_SUCCESS)
    {
        has = RegQueryValueExW(hk, L"MediumId", NULL, &type, (LPBYTE)rec, &cb) == ERROR_SUCCESS && type == REG_SZ && cb >= sizeof(WCHAR);
        RegCloseKey(hk);
    }
    if (!has)
    {
        LOGF(log, L"note: the record of this system does not say which medium it was installed from: the medium is not checked\n");
        return TRUE;
    }
    rec[cb / sizeof(WCHAR)] = L'\0';
    rec[ARRAYSIZE(rec) - 1] = L'\0';
    if (MediumIdOf(medium, have, ARRAYSIZE(have)) && !_wcsicmp(have, rec)) return TRUE;
    if (g_force)
    {
        LOGF(log, L"warn: this medium is not the one the system was installed from (%s, recorded %s): added anyway (/force)\n", have, rec);
        return TRUE;
    }
    LOGF(log, L"error: this medium is not the one the system was installed from (its reactos.cab is not the recorded %s); use /force to add from it anyway\n", rec);
    FmSetLastMessage(L"This is not the installation disc this system was installed from (another build). Put the matching disc in the drive. Files of two builds should not be mixed.");
    return FALSE;
}

/* ---- file map ------------------------------------------------------------ */

typedef struct _MAPENTRY
{
    WCHAR *name;    /* name in the cabinet */
    WCHAR *rel;     /* destination relative to the Windows directory */
    BOOL used;
    int cab;        /* which cabinet of txtsetup.sif [Cabinets] */
    int ordinal;    /* how many members of that cabinet with the same name come before it (names are not unique: bin\testdata) */
} MAPENTRY;

/* How often each name has been seen in a cabinet (or its file list): the cabinet and its inf list the files in the same order */
typedef struct _NAMECOUNTS
{
    WCHAR **name;
    int *count;
    int n, cap;
    BOOL bad;               /* a name is missing (no memory): the counts are wrong from here on */
} NAMECOUNTS;

/* the number of earlier members called name; counts this one */
static int CountName(NAMECOUNTS *t, LPCWSTR name)
{
    int i;

    for (i = 0; i < t->n; i++)
        if (!_wcsicmp(t->name[i], name)) return t->count[i]++;
    if (t->n == t->cap)
    {
        int nc = t->cap ? t->cap * 2 : 512;
        WCHAR **nn = t->name ? HeapReAlloc(GetProcessHeap(), 0, t->name, nc * sizeof(WCHAR *)) : HeapAlloc(GetProcessHeap(), 0, nc * sizeof(WCHAR *));
        int *ncn;

        if (!nn) { t->bad = TRUE; return 0; }
        t->name = nn;
        ncn = t->count ? HeapReAlloc(GetProcessHeap(), 0, t->count, nc * sizeof(int)) : HeapAlloc(GetProcessHeap(), 0, nc * sizeof(int));
        if (!ncn) { t->bad = TRUE; return 0; }
        t->count = ncn;
        t->cap = nc;
    }
    t->name[t->n] = StrDupW(name);
    if (!t->name[t->n]) { t->bad = TRUE; return 0; }
    t->count[t->n] = 1;
    t->n++;
    return 0;
}

static void FreeNames(NAMECOUNTS *t)
{
    int i;

    for (i = 0; i < t->n; i++) LocalFree(t->name[i]);
    if (t->name) HeapFree(GetProcessHeap(), 0, t->name);
    if (t->count) HeapFree(GetProcessHeap(), 0, t->count);
    ZeroMemory(t, sizeof(*t));
}

typedef struct _FILEMAP
{
    MAPENTRY *e;
    int n, cap;
    ULONGLONG bytes;
    PATLIST installed;      /* full paths that were added, for the Start menu entries */
    PATLIST created;        /* full paths that did not exist before the add: a failed add deletes them */
    BOOL bad;               /* an entry is missing (no memory) */
} FILEMAP;

static void MapAdd(FILEMAP *m, LPCWSTR name, LPCWSTR rel, int cab, int ordinal)
{
    if (m->n == m->cap)
    {
        int nc = m->cap ? m->cap * 2 : 256;
        MAPENTRY *ne = m->e ? HeapReAlloc(GetProcessHeap(), 0, m->e, nc * sizeof(MAPENTRY)) : HeapAlloc(GetProcessHeap(), 0, nc * sizeof(MAPENTRY));
        if (!ne) { m->bad = TRUE; return; }
        m->e = ne; m->cap = nc;
    }
    m->e[m->n].name = StrDupW(name);
    m->e[m->n].rel = StrDupW(rel);
    m->e[m->n].used = FALSE;
    m->e[m->n].cab = cab;
    m->e[m->n].ordinal = ordinal;
    if (m->e[m->n].name && m->e[m->n].rel) m->n++;
    else
    {
        LocalFree(m->e[m->n].name);
        LocalFree(m->e[m->n].rel);
        m->bad = TRUE;
    }
}

static void MapFree(FILEMAP *m)
{
    int i;
    for (i = 0; i < m->n; i++) { LocalFree(m->e[i].name); LocalFree(m->e[i].rel); }
    if (m->e) HeapFree(GetProcessHeap(), 0, m->e);
    PatFree(&m->installed);
    PatFree(&m->created);
    ZeroMemory(m, sizeof(*m));
}

/* The files of the cabinets of the medium that belong to `mine` and to no pattern of `others`. The paths in the map are in the one
 * form of RelPathForm and RelPathOnDisk; the patterns are matched against that form too. */
static BOOL BuildMap(LPCWSTR medium, const PATLIST *mine, const PATLIST *others, FILEMAP *m, FILE *log)
{
    WCHAR path[MAX_PATH], cab[MAX_PATH], win[MAX_PATH], *dot;
    HINF txt, inf;
    INFCONTEXT c, fc, dc;
    UINT err;
    int cabIndex = 0;

    if (!GetWindowsDirectoryW(win, ARRAYSIZE(win))) return FALSE;
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\txtsetup.sif", medium);
    txt = SetupOpenInfFileW(path, NULL, INF_STYLE_WIN4, &err);
    if (txt == INVALID_HANDLE_VALUE) { LOGF(log, L"error: cannot read %s (%lu)\n", path, GetLastError()); return FALSE; }
    if (!SetupFindFirstLineW(txt, L"Cabinets", NULL, &c))
    {
        SetupCloseInfFile(txt);
        LOGF(log, L"error: %s lists no cabinet\n", path);
        return FALSE;
    }
    do
    {
        WCHAR dirId[32], dirv[MAX_PATH], src[MAX_PATH], tgt[MAX_PATH], given[2 * MAX_PATH], rel[MAX_PATH], sizeText[32];
        LPCWSTR d;
        BOOL ok;
        NAMECOUNTS seen = {0};
        int ord, cabNo;

        if (!SetupGetStringFieldW(&c, 1, cab, ARRAYSIZE(cab), NULL)) continue;
        cabNo = cabIndex++;
        StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\%s", medium, cab);
        dot = wcsrchr(path, L'.');
        if (dot) *dot = L'\0';
        {
            /* the copy of the inf with the sizes (reactos.sizes) when the medium has it, else the plain inf */
            WCHAR p2[MAX_PATH];
            StringCchPrintfW(p2, ARRAYSIZE(p2), L"%s.sizes", path);
            inf = SetupOpenInfFileW(p2, NULL, INF_STYLE_WIN4, &err);
            if (inf == INVALID_HANDLE_VALUE)
            {
                StringCchPrintfW(p2, ARRAYSIZE(p2), L"%s.inf", path);
                inf = SetupOpenInfFileW(p2, NULL, INF_STYLE_WIN4, &err);
            }
        }
        if (inf == INVALID_HANDLE_VALUE) { LOGF(log, L"error: cannot read the file list of %s\n", cab); SetupCloseInfFile(txt); return FALSE; }
        if (SetupFindFirstLineW(inf, L"SourceFiles", NULL, &fc))
        {
            do
            {
                if (!SetupGetStringFieldW(&fc, 0, src, ARRAYSIZE(src), NULL) ||
                    !SetupGetStringFieldW(&fc, 1, dirId, ARRAYSIZE(dirId), NULL)) continue;
                ord = CountName(&seen, src);      /* every file of the cabinet, selected or not */
                if (!SetupGetStringFieldW(&fc, 2, tgt, ARRAYSIZE(tgt), NULL)) tgt[0] = L'\0';
                if (!SetupFindFirstLineW(inf, L"Directories", dirId, &dc) || !SetupGetStringFieldW(&dc, 1, dirv, ARRAYSIZE(dirv), NULL))
                    continue;
                d = dirv;
                while (*d == L'\\') d++;
                if (*d) StringCchPrintfW(given, ARRAYSIZE(given), L"%s\\%s", d, tgt[0] ? tgt : src);
                else StringCchCopyW(given, ARRAYSIZE(given), tgt[0] ? tgt : src);

                ok = RelPathForm(given, rel, ARRAYSIZE(rel));
                if (!PatAny(mine, ok ? rel : given) || PatAny(others, ok ? rel : given)) continue;
                if (!ok || !RelPathOnDisk(win, rel, ARRAYSIZE(rel)))
                {
                    LOGF(log, L"warn: ignored, its destination leaves the system folder: %s\n", given);
                    continue;
                }
                if (PatAny(others, rel)) continue;      /* another component's file under its 8.3 name */
                MapAdd(m, src, rel, cabNo, ord);
                if (SetupGetStringFieldW(&fc, 3, sizeText, ARRAYSIZE(sizeText), NULL))
                    m->bytes += _wcstoui64(sizeText, NULL, 10);
            } while (SetupFindNextLine(&fc, &fc));
        }
        if (seen.bad) m->bad = TRUE;
        FreeNames(&seen);
        SetupCloseInfFile(inf);
    } while (SetupFindNextLine(&c, &c));
    SetupCloseInfFile(txt);
    if (m->bad || mine->bad || others->bad)
    {
        LOGF(log, L"error: not enough memory for the file list\n");
        return FALSE;
    }
    return m->n > 0;
}

static int AddRegistryLines(LPCWSTR medium, const PATLIST *mine, const PATLIST *others, PATLIST *prune, LPCWSTR check, FILE *log);
static BOOL ApplyOffLines(HINF inf, LPCWSTR id, BOOL check, FILE *log);

/* The message of a registry line that is refused in the check before anything is changed */
static void RegLineRefused(LPCWSTR id, WCHAR **f, int n, FILE *log)
{
    LOGF(log, L"error: a registry line of component '%s' is for a place, or has a value, that no component owns (%s\\%s|%s): refused, nothing was changed\n",
         id, f[0], f[1], n > 2 ? f[2] : L"");
    FmSetLastMessage(L"The component list of the medium makes '%s' change a registry key that is not its own (%s\\%s). Nothing was changed.", id, f[0], f[1]);
}

/* Refuse a component whose entries cannot be its own (see FilesPatternProblem, RegPatternProblem, RegTargetOk, ProtectedRel) before anything
 * is added or removed. The files it chooses are looked up as BuildMap does for the add and the removal. */
static HRESULT CheckComponent(HINF cinf, LPCWSTR medium, LPCWSTR id, FILE *log)
{
    PATLIST files = {0}, reg = {0}, none = {0};
    FILEMAP map;
    HRESULT hr = S_OK;
    LPCWSTR why;
    int i;

    ZeroMemory(&map, sizeof(map));
    ReadFields(cinf, id, L"Files", &files);
    ReadFields(cinf, id, L"Registry", &reg);
    for (i = 0; i < files.n && hr == S_OK; i++)
    {
        why = FilesPatternProblem(files.p[i]);
        if (why)
        {
            LOGF(log, L"error: the Files entry \"%s\" of component '%s' %s: refused, nothing was changed\n", files.p[i], id, why);
            FmSetLastMessage(L"The component list of the medium has an entry for '%s' that cannot be right (\"%s\" %s). Nothing was changed.", id, files.p[i], why);
            hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
    }
    for (i = 0; i < reg.n && hr == S_OK; i++)
    {
        why = RegPatternProblem(reg.p[i]);
        if (why)
        {
            LOGF(log, L"error: the Registry entry \"%s\" of component '%s' %s: refused, nothing was changed\n", reg.p[i], id, why);
            FmSetLastMessage(L"The component list of the medium has an entry for '%s' that cannot be right (\"%s\" %s). Nothing was changed.", id, reg.p[i], why);
            hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
    }
    if (hr == S_OK && files.n && !BuildMap(medium, &files, &none, &map, log))
    {
        /* the entries choose no file of this medium's cabinets (or the lists cannot be read) */
        LOGF(log, L"error: the medium lists no files for '%s': refused, nothing was changed\n", id);
        FmSetLastMessage(L"The installation medium has no files for the component '%s'. It may be a different version from this system. Nothing was changed.", id);
        hr = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }
    else if (hr == S_OK && files.n)
    {
        for (i = 0; i < map.n && hr == S_OK; i++)
        {
            if (ProtectedRel(map.e[i].rel))
            {
                LOGF(log, L"error: component '%s' would take in a protected system file (%s): refused, nothing was changed\n", id, map.e[i].rel);
                FmSetLastMessage(L"The component list of the medium makes '%s' include a protected system file (%s). Nothing was changed.", id, map.e[i].rel);
                hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            }
        }
    }
    /* the registry lines themselves: those the entries choose, and those of the left-out state */
    if (hr == S_OK && (AddRegistryLines(medium, &reg, &none, NULL, id, log) < 0 || !ApplyOffLines(cinf, id, TRUE, log)))
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    MapFree(&map);
    PatFree(&files);
    PatFree(&reg);
    return hr;
}

typedef struct _EXTRACT
{
    FILEMAP *map;
    WCHAR windir[MAX_PATH];
    FILE *log;
    int done;
    int total;
    DWORD error;
    ULONGLONG doneBytes;
    NAMECOUNTS seen;    /* members of the cabinet being read, by name */
    int cab;
    WCHAR last[MAX_PATH];   /* the file being written: named in the message when the cabinet read stops */
    WCHAR final[MAX_PATH];  /* viaTemp: the file that the member is meant for (the extraction goes to final + ".fmnew") */
    BOOL viaTemp;
} EXTRACT;

/* The data of a file is on the disk when this returns: a power cut after the record says "installed" must not leave a file whose
 * size is right and whose bytes are not yet written (the cache writes lazily, the same as for the hives). */
static void FlushPath(LPCWSTR path)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

    if (h != INVALID_HANDLE_VALUE)
    {
        FlushFileBuffers(h);
        CloseHandle(h);
    }
}

/* TRUE when both files hold the same bytes */
static BOOL SameContent(LPCWSTR a, LPCWSTR b)
{
    HANDLE ha, hb;
    LARGE_INTEGER sa, sb;
    BYTE *buf;
    BOOL same = FALSE;

    ha = CreateFileW(a, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    hb = CreateFileW(b, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    buf = HeapAlloc(GetProcessHeap(), 0, 2 * 65536);
    if (ha != INVALID_HANDLE_VALUE && hb != INVALID_HANDLE_VALUE && buf && GetFileSizeEx(ha, &sa) && GetFileSizeEx(hb, &sb) &&
        sa.QuadPart == sb.QuadPart)
    {
        for (;;)
        {
            DWORD ga, gb;

            if (!ReadFile(ha, buf, 65536, &ga, NULL) || !ReadFile(hb, buf + 65536, 65536, &gb, NULL) || ga != gb) break;
            if (!ga) { same = TRUE; break; }
            if (memcmp(buf, buf + 65536, ga)) break;
        }
    }
    if (buf) HeapFree(GetProcessHeap(), 0, buf);
    if (ha != INVALID_HANDLE_VALUE) CloseHandle(ha);
    if (hb != INVALID_HANDLE_VALUE) CloseHandle(hb);
    return same;
}

/* A member whose file is already there (a second run after the first was cut short, or an older copy) is extracted next to it and
 * compared: the same bytes leave the file alone, which matters for files that the system holds open (the 32-bit ntdll.dll of
 * SysWOW64 is mapped into processes and cannot be overwritten); other bytes replace it, and when that is refused the error names
 * the file. */
static BOOL FinishTemp(EXTRACT *x, LPCWSTR temp)
{
    if (SameContent(temp, x->final))
    {
        DeleteFileW(temp);
        return TRUE;
    }
    if (!MoveFileExW(temp, x->final, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DWORD e = GetLastError();

        LOGF(x->log, L"  error %lu: cannot replace %s\n", e, x->final);
        x->error = e;
        DeleteFileW(temp);
        return FALSE;
    }
    return TRUE;
}

static UINT CALLBACK CabCallback(PVOID ctx, UINT notif, UINT_PTR p1, UINT_PTR p2)
{
    EXTRACT *x = ctx;

    (void)p2;
    switch (notif)
    {
        case SPFILENOTIFY_FILEINCABINET:
        {
            FILE_IN_CABINET_INFO_W *fi = (FILE_IN_CABINET_INFO_W *)p1;
            int i, ord = CountName(&x->seen, fi->NameInCabinet);     /* the 2nd member called x.dll is the 2nd line called x.dll */
            for (i = 0; i < x->map->n; i++)
            {
                MAPENTRY *e = &x->map->e[i];
                WCHAR dir[MAX_PATH];

                if (e->used || e->cab != x->cab || e->ordinal != ord || _wcsicmp(e->name, fi->NameInCabinet)) continue;
                e->used = TRUE;
                StringCchPrintfW(fi->FullTargetName, MAX_PATH, L"%s\\%s", x->windir, e->rel);
                StringCchCopyW(x->last, ARRAYSIZE(x->last), fi->FullTargetName);
                StringCchCopyW(dir, ARRAYSIZE(dir), fi->FullTargetName);
                PathRemoveFileSpecW(dir);
                SHCreateDirectoryExW(NULL, dir, NULL);
                SetFileAttributesW(fi->FullTargetName, FILE_ATTRIBUTE_NORMAL);   /* an old read-only copy */
                x->viaTemp = FALSE;
                if (GetFileAttributesW(fi->FullTargetName) != INVALID_FILE_ATTRIBUTES)
                {
                    WCHAR temp[MAX_PATH];

                    if (SUCCEEDED(StringCchPrintfW(temp, ARRAYSIZE(temp), L"%s.fmnew", fi->FullTargetName)))
                    {
                        StringCchCopyW(x->final, ARRAYSIZE(x->final), fi->FullTargetName);
                        DeleteFileW(temp);          /* left by a power cut */
                        StringCchCopyW(fi->FullTargetName, MAX_PATH, temp);
                        x->viaTemp = TRUE;
                    }
                }
                if (x->viaTemp || GetFileAttributesW(fi->FullTargetName) == INVALID_FILE_ATTRIBUTES)
                    PatAdd(&x->map->created, fi->FullTargetName);
                return FILEOP_DOIT;
            }
            return FILEOP_SKIP;
        }
        case SPFILENOTIFY_FILEEXTRACTED:
        {
            FILEPATHS_W *fp = (FILEPATHS_W *)p1;
            if (fp->Win32Error != NO_ERROR)
            {
                x->error = fp->Win32Error;
                LOGF(x->log, L"  error %lu: %s\n", fp->Win32Error, x->viaTemp ? x->final : fp->Target);
                if (x->viaTemp) DeleteFileW(fp->Target);
            }
            else if (x->viaTemp)
            {
                if (FinishTemp(x, fp->Target))
                {
                    FlushPath(x->final);
                    x->done++;
                    PatAdd(&x->map->installed, x->final);
                }
            }
            else
            {
                FlushPath(fp->Target);
                x->done++;
                PatAdd(&x->map->installed, fp->Target);
            }
            x->viaTemp = FALSE;
            return NO_ERROR;
        }
        case SPFILENOTIFY_NEEDNEWCABINET:
            return ERROR_FILE_NOT_FOUND;
    }
    return NO_ERROR;
}

/* An add that failed while it copied: the files that were not there before go again. A file that replaced an older copy stays. */
static void DeleteCreated(const FILEMAP *m, FILE *log)
{
    int i, gone = 0;

    for (i = 0; i < m->created.n; i++)
    {
        if (DeleteFileW(m->created.p[i])) gone++;
        else if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND)
            LOGF(log, L"  warn: cannot delete %s (%lu)\n", m->created.p[i], GetLastError());
    }
    LOGF(log, L"the add failed: %d files that it had made were deleted\n", gone);
}

/* ---- registry lines ------------------------------------------------------ */

/* Split one INF line into fields: commas outside quotes, quotes removed ("" is a quote). Returns the count. */
static int SplitLine(WCHAR *line, WCHAR **fields, int max)
{
    int n = 0;
    WCHAR *r = line, *w;

    while (*r && n < max)
    {
        while (*r == L' ' || *r == L'\t') r++;
        fields[n++] = w = r;
        if (*r == L'"')
        {
            r++;
            for (;;)
            {
                if (!*r) break;
                if (*r == L'"' && r[1] == L'"') { *w++ = L'"'; r += 2; continue; }
                if (*r == L'"') { r++; break; }
                *w++ = *r++;
            }
            while (*r && *r != L',') r++;
        }
        else
        {
            WCHAR *start = r;
            while (*r && *r != L',') { *w++ = *r++; }
            /* trailing blanks */
            while (w > start && (w[-1] == L' ' || w[-1] == L'\t')) w--;
        }
        if (*r == L',') r++;
        *w = L'\0';
    }
    return n;
}

static HKEY RootOf(LPCWSTR s)
{
    if (!_wcsicmp(s, L"HKLM")) return HKEY_LOCAL_MACHINE;
    if (!_wcsicmp(s, L"HKCR")) return HKEY_CLASSES_ROOT;
    if (!_wcsicmp(s, L"HKCU")) return HKEY_CURRENT_USER;
    return NULL;
}

/* One AddReg line of registry.inf (fields: root, key, value name, flags, data...), into the key it names. */
static BOOL ApplyRegLineOne(WCHAR **f, int n, FILE *log)
{
    HKEY root = RootOf(f[0]), hk;
    DWORD flags = 0, type = REG_SZ, cb;
    BYTE *data = NULL, tmp[16];
    LONG rc;
    int i;

    if (!root || n < 2) return FALSE;
    if (n > 3 && f[3][0]) flags = wcstoul(f[3], NULL, 0);
    if (flags & 0x4) return TRUE;                    /* delete value: not an add */
    rc = RegCreateKeyExW(root, f[1], 0, NULL, 0, KEY_SET_VALUE, NULL, &hk, NULL);
    if (rc != ERROR_SUCCESS)
    {
        LOGF(log, L"  warn: cannot create %s\\%s (%ld)\n", f[0], f[1], rc);
        return FALSE;
    }
    if (flags & 0x10) { RegCloseKey(hk); return TRUE; }   /* key only */

    switch (flags & 0xFFFF0001)
    {
        case 0x00000000: type = REG_SZ; break;
        case 0x00010000: type = REG_MULTI_SZ; break;
        case 0x00020000: type = REG_EXPAND_SZ; break;
        case 0x00000001: type = REG_BINARY; break;
        case 0x00010001: type = REG_DWORD; break;
        case 0x00020001: type = REG_NONE; break;
        default: type = flags >> 16; break;
    }
    if (type == REG_DWORD)
    {
        DWORD v = (n > 4) ? wcstoul(f[4], NULL, 0) : 0;
        CopyMemory(tmp, &v, sizeof(v));
        rc = RegSetValueExW(hk, n > 2 ? f[2] : L"", 0, type, tmp, sizeof(v));
    }
    else if (type == REG_BINARY || type == REG_NONE)
    {
        BYTE *buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n + 1);
        for (cb = 0, i = 4; buf && i < n; i++) if (f[i][0]) buf[cb++] = (BYTE)wcstoul(f[i], NULL, 16);
        rc = buf ? RegSetValueExW(hk, n > 2 ? f[2] : L"", 0, type, buf, cb) : ERROR_NOT_ENOUGH_MEMORY;
        if (buf) HeapFree(GetProcessHeap(), 0, buf);
    }
    else if (type == REG_MULTI_SZ)
    {
        size_t total = 1;
        WCHAR *buf, *w;
        for (i = 4; i < n; i++) total += wcslen(f[i]) + 1;
        buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (total + 1) * sizeof(WCHAR));
        for (w = buf, i = 4; buf && i < n; i++) { StringCchCopyW(w, total - (w - buf), f[i]); w += wcslen(f[i]) + 1; }
        rc = buf ? RegSetValueExW(hk, n > 2 ? f[2] : L"", 0, type, (BYTE *)buf, (DWORD)((w - buf + 1) * sizeof(WCHAR))) : ERROR_NOT_ENOUGH_MEMORY;
        if (buf) HeapFree(GetProcessHeap(), 0, buf);
    }
    else
    {
        LPCWSTR s = (n > 4) ? f[4] : L"";
        rc = RegSetValueExW(hk, n > 2 ? f[2] : L"", 0, type, (const BYTE *)s, (DWORD)((wcslen(s) + 1) * sizeof(WCHAR)));
    }
    RegCloseKey(hk);
    (void)data;
    if (rc != ERROR_SUCCESS)
        LOGF(log, L"  warn: cannot set a value of %s\\%s (%ld)\n", f[0], f[1], rc);
    return rc == ERROR_SUCCESS;
}

/* The inverse of ApplyRegLineOne for removing a component: the value the line sets is deleted (a line that deletes a value, or
 * only makes a key, deletes nothing). The key is remembered in prune: PruneKeys deletes it afterwards when nothing is left in it. */
static BOOL RemoveRegLineOne(WCHAR **f, int n, PATLIST *prune, FILE *log)
{
    HKEY root = RootOf(f[0]), hk;
    DWORD flags = 0;
    WCHAR full[MAX_PATH * 2];

    if (!root || n < 2) return FALSE;
    if (n > 3 && f[3][0]) flags = wcstoul(f[3], NULL, 0);
    if (flags & 0x4) return TRUE;
    if (!(flags & 0x10) && RegOpenKeyExW(root, f[1], 0, KEY_SET_VALUE, &hk) == ERROR_SUCCESS)
    {
        if (RegDeleteValueW(hk, n > 2 ? f[2] : L"") == ERROR_SUCCESS)
            LOGF(log, L"  registry value removed: %s\\%s|%s\n", f[0], f[1], n > 2 ? f[2] : L"");
        RegCloseKey(hk);
    }
    if (SUCCEEDED(StringCchPrintfW(full, ARRAYSIZE(full), L"%s\\%s", f[0], f[1])))
        PatAdd(prune, full);
    return TRUE;
}

/* Delete the keys that RemoveRegLineOne touched and that hold no value and no subkey now, the longest names first (a
 * subkey goes before its parent). A key somebody else put a value in stays. */
static int PruneKeys(PATLIST *prune, FILE *log)
{
    int i, j, gone = 0;

    for (i = 0; i < prune->n; i++)       /* longest first: a plain selection sort, the list is short */
        for (j = i + 1; j < prune->n; j++)
            if (wcslen(prune->p[j]) > wcslen(prune->p[i])) { WCHAR *t = prune->p[i]; prune->p[i] = prune->p[j]; prune->p[j] = t; }
    for (i = 0; i < prune->n; i++)
    {
        WCHAR *key = wcschr(prune->p[i], L'\\'), root[8];
        HKEY hroot, hk;
        DWORD subs = 1, vals = 1;

        if (!key || (size_t)(key - prune->p[i]) >= ARRAYSIZE(root)) continue;
        CopyMemory(root, prune->p[i], (key - prune->p[i]) * sizeof(WCHAR));
        root[key - prune->p[i]] = L'\0';
        key++;
        hroot = RootOf(root);
        if (!hroot || RegOpenKeyExW(hroot, key, 0, KEY_QUERY_VALUE, &hk) != ERROR_SUCCESS) continue;
        if (RegQueryInfoKeyW(hk, NULL, NULL, NULL, &subs, NULL, NULL, &vals, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) subs = vals = 1;
        RegCloseKey(hk);
        if (!subs && !vals && RegDeleteKeyW(hroot, key) == ERROR_SUCCESS)
        {
            gone++;
            LOGF(log, L"  registry key removed: %s\n", prune->p[i]);
        }
    }
    return gone;
}

/* A line for HKLM\SYSTEM\CurrentControlSet is a line of the control set that setup builds and then copies (ControlSet002 is
 * that copy, taken when setup ends): a Standard installation has the value in both, so the add writes it to every control set
 * that exists, not only to the current one. With prune (removing a component) the same lines are deleted instead. */
static BOOL ApplyRegLine(WCHAR **f, int n, PATLIST *prune, FILE *log)
{
    static const WCHAR prefix[] = L"SYSTEM\\CurrentControlSet\\";
    BOOL ok = prune ? RemoveRegLineOne(f, n, prune, log) : ApplyRegLineOne(f, n, log);

    if (ok && n >= 2 && n <= 64 && RootOf(f[0]) == HKEY_LOCAL_MACHINE && !_wcsnicmp(f[1], prefix, ARRAYSIZE(prefix) - 1))
    {
        HKEY hk;
        DWORD cur = 1, cb = sizeof(cur), type, k;

        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\Select", 0, KEY_QUERY_VALUE, &hk) == ERROR_SUCCESS)
        {
            if (RegQueryValueExW(hk, L"Current", NULL, &type, (LPBYTE)&cur, &cb) != ERROR_SUCCESS || type != REG_DWORD) cur = 1;
            RegCloseKey(hk);
        }
        for (k = 1; k <= 9; k++)
        {
            WCHAR set[40], alt[MAX_PATH + 40];
            WCHAR *g[64];
            int i;

            if (k == cur) continue;
            StringCchPrintfW(set, ARRAYSIZE(set), L"SYSTEM\\ControlSet%03lu", k);
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, set, 0, KEY_QUERY_VALUE, &hk) != ERROR_SUCCESS) continue;
            RegCloseKey(hk);
            StringCchPrintfW(alt, ARRAYSIZE(alt), L"%s\\%s", set, f[1] + ARRAYSIZE(prefix) - 1);
            for (i = 0; i < n; i++) g[i] = f[i];
            g[1] = alt;
            if (prune) RemoveRegLineOne(g, n, prune, log);
            else ApplyRegLineOne(g, n, log);
        }
    }
    return ok;
}

#define INF_TEXT_MAX (64u << 20)      /* registry.inf of our medium has under 3 MB */

/* The whole text of a file of the medium (UTF-16 with a byte order mark, else UTF-8), ended by a NUL; the caller frees it. A file
 * above INF_TEXT_MAX is refused, so that no size below can wrap. */
static DWORD ReadInfText(LPCWSTR path, WCHAR **out)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER size;
    DWORD got = 0, err = ERROR_SUCCESS;
    BYTE *raw = NULL;
    WCHAR *text = NULL;

    *out = NULL;
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    if (!GetFileSizeEx(h, &size)) err = GetLastError();
    else if (size.QuadPart < 0 || size.QuadPart > INF_TEXT_MAX) err = ERROR_FILE_TOO_LARGE;
    else if (!(raw = HeapAlloc(GetProcessHeap(), 0, size.LowPart + sizeof(WCHAR)))) err = ERROR_NOT_ENOUGH_MEMORY;
    else if (!ReadFile(h, raw, size.LowPart, &got, NULL)) err = GetLastError();
    else if (got != size.LowPart) err = ERROR_HANDLE_EOF;
    CloseHandle(h);
    if (err == ERROR_SUCCESS)
    {
        raw[got] = raw[got + 1] = 0;
        if (got >= 2 && raw[0] == 0xFF && raw[1] == 0xFE)
        {
            /* registry.inf of the medium is UTF-16 (the build converts the hive files) */
            size_t n = got / sizeof(WCHAR) - 1;

            text = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
            if (text)
            {
                CopyMemory(text, raw + sizeof(WCHAR), n * sizeof(WCHAR));
                text[n] = L'\0';
            }
            else err = ERROR_NOT_ENOUGH_MEMORY;
        }
        else
        {
            const char *src = (const char *)raw + (got >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF ? 3 : 0);
            int n = MultiByteToWideChar(CP_UTF8, 0, src, -1, NULL, 0);

            if (n <= 0) err = GetLastError();
            else if (!(text = HeapAlloc(GetProcessHeap(), 0, (size_t)n * sizeof(WCHAR)))) err = ERROR_NOT_ENOUGH_MEMORY;
            else if (!MultiByteToWideChar(CP_UTF8, 0, src, -1, text, n)) err = GetLastError();
        }
    }
    if (raw) HeapFree(GetProcessHeap(), 0, raw);
    if (err != ERROR_SUCCESS && text) HeapFree(GetProcessHeap(), 0, text);
    else *out = text;
    return err;
}

/* The AddReg lines of registry.inf of the medium that a component being added owns (and no left-out one does). With prune
 * (removing a component) the values of the lines that it owns are deleted instead, and the key names go to prune. With check (the
 * id of a component) nothing is changed: the answer is -1 when one of the lines is for a place that RegTargetOk does not allow.
 * It is -1, too, when the file is there and cannot be read whole. */
static int AddRegistryLines(LPCWSTR medium, const PATLIST *mine, const PATLIST *others, PATLIST *prune, LPCWSTR check, FILE *log)
{
    WCHAR path[MAX_PATH];
    WCHAR *text, *line, *next;
    DWORD err;
    int count = 0;

    if (!mine->n && !mine->bad) return 0;
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\registry.inf", medium);
    err = mine->bad || others->bad ? ERROR_NOT_ENOUGH_MEMORY : ReadInfText(path, &text);
    if (err == ERROR_FILE_NOT_FOUND)
    {
        if (!check) LOGF(log, L"warn: no registry.inf on the medium: the registry lines of the component were not added\n");
        return 0;
    }
    if (err != ERROR_SUCCESS)
    {
        LOGF(log, L"error: cannot read %s (%lu)%s\n", path, err, check ? L": refused, nothing was changed" : L"");
        FmSetLastMessage(L"The registry lines on the installation medium cannot be read (error %lu).", err);
        return -1;
    }

    for (line = text; *line; line = next)
    {
        WCHAR *e = line, *fields[64], logical[4096];
        size_t used = 0;
        int nf;
        WCHAR keyPath[MAX_PATH + 8], valPath[MAX_PATH * 2 + 8];

        /* one logical line: a trailing backslash continues it */
        logical[0] = L'\0';
        for (;;)
        {
            e = line;
            while (*e && *e != L'\r' && *e != L'\n') e++;
            {
                size_t len = (size_t)(e - line);
                BOOL cont = len && line[len - 1] == L'\\';
                if (cont) len--;
                if (used + len < ARRAYSIZE(logical) - 1) { CopyMemory(logical + used, line, len * sizeof(WCHAR)); used += len; logical[used] = L'\0'; }
                next = e;
                while (*next == L'\r' || *next == L'\n') next++;
                if (!cont || !*next) break;
                line = next;
                while (*line == L' ' || *line == L'\t') line++;
            }
        }
        if (!(logical[0] == L'H' && logical[1] == L'K')) continue;
        nf = SplitLine(logical, fields, ARRAYSIZE(fields));
        if (nf < 2 || !RootOf(fields[0])) continue;
        StringCchPrintfW(keyPath, ARRAYSIZE(keyPath), L"%s\\%s", fields[0], fields[1]);
        StringCchPrintfW(valPath, ARRAYSIZE(valPath), L"%s|%s", keyPath, nf > 2 ? fields[2] : L"");
        if (!(PatAny(mine, keyPath) || (nf > 2 && fields[2][0] && PatAny(mine, valPath)))) continue;
        if (PatAny(others, keyPath) || (nf > 2 && fields[2][0] && PatAny(others, valPath))) continue;
        if (!RegTargetOk(fields, nf))
        {
            if (check)
            {
                RegLineRefused(check, fields, nf, log);
                count = -1;
                break;
            }
            LOGF(log, L"warn: registry line ignored, no component owns %s\\%s\n", fields[0], fields[1]);
            continue;
        }
        if (check || ApplyRegLine(fields, nf, prune, log)) count++;
    }
    HeapFree(GetProcessHeap(), 0, text);
    return count;
}

/* ---- Start menu ----------------------------------------------------------- */

static BOOL MakeLink(LPCWSTR folder, LPCWSTR name, LPCWSTR command, LPCWSTR desc, int icon, LPCWSTR dir, LPCWSTR args)
{
    IShellLinkW *sl = NULL;
    IPersistFile *pf = NULL;
    WCHAR lnk[MAX_PATH], wd[MAX_PATH];
    HRESULT hr;

    StringCchPrintfW(lnk, ARRAYSIZE(lnk), L"%s\\%s.lnk", folder, name);
    if (GetFileAttributesW(lnk) != INVALID_FILE_ATTRIBUTES) return TRUE;
    hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&sl);
    if (FAILED(hr)) return FALSE;
    IShellLinkW_SetPath(sl, command);
    if (desc[0]) IShellLinkW_SetDescription(sl, desc);
    if (args[0]) IShellLinkW_SetArguments(sl, args);
    if (dir[0]) StringCchCopyW(wd, ARRAYSIZE(wd), dir);
    else { StringCchCopyW(wd, ARRAYSIZE(wd), command); PathRemoveFileSpecW(wd); }
    IShellLinkW_SetWorkingDirectory(sl, wd);
    if (icon != -1) IShellLinkW_SetIconLocation(sl, command, icon);
    hr = IShellLinkW_QueryInterface(sl, &IID_IPersistFile, (void **)&pf);
    if (SUCCEEDED(hr)) { hr = IPersistFile_Save(pf, lnk, TRUE); IPersistFile_Release(pf); }
    IShellLinkW_Release(sl);
    return SUCCEEDED(hr);
}

/* The Start menu / desktop entries of shortcuts.inf whose program was just copied are made (Default User, as at
 * setup, and the user who runs this); entries that exist are left as they are. */
static int AddShortcuts(const FILEMAP *m, BOOL remove, FILE *log)
{
    WCHAR infPath[MAX_PATH], win[MAX_PATH];
    HINF inf;
    INFCONTEXT fc;
    int made = 0;
    HRESULT co;

    if (!m->installed.n || !GetWindowsDirectoryW(win, ARRAYSIZE(win))) return 0;
    StringCchPrintfW(infPath, ARRAYSIZE(infPath), L"%s\\inf\\shortcuts.inf", win);
    inf = SetupOpenInfFileW(infPath, NULL, INF_STYLE_WIN4, NULL);
    if (inf == INVALID_HANDLE_VALUE) return 0;
    co = CoInitialize(NULL);

    if (SetupFindFirstLineW(inf, L"ShortcutFolders", NULL, &fc))
    {
        do
        {
            WCHAR section[MAX_PATH], sub[MAX_PATH];
            INFCONTEXT ic;
            INT csidl;

            if (SetupGetFieldCount(&fc) < 2) continue;
            if (!SetupGetStringFieldW(&fc, 0, section, ARRAYSIZE(section), NULL) || !SetupGetIntField(&fc, 1, &csidl)) continue;
            if (!SetupGetStringFieldW(&fc, 2, sub, ARRAYSIZE(sub), NULL)) sub[0] = L'\0';
            if (!SetupFindFirstLineW(inf, section, NULL, &ic)) continue;
            do
            {
                WCHAR cmd[MAX_PATH], expanded[MAX_PATH], name[MAX_PATH], desc[MAX_PATH], dir[MAX_PATH], args[MAX_PATH], dirx[MAX_PATH];
                WCHAR folder[MAX_PATH];
                DWORD cnt = SetupGetFieldCount(&ic);
                INT icon = -1;
                int k;

                if (cnt < 3) continue;
                if (!SetupGetStringFieldW(&ic, 1, cmd, ARRAYSIZE(cmd), NULL) || !SetupGetStringFieldW(&ic, 2, name, ARRAYSIZE(name), NULL)) continue;
                if (!SetupGetStringFieldW(&ic, 3, desc, ARRAYSIZE(desc), NULL)) desc[0] = L'\0';
                if (cnt < 4 || !SetupGetIntField(&ic, 4, &icon)) icon = -1;
                if (cnt < 5 || !SetupGetStringFieldW(&ic, 5, dir, ARRAYSIZE(dir), NULL)) dir[0] = L'\0';
                if (cnt < 6 || !SetupGetStringFieldW(&ic, 6, args, ARRAYSIZE(args), NULL)) args[0] = L'\0';
                ExpandEnvironmentStringsW(cmd, expanded, ARRAYSIZE(expanded));
                if (!PatAny(&m->installed, expanded)) continue;      /* not one of the programs just added */
                ExpandEnvironmentStringsW(dir, dirx, ARRAYSIZE(dirx));
                for (k = 0; k < 2; k++)
                {
                    HRESULT hr = SHGetFolderPathAndSubDirW(NULL, remove ? csidl : (csidl | CSIDL_FLAG_CREATE),
                                                           k == 0 ? (HANDLE)-1 : NULL,
                                                           k == 0 ? SHGFP_TYPE_DEFAULT : SHGFP_TYPE_CURRENT, sub, folder);
                    if (remove)
                    {
                        WCHAR lnk[MAX_PATH];

                        /* the entry the add made: the link of that name, and its Start menu folder when that is empty now */
                        if (SUCCEEDED(hr) && SUCCEEDED(StringCchPrintfW(lnk, ARRAYSIZE(lnk), L"%s\\%s.lnk", folder, name)) &&
                            DeleteFileW(lnk))
                        {
                            made++;
                            LOGF(log, L"  Start menu entry removed: %s\n", lnk);
                            if (sub[0]) RemoveDirectoryW(folder);
                        }
                    }
                    else if (SUCCEEDED(hr) && MakeLink(folder, name, expanded, desc, icon, dirx, args))
                    {
                        made++;
                        LOGF(log, L"  Start menu entry: %s\\%s\n", folder, name);
                    }
                }
            } while (SetupFindNextLine(&ic, &ic));
        } while (SetupFindNextLine(&fc, &fc));
    }
    if (SUCCEEDED(co)) CoUninitialize();
    SetupCloseInfFile(inf);
    return made;
}

/* The Vulkan loader finds the software driver through the value names of HKLM\SOFTWARE\Khronos\Vulkan\Drivers (data 0 =
 * enabled). Setup's second stage writes the value when lvp_icd.json is there; a component added later has to do the same,
 * or the driver is on the disk and no Vulkan program finds it. */
static void RegisterVulkanIcd(const FILEMAP *m, FILE *log)
{
    WCHAR win[MAX_PATH], path[MAX_PATH];
    HKEY hk;
    DWORD zero = 0;
    int i;

    if (!GetWindowsDirectoryW(win, ARRAYSIZE(win))) return;
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\system32\\lvp_icd.json", win);
    for (i = 0; i < m->installed.n; i++)
        if (!_wcsicmp(m->installed.p[i], path)) break;
    if (i == m->installed.n) return;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\Vulkan\\Drivers", 0, NULL, 0, KEY_SET_VALUE, NULL, &hk, NULL) != ERROR_SUCCESS) return;
    if (RegSetValueExW(hk, path, 0, REG_DWORD, (const BYTE *)&zero, sizeof(zero)) == ERROR_SUCCESS)
        LOGF(log, L"  Vulkan driver registered: %s\n", path);
    RegCloseKey(hk);
}

/* Fonts: the Fonts folder is registered by the system the first time it starts, when the list under
 * HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts is empty (win32k scans the folder and writes one value per face); a
 * font that arrives later is registered the way the Fonts folder of the shell does it (dll/shellext/fontext): AddFontResourceW
 * makes the font known to the running system (GetFontResourceInfoW only knows loaded fonts), the value is the name that
 * GetFontResourceInfoW gives (" (TrueType)" added for .ttf/.ttc/.otf/.otc), its data the file name, and WM_FONTCHANGE tells the
 * programs that are running. */
BOOL WINAPI GetFontResourceInfoW(LPCWSTR, LPDWORD, LPVOID, DWORD);

static void RegisterFonts(const FILEMAP *m, FILE *log)
{
    static const LPCWSTR exts[] = { L".ttf", L".ttc", L".otf", L".otc", L".fon", L".fnt" };
    WCHAR win[MAX_PATH], dir[MAX_PATH];
    HKEY hk = NULL;
    int i, k, done = 0;
    size_t dl;

    if (!GetWindowsDirectoryW(win, ARRAYSIZE(win))) return;
    StringCchPrintfW(dir, ARRAYSIZE(dir), L"%s\\Fonts\\", win);
    dl = wcslen(dir);
    for (i = 0; i < m->installed.n; i++)
    {
        LPCWSTR path = m->installed.p[i], ext = PathFindExtensionW(path), file;
        DWORD cb = 0;
        WCHAR name[256];
        BOOL isFont = FALSE, ttf;

        if (_wcsnicmp(path, dir, dl) || wcschr(path + dl, L'\\')) continue;      /* directly in the Fonts folder */
        for (k = 0; k < (int)ARRAYSIZE(exts); k++) if (!_wcsicmp(ext, exts[k])) isFont = TRUE;
        if (!isFont) continue;
        file = path + dl;
        /* GetFontResourceInfoW only knows fonts that the system has loaded: load first */
        if (!AddFontResourceW(path))
        {
            LOGF(log, L"  warn: cannot load the font %s\n", file);
            continue;
        }
        if (!GetFontResourceInfoW(path, &cb, NULL, 1) || !cb || cb > sizeof(name) - 32 * sizeof(WCHAR) ||
            !GetFontResourceInfoW(path, &cb, name, 1))
        {
            LOGF(log, L"  warn: no font name in %s (%lu)\n", file, GetLastError());
            RemoveFontResourceW(path);
            continue;
        }
        ttf = !_wcsicmp(ext, L".ttf") || !_wcsicmp(ext, L".ttc") || !_wcsicmp(ext, L".otf") || !_wcsicmp(ext, L".otc");
        if (ttf) StringCchCatW(name, ARRAYSIZE(name), L" (TrueType)");
        if (!hk && RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts", 0, NULL, 0,
                                   KEY_SET_VALUE, NULL, &hk, NULL) != ERROR_SUCCESS)
        {
            hk = NULL;
            LOGF(log, L"  warn: cannot open the Fonts key\n");
            return;
        }
        if (RegSetValueExW(hk, name, 0, REG_SZ, (const BYTE *)file, (DWORD)((wcslen(file) + 1) * sizeof(WCHAR))) != ERROR_SUCCESS)
        {
            LOGF(log, L"  warn: cannot register %s\n", name);
            continue;
        }
        done++;
        LOGF(log, L"  font registered: %s\n", name);
    }
    if (hk) RegCloseKey(hk);
    if (done)
    {
        DWORD_PTR r;
        SendMessageTimeoutW(HWND_BROADCAST, WM_FONTCHANGE, 0, 0, SMTO_ABORTIFHUNG, 2000, &r);
        LOGF(log, L"%d fonts registered; they are available now, no restart is needed\n", done);
    }
}

#ifdef FEATMGR_WOW64REG
/* The 32-bit COM servers of SysWOW64: setup's second stage registers them with the 32-bit regsvr32 over the list of
 * syssetup.inf ([Wow64RegisterCore], [Wow64RegisterExtra]); this is the same list and the same code (wow64reg.c), run when
 * the 32-bit side is added after the installation. The keys are written at once, no restart is needed. A power cut in the
 * middle leaves the component not recorded as installed: the next "featmgr /enable wow64" copies and registers again
 * (registering twice gives the same registry). Returns ERROR_SUCCESS, or the error of a DLL of the core set. */
static void Wow64RegLog(PVOID ctx, PCWSTR msg)
{
    LOGF((FILE *)ctx, L"  %s\n", msg);
}

static void Wow64RegProgress(PVOID ctx, PCWSTR dll, ULONG done, ULONG total)
{
    UNREFERENCED_PARAMETER(ctx);
    if (dll) FmOpStep(L"Registering the 32-bit components (%lu of %lu): %s", done + 1, total, dll);
}

static DWORD RegisterWow64Side(FILE *log)
{
    WCHAR win[MAX_PATH], path[MAX_PATH];
    HINF inf;
    DWORD err;
    WOW64REG_CALLBACKS cb;

    if (!GetWindowsDirectoryW(win, ARRAYSIZE(win))) return GetLastError();
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\inf\\syssetup.inf", win);
    inf = SetupOpenInfFileW(path, NULL, INF_STYLE_WIN4, NULL);
    if (inf == INVALID_HANDLE_VALUE)
    {
        err = GetLastError();
        LOGF(log, L"error: cannot read %s (%lu)\n", path, err);
        return err ? err : ERROR_FILE_NOT_FOUND;
    }
    LOGF(log, L"registering the 32-bit components (this can take a minute on a slow machine; no restart is needed)\n");
    cb.Log = Wow64RegLog;
    cb.Progress = Wow64RegProgress;
    cb.Context = log;
    err = Wow64RegisterDlls(inf, &cb);
    SetupCloseInfFile(inf);
    if (err) LOGF(log, L"32-bit registration: a core component failed (%lu)\n", err);
    else LOGF(log, L"32-bit components registered\n");
    return err;
}
#endif

/* ---- record update ------------------------------------------------------- */

static void SetInstalled(LPCWSTR id, DWORD v)
{
    WCHAR key[160];
    HKEY hk;
    StringCchPrintfW(key, ARRAYSIZE(key), COMPONENTS_KEY L"\\%s", id);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_SET_VALUE, &hk) == ERROR_SUCCESS)
    {
        RegSetValueExW(hk, L"Installed", 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
        RegCloseKey(hk);
    }
}

/* AnyOff of the record, and Panther\components.txt: [Installed] and [Omitted] from the record */
/* is id one of the components being added (order[0..n-1])? */
static BOOL InAdded(WCHAR order[][32], int n, LPCWSTR id)
{
    int i;
    for (i = 0; i < n; i++)
        if (!_wcsicmp(order[i], id)) return TRUE;
    return FALSE;
}

/* The components in order[0..nOrder-1] count as installed: the file is written BEFORE the registry says so, so that a power
 * cut between the two leaves the file ahead (an update then puts the component's files back, harmless) and the registry
 * behind (a second "featmgr /enable" adds it again), never the other way round. */
static void RewriteRecord(LPCWSTR verb, LPCWSTR added, WCHAR order[][32], int nOrder, FILE *log)
{
    HKEY hk;
    DWORD anyOff = 0, v;
    WCHAR win[MAX_PATH], path[MAX_PATH];
    FM_FEATURE *list;
    int n, k;
    char *out, *old = NULL, *p;
    size_t cap = 65536, len = 0;
    HANDLE h;
    DWORD got, size;
    SYSTEMTIME st;
    BOOL inList = FALSE;

    list = HeapAlloc(GetProcessHeap(), 0, 32 * sizeof(FM_FEATURE));
    if (!list) return;
    n = FmOsCompList(list, 32);
    for (k = 0; k < n; k++)
    {
        DWORD inst = 1;
        RecordGet(list[k].Id, &inst, NULL, 0);
        if (InAdded(order, nOrder, list[k].Id)) inst = 1;
        if (!inst) anyOff = 1;
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, COMPONENTS_KEY, 0, KEY_SET_VALUE, &hk) == ERROR_SUCCESS)
    {
        RegSetValueExW(hk, L"AnyOff", 0, REG_DWORD, (const BYTE *)&anyOff, sizeof(anyOff));
        RegCloseKey(hk);
    }

    if (!GetWindowsDirectoryW(win, ARRAYSIZE(win))) { HeapFree(GetProcessHeap(), 0, list); return; }
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\Panther\\components.txt", win);
    out = HeapAlloc(GetProcessHeap(), 0, cap);
    if (!out) { HeapFree(GetProcessHeap(), 0, list); return; }
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE)
    {
        size = GetFileSize(h, NULL);
        if (size < 60000 && (old = HeapAlloc(GetProcessHeap(), 0, size + 1)) != NULL)
        {
            if (!ReadFile(h, old, size, &got, NULL)) got = 0;
            old[got] = '\0';
        }
        CloseHandle(h);
    }
    /* the lines of the old file except the lists */
    for (p = old; p && *p; )
    {
        char *e = strchr(p, '\n');
        size_t l = e ? (size_t)(e - p) + 1 : strlen(p);
        if (*p == '[')
            inList = !_strnicmp(p, "[Installed]", 11) || !_strnicmp(p, "[Omitted]", 9);
        if (!inList && len + l < cap - 1024) { memcpy(out + len, p, l); len += l; }
        p += l;
    }
    GetSystemTime(&st);
    /* _snprintf returns -1 when the text does not fit: never add that to the length */
#define APPEND(...) do { int w_ = _snprintf(out + len, cap - len, __VA_ARGS__); if (w_ > 0) len += (size_t)w_; } while (0)
    APPEND("\r\n; %ws later (featmgr): %ws at %04u-%02u-%02uT%02u:%02uZ\r\n", verb, added, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    for (v = 0; v < 2; v++)
    {
        APPEND("\r\n[%s]\r\n", v == 0 ? "Installed" : "Omitted");
        for (k = 0; k < n; k++)
        {
            DWORD inst = 1;
            WCHAR nm[FM_MAX_NAME];
            RecordGet(list[k].Id, &inst, nm, ARRAYSIZE(nm));
            if (InAdded(order, nOrder, list[k].Id)) inst = 1;
            if ((v == 0) != (inst != 0)) continue;
            APPEND("%ws=%ws\r\n", list[k].Id, nm[0] ? nm : list[k].Id);
        }
    }
    {
        /* written beside and moved over the old file: a power cut leaves the old record or the new one, not half of one */
        WCHAR tmp[MAX_PATH];
        BOOL wrote = FALSE;

        StringCchPrintfW(tmp, ARRAYSIZE(tmp), L"%s.new", path);
        h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE)
        {
            wrote = WriteFile(h, out, (DWORD)len, &got, NULL) && got == (DWORD)len && FlushFileBuffers(h);
            CloseHandle(h);
        }
        if (!wrote || !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            LOGF(log, L"warn: cannot update %s\n", path);
            DeleteFileW(tmp);
        }
    }
    if (old) HeapFree(GetProcessHeap(), 0, old);
    HeapFree(GetProcessHeap(), 0, out);
    HeapFree(GetProcessHeap(), 0, list);
}

/* ---- adding -------------------------------------------------------------- */

/* the components that are not installed and that `id` needs, id last */
static BOOL CollectNeeds(HINF inf, LPCWSTR id, WCHAR order[][32], int *n, int depth, FILE *log)
{
    PATLIST deps = {0}, arch = {0};
    DWORD installed = 1;
    int i;

    for (i = 0; i < *n; i++)
        if (!_wcsicmp(order[i], id)) return TRUE;
    if (depth > 8) return FALSE;
    if (!RecordGet(id, &installed, NULL, 0))
    {
        LOGF(log, L"error: component '%s' is not part of this system's component list\n", id);
        return FALSE;
    }
    if (installed) return TRUE;
    ReadFields(inf, id, L"Arch", &arch);
    if (arch.n && _wcsicmp(arch.p[0], L"any") && _wcsicmp(arch.p[0], MEDIUM_ARCH_DIR))
    {
        LOGF(log, L"error: '%s' does not exist in this edition\n", id);
        PatFree(&arch);
        return FALSE;
    }
    PatFree(&arch);
    ReadFields(inf, id, L"Depends", &deps);
    for (i = 0; i < deps.n; i++)
    {
        if (!CollectNeeds(inf, deps.p[i], order, n, depth + 1, log)) { PatFree(&deps); return FALSE; }
    }
    PatFree(&deps);
    if (*n < 16)
        StringCchCopyW(order[(*n)++], 32, id);
    return TRUE;
}

HRESULT FmOsCompEnable(LPCWSTR id, FILE *log)
{
    WCHAR medium[MAX_PATH], path[MAX_PATH], cab[MAX_PATH], win[MAX_PATH], order[16][32];
    HINF cinf, txt;
    PATLIST mine = {0}, others = {0}, myReg = {0}, otherReg = {0};
    FILEMAP map;
    EXTRACT x;
    INFCONTEXT c;
    int n = 0, i, regLines, links;
    DWORD installed = 1;
    UINT err;
    HRESULT hr = S_OK;
    ULARGE_INTEGER avail, total, freeAll;

    ZeroMemory(&map, sizeof(map));
    if (!IdOk(id) || !RecordGet(id, &installed, NULL, 0))
    {
        LOGF(log, L"error: unknown component '%s'\n", id);
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    if (installed && IsRemoving(id))
    {
        /* an interrupted removal: some files are gone. Adding it again copies every file and registers it again. */
        LOGF(log, L"component '%s': an earlier removal was interrupted; adding it again\n", id);
        SetInstalled(id, 0);
        installed = 0;
    }
    if (installed)
    {
        LOGF(log, L"component '%s' is already installed\n", id);
        return S_OK;
    }
    if (!FindMedium(medium, ARRAYSIZE(medium), log, FALSE))
        return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    if (!CheckMedium(medium, log))
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    LOGF(log, L"adding component '%s' from %s\n", id, medium);
    FmOpPhase(FM_PHASE_APPLY);
    FmOpStep(L"Reading the component list of the installation medium");

    StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\components.inf", medium);
    cinf = SetupOpenInfFileW(path, NULL, INF_STYLE_WIN4, &err);
    if (cinf == INVALID_HANDLE_VALUE)
    {
        LOGF(log, L"error: cannot read %s (%lu)\n", path, GetLastError());
        FmSetLastMessage(L"The installation medium has no readable component list.");
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    if (!CollectNeeds(cinf, id, order, &n, 0, log) || !n)
    {
        SetupCloseInfFile(cinf);
        FmSetLastMessage(L"The component '%s' cannot be added: it needs something this system or this medium does not have.", id);
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }
    if (n > 1)
    {
        LOGF(log, L"it needs:");
        for (i = 0; i < n - 1; i++) LOGF(log, L" %s", order[i]);
        LOGF(log, L" (added first)\n");
    }
    for (i = 0; i < n; i++)
    {
        /* Files of an earlier removal that were in use are still waiting for the restart: the old copies are still mapped (or
         * are deleted under their own name at the next start, which would take the new copy with them), and the 32-bit
         * registration of the new copies fails while they are. Add the component after the restart. */
        if (PendingActive(order[i], NULL))
        {
            LOGF(log, L"error: the removal of '%s' is waiting for a restart; restart the system, then add '%s' again\n", order[i], id);
            FmSetLastMessage(L"The removal of the component '%s' is waiting for a restart of the system. Restart, then turn '%s' on again.", order[i], id);
            SetupCloseInfFile(cinf);
            return HRESULT_FROM_WIN32(ERROR_SUCCESS_REBOOT_REQUIRED);
        }
        hr = CheckComponent(cinf, medium, order[i], log);
        if (FAILED(hr))
        {
            SetupCloseInfFile(cinf);
            return hr;
        }
    }

    /* patterns of what is added, and of the components that stay left out (their files are not copied) */
    for (i = 0; i < n; i++)
    {
        ReadFields(cinf, order[i], L"Files", &mine);
        ReadFields(cinf, order[i], L"Registry", &myReg);
    }
    {
        HKEY hk;
        DWORD k;
        WCHAR other[64];

        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, COMPONENTS_KEY, 0, KEY_READ, &hk) == ERROR_SUCCESS)
        {
            for (k = 0; ; k++)
            {
                DWORD cch = ARRAYSIZE(other), inst = 1;
                BOOL adding = FALSE;
                if (RegEnumKeyExW(hk, k, other, &cch, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
                for (i = 0; i < n; i++) if (!_wcsicmp(order[i], other)) adding = TRUE;
                if (adding || !IdOk(other)) continue;
                RecordGet(other, &inst, NULL, 0);
                if (!inst)
                {
                    ReadFields(cinf, other, L"Files", &others);
                    ReadFields(cinf, other, L"Registry", &otherReg);
                }
            }
            RegCloseKey(hk);
        }
    }

    FmOpStep(L"Looking for the files of the component");
    if (!BuildMap(medium, &mine, &others, &map, log))
    {
        LOGF(log, L"error: the medium has no files for '%s'\n", id);
        FmSetLastMessage(L"The installation medium has no files for the component '%s'. It may be a different version from this system.", id);
        hr = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        goto done;
    }
    GetWindowsDirectoryW(win, ARRAYSIZE(win));
    LOGF(log, L"%d files, %I64u MB\n", map.n, map.bytes >> 20);
    if (GetDiskFreeSpaceExW(win, &avail, &total, &freeAll) && map.bytes && avail.QuadPart < map.bytes + (64ULL << 20))
    {
        LOGF(log, L"error: not enough disk space: %I64u MB free, about %I64u MB needed\n", avail.QuadPart >> 20, (map.bytes + (64ULL << 20)) >> 20);
        FmSetLastMessage(L"Not enough disk space to add the component '%s': about %I64u MB are needed. Nothing was changed.", id, (map.bytes + (64ULL << 20)) >> 20);
        hr = HRESULT_FROM_WIN32(ERROR_DISK_FULL);
        goto done;
    }

    /* the files, out of the cabinets */
    ZeroMemory(&x, sizeof(x));
    x.map = &map; x.log = log; x.total = map.n;
    StringCchCopyW(x.windir, ARRAYSIZE(x.windir), win);
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\txtsetup.sif", medium);
    txt = SetupOpenInfFileW(path, NULL, INF_STYLE_WIN4, &err);
    if (txt == INVALID_HANDLE_VALUE) { hr = E_FAIL; goto done; }
    if (SetupFindFirstLineW(txt, L"Cabinets", NULL, &c))
    {
        int cabNo = 0;

        do
        {
            if (!SetupGetStringFieldW(&c, 1, cab, ARRAYSIZE(cab), NULL)) continue;
            StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\%s", medium, cab);
            FmOpStep(L"Copying files from %s", cab);
            FreeNames(&x.seen);
            x.cab = cabNo++;
            if (!SetupIterateCabinetW(path, 0, CabCallback, &x))
            {
                DWORD ce = GetLastError();

                LOGF(log, L"error: cannot read the cabinet %s (%lu)%s%s\n", path, ce, x.last[0] ? L"; stopped at " : L"", x.last);
                x.error = x.error ? x.error : ce;
            }
            if (x.seen.bad && !x.error) x.error = ERROR_NOT_ENOUGH_MEMORY;
        } while (SetupFindNextLine(&c, &c));
    }
    FreeNames(&x.seen);
    SetupCloseInfFile(txt);
    LOGF(log, L"copied %d of %d files\n", x.done, map.n);
    if (x.error || x.done < map.n)
    {
        FmSetLastMessage(L"Not every file of the component '%s' could be copied (%d of %d). The component was not marked as installed.", id, x.done, map.n);
        hr = HRESULT_FROM_WIN32(x.error ? x.error : ERROR_FILE_CORRUPT);
        DeleteCreated(&map, log);
        goto done;
    }

    FmOpStep(L"Registering the component");
    regLines = AddRegistryLines(medium, &myReg, &otherReg, NULL, NULL, log);
    if (regLines < 0)
    {
        hr = HRESULT_FROM_WIN32(ERROR_READ_FAULT);
        DeleteCreated(&map, log);
        goto done;
    }
    LOGF(log, L"%d registry lines added\n", regLines);
    links = AddShortcuts(&map, FALSE, log);
    RegisterVulkanIcd(&map, log);
    RegisterFonts(&map, log);
    LOGF(log, L"%d Start menu entries made\n", links);
#ifdef FEATMGR_WOW64REG
    if (InAdded(order, n, L"wow64"))
    {
        DWORD werr;

        FmOpStep(L"Registering the 32-bit components");
        werr = RegisterWow64Side(log);
        if (werr != ERROR_SUCCESS)
        {
            FmSetLastMessage(L"The 32-bit components of '%s' could not all be registered (error %lu). The component was not marked as installed: run the command again.", id, werr);
            hr = HRESULT_FROM_WIN32(werr);
            goto done;
        }
    }
#endif

    RewriteRecord(L"added", id, order, n, log);
    for (i = 0; i < n; i++)
    {
        SetInstalled(order[i], 1);
        SetRemoving(order[i], FALSE);
    }
    /* the hives are written lazily: "installed" is reported when the registrations and the record are on the disk, not a few
     * seconds before (a power cut in between would keep the files and lose the keys; the next run repairs that, but should not
     * have to after a message that said it was done) */
    RegFlushKey(HKEY_LOCAL_MACHINE);
    LOGF(log, L"component '%s' installed\n", id);

done:
    MapFree(&map);
    PatFree(&mine);
    PatFree(&others);
    PatFree(&myReg);
    PatFree(&otherReg);
    SetupCloseInfFile(cinf);
    return hr;
}

/* ---- removing ------------------------------------------------------------ */

/* "featmgr /disable <component>" is the inverse of the add: what the add copies and writes is taken out again. The list of what
 * a component owns is components.inf of the installation medium and its cabinet file lists (the same ones the add reads), so a
 * removal needs the medium (a CD/DVD drive or /source:) as the add does. Only files that the cabinet lists for the component are
 * deleted, never a file somebody else put into the same folder. */

static BOOL RecordRootExists(void)
{
    HKEY hk;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, COMPONENTS_KEY, 0, KEY_QUERY_VALUE, &hk) != ERROR_SUCCESS) return FALSE;
    RegCloseKey(hk);
    return TRUE;
}

#ifdef _WIN64
#define EDITION_ARCH L"amd64"
#else
#define EDITION_ARCH L"x86"
#endif

/* Arch of components.inf: amd64, x86 or any (the default) */
static BOOL ArchApplies(HINF inf, LPCWSTR id)
{
    PATLIST arch = {0};
    BOOL ok;

    ReadFields(inf, id, L"Arch", &arch);
    ok = !arch.n || !_wcsicmp(arch.p[0], L"any") || !_wcsicmp(arch.p[0], EDITION_ARCH);
    PatFree(&arch);
    return ok;
}

/* Is the component on this system? The record says so; without any record (the default installation: setup records nothing
 * when nothing is left out) every component is. */
static BOOL CompInstalled(LPCWSTR id)
{
    DWORD installed = 1;

    if (RecordGet(id, &installed, NULL, 0)) return installed != 0;
    return !RecordRootExists();
}

static BOOL ListHas(HINF inf, LPCWSTR id)
{
    INFCONTEXT c;
    WCHAR key[64];

    if (!SetupFindFirstLineW(inf, L"Components", NULL, &c)) return FALSE;
    do
    {
        if (SetupGetStringFieldW(&c, 0, key, ARRAYSIZE(key), NULL) && !_wcsicmp(key, id)) return TRUE;
    } while (SetupFindNextLine(&c, &c));
    return FALSE;
}

/* Does "featmgr /disable id" mean a component? Yes when the record names it; on a system with no record at all (installed
 * with everything) when the medium (a CD/DVD drive or /source:, looked at quietly) lists it. */
BOOL FmOsCompDisableApplies(LPCWSTR id)
{
    WCHAR medium[MAX_PATH], path[MAX_PATH];
    HINF inf;
    BOOL yes;

    if (!IdOk(id)) return FALSE;
    if (FmOsCompIsComponent(id)) return TRUE;
    if (RecordRootExists()) return FALSE;
    if (!FindMedium(medium, ARRAYSIZE(medium), NULL, TRUE)) return FALSE;
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\components.inf", medium);
    inf = SetupOpenInfFileW(path, NULL, INF_STYLE_WIN4, NULL);
    if (inf == INVALID_HANDLE_VALUE) return FALSE;
    yes = ListHas(inf, id) && ArchApplies(inf, id);
    SetupCloseInfFile(inf);
    return yes;
}

static void SetSzValue(HKEY hk, LPCWSTR name, LPCWSTR v)
{
    RegSetValueExW(hk, name, 0, REG_SZ, (const BYTE *)v, (DWORD)((wcslen(v) + 1) * sizeof(WCHAR)));
}

/* the values of Key in Section joined with commas */
static void JoinFields(HINF inf, LPCWSTR section, LPCWSTR key, LPWSTR out, size_t cch)
{
    PATLIST l = {0};
    int i;

    out[0] = L'\0';
    ReadFields(inf, section, key, &l);
    for (i = 0; i < l.n; i++)
    {
        if (i) StringCchCatW(out, cch, L",");
        StringCchCatW(out, cch, l.p[i]);
    }
    PatFree(&l);
}

/* A system installed with everything has no record. Before the first component is taken out one is made, in the form setup
 * writes it, with every component of the list installed: from then on the record says what is on the system, and the add can
 * bring a removed component back. The medium it came from is not recorded (it is not known that it is the one the system was
 * installed from). */
static BOOL EnsureRecord(HINF inf, FILE *log)
{
    INFCONTEXT c;
    HKEY hk;
    DWORD one = 1, zero = 0;

    if (RecordRootExists()) return TRUE;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, COMPONENTS_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hk, NULL) != ERROR_SUCCESS) return FALSE;
    SetSzValue(hk, L"Profile", L"standard");
    RegSetValueExW(hk, L"AnyOff", 0, REG_DWORD, (const BYTE *)&zero, sizeof(zero));
    RegSetValueExW(hk, L"RecordedByFeatmgr", 0, REG_DWORD, (const BYTE *)&one, sizeof(one));
    RegCloseKey(hk);
    if (SetupFindFirstLineW(inf, L"Components", NULL, &c))
    {
        do
        {
            WCHAR id[64], name[FM_MAX_NAME], key[160], list[256];

            if (!SetupGetStringFieldW(&c, 0, id, ARRAYSIZE(id), NULL) || !IdOk(id) || !ArchApplies(inf, id)) continue;
            if (!SetupGetStringFieldW(&c, 1, name, ARRAYSIZE(name), NULL)) name[0] = L'\0';
            StringCchPrintfW(key, ARRAYSIZE(key), COMPONENTS_KEY L"\\%s", id);
            if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, key, 0, NULL, 0, KEY_SET_VALUE, NULL, &hk, NULL) != ERROR_SUCCESS) continue;
            RegSetValueExW(hk, L"Installed", 0, REG_DWORD, (const BYTE *)&one, sizeof(one));
            if (name[0]) SetSzValue(hk, L"Name", name);
            JoinFields(inf, id, L"FeaturesNeed", list, ARRAYSIZE(list));
            if (list[0]) SetSzValue(hk, L"FeaturesNeed", list);
            JoinFields(inf, id, L"FeaturesOwn", list, ARRAYSIZE(list));
            if (list[0]) SetSzValue(hk, L"FeaturesOwn", list);
            RegCloseKey(hk);
        } while (SetupFindNextLine(&c, &c));
    }
    LOGF(log, L"note: this system has no component record (it was installed with everything): one was made\n");
    return TRUE;
}

/* ---- files waiting for a restart ---- */

static WCHAR *PendingRead(LPCWSTR id, HKEY *phk, DWORD access)
{
    WCHAR key[160], *buf;
    DWORD cb = 0, type;
    HKEY hk;

    *phk = NULL;
    if (!IdOk(id)) return NULL;
    StringCchPrintfW(key, ARRAYSIZE(key), COMPONENTS_KEY L"\\%s", id);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, access, &hk) != ERROR_SUCCESS) return NULL;
    *phk = hk;
    if (RegQueryValueExW(hk, L"PendingFiles", NULL, &type, NULL, &cb) != ERROR_SUCCESS || type != REG_MULTI_SZ || !cb) return NULL;
    buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb + 2 * sizeof(WCHAR));
    if (!buf) return NULL;
    if (RegQueryValueExW(hk, L"PendingFiles", NULL, &type, (LPBYTE)buf, &cb) != ERROR_SUCCESS)
    {
        HeapFree(GetProcessHeap(), 0, buf);
        return NULL;
    }
    return buf;
}

/* Is a file of an earlier removal still there (the list is in PendingFiles of the component's record)? realName: one of them is
 * a file under its own name (it could not be moved aside), not a ".fmdel" copy. */
static BOOL PendingActive(LPCWSTR id, BOOL *realName)
{
    HKEY hk;
    WCHAR *l = PendingRead(id, &hk, KEY_QUERY_VALUE), *p;
    BOOL active = FALSE;

    if (realName) *realName = FALSE;
    if (l)
    {
        for (p = l; *p; p += wcslen(p) + 1)
            if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES)
            {
                active = TRUE;
                if (realName && !StrStrIW(p, L".fmdel")) *realName = TRUE;
            }
        HeapFree(GetProcessHeap(), 0, l);
    }
    if (hk) RegCloseKey(hk);
    return active;
}

static void PendingAdd(LPCWSTR id, LPCWSTR path)
{
    HKEY hk;
    WCHAR *old = PendingRead(id, &hk, KEY_QUERY_VALUE | KEY_SET_VALUE), *neu, *p;
    size_t oldLen = 0, add = wcslen(path) + 1;

    if (!hk)
    {
        if (old) HeapFree(GetProcessHeap(), 0, old);
        return;
    }
    if (old)
        for (p = old; *p; p += wcslen(p) + 1) oldLen = (size_t)(p - old) + wcslen(p) + 1;
    neu = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (oldLen + add + 1) * sizeof(WCHAR));
    if (neu)
    {
        if (oldLen) CopyMemory(neu, old, oldLen * sizeof(WCHAR));
        CopyMemory(neu + oldLen, path, add * sizeof(WCHAR));
        RegSetValueExW(hk, L"PendingFiles", 0, REG_MULTI_SZ, (const BYTE *)neu, (DWORD)((oldLen + add + 1) * sizeof(WCHAR)));
        HeapFree(GetProcessHeap(), 0, neu);
    }
    if (old) HeapFree(GetProcessHeap(), 0, old);
    RegCloseKey(hk);
}

/* ---- what the add registers, taken out ---- */

static BOOL IsFontFile(LPCWSTR path, LPCWSTR dir, size_t dl)
{
    static const LPCWSTR exts[] = { L".ttf", L".ttc", L".otf", L".otc", L".fon", L".fnt" };
    LPCWSTR ext = PathFindExtensionW(path);
    int k;

    if (_wcsnicmp(path, dir, dl) || wcschr(path + dl, L'\\')) return FALSE;      /* directly in the Fonts folder */
    for (k = 0; k < (int)ARRAYSIZE(exts); k++)
        if (!_wcsicmp(ext, exts[k])) return TRUE;
    return FALSE;
}

/* The inverse of RegisterFonts: the font is unloaded, and the Fonts value that names its file is deleted (before the file goes) */
static void UnregisterFonts(const FILEMAP *m, FILE *log)
{
    WCHAR win[MAX_PATH], dir[MAX_PATH];
    HKEY hk;
    int i, done = 0;
    size_t dl;

    if (!GetWindowsDirectoryW(win, ARRAYSIZE(win))) return;
    StringCchPrintfW(dir, ARRAYSIZE(dir), L"%s\\Fonts\\", win);
    dl = wcslen(dir);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts", 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &hk) != ERROR_SUCCESS)
        hk = NULL;
    for (i = 0; i < m->installed.n; i++)
    {
        LPCWSTR path = m->installed.p[i], file;
        DWORD j = 0;
        int guard;

        if (!IsFontFile(path, dir, dl)) continue;
        file = path + dl;
        for (guard = 0; guard < 8 && RemoveFontResourceW(path); guard++) ;
        while (hk)
        {
            WCHAR name[260], data[MAX_PATH];
            DWORD cchName = ARRAYSIZE(name), cbData = sizeof(data) - sizeof(WCHAR), type;
            LONG rc = RegEnumValueW(hk, j, name, &cchName, NULL, &type, (LPBYTE)data, &cbData);

            if (rc != ERROR_SUCCESS) break;
            data[cbData / sizeof(WCHAR)] = L'\0';
            if (type == REG_SZ && !_wcsicmp(data, file) && RegDeleteValueW(hk, name) == ERROR_SUCCESS)
            {
                done++;
                LOGF(log, L"  font unregistered: %s\n", name);
                continue;               /* the next value moved into this index */
            }
            j++;
        }
    }
    if (hk) RegCloseKey(hk);
    if (done)
    {
        DWORD_PTR r;
        SendMessageTimeoutW(HWND_BROADCAST, WM_FONTCHANGE, 0, 0, SMTO_ABORTIFHUNG, 2000, &r);
    }
}

static void UnregisterVulkanIcd(const FILEMAP *m, FILE *log)
{
    WCHAR win[MAX_PATH], path[MAX_PATH];
    HKEY hk;
    int i;

    if (!GetWindowsDirectoryW(win, ARRAYSIZE(win))) return;
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\system32\\lvp_icd.json", win);
    for (i = 0; i < m->installed.n; i++)
        if (!_wcsicmp(m->installed.p[i], path)) break;
    if (i == m->installed.n) return;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\Vulkan\\Drivers", 0, KEY_SET_VALUE, &hk) != ERROR_SUCCESS) return;
    if (RegDeleteValueW(hk, path) == ERROR_SUCCESS)
        LOGF(log, L"  Vulkan driver unregistered: %s\n", path);
    RegCloseKey(hk);
}

/* The [<id>.Off] lines of components.inf: what setup writes into the registry when the component is left out. They pass the same
 * check as the lines of registry.inf. With check nothing is written: FALSE when one of them is refused. */
static BOOL ApplyOffLines(HINF inf, LPCWSTR id, BOOL check, FILE *log)
{
    WCHAR section[80], buf[12][256], *f[12];
    INFCONTEXT c;

    StringCchPrintfW(section, ARRAYSIZE(section), L"%s.Off", id);
    if (!SetupFindFirstLineW(inf, section, NULL, &c)) return TRUE;
    do
    {
        DWORD cnt = SetupGetFieldCount(&c), k;
        int n = 0;

        for (k = 1; k <= cnt && n < 12; k++)
        {
            if (!SetupGetStringFieldW(&c, k, buf[n], ARRAYSIZE(buf[n]), NULL)) buf[n][0] = L'\0';
            f[n] = buf[n];
            n++;
        }
        if (n < 2) continue;
        if (!RegTargetOk(f, n))
        {
            if (check)
            {
                RegLineRefused(id, f, n, log);
                return FALSE;
            }
            LOGF(log, L"warn: registry line ignored, no component owns %s\\%s\n", f[0], f[1]);
        }
        else if (!check && ApplyRegLine(f, n, NULL, log))
            LOGF(log, L"  registry line of the left-out state written: %s\\%s\n", f[0], f[1]);
    } while (SetupFindNextLine(&c, &c));
    return TRUE;
}

/* ---- the files ---- */

/* One file of the component: deleted; one that is in use (a loaded DLL) is moved to "<name>.fmdel[N]", which is deleted at the
 * next start, so a component that is added again at once finds the name free; one that cannot even be moved is deleted at the next
 * start under its own name (the add refuses until then). Returns 1 deleted now, 0 not there, -1 waits for a restart. */
static int DeleteOneFile(LPCWSTR id, LPCWSTR path, FILE *log)
{
    DWORD e;
    WCHAR aside[MAX_PATH + 16];
    int n;
    BOOL moved = FALSE;

    e = GetFileAttributesW(path);
    if (e == INVALID_FILE_ATTRIBUTES || (e & FILE_ATTRIBUTE_DIRECTORY)) return 0;      /* a folder is not a file of the component */
    SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
    if (DeleteFileW(path)) return 1;
    e = GetLastError();
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return 0;
    for (n = 0; n < 10 && !moved; n++)
    {
        if (n) StringCchPrintfW(aside, ARRAYSIZE(aside), L"%s.fmdel%d", path, n);
        else StringCchPrintfW(aside, ARRAYSIZE(aside), L"%s.fmdel", path);
        if (GetFileAttributesW(aside) != INVALID_FILE_ATTRIBUTES && !DeleteFileW(aside)) continue;
        moved = MoveFileExW(path, aside, 0);
    }
    if (moved)
    {
        if (MoveFileExW(aside, NULL, MOVEFILE_DELAY_UNTIL_REBOOT))
        {
            LOGF(log, L"  note: %s is in use (%lu); moved to %s, which is deleted at the next restart\n", path, e, aside);
            PendingAdd(id, aside);
            return -1;
        }
        LOGF(log, L"  warn: %s moved to %s but its delete at restart failed (%lu)\n", path, aside, GetLastError());
        return -1;
    }
    if (MoveFileExW(path, NULL, MOVEFILE_DELAY_UNTIL_REBOOT))
    {
        LOGF(log, L"  note: %s is in use (%lu); it is deleted at the next restart\n", path, e);
        PendingAdd(id, path);
        return -1;
    }
    LOGF(log, L"  warn: %s cannot be deleted (%lu)\n", path, e);
    return -1;
}

/* Drop the folders that the component's files were in and that are empty now: two levels or more below the Windows folder
 * (winsxs\x86_..., Featmgr\Payload\<pack>), plus SysWOW64 itself; never the payload root. */
static void DropEmptyDirs(LPCWSTR win, LPCWSTR path)
{
    WCHAR dir[MAX_PATH];
    size_t wl = wcslen(win);

    StringCchCopyW(dir, ARRAYSIZE(dir), path);
    for (;;)
    {
        LPCWSTR rel, name;
        int depth = 0;

        if (!PathRemoveFileSpecW(dir) || wcslen(dir) <= wl + 1) return;
        rel = dir + wl + 1;
        for (name = rel; *name; name++) if (*name == L'\\') depth++;
        name = wcsrchr(dir, L'\\');
        name = name ? name + 1 : dir;
        if (!_wcsicmp(name, L"Payload")) return;
        if (depth == 0 && _wcsicmp(rel, L"SysWOW64")) return;
        if (!RemoveDirectoryW(dir)) return;
    }
}

/* Take one component out. The record is changed last: a power cut in the middle leaves it "installed" with some files gone,
 * and a second "featmgr /disable" finishes (every step accepts what is already gone). */
static HRESULT RemoveOne(HINF cinf, LPCWSTR medium, LPCWSTR id, FILE *log, int *waiting)
{
    PATLIST mine = {0}, none = {0}, myReg = {0}, prune = {0};
    FILEMAP map;
    WCHAR win[MAX_PATH], path[MAX_PATH];
    HRESULT hr = S_OK;
    int i, gone = 0, there = 0, lines;

    ZeroMemory(&map, sizeof(map));
    ReadFields(cinf, id, L"Files", &mine);
    ReadFields(cinf, id, L"Registry", &myReg);
    GetWindowsDirectoryW(win, ARRAYSIZE(win));
    FmOpStep(L"Looking for the files of the component %s", id);
    if (mine.n && !BuildMap(medium, &mine, &none, &map, log))
    {
        LOGF(log, L"error: the medium lists no files for '%s'\n", id);
        FmSetLastMessage(L"The installation medium has no files for the component '%s'. It may be a different version from this system. Nothing was changed.", id);
        hr = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        goto done;
    }
    for (i = 0; i < map.n; i++)
    {
        StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\%s", win, map.e[i].rel);
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
        {
            PatAdd(&map.installed, path);
            there++;
        }
    }
    LOGF(log, L"removing component '%s': %d of %d files are on the disk\n", id, there, map.n);

    FmOpStep(L"Removing the registrations of %s", id);
    UnregisterFonts(&map, log);
    UnregisterVulkanIcd(&map, log);
    lines = AddShortcuts(&map, TRUE, log);
    LOGF(log, L"%d Start menu entries removed\n", lines);
    AddRegistryLines(medium, &myReg, &none, &prune, NULL, log);
    lines = PruneKeys(&prune, log);
    LOGF(log, L"%d registry keys removed\n", lines);
    ApplyOffLines(cinf, id, FALSE, log);

    FmOpStep(L"Deleting the files of %s", id);
    for (i = 0; i < map.n; i++)
    {
        int r;

        StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\%s", win, map.e[i].rel);
        r = DeleteOneFile(id, path, log);
        if (r > 0) gone++;
        else if (r < 0) (*waiting)++;
        if (r != 0) DropEmptyDirs(win, path);
    }
    LOGF(log, L"%d files deleted, %d wait for a restart\n", gone, *waiting);

done:
    MapFree(&map);
    PatFree(&mine);
    PatFree(&myReg);
    PatFree(&prune);
    return hr;
}

/* The components that depend on id and are installed (id's dependents deepest first); at most 16 */
static void CollectDependents(HINF inf, LPCWSTR id, WCHAR order[][32], int *n, int depth)
{
    INFCONTEXT c;
    WCHAR key[64];

    if (depth > 8 || !SetupFindFirstLineW(inf, L"Components", NULL, &c)) return;
    do
    {
        PATLIST deps = {0};
        BOOL dep = FALSE;
        int i;

        if (!SetupGetStringFieldW(&c, 0, key, ARRAYSIZE(key), NULL) || !IdOk(key) || !_wcsicmp(key, id)) continue;
        if (!ArchApplies(inf, key)) continue;          /* a component of the other edition is not on this system */
        ReadFields(inf, key, L"Depends", &deps);
        for (i = 0; i < deps.n; i++)
            if (!_wcsicmp(deps.p[i], id)) dep = TRUE;
        PatFree(&deps);
        if (!dep || !CompInstalled(key) || InAdded(order, *n, key)) continue;
        CollectDependents(inf, key, order, n, depth + 1);
        if (*n < 16 && !InAdded(order, *n, key))
            StringCchCopyW(order[(*n)++], 32, key);
    } while (SetupFindNextLine(&c, &c));
}

/* the features of the components in order[0..n-1] that are on: FeaturesNeed (they stop working) when need, else FeaturesOwn
 * (the installed form of the component) */
static int EnabledFeatures(HINF inf, WCHAR order[][32], int n, BOOL need, WCHAR out[][FM_MAX_ID], int max)
{
    int i, k, cnt = 0, j;

    for (i = 0; i < n; i++)
    {
        PATLIST l = {0};

        ReadFields(inf, order[i], need ? L"FeaturesNeed" : L"FeaturesOwn", &l);
        for (k = 0; k < l.n; k++)
        {
            BOOL dup = FALSE;

            for (j = 0; j < cnt; j++) if (!_wcsicmp(out[j], l.p[k])) dup = TRUE;
            if (!dup && cnt < max && wcslen(l.p[k]) < FM_MAX_ID && FmGetState(l.p[k]) == FM_STATE_ENABLED)
                StringCchCopyW(out[cnt++], FM_MAX_ID, l.p[k]);
        }
        PatFree(&l);
    }
    return cnt;
}

HRESULT FmOsCompDisable(LPCWSTR id, DWORD flags, FILE *log)
{
    WCHAR medium[MAX_PATH], path[MAX_PATH], order[17][32], feats[16][FM_MAX_ID];
    HINF cinf;
    HRESULT hr = S_OK;
    int n = 0, i, nf, waiting = 0;

    if (!IdOk(id))
    {
        LOGF(log, L"error: unknown component '%s'\n", id);
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    if (!FindMedium(medium, ARRAYSIZE(medium), log, FALSE))
        return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    if (!CheckMedium(medium, log))
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\components.inf", medium);
    cinf = SetupOpenInfFileW(path, NULL, INF_STYLE_WIN4, NULL);
    if (cinf == INVALID_HANDLE_VALUE)
    {
        LOGF(log, L"error: cannot read %s (%lu)\n", path, GetLastError());
        FmSetLastMessage(L"The installation medium has no readable component list.");
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    if (!ListHas(cinf, id) || !ArchApplies(cinf, id))
    {
        LOGF(log, L"error: '%s' is not a component of this system's edition on this medium\n", id);
        FmSetLastMessage(L"'%s' is not a component of this system.", id);
        SetupCloseInfFile(cinf);
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    if (!CompInstalled(id) && !IsRemoving(id))
    {
        LOGF(log, L"component '%s' is not installed (already removed)\n", id);
        SetupCloseInfFile(cinf);
        return S_OK;
    }

    /* what has to go with it: the installed components that depend on it, and the features that need it */
    CollectDependents(cinf, id, order, &n, 0);
    if (n && !(flags & FM_DISABLE_CASCADE))
    {
        WCHAR list[160] = L"";

        for (i = 0; i < n; i++)
        {
            if (i) StringCchCatW(list, ARRAYSIZE(list), L", ");
            StringCchCatW(list, ARRAYSIZE(list), order[i]);
        }
        LOGF(log, L"error: cannot remove '%s': installed component(s) depend on it: %s (remove those first, or use /cascade)\n", id, list);
        FmSetLastMessage(L"Cannot remove '%s' while the components %s need it (remove those first, or use /cascade).", id, list);
        SetupCloseInfFile(cinf);
        return HRESULT_FROM_WIN32(ERROR_DEPENDENT_SERVICES_RUNNING);
    }
    StringCchCopyW(order[n++], 32, id);
    nf = EnabledFeatures(cinf, order, n, TRUE, feats, ARRAYSIZE(feats));
    if (nf && !(flags & FM_DISABLE_CASCADE))
    {
        WCHAR list[160] = L"";

        for (i = 0; i < nf; i++)
        {
            if (i) StringCchCatW(list, ARRAYSIZE(list), L", ");
            StringCchCatW(list, ARRAYSIZE(list), feats[i]);
        }
        LOGF(log, L"error: cannot remove '%s': enabled feature(s) need it: %s (turn those off first, or use /cascade)\n", id, list);
        FmSetLastMessage(L"Cannot remove '%s' while the features %s are turned on (turn those off first, or use /cascade).", id, list);
        SetupCloseInfFile(cinf);
        return HRESULT_FROM_WIN32(ERROR_DEPENDENT_SERVICES_RUNNING);
    }
    {
        /* the installed form of the component (powershell-7 for powershell7) goes with it: that uninstalls a program, so it is
         * not done unless it was asked for */
        WCHAR own[16][FM_MAX_ID];
        int no = EnabledFeatures(cinf, order, n, FALSE, own, ARRAYSIZE(own));

        if (no && !(flags & FM_DISABLE_CASCADE))
        {
            WCHAR list[160] = L"";

            for (i = 0; i < no; i++)
            {
                if (i) StringCchCatW(list, ARRAYSIZE(list), L", ");
                StringCchCatW(list, ARRAYSIZE(list), own[i]);
            }
            LOGF(log, L"error: cannot remove '%s': it is the installed form of the turned-on feature(s) %s, which would be uninstalled (use /cascade)\n", id, list);
            FmSetLastMessage(L"Removing '%s' uninstalls %s. Use /cascade to do that.", id, list);
            SetupCloseInfFile(cinf);
            return HRESULT_FROM_WIN32(ERROR_DEPENDENT_SERVICES_RUNNING);
        }
    }

    /* every entry of every component that goes is checked before the first one is touched */
    for (i = 0; i < n; i++)
    {
        hr = CheckComponent(cinf, medium, order[i], log);
        if (FAILED(hr))
        {
            SetupCloseInfFile(cinf);
            return hr;
        }
    }

    FmOpPhase(FM_PHASE_APPLY);
    if (!EnsureRecord(cinf, log))
    {
        LOGF(log, L"error: cannot write the component record (%lu)\n", GetLastError());
        FmSetLastMessage(L"The component record of this system cannot be written. Nothing was changed.");
        SetupCloseInfFile(cinf);
        return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
    }
    /* the features first: PowerShell 7 (the installed form of powershell7) is uninstalled before its installer package goes */
    for (i = 0; i < nf; i++)
    {
        LOGF(log, L"cascade: turning off the feature '%s'\n", feats[i]);
        hr = FmDisableEx(feats[i], flags, log);
        if (FAILED(hr)) { SetupCloseInfFile(cinf); return hr; }
    }
    nf = EnabledFeatures(cinf, order, n, FALSE, feats, ARRAYSIZE(feats));
    for (i = 0; i < nf; i++)
    {
        LOGF(log, L"turning off the feature '%s' that is the installed form of the component\n", feats[i]);
        hr = FmDisableEx(feats[i], flags, log);
        if (FAILED(hr)) { SetupCloseInfFile(cinf); return hr; }
    }

    for (i = 0; i < n; i++)
    {
        SetRemoving(order[i], TRUE);        /* flushed: an interrupted removal is found and reported (FillFeature) */
        hr = RemoveOne(cinf, medium, order[i], log, &waiting);
        if (FAILED(hr))
        {
            SetRemoving(order[i], FALSE);   /* it failed before it touched anything: nothing is half done */
            break;
        }
        SetInstalled(order[i], 0);
        SetRemoving(order[i], FALSE);
        LOGF(log, L"component '%s' removed\n", order[i]);
    }
    if (SUCCEEDED(hr))
    {
        RewriteRecord(L"removed", id, order, 0, log);
        if (waiting)
        {
            LOGF(log, L"note: %d file(s) are in use; their removal completes at the next restart\n", waiting);
            FmSetLastMessage(L"The component '%s' is removed except for files that are in use; they are deleted when the system restarts.", id);
        }
    }
    RegFlushKey(HKEY_LOCAL_MACHINE);
    SetupCloseInfFile(cinf);
    return hr;
}
