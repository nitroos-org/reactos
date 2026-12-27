/*
 * PROJECT:     ReactOS test tools
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test driver for the update engine library: verifies the metadata of a mirror list against a root file,
 *              plans the delta against the installed system and downloads the needed blobs into a cache. It applies nothing.
 *
 *   nitroupdate_tool check ROOT.json STATE.json CHANNEL NOW|- CACHEDIR MIRROR_URL...
 *
 * TEST TOOL: it takes the trust root from its command line, which an installed engine never does; it is installed with the
 * rostests only. Output: one result line "RESULT OK ..." or "RESULT FAIL:<CODE>", then log lines.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include "nu_win.h"
#include "nu_fs_win32.h"

static uint8_t *slurp(const char *path, size_t *len)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD n, got = 0;
    uint8_t *b;

    if (h == INVALID_HANDLE_VALUE)
        return NULL;
    n = GetFileSize(h, NULL);
    b = malloc(n ? n : 1);
    if (!b || !ReadFile(h, b, n, &got, NULL) || got != n)
    {
        free(b);
        CloseHandle(h);
        return NULL;
    }
    CloseHandle(h);
    *len = n;
    return b;
}

/* the test key ids (public material) listed in nitro-update-test-key-ids.txt next to the exe or in its testdata directory; a root that carries
 * allow_insecure_transport is honoured only if every key in it is on this list */
#define MAX_TEST_IDS 64
static char g_ids[MAX_TEST_IDS][17];
static const char *g_idp[MAX_TEST_IDS];

static size_t load_test_ids(void)
{
    static const char *const sub[] = { "", "testdata\\", NULL };
    char dir[MAX_PATH], path[MAX_PATH + 64];
    size_t n = 0, len;
    char *slash;

    if (!GetModuleFileNameA(NULL, dir, MAX_PATH))
        return 0;
    slash = strrchr(dir, '\\');
    if (!slash)
        return 0;
    slash[1] = 0;
    for (int k = 0; sub[k]; k++)
    {
        uint8_t *b;
        size_t i = 0;

        sprintf(path, "%s%snitro-update-test-key-ids.txt", dir, sub[k]);
        b = slurp(path, &len);
        if (!b)
            continue;
        while (i < len && n < MAX_TEST_IDS)
        {
            size_t e = i;
            while (e < len && b[e] != '\n' && b[e] != '\r')
                e++;
            if (e - i == 16 && b[i] != '#')
            {
                memcpy(g_ids[n], b + i, 16);
                g_ids[n][16] = 0;
                g_idp[n] = g_ids[n];
                n++;
            }
            i = e + 1;
        }
        free(b);
        return n;
    }
    return 0;
}

static int64_t now_epoch(void)
{
    FILETIME ft;
    ULARGE_INTEGER u;
    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (int64_t)(u.QuadPart / 10000000ULL) - 11644473600LL;
}

int main(int argc, char **argv)
{
    size_t rl = 0, sl = 0, used = 0;
    uint8_t *root, *stb;
    nu_state st;
    nu_verified ver;
    nu_net *net;
    nu_plan plan;
    nu_sysview *sv;
    WCHAR cache[MAX_PATH];
    char log[4096];
    int64_t now;
    int rc;
    const char *offender = NULL;

    if ((argc == 2 || argc == 3) && !strcmp(argv[1], "bootlist"))
    {
        const char *const *list;
        nu_sysview *v = nu_sysview_open(NULL);
        size_t n;

        if (argc == 3)
            nu_sysview_test_services_key(v, argv[2]);
        n = nu_sysview_boot_list(v, &list);
        if (n == (size_t)-1)
        {
            printf("RESULT FAIL:BOOT_LIST\n");
            return 1;
        }
        for (size_t i = 0; i < n; i++)
            printf("%s\n", list[i]);
        printf("%u boot-start images\n", (unsigned)n);
        nu_sysview_close(v);
        return 0;
    }
    if (argc < 8 || strcmp(argv[1], "check"))
    {
        fprintf(stderr, "usage: %s bootlist [HKLM_SUBKEY] | check ROOT.json STATE.json CHANNEL NOW|- CACHEDIR MIRROR_URL...\n", argv[0]);
        return 2;
    }
    root = slurp(argv[2], &rl);
    stb = slurp(argv[3], &sl);
    if (!root || !stb || nu_state_parse(stb, sl, &st))
    {
        printf("RESULT FAIL:BAD_JSON (root or state file)\n");
        return 1;
    }
    if (strcmp(argv[5], "-"))
    {
        if (!nu_parse_ts(argv[5], &now))
        {
            printf("RESULT FAIL:BAD_JSON (now)\n");
            return 1;
        }
    }
    else
        now = now_epoch();
    MultiByteToWideChar(CP_ACP, 0, argv[6], -1, cache, MAX_PATH);

    /* plain http only if the pinned root says so (test roots); the mirror list comes from the command line (test tool) */
    {
        size_t nids = load_test_ids();
        int http = nu_root_allows_http(root, rl, g_idp, nids);

        if (http)
            printf("NOTICE: this root allows plain http transport (test root)\n");
        net = nu_net_new((const char *const *)&argv[7], (size_t)(argc - 7), http, 8000);
    }
    if (!net)
    {
        printf("RESULT FAIL:NOMEM\n");
        return 1;
    }
    log[0] = 0;
    rc = nu_net_check(net, root, rl, &st, argv[4], now, &ver, &used, log, sizeof(log));
    if (rc)
    {
        printf("RESULT FAIL:%s\n%s", nu_code_name(rc), log);
        return 1;
    }
    sv = nu_sysview_open(NULL);
    /* this tool plans from the files on the disk and the boot list only, with no installed record: the update program's plan can differ for config files */
    printf("NOTICE: planned without the installed record (a config file that differs is listed as kept)\n");
    rc = nu_plan_delta(ver.release, nu_sysview_host(sv), &plan, &offender);
    if (rc)
    {
        printf("RESULT FAIL:%s %s\n%s", nu_code_name(rc), offender ? offender : "", log);
        return 1;
    }
    {
        /* the cache is a directory of the file system backend (rooted at the directory given on the command line) */
        nu_w32fs *cw = NULL;
        nu_fs *cf = NULL;

        CreateDirectoryW(cache, NULL);
        rc = nu_fs_win32_open(cache, &cw, &cf);
        if (rc)
            printf("NOTICE: the cache directory cannot be opened by the file system backend (%s)\n", nu_code_name(rc));
        for (size_t i = 0; i < plan.nchange && !rc; i++)
            rc = nu_cache_fetch_blob(net, plan.change[i], cf, "", log, sizeof(log));
        if (cw)
            nu_fs_win32_close(cw);
    }
    if (rc)
        printf("RESULT FAIL:%s\n%s", nu_code_name(rc), log);
    else
        printf("RESULT OK release=%lld channel_seq=%lld root=%lld mirror=%u files=%u changed=%u same=%u\n%s", (long long)ver.release->seq,
               (long long)ver.channel_seq, (long long)ver.root_version, (unsigned)used, (unsigned)ver.release->nfiles, (unsigned)plan.nchange,
               (unsigned)plan.nsame, log);
    nu_plan_free(&plan);
    nu_sysview_close(sv);
    nu_verified_free(&ver);
    nu_net_free(net);
    return rc != 0;
}
