/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for GetDateFormatW with a locale whose default calendar is the Persian (fa-IR) or the Thai
 *              Buddhist (th-TH) calendar: DATE_SHORTDATE and DATE_LONGDATE show the date in that calendar
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The rows of g_Measured were measured on Windows 10 22H2 (build 19045, x64) with GetDateFormatEx. The rows of
 * g_Nowruz are independent of them: the Gregorian day of Nowruz (1 Farvardin) of the years 1375 to 1405, from the
 * published list of the official calendar of Iran, and the Persian leap years of those years (the day before
 * Nowruz is 30 Esfand after a leap year, else 29 Esfand). The Thai Buddhist rows follow the rule that the year is
 * the Gregorian year plus 543.
 */

#include "precomp.h"

#include <winnls.h>

#define LCID_FA_IR 0x0429
#define LCID_TH_TH 0x041e

static const struct
{
    LCID Lcid;
    DWORD Flags;
    WORD Year, Month, Day;
    PCWSTR Expected;
} g_Measured[] =
{
    { LCID_FA_IR, DATE_SHORTDATE, 2026, 3, 4, L"13/12/1404" },
    { LCID_FA_IR, DATE_LONGDATE, 2026, 3, 4, L"چهارشنبه, 13 اسفند 1404" },
    { LCID_FA_IR, DATE_SHORTDATE, 2026, 12, 31, L"10/10/1405" },
    { LCID_FA_IR, DATE_LONGDATE, 2026, 12, 31, L"پنجشنبه, 10 دی 1405" },
    { LCID_FA_IR, DATE_SHORTDATE, 2027, 1, 1, L"11/10/1405" },
    { LCID_FA_IR, DATE_LONGDATE, 2027, 1, 1, L"جمعه, 11 دی 1405" },
    { LCID_FA_IR, DATE_SHORTDATE, 2026, 3, 20, L"29/12/1404" },
    { LCID_FA_IR, DATE_LONGDATE, 2026, 3, 20, L"جمعه, 29 اسفند 1404" },
    { LCID_FA_IR, DATE_SHORTDATE, 2026, 2, 28, L"09/12/1404" },
    { LCID_FA_IR, DATE_LONGDATE, 2026, 2, 28, L"شنبه, 9 اسفند 1404" },
    { LCID_TH_TH, DATE_SHORTDATE, 2026, 3, 4, L"4/3/2569" },
    { LCID_TH_TH, DATE_LONGDATE, 2026, 3, 4, L"4 มีนาคม 2569" },
    { LCID_TH_TH, DATE_SHORTDATE, 2026, 12, 31, L"31/12/2569" },
    { LCID_TH_TH, DATE_LONGDATE, 2026, 12, 31, L"31 ธันวาคม 2569" },
    { LCID_TH_TH, DATE_SHORTDATE, 2027, 1, 1, L"1/1/2570" },
    { LCID_TH_TH, DATE_LONGDATE, 2027, 1, 1, L"1 มกราคม 2570" },
    { LCID_TH_TH, DATE_SHORTDATE, 2026, 3, 20, L"20/3/2569" },
    { LCID_TH_TH, DATE_LONGDATE, 2026, 3, 20, L"20 มีนาคม 2569" },
    { LCID_TH_TH, DATE_SHORTDATE, 2026, 2, 28, L"28/2/2569" },
    { LCID_TH_TH, DATE_LONGDATE, 2026, 2, 28, L"28 กุมภาพันธ์ 2569" },
    /* The Gregorian date that a locale with a Gregorian default calendar keeps */
    { 0x0409, DATE_SHORTDATE, 2026, 3, 4, L"3/4/2026" },
};

