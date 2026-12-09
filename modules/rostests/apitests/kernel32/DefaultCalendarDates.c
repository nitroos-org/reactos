/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for GetDateFormatW with a locale whose default calendar is the Persian (fa-IR) or the Thai
 *              Buddhist (th-TH) calendar: the default formats and explicit format strings show the date in that
 *              calendar
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The format PATTERNS in the rows (short and long date and year-month of fa-IR, the long date of th-TH) are the
 * measured patterns of Windows 10 22H2 (build 19045, x64), probe P06 of lane kbatch157 (GetCalendarInfoEx and
 * GetDateFormatEx, rows in evidence/kbatch157-20261207/rows/p06-reference-fa-th.txt), which programs parse. The
 * WORDS (era, calendar name, month and day names) are those of the locale data of the tree, Unicode CLDR 49.0.0
 * (cldr-cal-persian-full/main/fa/ca-persian.json, cldr-cal-buddhist-full/main/th/ca-buddhist.json); the month and
 * day names of the rows are equal to the CLDR names (checked against the data by script). The rows of
 * g_Nowruz are independent of both: the Gregorian day of Nowruz (1 Farvardin) of the years 1375 to 1405, from the
 * published list of the official calendar of Iran, and the Persian leap years of those years (the day before
 * Nowruz is 30 Esfand after a leap year, else 29 Esfand). The Thai Buddhist rows follow the rule that the year is
 * the Gregorian year plus 543.
 */

#include "precomp.h"

#include <winnls.h>

#define LCID_FA_IR 0x0429
#define LCID_TH_TH 0x041e

/* The names of Tuesday and Sunday of the Persian calendar in the locale data of fa, from Unicode CLDR 49.0.0
 * (cldr-cal-persian-full/main/fa/ca-persian.json, days, format, wide and abbreviated: both are the same string):
 * Tuesday has a zero width non-joiner between "se" and "shanbe"; Sunday starts with the Persian letters yeh and keheh */
#define FA_TUESDAY L"\x0633\x0647\x200c\x0634\x0646\x0628\x0647"
#define FA_SUNDAY  L"\x06cc\x06a9\x0634\x0646\x0628\x0647"

/* The era of the Persian calendar from the same file (eras, abbreviated): heh, a zero width joiner, a dot, sheen
 * and a dot; and the name of the Thai Buddhist calendar of th (the calendar name of the locale data) */
#define FA_ERA     L"\x0647\x200d.\x0634."
#define TH_CALNAME L"\x0e1b\x0e0f\x0e34\x0e17\x0e34\x0e19\x0e1e\x0e38\x0e17\x0e18"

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

/* Explicit format strings, flags 0 and DATE_YEARMONTH of the same locales (patterns measured, words from the locale data):
 * they use the default calendar as well. Format NULL = the default format of the flags */
