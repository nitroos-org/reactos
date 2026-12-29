/*
 * PROJECT:     ReactOS-Nitro Optional Features / Addon Manager (FEATMGMT-01)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Scoop root folder: who may own and change it, and the machine-wide
 *              SCOOP and PATH values that point into it.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka
 *
 * featmgr runs programs out of the Scoop root with its own (administrator) token and puts
 * <root>\shims on the machine PATH. So the root is used only when nobody but administrators
 * can change anything in it:
 *
 *   - a root that does not exist is created here, owned by Administrators, with a protected
 *     DACL: SYSTEM and Administrators full control, Users and Authenticated Users read and
 *     execute, and full control for the installing administrator's own account (a program
 *     that drops the Administrators group from its token, as PostgreSQL's initdb does,
 *     still has to write its data below the root);
 *   - a root that exists is used only when it and everything in it is owned by SYSTEM, by
 *     Administrators or by an administrator account and grants no write access to anybody
 *     else. Junctions and symbolic links are accepted only when they lead to a place inside
 *     the root (Scoop's own "current" and persist links). The folders above the root must not
 *     let anybody else rename or delete it.
 *
 * A folder that fails is left as it is: nothing in it is run, changed or deleted. The message says how to repair the
 * one item, and how to give the folder up: PATH stops naming <root>\shims before the folder goes away.
 */

#include "featmgr.h"
#include <winioctl.h>
#include <aclapi.h>
#include <sddl.h>
#include <lm.h>
#include <strsafe.h>

#define LOGF(log, ...) do { if (log) { fwprintf((log), __VA_ARGS__); fflush(log); } } while (0)

static const WCHAR ENV_KEY[] = L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment";

/* rights that change an object, its contents, its name or its security */
#define SR_WRITE_RIGHTS  (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_DELETE_CHILD | \
                          FILE_WRITE_ATTRIBUTES | DELETE | WRITE_DAC | WRITE_OWNER)
/* a folder above the root: rights that let the root be renamed away or the folder be opened up */
#define SR_PARENT_RIGHTS (FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER)
/* the drive's own folder cannot be renamed or deleted */
#define SR_DRIVE_RIGHTS  (FILE_DELETE_CHILD | WRITE_DAC | WRITE_OWNER)

#define SR_PATH_CCH   32768
#define SR_MAX_DEPTH  128
#define SR_MAX_ADMINS 64

#ifndef IO_REPARSE_TAG_SYMLINK
#define IO_REPARSE_TAG_SYMLINK 0xA000000CL
#endif

typedef struct _SR_REPARSE
{
    DWORD Tag;
    WORD  DataLength;
    WORD  Reserved;
    WORD  SubstituteOffset;
    WORD  SubstituteLength;
    WORD  PrintOffset;
    WORD  PrintLength;
    BYTE  Data[1];              /* symbolic link: ULONG Flags, then the names; mount point: the names */
} SR_REPARSE;

typedef struct _SR_CHECK
{
    FILE  *log;
    WCHAR *path;                /* "\\?\X:\...", SR_PATH_CCH */
    size_t rootLen;             /* length of the root inside path, including the prefix */
    WCHAR  root[MAX_PATH];
    BYTE   admins[SR_MAX_ADMINS][SECURITY_MAX_SID_SIZE];
    DWORD  nAdmins;
    DWORD  items;
    int    linkDir;             /* the link being refused: 1 to a folder, 0 to a file, -1 not known */
} SR_CHECK;

/* ---- who counts as an administrator -------------------------------------- */

static void AddAdmin(SR_CHECK *c, PSID sid)
{
    if (c->nAdmins < SR_MAX_ADMINS && sid && IsValidSid(sid) && GetLengthSid(sid) <= SECURITY_MAX_SID_SIZE)
        CopySid(SECURITY_MAX_SID_SIZE, c->admins[c->nAdmins++], sid);
}

/* The accounts that are direct members of the local Administrators group, and the account featmgr runs as when
 * its token has that group. */
static void LoadAdmins(SR_CHECK *c)
{
    BYTE ba[SECURITY_MAX_SID_SIZE];
    DWORD cb = sizeof(ba), cchName = 256, cchDom = 256, read = 0, total = 0, i;
    WCHAR name[256], dom[256];
    SID_NAME_USE use;
    LOCALGROUP_MEMBERS_INFO_0 *m = NULL;
    DWORD_PTR resume = 0;
    HANDLE tok;

    if (FmIsAdministrator() && OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
    {
        BYTE ub[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        DWORD n;
        if (GetTokenInformation(tok, TokenUser, ub, sizeof(ub), &n)) AddAdmin(c, ((TOKEN_USER *)ub)->User.Sid);
        CloseHandle(tok);
    }
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, ba, &cb)) return;
    if (!LookupAccountSidW(NULL, ba, name, &cchName, dom, &cchDom, &use)) return;
    if (NetLocalGroupGetMembers(NULL, name, 0, (LPBYTE *)&m, MAX_PREFERRED_LENGTH, &read, &total, &resume) == NERR_Success)
        for (i = 0; i < read; i++) AddAdmin(c, m[i].lgrmi0_sid);
    if (m) NetApiBufferFree(m);
}

static BOOL IsSystemOrAdminsSid(PSID sid)
{
    return IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid);
}

static BOOL IsTrustedSid(const SR_CHECK *c, PSID sid)
{
    DWORD i;
    if (IsSystemOrAdminsSid(sid)) return TRUE;
    for (i = 0; i < c->nAdmins; i++)
        if (EqualSid(sid, (PSID)c->admins[i])) return TRUE;
    return FALSE;
}

