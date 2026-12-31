/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Cookies with an expires attribute that more text follows
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wininet.h>
#include <stdio.h>

#define FILLER_LENGTH 2000

static BOOL (WINAPI *pInternetSetCookieA)(LPCSTR, LPCSTR, LPCSTR);
static BOOL (WINAPI *pInternetGetCookieA)(LPCSTR, LPCSTR, LPSTR, LPDWORD);

/* "name=value; expires=<date>; path=/; x=aaa...; secure" */
static void
BuildCookie(char *Out, const char *Expires, const char *Path)
{
    int Length = sprintf(Out, "A=B; expires=%s; path=%s; x=", Expires, Path);

    memset(Out + Length, 'a', FILLER_LENGTH);
    strcpy(Out + Length + FILLER_LENGTH, "; secure");
}

/* The cookies have the secure attribute, so only the https address of the host shows them */
static void
Check(const char *HttpUrl, BOOL Stored)
{
    char Data[64] = "", Url[130];
    DWORD Size = sizeof(Data);
    BOOL Ret;

    sprintf(Url, "https%s", HttpUrl + 4);
    SetLastError(0xdeadbeef);
    Ret = pInternetGetCookieA(Url, NULL, Data, &Size);
    if (Stored)
        ok(Ret && !strcmp(Data, "A=B"), "%s: %d, %lu, [%s]\n", Url, Ret, GetLastError(), Data);
    else
        ok(!Ret && GetLastError() == ERROR_NO_MORE_ITEMS, "%s: %d, %lu\n", Url, Ret, GetLastError());
}

START_TEST(CookieExpires)
{
    static char Cookie[FILLER_LENGTH + 200];
    char Url[100], Sub[120];
    DWORD Id = GetCurrentProcessId();
    BOOL Ret;
    HMODULE Module = LoadLibraryA("wininet.dll");

    pInternetSetCookieA = (void *)GetProcAddress(Module, "InternetSetCookieA");
    pInternetGetCookieA = (void *)GetProcAddress(Module, "InternetGetCookieA");
    if (!pInternetSetCookieA || !pInternetGetCookieA)
    {
        skip("wininet.dll cannot be loaded\n");
        return;
    }

    /* a date to come: stored */
    sprintf(Url, "http://kept%lu.expires.test/", Id);
    BuildCookie(Cookie, "Fri, 01-Jan-2038 00:00:00 GMT", "/");
    Ret = pInternetSetCookieA(Url, NULL, Cookie);
    ok(Ret, "InternetSetCookieA failed: %lu\n", GetLastError());
    Check(Url, TRUE);

    /* a date gone by: not stored */
    sprintf(Url, "http://gone%lu.expires.test/", Id);
    BuildCookie(Cookie, "Thu, 01-Jan-1998 00:00:00 GMT", "/");
    Ret = pInternetSetCookieA(Url, NULL, Cookie);
    ok(Ret, "InternetSetCookieA failed: %lu\n", GetLastError());
    Check(Url, FALSE);

    /* a value of one character */
    sprintf(Url, "http://short%lu.expires.test/", Id);
    BuildCookie(Cookie, "x", "/");
    Ret = pInternetSetCookieA(Url, NULL, Cookie);
    ok(Ret, "InternetSetCookieA failed: %lu\n", GetLastError());
    /* such a date reads as the current time, so whether the cookie is still there depends on the clock */

    /* the attributes behind it are read */
    sprintf(Url, "http://path%lu.expires.test/", Id);
    sprintf(Sub, "%ssub/", Url);
    BuildCookie(Cookie, "Fri, 01-Jan-2038 00:00:00 GMT", "/sub/");
    Ret = pInternetSetCookieA(Url, NULL, Cookie);
    ok(Ret, "InternetSetCookieA failed: %lu\n", GetLastError());
    Check(Sub, TRUE);
    Check(Url, FALSE);

    /* take the stored ones away again */
    sprintf(Url, "http://kept%lu.expires.test/", Id);
    pInternetSetCookieA(Url, NULL, "A=B; expires=Thu, 01-Jan-1998 00:00:00 GMT");
    pInternetSetCookieA(Sub, NULL, "A=B; expires=Thu, 01-Jan-1998 00:00:00 GMT; path=/sub/");
}
