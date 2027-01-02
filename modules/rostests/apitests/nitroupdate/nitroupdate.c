/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the update engine verification core: SHA-256, strict JSON, time stamps, path and URL rules,
 *              and the signed test vectors (root chain, channel, release, blobs, delta planning)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * TEST MATERIAL: testdata\nitro-update-test-vectors.nuv holds metadata signed with THROWAWAY test keys made for these tests (the
 * private halves are not in this repository; testdata\nitro-update-test-key-ids.txt names every key id in it). No image root may contain them.
 */

#include <apitest.h>
#include <zlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>

#include "nu_core.h"
#include "nu_vecrun.h"

#define NUT_CHECK(cond, ...) ok(cond, __VA_ARGS__)
#include "nu_txn_tests.h"

static void sha_hex(const void *data, size_t n, char out[65])
{
    uint8_t d[32];
    nu_sha256_buf(data, n, d);
    nu_hex(d, 32, out);
}

static void test_sha256(void)
{
    char h[65];
    nu_sha256 c;
    uint8_t d[32], block[1000];
    int i;

    sha_hex("", 0, h);
    ok(!strcmp(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), "empty: %s\n", h);
    sha_hex("abc", 3, h);
    ok(!strcmp(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "abc: %s\n", h);
    sha_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, h);
    ok(!strcmp(h, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "448 bit: %s\n", h);
    memset(block, 'a', sizeof(block));
    nu_sha256_init(&c);
    for (i = 0; i < 1000; i++)
        nu_sha256_update(&c, block, sizeof(block));
    nu_sha256_final(&c, d);
    nu_hex(d, 32, h);
    ok(!strcmp(h, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"), "million a: %s\n", h);
}

static void test_base64_and_hex(void)
{
    uint8_t out[16];
    size_t n = 0;

    ok(nu_b64_decode("AAAA", 4, out, sizeof(out), &n) && n == 3, "AAAA\n");
    ok(nu_b64_decode("AAA=", 4, out, sizeof(out), &n) && n == 2, "AAA=\n");
    ok(nu_b64_decode("AA==", 4, out, sizeof(out), &n) && n == 1, "AA==\n");
    ok(nu_b64_decode("TWFu", 4, out, sizeof(out), &n) && n == 3 && !memcmp(out, "Man", 3), "Man\n");
    ok(!nu_b64_decode("AB==", 4, out, sizeof(out), &n), "non canonical trailing bits accepted\n");
    ok(!nu_b64_decode("AA=A", 4, out, sizeof(out), &n), "data after padding accepted\n");
    ok(!nu_b64_decode("A===", 4, out, sizeof(out), &n), "three pad accepted\n");
    ok(!nu_b64_decode("AAA", 3, out, sizeof(out), &n), "short accepted\n");
    ok(!nu_b64_decode("AA AA", 5, out, sizeof(out), &n), "space accepted\n");
    ok(!nu_b64_decode("AAAA", 4, out, 2, &n), "overflow of the output accepted\n");
    ok(nu_unhex("00ff10", out, 3) && out[1] == 0xFF, "hex\n");
    ok(!nu_unhex("00FF10", out, 3), "upper case hex accepted\n");
    ok(!nu_unhex("00ff1", out, 3), "short hex accepted\n");
}

static void test_timestamps(void)
{
    int64_t e = -1;

    ok(nu_parse_ts("1970-01-01T00:00:00Z", &e) && e == 0, "epoch\n");
    ok(nu_parse_ts("2026-11-12T12:00:00Z", &e) && e == 1794484800, "2026-11-12: %lld\n", (long long)e);
    ok(nu_parse_ts("2028-02-29T00:00:00Z", &e) && e == 1835395200, "leap day\n");
    ok(nu_parse_ts("2038-01-19T03:14:08Z", &e) && e == 2147483648LL, "after 2^31\n");
    ok(nu_parse_ts("2100-03-01T00:00:00Z", &e) && e == 4107542400LL, "2100 is not a leap year\n");
    ok(!nu_parse_ts("2027-02-29T00:00:00Z", &e), "29 Feb 2027 accepted\n");
    ok(!nu_parse_ts("2100-02-29T00:00:00Z", &e), "29 Feb 2100 accepted\n");
    ok(!nu_parse_ts("2026-13-01T00:00:00Z", &e), "month 13 accepted\n");
    ok(!nu_parse_ts("2026-00-10T00:00:00Z", &e), "month 0 accepted\n");
    ok(!nu_parse_ts("2026-11-12T24:00:00Z", &e), "hour 24 accepted\n");
    ok(!nu_parse_ts("2026-11-12T12:60:00Z", &e), "minute 60 accepted\n");
    ok(!nu_parse_ts("2026-11-12T12:00:60Z", &e), "second 60 accepted\n");
    ok(!nu_parse_ts("2026-11-12 12:00:00Z", &e), "space instead of T accepted\n");
    ok(!nu_parse_ts("2026-11-12T12:00:00", &e), "no Z accepted\n");
    ok(!nu_parse_ts("2026-11-12T12:00:00+01:00", &e), "offset accepted\n");
    ok(!nu_parse_ts("2026-11-12T12:00:0aZ", &e), "letter accepted\n");
    ok(!nu_parse_ts("1969-12-31T23:59:59Z", &e), "before 1970 accepted\n");
}

static int json_ok(const char *s)
{
    nu_json_doc *d = NULL;
    int rc = nu_json_parse((const uint8_t *)s, strlen(s), &d);
    nu_json_free(d);
    return rc == NU_OK;
}

static void test_json(void)
{
    static const char *const good[] =
    {
        "{}", "[]", " \t\r\n{ \"a\" : 1 , \"b\" : [ true , false , null , \"x\\u00e9\\ud83d\\ude00\\n\\/\" ] } ", "0", "-0",
        "-9223372036854775808", "9223372036854775807", "\"\\\\\\\"\"", "{\"a\":{\"a\":1},\"b\":{\"a\":2}}", "\"\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80\"",
    };
    static const char *const bad[] =
    {
        "", " ", "{", "[", "]", "{\"a\":1,\"a\":2}", "[1,]", "{\"a\":1,}", "{\"a\" 1}", "{a:1}", "{\"a\":01}", "-", "+1", "1.5", "1e3", "1E3",
        "9223372036854775808", "-9223372036854775809", "18446744073709551616", "\"\\ud800\"", "\"\\udc00\"", "\"\\ud800\\u0041\"",
        "\"\\u0000\"", "\"\\x41\"", "\"abc", "\"\x01\"", "\"\n\"", "nul", "True", "[1] x", "{} {}", "'a'", "\xef\xbb\xbf{}",
        "\"\xc0\x80\"", "\"\xed\xa0\x80\"", "\"\xf4\x90\x80\x80\"", "\"\xe2\x82\"", "\"\x80\"", "[1 2]", "[,1]", "{\"a\":}", "/* c */ {}",
    };
    static const char doc[] = "{\"s\":\"a\\u00e9b\",\"n\":-5,\"b\":true,\"l\":[1,2,3]}";
    char deep[64];
    size_t i;
    nu_json_doc *d = NULL;
    const nu_jv *r;

    for (i = 0; i < sizeof(good) / sizeof(good[0]); i++)
        ok(json_ok(good[i]), "rejected a valid document: %s\n", good[i]);
    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        ok(!json_ok(bad[i]), "accepted an invalid document: %s\n", bad[i]);

    memset(deep, '[', 24);
    memset(deep + 24, ']', 24);
    deep[48] = 0;
    ok(json_ok(deep), "depth 24 rejected\n");
    memset(deep, '[', 25);
    memset(deep + 25, ']', 25);
    deep[50] = 0;
    ok(!json_ok(deep), "depth 25 accepted\n");

    ok(nu_json_parse((const uint8_t *)doc, strlen(doc), &d) == NU_OK, "parse\n");
    if (d)
    {
        r = nu_json_root(d);
        ok(nu_jget(r, "s") && !strcmp(nu_jstr(nu_jget(r, "s")), "a\xc3\xa9" "b"), "string decode\n");
        ok(nu_jget(r, "n") && nu_jget(r, "n")->num == -5, "int\n");
        ok(nu_jget(r, "b") && nu_jget(r, "b")->type == NU_J_BOOL && nu_jget(r, "b")->num == 1, "bool\n");
        ok(nu_jget(r, "l") && nu_jget(r, "l")->count == 3 && nu_jget(r, "l")->items[2].num == 3, "array\n");
        ok(!nu_jget(r, "zz"), "absent key\n");
        nu_json_free(d);
    }
}

static void test_dest_and_url(void)
{
    static const char *const good[] =
    {
        "system32/user32.dll", "SysWOW64/a b.dll", "Fonts/x-1.ttf", "a", "winsxs/x86_microsoft.windows.common-controls_6595b64144ccf1df_6.0.0.0_none_deadbeef/comctl32.dll",
        "inf/a(1).inf", "system32/drivers/x.sys", "Featmgr/Catalog/a+b,c=d@e~x.ini", "system32/console.txt", "system32/nulled.dll",
        "system32/nitrox/a.dll", "system32/nitro2.dll", "a/nitro/x.dll", "syswow64x/nitro/a", "x.nitro-newer/y", "system32/x/nitro/root.json",
    };
    static const char *const bad[] =
    {
        "", "/a", "a/", "a//b", "./a", "a/./b", "../a", "a/../b", "a/..", "C:/a", "a:b", "a\\b", "a/b:s", "a*", "a?", "a<b", "a|b", "a\"b", "a/CON", "a/con.txt",
        "NUL.x", "a/aux", "a/PRN.dll", "COM1", "lpt9.x", "a/b.", "a/b ", "a/ b", "a.nitro-new", "a/B.NITRO-NEW", "a/PROGRA~1", "a/x~2.dll", "a/\xc3\xa9", "a/\t", "a$b", "a%41", "a/%2e%2e",
        "a/con .txt", "nul  .x", "a/PRN .", "a/aux  ", "Sysnative/x.dll", "sysnative/nitro/root.json", "x.nitro-new/y", "a/B.Nitro-New/c.dll",
        "system32/nitro", "system32/nitro/root.json", "System32/NITRO/Root.json", "SYSTEM32/Nitro/state.json", "syswow64/nitro/x", "system32/nitro/updates/a/b",
        "system32/NITRO~1/root.json",
    };
    static const char *const https_ok[] = { "https://mirror.example/updates/v1/", "https://10.0.0.1:8443/u", "http://10.0.2.2:18900/updates/v1/" };
    static const char *const never[] =
    {
        "ftp://x/", "file:///c:/x", "//x/y", "https:///x", "https://", "https://:80/", "https://user@host/", "https://user:pw@host/", "https://a b/", "https://a\\b/",
        "HTTPS://x/", "javascript:1", "https://x/\"", "",
    };
    char longd[500];
    size_t i;

    for (i = 0; i < sizeof(good) / sizeof(good[0]); i++)
        ok(nu_dest_check(good[i]) == NU_OK, "rejected a good destination: %s\n", good[i]);
    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        ok(nu_dest_check(bad[i]) == NU_E_BAD_DEST, "accepted a bad destination: %s\n", bad[i]);
    memset(longd, 'a', 300);
    longd[300] = 0;
    ok(nu_dest_check(longd) == NU_E_BAD_DEST, "a 300 character component accepted\n");
    memset(longd, 'a', 5);
    for (i = 5; i < 450; i += 6)
        memcpy(longd + i, "/aaaaa", 6);
    longd[450 - (450 - 5) % 6] = 0;
    ok(nu_dest_check(longd) == NU_E_BAD_DEST, "a path over 400 characters accepted\n");

    memset(longd, 'a', 400);
    longd[400] = 0;
    for (i = 0; i < 400; i += 50)
        longd[i] = '/';
    longd[0] = 'a';
    ok(nu_dest_check(longd) == NU_OK, "a 400 character path refused\n");
    longd[400] = 'a';
    longd[401] = 0;
    ok(nu_dest_check(longd) == NU_E_BAD_DEST, "a 401 character path accepted\n");

    ok(nu_url_check(https_ok[0], 0) == NU_OK && nu_url_check(https_ok[1], 0) == NU_OK, "https refused\n");
    ok(nu_url_check(https_ok[2], 0) == NU_E_INSECURE_URL, "plain http accepted without the root's permission\n");
    ok(nu_url_check(https_ok[2], 1) == NU_OK, "plain http refused although the root allows it\n");
    for (i = 0; i < sizeof(never) / sizeof(never[0]); i++)
    {
        ok(nu_url_check(never[i], 0) == NU_E_INSECURE_URL, "accepted url: %s\n", never[i]);
        ok(nu_url_check(never[i], 1) == NU_E_INSECURE_URL, "accepted url (http allowed): %s\n", never[i]);
    }
}

static void test_boot_critical_names(void)
{
    ok(nu_dest_is_boot_critical_builtin("system32/ntoskrnl.exe"), "ntoskrnl\n");
    ok(nu_dest_is_boot_critical_builtin("System32/HAL.DLL"), "hal upper case\n");
    ok(nu_dest_is_boot_critical_builtin("system32/halmacpi.dll"), "hal variant\n");
    ok(nu_dest_is_boot_critical_builtin("system32/kdcom.dll"), "kdcom\n");
    ok(nu_dest_is_boot_critical_builtin("system32/win32k.sys"), "win32k\n");
    ok(nu_dest_is_boot_critical_builtin("system32/ntdll.dll"), "ntdll\n");
    ok(nu_dest_is_boot_critical_builtin("system32/smss.exe"), "the session manager is mapped while the boot step runs\n");
    ok(nu_dest_is_boot_critical_builtin("System32/AUTOCHK.EXE"), "the disk check runs just before the boot step\n");
    ok(nu_dest_is_boot_critical_builtin("system32/nitro-bootrec.exe"), "the boot step itself is mapped while it runs\n");
    ok(!nu_dest_is_boot_critical_builtin("system32/nitro-update.exe"), "the service program is replaced through the pending retry\n");
    ok(!nu_dest_is_boot_critical_builtin("SysWOW64/smss.exe"), "there is no WoW64 session manager\n");
    ok(!nu_dest_is_boot_critical_builtin("system32/user32.dll"), "user32\n");
    ok(nu_dest_is_boot_critical_builtin("SysWOW64/ntdll.dll"), "the kernel holds the section of the 32-bit ntdll from boot to shutdown\n");
    ok(!nu_dest_is_boot_critical_builtin("SysWOW64/kernel32.dll"), "other 32-bit libraries are not held\n");
    ok(!nu_dest_is_boot_critical_builtin("system32/halo.txt"), "halo.txt\n");
}

static int fake_hash(void *ctx, const char *dest, uint8_t out[32], int *exists)
{
    (void)ctx;
    memset(out, 0x11, 32);
    *exists = strcmp(dest, "system32/newfile.dll") != 0;
    return 0;
}

static int fake_hash_no_kernel(void *ctx, const char *dest, uint8_t out[32], int *exists)
{
    fake_hash(ctx, dest, out, exists);
    if (!strcmp(dest, "system32/ntoskrnl.exe"))
        *exists = 0;
    return 0;
}

/* a missing kernel, with the hash of the release's multiprocessor kernel left in the caller's buffer */
static const uint8_t *g_left_in_buffer;

static int fake_hash_stale_buffer(void *ctx, const char *dest, uint8_t out[32], int *exists)
{
    fake_hash(ctx, dest, out, exists);
    if (!strcmp(dest, "system32/ntoskrnl.exe"))
    {
        memcpy(out, g_left_in_buffer, 32);
        *exists = 0;
    }
    return 0;
}

static int fake_boot_newfile(void *ctx, const char *dest)
{
    (void)ctx;
    return !strcmp(dest, "system32/newfile.dll");
}

static const uint8_t *g_record;
static int fake_record_value(void *ctx, const char *dest, uint8_t out[32])
{
    memcpy(out, g_record, 32);
    return 1;
}
static int fake_record_ours(void *ctx, const char *dest, uint8_t out[32])
{
    int ex = 0;
    fake_hash(ctx, dest, out, &ex);
    return ex ? 1 : 0;
}
static int fake_record_other(void *ctx, const char *dest, uint8_t out[32])
{
    memset(out, 0x77, 32);
    return 1;
}
static int fake_record_ours_marked(void *ctx, const char *dest, uint8_t out[32])
{
    return fake_record_ours(ctx, dest, out) ? 2 : 0;
}
static int fake_record_marked(void *ctx, const char *dest, uint8_t out[32])
{
    memset(out, 0x77, 32);
    return 2;
}
static int fake_boot_driver(void *ctx, const char *dest)
{
    (void)ctx;
    return !strcmp(dest, "system32/earlyboot.sys");
}

static int fake_boot_unknown(void *ctx, const char *dest)
{
    (void)ctx;
    (void)dest;
    return 2;
}

static int fake_left_newfile(void *ctx, const char *dest)
{
    (void)ctx;
    return !strcmp(dest, "system32/newfile.dll");
}

static int in_component(const char *id, const char *dest)
{
    for (size_t i = 0; nu_component_id(i); i++)
        if (!strcmp(nu_component_id(i), id))
            return nu_component_has(i, dest);
    return 0;
}

static void test_components(void)
{
    ok(in_component("wow64", "SysWOW64/ntdll.dll") && in_component("wow64", "winsxs/x86_microsoft.windows.common-controls/comctl32.dll"), "wow64\n");
    ok(!in_component("wow64", "system32/wow64.dll") && !in_component("wow64", "winsxs/amd64_x/comctl32.dll"), "not wow64\n");
    ok(in_component("accessories", "System32/calc.exe") && in_component("accessories", "SysWOW64/write.exe"), "accessories\n");
    ok(!in_component("accessories", "system32/calc.exe.mui") && !in_component("accessories", "system32/notepad.exe") && !in_component("accessories", "system32/calc.ex"),
       "a pattern without '*' is one whole path\n");
    ok(in_component("powershell7", "Featmgr/Payload/powershell-7/pwsh.msi") && !in_component("powershell7", "Featmgr/Payload/other/x.msi"), "powershell\n");
    ok(in_component("games", "system32/cards.dll") && !in_component("games", "system32/card.dll"), "games\n");
}

static void test_plan(void)
{
    nu_file files[3];
    nu_release rel;
    nu_host host;
    nu_plan plan;
    const char *off = NULL;

    memset(files, 0, sizeof(files));
    memset(&rel, 0, sizeof(rel));
    files[0].dest = "system32/user32.dll";
    memset(files[0].sha256, 0x11, 32);               /* same as installed */
    files[1].dest = "system32/earlyboot.sys";
    memset(files[1].sha256, 0x11, 32);
    files[2].dest = "system32/shell32.dll";
    memset(files[2].sha256, 0x22, 32);               /* differs */
    rel.files = files;
    rel.nfiles = 3;
    memset(&host, 0, sizeof(host));
    host.file_hash = fake_hash;
    host.is_boot_critical = fake_boot_driver;
    host.ctx = NULL;

    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nchange == 1 && plan.nsame == 2 && plan.change[0] == &files[2],
       "plan with one changed user file\n");
    nu_plan_free(&plan);

    memset(files[1].sha256, 0x33, 32);               /* the boot-start driver changes although its class says user */
    host.recorded_hash = fake_record_ours;           /* a release put the installed bytes there, and this release changes them */
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_CRITICAL && off && !strcmp(off, "system32/earlyboot.sys"),
       "a changed boot-start driver (host knowledge) must refuse the release, offender %s\n", off ? off : "(none)");
    host.recorded_hash = fake_record_other;          /* somebody else's driver under this name */
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nforeign == 1 && plan.nchange == 1 && plan.foreign[0] == &files[1],
       "a driver no release put there is left as it is when the release changes it\n");
    nu_plan_free(&plan);
    host.recorded_hash = NULL;
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nforeign == 1 && plan.nchange == 1, "and so without any record\n");
    nu_plan_free(&plan);
    g_record = files[1].sha256;                      /* the installed release had the same file: the release does not change it */
    host.recorded_hash = fake_record_value;
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nforeign == 1, "a foreign file the release does not change refuses nothing\n");
    nu_plan_free(&plan);
    files[2].boot_critical = 1;
    files[2].dest = "system32/ntoskrnl.exe";
    host.recorded_hash = fake_record_value;
    g_record = files[2].sha256;
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nforeign == 2, "the same for a file of the built-in list\n");
    nu_plan_free(&plan);
    host.recorded_hash = NULL;
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_CRITICAL && off && !strcmp(off, "system32/ntoskrnl.exe"),
       "a file of the built-in list without a record stays refused\n");
    {
        static const char *const named[] = { "system32/win32k.sys", "system32/hal.dll", "system32/ntdll.dll" };
        for (int i = 0; i < 3; i++)
        {
            files[2].dest = named[i];
            files[2].boot_critical = 0;
            off = NULL;
            ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_CRITICAL && off && !strcmp(off, named[i]),
               "a changed %s without a record is refused: the built-in list is not a driver to leave\n", named[i]);
            host.recorded_hash = fake_record_marked;        /* marked as kept, and the release has another one now */
            ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_CRITICAL, "refused also when marked: %s\n", named[i]);
            host.recorded_hash = fake_record_ours;
            ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_CRITICAL, "refused when the release changes what it put there: %s\n", named[i]);
            host.recorded_hash = NULL;
        }
    }
    files[2].boot_critical = 1;                      /* signed, no driver by its name, not loaded: refused */
    files[2].dest = "system32/some.dll";
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_CRITICAL, "a signed boot-critical library that is not loaded\n");
    files[2].dest = "system32/some.exe";
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_CRITICAL, "a signed boot-critical program\n");
    files[2].dest = "system32/some.sys";
    host.recorded_hash = fake_record_ours_marked;    /* marked as kept and the recorded bytes are back: ours again */
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_CRITICAL, "a driver with the recorded bytes is ours, whatever the mark says\n");
    host.recorded_hash = NULL;
    files[2].dest = "system32/shell32.dll";
    files[2].boot_critical = 0;
    host.is_boot_critical = NULL;
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK, "without host knowledge the same release is planned\n");
    nu_plan_free(&plan);
    memset(files[1].sha256, 0x11, 32);

    host.is_boot_critical = fake_boot_unknown;       /* the boot driver list could not be read: refuse, never guess */
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_LIST, "an unreadable boot driver list must refuse the release\n");
    host.is_boot_critical = NULL;
    files[2].boot_critical = 1;                      /* the signed class */
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_CRITICAL, "signed class boot-critical on a changed file\n");
    files[2].boot_critical = 0;
    {
        static const char *const mapped[] = { "system32/smss.exe", "system32/autochk.exe", "system32/nitro-bootrec.exe" };
        for (int i = 0; i < 3; i++)
        {
            files[2].dest = mapped[i];
            off = NULL;
            ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_CRITICAL && off && !strcmp(off, mapped[i]), "a release that changes %s is refused at plan time\n", mapped[i]);
        }
        files[2].dest = "system32/shell32.dll";
    }
    {
        nu_file four[4];
        nu_release r4 = rel;

        /* what setup leaves out, and what it installs under another name, is not a change */
        memcpy(four, files, sizeof(files));
        memset(&four[3], 0, sizeof(four[3]));
        memset(four[2].sha256, 0x11, 32);
        r4.files = four;
        r4.nfiles = 4;
        four[2].dest = "system32/newfile.dll";      /* not on the disk (fake_hash) */
        four[2].boot_critical = 1;
        four[3].dest = "system32/halmp.dll";
        memset(four[3].sha256, 0x11, 32);
        ok(nu_plan_delta(&r4, &host, &plan, &off) == NU_OK && plan.nabsent == 1 && plan.nchange == 0 && !strcmp(plan.absent[0]->dest, "system32/newfile.dll"),
           "an absent boot-critical file is left out, and named\n");
        nu_plan_free(&plan);
        host.is_left_out = fake_left_newfile;
        four[2].boot_critical = 0;
        ok(nu_plan_delta(&r4, &host, &plan, &off) == NU_OK && plan.nleft == 1 && plan.nchange == 0 && plan.nabsent == 0, "an absent file of a left-out component is not added\n");
        nu_plan_free(&plan);
        host.is_left_out = NULL;
        ok(nu_plan_delta(&r4, &host, &plan, &off) == NU_OK && plan.nleft == 0 && plan.nchange == 1, "without the record it is added\n");
        nu_plan_free(&plan);
        four[2].boot_critical = 1;
        host.is_boot_critical = fake_boot_newfile;
        ok(nu_plan_delta(&r4, &host, &plan, &off) == NU_E_BOOT_CRITICAL && off && !strcmp(off, "system32/newfile.dll"),
           "a driver the machine starts at boot is not left out when its file is missing\n");
        host.is_boot_critical = NULL;
        four[2].dest = "system32/ntoskrnl.exe";
        four[3].dest = "system32/ntkrnlmp.exe";
        g_left_in_buffer = four[3].sha256;
        host.file_hash = fake_hash_stale_buffer;
        ok(nu_plan_delta(&r4, &host, &plan, &off) == NU_E_BOOT_CRITICAL && off && !strcmp(off, "system32/ntoskrnl.exe"),
           "a missing kernel is refused whatever the hash buffer holds\n");
        host.file_hash = fake_hash;
        four[3].dest = "system32/halmp.dll";
        host.file_hash = fake_hash_no_kernel;
        four[2].dest = "system32/ntoskrnl.exe";
        ok(nu_plan_delta(&r4, &host, &plan, &off) == NU_E_BOOT_CRITICAL && off && !strcmp(off, "system32/ntoskrnl.exe"),
           "a file every installation has is not left out when it is missing\n");
        host.file_hash = fake_hash;
        four[2].boot_critical = 0;
        four[2].dest = "system32/hal.dll";
        memset(four[2].sha256, 0x44, 32);           /* the release's hal.dll differs from the installed bytes, its halmp.dll does not */
        ok(nu_plan_delta(&r4, &host, &plan, &off) == NU_OK && plan.nchange == 0 && plan.nsame == 4, "an installed hal that is the release's halmp is unchanged\n");
        nu_plan_free(&plan);
        memset(four[3].sha256, 0x55, 32);
        four[3].dest = "system32/halmp.dll";
        ok(nu_plan_delta(&r4, &host, &plan, &off) == NU_E_BOOT_CRITICAL && off && !strcmp(off, "system32/hal.dll"), "a hal that no variant matches is refused\n");
    }
    files[0].dest = "system32/newfile.dll";                  /* not installed: new file */
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nchange == 2, "a new file is a change\n");
    nu_plan_free(&plan);
}