/* ---- what points into the root ------------------------------------------- */

/* One entry of a ';' separated list names dir: blanks, quotes, trailing backslashes and the direction of the slashes
 * aside, as written or expanded. A short (8.3) name and a variable this process does not have are not recognised. */
static BOOL EntryNames(const WCHAR *e, size_t n, LPCWSTR dir)
{
    WCHAR one[MAX_PATH], full[MAX_PATH];
    size_t dl = wcslen(dir), i;
    DWORD x;

    while (n && *e == L' ') e++, n--;
    while (n && e[n - 1] == L' ') n--;
    if (n && *e == L'"') e++, n--;
    if (n && e[n - 1] == L'"') n--;
    if (!n || n >= MAX_PATH) return FALSE;
    memcpy(one, e, n * sizeof(WCHAR));
    one[n] = L'\0';
    for (i = 0; i < n; i++)
        if (one[i] == L'/') one[i] = L'\\';
    while (n && one[n - 1] == L'\\') one[--n] = L'\0';
    if (n == dl && !_wcsicmp(one, dir)) return TRUE;
    x = ExpandEnvironmentStringsW(one, full, MAX_PATH);
    if (!x || x > MAX_PATH) return FALSE;
    n = wcslen(full);
    while (n && full[n - 1] == L'\\') full[--n] = L'\0';
    return !_wcsicmp(full, dir);
}

/* Copies list to out (may be NULL) without the entries that name dir; TRUE when there was one. */
static BOOL PathWithout(LPCWSTR list, LPCWSTR dir, WCHAR *out)
{
    BOOL found = FALSE;
    size_t used = 0;

    while (*list)
    {
        const WCHAR *end = wcschr(list, L';');
        size_t n = end ? (size_t)(end - list) : wcslen(list);

        if (EntryNames(list, n, dir))
            found = TRUE;
        else if (out && n)
        {
            if (used) out[used++] = L';';
            memcpy(out + used, list, n * sizeof(WCHAR));
            used += n;
        }
        if (!end) break;
        list = end + 1;
    }
    if (out) out[used] = L'\0';
    return found;
}

/* A string value in newly allocated memory; NULL when there is none. */
static WCHAR *ReadString(HKEY k, LPCWSTR name, DWORD *type, LONG *error)
{
    WCHAR *v;
    DWORD cb = 0;
    LONG r = RegQueryValueExW(k, name, NULL, type, NULL, &cb);

    *error = r;
    if (r != ERROR_SUCCESS) return NULL;
    if (*type != REG_SZ && *type != REG_EXPAND_SZ) { *error = ERROR_INVALID_DATA; return NULL; }
    v = (WCHAR *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb + 2 * sizeof(WCHAR));
    if (!v) { *error = ERROR_OUTOFMEMORY; return NULL; }
    *error = RegQueryValueExW(k, name, NULL, type, (BYTE *)v, &cb);
    if (*error == ERROR_SUCCESS) return v;
    HeapFree(GetProcessHeap(), 0, v);
    return NULL;
}

static BOOL MachinePathNames(LPCWSTR dir)
{
    WCHAR *path;
    DWORD type;
    LONG r;
    HKEY k;
    BOOL found = FALSE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ENV_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return FALSE;
    path = ReadString(k, L"Path", &type, &r);
    if (path)
    {
        found = PathWithout(path, dir, NULL);
        HeapFree(GetProcessHeap(), 0, path);
    }
    RegCloseKey(k);
    return found;
}

/* <root>\shims out of the Path value of an environment key, and its SCOOP value deleted. With onlyOwn, SCOOP stays
 * unless it names root. */
static LONG ForgetRoot(HKEY hive, LPCWSTR key, LPCWSTR root, BOOL onlyOwn)
{
    WCHAR shims[MAX_PATH], *old, *neu, *var;
    DWORD type;
    HKEY k;
    LONG r;

    if (FAILED(StringCchPrintfW(shims, MAX_PATH, L"%s\\shims", root))) return ERROR_FILENAME_EXCED_RANGE;
    r = RegOpenKeyExW(hive, key, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &k);
    if (r != ERROR_SUCCESS) return r;
    old = ReadString(k, L"Path", &type, &r);
    if (old)
    {
        neu = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, (wcslen(old) + 1) * sizeof(WCHAR));
        if (!neu) r = ERROR_OUTOFMEMORY;
        else
        {
            if (PathWithout(old, shims, neu))
                r = RegSetValueExW(k, L"Path", 0, type, (const BYTE *)neu, (DWORD)((wcslen(neu) + 1) * sizeof(WCHAR)));
            HeapFree(GetProcessHeap(), 0, neu);
        }
        HeapFree(GetProcessHeap(), 0, old);
    }
    else if (r == ERROR_FILE_NOT_FOUND)
        r = ERROR_SUCCESS;
    if (r == ERROR_SUCCESS)
    {
        BOOL drop = !onlyOwn;
        if (onlyOwn)
        {
            LONG e;
            var = ReadString(k, L"SCOOP", &type, &e);
            if (var)
            {
                drop = EntryNames(var, wcslen(var), root);
                HeapFree(GetProcessHeap(), 0, var);
            }
        }
        if (drop)
        {
            r = RegDeleteValueW(k, L"SCOOP");
            if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
        }
    }
    RegCloseKey(k);
    return r;
}

/* ---- the verdict --------------------------------------------------------- */

