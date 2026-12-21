/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for NtUserFindExistingCursorIcon
 *
 * Valid callers: a shared image that was loaded is found again, a module or a resource that is not known finds nothing.
 */

#include "../win32nt.h"

/* The system cursor of the arrow: its OEM id */
#define ARROW_ID MAKEINTRESOURCEW(32512)

static HICON Find(PCWSTR Module, PCWSTR Rsrc, BOOL bIcon)
{
    UNICODE_STRING ustrModule, ustrRsrc;
    FINDEXISTINGCURICONPARAM param;

    RtlInitUnicodeString(&ustrModule, Module);
    ustrRsrc.Buffer = (PWSTR)Rsrc;
    ustrRsrc.Length = 0;
    ustrRsrc.MaximumLength = 0;
    param.bIcon = bIcon;
    param.cx = GetSystemMetrics(SM_CXCURSOR);
    param.cy = GetSystemMetrics(SM_CYCURSOR);
    return NtUserFindExistingCursorIcon(&ustrModule, &ustrRsrc, &param);
}

START_TEST(NtUserFindExistingCursorIcon)
{
    HANDLE hFirst, hSecond;
    HICON hFound;

    hFirst = LoadImageW(NULL, ARROW_ID, IMAGE_CURSOR, 0, 0, LR_SHARED | LR_DEFAULTSIZE);
    ok(hFirst != NULL, "no shared cursor, error %lu\n", GetLastError());
    hSecond = LoadImageW(NULL, ARROW_ID, IMAGE_CURSOR, 0, 0, LR_SHARED | LR_DEFAULTSIZE);
    ok(hSecond == hFirst, "the shared cursor was loaded again: %p and %p\n", hFirst, hSecond);

    /* The system images are known by the module USER32 and their OEM id */
    hFound = Find(L"USER32", ARROW_ID, FALSE);
    ok(hFound == hFirst, "the shared cursor was not found: %p, expected %p\n", hFound, hFirst);

    /* A module that is not known, a resource that is not known */
    hFound = Find(L"NoSuchModuleForTheCursorSearch", ARROW_ID, FALSE);
    ok(hFound == NULL, "found %p in a module that is not known\n", hFound);
    hFound = Find(L"USER32", MAKEINTRESOURCEW(0x7e57), FALSE);
    ok(hFound == NULL, "found %p for a resource that is not known\n", hFound);
}