/* The Gregorian day on which the Persian year begins, and whether the year before it was a leap year */
static const struct
{
    WORD PersianYear;
    WORD Year, Month, Day;
    BOOL PreviousIsLeap;
} g_Nowruz[] =
{
    { 1375, 1996, 3, 20, FALSE },
    { 1376, 1997, 3, 21, TRUE },
    { 1377, 1998, 3, 21, FALSE },
    { 1378, 1999, 3, 21, FALSE },
    { 1379, 2000, 3, 20, FALSE },
    { 1380, 2001, 3, 21, TRUE },
    { 1381, 2002, 3, 21, FALSE },
    { 1382, 2003, 3, 21, FALSE },
    { 1383, 2004, 3, 20, FALSE },
    { 1384, 2005, 3, 21, TRUE },
    { 1385, 2006, 3, 21, FALSE },
    { 1386, 2007, 3, 21, FALSE },
    { 1387, 2008, 3, 20, FALSE },
    { 1388, 2009, 3, 21, TRUE },
    { 1389, 2010, 3, 21, FALSE },
    { 1390, 2011, 3, 21, FALSE },
    { 1391, 2012, 3, 20, FALSE },
    { 1392, 2013, 3, 21, TRUE },
    { 1393, 2014, 3, 21, FALSE },
    { 1394, 2015, 3, 21, FALSE },
    { 1395, 2016, 3, 20, FALSE },
    { 1396, 2017, 3, 21, TRUE },
    { 1397, 2018, 3, 21, FALSE },
    { 1398, 2019, 3, 21, FALSE },
    { 1399, 2020, 3, 20, FALSE },
    { 1400, 2021, 3, 21, TRUE },
    { 1401, 2022, 3, 21, FALSE },
    { 1402, 2023, 3, 21, FALSE },
    { 1403, 2024, 3, 20, FALSE },
    { 1404, 2025, 3, 21, TRUE },
    { 1405, 2026, 3, 21, FALSE },
};

static BOOL
GetDate(LCID Lcid, DWORD Flags, WORD Year, WORD Month, WORD Day, WCHAR *Buffer, int Size)
{
    SYSTEMTIME Time = { Year, Month, 0, Day };

    Buffer[0] = UNICODE_NULL;
    return GetDateFormatW(Lcid, Flags, &Time, NULL, Buffer, Size) != 0;
}

static BOOL
HasDefaultCalendar(LCID Lcid, DWORD Calendar)
{
    DWORD Value = 0;

    return GetLocaleInfoW(Lcid, LOCALE_RETURN_NUMBER | LOCALE_ICALENDARTYPE, (LPWSTR)&Value,
                          sizeof(Value) / sizeof(WCHAR)) && Value == Calendar;
}

static void
TestMeasured(void)
{
    WCHAR Buffer[80];
    UINT i;

    for (i = 0; i < ARRAYSIZE(g_Measured); i++)
    {
        BOOL Ok = GetDate(g_Measured[i].Lcid, g_Measured[i].Flags, g_Measured[i].Year, g_Measured[i].Month,
                          g_Measured[i].Day, Buffer, ARRAYSIZE(Buffer));

        ok(Ok, "Row %u: GetDateFormatW failed: %lu\n", i, GetLastError());
        ok(Ok && wcscmp(Buffer, g_Measured[i].Expected) == 0, "Row %u (%04x, %04u-%02u-%02u): got '%ls', expected '%ls'\n",
           i, g_Measured[i].Lcid, g_Measured[i].Year, g_Measured[i].Month, g_Measured[i].Day, Buffer,
           g_Measured[i].Expected);
    }
}

/* GetCalendarInfoW of the two calendars: the formats, the name and the era, and the day names (Windows 10) */
static const struct
{
    LCID Lcid;
    CALID Calendar;
    CALTYPE Type;
    PCWSTR Expected;
} g_CalendarInfo[] =
{
    { LCID_FA_IR, 22, CAL_SSHORTDATE, L"dd/MM/yyyy" },
    { LCID_FA_IR, 22, CAL_SLONGDATE, L"dddd, d MMMM yyyy" },
    { LCID_FA_IR, 22, CAL_SYEARMONTH, L"MMMM, yyyy" },
    { LCID_FA_IR, 22, CAL_SERASTRING, L"ه.ش" },
    { LCID_FA_IR, 22, CAL_SMONTHNAME12, L"اسفند" },
    { LCID_FA_IR, 22, CAL_SDAYNAME2, L"سه شنبه" },
    { LCID_FA_IR, 22, CAL_SDAYNAME7, L"يكشنبه" },
    { LCID_TH_TH, 7, CAL_SSHORTDATE, L"d/M/yyyy" },
    { LCID_TH_TH, 7, CAL_SLONGDATE, L"d MMMM yyyy" },
    { LCID_TH_TH, 7, CAL_SYEARMONTH, L"MMMM yyyy" },
    { LCID_TH_TH, 7, CAL_SERASTRING, L"พ.ศ." },
    { LCID_TH_TH, 7, CAL_SCALNAME, L"พุทธศักราช" },
    { LCID_TH_TH, 7, CAL_SDAYNAME1, L"จันทร์" },
    { LCID_TH_TH, 7, CAL_SDAYNAME7, L"อาทิตย์" },
};