static void SidName(PSID sid, LPWSTR out, DWORD cch)
{
    WCHAR name[256], dom[256];
    DWORD cn = 256, cd = 256;
    SID_NAME_USE use;
    LPWSTR s = NULL;

    if (LookupAccountSidW(NULL, sid, name, &cn, dom, &cd, &use))
        StringCchPrintfW(out, cch, L"%s%s%s", dom, dom[0] ? L"\\" : L"", name);
    else if (ConvertSidToStringSidW(sid, &s))
    {
        StringCchCopyW(out, cch, s);
        LocalFree(s);
    }
    else
        StringCchCopyW(out, cch, L"another account");
}

/* what is wrong, which decides what can be done about the item */
typedef enum
{
    SR_OTHER,           /* the folder itself cannot be used as it is */
    SR_PLACE,           /* the SCOOP variable names a place no Scoop folder can be */
    SR_OWNER,           /* item: not owned by an administrator */
    SR_ACCESS,          /* item: somebody else can write */
    SR_LINK,            /* item: a link that is not accepted */
    SR_PERMS            /* item: permissions that cannot be judged */
} SR_FAULT;

static void Append(WCHAR *out, size_t cch, LPCWSTR fmt, ...)
{
    size_t n = wcslen(out);
    va_list ap;

    if (n + 1 >= cch) return;
    va_start(ap, fmt);
    StringCchVPrintfW(out + n, cch - n, fmt, ap);
    va_end(ap);
}

/* The last part of p, up to its first dot and without the blanks before that, is a reserved device name: a command
 * given that path would act on the device instead of the item. */
static BOOL EndsInDeviceName(LPCWSTR p)
{
    static const LPCWSTR names[] = { L"CON", L"PRN", L"AUX", L"NUL" };
    LPCWSTR name = wcsrchr(p, L'\\');
    size_t n, i;

    name = name ? name + 1 : p;
    for (n = 0; name[n] && name[n] != L'.'; n++) {}
    while (n && name[n - 1] == L' ') n--;
    if (n == 3)
        for (i = 0; i < ARRAYSIZE(names); i++)
            if (!_wcsnicmp(name, names[i], 3)) return TRUE;
    return n == 4 && (!_wcsnicmp(name, L"COM", 3) || !_wcsnicmp(name, L"LPT", 3)) && name[3] >= L'0' && name[3] <= L'9';
}

/* A command line is printed only around a path that a command line reads as the text it is: below the root a name is
 * whatever its maker chose. ASCII letters, digits and "space \ : . _ -" mean nothing to cmd or PowerShell inside
 * quotes. A name that ends in a blank or a dot, or a path that is too long, would name something else. */