static const struct
{
    LCID Lcid;
    DWORD Flags;
    WORD Year, Month, Day;
    PCWSTR Format;
    PCWSTR Expected;
} g_Explicit[] =
{
    { LCID_FA_IR, 0, 2026, 3, 3, NULL, L"12/12/1404" },
    { LCID_FA_IR, DATE_YEARMONTH, 2026, 3, 3, NULL, L"اسفند, 1404" },
    { LCID_FA_IR, 0, 2026, 3, 3, L"yyyy-MM-dd", L"1404-12-12" },
    { LCID_FA_IR, 0, 2026, 3, 3, L"dddd d MMMM yyyy gg", FA_TUESDAY L" 12 اسفند 1404 " FA_ERA },
    { LCID_FA_IR, 0, 2026, 3, 3, L"ddd", FA_TUESDAY },
    { LCID_FA_IR, 0, 2026, 3, 3, L"MMM", L"اسفند" },
    { LCID_FA_IR, 0, 2026, 3, 3, L"d MMM yy", L"12 اسفند 04" },
    { LCID_FA_IR, 0, 2026, 3, 3, L"yy", L"04" },
    { LCID_FA_IR, 0, 2026, 3, 3, L"yyyy", L"1404" },
    { LCID_FA_IR, 0, 2026, 3, 3, L"M/d/yyyy", L"12/12/1404" },
    { LCID_FA_IR, 0, 2026, 3, 3, L"gg", FA_ERA },
    { LCID_FA_IR, 0, 2026, 3, 3, L"dddd", FA_TUESDAY },
    { LCID_FA_IR, 0, 2026, 3, 3, L"MMMM", L"اسفند" },
    { LCID_FA_IR, 0, 2026, 3, 3, L"y", L"4" },
    { LCID_FA_IR, 0, 2026, 3, 3, L"yyy", L"1404" },
    { LCID_FA_IR, 0, 2026, 3, 3, L"yyyyy", L"1404" },
    { LCID_FA_IR, 0, 2026, 3, 8, NULL, L"17/12/1404" },
    { LCID_FA_IR, DATE_YEARMONTH, 2026, 3, 8, NULL, L"اسفند, 1404" },
    { LCID_FA_IR, 0, 2026, 3, 8, L"yyyy-MM-dd", L"1404-12-17" },
    { LCID_FA_IR, 0, 2026, 3, 8, L"dddd d MMMM yyyy gg", FA_SUNDAY L" 17 اسفند 1404 " FA_ERA },
    { LCID_FA_IR, 0, 2026, 3, 8, L"ddd", FA_SUNDAY },
    { LCID_FA_IR, 0, 2026, 3, 8, L"MMM", L"اسفند" },
    { LCID_FA_IR, 0, 2026, 3, 8, L"d MMM yy", L"17 اسفند 04" },
    { LCID_FA_IR, 0, 2026, 3, 8, L"yy", L"04" },
    { LCID_FA_IR, 0, 2026, 3, 8, L"yyyy", L"1404" },
    { LCID_FA_IR, 0, 2026, 3, 8, L"M/d/yyyy", L"12/17/1404" },
    { LCID_FA_IR, 0, 2026, 3, 8, L"gg", FA_ERA },
    { LCID_FA_IR, 0, 2026, 3, 8, L"dddd", FA_SUNDAY },
    { LCID_FA_IR, 0, 2026, 3, 8, L"MMMM", L"اسفند" },
    { LCID_FA_IR, 0, 2026, 3, 8, L"y", L"4" },
    { LCID_FA_IR, 0, 2026, 3, 8, L"yyy", L"1404" },
    { LCID_FA_IR, 0, 2026, 3, 8, L"yyyyy", L"1404" },
    { LCID_TH_TH, 0, 2026, 3, 3, NULL, L"3/3/2569" },
    { LCID_TH_TH, DATE_YEARMONTH, 2026, 3, 3, NULL, L"มีนาคม 2569" },
    { LCID_TH_TH, 0, 2026, 3, 3, L"yyyy-MM-dd", L"2569-03-03" },
    { LCID_TH_TH, 0, 2026, 3, 3, L"dddd d MMMM yyyy gg", L"อังคาร 3 มีนาคม 2569 พ.ศ." },
    { LCID_TH_TH, 0, 2026, 3, 3, L"ddd", L"อ." },
    { LCID_TH_TH, 0, 2026, 3, 3, L"MMM", L"มี.ค." },
    { LCID_TH_TH, 0, 2026, 3, 3, L"d MMM yy", L"3 มี.ค. 69" },
    { LCID_TH_TH, 0, 2026, 3, 3, L"yy", L"69" },
    { LCID_TH_TH, 0, 2026, 3, 3, L"yyyy", L"2569" },
    { LCID_TH_TH, 0, 2026, 3, 3, L"M/d/yyyy", L"3/3/2569" },
    { LCID_TH_TH, 0, 2026, 3, 3, L"gg", L"พ.ศ." },
    { LCID_TH_TH, 0, 2026, 3, 3, L"dddd", L"อังคาร" },
    { LCID_TH_TH, 0, 2026, 3, 3, L"MMMM", L"มีนาคม" },
    { LCID_TH_TH, 0, 2026, 3, 3, L"y", L"69" },
    { LCID_TH_TH, 0, 2026, 3, 3, L"yyy", L"2569" },
    { LCID_TH_TH, 0, 2026, 3, 3, L"yyyyy", L"2569" },
    { LCID_TH_TH, 0, 2026, 3, 8, NULL, L"8/3/2569" },
    { LCID_TH_TH, DATE_YEARMONTH, 2026, 3, 8, NULL, L"มีนาคม 2569" },
    { LCID_TH_TH, 0, 2026, 3, 8, L"yyyy-MM-dd", L"2569-03-08" },
    { LCID_TH_TH, 0, 2026, 3, 8, L"dddd d MMMM yyyy gg", L"อาทิตย์ 8 มีนาคม 2569 พ.ศ." },
    { LCID_TH_TH, 0, 2026, 3, 8, L"ddd", L"อา." },
    { LCID_TH_TH, 0, 2026, 3, 8, L"MMM", L"มี.ค." },
    { LCID_TH_TH, 0, 2026, 3, 8, L"d MMM yy", L"8 มี.ค. 69" },
    { LCID_TH_TH, 0, 2026, 3, 8, L"yy", L"69" },
    { LCID_TH_TH, 0, 2026, 3, 8, L"yyyy", L"2569" },
    { LCID_TH_TH, 0, 2026, 3, 8, L"M/d/yyyy", L"3/8/2569" },
    { LCID_TH_TH, 0, 2026, 3, 8, L"gg", L"พ.ศ." },
    { LCID_TH_TH, 0, 2026, 3, 8, L"dddd", L"อาทิตย์" },
    { LCID_TH_TH, 0, 2026, 3, 8, L"MMMM", L"มีนาคม" },
    { LCID_TH_TH, 0, 2026, 3, 8, L"y", L"69" },
    { LCID_TH_TH, 0, 2026, 3, 8, L"yyy", L"2569" },
    { LCID_TH_TH, 0, 2026, 3, 8, L"yyyyy", L"2569" },
    /* A locale with a Gregorian default calendar keeps the Gregorian date with an explicit format */
    { 0x0409, 0, 2026, 3, 3, L"yyyy-MM-dd", L"2026-03-03" },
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

static void
TestExplicit(void)
{
    WCHAR Buffer[80];
    UINT i;

    for (i = 0; i < ARRAYSIZE(g_Explicit); i++)
    {
        SYSTEMTIME Time = { g_Explicit[i].Year, g_Explicit[i].Month, 0, g_Explicit[i].Day };
        int Ret;

        Buffer[0] = UNICODE_NULL;
        Ret = GetDateFormatW(g_Explicit[i].Lcid, g_Explicit[i].Flags, &Time, g_Explicit[i].Format, Buffer,
                             ARRAYSIZE(Buffer));
        ok(Ret != 0, "Explicit row %u: GetDateFormatW failed: %lu\n", i, GetLastError());
        ok(Ret != 0 && wcscmp(Buffer, g_Explicit[i].Expected) == 0 && Ret == (int)wcslen(Buffer) + 1,
           "Explicit row %u (%04x, flags %lx, format '%ls', %04u-%02u-%02u): got '%ls' (%d), expected '%ls'\n", i,
           g_Explicit[i].Lcid, g_Explicit[i].Flags, g_Explicit[i].Format ? g_Explicit[i].Format : L"(none)",
           g_Explicit[i].Year, g_Explicit[i].Month, g_Explicit[i].Day, Buffer, Ret, g_Explicit[i].Expected);
    }
}

/* GetCalendarInfoW of the two calendars: the formats, the name and the era, and the day names (patterns measured, words from the locale data) */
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
    { LCID_FA_IR, 22, CAL_SERASTRING, FA_ERA },
    { LCID_FA_IR, 22, CAL_SMONTHNAME12, L"اسفند" },
    { LCID_FA_IR, 22, CAL_SDAYNAME2, FA_TUESDAY },
    { LCID_FA_IR, 22, CAL_SDAYNAME7, FA_SUNDAY },
    { LCID_TH_TH, 7, CAL_SSHORTDATE, L"d/M/yyyy" },
    { LCID_TH_TH, 7, CAL_SLONGDATE, L"d MMMM yyyy" },
    { LCID_TH_TH, 7, CAL_SYEARMONTH, L"MMMM yyyy" },
    { LCID_TH_TH, 7, CAL_SERASTRING, L"พ.ศ." },
    { LCID_TH_TH, 7, CAL_SCALNAME, TH_CALNAME },
    { LCID_TH_TH, 7, CAL_SDAYNAME1, L"จันทร์" },
    { LCID_TH_TH, 7, CAL_SDAYNAME7, L"อาทิตย์" },
    /* The abbreviated names of Tuesday and Sunday ("ddd" of the explicit formats) */
    { LCID_FA_IR, 22, CAL_SABBREVDAYNAME2, FA_TUESDAY },
    { LCID_FA_IR, 22, CAL_SABBREVDAYNAME7, FA_SUNDAY },
    { LCID_TH_TH, 7, CAL_SABBREVDAYNAME2, L"อ." },
    { LCID_TH_TH, 7, CAL_SABBREVDAYNAME7, L"อา." },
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

/* The day names of th-TH, Monday first (locale data): the same from the locale (LOCALE_S...DAYNAME), from the
   Gregorian and the Buddhist calendar and from the "ddd" and "dddd" of a date. The abbreviated names are those of
   the CLDR short width, the day names have no word for "day" in front */
static void
TestThaiDayNames(void)
{
    static const PCWSTR Abbreviated[7] = { L"จ.", L"อ.", L"พ.", L"พฤ.", L"ศ.", L"ส.", L"อา." };
    static const PCWSTR Full[7] = { L"จันทร์", L"อังคาร", L"พุธ", L"พฤหัสบดี", L"ศุกร์", L"เสาร์", L"อาทิตย์" };
    WCHAR Buffer[80];
    UINT i;
    CALID Calendar;

    for (i = 0; i < 7; i++)
    {
        SYSTEMTIME Time = { 2026, 3, 0, 2 + i };

        Buffer[0] = UNICODE_NULL;
        ok(GetLocaleInfoW(LCID_TH_TH, LOCALE_SABBREVDAYNAME1 + i, Buffer, ARRAYSIZE(Buffer)) != 0 &&
           wcscmp(Buffer, Abbreviated[i]) == 0, "LOCALE_SABBREVDAYNAME%u: got '%ls', expected '%ls'\n", i + 1, Buffer,
           Abbreviated[i]);
        Buffer[0] = UNICODE_NULL;
        ok(GetLocaleInfoW(LCID_TH_TH, LOCALE_SDAYNAME1 + i, Buffer, ARRAYSIZE(Buffer)) != 0 &&
           wcscmp(Buffer, Full[i]) == 0, "LOCALE_SDAYNAME%u: got '%ls', expected '%ls'\n", i + 1, Buffer, Full[i]);

        for (Calendar = 1; Calendar <= 7; Calendar += 6)
        {
            Buffer[0] = UNICODE_NULL;
            ok(GetCalendarInfoW(LCID_TH_TH, Calendar, CAL_SABBREVDAYNAME1 + i, Buffer, ARRAYSIZE(Buffer), NULL) != 0 &&
               wcscmp(Buffer, Abbreviated[i]) == 0, "Calendar %lu CAL_SABBREVDAYNAME%u: got '%ls', expected '%ls'\n",
               Calendar, i + 1, Buffer, Abbreviated[i]);
            Buffer[0] = UNICODE_NULL;
            ok(GetCalendarInfoW(LCID_TH_TH, Calendar, CAL_SDAYNAME1 + i, Buffer, ARRAYSIZE(Buffer), NULL) != 0 &&
               wcscmp(Buffer, Full[i]) == 0, "Calendar %lu CAL_SDAYNAME%u: got '%ls', expected '%ls'\n", Calendar, i + 1,
               Buffer, Full[i]);
        }

        Buffer[0] = UNICODE_NULL;
        ok(GetDateFormatW(LCID_TH_TH, 0, &Time, L"ddd", Buffer, ARRAYSIZE(Buffer)) != 0 &&
           wcscmp(Buffer, Abbreviated[i]) == 0, "ddd of 2026-03-%02u: got '%ls', expected '%ls'\n", 2 + i, Buffer,
           Abbreviated[i]);
        Buffer[0] = UNICODE_NULL;
        ok(GetDateFormatW(LCID_TH_TH, 0, &Time, L"dddd", Buffer, ARRAYSIZE(Buffer)) != 0 &&
           wcscmp(Buffer, Full[i]) == 0, "dddd of 2026-03-%02u: got '%ls', expected '%ls'\n", 2 + i, Buffer, Full[i]);
    }
}

/* The day names of the Thai Buddhist (7) and the Persian (22) calendar for locales that have them and that do not
 * (measured on Windows 10: the Gregorian calendar is taken by all three locales; 7 by th-TH only, 22 by fa-IR only;
 * the others fail with ERROR_INVALID_PARAMETER). Not measured: the other calendars, the other calendar types, the
 * other locales */
static void
TestCalendarIds(void)
{
    static const struct
    {
        LCID Lcid;
        CALID Calendar;
        BOOL Accepted;
    } Rows[] =
    {
        { 0x0409, 1, TRUE }, { 0x0409, 7, FALSE }, { 0x0409, 22, FALSE },
        { LCID_FA_IR, 1, TRUE }, { LCID_FA_IR, 7, FALSE }, { LCID_FA_IR, 22, TRUE },
        { LCID_TH_TH, 1, TRUE }, { LCID_TH_TH, 7, TRUE }, { LCID_TH_TH, 22, FALSE },
    };
    WCHAR Buffer[80];
    UINT Row, i;
    int Result;

    for (Row = 0; Row < ARRAYSIZE(Rows); Row++)
    {
        for (i = 0; i < 7; i++)
        {
            SetLastError(0xdeadbeef);
            Buffer[0] = UNICODE_NULL;
            Result = GetCalendarInfoW(Rows[Row].Lcid, Rows[Row].Calendar, CAL_SABBREVDAYNAME1 + i, Buffer,
                                      ARRAYSIZE(Buffer), NULL);
            if (Rows[Row].Accepted)
                ok(Result != 0, "lcid 0x%04lx calendar %lu CAL_SABBREVDAYNAME%u: failed, error %lu\n", Rows[Row].Lcid,
                   Rows[Row].Calendar, i + 1, GetLastError());
            else
                ok(Result == 0 && GetLastError() == ERROR_INVALID_PARAMETER,
                   "lcid 0x%04lx calendar %lu CAL_SABBREVDAYNAME%u: %d, error %lu, expected error 87\n",
                   Rows[Row].Lcid, Rows[Row].Calendar, i + 1, Result, GetLastError());

            SetLastError(0xdeadbeef);
            Buffer[0] = UNICODE_NULL;
            Result = GetCalendarInfoW(Rows[Row].Lcid, Rows[Row].Calendar, CAL_SDAYNAME1 + i, Buffer,
                                      ARRAYSIZE(Buffer), NULL);
            if (Rows[Row].Accepted)
                ok(Result != 0, "lcid 0x%04lx calendar %lu CAL_SDAYNAME%u: failed, error %lu\n", Rows[Row].Lcid,
                   Rows[Row].Calendar, i + 1, GetLastError());
            else
                ok(Result == 0 && GetLastError() == ERROR_INVALID_PARAMETER,
                   "lcid 0x%04lx calendar %lu CAL_SDAYNAME%u: %d, error %lu, expected error 87\n",
                   Rows[Row].Lcid, Rows[Row].Calendar, i + 1, Result, GetLastError());
        }
    }
}

START_TEST(DefaultCalendarDates)
{
    if (!HasDefaultCalendar(LCID_FA_IR, 22) || !HasDefaultCalendar(LCID_TH_TH, 7))
    {
        skip("The locale data of fa-IR and th-TH is not available\n");
        return;
    }

    TestMeasured();
    TestExplicit();
    TestCalendarInfo();
    TestPersianNowruz();
    TestThai();
    TestThaiDayNames();
    TestCalendarIds();
}
