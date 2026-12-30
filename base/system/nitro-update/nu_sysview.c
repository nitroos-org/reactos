/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The installed system as the planner sees it: file hashes below the system directory (never through a reparse
 *              point) and the boot-start drivers from the registry
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <ndk/ntndk.h>
#include "nu_win.h"

#define SVC_KEY_DEFAULT "SYSTEM\\CurrentControlSet\\Services"
#ifdef NU_TEST_HOOKS
#define SVC_KEY(v) ((v)->svckey)
#else
#define SVC_KEY(v) SVC_KEY_DEFAULT
#endif

struct nu_sysview
{
    WCHAR   sysdir[MAX_PATH];
    char    sysdir_lc[MAX_PATH];        /* ASCII lower case, forward slashes, no trailing slash; "" when not ASCII */
    nu_host host;
    int     loaded;
#ifdef NU_TEST_HOOKS
    char    svckey[260];                /* registry path of the Services key (HKLM); only the test library can point it elsewhere */
#endif
    int     failed;                     /* the boot driver list could not be read completely: every answer is "cannot decide" */
    char  **boot;
    size_t  nboot;
    int     mods_loaded;
    int     mods_failed;                /* the list of loaded kernel images could not be read: every answer is "cannot decide" */
    char  **mods;                       /* the files of the loaded kernel images, lower case, relative to the system directory */
    size_t  nmods;
};

#define NU_PATH_CAP 1024                /* "\\?\" + system directory (< MAX_PATH) + "\" + the longest destination (NU_MAX_DEST) */

static int to_wide_path(const nu_sysview *v, const char *dest, WCHAR *out, size_t cap)
{
    size_t dl = wcslen(v->sysdir) + 4, n = strlen(dest);
    if (dl + 1 + n + 1 > cap)
        return 0;
    wcscpy(out, L"\\\\?\\");
    wcscpy(out + 4, v->sysdir);
    out[dl++] = L'\\';
    for (size_t i = 0; i <= n; i++)
        out[dl + i] = dest[i] == '/' ? L'\\' : (WCHAR)(unsigned char)dest[i];
    return 1;
}

/* 0 ok (*exists set), 1 I/O failure, 2 a component below the system directory is a reparse point */
static int sv_file_hash(void *ctx, const char *dest, uint8_t out[32], int *exists)
{
    nu_sysview *v = ctx;
    WCHAR path[NU_PATH_CAP];
    size_t dl = wcslen(v->sysdir) + 4 + 1;
    HANDLE h;
    nu_sha256 sha;
    uint8_t buf[65536];
    DWORD got, attr;

    *exists = 0;
    if (!to_wide_path(v, dest, path, NU_PATH_CAP))
        return 1;
    /* every component, from the first below the system directory down to the file itself */
    for (WCHAR *p = path + dl; ; p++)
    {
        if (*p == L'\\' || *p == 0)
        {
            WCHAR save = *p;
            *p = 0;
            attr = GetFileAttributesW(path);
            *p = save;
            if (attr == INVALID_FILE_ATTRIBUTES)
            {
                DWORD e = GetLastError();
                if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
                    return 0;                               /* not installed */
                return 1;
            }
            if (attr & FILE_ATTRIBUTE_REPARSE_POINT)
                return 2;
            if (*p == 0)
                break;
        }
    }
    if (attr & FILE_ATTRIBUTE_DIRECTORY)
        return 2;                                           /* a directory where a file is to go */
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return 1;
    nu_sha256_init(&sha);
    for (;;)
    {
        if (!ReadFile(h, buf, sizeof(buf), &got, NULL))
        {
            CloseHandle(h);
            return 1;                                       /* a partial read is not a hash */
        }
        if (!got)
            break;
        nu_sha256_update(&sha, buf, got);
    }
    CloseHandle(h);
    nu_sha256_final(&sha, out);
    *exists = 1;
    return 0;
}

static int add_name(char ***list, size_t *n, const char *rel)
{
    char **nl = realloc(*list, (*n + 1) * sizeof(char *));
    if (!nl)
        return 0;
    *list = nl;
    nl[*n] = _strdup(rel);
    if (!nl[*n])
        return 0;
    (*n)++;
    return 1;
}