static BOOL PlainPath(LPCWSTR p)
{
    size_t i;

    for (i = 0; p[i]; i++)
    {
        WCHAR ch = p[i];

        if (i >= MAX_PATH - 1) return FALSE;
        if (!((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9')
              || wcschr(L" \\:._-", ch)))
            return FALSE;
        if ((ch == L' ' || ch == L'.') && (!p[i + 1] || p[i + 1] == L'\\')) return FALSE;
    }
    return i != 0 && !EndsInDeviceName(p);
}

/* icacls.exe by its full path: a bare name is looked up in the current folder and along PATH, which can start with
 * the very folder that is refused. FALSE when that path cannot be printed bare. */
static BOOL IcaclsPath(WCHAR *out, DWORD cch)
{
    UINT n = GetSystemDirectoryW(out, cch);

    if (!n || n >= cch || FAILED(StringCchCatW(out, cch, L"\\icacls.exe"))) return FALSE;
    return PlainPath(out) && !wcschr(out, L' ');
}

/* How to repair this one item. The root or a folder above it keeps what it has from its parent; an item below the
 * root can take the permissions of its folder, which has passed already. The command is for Command Prompt; when the
 * path cannot go into one, the same thing is said in words. */
static void RepairAdvice(SR_CHECK *c, WCHAR *out, size_t cch, LPCWSTR path, SR_FAULT fault, PSID sid)
{
    BOOL below = !_wcsnicmp(path, c->root, wcslen(c->root)) && path[wcslen(c->root)] == L'\\';
    BOOL above = wcslen(path) < wcslen(c->root);
    BOOL drive = wcslen(path) <= 3;
    BOOL plain = PlainPath(path);
    WCHAR icacls[MAX_PATH];
    BOOL tool = IcaclsPath(icacls, MAX_PATH);
    LPCWSTR words;
    LPWSTR s = NULL;

    if (fault == SR_OTHER || fault == SR_PLACE) return;
    if (fault == SR_LINK)
    {
        if (plain && c->linkDir >= 0)
            Append(out, cch, L" To repair, remove the link in a Command Prompt run as administrator: %s \"%s\" (what it "
                   L"leads to is not touched).", c->linkDir ? L"rmdir" : L"del", path);
        else
            Append(out, cch, L" To repair, remove the link itself and not what it leads to. No command is given for it.");
        return;
    }
    Append(out, cch, L" To repair this one item, if you know that only administrators have put things there,");
    if (fault == SR_OWNER)
        words = L"make Administrators its owner";
    else if ((fault == SR_PERMS || fault == SR_ACCESS) && below)
        words = L"let it take the permissions of its folder again";
    else if (fault == SR_ACCESS)
        words = L"take that account's right to change it away";
    else
        words = L"set the owner and permissions so that only administrators can change it";

    if (plain && tool && (fault == SR_OWNER || ((fault == SR_PERMS || fault == SR_ACCESS) && below)))
    {
        Append(out, cch, L" run in a Command Prompt as administrator: %s \"%s\" %s", icacls, path,
               fault == SR_OWNER ? L"/setowner *S-1-5-32-544" : L"/reset");
    }
    else if (plain && tool && fault == SR_ACCESS && sid && ConvertSidToStringSidW(sid, &s))
    {
        Append(out, cch, L" run in a Command Prompt as administrator: ");
        if (drive)      /* no quotes: a backslash before the closing quote would take it along */
            Append(out, cch, L"%s %s", icacls, path);
        else
            Append(out, cch, L"%s \"%s\" /inheritance:d", icacls, path);
        if (above)
            Append(out, cch, L" /grant \"*S-1-5-32-544:(OI)(CI)F\"");
        Append(out, cch, L" /remove:g *%s (this takes away every right that account has there, reading too%s)", s,
               !above && !wcsncmp(s, L"S-1-5-21-", 9) ? L"; add /T for everything in it" : L"");
        LocalFree(s);
    }
    else
    {
        Append(out, cch, L" %s", words);
        if (!plain)
            Append(out, cch, L" (no command is given: the name holds something a command line could read differently)");
        else if (!tool && (fault == SR_OWNER || fault == SR_ACCESS || (fault == SR_PERMS && below)))
            Append(out, cch, L" (no command is given: the path of icacls.exe in the system directory cannot be written "
                             L"into a command line)");
    }
    /* The root is never named here as a thing to move or delete, neither by itself nor as the folder that holds an
     * item: PATH may still name it, and the order for giving it up is said after this. An item with a device name is
     * not removed by its own path: the folder that holds it is. */
    if (above)
        Append(out, cch, L". Otherwise use another folder (the machine SCOOP variable).");
    else if (below && !EndsInDeviceName(path))
        Append(out, cch, L". Otherwise delete it.");
    else if (below && wcschr(path + wcslen(c->root) + 1, L'\\'))
        Append(out, cch, L". Otherwise move or delete the folder that holds it.");
    else
        Append(out, cch, L".");
}

/* Always FALSE, so that a check can "return Refuse(...)". */
static BOOL Refuse(SR_CHECK *c, LPCWSTR path, LPCWSTR why, PSID sid, SR_FAULT fault)
{
    WCHAR who[520], shown[400], shims[MAX_PATH], what[1024], advice[2048];
    BOOL named = FALSE, foreign;

    who[0] = L'\0';
    if (sid) SidName(sid, who, ARRAYSIZE(who));
    if (!wcsncmp(path, L"\\\\?\\", 4)) path += 4;
    StringCchCopyNW(shown, ARRAYSIZE(shown), path, ARRAYSIZE(shown) - 1);     /* a cut-off name is still useful */
    StringCchPrintfW(what, ARRAYSIZE(what), L"%s %s%s%s", shown, why, sid ? L" " : L"", who);
    if (SUCCEEDED(StringCchPrintfW(shims, MAX_PATH, L"%s\\shims", c->root)))
        named = MachinePathNames(shims);

    /* a root that belongs to somebody else is never repaired */
    foreign = fault == SR_OWNER && !_wcsicmp(path, c->root);
    advice[0] = L'\0';
    if (named)
        Append(advice, ARRAYSIZE(advice), L" The machine PATH still names %s: every user's commands are looked up there.", shims);
    /* the whole path, not the shortened one: a command must name the item itself or not be there */
    if (!foreign) RepairAdvice(c, advice, ARRAYSIZE(advice), path, fault, sid);
    if (fault == SR_PLACE)
        Append(advice, ARRAYSIZE(advice), L" Set the machine SCOOP variable to a folder on a local NTFS drive, or delete "
               L"it (and take %s out of the machine PATH), then install Scoop again.", shims);
    else
        Append(advice, ARRAYSIZE(advice), L" %s give the folder up: FIRST take %s out of the machine PATH and delete the "
               L"machine SCOOP variable, THEN move %s away and install Scoop again.",
               !foreign && fault != SR_OTHER ? L"Or" : L"To", shims, c->root);

    LOGF(c->log, L"error: the Scoop folder is not used: %s. Nothing in it was run or changed.\n", what);
    LOGF(c->log, L" %s\n", advice);
    FmSetLastMessage(L"The Scoop folder is not used: %s. Nothing in it was run or changed.%s", what, advice);
    return FALSE;
}

/* The owner and the DACL of the object behind h. */
static BOOL CheckSecurity(SR_CHECK *c, HANDLE h, LPCWSTR path, BOOL isDir, DWORD rights, BOOL inheritable, BOOL strictOwner)
{
    static GENERIC_MAPPING map = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
    PSECURITY_DESCRIPTOR sd = NULL;
    PSID owner = NULL;
    PACL dacl = NULL;
    BOOL ok = FALSE;
    DWORD i;

    if (GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                        &owner, NULL, &dacl, NULL, &sd) != ERROR_SUCCESS)
        return Refuse(c, path, L"has permissions that cannot be read", NULL, SR_PERMS);
    if (!owner || !IsValidSid(owner))
        Refuse(c, path, L"has no owner", NULL, SR_OWNER);
    else if (strictOwner ? !IsSystemOrAdminsSid(owner) : !IsTrustedSid(c, owner))
        Refuse(c, path, strictOwner ? L"is not owned by Administrators or SYSTEM, its owner is" : L"is owned by", owner, SR_OWNER);
    else if (!dacl)
        Refuse(c, path, L"has no access control list", NULL, SR_PERMS);
    else
    {
        ok = TRUE;
        for (i = 0; ok && i < dacl->AceCount; i++)
        {
            ACCESS_ALLOWED_ACE *ace;
            DWORD mask;
            PSID sid;

            if (!GetAce(dacl, i, (void **)&ace)) { ok = Refuse(c, path, L"has permissions that cannot be read", NULL, SR_PERMS); break; }
            if (ace->Header.AceType == ACCESS_DENIED_ACE_TYPE || ace->Header.AceType == 6 /* denied object */
                || ace->Header.AceType == 10 /* denied callback */ || ace->Header.AceType == 12)
                continue;
            if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) { ok = Refuse(c, path, L"has a kind of permission entry that is not understood", NULL, SR_PERMS); break; }
            /* an inherit-only entry says what a file made here later gets */
            if ((ace->Header.AceFlags & INHERIT_ONLY_ACE) && (!isDir || !inheritable)) continue;
            mask = ace->Mask;
            MapGenericMask(&mask, &map);
            if (!(mask & rights)) continue;
            sid = (PSID)&ace->SidStart;
            /* CREATOR OWNER and OWNER RIGHTS stand for the owner, and only administrators can be one here */
            if (IsWellKnownSid(sid, WinCreatorOwnerSid)) continue;
            {
                static SID ownerRights = { SID_REVISION, 1, { SECURITY_CREATOR_SID_AUTHORITY }, { 4 } };
                if (EqualSid(sid, &ownerRights)) continue;
            }
            if (!IsTrustedSid(c, sid)) ok = Refuse(c, path, L"can be changed by", sid, SR_ACCESS);
        }
    }
    LocalFree(sd);
    return ok;
}