/* config files: the installed hash against the one the previous release recorded */
static int cfg_recorded_kind;                         /* 0 no record, 1 record equals the installed file, 2 record differs */
static int cfg_disk_state;                            /* 0 missing, 1 equals the release, 2 other content */

static int cfg_hash(void *ctx, const char *dest, uint8_t out[32], int *exists)
{
    (void)ctx; (void)dest;
    *exists = cfg_disk_state != 0;
    memset(out, cfg_disk_state == 1 ? 0x55 : 0x66, 32);
    return 0;
}

static int cfg_recorded(void *ctx, const char *dest, uint8_t out[32])
{
    (void)ctx; (void)dest;
    if (!cfg_recorded_kind)
        return 0;
    memset(out, cfg_recorded_kind == 1 ? 0x66 : 0x77, 32);
    return 1;
}

static void test_plan_config(void)
{
    nu_file f[1];
    nu_release rel;
    nu_host host;
    nu_plan plan;
    const char *off = NULL;
    int rc;

    memset(f, 0, sizeof(f));
    memset(&rel, 0, sizeof(rel));
    f[0].dest = "system32/drivers/etc/hosts";
    f[0].is_config = 1;
    memset(f[0].sha256, 0x55, 32);
    rel.files = f;
    rel.nfiles = 1;
    memset(&host, 0, sizeof(host));
    host.file_hash = cfg_hash;
    host.recorded_hash = cfg_recorded;

    cfg_disk_state = 0; cfg_recorded_kind = 0;           /* missing: installed */
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nchange == 1 && plan.nkept == 0, "config file missing is installed\n");
    nu_plan_free(&plan);
    cfg_disk_state = 1; cfg_recorded_kind = 0;           /* already the release version */
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nchange == 0 && plan.nkept == 0 && plan.nsame == 1, "config file equal to the release is the same\n");
    nu_plan_free(&plan);
    cfg_disk_state = 2; cfg_recorded_kind = 1;           /* untouched since the previous release: replaced like any file */
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nchange == 1 && plan.nkept == 0, "config file equal to the record is replaced\n");
    nu_plan_free(&plan);
    cfg_disk_state = 2; cfg_recorded_kind = 2;           /* edited locally */
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nchange == 0 && plan.nkept == 1 && plan.kept[0] == &f[0],
       "an edited config file is kept\n");
    nu_plan_free(&plan);
    cfg_disk_state = 2; cfg_recorded_kind = 0;           /* no record (first update): unknown means locally changed */
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nchange == 0 && plan.nkept == 1, "a config file with no record is kept\n");
    nu_plan_free(&plan);
    host.recorded_hash = NULL;
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nchange == 0 && plan.nkept == 1, "no record source at all: kept\n");
    nu_plan_free(&plan);
    host.recorded_hash = cfg_recorded;

    /* a non-config file that differs is replaced whatever the record says */
    f[0].is_config = 0;
    cfg_disk_state = 2; cfg_recorded_kind = 2;
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_OK && plan.nchange == 1 && plan.nkept == 0, "a locally changed user file is replaced\n");
    nu_plan_free(&plan);
    f[0].is_config = 1;

    /* config on a boot-critical file, whatever the state of the disk */
    host.is_boot_critical = fake_boot_driver;
    f[0].dest = "system32/earlyboot.sys";
    cfg_disk_state = 1;
    rc = nu_plan_delta(&rel, &host, &plan, &off);
    ok(rc == NU_E_CONFIG_CLASS, "config class on a boot-start driver is refused even when unchanged (%s)\n", nu_code_name(rc));
    host.is_boot_critical = NULL;
    f[0].dest = "system32/drivers/etc/hosts";

    /* a boot-critical directory entry (signed class) that is also a changed config file still goes through the normal checks */
    f[0].boot_critical = 1;
    cfg_disk_state = 2; cfg_recorded_kind = 1;
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_BOOT_CRITICAL, "boot-critical stays refused\n");
    f[0].boot_critical = 0;

    /* a dir the table refuses is refused for a config file as well, even when it would be kept */
    f[0].dest = "system32/config/sam";
    cfg_disk_state = 2; cfg_recorded_kind = 2;
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_DIR_REFUSED, "config file in a refused directory is refused\n");

    ok(nu_dest_is_executable_ext("system32/drivers/etc/hosts") == 0, "hosts is not executable\n");
    ok(nu_dest_is_executable_ext("win.ini") == 0 && nu_dest_is_executable_ext("system.ini") == 0, "ini files are not executable\n");
    ok(nu_dest_is_executable_ext("system32/x.DLL") == 1 && nu_dest_is_executable_ext("a/b.Cmd") == 1 && nu_dest_is_executable_ext("a/b.ps1") == 1,
       "executable extensions\n");
    ok(nu_dest_is_executable_ext("a.dll/readme") == 0, "extension of the last component only\n");
    ok(nu_dest_is_executable_ext("system32/x.dll.config") == 1 && nu_dest_is_executable_ext("a.exe.txt") == 1 && nu_dest_is_executable_ext("a.txt.exe") == 1,
       "every extension of the name counts\n");
    ok(nu_dest_is_executable_ext("readme.txt") == 0 && nu_dest_is_executable_ext(".hidden") == 0 && nu_dest_is_executable_ext("noext") == 0, "plain names\n");
    ok(nu_dest_config_allowed("win.ini") && nu_dest_config_allowed("System.INI") && nu_dest_config_allowed("SYSTEM32/Drivers/ETC/hosts") &&
       nu_dest_config_allowed("system32/drivers/etc/lmhosts.sam") && nu_dest_config_allowed("system32/drivers/etc/networks") &&
       nu_dest_config_allowed("system32/drivers/etc/protocol") && nu_dest_config_allowed("system32/drivers/etc/services") &&
       nu_dest_config_allowed("system32/telnet.ini") && nu_dest_config_allowed("system32/telnet.cfg"), "the config list\n");
    ok(!nu_dest_config_allowed("system32/drivers/etc/KDBinit") && !nu_dest_config_allowed("system32/drivers/etc/netconfig") &&
       !nu_dest_config_allowed("system32/drivers/etc/hosts.bak") && !nu_dest_config_allowed("etc/hosts") && !nu_dest_config_allowed("win.ini.x") &&
       !nu_dest_config_allowed("") && !nu_dest_config_allowed("system32/drivers/etc"), "names off the config list\n");
}