static int add_boot(nu_sysview *v, const char *rel)
{
    return add_name(&v->boot, &v->nboot, rel);
}

static char lc(char c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

/* Reads every service with Start 0 (boot) or 1 (system) and maps it to its image. Any failure to read the whole list sets v->failed:
 * the callers then refuse (a guessed or partial list would let a changed boot driver through). */
static void load_boot_drivers(nu_sysview *v)
{
    HKEY svc;
    DWORD i;
    LONG e;
    char name[256];

    v->loaded = 1;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, SVC_KEY(v), 0, KEY_READ, &svc) != ERROR_SUCCESS)
    {
        v->failed = 1;
        return;
    }
    for (i = 0; !v->failed; i++)
    {
        DWORD nl = sizeof(name), start = 99, sz = sizeof(start), type;
        HKEY k;
        char img[520], rel[600];
        size_t n;

        e = RegEnumKeyExA(svc, i, name, &nl, NULL, NULL, NULL, NULL);
        if (e == ERROR_NO_MORE_ITEMS)
            break;
        if (e != ERROR_SUCCESS)
        {
            v->failed = 1;                                  /* includes a name too long for the buffer */
            break;
        }
        if (RegOpenKeyExA(svc, name, 0, KEY_READ, &k) != ERROR_SUCCESS)
        {
            v->failed = 1;
            break;
        }
        e = RegQueryValueExA(k, "Start", NULL, &type, (LPBYTE)&start, &sz);
        if (e == ERROR_FILE_NOT_FOUND)
        {
            RegCloseKey(k);
            continue;                                       /* no Start value: never loaded */
        }
        if (e != ERROR_SUCCESS || type != REG_DWORD)
        {
            RegCloseKey(k);
            v->failed = 1;
            break;
        }
        if (start > 1)
        {
            RegCloseKey(k);
            continue;
        }
        sz = sizeof(img) - 1;
        e = RegQueryValueExA(k, "ImagePath", NULL, &type, (LPBYTE)img, &sz);
        if (e == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && sz > 1)
        {
            char *p = img;

            img[sz] = 0;
            for (n = 0; p[n]; n++)
            {
                p[n] = lc(p[n]);
                if (p[n] == '\\')
                    p[n] = '/';
            }
            if (!strncmp(p, "/?\?/", 4))
                p += 4;
            if (!strncmp(p, "/systemroot/", 12))
                p += 12;
            else if (!strncmp(p, "%systemroot%/", 13))
                p += 13;
            else if (!strncmp(p, "%windir%/", 9))
                p += 9;
            else if (v->sysdir_lc[0] && !strncmp(p, v->sysdir_lc, strlen(v->sysdir_lc)) && p[strlen(v->sysdir_lc)] == '/')
                p += strlen(v->sysdir_lc) + 1;
            /* Measured on Windows 10: a bare file name is opened as <system directory>\<name>; \SystemRoot\... and
             * System32\drivers\... forms open that path and then the same tail below SysWow64. Both are listed (and, for a bare name, the old guess
             * system32/drivers/<name> too: more names only ever refuse more). */
            if (!strchr(p, '/'))
            {
                strcpy(rel, "system32/drivers/");
                strcat(rel, p);
                if (!add_boot(v, rel))
                    v->failed = 1;
                strcpy(rel, p);                                         /* the file Windows opens */
            }
            else
            {
                strcpy(rel, p);
                if (!strncmp(p, "system32/", 9) && strlen(p) + 3 < sizeof(rel))
                {
                    char wow[1024];
                    strcpy(wow, "syswow64/");
                    strcat(wow, p + 9);
                    if (!add_boot(v, wow))
                        v->failed = 1;
                }
            }
        }
        else if (e == ERROR_FILE_NOT_FOUND)
        {
            size_t q;
            char wow[1024];

            /* no ImagePath: Windows opens System32\Drivers\<name>.SYS and then the SysWow64 file of the same tail (measured, see above) */
            strcpy(rel, "system32/drivers/");
            n = strlen(rel);
            for (q = 0; name[q] && n < sizeof(rel) - 5; q++)
                rel[n++] = lc(name[q]);
            rel[n] = 0;
            strcat(rel, ".sys");
            strcpy(wow, "syswow64/");
            strcat(wow, rel + 9);
            if (!add_boot(v, wow))
                v->failed = 1;
        }
        else
        {
            RegCloseKey(k);                                 /* too long (ERROR_MORE_DATA), wrong type, empty or unreadable */
            v->failed = 1;
            break;
        }
        RegCloseKey(k);
        if (!add_boot(v, rel))
            v->failed = 1;
    }
    RegCloseKey(svc);
}