static HANDLE OpenItem(LPCWSTR path)
{
    return CreateFileW(path, READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
}

/* "." or ".." as a whole component at t[i] (i starts a component): its length, else 0 */
static size_t DotComponent(const WCHAR *t, size_t n, size_t i)
{
    size_t d = 0;
    while (d < 2 && i + d < n && t[i + d] == L'.') d++;
    return d && (i + d == n || t[i + d] == L'\\') ? d : 0;
}

/* The path a relative symbolic link leads to, in out: the folder the link is in (a real folder, every one above it
 * too), one level up for each ".." the target starts with, then the rest of the target. A target that starts with "\"
 * starts at the drive. A ".." after a name is not accepted: what it means would depend on what that name is. */
static BOOL ResolveRelative(LPCWSTR link, const WCHAR *t, size_t n, WCHAR *out, size_t cch)
{
    size_t i = 0, len;

    if (FAILED(StringCchCopyW(out, cch, link))) return FALSE;
    if (n && t[0] == L'\\')
        out[2] = L'\0';                 /* "X:" */
    else
    {
        WCHAR *slash = wcsrchr(out, L'\\');
        if (!slash) return FALSE;
        *slash = L'\0';
        while (i < n)
        {
            size_t d = DotComponent(t, n, i);
            if (!d) break;
            if (d == 2)
            {
                slash = wcsrchr(out, L'\\');
                if (!slash) return FALSE;   /* above the drive */
                *slash = L'\0';
            }
            i += d;
            while (i < n && t[i] == L'\\') i++;
        }
    }
    len = wcslen(out);
    if (i < n)
    {
        if (t[i] != L'\\')
        {
            if (len + 1 >= cch) return FALSE;
            out[len++] = L'\\';
        }
        if (len + (n - i) >= cch) return FALSE;
        memcpy(out + len, t + i, (n - i) * sizeof(WCHAR));
        len += n - i;
    }
    out[len] = L'\0';
    return TRUE;
}

/* A junction or symbolic link is accepted only when its target is the root or lies inside it: what it leads to is
 * then checked as part of the root. */
static BOOL CheckLink(SR_CHECK *c, HANDLE h)
{
    BYTE *buf;
    SR_REPARSE *r;
    DWORD got = 0, skip = 0;
    const WCHAR *t, *root = c->path + 4;
    WCHAR *joined = NULL;
    size_t n, rl = c->rootLen - 4, i;
    BOOL ok = FALSE, relative = FALSE;
    BY_HANDLE_FILE_INFORMATION bi;

    /* from the open item itself: "del" given for a link to a folder would delete the files behind it */
    c->linkDir = GetFileInformationByHandle(h, &bi) ? (bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 : -1;
    buf = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
    if (!buf) return Refuse(c, c->path, L"cannot be checked (out of memory)", NULL, SR_OTHER);
    r = (SR_REPARSE *)buf;
    if (!DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, NULL, 0, buf, MAXIMUM_REPARSE_DATA_BUFFER_SIZE, &got, NULL))
        goto out;
    if (r->Tag == IO_REPARSE_TAG_SYMLINK)
    {
        relative = *(const DWORD *)r->Data & 1;
        skip = sizeof(DWORD);
    }
    else if (r->Tag != IO_REPARSE_TAG_MOUNT_POINT)
        goto out;
    if (FIELD_OFFSET(SR_REPARSE, Data) + skip + r->SubstituteOffset + r->SubstituteLength > got) goto out;
    t = (const WCHAR *)(r->Data + skip + r->SubstituteOffset);
    n = r->SubstituteLength / sizeof(WCHAR);
    for (i = 0; i < n; i++)
        if (t[i] == L'/' || !t[i] || (relative && t[i] == L':')) goto out;
    if (relative)
    {
        joined = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, SR_PATH_CCH * sizeof(WCHAR));
        if (!joined || !ResolveRelative(c->path + 4, t, n, joined, SR_PATH_CCH)) goto out;
        t = joined;
        n = wcslen(joined);
    }
    else
    {
        if (n < 4 || wcsncmp(t, L"\\??\\", 4)) goto out;
        t += 4; n -= 4;
    }
    while (n && t[n - 1] == L'\\') n--;
    if (n < rl || _wcsnicmp(t, root, rl) || (n > rl && t[rl] != L'\\')) goto out;
    for (i = rl; i < n; i++)
        if (t[i] == L'\\' && DotComponent(t, n, i + 1)) goto out;
    ok = TRUE;
out:
    if (joined) HeapFree(GetProcessHeap(), 0, joined);
    HeapFree(GetProcessHeap(), 0, buf);
    return ok ? TRUE : Refuse(c, c->path, L"is a link that leads out of the Scoop folder or cannot be followed", NULL, SR_LINK);
}

