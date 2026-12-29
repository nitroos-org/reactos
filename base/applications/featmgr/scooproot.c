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
 * A folder that fails is left as it is: nothing in it is run, changed or deleted.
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
    BYTE   admins[SR_MAX_ADMINS][SECURITY_MAX_SID_SIZE];
    DWORD  nAdmins;
    DWORD  items;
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

/* Always FALSE, so that a check can "return Refuse(...)". */
static BOOL Refuse(SR_CHECK *c, LPCWSTR path, LPCWSTR why, PSID sid)
{
    WCHAR who[520], shown[400], full[1024];

    who[0] = L'\0';
    if (sid) SidName(sid, who, ARRAYSIZE(who));
    if (!wcsncmp(path, L"\\\\?\\", 4)) path += 4;
    StringCchCopyNW(shown, ARRAYSIZE(shown), path, ARRAYSIZE(shown) - 1);     /* a cut-off name is still useful */
    StringCchPrintfW(full, ARRAYSIZE(full), L"%s %s%s%s", shown, why, sid ? L" " : L"", who);
    LOGF(c->log, L"error: the Scoop folder is not used: %s. Nothing in it was run or changed.\n", full);
    FmSetLastMessage(L"The Scoop folder is not used: %s. Nothing in it was run or changed. Scoop runs programs with "
                     L"administrator rights, so only administrators may be able to change its folder. Move the folder "
                     L"away (and remove its shims folder from PATH if it is there), then install Scoop again.", full);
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
        return Refuse(c, path, L"has permissions that cannot be read", NULL);
    if (!owner || !IsValidSid(owner))
        Refuse(c, path, L"has no owner", NULL);
    else if (strictOwner ? !IsSystemOrAdminsSid(owner) : !IsTrustedSid(c, owner))
        Refuse(c, path, strictOwner ? L"is not owned by Administrators or SYSTEM, its owner is" : L"is owned by", owner);
    else if (!dacl)
        Refuse(c, path, L"has no access control list", NULL);
    else
    {
        ok = TRUE;
        for (i = 0; ok && i < dacl->AceCount; i++)
        {
            ACCESS_ALLOWED_ACE *ace;
            DWORD mask;
            PSID sid;

            if (!GetAce(dacl, i, (void **)&ace)) { ok = Refuse(c, path, L"has permissions that cannot be read", NULL); break; }
            if (ace->Header.AceType == ACCESS_DENIED_ACE_TYPE || ace->Header.AceType == 6 /* denied object */
                || ace->Header.AceType == 10 /* denied callback */ || ace->Header.AceType == 12)
                continue;
            if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) { ok = Refuse(c, path, L"has a kind of permission entry that is not understood", NULL); break; }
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
            if (!IsTrustedSid(c, sid)) ok = Refuse(c, path, L"can be changed by", sid);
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

/* A junction or symbolic link is accepted only when its target is the root or lies inside it: what it leads to is
 * then checked as part of the root. */
static BOOL CheckLink(SR_CHECK *c, HANDLE h)
{
    BYTE *buf;
    SR_REPARSE *r;
    DWORD got = 0, skip = 0;
    const WCHAR *t, *root = c->path + 4;
    size_t n, rl = c->rootLen - 4, i;
    BOOL ok = FALSE;

    buf = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
    if (!buf) return Refuse(c, c->path, L"cannot be checked (out of memory)", NULL);
    r = (SR_REPARSE *)buf;
    if (!DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, NULL, 0, buf, MAXIMUM_REPARSE_DATA_BUFFER_SIZE, &got, NULL))
        goto out;
    if (r->Tag == IO_REPARSE_TAG_SYMLINK)
    {
        if (*(const DWORD *)r->Data & 1) goto out;              /* relative */
        skip = sizeof(DWORD);
    }
    else if (r->Tag != IO_REPARSE_TAG_MOUNT_POINT)
        goto out;
    if (FIELD_OFFSET(SR_REPARSE, Data) + skip + r->SubstituteOffset + r->SubstituteLength > got) goto out;
    t = (const WCHAR *)(r->Data + skip + r->SubstituteOffset);
    n = r->SubstituteLength / sizeof(WCHAR);
    if (n < 4 || wcsncmp(t, L"\\??\\", 4)) goto out;
    t += 4; n -= 4;
    while (n && t[n - 1] == L'\\') n--;
    if (n < rl || _wcsnicmp(t, root, rl) || (n > rl && t[rl] != L'\\')) goto out;
    for (i = rl; i < n; i++)
    {
        if (t[i] == L'/') goto out;
        if (t[i] == L'\\' && i + 1 < n && t[i + 1] == L'.'
            && (i + 2 == n || t[i + 2] == L'\\' || (t[i + 2] == L'.' && (i + 3 == n || t[i + 3] == L'\\'))))
            goto out;
    }
    ok = TRUE;
out:
    HeapFree(GetProcessHeap(), 0, buf);
    return ok ? TRUE : Refuse(c, c->path, L"is a link that leads out of the Scoop folder", NULL);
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
        return Refuse(c, c->path, L"cannot be opened", NULL);
    }
    if (!GetFileInformationByHandle(h, &bi))
    {
        CloseHandle(h);
        return Refuse(c, c->path, L"cannot be read", NULL);
    }
    isDir = (bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    ok = CheckSecurity(c, h, c->path, isDir, SR_WRITE_RIGHTS, TRUE, depth == 0);
    c->items++;
    if (ok && (bi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        if (depth == 0) ok = Refuse(c, c->path, L"is a link, not a folder", NULL);
        else ok = CheckLink(c, h);
        CloseHandle(h);
        return ok;
    }
    CloseHandle(h);
    if (!ok) return FALSE;
    if (depth == 0 && !isDir) return Refuse(c, c->path, L"is a file, not a folder", NULL);
    if (!isDir) return TRUE;
    if (depth >= SR_MAX_DEPTH || len + 3 >= SR_PATH_CCH) return Refuse(c, c->path, L"is nested too deeply to check", NULL);

    StringCchCopyW(c->path + len, SR_PATH_CCH - len, L"\\*");
    find = FindFirstFileW(c->path, &fd);
    c->path[len] = L'\0';
    if (find == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? TRUE : Refuse(c, c->path, L"cannot be listed", NULL);
    do
    {
        size_t nl;
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        nl = wcslen(fd.cFileName);
        if (len + 1 + nl >= SR_PATH_CCH) { ok = Refuse(c, c->path, L"holds a name that is too long to check", NULL); break; }
        c->path[len] = L'\\';
        memcpy(c->path + len + 1, fd.cFileName, (nl + 1) * sizeof(WCHAR));
        ok = CheckTree(c, len + 1 + nl, depth + 1);
        c->path[len] = L'\0';
    } while (ok && FindNextFileW(find, &fd));
    if (ok && GetLastError() != ERROR_NO_MORE_FILES) ok = Refuse(c, c->path, L"cannot be listed", NULL);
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
        if (h == INVALID_HANDLE_VALUE) return Refuse(c, p, L"cannot be opened", NULL);
        if (!GetFileInformationByHandle(h, &bi) || !(bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            || (!drive && (bi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)))
            ok = Refuse(c, p, L"is not a plain folder", NULL);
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
        return Refuse(c, root, L"cannot be created (no security descriptor)", NULL);
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;
    /* a folder that somebody made in the meantime is not taken over: the check below judges whatever is there */
    ok = CreateDirectoryW(root, &sa) || GetLastError() == ERROR_ALREADY_EXISTS;
    LocalFree(sd);
    return ok ? TRUE : Refuse(c, root, L"cannot be created", NULL);
}

/* create: make the root when it is not there. Otherwise a missing root is an error (nothing may be run from a path
 * that anybody could still create). */
static HRESULT CheckRoot(BOOL create, FILE *log)
{
    WCHAR root[MAX_PATH], full[MAX_PATH], vol[4];
    SR_CHECK *c;
    DWORD flags = 0, at, n;
    HRESULT hr = HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);

#if DBG
    /* test hook: with a stand-in for Scoop nothing is run out of the root, which is a throwaway test folder */
    if (FmTestEnv(L"FEATMGR_SCOOP_RUNNER", full, MAX_PATH)) return S_OK;
#endif
    c = (SR_CHECK *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (!c) return E_OUTOFMEMORY;
    c->log = log;
    c->path = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, SR_PATH_CCH * sizeof(WCHAR));
    if (!c->path) { hr = E_OUTOFMEMORY; goto out; }
    if (!FmScoopRoot(root, MAX_PATH)) goto out;
    n = (DWORD)wcslen(root);
    while (n > 3 && root[n - 1] == L'\\') root[--n] = L'\0';
    if (n < 4 || root[1] != L':' || root[2] != L'\\' || wcschr(root, L'/')
        || !GetFullPathNameW(root, MAX_PATH, full, NULL) || _wcsicmp(full, root))
    {
        Refuse(c, root, L"is not a full path of a folder on a local drive", NULL);
        goto out;
    }
    vol[0] = root[0]; vol[1] = L':'; vol[2] = L'\\'; vol[3] = L'\0';
    if (GetDriveTypeW(vol) == DRIVE_REMOTE
        || !GetVolumeInformationW(vol, NULL, 0, NULL, NULL, &flags, NULL, 0) || !(flags & FILE_PERSISTENT_ACLS))
    {
        Refuse(c, root, L"is on a drive that cannot restrict who changes files (NTFS is needed)", NULL);
        goto out;
    }
    LoadAdmins(c);
    if (!CheckParents(c, root)) goto out;
    at = GetFileAttributesW(root);
    if (at == INVALID_FILE_ATTRIBUTES)
    {
        DWORD e = GetLastError();
        if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) { Refuse(c, root, L"cannot be read", NULL); goto out; }
        if (!create)
        {
            LOGF(log, L"error: Scoop is not installed: %s does not exist\n", root);
            FmSetLastMessage(L"Scoop is not installed: %s does not exist. Install the 'scoop' feature first.", root);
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

#if DBG
    if (FmTestEnv(L"FEATMGR_SCOOP_RUNNER", shims, MAX_PATH)) return S_OK;
#endif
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
