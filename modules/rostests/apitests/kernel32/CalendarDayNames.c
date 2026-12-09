/*
 * PROJECT:     ReactOS kernel32 API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GetCalendarInfoEx / GetCalendarInfo: the day name types of a calendar that the locale does not offer
 *              fail with ERROR_INVALID_PARAMETER, for every calendar id and every locale
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (build 19045) for the 872 locale names of EnumSystemLocalesEx(LOCALE_ALL), the calendar
 * ids 1 to 23 and the 21 day name types CAL_SDAYNAME1-7, CAL_SABBREVDAYNAME1-7 and CAL_SSHORTESTDAYNAME1-7 (return
 * value, last error and length of the answer were recorded): the Gregorian calendar answers for every locale; any other
 * pair either answers all 21 types or fails all 21 with ERROR_INVALID_PARAMETER (no other error occurred). The
 * calendars 13 to 21 answer for no locale; 4 answers for none either; 2 for the English locales and many more, 6 and 23
 * for the Arabic locales and others, 3 for Japanese, 5 for Korean, 8 for Hebrew, 7 for Thai, 22 for Persian. The rows
 * below are a sample of the 872 x 23 pairs that has every class of answer set. The strings were not recorded.
 */

#include "precomp.h"

#include <winnls.h>

#define CAL_SSHORTESTDAYNAME1_ID 0x31

typedef int (WINAPI *PFN_GetCalendarInfoEx)(LPCWSTR, CALID, LPCWSTR, CALTYPE, LPWSTR, int, LPDWORD);
typedef LCID (WINAPI *PFN_LocaleNameToLCID)(LPCWSTR, DWORD);

static PFN_GetCalendarInfoEx pGetCalendarInfoEx;
static PFN_LocaleNameToLCID pLocaleNameToLCID;

#define M(c) (1UL << (c))

typedef struct _DAYNAME_ROW
{
    PCWSTR Name;
    DWORD Offered; /* bit n: calendar n answers */
} DAYNAME_ROW;

static const DAYNAME_ROW Rows[] =
{
    { L"en-US",      M(1) | M(2) },
    { L"en-GB",      M(1) | M(2) },
    { L"de-DE",      M(1) },
    { L"zh-CN",      M(1) },
    { L"zh-TW",      M(1) | M(2) },
    { L"ar-SA",      M(1) | M(2) | M(6) | M(9) | M(10) | M(12) | M(23) },
    { L"ar-EG",      M(1) | M(2) | M(6) | M(9) | M(10) | M(11) | M(12) | M(23) },
    { L"ja-JP",      M(1) | M(2) | M(3) },
    { L"ko-KR",      M(1) | M(2) | M(5) },
    { L"he-IL",      M(1) | M(8) },
    { L"th-TH",      M(1) | M(7) },
    { L"fa-IR",      M(1) | M(2) | M(6) | M(11) | M(12) | M(22) },
    { L"ur-PK",      M(1) | M(2) | M(6) },
    { L"km-KH",      M(1) | M(2) | M(11) },
    { L"id-ID",      M(1) | M(6) },
    { L"ku-Arab-IQ", M(1) | M(6) | M(22) },
    { L"ps-AF",      M(1) | M(6) | M(22) | M(23) },
    { L"fr-DZ",      M(1) | M(6) | M(23) },
    { L"aa-DJ",      M(1) | M(6) | M(23) },
    { L"aa",         M(1) },
};

static void
TestByName(void)
{
    WCHAR Buffer[80];
    UINT Row, Types[3] = { CAL_SDAYNAME1, CAL_SABBREVDAYNAME1, CAL_SSHORTESTDAYNAME1_ID };
    CALID Calendar;
    UINT Group, i;
    int Result;

    for (Row = 0; Row < ARRAYSIZE(Rows); Row++)
    {
        for (Calendar = 1; Calendar <= 23; Calendar++)
        {
            BOOL Offered = (Rows[Row].Offered & M(Calendar)) != 0;

            for (Group = 0; Group < 3; Group++)
            {
                for (i = 0; i < 7; i++)
                {
                    SetLastError(0xdeadbeef);
                    Buffer[0] = UNICODE_NULL;
                    Result = pGetCalendarInfoEx(Rows[Row].Name, Calendar, NULL, Types[Group] + i, Buffer,
                                                ARRAYSIZE(Buffer), NULL);
                    if (Offered)
                        ok(Result != 0, "%ls calendar %lu type 0x%x: failed, error %lu\n", Rows[Row].Name, Calendar,
                           Types[Group] + i, GetLastError());
                    else
                        ok(Result == 0 && GetLastError() == ERROR_INVALID_PARAMETER,
                           "%ls calendar %lu type 0x%x: %d, error %lu, expected error 87\n", Rows[Row].Name, Calendar,
                           Types[Group] + i, Result, GetLastError());
                }
            }
        }
    }
}

/* The same through the LCID form, for the locales that have an LCID of their own */
static void
TestByLcid(void)
{
    WCHAR Buffer[80];
    UINT Row;
    CALID Calendar;
    int Result;

    for (Row = 0; Row < ARRAYSIZE(Rows); Row++)
    {
        LCID Lcid = pLocaleNameToLCID(Rows[Row].Name, 0);

        if (Lcid == 0 || Lcid == LOCALE_CUSTOM_UNSPECIFIED)
            continue;

        for (Calendar = 1; Calendar <= 23; Calendar++)
        {
            BOOL Offered = (Rows[Row].Offered & M(Calendar)) != 0;

            SetLastError(0xdeadbeef);
            Buffer[0] = UNICODE_NULL;
            Result = GetCalendarInfoW(Lcid, Calendar, CAL_SDAYNAME1, Buffer, ARRAYSIZE(Buffer), NULL);
            if (Offered)
                ok(Result != 0, "lcid 0x%04lx (%ls) calendar %lu: failed, error %lu\n", Lcid, Rows[Row].Name, Calendar,
                   GetLastError());
            else
                ok(Result == 0 && GetLastError() == ERROR_INVALID_PARAMETER,
                   "lcid 0x%04lx (%ls) calendar %lu: %d, error %lu, expected error 87\n", Lcid, Rows[Row].Name,
                   Calendar, Result, GetLastError());
        }
    }
}

static BOOL CALLBACK
CountProc(LPWSTR Value)
{
    return TRUE;
}

START_TEST(CalendarDayNames)
{
    WCHAR Buffer[80];
    HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll");

    pGetCalendarInfoEx = (PFN_GetCalendarInfoEx)GetProcAddress(Kernel32, "GetCalendarInfoEx");
    pLocaleNameToLCID = (PFN_LocaleNameToLCID)GetProcAddress(Kernel32, "LocaleNameToLCID");
    if (!pGetCalendarInfoEx || !pLocaleNameToLCID ||
        !pGetCalendarInfoEx(L"en-US", 1, NULL, CAL_SDAYNAME1, Buffer, ARRAYSIZE(Buffer), NULL))
    {
        skip("GetCalendarInfoEx does not answer\n");
        return;
    }

    TestByName();
    TestByLcid();

    /* Listing the day names of all calendars still works for a locale whose calendar list has a calendar the day
     * names are refused for (zh-TW lists the Taiwan calendar) */
    SetLastError(0xdeadbeef);
    ok(EnumCalendarInfoW(CountProc, 0x0404, ENUM_ALL_CALENDARS, CAL_SDAYNAME1) != FALSE,
       "EnumCalendarInfoW of the day names of zh-TW failed, error %lu\n", GetLastError());
}