/* c->path (len characters) and, for a folder, everything below it. */
static BOOL CheckTree(SR_CHECK *c, size_t len, int depth)
{
    BY_HANDLE_FILE_INFORMATION bi;
    WIN32_FIND_DATAW fd;
    HANDLE h, find;
    BOOL isDir, ok;

    h = OpenItem(c->path);
    if (h == INVALID_HANDLE_VALUE)
    {
        /* a running program may remove its own file between the listing and here: nothing is left to judge */
        DWORD e = GetLastError();
        if (depth && (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)) return TRUE;
        return Refuse(c, c->path, L"cannot be opened", NULL, SR_PERMS);
    }
    if (!GetFileInformationByHandle(h, &bi))
    {
        CloseHandle(h);
        return Refuse(c, c->path, L"cannot be read", NULL, SR_PERMS);
    }
    isDir = (bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    ok = CheckSecurity(c, h, c->path, isDir, SR_WRITE_RIGHTS, TRUE, depth == 0);
    c->items++;
    if (ok && (bi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        if (depth == 0) ok = Refuse(c, c->path, L"is a link, not a folder", NULL, SR_OTHER);
        else ok = CheckLink(c, h);
        CloseHandle(h);
        return ok;
    }
    CloseHandle(h);
    if (!ok) return FALSE;
    if (depth == 0 && !isDir) return Refuse(c, c->path, L"is a file, not a folder", NULL, SR_OTHER);
    if (!isDir) return TRUE;
    if (depth >= SR_MAX_DEPTH || len + 3 >= SR_PATH_CCH) return Refuse(c, c->path, L"is nested too deeply to check", NULL, SR_OTHER);

    StringCchCopyW(c->path + len, SR_PATH_CCH - len, L"\\*");
    find = FindFirstFileW(c->path, &fd);
    c->path[len] = L'\0';
    if (find == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? TRUE : Refuse(c, c->path, L"cannot be listed", NULL, SR_PERMS);
    do
    {
        size_t nl;
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        nl = wcslen(fd.cFileName);
        if (len + 1 + nl >= SR_PATH_CCH) { ok = Refuse(c, c->path, L"holds a name that is too long to check", NULL, SR_OTHER); break; }
        c->path[len] = L'\\';
        memcpy(c->path + len + 1, fd.cFileName, (nl + 1) * sizeof(WCHAR));
        ok = CheckTree(c, len + 1 + nl, depth + 1);
        c->path[len] = L'\0';
    } while (ok && FindNextFileW(find, &fd));
    if (ok && GetLastError() != ERROR_NO_MORE_FILES) ok = Refuse(c, c->path, L"cannot be listed", NULL, SR_PERMS);
    FindClose(find);
    return ok;
}

/* The drive and every folder between it and the root. */
static BOOL CheckParents(SR_CHECK *c, LPCWSTR root)
{
    WCHAR p[MAX_PATH + 8];
    size_t i, n = wcslen(root);

    for (i = 2; i < n; i++)
    {
        BY_HANDLE_FILE_INFORMATION bi;
        BOOL drive = (i == 2), ok;
        HANDLE h;

        if (root[i] != L'\\') continue;
        if (FAILED(StringCchPrintfW(p, ARRAYSIZE(p), L"\\\\?\\%.*s", (int)(drive ? 3 : i), root))) return FALSE;
        h = OpenItem(p);
        if (h == INVALID_HANDLE_VALUE) return Refuse(c, p, L"cannot be opened", NULL, SR_PERMS);
        if (!GetFileInformationByHandle(h, &bi) || !(bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            || (!drive && (bi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)))
            ok = Refuse(c, p, L"is not a plain folder", NULL, SR_OTHER);
        else
            ok = CheckSecurity(c, h, p, TRUE, drive ? SR_DRIVE_RIGHTS : SR_PARENT_RIGHTS, FALSE, FALSE);
        CloseHandle(h);
        if (!ok) return FALSE;
    }
    return TRUE;
}

static BOOL CreateRoot(SR_CHECK *c, LPCWSTR root)
{
    WCHAR sddl[512], user[200];
    SECURITY_ATTRIBUTES sa;
    PSECURITY_DESCRIPTOR sd = NULL;
    HANDLE tok;
    BOOL ok;

    user[0] = L'\0';
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
    {
        BYTE ub[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        LPWSTR s = NULL;
        DWORD n;
        if (GetTokenInformation(tok, TokenUser, ub, sizeof(ub), &n)
            && !IsWellKnownSid(((TOKEN_USER *)ub)->User.Sid, WinLocalSystemSid)
            && ConvertSidToStringSidW(((TOKEN_USER *)ub)->User.Sid, &s))
        {
            StringCchPrintfW(user, ARRAYSIZE(user), L"(A;OICI;FA;;;%s)", s);
            LocalFree(s);
        }
        CloseHandle(tok);
    }
    StringCchPrintfW(sddl, ARRAYSIZE(sddl),
                     L"O:BAD:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;BU)(A;OICI;0x1200a9;;;AU)%s", user);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL))
        return Refuse(c, root, L"cannot be created (no security descriptor)", NULL, SR_OTHER);
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;
    /* a folder that somebody made in the meantime is not taken over: the check below judges whatever is there */
    ok = CreateDirectoryW(root, &sa) || GetLastError() == ERROR_ALREADY_EXISTS;
    LocalFree(sd);
    return ok ? TRUE : Refuse(c, root, L"cannot be created", NULL, SR_OTHER);
}

/* create: make the root when it is not there. Otherwise a missing root is an error (nothing may be run from a path
 * that anybody could still create). */
static HRESULT CheckRoot(BOOL create, FILE *log)
{
    WCHAR root[MAX_PATH], full[MAX_PATH], vol[4];
    SR_CHECK *c;
    DWORD flags = 0, at, n;
    HRESULT hr = HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);

    /* test hook (checked builds): with a stand-in for Scoop nothing is run out of the root, a throwaway test folder */
    if (FmScoopStandIn(full, MAX_PATH)) return S_OK;
    c = (SR_CHECK *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (!c) return E_OUTOFMEMORY;
    c->log = log;
    c->path = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, SR_PATH_CCH * sizeof(WCHAR));
    if (!c->path) { hr = E_OUTOFMEMORY; goto out; }
    if (!FmScoopRoot(root, MAX_PATH)) goto out;
    n = (DWORD)wcslen(root);
    while (n > 3 && root[n - 1] == L'\\') root[--n] = L'\0';
    StringCchCopyW(c->root, MAX_PATH, root);
    if (n < 4 || root[1] != L':' || root[2] != L'\\' || wcschr(root, L'/')
        || !GetFullPathNameW(root, MAX_PATH, full, NULL) || _wcsicmp(full, root))
    {
        Refuse(c, root, L"is not a full path of a folder on a local drive", NULL, SR_PLACE);
        goto out;
    }
    vol[0] = root[0]; vol[1] = L':'; vol[2] = L'\\'; vol[3] = L'\0';
    if (GetDriveTypeW(vol) == DRIVE_REMOTE
        || !GetVolumeInformationW(vol, NULL, 0, NULL, NULL, &flags, NULL, 0) || !(flags & FILE_PERSISTENT_ACLS))
    {
        Refuse(c, root, L"is on a drive that cannot restrict who changes files (NTFS is needed)", NULL, SR_PLACE);
        goto out;
    }
    LoadAdmins(c);
    if (!CheckParents(c, root)) goto out;
    at = GetFileAttributesW(root);
    if (at == INVALID_FILE_ATTRIBUTES)
    {
        DWORD e = GetLastError();
        if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) { Refuse(c, root, L"cannot be read", NULL, SR_OTHER); goto out; }
        if (!create)
        {
            if (!FmScoopNoteLeftover(log))
            {
                LOGF(log, L"error: Scoop is not installed: %s does not exist\n", root);
                FmSetLastMessage(L"Scoop is not installed: %s does not exist. Install the 'scoop' feature first.", root);
            }
            hr = HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
            goto out;
        }
        if (!CreateRoot(c, root)) goto out;
    }
    StringCchPrintfW(c->path, SR_PATH_CCH, L"\\\\?\\%s", root);
    c->rootLen = wcslen(c->path);
    FmOpStep(L"Checking who can change %s", root);
    if (!CheckTree(c, c->rootLen, 0)) goto out;
    LOGF(log, L"  %s: %lu items checked, only administrators can change them\n", root, c->items);
    hr = S_OK;
out:
    if (c->path) HeapFree(GetProcessHeap(), 0, c->path);
    HeapFree(GetProcessHeap(), 0, c);
    return hr;
}

/* A root that is gone while the machine PATH still names its shims folder: says so (and returns TRUE); changes
 * nothing. */
BOOL FmScoopNoteLeftover(FILE *log)
{
    WCHAR root[MAX_PATH], shims[MAX_PATH];

    if (!FmScoopRoot(root, MAX_PATH) || FAILED(StringCchPrintfW(shims, MAX_PATH, L"%s\\shims", root))) return FALSE;
    if (GetFileAttributesW(root) != INVALID_FILE_ATTRIBUTES || !MachinePathNames(shims)) return FALSE;
    LOGF(log, L"error: %s does not exist, but the machine PATH still names %s. An administrator must take that entry "
              L"out of PATH and delete the machine SCOOP variable, or install the 'scoop' feature again.\n", root, shims);
    FmSetLastMessage(L"%s does not exist, but the machine PATH still names %s. An administrator must take that entry out "
                     L"of PATH and delete the machine SCOOP variable, or install the 'scoop' feature again.", root, shims);
    return TRUE;
}

/* Before Scoop is removed: the machine PATH and SCOOP stop naming the root first, so that a removal that is cut off
 * leaves no entry behind. */
HRESULT FmScoopRootUnpublish(FILE *log)
{
    WCHAR root[MAX_PATH], test[MAX_PATH];
    LONG r;

    if (FmScoopStandIn(test, MAX_PATH)) return S_OK;
    if (!FmScoopRoot(root, MAX_PATH)) return E_FAIL;
    r = ForgetRoot(HKEY_LOCAL_MACHINE, ENV_KEY, root, FALSE);
    if (r == ERROR_SUCCESS)
    {
        LOGF(log, L"  PATH and SCOOP no longer name %s. If the removal does not finish, delete that folder, or set the "
                  L"machine SCOOP variable to it and remove Scoop again.\n", root);
        /* the upstream installer also put the root into the PATH of the account that installed it */
        FmScoopRootForgetUser(log, root);
        return S_OK;
    }
    LOGF(log, L"error: cannot take SCOOP and PATH back (error %ld)\n", r);
    FmSetLastMessage(L"Scoop was not removed: SCOOP and PATH could not be taken back first (error %ld).", r);
    return HRESULT_FROM_WIN32(r);
}

/* After an install whose result did not pass: the upstream installer has put the root into the PATH of the account
 * that ran it. */
void FmScoopRootForgetUser(FILE *log, LPCWSTR known)
{
    WCHAR root[MAX_PATH], test[MAX_PATH];
    LONG r;

    if (FmScoopStandIn(test, MAX_PATH)) return;
    if (known)
        StringCchCopyW(root, MAX_PATH, known);
    else if (!FmScoopRoot(root, MAX_PATH))
        return;
    r = ForgetRoot(HKEY_CURRENT_USER, L"Environment", root, TRUE);
    if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND)
        LOGF(log, L"warning: take %s\\shims out of your own PATH (error %ld)\n", root, r);
}