/* One loaded kernel image: the file it was loaded from when its path leads into the system directory, otherwise both places a driver or a
 * library of that name can be (more names only ever refuse more). */
static int add_module(nu_sysview *v, const RTL_PROCESS_MODULE_INFORMATION *m)
{
    char path[sizeof(m->FullPathName) + 1], rel[sizeof(m->FullPathName) + 32];
    char *p = path, *base;
    size_t n;

    for (n = 0; n < sizeof(m->FullPathName) && m->FullPathName[n]; n++)
        path[n] = m->FullPathName[n] == '\\' ? '/' : lc(m->FullPathName[n]);
    path[n] = 0;
    base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (!*base)
        return 0;
    if (!strncmp(p, "/?\?/", 4))
        p += 4;
    if (!strncmp(p, "/systemroot/", 12))
        return add_name(&v->mods, &v->nmods, p + 12);
    if (v->sysdir_lc[0] && !strncmp(p, v->sysdir_lc, strlen(v->sysdir_lc)) && p[strlen(v->sysdir_lc)] == '/')
        return add_name(&v->mods, &v->nmods, p + strlen(v->sysdir_lc) + 1);
    strcpy(rel, "system32/drivers/");
    strcat(rel, base);
    if (!add_name(&v->mods, &v->nmods, rel))
        return 0;
    strcpy(rel, "system32/");
    strcat(rel, base);
    return add_name(&v->mods, &v->nmods, rel);
}

/* The kernel images that are loaded now (one query). It covers what no registry entry says: a library only another driver imports, the file
 * system driver the boot loader chose, a driver this machine alone loads. It cannot see an image that is not loaded at this moment; those the
 * next boot loads before the update step are the boot and system start services, read above. */
static void load_modules(nu_sysview *v)
{
    RTL_PROCESS_MODULES *info = NULL;
    ULONG size = 64 * 1024, need = 0, i;
    NTSTATUS st = (NTSTATUS)0xC0000004L; /* STATUS_INFO_LENGTH_MISMATCH */
    int tries;

    v->mods_loaded = 1;
    for (tries = 0; tries < 8 && st == (NTSTATUS)0xC0000004L; tries++)
    {
        free(info);
        info = malloc(size);
        if (!info)
            break;
        st = NtQuerySystemInformation(SystemModuleInformation, info, size, &need);
        size = (need > size ? need : size) + 16 * 1024;
    }
    if (!info || st < 0 || !info->NumberOfModules)
        v->mods_failed = 1;
    else
    {
        for (i = 0; !v->mods_failed && i < info->NumberOfModules; i++)
            if (!add_module(v, &info->Modules[i]))
                v->mods_failed = 1;
    }
    free(info);
}

static void free_names(char ***list, size_t *n)
{
    for (size_t i = 0; i < *n; i++)
        free((*list)[i]);
    free(*list);
    *list = NULL;
    *n = 0;
}

void nu_sysview_refresh(nu_sysview *v)
{
    if (!v)
        return;
    free_names(&v->mods, &v->nmods);
    v->mods_loaded = v->mods_failed = 0;
}

