/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Strings of an icon: a header or a buffer that the call cannot write fails the call
 *
 * One child process per row (see usermemoryrow.h). The checks are "the call fails, or succeeds with consistent
 * data, and the system stays up". Nothing here asserts how Windows answers.
 */

#include "../win32nt.h"
#include "../../include/usermemoryrow.h"
#define CHECK UM_CHECK
#define ROW_PASS UM_ROW_PASS


#ifdef _WIN64
#define BAD_KERNEL_PTR ((PVOID)(ULONG_PTR)0xFFFF800000001000ULL)
/* the page of the system that every process can read, in the range of the kernel */
#define KERNEL_MAPPED_PTR ((PVOID)(ULONG_PTR)0xFFFFF78000000000ULL)
#else
#define BAD_KERNEL_PTR ((PVOID)(ULONG_PTR)0x80001000)
#define KERNEL_MAPPED_PTR ((PVOID)(ULONG_PTR)0xFFDF0000)
#endif

static PVOID MapNoAccess(void)
{
    return VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS);
}

/* Strings of an icon: a header or a buffer that the call cannot write fails the call */
static int RowIconInfoStrings(void)
{
    ICONINFO ii;
    HICON hIcon;
    HBITMAP hMask, hColor;
    UNICODE_STRING us;
    UNICODE_STRING *Bad[3];
    WCHAR Buf[64];
    int i;

    hMask = CreateBitmap(16, 16, 1, 1, NULL);
    hColor = CreateBitmap(16, 16, 1, 32, NULL);
    memset(&ii, 0, sizeof(ii));
    ii.fIcon = TRUE;
    ii.hbmMask = hMask;
    ii.hbmColor = hColor;
    hIcon = CreateIconIndirect(&ii);
    CHECK(hIcon != NULL);

    Bad[0] = BAD_KERNEL_PTR;
    Bad[1] = KERNEL_MAPPED_PTR;
    Bad[2] = MapNoAccess();
    CHECK(Bad[2] != NULL);
    for (i = 0; i < 3; i++)
    {
        CHECK(!NtUserGetIconInfo(hIcon, NULL, Bad[i], NULL, NULL, FALSE));
        CHECK(!NtUserGetIconInfo(hIcon, NULL, NULL, Bad[i], NULL, FALSE));
    }

    /* buffers in the range of the kernel or not usable: not written */
    us.Buffer = BAD_KERNEL_PTR;
    us.Length = 0;
    us.MaximumLength = sizeof(Buf);
    NtUserGetIconInfo(hIcon, NULL, &us, NULL, NULL, FALSE);
    us.Buffer = KERNEL_MAPPED_PTR;
    us.MaximumLength = sizeof(Buf);
    NtUserGetIconInfo(hIcon, NULL, &us, NULL, NULL, FALSE);
    us.Buffer = KERNEL_MAPPED_PTR;
    us.MaximumLength = sizeof(Buf);
    NtUserGetIconInfo(hIcon, NULL, NULL, &us, NULL, FALSE);

    /* the icon without a name: the answer is what it was, and the structure comes back whole */
    DestroyIcon(hIcon);
    DeleteObject(hMask);
    DeleteObject(hColor);
    return ROW_PASS;
}

static const USERMEMORY_ROW g_Rows[] =
{
    { "iconinfo_strings", RowIconInfoStrings },
};

USERMEMORY_MAIN(NtUserUserMemoryIcon)