HRESULT FmScoopRootPrepare(FILE *log)
{
    return CheckRoot(TRUE, log);
}

HRESULT FmScoopRootCheck(FILE *log)
{
    return CheckRoot(FALSE, log);
}

/* ---- machine-wide values ------------------------------------------------- */

/* TRUE when the ';' separated list has dir as one of its entries. */
static BOOL PathHas(LPCWSTR list, LPCWSTR dir)
{
    size_t dl = wcslen(dir);

    while (*list)
    {
        const WCHAR *e = wcschr(list, L';');
        size_t n = e ? (size_t)(e - list) : wcslen(list);
        while (n && list[n - 1] == L'\\') n--;
        if (n == dl && !_wcsnicmp(list, dir, dl)) return TRUE;
        if (!e) break;
        list = e + 1;
    }
    return FALSE;
}

/* The machine SCOOP variable and <root>\shims in front of the machine PATH. Only after the whole root passed. */
HRESULT FmScoopRootPublish(FILE *log)
{
    WCHAR root[MAX_PATH], shims[MAX_PATH], *old = NULL, *neu = NULL;
    DWORD type = REG_EXPAND_SZ, cb = 0;
    HKEY k = NULL;
    LONG r;
    size_t cch;
    HRESULT hr;

    if (FmScoopStandIn(shims, MAX_PATH)) return S_OK;
    hr = FmScoopRootCheck(log);
    if (FAILED(hr)) return hr;
    if (!FmScoopRoot(root, MAX_PATH) || FAILED(StringCchPrintfW(shims, MAX_PATH, L"%s\\shims", root))) return E_FAIL;
    r = RegOpenKeyExW(HKEY_LOCAL_MACHINE, ENV_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &k);
    if (r != ERROR_SUCCESS) goto fail;
    r = RegQueryValueExW(k, L"Path", NULL, &type, NULL, &cb);
    if (r == ERROR_FILE_NOT_FOUND) { cb = 0; type = REG_EXPAND_SZ; r = ERROR_SUCCESS; }
    if (r != ERROR_SUCCESS) goto fail;
    if (type != REG_SZ && type != REG_EXPAND_SZ) { r = ERROR_INVALID_DATA; goto fail; }
    old = (WCHAR *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb + 2 * sizeof(WCHAR));
    if (!old) { r = ERROR_OUTOFMEMORY; goto fail; }
    if (cb && (r = RegQueryValueExW(k, L"Path", NULL, &type, (BYTE *)old, &cb)) != ERROR_SUCCESS) goto fail;
    r = RegSetValueExW(k, L"SCOOP", 0, REG_SZ, (const BYTE *)root, (DWORD)((wcslen(root) + 1) * sizeof(WCHAR)));
    if (r != ERROR_SUCCESS) goto fail;
    if (!PathHas(old, shims))
    {
        cch = wcslen(shims) + wcslen(old) + 2;
        neu = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, cch * sizeof(WCHAR));
        if (!neu) { r = ERROR_OUTOFMEMORY; goto fail; }
        StringCchPrintfW(neu, cch, L"%s;%s", shims, old);
        r = RegSetValueExW(k, L"Path", 0, type, (const BYTE *)neu, (DWORD)((wcslen(neu) + 1) * sizeof(WCHAR)));
        if (r != ERROR_SUCCESS) goto fail;
    }
    hr = S_OK;
    goto out;
fail:
    LOGF(log, L"error: cannot set SCOOP and PATH for all users (error %ld)\n", r);
    FmSetLastMessage(L"Scoop is in %s, but SCOOP and PATH could not be set for all users (error %ld).", root, r);
    hr = HRESULT_FROM_WIN32(r);
out:
    if (neu) HeapFree(GetProcessHeap(), 0, neu);
    if (old) HeapFree(GetProcessHeap(), 0, old);
    if (k) RegCloseKey(k);
    return hr;
}