static void
TestCalendarInfo(void)
{
    WCHAR Buffer[80];
    UINT i;

    for (i = 0; i < ARRAYSIZE(g_CalendarInfo); i++)
    {
        Buffer[0] = UNICODE_NULL;
        ok(GetCalendarInfoW(g_CalendarInfo[i].Lcid, g_CalendarInfo[i].Calendar, g_CalendarInfo[i].Type, Buffer,
                            ARRAYSIZE(Buffer), NULL) != 0 && wcscmp(Buffer, g_CalendarInfo[i].Expected) == 0,
           "Calendar row %u (%04x, %lu, %lu): got '%ls', expected '%ls'\n", i, g_CalendarInfo[i].Lcid,
           g_CalendarInfo[i].Calendar, g_CalendarInfo[i].Type, Buffer, g_CalendarInfo[i].Expected);
    }
}

static void
TestPersianNowruz(void)
{
    WCHAR Buffer[80], Expected[80];
    UINT i;

    for (i = 0; i < ARRAYSIZE(g_Nowruz); i++)
    {
        SYSTEMTIME Time = { g_Nowruz[i].Year, g_Nowruz[i].Month, 0, g_Nowruz[i].Day };
        FILETIME FileTime;
        ULARGE_INTEGER Value;

        /* Nowruz is 1 Farvardin */
        _snwprintf(Expected, ARRAYSIZE(Expected), L"01/01/%04u", g_Nowruz[i].PersianYear);
        ok(GetDate(LCID_FA_IR, DATE_SHORTDATE, Time.wYear, Time.wMonth, Time.wDay, Buffer, ARRAYSIZE(Buffer)) &&
           wcscmp(Buffer, Expected) == 0, "Nowruz %u: got '%ls', expected '%ls'\n", g_Nowruz[i].PersianYear, Buffer,
           Expected);

        /* The day before is the last day of the year before: 30 Esfand in a leap year, else 29 */
        SystemTimeToFileTime(&Time, &FileTime);
        Value.LowPart = FileTime.dwLowDateTime;
        Value.HighPart = FileTime.dwHighDateTime;
        Value.QuadPart -= 24ULL * 3600 * 10000000;
        FileTime.dwLowDateTime = Value.LowPart;
        FileTime.dwHighDateTime = Value.HighPart;
        FileTimeToSystemTime(&FileTime, &Time);
        _snwprintf(Expected, ARRAYSIZE(Expected), L"%02u/12/%04u", g_Nowruz[i].PreviousIsLeap ? 30 : 29,
                   g_Nowruz[i].PersianYear - 1);
        ok(GetDate(LCID_FA_IR, DATE_SHORTDATE, Time.wYear, Time.wMonth, Time.wDay, Buffer, ARRAYSIZE(Buffer)) &&
           wcscmp(Buffer, Expected) == 0, "Day before Nowruz %u: got '%ls', expected '%ls'\n",
           g_Nowruz[i].PersianYear, Buffer, Expected);
    }
}

static void
TestThai(void)
{
    WCHAR Buffer[80];

    /* The Gregorian leap day and the year border: the Buddhist year is the Gregorian year plus 543 */
    ok(GetDate(LCID_TH_TH, DATE_SHORTDATE, 2024, 2, 29, Buffer, ARRAYSIZE(Buffer)) && !wcscmp(Buffer, L"29/2/2567"),
       "got '%ls'\n", Buffer);
    ok(GetDate(LCID_TH_TH, DATE_SHORTDATE, 1999, 12, 31, Buffer, ARRAYSIZE(Buffer)) && !wcscmp(Buffer, L"31/12/2542"),
       "got '%ls'\n", Buffer);
    ok(GetDate(LCID_TH_TH, DATE_SHORTDATE, 2000, 1, 1, Buffer, ARRAYSIZE(Buffer)) && !wcscmp(Buffer, L"1/1/2543"),
       "got '%ls'\n", Buffer);
}

START_TEST(DefaultCalendarDates)
{
    if (!HasDefaultCalendar(LCID_FA_IR, 22) || !HasDefaultCalendar(LCID_TH_TH, 7))
    {
        skip("The locale data of fa-IR and th-TH is not available\n");
        return;
    }

    TestMeasured();
    TestCalendarInfo();
    TestPersianNowruz();
    TestThai();
}