static unsigned hash_calls;
static int counting_hash(void *ctx, const char *dest, uint8_t out[32], int *exists)
{
    (void)ctx; (void)dest;
    hash_calls++;
    memset(out, 0x11, 32);
    *exists = 1;
    return 0;
}

static void test_dir_before_hash(void)
{
    nu_file f[2];
    nu_release rel;
    nu_host host;
    nu_plan plan;
    const char *off = NULL;

    memset(f, 0, sizeof(f));
    memset(&rel, 0, sizeof(rel));
    memset(&host, 0, sizeof(host));
    f[0].dest = "system32/user32.dll";
    f[1].dest = "unlisted/dir/x.dll";
    memset(f[0].sha256, 0x11, 32);
    memset(f[1].sha256, 0x11, 32);                           /* unchanged: still refused, and never read */
    rel.files = f;
    rel.nfiles = 2;
    host.file_hash = counting_hash;
    hash_calls = 0;
    ok(nu_plan_delta(&rel, &host, &plan, &off) == NU_E_DIR_REFUSED && off && !strcmp(off, "unlisted/dir/x.dll"), "file outside the table refused although unchanged\n");
    ok(hash_calls == 1, "only the file in an allowed directory was read (%u reads)\n", hash_calls);
}

static void test_dir_allow_list(void)
{
    static const char *const refused[] =
    {
        "system32/config/SYSTEM", "system32/en-US/x.mui", "syswow64/x/y.dll", "fonts/sub/x.ttf", "inf/sub/x.inf", "winsxs/a/b/c.dll",
        "bin/a/b/c/x.exe", "unlisted/x.dll", "system32/", "system32x/a.dll", "xsystem32/a.dll", "system3/a.dll", "fontsx/a.ttf", "inf2/a.inf",
        "a/b.dll", "system32/drivers/a/b/c.sys",
        "system32/spool/printers/f.dll", "system32/spool/drivers/f.dll", "system32/spool/drivers/color/sub/f.dll",
        "system32/spool/drivers/x64/3/sub/f.dll", "system32/spool/drivers/x64/f.dll", "system32/drivers/x/f.dll",
        "system32/WindowsPowerShell/v1.0/Modules/a/b/c/d/f.dll", "system32/WindowsPowerShell/v1.0/a/f.dll", "system32/WindowsPowerShell/f.dll", "system32/drivers/etc/x/f.dll",
        "system32/spool/prtprocs/w32x86/sub/f.dll", "system32/spool/prtprocs/f.dll", "Microsoft.NET/Framework/v1.0.3705/sub/f.dll",
        "Microsoft.NET/Framework/v1.0.1234/sub/fusion.dll", "Microsoft.NET/Other/fusion.dll",
        "system32/geckox/a.dll", "syswow64/other/a.dll",
        "system32/gecko/1/2/3/4/5/6/7/8/a.dll", "syswow64/gecko/1/2/3/4/5/6/7/8/a.dll",
    };
    static const char *const accepted[] =
    {
        "system32/spool/prtprocs/w32x86/winprint.dll", "System32/Spool/PrtProcs/x64/winprint.dll",
        "system32/spool/drivers/w32x86/3/unidrvui.dll", "system32/spool/drivers/x64/3/unidrvui.dll", "Microsoft.NET/Framework/v1.0.3705/fusion.dll",
        "Microsoft.NET/Framework/v1.1.4322/fusion.dll", "Microsoft.NET/Framework/v2.0.50727/fusion.dll",
        "system32/gecko/2.47.4/wine_gecko/defaults/pref/prefs.js", "SysWOW64/gecko/2.47.4/wine_gecko/dictionaries/en-US.dic",
        "system32/gecko/2.47.4/VERSION", "system32/WindowsPowerShell/v1.0/powershell.exe", "SysWOW64/WindowsPowerShell/v1.0/powershell.exe",
        "system32/gecko/9.99.1/wine_gecko/a/b/c.js", "syswow64/gecko/9.99.1/wine_gecko/defaults/pref/x.js", "Microsoft.NET/Framework64/v9.0.1/a.dll",
    };
    char buf[600];
    size_t i, rows = 0;

    ok(nu_dest_dir_check("system32/user32.dll") == NU_OK && nu_dest_dir_check("SYSTEM32/User32.dll") == NU_OK, "system32 file refused\n");
    ok(nu_dest_dir_check("win.ini") == NU_OK, "file in the system directory refused\n");
    ok(nu_dest_dir_check("System32/drivers/etc/hosts") == NU_OK && nu_dest_dir_check("system32/drivers/tcpip.sys") == NU_OK, "drivers refused\n");
    for (i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
        ok(nu_dest_dir_check(refused[i]) == NU_E_DIR_REFUSED, "allow-list accepted %s\n", refused[i]);
    for (i = 0; i < sizeof(accepted) / sizeof(accepted[0]); i++)
        ok(nu_dest_dir_check(accepted[i]) == NU_OK, "allow-list refused %s\n", accepted[i]);
    /* every row: a file at the deepest allowed level passes, one level deeper is refused (no other row covers it) */
    for (i = 0; nu_dir_allow[i].dir; i++, rows++)
    {
        const nu_dir_rule *r = &nu_dir_allow[i];
        unsigned k;
        char *p = buf;

        if (r->dir[0])
            p += sprintf(p, "%s/", r->dir);
        for (k = 1; k < r->max_below; k++)
            p += sprintf(p, "d%u/", k);
        strcpy(p, "f.dll");
        ok(nu_dest_dir_check(buf) == NU_OK, "row %s: %s refused\n", r->dir, buf);
        p = buf;
        if (r->dir[0])
            p += sprintf(p, "%s/", r->dir);
        for (k = 1; k <= r->max_below; k++)
            p += sprintf(p, "e%u/", k);
        strcpy(p, "f.dll");
        ok(nu_dest_dir_check(buf) == NU_E_DIR_REFUSED, "row %s: %s accepted\n", r->dir, buf);
    }
    ok(rows >= 20, "the allow-list has %u rows\n", (unsigned)rows);
}

/* what a signed release may not say: values the engine would write on unescaped, work it cannot do, sizes it cannot hold */
static void test_release_limits(void)
{
    static const char tmpl[] =
        "{\"spec\":1,\"type\":\"release\",\"seq\":7,\"os_version\":\"%s\",\"build_id\":\"%s\",\"registry_ops\":[%s],\"engine\":{\"version\":\"0\"},"
        "\"files\":[{\"dest\":\"system32/a.dll\",\"sha256\":\"%064d\",\"blob_sha256\":\"%064d\",\"blob\":\"sha256/00/%064d\",\"size\":%lld,"
        "\"blob_size\":%lld,\"class\":\"user\",\"attrs\":\"\"}]}";
    static const struct { const char *os, *build, *regops; long long size, bsize; int accept; const char *what; } c[] =
    {
        { "2027.01-1", "abc123", "", 10, 10, 1, "a plain release" },
        { "2027.01-1", "abc123", "", 536870912, 537919488, 1, "the largest sizes" },
        { "2027\\\"x", "abc123", "", 10, 10, 0, "a quote in os_version" },
        { "2027\\\\x", "abc123", "", 10, 10, 0, "a backslash in os_version" },
        { "2027\\nx", "abc123", "", 10, 10, 0, "a control character in os_version" },
        { "", "abc123", "", 10, 10, 0, "an empty os_version" },
        { "2027.01-1", "a\\\"b", "", 10, 10, 0, "a quote in build_id" },
        { "2027.01-1", "abc123", "{}", 10, 10, 1, "a registry operation (read; every plan refuses it)" },
        { "2027.01-1", "abc123", "", 536870913, 10, 0, "a file too large" },
        { "2027.01-1", "abc123", "", 10, 537919489, 0, "a blob too large" },
    };
    char buf[1024], name[130];
    size_t i;

    for (i = 128; i <= 129; i++)
    {
        nu_release *r = NULL;
        int rc;

        memset(name, 'v', sizeof(name));
        name[i] = 0;
        sprintf(buf, tmpl, name, "abc", "", 0, 0, 0, 10LL, 10LL);
        rc = nu_release_parse((const uint8_t *)buf, strlen(buf), &r);
        ok((rc == NU_OK) == (i == 128), "a name of %u characters: %s\n", (unsigned)i, nu_code_name(rc));
        if (rc == NU_OK)
            nu_release_free(r);
    }
    for (i = 0; i < sizeof(c) / sizeof(c[0]); i++)
    {
        nu_release *r = NULL;
        int rc;

        sprintf(buf, tmpl, c[i].os, c[i].build, c[i].regops, 0, 0, 0, c[i].size, c[i].bsize);
        rc = nu_release_parse((const uint8_t *)buf, strlen(buf), &r);
        ok((rc == NU_OK) == c[i].accept, "%s: %s\n", c[i].what, nu_code_name(rc));
        if (rc == NU_OK)
            nu_release_free(r);
    }
}

static void test_state(void)
{
    nu_state st;
    static const char good[] = "{\"last_root_version\":3,\"last_channel_seq\":9,\"installed_seq\":7,\"last_signed_at\":\"2026-11-12T10:00:00Z\"}";
    static const char empty[] = "{}";
    static const char bad1[] = "{\"installed_seq\":\"7\"}";
    static const char bad2[] = "{\"last_signed_at\":\"yesterday\"}";

    ok(nu_state_parse((const uint8_t *)good, sizeof(good) - 1, &st) == NU_OK && st.last_root_version == 3 && st.last_channel_seq == 9 &&
       st.installed_seq == 7 && st.has_last_signed_at && st.last_signed_at == 1794477600, "state\n");
    ok(nu_state_parse((const uint8_t *)empty, 2, &st) == NU_OK && !st.has_last_signed_at && !st.installed_seq, "empty state\n");
    ok(nu_state_parse((const uint8_t *)bad1, sizeof(bad1) - 1, &st) == NU_E_BAD_JSON, "string instead of number\n");
    ok(nu_state_parse((const uint8_t *)bad2, sizeof(bad2) - 1, &st) == NU_E_BAD_JSON, "bad time stamp\n");
}

/* the floors are kept per channel: what is written reads back, the old single floor still reads, and a floor on one channel does not stop another */
static void test_state_channels(void)
{
    nu_state st, back;
    char txt[1024], big[2048];
    int64_t seq, at;
    int has;
    unsigned i;
    static const char leg[] = "{\"last_root_version\":3,\"last_channel_seq\":9,\"installed_seq\":7,\"last_signed_at\":\"2026-11-12T10:00:00Z\"}";

    memset(&st, 0, sizeof(st));
    ok(nu_state_raise(&st, "test", 5, 1000) == NU_OK && nu_state_raise(&st, "beta", 8, 2000) == NU_OK && st.nch == 2, "two channels\n");
    ok(nu_state_raise(&st, "test", 4, 500) == NU_OK, "lower values\n");
    nu_state_floor(&st, "test", &seq, &has, &at);
    ok(seq == 5 && has && at == 1000, "a floor is never lowered (%lld %lld)\n", (long long)seq, (long long)at);
    nu_state_floor(&st, "beta", &seq, &has, &at);
    ok(seq == 8 && at == 2000, "the other channel has its own floor\n");
    nu_state_floor(&st, "stable", &seq, &has, &at);
    ok(seq == 0 && !has, "a channel never seen has no floor\n");
    ok(nu_state_format(&st, txt, sizeof(txt)) == NU_OK && nu_state_parse((const uint8_t *)txt, strlen(txt), &back) == NU_OK && back.nch == 2 &&
       !strcmp(back.ch[0].name, "test") && back.ch[0].seq == 5 && back.ch[0].signed_at == 1000 && !strcmp(back.ch[1].name, "beta") && back.ch[1].seq == 8 &&
       !back.last_channel_seq && !back.has_last_signed_at, "channels written and read back (%s)\n", txt);
    for (i = 0; i < NU_STATE_MAX_CHANNELS; i++)
    {
        char nm[8];
        sprintf(nm, "c%u", i);
        nu_state_raise(&st, nm, 1, 1);
    }
    ok(nu_state_raise(&st, "one-more", 1, 1) == NU_E_TOO_BIG && st.nch == NU_STATE_MAX_CHANNELS, "a full table refuses a new channel\n");
    ok(nu_state_raise(&st, "Bad Name", 1, 1) == NU_E_BAD_JSON, "a channel name that no metadata can have\n");
    /* the old single floor: it applies to a channel without an entry, and moves into the first channel saved */
    ok(nu_state_parse((const uint8_t *)leg, sizeof(leg) - 1, &st) == NU_OK, "old state\n");
    nu_state_floor(&st, "anything", &seq, &has, &at);
    ok(seq == 9 && has && at == 1794477600, "the old floor applies to any channel\n");
    ok(nu_state_raise(&st, "beta", 4, 1794477000) == NU_OK && st.nch == 1 && !st.last_channel_seq && !st.has_last_signed_at, "the old floor moved into the first channel saved\n");
    nu_state_floor(&st, "beta", &seq, &has, &at);
    ok(seq == 9 && at == 1794477600, "that channel keeps it (and a lower value does not lower it)\n");
    nu_state_floor(&st, "test", &seq, &has, &at);
    ok(seq == 0 && !has, "another channel is then free of it\n");
    ok(nu_state_format(&st, txt, sizeof(txt)) == NU_OK && nu_state_parse((const uint8_t *)txt, strlen(txt), &back) == NU_OK && back.nch == 1 && back.ch[0].seq == 9 &&
       back.last_root_version == 3 && back.installed_seq == 7, "migrated state written and read back\n");
    /* a file that has both forms (the program never writes it, an editor does): the larger of the two floors counts, for the sequence and the time */
    {
        static const char both[] = "{\"last_channel_seq\":9,\"last_signed_at\":\"2026-12-01T00:00:00Z\",\"channels\":{\"test\":{\"seq\":3,\"signed_at\":\"2026-12-20T00:00:00Z\"},\"beta\":{\"seq\":20}}}";
        int64_t t1, t2;

        ok(nu_state_parse((const uint8_t *)both, sizeof(both) - 1, &st) == NU_OK, "both forms\n");
        nu_parse_ts("2026-12-20T00:00:00Z", &t2);
        nu_state_floor(&st, "test", &seq, &has, &at);
        ok(seq == 9 && has && at == t2, "the larger sequence (old) and the larger time (entry): %lld %lld\n", (long long)seq, (long long)at);
        nu_parse_ts("2026-12-01T00:00:00Z", &t1);
        nu_state_floor(&st, "beta", &seq, &has, &at);
        ok(seq == 20 && has && at == t1, "an entry without a time takes the old time, a higher sequence of its own counts: %lld\n", (long long)seq);
        nu_state_floor(&st, "other", &seq, &has, &at);
        ok(seq == 9 && has && at == t1, "a channel without an entry has the old floor\n");
    }
    /* a state as the previous version of the program wrote it (one floor for every channel) */
    {
        static const char prev[] = "{\"last_root_version\": 2, \"last_channel_seq\": 17, \"installed_seq\": 12, \"last_signed_at\": \"2026-12-20T08:00:00Z\"}\n";

        ok(nu_state_parse((const uint8_t *)prev, sizeof(prev) - 1, &st) == NU_OK && st.nch == 0 && st.last_channel_seq == 17 && st.installed_seq == 12 && st.has_last_signed_at, "state of the previous version\n");
        nu_state_floor(&st, "test", &seq, &has, &at);
        ok(seq == 17 && has, "...its floor applies to the channel checked\n");
        ok(nu_state_format(&st, txt, sizeof(txt)) == NU_OK && nu_state_parse((const uint8_t *)txt, strlen(txt), &back) == NU_OK && back.last_channel_seq == 17 &&
           back.last_root_version == 2 && back.installed_seq == 12, "...and is written back the same way until a channel is saved\n");
    }
    /* a channel this program does not know and fields it does not know: kept for the channel, ignored otherwise */
    {
        static const char extra[] = "{\"installed_seq\":4,\"future\":[1,2],\"channels\":{\"test\":{\"seq\":3,\"note\":\"x\"},\"some-new-channel\":{\"seq\":70,\"signed_at\":\"2026-12-01T00:00:00Z\"}}}";

        ok(nu_state_parse((const uint8_t *)extra, sizeof(extra) - 1, &st) == NU_OK && st.nch == 2, "unknown extra channel and unknown fields\n");
        nu_state_floor(&st, "some-new-channel", &seq, &has, &at);
        ok(seq == 70 && has, "the unknown channel keeps its floor\n");
        ok(nu_state_raise(&st, "test", 9, 5) == NU_OK && nu_state_format(&st, txt, sizeof(txt)) == NU_OK && strstr(txt, "some-new-channel") &&
           nu_state_parse((const uint8_t *)txt, strlen(txt), &back) == NU_OK && back.nch == 2, "saving another channel keeps it\n");
    }
    /* refusals */
    {
        static const char *const bad[] =
        {
            "{\"channels\":[]}", "{\"channels\":{\"Test\":{\"seq\":1}}}", "{\"channels\":{\"test\":{}}}", "{\"channels\":{\"test\":{\"seq\":-1}}}",
            "{\"channels\":{\"test\":{\"seq\":\"1\"}}}", "{\"channels\":{\"test\":{\"seq\":1,\"signed_at\":\"x\"}}}", "{\"channels\":{\"test\":5}}",
            "{\"channels\":{\"\":{\"seq\":1}}}", "{\"channels\":{\"test\":{\"seq\":1},\"test\":{\"seq\":2}}}",
        };
        for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
            ok(nu_state_parse((const uint8_t *)bad[i], strlen(bad[i]), &back) == NU_E_BAD_JSON, "state refused: %s\n", bad[i]);
        strcpy(big, "{\"channels\":{");
        for (i = 0; i < NU_STATE_MAX_CHANNELS + 1; i++)
            sprintf(big + strlen(big), "%s\"c%u\":{\"seq\":1}", i ? "," : "", i);
        strcat(big, "}}");
        ok(nu_state_parse((const uint8_t *)big, strlen(big), &back) == NU_E_BAD_JSON, "more channels than the table holds\n");
    }
}

static uint8_t *read_file(const char *name, size_t *len)
{
    char path[MAX_PATH];
    char *s;
    HANDLE h;
    DWORD n, got = 0;
    uint8_t *b;

    GetModuleFileNameA(NULL, path, MAX_PATH);
    s = strrchr(path, '\\');
    if (s)
        s[1] = 0;
    strcat(path, "testdata\\");
    strcat(path, name);
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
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

/* the vectors that are big (1 MB and more of padding or 129 chained roots) travel gzip-compressed: 40 MB become 180 KB */
static uint8_t *gunzip_alloc(const uint8_t *gz, size_t gzlen, size_t *outlen)
{
    const size_t cap = 64u << 20;
    z_stream z;
    uint8_t *out = malloc(cap);
    int rc;

    if (!out)
        return NULL;
    memset(&z, 0, sizeof(z));
    if (inflateInit2(&z, 16 + MAX_WBITS) != Z_OK)
    {
        free(out);
        return NULL;
    }
    z.next_in = (Bytef *)gz;
    z.avail_in = (uInt)gzlen;
    z.next_out = out;
    z.avail_out = (uInt)cap;
    rc = inflate(&z, Z_FINISH);
    *outlen = z.total_out;
    inflateEnd(&z);
    if (rc != Z_STREAM_END)
    {
        free(out);
        return NULL;
    }
    return out;
}

static void run_set(const nu_vecset *set)
{
    size_t i;

    for (i = 0; i < set->n; i++)
    {
        int rc = nu_vec_run(&set->v[i]);
        char got[64];

        if (rc)
            sprintf(got, "FAIL:%s", nu_code_name(rc));
        else
            strcpy(got, "OK");
        ok(!strcmp(got, set->v[i].expect), "vector %s: got %s, expected %s\n", set->v[i].name, got, set->v[i].expect);
    }
}

static void test_large_vectors(void)
{
    nu_vecset set;
    size_t gzlen = 0, len = 0;
    uint8_t *gz = read_file("nitro-update-test-vectors-large.nuv.gz", &gzlen), *pack;

    ok(gz != NULL, "cannot read testdata\\nitro-update-test-vectors-large.nuv.gz\n");
    if (!gz)
        return;
    pack = gunzip_alloc(gz, gzlen, &len);
    free(gz);
    ok(pack != NULL, "the large vector pack does not inflate\n");
    if (!pack)
        return;
    ok(nu_vec_unpack(pack, len, &set), "the large vector pack does not parse\n");
    free(pack);
    ok(set.n == 7, "large pack has %u vectors\n", (unsigned)set.n);
    run_set(&set);
    nu_vecset_free(&set);
}

/* releases with registry operations: the verification answers as for any release, and the plan refuses a verified one */
static void test_regops_vectors(void)
{
    nu_vecset set;
    size_t len = 0, i;
    uint8_t *pack = read_file("nitro-update-regops.nuv", &len);

    ok(pack != NULL, "cannot read testdata\\nitro-update-regops.nuv\n");
    if (!pack)
        return;
    ok(nu_vec_unpack(pack, len, &set), "the vector pack does not parse\n");
    free(pack);
    ok(set.n == 9, "%u vectors\n", (unsigned)set.n);
    for (i = 0; i < set.n; i++)
    {
        int rc = nu_vec_run(&set.v[i]);
        char got[64];

        if (rc)
            sprintf(got, "FAIL:%s", nu_code_name(rc));
        else
            strcpy(got, "OK");
        ok(!strcmp(got, set.v[i].expect), "vector %s: got %s, expected %s\n", set.v[i].name, got, set.v[i].expect);
    }
    nu_vecset_free(&set);
}

/* The format number of the root, channel and release documents: one signed correctly whose `spec` is not the integer 1 is refused, on every root
 * of a chain; one that nobody signed answers for its signature. */
static void test_spec_vectors(void)
{
    nu_vecset set;
    size_t len = 0, i;
    uint8_t *pack = read_file("nitro-update-spec.nuv", &len);

    ok(pack != NULL, "cannot read testdata\\nitro-update-spec.nuv\n");
    if (!pack)
        return;
    ok(nu_vec_unpack(pack, len, &set), "the vector pack does not parse\n");
    free(pack);
    ok(set.n == 35, "%u vectors\n", (unsigned)set.n);
    for (i = 0; i < set.n; i++)
    {
        int rc = nu_vec_run(&set.v[i]);
        char got[64];

        if (rc)
            sprintf(got, "FAIL:%s", nu_code_name(rc));
        else
            strcpy(got, "OK");
        ok(!strcmp(got, set.v[i].expect), "vector %s: got %s, expected %s\n", set.v[i].name, got, set.v[i].expect);
    }
    nu_vecset_free(&set);
}

/* The next root of a chain is read only after the current root's signature over it holds: whatever else is wrong with a file that
 * signature does not cover, the answer is the chain signature. Vector 07a walks from root 1 to root 3. */
static void check_next_root_order(const nu_vecset *set)
{
    static const char junk[] = "not a root";
    const nu_vec *chain = NULL;
    const nu_vfile *third;
    nu_vfile *second, keep;
    size_t k;
    int rc;

    for (k = 0; k < set->n; k++)
        if (!strcmp(set->v[k].name, "07a-root-chain-v1-v2-v3"))
            chain = &set->v[k];
    second = chain ? (nu_vfile *)nu_vec_find(chain, "origin/root/2.root.json") : NULL;
    third = chain ? nu_vec_find(chain, "origin/root/3.root.json") : NULL;
    ok(second && third, "no root chain vector\n");
    if (!second || !third)
        return;
    keep = *second;

    second->data = (uint8_t *)junk;
    second->len = sizeof(junk) - 1;
    rc = nu_vec_run(chain);
    ok(rc == NU_E_ROOT_CHAIN_SIG, "an unsigned file that is not JSON as the next root: %s\n", nu_code_name(rc));

    second->data = third->data;
    second->len = third->len;
    rc = nu_vec_run(chain);
    ok(rc == NU_E_ROOT_CHAIN_SIG, "another version under the signature of the next root: %s\n", nu_code_name(rc));

    *second = keep;
    rc = nu_vec_run(chain);
    ok(rc == NU_OK, "the chain as signed: %s\n", nu_code_name(rc));
}

static void test_vectors(void)
{
    nu_vecset set;
    size_t len = 0, i, passed = 0;
    uint8_t *pack = read_file("nitro-update-test-vectors.nuv", &len);

    ok(pack != NULL, "cannot read testdata\\nitro-update-test-vectors.nuv\n");
    if (!pack)
        return;
    ok(nu_vec_unpack(pack, len, &set), "the vector pack does not parse\n");
    free(pack);
    ok(set.n >= 15, "only %u vectors\n", (unsigned)set.n);
    for (i = 0; i < set.n; i++)
    {
        int rc = nu_vec_run(&set.v[i]);
        char got[64];

        if (rc)
            sprintf(got, "FAIL:%s", nu_code_name(rc));
        else
            strcpy(got, "OK");
        ok(!strcmp(got, set.v[i].expect), "vector %s: got %s, expected %s\n", set.v[i].name, got, set.v[i].expect);
        passed += !strcmp(got, set.v[i].expect);
    }
    trace("%u of %u vectors as expected\n", (unsigned)passed, (unsigned)set.n);

    /* a floor kept for one channel does not stop the check of another; a floor of the channel itself does */
    {
        static const struct { const char *state, *want; const char *what; } fl[] =
        {
            { "{\"channels\":{\"beta\":{\"seq\":999999,\"signed_at\":\"2099-01-01T00:00:00Z\"}}}", "OK", "a newer other channel" },
            { "{\"channels\":{\"test\":{\"seq\":999999}}}", "FAIL:STALE_CHANNEL", "its own sequence floor" },
            { "{\"channels\":{\"test\":{\"seq\":0,\"signed_at\":\"2099-01-01T00:00:00Z\"}}}", "FAIL:CLOCK_BACK", "its own time floor" },
            { "{\"last_channel_seq\":999999}", "FAIL:STALE_CHANNEL", "the old single floor" },
            { "{\"last_channel_seq\":999999,\"channels\":{\"beta\":{\"seq\":1}}}", "FAIL:STALE_CHANNEL", "the old floor still covers a channel without an entry" },
            { "{\"last_channel_seq\":999999,\"channels\":{\"test\":{\"seq\":0}}}", "FAIL:STALE_CHANNEL", "a file with both forms: the larger floor counts" },
            { "{\"last_channel_seq\":0,\"channels\":{\"test\":{\"seq\":0}}}", "OK", "both forms low" },
        };
        size_t k, v0 = (size_t)-1;

        for (k = 0; k < set.n && v0 == (size_t)-1; k++)
            if (!strcmp(set.v[k].expect, "OK") && nu_vec_find(&set.v[k], "state.json"))
                v0 = k;
        ok(v0 != (size_t)-1, "a vector that passes\n");
        check_next_root_order(&set);
        for (k = 0; v0 != (size_t)-1 && k < sizeof(fl) / sizeof(fl[0]); k++)
        {
            nu_vfile *sf = (nu_vfile *)nu_vec_find(&set.v[v0], "state.json");
            uint8_t *keep = sf->data;
            size_t keeplen = sf->len;
            int rc;
            char got[64];

            sf->data = (uint8_t *)fl[k].state;
            sf->len = strlen(fl[k].state);
            rc = nu_vec_run(&set.v[v0]);
            sf->data = keep;
            sf->len = keeplen;
            if (rc)
                sprintf(got, "FAIL:%s", nu_code_name(rc));
            else
                strcpy(got, "OK");
            ok(!strcmp(got, fl[k].want), "floors, %s: got %s, expected %s\n", fl[k].what, got, fl[k].want);
        }

        /* A clock more than a day behind the signing time kept for the channel is refused: what is accepted was signed no earlier than the kept
         * time and no later than a day after the local time (the channel of vector 01-good was signed at 2026-11-12T10:00:00Z). */
        {
            static const struct { const char *now, *want; } cl[] =
            {
                { "2026-11-11T10:00:00Z", "OK" },
                { "2026-11-11T09:59:59Z", "FAIL:CLOCK_FUTURE" },
                { "2026-11-01T00:00:00Z", "FAIL:CLOCK_FUTURE" },
            };
            static const char kept[] = "{\"channels\":{\"test\":{\"seq\":0,\"signed_at\":\"2026-11-12T10:00:00Z\"}}}";
            const nu_vec *good = NULL;

            for (k = 0; k < set.n; k++)
                if (!strcmp(set.v[k].name, "01-good"))
                    good = &set.v[k];
            static const char later[] = "{\"channels\":{\"test\":{\"seq\":0,\"signed_at\":\"2026-11-12T10:00:01Z\"}}}";

            ok(good != NULL, "no vector 01-good\n");
            if (good)
            {
                nu_vfile *sf = (nu_vfile *)nu_vec_find(good, "state.json"), keeps = *sf;
                int rc;

                sf->data = (uint8_t *)later;
                sf->len = sizeof(later) - 1;
                rc = nu_vec_run(good);
                *sf = keeps;
                ok(rc == NU_E_CLOCK_BACK, "metadata signed before the kept time: %s\n", nu_code_name(rc));
            }
            for (k = 0; good && k < sizeof(cl) / sizeof(cl[0]); k++)
            {
                nu_vfile *sf = (nu_vfile *)nu_vec_find(good, "state.json"), *rq = (nu_vfile *)nu_vec_find(good, "request.json");
                nu_vfile keeps = *sf, keepr = *rq;
                char req[128], got[64];
                int rc;

                sprintf(req, "{\"channel\":\"test\",\"now\":\"%s\"}", cl[k].now);
                sf->data = (uint8_t *)kept;
                sf->len = sizeof(kept) - 1;
                rq->data = (uint8_t *)req;
                rq->len = strlen(req);
                rc = nu_vec_run(good);
                *sf = keeps;
                *rq = keepr;
                if (rc)
                    sprintf(got, "FAIL:%s", nu_code_name(rc));
                else
                    strcpy(got, "OK");
                ok(!strcmp(got, cl[k].want), "kept signing time, clock %s: got %s, expected %s\n", cl[k].now, got, cl[k].want);
            }
        }
    }

    /* every key id in a packed root must be named in the test key list and the list must name nothing else */
    {
        enum { MAXID = 64 };
        char listed[MAXID][17], found[MAXID][17];
        size_t ilen = 0, nl = 0, nf = 0, k, q, j, s;
        nu_vecset extra = { 0 }, regops = { 0 }, engine = { 0 }, spec = { 0 };
        const nu_vecset *packs[5] = { &set, &extra, &regops, &engine, &spec };
        uint8_t *ids = read_file("nitro-update-test-key-ids.txt", &ilen);

        ok(ids != NULL, "cannot read testdata\\nitro-update-test-key-ids.txt\n");
        if (ids)
        {
            size_t p = 0;
            while (p < ilen)
            {
                size_t e = p;
                while (e < ilen && ids[e] != '\n')
                    e++;
                if (ids[p] != '#' && e > p)
                {
                    ok(e - p == 16 && nl < MAXID, "bad key id line\n");
                    if (e - p == 16 && nl < MAXID)
                    {
                        memcpy(listed[nl], ids + p, 16);
                        listed[nl++][16] = 0;
                    }
                }
                p = e + 1;
            }
            free(ids);
        }
        {
            size_t xlen = 0;
            uint8_t *x = read_file("nitro-update-leftout.nuv", &xlen);

            ok(x && nu_vec_unpack(x, xlen, &extra), "cannot read testdata\\nitro-update-leftout.nuv\n");
            free(x);
            x = read_file("nitro-update-regops.nuv", &xlen);
            ok(x && nu_vec_unpack(x, xlen, &regops), "cannot read testdata\\nitro-update-regops.nuv\n");
            free(x);
            x = read_file("nitro-update-engine.nuv", &xlen);
            ok(x && nu_vec_unpack(x, xlen, &engine), "cannot read testdata\\nitro-update-engine.nuv\n");
            free(x);
            x = read_file("nitro-update-spec.nuv", &xlen);
            ok(x && nu_vec_unpack(x, xlen, &spec), "cannot read testdata\\nitro-update-spec.nuv\n");
        }
        for (s = 0; s < 5; s++)                        /* every pack that has keys of its own */
        for (i = 0; i < packs[s]->n; i++)
            for (k = 0; k < packs[s]->v[i].nfiles; k++)
            {
                const char *p = packs[s]->v[i].files[k].path;
                nu_json_doc *d = NULL;
                const nu_jv *keys;

                if (strcmp(p, "pinned-root.json") && !(!strncmp(p, "origin/root/", 12) && strstr(p, ".root.json") && !strstr(p, ".sig")))
                    continue;
                if (nu_json_parse(packs[s]->v[i].files[k].data, packs[s]->v[i].files[k].len, &d))
                    continue;
                keys = nu_jget(nu_json_root(d), "keys");
                for (q = 0; keys && q < keys->count; q++)
                {
                    int dup = 0;
                    for (j = 0; j < nf; j++)
                        dup |= !strcmp(found[j], keys->keys[q]);
                    if (!dup && nf < MAXID)
                        strcpy(found[nf++], keys->keys[q]);
                }
                nu_json_free(d);
            }
        for (j = 0; j < nf; j++)
        {
            int in = 0;
            for (q = 0; q < nl; q++)
                in |= !strcmp(listed[q], found[j]);
            ok(in, "test key %s is in a packed root but not in the key id list\n", found[j]);
        }
        for (q = 0; q < nl; q++)
        {
            int in = 0;
            for (j = 0; j < nf; j++)
                in |= !strcmp(listed[q], found[j]);
            ok(in, "key id %s is listed but in no packed root\n", listed[q]);
        }
        ok(nl >= 1 && nf == nl, "key id list: %u listed, %u keys in the packed roots\n", (unsigned)nl, (unsigned)nf);
        nu_vecset_free(&extra);
        nu_vecset_free(&regops);
        nu_vecset_free(&engine);
        nu_vecset_free(&spec);
    }
    nu_vecset_free(&set);
}

/* allow_insecure_transport: honoured only if EVERY key id in the root is a listed test key */
static void test_http_policy(void)
{
    nu_vecset set;
    size_t len = 0, ilen = 0, nids = 0, p = 0;
    uint8_t *pack = read_file("nitro-update-test-vectors.nuv", &len), *ids = read_file("nitro-update-test-key-ids.txt", &ilen);
    char idbuf[64][17];
    const char *idp[64];
    const nu_vfile *pr;
    uint8_t *with;
    static const char field[] = "\"allow_insecure_transport\": true,";

    ok(pack && ids, "cannot read the test data\n");
    if (!pack || !ids || !nu_vec_unpack(pack, len, &set))
        return;
    while (p < ilen)
    {
        size_t e = p;
        while (e < ilen && ids[e] != '\n')
            e++;
        if (ids[p] != '#' && e - p == 16 && nids < 64)
        {
            memcpy(idbuf[nids], ids + p, 16);
            idbuf[nids][16] = 0;
            idp[nids] = idbuf[nids];
            nids++;
        }
        p = e + 1;
    }
    pr = nu_vec_find(&set.v[0], "pinned-root.json");
    ok(pr && pr->data[0] == '{' && nids >= 1, "no pinned root in the first vector\n");
    if (pr && nids)
    {
        const char *other[1] = { "0123456789abcdef" };
        size_t n = pr->len + sizeof(field);

        ok(!nu_root_allows_http(pr->data, pr->len, idp, nids), "http allowed by a root without the field\n");
        with = malloc(n);
        with[0] = '{';
        memcpy(with + 1, field, sizeof(field) - 1);
        memcpy(with + sizeof(field), pr->data + 1, pr->len - 1);
        ok(nu_root_allows_http(with, pr->len + sizeof(field) - 1, idp, nids), "a test root with the field must allow plain http\n");
        ok(!nu_root_allows_http(with, pr->len + sizeof(field) - 1, idp, 0), "no test key list: http must be refused (installed engine)\n");
        ok(!nu_root_allows_http(with, pr->len + sizeof(field) - 1, NULL, 0), "NULL test key list: http must be refused\n");
        ok(!nu_root_allows_http(with, pr->len + sizeof(field) - 1, other, 1), "a root with keys outside the test list must not allow http\n");
        ok(!nu_root_allows_http(with, 20, idp, nids), "a truncated root must not allow http\n");
        free(with);
    }
    nu_vecset_free(&set);
    free(pack);
    free(ids);
}

START_TEST(nitroupdate)
{
    test_sha256();
    test_base64_and_hex();
    test_timestamps();
    test_json();
    test_dest_and_url();
    test_boot_critical_names();
    test_components();
    test_plan();
    test_plan_config();
    test_dir_allow_list();
    test_dir_before_hash();
    test_release_limits();
    test_state();
    test_state_channels();
    test_vectors();
    test_regops_vectors();
    test_spec_vectors();
    test_large_vectors();
    test_http_policy();
    nut_run(1);
}