static int sv_is_boot(void *ctx, const char *dest)
{
    nu_sysview *v = ctx;
    char lcd[420];
    size_t n = strlen(dest);

    if (n >= sizeof(lcd))
        return 1;
    if (!v->loaded)
        load_boot_drivers(v);
    if (!v->mods_loaded)
        load_modules(v);
    if (v->failed || v->mods_failed)
        return 2;
    for (size_t i = 0; i <= n; i++)
        lcd[i] = lc(dest[i]);
    for (size_t i = 0; i < v->nboot; i++)
        if (!strcmp(v->boot[i], lcd))
            return 1;
    for (size_t i = 0; i < v->nmods; i++)
        if (!strcmp(v->mods[i], lcd))
            return 1;
    return 0;
}

/* HKLM\SOFTWARE\ReactOS\Nitro\Components\<id>, Installed = 0: Setup or featmgr left the component out. No record, or one that
 * cannot be read: installed. Only administrators write there, and the answer only keeps an ABSENT file absent. */
static int sv_is_left_out(void *ctx, const char *dest)
{
    (void)ctx;
    for (size_t i = 0; nu_component_id(i); i++)
    {
        char key[128];
        DWORD v = 1, cb = sizeof(v), type = 0;
        HKEY k;

        if (!nu_component_has(i, dest))
            continue;
        _snprintf(key, sizeof(key) - 1, "SOFTWARE\\ReactOS\\Nitro\\Components\\%s", nu_component_id(i));
        key[sizeof(key) - 1] = 0;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, key, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS)
            continue;
        if (RegQueryValueExA(k, "Installed", NULL, &type, (BYTE *)&v, &cb) != ERROR_SUCCESS || type != REG_DWORD)
            v = 1;
        RegCloseKey(k);
        if (!v)
            return (int)i + 1;                              /* one component that holds the file and is left out is enough */
    }
    return 0;
}

nu_sysview *nu_sysview_open(const WCHAR *system_dir)
{
    nu_sysview *v = calloc(1, sizeof(*v));
    size_t n;

    if (!v)
        return NULL;
    if (system_dir)
        wcsncpy(v->sysdir, system_dir, MAX_PATH - 1);
    else if (!GetSystemWindowsDirectoryW(v->sysdir, MAX_PATH))
    {
        free(v);
        return NULL;
    }
    n = wcslen(v->sysdir);
    while (n > 3 && v->sysdir[n - 1] == L'\\')
        v->sysdir[--n] = 0;
    for (size_t i = 0; i < n; i++)
    {
        if (v->sysdir[i] > 126)
        {
            v->sysdir_lc[0] = 0;
            break;
        }
        v->sysdir_lc[i] = v->sysdir[i] == L'\\' ? '/' : lc((char)v->sysdir[i]);
        v->sysdir_lc[i + 1] = 0;
    }
#ifdef NU_TEST_HOOKS
    strcpy(v->svckey, SVC_KEY_DEFAULT);
#endif
    v->host.file_hash = sv_file_hash;
    v->host.is_boot_critical = sv_is_boot;
    v->host.is_left_out = sv_is_left_out;
    v->host.ctx = v;
    return v;
}

void nu_sysview_close(nu_sysview *v)
{
    if (!v)
        return;
    free_names(&v->boot, &v->nboot);
    free_names(&v->mods, &v->nmods);
    free(v);
}

const nu_host *nu_sysview_host(nu_sysview *v)
{
    return &v->host;
}

size_t nu_sysview_boot_list(nu_sysview *v, const char *const **list)
{
    if (!v->loaded)
        load_boot_drivers(v);
    if (v->failed)
    {
        *list = NULL;
        return (size_t)-1;                                  /* the list could not be read completely */
    }
    *list = (const char *const *)v->boot;
    return v->nboot;
}

#ifdef NU_TEST_HOOKS
/* TEST HOOK: reads the service list from another HKLM key. Compiled only into nitroupd_win32_test (NU_TEST_HOOKS), never into the
 * library the update program links. */
void nu_sysview_test_services_key(nu_sysview *v, const char *hklm_subkey)
{
    strncpy(v->svckey, hklm_subkey, sizeof(v->svckey) - 1);
    v->svckey[sizeof(v->svckey) - 1] = 0;
}
#endif
